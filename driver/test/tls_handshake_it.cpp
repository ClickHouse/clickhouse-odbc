// The TLS handshake of the driver with the server of the test DSN: the TLS version, the key exchange group, and
// whether the driver offers the hybrid post-quantum group X25519MLKEM768.
//
// The test skips unless CH_ODBC_TEST_TLS_HANDSHAKE=1 and the DSN uses https. test/run_cloud_tests.sh sets the variable
// for the Cloud steps of .github/workflows/Linux.yml and macOS.yml, and prints the PQ-TLS lines of the test. Cloud is
// rolling out X25519MLKEM768 with X25519 as the fallback, and a service can be classical, so the test passes with any
// group of a TLS 1.3 handshake. With CH_EXPECT_HYBRID_KEX=1 (from the repository variable of the same name), it requires
// X25519MLKEM768. It skips that part only for an OpenSSL before 3.5, which has no hybrid group: an OpenSSL configuration
// that leaves the group out makes it fail. A shard that fails runs once more (run_cloud_tests.sh), so in strict mode one
// hybrid handshake in two attempts passes.
//
// The other tests of this program call the driver library through the Driver Manager, and a test cannot reach the
// copy of curl and OpenSSL in that library. So this test connects with the Connection class of the driver, which is
// linked into this program (as in connection_ut.cpp): the same code, with the settings of the DSN, sends `SELECT 1`
// through curl and the bundled OpenSSL. An OpenSSL ex_data index for SSL_CTX objects sets two callbacks on each SSL_CTX
// that curl makes: one reads the ClientHello that the driver sends, the other the version and the group at the end of
// the handshake. They only read: the driver sets no callbacks of its own (curl sets a message callback only for
// CURLOPT_VERBOSE).
//
// Linux and macOS only: on Windows, curl uses Schannel.

#include "driver/connection.h"
#include "driver/environment.h"
#include "driver/statement.h"
#include "driver/test/gtest_env.h"

#include <openssl/bio.h>
#include <openssl/crypto.h>
#include <openssl/ssl.h>
#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace {

// The code point of the group in the TLS Supported Groups registry of IANA.
constexpr std::size_t X25519MLKEM768 = 0x11EC;

// A big-endian reader of a TLS message (RFC 8446, section 3).
class Reader {
public:
    Reader() = default;
    Reader(const unsigned char * data_, std::size_t size_) : data(data_), size(size_) {}

    bool empty() const { return pos == size; }

    bool read(std::size_t bytes, std::size_t & value) {
        if (bytes > size - pos)
            return false;
        value = 0;
        for (std::size_t i = 0; i < bytes; ++i)
            value = (value << 8) | data[pos++];
        return true;
    }

    bool skip(std::size_t bytes) {
        if (bytes > size - pos)
            return false;
        pos += bytes;
        return true;
    }

    // A vector with a length of `length_bytes` bytes in front of it.
    bool vector(std::size_t length_bytes, Reader & content) {
        std::size_t length = 0;
        if (!read(length_bytes, length) || length > size - pos)
            return false;
        content = Reader(data + pos, length);
        pos += length;
        return true;
    }

private:
    const unsigned char * data = nullptr;
    std::size_t size = 0;
    std::size_t pos = 0;
};

// Whether a ClientHello (the handshake message, with its header) lists `group` in its supported_groups extension
// (RFC 8446, sections 4.1.2 and 4.2.7).
bool offersGroup(const unsigned char * data, std::size_t size, std::size_t group) {
    Reader message(data, size);
    Reader hello;
    Reader ignored;
    Reader extensions;
    std::size_t type = 0;
    if (!message.read(1, type) || type != SSL3_MT_CLIENT_HELLO || !message.vector(3, hello))
        return false;
    if (!hello.skip(2 + 32)            // legacy_version, random
        || !hello.vector(1, ignored)   // legacy_session_id
        || !hello.vector(2, ignored)   // cipher_suites
        || !hello.vector(1, ignored)   // legacy_compression_methods
        || !hello.vector(2, extensions))
        return false;

    while (!extensions.empty()) {
        std::size_t extension_type = 0;
        Reader extension;
        if (!extensions.read(2, extension_type) || !extensions.vector(2, extension))
            return false;
        if (extension_type != TLSEXT_TYPE_supported_groups)
            continue;

        Reader groups;
        if (!extension.vector(2, groups))
            return false;
        while (!groups.empty()) {
            std::size_t id = 0;
            if (!groups.read(2, id))
                return false;
            if (id == group)
                return true;
        }
        return false;
    }
    return false;
}

struct Handshake {
    bool hybrid_offered = false; // the ClientHello lists X25519MLKEM768
    std::string version;         // SSL_get_version()
    std::string group;           // SSL_get0_group_name()
};

std::mutex handshakes_mutex;
std::map<const SSL *, Handshake> started_handshakes; // a ClientHello was sent, the handshake did not finish yet
std::vector<Handshake> finished_handshakes;

void onMessage(int write_p, int, int content_type, const void * buf, std::size_t len, SSL * ssl, void *) {
    const auto * data = static_cast<const unsigned char *>(buf);
    if (!write_p || content_type != SSL3_RT_HANDSHAKE || len == 0 || data[0] != SSL3_MT_CLIENT_HELLO)
        return;
    const bool offered = offersGroup(data, len, X25519MLKEM768);
    std::lock_guard lock(handshakes_mutex);
    started_handshakes[ssl].hybrid_offered = offered; // after a HelloRetryRequest, the second ClientHello
}

void onInfo(const SSL * ssl, int where, int) {
    if (!(where & SSL_CB_HANDSHAKE_DONE))
        return;
    std::lock_guard lock(handshakes_mutex);
    const auto it = started_handshakes.find(ssl);
    if (it == started_handshakes.end())
        return;
    Handshake handshake = it->second;
    started_handshakes.erase(it);
    handshake.version = SSL_get_version(ssl);
    const char * group = SSL_get0_group_name(const_cast<SSL *>(ssl));
    handshake.group = (group ? group : "");
    finished_handshakes.push_back(handshake);
}

void onNewContext(void * parent, void *, CRYPTO_EX_DATA *, int, long, void *) {
    auto * context = static_cast<SSL_CTX *>(parent);
    SSL_CTX_set_msg_callback(context, onMessage);
    SSL_CTX_set_info_callback(context, onInfo);
}

// Whether a ClientHello of a new SSL_CTX of the bundled OpenSSL lists X25519MLKEM768. Its groups are the default
// groups of the library, or the Groups of the system_default section of the OpenSSL configuration
// (/etc/ssl/openssl.cnf, or OPENSSL_CONF), for the driver too. The ClientHello goes to a memory BIO, not to a server.
// Empty if the callbacks did not see it.
std::optional<bool> libraryOffersTheHybridGroup() {
    std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> context(SSL_CTX_new(TLS_client_method()), &SSL_CTX_free);
    if (!context)
        return std::nullopt;
    std::unique_ptr<SSL, decltype(&SSL_free)> ssl(SSL_new(context.get()), &SSL_free);
    BIO * read_bio = BIO_new(BIO_s_mem());
    BIO * write_bio = BIO_new(BIO_s_mem());
    if (!ssl || !read_bio || !write_bio) {
        BIO_free(read_bio);
        BIO_free(write_bio);
        return std::nullopt;
    }
    SSL_set_bio(ssl.get(), read_bio, write_bio);
    SSL_set_connect_state(ssl.get());
    SSL_do_handshake(ssl.get()); // sends the ClientHello, then waits for the server, which never answers

    std::lock_guard lock(handshakes_mutex);
    const auto it = started_handshakes.find(ssl.get());
    if (it == started_handshakes.end())
        return std::nullopt;
    const bool offered = it->second.hybrid_offered;
    started_handshakes.erase(it);
    return offered;
}

// `<provider>/<region>` of a Cloud host name `<id>.<region>.<provider>.clickhouse.cloud`, else "unknown" (also for the
// PrivateLink names, which have one more label).
std::string cloudOf(std::string host) {
    for (auto & c : host) {
        if (c >= 'A' && c <= 'Z') // host names are case-insensitive
            c = static_cast<char>(c - 'A' + 'a');
    }
    if (!host.empty() && host.back() == '.') // a fully qualified name
        host.pop_back();

    static const std::string suffix = ".clickhouse.cloud";
    if (host.size() <= suffix.size() || host.compare(host.size() - suffix.size(), suffix.size(), suffix) != 0)
        return "unknown";

    std::vector<std::string> labels{""};
    for (const char c : host.substr(0, host.size() - suffix.size())) {
        if (c == '.')
            labels.emplace_back();
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')
            labels.back() += c;
        else
            return "unknown";
    }
    if (labels.size() != 3 || labels[0].empty() || labels[1].empty() || labels[2].empty())
        return "unknown";
    return labels[2] + "/" + labels[1];
}

// An error message of the driver that is safe for the log: without the host name, and without the body of an error
// response of the server (it can name the user and the identity provider).
std::string safeError(std::string text, const std::string & host) {
    static const std::string body_marker = "Received error:";
    if (const auto pos = text.find(body_marker); pos != std::string::npos)
        text = text.substr(0, pos) + "(the response body is left out)";

    static const std::string placeholder = "<host>";
    if (!host.empty()) {
        for (auto pos = text.find(host); pos != std::string::npos; pos = text.find(host, pos + placeholder.size()))
            text.replace(pos, host.size(), placeholder);
    }
    return text;
}

// The name of the group as in the PQ-TLS lines of the other clients: OpenSSL reports X25519 as "x25519".
std::string groupName(const std::string & group) {
    if (group.empty())
        return "unknown";
    if (group == "x25519")
        return "X25519";
    return group;
}

} // namespace

class TLSHandshakeTest
    : public ::testing::Test
{
protected:
    static void SetUpTestSuite() {
        static const int index = CRYPTO_get_ex_new_index(CRYPTO_EX_INDEX_SSL_CTX, 0, nullptr, onNewContext, nullptr, nullptr);
        ASSERT_GE(index, 0) << "CRYPTO_get_ex_new_index() failed";
    }
};

TEST_F(TLSHandshakeTest, UsesTLS13AndOffersTheHybridGroup) {
    const char * enabled = std::getenv("CH_ODBC_TEST_TLS_HANDSHAKE");
    if (enabled == nullptr || std::string(enabled) != "1")
        GTEST_SKIP() << "CH_ODBC_TEST_TLS_HANDSHAKE is not 1";
    const std::string strict_value = (std::getenv("CH_EXPECT_HYBRID_KEX") ? std::getenv("CH_EXPECT_HYBRID_KEX") : "");
    ASSERT_TRUE(strict_value.empty() || strict_value == "0" || strict_value == "1")
        << "CH_EXPECT_HYBRID_KEX must be empty, 0 or 1, not " << strict_value;
    const bool strict = (strict_value == "1");

    {
        std::lock_guard lock(handshakes_mutex);
        finished_handshakes.clear();
    }

    // A DSN can turn VerifyConnectionEarly on: then the connect would send a request before the test knows the host name,
    // which it removes from the error messages. With it off, the handshake happens at the `SELECT 1` below.
    Environment environment{Driver::getInstance()};
    Connection connection{environment};
    try {
        connection.connect("DSN={" + TestEnvironment::getInstance().getDSN() + "};VerifyConnectionEarly=no");
    }
    catch (const std::exception &) {
        FAIL() << "the connect with the DSN failed (the message is left out: it can name the server)";
    }

    const auto uri = connection.getUri();
    if (uri.getScheme() != "https")
        GTEST_SKIP() << "the DSN does not use https";
    const auto host = uri.getHost();
    const auto cloud = cloudOf(host);

    const auto library_offers_hybrid = libraryOffersTheHybridGroup();
    ASSERT_TRUE(library_offers_hybrid.has_value()) << "the callbacks did not see the ClientHello of a new SSL_CTX";

    try {
        auto & statement = connection.allocateChild<Statement>();
        try {
            statement.executeQuery("SELECT 1");
        }
        catch (...) {
            statement.deallocateSelf();
            throw;
        }
        statement.deallocateSelf();
    }
    catch (const std::exception & e) {
        FAIL() << "SELECT 1 failed: " << safeError(e.what(), host);
    }

    std::vector<Handshake> handshakes;
    {
        std::lock_guard lock(handshakes_mutex);
        handshakes.swap(finished_handshakes);
    }
    ASSERT_FALSE(handshakes.empty()) << "the callbacks saw no finished TLS handshake of the driver";

    const std::string stack = "OpenSSL " + std::to_string(OPENSSL_version_major()) + "." +
        std::to_string(OPENSSL_version_minor()) + "." + std::to_string(OPENSSL_version_patch());
    const bool openssl_has_hybrid_groups =
        (OPENSSL_version_major() > 3 || (OPENSSL_version_major() == 3 && OPENSSL_version_minor() >= 5));

    for (const auto & handshake : handshakes) {
        std::string hybrid_support = "yes";
        if (!handshake.hybrid_offered) {
            if (*library_offers_hybrid)
                hybrid_support = "no:not-offered-by-the-driver";
            else if (!openssl_has_hybrid_groups)
                hybrid_support = "no:openssl-before-3.5";
            else
                hybrid_support = "no:not-in-the-groups-of-the-openssl-configuration";
        }

        std::cout << "PQ-TLS protocol=https tls=" << handshake.version << " group=" << groupName(handshake.group)
                  << " hybrid_support=" << hybrid_support << " stack=" << stack << " cloud=" << cloud
                  << " strict=" << (strict ? 1 : 0) << std::endl;

        if (strict && openssl_has_hybrid_groups) {
            EXPECT_EQ(groupName(handshake.group), "X25519MLKEM768") << "CH_EXPECT_HYBRID_KEX=1, hybrid_support=" << hybrid_support;
        }

        EXPECT_EQ(handshake.version, "TLSv1.3");
        // The driver offers the groups of the bundled OpenSSL: it does not stop the hybrid key exchange.
        if (*library_offers_hybrid) {
            EXPECT_TRUE(handshake.hybrid_offered) << "the bundled OpenSSL offers X25519MLKEM768, the driver does not";
        }
    }

    if (strict && !openssl_has_hybrid_groups) {
        GTEST_SKIP() << "CH_EXPECT_HYBRID_KEX=1, but " << stack << " has no hybrid groups";
    }
}

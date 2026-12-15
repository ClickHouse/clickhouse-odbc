// The TLS handshake of the driver with the server of the test DSN: the TLS version, the key exchange group, and
// whether the driver offers the hybrid post-quantum group X25519MLKEM768.
//
// The test skips unless CH_ODBC_TEST_TLS_HANDSHAKE=1, and then fails unless the DSN uses https.
// test/run_cloud_tests.sh sets the variable for the Cloud steps of .github/workflows/Linux.yml and macOS.yml, and checks
// the PQ-TLS lines of the test. The test fails unless the handshake uses a hybrid post-quantum group: the driver bundles
// OpenSSL 3.5, which offers X25519MLKEM768 by default. A service that is still classical fails it, until the Cloud
// rollout of X25519MLKEM768 reaches the service; the rollout is per connection, so a run can fail and the next one pass.
// A table in the test (expectedHybridSupport) gives the hybrid support of the bundled OpenSSL by its version, and the
// test fails when the library does not agree with it.
//
// The other tests of this program call the driver library through the Driver Manager, and a test cannot reach the
// copy of curl and OpenSSL in that library. So this test connects with the Connection class of the driver, which is
// linked into this program (as in connection_ut.cpp): the same code, with the settings of the DSN, sends `SELECT 1`
// through curl and the bundled OpenSSL. OpenSSL ex_data indexes set two callbacks on each SSL_CTX that curl makes: one
// reads the ClientHello that the driver sends, the other the version and the group at the end of the handshake. They
// only read: the driver sets no callbacks of its own (curl sets a message callback only for CURLOPT_VERBOSE).
//
// The driver must offer the same groups and key shares, in the same order, as a new SSL_CTX of the bundled OpenSSL. So
// the negotiated group is one of those key shares (X25519MLKEM768 and X25519 with the default settings), or the group
// that the server asks for in a HelloRetryRequest, and a classical service passes. A fixed group list, or a list that
// changes the Groups of the OpenSSL configuration, fails also when the service is classical. The test makes one query,
// and requires one TLS connection for it. The reference ClientHello comes from a new process that runs no driver code
// (tls_client_hello.cpp), with the environment that this program got from its parent: a group setting that the driver
// code makes for its process (an OpenSSL configuration that it loads, or an OPENSSL_CONF that it sets, also in a static
// initializer) changes a new SSL_CTX of this process too, but not the reference. Both processes read the same OpenSSL
// configuration file, so a driver that ignores the Groups of the configuration needs a test that sets them before the
// first connection of its process.
//
// Linux and macOS only: on Windows, curl uses Schannel.

#include "driver/connection.h"
#include "driver/environment.h"
#include "driver/statement.h"
#include "driver/test/gtest_env.h"

#include <openssl/crypto.h>
#include <openssl/ssl.h>
#include <gtest/gtest.h>

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#    include <sys/sysctl.h>
#endif

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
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

// The groups that a ClientHello offers: its supported_groups and key_share extensions (RFC 8446, sections 4.2.7 and
// 4.2.8), in their order.
struct Offer {
    std::vector<std::size_t> groups;
    std::vector<std::size_t> key_shares;

    bool operator==(const Offer &) const = default;
};

// The groups of a ClientHello (the handshake message, with its header). Empty if it cannot be read.
std::optional<Offer> offerOf(const unsigned char * data, std::size_t size) {
    Reader message(data, size);
    Reader hello;
    Reader ignored;
    Reader extensions;
    std::size_t type = 0;
    if (!message.read(1, type) || type != SSL3_MT_CLIENT_HELLO || !message.vector(3, hello))
        return std::nullopt;
    if (!hello.skip(2 + 32)            // legacy_version, random
        || !hello.vector(1, ignored)   // legacy_session_id
        || !hello.vector(2, ignored)   // cipher_suites
        || !hello.vector(1, ignored)   // legacy_compression_methods
        || !hello.vector(2, extensions))
        return std::nullopt;

    Offer offer;
    while (!extensions.empty()) {
        std::size_t extension_type = 0;
        Reader extension;
        if (!extensions.read(2, extension_type) || !extensions.vector(2, extension))
            return std::nullopt;

        if (extension_type == TLSEXT_TYPE_supported_groups) {
            Reader groups;
            if (!extension.vector(2, groups))
                return std::nullopt;
            while (!groups.empty()) {
                std::size_t id = 0;
                if (!groups.read(2, id))
                    return std::nullopt;
                offer.groups.push_back(id);
            }
        }
        else if (extension_type == TLSEXT_TYPE_key_share) {
            Reader shares;
            if (!extension.vector(2, shares))
                return std::nullopt;
            while (!shares.empty()) {
                std::size_t id = 0;
                if (!shares.read(2, id) || !shares.vector(2, ignored))
                    return std::nullopt;
                offer.key_shares.push_back(id);
            }
        }
    }
    return offer;
}

bool offersGroup(const Offer & offer, std::size_t group) {
    return std::find(offer.groups.begin(), offer.groups.end(), group) != offer.groups.end();
}

// The names of the groups of the default list of OpenSSL 3.5, for the failure messages; other groups as code points.
std::string groupList(const std::vector<std::size_t> & ids) {
    static const std::map<std::size_t, std::string> names{
        {0x11EB, "SecP256r1MLKEM768"}, {0x11EC, "X25519MLKEM768"}, {0x11ED, "SecP384r1MLKEM1024"}, {0x001D, "X25519"},
        {0x001E, "X448"}, {0x0017, "secp256r1"}, {0x0018, "secp384r1"}, {0x0019, "secp521r1"}, {0x0100, "ffdhe2048"},
        {0x0101, "ffdhe3072"}, {0x0102, "ffdhe4096"}, {0x0103, "ffdhe6144"}, {0x0104, "ffdhe8192"}};
    std::string list;
    for (const auto id : ids) {
        if (!list.empty())
            list += ":";
        if (const auto it = names.find(id); it != names.end()) {
            list += it->second;
        }
        else {
            char code[8];
            std::snprintf(code, sizeof(code), "0x%04zx", id);
            list += code;
        }
    }
    return "[" + list + "]";
}

std::string offerText(const Offer & offer) {
    return "supported_groups " + groupList(offer.groups) + ", key_share " + groupList(offer.key_shares);
}

// One TLS connection: it sent a ClientHello.
struct Handshake {
    std::optional<Offer> offer; // of the first ClientHello (after a HelloRetryRequest, the client sends a second one)
    bool finished = false;
    std::string version;        // SSL_get_version()
    std::string group;          // SSL_get0_group_name()
};

std::mutex handshakes_mutex;
std::vector<Handshake> handshakes;                 // in the order of their first ClientHello
std::map<const SSL *, std::size_t> live_handshakes; // the SSL object of a connection -> its index in `handshakes`

void onMessage(int write_p, int, int content_type, const void * buf, std::size_t len, SSL * ssl, void *) {
    const auto * data = static_cast<const unsigned char *>(buf);
    if (!write_p || content_type != SSL3_RT_HANDSHAKE || len == 0 || data[0] != SSL3_MT_CLIENT_HELLO)
        return;
    std::lock_guard lock(handshakes_mutex);
    if (live_handshakes.find(ssl) != live_handshakes.end())
        return; // the second ClientHello, after a HelloRetryRequest
    live_handshakes[ssl] = handshakes.size();
    handshakes.emplace_back().offer = offerOf(data, len);
}

void onInfo(const SSL * ssl, int where, int) {
    if (!(where & SSL_CB_HANDSHAKE_DONE))
        return;
    std::lock_guard lock(handshakes_mutex);
    const auto it = live_handshakes.find(ssl);
    if (it == live_handshakes.end() || handshakes[it->second].finished)
        return;
    auto & handshake = handshakes[it->second];
    handshake.finished = true;
    handshake.version = SSL_get_version(ssl);
    const char * group = SSL_get0_group_name(const_cast<SSL *>(ssl));
    handshake.group = (group ? group : "");
}

void onNewContext(void * parent, void *, CRYPTO_EX_DATA *, int, long, void *) {
    auto * context = static_cast<SSL_CTX *>(parent);
    SSL_CTX_set_msg_callback(context, onMessage);
    SSL_CTX_set_info_callback(context, onInfo);
}

// A new SSL object can have the address of one that was freed: it is a new connection.
void onNewSsl(void * parent, void *, CRYPTO_EX_DATA *, int, long, void *) {
    std::lock_guard lock(handshakes_mutex);
    live_handshakes.erase(static_cast<const SSL *>(parent));
}

std::vector<Handshake> takeHandshakes() {
    std::lock_guard lock(handshakes_mutex);
    live_handshakes.clear();
    return std::exchange(handshakes, {});
}

// The environment that this program got from its parent, from the memory of the process where exec put it (Linux:
// /proc/self/environ; macOS: KERN_PROCARGS2): setenv() does not change it, also when driver code calls it in a static
// initializer that runs before the code of this file. Empty, with the reason in `error`, if it cannot be read.
std::optional<std::vector<std::string>> parentEnvironment(std::string & error) {
    std::string block; // the variables, each with a NUL after it
#if defined(__APPLE__)
    int argmax = 0;
    std::size_t size = sizeof(argmax);
    int argmax_name[] = {CTL_KERN, KERN_ARGMAX};
    if (sysctl(argmax_name, 2, &argmax, &size, nullptr, 0) != 0) {
        error = std::string("sysctl(KERN_ARGMAX) failed: ") + std::strerror(errno);
        return std::nullopt;
    }
    if (argmax <= 0) {
        error = "sysctl(KERN_ARGMAX) gave no size";
        return std::nullopt;
    }
    std::vector<char> arguments(static_cast<std::size_t>(argmax));
    size = arguments.size();
    int arguments_name[] = {CTL_KERN, KERN_PROCARGS2, static_cast<int>(getpid())};
    int argc = 0;
    if (sysctl(arguments_name, 3, arguments.data(), &size, nullptr, 0) != 0) {
        error = std::string("sysctl(KERN_PROCARGS2) failed: ") + std::strerror(errno);
        return std::nullopt;
    }
    if (size < sizeof(argc)) {
        error = "sysctl(KERN_PROCARGS2) gave no data";
        return std::nullopt;
    }
    // argc, the path of the executable, NULs, the argc arguments, then the variables, up to an empty string. The strings
    // that exec adds for the system ("apple" strings: ptr_munge=..., stack_guard=...) can follow the variables with no
    // empty string: then the reference program gets them as variables too, which does not change its ClientHello.
    std::memcpy(&argc, arguments.data(), sizeof(argc));
    std::size_t pos = sizeof(argc);
    while (pos < size && arguments[pos] != '\0')
        ++pos;
    while (pos < size && arguments[pos] == '\0')
        ++pos;
    for (int i = 0; i < argc && pos < size; ++i) {
        while (pos < size && arguments[pos] != '\0')
            ++pos;
        ++pos;
    }
    std::size_t end = pos;
    while (end < size && arguments[end] != '\0') {
        while (end < size && arguments[end] != '\0')
            ++end;
        ++end;
    }
    if (pos < size)
        block.assign(arguments.data() + pos, std::min(end, size) - pos);
#else
    const int file = open("/proc/self/environ", O_RDONLY | O_CLOEXEC);
    if (file < 0) {
        error = std::string("cannot open /proc/self/environ: ") + std::strerror(errno);
        return std::nullopt;
    }
    char buffer[4096];
    for (;;) {
        const auto count = read(file, buffer, sizeof(buffer));
        if (count > 0) {
            block.append(buffer, static_cast<std::size_t>(count));
        }
        else if (count == 0) {
            break;
        }
        else if (errno != EINTR) {
            error = std::string("cannot read /proc/self/environ: ") + std::strerror(errno);
            close(file);
            return std::nullopt;
        }
    }
    close(file);
#endif
    std::vector<std::string> variables;
    for (std::size_t begin = 0; begin < block.size();) {
        auto end = block.find('\0', begin);
        if (end == std::string::npos)
            end = block.size();
        if (end > begin && block.find('=', begin) < end)
            variables.emplace_back(block, begin, end - begin);
        begin = end + 1;
    }
    return variables;
}

// The output of tls_client_hello.cpp.
struct Reference {
    Offer offer;               // of a new SSL_CTX of the bundled OpenSSL
    bool hybrid_group = false; // the bundled OpenSSL has X25519MLKEM768, whatever the OpenSSL configuration says
};

std::optional<std::vector<unsigned char>> fromHex(const std::string & hex) {
    const auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        return -1;
    };
    if (hex.size() % 2 != 0)
        return std::nullopt;
    std::vector<unsigned char> bytes;
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        const int high = digit(hex[i]);
        const int low = digit(hex[i + 1]);
        if (high < 0 || low < 0)
            return std::nullopt;
        bytes.push_back(static_cast<unsigned char>(high * 16 + low));
    }
    return bytes;
}

// Runs tls_client_hello.cpp with the environment that this program got from its parent. Empty, with the reason in
// `error`, if it cannot be run or read.
std::optional<Reference> referenceOf(std::string & error) {
    auto variables = parentEnvironment(error);
    if (!variables)
        return std::nullopt;

    int out[2];
    if (pipe(out) != 0) {
        error = std::string("pipe() failed: ") + std::strerror(errno);
        return std::nullopt;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, out[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&actions, out[0]);
    posix_spawn_file_actions_addclose(&actions, out[1]);

    std::string path = CH_ODBC_TEST_TLS_CLIENT_HELLO;
    std::vector<char *> argv{path.data(), nullptr};
    std::vector<char *> envp;
    for (auto & variable : *variables)
        envp.push_back(variable.data());
    envp.push_back(nullptr);

    pid_t pid = 0;
    const int rc = posix_spawn(&pid, path.c_str(), &actions, nullptr, argv.data(), envp.data());
    posix_spawn_file_actions_destroy(&actions);
    close(out[1]);
    if (rc != 0) {
        close(out[0]);
        error = "cannot run " + path + ": " + std::strerror(rc);
        return std::nullopt;
    }

    std::string output;
    char buffer[4096];
    for (;;) {
        const auto count = read(out[0], buffer, sizeof(buffer));
        if (count > 0)
            output.append(buffer, static_cast<std::size_t>(count));
        else if (count == 0 || errno != EINTR)
            break;
    }
    close(out[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (WIFSIGNALED(status)) {
        error = path + " was stopped by signal " + std::to_string(WTERMSIG(status));
        return std::nullopt;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        error = path + " failed (exit status " + std::to_string(WIFEXITED(status) ? WEXITSTATUS(status) : -1) + ")";
        return std::nullopt;
    }

    std::optional<std::vector<unsigned char>> client_hello;
    std::optional<bool> hybrid_group;
    std::size_t begin = 0;
    while (begin < output.size()) {
        auto end = output.find('\n', begin);
        if (end == std::string::npos)
            end = output.size();
        const auto line = output.substr(begin, end - begin);
        begin = end + 1;
        if (line.rfind("client_hello ", 0) == 0)
            client_hello = fromHex(line.substr(std::string("client_hello ").size()));
        else if (line == "hybrid_group 0" || line == "hybrid_group 1")
            hybrid_group = (line.back() == '1');
    }
    std::optional<Offer> offer;
    if (client_hello)
        offer = offerOf(client_hello->data(), client_hello->size());
    if (!offer || !hybrid_group) {
        error = "cannot read the output of " + path;
        return std::nullopt;
    }
    return Reference{*offer, *hybrid_group};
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

std::string toLower(std::string text) {
    for (auto & c : text) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

// An error message of the driver that is safe for the log: without the text of the server (the body of an error
// response, or an exception in the response: it can name the user and the identity provider), without URLs, and
// without host names: the host of the DSN (in any case), and every name with a dot (a redirect target, a certificate
// name, an address).
std::string safeError(std::string text, const std::string & host) {
    for (const std::string marker : {"Received error:", "ClickHouse exception:"}) {
        if (const auto pos = text.find(marker); pos != std::string::npos)
            text = text.substr(0, pos + marker.size()) + " (the text of the server is left out)";
    }

    const auto lower_host = toLower(host);
    if (!lower_host.empty()) {
        for (auto pos = toLower(text).find(lower_host); pos != std::string::npos;
             pos = toLower(text).find(lower_host, pos + std::string("<host>").size()))
            text.replace(pos, lower_host.size(), "<host>");
    }

    // A URL up to the next space or quote, then each run of name characters with a dot inside it.
    const auto is_url_char = [](char c) { return c != ' ' && c != '\n' && c != '\'' && c != '"'; };
    const auto is_name_char = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '*';
    };
    std::string result;
    for (std::size_t pos = 0; pos < text.size();) {
        if (text.compare(pos, 3, "://") == 0) {
            // "<scheme>://...": the scheme is already in `result`; drop it and the rest of the URL.
            while (!result.empty() && ((result.back() >= 'a' && result.back() <= 'z') || (result.back() >= 'A' && result.back() <= 'Z')))
                result.pop_back();
            for (pos += 3; pos < text.size() && is_url_char(text[pos]); ++pos) {
            }
            result += "<url>";
            continue;
        }
        if (!is_name_char(text[pos])) {
            result += text[pos++];
            continue;
        }
        auto end = pos;
        while (end < text.size() && is_name_char(text[end]))
            ++end;
        auto name_end = end;
        while (name_end > pos && text[name_end - 1] == '.') // a full stop after a word
            --name_end;
        const auto name = text.substr(pos, name_end - pos);
        if (name.find('.') != std::string::npos && name.front() != '.')
            result += "<host>";
        else
            result += name;
        result += text.substr(name_end, end - name_end);
        pos = end;
    }
    return result;
}

// The hybrid support of the bundled OpenSSL, by its version: "yes", or "no:<reason>". OpenSSL has X25519MLKEM768, and
// offers it by default, from 3.5. When the bundled OpenSSL changes in a way that this table does not know (a backport
// of the group, or a build without it), the test fails: then update the table.
std::string expectedHybridSupport(unsigned major, unsigned minor) {
    if (major > 3 || (major == 3 && minor >= 5))
        return "yes";
    return "no:openssl-before-3.5";
}

// The hybrid post-quantum groups of OpenSSL (SSL_get0_group_name()).
bool isHybridGroup(const std::string & group) {
    return group == "X25519MLKEM768" || group == "SecP256r1MLKEM768" || group == "SecP384r1MLKEM1024";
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
        static const int context_index = CRYPTO_get_ex_new_index(CRYPTO_EX_INDEX_SSL_CTX, 0, nullptr, onNewContext, nullptr, nullptr);
        ASSERT_GE(context_index, 0) << "CRYPTO_get_ex_new_index() failed";
        static const int ssl_index = CRYPTO_get_ex_new_index(CRYPTO_EX_INDEX_SSL, 0, nullptr, onNewSsl, nullptr, nullptr);
        ASSERT_GE(ssl_index, 0) << "CRYPTO_get_ex_new_index() failed";
    }
};

TEST_F(TLSHandshakeTest, UsesTLS13AndOffersTheHybridGroup) {
    const char * enabled = std::getenv("CH_ODBC_TEST_TLS_HANDSHAKE");
    if (enabled == nullptr || std::string(enabled) != "1")
        GTEST_SKIP() << "CH_ODBC_TEST_TLS_HANDSHAKE is not 1";

    const unsigned major = OPENSSL_version_major();
    const unsigned minor = OPENSSL_version_minor();
    const auto expected_support = expectedHybridSupport(major, minor);
    const bool expect_hybrid = (expected_support == "yes");

    std::string reference_error;
    const auto reference = referenceOf(reference_error);
    ASSERT_TRUE(reference.has_value()) << "no reference ClientHello: " << reference_error;
    const bool reference_offers_hybrid = offersGroup(reference->offer, X25519MLKEM768);

    // A DSN can turn VerifyConnectionEarly on: then the connect would send a request before the test knows the host name,
    // which it removes from the error messages. With it off, the handshake happens at the `SELECT 1` below. DriverLog=no:
    // the driver log has the host name. (The driver code of this program has its own Driver object, so the log of the
    // driver library for the other tests does not change.)
    Environment environment{Driver::getInstance()};
    Connection connection{environment};
    try {
        connection.connect("DSN={" + TestEnvironment::getInstance().getDSN() + "};VerifyConnectionEarly=no;DriverLog=no");
    }
    catch (const std::exception &) {
        FAIL() << "the connect with the DSN failed (the message is left out: it can name the server)";
    }

    const auto uri = connection.getUri();
    ASSERT_EQ(uri.getScheme(), "https") << "CH_ODBC_TEST_TLS_HANDSHAKE=1, but the DSN does not use https";
    const auto host = uri.getHost();
    const auto cloud = cloudOf(host);

    // The deadline of the connect and the TLS handshake is the Timeout of the DSN (CURLOPT_CONNECTTIMEOUT, 30 s by
    // default); the Cloud DSNs do not set it. The driver does not send a failed request again (Statement::sendParamSet),
    // so a stalled handshake fails in one deadline.
    takeHandshakes(); // only the TLS connections of the query
    std::string query_error;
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
        query_error = safeError(e.what(), host);
    }
    const auto handshakes = takeHandshakes();

    const std::string stack = "OpenSSL " + std::to_string(major) + "." + std::to_string(minor) + "." +
        std::to_string(OPENSSL_version_patch());

    // The lines first: a failure below must not hide the handshake.
    for (const auto & handshake : handshakes) {
        if (!handshake.finished)
            continue;
        const bool hybrid_offered = (handshake.offer && offersGroup(*handshake.offer, X25519MLKEM768));
        std::string hybrid_support = expected_support;
        if (expect_hybrid && !hybrid_offered) {
            if (reference_offers_hybrid)
                hybrid_support = "no:not-offered-by-the-driver";
            else if (!reference->hybrid_group)
                hybrid_support = "no:not-in-the-bundled-openssl";
            else
                hybrid_support = "no:not-in-the-groups-of-the-openssl-configuration";
        }
        std::cout << "PQ-TLS protocol=https tls=" << handshake.version << " group=" << groupName(handshake.group)
                  << " hybrid_support=" << hybrid_support << " stack=" << stack << " cloud=" << cloud
                  << " strict=1" << std::endl; // the hybrid check is always on
    }

    EXPECT_TRUE(query_error.empty()) << "SELECT 1 failed: " << query_error;

    // One TLS connection for one query: a driver that connects with a classical group first, or that tries again with
    // other settings, fails here.
    ASSERT_EQ(handshakes.size(), 1u) << "the driver made " << handshakes.size() << " TLS connections for one query";
    const auto & handshake = handshakes.front();
    ASSERT_TRUE(handshake.finished) << "the TLS handshake did not finish";
    ASSERT_TRUE(handshake.offer.has_value()) << "the callbacks did not read the ClientHello of the driver";

    EXPECT_EQ(handshake.version, "TLSv1.3");
    // The driver does not change the groups of the bundled OpenSSL: it does not stop the hybrid key exchange. With no
    // Groups in the OpenSSL configuration (the CI hosts), it sends key shares for X25519MLKEM768 and X25519.
    EXPECT_TRUE(*handshake.offer == reference->offer)
        << "the driver offers " << offerText(*handshake.offer) << "; a new SSL_CTX of the bundled OpenSSL in a new "
        << "process offers " << offerText(reference->offer);

    // The table and the bundled OpenSSL agree.
    EXPECT_EQ(reference->hybrid_group, expect_hybrid)
        << "the table of this test says hybrid_support=" << expected_support << " for OpenSSL " << major << "." << minor
        << ", but the bundled OpenSSL " << (reference->hybrid_group ? "has" : "does not have")
        << " X25519MLKEM768: update expectedHybridSupport()";

    if (expect_hybrid) {
        EXPECT_TRUE(isHybridGroup(handshake.group))
            << "the TLS handshake used " << groupName(handshake.group) << ", not a hybrid post-quantum group: the "
            << "service is still classical, or the driver does not offer the hybrid group";
    }
    else {
        EXPECT_FALSE(isHybridGroup(handshake.group))
            << "the TLS handshake used " << groupName(handshake.group) << ", but OpenSSL " << major << "." << minor
            << " has no hybrid support in the table of this test: update expectedHybridSupport()";
    }
}

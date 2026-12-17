// The driver uses the hybrid post-quantum group X25519MLKEM768 with a server that supports it.
//
// The test runs only with CH_ODBC_TEST_TLS_HANDSHAKE=1, which test/run_cloud_tests.sh sets for the Cloud DSNs. It
// sends `SELECT 1` and requires TLS 1.3 and X25519MLKEM768 for each TLS connection of the driver. The driver sets no
// TLS groups, so the bundled OpenSSL offers its default groups, with X25519MLKEM768 first (driver/test/openssl_ut.cpp).
// A Cloud service that does not select X25519MLKEM768 yet fails the test.
//
// The other tests of this program call the driver library through the Driver Manager, and a test cannot reach the
// curl and OpenSSL in that library. So this test connects with the Connection class of the driver, which is linked
// into this program (as in connection_ut.cpp): the same code sends the query through curl and the bundled OpenSSL. An
// OpenSSL ex_data index sets an info callback on each SSL_CTX that curl makes, which reads the TLS version and the
// group when a handshake ends.
//
// Linux and macOS only: on Windows, curl uses Schannel.

#include "driver/connection.h"
#include "driver/environment.h"
#include "driver/statement.h"
#include "driver/test/gtest_env.h"

#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <gtest/gtest.h>

#include <cstdlib>
#include <exception>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace {

struct Handshake {
    std::string version; // SSL_get_version()
    std::string group;   // SSL_get0_group_name()
};

std::mutex handshakes_mutex;
std::vector<Handshake> handshakes;

void onInfo(const SSL * ssl, int where, int) {
    if (!(where & SSL_CB_HANDSHAKE_DONE))
        return;
    const char * group = SSL_get0_group_name(const_cast<SSL *>(ssl));
    std::lock_guard lock(handshakes_mutex);
    handshakes.push_back({SSL_get_version(ssl), group ? group : ""});
}

void onNewContext(void * parent, void *, CRYPTO_EX_DATA *, int, long, void *) {
    SSL_CTX_set_info_callback(static_cast<SSL_CTX *>(parent), onInfo);
}

std::vector<Handshake> takeHandshakes() {
    std::lock_guard lock(handshakes_mutex);
    return std::exchange(handshakes, {});
}

} // namespace

TEST(TLSHandshakeTest, UsesTLS13AndTheHybridGroup) {
    const char * enabled = std::getenv("CH_ODBC_TEST_TLS_HANDSHAKE");
    if (enabled == nullptr || std::string(enabled) != "1")
        GTEST_SKIP() << "runs only with CH_ODBC_TEST_TLS_HANDSHAKE=1 (test/run_cloud_tests.sh sets it)";

    static const int context_index = CRYPTO_get_ex_new_index(CRYPTO_EX_INDEX_SSL_CTX, 0, nullptr, onNewContext, nullptr, nullptr);
    ASSERT_GE(context_index, 0) << "CRYPTO_get_ex_new_index() failed";
    takeHandshakes();

    // The test does not print the messages of the driver: they can name the server. DriverLog=no: the driver log names
    // it too.
    Environment environment{Driver::getInstance()};
    Connection connection{environment};
    bool connected = true;
    try {
        connection.connect("DSN={" + TestEnvironment::getInstance().getDSN() + "};DriverLog=no");
    }
    catch (const std::exception &) {
        connected = false;
    }
    const bool https = connected && connection.getUri().getScheme() == "https";

    bool query_failed = false;
    if (https) {
        auto & statement = connection.allocateChild<Statement>();
        try {
            statement.executeQuery("SELECT 1");
        }
        catch (const std::exception &) {
            query_failed = true;
        }
        statement.deallocateSelf();
    }
    const auto finished = takeHandshakes();

    // Not before the connection and the query: SSL_CTX_new() loads the OpenSSL configuration, and the driver must load
    // it first, as in an application.
    {
        std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> probe(SSL_CTX_new(TLS_client_method()), &SSL_CTX_free);
        ASSERT_NE(probe, nullptr) << "SSL_CTX_new() failed";
        const bool has_hybrid_group = (SSL_CTX_set1_groups_list(probe.get(), "X25519MLKEM768") == 1);
        ERR_clear_error();
        if (!has_hybrid_group)
            GTEST_SKIP() << "the bundled " << OpenSSL_version(OPENSSL_VERSION)
                         << " has no X25519MLKEM768 (OpenSSL has it from 3.5)";
    }

    ASSERT_TRUE(connected) << "the connect with the DSN failed";
    ASSERT_TRUE(https) << "the DSN does not use https";
    EXPECT_FALSE(query_failed) << "SELECT 1 failed";
    ASSERT_FALSE(finished.empty()) << "no TLS handshake of the driver finished";
    for (const auto & handshake : finished) {
        EXPECT_EQ(handshake.version, "TLSv1.3");
        EXPECT_EQ(handshake.group, "X25519MLKEM768")
            << "the server did not select the hybrid group, or the driver did not offer it";
    }
}

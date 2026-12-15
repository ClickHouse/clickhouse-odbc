#include <openssl/bio.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <gtest/gtest.h>

#include <iterator>
#include <memory>
#include <set>
#include <sstream>
#include <string>

// The bundled OpenSSL is built by contrib/openssl-cmake, from a source list, generated headers (opensslv.h,
// configuration.h, buildinf.h) and compile definitions that are kept up to date by hand. An OpenSSL update can
// leave one of them stale, and the library still builds and connects, so these tests check what the library
// reports at run time. CMake passes the values that it reads from contrib/openssl/VERSION.dat and
// contrib/openssl-cmake (driver/test/CMakeLists.txt).

namespace {

std::set<std::string> split(const std::string & names) {
    std::istringstream stream(names);
    return {std::istream_iterator<std::string>(stream), std::istream_iterator<std::string>()};
}

std::string missingFrom(const std::set<std::string> & names, const std::set<std::string> & from) {
    std::string result;
    for (const auto & name : names) {
        if (from.count(name) == 0)
            result += " " + name;
    }
    return result.empty() ? " (none)" : result;
}

std::string openSSLErrors() {
    std::string result;
    while (const auto code = ERR_get_error()) {
        char buffer[256];
        ERR_error_string_n(code, buffer, sizeof(buffer));
        result += std::string("\n") + buffer;
    }
    return result;
}

template <typename T, void (*Free)(T *)>
struct Deleter {
    void operator()(T * pointer) const {
        Free(pointer);
    }
};

using KeyPtr = std::unique_ptr<EVP_PKEY, Deleter<EVP_PKEY, EVP_PKEY_free>>;
using CertificatePtr = std::unique_ptr<X509, Deleter<X509, X509_free>>;
using ExtensionPtr = std::unique_ptr<X509_EXTENSION, Deleter<X509_EXTENSION, X509_EXTENSION_free>>;
using ContextPtr = std::unique_ptr<SSL_CTX, Deleter<SSL_CTX, SSL_CTX_free>>;
using SSLPtr = std::unique_ptr<SSL, Deleter<SSL, SSL_free>>;

const char * const host_name = "localhost";

// A self-signed certificate for host_name, made in memory.
bool makeCertificate(KeyPtr & key, CertificatePtr & certificate) {
    key.reset(EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "P-256"));
    certificate.reset(X509_new());
    if (!key || !certificate)
        return false;

    X509 * cert = certificate.get();
    X509_NAME * name = X509_get_subject_name(cert);
    if (!X509_set_version(cert, X509_VERSION_3) || !ASN1_INTEGER_set(X509_get_serialNumber(cert), 1)
        || !X509_gmtime_adj(X509_getm_notBefore(cert), -60) || !X509_gmtime_adj(X509_getm_notAfter(cert), 60 * 60)
        || !X509_set_pubkey(cert, key.get())
        || !X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char *>(host_name), -1, -1, 0)
        || !X509_set_issuer_name(cert, name))
        return false;

    X509V3_CTX context;
    X509V3_set_ctx_nodb(&context);
    X509V3_set_ctx(&context, cert, cert, nullptr, nullptr, 0);
    const std::string alt_name = std::string("DNS:") + host_name;
    ExtensionPtr extension(X509V3_EXT_nconf_nid(nullptr, &context, NID_subject_alt_name, alt_name.c_str()));
    return extension && X509_add_ext(cert, extension.get(), -1) && X509_sign(cert, key.get(), EVP_sha256()) > 0;
}

// One SSL_do_handshake step. Returns false if the handshake failed.
bool handshakeStep(SSL * ssl, bool & done) {
    const int result = SSL_do_handshake(ssl);
    if (result == 1) {
        done = true;
        return true;
    }
    const int error = SSL_get_error(ssl, result);
    return error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE;
}

// Runs the handshake of both ends: each step sends what the other end reads in its next step.
bool handshake(SSL * client, SSL * server) {
    bool client_done = false;
    bool server_done = false;
    for (int step = 0; step < 20 && !(client_done && server_done); ++step) {
        if (!client_done && !handshakeStep(client, client_done))
            return false;
        if (!server_done && !handshakeStep(server, server_done))
            return false;
    }
    return client_done && server_done;
}

// Writes data on one end and reads it on the other.
std::string transfer(SSL * from, SSL * to, const std::string & data) {
    if (SSL_write(from, data.data(), static_cast<int>(data.size())) != static_cast<int>(data.size()))
        return {};
    std::string received(data.size(), '\0');
    std::size_t size = 0;
    // In TLS 1.3, the client first reads the session tickets of the server.
    for (int step = 0; step < 20 && size < data.size(); ++step) {
        const int result = SSL_read(to, &received[size], static_cast<int>(data.size() - size));
        if (result > 0)
            size += result;
        else if (SSL_get_error(to, result) != SSL_ERROR_WANT_READ)
            break;
    }
    received.resize(size);
    return received;
}

struct Connection {
    ContextPtr client_context;
    ContextPtr server_context;
    SSLPtr client;
    SSLPtr server;
};

// A client and a server of one TLS version, connected by a BIO pair. The client trusts only the server's
// certificate, and checks it for expected_host.
bool connect(Connection & connection, int version, X509 * certificate, EVP_PKEY * key, const char * expected_host) {
    connection.client_context.reset(SSL_CTX_new(TLS_client_method()));
    connection.server_context.reset(SSL_CTX_new(TLS_server_method()));
    if (!connection.client_context || !connection.server_context)
        return false;
    for (SSL_CTX * context : {connection.client_context.get(), connection.server_context.get()}) {
        if (!SSL_CTX_set_min_proto_version(context, version) || !SSL_CTX_set_max_proto_version(context, version))
            return false;
    }
    if (!SSL_CTX_use_certificate(connection.server_context.get(), certificate)
        || !SSL_CTX_use_PrivateKey(connection.server_context.get(), key) || !SSL_CTX_check_private_key(connection.server_context.get())
        || !X509_STORE_add_cert(SSL_CTX_get_cert_store(connection.client_context.get()), certificate))
        return false;
    SSL_CTX_set_verify(connection.client_context.get(), SSL_VERIFY_PEER, nullptr);

    connection.client.reset(SSL_new(connection.client_context.get()));
    connection.server.reset(SSL_new(connection.server_context.get()));
    BIO * client_bio = nullptr;
    BIO * server_bio = nullptr;
    if (!connection.client || !connection.server || !BIO_new_bio_pair(&client_bio, 0, &server_bio, 0))
        return false;
    SSL_set_bio(connection.client.get(), client_bio, client_bio);
    SSL_set_bio(connection.server.get(), server_bio, server_bio);
    SSL_set_connect_state(connection.client.get());
    SSL_set_accept_state(connection.server.get());
    return SSL_set_tlsext_host_name(connection.client.get(), host_name) && SSL_set1_host(connection.client.get(), expected_host);
}

} // namespace

TEST(BundledOpenSSL, IsTheVersionOfTheSubmodule) {
    // contrib/openssl-cmake/common/include/openssl/opensslv.h is generated from contrib/openssl/VERSION.dat.
    // After an update of the submodule, a stale copy makes the library report the old version.
    std::string version = std::to_string(CH_ODBC_TEST_OPENSSL_VERSION_MAJOR) + "." + std::to_string(CH_ODBC_TEST_OPENSSL_VERSION_MINOR)
        + "." + std::to_string(CH_ODBC_TEST_OPENSSL_VERSION_PATCH);
    if (*CH_ODBC_TEST_OPENSSL_PRE_RELEASE_TAG)
        version += std::string("-") + CH_ODBC_TEST_OPENSSL_PRE_RELEASE_TAG;
    if (*CH_ODBC_TEST_OPENSSL_BUILD_METADATA)
        version += std::string("+") + CH_ODBC_TEST_OPENSSL_BUILD_METADATA;
    // OpenSSL 3 has the layout 0xMNN00PP0.
    const unsigned long number = (static_cast<unsigned long>(CH_ODBC_TEST_OPENSSL_VERSION_MAJOR) << 28)
        | (static_cast<unsigned long>(CH_ODBC_TEST_OPENSSL_VERSION_MINOR) << 20)
        | (static_cast<unsigned long>(CH_ODBC_TEST_OPENSSL_VERSION_PATCH) << 4);
    const char * const review = "review contrib/openssl-cmake/common/include/openssl/opensslv.h against contrib/openssl/VERSION.dat";

    EXPECT_EQ(OpenSSL_version_num(), number) << std::hex << "0x" << OpenSSL_version_num() << ": " << review;
    EXPECT_EQ(std::string(OpenSSL_version(OPENSSL_FULL_VERSION_STRING)), version) << review;
    EXPECT_EQ(std::string(OpenSSL_version(OPENSSL_VERSION)), "OpenSSL " + version + " " + CH_ODBC_TEST_OPENSSL_RELEASE_DATE) << review;
}

TEST(BundledOpenSSL, ReadsTheDefaultCertificatesFromEtcSsl) {
    // With no CALocation, curl verifies the server with OpenSSL's default paths (CURL_CA_FALLBACK in
    // contrib/curl-cmake/config/curl_config.h). They come from OPENSSLDIR of contrib/openssl-cmake/CMakeLists.txt.
    const char * const review = "review OPENSSLDIR in contrib/openssl-cmake/CMakeLists.txt";
    EXPECT_STREQ(OpenSSL_version(OPENSSL_DIR), "OPENSSLDIR: \"/etc/ssl\"") << review;
    EXPECT_STREQ(X509_get_default_cert_dir(), "/etc/ssl/certs") << review;
    EXPECT_STREQ(X509_get_default_cert_file(), "/etc/ssl/cert.pem") << review;
}

TEST(BundledOpenSSL, DisablesOnlyTheReviewedFeatures) {
    // The OPENSSL_NO_* macros of contrib/openssl-cmake/common/include/openssl/configuration.h, which OpenSSL's
    // Configure generates, and of contrib/openssl-cmake/CMakeLists.txt. A feature that a changed configuration.h
    // or CMakeLists.txt enables or disables must be reviewed, and then added here or removed.
    const std::set<std::string> expected{
        "ACVP_TESTS",
        "ASAN",
        "BROTLI",
        "BROTLI_DYNAMIC",
        "COMP_ALG",
        "CRYPTO_MDEBUG",
        "CRYPTO_MDEBUG_BACKTRACE",
        "DEMOS",
        "DEPRECATED",
        "DEVCRYPTOENG",
        "EC_NISTP_64_GCC_128",
        "EGD",
        "ENGINE",
        "EXTERNAL_TESTS",
        "FIPS_JITTER",
        "FIPS_POST",
        "FIPS_SECURITYCHECKS",
        "FUZZ_AFL",
        "FUZZ_LIBFUZZER",
        "H3DEMO",
        "HQINTEROP",
        "JITTER",
        "KTLS",
        "MD2",
        "MSAN",
        "PIE",
        "RC5",
        "SCTP",
        "SRP",
        "SSL3",
        "SSL3_METHOD",
        "SSLKEYLOG",
        "STATIC_ENGINE",
        "TFO",
        "TRACE",
        "UBSAN",
        "UNIT_TEST",
        "UPLINK",
        "WEAK_SSL_CIPHERS",
        "WINSTORE",
        "ZLIB",
        "ZLIB_DYNAMIC",
        "ZSTD",
        "ZSTD_DYNAMIC",
    };
    const auto actual = split(CH_ODBC_TEST_OPENSSL_NO_FEATURES);
    EXPECT_EQ(actual, expected) << "OPENSSL_NO_* not expected:" << missingFrom(actual, expected)
                                << "; OPENSSL_NO_* missing:" << missingFrom(expected, actual)
                                << "; review contrib/openssl-cmake (configuration.h and CMakeLists.txt)";
}

TEST(BundledOpenSSL, DisablesWhatOpenSSLDisablesByDefault) {
    // contrib/openssl/Configure disables some features by default (`our %disabled`, and the features that those
    // disable in turn), with an OPENSSL_NO_* macro for each. configuration.h is generated once and kept, so after
    // an update of the submodule, a feature that the new release disables by default stays enabled here until
    // configuration.h is generated again (for example sslkeylog, new in 3.5: it writes the TLS secrets to the
    // file that SSLKEYLOGFILE names). driver/test/CMakeLists.txt reads the macros from Configure, except those of
    // its target logic, of its conditional cascades and of cascade lists written as qw(), an array or grep(): only
    // the exact list of DisablesOnlyTheReviewedFeatures checks those, against the kept configuration.h.
    const auto defaults = split(CH_ODBC_TEST_OPENSSL_NO_BY_DEFAULT);
    ASSERT_FALSE(defaults.empty()) << "a part of contrib/openssl/Configure was not found: review driver/test/CMakeLists.txt";

    const auto build = split(CH_ODBC_TEST_OPENSSL_NO_FEATURES);
    std::set<std::string> enabled;
    for (const auto & macro : defaults) {
        if (build.count(macro) == 0)
            enabled.insert(macro);
    }
    EXPECT_TRUE(enabled.empty()) << "OpenSSL disables these by default, and this build enables them: OPENSSL_NO_*"
                                 << missingFrom(enabled, {})
                                 << "; generate configuration.h again with OpenSSL's Configure, and review the change";
}

TEST(BundledOpenSSL, UsesTheBuildDescriptionOfThePlatform) {
    // buildinf.h comes from the platform directory that contrib/openssl-cmake/CMakeLists.txt selects, together
    // with the assembly sources and their definitions. "generic-no-asm" is the portable C code.
#if CH_ODBC_TEST_OPENSSL_NO_ASM_REQUESTED
    const char * const expected = "platform: generic-no-asm";
#elif defined(__linux__) && defined(__x86_64__)
    const char * const expected = "platform: linux-x86_64-clang";
#elif defined(__linux__) && defined(__aarch64__)
    const char * const expected = "platform: linux-aarch64";
#elif defined(__APPLE__) && defined(__aarch64__)
    const char * const expected = "platform: darwin64-arm64";
#elif defined(__APPLE__) && defined(__x86_64__)
    const char * const expected = "platform: darwin64-x86_64";
#else
    const char * const expected = nullptr;
#endif
    if (!expected)
        GTEST_SKIP() << "no build description of contrib/openssl-cmake is expected for this platform: "
                     << OpenSSL_version(OPENSSL_PLATFORM);
    EXPECT_STREQ(OpenSSL_version(OPENSSL_PLATFORM), expected) << "review PLATFORM_DIRECTORY in contrib/openssl-cmake/CMakeLists.txt";
}

TEST(BundledOpenSSL, DetectsTheCPUWhereItBuildsTheAssembly) {
    // On Linux x86_64 and aarch64, contrib/openssl-cmake builds OpenSSL's assembly with OPENSSL_CPUID_OBJ: the
    // library detects the CPU capabilities, and selects its code paths by them. On macOS (the Darwin parts of
    // contrib/openssl-cmake/CMakeLists.txt) and with -DOPENSSL_NO_ASM=ON, it builds the portable C code, which
    // detects nothing.
    const std::string info = OpenSSL_version(OPENSSL_CPU_INFO);
#if CH_ODBC_TEST_OPENSSL_NO_ASM_REQUESTED || defined(__APPLE__)
    EXPECT_EQ(info, "CPUINFO: N/A") << "review the assembly sources and definitions in contrib/openssl-cmake/CMakeLists.txt";
#elif defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))
#    if defined(__x86_64__)
    const std::string prefix = "CPUINFO: OPENSSL_ia32cap=0x";
#    else
    const std::string prefix = "CPUINFO: OPENSSL_armcap=0x";
#    endif
    ASSERT_EQ(info.substr(0, prefix.size()), prefix)
        << info << ": review the assembly sources and definitions in contrib/openssl-cmake/CMakeLists.txt";
    EXPECT_NE(std::stoull(info.substr(prefix.size()), nullptr, 16), 0u)
        << info << ": review the assembly sources and definitions in contrib/openssl-cmake/CMakeLists.txt";
#else
    GTEST_SKIP() << "no build description of contrib/openssl-cmake is expected for this platform: " << info;
#endif
}

class BundledOpenSSLHandshake : public ::testing::TestWithParam<int> {
protected:
    void SetUp() override {
        ERR_clear_error();
        ASSERT_TRUE(makeCertificate(key, certificate)) << openSSLErrors();
    }

    // A TLS 1.3 handshake of a client with the built-in default groups of the bundled OpenSSL and a server that offers
    // only server_group must negotiate server_group. The driver offers the same groups: curl sets groups only for
    // CURLOPT_SSL_EC_CURVES, and the driver does not set that option. A Groups (or Curves) line in the system_default
    // section of the OpenSSL configuration (/etc/ssl/openssl.cnf, or OPENSSL_CONF) replaces them, for the driver too.
    // That is a choice of the host, so the client here selects the built-in list by name: "DEFAULT" and a new SSL_CTX
    // both take TLS_DEFAULT_GROUP_LIST of contrib/openssl/ssl/t1_lib.c.
    void expectNegotiatedGroup(const char * server_group) {
        expectNegotiatedGroup(server_group, server_group);
    }

    // The same with a server that accepts the groups of server_groups, a list in the syntax of SSL_set1_groups_list.
    void expectNegotiatedGroup(const char * server_groups, const char * expected_group) {
        Connection connection;
        ASSERT_TRUE(connect(connection, TLS1_3_VERSION, certificate.get(), key.get(), host_name)) << openSSLErrors();
        ASSERT_TRUE(SSL_set1_groups_list(connection.server.get(), server_groups))
            << "the bundled OpenSSL does not have the groups " << server_groups << openSSLErrors();
        // The server takes the first key share of the client that it accepts. With ServerPreference (an Options line of
        // the OpenSSL configuration), it would select a group by its own list, and not show the preference of the client.
        SSL_clear_options(connection.server.get(), SSL_OP_CIPHER_SERVER_PREFERENCE);
        ASSERT_TRUE(SSL_set1_groups_list(connection.client.get(), "DEFAULT"))
            << "the bundled OpenSSL does not know the group list DEFAULT, which is new in OpenSSL 3.5" << openSSLErrors();
        ASSERT_TRUE(handshake(connection.client.get(), connection.server.get()))
            << "the default groups of the client do not include one of " << server_groups << openSSLErrors();
        // OpenSSL compares group names without case, and reports X25519 as "x25519".
        EXPECT_STRCASEEQ(SSL_get0_group_name(connection.client.get()), expected_group);
        EXPECT_STRCASEEQ(SSL_get0_group_name(connection.server.get()), expected_group);
    }

    KeyPtr key;
    CertificatePtr certificate;
};

TEST_P(BundledOpenSSLHandshake, ConnectsAndTransfersData) {
    Connection connection;
    ASSERT_TRUE(connect(connection, GetParam(), certificate.get(), key.get(), host_name)) << openSSLErrors();
    ASSERT_TRUE(handshake(connection.client.get(), connection.server.get()))
        << "verify result: " << X509_verify_cert_error_string(SSL_get_verify_result(connection.client.get())) << openSSLErrors();

    EXPECT_EQ(SSL_version(connection.client.get()), GetParam());
    EXPECT_EQ(SSL_version(connection.server.get()), GetParam());
    EXPECT_EQ(SSL_get_verify_result(connection.client.get()), X509_V_OK);
    EXPECT_EQ(transfer(connection.client.get(), connection.server.get(), "from the client"), "from the client") << openSSLErrors();
    EXPECT_EQ(transfer(connection.server.get(), connection.client.get(), "from the server"), "from the server") << openSSLErrors();
}

TEST_P(BundledOpenSSLHandshake, RefusesACertificateOfAnotherHost) {
    Connection connection;
    ASSERT_TRUE(connect(connection, GetParam(), certificate.get(), key.get(), "other.localhost")) << openSSLErrors();
    EXPECT_FALSE(handshake(connection.client.get(), connection.server.get()));
    EXPECT_EQ(SSL_get_verify_result(connection.client.get()), X509_V_ERR_HOSTNAME_MISMATCH);
    ERR_clear_error();
}

TEST_P(BundledOpenSSLHandshake, NegotiatesTheHybridPostQuantumGroupByDefault) {
    // X25519MLKEM768 (ML-KEM-768 with X25519) is new in OpenSSL 3.5, which also puts it first in the default groups.
    if (GetParam() != TLS1_3_VERSION)
        GTEST_SKIP() << "TLS 1.2 has no hybrid groups";
    expectNegotiatedGroup("X25519MLKEM768");
}

TEST_P(BundledOpenSSLHandshake, FallsBackToX25519) {
    // A server without the hybrid groups. X25519 is in the default key shares of the client, next to X25519MLKEM768.
    if (GetParam() != TLS1_3_VERSION)
        GTEST_SKIP() << "the fallback from the hybrid groups is a case of TLS 1.3 only";
    expectNegotiatedGroup("X25519");
}

TEST_P(BundledOpenSSLHandshake, PrefersTheHybridPostQuantumGroup) {
    // A server that accepts only one group cannot show the preference of the client: a client that offers X25519 first
    // also gets X25519MLKEM768 from it, after a HelloRetryRequest. A server with "X25519:X25519MLKEM768" accepts both
    // with the same preference, and takes the first key share of the client that it accepts. So X25519 first in its
    // list does not change the result, and a client that sends its X25519 key share first gets X25519.
    if (GetParam() != TLS1_3_VERSION)
        GTEST_SKIP() << "TLS 1.2 has no hybrid groups";
    expectNegotiatedGroup("X25519:X25519MLKEM768", "X25519MLKEM768");
}

INSTANTIATE_TEST_SUITE_P(TLSVersions,
    BundledOpenSSLHandshake,
    ::testing::Values(TLS1_2_VERSION, TLS1_3_VERSION),
    [](const ::testing::TestParamInfo<int> & info) { return info.param == TLS1_3_VERSION ? "TLSv1_3" : "TLSv1_2"; });

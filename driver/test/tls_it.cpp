// TLS integration tests: certificate verification, SSLMode, CALocation, the default CA store and
// the client certificate.
//
// They are built only with -DCH_ODBC_TEST_TLS=ON, and need the TLS endpoints of
// test/docker-compose.tls.yml (see test/tls/server-config.xml) and the certificates of
// test/tls/gen-certs.sh. The environment variables (all required; the URLs are https://<host>:<port>):
//
//   CH_ODBC_TLS_TEST_URL_TEST_CA             certificate of the test CA, e.g. https://localhost:8443
//   CH_ODBC_TLS_TEST_URL_OTHER_CA            certificate of the other CA (8444)
//   CH_ODBC_TLS_TEST_URL_WRONG_HOST          certificate of the test CA for 127.0.0.1 only, by
//                                            another name: https://localhost:8445
//   CH_ODBC_TLS_TEST_URL_CLIENT_CERTIFICATE  requires a client certificate of the test CA (8446)
//   CH_ODBC_TLS_TEST_CERTS                   the output directory of gen-certs.sh
//   CH_ODBC_TLS_TEST_CLIENT_CERTIFICATE_THUMBPRINT
//                                            Windows only: the SHA-1 thumbprint of client.crt
//
// Linux and macOS: the tests connect with `Driver=<path of the driver library>` (unixODBC). The case
// SystemStore also needs ca.crt in the system certificate store: with no CALocation, the bundled curl
// uses the default store of the bundled OpenSSL (CURL_CA_FALLBACK, OPENSSLDIR=/etc/ssl). No other
// case depends on the system store: the CALocation cases use the other CA, which is never in the
// system store; the other cases name ca.crt in CALocation, which replaces the store, or do not verify
// (SSLMode=allow), or expect a refusal for a CA that is never in the store.
//
// Windows: the tests connect by the driver names that .github/workflows/Windows.yml registers, and
// check that the Driver Manager loaded the driver of this build. curl uses Schannel, and the driver
// ignores CALocation and CertificateFile (README): the system store
// decides which CAs are trusted, and PrivateKeyFile names a certificate in the CurrentUser\MY store.
// So each case that verifies the certificate needs ca.crt in the system store (Root), and the client
// certificate cases need client.pfx in CH_ODBC_TLS_TEST_CERTS and its certificate with the key in
// CurrentUser\MY (the TLS step of .github/workflows/Windows.yml makes both). The certificates of
// gen-certs.sh have no revocation information, so these cases connect only because the driver ignores
// an unknown revocation status (CURLSSLOPT_REVOKE_BEST_EFFORT).
//
// Each case is a ctest entry of its own, so that each case runs in its own process, and TLS state
// in the process cannot change the result of another case (as in #595).

#include "driver/test/client_test_base.h"
#include "driver/test/client_utils.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <ostream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef CH_ODBC_TLS_TEST_DRIVER
#    error "CH_ODBC_TLS_TEST_DRIVER must be the path of the driver library"
#endif

namespace {

std::string requiredEnv(const char * name) {
    const char * value = std::getenv(name);
    if (value == nullptr || *value == '\0')
        throw std::runtime_error(std::string("The TLS integration tests need the environment variable ") + name);
    return value;
}

std::string randomHex() {
    std::random_device device;
    std::mt19937_64 generator(device());
    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    for (int i = 0; i < 16; ++i)
        result += digits[generator() % 16];
    return result;
}

// A connection string attribute, with the value in braces.
std::string attribute(const std::string & key, const std::string & value) {
    if (value.find('}') != std::string::npos)
        throw std::runtime_error("A value of the TLS test environment contains '}': " + value);
    return ";" + key + "={" + value + "}";
}

enum class Endpoint {
    TestCA,
    OtherCA,
    WrongHost,
    WrongHostControl,
    ClientCertificate,
};

enum class CA {
    None,
    TestCA,           // ca.crt as a file
    OtherCAFile,      // other-ca.crt as a file
    OtherCADirectory, // other-ca.crt in a hashed directory
};

// How the connection names the client certificate of the test client (README, PrivateKeyFile).
enum class ClientCertificate {
    None,
    // Linux and macOS: CertificateFile and PrivateKeyFile, the PEM files client.crt and client.key.
    // Windows: PrivateKeyFile, the subject common name of client.crt in CurrentUser\MY.
    Default,
    StoreReference, // Windows: PrivateKeyFile=CurrentUser\MY\<SHA-1 thumbprint>
    PKCS12File,     // Windows: PrivateKeyFile=client.pfx, which is not supported
    // Windows: PrivateKeyFile is the common name, and CertificateFile names another certificate,
    // which the driver ignores.
    NameAndOtherCertificateFile,
    // Windows: CertificateFile=CurrentUser\MY\<SHA-1 thumbprint>, and no PrivateKeyFile. The driver
    // ignores CertificateFile, so the client presents no certificate.
    StoreReferenceInCertificateFile,
};

struct TLSConnection {
    Endpoint endpoint;
    std::string ssl_mode = {};       // the value of SSLMode; empty: not in the connection string
    CA ca = CA::None;                // CALocation
    ClientCertificate client_certificate = ClientCertificate::None;
    bool server_and_port = false;    // Server= and Port= of the URL, in place of Url=
    bool verify_early = false;       // VerifyConnectionEarly=on: the driver runs `SELECT 1` at connect
};

struct TLSCase {
    std::string name;
    TLSConnection connection;
    bool connects; // false: the connection is refused, and the query does not reach the server
    // For a refused case: connections that differ from it in one point each, and must connect, in the
    // same process, so that the refusal has only the reason that the case tests.
    std::vector<TLSConnection> controls = {};
    // For a refused case: the driver refuses the connection string at connect, before it sends a request,
    // also with no VerifyConnectionEarly.
    bool refused_at_connect = false;
};

void PrintTo(const TLSCase & test_case, std::ostream * os) {
    *os << test_case.name;
}

struct HostAndPort {
    std::string host;
    std::string port;
};

// The host and the port of https://<host>:<port>, with no path.
HostAndPort hostAndPort(const std::string & variable, const std::string & url) {
    static const std::string scheme = "https://";
    const auto colon = url.rfind(':');
    if (url.rfind(scheme, 0) != 0 || colon < scheme.size() || url.find('/', scheme.size()) != std::string::npos)
        throw std::runtime_error(variable + " must be an https://<host>:<port> URL: " + url);
    return {url.substr(scheme.size(), colon - scheme.size()), url.substr(colon + 1)};
}

HostAndPort endpointAddress(Endpoint endpoint) {
    std::string variable;
    switch (endpoint) {
        case Endpoint::TestCA:            variable = "CH_ODBC_TLS_TEST_URL_TEST_CA"; break;
        case Endpoint::OtherCA:           variable = "CH_ODBC_TLS_TEST_URL_OTHER_CA"; break;
        case Endpoint::WrongHost:
        case Endpoint::WrongHostControl:  variable = "CH_ODBC_TLS_TEST_URL_WRONG_HOST"; break;
        case Endpoint::ClientCertificate: variable = "CH_ODBC_TLS_TEST_URL_CLIENT_CERTIFICATE"; break;
    }
    auto address = hostAndPort(variable, requiredEnv(variable.c_str()));

    // The certificate of this endpoint names 127.0.0.1 only. The control connects to the same port
    // by that address.
    if (endpoint == Endpoint::WrongHost && address.host == "127.0.0.1")
        throw std::runtime_error(variable + " must use a host name that is not 127.0.0.1");
    if (endpoint == Endpoint::WrongHostControl)
        address.host = "127.0.0.1";

    return address;
}

std::string certificate(const std::string & file) {
#if defined(_WIN32)
    // A backslash, so that PrivateKeyFile=<path of client.pfx> is a path for the driver, never a common
    // name, also when CH_ODBC_TLS_TEST_CERTS has no backslash.
    return requiredEnv("CH_ODBC_TLS_TEST_CERTS") + "\\" + file;
#else
    return requiredEnv("CH_ODBC_TLS_TEST_CERTS") + "/" + file;
#endif
}

// The reference to client.crt in the CurrentUser\MY store (Windows).
std::string storeReference() {
    return "CurrentUser\\MY\\" + requiredEnv("CH_ODBC_TLS_TEST_CLIENT_CERTIFICATE_THUMBPRINT");
}

std::string driverAttribute() {
#if defined(_WIN32)
    // The Windows Driver Manager finds a driver by its registered name, not by a path.
#    if defined(UNICODE)
    return "Driver={ClickHouse ODBC Driver (Unicode)}";
#    else
    return "Driver={ClickHouse ODBC Driver (ANSI)}";
#    endif
#else
    return "Driver={" CH_ODBC_TLS_TEST_DRIVER "}";
#endif
}

std::string connectionString(const TLSConnection & connection) {
    std::string result = driverAttribute();
    const auto address = endpointAddress(connection.endpoint);

    if (connection.server_and_port) {
        result += attribute("Server", address.host);
        result += attribute("Port", address.port);
    }
    else {
        result += attribute("Url", "https://" + address.host + ":" + address.port);
    }

    if (!connection.ssl_mode.empty())
        result += attribute("SSLMode", connection.ssl_mode);

    switch (connection.ca) {
        case CA::None:             break;
        case CA::TestCA:           result += attribute("CALocation", certificate("ca.crt")); break;
        case CA::OtherCAFile:      result += attribute("CALocation", certificate("other-ca.crt")); break;
        case CA::OtherCADirectory: result += attribute("CALocation", certificate("other-ca-dir")); break;
    }

    switch (connection.client_certificate) {
        case ClientCertificate::None:
            break;
        case ClientCertificate::Default:
#if defined(_WIN32)
            // The subject common name of client.crt (test/tls/gen-certs.sh).
            result += attribute("PrivateKeyFile", "clickhouse-odbc-test-client");
#else
            result += attribute("CertificateFile", certificate("client.crt"));
            result += attribute("PrivateKeyFile", certificate("client.key"));
#endif
            break;
        case ClientCertificate::StoreReference:
            result += attribute("PrivateKeyFile", storeReference());
            break;
        case ClientCertificate::StoreReferenceInCertificateFile:
            result += attribute("CertificateFile", storeReference());
            break;
        case ClientCertificate::PKCS12File:
            result += attribute("PrivateKeyFile", certificate("client.pfx"));
            break;
        case ClientCertificate::NameAndOtherCertificateFile:
            result += attribute("PrivateKeyFile", "clickhouse-odbc-test-client");
            result += attribute("CertificateFile", certificate("other-server.crt"));
            break;
    }

    if (connection.verify_early)
        result += attribute("VerifyConnectionEarly", "on");

    return result;
}

// A case at the endpoint of the other CA, which the client does not trust. The controls show that
// only the CA of the certificate makes the connection fail.
TLSCase untrustedCA(const std::string & name, const TLSConnection & connection) {
    std::vector<TLSConnection> controls;
#if defined(_WIN32)
    // The system store decides, and CALocation is ignored (README). So one control connects with the
    // same attributes to an endpoint with a certificate of the test CA, which is in the store, and one
    // does not verify the certificate of the same endpoint. With Server and Port, the trusted endpoint
    // is the one for 127.0.0.1: its port is not 443 or 8443, so that SSLMode still selects https.
    auto trusted_endpoint = connection;
    trusted_endpoint.endpoint = (connection.server_and_port ? Endpoint::WrongHostControl : Endpoint::TestCA);
    auto no_verification = connection;
    no_verification.ssl_mode = "allow";
    controls = {trusted_endpoint, no_verification};
#else
    // CALocation names the other CA.
    auto trusted_ca = connection;
    trusted_ca.ca = CA::OtherCAFile;
    controls = {trusted_ca};
#endif
    return TLSCase{name, connection, false, controls};
}

} // namespace

class TLSTest
    : public ClientTestWithParamBase<TLSCase>
{
public:
    TLSTest()
        : ClientTestWithParamBase<TLSCase>(/*skip_connect = */true)
    {
    }

protected:
    void disconnect() {
        if (hstmt) {
            ODBC_CALL_ON_STMT_THROW(hstmt, SQLFreeHandle(SQL_HANDLE_STMT, hstmt));
            hstmt = nullptr;
        }
        SQLDisconnect(hdbc);
    }

    void execute(const std::string & query) {
        auto encoded = fromUTF8<PTChar>(query);
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(encoded.data()), SQL_NTS));
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLFreeStmt(hstmt, SQL_CLOSE));
    }

#if defined(_WIN32)
    // A registered driver name can name another build of the driver (an installed driver, another
    // build type). The Driver Manager must have loaded the driver of this build.
    void expectDriverOfThisBuild() {
        const std::filesystem::path expected(CH_ODBC_TLS_TEST_DRIVER);
        const HMODULE module = GetModuleHandleW(expected.filename().c_str());
        ASSERT_NE(module, nullptr) << expected.filename() << " is not loaded";
        std::wstring loaded(32768, L'\0');
        const auto size = GetModuleFileNameW(module, loaded.data(), static_cast<DWORD>(loaded.size()));
        ASSERT_GT(size, 0u) << "GetModuleFileNameW() failed";
        loaded.resize(size);
        std::error_code ec;
        EXPECT_TRUE(std::filesystem::equivalent(loaded, expected, ec))
            << "The Driver Manager loaded " << std::filesystem::path(loaded) << ", not " << expected
            << (ec ? " (" + ec.message() + ")" : std::string());
    }
#endif

    // The number of queries in system.query_log that contain `<prefix><id>`. The query itself does
    // not contain that text, so it does not find itself.
    std::string queriesInLog(const std::string & prefix, const std::string & id) {
        return singleStringQuery(
            "SELECT count() FROM system.query_log WHERE position(query, concat('" + prefix + "', '" + id + "')) > 0")
            .value_or("<no rows>");
    }
};

TEST_P(TLSTest, Query) {
    const auto & test_case = GetParam();
    const auto id = randomHex();
    const auto marker = "tls_it_case_" + id;

    for (std::size_t i = 0; i < test_case.controls.size(); ++i) {
        const auto control_marker = "tls_it_control_" + std::to_string(i) + "_" + id;
        connect(connectionString(test_case.controls[i]));
        ASSERT_EQ(singleStringQuery("SELECT '" + control_marker + "'").value_or("<no rows>"), control_marker)
            << "Control connection " << i << " does not work";
        disconnect();
    }

    const auto refused_at_connect =
        !test_case.connects && (test_case.connection.verify_early || test_case.refused_at_connect);
    auto connection_string = fromUTF8<PTChar>(connectionString(test_case.connection));
    const auto rc = SQLDriverConnect(
        hdbc, NULL, ptcharCast(connection_string.data()), SQL_NTS, NULL, 0, NULL, SQL_DRIVER_NOPROMPT);

    // The SQLSTATE of a refusal is not checked: the driver reports HY000 for all transport errors (#606).
    if (refused_at_connect) {
        ASSERT_EQ(rc, SQL_ERROR) << "The connection was not refused at connect";
    }
    else {
        ODBC_CALL_ON_DBC_THROW(hdbc, rc);
        ODBC_CALL_ON_DBC_THROW(hdbc, SQLAllocHandle(SQL_HANDLE_STMT, hdbc, &hstmt));

        const auto query = "SELECT '" + marker + "'";
        if (test_case.connects) {
            EXPECT_EQ(singleStringQuery(query).value_or("<no rows>"), marker);
        }
        else {
            auto encoded = fromUTF8<PTChar>(query);
            ASSERT_EQ(SQLExecDirect(hstmt, ptcharCast(encoded.data()), SQL_NTS), SQL_ERROR) << "The connection was not refused";
        }
    }

    // Which queries reached the server, from system.query_log, through the test CA endpoint.
    disconnect();
    connect(connectionString({.endpoint = Endpoint::TestCA, .ca = CA::TestCA}));
#if defined(_WIN32)
    expectDriverOfThisBuild();
#endif
    // Only query_log: a flush with no names waits for every system log, which can take longer
    // than the timeout of the connection.
    execute("SYSTEM FLUSH LOGS query_log");

    // Each control reached this server, not another one.
    for (std::size_t i = 0; i < test_case.controls.size(); ++i) {
        EXPECT_NE(queriesInLog("tls_it_control_" + std::to_string(i) + "_", id), "0")
            << "The query of control connection " << i << " is not in system.query_log";
    }

    if (!refused_at_connect) {
        if (test_case.connects)
            EXPECT_NE(queriesInLog("tls_it_case_", id), "0") << "The query is not in system.query_log";
        else
            EXPECT_EQ(queriesInLog("tls_it_case_", id), "0") << "The query of a refused connection reached the server";
    }
}

namespace {

std::vector<TLSCase> tlsCases() {
    std::vector<TLSCase> cases = {
#if !defined(_WIN32)
        // CALocation, with the other CA: it is never in the system store.
        TLSCase{"CALocationFile",
            {.endpoint = Endpoint::OtherCA, .ca = CA::OtherCAFile}, true},
        TLSCase{"CALocationFileRequire",
            {.endpoint = Endpoint::OtherCA, .ssl_mode = "require", .ca = CA::OtherCAFile}, true},
        TLSCase{"CALocationDirectory",
            {.endpoint = Endpoint::OtherCA, .ca = CA::OtherCADirectory}, true},
#endif

        // No CALocation: the system store (needs ca.crt there).
        TLSCase{"SystemStore",
            {.endpoint = Endpoint::TestCA}, true},

        // A certificate of a CA that is not trusted.
        untrustedCA("UntrustedCA",
            {.endpoint = Endpoint::OtherCA, .ca = CA::TestCA}),
        untrustedCA("UntrustedCANoCALocation",
            {.endpoint = Endpoint::OtherCA}),
        untrustedCA("UntrustedCAPrefer",
            {.endpoint = Endpoint::OtherCA, .ssl_mode = "prefer", .ca = CA::TestCA}),
        untrustedCA("UntrustedCARequire",
            {.endpoint = Endpoint::OtherCA, .ssl_mode = "require", .ca = CA::TestCA}),
        untrustedCA("UntrustedCAVerifyConnectionEarly",
            {.endpoint = Endpoint::OtherCA, .ca = CA::TestCA, .verify_early = true}),
        TLSCase{"UntrustedCAAllow",
            {.endpoint = Endpoint::OtherCA, .ssl_mode = "allow"}, true},

        // Server and Port with SSLMode, no Url: the port is not 443 or 8443, so only SSLMode makes it
        // https. The controls connect only with TLS.
        untrustedCA("UntrustedCAServerAndPort",
            {.endpoint = Endpoint::OtherCA, .ssl_mode = "require", .ca = CA::TestCA, .server_and_port = true}),

        // A certificate for another host name. The controls use the name in the certificate (the chain is
        // trusted), and the same name with SSLMode=allow (the name reaches the endpoint).
        TLSCase{"HostNameMismatch",
            {.endpoint = Endpoint::WrongHost, .ca = CA::TestCA}, false,
            {TLSConnection{.endpoint = Endpoint::WrongHostControl, .ca = CA::TestCA},
             TLSConnection{.endpoint = Endpoint::WrongHost, .ssl_mode = "allow", .ca = CA::TestCA}}},
        TLSCase{"HostNameMismatchPrefer",
            {.endpoint = Endpoint::WrongHost, .ssl_mode = "prefer", .ca = CA::TestCA}, false,
            {TLSConnection{.endpoint = Endpoint::WrongHostControl, .ssl_mode = "prefer", .ca = CA::TestCA},
             TLSConnection{.endpoint = Endpoint::WrongHost, .ssl_mode = "allow", .ca = CA::TestCA}}},
        TLSCase{"HostNameMismatchRequire",
            {.endpoint = Endpoint::WrongHost, .ssl_mode = "require", .ca = CA::TestCA}, false,
            {TLSConnection{.endpoint = Endpoint::WrongHostControl, .ssl_mode = "require", .ca = CA::TestCA},
             TLSConnection{.endpoint = Endpoint::WrongHost, .ssl_mode = "allow", .ca = CA::TestCA}}},
        TLSCase{"HostNameMismatchAllow",
            {.endpoint = Endpoint::WrongHost, .ssl_mode = "allow"}, true},

        // An endpoint that requires a client certificate. The control presents one.
        TLSCase{"ClientCertificate",
            {.endpoint = Endpoint::ClientCertificate, .ca = CA::TestCA, .client_certificate = ClientCertificate::Default}, true},
        TLSCase{"NoClientCertificate",
            {.endpoint = Endpoint::ClientCertificate, .ca = CA::TestCA}, false,
            {TLSConnection{.endpoint = Endpoint::ClientCertificate, .ca = CA::TestCA, .client_certificate = ClientCertificate::Default}}},

#if defined(_WIN32)
        // CALocation is ignored (README): a CA in CALocation is not trusted, and does not replace the
        // system store (the control at the endpoint of the test CA connects).
        untrustedCA("CALocationIgnored",
            {.endpoint = Endpoint::OtherCA, .ca = CA::OtherCAFile}),

        // The other forms of PrivateKeyFile (README): a reference to the certificate in the store, and a
        // PKCS#12 file, which is not supported. The control names the certificate by its common name.
        // The PKCS#12 case must be refused at connect, where the driver checks the value: a refusal at
        // the query could also come from curl, which cannot open client.pfx without its password.
        // CertificateFile is ignored: the client presents the certificate of PrivateKeyFile, not the
        // file, and a store reference in CertificateFile presents no certificate (the control has the
        // same reference in PrivateKeyFile).
        TLSCase{"ClientCertificateStoreReference",
            {.endpoint = Endpoint::ClientCertificate, .client_certificate = ClientCertificate::StoreReference}, true},
        TLSCase{"CertificateFileIgnored",
            {.endpoint = Endpoint::ClientCertificate, .client_certificate = ClientCertificate::NameAndOtherCertificateFile}, true},
        TLSCase{"CertificateFileStoreReferenceIgnored",
            {.endpoint = Endpoint::ClientCertificate, .client_certificate = ClientCertificate::StoreReferenceInCertificateFile}, false,
            {TLSConnection{.endpoint = Endpoint::ClientCertificate, .client_certificate = ClientCertificate::StoreReference}}},
        TLSCase{"ClientCertificatePKCS12File",
            {.endpoint = Endpoint::ClientCertificate, .client_certificate = ClientCertificate::PKCS12File}, false,
            {TLSConnection{.endpoint = Endpoint::ClientCertificate, .client_certificate = ClientCertificate::Default}},
            /* refused_at_connect = */ true},
#endif
    };
    return cases;
}

} // namespace

INSTANTIATE_TEST_SUITE_P(
    TLS,
    TLSTest,
    ::testing::ValuesIn(tlsCases()),
    [] (const auto & param_info) {
        return param_info.param.name;
    }
);

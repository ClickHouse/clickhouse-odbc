// TLS integration tests: certificate verification, SSLMode, CALocation, the default CA store and
// the client certificate.
//
// They are built only with -DCH_ODBC_TEST_TLS=ON (not on Windows: `Driver=<library path>` and
// CALocation need unixODBC and OpenSSL), and need the TLS endpoints of test/docker-compose.tls.yml
// (see test/tls/server-config.xml) and the certificates of test/tls/gen-certs.sh. The environment
// variables (all required; the URLs are https://<host>:<port>):
//
//   CH_ODBC_TLS_TEST_URL_TEST_CA             certificate of the test CA, e.g. https://localhost:8443
//   CH_ODBC_TLS_TEST_URL_OTHER_CA            certificate of the other CA (8444)
//   CH_ODBC_TLS_TEST_URL_WRONG_HOST          certificate of the test CA for 127.0.0.1 only, by
//                                            another name: https://localhost:8445
//   CH_ODBC_TLS_TEST_URL_CLIENT_CERTIFICATE  requires a client certificate of the test CA (8446)
//   CH_ODBC_TLS_TEST_CERTS                   the output directory of gen-certs.sh
//
// The case SystemStore also needs ca.crt in the system certificate store: with no CALocation, the
// bundled curl uses the default store of the bundled OpenSSL (CURL_CA_FALLBACK, OPENSSLDIR=/etc/ssl).
// No other case depends on the system store: the CALocation cases use the other CA, which is never
// in the system store; the other cases name ca.crt in CALocation, which replaces the store, or do not
// verify (SSLMode=allow), or expect a refusal for a CA that is never in the store.
//
// Each case is a ctest entry of its own, so that each case runs in its own process, and TLS state
// in the process cannot change the result of another case (as in #595).

#include "driver/test/client_test_base.h"
#include "driver/test/client_utils.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdlib>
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

struct TLSConnection {
    Endpoint endpoint;
    std::string ssl_mode = {};       // the value of SSLMode; empty: not in the connection string
    CA ca = CA::None;                // CALocation
    bool client_certificate = false; // CertificateFile and PrivateKeyFile of the test client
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
    return requiredEnv("CH_ODBC_TLS_TEST_CERTS") + "/" + file;
}

std::string connectionString(const TLSConnection & connection) {
    std::string result = "Driver={" CH_ODBC_TLS_TEST_DRIVER "}";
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

    if (connection.client_certificate) {
        result += attribute("CertificateFile", certificate("client.crt"));
        result += attribute("PrivateKeyFile", certificate("client.key"));
    }

    if (connection.verify_early)
        result += attribute("VerifyConnectionEarly", "on");

    return result;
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

    const auto refused_at_connect = !test_case.connects && test_case.connection.verify_early;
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
    execute("SYSTEM FLUSH LOGS");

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

INSTANTIATE_TEST_SUITE_P(
    TLS,
    TLSTest,
    ::testing::Values(
        // CALocation, with the other CA: it is never in the system store.
        TLSCase{"CALocationFile",
            {.endpoint = Endpoint::OtherCA, .ca = CA::OtherCAFile}, true},
        TLSCase{"CALocationFileRequire",
            {.endpoint = Endpoint::OtherCA, .ssl_mode = "require", .ca = CA::OtherCAFile}, true},
        TLSCase{"CALocationDirectory",
            {.endpoint = Endpoint::OtherCA, .ca = CA::OtherCADirectory}, true},

        // No CALocation: the system store (needs ca.crt there).
        TLSCase{"SystemStore",
            {.endpoint = Endpoint::TestCA}, true},

        // A certificate of a CA that is not trusted. The control trusts that CA.
        TLSCase{"UntrustedCA",
            {.endpoint = Endpoint::OtherCA, .ca = CA::TestCA}, false,
            {TLSConnection{.endpoint = Endpoint::OtherCA, .ca = CA::OtherCAFile}}},
        TLSCase{"UntrustedCANoCALocation",
            {.endpoint = Endpoint::OtherCA}, false,
            {TLSConnection{.endpoint = Endpoint::OtherCA, .ca = CA::OtherCAFile}}},
        TLSCase{"UntrustedCAPrefer",
            {.endpoint = Endpoint::OtherCA, .ssl_mode = "prefer", .ca = CA::TestCA}, false,
            {TLSConnection{.endpoint = Endpoint::OtherCA, .ssl_mode = "prefer", .ca = CA::OtherCAFile}}},
        TLSCase{"UntrustedCARequire",
            {.endpoint = Endpoint::OtherCA, .ssl_mode = "require", .ca = CA::TestCA}, false,
            {TLSConnection{.endpoint = Endpoint::OtherCA, .ssl_mode = "require", .ca = CA::OtherCAFile}}},
        TLSCase{"UntrustedCAVerifyConnectionEarly",
            {.endpoint = Endpoint::OtherCA, .ca = CA::TestCA, .verify_early = true}, false,
            {TLSConnection{.endpoint = Endpoint::OtherCA, .ca = CA::OtherCAFile, .verify_early = true}}},
        TLSCase{"UntrustedCAAllow",
            {.endpoint = Endpoint::OtherCA, .ssl_mode = "allow"}, true},

        // Server and Port with SSLMode, no Url: the port is not 443 or 8443, so only SSLMode makes it
        // https. The control connects only with TLS.
        TLSCase{"UntrustedCAServerAndPort",
            {.endpoint = Endpoint::OtherCA, .ssl_mode = "require", .ca = CA::TestCA, .server_and_port = true}, false,
            {TLSConnection{.endpoint = Endpoint::OtherCA, .ssl_mode = "require", .ca = CA::OtherCAFile, .server_and_port = true}}},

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
            {.endpoint = Endpoint::ClientCertificate, .ca = CA::TestCA, .client_certificate = true}, true},
        TLSCase{"NoClientCertificate",
            {.endpoint = Endpoint::ClientCertificate, .ca = CA::TestCA}, false,
            {TLSConnection{.endpoint = Endpoint::ClientCertificate, .ca = CA::TestCA, .client_certificate = true}}}
    ),
    [] (const auto & param_info) {
        return param_info.param.name;
    }
);

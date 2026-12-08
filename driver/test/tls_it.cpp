// TLS integration tests: certificate verification, SSLMode, CALocation and the client certificate.
//
// They are built only with -DCH_ODBC_TEST_TLS=ON, and need the TLS endpoints of
// test/docker-compose.tls.yml (see test/tls/server-config.xml) and the certificates of
// test/tls/gen-certs.sh. The environment variables (all required):
//
//   CH_ODBC_TLS_TEST_URL_TRUSTED             a certificate of the test CA, e.g. https://localhost:8443
//   CH_ODBC_TLS_TEST_URL_UNTRUSTED           a certificate of a CA that is not trusted (8444)
//   CH_ODBC_TLS_TEST_URL_WRONG_HOST          a certificate of the test CA for another host name (8445)
//   CH_ODBC_TLS_TEST_URL_CLIENT_CERTIFICATE  requires a client certificate of the test CA (8446)
//   CH_ODBC_TLS_TEST_CERTS                   the output directory of gen-certs.sh
//
// The case SystemStore also needs ca.crt in the system certificate store; the other cases must run
// without it there, so that a connection that ignores CALocation cannot pass.
//
// Each case is a ctest entry of its own, so that each case runs in its own process and TLS state
// in the process cannot change the result of another case.

#include "driver/test/client_test_base.h"
#include "driver/test/client_utils.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <ostream>
#include <random>
#include <stdexcept>
#include <string>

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

std::string toLower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [] (unsigned char c) { return std::tolower(c); });
    return text;
}

enum class Endpoint {
    Trusted,
    Untrusted,
    WrongHost,
    ClientCertificate,
};

enum class CA {
    None,
    File,
    Directory,
};

struct TLSCase {
    std::string name;
    Endpoint endpoint;
    std::string ssl_mode;     // the value of SSLMode; empty: not in the connection string
    CA ca;                    // CALocation: none, the test CA as a file, or as a hashed directory
    bool client_certificate;  // CertificateFile and PrivateKeyFile of the test client
    bool connects;            // false: the query must fail and must not reach the server
};

void PrintTo(const TLSCase & test_case, std::ostream * os) {
    *os << test_case.name;
}

std::string endpointUrl(Endpoint endpoint) {
    switch (endpoint) {
        case Endpoint::Trusted:           return requiredEnv("CH_ODBC_TLS_TEST_URL_TRUSTED");
        case Endpoint::Untrusted:         return requiredEnv("CH_ODBC_TLS_TEST_URL_UNTRUSTED");
        case Endpoint::WrongHost:         return requiredEnv("CH_ODBC_TLS_TEST_URL_WRONG_HOST");
        case Endpoint::ClientCertificate: return requiredEnv("CH_ODBC_TLS_TEST_URL_CLIENT_CERTIFICATE");
    }
    throw std::logic_error("Unknown endpoint");
}

std::string certificate(const std::string & file) {
    return requiredEnv("CH_ODBC_TLS_TEST_CERTS") + "/" + file;
}

std::string connectionString(const TLSCase & test_case) {
    std::string result = "Driver={" CH_ODBC_TLS_TEST_DRIVER "};Url=" + endpointUrl(test_case.endpoint);

    if (!test_case.ssl_mode.empty())
        result += ";SSLMode=" + test_case.ssl_mode;

    if (test_case.ca == CA::File)
        result += ";CALocation=" + certificate("ca.crt");
    else if (test_case.ca == CA::Directory)
        result += ";CALocation=" + certificate("ca-dir");

    if (test_case.client_certificate)
        result += ";CertificateFile=" + certificate("client.crt") + ";PrivateKeyFile=" + certificate("client.key");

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
    void reconnect(const std::string & connection_string) {
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLFreeHandle(SQL_HANDLE_STMT, hstmt));
        hstmt = nullptr;
        ODBC_CALL_ON_DBC_THROW(hdbc, SQLDisconnect(hdbc));
        connect(connection_string);
    }

    void execute(const std::string & query) {
        auto encoded = fromUTF8<PTChar>(query);
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(encoded.data()), SQL_NTS));
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLFreeStmt(hstmt, SQL_CLOSE));
    }
};

// Runs a query through the endpoint of the case, then checks in system.query_log, through the
// trusted endpoint, whether the query reached the server.
TEST_P(TLSTest, Query) {
    const auto & test_case = GetParam();

    // The marker of this query. The query_log query below does not contain the whole marker, so it
    // does not find itself.
    const auto marker_id = randomHex();
    const auto marker = "tls_it_" + marker_id;
    const auto query = "SELECT '" + marker + "'";

    // VerifyConnectionEarly is off: the driver connects to the server at the first query.
    connect(connectionString(test_case));

    if (test_case.connects) {
        EXPECT_EQ(singleStringQuery(query).value_or("<no rows>"), marker);
    }
    else {
        auto encoded = fromUTF8<PTChar>(query);
        ASSERT_EQ(SQLExecDirect(hstmt, ptcharCast(encoded.data()), SQL_NTS), SQL_ERROR);
        // The SQLSTATE is not checked: the driver reports HY000 for all transport errors (#606).
        // The client refuses a server certificate before it sends the request. A missing client
        // certificate is refused by the server: with TLS 1.3 the client can send the request first and
        // then get a broken pipe or a reset before it reads the alert, so the message varies.
        if (test_case.endpoint != Endpoint::ClientCertificate)
            EXPECT_THAT(toLower(extract_diagnostics(hstmt, SQL_HANDLE_STMT)), ::testing::HasSubstr("certificate"));
    }

    reconnect(connectionString({"", Endpoint::Trusted, "", CA::File, false, true}));
    execute("SYSTEM FLUSH LOGS");
    const auto count = singleStringQuery(
        "SELECT count() FROM system.query_log WHERE position(query, concat('tls_it_', '" + marker_id + "')) > 0");

    if (test_case.connects)
        EXPECT_NE(count.value_or("0"), "0") << "The query is not in system.query_log";
    else
        EXPECT_EQ(count.value_or("0"), "0") << "The query reached the server";
}

INSTANTIATE_TEST_SUITE_P(
    TLS,
    TLSTest,
    ::testing::Values(
        // name, endpoint, SSLMode, CALocation, client certificate, connects
        TLSCase{"CALocationFile",          Endpoint::Trusted,           "",        CA::File,      false, true},
        TLSCase{"CALocationFileRequire",   Endpoint::Trusted,           "require", CA::File,      false, true},
        TLSCase{"CALocationDirectory",     Endpoint::Trusted,           "",        CA::Directory, false, true},
        TLSCase{"SystemStore",             Endpoint::Trusted,           "",        CA::None,      false, true},

        TLSCase{"UntrustedCA",             Endpoint::Untrusted,         "",        CA::File,      false, false},
        TLSCase{"UntrustedCANoCALocation", Endpoint::Untrusted,         "",        CA::None,      false, false},
        TLSCase{"UntrustedCAPrefer",       Endpoint::Untrusted,         "prefer",  CA::File,      false, false},
        TLSCase{"UntrustedCARequire",      Endpoint::Untrusted,         "require", CA::File,      false, false},
        TLSCase{"UntrustedCAAllow",        Endpoint::Untrusted,         "allow",   CA::None,      false, true},

        TLSCase{"HostNameMismatch",        Endpoint::WrongHost,         "",        CA::File,      false, false},
        TLSCase{"HostNameMismatchAllow",   Endpoint::WrongHost,         "allow",   CA::None,      false, true},

        TLSCase{"ClientCertificate",       Endpoint::ClientCertificate, "",        CA::File,      true,  true},
        TLSCase{"NoClientCertificate",     Endpoint::ClientCertificate, "",        CA::File,      false, false}
    ),
    [] (const auto & param_info) {
        return param_info.param.name;
    }
);

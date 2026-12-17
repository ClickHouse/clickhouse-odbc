// JWT authentication against ClickHouse Cloud, through the AccessToken connection attribute.
//
// The tokens come from test/cloud-jwt/sign-jwt.sh. The tests are skipped when these variables
// are not set:
//   CLICKHOUSE_ODBC_TEST_JWT          a valid token
//   CLICKHOUSE_ODBC_TEST_JWT_EXPIRED  a correctly signed token that has expired

#include "driver/platform/platform.h"
#include "driver/test/client_utils.h"
#include "driver/test/client_test_base.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <string>

namespace {

std::string envOrEmpty(const char * name) {
    const char * value = std::getenv(name);
    return value == nullptr ? std::string() : std::string(value);
}

} // anonymous namespace

class CloudJWTTest
    : public ClientTestBase
{
public:
    CloudJWTTest()
        : ClientTestBase(/*skip_connect=*/true)
    {
    }

protected:
    void SetUp() override {
        token = envOrEmpty("CLICKHOUSE_ODBC_TEST_JWT");
        expired_token = envOrEmpty("CLICKHOUSE_ODBC_TEST_JWT_EXPIRED");
        if (token.empty() || expired_token.empty())
            GTEST_SKIP() << "CLICKHOUSE_ODBC_TEST_JWT and CLICKHOUSE_ODBC_TEST_JWT_EXPIRED are not set";

        ClientTestBase::SetUp();
    }

    void connectWithToken(const std::string & access_token) {
        connect("DSN=" + TestEnvironment::getInstance().getDSN() + ";AccessToken=" + access_token);
    }

    std::string token;
    std::string expired_token;
};

// The DSN also has a password. The token is used instead.
TEST_F(CloudJWTTest, ValidTokenLogsInAsTheJWTUser) {
    connectWithToken(token);

    const auto user = singleStringQuery("SELECT currentUser()");
    ASSERT_TRUE(user.has_value());
    EXPECT_TRUE(user->starts_with("JWT::odbc_ci")) << *user;
}

// The driver does not contact the server on connect, so the first query fails.
TEST_F(CloudJWTTest, ExpiredTokenFailsWith28000) {
    connectWithToken(expired_token);

    auto query = fromUTF8<PTChar>("SELECT 1");
    const auto rc = SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS);
    ASSERT_EQ(rc, SQL_ERROR);

    const auto diag = extract_diagnostics(hstmt, SQL_HANDLE_STMT);
    EXPECT_TRUE(diag.starts_with("1:[28000]")) << diag;
    EXPECT_NE(diag.find("(AUTHENTICATION_FAILED)"), std::string::npos) << diag;
}

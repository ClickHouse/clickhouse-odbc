#include "driver/connection.h"
#include "driver/environment.h"
#include "driver/api/impl/impl.h"

#include <gtest/gtest.h>
#include <algorithm>
#include "driver/test/http_server/TestHTTPServer.h"

// These tests only check how the connection string is parsed into the Connection configuration fields.
// Because `Driver=` is specified, no DSN lookup is performed, and because `VerifyConnectionEarly` is off
// by default, no request is sent to the server, so no running ClickHouse instance is required.
class ConnectionConfigurationTest
    : public ::testing::Test
{
protected:
    // Connecting again requires disconnecting first, the way SQLDisconnect does.
    void reconnect(const std::string & connection_string) {
        connection.session.reset();
        connection.connect(connection_string);
    }

    Environment environment{Driver::getInstance()};
    Connection connection{environment};
};

TEST_F(ConnectionConfigurationTest, AccessTokenIsEmptyByDefault) {
    connection.connect("Driver=x");
    EXPECT_TRUE(connection.access_token.empty());
}

TEST_F(ConnectionConfigurationTest, AccessTokenIsSaved) {
    connection.connect("Driver=x;AccessToken=abc");
    EXPECT_EQ(connection.access_token, "abc");
}

TEST_F(ConnectionConfigurationTest, AccessTokenKeyIsCaseInsensitive) {
    connection.connect("Driver=x;accesstoken=abc");
    EXPECT_EQ(connection.access_token, "abc");

    reconnect("Driver=x;ACCESSTOKEN=def");
    EXPECT_EQ(connection.access_token, "def");
}

TEST_F(ConnectionConfigurationTest, AccessTokenJwtIsSavedAsIs) {
    const std::string jwt =
        "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9"
        ".eyJzdWIiOiIxMjM0NTY3ODkwIiwibmFtZSI6IkpvaG4gRG9lIiwiaWF0IjoxNTE2MjM5MDIyfQ"
        ".SflKxwRJSMeKKF2QT4fwpMeJf36POk6yJV_adQssw5c-_==";

    connection.connect("Driver=x;AccessToken=" + jwt);
    EXPECT_EQ(connection.access_token, jwt);

    reconnect("Driver=x;AccessToken={" + jwt + "}");
    EXPECT_EQ(connection.access_token, jwt);
}

TEST_F(ConnectionConfigurationTest, AccessTokenIsResetOnReconnect) {
    connection.connect("Driver=x;AccessToken=abc");
    EXPECT_EQ(connection.access_token, "abc");

    reconnect("Driver=x");
    EXPECT_TRUE(connection.access_token.empty());
}

TEST_F(ConnectionConfigurationTest, TimeoutAttributesAreIndependentUnsignedIntegers) {
    const auto handle = connection.getHandle();
    for (const auto attribute : {SQL_ATTR_CONNECTION_TIMEOUT, SQL_ATTR_LOGIN_TIMEOUT}) {
        for (const SQLUINTEGER value : {0u, 17u, 70000u, 0xffffffffu}) {
            ASSERT_EQ(impl::SetConnectAttr(handle, attribute,
                reinterpret_cast<SQLPOINTER>(static_cast<uintptr_t>(value)), 0), SQL_SUCCESS);
            SQLUINTEGER actual = 0xdeadbeef;
            SQLINTEGER length = 0;
            ASSERT_EQ(impl::GetConnectAttr(handle, attribute, &actual, sizeof(actual), &length), SQL_SUCCESS);
            EXPECT_EQ(actual, value);
            EXPECT_EQ(length, sizeof(SQLUINTEGER));
        }
    }
    EXPECT_EQ(connection.connection_timeout, 0xffffffffu);
    EXPECT_EQ(connection.timeout, 0xffffffffu);
}

TEST_F(ConnectionConfigurationTest, TimeoutOverridesSurviveConnectionAndReconnection) {
    const auto handle = connection.getHandle();
    ASSERT_EQ(impl::SetConnectAttr(handle, SQL_ATTR_LOGIN_TIMEOUT,
        reinterpret_cast<SQLPOINTER>(7), 0), SQL_SUCCESS);
    ASSERT_EQ(impl::SetConnectAttr(handle, SQL_ATTR_CONNECTION_TIMEOUT, nullptr, 0), SQL_SUCCESS);
    for (int i = 0; i < 2; ++i) {
        reconnect("Driver=x;Timeout=42");
        EXPECT_EQ(connection.connection_timeout, 7u);
        EXPECT_EQ(connection.timeout, 0u);
        EXPECT_EQ(connection.session->settings.connection_timeout, 7u);
        EXPECT_EQ(connection.session->settings.timeout, 0u);
    }
    ASSERT_EQ(impl::SetConnectAttr(handle, SQL_ATTR_LOGIN_TIMEOUT, nullptr, 0), SQL_SUCCESS);
    ASSERT_EQ(impl::SetConnectAttr(handle, SQL_ATTR_CONNECTION_TIMEOUT,
        reinterpret_cast<SQLPOINTER>(70000), 0), SQL_SUCCESS);
    EXPECT_EQ(connection.session->settings.connection_timeout, 0u);
    EXPECT_EQ(connection.session->settings.timeout, 70000u);
    reconnect("Driver=x;Timeout=10");
    EXPECT_EQ(connection.connection_timeout, 0u);
    EXPECT_EQ(connection.timeout, 70000u);
}

TEST_F(ConnectionConfigurationTest, TimeoutOverridesSurviveFailedConnection) {
    const auto handle = connection.getHandle();
    ASSERT_EQ(impl::SetConnectAttr(handle, SQL_ATTR_LOGIN_TIMEOUT,
        reinterpret_cast<SQLPOINTER>(7), 0), SQL_SUCCESS);
    ASSERT_EQ(impl::SetConnectAttr(handle, SQL_ATTR_CONNECTION_TIMEOUT,
        reinterpret_cast<SQLPOINTER>(9), 0), SQL_SUCCESS);
    EXPECT_ANY_THROW(connection.connect("Driver=x;Timeout=42;Port=bad"));
    for (const auto [attribute, expected] : {std::pair{SQL_ATTR_LOGIN_TIMEOUT, 7u}, std::pair{SQL_ATTR_CONNECTION_TIMEOUT, 9u}}) {
        SQLUINTEGER actual = 0xdeadbeef;
        ASSERT_EQ(impl::GetConnectAttr(handle, attribute, &actual, sizeof(actual), nullptr), SQL_SUCCESS);
        EXPECT_EQ(actual, expected);
    }
}

TEST_F(ConnectionConfigurationTest, TimeoutConfigurationStillAppliesWithoutOverrides) {
    connection.connect("Driver=x;Timeout=42");
    EXPECT_EQ(connection.connection_timeout, 42u);
    EXPECT_EQ(connection.timeout, 42u);
    reconnect("Driver=x");
    EXPECT_EQ(connection.connection_timeout, 30u);
    EXPECT_EQ(connection.timeout, 30u);
}

#if defined(SQL_ATTR_RESET_CONNECTION)

TEST_F(ConnectionConfigurationTest, ResetConnectionRestoresConfiguredTimeouts) {
    const auto handle = connection.getHandle();
    connection.connect("Driver=x;Timeout=42");
    ASSERT_EQ(impl::SetConnectAttr(handle, SQL_ATTR_LOGIN_TIMEOUT,
        reinterpret_cast<SQLPOINTER>(7), 0), SQL_SUCCESS);
    ASSERT_EQ(impl::SetConnectAttr(handle, SQL_ATTR_CONNECTION_TIMEOUT, nullptr, 0), SQL_SUCCESS);
    ASSERT_EQ(impl::SetConnectAttr(handle, SQL_ATTR_RESET_CONNECTION,
        reinterpret_cast<SQLPOINTER>(SQL_RESET_CONNECTION_YES), 0), SQL_SUCCESS);
    EXPECT_EQ(connection.connection_timeout, 42u);
    EXPECT_EQ(connection.timeout, 42u);
    EXPECT_EQ(connection.session->settings.connection_timeout, 42u);
    EXPECT_EQ(connection.session->settings.timeout, 42u);

    // The attributes that were set before the reset do not override the configuration of the next connect.
    reconnect("Driver=x;Timeout=10");
    EXPECT_EQ(connection.connection_timeout, 10u);
    EXPECT_EQ(connection.timeout, 10u);
}

TEST_F(ConnectionConfigurationTest, ResetConnectionKeepsTimeoutsSetBeforeConnect) {
    const auto handle = connection.getHandle();
    ASSERT_EQ(impl::SetConnectAttr(handle, SQL_ATTR_LOGIN_TIMEOUT,
        reinterpret_cast<SQLPOINTER>(7), 0), SQL_SUCCESS);
    connection.connect("Driver=x;Timeout=42");
    for (const auto attribute : {SQL_ATTR_LOGIN_TIMEOUT, SQL_ATTR_CONNECTION_TIMEOUT}) {
        ASSERT_EQ(impl::SetConnectAttr(handle, attribute, reinterpret_cast<SQLPOINTER>(9), 0), SQL_SUCCESS);
    }
    ASSERT_EQ(impl::SetConnectAttr(handle, SQL_ATTR_RESET_CONNECTION,
        reinterpret_cast<SQLPOINTER>(SQL_RESET_CONNECTION_YES), 0), SQL_SUCCESS);
    EXPECT_EQ(connection.session->settings.connection_timeout, 7u);
    EXPECT_EQ(connection.session->settings.timeout, 42u);

    reconnect("Driver=x;Timeout=10");
    EXPECT_EQ(connection.connection_timeout, 7u);
    EXPECT_EQ(connection.timeout, 10u);
}

#endif

// With OAuth, a request can wait for the token exchange endpoint first: the attributes apply to it too.
TEST_F(ConnectionConfigurationTest, TimeoutAttributesApplyToTokenExchangeAfterConnect) {
    TcpServer server(0);
    const std::string reply = "HTTP/1.1 200 OK\r\nContent-Length: 15\r\nConnection: close\r\n\r\n{\"token\":\"jwt\"}";
    server.setResponse({reply.begin(), reply.end()});
    server.setResponseDelay(std::chrono::milliseconds(1500));
    connection.connect("Driver=x;Url=http://localhost:8123;Timeout=1;OAuthAccessToken=access;"
        "OAuthTokenExchangeUrl=http://127.0.0.1:" + std::to_string(server.port()) + "/x");
    ASSERT_EQ(impl::SetConnectAttr(connection.getHandle(), SQL_ATTR_CONNECTION_TIMEOUT, nullptr, 0), SQL_SUCCESS);
    EXPECT_EQ(connection.buildAuthorizationHeader(), "Authorization: Bearer jwt");
}

TEST(HttpTimeoutTest, DisabledInactivityTimeoutAllowsDelayedResponse) {
    TcpServer server(0);
    const std::string reply = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nOK";
    server.setResponse({reply.begin(), reply.end()});
    server.setResponseDelay(std::chrono::milliseconds(1500));
    HttpSettings settings;
    settings.connection_timeout = 0;
    settings.timeout = 0;
    auto session = std::make_shared<HttpSession>(settings);
    HttpResponse response(session, {"http://127.0.0.1:" + std::to_string(server.port()) + "/",
        std::make_shared<const std::string>("query"), {}});
    EXPECT_EQ(response.getStatus(), 200);
    EXPECT_EQ(response.readAll(100), "OK");
}

TEST(HttpTimeoutTest, FiniteInactivityTimeoutRejectsDelayedResponse) {
    TcpServer server(0);
    const std::string reply = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
    server.setResponse({reply.begin(), reply.end()});
    server.setResponseDelay(std::chrono::milliseconds(2000));
    HttpSettings settings;
    settings.connection_timeout = 0;
    settings.timeout = 1;
    auto session = std::make_shared<HttpSession>(settings);
    EXPECT_THROW((HttpResponse(session, {"http://127.0.0.1:" + std::to_string(server.port()) + "/",
        std::make_shared<const std::string>("query"), {}})), std::runtime_error);
}

TEST(HttpTimeoutTest, ConnectionTimeoutUsesCurlRange) {
    HttpSettings settings;
    settings.connection_timeout = 0;
    EXPECT_EQ(settings.connectionTimeoutSeconds(), std::numeric_limits<long>::max());
    settings.connection_timeout = 7;
    EXPECT_EQ(settings.connectionTimeoutSeconds(), 7);
    settings.connection_timeout = std::numeric_limits<std::uint32_t>::max();
    EXPECT_EQ(settings.connectionTimeoutSeconds(), static_cast<long>(std::min<std::uint64_t>(
        std::numeric_limits<std::uint32_t>::max(), std::numeric_limits<long>::max())));
}

TEST_F(ConnectionConfigurationTest, OAuthIsNotConfiguredByDefault) {
    connection.connect("Driver=x");
    EXPECT_TRUE(connection.oauth_access_token.empty());
    EXPECT_EQ(connection.oauth, nullptr);
    EXPECT_EQ(connection.buildAuthorizationHeader(), "Authorization: Basic ZGVmYXVsdDo=");
}

TEST_F(ConnectionConfigurationTest, OAuthSettingsAreSaved) {
    connection.connect(
        "Driver=x;Url=https://abc.us-east-1.aws.clickhouse.cloud:8443;"
        "oauthaccesstoken=access;"
        "OAuthTokenExchangeUrl=https://api.example.com/.api/auth/tokenExchange"
    );
    EXPECT_EQ(connection.oauth_access_token, "access");
    EXPECT_EQ(connection.oauth_token_exchange_url, "https://api.example.com/.api/auth/tokenExchange");
    EXPECT_NE(connection.oauth, nullptr);

    reconnect("Driver=x");
    EXPECT_TRUE(connection.oauth_access_token.empty());
    EXPECT_TRUE(connection.oauth_token_exchange_url.empty());
    EXPECT_EQ(connection.oauth, nullptr);
}

TEST_F(ConnectionConfigurationTest, OAuthUsesTheEndpointsOfClickHouseCloud) {
    connection.connect("Driver=x;Url=https://abc.us-east-1.aws.clickhouse.cloud:8443;OAuthAccessToken=access");
    EXPECT_NE(connection.oauth, nullptr);
}

TEST_F(ConnectionConfigurationTest, OAuthNeedsTheTokenExchangeUrlForOtherHosts) {
    EXPECT_THROW(connection.connect("Driver=x;Url=https://clickhouse.example.com:8443;OAuthAccessToken=access"), std::runtime_error);
    EXPECT_EQ(connection.session, nullptr);
    EXPECT_EQ(connection.oauth, nullptr);

    connection.connect("Driver=x;Url=https://clickhouse.example.com:8443;OAuthAccessToken=access;OAuthTokenExchangeUrl=https://api.example.com/x");
    EXPECT_NE(connection.oauth, nullptr);
}

TEST_F(ConnectionConfigurationTest, OAuthCannotBeUsedWithAccessToken) {
    EXPECT_THROW(connection.connect("Driver=x;Url=https://abc.us-east-1.aws.clickhouse.cloud;AccessToken=jwt;OAuthAccessToken=access"), std::runtime_error);
    EXPECT_EQ(connection.session, nullptr);
}

TEST_F(ConnectionConfigurationTest, OAuthEndpointsMustUseHttps) {
    EXPECT_THROW(connection.connect("Driver=x;Url=https://abc.us-east-1.aws.clickhouse.cloud;OAuthAccessToken=a;OAuthTokenExchangeUrl=http://api.example.com/x"), std::runtime_error);
    connection.connect("Driver=x;Url=http://localhost:8123;OAuthAccessToken=a;OAuthTokenExchangeUrl=http://127.0.0.1:8080/x");
    EXPECT_NE(connection.oauth, nullptr);
}

// The error message has the scheme, host and port of a bad endpoint URL only: its user information
// and query can hold credentials.
TEST_F(ConnectionConfigurationTest, BadOAuthEndpointUrlIsNotShownInFull) {
    try {
        connection.connect("Driver=x;Url=https://abc.us-east-1.aws.clickhouse.cloud;OAuthAccessToken=a;"
            "OAuthTokenExchangeUrl=http://user:pa55word@api.example.com:8080/x?key=s3cret");
        FAIL() << "connect() did not throw";
    }
    catch (const std::runtime_error & ex) {
        EXPECT_STREQ(ex.what(), "Connection string: bad value 'http://api.example.com:8080' for attribute 'OAuthTokenExchangeUrl'");
    }
}

// A token goes into the Authorization header: a control character, e.g. CR LF, could add a header to
// the request. The error message does not show the token.
TEST_F(ConnectionConfigurationTest, TokenWithAControlCharacterIsRejected) {
    for (const std::string attribute : {"AccessToken", "OAuthAccessToken"}) {
        for (const std::string token : {"abc\r\nX-Injected: yes", "abc\ndef", "abc\x01" "def", "abc\x7F" "def", "abc\tdef"}) {
            try {
                connection.connect("Driver=x;Url=https://abc.us-east-1.aws.clickhouse.cloud;" + attribute + "=" + token);
                ADD_FAILURE() << attribute << ": connect() did not throw";
            }
            catch (const std::runtime_error & ex) {
                EXPECT_EQ(std::string(ex.what()), "Connection string: bad value '******' for attribute '" + attribute + "'");
            }
            EXPECT_EQ(connection.session, nullptr);
            EXPECT_EQ(connection.oauth, nullptr);
        }
    }
}

// With OAuth, a ClickHouse Cloud host uses https by default, so that the JWT does not go over http.
TEST_F(ConnectionConfigurationTest, OAuthUsesHttpsForClickHouseCloudByDefault) {
    connection.connect("Driver=x;Server=abc.us-east-1.aws.clickhouse.cloud;OAuthAccessToken=a");
    EXPECT_EQ(connection.proto, "https");
    EXPECT_EQ(connection.port, 8443);
    EXPECT_EQ(connection.getUri().getScheme(), "https");

    reconnect("Driver=x;Server=ABC.us-east-1.aws.clickhouse.cloud;OAuthAccessToken=a");
    EXPECT_EQ(connection.proto, "https");

    // An absolute host name, with the root dot.
    reconnect("Driver=x;Server=abc.us-east-1.aws.clickhouse.cloud.;OAuthAccessToken=a");
    EXPECT_EQ(connection.proto, "https");
    EXPECT_EQ(connection.port, 8443);

    // Without OAuth, nothing changes.
    reconnect("Driver=x;Server=abc.us-east-1.aws.clickhouse.cloud");
    EXPECT_EQ(connection.proto, "http");
    EXPECT_EQ(connection.port, 8123);
    reconnect("Driver=x;Server=abc.us-east-1.aws.clickhouse.cloud;AccessToken=jwt");
    EXPECT_EQ(connection.proto, "http");
}

// With OAuth, the JWT goes over https only, or over http to a loopback address. AccessToken keeps its behaviour.
TEST_F(ConnectionConfigurationTest, OAuthRefusesHttpToOtherHosts) {
    for (const std::string connection_string : {
        "Driver=x;Url=http://abc.us-east-1.aws.clickhouse.cloud:8123;OAuthAccessToken=a",
        "Driver=x;Server=abc.us-east-1.aws.clickhouse.cloud;Proto=http;OAuthAccessToken=a",
        "Driver=x;Server=abc.us-east-1.aws.clickhouse.cloud;Port=8123;OAuthAccessToken=a",
        "Driver=x;Server=clickhouse.example.com;OAuthAccessToken=a;OAuthTokenExchangeUrl=https://api.example.com/x",
        "Driver=x;Url=http://127.0.0.1.example.com:8123;OAuthAccessToken=a;OAuthTokenExchangeUrl=https://api.example.com/x",
        "Driver=x;Url=http://127.08.0.1:8123;OAuthAccessToken=a;OAuthTokenExchangeUrl=https://api.example.com/x",
        "Driver=x;Url=ftp://localhost:8123;OAuthAccessToken=a;OAuthTokenExchangeUrl=https://api.example.com/x",
    }) {
        try {
            connection.connect(connection_string);
            ADD_FAILURE() << connection_string << ": connect() did not throw";
        }
        catch (const std::runtime_error & ex) {
            EXPECT_STREQ(ex.what(), "OAuth needs https: set Proto=https, or use an https URL. Plain http is allowed only to a loopback address") << connection_string;
        }
        EXPECT_EQ(connection.session, nullptr) << connection_string;
        EXPECT_EQ(connection.oauth, nullptr) << connection_string;
    }

    for (const std::string connection_string : {
        "Driver=x;Url=https://clickhouse.example.com:8443;OAuthAccessToken=a;OAuthTokenExchangeUrl=https://api.example.com/x",
        "Driver=x;Server=clickhouse.example.com;SSLMode=require;OAuthAccessToken=a;OAuthTokenExchangeUrl=https://api.example.com/x",
        "Driver=x;Url=http://localhost:8123;OAuthAccessToken=a;OAuthTokenExchangeUrl=https://api.example.com/x",
        "Driver=x;Url=http://127.0.0.1:8123;OAuthAccessToken=a;OAuthTokenExchangeUrl=https://api.example.com/x",
        "Driver=x;Url=http://[::1]:8123;OAuthAccessToken=a;OAuthTokenExchangeUrl=https://api.example.com/x",
        "Driver=x;Server=LOCALHOST;OAuthAccessToken=a;OAuthTokenExchangeUrl=https://api.example.com/x",
        "Driver=x;Url=http://clickhouse.example.com:8123;AccessToken=jwt",
    }) {
        EXPECT_NO_THROW(reconnect(connection_string)) << connection_string;
        EXPECT_NE(connection.session, nullptr) << connection_string;
    }
}

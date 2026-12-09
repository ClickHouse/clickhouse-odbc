#include "driver/connection.h"
#include "driver/environment.h"

#include <gtest/gtest.h>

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

TEST_F(ConnectionConfigurationTest, OAuthIsNotConfiguredByDefault) {
    connection.connect("Driver=x");
    EXPECT_TRUE(connection.oauth_access_token.empty());
    EXPECT_TRUE(connection.oauth_refresh_token.empty());
    EXPECT_EQ(connection.oauth, nullptr);
    EXPECT_EQ(connection.buildAuthorizationHeader(), "Authorization: Basic ZGVmYXVsdDo=");
}

TEST_F(ConnectionConfigurationTest, OAuthSettingsAreSaved) {
    connection.connect(
        "Driver=x;Url=https://abc.us-east-1.aws.clickhouse.cloud:8443;"
        "OAuthAccessToken=access;oauthrefreshtoken=refresh;OAuthClientId=client;OAuthClientSecret=secret;"
        "OAuthTokenUrl=https://idp.example.com/oauth/token;"
        "OAuthTokenExchangeUrl=https://api.example.com/.api/auth/tokenExchange"
    );
    EXPECT_EQ(connection.oauth_access_token, "access");
    EXPECT_EQ(connection.oauth_refresh_token, "refresh");
    EXPECT_EQ(connection.oauth_client_id, "client");
    EXPECT_EQ(connection.oauth_client_secret, "secret");
    EXPECT_EQ(connection.oauth_token_url, "https://idp.example.com/oauth/token");
    EXPECT_EQ(connection.oauth_token_exchange_url, "https://api.example.com/.api/auth/tokenExchange");
    EXPECT_NE(connection.oauth, nullptr);

    reconnect("Driver=x");
    EXPECT_TRUE(connection.oauth_access_token.empty());
    EXPECT_TRUE(connection.oauth_refresh_token.empty());
    EXPECT_TRUE(connection.oauth_client_secret.empty());
    EXPECT_EQ(connection.oauth, nullptr);
}

TEST_F(ConnectionConfigurationTest, OAuthUsesTheEndpointsOfClickHouseCloud) {
    connection.connect("Driver=x;Url=https://abc.us-east-1.aws.clickhouse.cloud:8443;OAuthAccessToken=access");
    EXPECT_NE(connection.oauth, nullptr);
    reconnect("Driver=x;Url=https://abc.us-east-1.aws.clickhouse.cloud:8443;OAuthRefreshToken=refresh");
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
    EXPECT_THROW(connection.connect("Driver=x;Url=https://abc.us-east-1.aws.clickhouse.cloud;AccessToken=jwt;OAuthRefreshToken=refresh"), std::runtime_error);
    EXPECT_EQ(connection.session, nullptr);
}

TEST_F(ConnectionConfigurationTest, OAuthEndpointsMustUseHttps) {
    EXPECT_THROW(connection.connect("Driver=x;Url=https://abc.us-east-1.aws.clickhouse.cloud;OAuthAccessToken=a;OAuthTokenExchangeUrl=http://api.example.com/x"), std::runtime_error);
    EXPECT_THROW(connection.connect("Driver=x;Url=https://abc.us-east-1.aws.clickhouse.cloud;OAuthRefreshToken=r;OAuthClientId=c;OAuthTokenUrl=http://idp.example.com/token"), std::runtime_error);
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

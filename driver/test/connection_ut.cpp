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

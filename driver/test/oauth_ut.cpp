#include "driver/oauth.h"

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>

namespace {

std::string base64Url(const std::string & data) {
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    std::uint32_t buffer = 0;
    int bits = 0;
    for (const unsigned char ch : data) {
        buffer = (buffer << 8) | ch;
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            out += alphabet[(buffer >> bits) & 0x3F];
        }
    }
    if (bits > 0)
        out += alphabet[(buffer << (6 - bits)) & 0x3F];
    return out;
}

std::string makeJwt(const std::string & payload) {
    return base64Url(R"({"alg":"RS256","typ":"JWT"})") + "." + base64Url(payload) + ".c2lnbmF0dXJl";
}

} // anonymous namespace

TEST(OAuthJson, ReadsTheMembersOfAnObject) {
    const auto members = OAuth::parseJsonObject(R"( {"access_token": "abc", "expires_in": 86400, "ok": true, "none": null} )");
    ASSERT_EQ(members.size(), 4);
    EXPECT_EQ(members.at("access_token").type, OAuth::JsonValue::Type::String);
    EXPECT_EQ(members.at("access_token").text, "abc");
    EXPECT_EQ(members.at("expires_in").type, OAuth::JsonValue::Type::Number);
    EXPECT_EQ(members.at("expires_in").text, "86400");
    EXPECT_EQ(members.at("ok").type, OAuth::JsonValue::Type::Boolean);
    EXPECT_EQ(members.at("none").type, OAuth::JsonValue::Type::Null);
}

TEST(OAuthJson, DecodesEscapeSequences) {
    const auto members = OAuth::parseJsonObject(R"({"s": "a\"b\\c\/d\n\u00e9\ud83d\ude00"})");
    EXPECT_EQ(members.at("s").text, "a\"b\\c/d\n\xC3\xA9\xF0\x9F\x98\x80");
}

TEST(OAuthJson, SkipsNestedValues) {
    const auto members = OAuth::parseJsonObject(R"({"aud": ["a", {"b": [1, 2.5e-3]}], "claims": {"x": {}}, "token": "t", "n": -0.5})");
    EXPECT_EQ(members.at("aud").type, OAuth::JsonValue::Type::Array);
    EXPECT_EQ(members.at("claims").type, OAuth::JsonValue::Type::Object);
    EXPECT_EQ(members.at("token").text, "t");
    EXPECT_EQ(members.at("n").text, "-0.5");
    EXPECT_TRUE(OAuth::parseJsonObject("{}").empty());
}

TEST(OAuthJson, RejectsInvalidJson) {
    for (const std::string json : {
        "",
        "[]",
        "\"token\"",
        "{",
        "{\"a\": 1",
        "{\"a\" 1}",
        "{\"a\": 1,}",
        "{a: 1}",
        "{\"a\": 01}",
        "{\"a\": 1.}",
        "{\"a\": .5}",
        "{\"a\": 1e}",
        "{\"a\": tru}",
        "{\"a\": \"x}",
        "{\"a\": \"\x01\"}",
        "{\"a\": \"\\x\"}",
        "{\"a\": \"\\u12\"}",
        "{\"a\": \"\\ud83d\"}",
        "{\"a\": \"\\ude00\"}",
        "{\"a\": 1, \"a\": 2}",
        "{\"a\": 1} x",
        "{\"a\": 1}{}",
    }) {
        EXPECT_THROW(OAuth::parseJsonObject(json), std::runtime_error) << json;
    }
}

TEST(OAuthJson, LimitsTheNesting) {
    EXPECT_NO_THROW(OAuth::parseJsonObject("{\"a\": " + std::string(62, '[') + std::string(62, ']') + "}"));
    EXPECT_THROW(OAuth::parseJsonObject("{\"a\": " + std::string(100000, '[') + std::string(100000, ']') + "}"), std::runtime_error);
}

TEST(OAuthJwt, ReadsTheExpiry) {
    EXPECT_EQ(OAuth::jwtExpiry(makeJwt(R"({"sub":"user","exp":1765230000})")), 1765230000);
    EXPECT_EQ(OAuth::jwtExpiry(makeJwt(R"({"exp":1765230000.75})")), 1765230000);
    // The payload length makes base64url use 1 and 2 characters in the last group.
    EXPECT_EQ(OAuth::jwtExpiry(makeJwt(R"({"exp":1})")), 1);
    EXPECT_EQ(OAuth::jwtExpiry(makeJwt(R"({"exp":12})")), 12);
    EXPECT_EQ(OAuth::jwtExpiry(makeJwt(R"({"exp":123})")), 123);
}

TEST(OAuthJwt, HasNoExpiryIfItCannotBeRead) {
    EXPECT_EQ(OAuth::jwtExpiry(""), std::nullopt);
    EXPECT_EQ(OAuth::jwtExpiry("opaque-access-token"), std::nullopt);
    EXPECT_EQ(OAuth::jwtExpiry("a.b"), std::nullopt);
    EXPECT_EQ(OAuth::jwtExpiry(makeJwt(R"({"exp":1})") + ".x.y"), std::nullopt); // JWE has 5 parts
    EXPECT_EQ(OAuth::jwtExpiry(makeJwt(R"({"sub":"user"})")), std::nullopt);
    EXPECT_EQ(OAuth::jwtExpiry(makeJwt(R"({"exp":"1765230000"})")), std::nullopt);
    EXPECT_EQ(OAuth::jwtExpiry(makeJwt(R"({"exp":1.7e9})")), std::nullopt);
    EXPECT_EQ(OAuth::jwtExpiry(makeJwt(R"({"exp":12345678901234567890})")), std::nullopt);
    EXPECT_EQ(OAuth::jwtExpiry(makeJwt("not json")), std::nullopt);
    EXPECT_EQ(OAuth::jwtExpiry("eyJhbGciOiJSUzI1NiJ9.eyJleHAiOjF9=.c2ln"), std::nullopt); // padding
    EXPECT_EQ(OAuth::jwtExpiry("eyJhbGciOiJSUzI1NiJ9.eyJleH+iOjF9.c2ln"), std::nullopt); // not base64url
}

TEST(OAuthEndpoints, ResolvesClickHouseCloudHosts) {
    const auto * cloud = OAuth::cloudEndpointsForHost("abc123.us-east-1.aws.clickhouse.cloud");
    ASSERT_NE(cloud, nullptr);
    EXPECT_EQ(cloud->auth_url, "https://auth.clickhouse.cloud");
    EXPECT_EQ(cloud->api_url, "https://console-api-internal.clickhouse.cloud");
    EXPECT_EQ(cloud->client_id, "9Wf1YpSocOg5sp7GOcCjtrt6DWRAJ19S");

    EXPECT_EQ(OAuth::cloudEndpointsForHost("ABC123.US-EAST-1.AWS.CLICKHOUSE.CLOUD"), cloud);

    const auto * staging = OAuth::cloudEndpointsForHost("abc.eu-west-1.aws.clickhouse-staging.com");
    ASSERT_NE(staging, nullptr);
    EXPECT_EQ(staging->auth_url, "https://auth.control-plane.clickhouse-staging.com");

    const auto * dev = OAuth::cloudEndpointsForHost("abc.us-west-2.aws.clickhouse-dev.com");
    ASSERT_NE(dev, nullptr);
    EXPECT_EQ(dev->api_url, "https://console-api-internal.clickhouse-dev.com");
}

TEST(OAuthEndpoints, DoesNotResolveOtherHosts) {
    for (const std::string host : {
        "",
        "localhost",
        "127.0.0.1",
        "clickhouse.cloud",
        ".clickhouse.cloud",
        "evilclickhouse.cloud",
        "abc.clickhouse.cloud.example.com",
        "abc.clickhouse.com",
    }) {
        EXPECT_EQ(OAuth::cloudEndpointsForHost(host), nullptr) << host;
    }
}

TEST(OAuthEndpoints, AllowsHttpsAndLoopbackHttpOnly) {
    EXPECT_TRUE(OAuth::isAllowedEndpointUrl("https://auth.clickhouse.cloud/oauth/token"));
    EXPECT_TRUE(OAuth::isAllowedEndpointUrl("HTTPS://idp.example.com:8443/token"));
    EXPECT_TRUE(OAuth::isAllowedEndpointUrl("http://localhost:8080/token"));
    EXPECT_TRUE(OAuth::isAllowedEndpointUrl("http://127.0.0.1:8080/token"));
    EXPECT_TRUE(OAuth::isAllowedEndpointUrl("http://[::1]:8080/token"));

    EXPECT_FALSE(OAuth::isAllowedEndpointUrl("http://idp.example.com/token"));
    EXPECT_TRUE(OAuth::isAllowedEndpointUrl("http://127.10.20.30/token"));
    EXPECT_FALSE(OAuth::isAllowedEndpointUrl("http://127.example.com/token"));
    EXPECT_FALSE(OAuth::isAllowedEndpointUrl("http://127.0.0.1.example.com/token"));
    EXPECT_FALSE(OAuth::isAllowedEndpointUrl("http://127.0.0/token"));
    EXPECT_FALSE(OAuth::isAllowedEndpointUrl("http://127.0.0.256/token"));
    EXPECT_FALSE(OAuth::isAllowedEndpointUrl("http://128.0.0.1/token"));
    EXPECT_FALSE(OAuth::isAllowedEndpointUrl("http://1270.0.0.1/token"));
    EXPECT_FALSE(OAuth::isAllowedEndpointUrl("ftp://idp.example.com/token"));
    EXPECT_FALSE(OAuth::isAllowedEndpointUrl("https:///token"));
    EXPECT_FALSE(OAuth::isAllowedEndpointUrl("auth.clickhouse.cloud/oauth/token"));
    EXPECT_FALSE(OAuth::isAllowedEndpointUrl(""));
}

TEST(OAuthForm, EncodesTheFields) {
    EXPECT_EQ(
        OAuth::formUrlEncode({{"grant_type", "refresh_token"}, {"refresh_token", "a b&c=d+e/f~g.h_i-j"}, {"x", "\xC3\xA9"}}),
        "grant_type=refresh_token&refresh_token=a%20b%26c%3Dd%2Be%2Ff~g.h_i-j&x=%C3%A9"
    );
    EXPECT_EQ(OAuth::formUrlEncode({}), "");
}

TEST(OAuthTokenProvider, NeedsATokenAndTheEndpoints) {
    auto settings = [] (const std::string & host) {
        OAuth::Settings settings;
        settings.host = host;
        settings.access_token = "access";
        return settings;
    };

    // ClickHouse Cloud: all the endpoints are known.
    EXPECT_NO_THROW(OAuth::TokenProvider{settings("abc.us-east-1.aws.clickhouse.cloud")});
    {
        auto s = settings("abc.us-east-1.aws.clickhouse.cloud");
        s.refresh_token = "refresh";
        EXPECT_NO_THROW(OAuth::TokenProvider{s});
    }
    {
        auto s = settings("abc.us-east-1.aws.clickhouse.cloud");
        s.access_token.clear();
        EXPECT_THROW(OAuth::TokenProvider{s}, std::runtime_error);
        s.refresh_token = "refresh";
        EXPECT_NO_THROW(OAuth::TokenProvider{s});
    }

    // Another host: the token exchange endpoint is needed.
    EXPECT_THROW(OAuth::TokenProvider{settings("localhost")}, std::runtime_error);
    {
        auto s = settings("localhost");
        s.token_exchange_url = "http://localhost:9999/.api/auth/tokenExchange";
        EXPECT_NO_THROW(OAuth::TokenProvider{s});

        // With a refresh token, the token endpoint and the client ID are needed too.
        s.refresh_token = "refresh";
        EXPECT_THROW(OAuth::TokenProvider{s}, std::runtime_error);
        s.token_url = "http://localhost:9999/oauth/token";
        EXPECT_THROW(OAuth::TokenProvider{s}, std::runtime_error);
        s.client_id = "client";
        EXPECT_NO_THROW(OAuth::TokenProvider{s});
    }

    // An explicit token endpoint needs an explicit client ID, also for ClickHouse Cloud.
    {
        auto s = settings("abc.us-east-1.aws.clickhouse.cloud");
        s.refresh_token = "refresh";
        s.token_url = "https://idp.example.com/oauth/token";
        EXPECT_THROW(OAuth::TokenProvider{s}, std::runtime_error);
        s.client_id = "client";
        EXPECT_NO_THROW(OAuth::TokenProvider{s});
    }

    // The tokens are never sent over plain http to another host.
    {
        auto s = settings("localhost");
        s.token_exchange_url = "http://idp.example.com/.api/auth/tokenExchange";
        EXPECT_THROW(OAuth::TokenProvider{s}, std::runtime_error);
    }
    {
        auto s = settings("abc.us-east-1.aws.clickhouse.cloud");
        s.refresh_token = "refresh";
        s.token_url = "http://idp.example.com/oauth/token";
        s.client_id = "client";
        EXPECT_THROW(OAuth::TokenProvider{s}, std::runtime_error);
    }
}

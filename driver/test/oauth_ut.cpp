#include "driver/oauth.h"

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>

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

TEST(OAuthEndpoints, ResolvesClickHouseCloudHosts) {
    const auto * cloud = OAuth::cloudEndpointsForHost("abc123.us-east-1.aws.clickhouse.cloud");
    ASSERT_NE(cloud, nullptr);
    EXPECT_EQ(cloud->api_url, "https://console-api-internal.clickhouse.cloud");

    EXPECT_EQ(OAuth::cloudEndpointsForHost("ABC123.US-EAST-1.AWS.CLICKHOUSE.CLOUD"), cloud);

    // An absolute DNS name ends with the dot of the root (RFC 1034, section 3.1).
    EXPECT_EQ(OAuth::cloudEndpointsForHost("abc123.us-east-1.aws.clickhouse.cloud."), cloud);

    const auto * staging = OAuth::cloudEndpointsForHost("abc.eu-west-1.aws.clickhouse-staging.com");
    ASSERT_NE(staging, nullptr);
    EXPECT_EQ(staging->api_url, "https://console-api-internal.clickhouse-staging.com");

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
        "clickhouse.cloud.",
        ".clickhouse.cloud.",
        "abc.clickhouse.cloud..",
        ".",
    }) {
        EXPECT_EQ(OAuth::cloudEndpointsForHost(host), nullptr) << host;
    }
}

TEST(OAuthEndpoints, RemovesTheRootDotOfAHostName) {
    EXPECT_EQ(OAuth::hostWithoutRootDot("abc.clickhouse.cloud."), "abc.clickhouse.cloud");
    EXPECT_EQ(OAuth::hostWithoutRootDot("abc.clickhouse.cloud"), "abc.clickhouse.cloud");
    EXPECT_EQ(OAuth::hostWithoutRootDot("abc.clickhouse.cloud.."), "abc.clickhouse.cloud.");
    EXPECT_EQ(OAuth::hostWithoutRootDot("."), "");
    EXPECT_EQ(OAuth::hostWithoutRootDot(""), "");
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

TEST(OAuthEndpoints, KnowsLoopbackHosts) {
    for (const std::string host : {"localhost", "LocalHost", "::1", "[::1]", "127.0.0.1", "127.255.255.254"})
        EXPECT_TRUE(OAuth::isLoopbackHost(host)) << host;
    for (const std::string host : {"", "localhost.example.com", "::2", "0.0.0.0", "128.0.0.1", "127.0.0", "127.0.0.1.example.com", "example.com"})
        EXPECT_FALSE(OAuth::isLoopbackHost(host)) << host;

    // A leading zero is not dotted-decimal notation. curl reads 127.08.0.1 as a host name, and a
    // leading zero can also mean octal: 0177.0.0.1 is 127.0.0.1 for some resolvers.
    for (const std::string host : {"127.08.0.1", "127.0.0.01", "0127.0.0.1", "127.000.0.1", "127.0.00.1", "00.0.0.1"})
        EXPECT_FALSE(OAuth::isLoopbackHost(host)) << host;
    EXPECT_TRUE(OAuth::isLoopbackHost("127.0.0.0"));
    EXPECT_TRUE(OAuth::isLoopbackHost("127.100.0.10"));
    EXPECT_FALSE(OAuth::isAllowedEndpointUrl("http://127.08.0.1/token"));
}

TEST(OAuthEndpoints, LoggableUrlHasNoCredentials) {
    EXPECT_EQ(OAuth::loggableEndpointUrl("https://user:pa55word@idp.example.com:8443/oauth/token?key=s3cret#x"), "https://idp.example.com:8443");
    EXPECT_EQ(OAuth::loggableEndpointUrl("https://idp.example.com/oauth/token?key=s3cret"), "https://idp.example.com");
    EXPECT_EQ(OAuth::loggableEndpointUrl("http://[::1]:8080/x"), "http://[::1]:8080");
    EXPECT_EQ(OAuth::loggableEndpointUrl("s3cret"), "******");
    EXPECT_EQ(OAuth::loggableEndpointUrl("http://[::1"), "******");
}

TEST(OAuthTokenProvider, NeedsATokenAndTheEndpoints) {
    auto settings = [] (const std::string & host) {
        OAuth::Settings settings;
        settings.host = host;
        settings.access_token = "access";
        return settings;
    };

    // ClickHouse Cloud: the token exchange endpoint is known.
    EXPECT_NO_THROW(OAuth::TokenProvider{settings("abc.us-east-1.aws.clickhouse.cloud")});
    EXPECT_NO_THROW(OAuth::TokenProvider{settings("abc.us-east-1.aws.clickhouse.cloud.")});
    {
        auto s = settings("abc.us-east-1.aws.clickhouse.cloud");
        s.access_token.clear();
        EXPECT_THROW(OAuth::TokenProvider{s}, std::runtime_error);
    }

    // Another host: the token exchange endpoint is needed.
    EXPECT_THROW(OAuth::TokenProvider{settings("localhost")}, std::runtime_error);
    {
        auto s = settings("localhost");
        s.token_exchange_url = "http://localhost:9999/.api/auth/tokenExchange";
        EXPECT_NO_THROW(OAuth::TokenProvider{s});
    }

    // The tokens are never sent over plain http to another host.
    {
        auto s = settings("localhost");
        s.token_exchange_url = "http://idp.example.com/.api/auth/tokenExchange";
        EXPECT_THROW(OAuth::TokenProvider{s}, std::runtime_error);
    }
}

TEST(OAuthTokens, FindsControlCharacters) {
    for (int byte = 0x00; byte < 0x20; ++byte)
        EXPECT_TRUE(OAuth::hasControlCharacter("abc" + std::string(1, static_cast<char>(byte)) + "def")) << byte;
    EXPECT_TRUE(OAuth::hasControlCharacter("abc\x7F"));
    EXPECT_TRUE(OAuth::hasControlCharacter("jwt-1\r\nX-Injected: yes"));

    std::string printable;
    for (char ch = 0x20; ch < 0x7F; ++ch)
        printable += ch;
    EXPECT_FALSE(OAuth::hasControlCharacter(printable));
    EXPECT_FALSE(OAuth::hasControlCharacter(""));
    EXPECT_FALSE(OAuth::hasControlCharacter("\xC3\xA9\x80\xFF"));
}

TEST(OAuthTokens, BearerHeaderHasNoControlCharacter) {
    EXPECT_EQ(OAuth::bearerAuthorizationHeader("abc.def-_~+/="), "Authorization: Bearer abc.def-_~+/=");
    for (const std::string token : {std::string("jwt-1\r\nX-Injected: yes"), std::string("jwt-1\n"), std::string("jwt\0-1", 6), std::string("jwt-1\x7F")}) {
        try {
            OAuth::bearerAuthorizationHeader(token);
            ADD_FAILURE() << "no exception";
        }
        catch (const std::runtime_error & ex) {
            EXPECT_STREQ(ex.what(), "The token for the Authorization header has a control character");
        }
    }
}

namespace {

std::string encodeBase64Url(std::string_view data, bool padding = false) {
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
    while (padding && out.size() % 4 != 0)
        out += '=';
    return out;
}

const std::string jwt_header = encodeBase64Url(R"({"alg":"RS256","typ":"JWT"})");

std::string jwtWithPayload(std::string_view payload) {
    return jwt_header + "." + encodeBase64Url(payload) + ".c2lnbmF0dXJl";
}

} // anonymous namespace

TEST(OAuthJwt, ReadsTheExpiry) {
    EXPECT_EQ(OAuth::jwtExpiry(jwtWithPayload(R"({"sub":"x","exp":1700000000,"aud":["a",{"b":1}]})")), 1700000000);
    EXPECT_EQ(OAuth::jwtExpiry(jwtWithPayload(R"({"exp":1.7e9})")), 1700000000);
    EXPECT_EQ(OAuth::jwtExpiry(jwtWithPayload(R"({"exp":17E8})")), 1700000000);
    EXPECT_EQ(OAuth::jwtExpiry(jwtWithPayload(R"({"exp":1700000000.5})")), 1700000000);
    EXPECT_EQ(OAuth::jwtExpiry(jwtWithPayload(R"( { "exp" : 1 } )")), 1);
    EXPECT_EQ(OAuth::jwtExpiry(jwt_header + "." + encodeBase64Url(R"({"exp":1700000000})") + "."), 1700000000);

    // base64url has '-' and '_' where base64 has '+' and '/'.
    const std::string payload = R"({"exp":1700000000,"x":">>>???"})";
    const auto encoded = encodeBase64Url(payload);
    ASSERT_NE(encoded.find('-'), std::string::npos) << encoded;
    ASSERT_NE(encoded.find('_'), std::string::npos) << encoded;
    EXPECT_EQ(OAuth::jwtExpiry(jwt_header + "." + encoded + ".c2lnbmF0dXJl"), 1700000000);

    // A JWT has no padding, but the driver reads it.
    const std::string padded_payload = R"({"exp": 1700000000})";
    ASSERT_NE(padded_payload.size() % 3, 0);
    EXPECT_EQ(OAuth::jwtExpiry(jwt_header + "." + encodeBase64Url(padded_payload, true) + ".c2lnbmF0dXJl"), 1700000000);
}

TEST(OAuthJwt, NoExpiryForOtherTokens) {
    for (const std::string payload : {
        R"({"sub":"x"})",
        R"({"exp":"1700000000"})",
        R"({"exp":null})",
        R"({"exp":true})",
        R"({"exp":[1700000000]})",
        R"({"exp":0})",
        R"({"exp":-1})",
        R"({"exp":-1.7e9})",
        R"({"exp":1e400})",
        R"({"exp":1e300})",
        R"({"exp":1700000000,"exp":1700000001})",
        R"({"exp":1700000000)",
        R"([{"exp":1700000000}])",
        R"("exp")",
        "",
    }) {
        EXPECT_FALSE(OAuth::jwtExpiry(jwtWithPayload(payload)).has_value()) << payload;
    }

    const auto payload = encodeBase64Url(R"({"exp":1700000000,"x":">>>???"})");
    auto standard_base64 = payload;
    for (auto & ch : standard_base64)
        ch = (ch == '-' ? '+' : (ch == '_' ? '/' : ch));
    for (const std::string token : {
        std::string(),
        std::string("jwt-1"),
        std::string("access-1"),
        jwt_header + "." + payload,
        payload,
        jwt_header + "." + payload + ".c2lnbmF0dXJl.x",
        jwt_header + "..c2lnbmF0dXJl",
        jwt_header + "." + standard_base64 + ".c2lnbmF0dXJl",
        jwt_header + "." + payload.substr(0, 10) + " " + payload.substr(10) + ".c2lnbmF0dXJl",
        jwt_header + "." + payload + "%3D.c2lnbmF0dXJl",
    }) {
        EXPECT_FALSE(OAuth::jwtExpiry(token).has_value()) << token;
    }
}

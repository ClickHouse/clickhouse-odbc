#pragma once

#include "driver/http_client.h"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// OAuth authentication with ClickHouse Cloud.
//
// The application gives an OAuth access token of the ClickHouse Cloud identity provider
// (`OAuthAccessToken`). The driver exchanges it for a ClickHouse JWT at the token exchange endpoint
// of the ClickHouse Cloud API, and sends the JWT to the server as the bearer token. A ClickHouse
// JWT is valid for a short time only (about 5 minutes). The driver gets a new one 30 seconds before
// the `exp` claim of the JWT, and when the server rejects it.
//
// The driver reads only the `exp` claim of the ClickHouse JWT, and only as a hint for when to get a
// new one. It does not check the signature: the server does. A JWT without an `exp` claim that the
// driver can read is used until the server rejects it. The access token is opaque to the driver
// (RFC 6749, section 1.4): the driver does not know when it expires, and uses it until the token
// exchange endpoint rejects it.
//
// This follows CloudJWTProvider and JWTProvider of clickhouse-client (src/Client in the ClickHouse
// repository), without the interactive device code login.
namespace OAuth {

// The endpoints that clickhouse-client uses for a ClickHouse Cloud service.
struct CloudEndpoints {
    std::string_view api_url; // the ClickHouse Cloud API, which has the token exchange endpoint
};

// The host name without the dot of the root at its end, if it has one: "abc.clickhouse.cloud." is
// the absolute form of "abc.clickhouse.cloud" (RFC 1034, section 3.1).
std::string hostWithoutRootDot(std::string host);

// The endpoints for the host name of a ClickHouse Cloud service, or nullptr for any other host. The
// host name can be absolute (see hostWithoutRootDot).
const CloudEndpoints * cloudEndpointsForHost(const std::string & host);

// True for "localhost", "::1" (also as "[::1]") and an IPv4 address in 127.0.0.0/8 in dotted-decimal
// notation. Not case-sensitive.
bool isLoopbackHost(const std::string & host);

// True if tokens may be sent to `url`: it must use https, or http to a loopback address.
bool isAllowedEndpointUrl(const std::string & url);

// For the log and error messages: the scheme, host and port of an endpoint URL. Not the user
// information, the path or the query, which can hold credentials. "******" if it is not a URL.
std::string loggableEndpointUrl(const std::string & url);

struct JsonValue {
    enum class Type { String, Number, Boolean, Null, Object, Array };
    Type type = Type::Null;
    std::string text; // a String: the decoded value; a Number: its JSON text; other types: empty
};

// Reads a JSON text that must be an object, and returns its members. Nested objects and arrays are
// checked, but their contents are not returned. Throws std::runtime_error if the text is not valid JSON.
std::map<std::string, JsonValue> parseJsonObject(std::string_view json);

// True if `text` has a control character: a byte 0x00-0x1F or 0x7F, e.g. CR, LF, NUL or DEL. In a
// token, these could end the Authorization header and add another header to the request.
bool hasControlCharacter(std::string_view text);

// "Authorization: Bearer <token>". Throws std::runtime_error, without the token in the message, if
// the token has a control character.
std::string bearerAuthorizationHeader(const std::string & token);

// The `exp` claim of a JWT (RFC 7519, section 4.1.4), in seconds since the epoch, without a check of
// the signature. Empty if the token is not a JWT in the compact serialization (three parts that are
// separated by dots), if its payload is not base64url-encoded JSON, or if `exp` is missing, is not a
// number, or is not greater than 0. `exp` can have a fraction and an exponent, e.g. 1.7e9.
std::optional<std::int64_t> jwtExpiry(const std::string & jwt);

struct Settings {
    std::string host;               // the ClickHouse server, sent to the token exchange endpoint without the root dot
    std::string access_token;       // OAuthAccessToken
    std::string token_exchange_url; // OAuthTokenExchangeUrl
    HttpSettings http;
};

// Gets and keeps the tokens of one ODBC connection. Like the connection, it must only be used by
// one thread at a time.
class TokenProvider {
public:
    // Fills in the endpoints of ClickHouse Cloud that are not set. Throws if an endpoint that is
    // needed is not set and cannot be deduced from the host, or is not allowed.
    explicit TokenProvider(Settings settings);

    // Returns the ClickHouse JWT. Gets a new one if there is none, e.g. after invalidateJWT(), or
    // if the `exp` claim of the JWT is less than 30 seconds away. Throws SqlException with SQLSTATE
    // 28000 if the token exchange endpoint rejects the access token.
    std::string getJWT();

    // Forgets the ClickHouse JWT, after the server rejected it.
    void invalidateJWT();

    // Sets the timeouts, in seconds, of the next requests to the token exchange endpoint.
    void setTimeouts(std::uint32_t connection_timeout, std::uint32_t timeout);

private:
    struct Response {
        long status = 0;
        std::string body;
    };

    // Sends a POST request to an endpoint (its name is for error messages). Throws if the transfer
    // of a response with HTTP status 200 fails, or if its body is larger than 1 MiB.
    Response post(const std::string & endpoint, const std::string & url, std::vector<std::string> headers, std::string body);

    // Returns false, and describes the response in `rejection`, if the endpoint rejected the access
    // token (HTTP 401 or 403).
    bool exchangeAccessToken(std::string & rejection);
    bool jwtExpired() const;

    Settings settings;
    std::shared_ptr<HttpSession> session;

    std::string access_token;

    std::string jwt;
    std::optional<std::int64_t> jwt_expires_at; // from the `exp` claim; empty: used until the server rejects it
};

} // namespace OAuth

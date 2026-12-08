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
// of the ClickHouse Cloud API, and sends the JWT to the server as the bearer token. A ClickHouse JWT
// is valid for a short time only (about 5 minutes), so the driver gets a new one before the current
// one expires, and also when the server rejects it.
//
// This follows CloudJWTProvider and JWTProvider of clickhouse-client (src/Client in the ClickHouse
// repository), without the interactive device code login.
namespace OAuth {

// The endpoints that clickhouse-client uses for a ClickHouse Cloud service.
struct CloudEndpoints {
    std::string_view api_url; // the ClickHouse Cloud API, which has the token exchange endpoint
};

// The endpoints for the host name of a ClickHouse Cloud service, or nullptr for any other host.
const CloudEndpoints * cloudEndpointsForHost(const std::string & host);

// True if tokens may be sent to `url`: it must use https, or http to a loopback address.
bool isAllowedEndpointUrl(const std::string & url);

struct JsonValue {
    enum class Type { String, Number, Boolean, Null, Object, Array };
    Type type = Type::Null;
    std::string text; // a String: the decoded value; a Number: its JSON text; other types: empty
};

// Reads a JSON text that must be an object, and returns its members. Nested objects and arrays are
// checked, but their contents are not returned. Throws std::runtime_error if the text is not valid JSON.
std::map<std::string, JsonValue> parseJsonObject(std::string_view json);

// The `exp` claim of a JWT, in seconds since the epoch. Empty if `token` is not a JWT, or has no
// numeric `exp` claim. The signature is not checked: the value only tells when to get a new token.
std::optional<std::int64_t> jwtExpiry(const std::string & token);

struct Settings {
    std::string host;               // the ClickHouse server, sent to the token exchange endpoint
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

    // Returns a ClickHouse JWT that is valid for at least 30 more seconds, as far as the driver
    // can tell. Gets a new one if necessary. Throws SqlException with SQLSTATE 28000 if the token
    // exchange endpoint rejects the access token.
    std::string getJWT();

    // Forgets the ClickHouse JWT, after the server rejected it.
    void invalidateJWT();

private:
    struct Response {
        long status = 0;
        std::string body;
    };

    Response post(const std::string & url, std::vector<std::string> headers, std::string body);

    // Returns false, and describes the response in `rejection`, if the endpoint rejected the access
    // token (HTTP 401 or 403).
    bool exchangeAccessToken(std::string & rejection);
    bool accessTokenExpired() const;

    Settings settings;
    std::shared_ptr<HttpSession> session;

    std::string access_token;
    std::optional<std::int64_t> access_token_expires_at; // empty: not known

    std::string jwt;
    std::optional<std::int64_t> jwt_expires_at; // empty: not known, used until the server rejects it
};

} // namespace OAuth

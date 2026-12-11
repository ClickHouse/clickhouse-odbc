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
// is valid for a short time only (about 5 minutes), so the driver gets a new one when the server
// rejects it. With a refresh token (`OAuthRefreshToken`), the driver also gets a new access token
// from the identity provider when the current one expires (RFC 6749, section 6).
//
// The driver does not decode the tokens: it does not read the claims of the JWT or of the access
// token. It knows when an access token expires only from the `expires_in` of the token response.
//
// This follows CloudJWTProvider and JWTProvider of clickhouse-client (src/Client in the ClickHouse
// repository), without the interactive device code login, and without reading the `exp` claim.
namespace OAuth {

// The endpoints that clickhouse-client uses for a ClickHouse Cloud service.
struct CloudEndpoints {
    std::string_view auth_url;  // the identity provider
    std::string_view client_id; // the OAuth client of the ClickHouse clients
    std::string_view api_url;   // the ClickHouse Cloud API, which has the token exchange endpoint
};

// The endpoints for the host name of a ClickHouse Cloud service, or nullptr for any other host.
const CloudEndpoints * cloudEndpointsForHost(const std::string & host);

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

// Encodes the fields as application/x-www-form-urlencoded.
std::string formUrlEncode(const std::vector<std::pair<std::string, std::string>> & fields);

struct Settings {
    std::string host;               // the ClickHouse server, sent to the token exchange endpoint
    std::string access_token;       // OAuthAccessToken
    std::string refresh_token;      // OAuthRefreshToken
    std::string client_id;          // OAuthClientId
    std::string client_secret;      // OAuthClientSecret
    std::string token_url;          // OAuthTokenUrl: the token endpoint of the identity provider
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

    // Returns the ClickHouse JWT. Gets a new one if there is none, e.g. after invalidateJWT().
    // Throws SqlException with SQLSTATE 28000 if the identity provider or the token exchange
    // endpoint rejects the tokens.
    std::string getJWT();

    // Forgets the ClickHouse JWT, after the server rejected it.
    void invalidateJWT();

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
    void refreshAccessToken();
    bool accessTokenExpired() const;

    Settings settings;
    std::shared_ptr<HttpSession> session;

    std::string access_token;
    std::optional<std::int64_t> access_token_expires_at; // from `expires_in`; empty: not known
    std::string refresh_token;
    std::string refresh_error; // set when the identity provider rejected the refresh token

    std::string jwt; // used until the server rejects it
};

} // namespace OAuth

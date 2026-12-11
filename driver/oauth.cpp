#include "driver/oauth.h"
#include "driver/driver.h"
#include "driver/exception.h"

#include <Poco/Base64Encoder.h>
#include <Poco/JSONString.h>
#include <Poco/URI.h>

#include <array>
#include <chrono>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace OAuth {

namespace {

// A new access token is requested when the current one expires in less than this, by the
// `expires_in` of the token response. clickhouse-client uses the same time for its tokens.
constexpr std::int64_t expiration_buffer_seconds = 30;

// The limit for the response of an OAuth endpoint.
constexpr std::size_t max_response_size = 1 << 20;

// Host name suffix, endpoints. The same values as in CloudJWTProvider of clickhouse-client.
const std::array<std::pair<std::string_view, CloudEndpoints>, 3> cloud_endpoints = {{
    {
        ".clickhouse-dev.com",
        {
            "https://auth.control-plane.clickhouse-dev.com",
            "dKv0XkTAw7rghGiAa5sjPFYGQUVtjzuz",
            "https://console-api-internal.clickhouse-dev.com",
        },
    },
    {
        ".clickhouse-staging.com",
        {
            "https://auth.control-plane.clickhouse-staging.com",
            "rpEkizLMmAU95MP4JL8ERefbVXtUQSFs",
            "https://console-api-internal.clickhouse-staging.com",
        },
    },
    {
        ".clickhouse.cloud",
        {
            "https://auth.clickhouse.cloud",
            "9Wf1YpSocOg5sp7GOcCjtrt6DWRAJ19S",
            "https://console-api-internal.clickhouse.cloud",
        },
    },
}};

// Seconds since the epoch.
std::int64_t now() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string toLower(std::string value) {
    for (auto & ch : value) {
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
    }
    return value;
}

// True for an IPv4 address in 127.0.0.0/8, in dotted-decimal notation.
bool isIPv4Loopback(const std::string & host) {
    int octets = 0;
    std::size_t i = 0;
    while (i < host.size()) {
        std::size_t digits = 0;
        unsigned value = 0;
        for (; i < host.size() && host[i] >= '0' && host[i] <= '9' && digits < 3; ++i, ++digits)
            value = value * 10 + static_cast<unsigned>(host[i] - '0');
        if (digits == 0 || value > 255 || (octets == 0 && value != 127))
            return false;
        ++octets;
        if (i == host.size())
            break;
        if (host[i] != '.' || octets == 4)
            return false;
        ++i;
        if (i == host.size())
            return false;
    }
    return (octets == 4);
}

class JsonReader {
public:
    explicit JsonReader(std::string_view text_) : text(text_) {}

    std::map<std::string, JsonValue> readObjectMembers() {
        std::map<std::string, JsonValue> members;
        skipWhitespace();
        if (peek() != '{')
            fail("an object was expected");
        readObject(1, &members);
        skipWhitespace();
        if (pos != text.size())
            fail("unexpected data after the object");
        return members;
    }

private:
    // Limits the recursion for nested objects and arrays.
    static constexpr int max_depth = 64;

    [[noreturn]] void fail(const std::string & what) const {
        throw std::runtime_error("Invalid JSON: " + what + " at offset " + std::to_string(pos));
    }

    char peek() const {
        return (pos < text.size() ? text[pos] : '\0');
    }

    void expect(char ch) {
        if (pos >= text.size() || text[pos] != ch)
            fail(std::string("'") + ch + "' was expected");
        ++pos;
    }

    void skipWhitespace() {
        while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\n' || text[pos] == '\r'))
            ++pos;
    }

    void readLiteral(std::string_view literal) {
        if (text.substr(pos, literal.size()) != literal)
            fail("a value was expected");
        pos += literal.size();
    }

    JsonValue readValue(int depth) {
        skipWhitespace();
        switch (peek()) {
            case '{':
                readObject(depth + 1, nullptr);
                return {JsonValue::Type::Object, {}};
            case '[':
                readArray(depth + 1);
                return {JsonValue::Type::Array, {}};
            case '"':
                return {JsonValue::Type::String, readString()};
            case 't':
                readLiteral("true");
                return {JsonValue::Type::Boolean, {}};
            case 'f':
                readLiteral("false");
                return {JsonValue::Type::Boolean, {}};
            case 'n':
                readLiteral("null");
                return {JsonValue::Type::Null, {}};
            default:
                return {JsonValue::Type::Number, readNumber()};
        }
    }

    // Stores the members in `members`, if it is not null.
    void readObject(int depth, std::map<std::string, JsonValue> * members) {
        if (depth > max_depth)
            fail("too deeply nested");
        expect('{');
        skipWhitespace();
        if (peek() == '}') {
            ++pos;
            return;
        }
        for (;;) {
            skipWhitespace();
            if (peek() != '"')
                fail("a member name was expected");
            auto name = readString();
            skipWhitespace();
            expect(':');
            auto value = readValue(depth);
            if (members && !members->emplace(std::move(name), std::move(value)).second)
                fail("duplicate member name");
            skipWhitespace();
            if (peek() == ',') {
                ++pos;
                continue;
            }
            expect('}');
            return;
        }
    }

    void readArray(int depth) {
        if (depth > max_depth)
            fail("too deeply nested");
        expect('[');
        skipWhitespace();
        if (peek() == ']') {
            ++pos;
            return;
        }
        for (;;) {
            readValue(depth);
            skipWhitespace();
            if (peek() == ',') {
                ++pos;
                continue;
            }
            expect(']');
            return;
        }
    }

    unsigned readHex4() {
        if (text.size() - pos < 4)
            fail("an escape sequence is incomplete");
        unsigned value = 0;
        for (int i = 0; i < 4; ++i) {
            const char ch = text[pos++];
            value <<= 4;
            if (ch >= '0' && ch <= '9')
                value |= static_cast<unsigned>(ch - '0');
            else if (ch >= 'a' && ch <= 'f')
                value |= static_cast<unsigned>(ch - 'a' + 10);
            else if (ch >= 'A' && ch <= 'F')
                value |= static_cast<unsigned>(ch - 'A' + 10);
            else
                fail("an escape sequence has an invalid hexadecimal digit");
        }
        return value;
    }

    static void appendUTF8(std::string & out, unsigned code_point) {
        if (code_point < 0x80) {
            out += static_cast<char>(code_point);
        } else if (code_point < 0x800) {
            out += static_cast<char>(0xC0 | (code_point >> 6));
            out += static_cast<char>(0x80 | (code_point & 0x3F));
        } else if (code_point < 0x10000) {
            out += static_cast<char>(0xE0 | (code_point >> 12));
            out += static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code_point & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (code_point >> 18));
            out += static_cast<char>(0x80 | ((code_point >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code_point & 0x3F));
        }
    }

    std::string readString() {
        expect('"');
        std::string out;
        for (;;) {
            if (pos >= text.size())
                fail("a string is not terminated");
            const char ch = text[pos++];
            if (ch == '"')
                return out;
            if (static_cast<unsigned char>(ch) < 0x20)
                fail("a string has a control character");
            if (ch != '\\') {
                out += ch;
                continue;
            }
            if (pos >= text.size())
                fail("an escape sequence is incomplete");
            switch (text[pos++]) {
                case '"':  out += '"';  break;
                case '\\': out += '\\'; break;
                case '/':  out += '/';  break;
                case 'b':  out += '\b'; break;
                case 'f':  out += '\f'; break;
                case 'n':  out += '\n'; break;
                case 'r':  out += '\r'; break;
                case 't':  out += '\t'; break;
                case 'u': {
                    unsigned code_point = readHex4();
                    if (code_point >= 0xD800 && code_point <= 0xDBFF) {
                        if (text.substr(pos, 2) != "\\u")
                            fail("a surrogate pair is incomplete");
                        pos += 2;
                        const unsigned low = readHex4();
                        if (low < 0xDC00 || low > 0xDFFF)
                            fail("a surrogate pair is invalid");
                        code_point = 0x10000 + ((code_point - 0xD800) << 10) + (low - 0xDC00);
                    } else if (code_point >= 0xDC00 && code_point <= 0xDFFF) {
                        fail("a surrogate pair is invalid");
                    }
                    appendUTF8(out, code_point);
                    break;
                }
                default:
                    fail("an escape sequence is invalid");
            }
        }
    }

    std::string readNumber() {
        const auto start = pos;
        auto digits = [&] {
            const auto first = pos;
            while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9')
                ++pos;
            return pos - first;
        };
        if (peek() == '-')
            ++pos;
        if (peek() == '0')
            ++pos;
        else if (digits() == 0)
            fail("a value was expected");
        if (peek() == '.') {
            ++pos;
            if (digits() == 0)
                fail("a number has no digits after the decimal point");
        }
        if (peek() == 'e' || peek() == 'E') {
            ++pos;
            if (peek() == '+' || peek() == '-')
                ++pos;
            if (digits() == 0)
                fail("a number has no digits in the exponent");
        }
        return std::string(text.substr(start, pos - start));
    }

    std::string_view text;
    std::size_t pos = 0;
};

// The integer part of a JSON number, if it has no exponent and fits.
std::optional<std::int64_t> toInteger(const std::string & number) {
    if (number.find_first_of("eE") != std::string::npos)
        return std::nullopt;
    std::size_t i = 0;
    const bool negative = (i < number.size() && number[i] == '-');
    if (negative)
        ++i;
    std::int64_t value = 0;
    std::size_t digit_count = 0;
    for (; i < number.size() && number[i] >= '0' && number[i] <= '9'; ++i) {
        if (++digit_count > 18)
            return std::nullopt;
        value = value * 10 + (number[i] - '0');
    }
    if (digit_count == 0 || (i < number.size() && number[i] != '.'))
        return std::nullopt;
    return (negative ? -value : value);
}

std::string encodeFormComponent(const std::string & value) {
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    for (const char ch : value) {
        const auto byte = static_cast<unsigned char>(ch);
        if ((byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') || (byte >= '0' && byte <= '9') ||
            byte == '-' || byte == '.' || byte == '_' || byte == '~'
        ) {
            out += ch;
        } else {
            out += '%';
            out += hex[byte >> 4];
            out += hex[byte & 0x0F];
        }
    }
    return out;
}

std::string encodeBase64(const std::string & value) {
    std::ostringstream out;
    Poco::Base64Encoder encoder(out);
    encoder.rdbuf()->setLineLength(0);
    encoder << value;
    encoder.close();
    return out.str();
}

// The error codes of RFC 6749 (sections 4.1.2.1 and 5.2) and RFC 6750 (section 3.1).
constexpr std::string_view known_error_codes[] = {
    "access_denied", "insufficient_scope", "invalid_client", "invalid_grant", "invalid_request",
    "invalid_scope", "invalid_token", "server_error", "temporarily_unavailable",
    "unauthorized_client", "unsupported_grant_type", "unsupported_response_type",
};

// The OAuth error code of an error response (RFC 6749, section 5.2) if it is a known one, else empty.
std::string knownErrorCode(const std::string & body) {
    try {
        const auto members = parseJsonObject(body);
        const auto error = members.find("error");
        if (error != members.end() && error->second.type == JsonValue::Type::String) {
            for (const auto code : known_error_codes) {
                if (error->second.text == code)
                    return error->second.text;
            }
        }
    }
    catch (const std::exception &) {
        // Not JSON.
    }
    return {};
}

// For error messages and the log: the status and the known OAuth error code of a response. Not the
// other text of the response: an endpoint can copy the credentials of the request into it.
std::string describeErrorResponse(long status, const std::string & error_code) {
    std::string description = "HTTP status code " + std::to_string(status);
    if (!error_code.empty())
        description += ": " + error_code;
    return description;
}

std::string stringMember(const std::map<std::string, JsonValue> & members, const std::string & name, const std::string & endpoint) {
    const auto it = members.find(name);
    if (it == members.end() || it->second.type != JsonValue::Type::String || it->second.text.empty())
        throw std::runtime_error("The response of the " + endpoint + " has no '" + name + "'");
    return it->second.text;
}

} // anonymous namespace

const CloudEndpoints * cloudEndpointsForHost(const std::string & host) {
    const auto lower_host = toLower(host);
    for (const auto & [suffix, endpoints] : cloud_endpoints) {
        if (lower_host.size() > suffix.size() && lower_host.ends_with(suffix))
            return &endpoints;
    }
    return nullptr;
}

bool isAllowedEndpointUrl(const std::string & url) {
    try {
        const Poco::URI uri(url);
        const auto scheme = toLower(uri.getScheme());
        const auto host = toLower(uri.getHost());
        if (host.empty())
            return false;
        if (scheme == "https")
            return true;
        return (scheme == "http" && (host == "localhost" || host == "::1" || isIPv4Loopback(host)));
    }
    catch (const std::exception &) {
        return false;
    }
}

std::string loggableEndpointUrl(const std::string & url) {
    try {
        Poco::URI uri(url);
        if (uri.getHost().empty())
            return "******";
        uri.setUserInfo("");
        uri.setPath("");
        uri.setRawQuery("");
        uri.setFragment("");
        return uri.toString();
    }
    catch (const std::exception &) {
        return "******";
    }
}

std::map<std::string, JsonValue> parseJsonObject(std::string_view json) {
    return JsonReader(json).readObjectMembers();
}

std::string formUrlEncode(const std::vector<std::pair<std::string, std::string>> & fields) {
    std::string out;
    for (const auto & [name, value] : fields) {
        if (!out.empty())
            out += '&';
        out += encodeFormComponent(name);
        out += '=';
        out += encodeFormComponent(value);
    }
    return out;
}

TokenProvider::TokenProvider(Settings settings_)
    : settings(std::move(settings_))
    , access_token(settings.access_token)
    , refresh_token(settings.refresh_token)
{
    if (access_token.empty() && refresh_token.empty())
        throw std::runtime_error("OAuth: OAuthAccessToken or OAuthRefreshToken is required");

    // The expiry of OAuthAccessToken is not known: the driver uses it until the token exchange
    // endpoint rejects it.

    const auto * cloud = cloudEndpointsForHost(settings.host);

    if (settings.token_exchange_url.empty()) {
        if (!cloud)
            throw std::runtime_error("OAuth: OAuthTokenExchangeUrl is required, because '" + settings.host + "' is not the host of a ClickHouse Cloud service");
        settings.token_exchange_url = std::string(cloud->api_url) + "/.api/auth/tokenExchange";
    }
    if (!isAllowedEndpointUrl(settings.token_exchange_url))
        throw std::runtime_error("OAuth: OAuthTokenExchangeUrl must be an https URL");

    if (!refresh_token.empty()) {
        // The client ID of ClickHouse Cloud is used only with the token endpoint of ClickHouse Cloud:
        // a refresh token is bound to the client that it was issued to.
        if (settings.token_url.empty()) {
            if (!cloud)
                throw std::runtime_error("OAuth: OAuthTokenUrl is required with OAuthRefreshToken, because '" + settings.host + "' is not the host of a ClickHouse Cloud service");
            settings.token_url = std::string(cloud->auth_url) + "/oauth/token";
            if (settings.client_id.empty())
                settings.client_id = cloud->client_id;
        }
        if (settings.client_id.empty())
            throw std::runtime_error("OAuth: OAuthClientId is required with OAuthTokenUrl");
        if (!isAllowedEndpointUrl(settings.token_url))
            throw std::runtime_error("OAuth: OAuthTokenUrl must be an https URL");
    }

    session = std::make_shared<HttpSession>(settings.http);
}

TokenProvider::Response TokenProvider::post(const std::string & endpoint, const std::string & url, std::vector<std::string> headers, std::string body) {
    HttpRequest request;
    request.url = url;
    request.body = std::make_shared<const std::string>(std::move(body));
    request.headers = std::move(headers);

    HttpResponse response(session, std::move(request));
    const auto status = response.getStatus();
    if (status != 200)
        return {status, response.readAll(max_response_size)}; // for the error code only

    // The driver takes tokens only from a complete response: eof() and get() throw if the transfer
    // failed, e.g. if the connection closed before the end of the body.
    std::string response_body;
    try {
        while (!response.eof()) {
            if (response_body.size() == max_response_size)
                throw std::runtime_error("the response is larger than " + std::to_string(max_response_size) + " bytes");
            response_body += response.get();
        }
    }
    catch (const ClickHouseException &) {
        // Its message has text of the response body.
        throw std::runtime_error("Could not read the response of the " + endpoint);
    }
    catch (const std::exception & ex) {
        throw std::runtime_error("Could not read the response of the " + endpoint + ": " + ex.what());
    }
    return {status, std::move(response_body)};
}

bool TokenProvider::accessTokenExpired() const {
    return (access_token_expires_at && now() >= *access_token_expires_at - expiration_buffer_seconds);
}

void TokenProvider::refreshAccessToken() {
    if (!refresh_error.empty())
        throw SqlException(refresh_error, "28000");

    LOG("OAuth: requesting a new access token from " << loggableEndpointUrl(settings.token_url));

    std::vector<std::string> headers = {
        "Content-Type: application/x-www-form-urlencoded",
        "Accept: application/json",
    };
    // RFC 6749, section 2.3.1: HTTP Basic authentication, with the form-encoded client ID and secret.
    if (!settings.client_secret.empty())
        headers.push_back("Authorization: Basic " + encodeBase64(encodeFormComponent(settings.client_id) + ":" + encodeFormComponent(settings.client_secret)));

    const auto response = post("token endpoint", settings.token_url, std::move(headers), formUrlEncode({
        {"grant_type", "refresh_token"},
        {"refresh_token", refresh_token},
        {"client_id", settings.client_id},
    }));

    if (response.status != 200) {
        const auto error_code = knownErrorCode(response.body);
        const auto error = describeErrorResponse(response.status, error_code);
        LOG("OAuth: the token endpoint failed: " << error);
        // RFC 6749, section 5.2: these errors mean that the identity provider rejected the refresh
        // token or the client, so trying again would fail again. The HTTP status does not tell this:
        // other errors, also with status 400 or 401, may be temporary.
        if (error_code == "invalid_grant" || error_code == "invalid_client" || error_code == "unauthorized_client") {
            refresh_error = "The identity provider rejected the OAuth refresh token: " + error;
            throw SqlException(refresh_error, "28000");
        }
        throw std::runtime_error("Could not get a new OAuth access token: " + error);
    }

    std::map<std::string, JsonValue> members;
    try {
        members = parseJsonObject(response.body);
    }
    catch (const std::exception & ex) {
        throw std::runtime_error(std::string("The response of the token endpoint is not valid: ") + ex.what());
    }

    // RFC 6749, section 7.1: the driver must not use an access token of a type that it does not know.
    // The token exchange endpoint takes a Bearer token only.
    const auto token_type = members.find("token_type");
    if (token_type == members.end() || token_type->second.type != JsonValue::Type::String || toLower(token_type->second.text) != "bearer")
        throw std::runtime_error("The token endpoint issued an access token that is not a Bearer token");

    access_token = stringMember(members, "access_token", "token endpoint");
    // Without `expires_in`, the driver uses the access token until the token exchange endpoint rejects it.
    access_token_expires_at.reset();
    const auto expires_in = members.find("expires_in");
    if (expires_in != members.end() && expires_in->second.type == JsonValue::Type::Number) {
        if (const auto seconds = toInteger(expires_in->second.text))
            access_token_expires_at = now() + *seconds;
    }

    // The identity provider may issue a new refresh token, and revoke the old one (RFC 6749, section 6).
    const auto new_refresh_token = members.find("refresh_token");
    if (new_refresh_token != members.end() && new_refresh_token->second.type == JsonValue::Type::String && !new_refresh_token->second.text.empty())
        refresh_token = new_refresh_token->second.text;

    LOG("OAuth: received a new access token");
}

bool TokenProvider::exchangeAccessToken(std::string & rejection) {
    LOG("OAuth: exchanging the access token for a ClickHouse JWT at " << loggableEndpointUrl(settings.token_exchange_url));

    const auto response = post(
        "token exchange endpoint",
        settings.token_exchange_url,
        {
            "Authorization: Bearer " + access_token,
            "Content-Type: application/json; charset=utf-8",
            "Accept: application/json",
        },
        "{\"hostname\": " + Poco::toJSON(settings.host) + "}"
    );

    if (response.status == 401 || response.status == 403) {
        rejection = describeErrorResponse(response.status, knownErrorCode(response.body));
        LOG("OAuth: the token exchange endpoint rejected the access token: " << rejection);
        return false;
    }

    if (response.status != 200)
        throw std::runtime_error("Could not exchange the OAuth access token for a ClickHouse JWT: " + describeErrorResponse(response.status, knownErrorCode(response.body)));

    std::map<std::string, JsonValue> members;
    try {
        members = parseJsonObject(response.body);
    }
    catch (const std::exception & ex) {
        throw std::runtime_error(std::string("The response of the token exchange endpoint is not valid: ") + ex.what());
    }

    jwt = stringMember(members, "token", "token exchange endpoint");
    LOG("OAuth: received a ClickHouse JWT");
    return true;
}

std::string TokenProvider::getJWT() {
    if (!jwt.empty())
        return jwt;

    invalidateJWT();

    bool refreshed = false;
    if (!refresh_token.empty() && (access_token.empty() || accessTokenExpired())) {
        refreshAccessToken();
        refreshed = true;
    }

    std::string rejection;
    if (exchangeAccessToken(rejection))
        return jwt;

    if (refresh_token.empty() || refreshed)
        throw SqlException("The token exchange endpoint rejected the OAuth access token: " + rejection, "28000");

    // The access token may have been revoked, or have expired without the driver knowing when.
    refreshAccessToken();
    if (exchangeAccessToken(rejection))
        return jwt;

    throw SqlException("The token exchange endpoint rejected the OAuth access token that the identity provider issued: " + rejection, "28000");
}

void TokenProvider::invalidateJWT() {
    jwt.clear();
}

} // namespace OAuth

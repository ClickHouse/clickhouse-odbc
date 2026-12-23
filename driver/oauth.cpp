#include "driver/oauth.h"
#include "driver/driver.h"
#include "driver/exception.h"

#include <Poco/Base64Decoder.h>
#include <Poco/Base64Encoder.h> // Poco::BASE64_URL_ENCODING, for Poco::Base64Decoder
#include <Poco/JSONString.h>
#include <Poco/URI.h>

#include <array>
#include <chrono>
#include <iterator>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace OAuth {

namespace {

// A new JWT is requested when the current one expires in less than this, by the `exp` claim of the
// JWT. clickhouse-client uses the same time for its tokens.
constexpr std::int64_t expiration_buffer_seconds = 30;

// The limit for the response of an OAuth endpoint.
constexpr std::size_t max_response_size = 1 << 20;

// Host name suffix, endpoints. The same values as in CloudJWTProvider of clickhouse-client.
const std::array<std::pair<std::string_view, CloudEndpoints>, 3> cloud_endpoints = {{
    {
        ".clickhouse-dev.com",
        {
            "https://console-api-internal.clickhouse-dev.com",
        },
    },
    {
        ".clickhouse-staging.com",
        {
            "https://console-api-internal.clickhouse-staging.com",
        },
    },
    {
        ".clickhouse.cloud",
        {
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

// True for an IPv4 address in 127.0.0.0/8, in dotted-decimal notation. A number with a leading zero
// is not dotted-decimal: curl reads 127.08.0.1 as a host name, and some resolvers read 0177 as octal.
bool isIPv4Loopback(const std::string & host) {
    int octets = 0;
    std::size_t i = 0;

    while (i < host.size()) {
        const auto first_digit = i;
        std::size_t digits = 0;
        unsigned value = 0;
        for (; i < host.size() && host[i] >= '0' && host[i] <= '9' && digits < 3; ++i, ++digits)
            value = value * 10 + static_cast<unsigned>(host[i] - '0');

        if (digits == 0 || value > 255 || (octets == 0 && value != 127))
            return false;
        if (digits > 1 && host[first_digit] == '0')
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

// Decodes base64url (RFC 4648, section 5), with or without padding. Empty if the text is not valid.
std::optional<std::string> decodeBase64Url(const std::string & text) {
    try {
        std::istringstream in(text);
        Poco::Base64Decoder decoder(in, Poco::BASE64_URL_ENCODING | Poco::BASE64_NO_PADDING);
        std::string out{std::istreambuf_iterator<char>(decoder), std::istreambuf_iterator<char>()};
        if (decoder.bad())
            return std::nullopt;
        return out;
    }
    catch (const std::exception &) {
        return std::nullopt; // Poco::DataFormatException: a character that is not base64url
    }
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

// A token that an endpoint issued, for the Authorization header of later requests.
std::string tokenMember(const std::map<std::string, JsonValue> & members, const std::string & name, const std::string & endpoint) {
    auto token = stringMember(members, name, endpoint);
    if (hasControlCharacter(token))
        throw std::runtime_error("The " + endpoint + " issued a token with a control character");
    return token;
}

} // anonymous namespace

std::string hostWithoutRootDot(std::string host) {
    if (host.ends_with('.'))
        host.pop_back();
    return host;
}

const CloudEndpoints * cloudEndpointsForHost(const std::string & host) {
    const auto lower_host = toLower(hostWithoutRootDot(host));
    for (const auto & [suffix, endpoints] : cloud_endpoints) {
        if (lower_host.size() > suffix.size() && lower_host.ends_with(suffix))
            return &endpoints;
    }
    return nullptr;
}

bool isLoopbackHost(const std::string & host) {
    const auto lower_host = toLower(host);
    return (lower_host == "localhost" || lower_host == "::1" || lower_host == "[::1]" || isIPv4Loopback(lower_host));
}

bool isAllowedEndpointUrl(const std::string & url) {
    try {
        const Poco::URI uri(url);
        const auto scheme = toLower(uri.getScheme());
        const auto & host = uri.getHost();

        if (host.empty())
            return false;

        if (scheme == "https")
            return true;
        return (scheme == "http" && isLoopbackHost(host));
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

bool hasControlCharacter(std::string_view text) {
    for (const char ch : text) {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte < 0x20 || byte == 0x7F)
            return true;
    }
    return false;
}

std::string bearerAuthorizationHeader(const std::string & token) {
    if (hasControlCharacter(token))
        throw std::runtime_error("The token for the Authorization header has a control character");
    return "Authorization: Bearer " + token;
}

std::optional<std::int64_t> jwtExpiry(const std::string & jwt) {
    // header.payload.signature (RFC 7515, section 7.1)
    const auto first_dot = jwt.find('.');
    const auto second_dot = (first_dot == std::string::npos ? std::string::npos : jwt.find('.', first_dot + 1));
    if (second_dot == std::string::npos || jwt.find('.', second_dot + 1) != std::string::npos)
        return std::nullopt;

    const auto payload = decodeBase64Url(jwt.substr(first_dot + 1, second_dot - first_dot - 1));
    if (!payload)
        return std::nullopt;

    std::map<std::string, JsonValue> claims;
    try {
        claims = parseJsonObject(*payload);
    }
    catch (const std::exception &) {
        return std::nullopt;
    }

    const auto exp = claims.find("exp");
    if (exp == claims.end() || exp->second.type != JsonValue::Type::Number)
        return std::nullopt;

    // A NumericDate (RFC 7519, section 2) can have a fraction. The text is a JSON number, which the
    // classic locale reads whatever the locale of the application is.
    std::istringstream in(exp->second.text);
    in.imbue(std::locale::classic());

    double seconds = 0;
    in >> seconds;

    // 2^62 seconds are far after any date, and the value fits in std::int64_t.
    constexpr double max_seconds = 4611686018427387904.0;
    if (in.fail() || !in.eof() || !(seconds > 0 && seconds < max_seconds))
        return std::nullopt;
    return static_cast<std::int64_t>(seconds);
}

TokenProvider::TokenProvider(Settings settings_)
    : settings(std::move(settings_))
    , access_token(settings.access_token)
{
    if (access_token.empty())
        throw std::runtime_error("OAuth: OAuthAccessToken is required");

    // The expiry of OAuthAccessToken is not known: the driver uses it until the token exchange
    // endpoint rejects it.

    // ClickHouse Cloud knows its services by their names without the root dot.
    settings.host = hostWithoutRootDot(settings.host);

    const auto * cloud = cloudEndpointsForHost(settings.host);

    if (settings.token_exchange_url.empty()) {
        if (!cloud)
            throw std::runtime_error("OAuth: OAuthTokenExchangeUrl is required, because '" + settings.host + "' is not the host of a ClickHouse Cloud service");
        settings.token_exchange_url = std::string(cloud->api_url) + "/.api/auth/tokenExchange";
    }
    if (!isAllowedEndpointUrl(settings.token_exchange_url))
        throw std::runtime_error("OAuth: OAuthTokenExchangeUrl must be an https URL");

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

bool TokenProvider::jwtExpired() const {
    return (jwt_expires_at && now() >= *jwt_expires_at - expiration_buffer_seconds);
}

bool TokenProvider::exchangeAccessToken(std::string & rejection) {
    LOG("OAuth: exchanging the access token for a ClickHouse JWT at " << loggableEndpointUrl(settings.token_exchange_url));

    const auto response = post(
        "token exchange endpoint",
        settings.token_exchange_url,
        {
            bearerAuthorizationHeader(access_token),
            "Content-Type: application/json; charset=utf-8",
            "Accept: application/json",
            "Accept-Encoding: identity", // without it, the endpoint can choose e.g. gzip, which post() cannot read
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

    jwt = tokenMember(members, "token", "token exchange endpoint");
    jwt_expires_at = jwtExpiry(jwt);
    if (jwt_expires_at) {
        LOG("OAuth: received a ClickHouse JWT, it expires in " << (*jwt_expires_at - now()) << " seconds");
    }
    else {
        LOG("OAuth: received a ClickHouse JWT without an 'exp' claim that the driver can read, it is used until the server rejects it");
    }

    return true;
}

std::string TokenProvider::getJWT() {
    if (!jwt.empty()) {
        if (!jwtExpired())
            return jwt;
        LOG("OAuth: the ClickHouse JWT expires in less than " << expiration_buffer_seconds << " seconds, getting a new one");
    }

    invalidateJWT();

    std::string rejection;
    if (exchangeAccessToken(rejection))
        return jwt;

    throw SqlException("The token exchange endpoint rejected the OAuth access token: " + rejection, "28000");
}

void TokenProvider::invalidateJWT() {
    jwt.clear();
    jwt_expires_at.reset();
}

void TokenProvider::setTimeouts(std::uint32_t connection_timeout, std::uint32_t timeout) {
    session->settings.connection_timeout = connection_timeout;
    session->settings.timeout = timeout;
}

} // namespace OAuth

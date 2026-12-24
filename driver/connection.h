#pragma once

#include "driver/driver.h"
#include "driver/environment.h"
#include "driver/config/config.h"

#include "driver/http_client.h"
#include "driver/oauth.h"

#include <Poco/URI.h>

#include <memory>
#include <mutex>
#include <optional>

class DescriptorRecord;
class Descriptor;
class Statement;

// Returns the value of a configuration attribute in a form that is safe to write to the log or to
// an error message: secrets are masked.
std::string loggableValue(const std::string & key, const std::string & value);

class Connection
    : public Child<Environment, Connection>
{
private:
    using ChildType = Child<Environment, Connection>;
    const std::string session_id;
    std::string url;

public: // Configuration fields.
    std::string dsn;
    std::string proto;
    std::string username;
    std::string password;
    std::string server;
    std::uint16_t port = 0;
    std::uint32_t connection_timeout = 0;
    std::uint32_t timeout = 0;
    bool verify_connection_early = false;
    std::string sslmode;
    std::string privateKeyFile;
    std::string certificateFile;
    std::string caLocation;
    std::string path;
    std::string default_format;
    std::string database;
    bool huge_int_as_string = false;
    std::int32_t stringmaxlength = 0;
    bool auto_session_id = false;
    std::string client_name;
    bool enable_http_compression = true;
    bool sql_compatibility_settings = false;
    std::string access_token;
    std::string oauth_access_token;
    std::string oauth_token_exchange_url;

public:
    std::shared_ptr<HttpSession> session;
    int redirect_limit = 10;

    // Set if OAuthAccessToken is configured.
    std::unique_ptr<OAuth::TokenProvider> oauth;

public:
    explicit Connection(Environment & environment);

    // Lookup TypeInfo for given name of type.
    const TypeInfo & getTypeInfo(const std::string & type_name, const std::string & type_name_without_parameters) const;

    Poco::URI getUri() const;

    void connect(const std::string & connection_string);

    void setConnectionTimeout(SQLUINTEGER value);
    void setTimeout(SQLUINTEGER value);

    // Restore the connection attributes that SQLSetConnectAttr changes to their values at the connect.
    void resetConnectionAttributes();

    // Return a Base64 encoded string of "user:password".
    std::string buildCredentialsString() const;

    // Return the Authorization header for a request to the server. With OAuth, this can send a
    // request to the token exchange endpoint first.
    std::string buildAuthorizationHeader();

    // Return a crafted User-Agent string.
    std::string buildUserAgentString() const;

    // Reset the descriptor and initialize it with default attributes.
    void initAsAD(Descriptor & desc, bool user = false); // as Application Descriptor
    void initAsID(Descriptor & desc); // as Implementation Descriptor

    // Reset the descriptor and initialize it with default attributes.
    void initAsDesc(Descriptor & desc, SQLINTEGER role, bool user = false); // ARD, APD, IRD, IPD

    // Reset the descriptor record and initialize it with default attributes.
    void initAsADRec(DescriptorRecord & rec); // as a record of Application Descriptor
    void initAsIDRec(DescriptorRecord & rec); // as a record of Implementation Descriptor

    // Reset the descriptor record and initialize it with default attributes.
    void initAsDescRec(DescriptorRecord & rec, SQLINTEGER desc_role); // ARD, APD, IRD, IPD

    // Leave unimplemented for general case.
    template <typename T> T & allocateChild();
    template <typename T> void deallocateChild(SQLHANDLE) noexcept;

private:
    // Explicit ODBC attributes survive configuration resets, including a value of zero.
    std::optional<SQLUINTEGER> connection_timeout_override;
    std::optional<SQLUINTEGER> timeout_override;

    // Reset all configuration fields to their default/unintialized values.
    void resetConfiguration();

    // Set configuration fields to:
    //     a) values from connection string, or
    //     b) values from DSN, if unintialized, or
    //     c) values deduced from values of other fields, if unintialized.
    void setConfiguration(const key_value_map_t & cs_fields, const key_value_map_t & dsn_fields);

    // Verify the connection and credentials by trying to remotely execute a simple "SELECT 1" query.
    void verifyConnection();

private:
    // The values of the attributes that SQLSetConnectAttr changes, at the end of the connect. They include the
    // attributes that the application set before the connect. A reset restores these values, not the defaults: on a
    // pool hit, unixODBC does not send the pre-connect attributes of the next user to the driver.
    std::string database_at_connect;
    SQLUINTEGER metadata_id_at_connect = SQL_FALSE;
    SQLUINTEGER connection_timeout_at_connect = 0;
    SQLUINTEGER timeout_at_connect = 0;
    std::optional<SQLUINTEGER> connection_timeout_override_at_connect;
    std::optional<SQLUINTEGER> timeout_override_at_connect;

    std::unordered_map<SQLHANDLE, std::shared_ptr<Descriptor>> descriptors;
    std::unordered_map<SQLHANDLE, std::shared_ptr<Statement>> statements;
};

template <> Descriptor& Connection::allocateChild<Descriptor>();
template <> void Connection::deallocateChild<Descriptor>(SQLHANDLE handle) noexcept;

template <> Statement& Connection::allocateChild<Statement>();
template <> void Connection::deallocateChild<Statement>(SQLHANDLE handle) noexcept;

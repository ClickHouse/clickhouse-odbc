#include "driver/platform/platform.h"
#include "driver/test/client_utils.h"
#include "driver/test/client_test_base.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

// The SQLSTATE of the first diagnostic record of the handle, or an empty string if the handle has no record.
std::string getSqlState(SQLSMALLINT handle_type, SQLHANDLE handle)
{
    PTChar state[6] = {};
    PTChar message[1024] = {};
    SQLINTEGER native_error = 0;
    SQLSMALLINT message_length = 0;
    const auto rc = SQLGetDiagRec(
        handle_type, handle, 1, ptcharCast(state), &native_error, ptcharCast(message), std::size(message), &message_length);
    if (!SQL_SUCCEEDED(rc))
        return {};
    return toUTF8(state);
}

} // namespace

class ConnectionAttributesTest
    : public ClientTestBase
{
protected:
    std::string getCurrentCatalog(SQLINTEGER & length_in_bytes)
    {
        PTChar buffer[256] = {};
        length_in_bytes = -1;
        ODBC_CALL_ON_DBC_THROW(hdbc, SQLGetConnectAttr(
            hdbc, SQL_ATTR_CURRENT_CATALOG, buffer, sizeof(buffer), &length_in_bytes));
        return toUTF8(buffer);
    }

    // SQL_IS_UINTEGER tells the Driver Manager that a driver-defined attribute is an integer. For the ODBC-defined
    // integer attributes, the length is ignored.
    SQLUINTEGER getUIntegerAttr(SQLINTEGER attribute)
    {
        SQLUINTEGER value = 0xDEADBEEF;
        ODBC_CALL_ON_DBC_THROW(hdbc, SQLGetConnectAttr(hdbc, attribute, &value, SQL_IS_UINTEGER, nullptr));
        return value;
    }

    SQLRETURN setUIntegerAttr(SQLINTEGER attribute, SQLUINTEGER value)
    {
        return SQLSetConnectAttr(
            hdbc, attribute, reinterpret_cast<SQLPOINTER>(static_cast<std::uintptr_t>(value)), SQL_IS_UINTEGER);
    }
};

/***********************************************************************************************************************
 * SQL_ATTR_CURRENT_CATALOG
 ***********************************************************************************************************************
 * 1. "A character string containing the name of the catalog to be used by the data source." In ClickHouse, the
 *    catalog is the database.
 * 2. SQLGetInfo(SQL_DATABASE_NAME) is the name of the current database: "In ODBC 3.x, the value returned for this
 *    InfoType can also be returned by calling SQLGetConnectAttr with an Attribute argument of
 *    SQL_ATTR_CURRENT_CATALOG."
 * 3. SQLGetConnectAttr returns in *StringLengthPtr the total number of bytes, excluding the null-termination character,
 *    available to return in *ValuePtr. If ValuePtr is a null pointer, *StringLengthPtr still gets the length.
 * 4. If the value is greater than or equal to BufferLength, the data in *ValuePtr is truncated to BufferLength minus the
 *    length of a null-termination character and is null-terminated by the driver, and the function returns
 *    SQL_SUCCESS_WITH_INFO with SQLSTATE 01004 (String data, right truncated).
 **********************************************************************************************************************/
TEST_F(ConnectionAttributesTest, CurrentCatalogIsTheDatabaseOfTheConnection)
{
    const auto server_database = singleStringQuery("SELECT currentDatabase()");
    ASSERT_TRUE(server_database.has_value());

    SQLINTEGER length = 0;
    EXPECT_EQ(getCurrentCatalog(length), *server_database);
    EXPECT_EQ(length, static_cast<SQLINTEGER>(fromUTF8<PTChar>(*server_database).size() * sizeof(PTChar)));

    PTChar database_name[256] = {};
    SQLSMALLINT database_name_length = -1;
    ODBC_CALL_ON_DBC_THROW(hdbc, SQLGetInfo(hdbc, SQL_DATABASE_NAME, database_name, sizeof(database_name), &database_name_length));
    EXPECT_EQ(toUTF8(database_name), *server_database);
}

namespace {

// The length that SQLGetConnectAttr reports for a truncated value, or for a NULL ValuePtr.
// For an ANSI application, with either driver, the Windows Driver Manager reports in these two cases the length of the
// value in UTF-16: 14 for the 7-byte value "default". With a buffer that is large enough, it reports the length in the
// encoding of the application (CurrentCatalogIsTheDatabaseOfTheConnection). unixODBC reports the length in the
// encoding of the application in all cases, so the exact length is checked there.
void expectTruncatedLength(SQLINTEGER length, const std::string & value)
{
    const auto full_length = static_cast<SQLINTEGER>(fromUTF8<PTChar>(value).size() * sizeof(PTChar));
#if defined(_win_) && !defined(UNICODE)
    const auto utf16_length = static_cast<SQLINTEGER>(fromUTF8<char16_t>(value).size() * sizeof(char16_t));
    EXPECT_TRUE(length == full_length || length == utf16_length)
        << "length: " << length << ", expected: " << full_length << " or " << utf16_length;
#else
    EXPECT_EQ(length, full_length);
#endif
}

} // namespace

TEST_F(ConnectionAttributesTest, CurrentCatalogTruncated)
{
    const auto server_database = singleStringQuery("SELECT currentDatabase()");
    ASSERT_TRUE(server_database.has_value());
    const auto database = fromUTF8<PTChar>(*server_database);
    ASSERT_FALSE(database.empty());

    // A buffer of at most the length of the value, in characters: the value and its null-termination character do
    // not fit.
    const auto buffer_size = std::min<std::size_t>(database.size(), 3);
    PTChar small_buffer[3] = {'x', 'x', 'x'};
    SQLINTEGER length = -1;
    ASSERT_EQ(SQLGetConnectAttr(hdbc, SQL_ATTR_CURRENT_CATALOG, small_buffer,
        static_cast<SQLINTEGER>(buffer_size * sizeof(PTChar)), &length), SQL_SUCCESS_WITH_INFO);
    EXPECT_EQ(getSqlState(SQL_HANDLE_DBC, hdbc), "01004");
    expectTruncatedLength(length, *server_database);
    EXPECT_EQ(std::basic_string<PTChar>(small_buffer, std::size(small_buffer)),
        database.substr(0, buffer_size - 1) + std::basic_string<PTChar>(1, PTChar{})
            + std::basic_string<PTChar>(std::size(small_buffer) - buffer_size, 'x'));

    length = -1;
    ASSERT_TRUE(SQL_SUCCEEDED(SQLGetConnectAttr(hdbc, SQL_ATTR_CURRENT_CATALOG, nullptr, 0, &length)));
    expectTruncatedLength(length, *server_database);
}

/***********************************************************************************************************************
 * SQL_ATTR_METADATA_ID: "The default value is SQL_FALSE." It can be set before or after the connection is made, and
 * an attribute that the application sets before it connects persists after the connection.
 **********************************************************************************************************************/
class MetadataIdTest
    : public ClientTestBaseMixin<::testing::TestWithParam<std::tuple<SQLUINTEGER, bool>>>
{
public:
    MetadataIdTest()
        : ClientTestBaseMixin(/*skip_connect=*/true)
    {
    }
};

TEST_P(MetadataIdTest, SetThenGet)
{
    const auto [value, before_connect] = GetParam();
    const auto set = [&] {
        ODBC_CALL_ON_DBC_THROW(hdbc, SQLSetConnectAttr(
            hdbc, SQL_ATTR_METADATA_ID, reinterpret_cast<SQLPOINTER>(static_cast<std::uintptr_t>(value)), 0));
    };

    if (before_connect)
        set();

    connectWithDSN(TestEnvironment::getInstance().getDSN());

    SQLUINTEGER result = 0xDEADBEEF;
    if (!before_connect) {
        ODBC_CALL_ON_DBC_THROW(hdbc, SQLGetConnectAttr(hdbc, SQL_ATTR_METADATA_ID, &result, 0, nullptr));
        EXPECT_EQ(result, static_cast<SQLUINTEGER>(SQL_FALSE));
        set();
    }

    result = 0xDEADBEEF;
    ODBC_CALL_ON_DBC_THROW(hdbc, SQLGetConnectAttr(hdbc, SQL_ATTR_METADATA_ID, &result, 0, nullptr));
    EXPECT_EQ(result, value);

    // Each later set on the connection changes the value: to the other value, and back.
    const SQLUINTEGER other = (value == SQL_TRUE ? SQL_FALSE : SQL_TRUE);
    for (const SQLUINTEGER next : {other, value}) {
        ODBC_CALL_ON_DBC_THROW(hdbc, SQLSetConnectAttr(
            hdbc, SQL_ATTR_METADATA_ID, reinterpret_cast<SQLPOINTER>(static_cast<std::uintptr_t>(next)), 0));
        result = 0xDEADBEEF;
        ODBC_CALL_ON_DBC_THROW(hdbc, SQLGetConnectAttr(hdbc, SQL_ATTR_METADATA_ID, &result, 0, nullptr));
        EXPECT_EQ(result, next);
    }
}

INSTANTIATE_TEST_SUITE_P(ConnectionAttributes, MetadataIdTest,
    ::testing::Combine(
        ::testing::Values(SQLUINTEGER{SQL_TRUE}, SQLUINTEGER{SQL_FALSE}),
        ::testing::Bool()
    ),
    [](const auto & info) {
        return std::string(std::get<0>(info.param) == SQL_TRUE ? "True" : "False")
            + (std::get<1>(info.param) ? "BeforeConnect" : "AfterConnect");
    }
);

#if defined(SQL_ATTR_RESET_CONNECTION)

/***********************************************************************************************************************
 * SQL_ATTR_RESET_CONNECTION (ODBC 3.8)
 ***********************************************************************************************************************
 * 1. "SQL_ATTR_RESET_CONNECTION will be set just before the Driver Manager puts a connection in the connection pool,
 *    allowing the driver to reset the other connection attributes to their default values." The next user of the
 *    pooled connection gets the attributes of a new connection.
 * 2. "SQL_RESET_CONNECTION_YES is the only valid value for this attribute."
 * 3. "SQL_ATTR_RESET_CONNECTION is only used in communication between the Driver Manager and a driver. An application
 *    cannot set this attribute directly." unixODBC passes the call of an application to the driver, so the tests set
 *    it as the Driver Manager does. If the Windows Driver Manager rejects the call itself, the tests are skipped there.
 * 4. The reset restores the values of the connect, also of the attributes that the application set before the connect.
 *    On a pool hit, unixODBC does not send the pre-connect attributes of the next user to the driver (it gives the
 *    handle those of the pooled connection), so a reset to the defaults would lose them for an application that sets
 *    them before each connect. The Windows Driver Manager sets the pre-connect attributes of the next user itself.
 * 5. With the connection pooling of the Driver Manager (CH_ODBC_TEST_CONNECTION_POOLING), a test checks that the next
 *    user of a pooled connection gets the attributes of the connect.
 **********************************************************************************************************************/
class ResetConnectionTest
    : public ConnectionAttributesTest
{
protected:
    SQLRETURN resetConnection(SQLUINTEGER value)
    {
        return SQLSetConnectAttr(
            hdbc, SQL_ATTR_RESET_CONNECTION, reinterpret_cast<SQLPOINTER>(static_cast<std::uintptr_t>(value)), SQL_IS_UINTEGER);
    }

    // True if the Windows Driver Manager rejected SQL_ATTR_RESET_CONNECTION itself, without a call to the driver.
    bool rejectedByDriverManager([[maybe_unused]] SQLRETURN rc)
    {
#if defined(_win_)
        return rc == SQL_ERROR
            && extract_diagnostics(hdbc, SQL_HANDLE_DBC).find("Driver Manager") != std::string::npos;
#else
        return false;
#endif
    }

    // StringLength is the length of the value in bytes. For a Unicode application and an ANSI driver, unixODBC converts
    // StringLength characters of the value, not bytes (DriverManager/SQLSetConnectAttrW.c), and then gives the driver
    // StringLength / sizeof(SQLWCHAR) as the length. The null characters after the value make the buffer as long as
    // that read. SQL_NTS is not an alternative: the Unicode driver rejects it (#714).
    void setCurrentCatalog(const std::string & catalog)
    {
        auto value = fromUTF8<PTChar>(catalog);
        const auto length_in_bytes = value.size() * sizeof(PTChar);
        value.resize(length_in_bytes);
        ODBC_CALL_ON_DBC_THROW(hdbc, SQLSetConnectAttr(
            hdbc, SQL_ATTR_CURRENT_CATALOG, value.data(), static_cast<SQLINTEGER>(length_in_bytes)));

        // The driver got the value without the null characters.
        SQLINTEGER length = -1;
        getCurrentCatalog(length);
        EXPECT_EQ(length, static_cast<SQLINTEGER>(length_in_bytes));
    }

    void disconnect()
    {
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLFreeHandle(SQL_HANDLE_STMT, hstmt));
        hstmt = nullptr;
        ODBC_CALL_ON_DBC_THROW(hdbc, SQLDisconnect(hdbc));
    }

    // Changes the attributes as a user of the connection can, resets the connection, and checks that the attributes
    // and the database of the queries are those of the connect again.
    void changeResetAndCheck()
    {
        SQLINTEGER length = 0;
        const auto connect_catalog = getCurrentCatalog(length);
        const auto connect_database = singleStringQuery("SELECT currentDatabase()");
        ASSERT_TRUE(connect_database.has_value());
        const std::string other_catalog = (connect_catalog == "default" ? "system" : "default");

        ODBC_CALL_ON_DBC_THROW(hdbc, setUIntegerAttr(SQL_ATTR_METADATA_ID, SQL_TRUE));
        setCurrentCatalog(other_catalog);
        ASSERT_EQ(getUIntegerAttr(SQL_ATTR_METADATA_ID), static_cast<SQLUINTEGER>(SQL_TRUE));
        ASSERT_EQ(getCurrentCatalog(length), other_catalog);

        const auto rc = resetConnection(SQL_RESET_CONNECTION_YES);
        if (rejectedByDriverManager(rc))
            GTEST_SKIP() << "The Driver Manager does not pass SQL_ATTR_RESET_CONNECTION to the driver";
        ASSERT_EQ(rc, SQL_SUCCESS) << extract_diagnostics(hdbc, SQL_HANDLE_DBC);

        EXPECT_EQ(getUIntegerAttr(SQL_ATTR_METADATA_ID), static_cast<SQLUINTEGER>(SQL_FALSE));
        EXPECT_EQ(getCurrentCatalog(length), connect_catalog);
        EXPECT_EQ(singleStringQuery("SELECT currentDatabase()"), connect_database);
    }
};

TEST_F(ResetConnectionTest, RestoresTheAttributesOfTheConnect)
{
    changeResetAndCheck();
}

// The catalog after the reset is the Database of the connection string, not the default database of the server.
TEST_F(ResetConnectionTest, RestoresTheDatabaseOfTheConnectionString)
{
    disconnect();
    connect("DSN=" + TestEnvironment::getInstance().getDSN() + ";Database=system");
    changeResetAndCheck();
}

// An attribute that the application set before the connect keeps that value after the reset.
TEST_F(ResetConnectionTest, RestoresTheAttributesSetBeforeTheConnect)
{
    disconnect();
    ODBC_CALL_ON_DBC_THROW(hdbc, setUIntegerAttr(SQL_ATTR_METADATA_ID, SQL_TRUE));
    connectWithDSN(TestEnvironment::getInstance().getDSN());
    ASSERT_EQ(getUIntegerAttr(SQL_ATTR_METADATA_ID), static_cast<SQLUINTEGER>(SQL_TRUE));

    ODBC_CALL_ON_DBC_THROW(hdbc, setUIntegerAttr(SQL_ATTR_METADATA_ID, SQL_FALSE));
    const auto rc = resetConnection(SQL_RESET_CONNECTION_YES);
    if (rejectedByDriverManager(rc))
        GTEST_SKIP() << "The Driver Manager does not pass SQL_ATTR_RESET_CONNECTION to the driver";
    ASSERT_EQ(rc, SQL_SUCCESS) << extract_diagnostics(hdbc, SQL_HANDLE_DBC);

    EXPECT_EQ(getUIntegerAttr(SQL_ATTR_METADATA_ID), static_cast<SQLUINTEGER>(SQL_TRUE));
}

TEST_F(ResetConnectionTest, AttributesSetAfterTheResetApply)
{
    const auto rc = resetConnection(SQL_RESET_CONNECTION_YES);
    if (rejectedByDriverManager(rc))
        GTEST_SKIP() << "The Driver Manager does not pass SQL_ATTR_RESET_CONNECTION to the driver";
    ASSERT_EQ(rc, SQL_SUCCESS) << extract_diagnostics(hdbc, SQL_HANDLE_DBC);

    ODBC_CALL_ON_DBC_THROW(hdbc, setUIntegerAttr(SQL_ATTR_METADATA_ID, SQL_TRUE));
    setCurrentCatalog("system");

    SQLINTEGER length = 0;
    EXPECT_EQ(getUIntegerAttr(SQL_ATTR_METADATA_ID), static_cast<SQLUINTEGER>(SQL_TRUE));
    EXPECT_EQ(getCurrentCatalog(length), "system");
}

TEST_F(ResetConnectionTest, OnlyYesIsValid)
{
    ODBC_CALL_ON_DBC_THROW(hdbc, setUIntegerAttr(SQL_ATTR_METADATA_ID, SQL_TRUE));

    const auto rc = resetConnection(SQL_RESET_CONNECTION_YES + 1);
    if (rejectedByDriverManager(rc))
        GTEST_SKIP() << "The Driver Manager does not pass SQL_ATTR_RESET_CONNECTION to the driver";
    ASSERT_EQ(rc, SQL_ERROR);
    EXPECT_EQ(getSqlState(SQL_HANDLE_DBC, hdbc), "HY024");
    EXPECT_EQ(getUIntegerAttr(SQL_ATTR_METADATA_ID), static_cast<SQLUINTEGER>(SQL_TRUE));
}

// The connection handle of the driver behind a connection of the Driver Manager.
static SQLHDBC driverConnection(SQLHDBC dbc)
{
    SQLHDBC driver_dbc = nullptr;
    ODBC_CALL_ON_DBC_THROW(dbc, SQLGetInfo(dbc, SQL_DRIVER_HDBC, &driver_dbc, sizeof(driver_dbc), nullptr));
    return driver_dbc;
}

// Three users, one after the other, connect with a connection string that no other test uses, so the pool has only the
// connection of the first user for the next one.
TEST_F(ResetConnectionTest, PooledConnectionHasTheAttributesOfTheConnect)
{
    if (!TestEnvironment::connectionPooling())
        GTEST_SKIP() << "Runs only with the connection pooling of the Driver Manager (CH_ODBC_TEST_CONNECTION_POOLING)";

    const auto dsn = TestEnvironment::getInstance().getDSN();
    const auto pooled_connection_string = "DSN=" + dsn + ";ClientName=PooledConnectionTest";
    const auto renew_handle = [&] {
        ODBC_CALL_ON_DBC_THROW(hdbc, SQLFreeHandle(SQL_HANDLE_DBC, hdbc));
        hdbc = nullptr;
        ODBC_CALL_ON_ENV_THROW(henv, SQLAllocHandle(SQL_HANDLE_DBC, henv, &hdbc));
    };

    SQLHDBC first_driver_dbc = nullptr;
    SQLINTEGER length = 0;
    std::string connect_catalog;
    std::string other_catalog;

    // A user changes the attributes and gives the connection back to the pool, which resets it.
    const auto change_and_give_back = [&] {
        ODBC_CALL_ON_DBC_THROW(hdbc, setUIntegerAttr(SQL_ATTR_METADATA_ID, SQL_TRUE));
        setCurrentCatalog(other_catalog);
        EXPECT_EQ(getCurrentCatalog(length), other_catalog);
        disconnect();
        renew_handle();
    };

    // The next user gets the pooled connection, with the attributes of the connect.
    const auto connect_and_check = [&] {
        connect(pooled_connection_string);
        EXPECT_EQ(driverConnection(hdbc), first_driver_dbc) << "The Driver Manager did not give the pooled connection";
        EXPECT_EQ(getUIntegerAttr(SQL_ATTR_METADATA_ID), static_cast<SQLUINTEGER>(SQL_FALSE));
        EXPECT_EQ(getCurrentCatalog(length), connect_catalog);
    };

    // The first user.
    disconnect();
    renew_handle();
    connect(pooled_connection_string);
    first_driver_dbc = driverConnection(hdbc);
    connect_catalog = getCurrentCatalog(length);
    other_catalog = (connect_catalog == "default" ? "system" : "default");
    change_and_give_back();

    // Connections with other connection strings cannot get the pooled connection. Without pooling, the driver freed
    // the connection of the first user, and a new connection can get the same handle by chance: these connections
    // make it unlikely that the second user gets it (one connection was not enough). Each one has a connection string
    // of its own, so that a pool with a maximum size per connection string does not make them wait.
    struct Connections
    {
        std::vector<SQLHDBC> handles;
        ~Connections()
        {
            for (const auto dbc : handles) {
                SQLDisconnect(dbc);
                SQLFreeHandle(SQL_HANDLE_DBC, dbc);
            }
        }
    } others;
    for (int i = 0; i < 8; ++i) {
        auto other_connection_string
            = fromUTF8<PTChar>("DSN=" + dsn + ";ClientName=PooledConnectionTestOther" + std::to_string(i));
        SQLHDBC other_dbc = nullptr;
        ODBC_CALL_ON_ENV_THROW(henv, SQLAllocHandle(SQL_HANDLE_DBC, henv, &other_dbc));
        others.handles.push_back(other_dbc);
        ODBC_CALL_ON_DBC_THROW(other_dbc, SQLDriverConnect(other_dbc, NULL, ptcharCast(other_connection_string.data()),
            SQL_NTS, NULL, 0, NULL, SQL_DRIVER_NOPROMPT));
        EXPECT_NE(driverConnection(other_dbc), first_driver_dbc) << "A new connection got the handle of the first user";
    }

    // The second user, and a third one after the second changed the attributes again: each return to the pool resets
    // them, not only the first one.
    {
        SCOPED_TRACE("second user");
        connect_and_check();
        change_and_give_back();
    }
    {
        SCOPED_TRACE("third user");
        connect_and_check();
    }
}

#endif

/***********************************************************************************************************************
 * Transactions. SQLGetInfo(SQL_TXN_CAPABLE) is SQL_TC_NONE: ClickHouse has no transactions over this driver.
 * 1. "Drivers or data sources that do not support transactions ... are effectively always in autocommit mode."
 *    SQL_AUTOCOMMIT_ON is also the default of SQL_ATTR_AUTOCOMMIT.
 * 2. SQL_ATTR_CONNECTION_DEAD is SQL_CD_FALSE while the connection is active.
 **********************************************************************************************************************/
TEST_F(ConnectionAttributesTest, AutocommitIsOn)
{
    SQLUSMALLINT txn_capable = 0xFFFF;
    ODBC_CALL_ON_DBC_THROW(hdbc, SQLGetInfo(hdbc, SQL_TXN_CAPABLE, &txn_capable, sizeof(txn_capable), nullptr));
    ASSERT_EQ(txn_capable, SQL_TC_NONE);

    EXPECT_EQ(getUIntegerAttr(SQL_ATTR_AUTOCOMMIT), static_cast<SQLUINTEGER>(SQL_AUTOCOMMIT_ON));

    ODBC_CALL_ON_DBC_THROW(hdbc, setUIntegerAttr(SQL_ATTR_AUTOCOMMIT, SQL_AUTOCOMMIT_ON));
    EXPECT_EQ(getUIntegerAttr(SQL_ATTR_AUTOCOMMIT), static_cast<SQLUINTEGER>(SQL_AUTOCOMMIT_ON));
}

TEST_F(ConnectionAttributesTest, ConnectionIsNotDead)
{
    EXPECT_EQ(getUIntegerAttr(SQL_ATTR_CONNECTION_DEAD), static_cast<SQLUINTEGER>(SQL_CD_FALSE));
}

/***********************************************************************************************************************
 * CH_SQL_ATTR_DRIVERLOG: the driver-specific attribute that turns the driver log (the DriverLog DSN key) on or off.
 * The log setting is global to the driver, so the test restores it.
 **********************************************************************************************************************/
TEST_F(ConnectionAttributesTest, DriverLogOnOff)
{
    const auto initial = getUIntegerAttr(CH_SQL_ATTR_DRIVERLOG);
    ASSERT_TRUE(initial == SQL_OPT_TRACE_ON || initial == SQL_OPT_TRACE_OFF) << initial;

    auto restore = [this](const SQLUINTEGER * value) {
        if (!SQL_SUCCEEDED(setUIntegerAttr(CH_SQL_ATTR_DRIVERLOG, *value)))
            ADD_FAILURE() << "Cannot restore CH_SQL_ATTR_DRIVERLOG: " << extract_diagnostics(hdbc, SQL_HANDLE_DBC);
    };
    const auto restore_guard = std::unique_ptr<const SQLUINTEGER, decltype(restore)>(&initial, restore);

    for (const SQLUINTEGER value : {SQLUINTEGER{SQL_OPT_TRACE_OFF}, SQLUINTEGER{SQL_OPT_TRACE_ON}, SQLUINTEGER{SQL_OPT_TRACE_OFF}}) {
        ODBC_CALL_ON_DBC_THROW(hdbc, setUIntegerAttr(CH_SQL_ATTR_DRIVERLOG, value));
        EXPECT_EQ(getUIntegerAttr(CH_SQL_ATTR_DRIVERLOG), value);
    }
}

/***********************************************************************************************************************
 * SQLNativeSql
 ***********************************************************************************************************************
 * 1. "SQLNativeSql returns the SQL string as modified by the driver. SQLNativeSql does not execute the SQL statement."
 * 2. TextLength1 is the length in characters of *InStatementText, or SQL_NTS.
 * 3. *TextLength2Ptr gets the total number of characters, excluding the null-termination character, available to return.
 *    If OutStatementText is NULL, *TextLength2Ptr still gets that number.
 * 4. If that number is greater than or equal to BufferLength, the string is truncated to BufferLength minus the length
 *    of a null-termination character, and the function returns SQL_SUCCESS_WITH_INFO with SQLSTATE 01004.
 **********************************************************************************************************************/
class NativeSqlTest
    : public ClientTestWithParamBase<std::string>
{
};

TEST_P(NativeSqlTest, StatementWithoutEscapeSequences)
{
    const auto & query = GetParam();
    auto in = fromUTF8<PTChar>(query);
    PTChar out[512] = {};
    SQLINTEGER out_length = -1;

    ASSERT_EQ(SQLNativeSql(hdbc, ptcharCast(in.data()), SQL_NTS, ptcharCast(out), std::size(out), &out_length), SQL_SUCCESS)
        << extract_diagnostics(hdbc, SQL_HANDLE_DBC);
    EXPECT_EQ(toUTF8(out), query);
    EXPECT_EQ(out_length, static_cast<SQLINTEGER>(in.size()));

    // The same statement, with its length in characters.
    PTChar out2[512] = {};
    out_length = -1;
    ASSERT_EQ(SQLNativeSql(hdbc, ptcharCast(in.data()), static_cast<SQLINTEGER>(in.size()), ptcharCast(out2), std::size(out2), &out_length),
        SQL_SUCCESS) << extract_diagnostics(hdbc, SQL_HANDLE_DBC);
    EXPECT_EQ(toUTF8(out2), query);
    EXPECT_EQ(out_length, static_cast<SQLINTEGER>(in.size()));
}

INSTANTIATE_TEST_SUITE_P(ConnectionAttributes, NativeSqlTest,
    ::testing::Values(
        "SELECT 1",
        "SELECT number, toString(number) AS s FROM numbers(3) WHERE number > 0 ORDER BY number DESC",
        "INSERT INTO t (a, b) VALUES (1, 'x')"
    )
);

TEST_F(ConnectionAttributesTest, NativeSqlLengthOfTheInput)
{
    auto in = fromUTF8<PTChar>("SELECT 12345");
    PTChar out[64] = {};
    SQLINTEGER out_length = -1;

    ASSERT_EQ(SQLNativeSql(hdbc, ptcharCast(in.data()), 8, ptcharCast(out), std::size(out), &out_length), SQL_SUCCESS)
        << extract_diagnostics(hdbc, SQL_HANDLE_DBC);
    EXPECT_EQ(toUTF8(out), "SELECT 1");
    EXPECT_EQ(out_length, 8);
}

TEST_F(ConnectionAttributesTest, NativeSqlTruncated)
{
    auto in = fromUTF8<PTChar>("SELECT 12345");
    PTChar out[6] = {'x', 'x', 'x', 'x', 'x', 'x'};
    SQLINTEGER out_length = -1;

    ASSERT_EQ(SQLNativeSql(hdbc, ptcharCast(in.data()), SQL_NTS, ptcharCast(out), std::size(out), &out_length),
        SQL_SUCCESS_WITH_INFO);
    EXPECT_EQ(getSqlState(SQL_HANDLE_DBC, hdbc), "01004");
    EXPECT_EQ(out_length, 12);
    EXPECT_EQ(toUTF8(std::basic_string<PTChar>(out, std::size(out))), std::string("SELEC\0", 6));

    out_length = -1;
    ASSERT_TRUE(SQL_SUCCEEDED(SQLNativeSql(hdbc, ptcharCast(in.data()), SQL_NTS, nullptr, 0, &out_length)));
    EXPECT_EQ(out_length, 12);
}

/***********************************************************************************************************************
 * SQLEndTran
 ***********************************************************************************************************************
 * 1. "Drivers or data sources that do not support transactions (SQLGetInfo option SQL_TXN_CAPABLE is SQL_TC_NONE)
 *    are effectively always in autocommit mode and therefore always return SQL_SUCCESS for SQLEndTran whether or not
 *    they are called with a CompletionType of SQL_COMMIT or SQL_ROLLBACK."
 * 2. For an environment handle, the Driver Manager calls SQLEndTran in each driver associated with the environment.
 *    "When a driver is in autocommit mode, the Driver Manager does not call SQLEndTran in the driver": the Windows
 *    Driver Manager answers itself. unixODBC calls the driver also in autocommit mode. For an environment handle, it
 *    calls SQLEndTran(SQL_HANDLE_DBC, ...) for each connection of the environment that has a statement allocated, not
 *    with the driver's environment handle.
 * 3. "If the SQL_CURSOR_ROLLBACK_BEHAVIOR or SQL_CURSOR_COMMIT_BEHAVIOR value equals SQL_CB_PRESERVE, SQLEndTran does
 *    not affect open cursors associated with the connection. Cursors remain at the row they pointed to prior to the
 *    call to SQLEndTran."
 **********************************************************************************************************************/
class EndTranTest
    : public ClientTestWithParamBase<std::tuple<SQLSMALLINT, SQLSMALLINT>>
{
protected:
    std::int64_t fetchNumber()
    {
        SQLBIGINT value = -1;
        SQLLEN indicator = 0;
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLFetch(hstmt));
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetData(hstmt, 1, SQL_C_SBIGINT, &value, sizeof(value), &indicator));
        return value;
    }
};

TEST_P(EndTranTest, NoTransactionsAndOpenCursorIsPreserved)
{
    const auto [handle_type, completion_type] = GetParam();
    SQLHANDLE handle = (handle_type == SQL_HANDLE_ENV ? static_cast<SQLHANDLE>(henv) : static_cast<SQLHANDLE>(hdbc));

    SQLUSMALLINT txn_capable = 0xFFFF;
    SQLUSMALLINT cursor_behavior = 0xFFFF;
    ODBC_CALL_ON_DBC_THROW(hdbc, SQLGetInfo(hdbc, SQL_TXN_CAPABLE, &txn_capable, sizeof(txn_capable), nullptr));
    ODBC_CALL_ON_DBC_THROW(hdbc, SQLGetInfo(
        hdbc,
        (completion_type == SQL_COMMIT ? SQL_CURSOR_COMMIT_BEHAVIOR : SQL_CURSOR_ROLLBACK_BEHAVIOR),
        &cursor_behavior, sizeof(cursor_behavior), nullptr));
    ASSERT_EQ(txn_capable, SQL_TC_NONE);
    ASSERT_EQ(cursor_behavior, SQL_CB_PRESERVE);

    // No open cursor.
    ASSERT_EQ(SQLEndTran(handle_type, handle, completion_type), SQL_SUCCESS) << extract_diagnostics(handle, handle_type);

    // An open cursor, positioned on the first row.
    auto query = fromUTF8<PTChar>("SELECT number FROM numbers(3) ORDER BY number");
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS));
    EXPECT_EQ(fetchNumber(), 0);

    ASSERT_EQ(SQLEndTran(handle_type, handle, completion_type), SQL_SUCCESS) << extract_diagnostics(handle, handle_type);

    EXPECT_EQ(fetchNumber(), 1);
    EXPECT_EQ(fetchNumber(), 2);
    EXPECT_EQ(SQLFetch(hstmt), SQL_NO_DATA);
}

INSTANTIATE_TEST_SUITE_P(ConnectionAttributes, EndTranTest,
    ::testing::Combine(
        ::testing::Values(SQLSMALLINT{SQL_HANDLE_DBC}, SQLSMALLINT{SQL_HANDLE_ENV}),
        ::testing::Values(SQLSMALLINT{SQL_COMMIT}, SQLSMALLINT{SQL_ROLLBACK})
    ),
    [](const auto & info) {
        return std::string(std::get<0>(info.param) == SQL_HANDLE_ENV ? "Environment" : "Connection")
            + (std::get<1>(info.param) == SQL_COMMIT ? "Commit" : "Rollback");
    }
);

/***********************************************************************************************************************
 * Environment attributes. The Driver Manager answers SQLGetEnvAttr and SQLSetEnvAttr itself. Of the attributes below,
 * only SQL_ATTR_ODBC_VERSION reaches the driver: the Driver Manager sets it in the driver's environment when the
 * application connects. The driver's behavior differs only between ODBC 2 and ODBC 3.x, and its default is ODBC 3.80.
 * So only the ODBC 2 case shows that the version reaches the driver, and the test cannot tell SQL_OV_ODBC3 and
 * SQL_OV_ODBC3_80 apart in the driver.
 ***********************************************************************************************************************
 * 1. SQL_ATTR_ODBC_VERSION: with SQL_OV_ODBC3 and SQL_OV_ODBC3_80, "the CatalogName argument in a call to SQLTables
 *    accepts a search pattern"; with SQL_OV_ODBC2, it "does not accept a search pattern".
 * 2. "An application can call SQLSetEnvAttr only if no connection handle is allocated on the environment", else
 *    SQLSTATE HY010 (DM).
 * 3. SQL_ATTR_OUTPUT_NTS "defaults to SQL_TRUE. A call to SQLSetEnvAttr to set it to SQL_TRUE returns SQL_SUCCESS. A
 *    call to SQLSetEnvAttr to set it to SQL_FALSE returns SQL_ERROR and SQLSTATE HYC00".
 * 4. "There are no driver-specific environment attributes." SQLSetEnvAttr with an attribute that is not valid gives
 *    SQLSTATE HY092 (DM).
 **********************************************************************************************************************/
class EnvironmentAttributesTest
    : public ::testing::Test
{
protected:
    void TearDown() override
    {
        if (hstmt)
            SQLFreeHandle(SQL_HANDLE_STMT, hstmt);
        if (hdbc) {
            SQLDisconnect(hdbc);
            SQLFreeHandle(SQL_HANDLE_DBC, hdbc);
        }
        if (henv)
            SQLFreeHandle(SQL_HANDLE_ENV, henv);
    }

    void allocEnv(SQLINTEGER odbc_version)
    {
        ODBC_CALL_ON_ENV_THROW(henv, SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &henv));
        ODBC_CALL_ON_ENV_THROW(henv, SQLSetEnvAttr(
            henv, SQL_ATTR_ODBC_VERSION, reinterpret_cast<SQLPOINTER>(static_cast<std::uintptr_t>(odbc_version)), 0));
    }

    void connect()
    {
        auto dsn = fromUTF8<PTChar>(TestEnvironment::getInstance().getDSN());
        ODBC_CALL_ON_ENV_THROW(henv, SQLAllocHandle(SQL_HANDLE_DBC, henv, &hdbc));
        ODBC_CALL_ON_DBC_THROW(hdbc, SQLConnect(hdbc, ptcharCast(dsn.data()), SQL_NTS, nullptr, 0, nullptr, 0));
        ODBC_CALL_ON_DBC_THROW(hdbc, SQLAllocHandle(SQL_HANDLE_STMT, hdbc, &hstmt));
    }

    SQLINTEGER getEnvAttr(SQLINTEGER attribute)
    {
        SQLINTEGER value = -1;
        ODBC_CALL_ON_ENV_THROW(henv, SQLGetEnvAttr(henv, attribute, &value, 0, nullptr));
        return value;
    }

    // TABLE_CAT and TABLE_NAME of the rows of SQLTables with the given catalog argument and the table "one".
    std::set<std::pair<std::string, std::string>> tables(const std::string & catalog)
    {
        auto catalog_arg = fromUTF8<PTChar>(catalog);
        auto table_arg = fromUTF8<PTChar>("one");
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLTables(
            hstmt, ptcharCast(catalog_arg.data()), SQL_NTS, nullptr, 0, ptcharCast(table_arg.data()), SQL_NTS, nullptr, 0));

        std::set<std::pair<std::string, std::string>> rows;
        while (true) {
            const auto rc = SQLFetch(hstmt);
            if (rc == SQL_NO_DATA)
                break;
            ODBC_CALL_ON_STMT_THROW(hstmt, rc);

            PTChar table_cat[256] = {};
            PTChar table_name[256] = {};
            SQLLEN indicator = 0;
            ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetData(hstmt, 1, getCTypeFor<SQLTCHAR *>(), table_cat, sizeof(table_cat), &indicator));
            ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetData(hstmt, 3, getCTypeFor<SQLTCHAR *>(), table_name, sizeof(table_name), &indicator));
            rows.emplace(toUTF8(table_cat), toUTF8(table_name));
        }
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLFreeStmt(hstmt, SQL_CLOSE));
        return rows;
    }

    SQLHENV henv = nullptr;
    SQLHDBC hdbc = nullptr;
    SQLHSTMT hstmt = nullptr;
};

class OdbcVersionTest
    : public EnvironmentAttributesTest
    , public ::testing::WithParamInterface<SQLINTEGER>
{
};

TEST_P(OdbcVersionTest, ReachesTheDriver)
{
    const auto odbc_version = GetParam();
    allocEnv(odbc_version);
    EXPECT_EQ(getEnvAttr(SQL_ATTR_ODBC_VERSION), odbc_version);

    connect();
    EXPECT_EQ(getEnvAttr(SQL_ATTR_ODBC_VERSION), odbc_version);

    const std::pair<std::string, std::string> system_one = {"system", "one"};
    const std::set<std::pair<std::string, std::string>> system_tables = tables("system");
    EXPECT_EQ(system_tables, decltype(system_tables){system_one});

    // Another database can have a table "one" and match a pattern too. For a pattern "syst_<c>", ODBC 3.x gives only
    // catalogs that match it ("syst", one character, <c>), and ODBC 2 gives only a catalog with the literal name.
    // "syst_m" matches "system"; "syst_x" matches no catalog of a server that has only the default databases.
    const auto matches_pattern = [](const std::string & catalog, char last) {
        if (catalog.size() < 6 || catalog.compare(0, 4, "syst") != 0 || catalog.back() != last)
            return false;
        // The character between "syst" and <c> is one UTF-8 character: a lead byte and its continuation bytes only.
        const auto middle = catalog.substr(4, catalog.size() - 5);
        const auto is_continuation = [](char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; };
        return !is_continuation(middle.front())
            && std::all_of(middle.begin() + 1, middle.end(), is_continuation);
    };
    for (const std::string pattern : {"syst_m", "syst_x"}) {
        const auto pattern_tables = tables(pattern);
        for (const auto & [catalog, table] : pattern_tables) {
            EXPECT_EQ(table, "one") << pattern << ": " << catalog;
            if (odbc_version == SQLINTEGER{SQL_OV_ODBC2}) {
                EXPECT_EQ(catalog, pattern) << table;
            } else {
                EXPECT_TRUE(matches_pattern(catalog, pattern.back())) << pattern << ": " << catalog << "." << table;
            }
        }
        if (pattern == "syst_m" && odbc_version != SQLINTEGER{SQL_OV_ODBC2}) {
            EXPECT_EQ(pattern_tables.count(system_one), 1u);
        }
    }
}

const SQLINTEGER odbc_versions[] = {
    SQL_OV_ODBC2,
    SQL_OV_ODBC3,
#if defined(SQL_OV_ODBC3_80)
    SQL_OV_ODBC3_80,
#endif
};

INSTANTIATE_TEST_SUITE_P(ConnectionAttributes, OdbcVersionTest,
    ::testing::ValuesIn(odbc_versions),
    [](const auto & info) {
        if (info.param == SQLINTEGER{SQL_OV_ODBC2})
            return std::string("Odbc2");
        if (info.param == SQLINTEGER{SQL_OV_ODBC3})
            return std::string("Odbc3");
        return std::string("Odbc380");
    }
);

TEST_F(EnvironmentAttributesTest, SetAfterConnectionAllocated)
{
    allocEnv(SQL_OV_ODBC3);
    ODBC_CALL_ON_ENV_THROW(henv, SQLAllocHandle(SQL_HANDLE_DBC, henv, &hdbc));

    EXPECT_EQ(SQLSetEnvAttr(henv, SQL_ATTR_ODBC_VERSION, reinterpret_cast<SQLPOINTER>(static_cast<std::uintptr_t>(SQL_OV_ODBC2)), 0), SQL_ERROR);
    EXPECT_EQ(getSqlState(SQL_HANDLE_ENV, henv), "HY010");
    EXPECT_EQ(getEnvAttr(SQL_ATTR_ODBC_VERSION), SQLINTEGER{SQL_OV_ODBC3});
}

TEST_F(EnvironmentAttributesTest, OutputNts)
{
    allocEnv(SQL_OV_ODBC3);
    EXPECT_EQ(getEnvAttr(SQL_ATTR_OUTPUT_NTS), SQL_TRUE);

    EXPECT_EQ(SQLSetEnvAttr(henv, SQL_ATTR_OUTPUT_NTS, reinterpret_cast<SQLPOINTER>(static_cast<std::uintptr_t>(SQL_TRUE)), 0), SQL_SUCCESS);

    EXPECT_EQ(SQLSetEnvAttr(henv, SQL_ATTR_OUTPUT_NTS, reinterpret_cast<SQLPOINTER>(static_cast<std::uintptr_t>(SQL_FALSE)), 0), SQL_ERROR);
    EXPECT_EQ(getSqlState(SQL_HANDLE_ENV, henv), "HYC00");
    EXPECT_EQ(getEnvAttr(SQL_ATTR_OUTPUT_NTS), SQL_TRUE);
}

TEST_F(EnvironmentAttributesTest, InvalidAttribute)
{
    allocEnv(SQL_OV_ODBC3);
    EXPECT_EQ(SQLSetEnvAttr(henv, 9999, reinterpret_cast<SQLPOINTER>(std::uintptr_t{1}), 0), SQL_ERROR);
    EXPECT_EQ(getSqlState(SQL_HANDLE_ENV, henv), "HY092");
}

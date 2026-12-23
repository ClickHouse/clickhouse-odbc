#include "driver/platform/platform.h"
#include "driver/test/client_utils.h"
#include "driver/test/client_test_base.h"
#include "driver/test/result_set_reader.hpp"

#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>

class MiscellaneousTest
    : public ClientTestBase
{
protected:
    // SQL_DBMS_VER as the ODBC specification gives it: the form ##.##.#### of the leading digits of the first three parts
    // of the ClickHouse version, then the version itself. A number that does not fit its field is the largest number
    // that fits, and a part that is missing is 0.
    std::basic_string<PTChar> expectedDatabaseVersion() {
        const auto field = [](int part, int max, int width) {
            const auto number = "toUInt256OrZero(extract(v[" + std::to_string(part) + "], '^[0-9]+'))";
            return "leftPad(toString(least(" + number + ", " + std::to_string(max) + ")), " + std::to_string(width) + ", '0')";
        };
        return fromUTF8<PTChar>(*singleStringQuery(
            "SELECT concat(" + field(1, 99, 2) + ", '.', " + field(2, 99, 2) + ", '.', " + field(3, 9999, 4) + ", ' ', version()) "
            "FROM (SELECT splitByChar('.', version()) AS v)"));
    }

    // True when the driver uses the character type of the application. Otherwise the Driver Manager converts the
    // SQLGetInfo strings between them, and truncates them in its own way.
    bool driverUsesTheCharTypeOfTheApplication() {
        std::basic_string<PTChar> driver_name(64, '\0');
        SQLSMALLINT driver_name_len = 0;
        ODBC_CALL_ON_DBC_THROW(hdbc, SQLGetInfo(
            hdbc,
            SQL_DRIVER_NAME,
            driver_name.data(),
            static_cast<SQLSMALLINT>(driver_name.size() * sizeof(PTChar)),
            &driver_name_len));
        auto name = toUTF8(driver_name.c_str());
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return std::tolower(c); });
        const bool unicode_driver = (name.find("clickhouseodbcw") != std::string::npos);
        const bool unicode_application = (sizeof(PTChar) > sizeof(char));
        return unicode_driver == unicode_application;
    }
};

TEST_F(MiscellaneousTest, GetDatabaseVersion) {
    SQLRETURN res = SQL_SUCCESS;
    std::basic_string<PTChar> param_version(256, '\0');
    SQLSMALLINT param_version_len = 0;
    ODBC_CALL_ON_DBC_THROW(hdbc, SQLGetInfo(
        hdbc,
        SQL_DBMS_VER,
        param_version.data(),
        param_version.size(),
        &param_version_len));
    ASSERT_GE(param_version_len, 0);
    param_version.resize(param_version_len / sizeof(PTChar));

    ASSERT_EQ(param_version, expectedDatabaseVersion());
}

TEST_F(MiscellaneousTest, GetDatabaseVersionTruncated) {
    if (!driverUsesTheCharTypeOfTheApplication())
        GTEST_SKIP() << "the Driver Manager converts the value between the ANSI and the Unicode character types, and "
                        "unixODBC before 2.3.15 writes past a short buffer there";

    const auto expected_version = expectedDatabaseVersion();

    // The length of the whole value, in bytes. For an ANSI application, the Windows Driver Manager can give the length
    // in UTF-16 when the buffer is NULL or too small (expectTruncatedLength in connection_attributes_it.cpp). The value
    // is ASCII.
    const auto expected_length = static_cast<SQLSMALLINT>(expected_version.size() * sizeof(PTChar));
    const auto expectWholeLength = [&](SQLSMALLINT length) {
#if defined(_win_) && !defined(UNICODE)
        const auto utf16_length = static_cast<SQLSMALLINT>(expected_version.size() * sizeof(char16_t));
        EXPECT_TRUE(length == expected_length || length == utf16_length)
            << "length: " << length << ", expected: " << expected_length << " or " << utf16_length;
#else
        EXPECT_EQ(length, expected_length);
#endif
    };

    // With no buffer, the length of the whole value.
    SQLSMALLINT full_length = 0;
    ODBC_CALL_ON_DBC_THROW(hdbc, SQLGetInfo(hdbc, SQL_DBMS_VER, nullptr, 0, &full_length));
    expectWholeLength(full_length);

    // The value is truncated to the buffer length minus the null-termination character, and is null-terminated.
    // The length is still the length of the whole value. The buffer has room for the 10 characters of the form and
    // the space, which is less than the whole value: the ClickHouse version follows the space.
    std::basic_string<PTChar> param_version(12, 'x');
    SQLSMALLINT param_version_len = 0;
    ASSERT_EQ(SQLGetInfo(
        hdbc,
        SQL_DBMS_VER,
        param_version.data(),
        param_version.size() * sizeof(PTChar),
        &param_version_len), SQL_SUCCESS_WITH_INFO);
    EXPECT_THAT(extract_diagnostics(hdbc, SQL_HANDLE_DBC), ::testing::HasSubstr("[01004]"));
    expectWholeLength(param_version_len);
    EXPECT_EQ(param_version, expected_version.substr(0, 11) + PTChar{});
}

TEST_F(MiscellaneousTest, GetDriverVersion) {
    std::basic_string<PTChar> param_version(256, '\0');
    SQLSMALLINT param_version_len = 0;
    ODBC_CALL_ON_DBC_THROW(hdbc, SQLGetInfo(
        hdbc,
        SQL_DRIVER_VER,
        param_version.data(),
        param_version.size(),
        &param_version_len));
    ASSERT_GE(param_version_len, 0);
    param_version.resize(param_version_len / sizeof(PTChar));

    // The form ##.##.#### of the driver version. A version with more than the three numbers, for example the BETA
    // 1.7.0-beta.1, follows it after a space.
    char odbc_form[32] = {};
    std::snprintf(odbc_form, sizeof(odbc_form), "%02d.%02d.%04d", VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH);
    const std::string numbers_only
        = std::to_string(VERSION_MAJOR) + "." + std::to_string(VERSION_MINOR) + "." + std::to_string(VERSION_PATCH);
    const std::string expected_version
        = (numbers_only == VERSION_STRING ? std::string(odbc_form) : std::string(odbc_form) + " " + VERSION_STRING);
    ASSERT_EQ(param_version, fromUTF8<PTChar>(expected_version));
}

#if defined(SQL_DRIVER_AWARE_POOLING_NOT_CAPABLE)
TEST_F(MiscellaneousTest, DriverAwarePoolingNotCapable) {
    SQLUINTEGER value = SQL_DRIVER_AWARE_POOLING_CAPABLE;
    ODBC_CALL_ON_DBC_THROW(hdbc, SQLGetInfo(hdbc, SQL_DRIVER_AWARE_POOLING_SUPPORTED, &value, sizeof(value), nullptr));
    ASSERT_EQ(value, SQL_DRIVER_AWARE_POOLING_NOT_CAPABLE);
}
#endif

TEST_F(MiscellaneousTest, RowArraySizeAttribute) {
    SQLRETURN rc = SQL_SUCCESS;
    SQLULEN size = 0;

    {
        size = 123;
        rc = ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetStmtAttr(hstmt, SQL_ATTR_ROW_ARRAY_SIZE, &size, sizeof(size), 0));
        ASSERT_EQ(size, 1);
    }

    {
        size = 2;
        rc = ODBC_CALL_ON_STMT_THROW(hstmt, SQLSetStmtAttr(hstmt, SQL_ATTR_ROW_ARRAY_SIZE, (SQLPOINTER)size, 0));
        ASSERT_EQ(rc, SQL_SUCCESS);
    }

    {
        size = 123;
        rc = ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetStmtAttr(hstmt, SQL_ATTR_ROW_ARRAY_SIZE, &size, sizeof(size), 0));
        ASSERT_EQ(size, 2);
    }

    {
        size = 1;
        rc = ODBC_CALL_ON_STMT_THROW(hstmt, SQLSetStmtAttr(hstmt, SQL_ATTR_ROW_ARRAY_SIZE, (SQLPOINTER)size, 0));
        ASSERT_EQ(rc, SQL_SUCCESS);
    }

    {
        size = 123;
        rc = ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetStmtAttr(hstmt, SQL_ATTR_ROW_ARRAY_SIZE, &size, sizeof(size), 0));
        ASSERT_EQ(size, 1);
    }

    {
        size = 456;
        rc = ODBC_CALL_ON_STMT_THROW(hstmt, SQLSetStmtAttr(hstmt, SQL_ATTR_ROW_ARRAY_SIZE, (SQLPOINTER)size, 0));
        ASSERT_EQ(rc, SQL_SUCCESS);
    }

    {
        size = 0;
        rc = ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetStmtAttr(hstmt, SQL_ATTR_ROW_ARRAY_SIZE, &size, sizeof(size), 0));
        ASSERT_EQ(size, 456);
    }
}

TEST_F(MiscellaneousTest, SQLRowCountAfterInsert) {
    auto create_table_query = fromUTF8<PTChar>(
        "CREATE OR REPLACE TABLE row_count_test (value Int32) ENGINE = Memory");
    STMT_OK(SQLExecDirect(hstmt, ptcharCast(create_table_query.data()), SQL_NTS));
    STMT_OK(SQLFreeStmt(hstmt, SQL_CLOSE));

    auto insert_query = fromUTF8<PTChar>(
        "INSERT INTO row_count_test VALUES (1), (2), (3)");
    STMT_OK(SQLExecDirect(hstmt, ptcharCast(insert_query.data()), SQL_NTS));

    SQLLEN row_count = 0;
    STMT_OK(SQLRowCount(hstmt, &row_count));
    EXPECT_EQ(row_count, SQLLEN{-1});
}

TEST_F(MiscellaneousTest, SQLGetData_ZeroOutputBufferSize) {
    const std::string col_str = "1234567890";
    const std::string query_orig = "SELECT CAST('" + col_str + "', 'String') AS col";

    auto query = fromUTF8<PTChar>(query_orig);

    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS));

    SQLTCHAR col[100] = {};
    SQLLEN col_ind = 0;

    SQLRETURN rc = SQLFetch(hstmt);

    if (rc == SQL_ERROR)
        throw std::runtime_error(extract_diagnostics(hstmt, SQL_HANDLE_STMT));

    if (rc == SQL_SUCCESS_WITH_INFO)
        std::cout << extract_diagnostics(hstmt, SQL_HANDLE_STMT) << std::endl;

    if (!SQL_SUCCEEDED(rc))
        throw std::runtime_error("SQLFetch return code: " + std::to_string(rc));

    rc = SQLGetData(
        hstmt,
        1,
        getCTypeFor<decltype(&col[0])>(),
        &col,
        0, // instead of sizeof(col)
        &col_ind
    );

    if (!SQL_SUCCEEDED(rc))
        throw std::runtime_error(extract_diagnostics(hstmt, SQL_HANDLE_STMT));

    ASSERT_EQ(rc, SQL_SUCCESS_WITH_INFO);

    const auto col_size_in_bytes = col_str.size() * sizeof(SQLTCHAR);
    ASSERT_EQ(col_ind, col_size_in_bytes); // SQLGetData returns size in bytes in col_ind, even when the output buffer size is set to 0.
    EXPECT_THAT(col, ::testing::Each(SQLTCHAR{}));

    ASSERT_EQ(SQLFetch(hstmt), SQL_NO_DATA);
}

TEST_F(MiscellaneousTest, NullableNothing) {
    const std::string query_orig = "SELECT NULL AS col";

    auto query = fromUTF8<PTChar>(query_orig);

    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS));

    SQLSMALLINT sql_type = SQL_BIT;
    SQLSMALLINT nullable = SQL_NULLABLE_UNKNOWN;

    ODBC_CALL_ON_STMT_THROW(hstmt, SQLDescribeCol(hstmt, 1, NULL, 0, NULL, &sql_type, NULL, NULL, &nullable));

    EXPECT_EQ(sql_type, SQL_TYPE_NULL);
    EXPECT_EQ(nullable, SQL_NULLABLE);
}

class FloatGetData
    : public ClientTestWithParamBase<
        std::tuple<
            std::string, // format to use
            std::string, // expression for SELECT
            std::string  // expected value
        >
    >
{
protected:
    void execute(const std::string & format, const std::string & expr) {
        auto query = fromUTF8<PTChar>("SELECT " + expr + " AS col FORMAT " + format);
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS));
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLFetch(hstmt));
    }
};

class FloatGetDataAsString
    : public FloatGetData
{
};

TEST_P(FloatGetDataAsString, Check) {
    const auto & [format, expr, expected] = GetParam();
    execute(format, expr);

    PTChar col[64] = {};
    SQLLEN col_ind = 0;
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetData(hstmt, 1, getCTypeFor<decltype(&col[0])>(), &col, sizeof(col), &col_ind));
    EXPECT_EQ(toUTF8(col), expected);
}

INSTANTIATE_TEST_SUITE_P(
    MiscellaneousTest,
    FloatGetDataAsString,
    ::testing::Values(
        std::make_tuple("ODBCDriver2",                "toFloat64(1e-7)",          "1e-7"),
        std::make_tuple("ODBCDriver2",                "toFloat64(42)",            "42"),
        std::make_tuple("ODBCDriver2",                "toFloat64(1000000)",       "1000000"),
        std::make_tuple("RowBinaryWithNamesAndTypes", "toFloat64(1e-7)",          "1e-07"),
        std::make_tuple("RowBinaryWithNamesAndTypes", "toFloat64(123.456789123)", "123.456789123"),
        std::make_tuple("RowBinaryWithNamesAndTypes", "toFloat64(42)",            "42"),
        std::make_tuple("RowBinaryWithNamesAndTypes", "toFloat64(-2.5)",          "-2.5"),
        std::make_tuple("RowBinaryWithNamesAndTypes", "toFloat64(1000000)",       "1000000"),
        std::make_tuple("RowBinaryWithNamesAndTypes", "toFloat64(1e20)",          "100000000000000000000"),
        std::make_tuple("RowBinaryWithNamesAndTypes", "toFloat64(1e21)",          "1e+21"),
        std::make_tuple("RowBinaryWithNamesAndTypes", "toFloat32(0.1)",           "0.1"),
        std::make_tuple("RowBinaryWithNamesAndTypes", "toFloat32(1e-40)",         "1e-40"),
        std::make_tuple("RowBinaryWithNamesAndTypes", "toFloat32(3.4028235e38)",  "3.4028235e+38")
    )
);

// SQL_C_NUMERIC with the default precision and scale (scale 0).
class FloatGetDataAsNumeric
    : public FloatGetData
{
};

TEST_P(FloatGetDataAsNumeric, Check) {
    const auto & [format, expr, expected] = GetParam();
    execute(format, expr);

    SQL_NUMERIC_STRUCT col;
    value_manip::to_null(col);
    SQLLEN col_ind = 0;
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetData(hstmt, 1, SQL_C_NUMERIC, &col, sizeof(col), &col_ind));

    std::string resulting_str;
    value_manip::from_value<SQL_NUMERIC_STRUCT>::template to_value<std::string>::convert(col, resulting_str);
    EXPECT_EQ(resulting_str, expected);
}

INSTANTIATE_TEST_SUITE_P(
    MiscellaneousTest,
    FloatGetDataAsNumeric,
    ::testing::Values(
        std::make_tuple("ODBCDriver2",                "toFloat64(1000000)",       "1000000"),
        std::make_tuple("RowBinaryWithNamesAndTypes", "toFloat64(1000000)",       "1000000"),
        std::make_tuple("RowBinaryWithNamesAndTypes", "toFloat64(123.456789123)", "123"),
        std::make_tuple("RowBinaryWithNamesAndTypes", "toFloat64(-2.5)",          "-2"),
        std::make_tuple("RowBinaryWithNamesAndTypes", "toFloat64(1e-7)",          "0"),
        std::make_tuple("RowBinaryWithNamesAndTypes", "toFloat32(1e-7)",          "0")
    )
);

enum class FailOn {
    Connect,
    Execute,
    Never
};

class ConnectionFailureReporing
    : public ClientTestWithParamBase<
        std::tuple<
            std::string, // parameter set name
            std::string, // extra name=value semicolon-separated string to append to the connection string
            FailOn       // when to expect the failure, if any
        >
    >
{
private:
    using Base = ClientTestWithParamBase<std::tuple<std::string, std::string, FailOn>>;

protected:
    virtual void SetUp() override {
        Base::SetUp();

        // As a precondition, check that by default the server is reachable,
        // and we are able connect, authenticate, and execute queries successfully.

        const std::string query_orig = "SELECT 1";

        auto query = fromUTF8<PTChar>(query_orig);

        ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS));

        // Free the original Connection and Statement instances, and create a new Connection,
        // but don't connect it yet - each test will do it on its own.

        ODBC_CALL_ON_STMT_THROW(hstmt, SQLFreeHandle(SQL_HANDLE_STMT, hstmt));
        hstmt = nullptr;

        SQLDisconnect(hdbc);
        ODBC_CALL_ON_DBC_THROW(hdbc, SQLFreeHandle(SQL_HANDLE_DBC, hdbc));

        ODBC_CALL_ON_ENV_THROW(henv, SQLAllocHandle(SQL_HANDLE_DBC, henv, &hdbc));
    }
};

TEST_P(ConnectionFailureReporing, TryQuery) {
    const auto & [/* unused */name, cs_extras, fail_on] = GetParam();

    {
        const auto & dsn_orig = TestEnvironment::getInstance().getDSN();
        std::string cs_orig = "DSN=" + dsn_orig + ";" + cs_extras;
        auto cs = fromUTF8<PTChar>(cs_orig);

        const auto rc = SQLDriverConnect(hdbc, NULL, ptcharCast(cs.data()), SQL_NTS, NULL, 0, NULL, SQL_DRIVER_NOPROMPT);

        if (fail_on == FailOn::Connect) {
            ASSERT_EQ(rc, SQL_ERROR) << "Expected to fail on Connect!";
            return;
        }
        else {
            ODBC_CALL_ON_DBC_THROW(hdbc, rc);
        }
    }

    ODBC_CALL_ON_DBC_THROW(hdbc, SQLAllocHandle(SQL_HANDLE_STMT, hdbc, &hstmt));

    {
        const std::string query_orig = "SELECT 1";

        auto query = fromUTF8<PTChar>(query_orig);

        ODBC_CALL_ON_STMT_THROW(hstmt, SQLPrepare(hstmt, ptcharCast(query.data()), SQL_NTS));

        const auto rc = SQLExecute(hstmt);

        if (fail_on == FailOn::Execute) {
            ASSERT_EQ(rc, SQL_ERROR) << "Expected to fail on Execute!";
            return;
        }
        else {
            ODBC_CALL_ON_STMT_THROW(hstmt, rc);
        }
    }
}

INSTANTIATE_TEST_SUITE_P(
    MiscellaneousTest,
    ConnectionFailureReporing,
    ::testing::Values(
        std::make_tuple("BadHost_FailOnConnect",     "Host=some_bad_hostname;VerifyConnectionEarly=on", FailOn::Connect),
        std::make_tuple("BadUsername_FailOnConnect", "UID=some_bad_username;VerifyConnectionEarly=on",  FailOn::Connect),
        std::make_tuple("BadPassword_FailOnConnect", "PWD=some_bad_password;VerifyConnectionEarly=on",  FailOn::Connect),

        std::make_tuple("BadHost_FailOnExecute",     "Host=some_bad_hostname;VerifyConnectionEarly=off", FailOn::Execute),
        std::make_tuple("BadUsername_FailOnExecute", "UID=some_bad_username;VerifyConnectionEarly=off",  FailOn::Execute),
        std::make_tuple("BadPassword_FailOnExecute", "PWD=some_bad_password;VerifyConnectionEarly=off",  FailOn::Execute),

        std::make_tuple("BadHost_FailOnExecuteByDefault",     "Host=some_bad_hostname", FailOn::Execute),
        std::make_tuple("BadUsername_FailOnExecuteByDefault", "UID=some_bad_username",  FailOn::Execute),
        std::make_tuple("BadPassword_FailOnExecuteByDefault", "PWD=some_bad_password",  FailOn::Execute),

        std::make_tuple("BadHost_FailOnExecuteByDefault2",     "Host=some_bad_hostname;VerifyConnectionEarly=", FailOn::Execute),
        std::make_tuple("BadUsername_FailOnExecuteByDefault2", "UID=some_bad_username;VerifyConnectionEarly=",  FailOn::Execute),
        std::make_tuple("BadPassword_FailOnExecuteByDefault2", "PWD=some_bad_password;VerifyConnectionEarly=",  FailOn::Execute),

        std::make_tuple("AllGood_VerifyConnectionEarly_Empty", "VerifyConnectionEarly=",   FailOn::Never),
        std::make_tuple("AllGood_VerifyConnectionEarly_On",  "VerifyConnectionEarly=on",   FailOn::Never),
        std::make_tuple("AllGood_VerifyConnectionEarly_Off", "VerifyConnectionEarly=off",  FailOn::Never),

        std::make_tuple("AllGood_AutoSessionId_Empty", "AutoSessionId=",   FailOn::Never),
        std::make_tuple("AllGood_AutoSessionId_On",  "AutoSessionId=on",   FailOn::Never),
        std::make_tuple("AllGood_AutoSessionId_Off", "AutoSessionId=off",  FailOn::Never),

        std::make_tuple("AllGood_ClientName_Empty", "ClientName=",   FailOn::Never),
        std::make_tuple("AllGood_ClientName_Plain",  "ClientName=TestApp/0.1 (TestOS)",   FailOn::Never),
        std::make_tuple("AllGood_ClientName_Wrapped", "ClientName={TestApp/0.1; (TestOS)}",  FailOn::Never)
    ),
    [] (const auto & param_info) {
        return std::get<0>(param_info.param);
    }
);

class HugeIntTypeReporting
    : public ClientTestWithParamBase<
        std::tuple<
            std::string,     // original "huge" integer type
            std::tuple<
                std::string, // parameter set name
                std::string, // extra name=value semicolon-separated string to append to the connection string
                SQLSMALLINT  // expected reported column type
            >
        >
    >
{
private:
    using Base = ClientTestWithParamBase<std::tuple<std::string, std::tuple<std::string, std::string, SQLSMALLINT>>>;

public:
    HugeIntTypeReporting()
        : Base(/*skip_connect = */true)
    {
    }
};

TEST_P(HugeIntTypeReporting, Check) {
    const auto & [type, params] = GetParam();
    const auto & [/* unused */name, cs_extras, expected_sql_type] = params;

    const auto & dsn = TestEnvironment::getInstance().getDSN();
    const auto cs = "DSN=" + dsn + ";" + cs_extras;
    connect(cs);

    auto query_orig = "SELECT CAST('0', '" + type + "') AS col";

    auto query = fromUTF8<PTChar>(query_orig);

    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS));

    SQLLEN sql_type = SQL_TYPE_NULL;
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLColAttribute(hstmt, 1, SQL_DESC_TYPE, NULL, 0, NULL, &sql_type));
    ASSERT_EQ(sql_type, expected_sql_type);
}

INSTANTIATE_TEST_SUITE_P(
    MiscellaneousTest,
    HugeIntTypeReporting,
    ::testing::Combine(
        ::testing::Values(

            // TODO: uncomment each type once its support is implemented.
            "UInt64"/*, "Int128", "UInt128", "Int256", "UInt256"*/

        ),
        ::testing::Values(
            std::make_tuple("HugeIntAsString_Default", "",                     SQL_BIGINT),
            std::make_tuple("HugeIntAsString_Empty",   "HugeIntAsString=",     SQL_BIGINT),
            std::make_tuple("HugeIntAsString_On",      "HugeIntAsString=on",   SQL_VARCHAR),
            std::make_tuple("HugeIntAsString_Off",     "HugeIntAsString=off",  SQL_BIGINT)
        )
    ),
    [] (const auto & param_info) {
        return std::get<0>(std::get<1>(param_info.param)) + "_with_" + std::get<0>(param_info.param);
    }
);

class CustomClientName
    : public ClientTestWithParamBase<std::tuple<std::optional<std::string>, std::string>>
{
public:
    using Base = ClientTestWithParamBase<std::tuple<std::optional<std::string>, std::string>>;
    explicit CustomClientName()
        : Base(/*skip_connect = */true) {}
};

INSTANTIATE_TEST_SUITE_P(CustomUserAgentParams, CustomClientName, ::testing::Values(
    std::make_tuple("Test/0.0 (TestOS)", "Test/0.0 (TestOS) "),
    std::make_tuple("{Test/0.0 (TestOS)}", "Test/0.0 (TestOS) "),
    std::make_tuple("", ""),
    std::make_tuple(std::nullopt, "")
));

TEST_P(CustomClientName, DISABLED_UserAgentTest) {
    using namespace std::chrono_literals;
    using std::chrono::high_resolution_clock;

    const auto & [client_name, user_agent_prefix] = GetParam();

    // Example: TestApp/0.1 (TestOS) clickhouse-odbc/1.4.2.20250618 (Linux-6.14.6-200.fc41.x86_64) UNICODE
    const std::string expected_user_agent
        = user_agent_prefix + "clickhouse-odbc/" + VERSION_STRING + " (" + SYSTEM_STRING + ")";

    const auto & dsn = TestEnvironment::getInstance().getDSN();
    auto cs = "DSN=" + dsn;
    if (client_name)
        cs += ";ClientName=" + *client_name;
    connect(cs);

    auto query = fromUTF8<PTChar>("SELECT 1");
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS));
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLFetch(hstmt));
    SQLINTEGER value = 0;
    SQLLEN indicator;
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetData(
        hstmt,
        1,
        getCTypeFor<SQLINTEGER>(),
        &value,
        sizeof(value),
        &indicator
    ));
    ASSERT_EQ(value, 1);
    const auto query_id = getQueryId();
    SQLFreeStmt(hstmt, SQL_CLOSE);

    std::string flush_log_query = "SYSTEM FLUSH LOGS";
    std::string syslog_query = "SELECT http_user_agent FROM system.query_log WHERE query_id = '" + query_id + "'";

    // is it a cluster, and what it's name
    std::string cluster_query = "SELECT count() FROM system.clusters WHERE cluster NOT LIKE 'all_groups.%'";
    auto cluster_nodes = std::stoi(*singleStringQuery(cluster_query));
    if (cluster_nodes > 1) {
        // Assume cluster name is always `default`
        flush_log_query = "SYSTEM FLUSH LOGS ON CLUSTER default";
        syslog_query = "SELECT http_user_agent "
                       "FROM clusterAllReplicas(default, system.query_log) "
                       "WHERE query_id = '" + query_id + "'";
    }

    singleStringQuery(flush_log_query);

    auto begin = high_resolution_clock::now();
    high_resolution_clock::duration duration{};
    while (duration < 10s) { // large to avoid flaky tests, usually 2s is enough
        auto entry_user_agent = singleStringQuery(syslog_query);
        if (entry_user_agent) {
            ASSERT_TRUE(entry_user_agent->starts_with(expected_user_agent));
            return;
        }
        duration = high_resolution_clock::now() - begin;
    }
    FAIL() << "system.query_log entry for query id " << query_id << " is not found";
}

class CustomCompressionSettings
    : public ClientTestWithParamBase<bool>
{
public:
    using Base = ClientTestWithParamBase<bool>;
    explicit CustomCompressionSettings()
        : Base(/*skip_connect = */true) {}
};

INSTANTIATE_TEST_SUITE_P(CustomCompressionSettings, CustomCompressionSettings, ::testing::Values(true, false));

TEST_P(CustomCompressionSettings, ContentEncodingMatchesCompressionOption)
{
    bool compression = GetParam();
    const auto & dsn = TestEnvironment::getInstance().getDSN();
    auto cs = "DSN=" + dsn + ";Compression=" + (compression ? "1" : "0");
    connect(cs);

    auto query = fromUTF8<PTChar>("SELECT 1 as value");
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS));

    SQLLEN sql_type = SQL_TYPE_NULL;
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLColAttribute(hstmt, 1, SQL_DESC_TYPE, NULL, 0, NULL, &sql_type));

    std::string content_encoding(10, '\0');
    SQLINTEGER content_encoding_len{};
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetStmtAttr(
        hstmt,
        SQL_CH_STMT_ATTR_LAST_RESPONSE_CONTENT_ENCODING,
        content_encoding.data(),
        SQL_LEN_BINARY_ATTR(std::ssize(content_encoding)),
        &content_encoding_len));
    content_encoding.resize(content_encoding_len);

    ASSERT_EQ(content_encoding, compression ? "zstd" : "");
}

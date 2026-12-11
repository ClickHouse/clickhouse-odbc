#include "driver/platform/platform.h"
#include "driver/test/client_utils.h"
#include "driver/test/client_test_base.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdio>
#include <initializer_list>
#include <iterator>
#include <ostream>
#include <string>
#include <vector>

// The driver gets text from the server as UTF-8 and gives it to the application as UTF-16 (SQL_C_WCHAR and the
// W functions), and the other way round for parameters and for the text of a query. Each maximal subpart of
// ill-formed UTF-8, and each unpaired UTF-16 surrogate, becomes U+FFFD (The Unicode Standard, section 3.9). Python's
// bytes.decode('utf-8', 'replace') and bytes.decode('utf-16-le', 'replace') give the same values as the expected
// values here.

namespace {

std::string driverName(SQLHDBC hdbc) {
    std::basic_string<PTChar> driver_name(64, '\0');
    SQLSMALLINT driver_name_len = 0;
    ODBC_CALL_ON_DBC_THROW(hdbc,
        SQLGetInfo(
            hdbc,
            SQL_DRIVER_NAME,
            driver_name.data(),
            static_cast<SQLSMALLINT>(driver_name.size() * sizeof(PTChar)),
            &driver_name_len
        )
    );
    driver_name.resize(driver_name_len / sizeof(PTChar));
    return toUTF8(driver_name);
}

// True when the driver manager, not the driver, converts SQL_C_WCHAR data. For an ANSI driver, the Windows driver
// manager maps SQL_C_WCHAR to SQL_C_CHAR and converts the text with the system code page
// (https://learn.microsoft.com/en-us/sql/odbc/reference/develop-app/unicode-drivers). UnixODBC gives SQL_C_WCHAR to
// the driver.
bool driverManagerConvertsWChar([[maybe_unused]] SQLHDBC hdbc) {
#if defined(_WIN32)
    return driverName(hdbc) == "CLICKHOUSEODBC.DLL"; // DRIVER_FILE_NAME of the ANSI driver
#else
    return false;
#endif
}

// Only the Unicode driver has the W functions. For the ANSI driver, the driver manager calls the A function and
// converts the text itself.
bool driverHasWFunctions(SQLHDBC hdbc) {
    return driverName(hdbc) == "CLICKHOUSEODBCW.DLL"; // DRIVER_FILE_NAME of the Unicode driver
}

constexpr auto wchar_skip_reason = "the driver manager converts SQL_C_WCHAR data for the ANSI driver on Windows";
constexpr auto w_functions_skip_reason = "the ANSI driver has no W functions: the driver manager converts their text";

// The bytes of a hex string as escape sequences of a ClickHouse string literal or quoted identifier, so that the
// query itself is ASCII.
std::string escapedBytes(const std::string & hex) {
    std::string escaped;
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2)
        escaped += "\\x" + hex.substr(i, 2);
    return escaped;
}

constexpr char16_t FFFD = 0xFFFD;

struct ServerText {
    std::string hex;         // UTF-8 bytes in hex, as sent by the server
    std::u16string expected; // expected UTF-16 code units
    bool ill_formed;
};

struct ApplicationText {
    std::u16string value;     // the text of the application in UTF-16 code units
    std::string expected_hex; // expected UTF-8 bytes in hex, as received by the server
    bool ill_formed;
};

void PrintTo(const ServerText & value, std::ostream * os) {
    *os << '"' << value.hex << '"';
}

void PrintTo(const ApplicationText & value, std::ostream * os) {
    *os << "{";
    for (const auto unit : value.value) {
        char hex[8] = {};
        std::snprintf(hex, sizeof(hex), " %04X", static_cast<unsigned>(unit));
        *os << hex;
    }
    *os << " }";
}

const std::vector<ServerText> server_texts = {
    { "D09FD180D0B8D0B2D0B5D182", { 0x41F, 0x440, 0x438, 0x432, 0x435, 0x442 }, false },
    { "E6BCA2E5AD97", { 0x6F22, 0x5B57 }, false },
    { "F09F988078", { 0xD83D, 0xDE00, 'x' }, false },
    { "61FF62E282", { 'a', FFFD, 'b', FFFD }, true },
    { "61C32862", { 'a', FFFD, '(', 'b' }, true },
    { "61F09F98", { 'a', FFFD }, true },
    { "61C0AF62", { 'a', FFFD, FFFD, 'b' }, true },
    { "61EDA08062", { 'a', FFFD, FFFD, FFFD, 'b' }, true },
    { "61F490808062", { 'a', FFFD, FFFD, FFFD, FFFD, 'b' }, true },
    { "61F18080E180C262806380BF64", { 'a', FFFD, FFFD, FFFD, 'b', FFFD, 'c', FFFD, FFFD, 'd' }, true },
};

// Values that start with U+FEFF (UTF-8 EF BB BF): the driver keeps it, as every other character
// (https://github.com/ClickHouse/clickhouse-odbc/issues/656). The last one has U+FEFF after the start.
const std::vector<ServerText> leading_feff_texts = {
    { "EFBBBF", { 0xFEFF }, false },
    { "EFBBBF61", { 0xFEFF, 'a' }, false },
    { "EFBBBFEFBBBF61", { 0xFEFF, 0xFEFF, 'a' }, false },
    { "61EFBBBF62", { 'a', 0xFEFF, 'b' }, false },
};

std::string fromHex(const std::string & hex) {
    std::string bytes;
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2)
        bytes.push_back(static_cast<char>(std::stoi(hex.substr(i, 2), nullptr, 16)));
    return bytes;
}

// Fetches the only row of `SELECT hex(...) AS col` and checks it.
void checkHexColumn(SQLHSTMT hstmt, const std::string & expected_hex) {
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLFetch(hstmt));

    char col[128] = {};
    SQLLEN col_ind = 0;
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetData(hstmt, 1, SQL_C_CHAR, col, sizeof(col), &col_ind));

    ASSERT_GE(col_ind, 0);
    ASSERT_LT(col_ind, static_cast<SQLLEN>(sizeof(col)));
    EXPECT_EQ(std::string(col, col_ind), expected_hex);

    ASSERT_EQ(SQLFetch(hstmt), SQL_NO_DATA);
}

} // namespace

class ServerTextTest : public ClientTestWithParamBase<ServerText> {};

class UTF8AsWChar : public ServerTextTest {};

TEST_P(UTF8AsWChar, GetData) {
    if (driverManagerConvertsWChar(hdbc))
        GTEST_SKIP() << wchar_skip_reason;

    auto query = fromUTF8<PTChar>("SELECT unhex('" + GetParam().hex + "') AS col");
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS));
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLFetch(hstmt));

    SQLWCHAR col[64] = {};
    SQLLEN col_ind = 0;
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetData(hstmt, 1, SQL_C_WCHAR, col, sizeof(col), &col_ind));

    ASSERT_GE(col_ind, 0);
    ASSERT_LT(col_ind, static_cast<SQLLEN>(sizeof(col)));
    const std::u16string actual(col, col + col_ind / sizeof(SQLWCHAR));
    EXPECT_EQ(actual, GetParam().expected);

    ASSERT_EQ(SQLFetch(hstmt), SQL_NO_DATA);
}

TEST_P(UTF8AsWChar, BindCol) {
    if (driverManagerConvertsWChar(hdbc))
        GTEST_SKIP() << wchar_skip_reason;

    auto query = fromUTF8<PTChar>("SELECT unhex('" + GetParam().hex + "') AS col");
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS));

    SQLWCHAR col[64] = {};
    SQLLEN col_ind = 0;
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLBindCol(hstmt, 1, SQL_C_WCHAR, col, sizeof(col), &col_ind));
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLFetch(hstmt));

    ASSERT_GE(col_ind, 0);
    ASSERT_LT(col_ind, static_cast<SQLLEN>(sizeof(col)));
    const std::u16string actual(col, col + col_ind / sizeof(SQLWCHAR));
    EXPECT_EQ(actual, GetParam().expected);

    ASSERT_EQ(SQLFetch(hstmt), SQL_NO_DATA);
}

INSTANTIATE_TEST_SUITE_P(UTFConversion, UTF8AsWChar, ::testing::ValuesIn(server_texts));
INSTANTIATE_TEST_SUITE_P(LeadingFEFF, UTF8AsWChar, ::testing::ValuesIn(leading_feff_texts));

// SQL_C_CHAR and SQL_C_BINARY: the application gets the bytes that the server sends.
class UTF8AsBytes : public ServerTextTest {
protected:
    void execute() {
        auto query = fromUTF8<PTChar>("SELECT unhex('" + GetParam().hex + "') AS col");
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS));
    }

    void getData(SQLSMALLINT c_type) {
        execute();
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLFetch(hstmt));

        char col[64] = {};
        SQLLEN col_ind = 0;
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetData(hstmt, 1, c_type, col, sizeof(col), &col_ind));
        check(col, col_ind, sizeof(col));
    }

    void bindCol(SQLSMALLINT c_type) {
        execute();

        char col[64] = {};
        SQLLEN col_ind = 0;
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLBindCol(hstmt, 1, c_type, col, sizeof(col), &col_ind));
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLFetch(hstmt));
        check(col, col_ind, sizeof(col));
    }

    void check(const char * col, SQLLEN col_ind, std::size_t col_size) {
        ASSERT_GE(col_ind, 0);
        ASSERT_LT(col_ind, static_cast<SQLLEN>(col_size));
        EXPECT_EQ(std::string(col, col_ind), fromHex(GetParam().hex));

        ASSERT_EQ(SQLFetch(hstmt), SQL_NO_DATA);
    }
};

TEST_P(UTF8AsBytes, GetDataChar) {
    getData(SQL_C_CHAR);
}

TEST_P(UTF8AsBytes, GetDataBinary) {
    getData(SQL_C_BINARY);
}

TEST_P(UTF8AsBytes, BindColChar) {
    bindCol(SQL_C_CHAR);
}

TEST_P(UTF8AsBytes, BindColBinary) {
    bindCol(SQL_C_BINARY);
}

INSTANTIATE_TEST_SUITE_P(LeadingFEFF, UTF8AsBytes, ::testing::ValuesIn(leading_feff_texts));

// SQL_C_CHAR and SQL_C_BINARY parameters: the server gets the bytes of the application.
class BytesAsParameter : public ServerTextTest {
protected:
    void bindParameter(SQLSMALLINT c_type, SQLSMALLINT sql_type) {
        auto query = fromUTF8<PTChar>("SELECT hex(?) AS col");
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLPrepare(hstmt, ptcharCast(query.data()), SQL_NTS));

        auto param_value = fromHex(GetParam().hex);
        SQLLEN param_ind = static_cast<SQLLEN>(param_value.size());
        ODBC_CALL_ON_STMT_THROW(hstmt,
            SQLBindParameter(
                hstmt,
                1,
                SQL_PARAM_INPUT,
                c_type,
                sql_type,
                param_value.size(),
                0,
                param_value.data(),
                param_ind,
                &param_ind
            )
        );

        ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecute(hstmt));
        checkHexColumn(hstmt, GetParam().hex);
    }
};

TEST_P(BytesAsParameter, Char) {
    bindParameter(SQL_C_CHAR, SQL_VARCHAR);
}

TEST_P(BytesAsParameter, Binary) {
    bindParameter(SQL_C_BINARY, SQL_VARBINARY);
}

INSTANTIATE_TEST_SUITE_P(LeadingFEFF, BytesAsParameter, ::testing::ValuesIn(leading_feff_texts));

// The column name and the column label, from a column alias with these bytes.
class UTF8AsColumnName : public ServerTextTest {
protected:
    void execute() {
        auto query = fromUTF8<PTChar>("SELECT 1 AS `" + escapedBytes(GetParam().hex) + "`");
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS));
    }
};

TEST_P(UTF8AsColumnName, DescribeCol) {
    if (!driverHasWFunctions(hdbc))
        GTEST_SKIP() << w_functions_skip_reason;

    execute();

    SQLWCHAR name[64] = {};
    SQLSMALLINT name_len = 0;
    SQLSMALLINT data_type = 0;
    SQLULEN column_size = 0;
    SQLSMALLINT decimal_digits = 0;
    SQLSMALLINT nullable = 0;
    ODBC_CALL_ON_STMT_THROW(hstmt,
        SQLDescribeColW(
            hstmt,
            1,
            name,
            static_cast<SQLSMALLINT>(std::size(name)),
            &name_len,
            &data_type,
            &column_size,
            &decimal_digits,
            &nullable
        )
    );

    ASSERT_GE(name_len, 0);
    ASSERT_LT(name_len, static_cast<SQLSMALLINT>(std::size(name)));
    EXPECT_EQ(std::u16string(name, name + name_len), GetParam().expected);
}

TEST_P(UTF8AsColumnName, ColAttribute) {
    if (!driverHasWFunctions(hdbc))
        GTEST_SKIP() << w_functions_skip_reason;

    execute();

    for (const SQLUSMALLINT field : { SQL_DESC_NAME, SQL_DESC_LABEL }) {
        SCOPED_TRACE(field == SQL_DESC_NAME ? "SQL_DESC_NAME" : "SQL_DESC_LABEL");

        SQLWCHAR name[64] = {};
        SQLSMALLINT name_len = 0;
        ODBC_CALL_ON_STMT_THROW(hstmt,
            SQLColAttributeW(hstmt, 1, field, name, static_cast<SQLSMALLINT>(sizeof(name)), &name_len, nullptr)
        );

        ASSERT_GE(name_len, 0);
        ASSERT_LT(name_len, static_cast<SQLSMALLINT>(sizeof(name)));
        EXPECT_EQ(std::u16string(name, name + name_len / sizeof(SQLWCHAR)), GetParam().expected);
    }
}

INSTANTIATE_TEST_SUITE_P(UTFConversion, UTF8AsColumnName, ::testing::ValuesIn(server_texts));
INSTANTIATE_TEST_SUITE_P(LeadingFEFF, UTF8AsColumnName, ::testing::ValuesIn(leading_feff_texts));

// The message of a server exception, from a throwIf() message with these bytes between "<[" and "]>".
class UTF8AsDiagMessage : public ServerTextTest {};

TEST_P(UTF8AsDiagMessage, GetDiagRec) {
    if (!driverHasWFunctions(hdbc))
        GTEST_SKIP() << w_functions_skip_reason;

    auto query = fromUTF8<PTChar>("SELECT throwIf(1, '<[" + escapedBytes(GetParam().hex) + "]>')");
    auto rc = SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS);
    if (SQL_SUCCEEDED(rc))
        rc = SQLFetch(hstmt);
    ASSERT_EQ(rc, SQL_ERROR);

    SQLWCHAR state[6] = {};
    SQLINTEGER native_error = 0;
    std::vector<SQLWCHAR> message(4096);
    SQLSMALLINT message_len = 0;
    ASSERT_EQ(
        SQLGetDiagRecW(
            SQL_HANDLE_STMT,
            hstmt,
            1,
            state,
            &native_error,
            message.data(),
            static_cast<SQLSMALLINT>(message.size()),
            &message_len
        ),
        SQL_SUCCESS
    );

    ASSERT_GE(message_len, 0);
    ASSERT_LT(message_len, static_cast<SQLSMALLINT>(message.size()));
    const std::u16string actual(message.begin(), message.begin() + message_len);
    const std::u16string expected = u"<[" + GetParam().expected + u"]>";
    EXPECT_NE(actual.find(expected), std::u16string::npos) << "message: " << toUTF8(actual);
}

INSTANTIATE_TEST_SUITE_P(UTFConversion, UTF8AsDiagMessage, ::testing::ValuesIn(server_texts));

// The driver converts all values of a result set with one conversion context. A value does not change the result of
// the values after it, also when it ends in the middle of a sequence.
class UTF8AsWCharRows : public ClientTestBase {};

TEST_F(UTF8AsWCharRows, SplitSequence) {
    if (driverManagerConvertsWChar(hdbc))
        GTEST_SKIP() << wchar_skip_reason;

    const std::vector<std::u16string> expected = {
        { 'a', FFFD },
        { FFFD, 'b' },
        { FFFD },
        { FFFD, FFFD },
    };

    auto query = fromUTF8<PTChar>("SELECT unhex(arrayJoin(['61E282', 'AC62', 'F09F', '9880'])) AS col");
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS));

    for (const auto & expected_value : expected) {
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLFetch(hstmt));

        SQLWCHAR col[16] = {};
        SQLLEN col_ind = 0;
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetData(hstmt, 1, SQL_C_WCHAR, col, sizeof(col), &col_ind));

        ASSERT_GE(col_ind, 0);
        ASSERT_LT(col_ind, static_cast<SQLLEN>(sizeof(col)));
        EXPECT_EQ(std::u16string(col, col + col_ind / sizeof(SQLWCHAR)), expected_value);
    }

    ASSERT_EQ(SQLFetch(hstmt), SQL_NO_DATA);
}

// The text of the application, as a SQL_C_WCHAR parameter and as the text of the query.
class WCharAsUTF8
    : public ClientTestWithParamBase<ApplicationText>
{
protected:
    // Fetches the only row of `SELECT hex(...) AS col` and checks it.
    void checkHex() {
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLFetch(hstmt));

        char col[128] = {};
        SQLLEN col_ind = 0;
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetData(hstmt, 1, SQL_C_CHAR, col, sizeof(col), &col_ind));

        ASSERT_GE(col_ind, 0);
        ASSERT_LT(col_ind, static_cast<SQLLEN>(sizeof(col)));
        EXPECT_EQ(std::string(col, col_ind), GetParam().expected_hex);

        ASSERT_EQ(SQLFetch(hstmt), SQL_NO_DATA);
    }

    // The value as a SQL_C_WCHAR parameter, with its length or with SQL_NTS.
    void bindParameter(bool null_terminated) {
        if (driverManagerConvertsWChar(hdbc))
            GTEST_SKIP() << wchar_skip_reason;

        auto query = fromUTF8<PTChar>("SELECT hex(?) AS col");
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLPrepare(hstmt, ptcharCast(query.data()), SQL_NTS));

        const auto & value = GetParam().value;
        std::vector<SQLWCHAR> param_value(value.begin(), value.end());
        SQLLEN param_ind = static_cast<SQLLEN>(param_value.size() * sizeof(SQLWCHAR));
        if (null_terminated) {
            param_value.push_back(0);
            param_ind = SQL_NTS;
        }
        ODBC_CALL_ON_STMT_THROW(hstmt,
            SQLBindParameter(
                hstmt,
                1,
                SQL_PARAM_INPUT,
                SQL_C_WCHAR,
                SQL_WVARCHAR,
                value.size(),
                0,
                param_value.data(),
                static_cast<SQLLEN>(param_value.size() * sizeof(SQLWCHAR)),
                &param_ind
            )
        );

        ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecute(hstmt));
        checkHex();
    }

    // The value in the text of the query, with its length or with SQL_NTS. On Windows, the driver converts the text of
    // a query with toUTF8(const wchar_t *, ...), and a parameter with toUTF8(const char16_t *, ...).
    void execDirect(bool null_terminated) {
        if (!driverHasWFunctions(hdbc))
            GTEST_SKIP() << w_functions_skip_reason;

        const std::u16string query = u"SELECT hex('" + GetParam().value + u"') AS col";
        std::vector<SQLWCHAR> query_text(query.begin(), query.end());
        SQLINTEGER query_len = static_cast<SQLINTEGER>(query_text.size());
        if (null_terminated) {
            query_text.push_back(0);
            query_len = SQL_NTS;
        }
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirectW(hstmt, query_text.data(), query_len));
        checkHex();
    }
};

TEST_P(WCharAsUTF8, BindParameter) {
    bindParameter(false);
}

TEST_P(WCharAsUTF8, BindParameterNullTerminated) {
    bindParameter(true);
}

TEST_P(WCharAsUTF8, ExecDirect) {
    execDirect(false);
}

TEST_P(WCharAsUTF8, ExecDirectNullTerminated) {
    execDirect(true);
}

INSTANTIATE_TEST_SUITE_P(
    UTFConversion,
    WCharAsUTF8,
    ::testing::ValuesIn(std::vector<ApplicationText>{
        { { 'a', 0xE9, 0x6F22 }, "61C3A9E6BCA2", false },
        { { 0xD83D, 0xDE00, 'x' }, "F09F988078", false },
        { { 'a', 0xD800, 'b' }, "61EFBFBD62", true },
        { { 'a', 0xDC00, 'b' }, "61EFBFBD62", true },
        { { 'a', 0xD800 }, "61EFBFBD", true },
    })
);

INSTANTIATE_TEST_SUITE_P(
    LeadingFEFF,
    WCharAsUTF8,
    ::testing::ValuesIn(std::vector<ApplicationText>{
        { { 0xFEFF }, "EFBBBF", false },
        { { 0xFEFF, 'a' }, "EFBBBF61", false },
        { { 0xFEFF, 0xFEFF, 'a' }, "EFBBBFEFBBBF61", false },
    })
);

// A query whose text starts with U+FEFF reaches the server with it: the server shows the text of the running query in
// system.processes.
class QueryText : public ClientTestBase {};

constexpr auto query_prefix_hex = "SELECT hex(substring(query, 1, 3)) AS col FROM system.processes WHERE query_id = queryID()";

TEST_F(QueryText, LeadingFEFFWide) {
    if (!driverHasWFunctions(hdbc))
        GTEST_SKIP() << w_functions_skip_reason;

    const std::u16string query = u"\uFEFF" + fromUTF8<char16_t>(query_prefix_hex);
    std::vector<SQLWCHAR> query_text(query.begin(), query.end());
    ODBC_CALL_ON_STMT_THROW(hstmt,
        SQLExecDirectW(hstmt, query_text.data(), static_cast<SQLINTEGER>(query_text.size()))
    );
    checkHexColumn(hstmt, "EFBBBF");
}

// The A function of the ANSI driver. For the Unicode driver, the driver manager converts the text of an A function.
TEST_F(QueryText, LeadingFEFFNarrow) {
    if (sizeof(PTChar) != 1 || driverHasWFunctions(hdbc))
        GTEST_SKIP() << "only the A function of the ANSI driver gets the narrow text as the application wrote it";

    auto query = fromUTF8<PTChar>(std::string{"\xEF\xBB\xBF"} + query_prefix_hex);
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS));
    checkHexColumn(hstmt, "EFBBBF");
}

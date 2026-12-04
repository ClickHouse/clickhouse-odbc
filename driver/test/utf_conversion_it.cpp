#include "driver/platform/platform.h"
#include "driver/test/client_utils.h"
#include "driver/test/client_test_base.h"

#include <gtest/gtest.h>

#include <string>
#include <tuple>
#include <vector>

// The driver gets text from the server as UTF-8 and gives it to the application as UTF-16 (SQL_C_WCHAR), and the
// other way round for parameters. Each maximal subpart of ill-formed UTF-8, and each unpaired UTF-16 surrogate,
// becomes U+FFFD (The Unicode Standard, section 3.9), with ICU and without ICU.

namespace {

// True when the driver manager, not the driver, converts SQL_C_WCHAR data. For an ANSI driver, the Windows driver
// manager maps SQL_C_WCHAR to SQL_C_CHAR and converts the text with the system code page
// (https://learn.microsoft.com/en-us/sql/odbc/reference/develop-app/unicode-drivers). UnixODBC gives SQL_C_WCHAR to
// the driver.
bool driverManagerConvertsWChar([[maybe_unused]] SQLHDBC hdbc) {
#if defined(_WIN32)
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
    return toUTF8(driver_name) == "CLICKHOUSEODBC.DLL"; // DRIVER_FILE_NAME of the ANSI driver
#else
    return false;
#endif
}

constexpr auto skip_reason = "the driver manager converts SQL_C_WCHAR data for the ANSI driver on Windows";

} // namespace

class UTF8AsWChar
    : public ClientTestWithParamBase<
        std::tuple<
            std::string,   // the String value in hex, as sent by the server
            std::u16string // expected UTF-16 code units
        >
    >
{
};

TEST_P(UTF8AsWChar, GetData) {
    if (driverManagerConvertsWChar(hdbc))
        GTEST_SKIP() << skip_reason;

    const auto & [hex, expected] = GetParam();

    auto query = fromUTF8<PTChar>("SELECT unhex('" + hex + "') AS col");
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS));
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLFetch(hstmt));

    SQLWCHAR col[64] = {};
    SQLLEN col_ind = 0;
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetData(hstmt, 1, SQL_C_WCHAR, col, sizeof(col), &col_ind));

    ASSERT_GE(col_ind, 0);
    ASSERT_LT(col_ind, static_cast<SQLLEN>(sizeof(col)));
    const std::u16string actual(col, col + col_ind / sizeof(SQLWCHAR));
    EXPECT_EQ(actual, expected);

    ASSERT_EQ(SQLFetch(hstmt), SQL_NO_DATA);
}

INSTANTIATE_TEST_SUITE_P(
    UTFConversion,
    UTF8AsWChar,
    ::testing::ValuesIn(std::initializer_list<std::tuple<std::string, std::u16string>>{
        { "D09FD180D0B8D0B2D0B5D182", { 0x41F, 0x440, 0x438, 0x432, 0x435, 0x442 } },
        { "F09F988078", { 0xD83D, 0xDE00, 'x' } },
        { "61FF62E282", { 'a', 0xFFFD, 'b', 0xFFFD } },
        { "61C32862", { 'a', 0xFFFD, '(', 'b' } },
        { "61F09F98", { 'a', 0xFFFD } },
        { "61C0AF62", { 'a', 0xFFFD, 0xFFFD, 'b' } },
        { "61EDA08062", { 'a', 0xFFFD, 0xFFFD, 0xFFFD, 'b' } },
        { "61F490808062", { 'a', 0xFFFD, 0xFFFD, 0xFFFD, 0xFFFD, 'b' } },
        { "61F18080E180C262806380BF64", { 'a', 0xFFFD, 0xFFFD, 0xFFFD, 'b', 0xFFFD, 'c', 0xFFFD, 0xFFFD, 'd' } }
    })
);

class WCharParameterAsUTF8
    : public ClientTestWithParamBase<
        std::tuple<
            std::u16string, // the parameter value in UTF-16 code units
            std::string     // expected UTF-8 bytes in hex, as received by the server
        >
    >
{
};

TEST_P(WCharParameterAsUTF8, BindParameter) {
    if (driverManagerConvertsWChar(hdbc))
        GTEST_SKIP() << skip_reason;

    const auto & [param, expected_hex] = GetParam();

    auto query = fromUTF8<PTChar>("SELECT hex(?) AS col");
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLPrepare(hstmt, ptcharCast(query.data()), SQL_NTS));

    std::vector<SQLWCHAR> param_value(param.begin(), param.end());
    SQLLEN param_ind = static_cast<SQLLEN>(param_value.size() * sizeof(SQLWCHAR));
    ODBC_CALL_ON_STMT_THROW(hstmt,
        SQLBindParameter(
            hstmt,
            1,
            SQL_PARAM_INPUT,
            SQL_C_WCHAR,
            SQL_WVARCHAR,
            param_value.size(),
            0,
            param_value.data(),
            param_ind,
            &param_ind
        )
    );

    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecute(hstmt));
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLFetch(hstmt));

    char col[128] = {};
    SQLLEN col_ind = 0;
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetData(hstmt, 1, SQL_C_CHAR, col, sizeof(col), &col_ind));

    ASSERT_GE(col_ind, 0);
    ASSERT_LT(col_ind, static_cast<SQLLEN>(sizeof(col)));
    EXPECT_EQ(std::string(col, col_ind), expected_hex);

    ASSERT_EQ(SQLFetch(hstmt), SQL_NO_DATA);
}

INSTANTIATE_TEST_SUITE_P(
    UTFConversion,
    WCharParameterAsUTF8,
    ::testing::ValuesIn(std::initializer_list<std::tuple<std::u16string, std::string>>{
        { { 'a', 0xE9, 0x6F22 }, "61C3A9E6BCA2" },
        { { 0xD83D, 0xDE00, 'x' }, "F09F988078" },
        { { 'a', 0xD800, 'b' }, "61EFBFBD62" },
        { { 'a', 0xDC00, 'b' }, "61EFBFBD62" },
        { { 'a', 0xD800 }, "61EFBFBD" }
    })
);

// Integration tests that use the driver through nanodbc (contrib/nanodbc), a C++ ODBC library, as
// an application does: nanodbc binds the result columns itself, from the types and sizes that the
// driver reports, and fetches through the Driver Manager.
//
// nanodbc is built as an ANSI library: its strings are narrow and it calls the ANSI functions. The
// tests run with each DSN of TEST_DSN_LIST, so also with the Unicode driver. On Linux, the ANSI
// functions take UTF-8 text (test/clickhouse-test-runner/README.md, "Why the ANSI driver"). The
// tests read UTF-8 on macOS too, where the Driver Manager is also the bundled unixODBC (built
// without iconv there). For the Unicode driver, the Driver Manager converts the text of the ANSI
// functions (the query, the column names) to UTF-16 itself, and the bundled unixODBC does not read
// that text as UTF-8. So most queries use ASCII text only, and make the non-ASCII values with
// char().

#include "driver/platform/config_cmake.h"
#include "driver/platform/platform.h"
#include "driver/test/gtest_env.h"

#include <odbcinst.h>

#include <nanodbc/nanodbc.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using Rows = std::vector<std::vector<std::string>>;

// A small StringMaxLength: nanodbc allocates the buffer of a bound String column for the column size
// that the driver reports (4 bytes for each character, contrib/nanodbc-cmake), for each row of the
// rowset. With the default column size, a rowset of a few rows needs hundreds of megabytes.
const std::string string_max_length = ";StringMaxLength=1024";

std::string connectionString(const std::string & attributes) {
    return "DSN=" + TestEnvironment::getInstance().getDSN() + attributes;
}

std::string toLower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::tolower(c); });
    return text;
}

// All rows of the result, each value read as a string ("NULL" for a NULL value).
Rows readRows(nanodbc::result & result) {
    Rows rows;
    while (result.next()) {
        auto & row = rows.emplace_back();
        for (short column = 0; column < result.columns(); ++column)
            row.push_back(result.get<std::string>(column, std::string("NULL")));
    }
    return rows;
}

std::string readString(nanodbc::connection & connection, const std::string & query) {
    auto result = nanodbc::execute(connection, query);
    if (!result.next())
        throw std::runtime_error("no rows: " + query);
    return result.get<std::string>(0);
}

std::string repeat(const std::string & text, std::size_t count) {
    std::string result;
    for (std::size_t i = 0; i < count; ++i)
        result += text;
    return result;
}

// A name in back quotes, for a query (ClickHouse escapes '\' and '`' in it with '\').
std::string quoteIdentifier(const std::string & name) {
    std::string quoted = "`";
    for (char c : name) {
        if (c == '\\' || c == '`')
            quoted += '\\';
        quoted += c;
    }
    return quoted + "`";
}

// A URL-decoded part of a query string, as Poco::URI::getQueryParameters decodes it: '+' is a
// space, and %XX is the byte XX.
std::string urlDecode(const std::string & text) {
    const auto hexValue = [](char c) -> int {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    };

    std::string decoded;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '+') {
            decoded += ' ';
        }
        else if (text[i] == '%' && i + 2 < text.size() && hexValue(text[i + 1]) >= 0 && hexValue(text[i + 2]) >= 0) {
            decoded += static_cast<char>(hexValue(text[i + 1]) * 16 + hexValue(text[i + 2]));
            i += 2;
        }
        else {
            decoded += text[i];
        }
    }
    return decoded;
}

// A random part for the names of the tables of this process, the same for all its tests.
const std::string & processId() {
    static const std::string id = [] {
        std::random_device device;
        const std::uint64_t value = (static_cast<std::uint64_t>(device()) << 32)
            ^ device()
            ^ static_cast<std::uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());
        char text[17] = {};
        std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(value));
        return std::string(text);
    }();
    return id;
}

// The calendar fields of a date and time value.
struct DateTimeFields {
    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
};

// The fields of a Unix time in the local time zone of this process.
DateTimeFields localFields(std::int64_t unix_time) {
    const auto time = static_cast<std::time_t>(unix_time);
    std::tm local = {};
#if defined(_WIN32)
    localtime_s(&local, &time);
#else
    localtime_r(&time, &local);
#endif
    return {local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec};
}

class NanodbcTest
    : public ::testing::Test
{
protected:
    void SetUp() override {
        connection.connect(connectionString(string_max_length));
    }

    void TearDown() override {
        if (connection.connected()) {
            for (const auto & table : created_tables)
                nanodbc::just_execute(connection, "DROP TABLE IF EXISTS " + table);
        }
    }

    // Creates a table of this test. The name has a random part that is the same for all tests of
    // the process, so that test programs that run at the same time on one database (with other
    // DSNs, or as other shards) never use the same table. The test drops only the tables that it
    // created.
    std::string createTable(const std::string & name, const std::string & columns) {
        const std::string table = "nanodbc_it_" + name + "_" + processId();
        nanodbc::just_execute(connection, "CREATE TABLE " + table + " (" + columns + ") ENGINE = MergeTree ORDER BY tuple()");
        created_tables.push_back(table);
        return table;
    }

    bool isUnicodeDriver() {
        // SQL_DRIVER_NAME: the Unicode driver reports CLICKHOUSEODBCW.DLL, the ANSI driver
        // CLICKHOUSEODBC.DLL (on every platform).
        return toLower(connection.driver_name()).find("clickhouseodbcw") != std::string::npos;
    }

    // The result format of the DSN (README, "URL query string"): the parameter default_format of
    // the query string of its Url, or ODBCDriver2. As the driver does (Poco::URI::getQueryParameters
    // in driver/connection.cpp), the name and the value are URL-decoded with '+' as a space, and the
    // name is compared without case. With more than one such parameter, the server selects the
    // format: the result is empty (unknown).
    static std::string resultFormat() {
        const auto & dsn = TestEnvironment::getInstance().getDSN();
        char url[4096] = {};
        SQLGetPrivateProfileString(dsn.c_str(), "Url", "", url, sizeof(url), "ODBC.INI");

        std::string text = url;
        text = text.substr(0, text.find('#'));
        const auto query_start = text.find('?');
        if (query_start == std::string::npos)
            return "ODBCDriver2";

        std::string format = "ODBCDriver2";
        int count = 0;
        std::size_t start = query_start + 1;
        while (start < text.size()) {
            auto end = text.find('&', start);
            if (end == std::string::npos)
                end = text.size();
            const auto parameter = text.substr(start, end - start);
            const auto equals = parameter.find('=');
            const auto name = urlDecode(parameter.substr(0, equals));
            if (toLower(name) == "default_format") {
                format = equals == std::string::npos ? std::string() : urlDecode(parameter.substr(equals + 1));
                ++count;
            }
            start = end + 1;
        }
        // With an empty value, the driver sends the empty parameter, and the server selects the
        // format: unknown too.
        if (count > 1)
            return std::string();
        return format;
    }

    nanodbc::connection connection;
    std::vector<std::string> created_tables;
};

} // namespace

TEST_F(NanodbcTest, Connects) {
    EXPECT_EQ(connection.dbms_name(), "ClickHouse");
    EXPECT_NE(toLower(connection.driver_name()).find("clickhouseodbc"), std::string::npos) << connection.driver_name();
}

TEST_F(NanodbcTest, SelectsAnExpression) {
    auto result = nanodbc::execute(connection, "SELECT 1 + 1");
    // For a SELECT, the count of SQLRowCount is defined by the driver, but the call must succeed.
    EXPECT_NO_THROW(static_cast<void>(result.affected_rows()));
    ASSERT_EQ(result.columns(), 1);
    ASSERT_TRUE(result.next());
    EXPECT_EQ(result.get<int>(0), 2);
    EXPECT_EQ(result.get<std::string>(0), "2");
    EXPECT_FALSE(result.next());
}

TEST_F(NanodbcTest, ReadsNullValues) {
    // One row at a time, and rowsets of 3 rows: the NULL indicator of each row of the rowset.
    for (long rowset_size : {1L, 3L}) {
        SCOPED_TRACE("rowset size " + std::to_string(rowset_size));
        auto result = nanodbc::execute(connection,
            "SELECT number, if(number % 2 = 0, NULL, toString(number)) FROM numbers(5)", rowset_size);
        for (int row = 0; row < 5; ++row) {
            ASSERT_TRUE(result.next());
            EXPECT_EQ(result.get<int>(0), row);
            EXPECT_FALSE(result.is_null(0));
            EXPECT_EQ(result.is_null(1), row % 2 == 0);
            if (row % 2 != 0)
                EXPECT_EQ(result.get<std::string>(1), std::to_string(row));
        }
        EXPECT_FALSE(result.next());
    }
}

TEST_F(NanodbcTest, ReadsTheRowsOfATable) {
    const auto table = createTable("numbers", "a Int32");
    for (const auto * value : {"1", "2"}) {
        auto result = nanodbc::execute(connection, "INSERT INTO " + table + " VALUES (" + value + ")");
        // The count of inserted rows, or -1 when the driver does not know it (SQLRowCount).
        const auto count = result.affected_rows();
        EXPECT_TRUE(count == 1 || count == -1) << count;
    }

    auto result = nanodbc::execute(connection, "SELECT a FROM " + table + " ORDER BY a");
    EXPECT_EQ(readRows(result), (Rows{{"1"}, {"2"}}));
}

TEST_F(NanodbcTest, ReadsManyRows) {
    const auto table = createTable("strings", "id UInt64, str String");
    nanodbc::just_execute(connection, "INSERT INTO " + table + " SELECT number, hex(number + 100000) FROM numbers(100)");

    // hex() writes the bytes of the number, without the leading zero bytes: 100000 is 0186A0.
    Rows expected;
    for (int id = 0; id < 100; ++id) {
        char hex[16] = {};
        std::snprintf(hex, sizeof(hex), "%06X", id + 100000);
        expected.push_back({std::to_string(id), hex});
    }

    {
        auto result = nanodbc::execute(connection, "SELECT count() FROM " + table);
        ASSERT_TRUE(result.next());
        EXPECT_EQ(result.get<std::int64_t>(0), 100);
    }

    // One row at a time, and rowsets of 7 rows (the last rowset has 2 rows).
    for (long rowset_size : {1L, 7L}) {
        SCOPED_TRACE("rowset size " + std::to_string(rowset_size));
        auto result = nanodbc::execute(connection, "SELECT id, str FROM " + table + " ORDER BY id", rowset_size);

        Rows rows;
        while (result.next()) {
            // The rows fetched into the current rowset (SQL_ATTR_ROWS_FETCHED_PTR).
            const long first_row_of_rowset = static_cast<long>(rows.size()) / rowset_size * rowset_size;
            EXPECT_EQ(result.rows(), std::min(rowset_size, 100 - first_row_of_rowset)) << "row " << rows.size();
            rows.push_back({std::to_string(result.get<std::uint64_t>(0)), result.get<std::string>(1)});
        }
        EXPECT_EQ(rows, expected);
    }

    {
        // Names with the database, as some BI tools write them. Each group has one row, so the
        // sum is the id.
        const auto qualified_table = quoteIdentifier(readString(connection, "SELECT currentDatabase()")) + "." + quoteIdentifier(table);
        const auto column = qualified_table + ".";
        auto result = nanodbc::execute(connection,
            "SELECT " + column + "`str` AS `platform`, SUM(" + column + "`id`) AS `sum_installs_ok` "
            "FROM " + qualified_table + " GROUP BY `str`");
        ASSERT_EQ(result.columns(), 2);
        EXPECT_EQ(result.column_name(0), "platform");
        EXPECT_EQ(result.column_name(1), "sum_installs_ok");

        Rows expected_sums;
        for (const auto & row : expected)
            expected_sums.push_back({row.at(1), row.at(0)});

        auto rows = readRows(result);
        std::sort(rows.begin(), rows.end());
        EXPECT_EQ(rows, expected_sums);
    }
}

TEST_F(NanodbcTest, ReadsColumnsByNameAndByNumber) {
    const auto table = createTable("pairs", "a Int32, b String");
    nanodbc::just_execute(connection, "INSERT INTO " + table + " VALUES (1, 'one')");
    nanodbc::just_execute(connection, "INSERT INTO " + table + " VALUES (2, 'two')");
    nanodbc::just_execute(connection, "INSERT INTO " + table + " VALUES (3, 'tri')");
    // The column `a` gets the default value of Int32, 0.
    nanodbc::just_execute(connection, "INSERT INTO " + table + " (b) VALUES ('z')");

    {
        auto result = nanodbc::execute(connection, "SELECT a AS first, b AS second FROM " + table + " WHERE a = 1");
        ASSERT_TRUE(result.next());
        EXPECT_EQ(result.get<int>("first"), 1);
        EXPECT_EQ(result.get<std::string>("second"), "one");
        EXPECT_EQ(result.get<int>(0), 1);
        EXPECT_EQ(result.get<std::string>(1), "one");
        EXPECT_FALSE(result.next());
    }

    auto result = nanodbc::execute(connection, "SELECT * FROM " + table + " ORDER BY a");
    ASSERT_EQ(result.columns(), 2);
    EXPECT_EQ(result.column_name(0), "a");
    EXPECT_EQ(result.column_name(1), "b");
    EXPECT_EQ(readRows(result), (Rows{{"0", "z"}, {"1", "one"}, {"2", "two"}, {"3", "tri"}}));
}

TEST_F(NanodbcTest, ReadsStringsOfDifferentLengths) {
    {
        auto result = nanodbc::execute(connection,
            "SELECT number, (CASE WHEN (number == 1) THEN 'o' WHEN (number == 2) THEN 'two long string' "
            "WHEN (number == 3) THEN 'r' ELSE '-' END) FROM system.numbers LIMIT 5");
        EXPECT_EQ(readRows(result), (Rows{{"0", "-"}, {"1", "o"}, {"2", "two long string"}, {"3", "r"}, {"4", "-"}}));
    }

    {
        auto result = nanodbc::execute(connection, "SELECT (CASE WHEN 1 > 0 THEN 'ABCDEFGHIJKLMNOPQRSTUVWXYZ' ELSE NULL END)");
        EXPECT_EQ(readRows(result), (Rows{{"ABCDEFGHIJKLMNOPQRSTUVWXYZ"}}));
    }

    {
        // A constant column after the columns of a table, in each row. All rows are fetched in
        // one rowset, so each row has buffers of its own: a column that the driver does not write
        // in a row reads as empty, not as the value of the row before. The names of the build
        // options are different in each row, so a row that is read twice fails too.
        const long rowset_size = 1000;
        auto result = nanodbc::execute(connection,
            "SELECT name, length(value), (CASE WHEN 1 > 0 THEN 'ABC' ELSE 'ABCDEFG' END), count() OVER () "
            "FROM system.build_options",
            rowset_size);
        ASSERT_TRUE(result.next());
        const auto count = result.get<long>(3);
        ASSERT_GT(count, 0);
        ASSERT_LT(count, rowset_size);
        // The first fetch gives all rows.
        ASSERT_EQ(result.rows(), count);

        std::vector<std::string> names;
        do {
            EXPECT_EQ(result.get<std::string>(2), "ABC") << result.get<std::string>(0);
            EXPECT_FALSE(result.get<std::string>(0).empty());
            names.push_back(result.get<std::string>(0));
        } while (result.next());
        EXPECT_EQ(static_cast<long>(names.size()), count);

        std::sort(names.begin(), names.end());
        const auto duplicate = std::adjacent_find(names.begin(), names.end());
        EXPECT_TRUE(duplicate == names.end()) << "read twice: " << *duplicate;
    }
}

TEST_F(NanodbcTest, ReadsLongValues) {
    // Values of 1,000 to 3,800 bytes, each with a constant column after it, one row at a time and
    // in one rowset. With StringMaxLength=4000, each value fits in the buffer that nanodbc binds for
    // the column.
    nanodbc::connection long_strings(connectionString(";StringMaxLength=4000"));

    Rows expected;
    for (int row = 0; row < 5; ++row)
        expected.push_back({std::to_string(row), std::string(1000 + 700 * row, static_cast<char>('a' + row)), "ABC"});

    for (long rowset_size : {1L, 5L}) {
        SCOPED_TRACE("rowset size " + std::to_string(rowset_size));
        auto result = nanodbc::execute(long_strings,
            "SELECT number, repeat(char(97 + number), 1000 + 700 * number), 'ABC' FROM numbers(5)", rowset_size);
        ASSERT_EQ(result.column_size(1), 4000);
        EXPECT_EQ(readRows(result), expected);
    }
}

#if defined(_WIN32)
#    define SKIP_IF_NARROW_TEXT_IS_NOT_UTF8() \
        GTEST_SKIP() << "On Windows, the encoding of SQL_C_CHAR text is not documented"
#else
#    define SKIP_IF_NARROW_TEXT_IS_NOT_UTF8()
#endif

TEST_F(NanodbcTest, ReadsMultiByteUtf8Values) {
    SKIP_IF_NARROW_TEXT_IS_NOT_UTF8();

    // U+0430 (2 bytes in UTF-8), U+3042 (3 bytes) and U+1F600 (4 bytes).
    auto result = nanodbc::execute(connection,
        "SELECT repeat(char(0xD0, 0xB0), 33), repeat(char(0xE3, 0x81, 0x82), 33), repeat(char(0xF0, 0x9F, 0x98, 0x80), 33), 'end'");
    EXPECT_EQ(readRows(result),
        (Rows{{repeat("\xD0\xB0", 33), repeat("\xE3\x81\x82", 33), repeat("\xF0\x9F\x98\x80", 33), "end"}}));
}

TEST_F(NanodbcTest, ReadsNonAsciiQueryTextAndColumnNames) {
    SKIP_IF_NARROW_TEXT_IS_NOT_UTF8();
    if (isUnicodeDriver())
        GTEST_SKIP() << "The Driver Manager converts the text of an ANSI application for the Unicode driver";

    // "абвгдеёжзийклмнопрстуфхцчшщъыьэюя" and the same in upper case, as UTF-8.
    const std::string lower =
        "\xD0\xB0\xD0\xB1\xD0\xB2\xD0\xB3\xD0\xB4\xD0\xB5\xD1\x91\xD0\xB6\xD0\xB7\xD0\xB8\xD0\xB9"
        "\xD0\xBA\xD0\xBB\xD0\xBC\xD0\xBD\xD0\xBE\xD0\xBF\xD1\x80\xD1\x81\xD1\x82\xD1\x83\xD1\x84"
        "\xD1\x85\xD1\x86\xD1\x87\xD1\x88\xD1\x89\xD1\x8A\xD1\x8B\xD1\x8C\xD1\x8D\xD1\x8E\xD1\x8F";
    const std::string upper =
        "\xD0\x90\xD0\x91\xD0\x92\xD0\x93\xD0\x94\xD0\x95\xD0\x81\xD0\x96\xD0\x97\xD0\x98\xD0\x99"
        "\xD0\x9A\xD0\x9B\xD0\x9C\xD0\x9D\xD0\x9E\xD0\x9F\xD0\xA0\xD0\xA1\xD0\xA2\xD0\xA3\xD0\xA4"
        "\xD0\xA5\xD0\xA6\xD0\xA7\xD0\xA8\xD0\xA9\xD0\xAA\xD0\xAB\xD0\xAC\xD0\xAD\xD0\xAE\xD0\xAF";
    const std::string literal = "'" + lower + upper + "'";

    auto result = nanodbc::execute(connection, "SELECT " + literal + ", 1 AS `" + lower + "`");
    ASSERT_EQ(result.columns(), 2);
#if !defined(WORKAROUND_ENABLE_NO_UNICODE_CHARS_IN_COLUMN_NAMES_IN_TESTS)
    EXPECT_EQ(result.column_name(1), lower);
#endif
    EXPECT_EQ(readRows(result), (Rows{{lower + upper, "1"}}));
}

TEST_F(NanodbcTest, ReadsValuesAsLongAsTheColumnSize) {
    SKIP_IF_NARROW_TEXT_IS_NOT_UTF8();

    // nanodbc sizes the buffer of a bound String column from the column size that the driver
    // reports. A value as long as the column size, in characters of 4 bytes each, must be read
    // completely, also the column after it, and also in a rowset of 2 rows. The test makes the
    // column size small with the connection attribute StringMaxLength; the ASSERT checks that
    // precondition. A buffer that is too small (nanodbc without NANODBC_OVERALLOCATE_CHAR) makes
    // nanodbc read the value again with SQLGetData; with a rowset of 2 rows, that gives a wrong
    // second row.
    nanodbc::connection short_strings(connectionString(";StringMaxLength=8"));

    const std::string emojis = repeat("\xF0\x9F\x98\x80", 8);
    const std::string letters = repeat("\xD0\xB0", 8);

    for (long rowset_size : {1L, 2L}) {
        SCOPED_TRACE("rowset size " + std::to_string(rowset_size));
        auto result = nanodbc::execute(short_strings,
            "SELECT if(number = 0, repeat(char(0xF0, 0x9F, 0x98, 0x80), 8), repeat(char(0xD0, 0xB0), 8)), "
            "toString(number) FROM numbers(2)",
            rowset_size);
        ASSERT_EQ(result.column_size(0), 8);
        EXPECT_EQ(readRows(result), (Rows{{emojis, "0"}, {letters, "1"}}));
    }
}

TEST_F(NanodbcTest, ReadsIntegerLimits) {
    // Each literal gets the smallest integer type that holds it, so these are the limits of each
    // integer type of ClickHouse and the values next to them.
    const std::vector<std::string> values = {
        "-127", "-128", "-129", "126", "127", "128", "255", "256", "257",
        "-32767", "-32768", "-32769", "32766", "32767", "32768", "65535", "65536", "65537",
        "-2147483647", "-2147483648", "-2147483649", "2147483646", "2147483647", "2147483648",
        "4294967295", "4294967296", "4294967297",
        "-9223372036854775807", "-9223372036854775808", "9223372036854775806", "9223372036854775807",
        "9223372036854775808", "18446744073709551615",
    };

    std::string query = "SELECT ";
    for (std::size_t i = 0; i < values.size(); ++i)
        query += (i == 0 ? "" : ", ") + values[i];

    // The maximum values of the signed types: a positive literal gets an unsigned type.
    const std::vector<std::string> signed_maximums = {
        "toInt8(127)", "toInt16(32767)", "toInt32(2147483647)", "toInt64(9223372036854775807)"};
    for (const auto & value : signed_maximums)
        query += ", " + value;

    auto expected = values;
    expected.insert(expected.end(), {"127", "32767", "2147483647", "9223372036854775807"});

    // With HugeIntAsString=off (a DSN can set it on), the driver reports the integer types as
    // integer SQL types (README), so nanodbc reads them as integers, not as text.
    nanodbc::connection integers(connectionString(string_max_length + ";HugeIntAsString=off"));
    auto result = nanodbc::execute(integers, query);
    for (short column = 0; column < result.columns(); ++column) {
        const auto type = result.column_datatype(column);
        EXPECT_TRUE(type == SQL_TINYINT || type == SQL_SMALLINT || type == SQL_INTEGER || type == SQL_BIGINT)
            << "column " << column << ": SQL type " << type;
    }
    EXPECT_EQ(readRows(result), (Rows{expected}));
}

TEST_F(NanodbcTest, ReadsIntegerArithmetic) {
    auto result = nanodbc::execute(connection, "SELECT 2147483647, 2147483648, 2147483647 + 1, 2147483647 + 10, 4294967295");
    EXPECT_EQ(readRows(result), (Rows{{"2147483647", "2147483648", "2147483648", "2147483657", "4294967295"}}));
}

TEST_F(NanodbcTest, ReadsDateValues) {
    // Only with ODBCDriver2. RowBinaryWithNamesAndTypes does not read Date32 yet (#515), and in a
    // local time zone west of UTC, it reads a Date as the day before.
    const auto format = resultFormat();
    if (format == "RowBinaryWithNamesAndTypes")
        GTEST_SKIP() << "RowBinaryWithNamesAndTypes does not read Date32 (#515), and reads a Date as the day before west of UTC";
    if (format != "ODBCDriver2")
        GTEST_SKIP() << "The result format is " << (format.empty() ? "unknown" : format);

    auto result = nanodbc::execute(connection, "SELECT toDate('2020-01-02'), toDate32('1900-01-01')");
    ASSERT_TRUE(result.next());

    const auto date = result.get<nanodbc::date>(0);
    EXPECT_EQ(date.year, 2020);
    EXPECT_EQ(date.month, 1);
    EXPECT_EQ(date.day, 2);

    const auto date32 = result.get<nanodbc::date>(1);
    EXPECT_EQ(date32.year, 1900);
    EXPECT_EQ(date32.month, 1);
    EXPECT_EQ(date32.day, 1);
}

TEST_F(NanodbcTest, ReadsDateTimeValues) {
    // The driver presents date and time values in the time zone of the server with ODBCDriver2,
    // and in the local time zone with RowBinaryWithNamesAndTypes (README, the note after the table
    // of the URL query string). Each query gives the value, its Unix time, and its fields in the
    // time zone of the server.
    const auto format = resultFormat();
    if (format != "ODBCDriver2" && format != "RowBinaryWithNamesAndTypes")
        GTEST_SKIP() << "The result format is " << (format.empty() ? "unknown" : format);

    const auto expectFields = [&](nanodbc::result & result, const DateTimeFields & server_fields) {
        const auto expected = (format == "ODBCDriver2" ? server_fields : localFields(result.get<std::int64_t>(1)));

        const auto timestamp = result.get<nanodbc::timestamp>(0);
        EXPECT_EQ(timestamp.year, expected.year);
        EXPECT_EQ(timestamp.month, expected.month);
        EXPECT_EQ(timestamp.day, expected.day);
        EXPECT_EQ(timestamp.hour, expected.hour);
        EXPECT_EQ(timestamp.min, expected.minute);
        EXPECT_EQ(timestamp.sec, expected.second);
        EXPECT_EQ(timestamp.fract, 0);

        // nanodbc converts the timestamp that it read to a date itself (it does not ask the driver
        // for SQL_C_TYPE_DATE).
        const auto date = result.get<nanodbc::date>(0);
        EXPECT_EQ(date.year, expected.year);
        EXPECT_EQ(date.month, expected.month);
        EXPECT_EQ(date.day, expected.day);
    };

    {
        auto result = nanodbc::execute(connection, "SELECT toDateTime('2020-01-02 03:04:05') AS x, toUnixTimestamp(x)");
        ASSERT_TRUE(result.next());
        expectFields(result, {2020, 1, 2, 3, 4, 5});
    }

    // The driver replaces the escape sequence {fn current_timestamp} with the current time of the
    // server.
    const auto table = createTable("dates", "x DateTime");
    nanodbc::just_execute(connection, "INSERT INTO " + table + " VALUES ({fn current_timestamp})");

    auto result = nanodbc::execute(connection,
        "SELECT x, toUnixTimestamp(x), toYear(x), toMonth(x), toDayOfMonth(x), toHour(x), toMinute(x), toSecond(x), "
        "dateDiff('second', x, now()) FROM " + table);
    ASSERT_TRUE(result.next());
    expectFields(result, {result.get<int>(2), result.get<int>(3), result.get<int>(4),
        result.get<int>(5), result.get<int>(6), result.get<int>(7)});

    const auto age = result.get<std::int64_t>(8);
    EXPECT_GE(age, 0);
    EXPECT_LT(age, 600);
    EXPECT_FALSE(result.next());
}

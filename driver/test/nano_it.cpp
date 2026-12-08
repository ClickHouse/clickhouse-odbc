// Integration tests that use the driver through nanodbc (contrib/nanodbc), a C++ ODBC library, as
// an application does: nanodbc binds the result columns itself, from the types and sizes that the
// driver reports, and fetches through the Driver Manager.
//
// nanodbc is built as an ANSI library: its strings are narrow and it calls the ANSI functions.
// The tests run with each DSN of TEST_DSN_LIST, so also with the Unicode driver. With the Unicode
// driver, the Driver Manager converts the query text of an ANSI application from the application's
// code page, so the queries use ASCII text only, and make non-ASCII values with char().

#include "driver/test/gtest_env.h"

#include <nanodbc/nanodbc.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace {

using Rows = std::vector<std::vector<std::string>>;

std::string connectionString(const std::string & attributes = "") {
    return "DSN=" + TestEnvironment::getInstance().getDSN() + attributes;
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

std::string repeat(const std::string & text, std::size_t count) {
    std::string result;
    for (std::size_t i = 0; i < count; ++i)
        result += text;
    return result;
}

class NanodbcTest
    : public ::testing::Test
{
protected:
    void SetUp() override {
        connection.connect(connectionString());
        dropTables();
    }

    void TearDown() override {
        if (connection.connected())
            dropTables();
    }

    void dropTables() {
        for (const auto * table : {"nanodbc_it_numbers", "nanodbc_it_strings", "nanodbc_it_pairs", "nanodbc_it_dates"})
            nanodbc::just_execute(connection, std::string("DROP TABLE IF EXISTS ") + table);
    }

    nanodbc::connection connection;
};

} // namespace

TEST_F(NanodbcTest, Connects) {
    EXPECT_TRUE(connection.connected());
    EXPECT_EQ(connection.dbms_name(), "ClickHouse");
}

TEST_F(NanodbcTest, SelectsAnExpression) {
    auto result = nanodbc::execute(connection, "SELECT 1 + 1");
    ASSERT_EQ(result.columns(), 1);
    ASSERT_TRUE(result.next());
    EXPECT_EQ(result.get<int>(0), 2);
    EXPECT_EQ(result.get<std::string>(0), "2");
    EXPECT_FALSE(result.next());
}

TEST_F(NanodbcTest, ReadsTheRowsOfATable) {
    nanodbc::just_execute(connection, "CREATE TABLE nanodbc_it_numbers (a Int32) ENGINE = Memory");
    nanodbc::just_execute(connection, "INSERT INTO nanodbc_it_numbers VALUES (1)");
    nanodbc::just_execute(connection, "INSERT INTO nanodbc_it_numbers VALUES (2)");

    auto result = nanodbc::execute(connection, "SELECT a FROM nanodbc_it_numbers ORDER BY a");
    EXPECT_EQ(readRows(result), (Rows{{"1"}, {"2"}}));
}

TEST_F(NanodbcTest, ReadsManyRows) {
    nanodbc::just_execute(connection, "CREATE TABLE nanodbc_it_strings (id UInt64, str String, dt DateTime) ENGINE = Memory");
    nanodbc::just_execute(connection,
        "INSERT INTO nanodbc_it_strings SELECT number, hex(number + 100000), toDateTime('2020-01-02 03:04:05') FROM numbers(100)");

    // hex() writes the bytes of the number, without the leading zero bytes: 100000 is 0186A0.
    Rows expected;
    std::map<std::string, std::string> expected_sums;
    for (int id = 0; id < 100; ++id) {
        char hex[16] = {};
        std::snprintf(hex, sizeof(hex), "%06X", id + 100000);
        expected.push_back({std::to_string(id), hex, "2020-01-02 03:04:05"});
        expected_sums[hex] = std::to_string(id);
    }

    {
        auto result = nanodbc::execute(connection, "SELECT count() FROM nanodbc_it_strings");
        ASSERT_TRUE(result.next());
        EXPECT_EQ(result.get<std::int64_t>(0), 100);
    }

    // One row at a time, and rowsets of 7 rows (the last rowset has 2 rows).
    for (long rowset_size : {1L, 7L}) {
        SCOPED_TRACE("rowset size " + std::to_string(rowset_size));
        auto result = nanodbc::execute(connection, "SELECT id, str, dt FROM nanodbc_it_strings ORDER BY id", rowset_size);
        EXPECT_EQ(result.rowset_size(), rowset_size);

        Rows rows;
        while (result.next()) {
            const auto dt = result.get<nanodbc::timestamp>(2);
            char text[32] = {};
            std::snprintf(text, sizeof(text), "%04d-%02d-%02d %02d:%02d:%02d", dt.year, dt.month, dt.day, dt.hour, dt.min, dt.sec);
            EXPECT_EQ(dt.fract, 0);
            rows.push_back({std::to_string(result.get<std::uint64_t>(0)), result.get<std::string>(1), text});
        }
        EXPECT_EQ(rows, expected);
    }

    {
        auto result = nanodbc::execute(connection,
            "SELECT `nanodbc_it_strings`.`str` AS `platform`, SUM(`nanodbc_it_strings`.`id`) AS `sum_installs_ok` "
            "FROM `nanodbc_it_strings` GROUP BY `str`");
        ASSERT_EQ(result.columns(), 2);
        EXPECT_EQ(result.column_name(0), "platform");
        EXPECT_EQ(result.column_name(1), "sum_installs_ok");

        std::map<std::string, std::string> sums;
        for (const auto & row : readRows(result))
            sums[row.at(0)] = row.at(1);
        EXPECT_EQ(sums, expected_sums);
    }
}

TEST_F(NanodbcTest, ReadsColumnsByNameAndByNumber) {
    nanodbc::just_execute(connection, "CREATE TABLE nanodbc_it_pairs (a Int32, b String) ENGINE = Memory");
    nanodbc::just_execute(connection, "INSERT INTO nanodbc_it_pairs VALUES (1, 'one')");
    nanodbc::just_execute(connection, "INSERT INTO nanodbc_it_pairs VALUES (2, 'two')");
    nanodbc::just_execute(connection, "INSERT INTO nanodbc_it_pairs VALUES (3, 'tri')");
    // The column `a` gets the default value of Int32, 0.
    nanodbc::just_execute(connection, "INSERT INTO nanodbc_it_pairs (b) VALUES ('z')");

    {
        auto result = nanodbc::execute(connection, "SELECT a AS first, b AS second FROM nanodbc_it_pairs WHERE a = 1");
        ASSERT_TRUE(result.next());
        EXPECT_EQ(result.get<int>("first"), 1);
        EXPECT_EQ(result.get<std::string>("second"), "one");
        EXPECT_EQ(result.get<int>(0), 1);
        EXPECT_EQ(result.get<std::string>(1), "one");
        EXPECT_FALSE(result.next());
    }

    auto result = nanodbc::execute(connection, "SELECT * FROM nanodbc_it_pairs ORDER BY a");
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
        // A constant column after the columns of a table, in each row.
        std::int64_t expected_rows = 0;
        {
            auto result = nanodbc::execute(connection, "SELECT count() FROM system.build_options");
            ASSERT_TRUE(result.next());
            expected_rows = result.get<std::int64_t>(0);
        }
        ASSERT_GT(expected_rows, 0);

        auto result = nanodbc::execute(connection,
            "SELECT name, value, (CASE WHEN 1 > 0 THEN 'ABC' ELSE 'ABCDEFG' END) FROM system.build_options");
        const auto rows = readRows(result);
        EXPECT_EQ(static_cast<std::int64_t>(rows.size()), expected_rows);
        for (const auto & row : rows)
            EXPECT_EQ(row.at(2), "ABC") << row.at(0);
    }
}

TEST_F(NanodbcTest, ReadsMultiByteUtf8Values) {
    // U+0430 (2 bytes in UTF-8), U+3042 (3 bytes) and U+1F600 (4 bytes).
    auto result = nanodbc::execute(connection,
        "SELECT repeat(char(0xD0, 0xB0), 33), repeat(char(0xE3, 0x81, 0x82), 33), repeat(char(0xF0, 0x9F, 0x98, 0x80), 33), 'end'");
    EXPECT_EQ(readRows(result),
        (Rows{{repeat("\xD0\xB0", 33), repeat("\xE3\x81\x82", 33), repeat("\xF0\x9F\x98\x80", 33), "end"}}));
}

TEST_F(NanodbcTest, ReadsValuesAsLongAsTheColumnSize) {
    // nanodbc sizes the buffer of a bound String column from the column size that the driver
    // reports, here 8 characters (the connection attribute StringMaxLength). A value of 8 characters
    // of 4 bytes each must be read completely, also the column after it, and also in a rowset of
    // 2 rows.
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

    auto result = nanodbc::execute(connection, query);
    EXPECT_EQ(readRows(result), (Rows{values}));
}

TEST_F(NanodbcTest, ReadsIntegerArithmetic) {
    auto result = nanodbc::execute(connection, "SELECT 2147483647, 2147483648, 2147483647 + 1, 2147483647 + 10, 4294967295");
    EXPECT_EQ(readRows(result), (Rows{{"2147483647", "2147483648", "2147483648", "2147483657", "4294967295"}}));
}

TEST_F(NanodbcTest, ReadsDateTimeValues) {
    {
        auto result = nanodbc::execute(connection, "SELECT toDateTime('2020-01-02 03:04:05')");
        ASSERT_TRUE(result.next());

        const auto timestamp = result.get<nanodbc::timestamp>(0);
        EXPECT_EQ(timestamp.year, 2020);
        EXPECT_EQ(timestamp.month, 1);
        EXPECT_EQ(timestamp.day, 2);
        EXPECT_EQ(timestamp.hour, 3);
        EXPECT_EQ(timestamp.min, 4);
        EXPECT_EQ(timestamp.sec, 5);
        EXPECT_EQ(timestamp.fract, 0);

        const auto date = result.get<nanodbc::date>(0);
        EXPECT_EQ(date.year, 2020);
        EXPECT_EQ(date.month, 1);
        EXPECT_EQ(date.day, 2);
    }

    // The driver replaces the escape sequence {fn current_timestamp} with the current time of the
    // server. The driver presents DateTime values in the time zone of the server (README), so the
    // value read must have the date and time parts that the server computes.
    nanodbc::just_execute(connection, "CREATE TABLE nanodbc_it_dates (x DateTime) ENGINE = Memory");
    nanodbc::just_execute(connection, "INSERT INTO nanodbc_it_dates VALUES ({fn current_timestamp})");

    auto result = nanodbc::execute(connection,
        "SELECT x, toYear(x), toMonth(x), toDayOfMonth(x), toHour(x), toMinute(x), toSecond(x), "
        "dateDiff('second', x, now()) FROM nanodbc_it_dates");
    ASSERT_TRUE(result.next());

    const auto timestamp = result.get<nanodbc::timestamp>(0);
    EXPECT_EQ(timestamp.year, result.get<int>(1));
    EXPECT_EQ(timestamp.month, result.get<int>(2));
    EXPECT_EQ(timestamp.day, result.get<int>(3));
    EXPECT_EQ(timestamp.hour, result.get<int>(4));
    EXPECT_EQ(timestamp.min, result.get<int>(5));
    EXPECT_EQ(timestamp.sec, result.get<int>(6));

    const auto age = result.get<std::int64_t>(7);
    EXPECT_GE(age, 0);
    EXPECT_LT(age, 600);
    EXPECT_FALSE(result.next());
}

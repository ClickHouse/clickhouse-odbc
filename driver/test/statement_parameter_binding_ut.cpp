#include <gtest/gtest.h>

#include "driver/statement.h"
#include "driver/api/impl/impl.h"

class StatementBindingTest : public testing::Test
{
protected:
    void prepare(const std::string& query) {
        statement.prepareQuery(query);
    }

    void bind(
        SQLUSMALLINT    parameter_number,
        SQLSMALLINT     input_output_type,
        SQLSMALLINT     value_type,
        SQLSMALLINT     parameter_type,
        SQLULEN         column_size,
        SQLSMALLINT     decimal_digits,
        SQLPOINTER      parameter_value_ptr,
        SQLLEN          buffer_length,
        SQLLEN *        StrLen_or_IndPtr
    ) {
        auto res = impl::BindParameter(
            &statement,
            parameter_number,
            input_output_type,
            value_type,
            parameter_type,
            column_size,
            decimal_digits,
            parameter_value_ptr,
            buffer_length,
            StrLen_or_IndPtr
        );
        ASSERT_TRUE(SQL_SUCCEEDED(res));
    }

    Statement::HttpRequestData execute() {
        return statement.prepareHttpRequest();
    }


protected:
    Environment environment{Driver::getInstance()};
    Connection connection{environment};
    Statement statement{connection};
};

TEST_F(StatementBindingTest, FromCCharToString) {
    prepare("select ?, ?, ?");

    char char_value[] = "Test String";
    SQLLEN char_len = SQL_NTS;

    bind(1, SQL_PARAM_INPUT, SQL_C_CHAR, SQL_CHAR, 20, 0, char_value, sizeof(char_value), &char_len);
    bind(2, SQL_PARAM_INPUT, SQL_C_CHAR, SQL_VARCHAR, 20, 0, char_value, sizeof(char_value), &char_len);
    bind(3, SQL_PARAM_INPUT, SQL_C_CHAR, SQL_LONGVARCHAR, 20, 0, char_value, sizeof(char_value), &char_len);

    auto [query, params] = execute();
    ASSERT_EQ(query,
        "select "
        "{odbc_positional_1:String}, "
        "{odbc_positional_2:LowCardinality(String)}, "
        "{odbc_positional_3:String}");
    ASSERT_EQ(params.size(), 3);
    ASSERT_EQ(params["param_odbc_positional_1"], char_value);
    ASSERT_EQ(params["param_odbc_positional_2"], char_value);
    ASSERT_EQ(params["param_odbc_positional_3"], char_value);
}

TEST_F(StatementBindingTest, FromCCharToOtherTypes) {
    prepare("select ?, ?, ?, ?, ?, ?");

    char num_as_char[] = "12345";
    char decimal_as_char[] = "123.45";
    char date_as_char[] = "2024-02-13";
    char time_as_char[] = "15:30:45";
    char timestamp_as_char[] = "2024-02-13 15:30:45";
    char guid_as_char[] = "12345678-1234-5678-1234-56789abcdef0";
    SQLLEN char_len = SQL_NTS;

    bind(1, SQL_PARAM_INPUT, SQL_C_CHAR, SQL_INTEGER, 10, 0, num_as_char, sizeof(num_as_char), &char_len);
    bind(2, SQL_PARAM_INPUT, SQL_C_CHAR, SQL_DECIMAL, 10, 2, decimal_as_char, sizeof(decimal_as_char), &char_len);
    bind(3, SQL_PARAM_INPUT, SQL_C_CHAR, SQL_TYPE_DATE, 10, 0, date_as_char, sizeof(date_as_char), &char_len);
    bind(4, SQL_PARAM_INPUT, SQL_C_CHAR, SQL_TYPE_TIME, 8, 0, time_as_char, sizeof(time_as_char), &char_len);
    bind(5, SQL_PARAM_INPUT, SQL_C_CHAR, SQL_TYPE_TIMESTAMP, 19, 0, timestamp_as_char, sizeof(timestamp_as_char), &char_len);
    bind(6, SQL_PARAM_INPUT, SQL_C_CHAR, SQL_GUID, 36, 0, guid_as_char, sizeof(guid_as_char), &char_len);

    auto [query, params] = execute();
    ASSERT_EQ(query,
        "select "
        "{odbc_positional_1:Int32}, "
        "{odbc_positional_2:Decimal(10, 2)}, "
        "{odbc_positional_3:Date32}, "
        "{odbc_positional_4:LowCardinality(String)}, "
        "{odbc_positional_5:DateTime64(9)}, "
        "{odbc_positional_6:UUID}");
    ASSERT_EQ(params.size(), 6);
    ASSERT_EQ(params["param_odbc_positional_1"], num_as_char);
    ASSERT_EQ(params["param_odbc_positional_2"], decimal_as_char);
    ASSERT_EQ(params["param_odbc_positional_3"], date_as_char);
    ASSERT_EQ(params["param_odbc_positional_4"], time_as_char);
    ASSERT_EQ(params["param_odbc_positional_5"], timestamp_as_char);
    ASSERT_EQ(params["param_odbc_positional_6"], guid_as_char);
}

TEST_F(StatementBindingTest, FromCIntegralTypes) {
    prepare("select ?, ?, ?, ?, ?");

    SQLINTEGER long_value = 12345;
    SQLSMALLINT short_value = 123;
    SQLLEN long_len = sizeof(long_value);
    SQLLEN short_len = sizeof(short_value);

    bind(1, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, &long_value, 0, &long_len);
    bind(2, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_SMALLINT, 0, 0, &long_value, 0, &long_len);
    bind(3, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_DECIMAL, 10, 0, &long_value, 0, &long_len);
    bind(4, SQL_PARAM_INPUT, SQL_C_SSHORT, SQL_SMALLINT, 0, 0, &short_value, 0, &short_len);
    bind(5, SQL_PARAM_INPUT, SQL_C_SSHORT, SQL_INTEGER, 0, 0, &short_value, 0, &short_len);

    auto [query, params] = execute();
    ASSERT_EQ(query,
        "select "
        "{odbc_positional_1:Nullable(Int32)}, "
        "{odbc_positional_2:Nullable(Int16)}, "
        "{odbc_positional_3:Nullable(Decimal(10, 0))}, "
        "{odbc_positional_4:Nullable(Int16)}, "
        "{odbc_positional_5:Nullable(Int32)}");
    ASSERT_EQ(params.size(), 5);
    ASSERT_EQ(params["param_odbc_positional_1"], std::to_string(long_value));
    ASSERT_EQ(params["param_odbc_positional_2"], std::to_string(long_value));
    ASSERT_EQ(params["param_odbc_positional_3"], std::to_string(long_value));
    ASSERT_EQ(params["param_odbc_positional_4"], std::to_string(short_value));
    ASSERT_EQ(params["param_odbc_positional_5"], std::to_string(short_value));
}

TEST_F(StatementBindingTest, FromCFloatTypes) {
    prepare("select ?, ?, ?, ?, ?, ?");

    float float_value = 123.45;
    double double_value = 123.45;
    SQLLEN float_len = sizeof(float_value);
    SQLLEN double_len = sizeof(double_value);

    bind(1, SQL_PARAM_INPUT, SQL_C_FLOAT, SQL_REAL, 0, 0, &float_value, 0, &float_len);
    bind(2, SQL_PARAM_INPUT, SQL_C_FLOAT, SQL_FLOAT, 0, 0, &float_value, 0, &float_len);
    bind(3, SQL_PARAM_INPUT, SQL_C_FLOAT, SQL_DECIMAL, 15, 10, &float_value, 0, &float_len);
    bind(4, SQL_PARAM_INPUT, SQL_C_DOUBLE, SQL_DOUBLE, 0, 0, &double_value, 0, &double_len);
    bind(5, SQL_PARAM_INPUT, SQL_C_DOUBLE, SQL_FLOAT, 0, 0, &double_value, 0, &double_len);
    bind(6, SQL_PARAM_INPUT, SQL_C_DOUBLE, SQL_DECIMAL, 15, 10, &double_value, 0, &double_len);

    auto [query, params] = execute();
    ASSERT_EQ(query,
        "select "
        "{odbc_positional_1:Nullable(Float32)}, "
        "{odbc_positional_2:Nullable(Float64)}, "
        "{odbc_positional_3:Nullable(Decimal(15, 10))}, "
        "{odbc_positional_4:Nullable(Float64)}, "
        "{odbc_positional_5:Nullable(Float64)}, "
        "{odbc_positional_6:Nullable(Decimal(15, 10))}");
    ASSERT_EQ(params.size(), 6);
    ASSERT_FLOAT_EQ(std::stof(params["param_odbc_positional_1"]), float_value);
    ASSERT_FLOAT_EQ(std::stof(params["param_odbc_positional_2"]), float_value);
    ASSERT_FLOAT_EQ(std::stof(params["param_odbc_positional_3"]), float_value);
    ASSERT_DOUBLE_EQ(std::stod(params["param_odbc_positional_4"]), double_value);
    ASSERT_DOUBLE_EQ(std::stod(params["param_odbc_positional_5"]), double_value);
    ASSERT_DOUBLE_EQ(std::stod(params["param_odbc_positional_6"]), double_value);
}

TEST_F(StatementBindingTest, FromCFloatTypesShortestRoundTrip) {
    prepare("select ?, ?, ?, ?, ?, ?, ?, ?");

    double double_values[] = {1e-7, 123.456789123, 1e20, 1e21, 42.0, -1.234e-6};
    float float_values[] = {1e-7f, 0.1f};
    SQLLEN double_len = sizeof(double);
    SQLLEN float_len = sizeof(float);

    bind(1, SQL_PARAM_INPUT, SQL_C_DOUBLE, SQL_DOUBLE, 0, 0, &double_values[0], 0, &double_len);
    bind(2, SQL_PARAM_INPUT, SQL_C_DOUBLE, SQL_DOUBLE, 0, 0, &double_values[1], 0, &double_len);
    bind(3, SQL_PARAM_INPUT, SQL_C_DOUBLE, SQL_DOUBLE, 0, 0, &double_values[2], 0, &double_len);
    bind(4, SQL_PARAM_INPUT, SQL_C_DOUBLE, SQL_DOUBLE, 0, 0, &double_values[3], 0, &double_len);
    bind(5, SQL_PARAM_INPUT, SQL_C_DOUBLE, SQL_INTEGER, 0, 0, &double_values[4], 0, &double_len);
    bind(6, SQL_PARAM_INPUT, SQL_C_DOUBLE, SQL_DECIMAL, 15, 10, &double_values[5], 0, &double_len);
    bind(7, SQL_PARAM_INPUT, SQL_C_FLOAT, SQL_REAL, 0, 0, &float_values[0], 0, &float_len);
    bind(8, SQL_PARAM_INPUT, SQL_C_FLOAT, SQL_DOUBLE, 0, 0, &float_values[1], 0, &float_len);

    auto [query, params] = execute();
    ASSERT_EQ(params.size(), 8);
    ASSERT_EQ(params["param_odbc_positional_1"], "1e-07");
    ASSERT_EQ(params["param_odbc_positional_2"], "123.456789123");
    ASSERT_EQ(params["param_odbc_positional_3"], "100000000000000000000");
    ASSERT_EQ(params["param_odbc_positional_4"], "1e+21");
    ASSERT_EQ(params["param_odbc_positional_5"], "42");
    ASSERT_EQ(params["param_odbc_positional_6"], "-0.000001234");
    ASSERT_EQ(params["param_odbc_positional_7"], "1e-07");
    ASSERT_EQ(params["param_odbc_positional_8"], "0.1");
}

TEST_F(StatementBindingTest, FromCDateTime) {
    prepare("select ?, ?, ?");
    SQL_DATE_STRUCT date_value = {2024, 2, 13};
    SQL_TIME_STRUCT time_value = {15, 30, 45};
    SQL_TIMESTAMP_STRUCT timestamp_value = {2024, 2, 13, 15, 30, 45, 123456789};
    SQLLEN date_len = sizeof(date_value);
    SQLLEN time_len = sizeof(time_value);
    SQLLEN timestamp_len = sizeof(timestamp_value);

    bind(1, SQL_PARAM_INPUT, SQL_C_TYPE_DATE, SQL_TYPE_DATE, 0, 0, &date_value, 0, &date_len);
    bind(2, SQL_PARAM_INPUT, SQL_C_TYPE_TIME, SQL_TYPE_TIME, 0, 0, &time_value, 0, &time_len);
    bind(3, SQL_PARAM_INPUT, SQL_C_TYPE_TIMESTAMP, SQL_TYPE_TIMESTAMP, 0, 0, &timestamp_value, 0, &timestamp_len);

    auto [query, params] = execute();
    ASSERT_EQ(query,
        "select "
        "{odbc_positional_1:Nullable(Date32)}, "
        "{odbc_positional_2:LowCardinality(String)}, "
        "{odbc_positional_3:Nullable(DateTime64(9))}");
    ASSERT_EQ(params.size(), 3);
    ASSERT_EQ(params["param_odbc_positional_1"], "2024-02-13");
    ASSERT_EQ(params["param_odbc_positional_2"], "15:30:45");
    ASSERT_EQ(params["param_odbc_positional_3"], "2024-02-13 15:30:45.123456789");
}

TEST_F(StatementBindingTest, FromCBit) {
    prepare("select ?, ?, ?");
    bool bit_true = 1;
    bool bit_false = 0;
    SQLLEN bit_len = sizeof(bit_true);

    bind(1, SQL_PARAM_INPUT, SQL_C_BIT, SQL_BIT, 0, 0, &bit_true, 0, &bit_len);
    bind(2, SQL_PARAM_INPUT, SQL_C_BIT, SQL_BIT, 0, 0, &bit_false, 0, &bit_len);
    bind(3, SQL_PARAM_INPUT, SQL_C_BIT, SQL_TINYINT, 0, 0, &bit_true, 0, &bit_len);

    auto [query, params] = execute();
    ASSERT_EQ(query,
        "select "
        "{odbc_positional_1:Nullable(UInt8)}, "
        "{odbc_positional_2:Nullable(UInt8)}, "
        "{odbc_positional_3:Nullable(Int8)}");
    ASSERT_EQ(params.size(), 3);
    ASSERT_EQ(params["param_odbc_positional_1"], "1");
    ASSERT_EQ(params["param_odbc_positional_2"], "0");
    ASSERT_EQ(params["param_odbc_positional_3"], "1");
}

TEST_F(StatementBindingTest, FromCBinary) {
    prepare("select ?, ?");
    unsigned char binary_value[] = {0x01, 0x02, 0x03, 0x04, 0x05};
    SQLLEN binary_len = sizeof(binary_value);

    bind(1, SQL_PARAM_INPUT, SQL_C_BINARY, SQL_BINARY, sizeof(binary_value), 0, binary_value, sizeof(binary_value), &binary_len);
    bind(2, SQL_PARAM_INPUT, SQL_C_BINARY, SQL_VARBINARY, sizeof(binary_value), 0, binary_value, sizeof(binary_value), &binary_len);

    auto [query, params] = execute();
    ASSERT_EQ(query,
        "select "
        "{odbc_positional_1:FixedString(5)}, "
        "{odbc_positional_2:LowCardinality(String)}");
    ASSERT_EQ(params.size(), 2);
    ASSERT_EQ(params["param_odbc_positional_1"], std::string(binary_value, binary_value + sizeof(binary_value)));
    ASSERT_EQ(params["param_odbc_positional_2"], std::string(binary_value, binary_value + sizeof(binary_value)));
}


TEST_F(StatementBindingTest, FromCGUID) {
    prepare("select ?, ?");
    SQLGUID guid_value = {0x12345678, 0x1234, 0x5678, {0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0}};
    SQLLEN guid_len = sizeof(guid_value);

    bind(1, SQL_PARAM_INPUT, SQL_C_GUID, SQL_GUID, 16, 0, &guid_value, 0, &guid_len);
    bind(2, SQL_PARAM_INPUT, SQL_C_GUID, SQL_CHAR, 36, 0, &guid_value, 0, &guid_len);

    auto [query, params] = execute();
    ASSERT_EQ(query,
        "select "
        "{odbc_positional_1:Nullable(UUID)}, "
        "{odbc_positional_2:String}");
    ASSERT_EQ(params.size(), 2);
    ASSERT_EQ(params["param_odbc_positional_1"], "12345678-1234-5678-1234-56789abcdef0");
    ASSERT_EQ(params["param_odbc_positional_2"], "12345678-1234-5678-1234-56789abcdef0");
}

TEST_F(StatementBindingTest, NullValueBinding) {
    prepare("select ?");
    SQLINTEGER null_value = 12345;
    SQLLEN null_ind = SQL_NULL_DATA;

    bind(1, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, &null_value, 0, &null_ind);

    auto [query, params] = execute();
    ASSERT_EQ(query, "select {odbc_positional_1:Nullable(Int32)}");
    ASSERT_EQ(params.size(), 1);
    ASSERT_EQ(params["param_odbc_positional_1"], "\\N");
}

TEST_F(StatementBindingTest, NullValueBindingWithoutBuffer) {
    prepare("select ?");
    SQLLEN null_ind = SQL_NULL_DATA;

    bind(1, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, nullptr, 0, &null_ind);

    auto [query, params] = execute();
    ASSERT_EQ(query, "select {odbc_positional_1:Nullable(Int32)}");
    ASSERT_EQ(params.size(), 1);
    ASSERT_EQ(params["param_odbc_positional_1"], "\\N");
}

TEST_F(StatementBindingTest, NullValueBindingForString) {
    prepare("select ?");
    char char_value[] = "Test String";
    SQLLEN null_ind = SQL_NULL_DATA;

    bind(1, SQL_PARAM_INPUT, SQL_C_CHAR, SQL_VARCHAR, 20, 0, char_value, sizeof(char_value), &null_ind);

    auto [query, params] = execute();
    ASSERT_EQ(query, "select {odbc_positional_1:LowCardinality(Nullable(String))}");
    ASSERT_EQ(params.size(), 1);
    ASSERT_EQ(params["param_odbc_positional_1"], "\\N");
}

TEST_F(StatementBindingTest, FunctionLocate) {
    prepare("select {fn locate(?, ?, ?)}");

    std::string param_1 = "needle";
    bind(1, SQL_PARAM_INPUT, SQL_C_CHAR, SQL_VARCHAR, 0, 0, param_1.data(), param_1.size(), NULL);

    std::string param_2 = "haystack";
    bind(2, SQL_PARAM_INPUT, SQL_C_CHAR, SQL_VARCHAR, 0, 0, param_2.data(), param_2.size(), NULL);

    int param_3 = 5;
    bind(3, SQL_PARAM_INPUT, SQL_C_LONG, SQL_INTEGER, 0, 0, &param_3, 0, NULL);

    auto [query, params] = execute();
    ASSERT_EQ(query,
        "select position( {odbc_positional_2:LowCardinality(String)},"
        "{odbc_positional_1:LowCardinality(String)},"
        "accurateCast( {odbc_positional_3:Nullable(Int32)},'UInt64'))");
    ASSERT_EQ(params.size(), 3);
    ASSERT_EQ(params["param_odbc_positional_1"], "needle");
    ASSERT_EQ(params["param_odbc_positional_2"], "haystack");
    ASSERT_EQ(params["param_odbc_positional_3"], "5");
}

// Each case: the query, the query that the driver sends, and the number of parameters. No parameter
// is bound, so the type of each one is Nullable(Nothing).
class StatementParameterMarkersTest
    : public StatementBindingTest
    , public ::testing::WithParamInterface<std::tuple<std::string, std::string, std::size_t>>
{
};

TEST_P(StatementParameterMarkersTest, Replace) {
    const auto & [query, expected_query, expected_count] = GetParam();
    prepare(query);

    SQLSMALLINT param_count = -1;
    ASSERT_TRUE(SQL_SUCCEEDED(impl::NumParams(&statement, &param_count)));
    EXPECT_EQ(param_count, static_cast<SQLSMALLINT>(expected_count));

    auto [final_query, params] = execute();
    EXPECT_EQ(final_query, expected_query);
    EXPECT_EQ(params.size(), expected_count);
}

#define P1 "{odbc_positional_1:Nullable(Nothing)}"
#define P2 "{odbc_positional_2:Nullable(Nothing)}"

INSTANTIATE_TEST_SUITE_P(QuotedTextAndComments, StatementParameterMarkersTest,
    ::testing::ValuesIn(std::initializer_list<std::tuple<std::string, std::string, std::size_t>>{
        { "SELECT count() FROM `t?q`", "SELECT count() FROM `t?q`", 0 },
        { "SELECT count() FROM `t@p`", "SELECT count() FROM `t@p`", 0 },
        { "INSERT INTO `t?q` (id) VALUES (?)", "INSERT INTO `t?q` (id) VALUES (" P1 ")", 1 },
        { R"(INSERT INTO s (v) VALUES ('Did he say "yes"?'))", R"(INSERT INTO s (v) VALUES ('Did he say "yes"?'))", 0 },
        { R"(SELECT concat('a"b', '?'))", R"(SELECT concat('a"b', '?'))", 0 },
        { R"(SELECT 1 AS "it's", ?)", R"(SELECT 1 AS "it's", )" P1, 1 },
        { "SELECT $$a?b$$", "SELECT $$a?b$$", 0 },
        { "SELECT $tag$a?b@c$tag$", "SELECT $tag$a?b@c$tag$", 0 },
        { "SELECT 1 -- what @ is this", "SELECT 1 -- what @ is this", 0 },
        { "SELECT ? -- what?\n, ?", "SELECT " P1 " -- what?\n, " P2, 2 },
        { "SELECT ? /* a ? */", "SELECT " P1 " /* a ? */", 1 },
        { "SELECT /* a /* ? */ ? */ ?", "SELECT /* a /* ? */ ? */ " P1, 1 },
        { "SELECT 1 # what?", "SELECT 1 # what?", 0 },
        { "SELECT 1 // what?", "SELECT 1 // what?", 0 },
        { "SELECT \xE2\x80\x98" "a?b\xE2\x80\x99", "SELECT \xE2\x80\x98" "a?b\xE2\x80\x99", 0 },
        { "SELECT 1 AS \xE2\x80\x9C" "a?b\xE2\x80\x9D", "SELECT 1 AS \xE2\x80\x9C" "a?b\xE2\x80\x9D", 0 },
        { "SELECT `a, ?", "SELECT `a, ?", 0 },
        { "SELECT 1 /* a, ?", "SELECT 1 /* a, ?", 0 },
        { "SELECT `a``?b`, `c\\`?d`, ?", "SELECT `a``?b`, `c\\`?d`, " P1, 1 },
        { "#!/usr/bin/clickhouse ?\nSELECT ?", "#!/usr/bin/clickhouse ?\nSELECT " P1, 1 },
        { "SELECT 1 # a?\n, ?", "SELECT 1 # a?\n, " P1, 1 },
        { "SELECT 1 // a?\n, ?", "SELECT 1 // a?\n, " P1, 1 },
        { "SELECT $tag$ a $$ ? @p $tag$, ?", "SELECT $tag$ a $$ ? @p $tag$, " P1, 1 },
        { "SELECT $$a?$$, ?, @p", "SELECT $$a?$$, " P1 ", {p:Nullable(Nothing)}", 2 },
        { "SELECT x'3F', b'00111111', ?", "SELECT x'3F', b'00111111', " P1, 1 },
    }));

INSTANTIATE_TEST_SUITE_P(Markers, StatementParameterMarkersTest,
    ::testing::ValuesIn(std::initializer_list<std::tuple<std::string, std::string, std::size_t>>{
        { "SELECT ?, ?", "SELECT " P1 ", " P2, 2 },
        { R"(SELECT 'a?b', "c?d", ?)", R"(SELECT 'a?b', "c?d", )" P1, 1 },
        { R"(SELECT 'it''s ?', 'it\'s ?', ?)", R"(SELECT 'it''s ?', 'it\'s ?', )" P1, 1 },
        { "SELECT @p, @q_1", "SELECT {p:Nullable(Nothing)}, {q_1:Nullable(Nothing)}", 2 },
        { R"(SELECT \?)", R"(SELECT \?)", 0 },
        { R"(SELECT \\?)", R"(SELECT \\)" P1, 1 },
        { "SELECT 'a?", "SELECT 'a?", 0 },
        // A character that the lexer does not know (here non-ASCII text) does not stop the scan.
        { "SELECT \xC3\xA9 ?", "SELECT \xC3\xA9 " P1, 1 },
        // A name ends at the first character that is not a letter, a digit or '_'.
        { "SELECT @a$b", "SELECT {a:Nullable(Nothing)}$b", 1 },
        // A backslash escapes one character: the second '@' of "@@" starts a marker.
        { R"(SELECT \@@p)", R"(SELECT \@{p:Nullable(Nothing)})", 1 },
        { R"(SELECT \@p)", R"(SELECT \@p)", 0 },
        // "@@name" is a global variable of the server, not a marker.
        { "SELECT @@version", "SELECT @@version", 0 },
        { "SELECT @@p", "SELECT @@p", 0 },
        { "SELECT @@ version, @@global.version, @@session.max_allowed_packet",
          "SELECT @@ version, @@global.version, @@session.max_allowed_packet", 0 },
        { "SELECT @@version, ?, @p", "SELECT @@version, " P1 ", {p:Nullable(Nothing)}", 2 },
        { R"(SELECT \\@@p)", R"(SELECT \\@@p)", 0 },
    }));

// The inline data of INSERT ... FORMAT <name> is not SQL: a ? or an @ in it is not a marker, and an
// escape sequence in it is not translated. FORMAT Values, VALUES and SELECT are SQL.
INSTANTIATE_TEST_SUITE_P(InsertFormatData, StatementParameterMarkersTest,
    ::testing::ValuesIn(std::initializer_list<std::tuple<std::string, std::string, std::size_t>>{
        { "INSERT INTO t FORMAT TSV\ntsv\tbob@t.example\n", "INSERT INTO t FORMAT TSV\ntsv\tbob@t.example\n", 0 },
        { "INSERT INTO t FORMAT CSV\ncsv,bob@t.example\n", "INSERT INTO t FORMAT CSV\ncsv,bob@t.example\n", 0 },
        { "INSERT INTO t FORMAT TSKV\nk=tskv\ts=bob@t.example\n", "INSERT INTO t FORMAT TSKV\nk=tskv\ts=bob@t.example\n", 0 },
        { "INSERT INTO t FORMAT TSV\ntsv_q\twho?\n", "INSERT INTO t FORMAT TSV\ntsv_q\twho?\n", 0 },
        { "INSERT INTO t FORMAT TSV\ntsv_lone_at\ta @ b\n", "INSERT INTO t FORMAT TSV\ntsv_lone_at\ta @ b\n", 0 },
        { "INSERT INTO t (k, s) FORMAT TSV\n1\t{d '2020-01-01'}\n2\t{fn UCASE(x)}\n3\t{}\n",
          "INSERT INTO t (k, s) FORMAT TSV\n1\t{d '2020-01-01'}\n2\t{fn UCASE(x)}\n3\t{}\n", 0 },
        { "INSERT INTO t (k, s) VALUES (?, @p)", "INSERT INTO t (k, s) VALUES (" P1 ", {p:Nullable(Nothing)})", 2 },
        { "INSERT INTO t FORMAT Values (?, {fn UCASE('x')})", "INSERT INTO t FORMAT Values (" P1 ", upperUTF8('x'))", 1 },
        { "INSERT INTO t SELECT ?, 'a@b'", "INSERT INTO t SELECT " P1 ", 'a@b'", 1 },
    }));

#undef P1
#undef P2

TEST_F(StatementBindingTest, AtSignWithoutName) {
    for (const std::string query : { "SELECT @ 1", "SELECT @", "SELECT @ + 1", "SELECT @123", "SELECT @1abc" }) {
        try {
            prepare(query);
            ADD_FAILURE() << "no exception for: " << query;
        }
        catch (const SqlException & ex) {
            EXPECT_EQ(ex.getSQLState(), "42000") << query;
        }
    }
}

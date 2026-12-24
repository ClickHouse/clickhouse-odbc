#include "driver/test/client_utils.h"
#include "driver/test/client_test_base.h"
#include "driver/test/result_set_reader.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <utility>
#include <vector>
#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include <Poco/Foundation.h>

class TypeInfoTest
    : public ClientTestBase
{
};

// Checks that each ClickHouse type is correctly mapped to a corresponding ODBC type
TEST_F(TypeInfoTest, ClickhouseToSQLTypeMapping)
{
    bool allow_suspicious_low_cardinality_types = false;
    auto is_suspicious_lct_readonly_res = singleStringQuery(
        "SELECT readonly FROM system.settings WHERE name = 'allow_suspicious_low_cardinality_types'");
    if (is_suspicious_lct_readonly_res.has_value() && *is_suspicious_lct_readonly_res == "0") {
        allow_suspicious_low_cardinality_types = true;
    }

    struct TypeMappingTestEntry
    {
        std::string type;
        std::string input;
        SQLSMALLINT sql_type;
        SQLULEN column_size;
        SQLSMALLINT column_scale;
    };

    constexpr SQLULEN max_string_size = 0xFFFFFF;

    std::vector<TypeMappingTestEntry> types = {
    //   type                 value          ODBC type     column size      column scale
        {"Bool",                "0",         SQL_BIT,             1,               0},
        {"Int8",                "0",         SQL_TINYINT,         4,               0},
        {"UInt8",               "0",         SQL_TINYINT,         3,               0},
        {"Int16",               "0",         SQL_SMALLINT,        6,               0},
        {"UInt16",              "0",         SQL_SMALLINT,        5,               0},
        {"Int32",               "0",         SQL_INTEGER,         11,              0},
        {"UInt32",              "0",         SQL_BIGINT,          10,              0},
        {"Int64",               "0",         SQL_BIGINT,          20,              0},
        {"UInt64",              "0",         SQL_BIGINT,          20,              0},
        {"Int128",              "0",         SQL_VARCHAR,         max_string_size, 0},
        {"UInt128",             "0",         SQL_VARCHAR,         max_string_size, 0},
        {"Int256",              "0",         SQL_VARCHAR,         max_string_size, 0},
        {"UInt256",             "0",         SQL_VARCHAR,         max_string_size, 0},
        {"Float32",             "0",         SQL_REAL,            24,              0},
        {"Float64",             "0",         SQL_DOUBLE,          53,              0},
        {"Decimal(5)",          "0",         SQL_DECIMAL,         5,               0},
        {"Decimal(9, 2)",       "0",         SQL_DECIMAL,         9,               2},
        {"Decimal32(5)",        "0",         SQL_DECIMAL,         9,               5},
        {"Decimal64(12)",       "0",         SQL_DECIMAL,         18,              12},
        {"Decimal128(24)",      "0",         SQL_DECIMAL,         38,              24},
        {"Decimal256(72)",      "0",         SQL_DECIMAL,         76,              72},
        {"String",              "''",        SQL_VARCHAR,         max_string_size, 0},
        {"FixedString(1)",      "'0'",       SQL_VARCHAR,         1,               0},
        {"Date",                "0",         SQL_TYPE_DATE,       10,              0},
        {"Date32",              "0",         SQL_TYPE_DATE,       10,              0},
        {"DateTime",            "0",         SQL_TYPE_TIMESTAMP,  19,              0},
        {"DateTime64",          "0",         SQL_TYPE_TIMESTAMP,  29,              3},
        {"UUID",                "'00000000-0000-0000-0000-000000000000'",
                                             SQL_GUID,            36,              0},
        {"IPv4",                "'0.0.0.0'", SQL_VARCHAR,         max_string_size, 0},
        {"IPv6",                "'::'",      SQL_VARCHAR,         max_string_size, 0},
        {"Array(Int32)",        "[1,2,3]",   SQL_VARCHAR,         max_string_size, 0},
        {"Tuple(Int32, Int32)", "(1,2)",     SQL_VARCHAR,         max_string_size, 0},
        {"LowCardinality(String)",
                                "'0'",       SQL_VARCHAR,         max_string_size, 0},
        {"Enum('hello' = 0, 'world' = 1)",
                                "'hello'",   SQL_VARCHAR,         max_string_size, 0},
    };

    if (allow_suspicious_low_cardinality_types) {
        types.push_back({"LowCardinality(Int32)", "0", SQL_INTEGER, 11, 0});
        types.push_back({"LowCardinality(DateTime)", "0", SQL_TYPE_TIMESTAMP, 19, 0});
    }

    std::unordered_map<std::string, TypeMappingTestEntry> expected_types{};
    std::stringstream query_stream;
    query_stream << "SELECT";
    for(const auto& entry : types) {
        auto type_escaped = Poco::replace(entry.type, "'", "\\'");
        expected_types.emplace(entry.type, entry);
        query_stream << " CAST(" + entry.input + ", '" + type_escaped + "') as `" + entry.type + "`,";
    }
    query_stream.seekp(-1, std::stringstream::cur) << " ";
    if (allow_suspicious_low_cardinality_types) {
        query_stream << "SETTINGS allow_suspicious_low_cardinality_types = 1";
    }

    auto query = fromUTF8<PTChar>(query_stream.str());

    ODBC_CALL_ON_STMT_THROW(hstmt, SQLPrepare(hstmt, ptcharCast(query.data()), SQL_NTS));
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecute(hstmt));

	SQLSMALLINT num_columns{};
	ODBC_CALL_ON_STMT_THROW(hstmt, SQLNumResultCols(hstmt, &num_columns));

    SQLSMALLINT name_length = 0;
    SQLSMALLINT data_type = 0;
    SQLULEN column_size = 0;
    SQLSMALLINT column_scale = 0;

    std::basic_string<PTChar> input_name(256, '\0');
    for (SQLSMALLINT column = 1; column <= num_columns; ++column) {
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLDescribeCol(
            hstmt,
            column,
            ptcharCast(input_name.data()),
            static_cast<SQLSMALLINT>(input_name.size()),
            &name_length,
            &data_type,
            &column_size,
            &column_scale,
            nullptr));
        std::string name(input_name.begin(), input_name.begin() + name_length);
        const auto& expected = expected_types.at(name);
        EXPECT_EQ(expected.sql_type, data_type) << "type: " << name;
        EXPECT_EQ(expected.column_size, column_size) << "type: " << name;
        EXPECT_EQ(expected.column_scale, column_scale) << "type: " << name;
    }
}

TEST_F(TypeInfoTest, SQLColAttributePrecisionAndScale)
{
    constexpr SQLULEN max_string_size = 0xFFFFFF;

    struct PrecisionScaleTestEntry
    {
        std::string type;
        std::string input;
        SQLLEN length;
        SQLLEN octet_length;
        SQLLEN precision;
        SQLLEN scale;
    };


    constexpr SQLULEN ms = max_string_size;
    std::vector<PrecisionScaleTestEntry> types = {
    //   type                  input   length   octet length  precision         scale
        {"Bool",                 "0",  1,       1,            1,              0},
        {"Int8",                 "0",  4,       1,            4,              0},
        {"UInt8",                "0",  3,       1,            3,              0},
        {"Int16",                "0",  6,       2,            6,              0},
        {"UInt16",               "0",  5,       2,            5,              0},
        {"Int32",                "0",  11,      4,            11,             0},
        {"UInt32",               "0",  10,      4,            10,             0},
        {"Int64",                "0",  20,      8,            20,             0},
        {"UInt64",               "0",  20,      8,            20,             0},
        {"Int128",               "0",  ms,      ms,           ms,             0},
        {"UInt128",              "0",  ms,      ms,           ms,             0},
        {"Int256",               "0",  ms,      ms,           ms,             0},
        {"UInt256",              "0",  ms,      ms,           ms,             0},
        {"Float32",              "0",  24,      4,            24,             0},
        {"Float64",              "0",  53,      8,            53,             0},
        {"Decimal(5)",           "0",  5,       5,            5,              0},
        {"Decimal(9, 2)",        "0",  9,       9,            9,              2},
        {"Decimal32(5)",         "0",  9,       9,            9,              5},
        {"Decimal64(12)",        "0",  18,      18,           18,             12},
        {"Decimal128(24)",       "0",  38,      38,           38,             24},
        {"Decimal256(72)",       "0",  76,      76,           76,             72},
        {"String",              "''",  ms,      ms,           ms,             0},
        {"FixedString(1)",     "'0'",  1,       1,            1,              0},
        {"Date",                 "0",  10,      6,            0,              0},
        {"Date32",               "0",  10,      6,            0,              0},
        {"DateTime",             "0",  19,      16,           0,              0},
        {"DateTime64",           "0",  29,      16,           3,              3},
        {"DateTime64(6)",        "0",  29,      16,           6,              6},
        {"IPv4",         "'0.0.0.0'",  ms,      ms,           ms,             0},
        {"IPv6",              "'::'",  ms,      ms,           ms,             0},
    };

    std::stringstream query_stream;
    query_stream << "SELECT";
    for (const auto& entry : types) {
        auto type_escaped = Poco::replace(entry.type, "'", "\\'");
        query_stream << " CAST(" + entry.input + ", '" + type_escaped + "') as `" + entry.type + "`,";
    }
    query_stream.seekp(-1, std::stringstream::cur) << " ";

    auto query = fromUTF8<PTChar>(query_stream.str());
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLPrepare(hstmt, ptcharCast(query.data()), SQL_NTS));
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecute(hstmt));

    SQLSMALLINT num_columns{};
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLNumResultCols(hstmt, &num_columns));
    ASSERT_EQ(types.size(), num_columns);

    for (SQLSMALLINT column = 1; column <= num_columns; ++column) {
        const auto& expected = types[column - 1];

        SQLLEN length = 0;
        SQLLEN octet_length = 0;
        SQLLEN precision = 0;
        SQLLEN scale = 0;
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLColAttribute(hstmt, column, SQL_DESC_OCTET_LENGTH, nullptr, 0, nullptr, &octet_length));
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLColAttribute(hstmt, column, SQL_DESC_LENGTH, nullptr, 0, nullptr, &length));
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLColAttribute(hstmt, column, SQL_DESC_PRECISION, nullptr, 0, nullptr, &precision));
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLColAttribute(hstmt, column, SQL_DESC_SCALE, nullptr, 0, nullptr, &scale));
        EXPECT_EQ(expected.length, length) << expected.type;
        EXPECT_EQ(expected.octet_length, octet_length) << expected.type;
        EXPECT_EQ(expected.precision, precision) << expected.type;
        EXPECT_EQ(expected.scale, scale) << expected.type;
    }
}

// Checks that the SQLGetTypeInfo function returns a dataset
// with column types as specified in the ODBC documentation.
TEST_F(TypeInfoTest, SQLGetTypeInfoMapping)
{
    struct SQLGetDataTypeInfoTestEntry
    {
        std::string_view column_name;
        SQLSMALLINT sql_type;
        SQLSMALLINT nullable;
    };

    // The types are taken from the SQLColumns documentation
    // https://learn.microsoft.com/en-us/sql/odbc/reference/syntax/sqlcolumns-function
    std::vector<SQLGetDataTypeInfoTestEntry> expected_columns = {
        {"TYPE_NAME", SQL_VARCHAR, false},
        {"DATA_TYPE", SQL_SMALLINT, false},
        {"COLUMN_SIZE", SQL_INTEGER, true},
        {"LITERAL_PREFIX", SQL_VARCHAR, true},
        {"LITERAL_SUFFIX", SQL_VARCHAR, true},
        {"CREATE_PARAMS", SQL_VARCHAR, true},
        {"NULLABLE", SQL_SMALLINT, false},
        {"CASE_SENSITIVE", SQL_SMALLINT, false},
        {"SEARCHABLE", SQL_SMALLINT, false},
        {"UNSIGNED_ATTRIBUTE", SQL_SMALLINT, true},
        {"FIXED_PREC_SCALE", SQL_SMALLINT, false},
        {"AUTO_UNIQUE_VALUE", SQL_SMALLINT, true},
        {"LOCAL_TYPE_NAME", SQL_VARCHAR, true},
        {"MINIMUM_SCALE", SQL_SMALLINT, true},
        {"MAXIMUM_SCALE", SQL_SMALLINT, true},
        {"SQL_DATA_TYPE", SQL_SMALLINT, false},
        {"SQL_DATETIME_SUB", SQL_SMALLINT, true},
        {"NUM_PREC_RADIX", SQL_INTEGER, true},
        {"INTERVAL_PRECISION", SQL_SMALLINT, true},
    };

    ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetTypeInfo(hstmt, SQL_ALL_TYPES));

    SQLSMALLINT num_columns{};
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLNumResultCols(hstmt, &num_columns));
    ASSERT_EQ(num_columns, static_cast<SQLSMALLINT>(expected_columns.size()));

    SQLSMALLINT name_length = 0;
    SQLSMALLINT data_type = 0;
    SQLSMALLINT nullable = 0;

    std::basic_string<PTChar> input_name(256, '\0');
    for (SQLSMALLINT column = 1; column <= num_columns; ++column) {
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLDescribeCol(
            hstmt,
            column,
            ptcharCast(input_name.data()),
            static_cast<SQLSMALLINT>(input_name.size()),
            &name_length,
            &data_type,
            nullptr,
            nullptr,
            &nullable));
        std::string name(input_name.begin(), input_name.begin() + name_length);
        ASSERT_EQ(name, expected_columns[column-1].column_name);
        ASSERT_EQ(data_type, expected_columns[column-1].sql_type) << "column " << name;
        ASSERT_EQ(nullable, expected_columns[column-1].nullable) << "column " << name;
    }
}

// Check that the SQLGetTypeInfo returns a dataset with the data as expected
TEST_F(TypeInfoTest, SQLGetTypeInfoResultSet)
{
    // The same type can appear more than once in the result if it declares different SQL types. For example `String`
    // represent both `SQL_VARCHAR` and `SQL_WVARCHAR`. Therefore we need a special type to uniquely represent each
    // entry in `SQLGetTypeInfo`.
    struct TypeInfoEntryKey{
        std::string ch_type;
        SQLSMALLINT sql_type;

        // This operator is needed to use this struct as a key in `std::map`
        bool operator<(const TypeInfoEntryKey & other) const
        {
            if (ch_type == other.ch_type)
                return sql_type < other.sql_type;
            return ch_type < other.ch_type;
        }
    };

    struct TypeInfoEntry{
        std::optional<SQLINTEGER> column_size;
        std::optional<std::string> literal_prefix;
        std::optional<std::string> literal_suffix;
        std::optional<std::string> create_params;
        std::optional<SQLINTEGER> unsigned_attribute;
        std::optional<SQLSMALLINT> minimum_scale;
        std::optional<SQLSMALLINT> maximum_scale;
        SQLSMALLINT sql_data_type;
        std::optional<SQLSMALLINT> sql_datetime_sub;
        std::optional<SQLINTEGER> num_prec_radix;
    };

    const auto na = std::nullopt;
    const int32_t max_size = 0xFFFFFF;

    const std::string pre_sc = "precision,scale";
    const std::string length = "length";
    const std::string scale = "scale";

    // clang-format off
    std::map<TypeInfoEntryKey, TypeInfoEntry> expected {

    //                  ODBC                            pre/suffix create  unsi-  min/max                 date
    //   type name      data type             size      params     params  gned   scale    sql data type  sub  radix
        {{"Nothing",    SQL_TYPE_NULL     }, {1,        na,  na,   na,     na,    na, na,  SQL_TYPE_NULL, na,  na,  }},
        {{"Bool",       SQL_BIT           }, {1,        na,  na,   na,     na,    na, na,  SQL_BIT,       na,  na,  }},
        {{"Int8",       SQL_TINYINT       }, {4,        na,  na,   na,     false, na, na,  SQL_TINYINT,   na,  10,  }},
        {{"UInt8",      SQL_TINYINT       }, {3,        na,  na,   na,     true,  na, na,  SQL_TINYINT,   na,  10,  }},
        {{"Int16",      SQL_SMALLINT      }, {6,        na,  na,   na,     false, na, na,  SQL_SMALLINT,  na,  10,  }},
        {{"UInt16",     SQL_SMALLINT      }, {5,        na,  na,   na,     true,  na, na,  SQL_SMALLINT,  na,  10,  }},
        {{"Int32",      SQL_INTEGER       }, {11,       na,  na,   na,     false, na, na,  SQL_INTEGER,   na,  10,  }},
        {{"UInt32",     SQL_BIGINT        }, {10,       na,  na,   na,     true,  na, na,  SQL_BIGINT,    na,  10,  }},
        {{"Int64",      SQL_BIGINT        }, {20,       na,  na,   na,     false, na, na,  SQL_BIGINT,    na,  10,  }},
        {{"UInt64",     SQL_BIGINT        }, {20,       na,  na,   na,     true,  na, na,  SQL_BIGINT,    na,  10,  }},
        {{"Float32",    SQL_REAL          }, {24,       na,  na,   na,     false, na, na,  SQL_REAL,      na,  2,   }},
        {{"Float64",    SQL_DOUBLE        }, {53,       na,  na,   na,     false, na, na,  SQL_DOUBLE,    na,  2,   }},
        {{"Decimal",    SQL_DECIMAL       }, {41,       na,  na,   pre_sc, false, 1,  76,  SQL_DECIMAL,   na,  10,  }},
        {{"String",     SQL_VARCHAR       }, {max_size, "'", "'",  na,     na,    na, na,  SQL_VARCHAR,   na,  na,  }},
        {{"String",     SQL_WVARCHAR      }, {max_size, "'", "'",  na,     na,    na, na,  SQL_VARCHAR,   na,  na,  }},
        {{"FixedString",SQL_VARCHAR       }, {max_size, "'", "'",  length, na,    na, na,  SQL_VARCHAR,   na,  na,  }},
        {{"Time",       SQL_TYPE_TIME     }, {8,        na,  na,   na,     na,    na, na,  SQL_DATE,      2,   na,  }},
        {{"Date",       SQL_TYPE_DATE     }, {10,       na,  na,   na,     na,    na, na,  SQL_DATE,      1,   na,  }},
        {{"Date32",     SQL_TYPE_DATE     }, {10,       na,  na,   na,     na,    na, na,  SQL_DATE,      1,   na,  }},
        {{"DateTime64", SQL_TYPE_TIMESTAMP}, {29,       na,  na,   scale,  na,    0,  9,   SQL_DATE,      3,   na,  }},
        {{"DateTime",   SQL_TYPE_TIMESTAMP}, {19,       na,  na,   na,     na,    na, na,  SQL_DATE,      3,   na,  }},
        {{"UUID",       SQL_GUID          }, {36,       na,  na,   na,     na,    na, na,  SQL_GUID,      na,  na,  }},
        {{"Array",      SQL_VARCHAR       }, {max_size, na,  na,   na,     na,    na, na,  SQL_VARCHAR,   na,  na,  }},
    };
    // clang-format on

    ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetTypeInfo(hstmt, SQL_ALL_TYPES));

    ResultSetReader reader{hstmt};

    std::set<TypeInfoEntryKey> received_types;
    while (reader.fetch())
    {
        auto ch_type = reader.getData<std::string>("TYPE_NAME").value();
        auto sql_type = reader.getData<SQLSMALLINT>("DATA_TYPE").value();
        SCOPED_TRACE(testing::Message() << "Failed for type " << ch_type);

        EXPECT_EQ(reader.getData<SQLINTEGER>("COLUMN_SIZE"), expected.at({ch_type, sql_type}).column_size);
        EXPECT_EQ(reader.getData<std::string>("LITERAL_PREFIX"), expected.at({ch_type, sql_type}).literal_prefix);
        EXPECT_EQ(reader.getData<std::string>("LITERAL_SUFFIX"), expected.at({ch_type, sql_type}).literal_suffix);
        EXPECT_EQ(reader.getData<std::string>("CREATE_PARAMS"), expected.at({ch_type, sql_type}).create_params);
        EXPECT_EQ(reader.getData<SQLSMALLINT>("NULLABLE"), SQL_NULLABLE);
        EXPECT_EQ(reader.getData<SQLSMALLINT>("CASE_SENSITIVE"), SQL_TRUE);
        EXPECT_EQ(reader.getData<SQLSMALLINT>("SEARCHABLE"), SQL_SEARCHABLE);
        EXPECT_EQ(reader.getData<SQLINTEGER>("UNSIGNED_ATTRIBUTE"),
                  expected.at({ch_type, sql_type}).unsigned_attribute);
        EXPECT_EQ(reader.getData<SQLINTEGER>("FIXED_PREC_SCALE"), SQL_FALSE);
        EXPECT_EQ(reader.getData<SQLINTEGER>("AUTO_UNIQUE_VALUE"), std::nullopt);
        EXPECT_EQ(reader.getData<std::string>("LOCAL_TYPE_NAME"), std::nullopt);
        EXPECT_EQ(reader.getData<SQLSMALLINT>("MINIMUM_SCALE"), expected.at({ch_type, sql_type}).minimum_scale);
        EXPECT_EQ(reader.getData<SQLSMALLINT>("MAXIMUM_SCALE"), expected.at({ch_type, sql_type}).maximum_scale);
        EXPECT_EQ(reader.getData<SQLSMALLINT>("SQL_DATA_TYPE"), expected.at({ch_type, sql_type}).sql_data_type);
        EXPECT_EQ(reader.getData<SQLSMALLINT>("SQL_DATETIME_SUB"), expected.at({ch_type, sql_type}).sql_datetime_sub);
        EXPECT_EQ(reader.getData<SQLINTEGER>("NUM_PREC_RADIX"), expected.at({ch_type, sql_type}).num_prec_radix);
        EXPECT_EQ(reader.getData<SQLINTEGER>("INTERVAL_PRECISION"), std::nullopt);
        received_types.insert({ch_type, sql_type});
    }

    for (const auto& [type, info] : expected) {
        EXPECT_TRUE(received_types.contains(type)) << type.ch_type << " is not in SQLGetTypeInfo result set";
    }
}

TEST_F(TypeInfoTest, SQLGetTypeInfoEmptyResult)
{
    // SQL_CHAR has no matching ClickHouse type. The result still has the 19 ODBC columns.
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetTypeInfo(hstmt, SQL_CHAR));
    SQLSMALLINT num_columns{};
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLNumResultCols(hstmt, &num_columns));
    EXPECT_EQ(num_columns, 19);
    EXPECT_EQ(SQLFetch(hstmt), SQL_NO_DATA);
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLFreeStmt(hstmt, SQL_CLOSE));
}

// Checks that SQLGetTypeInfo orders its rows by DATA_TYPE and then by how closely the type maps to that
// ODBC SQL data type, and that the order is the same every time. Applications such as Power BI use the first
// row of a DATA_TYPE: if it were FixedString or Array for SQL_VARCHAR, their casts would fail.
TEST_F(TypeInfoTest, SQLGetTypeInfoOrder)
{
    using Row = std::pair<std::string, SQLSMALLINT>;

    const auto get_type_info = [&](SQLSMALLINT type) {
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetTypeInfo(hstmt, type));
        ResultSetReader reader{hstmt};
        std::vector<Row> rows;
        while (reader.fetch())
            rows.emplace_back(reader.getData<std::string>("TYPE_NAME").value(),
                              reader.getData<SQLSMALLINT>("DATA_TYPE").value());
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLFreeStmt(hstmt, SQL_CLOSE));
        return rows;
    };

    // clang-format off
    const std::vector<Row> expected = {
        {"UUID",        SQL_GUID},
        {"String",      SQL_WVARCHAR},
        {"Bool",        SQL_BIT},
        {"Int8",        SQL_TINYINT},
        {"UInt8",       SQL_TINYINT},
        {"Int64",       SQL_BIGINT},
        {"UInt32",      SQL_BIGINT},
        {"UInt64",      SQL_BIGINT},
        {"Nothing",     SQL_TYPE_NULL},
        {"Decimal",     SQL_DECIMAL},
        {"Int32",       SQL_INTEGER},
        {"Int16",       SQL_SMALLINT},
        {"UInt16",      SQL_SMALLINT},
        {"Float32",     SQL_REAL},
        {"Float64",     SQL_DOUBLE},
        {"String",      SQL_VARCHAR},
        {"FixedString", SQL_VARCHAR},
        {"Array",       SQL_VARCHAR},
        {"Date32",      SQL_TYPE_DATE},
        {"Date",        SQL_TYPE_DATE},
        {"Time",        SQL_TYPE_TIME},
        {"DateTime64",  SQL_TYPE_TIMESTAMP},
        {"DateTime",    SQL_TYPE_TIMESTAMP},
    };
    // clang-format on

    // The server runs the branches of the query in parallel, so a wrong order shows only in some runs.
    for (int run = 0; run < 20; ++run) {
        SCOPED_TRACE(testing::Message() << "run " << run);
        ASSERT_EQ(get_type_info(SQL_ALL_TYPES), expected);

        const auto varchar = get_type_info(SQL_VARCHAR);
        ASSERT_FALSE(varchar.empty());
        ASSERT_EQ(varchar.front().first, "String");
    }
}

// Checks that the SQLColumns function returns a dataset
// with column types as specified in the ODBC documentation.
TEST_F(TypeInfoTest, SQLColumnTypeMapping)
{
    struct SQLGetDataTypeInfoTestEntry
    {
        std::string_view column_name;
        SQLSMALLINT sql_type;
        SQLSMALLINT nullable;
    };

    // The types are taken from the SQLColumns documentation
    // https://learn.microsoft.com/en-us/sql/odbc/reference/syntax/sqlcolumns-function
    std::vector<SQLGetDataTypeInfoTestEntry> expected_columns = {
        {"TABLE_CAT", SQL_VARCHAR, true},
        {"TABLE_SCHEM", SQL_VARCHAR, true},
        {"TABLE_NAME", SQL_VARCHAR, false},
        {"COLUMN_NAME", SQL_VARCHAR, false},
        {"DATA_TYPE", SQL_SMALLINT, false},
        {"TYPE_NAME", SQL_VARCHAR, false},
        {"COLUMN_SIZE", SQL_INTEGER, true},
        {"BUFFER_LENGTH", SQL_INTEGER, true},
        {"DECIMAL_DIGITS", SQL_SMALLINT, true},
        {"NUM_PREC_RADIX", SQL_SMALLINT, true},
        {"NULLABLE", SQL_SMALLINT, false},
        {"REMARKS", SQL_VARCHAR, true},
        {"COLUMN_DEF", SQL_VARCHAR, true},
        {"SQL_DATA_TYPE", SQL_SMALLINT, false},
        {"SQL_DATETIME_SUB", SQL_SMALLINT, true},
        {"CHAR_OCTET_LENGTH", SQL_INTEGER, true},
        {"ORDINAL_POSITION", SQL_INTEGER, false},
        {"IS_NULLABLE", SQL_VARCHAR, true},
    };

    auto catalog_name = fromUTF8<PTChar>("system");
    auto table_name = fromUTF8<PTChar>("databases");

    ODBC_CALL_ON_STMT_THROW(hstmt, SQLColumns(
        hstmt,
        ptcharCast(catalog_name.data()), catalog_name.size(),
        (SQLTCHAR*)"", 0,
        ptcharCast(table_name.data()), table_name.size(),
        nullptr, 0));

    SQLSMALLINT num_columns{};
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLNumResultCols(hstmt, &num_columns));

    SQLSMALLINT name_length = 0;
    SQLSMALLINT data_type = 0;
    SQLSMALLINT nullable = 0;

    std::basic_string<PTChar> input_name(256, '\0');
    for (SQLSMALLINT column = 1; column <= num_columns; ++column) {
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLDescribeCol(
            hstmt,
            column,
            ptcharCast(input_name.data()),
            static_cast<SQLSMALLINT>(input_name.size()),
            &name_length,
            &data_type,
            nullptr,
            nullptr,
            &nullable));
        std::string name(input_name.begin(), input_name.begin() + name_length);
        ASSERT_EQ(name, expected_columns[column-1].column_name);
        ASSERT_EQ(data_type, expected_columns[column-1].sql_type) << "column " << name;
        ASSERT_EQ(nullable, expected_columns[column-1].nullable) << "column " << name;
    }
}

// Check that the SQLColumns returns a dataset with the data as expected for each type of the column
TEST_F(TypeInfoTest, AllTypesColumns)
{
    static std::string table_name = "all_types_columns";

    struct SQLColumnsEntry
    {
        SQLSMALLINT data_type;
        std::string type_name;
        std::optional<SQLINTEGER> column_size;
        std::optional<SQLINTEGER> buffer_length;
        std::optional<SQLSMALLINT> decimal_digits;
        std::optional<SQLSMALLINT> num_prec_radix;
        SQLSMALLINT nullable;
        SQLSMALLINT sql_data_type;
        std::optional<SQLSMALLINT> sql_datetime_sub;
        std::optional<SQLINTEGER> char_octet_length;
        SQLINTEGER ordinal_position{};
    };

    const int32_t msz = 0xFFFFFF;
    auto na = std::nullopt;
    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // clang-format off
    std::map<std::string, SQLColumnsEntry> expected {
    //                                                    col  buf  dec                               date oct
    // CH type name     ODBC type          type           size len  dig   radix  null   SQL type      sub  len
    {"Int8",           {SQL_TINYINT,       "Int8",        4,   0,   na,   10,    false, SQL_TINYINT,  na,  1   }},
    {"UInt8",          {SQL_TINYINT,       "UInt8",       3,   0,   na,   10,    false, SQL_TINYINT,  na,  1   }},
    {"Int16",          {SQL_SMALLINT,      "Int16",       6,   0,   na,   10,    false, SQL_SMALLINT, na,  2   }},
    {"UInt16",         {SQL_SMALLINT,      "UInt16",      5,   0,   na,   10,    false, SQL_SMALLINT, na,  2   }},
    {"Int32",          {SQL_INTEGER,       "Int32",       11,  0,   na,   10,    false, SQL_INTEGER,  na,  4   }},
    {"UInt32",         {SQL_BIGINT,        "UInt32",      10,  0,   na,   10,    false, SQL_BIGINT,   na,  4   }},
    {"Int64",          {SQL_BIGINT,        "Int64",       20,  0,   na,   10,    false, SQL_BIGINT,   na,  8   }},
    {"UInt64",         {SQL_BIGINT,        "UInt64",      20,  0,   na,   10,    false, SQL_BIGINT,   na,  8   }},
    {"Float32",        {SQL_REAL,          "Float32",     24,  0,   na,   2,     false, SQL_REAL,     na,  4   }},
    {"Float64",        {SQL_DOUBLE,        "Float64",     53,  0,   na,   2,     false, SQL_DOUBLE,   na,  8   }},
    {"Decimal",        {SQL_DECIMAL,       "Decimal",     10,  0,   0,    10,    false, SQL_DECIMAL,  na,  32  }},
    {"Decimal(2)",     {SQL_DECIMAL,       "Decimal",     2,   0,   0,    10,    false, SQL_DECIMAL,  na,  32  }},
    {"Decimal(12,5)",  {SQL_DECIMAL,       "Decimal",     12,  0,   5,    10,    false, SQL_DECIMAL,  na,  32  }},
    {"String",         {SQL_VARCHAR,       "String",      msz, 0,   na,   na,    false, SQL_VARCHAR,  na,  msz }},
    {"FixedString(42)",{SQL_VARCHAR,       "FixedString", 42,  0,   na,   na,    false, SQL_VARCHAR,  na,  msz }},
    {"Time",           {SQL_TYPE_TIME,     "Time",        8,   0,   na,   na,    false, SQL_DATE,     2,   6   }},
    {"Date",           {SQL_TYPE_DATE,     "Date",        10,  0,   na,   na,    false, SQL_DATE,     1,   6   }},
    {"Date32",         {SQL_TYPE_DATE,     "Date32",      10,  0,   na,   na,    false, SQL_DATE,     1,   6   }},
    {"DateTime",       {SQL_TYPE_TIMESTAMP,"DateTime",    19,  0,   0,    na,    false, SQL_DATE,     3,   16  }},
    {"DateTime64",     {SQL_TYPE_TIMESTAMP,"DateTime64",  29,  0,   3,    na,    false, SQL_DATE,     3,   16  }},
    {"DateTime64(9)",  {SQL_TYPE_TIMESTAMP,"DateTime64",  29,  0,   9,    na,    false, SQL_DATE,     3,   16  }},
    {"UUID",           {SQL_GUID,          "UUID",        36,  0,   na,   na,    false, SQL_GUID,     na,  16  }},
    {"Bool",           {SQL_BIT,           "Bool",        1,   0,   na,   na,    false, SQL_BIT,      na,  1   }},
    };
    // clang-format on

    auto expected_copy = expected;
    // Add nullable for each type
    for (auto [type, value] : expected_copy) {
        value.nullable = true;
        expected.insert({"Nullable(" + type + ")", value});
    }

    // Types that cannot be nullable or require special treatment
    // clang-format off
    expected.insert({
    //                                    col  buf  dec                               date oct
    //  ODBC type          type           size len  dig   radix  null   SQL type      sub  len
    {"Array(UInt8)",   {
        SQL_VARCHAR,       "String",      msz, 0,   na,   na,    false, SQL_VARCHAR,  na,  msz }},
    {"LowCardinality(String)", {
        SQL_VARCHAR,       "String",      msz, 0,   na,   na,    false, SQL_VARCHAR,  na,  msz }},
    // TODO(slabko): Low cardinality nullable types do not detect nullability correctly
    // Notice `null` is set to `false` here, but must be `true`
    {"LowCardinality(Nullable(String))", {
        SQL_VARCHAR,       "String",      msz, 0,   na,   na,    false,  SQL_VARCHAR,  na,  msz }},
    });
    // clang-format on

    auto database_name = *singleStringQuery("SELECT currentDatabase()");

    size_t pos = 1;
    std::stringstream query_stream;
    query_stream << "create or replace table " << database_name << "." << table_name << "(\n";
    for (auto& [type, entry] : expected) {
        query_stream << " `" << type << "` " << type << ",\n";
        entry.ordinal_position = pos++;
    }

    query_stream.seekp(-1, std::stringstream::cur) << " ";
    query_stream << ") engine MergeTree order by Int8 settings enable_time_time64_type = 1";

    auto query = fromUTF8<PTChar>(query_stream.str());
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS));
    auto database = fromUTF8<PTChar>(database_name);
    auto table = fromUTF8<PTChar>(table_name);
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLColumns(
        hstmt,
        ptcharCast(database.data()), database.size(),
        (SQLTCHAR*)"", 0,
        ptcharCast(table.data()), table.size(),
        nullptr, 0));

    ResultSetReader reader{hstmt};

    std::set<std::string> received_columns;
    while (reader.fetch())
    {
        std::string column = reader.getData<std::string>("COLUMN_NAME").value();
        SCOPED_TRACE(testing::Message() << "Failed for column " << column);

        EXPECT_EQ(reader.getData<std::string>("TABLE_CAT"), database_name);
        EXPECT_EQ(reader.getData<std::string>("TABLE_SCHEM"), "");
        EXPECT_EQ(reader.getData<std::string>("TABLE_NAME"), table_name);
        EXPECT_EQ(reader.getData<SQLSMALLINT>("DATA_TYPE"), expected.at(column).data_type);
        EXPECT_EQ(reader.getData<std::string>("TYPE_NAME"), expected.at(column).type_name);
        EXPECT_EQ(reader.getData<SQLINTEGER>("COLUMN_SIZE"), expected.at(column).column_size);
        EXPECT_EQ(reader.getData<SQLINTEGER>("BUFFER_LENGTH"), expected.at(column).buffer_length);
        EXPECT_EQ(reader.getData<SQLSMALLINT>("DECIMAL_DIGITS"), expected.at(column).decimal_digits);
        EXPECT_EQ(reader.getData<SQLSMALLINT>("NUM_PREC_RADIX"), expected.at(column).num_prec_radix);
        EXPECT_EQ(reader.getData<SQLSMALLINT>("NULLABLE"), expected.at(column).nullable ? SQL_NULLABLE : SQL_NO_NULLS);
        EXPECT_EQ(reader.getData<std::string>("REMARKS"), na);
        EXPECT_EQ(reader.getData<std::string>("COLUMN_DEF"), na);
        EXPECT_EQ(reader.getData<SQLSMALLINT>("SQL_DATA_TYPE"), expected.at(column).sql_data_type);
        EXPECT_EQ(reader.getData<SQLSMALLINT>("SQL_DATETIME_SUB"), expected.at(column).sql_datetime_sub);
        EXPECT_EQ(reader.getData<SQLINTEGER>("CHAR_OCTET_LENGTH"), expected.at(column).char_octet_length);
        EXPECT_EQ(reader.getData<SQLINTEGER>("ORDINAL_POSITION"), expected.at(column).ordinal_position);
        EXPECT_EQ(reader.getData<std::string>("IS_NULLABLE"), expected.at(column).nullable ? "YES" : "NO");
        received_columns.insert(column);
    }

    for (const auto& [column, info] : expected) {
        EXPECT_TRUE(received_columns.contains(column)) << column << " is not in SQLColumns result set";
    }
}

// Inserts DateTime and DateTime64 values into a table and checks that
// it can filter by these values and the resulting values are exactly
// the same as the inserted values
TEST_F(TypeInfoTest, TimestampTypes)
{
    static std::string table_name = "datetime_test";
    SQL_TIMESTAMP_STRUCT datetime   {2025, 4, 15, 14, 45, 40, 0};
    SQL_TIMESTAMP_STRUCT datetime64 {2025, 4, 15, 14, 45, 40, 123456789};
    SQL_TIME_STRUCT time       {14, 45, 40};
    // SQL_TIMESTAMP_STRUCT time64     {1900, 1, 1,  14, 45, 40, 123456789};

    std::stringstream create_table_query_stream;
    create_table_query_stream
        << "CREATE OR REPLACE TABLE " << table_name << " ("
        << "    dt DateTime, "
        << "    dt64 DateTime64(9), "
        << "    t Time) "
        // << "    t64 Time64(9)) "
        << "ENGINE MergeTree "
        << "ORDER BY dt "
        << "SETTINGS enable_time_time64_type = 1";
    auto create_table_query = fromUTF8<PTChar>(create_table_query_stream.str());
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(create_table_query.data()), SQL_NTS));

    auto insert_query = fromUTF8<PTChar>("INSERT INTO " + table_name + " VALUES (?, ?, ?)");
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLPrepare(hstmt, ptcharCast(insert_query.data()), SQL_NTS));
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLBindParameter(
        hstmt, 1, SQL_PARAM_INPUT, SQL_C_TYPE_TIMESTAMP, SQL_TYPE_TIMESTAMP, 19, 0, &datetime, sizeof(datetime), nullptr));
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLBindParameter(
        hstmt, 2, SQL_PARAM_INPUT, SQL_C_TYPE_TIMESTAMP, SQL_TYPE_TIMESTAMP, 29, 9, &datetime64, sizeof(datetime64), nullptr));
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLBindParameter(
        hstmt, 3, SQL_PARAM_INPUT, SQL_C_TYPE_TIME, SQL_TYPE_TIME, 19, 0, &time, sizeof(time), nullptr));
    // ODBC_CALL_ON_STMT_THROW(hstmt, SQLBindParameter(
    //    hstmt, 4, SQL_PARAM_INPUT, SQL_C_TYPE_TIMESTAMP, SQL_TYPE_TIMESTAMP, 29, 9, &time64, sizeof(time64), nullptr));
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecute(hstmt));

    auto select_query = fromUTF8<PTChar>(
        "SELECT * FROM " + table_name + " WHERE dt = ? AND dt64 = ? AND t = ?");
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLPrepare(hstmt, ptcharCast(select_query.data()), SQL_NTS));
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLBindParameter(
        hstmt, 1, SQL_PARAM_INPUT, SQL_C_TYPE_TIMESTAMP, SQL_TYPE_TIMESTAMP, 19, 0, &datetime, sizeof(datetime), nullptr));
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLBindParameter(
        hstmt, 2, SQL_PARAM_INPUT, SQL_C_TYPE_TIMESTAMP, SQL_TYPE_TIMESTAMP, 29, 9, &datetime64, sizeof(datetime64), nullptr));
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLBindParameter(
        hstmt, 3, SQL_PARAM_INPUT, SQL_C_TYPE_TIME, SQL_TYPE_TIME, 19, 0, &time, sizeof(time), nullptr));

    // Insertion into Time columns using a timestamp works perfectly fine, but it does not seem to work for filtering
    // in ClickHouse. Other databases (MySQL, PostgreSQL) seem to work just fine. For example, this query works in other
    // databases, even when event_time is of type Time.
    // select * from schedule where event_time = '1900-01-01 09:30:00'
    // The following lines breaks this test because, compared to the previous example with column `t`, the `t64` column
    // requires fractional seconds, which SQL_TYPE_TIME does not support. Additionally, due to the bug described above,
    // binding SQL_TIMESTAMP_STRUCT is not possible.
    //
    // ODBC_CALL_ON_STMT_THROW(hstmt, SQLBindParameter(
    //    hstmt, 4, SQL_PARAM_INPUT, SQL_C_TYPE_TIMESTAMP, SQL_TYPE_TIMESTAMP, 29, 9, &time64, sizeof(time64), nullptr));
    // Additional Note: This is fixed in https://github.com/ClickHouse/ClickHouse/pull/99267, when it is completely rolled
    // out on the ext environment, the commented parts of the test can be enabled back.

    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecute(hstmt));

    ResultSetReader reader{hstmt};
    ASSERT_TRUE(reader.fetch());
    EXPECT_TRUE(compareOptionalSqlTimeStamps(reader.getData<SQL_TIMESTAMP_STRUCT>("dt"), datetime));
    EXPECT_TRUE(compareOptionalSqlTimeStamps(reader.getData<SQL_TIMESTAMP_STRUCT>("dt64"), datetime64));
    EXPECT_TRUE(compareOptionalSqlTimeStamps(reader.getData<SQL_TIME_STRUCT>("t"), time));
    // EXPECT_TRUE(compareOptionalSqlTimeStamps(reader.getData<SQL_TIMESTAMP_STRUCT>("t64"), time64));
}

// Checks the order of the rows of SQLGetTypeInfo. ODBC orders them "by DATA_TYPE and then by how closely the data type
// maps to the corresponding ODBC SQL data type", and applications such as Power BI use the first type of a DATA_TYPE,
// for example in CAST. The type info query is a UNION ALL with one branch for each type. From 26.5, the server merges the
// branches in a random order when they are more than the stream limit of the UNION. The limit is the smaller of
// max_streams_for_union_step (0 by default) and max_threads * max_streams_for_union_step_to_max_threads_ratio (the ratio
// is 8 by default), and 0 is no limit. So on a single server, these tests run their queries with max_threads = 1 and the
// ratio 8. On a cluster, they run with the settings of the server.
class TypeInfoOrderTest
    : public ClientTestBase
{
public:
    TypeInfoOrderTest()
        : ClientTestBase(/*skip_connect = */true)
    {
    }

protected:
    struct Row
    {
        std::string type_name;
        SQLSMALLINT data_type{};
        std::vector<std::optional<std::string>> values; // all the columns of the row, as text

        bool operator==(const Row &) const = default;

        friend void PrintTo(const Row & row, std::ostream * os)
        {
            *os << row.type_name << " (" << row.data_type << ")";
        }
    };

    void SetUp() override
    {
        ClientTestBase::SetUp();

        const auto dsn = "DSN=" + TestEnvironment::getInstance().getDSN();
        connect(dsn);

        // On a cluster, such as ClickHouse Cloud, a query of a session can run on another replica, which does not have the
        // settings of the session. So on a cluster, the tests run with the settings of the server.
        if (std::stoi(*singleStringQuery("SELECT count() FROM system.clusters WHERE cluster = 'default'")) > 1)
            return;

        // The session keeps the settings for the queries of SQLGetTypeInfo.
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLFreeHandle(SQL_HANDLE_STMT, hstmt));
        hstmt = nullptr;
        ODBC_CALL_ON_DBC_THROW(hdbc, SQLDisconnect(hdbc));
        connect(dsn + ";AutoSessionId=on");

        execute("SET max_threads = 1");
        // A server before 26.5 does not have the setting, and keeps the order of the branches.
        if (singleStringQuery("SELECT count() FROM system.settings WHERE name = 'max_streams_for_union_step_to_max_threads_ratio'") != "1")
            return;
        execute("SET max_streams_for_union_step_to_max_threads_ratio = 8");

        // A setting in the URL of the DSN replaces the setting of the session, so check the limits that the queries get.
        // A limit of 0 is no limit.
        const auto setting = [&](const std::string & name) {
            return std::stod(singleStringQuery("SELECT toFloat64(getSetting('" + name + "'))").value());
        };
        const auto threads_limit = setting("max_threads") * setting("max_streams_for_union_step_to_max_threads_ratio");
        const auto step_limit = setting("max_streams_for_union_step");
        const auto branches = static_cast<double>(getTypeInfo(SQL_ALL_TYPES).size());
        ASSERT_TRUE((threads_limit > 0 && threads_limit < branches) || (step_limit > 0 && step_limit < branches))
            << "The settings let the server keep the order of the " << branches << " branches of the type info query: "
            << "max_threads * max_streams_for_union_step_to_max_threads_ratio = " << threads_limit
            << ", max_streams_for_union_step = " << step_limit;
    }

    void execute(const std::string & query)
    {
        auto encoded = fromUTF8<PTChar>(query);
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(encoded.data()), SQL_NTS));
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLFreeStmt(hstmt, SQL_CLOSE));
    }

    std::vector<Row> getTypeInfo(SQLSMALLINT data_type)
    {
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetTypeInfo(hstmt, data_type));
        SQLSMALLINT num_columns{};
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLNumResultCols(hstmt, &num_columns));

        std::vector<Row> rows;
        while (true) {
            const auto rc = SQLFetch(hstmt);
            if (rc == SQL_NO_DATA)
                break;
            ODBC_CALL_ON_STMT_THROW(hstmt, rc);

            Row row;
            for (SQLSMALLINT column = 1; column <= num_columns; ++column) {
                std::basic_string<PTChar> value(1024, '\0');
                SQLLEN indicator = 0;
                ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetData(hstmt, column, getCTypeFor<SQLTCHAR*>(), value.data(),
                    static_cast<SQLLEN>(value.size() * sizeof(PTChar)), &indicator));
                if (indicator == SQL_NULL_DATA) {
                    row.values.emplace_back(std::nullopt);
                } else {
                    value.resize(indicator / sizeof(PTChar));
                    row.values.emplace_back(toUTF8(value));
                }
            }
            row.type_name = row.values.at(0).value();
            row.data_type = static_cast<SQLSMALLINT>(std::stoi(row.values.at(1).value()));
            rows.push_back(std::move(row));
        }
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLFreeStmt(hstmt, SQL_CLOSE));
        return rows;
    }
};

// Each call returns the same rows in the same order, sorted by DATA_TYPE.
TEST_F(TypeInfoOrderTest, SameOrderInEachCall)
{
    const auto first = getTypeInfo(SQL_ALL_TYPES);
    ASSERT_FALSE(first.empty());
    EXPECT_TRUE(std::is_sorted(first.begin(), first.end(), [](const Row & a, const Row & b) {
        return a.data_type < b.data_type;
    })) << testing::PrintToString(first);

    // A wrong order shows only in some calls.
    for (int call = 1; call < 20; ++call) {
        SCOPED_TRACE(testing::Message() << "call " << call);
        ASSERT_EQ(getTypeInfo(SQL_ALL_TYPES), first);
    }
}

// SQLGetTypeInfo for one DATA_TYPE returns the rows of that DATA_TYPE in SQL_ALL_TYPES, with the same values and in the
// same order.
TEST_F(TypeInfoOrderTest, OneDataTypeMatchesAllTypes)
{
    std::map<SQLSMALLINT, std::vector<Row>> rows_per_data_type;
    for (const auto & row : getTypeInfo(SQL_ALL_TYPES))
        rows_per_data_type[row.data_type].push_back(row);
    ASSERT_FALSE(rows_per_data_type.empty());

    for (const auto & [data_type, rows] : rows_per_data_type) {
        // SQL_TYPE_NULL has the value of SQL_ALL_TYPES, so it cannot be asked for alone.
        if (data_type == SQL_ALL_TYPES)
            continue;
        SCOPED_TRACE(testing::Message() << "DATA_TYPE " << data_type);
        EXPECT_EQ(getTypeInfo(data_type), rows);
    }
}

// The first type of a DATA_TYPE is the one that maps most closely to the ODBC SQL data type, so a value of that SQL
// data type keeps its exact value in a cast to it: for example the fraction of a second of SQL_TYPE_TIMESTAMP.
TEST_F(TypeInfoOrderTest, FirstTypeKeepsValue)
{
    struct Case
    {
        SQLSMALLINT data_type;
        std::string value;    // a ClickHouse expression
        std::string expected; // the value as text
    };

    // clang-format off
    const std::vector<Case> cases = {
        {SQL_VARCHAR,        "'abc'",                                      "abc"},
        {SQL_TINYINT,        "toInt8(-128)",                               "-128"},
        {SQL_SMALLINT,       "toInt16(-32768)",                            "-32768"},
        {SQL_BIGINT,         "toInt64('-9223372036854775808')",            "-9223372036854775808"},
        {SQL_TYPE_DATE,      "toDate32('1965-04-03')",                     "1965-04-03"},
        {SQL_TYPE_TIMESTAMP, "toDateTime64('2020-03-25 12:11:22.125', 3)", "2020-03-25 12:11:22.125"},
    };
    // clang-format on

    // Applications such as Power BI take the first type of each DATA_TYPE from SQL_ALL_TYPES.
    std::map<SQLSMALLINT, std::string> first_types;
    std::map<SQLSMALLINT, int> types_per_data_type;
    for (const auto & row : getTypeInfo(SQL_ALL_TYPES)) {
        first_types.try_emplace(row.data_type, row.type_name);
        ++types_per_data_type[row.data_type];
    }

    // Each DATA_TYPE with more than one type needs a case.
    for (const auto & [data_type, count] : types_per_data_type) {
        if (count > 1) {
            EXPECT_TRUE(std::any_of(cases.begin(), cases.end(), [&](const Case & c) { return c.data_type == data_type; }))
                << "no case for DATA_TYPE " << data_type << ", which has " << count << " types";
        }
    }

    for (const auto & c : cases) {
        ASSERT_TRUE(first_types.contains(c.data_type)) << "DATA_TYPE " << c.data_type;
        const auto & type_name = first_types.at(c.data_type);
        SCOPED_TRACE(testing::Message() << "DATA_TYPE " << c.data_type << ", first type " << type_name);
        try {
            EXPECT_EQ(singleStringQuery("SELECT toString(CAST(" + c.value + " AS " + type_name + "))"), c.expected);
        }
        catch (const std::exception & e) {
            ADD_FAILURE() << e.what();
        }
    }
}

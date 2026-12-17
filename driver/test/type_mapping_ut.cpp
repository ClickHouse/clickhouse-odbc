#include "driver/result_set.h"
#include "driver/utils/type_info.h"
#include "driver/utils/type_parser.h"

#include <gtest/gtest.h>

#include <cctype>
#include <map>
#include <optional>
#include <ostream>
#include <stdexcept>
#include <string>
#include <vector>

// The mapping of ClickHouse type names, as the server sends them in the header of a result, to the column
// information of the driver and to ODBC SQL types.

namespace {

ColumnInfo columnInfoFor(const std::string & type_name, const std::string & default_timezone = "Europe/Berlin") {
    TypeAst ast;
    TypeParser parser{type_name};
    if (!parser.parse(&ast))
        throw std::runtime_error("Unable to parse '" + type_name + "'");

    ColumnInfo column_info;
    column_info.type = type_name;
    column_info.assignTypeInfo(ast, default_timezone);
    column_info.updateTypeInfo();
    return column_info;
}

struct ColumnInfoCase {
    std::string type_name;
    std::string data_source_type;   // ColumnInfo::type_without_parameters
    SQLSMALLINT sql_type;           // TypeInfo::data_type of data_source_type
    std::size_t precision;
    std::size_t scale;
    std::size_t fixed_size;
    bool nullable;
    std::string timezone;
    std::optional<std::int64_t> display_size;  // where the driver gives the ODBC "Display Size" of the type
};

inline void PrintTo(const ColumnInfoCase & param, std::ostream * os) {
    *os << param.type_name;
}

class ColumnInfoFromTypeName
    : public ::testing::TestWithParam<ColumnInfoCase>
{
};

TEST_P(ColumnInfoFromTypeName, Maps) {
    const auto & param = GetParam();
    const auto column_info = columnInfoFor(param.type_name);

    EXPECT_EQ(column_info.type_without_parameters, param.data_source_type);
    EXPECT_EQ(column_info.type_without_parameters_id, convertUnparametrizedTypeNameToTypeId(param.data_source_type));
    EXPECT_EQ(typeInfoFor(column_info.type_without_parameters).data_type, param.sql_type);
    EXPECT_EQ(column_info.precision, param.precision);
    EXPECT_EQ(column_info.scale, param.scale);
    EXPECT_EQ(column_info.fixed_size, param.fixed_size);
    EXPECT_EQ(column_info.is_nullable, param.nullable);
    EXPECT_EQ(column_info.timezone, param.timezone);
    if (param.display_size)
        EXPECT_EQ(column_info.display_size, *param.display_size);
}

// Precision and scale of the Decimal types: ClickHouse "Decimal" (Decimal32(S) is Decimal(9, S), Decimal64(S) is
// Decimal(18, S), Decimal128(S) is Decimal(38, S), and the server sends Decimal256(S) as Decimal(76, S)).
// Display size: ODBC "Display Size" (the length of the character form of the value). It is not checked for Float32,
// Float64, Decimal, DateTime64 with a precision below 9 and UInt32: there the driver gives the column size of the catalog.
// Time is not listed: a Time value can be beyond a time of day, which SQL_TYPE_TIME cannot hold (#643).
INSTANTIATE_TEST_SUITE_P(
    TypeMapping,
    ColumnInfoFromTypeName,
    ::testing::Values(
    //                 type name                     data source type  SQL type            prec scale fixed nullable time zone       display size
        ColumnInfoCase{"Bool",                       "Bool",           SQL_BIT,            0,   0,    0,    false,   "",              1},
        ColumnInfoCase{"UInt8",                      "UInt8",          SQL_TINYINT,        0,   0,    0,    false,   "",              3},
        ColumnInfoCase{"Int8",                       "Int8",           SQL_TINYINT,        0,   0,    0,    false,   "",              4},
        ColumnInfoCase{"UInt16",                     "UInt16",         SQL_SMALLINT,       0,   0,    0,    false,   "",              5},
        ColumnInfoCase{"Int16",                      "Int16",          SQL_SMALLINT,       0,   0,    0,    false,   "",              6},
        ColumnInfoCase{"UInt32",                     "UInt32",         SQL_BIGINT,         0,   0,    0,    false,   "",              std::nullopt},
        ColumnInfoCase{"Int32",                      "Int32",          SQL_INTEGER,        0,   0,    0,    false,   "",              11},
        ColumnInfoCase{"UInt64",                     "UInt64",         SQL_BIGINT,         0,   0,    0,    false,   "",              20},
        ColumnInfoCase{"Int64",                      "Int64",          SQL_BIGINT,         0,   0,    0,    false,   "",              20},
        ColumnInfoCase{"Nullable(Int64)",            "Int64",          SQL_BIGINT,         0,   0,    0,    true,    "",              20},
        ColumnInfoCase{"Float32",                    "Float32",        SQL_REAL,           0,   0,    0,    false,   "",              std::nullopt},
        ColumnInfoCase{"Float64",                    "Float64",        SQL_DOUBLE,         0,   0,    0,    false,   "",              std::nullopt},
        ColumnInfoCase{"Decimal(9, 2)",              "Decimal",        SQL_DECIMAL,        9,   2,    0,    false,   "",              std::nullopt},
        ColumnInfoCase{"Decimal(76, 20)",            "Decimal",        SQL_DECIMAL,        76,  20,   0,    false,   "",              std::nullopt},
        ColumnInfoCase{"Nullable(Decimal(18, 4))",   "Decimal",        SQL_DECIMAL,        18,  4,    0,    true,    "",              std::nullopt},
        ColumnInfoCase{"Decimal32(4)",               "Decimal32",      SQL_DECIMAL,        9,   4,    0,    false,   "",              std::nullopt},
        ColumnInfoCase{"Decimal64(4)",               "Decimal64",      SQL_DECIMAL,        18,  4,    0,    false,   "",              std::nullopt},
        ColumnInfoCase{"Decimal128(12)",             "Decimal128",     SQL_DECIMAL,        38,  12,   0,    false,   "",              std::nullopt},
        ColumnInfoCase{"String",                     "String",         SQL_VARCHAR,        0,   0,    0,    false,   "",              SQL_NO_TOTAL},
        ColumnInfoCase{"Nullable(String)",           "String",         SQL_VARCHAR,        0,   0,    0,    true,    "",              SQL_NO_TOTAL},
        ColumnInfoCase{"FixedString(3)",             "FixedString",    SQL_VARCHAR,        0,   0,    3,    false,   "",              3},
        ColumnInfoCase{"Nullable(FixedString(16))",  "FixedString",    SQL_VARCHAR,        0,   0,    16,   true,    "",              16},
        ColumnInfoCase{"UUID",                       "UUID",           SQL_GUID,           0,   0,    0,    false,   "",              36},
        ColumnInfoCase{"Date",                       "Date",           SQL_TYPE_DATE,      0,   0,    0,    false,   "",              10},
        ColumnInfoCase{"Date32",                     "Date32",         SQL_TYPE_DATE,      0,   0,    0,    false,   "",              10},
        ColumnInfoCase{"Nullable(Date32)",           "Date32",         SQL_TYPE_DATE,      0,   0,    0,    true,    "",              10},
        ColumnInfoCase{"DateTime",                   "DateTime",       SQL_TYPE_TIMESTAMP, 0,   0,    0,    false,   "Europe/Berlin", 19},
        ColumnInfoCase{"DateTime('Asia/Kathmandu')", "DateTime",       SQL_TYPE_TIMESTAMP, 0,   0,    0,    false,   "Asia/Kathmandu", 19},
        ColumnInfoCase{"Nullable(DateTime('UTC'))",  "DateTime",       SQL_TYPE_TIMESTAMP, 0,   0,    0,    true,    "UTC",           19},
        ColumnInfoCase{"DateTime64(0)",              "DateTime64",     SQL_TYPE_TIMESTAMP, 0,   0,    0,    false,   "Europe/Berlin", std::nullopt},
        ColumnInfoCase{"DateTime64(3)",              "DateTime64",     SQL_TYPE_TIMESTAMP, 3,   0,    0,    false,   "Europe/Berlin", std::nullopt},
        ColumnInfoCase{"DateTime64(9, 'UTC')",       "DateTime64",     SQL_TYPE_TIMESTAMP, 9,   0,    0,    false,   "UTC",           29},
        ColumnInfoCase{"Nullable(DateTime64(6, 'Asia/Kathmandu'))",
                                                     "DateTime64",     SQL_TYPE_TIMESTAMP, 6,   0,    0,    true,    "Asia/Kathmandu", std::nullopt},
        // Types with a structure that the driver does not map are read as String.
        ColumnInfoCase{"LowCardinality(String)",     "String",         SQL_VARCHAR,        0,   0,    0,    false,   "",              SQL_NO_TOTAL},
        ColumnInfoCase{"Array(Int32)",               "String",         SQL_VARCHAR,        0,   0,    0,    false,   "",              SQL_NO_TOTAL},
        ColumnInfoCase{"Array(Nullable(String))",    "String",         SQL_VARCHAR,        0,   0,    0,    false,   "",              SQL_NO_TOTAL},
        ColumnInfoCase{"Array(Array(UInt8))",        "String",         SQL_VARCHAR,        0,   0,    0,    false,   "",              SQL_NO_TOTAL},
        ColumnInfoCase{"Tuple(Int32, String)",       "String",         SQL_VARCHAR,        0,   0,    0,    false,   "",              SQL_NO_TOTAL}
    ),
    [] (const auto & param_info) {
        std::string name;
        for (const auto c : param_info.param.type_name)
            name += (std::isalnum(static_cast<unsigned char>(c)) ? c : '_');
        return name;
    }
);

TEST(ColumnInfoFromTypeName, RejectsInvalidParameters) {
    for (const auto * type_name : {
        "Decimal(9, 2, 1)",
        "Decimal32",
        "Decimal32(1, 2)",
        "Decimal64(1, 2)",
        "Decimal128(1, 2)",
        "DateTime64(3, 'UTC', 1)",
        "DateTime64(10)",
        "DateTime('UTC', 1)",
    }) {
        EXPECT_THROW(columnInfoFor(type_name), std::runtime_error) << type_name;
    }
}

// A type that the catalog does not have keeps its name in ColumnInfo. The reader of the result format decides
// what to do with it: ODBCDriver2 reads it as String.
TEST(ColumnInfoFromTypeName, UnknownTypes) {
    for (const std::string type_name : {"NoSuchType", "NoSuchType(3)", "NoSuchType(String, Int32)"}) {
        TypeAst ast;
        TypeParser parser{type_name};
        ASSERT_TRUE(parser.parse(&ast)) << type_name;

        ColumnInfo column_info;
        column_info.assignTypeInfo(ast, "UTC");

        EXPECT_EQ(column_info.type_without_parameters, "NoSuchType") << type_name;
        EXPECT_EQ(convertUnparametrizedTypeNameToTypeId(column_info.type_without_parameters), DataSourceTypeId::Unknown) << type_name;
        EXPECT_EQ(typeInfoIfExistsFor(column_info.type_without_parameters), nullptr) << type_name;
        EXPECT_THROW(typeInfoFor(column_info.type_without_parameters), std::runtime_error) << type_name;
    }
}

TEST(TypeParser, ParsesNestedTypes) {
    const std::string type_name = "Array(Nullable(DateTime64(3, 'UTC')))";
    TypeAst ast;
    TypeParser parser{type_name};
    ASSERT_TRUE(parser.parse(&ast));

    EXPECT_EQ(ast.meta, TypeAst::Array);
    ASSERT_EQ(ast.elements.size(), 1);
    const auto & nullable = ast.elements.front();
    EXPECT_EQ(nullable.meta, TypeAst::Nullable);
    ASSERT_EQ(nullable.elements.size(), 1);
    const auto & datetime64 = nullable.elements.front();
    EXPECT_EQ(datetime64.meta, TypeAst::Terminal);
    EXPECT_EQ(datetime64.name, "DateTime64");
    ASSERT_EQ(datetime64.elements.size(), 2);
    EXPECT_EQ(datetime64.elements.front().meta, TypeAst::Number);
    EXPECT_EQ(datetime64.elements.front().size, 3);
    EXPECT_EQ(datetime64.elements.back().meta, TypeAst::Terminal);
    EXPECT_EQ(datetime64.elements.back().name, "UTC");
}

TEST(TypeParser, ParsesTupleAndLowCardinality) {
    const std::string tuple_name = "Tuple(Int32, LowCardinality(Nullable(String)))";
    TypeAst tuple;
    ASSERT_TRUE(TypeParser{tuple_name}.parse(&tuple));
    EXPECT_EQ(tuple.meta, TypeAst::Tuple);
    ASSERT_EQ(tuple.elements.size(), 2);
    EXPECT_EQ(tuple.elements.front().name, "Int32");
    const auto & low_cardinality = tuple.elements.back();
    EXPECT_EQ(low_cardinality.meta, TypeAst::LowCardinality);
    ASSERT_EQ(low_cardinality.elements.size(), 1);
    EXPECT_EQ(low_cardinality.elements.front().meta, TypeAst::Nullable);
    EXPECT_EQ(low_cardinality.elements.front().elements.front().name, "String");

    const std::string null_name = "Null";
    TypeAst null_type;
    ASSERT_TRUE(TypeParser{null_name}.parse(&null_type));
    EXPECT_EQ(null_type.meta, TypeAst::Null);
}

// A malformed type name (ODBCDriver2 then reads the column as String).
TEST(TypeParser, RejectsUnreadableNames) {
    for (const std::string type_name : {"DateTime('UTC)", "Int32$", "Decimal(9; 2)"}) {
        TypeAst ast;
        EXPECT_FALSE(TypeParser{type_name}.parse(&ast)) << type_name;
    }
}

struct CatalogCase {
    std::string type_name;
    SQLSMALLINT sql_type;
    std::optional<std::int32_t> column_size;   // where the catalog value is the ODBC "Column Size" of the type
    std::optional<std::int32_t> octet_length;  // ODBC "Transfer Octet Length", for types of fixed size
    UnsignedAttribute unsigned_attribute;
    std::optional<SQLSMALLINT> num_prec_radix;
    SQLSMALLINT sql_data_type;                 // SQL_DATA_TYPE of SQLGetTypeInfo (the verbose type)
    std::optional<SQLSMALLINT> sql_datetime_sub;
};

inline void PrintTo(const CatalogCase & param, std::ostream * os) {
    *os << param.type_name;
}

class TypeInfoCatalogEntry
    : public ::testing::TestWithParam<CatalogCase>
{
};

TEST_P(TypeInfoCatalogEntry, Maps) {
    const auto & param = GetParam();
    const auto & type_info = typeInfoFor(param.type_name);

    EXPECT_EQ(type_info.type_name, param.type_name);
    EXPECT_EQ(convertTypeIdToUnparametrizedCanonicalTypeName(type_info.type_id), param.type_name);
    EXPECT_EQ(convertUnparametrizedTypeNameToTypeId(param.type_name), type_info.type_id);
    EXPECT_EQ(type_info.data_type, param.sql_type);
    if (param.column_size)
        EXPECT_EQ(type_info.column_size, *param.column_size);
    if (param.octet_length)
        EXPECT_EQ(type_info.octet_length, *param.octet_length);
    EXPECT_EQ(type_info.unsigned_attribute, param.unsigned_attribute);
    EXPECT_EQ(type_info.num_prec_radix, param.num_prec_radix);
    EXPECT_EQ(type_info.sql_data_type, param.sql_data_type);
    EXPECT_EQ(type_info.sql_datetime_sub, param.sql_datetime_sub);
    EXPECT_EQ(type_info.isIntegerType(), param.num_prec_radix == 10 && param.sql_type != SQL_DECIMAL);
    EXPECT_EQ(type_info.isFloatingPointType(), param.num_prec_radix == 2);
    EXPECT_EQ(type_info.isFixedPrecisionType(), param.sql_type == SQL_DECIMAL);
}

// The ODBC Programmer's Reference, appendix D ("Column Size", "Transfer Octet Length"), and SQLGetTypeInfo
// (UNSIGNED_ATTRIBUTE, NUM_PREC_RADIX, SQL_DATA_TYPE, SQL_DATETIME_SUB). The column size of the signed integers and
// of UInt32, and the octet length of UInt32 (SQL_BIGINT), are not checked: the catalog has the display size and the
// size of UInt32 there. Time is not listed (#643).
using enum UnsignedAttribute;

INSTANTIATE_TEST_SUITE_P(
    TypeMapping,
    TypeInfoCatalogEntry,
    ::testing::Values(
    //              type name     SQL type            column size   octet length  unsigned       radix         SQL_DATA_TYPE  SQL_DATETIME_SUB
        CatalogCase{"Bool",       SQL_BIT,            1,            1,            NotApplicable, std::nullopt, SQL_BIT,       std::nullopt},
        CatalogCase{"Int8",       SQL_TINYINT,        std::nullopt, 1,            Signed,        10,           SQL_TINYINT,   std::nullopt},
        CatalogCase{"UInt8",      SQL_TINYINT,        3,            1,            Unsigned,      10,           SQL_TINYINT,   std::nullopt},
        CatalogCase{"Int16",      SQL_SMALLINT,       std::nullopt, 2,            Signed,        10,           SQL_SMALLINT,  std::nullopt},
        CatalogCase{"UInt16",     SQL_SMALLINT,       5,            2,            Unsigned,      10,           SQL_SMALLINT,  std::nullopt},
        CatalogCase{"Int32",      SQL_INTEGER,        std::nullopt, 4,            Signed,        10,           SQL_INTEGER,   std::nullopt},
        CatalogCase{"UInt32",     SQL_BIGINT,         std::nullopt, std::nullopt, Unsigned,      10,           SQL_BIGINT,    std::nullopt},
        CatalogCase{"Int64",      SQL_BIGINT,         std::nullopt, 8,            Signed,        10,           SQL_BIGINT,    std::nullopt},
        CatalogCase{"UInt64",     SQL_BIGINT,         20,           8,            Unsigned,      10,           SQL_BIGINT,    std::nullopt},
        CatalogCase{"Float32",    SQL_REAL,           std::nullopt, 4,            Signed,        2,            SQL_REAL,      std::nullopt},
        CatalogCase{"Float64",    SQL_DOUBLE,         std::nullopt, 8,            Signed,        2,            SQL_DOUBLE,    std::nullopt},
        CatalogCase{"Decimal",    SQL_DECIMAL,        std::nullopt, std::nullopt, Signed,        10,           SQL_DECIMAL,   std::nullopt},
        CatalogCase{"Decimal32",  SQL_DECIMAL,        std::nullopt, std::nullopt, Signed,        10,           SQL_DECIMAL,   std::nullopt},
        CatalogCase{"Decimal64",  SQL_DECIMAL,        std::nullopt, std::nullopt, Signed,        10,           SQL_DECIMAL,   std::nullopt},
        CatalogCase{"String",     SQL_VARCHAR,        std::nullopt, std::nullopt, NotApplicable, std::nullopt, SQL_VARCHAR,   std::nullopt},
        CatalogCase{"FixedString", SQL_VARCHAR,       std::nullopt, std::nullopt, NotApplicable, std::nullopt, SQL_VARCHAR,   std::nullopt},
        CatalogCase{"Date",       SQL_TYPE_DATE,      10,           6,            NotApplicable, std::nullopt, SQL_DATETIME,  SQL_CODE_DATE},
        CatalogCase{"Date32",     SQL_TYPE_DATE,      10,           6,            NotApplicable, std::nullopt, SQL_DATETIME,  SQL_CODE_DATE},
        CatalogCase{"DateTime",   SQL_TYPE_TIMESTAMP, 19,           16,           NotApplicable, std::nullopt, SQL_DATETIME,  SQL_CODE_TIMESTAMP},
        CatalogCase{"DateTime64", SQL_TYPE_TIMESTAMP, std::nullopt, 16,           NotApplicable, std::nullopt, SQL_DATETIME,  SQL_CODE_TIMESTAMP},
        CatalogCase{"UUID",       SQL_GUID,           36,           16,           NotApplicable, std::nullopt, SQL_GUID,      std::nullopt}
    ),
    [] (const auto & param_info) {
        return param_info.param.type_name;
    }
);

// Decimal32, Decimal64 and Decimal128 are not listed by SQLGetTypeInfo: the server sends Decimal(P, S).
TEST(TypeInfoCatalog, DecimalAliases) {
    for (const auto * type_name : {"Decimal32", "Decimal64", "Decimal128"}) {
        const auto & type_info = typeInfoFor(type_name);
        EXPECT_EQ(type_info.data_type, SQL_DECIMAL) << type_name;
        EXPECT_TRUE(type_info.hidden) << type_name;
        EXPECT_TRUE(type_info.isFixedPrecisionType()) << type_name;
    }
    EXPECT_FALSE(typeInfoFor("Decimal").hidden);
    EXPECT_EQ(typeInfoFor("Decimal").create_params, "precision,scale");
}

// SQLGetTypeInfo orders the types of the same DATA_TYPE by type_order, and applications such as Power BI use the
// first one. Ties would leave the order to the server, which does not keep it.
TEST(TypeInfoCatalog, TypeOrderWithinDataType) {
    std::map<SQLSMALLINT, std::map<int16_t, std::string>> by_data_type;
    for (const auto & type_info : TypeInfoCatalog::Types) {
        if (type_info.hidden)
            continue;
        const auto [it, inserted] = by_data_type[type_info.data_type].emplace(type_info.type_order, type_info.type_name);
        EXPECT_TRUE(inserted) << type_info.type_name << " has the same type_order as " << it->second;
    }

    const std::vector<std::pair<SQLSMALLINT, std::vector<std::string>>> expected = {
        {SQL_TINYINT,        {"Int8", "UInt8"}},
        {SQL_SMALLINT,       {"Int16", "UInt16"}},
        {SQL_BIGINT,         {"Int64", "UInt32", "UInt64"}},
        {SQL_VARCHAR,        {"String", "FixedString", "Array"}},
        {SQL_TYPE_DATE,      {"Date32", "Date"}},
        {SQL_TYPE_TIMESTAMP, {"DateTime64", "DateTime"}},
    };
    for (const auto & [data_type, type_names] : expected) {
        std::vector<std::string> actual;
        for (const auto & [order, type_name] : by_data_type[data_type])
            actual.push_back(type_name);
        EXPECT_EQ(actual, type_names) << "DATA_TYPE " << data_type;
    }
}

TEST(TypeInfoCatalog, EveryTypeIdHasItsEntry) {
    for (std::size_t idx = 0; idx < TypeInfoCatalog::Types.size(); ++idx) {
        const auto & type_info = TypeInfoCatalog::Types[idx];
        EXPECT_EQ(DataSourceTypeIdIndex(type_info.type_id), idx);
        EXPECT_EQ(convertTypeIdToUnparametrizedCanonicalTypeName(type_info.type_id), type_info.type_name);
        EXPECT_EQ(&typeInfoFor(type_info.type_name), typeInfoIfExistsFor(type_info.type_name));
    }
    EXPECT_THROW(convertTypeIdToUnparametrizedCanonicalTypeName(DataSourceTypeId::Unknown), std::out_of_range);
    EXPECT_EQ(convertUnparametrizedTypeNameToTypeId("int32"), DataSourceTypeId::Unknown);
    EXPECT_EQ(convertUnparametrizedTypeNameToTypeId(""), DataSourceTypeId::Unknown);
}

// ODBC "Default C Data Types". The integer SQL types are not listed: their default C type depends on whether the
// column is signed. SQL_NUMERIC is not listed either.
TEST(ConvertSQLTypeToCType, DefaultCTypes) {
    const std::vector<std::pair<SQLSMALLINT, SQLSMALLINT>> cases = {
        {SQL_CHAR,                       SQL_C_CHAR},
        {SQL_VARCHAR,                    SQL_C_CHAR},
        {SQL_LONGVARCHAR,                SQL_C_CHAR},
        {SQL_WCHAR,                      SQL_C_WCHAR},
        {SQL_WVARCHAR,                   SQL_C_WCHAR},
        {SQL_WLONGVARCHAR,               SQL_C_WCHAR},
        {SQL_DECIMAL,                    SQL_C_CHAR},
        {SQL_BIT,                        SQL_C_BIT},
        {SQL_REAL,                       SQL_C_FLOAT},
        {SQL_FLOAT,                      SQL_C_DOUBLE},
        {SQL_DOUBLE,                     SQL_C_DOUBLE},
        {SQL_BINARY,                     SQL_C_BINARY},
        {SQL_VARBINARY,                  SQL_C_BINARY},
        {SQL_LONGVARBINARY,              SQL_C_BINARY},
        {SQL_TYPE_DATE,                  SQL_C_TYPE_DATE},
        {SQL_TYPE_TIME,                  SQL_C_TYPE_TIME},
        {SQL_TYPE_TIMESTAMP,             SQL_C_TYPE_TIMESTAMP},
        {SQL_INTERVAL_MONTH,             SQL_C_INTERVAL_MONTH},
        {SQL_INTERVAL_YEAR,              SQL_C_INTERVAL_YEAR},
        {SQL_INTERVAL_YEAR_TO_MONTH,     SQL_C_INTERVAL_YEAR_TO_MONTH},
        {SQL_INTERVAL_DAY,               SQL_C_INTERVAL_DAY},
        {SQL_INTERVAL_HOUR,              SQL_C_INTERVAL_HOUR},
        {SQL_INTERVAL_MINUTE,            SQL_C_INTERVAL_MINUTE},
        {SQL_INTERVAL_SECOND,            SQL_C_INTERVAL_SECOND},
        {SQL_INTERVAL_DAY_TO_HOUR,       SQL_C_INTERVAL_DAY_TO_HOUR},
        {SQL_INTERVAL_DAY_TO_MINUTE,     SQL_C_INTERVAL_DAY_TO_MINUTE},
        {SQL_INTERVAL_DAY_TO_SECOND,     SQL_C_INTERVAL_DAY_TO_SECOND},
        {SQL_INTERVAL_HOUR_TO_MINUTE,    SQL_C_INTERVAL_HOUR_TO_MINUTE},
        {SQL_INTERVAL_HOUR_TO_SECOND,    SQL_C_INTERVAL_HOUR_TO_SECOND},
        {SQL_INTERVAL_MINUTE_TO_SECOND,  SQL_C_INTERVAL_MINUTE_TO_SECOND},
        {SQL_GUID,                       SQL_C_GUID},
    };

    for (const auto & [sql_type, c_type] : cases)
        EXPECT_EQ(convertSQLTypeToCType(sql_type), c_type) << "SQL type " << sql_type;
}

// The concise SQL types of the date, time and interval types, and the verbose type and the date-time or interval
// code that SQL_DESC_TYPE and SQL_DESC_DATETIME_INTERVAL_CODE hold for them (ODBC "Data Type Identifiers and
// Descriptors").
struct ConciseTypeCase {
    SQLSMALLINT concise_type;
    SQLSMALLINT verbose_type;
    SQLSMALLINT code;
    bool has_seconds;
};

const std::vector<ConciseTypeCase> & conciseTypes() {
    static const std::vector<ConciseTypeCase> cases = {
        {SQL_TYPE_DATE,                 SQL_DATETIME, SQL_CODE_DATE,             false},
        {SQL_TYPE_TIME,                 SQL_DATETIME, SQL_CODE_TIME,             false},
        {SQL_TYPE_TIMESTAMP,            SQL_DATETIME, SQL_CODE_TIMESTAMP,        false},
        {SQL_INTERVAL_YEAR,             SQL_INTERVAL, SQL_CODE_YEAR,             false},
        {SQL_INTERVAL_MONTH,            SQL_INTERVAL, SQL_CODE_MONTH,            false},
        {SQL_INTERVAL_DAY,              SQL_INTERVAL, SQL_CODE_DAY,              false},
        {SQL_INTERVAL_HOUR,             SQL_INTERVAL, SQL_CODE_HOUR,             false},
        {SQL_INTERVAL_MINUTE,           SQL_INTERVAL, SQL_CODE_MINUTE,           false},
        {SQL_INTERVAL_SECOND,           SQL_INTERVAL, SQL_CODE_SECOND,           true},
        {SQL_INTERVAL_YEAR_TO_MONTH,    SQL_INTERVAL, SQL_CODE_YEAR_TO_MONTH,    false},
        {SQL_INTERVAL_DAY_TO_HOUR,      SQL_INTERVAL, SQL_CODE_DAY_TO_HOUR,      false},
        {SQL_INTERVAL_DAY_TO_MINUTE,    SQL_INTERVAL, SQL_CODE_DAY_TO_MINUTE,    false},
        {SQL_INTERVAL_DAY_TO_SECOND,    SQL_INTERVAL, SQL_CODE_DAY_TO_SECOND,    true},
        {SQL_INTERVAL_HOUR_TO_MINUTE,   SQL_INTERVAL, SQL_CODE_HOUR_TO_MINUTE,   false},
        {SQL_INTERVAL_HOUR_TO_SECOND,   SQL_INTERVAL, SQL_CODE_HOUR_TO_SECOND,   true},
        {SQL_INTERVAL_MINUTE_TO_SECOND, SQL_INTERVAL, SQL_CODE_MINUTE_TO_SECOND, true},
    };
    return cases;
}

TEST(VerboseTypes, DateTimeAndIntervalTypes) {
    for (const auto & [concise_type, verbose_type, code, has_seconds] : conciseTypes()) {
        EXPECT_EQ(tryConvertSQLTypeToVerboseType(concise_type), verbose_type) << concise_type;
        EXPECT_EQ(convertSQLTypeToDateTimeIntervalCode(concise_type), code) << concise_type;
        EXPECT_EQ(convertDateTimeIntervalCodeToSQLType(code, verbose_type), concise_type) << concise_type;
        EXPECT_FALSE(isVerboseType(concise_type)) << concise_type;
        EXPECT_TRUE(isConciseDateTimeIntervalType(concise_type)) << concise_type;
        EXPECT_FALSE(isConciseNonDateTimeIntervalType(concise_type)) << concise_type;
        if (verbose_type == SQL_INTERVAL) {
            EXPECT_TRUE(isIntervalCode(code)) << concise_type;
            EXPECT_EQ(intervalCodeHasSecondComponent(code), has_seconds) << concise_type;
        }
    }
}

TEST(VerboseTypes, OtherTypes) {
    for (const auto type : {SQL_CHAR, SQL_VARCHAR, SQL_WVARCHAR, SQL_BIT, SQL_TINYINT, SQL_INTEGER, SQL_BIGINT,
                            SQL_DECIMAL, SQL_NUMERIC, SQL_REAL, SQL_DOUBLE, SQL_BINARY, SQL_GUID}) {
        EXPECT_EQ(tryConvertSQLTypeToVerboseType(type), type) << type;
        EXPECT_EQ(convertSQLTypeToDateTimeIntervalCode(type), 0) << type;
        EXPECT_FALSE(isVerboseType(type)) << type;
        EXPECT_FALSE(isConciseDateTimeIntervalType(type)) << type;
        EXPECT_TRUE(isConciseNonDateTimeIntervalType(type)) << type;
    }

    // The verbose types themselves.
    for (const auto type : {SQL_DATETIME, SQL_INTERVAL}) {
        EXPECT_TRUE(isVerboseType(type)) << type;
        EXPECT_EQ(tryConvertSQLTypeToVerboseType(type), type) << type;
        EXPECT_FALSE(isConciseDateTimeIntervalType(type)) << type;
        EXPECT_FALSE(isConciseNonDateTimeIntervalType(type)) << type;
    }
}

TEST(VerboseTypes, CodesOutOfRange) {
    // SQL_DATETIME has the codes 1 to 3, SQL_INTERVAL the codes 1 to 13.
    EXPECT_EQ(convertDateTimeIntervalCodeToSQLType(SQL_CODE_TIMESTAMP + 1, SQL_DATETIME), SQL_UNKNOWN_TYPE);
    EXPECT_EQ(convertDateTimeIntervalCodeToSQLType(0, SQL_DATETIME), SQL_UNKNOWN_TYPE);
    EXPECT_EQ(convertDateTimeIntervalCodeToSQLType(SQL_CODE_MINUTE_TO_SECOND + 1, SQL_INTERVAL), SQL_UNKNOWN_TYPE);
    EXPECT_EQ(convertDateTimeIntervalCodeToSQLType(0, SQL_INTERVAL), SQL_UNKNOWN_TYPE);
    EXPECT_EQ(convertDateTimeIntervalCodeToSQLType(SQL_CODE_DATE, SQL_INTEGER), SQL_UNKNOWN_TYPE);
    EXPECT_FALSE(isIntervalCode(0));
    EXPECT_FALSE(isIntervalCode(SQL_CODE_MINUTE_TO_SECOND + 1));
    EXPECT_FALSE(intervalCodeHasSecondComponent(0));
}

} // namespace

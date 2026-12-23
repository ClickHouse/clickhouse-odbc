#include "driver/platform/platform.h"
#include "driver/test/client_utils.h"
#include "driver/test/client_test_base.h"
#include "driver/test/date_utils.h"

#include <gtest/gtest.h>

#include <cctype>
#include <cstdlib>
#include <ctime>
#include <cstring>
#include <functional>
#include <optional>
#include <ostream>
#include <string>
#include <type_traits>
#include <vector>

// Reads one value of each ClickHouse type in both result formats of the driver, ODBCDriver2 and
// RowBinaryWithNamesAndTypes, and checks it against the text that the server gives for the same value.

namespace {

const std::string odbc_driver2 = "ODBCDriver2";
const std::string row_binary = "RowBinaryWithNamesAndTypes";

// The default C type of the column (ODBC "Default C data types"), in which the test reads the value
// a second time. `Char`: the default C type is SQL_C_CHAR, so the SQL_C_CHAR read covers it.
enum class CType {
    Char,
    Bit,
    STinyInt,
    UTinyInt,
    SShort,
    UShort,
    SLong,
    SBigInt,
    UBigInt,
    Float,
    Double,
    Date,
    Time,
    Timestamp,
    Guid,
};

struct ResultCase {
    std::string name;
    std::string expr;                       // a value of the type, for SELECT
    bool row_binary;                        // also read with RowBinaryWithNamesAndTypes; it does not read the
                                            // other types yet (#515), nor DateTime64 values with a precision of
                                            // 1 to 8 or before 1970 (#680)
    std::optional<SQLSMALLINT> sql_type;    // data type of SQLDescribeCol
    std::optional<SQLULEN> column_size;     // column size of SQLDescribeCol, where the ODBC specification defines it
    SQLSMALLINT decimal_digits;             // decimal digits of SQLDescribeCol
    std::optional<bool> nullable;           // nullability of SQLDescribeCol (std::nullopt: not checked)
    CType c_type;
    std::string settings = {};
    std::optional<std::string> text = {};   // expected SQL_C_CHAR text, when it is not the server's toString(value)
    bool numeric_text = false;              // compare the SQL_C_CHAR text as a number
    bool decimal_text = false;              // compare the SQL_C_CHAR text as a decimal number, with or without a leading zero
    bool probe = false;                     // skip the case when the server does not know the type or its setting
    bool null_without_nullable = false;     // a type that holds NULL with no Nullable(): toString() of its NULL is ''
};

// The case reads NULL: the expectation does not come from the server.
bool expectsNull(const ResultCase & type_case) {
    return type_case.expr == "NULL" || type_case.expr.rfind("CAST(NULL ", 0) == 0;
}

struct ResultParams {
    std::string format;
    ResultCase type_case;
};

inline void PrintTo(const ResultParams & params, std::ostream * os) {
    *os << params.type_case.name << " over " << params.format;
}

ResultCase integer(std::string name, std::string expr, SQLSMALLINT sql_type, std::optional<SQLULEN> column_size, CType c_type, bool nullable = false) {
    return {std::move(name), std::move(expr), true, sql_type, column_size, 0, nullable, c_type};
}

// Types that the driver reads as SQL_VARCHAR. Their column size depends on the StringMaxLength DSN key, and ODBC
// lets a driver report SQL_NO_TOTAL when it does not know the length, so the size is not checked.
ResultCase text_only(std::string name, std::string expr, bool row_binary = false, std::optional<bool> nullable = false, std::optional<SQLSMALLINT> sql_type = SQL_VARCHAR) {
    return {std::move(name), std::move(expr), row_binary, sql_type, std::nullopt, 0, nullable, CType::Char};
}

// Int128, UInt128, Int256 and UInt256 have no SQL type of their own yet (#418): only their text is checked.
ResultCase wide_integer(std::string name, std::string expr, bool nullable = false) {
    return text_only(std::move(name), std::move(expr), false, nullable, std::nullopt);
}

ResultCase string_case(std::string name, std::string expr, std::optional<std::string> text, bool nullable = false) {
    ResultCase result{std::move(name), std::move(expr), true, SQL_VARCHAR, std::nullopt, 0, nullable, CType::Char};
    result.text = std::move(text);
    return result;
}

// ODBC does not define the digits of the text of a floating-point value, so the text is compared as a number.
ResultCase floating(std::string name, std::string expr, SQLSMALLINT sql_type, CType c_type, bool nullable = false) {
    ResultCase result{std::move(name), std::move(expr), true, sql_type, std::nullopt, 0, nullable, c_type};
    result.numeric_text = true;
    return result;
}

// ODBC does not define the leading zero of a value below 1 in the text of a SQL_DECIMAL value:
// RowBinaryWithNamesAndTypes gives "-.01", ODBCDriver2 gives the server's "-0.01".
ResultCase decimal(std::string name, std::string expr, bool row_binary, SQLULEN precision, SQLSMALLINT scale, bool nullable = false) {
    ResultCase result{std::move(name), std::move(expr), row_binary, SQL_DECIMAL, precision, scale, nullable, CType::Char};
    result.decimal_text = true;
    return result;
}

// The column size of a timestamp is 19 + 1 + the fraction digits (ODBC "Column Size"). It is checked for DateTime only:
// for DateTime64, the driver reports 29 for every precision.
ResultCase timestamp(std::string name, std::string expr, bool row_binary, SQLSMALLINT fraction_digits, bool nullable = false) {
    return {std::move(name), std::move(expr), row_binary, SQL_TYPE_TIMESTAMP, std::nullopt, fraction_digits, nullable, CType::Timestamp};
}

ResultCase datetime(std::string name, std::string expr, bool nullable = false) {
    return {std::move(name), std::move(expr), true, SQL_TYPE_TIMESTAMP, 19, 0, nullable, CType::Timestamp};
}

const std::string time_settings = " SETTINGS enable_time_time64_type = 1";

// The SQL type of Time is not checked: a Time value can be beyond a time of day, which SQL_TYPE_TIME cannot hold (#643).
// For the same reason, only values within a day are read as SQL_C_TYPE_TIME.
ResultCase time_case(std::string name, std::string expr, CType c_type, bool nullable = false) {
    ResultCase result{std::move(name), std::move(expr), false, std::nullopt, std::nullopt, 0, nullable, c_type, time_settings};
    result.row_binary = expectsNull(result); // RowBinaryWithNamesAndTypes reads the NULL of a type that it cannot decode
    result.probe = true;
    return result;
}

// Time64 is read as SQL_VARCHAR, as SQL Server does for a time with fractions of a second (datetime_it.cpp, Time64AsTimestamp).
ResultCase time64_case(std::string name, std::string expr, bool nullable = false) {
    ResultCase result{std::move(name), std::move(expr), false, SQL_VARCHAR, std::nullopt, 0, nullable, CType::Char, time_settings};
    result.probe = true;
    return result;
}

// Variant, Dynamic and JSON are read as SQL_VARCHAR, as every type that the catalog does not have (ODBCDriver2).
ResultCase newer_type(std::string name, std::string expr) {
    ResultCase result{std::move(name), std::move(expr), false, SQL_VARCHAR, std::nullopt, 0, std::nullopt, CType::Char};
    result.probe = true;
    result.null_without_nullable = true;
    return result;
}

std::vector<ResultCase> makeCases() {
    const std::string decimal256 = std::string(56, '9') + "." + std::string(20, '9');

    // The column size of the signed integer types and of UInt32 (SQL_BIGINT) is not checked: the driver reports their
    // display size (4 for Int8, where the ODBC column size of SQL_TINYINT is 3). UInt64 is SQL_BIGINT with the default
    // HugeIntAsString=off.
    return {
        integer("Int8_min",    "toInt8('-128')",                      SQL_TINYINT,  std::nullopt, CType::STinyInt),
        integer("Int8_max",    "toInt8('127')",                       SQL_TINYINT,  std::nullopt, CType::STinyInt),
        integer("Nullable_Int8",      "toNullable(toInt8('-128'))",   SQL_TINYINT,  std::nullopt, CType::STinyInt, true),
        integer("Nullable_Int8_NULL", "CAST(NULL AS Nullable(Int8))", SQL_TINYINT,  std::nullopt, CType::STinyInt, true),
        integer("UInt8_min",   "toUInt8('0')",                        SQL_TINYINT,  3,            CType::UTinyInt),
        integer("UInt8_max",   "toUInt8('255')",                      SQL_TINYINT,  3,            CType::UTinyInt),
        integer("Nullable_UInt8_NULL", "CAST(NULL AS Nullable(UInt8))", SQL_TINYINT, 3,           CType::UTinyInt, true),
        integer("Int16_min",   "toInt16('-32768')",                   SQL_SMALLINT, std::nullopt, CType::SShort),
        integer("Int16_max",   "toInt16('32767')",                    SQL_SMALLINT, std::nullopt, CType::SShort),
        integer("Nullable_Int16_NULL", "CAST(NULL AS Nullable(Int16))", SQL_SMALLINT, std::nullopt, CType::SShort, true),
        integer("UInt16_min",  "toUInt16('0')",                       SQL_SMALLINT, 5,            CType::UShort),
        integer("UInt16_max",  "toUInt16('65535')",                   SQL_SMALLINT, 5,            CType::UShort),
        integer("Nullable_UInt16_NULL", "CAST(NULL AS Nullable(UInt16))", SQL_SMALLINT, 5,        CType::UShort, true),
        integer("Int32_min",   "toInt32('-2147483648')",              SQL_INTEGER,  std::nullopt, CType::SLong),
        integer("Int32_max",   "toInt32('2147483647')",               SQL_INTEGER,  std::nullopt, CType::SLong),
        integer("Nullable_Int32_NULL", "CAST(NULL AS Nullable(Int32))", SQL_INTEGER, std::nullopt, CType::SLong, true),
        integer("UInt32_min",  "toUInt32('0')",                       SQL_BIGINT,   std::nullopt, CType::UBigInt),
        integer("UInt32_max",  "toUInt32('4294967295')",              SQL_BIGINT,   std::nullopt, CType::UBigInt),
        integer("Nullable_UInt32_NULL", "CAST(NULL AS Nullable(UInt32))", SQL_BIGINT, std::nullopt, CType::UBigInt, true),
        integer("Int64_min",   "toInt64('-9223372036854775808')",     SQL_BIGINT,   std::nullopt, CType::SBigInt),
        integer("Int64_max",   "toInt64('9223372036854775807')",      SQL_BIGINT,   std::nullopt, CType::SBigInt),
        integer("Nullable_Int64_NULL", "CAST(NULL AS Nullable(Int64))", SQL_BIGINT, std::nullopt, CType::SBigInt, true),
        integer("UInt64_min",  "toUInt64('0')",                       SQL_BIGINT,   20,           CType::UBigInt),
        integer("UInt64_max",  "toUInt64('18446744073709551615')",    SQL_BIGINT,   20,           CType::UBigInt),
        integer("Nullable_UInt64_NULL", "CAST(NULL AS Nullable(UInt64))", SQL_BIGINT, 20,         CType::UBigInt, true),

        wide_integer("Int128_min",  "toInt128('-170141183460469231731687303715884105728')"),
        wide_integer("Int128_max",  "toInt128('170141183460469231731687303715884105727')"),
        wide_integer("Nullable_Int128_NULL", "CAST(NULL AS Nullable(Int128))", true),
        wide_integer("UInt128_min", "toUInt128('0')"),
        wide_integer("UInt128_max", "toUInt128('340282366920938463463374607431768211455')"),
        wide_integer("Nullable_UInt128_NULL", "CAST(NULL AS Nullable(UInt128))", true),
        wide_integer("Int256_min",  "toInt256('-57896044618658097711785492504343953926634992332820282019728792003956564819968')"),
        wide_integer("Int256_max",  "toInt256('57896044618658097711785492504343953926634992332820282019728792003956564819967')"),
        wide_integer("Nullable_Int256_NULL", "CAST(NULL AS Nullable(Int256))", true),
        wide_integer("UInt256_min", "toUInt256('0')"),
        wide_integer("UInt256_max", "toUInt256('115792089237316195423570985008687907853269984665640564039457584007913129639935')"),
        wide_integer("Nullable_UInt256_NULL", "CAST(NULL AS Nullable(UInt256))", true),

        // FLT_MAX and DBL_MAX, the lowest values and the smallest normal values; subnormal values are not read (#631).
        floating("Float32",            "toFloat32('-1.5')",                       SQL_REAL,   CType::Float),
        floating("Float32_max",        "toFloat32(3.4028234663852886e38)",        SQL_REAL,   CType::Float),
        floating("Float32_lowest",     "toFloat32(-3.4028234663852886e38)",       SQL_REAL,   CType::Float),
        floating("Float32_min_normal", "toFloat32(1.1754943508222875e-38)",       SQL_REAL,   CType::Float),
        floating("Nullable_Float32_NULL", "CAST(NULL AS Nullable(Float32))",      SQL_REAL,   CType::Float, true),
        floating("Float64",            "toFloat64('-1.5')",                       SQL_DOUBLE, CType::Double),
        floating("Float64_max",        "toFloat64('1.7976931348623157e308')",     SQL_DOUBLE, CType::Double),
        floating("Float64_lowest",     "toFloat64('-1.7976931348623157e308')",    SQL_DOUBLE, CType::Double),
        floating("Float64_min_normal", "toFloat64('2.2250738585072014e-308')",    SQL_DOUBLE, CType::Double),
        floating("Nullable_Float64_NULL", "CAST(NULL AS Nullable(Float64))",      SQL_DOUBLE, CType::Double, true),

        // RowBinaryWithNamesAndTypes does not read Decimal with a precision of 19 or more (#515), but it reads their NULL.
        decimal("Decimal32_min",  "toDecimal32('-9999999.99', 2)",            true,  9,  2),
        decimal("Decimal32_max",  "toDecimal32('9999999.99', 2)",             true,  9,  2),
        decimal("Decimal_5_2",    "CAST('-0.01' AS Decimal(5, 2))",           true,  5,  2),
        decimal("Nullable_Decimal32_NULL", "CAST(NULL AS Nullable(Decimal(9, 2)))", true, 9, 2, true),
        decimal("Decimal64_min",  "toDecimal64('-99999999999999.9999', 4)",   true,  18, 4),
        decimal("Decimal64_max",  "toDecimal64('99999999999999.9999', 4)",    true,  18, 4),
        decimal("Nullable_Decimal64_NULL", "CAST(NULL AS Nullable(Decimal(18, 4)))", true, 18, 4, true),
        decimal("Decimal128_min", "toDecimal128('-99999999999999999999999999.999999999999', 12)", false, 38, 12),
        decimal("Decimal128_max", "toDecimal128('99999999999999999999999999.999999999999', 12)",  false, 38, 12),
        decimal("Nullable_Decimal128_NULL", "CAST(NULL AS Nullable(Decimal(38, 12)))", true, 38, 12, true),
        decimal("Decimal256_min", "toDecimal256('-" + decimal256 + "', 20)", false, 76, 20),
        decimal("Decimal256_max", "toDecimal256('" + decimal256 + "', 20)",  false, 76, 20),
        decimal("Nullable_Decimal256_NULL", "CAST(NULL AS Nullable(Decimal(76, 20)))", true, 76, 20, true),

        // ODBC "SQL to C: Bit": the text of a SQL_BIT value is "0" or "1".
        {"Bool_true",  "CAST(true AS Bool)",  false, SQL_BIT, 1, 0, false, CType::Bit, {}, "1"},
        {"Bool_false", "CAST(false AS Bool)", false, SQL_BIT, 1, 0, false, CType::Bit, {}, "0"},
        {"Nullable_Bool_NULL", "CAST(NULL AS Nullable(Bool))", true, SQL_BIT, 1, 0, true, CType::Bit},

        string_case("String_empty",          "''",                             ""),
        string_case("String",                "'abc'",                          "abc"),
        string_case("Nullable_String",       "toNullable('abc')",              "abc", true),
        string_case("Nullable_String_NULL",  "CAST(NULL AS Nullable(String))", std::nullopt, true),
        string_case("LowCardinality_String", "toLowCardinality('abc')",        "abc"),
        // LowCardinality(Nullable(String)): RowBinaryWithNamesAndTypes does not read it (#515), and the driver reports
        // it as not nullable (#487), so only the NULL value is checked.
        text_only("LowCardinality_Nullable_String_NULL", "CAST(NULL AS LowCardinality(Nullable(String)))", false, std::nullopt),
        // A FixedString(N) value has N bytes, padded with zero bytes (ClickHouse "FixedString(N)"); toString() removes
        // the padding, so the padded value has its own expected text.
        {"FixedString",         "toFixedString('abc', 3)", true, SQL_VARCHAR, 3, 0, false, CType::Char, {}, "abc"},
        {"FixedString_padded",  "toFixedString('a', 3)",   true, SQL_VARCHAR, 3, 0, false, CType::Char, {}, std::string("a\0\0", 3)},
        {"Nullable_FixedString_NULL", "CAST(NULL AS Nullable(FixedString(3)))", true, SQL_VARCHAR, 3, 0, true, CType::Char},

        {"UUID_zero", "toUUID('00000000-0000-0000-0000-000000000000')", true, SQL_GUID, 36, 0, false, CType::Guid},
        {"UUID_max",  "toUUID('ffffffff-ffff-ffff-ffff-ffffffffffff')", true, SQL_GUID, 36, 0, false, CType::Guid},
        {"UUID",      "toUUID('61f0c404-5cb3-11e7-907b-a6006ad3dba0')", true, SQL_GUID, 36, 0, false, CType::Guid},
        {"Nullable_UUID_NULL", "CAST(NULL AS Nullable(UUID))",          true, SQL_GUID, 36, 0, true,  CType::Guid},

        text_only("IPv4_min", "toIPv4('0.0.0.0')"),
        text_only("IPv4_max", "toIPv4('255.255.255.255')"),
        text_only("Nullable_IPv4_NULL", "CAST(NULL AS Nullable(IPv4))", false, true),
        text_only("IPv6_min", "toIPv6('::')"),
        text_only("IPv6_max", "toIPv6('ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff')"),
        text_only("Nullable_IPv6_NULL", "CAST(NULL AS Nullable(IPv6))", false, true),

        {"Date_min", "toDate('1970-01-01')", true, SQL_TYPE_DATE, 10, 0, false, CType::Date},
        {"Date_max", "toDate('2149-06-06')", true, SQL_TYPE_DATE, 10, 0, false, CType::Date},
        {"Nullable_Date_NULL", "CAST(NULL AS Nullable(Date))", true, SQL_TYPE_DATE, 10, 0, true, CType::Date},
        {"Date32_min", "toDate32('1900-01-01')", false, SQL_TYPE_DATE, 10, 0, false, CType::Date},
        {"Date32_max", "toDate32('2299-12-31')", false, SQL_TYPE_DATE, 10, 0, false, CType::Date},
        {"Nullable_Date32_NULL", "CAST(NULL AS Nullable(Date32))", true, SQL_TYPE_DATE, 10, 0, true, CType::Date},

        datetime("DateTime_min", "toDateTime('1970-01-01 00:00:00', 'UTC')"),
        datetime("DateTime_max", "toDateTime('2106-02-07 06:28:15', 'UTC')"),
        datetime("DateTime_TZ",  "toDateTime('2020-03-25 12:11:22', 'Asia/Kathmandu')"),
        datetime("Nullable_DateTime_NULL", "CAST(NULL AS Nullable(DateTime('UTC')))", true),
        // RowBinaryWithNamesAndTypes does not read DateTime64 values before 1970, nor with a precision of 1 to 8 (#680).
        timestamp("DateTime64_0_min", "toDateTime64('1900-01-01 00:00:00', 0, 'UTC')", false, 0),
        timestamp("DateTime64_0_epoch", "toDateTime64('1970-01-01 00:00:00', 0, 'UTC')", true, 0),
        timestamp("DateTime64_0_max", "toDateTime64('2299-12-31 23:59:59', 0, 'UTC')", true, 0),
        timestamp("Nullable_DateTime64_0_NULL", "CAST(NULL AS Nullable(DateTime64(0, 'UTC')))", true, 0, true),
        timestamp("DateTime64_3_min", "toDateTime64('1900-01-01 00:00:00.000', 3, 'UTC')", false, 3),
        timestamp("DateTime64_3_max", "toDateTime64('2299-12-31 23:59:59.999', 3, 'UTC')", false, 3),
        timestamp("DateTime64_3_TZ",  "toDateTime64('2020-03-25 12:11:22.123', 3, 'Asia/Kathmandu')", false, 3),
        timestamp("Nullable_DateTime64_3_NULL", "CAST(NULL AS Nullable(DateTime64(3, 'UTC')))", true, 3, true),
        timestamp("DateTime64_6_min", "toDateTime64('1900-01-01 00:00:00.000000', 6, 'UTC')", false, 6),
        timestamp("DateTime64_6_max", "toDateTime64('2299-12-31 23:59:59.999999', 6, 'UTC')", false, 6),
        timestamp("Nullable_DateTime64_6_NULL", "CAST(NULL AS Nullable(DateTime64(6, 'UTC')))", true, 6, true),
        timestamp("DateTime64_9_min", "toDateTime64('1900-01-01 00:00:00.000000000', 9, 'UTC')", false, 9),
        timestamp("DateTime64_9_epoch", "toDateTime64('1970-01-01 00:00:00.000000001', 9, 'UTC')", true, 9),
        timestamp("DateTime64_9_max", "toDateTime64('2262-04-11 23:47:16.854775807', 9, 'UTC')", true, 9),
        timestamp("Nullable_DateTime64_9_NULL", "CAST(NULL AS Nullable(DateTime64(9, 'UTC')))", true, 9, true),

        time_case("Time_min_of_day",    "CAST('00:00:00' AS Time)",    CType::Time),
        time_case("Time_max_of_day",    "CAST('23:59:59' AS Time)",    CType::Time),
        time_case("Time_min",           "CAST('-999:59:59' AS Time)",  CType::Char),
        time_case("Time_max",           "CAST('999:59:59' AS Time)",   CType::Char),
        time_case("Nullable_Time_NULL", "CAST(NULL AS Nullable(Time))", CType::Time, true),
        time64_case("Time64_3_min",     "CAST('-999:59:59.999' AS Time64(3))"),
        time64_case("Time64_3_max",     "CAST('999:59:59.999' AS Time64(3))"),
        time64_case("Nullable_Time64_3_NULL", "CAST(NULL AS Nullable(Time64(3)))", true),

        text_only("Enum8_min",  "CAST('a' AS Enum8('a' = -128, 'b' = 127))"),
        text_only("Enum8_max",  "CAST('b' AS Enum8('a' = -128, 'b' = 127))"),
        // The nullability of Nullable(Enum8(...)) and Nullable(Enum16(...)) is not checked: the driver reports SQL_NO_NULLS.
        text_only("Nullable_Enum8_NULL", "CAST(NULL AS Nullable(Enum8('a' = -128, 'b' = 127)))", false, std::nullopt),
        text_only("Enum16_min", "CAST('a' AS Enum16('a' = -32768, 'b' = 32767))"),
        text_only("Enum16_max", "CAST('b' AS Enum16('a' = -32768, 'b' = 32767))"),
        text_only("Nullable_Enum16_NULL", "CAST(NULL AS Nullable(Enum16('a' = -32768, 'b' = 32767)))", false, std::nullopt),

        text_only("Array_empty",          "CAST([] AS Array(Int32))"),
        text_only("Array_Int32",          "[toInt32(-1), 0, 2147483647]"),
        text_only("Array_String",         "['a', 'b']"),
        text_only("Array_Nullable",       "[toNullable(toInt32(1)), NULL]"),
        text_only("Array_Array",          "[[toInt32(1)], [2, 3]]"),
        text_only("Map_empty",            "CAST(map() AS Map(String, Int32))"),
        text_only("Map",                  "map('a', toInt32(1), 'b', toInt32(2))"),
        text_only("Tuple",                "tuple(toInt32(1), 'a')"),

        newer_type("Variant",             "CAST(toUInt8(1) AS Variant(String, UInt8))"),
        newer_type("Dynamic",             "CAST('a' AS Dynamic)"),
        newer_type("JSON",                "CAST('{\"a\":1}' AS JSON)"),
        newer_type("Variant_NULL",        "CAST(NULL AS Variant(String, UInt8))"),
        newer_type("Dynamic_NULL",        "CAST(NULL AS Dynamic)"),

        // NULL alone is a Nullable(Nothing) column.
        {"NULL", "NULL", true, std::nullopt, std::nullopt, 0, true, CType::Char},
    };
}

std::vector<ResultParams> makeParams() {
    std::vector<ResultParams> params;
    for (const auto & type_case : makeCases()) {
        params.push_back({odbc_driver2, type_case});
        if (type_case.row_binary)
            params.push_back({row_binary, type_case});
    }
    return params;
}

SQL_DATE_STRUCT parseDate(const std::string & text) {
    SQL_DATE_STRUCT date{};
    date.year = static_cast<SQLSMALLINT>(std::stoi(text.substr(0, 4)));
    date.month = static_cast<SQLUSMALLINT>(std::stoi(text.substr(5, 2)));
    date.day = static_cast<SQLUSMALLINT>(std::stoi(text.substr(8, 2)));
    return date;
}

SQL_TIME_STRUCT parseTime(const std::string & text) {
    SQL_TIME_STRUCT time{};
    time.hour = static_cast<SQLUSMALLINT>(std::stoi(text.substr(0, 2)));
    time.minute = static_cast<SQLUSMALLINT>(std::stoi(text.substr(3, 2)));
    time.second = static_cast<SQLUSMALLINT>(std::stoi(text.substr(6, 2)));
    return time;
}

// "YYYY-MM-DD hh:mm:ss[.f...]": the fraction of SQL_TIMESTAMP_STRUCT is in nanoseconds.
SQL_TIMESTAMP_STRUCT parseTimestamp(const std::string & text) {
    const auto date = parseDate(text);
    const auto time = parseTime(text.substr(11));
    SQL_TIMESTAMP_STRUCT timestamp{};
    timestamp.year = date.year;
    timestamp.month = date.month;
    timestamp.day = date.day;
    timestamp.hour = time.hour;
    timestamp.minute = time.minute;
    timestamp.second = time.second;
    if (text.size() > 20) {
        auto fraction = text.substr(20);
        fraction.resize(9, '0');
        timestamp.fraction = static_cast<SQLUINTEGER>(std::stoul(fraction));
    }
    return timestamp;
}

SQLGUID parseGuid(const std::string & text) {
    SQLGUID guid{};
    guid.Data1 = static_cast<decltype(guid.Data1)>(std::stoul(text.substr(0, 8), nullptr, 16));
    guid.Data2 = static_cast<decltype(guid.Data2)>(std::stoul(text.substr(9, 4), nullptr, 16));
    guid.Data3 = static_cast<decltype(guid.Data3)>(std::stoul(text.substr(14, 4), nullptr, 16));
    const auto data4 = text.substr(19, 4) + text.substr(24, 12);
    for (std::size_t i = 0; i < 8; ++i)
        guid.Data4[i] = static_cast<unsigned char>(std::stoul(data4.substr(i * 2, 2), nullptr, 16));
    return guid;
}

// The number in `text`, or std::nullopt when `text` is not a number as a whole.
template <typename T>
std::optional<T> parseNumber(const std::string & text) {
    char * end = nullptr;
    T value = 0;
    if constexpr (std::is_same_v<T, float>)
        value = std::strtof(text.c_str(), &end);
    else
        value = std::strtod(text.c_str(), &end);
    if (text.empty() || std::isspace(static_cast<unsigned char>(text.front())) || end != text.c_str() + text.size())
        return std::nullopt;
    return value;
}

std::string toLower(std::string text) {
    for (auto & c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

// True when the local time of the process is UTC, in winter and in summer (2026-01-15 and 2026-07-15).
bool localTimeIsUtc() {
    for (const std::time_t time : {std::time_t{1768435200}, std::time_t{1784073600}}) {
        std::tm local{};
        std::tm utc{};
#ifdef _win_
        localtime_s(&local, &time);
        gmtime_s(&utc, &time);
#else
        localtime_r(&time, &local);
        gmtime_r(&time, &utc);
#endif
        if (local.tm_mday != utc.tm_mday || local.tm_hour != utc.tm_hour || local.tm_min != utc.tm_min)
            return false;
    }
    return true;
}

// "-.01" and "-0.01" are the same SQL_DECIMAL text.
std::string withLeadingZero(const std::string & text) {
    const std::size_t digits = (!text.empty() && text.front() == '-' ? 1 : 0);
    if (text.size() > digits && text[digits] == '.')
        return text.substr(0, digits) + "0" + text.substr(digits);
    return text;
}

// Computed at static initialization, before any test changes TZ.
const bool machine_local_time_is_utc = localTimeIsUtc();

// True when the error of the probe query of a case says that the server does not know the type or its setting
// (the Cloud service may not support Time, and older servers may not have Variant, Dynamic or JSON).
bool typeIsUnsupported(const std::exception & probe_error) {
    const std::string message = probe_error.what();
    for (const auto * code : {"(UNKNOWN_SETTING)", "(UNKNOWN_TYPE)", "(ILLEGAL_COLUMN)", "(SUPPORT_IS_DISABLED)"})
        if (message.find(code) != std::string::npos)
            return true;
    return false;
}

} // namespace

class ResultFormat
    : public ClientTestWithParamBase<ResultParams>
{
public:
    using Base = ClientTestWithParamBase<ResultParams>;
    explicit ResultFormat()
        : Base(/*skip_connect = */true) {}

protected:
    virtual void SetUp() override {
        Base::SetUp();

        // The expected SQL type of UInt64 assumes HugeIntAsString=off (the default, README), and the column size of
        // FixedString(3) a StringMaxLength of at least 3.
        const auto & dsn = TestEnvironment::getInstance().getDSN();
        connect("DSN=" + dsn + ";HugeIntAsString=off;StringMaxLength=16777215");

        // RowBinaryWithNamesAndTypes gives date and time values in the local time zone (README, `default_format`).
        orig_local_tz = get_env_var("TZ");
        tz_changed = true;
        setEnvVar("TZ", "UTC");
#ifdef _win_
        _putenv_s("TZ", "UTC");
        _tzset();
#else
        tzset(); // localtime_r() reads TZ again only after tzset()
#endif
    }

    virtual void TearDown() override {
        if (tz_changed) {
            setEnvVar("TZ", orig_local_tz);
#ifdef _win_
            _putenv_s("TZ", orig_local_tz.value_or("").c_str());
            _tzset();
#else
            tzset();
#endif
        }
        Base::TearDown();
    }

    // Reads the column as SQL_C_CHAR (or SQL_C_DEFAULT, for a character column). std::nullopt is SQL_NULL_DATA.
    std::optional<std::string> getCharData(SQLUSMALLINT column, SQLSMALLINT c_type = SQL_C_CHAR) {
        char buffer[512] = {};
        SQLLEN indicator = 0;
        const auto rc = ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetData(hstmt, column, c_type, buffer, sizeof(buffer), &indicator));
        EXPECT_EQ(rc, SQL_SUCCESS) << extract_diagnostics(hstmt, SQL_HANDLE_STMT);
        if (indicator == SQL_NULL_DATA)
            return std::nullopt;
        if (indicator < 0 || indicator >= static_cast<SQLLEN>(sizeof(buffer))) {
            ADD_FAILURE() << "column " << column << ": unexpected length " << indicator;
            return std::string{};
        }
        return std::string(buffer, static_cast<std::size_t>(indicator));
    }

    // Reads the column as `c_type` into `value`. Returns false for SQL_NULL_DATA.
    template <typename T>
    bool getData(SQLUSMALLINT column, SQLSMALLINT c_type, T & value) {
        SQLLEN indicator = 0;
        const auto rc = ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetData(hstmt, column, c_type, &value, sizeof(value), &indicator));
        EXPECT_EQ(rc, SQL_SUCCESS) << extract_diagnostics(hstmt, SQL_HANDLE_STMT);
        if (indicator == SQL_NULL_DATA)
            return false;
        EXPECT_EQ(indicator, static_cast<SQLLEN>(sizeof(value)));
        return true;
    }

    template <typename T>
    void checkInteger(SQLUSMALLINT column, SQLSMALLINT c_type, const std::optional<std::string> & expected) {
        T value{};
        ASSERT_EQ(getData(column, c_type, value), expected.has_value());
        if (!expected)
            return;
        if constexpr (std::is_signed_v<T>)
            EXPECT_EQ(static_cast<long long>(value), std::stoll(*expected));
        else
            EXPECT_EQ(static_cast<unsigned long long>(value), std::stoull(*expected));
    }

    template <typename T>
    void checkFloat(SQLUSMALLINT column, SQLSMALLINT c_type, const std::optional<std::string> & expected) {
        T value = 0;
        ASSERT_EQ(getData(column, c_type, value), expected.has_value());
        if (expected)
            EXPECT_EQ(std::optional<T>{value}, parseNumber<T>(*expected));
    }

    template <typename T>
    void checkStruct(SQLUSMALLINT column, SQLSMALLINT c_type, const std::optional<std::string> & expected, T (* parse)(const std::string &)) {
        T value{};
        ASSERT_EQ(getData(column, c_type, value), expected.has_value());
        if (expected)
            EXPECT_EQ(value, parse(*expected));
    }

    void checkGuid(SQLUSMALLINT column, SQLSMALLINT c_type, const std::optional<std::string> & expected) {
        SQLGUID value{};
        ASSERT_EQ(getData(column, c_type, value), expected.has_value());
        if (!expected)
            return;
        const auto guid = parseGuid(*expected);
        EXPECT_EQ(value.Data1, guid.Data1);
        EXPECT_EQ(value.Data2, guid.Data2);
        EXPECT_EQ(value.Data3, guid.Data3);
        EXPECT_EQ(std::memcmp(value.Data4, guid.Data4, sizeof(value.Data4)), 0);
    }

    // Reads the value as its default C type (ODBC "Default C data types"): with that C type given (`use_default` false),
    // or with SQL_C_DEFAULT. `expected` is the server's text of the value.
    void checkDefaultCType(SQLUSMALLINT column, CType c_type, bool use_default, const std::optional<std::string> & expected) {
        const auto c = [use_default] (SQLSMALLINT type) { return (use_default ? SQLSMALLINT{SQL_C_DEFAULT} : type); };
        switch (c_type) {
            case CType::Char:      break;
            case CType::Bit:       checkInteger<SQLCHAR>(column, c(SQL_C_BIT), expected); break;
            case CType::STinyInt:  checkInteger<SQLSCHAR>(column, c(SQL_C_STINYINT), expected); break;
            case CType::UTinyInt:  checkInteger<SQLCHAR>(column, c(SQL_C_UTINYINT), expected); break;
            case CType::SShort:    checkInteger<SQLSMALLINT>(column, c(SQL_C_SSHORT), expected); break;
            case CType::UShort:    checkInteger<SQLUSMALLINT>(column, c(SQL_C_USHORT), expected); break;
            case CType::SLong:     checkInteger<SQLINTEGER>(column, c(SQL_C_SLONG), expected); break;
            case CType::SBigInt:   checkInteger<SQLBIGINT>(column, c(SQL_C_SBIGINT), expected); break;
            case CType::UBigInt:   checkInteger<SQLUBIGINT>(column, c(SQL_C_UBIGINT), expected); break;
            case CType::Float:     checkFloat<SQLREAL>(column, c(SQL_C_FLOAT), expected); break;
            case CType::Double:    checkFloat<SQLDOUBLE>(column, c(SQL_C_DOUBLE), expected); break;
            case CType::Date:      checkStruct<SQL_DATE_STRUCT>(column, c(SQL_C_TYPE_DATE), expected, parseDate); break;
            case CType::Time:      checkStruct<SQL_TIME_STRUCT>(column, c(SQL_C_TYPE_TIME), expected, parseTime); break;
            case CType::Timestamp: checkStruct<SQL_TIMESTAMP_STRUCT>(column, c(SQL_C_TYPE_TIMESTAMP), expected, parseTimestamp); break;
            case CType::Guid:      checkGuid(column, c(SQL_C_GUID), expected); break;
        }
    }

    void checkText(const ResultCase & type_case, const std::optional<std::string> & actual, const std::optional<std::string> & server_text) {
        if (!server_text) {
            EXPECT_FALSE(actual.has_value()) << "text: " << *actual;
            return;
        }
        ASSERT_TRUE(actual.has_value()) << "text: SQL_NULL_DATA, server: " << *server_text;
        const auto expected = type_case.text.value_or(*server_text);
        if (type_case.numeric_text && type_case.c_type == CType::Float) {
            const auto expected_number = parseNumber<float>(expected);
            ASSERT_TRUE(expected_number.has_value()) << expected;
            EXPECT_EQ(parseNumber<float>(*actual), expected_number) << "text: " << *actual;
        }
        else if (type_case.numeric_text) {
            const auto expected_number = parseNumber<double>(expected);
            ASSERT_TRUE(expected_number.has_value()) << expected;
            EXPECT_EQ(parseNumber<double>(*actual), expected_number) << "text: " << *actual;
        }
        else if (type_case.decimal_text)
            EXPECT_EQ(withLeadingZero(*actual), withLeadingZero(expected));
        else if (type_case.c_type == CType::Guid)
            EXPECT_EQ(toLower(*actual), toLower(expected)); // ODBC does not define the case of the hexadecimal digits
        else
            EXPECT_EQ(*actual, expected);
    }

    std::optional<std::string> orig_local_tz{};
    bool tz_changed = false;
};

TEST_P(ResultFormat, GetData) {
    const auto & [format, type_case] = GetParam();

#ifdef _win_
    // The driver has its own C runtime on Windows, so the TZ of the test does not reach it.
    const bool date_or_time = (type_case.c_type == CType::Date || type_case.c_type == CType::Timestamp);
    if (format == row_binary && date_or_time && !machine_local_time_is_utc)
        GTEST_SKIP() << "RowBinaryWithNamesAndTypes gives the local time, and the local time zone is not UTC";
#endif

    if (type_case.probe) {
        try {
            singleStringQuery("SELECT toTypeName(" + type_case.expr + ")" + type_case.settings);
        }
        catch (const std::exception & ex) {
            if (!typeIsUnsupported(ex))
                throw;
            GTEST_SKIP() << "The server does not support the type: " << ex.what();
        }
    }

    // DateTime values of another time zone: RowBinaryWithNamesAndTypes gives them in the local time zone (UTC).
    const bool to_local_tz = (format == row_binary && type_case.c_type == CType::Timestamp);
    const std::string server_text = (to_local_tz ? "toString(toTimeZone(v, 'UTC'))"
        : type_case.null_without_nullable ? "if(isNull(v), NULL, toString(v))" : "toString(v)");

    // Columns, read with SQLGetData in this order:
    // 1. the server's text of the value; 2. the value, as SQL_C_CHAR; 3. the same value, as its default C type;
    // 4. the same value, as SQL_C_DEFAULT; 5. and 6. whether the value is NULL and the length of its text, as
    // integers, to check the text of column 1 with another conversion of the driver.
    auto query = fromUTF8<PTChar>(
        "SELECT " + server_text + " AS s, " + type_case.expr + " AS v, v AS v2, v AS v3, CAST(isNull(v) AS UInt8) AS n, "
        "CAST(length(ifNull(" + server_text + ", '')) AS Int64) AS s_length FORMAT " + format + type_case.settings);
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS));

    SQLSMALLINT sql_type = 0;
    {
        PTChar name[64] = {};
        SQLSMALLINT name_length = 0;
        SQLULEN column_size = 0;
        SQLSMALLINT decimal_digits = -1;
        SQLSMALLINT nullable = -1;
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLDescribeCol(
            hstmt, 2, ptcharCast(name), std::size(name), &name_length, &sql_type, &column_size, &decimal_digits, &nullable));

        EXPECT_EQ(toUTF8(name), "v");
        if (type_case.sql_type)
            EXPECT_EQ(sql_type, *type_case.sql_type);
        if (type_case.column_size)
            EXPECT_EQ(column_size, *type_case.column_size);
        EXPECT_EQ(decimal_digits, type_case.decimal_digits);
        if (type_case.nullable)
            EXPECT_EQ(nullable, (*type_case.nullable ? SQL_NULLABLE : SQL_NO_NULLS));
    }

    ODBC_CALL_ON_STMT_THROW(hstmt, SQLFetch(hstmt));

    const auto server_value = getCharData(1);
    const auto actual_text = getCharData(2);
    EXPECT_EQ(server_value.has_value(), !expectsNull(type_case));
    checkText(type_case, actual_text, server_value);

    // The value as the default C type, compared with the server's text of the value.
    std::optional<std::string> expected_value = server_value;
    if (type_case.c_type == CType::Bit && server_value)
        expected_value = (*server_value == "true" ? "1" : "0");
    checkDefaultCType(3, type_case.c_type, false, expected_value);

    // SQL_C_DEFAULT: an unsigned integer column is read as a signed C type, not as the unsigned C type that ODBC
    // defines, so that read is not checked.
    // The driver writes the size of the C type that it selects, so the read is done only when SQLDescribeCol reported
    // the expected SQL type. A character column of an unknown SQL type (Time beyond a day, #643; the 128-bit and
    // 256-bit integers, #418) is not read as SQL_C_DEFAULT either.
    const bool unsigned_integer = (type_case.c_type == CType::UTinyInt || type_case.c_type == CType::UShort || type_case.c_type == CType::UBigInt);
    const auto expected_sql_type = (type_case.c_type == CType::Time ? std::optional<SQLSMALLINT>{SQL_TYPE_TIME} : type_case.sql_type);
    if (expected_sql_type && sql_type == *expected_sql_type) {
        if (type_case.c_type == CType::Char)
            checkText(type_case, getCharData(4, SQL_C_DEFAULT), server_value);
        else if (!unsigned_integer)
            checkDefaultCType(4, type_case.c_type, true, expected_value);
    }

    SQLCHAR is_null = 2;
    ASSERT_TRUE(getData(5, SQL_C_UTINYINT, is_null));
    EXPECT_EQ(is_null, expectsNull(type_case) ? 1 : 0);
    SQLBIGINT server_text_length = -1;
    ASSERT_TRUE(getData(6, SQL_C_SBIGINT, server_text_length));
    EXPECT_EQ(static_cast<SQLBIGINT>(server_value.value_or("").size()), server_text_length);
}

INSTANTIATE_TEST_SUITE_P(
    TypeMapping,
    ResultFormat,
    ::testing::ValuesIn(makeParams()),
    [] (const auto & param_info) {
        return param_info.param.type_case.name + "_over_" + param_info.param.format;
    }
);

// The server takes a format name in any case and gives it back as the query wrote it, so the driver has to
// recognize its result formats in any case too (#769).
class ResultFormatNameCase
    : public ClientTestWithParamBase<std::string>
{
};

TEST_P(ResultFormatNameCase, ReadsResult) {
    auto query = fromUTF8<PTChar>("SELECT 42 AS n FORMAT " + GetParam());
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(query.data()), SQL_NTS));
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLFetch(hstmt));

    SQLINTEGER n = 0;
    SQLLEN indicator = 0;
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetData(hstmt, 1, SQL_C_SLONG, &n, sizeof(n), &indicator));
    EXPECT_EQ(n, 42);
    EXPECT_EQ(SQLFetch(hstmt), SQL_NO_DATA);
}

INSTANTIATE_TEST_SUITE_P(
    TypeMapping,
    ResultFormatNameCase,
    ::testing::Values("ODBCDriver2", "odbcdriver2", "ODBCDRIVER2", "RowBinaryWithNamesAndTypes", "rowbinarywithnamesandtypes"),
    [] (const auto & param_info) {
        return param_info.param;
    }
);

#include "driver/utils/type_info.h"
#include "driver/test/common_utils.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <ctime>
#include <optional>
#include <string>
#include <tuple>

class StringPong
    : public ::testing::Test
{
protected:
    template <typename T>
    inline void compare(const std::string & initial_str, const std::string & expected_str, bool case_sensitive = true) {
        T obj;
        value_manip::to_null(obj);
        value_manip::from_value<std::string>::template to_value<T>::convert(initial_str, obj);

        std::string resulting_str;
        value_manip::to_null(resulting_str);
        value_manip::from_value<T>::template to_value<std::string>::convert(obj, resulting_str);

        if (case_sensitive)
            ASSERT_STREQ(resulting_str.c_str(), expected_str.c_str());
        else
            ASSERT_STRCASEEQ(resulting_str.c_str(), expected_str.c_str());
    }
};

template <typename T>
class StringPongSymmetric
    : public StringPong
    , public ::testing::WithParamInterface<std::string>
{
protected:
    using DataType = T;
};

template <typename T>
class StringPongAsymmetric
    : public StringPong
    , public ::testing::WithParamInterface<std::tuple<std::string, std::string>>
{
protected:
    using DataType = T;
};

using StringPongGUIDSymmetric     = StringPongSymmetric<SQLGUID>;
using StringPongNumericSymmetric  = StringPongSymmetric<SQL_NUMERIC_STRUCT>;
using StringPongNumericAsymmetric = StringPongAsymmetric<SQL_NUMERIC_STRUCT>;

TEST_P(StringPongGUIDSymmetric,     Compare) { compare<DataType>(GetParam(), GetParam(), false/* case_sensitive */); }
TEST_P(StringPongNumericSymmetric,  Compare) { compare<DataType>(GetParam(), GetParam()); }
TEST_P(StringPongNumericAsymmetric, Compare) { compare<DataType>(std::get<0>(GetParam()), std::get<1>(GetParam())); }

INSTANTIATE_TEST_SUITE_P(TypeConversion, StringPongGUIDSymmetric,
    ::testing::Values(
        "00000000-0000-0000-0000-000000000000",
        "01020304-0506-0708-090A-0B0C0D0E0F00",
        "10203040-5060-7080-90A0-B0C0D0E0F000",
        "FFFFFFFF-FFFF-FFFF-FFFF-FFFFFFFFFFFF"
    )
);

INSTANTIATE_TEST_SUITE_P(TypeConversion, StringPongNumericSymmetric,
    ::testing::Values(
        "0",
        "12345",
        "-12345",
        "12345.6789",
        "-12345.6789",
        "12345.000000000000",
        "12345.001002003000",
        "10000000000000000000",
        "-10000000000000000000",
        ".00000000000000000001",
        "-.0000000000000000001",
        "9876543210987654321",
        ".9876543210987654321",
        "-9876543210987654321",
        "-.9876543210987654321",
        "9999999999999999999",
        "-9999999999999999999",
        ".9999999999999999999",
        "-.9999999999999999999",
        "18446744073709551615",
        "-18446744073709551615",
        ".18446744073709551615",
        "-.18446744073709551615"
    )
);

INSTANTIATE_TEST_SUITE_P(TypeConversion, StringPongNumericAsymmetric,
    ::testing::ValuesIn(std::initializer_list<std::tuple<std::string, std::string>>{
        { "0.", "0" },
        { "-0.", "0" },
        { "0.000", ".000" },
        { "-0.000", ".000" },
        { "0001.00001", "1.00001" },
        { "-0001.00001", "-1.00001" },
        { "000000.123", ".123" }
    })
);

using StringPongFloat32Symmetric = StringPongSymmetric<float>;
using StringPongFloat64Symmetric = StringPongSymmetric<double>;

TEST_P(StringPongFloat32Symmetric, Compare) { compare<DataType>(GetParam(), GetParam()); }
TEST_P(StringPongFloat64Symmetric, Compare) { compare<DataType>(GetParam(), GetParam()); }

INSTANTIATE_TEST_SUITE_P(TypeConversion, StringPongFloat32Symmetric,
    ::testing::Values(
        "0.1",
        "123.45679",
        "1e-07",
        "16777216",
        "3.4028235e+38"
    )
);

INSTANTIATE_TEST_SUITE_P(TypeConversion, StringPongFloat64Symmetric,
    ::testing::Values(
        "0",
        "-0",
        "42",
        "0.1",
        "123.456789123",
        "0.000001",
        "9.99e-07",
        "1e-07",
        "999000000000000000000",
        "1e+21",
        "1.7976931348623157e+308",
        "inf",
        "-inf"
    )
);

TEST(FloatToNumeric, Convert) {
    const auto convert = [] (auto value, SQLSCHAR scale) {
        SQL_NUMERIC_STRUCT numeric;
        value_manip::to_null(numeric);
        numeric.precision = 38;
        numeric.scale = scale;
        value_manip::from_value<decltype(value)>::template to_value<SQL_NUMERIC_STRUCT>::convert(value, numeric);

        std::string resulting_str;
        value_manip::to_null(resulting_str);
        value_manip::from_value<SQL_NUMERIC_STRUCT>::template to_value<std::string>::convert(numeric, resulting_str);
        return resulting_str;
    };

    EXPECT_EQ(convert(1e-7, 9), ".000000100");
    EXPECT_EQ(convert(1e-7f, 9), ".000000100");
    EXPECT_EQ(convert(1000000.0, 0), "1000000");
    EXPECT_EQ(convert(1e-300, 0), "0");
}

// A RowBinaryWithNamesAndTypes Date is the number of days since 1970-01-01, with no time zone. The parameter is the
// local time zone, as a POSIX TZ string, because the Microsoft C runtime does not know the IANA names.
class DateAsIntConversion
    : public ::testing::TestWithParam<std::string>
{
protected:
    virtual void SetUp() override {
        orig_local_tz = get_env_var("TZ");
        setLocalTimeZone(GetParam());
    }

    virtual void TearDown() override {
        setLocalTimeZone(orig_local_tz);
    }

private:
    static void setLocalTimeZone(const std::optional<std::string> & tz) {
        setEnvVar("TZ", tz);
#ifdef _win_
        _putenv_s("TZ", tz.value_or("").c_str());
        _tzset();
#else
        tzset(); // localtime_r() reads TZ again only after tzset()
#endif
    }

    std::optional<std::string> orig_local_tz{};
};

TEST_P(DateAsIntConversion, Convert) {
    struct Case {
        std::uint16_t days;
        SQL_DATE_STRUCT expected;
        std::string expected_str;
    };

    const Case cases[] = {
        {0,     {1970, 1, 1},  "1970-01-01"},
        {11016, {2000, 2, 29}, "2000-02-29"},
        {18263, {2020, 1, 2},  "2020-01-02"},
        {47540, {2100, 2, 28}, "2100-02-28"},
        {47541, {2100, 3, 1},  "2100-03-01"},
        {65535, {2149, 6, 6},  "2149-06-06"},
    };

    const std::string server_timezone = "UTC";

    for (const auto & c : cases) {
        WireTypeDateAsInt src(server_timezone);
        src.value = c.days;

        DataSourceType<DataSourceTypeId::Date> date;
        value_manip::from_value<WireTypeDateAsInt>::template to_value<decltype(date)>::convert(src, date);
        EXPECT_EQ(date.value.year, c.expected.year) << "days: " << c.days;
        EXPECT_EQ(date.value.month, c.expected.month) << "days: " << c.days;
        EXPECT_EQ(date.value.day, c.expected.day) << "days: " << c.days;

        std::string str;
        value_manip::to_null(str);
        value_manip::from_value<WireTypeDateAsInt>::template to_value<std::string>::convert(src, str);
        EXPECT_EQ(str, c.expected_str) << "days: " << c.days;
    }
}

INSTANTIATE_TEST_SUITE_P(TypeConversion, DateAsIntConversion,
    ::testing::Values(
        "UTC0",
        "EST5EDT",
        "PST8PDT",
        "JST-9"
    ),
    [] (const auto & param_info) {
        auto name = param_info.param;
        std::replace(name.begin(), name.end(), '-', '_');
        return name;
    }
);

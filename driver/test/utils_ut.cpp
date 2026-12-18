#include "driver/utils/sql_encoding.h"
#include "driver/utils/utils.h"
#include "driver/connection.h"

#include <gtest/gtest.h>

using values_t = std::set<std::string>;

class ParseToSet
    : public ::testing::TestWithParam<std::tuple<std::string, values_t>>
{
protected:
    inline void parse_and_compare(const std::string & value_list, const values_t & values_expected) {
        const auto values = parseCatalogFnVLArgs(value_list);

        // TODO: enable once gtest is upgraded
//      EXPECT_THAT(values, ElementsAreArray(values_expected));

        // TODO: remove this once gtest is upgraded
        EXPECT_EQ(values.size(), values_expected.size());
        for (const auto & value : values) {
            EXPECT_NE(values_expected.find(value), values_expected.end());
        }
    }
};

TEST_P(ParseToSet, Compare) { parse_and_compare(std::get<0>(GetParam()), std::get<1>(GetParam())); }

INSTANTIATE_TEST_SUITE_P(CatalogFnVLArgs, ParseToSet,
    ::testing::ValuesIn(std::initializer_list<std::tuple<std::string, values_t>>{
        { "", { "" } },
        { ",", { "" } },
        { " , '' , ' '", { "", " " } },
        { "TABLE,VIEW", { "TABLE", "VIEW" } },
        { "TABLE, VIEW", { "TABLE", "VIEW" } },
        { "'TABLE', 'VIEW'", { "TABLE", "VIEW" } },
        { "   TABLE   ,   VIEW   ", { "TABLE", "VIEW" } },
        { "   ,,   ,   VIEW   ", { "", "VIEW" } },
        { "'',TABLE,'VIEW'", { "", "TABLE", "VIEW" } },
        { ",TA\"BLE,', ,VIE,W, ,', ' , ,VIE,W, , ' ", { "", "TA\"BLE", ", ,VIE,W, ,", " , ,VIE,W, , " } }
    })
);

TEST(Escaping, EscapeForSQL) {
    for (const auto & pair : std::initializer_list<std::pair<std::string, std::string>>{
        { "", "" },
        { " ", " " },
        { "TABLE", "TABLE" },
        { "'", "\\'" },
        { "\\", "\\\\" },
        { " ' some \\x, \\' \\\\ value ' ", " \\' some \\\\x, \\\\\\' \\\\\\\\ value \\' " }
    }) {
        EXPECT_EQ(escapeForSQL(pair.first), pair.second);
    }
}

TEST(CatalogFnPattern, IsMatchAnything) {
    for (const auto & pair : std::initializer_list<std::pair<std::string, bool>>{
        { "", false },
        { " ", false },
        { "_", false },
        { " %", false },
        { "% ", false },
        { "%", true },
        { "%%%%%%", true },
        { "%_", false },
        { "_%", false },
        { "%_%", false },
        { " %%%%", false },
        { "%%%% ", false },
        { "A%", false },
        { "%A", false },
        { "%A%", false }
    }) {
        EXPECT_EQ(isMatchAnythingCatalogFnPatternArg(pair.first), pair.second);
    }
}

TEST(Escaping, ToSqlQuery)
{
    ASSERT_EQ(toSqlQueryValue(std::string("")), "''");
    ASSERT_EQ(toSqlQueryValue(std::string("foo")), "'foo'");
    ASSERT_EQ(toSqlQueryValue(std::string("foo'bar")), "'foo\\'bar'");
    ASSERT_EQ(toSqlQueryValue(std::optional<std::string>{"foo'bar"}), "'foo\\'bar'");
    ASSERT_EQ(toSqlQueryValue(bool{true}), "1");
    ASSERT_EQ(toSqlQueryValue(bool{false}), "0");
    ASSERT_EQ(toSqlQueryValue(int8_t{-42}), "-42");
    ASSERT_EQ(toSqlQueryValue(uint8_t{42}), "42");
    ASSERT_EQ(toSqlQueryValue(int16_t{-42}), "-42");
    ASSERT_EQ(toSqlQueryValue(uint16_t{42}), "42");
    ASSERT_EQ(toSqlQueryValue(int32_t{-42}), "-42");
    ASSERT_EQ(toSqlQueryValue(uint32_t{42}), "42");
    ASSERT_EQ(toSqlQueryValue(int64_t{-42}), "-42");
    ASSERT_EQ(toSqlQueryValue(uint64_t{42}), "42");
    ASSERT_EQ(toSqlQueryValue(std::optional<std::string>{}), "NULL");
    ASSERT_EQ(toSqlQueryValue(std::optional<int8_t>{}), "NULL");
    ASSERT_EQ(toSqlQueryValue(std::optional<uint8_t>{}), "NULL");
    ASSERT_EQ(toSqlQueryValue(std::optional<int16_t>{}), "NULL");
    ASSERT_EQ(toSqlQueryValue(std::optional<uint16_t>{}), "NULL");
    ASSERT_EQ(toSqlQueryValue(std::optional<int32_t>{}), "NULL");
    ASSERT_EQ(toSqlQueryValue(std::optional<uint32_t>{}), "NULL");
    ASSERT_EQ(toSqlQueryValue(std::optional<int64_t>{}), "NULL");
    ASSERT_EQ(toSqlQueryValue(std::optional<uint64_t>{}), "NULL");
}

TEST(MaskUrlPassword, MasksThePassword) {
    ASSERT_EQ(maskUrlPassword("https://user:secret@localhost:8443/"), "https://user:******@localhost:8443/");
    ASSERT_EQ(maskUrlPassword("http://user:secret@localhost:8123"), "http://user:******@localhost:8123");
    ASSERT_EQ(maskUrlPassword("https://user:secret@host:8443/db?x=1#f"), "https://user:******@host:8443/db?x=1#f");
    ASSERT_EQ(maskUrlPassword("HTTPS://user:secret@host"), "HTTPS://user:******@host");
    ASSERT_EQ(maskUrlPassword("user:secret@host:8443"), "user:******@host:8443");
    ASSERT_EQ(maskUrlPassword("https://:secret@host"), "https://:******@host");
    ASSERT_EQ(maskUrlPassword("https://user:p%40ss@host"), "https://user:******@host");
    // A ':' or an unencoded '@' in the password is masked too.
    ASSERT_EQ(maskUrlPassword("https://user:se:cr@et@host/"), "https://user:******@host/");
    ASSERT_EQ(maskUrlPassword("//user:secret@host/"), "//user:******@host/");
    // Poco::URI takes the text before the first ':' as the scheme, also when it is not a valid one.
    ASSERT_EQ(maskUrlPassword("1http://user:secret@host"), "1http://user:******@host");
}

TEST(MaskUrlPassword, KeepsAUrlWithoutPassword) {
    ASSERT_EQ(maskUrlPassword(""), "");
    ASSERT_EQ(maskUrlPassword("https://localhost:8443/"), "https://localhost:8443/");
    ASSERT_EQ(maskUrlPassword("https://user@localhost:8443/"), "https://user@localhost:8443/");
    ASSERT_EQ(maskUrlPassword("https://user:@localhost/"), "https://user:@localhost/");
    // An '@' after the authority is not user info.
    ASSERT_EQ(maskUrlPassword("https://host:8443/?user=a@b"), "https://host:8443/?user=a@b");
    ASSERT_EQ(maskUrlPassword("https://host:8443/path@x"), "https://host:8443/path@x");
    ASSERT_EQ(maskUrlPassword("https://host#a:b@c"), "https://host#a:b@c");
    // "://" counts only at the start: here it is in a query parameter.
    ASSERT_EQ(maskUrlPassword("?param_tag=build://revision:42@nightly"), "?param_tag=build://revision:42@nightly");
    ASSERT_EQ(maskUrlPassword("/path?x=build://revision:42@nightly"), "/path?x=build://revision:42@nightly");
}

TEST(LoggableValue, MasksSecrets) {
    ASSERT_EQ(loggableValue("PWD", "secret"), "******");
    ASSERT_EQ(loggableValue("Password", "secret"), "******");
    ASSERT_EQ(loggableValue("AccessToken", "secret"), "******");
    ASSERT_EQ(loggableValue("Password", ""), "");
    ASSERT_EQ(loggableValue("Url", "https://user:secret@localhost:8443/"), "https://user:******@localhost:8443/");
    ASSERT_EQ(loggableValue("uRL", "https://user:secret@localhost:8443/"), "https://user:******@localhost:8443/");
}

TEST(LoggableValue, KeepsOtherValues) {
    ASSERT_EQ(loggableValue("Url", "https://localhost:8443/?default_format=CSV"), "https://localhost:8443/?default_format=CSV");
    ASSERT_EQ(loggableValue("Database", "default"), "default");
    ASSERT_EQ(loggableValue("UID", "user"), "user");
}

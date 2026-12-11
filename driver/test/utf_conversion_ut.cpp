#include "driver/utils/conversion.h"
#include "driver/test/utf_conversion_ut_random_cases.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <initializer_list>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The driver's own conversion between UTF-8 (the text of the server) and UTF-16 (SQLWCHAR), in conversion_std.h.
// Each maximal subpart of an ill-formed UTF-8 sequence, and each unpaired UTF-16 surrogate, becomes U+FFFD (The
// Unicode Standard, section 3.9). The expected values come from Python's bytes.decode('utf-8', 'replace') and
// bytes.decode('utf-16-le', 'replace').
//
// U+FEFF (UTF-8 EF BB BF) is a character of the value, also at the start: the conversion does not remove it as a byte
// order mark (https://github.com/ClickHouse/clickhouse-odbc/issues/656).

namespace {

struct Case {
    std::string input;    // UTF-8 as bytes in hex, or UTF-16 as code units of 4 hex digits each
    std::string expected; // the same notation, for the other encoding
    bool ill_formed;
};

void PrintTo(const Case & value, std::ostream * os) {
    constexpr std::size_t head = 48;
    constexpr std::size_t tail = 24;
    if (value.input.size() <= head + tail)
        *os << '"' << value.input << '"';
    else
        *os << '"' << value.input.substr(0, head) << "..." << value.input.substr(value.input.size() - tail) << "\" ("
            << value.input.size() << " hex digits)";
}

std::string fromHex(std::string_view hex) {
    std::string bytes;
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2)
        bytes.push_back(static_cast<char>(std::stoi(std::string{hex.substr(i, 2)}, nullptr, 16)));
    return bytes;
}

std::u16string fromHex16(std::string_view hex) {
    std::u16string units;
    for (std::size_t i = 0; i + 3 < hex.size(); i += 4)
        units.push_back(static_cast<char16_t>(std::stoi(std::string{hex.substr(i, 4)}, nullptr, 16)));
    return units;
}

std::string repeat(std::string_view value, std::size_t count) {
    std::string result;
    for (std::size_t i = 0; i < count; ++i)
        result += value;
    return result;
}

template <std::size_t N>
std::vector<Case> cases(const std::pair<std::string_view, std::string_view> (&values)[N], bool ill_formed) {
    std::vector<Case> result;
    for (const auto & [input, expected] : values)
        result.push_back({ std::string{input}, std::string{expected}, ill_formed });
    return result;
}

std::vector<Case> join(std::initializer_list<std::vector<Case>> lists) {
    std::vector<Case> result;
    for (const auto & list : lists)
        result.insert(result.end(), list.begin(), list.end());
    return result;
}

// UTF-8 -> UTF-16.

constexpr std::pair<std::string_view, std::string_view> utf8_well_formed[] = {
    { "", "" },
    { "616263", "006100620063" },
    { "610062", "006100000062" },
    { "7F", "007F" },
    { "C280", "0080" },
    { "DFBF", "07FF" },
    { "E0A080", "0800" },
    { "ED9FBF", "D7FF" },
    { "EE8080", "E000" },
    { "EFBFBD", "FFFD" },
    { "EFBFBE", "FFFE" },
    { "EFBFBF", "FFFF" },
    { "F0908080", "D800DC00" },
    { "F09F9880", "D83DDE00" },
    { "F48FBFBF", "DBFFDFFF" },
    { "61EFBBBF62", "0061FEFF0062" },
    { "D09FD180D0B8D0B2D0B5D182", "041F04400438043204350442" },
    { "E6BCA2E5AD97", "6F225B57" },
};

constexpr std::pair<std::string_view, std::string_view> utf8_ill_formed[] = {
    // The Unicode Standard, Table 3-8, and the examples after it (section 3.9).
    { "61F18080E180C262806380BF64", "0061FFFDFFFDFFFD0062FFFD0063FFFDFFFD0064" },
    { "C0AFE080BFF0818241", "FFFDFFFDFFFDFFFDFFFDFFFDFFFDFFFD0041" },
    { "EDA080EDBFBFEDAF41", "FFFDFFFDFFFDFFFDFFFDFFFDFFFDFFFD0041" },
    { "F4919293FF4180BF42", "FFFDFFFDFFFDFFFDFFFD0041FFFDFFFD0042" },
    { "E180E2F09192F1BF41", "FFFDFFFDFFFDFFFD0041" },
    // The 5-byte and 6-byte forms of the old UTF-8 definition.
    { "F888808080", "FFFDFFFDFFFDFFFDFFFD" },
    { "FC8480808080", "FFFDFFFDFFFDFFFDFFFDFFFD" },
    // Bytes that never start a sequence: continuation bytes, C0, C1, F5..FF.
    { "80", "FFFD" },
    { "BF", "FFFD" },
    { "8080", "FFFDFFFD" },
    { "C0", "FFFD" },
    { "C1", "FFFD" },
    { "F5", "FFFD" },
    { "F7", "FFFD" },
    { "F8", "FFFD" },
    { "FB", "FFFD" },
    { "FC", "FFFD" },
    { "FD", "FFFD" },
    { "FE", "FFFD" },
    { "FF", "FFFD" },
    { "61FF62", "0061FFFD0062" },
    // Overlong forms.
    { "C080", "FFFDFFFD" },
    { "C0AF", "FFFDFFFD" },
    { "C1BF", "FFFDFFFD" },
    { "E080AF", "FFFDFFFDFFFD" },
    { "E09FBF", "FFFDFFFDFFFD" },
    { "F08080AF", "FFFDFFFDFFFDFFFD" },
    { "F08FBFBF", "FFFDFFFDFFFDFFFD" },
    // Encoded surrogates.
    { "EDA080", "FFFDFFFDFFFD" },
    { "EDBFBF", "FFFDFFFDFFFD" },
    { "EDAFBFEDB080", "FFFDFFFDFFFDFFFDFFFDFFFD" },
    { "61EDA08062", "0061FFFDFFFDFFFD0062" },
    // Above U+10FFFF.
    { "F4908080", "FFFDFFFDFFFDFFFD" },
    { "F5808080", "FFFDFFFDFFFDFFFD" },
    { "F7BFBFBF", "FFFDFFFDFFFDFFFD" },
    // A valid prefix that a wrong byte ends: one U+FFFD for the prefix, then the wrong byte starts again.
    { "C328", "FFFD0028" },
    { "61C32862", "0061FFFD00280062" },
    { "E28261", "FFFD0061" },
    { "F09F9861", "FFFD0061" },
    { "E282C3A9", "FFFD00E9" },
    { "F09FC3A9", "FFFD00E9" },
    { "C2C0", "FFFDFFFD" },
    { "C27F", "FFFD007F" },
    { "E0C0", "FFFDFFFD" },
    { "ED7F", "FFFD007F" },
    { "F0C0", "FFFDFFFD" },
    { "F47F", "FFFD007F" },
    { "EFBB61", "FFFD0061" },
    // An incomplete sequence at the end.
    { "C2", "FFFD" },
    { "E2", "FFFD" },
    { "F0", "FFFD" },
    { "F09F", "FFFD" },
    { "61C3", "0061FFFD" },
    { "61E282", "0061FFFD" },
    { "61F09F98", "0061FFFD" },
};

// Values longer than 1 KiB: a multi-byte form or an ill-formed sequence at each position around 1 KiB, at the end, and
// in long values of one character.
std::vector<Case> longUTF8Cases() {
    constexpr struct {
        std::string_view utf8;
        std::string_view utf16;
        bool ill_formed;
    } middles[] = {
        { "C3A9", "00E9", false },
        { "E6BCA2", "6F22", false },
        { "F09F9880", "D83DDE00", false },
        { "F09F98", "FFFD", true },
        { "FF", "FFFD", true },
    };

    std::vector<Case> result;
    for (std::size_t prefix = 1018; prefix <= 1026; ++prefix) {
        for (const auto & middle : middles) {
            result.push_back({
                repeat("61", prefix) + std::string{middle.utf8} + "62",
                repeat("0061", prefix) + std::string{middle.utf16} + "0062",
                middle.ill_formed
            });
        }
    }

    const std::vector<Case> others = {
        { repeat("61", 1022) + "E282AC62", repeat("0061", 1022) + "20AC0062", false },
        { repeat("D09F", 700), repeat("041F", 700), false },
        { repeat("F09F9880", 300) + "61", repeat("D83DDE00", 300) + "0061", false },
        { repeat("61", 1023) + "F09F9862" + repeat("61", 100), repeat("0061", 1023) + "FFFD0062" + repeat("0061", 100), true },
        { repeat("61", 1500) + "E2", repeat("0061", 1500) + "FFFD", true },
        { repeat("61FF", 600), repeat("0061FFFD", 600), true },
    };
    result.insert(result.end(), others.begin(), others.end());
    return result;
}

std::vector<Case> allUTF8Cases() {
    return join({
        cases(utf8_well_formed, false),
        cases(utf8_ill_formed, true),
        cases(random_utf8_well_formed, false),
        cases(random_utf8_ill_formed, true),
        longUTF8Cases(),
    });
}

// UTF-16 -> UTF-8.

constexpr std::pair<std::string_view, std::string_view> utf16_well_formed[] = {
    { "", "" },
    { "006100620063", "616263" },
    { "006100000062", "610062" },
    { "007F", "7F" },
    { "0080", "C280" },
    { "07FF", "DFBF" },
    { "0800", "E0A080" },
    { "D7FF", "ED9FBF" },
    { "E000", "EE8080" },
    { "FFFD", "EFBFBD" },
    { "FFFE", "EFBFBE" },
    { "FFFF", "EFBFBF" },
    { "D800DC00", "F0908080" },
    { "D83DDE00", "F09F9880" },
    { "DBFFDFFF", "F48FBFBF" },
    { "0061FEFF0062", "61EFBBBF62" },
    { "041F04400438043204350442", "D09FD180D0B8D0B2D0B5D182" },
    { "6F225B57", "E6BCA2E5AD97" },
};

constexpr std::pair<std::string_view, std::string_view> utf16_ill_formed[] = {
    // Unpaired surrogates.
    { "D800", "EFBFBD" },
    { "DBFF", "EFBFBD" },
    { "DC00", "EFBFBD" },
    { "DFFF", "EFBFBD" },
    { "0061D8000062", "61EFBFBD62" },
    { "0061DC000062", "61EFBFBD62" },
    { "D83D0078", "EFBFBD78" },
    // A high surrogate at the end.
    { "0061D800", "61EFBFBD" },
    { "0061D83D", "61EFBFBD" },
    // A high surrogate before a unit that is not a low surrogate, and a low surrogate before a high surrogate.
    { "D800D800DC00", "EFBFBDF0908080" },
    { "D800D800", "EFBFBDEFBFBD" },
    { "D800DBFF", "EFBFBDEFBFBD" },
    { "D800E000", "EFBFBDEE8080" },
    { "DC00D800", "EFBFBDEFBFBD" },
    { "DC00DC00", "EFBFBDEFBFBD" },
    { "D7FFDC00", "ED9FBFEFBFBD" },
};

// Values that start with U+FEFF.

constexpr std::pair<std::string_view, std::string_view> utf8_leading_feff[] = {
    { "EFBBBF", "FEFF" },
    { "EFBBBF61", "FEFF0061" },
    { "EFBBBFEFBBBF61", "FEFFFEFF0061" },
};

constexpr std::pair<std::string_view, std::string_view> utf16_leading_feff[] = {
    { "FEFF", "EFBBBF" },
    { "FEFF0061", "EFBBBF61" },
    { "FEFFFEFF0061", "EFBBBFEFBBBF61" },
};

// Values longer than 1 KiB (of input or of output): a multi-byte form, a surrogate pair or an unpaired surrogate at
// each position around 1 KiB of output (a converter can write its output in blocks of that size), at the end, and in
// long values of one character.
std::vector<Case> longUTF16Cases() {
    constexpr struct {
        std::string_view utf16;
        std::string_view utf8;
        bool ill_formed;
    } middles[] = {
        { "00E9", "C3A9", false },
        { "6F22", "E6BCA2", false },
        { "D83DDE00", "F09F9880", false },
        { "D800", "EFBFBD", true },
    };

    std::vector<Case> result;
    for (std::size_t prefix = 1018; prefix <= 1026; ++prefix) {
        for (const auto & middle : middles) {
            result.push_back({
                repeat("0061", prefix) + std::string{middle.utf16} + "0062",
                repeat("61", prefix) + std::string{middle.utf8} + "62",
                middle.ill_formed
            });
        }
    }

    const std::vector<Case> others = {
        { repeat("0061", 1023) + "D83DDE000062", repeat("61", 1023) + "F09F988062", false },
        { repeat("0061", 1023) + "00E920AC", repeat("61", 1023) + "C3A9E282AC", false },
        { repeat("6F22", 700), repeat("E6BCA2", 700), false },
        { repeat("0061", 1023) + "D8000062", repeat("61", 1023) + "EFBFBD62", true },
        { repeat("0061", 1500) + "D83D", repeat("61", 1500) + "EFBFBD", true },
        { repeat("DC00", 400), repeat("EFBFBD", 400), true },
    };
    result.insert(result.end(), others.begin(), others.end());
    return result;
}

} // namespace

class UTFConversionTest : public ::testing::TestWithParam<Case> {};

class DriverFromUTF8 : public UTFConversionTest {};

TEST_P(DriverFromUTF8, ToChar16) {
    EXPECT_EQ(fromUTF8<char16_t>(fromHex(GetParam().input)), fromHex16(GetParam().expected));
}

INSTANTIATE_TEST_SUITE_P(WellFormed, DriverFromUTF8, ::testing::ValuesIn(cases(utf8_well_formed, false)));
INSTANTIATE_TEST_SUITE_P(IllFormed, DriverFromUTF8, ::testing::ValuesIn(cases(utf8_ill_formed, true)));
INSTANTIATE_TEST_SUITE_P(RandomWellFormed, DriverFromUTF8, ::testing::ValuesIn(cases(random_utf8_well_formed, false)));
INSTANTIATE_TEST_SUITE_P(RandomIllFormed, DriverFromUTF8, ::testing::ValuesIn(cases(random_utf8_ill_formed, true)));
INSTANTIATE_TEST_SUITE_P(Long, DriverFromUTF8, ::testing::ValuesIn(longUTF8Cases()));
INSTANTIATE_TEST_SUITE_P(LeadingFEFF, DriverFromUTF8, ::testing::ValuesIn(cases(utf8_leading_feff, false)));

class DriverToUTF8 : public UTFConversionTest {};

// With a length, and with SQL_NTS: then the conversion ends at the first U+0000. Only U+0000 has a 00 byte in UTF-8,
// so the expected value for SQL_NTS ends at the first 00 byte.
template <typename CharType>
void checkToUTF8(const Case & value) {
    const auto units = fromHex16(value.input);
    const std::basic_string<CharType> input(units.begin(), units.end());
    const auto expected = fromHex(value.expected);
    EXPECT_EQ(toUTF8(input.data(), static_cast<SQLLEN>(input.size())), expected);

    const auto input_nts = input.substr(0, input.find(CharType{}));
    EXPECT_EQ(toUTF8(input_nts.c_str(), SQL_NTS), expected.substr(0, expected.find('\0'))) << "SQL_NTS";
}

TEST_P(DriverToUTF8, FromChar16) {
    checkToUTF8<char16_t>(GetParam());
}

#if defined(_WIN32)
// On Windows, SQLWCHAR is wchar_t: the driver converts the text of the application with toUTF8(const wchar_t *, ...).
TEST_P(DriverToUTF8, FromWChar) {
    checkToUTF8<wchar_t>(GetParam());
}
#endif

INSTANTIATE_TEST_SUITE_P(WellFormed, DriverToUTF8, ::testing::ValuesIn(cases(utf16_well_formed, false)));
INSTANTIATE_TEST_SUITE_P(IllFormed, DriverToUTF8, ::testing::ValuesIn(cases(utf16_ill_formed, true)));
INSTANTIATE_TEST_SUITE_P(RandomWellFormed, DriverToUTF8, ::testing::ValuesIn(cases(random_utf16_well_formed, false)));
INSTANTIATE_TEST_SUITE_P(RandomIllFormed, DriverToUTF8, ::testing::ValuesIn(cases(random_utf16_ill_formed, true)));
INSTANTIATE_TEST_SUITE_P(Long, DriverToUTF8, ::testing::ValuesIn(longUTF16Cases()));
INSTANTIATE_TEST_SUITE_P(LeadingFEFF, DriverToUTF8, ::testing::ValuesIn(cases(utf16_leading_feff, false)));

// SQL_C_CHAR: the driver gives the UTF-8 bytes to the application, and takes them from it, with no change.
class DriverNarrowUTF8 : public UTFConversionTest {};

TEST_P(DriverNarrowUTF8, FromUTF8) {
    const auto bytes = fromHex(GetParam().input);
    EXPECT_EQ(fromUTF8<char>(bytes), bytes);
}

TEST_P(DriverNarrowUTF8, ToUTF8) {
    const auto bytes = fromHex(GetParam().input);
    EXPECT_EQ(toUTF8(bytes.data(), static_cast<SQLLEN>(bytes.size())), bytes);
    EXPECT_EQ(toUTF8(bytes.c_str(), SQL_NTS), bytes) << "SQL_NTS";
}

INSTANTIATE_TEST_SUITE_P(LeadingFEFF, DriverNarrowUTF8, ::testing::ValuesIn(cases(utf8_leading_feff, false)));

// The driver converts all values of a result set with one conversion context. A value does not change the result of
// the values after it.
TEST(DriverFromUTF8WithOneContext, WellFormedValues) {
    UnicodeConversionContext context;
    for (const auto & value : allUTF8Cases()) {
        if (value.ill_formed)
            continue;

        SCOPED_TRACE(::testing::PrintToString(value));
        EXPECT_EQ(fromUTF8<char16_t>(fromHex(value.input), context), fromHex16(value.expected));
    }
}

TEST(DriverFromUTF8WithOneContext, AllValues) {
    UnicodeConversionContext context;
    for (const auto & value : allUTF8Cases()) {
        SCOPED_TRACE(::testing::PrintToString(value));
        EXPECT_EQ(fromUTF8<char16_t>(fromHex(value.input), context), fromHex16(value.expected));
    }
}

// A sequence that two values split: each part is ill-formed on its own.
TEST(DriverFromUTF8WithOneContext, SplitSequence) {
    constexpr std::pair<std::string_view, std::string_view> values[] = {
        { "61E282", "0061FFFD" },
        { "AC62", "FFFD0062" },
        { "F09F", "FFFD" },
        { "9880", "FFFDFFFD" },
        { "C3", "FFFD" },
        { "A9", "FFFD" },
    };

    UnicodeConversionContext context;
    for (const auto & [input, expected] : values) {
        SCOPED_TRACE(input);
        EXPECT_EQ(fromUTF8<char16_t>(fromHex(input), context), fromHex16(expected));
    }
}

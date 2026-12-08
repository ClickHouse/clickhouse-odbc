#include "driver/utils/conversion.h"
#include "driver/utils/utf_convert.h"

#include <gtest/gtest.h>

#include <cwchar>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

// The expected values are from The Unicode Standard, section 3.9 (Table 3-7, Table 3-8, "U+FFFD Substitution of
// Maximal Subparts"). Python's `bytes.decode('utf-8', 'replace')` and `bytes.decode('utf-16-le', 'replace')`
// give the same results.

namespace {

std::string fromHex(const std::string & hex) {
    std::string bytes;
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2)
        bytes.push_back(static_cast<char>(std::stoi(hex.substr(i, 2), nullptr, 16)));
    return bytes;
}

// An independent UTF-16 encoder for the expected values: code points are Unicode scalar values.
std::u16string encodeUTF16(const std::u32string & code_points) {
    std::u16string units;
    for (auto code_point : code_points) {
        if (code_point < 0x10000) {
            units.push_back(static_cast<char16_t>(code_point));
        }
        else {
            units.push_back(static_cast<char16_t>(0xD800 | ((code_point - 0x10000) >> 10)));
            units.push_back(static_cast<char16_t>(0xDC00 | ((code_point - 0x10000) & 0x3FF)));
        }
    }
    return units;
}

constexpr char32_t FFFD = 0xFFFD;

} // namespace

class DecodeUTF8
    : public ::testing::TestWithParam<std::tuple<std::string, std::u32string>> // UTF-8 bytes in hex, expected code points
{
};

TEST_P(DecodeUTF8, ToUTF32) {
    const auto & [hex, expected] = GetParam();
    EXPECT_EQ(utf::utf8ToUTF32(fromHex(hex)), expected);
}

TEST_P(DecodeUTF8, ToUTF16) {
    const auto & [hex, expected] = GetParam();
    EXPECT_EQ(utf::utf8ToUTF16(fromHex(hex)), encodeUTF16(expected));
}

// The driver's own conversion (conversion_icu.h with ICU, conversion_std.h without ICU) gives the same result for
// these values.
TEST_P(DecodeUTF8, DriverFromUTF8) {
    const auto & [hex, expected] = GetParam();
    EXPECT_EQ(fromUTF8<char16_t>(fromHex(hex)), encodeUTF16(expected));
}

INSTANTIATE_TEST_SUITE_P(WellFormed, DecodeUTF8,
    ::testing::ValuesIn(std::initializer_list<std::tuple<std::string, std::u32string>>{
        { "", {} },
        { "616263", { 'a', 'b', 'c' } },
        { "610062", { 'a', 0, 'b' } },
        { "7F", { 0x7F } },
        { "C280", { 0x80 } },
        { "DFBF", { 0x7FF } },
        { "E0A080", { 0x800 } },
        { "ED9FBF", { 0xD7FF } },
        { "EE8080", { 0xE000 } },
        { "EFBFBD", { 0xFFFD } },
        { "EFBFBE", { 0xFFFE } },
        { "EFBFBF", { 0xFFFF } },
        { "F0908080", { 0x10000 } },
        { "F09F9880", { 0x1F600 } },
        { "F48FBFBF", { 0x10FFFF } },
        { "D09FD180D0B8D0B2D0B5D182", { 0x41F, 0x440, 0x438, 0x432, 0x435, 0x442 } },
        { "E6BCA2E5AD97", { 0x6F22, 0x5B57 } }
    })
);

INSTANTIATE_TEST_SUITE_P(IllFormed, DecodeUTF8,
    ::testing::ValuesIn(std::initializer_list<std::tuple<std::string, std::u32string>>{
        // The Unicode Standard, Table 3-8, and the examples after it (section 3.9).
        { "61F18080E180C262806380BF64", { 'a', FFFD, FFFD, FFFD, 'b', FFFD, 'c', FFFD, FFFD, 'd' } },
        { "C0AFE080BFF0818241", { FFFD, FFFD, FFFD, FFFD, FFFD, FFFD, FFFD, FFFD, 'A' } },
        { "EDA080EDBFBFEDAF41", { FFFD, FFFD, FFFD, FFFD, FFFD, FFFD, FFFD, FFFD, 'A' } },
        { "F4919293FF4180BF42", { FFFD, FFFD, FFFD, FFFD, FFFD, 'A', FFFD, FFFD, 'B' } },
        { "E180E2F09192F1BF41", { FFFD, FFFD, FFFD, FFFD, 'A' } },

        // The 5-byte and 6-byte forms of the old UTF-8 definition.
        { "F888808080", { FFFD, FFFD, FFFD, FFFD, FFFD } },
        { "FC8480808080", { FFFD, FFFD, FFFD, FFFD, FFFD, FFFD } },

        // Bytes that never start a sequence: continuation bytes, C0, C1, F5..FF.
        { "80", { FFFD } },
        { "BF", { FFFD } },
        { "8080", { FFFD, FFFD } },
        { "C0", { FFFD } },
        { "C1", { FFFD } },
        { "F5", { FFFD } },
        { "FEFF", { FFFD, FFFD } },
        { "61FF62", { 'a', FFFD, 'b' } },

        // Overlong forms.
        { "C0AF", { FFFD, FFFD } },
        { "C1BF", { FFFD, FFFD } },
        { "E080AF", { FFFD, FFFD, FFFD } },
        { "E09FBF", { FFFD, FFFD, FFFD } },
        { "F08080AF", { FFFD, FFFD, FFFD, FFFD } },
        { "F08FBFBF", { FFFD, FFFD, FFFD, FFFD } },

        // Encoded surrogates (CESU-8).
        { "EDA080", { FFFD, FFFD, FFFD } },
        { "EDBFBF", { FFFD, FFFD, FFFD } },
        { "61EDA08062", { 'a', FFFD, FFFD, FFFD, 'b' } },

        // Above U+10FFFF.
        { "F4908080", { FFFD, FFFD, FFFD, FFFD } },
        { "F5808080", { FFFD, FFFD, FFFD, FFFD } },

        // A valid prefix that a wrong byte ends: one U+FFFD for the prefix, then the wrong byte is decoded again.
        { "C328", { FFFD, '(' } },
        { "61C32862", { 'a', FFFD, '(', 'b' } },
        { "E28261", { FFFD, 'a' } },
        { "F09F9861", { FFFD, 'a' } },
        { "E282C3A9", { FFFD, 0xE9 } },
        { "F09FC3A9", { FFFD, 0xE9 } },
        { "C2C0", { FFFD, FFFD } },
        { "C27F", { FFFD, 0x7F } },
        { "E0C0", { FFFD, FFFD } },
        { "ED7F", { FFFD, 0x7F } },
        { "F0C0", { FFFD, FFFD } },
        { "F47F", { FFFD, 0x7F } },
        { "E282C0", { FFFD, FFFD } },
        { "E2827F", { FFFD, 0x7F } },
        { "F09080C0", { FFFD, FFFD } },
        { "F090807F", { FFFD, 0x7F } },

        // An incomplete sequence at the end.
        { "61C3", { 'a', FFFD } },
        { "61E282", { 'a', FFFD } },
        { "61F09F98", { 'a', FFFD } },
        { "61FF62E282", { 'a', FFFD, 'b', FFFD } }
    })
);

class EncodeUTF16
    : public ::testing::TestWithParam<std::tuple<std::u16string, std::string>> // UTF-16 code units, expected UTF-8 in hex
{
};

TEST_P(EncodeUTF16, ToUTF8) {
    const auto & [units, hex] = GetParam();
    EXPECT_EQ(utf::utf16ToUTF8(units.data(), units.size()), fromHex(hex));
}

TEST_P(EncodeUTF16, ToUTF8FromUnsignedShort) {
    const auto & [units, hex] = GetParam();
    const std::vector<unsigned short> sql_wchars(units.begin(), units.end());
    EXPECT_EQ(utf::utf16ToUTF8(sql_wchars.data(), sql_wchars.size()), fromHex(hex));
}

// The driver's own conversion (conversion_icu.h with ICU, conversion_std.h without ICU) gives the same result for
// these values.
TEST_P(EncodeUTF16, DriverToUTF8) {
    const auto & [units, hex] = GetParam();
    EXPECT_EQ(toUTF8(units.data(), static_cast<SQLLEN>(units.size())), fromHex(hex));
}

#if !defined(WORKAROUND_USE_ICU) && WCHAR_MAX <= 0xFFFF
// Windows: wchar_t holds UTF-16 code units.
TEST_P(EncodeUTF16, DriverToUTF8FromWChar) {
    const auto & [units, hex] = GetParam();
    const std::wstring src(units.begin(), units.end());
    EXPECT_EQ(toUTF8(src.c_str(), static_cast<SQLLEN>(src.size())), fromHex(hex));
}
#endif

INSTANTIATE_TEST_SUITE_P(WellFormed, EncodeUTF16,
    ::testing::ValuesIn(std::initializer_list<std::tuple<std::u16string, std::string>>{
        { std::u16string{}, "" },
        { { 'a', 'b', 'c' }, "616263" },
        { { 'a', 0, 'b' }, "610062" },
        { { 0x7F }, "7F" },
        { { 0x80 }, "C280" },
        { { 0x7FF }, "DFBF" },
        { { 0x800 }, "E0A080" },
        { { 0xD7FF }, "ED9FBF" },
        { { 0xE000 }, "EE8080" },
        { { 0xFFFF }, "EFBFBF" },
        { { 0xD800, 0xDC00 }, "F0908080" },
        { { 0xD83D, 0xDE00 }, "F09F9880" },
        { { 0xDBFF, 0xDFFF }, "F48FBFBF" }
    })
);

INSTANTIATE_TEST_SUITE_P(UnpairedSurrogates, EncodeUTF16,
    ::testing::ValuesIn(std::initializer_list<std::tuple<std::u16string, std::string>>{
        { { 0xD800 }, "EFBFBD" },
        { { 0xDFFF }, "EFBFBD" },
        { { 'a', 0xD800 }, "61EFBFBD" },
        { { 'a', 0xD800, 'b' }, "61EFBFBD62" },
        { { 'a', 0xDC00, 'b' }, "61EFBFBD62" },
        { { 0xDC00, 0xD800 }, "EFBFBDEFBFBD" },
        { { 0xDC00, 0xDC00 }, "EFBFBDEFBFBD" },
        { { 0xD7FF, 0xDC00 }, "ED9FBFEFBFBD" },
        { { 0xD800, 0xDBFF }, "EFBFBDEFBFBD" },
        { { 0xD800, 0xE000 }, "EFBFBDEE8080" },
        { { 0xD800, 0xD800, 0xDC00 }, "EFBFBDF0908080" },
        { { 0xD800, 0xDC00, 0xDC00 }, "F0908080EFBFBD" }
    })
);

class EncodeUTF32
    : public ::testing::TestWithParam<std::tuple<std::u32string, std::string>> // Code points, expected UTF-8 in hex
{
};

TEST_P(EncodeUTF32, ToUTF8) {
    const auto & [code_points, hex] = GetParam();
    EXPECT_EQ(utf::utf32ToUTF8(code_points.data(), code_points.size()), fromHex(hex));
}

#if !defined(WORKAROUND_USE_ICU) && WCHAR_MAX > 0xFFFF
// Linux and macOS: wchar_t holds UTF-32 code units.
TEST_P(EncodeUTF32, DriverToUTF8FromWChar) {
    const auto & [code_points, hex] = GetParam();
    std::wstring src;
    for (auto code_point : code_points)
        src.push_back(static_cast<wchar_t>(code_point));
    EXPECT_EQ(toUTF8(src.c_str(), static_cast<SQLLEN>(src.size())), fromHex(hex));
}
#endif

INSTANTIATE_TEST_SUITE_P(All, EncodeUTF32,
    ::testing::ValuesIn(std::initializer_list<std::tuple<std::u32string, std::string>>{
        { std::u32string{}, "" },
        { { 'a', 0, 'b' }, "610062" },
        { { 0x7F, 0x80 }, "7FC280" },
        { { 0x7FF, 0x800 }, "DFBFE0A080" },
        { { 0xFFFF, 0x10000 }, "EFBFBFF0908080" },
        { { 0x1F600 }, "F09F9880" },
        { { 0x10FFFF }, "F48FBFBF" },

        // Not Unicode scalar values.
        { { 0xD800 }, "EFBFBD" },
        { { 0xDFFF }, "EFBFBD" },
        { { 'a', 0x110000, 'b' }, "61EFBFBD62" },
        { { 0xFFFFFFFF }, "EFBFBD" }
    })
);

// wchar_t holds UTF-16 code units on Windows, and UTF-32 code units on Linux and macOS.
TEST(UTFConvert, WideToUTF8) {
    const std::wstring src = L"a\u00E9\u6F22\U0001F600";
    EXPECT_EQ(utf::wideToUTF8(src.data(), src.size()), fromHex("61C3A9E6BCA2F09F9880"));
}

// A view that ends inside a sequence. The byte after the view (0xAC) would complete U+20AC, so a decoder that reads
// past the view gives U+20AC.
TEST(UTFConvert, IncompleteSequenceAtEndOfView) {
    const std::string_view euro_sign_prefix("\xE2\x82\xAC", 2);
    EXPECT_EQ(utf::utf8ToUTF32(euro_sign_prefix), std::u32string{ FFFD });
    EXPECT_EQ(utf::utf8ToUTF16(euro_sign_prefix), std::u16string{ u'\xFFFD' });
}

// The UTF-8 encoder writes into a 1 KiB block and appends each full block to the result. A code point of each
// UTF-8 length, at each position near the end of the first block, comes out whole.
TEST(UTFConvert, EncodeAcrossBlockBoundary) {
    const std::vector<std::tuple<char32_t, std::string>> characters = {
        { 0x00E9, "C3A9" },
        { 0x6F22, "E6BCA2" },
        { 0x1F600, "F09F9880" },
    };

    for (const auto & [code_point, hex] : characters) {
        for (std::size_t prefix = 1000; prefix <= 1040; ++prefix) {
            SCOPED_TRACE("UTF-8 " + hex + " after " + std::to_string(prefix) + " ASCII characters");
            const std::u32string code_points = std::u32string(prefix, U'a') + code_point + U'b';
            const std::string expected = std::string(prefix, 'a') + fromHex(hex) + "b";

            const auto utf16 = encodeUTF16(code_points);
            EXPECT_EQ(utf::utf16ToUTF8(utf16.data(), utf16.size()), expected);
            EXPECT_EQ(utf::utf32ToUTF8(code_points.data(), code_points.size()), expected);
        }
    }
}

#if !defined(WORKAROUND_USE_ICU)
TEST(UTFConvert, WideCharToUTF8) {
    const std::wstring src = L"a\u00E9\u6F22\U0001F600";
    EXPECT_EQ(toUTF8(src.c_str()), fromHex("61C3A9E6BCA2F09F9880"));
    EXPECT_EQ(toUTF8(src.c_str(), 2), fromHex("61C3A9"));
}
#endif

// Every Unicode scalar value survives UTF-32 -> UTF-8 -> UTF-32 and UTF-8 -> UTF-16 -> UTF-8.
TEST(UTFConvert, RoundTripAllScalarValues) {
    std::u32string code_points;
    for (char32_t code_point = 0; code_point <= 0x10FFFF; ++code_point) {
        if (code_point < 0xD800 || code_point > 0xDFFF)
            code_points.push_back(code_point);
    }
    ASSERT_EQ(code_points.size(), 0x110000u - 0x800u);

    // EXPECT_TRUE, not EXPECT_EQ: on a failure, gtest would print the whole strings.
    const auto utf8 = utf::utf32ToUTF8(code_points.data(), code_points.size());
    ASSERT_EQ(utf8.size(), 0x80u * 1 + 0x780u * 2 + (0x10000u - 0x800u - 0x800u) * 3 + 0x100000u * 4);
    EXPECT_TRUE(utf::utf8ToUTF32(utf8) == code_points);

    const auto utf16 = utf::utf8ToUTF16(utf8);
    EXPECT_TRUE(utf16 == encodeUTF16(code_points));
    EXPECT_TRUE(utf::utf16ToUTF8(utf16.data(), utf16.size()) == utf8);
}

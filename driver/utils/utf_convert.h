#pragma once

// UTF-8 <-> UTF-16 and UTF-8 <-> UTF-32 conversions, with no ICU and no std::wstring_convert
// (deprecated in C++17, removed in C++26).
//
// Ill-formed input does not cause an error. Each maximal subpart of an ill-formed UTF-8 sequence,
// each unpaired UTF-16 surrogate, and each UTF-32 value that is not a Unicode scalar value becomes
// U+FFFD REPLACEMENT CHARACTER (The Unicode Standard, section 3.9, "U+FFFD Substitution of Maximal
// Subparts"). ICU's converters substitute in the same way. A byte order mark is not removed.

#include <cstddef>
#include <string>
#include <string_view>

namespace utf {

inline constexpr char32_t replacement_character = 0xFFFD;

// Calls `emit(char32_t)` for each code point in `src`, in order.
// Only well-formed sequences are decoded (The Unicode Standard, Table 3-7); everything else becomes
// one U+FFFD per maximal subpart.
template <typename Emit>
inline void decodeUTF8(std::string_view src, Emit && emit) {
    const auto * bytes = reinterpret_cast<const unsigned char *>(src.data());
    const std::size_t size = src.size();
    std::size_t i = 0;

    while (i < size) {
        const unsigned char lead = bytes[i];

        if (lead < 0x80) {
            emit(static_cast<char32_t>(lead));
            ++i;
            continue;
        }

        std::size_t sequence_length = 0;
        unsigned char second_min = 0x80;
        unsigned char second_max = 0xBF;
        char32_t code_point = 0;

        if (lead >= 0xC2 && lead <= 0xDF) {
            sequence_length = 2;
            code_point = lead & 0x1F;
        }
        else if (lead >= 0xE0 && lead <= 0xEF) {
            sequence_length = 3;
            code_point = lead & 0x0F;
            if (lead == 0xE0)
                second_min = 0xA0; // Not an overlong form.
            else if (lead == 0xED)
                second_max = 0x9F; // Not a surrogate.
        }
        else if (lead >= 0xF0 && lead <= 0xF4) {
            sequence_length = 4;
            code_point = lead & 0x07;
            if (lead == 0xF0)
                second_min = 0x90; // Not an overlong form.
            else if (lead == 0xF4)
                second_max = 0x8F; // Not above U+10FFFF.
        }
        else {
            // 80..BF (a continuation byte with no lead byte), C0, C1, F5..FF: never in a well-formed sequence.
            emit(replacement_character);
            ++i;
            continue;
        }

        std::size_t k = 1;
        for (; k < sequence_length && i + k < size; ++k) {
            const unsigned char byte = bytes[i + k];
            const unsigned char min = (k == 1 ? second_min : 0x80);
            const unsigned char max = (k == 1 ? second_max : 0xBF);

            if (byte < min || byte > max)
                break;

            code_point = (code_point << 6) | (byte & 0x3F);
        }

        if (k < sequence_length) {
            // bytes[i, i + k) is a maximal subpart: one U+FFFD for it, then continue at the byte that broke the sequence.
            emit(replacement_character);
            i += k;
            continue;
        }

        emit(code_point);
        i += sequence_length;
    }
}

// Calls `emit(char32_t)` for each code point in the UTF-16 code units `src[0, size)`, in order.
// Each unpaired surrogate becomes U+FFFD.
template <typename CharType, typename Emit>
inline void decodeUTF16(const CharType * src, std::size_t size, Emit && emit) {
    for (std::size_t i = 0; i < size; ++i) {
        const char32_t unit = static_cast<char16_t>(src[i]);
        char32_t code_point = unit;

        if (unit >= 0xD800 && unit <= 0xDBFF && i + 1 < size) {
            const char32_t next = static_cast<char16_t>(src[i + 1]);
            if (next >= 0xDC00 && next <= 0xDFFF) {
                code_point = 0x10000 + ((unit - 0xD800) << 10) + (next - 0xDC00);
                ++i;
            }
        }

        if (code_point >= 0xD800 && code_point <= 0xDFFF)
            code_point = replacement_character; // An unpaired surrogate.

        emit(code_point);
    }
}

// Calls `emit(char32_t)` for each value in `src[0, size)`, in order.
// Each value that is not a Unicode scalar value (a surrogate, or above U+10FFFF) becomes U+FFFD.
template <typename CharType, typename Emit>
inline void decodeUTF32(const CharType * src, std::size_t size, Emit && emit) {
    for (std::size_t i = 0; i < size; ++i) {
        char32_t code_point = static_cast<char32_t>(src[i]);

        if (code_point > 0x10FFFF || (code_point >= 0xD800 && code_point <= 0xDFFF))
            code_point = replacement_character; // Not a Unicode scalar value.

        emit(code_point);
    }
}

// Writes the UTF-8 form of `code_point`, a Unicode scalar value, at `dest`.
// Returns the position after the last byte written.
inline char * writeUTF8(char * dest, char32_t code_point) {
    if (code_point < 0x80) {
        *dest++ = static_cast<char>(code_point);
    }
    else if (code_point < 0x800) {
        *dest++ = static_cast<char>(0xC0 | (code_point >> 6));
        *dest++ = static_cast<char>(0x80 | (code_point & 0x3F));
    }
    else if (code_point < 0x10000) {
        *dest++ = static_cast<char>(0xE0 | (code_point >> 12));
        *dest++ = static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
        *dest++ = static_cast<char>(0x80 | (code_point & 0x3F));
    }
    else {
        *dest++ = static_cast<char>(0xF0 | (code_point >> 18));
        *dest++ = static_cast<char>(0x80 | ((code_point >> 12) & 0x3F));
        *dest++ = static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
        *dest++ = static_cast<char>(0x80 | (code_point & 0x3F));
    }
    return dest;
}

// Encodes the code points of `decode(emit)` as UTF-8. `size` is the number of input code units.
// The bytes are written into a block on the stack, and each full block is appended to the result. The result is
// reserved at `size` bytes: ASCII text needs no more memory than that, and other text grows as std::string grows.
template <typename Decode>
inline std::string encodeUTF8(std::size_t size, Decode && decode) {
    std::string dest;
    dest.reserve(size);

    char block[1024];
    char * cursor = block;
    // The flush branch is [[unlikely]]: without it, clang does not inline this lambda into the decode loop.
    decode([&dest, &block, &cursor] (char32_t code_point) {
        if (cursor > block + sizeof(block) - 4) [[unlikely]] { // A code point takes at most 4 bytes.
            dest.append(block, static_cast<std::size_t>(cursor - block));
            cursor = block;
        }
        cursor = writeUTF8(cursor, code_point);
    });
    dest.append(block, static_cast<std::size_t>(cursor - block));

    return dest;
}

// Writes the UTF-16 form of src into dest, and keeps the capacity of dest.
inline void utf8ToUTF16(std::string_view src, std::u16string & dest) {
    // A well-formed UTF-8 sequence never has fewer code units than its UTF-16 form, and each U+FFFD replaces
    // at least one byte: src.size() code units are enough.
    dest.resize(src.size());
    char16_t * cursor = dest.data();

    decodeUTF8(src, [&cursor] (char32_t code_point) {
        if (code_point < 0x10000) {
            *cursor++ = static_cast<char16_t>(code_point);
        }
        else {
            code_point -= 0x10000;
            *cursor++ = static_cast<char16_t>(0xD800 + (code_point >> 10));
            *cursor++ = static_cast<char16_t>(0xDC00 + (code_point & 0x3FF));
        }
    });

    dest.resize(static_cast<std::size_t>(cursor - dest.data()));
}

inline std::u16string utf8ToUTF16(std::string_view src) {
    std::u16string dest;
    utf8ToUTF16(src, dest);
    return dest;
}

inline std::u32string utf8ToUTF32(std::string_view src) {
    std::u32string dest(src.size(), U'\0'); // Each code point, and each U+FFFD, takes at least one byte.
    char32_t * cursor = dest.data();
    decodeUTF8(src, [&cursor] (char32_t code_point) { *cursor++ = code_point; });
    dest.resize(static_cast<std::size_t>(cursor - dest.data()));
    return dest;
}

// `CharType` is a 16-bit type that holds UTF-16 code units: char16_t, unsigned short (SQLWCHAR in UnixODBC),
// or wchar_t on Windows.
template <typename CharType>
inline std::string utf16ToUTF8(const CharType * src, std::size_t size) {
    static_assert(sizeof(CharType) == sizeof(char16_t), "CharType must hold UTF-16 code units");
    return encodeUTF8(size, [src, size] (auto && emit) { decodeUTF16(src, size, emit); });
}

// `CharType` is a 32-bit type that holds code points: char32_t, or wchar_t on Linux and macOS.
template <typename CharType>
inline std::string utf32ToUTF8(const CharType * src, std::size_t size) {
    static_assert(sizeof(CharType) == sizeof(char32_t), "CharType must hold UTF-32 code units");
    return encodeUTF8(size, [src, size] (auto && emit) { decodeUTF32(src, size, emit); });
}

// `CharType` is wchar_t: UTF-16 code units on Windows, UTF-32 code units on Linux and macOS.
template <typename CharType>
inline std::string wideToUTF8(const CharType * src, std::size_t size) {
    if constexpr (sizeof(CharType) == sizeof(char16_t))
        return utf16ToUTF8(src, size);
    else
        return utf32ToUTF8(src, size);
}

} // namespace utf

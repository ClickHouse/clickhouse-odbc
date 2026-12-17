#pragma once

#include "driver/platform/platform.h"
#include "driver/exception.h"

#if !defined(NDEBUG)
#   include "driver/utils/iostream_debug_helpers.h"
#endif

#include <Poco/NumberParser.h>
#include <Poco/String.h>
#include <Poco/UTF8String.h>

#ifdef _win_
#   include <processthreadsapi.h>
#else
#   include <sys/types.h>
#   include <unistd.h>
#endif

#include <algorithm>
#include <charconv>
#include <chrono>
#include <deque>
#include <functional>
#include <initializer_list>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <vector>

#define __STDC_WANT_LIB_EXT1__ 1

#include <cstdio>
#include <cstring>
#include <ctime>

#ifdef _win_
#   define stack_alloc _alloca
#else
#   define stack_alloc alloca
#endif

class Environment;
class Connection;
class Descriptor;
class Statement;

template <typename T> constexpr auto & getObjectTypeName(); // Leave unimplemented for general case.
template <> constexpr auto & getObjectTypeName<Environment>() { return "ENV"; }
template <> constexpr auto & getObjectTypeName<Connection>() { return "DBC"; }
template <> constexpr auto & getObjectTypeName<Descriptor>() { return "DESC"; }
template <> constexpr auto & getObjectTypeName<Statement>() { return "STMT"; }

template <typename T> constexpr int getObjectHandleType(); // Leave unimplemented for general case.
template <> constexpr int getObjectHandleType<Environment>() { return SQL_HANDLE_ENV; }
template <> constexpr int getObjectHandleType<Connection>() { return SQL_HANDLE_DBC; }
template <> constexpr int getObjectHandleType<Descriptor>() { return SQL_HANDLE_DESC; }
template <> constexpr int getObjectHandleType<Statement>() { return SQL_HANDLE_STMT; }

template <typename CharType>
inline auto make_string_view(const CharType * src) {
    return std::basic_string_view<CharType>{src};
}

template <typename CharType>
inline auto make_string_view(const CharType * src, const std::size_t size) {
    return std::basic_string_view<CharType>{src, size};
}

template <typename CharType>
inline auto make_string_view(const std::basic_string<CharType> & src) {
    return std::basic_string_view<CharType>{src.c_str(), src.size()};
}

template <typename CharType>
inline auto make_raw_str(std::initializer_list<CharType> && list) {
    return std::string{list.begin(), list.end()};
}

template <typename T>
inline T fromString(const std::string & s) {
    T result;

    std::istringstream iss(s);
    iss >> result;

    if (iss.fail() || !iss.eof())
        throw std::runtime_error("bad lexical cast");

    return result;
}

template <typename T>
inline std::string toHexString(T n) {
    std::stringstream stream;
    stream << "0x" << std::setfill('0') << std::setw(sizeof(T) * 2) << std::hex << n;
    return stream.str();
}

inline auto getPID() {
#ifdef _win_
    return GetCurrentProcessId();
#else
    return getpid();
#endif
}

inline auto getTID() {
    return std::this_thread::get_id();
}

inline bool isLittleEndian() noexcept {
    union {
        std::uint32_t i32;
        std::uint8_t i8[4];
    } i = { 0x89ABCDEF };

    return (i.i8[0] == 0xEF);
}

inline void toLocalTime(const std::time_t & src, std::tm & dest) {
#ifdef _win_
    const auto err = localtime_s(&dest, &src);
#elif defined(__STDC_LIB_EXT1__)
    const auto err = localtime_s(&src, &dest);
#else
    auto * res = localtime_r(&src, &dest);
    const auto err = (res == &dest ? 0 : errno);
#endif

    if (err)
        throw std::runtime_error("Failed to convert time: " + std::string(std::strerror(err)));
}

inline bool isYes(std::string str) {
    Poco::trimInPlace(str);
    Poco::UTF8::toLowerInPlace(str);

    bool flag = false;
    return (Poco::NumberParser::tryParseBool(str, flag) ? flag : false);
}

inline bool isYesOrNo(std::string str) {
    Poco::trimInPlace(str);
    Poco::UTF8::toLowerInPlace(str);

    int flag_num = -1;
    if (Poco::NumberParser::tryParse(str, flag_num))
        return (flag_num == 0 || flag_num == 1);

    bool flag = false;
    return Poco::NumberParser::tryParseBool(str, flag);
}

inline auto tryStripParamPrefix(std::string param_name) {
    if (!param_name.empty() && param_name[0] == '@')
        param_name.erase(0, 1);
    return param_name;
}

struct UTF8CaseInsensitiveCompare {
    bool operator() (const std::string & lhs, const std::string & rhs) const {
        return Poco::UTF8::icompare(lhs, rhs) < 0;
    }
};

// Parses "Value List Arguments" of catalog functions.
// Effectively, parses a comma-separated list of possibly single-quoted values
// into a set of values. Escaping support is not supposed is such quoted values.
inline auto parseCatalogFnVLArgs(const std::string & value_list) {
    std::set<std::string> values;

    const auto value_list_mod = value_list + ',';
    std::string curr;
    int quotes = 0;

    for (auto ch : value_list_mod) {
        if (ch == ',' && quotes % 2 == 0) {
            Poco::trimInPlace(curr);
//          Poco::UTF8::toUpperInPlace(curr);
            if (curr.size() > 1 && curr.front() == '\'' && curr.back() == '\'') {
                curr.pop_back();
                curr.erase(0, 1);
            }
            values.emplace(std::move(curr));
            quotes = 0;
        }
        else {
            if (ch == '\'') {
                if (quotes >= 2)
                    throw std::runtime_error("Invalid syntax for catalog function value list argument: " + value_list);
                ++quotes;
            }
            curr += ch;
        }
    }

    if (!curr.empty() || quotes != 0)
        throw std::runtime_error("Invalid syntax for catalog function value list argument: " + value_list);

    return values;
}

// Checks whether a "Pattern Value Argument" matches any string, including an empty string.
// Effectively, checks if the string consists of 1 or more % chars only.
inline bool isMatchAnythingCatalogFnPatternArg(const std::string & pattern) {
    return (!pattern.empty() && pattern.find_first_not_of('%') == std::string::npos);
}

// Returns the URL with the password of its user info replaced by "******", for the log and for
// error messages. The scheme and the authority are found as Poco::URI finds them: the scheme is
// the text before the first ':', '/', '?' or '#' (when the URL does not start with '.'), and the
// authority follows a "://" right after it and ends at the first '/', '?' or '#'. A leading "//"
// also starts an authority here (Poco reads it as a path), and everything from the first ':' of the
// authority to its last '@' is masked, which covers the password that Poco takes. A URL without
// a password is returned unchanged.
inline std::string maskUrlPassword(const std::string & url) {
    const auto scheme_end = url.find_first_of(":/?#");
    std::size_t authority_begin = 0;
    if (!url.empty() && url[0] != '.' && scheme_end != std::string::npos && url.compare(scheme_end, 3, "://") == 0)
        authority_begin = scheme_end + 3;
    else if (url.compare(0, 2, "//") == 0)
        authority_begin = 2;

    const auto authority_end = std::min(url.find_first_of("/?#", authority_begin), url.size());

    const auto at = url.rfind('@', authority_end);
    if (at == std::string::npos || at < authority_begin || at >= authority_end)
        return url;

    const auto colon = url.find(':', authority_begin);
    if (colon == std::string::npos || colon + 1 >= at)
        return url;

    return url.substr(0, colon + 1) + "******" + url.substr(at);
}

// The form ##.##.#### that SQLGetInfo uses for SQL_DRIVER_VER and SQL_DBMS_VER: two digits for the major version,
// two digits for the minor version and four digits for the release version, with leading zeros. A number that does
// not fit its field is the largest number that fits (99 or 9999), so that the form keeps its fixed width.
inline std::string toOdbcVersionForm(unsigned int major, unsigned int minor, unsigned int release) {
    char form[16] = {};
    std::snprintf(form, sizeof(form), "%02u.%02u.%04u", std::min(major, 99u), std::min(minor, 99u), std::min(release, 9999u));
    return form;
}

// The SQL_DRIVER_VER value, for example "01.07.0000" for the version 1.7.0. When the form cannot show the whole
// version, for example the BETA "1.7.0-beta.1", the version follows the form after a space.
inline std::string toOdbcDriverVersion(unsigned int major, unsigned int minor, unsigned int patch, const std::string & version) {
    auto result = toOdbcVersionForm(major, minor, patch);
    const bool form_shows_the_version = (major <= 99 && minor <= 99 && patch <= 9999
        && version == std::to_string(major) + '.' + std::to_string(minor) + '.' + std::to_string(patch));
    if (!form_shows_the_version)
        result += ' ' + version;
    return result;
}

// The SQL_DBMS_VER value for a ClickHouse version, for example "26.11.0007 26.11.7.10" for "26.11.7.10": the form of
// the leading digits of the first three parts of the version, then the version itself. A part that is missing, or
// that does not start with a digit, is 0.
inline std::string toOdbcDbmsVersion(const std::string & server_version) {
    unsigned int numbers[3] = {0, 0, 0};
    std::string_view rest = server_version;
    for (auto & number : numbers) {
        const auto dot = rest.find('.');
        const auto part = rest.substr(0, dot);
        const auto error = std::from_chars(part.data(), part.data() + part.size(), number).ec;
        if (error == std::errc::result_out_of_range)
            number = std::numeric_limits<unsigned int>::max();
        else if (error != std::errc{})
            number = 0;
        if (dot == std::string_view::npos)
            break;
        rest.remove_prefix(dot + 1);
    }
    return toOdbcVersionForm(numbers[0], numbers[1], numbers[2]) + ' ' + server_version;
}

#define CASE_FALLTHROUGH(NAME) \
    case NAME:                 \
        if (!name)             \
            name = #NAME;

#define CASE_NUM(NAME, TYPE, VALUE)                                                                  \
    case NAME:                                                                                       \
        if (!name)                                                                                   \
            name = #NAME;                                                                            \
        LOG("GetInfo " << name << ", type: " << #TYPE << ", value: " << #VALUE << " = " << (VALUE)); \
        return fillOutputPOD<TYPE>(VALUE, out_value, out_value_length);

#include "driver/utils/read_only_query.h"

#include <initializer_list>

namespace {

bool isSpace(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

bool isWordChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// `upper` is in upper case.
bool equalsIgnoreCase(std::string_view word, std::string_view upper) {
    if (word.size() != upper.size())
        return false;
    for (std::size_t i = 0; i < word.size(); ++i) {
        const char c = (word[i] >= 'a' && word[i] <= 'z' ? word[i] - 'a' + 'A' : word[i]);
        if (c != upper[i])
            return false;
    }
    return true;
}

bool isOneOf(std::string_view word, std::initializer_list<std::string_view> uppers) {
    for (const auto upper : uppers) {
        if (equalsIgnoreCase(word, upper))
            return true;
    }
    return false;
}

} // anonymous namespace

bool isReadOnlyQuery(std::string_view query) {
    bool first_word_found = false;
    bool after_semicolon = false;
    bool after_into = false;

    std::size_t pos = 0;
    while (pos < query.size()) {
        const char c = query[pos];
        const auto rest = query.substr(pos);

        if (isSpace(c)) {
            ++pos;
            continue;
        }

        // A comment from `--` to the end of the line.
        if (rest.starts_with("--")) {
            const auto end_of_line = query.find('\n', pos);
            pos = (end_of_line == std::string_view::npos ? query.size() : end_of_line + 1);
            continue;
        }

        // A comment from `/*` to `*/`. Comments nest: the scan is the same as in the lexer of the
        // server (src/Parsers/Lexer.cpp), which reads `/*` before `*/`, so `/*/` opens a comment.
        if (rest.starts_with("/*")) {
            pos += 2;
            std::size_t nesting_level = 1;
            while (nesting_level > 0) {
                if (pos + 2 > query.size())
                    return false;
                if (query[pos] == '/' && query[pos + 1] == '*') {
                    pos += 2;
                    ++nesting_level;
                }
                else if (query[pos] == '*' && query[pos + 1] == '/') {
                    pos += 2;
                    --nesting_level;
                }
                else {
                    ++pos;
                }
            }
            continue;
        }

        // After a `;`, only white space, comments and other `;` can follow.
        if (c == ';') {
            if (!first_word_found)
                return false;
            after_semicolon = true;
            ++pos;
            continue;
        }
        if (after_semicolon)
            return false;

        if (isWordChar(c)) {
            const auto begin = pos;
            while (pos < query.size() && isWordChar(query[pos]))
                ++pos;
            const auto word = query.substr(begin, pos - begin);

            if (!first_word_found) {
                if (!isOneOf(word, {"SELECT", "SHOW", "DESCRIBE", "DESC", "EXISTS"}))
                    return false;
                first_word_found = true;
            }
            else if (after_into && equalsIgnoreCase(word, "OUTFILE")) {
                return false;
            }

            after_into = equalsIgnoreCase(word, "INTO");
            continue;
        }

        if (!first_word_found)
            return false;
        after_into = false;

        // A quoted string or identifier. Like the server, a backslash escapes the next character,
        // and a doubled quote is read as two quoted parts, one after the other.
        if (c == '\'' || c == '"' || c == '`') {
            ++pos;
            while (true) {
                if (pos >= query.size())
                    return false;
                if (query[pos] == '\\') {
                    pos += 2;
                    continue;
                }
                if (query[pos] == c) {
                    ++pos;
                    break;
                }
                ++pos;
            }
            continue;
        }

        // SQL that the driver does not read in the same way as the server.
        if (c == '$' || c == '#' || rest.starts_with("//") || static_cast<unsigned char>(c) >= 0x80)
            return false;

        ++pos;
    }

    return first_word_found;
}

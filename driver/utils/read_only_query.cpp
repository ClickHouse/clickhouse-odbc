#include "driver/utils/read_only_query.h"

#include <Parsers/Lexer.h>

#include <initializer_list>

namespace {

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
    bool after_end_of_query = false;
    bool after_into = false;

    DB::Lexer lexer(query.data(), query.data() + query.size());
    for (auto token = lexer.nextToken(); !token.isEnd(); token = lexer.nextToken()) {
        // E.g. a quoted string or a comment that is not closed, or a character that the lexer does
        // not know: the driver cannot be sure what the server does with the query.
        if (token.isError())
            return false;

        if (!token.isSignificant())
            continue;

        // After the end of the query (`;` or `\G`), only white space, comments and other `;` can follow.
        if (token.type == DB::TokenType::Semicolon || token.type == DB::TokenType::VerticalDelimiter) {
            if (!first_word_found)
                return false;
            after_end_of_query = true;
            continue;
        }
        if (after_end_of_query)
            return false;

        const bool is_word = (token.type == DB::TokenType::BareWord);
        const std::string_view text(token.begin, token.size());

        if (!first_word_found) {
            if (!is_word || !isOneOf(text, {"SELECT", "SHOW", "DESCRIBE", "DESC", "EXISTS"}))
                return false;
            first_word_found = true;
        }
        else if (after_into && is_word && equalsIgnoreCase(text, "OUTFILE")) {
            return false;
        }

        after_into = (is_word && equalsIgnoreCase(text, "INTO"));
    }

    return first_word_found;
}

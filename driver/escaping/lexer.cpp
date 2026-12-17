#include "driver/escaping/lexer.h"

#include <algorithm>
#include <unordered_map>

#include <cctype>

namespace {

#define DECLARE(NAME) \
    { #NAME, Token::NAME }
#define DECLARE2(NAME, IGNORE) \
    { #NAME, Token::FN_##NAME }
#define DECLARE_SQL_TSI(NAME) \
    { #NAME, Token::SQL_TSI_##NAME }

static const std::unordered_map<std::string, Token::Type> KEYWORDS = {
    DECLARE(FN),
    DECLARE(D),
    DECLARE(T),
    DECLARE(TS),

#include "function_declare.h"
#include "lexer_declare.h"

    DECLARE_SQL_TSI(FRAC_SECOND),
    DECLARE_SQL_TSI(SECOND),
    DECLARE_SQL_TSI(MINUTE),
    DECLARE_SQL_TSI(HOUR),
    DECLARE_SQL_TSI(DAY),
    DECLARE_SQL_TSI(WEEK),
    DECLARE_SQL_TSI(MONTH),
    DECLARE_SQL_TSI(QUARTER),
    DECLARE_SQL_TSI(YEAR),
};
#undef DECLARE
#undef DECLARE2
#undef DECLARE_SQL_TSI

static Token::Type LookupIdent(const std::string & ident) {
    auto ki = KEYWORDS.find(ident);
    if (ki != KEYWORDS.end()) {
        return ki->second;
    }
    return Token::IDENT;
}

/// If a quoted string or name starts at pos, returns the position after its closing quote.
const char * FindQuotedEnd(const char * pos, const char * end, char quote) {
    if (pos >= end || *pos != quote) {
        return nullptr;
    }

    bool has_slash = false;
    for (++pos; pos < end; ++pos) {
        if (*pos == '\\' && !has_slash) {
            has_slash = true;
            continue;
        }
        if (*pos == quote && !has_slash) {
            return pos + 1;
        }

        has_slash = false;
    }

    return nullptr;
}

bool IsIdentChar(char c) {
    return isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$';
}

/// If a heredoc ($tag$ ... $tag$, the tag can be empty) starts at pos, returns the position after
/// its closing tag. A '$' right after a name character is part of that name, not a heredoc.
const char * FindHeredocEnd(const char * begin, const char * pos, const char * end) {
    if (pos >= end || *pos != '$' || (pos > begin && IsIdentChar(pos[-1]))) {
        return nullptr;
    }

    const char * tag_end = pos + 1;
    while (tag_end < end && (isalnum(static_cast<unsigned char>(*tag_end)) || *tag_end == '_')) {
        ++tag_end;
    }
    if (tag_end >= end || *tag_end != '$') {
        return nullptr;
    }

    const size_t tag_size = tag_end + 1 - pos;
    for (const char * body = tag_end + 1; body + tag_size <= end; ++body) {
        if (std::equal(pos, pos + tag_size, body)) {
            return body + tag_size;
        }
    }

    return nullptr;
}

/// UTF-8 of the typographic quotes that ClickHouse accepts: ‘string’ and “name”.
constexpr char LEFT_SINGLE_QUOTE[] = "\xE2\x80\x98";
constexpr char RIGHT_SINGLE_QUOTE[] = "\xE2\x80\x99";
constexpr char LEFT_DOUBLE_QUOTE[] = "\xE2\x80\x9C";
constexpr char RIGHT_DOUBLE_QUOTE[] = "\xE2\x80\x9D";

bool StartsWith(const char * pos, const char * end, const char * prefix) {
    for (; *prefix; ++pos, ++prefix) {
        if (pos >= end || *pos != *prefix) {
            return false;
        }
    }
    return true;
}

const char * FindUnicodeQuotedEnd(const char * pos, const char * end) {
    const char * closing = nullptr;
    if (StartsWith(pos, end, LEFT_SINGLE_QUOTE)) {
        closing = RIGHT_SINGLE_QUOTE;
    } else if (StartsWith(pos, end, LEFT_DOUBLE_QUOTE)) {
        closing = RIGHT_DOUBLE_QUOTE;
    } else {
        return nullptr;
    }

    for (pos += 3; pos < end; ++pos) {
        if (StartsWith(pos, end, closing)) {
            return pos + 3;
        }
    }

    return nullptr;
}

/// If a comment starts at pos, returns the position after it. A block comment can be nested.
const char * FindCommentEnd(const char * pos, const char * end) {
    if (StartsWith(pos, end, "--")) {
        while (pos < end && *pos != '\n') {
            ++pos;
        }
        return pos;
    }

    if (!StartsWith(pos, end, "/*")) {
        return nullptr;
    }

    size_t depth = 0;
    while (pos < end) {
        if (StartsWith(pos, end, "/*")) {
            ++depth;
            pos += 2;
        } else if (StartsWith(pos, end, "*/")) {
            pos += 2;
            if (--depth == 0) {
                return pos;
            }
        } else {
            ++pos;
        }
    }

    return nullptr;
}

/// Whether a token that the lexer has no other case for ends at pos: at a space, a parenthesis,
/// an opening brace, a comma, or where a literal or a comment starts. It doesn't end at '}':
/// an escape sequence ends at the first '}' outside literals, so a '}' here is part of the text.
bool EndsOtherToken(const char * begin, const char * pos, const char * end) {
    switch (*pos) {
        case '(':
        case ')':
        case '{':
        case ',':
        case '\'':
        case '"':
        case '`':
            return true;
    }

    return isspace(static_cast<unsigned char>(*pos)) || StartsWith(pos, end, LEFT_SINGLE_QUOTE)
        || StartsWith(pos, end, LEFT_DOUBLE_QUOTE) || StartsWith(pos, end, "/*") || StartsWith(pos, end, "--")
        || FindHeredocEnd(begin, pos, end);
}

/// If an array literal starts at pos, returns the position after its closing bracket.
const char * FindBracketEnd(const char * begin, const char * pos, const char * end) {
    size_t depth = 0;
    while (pos < end) {
        if (const char * literal_end = FindLiteralEnd(begin, pos, end)) {
            pos = literal_end;
            continue;
        }
        if (*pos == '[') {
            ++depth;
        } else if (*pos == ']') {
            if (--depth == 0) {
                return pos + 1;
            }
        }
        ++pos;
    }

    return nullptr;
}

std::string to_upper(const StringView & str) {
    std::string ret(str.data(), str.size());
    std::transform(ret.begin(), ret.end(), ret.begin(), ::toupper);
    return ret;
}

} // namespace

const char * FindLiteralEnd(const char * begin, const char * pos, const char * end) {
    if (pos >= end) {
        return nullptr;
    }

    switch (*pos) {
        case '\'':
        case '"':
        case '`':
            return FindQuotedEnd(pos, end, *pos);
        case '$':
            return FindHeredocEnd(begin, pos, end);
    }

    if (const char * quoted_end = FindUnicodeQuotedEnd(pos, end)) {
        return quoted_end;
    }

    return FindCommentEnd(pos, end);
}

Lexer::Lexer(const StringView text) : text_(text), cur_(text.data()), end_(text.data() + text.size()), emit_space_(false) {}

Token Lexer::Consume() {
    if (!readed_.empty()) {
        const Token token(readed_.front());
        readed_.pop_front();
        return token;
    }

    return NextToken();
}

Token Lexer::Consume(Token::Type expected) {
    if (readed_.empty()) {
        readed_.push_back(NextToken());
    }

    if (readed_.front().type == expected) {
        const Token token(readed_.front());
        readed_.pop_front();
        return token;
    }

    return Token {Token::INVALID, StringView()};
}

Token Lexer::LookAhead(size_t n) {
    while (readed_.size() < n + 1) {
        readed_.push_back(NextToken());
    }

    return readed_[n];
}

bool Lexer::Match(Token::Type expected) {
    if (readed_.empty()) {
        readed_.push_back(NextToken());
    }

    if (readed_.front().type != expected) {
        return false;
    }

    Consume();
    return true;
}


Token Lexer::MakeToken(const Token::Type type, size_t len) {
    const Token token {type, StringView(cur_, len)};

    for (; len > 0; --len) {
        ++cur_;
    }

    return token;
}

Token Lexer::Peek() {
    return LookAhead(0);
}

void Lexer::SetEmitSpaces(bool value) {
    emit_space_ = value;
}

Token Lexer::NextToken() {
    for (; cur_ < end_; ++cur_) {
        switch (*cur_) {
                /** Whitespaces */

            case '\0':
            case ' ':
            case '\t':
            case '\f':
            case '\n':
            case '\r':
                if (emit_space_)
                    return MakeToken(Token::SPACE, 1);
                continue;

                /** Delimiters */

            case '(':
                return MakeToken(Token::LPARENT, 1);
            case ')':
                return MakeToken(Token::RPARENT, 1);
            case '{':
                return MakeToken(Token::LCURLY, 1);
            case '}':
                return MakeToken(Token::RCURLY, 1);
            case ',':
                return MakeToken(Token::COMMA, 1);
            case ':':
                return MakeToken(Token::COLON, 1);
            case '?':
                return MakeToken(Token::PARAM, 1);

            case '\'': {
                const char * st = cur_;
                if (const char * string_end = FindQuotedEnd(cur_, end_, '\'')) {
                    cur_ = string_end;
                    return Token {Token::STRING, StringView(st, cur_)};
                }

                cur_ = end_;
                return Token {Token::INVALID, StringView(st, cur_)};
            }

            default: {
                const char * st = cur_;

                if (const char * comment_end = FindCommentEnd(cur_, end_)) {
                    // A comment is a space between tokens.
                    if (emit_space_) {
                        cur_ = comment_end;
                        return Token {Token::SPACE, StringView(st, cur_)};
                    }
                    cur_ = comment_end - 1;
                    continue;
                }

                if (const char * quoted_end = FindUnicodeQuotedEnd(cur_, end_)) {
                    // ‘string’ or “name”.
                    cur_ = quoted_end;
                    return Token {StartsWith(st, end_, LEFT_SINGLE_QUOTE) ? Token::STRING : Token::OTHER, StringView(st, cur_)};
                }

                if (isalpha(static_cast<unsigned char>(*cur_)) || *cur_ == '_' || *cur_ == '`') {
                    bool has_dot = false;
                    bool has_backtick = false;

                    while (cur_ < end_) {
                        if (*cur_ == '`') {
                            has_backtick = true;
                            const char * name_end = FindQuotedEnd(cur_, end_, '`');
                            if (!name_end) {
                                cur_ = end_;
                                return Token {Token::INVALID, StringView(st, cur_)};
                            }
                            cur_ = name_end;
                        }
                        else if (isalpha(static_cast<unsigned char>(*cur_)) || *cur_ == '_') {
                            for (++cur_; cur_ < end_; ++cur_) {
                                if (!IsIdentChar(*cur_)) {
                                    break;
                                }
                            }
                        }
                        else {
                            return Token {Token::INVALID, StringView(st, cur_)};
                        }

                        if (cur_ < end_ && *cur_ == '.') {
                            has_dot = true;
                            ++cur_;
                        }
                        else {
                            break;
                        }
                    }

                    if (has_dot || has_backtick) {
                        return Token {Token::IDENT, StringView(st, cur_)};
                    }
                    else {
                        return Token {LookupIdent(to_upper(StringView(st, cur_))), StringView(st, cur_)};
                    }
                }

                if (isdigit(static_cast<unsigned char>(*cur_)) || *cur_ == '.' || *cur_ == '-') {
                    bool has_dot = *cur_ == '.';
                    bool has_minus = *cur_ == '-';

                    for (++cur_; cur_ < end_; ++cur_) {
                        if (*cur_ == '.') {
                            if (has_dot) {
                                return Token {Token::INVALID, StringView(st, cur_)};
                            } else {
                                has_dot = true;
                            }
                            continue;
                        } else if (*cur_ == '-') {
                            if (has_minus) {
                                return Token {Token::INVALID, StringView(st, cur_)};
                            }
                        }

                        if (!isdigit(static_cast<unsigned char>(*cur_))) {
                            break;
                        }
                    }

                    return Token {Token::NUMBER, StringView(st, cur_)};
                }

                if (const char * heredoc_end = FindHeredocEnd(text_.data(), cur_, end_)) {
                    cur_ = heredoc_end;
                    return Token {Token::STRING, StringView(st, cur_)};
                }

                if (const char * name_end = FindQuotedEnd(cur_, end_, '"')) {
                    // A double-quoted name, kept as one token so that a parenthesis or a comma in
                    // it doesn't end a function argument.
                    cur_ = name_end;
                    return Token {Token::OTHER, StringView(st, cur_)};
                }

                // Any other run of characters, for example an operator. It ends at a space, at a
                // parenthesis, an opening brace or a comma, so that "1+2)" still gives the closing
                // parenthesis, and where a literal or a comment starts, so that it is read as its
                // own token. An array literal, with its commas, stays in the token.
                while (cur_ < end_) {
                    if (*cur_ == '[') {
                        if (const char * bracket_end = FindBracketEnd(text_.data(), cur_, end_)) {
                            cur_ = bracket_end;
                            continue;
                        }
                    }
                    if (cur_ > st && EndsOtherToken(text_.data(), cur_, end_)) {
                        break;
                    }
                    ++cur_;
                }

                return Token {Token::OTHER, StringView(st, cur_)};
            }
        }
    }

    return Token {Token::EOS, StringView()};
}

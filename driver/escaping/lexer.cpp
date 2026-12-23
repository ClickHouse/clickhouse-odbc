#include "driver/escaping/lexer.h"

#include <Parsers/Lexer.h>

#include <algorithm>
#include <optional>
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

std::string to_upper(const StringView & str) {
    std::string ret(str.data(), str.size());
    std::transform(ret.begin(), ret.end(), ret.begin(), ::toupper);
    return ret;
}

bool isWordChar(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

/// Whether a heredoc tag ($$ or $tag$) starts at pos.
bool isHeredocTag(const char * pos, const char * end) {
    if (pos == end || *pos != '$')
        return false;
    for (++pos; pos < end && isWordChar(*pos); ++pos) {
    }
    return pos < end && *pos == '$';
}

/// Whether the token starts a heredoc ($$ or $tag$) that the text of the escape sequence does not close. The
/// lexer returns a heredoc only with its closing tag. Else it reads $$ as two dollar signs, and $tag$ as the
/// start of a bare word. The server reads such a $tag$ as a heredoc when the query has the closing tag. The
/// closing tag can be after the '}' of the escape sequence, or come from the translation (some functions repeat
/// an argument). So the escape fails.
bool isUnclosedHeredoc(const DB::Token & token, const char * end) {
    return (token.type == DB::TokenType::DollarSign || token.type == DB::TokenType::BareWord) && isHeredocTag(token.begin, end);
}

bool isNamePart(const DB::Token & token) {
    return token.type == DB::TokenType::BareWord || token.type == DB::TokenType::QuotedIdentifier;
}

} // namespace

struct Lexer::Source {
    explicit Source(const StringView text) : end(text.data() + text.size()), lexer(text.data(), end) {}

    DB::Token Next() {
        if (pending) {
            const DB::Token token = *pending;
            pending.reset();
            return token;
        }
        return lexer.nextToken();
    }

    const char * const end;
    DB::Lexer lexer;
    /// A token that was read after a name, and that is not a part of it.
    std::optional<DB::Token> pending;
};

Lexer::Lexer(const StringView text) : source_(std::make_unique<Source>(text)), emit_space_(false) {}

Lexer::~Lexer() = default;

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


Token Lexer::Peek() {
    return LookAhead(0);
}

void Lexer::SetEmitSpaces(bool value) {
    emit_space_ = value;
}

Token Lexer::NextToken() {
    while (true) {
        const DB::Token token = source_->Next();
        const StringView literal(token.begin, token.end);

        switch (token.type) {
            case DB::TokenType::EndOfStream:
                return Token {Token::EOS, StringView()};

            case DB::TokenType::Whitespace:
            case DB::TokenType::Comment:
                if (emit_space_)
                    return Token {Token::SPACE, literal};
                continue;

            case DB::TokenType::OpeningRoundBracket:
                return Token {Token::LPARENT, literal};
            case DB::TokenType::ClosingRoundBracket:
                return Token {Token::RPARENT, literal};
            case DB::TokenType::OpeningCurlyBrace:
                return Token {Token::LCURLY, literal};
            case DB::TokenType::ClosingCurlyBrace:
                return Token {Token::RCURLY, literal};
            case DB::TokenType::OpeningSquareBracket:
                return Token {Token::LSQUARE, literal};
            case DB::TokenType::ClosingSquareBracket:
                return Token {Token::RSQUARE, literal};
            case DB::TokenType::Comma:
                return Token {Token::COMMA, literal};
            case DB::TokenType::Colon:
                return Token {Token::COLON, literal};
            case DB::TokenType::QuestionMark:
                return Token {Token::PARAM, literal};

            case DB::TokenType::Number:
                return Token {Token::NUMBER, literal};

            case DB::TokenType::StringLiteral:
            case DB::TokenType::HereDoc:
                return Token {Token::STRING, literal};

            case DB::TokenType::ErrorSingleQuoteIsNotClosed:
            case DB::TokenType::ErrorDoubleQuoteIsNotClosed:
            case DB::TokenType::ErrorBackQuoteIsNotClosed:
            case DB::TokenType::ErrorMultilineCommentIsNotClosed:
            case DB::TokenType::ErrorMaxQuerySizeExceeded:
                return Token {Token::INVALID, literal};

            case DB::TokenType::DollarSign:
            case DB::TokenType::BareWord:
            case DB::TokenType::QuotedIdentifier: {
                if (isUnclosedHeredoc(token, source_->end))
                    return Token {Token::INVALID, literal};
                if (token.type == DB::TokenType::DollarSign)
                    return Token {Token::OTHER, literal};

                // A name with dots (a.b, `t`.`c`, t.*) or tuple indexes (t.1) is one identifier. After a dot, and
                // after any spaces and comments, a name, an index or a '*' must come. A '*' ends the name. Any other
                // token there, for example the ':' of `j.:Int64`, makes the escape fail.
                const char * name_end = token.end;
                while (true) {
                    const DB::Token dot = source_->Next();
                    if (dot.type != DB::TokenType::Dot) {
                        source_->pending = dot;
                        break;
                    }
                    DB::Token part = source_->Next();
                    while (part.type == DB::TokenType::Whitespace || part.type == DB::TokenType::Comment)
                        part = source_->Next();
                    const bool is_part = isNamePart(part) || part.type == DB::TokenType::Number
                        || part.type == DB::TokenType::Asterisk;
                    if (!is_part || isUnclosedHeredoc(part, source_->end)) {
                        source_->pending = part;
                        return Token {Token::INVALID, StringView(token.begin, dot.end)};
                    }
                    name_end = part.end;
                    if (part.type == DB::TokenType::Asterisk)
                        break;
                }

                if (name_end != token.end || token.type == DB::TokenType::QuotedIdentifier)
                    return Token {Token::IDENT, StringView(token.begin, name_end)};
                return Token {LookupIdent(to_upper(literal)), literal};
            }

            default:
                // Operators, and the other tokens that the parser copies as they are. This also includes the
                // generic error token of the lexer, for example for a single backslash.
                return Token {Token::OTHER, literal};
        }
    }
}

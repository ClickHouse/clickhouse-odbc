/*

 https://docs.faircom.com/doc/sqlref/#33384.htm
 https://docs.microsoft.com/ru-ru/sql/odbc/reference/appendixes/time-date-and-interval-functions
 https://my.vertica.com/docs/7.2.x/HTML/index.htm#Authoring/SQLReferenceManual/Functions/Date-Time/TIMESTAMPADD.htm%3FTocPath%3DSQL%2520Reference%2520Manual%7CSQL%2520Functions%7CDate%252FTime%2520Functions%7C_____43

*/
#include "driver/escaping/escape_sequences.h"
#include "driver/escaping/lexer.h"

#include <Parsers/Lexer.h>

#include <cctype>
#include <charconv>
#include <iostream>
#include <optional>
#include <map>

namespace {

// forward declarations
std::optional<std::string> processFunction(const StringView seq, Lexer & lex);
/// Translates the escape sequence that starts at the next token. Sets escape_end, if given, to the end of its '}'.
std::optional<std::string> processEscapeSequencesImpl(const StringView seq, Lexer & lex, const char ** escape_end = nullptr);

const std::map<const std::string, const std::string> fn_convert_map {
    {"SQL_TINYINT", "UInt8"},
    {"SQL_SMALLINT", "UInt16"},
    {"SQL_INTEGER", "Int32"},
    {"SQL_BIGINT", "Int64"},
    {"SQL_REAL", "Float32"},
    {"SQL_DOUBLE", "Float64"},
    {"SQL_CHAR", "String"},
    {"SQL_VARCHAR", "String"},
    {"SQL_TIME", "Time"},
    {"SQL_TYPE_TIME", "Time"},
    {"SQL_DATE", "Date32"},
    {"SQL_TYPE_DATE", "Date32"},
    {"SQL_TIMESTAMP", "DateTime"},
    {"SQL_TYPE_TIMESTAMP", "DateTime"},
};

#define DECLARE2(TOKEN, NAME) \
    { Token::FN_##TOKEN, NAME }

const std::map<const Token::Type, const std::string> function_map {
#include "function_declare.h"
};

#undef DECLARE2

const std::map<const Token::Type, const std::string> literal_map {
    {Token::SQL_TSI_FRAC_SECOND, "'nanosecond'"},
    {Token::SQL_TSI_SECOND, "'second'"},
    {Token::SQL_TSI_MINUTE, "'minute'"},
    {Token::SQL_TSI_HOUR, "'hour'"},
    {Token::SQL_TSI_DAY, "'day'"},
    {Token::SQL_TSI_WEEK, "'week'"},
    {Token::SQL_TSI_MONTH, "'month'"},
    {Token::SQL_TSI_QUARTER, "'quarter'"},
    {Token::SQL_TSI_YEAR, "'year'"},
};

const std::map<const Token::Type, const std::string> timeadd_func_map {
    {Token::SQL_TSI_FRAC_SECOND, "addNanoseconds"},
    {Token::SQL_TSI_SECOND, "addSeconds"},
    {Token::SQL_TSI_MINUTE, "addMinutes"},
    {Token::SQL_TSI_HOUR, "addHours"},
    {Token::SQL_TSI_DAY, "addDays"},
    {Token::SQL_TSI_WEEK, "addWeeks"},
    {Token::SQL_TSI_MONTH, "addMonths"},
    {Token::SQL_TSI_QUARTER, "addQuarters"},
    {Token::SQL_TSI_YEAR, "addYears"},
};

std::optional<std::string> processParentheses(const StringView seq, Lexer & lex) {
    std::string result;
    lex.SetEmitSpaces(true);
    result += lex.Consume().literal.to_string(); // (

    while (true) {
        const Token token(lex.Peek());
        if (token.type == Token::RPARENT) {
            result += token.literal.to_string();
            lex.Consume();
            break;
        } else if (token.type == Token::LPARENT) {
            auto processed = processParentheses(seq, lex);
            if (!processed)
                return std::nullopt;
            result += *processed;
        } else if (token.type == Token::LCURLY) {
            lex.SetEmitSpaces(false);
            auto processed = processEscapeSequencesImpl(seq, lex);
            lex.SetEmitSpaces(true);
            if (!processed)
                return std::nullopt;
            result += *processed;
        } else if (token.type == Token::EOS || token.type == Token::INVALID) {
            break;
        } else {
            result += token.literal.to_string();
            lex.Consume();
        }
    }

    return result;
}

std::optional<std::string> processIdentifierOrFunction(const StringView seq, Lexer & lex) {
    while (lex.Match(Token::SPACE)) {
    }
    const auto token = lex.Peek();
    std::string result;

    if (token.type == Token::LCURLY) {
        lex.SetEmitSpaces(false);
        auto processed = processEscapeSequencesImpl(seq, lex);
        lex.SetEmitSpaces(true);
        if (!processed)
            return std::nullopt;
        result += *processed;
    } else if (token.type == Token::LPARENT) {
        auto processed = processParentheses(seq, lex);
        if (!processed)
            return std::nullopt;
        result += *processed;
    } else if ( // any of the remaining recognized FUNCTION( ... ), or any IDENT( ... ), including CAST( ... )
        (token.type == Token::IDENT || function_map.find(token.type) != function_map.end()) &&
        lex.LookAhead(1).type == Token::LPARENT
    ) {
        result += token.literal.to_string();                                            // func name
        lex.Consume();
        auto processed = processParentheses(seq, lex);
        if (!processed)
            return std::nullopt;
        result += *processed;
    } else if (token.type == Token::NUMBER || token.type == Token::IDENT || token.type == Token::STRING || token.type == Token::PARAM) {
        result += token.literal.to_string();
        lex.Consume();
    } else {
        return "";
    }
    while (lex.Match(Token::SPACE)) {
    }

    return result;
}

std::optional<std::string> processFunctionArgument(const StringView seq, Lexer & lex)
{
    std::string result = "";
    // A comma in an array literal does not end the argument.
    size_t square_brackets = 0;
    lex.SetEmitSpaces(true);
    while (true) {
        const Token tok(lex.Peek());
        switch (tok.type) {
            case (Token::COMMA):
                if (square_brackets > 0) {
                    result += tok.literal.to_string();
                    lex.Consume();
                    break;
                }
                lex.SetEmitSpaces(false);
                return result;
            case (Token::RPARENT):
            case (Token::EOS):
            case (Token::INVALID):
                lex.SetEmitSpaces(false);
                return result;
            case (Token::LSQUARE):
            case (Token::RSQUARE):
                if (tok.type == Token::LSQUARE)
                    ++square_brackets;
                else if (square_brackets > 0)
                    --square_brackets;
                result += tok.literal.to_string();
                lex.Consume();
                break;
            case (Token::LPARENT): {
                auto processed = processParentheses(seq, lex);
                if (!processed)
                    return std::nullopt;
                result += *processed;
                break;
            }
            case (Token::LCURLY): {
                lex.SetEmitSpaces(false);
                auto processed = processEscapeSequencesImpl(seq, lex);
                lex.SetEmitSpaces(true);
                if (!processed)
                    return std::nullopt;
                result += *processed;
                break;
            }
            default:
                result += tok.literal.to_string();
                lex.Consume();
        }
    }
}

std::optional<std::string> processFunction(const StringView seq, Lexer & lex) {
    const Token fn(lex.Consume());

    if (fn.type == Token::FN_CONVERT) {
        std::string result;
        if (!lex.Match(Token::LPARENT))
            return std::nullopt;
        auto num = processFunctionArgument(seq, lex);
        if (!num)
            return std::nullopt;
        result += *num;
        while (lex.Match(Token::SPACE)) {
        }
        if (!lex.Match(Token::COMMA))
            return std::nullopt;
        while (lex.Match(Token::SPACE)) {
        }
        Token type = lex.Consume();
        if (type.type != Token::IDENT)
            return std::nullopt;
        auto func_it = fn_convert_map.find(type.literal.to_string());
        if (func_it == fn_convert_map.end())
            return std::nullopt;
        while (lex.Match(Token::SPACE)) {
        }
        if (!lex.Match(Token::RPARENT))
            return std::nullopt;
        return "CAST(" + result + " AS " + func_it->second + ")";
    } else if (fn.type == Token::FN_BIT_LENGTH) {
        if (!lex.Match(Token::LPARENT))
            return std::nullopt;
        auto expr = processFunctionArgument(seq, lex);
        if (!expr)
            return std::nullopt;
        if (!lex.Match(Token::RPARENT))
            return std::nullopt;
        std::string result = "(length(" + *expr +") * 8)";
        return result;
    } else if (fn.type == Token::FN_DIFFERENCE) {
        if (!lex.Match(Token::LPARENT))
            return std::nullopt;
        auto str1 = processFunctionArgument(seq, lex);
        if (!str1)
            return std::nullopt;
        if (!lex.Match(Token::COMMA))
            return std::nullopt;
        auto str2 = processFunctionArgument(seq, lex);
        if (!str2)
            return std::nullopt;
        if (!lex.Match(Token::RPARENT))
            return std::nullopt;
        return
            "(equals(substring(soundex(" + *str1 + "),1,1), substring(soundex(" + *str2 +"),1,1)) +"
            " equals(substring(soundex(" + *str1 + "),2,1), substring(soundex(" + *str2 +"),2,1)) +"
            " equals(substring(soundex(" + *str1 + "),3,1), substring(soundex(" + *str2 +"),3,1)) +"
            " equals(substring(soundex(" + *str1 + "),4,1), substring(soundex(" + *str2 +"),4,1)))";
    } else if (fn.type == Token::FN_INSERT) {
        if (!lex.Match(Token::LPARENT))
            return seq.to_string();
        auto src = processFunctionArgument(seq, lex);
        if (!src)
            return std::nullopt;
        if (!lex.Match(Token::COMMA))
            return std::nullopt;
        auto start = processFunctionArgument(seq, lex);
        if (!start)
            return std::nullopt;
        if (!lex.Match(Token::COMMA))
            return std::nullopt;
        auto len = processFunctionArgument(seq, lex);
        if (!len)
            return std::nullopt;
        if (!lex.Match(Token::COMMA))
            return std::nullopt;
        auto replace = processFunctionArgument(seq, lex);
        if (!replace)
            return std::nullopt;
        if (!lex.Match(Token::RPARENT))
            return std::nullopt;
        return "overlayUTF8(" + *src + ", " + *replace + ", " + *start + ", " + *len + ")";
    } else if (fn.type == Token::FN_SPACE) {
        if (!lex.Match(Token::LPARENT))
            return std::nullopt;
        auto count = processFunctionArgument(seq, lex);
        if (!count)
            return std::nullopt;
        if (!lex.Match(Token::RPARENT))
            return std::nullopt;
        return "repeat(' ', " + *count + ")";
    } else if (fn.type == Token::FN_COT) {
        if (!lex.Match(Token::LPARENT))
            return std::nullopt;
        auto expr = processFunctionArgument(seq, lex);
        if (!expr)
            return std::nullopt;
        if (!lex.Match(Token::RPARENT))
            return std::nullopt;
        return "(cos(" + *expr +") / sin (" + *expr + "))";
    } else if (fn.type == Token::FN_CURRENT_TIME || fn.type == Token::FN_CURRENT_TIMESTAMP) {
        if (lex.Match(Token::LPARENT)) {
            auto precision = processFunctionArgument(seq, lex);
            if (!precision)
                return std::nullopt;
            if (!lex.Match(Token::RPARENT))
                return std::nullopt;
            return "now64(" + *precision + ")";
        }
        return "now64()"; // CURRENT_TIME and CURRENT_TIMESTAMP can be called without parentheses
    } else if (fn.type == Token::FN_DAYNAME) {
        if (!lex.Match(Token::LPARENT))
            return std::nullopt;
        auto date = processFunctionArgument(seq, lex);
        if (!date)
            return std::nullopt;
        if (!lex.Match(Token::RPARENT))
            return std::nullopt;
        return "dateName('weekday', " + *date + ")";
    } else if (fn.type == Token::FN_MONTHNAME) {
        if (!lex.Match(Token::LPARENT))
            return std::nullopt;
        auto date = processFunctionArgument(seq, lex);
        if (!date)
            return std::nullopt;
        if (!lex.Match(Token::RPARENT))
            return std::nullopt;
        return "dateName('month', " + *date + ")";
    } else if (fn.type == Token::FN_TIMESTAMPADD) {
        if (!lex.Match(Token::LPARENT))
            return std::nullopt;
        Token type = lex.Consume();
        auto func_it = timeadd_func_map.find(type.type);
        if (func_it == timeadd_func_map.end())
            return std::nullopt;
        std::string func = func_it->second;
        if (!lex.Match(Token::COMMA))
            return std::nullopt;
        auto ramount = processFunctionArgument(seq, lex);
        if (!ramount)
            return std::nullopt;
        while (lex.Match(Token::SPACE)) {
        }
        if (!lex.Match(Token::COMMA))
            return std::nullopt;
        auto rdate = processFunctionArgument(seq, lex);
        if (!rdate)
            return std::nullopt;
        while (lex.Match(Token::SPACE)) {
        }
        if (!lex.Match(Token::RPARENT))
            return std::nullopt;
        return func + "(" + *rdate + ", " + *ramount + ")";
    } else if (fn.type == Token::FN_LOCATE) {
        if (!lex.Match(Token::LPARENT))
            return std::nullopt;
        auto needle = processFunctionArgument(seq, lex);
        if (!needle)
            return std::nullopt;
        if (!lex.Match(Token::COMMA))
            return std::nullopt;
        auto haystack = processFunctionArgument(seq, lex);
        if (!haystack)
            return std::nullopt;
        // Last parameter, `offset`, is optional
        std::optional<std::string> offset = "1";
        if (lex.Match(Token::COMMA)) {
            offset = processFunctionArgument(seq, lex);
            if (!offset)
                return std::nullopt;
        }
        if (!lex.Match(Token::RPARENT)) {
            return std::nullopt;
        }
        return "position(" + *haystack + "," + *needle  + ",accurateCast(" + *offset + ",'UInt64'))";
    } else if (fn.type == Token::FN_LTRIM) {
        if (!lex.Match(Token::LPARENT))
            return std::nullopt;
        auto param = processFunctionArgument(seq, lex);
        if (!param)
            return std::nullopt;
        if (!lex.Match(Token::RPARENT))
            return std::nullopt;
        return "replaceRegexpOne(" + *param + ", '^\\\\s+', '')";
    } else if (fn.type == Token::FN_DAYOFWEEK) {
        if (!lex.Match(Token::LPARENT))
            return std::nullopt;
        auto param = processFunctionArgument(seq, lex);
        if (!param)
            return std::nullopt;
        if (!lex.Match(Token::RPARENT))
            return std::nullopt;
        return "if(toDayOfWeek(" + *param + ") = 7, 1, toDayOfWeek(" + *param + ") + 1)";
    } else if (function_map.find(fn.type) != function_map.end()) {
        std::string result = function_map.at(fn.type);
        auto func = result;
        lex.SetEmitSpaces(true);
        while (true) {
            const Token tok(lex.Peek());
            if (tok.type == Token::RCURLY) {
                break;
            } else if (tok.type == Token::LCURLY) {
                lex.SetEmitSpaces(false);
                auto processed = processEscapeSequencesImpl(seq, lex);
                lex.SetEmitSpaces(true);
                if (!processed)
                    return std::nullopt;
                result += *processed;
            } else if (tok.type == Token::EOS || tok.type == Token::INVALID) {
                break;
            } else if (tok.type == Token::FN_EXTRACT) {
                auto processed = processFunction(seq, lex);
                if (!processed)
                    return std::nullopt;
                result += *processed;
            } else {
                if (func != "EXTRACT" && literal_map.find(tok.type) != literal_map.end()) {
                    result += literal_map.at(tok.type);
                } else
                    result += tok.literal.to_string();
                lex.Consume();
            }
        }
        lex.SetEmitSpaces(false);

        return result;
    }

    return seq.to_string();
}

std::optional<std::string> processTime(const StringView seq, Lexer & lex) {
    Token data = lex.Consume(Token::STRING);
    if (data.isInvalid()) {
        return std::nullopt;
    } else {
        return std::string("cast(") + data.literal.to_string() + " as Time)";
    }
}

std::optional<std::string> processDate(const StringView seq, Lexer & lex) {
    Token data = lex.Consume(Token::STRING);
    if (data.isInvalid()) {
        return std::nullopt;
    } else {
        return std::string("toDate32(") + data.literal.to_string() + ")";
    }
}

std::optional<std::string> processDateTime(const StringView seq, Lexer & lex) {
    Token data = lex.Consume(Token::STRING);
    if (data.isInvalid()) {
        return std::nullopt;
    } else {
        return std::string("toDateTime64(") + data.literal.to_string() + ", 9)";
    }
}

/// Returns a `{name:type}` query parameter as it is written, from its '{' (begin) to its '}', which the caller then
/// reads. The server puts in the value. So text that only looks like a query parameter, for example JSON text in a
/// string literal, is not changed either.
std::optional<std::string> processClickHouseQueryParameter(const char * begin, Lexer & lex) {
    while (lex.Peek().type != Token::RCURLY) {
        const Token tok = lex.Consume();
        if (tok.type == Token::EOS || tok.type == Token::INVALID) {
            return std::nullopt;
        }
    }
    const Token close = lex.Peek();
    return std::string(begin, close.literal.data() + close.literal.size());
}

std::optional<std::string> processEscapeSequencesImpl(const StringView seq, Lexer & lex, const char ** escape_end) {
    std::string result;

    const Token open = lex.Peek();
    if (!lex.Match(Token::LCURLY)) {
        return seq.to_string();
    }

    // `{}` is not an escape sequence and not a query parameter, but JSON text has it. Keep it as it is.
    while (lex.Match(Token::SPACE)) {
    }
    if (lex.Peek().type == Token::RCURLY) {
        const Token close = lex.Consume();
        if (escape_end)
            *escape_end = close.literal.data() + close.literal.size();
        return std::string(open.literal.data(), close.literal.data() + close.literal.size());
    }

    while (true) {
        while (lex.Match(Token::SPACE)) {
        }
        const Token tok(lex.Consume());

        switch (tok.type) {
            case Token::FN: {
                auto processed = processFunction(seq, lex);
                if (!processed)
                    return std::nullopt;
                result += *processed;
                break;
            }

            case Token::T: {
                auto processed = processTime(seq, lex);
                if (!processed)
                    return std::nullopt;
                result += *processed;
                break;
            }

            case Token::D: {
                auto processed = processDate(seq, lex);
                if (!processed)
                    return std::nullopt;
                result += *processed;
                break;
            }

            case Token::TS: {
                auto processed = processDateTime(seq, lex);
                if (!processed)
                    return std::nullopt;
                result += *processed;
                break;
            }

            case Token::RCURLY:
                // End of escape sequence
                if (escape_end)
                    *escape_end = tok.literal.data() + tok.literal.size();
                return result;

            default:
                // Positional query parameters, just like ODBC escape sequences, also wrapped in
                // curly braces. However they always have a fixed `{name : type}` format, with colon
                // after the parameter name, which does not happen with ODBC escape sequences. A query parameter is
                // the whole text in its braces, so no translated part can come before it.
                if (result.empty() && tok.type != Token::INVALID && lex.Peek().type == Token::COLON) {
                    auto processed = processClickHouseQueryParameter(open.literal.data(), lex);
                    if (!processed)
                        return std::nullopt;
                    result += *processed;
                    break;
                }

                return std::nullopt;
        }
    };
}

std::optional<std::string> processEscapeSequences(const StringView seq) {
    Lexer lex(seq);
    const char * escape_end = seq.data() + seq.size();
    auto processed = processEscapeSequencesImpl(seq, lex, &escape_end);
    if (!processed)
        return std::nullopt;

    // Text after the '}' of the escape sequence means that the '}' that ends the text was not the end of the
    // escape sequence, for example because a '{' is in a comment. Only spaces and comments can follow, and they
    // are kept as they are: a line comment can hide text that follows the text of the escape sequence.
    const StringView rest(escape_end, seq.data() + seq.size());
    Lexer rest_lex(rest);
    rest_lex.SetEmitSpaces(true);
    while (rest_lex.Match(Token::SPACE)) {
    }
    if (rest_lex.Peek().type != Token::EOS)
        return std::nullopt;
    // The parser copies an escape sequence that it does not know as it is. That copy has the text after the '}'
    // already, so the escape sequence is kept unchanged.
    if (!rest.empty() && processed->find(seq.data(), 0, seq.size()) != std::string::npos)
        return seq.to_string();
    return *processed + rest.to_string();
}

/// Reads the significant tokens of a query with the lexer of ClickHouse, skipping whitespace and comments.
/// SQL keywords are ASCII: fold their case without the locale, which can map 'i' to another letter.
char asciiUpper(char c) {
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
}

class TokenCursor {
public:
    explicit TokenCursor(const std::string & query)
        : lexer(query.data(), query.data() + query.size())
    {
        next();
    }

    const DB::Token & get() const { return token; }

    /// The end of the query, or text the lexer cannot read.
    bool atEnd() const { return token.isEnd() || token.isError(); }

    void next() {
        last_end = token.end;
        do {
            token = lexer.nextToken();
        } while (!token.isEnd() && !token.isError() && !token.isSignificant());
    }

    /// Whether the current token is the keyword, which is written in upper case.
    bool isKeyword(const char * keyword) const {
        if (token.type != DB::TokenType::BareWord)
            return false;

        std::size_t i = 0;
        for (const char * p = token.begin; p != token.end; ++p, ++i) {
            if (keyword[i] == '\0' || asciiUpper(*p) != keyword[i])
                return false;
        }
        return keyword[i] == '\0';
    }

    bool is(DB::TokenType type) const { return token.type == type; }

    bool isName() const { return is(DB::TokenType::BareWord) || is(DB::TokenType::QuotedIdentifier); }

    /// Moves past a name: a word, a quoted name, or a query parameter such as {table:Identifier}.
    bool skipName() {
        if (isName()) {
            next();
            return true;
        }
        if (!is(DB::TokenType::OpeningCurlyBrace))
            return false;
        do {
            next();
            if (atEnd())
                return false;
        } while (!is(DB::TokenType::ClosingCurlyBrace));
        next();
        return true;
    }

    /// Moves past the value of a setting: a literal, a parameter (?, @name or {name:Type}), or a
    /// bracketed literal.
    bool skipSettingValue() {
        if (is(DB::TokenType::Minus) || is(DB::TokenType::Plus))
            next();
        if (is(DB::TokenType::Number) || is(DB::TokenType::StringLiteral) || is(DB::TokenType::BareWord)
            || is(DB::TokenType::QuestionMark)) {
            next();
            return true;
        }
        if (is(DB::TokenType::At)) {
            next();
            if (!is(DB::TokenType::BareWord))
                return false;
            next();
            return true;
        }
        if (is(DB::TokenType::OpeningCurlyBrace))
            return skipName();
        if (is(DB::TokenType::OpeningRoundBracket))
            return skipBrackets();
        if (is(DB::TokenType::OpeningSquareBracket)) {
            std::size_t depth = 0;
            do {
                if (atEnd())
                    return false;
                if (is(DB::TokenType::OpeningSquareBracket))
                    ++depth;
                else if (is(DB::TokenType::ClosingSquareBracket))
                    --depth;
                next();
            } while (depth > 0);
            return true;
        }
        return false;
    }

    /// Moves past name = value, ... of a SETTINGS clause, the cursor being after SETTINGS.
    bool skipSettings() {
        while (true) {
            if (!isName())
                return false;
            next();
            if (!is(DB::TokenType::Equals))
                return false;
            next();
            if (!skipSettingValue())
                return false;
            if (!is(DB::TokenType::Comma))
                return true;
            next();
        }
    }

    /// Moves past the bracket the cursor is on and the matching closing bracket.
    bool skipBrackets() {
        std::size_t depth = 0;
        do {
            if (atEnd())
                return false;
            if (is(DB::TokenType::OpeningRoundBracket))
                ++depth;
            else if (is(DB::TokenType::ClosingRoundBracket))
                --depth;
            next();
        } while (depth > 0);
        return true;
    }

    /// The end of the token before the current one.
    const char * lastEnd() const { return last_end; }

private:
    DB::Lexer lexer;
    DB::Token token;
    const char * last_end = nullptr;
};

/// The text of a name token, with the quotes of a quoted name removed and its escapes decoded.
std::string nameText(const DB::Token & name) {
    std::string text(name.begin, name.end);
    if (name.type != DB::TokenType::QuotedIdentifier)
        return text;

    static const std::string left_double_quote = "\xE2\x80\x9C";
    if (text.compare(0, left_double_quote.size(), left_double_quote) == 0) {
        // “name”: no escapes.
        return text.size() >= 6 ? text.substr(3, text.size() - 6) : std::string();
    }

    if (text.size() < 2)
        return std::string();

    const char quote = text.front();
    std::string decoded;
    for (std::size_t i = 1; i + 1 < text.size(); ++i) {
        char c = text[i];
        if (c == '\\' && i + 2 < text.size()) {
            c = text[++i];
            if (c == 'x' && i + 3 < text.size() && std::isxdigit(static_cast<unsigned char>(text[i + 1]))
                && std::isxdigit(static_cast<unsigned char>(text[i + 2]))) {
                c = static_cast<char>(std::stoi(text.substr(i + 1, 2), nullptr, 16));
                i += 2;
            }
        } else if (c == quote && i + 2 < text.size() && text[i + 1] == quote) {
            ++i; // A doubled quote.
        }
        decoded += c;
    }
    return decoded;
}

/// Whether the format name is Values, whose data is SQL.
bool isValuesFormat(const DB::Token & name) {
    std::string value = nameText(name);
    for (auto & c : value)
        c = asciiUpper(c);

    return value == "VALUES";
}

std::string replaceEscapeSequencesInSql(const std::string & query) {
    const char * p = query.c_str();
    const char * end = p + query.size();
    const char * st = p;
    int level = 0;
    std::string ret;

    while (p != end) {
        switch (*p) {
            case '{':
                if (level == 0) {
                    if (st < p) {
                        ret += std::string(st, p);
                    }
                    st = p;
                }
                level++;
                break;

            case '}':
                if (level == 0) {
                    // ERROR: unexpected '}' - return the query as it is
                    return query;
                }
                if (--level == 0) {
                    auto processed = processEscapeSequences(StringView(st, p + 1));
                    if (!processed) {
                        // ERROR: could not process the sequence - return the query as it is
                        return query;
                    }
                    ret += *processed;
                    st = p + 1;
                }
                break;
        }

        ++p;
    }

    if (st < p) {
        ret += std::string(st, p);
    }

    return ret;
}

} // namespace

std::optional<std::size_t> findInsertFormatData(const std::string & query) {
    // The order of the clauses follows ParserInsertQuery of the server:
    // [WITH ...] INSERT INTO [TABLE] {[db.]table | FUNCTION f(...) [PARTITION BY expr]} [(columns)]
    // [RETURNING (...)] [SETTINGS ...] {VALUES | FORMAT name | SELECT ... | FROM INFILE ...}
    TokenCursor cursor(query);

    if (cursor.isKeyword("WITH")) {
        // INSERT or SELECT right after AS, or right before AS, is the name of a WITH element.
        bool after_as = false;
        while (!cursor.atEnd()) {
            if ((cursor.isKeyword("INSERT") || cursor.isKeyword("SELECT")) && !after_as) {
                TokenCursor following = cursor;
                following.next();
                if (!following.isKeyword("AS"))
                    break;
            }
            after_as = cursor.isKeyword("AS");
            if (cursor.is(DB::TokenType::OpeningRoundBracket)) {
                if (!cursor.skipBrackets())
                    return std::nullopt;
            }
            else {
                cursor.next();
            }
        }
    }

    if (!cursor.isKeyword("INSERT"))
        return std::nullopt;
    cursor.next();

    if (!cursor.isKeyword("INTO"))
        return std::nullopt;
    cursor.next();

    if (cursor.isKeyword("TABLE"))
        cursor.next();

    if (cursor.isKeyword("FUNCTION")) {
        cursor.next();
        if (!cursor.isName())
            return std::nullopt;
        cursor.next();
        if (!cursor.is(DB::TokenType::OpeningRoundBracket) || !cursor.skipBrackets())
            return std::nullopt;

        if (cursor.isKeyword("PARTITION")) {
            cursor.next();
            if (!cursor.isKeyword("BY"))
                return std::nullopt;
            cursor.next();

            // The expression ends at the next clause. Its first token is always part of it, so a
            // column named format or select doesn't end it.
            if (cursor.is(DB::TokenType::OpeningRoundBracket)) {
                if (!cursor.skipBrackets())
                    return std::nullopt;
            }
            else if (!cursor.atEnd()) {
                cursor.next();
            }
            while (
                !cursor.atEnd() &&
                !cursor.isKeyword("SETTINGS") &&
                !cursor.isKeyword("FORMAT") &&
                !cursor.isKeyword("VALUES") &&
                !cursor.isKeyword("SELECT")
            ) {
                if (cursor.is(DB::TokenType::OpeningRoundBracket)) {
                    if (!cursor.skipBrackets())
                        return std::nullopt;
                }
                else {
                    cursor.next();
                }
            }
        }
    }
    else {
        if (!cursor.skipName())
            return std::nullopt;

        if (cursor.is(DB::TokenType::Dot)) {
            cursor.next();
            if (!cursor.skipName())
                return std::nullopt;
        }
    }

    if (cursor.is(DB::TokenType::OpeningRoundBracket)) {
        // A column list, or a SELECT in brackets.
        TokenCursor after_bracket = cursor;
        after_bracket.next();
        if (!cursor.skipBrackets())
            return std::nullopt;

        // (select) or (with) can be a column list: only FORMAT and the clauses before it tell.
        if (
            (after_bracket.isKeyword("SELECT") || after_bracket.isKeyword("WITH") ||
             after_bracket.is(DB::TokenType::OpeningRoundBracket)) &&
            !cursor.isKeyword("FORMAT") && !cursor.isKeyword("SETTINGS") && !cursor.isKeyword("RETURNING")
        ) {
            return std::nullopt;
        }
    }

    if (cursor.isKeyword("RETURNING")) {
        cursor.next();
        if (!cursor.is(DB::TokenType::OpeningRoundBracket) || !cursor.skipBrackets())
            return std::nullopt;
    }

    if (cursor.isKeyword("SETTINGS")) {
        cursor.next();
        if (!cursor.skipSettings())
            return std::nullopt;
    }

    if (!cursor.isKeyword("FORMAT"))
        return std::nullopt;
    cursor.next();

    // A format is never named like a clause: FORMAT here is then a name in the clause before it.
    if (!cursor.isName() || isValuesFormat(cursor.get()) || cursor.isKeyword("SELECT") ||
        cursor.isKeyword("WITH") || cursor.isKeyword("VALUES") || cursor.isKeyword("SETTINGS"))
        return std::nullopt;

    auto data_begin = static_cast<std::size_t>(cursor.get().end - query.data());

    // With allow_settings_after_format_in_insert, a SETTINGS clause can follow the format name.
    TokenCursor after_format = cursor;
    after_format.next();
    if (after_format.isKeyword("SETTINGS")) {
        after_format.next();
        if (after_format.skipSettings()) {
            // The data starts after the last setting value. A clause that doesn't parse as
            // settings is data, as without that setting.
            data_begin = static_cast<std::size_t>(after_format.lastEnd() - query.data());
        }
    }

    return data_begin;
}

std::string replaceEscapeSequences(const std::string & query) {
    const auto data_begin = findInsertFormatData(query);
    if (!data_begin)
        return replaceEscapeSequencesInSql(query);

    // The inline data of INSERT ... FORMAT <name> is not SQL: send it as it is.
    const auto sql = query.substr(0, *data_begin);
    const auto replaced = replaceEscapeSequencesInSql(sql);
    if (replaced == sql)
        return query;

    return replaced + query.substr(*data_begin);
}

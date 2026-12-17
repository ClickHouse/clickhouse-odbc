#include "driver/escaping/lexer.h"

#include <gtest/gtest.h>

TEST(LexerCase, ParseString) {
    Token tok = Lexer("'2017-01-01'").Consume();

    ASSERT_EQ(tok.type, Token::STRING);
    ASSERT_EQ(tok.literal, "'2017-01-01'");
}

TEST(LexerCase, ParseIdent) {
    auto tok = Lexer("nonquoted").Consume();
    ASSERT_EQ(tok.type, Token::IDENT);
    tok = Lexer("nonquoted_string").Consume();
    ASSERT_EQ(tok.type, Token::IDENT);
    tok = Lexer("table.field").Consume();
    ASSERT_EQ(tok.type, Token::IDENT);
    tok = Lexer("`table`.`field`").Consume();
    ASSERT_STREQ(tok.literal.to_string().c_str(), "`table`.`field`");
    ASSERT_EQ(tok.type, Token::IDENT);
    tok = Lexer("Custom_SQL_Query.amount").Consume();
    ASSERT_STREQ(tok.literal.to_string().c_str(), "Custom_SQL_Query.amount");
}

TEST(LexerCase, ParseOtherEndsAtDelimiter) {
    Lexer lex("+2),");
    auto tok = lex.Consume();
    ASSERT_EQ(tok.type, Token::OTHER);
    ASSERT_EQ(tok.literal, "+2");
    ASSERT_EQ(lex.Consume().type, Token::RPARENT);
    ASSERT_EQ(lex.Consume().type, Token::COMMA);

    // At the start of a literal.
    Lexer literals("+\"a,b\"+$$c,d$$+'e,f'+`g,h`");
    for (const std::string literal : {"+", "\"a,b\"", "+", "$$c,d$$", "+", "'e,f'", "+", "`g,h`"}) {
        ASSERT_EQ(literals.Consume().literal.to_string(), literal);
    }
    // Not at a '$' that doesn't start a heredoc.
    tok = Lexer("+$a$b").Consume();
    ASSERT_EQ(tok.literal, "+$a$b");

    // Not at '}', which can come from a literal that the caller cut.
    tok = Lexer("+}").Consume();
    ASSERT_EQ(tok.type, Token::OTHER);
    ASSERT_EQ(tok.literal, "+}");
}

TEST(LexerCase, ParseDoubleQuotedName) {
    auto tok = Lexer("\"a)b, c\"").Consume();
    ASSERT_EQ(tok.type, Token::OTHER);
    ASSERT_EQ(tok.literal, "\"a)b, c\"");
    // Not closed: an ordinary token up to the next delimiter.
    tok = Lexer("\"a)").Consume();
    ASSERT_EQ(tok.type, Token::OTHER);
    ASSERT_EQ(tok.literal, "\"a");
}

TEST(LexerCase, ParseHeredoc) {
    auto tok = Lexer("$$a)b$$").Consume();
    ASSERT_EQ(tok.type, Token::STRING);
    ASSERT_EQ(tok.literal, "$$a)b$$");
    tok = Lexer("$tag$a $$ b$tag$").Consume();
    ASSERT_EQ(tok.type, Token::STRING);
    ASSERT_EQ(tok.literal, "$tag$a $$ b$tag$");
    // Not closed: an ordinary token up to the next delimiter.
    tok = Lexer("$$abc)").Consume();
    ASSERT_EQ(tok.type, Token::OTHER);
    ASSERT_EQ(tok.literal, "$$abc");
}

TEST(LexerCase, ParseComment) {
    Lexer lex("1 /* a, /* b */ ) */ -- c, d\n2");
    lex.SetEmitSpaces(true);
    for (const std::string literal : {"1", " ", "/* a, /* b */ ) */", " ", "-- c, d", "\n", "2"}) {
        ASSERT_EQ(lex.Consume().literal.to_string(), literal);
    }

    Lexer skipped("1 /* a */ 2");
    ASSERT_EQ(skipped.Consume().literal.to_string(), "1");
    ASSERT_EQ(skipped.Consume().literal.to_string(), "2");
}

TEST(LexerCase, ParseNameWithDollar) {
    Lexer lex("foo$tag$ , bar$tag$");
    auto tok = lex.Consume();
    ASSERT_EQ(tok.type, Token::IDENT);
    ASSERT_EQ(tok.literal.to_string(), "foo$tag$");
    ASSERT_EQ(lex.Consume().type, Token::COMMA);
    ASSERT_EQ(lex.Consume().literal.to_string(), "bar$tag$");
}

TEST(LexerCase, ParseEscapedBacktick) {
    auto tok = Lexer("`x\\`y`").Consume();
    ASSERT_EQ(tok.type, Token::IDENT);
    ASSERT_EQ(tok.literal.to_string(), "`x\\`y`");
}

TEST(LexerCase, ParseUnicodeQuotes) {
    auto tok = Lexer("\xE2\x80\x98" "a,b\xE2\x80\x99").Consume();
    ASSERT_EQ(tok.type, Token::STRING);
    ASSERT_EQ(tok.literal.to_string(), "\xE2\x80\x98" "a,b\xE2\x80\x99");
    tok = Lexer("\xE2\x80\x9C" "a,b\xE2\x80\x9D").Consume();
    ASSERT_EQ(tok.type, Token::OTHER);
    ASSERT_EQ(tok.literal.to_string(), "\xE2\x80\x9C" "a,b\xE2\x80\x9D");
}

TEST(LexerCase, ParseArray) {
    Lexer lex("[7,[8,'],'],9][2],");
    auto tok = lex.Consume();
    ASSERT_EQ(tok.type, Token::OTHER);
    ASSERT_EQ(tok.literal.to_string(), "[7,[8,'],'],9][2]");
    ASSERT_EQ(lex.Consume().type, Token::COMMA);
}

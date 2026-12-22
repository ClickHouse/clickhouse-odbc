#include "driver/escaping/lexer.h"

#include <gtest/gtest.h>

#include <cstring>
#include <string>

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

TEST(LexerCase, ParseOperators) {
    Lexer lex("1+-2||'a'");
    ASSERT_EQ(lex.Consume(Token::NUMBER).literal, "1");
    ASSERT_EQ(lex.Consume(Token::OTHER).literal, "+");
    ASSERT_EQ(lex.Consume(Token::OTHER).literal, "-");
    ASSERT_EQ(lex.Consume(Token::NUMBER).literal, "2");
    ASSERT_EQ(lex.Consume(Token::OTHER).literal, "||");
    ASSERT_EQ(lex.Consume(Token::STRING).literal, "'a'");
    ASSERT_EQ(lex.Consume().type, Token::EOS);
}

TEST(LexerCase, ParseQuotedText) {
    auto tok = Lexer("$$a)b$$").Consume();
    ASSERT_EQ(tok.type, Token::STRING);
    ASSERT_EQ(tok.literal, "$$a)b$$");
    tok = Lexer("$tag$a,b$tag$").Consume();
    ASSERT_EQ(tok.type, Token::STRING);
    ASSERT_EQ(tok.literal, "$tag$a,b$tag$");
    tok = Lexer("\"a,b\"").Consume();
    ASSERT_EQ(tok.type, Token::IDENT);
    ASSERT_EQ(tok.literal, "\"a,b\"");
    tok = Lexer("\"t\".`c`.d").Consume();
    ASSERT_EQ(tok.type, Token::IDENT);
    ASSERT_EQ(tok.literal, "\"t\".`c`.d");
}

TEST(LexerCase, ParseSpacesAndAsteriskAfterDot) {
    // The server reads `t. x`, `t./* c */x` and `t.*` as qualified names
    for (const char * text : {"`abc`. x", "\"t\". x", "t./* c */x", "t.*", "\"t\".*", "t.\n`c`.*"}) {
        Lexer lex(StringView(text, strlen(text)));
        const auto tok = lex.Consume();
        ASSERT_EQ(tok.type, Token::IDENT) << text;
        ASSERT_EQ(tok.literal.to_string(), text);
        ASSERT_EQ(lex.Consume().type, Token::EOS) << text;
    }

    // A '*' ends the name
    Lexer lex("t.*.a");
    ASSERT_EQ(lex.Consume().literal, "t.*");
    ASSERT_EQ(lex.Consume().type, Token::OTHER);
}

TEST(LexerCase, ParseTupleIndex) {
    Lexer lex("\"t\".1.a.2)");
    auto tok = lex.Consume();
    ASSERT_EQ(tok.type, Token::IDENT);
    ASSERT_EQ(tok.literal, "\"t\".1.a.2");
    ASSERT_EQ(lex.Consume().type, Token::RPARENT);
}

TEST(LexerCase, ParseSquareBrackets) {
    Lexer lex("[1,2]");
    ASSERT_EQ(lex.Consume(Token::LSQUARE).literal, "[");
    ASSERT_EQ(lex.Consume(Token::NUMBER).literal, "1");
    ASSERT_EQ(lex.Consume(Token::COMMA).literal, ",");
    ASSERT_EQ(lex.Consume(Token::NUMBER).literal, "2");
    ASSERT_EQ(lex.Consume(Token::RSQUARE).literal, "]");
}

TEST(LexerCase, ParseKeyword) {
    ASSERT_EQ(Lexer("fn").Consume().type, Token::FN);
    ASSERT_EQ(Lexer("Length").Consume().type, Token::FN_LENGTH);
    ASSERT_EQ(Lexer("fn.length").Consume().type, Token::IDENT);
    ASSERT_EQ(Lexer("`fn`").Consume().type, Token::IDENT);
    ASSERT_EQ(Lexer("\"Length\"").Consume().type, Token::IDENT);
    ASSERT_EQ(Lexer("\"café\"").Consume().type, Token::IDENT);
}

TEST(LexerCase, ParseSpacesAndComments) {
    Lexer lex("a /* b */ -- c\ne");
    ASSERT_EQ(lex.Consume(Token::IDENT).literal, "a");
    ASSERT_EQ(lex.Consume(Token::IDENT).literal, "e");

    Lexer spaces("a /* b */ -- c\ne");
    spaces.SetEmitSpaces(true);
    std::string text;
    for (auto tok = spaces.Consume(); tok.type != Token::EOS; tok = spaces.Consume()) {
        ASSERT_TRUE(tok.type == Token::IDENT || tok.type == Token::SPACE) << tok.literal.to_string();
        text += tok.literal.to_string();
    }
    ASSERT_EQ(text, "a /* b */ -- c\ne");
}

TEST(LexerCase, ParseInvalid) {
    for (const char * text : {"'a", "\"a", "`a", "/* a", "$$a", "$tag$a", "abc.", "abc..abc", "abc. ", "abc./* c */", "abc.$t$x"}) {
        ASSERT_EQ(Lexer(StringView(text, strlen(text))).Consume().type, Token::INVALID) << text;
    }
    ASSERT_EQ(Lexer("$ a").Consume().type, Token::OTHER);
    ASSERT_EQ(Lexer("\\").Consume().type, Token::OTHER);
}

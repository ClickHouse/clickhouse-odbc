#include "driver/utils/read_only_query.h"

#include <gtest/gtest.h>

#include <string_view>

TEST(ReadOnlyQuery, Reads) {
    for (const std::string_view query : {
        "SELECT 1",
        "select 1",
        "SeLeCt(1)",
        "SHOW TABLES",
        "DESCRIBE TABLE t",
        "DESC t",
        "EXISTS TABLE t",
        "  \t\r\n SELECT 1",
        "-- a comment\nSELECT 1",
        "/* a comment */ SELECT 1",
        "SELECT/**/1",
        "SELECT 1;",
        "SELECT 1 ; -- a comment\n ; /* a comment */ ",
        "SELECT 1 -- a comment without a new line",
        "SELECT ';INSERT INTO t VALUES (1)', \"$\", `#`, '--', '/*'",
        "SELECT 'it''s', 'a\\'b', 'a\\\\'",
        "SELECT 'é', /* é */ 1 -- é",
        "SELECT x'4142', b'01'",
        "SELECT into, outfile FROM t",
        "SELECT * FROM system.tables WHERE (1 == 1) ORDER BY name",
        "SELECT 1 AS INTO_OUTFILE",
        // Block comments nest, as in the lexer of the server.
        "SELECT 1 /* /* nested */ */",
        "/* a /* b */ c */ SELECT 1",
        "/* /* /* three levels */ */ */ SELECT 1",
        "SELECT /* a /* b */ ; INSERT INTO t VALUES (1) */ 1",
        "SELECT 1 /* /* */ ; INSERT INTO t SELECT 2 -- */",
        "SELECT 1 /* a */ /* b */",
        "SELECT 1 /**/",
        "SELECT 1 /*/ a */",
        // The lexer of the server reads these as the server does.
        "SELECT 1 # a comment",
        "SELECT 1 #!a comment",
        "SELECT 1 // a comment",
        "SELECT $$a$$",
        "SELECT $tag$a$tag$",
        "SELECT $$;INSERT INTO t VALUES (1)$$",
        "SELECT * FROM t$1",
        "SELECT \xE2\x80\x98" "a\xE2\x80\x99",
        "SELECT \xE2\x80\x9C" "a\xE2\x80\x9D",
        "SELECT\xC2\xA0" "1",
        "\xEF\xBB\xBFSELECT 1",
        "SELECT 1 \\G",
        "SELECT 1\\G ; -- a comment",
    }) {
        EXPECT_TRUE(isReadOnlyQuery(query)) << query;
    }
}

TEST(ReadOnlyQuery, NotReads) {
    for (const std::string_view query : {
        "",
        "   ",
        "-- a comment only",
        "/* a comment only */",
        ";",
        "; SELECT 1",
        "INSERT INTO t VALUES (1)",
        "insert into t select 1",
        "CREATE TABLE t (x UInt32) ENGINE = Memory",
        "ALTER TABLE t DELETE WHERE 1",
        "WITH 1 AS x SELECT x",
        "EXPLAIN SELECT 1",
        "(SELECT 1)",
        "SELECTX 1",
        "SELECT_1",
        "SELECT 1; INSERT INTO t VALUES (1)",
        "SELECT 1;INSERT INTO t VALUES (1)",
        "SELECT 1; SELECT 2",
        "SELECT 1 INTO OUTFILE 'file.csv'",
        "select 1 into outfile 'file.csv'",
        "SELECT 1 INTO /* a comment */ OUTFILE 'file.csv'",
        "SELECT 1 INTO\n-- a comment\nOUTFILE 'file.csv'",
        "SELECT 'open",
        "SELECT 'open\\'",
        "SELECT \"open",
        "SELECT `open",
        "SELECT 1 /* open",
        "SELECT 1 /* /* nested, open */",
        "SELECT 1 /* /* /* nested, open */ */",
        "SELECT 1 /*/",
        "SELECT 1 \\G INSERT INTO t VALUES (1)",
        // Tokens that the lexer of the server does not know: a `#` without a space or `!` after it,
        // a backslash, a single `!`, and a character outside ASCII outside quotes and comments.
        "SELECT 1 #a",
        "SELECT 1 \\ 2",
        "SELECT 1 !",
        "SELECT \xC3\xA9",
        // The server reads a Unicode quote as a string, so these are not one query.
        "SELECT \xE2\x80\x98'\xE2\x80\x99; INSERT INTO t VALUES (1) -- '",
        "SELECT 1 /* /* */ ' */; INSERT INTO t VALUES (1) -- '",
        "SELECT 1 # '\n; INSERT INTO t VALUES (1) -- '",
        "SELECT 1 // '\n; INSERT INTO t VALUES (1) -- '",
        // The server reads a nested comment up to its last `*/`, so these are writes. The `/*` and
        // the `*/` of `/*/` overlap: the server reads it as the start of a comment.
        "/* /*/ SELECT 1 -- */ */ INSERT INTO t SELECT 2",
        "/* /* */ SELECT 1 -- */ INSERT INTO t SELECT 2",
        "/* a /* b */ c */ INSERT INTO t SELECT 2",
        "/*/ SELECT 1 -- */ INSERT INTO t SELECT 2",
    }) {
        EXPECT_FALSE(isReadOnlyQuery(query)) << query;
    }
}

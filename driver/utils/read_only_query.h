#pragma once

#include <string_view>

// Returns true if `query` is a read, i.e. the driver can send it again without writing data twice.
//
// The query is read with the lexer of the server (contrib/clickhouse-lexer), as for the parameter
// markers. So strings, quoted names, heredocs and comments (`--`, `#`, `//`, nested `/* */`) are
// read as the server reads them. A query is a read only if:
// - its first word, after white space and comments, is SELECT, SHOW, DESCRIBE, DESC or EXISTS
//   (case-insensitive);
// - it has no second query after a `;` or a `\G`;
// - it has no INTO OUTFILE;
// - the lexer finds no error in it, e.g. a quoted string, a quoted name or a comment that is not
//   closed, or a character that it does not know.
//
// Everything else is not a read, e.g. INSERT, WITH, EXPLAIN, a query that starts with `(`, and an
// empty query. So, if the function is not sure, the query is not a read.
bool isReadOnlyQuery(std::string_view query);

#pragma once

#include <string_view>

// Returns true if `query` is a read, i.e. the driver can send it again without writing data twice.
//
// A query is a read only if:
// - its first word, after white space and comments, is SELECT, SHOW, DESCRIBE, DESC or EXISTS
//   (case-insensitive);
// - it has no second query after a `;`;
// - it has no INTO OUTFILE;
// - no quoted string, quoted identifier or comment is left open.
//
// Block comments nest, as in the lexer of the server: `/* a /* b */ c */` is one comment.
//
// Everything else is not a read, e.g. INSERT, WITH, EXPLAIN, a query that starts with `(`, and an
// empty query. The function also returns false for SQL that it does not read in the same way as the
// server: heredocs (`$$...$$`), `#` and `//` comments, and characters outside ASCII (e.g. Unicode
// quotes) outside quotes and comments. So, if the function is not sure, the query is not a read.
bool isReadOnlyQuery(std::string_view query);

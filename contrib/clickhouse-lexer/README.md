# ClickHouse SQL lexer

The SQL lexer of the ClickHouse server (`src/Parsers/Lexer.cpp`). The driver uses it to find the
parameter markers (`?` and `@name`) of a query, so that it reads strings, quoted names, heredocs
and comments as the server does.

- `Parsers/Lexer.cpp`, `Parsers/Lexer.h`, `Parsers/clickhouse_lexer.h`: copies of the upstream
  files, with no changes. `VERSION.txt` is the ClickHouse release of the copies. (Not `VERSION`:
  this directory is an include directory, and on a case-insensitive file system the
  `#include <version>` of the C++ standard library finds a file of that name.)
- `Parsers/LexerStandalone.h`: a local file, not the upstream file of the same name. The upstream
  file is for a WebAssembly build with no standard library. The local file has the same helper
  functions for a normal build.
- `LICENSE`: the license of ClickHouse (Apache License 2.0).

`Lexer.cpp` is compiled with `LEXER_STANDALONE_BUILD`, the mode that ClickHouse uses for the
WebAssembly lexer of its play page. In this mode, `getTokenName` and `getErrorTokenDescription`
are not compiled: do not call them.

To update the copies, run `contrib/clickhouse-lexer/sync.sh <release tag>`, for example with the
newest LTS release. Do not change the copied files here: change them in ClickHouse.

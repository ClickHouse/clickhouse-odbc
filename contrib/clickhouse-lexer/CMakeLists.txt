# The SQL lexer of ClickHouse (src/Parsers/Lexer.cpp of the server), see README.md.
add_library (_clickhouse_lexer STATIC
    Parsers/Lexer.cpp
    Parsers/Lexer.h
    Parsers/LexerStandalone.h
    Parsers/clickhouse_lexer.h
)

# Build Lexer.cpp without the other ClickHouse headers: it then includes Parsers/LexerStandalone.h,
# which is the local replacement of the upstream file. Users of the library include Parsers/Lexer.h
# without this definition; only Lexer.cpp needs it.
target_compile_definitions (_clickhouse_lexer PRIVATE LEXER_STANDALONE_BUILD)
target_include_directories (_clickhouse_lexer PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

add_library (ch_contrib::clickhouse_lexer ALIAS _clickhouse_lexer)

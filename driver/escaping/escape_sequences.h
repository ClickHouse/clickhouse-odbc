#pragma once

#include <cstddef>
#include <optional>
#include <string>

/** Replaces ODBC escape-sequence into a ClickHouse SQL-dialect.
 *
 * The inline data of an INSERT ... FORMAT <name> query is not SQL, so it is left as it is
 * (see findInsertFormatData()).
 *
 * In case of error, input is returned as-is, with no modifications.
 */
std::string replaceEscapeSequences(const std::string & query);

/** Finds the inline data of an INSERT ... FORMAT <name> query.
 *
 * Returns the offset right after the format name: the server reads everything from there on as data
 * in that format, not as SQL. Returns nothing for every other query, and also for FORMAT Values,
 * INSERT ... VALUES, INSERT ... SELECT and INSERT ... FROM INFILE, where there is no inline data
 * or the data is SQL.
 */
std::optional<std::size_t> findInsertFormatData(const std::string & query);

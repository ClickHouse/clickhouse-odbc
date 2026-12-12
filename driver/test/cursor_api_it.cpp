#include "driver/platform/platform.h"
#include "driver/test/client_utils.h"
#include "driver/test/client_test_base.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <iterator>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

// Tests of the cursor functions SQLFetchScroll, SQLCloseCursor, SQLFreeStmt(SQL_CLOSE) and SQLCancel,
// and of the cursor state errors that the ODBC specification defines for them.
// The expected results are from the Microsoft ODBC Programmer's Reference.

namespace {

SQLRETURN execDirect(SQLHSTMT stmt, const std::string & query)
{
    auto query_encoded = fromUTF8<PTChar>(query);
    return SQLExecDirect(stmt, ptcharCast(query_encoded.data()), SQL_NTS);
}

SQLRETURN prepare(SQLHSTMT stmt, const std::string & query)
{
    auto query_encoded = fromUTF8<PTChar>(query);
    return SQLPrepare(stmt, ptcharCast(query_encoded.data()), SQL_NTS);
}

// The SQLSTATE of the first diagnostic record of the statement, or an empty string if there is none.
std::string sqlState(SQLHSTMT stmt)
{
    PTChar state[6] = {};
    SQLINTEGER native = 0;
    PTChar text[1024] = {};
    SQLSMALLINT text_len = 0;
    const auto rc = SQLGetDiagRec(
        SQL_HANDLE_STMT, stmt, 1, ptcharCast(state), &native, ptcharCast(text), std::size(text), &text_len);
    if (!SQL_SUCCEEDED(rc))
        return {};
    return toUTF8(state);
}

SQLBIGINT getInt64(SQLHSTMT stmt, SQLUSMALLINT column = 1)
{
    SQLBIGINT value = 0;
    SQLLEN indicator = 0;
    ODBC_CALL_ON_STMT_THROW(stmt, SQLGetData(stmt, column, SQL_C_SBIGINT, &value, sizeof(value), &indicator));
    if (indicator != static_cast<SQLLEN>(sizeof(value)))
        throw std::runtime_error("Unexpected indicator value " + std::to_string(indicator));
    return value;
}

// Reads column 1 of the next `count` rows, or of all the remaining rows if `count` is not given.
std::vector<SQLBIGINT> fetchRows(SQLHSTMT stmt, std::size_t count = std::numeric_limits<std::size_t>::max())
{
    std::vector<SQLBIGINT> rows;
    while (rows.size() < count) {
        const auto rc = SQLFetch(stmt);
        if (rc == SQL_NO_DATA)
            break;
        ODBC_CALL_ON_STMT_THROW(stmt, rc);
        rows.push_back(getInt64(stmt));
    }
    return rows;
}

std::vector<SQLBIGINT> sequence(SQLBIGINT first, std::size_t count)
{
    std::vector<SQLBIGINT> result(count);
    for (std::size_t i = 0; i < count; ++i)
        result[i] = first + static_cast<SQLBIGINT>(i);
    return result;
}

// The text of a bound SQL_C_CHAR buffer up to its terminator, with no read past the end of the buffer.
template <std::size_t size>
std::string textOf(const SQLCHAR (&buffer)[size])
{
    const auto * begin = reinterpret_cast<const char *>(buffer);
    return std::string(begin, std::find(begin, begin + size, '\0'));
}

std::string numbersQuery(std::size_t count, SQLBIGINT first = 0)
{
    return "SELECT toInt64(number + " + std::to_string(first) + ") FROM numbers(" + std::to_string(count) + ") ORDER BY number";
}

enum class FetchNextMethod {
    Fetch,
    FetchScrollNext,
    FetchScrollNextWithOffset,
    FetchAndFetchScrollMixed,
};

std::string fetchNextMethodName(FetchNextMethod method)
{
    switch (method) {
        case FetchNextMethod::Fetch: return "Fetch";
        case FetchNextMethod::FetchScrollNext: return "FetchScrollNext";
        case FetchNextMethod::FetchScrollNextWithOffset: return "FetchScrollNextWithOffset";
        case FetchNextMethod::FetchAndFetchScrollMixed: return "FetchAndFetchScrollMixed";
    }
    return "Unknown";
}

// A second connection for the queries that check the server state. With AutoSessionId, all the statements of
// one connection use one server session, and the server runs only one query at a time in a session.
class ObserverConnection
{
public:
    explicit ObserverConnection(SQLHENV henv)
    {
        ODBC_CALL_ON_ENV_THROW(henv, SQLAllocHandle(SQL_HANDLE_DBC, henv, &dbc));
        auto dsn = fromUTF8<PTChar>(TestEnvironment::getInstance().getDSN());
        try {
            ODBC_CALL_ON_DBC_THROW(dbc, SQLConnect(dbc, ptcharCast(dsn.data()), SQL_NTS, nullptr, 0, nullptr, 0));
        } catch (...) {
            SQLFreeHandle(SQL_HANDLE_DBC, dbc);
            throw;
        }
    }

    ObserverConnection(const ObserverConnection &) = delete;
    ObserverConnection & operator=(const ObserverConnection &) = delete;

    ~ObserverConnection()
    {
        SQLDisconnect(dbc);
        SQLFreeHandle(SQL_HANDLE_DBC, dbc);
    }

    // Column 1 of the first row of the query result.
    SQLBIGINT queryInt64(const std::string & query)
    {
        SQLHSTMT stmt = nullptr;
        ODBC_CALL_ON_DBC_THROW(dbc, SQLAllocHandle(SQL_HANDLE_STMT, dbc, &stmt));
        auto free_stmt = [](SQLHSTMT handle) { SQLFreeHandle(SQL_HANDLE_STMT, handle); };
        auto stmt_cleanup = std::unique_ptr<void, decltype(free_stmt)>(stmt, free_stmt);

        ODBC_CALL_ON_STMT_THROW(stmt, execDirect(stmt, query));
        ODBC_CALL_ON_STMT_THROW(stmt, SQLFetch(stmt));
        return getInt64(stmt);
    }

private:
    SQLHDBC dbc = nullptr;
};

} // namespace

class CursorApiTest
    : public ClientTestBase
{
};

// SQL_FETCH_NEXT. SQLFetchScroll(SQL_FETCH_NEXT) is equivalent to SQLFetch, ignores FetchOffset,
// and can be mixed with calls to SQLFetch on the same cursor.

class FetchNextTest
    : public ClientTestWithParamBase<std::tuple<FetchNextMethod, std::size_t>>
{
protected:
    SQLRETURN fetchNext(FetchNextMethod method, std::size_t call_number)
    {
        switch (method) {
            case FetchNextMethod::Fetch:
                return SQLFetch(hstmt);
            case FetchNextMethod::FetchScrollNext:
                return SQLFetchScroll(hstmt, SQL_FETCH_NEXT, 0);
            case FetchNextMethod::FetchScrollNextWithOffset:
                return SQLFetchScroll(hstmt, SQL_FETCH_NEXT, 3);
            case FetchNextMethod::FetchAndFetchScrollMixed:
                return (call_number % 2 == 0 ? SQLFetch(hstmt) : SQLFetchScroll(hstmt, SQL_FETCH_NEXT, 0));
        }
        throw std::logic_error("Unknown fetch method");
    }
};

TEST_P(FetchNextTest, ReturnsAllRowsThenNoData)
{
    const auto [method, row_count] = GetParam();

    STMT_OK(execDirect(hstmt, numbersQuery(row_count)));

    std::vector<SQLBIGINT> rows;
    std::size_t call_number = 0;
    while (true) {
        const auto rc = fetchNext(method, call_number++);
        if (rc == SQL_NO_DATA)
            break;
        ASSERT_EQ(rc, SQL_SUCCESS) << extract_diagnostics(hstmt, SQL_HANDLE_STMT);
        ASSERT_LT(rows.size(), row_count);
        rows.push_back(getInt64(hstmt));
    }
    EXPECT_EQ(rows, sequence(0, row_count));

    // A fetch after the end of the result set returns SQL_NO_DATA again.
    EXPECT_EQ(fetchNext(method, call_number++), SQL_NO_DATA);
    EXPECT_EQ(fetchNext(method, call_number++), SQL_NO_DATA);
}

INSTANTIATE_TEST_SUITE_P(
    CursorApi,
    FetchNextTest,
    ::testing::Combine(
        ::testing::Values(
            FetchNextMethod::Fetch,
            FetchNextMethod::FetchScrollNext,
            FetchNextMethod::FetchScrollNextWithOffset,
            FetchNextMethod::FetchAndFetchScrollMixed
        ),
        ::testing::Values(0, 1, 250) // 250 rows: more than the driver prefetches at once.
    ),
    [] (const auto & param_info) {
        return fetchNextMethodName(std::get<0>(param_info.param))
            + "_" + std::to_string(std::get<1>(param_info.param)) + "Rows";
    }
);

// The cursor is forward-only (the default SQL_ATTR_CURSOR_TYPE), so every other FetchOrientation gives HY106.
// The Driver Manager returns HY106 itself for SQL_FETCH_BOOKMARK with bookmarks off and for an invalid value;
// the driver returns it for the other orientations. An error that applies to the entire function leaves
// the cursor position unchanged.

class FetchScrollOrientationTest
    : public ClientTestWithParamBase<std::tuple<std::string, SQLSMALLINT, SQLLEN>>
{
};

TEST_P(FetchScrollOrientationTest, ForwardOnlyCursorRejectsOrientation)
{
    const auto & [name, orientation, offset] = GetParam();

    SQLULEN cursor_type = 0;
    STMT_OK(SQLGetStmtAttr(hstmt, SQL_ATTR_CURSOR_TYPE, &cursor_type, sizeof(cursor_type), nullptr));
    ASSERT_EQ(cursor_type, SQL_CURSOR_FORWARD_ONLY);

    STMT_OK(execDirect(hstmt, numbersQuery(3)));

    // Before the first fetch.
    EXPECT_EQ(SQLFetchScroll(hstmt, orientation, offset), SQL_ERROR);
    EXPECT_EQ(sqlState(hstmt), "HY106");

    STMT_OK(SQLFetchScroll(hstmt, SQL_FETCH_NEXT, 0));
    EXPECT_EQ(getInt64(hstmt), 0);

    // In the middle of the result set.
    EXPECT_EQ(SQLFetchScroll(hstmt, orientation, offset), SQL_ERROR);
    EXPECT_EQ(sqlState(hstmt), "HY106");

    STMT_OK(SQLFetchScroll(hstmt, SQL_FETCH_NEXT, 0));
    EXPECT_EQ(getInt64(hstmt), 1);
    STMT_OK(SQLFetchScroll(hstmt, SQL_FETCH_NEXT, 0));
    EXPECT_EQ(getInt64(hstmt), 2);
    EXPECT_EQ(SQLFetchScroll(hstmt, SQL_FETCH_NEXT, 0), SQL_NO_DATA);
}

INSTANTIATE_TEST_SUITE_P(
    CursorApi,
    FetchScrollOrientationTest,
    ::testing::Values(
        std::make_tuple("Prior", SQL_FETCH_PRIOR, 0),
        std::make_tuple("First", SQL_FETCH_FIRST, 0),
        std::make_tuple("Last", SQL_FETCH_LAST, 0),
        std::make_tuple("Absolute1", SQL_FETCH_ABSOLUTE, 1),
        std::make_tuple("AbsoluteMinus1", SQL_FETCH_ABSOLUTE, -1),
        std::make_tuple("Relative0", SQL_FETCH_RELATIVE, 0),
        std::make_tuple("Relative1", SQL_FETCH_RELATIVE, 1),
        std::make_tuple("BookmarkWithBookmarksOff", SQL_FETCH_BOOKMARK, 0),
        std::make_tuple("InvalidOrientation", 100, 0)
    ),
    [] (const auto & param_info) {
        return std::get<0>(param_info.param);
    }
);

// SQLFetchScroll with a rowset of several rows and bound columns. Only buffers large enough for the values
// (a truncation in a bound column is #657), and no SQLGetData (with a rowset size above 1 that is #701).

enum class BindType {
    ColumnWise,
    RowWise,
};

class FetchScrollRowsetTest
    : public ClientTestWithParamBase<BindType>
{
};

TEST_P(FetchScrollRowsetTest, ReturnsRowsetsWithStatusAndCount)
{
    constexpr std::size_t rowset_size = 3;
    constexpr std::size_t row_count = 7;
    constexpr std::size_t text_size = 8;

    // Column-wise binding: one array for each column.
    SQLBIGINT numbers[rowset_size] = {};
    SQLLEN number_indicators[rowset_size] = {};
    SQLCHAR texts[rowset_size][text_size] = {};
    SQLLEN text_indicators[rowset_size] = {};

    // Row-wise binding: one structure for each row.
    struct Row {
        SQLBIGINT number;
        SQLLEN number_indicator;
        SQLCHAR text[text_size];
        SQLLEN text_indicator;
    } rows[rowset_size] = {};

    SQLULEN rows_fetched = 12345;
    SQLUSMALLINT row_status[rowset_size] = {};

    STMT_OK(SQLSetStmtAttr(hstmt, SQL_ATTR_ROW_ARRAY_SIZE, reinterpret_cast<SQLPOINTER>(rowset_size), 0));
    STMT_OK(SQLSetStmtAttr(hstmt, SQL_ATTR_ROWS_FETCHED_PTR, &rows_fetched, 0));
    STMT_OK(SQLSetStmtAttr(hstmt, SQL_ATTR_ROW_STATUS_PTR, row_status, 0));

    if (GetParam() == BindType::RowWise) {
        STMT_OK(SQLSetStmtAttr(hstmt, SQL_ATTR_ROW_BIND_TYPE, reinterpret_cast<SQLPOINTER>(sizeof(Row)), 0));
        // BufferLength is ignored for a fixed-length C type.
        STMT_OK(SQLBindCol(hstmt, 1, SQL_C_SBIGINT, &rows[0].number, 0, &rows[0].number_indicator));
        STMT_OK(SQLBindCol(hstmt, 2, SQL_C_CHAR, rows[0].text, sizeof(rows[0].text), &rows[0].text_indicator));
    } else {
        STMT_OK(SQLSetStmtAttr(hstmt, SQL_ATTR_ROW_BIND_TYPE, reinterpret_cast<SQLPOINTER>(SQL_BIND_BY_COLUMN), 0));
        // BufferLength is ignored for a fixed-length C type: the element size is the size of the C type.
        STMT_OK(SQLBindCol(hstmt, 1, SQL_C_SBIGINT, numbers, 0, number_indicators));
        STMT_OK(SQLBindCol(hstmt, 2, SQL_C_CHAR, texts, sizeof(texts[0]), text_indicators));
    }

    STMT_OK(execDirect(hstmt,
        "SELECT toInt64(number * 10), toString(number) FROM numbers(" + std::to_string(row_count) + ") ORDER BY number"));

    std::size_t first_row = 0;
    while (first_row < row_count) {
        const auto expected_rows = std::min(rowset_size, row_count - first_row);

        // Values that the driver never writes, so that each check sees what this fetch wrote.
        // (SQL_ROW_SUCCESS is 0, the value of a zero-initialized array.)
        constexpr SQLUSMALLINT status_not_set = 0xFFFF;
        rows_fetched = 12345;
        std::fill(std::begin(row_status), std::end(row_status), status_not_set);
        std::fill(std::begin(numbers), std::end(numbers), SQLBIGINT{-1});
        std::fill(std::begin(number_indicators), std::end(number_indicators), SQLLEN{-12345});
        std::fill(std::begin(text_indicators), std::end(text_indicators), SQLLEN{-12345});
        for (auto & text : texts)
            std::fill(std::begin(text), std::end(text), SQLCHAR{'X'});
        for (auto & row : rows) {
            row.number = -1;
            row.number_indicator = -12345;
            std::fill(std::begin(row.text), std::end(row.text), SQLCHAR{'X'});
            row.text_indicator = -12345;
        }

        ASSERT_EQ(SQLFetchScroll(hstmt, SQL_FETCH_NEXT, 0), SQL_SUCCESS) << extract_diagnostics(hstmt, SQL_HANDLE_STMT);
        ASSERT_EQ(rows_fetched, expected_rows);

        for (std::size_t i = 0; i < rowset_size; ++i) {
            if (i >= expected_rows) {
                EXPECT_EQ(row_status[i], SQL_ROW_NOROW) << "row " << i;
                continue;
            }

            EXPECT_EQ(row_status[i], SQL_ROW_SUCCESS) << "row " << i;

            const auto expected_number = static_cast<SQLBIGINT>((first_row + i) * 10);
            const auto expected_text = std::to_string(first_row + i);
            const auto expected_text_bytes = static_cast<SQLLEN>(expected_text.size());

            if (GetParam() == BindType::RowWise) {
                EXPECT_EQ(rows[i].number, expected_number) << "row " << i;
                EXPECT_EQ(rows[i].number_indicator, static_cast<SQLLEN>(sizeof(SQLBIGINT))) << "row " << i;
                EXPECT_EQ(rows[i].text_indicator, expected_text_bytes) << "row " << i;
                EXPECT_EQ(textOf(rows[i].text), expected_text) << "row " << i;
            } else {
                EXPECT_EQ(numbers[i], expected_number) << "row " << i;
                EXPECT_EQ(number_indicators[i], static_cast<SQLLEN>(sizeof(SQLBIGINT))) << "row " << i;
                EXPECT_EQ(text_indicators[i], expected_text_bytes) << "row " << i;
                EXPECT_EQ(textOf(texts[i]), expected_text) << "row " << i;
            }
        }

        first_row += expected_rows;
    }

    // On SQL_NO_DATA, the rows fetched buffer is set to 0.
    rows_fetched = 12345;
    EXPECT_EQ(SQLFetchScroll(hstmt, SQL_FETCH_NEXT, 0), SQL_NO_DATA);
    EXPECT_EQ(rows_fetched, SQLULEN{0});
}

INSTANTIATE_TEST_SUITE_P(
    CursorApi,
    FetchScrollRowsetTest,
    ::testing::Values(BindType::ColumnWise, BindType::RowWise),
    [] (const auto & param_info) {
        return std::string(param_info.param == BindType::RowWise ? "RowWise" : "ColumnWise");
    }
);

// SQLCloseCursor and SQLFreeStmt(SQL_CLOSE) close the cursor and discard the pending results. The driver does
// this by aborting the HTTP response, so the query of a result set that is not read to its end stops on the
// server. The statement can then run again (a prepared statement stays prepared), and the connection stays usable.
// Not tested: SQLCloseCursor with no open cursor must give 24000 (#712).

enum class CloseMethod {
    CloseCursor,
    FreeStmtClose,
};

enum class Execution {
    Direct,
    Prepared,
};

enum class ReadState {
    PartlyRead,
    ReadToEnd,
};

class CloseCursorTest
    : public ClientTestWithParamBase<std::tuple<CloseMethod, Execution, ReadState>>
{
protected:
    SQLRETURN closeCursor(CloseMethod method)
    {
        return (method == CloseMethod::CloseCursor ? SQLCloseCursor(hstmt) : SQLFreeStmt(hstmt, SQL_CLOSE));
    }

    SQLBIGINT runningQueryCount(ObserverConnection & observer, const std::string & query_id)
    {
        // On a cluster (ClickHouse Cloud), the query can run on another replica.
        std::string processes = "system.processes";
        if (observer.queryInt64("SELECT count() FROM system.clusters WHERE cluster = 'default'") > 1)
            processes = "clusterAllReplicas(default, system.processes)";
        return observer.queryInt64("SELECT count() FROM " + processes + " WHERE query_id = '" + query_id + "'");
    }

    bool waitUntilQueryEnds(
        ObserverConnection & observer, const std::string & query_id, std::chrono::steady_clock::time_point deadline)
    {
        using namespace std::chrono_literals;
        while (true) {
            const auto count = runningQueryCount(observer, query_id);
            const auto now = std::chrono::steady_clock::now();
            if (count == 0)
                return now <= deadline;
            if (now > deadline)
                return false;
            std::this_thread::sleep_for(100ms);
        }
    }

    // Reads the first rows of the result set, then closes the cursor.
    void readThenClose(ObserverConnection & observer, CloseMethod method, ReadState read_state, std::size_t rows_to_read)
    {
        using namespace std::chrono_literals;

        EXPECT_EQ(fetchRows(hstmt, rows_to_read), sequence(0, rows_to_read));
        const auto query_id = getQueryId();

        if (read_state == ReadState::ReadToEnd) {
            EXPECT_EQ(SQLFetch(hstmt), SQL_NO_DATA);
        } else {
            EXPECT_EQ(runningQueryCount(observer, query_id), 1)
                << "query " << query_id << " must still run before the close";
        }

        // The query must end within 10 s from the start of the close. The limit is below the server's
        // http_send_timeout (30 s by default): after it, the server also stops a query whose client reads nothing.
        const auto deadline = std::chrono::steady_clock::now() + 10s;

        EXPECT_EQ(closeCursor(method), SQL_SUCCESS) << extract_diagnostics(hstmt, SQL_HANDLE_STMT);

        if (read_state == ReadState::PartlyRead) {
            EXPECT_TRUE(waitUntilQueryEnds(observer, query_id, deadline))
                << "query " << query_id << " still runs 10 s after the start of the close";
        }
    }
};

TEST_P(CloseCursorTest, StatementRunsAgainAfterClose)
{
    const auto [method, execution, read_state] = GetParam();
    const std::size_t rows_to_read = 3;

    // PartlyRead: a result set with no end. Its rows are in order: reads of system.numbers are not
    // parallelized. max_execution_time limits the query if a close reads the rest of the result.
    const auto query = (read_state == ReadState::PartlyRead
        ? std::string("SELECT toInt64(number) FROM system.numbers SETTINGS max_execution_time = 60")
        : numbersQuery(rows_to_read));

    ObserverConnection observer(henv);

    if (execution == Execution::Prepared) {
        STMT_OK(prepare(hstmt, query));
        STMT_OK(SQLExecute(hstmt));
    } else {
        STMT_OK(execDirect(hstmt, query));
    }
    readThenClose(observer, method, read_state, rows_to_read);

    if (execution == Execution::Prepared) {
        // The statement is still prepared: it runs again with no new SQLPrepare and returns the rows from the start.
        STMT_OK(SQLExecute(hstmt));
        readThenClose(observer, method, read_state, rows_to_read);
    } else {
        STMT_OK(execDirect(hstmt, numbersQuery(3, 10)));
        EXPECT_EQ(fetchRows(hstmt), sequence(10, 3));
        EXPECT_EQ(closeCursor(method), SQL_SUCCESS) << extract_diagnostics(hstmt, SQL_HANDLE_STMT);
    }

    // Another statement of the same connection.
    SQLHSTMT other_stmt = nullptr;
    ODBC_CALL_ON_DBC_THROW(hdbc, SQLAllocHandle(SQL_HANDLE_STMT, hdbc, &other_stmt));
    auto free_stmt = [](SQLHSTMT stmt) { SQLFreeHandle(SQL_HANDLE_STMT, stmt); };
    auto other_stmt_cleanup = std::unique_ptr<void, decltype(free_stmt)>(other_stmt, free_stmt);

    ODBC_CALL_ON_STMT_THROW(other_stmt, execDirect(other_stmt, numbersQuery(2, 20)));
    EXPECT_EQ(fetchRows(other_stmt), sequence(20, 2));
}

INSTANTIATE_TEST_SUITE_P(
    CursorApi,
    CloseCursorTest,
    ::testing::Combine(
        ::testing::Values(CloseMethod::CloseCursor, CloseMethod::FreeStmtClose),
        ::testing::Values(Execution::Direct, Execution::Prepared),
        ::testing::Values(ReadState::PartlyRead, ReadState::ReadToEnd)
    ),
    [] (const auto & param_info) {
        return std::string(std::get<0>(param_info.param) == CloseMethod::CloseCursor ? "CloseCursor" : "FreeStmtClose")
            + (std::get<1>(param_info.param) == Execution::Prepared ? "_Prepared" : "_Direct")
            + (std::get<2>(param_info.param) == ReadState::PartlyRead ? "_PartlyRead" : "_ReadToEnd");
    }
);

// SQLFreeStmt(SQL_CLOSE) has no effect if no cursor is open.
TEST_F(CursorApiTest, FreeStmtCloseWithNoCursorSucceeds)
{
    EXPECT_EQ(SQLFreeStmt(hstmt, SQL_CLOSE), SQL_SUCCESS);

    STMT_OK(execDirect(hstmt, numbersQuery(2)));
    EXPECT_EQ(fetchRows(hstmt), sequence(0, 2));
    EXPECT_EQ(SQLFreeStmt(hstmt, SQL_CLOSE), SQL_SUCCESS);
    EXPECT_EQ(SQLFreeStmt(hstmt, SQL_CLOSE), SQL_SUCCESS);

    STMT_OK(execDirect(hstmt, numbersQuery(2, 5)));
    EXPECT_EQ(fetchRows(hstmt), sequence(5, 2));
}

// SQLCancel on a statement with no running query succeeds, and the statement stays usable.
// The ODBC 3.5 specification says that such a call has no effect at all, and unixODBC handles it as
// SQLFreeStmt(SQL_CLOSE), so the test closes the cursor with SQLFreeStmt(SQL_CLOSE) before the next run:
// that has no effect if no cursor is open.
// Not tested: SQLCancel between fetches, which the driver handles as a close (#713), and the cancel of
// a running query (#422).

enum class CancelState {
    Allocated,
    Prepared,
    ReadToEnd,
};

class CancelTest
    : public ClientTestWithParamBase<CancelState>
{
};

TEST_P(CancelTest, StatementStaysUsable)
{
    const auto state = GetParam();

    if (state == CancelState::Prepared) {
        STMT_OK(prepare(hstmt, numbersQuery(3)));
    } else if (state == CancelState::ReadToEnd) {
        STMT_OK(execDirect(hstmt, numbersQuery(3)));
        EXPECT_EQ(fetchRows(hstmt), sequence(0, 3));
    }

    EXPECT_EQ(SQLCancel(hstmt), SQL_SUCCESS) << extract_diagnostics(hstmt, SQL_HANDLE_STMT);
    EXPECT_EQ(SQLFreeStmt(hstmt, SQL_CLOSE), SQL_SUCCESS) << extract_diagnostics(hstmt, SQL_HANDLE_STMT);

    if (state == CancelState::Prepared) {
        STMT_OK(SQLExecute(hstmt));
        EXPECT_EQ(fetchRows(hstmt), sequence(0, 3));
    } else {
        STMT_OK(execDirect(hstmt, numbersQuery(3, 10)));
        EXPECT_EQ(fetchRows(hstmt), sequence(10, 3));
    }
}

INSTANTIATE_TEST_SUITE_P(
    CursorApi,
    CancelTest,
    ::testing::Values(CancelState::Allocated, CancelState::Prepared, CancelState::ReadToEnd),
    [] (const auto & param_info) {
        switch (param_info.param) {
            case CancelState::Allocated: return std::string("Allocated");
            case CancelState::Prepared: return std::string("Prepared");
            case CancelState::ReadToEnd: return std::string("ReadToEnd");
        }
        return std::string("Unknown");
    }
);

// Function sequence errors and invalid cursor states.

enum class FetchFunction {
    Fetch,
    FetchScroll,
};

class FetchBeforeExecuteTest
    : public ClientTestWithParamBase<std::tuple<FetchFunction, bool>>
{
};

// (DM) HY010: the statement is not in an executed state.
TEST_P(FetchBeforeExecuteTest, FunctionSequenceError)
{
    const auto [function, prepared] = GetParam();

    if (prepared) {
        STMT_OK(prepare(hstmt, numbersQuery(3)));
    }

    const auto rc = (function == FetchFunction::Fetch ? SQLFetch(hstmt) : SQLFetchScroll(hstmt, SQL_FETCH_NEXT, 0));
    EXPECT_EQ(rc, SQL_ERROR);
    EXPECT_EQ(sqlState(hstmt), "HY010");

    if (prepared) {
        STMT_OK(SQLExecute(hstmt));
        EXPECT_EQ(fetchRows(hstmt), sequence(0, 3));
    }
}

INSTANTIATE_TEST_SUITE_P(
    CursorApi,
    FetchBeforeExecuteTest,
    ::testing::Combine(
        ::testing::Values(FetchFunction::Fetch, FetchFunction::FetchScroll),
        ::testing::Bool()
    ),
    [] (const auto & param_info) {
        return std::string(std::get<0>(param_info.param) == FetchFunction::Fetch ? "Fetch" : "FetchScroll")
            + (std::get<1>(param_info.param) ? "_Prepared" : "_Allocated");
    }
);

// (DM) HY010: the statement is not in an executed state.
TEST_F(CursorApiTest, GetDataBeforeExecute)
{
    SQLBIGINT value = 0;
    SQLLEN indicator = 0;
    EXPECT_EQ(SQLGetData(hstmt, 1, SQL_C_SBIGINT, &value, sizeof(value), &indicator), SQL_ERROR);
    EXPECT_EQ(sqlState(hstmt), "HY010");
}

// 24000: the cursor is not positioned on a row. Before the first fetch, the Driver Manager returns it.
// After the end of the result set, the driver returns it (unixODBC also checks this case itself).
TEST_F(CursorApiTest, GetDataWithNoCurrentRow)
{
    SQLBIGINT value = 0;
    SQLLEN indicator = 0;

    STMT_OK(execDirect(hstmt, numbersQuery(1)));

    EXPECT_EQ(SQLGetData(hstmt, 1, SQL_C_SBIGINT, &value, sizeof(value), &indicator), SQL_ERROR);
    EXPECT_EQ(sqlState(hstmt), "24000");

    STMT_OK(SQLFetchScroll(hstmt, SQL_FETCH_NEXT, 0));
    EXPECT_EQ(getInt64(hstmt), 0);

    EXPECT_EQ(SQLFetchScroll(hstmt, SQL_FETCH_NEXT, 0), SQL_NO_DATA);
    EXPECT_EQ(SQLGetData(hstmt, 1, SQL_C_SBIGINT, &value, sizeof(value), &indicator), SQL_ERROR);
    EXPECT_EQ(sqlState(hstmt), "24000");
}

// (DM) 24000: a cursor is open and positioned on a row. The cursor stays open: the next fetch returns the next row.

enum class NewStatementFunction {
    ExecDirect,
    Prepare,
};

class NewStatementWithOpenCursorTest
    : public ClientTestWithParamBase<NewStatementFunction>
{
};

TEST_P(NewStatementWithOpenCursorTest, InvalidCursorState)
{
    STMT_OK(execDirect(hstmt, numbersQuery(3)));
    EXPECT_EQ(fetchRows(hstmt, 1), sequence(0, 1));

    const auto other_query = numbersQuery(3, 10);
    const auto rc = (GetParam() == NewStatementFunction::ExecDirect ? execDirect(hstmt, other_query) : prepare(hstmt, other_query));
    EXPECT_EQ(rc, SQL_ERROR);
    EXPECT_EQ(sqlState(hstmt), "24000");

    EXPECT_EQ(fetchRows(hstmt), sequence(1, 2));
}

INSTANTIATE_TEST_SUITE_P(
    CursorApi,
    NewStatementWithOpenCursorTest,
    ::testing::Values(NewStatementFunction::ExecDirect, NewStatementFunction::Prepare),
    [] (const auto & param_info) {
        return std::string(param_info.param == NewStatementFunction::ExecDirect ? "ExecDirect" : "Prepare");
    }
);

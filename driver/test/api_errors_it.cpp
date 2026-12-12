#include "driver/platform/platform.h"
#include "driver/test/client_utils.h"
#include "driver/test/client_test_base.h"

#include <gtest/gtest.h>

#include <ostream>
#include <string>
#include <vector>

// Error paths of the API through the Driver Manager: the diagnostics of a server error, the statement after an
// error, and the header fields of the diagnostic area. The cases are checked against the ODBC Programmer's Reference.

namespace {

struct DiagRecord {
    std::string sqlstate;
    SQLINTEGER native = 0;
    std::string message;

    bool operator==(const DiagRecord &) const = default;
};

inline void PrintTo(const DiagRecord & record, std::ostream * os) {
    *os << "[" << record.sqlstate << "][" << record.native << "] " << record.message;
}

// Reads all records. A message that does not fit is read again into a buffer of the returned length.
std::vector<DiagRecord> getDiagRecords(SQLSMALLINT handle_type, SQLHANDLE handle) {
    std::vector<DiagRecord> records;

    for (SQLSMALLINT record_number = 1; ; ++record_number) {
        PTChar sqlstate[6] = {};
        std::vector<PTChar> message(1024);
        SQLINTEGER native = 0;
        SQLSMALLINT message_length = 0;
        SQLRETURN rc = SQL_ERROR;

        for (int attempt = 0; attempt < 2; ++attempt) {
            rc = SQLGetDiagRec(handle_type, handle, record_number, ptcharCast(sqlstate), &native,
                ptcharCast(message.data()), static_cast<SQLSMALLINT>(message.size()), &message_length);
            if (rc != SQL_SUCCESS_WITH_INFO || message_length < static_cast<SQLSMALLINT>(message.size()))
                break;
            message.resize(static_cast<std::size_t>(message_length) + 1);
        }

        if (rc == SQL_NO_DATA)
            break;

        EXPECT_EQ(rc, SQL_SUCCESS);
        if (rc != SQL_SUCCESS)
            break;

        // With SQL_SUCCESS the whole message fitted into the buffer.
        EXPECT_GE(message_length, 0);
        EXPECT_LT(message_length, static_cast<SQLSMALLINT>(message.size()));
        if (message_length < 0 || message_length >= static_cast<SQLSMALLINT>(message.size()))
            break;

        records.push_back({toUTF8(sqlstate), native, toUTF8(std::basic_string<PTChar>(message.data(), message_length))});
    }

    return records;
}

} // namespace

class ApiErrorsIntegrationTest
    : public ClientTestBase
{
protected:
    SQLRETURN execDirect(const std::string & query) {
        auto query_encoded = fromUTF8<PTChar>(query);
        return SQLExecDirect(hstmt, ptcharCast(query_encoded.data()), SQL_NTS);
    }

    SQLINTEGER getDiagNumber() {
        SQLINTEGER number = -1;
        EXPECT_EQ(SQLGetDiagField(SQL_HANDLE_STMT, hstmt, 0, SQL_DIAG_NUMBER, &number, SQL_IS_INTEGER, nullptr), SQL_SUCCESS);
        return number;
    }

    SQLRETURN getDiagReturnCode() {
        SQLRETURN return_code = SQL_INVALID_HANDLE;
        EXPECT_EQ(SQLGetDiagField(SQL_HANDLE_STMT, hstmt, 0, SQL_DIAG_RETURNCODE, &return_code, SQL_IS_SMALLINT, nullptr), SQL_SUCCESS);
        return return_code;
    }
};

struct ServerErrorCase {
    std::string name;
    std::string query;
    std::string server_message; // A part of the message of the server exception.
};

// gtest prints the parameters of each test; without this it prints their bytes.
inline void PrintTo(const ServerErrorCase & param, std::ostream * os) {
    *os << param.name;
}

class ApiErrorsServerErrorTest
    : public ApiErrorsIntegrationTest
    , public ::testing::WithParamInterface<ServerErrorCase>
{
};

// throwIf raises an exception on the server (FUNCTION_THROW_IF_VALUE_IS_NON_ZERO, code 395) that has no SQLSTATE of
// its own. The query fails with SQL_ERROR and "HY000 General error: An error occurred for which there was no specific
// SQLSTATE ... The error message returned by SQLGetDiagRec in the *MessageText buffer describes the error and its
// cause." The message has the exception code, its name and its message from the server.
TEST_P(ApiErrorsServerErrorTest, DiagnosticsOfTheServerError) {
    const auto & param = GetParam();

    ASSERT_EQ(execDirect(param.query), SQL_ERROR);

    const auto records = getDiagRecords(SQL_HANDLE_STMT, hstmt);
    ASSERT_FALSE(records.empty());
    EXPECT_EQ(records[0].sqlstate, "HY000");
    EXPECT_NE(records[0].message.find("Code: 395."), std::string::npos) << records[0].message;
    EXPECT_NE(records[0].message.find("(FUNCTION_THROW_IF_VALUE_IS_NON_ZERO)"), std::string::npos) << records[0].message;
    EXPECT_NE(records[0].message.find(param.server_message), std::string::npos) << records[0].message;

    // SQL_DIAG_NUMBER: "The number of status records that are available for the specified handle."
    EXPECT_EQ(getDiagNumber(), static_cast<SQLINTEGER>(records.size()));

    // SQL_DIAG_RETURNCODE: "Return code returned by the function."
    EXPECT_EQ(getDiagReturnCode(), SQL_ERROR);

    // SQLGetDiagField returns the same record fields as SQLGetDiagRec.
    PTChar sqlstate[6] = {};
    SQLSMALLINT sqlstate_length = 0;
    ASSERT_EQ(SQLGetDiagField(SQL_HANDLE_STMT, hstmt, 1, SQL_DIAG_SQLSTATE, sqlstate, sizeof(sqlstate), &sqlstate_length), SQL_SUCCESS);
    EXPECT_EQ(toUTF8(sqlstate), records[0].sqlstate);

    SQLINTEGER native = -1;
    ASSERT_EQ(SQLGetDiagField(SQL_HANDLE_STMT, hstmt, 1, SQL_DIAG_NATIVE, &native, SQL_IS_INTEGER, nullptr), SQL_SUCCESS);
    EXPECT_EQ(native, records[0].native);

    // SQLGetDiagRec and SQLGetDiagField do not change the records.
    EXPECT_EQ(getDiagRecords(SQL_HANDLE_STMT, hstmt), records);
}

// "If the application calls another ODBC function, except SQLGetDiagRec, SQLGetDiagField, or SQLError, any diagnostic
// information from the previous calls on the same handle is lost." After the error, the same statement handle runs the
// next query, and its diagnostics have no records of the failed query.
TEST_P(ApiErrorsServerErrorTest, StatementAfterTheError) {
    ASSERT_EQ(execDirect(GetParam().query), SQL_ERROR);
    ASSERT_FALSE(getDiagRecords(SQL_HANDLE_STMT, hstmt).empty());

    ODBC_CALL_ON_STMT_THROW(hstmt, execDirect("SELECT 42"));
    EXPECT_TRUE(getDiagRecords(SQL_HANDLE_STMT, hstmt).empty());
    EXPECT_EQ(getDiagNumber(), 0);

    ODBC_CALL_ON_STMT_THROW(hstmt, SQLFetch(hstmt));

    SQLINTEGER value = 0;
    SQLLEN indicator = 0;
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLGetData(hstmt, 1, SQL_C_SLONG, &value, sizeof(value), &indicator));
    EXPECT_EQ(value, 42);

    EXPECT_EQ(SQLFetch(hstmt), SQL_NO_DATA);
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLFreeStmt(hstmt, SQL_CLOSE));

    // The error left no records on the connection either.
    EXPECT_TRUE(getDiagRecords(SQL_HANDLE_DBC, hdbc).empty());
}

INSTANTIATE_TEST_SUITE_P(ServerErrors, ApiErrorsServerErrorTest, ::testing::Values(
    ServerErrorCase{"ThrowIf", "SELECT throwIf(1)", "Value passed to 'throwIf' function is non-zero"},
    ServerErrorCase{"ThrowIfWithMessage", "SELECT throwIf(1, 'odbc api errors test message')", "odbc api errors test message"},
    // A message longer than the first buffer of the reader: SQLGetDiagRec truncates it, and the reader reads it again.
    ServerErrorCase{"ThrowIfWithLongMessage", "SELECT throwIf(1, '" + std::string(2000, 'x') + "')", std::string(2000, 'x')}
), [] (const auto & info) {
    return info.param.name;
});

// SQL_DIAG_ROW_COUNT: "The number of rows affected by an insert, delete, or update performed by SQLExecute,
// SQLExecDirect ... The data in this field is also returned in the RowCountPtr argument of SQLRowCount." SQLRowCount:
// "If the number of affected rows is not available, *RowCountPtr is set to -1." So the INSERT of 3 rows gives 3, or -1
// (the driver gives -1: ClickHouse/clickhouse-odbc#335); 0 is wrong.
TEST_F(ApiErrorsIntegrationTest, RowCountAfterInsert) {
    ASSERT_EQ(execDirect("INSERT INTO FUNCTION null('x UInt8') VALUES (1), (2), (3)"), SQL_SUCCESS)
        << extract_diagnostics(hstmt, SQL_HANDLE_STMT);

    // The successful INSERT posted no records. SQLGetDiagRec and SQLGetDiagField do not clear them, SQLRowCount does.
    EXPECT_TRUE(getDiagRecords(SQL_HANDLE_STMT, hstmt).empty());
    EXPECT_EQ(getDiagNumber(), 0);

    SQLLEN diag_row_count = 0;
    ASSERT_EQ(SQLGetDiagField(SQL_HANDLE_STMT, hstmt, 0, SQL_DIAG_ROW_COUNT, &diag_row_count, SQL_IS_INTEGER, nullptr), SQL_SUCCESS);
    EXPECT_TRUE(diag_row_count == 3 || diag_row_count == -1) << diag_row_count;

    SQLLEN row_count = 0;
    ODBC_CALL_ON_STMT_THROW(hstmt, SQLRowCount(hstmt, &row_count));
    EXPECT_EQ(row_count, diag_row_count);
}

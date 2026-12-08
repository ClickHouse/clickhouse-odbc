#include "driver/api/impl/impl.h"
#include "driver/driver.h"
#include "driver/environment.h"
#include "driver/connection.h"
#include "driver/descriptor.h"
#include "driver/statement.h"
#include "driver/utils/conversion.h"

#include <gtest/gtest.h>

#include <initializer_list>
#include <ostream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

// Error paths of the API layer (`impl::` functions), checked against the ODBC Programmer's Reference.
// The handles are allocated with `impl::alloc*`, as the driver allocates them for the Driver Manager.
// No server is needed: no test here connects or runs a query.

namespace {

using PTString = std::basic_string<PTChar>;

struct DiagRecord {
    SQLRETURN rc = SQL_ERROR;
    std::string sqlstate;
    SQLINTEGER native = 0;
    std::string message;

    bool operator==(const DiagRecord &) const = default;
};

inline void PrintTo(const DiagRecord & record, std::ostream * os) {
    *os << "{rc " << record.rc << ", [" << record.sqlstate << "][" << record.native << "] " << record.message << "}";
}

// Reads a whole record: when the message does not fit, reads it again into a buffer of the returned length.
DiagRecord getDiagRec(SQLSMALLINT handle_type, SQLHANDLE handle, SQLSMALLINT record_number) {
    DiagRecord record;
    PTChar sqlstate[6] = {};
    std::vector<PTChar> message(256);
    SQLSMALLINT message_length = 0;

    for (int attempt = 0; attempt < 2; ++attempt) {
        record.rc = impl::GetDiagRec(
            handle_type, handle, record_number,
            ptcharCast(sqlstate), &record.native,
            ptcharCast(message.data()), static_cast<SQLSMALLINT>(message.size()), &message_length
        );
        if (record.rc != SQL_SUCCESS_WITH_INFO || message_length < static_cast<SQLSMALLINT>(message.size()))
            break;
        message.resize(static_cast<std::size_t>(message_length) + 1);
    }

    if (record.rc == SQL_SUCCESS) {
        // With SQL_SUCCESS the whole message fitted into the buffer.
        EXPECT_GE(message_length, 0);
        EXPECT_LT(message_length, static_cast<SQLSMALLINT>(message.size()));
        if (message_length < 0 || message_length >= static_cast<SQLSMALLINT>(message.size()))
            record.rc = SQL_ERROR;
        else {
            record.sqlstate = toUTF8(PTString(sqlstate));
            record.message = toUTF8(PTString(message.data(), message_length));
        }
    }

    return record;
}

// The caller initializes `value` to a value that the call must overwrite.
template <typename T>
SQLRETURN getDiagFieldNum(SQLSMALLINT handle_type, SQLHANDLE handle, SQLSMALLINT record_number, SQLSMALLINT field, T & value) {
    return impl::GetDiagField(handle_type, handle, record_number, field, &value, 0, nullptr);
}

// Reads a whole character field: when it does not fit, reads it again into a buffer of the returned length.
SQLRETURN getDiagFieldString(SQLSMALLINT handle_type, SQLHANDLE handle, SQLSMALLINT record_number, SQLSMALLINT field, std::string & value) {
    std::vector<PTChar> buffer(256);
    SQLSMALLINT length = 0;
    SQLRETURN rc = SQL_ERROR;

    for (int attempt = 0; attempt < 2; ++attempt) {
        rc = impl::GetDiagField(handle_type, handle, record_number, field, buffer.data(),
            static_cast<SQLSMALLINT>(buffer.size() * sizeof(PTChar)), &length);
        if (rc != SQL_SUCCESS_WITH_INFO || length < static_cast<SQLSMALLINT>(buffer.size() * sizeof(PTChar)))
            break;
        buffer.resize(static_cast<std::size_t>(length) / sizeof(PTChar) + 1);
    }

    value.clear();
    if (rc == SQL_SUCCESS) {
        // With SQL_SUCCESS the whole field fitted into the buffer.
        EXPECT_GE(length, 0);
        EXPECT_LT(length, static_cast<SQLSMALLINT>(buffer.size() * sizeof(PTChar)));
        if (length < 0 || length >= static_cast<SQLSMALLINT>(buffer.size() * sizeof(PTChar)))
            return SQL_ERROR;
        value = toUTF8(PTString(buffer.data(), length / sizeof(PTChar)));
    }
    return rc;
}

SQLINTEGER getDiagNumber(SQLSMALLINT handle_type, SQLHANDLE handle) {
    SQLINTEGER number = -1;
    EXPECT_EQ(getDiagFieldNum(handle_type, handle, 0, SQL_DIAG_NUMBER, number), SQL_SUCCESS);
    return number;
}

} // namespace

class ApiErrorsTest
    : public ::testing::Test
{
protected:
    void SetUp() override {
        ASSERT_EQ(impl::allocEnv(&henv), SQL_SUCCESS);
        ASSERT_EQ(impl::SetEnvAttr(henv, SQL_ATTR_ODBC_VERSION, reinterpret_cast<SQLPOINTER>(SQL_OV_ODBC3), 0), SQL_SUCCESS);
        ASSERT_EQ(impl::allocConnect(henv, &hdbc), SQL_SUCCESS);
        ASSERT_EQ(impl::allocStmt(hdbc, &hstmt), SQL_SUCCESS);
    }

    void TearDown() override {
        if (hstmt)
            impl::freeHandle(hstmt);
        if (hdbc)
            impl::freeHandle(hdbc);
        if (henv)
            impl::freeHandle(henv);
    }

    // SQLBindParameter: "07009 Invalid descriptor index: (DM) The value specified for the argument ParameterNumber was
    // less than 1." The driver checks it too, and posts a 07009 record on the statement.
    void failWithInvalidDescriptorIndex() {
        SQLINTEGER value = 0;
        SQLLEN indicator = 0;
        ASSERT_EQ(impl::BindParameter(hstmt, 0, SQL_PARAM_INPUT, SQL_C_LONG, SQL_INTEGER, 0, 0, &value, 0, &indicator), SQL_ERROR);
    }

    SQLHDESC getStatementDescriptor(SQLHSTMT statement, SQLINTEGER descriptor_type) {
        SQLHDESC descriptor = nullptr;
        EXPECT_EQ(impl::GetStmtAttr(statement, descriptor_type, &descriptor, SQL_IS_POINTER, nullptr), SQL_SUCCESS);
        return descriptor;
    }

    // The call failed with SQL_ERROR, and its first record has `sqlstate` ("Status records that describe errors have
    // the highest rank"). SQL_DIAG_NUMBER gives the number of records, and the record after the last gives SQL_NO_DATA.
    void expectError(SQLSMALLINT handle_type, SQLHANDLE handle, SQLRETURN rc, const std::string & sqlstate) {
        EXPECT_EQ(rc, SQL_ERROR);

        const auto record = getDiagRec(handle_type, handle, 1);
        ASSERT_EQ(record.rc, SQL_SUCCESS);
        EXPECT_EQ(record.sqlstate, sqlstate);
        EXPECT_FALSE(record.message.empty());

        const auto number = getDiagNumber(handle_type, handle);
        EXPECT_GE(number, 1);
        for (SQLSMALLINT i = 2; i <= number; ++i)
            EXPECT_EQ(getDiagRec(handle_type, handle, i).rc, SQL_SUCCESS);
        EXPECT_EQ(getDiagRec(handle_type, handle, static_cast<SQLSMALLINT>(number + 1)).rc, SQL_NO_DATA);

        SQLRETURN return_code = SQL_SUCCESS;
        EXPECT_EQ(getDiagFieldNum(handle_type, handle, 0, SQL_DIAG_RETURNCODE, return_code), SQL_SUCCESS);
        EXPECT_EQ(return_code, SQL_ERROR);
    }

    SQLHENV henv = nullptr;
    SQLHDBC hdbc = nullptr;
    SQLHSTMT hstmt = nullptr;
};

// ---------------------------------------------------------------------------------------------------------------------
// Argument errors of the statement and descriptor functions
// ---------------------------------------------------------------------------------------------------------------------

class ApiErrorsBufferLengthTest
    : public ApiErrorsTest
    , public ::testing::WithParamInterface<std::pair<SQLSMALLINT, SQLSMALLINT>> // C type, SQL type
{
};

// SQLBindCol: "HY090 Invalid string or buffer length: (DM) The value specified for the argument BufferLength was less
// than 0." The driver checks it too. "If the call to SQLBindCol fails, ... the value of the SQL_DESC_COUNT field of the
// ARD is unchanged." Column 1 is bound before, so a call that drops the earlier bindings fails the test too.
TEST_P(ApiErrorsBufferLengthTest, BindColNegativeBufferLength) {
    char bound_buffer[16] = {};
    SQLLEN bound_indicator = 0;
    ASSERT_EQ(impl::BindCol(hstmt, 1, SQL_C_CHAR, bound_buffer, sizeof(bound_buffer), &bound_indicator), SQL_SUCCESS);

    char buffer[16] = {};
    SQLLEN indicator = 0;
    const auto rc = impl::BindCol(hstmt, 2, GetParam().first, buffer, -1, &indicator);
    expectError(SQL_HANDLE_STMT, hstmt, rc, "HY090");

    const auto ard = getStatementDescriptor(hstmt, SQL_ATTR_APP_ROW_DESC);
    SQLSMALLINT count = -1;
    ASSERT_EQ(impl::GetDescField(ard, 0, SQL_DESC_COUNT, &count, SQL_IS_SMALLINT, nullptr), SQL_SUCCESS);
    EXPECT_EQ(count, 1);

    SQLPOINTER data_ptr = nullptr;
    ASSERT_EQ(impl::GetDescField(ard, 1, SQL_DESC_DATA_PTR, &data_ptr, SQL_IS_POINTER, nullptr), SQL_SUCCESS);
    EXPECT_EQ(data_ptr, static_cast<SQLPOINTER>(bound_buffer));
}

// SQLBindParameter: "HY090 Invalid string or buffer length: (DM) The value in BufferLength was less than 0." The driver
// checks it too.
TEST_P(ApiErrorsBufferLengthTest, BindParameterNegativeBufferLength) {
    char buffer[16] = {};
    SQLLEN indicator = 0;
    const auto rc = impl::BindParameter(hstmt, 1, SQL_PARAM_INPUT, GetParam().first, GetParam().second, 10, 0, buffer, -1, &indicator);
    expectError(SQL_HANDLE_STMT, hstmt, rc, "HY090");
}

INSTANTIATE_TEST_SUITE_P(StringAndBinaryTypes, ApiErrorsBufferLengthTest, ::testing::Values(
    std::pair<SQLSMALLINT, SQLSMALLINT>{SQL_C_CHAR, SQL_VARCHAR},
    std::pair<SQLSMALLINT, SQLSMALLINT>{SQL_C_WCHAR, SQL_WVARCHAR},
    std::pair<SQLSMALLINT, SQLSMALLINT>{SQL_C_BINARY, SQL_VARBINARY}
), [] (const auto & info) {
    switch (info.param.first) {
        case SQL_C_CHAR:  return std::string{"Char"};
        case SQL_C_WCHAR: return std::string{"WChar"};
        default:          return std::string{"Binary"};
    }
});

// SQLBindParameter: "07009 Invalid descriptor index: (DM) The value specified for the argument ParameterNumber was less
// than 1." The driver checks it too.
TEST_F(ApiErrorsTest, BindParameterNumberZero) {
    SQLINTEGER value = 0;
    SQLLEN indicator = 0;
    const auto rc = impl::BindParameter(hstmt, 0, SQL_PARAM_INPUT, SQL_C_LONG, SQL_INTEGER, 0, 0, &value, 0, &indicator);
    expectError(SQL_HANDLE_STMT, hstmt, rc, "07009");
}

// SQLGetStmtAttr: "24000 Invalid cursor state: The argument Attribute was SQL_ATTR_ROW_NUMBER and the cursor was not open".
TEST_F(ApiErrorsTest, GetStmtAttrRowNumberWithNoCursor) {
    SQLULEN row_number = 0;
    const auto rc = impl::GetStmtAttr(hstmt, SQL_ATTR_ROW_NUMBER, &row_number, SQL_IS_UINTEGER, nullptr);
    expectError(SQL_HANDLE_STMT, hstmt, rc, "24000");
}

// SQLGetDescField, SQLGetDescRec, SQLSetDescField: "07009 Invalid descriptor index: The RecNumber argument was less than 0."
// SQLGetDescField, SQLGetDescRec: "SQL_NO_DATA is returned if RecNumber is greater than the current number of descriptor records."
TEST_F(ApiErrorsTest, DescriptorRecordNumbers) {
    const auto ard = getStatementDescriptor(hstmt, SQL_ATTR_APP_ROW_DESC);
    ASSERT_NE(ard, nullptr);

    SQLSMALLINT count = -1;
    ASSERT_EQ(impl::GetDescField(ard, 0, SQL_DESC_COUNT, &count, SQL_IS_SMALLINT, nullptr), SQL_SUCCESS);
    ASSERT_EQ(count, 0);

    SQLSMALLINT type = 0;
    expectError(SQL_HANDLE_DESC, ard, impl::GetDescField(ard, -1, SQL_DESC_CONCISE_TYPE, &type, SQL_IS_SMALLINT, nullptr), "07009");
    EXPECT_EQ(impl::GetDescField(ard, 1, SQL_DESC_CONCISE_TYPE, &type, SQL_IS_SMALLINT, nullptr), SQL_NO_DATA);

    PTChar name[32] = {};
    SQLSMALLINT name_length = 0;
    const auto get_rec = [&] (SQLSMALLINT record_number) {
        return impl::GetDescRec(ard, record_number, ptcharCast(name), static_cast<SQLSMALLINT>(std::size(name)), &name_length,
            nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    };
    expectError(SQL_HANDLE_DESC, ard, get_rec(-1), "07009");
    EXPECT_EQ(get_rec(1), SQL_NO_DATA);

    const auto set_rc = impl::SetDescField(ard, -1, SQL_DESC_CONCISE_TYPE, reinterpret_cast<SQLPOINTER>(SQL_C_LONG), SQL_IS_SMALLINT);
    expectError(SQL_HANDLE_DESC, ard, set_rc, "07009");

    // The failed calls changed nothing.
    ASSERT_EQ(impl::GetDescField(ard, 0, SQL_DESC_COUNT, &count, SQL_IS_SMALLINT, nullptr), SQL_SUCCESS);
    EXPECT_EQ(count, 0);
}

// ---------------------------------------------------------------------------------------------------------------------
// SQLSetStmtAttr with SQL_ATTR_APP_ROW_DESC and SQL_ATTR_APP_PARAM_DESC
// ---------------------------------------------------------------------------------------------------------------------

class ApiErrorsAppDescriptorTest
    : public ApiErrorsTest
    , public ::testing::WithParamInterface<SQLINTEGER>
{
protected:
    void expectImplicitDescriptor() {
        EXPECT_EQ(getStatementDescriptor(hstmt, GetParam()), implicit_descriptor);
    }

    void SetUp() override {
        ApiErrorsTest::SetUp();
        implicit_descriptor = getStatementDescriptor(hstmt, GetParam());
        ASSERT_NE(implicit_descriptor, nullptr);
    }

    SQLHDESC implicit_descriptor = nullptr;
};

// SQLSetStmtAttr: "HY024 Invalid attribute value: ... The Attribute argument was SQL_ATTR_APP_ROW_DESC or
// SQL_ATTR_APP_PARAM_DESC, and ValuePtr was an explicitly allocated descriptor handle that is not on the same
// connection as the StatementHandle argument."
TEST_P(ApiErrorsAppDescriptorTest, ExplicitDescriptorOfAnotherConnection) {
    SQLHDBC other_dbc = nullptr;
    SQLHDESC other_desc = nullptr;
    ASSERT_EQ(impl::allocConnect(henv, &other_dbc), SQL_SUCCESS);
    ASSERT_EQ(impl::allocDesc(other_dbc, &other_desc), SQL_SUCCESS);

    expectError(SQL_HANDLE_STMT, hstmt, impl::SetStmtAttr(hstmt, GetParam(), other_desc, SQL_IS_POINTER), "HY024");
    expectImplicitDescriptor();

    // The error is posted on the statement, not on the descriptor.
    EXPECT_EQ(getDiagRec(SQL_HANDLE_DESC, other_desc, 1).rc, SQL_NO_DATA);

    EXPECT_EQ(impl::freeHandle(other_desc), SQL_SUCCESS);
    EXPECT_EQ(impl::freeHandle(other_dbc), SQL_SUCCESS);
}

// SQLSetStmtAttr: "HY017 Invalid use of an automatically allocated descriptor handle: ... (DM) The Attribute argument was
// SQL_ATTR_APP_ROW_DESC or SQL_ATTR_APP_PARAM_DESC, and the value in ValuePtr was an implicitly allocated descriptor
// handle other than the handle originally allocated for the ARD or APD." The driver checks it too.
TEST_P(ApiErrorsAppDescriptorTest, ImplicitDescriptorOfAnotherStatement) {
    SQLHSTMT other_stmt = nullptr;
    ASSERT_EQ(impl::allocStmt(hdbc, &other_stmt), SQL_SUCCESS);
    const auto other_implicit_descriptor = getStatementDescriptor(other_stmt, GetParam());
    ASSERT_NE(other_implicit_descriptor, nullptr);

    expectError(SQL_HANDLE_STMT, hstmt, impl::SetStmtAttr(hstmt, GetParam(), other_implicit_descriptor, SQL_IS_POINTER), "HY017");
    expectImplicitDescriptor();
    EXPECT_EQ(getStatementDescriptor(other_stmt, GetParam()), other_implicit_descriptor);

    EXPECT_EQ(impl::freeHandle(other_stmt), SQL_SUCCESS);
}

// SQLSetStmtAttr: "HY024 Invalid attribute value: Given the specified Attribute value, an invalid value was specified
// in ValuePtr." A statement handle is not a descriptor handle.
TEST_P(ApiErrorsAppDescriptorTest, HandleThatIsNotADescriptor) {
    SQLHSTMT other_stmt = nullptr;
    ASSERT_EQ(impl::allocStmt(hdbc, &other_stmt), SQL_SUCCESS);

    expectError(SQL_HANDLE_STMT, hstmt, impl::SetStmtAttr(hstmt, GetParam(), other_stmt, SQL_IS_POINTER), "HY024");
    expectImplicitDescriptor();

    EXPECT_EQ(impl::freeHandle(other_stmt), SQL_SUCCESS);
}

// SQLSetStmtAttr, SQL_ATTR_APP_ROW_DESC / SQL_ATTR_APP_PARAM_DESC: "If the value of this attribute is set to
// SQL_NULL_DESC ..., an explicitly allocated ... handle that was previously associated with the statement handle is
// dissociated from it and the statement handle reverts to the implicitly allocated ... handle." (The same sentence
// allows "the handle originally allocated for the descriptor"; the driver refuses that one with HY017, so it is not
// tested here.)
TEST_P(ApiErrorsAppDescriptorTest, NullDescriptorRevertsToImplicitDescriptor) {
    SQLHDESC explicit_desc = nullptr;
    ASSERT_EQ(impl::allocDesc(hdbc, &explicit_desc), SQL_SUCCESS);

    ASSERT_EQ(impl::SetStmtAttr(hstmt, GetParam(), explicit_desc, SQL_IS_POINTER), SQL_SUCCESS);
    EXPECT_EQ(getStatementDescriptor(hstmt, GetParam()), explicit_desc);

    ASSERT_EQ(impl::SetStmtAttr(hstmt, GetParam(), SQL_NULL_HDESC, SQL_IS_POINTER), SQL_SUCCESS);
    expectImplicitDescriptor();
    EXPECT_EQ(getDiagRec(SQL_HANDLE_STMT, hstmt, 1).rc, SQL_NO_DATA);

    EXPECT_EQ(impl::freeHandle(explicit_desc), SQL_SUCCESS);
}

INSTANTIATE_TEST_SUITE_P(AppDescriptors, ApiErrorsAppDescriptorTest, ::testing::Values(
    SQL_ATTR_APP_ROW_DESC,
    SQL_ATTR_APP_PARAM_DESC
));

// ---------------------------------------------------------------------------------------------------------------------
// SQLGetDiagRec and SQLGetDiagField
// ---------------------------------------------------------------------------------------------------------------------

// SQLGetDiagRec, SQLGetDiagField: "SQL_NO_DATA: ... The function also returns SQL_NO_DATA for any positive RecNumber
// if there are no diagnostic records for Handle." The calls of SetUp succeeded, so they left no records, and the
// driver's copy of SQL_DIAG_RETURNCODE is SQL_SUCCESS (the Driver Manager answers this field for applications).
TEST_F(ApiErrorsTest, NoRecordsOnANewHandle) {
    for (const auto & [handle_type, handle] : std::vector<std::pair<SQLSMALLINT, SQLHANDLE>>{
        {SQL_HANDLE_ENV, henv}, {SQL_HANDLE_DBC, hdbc}, {SQL_HANDLE_STMT, hstmt}
    }) {
        SCOPED_TRACE(handle_type);
        EXPECT_EQ(getDiagRec(handle_type, handle, 1).rc, SQL_NO_DATA);
        EXPECT_EQ(getDiagNumber(handle_type, handle), 0);

        std::string sqlstate;
        EXPECT_EQ(getDiagFieldString(handle_type, handle, 1, SQL_DIAG_SQLSTATE, sqlstate), SQL_NO_DATA);

        SQLRETURN return_code = SQL_ERROR;
        EXPECT_EQ(getDiagFieldNum(handle_type, handle, 0, SQL_DIAG_RETURNCODE, return_code), SQL_SUCCESS);
        EXPECT_EQ(return_code, SQL_SUCCESS);
    }
}

// SQLGetDiagRec: "SQL_ERROR: RecNumber was negative or 0. BufferLength was less than zero." "SQL_NO_DATA: RecNumber
// was greater than the number of diagnostic records". "Calls to SQLGetDiagRec are nondestructive".
TEST_F(ApiErrorsTest, GetDiagRecArguments) {
    failWithInvalidDescriptorIndex();
    const auto count = getDiagNumber(SQL_HANDLE_STMT, hstmt);
    ASSERT_GE(count, 1);
    const auto before = getDiagRec(SQL_HANDLE_STMT, hstmt, 1);
    ASSERT_EQ(before.rc, SQL_SUCCESS);
    ASSERT_EQ(before.sqlstate, "07009");

    PTChar sqlstate[6] = {};
    PTChar message[256] = {};
    SQLINTEGER native = 0;
    SQLSMALLINT length = 0;
    const auto message_size = static_cast<SQLSMALLINT>(std::size(message));
    const auto get_rec = [&] (SQLSMALLINT record_number, SQLSMALLINT buffer_length) {
        return impl::GetDiagRec(SQL_HANDLE_STMT, hstmt, record_number, ptcharCast(sqlstate), &native, ptcharCast(message), buffer_length, &length);
    };

    EXPECT_EQ(get_rec(0, message_size), SQL_ERROR);
    EXPECT_EQ(get_rec(-1, message_size), SQL_ERROR);
    EXPECT_EQ(get_rec(1, -1), SQL_ERROR);
    EXPECT_EQ(get_rec(static_cast<SQLSMALLINT>(count + 1), message_size), SQL_NO_DATA);

    // SQLGetDiagRec does not post diagnostic records for itself.
    EXPECT_EQ(getDiagNumber(SQL_HANDLE_STMT, hstmt), count);
    for (int i = 0; i < 2; ++i)
        EXPECT_EQ(getDiagRec(SQL_HANDLE_STMT, hstmt, 1), before);

    // SQLGetDiagRec cannot be used for the header, and the header is not changed by the calls above.
    SQLRETURN return_code = SQL_SUCCESS;
    EXPECT_EQ(getDiagFieldNum(SQL_HANDLE_STMT, hstmt, 0, SQL_DIAG_RETURNCODE, return_code), SQL_SUCCESS);
    EXPECT_EQ(return_code, SQL_ERROR);
}

// SQLGetDiagField: "SQL_ERROR: The DiagIdentifier argument was not one of the valid values. ... The RecNumber argument
// was negative or 0 when DiagIdentifier indicated a field from a diagnostic record. ... The value requested was a
// character string and BufferLength was less than zero." "RecNumber is ignored for header fields."
// A RecNumber of 0 for a record field is not tested: the driver returns SQL_SUCCESS there.
TEST_F(ApiErrorsTest, GetDiagFieldArguments) {
    failWithInvalidDescriptorIndex();
    const auto count = getDiagNumber(SQL_HANDLE_STMT, hstmt);
    ASSERT_GE(count, 1);
    const auto before = getDiagRec(SQL_HANDLE_STMT, hstmt, 1);
    ASSERT_EQ(before.rc, SQL_SUCCESS);

    SQLINTEGER native = 0;
    EXPECT_EQ(getDiagFieldNum(SQL_HANDLE_STMT, hstmt, -1, SQL_DIAG_NATIVE, native), SQL_ERROR);
    EXPECT_EQ(getDiagFieldNum(SQL_HANDLE_STMT, hstmt, static_cast<SQLSMALLINT>(count + 1), SQL_DIAG_NATIVE, native), SQL_NO_DATA);

    SQLINTEGER unknown = 0;
    EXPECT_EQ(getDiagFieldNum(SQL_HANDLE_STMT, hstmt, 1, 12345, unknown), SQL_ERROR);

    PTChar buffer[32] = {};
    SQLSMALLINT length = 0;
    EXPECT_EQ(impl::GetDiagField(SQL_HANDLE_STMT, hstmt, 1, SQL_DIAG_MESSAGE_TEXT, buffer, -1, &length), SQL_ERROR);

    for (const SQLSMALLINT record_number : std::initializer_list<SQLSMALLINT>{0, 1, 5, -1}) {
        SCOPED_TRACE(record_number);

        SQLINTEGER number = -1;
        EXPECT_EQ(getDiagFieldNum(SQL_HANDLE_STMT, hstmt, record_number, SQL_DIAG_NUMBER, number), SQL_SUCCESS);
        EXPECT_EQ(number, count);

        SQLRETURN return_code = SQL_SUCCESS;
        EXPECT_EQ(getDiagFieldNum(SQL_HANDLE_STMT, hstmt, record_number, SQL_DIAG_RETURNCODE, return_code), SQL_SUCCESS);
        EXPECT_EQ(return_code, SQL_ERROR);
    }

    // SQLGetDiagField does not post diagnostic records for itself.
    EXPECT_EQ(getDiagNumber(SQL_HANDLE_STMT, hstmt), count);
    EXPECT_EQ(getDiagRec(SQL_HANDLE_STMT, hstmt, 1), before);
}

// SQLGetDiagRec and SQLGetDiagField return the same SQL_DIAG_SQLSTATE, SQL_DIAG_NATIVE and SQL_DIAG_MESSAGE_TEXT
// fields of a record.
TEST_F(ApiErrorsTest, GetDiagRecAndGetDiagFieldAgree) {
    failWithInvalidDescriptorIndex();

    const auto record = getDiagRec(SQL_HANDLE_STMT, hstmt, 1);
    ASSERT_EQ(record.rc, SQL_SUCCESS);
    EXPECT_EQ(record.sqlstate, "07009");
    EXPECT_FALSE(record.message.empty());

    std::string sqlstate;
    ASSERT_EQ(getDiagFieldString(SQL_HANDLE_STMT, hstmt, 1, SQL_DIAG_SQLSTATE, sqlstate), SQL_SUCCESS);
    EXPECT_EQ(sqlstate, record.sqlstate);

    std::string message;
    ASSERT_EQ(getDiagFieldString(SQL_HANDLE_STMT, hstmt, 1, SQL_DIAG_MESSAGE_TEXT, message), SQL_SUCCESS);
    EXPECT_EQ(message, record.message);

    SQLINTEGER native = -1;
    ASSERT_EQ(getDiagFieldNum(SQL_HANDLE_STMT, hstmt, 1, SQL_DIAG_NATIVE, native), SQL_SUCCESS);
    EXPECT_EQ(native, record.native);
}

// SQLGetDiagRec, SQLGetDiagField: "An application can scan all diagnostic records by incrementing RecNumber". "SQL_NO_DATA:
// RecNumber was greater than the number of diagnostic records". One more record is added after the records of an error,
// through the statement object (no ODBC call on a handle without a server posts more than one record). It is read by
// its number, SQL_DIAG_NUMBER counts it, and the number after it gives SQL_NO_DATA. Its message is longer than the
// first buffer of the helpers, so they read it again in full.
TEST_F(ApiErrorsTest, AnotherRecord) {
    failWithInvalidDescriptorIndex();
    const auto count = getDiagNumber(SQL_HANDLE_STMT, hstmt);
    ASSERT_GE(count, 1);
    const auto first = getDiagRec(SQL_HANDLE_STMT, hstmt, 1);
    ASSERT_EQ(first.sqlstate, "07009");

    const std::string message = "another diagnostic record " + std::string(400, 'y');
    ASSERT_EQ(CALL_WITH_TYPED_HANDLE_SKIP_DIAG(SQL_HANDLE_STMT, hstmt, [&] (Statement & statement) {
        statement.fillDiag("01000", message, 37);
        return SQL_SUCCESS;
    }), SQL_SUCCESS);

    const auto added = static_cast<SQLSMALLINT>(count + 1);
    EXPECT_EQ(getDiagNumber(SQL_HANDLE_STMT, hstmt), count + 1);
    EXPECT_EQ(getDiagRec(SQL_HANDLE_STMT, hstmt, 1), first);

    const auto record = getDiagRec(SQL_HANDLE_STMT, hstmt, added);
    ASSERT_EQ(record.rc, SQL_SUCCESS);
    EXPECT_EQ(record.sqlstate, "01000");
    EXPECT_EQ(record.native, 37);
    EXPECT_EQ(record.message, message);

    std::string field;
    EXPECT_EQ(getDiagFieldString(SQL_HANDLE_STMT, hstmt, added, SQL_DIAG_SQLSTATE, field), SQL_SUCCESS);
    EXPECT_EQ(field, "01000");
    EXPECT_EQ(getDiagFieldString(SQL_HANDLE_STMT, hstmt, added, SQL_DIAG_MESSAGE_TEXT, field), SQL_SUCCESS);
    EXPECT_EQ(field, message);
    SQLINTEGER native = -1;
    EXPECT_EQ(getDiagFieldNum(SQL_HANDLE_STMT, hstmt, added, SQL_DIAG_NATIVE, native), SQL_SUCCESS);
    EXPECT_EQ(native, 37);

    EXPECT_EQ(getDiagRec(SQL_HANDLE_STMT, hstmt, static_cast<SQLSMALLINT>(added + 1)).rc, SQL_NO_DATA);
    EXPECT_EQ(getDiagFieldString(SQL_HANDLE_STMT, hstmt, static_cast<SQLSMALLINT>(added + 1), SQL_DIAG_SQLSTATE, field), SQL_NO_DATA);

    // The next call on the handle replaces all records.
    char buffer[16] = {};
    SQLLEN indicator = 0;
    ASSERT_EQ(impl::BindCol(hstmt, 1, SQL_C_CHAR, buffer, sizeof(buffer), &indicator), SQL_SUCCESS);
    EXPECT_EQ(getDiagNumber(SQL_HANDLE_STMT, hstmt), 0);
    EXPECT_EQ(getDiagRec(SQL_HANDLE_STMT, hstmt, 1).rc, SQL_NO_DATA);
    EXPECT_EQ(getDiagRec(SQL_HANDLE_STMT, hstmt, added).rc, SQL_NO_DATA);
}

class ApiErrorsStatementOnlyDiagFieldTest
    : public ApiErrorsTest
    , public ::testing::WithParamInterface<std::tuple<SQLSMALLINT, SQLSMALLINT>> // handle type, diagnostic field
{
};

// SQLGetDiagField: "SQL_ERROR: ... The DiagIdentifier argument was SQL_DIAG_CURSOR_ROW_COUNT, SQL_DIAG_DYNAMIC_FUNCTION,
// SQL_DIAG_DYNAMIC_FUNCTION_CODE, or SQL_DIAG_ROW_COUNT, but Handle was not a statement handle. (The Driver Manager
// returns this diagnostic.)" The driver checks it too.
TEST_P(ApiErrorsStatementOnlyDiagFieldTest, OnHandleThatIsNotAStatement) {
    const auto [handle_type, field] = GetParam();

    SQLHDESC hdesc = nullptr;
    ASSERT_EQ(impl::allocDesc(hdbc, &hdesc), SQL_SUCCESS);

    SQLHANDLE handle = nullptr;
    switch (handle_type) {
        case SQL_HANDLE_ENV:  handle = henv; break;
        case SQL_HANDLE_DBC:  handle = hdbc; break;
        case SQL_HANDLE_DESC: handle = hdesc; break;
    }

    PTChar buffer[64] = {};
    SQLSMALLINT length = 0;
    EXPECT_EQ(impl::GetDiagField(handle_type, handle, 0, field, buffer, sizeof(buffer), &length), SQL_ERROR);

    // The same fields are defined for a statement handle.
    EXPECT_TRUE(SQL_SUCCEEDED(impl::GetDiagField(SQL_HANDLE_STMT, hstmt, 0, field, buffer, sizeof(buffer), &length)));

    EXPECT_EQ(impl::freeHandle(hdesc), SQL_SUCCESS);
}

INSTANTIATE_TEST_SUITE_P(HeaderFields, ApiErrorsStatementOnlyDiagFieldTest, ::testing::Combine(
    ::testing::Values(static_cast<SQLSMALLINT>(SQL_HANDLE_ENV), static_cast<SQLSMALLINT>(SQL_HANDLE_DBC), static_cast<SQLSMALLINT>(SQL_HANDLE_DESC)),
    ::testing::Values(
        static_cast<SQLSMALLINT>(SQL_DIAG_CURSOR_ROW_COUNT),
        static_cast<SQLSMALLINT>(SQL_DIAG_DYNAMIC_FUNCTION),
        static_cast<SQLSMALLINT>(SQL_DIAG_DYNAMIC_FUNCTION_CODE),
        static_cast<SQLSMALLINT>(SQL_DIAG_ROW_COUNT)
    )
), [] (const auto & info) {
    std::string name;
    switch (std::get<0>(info.param)) {
        case SQL_HANDLE_ENV: name = "Env"; break;
        case SQL_HANDLE_DBC: name = "Dbc"; break;
        default:             name = "Desc"; break;
    }
    switch (std::get<1>(info.param)) {
        case SQL_DIAG_CURSOR_ROW_COUNT:      return name + "_CursorRowCount";
        case SQL_DIAG_DYNAMIC_FUNCTION:      return name + "_DynamicFunction";
        case SQL_DIAG_DYNAMIC_FUNCTION_CODE: return name + "_DynamicFunctionCode";
        default:                             return name + "_RowCount";
    }
});

// SQLGetDiagRec, SQLGetDiagField: "SQL_INVALID_HANDLE: The handle indicated by HandleType and Handle was not a valid handle."
TEST_F(ApiErrorsTest, HandleOfAnotherType) {
    failWithInvalidDescriptorIndex();

    EXPECT_EQ(getDiagRec(SQL_HANDLE_DBC, hstmt, 1).rc, SQL_INVALID_HANDLE);
    EXPECT_EQ(getDiagRec(SQL_HANDLE_STMT, hdbc, 1).rc, SQL_INVALID_HANDLE);

    SQLINTEGER number = 0;
    EXPECT_EQ(getDiagFieldNum(SQL_HANDLE_ENV, hstmt, 0, SQL_DIAG_NUMBER, number), SQL_INVALID_HANDLE);

    // The records of the statement are still there.
    EXPECT_EQ(getDiagRec(SQL_HANDLE_STMT, hstmt, 1).sqlstate, "07009");
}

// "These records contain diagnostic information about the last function called that used a particular handle.
// The records are replaced only when another function is called using that handle." (Diagnostic Records)
TEST_F(ApiErrorsTest, NextCallOnTheHandleReplacesTheRecords) {
    failWithInvalidDescriptorIndex();
    ASSERT_EQ(getDiagRec(SQL_HANDLE_STMT, hstmt, 1).sqlstate, "07009");

    // Another error: only its records, none of the earlier call.
    char buffer[16] = {};
    SQLLEN indicator = 0;
    ASSERT_EQ(impl::BindCol(hstmt, 1, SQL_C_CHAR, buffer, -1, &indicator), SQL_ERROR);
    const auto count = getDiagNumber(SQL_HANDLE_STMT, hstmt);
    ASSERT_GE(count, 1);
    EXPECT_EQ(getDiagRec(SQL_HANDLE_STMT, hstmt, 1).sqlstate, "HY090");
    for (SQLSMALLINT i = 1; i <= count; ++i)
        EXPECT_NE(getDiagRec(SQL_HANDLE_STMT, hstmt, i).sqlstate, "07009");
    EXPECT_EQ(getDiagRec(SQL_HANDLE_STMT, hstmt, static_cast<SQLSMALLINT>(count + 1)).rc, SQL_NO_DATA);

    // A successful call: no records.
    ASSERT_EQ(impl::BindCol(hstmt, 1, SQL_C_CHAR, buffer, sizeof(buffer), &indicator), SQL_SUCCESS);
    EXPECT_EQ(getDiagNumber(SQL_HANDLE_STMT, hstmt), 0);
    EXPECT_EQ(getDiagRec(SQL_HANDLE_STMT, hstmt, 1).rc, SQL_NO_DATA);

    SQLRETURN return_code = SQL_ERROR;
    EXPECT_EQ(getDiagFieldNum(SQL_HANDLE_STMT, hstmt, 0, SQL_DIAG_RETURNCODE, return_code), SQL_SUCCESS);
    EXPECT_EQ(return_code, SQL_SUCCESS);
}

// The records belong to the handle of the call: an error on the statement posts nothing on its connection or
// environment, and a call on another statement does not clear them.
TEST_F(ApiErrorsTest, RecordsBelongToTheHandleOfTheCall) {
    SQLHSTMT other_stmt = nullptr;
    ASSERT_EQ(impl::allocStmt(hdbc, &other_stmt), SQL_SUCCESS);

    failWithInvalidDescriptorIndex();

    EXPECT_EQ(getDiagRec(SQL_HANDLE_DBC, hdbc, 1).rc, SQL_NO_DATA);
    EXPECT_EQ(getDiagRec(SQL_HANDLE_ENV, henv, 1).rc, SQL_NO_DATA);
    EXPECT_EQ(getDiagRec(SQL_HANDLE_STMT, other_stmt, 1).rc, SQL_NO_DATA);

    char buffer[16] = {};
    SQLLEN indicator = 0;
    ASSERT_EQ(impl::BindCol(other_stmt, 1, SQL_C_CHAR, buffer, sizeof(buffer), &indicator), SQL_SUCCESS);
    EXPECT_EQ(getDiagRec(SQL_HANDLE_STMT, hstmt, 1).sqlstate, "07009");

    EXPECT_EQ(impl::freeHandle(other_stmt), SQL_SUCCESS);
}

// ---------------------------------------------------------------------------------------------------------------------
// Character output buffers: a null buffer, a zero length, a buffer with no room for the null terminator, and a buffer
// that fits. The ODBC rules are the same for each function: the length of the whole value is always returned; the value
// is truncated to BufferLength minus the null terminator, and the function returns SQL_SUCCESS_WITH_INFO, when the
// buffer is too small ("01004 String data, right truncated").
// ---------------------------------------------------------------------------------------------------------------------

enum class OutputBuffer {
    Null,
    ZeroLength,
    NoRoomForNullTerminator,
    Fits,
};

std::string outputBufferName(const ::testing::TestParamInfo<OutputBuffer> & info) {
    switch (info.param) {
        case OutputBuffer::Null:                    return "Null";
        case OutputBuffer::ZeroLength:              return "ZeroLength";
        case OutputBuffer::NoRoomForNullTerminator: return "NoRoomForNullTerminator";
        case OutputBuffer::Fits:                    return "Fits";
    }
    return "Unknown";
}

class ApiErrorsOutputBufferTest
    : public ApiErrorsTest
    , public ::testing::WithParamInterface<OutputBuffer>
{
protected:
    // `read(buffer, buffer_length, &length)` calls the function under test. `unit` is 1 when the function counts
    // BufferLength and the returned length in characters, and sizeof(PTChar) when it counts them in bytes.
    // Returns the return code of the call.
    template <typename Read>
    SQLRETURN checkOutput(const std::string & expected_utf8, std::size_t unit, Read && read) {
        const auto expected = fromUTF8<PTChar>(expected_utf8);
        const auto full_length = static_cast<SQLINTEGER>(expected.size() * unit);
        EXPECT_GE(expected.size(), 2u);

        const PTChar sentinel = PTChar('x');
        std::vector<PTChar> buffer(expected.size() + 4, sentinel);
        SQLINTEGER length = -1;
        SQLRETURN rc = SQL_ERROR;

        switch (GetParam()) {
            case OutputBuffer::Null:
                // "If ... is NULL, ... will still return the total number of bytes [characters] available to return".
                rc = read(nullptr, 0, &length);
                EXPECT_TRUE(SQL_SUCCEEDED(rc)) << rc;
                EXPECT_EQ(length, full_length);
                break;

            case OutputBuffer::ZeroLength:
                rc = read(buffer.data(), 0, &length);
                EXPECT_EQ(rc, SQL_SUCCESS_WITH_INFO);
                EXPECT_EQ(length, full_length);
                EXPECT_EQ(buffer[0], sentinel);
                break;

            case OutputBuffer::NoRoomForNullTerminator: {
                rc = read(buffer.data(), static_cast<SQLINTEGER>(expected.size() * unit), &length);
                EXPECT_EQ(rc, SQL_SUCCESS_WITH_INFO);
                EXPECT_EQ(length, full_length);
                EXPECT_EQ(PTString(buffer.data(), expected.size() - 1), expected.substr(0, expected.size() - 1));
                EXPECT_EQ(buffer[expected.size() - 1], PTChar{});
                EXPECT_EQ(buffer[expected.size()], sentinel);
                break;
            }

            case OutputBuffer::Fits:
                rc = read(buffer.data(), static_cast<SQLINTEGER>((expected.size() + 1) * unit), &length);
                EXPECT_EQ(rc, SQL_SUCCESS);
                EXPECT_EQ(length, full_length);
                EXPECT_EQ(PTString(buffer.data(), expected.size()), expected);
                EXPECT_EQ(buffer[expected.size()], PTChar{});
                break;
        }

        return rc;
    }

    // SQLGetDiagRec and SQLGetDiagField "do not post diagnostic records for themselves": a truncation leaves the
    // records of the statement as they were.
    void expectRecordsUnchanged(const DiagRecord & before, SQLINTEGER count_before) {
        EXPECT_EQ(getDiagNumber(SQL_HANDLE_STMT, hstmt), count_before);
        EXPECT_EQ(getDiagRec(SQL_HANDLE_STMT, hstmt, 1), before);

        SQLRETURN return_code = SQL_SUCCESS;
        EXPECT_EQ(getDiagFieldNum(SQL_HANDLE_STMT, hstmt, 0, SQL_DIAG_RETURNCODE, return_code), SQL_SUCCESS);
        EXPECT_EQ(return_code, SQL_ERROR);
    }

    // A function that is not a diagnostic function posts 01004 when it truncates, and nothing when the value fits.
    void expectTruncationRecord(SQLRETURN rc, SQLSMALLINT handle_type, SQLHANDLE handle) {
        if (rc == SQL_SUCCESS_WITH_INFO) {
            const auto record = getDiagRec(handle_type, handle, 1);
            EXPECT_EQ(record.rc, SQL_SUCCESS);
            EXPECT_EQ(record.sqlstate, "01004");

            SQLRETURN return_code = SQL_ERROR;
            EXPECT_EQ(getDiagFieldNum(handle_type, handle, 0, SQL_DIAG_RETURNCODE, return_code), SQL_SUCCESS);
            EXPECT_EQ(return_code, SQL_SUCCESS_WITH_INFO);
        }
        else {
            EXPECT_EQ(rc, SQL_SUCCESS);
            EXPECT_EQ(getDiagRec(handle_type, handle, 1).rc, SQL_NO_DATA);
        }
    }

    // Sets SQL_DESC_NAME of record 1 of the statement's IPD through the descriptor object, and returns the IPD handle.
    // Not through SQLSetDescField: the Unicode driver reads a character field there as a narrow string, so the value
    // that it stores is not "parameter_name".
    SQLHDESC setParameterName(const std::string & name) {
        const auto ipd = getStatementDescriptor(hstmt, SQL_ATTR_IMP_PARAM_DESC);
        EXPECT_NE(ipd, nullptr);
        EXPECT_EQ(CALL_WITH_TYPED_HANDLE_SKIP_DIAG(SQL_HANDLE_DESC, ipd, [&] (Descriptor & descriptor) {
            descriptor.getRecord(1, SQL_ATTR_IMP_PARAM_DESC).setAttr(SQL_DESC_NAME, name);
            return SQL_SUCCESS;
        }), SQL_SUCCESS);
        return ipd;
    }
};

// SQLGetDiagRec counts BufferLength and *TextLengthPtr in characters.
TEST_P(ApiErrorsOutputBufferTest, GetDiagRecMessageText) {
    failWithInvalidDescriptorIndex();
    const auto record = getDiagRec(SQL_HANDLE_STMT, hstmt, 1);
    const auto count = getDiagNumber(SQL_HANDLE_STMT, hstmt);
    ASSERT_EQ(record.rc, SQL_SUCCESS);

    checkOutput(record.message, 1, [&] (PTChar * buffer, SQLINTEGER buffer_length, SQLINTEGER * length) {
        PTChar sqlstate[6] = {};
        SQLINTEGER native = 0;
        SQLSMALLINT message_length = -1;
        const auto rc = impl::GetDiagRec(SQL_HANDLE_STMT, hstmt, 1, ptcharCast(sqlstate), &native,
            ptcharCast(buffer), static_cast<SQLSMALLINT>(buffer_length), &message_length);
        *length = message_length;

        // The other fields are returned in full also when the message is truncated.
        EXPECT_EQ(toUTF8(PTString(sqlstate)), record.sqlstate);
        EXPECT_EQ(native, record.native);
        return rc;
    });

    expectRecordsUnchanged(record, count);
}

// SQLGetDiagField counts BufferLength and *StringLengthPtr in bytes.
TEST_P(ApiErrorsOutputBufferTest, GetDiagFieldMessageText) {
    failWithInvalidDescriptorIndex();
    const auto record = getDiagRec(SQL_HANDLE_STMT, hstmt, 1);
    const auto count = getDiagNumber(SQL_HANDLE_STMT, hstmt);
    ASSERT_EQ(record.rc, SQL_SUCCESS);

    checkOutput(record.message, sizeof(PTChar), [&] (PTChar * buffer, SQLINTEGER buffer_length, SQLINTEGER * length) {
        SQLSMALLINT field_length = -1;
        const auto rc = impl::GetDiagField(SQL_HANDLE_STMT, hstmt, 1, SQL_DIAG_MESSAGE_TEXT, buffer,
            static_cast<SQLSMALLINT>(buffer_length), &field_length);
        *length = field_length;
        return rc;
    });

    expectRecordsUnchanged(record, count);
}

TEST_P(ApiErrorsOutputBufferTest, GetDiagFieldSqlState) {
    failWithInvalidDescriptorIndex();
    const auto record = getDiagRec(SQL_HANDLE_STMT, hstmt, 1);
    const auto count = getDiagNumber(SQL_HANDLE_STMT, hstmt);
    ASSERT_EQ(record.rc, SQL_SUCCESS);

    checkOutput("07009", sizeof(PTChar), [&] (PTChar * buffer, SQLINTEGER buffer_length, SQLINTEGER * length) {
        SQLSMALLINT field_length = -1;
        const auto rc = impl::GetDiagField(SQL_HANDLE_STMT, hstmt, 1, SQL_DIAG_SQLSTATE, buffer,
            static_cast<SQLSMALLINT>(buffer_length), &field_length);
        *length = field_length;
        return rc;
    });

    expectRecordsUnchanged(record, count);
}

// SQLGetConnectAttr counts BufferLength and *StringLengthPtr in bytes, and posts "01004 String data, right truncated"
// on the connection: "The data returned in *ValuePtr was truncated to be BufferLength minus the null-termination
// character. The length of the untruncated string value is returned in *StringLengthPtr. (Function returns
// SQL_SUCCESS_WITH_INFO.)"
TEST_P(ApiErrorsOutputBufferTest, GetConnectAttrCurrentCatalog) {
    const std::string catalog = "error_paths_database";
    auto catalog_encoded = fromUTF8<PTChar>(catalog);
    ASSERT_EQ(impl::SetConnectAttr(hdbc, SQL_ATTR_CURRENT_CATALOG, catalog_encoded.data(),
        static_cast<SQLINTEGER>(catalog_encoded.size() * sizeof(PTChar))), SQL_SUCCESS);

    const auto rc = checkOutput(catalog, sizeof(PTChar), [&] (PTChar * buffer, SQLINTEGER buffer_length, SQLINTEGER * length) {
        return impl::GetConnectAttr(hdbc, SQL_ATTR_CURRENT_CATALOG, buffer, buffer_length, length);
    });

    expectTruncationRecord(rc, SQL_HANDLE_DBC, hdbc);
}

// SQLGetDescField counts BufferLength and *StringLengthPtr in bytes, SQLGetDescRec counts them in characters. Both post
// "01004 String data, right truncated" on the descriptor when the buffer is too small. SQL_DESC_NAME is a read/write
// field of an IPD record.
TEST_P(ApiErrorsOutputBufferTest, GetDescFieldName) {
    const auto ipd = setParameterName("parameter_name");

    const auto rc = checkOutput("parameter_name", sizeof(PTChar), [&] (PTChar * buffer, SQLINTEGER buffer_length, SQLINTEGER * length) {
        return impl::GetDescField(ipd, 1, SQL_DESC_NAME, buffer, buffer_length, length);
    });

    expectTruncationRecord(rc, SQL_HANDLE_DESC, ipd);
}

TEST_P(ApiErrorsOutputBufferTest, GetDescRecName) {
    const auto ipd = setParameterName("parameter_name");

    const auto rc = checkOutput("parameter_name", 1, [&] (PTChar * buffer, SQLINTEGER buffer_length, SQLINTEGER * length) {
        SQLSMALLINT name_length = -1;
        const auto get_rc = impl::GetDescRec(ipd, 1, ptcharCast(buffer), static_cast<SQLSMALLINT>(buffer_length), &name_length,
            nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
        *length = name_length;
        return get_rc;
    });

    expectTruncationRecord(rc, SQL_HANDLE_DESC, ipd);
}

INSTANTIATE_TEST_SUITE_P(Buffers, ApiErrorsOutputBufferTest, ::testing::Values(
    OutputBuffer::Null,
    OutputBuffer::ZeroLength,
    OutputBuffer::NoRoomForNullTerminator,
    OutputBuffer::Fits
), outputBufferName);

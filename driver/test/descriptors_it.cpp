#include "driver/platform/platform.h"
#include "driver/test/client_utils.h"
#include "driver/test/client_test_base.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Tests for parameter counting, SQLDescribeParam argument checks, and the descriptor functions
// SQLGetDescField, SQLSetDescField, SQLGetDescRec, SQLSetDescRec and SQLCopyDesc.
// The expected values come from the ODBC Programmer's Reference, chapters of these functions,
// "SQLSetDescField: Descriptor fields", and "SQLBindCol" / "SQLBindParameter".

namespace {

std::string firstSqlState(SQLSMALLINT handle_type, SQLHANDLE handle) {
    PTChar state[6] = {};
    PTChar text[1024] = {};
    SQLINTEGER native = 0;
    SQLSMALLINT text_len = 0;
    const auto rc = SQLGetDiagRec(handle_type, handle, 1, ptcharCast(state), &native, ptcharCast(text), std::size(text), &text_len);
    if (!SQL_SUCCEEDED(rc))
        return {};
    return toUTF8(state);
}

template <typename T>
T getDescField(SQLHDESC desc, SQLSMALLINT rec, SQLSMALLINT field) {
    T value{};
    ODBC_CALL_ON_DESC_THROW(desc, SQLGetDescField(desc, rec, field, &value, 0, nullptr));
    return value;
}

void setDescField(SQLHDESC desc, SQLSMALLINT rec, SQLSMALLINT field, std::intptr_t value) {
    ODBC_CALL_ON_DESC_THROW(desc, SQLSetDescField(desc, rec, field, reinterpret_cast<SQLPOINTER>(value), 0));
}

void setDescPointerField(SQLHDESC desc, SQLSMALLINT rec, SQLSMALLINT field, void * value) {
    ODBC_CALL_ON_DESC_THROW(desc, SQLSetDescField(desc, rec, field, value, SQL_IS_POINTER));
}

} // namespace

class DescriptorTest
    : public ClientTestBase
{
protected:
    virtual void TearDown() override {
        for (auto stmt : extra_statements)
            SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        extra_statements.clear();

        // Free the statements before the explicit descriptors that they use.
        if (hstmt) {
            SQLFreeHandle(SQL_HANDLE_STMT, hstmt);
            hstmt = nullptr;
        }

        for (auto desc : explicit_descriptors)
            SQLFreeHandle(SQL_HANDLE_DESC, desc);
        explicit_descriptors.clear();

        ClientTestBase::TearDown();
    }

    SQLHSTMT allocStatement() {
        SQLHSTMT stmt = nullptr;
        ODBC_CALL_ON_DBC_THROW(hdbc, SQLAllocHandle(SQL_HANDLE_STMT, hdbc, &stmt));
        extra_statements.push_back(stmt);
        return stmt;
    }

    SQLHDESC allocDescriptor() {
        SQLHDESC desc = nullptr;
        ODBC_CALL_ON_DBC_THROW(hdbc, SQLAllocHandle(SQL_HANDLE_DESC, hdbc, &desc));
        explicit_descriptors.push_back(desc);
        return desc;
    }

    void freeDescriptor(SQLHDESC desc) {
        explicit_descriptors.erase(std::remove(explicit_descriptors.begin(), explicit_descriptors.end(), desc), explicit_descriptors.end());
        ODBC_CALL_ON_DESC_THROW(desc, SQLFreeHandle(SQL_HANDLE_DESC, desc));
    }

    SQLHDESC statementDescriptor(SQLHSTMT stmt, SQLINTEGER attribute) {
        SQLHDESC desc = nullptr;
        ODBC_CALL_ON_STMT_THROW(stmt, SQLGetStmtAttr(stmt, attribute, &desc, SQL_IS_POINTER, nullptr));
        return desc;
    }

    void execDirect(SQLHSTMT stmt, const std::string & query) {
        auto query_encoded = fromUTF8<PTChar>(query);
        ODBC_CALL_ON_STMT_THROW(stmt, SQLExecDirect(stmt, ptcharCast(query_encoded.data()), SQL_NTS));
    }

    void prepare(SQLHSTMT stmt, const std::string & query) {
        auto query_encoded = fromUTF8<PTChar>(query);
        ODBC_CALL_ON_STMT_THROW(stmt, SQLPrepare(stmt, ptcharCast(query_encoded.data()), SQL_NTS));
    }

    SQLSMALLINT numParams(SQLHSTMT stmt) {
        SQLSMALLINT count = -1;
        ODBC_CALL_ON_STMT_THROW(stmt, SQLNumParams(stmt, &count));
        return count;
    }

    std::vector<SQLHSTMT> extra_statements;
    std::vector<SQLHDESC> explicit_descriptors;
};

template <typename Params>
class DescriptorTestWithParam
    : public DescriptorTest
    , public ::testing::WithParamInterface<Params>
{
};

/***********************************************************************************************************************
 * SQLNumParams
 ***********************************************************************************************************************
 * SQLNumParams returns the number of parameter markers in the prepared statement. A ? inside a quoted string or inside
 * a quoted identifier is part of that text, not a parameter marker.
 **********************************************************************************************************************/
class NumParamsTest
    : public DescriptorTestWithParam<std::tuple<std::string, SQLSMALLINT>>
{
};

TEST_P(NumParamsTest, CountsMarkers) {
    const auto & [query, expected] = GetParam();
    prepare(hstmt, query);
    EXPECT_EQ(numParams(hstmt), expected);
}

INSTANTIATE_TEST_SUITE_P(
    DescriptorTest,
    NumParamsTest,
    ::testing::Values(
        std::make_tuple("SELECT 1",                          0),
        std::make_tuple("SELECT ?",                          1),
        std::make_tuple("SELECT ?, ?, ?",                    3),
        std::make_tuple("SELECT ? + ?",                      2),
        std::make_tuple("SELECT 'a?b'",                      0),
        std::make_tuple("SELECT 'it''s?', ?",                1),
        std::make_tuple("SELECT 'it\\'s', ?",                1),
        std::make_tuple("SELECT 1 AS \"a?b\"",               0),
        std::make_tuple("SELECT ? AS \"x?\", '?', ?",        2)
    )
);

/***********************************************************************************************************************
 * SQLDescribeParam
 ***********************************************************************************************************************
 * SQLSTATE 07009 (Invalid descriptor index): ParameterNumber was greater than the number of parameters in the
 * associated SQL statement. (07009 is also allowed for a marker in a SELECT list, so the markers here are in a WHERE
 * clause.)
 **********************************************************************************************************************/
class DescribeParamIndexTest
    : public DescriptorTestWithParam<std::tuple<std::string, SQLUSMALLINT>>
{
};

TEST_P(DescribeParamIndexTest, InvalidParameterNumber) {
    const auto & [query, parameter_number] = GetParam();
    prepare(hstmt, query);

    SQLSMALLINT data_type = 0;
    SQLULEN parameter_size = 0;
    SQLSMALLINT decimal_digits = 0;
    SQLSMALLINT nullable = 0;
    ASSERT_EQ(SQLDescribeParam(hstmt, parameter_number, &data_type, &parameter_size, &decimal_digits, &nullable), SQL_ERROR);
    EXPECT_EQ(firstSqlState(SQL_HANDLE_STMT, hstmt), "07009");
}

INSTANTIATE_TEST_SUITE_P(
    DescriptorTest,
    DescribeParamIndexTest,
    ::testing::Values(
        std::make_tuple("SELECT 1",                                                    1),
        std::make_tuple("SELECT number FROM system.numbers WHERE number = ? OR number = ?", 3),
        std::make_tuple("SELECT number FROM system.numbers WHERE number = ? OR number = ?", 100)
    )
);

// A number from 1 to the number of parameters is not an invalid descriptor index. The values that SQLDescribeParam
// returns are not checked here, and another error than 07009 is accepted: the driver returns SQL_UNKNOWN_TYPE for an
// unbound parameter (#621), and a fix can also report the function as not supported (IM001).
TEST_F(DescriptorTest, DescribeParamAcceptsEveryParameterNumber) {
    prepare(hstmt, "SELECT number FROM system.numbers WHERE number = ? OR number = ?");

    for (SQLUSMALLINT parameter_number = 1; parameter_number <= 2; ++parameter_number) {
        SQLSMALLINT data_type = 0;
        SQLULEN parameter_size = 0;
        SQLSMALLINT decimal_digits = 0;
        SQLSMALLINT nullable = 0;
        const auto rc = SQLDescribeParam(hstmt, parameter_number, &data_type, &parameter_size, &decimal_digits, &nullable);
        if (rc == SQL_ERROR)
            EXPECT_NE(firstSqlState(SQL_HANDLE_STMT, hstmt), "07009") << parameter_number;
    }
}

TEST_F(DescriptorTest, ParameterQueriesIgnoreExtraBindings) {
    SQLINTEGER values[3] = {1, 2, 3};
    SQLLEN indicators[3] = {0, 0, 0};
    prepare(hstmt, "SELECT ?, ?, ?");
    for (SQLUSMALLINT i = 1; i <= 3; ++i)
        STMT_OK(SQLBindParameter(hstmt, i, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0,
                                 &values[i - 1], 0, &indicators[i - 1]));

    for (const auto & [query, count] : std::vector<std::pair<std::string, SQLSMALLINT>>{
             {"SELECT ?", 1}, {"SELECT 1", 0}}) {
        prepare(hstmt, query);
        EXPECT_EQ(numParams(hstmt), count);
        SQLSMALLINT data_type = 0, decimal_digits = 0, nullable = 0;
        SQLULEN parameter_size = 0;
        EXPECT_EQ(SQLDescribeParam(hstmt, 2, &data_type, &parameter_size, &decimal_digits, &nullable), SQL_ERROR);
        EXPECT_EQ(firstSqlState(SQL_HANDLE_STMT, hstmt), "07009");
    }

    prepare(hstmt, "SELECT ?");
    STMT_OK(SQLBindParameter(hstmt, 3, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0,
                             &values[2], 0, &indicators[2]));
    EXPECT_EQ(numParams(hstmt), 1);
}

/***********************************************************************************************************************
 * Application and implementation parameter descriptors after SQLBindParameter
 ***********************************************************************************************************************
 * SQLBindParameter sets in the APD: SQL_DESC_CONCISE_TYPE and SQL_DESC_TYPE (ValueType), SQL_DESC_OCTET_LENGTH
 * (BufferLength), SQL_DESC_DATA_PTR (ParameterValuePtr), SQL_DESC_OCTET_LENGTH_PTR and SQL_DESC_INDICATOR_PTR
 * (StrLen_or_IndPtr). In the IPD: SQL_DESC_PARAMETER_TYPE (InputOutputType), SQL_DESC_CONCISE_TYPE (ParameterType),
 * and SQL_DESC_LENGTH (ColumnSize) for a character type. SQL_DESC_COUNT is the number of the highest bound parameter.
 **********************************************************************************************************************/
TEST_F(DescriptorTest, BindParameterFillsApdAndIpd) {
    SQLINTEGER int_value = 42;
    SQLLEN int_ind = 0;
    SQLCHAR str_value[32] = "abc";
    SQLLEN str_len = SQL_NTS;

    STMT_OK(SQLBindParameter(hstmt, 1, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, &int_value, 0, &int_ind));
    STMT_OK(SQLBindParameter(hstmt, 3, SQL_PARAM_INPUT, SQL_C_CHAR, SQL_VARCHAR, 10, 0, str_value, sizeof(str_value), &str_len));

    auto apd = statementDescriptor(hstmt, SQL_ATTR_APP_PARAM_DESC);
    auto ipd = statementDescriptor(hstmt, SQL_ATTR_IMP_PARAM_DESC);

    EXPECT_EQ(getDescField<SQLSMALLINT>(apd, 0, SQL_DESC_COUNT), 3);

    EXPECT_EQ(getDescField<SQLSMALLINT>(apd, 1, SQL_DESC_CONCISE_TYPE), SQL_C_SLONG);
    EXPECT_EQ(getDescField<SQLSMALLINT>(apd, 1, SQL_DESC_TYPE), SQL_C_SLONG);
    EXPECT_EQ(getDescField<SQLPOINTER>(apd, 1, SQL_DESC_DATA_PTR), &int_value);
    EXPECT_EQ(getDescField<SQLLEN *>(apd, 1, SQL_DESC_INDICATOR_PTR), &int_ind);
    EXPECT_EQ(getDescField<SQLLEN *>(apd, 1, SQL_DESC_OCTET_LENGTH_PTR), &int_ind);

    EXPECT_EQ(getDescField<SQLSMALLINT>(apd, 3, SQL_DESC_CONCISE_TYPE), SQL_C_CHAR);
    EXPECT_EQ(getDescField<SQLLEN>(apd, 3, SQL_DESC_OCTET_LENGTH), static_cast<SQLLEN>(sizeof(str_value)));
    EXPECT_EQ(getDescField<SQLPOINTER>(apd, 3, SQL_DESC_DATA_PTR), str_value);
    EXPECT_EQ(getDescField<SQLLEN *>(apd, 3, SQL_DESC_INDICATOR_PTR), &str_len);

    EXPECT_EQ(getDescField<SQLSMALLINT>(ipd, 0, SQL_DESC_COUNT), 3);
    EXPECT_EQ(getDescField<SQLSMALLINT>(ipd, 1, SQL_DESC_PARAMETER_TYPE), SQL_PARAM_INPUT);
    EXPECT_EQ(getDescField<SQLSMALLINT>(ipd, 1, SQL_DESC_CONCISE_TYPE), SQL_INTEGER);
    EXPECT_EQ(getDescField<SQLSMALLINT>(ipd, 3, SQL_DESC_CONCISE_TYPE), SQL_VARCHAR);
    EXPECT_EQ(getDescField<SQLULEN>(ipd, 3, SQL_DESC_LENGTH), 10u);
}

// SQLFreeStmt with SQL_RESET_PARAMS sets SQL_DESC_COUNT of the APD to 0.
TEST_F(DescriptorTest, ResetParamsClearsApdCount) {
    SQLINTEGER value = 1;
    SQLLEN ind = 0;
    STMT_OK(SQLBindParameter(hstmt, 2, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, &value, 0, &ind));

    auto apd = statementDescriptor(hstmt, SQL_ATTR_APP_PARAM_DESC);
    ASSERT_EQ(getDescField<SQLSMALLINT>(apd, 0, SQL_DESC_COUNT), 2);

    STMT_OK(SQLFreeStmt(hstmt, SQL_RESET_PARAMS));
    EXPECT_EQ(getDescField<SQLSMALLINT>(apd, 0, SQL_DESC_COUNT), 0);
}

/***********************************************************************************************************************
 * Application row descriptor after SQLBindCol
 ***********************************************************************************************************************
 * SQLBindCol sets SQL_DESC_CONCISE_TYPE and SQL_DESC_TYPE (TargetType), SQL_DESC_OCTET_LENGTH (BufferLength),
 * SQL_DESC_DATA_PTR (TargetValuePtr), SQL_DESC_INDICATOR_PTR and SQL_DESC_OCTET_LENGTH_PTR (StrLen_or_IndPtr).
 * SQL_DESC_COUNT is the number of the highest bound column: unbinding the highest column lowers it to the next bound
 * column, unbinding a lower column does not change it, SQLFreeStmt with SQL_UNBIND sets it to 0.
 * SQLGetDescField and SQLGetDescRec return SQL_NO_DATA for a RecNumber greater than SQL_DESC_COUNT.
 **********************************************************************************************************************/
TEST_F(DescriptorTest, BindColFillsArd) {
    SQLINTEGER int_value = 0;
    SQLLEN int_ind = 0;
    SQLCHAR str_value[16] = {};
    SQLLEN str_ind = 0;

    STMT_OK(SQLBindCol(hstmt, 1, SQL_C_SLONG, &int_value, 0, &int_ind));
    STMT_OK(SQLBindCol(hstmt, 3, SQL_C_CHAR, str_value, sizeof(str_value), &str_ind));

    auto ard = statementDescriptor(hstmt, SQL_ATTR_APP_ROW_DESC);

    EXPECT_EQ(getDescField<SQLSMALLINT>(ard, 0, SQL_DESC_COUNT), 3);

    EXPECT_EQ(getDescField<SQLSMALLINT>(ard, 1, SQL_DESC_CONCISE_TYPE), SQL_C_SLONG);
    EXPECT_EQ(getDescField<SQLSMALLINT>(ard, 1, SQL_DESC_TYPE), SQL_C_SLONG);
    EXPECT_EQ(getDescField<SQLPOINTER>(ard, 1, SQL_DESC_DATA_PTR), &int_value);
    EXPECT_EQ(getDescField<SQLLEN *>(ard, 1, SQL_DESC_INDICATOR_PTR), &int_ind);
    EXPECT_EQ(getDescField<SQLLEN *>(ard, 1, SQL_DESC_OCTET_LENGTH_PTR), &int_ind);

    EXPECT_EQ(getDescField<SQLSMALLINT>(ard, 3, SQL_DESC_CONCISE_TYPE), SQL_C_CHAR);
    EXPECT_EQ(getDescField<SQLLEN>(ard, 3, SQL_DESC_OCTET_LENGTH), static_cast<SQLLEN>(sizeof(str_value)));
    EXPECT_EQ(getDescField<SQLPOINTER>(ard, 3, SQL_DESC_DATA_PTR), str_value);

    SQLSMALLINT type = 0;
    SQLLEN length = 0;
    ODBC_CALL_ON_DESC_THROW(ard, SQLGetDescRec(ard, 3, nullptr, 0, nullptr, &type, nullptr, &length, nullptr, nullptr, nullptr));
    EXPECT_EQ(type, SQL_C_CHAR);
    EXPECT_EQ(length, static_cast<SQLLEN>(sizeof(str_value)));

    SQLSMALLINT unused = 0;
    EXPECT_EQ(SQLGetDescField(ard, 4, SQL_DESC_TYPE, &unused, 0, nullptr), SQL_NO_DATA);
    EXPECT_EQ(SQLGetDescRec(ard, 4, nullptr, 0, nullptr, &type, nullptr, &length, nullptr, nullptr, nullptr), SQL_NO_DATA);
}

TEST_F(DescriptorTest, UnbindColumnsChangesArdCount) {
    SQLINTEGER values[3] = {};
    SQLLEN indicators[3] = {};
    for (SQLUSMALLINT i = 0; i < 3; ++i) {
        STMT_OK(SQLBindCol(hstmt, i + 1, SQL_C_SLONG, &values[i], 0, &indicators[i]));
    }

    auto ard = statementDescriptor(hstmt, SQL_ATTR_APP_ROW_DESC);
    ASSERT_EQ(getDescField<SQLSMALLINT>(ard, 0, SQL_DESC_COUNT), 3);

    // A lower column: no change.
    STMT_OK(SQLBindCol(hstmt, 2, SQL_C_SLONG, nullptr, 0, nullptr));
    EXPECT_EQ(getDescField<SQLSMALLINT>(ard, 0, SQL_DESC_COUNT), 3);

    // The highest column: the next bound column is 1, because column 2 is not bound now.
    STMT_OK(SQLBindCol(hstmt, 3, SQL_C_SLONG, nullptr, 0, nullptr));
    EXPECT_EQ(getDescField<SQLSMALLINT>(ard, 0, SQL_DESC_COUNT), 1);

    STMT_OK(SQLBindCol(hstmt, 3, SQL_C_SLONG, &values[2], 0, &indicators[2]));
    EXPECT_EQ(getDescField<SQLSMALLINT>(ard, 0, SQL_DESC_COUNT), 3);

    STMT_OK(SQLFreeStmt(hstmt, SQL_UNBIND));
    EXPECT_EQ(getDescField<SQLSMALLINT>(ard, 0, SQL_DESC_COUNT), 0);
}

/***********************************************************************************************************************
 * Header fields and statement attributes
 ***********************************************************************************************************************
 * Many header fields are also statement attributes (SQLSetStmtAttr, "SQLSetDescField: Header fields"): setting one
 * sets the other. SQL_DESC_ARRAY_STATUS_PTR and SQL_DESC_ROWS_PROCESSED_PTR are the IRD fields that an application can
 * set.
 **********************************************************************************************************************/
enum class FieldKind { Size, UInteger, Pointer };

struct HeaderFieldCase {
    const char * name;
    SQLINTEGER statement_attribute;
    SQLINTEGER descriptor_attribute;
    SQLSMALLINT field;
    FieldKind kind;
};

void PrintTo(const HeaderFieldCase & c, std::ostream * os) {
    *os << c.name;
}

class HeaderFieldTest
    : public DescriptorTestWithParam<HeaderFieldCase>
{
protected:
    // The Driver Manager reads the IRD only for a prepared or executed statement (SQLSTATE HY007).
    virtual void SetUp() override {
        DescriptorTestWithParam<HeaderFieldCase>::SetUp();
        prepare(hstmt, "SELECT 1");
    }

    SQLULEN getStmtValue(SQLINTEGER attribute, FieldKind kind) {
        if (kind == FieldKind::Pointer) {
            SQLPOINTER value = nullptr;
            STMT_OK(SQLGetStmtAttr(hstmt, attribute, &value, SQL_IS_POINTER, nullptr));
            return reinterpret_cast<SQLULEN>(value);
        }
        SQLULEN value = 0;
        STMT_OK(SQLGetStmtAttr(hstmt, attribute, &value, SQL_IS_UINTEGER, nullptr));
        return value;
    }

    SQLULEN getDescValue(SQLHDESC desc, SQLSMALLINT field, FieldKind kind) {
        switch (kind) {
            case FieldKind::Size:     return getDescField<SQLULEN>(desc, 0, field);
            case FieldKind::UInteger: return getDescField<SQLUINTEGER>(desc, 0, field);
            case FieldKind::Pointer:  return reinterpret_cast<SQLULEN>(getDescField<SQLPOINTER>(desc, 0, field));
        }
        return 0;
    }

    // A value of the field's kind: a size or bind type, or the address of a buffer of this test.
    SQLULEN testValue(FieldKind kind, int which) {
        if (kind == FieldKind::Pointer)
            return reinterpret_cast<SQLULEN>(&buffers[which]);
        return which == 0 ? 5 : 24;
    }

    SQLULEN buffers[2][8] = {};
};

TEST_P(HeaderFieldTest, StatementAttributeSetsDescriptorField) {
    const auto & c = GetParam();
    auto desc = statementDescriptor(hstmt, c.descriptor_attribute);

    const auto value = testValue(c.kind, 0);
    STMT_OK(SQLSetStmtAttr(hstmt, c.statement_attribute, reinterpret_cast<SQLPOINTER>(value), 0));
    EXPECT_EQ(getDescValue(desc, c.field, c.kind), value);
}

TEST_P(HeaderFieldTest, DescriptorFieldSetsStatementAttribute) {
    const auto & c = GetParam();
    auto desc = statementDescriptor(hstmt, c.descriptor_attribute);

    const auto value = testValue(c.kind, 1);
    ODBC_CALL_ON_DESC_THROW(desc, SQLSetDescField(desc, 0, c.field, reinterpret_cast<SQLPOINTER>(value),
        c.kind == FieldKind::Pointer ? SQL_IS_POINTER : 0));
    EXPECT_EQ(getStmtValue(c.statement_attribute, c.kind), value);
}

INSTANTIATE_TEST_SUITE_P(
    DescriptorTest,
    HeaderFieldTest,
    ::testing::Values(
        HeaderFieldCase{"RowArraySize",       SQL_ATTR_ROW_ARRAY_SIZE,         SQL_ATTR_APP_ROW_DESC,   SQL_DESC_ARRAY_SIZE,          FieldKind::Size},
        HeaderFieldCase{"RowBindType",        SQL_ATTR_ROW_BIND_TYPE,          SQL_ATTR_APP_ROW_DESC,   SQL_DESC_BIND_TYPE,           FieldKind::UInteger},
        HeaderFieldCase{"RowBindOffsetPtr",   SQL_ATTR_ROW_BIND_OFFSET_PTR,    SQL_ATTR_APP_ROW_DESC,   SQL_DESC_BIND_OFFSET_PTR,     FieldKind::Pointer},
        HeaderFieldCase{"RowOperationPtr",    SQL_ATTR_ROW_OPERATION_PTR,      SQL_ATTR_APP_ROW_DESC,   SQL_DESC_ARRAY_STATUS_PTR,    FieldKind::Pointer},
        HeaderFieldCase{"RowStatusPtr",       SQL_ATTR_ROW_STATUS_PTR,         SQL_ATTR_IMP_ROW_DESC,   SQL_DESC_ARRAY_STATUS_PTR,    FieldKind::Pointer},
        HeaderFieldCase{"RowsFetchedPtr",     SQL_ATTR_ROWS_FETCHED_PTR,       SQL_ATTR_IMP_ROW_DESC,   SQL_DESC_ROWS_PROCESSED_PTR,  FieldKind::Pointer},
        HeaderFieldCase{"ParamsetSize",       SQL_ATTR_PARAMSET_SIZE,          SQL_ATTR_APP_PARAM_DESC, SQL_DESC_ARRAY_SIZE,          FieldKind::Size},
        HeaderFieldCase{"ParamBindType",      SQL_ATTR_PARAM_BIND_TYPE,        SQL_ATTR_APP_PARAM_DESC, SQL_DESC_BIND_TYPE,           FieldKind::UInteger},
        HeaderFieldCase{"ParamBindOffsetPtr", SQL_ATTR_PARAM_BIND_OFFSET_PTR,  SQL_ATTR_APP_PARAM_DESC, SQL_DESC_BIND_OFFSET_PTR,     FieldKind::Pointer},
        HeaderFieldCase{"ParamOperationPtr",  SQL_ATTR_PARAM_OPERATION_PTR,    SQL_ATTR_APP_PARAM_DESC, SQL_DESC_ARRAY_STATUS_PTR,    FieldKind::Pointer},
        HeaderFieldCase{"ParamStatusPtr",     SQL_ATTR_PARAM_STATUS_PTR,       SQL_ATTR_IMP_PARAM_DESC, SQL_DESC_ARRAY_STATUS_PTR,    FieldKind::Pointer},
        HeaderFieldCase{"ParamsProcessedPtr", SQL_ATTR_PARAMS_PROCESSED_PTR,   SQL_ATTR_IMP_PARAM_DESC, SQL_DESC_ROWS_PROCESSED_PTR,  FieldKind::Pointer}
    ),
    [](const auto & info) { return std::string(info.param.name); }
);

// Defaults of the header fields of the implicitly allocated descriptors ("SQLSetDescField: Initialization of
// descriptor fields").
// The Driver Manager reads the IRD only for a prepared or executed statement (SQLSTATE HY007).
TEST_F(DescriptorTest, ImplicitDescriptorHeaderDefaults) {
    prepare(hstmt, "SELECT 1");

    for (auto attribute : {SQL_ATTR_APP_ROW_DESC, SQL_ATTR_APP_PARAM_DESC, SQL_ATTR_IMP_ROW_DESC, SQL_ATTR_IMP_PARAM_DESC}) {
        auto desc = statementDescriptor(hstmt, attribute);
        EXPECT_EQ(getDescField<SQLSMALLINT>(desc, 0, SQL_DESC_ALLOC_TYPE), SQL_DESC_ALLOC_AUTO) << attribute;
    }

    for (auto attribute : {SQL_ATTR_APP_ROW_DESC, SQL_ATTR_APP_PARAM_DESC, SQL_ATTR_IMP_PARAM_DESC}) {
        auto desc = statementDescriptor(hstmt, attribute);
        EXPECT_EQ(getDescField<SQLSMALLINT>(desc, 0, SQL_DESC_COUNT), 0) << attribute;
    }

    for (auto attribute : {SQL_ATTR_APP_ROW_DESC, SQL_ATTR_APP_PARAM_DESC}) {
        auto desc = statementDescriptor(hstmt, attribute);
        EXPECT_EQ(getDescField<SQLULEN>(desc, 0, SQL_DESC_ARRAY_SIZE), 1u) << attribute;
        EXPECT_EQ(getDescField<SQLUINTEGER>(desc, 0, SQL_DESC_BIND_TYPE), SQL_BIND_BY_COLUMN) << attribute;
        EXPECT_EQ(getDescField<SQLPOINTER>(desc, 0, SQL_DESC_BIND_OFFSET_PTR), nullptr) << attribute;
    }
}

// The header fields set through the descriptors control a fetch: SQL_DESC_ARRAY_SIZE of the ARD is the rowset size,
// the driver writes the number of rows to SQL_DESC_ROWS_PROCESSED_PTR and the row status to SQL_DESC_ARRAY_STATUS_PTR
// of the IRD.
TEST_F(DescriptorTest, RowsetFromDescriptorHeaderFields) {
    auto ard = statementDescriptor(hstmt, SQL_ATTR_APP_ROW_DESC);
    auto ird = statementDescriptor(hstmt, SQL_ATTR_IMP_ROW_DESC);

    SQLINTEGER values[3] = {-1, -1, -1};
    SQLLEN indicators[3] = {};
    SQLULEN rows_fetched = 0;
    SQLUSMALLINT row_status[3] = {SQL_ROW_NOROW, SQL_ROW_NOROW, SQL_ROW_NOROW};

    setDescField(ard, 0, SQL_DESC_ARRAY_SIZE, 3);
    setDescPointerField(ird, 0, SQL_DESC_ROWS_PROCESSED_PTR, &rows_fetched);
    setDescPointerField(ird, 0, SQL_DESC_ARRAY_STATUS_PTR, row_status);
    STMT_OK(SQLBindCol(hstmt, 1, SQL_C_SLONG, values, 0, indicators));

    execDirect(hstmt, "SELECT toInt32(number + 10) FROM numbers(3)");
    STMT_OK(SQLFetch(hstmt));

    EXPECT_EQ(rows_fetched, 3u);
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(values[i], 10 + i) << i;
        EXPECT_EQ(row_status[i], SQL_ROW_SUCCESS) << i;
    }

    EXPECT_EQ(SQLFetch(hstmt), SQL_NO_DATA);
}

/***********************************************************************************************************************
 * The type fields
 ***********************************************************************************************************************
 * SQL_DESC_CONCISE_TYPE, SQL_DESC_TYPE and SQL_DESC_DATETIME_INTERVAL_CODE are interdependent. A concise datetime or
 * interval type sets SQL_DESC_TYPE to the verbose type (SQL_DATETIME or SQL_INTERVAL) and SQL_DESC_DATETIME_INTERVAL_CODE
 * to its subcode; any other concise type sets SQL_DESC_TYPE to the same value and the subcode to 0.
 **********************************************************************************************************************/
class ConciseTypeTest
    : public DescriptorTestWithParam<std::tuple<SQLSMALLINT, SQLSMALLINT, SQLSMALLINT>>
{
};

TEST_P(ConciseTypeTest, SetsTypeAndSubcode) {
    const auto & [concise_type, verbose_type, subcode] = GetParam();
    auto desc = allocDescriptor();

    setDescField(desc, 1, SQL_DESC_CONCISE_TYPE, concise_type);
    EXPECT_EQ(getDescField<SQLSMALLINT>(desc, 1, SQL_DESC_CONCISE_TYPE), concise_type);
    EXPECT_EQ(getDescField<SQLSMALLINT>(desc, 1, SQL_DESC_TYPE), verbose_type);
    EXPECT_EQ(getDescField<SQLSMALLINT>(desc, 1, SQL_DESC_DATETIME_INTERVAL_CODE), subcode);
}

INSTANTIATE_TEST_SUITE_P(
    DescriptorTest,
    ConciseTypeTest,
    ::testing::Values(
        std::make_tuple(SQL_C_SLONG,                   SQL_C_SLONG,   0),
        std::make_tuple(SQL_C_CHAR,                    SQL_C_CHAR,    0),
        std::make_tuple(SQL_C_DOUBLE,                  SQL_C_DOUBLE,  0),
        std::make_tuple(SQL_C_TYPE_DATE,               SQL_DATETIME,  SQL_CODE_DATE),
        std::make_tuple(SQL_C_TYPE_TIME,               SQL_DATETIME,  SQL_CODE_TIME),
        std::make_tuple(SQL_C_TYPE_TIMESTAMP,          SQL_DATETIME,  SQL_CODE_TIMESTAMP),
        std::make_tuple(SQL_C_INTERVAL_DAY,            SQL_INTERVAL,  SQL_CODE_DAY),
        std::make_tuple(SQL_C_INTERVAL_HOUR_TO_SECOND, SQL_INTERVAL,  SQL_CODE_HOUR_TO_SECOND)
    )
);

// SQL_DESC_TYPE set to the verbose type and SQL_DESC_DATETIME_INTERVAL_CODE to a subcode set SQL_DESC_CONCISE_TYPE.
// SQL_DESC_TYPE cannot be a concise datetime or interval type: SQLSTATE HY021 (Inconsistent descriptor information).
TEST_F(DescriptorTest, VerboseTypeAndSubcodeSetConciseType) {
    auto desc = allocDescriptor();

    setDescField(desc, 1, SQL_DESC_TYPE, SQL_DATETIME);
    setDescField(desc, 1, SQL_DESC_DATETIME_INTERVAL_CODE, SQL_CODE_TIMESTAMP);
    EXPECT_EQ(getDescField<SQLSMALLINT>(desc, 1, SQL_DESC_CONCISE_TYPE), SQL_C_TYPE_TIMESTAMP);

    setDescField(desc, 2, SQL_DESC_TYPE, SQL_INTERVAL);
    setDescField(desc, 2, SQL_DESC_DATETIME_INTERVAL_CODE, SQL_CODE_MINUTE);
    EXPECT_EQ(getDescField<SQLSMALLINT>(desc, 2, SQL_DESC_CONCISE_TYPE), SQL_C_INTERVAL_MINUTE);

    ASSERT_EQ(SQLSetDescField(desc, 3, SQL_DESC_TYPE, reinterpret_cast<SQLPOINTER>(SQL_C_TYPE_DATE), 0), SQL_ERROR);
    EXPECT_EQ(firstSqlState(SQL_HANDLE_DESC, desc), "HY021");
}

// SQLGetDescRec returns the type, the datetime subcode, the octet length, the precision and the scale of a record.
TEST_F(DescriptorTest, GetDescRecReturnsTypeFields) {
    auto desc = allocDescriptor();

    setDescField(desc, 1, SQL_DESC_CONCISE_TYPE, SQL_C_TYPE_TIMESTAMP);
    ODBC_CALL_ON_DESC_THROW(desc, SQLSetDescRec(desc, 2, SQL_C_NUMERIC, 0, sizeof(SQL_NUMERIC_STRUCT), 10, 2, nullptr, nullptr, nullptr));

    SQLSMALLINT type = 0;
    SQLSMALLINT sub_type = 0;
    SQLLEN length = 0;
    SQLSMALLINT precision = -1;
    SQLSMALLINT scale = -1;

    ODBC_CALL_ON_DESC_THROW(desc, SQLGetDescRec(desc, 1, nullptr, 0, nullptr, &type, &sub_type, &length, &precision, &scale, nullptr));
    EXPECT_EQ(type, SQL_DATETIME);
    EXPECT_EQ(sub_type, SQL_CODE_TIMESTAMP);

    ODBC_CALL_ON_DESC_THROW(desc, SQLGetDescRec(desc, 2, nullptr, 0, nullptr, &type, &sub_type, &length, &precision, &scale, nullptr));
    EXPECT_EQ(type, SQL_C_NUMERIC);
    EXPECT_EQ(length, static_cast<SQLLEN>(sizeof(SQL_NUMERIC_STRUCT)));
    EXPECT_EQ(precision, 10);
    EXPECT_EQ(scale, 2);
}

// "SQLSetDescField: When the SQL_DESC_TYPE field is set": a character type sets SQL_DESC_LENGTH to 1 and
// SQL_DESC_PRECISION to 0; a numeric type sets SQL_DESC_SCALE to 0. Setting the type unbinds the record
// (SQL_DESC_DATA_PTR becomes a null pointer).
TEST_F(DescriptorTest, SettingTypeSetsDefaultsAndUnbinds) {
    auto desc = allocDescriptor();
    SQLCHAR buffer[16] = {};

    setDescField(desc, 1, SQL_DESC_LENGTH, 20);
    setDescField(desc, 1, SQL_DESC_PRECISION, 5);
    setDescField(desc, 1, SQL_DESC_TYPE, SQL_C_CHAR);
    EXPECT_EQ(getDescField<SQLULEN>(desc, 1, SQL_DESC_LENGTH), 1u);
    EXPECT_EQ(getDescField<SQLSMALLINT>(desc, 1, SQL_DESC_PRECISION), 0);

    setDescField(desc, 2, SQL_DESC_SCALE, 4);
    setDescField(desc, 2, SQL_DESC_TYPE, SQL_C_NUMERIC);
    EXPECT_EQ(getDescField<SQLSMALLINT>(desc, 2, SQL_DESC_SCALE), 0);

    setDescField(desc, 3, SQL_DESC_TYPE, SQL_C_CHAR);
    setDescPointerField(desc, 3, SQL_DESC_DATA_PTR, buffer);
    ASSERT_EQ(getDescField<SQLPOINTER>(desc, 3, SQL_DESC_DATA_PTR), buffer);
    setDescField(desc, 3, SQL_DESC_TYPE, SQL_C_SLONG);
    EXPECT_EQ(getDescField<SQLPOINTER>(desc, 3, SQL_DESC_DATA_PTR), nullptr);
}

/***********************************************************************************************************************
 * Bindings made with SQLSetDescRec and SQLSetDescField
 ***********************************************************************************************************************
 * SQLSetDescRec, or SQLSetDescField with SQL_DESC_DATA_PTR set last, binds a column (ARD) or a parameter (APD).
 **********************************************************************************************************************/
// SQLFetch, "Separate Length and Indicator Buffers": with two buffers, a value that is not NULL sets the indicator
// buffer to 0 and the length buffer to the length; a NULL sets the indicator buffer to SQL_NULL_DATA and does not
// change the length buffer.
TEST_F(DescriptorTest, SetDescRecBindsColumns) {
    auto ard = statementDescriptor(hstmt, SQL_ATTR_APP_ROW_DESC);

    // The buffers start with the values of a NULL row, so that a buffer that the fetch does not write fails the test.
    SQLINTEGER int_value = 0;
    SQLLEN int_len = SQL_NULL_DATA;
    SQLLEN int_ind = SQL_NULL_DATA;
    SQLCHAR str_value[16] = {};
    SQLLEN str_len = SQL_NULL_DATA;
    SQLLEN str_ind = SQL_NULL_DATA;

    ODBC_CALL_ON_DESC_THROW(ard, SQLSetDescRec(ard, 1, SQL_C_SLONG, 0, sizeof(int_value), 0, 0, &int_value, &int_len, &int_ind));
    ODBC_CALL_ON_DESC_THROW(ard, SQLSetDescRec(ard, 2, SQL_C_CHAR, 0, sizeof(str_value), 0, 0, str_value, &str_len, &str_ind));
    EXPECT_EQ(getDescField<SQLSMALLINT>(ard, 0, SQL_DESC_COUNT), 2);

    SQLSMALLINT type = 0;
    SQLLEN length = 0;
    ODBC_CALL_ON_DESC_THROW(ard, SQLGetDescRec(ard, 1, nullptr, 0, nullptr, &type, nullptr, &length, nullptr, nullptr, nullptr));
    EXPECT_EQ(type, SQL_C_SLONG);
    EXPECT_EQ(length, static_cast<SQLLEN>(sizeof(int_value)));

    execDirect(hstmt, "SELECT toInt32(42), 'abc'");
    STMT_OK(SQLFetch(hstmt));
    EXPECT_EQ(int_value, 42);
    EXPECT_EQ(int_len, static_cast<SQLLEN>(sizeof(int_value)));
    EXPECT_EQ(int_ind, 0);
    EXPECT_EQ(str_len, 3);
    EXPECT_EQ(str_ind, 0);
    EXPECT_EQ(std::string(reinterpret_cast<char *>(str_value)), "abc");
}

TEST_F(DescriptorTest, SetDescFieldBindsColumn) {
    auto ard = statementDescriptor(hstmt, SQL_ATTR_APP_ROW_DESC);

    SQLBIGINT value = 0;
    SQLLEN ind = 0;

    setDescField(ard, 1, SQL_DESC_CONCISE_TYPE, SQL_C_SBIGINT);
    setDescPointerField(ard, 1, SQL_DESC_INDICATOR_PTR, &ind);
    setDescPointerField(ard, 1, SQL_DESC_OCTET_LENGTH_PTR, &ind);
    setDescPointerField(ard, 1, SQL_DESC_DATA_PTR, &value);

    execDirect(hstmt, "SELECT toInt64(-9000000000)");
    STMT_OK(SQLFetch(hstmt));
    EXPECT_EQ(value, -9000000000LL);
    EXPECT_EQ(ind, static_cast<SQLLEN>(sizeof(value)));
}

// A NULL value sets the indicator to SQL_NULL_DATA and leaves the data buffer unchanged.
TEST_F(DescriptorTest, SetDescRecBindingReportsNull) {
    auto ard = statementDescriptor(hstmt, SQL_ATTR_APP_ROW_DESC);

    SQLINTEGER value = 7;
    SQLLEN ind = 0;
    ODBC_CALL_ON_DESC_THROW(ard, SQLSetDescRec(ard, 1, SQL_C_SLONG, 0, sizeof(value), 0, 0, &value, &ind, &ind));

    execDirect(hstmt, "SELECT CAST(NULL AS Nullable(Int32))");
    STMT_OK(SQLFetch(hstmt));
    EXPECT_EQ(ind, SQL_NULL_DATA);
    EXPECT_EQ(value, 7);
}

TEST_F(DescriptorTest, SeparateIndicatorBufferReportsNull) {
    auto ard = statementDescriptor(hstmt, SQL_ATTR_APP_ROW_DESC);

    SQLINTEGER value = 7;
    SQLLEN len = 123;
    SQLLEN ind = 0;
    ODBC_CALL_ON_DESC_THROW(ard, SQLSetDescRec(ard, 1, SQL_C_SLONG, 0, sizeof(value), 0, 0, &value, &len, &ind));

    execDirect(hstmt, "SELECT CAST(NULL AS Nullable(Int32))");
    STMT_OK(SQLFetch(hstmt));
    EXPECT_EQ(ind, SQL_NULL_DATA);
    EXPECT_EQ(len, 123);
    EXPECT_EQ(value, 7);
}

TEST_F(DescriptorTest, ParameterBoundThroughDescriptors) {
    auto apd = statementDescriptor(hstmt, SQL_ATTR_APP_PARAM_DESC);
    auto ipd = statementDescriptor(hstmt, SQL_ATTR_IMP_PARAM_DESC);

    SQLINTEGER param = 41;
    SQLLEN param_ind = 0;
    ODBC_CALL_ON_DESC_THROW(apd, SQLSetDescRec(apd, 1, SQL_C_SLONG, 0, sizeof(param), 0, 0, &param, &param_ind, &param_ind));
    setDescField(ipd, 1, SQL_DESC_CONCISE_TYPE, SQL_INTEGER);
    setDescField(ipd, 1, SQL_DESC_PARAMETER_TYPE, SQL_PARAM_INPUT);

    SQLINTEGER result = 0;
    SQLLEN result_ind = 0;
    STMT_OK(SQLBindCol(hstmt, 1, SQL_C_SLONG, &result, 0, &result_ind));

    execDirect(hstmt, "SELECT ? + 1");
    STMT_OK(SQLFetch(hstmt));
    EXPECT_EQ(result, 42);
}

/***********************************************************************************************************************
 * SQLCopyDesc
 ***********************************************************************************************************************
 * All fields except SQL_DESC_ALLOC_TYPE are copied, so a copied ARD binds the same buffers.
 **********************************************************************************************************************/
TEST_F(DescriptorTest, CopiedArdBindsColumnsOfAnotherStatement) {
    SQLINTEGER int_value = 0;
    SQLLEN int_ind = 0;
    SQLCHAR str_value[16] = {};
    SQLLEN str_ind = 0;
    STMT_OK(SQLBindCol(hstmt, 1, SQL_C_SLONG, &int_value, 0, &int_ind));
    STMT_OK(SQLBindCol(hstmt, 2, SQL_C_CHAR, str_value, sizeof(str_value), &str_ind));

    auto other = allocStatement();
    auto source = statementDescriptor(hstmt, SQL_ATTR_APP_ROW_DESC);
    auto target = statementDescriptor(other, SQL_ATTR_APP_ROW_DESC);
    ODBC_CALL_ON_DESC_THROW(target, SQLCopyDesc(source, target));

    EXPECT_EQ(getDescField<SQLSMALLINT>(target, 0, SQL_DESC_COUNT), 2);
    EXPECT_EQ(getDescField<SQLSMALLINT>(target, 0, SQL_DESC_ALLOC_TYPE), SQL_DESC_ALLOC_AUTO);
    EXPECT_EQ(getDescField<SQLPOINTER>(target, 2, SQL_DESC_DATA_PTR), str_value);

    execDirect(other, "SELECT toInt32(7), 'xyz'");
    ODBC_CALL_ON_STMT_THROW(other, SQLFetch(other));
    EXPECT_EQ(int_value, 7);
    EXPECT_EQ(str_ind, 3);
    EXPECT_EQ(std::string(reinterpret_cast<char *>(str_value)), "xyz");
}

TEST_F(DescriptorTest, CopyKeepsAllocTypeOfTarget) {
    SQLINTEGER value = 0;
    SQLLEN ind = 0;
    STMT_OK(SQLBindCol(hstmt, 1, SQL_C_SLONG, &value, 0, &ind));
    STMT_OK(SQLSetStmtAttr(hstmt, SQL_ATTR_ROW_ARRAY_SIZE, reinterpret_cast<SQLPOINTER>(4), 0));

    auto implicit_ard = statementDescriptor(hstmt, SQL_ATTR_APP_ROW_DESC);
    auto desc = allocDescriptor();
    ODBC_CALL_ON_DESC_THROW(desc, SQLCopyDesc(implicit_ard, desc));

    EXPECT_EQ(getDescField<SQLSMALLINT>(desc, 0, SQL_DESC_ALLOC_TYPE), SQL_DESC_ALLOC_USER);
    EXPECT_EQ(getDescField<SQLSMALLINT>(desc, 0, SQL_DESC_COUNT), 1);
    EXPECT_EQ(getDescField<SQLULEN>(desc, 0, SQL_DESC_ARRAY_SIZE), 4u);
    EXPECT_EQ(getDescField<SQLSMALLINT>(desc, 1, SQL_DESC_CONCISE_TYPE), SQL_C_SLONG);
    EXPECT_EQ(getDescField<SQLPOINTER>(desc, 1, SQL_DESC_DATA_PTR), &value);

    // And the other way: the implicit target stays automatically allocated.
    auto other = allocStatement();
    auto other_ard = statementDescriptor(other, SQL_ATTR_APP_ROW_DESC);
    ODBC_CALL_ON_DESC_THROW(other_ard, SQLCopyDesc(desc, other_ard));
    EXPECT_EQ(getDescField<SQLSMALLINT>(other_ard, 0, SQL_DESC_ALLOC_TYPE), SQL_DESC_ALLOC_AUTO);
    EXPECT_EQ(getDescField<SQLSMALLINT>(other_ard, 0, SQL_DESC_COUNT), 1);
}

/***********************************************************************************************************************
 * Explicitly allocated descriptors
 ***********************************************************************************************************************
 * SQLAllocHandle(SQL_HANDLE_DESC) allocates a descriptor with SQL_DESC_ALLOC_TYPE SQL_DESC_ALLOC_USER. Set as
 * SQL_ATTR_APP_ROW_DESC, it replaces the implicit ARD: SQLBindCol and the fetch use it. It can be the ARD of more than
 * one statement of the connection.
 **********************************************************************************************************************/
TEST_F(DescriptorTest, ExplicitArdIsUsedForFetch) {
    auto implicit_ard = statementDescriptor(hstmt, SQL_ATTR_APP_ROW_DESC);
    auto desc = allocDescriptor();
    EXPECT_EQ(getDescField<SQLSMALLINT>(desc, 0, SQL_DESC_ALLOC_TYPE), SQL_DESC_ALLOC_USER);
    EXPECT_EQ(getDescField<SQLSMALLINT>(desc, 0, SQL_DESC_COUNT), 0);

    STMT_OK(SQLSetStmtAttr(hstmt, SQL_ATTR_APP_ROW_DESC, desc, SQL_IS_POINTER));
    EXPECT_EQ(statementDescriptor(hstmt, SQL_ATTR_APP_ROW_DESC), desc);

    SQLINTEGER value = 0;
    SQLLEN ind = 0;
    STMT_OK(SQLBindCol(hstmt, 1, SQL_C_SLONG, &value, 0, &ind));
    EXPECT_EQ(getDescField<SQLSMALLINT>(desc, 0, SQL_DESC_COUNT), 1);
    EXPECT_EQ(getDescField<SQLPOINTER>(desc, 1, SQL_DESC_DATA_PTR), &value);
    EXPECT_EQ(getDescField<SQLSMALLINT>(implicit_ard, 0, SQL_DESC_COUNT), 0);

    execDirect(hstmt, "SELECT toInt32(5)");
    STMT_OK(SQLFetch(hstmt));
    EXPECT_EQ(value, 5);

    // The second statement uses the same descriptor, not a copy: a binding made through the first statement after the
    // association is used by the second one.
    auto other = allocStatement();
    ODBC_CALL_ON_STMT_THROW(other, SQLSetStmtAttr(other, SQL_ATTR_APP_ROW_DESC, desc, SQL_IS_POINTER));
    SQLINTEGER other_value = 0;
    SQLLEN other_ind = 0;
    STMT_OK(SQLBindCol(hstmt, 1, SQL_C_SLONG, &other_value, 0, &other_ind));
    execDirect(other, "SELECT toInt32(6)");
    ODBC_CALL_ON_STMT_THROW(other, SQLFetch(other));
    EXPECT_EQ(other_value, 6);
    EXPECT_EQ(value, 5);

    ODBC_CALL_ON_STMT_THROW(other, SQLFreeHandle(SQL_HANDLE_STMT, other));
    extra_statements.clear();
    STMT_OK(SQLFreeHandle(SQL_HANDLE_STMT, hstmt));
    hstmt = nullptr;
    freeDescriptor(desc);
}

// An explicitly allocated APD is used by SQLExecDirect. A second statement can share it; its own IPD gives the SQL
// type of the parameter. (unixODBC answers SQLGetStmtAttr for SQL_ATTR_APP_PARAM_DESC and SQL_ATTR_APP_ROW_DESC from
// its own state; the results of the queries show what the driver uses.)
TEST_F(DescriptorTest, ExplicitApdIsUsedForExecute) {
    auto desc = allocDescriptor();
    STMT_OK(SQLSetStmtAttr(hstmt, SQL_ATTR_APP_PARAM_DESC, desc, SQL_IS_POINTER));
    EXPECT_EQ(statementDescriptor(hstmt, SQL_ATTR_APP_PARAM_DESC), desc);

    SQLINTEGER param = 41;
    SQLLEN param_ind = 0;
    STMT_OK(SQLBindParameter(hstmt, 1, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, &param, 0, &param_ind));
    EXPECT_EQ(getDescField<SQLSMALLINT>(desc, 0, SQL_DESC_COUNT), 1);
    EXPECT_EQ(getDescField<SQLPOINTER>(desc, 1, SQL_DESC_DATA_PTR), &param);

    SQLINTEGER result = 0;
    SQLLEN result_ind = 0;
    auto select_param_plus_one = [&] (SQLHSTMT stmt) {
        result = 0;
        ODBC_CALL_ON_STMT_THROW(stmt, SQLBindCol(stmt, 1, SQL_C_SLONG, &result, 0, &result_ind));
        execDirect(stmt, "SELECT ? + 1");
        ODBC_CALL_ON_STMT_THROW(stmt, SQLFetch(stmt));
        return result;
    };
    EXPECT_EQ(select_param_plus_one(hstmt), 42);

    // The second statement uses the same descriptor, not a copy: a binding made through the first statement after the
    // association is used by the second one.
    auto other = allocStatement();
    ODBC_CALL_ON_STMT_THROW(other, SQLSetStmtAttr(other, SQL_ATTR_APP_PARAM_DESC, desc, SQL_IS_POINTER));
    auto other_ipd = statementDescriptor(other, SQL_ATTR_IMP_PARAM_DESC);
    setDescField(other_ipd, 1, SQL_DESC_CONCISE_TYPE, SQL_INTEGER);
    setDescField(other_ipd, 1, SQL_DESC_PARAMETER_TYPE, SQL_PARAM_INPUT);
    SQLINTEGER other_param = 99;
    SQLLEN other_param_ind = 0;
    STMT_OK(SQLBindParameter(hstmt, 1, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, &other_param, 0, &other_param_ind));
    EXPECT_EQ(select_param_plus_one(other), 100);
}

// SQLFreeHandle: when an explicitly allocated descriptor is freed, the statements that use it revert to their
// implicitly allocated descriptors, with the bindings that these have.
TEST_F(DescriptorTest, FreeingExplicitArdRevertsToImplicitArd) {
    auto implicit_ard = statementDescriptor(hstmt, SQL_ATTR_APP_ROW_DESC);
    SQLINTEGER implicit_value = -1;
    SQLLEN implicit_ind = 0;
    STMT_OK(SQLBindCol(hstmt, 1, SQL_C_SLONG, &implicit_value, 0, &implicit_ind));

    auto desc = allocDescriptor();
    STMT_OK(SQLSetStmtAttr(hstmt, SQL_ATTR_APP_ROW_DESC, desc, SQL_IS_POINTER));
    SQLINTEGER explicit_value = -1;
    SQLLEN explicit_ind = 0;
    STMT_OK(SQLBindCol(hstmt, 1, SQL_C_SLONG, &explicit_value, 0, &explicit_ind));

    freeDescriptor(desc);
    EXPECT_EQ(statementDescriptor(hstmt, SQL_ATTR_APP_ROW_DESC), implicit_ard);
    EXPECT_EQ(getDescField<SQLSMALLINT>(implicit_ard, 0, SQL_DESC_COUNT), 1);

    execDirect(hstmt, "SELECT toInt32(9)");
    STMT_OK(SQLFetch(hstmt));
    EXPECT_EQ(implicit_value, 9);
    EXPECT_EQ(explicit_value, -1);
}

// SQLSTATE HY017: an implicitly allocated descriptor of another statement cannot be set as SQL_ATTR_APP_ROW_DESC or
// SQL_ATTR_APP_PARAM_DESC. The reference marks this check as one of the Driver Manager; unixODBC returns it without a
// call to the driver.
TEST_F(DescriptorTest, ImplicitDescriptorOfAnotherStatementIsRefused) {
    auto other = allocStatement();
    for (auto attribute : {SQL_ATTR_APP_ROW_DESC, SQL_ATTR_APP_PARAM_DESC}) {
        auto other_desc = statementDescriptor(other, attribute);
        ASSERT_EQ(SQLSetStmtAttr(hstmt, attribute, other_desc, SQL_IS_POINTER), SQL_ERROR) << attribute;
        EXPECT_EQ(firstSqlState(SQL_HANDLE_STMT, hstmt), "HY017") << attribute;
    }
}

// SQLSTATE HY024: an explicitly allocated descriptor of another connection cannot be set as SQL_ATTR_APP_ROW_DESC or
// SQL_ATTR_APP_PARAM_DESC. unixODBC returns it without a call to the driver; with other Driver Managers the driver
// checks it.
TEST_F(DescriptorTest, DescriptorOfAnotherConnectionIsRefused) {
    SQLHDBC other_dbc = nullptr;
    ODBC_CALL_ON_ENV_THROW(henv, SQLAllocHandle(SQL_HANDLE_DBC, henv, &other_dbc));
    auto free_dbc = [](SQLHDBC dbc) { SQLDisconnect(dbc); SQLFreeHandle(SQL_HANDLE_DBC, dbc); };
    auto other_dbc_cleanup = std::unique_ptr<void, decltype(free_dbc)>(other_dbc, free_dbc);

    auto dsn = fromUTF8<PTChar>(TestEnvironment::getInstance().getDSN());
    ODBC_CALL_ON_DBC_THROW(other_dbc, SQLConnect(other_dbc, ptcharCast(dsn.data()), SQL_NTS, nullptr, 0, nullptr, 0));

    SQLHDESC other_desc = nullptr;
    ODBC_CALL_ON_DBC_THROW(other_dbc, SQLAllocHandle(SQL_HANDLE_DESC, other_dbc, &other_desc));
    auto free_desc = [](SQLHDESC desc) { SQLFreeHandle(SQL_HANDLE_DESC, desc); };
    auto other_desc_cleanup = std::unique_ptr<void, decltype(free_desc)>(other_desc, free_desc);

    for (auto attribute : {SQL_ATTR_APP_ROW_DESC, SQL_ATTR_APP_PARAM_DESC}) {
        ASSERT_EQ(SQLSetStmtAttr(hstmt, attribute, other_desc, SQL_IS_POINTER), SQL_ERROR) << attribute;
        EXPECT_EQ(firstSqlState(SQL_HANDLE_STMT, hstmt), "HY024") << attribute;
    }
}

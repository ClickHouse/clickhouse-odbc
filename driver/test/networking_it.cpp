#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <random>
#include <asio.hpp>
#include <gtest/gtest.h>
#include <zstd.h>
#include "driver/utils/conversion.h"
#include "driver/test/client_utils.h"

#if defined(_WIN32)
#    define NOMINMAX
#    define WIN32_LEAN_AND_MEAN
#    define VC_EXTRALEAN
#    include <windows.h>
#endif

#include <sql.h>
#include <sqlext.h>

#include "http_server/TestHTTPServer.h"

#if !defined(_WIN32)
#    include <asio/ssl.hpp>
#    include <openssl/evp.h>
#    include <openssl/pem.h>
#    include <openssl/x509.h>
#    include <openssl/x509v3.h>
#endif

namespace {

#define CRLF "\r\n"

#define ODBC_HEADER_DATA                                               \
    "\x02\x00\x00\x00\x02\x00\x00\x00\x04\x00\x00\x00\x6E\x61\x6D\x65" \
    "\x06\x00\x00\x00\x6E\x75\x6D\x62\x65\x72\x02\x00\x00\x00\x04\x00" \
    "\x00\x00\x74\x79\x70\x65\x06\x00\x00\x00\x55\x49\x6E\x74\x36\x34"

#define ODBC_HEADER                                                    \
    "30" CRLF                                                          \
    ODBC_HEADER_DATA                                                   \
    CRLF

#define CH_EXCEPTION_TEXT                                              \
    "__exception__\r\n"                                                \
    "Code: 395. DB::Exception: ClickHouse Exception. "                 \
    "(CLICKHOUSE_EXCEPTION) (version 25.5.8.1)"

#define CH_EXCEPTION_CHUNK                                             \
    "68" CRLF                                                          \
    CH_EXCEPTION_TEXT                                                  \
    CRLF

#define HTTP_HEADER "HTTP/1.1 200 OK\r\n"                            \
                    "Connection: Keep-Alive\r\n"                     \
                    "Content-Type: application/octet-stream\r\n"     \
                    "Transfer-Encoding: chunked\r\n"

#define ZSTD_HEADER "Content-Encoding: zstd\r\n"

#define ZERO_CHUNK "0" CRLF CRLF

class NetworkingTest : public testing::Test
{
public:
    NetworkingTest() = default;

protected:

    virtual void SetUp() override {
        ODBC_CALL_ON_ENV_THROW(env, SQLAllocHandle(SQL_HANDLE_ENV, nullptr, &env));
        ASSERT_TRUE(env);

        ODBC_CALL_ON_ENV_THROW(
            env, SQLSetEnvAttr(env, SQL_ATTR_ODBC_VERSION, reinterpret_cast<SQLPOINTER>(SQL_OV_ODBC3), 0));
        ODBC_CALL_ON_ENV_THROW(env, SQLAllocHandle(SQL_HANDLE_DBC, env, &dbc));
        ASSERT_TRUE(dbc);

        connect();
    }

    // Connect to the test server, optionally with additional connection string
    // attributes (e.g. "AccessToken=abc;") and a query string for the URL (e.g. "?a=b"), and
    // allocate a statement.
    void connect(const std::string & extra_attributes = "", const std::string & url_query = "") {
        SQLTCHAR final_connection_string[1024];
        SQLSMALLINT final_connection_string_len = 0;

        auto connection_string = fromUTF8<PTChar>(
#if defined(UNICODE)
            "Driver={ClickHouse ODBC Driver (Unicode)};"
#else
            "Driver={ClickHouse ODBC Driver (ANSI)};"
#endif
            // DriverLog=no: Debug builds log every call by default, and some of these tests fetch
            // hundreds of thousands of rows. Writing that log into the test output captured by
            // ctest can make the tests time out. It comes after `extra_attributes`, because the
            // first value of a key wins, so that "DriverLog=yes;" can still enable the log.
            "URL=http://127.0.0.1:" + std::to_string(server.port()) + "/" + url_query + ";Timeout=5;" + extra_attributes + "DriverLog=no;");
        ODBC_CALL_ON_DBC_THROW(dbc, SQLDriverConnect(
            dbc,
            nullptr,
            ptcharCast(connection_string.data()),
            SQL_NTS,
            final_connection_string, sizeof(final_connection_string),
            &final_connection_string_len, SQL_DRIVER_NOPROMPT));

        ODBC_CALL_ON_DBC_THROW(dbc, SQLAllocHandle(SQL_HANDLE_STMT, dbc, &stmt));
        ASSERT_TRUE(stmt);
    }

    // Reconnect with additional connection string attributes and a query string for the URL.
    void reconnect(const std::string & extra_attributes, const std::string & url_query = "") {
        ODBC_CALL_ON_STMT_THROW(stmt, SQLFreeHandle(SQL_HANDLE_STMT, stmt));
        stmt = nullptr;
        ODBC_CALL_ON_DBC_THROW(dbc, SQLDisconnect(dbc));
        connect(extra_attributes, url_query);
    }

    virtual void TearDown() override {
        // `stmt` can be null if `reconnect()` failed half-way through.
        if (stmt) {
            ODBC_CALL_ON_STMT_THROW(stmt, SQLFreeStmt(stmt, SQL_CLOSE));
            ODBC_CALL_ON_STMT_THROW(stmt, SQLFreeHandle(SQL_HANDLE_STMT, stmt));
        }
        ODBC_CALL_ON_DBC_THROW(dbc, SQLDisconnect(dbc));
        ODBC_CALL_ON_DBC_THROW(dbc, SQLFreeHandle(SQL_HANDLE_DBC, dbc));
        ODBC_CALL_ON_ENV_THROW(env, SQLFreeHandle(SQL_HANDLE_ENV, env));
    }

    void setResponse(TcpServer::KeepAlive keep_alive, std::vector<char> response) {
        server.setResponse(std::vector<char>(std::begin(response), std::end(response)));
        server.setKeepAlive(keep_alive);
    }

    void executeInserts(bool close_cursor = false) {
        auto query = fromUTF8<PTChar>("INSERT INTO test VALUES (?)");
        ODBC_CALL_ON_STMT_THROW(stmt, SQLPrepare(stmt, ptcharCast(query.data()), SQL_NTS));
        for (SQLINTEGER value = 0; value < 5; ++value) {
            ODBC_CALL_ON_STMT_THROW(stmt, SQLBindParameter(
                stmt, 1, SQL_PARAM_INPUT, SQL_C_LONG, SQL_INTEGER, 0, 0, &value, sizeof(value), nullptr));
            ODBC_CALL_ON_STMT_THROW(stmt, SQLExecute(stmt));
            if (close_cursor)
                ODBC_CALL_ON_STMT_THROW(stmt, SQLFreeStmt(stmt, SQL_CLOSE));
        }
    }

    using KeepAlive = TcpServer::KeepAlive;

    TcpServer server{0};
    SQLHENV env{nullptr};
    SQLHDBC dbc{nullptr};
    SQLHSTMT stmt{nullptr};
};

#define EXPECT_THROW_MESSAGE(expr, type, message) \
    EXPECT_THROW({ \
        try { \
            expr; \
        } catch (const type & ex) { \
            ASSERT_STREQ(ex.what(), (message)); \
            throw; \
        } \
    }, type);

// A reset connection is reported by the OS: "Connection reset by peer" (POSIX), "Connection was reset" (Windows).
#define EXPECT_THROW_RESET(expr) \
    EXPECT_THROW({ \
        try { \
            expr; \
        } catch (const std::runtime_error & ex) { \
            const std::string what = ex.what(); \
            ASSERT_TRUE(what.starts_with("1:[HY000][1]Recv failure: Connection") && what.find("reset") != std::string::npos) << what; \
            throw; \
        } \
    }, std::runtime_error);

/**
 * Small helper that allows generating real testable ODBCDriver2 data,
 * format it in chunks and perform other manipulations to generate different
 * test server responses.
 */
class ClickHouseResponseGenerator
{
public:

    ClickHouseResponseGenerator()
    {
        stream.write(ODBC_HEADER_DATA, sizeof(ODBC_HEADER_DATA) - 1);
    }

    ClickHouseResponseGenerator & generate(size_t min_size)
    {
        std::uniform_int_distribution<uint64_t> dist{0, INT32_MAX};
        size_t size = 0;
        while (size < min_size) {
            const auto value = dist(rnd_gen);
            const auto value_str = std::to_string(value);
            const uint32_t value_len = value_str.size();
            char value_len_bytes[4] = {};
            memcpy(value_len_bytes, &value_len, sizeof(value_len_bytes));
            stream.write(value_len_bytes, sizeof(value_len_bytes));
            stream << std::to_string(value);
            sum += value;
            size += value_len + sizeof(value_len_bytes);
        }
        return *this;
    }

    ClickHouseResponseGenerator & append(std::string str)
    {
        stream << str;
        return *this;
    }


    ClickHouseResponseGenerator & append_last_chunk()
    {
        stream.write("0\r\n\r\n", 5);
        return *this;
    }

    ClickHouseResponseGenerator & cut(size_t pos)
    {
        auto str = stream.str();
        if (pos < str.size()) {
            str.resize(pos);
            stream = std::stringstream{};
            stream << str;
        }
        return *this;
    }

    ClickHouseResponseGenerator & chunk(size_t max_chunk_size)
    {
        std::string data = stream.str();
        stream = std::stringstream{};

        size_t pos = 0;
        while (data.size() - pos >= max_chunk_size) {
            stream << chunk_separator_for_size(max_chunk_size);
            stream << std::string_view(&data[pos], max_chunk_size) << "\r\n";
            pos += max_chunk_size;
        }

        if (data.size() - pos > 0) {
            const size_t chunk_size = data.size() - pos;
            stream << chunk_separator_for_size(chunk_size);
            stream << std::string_view(&data[pos], chunk_size) << "\r\n";
        }

        return *this;
    }

    ClickHouseResponseGenerator & compress(ZSTD_EndDirective end_op = ZSTD_e_end)
    {
        std::unique_ptr<ZSTD_CStream, decltype(&ZSTD_freeCStream)> zstream{ZSTD_createCStream(), ZSTD_freeCStream};
        ZSTD_initCStream(zstream.get(), 1);

        auto input = stream.str();
        std::vector<char> output(ZSTD_compressBound(input.size()), '\0');
        size_t input_pos = 0;

        ZSTD_inBuffer in = {input.data(), input.size(), 0};
        ZSTD_outBuffer out = {output.data(), output.size(), 0};

        auto res = ZSTD_compressStream2(zstream.get(), &out, &in, end_op);
        if (res > 0 )
            throw std::runtime_error("insufficient buffer size");

        stream = std::stringstream{};
        stream.write(output.data(), out.pos);

        return *this;
    }

    std::vector<char> make_response(std::string_view headers = "")
    {
        std::string res = HTTP_HEADER + std::string(headers) + "\r\n" + stream.str();
        return std::vector<char>(res.begin(), res.end());
    }

    uint64_t expected_sum()
    {
        return sum;
    }

private:
    std::string chunk_separator_for_size(size_t size)
    {
        char hex_buffer[20];
        auto res = std::to_chars(hex_buffer, hex_buffer + sizeof(hex_buffer), size, 16);
        assert(res.ec == std::errc());
        return std::string(hex_buffer, res.ptr) + "\r\n";
    }

private:
    std::stringstream stream{};
    uint64_t sum{0};
    std::mt19937 rnd_gen{42};
};

} // anonymous namespace

uint64_t fetch_sum(SQLHSTMT stmt)
{
    auto query = fromUTF8<PTChar>("SELECT 1");
    ODBC_CALL_ON_STMT_THROW(stmt, SQLExecDirect(stmt, ptcharCast(query.data()), SQL_NTS));

    int32_t number{};
    SQLLEN number_indicator{};
    ODBC_CALL_ON_STMT_THROW(stmt, SQLBindCol(stmt, 1, SQL_C_LONG, &number, 0, &number_indicator));

    uint64_t total = 0;
    while (true) {
        SQLRETURN res = SQLFetch(stmt);
        if (res == SQL_NO_DATA)
            break;

        ODBC_CALL_ON_STMT_THROW(stmt, res);

        if (number_indicator != SQL_NULL_DATA)
            total += number;
    }

    return total;
}

/**
 * Verifies that the driver correctly processes 5KB of chunked transfer-encoded data when
 * the server maintains a persistent connection (Keep-Alive). This is most common positive
 * case, if it doesn not work - nothing works.
 */
TEST_F(NetworkingTest, PositiveCaseKeepAlive)
{
    ClickHouseResponseGenerator gen{};
    gen.generate(1024 * 5).chunk(1024).append_last_chunk();
    setResponse(KeepAlive::KeepAlive, gen.make_response());
    for (int i = 0; i < 3; ++i)
        ASSERT_EQ(fetch_sum(stmt), gen.expected_sum());
    EXPECT_EQ(server.connectionCount(), 1);
}

/**
 * Without an access token the driver authenticates with HTTP Basic. The URL in
 * the connection string has no user info, so the credentials are "default:".
 */
TEST_F(NetworkingTest, BasicAuthorizationIsSentWithoutAccessToken)
{
    ClickHouseResponseGenerator gen{};
    gen.generate(16).chunk(1024).append_last_chunk();
    setResponse(KeepAlive::KeepAlive, gen.make_response());
    ASSERT_EQ(fetch_sum(stmt), gen.expected_sum());
    const auto headers = server.lastRequestHeaders();
    // "default:" in Base64
    EXPECT_NE(headers.find("Authorization: Basic ZGVmYXVsdDo=\r\n"), std::string::npos) << headers;
    EXPECT_EQ(headers.find("Authorization: Bearer"), std::string::npos) << headers;
}

/**
 * With an access token every request carries it as a bearer credential in the
 * Authorization header, even when a password is also configured.
 */
TEST_F(NetworkingTest, AccessTokenIsSentAsBearerAuthorization)
{
    reconnect("PWD=secret;AccessToken=abc.def.ghi;");

    ClickHouseResponseGenerator gen{};
    gen.generate(16).chunk(1024).append_last_chunk();
    setResponse(KeepAlive::KeepAlive, gen.make_response());
    for (int i = 0; i < 3; ++i) {
        ASSERT_EQ(fetch_sum(stmt), gen.expected_sum());
        const auto headers = server.lastRequestHeaders();
        EXPECT_NE(headers.find("Authorization: Bearer abc.def.ghi\r\n"), std::string::npos) << headers;
        EXPECT_EQ(headers.find("Authorization: Basic"), std::string::npos) << headers;
    }
}

namespace {

// Builds a non-200 response carrying a ClickHouse exception code header and a plain-text body,
// the way the server reports errors detected before any result data is sent.
std::vector<char> makeErrorResponse(std::string_view status_line, std::string_view exception_code, std::string_view body,
    std::string_view extra_headers = {})
{
    std::string res = std::string(status_line) + "\r\n"
        "Connection: Keep-Alive\r\n"
        "Content-Type: text/plain; charset=UTF-8\r\n"
        + std::string(extra_headers) +
        "X-ClickHouse-Exception-Code: " + std::string(exception_code) + "\r\n"
        "Content-Length: " + std::to_string(body.size()) + "\r\n"
        "\r\n" + std::string(body);
    return std::vector<char>(res.begin(), res.end());
}

// Runs `expr`, expecting it to fail, and returns the diagnostics text it produced.
template <typename F>
std::string diagnosticsOf(F && expr)
{
    try {
        expr();
    } catch (const std::runtime_error & ex) {
        return ex.what();
    }
    ADD_FAILURE() << "expected the call to fail";
    return {};
}

} // anonymous namespace

/**
 * An authentication failure (e.g. an expired or invalid access token) is reported with
 * SQLSTATE 28000 "Invalid authorization specification", so that applications can detect it
 * without parsing the message text. The body is the one ClickHouse Cloud returns for an expired JWT.
 */
TEST_F(NetworkingTest, AuthenticationFailureIsReportedAs28000)
{
    reconnect("AccessToken=expired.jwt.token;");

    setResponse(KeepAlive::KeepAlive, makeErrorResponse(
        "HTTP/1.1 403 Forbidden", "516",
        "Code: 516. DB::Exception: JWT::https://idp.example.com/::aud::sub: "
        "Authentication failed: password is incorrect, or there is no user with such name. (AUTHENTICATION_FAILED)\n"));

    const auto diag = diagnosticsOf([&] { fetch_sum(stmt); });
    EXPECT_TRUE(diag.starts_with("1:[28000][1]HTTP status code: 403")) << diag;
    EXPECT_NE(diag.find("(AUTHENTICATION_FAILED)"), std::string::npos) << diag;
}

/**
 * Other server-side errors keep the generic SQLSTATE HY000.
 */
TEST_F(NetworkingTest, NonAuthenticationServerErrorIsReportedAsHY000)
{
    setResponse(KeepAlive::KeepAlive, makeErrorResponse(
        "HTTP/1.1 400 Bad Request", "62",
        "Code: 62. DB::Exception: Syntax error: failed at position 1. (SYNTAX_ERROR)\n"));

    const auto diag = diagnosticsOf([&] { fetch_sum(stmt); });
    EXPECT_TRUE(diag.starts_with("1:[HY000][1]HTTP status code: 400")) << diag;
}

TEST_F(NetworkingTest, RepeatedInsertsReuseChunkedConnection)
{
    const std::string response = HTTP_HEADER CRLF ZERO_CHUNK;
    setResponse(KeepAlive::KeepAlive, {response.begin(), response.end()});
    executeInserts();
    EXPECT_EQ(server.connectionCount(), 1);
}

TEST_F(NetworkingTest, RepeatedInsertsReuseContentLengthConnection)
{
    const std::string response = "HTTP/1.1 200 OK\r\nConnection: Keep-Alive\r\nContent-Length: 0\r\n\r\n";
    setResponse(KeepAlive::KeepAlive, {response.begin(), response.end()});
    executeInserts();
    EXPECT_EQ(server.connectionCount(), 1);
}

TEST_F(NetworkingTest, RepeatedInsertsReuseCompressedConnection)
{
    ClickHouseResponseGenerator gen{};
    gen.cut(0).compress().chunk(128).append_last_chunk();
    setResponse(KeepAlive::KeepAlive, gen.make_response(ZSTD_HEADER));
    executeInserts();
    EXPECT_EQ(server.connectionCount(), 1);
}

TEST_F(NetworkingTest, ClosingInsertCursorPreservesConnection)
{
    const std::string response = HTTP_HEADER CRLF ZERO_CHUNK;
    setResponse(KeepAlive::KeepAlive, {response.begin(), response.end()});
    executeInserts(true);
    EXPECT_EQ(server.connectionCount(), 1);
}

TEST_F(NetworkingTest, RepeatedInsertsReconnectWhenServerCloses)
{
    const std::string response = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
    setResponse(KeepAlive::Close, {response.begin(), response.end()});
    executeInserts();
    EXPECT_EQ(server.connectionCount(), 5);
}

TEST_F(NetworkingTest, ClosingUnreadCursorReconnects)
{
    ClickHouseResponseGenerator gen{};
    gen.generate(1024 * 512).chunk(1024).append_last_chunk();
    setResponse(KeepAlive::KeepAlive, gen.make_response());

    auto query = fromUTF8<PTChar>("SELECT 1");
    ODBC_CALL_ON_STMT_THROW(stmt, SQLExecDirect(stmt, ptcharCast(query.data()), SQL_NTS));
    ODBC_CALL_ON_STMT_THROW(stmt, SQLFreeStmt(stmt, SQL_CLOSE));
    ASSERT_EQ(fetch_sum(stmt), gen.expected_sum());
    EXPECT_EQ(server.connectionCount(), 2);
}

TEST_F(NetworkingTest, ClosingFullyReceivedCursorReusesConnection)
{
    // This entire response is received before the cursor is closed, so the connection
    // stays usable even though the application did not read all rows.
    ClickHouseResponseGenerator gen{};
    gen.generate(1024 * 5).chunk(1024).append_last_chunk();
    setResponse(KeepAlive::KeepAlive, gen.make_response());

    auto query = fromUTF8<PTChar>("SELECT 1");
    ODBC_CALL_ON_STMT_THROW(stmt, SQLExecDirect(stmt, ptcharCast(query.data()), SQL_NTS));
    ODBC_CALL_ON_STMT_THROW(stmt, SQLFreeStmt(stmt, SQL_CLOSE));
    ASSERT_EQ(fetch_sum(stmt), gen.expected_sum());
    EXPECT_EQ(server.connectionCount(), 1);
}

TEST_F(NetworkingTest, IncompleteResponseReconnects)
{
    const std::string incomplete_response = HTTP_HEADER CRLF "1\r\n";
    setResponse(KeepAlive::Close, {incomplete_response.begin(), incomplete_response.end()});

    auto query = fromUTF8<PTChar>("INSERT INTO test SELECT 1");
    ODBC_CALL_ON_STMT_THROW(stmt, SQLPrepare(stmt, ptcharCast(query.data()), SQL_NTS));
    EXPECT_THROW_MESSAGE(
        ODBC_CALL_ON_STMT_THROW(stmt, SQLExecute(stmt)),
        std::runtime_error, "1:[HY000][1]transfer closed with outstanding read data remaining");

    const std::string response = HTTP_HEADER CRLF ZERO_CHUNK;
    setResponse(KeepAlive::KeepAlive, {response.begin(), response.end()});
    ODBC_CALL_ON_STMT_THROW(stmt, SQLExecute(stmt));
    ODBC_CALL_ON_STMT_THROW(stmt, SQLExecute(stmt));
    EXPECT_EQ(server.connectionCount(), 2);
}

/**
 * Verifies that the library correctly processes 5KB of chunked transfer-encoded data when
 * the server closes the connection after the response. Less common but again normal
 * case that must always work.
 */
TEST_F(NetworkingTest, PositiveCaseClose)
{
    ClickHouseResponseGenerator gen{};
    gen.generate(1024 * 5).chunk(1024).append_last_chunk();
    setResponse(KeepAlive::Close, gen.make_response());
    ASSERT_EQ(fetch_sum(stmt), gen.expected_sum());
}

/**
 * Verifies that the library handles either successful processing of 5KB of chunked data
 * or gracefully catches a connection reset exception when the server abruptly drops
 * the connection without proper closure (RST instead of FIN is sent by the server).
 */
TEST_F(NetworkingTest, PositiveCaseDrop)
{
    // This produces an error on Windows, however this does not seem to be critical.
    // Either way, getting a correct sum or having an exception seem fine in this case
    ClickHouseResponseGenerator gen{};
    gen.generate(1024 * 5).chunk(1024).append_last_chunk();
    setResponse(KeepAlive::Drop, gen.make_response());
    int64_t sum = 0;
    try {
        sum = fetch_sum(stmt);
        ASSERT_EQ(sum, gen.expected_sum());
    } catch (const std::runtime_error & ex) {
       const std::string what = ex.what();
       ASSERT_TRUE(what.starts_with("1:[HY000][1]Recv failure: Connection")) << what;
    }
}

/**
 * Verifies that the library throws a "connection reset" exception when the server
 * drops the connection in the middle of an incomplete chunk (1024 bytes declared, only 384
 * bytes sent).
 */
TEST_F(NetworkingTest, ConnectionDropMidStream)
{
    ClickHouseResponseGenerator gen{};
    gen.generate(1024 * 5).chunk(1024).cut(1024 * 4 - 10);

    setResponse(KeepAlive::Drop, gen.make_response());
    EXPECT_THROW_RESET(fetch_sum(stmt));
}
/*
 * Verifies that the library throws a "connection reset" exception when the server
 * drops the connection after sending complete chunks but without the required zero-length
 * terminating chunk.
 */
TEST_F(NetworkingTest, ConnectionDropMissingZeroChunk)
{
    ClickHouseResponseGenerator gen{};
    gen.generate(1024 * 5).chunk(1024).cut(1024 * 4 - 10);
    setResponse(KeepAlive::Drop, gen.make_response());
    EXPECT_THROW_RESET(fetch_sum(stmt));
}

/**
 * Verifies that the library throws an "outstanding read data remaining" exception when
 * the server properly closes the connection mid-stream during an incomplete chunk.
 */
TEST_F(NetworkingTest, ConnectionCloseMidStream)
{
    ClickHouseResponseGenerator gen{};
    gen.generate(1024 * 5).chunk(1024).cut(1024 * 4 - 10);

    setResponse(KeepAlive::Close, gen.make_response());
    EXPECT_THROW_MESSAGE(fetch_sum(stmt), std::runtime_error, "1:[HY000][1]transfer closed with outstanding read data remaining");
}

/**
 * Verifies that the library throws an "outstanding read data remaining" exception when
 * the server properly closes the connection after complete chunks but without sending
 * the required zero-length terminating chunk.
 */
TEST_F(NetworkingTest, ConnectionCloseMissingZeroChunk)
{
    ClickHouseResponseGenerator gen{};
    gen.generate(1024 * 5).chunk(1024);

    setResponse(KeepAlive::Close, gen.make_response());
    EXPECT_THROW_MESSAGE(fetch_sum(stmt), std::runtime_error, "1:[HY000][1]transfer closed with outstanding read data remaining");
}

/**
 * Verifies that the library throws an exception when it receives data that violates chunked
 * transfer encoding format (raw data without proper chunk size headers).
 */
TEST_F(NetworkingTest, IncorrectEncoding)
{
    ClickHouseResponseGenerator gen{};
    gen.generate(1024 * 5).chunk(1024).generate(256);

    setResponse(KeepAlive::KeepAlive, gen.make_response());
    EXPECT_THROW_MESSAGE(
        fetch_sum(stmt),
        std::runtime_error,
        "1:[HY000][1]chunk hex-length char not a hex digit: 0xa");
}

/**
 * Verifies the library's handling of a ClickHouse server exception that arrives in a separate
 * chunk.
 */
TEST_F(NetworkingTest, ClickHouseExceptionAligned)
{
    ClickHouseResponseGenerator gen{};
    gen.generate(1024 * 5).chunk(1024).append(CH_EXCEPTION_CHUNK);

    setResponse(KeepAlive::Close, gen.make_response());
    EXPECT_THROW_MESSAGE(
        fetch_sum(stmt),
        std::runtime_error,
        "1:[HY000][1]ClickHouse exception: Code: 395. DB::Exception: "
        "ClickHouse Exception. (CLICKHOUSE_EXCEPTION) (version 25.5.8.1)");
}

/**
 * Verifies the library's handling of a ClickHouse server exception that arrives in a chunk
 * that also contain some data.
 */
TEST_F(NetworkingTest, ClickHouseExceptionUnaligned)
{
    ClickHouseResponseGenerator gen{};
    gen.generate(1024 * 5).append(CH_EXCEPTION_TEXT).chunk(1024);

    setResponse(KeepAlive::Close, gen.make_response());
    EXPECT_THROW_MESSAGE(
        fetch_sum(stmt),
        std::runtime_error,
        "1:[HY000][1]ClickHouse exception: Code: 395. DB::Exception: "
        "ClickHouse Exception. (CLICKHOUSE_EXCEPTION) (version 25.5.8.1)");
}

TEST_F(NetworkingTest, PositiveCaseKeepAliveCompressed)
{
    ClickHouseResponseGenerator gen{};
    gen.generate(1024 * 512).compress().chunk(128).append_last_chunk();
    setResponse(KeepAlive::KeepAlive, gen.make_response(ZSTD_HEADER));
    for (int i = 0; i < 3; ++i)
        ASSERT_EQ(fetch_sum(stmt), gen.expected_sum());
    EXPECT_EQ(server.connectionCount(), 1);
}

TEST_F(NetworkingTest, ClickHouseExceptionCompressed)
{
    ClickHouseResponseGenerator gen{};

    // NOTE: it only works with ZSTD_e_flush
    gen.generate(1024 * 512).append(CH_EXCEPTION_TEXT).compress(ZSTD_e_flush).chunk(128);

    setResponse(KeepAlive::Close, gen.make_response(ZSTD_HEADER));
    EXPECT_THROW_MESSAGE(
        fetch_sum(stmt),
        std::runtime_error,
        "1:[HY000][1]ClickHouse exception: Code: 395. DB::Exception: "
        "ClickHouse Exception. (CLICKHOUSE_EXCEPTION) (version 25.5.8.1)");
}

TEST_F(NetworkingTest, InterruptedZstdStream)
{
    ClickHouseResponseGenerator gen{};
    gen.generate(1024 * 512).compress();
    auto out_size = gen.make_response().size();
    gen.cut(out_size - 512).chunk(256).append_last_chunk();

    setResponse(KeepAlive::KeepAlive, gen.make_response(ZSTD_HEADER));
    EXPECT_THROW_MESSAGE(
        fetch_sum(stmt),
        std::runtime_error,
        "1:[HY000][1]Failed to decompress the data: "
        "Incomplete data, frame was truncated or connection closed prematurely");
}

namespace {

std::string taggedException(const std::string & tag, const std::string & message)
{
    return "\r\n__exception__\r\n" + tag + "\r\n" + message + std::to_string(message.size()) + " " + tag + "\r\n__exception__\r\n";
}

const std::string TAGGED_MESSAGE
    = "Code: 395. DB::Exception: Tagged. (FUNCTION_THROW_IF_VALUE_IS_NON_ZERO) (version 26.9.7.9)\n";

} // anonymous namespace

/**
 * Verifies the handling of a ClickHouse mid-stream exception in the format with an exception tag
 * (X-ClickHouse-Exception-Tag).
 */
TEST_F(NetworkingTest, ClickHouseExceptionTagged)
{
    ClickHouseResponseGenerator gen{};
    gen.generate(1024 * 512).append(taggedException("abcdefgh", TAGGED_MESSAGE)).chunk(1000);
    setResponse(KeepAlive::Close, gen.make_response("X-ClickHouse-Exception-Tag: abcdefgh\r\n"));
    EXPECT_THROW_MESSAGE(fetch_sum(stmt), std::runtime_error,
        ("1:[HY000][1]ClickHouse exception: " + TAGGED_MESSAGE).c_str());
}

TEST_F(NetworkingTest, ClickHouseExceptionTaggedCompressed)
{
    ClickHouseResponseGenerator gen{};
    gen.generate(1024 * 1024 * 4).append(taggedException("abcdefgh", TAGGED_MESSAGE)).compress(ZSTD_e_flush).chunk(4096);
    setResponse(KeepAlive::Close, gen.make_response(ZSTD_HEADER "X-ClickHouse-Exception-Tag: abcdefgh\r\n"));
    EXPECT_THROW_MESSAGE(fetch_sum(stmt), std::runtime_error,
        ("1:[HY000][1]ClickHouse exception: " + TAGGED_MESSAGE).c_str());
}

/**
 * The server resets the connection (RST) right after the exception. On Linux the data received
 * before the reset is still delivered, so the ClickHouse exception must be reported. Other systems
 * (e.g. Windows) may discard unread data when a reset arrives, so a reset error is acceptable there.
 */
TEST_F(NetworkingTest, ClickHouseExceptionTaggedDrop)
{
    ClickHouseResponseGenerator gen{};
    gen.generate(1024 * 64).append(taggedException("abcdefgh", TAGGED_MESSAGE)).chunk(1000);
    setResponse(KeepAlive::Drop, gen.make_response("X-ClickHouse-Exception-Tag: abcdefgh\r\n"));
    try {
        fetch_sum(stmt);
        FAIL() << "expected an exception";
    } catch (const std::runtime_error & ex) {
        const std::string what = ex.what();
#if defined(__linux__)
        EXPECT_EQ(what, "1:[HY000][1]ClickHouse exception: " + TAGGED_MESSAGE);
#else
        EXPECT_TRUE(what == "1:[HY000][1]ClickHouse exception: " + TAGGED_MESSAGE
            || what.starts_with("1:[HY000][1]Recv failure: Connection")) << what;
#endif
    }
}

TEST_F(NetworkingTest, LargeResponseKeepAlive)
{
    ClickHouseResponseGenerator gen{};
    gen.generate(1024 * 1024 * 4).chunk(65536).append_last_chunk();
    setResponse(KeepAlive::KeepAlive, gen.make_response());
    for (int i = 0; i < 2; ++i)
        ASSERT_EQ(fetch_sum(stmt), gen.expected_sum());
    EXPECT_EQ(server.connectionCount(), 1);
}

/**
 * A compressed response framed with Content-Length instead of the chunked encoding.
 */
TEST_F(NetworkingTest, ContentLengthCompressedResponse)
{
    ClickHouseResponseGenerator gen{};
    gen.generate(1024 * 64).compress();
    const auto with_headers = gen.make_response();
    const std::string body = std::string(with_headers.begin(), with_headers.end()).substr(std::string(HTTP_HEADER CRLF).size());
    const std::string response = "HTTP/1.1 200 OK\r\nConnection: Keep-Alive\r\n" ZSTD_HEADER
        "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    setResponse(KeepAlive::KeepAlive, {response.begin(), response.end()});
    ASSERT_EQ(fetch_sum(stmt), gen.expected_sum());
    ASSERT_EQ(fetch_sum(stmt), gen.expected_sum());
    EXPECT_EQ(server.connectionCount(), 1);
}

TEST_F(NetworkingTest, ErrorStatusWithBody)
{
    const std::string body = "Code: 60. DB::Exception: Unknown table. (UNKNOWN_TABLE)\n";
    const std::string response = "HTTP/1.1 404 Not Found\r\nX-ClickHouse-Exception-Code: 60\r\nContent-Length: "
        + std::to_string(body.size()) + "\r\n\r\n" + body;
    setResponse(KeepAlive::KeepAlive, {response.begin(), response.end()});
    const auto expected = "1:[HY000][1]HTTP status code: 404\nReceived error:\n" + body + "\n";
    EXPECT_THROW_MESSAGE(fetch_sum(stmt), std::runtime_error, expected.c_str());
    EXPECT_THROW_MESSAGE(fetch_sum(stmt), std::runtime_error, expected.c_str());
    EXPECT_EQ(server.connectionCount(), 1);
}

TEST_F(NetworkingTest, RedirectLimit)
{
    const std::string response = "HTTP/1.1 307 Temporary Redirect\r\nLocation: /elsewhere?x=1\r\nContent-Length: 0\r\n\r\n";
    setResponse(KeepAlive::KeepAlive, {response.begin(), response.end()});
    EXPECT_THROW_MESSAGE(fetch_sum(stmt), std::runtime_error,
        "1:[HY000][1]Redirect count exceeded\nRedirect limit: 10\n");
}

TEST_F(NetworkingTest, RedirectWithoutLocation)
{
    const std::string response = "HTTP/1.1 307 Temporary Redirect\r\nContent-Length: 0\r\n\r\n";
    setResponse(KeepAlive::KeepAlive, {response.begin(), response.end()});
    EXPECT_THROW_MESSAGE(fetch_sum(stmt), std::runtime_error,
        "1:[HY000][1]HTTP status code: 307, but no Location header in the response");
}

/**
 * Redirects to another scheme are rejected, so that e.g. https -> http cannot expose the credentials.
 * (The test server speaks plain HTTP only, so http -> https is tested; it is the same check.)
 */
TEST_F(NetworkingTest, RedirectSchemeChangeRejected)
{
    const auto target = "https://127.0.0.1:" + std::to_string(server.port()) + "/x";
    const std::string response = "HTTP/1.1 307 Temporary Redirect\r\nLocation: " + target + "\r\nContent-Length: 0\r\n\r\n";
    setResponse(KeepAlive::KeepAlive, {response.begin(), response.end()});
    EXPECT_THROW_MESSAGE(fetch_sum(stmt), std::runtime_error,
        ("1:[HY000][1]Redirect to a different scheme is not allowed: " + target).c_str());
}

/**
 * SQLGetInfo(SQL_DBMS_VER) gives the ODBC form and then the whole server version, also when the version is longer
 * than the buffer that the driver reads it with.
 */
TEST_F(NetworkingTest, DbmsVersionKeepsALongServerVersion)
{
    const std::string server_version = "26.11.7." + std::string(300, 'a');

    // ODBCDriver2: the two header rows (the column names and the types) of one column, then one row.
    std::string body;
    const auto append_uint32 = [&](uint32_t value) {
        char bytes[4] = {};
        memcpy(bytes, &value, sizeof(bytes));
        body.append(bytes, sizeof(bytes));
    };
    const auto append_string = [&](const std::string & value) {
        append_uint32(static_cast<uint32_t>(value.size()));
        body += value;
    };
    append_uint32(2);
    append_uint32(2);
    append_string("name");
    append_string("version()");
    append_uint32(2);
    append_string("type");
    append_string("String");
    append_string(server_version);

    char chunk_size[20] = {};
    const auto chunk_size_end = std::to_chars(chunk_size, chunk_size + sizeof(chunk_size), body.size(), 16).ptr;
    const std::string response = HTTP_HEADER CRLF + std::string(chunk_size, chunk_size_end) + CRLF + body + CRLF ZERO_CHUNK;
    setResponse(KeepAlive::KeepAlive, {response.begin(), response.end()});

    std::basic_string<PTChar> dbms_version(1024, '\0');
    SQLSMALLINT dbms_version_len = 0;
    ASSERT_EQ(SQLGetInfo(
        dbc,
        SQL_DBMS_VER,
        dbms_version.data(),
        static_cast<SQLSMALLINT>(dbms_version.size() * sizeof(PTChar)),
        &dbms_version_len), SQL_SUCCESS);
    dbms_version.resize(dbms_version_len / sizeof(PTChar));
    EXPECT_EQ(dbms_version, fromUTF8<PTChar>("26.11.0007 " + server_version));
}

/**
 * A server or a proxy can copy the Authorization header of the request into its error response.
 * The diagnostics show "******" instead of the credential: the Basic credentials, an AccessToken,
 * also in an exception in the middle of a result.
 */
TEST_F(NetworkingTest, CredentialInAnErrorResponseIsMasked)
{
    // "default:" in Base64
    setResponse(KeepAlive::KeepAlive, makeErrorResponse("HTTP/1.1 400 Bad Request", "62",
        "Bad request. Authorization: Basic ZGVmYXVsdDo=, again: ZGVmYXVsdDo=\n"));
    EXPECT_EQ(diagnosticsOf([&] { fetch_sum(stmt); }),
        "1:[HY000][1]HTTP status code: 400\nReceived error:\nBad request. Authorization: Basic ******, again: ******\n\n");

    reconnect("AccessToken=abc.def.ghi;");
    setResponse(KeepAlive::KeepAlive, makeErrorResponse("HTTP/1.1 400 Bad Request", "62",
        "Bad request. Authorization: Bearer abc.def.ghi\n"));
    EXPECT_EQ(diagnosticsOf([&] { fetch_sum(stmt); }),
        "1:[HY000][1]HTTP status code: 400\nReceived error:\nBad request. Authorization: Bearer ******\n\n");

    const std::string message = "Code: 395. DB::Exception: Authorization: Bearer abc.def.ghi. (FUNCTION_THROW_IF_VALUE_IS_NON_ZERO)\n";
    ClickHouseResponseGenerator gen{};
    gen.generate(1024).append(taggedException("abcdefgh", message)).chunk(1000);
    setResponse(KeepAlive::Close, gen.make_response("X-ClickHouse-Exception-Tag: abcdefgh\r\n"));
    EXPECT_EQ(diagnosticsOf([&] { fetch_sum(stmt); }),
        "1:[HY000][1]ClickHouse exception: Code: 395. DB::Exception: Authorization: Bearer ******. (FUNCTION_THROW_IF_VALUE_IS_NON_ZERO)\n");
}

namespace {

std::string base64Url(const std::string & data)
{
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    std::uint32_t buffer = 0;
    int bits = 0;
    for (const unsigned char ch : data) {
        buffer = (buffer << 8) | ch;
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            out += alphabet[(buffer >> bits) & 0x3F];
        }
    }
    if (bits > 0)
        out += alphabet[(buffer << (6 - bits)) & 0x3F];
    return out;
}

std::int64_t secondsSinceEpoch()
{
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// An unsigned JWT with an `exp` claim `expires_in` seconds from now. `id` tells the tokens apart.
// The driver reads the `exp` claim of the ClickHouse JWT (JwtIsRenewedBeforeItExpires), but not of
// the access token (AccessTokenIsNotDecoded). The other tests use opaque tokens without a claim.
std::string makeJwt(const std::string & id, std::int64_t expires_in)
{
    return base64Url(R"({"alg":"RS256","typ":"JWT"})") + "."
        + base64Url(R"({"sub":")" + id + R"(","exp":)" + std::to_string(secondsSinceEpoch() + expires_in) + "}")
        + ".c2lnbmF0dXJl";
}

std::vector<char> makeJsonResponse(std::string_view status_line, std::string_view json)
{
    std::string res = std::string(status_line) + "\r\n"
        "Connection: close\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: " + std::to_string(json.size()) + "\r\n"
        "\r\n" + std::string(json);
    return std::vector<char>(res.begin(), res.end());
}

std::vector<char> makeTokenExchangeResponse(const std::string & jwt)
{
    return makeJsonResponse("HTTP/1.1 200 OK", R"({"token":")" + jwt + R"("})");
}

// The server rejects the JWT before it starts a query, so the response has no X-ClickHouse-Query-Id header.
std::vector<char> makeExpiredJwtResponse()
{
    return makeErrorResponse(
        "HTTP/1.1 403 Forbidden", "516",
        "Code: 516. DB::Exception: JWT::https://idp.example.com/::aud::sub: "
        "Authentication failed: password is incorrect, or there is no user with such name. (AUTHENTICATION_FAILED)\n");
}

bool hasHeader(const TcpServer::Request & request, const std::string & header)
{
    return request.headers.find("\r\n" + header + "\r\n") != std::string::npos;
}

#if !defined(_WIN32)

// An https server on 127.0.0.1, for a token exchange endpoint that only CALocation makes trusted. It
// has a self-signed certificate for 127.0.0.1, made in memory, which no default store has. Like
// TcpServer, it records the requests, and answers each with the next queued response. It serves one
// request per connection: the responses of makeJsonResponse() have "Connection: close".
class TlsServer
{
public:
    TlsServer()
        : io_context{1}, context{asio::ssl::context::tls_server}, acceptor{io_context, tcp::endpoint{ip::address_v4::loopback(), 0}}
    {
        std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "P-256"), &EVP_PKEY_free);
        std::unique_ptr<X509, decltype(&X509_free)> certificate(X509_new(), &X509_free);
        if (!key || !certificate)
            throw std::runtime_error("TlsServer: could not make the key and the certificate");

        X509 * cert = certificate.get();
        X509_NAME * name = X509_get_subject_name(cert);
        if (!X509_set_version(cert, X509_VERSION_3) || !ASN1_INTEGER_set(X509_get_serialNumber(cert), 1)
            || !X509_gmtime_adj(X509_getm_notBefore(cert), -60) || !X509_gmtime_adj(X509_getm_notAfter(cert), 60 * 60)
            || !X509_set_pubkey(cert, key.get())
            || !X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char *>("127.0.0.1"), -1, -1, 0)
            || !X509_set_issuer_name(cert, name))
            throw std::runtime_error("TlsServer: could not fill in the certificate");

        X509V3_CTX extension_context;
        X509V3_set_ctx_nodb(&extension_context);
        X509V3_set_ctx(&extension_context, cert, cert, nullptr, nullptr, 0);
        std::unique_ptr<X509_EXTENSION, decltype(&X509_EXTENSION_free)> alt_name(
            X509V3_EXT_nconf_nid(nullptr, &extension_context, NID_subject_alt_name, "IP:127.0.0.1"), &X509_EXTENSION_free);
        if (!alt_name || !X509_add_ext(cert, alt_name.get(), -1) || X509_sign(cert, key.get(), EVP_sha256()) <= 0)
            throw std::runtime_error("TlsServer: could not sign the certificate");

        if (SSL_CTX_use_certificate(context.native_handle(), cert) != 1
            || SSL_CTX_use_PrivateKey(context.native_handle(), key.get()) != 1)
            throw std::runtime_error("TlsServer: could not use the certificate");

        std::unique_ptr<BIO, decltype(&BIO_free)> pem(BIO_new(BIO_s_mem()), &BIO_free);
        char * pem_data = nullptr;
        if (!pem || PEM_write_bio_X509(pem.get(), cert) != 1)
            throw std::runtime_error("TlsServer: could not write the certificate");
        const long pem_size = BIO_get_mem_data(pem.get(), &pem_data);
        certificate_pem.assign(pem_data, pem_size);

        thread = std::thread{[this] {
            asio::co_spawn(io_context, listen(), asio::detached);
            io_context.run();
        }};
    }

    TlsServer(const TlsServer &) = delete;
    TlsServer & operator=(const TlsServer &) = delete;

    ~TlsServer() {
        io_context.stop();
        if (thread.joinable())
            thread.join();
    }

    // The certificate of the server in PEM, for CALocation.
    const std::string & certificatePem() const {
        return certificate_pem;
    }

    void pushResponse(std::vector<char> response) {
        std::lock_guard lock(mutex);
        queued_responses.push_back(std::move(response));
    }

    std::vector<TcpServer::Request> requests() const {
        std::lock_guard lock(mutex);
        return received_requests;
    }

    ip::port_type port() const {
        return acceptor.local_endpoint().port();
    }

private:
    asio::awaitable<void> listen() {
        for (;;) {
            auto [accept_error, socket] = co_await acceptor.async_accept(asio::as_tuple);
            if (accept_error)
                co_return;

            // A client that does not trust the certificate ends the handshake.
            asio::ssl::stream<tcp::socket> stream(std::move(socket), context);
            auto [handshake_error] = co_await stream.async_handshake(asio::ssl::stream_base::server, asio::as_tuple);
            if (handshake_error)
                continue;

            asio::streambuf buffer;
            auto [read_error, header_size] = co_await asio::async_read_until(stream, buffer, "\r\n\r\n", asio::as_tuple);
            if (read_error)
                continue;

            std::istream in(&buffer);
            std::string headers(header_size, '\0');
            in.read(headers.data(), headers.size());

            std::size_t content_length = 0;
            static const std::string content_length_header = "\r\nContent-Length: ";
            if (const auto pos = headers.find(content_length_header); pos != std::string::npos)
                content_length = std::stoul(headers.substr(pos + content_length_header.size()));
            if (buffer.size() < content_length) {
                auto [body_error, ignored] = co_await asio::async_read(
                    stream, buffer, asio::transfer_exactly(content_length - buffer.size()), asio::as_tuple);
                if (body_error)
                    continue;
            }
            std::string body(content_length, '\0');
            in.read(body.data(), body.size());

            std::vector<char> response;
            {
                std::lock_guard lock(mutex);
                received_requests.push_back({std::move(headers), std::move(body)});
                if (!queued_responses.empty()) {
                    response = std::move(queued_responses.front());
                    queued_responses.pop_front();
                }
            }

            co_await asio::async_write(stream, asio::buffer(response), asio::as_tuple);
            co_await stream.async_shutdown(asio::as_tuple);
        }
    }

    asio::io_context io_context;
    asio::ssl::context context;
    tcp::acceptor acceptor;
    std::string certificate_pem;

    mutable std::mutex mutex;
    std::deque<std::vector<char>> queued_responses;
    std::vector<TcpServer::Request> received_requests;
    std::thread thread;
};

#endif // !defined(_WIN32)

} // anonymous namespace

/**
 * OAuth: the driver exchanges the OAuth access token for a ClickHouse JWT at the token exchange
 * endpoint. The test server `token_exchange` plays this endpoint, `server` plays ClickHouse.
 */
class NetworkingOAuthTest : public NetworkingTest
{
protected:
    void SetUp() override {
        NetworkingTest::SetUp();
        data.generate(16).chunk(1024).append_last_chunk();
        setResponse(KeepAlive::KeepAlive, data.make_response());
    }

    // Reconnects with OAuth and the given tokens (e.g. "OAuthAccessToken=a;").
    void connectWithOAuth(const std::string & tokens, const std::string & url_query = "") {
        reconnect(tokens
            + "OAuthTokenExchangeUrl=http://127.0.0.1:" + std::to_string(token_exchange.port()) + "/.api/auth/tokenExchange;", url_query);
    }

    ClickHouseResponseGenerator data{};
    TcpServer token_exchange{0};
};

TEST_F(NetworkingOAuthTest, AccessTokenIsExchangedForAJwt)
{
    const std::string jwt = "jwt-1";
    token_exchange.pushResponse(makeTokenExchangeResponse(jwt));
    connectWithOAuth("OAuthAccessToken=access-1;PWD=secret;");

    for (int i = 0; i < 3; ++i) {
        ASSERT_EQ(fetch_sum(stmt), data.expected_sum());
        EXPECT_TRUE(hasHeader(server.requests().back(), "Authorization: Bearer " + jwt)) << server.requests().back().headers;
    }

    // The JWT has no `exp` claim, so the driver uses it until the server rejects it: it exchanges the
    // access token once only.
    const auto exchanges = token_exchange.requests();
    ASSERT_EQ(exchanges.size(), 1);
    EXPECT_TRUE(exchanges[0].headers.starts_with("POST /.api/auth/tokenExchange HTTP/1.1\r\n")) << exchanges[0].headers;
    EXPECT_TRUE(hasHeader(exchanges[0], "Authorization: Bearer access-1")) << exchanges[0].headers;
    EXPECT_TRUE(hasHeader(exchanges[0], "Content-Type: application/json; charset=utf-8")) << exchanges[0].headers;
    EXPECT_EQ(exchanges[0].body, R"({"hostname": "127.0.0.1"})");

    // Without Accept-Encoding, the endpoint can choose any encoding (RFC 9110, section 12.5.3),
    // e.g. gzip, which the driver cannot read.
    EXPECT_TRUE(hasHeader(exchanges[0], "Accept-Encoding: identity")) << exchanges[0].headers;
}

/**
 * The access token is opaque to the driver (RFC 6749, section 1.4): its `exp` claim has passed,
 * but the driver does not read it. It uses the access token until the token exchange endpoint
 * rejects it.
 */
TEST_F(NetworkingOAuthTest, AccessTokenIsNotDecoded)
{
    const auto access_token = makeJwt("access-1", -60);
    token_exchange.pushResponse(makeTokenExchangeResponse("jwt-1"));
    connectWithOAuth("OAuthAccessToken=" + access_token + ";");

    for (int i = 0; i < 3; ++i) {
        ASSERT_EQ(fetch_sum(stmt), data.expected_sum());
        EXPECT_TRUE(hasHeader(server.requests().back(), "Authorization: Bearer jwt-1")) << server.requests().back().headers;
    }

    const auto exchanges = token_exchange.requests();
    ASSERT_EQ(exchanges.size(), 1);
    EXPECT_TRUE(hasHeader(exchanges[0], "Authorization: Bearer " + access_token)) << exchanges[0].headers;
}

/**
 * The driver reads the `exp` claim of the ClickHouse JWT, and gets a new JWT before a request when
 * the JWT expires in less than 30 seconds. So no request goes to the server with an expired JWT,
 * also no INSERT, which the driver does not send again after a rejected JWT. A JWT whose `exp` is
 * further away is used again. A new JWT is used for the request that it was exchanged for, also if
 * it expires soon.
 */
TEST_F(NetworkingOAuthTest, JwtIsRenewedBeforeItExpires)
{
    const std::vector<std::string> jwts = {
        makeJwt("jwt-1", -60), // has expired
        makeJwt("jwt-2", 10),  // expires in less than 30 seconds
        makeJwt("jwt-3", 3600),
    };
    for (const auto & jwt : jwts)
        token_exchange.pushResponse(makeTokenExchangeResponse(jwt));
    connectWithOAuth("OAuthAccessToken=access-1;");

    ASSERT_EQ(fetch_sum(stmt), data.expected_sum());
    auto query = fromUTF8<PTChar>("INSERT INTO src VALUES (1), (2), (3)");
    ODBC_CALL_ON_STMT_THROW(stmt, SQLExecDirect(stmt, ptcharCast(query.data()), SQL_NTS));
    ODBC_CALL_ON_STMT_THROW(stmt, SQLFreeStmt(stmt, SQL_CLOSE));
    ASSERT_EQ(fetch_sum(stmt), data.expected_sum());
    ASSERT_EQ(fetch_sum(stmt), data.expected_sum());

    const auto requests = server.requests();
    ASSERT_EQ(requests.size(), 4);
    EXPECT_TRUE(hasHeader(requests[0], "Authorization: Bearer " + jwts[0])) << requests[0].headers;
    EXPECT_TRUE(hasHeader(requests[1], "Authorization: Bearer " + jwts[1])) << requests[1].headers;
    EXPECT_NE(requests[1].body.find("INSERT INTO src"), std::string::npos) << requests[1].body;
    EXPECT_TRUE(hasHeader(requests[2], "Authorization: Bearer " + jwts[2])) << requests[2].headers;
    EXPECT_TRUE(hasHeader(requests[3], "Authorization: Bearer " + jwts[2])) << requests[3].headers;

    const auto exchanges = token_exchange.requests();
    ASSERT_EQ(exchanges.size(), 3);
    for (const auto & exchange : exchanges)
        EXPECT_TRUE(hasHeader(exchange, "Authorization: Bearer access-1")) << exchange.headers;
}

/**
 * The server rejects the JWT (e.g. because it has expired): the driver gets a new JWT and sends
 * the same read again.
 */
TEST_F(NetworkingOAuthTest, JwtIsRenewedWhenTheServerRejectsIt)
{
    const std::string jwt_1 = "jwt-1";
    const std::string jwt_2 = "jwt-2";
    token_exchange.pushResponse(makeTokenExchangeResponse(jwt_1));
    token_exchange.pushResponse(makeTokenExchangeResponse(jwt_2));
    server.pushResponse(makeExpiredJwtResponse());
    connectWithOAuth("OAuthAccessToken=access-1;");

    ASSERT_EQ(fetch_sum(stmt), data.expected_sum());

    const auto requests = server.requests();
    ASSERT_EQ(requests.size(), 2);
    EXPECT_TRUE(hasHeader(requests[0], "Authorization: Bearer " + jwt_1)) << requests[0].headers;
    EXPECT_TRUE(hasHeader(requests[1], "Authorization: Bearer " + jwt_2)) << requests[1].headers;
    EXPECT_EQ(requests[1].body, requests[0].body);
    EXPECT_EQ(requests[1].headers.substr(0, requests[1].headers.find("\r\n")), requests[0].headers.substr(0, requests[0].headers.find("\r\n")));

    const auto exchanges = token_exchange.requests();
    ASSERT_EQ(exchanges.size(), 2);
    EXPECT_TRUE(hasHeader(exchanges[1], "Authorization: Bearer access-1")) << exchanges[1].headers;
}

TEST_F(NetworkingOAuthTest, RejectedJwtIsRenewedOnlyOnce)
{
    token_exchange.pushResponse(makeTokenExchangeResponse("jwt-1"));
    token_exchange.pushResponse(makeTokenExchangeResponse("jwt-2"));
    setResponse(KeepAlive::KeepAlive, makeExpiredJwtResponse());
    connectWithOAuth("OAuthAccessToken=access-1;");

    const auto diag = diagnosticsOf([&] { fetch_sum(stmt); });
    EXPECT_TRUE(diag.starts_with("1:[28000][1]HTTP status code: 403")) << diag;
    EXPECT_EQ(server.requests().size(), 2);
    EXPECT_EQ(token_exchange.requests().size(), 2);
}

/**
 * The server rejects the new JWT too. The driver does not send the read a third time, and it
 * forgets the second JWT as well: the next statement gets a new one.
 */
TEST_F(NetworkingOAuthTest, JwtThatIsRejectedAgainIsForgotten)
{
    token_exchange.pushResponse(makeTokenExchangeResponse("jwt-1"));
    token_exchange.pushResponse(makeTokenExchangeResponse("jwt-2"));
    token_exchange.pushResponse(makeTokenExchangeResponse("jwt-3"));
    server.pushResponse(makeExpiredJwtResponse());
    server.pushResponse(makeExpiredJwtResponse());
    connectWithOAuth("OAuthAccessToken=access-1;");

    const auto diag = diagnosticsOf([&] { fetch_sum(stmt); });
    EXPECT_TRUE(diag.starts_with("1:[28000][1]HTTP status code: 403")) << diag;
    EXPECT_EQ(server.requests().size(), 2);
    EXPECT_EQ(token_exchange.requests().size(), 2);

    ASSERT_EQ(fetch_sum(stmt), data.expected_sum());
    const auto requests = server.requests();
    ASSERT_EQ(requests.size(), 3);
    EXPECT_TRUE(hasHeader(requests[0], "Authorization: Bearer jwt-1")) << requests[0].headers;
    EXPECT_TRUE(hasHeader(requests[1], "Authorization: Bearer jwt-2")) << requests[1].headers;
    EXPECT_TRUE(hasHeader(requests[2], "Authorization: Bearer jwt-3")) << requests[2].headers;
    EXPECT_EQ(token_exchange.requests().size(), 3);
}

/**
 * A proxy in front of the server can reject the JWT with HTTP status 401 or 403, without the
 * X-ClickHouse-Exception-Code header. The driver forgets the JWT, so that the next statement gets a
 * new one. It does not send the request again: without an exception code of the server, it does
 * not know if the query started.
 */
TEST_F(NetworkingOAuthTest, JwtRejectedWithoutAnExceptionCodeIsForgotten)
{
    for (const std::string status : {"401 Unauthorized", "403 Forbidden"}) {
        SCOPED_TRACE(status);
        token_exchange.pushResponse(makeTokenExchangeResponse("jwt-1"));
        token_exchange.pushResponse(makeTokenExchangeResponse("jwt-2"));
        const std::string body = "Unauthorized\n";
        const std::string response = "HTTP/1.1 " + status + "\r\n"
            "Connection: Keep-Alive\r\n"
            "Content-Type: text/plain\r\n"
            "Content-Length: " + std::to_string(body.size()) + "\r\n"
            "\r\n" + body;
        server.pushResponse({response.begin(), response.end()});
        const auto exchanges_before = token_exchange.requests().size();
        connectWithOAuth("OAuthAccessToken=access-1;");
        const auto requests_before = server.requests().size();

        const auto diag = diagnosticsOf([&] { fetch_sum(stmt); });
        EXPECT_TRUE(diag.starts_with("1:[HY000][1]HTTP status code: " + status.substr(0, 3))) << diag;
        EXPECT_EQ(server.requests().size(), requests_before + 1);
        EXPECT_EQ(token_exchange.requests().size(), exchanges_before + 1);

        ASSERT_EQ(fetch_sum(stmt), data.expected_sum());
        EXPECT_TRUE(hasHeader(server.requests().back(), "Authorization: Bearer jwt-2")) << server.requests().back().headers;
        EXPECT_EQ(token_exchange.requests().size(), exchanges_before + 2);
    }
}

/**
 * Other server errors are not retried, and keep the JWT.
 */
TEST_F(NetworkingOAuthTest, OtherServerErrorsAreNotRetried)
{
    const std::string jwt = "jwt-1";
    token_exchange.pushResponse(makeTokenExchangeResponse(jwt));
    server.pushResponse(makeErrorResponse(
        "HTTP/1.1 400 Bad Request", "62",
        "Code: 62. DB::Exception: Syntax error: failed at position 1. (SYNTAX_ERROR)\n"));
    connectWithOAuth("OAuthAccessToken=access-1;");

    const auto diag = diagnosticsOf([&] { fetch_sum(stmt); });
    EXPECT_TRUE(diag.starts_with("1:[HY000][1]HTTP status code: 400")) << diag;
    EXPECT_EQ(server.requests().size(), 1);

    ASSERT_EQ(fetch_sum(stmt), data.expected_sum());
    EXPECT_TRUE(hasHeader(server.requests().back(), "Authorization: Bearer " + jwt)) << server.requests().back().headers;
    EXPECT_EQ(token_exchange.requests().size(), 1);
}

/**
 * A query can fail with an authentication error after it has written data: here, an INSERT whose
 * materialized view writes to a remote server with a wrong password. The server accepted the JWT
 * and started the query, so the response has the X-ClickHouse-Query-Id header. The driver does
 * not send the INSERT again, because that would write the rows twice, and it keeps the JWT.
 * The response is the one that ClickHouse 26.11 sends in this case, after it wrote the rows to the
 * source table.
 */
TEST_F(NetworkingOAuthTest, AuthenticationFailureAfterTheQueryStartedIsNotRetried)
{
    const std::string jwt = "jwt-1";
    token_exchange.pushResponse(makeTokenExchangeResponse(jwt));
    token_exchange.pushResponse(makeTokenExchangeResponse("jwt-2"));
    server.pushResponse(makeErrorResponse(
        "HTTP/1.1 403 Forbidden", "516",
        "Code: 516. DB::Exception: Received from 127.0.0.1:9000. DB::Exception: default: "
        "Authentication failed: password is incorrect, or there is no user with such name. (AUTHENTICATION_FAILED)\n",
        "X-ClickHouse-Query-Id: 0c790928-f03b-45cd-a3aa-17a7feb0011c\r\n"));
    connectWithOAuth("OAuthAccessToken=access-1;");

    auto query = fromUTF8<PTChar>("INSERT INTO src VALUES (1), (2), (3)");
    const auto diag = diagnosticsOf([&] {
        ODBC_CALL_ON_STMT_THROW(stmt, SQLExecDirect(stmt, ptcharCast(query.data()), SQL_NTS));
    });
    EXPECT_TRUE(diag.starts_with(
        "1:[28000][1]Error while processing query 0c790928-f03b-45cd-a3aa-17a7feb0011c: HTTP status code: 403")) << diag;
    EXPECT_NE(diag.find("Received from 127.0.0.1:9000"), std::string::npos) << diag;
    ASSERT_EQ(server.requests().size(), 1);
    EXPECT_NE(server.requests()[0].body.find("INSERT INTO src VALUES (1), (2), (3)"), std::string::npos) << server.requests()[0].body;
    EXPECT_EQ(token_exchange.requests().size(), 1);

    ASSERT_EQ(fetch_sum(stmt), data.expected_sum());
    EXPECT_TRUE(hasHeader(server.requests().back(), "Authorization: Bearer " + jwt)) << server.requests().back().headers;
    EXPECT_EQ(token_exchange.requests().size(), 1);
}

/**
 * An empty X-ClickHouse-Query-Id header also shows that the server started the query.
 */
TEST_F(NetworkingOAuthTest, AuthenticationFailureWithAnEmptyQueryIdIsNotRetried)
{
    const std::string jwt = "jwt-1";
    token_exchange.pushResponse(makeTokenExchangeResponse(jwt));
    token_exchange.pushResponse(makeTokenExchangeResponse("jwt-2"));
    server.pushResponse(makeErrorResponse(
        "HTTP/1.1 403 Forbidden", "516",
        "Code: 516. DB::Exception: Authentication failed. (AUTHENTICATION_FAILED)\n",
        "X-ClickHouse-Query-Id: \r\n"));
    connectWithOAuth("OAuthAccessToken=access-1;");

    const auto diag = diagnosticsOf([&] { fetch_sum(stmt); });
    EXPECT_TRUE(diag.starts_with("1:[28000][1]HTTP status code: 403")) << diag;
    EXPECT_EQ(server.requests().size(), 1);

    ASSERT_EQ(fetch_sum(stmt), data.expected_sum());
    EXPECT_TRUE(hasHeader(server.requests().back(), "Authorization: Bearer " + jwt)) << server.requests().back().headers;
    EXPECT_EQ(token_exchange.requests().size(), 1);
}

/**
 * The server rejects the JWT of a request that can write data. A proxy can remove the
 * X-ClickHouse-Query-Id header from an error that came after the query started, so the driver
 * does not send the INSERT again: that could write the rows twice. It reports the error, and the
 * next request gets a new JWT. This is what clickhouse-connect does (its pull request #1240).
 */
TEST_F(NetworkingOAuthTest, WriteIsNotSentAgainAfterARejectedJwt)
{
    token_exchange.pushResponse(makeTokenExchangeResponse("jwt-1"));
    token_exchange.pushResponse(makeTokenExchangeResponse("jwt-2"));
    server.pushResponse(makeExpiredJwtResponse());
    connectWithOAuth("OAuthAccessToken=access-1;");

    auto query = fromUTF8<PTChar>("INSERT INTO src VALUES (1), (2), (3)");
    const auto diag = diagnosticsOf([&] {
        ODBC_CALL_ON_STMT_THROW(stmt, SQLExecDirect(stmt, ptcharCast(query.data()), SQL_NTS));
    });
    EXPECT_TRUE(diag.starts_with("1:[28000][1]HTTP status code: 403")) << diag;
    EXPECT_NE(diag.find("Code: 516"), std::string::npos) << diag;
    ASSERT_EQ(server.requests().size(), 1);
    EXPECT_TRUE(hasHeader(server.requests()[0], "Authorization: Bearer jwt-1")) << server.requests()[0].headers;
    EXPECT_EQ(token_exchange.requests().size(), 1);

    ASSERT_EQ(fetch_sum(stmt), data.expected_sum());
    ASSERT_EQ(server.requests().size(), 2);
    EXPECT_TRUE(hasHeader(server.requests()[1], "Authorization: Bearer jwt-2")) << server.requests()[1].headers;
    EXPECT_EQ(token_exchange.requests().size(), 2);
}

/**
 * The server puts the `query` parameter of the URL, a line break and the request body together
 * into one query: with `?query=INSERT INTO src`, the body `SELECT 1` inserts a row. Thus, if the
 * URL has a `query` parameter (in any case), the driver does not send the request again after a
 * rejected JWT, also if the body is a read.
 */
TEST_F(NetworkingOAuthTest, ReadIsNotSentAgainIfTheUrlHasAQueryParameter)
{
    for (const std::string url_query : {"?query=INSERT%20INTO%20src", "?database=default&QUERY=INSERT%20INTO%20src"}) {
        SCOPED_TRACE(url_query);
        token_exchange.pushResponse(makeTokenExchangeResponse("jwt-1"));
        token_exchange.pushResponse(makeTokenExchangeResponse("jwt-2"));
        server.pushResponse(makeExpiredJwtResponse());
        const auto exchanges_before = token_exchange.requests().size();
        connectWithOAuth("OAuthAccessToken=access-1;", url_query);
        const auto requests_before = server.requests().size();

        auto query = fromUTF8<PTChar>("SELECT 1");
        const auto diag = diagnosticsOf([&] {
            ODBC_CALL_ON_STMT_THROW(stmt, SQLExecDirect(stmt, ptcharCast(query.data()), SQL_NTS));
        });
        EXPECT_TRUE(diag.starts_with("1:[28000][1]HTTP status code: 403")) << diag;
        const auto requests = server.requests();
        ASSERT_EQ(requests.size(), requests_before + 1);
        EXPECT_NE(requests.back().headers.find(url_query.substr(1)), std::string::npos) << requests.back().headers;
        EXPECT_EQ(requests.back().body, "SELECT 1");
        EXPECT_EQ(token_exchange.requests().size(), exchanges_before + 1);
    }
}

/**
 * The same as ReadIsNotSentAgainIfTheUrlHasAQueryParameter, but the URL of the DSN has no `query`
 * parameter, and a redirect sends the request to a URL that has one. The driver does not send the
 * request again if any URL that it sent the request to has a `query` parameter.
 */
TEST_F(NetworkingOAuthTest, ReadIsNotSentAgainIfARedirectUrlHasAQueryParameter)
{
    const auto origin = "http://127.0.0.1:" + std::to_string(server.port());
    const std::vector<std::vector<std::string>> redirect_chains = {
        {"/?query=INSERT%20INTO%20src"},
        {"/elsewhere", origin + "/?database=default&QUERY=INSERT%20INTO%20src"},
        {"/?query=INSERT%20INTO%20src", "/elsewhere"},
    };
    for (const auto & locations : redirect_chains) {
        SCOPED_TRACE(locations.front());
        token_exchange.pushResponse(makeTokenExchangeResponse("jwt-1"));
        token_exchange.pushResponse(makeTokenExchangeResponse("jwt-2"));
        for (const auto & location : locations) {
            const std::string redirect = "HTTP/1.1 307 Temporary Redirect\r\nLocation: " + location + "\r\nContent-Length: 0\r\n\r\n";
            server.pushResponse({redirect.begin(), redirect.end()});
        }
        server.pushResponse(makeExpiredJwtResponse());
        const auto exchanges_before = token_exchange.requests().size();
        connectWithOAuth("OAuthAccessToken=access-1;");
        const auto requests_before = server.requests().size();

        auto query = fromUTF8<PTChar>("SELECT 1");
        const auto diag = diagnosticsOf([&] {
            ODBC_CALL_ON_STMT_THROW(stmt, SQLExecDirect(stmt, ptcharCast(query.data()), SQL_NTS));
        });
        EXPECT_TRUE(diag.starts_with("1:[28000][1]HTTP status code: 403")) << diag;
        const auto requests = server.requests();
        ASSERT_EQ(requests.size(), requests_before + locations.size() + 1);
        const auto & last_location = locations.back();
        const auto last_path = last_location.starts_with(origin) ? last_location.substr(origin.size()) : last_location;
        EXPECT_TRUE(requests.back().headers.starts_with("POST " + last_path + " HTTP/1.1\r\n")) << requests.back().headers;
        EXPECT_EQ(requests.back().body, "SELECT 1");
        EXPECT_EQ(token_exchange.requests().size(), exchanges_before + 1);
    }
}

/**
 * With OAuth, the driver sends the JWT to the server of the connection only: it does not follow a
 * redirect to another host or port. Here, the other port is the one of the token exchange
 * endpoint, which would see the request with the JWT.
 */
TEST_F(NetworkingOAuthTest, RedirectToAnotherHostOrPortIsNotFollowed)
{
    for (const std::string target : {
        "http://127.0.0.1:" + std::to_string(token_exchange.port()) + "/x",
        "http://localhost:" + std::to_string(server.port()) + "/x",
    }) {
        SCOPED_TRACE(target);
        token_exchange.pushResponse(makeTokenExchangeResponse("jwt-1"));
        const std::string redirect = "HTTP/1.1 307 Temporary Redirect\r\nLocation: " + target + "\r\nContent-Length: 0\r\n\r\n";
        server.pushResponse({redirect.begin(), redirect.end()});
        connectWithOAuth("OAuthAccessToken=access-1;");
        const auto exchanges_before = token_exchange.requests().size();
        const auto requests_before = server.requests().size();

        EXPECT_EQ(diagnosticsOf([&] { fetch_sum(stmt); }),
            "1:[HY000][1]With OAuth, a redirect to another host or port is not allowed: " + target);
        EXPECT_EQ(server.requests().size(), requests_before + 1);
        const auto exchanges = token_exchange.requests();
        ASSERT_EQ(exchanges.size(), exchanges_before + 1);
        EXPECT_TRUE(exchanges.back().headers.starts_with("POST /.api/auth/tokenExchange ")) << exchanges.back().headers;
    }

    // A redirect to the same host and port is followed.
    token_exchange.pushResponse(makeTokenExchangeResponse("jwt-1"));
    const std::string redirect = "HTTP/1.1 307 Temporary Redirect\r\nLocation: http://127.0.0.1:" + std::to_string(server.port()) + "/elsewhere\r\nContent-Length: 0\r\n\r\n";
    server.pushResponse({redirect.begin(), redirect.end()});
    connectWithOAuth("OAuthAccessToken=access-1;");
    ASSERT_EQ(fetch_sum(stmt), data.expected_sum());
    EXPECT_TRUE(server.requests().back().headers.starts_with("POST /elsewhere HTTP/1.1\r\n")) << server.requests().back().headers;
}

/**
 * With OAuth, the driver does not send the JWT over http to a host that is not a loopback address.
 */
TEST_F(NetworkingOAuthTest, HttpToAnotherHostIsRefused)
{
    ODBC_CALL_ON_STMT_THROW(stmt, SQLFreeHandle(SQL_HANDLE_STMT, stmt));
    stmt = nullptr;
    ODBC_CALL_ON_DBC_THROW(dbc, SQLDisconnect(dbc));

    auto connection_string = fromUTF8<PTChar>(
#if defined(UNICODE)
        "Driver={ClickHouse ODBC Driver (Unicode)};"
#else
        "Driver={ClickHouse ODBC Driver (ANSI)};"
#endif
        "URL=http://clickhouse.example.com:" + std::to_string(server.port()) + "/;OAuthAccessToken=access-1;"
        "OAuthTokenExchangeUrl=http://127.0.0.1:" + std::to_string(token_exchange.port()) + "/.api/auth/tokenExchange;DriverLog=no;");
    const auto diag = diagnosticsOf([&] {
        ODBC_CALL_ON_DBC_THROW(dbc, SQLDriverConnect(dbc, nullptr, ptcharCast(connection_string.data()), SQL_NTS,
            nullptr, 0, nullptr, SQL_DRIVER_NOPROMPT));
    });
    EXPECT_NE(diag.find("OAuth needs https: set Proto=https, or use an https URL. Plain http is allowed only to a loopback address"), std::string::npos) << diag;
    EXPECT_TRUE(token_exchange.requests().empty());
    EXPECT_TRUE(server.requests().empty());

    connect();
}

/**
 * The catalog functions send a SELECT, so the driver sends them again after a rejected JWT.
 */
TEST_F(NetworkingOAuthTest, CatalogFunctionIsSentAgainAfterARejectedJwt)
{
    token_exchange.pushResponse(makeTokenExchangeResponse("jwt-1"));
    token_exchange.pushResponse(makeTokenExchangeResponse("jwt-2"));
    server.pushResponse(makeExpiredJwtResponse());
    connectWithOAuth("OAuthAccessToken=access-1;");

    ODBC_CALL_ON_STMT_THROW(stmt, SQLTables(stmt, nullptr, 0, nullptr, 0, nullptr, 0, nullptr, 0));

    const auto requests = server.requests();
    ASSERT_EQ(requests.size(), 2);
    EXPECT_TRUE(requests[0].body.starts_with("SELECT")) << requests[0].body;
    EXPECT_EQ(requests[1].body, requests[0].body);
    EXPECT_TRUE(hasHeader(requests[0], "Authorization: Bearer jwt-1")) << requests[0].headers;
    EXPECT_TRUE(hasHeader(requests[1], "Authorization: Bearer jwt-2")) << requests[1].headers;
    EXPECT_EQ(token_exchange.requests().size(), 2);
}

TEST_F(NetworkingOAuthTest, RejectedAccessTokenIsReportedAs28000)
{
    token_exchange.pushResponse(makeJsonResponse("HTTP/1.1 401 Unauthorized", R"({"error":"Unauthorized"})"));
    connectWithOAuth("OAuthAccessToken=access-1;");

    const auto diag = diagnosticsOf([&] { fetch_sum(stmt); });
    EXPECT_EQ(diag, "1:[28000][1]The token exchange endpoint rejected the OAuth access token: HTTP status code 401");
    EXPECT_TRUE(server.requests().empty());
}

TEST_F(NetworkingOAuthTest, TokenExchangeErrorIsReported)
{
    token_exchange.pushResponse(makeJsonResponse("HTTP/1.1 500 Internal Server Error", R"({"error":"Internal error"})"));
    token_exchange.pushResponse(makeJsonResponse("HTTP/1.1 200 OK", R"({"result":"no token"})"));
    connectWithOAuth("OAuthAccessToken=access-1;");

    EXPECT_EQ(diagnosticsOf([&] { fetch_sum(stmt); }),
        "1:[HY000][1]Could not exchange the OAuth access token for a ClickHouse JWT: HTTP status code 500");
    EXPECT_EQ(diagnosticsOf([&] { fetch_sum(stmt); }),
        "1:[HY000][1]The response of the token exchange endpoint has no 'token'");
    EXPECT_TRUE(server.requests().empty());
}

/**
 * An endpoint can copy the credentials of the request into its error response. The diagnostics
 * have the status and a known OAuth error code only, not other text of the response.
 */
TEST_F(NetworkingOAuthTest, ErrorResponseTextIsNotInTheDiagnostics)
{
    token_exchange.pushResponse(makeJsonResponse("HTTP/1.1 500 Internal Server Error", "access-1 is not valid"));
    token_exchange.pushResponse(makeJsonResponse("HTTP/1.1 401 Unauthorized", R"({"error":"access-1"})"));
    connectWithOAuth("OAuthAccessToken=access-1;");

    EXPECT_EQ(diagnosticsOf([&] { fetch_sum(stmt); }),
        "1:[HY000][1]Could not exchange the OAuth access token for a ClickHouse JWT: HTTP status code 500");
    EXPECT_EQ(diagnosticsOf([&] { fetch_sum(stmt); }),
        "1:[28000][1]The token exchange endpoint rejected the OAuth access token: HTTP status code 401");
    EXPECT_TRUE(server.requests().empty());
}

/**
 * The connection to the token exchange endpoint closes before the end of the body that the
 * Content-Length header announces. The driver does not use the token of an incomplete response.
 */
TEST_F(NetworkingOAuthTest, IncompleteTokenExchangeResponseIsNotUsed)
{
    const std::string json = R"({"token":"jwt-1"})";
    const std::string response = "HTTP/1.1 200 OK\r\n"
        "Connection: close\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: " + std::to_string(json.size() + 10) + "\r\n"
        "\r\n" + json;
    token_exchange.pushResponse(std::vector<char>(response.begin(), response.end()));
    connectWithOAuth("OAuthAccessToken=access-1;");

    const auto diag = diagnosticsOf([&] { fetch_sum(stmt); });
    EXPECT_TRUE(diag.starts_with("1:[HY000][1]Could not read the response of the token exchange endpoint: ")) << diag;
    EXPECT_EQ(token_exchange.requests().size(), 1);
    EXPECT_TRUE(server.requests().empty());
}

/**
 * The server can copy the Authorization header of the request into its error response, also when
 * it rejects the JWT. The JWTs are not in the diagnostics or in the log: not in the error that
 * the driver logs before it sends the read again, not in the error of the second request, and not
 * in an exception in the middle of a result.
 */
TEST_F(NetworkingOAuthTest, JwtInAServerResponseIsMasked)
{
    const auto log_file = (std::filesystem::temp_directory_path()
        / ("clickhouse-odbc-networking-it-" + std::to_string(std::random_device{}()) + ".log")).string();
    const std::string jwt_1 = makeJwt("jwt-1", 3600);
    const std::string jwt_2 = makeJwt("jwt-2", 3600);
    token_exchange.pushResponse(makeTokenExchangeResponse(jwt_1));
    token_exchange.pushResponse(makeTokenExchangeResponse(jwt_2));
    server.pushResponse(makeErrorResponse("HTTP/1.1 403 Forbidden", "516",
        "Code: 516. DB::Exception: JWT " + jwt_1 + ": Authentication failed. (AUTHENTICATION_FAILED)\n"));
    server.pushResponse(makeErrorResponse("HTTP/1.1 400 Bad Request", "62",
        "Code: 62. DB::Exception: Authorization: Bearer " + jwt_2 + ". (SYNTAX_ERROR)\n"));
    connectWithOAuth("OAuthAccessToken=access-1;DriverLog=yes;DriverLogFile=" + log_file + ";");

    const auto diag = diagnosticsOf([&] { fetch_sum(stmt); });
    EXPECT_EQ(diag, "1:[HY000][1]HTTP status code: 400\nReceived error:\n"
        "Code: 62. DB::Exception: Authorization: Bearer ******. (SYNTAX_ERROR)\n\n");
    ASSERT_EQ(server.requests().size(), 2);

    ClickHouseResponseGenerator gen{};
    gen.generate(1024).append(taggedException("abcdefgh",
        "Code: 395. DB::Exception: " + jwt_2 + ". (FUNCTION_THROW_IF_VALUE_IS_NON_ZERO)\n")).chunk(1000);
    setResponse(KeepAlive::Close, gen.make_response("X-ClickHouse-Exception-Tag: abcdefgh\r\n"));
    EXPECT_EQ(diagnosticsOf([&] { fetch_sum(stmt); }),
        "1:[HY000][1]ClickHouse exception: Code: 395. DB::Exception: ******. (FUNCTION_THROW_IF_VALUE_IS_NON_ZERO)\n");
    EXPECT_TRUE(hasHeader(server.requests().back(), "Authorization: Bearer " + jwt_2)) << server.requests().back().headers;

    // Turn the log off before reading it.
    reconnect("DriverLog=no;");
    std::ifstream log_stream(log_file);
    const std::string log((std::istreambuf_iterator<char>(log_stream)), std::istreambuf_iterator<char>());
    log_stream.close();
    std::error_code ec;
    std::filesystem::remove(log_file, ec);
    EXPECT_NE(log.find("sending the read again with a new one. Received error: Code: 516. DB::Exception: JWT ******: Authentication failed."), std::string::npos) << log;
    EXPECT_NE(log.find("Authorization: Bearer ******. (SYNTAX_ERROR)"), std::string::npos) << log;
    EXPECT_EQ(log.find(jwt_1), std::string::npos) << log;
    EXPECT_EQ(log.find(jwt_2), std::string::npos) << log;
    EXPECT_EQ(log.find("access-1"), std::string::npos) << log;
}

/**
 * A token goes into the Authorization header. A control character, e.g. CR LF, in a token that an
 * endpoint issued could add a header to the request. The driver does not use such a token, and
 * the diagnostics do not show it.
 */
TEST_F(NetworkingOAuthTest, TokenWithAControlCharacterIsNotUsed)
{
    // JSON escape sequences: the JSON reader decodes them to CR and LF.
    token_exchange.pushResponse(makeTokenExchangeResponse(R"(jwt-1\r\nX-Injected: yes)"));
    connectWithOAuth("OAuthAccessToken=access-1;");

    EXPECT_EQ(diagnosticsOf([&] { fetch_sum(stmt); }),
        "1:[HY000][1]The token exchange endpoint issued a token with a control character");
    EXPECT_EQ(token_exchange.requests().size(), 1);
    EXPECT_TRUE(server.requests().empty());
}

#if !defined(_WIN32)

/**
 * The driver verifies the certificate of the token exchange endpoint with CALocation, as for the
 * server. Here, only CALocation has the certificate of the https endpoint. (Windows: Schannel ignores
 * CALocation, see README.)
 */
TEST_F(NetworkingOAuthTest, TokenExchangeEndpointIsVerifiedWithCALocation)
{
    TlsServer https_token_exchange;

    std::random_device random;
    const auto ca_file = std::filesystem::temp_directory_path() / ("clickhouse-odbc-networking-it-" + std::to_string(random()) + ".pem");
    std::ofstream(ca_file) << https_token_exchange.certificatePem();

    const auto tokens = "OAuthAccessToken=access-1;OAuthTokenExchangeUrl=https://127.0.0.1:"
        + std::to_string(https_token_exchange.port()) + "/.api/auth/tokenExchange;";

    // Without CALocation, the driver does not trust the endpoint: it sends it no request, and sends
    // no query to the server.
    reconnect(tokens);
    const auto diag = diagnosticsOf([&] { fetch_sum(stmt); });
    EXPECT_TRUE(diag.starts_with("1:[HY000][1]")) << diag;
    EXPECT_TRUE(https_token_exchange.requests().empty());
    EXPECT_TRUE(server.requests().empty());

    https_token_exchange.pushResponse(makeTokenExchangeResponse("jwt-1"));
    reconnect(tokens + "CALocation=" + ca_file.string() + ";");
    EXPECT_EQ(fetch_sum(stmt), data.expected_sum());

    const auto exchanges = https_token_exchange.requests();
    ASSERT_EQ(exchanges.size(), 1);
    EXPECT_TRUE(hasHeader(exchanges[0], "Authorization: Bearer access-1")) << exchanges[0].headers;
    ASSERT_EQ(server.requests().size(), 1);
    EXPECT_TRUE(hasHeader(server.requests()[0], "Authorization: Bearer jwt-1")) << server.requests()[0].headers;

    std::error_code ignored;
    std::filesystem::remove(ca_file, ignored);
}

#endif // !defined(_WIN32)

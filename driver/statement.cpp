#include "driver/platform/platform.h"
#include "driver/utils/utils.h"
#include "driver/utils/read_only_query.h"
#include "driver/escaping/lexer.h"
#include "driver/escaping/escape_sequences.h"
#include "driver/statement.h"

#include <Poco/Timezone.h>
#include <Poco/URI.h>
#include <Poco/UUID.h>
#include <Poco/UUIDGenerator.h>

#include <Parsers/Lexer.h>

#include <cctype>
#include <cstdio>

static const char exception_code_header_name[] = "X-ClickHouse-Exception-Code";

// The length/indicator buffer decides whether the parameter is NULL: an application
// is free to keep a value buffer bound and signal NULL by setting the indicator to
// SQL_NULL_DATA, which is what reusing the same buffer for every row amounts to.
static bool isNullParamValue(const ParamBindingInfo & binding_info) noexcept {
    return (
        binding_info.value == nullptr ||
        (binding_info.indicator != nullptr && *binding_info.indicator == SQL_NULL_DATA)
    );
}

// Returns true if the URL has a `query` parameter (in any case). The server puts the value of this
// parameter, a line break and the request body together into one query. Thus the body alone does
// not tell what the query does: e.g. `?query=INSERT INTO t` and the body `SELECT 1` insert a row.
static bool hasQueryParameter(const Poco::URI & uri) {
    for (const auto & parameter : uri.getQueryParameters()) {
        if (Poco::UTF8::icompare(parameter.first, "query") == 0)
            return true;
    }
    return false;
}

Statement::Statement(Connection & connection)
    : ChildType(connection)
{
    allocateImplicitDescriptors();
}

Statement::~Statement() {
    deallocateImplicitDescriptors();
}

const TypeInfo & Statement::getTypeInfo(const std::string & type_name, const std::string & type_name_without_parameters) const {
    return getParent().getTypeInfo(type_name, type_name_without_parameters);
}

void Statement::prepareQuery(const std::string & q) {
    closeCursor();

    is_prepared = false;
    query = q;
    extractParametersinfo();
    is_prepared = true;
}

bool Statement::isPrepared() const {
    return is_prepared;
}

bool Statement::isExecuted() const {
    return is_executed;
}

void Statement::executeQuery(std::unique_ptr<ResultMutator> && mutator) {
    if (!is_prepared)
        throw std::runtime_error("statement not prepared");

    if (is_executed && is_forward_executed) {
        is_forward_executed = false;
        return;
    }

    auto * param_set_processed_ptr = getEffectiveDescriptor(SQL_ATTR_IMP_PARAM_DESC).getAttrAs<SQLULEN *>(SQL_DESC_ROWS_PROCESSED_PTR, 0);
    if (param_set_processed_ptr)
        *param_set_processed_ptr = 0;

    next_param_set_idx = 0;

    const auto param_set_array_size =
        getEffectiveDescriptor(SQL_ATTR_APP_PARAM_DESC).getAttrAs<SQLULEN>(SQL_DESC_ARRAY_SIZE, 1);

    // A set the driver never reaches is SQL_PARAM_UNUSED; every set that is sent overwrites its
    // own entry in requestNextPackOfResultSets.
    if (auto * param_status_ptr = getEffectiveDescriptor(SQL_ATTR_IMP_PARAM_DESC)
                                      .getAttrAs<SQLUSMALLINT *>(SQL_DESC_ARRAY_STATUS_PTR, 0)) {
        for (SQLULEN i = 0; i < param_set_array_size; ++i)
            param_status_ptr[i] = SQL_PARAM_UNUSED;
    }

    requestNextPackOfResultSets(std::move(mutator));

    // ODBC executes the statement once per parameter set during SQLExecute; SQLMoreResults then
    // walks the result sets those executions produced.  A statement that returns nothing produces
    // none, so its remaining sets have to be sent here rather than left to SQLMoreResults.  Stop
    // as soon as a set produces a result set, so a result-returning statement keeps handing them
    // back one per SQLMoreResults.
    if (!hasResultSet()) {
        while (next_param_set_idx < param_set_array_size) {
            std::unique_ptr<ResultMutator> carried_mutator;
            if (result_reader)
                carried_mutator = result_reader->releaseMutator();

            requestNextPackOfResultSets(std::move(carried_mutator));

            if (hasResultSet())
                break;
        }
    }

    is_executed = true;
}

Statement::HttpRequestData Statement::prepareHttpRequest()
{
    Statement::HttpRequestData ret{};
    const auto& connection = getParent();
    const auto param_bindings = getParamsBindingInfo(next_param_set_idx);

    for (std::size_t i = 0; i < parameters.size(); ++i) {
        std::string value;

        if (param_bindings.size() <= i) {
            value = "\\N";
        }
        else {
            const auto & binding_info = param_bindings[i];

            if (!isInputParam(binding_info.io_type) || isStreamParam(binding_info.io_type))
                throw std::runtime_error("Unable to extract data from bound param buffer: param IO type is not supported");

            if (isNullParamValue(binding_info))
                value = "\\N";
            else {
                readReadyDataTo(binding_info, value);
                value = escapeParameterString(value);
            }
        }

        const auto param_name = getParamFinalName(i);
        ret.params.emplace("param_" + param_name, value);
    }

    ret.query = buildFinalQuery(param_bindings);
    if (getAttrAs<SQLULEN>(SQL_ATTR_NOSCAN, SQL_NOSCAN_OFF) != SQL_NOSCAN_ON) {
        ret.query = replaceEscapeSequences(ret.query);
    }
    return ret;
}

void Statement::requestNextPackOfResultSets(std::unique_ptr<ResultMutator> && mutator) {
    result_reader.reset();
    query_id.clear();
    content_encoding.clear();

    const auto param_set_array_size = getEffectiveDescriptor(SQL_ATTR_APP_PARAM_DESC).getAttrAs<SQLULEN>(SQL_DESC_ARRAY_SIZE, 1);
    if (next_param_set_idx >= param_set_array_size)
        return;

    const auto param_set_idx = next_param_set_idx;
    auto & ipd_desc = getEffectiveDescriptor(SQL_ATTR_IMP_PARAM_DESC);
    auto * param_status_ptr = ipd_desc.getAttrAs<SQLUSMALLINT *>(SQL_DESC_ARRAY_STATUS_PTR, 0);

    // SQL_ATTR_PARAMS_PROCESSED_PTR counts the sets processed including one that fails, so it is
    // written before the attempt rather than after it.
    // TODO: set this only after this single query is fully fetched (when output parameter support is added)
    if (auto * processed_ptr = ipd_desc.getAttrAs<SQLULEN *>(SQL_DESC_ROWS_PROCESSED_PTR, 0))
        *processed_ptr = param_set_idx + 1;

    try {
        sendParamSet(std::move(mutator));
    }
    catch (...) {
        if (param_status_ptr)
            param_status_ptr[param_set_idx] = SQL_PARAM_ERROR;
        throw;
    }

    if (param_status_ptr)
        param_status_ptr[param_set_idx] = SQL_PARAM_SUCCESS;
}

void Statement::sendParamSet(std::unique_ptr<ResultMutator> && mutator) {
    getDiagHeader().setAttr(SQL_DIAG_ROW_COUNT, -1);

    auto & connection = getParent();

    if (!connection.session)
        throw SqlException("Connection does not exist", "08003");

    // Releases the previous response. If it was not read completely, its transfer is aborted
    // and the connection is closed; otherwise the connection is kept for reuse.
    result_reader.reset();
    response.reset();

    const auto [prepared_query, query_parameters] = prepareHttpRequest();
    Poco::URI uri = connection.getUri();

    for (const auto& [key, value]: query_parameters) {
        uri.addQueryParameter(key, value);
    }

    // The credentials are sent in the Authorization header only, never in the URL (which is logged).
    uri.setUserInfo("");
    const auto scheme = uri.getScheme();

    HttpRequest request;
    request.url = uri.toString();
    request.body = std::make_shared<const std::string>(prepared_query);
    request.headers = {
        connection.buildAuthorizationHeader(), // must be the first header, see below
        "User-Agent: " + connection.buildUserAgentString(),
        std::string("Accept-Encoding: ") + (connection.enable_http_compression ? "zstd" : "none"),
    };

    LOG("POST " << request.url << " body=" << prepared_query << " UA=" << connection.buildUserAgentString());

    // With OAuth: true if the URL of a redirect has a `query` parameter (see hasQueryParameter).
    bool redirect_url_has_query_parameter = false;

    // Failed requests are not retried here: once the request has been sent, the server may be
    // executing the query already, and sending it again could execute it twice. curl itself
    // re-sends a request only if a reused keep-alive connection turned out to be closed before
    // any part of the response arrived.
    // Sends `request` and follows the redirects.
    auto send_request = [&] {
        int redirect_count = 0;
        for (; redirect_count < connection.redirect_limit; ++redirect_count) {
            response.reset();
            response = std::make_unique<HttpResponse>(connection.session, request);
            const auto status = response->getStatus();
            LOG("HTTP response: status=" << status
                << " transfer_encoding=" << response->getHeader("Transfer-Encoding")
                << " content_length=" << response->getHeader("Content-Length")
                << " content_encoding=" << response->getHeader("Content-Encoding"));
            if (status != 307 && status != 308)
                break;

            const auto redirect_url = response->getRedirectUrl();
            if (redirect_url.empty())
                throw std::runtime_error("HTTP status code: " + std::to_string(status) + ", but no Location header in the response");

            Poco::URI location(redirect_url);
            location.setUserInfo("");
            const auto loggable_location = response->maskCredentials(location.toString());
            LOG("Redirected to " << loggable_location << ", redirect index=" << redirect_count + 1 << "/" << connection.redirect_limit);

            // Never follow a redirect to another scheme: e.g. https -> http would send the credentials in clear text.
            if (Poco::UTF8::icompare(location.getScheme(), scheme) != 0)
                throw std::runtime_error("Redirect to a different scheme is not allowed: " + loggable_location);

            // With OAuth, the JWT goes to the server of the connection only.
            if (connection.oauth && (Poco::UTF8::icompare(location.getHost(), uri.getHost()) != 0 || location.getPort() != uri.getPort()))
                throw std::runtime_error("With OAuth, a redirect to another host or port is not allowed: " + loggable_location);

            if (connection.oauth && hasQueryParameter(location))
                redirect_url_has_query_parameter = true;

            request.url = location.toString();
        }
    };

    const auto request_url = request.url;
    send_request();

    // With OAuth, the driver gets a new ClickHouse JWT before its `exp` claim (see
    // OAuth::TokenProvider::getJWT), but the server can still reject a JWT: e.g. a JWT without an
    // `exp` claim, a revoked JWT, or a clock that is not right. The server adds the
    // X-ClickHouse-Query-Id header only after it has authenticated the request, so a rejected JWT
    // gives an authentication error without this header. Like clickhouse-connect (its pull request
    // #1240), the driver then:
    // - gets a new JWT and sends a read (see isReadOnlyQuery) again, once. The URL, and the URL of
    //   each redirect, must not have a `query` parameter (see hasQueryParameter): with SQL in the
    //   URL, a body that is a read can be a part of a write;
    // - does not send any other request again, and reports the error. The next request gets a new
    //   JWT. A proxy can remove the header from an error that came after the query started, so the
    //   driver cannot be sure that a query that writes data did not run.
    //
    // If the server rejects the new JWT too, the driver forgets it as well, and does not send the
    // request a third time.
    //
    // An authentication error with the header (also with an empty value) came after the server
    // started the query, e.g. when a materialized view writes to a remote server with a wrong
    // password. The driver reports the error, keeps the JWT, and does not send the request again,
    // because the query could run twice.
    //
    // HTTP status 401 or 403 without the X-ClickHouse-Exception-Code header comes from another host,
    // e.g. a proxy, that rejected the JWT. The driver forgets the JWT, but does not send the request
    // again: it does not know if the query started.
    enum class JwtRejection { None, ByTheServer, WithoutExceptionCode };

    const auto jwt_rejection = [&] {
        if (!connection.oauth || response->getStatus() == 200 || response->hasHeader("X-ClickHouse-Query-Id"))
            return JwtRejection::None;
        if (ClickHouseException::isAuthenticationFailure(response->getHeader(exception_code_header_name)))
            return JwtRejection::ByTheServer;
        if (!response->hasHeader(exception_code_header_name) && (response->getStatus() == 401 || response->getStatus() == 403))
            return JwtRejection::WithoutExceptionCode;
        return JwtRejection::None;
    };

    const auto rejection = jwt_rejection();
    if (rejection != JwtRejection::None) {
        connection.oauth->invalidateJWT();

        if (rejection == JwtRejection::WithoutExceptionCode) {
            LOG("HTTP status code " << response->getStatus() << " without an exception code of the server, e.g. from a proxy. The driver does not send the request again. The next request gets a new JWT.");
        }
        // The URL of the connection is checked only here, where the result is used. It is checked
        // without the `param_` parameters, which cannot be `query`.
        else if (isReadOnlyQuery(prepared_query) && !redirect_url_has_query_parameter && !hasQueryParameter(connection.getUri())) {
            LOG("The server rejected the ClickHouse JWT, sending the read again with a new one. Received error: " << response->maskCredentials(response->readAll(1 << 20)));

            request.url = request_url;
            request.headers.front() = connection.buildAuthorizationHeader();
            send_request();

            if (jwt_rejection() != JwtRejection::None) {
                connection.oauth->invalidateJWT();
                LOG("The new ClickHouse JWT was rejected too. The driver does not send the request again. The next request gets a new JWT.");
            }
        }
        else {
            LOG("The server rejected the ClickHouse JWT. The request is not a read, or its URL or the URL of a redirect has a query parameter, so the driver does not send it again. The next request gets a new JWT.");
        }
    }

    query_id = response->getHeader("X-ClickHouse-Query-Id");
    content_encoding = response->getHeader("Content-Encoding");

    const auto status = response->getStatus();
    if (status != 200) {
        std::stringstream error_message;
        if (status == 307 || status == 308) {
            error_message << "Redirect count exceeded" << std::endl << "Redirect limit: " << connection.redirect_limit << std::endl;
        } else {
            // The server, or a proxy, can copy the Authorization header of the request into the error.
            error_message << "HTTP status code: " << status << std::endl << "Received error:" << std::endl << response->maskCredentials(response->readAll(1 << 20)) << std::endl;
        }
        LOG(error_message.str());

        if (response->hasHeader(exception_code_header_name)) {
            std::string exception_code = response->getHeader(exception_code_header_name);
            throw ClickHouseException(error_message.str(), exception_code);
        }
        throw std::runtime_error(error_message.str());
    }

    result_reader = make_result_reader(
        response->getHeader("X-ClickHouse-Format", connection.default_format),
        response->getHeader("X-ClickHouse-Timezone", Poco::Timezone::name()),
        *response,
        std::move(mutator)
    );

    ++next_param_set_idx;
}

void Statement::extractParametersinfo() {
    auto & apd_desc = getEffectiveDescriptor(SQL_ATTR_APP_PARAM_DESC);
    auto & ipd_desc = getEffectiveDescriptor(SQL_ATTR_IMP_PARAM_DESC);

    const auto apd_record_count = apd_desc.getRecordCount();
    auto ipd_record_count = ipd_desc.getRecordCount();

    // Reset IPD records but preserve those that may have been modified by SQLBindParameter and are still relevant.
    ipd_record_count = std::min(ipd_record_count, apd_record_count);
    ipd_desc.setAttr(SQL_DESC_COUNT, ipd_record_count);

    parameters.clear();

    Poco::UUIDGenerator uuid_gen;
    auto generate_placeholder = [&] () {
        std::string placeholder;
        do {
            const auto uuid = uuid_gen.createOne();
            placeholder = '@' + uuid.toString();
        } while (query.find(placeholder) != std::string::npos);
        return placeholder;
    };

    // Replace each parameter marker (? or @name) with a placeholder, and populate 'parameters'.
    // The lexer of ClickHouse finds the markers, so a ? or an @ in a string, a quoted name, a
    // heredoc or a comment is not a marker. A marker right after a backslash is not a marker.
    std::string marked_query;
    marked_query.reserve(query.size());
    std::size_t copied_up_to = 0;

    const char * const query_begin = query.data();
    DB::Lexer lexer(query_begin, query_begin + query.size());
    const char * escaped_token_begin = nullptr;

    for (auto token = lexer.nextToken(); !token.isEnd(); token = lexer.nextToken()) {
        const bool escaped = (token.begin == escaped_token_begin);
        const bool is_backslash = (token.type == DB::TokenType::Error && token.size() == 1 && *token.begin == '\\');
        escaped_token_begin = (is_backslash && !escaped ? token.end : nullptr);

        ParamInfo param_info;
        std::size_t i = token.begin - query_begin;
        auto type = token.type;

        if (escaped) {
            // A backslash escapes the token after it. In an escaped "@@", only the first '@' is escaped:
            // the second one can start an @name, as in the scan before the lexer.
            if (type != DB::TokenType::DoubleAt)
                continue;
            ++i;
            type = DB::TokenType::At;
        }
        else if (type == DB::TokenType::DoubleAt) {
            // "@@name" is a MySQL-style global variable of the server (for example @@version), not a marker.
            continue;
        }

        if (type == DB::TokenType::At) {
            param_info.name = '@';
            for (std::size_t j = i + 1; j < query.size(); ++j) {
                const auto jcurr = static_cast<unsigned char>(query[j]);
                if (
                    jcurr == '_' ||
                    std::isalpha(jcurr) ||
                    (std::isdigit(jcurr) && j > i + 1)
                ) {
                    param_info.name += static_cast<char>(jcurr);
                }
                else {
                    break;
                }
            }

            if (param_info.name.size() == 1)
                throw SqlException("Syntax error or access violation", "42000");
        }
        else if (type != DB::TokenType::QuestionMark) {
            continue;
        }

        const std::size_t marker_size = (param_info.name.empty() ? 1 : param_info.name.size());
        param_info.tmp_placeholder = generate_placeholder();
        marked_query.append(query, copied_up_to, i - copied_up_to);
        marked_query += param_info.tmp_placeholder;
        copied_up_to = i + marker_size;
        parameters.emplace_back(param_info);
    }

    marked_query.append(query, copied_up_to);
    query = std::move(marked_query);

    // Access the biggest record to [possibly] create all missing ones.
    if (ipd_record_count < parameters.size())
        ipd_desc.getRecord(parameters.size(), SQL_ATTR_IMP_PARAM_DESC);
}

std::string Statement::buildFinalQuery(const std::vector<ParamBindingInfo>& param_bindings) {
    auto prepared_query = query;

    for (std::size_t i = 0; i < parameters.size(); ++i) {
        const auto & param_info = parameters[i];
        std::string param_type;

        if (param_bindings.size() <= i) {
            param_type = "Nullable(Nothing)";
        }
        else {
            const auto & binding_info = param_bindings[i];

            BoundTypeInfo type_info;
            type_info.c_type = binding_info.c_type;
            type_info.sql_type = binding_info.sql_type;
            type_info.value_max_size = binding_info.value_max_size;
            type_info.precision = binding_info.precision;
            type_info.scale = binding_info.scale;
            type_info.is_nullable = (binding_info.is_nullable || isNullParamValue(binding_info));

            param_type = convertSQLOrCTypeToDataSourceType(type_info);
        }

        const auto pos = prepared_query.find(param_info.tmp_placeholder);
        if (pos == std::string::npos)
            throw SqlException("COUNT field incorrect", "07002");

        const auto param_name = getParamFinalName(i);
        const std::string param_placeholder = "{" + param_name + ":" + param_type + "}";
        prepared_query.replace(pos, param_info.tmp_placeholder.size(), param_placeholder);
    }

    return prepared_query;
}

void Statement::executeQuery(const std::string & q, std::unique_ptr<ResultMutator> && mutator) {
    prepareQuery(q);
    executeQuery(std::move(mutator));
}

void Statement::forwardExecuteQuery(std::unique_ptr<ResultMutator> && mutator) {
    if (!is_prepared)
        throw std::runtime_error("statement not prepared");

    if (is_executed)
        return;

    executeQuery(std::move(mutator));
    is_forward_executed = true;
}

bool Statement::hasResultSet() const {
    return (result_reader && result_reader->hasResultSet());
}

ResultSet & Statement::getResultSet() {
    return result_reader->getResultSet();
}

const std::string & Statement::getQueryId() const {
    return query_id;
}

const std::string & Statement::getContentEncoding() const {
    return content_encoding;
}

bool Statement::advanceToNextResultSet() {
    if (!is_executed)
        return false;

    getDiagHeader().setAttr(SQL_DIAG_ROW_COUNT, -1);

    std::unique_ptr<ResultMutator> mutator;

    if (result_reader) {
        if (result_reader->advanceToNextResultSet())
            return true;

        mutator = result_reader->releaseMutator();
    }

    requestNextPackOfResultSets(std::move(mutator));
    return hasResultSet();
}

void Statement::closeCursor() {
    // The reader reads from the response, so it goes first. Releasing a response that was not
    // read completely aborts its transfer and closes the connection instead of reusing it.
    result_reader.reset();
    response.reset();

    query_id.clear();
    content_encoding.clear();

    is_executed = false;
    is_forward_executed = false;
}

void Statement::resetColBindings() {
    getEffectiveDescriptor(SQL_ATTR_APP_ROW_DESC).setAttr(SQL_DESC_COUNT, 0);
}

void Statement::resetParamBindings() {
    getEffectiveDescriptor(SQL_ATTR_APP_PARAM_DESC).setAttr(SQL_DESC_COUNT, 0);
}

std::string Statement::getParamFinalName(std::size_t param_idx) {
    auto & ipd_desc = getEffectiveDescriptor(SQL_ATTR_IMP_PARAM_DESC);
    if (param_idx < ipd_desc.getRecordCount()) {
        auto & ipd_record = ipd_desc.getRecord(param_idx + 1, SQL_ATTR_IMP_PARAM_DESC);
        if (ipd_record.getAttrAs<SQLSMALLINT>(SQL_DESC_UNNAMED, SQL_UNNAMED) != SQL_UNNAMED)
            return tryStripParamPrefix(ipd_record.getAttrAs<std::string>(SQL_DESC_NAME));
    }

    if (param_idx < parameters.size() && !parameters[param_idx].name.empty())
        return tryStripParamPrefix(parameters[param_idx].name);

    return "odbc_positional_" + std::to_string(param_idx + 1);
}

std::vector<ParamBindingInfo> Statement::getParamsBindingInfo(std::size_t param_set_idx) {
    std::vector<ParamBindingInfo> param_bindings;

    auto & apd_desc = getEffectiveDescriptor(SQL_ATTR_APP_PARAM_DESC);
    auto & ipd_desc = getEffectiveDescriptor(SQL_ATTR_IMP_PARAM_DESC);

    const auto apd_record_count = apd_desc.getRecordCount();
    const auto ipd_record_count = ipd_desc.getRecordCount();

    const auto fully_bound_param_count = std::min(apd_record_count, ipd_record_count);

    // We allow (apd_record_count < ipd_record_count) here, since we will set
    // all unbound parameters to 'Null' and their types to 'Nullable(Nothing)'.

    if (fully_bound_param_count > 0)
        param_bindings.reserve(fully_bound_param_count);

    const auto bind_type = apd_desc.getAttrAs<SQLULEN>(SQL_DESC_BIND_TYPE, SQL_PARAM_BIND_TYPE_DEFAULT);
    const auto * bind_offset_ptr = apd_desc.getAttrAs<SQLULEN *>(SQL_DESC_BIND_OFFSET_PTR, 0);
    const auto bind_offset = (bind_offset_ptr ? *bind_offset_ptr : 0);

    for (std::size_t param_num = 1; param_num <= fully_bound_param_count; ++param_num) {
        auto & apd_record = apd_desc.getRecord(param_num, SQL_ATTR_APP_PARAM_DESC);
        auto & ipd_record = ipd_desc.getRecord(param_num, SQL_ATTR_IMP_PARAM_DESC);

        const auto * data_ptr = apd_record.getAttrAs<SQLPOINTER>(SQL_DESC_DATA_PTR, 0);
        const auto * sz_ptr = apd_record.getAttrAs<SQLLEN *>(SQL_DESC_OCTET_LENGTH_PTR, 0);
        const auto * ind_ptr = apd_record.getAttrAs<SQLLEN *>(SQL_DESC_INDICATOR_PTR, 0);

        ParamBindingInfo binding_info;
        binding_info.io_type = ipd_record.getAttrAs<SQLSMALLINT>(SQL_DESC_PARAMETER_TYPE, SQL_PARAM_INPUT);
        binding_info.c_type = apd_record.getAttrAs<SQLSMALLINT>(SQL_DESC_CONCISE_TYPE, SQL_C_DEFAULT);
        binding_info.sql_type = ipd_record.getAttrAs<SQLSMALLINT>(SQL_DESC_CONCISE_TYPE, SQL_UNKNOWN_TYPE);
        binding_info.value_max_size = apd_record.getAttrAs<SQLLEN>(SQL_DESC_OCTET_LENGTH, 0);

        const auto next_value_ptr_increment = (bind_type == SQL_PARAM_BIND_BY_COLUMN ? binding_info.value_max_size : bind_type);
        const auto next_sz_ind_ptr_increment = (bind_type == SQL_PARAM_BIND_BY_COLUMN ? sizeof(SQLLEN) : bind_type);

        binding_info.value = (SQLPOINTER)(data_ptr ? ((char *)(data_ptr) + param_set_idx * next_value_ptr_increment + bind_offset) : 0);
        binding_info.value_size = (SQLLEN *)(sz_ptr ? ((char *)(sz_ptr) + param_set_idx * next_sz_ind_ptr_increment + bind_offset) : 0);
        binding_info.indicator = (SQLLEN *)(ind_ptr ? ((char *)(ind_ptr) + param_set_idx * next_sz_ind_ptr_increment + bind_offset) : 0);

        // TODO: always use SQL_NULLABLE as a default when https://github.com/ClickHouse/ClickHouse/issues/7488 is fixed.
        binding_info.is_nullable = (
            ipd_record.getAttrAs<SQLSMALLINT>(SQL_DESC_NULLABLE,
                (isMappedToStringDataSourceType(binding_info.sql_type, binding_info.c_type) ? SQL_NO_NULLS : SQL_NULLABLE)
            ) == SQL_NULLABLE
        );

        binding_info.scale = ipd_record.getAttrAs<SQLSMALLINT>(SQL_DESC_SCALE, 0);
        binding_info.precision = ipd_record.getAttrAs<SQLSMALLINT>(SQL_DESC_PRECISION,
            (binding_info.sql_type == SQL_DECIMAL || binding_info.sql_type == SQL_NUMERIC ? 38 : 0)
        );

        param_bindings.emplace_back(binding_info);
    }

    return param_bindings;
}

Descriptor& Statement::getEffectiveDescriptor(SQLINTEGER type) {
    switch (type) {
        case SQL_ATTR_APP_ROW_DESC:   return choose(implicit_ard, explicit_ard);
        case SQL_ATTR_APP_PARAM_DESC: return choose(implicit_apd, explicit_apd);
        case SQL_ATTR_IMP_ROW_DESC:   return choose(implicit_ird, explicit_ird);
        case SQL_ATTR_IMP_PARAM_DESC: return choose(implicit_ipd, explicit_ipd);
    }
    throw std::runtime_error("unknown descriptor type");
}

void Statement::setExplicitDescriptor(SQLINTEGER type, std::shared_ptr<Descriptor> desc) {
    switch (type) {
        case SQL_ATTR_APP_ROW_DESC:   explicit_ard = desc; return;
        case SQL_ATTR_APP_PARAM_DESC: explicit_apd = desc; return;
        case SQL_ATTR_IMP_ROW_DESC:   explicit_ird = desc; return;
        case SQL_ATTR_IMP_PARAM_DESC: explicit_ipd = desc; return;
    }
    throw std::runtime_error("unknown descriptor type");
}

void Statement::setImplicitDescriptor(SQLINTEGER type) {
    return setExplicitDescriptor(type, std::shared_ptr<Descriptor>{});
}

Descriptor & Statement::choose(
    std::shared_ptr<Descriptor> & implicit_desc,
    std::weak_ptr<Descriptor> & explicit_desc
) {
    auto desc = explicit_desc.lock();
    return (desc ? *desc : *implicit_desc);
}

void Statement::allocateImplicitDescriptors() {
    deallocateImplicitDescriptors();

    implicit_ard = allocateDescriptor();
    implicit_apd = allocateDescriptor();
    implicit_ird = allocateDescriptor();
    implicit_ipd = allocateDescriptor();

    getParent().initAsDesc(*implicit_ard, SQL_ATTR_APP_ROW_DESC);
    getParent().initAsDesc(*implicit_apd, SQL_ATTR_APP_PARAM_DESC);
    getParent().initAsDesc(*implicit_ird, SQL_ATTR_IMP_ROW_DESC);
    getParent().initAsDesc(*implicit_ipd, SQL_ATTR_IMP_PARAM_DESC);
}

void Statement::deallocateImplicitDescriptors() {
    deallocateDescriptor(implicit_ard);
    deallocateDescriptor(implicit_apd);
    deallocateDescriptor(implicit_ird);
    deallocateDescriptor(implicit_ipd);
}

std::shared_ptr<Descriptor> Statement::allocateDescriptor() {
    auto & desc = getParent().allocateChild<Descriptor>();
    return desc.shared_from_this();
}

void Statement::deallocateDescriptor(std::shared_ptr<Descriptor> & desc) {
    if (desc) {
        desc->deallocateSelf();
        desc.reset();
    }
}

std::string Statement::escapeParameterString(std::string_view in)
{
    std::string out{};
    out.reserve(in.size());

    for (auto it = in.begin(); it != in.end(); ++it) {
        switch (*it) {
            case '\\':
            case '\n':
            case '\t':
                out.push_back('\\');
                break;
        }
        out.push_back(*it);
    }

    return out;
}

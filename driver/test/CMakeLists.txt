# On Linux and macOS, curl uses the OpenSSL that contrib/openssl-cmake builds (on Windows, Schannel).
# openssl_ut.cpp checks that library against these values from contrib/openssl and contrib/openssl-cmake.
if (OS_LINUX OR OS_DARWIN)
    file (STRINGS "${PROJECT_SOURCE_DIR}/contrib/openssl/VERSION.dat" _openssl_ut_lines REGEX "^[A-Z_]+=")
    foreach (_openssl_ut_line IN LISTS _openssl_ut_lines)
        if (_openssl_ut_line MATCHES "^([A-Z_]+)=\"?([^\"]*)\"?$")
            set (_openssl_ut_${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
        endif ()
    endforeach ()

    # The OPENSSL_NO_* macros of the build: the generated configuration.h, and the definitions of
    # contrib/openssl-cmake and of its targets.
    file (STRINGS "${PROJECT_SOURCE_DIR}/contrib/openssl-cmake/common/include/openssl/configuration.h"
        _openssl_ut_lines REGEX "^#[ \t]*define[ \t]+OPENSSL_NO_")
    get_directory_property (_openssl_ut_definitions DIRECTORY "${PROJECT_SOURCE_DIR}/contrib/openssl-cmake" COMPILE_DEFINITIONS)
    get_target_property (_openssl_ut_crypto_definitions crypto COMPILE_DEFINITIONS)
    get_target_property (_openssl_ut_ssl_definitions ssl COMPILE_DEFINITIONS)
    set (_openssl_ut_no_features)
    foreach (_openssl_ut_item IN LISTS
            _openssl_ut_lines _openssl_ut_definitions _openssl_ut_crypto_definitions _openssl_ut_ssl_definitions)
        if (_openssl_ut_item MATCHES "^(#[ \t]*define[ \t]+)?OPENSSL_NO_([A-Z0-9_]+)")
            list (APPEND _openssl_ut_no_features ${CMAKE_MATCH_2})
        endif ()
    endforeach ()
    list (REMOVE_DUPLICATES _openssl_ut_no_features)
    list (SORT _openssl_ut_no_features)
    list (JOIN _openssl_ut_no_features " " _openssl_ut_no_features)

    # The OPENSSL_NO_* macros that OpenSSL's Configure makes by default: for the features of `our %disabled`
    # (`"<name>" => "default"`) and the features that those disable in turn (the entries of `@disable_cascades`
    # with a quoted name and quoted names in the list), except the names that Configure makes no macro for (the
    # list next to `openssl_feature_defines`; a deprecated name there only gives a false failure). Empty if a part
    # of Configure or its end is not found (the end markers occur once after their start). Not here: features that
    # Configure disables by its target logic or by a conditional cascade (`sub { ... } => [...]`), and lists
    # written as `qw()`, an array or `grep()`.
    file (READ "${PROJECT_SOURCE_DIR}/contrib/openssl/Configure" _openssl_ut_configure)
    function (_openssl_ut_configure_part start end out)
        # From <start> to the first <end> after it, without the Perl comments. Empty if one of them is not found.
        set (_part)
        string (FIND "${_openssl_ut_configure}" "${start}" _begin)
        if (_begin GREATER -1)
            string (SUBSTRING "${_openssl_ut_configure}" ${_begin} -1 _rest)
            string (REGEX REPLACE "#[^\n]*" "" _rest "${_rest}")
            string (FIND "${_rest}" "${end}" _end)
            if (_end GREATER -1)
                string (SUBSTRING "${_rest}" 0 ${_end} _part)
            endif ()
        endif ()
        set (${out} "${_part}" PARENT_SCOPE)
    endfunction ()

    _openssl_ut_configure_part ("our %disabled = (" "\n                );" _openssl_ut_part)
    string (REGEX MATCHALL "\"[a-z0-9_+.-]+\"[ \t\n]*=>[ \t\n]*\"default\"" _openssl_ut_lines "${_openssl_ut_part}")
    set (_openssl_ut_default_features)
    foreach (_openssl_ut_item IN LISTS _openssl_ut_lines)
        string (REGEX REPLACE "^\"([^\"]+)\".*$" "\\1" _openssl_ut_item "${_openssl_ut_item}")
        list (APPEND _openssl_ut_default_features ${_openssl_ut_item})
    endforeach ()

    _openssl_ut_configure_part ("my @disable_cascades = (" "\n    );" _openssl_ut_part)
    string (REGEX MATCHALL "\"[a-z0-9_+.-]+\"[ \t\n]*=>[ \t\n]*\\[[^]]*\\]" _openssl_ut_lines "${_openssl_ut_part}")
    set (_openssl_ut_cascades)
    foreach (_openssl_ut_item IN LISTS _openssl_ut_lines)
        string (REGEX MATCHALL "\"[a-z0-9_+.-]+\"" _openssl_ut_names "${_openssl_ut_item}")
        string (REPLACE "\"" "" _openssl_ut_names "${_openssl_ut_names}")
        list (POP_FRONT _openssl_ut_names _openssl_ut_name)
        list (APPEND _openssl_ut_cascade_${_openssl_ut_name} ${_openssl_ut_names})
        list (APPEND _openssl_ut_cascades ${_openssl_ut_name})
    endforeach ()
    set (_openssl_ut_changed TRUE)
    while (_openssl_ut_changed)
        set (_openssl_ut_changed FALSE)
        foreach (_openssl_ut_item IN LISTS _openssl_ut_default_features)
            foreach (_openssl_ut_name IN LISTS _openssl_ut_cascade_${_openssl_ut_item})
                if (NOT _openssl_ut_name IN_LIST _openssl_ut_default_features)
                    list (APPEND _openssl_ut_default_features ${_openssl_ut_name})
                    set (_openssl_ut_changed TRUE)
                endif ()
            endforeach ()
        endforeach ()
    endwhile ()

    _openssl_ut_configure_part ("if (!grep { $what eq $_ } (" " )) {" _openssl_ut_part)
    string (REGEX MATCHALL "'[a-z0-9_+.-]+'" _openssl_ut_no_macro "${_openssl_ut_part}")
    string (REPLACE "'" "" _openssl_ut_no_macro "${_openssl_ut_no_macro}")

    set (_openssl_ut_no_by_default)
    if (_openssl_ut_default_features AND _openssl_ut_cascades AND _openssl_ut_no_macro)
        foreach (_openssl_ut_item IN LISTS _openssl_ut_default_features)
            if (NOT _openssl_ut_item IN_LIST _openssl_ut_no_macro)
                string (TOUPPER "${_openssl_ut_item}" _openssl_ut_item)
                string (REPLACE "-" "_" _openssl_ut_item "${_openssl_ut_item}")
                list (APPEND _openssl_ut_no_by_default ${_openssl_ut_item})
            endif ()
        endforeach ()
    endif ()
    list (SORT _openssl_ut_no_by_default)
    list (JOIN _openssl_ut_no_by_default " " _openssl_ut_no_by_default)

    # Run CMake again when these files change, so that the definitions below do not get stale.
    set_property (DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${PROJECT_SOURCE_DIR}/contrib/openssl/VERSION.dat"
        "${PROJECT_SOURCE_DIR}/contrib/openssl/Configure"
        "${PROJECT_SOURCE_DIR}/contrib/openssl-cmake/common/include/openssl/configuration.h"
    )

    if (OPENSSL_NO_ASM)
        set (_openssl_ut_no_asm 1)
    else ()
        set (_openssl_ut_no_asm 0)
    endif ()

    set (OPENSSL_UT_DEFINITIONS
        "CH_ODBC_TEST_OPENSSL_VERSION_MAJOR=${_openssl_ut_MAJOR}"
        "CH_ODBC_TEST_OPENSSL_VERSION_MINOR=${_openssl_ut_MINOR}"
        "CH_ODBC_TEST_OPENSSL_VERSION_PATCH=${_openssl_ut_PATCH}"
        "CH_ODBC_TEST_OPENSSL_PRE_RELEASE_TAG=\"${_openssl_ut_PRE_RELEASE_TAG}\""
        "CH_ODBC_TEST_OPENSSL_BUILD_METADATA=\"${_openssl_ut_BUILD_METADATA}\""
        "CH_ODBC_TEST_OPENSSL_RELEASE_DATE=\"${_openssl_ut_RELEASE_DATE}\""
        "CH_ODBC_TEST_OPENSSL_NO_FEATURES=\"${_openssl_ut_no_features}\""
        "CH_ODBC_TEST_OPENSSL_NO_BY_DEFAULT=\"${_openssl_ut_no_by_default}\""
        # -DOPENSSL_NO_ASM=ON: the portable C code was requested.
        "CH_ODBC_TEST_OPENSSL_NO_ASM_REQUESTED=${_openssl_ut_no_asm}"
    )
endif ()

function (declare_odbc_test_targets libname UNICODE)
    if (UNICODE)
        set (WIDECHAR_SUFFIX w)
    else ()
        set (WIDECHAR_SUFFIX)
    endif ()

    add_executable (${libname}-ut
        gtest_main.cpp
        gtest_env.h
        gtest_env.cpp
        common_utils.h
        utils_ut.cpp
        curl_ut.cpp
        escape_sequences_ut.cpp
        lexer_ut.cpp
        AttributeContainer_ut.cpp
        type_conversion_ut.cpp
        buffer_filling_ut.cpp
        connection_string_ut.cpp
        connection_ut.cpp
        performance_ut.cpp
        statement_parameter_binding_ut.cpp
        type_info_ut.cpp
        type_mapping_ut.cpp
        utf_convert_ut.cpp
        api_errors_ut.cpp
    )

    if (CH_ODBC_ENABLE_CODE_COVERAGE)
        target_compile_options(${libname}-ut PRIVATE -fprofile-instr-generate -fcoverage-mapping)
        target_link_options(${libname}-ut PRIVATE -fprofile-instr-generate -fcoverage-mapping)
    endif()

    target_link_libraries (${libname}-ut
        PRIVATE ${libname}-impl
        PRIVATE gtest
    )

    if (OS_LINUX OR OS_DARWIN)
        target_sources (${libname}-ut PRIVATE openssl_ut.cpp)
        target_link_libraries (${libname}-ut PRIVATE OpenSSL::SSL OpenSSL::Crypto)
        target_compile_definitions (${libname}-ut PRIVATE ${OPENSSL_UT_DEFINITIONS})
    endif ()

    add_test (NAME ${libname}-ut COMMAND ${libname}-ut)

    add_executable (${libname}-load-ut
        load_ut.cpp
    )

    target_link_libraries (${libname}-load-ut
        PRIVATE Poco::Foundation
        PRIVATE Threads::Threads
    )
    if (OS_DARWIN OR OS_LINUX)
        target_link_libraries (${libname}-load-ut
            PRIVATE ch_contrib::unixodbc
        )
    elseif (OS_WINDOWS)
        target_link_libraries (${libname}-load-ut
            PRIVATE ODBC::App
        )
    endif()

    target_include_directories (${libname}-load-ut
        PRIVATE ${PROJECT_BINARY_DIR}
        PRIVATE ${PROJECT_SOURCE_DIR}
    )

    if (UNICODE)
        target_compile_definitions (${libname}-load-ut
            PUBLIC UNICODE
            PUBLIC _UNICODE
        )
    endif ()

    add_test (NAME "${libname}-load-ut" COMMAND ${libname}-load-ut $<TARGET_FILE:clickhouse-odbc>)
    add_test (NAME "${libname}-load-ut-w" COMMAND ${libname}-load-ut $<TARGET_FILE:clickhouse-odbcw>)

    add_executable (${libname}-client-it
        gtest_main.cpp
        gtest_env.h
        gtest_env.cpp
        common_utils.h
        client_utils.h
        client_test_base.h
        ${PROJECT_SOURCE_DIR}/driver/utils/type_info.cpp
        ${PROJECT_SOURCE_DIR}/driver/utils/conversion.h
        ${PROJECT_SOURCE_DIR}/driver/utils/conversion_std.h
        ${PROJECT_SOURCE_DIR}/driver/utils/utf_convert.h
        ${PROJECT_SOURCE_DIR}/driver/utils/conversion_icu.h
        misc_it.cpp
        datetime_it.cpp
        column_bindings_it.cpp
        statement_parameter_bindings_it.cpp
        statement_parameters_it.cpp
        performance_it.cpp
        type_info_it.cpp
        result_formats_it.cpp
        authentication_it.cpp
        error_handling_it.cpp
        scalar_functions_it.cpp
        sql_compatibility_settings_it.cpp
        utf_conversion_it.cpp
        connection_attributes_it.cpp
        cursor_api_it.cpp
        descriptors_it.cpp
        api_errors_it.cpp
    )

    if (CH_ODBC_ENABLE_CODE_COVERAGE)
        target_compile_options(${libname}-client-it PRIVATE -fprofile-instr-generate -fcoverage-mapping -fno-use-cxa-atexit)
        target_link_options(${libname}-client-it PRIVATE -fprofile-instr-generate -fcoverage-mapping -fno-use-cxa-atexit)
    endif()

    target_link_libraries (${libname}-client-it
        PRIVATE Poco::Foundation
        PRIVATE gtest
        PRIVATE gmock
        PRIVATE Threads::Threads
        PRIVATE ${libname}-impl
    )

    # The Driver Manager (and nanodbc) must be linked into the test executable only,
    # never into ${libname}-impl, which is also what the driver library is built from.
    if (OS_LINUX OR OS_DARWIN)
        target_link_libraries (${libname}-client-it PRIVATE ch_contrib::unixodbc ch_contrib::nanodbc)
    else()
        target_link_libraries (${libname}-client-it PRIVATE ODBC::App)
    endif()

    if (CH_ODBC_USE_ICU)
        target_include_directories (${libname}-client-it
            PUBLIC ch_contrib::icu
        )

        target_link_libraries (${libname}-client-it
            PUBLIC ch_contrib::icu
        )
    endif ()

    target_include_directories (${libname}-client-it
        PRIVATE ${PROJECT_BINARY_DIR}
        PRIVATE ${PROJECT_SOURCE_DIR}
    )

    if (UNICODE)
        target_compile_definitions (${libname}-client-it
            PUBLIC UNICODE
            PUBLIC _UNICODE
        )
    endif ()

    set(test_dsn_counter 0)
    foreach (test_dsn ${TEST_DSN_LIST})
        if (test_dsn)
            add_test (NAME ${libname}-client-it-dsn-${test_dsn_counter} COMMAND ${libname}-client-it "${test_dsn}")
            math (EXPR test_dsn_counter "${test_dsn_counter}+1")
        endif ()
    endforeach ()
    ############################## Networking Tests ################################

    set(networking-it-target ${libname}-networking-it)
    add_executable(${networking-it-target}
        networking_it.cpp
        http_server/TestHTTPServer.cpp
        http_server/TestHTTPServer.h

        ${PROJECT_SOURCE_DIR}/driver/utils/conversion.h
        ${PROJECT_SOURCE_DIR}/driver/utils/conversion_std.h
        ${PROJECT_SOURCE_DIR}/driver/utils/utf_convert.h
        ${PROJECT_SOURCE_DIR}/driver/utils/conversion_icu.h
        ${PROJECT_SOURCE_DIR}/driver/utils/conversion_context.h
        ${PROJECT_SOURCE_DIR}/driver/utils/conversion_context.cpp
        ${PROJECT_SOURCE_DIR}/driver/utils/unicode_converter.h
        ${PROJECT_SOURCE_DIR}/driver/utils/unicode_converter.cpp
    )

    target_include_directories(
        ${networking-it-target}
        SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/contrib/asio/asio/include
        PRIVATE ${PROJECT_SOURCE_DIR}
        PRIVATE ${PROJECT_BINARY_DIR}
    )

    target_link_libraries (${networking-it-target}
        PRIVATE GTest::gtest_main Threads::Threads ch_contrib::zstd

        # TODO(slabko): These things simply should not be here
        Poco::Foundation
    )

    if (OS_LINUX OR OS_DARWIN)
        target_link_libraries (${networking-it-target} PUBLIC ch_contrib::unixodbc ch_contrib::nanodbc)
    else()
        target_link_libraries (${networking-it-target} PUBLIC ODBC::App)
    endif()

    if (UNICODE)
        target_compile_definitions (${networking-it-target}
            PUBLIC UNICODE
            PUBLIC _UNICODE
        )
    endif ()

    if (CH_ODBC_USE_ICU)
        target_include_directories (${networking-it-target}
            PUBLIC ch_contrib::icu
        )

        target_link_libraries (${networking-it-target}
            PUBLIC ch_contrib::icu
        )
    endif ()

    add_test (NAME ${networking-it-target} COMMAND ${networking-it-target})

    ################################## TLS Tests ###################################

    # They need the TLS test server of test/docker-compose.tls.yml, see tls_it.cpp. Each case is a
    # ctest entry of its own, with the label `tls`.
    if (CH_ODBC_TEST_TLS)
        set(tls-it-target ${libname}-tls-it)
        add_executable(${tls-it-target}
            gtest_main.cpp
            gtest_env.h
            gtest_env.cpp
            common_utils.h
            client_utils.h
            client_test_base.h
            tls_it.cpp
        )

        if (CH_ODBC_ENABLE_CODE_COVERAGE)
            target_compile_options(${tls-it-target} PRIVATE -fprofile-instr-generate -fcoverage-mapping -fno-use-cxa-atexit)
            target_link_options(${tls-it-target} PRIVATE -fprofile-instr-generate -fcoverage-mapping -fno-use-cxa-atexit)
        endif()

        target_link_libraries (${tls-it-target}
            PRIVATE Poco::Foundation
            PRIVATE gtest
            PRIVATE gmock
            PRIVATE Threads::Threads
            PRIVATE ${libname}-impl
        )

        if (OS_LINUX OR OS_DARWIN)
            target_link_libraries (${tls-it-target} PRIVATE ch_contrib::unixodbc)
        else()
            target_link_libraries (${tls-it-target} PRIVATE ODBC::App)
        endif()

        if (CH_ODBC_USE_ICU)
            target_link_libraries (${tls-it-target} PUBLIC ch_contrib::icu)
        endif ()

        target_include_directories (${tls-it-target}
            PRIVATE ${PROJECT_BINARY_DIR}
            PRIVATE ${PROJECT_SOURCE_DIR}
        )

        # The tests connect with `Driver=<path of the driver library>`, with no DSN.
        target_compile_definitions (${tls-it-target} PRIVATE CH_ODBC_TLS_TEST_DRIVER="$<TARGET_FILE:${libname}>")
        add_dependencies (${tls-it-target} ${libname})

        if (UNICODE)
            target_compile_definitions (${tls-it-target}
                PUBLIC UNICODE
                PUBLIC _UNICODE
            )
        endif ()

        gtest_discover_tests (${tls-it-target}
            TEST_PREFIX "${tls-it-target}."
            DISCOVERY_MODE PRE_TEST
            NO_PRETTY_VALUES
            PROPERTIES LABELS tls
        )
    endif ()

    ################################################################################

    if (TARGET nanodbc
#        AND (
#            (NANODBC_ENABLE_UNICODE AND UNICODE) OR
#            (NOT NANODBC_ENABLE_UNICODE AND NOT UNICODE)
#        )
    )
        if (NANODBC_ENABLE_UNICODE)
            set (nanoname nanow)
        else ()
            set (nanoname nano)
        endif ()

        add_executable (${libname}-${nanoname}-it
            nano_it.cpp
            ${PROJECT_BINARY_DIR}/driver/platform/config_cmake${WIDECHAR_SUFFIX}.h
        )

        target_link_libraries (${libname}-${nanoname}-it
            PRIVATE nanodbc
        )

        target_include_directories (${libname}-${nanoname}-it
            PRIVATE ${PROJECT_BINARY_DIR} # for driver/platform/config_cmake${WIDECHAR_SUFFIX}.h
        )

        if (UNICODE)
            target_compile_definitions (${libname}-${nanoname}-it
                PUBLIC UNICODE
                PUBLIC _UNICODE
            )
        endif ()

        set(test_dsn_counter 0)
        foreach (test_dsn ${TEST_DSN_LIST})
            if (test_dsn)
                add_test (NAME ${libname}-${nanoname}-it-dsn-${test_dsn_counter} COMMAND ${libname}-${nanoname}-it "DSN=${test_dsn}")

                if (NOT (CMAKE_BUILD_TYPE_UC STREQUAL "TSAN" OR CMAKE_BUILD_TYPE_UC STREQUAL "ASAN" OR CMAKE_BUILD_TYPE_UC STREQUAL "MSAN"))
                    #TODO: add_test (NAME "${libname}-${nanoname}-valgrind-it-dsn-${test_dsn_counter} COMMAND valgrind -v --leak-check=full --show-leak-kinds=all $<TARGET_FILE:${libname}-${nanoname}-it> "DSN=${test_dsn}")
                endif ()

                # gdb -ex "catch throw" -ex run --args ./clickhouse-odbc-nano DSN=clickhouse_localhost_system

                math (EXPR test_dsn_counter "${test_dsn_counter}+1")
            endif ()
        endforeach ()
    endif ()
endfunction ()

declare_odbc_test_targets (clickhouse-odbc 0)
declare_odbc_test_targets (clickhouse-odbcw 1)




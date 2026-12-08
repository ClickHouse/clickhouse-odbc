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
        utf_convert_ut.cpp
    )

    if (CH_ODBC_ENABLE_CODE_COVERAGE)
        target_compile_options(${libname}-ut PRIVATE -fprofile-instr-generate -fcoverage-mapping)
        target_link_options(${libname}-ut PRIVATE -fprofile-instr-generate -fcoverage-mapping)
    endif()

    target_link_libraries (${libname}-ut
        PRIVATE ${libname}-impl
        PRIVATE gtest
    )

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
        authentication_it.cpp
        error_handling_it.cpp
        scalar_functions_it.cpp
        sql_compatibility_settings_it.cpp
        utf_conversion_it.cpp
        connection_attributes_it.cpp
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




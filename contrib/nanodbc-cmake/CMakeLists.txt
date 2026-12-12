if (OS_DARWIN OR OS_LINUX)
    if (NOT TARGET ch_contrib::unixodbc)
        message(FATAL_ERROR "Configuration error: unixodbc is not a target")
    endif()

    set (LIBRARY_DIR "${CMAKE_SOURCE_DIR}/contrib/nanodbc")

    set (SRCS
        "${LIBRARY_DIR}/nanodbc/nanodbc.cpp"
    )

    add_library(_nanodbc ${SRCS})
    target_link_libraries(_nanodbc PUBLIC ch_contrib::unixodbc)
    target_include_directories(_nanodbc SYSTEM PUBLIC "${LIBRARY_DIR}/")
    add_library(ch_contrib::nanodbc ALIAS _nanodbc)

elseif (OS_WINDOWS)
    set (LIBRARY_DIR "${CMAKE_SOURCE_DIR}/contrib/nanodbc")
    set (SRCS
        "${LIBRARY_DIR}/nanodbc/nanodbc.cpp"
    )

    add_library(_nanodbc ${SRCS})
    # nanodbc is an ODBC application library: it links the Driver Manager (odbc32).
    target_link_libraries(_nanodbc PUBLIC ODBC::App)
    target_include_directories(_nanodbc SYSTEM PUBLIC "${LIBRARY_DIR}/")
    add_library(ch_contrib::nanodbc ALIAS _nanodbc)
endif()

if (TARGET _nanodbc)
    # Size the bound buffers of (N)CHAR and (N)VARCHAR columns at 4 bytes for each
    # character of the column size, so that multi-byte UTF-8 values fit (nanodbc#219).
    target_compile_definitions(_nanodbc PRIVATE NANODBC_OVERALLOCATE_CHAR)
endif()

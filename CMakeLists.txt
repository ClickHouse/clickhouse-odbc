cmake_minimum_required (VERSION 3.13.5)

if(POLICY CMP0091)
  cmake_policy(SET CMP0091 NEW)
endif()

# Link the C/C++ runtime statically on MSVC (/MT instead of /MD), so that the driver DLL
# does not require the Visual C++ Redistributable to be installed on the target machine.
# The ODBC API is a pure C interface and no CRT-owned resources cross the DLL boundary,
# so a private CRT instance inside the driver is safe.
#
# With CMP0091 set to NEW the runtime is selected by this variable (which initializes the
# MSVC_RUNTIME_LIBRARY property of every target, including the bundled third parties),
# and /MD is no longer present in CMAKE_<LANG>_FLAGS_<CONFIG>. It must be set before project().
set (CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set (CMAKE_MODULE_PATH_orig ${CMAKE_MODULE_PATH})
set (CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Modules")
include (cmake/prevent_in_source_builds.cmake)
# The oldest macOS that the driver supports. The libc++ headers of the SDKs do not agree
# on the float and double std::to_chars: the MacOSX15.sdk of the Homebrew bottle runners
# has it from macOS 13.4, the SDKs 15.0 to 15.5, 26 and 27 from macOS 13.3.
# A target from -DCMAKE_OSX_DEPLOYMENT_TARGET or from the MACOSX_DEPLOYMENT_TARGET
# environment variable wins (project() reads the environment variable), so a
# package manager such as Homebrew can build for its own macOS version.
if (NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET AND NOT DEFINED ENV{MACOSX_DEPLOYMENT_TARGET})
    set (CMAKE_OSX_DEPLOYMENT_TARGET "13.4" CACHE STRING "Minimum macOS version")
endif ()

project (
    clickhouse-odbc
    VERSION 1.7.0
    DESCRIPTION "The official ODBC driver implementation for accessing ClickHouse as a data source."
    HOMEPAGE_URL "https://github.com/ClickHouse/clickhouse-odbc"
    LANGUAGES C CXX
)

# Releases use a three-part version (X.Y.Z), which leaves the tweak part empty. The Windows version
# resource (driver/platform/win/resource.rc) needs four numbers, so the tweak part defaults to 0.
if ("${PROJECT_VERSION_TWEAK}" STREQUAL "")
    set (PROJECT_VERSION_TWEAK 0)
endif ()

include (cmake/version.cmake)
set (CH_ODBC_RELEASE_TAG "" CACHE STRING "The tag of the GitHub Release that this build is for (see cmake/version.cmake)")
ch_odbc_version_suffix_from_tag ("${PROJECT_VERSION}" "${CH_ODBC_RELEASE_TAG}" CH_ODBC_VERSION_SUFFIX)
set (CH_ODBC_VERSION_STRING "${PROJECT_VERSION}${CH_ODBC_VERSION_SUFFIX}" CACHE INTERNAL "The driver version that users see")
message (STATUS "Driver version: ${CH_ODBC_VERSION_STRING}")

set (CMAKE_C_STANDARD 11)
set (CMAKE_C_STANDARD_REQUIRED 1)

set (CMAKE_CXX_STANDARD 23)
set (CMAKE_CXX_EXTENSIONS 0)
set (CMAKE_CXX_STANDARD_REQUIRED 1)

set (CMAKE_POSITION_INDEPENDENT_CODE 1)

set_property (GLOBAL PROPERTY USE_FOLDERS 1)
set (CMAKE_BUILD_COLOR_MAKEFILE 1)
set (CMAKE_INSTALL_DEFAULT_COMPONENT_NAME ANSIDriver)

if (NOT CMAKE_BUILD_TYPE)
    set (CMAKE_BUILD_TYPE "RelWithDebInfo")
endif ()

if (NOT CMAKE_CONFIGURATION_TYPES)
    set (CMAKE_CONFIGURATION_TYPES "${CMAKE_BUILD_TYPE}")
endif ()

message (STATUS "CMAKE_BUILD_TYPE: ${CMAKE_BUILD_TYPE}")


string (TOUPPER "${CMAKE_BUILD_TYPE}" CMAKE_BUILD_TYPE_UC)
string (TOUPPER "${CMAKE_CONFIGURATION_TYPES}" CMAKE_CONFIGURATION_TYPES_UC)

include(CMakeDependentOption)

include (cmake/os.cmake)
option(BUILD_TESTING "Build test targets" OFF)

# All third-party libraries are bundled (contrib/), built as static libraries and linked
# into the driver. Some of them (OpenSSL, Poco) read BUILD_SHARED_LIBS, so force it off.
set (BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

option (CH_ODBC_ALLOW_UNSAFE_DISPATCH "Allow unchecked handle dispatching (may slightly increase performance in some scenarios)" ON)
option (CH_ODBC_ENABLE_INSTALL "Enable install targets (required for packaging)" ON)
cmake_dependent_option (CH_ODBC_ENABLE_TESTING "Enable test targets" ON "BUILD_TESTING" OFF)
cmake_dependent_option (CH_ODBC_TEST_TLS "Enable the TLS integration tests (they need the TLS test server of test/docker-compose.tls.yml)" OFF "CH_ODBC_ENABLE_TESTING" OFF)
option (CH_ODBC_ENABLE_CODE_COVERAGE "Enable Code Coverage" OFF)

set (CH_ODBC_DEFAULT_DSN_ANSI "ClickHouse DSN (ANSI)" CACHE STRING "Default ANSI DSN name")
set (CH_ODBC_DEFAULT_DSN_UNICODE "ClickHouse DSN (Unicode)" CACHE STRING "Default Unicode DSN name")

if (MSVC)
    # This default encoding mode will be overriden by UNICODE, in the corresponding cases.
    #add_compile_definitions (SBCS _SBCS)
    set (CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /Zc:__cplusplus")
endif ()

include (cmake/arch.cmake)
include (cmake/sanitize.cmake)

include (GNUInstallDirs)

find_package(Threads REQUIRED)

add_library(global-group INTERFACE)
link_libraries(global-group)

if (OS_LINUX AND NOT SANITIZE)
    # The driver is dlopen()'ed into arbitrary host processes, so it must not depend on
    # the host's libstdc++/libgcc_s version. Link the C++ runtime statically instead.
    # The version script applied to the driver library (see driver/CMakeLists.txt) hides
    # all non-ODBC symbols, so the embedded runtime cannot clash with the host's own copy.
    #
    # Sanitizer builds are exempt and use the shared system runtime instead: they are never
    # distributed, and the sanitizer-instrumented test executables export their symbols
    # (--export-dynamic), so a second, static copy of the runtime in the driver would be
    # partially interposed by the one in the executable, breaking exception unwinding.
    include (CheckCXXSourceCompiles)
    set (CMAKE_REQUIRED_FLAGS "-static-libstdc++ -static-libgcc")
    check_cxx_source_compiles ("#include <string>\nint main() { return std::string(\"x\").size() - 1; }"
        CH_ODBC_HAVE_STATIC_CXX_RUNTIME)
    unset (CMAKE_REQUIRED_FLAGS)
    if (NOT CH_ODBC_HAVE_STATIC_CXX_RUNTIME)
        message (FATAL_ERROR "Static libstdc++/libgcc is required to build the driver "
                             "(on Fedora/RHEL install the libstdc++-static package)")
    endif ()
    target_link_options (global-group INTERFACE -static-libstdc++ -static-libgcc)
endif ()

# Make sure that all optimized builds have NDEBUG macro set.
foreach (config Release RelWithDebInfo MinSizeRel)
    foreach (lang CMAKE_C_FLAGS CMAKE_CXX_FLAGS)
        string (TOUPPER "${config}" config_uc)
        set (var "${lang}_${config_uc}")
        set (${var} "${${var}} -DNDEBUG")
    endforeach ()
endforeach ()

# Set BUILD_TYPE_* macro for each of build types.
foreach (config Debug Release RelWithDebInfo MinSizeRel)
    foreach (lang CMAKE_C_FLAGS CMAKE_CXX_FLAGS)
        string (TOUPPER "${config}" config_uc)
        set (var "${lang}_${config_uc}")
        set (${var} "${${var}} -DBUILD_TYPE_${config_uc}")
    endforeach ()
endforeach ()

# Fallback for CMake < 3.15, where CMP0091 does not exist and the runtime selection lives
# in the per-config flags. See CMAKE_MSVC_RUNTIME_LIBRARY at the top of this file.
if (CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND NOT POLICY CMP0091)
    foreach (config ${CMAKE_CONFIGURATION_TYPES_UC})
        foreach (lang CMAKE_C_FLAGS CMAKE_CXX_FLAGS)
            set (var "${lang}_${config}")
            string (REPLACE "/MD" "/MT" ${var} "${${var}}")
            string (REPLACE "-MD" "-MT" ${var} "${${var}}")
        endforeach ()
    endforeach ()
endif ()

if (WERROR)
    # Don't pollute CMAKE_CXX_FLAGS with -Werror as it will break some CMake checks.
    # Instead, adopt modern cmake usage requirement.
    # TODO: Set CMAKE_COMPILE_WARNING_AS_ERROR (cmake 3.24)
    target_compile_options(global-group INTERFACE "-Werror")
endif ()
if (OS_WINDOWS)
    find_package(ODBC REQUIRED)
endif()

# Must be set before the bundled third parties are added, so that their symbols are
# compiled with hidden visibility too. In particular, the unixODBC Driver Manager that
# the driver links for odbcinst defines its own SQL* functions, and those must not
# leak out of the driver library, where the version script would otherwise export them.
set (CMAKE_C_VISIBILITY_PRESET hidden)
set (CMAKE_CXX_VISIBILITY_PRESET hidden)
# Not in sanitizer builds: they link the C++ runtime dynamically, and Clang applies
# -fvisibility-inlines-hidden also to the members of the C++ runtime's explicitly instantiated
# templates (e.g. std::string). Wherever such a member is not inlined, the result is a hidden
# reference that cannot be resolved against the shared runtime ("hidden symbol ... isn't defined").
if (NOT SANITIZE)
    set (CMAKE_VISIBILITY_INLINES_HIDDEN 1)
endif ()

add_subdirectory (contrib EXCLUDE_FROM_ALL)

add_subdirectory(contrib/poco)


if (CH_ODBC_ENABLE_TESTING)
    include (CTest)
    enable_testing ()
    include (GoogleTest)
    add_subdirectory (test/cmake)

    if (NOT TEST_DSN_LIST)
        set (TEST_DSN_LIST "${CH_ODBC_DEFAULT_DSN_ANSI};${CH_ODBC_DEFAULT_DSN_UNICODE}")
    endif ()
endif ()

foreach (config ${CMAKE_CONFIGURATION_TYPES_UC})
    set (CMAKE_${config}_POSTFIX "" CACHE STRING "" FORCE) # Don't append "d" or "md" to output lib name
endforeach ()

include (cmake/packages.cmake)

include (CheckIPOSupported)
check_ipo_supported (RESULT ipo_supported LANGUAGES C CXX)
if (ipo_supported)
    if (NOT DEFINED CMAKE_INTERPROCEDURAL_OPTIMIZATION) # respect value prodivided by user
        set (CMAKE_INTERPROCEDURAL_OPTIMIZATION 1)
        set (CMAKE_INTERPROCEDURAL_OPTIMIZATION_DEBUG 0)
    endif ()
endif ()

add_subdirectory (driver)


if (CH_ODBC_ENABLE_INSTALL)
    if (NOT WIN32)
        install (
            FILES packaging/odbcinst.ini.sample packaging/odbc.ini.sample
            DESTINATION ${CMAKE_INSTALL_DOCDIR}/config
            COMPONENT Documentation
        )
    endif ()

    install(
        FILES packaging/clickhouse-odbc.tdc.sample
        DESTINATION ${CMAKE_INSTALL_DOCDIR}/config
        COMPONENT Documentation
    )

    include (CPackComponent)

    # Remove empty/irrelevant components, mostly brought by third-party projects.
    get_cmake_property (CPACK_COMPONENTS_ALL COMPONENTS)
    list (REMOVE_ITEM CPACK_COMPONENTS_ALL "Devel" "clickhouse")

    cpack_add_component_group (ANSIGroup
        DISPLAY_NAME "ANSI ${ARCH_BITS}-bit Driver"
        DESCRIPTION "ClickHouse ODBC Driver (ANSI, ${ARCH_BITS}-bit)"
        EXPANDED
    )

    cpack_add_component (ANSIDriver
        DISPLAY_NAME "Driver"
        DESCRIPTION "ClickHouse ODBC Driver (ANSI, ${ARCH_BITS}-bit)"
        REQUIRED
        GROUP ANSIGroup
    )

    cpack_add_component (ANSIDriverDebugSymbols
        DISPLAY_NAME "Debug symbols"
        DESCRIPTION "Debug symbols (PDB) for the Driver (ANSI, ${ARCH_BITS}-bit)"
        DISABLED
        DEPENDS ANSIDriver
        GROUP ANSIGroup
    )

    cpack_add_component_group (UnicodeGroup
        DISPLAY_NAME "Unicode ${ARCH_BITS}-bit Driver"
        DESCRIPTION "ClickHouse ODBC Driver (Unicode, ${ARCH_BITS}-bit)"
        EXPANDED
    )

    cpack_add_component (UnicodeDriver
        DISPLAY_NAME "Driver"
        DESCRIPTION "ClickHouse ODBC Driver (Unicode, ${ARCH_BITS}-bit)"
        DEPENDS ANSIDriver
        GROUP UnicodeGroup
    )

    cpack_add_component (UnicodeDriverDebugSymbols
        DISPLAY_NAME "Debug symbols"
        DESCRIPTION "Debug symbols (PDB) for Driver (Unicode, ${ARCH_BITS}-bit)"
        DISABLED
        DEPENDS UnicodeDriver
        GROUP UnicodeGroup
    )

    if (WIN32 AND NOT UNIX)
        set (CPACK_GENERATOR "ZIP;WIX")
    elseif (APPLE)
        set (CPACK_GENERATOR "TXZ")
    elseif (UNIX_RHEL OR UNIX_FEDORA OR UNIX_CENTOS)
        set (CPACK_GENERATOR "TGZ;TXZ;RPM")
    elseif (UNIX_DEBIAN OR UNIX_UBUNTU)
        set (CPACK_GENERATOR "TGZ;TXZ") # TODO: add DEB
    else ()
        set (CPACK_GENERATOR "TGZ")
    endif ()

    if (WIN32 AND NOT UNIX)
        set (CPACK_PACKAGE_INSTALL_DIRECTORY "${PROJECT_NAME}")
    else ()
        set (CPACK_PACKAGE_INSTALL_DIRECTORY "/usr/local")
    endif ()

    set (CPACK_PROJECT_CONFIG_FILE "${PROJECT_SOURCE_DIR}/CPackLists.txt")
    # Read by CPackLists.txt: the suffix of a BETA goes into the file names of the packages.
    set (CPACK_CH_ODBC_VERSION_SUFFIX "${CH_ODBC_VERSION_SUFFIX}")

    set (CPACK_PACKAGE_VENDOR "ClickHouse, Inc.")
    set (CPACK_PACKAGE_DESCRIPTION "The official ODBC driver implementation for accessing ClickHouse as a data source.")
    set (CPACK_PACKAGE_DESCRIPTION_SUMMARY "ClickHouse ODBC Driver (${ARCH_BITS}-bit)")
    set (CPACK_PACKAGE_DESCRIPTION_FILE "${PROJECT_SOURCE_DIR}/packaging/Readme.rtf")
    set (CPACK_RESOURCE_FILE_LICENSE "${PROJECT_SOURCE_DIR}/packaging/License.rtf")
    set (CPACK_PACKAGE_CHECKSUM "SHA256")
    set (CPACK_PACKAGE_RELOCATABLE ON)

    set (CPACK_RPM_COMPONENT_INSTALL OFF)
    set (CPACK_RPM_FILE_NAME RPM-DEFAULT)
    set (CPACK_RPM_PACKAGE_RELEASE_DIST ON)
    set (CPACK_RPM_PACKAGE_LICENSE "ASL 2.0")
    set (CPACK_RPM_PACKAGE_GROUP "Applications/Databases")
    set (CPACK_RPM_COMPRESSION_TYPE "gzip")
    set (CPACK_RPM_PACKAGE_DESCRIPTION "${CPACK_PACKAGE_DESCRIPTION}")
    set (CPACK_RPM_CHANGELOG_FILE "${PROJECT_SOURCE_DIR}/packaging/Changelog.txt")

    if ("${ODBC_PROVIDER}" STREQUAL "UnixODBC")
        set (CPACK_RPM_PACKAGE_REQUIRES "unixODBC")
    elseif ("${ODBC_PROVIDER}" STREQUAL "iODBC")
        set (CPACK_RPM_PACKAGE_REQUIRES "libiodbc")
    endif ()

    set (CPACK_RPM_DEBUGINFO_PACKAGE OFF)
    set (CPACK_RPM_PACKAGE_SOURCES OFF)

    set (CPACK_WIX_ROOT_FEATURE_TITLE "ClickHouse ODBC Driver")
    set (CPACK_WIX_ROOT_FEATURE_DESCRIPTION "${CPACK_PACKAGE_DESCRIPTION_SUMMARY}")
    set (CPACK_WIX_PATCH_FILE "${PROJECT_SOURCE_DIR}/packaging/RegConfig.patch.wxs")
    if ("${ARCH_BITS}" STREQUAL "32")
        set (CPACK_WIX_PRODUCT_GUID "9FCA44DB-6963-4EBF-87A6-279331C139EB")
        set (CPACK_WIX_UPGRADE_GUID "3C19591C-7FFC-461A-8828-611EDFBE0619")
    elseif ("${ARCH_BITS}" STREQUAL "64")
        set (CPACK_WIX_PRODUCT_GUID "D77FCBEA-C3A9-442C-8055-83CBDB57009B")
        set (CPACK_WIX_UPGRADE_GUID "B63A7326-E080-49E3-A963-8F5EFC2DDD65")
    endif ()

    include (CPack)
endif ()

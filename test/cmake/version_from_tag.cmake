# Runs ch_odbc_version_suffix_from_tag (cmake/version.cmake) for one case, as a CMake script:
#   cmake -DVERSION=<version> -DTAG=<tag> -DEXPECTED=<suffix> -P version_from_tag.cmake
# The script fails when the suffix is not EXPECTED. A tag that the function rejects stops the script
# with its error message; the test of such a case checks that message.

include ("${CMAKE_CURRENT_LIST_DIR}/../../cmake/version.cmake")

ch_odbc_version_suffix_from_tag ("${VERSION}" "${TAG}" suffix)
if (NOT "${suffix}" STREQUAL "${EXPECTED}")
    message (FATAL_ERROR "Tag '${TAG}' with version ${VERSION}: suffix '${suffix}', expected '${EXPECTED}'")
endif ()
message (STATUS "Tag '${TAG}' with version ${VERSION}: suffix '${suffix}'")

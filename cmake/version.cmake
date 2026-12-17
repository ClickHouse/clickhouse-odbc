# The version of the driver as users see it: PROJECT_VERSION, plus the suffix of a BETA.
#
# CH_ODBC_RELEASE_TAG is the tag of the GitHub Release that a build is for. The release workflows
# (Linux.yml, macOS.yml, WindowsSigning.yml) set it. Its form is:
#   v<PROJECT_VERSION>            a final release, for example v1.7.0: no suffix;
#   v<PROJECT_VERSION>-beta.<N>   a BETA, for example v1.7.0-beta.1: the suffix -beta.1;
#   test-<anything>               a tag to test the release workflows: no suffix.
# Any other tag stops the configuration, so that a release never builds from a commit with another
# version. The numeric version (FILEVERSION, the MSI version) has no suffix: both accept numbers only.

# Sets <result_var> to the suffix of the version for the release tag <tag> (empty for no suffix).
function (ch_odbc_version_suffix_from_tag version tag result_var)
    if ("${tag}" STREQUAL "" OR "${tag}" MATCHES "^test-")
        set (${result_var} "" PARENT_SCOPE)
        return ()
    endif ()
    string (REPLACE "." "\\." version_regex "${version}")
    if ("${tag}" MATCHES "^v${version_regex}(-beta\\.[1-9][0-9]*)?$")
        set (${result_var} "${CMAKE_MATCH_1}" PARENT_SCOPE)
    else ()
        message (FATAL_ERROR
            "The release tag '${tag}' does not match the version ${version} in CMakeLists.txt. "
            "Expected 'v${version}' or 'v${version}-beta.<N>'."
        )
    endif ()
endfunction ()

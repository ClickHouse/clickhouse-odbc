# Unit tests of the CMake logic. The names contain "-ut" so that the unit test steps of CI run them.

# ch_odbc_version_suffix_from_tag (cmake/version.cmake).
# Tags that it accepts: <name>|<version>|<tag>|<expected suffix>.
set (accepted_cases
    "final|1.7.0|v1.7.0|"
    "beta|1.7.0|v1.7.0-beta.1|-beta.1"
    "beta-two-digits|1.7.0|v1.7.0-beta.12|-beta.12"
    "no-tag|1.7.0||"
    "test-tag|1.7.0|test-release-artifacts|"
)
foreach (case IN LISTS accepted_cases)
    string (REPLACE "|" ";" fields "${case}")
    list (GET fields 0 name)
    list (GET fields 1 version)
    list (GET fields 2 tag)
    list (GET fields 3 expected)
    add_test (
        NAME version-from-tag-ut-${name}
        COMMAND ${CMAKE_COMMAND} -DVERSION=${version} -DTAG=${tag} -DEXPECTED=${expected}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/version_from_tag.cmake
    )
endforeach ()

# Tags that must stop the configuration: <name>|<version>|<tag>.
set (rejected_cases
    "other-version|1.7.0|v1.6.0"
    "other-version-beta|1.7.0|v1.7.1-beta.1"
    "no-v|1.7.0|1.7.0"
    "dot-not-escaped|1.7.0|v1x7x0"
    "rc-suffix|1.7.0|v1.7.0-rc.1"
    "beta-no-number|1.7.0|v1.7.0-beta"
    "beta-zero|1.7.0|v1.7.0-beta.0"
    "date-part|1.7.0|v1.7.0.20261215"
    "trailing-text|1.7.0|v1.7.0-beta.1x"
)
foreach (case IN LISTS rejected_cases)
    string (REPLACE "|" ";" fields "${case}")
    list (GET fields 0 name)
    list (GET fields 1 version)
    list (GET fields 2 tag)
    add_test (
        NAME version-from-tag-ut-rejects-${name}
        COMMAND ${CMAKE_COMMAND} -DVERSION=${version} -DTAG=${tag} -DEXPECTED=
            -P ${CMAKE_CURRENT_SOURCE_DIR}/version_from_tag.cmake
    )
    # With a pass expression, ctest checks the output only, not the exit code of the failed script.
    set_tests_properties (version-from-tag-ut-rejects-${name} PROPERTIES
        PASS_REGULAR_EXPRESSION "does not match the version"
    )
endforeach ()

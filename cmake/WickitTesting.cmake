# Test levels (docs/TESTING.md §14.5): every test gets labels from its name, so that ctest can run
# one level at a time (tools/build.ps1 -Tests quick|full|long):
#   unit          C++ unit tests, formats.table          (fast, no file written outside the build tree)
#   e2e           wickitprobe on generated samples, golden PNG comparison, CLI contract
#   registration  install / uninstall under a private HKCU test root, registry restored
#   fuzz          libFuzzer run of WICKIT_FUZZ_SECONDS seconds (20 by default, 3600 for the long level)
# plus one label per module (the part of the name before the first dot: legacy, raw, cli, core...).
#
# A fuzz test that DEPENDS on the e2e test writing its seed corpus gets that test as a fixture
# (FIXTURES_REQUIRED / FIXTURES_SETUP): `ctest -L fuzz` then runs the seeding test first instead of
# fuzzing an empty or stale corpus, and a failed seeding test skips the fuzzers that need it.
#
# Tests run in parallel (ctest -j): each registration test writes under its own
# HKCU\Software\WICKitTest-<name>-<pid> key and each test has its own work folder.

set(WICKIT_FUZZ_SECONDS 20 CACHE STRING "Duration of each fuzz test in seconds (libFuzzer -max_total_time)")
if(NOT WICKIT_FUZZ_SECONDS MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR "WICKIT_FUZZ_SECONDS must be a positive number of seconds, got '${WICKIT_FUZZ_SECONDS}'")
endif()

# Tests that are unit tests although their name does not end in ".unit".
set(_wickit_unit_tests core.registration formats.table cli.runtime pro.backends)

function(_wickit_collect_dirs dir out)
    set(dirs ${dir})
    get_property(subdirs DIRECTORY ${dir} PROPERTY SUBDIRECTORIES)
    foreach(sub IN LISTS subdirs)
        _wickit_collect_dirs(${sub} sub_dirs)
        list(APPEND dirs ${sub_dirs})
    endforeach()
    set(${out} ${dirs} PARENT_SCOPE)
endfunction()

# Call once, at the end of the top-level CMakeLists.txt, after every add_subdirectory.
function(wickit_finalize_tests)
    _wickit_collect_dirs(${PROJECT_SOURCE_DIR} dirs)
    math(EXPR fuzz_timeout "${WICKIT_FUZZ_SECONDS} + 300")
    foreach(dir IN LISTS dirs)
        get_property(tests DIRECTORY ${dir} PROPERTY TESTS)
        foreach(test IN LISTS tests)
            string(REGEX MATCH "^[^.]+" module "${test}")
            if(test MATCHES "\\.fuzz$")
                set(kind fuzz)
            elseif(test MATCHES "\\.unit$" OR test IN_LIST _wickit_unit_tests)
                set(kind unit)
            elseif(test MATCHES "registration")
                set(kind registration)
            else()
                set(kind e2e)
            endif()
            set_property(TEST ${test} DIRECTORY ${dir} APPEND PROPERTY LABELS ${kind} ${module})

            if(kind STREQUAL "fuzz")
                set_property(TEST ${test} DIRECTORY ${dir} PROPERTY TIMEOUT ${fuzz_timeout})
                get_property(deps TEST ${test} DIRECTORY ${dir} PROPERTY DEPENDS)
                foreach(dep IN LISTS deps)
                    set_property(TEST ${dep} DIRECTORY ${dir} PROPERTY FIXTURES_SETUP seed.${dep})
                    set_property(TEST ${test} DIRECTORY ${dir} APPEND PROPERTY FIXTURES_REQUIRED seed.${dep})
                endforeach()
            else()
                # A hung decoder must not block the run (the slowest e2e test takes about a minute).
                set_property(TEST ${test} DIRECTORY ${dir} PROPERTY TIMEOUT 900)
            endif()
        endforeach()
    endforeach()
endfunction()

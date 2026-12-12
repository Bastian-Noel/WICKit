cmake_minimum_required(VERSION 3.28)

include(cmake/WickitOptions.cmake)

project(WICKit
    VERSION 0.3.0
    DESCRIPTION "WIC codecs and Shell handlers for formats Windows does not support"
    LANGUAGES C CXX)

# No C++20 modules in the project: skip the per-file dependency scan.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

if(WICKIT_TESTS)
    # Before any add_subdirectory: modules declare their own tests.
    enable_testing()
    include(cmake/WickitTesting.cmake)
endif()

include(cmake/WickitCompilerFlags.cmake)
include(cmake/WickitFormats.cmake)

find_package(wil CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

add_subdirectory(core)
add_subdirectory(app/wickitprobe)
add_subdirectory(app/wickit)
add_subdirectory(app/wickitconvert)

foreach(module_dir IN LISTS WICKIT_ENABLED_MODULES)
    add_subdirectory(${module_dir})
endforeach()

if(WICKIT_TESTS)
    add_subdirectory(tests)
    # Labels (unit, e2e, registration, fuzz, module), timeouts and fuzz seed fixtures.
    wickit_finalize_tests()
endif()

message(STATUS "WICKit ${PROJECT_VERSION} (${WICKIT_ARCH})")
message(STATUS "  modules built       : ${WICKIT_ENABLED_MODULES}")
if(WICKIT_PENDING_MODULES)
    message(STATUS "  modules not written : ${WICKIT_PENDING_MODULES} (option ignored, see docs/PROGRESS.md)")
endif()
message(STATUS "  vcpkg features      : ${VCPKG_MANIFEST_FEATURES}")
message(STATUS "  ASan                : ${WICKIT_ASAN}")
if(WICKIT_TESTS)
    message(STATUS "  fuzz test duration  : ${WICKIT_FUZZ_SECONDS} s")
endif()

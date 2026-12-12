cmake_minimum_required(VERSION 3.28)

include(cmake/OmniOptions.cmake)

project(OmniCodec
    VERSION 0.1.0
    DESCRIPTION "WIC codecs and Shell handlers for formats Windows does not support"
    LANGUAGES C CXX)

# No C++20 modules in the project: skip the per-file dependency scan.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

if(OMNI_TESTS)
    # Before any add_subdirectory: modules declare their own tests.
    enable_testing()
    include(cmake/OmniTesting.cmake)
endif()

include(cmake/OmniCompilerFlags.cmake)
include(cmake/OmniFormats.cmake)

find_package(wil CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

add_subdirectory(core)
add_subdirectory(app/omniprobe)
add_subdirectory(app/omnicodec)
add_subdirectory(app/omniconvert)

foreach(module_dir IN LISTS OMNI_ENABLED_MODULES)
    add_subdirectory(${module_dir})
endforeach()

if(OMNI_TESTS)
    add_subdirectory(tests)
    # Labels (unit, e2e, registration, fuzz, module), timeouts and fuzz seed fixtures.
    omni_finalize_tests()
endif()

message(STATUS "OmniCodec ${PROJECT_VERSION} (${OMNI_ARCH})")
message(STATUS "  modules built       : ${OMNI_ENABLED_MODULES}")
if(OMNI_PENDING_MODULES)
    message(STATUS "  modules not written : ${OMNI_PENDING_MODULES} (option ignored, see docs/PROGRESS.md)")
endif()
message(STATUS "  vcpkg features      : ${VCPKG_MANIFEST_FEATURES}")
message(STATUS "  ASan                : ${OMNI_ASAN}")
if(OMNI_TESTS)
    message(STATUS "  fuzz test duration  : ${OMNI_FUZZ_SECONDS} s")
endif()

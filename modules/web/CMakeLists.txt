# img_web: WebP (libwebp), JPEG XL (libjxl), FLIF (libflif_dec, overlay port ports/libflif).
find_package(WebP CONFIG REQUIRED)

# The libjxl port installs no CMake package (pkg-config only): declare its static libraries here.
# Highway, Brotli and lcms2 are its dependencies, in the order the linker needs them.
find_package(hwy CONFIG REQUIRED)
find_package(unofficial-brotli CONFIG REQUIRED)
find_path(WICKIT_JXL_INCLUDE_DIR jxl/decode.h REQUIRED)
foreach(lib jxl jxl_cms jxl_threads lcms2)
    find_library(WICKIT_LIB_${lib} NAMES ${lib} REQUIRED)
endforeach()
add_library(wickit_libjxl INTERFACE)
target_include_directories(wickit_libjxl INTERFACE ${WICKIT_JXL_INCLUDE_DIR})
target_link_libraries(wickit_libjxl INTERFACE
    ${WICKIT_LIB_jxl} ${WICKIT_LIB_jxl_threads} ${WICKIT_LIB_jxl_cms} ${WICKIT_LIB_lcms2}
    hwy::hwy unofficial::brotli::brotlidec unofficial::brotli::brotlienc unofficial::brotli::brotlicommon)

# libflif: no CMake package either. flif_dec (Apache-2.0) goes into the DLL; flif (LGPL encoder)
# only into the test sample generator. Never both in one binary (same symbols).
find_path(WICKIT_FLIF_INCLUDE_DIR flif/flif_dec.h REQUIRED)
find_library(WICKIT_LIB_flif_dec NAMES flif_dec REQUIRED)
find_library(WICKIT_LIB_flif NAMES flif REQUIRED)

add_library(wickit_web_backends STATIC
    src/webp.cpp
    src/jxl.cpp
    src/flif.cpp
)
target_include_directories(wickit_web_backends PRIVATE ${WICKIT_FLIF_INCLUDE_DIR})
target_include_directories(wickit_web_backends PUBLIC include)
target_link_libraries(wickit_web_backends PUBLIC wickit::core PRIVATE WebP::webpdecoder WebP::webpdemux wickit_libjxl ${WICKIT_LIB_flif_dec})
wickit_target_defaults(wickit_web_backends)

add_library(img_web SHARED
    src/dllmain.cpp
    img_web.def
)
target_link_libraries(img_web PRIVATE wickit_web_backends wickit::formats)
wickit_target_defaults(img_web)

install(TARGETS img_web RUNTIME DESTINATION modules)

if(WICKIT_TESTS)
    # Encodes the test files with libwebp / libjxl (test only, not installed).
    add_executable(make_web_samples tests/make_web_samples.cpp)
    target_include_directories(make_web_samples PRIVATE ${WICKIT_FLIF_INCLUDE_DIR})
    target_link_libraries(make_web_samples PRIVATE WebP::webp WebP::libwebpmux wickit_libjxl ${WICKIT_LIB_flif} nlohmann_json::nlohmann_json)
    wickit_target_defaults(make_web_samples)

    add_test(NAME web.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_web.py
                $<TARGET_FILE:wickitprobe> $<TARGET_FILE:img_web> ${PROJECT_SOURCE_DIR}/formats.toml
                $<TARGET_FILE:make_web_samples> ${CMAKE_CURRENT_BINARY_DIR}/e2e_work)
endif()

if(WICKIT_FUZZERS)
    # regression: optional folder of former crashes (tests/regression/<name>), run first by the fuzz test and
    # alone, once each, by web.<name>.regression.unit.
    function(wickit_web_fuzzer name factory corpus)
        add_executable(fuzz_web_${name} ${PROJECT_SOURCE_DIR}/tests/fuzz/fuzz_backend.cpp)
        target_compile_definitions(fuzz_web_${name} PRIVATE WICKIT_FUZZ_BACKEND=${factory}
                                                           WICKIT_FUZZ_HEADER="web/backends.h")
        target_link_libraries(fuzz_web_${name} PRIVATE wickit_web_backends shlwapi)
        wickit_target_defaults(fuzz_web_${name})
        target_compile_options(fuzz_web_${name} PRIVATE /fsanitize=fuzzer)
        if(WICKIT_TESTS)
            add_test(NAME web.${name}.fuzz
                COMMAND fuzz_web_${name} -max_total_time=${WICKIT_FUZZ_SECONDS} -max_len=16384 -rss_limit_mb=2048 ${corpus} ${ARGN})
            set_tests_properties(web.${name}.fuzz PROPERTIES DEPENDS web.e2e)
            if(ARGN)
                add_test(NAME web.${name}.regression.unit
                    COMMAND fuzz_web_${name} -runs=0 -rss_limit_mb=2048 ${ARGN})
            endif()
        endif()
    endfunction()

    wickit_web_fuzzer(webp wickit::web::createWebpBackend ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/fuzz_webp)
    wickit_web_fuzzer(jxl wickit::web::createJxlBackend ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/fuzz_jxl)
    wickit_web_fuzzer(flif wickit::web::createFlifBackend ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/fuzz_flif
                    ${PROJECT_SOURCE_DIR}/tests/regression/flif)
endif()

if(WICKIT_TESTS)
    # Registration in a test root under HKCU (nothing written to the machine).
    add_test(NAME web.registration.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_web_registration.py
                $<TARGET_FILE:wickit> $<TARGET_FILE_DIR:img_web> ${PROJECT_SOURCE_DIR}/formats.toml
                $<TARGET_FILE:wickitprobe> ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/samples
                ${CMAKE_CURRENT_BINARY_DIR}/registration_work)
    set_tests_properties(web.registration.e2e PROPERTIES DEPENDS web.e2e)
endif()

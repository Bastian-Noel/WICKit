# img_raw: camera RAW files through LibRaw 0.22 (vcpkg port, static, used under CDDL-1.0;
# docs/DECISIONS.md 2026-12-10). The port is built without OpenMP and without dng-lossy
# (no libjpeg in LibRaw: lossy DNG is not supported, docs/notes/raw.md).
find_package(libraw CONFIG REQUIRED)

# Test corpus (raw.pixls.us, CC0), downloaded by tests/corpus/fetch_raw.ps1. Tests skip when absent.
set(WICKIT_RAW_CORPUS "${WICKIT_WORKSPACE}/donnees/corpus/raw" CACHE PATH "Camera RAW samples for the img_raw tests")

add_library(wickit_raw_backends STATIC
    src/container_meta.cpp
    src/libraw_stream.cpp
    src/raw_backend.cpp
)
target_include_directories(wickit_raw_backends PUBLIC include PRIVATE src)
target_link_libraries(wickit_raw_backends PUBLIC wickit::core PRIVATE libraw::raw_r)
wickit_target_defaults(wickit_raw_backends)

add_library(img_raw SHARED
    src/dllmain.cpp
    img_raw.def
)
target_link_libraries(img_raw PRIVATE wickit_raw_backends wickit::formats)
wickit_target_defaults(img_raw)

install(TARGETS img_raw RUNTIME DESTINATION modules)

if(WICKIT_TESTS)
    # Develops a file with LibRaw directly (reference pixels; test only, not installed).
    add_executable(raw_reference tests/raw_reference.cpp)
    target_include_directories(raw_reference PRIVATE src)
    target_link_libraries(raw_reference PRIVATE libraw::raw_r nlohmann_json::nlohmann_json WIL::WIL ole32 windowscodecs)
    wickit_target_defaults(raw_reference)

    add_test(NAME raw.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_raw.py
                $<TARGET_FILE:wickitprobe> $<TARGET_FILE:img_raw> ${PROJECT_SOURCE_DIR}/formats.toml
                $<TARGET_FILE:raw_reference> ${WICKIT_RAW_CORPUS} ${CMAKE_CURRENT_BINARY_DIR}/e2e_work)
    # Full development of ~10 files under ASan in Debug.
    # Exit 77: corpus absent, reported as skipped (tests/corpus/fetch_raw.ps1 downloads it).
    set_tests_properties(raw.e2e PROPERTIES TIMEOUT 1800 SKIP_RETURN_CODE 77)

    # Registration in a test root under HKCU (nothing written to the machine).
    add_test(NAME raw.registration.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_raw_registration.py
                $<TARGET_FILE:wickit> $<TARGET_FILE_DIR:img_raw> ${PROJECT_SOURCE_DIR}/formats.toml
                $<TARGET_FILE:wickitprobe> ${WICKIT_RAW_CORPUS} ${CMAKE_CURRENT_BINARY_DIR}/registration_work)
    set_tests_properties(raw.registration.e2e PROPERTIES DEPENDS raw.e2e SKIP_RETURN_CODE 77)
endif()

if(WICKIT_FUZZERS)
    # open + embedded thumbnail/preview + decode of small images (tests/fuzz_raw.cpp).
    add_executable(fuzz_raw tests/fuzz_raw.cpp)
    target_link_libraries(fuzz_raw PRIVATE wickit_raw_backends shlwapi)
    wickit_target_defaults(fuzz_raw)
    target_compile_options(fuzz_raw PRIVATE /fsanitize=fuzzer)
    if(WICKIT_TESTS)
        # Seeded by raw.e2e (headers of the corpus files, corrupt and truncated cases).
        add_test(NAME raw.fuzz
            COMMAND fuzz_raw -max_total_time=${WICKIT_FUZZ_SECONDS} -max_len=65536 -rss_limit_mb=2048 -timeout=30
                    ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/fuzz_raw)
        set_tests_properties(raw.fuzz PROPERTIES DEPENDS raw.e2e)
    endif()
endif()

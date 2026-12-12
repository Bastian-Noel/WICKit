# Backends as a static library: linked into the DLL and into the fuzzers.
add_library(wickit_legacy_backends STATIC
    src/pnm.cpp
    src/tga.cpp
    src/pcx.cpp
    src/xpm.cpp
)
target_include_directories(wickit_legacy_backends PUBLIC include)
target_link_libraries(wickit_legacy_backends PUBLIC wickit::core)
wickit_target_defaults(wickit_legacy_backends)

add_library(img_legacy SHARED
    src/dllmain.cpp
    img_legacy.def
)
target_link_libraries(img_legacy PRIVATE wickit_legacy_backends wickit::formats)
wickit_target_defaults(img_legacy)

install(TARGETS img_legacy RUNTIME DESTINATION modules)

if(WICKIT_TESTS)
    add_test(NAME legacy.pnm.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_legacy_pnm.py
                $<TARGET_FILE:wickitprobe> $<TARGET_FILE:img_legacy> ${PROJECT_SOURCE_DIR}/formats.toml
                ${CMAKE_CURRENT_BINARY_DIR}/pnm_work)
    add_test(NAME legacy.formats.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_legacy_formats.py
                $<TARGET_FILE:wickitprobe> $<TARGET_FILE:img_legacy> ${PROJECT_SOURCE_DIR}/formats.toml
                ${CMAKE_CURRENT_BINARY_DIR}/formats_work)
endif()

if(WICKIT_FUZZERS)
    # One libFuzzer harness per backend. The e2e tests write the seed corpora.
    function(wickit_legacy_fuzzer name factory corpus seed_test)
        add_executable(fuzz_legacy_${name} ${PROJECT_SOURCE_DIR}/tests/fuzz/fuzz_backend.cpp)
        target_compile_definitions(fuzz_legacy_${name} PRIVATE WICKIT_FUZZ_BACKEND=${factory}
                                                              WICKIT_FUZZ_HEADER="legacy/backends.h")
        target_link_libraries(fuzz_legacy_${name} PRIVATE wickit_legacy_backends shlwapi)
        wickit_target_defaults(fuzz_legacy_${name})
        target_compile_options(fuzz_legacy_${name} PRIVATE /fsanitize=fuzzer)
        if(WICKIT_TESTS)
            # Short run at every test pass (CLAUDE.md §14.1); long runs are done separately.
            add_test(NAME legacy.${name}.fuzz
                COMMAND fuzz_legacy_${name} -max_total_time=${WICKIT_FUZZ_SECONDS} -max_len=4096 -rss_limit_mb=2048 ${corpus})
            set_tests_properties(legacy.${name}.fuzz PROPERTIES DEPENDS ${seed_test})
        endif()
    endfunction()

    wickit_legacy_fuzzer(pnm wickit::legacy::createPnmBackend ${CMAKE_CURRENT_BINARY_DIR}/pnm_work/fuzz_corpus legacy.pnm.e2e)
    wickit_legacy_fuzzer(tga wickit::legacy::createTgaBackend ${CMAKE_CURRENT_BINARY_DIR}/formats_work/fuzz_tga legacy.formats.e2e)
    wickit_legacy_fuzzer(pcx wickit::legacy::createPcxBackend ${CMAKE_CURRENT_BINARY_DIR}/formats_work/fuzz_pcx legacy.formats.e2e)
    wickit_legacy_fuzzer(xpm wickit::legacy::createXpmBackend ${CMAKE_CURRENT_BINARY_DIR}/formats_work/fuzz_xpm legacy.formats.e2e)
endif()

if(WICKIT_TESTS)
    # Registration round trip in a test root under HKCU (nothing written to the machine).
    add_test(NAME legacy.registration.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_registration.py
                $<TARGET_FILE:wickit> $<TARGET_FILE_DIR:img_legacy> ${PROJECT_SOURCE_DIR}/formats.toml
                ${CMAKE_CURRENT_BINARY_DIR}/registration_work)
endif()

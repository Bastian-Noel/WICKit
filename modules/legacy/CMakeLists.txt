# Backends as a static library: linked into the DLL and into the fuzzers.
add_library(omni_legacy_backends STATIC
    src/pnm.cpp
    src/tga.cpp
    src/pcx.cpp
    src/xpm.cpp
)
target_include_directories(omni_legacy_backends PUBLIC include)
target_link_libraries(omni_legacy_backends PUBLIC omni::core)
omni_target_defaults(omni_legacy_backends)

add_library(img_legacy SHARED
    src/dllmain.cpp
    img_legacy.def
)
target_link_libraries(img_legacy PRIVATE omni_legacy_backends omni::formats)
omni_target_defaults(img_legacy)

install(TARGETS img_legacy RUNTIME DESTINATION modules)

if(OMNI_TESTS)
    add_test(NAME legacy.pnm.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_legacy_pnm.py
                $<TARGET_FILE:omniprobe> $<TARGET_FILE:img_legacy> ${PROJECT_SOURCE_DIR}/formats.toml
                ${CMAKE_CURRENT_BINARY_DIR}/pnm_work)
    add_test(NAME legacy.formats.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_legacy_formats.py
                $<TARGET_FILE:omniprobe> $<TARGET_FILE:img_legacy> ${PROJECT_SOURCE_DIR}/formats.toml
                ${CMAKE_CURRENT_BINARY_DIR}/formats_work)
endif()

if(OMNI_FUZZERS)
    # One libFuzzer harness per backend. The e2e tests write the seed corpora.
    function(omni_legacy_fuzzer name factory corpus seed_test)
        add_executable(fuzz_legacy_${name} ${PROJECT_SOURCE_DIR}/tests/fuzz/fuzz_backend.cpp)
        target_compile_definitions(fuzz_legacy_${name} PRIVATE OMNI_FUZZ_BACKEND=${factory}
                                                              OMNI_FUZZ_HEADER="legacy/backends.h")
        target_link_libraries(fuzz_legacy_${name} PRIVATE omni_legacy_backends shlwapi)
        omni_target_defaults(fuzz_legacy_${name})
        target_compile_options(fuzz_legacy_${name} PRIVATE /fsanitize=fuzzer)
        if(OMNI_TESTS)
            # Short run at every test pass (CLAUDE.md §14.1); long runs are done separately.
            add_test(NAME legacy.${name}.fuzz
                COMMAND fuzz_legacy_${name} -max_total_time=${OMNI_FUZZ_SECONDS} -max_len=4096 -rss_limit_mb=2048 ${corpus})
            set_tests_properties(legacy.${name}.fuzz PROPERTIES DEPENDS ${seed_test})
        endif()
    endfunction()

    omni_legacy_fuzzer(pnm omni::legacy::createPnmBackend ${CMAKE_CURRENT_BINARY_DIR}/pnm_work/fuzz_corpus legacy.pnm.e2e)
    omni_legacy_fuzzer(tga omni::legacy::createTgaBackend ${CMAKE_CURRENT_BINARY_DIR}/formats_work/fuzz_tga legacy.formats.e2e)
    omni_legacy_fuzzer(pcx omni::legacy::createPcxBackend ${CMAKE_CURRENT_BINARY_DIR}/formats_work/fuzz_pcx legacy.formats.e2e)
    omni_legacy_fuzzer(xpm omni::legacy::createXpmBackend ${CMAKE_CURRENT_BINARY_DIR}/formats_work/fuzz_xpm legacy.formats.e2e)
endif()

if(OMNI_TESTS)
    # Registration round trip in a test root under HKCU (nothing written to the machine).
    add_test(NAME legacy.registration.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_registration.py
                $<TARGET_FILE:omnicodec> $<TARGET_FILE_DIR:img_legacy> ${PROJECT_SOURCE_DIR}/formats.toml
                ${CMAKE_CURRENT_BINARY_DIR}/registration_work)
endif()

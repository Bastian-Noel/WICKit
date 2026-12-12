# img_layers: PSD/PSB (in-tree parser), OpenRaster and Krita (minizip-ng + libspng).
find_package(minizip-ng CONFIG REQUIRED)
find_package(SPNG CONFIG REQUIRED)
find_package(ZLIB REQUIRED)

set(WICKIT_SPNG_TARGET $<IF:$<TARGET_EXISTS:spng::spng>,spng::spng,spng::spng_static>)

add_library(wickit_layers_backends STATIC
    src/psd.cpp
    src/xcf.cpp
    src/zip_image.cpp
)
target_include_directories(wickit_layers_backends PUBLIC include)
target_link_libraries(wickit_layers_backends
    PUBLIC wickit::core
    PRIVATE MINIZIP::minizip-ng ${WICKIT_SPNG_TARGET} ZLIB::ZLIB windowscodecs shlwapi)
wickit_target_defaults(wickit_layers_backends)

add_library(img_layers SHARED
    src/dllmain.cpp
    img_layers.def
)
target_link_libraries(img_layers PRIVATE wickit_layers_backends wickit::formats)
wickit_target_defaults(img_layers)

install(TARGETS img_layers RUNTIME DESTINATION modules)

if(WICKIT_TESTS)
    # Writes the test files (PSD/PSB per specification, ORA/KRA zips) and the expected pixels.
    # Test only, not installed.
    add_executable(make_layers_samples tests/make_layers_samples.cpp)
    target_link_libraries(make_layers_samples PRIVATE
        ${WICKIT_SPNG_TARGET} ZLIB::ZLIB nlohmann_json::nlohmann_json WIL::WIL windowscodecs ole32)
    wickit_target_defaults(make_layers_samples)

    add_test(NAME layers.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_layers.py
                $<TARGET_FILE:wickitprobe> $<TARGET_FILE:img_layers> ${PROJECT_SOURCE_DIR}/formats.toml
                $<TARGET_FILE:make_layers_samples> ${CMAKE_CURRENT_BINARY_DIR}/e2e_work)

    # XCF: files written by an in-tree XCF writer, expected pixels from a reference compositor.
    add_executable(make_xcf_samples tests/make_xcf_samples.cpp)
    target_link_libraries(make_xcf_samples PRIVATE ZLIB::ZLIB nlohmann_json::nlohmann_json)
    wickit_target_defaults(make_xcf_samples)

    add_test(NAME layers.xcf.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_xcf.py
                $<TARGET_FILE:wickitprobe> $<TARGET_FILE:img_layers> ${PROJECT_SOURCE_DIR}/formats.toml
                $<TARGET_FILE:make_xcf_samples> ${CMAKE_CURRENT_BINARY_DIR}/e2e_work_xcf)

    # The KImageFormats test files (LGPL, read from the reference clone, not bundled): skipped when the
    # clone is missing.
    # Work folder (WICKIT_WORKSPACE, cmake/WickitOptions.cmake on main): <workspace>/donnees/reference.
    if(DEFINED WICKIT_WORKSPACE)
        set(_wickit_kif "${WICKIT_WORKSPACE}/donnees/reference/kimageformats")
    else()
        get_filename_component(_wickit_kif "${PROJECT_SOURCE_DIR}/../../donnees/reference/kimageformats" ABSOLUTE)
    endif()
    set(WICKIT_KIMAGEFORMATS_DIR "${_wickit_kif}" CACHE PATH
        "KImageFormats clone (reference/, never built) whose autotests/read/xcf files are compared")
    add_test(NAME layers.xcf.kimageformats
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_xcf_kimageformats.py
                $<TARGET_FILE:wickitprobe> $<TARGET_FILE:img_layers> ${PROJECT_SOURCE_DIR}/formats.toml
                ${WICKIT_KIMAGEFORMATS_DIR}/autotests/read/xcf ${CMAKE_CURRENT_BINARY_DIR}/kimageformats_xcf)
    set_tests_properties(layers.xcf.kimageformats PROPERTIES SKIP_RETURN_CODE 77)
endif()

if(WICKIT_FUZZERS)
    # One libFuzzer harness per backend, seeded by layers.e2e.
    function(wickit_layers_fuzzer name factory corpus)
        add_executable(fuzz_layers_${name} ${PROJECT_SOURCE_DIR}/tests/fuzz/fuzz_backend.cpp)
        target_compile_definitions(fuzz_layers_${name} PRIVATE WICKIT_FUZZ_BACKEND=${factory}
                                                              WICKIT_FUZZ_HEADER="layers/backends.h")
        target_link_libraries(fuzz_layers_${name} PRIVATE wickit_layers_backends shlwapi)
        wickit_target_defaults(fuzz_layers_${name})
        target_compile_options(fuzz_layers_${name} PRIVATE /fsanitize=fuzzer)
        if(WICKIT_TESTS)
            add_test(NAME layers.${name}.fuzz
                COMMAND fuzz_layers_${name} -max_total_time=${WICKIT_FUZZ_SECONDS} -max_len=16384 -rss_limit_mb=2048 ${corpus})
            set_tests_properties(layers.${name}.fuzz PROPERTIES DEPENDS layers.e2e)
        endif()
    endfunction()

    wickit_layers_fuzzer(psd wickit::layers::createPsdBackend ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/fuzz_psd)
    wickit_layers_fuzzer(ora wickit::layers::createOraBackend ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/fuzz_ora)
    wickit_layers_fuzzer(kra wickit::layers::createKraBackend ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/fuzz_kra)
    wickit_layers_fuzzer(xcf wickit::layers::createXcfBackend ${CMAKE_CURRENT_BINARY_DIR}/e2e_work_xcf/fuzz_xcf)
    if(WICKIT_TESTS)
        set_tests_properties(layers.xcf.fuzz PROPERTIES DEPENDS layers.xcf.e2e)
    endif()
endif()

if(WICKIT_TESTS)
    # Registration in a test root under HKCU (nothing written to the machine).
    add_test(NAME layers.registration.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_layers_registration.py
                $<TARGET_FILE:wickit> $<TARGET_FILE_DIR:img_layers> ${PROJECT_SOURCE_DIR}/formats.toml
                $<TARGET_FILE:wickitprobe> ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/samples
                ${CMAKE_CURRENT_BINARY_DIR}/e2e_work_xcf/samples ${CMAKE_CURRENT_BINARY_DIR}/registration_work)
    set_tests_properties(layers.registration.e2e PROPERTIES DEPENDS "layers.e2e;layers.xcf.e2e")
endif()

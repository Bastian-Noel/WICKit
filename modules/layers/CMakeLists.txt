# img_layers: PSD/PSB (in-tree parser), OpenRaster and Krita (minizip-ng + libspng).
find_package(minizip-ng CONFIG REQUIRED)
find_package(SPNG CONFIG REQUIRED)
find_package(ZLIB REQUIRED)

set(OMNI_SPNG_TARGET $<IF:$<TARGET_EXISTS:spng::spng>,spng::spng,spng::spng_static>)

add_library(omni_layers_backends STATIC
    src/psd.cpp
    src/xcf.cpp
    src/zip_image.cpp
)
target_include_directories(omni_layers_backends PUBLIC include)
target_link_libraries(omni_layers_backends
    PUBLIC omni::core
    PRIVATE MINIZIP::minizip-ng ${OMNI_SPNG_TARGET} ZLIB::ZLIB windowscodecs shlwapi)
omni_target_defaults(omni_layers_backends)

add_library(img_layers SHARED
    src/dllmain.cpp
    img_layers.def
)
target_link_libraries(img_layers PRIVATE omni_layers_backends omni::formats)
omni_target_defaults(img_layers)

install(TARGETS img_layers RUNTIME DESTINATION modules)

if(OMNI_TESTS)
    # Writes the test files (PSD/PSB per specification, ORA/KRA zips) and the expected pixels.
    # Test only, not installed.
    add_executable(make_layers_samples tests/make_layers_samples.cpp)
    target_link_libraries(make_layers_samples PRIVATE
        ${OMNI_SPNG_TARGET} ZLIB::ZLIB nlohmann_json::nlohmann_json WIL::WIL windowscodecs ole32)
    omni_target_defaults(make_layers_samples)

    add_test(NAME layers.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_layers.py
                $<TARGET_FILE:omniprobe> $<TARGET_FILE:img_layers> ${PROJECT_SOURCE_DIR}/formats.toml
                $<TARGET_FILE:make_layers_samples> ${CMAKE_CURRENT_BINARY_DIR}/e2e_work)

    # XCF: files written by an in-tree XCF writer, expected pixels from a reference compositor.
    add_executable(make_xcf_samples tests/make_xcf_samples.cpp)
    target_link_libraries(make_xcf_samples PRIVATE ZLIB::ZLIB nlohmann_json::nlohmann_json)
    omni_target_defaults(make_xcf_samples)

    add_test(NAME layers.xcf.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_xcf.py
                $<TARGET_FILE:omniprobe> $<TARGET_FILE:img_layers> ${PROJECT_SOURCE_DIR}/formats.toml
                $<TARGET_FILE:make_xcf_samples> ${CMAKE_CURRENT_BINARY_DIR}/e2e_work_xcf)

    # The KImageFormats test files (LGPL, read from the reference clone, not bundled): skipped when the
    # clone is missing.
    # Work folder (OMNI_WORKSPACE, cmake/OmniOptions.cmake on main): <workspace>/donnees/reference.
    if(DEFINED OMNI_WORKSPACE)
        set(_omni_kif "${OMNI_WORKSPACE}/donnees/reference/kimageformats")
    else()
        get_filename_component(_omni_kif "${PROJECT_SOURCE_DIR}/../../donnees/reference/kimageformats" ABSOLUTE)
    endif()
    set(OMNI_KIMAGEFORMATS_DIR "${_omni_kif}" CACHE PATH
        "KImageFormats clone (reference/, never built) whose autotests/read/xcf files are compared")
    add_test(NAME layers.xcf.kimageformats
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_xcf_kimageformats.py
                $<TARGET_FILE:omniprobe> $<TARGET_FILE:img_layers> ${PROJECT_SOURCE_DIR}/formats.toml
                ${OMNI_KIMAGEFORMATS_DIR}/autotests/read/xcf ${CMAKE_CURRENT_BINARY_DIR}/kimageformats_xcf)
    set_tests_properties(layers.xcf.kimageformats PROPERTIES SKIP_RETURN_CODE 77)
endif()

if(OMNI_FUZZERS)
    # One libFuzzer harness per backend, seeded by layers.e2e.
    function(omni_layers_fuzzer name factory corpus)
        add_executable(fuzz_layers_${name} ${PROJECT_SOURCE_DIR}/tests/fuzz/fuzz_backend.cpp)
        target_compile_definitions(fuzz_layers_${name} PRIVATE OMNI_FUZZ_BACKEND=${factory}
                                                              OMNI_FUZZ_HEADER="layers/backends.h")
        target_link_libraries(fuzz_layers_${name} PRIVATE omni_layers_backends shlwapi)
        omni_target_defaults(fuzz_layers_${name})
        target_compile_options(fuzz_layers_${name} PRIVATE /fsanitize=fuzzer)
        if(OMNI_TESTS)
            add_test(NAME layers.${name}.fuzz
                COMMAND fuzz_layers_${name} -max_total_time=${OMNI_FUZZ_SECONDS} -max_len=16384 -rss_limit_mb=2048 ${corpus})
            set_tests_properties(layers.${name}.fuzz PROPERTIES DEPENDS layers.e2e)
        endif()
    endfunction()

    omni_layers_fuzzer(psd omni::layers::createPsdBackend ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/fuzz_psd)
    omni_layers_fuzzer(ora omni::layers::createOraBackend ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/fuzz_ora)
    omni_layers_fuzzer(kra omni::layers::createKraBackend ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/fuzz_kra)
    omni_layers_fuzzer(xcf omni::layers::createXcfBackend ${CMAKE_CURRENT_BINARY_DIR}/e2e_work_xcf/fuzz_xcf)
    if(OMNI_TESTS)
        set_tests_properties(layers.xcf.fuzz PROPERTIES DEPENDS layers.xcf.e2e)
    endif()
endif()

if(OMNI_TESTS)
    # Registration in a test root under HKCU (nothing written to the machine).
    add_test(NAME layers.registration.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_layers_registration.py
                $<TARGET_FILE:omnicodec> $<TARGET_FILE_DIR:img_layers> ${PROJECT_SOURCE_DIR}/formats.toml
                $<TARGET_FILE:omniprobe> ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/samples
                ${CMAKE_CURRENT_BINARY_DIR}/e2e_work_xcf/samples ${CMAKE_CURRENT_BINARY_DIR}/registration_work)
    set_tests_properties(layers.registration.e2e PROPERTIES DEPENDS "layers.e2e;layers.xcf.e2e")
endif()

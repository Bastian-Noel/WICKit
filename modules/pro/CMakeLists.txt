# img_pro: Radiance HDR and DPX (own parsers), OpenEXR (OpenEXR 3.x), JPEG 2000 (OpenJPEG).
find_package(OpenEXR CONFIG REQUIRED)
find_package(OpenJPEG CONFIG REQUIRED)

add_library(omni_pro_backends STATIC
    src/hdr.cpp
    src/exr.cpp
    src/jpeg2000.cpp
    src/dpx.cpp
)
target_include_directories(omni_pro_backends PUBLIC include)
target_link_libraries(omni_pro_backends PUBLIC omni::core PRIVATE OpenEXR::OpenEXR openjp2)
omni_target_defaults(omni_pro_backends)

add_library(img_pro SHARED
    src/dllmain.cpp
    img_pro.def
)
target_link_libraries(img_pro PRIVATE omni_pro_backends omni::formats)
omni_target_defaults(img_pro)

install(TARGETS img_pro RUNTIME DESTINATION modules)

if(OMNI_TESTS)
    # Test files with known pixels (HDR/DPX written per spec, EXR/JPEG 2000 by the reference encoders).
    add_executable(make_pro_samples tests/make_pro_samples.cpp)
    target_link_libraries(make_pro_samples PRIVATE nlohmann_json::nlohmann_json OpenEXR::OpenEXR openjp2)
    omni_target_defaults(make_pro_samples)

    # Decodes through the DLL and dumps the native pixels (float / half / 16-bit values).
    add_executable(pro_dump tests/pro_dump.cpp)
    target_link_libraries(pro_dump PRIVATE omni::core shlwapi)
    omni_target_defaults(pro_dump)

    add_test(NAME pro.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_pro.py
                $<TARGET_FILE:omniprobe> $<TARGET_FILE:img_pro> ${PROJECT_SOURCE_DIR}/formats.toml
                $<TARGET_FILE:make_pro_samples> $<TARGET_FILE:pro_dump> ${CMAKE_CURRENT_BINARY_DIR}/e2e_work)

    # Backend options not reachable through WIC yet (JPEG 2000 reduce factor).
    add_executable(test_pro_backends tests/test_pro_backends.cpp)
    target_link_libraries(test_pro_backends PRIVATE omni_pro_backends shlwapi)
    omni_target_defaults(test_pro_backends)
    add_test(NAME pro.backends COMMAND test_pro_backends ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/samples)
    set_tests_properties(pro.backends PROPERTIES DEPENDS pro.e2e)
endif()

if(OMNI_FUZZERS)
    function(omni_pro_fuzzer name factory)
        add_executable(fuzz_pro_${name} ${PROJECT_SOURCE_DIR}/tests/fuzz/fuzz_backend.cpp)
        target_compile_definitions(fuzz_pro_${name} PRIVATE OMNI_FUZZ_BACKEND=${factory}
                                                           OMNI_FUZZ_HEADER="pro/backends.h")
        target_link_libraries(fuzz_pro_${name} PRIVATE omni_pro_backends shlwapi)
        omni_target_defaults(fuzz_pro_${name})
        target_compile_options(fuzz_pro_${name} PRIVATE /fsanitize=fuzzer)
        if(OMNI_TESTS)
            add_test(NAME pro.${name}.fuzz
                COMMAND fuzz_pro_${name} -max_total_time=${OMNI_FUZZ_SECONDS} -max_len=16384 -rss_limit_mb=2048
                        ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/fuzz_${name})
            set_tests_properties(pro.${name}.fuzz PROPERTIES DEPENDS pro.e2e)
        endif()
    endfunction()

    omni_pro_fuzzer(hdr omni::pro::createHdrBackend)
    omni_pro_fuzzer(exr omni::pro::createExrBackend)
    omni_pro_fuzzer(jp2 omni::pro::createJp2Backend)
    omni_pro_fuzzer(j2k omni::pro::createJ2kBackend)
    omni_pro_fuzzer(dpx omni::pro::createDpxBackend)
endif()

if(OMNI_TESTS)
    # Registration in a test root under HKCU (nothing written to the machine).
    add_test(NAME pro.registration.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_pro_registration.py
                $<TARGET_FILE:omnicodec> $<TARGET_FILE_DIR:img_pro> ${PROJECT_SOURCE_DIR}/formats.toml
                $<TARGET_FILE:omniprobe> ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/samples
                ${CMAKE_CURRENT_BINARY_DIR}/registration_work)
    set_tests_properties(pro.registration.e2e PROPERTIES DEPENDS pro.e2e)
endif()

# img_vector: SVG and SVGZ (resvg C API from the overlay port ports/resvg, zlib for SVGZ).
# EPS (Ghostscript worker) and AI (PDFium) are not written yet: implemented = false in formats.toml.
find_package(unofficial-resvg CONFIG REQUIRED)
find_package(ZLIB REQUIRED)

add_library(omni_vector_backends STATIC
    src/svg.cpp
)
target_include_directories(omni_vector_backends PUBLIC include)
target_link_libraries(omni_vector_backends PUBLIC omni::core PRIVATE unofficial::resvg::resvg ZLIB::ZLIB)
omni_target_defaults(omni_vector_backends)

# resvg.lib is Rust code built against the release static CRT (Rust ships no debug CRT build); its
# objects ask for libcmt. In Debug (/MTd) the debug CRT provides the same symbols: ignore libcmt.
function(omni_vector_link_fixups target)
    target_link_options(${target} PRIVATE $<$<CONFIG:Debug>:/NODEFAULTLIB:libcmt.lib>)
endfunction()

add_library(img_vector SHARED
    src/dllmain.cpp
    img_vector.def
)
target_link_libraries(img_vector PRIVATE omni_vector_backends omni::formats)
omni_target_defaults(img_vector)
omni_vector_link_fixups(img_vector)

install(TARGETS img_vector RUNTIME DESTINATION modules)

if(OMNI_TESTS)
    add_executable(test_vector tests/test_vector.cpp)
    target_link_libraries(test_vector PRIVATE omni_vector_backends ZLIB::ZLIB shlwapi)
    omni_target_defaults(test_vector)
    omni_vector_link_fixups(test_vector)
    add_test(NAME vector.unit COMMAND test_vector)

    # Samples are written by the test itself (SVG text, gzip for SVGZ).
    add_test(NAME vector.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_vector.py
                $<TARGET_FILE:omniprobe> $<TARGET_FILE:img_vector> ${PROJECT_SOURCE_DIR}/formats.toml
                ${CMAKE_CURRENT_BINARY_DIR}/e2e_work)
endif()

if(OMNI_FUZZERS)
    add_executable(fuzz_vector_svg ${PROJECT_SOURCE_DIR}/tests/fuzz/fuzz_backend.cpp)
    target_compile_definitions(fuzz_vector_svg PRIVATE OMNI_FUZZ_BACKEND=omni::vector::createSvgBackend
                                                       OMNI_FUZZ_HEADER="vector/backends.h")
    target_link_libraries(fuzz_vector_svg PRIVATE omni_vector_backends shlwapi)
    omni_target_defaults(fuzz_vector_svg)
    omni_vector_link_fixups(fuzz_vector_svg)
    target_compile_options(fuzz_vector_svg PRIVATE /fsanitize=fuzzer)
    if(OMNI_TESTS)
        add_test(NAME vector.svg.fuzz
            COMMAND fuzz_vector_svg -max_total_time=20 -max_len=16384 -rss_limit_mb=2048 -timeout=10
                    ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/fuzz_svg)
        set_tests_properties(vector.svg.fuzz PROPERTIES DEPENDS vector.e2e)
    endif()
endif()

if(OMNI_TESTS)
    # Registration in a test root under HKCU (nothing written to the machine).
    add_test(NAME vector.registration.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_vector_registration.py
                $<TARGET_FILE:omnicodec> $<TARGET_FILE_DIR:img_vector> ${PROJECT_SOURCE_DIR}/formats.toml
                $<TARGET_FILE:omniprobe> ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/samples
                ${CMAKE_CURRENT_BINARY_DIR}/registration_work)
    set_tests_properties(vector.registration.e2e PROPERTIES DEPENDS vector.e2e)
endif()

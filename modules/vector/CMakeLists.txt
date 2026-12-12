# img_vector: SVG and SVGZ (resvg C API from the overlay port ports/resvg, zlib for SVGZ), AI
# (pdfium.dll from the overlay port ports/pdfium-binaries, delay-loaded and loaded by full path next
# to the module, CLAUDE.md §4) and EPS / PostScript AI (Ghostscript, never linked: run by
# vector_worker.exe out of process, CLAUDE.md §3.2, §9; found on the machine, core/external_tools.h).
find_package(unofficial-resvg CONFIG REQUIRED)
find_package(unofficial-pdfium CONFIG REQUIRED)
find_package(ZLIB REQUIRED)

add_library(wickit_vector_backends STATIC
    src/svg.cpp
    src/ps_parse.cpp
    src/eps.cpp
    src/ai.cpp
    src/wic_image.cpp
    src/worker_client.cpp
)
target_include_directories(wickit_vector_backends PUBLIC include)
target_link_libraries(wickit_vector_backends
    PUBLIC wickit::core unofficial::pdfium::pdfium delayimp shlwapi
    PRIVATE unofficial::resvg::resvg ZLIB::ZLIB)
# Every binary that links the backends gets pdfium.dll delay-loaded (the hook is in ai.cpp).
target_link_options(wickit_vector_backends INTERFACE /DELAYLOAD:pdfium.dll)
wickit_target_defaults(wickit_vector_backends)

# Copies pdfium.dll next to a target's binary (build tree).
function(wickit_vector_runtime target)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:unofficial::pdfium::pdfium> $<TARGET_FILE_DIR:${target}>
        VERBATIM)
endfunction()

# resvg.lib is Rust code built against the release static CRT (Rust ships no debug CRT build); its
# objects ask for libcmt. In Debug (/MTd) the debug CRT provides the same symbols: ignore libcmt.
function(wickit_vector_link_fixups target)
    target_link_options(${target} PRIVATE $<$<CONFIG:Debug>:/NODEFAULTLIB:libcmt.lib>)
endfunction()

add_library(img_vector SHARED
    src/dllmain.cpp
    img_vector.def
)
target_link_libraries(img_vector PRIVATE wickit_vector_backends wickit::formats)
wickit_target_defaults(img_vector)
wickit_vector_link_fixups(img_vector)
wickit_vector_runtime(img_vector)

# Out-of-process Ghostscript runner (protocol: include/vector/worker_protocol.h).
add_executable(vector_worker worker/vector_worker.cpp)
target_include_directories(vector_worker PRIVATE include)
target_link_libraries(vector_worker PRIVATE WIL::WIL windowscodecs ole32 shlwapi)
wickit_target_defaults(vector_worker)
add_dependencies(img_vector vector_worker)

install(TARGETS img_vector vector_worker RUNTIME DESTINATION modules)
install(FILES $<TARGET_FILE:unofficial::pdfium::pdfium> DESTINATION modules)

if(WICKIT_TESTS)
    add_executable(test_vector tests/test_vector.cpp)
    target_link_libraries(test_vector PRIVATE wickit_vector_backends ZLIB::ZLIB shlwapi)
    wickit_target_defaults(test_vector)
    wickit_vector_link_fixups(test_vector)
    wickit_vector_runtime(test_vector)
    add_test(NAME vector.unit COMMAND test_vector)

    # EPS / AI parsers, worker and job limits with a fake Ghostscript (fake_gs.exe).
    add_executable(fake_gs tests/fake_gs.cpp)
    target_link_libraries(fake_gs PRIVATE WIL::WIL windowscodecs ole32 shlwapi)
    wickit_target_defaults(fake_gs)
    add_executable(test_vector_ps tests/test_vector_ps.cpp)
    target_link_libraries(test_vector_ps PRIVATE wickit_vector_backends)
    wickit_target_defaults(test_vector_ps)
    wickit_vector_link_fixups(test_vector_ps)
    wickit_vector_runtime(test_vector_ps)
    add_dependencies(test_vector_ps fake_gs vector_worker)
    add_test(NAME vector.ps.unit COMMAND test_vector_ps)

    # AI / EPS end to end: samples written by the script (previews encoded by make_vector_previews).
    add_executable(make_vector_previews tests/make_vector_previews.cpp)
    target_link_libraries(make_vector_previews PRIVATE WIL::WIL windowscodecs ole32 shlwapi)
    wickit_target_defaults(make_vector_previews)
    add_test(NAME vector.ps.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_vector_ps.py
                $<TARGET_FILE:wickitprobe> $<TARGET_FILE:img_vector> ${PROJECT_SOURCE_DIR}/formats.toml
                $<TARGET_FILE:make_vector_previews> ${CMAKE_CURRENT_BINARY_DIR}/e2e_ps_work)

    # Samples are written by the test itself (SVG text, gzip for SVGZ).
    add_test(NAME vector.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_vector.py
                $<TARGET_FILE:wickitprobe> $<TARGET_FILE:img_vector> ${PROJECT_SOURCE_DIR}/formats.toml
                ${CMAKE_CURRENT_BINARY_DIR}/e2e_work)
endif()

if(WICKIT_FUZZERS)
    add_executable(fuzz_vector_svg ${PROJECT_SOURCE_DIR}/tests/fuzz/fuzz_backend.cpp)
    target_compile_definitions(fuzz_vector_svg PRIVATE WICKIT_FUZZ_BACKEND=wickit::vector::createSvgBackend
                                                       WICKIT_FUZZ_HEADER="vector/backends.h")
    target_link_libraries(fuzz_vector_svg PRIVATE wickit_vector_backends shlwapi)
    wickit_target_defaults(fuzz_vector_svg)
    wickit_vector_link_fixups(fuzz_vector_svg)
    wickit_vector_runtime(fuzz_vector_svg)
    target_compile_options(fuzz_vector_svg PRIVATE /fsanitize=fuzzer)
    if(WICKIT_TESTS)
        add_test(NAME vector.svg.fuzz
            COMMAND fuzz_vector_svg -max_total_time=${WICKIT_FUZZ_SECONDS} -max_len=16384 -rss_limit_mb=2048 -timeout=10
                    ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/fuzz_svg)
        set_tests_properties(vector.svg.fuzz PROPERTIES DEPENDS vector.e2e)
    endif()

    # EPS and AI backends (open, embedded images, decode). Ghostscript is disabled
    # (WICKIT_GHOSTSCRIPT=none): the fuzzer never starts processes; EPS goes through the preview path.
    foreach(fmt eps ai)
        if(fmt STREQUAL "eps")
            set(factory wickit::vector::createEpsBackend)
        else()
            set(factory wickit::vector::createAiBackend)
        endif()
        add_executable(fuzz_vector_${fmt} ${PROJECT_SOURCE_DIR}/tests/fuzz/fuzz_backend.cpp)
        target_compile_definitions(fuzz_vector_${fmt} PRIVATE WICKIT_FUZZ_BACKEND=${factory}
                                                              WICKIT_FUZZ_HEADER="vector/backends.h")
        target_link_libraries(fuzz_vector_${fmt} PRIVATE wickit_vector_backends shlwapi)
        wickit_target_defaults(fuzz_vector_${fmt})
        wickit_vector_link_fixups(fuzz_vector_${fmt})
        wickit_vector_runtime(fuzz_vector_${fmt})
        target_compile_options(fuzz_vector_${fmt} PRIVATE /fsanitize=fuzzer)
        if(WICKIT_TESTS)
            add_test(NAME vector.${fmt}.fuzz
                COMMAND fuzz_vector_${fmt} -max_total_time=${WICKIT_FUZZ_SECONDS} -max_len=65536 -rss_limit_mb=2048 -timeout=10
                        ${CMAKE_CURRENT_BINARY_DIR}/e2e_ps_work/fuzz_${fmt})
            set_tests_properties(vector.${fmt}.fuzz PROPERTIES DEPENDS vector.ps.e2e
                                 ENVIRONMENT "WICKIT_GHOSTSCRIPT=none")
        endif()
    endforeach()

    add_executable(fuzz_vector_ps_parsers tests/fuzz_ps_parsers.cpp)
    target_link_libraries(fuzz_vector_ps_parsers PRIVATE wickit_vector_backends)
    wickit_target_defaults(fuzz_vector_ps_parsers)
    wickit_vector_link_fixups(fuzz_vector_ps_parsers)
    wickit_vector_runtime(fuzz_vector_ps_parsers)
    target_compile_options(fuzz_vector_ps_parsers PRIVATE /fsanitize=fuzzer)
    if(WICKIT_TESTS)
        add_test(NAME vector.ps_parsers.fuzz
            COMMAND fuzz_vector_ps_parsers -max_total_time=${WICKIT_FUZZ_SECONDS} -max_len=65536 -rss_limit_mb=2048 -timeout=10
                    ${CMAKE_CURRENT_BINARY_DIR}/e2e_ps_work/fuzz_parsers)
        set_tests_properties(vector.ps_parsers.fuzz PROPERTIES DEPENDS vector.ps.e2e)
    endif()
endif()

if(WICKIT_TESTS)
    # Registration in a test root under HKCU (nothing written to the machine).
    add_test(NAME vector.registration.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_vector_registration.py
                $<TARGET_FILE:wickit> $<TARGET_FILE_DIR:img_vector> ${PROJECT_SOURCE_DIR}/formats.toml
                $<TARGET_FILE:wickitprobe> ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/samples
                ${CMAKE_CURRENT_BINARY_DIR}/registration_work)
    set_tests_properties(vector.registration.e2e PROPERTIES DEPENDS vector.e2e)
endif()

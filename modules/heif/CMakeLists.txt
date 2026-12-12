# img_heif: HEIF family through libheif (overlay port ports/libheif, built as heif.dll: LGPL-3.0,
# docs/DECISIONS.md 2026-12-10). heif.dll is delay-loaded and resolved next to the module by full
# path (core/side_by_side); the AV1 decoder is the heif-dav1d.dll plugin, loaded the same way.
find_package(libheif CONFIG REQUIRED)

set(WICKIT_HEIF_PLUGIN_DIR "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/$<$<CONFIG:Debug>:debug/>plugins/libheif")

add_library(wickit_heif_backends STATIC
    src/heif.cpp
    src/library.cpp
    src/bpg.cpp
)
target_include_directories(wickit_heif_backends PUBLIC include)
target_link_libraries(wickit_heif_backends PUBLIC wickit::core heif delayimp)
# Every binary that links the backends gets heif.dll delay-loaded (the hook is in heif.cpp).
target_link_options(wickit_heif_backends INTERFACE /DELAYLOAD:heif.dll)
wickit_target_defaults(wickit_heif_backends)

# Decoder plugins shipped next to img_heif.dll: dav1d (AV1) always, FFmpeg (HEVC) with
# WICKIT_HEVC_SOFTWARE (CLAUDE.md §3.3; without it .heic/.heif are not registered: formats.toml requires_any).
set(WICKIT_HEIF_PLUGINS heif-dav1d.dll)
if(WICKIT_HEVC_SOFTWARE)
    list(APPEND WICKIT_HEIF_PLUGINS heif-ffmpegdec.dll)
endif()

# Copies heif.dll and the plugins (plus `extra` ones) next to a target's binary (build tree).
function(wickit_heif_runtime target)
    set(commands COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:heif> $<TARGET_FILE_DIR:${target}>)
    foreach(plugin IN LISTS WICKIT_HEIF_PLUGINS ARGN)
        list(APPEND commands COMMAND ${CMAKE_COMMAND} -E copy_if_different "${WICKIT_HEIF_PLUGIN_DIR}/${plugin}" $<TARGET_FILE_DIR:${target}>)
    endforeach()
    add_custom_command(TARGET ${target} POST_BUILD ${commands} VERBATIM)
endfunction()

add_library(img_heif SHARED
    src/dllmain.cpp
    img_heif.def
)
target_link_libraries(img_heif PRIVATE wickit_heif_backends wickit::formats)
wickit_target_defaults(img_heif)
wickit_heif_runtime(img_heif)

install(TARGETS img_heif RUNTIME DESTINATION modules)
list(TRANSFORM WICKIT_HEIF_PLUGINS PREPEND "${WICKIT_HEIF_PLUGIN_DIR}/" OUTPUT_VARIABLE wickit_heif_plugin_files)
install(FILES $<TARGET_FILE:heif> ${wickit_heif_plugin_files} DESTINATION modules)

if(WICKIT_TESTS)
    # Encodes the test files: AVIF with libavif + aom, HEIC with libheif + heif-x265.dll (GPL plugin,
    # copied next to this tool only). Test only, not installed.
    find_package(libavif CONFIG REQUIRED)
    add_executable(make_heif_samples tests/make_heif_samples.cpp)
    target_link_libraries(make_heif_samples PRIVATE avif heif nlohmann_json::nlohmann_json)
    wickit_target_defaults(make_heif_samples)
    wickit_heif_runtime(make_heif_samples heif-x265.dll)

    add_test(NAME heif.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_web.py
                $<TARGET_FILE:wickitprobe> $<TARGET_FILE:img_heif> ${PROJECT_SOURCE_DIR}/formats.toml
                $<TARGET_FILE:make_heif_samples> ${CMAKE_CURRENT_BINARY_DIR}/e2e_work)

    # BPG samples from the reference encoder (libbpg's bpgenc + JCTVC, overlay port ports/libbpg:
    # MIT + BSD-3-Clause, encoder only, test tool only). Without the HEVC plugin (release preset)
    # the files must be refused cleanly (test_web.py, formats.toml requires_any).
    find_path(WICKIT_BPGENC_INCLUDE_DIR libbpg/bpgenc_api.h REQUIRED)
    find_library(WICKIT_LIB_bpgenc NAMES bpgenc REQUIRED)
    find_package(PNG REQUIRED)
    find_package(JPEG REQUIRED)
    find_package(ZLIB REQUIRED)
    add_executable(make_bpg_samples tests/make_bpg_samples.cpp)
    target_include_directories(make_bpg_samples PRIVATE ${WICKIT_BPGENC_INCLUDE_DIR})
    target_link_libraries(make_bpg_samples PRIVATE ${WICKIT_LIB_bpgenc} PNG::PNG JPEG::JPEG ZLIB::ZLIB nlohmann_json::nlohmann_json)
    wickit_target_defaults(make_bpg_samples)

    add_test(NAME heif.bpg.e2e
        COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tests/e2e/test_web.py
                $<TARGET_FILE:wickitprobe> $<TARGET_FILE:img_heif> ${PROJECT_SOURCE_DIR}/formats.toml
                $<TARGET_FILE:make_bpg_samples> ${CMAKE_CURRENT_BINARY_DIR}/e2e_work_bpg)
endif()

if(WICKIT_FUZZERS)
    add_executable(fuzz_heif ${PROJECT_SOURCE_DIR}/tests/fuzz/fuzz_backend.cpp)
    target_compile_definitions(fuzz_heif PRIVATE WICKIT_FUZZ_BACKEND=wickit::heif::createHeifBackend
                                                 WICKIT_FUZZ_HEADER="heif/backends.h")
    target_link_libraries(fuzz_heif PRIVATE wickit_heif_backends shlwapi)
    wickit_target_defaults(fuzz_heif)
    target_compile_options(fuzz_heif PRIVATE /fsanitize=fuzzer)
    wickit_heif_runtime(fuzz_heif)

    add_executable(fuzz_bpg ${PROJECT_SOURCE_DIR}/tests/fuzz/fuzz_backend.cpp)
    target_compile_definitions(fuzz_bpg PRIVATE WICKIT_FUZZ_BACKEND=wickit::heif::createBpgBackend
                                                WICKIT_FUZZ_HEADER="heif/backends.h")
    target_link_libraries(fuzz_bpg PRIVATE wickit_heif_backends shlwapi)
    wickit_target_defaults(fuzz_bpg)
    target_compile_options(fuzz_bpg PRIVATE /fsanitize=fuzzer)
    wickit_heif_runtime(fuzz_bpg)
    if(WICKIT_TESTS)
        add_test(NAME heif.avif.fuzz
            COMMAND fuzz_heif -max_total_time=${WICKIT_FUZZ_SECONDS} -max_len=65536 -rss_limit_mb=2048 ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/fuzz_avif)
        set_tests_properties(heif.avif.fuzz PROPERTIES DEPENDS heif.e2e)
        if(WICKIT_HEVC_SOFTWARE)
            add_test(NAME heif.bpg.fuzz
                COMMAND fuzz_bpg -max_total_time=${WICKIT_FUZZ_SECONDS} -max_len=65536 -rss_limit_mb=2048 ${CMAKE_CURRENT_BINARY_DIR}/e2e_work_bpg/fuzz_bpg)
            set_tests_properties(heif.bpg.fuzz PROPERTIES DEPENDS heif.bpg.e2e)
            add_test(NAME heif.heic.fuzz
                COMMAND fuzz_heif -max_total_time=${WICKIT_FUZZ_SECONDS} -max_len=65536 -rss_limit_mb=2048 ${CMAKE_CURRENT_BINARY_DIR}/e2e_work/fuzz_heic)
            set_tests_properties(heif.heic.fuzz PROPERTIES DEPENDS heif.e2e)
        endif()
    endif()
endif()

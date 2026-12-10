# Minimal build of the FLIF libraries (OmniCodec overlay port). Mirrors the file lists of
# upstream src/CMakeLists.txt; no tools, no libpng (stb_image is used by the unused file loaders).
cmake_minimum_required(VERSION 3.20)
project(libflif CXX)

set(CMAKE_CXX_STANDARD 14)
set(SRC ${CMAKE_CURRENT_SOURCE_DIR}/src)

set(COMMON_SOURCES
    ${SRC}/image/color_range.cpp
    ${SRC}/image/crc32k.cpp
    ${SRC}/image/image-metadata.cpp
    ${SRC}/image/image-pam.cpp
    ${SRC}/image/image-png.cpp
    ${SRC}/image/image-pnm.cpp
    ${SRC}/image/image-rggb.cpp
    ${SRC}/image/image.cpp
    ${SRC}/maniac/bit.cpp
    ${SRC}/maniac/chance.cpp
    ${SRC}/maniac/symbol.cpp
    ${SRC}/transform/factory.cpp
    ${SRC}/io.cpp
    ${SRC}/common.cpp
    ${SRC}/flif-dec.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/extern/lodepng.cpp
)
set(DEFINITIONS LODEPNG_NO_COMPILE_PNG LODEPNG_NO_COMPILE_DISK FLIF_USE_STB_IMAGE _CRT_SECURE_NO_WARNINGS)

add_library(flif_dec STATIC ${COMMON_SOURCES} ${SRC}/library/flif-interface_dec.cpp)
target_compile_definitions(flif_dec PRIVATE ${DEFINITIONS} DECODER_ONLY)

add_library(flif STATIC ${COMMON_SOURCES} ${SRC}/flif-enc.cpp ${SRC}/library/flif-interface.cpp)
target_compile_definitions(flif PRIVATE ${DEFINITIONS})

foreach(t flif_dec flif)
    target_include_directories(${t} PRIVATE ${SRC} ${CMAKE_CURRENT_SOURCE_DIR}/extern)
    if(MSVC)
        target_compile_options(${t} PRIVATE /utf-8 /W0 /bigobj)
    endif()
endforeach()

install(TARGETS flif_dec flif ARCHIVE DESTINATION lib)
install(FILES ${SRC}/library/flif_common.h ${SRC}/library/flif_dec.h ${SRC}/library/flif_enc.h ${SRC}/library/flif.h
        DESTINATION include/flif)

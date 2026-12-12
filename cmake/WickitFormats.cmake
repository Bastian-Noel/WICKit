# Generates wickit/formats_generated.h from formats.toml (target wickit::formats).

find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)

set(WICKIT_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
set(WICKIT_FORMATS_HEADER "${WICKIT_GENERATED_DIR}/wickit/formats_generated.h")

add_custom_command(
    OUTPUT "${WICKIT_FORMATS_HEADER}"
    COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/gen_formats_header.py"
            "${PROJECT_SOURCE_DIR}/formats.toml" "${WICKIT_FORMATS_HEADER}"
    DEPENDS "${PROJECT_SOURCE_DIR}/formats.toml"
            "${PROJECT_SOURCE_DIR}/tools/gen_formats_header.py"
            "${PROJECT_SOURCE_DIR}/tools/check_formats.py"
    COMMENT "Generating formats_generated.h from formats.toml"
    VERBATIM)
add_custom_target(wickit_formats_header DEPENDS "${WICKIT_FORMATS_HEADER}")

add_library(wickit_formats INTERFACE)
add_library(wickit::formats ALIAS wickit_formats)
target_include_directories(wickit_formats INTERFACE "${WICKIT_GENERATED_DIR}")
add_dependencies(wickit_formats wickit_formats_header)

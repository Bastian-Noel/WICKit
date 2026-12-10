# Generates omni/formats_generated.h from formats.toml (target omni::formats).

find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)

set(OMNI_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
set(OMNI_FORMATS_HEADER "${OMNI_GENERATED_DIR}/omni/formats_generated.h")

add_custom_command(
    OUTPUT "${OMNI_FORMATS_HEADER}"
    COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/gen_formats_header.py"
            "${PROJECT_SOURCE_DIR}/formats.toml" "${OMNI_FORMATS_HEADER}"
    DEPENDS "${PROJECT_SOURCE_DIR}/formats.toml"
            "${PROJECT_SOURCE_DIR}/tools/gen_formats_header.py"
            "${PROJECT_SOURCE_DIR}/tools/check_formats.py"
    COMMENT "Generating formats_generated.h from formats.toml"
    VERBATIM)
add_custom_target(omni_formats_header DEPENDS "${OMNI_FORMATS_HEADER}")

add_library(omni_formats INTERFACE)
add_library(omni::formats ALIAS omni_formats)
target_include_directories(omni_formats INTERFACE "${OMNI_GENERATED_DIR}")
add_dependencies(omni_formats omni_formats_header)

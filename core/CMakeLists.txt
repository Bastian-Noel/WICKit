add_library(wickit_core STATIC
    src/buffered_reader.cpp
    src/com_module.cpp
    src/embedded.cpp
    src/external_tools.cpp
    src/exif.cpp
    src/icons.cpp
    src/image.cpp
    src/installer.cpp
    src/menu.cpp
    src/openwith.cpp
    src/orientation.cpp
    src/registration.cpp
    src/registry.cpp
    src/resize.cpp
    src/self_registration.cpp
    src/side_by_side.cpp
    src/stream_reader.cpp
    src/text.cpp
    src/wic_decoder.cpp
    src/wic_inventory.cpp
)
add_library(wickit::core ALIAS wickit_core)

target_include_directories(wickit_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)

target_link_libraries(wickit_core
    PUBLIC WIL::WIL wickit::formats
    PRIVATE nlohmann_json::nlohmann_json
    PUBLIC ole32 windowscodecs runtimeobject advapi32 shell32 shlwapi)

wickit_target_defaults(wickit_core)

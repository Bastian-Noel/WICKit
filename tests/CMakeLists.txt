add_executable(test_core unit/test_core.cpp)
target_link_libraries(test_core PRIVATE wickit::core shlwapi)
wickit_target_defaults(test_core)
add_test(NAME core.unit COMMAND test_core)

add_executable(test_wic unit/test_wic.cpp)
target_link_libraries(test_wic PRIVATE wickit::core shlwapi propsys)
wickit_target_defaults(test_wic)
add_test(NAME core.wic COMMAND test_wic)

add_executable(test_registration unit/test_registration.cpp)
target_link_libraries(test_registration PRIVATE wickit::core)
wickit_target_defaults(test_registration)
add_test(NAME core.registration COMMAND test_registration)

# Python3 is found by cmake/WickitFormats.cmake (required).
add_test(NAME formats.table
    COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/tools/check_formats.py ${PROJECT_SOURCE_DIR}/formats.toml)
add_test(NAME wickitprobe.e2e
    COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/e2e/test_wickitprobe.py
            $<TARGET_FILE:wickitprobe> ${CMAKE_CURRENT_BINARY_DIR}/e2e_work)

# wickit CLI: --json contract, runtime install, Settings > Apps entry, uninstall --all, clear-cache
# (test root and work folder only).
if(TARGET img_legacy)
    add_test(NAME cli.e2e
        COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/e2e/test_cli.py
                $<TARGET_FILE:wickit> $<TARGET_FILE:img_legacy> ${PROJECT_SOURCE_DIR}/formats.toml
                ${CMAKE_CURRENT_BINARY_DIR}/cli_work)
endif()

# Icon pack: install --icons / uninstall --icons (test root and work folder only).
if(TARGET img_legacy)
    add_test(NAME icons.e2e
        COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/e2e/test_icons.py
                $<TARGET_FILE:wickit> $<TARGET_FILE:img_legacy> ${PROJECT_SOURCE_DIR}/formats.toml
                ${PROJECT_SOURCE_DIR}/assets/icons/ico ${CMAKE_CURRENT_BINARY_DIR}/icons_work)
endif()

# Explorer context menu verbs and `wickit convert` (test root and work folder only).
if(TARGET img_legacy)
    add_test(NAME menu.e2e
        COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/e2e/test_context_menu.py
                $<TARGET_FILE:wickit> $<TARGET_FILE:wickitconvert> $<TARGET_FILE:img_legacy>
                ${PROJECT_SOURCE_DIR}/formats.toml ${CMAKE_CURRENT_BINARY_DIR}/menu_work)
    add_test(NAME open_with.e2e
        COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/e2e/test_open_with.py
                $<TARGET_FILE:wickit> $<TARGET_FILE:img_legacy> ${PROJECT_SOURCE_DIR}/formats.toml
                ${CMAKE_CURRENT_BINARY_DIR}/open_with_work)
    add_test(NAME convert.e2e
        COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/e2e/test_convert.py
                $<TARGET_FILE:wickit> $<TARGET_FILE:img_legacy> ${PROJECT_SOURCE_DIR}/formats.toml
                ${CMAKE_CURRENT_BINARY_DIR}/convert_work)
endif()

# Lossless rotation (orientation value only) and `wickit props`: synthetic files in a work folder, no registry.
add_test(NAME rotate.e2e
    COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/e2e/test_rotate.py
            $<TARGET_FILE:wickit> ${CMAKE_CURRENT_BINARY_DIR}/rotate_work)

add_executable(test_runtime unit/test_runtime.cpp)
target_link_libraries(test_runtime PRIVATE wickit_cli wickit::core)
wickit_target_defaults(test_runtime)
add_test(NAME cli.runtime COMMAND test_runtime)

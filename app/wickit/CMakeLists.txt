# Runtime files, thumbnail cache and fetch (external components), in a library so that unit tests can use them.
add_library(wickit_cli STATIC fetch.cpp files.cpp thumbcache.cpp convert.cpp)
target_include_directories(wickit_cli PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(wickit_cli PUBLIC wickit::core rstrtmgr shell32 ole32 shlwapi wintrust crypt32 bcrypt windowscodecs propsys)
wickit_target_defaults(wickit_cli)

add_executable(wickit main.cpp)
target_link_libraries(wickit PRIVATE wickit_cli wickit::core nlohmann_json::nlohmann_json shlwapi rstrtmgr)
target_compile_definitions(wickit PRIVATE WICKIT_VERSION="${PROJECT_VERSION}")
wickit_target_defaults(wickit)

install(TARGETS wickit RUNTIME DESTINATION tools)

# Icon pack (docs/WINDOWS_INTEGRATION.md §6.4): the .ico files go to <package>\icons, copied by `runtime install`.
install(DIRECTORY ${CMAKE_SOURCE_DIR}/assets/icons/ico/ DESTINATION icons FILES_MATCHING PATTERN "*.ico")

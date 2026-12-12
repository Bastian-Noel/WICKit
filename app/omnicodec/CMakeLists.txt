# Runtime files, thumbnail cache and fetch (external components), in a library so that unit tests can use them.
add_library(omnicodec_cli STATIC fetch.cpp files.cpp thumbcache.cpp convert.cpp)
target_include_directories(omnicodec_cli PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(omnicodec_cli PUBLIC omni::core rstrtmgr shell32 ole32 shlwapi wintrust crypt32 bcrypt windowscodecs propsys)
omni_target_defaults(omnicodec_cli)

add_executable(omnicodec main.cpp)
target_link_libraries(omnicodec PRIVATE omnicodec_cli omni::core nlohmann_json::nlohmann_json shlwapi rstrtmgr)
target_compile_definitions(omnicodec PRIVATE OMNI_VERSION="${PROJECT_VERSION}")
omni_target_defaults(omnicodec)

install(TARGETS omnicodec RUNTIME DESTINATION tools)

# Icon pack (docs/WINDOWS_INTEGRATION.md §6.4): the .ico files go to <package>\icons, copied by `runtime install`.
install(DIRECTORY ${CMAKE_SOURCE_DIR}/assets/icons/ico/ DESTINATION icons FILES_MATCHING PATTERN "*.ico")

# Windowless converter run by the Explorer context menu verbs "Convert to PNG / JPEG" (a console program would flash a
# console window for every file). Same conversion code as `omnicodec convert`.
add_executable(omniconvert WIN32 main.cpp)
target_link_libraries(omniconvert PRIVATE omnicodec_cli omni::core)
omni_target_defaults(omniconvert)

install(TARGETS omniconvert RUNTIME DESTINATION tools)

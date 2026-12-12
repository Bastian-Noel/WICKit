# Windowless converter run by the Explorer context menu verbs "Convert to PNG / JPEG" (a console program would flash a
# console window for every file). Same conversion code as `wickit convert`.
add_executable(wickitconvert WIN32 main.cpp)
target_link_libraries(wickitconvert PRIVATE wickit_cli wickit::core)
wickit_target_defaults(wickitconvert)

install(TARGETS wickitconvert RUNTIME DESTINATION tools)

add_executable(wickitprobe main.cpp)
target_link_libraries(wickitprobe PRIVATE wickit::core shlwapi propsys)
wickit_target_defaults(wickitprobe)

install(TARGETS wickitprobe RUNTIME DESTINATION tools)

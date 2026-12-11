add_executable(omniprobe main.cpp)
target_link_libraries(omniprobe PRIVATE omni::core shlwapi propsys)
omni_target_defaults(omniprobe)

install(TARGETS omniprobe RUNTIME DESTINATION tools)

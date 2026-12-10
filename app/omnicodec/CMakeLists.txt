add_executable(omnicodec main.cpp)
target_link_libraries(omnicodec PRIVATE omni::core)
omni_target_defaults(omnicodec)

install(TARGETS omnicodec RUNTIME DESTINATION tools)

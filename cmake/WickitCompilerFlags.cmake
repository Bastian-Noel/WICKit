# Compiler and linker settings for the project targets (CLAUDE.md §4).
# Applied per target so that third-party code built by vcpkg is not affected.

if(NOT MSVC)
    message(FATAL_ERROR "WICKit targets MSVC or clang-cl only")
endif()

if(WICKIT_ASAN)
    # /RTC is incompatible with /fsanitize=address.
    foreach(var CMAKE_CXX_FLAGS_DEBUG CMAKE_C_FLAGS_DEBUG)
        string(REGEX REPLACE "/RTC[1csu]+" "" ${var} "${${var}}")
        set(${var} "${${var}}" CACHE STRING "" FORCE)
    endforeach()
endif()

# All executables and DLLs in one folder: tests and wickitprobe find the modules next to them.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

if(WICKIT_ASAN)
    # The ASan runtime DLL ships with the compiler; copy it next to our binaries so that they
    # also run outside the Visual Studio developer environment (ctest from any shell, Sandbox).
    get_filename_component(_wickit_cl_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    file(GLOB WICKIT_ASAN_RUNTIME "${_wickit_cl_dir}/clang_rt.asan_dynamic-*.dll")
    if(NOT WICKIT_ASAN_RUNTIME)
        message(FATAL_ERROR "WICKIT_ASAN: clang_rt.asan_dynamic-*.dll not found in ${_wickit_cl_dir}")
    endif()
    file(COPY ${WICKIT_ASAN_RUNTIME} DESTINATION "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
    install(FILES ${WICKIT_ASAN_RUNTIME} DESTINATION tools)
    install(FILES ${WICKIT_ASAN_RUNTIME} DESTINATION modules)
endif()

# Architecture of the produced binaries ("x64" or "ARM64" for MSVC).
set(WICKIT_ARCH "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}")

function(wickit_target_defaults target)
    get_target_property(type ${target} TYPE)

    target_compile_features(${target} PUBLIC cxx_std_23)
    target_compile_definitions(${target} PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
        _WIN32_WINNT=0x0A00 WINVER=0x0A00 NTDDI_VERSION=0x0A000000
        # vcpkg libraries are built without ASan: the STL container annotations must match
        # theirs (LNK2038 'annotate_vector' / 'annotate_string' otherwise).
        $<$<BOOL:${WICKIT_ASAN}>:_DISABLE_VECTOR_ANNOTATION _DISABLE_STRING_ANNOTATION>)

    target_compile_options(${target} PRIVATE
        /W4 /sdl /guard:cf /Zc:__cplusplus /Zc:preprocessor /permissive- /utf-8 /EHsc
        $<$<CONFIG:Release,RelWithDebInfo>:/O2 /Gy /Gw>
        $<$<CONFIG:Release>:/GL>
        $<$<BOOL:${WICKIT_ASAN}>:/fsanitize=address>)

    if(type STREQUAL "STATIC_LIBRARY")
        set_property(TARGET ${target} APPEND PROPERTY STATIC_LIBRARY_OPTIONS $<$<CONFIG:Release>:/LTCG>)
    elseif(type MATCHES "EXECUTABLE|SHARED_LIBRARY|MODULE_LIBRARY")
        target_link_options(${target} PRIVATE
            /DYNAMICBASE /HIGHENTROPYVA /GUARD:CF
            $<$<CONFIG:Release,RelWithDebInfo>:/OPT:REF /OPT:ICF>
            $<$<CONFIG:Release>:/LTCG>
            $<$<BOOL:${WICKIT_ASAN}>:/INCREMENTAL:NO>)
        if(WICKIT_ARCH STREQUAL "x64")
            target_link_options(${target} PRIVATE /CETCOMPAT)
        endif()
    endif()
endfunction()

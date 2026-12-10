# Imported target for the resvg C API static library (overlay port ports/resvg).
if(TARGET unofficial::resvg::resvg)
    return()
endif()

get_filename_component(_resvg_prefix "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

add_library(unofficial::resvg::resvg STATIC IMPORTED)
set_target_properties(unofficial::resvg::resvg PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${_resvg_prefix}/include"
    IMPORTED_CONFIGURATIONS "DEBUG;RELEASE"
    IMPORTED_LOCATION_RELEASE "${_resvg_prefix}/lib/resvg.lib"
    IMPORTED_LOCATION_DEBUG "${_resvg_prefix}/debug/lib/resvg.lib"
    MAP_IMPORTED_CONFIG_MINSIZEREL Release
    MAP_IMPORTED_CONFIG_RELWITHDEBINFO Release
    # System libraries of the Rust standard library and its dependencies
    # (cargo rustc -- --print native-static-libs, recorded in the build log).
    INTERFACE_LINK_LIBRARIES "@RESVG_NATIVE_LIBS@")

unset(_resvg_prefix)

# Imported target for pdfium.dll (overlay port ports/pdfium-binaries). Consumers delay-load the DLL
# and copy it next to their binaries (PDFIUM_DLL_RELEASE / PDFIUM_DLL_DEBUG).
if(TARGET unofficial::pdfium::pdfium)
    return()
endif()

get_filename_component(_pdfium_prefix "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

add_library(unofficial::pdfium::pdfium SHARED IMPORTED)
set_target_properties(unofficial::pdfium::pdfium PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${_pdfium_prefix}/include/pdfium"
    IMPORTED_CONFIGURATIONS "DEBUG;RELEASE"
    IMPORTED_IMPLIB_RELEASE "${_pdfium_prefix}/lib/pdfium.dll.lib"
    IMPORTED_LOCATION_RELEASE "${_pdfium_prefix}/bin/pdfium.dll"
    IMPORTED_IMPLIB_DEBUG "${_pdfium_prefix}/debug/lib/pdfium.dll.lib"
    IMPORTED_LOCATION_DEBUG "${_pdfium_prefix}/debug/bin/pdfium.dll"
    MAP_IMPORTED_CONFIG_MINSIZEREL Release
    MAP_IMPORTED_CONFIG_RELWITHDEBINFO Release)

unset(_pdfium_prefix)

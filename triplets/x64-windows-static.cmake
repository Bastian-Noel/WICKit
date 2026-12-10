# Overlay of vcpkg's x64-windows-static triplet (docs/DECISIONS.md, 2026-12-10, libheif).
# Everything is static with the static CRT, except the LGPL libraries listed below: they are
# built as DLLs (still /MT) so that they stay replaceable, and our modules load them with a full
# path through the delay-load hook (CLAUDE.md §4).
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE static)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_PROVIDED_FORTRAN ON)

if(PORT MATCHES "^(libheif)$")
    set(VCPKG_LIBRARY_LINKAGE dynamic)
endif()

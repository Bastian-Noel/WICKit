# PDFium as a prebuilt DLL from bblanchon/pdfium-binaries (CLAUDE.md §5: AI files, delay-loaded).
#
# - Release chromium/8206 (PDFium 161.0.8206.0, 2026-12-09), package without V8 and XFA
#   (args.gn: pdf_enable_v8 = false, pdf_enable_xfa = false): no JavaScript engine.
# - The archive is pinned by SHA-512 (SHA-256 published by GitHub for the asset:
#   6b24b1d1247e2471ef90042546ec8500bffc3d6948b03c367bc148e87dd45489).
# - pdfium.dll links the CRT statically (prebuilt): the same release DLL is installed for debug.
# - Licences: LICENSE (MIT, build scripts) and licenses/*.txt (PDFium BSD-3-Clause, bundled
#   libraries: FreeType, libjpeg-turbo, OpenJPEG, lcms2, libpng, zlib, abseil, ICU, HarfBuzz...).
# Prebuilt DLL in a static triplet: not listed in triplets/x64-windows-static.cmake on purpose
# (editing the triplet would change the ABI hash of every port), and vcpkg_check_linkage refuses to
# switch a static-CRT triplet to dynamic. The DLL is installed as is (policy below).

if(NOT VCPKG_TARGET_ARCHITECTURE STREQUAL "x64")
    message(FATAL_ERROR "pdfium-binaries: only x64 is pinned (add pdfium-win-${VCPKG_TARGET_ARCHITECTURE}.tgz with its SHA-512)")
endif()

set(PDFIUM_RELEASE 8206)
vcpkg_download_distfile(ARCHIVE
    URLS "https://github.com/bblanchon/pdfium-binaries/releases/download/chromium/${PDFIUM_RELEASE}/pdfium-win-x64.tgz"
    FILENAME "pdfium-win-x64-chromium-${PDFIUM_RELEASE}.tgz"
    SHA512 a5430cf3862e1e216350dd9303dd97e68210531c961afa455e843f949b8e45306aca9ac25399a9ab2eccba0ee58316b9b4d8f7cb128da2ed5aebc1a0449cf5a4
)
vcpkg_extract_source_archive(SOURCE_PATH ARCHIVE "${ARCHIVE}" NO_REMOVE_ONE_LEVEL)

# Headers in include/pdfium (they include each other by plain name).
file(GLOB _headers "${SOURCE_PATH}/include/*.h")
file(INSTALL ${_headers} DESTINATION "${CURRENT_PACKAGES_DIR}/include/pdfium")
file(INSTALL "${SOURCE_PATH}/include/cpp" DESTINATION "${CURRENT_PACKAGES_DIR}/include/pdfium")

foreach(_dir IN ITEMS "" "debug/")
    file(INSTALL "${SOURCE_PATH}/bin/pdfium.dll" DESTINATION "${CURRENT_PACKAGES_DIR}/${_dir}bin")
    file(INSTALL "${SOURCE_PATH}/lib/pdfium.dll.lib" DESTINATION "${CURRENT_PACKAGES_DIR}/${_dir}lib")
endforeach()

file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/unofficial-pdfium-config.cmake"
     DESTINATION "${CURRENT_PACKAGES_DIR}/share/unofficial-pdfium")
file(INSTALL "${SOURCE_PATH}/licenses" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
file(INSTALL "${SOURCE_PATH}/args.gn" "${SOURCE_PATH}/VERSION" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")

file(GLOB _licenses "${SOURCE_PATH}/licenses/*")
list(SORT _licenses)
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE" ${_licenses})

set(VCPKG_POLICY_SKIP_CRT_LINKAGE_CHECK enabled)
set(VCPKG_POLICY_DLLS_IN_STATIC_LIBRARY enabled)

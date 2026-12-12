# FLIF v0.4 (last release, project archived). Upstream CMake needs libpng and builds tools:
# a minimal CMakeLists.txt (this folder) builds the two libraries only, with stb_image
# instead of libpng (FLIF_USE_STB_IMAGE, an upstream option).
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO FLIF-hub/FLIF
    REF 0074d6fd095d27ce81346aa3fbe9bab59105053e # tag v0.4
    SHA512 5f013fef6d27df9cf38a722ac8970cd54d2bd96f3cbc4621a021eecc7ffb0d615696b4129c6370f84074d08bdebdd1e4d0c3ca3d9c85c7ce44a3c71d13477cd5
    HEAD_REF master
    PATCHES
        0001-check-plane-types.patch
        0002-bound-metadata-chunk.patch
)

file(COPY "${CMAKE_CURRENT_LIST_DIR}/CMakeLists.txt" DESTINATION "${SOURCE_PATH}")

vcpkg_cmake_configure(SOURCE_PATH "${SOURCE_PATH}")
vcpkg_cmake_install()

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")
file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE" "${SOURCE_PATH}/LICENSE_Apache2" "${SOURCE_PATH}/LICENSE_LGPL")

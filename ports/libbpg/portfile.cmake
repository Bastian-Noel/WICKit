# libbpg 0.9.8 (last release, 2018), official tarball from the author's site.
# Only the ENCODER is built (bpgenc.c, MIT, + the JCTVC HM encoder, BSD-3-Clause), as the static
# library `bpgenc` used by OmniCodec's test sample generator (make_bpg_samples, never shipped).
# Not built: the libbpg decoder (libbpg.c + its LGPL fork of FFmpeg's 2014 HEVC decoder: img_heif
# decodes BPG with the maintained libavcodec HEVC decoder instead, docs/notes/bpg.md), the x265
# glue (GPL), bpgdec/bpgview and the emscripten files.
vcpkg_download_distfile(ARCHIVE
    URLS "https://bellard.org/bpg/libbpg-0.9.8.tar.gz"
    FILENAME "libbpg-0.9.8.tar.gz"
    SHA512 2d5f7a035033d8b969c2765a4f1368e1a2c8c5ace12aec5d449ca5cc4ef5eb89431a75f2d6d03fd7117b548801b5554503411f499f497da69ff33ca6e714553d
)
vcpkg_extract_source_archive(SOURCE_PATH ARCHIVE "${ARCHIVE}")

# MSVC: bpgenc.c's command line (main, getopt) is left out with BPGENC_NO_MAIN; jctvc_glue.cpp uses
# <unistd.h> for getpid/unlink only.
vcpkg_replace_string("${SOURCE_PATH}/bpgenc.c" "#include <getopt.h>"
    "#ifndef BPGENC_NO_MAIN\n#include <getopt.h>\n#endif")
vcpkg_replace_string("${SOURCE_PATH}/bpgenc.c" "void help(int is_full)"
    "#ifndef BPGENC_NO_MAIN\nvoid help(int is_full)")
file(APPEND "${SOURCE_PATH}/bpgenc.c" "\n#endif /* BPGENC_NO_MAIN */\n")
# MSVC does not define __BYTE_ORDER__: 16-bit PNG samples must still be swapped (little endian).
vcpkg_replace_string("${SOURCE_PATH}/bpgenc.c" "#if __BYTE_ORDER__ != __ORDER_BIG_ENDIAN__"
    "#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_BIG_ENDIAN__")
vcpkg_replace_string("${SOURCE_PATH}/jctvc_glue.cpp" "#include <unistd.h>"
    "#ifdef _MSC_VER\n#include <process.h>\n#include <io.h>\n#define getpid _getpid\n#define unlink _unlink\n#else\n#include <unistd.h>\n#endif")

file(COPY "${CMAKE_CURRENT_LIST_DIR}/CMakeLists.txt" "${CMAKE_CURRENT_LIST_DIR}/bpgenc_api.h" DESTINATION "${SOURCE_PATH}")
vcpkg_cmake_configure(SOURCE_PATH "${SOURCE_PATH}")
vcpkg_cmake_install()

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")
file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")

# Licences: bpgenc.c (MIT, header of the file), JCTVC HM (BSD-3-Clause, header of its files).
file(READ "${SOURCE_PATH}/bpgenc.c" bpgenc_source)
string(REGEX MATCH "^/\\*.*THE SOFTWARE\\.\n \\*/" bpgenc_licence "${bpgenc_source}")
file(READ "${SOURCE_PATH}/jctvc/TLibCommon/TComRom.cpp" hm_source)
string(REGEX MATCH "^/\\*.*THE POSSIBILITY OF SUCH DAMAGE\\.\n \\*/" hm_licence "${hm_source}")
file(WRITE "${CURRENT_PACKAGES_DIR}/share/${PORT}/copyright"
    "libbpg 0.9.8 encoder (bpgenc.c, bpgenc.h, libbpg.h, jctvc_glue.cpp):\n${bpgenc_licence}\n\n"
    "JCTVC HM encoder (jctvc/):\n${hm_licence}\n\n"
    "jctvc/libmd5: public domain (Colin Plumb, 1993).\n")

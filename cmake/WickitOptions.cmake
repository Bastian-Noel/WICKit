# Module and feature options (CLAUDE.md §11.1).
# Included BEFORE project(): VCPKG_MANIFEST_FEATURES must be known when the vcpkg
# toolchain runs.

option(WICKIT_MODULE_LEGACY    "img_legacy: TGA, PCX, XPM, PNM"            OFF)
option(WICKIT_MODULE_WEB       "img_web: WebP, JPEG XL, FLIF"              OFF)
option(WICKIT_MODULE_HEIF      "img_heif: HEIC, HEIF, AVIF, BPG"           OFF)
option(WICKIT_MODULE_RAW       "img_raw: camera RAW"                       OFF)
option(WICKIT_MODULE_PRO       "img_pro: EXR, JPEG 2000, DPX, HDR"         OFF)
option(WICKIT_MODULE_LAYERS    "img_layers: PSD, XCF, KRA, ORA"            OFF)
option(WICKIT_MODULE_VECTOR    "img_vector: SVG, AI, EPS"                  OFF)
option(WICKIT_MODULE_VIDEO     "video: thumbnails and properties (FFmpeg)" OFF)
option(WICKIT_MODULE_VIDEO_PRO "video_pro: BRAW, R3D (proprietary SDKs)"   OFF)
option(WICKIT_HEVC_SOFTWARE    "Software HEVC plugins (FFmpeg, libde265)"  OFF)
option(WICKIT_ENCODERS         "WIC encoders"                              OFF)
option(WICKIT_FUZZERS          "libFuzzer harnesses"                       OFF)
option(WICKIT_ASAN             "AddressSanitizer (/fsanitize=address)"     OFF)
option(WICKIT_TESTS            "Unit and end-to-end tests"                 ON)

# Work folder (LISEZMOI.md at its root): the first parent of the source tree that holds "donnees"
# (<work folder> for depot\ and branches\<name>\). Test corpora and reference clones live in
# <workspace>\donnees. Elsewhere (a plain clone): <source>/out/work, ignored by git.
set(_wickit_ws "${CMAKE_SOURCE_DIR}/out/work")
set(_wickit_dir "${CMAKE_SOURCE_DIR}")
foreach(_i RANGE 3)
    get_filename_component(_wickit_dir "${_wickit_dir}" DIRECTORY)
    if(EXISTS "${_wickit_dir}/donnees")
        set(_wickit_ws "${_wickit_dir}")
        break()
    endif()
endforeach()
set(WICKIT_WORKSPACE "${_wickit_ws}" CACHE PATH "WICKit work folder (donnees\, builds\, journaux\)")

# option | source directory | vcpkg feature
set(WICKIT_MODULES
    "WICKIT_MODULE_LEGACY|modules/legacy|legacy"
    "WICKIT_MODULE_WEB|modules/web|web"
    "WICKIT_MODULE_HEIF|modules/heif|heif"
    "WICKIT_MODULE_RAW|modules/raw|raw"
    "WICKIT_MODULE_PRO|modules/pro|pro"
    "WICKIT_MODULE_LAYERS|modules/layers|layers"
    "WICKIT_MODULE_VECTOR|modules/vector|vector"
    "WICKIT_MODULE_VIDEO|modules/video|video"
    "WICKIT_MODULE_VIDEO_PRO|modules/video_pro|video-pro"
)

# A module is built only when its option is ON *and* its sources exist. The vcpkg
# feature follows the same rule, so enabling a module that is not written yet does
# not download and build its dependencies (docs/DECISIONS.md, 2026-12-09).
set(WICKIT_ENABLED_MODULES "")
set(WICKIT_PENDING_MODULES "")
set(_wickit_features "")
foreach(entry IN LISTS WICKIT_MODULES)
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 opt)
    list(GET parts 1 dir)
    list(GET parts 2 feature)
    if(${opt})
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${dir}/CMakeLists.txt")
            list(APPEND WICKIT_ENABLED_MODULES "${dir}")
            list(APPEND _wickit_features "${feature}")
        else()
            list(APPEND WICKIT_PENDING_MODULES "${opt}")
        endif()
    endif()
endforeach()
if(WICKIT_HEVC_SOFTWARE AND "heif" IN_LIST _wickit_features)
    list(APPEND _wickit_features "hevc-software")
endif()
if(WICKIT_ENCODERS AND _wickit_features)
    list(APPEND _wickit_features "encoders")
endif()
set(VCPKG_MANIFEST_FEATURES "${_wickit_features}" CACHE STRING "vcpkg features (computed from WICKIT_* options)" FORCE)

# Static CRT in every binary (CLAUDE.md §4).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
# /Z7: debug info stored in the objects, required by sccache.
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")

find_program(WICKIT_SCCACHE sccache)
if(WICKIT_SCCACHE)
    set(CMAKE_C_COMPILER_LAUNCHER "${WICKIT_SCCACHE}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${WICKIT_SCCACHE}")
endif()

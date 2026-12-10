# Module and feature options (CLAUDE.md §11.1).
# Included BEFORE project(): VCPKG_MANIFEST_FEATURES must be known when the vcpkg
# toolchain runs.

option(OMNI_MODULE_LEGACY    "img_legacy: TGA, PCX, XPM, PNM"            OFF)
option(OMNI_MODULE_WEB       "img_web: WebP, JPEG XL, FLIF"              OFF)
option(OMNI_MODULE_HEIF      "img_heif: HEIC, HEIF, AVIF, BPG"           OFF)
option(OMNI_MODULE_RAW       "img_raw: camera RAW"                       OFF)
option(OMNI_MODULE_PRO       "img_pro: EXR, JPEG 2000, DPX, HDR"         OFF)
option(OMNI_MODULE_LAYERS    "img_layers: PSD, XCF, KRA, ORA"            OFF)
option(OMNI_MODULE_VECTOR    "img_vector: SVG, AI, EPS"                  OFF)
option(OMNI_MODULE_VIDEO     "video: thumbnails and properties (FFmpeg)" OFF)
option(OMNI_MODULE_VIDEO_PRO "video_pro: BRAW, R3D (proprietary SDKs)"   OFF)
option(OMNI_HEVC_SOFTWARE    "Software HEVC plugins (FFmpeg, libde265)"  OFF)
option(OMNI_ENCODERS         "WIC encoders"                              OFF)
option(OMNI_FUZZERS          "libFuzzer harnesses"                       OFF)
option(OMNI_ASAN             "AddressSanitizer (/fsanitize=address)"     OFF)
option(OMNI_TESTS            "Unit and end-to-end tests"                 ON)

# Work folder (LISEZMOI.md at its root): the first parent of the source tree that holds "donnees"
# (D:\Desktop\OmniCodec for depot\ and branches\<name>\). Test corpora and reference clones live in
# <workspace>\donnees. Elsewhere (a plain clone): <source>/out/work, ignored by git.
set(_omni_ws "${CMAKE_SOURCE_DIR}/out/work")
set(_omni_dir "${CMAKE_SOURCE_DIR}")
foreach(_i RANGE 3)
    get_filename_component(_omni_dir "${_omni_dir}" DIRECTORY)
    if(EXISTS "${_omni_dir}/donnees")
        set(_omni_ws "${_omni_dir}")
        break()
    endif()
endforeach()
set(OMNI_WORKSPACE "${_omni_ws}" CACHE PATH "OmniCodec work folder (donnees\, builds\, journaux\)")

# option | source directory | vcpkg feature
set(OMNI_MODULES
    "OMNI_MODULE_LEGACY|modules/legacy|legacy"
    "OMNI_MODULE_WEB|modules/web|web"
    "OMNI_MODULE_HEIF|modules/heif|heif"
    "OMNI_MODULE_RAW|modules/raw|raw"
    "OMNI_MODULE_PRO|modules/pro|pro"
    "OMNI_MODULE_LAYERS|modules/layers|layers"
    "OMNI_MODULE_VECTOR|modules/vector|vector"
    "OMNI_MODULE_VIDEO|modules/video|video"
    "OMNI_MODULE_VIDEO_PRO|modules/video_pro|video-pro"
)

# A module is built only when its option is ON *and* its sources exist. The vcpkg
# feature follows the same rule, so enabling a module that is not written yet does
# not download and build its dependencies (docs/DECISIONS.md, 2026-12-09).
set(OMNI_ENABLED_MODULES "")
set(OMNI_PENDING_MODULES "")
set(_omni_features "")
foreach(entry IN LISTS OMNI_MODULES)
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 opt)
    list(GET parts 1 dir)
    list(GET parts 2 feature)
    if(${opt})
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${dir}/CMakeLists.txt")
            list(APPEND OMNI_ENABLED_MODULES "${dir}")
            list(APPEND _omni_features "${feature}")
        else()
            list(APPEND OMNI_PENDING_MODULES "${opt}")
        endif()
    endif()
endforeach()
if(OMNI_HEVC_SOFTWARE AND "heif" IN_LIST _omni_features)
    list(APPEND _omni_features "hevc-software")
endif()
if(OMNI_ENCODERS AND _omni_features)
    list(APPEND _omni_features "encoders")
endif()
set(VCPKG_MANIFEST_FEATURES "${_omni_features}" CACHE STRING "vcpkg features (computed from OMNI_* options)" FORCE)

# Static CRT in every binary (CLAUDE.md §4).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
# /Z7: debug info stored in the objects, required by sccache.
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")

find_program(OMNI_SCCACHE sccache)
if(OMNI_SCCACHE)
    set(CMAKE_C_COMPILER_LAUNCHER "${OMNI_SCCACHE}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${OMNI_SCCACHE}")
endif()

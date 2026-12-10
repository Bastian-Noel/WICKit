# resvg 0.51.0 C API (crates/c-api) as a static library, built with cargo.
#
# - Rust toolchain: cargo from PATH or %USERPROFILE%\.cargo\bin (rustup); not installed by the port.
# - Network: cargo downloads the crates pinned by the upstream Cargo.lock (--locked) from crates.io
#   into CARGO_HOME = <vcpkg downloads>/cargo-home (kept between builds).
# - Static CRT: -C target-feature=+crt-static. Rust only ships a release CRT build, so the same
#   library is installed for the debug configuration (CRT linkage check skipped).
# - Features: text (fonts loaded by the caller, memory-mapped), raster images in data: URLs.
#   No svgz (the caller inflates SVGZ with its own size limit), no system font scan.
# - Patch 0001: <image> hrefs that are not data: URLs are ignored (upstream reads files).
vcpkg_check_linkage(ONLY_STATIC_LIBRARY)

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO linebender/resvg
    REF b923c756ac3fbbbac9d456a1485bdd8158438b7f # tag v0.51.0
    SHA512 9b2adc531ff584219b765f126f741d7040d2dac25d34b8c1d8ce6a376ae6f14b0754017f308489d937267a7f30cc209037aa0ef2224b3119a5f20295487e2553
    HEAD_REF main
    PATCHES
        0001-no-external-image-files.patch
)

find_program(CARGO NAMES cargo PATHS "$ENV{USERPROFILE}/.cargo/bin" NO_CACHE)
if(NOT CARGO)
    message(FATAL_ERROR "cargo not found (PATH or %USERPROFILE%/.cargo/bin): install Rust with rustup (target x86_64-pc-windows-msvc).")
endif()

if(VCPKG_TARGET_ARCHITECTURE STREQUAL "x64")
    set(RUST_TARGET x86_64-pc-windows-msvc)
elseif(VCPKG_TARGET_ARCHITECTURE STREQUAL "arm64")
    set(RUST_TARGET aarch64-pc-windows-msvc)
else()
    message(FATAL_ERROR "resvg: unsupported architecture ${VCPKG_TARGET_ARCHITECTURE}")
endif()

set(TARGET_DIR "${CURRENT_BUILDTREES_DIR}/target")
set(ENV{CARGO_HOME} "${DOWNLOADS}/cargo-home")
if(NOT DEFINED ENV{RUSTUP_HOME})
    set(ENV{RUSTUP_HOME} "$ENV{USERPROFILE}/.rustup")
endif()
# Applies to the target crates only (--target given): build scripts keep the host defaults.
set(ENV{RUSTFLAGS} "-C target-feature=+crt-static")
set(ENV{CARGO_TERM_COLOR} "never")

message(STATUS "Building resvg-capi with ${CARGO} (${RUST_TARGET})")
vcpkg_execute_required_process(
    COMMAND "${CARGO}" rustc
        --locked
        --profile production
        --manifest-path "${SOURCE_PATH}/crates/c-api/Cargo.toml"
        --package resvg-capi
        --lib
        --crate-type staticlib
        --no-default-features
        --features "text,memmap-fonts,raster-images"
        --target ${RUST_TARGET}
        --target-dir "${TARGET_DIR}"
        -- --print native-static-libs
    WORKING_DIRECTORY "${SOURCE_PATH}"
    LOGNAME "cargo-${TARGET_TRIPLET}"
)

# Crates linked into the library, with their licenses (THIRD_PARTY_NOTICES).
vcpkg_execute_required_process(
    COMMAND "${CARGO}" tree
        --locked
        --manifest-path "${SOURCE_PATH}/crates/c-api/Cargo.toml"
        --package resvg-capi
        --no-default-features
        --features "text,memmap-fonts,raster-images"
        --target ${RUST_TARGET}
        --edges normal
        --prefix none
        --no-dedupe
        --format "{p} | {l}"
    WORKING_DIRECTORY "${SOURCE_PATH}"
    LOGNAME "cargo-tree-${TARGET_TRIPLET}"
)
file(STRINGS "${CURRENT_BUILDTREES_DIR}/cargo-tree-${TARGET_TRIPLET}-out.log" _crates)
list(REMOVE_DUPLICATES _crates)
list(SORT _crates)
list(JOIN _crates "\n" _crates)
file(WRITE "${CURRENT_PACKAGES_DIR}/share/${PORT}/crates.txt"
     "Rust crates statically linked into resvg.lib (name version | license):\n${_crates}\n")

# "note: native-static-libs: kernel32.lib ... /defaultlib:libcmt": keep the system libraries;
# the CRT is chosen by the consumer (/MT or /MTd).
file(READ "${CURRENT_BUILDTREES_DIR}/cargo-${TARGET_TRIPLET}-err.log" CARGO_LOG)
string(REGEX MATCH "native-static-libs: ([^\r\n]*)" _ "${CARGO_LOG}")
if(NOT CMAKE_MATCH_1)
    message(FATAL_ERROR "resvg: native-static-libs not found in the cargo log")
endif()
set(_native "${CMAKE_MATCH_1}")
string(REPLACE " " ";" _libs "${_native}")
set(RESVG_NATIVE_LIBS "")
foreach(lib IN LISTS _libs)
    if(lib MATCHES "^[A-Za-z0-9_]+\\.lib$" AND NOT lib MATCHES "^(msvcrt|libcmt|ucrt|libucrt|vcruntime|libvcruntime)")
        list(APPEND RESVG_NATIVE_LIBS "${lib}")
    endif()
endforeach()
list(REMOVE_DUPLICATES RESVG_NATIVE_LIBS)
message(STATUS "resvg native libraries: ${RESVG_NATIVE_LIBS} (cargo: ${_native})")

set(BUILT_LIB "${TARGET_DIR}/${RUST_TARGET}/production/resvg.lib")
file(INSTALL "${BUILT_LIB}" DESTINATION "${CURRENT_PACKAGES_DIR}/lib")
file(INSTALL "${BUILT_LIB}" DESTINATION "${CURRENT_PACKAGES_DIR}/debug/lib")
file(INSTALL "${SOURCE_PATH}/crates/c-api/resvg.h" DESTINATION "${CURRENT_PACKAGES_DIR}/include")

configure_file("${CMAKE_CURRENT_LIST_DIR}/unofficial-resvg-config.cmake"
               "${CURRENT_PACKAGES_DIR}/share/unofficial-resvg/unofficial-resvg-config.cmake" @ONLY)
file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE-APACHE" "${SOURCE_PATH}/LICENSE-MIT")

set(VCPKG_POLICY_SKIP_CRT_LINKAGE_CHECK enabled)
set(VCPKG_POLICY_SKIP_ARCHITECTURE_CHECK enabled)

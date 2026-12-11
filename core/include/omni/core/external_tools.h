// Components a decoder needs that OmniCodec does not ship (formats.toml "requires_external").
//
// Ghostscript (EPS, PostScript AI) is AGPL: it is never linked into our binaries nor packaged
// (CLAUDE.md §9, §10.2.3). vector_worker.exe runs gswin64c.exe as a separate process. It is looked
// for, in this order:
//   1. the environment variable OMNICODEC_GHOSTSCRIPT: full path of gswin64c.exe, or "none" to
//      behave as if Ghostscript were absent (development and tests);
//   2. <module folder>\ghostscript\bin\gswin64c.exe (a copy fetched for OmniCodec, §10.2.3);
//   3. the official installer's registry values (Ghostscript doc/src/Install.rst: values named like
//      the environment variables under HKCU, then HKLM, "Software\GPL Ghostscript\<version>"):
//      GS_DLL gives bin\gsdll64.dll, gswin64c.exe sits next to it. Highest version first, at least
//      kMinGhostscriptMajor.
// Only drive paths ("X:\...") are accepted (no UNC: no network access from a handler). In a process
// at high integrity (elevated, SYSTEM), the environment variable (except "none") and HKCU are
// ignored: a non-elevated process of the same user can change them.
#pragma once

#include <string>
#include <string_view>

namespace omni::external
{

inline constexpr std::wstring_view kGhostscript = L"ghostscript";
inline constexpr wchar_t kGhostscriptEnv[] = L"OMNICODEC_GHOSTSCRIPT";
inline constexpr unsigned kMinGhostscriptMajor = 10;

struct Ghostscript
{
    std::wstring exe;     // full path of gswin64c.exe
    std::wstring source;  // "environment", "module folder", "registry HKLM\..." (for doctor)
    std::wstring version; // registry version key, empty otherwise
};

// moduleFolder: folder of the module DLL, with or without a trailing backslash (may be empty).
[[nodiscard]] bool findGhostscript(std::wstring_view moduleFolder, Ghostscript& out) noexcept;

// True when the named component (formats.toml requires_external) is usable. Unknown names: false.
[[nodiscard]] bool available(std::wstring_view component, std::wstring_view moduleFolder) noexcept;

// One line for messages: what is missing and where it was looked for.
[[nodiscard]] std::wstring describeMissing(std::wstring_view component);

} // namespace omni::external

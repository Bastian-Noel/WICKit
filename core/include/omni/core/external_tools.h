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
//      kMinGhostscriptVersion.
// Minimum version 10.03.1: older releases have the -dSAFER bypasses CVE-2023-36664 and CVE-2024-29510. A
// copy found but older is reported (probeGhostscript) and never used. For a copy outside the registry
// (environment, module folder) the version is read from the file version resource of gswin64c.exe; when
// it cannot be read the copy is accepted.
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
inline constexpr unsigned kMinGhostscriptVersion[3] = {10, 3, 1};
inline constexpr std::wstring_view kMinGhostscriptVersionText = L"10.03.1";

struct Ghostscript
{
    std::wstring exe;     // full path of gswin64c.exe
    std::wstring source;  // "environment", "module folder", "registry HKLM\..." (for doctor)
    std::wstring version; // registry version key or file version, empty when unknown
};

// Detection with the reason of a failure: found == false and tooOldVersion not empty means a copy exists
// but is older than kMinGhostscriptVersion (the highest one found).
struct GhostscriptProbe
{
    bool found = false;
    Ghostscript gs;
    std::wstring tooOldVersion;
};
[[nodiscard]] GhostscriptProbe probeGhostscript(std::wstring_view moduleFolder) noexcept;

// moduleFolder: folder of the module DLL, with or without a trailing backslash (may be empty).
[[nodiscard]] bool findGhostscript(std::wstring_view moduleFolder, Ghostscript& out) noexcept;

// True when the named component (formats.toml requires_external) is usable. Unknown names: false.
[[nodiscard]] bool available(std::wstring_view component, std::wstring_view moduleFolder) noexcept;

// One line for messages: what is missing and where it was looked for.
[[nodiscard]] std::wstring describeMissing(std::wstring_view component, std::wstring_view moduleFolder = {});

} // namespace omni::external

// Guided retrieval of external components (CLAUDE.md §10.2.3, docs/INSTALLER.md): `omnicodec fetch`.
//
// OmniCodec never downloads these components itself (licences: Ghostscript is AGPL, the RAW video SDKs are
// proprietary). The CLI opens the official page in the user's browser, watches the Downloads folder
// (FOLDERID_Downloads) until a matching file is complete (no temporary extension, size stable, no writer),
// then checks its Authenticode signature (WinVerifyTrust) and the signer, and computes its SHA-256.
// It never runs the downloaded file: the app asks the user before starting an installer.
#pragma once

#include <windows.h>

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace omni::cli::fetch
{

struct Sdk
{
    std::string id;                      // command-line name: `omnicodec fetch ghostscript`
    std::wstring name;                   // shown to the user
    std::wstring page;                   // official download page (opened in the browser)
    std::vector<std::wstring> patterns;  // file names accepted in Downloads (wildcards * and ?)
    std::wstring publisher;              // text the signer's name must contain (case-insensitive)
    std::string action;                  // what the app does with the verified file: "run_installer"
    std::vector<std::string> modules;    // modules that use it (formats.toml requires_external)
};

// Known components. Values to confirm on a real download are listed in docs/notes/cli.md.
const std::vector<Sdk>& catalog();
const Sdk* find(std::string_view id);

// Installed state of a component (Ghostscript: core/external_tools), with the place it was found.
struct Installed
{
    bool installed = false;    // usable: present and not older than the minimum version
    bool tooOld = false;       // a copy exists but is older than `minimum` (not installed, to be updated)
    std::wstring version;      // version of the usable copy, or of the too old one; empty when unknown
    std::wstring minimum;      // minimum accepted version, empty when the component has none
    std::wstring detail;       // path or source (or the too-old message), empty when absent
};
// moduleFolder: folder of the module DLLs (Ghostscript copy in <modules>\ghostscript), may be empty.
Installed installedState(const Sdk& sdk, std::wstring_view moduleFolder);

// Wildcard match (* and ?), case-insensitive, on a file name.
bool matchName(std::wstring_view pattern, std::wstring_view name);

// Downloads folder of the user (FOLDERID_Downloads).
std::optional<std::filesystem::path> downloadsFolder();

// Browser temporary names (.crdownload, .part, .partial, .download, .tmp): never complete.
bool isTemporaryName(std::wstring_view name);

// Matching files in `dir` (not temporary), newest first.
std::vector<std::filesystem::path> candidates(const std::filesystem::path& dir, const Sdk& sdk);

// True when nobody has the file open for writing (opened with read sharing only).
bool noWriter(const std::filesystem::path& file);

struct Signature
{
    bool signedValid = false; // WinVerifyTrust succeeded (embedded Authenticode signature, chain trusted)
    long status = 0;          // WinVerifyTrust result (HRESULT)
    std::wstring signer;      // simple display name of the signing certificate, empty when unsigned
};
Signature verifySignature(const std::filesystem::path& file);

// SHA-256 in lowercase hexadecimal; empty on read error.
std::wstring sha256(const std::filesystem::path& file);

// Case-insensitive "contains".
bool publisherMatches(std::wstring_view signer, std::wstring_view expected);

} // namespace omni::cli::fetch

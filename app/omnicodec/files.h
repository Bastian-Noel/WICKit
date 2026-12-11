// File operations of the runtime (CLAUDE.md §10.3): copy into C:\Program Files\OmniCodec with
// files in use, delete with files in use, elevation.
//
// Files in use: a DLL loaded by Explorer (or the running omnicodec.exe) cannot be overwritten or
// deleted, but it can be renamed (the image section keeps the file open with FILE_SHARE_DELETE).
//  - replace: the old file is renamed "<name>.old-<n>", the new one copied in its place, then the
//    renamed file is deleted now, or at the next reboot (MoveFileExW MOVEFILE_DELAY_UNTIL_REBOOT,
//    administrators only); a later `runtime install` also deletes leftovers;
//  - delete: deleted now, or at the next reboot.
#pragma once

#include <windows.h>

#include <filesystem>
#include <string>
#include <vector>

namespace omni::cli
{

struct FileReport
{
    std::vector<std::wstring> copied;        // new or changed files
    std::vector<std::wstring> unchanged;     // identical content, not rewritten
    std::vector<std::wstring> removed;       // deleted now
    std::vector<std::wstring> replacedInUse; // in use: renamed aside, new copy in place
    std::vector<std::wstring> pendingReboot; // deleted at the next reboot
    std::vector<std::wstring> left;          // could not be deleted nor scheduled
};

// Same size and same bytes.
bool sameContent(const std::filesystem::path& a, const std::filesystem::path& b);

// Copies `src` to `dst` (parents created). `allowReboot`: may schedule deletions at reboot.
HRESULT installFile(const std::filesystem::path& src, const std::filesystem::path& dst, bool allowReboot,
                    FileReport& report) noexcept;
// Deletes a file (S_OK when absent); in use: scheduled at reboot or reported in `left`.
HRESULT removeFile(const std::filesystem::path& file, bool allowReboot, FileReport& report) noexcept;
// Deletes an empty folder; not empty or in use: scheduled at reboot (deleted then only if empty).
HRESULT removeDirectory(const std::filesystem::path& dir, bool allowReboot, FileReport& report) noexcept;
// Deletes the "*.old-*" files a previous replace left in `dir` (recursively); best effort.
void removeLeftovers(const std::filesystem::path& dir, FileReport& report) noexcept;

// The process token is elevated (TokenElevation).
bool isElevated() noexcept;
// FOLDERID_ProgramFiles (64-bit folder for a 64-bit process).
std::filesystem::path programFilesDir();
// FOLDERID_LocalAppData of the current user.
std::filesystem::path localAppDataDir();
// FOLDERID_CommonPrograms: Start menu programs of every user (writing there needs elevation).
std::filesystem::path commonProgramsDir();

// Writes the shortcut `lnk` to `target` (working folder: the target's folder), replacing an existing one.
HRESULT createShortcut(const std::filesystem::path& lnk, const std::filesystem::path& target,
                       const std::wstring& description) noexcept;

} // namespace omni::cli

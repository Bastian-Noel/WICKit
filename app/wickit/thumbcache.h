// `wickit clear-cache`: empties the current user's thumbnail cache (CLAUDE.md §10.2.4).
//
// 1. Documented way: the Disk Cleanup handler registered under
//    HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\VolumeCaches\Thumbnail Cache
//    (default value = CLSID of an IEmptyVolumeCache object; "Creating a Disk Cleanup Handler",
//    learn.microsoft.com). We run it as cleanmgr does: Initialize, GetSpaceUsed, Purge, Deactivate.
// 2. Then the thumbcache_*.db files left in %LOCALAPPDATA%\Microsoft\Windows\Explorer are deleted;
//    Explorer keeps them open, so some stay locked while it runs.
// 3. With `restartExplorer`, the Restart Manager closes the processes holding the locked files
//    (Explorer), the files are deleted, and the Restart Manager restarts them.
// The cache is per user: run it in the user's session (an elevation with another account would
// clear that account's cache).
#pragma once

#include <windows.h>

#include <filesystem>
#include <string>
#include <vector>

namespace wickit::cli
{

struct CacheReport
{
    std::wstring cacheDir;
    bool handlerRun = false;      // the Disk Cleanup handler was found and called
    HRESULT handlerResult = S_OK; // its Purge result (or the first failure)
    std::wstring handlerClsid;
    unsigned long long handlerSpace = 0; // GetSpaceUsed, bytes
    std::vector<std::wstring> deleted;   // file names deleted by us
    std::vector<std::wstring> locked;    // file names still there (in use)
    bool explorerRestarted = false;
    HRESULT restartResult = S_OK;
};

// `cacheDir`: folder of thumbcache_*.db. `useHandler`: run the Disk Cleanup handler first (only
// meaningful for the real cache folder).
HRESULT clearThumbnailCache(const std::filesystem::path& cacheDir, bool useHandler, bool restartExplorer,
                            CacheReport& report) noexcept;

} // namespace wickit::cli

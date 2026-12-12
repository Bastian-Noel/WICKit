#include "thumbcache.h"

#include <emptyvc.h>
#include <restartmanager.h>

#include <algorithm>

#include <wil/com.h>
#include <wil/registry.h>
#include <wil/resource.h>
#include <wil/result.h>

namespace fs = std::filesystem;

namespace wickit::cli
{

namespace
{

constexpr wchar_t kHandlerKey[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VolumeCaches\\Thumbnail Cache";

// thumbcache_*.db in `dir`.
std::vector<fs::path> cacheFiles(const fs::path& dir)
{
    std::vector<fs::path> files;
    std::error_code ec;
    for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
    {
        std::wstring name = it->path().filename().wstring();
        std::ranges::transform(name, name.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
        if (it->is_regular_file(ec) && name.starts_with(L"thumbcache_") && name.ends_with(L".db"))
        {
            files.push_back(it->path());
        }
    }
    return files;
}

// Runs the Disk Cleanup handler of the thumbnail cache on the volume of `cacheDir`.
HRESULT runHandler(const fs::path& cacheDir, CacheReport& report) noexcept
try
{
    wil::unique_hkey key;
    RETURN_IF_WIN32_ERROR(RegOpenKeyExW(HKEY_LOCAL_MACHINE, kHandlerKey, 0, KEY_READ | KEY_WOW64_64KEY, key.put()));
    std::wstring clsidText(64, L'\0');
    DWORD bytes = static_cast<DWORD>(clsidText.size() * sizeof(wchar_t));
    DWORD type = 0;
    RETURN_IF_WIN32_ERROR(RegQueryValueExW(key.get(), nullptr, nullptr, &type, reinterpret_cast<BYTE*>(clsidText.data()), &bytes));
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_INVALID_DATA), type != REG_SZ);
    clsidText.resize(wcsnlen(clsidText.c_str(), bytes / sizeof(wchar_t)));
    report.handlerClsid = clsidText;
    CLSID clsid{};
    RETURN_IF_FAILED(CLSIDFromString(clsidText.c_str(), &clsid));

    auto cache = wil::CoCreateInstance<IEmptyVolumeCache>(clsid, CLSCTX_INPROC_SERVER);
    report.handlerRun = true;
    const std::wstring volume = cacheDir.root_path().wstring(); // "C:\"
    LPWSTR displayName = nullptr;
    LPWSTR description = nullptr;
    DWORD flags = 0;
    HRESULT hr = cache->Initialize(key.get(), volume.c_str(), &displayName, &description, &flags);
    CoTaskMemFree(displayName);
    CoTaskMemFree(description);
    RETURN_IF_FAILED(hr);
    if (hr == S_FALSE)
    {
        return S_FALSE; // nothing to clean on this volume
    }
    DWORDLONG used = 0;
    RETURN_IF_FAILED(cache->GetSpaceUsed(&used, nullptr));
    report.handlerSpace = used;
    hr = cache->Purge(used, nullptr);
    DWORD deactivateFlags = 0;
    cache->Deactivate(&deactivateFlags);
    return hr;
}
CATCH_RETURN()

void deleteFiles(const fs::path& dir, CacheReport& report)
{
    report.locked.clear();
    for (const auto& f : cacheFiles(dir))
    {
        if (DeleteFileW(f.c_str()))
        {
            report.deleted.push_back(f.filename().wstring());
        }
        else
        {
            report.locked.push_back(f.filename().wstring());
        }
    }
}

// Restart Manager: shut down the processes using the locked files, delete, restart them.
HRESULT restartAndDelete(const fs::path& dir, CacheReport& report) noexcept
try
{
    DWORD session = 0;
    WCHAR sessionKey[CCH_RM_SESSION_KEY + 1]{};
    RETURN_IF_WIN32_ERROR(RmStartSession(&session, 0, sessionKey));
    auto end = wil::scope_exit([&] { RmEndSession(session); });

    std::vector<std::wstring> paths;
    for (const auto& name : report.locked)
    {
        paths.push_back((dir / name).wstring());
    }
    std::vector<LPCWSTR> raw;
    for (const auto& p : paths)
    {
        raw.push_back(p.c_str());
    }
    RETURN_IF_WIN32_ERROR(RmRegisterResources(session, static_cast<UINT>(raw.size()), raw.data(), 0, nullptr, 0, nullptr));
    RETURN_IF_WIN32_ERROR(RmShutdown(session, 0, nullptr));
    deleteFiles(dir, report);
    const DWORD restart = RmRestart(session, 0, nullptr);
    report.explorerRestarted = restart == ERROR_SUCCESS;
    RETURN_IF_WIN32_ERROR(restart);
    return S_OK;
}
CATCH_RETURN()

} // namespace

HRESULT clearThumbnailCache(const fs::path& cacheDir, bool useHandler, bool restartExplorer, CacheReport& report) noexcept
try
{
    report = CacheReport{};
    report.cacheDir = cacheDir.wstring();
    if (useHandler)
    {
        auto co = wil::CoInitializeEx(COINIT_APARTMENTTHREADED);
        report.handlerResult = runHandler(cacheDir, report);
    }
    deleteFiles(cacheDir, report);
    if (restartExplorer && !report.locked.empty())
    {
        report.restartResult = restartAndDelete(cacheDir, report);
    }
    return S_OK;
}
CATCH_RETURN()

} // namespace wickit::cli

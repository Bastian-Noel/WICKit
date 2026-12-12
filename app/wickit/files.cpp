#include "files.h"

#include <knownfolders.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <array>
#include <cstring>
#include <fstream>

#include <wil/com.h>
#include <wil/resource.h>
#include <wil/result.h>

namespace fs = std::filesystem;

namespace wickit::cli
{

namespace
{

bool inUseError(DWORD error) noexcept
{
    return error == ERROR_SHARING_VIOLATION || error == ERROR_ACCESS_DENIED || error == ERROR_LOCK_VIOLATION ||
           error == ERROR_USER_MAPPED_FILE;
}

// "<dst>.old-<n>" that does not exist yet.
fs::path asideName(const fs::path& dst)
{
    for (unsigned n = 1;; ++n)
    {
        fs::path p = dst;
        p += L".old-" + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(n);
        std::error_code ec;
        if (!fs::exists(p, ec))
        {
            return p;
        }
    }
}

HRESULT knownFolder(REFKNOWNFOLDERID id, fs::path& out) noexcept
try
{
    wil::unique_cotaskmem_string path;
    RETURN_IF_FAILED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path));
    out = path.get();
    return S_OK;
}
CATCH_RETURN()

} // namespace

bool sameContent(const fs::path& a, const fs::path& b)
{
    std::error_code ec;
    const auto sa = fs::file_size(a, ec);
    if (ec)
    {
        return false;
    }
    const auto sb = fs::file_size(b, ec);
    if (ec || sa != sb)
    {
        return false;
    }
    std::ifstream fa(a, std::ios::binary);
    std::ifstream fb(b, std::ios::binary);
    if (!fa || !fb)
    {
        return false;
    }
    std::array<char, 65536> ba{};
    std::array<char, 65536> bb{};
    while (fa && fb)
    {
        fa.read(ba.data(), ba.size());
        fb.read(bb.data(), bb.size());
        if (fa.gcount() != fb.gcount() || std::memcmp(ba.data(), bb.data(), static_cast<size_t>(fa.gcount())) != 0)
        {
            return false;
        }
    }
    return true;
}

HRESULT installFile(const fs::path& src, const fs::path& dst, bool allowReboot, FileReport& report) noexcept
try
{
    std::error_code ec;
    if (fs::exists(dst, ec) && sameContent(src, dst))
    {
        report.unchanged.push_back(dst.wstring());
        return S_OK;
    }
    fs::create_directories(dst.parent_path(), ec);
    RETURN_HR_IF(HRESULT_FROM_WIN32(static_cast<DWORD>(ec.value())), ec && !fs::is_directory(dst.parent_path()));

    // Copy next to the target first: the replace is then a rename on the same volume.
    fs::path tmp = dst;
    tmp += L".new";
    RETURN_IF_WIN32_BOOL_FALSE(CopyFileW(src.c_str(), tmp.c_str(), FALSE));
    if (MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        report.copied.push_back(dst.wstring());
        return S_OK;
    }
    const DWORD error = GetLastError();
    if (!inUseError(error))
    {
        DeleteFileW(tmp.c_str());
        RETURN_WIN32(error);
    }
    // In use: move the old file aside, put the new one in place.
    const fs::path aside = asideName(dst);
    if (!MoveFileExW(dst.c_str(), aside.c_str(), MOVEFILE_WRITE_THROUGH))
    {
        const DWORD e = GetLastError();
        DeleteFileW(tmp.c_str());
        RETURN_WIN32(e);
    }
    if (!MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_WRITE_THROUGH))
    {
        const DWORD e = GetLastError();
        MoveFileExW(aside.c_str(), dst.c_str(), MOVEFILE_WRITE_THROUGH); // put the old one back
        DeleteFileW(tmp.c_str());
        RETURN_WIN32(e);
    }
    report.copied.push_back(dst.wstring());
    report.replacedInUse.push_back(dst.wstring());
    return removeFile(aside, allowReboot, report);
}
CATCH_RETURN()

HRESULT removeFile(const fs::path& file, bool allowReboot, FileReport& report) noexcept
try
{
    if (DeleteFileW(file.c_str()))
    {
        report.removed.push_back(file.wstring());
        return S_OK;
    }
    const DWORD error = GetLastError();
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
    {
        return S_OK;
    }
    if (!inUseError(error))
    {
        RETURN_WIN32(error);
    }
    if (allowReboot && MoveFileExW(file.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT))
    {
        report.pendingReboot.push_back(file.wstring());
        return S_OK;
    }
    report.left.push_back(file.wstring());
    return S_OK;
}
CATCH_RETURN()

HRESULT removeDirectory(const fs::path& dir, bool allowReboot, FileReport& report) noexcept
try
{
    if (RemoveDirectoryW(dir.c_str()))
    {
        report.removed.push_back(dir.wstring());
        return S_OK;
    }
    const DWORD error = GetLastError();
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
    {
        return S_OK;
    }
    // Not empty yet (files pending deletion at reboot) or in use: also at reboot, after the
    // files scheduled before it (PendingFileRenameOperations is processed in order).
    if (allowReboot && MoveFileExW(dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT))
    {
        report.pendingReboot.push_back(dir.wstring());
        return S_OK;
    }
    report.left.push_back(dir.wstring());
    return S_OK;
}
CATCH_RETURN()

void removeLeftovers(const fs::path& dir, FileReport& report) noexcept
try
{
    std::error_code ec;
    if (!fs::is_directory(dir, ec))
    {
        return;
    }
    std::vector<fs::path> old;
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec))
    {
        if (it->is_regular_file(ec) && it->path().filename().wstring().find(L".old-") != std::wstring::npos)
        {
            old.push_back(it->path());
        }
    }
    for (const auto& p : old)
    {
        if (DeleteFileW(p.c_str()))
        {
            report.removed.push_back(p.wstring());
        }
    }
}
catch (...)
{
}

bool isElevated() noexcept
{
    wil::unique_handle token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, token.put()))
    {
        return false;
    }
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    if (!GetTokenInformation(token.get(), TokenElevation, &elevation, sizeof(elevation), &size))
    {
        return false;
    }
    return elevation.TokenIsElevated != 0;
}

fs::path programFilesDir()
{
    fs::path p;
    THROW_IF_FAILED(knownFolder(FOLDERID_ProgramFiles, p));
    return p;
}

fs::path localAppDataDir()
{
    fs::path p;
    THROW_IF_FAILED(knownFolder(FOLDERID_LocalAppData, p));
    return p;
}

fs::path commonProgramsDir()
{
    fs::path p;
    THROW_IF_FAILED(knownFolder(FOLDERID_CommonPrograms, p));
    return p;
}

HRESULT createShortcut(const fs::path& lnk, const fs::path& target, const std::wstring& description) noexcept
try
{
    auto co = wil::CoInitializeEx(COINIT_APARTMENTTHREADED);
    auto link = wil::CoCreateInstance<IShellLinkW>(CLSID_ShellLink, CLSCTX_INPROC_SERVER);
    RETURN_IF_FAILED(link->SetPath(target.c_str()));
    RETURN_IF_FAILED(link->SetWorkingDirectory(target.parent_path().c_str()));
    RETURN_IF_FAILED(link->SetDescription(description.c_str()));
    RETURN_IF_FAILED(link->SetIconLocation(target.c_str(), 0));
    std::error_code ec;
    fs::create_directories(lnk.parent_path(), ec);
    auto file = link.query<IPersistFile>();
    RETURN_IF_FAILED(file->Save(lnk.c_str(), TRUE));
    return S_OK;
}
CATCH_RETURN()

} // namespace wickit::cli

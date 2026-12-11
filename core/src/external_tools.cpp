#include "omni/core/external_tools.h"

#include <windows.h>

#include <algorithm>
#include <vector>

namespace omni::external
{
namespace
{

bool isFile(const std::wstring& path) noexcept
{
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

// "X:\..." only: no UNC path (a handler makes no network access, CLAUDE.md §17), no device or
// "\\?\" path; vector_worker.exe refuses the same.
bool isDrivePath(std::wstring_view path) noexcept
{
    return path.size() >= 3 && ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) &&
           path[1] == L':' && (path[2] == L'\\' || path[2] == L'/');
}

// True when the process runs at high integrity or above (elevated administrator, SYSTEM). Such a
// process must not start a program named by the environment or by HKCU: a non-elevated process of
// the same user can change both (elevation through a thumbnail or a file dialog). Unknown: true.
bool isHighIntegrity() noexcept
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    {
        return true;
    }
    alignas(TOKEN_MANDATORY_LABEL) BYTE buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE] = {};
    DWORD bytes = 0;
    bool high = true;
    if (GetTokenInformation(token, TokenIntegrityLevel, buffer, sizeof(buffer), &bytes))
    {
        const auto* label = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buffer);
        const PUCHAR count = GetSidSubAuthorityCount(label->Label.Sid);
        if (count != nullptr && *count > 0)
        {
            high = *GetSidSubAuthority(label->Label.Sid, *count - 1) >= SECURITY_MANDATORY_HIGH_RID;
        }
    }
    CloseHandle(token);
    return high;
}

// "10.07.0" -> {10, 7, 0}; empty when not made of dot-separated numbers.
std::vector<unsigned> parseVersion(std::wstring_view text)
{
    std::vector<unsigned> parts;
    unsigned value = 0;
    bool digit = false;
    for (const wchar_t c : text)
    {
        if (c >= L'0' && c <= L'9')
        {
            if (value > 100000)
            {
                return {};
            }
            value = value * 10 + static_cast<unsigned>(c - L'0');
            digit = true;
        }
        else if (c == L'.' && digit)
        {
            parts.push_back(value);
            value = 0;
            digit = false;
        }
        else
        {
            return {};
        }
    }
    if (!digit)
    {
        return {};
    }
    parts.push_back(value);
    return parts;
}

std::wstring readString(HKEY key, const wchar_t* name)
{
    DWORD type = 0;
    DWORD bytes = 0;
    if (RegQueryValueExW(key, name, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS || type != REG_SZ ||
        bytes == 0 || bytes > 65536)
    {
        return {};
    }
    std::wstring text(bytes / sizeof(wchar_t) + 1, L'\0');
    if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE*>(text.data()), &bytes) != ERROR_SUCCESS ||
        type != REG_SZ)
    {
        return {};
    }
    text.resize(wcsnlen(text.c_str(), text.size()));
    return text;
}

bool fromRegistry(HKEY hive, const wchar_t* hiveName, Ghostscript& out)
{
    HKEY root = nullptr;
    if (RegOpenKeyExW(hive, L"Software\\GPL Ghostscript", 0, KEY_READ | KEY_WOW64_64KEY, &root) != ERROR_SUCCESS)
    {
        return false;
    }
    struct Candidate
    {
        std::vector<unsigned> version;
        std::wstring name;
    };
    std::vector<Candidate> candidates;
    for (DWORD i = 0; i < 1024; ++i)
    {
        wchar_t name[256] = {};
        DWORD length = static_cast<DWORD>(std::size(name));
        if (RegEnumKeyExW(root, i, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
        {
            break;
        }
        auto version = parseVersion(name);
        if (!version.empty() && version[0] >= kMinGhostscriptMajor)
        {
            candidates.push_back({std::move(version), name});
        }
    }
    std::ranges::sort(candidates, [](const Candidate& a, const Candidate& b) { return a.version > b.version; });
    bool found = false;
    for (const auto& c : candidates)
    {
        HKEY key = nullptr;
        if (RegOpenKeyExW(root, c.name.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS)
        {
            continue;
        }
        const std::wstring dll = readString(key, L"GS_DLL");
        RegCloseKey(key);
        const size_t slash = dll.find_last_of(L"\\/");
        if (!isDrivePath(dll) || slash == std::wstring::npos)
        {
            continue;
        }
        std::wstring exe = dll.substr(0, slash + 1) + L"gswin64c.exe";
        if (isFile(exe))
        {
            out.exe = std::move(exe);
            out.source = std::wstring(L"registry ") + hiveName + L"\\Software\\GPL Ghostscript\\" + c.name;
            out.version = c.name;
            found = true;
            break;
        }
    }
    RegCloseKey(root);
    return found;
}

} // namespace

bool findGhostscript(std::wstring_view moduleFolder, Ghostscript& out) noexcept
try
{
    out = {};
    const bool trustedOnly = isHighIntegrity(); // trustedOnly sources only: module folder, HKLM
    const DWORD needed = GetEnvironmentVariableW(kGhostscriptEnv, nullptr, 0);
    if (needed > 1 && needed <= 32768)
    {
        std::wstring value(needed, L'\0');
        const DWORD n = GetEnvironmentVariableW(kGhostscriptEnv, value.data(), needed);
        value.resize(n < needed ? n : 0);
        // "none" is always honoured (it only disables); a path only in a medium-integrity process.
        if (_wcsicmp(value.c_str(), L"none") == 0 || trustedOnly || !isDrivePath(value) || !isFile(value))
        {
            return false; // an explicit override never falls back to another copy
        }
        out.exe = value;
        out.source = std::wstring(L"environment ") + kGhostscriptEnv;
        return true;
    }
    if (!moduleFolder.empty() && isDrivePath(moduleFolder))
    {
        std::wstring exe(moduleFolder);
        if (exe.back() != L'\\' && exe.back() != L'/')
        {
            exe += L'\\';
        }
        exe += L"ghostscript\\bin\\gswin64c.exe";
        if (isFile(exe))
        {
            out.exe = std::move(exe);
            out.source = L"module folder";
            return true;
        }
    }
    return (!trustedOnly && fromRegistry(HKEY_CURRENT_USER, L"HKCU", out)) ||
           fromRegistry(HKEY_LOCAL_MACHINE, L"HKLM", out);
}
catch (...)
{
    return false;
}

bool available(std::wstring_view component, std::wstring_view moduleFolder) noexcept
{
    if (component == kGhostscript)
    {
        Ghostscript gs;
        return findGhostscript(moduleFolder, gs);
    }
    return false;
}

std::wstring describeMissing(std::wstring_view component)
{
    if (component == kGhostscript)
    {
        return L"Ghostscript (gswin64c.exe) not found: install GPL Ghostscript 10 or later (registry "
               L"Software\\GPL Ghostscript\\<version>, GS_DLL), put it in <modules>\\ghostscript\\bin, or set "
               L"OMNICODEC_GHOSTSCRIPT";
    }
    return std::wstring(L"unknown external component: ") + std::wstring(component);
}

} // namespace omni::external

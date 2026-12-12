#include "wickit/core/side_by_side.h"

#include <vector>

namespace wickit
{

std::wstring thisModuleFolder()
{
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&loadSideBySide), &module))
    {
        return {};
    }
    std::vector<wchar_t> buffer(MAX_PATH);
    for (;;)
    {
        const DWORD n = GetModuleFileNameW(module, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (n == 0)
        {
            return {};
        }
        if (n < buffer.size())
        {
            std::wstring path(buffer.data(), n);
            const size_t slash = path.find_last_of(L"\\/");
            return slash == std::wstring::npos ? std::wstring{} : path.substr(0, slash + 1);
        }
        if (buffer.size() >= 32768)
        {
            return {};
        }
        buffer.resize(buffer.size() * 2);
    }
}

HMODULE loadSideBySide(const wchar_t* name) noexcept
try
{
    const std::wstring folder = thisModuleFolder();
    if (folder.empty() || name == nullptr || *name == L'\0')
    {
        SetLastError(ERROR_MOD_NOT_FOUND);
        return nullptr;
    }
    const std::wstring path = folder + name;
    return LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
}
catch (...)
{
    SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return nullptr;
}

FARPROC WINAPI delayLoadHook(unsigned notify, PDelayLoadInfo info) noexcept
{
    if (notify != dliNotePreLoadLibrary || info == nullptr || info->szDll == nullptr)
    {
        return nullptr; // default handling for everything else
    }
    // Import names are ASCII file names ("heif.dll").
    wchar_t name[MAX_PATH] = {};
    for (size_t i = 0; info->szDll[i] != '\0'; ++i)
    {
        const auto c = static_cast<unsigned char>(info->szDll[i]);
        if (i + 1 >= MAX_PATH || c >= 0x80 || c == '\\' || c == '/' || c == ':')
        {
            return nullptr; // not a plain file name: let the load fail rather than search
        }
        name[i] = static_cast<wchar_t>(c);
    }
    // When this returns nullptr the helper would search with LoadLibraryExA: modules call
    // loadSideBySide() first, so the DLL is already loaded and this call cannot fail.
    return reinterpret_cast<FARPROC>(loadSideBySide(name));
}

} // namespace wickit

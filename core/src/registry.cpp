#include "wickit/core/registry.h"

#include <cstring>
#include <format>

#include <wil/registry.h>
#include <wil/resource.h>
#include <wil/result.h>

namespace wickit::reg
{

namespace
{

constexpr REGSAM kView = KEY_WOW64_64KEY;

std::wstring keyPath(const Root& root, Hive hive, std::wstring_view key)
{
    return root.path(hive, key);
}

// Opens an existing key. S_FALSE (and no key) when it does not exist.
HRESULT openKey(const Root& root, Hive hive, std::wstring_view key, REGSAM access, wil::unique_hkey& out) noexcept
try
{
    const std::wstring path = keyPath(root, hive, key);
    const LSTATUS status = RegOpenKeyExW(root.base(), path.c_str(), 0, access | kView, out.put());
    if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND)
    {
        return S_FALSE;
    }
    RETURN_IF_WIN32_ERROR(status);
    return S_OK;
}
CATCH_RETURN()

} // namespace

std::string_view hiveName(Hive hive) noexcept
{
    return hive == Hive::Classes ? "classes" : "software";
}

bool hiveFromName(std::string_view name, Hive& hive) noexcept
{
    if (name == "classes")
    {
        hive = Hive::Classes;
        return true;
    }
    if (name == "software")
    {
        hive = Hive::Software;
        return true;
    }
    return false;
}

Value Value::sz(std::wstring_view text)
{
    Value v;
    v.type = REG_SZ;
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t); // with the terminating null
    v.data.resize(bytes);
    std::memcpy(v.data.data(), text.data(), text.size() * sizeof(wchar_t));
    return v;
}

Value Value::dword(uint32_t value)
{
    Value v;
    v.type = REG_DWORD;
    v.data.resize(sizeof(uint32_t));
    std::memcpy(v.data.data(), &value, sizeof(value));
    return v;
}

Value Value::binary(std::span<const uint8_t> bytes)
{
    Value v;
    v.type = REG_BINARY;
    v.data.resize(bytes.size());
    std::memcpy(v.data.data(), bytes.data(), bytes.size());
    return v;
}

std::wstring Value::describe() const
{
    switch (type)
    {
    case REG_SZ:
    case REG_EXPAND_SZ: {
        std::wstring text(data.size() / sizeof(wchar_t), L'\0');
        std::memcpy(text.data(), data.data(), text.size() * sizeof(wchar_t));
        while (!text.empty() && text.back() == L'\0')
        {
            text.pop_back();
        }
        return std::format(L"{} \"{}\"", type == REG_SZ ? L"REG_SZ" : L"REG_EXPAND_SZ", text);
    }
    case REG_DWORD:
        if (data.size() == sizeof(uint32_t))
        {
            uint32_t v = 0;
            std::memcpy(&v, data.data(), sizeof(v));
            return std::format(L"REG_DWORD 0x{:x}", v);
        }
        break;
    default:
        break;
    }
    std::wstring hex = type == REG_BINARY ? L"REG_BINARY " : std::format(L"type {} ", type);
    for (const std::byte b : data)
    {
        hex += std::format(L"{:02X}", std::to_integer<unsigned>(b));
    }
    return hex;
}

Root Root::system()
{
    return Root(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Classes", L"SOFTWARE");
}

Root Root::test(std::wstring_view prefix)
{
    std::wstring p(prefix);
    while (!p.empty() && (p.back() == L'\\' || p.back() == L'/'))
    {
        p.pop_back();
    }
    Root r(HKEY_CURRENT_USER, p + L"\\Classes", p + L"\\Software");
    r.m_prefix = p;
    return r;
}

std::wstring Root::path(Hive hive, std::wstring_view key) const
{
    std::wstring p = hive == Hive::Classes ? m_classes : m_software;
    if (!key.empty())
    {
        p += L'\\';
        p += key;
    }
    return p;
}

std::wstring Root::describe(Hive hive, std::wstring_view key) const
{
    return (isSystem() ? L"HKLM\\" : L"HKCU\\") + path(hive, key);
}

std::wstring Root::id() const
{
    return isSystem() ? L"system" : L"test:" + m_prefix;
}

HRESULT readValue(const Root& root, Hive hive, std::wstring_view key, std::wstring_view name,
                  std::optional<Value>& out) noexcept
try
{
    out.reset();
    wil::unique_hkey k;
    RETURN_IF_FAILED(openKey(root, hive, key, KEY_QUERY_VALUE, k));
    if (!k)
    {
        return S_OK;
    }
    const std::wstring valueName(name);
    DWORD type = 0;
    DWORD size = 0;
    LSTATUS status = RegQueryValueExW(k.get(), valueName.c_str(), nullptr, &type, nullptr, &size);
    if (status == ERROR_FILE_NOT_FOUND)
    {
        return S_OK;
    }
    RETURN_IF_WIN32_ERROR(status);
    Value v;
    v.type = type;
    v.data.resize(size);
    status = RegQueryValueExW(k.get(), valueName.c_str(), nullptr, &type,
                              reinterpret_cast<BYTE*>(v.data.data()), &size);
    RETURN_IF_WIN32_ERROR(status);
    v.data.resize(size);
    v.type = type;
    out = std::move(v);
    return S_OK;
}
CATCH_RETURN()

HRESULT writeValue(const Root& root, Hive hive, std::wstring_view key, std::wstring_view name, const Value& value) noexcept
try
{
    const std::wstring path = keyPath(root, hive, key);
    wil::unique_hkey k;
    RETURN_IF_WIN32_ERROR(RegCreateKeyExW(root.base(), path.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                                          KEY_SET_VALUE | kView, nullptr, k.put(), nullptr));
    const std::wstring valueName(name);
    RETURN_IF_WIN32_ERROR(RegSetValueExW(k.get(), valueName.c_str(), 0, value.type,
                                         reinterpret_cast<const BYTE*>(value.data.data()),
                                         static_cast<DWORD>(value.data.size())));
    return S_OK;
}
CATCH_RETURN()

HRESULT createKey(const Root& root, Hive hive, std::wstring_view key) noexcept
try
{
    const std::wstring path = keyPath(root, hive, key);
    wil::unique_hkey k;
    RETURN_IF_WIN32_ERROR(RegCreateKeyExW(root.base(), path.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                                          KEY_QUERY_VALUE | kView, nullptr, k.put(), nullptr));
    return S_OK;
}
CATCH_RETURN()

HRESULT deleteValue(const Root& root, Hive hive, std::wstring_view key, std::wstring_view name) noexcept
try
{
    wil::unique_hkey k;
    RETURN_IF_FAILED(openKey(root, hive, key, KEY_SET_VALUE, k));
    if (!k)
    {
        return S_OK;
    }
    const std::wstring valueName(name);
    const LSTATUS status = RegDeleteValueW(k.get(), valueName.c_str());
    if (status == ERROR_FILE_NOT_FOUND)
    {
        return S_OK;
    }
    RETURN_IF_WIN32_ERROR(status);
    return S_OK;
}
CATCH_RETURN()

HRESULT keyExists(const Root& root, Hive hive, std::wstring_view key, bool& exists) noexcept
{
    wil::unique_hkey k;
    RETURN_IF_FAILED(openKey(root, hive, key, KEY_QUERY_VALUE, k));
    exists = static_cast<bool>(k);
    return S_OK;
}

HRESULT deleteTree(const Root& root, Hive hive, std::wstring_view key) noexcept
try
{
    RETURN_HR_IF(E_INVALIDARG, key.empty()); // never delete a hive root
    const std::wstring path = keyPath(root, hive, key);
    // RegDeleteTreeW does not take a view flag: open the key itself in the 64-bit view.
    wil::unique_hkey k;
    LSTATUS status = RegOpenKeyExW(root.base(), path.c_str(), 0, DELETE | KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE |
                                                                     KEY_SET_VALUE | kView,
                                   k.put());
    if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND)
    {
        return S_OK;
    }
    RETURN_IF_WIN32_ERROR(status);
    RETURN_IF_WIN32_ERROR(RegDeleteTreeW(k.get(), nullptr)); // contents
    k.reset();
    status = RegDeleteKeyExW(root.base(), path.c_str(), kView, 0); // the key itself
    if (status == ERROR_FILE_NOT_FOUND)
    {
        return S_OK;
    }
    RETURN_IF_WIN32_ERROR(status);
    return S_OK;
}
CATCH_RETURN()

HRESULT deleteKeyIfEmpty(const Root& root, Hive hive, std::wstring_view key) noexcept
try
{
    RETURN_HR_IF(E_INVALIDARG, key.empty());
    wil::unique_hkey k;
    RETURN_IF_FAILED(openKey(root, hive, key, KEY_QUERY_VALUE, k));
    if (!k)
    {
        return S_OK;
    }
    DWORD subkeys = 0;
    DWORD values = 0;
    RETURN_IF_WIN32_ERROR(RegQueryInfoKeyW(k.get(), nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr, &values,
                                           nullptr, nullptr, nullptr, nullptr));
    k.reset();
    if (subkeys != 0 || values != 0)
    {
        return S_FALSE;
    }
    const std::wstring path = keyPath(root, hive, key);
    const LSTATUS status = RegDeleteKeyExW(root.base(), path.c_str(), kView, 0);
    if (status == ERROR_FILE_NOT_FOUND)
    {
        return S_OK;
    }
    RETURN_IF_WIN32_ERROR(status);
    return S_OK;
}
CATCH_RETURN()

HRESULT deleteTestRoot(std::wstring_view prefix) noexcept
try
{
    RETURN_HR_IF(E_INVALIDARG, prefix.empty());
    const std::wstring path(prefix);
    const LSTATUS status = RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
    if (status == ERROR_FILE_NOT_FOUND)
    {
        return S_OK;
    }
    RETURN_IF_WIN32_ERROR(status);
    RegDeleteKeyExW(HKEY_CURRENT_USER, path.c_str(), kView, 0);
    return S_OK;
}
CATCH_RETURN()

} // namespace wickit::reg

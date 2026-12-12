// Registry access for registration: typed values, and a redirectable root so that the whole
// registration can be exercised under HKCU\<test key> without touching the machine.
// Always uses the 64-bit registry view.
#pragma once

#include <windows.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace wickit::reg
{

// The two trees registration writes to.
enum class Hive : uint8_t
{
    Classes,  // HKLM\SOFTWARE\Classes (seen as HKCR)
    Software, // HKLM\SOFTWARE
};

std::string_view hiveName(Hive hive) noexcept; // "classes" / "software"
bool hiveFromName(std::string_view name, Hive& hive) noexcept;

struct Value
{
    DWORD type = REG_NONE;
    std::vector<std::byte> data;

    static Value sz(std::wstring_view text);
    static Value dword(uint32_t v);
    static Value binary(std::span<const uint8_t> bytes);

    bool operator==(const Value&) const = default;

    // Readable form for logs and doctor: REG_SZ "text", REG_DWORD 0x1, REG_BINARY 0A0B...
    [[nodiscard]] std::wstring describe() const;
};

class Root
{
  public:
    // The real machine: HKLM\SOFTWARE\Classes and HKLM\SOFTWARE.
    static Root system();
    // Test root: HKCU\<prefix>\Classes and HKCU\<prefix>\Software. `prefix` is relative to HKCU.
    static Root test(std::wstring_view prefix);

    [[nodiscard]] bool isSystem() const noexcept
    {
        return m_base == HKEY_LOCAL_MACHINE;
    }
    [[nodiscard]] HKEY base() const noexcept
    {
        return m_base;
    }
    // Path of `key` relative to base().
    [[nodiscard]] std::wstring path(Hive hive, std::wstring_view key) const;
    // Full readable path, e.g. HKLM\SOFTWARE\Classes\.tga
    [[nodiscard]] std::wstring describe(Hive hive, std::wstring_view key) const;
    // "system" or "test:<prefix>": stored in install.json, which only applies to the same root.
    [[nodiscard]] std::wstring id() const;

  private:
    Root(HKEY base, std::wstring classes, std::wstring software)
        : m_base(base), m_classes(std::move(classes)), m_software(std::move(software))
    {
    }
    HKEY m_base;
    std::wstring m_classes;
    std::wstring m_software;
    std::wstring m_prefix;
};

// `name` empty = default value. Absent key or value: S_OK with `out` empty.
HRESULT readValue(const Root& root, Hive hive, std::wstring_view key, std::wstring_view name,
                  std::optional<Value>& out) noexcept;
// Creates the key when needed.
HRESULT writeValue(const Root& root, Hive hive, std::wstring_view key, std::wstring_view name, const Value& value) noexcept;
// S_OK when the value or key is already absent.
HRESULT deleteValue(const Root& root, Hive hive, std::wstring_view key, std::wstring_view name) noexcept;
// Creates the key (and its parents) without writing a value.
HRESULT createKey(const Root& root, Hive hive, std::wstring_view key) noexcept;
HRESULT keyExists(const Root& root, Hive hive, std::wstring_view key, bool& exists) noexcept;
// Deletes the key and all its subkeys; S_OK when absent.
HRESULT deleteTree(const Root& root, Hive hive, std::wstring_view key) noexcept;
// Deletes the key only when it has neither subkeys nor values. S_FALSE when kept.
HRESULT deleteKeyIfEmpty(const Root& root, Hive hive, std::wstring_view key) noexcept;
// Deletes HKCU\<prefix> entirely (test roots only).
HRESULT deleteTestRoot(std::wstring_view prefix) noexcept;

} // namespace wickit::reg

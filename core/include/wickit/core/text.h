// String helpers: UTF-16 <-> UTF-8, GUID and HRESULT formatting.
#pragma once

#include <windows.h>

#include <string>
#include <string_view>

namespace wickit
{

[[nodiscard]] std::string toUtf8(std::wstring_view text);
[[nodiscard]] std::wstring toUtf16(std::string_view text);

// "{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}"
[[nodiscard]] std::string guidToString(const GUID& guid);
[[nodiscard]] bool guidFromString(std::wstring_view text, GUID& guid) noexcept;

// "0x80004005 (Unspecified error)"
[[nodiscard]] std::string hresultToString(HRESULT hr);

} // namespace wickit

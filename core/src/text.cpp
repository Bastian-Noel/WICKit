#include "wickit/core/text.h"

#include <combaseapi.h>

#include <format>

namespace wickit
{

std::string toUtf8(std::wstring_view text)
{
    if (text.empty())
    {
        return {};
    }
    const int len = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr,
                                        nullptr);
    std::string result(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), len, nullptr, nullptr);
    return result;
}

std::wstring toUtf16(std::string_view text)
{
    if (text.empty())
    {
        return {};
    }
    const int len = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), len);
    return result;
}

std::string guidToString(const GUID& guid)
{
    wchar_t buffer[64] = {};
    const int n = StringFromGUID2(guid, buffer, static_cast<int>(std::size(buffer)));
    return n > 0 ? toUtf8(std::wstring_view(buffer, static_cast<size_t>(n - 1))) : std::string("{?}");
}

bool guidFromString(std::wstring_view text, GUID& guid) noexcept
{
    // IIDFromString needs a NUL-terminated "{...}" string of exactly 38 characters.
    if (text.size() != 38)
    {
        return false;
    }
    wchar_t buffer[39] = {};
    text.copy(buffer, 38);
    return SUCCEEDED(IIDFromString(buffer, &guid));
}

std::string hresultToString(HRESULT hr)
{
    wchar_t* message = nullptr;
    const DWORD len = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                         FORMAT_MESSAGE_IGNORE_INSERTS,
                                     nullptr, static_cast<DWORD>(hr), 0, reinterpret_cast<wchar_t*>(&message), 0,
                                     nullptr);
    std::wstring text;
    if (len > 0 && message != nullptr)
    {
        text.assign(message, len);
        while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' '))
        {
            text.pop_back();
        }
    }
    if (message != nullptr)
    {
        LocalFree(message);
    }
    const auto code = std::format("0x{:08X}", static_cast<unsigned long>(hr));
    return text.empty() ? code : std::format("{} ({})", code, toUtf8(text));
}

} // namespace wickit

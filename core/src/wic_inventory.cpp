#include "wickit/core/wic_inventory.h"

#include <wincodec.h>

#include <algorithm>
#include <cwctype>

#include <wil/com.h>
#include <wil/result_macros.h>

#include "wickit/core/registration.h"
#include "wickit/formats_generated.h"

namespace wickit::registration
{
namespace
{

std::wstring lower(std::wstring s)
{
    std::ranges::transform(s, s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return s;
}

// WIC strings: ask the length, then the text (length includes the terminator).
template <typename Get> std::wstring wicString(Get&& get)
{
    UINT len = 0;
    if (FAILED(get(0, nullptr, &len)) || len == 0)
    {
        return {};
    }
    std::wstring s(len, L'\0');
    if (FAILED(get(len, s.data(), &len)))
    {
        return {};
    }
    s.resize(len > 0 ? len - 1 : 0);
    return s;
}

bool isOurs(const CLSID& clsid) noexcept
{
    return std::ranges::any_of(formats::kAll, [&](const formats::Format& f) { return IsEqualCLSID(f.clsid, clsid); });
}

// CoInitializeEx for the scope, tolerating a thread already initialized in another mode.
class ComScope
{
  public:
    ComScope() noexcept : m_hr(CoInitializeEx(nullptr, COINIT_MULTITHREADED))
    {
    }
    ~ComScope()
    {
        if (SUCCEEDED(m_hr))
        {
            CoUninitialize();
        }
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;

    [[nodiscard]] bool usable() const noexcept
    {
        return SUCCEEDED(m_hr) || m_hr == RPC_E_CHANGED_MODE;
    }

  private:
    HRESULT m_hr;
};

} // namespace

HRESULT wicDecodersByExtension(std::map<std::wstring, std::vector<WicDecoderEntry>>& out) noexcept
try
{
    out.clear();
    ComScope com;
    RETURN_HR_IF(CO_E_NOTINITIALIZED, !com.usable());
    wil::com_ptr_nothrow<IWICImagingFactory> factory;
    RETURN_IF_FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    wil::com_ptr_nothrow<IEnumUnknown> en;
    RETURN_IF_FAILED(factory->CreateComponentEnumerator(WICDecoder, WICComponentEnumerateDefault, &en));
    wil::com_ptr_nothrow<IUnknown> item;
    while (en->Next(1, item.put(), nullptr) == S_OK)
    {
        auto info = item.try_query<IWICBitmapCodecInfo>();
        CLSID clsid{};
        if (!info || FAILED(info->GetCLSID(&clsid)))
        {
            continue;
        }
        WicDecoderEntry entry;
        entry.clsid = clsid;
        entry.ours = isOurs(clsid);
        if (entry.ours)
        {
            entry.works = true; // never instantiated here: our DLL may be the one being registered
        }
        else if (auto decoderInfo = item.try_query<IWICBitmapDecoderInfo>())
        {
            wil::com_ptr_nothrow<IWICBitmapDecoder> decoder;
            entry.works = SUCCEEDED(decoderInfo->CreateInstance(&decoder)) && decoder;
        }
        entry.name = wicString([&](UINT n, WCHAR* s, UINT* a) { return info->GetFriendlyName(n, s, a); });
        if (entry.name.empty())
        {
            entry.name = L"?";
        }
        const std::wstring exts = wicString([&](UINT n, WCHAR* s, UINT* a) { return info->GetFileExtensions(n, s, a); });
        size_t start = 0;
        while (start <= exts.size())
        {
            const size_t comma = std::min(exts.find(L',', start), exts.size());
            std::wstring e = lower(exts.substr(start, comma - start));
            std::erase_if(e, [](wchar_t c) { return c == L' '; });
            if (!e.empty())
            {
                out[e].push_back(entry);
            }
            start = comma + 1;
        }
    }
    return S_OK;
}
CATCH_RETURN()

std::vector<std::wstring> defaultExtensionsForMachine(std::string_view module, std::wstring_view dllPath,
                                                      std::vector<std::pair<std::wstring, std::wstring>>* skipped)
{
    std::map<std::wstring, std::vector<WicDecoderEntry>> byExt;
    if (FAILED(wicDecodersByExtension(byExt)))
    {
        if (skipped)
        {
            skipped->clear();
        }
        return defaultExtensions(module, dllPath);
    }
    return defaultExtensionsForMachine(module, dllPath, byExt, skipped);
}

std::vector<std::wstring> defaultExtensionsForMachine(std::string_view module, std::wstring_view dllPath,
                                                      const std::map<std::wstring, std::vector<WicDecoderEntry>>& byExt,
                                                      std::vector<std::pair<std::wstring, std::wstring>>* skipped)
{
    std::vector<std::wstring> exts = defaultExtensions(module, dllPath);
    if (skipped)
    {
        skipped->clear();
    }
    // Extensions of formats declared replace_windows: kept even when Windows has a decoder for them.
    std::vector<std::wstring> replacing;
    for (const auto& f : formats::kAll)
    {
        if (f.module == module && f.replaceWindows)
        {
            for (const auto e : f.extensions)
            {
                replacing.push_back(lower(std::wstring(e)));
            }
        }
    }
    std::erase_if(exts, [&](const std::wstring& e) {
        if (std::ranges::find(replacing, lower(e)) != replacing.end())
        {
            return false;
        }
        const auto it = byExt.find(lower(e));
        if (it == byExt.end())
        {
            return false;
        }
        const auto other =
            std::ranges::find_if(it->second, [](const WicDecoderEntry& d) { return !d.ours && d.works; });
        if (other == it->second.end())
        {
            return false;
        }
        if (skipped)
        {
            skipped->emplace_back(e, other->name);
        }
        return true;
    });
    return exts;
}

} // namespace wickit::registration

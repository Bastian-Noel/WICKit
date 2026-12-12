#include "wickit/core/openwith.h"

#include <wil/result.h>

#include "wickit/core/installer.h"

namespace wickit::openwith
{

bool isImageExtension(std::wstring_view extension) noexcept
{
    const formats::Format* f = registration::findExtension(extension);
    return f != nullptr && f->kind == formats::Kind::Picture;
}

HRESULT planOpenWith(const std::filesystem::path& exe, std::span<const std::wstring> extensions,
                     registration::ModulePlan& out) noexcept
try
{
    RETURN_HR_IF(E_INVALIDARG, !exe.is_absolute());
    out = registration::ModulePlan{};
    out.module = std::string(installer::kOpenWithOwner);
    out.dllPath = exe.wstring();
    const std::wstring prog(kProgId);
    const std::wstring quoted = L"\"" + exe.wstring() + L"\"";
    registration::OwnedKey key{reg::Hive::Classes, prog, {}};
    key.values.push_back(registration::ValueWrite{reg::Hive::Classes, prog, L"", reg::Value::sz(L"Image (WICKit)")});
    // No DefaultIcon on purpose: Windows then takes the icon of an extension from this ProgID too, so an extension
    // nobody opens would look "already iconed" to the icon pack (seen in Windows Sandbox on 2026-12-12).
    key.values.push_back(registration::ValueWrite{reg::Hive::Classes, prog + L"\\shell\\open\\command", L"",
                                                  reg::Value::sz(quoted + L" \"%1\"")});
    bool any = false;
    for (const auto& ext : extensions)
    {
        const formats::Format* f = registration::findExtension(ext);
        if (f == nullptr || f->kind != formats::Kind::Picture)
        {
            continue;
        }
        registration::ExtensionPlan e{ext, std::string(f->id), {}};
        e.values.push_back(
            registration::ValueWrite{reg::Hive::Classes, ext + L"\\OpenWithProgids", prog, reg::Value::sz(L"")});
        out.extensions.push_back(std::move(e));
        any = true;
    }
    if (any)
    {
        out.ownedKeys.push_back(std::move(key));
    }
    return S_OK;
}
CATCH_RETURN()

} // namespace wickit::openwith

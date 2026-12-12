#include "wickit/core/menu.h"

#include <wil/result.h>

#include "wickit/core/installer.h"

namespace wickit::menu
{

std::wstring verbKey(std::wstring_view extension, std::wstring_view verb)
{
    return L"SystemFileAssociations\\" + std::wstring(extension) + L"\\shell\\" + std::wstring(verb);
}

HRESULT planMenu(const std::filesystem::path& exe, std::span<const std::wstring> extensions, bool french,
                 registration::ModulePlan& out) noexcept
try
{
    RETURN_HR_IF(E_INVALIDARG, !exe.is_absolute());
    out = registration::ModulePlan{};
    out.module = std::string(installer::kMenuOwner);
    out.dllPath = exe.wstring();
    struct Verb
    {
        std::wstring_view name;
        const wchar_t* target;
        const wchar_t* labelFr;
        const wchar_t* labelEn;
    };
    const Verb verbs[] = {{kVerbPng, L"png", L"Convertir en PNG", L"Convert to PNG"},
                          {kVerbJpeg, L"jpeg", L"Convertir en JPEG", L"Convert to JPEG"}};
    for (const auto& ext : extensions)
    {
        const formats::Format* f = registration::findExtension(ext);
        RETURN_HR_IF(E_INVALIDARG, f == nullptr);
        for (const auto& v : verbs)
        {
            const std::wstring key = verbKey(ext, v.name);
            registration::OwnedKey k{reg::Hive::Classes, key, {}};
            k.values.push_back(registration::ValueWrite{reg::Hive::Classes, key, L"MUIVerb",
                                                        reg::Value::sz(french ? v.labelFr : v.labelEn)});
            k.values.push_back(
                registration::ValueWrite{reg::Hive::Classes, key, L"Icon", reg::Value::sz(L"\"" + exe.wstring() + L"\",0")});
            k.values.push_back(registration::ValueWrite{reg::Hive::Classes, key + L"\\command", L"",
                                                        reg::Value::sz(L"\"" + exe.wstring() + L"\" --to " + v.target + L" \"%1\"")});
            out.ownedKeys.push_back(std::move(k));
        }
        out.extensions.push_back(registration::ExtensionPlan{ext, std::string(f->id), {}});
    }
    return S_OK;
}
CATCH_RETURN()

} // namespace wickit::menu

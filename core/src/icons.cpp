#include "wickit/core/icons.h"

#include <shlwapi.h>

#include <algorithm>
#include <cwctype>

#include <wil/result.h>

#include "wickit/core/installer.h"

namespace wickit::icons
{

namespace
{

using reg::Hive;
using reg::Value;

std::wstring upper(std::wstring_view s)
{
    std::wstring out(s);
    std::ranges::transform(out, out.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); });
    return out;
}

bool nonEmptyString(const reg::Root& root, std::wstring_view key, std::wstring_view name)
{
    std::optional<Value> v;
    if (FAILED(reg::readValue(root, Hive::Classes, key, name, v)) || !v || (v->type != REG_SZ && v->type != REG_EXPAND_SZ))
    {
        return false;
    }
    const auto* p = reinterpret_cast<const wchar_t*>(v->data.data());
    return v->data.size() >= sizeof(wchar_t) && p[0] != L'\0';
}

std::wstring defaultValue(const reg::Root& root, std::wstring_view key)
{
    std::optional<Value> v;
    if (FAILED(reg::readValue(root, Hive::Classes, key, L"", v)) || !v || (v->type != REG_SZ && v->type != REG_EXPAND_SZ))
    {
        return {};
    }
    std::wstring s(reinterpret_cast<const wchar_t*>(v->data.data()), v->data.size() / sizeof(wchar_t));
    s.resize(wcsnlen(s.c_str(), s.size()));
    return s;
}

// Reads a string value of HKEY_CLASSES_ROOT; RRF_RT_REG_SZ also takes REG_EXPAND_SZ and expands it. Empty when absent.
std::wstring classesString(const std::wstring& subKey, const wchar_t* value)
{
    wchar_t buffer[MAX_PATH * 2] = {};
    DWORD size = sizeof(buffer);
    if (RegGetValueW(HKEY_CLASSES_ROOT, subKey.c_str(), value, RRF_RT_REG_SZ, nullptr, buffer,
                     &size) != ERROR_SUCCESS)
    {
        return {};
    }
    return buffer;
}

// True when `icon` is only the generic icon of the extension's perceived type
// (HKCR\SystemFileAssociations\<PerceivedType>\DefaultIcon, e.g. shell32.dll,-16823 for "image"). Our own
// registration writes PerceivedType=image, so AssocQueryStringW then answers with that generic picture icon even
// though no program gives the extension an icon (seen in Windows Sandbox on 2026-12-12).
bool isPerceivedTypeIcon(const std::wstring& ext, const wchar_t* icon)
{
    const std::wstring perceived = classesString(ext, L"PerceivedType");
    if (perceived.empty())
    {
        return false;
    }
    const std::wstring generic = classesString(L"SystemFileAssociations\\" + perceived + L"\\DefaultIcon", nullptr);
    return !generic.empty() && CompareStringOrdinal(generic.c_str(), -1, icon, -1, TRUE) == CSTR_EQUAL;
}

// True when `icon` ("C:\Program Files\WICKit\WICKit.exe", maybe quoted, maybe with ",index") is our own installed app:
// with the "Open with" entry (docs/WINDOWS_INTEGRATION.md §6.7) Windows takes the icon of an extension nobody opens from
// the exe of its OpenWithProgids ProgID. That is not an icon "provided by a program": the icon pack still gives ours
// (seen in Windows Sandbox on 2026-12-12: every extension looked taken once the entry was registered).
bool isOwnAppIcon(const wchar_t* icon, const std::filesystem::path& iconsDir)
{
    std::wstring s(icon);
    if (const size_t comma = s.rfind(L','); comma != std::wstring::npos)
    {
        s.resize(comma);
    }
    std::erase(s, L'"');
    const std::wstring own = (iconsDir.parent_path() / L"WICKit.exe").wstring();
    return CompareStringOrdinal(s.c_str(), -1, own.c_str(), -1, TRUE) == CSTR_EQUAL;
}

// ProgID the shell uses for `ext`. On the real machine the user's choice comes first (read only: UserChoice is
// protected by a hash and is never written), then the merged default of HKCR; in a test root, the root's own default.
std::wstring effectiveProgId(const reg::Root& root, const std::wstring& ext)
{
    if (root.isSystem())
    {
        wchar_t buffer[MAX_PATH] = {};
        DWORD size = sizeof(buffer);
        if (RegGetValueW(HKEY_CURRENT_USER,
                         (L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\" + ext + L"\\UserChoice").c_str(),
                         L"ProgId", RRF_RT_REG_SZ, nullptr, buffer, &size) == ERROR_SUCCESS &&
            buffer[0] != L'\0')
        {
            return buffer;
        }
        return classesString(ext, nullptr);
    }
    return defaultValue(root, ext);
}

} // namespace

IconSource iconSource(const reg::Root& root, std::wstring_view extension)
{
    const std::wstring ext(extension);
    IconSource s;
    s.progId = effectiveProgId(root, ext);
    // CurVer: the ProgID Windows really uses when the name is versionless ("Foo" -> "Foo.1").
    if (!s.progId.empty())
    {
        if (const std::wstring cur = defaultValue(root, s.progId + L"\\CurVer"); !cur.empty())
        {
            s.progId = cur;
        }
    }
    for (const std::wstring& base : {s.progId, ext})
    {
        if (base.empty())
        {
            continue;
        }
        const std::wstring key = base + L"\\DefaultIcon";
        const std::wstring icon = defaultValue(root, key);
        if (icon.empty())
        {
            // Defined for the current user only: HKCR shows it, our machine-wide key does not hold it.
            if (root.isSystem() && !classesString(key, nullptr).empty())
            {
                s.key = key;
                s.verdict = Verdict::PerUser;
                return s;
            }
            continue;
        }
        s.key = key;
        s.icon = icon;
        // A per-user override hides whatever is written machine-wide.
        if (root.isSystem())
        {
            wchar_t buffer[MAX_PATH * 2] = {};
            DWORD size = sizeof(buffer);
            if (RegGetValueW(HKEY_CURRENT_USER, (L"Software\\Classes\\" + key).c_str(), nullptr, RRF_RT_REG_SZ, nullptr,
                             buffer, &size) == ERROR_SUCCESS && buffer[0] != L'\0')
            {
                s.verdict = Verdict::PerUser;
                return s;
            }
        }
        s.verdict = Verdict::Provide;
        return s;
    }
    return s;
}

std::wstring_view logoFor(const formats::Format& format, std::wstring_view extension) noexcept
{
    for (const auto& o : format.iconOverrides)
    {
        if (o.extension == extension)
        {
            return o.icon;
        }
    }
    return format.icon;
}

std::wstring progId(std::wstring_view extension)
{
    return L"WICKit." + std::wstring(extension.starts_with(L'.') ? extension.substr(1) : extension);
}

Verdict decide(const reg::Root& root, std::wstring_view extension, const std::filesystem::path& iconsDir)
{
    const formats::Format* f = registration::findExtension(extension);
    const std::wstring_view logo = f ? logoFor(*f, extension) : std::wstring_view{};
    if (logo.empty())
    {
        return Verdict::NoLogo;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(iconsDir / (std::wstring(logo) + L".ico"), ec))
    {
        return Verdict::MissingFile;
    }
    const std::wstring ext(extension);
    if (root.isSystem())
    {
        // ASSOCSTR_DEFAULTICON: succeeds with a path when Windows draws an icon for this extension.
        // ASSOCF_INIT_IGNOREUNKNOWN (Shlwapi.h: "dont use the Unknown progid, instead fail"): without it an
        // extension nobody handles still answers with the generic "Unknown" icon (shell32.dll,0).
        // The generic icon of the perceived type does not count either (isPerceivedTypeIcon). Seen in Windows
        // Sandbox on 2026-12-12: without both checks every extension looked taken.
        wchar_t buffer[MAX_PATH * 2] = {};
        DWORD size = static_cast<DWORD>(std::size(buffer));
        const HRESULT hr =
            AssocQueryStringW(ASSOCF_INIT_IGNOREUNKNOWN, ASSOCSTR_DEFAULTICON, ext.c_str(), nullptr, buffer, &size);
        if (SUCCEEDED(hr) && buffer[0] != L'\0' && !isPerceivedTypeIcon(ext, buffer) && !isOwnAppIcon(buffer, iconsDir))
        {
            return Verdict::HasIcon;
        }
        // Our "Open with" ProgID (docs/WINDOWS_INTEGRATION.md §6.7) in OpenWithProgids makes AssocQueryString answer with
        // the icon of WICKit.exe, or a generic one, even for an extension whose program has its own icon (seen in Windows
        // Sandbox on 2026-12-12 for .png, .jpg and a test program). So the program's own DefaultIcon is also looked up by
        // hand: user's ProgID, then default ProgID, then the extension itself.
        if (const IconSource src = iconSource(root, ext); !src.icon.empty() || src.verdict == Verdict::PerUser)
        {
            return Verdict::HasIcon;
        }
    }
    else
    {
        if (nonEmptyString(root, ext + L"\\DefaultIcon", L""))
        {
            return Verdict::HasIcon;
        }
        const std::wstring prog = defaultValue(root, ext);
        if (!prog.empty() && nonEmptyString(root, prog + L"\\DefaultIcon", L""))
        {
            return Verdict::HasIcon;
        }
    }
    return defaultValue(root, ext).empty() ? Verdict::Provide : Verdict::Associated;
}

HRESULT planIcons(const reg::Root& root, const std::filesystem::path& iconsDir, std::span<const std::wstring> extensions,
                  std::span<const std::wstring> keep, IconPlan& out, const installer::IconReplaceRequest& replace,
                  std::span<const std::wstring> replacedKeep) noexcept
try
{
    RETURN_HR_IF(E_INVALIDARG, !iconsDir.is_absolute());
    out = IconPlan{};
    out.plan.module = std::string(installer::kIconsOwner);
    out.plan.dllPath = iconsDir.wstring();
    for (const auto& ext : extensions)
    {
        const formats::Format* f = registration::findExtension(ext);
        RETURN_HR_IF(E_INVALIDARG, f == nullptr);
        const bool owned = std::ranges::find(keep, ext) != keep.end();
        const std::wstring logo(logoFor(*f, ext));
        if (std::ranges::find(replacedKeep, ext) != replacedKeep.end() && replace.wants(ext) && !logo.empty())
        {
            out.replacements.push_back(registration::ExtensionPlan{ext, std::string(f->id), {}}); // stays replaced
            continue;
        }
        if (!owned)
        {
            if (const Verdict v = decide(root, ext, iconsDir); v != Verdict::Provide)
            {
                if (v == Verdict::HasIcon && replace.wants(ext))
                {
                    const IconSource src = iconSource(root, ext);
                    if (src.verdict != Verdict::Provide)
                    {
                        out.skipped.push_back(Skipped{ext, src.verdict});
                        continue;
                    }
                    registration::ExtensionPlan e{ext, std::string(f->id), {}};
                    e.values.push_back(registration::ValueWrite{Hive::Classes, src.key, L"",
                                                                Value::sz((iconsDir / (logo + L".ico")).wstring())});
                    out.replacements.push_back(std::move(e));
                    out.replaced.push_back(Replacement{ext, src.progId, src.icon});
                    continue;
                }
                out.skipped.push_back(Skipped{ext, v});
                continue;
            }
        }
        if (logo.empty())
        {
            continue;
        }
        const std::wstring prog = progId(ext);
        const std::wstring friendly = upper(ext.substr(1)) + L" image";
        registration::OwnedKey key{Hive::Classes, prog, {}};
        key.values.push_back(registration::ValueWrite{Hive::Classes, prog, L"", Value::sz(friendly)});
        key.values.push_back(registration::ValueWrite{Hive::Classes, prog, L"FriendlyTypeName", Value::sz(friendly)});
        key.values.push_back(registration::ValueWrite{Hive::Classes, prog + L"\\DefaultIcon", L"",
                                                      Value::sz((iconsDir / (logo + L".ico")).wstring())});
        out.plan.ownedKeys.push_back(std::move(key));

        registration::ExtensionPlan e{ext, std::string(f->id), {}};
        e.values.push_back(registration::ValueWrite{Hive::Classes, ext + L"\\OpenWithProgids", prog, Value::sz(L"")});
        // The extension has no default ProgID (checked by decide): ours becomes it, which is what gives the icon.
        // An extension we already own keeps what is recorded (its backup holds the original state).
        e.values.push_back(registration::ValueWrite{Hive::Classes, ext, L"", Value::sz(prog)});
        out.plan.extensions.push_back(std::move(e));
    }
    return S_OK;
}
CATCH_RETURN()

} // namespace wickit::icons

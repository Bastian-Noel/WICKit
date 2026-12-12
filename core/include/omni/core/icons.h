// Icon pack (docs/WINDOWS_INTEGRATION.md §6.4): which extensions get one of our logos, and the registration plan.
//
// Registry layout (docs/WINDOWS_REFERENCE.md, "Icon pack"):
//   HKCR\OmniCodec.<ext>                     (default) = "<EXT> image"... FriendlyTypeName = "<EXT> image"
//   HKCR\OmniCodec.<ext>\DefaultIcon         (default) = "<icons dir>\<logo>.ico"
//   HKCR\.<ext>\OpenWithProgids              OmniCodec.<ext> = ""
//   HKCR\.<ext>                              (default) = OmniCodec.<ext>   only when the extension has none
// An extension that Windows already draws an icon for, or that is associated to a program, is left alone.
#pragma once

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "omni/core/registration.h"
#include "omni/core/registry.h"

namespace omni::icons
{

// Logo name for an extension (".psb" -> "psb"), empty when the format has none.
std::wstring_view logoFor(const formats::Format& format, std::wstring_view extension) noexcept;
// ProgID of an extension: ".psd" -> "OmniCodec.psd".
std::wstring progId(std::wstring_view extension);

enum class Verdict
{
    Provide,       // no icon shown by Windows, no association: we provide ours
    HasIcon,       // Windows already shows an icon for the extension
    Associated,    // associated to a program that provides no icon: left alone
    NoLogo,        // the format has no logo
    MissingFile,   // the .ico file is not in the icons folder
};

// What `install --icons` would do for `extension`. For the real machine the answer comes from
// AssocQueryStringW(ASSOCSTR_DEFAULTICON); for a test root from the test root's own keys (the same
// lookup done by hand: extension -> ProgID -> DefaultIcon, or extension\DefaultIcon).
Verdict decide(const reg::Root& root, std::wstring_view extension, const std::filesystem::path& iconsDir);

struct Skipped
{
    std::wstring extension;
    Verdict verdict;
};

struct IconPlan
{
    registration::ModulePlan plan; // module "@icons"
    std::vector<Skipped> skipped;
};

// `keep`: extensions that already have our icon (kept without asking Windows again).
// Extensions are those of the installed modules; unknown ones are ignored.
HRESULT planIcons(const reg::Root& root, const std::filesystem::path& iconsDir, std::span<const std::wstring> extensions,
                  std::span<const std::wstring> keep, IconPlan& out) noexcept;

} // namespace omni::icons

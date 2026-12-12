// Explorer context menu "Convert to PNG / JPEG" (docs/WINDOWS_INTEGRATION.md §6.5): two static shell verbs per extension,
//   HKCR\SystemFileAssociations\<ext>\shell\OmniCodec.ConvertPng\   MUIVerb = "Convertir en PNG", Icon = "<exe>,0"
//   HKCR\SystemFileAssociations\<ext>\shell\OmniCodec.ConvertPng\command   (default) = "<exe>" --to png "%1"
// The keys are ours (deleted as a whole on uninstall); SystemFileAssociations\<ext> and \shell, when they do not exist,
// are recorded as created keys and removed again once empty.
#pragma once

#include <filesystem>
#include <span>
#include <string>
#include <string_view>

#include "omni/core/registration.h"

namespace omni::menu
{

inline constexpr std::wstring_view kVerbPng = L"OmniCodec.ConvertPng";
inline constexpr std::wstring_view kVerbJpeg = L"OmniCodec.ConvertJpeg";

// "SystemFileAssociations\.tga\shell\OmniCodec.ConvertPng"
std::wstring verbKey(std::wstring_view extension, std::wstring_view verb);

// Plan of the menu for `extensions` (each must belong to a format of formats.toml). plan.module = "@menu",
// plan.dllPath = `exe` (the windowless converter), plan.ownedKeys = the verbs, plan.extensions = the extensions
// (no values). `french`: label language (the machine's UI language when the caller asks Windows).
HRESULT planMenu(const std::filesystem::path& exe, std::span<const std::wstring> extensions, bool french,
                 registration::ModulePlan& out) noexcept;

} // namespace omni::menu

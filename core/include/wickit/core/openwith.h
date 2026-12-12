// Explorer "Open with" entry (docs/WINDOWS_INTEGRATION.md §6.7): WICKit appears in the "Open with" list of every image
// extension WICKit enables, without ever becoming the default program.
//   HKCR\WICKit.Image                          (default) = "Image (WICKit)"
//   HKCR\WICKit.Image\DefaultIcon              (default) = "<exe>",0
//   HKCR\WICKit.Image\shell\open\command       (default) = "<exe>" "%1"
//   HKCR\.<ext>\OpenWithProgids                WICKit.Image = ""   (REG_SZ, empty: learn.microsoft.com
//                                              /windows/win32/shell/how-to-include-an-application-on-the-open-with-dialog-box)
// The ProgID is ours (deleted as a whole); the per-extension value is saved before writing and removed again on uninstall.
// The default value of `.ext` and UserChoice are never read for writing: the default program does not change.
#pragma once

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "wickit/core/registration.h"

namespace wickit::openwith
{

inline constexpr std::wstring_view kProgId = L"WICKit.Image";

// True for the extensions that get the entry: image formats (formats.toml kind "picture"), not videos.
bool isImageExtension(std::wstring_view extension) noexcept;

// Plan for `extensions` (image extensions of installed modules; others are ignored). plan.module = "@openwith",
// plan.dllPath = `exe` (the installed WICKit.exe), plan.ownedKeys = the ProgID, plan.extensions = one value each.
// E_INVALIDARG when `exe` is not an absolute path.
HRESULT planOpenWith(const std::filesystem::path& exe, std::span<const std::wstring> extensions,
                     registration::ModulePlan& out) noexcept;

} // namespace wickit::openwith

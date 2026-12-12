// What WIC already decodes on this machine (CLAUDE.md §1: never replace what Windows handles
// by default; §10.3: doctor reports the decoder WIC actually sees).
#pragma once

#include <windows.h>

#include <map>
#include <string_view>
#include <utility>
#include <string>
#include <vector>

namespace wickit::registration
{

struct WicDecoderEntry
{
    std::wstring name; // FriendlyName
    CLSID clsid{};
    bool ours = false; // one of the decoders of formats.toml
    // The decoder can be instantiated. Windows lists WebP and JPEG XL decoders that are stubs
    // until the matching Store extension is installed: they fail with
    // WINCODEC_ERR_COMPONENTINITIALIZEFAILURE (seen in Windows Sandbox, docs/WINDOWS_REFERENCE.md).
    bool works = false;
};

// Decoders WIC lists, by lowercase extension (".webp"). Initializes COM on the calling
// thread when needed. Reads the real machine: WIC knows nothing about test roots.
HRESULT wicDecodersByExtension(std::map<std::wstring, std::vector<WicDecoderEntry>>& out) noexcept;

// Extensions of `module` checked by default: formats.toml defaults, minus those another
// installed decoder that works already handles (Windows' WebP decoder with its Store extension...).
// `skipped` receives each removed extension with the name of the decoder that handles it.
// If WIC cannot be queried, the formats.toml defaults are returned unchanged.
// `dllPath`: full path of the module DLL (formats whose plugin is missing are left out).
std::vector<std::wstring> defaultExtensionsForMachine(std::string_view module, std::wstring_view dllPath,
                                                      std::vector<std::pair<std::wstring, std::wstring>>* skipped = nullptr);
// Same, from an inventory already taken with wicDecodersByExtension (status lists every module
// with a single WIC enumeration).
std::vector<std::wstring> defaultExtensionsForMachine(std::string_view module, std::wstring_view dllPath,
                                                      const std::map<std::wstring, std::vector<WicDecoderEntry>>& byExt,
                                                      std::vector<std::pair<std::wstring, std::wstring>>* skipped = nullptr);

} // namespace wickit::registration

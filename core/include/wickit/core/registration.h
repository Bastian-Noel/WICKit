// Registration plan of a module: every key and value to write, computed from formats.toml
// without touching the registry. Values are those relevés in docs/WINDOWS_REFERENCE.md.
//
// Three kinds of entries:
//  - owned keys (decoder CLSID, category instance): belong to WICKit, deleted as a whole;
//  - owned values: named after an WICKit GUID inside a key shared with Windows (photo property
//    handler container associations), deleted one by one;
//  - extension values (Content Type, thumbnail handler, KindMap...): shared with Windows and
//    other software, saved before writing and restored on uninstall (see installer.h).
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "wickit/core/registry.h"
#include "wickit/formats_generated.h"

namespace wickit::registration
{

struct ValueWrite
{
    reg::Hive hive;
    std::wstring key;
    std::wstring name; // empty = default value
    reg::Value value;  // type REG_NONE: only create `key`, write no value
};

struct OwnedKey
{
    reg::Hive hive;
    std::wstring key;               // deleted with its subkeys on uninstall
    std::vector<ValueWrite> values; // written under `key` (or its subkeys)
};

struct ExtensionPlan
{
    std::wstring extension; // ".tga"
    std::string format;     // formats.toml id
    std::vector<ValueWrite> values;
};

struct ModulePlan
{
    std::string module;
    std::wstring dllPath;
    std::vector<OwnedKey> ownedKeys;
    std::vector<ValueWrite> ownedValues;
    std::vector<ExtensionPlan> extensions;
};

// Registry locations and CLSIDs (docs/WINDOWS_REFERENCE.md).
inline constexpr std::wstring_view kDecoderCategory = L"{7ED96837-96F0-4812-B211-F13C24117ED3}";
inline constexpr std::wstring_view kThumbnailProviderIid = L"{e357fccd-a995-4576-b01f-234630154e96}";
inline constexpr std::wstring_view kPhotoThumbnailProvider = L"{C7657C4A-9F68-40fa-A4DF-96BC08EB3551}";
inline constexpr std::wstring_view kPhotoPropertyHandler = L"{a38b883c-1682-497e-97b0-0a3a9e801682}";
inline constexpr std::wstring_view kKindMapKey = L"Microsoft\\Windows\\CurrentVersion\\Explorer\\KindMap";
inline constexpr std::wstring_view kPropertyHandlersKey =
    L"Microsoft\\Windows\\CurrentVersion\\PropertySystem\\PropertyHandlers";
// "Integration with Windows Photo Gallery and Windows Explorer" (learn.microsoft.com, wic
// -wic-integrationregentries): {Container Format GUID} = TIFF container GUID tells the photo
// property handler that the container "understands the same metadata query language paths" as
// TIFF, which WicFrame's metadata block (an IFD with exif/gps/xmp) does.
inline constexpr std::wstring_view kContainerAssociationsKey =
    L"Microsoft\\Windows\\CurrentVersion\\PhotoPropertyHandler\\ContainerAssociations";
inline constexpr std::wstring_view kTiffContainer = L"{163bcc30-e2e9-4f0b-961d-a3e9fdb788a3}";

// Product version written in the decoder "Version" value.
inline constexpr std::wstring_view kProductVersion = L"0.3.0.0";

const formats::Module* findModule(std::string_view id) noexcept;
// Module and format owning an extension (case-insensitive), or nullptr.
const formats::Format* findExtension(std::wstring_view extension) noexcept;
// True when the format's decoder can run with the module DLL at `dllPath` (full path): no
// formats.toml "requires_any", or at least one of those plugin files next to the DLL; and every
// "requires_external" component found (core/external_tools.h).
bool formatAvailable(const formats::Format& format, std::wstring_view dllPath) noexcept;

// Extensions checked by default for a module (formats.toml "default", implemented formats only,
// available next to `dllPath`).
std::vector<std::wstring> defaultExtensions(std::string_view module, std::wstring_view dllPath);

// Builds the plan of a WIC module for the given extensions (each must belong to the module).
// Formats with no selected extension are not registered at all.
// E_INVALIDARG for an unknown module, a non-WIC module, a foreign extension or a relative DLL path;
// E_NOTIMPL for a format whose decoder is not written (formats.toml "implemented = false");
// HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND) for a format whose required plugin is missing.
HRESULT planModule(std::string_view module, std::wstring_view dllPath, std::span<const std::wstring> extensions,
                   ModulePlan& out) noexcept;

} // namespace wickit::registration

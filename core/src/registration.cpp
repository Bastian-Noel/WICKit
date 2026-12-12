#include "wickit/core/registration.h"
#include "wickit/core/external_tools.h"

#include <algorithm>
#include <cwctype>

#include <wincodec.h>

#include <wil/result.h>

#include "wickit/core/image.h"
#include "wickit/core/text.h"

namespace wickit::registration
{

namespace
{

std::wstring lower(std::wstring_view s)
{
    std::wstring out(s);
    std::ranges::transform(out, out.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return out;
}

std::wstring guidText(const GUID& guid)
{
    return toUtf16(guidToString(guid));
}

std::wstring join(std::span<const std::wstring_view> items)
{
    std::wstring out;
    for (const auto item : items)
    {
        out += out.empty() ? L"" : L",";
        out += item;
    }
    return out;
}

PixelFormat toCorePixelFormat(formats::PixelFormat pf) noexcept
{
    switch (pf)
    {
    case formats::PixelFormat::Rgba16:
        return PixelFormat::Rgba16;
    case formats::PixelFormat::RgbaHalf:
        return PixelFormat::RgbaHalf;
    case formats::PixelFormat::RgbaFloat:
        return PixelFormat::RgbaFloat;
    default:
        return PixelFormat::Bgra8;
    }
}

void addDecoderKeys(const formats::Format& f, std::wstring_view dllPath, std::span<const std::wstring> extensions,
                    ModulePlan& plan)
{
    using reg::Hive;
    using reg::Value;
    const std::wstring clsid = guidText(f.clsid);
    const std::wstring friendly = L"WICKit " + std::wstring(f.name) + L" Decoder";

    OwnedKey decoder{Hive::Classes, L"CLSID\\" + clsid, {}};
    const auto add = [&](std::wstring_view sub, std::wstring_view name, Value v) {
        std::wstring key = decoder.key;
        if (!sub.empty())
        {
            key += L'\\';
            key += sub;
        }
        decoder.values.push_back(ValueWrite{Hive::Classes, std::move(key), std::wstring(name), std::move(v)});
    };

    // Only the selected extensions: WIC also matches decoders by extension.
    std::wstring exts;
    for (const auto& e : extensions)
    {
        exts += exts.empty() ? L"" : L",";
        exts += e;
    }

    add(L"", L"FriendlyName", Value::sz(friendly));
    add(L"", L"Description", Value::sz(friendly));
    add(L"", L"Author", Value::sz(L"WICKit contributors"));
    add(L"", L"Vendor", Value::sz(guidText(formats::kVendor)));
    add(L"", L"Version", Value::sz(kProductVersion));
    add(L"", L"SpecVersion", Value::sz(L"1.0.0.0"));
    add(L"", L"ContainerFormat", Value::sz(guidText(f.container)));
    add(L"", L"FileExtensions", Value::sz(exts));
    add(L"", L"MimeTypes", Value::sz(join(f.mimeTypes)));
    add(L"", L"SupportAnimation", Value::dword(f.animation ? 1 : 0));
    add(L"", L"SupportChromaKey", Value::dword(0));
    add(L"", L"SupportLossless", Value::dword(f.lossless ? 1 : 0));
    add(L"", L"SupportMultiframe", Value::dword(f.multiframe ? 1 : 0));
    add(L"InprocServer32", L"", Value::sz(dllPath));
    add(L"InprocServer32", L"ThreadingModel", Value::sz(L"Both"));
    for (const auto pf : f.pixelFormats)
    {
        // Empty key named after the pixel format GUID (REG_NONE: create the key only).
        decoder.values.push_back(ValueWrite{Hive::Classes, decoder.key + L"\\Formats\\" +
                                                                guidText(toWicGuid(toCorePixelFormat(pf))),
                                            L"", Value{}});
    }
    for (size_t i = 0; i < f.patterns.size(); ++i)
    {
        const auto& p = f.patterns[i];
        const std::wstring sub = L"Patterns\\" + std::to_wstring(i);
        add(sub, L"Position", Value::dword(p.position));
        add(sub, L"Length", Value::dword(static_cast<uint32_t>(p.bytes.size())));
        add(sub, L"Pattern", Value::binary(p.bytes));
        add(sub, L"Mask", Value::binary(p.mask));
    }
    plan.ownedKeys.push_back(std::move(decoder));

    // Metadata of the frames is laid out like TIFF (one IFD block): let the photo property handler use
    // the TIFF query paths for this container (Explorer details pane, search).
    plan.ownedValues.push_back(ValueWrite{Hive::Software, std::wstring(kContainerAssociationsKey),
                                          guidText(f.container), Value::sz(kTiffContainer)});

    OwnedKey instance{Hive::Classes, L"CLSID\\" + std::wstring(kDecoderCategory) + L"\\Instance\\" + clsid, {}};
    instance.values.push_back(ValueWrite{Hive::Classes, instance.key, L"CLSID", Value::sz(clsid)});
    instance.values.push_back(ValueWrite{Hive::Classes, instance.key, L"FriendlyName", Value::sz(friendly)});
    plan.ownedKeys.push_back(std::move(instance));
}

// Property lists of the Details tab, Preview Pane, tooltip and Extended Tiles views, as Microsoft registers them for its own
// WIC image formats (survey of .jxl, docs/WINDOWS_REFERENCE.md). Written under SystemFileAssociations\<ext>: Explorer then
// shows size, camera, exposure... of the photo property handler for our extensions too.
struct PropertyList
{
    const wchar_t* name;
    const wchar_t* value;
};
constexpr PropertyList kPhotoPropertyLists[] = {
    {L"FullDetails",
     L"prop:System.PropGroup.Description;System.Title;System.Subject;System.Rating;System.Keywords;*System.Photo.PeopleNames;"
     L"System.Comment;System.PropGroup.Origin;System.Author;System.Photo.DateTaken;System.ApplicationName;System.DateAcquired;"
     L"System.Copyright;System.PropGroup.Image;System.Image.ImageID;System.Image.Dimensions;System.Image.HorizontalSize;"
     L"System.Image.VerticalSize;System.Image.HorizontalResolution;System.Image.VerticalResolution;System.Image.BitDepth;"
     L"System.Image.Compression;System.Image.ResolutionUnit;System.Image.ColorSpace;System.Image.CompressedBitsPerPixel;"
     L"System.PropGroup.Camera;System.Photo.CameraManufacturer;System.Photo.CameraModel;System.Photo.FNumber;"
     L"System.Photo.ExposureTime;System.Photo.ISOSpeed;System.Photo.ExposureBias;System.Photo.FocalLength;"
     L"System.Photo.MaxAperture;System.Photo.MeteringMode;System.Photo.SubjectDistance;System.Photo.Flash;"
     L"System.Photo.FlashEnergy;System.Photo.FocalLengthInFilm;System.PropGroup.PhotoAdvanced;System.Photo.LensManufacturer;"
     L"System.Photo.LensModel;System.Photo.FlashManufacturer;System.Photo.FlashModel;System.Photo.CameraSerialNumber;"
     L"System.Photo.Contrast;System.Photo.Brightness;System.Photo.LightSource;System.Photo.ExposureProgram;"
     L"System.Photo.Saturation;System.Photo.Sharpness;System.Photo.WhiteBalance;System.Photo.PhotometricInterpretation;"
     L"System.Photo.DigitalZoom;System.Photo.EXIFVersion;System.PropGroup.GPS;*System.GPS.Latitude;*System.GPS.Longitude;"
     L"*System.GPS.Altitude;System.PropGroup.FileSystem;System.ItemNameDisplay;System.ItemType;System.ItemFolderPathDisplay;"
     L"System.DateCreated;System.DateModified;System.Size;System.FileAttributes;System.OfflineAvailability;"
     L"System.OfflineStatus;System.SharedWith;System.FileOwner;System.ComputerName"},
    {L"PreviewDetails",
     L"prop:System.Photo.DateTaken;System.Keywords;*System.Photo.PeopleNames;System.Rating;*System.Image.Dimensions;"
     L"*System.Size;System.Title;System.Author;System.Comment;*System.OfflineAvailability;*System.OfflineStatus;"
     L"System.Photo.CameraManufacturer;System.Photo.CameraModel;System.Subject;*System.Photo.FNumber;"
     L"*System.Photo.ExposureTime;*System.Photo.ISOSpeed;*System.Photo.ExposureBias;*System.Photo.FocalLength;"
     L"*System.Photo.MaxAperture;*System.Photo.MeteringMode;*System.Photo.SubjectDistance;*System.Photo.Flash;"
     L"*System.Photo.FlashEnergy;*System.Photo.FocalLengthInFilm;*System.DateCreated;*System.DateModified;*System.SharedWith"},
    {L"InfoTip", L"prop:System.Photo.DateTaken;System.Keywords;*System.Photo.PeopleNames;System.Rating;*System.Image.Dimensions;"
                 L"*System.Size;System.Title"},
    {L"ExtendedTileInfo", L"prop:System.CanonicalType;System.Size;System.DateModified;System.Photo.DateTaken;"
                          L"System.Image.Dimensions;System.OfflineAvailability"},
};

ExtensionPlan extensionValues(const formats::Format& f, const std::wstring& ext)
{
    using reg::Hive;
    using reg::Value;
    ExtensionPlan e{ext, std::string(f.id), {}};
    const bool picture = f.kind == formats::Kind::Picture;
    e.values.push_back(ValueWrite{Hive::Classes, ext, L"Content Type", Value::sz(f.mimeTypes[0])});
    e.values.push_back(ValueWrite{Hive::Classes, ext, L"PerceivedType", Value::sz(picture ? L"image" : L"video")});
    if (picture)
    {
        // Windows' own photo thumbnail provider and property handler read the file through WIC.
        e.values.push_back(ValueWrite{Hive::Classes, ext + L"\\ShellEx\\" + std::wstring(kThumbnailProviderIid), L"",
                                      Value::sz(kPhotoThumbnailProvider)});
        e.values.push_back(ValueWrite{Hive::Software, std::wstring(kPropertyHandlersKey) + L"\\" + ext, L"",
                                      Value::sz(kPhotoPropertyHandler)});
        for (const auto& list : kPhotoPropertyLists)
        {
            e.values.push_back(
                ValueWrite{Hive::Classes, L"SystemFileAssociations\\" + ext, list.name, Value::sz(list.value)});
        }
    }
    e.values.push_back(ValueWrite{Hive::Software, std::wstring(kKindMapKey), ext, Value::sz(picture ? L"picture" : L"video")});
    return e;
}

} // namespace

const formats::Module* findModule(std::string_view id) noexcept
{
    for (const auto& m : formats::kModules)
    {
        if (m.id == id)
        {
            return &m;
        }
    }
    return nullptr;
}

const formats::Format* findExtension(std::wstring_view extension) noexcept
try
{
    const std::wstring wanted = lower(extension);
    for (const auto& f : formats::kAll)
    {
        for (const auto e : f.extensions)
        {
            if (e == wanted)
            {
                return &f;
            }
        }
    }
    return nullptr;
}
catch (...)
{
    return nullptr;
}

bool formatAvailable(const formats::Format& format, std::wstring_view dllPath) noexcept
try
{
    const size_t slash = dllPath.find_last_of(L'\\');
    for (const auto component : format.requiresExternal)
    {
        if (slash == std::wstring_view::npos || !external::available(component, dllPath.substr(0, slash + 1)))
        {
            return false;
        }
    }
    if (format.requiresAny.empty())
    {
        return true;
    }
    if (slash == std::wstring_view::npos)
    {
        return false;
    }
    for (const auto name : format.requiresAny)
    {
        const std::wstring path = std::wstring(dllPath.substr(0, slash + 1)) + std::wstring(name);
        const DWORD attributes = GetFileAttributesW(path.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
        {
            return true;
        }
    }
    return false;
}
catch (...)
{
    return false;
}

std::vector<std::wstring> defaultExtensions(std::string_view module, std::wstring_view dllPath)
{
    std::vector<std::wstring> out;
    for (const auto& f : formats::kAll)
    {
        if (f.module == module && f.enabledByDefault && f.implemented && formatAvailable(f, dllPath))
        {
            for (const auto e : f.extensions)
            {
                out.emplace_back(e);
            }
        }
    }
    return out;
}

HRESULT planModule(std::string_view module, std::wstring_view dllPath, std::span<const std::wstring> extensions,
                   ModulePlan& out) noexcept
try
{
    const formats::Module* m = findModule(module);
    RETURN_HR_IF(E_INVALIDARG, m == nullptr || !m->isWic);
    // Full path only: the host process must never search for our DLL (CLAUDE.md §4).
    RETURN_HR_IF(E_INVALIDARG, dllPath.size() < 3 || dllPath[1] != L':' || dllPath[2] != L'\\');

    std::vector<std::wstring> selected;
    for (const auto& e : extensions)
    {
        const formats::Format* f = findExtension(e);
        RETURN_HR_IF(E_INVALIDARG, f == nullptr || f->module != module);
        // A format whose decoder is not written must never be registered (CLAUDE.md §2, rule 4).
        RETURN_HR_IF(E_NOTIMPL, !f->implemented);
        RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND), !formatAvailable(*f, dllPath));
        std::wstring le = lower(e);
        if (std::ranges::find(selected, le) == selected.end())
        {
            selected.push_back(std::move(le));
        }
    }

    ModulePlan plan;
    plan.module = std::string(module);
    plan.dllPath = std::wstring(dllPath);
    // Formats.toml order, so that plans (and install.json) are stable.
    for (const auto& f : formats::kAll)
    {
        if (f.module != module)
        {
            continue;
        }
        std::vector<std::wstring> mine;
        for (const auto e : f.extensions)
        {
            if (std::ranges::find(selected, e) != selected.end())
            {
                mine.emplace_back(e);
            }
        }
        if (mine.empty())
        {
            continue;
        }
        addDecoderKeys(f, dllPath, mine, plan);
        for (const auto& e : mine)
        {
            plan.extensions.push_back(extensionValues(f, e));
        }
    }
    out = std::move(plan);
    return S_OK;
}
CATCH_RETURN()

} // namespace wickit::registration

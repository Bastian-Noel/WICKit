// omniprobe — decode a file through WIC and report what happened (CLAUDE.md §14.1).
//
//   omniprobe <file> [--out <png>] [--frame <n>]
//       "system" mode: Windows picks the decoder (CreateDecoderFromStream), as Explorer does.
//   omniprobe <file> --dll <module.dll> --clsid {decoder} [--out <png>] [--frame <n>]
//       "inproc" mode: the DLL is loaded directly, without any registration.
//   omniprobe --list-decoders
//       lists the WIC decoders registered on this machine.
//
// Exit codes: 0 success, 1 usage error, 2 decoding/probing failure, 3 output failure.

#include <windows.h>
#include <shlwapi.h>
#include <wincodec.h>

#include <chrono>
#include <cstdio>
#include <optional>
#include <print>
#include <string>
#include <vector>

#include <wil/com.h>
#include <wil/resource.h>
#include <wil/result.h>

#include "omni/core/text.h"

namespace
{

using omni::guidToString;
using omni::hresultToString;
using omni::toUtf8;

enum ExitCode : int
{
    kOk = 0,
    kUsage = 1,
    kDecodeFailed = 2,
    kOutputFailed = 3,
};

struct Options
{
    std::wstring input;
    std::wstring output;
    std::wstring dll;
    std::optional<CLSID> clsid;
    UINT frame = 0;
    bool listDecoders = false;
};

// Failure with the step that failed, reported to the user.
struct ProbeError
{
    std::string step;
    HRESULT hr;
    int exitCode;
};

void check(HRESULT hr, const char* step, int exitCode = kDecodeFailed)
{
    if (FAILED(hr))
    {
        throw ProbeError{step, hr, exitCode};
    }
}

class Stopwatch
{
  public:
    double elapsedMs() const
    {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - m_start).count();
    }

  private:
    std::chrono::steady_clock::time_point m_start = std::chrono::steady_clock::now();
};

void printUsage()
{
    std::println(stderr, "usage:");
    std::println(stderr, "  omniprobe <file> [--out <file.png>] [--frame <n>]");
    std::println(stderr, "  omniprobe <file> --dll <module.dll> --clsid {{decoder-clsid}} [--out <file.png>] [--frame <n>]");
    std::println(stderr, "  omniprobe --list-decoders");
}

std::optional<Options> parseArgs(int argc, wchar_t** argv)
{
    Options opt;
    for (int i = 1; i < argc; ++i)
    {
        const std::wstring_view arg = argv[i];
        const bool hasValue = i + 1 < argc;
        if (arg == L"--list-decoders")
        {
            opt.listDecoders = true;
        }
        else if (arg == L"--out" && hasValue)
        {
            opt.output = argv[++i];
        }
        else if (arg == L"--dll" && hasValue)
        {
            opt.dll = argv[++i];
        }
        else if (arg == L"--clsid" && hasValue)
        {
            CLSID clsid{};
            if (!omni::guidFromString(argv[++i], clsid))
            {
                std::println(stderr, "error: invalid CLSID (expected {{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}})");
                return std::nullopt;
            }
            opt.clsid = clsid;
        }
        else if (arg == L"--frame" && hasValue)
        {
            wchar_t* end = nullptr;
            const unsigned long value = wcstoul(argv[++i], &end, 10);
            if (end == nullptr || *end != L'\0')
            {
                std::println(stderr, "error: invalid frame index");
                return std::nullopt;
            }
            opt.frame = static_cast<UINT>(value);
        }
        else if (!arg.starts_with(L"--") && opt.input.empty())
        {
            opt.input = arg;
        }
        else
        {
            std::println(stderr, "error: unexpected argument '{}'", toUtf8(arg));
            return std::nullopt;
        }
    }
    if (opt.listDecoders)
    {
        return opt;
    }
    if (opt.input.empty() || (opt.dll.empty() != !opt.clsid.has_value()))
    {
        return std::nullopt;
    }
    return opt;
}

std::wstring fullPath(const std::wstring& path)
{
    const DWORD len = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (len == 0)
    {
        return path;
    }
    std::wstring result(len, L'\0');
    const DWORD written = GetFullPathNameW(path.c_str(), len, result.data(), nullptr);
    result.resize(written);
    return result;
}

// Reads a WIC "GetXxx(UINT, WCHAR*, UINT*)" string property.
template <typename Fn> std::string wicString(Fn&& getter)
{
    UINT len = 0;
    if (FAILED(getter(0, nullptr, &len)) || len == 0)
    {
        return {};
    }
    std::wstring value(len, L'\0');
    if (FAILED(getter(len, value.data(), &len)))
    {
        return {};
    }
    while (!value.empty() && value.back() == L'\0')
    {
        value.pop_back();
    }
    return toUtf8(value);
}

std::string pixelFormatName(IWICImagingFactory* factory, const WICPixelFormatGUID& format)
{
    wil::com_ptr_nothrow<IWICComponentInfo> info;
    if (FAILED(factory->CreateComponentInfo(format, &info)))
    {
        return guidToString(format);
    }
    auto pfInfo = info.try_query<IWICPixelFormatInfo>();
    std::string name = wicString([&](UINT n, WCHAR* s, UINT* a) { return info->GetFriendlyName(n, s, a); });
    if (pfInfo)
    {
        UINT bpp = 0;
        UINT channels = 0;
        pfInfo->GetBitsPerPixel(&bpp);
        pfInfo->GetChannelCount(&channels);
        return std::format("{} ({} bpp, {} channels)", name, bpp, channels);
    }
    return name;
}

int listDecoders(IWICImagingFactory* factory)
{
    wil::com_ptr<IUnknown> unknown;
    wil::com_ptr<IEnumUnknown> enumerator;
    check(factory->CreateComponentEnumerator(WICDecoder, WICComponentEnumerateDefault, &enumerator),
          "CreateComponentEnumerator");
    ULONG fetched = 0;
    while (enumerator->Next(1, unknown.put(), &fetched) == S_OK && fetched == 1)
    {
        auto info = unknown.try_query<IWICBitmapDecoderInfo>();
        if (!info)
        {
            continue;
        }
        CLSID clsid{};
        info->GetCLSID(&clsid);
        const auto name = wicString([&](UINT n, WCHAR* s, UINT* a) { return info->GetFriendlyName(n, s, a); });
        const auto exts = wicString([&](UINT n, WCHAR* s, UINT* a) { return info->GetFileExtensions(n, s, a); });
        std::println("{}  {}  [{}]", guidToString(clsid), name, exts);
    }
    return kOk;
}

void printDecoderInfo(IWICBitmapDecoder* decoder)
{
    wil::com_ptr_nothrow<IWICBitmapDecoderInfo> info;
    const HRESULT hr = decoder->GetDecoderInfo(&info);
    if (FAILED(hr))
    {
        std::println("decoder       : (GetDecoderInfo failed: {})", hresultToString(hr));
        return;
    }
    CLSID clsid{};
    info->GetCLSID(&clsid);
    std::println("decoder       : {}",
                 wicString([&](UINT n, WCHAR* s, UINT* a) { return info->GetFriendlyName(n, s, a); }));
    std::println("decoder clsid : {}", guidToString(clsid));
    std::println("author        : {}", wicString([&](UINT n, WCHAR* s, UINT* a) { return info->GetAuthor(n, s, a); }));
    std::println("version       : {}",
                 wicString([&](UINT n, WCHAR* s, UINT* a) { return info->GetVersion(n, s, a); }));
}

void printColorContexts(IWICImagingFactory* factory, IWICBitmapFrameDecode* frame)
{
    UINT count = 0;
    HRESULT hr = frame->GetColorContexts(0, nullptr, &count);
    if (FAILED(hr))
    {
        std::println("color         : GetColorContexts failed: {}", hresultToString(hr));
        return;
    }
    if (count == 0)
    {
        std::println("color         : no color context");
        return;
    }
    std::vector<wil::com_ptr<IWICColorContext>> owned(count);
    std::vector<IWICColorContext*> raw(count);
    for (UINT i = 0; i < count; ++i)
    {
        check(factory->CreateColorContext(owned[i].put()), "CreateColorContext");
        raw[i] = owned[i].get();
    }
    check(frame->GetColorContexts(count, raw.data(), &count), "GetColorContexts");
    for (UINT i = 0; i < count; ++i)
    {
        WICColorContextType type{};
        raw[i]->GetType(&type);
        if (type == WICColorContextProfile)
        {
            UINT bytes = 0;
            raw[i]->GetProfileBytes(0, nullptr, &bytes);
            std::println("color [{}]     : ICC profile, {} bytes", i, bytes);
        }
        else
        {
            UINT space = 0;
            raw[i]->GetExifColorSpace(&space);
            std::println("color [{}]     : EXIF color space {}", i, space);
        }
    }
}

void printMetadata(IWICBitmapFrameDecode* frame)
{
    wil::com_ptr_nothrow<IWICMetadataQueryReader> reader;
    HRESULT hr = frame->GetMetadataQueryReader(&reader);
    if (FAILED(hr))
    {
        std::println("metadata      : none ({})", hresultToString(hr));
        return;
    }
    wil::com_ptr_nothrow<IEnumString> names;
    hr = reader->GetEnumerator(&names);
    if (FAILED(hr))
    {
        std::println("metadata      : enumeration failed ({})", hresultToString(hr));
        return;
    }
    std::string list;
    wil::unique_cotaskmem_string name;
    ULONG fetched = 0;
    while (names->Next(1, name.put(), &fetched) == S_OK && fetched == 1)
    {
        list += (list.empty() ? "" : ", ") + toUtf8(name.get());
    }
    std::println("metadata      : {}", list.empty() ? "(empty)" : list);
}

void printThumbnail(const char* label, HRESULT hr, IWICBitmapSource* thumb)
{
    if (SUCCEEDED(hr) && thumb != nullptr)
    {
        UINT w = 0;
        UINT h = 0;
        thumb->GetSize(&w, &h);
        std::println("{}: {}x{}", label, w, h);
    }
    else
    {
        std::println("{}: none ({})", label, hresultToString(hr));
    }
}

void writePng(IWICImagingFactory* factory, IWICBitmapSource* source, IWICBitmapFrameDecode* frame,
              const std::wstring& path)
{
    constexpr int kOut = kOutputFailed;
    wil::com_ptr<IStream> stream;
    check(SHCreateStreamOnFileEx(path.c_str(), STGM_WRITE | STGM_CREATE | STGM_SHARE_DENY_WRITE, FILE_ATTRIBUTE_NORMAL,
                                 TRUE, nullptr, &stream),
          "open output file", kOut);

    wil::com_ptr<IWICBitmapEncoder> encoder;
    check(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder), "CreateEncoder(PNG)", kOut);
    check(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache), "encoder Initialize", kOut);

    wil::com_ptr<IWICBitmapFrameEncode> frameEncode;
    check(encoder->CreateNewFrame(&frameEncode, nullptr), "CreateNewFrame", kOut);
    check(frameEncode->Initialize(nullptr), "frame Initialize", kOut);

    UINT width = 0;
    UINT height = 0;
    check(source->GetSize(&width, &height), "GetSize", kOut);
    check(frameEncode->SetSize(width, height), "SetSize", kOut);

    WICPixelFormatGUID sourceFormat{};
    check(source->GetPixelFormat(&sourceFormat), "GetPixelFormat", kOut);
    WICPixelFormatGUID format = sourceFormat;
    check(frameEncode->SetPixelFormat(&format), "SetPixelFormat", kOut); // the encoder may pick another one

    // Keep the ICC profile when there is one (PNG iCCP chunk).
    UINT colorCount = 0;
    if (SUCCEEDED(frame->GetColorContexts(0, nullptr, &colorCount)) && colorCount > 0)
    {
        std::vector<wil::com_ptr<IWICColorContext>> owned(colorCount);
        std::vector<IWICColorContext*> raw(colorCount);
        for (UINT i = 0; i < colorCount; ++i)
        {
            check(factory->CreateColorContext(owned[i].put()), "CreateColorContext", kOut);
            raw[i] = owned[i].get();
        }
        // Only ICC profiles: an EXIF color space context makes the PNG encoder fail later
        // (WriteSource returns WINCODEC_ERR_NOTINITIALIZED, seen with the Windows WebP decoder).
        std::vector<IWICColorContext*> profiles;
        if (SUCCEEDED(frame->GetColorContexts(colorCount, raw.data(), &colorCount)))
        {
            for (UINT i = 0; i < colorCount; ++i)
            {
                WICColorContextType type{};
                if (SUCCEEDED(raw[i]->GetType(&type)) && type == WICColorContextProfile)
                {
                    profiles.push_back(raw[i]);
                }
            }
        }
        if (!profiles.empty())
        {
            const HRESULT hr = frameEncode->SetColorContexts(static_cast<UINT>(profiles.size()), profiles.data());
            if (FAILED(hr))
            {
                std::println("warning       : color profile not written ({})", hresultToString(hr));
            }
        }
    }

    wil::com_ptr<IWICBitmapSource> toWrite = source;
    if (!IsEqualGUID(format, sourceFormat))
    {
        wil::com_ptr<IWICBitmapSource> converted;
        check(WICConvertBitmapSource(format, source, &converted), "WICConvertBitmapSource", kOut);
        toWrite = converted;
    }
    check(frameEncode->WriteSource(toWrite.get(), nullptr), "WriteSource", kOut);
    check(frameEncode->Commit(), "frame Commit", kOut);
    check(encoder->Commit(), "encoder Commit", kOut);
    std::println("output        : {} ({})", toUtf8(path), pixelFormatName(factory, format));
}

int probe(const Options& opt, IWICImagingFactory* factory)
{
    const Stopwatch total;
    const std::wstring input = fullPath(opt.input);
    std::println("file          : {}", toUtf8(input));

    wil::com_ptr<IStream> stream;
    check(SHCreateStreamOnFileEx(input.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, FILE_ATTRIBUTE_NORMAL, FALSE,
                                 nullptr, &stream),
          "open input file");

    // Declared before every COM object it may create, so that it is destroyed last.
    wil::unique_hmodule module;
    wil::com_ptr<IWICBitmapDecoder> decoder;
    const Stopwatch initTimer;
    if (opt.dll.empty())
    {
        std::println("mode          : system (Windows chooses the decoder)");
        check(factory->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder),
              "CreateDecoderFromStream");
    }
    else
    {
        const std::wstring dll = fullPath(opt.dll);
        std::println("mode          : inproc ({})", toUtf8(dll));
        module.reset(LoadLibraryExW(dll.c_str(), nullptr,
                                    LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32));
        check(module ? S_OK : HRESULT_FROM_WIN32(GetLastError()), "LoadLibraryExW");

        using GetClassObjectFn = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**);
        const auto getClassObject =
            reinterpret_cast<GetClassObjectFn>(GetProcAddress(module.get(), "DllGetClassObject"));
        check(getClassObject ? S_OK : HRESULT_FROM_WIN32(GetLastError()), "GetProcAddress(DllGetClassObject)");

        wil::com_ptr<IClassFactory> classFactory;
        check(getClassObject(*opt.clsid, IID_PPV_ARGS(&classFactory)), "DllGetClassObject");
        // Like WIC, query the capability on a separate instance: a decoder is not required
        // to accept Initialize after QueryCapability (Windows' own BMP decoder refuses it).
        wil::com_ptr<IWICBitmapDecoder> query;
        check(classFactory->CreateInstance(nullptr, IID_PPV_ARGS(&query)), "CreateInstance(IWICBitmapDecoder)");
        DWORD capability = 0;
        const HRESULT capHr = query->QueryCapability(stream.get(), &capability);
        query.reset();
        check(classFactory->CreateInstance(nullptr, IID_PPV_ARGS(&decoder)), "CreateInstance(IWICBitmapDecoder)");
        if (SUCCEEDED(capHr))
        {
            std::println("capability    : 0x{:X}{}{}{}{}{}", capability,
                         (capability & WICBitmapDecoderCapabilitySameEncoder) ? " same-encoder" : "",
                         (capability & WICBitmapDecoderCapabilityCanDecodeAllImages) ? " all-images" : "",
                         (capability & WICBitmapDecoderCapabilityCanDecodeSomeImages) ? " some-images" : "",
                         (capability & WICBitmapDecoderCapabilityCanEnumerateMetadata) ? " metadata" : "",
                         (capability & WICBitmapDecoderCapabilityCanDecodeThumbnail) ? " thumbnail" : "");
        }
        else
        {
            std::println("capability    : QueryCapability failed: {}", hresultToString(capHr));
        }
        check(stream->Seek(LARGE_INTEGER{}, STREAM_SEEK_SET, nullptr), "rewind stream");
        check(decoder->Initialize(stream.get(), WICDecodeMetadataCacheOnDemand), "IWICBitmapDecoder::Initialize");
    }
    const double initMs = initTimer.elapsedMs();

    printDecoderInfo(decoder.get());

    GUID container{};
    if (SUCCEEDED(decoder->GetContainerFormat(&container)))
    {
        std::println("container     : {}", guidToString(container));
    }
    UINT frameCount = 0;
    check(decoder->GetFrameCount(&frameCount), "GetFrameCount");
    std::println("frames        : {}", frameCount);
    if (opt.frame >= frameCount)
    {
        throw ProbeError{std::format("frame {} out of range", opt.frame), E_INVALIDARG, kUsage};
    }

    wil::com_ptr_nothrow<IWICBitmapSource> containerThumb;
    // The HRESULT is taken before reading the pointer: argument evaluation order is unspecified.
    const HRESULT containerThumbHr = decoder->GetThumbnail(&containerThumb);
    printThumbnail("thumbnail     ", containerThumbHr, containerThumb.get());

    wil::com_ptr<IWICBitmapFrameDecode> frame;
    check(decoder->GetFrame(opt.frame, &frame), "GetFrame");

    UINT width = 0;
    UINT height = 0;
    check(frame->GetSize(&width, &height), "frame GetSize");
    WICPixelFormatGUID format{};
    check(frame->GetPixelFormat(&format), "frame GetPixelFormat");
    double dpiX = 0;
    double dpiY = 0;
    frame->GetResolution(&dpiX, &dpiY);
    std::println("frame         : #{} {}x{}", opt.frame, width, height);
    std::println("pixel format  : {}", pixelFormatName(factory, format));
    std::println("resolution    : {:.1f} x {:.1f} dpi", dpiX, dpiY);
    printColorContexts(factory, frame.get());
    printMetadata(frame.get());

    wil::com_ptr_nothrow<IWICBitmapSource> frameThumb;
    const HRESULT frameThumbHr = frame->GetThumbnail(&frameThumb);
    printThumbnail("frame thumb   ", frameThumbHr, frameThumb.get());

    if (auto transform = frame.try_query<IWICBitmapSourceTransform>())
    {
        BOOL rotate = FALSE;
        transform->DoesSupportTransform(WICBitmapTransformRotate90, &rotate);
        UINT w = width / 8 > 0 ? width / 8 : 1;
        UINT h = height / 8 > 0 ? height / 8 : 1;
        transform->GetClosestSize(&w, &h);
        std::println("transform     : IWICBitmapSourceTransform, closest to 1/8 = {}x{}, rotate90={}", w, h,
                     rotate ? "yes" : "no");
    }
    else
    {
        std::println("transform     : not supported");
    }

    // Full decode: CreateBitmapFromSource with CacheOnLoad forces CopyPixels on the whole frame.
    const Stopwatch decodeTimer;
    wil::com_ptr<IWICBitmap> bitmap;
    check(factory->CreateBitmapFromSource(frame.get(), WICBitmapCacheOnLoad, &bitmap), "decode (CopyPixels)");
    const double decodeMs = decodeTimer.elapsedMs();

    if (!opt.output.empty())
    {
        writePng(factory, bitmap.get(), frame.get(), fullPath(opt.output));
    }
    std::println("time          : init {:.2f} ms, decode {:.2f} ms, total {:.2f} ms", initMs, decodeMs,
                 total.elapsedMs());
    return kOk;
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    SetConsoleOutputCP(CP_UTF8);

    const auto options = parseArgs(argc, argv);
    if (!options)
    {
        printUsage();
        return kUsage;
    }

    try
    {
        const auto com = wil::CoInitializeEx(COINIT_MULTITHREADED);
        wil::com_ptr<IWICImagingFactory> factory;
        check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)),
              "CoCreateInstance(WICImagingFactory)");
        return options->listDecoders ? listDecoders(factory.get()) : probe(*options, factory.get());
    }
    catch (const ProbeError& e)
    {
        std::fflush(stdout);
        std::println(stderr, "error: {} failed: {}", e.step, hresultToString(e.hr));
        return e.exitCode;
    }
    catch (const wil::ResultException& e)
    {
        std::fflush(stdout);
        std::println(stderr, "error: {}", hresultToString(e.GetErrorCode()));
        return kDecodeFailed;
    }
    catch (const std::exception& e)
    {
        std::fflush(stdout);
        std::println(stderr, "error: {}", e.what());
        return kDecodeFailed;
    }
}

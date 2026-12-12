#include "convert.h"

#include <propidl.h>
#include <propvarutil.h>
#include <shlwapi.h>
#include <wincodecsdk.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>

#include <wil/com.h>
#include <wil/resource.h>
#include <wil/result.h>

namespace wickit::cli
{

namespace
{

constexpr uint32_t kBandLines = 64;

[[noreturn]] void fail(HRESULT hr, const wchar_t* stage, ConvertReport& report)
{
    report.stage = stage;
    THROW_HR(hr);
}

#define STEP(report, stage, expr)                                                                                      \
    do                                                                                                                 \
    {                                                                                                                  \
        const HRESULT stepHr_ = (expr);                                                                                \
        if (FAILED(stepHr_))                                                                                           \
        {                                                                                                              \
            fail(stepHr_, stage, report);                                                                              \
        }                                                                                                              \
    } while (false)

struct FormatClass
{
    bool gray = false;  // integer gray: 8-bit gray output, no color
    bool wide = false;  // more than 8 bits per channel, integer (sRGB-style encoding)
    bool linear = false; // float / fixed point: linear scRGB
    bool alpha = false;
};

FormatClass classify(IWICImagingFactory* factory, const GUID& format)
{
    FormatClass c;
    static const GUID* grays[] = {&GUID_WICPixelFormatBlackWhite,  &GUID_WICPixelFormat2bppGray,
                                  &GUID_WICPixelFormat4bppGray,    &GUID_WICPixelFormat8bppGray,
                                  &GUID_WICPixelFormat16bppGray};
    for (const GUID* g : grays)
    {
        if (IsEqualGUID(*g, format))
        {
            c.gray = true;
            return c;
        }
    }
    wil::com_ptr<IWICComponentInfo> info;
    if (FAILED(factory->CreateComponentInfo(format, &info)))
    {
        return c;
    }
    auto pf = info.try_query<IWICPixelFormatInfo2>();
    auto pf1 = info.try_query<IWICPixelFormatInfo>();
    if (pf)
    {
        BOOL transparent = FALSE;
        if (SUCCEEDED(pf->SupportsTransparency(&transparent)))
        {
            c.alpha = transparent != FALSE;
        }
        WICPixelFormatNumericRepresentation rep{};
        if (SUCCEEDED(pf->GetNumericRepresentation(&rep)))
        {
            c.linear = rep == WICPixelFormatNumericRepresentationFloat || rep == WICPixelFormatNumericRepresentationFixed;
        }
    }
    if (pf1 && !c.linear)
    {
        UINT bpp = 0;
        UINT channels = 0;
        if (SUCCEEDED(pf1->GetBitsPerPixel(&bpp)) && SUCCEEDED(pf1->GetChannelCount(&channels)) && channels > 0)
        {
            c.wide = bpp / channels > 8;
        }
    }
    return c;
}

float srgbEncode(float v)
{
    if (!(v > 0.0f)) // also NaN
    {
        return 0.0f;
    }
    if (v >= 1.0f)
    {
        return 1.0f;
    }
    return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
}

uint8_t to8(float v) // v in [0,1]
{
    return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
}

// One pixel of the intermediate buffer (RGBA16 or RGBAFloat or BGRA8) as 8-bit R, G, B and alpha 0..1.
struct Pixel8
{
    uint8_t r, g, b;
    float a;
};

enum class Intermediate
{
    Bgra8,
    Rgba16,
    RgbaFloat,
};

Pixel8 readPixel(Intermediate kind, const std::byte* p)
{
    switch (kind)
    {
    case Intermediate::Bgra8: {
        const auto* u = reinterpret_cast<const uint8_t*>(p);
        return {u[2], u[1], u[0], static_cast<float>(u[3]) / 255.0f};
    }
    case Intermediate::Rgba16: {
        uint16_t v[4];
        std::memcpy(v, p, sizeof(v));
        const auto d = [](uint16_t x) { return static_cast<uint8_t>((static_cast<uint32_t>(x) * 255u + 32767u) / 65535u); };
        return {d(v[0]), d(v[1]), d(v[2]), static_cast<float>(v[3]) / 65535.0f};
    }
    default: {
        float v[4];
        std::memcpy(v, p, sizeof(v));
        return {to8(srgbEncode(v[0])), to8(srgbEncode(v[1])), to8(srgbEncode(v[2])), std::clamp(std::isnan(v[3]) ? 1.0f : v[3], 0.0f, 1.0f)};
    }
    }
}

uint32_t intermediateBytes(Intermediate kind)
{
    return kind == Intermediate::Bgra8 ? 4 : (kind == Intermediate::Rgba16 ? 8 : 16);
}

// --- metadata ------------------------------------------------------------------------------------------------------

std::wstring locationOf(IWICMetadataQueryReader* reader)
{
    std::wstring location;
    UINT len = 0;
    if (SUCCEEDED(reader->GetLocation(0, nullptr, &len)) && len > 0)
    {
        location.resize(len);
        if (FAILED(reader->GetLocation(len, location.data(), &len)))
        {
            location.clear();
        }
        while (!location.empty() && location.back() == L'\0')
        {
            location.pop_back();
        }
    }
    return location == L"/" ? std::wstring{} : location;
}

struct MetaItem
{
    std::wstring path;
    PROPVARIANT value;
};

// Every leaf item under `reader`, with its full query path.
void collect(IWICMetadataQueryReader* reader, std::vector<MetaItem>& items, int depth = 0)
{
    const std::wstring location = locationOf(reader);
    wil::com_ptr_nothrow<IEnumString> names;
    if (depth > 6 || FAILED(reader->GetEnumerator(&names)))
    {
        return;
    }
    wil::unique_cotaskmem_string name;
    ULONG fetched = 0;
    while (names->Next(1, name.put(), &fetched) == S_OK && fetched == 1)
    {
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(reader->GetMetadataByName(name.get(), &value)))
        {
            wil::com_ptr_nothrow<IWICMetadataQueryReader> nested;
            if (value.vt == VT_UNKNOWN && value.punkVal != nullptr &&
                SUCCEEDED(value.punkVal->QueryInterface(IID_PPV_ARGS(&nested))))
            {
                collect(nested.get(), items, depth + 1);
                PropVariantClear(&value);
            }
            else
            {
                items.push_back(MetaItem{location + name.get(), value});
            }
        }
        else
        {
            PropVariantClear(&value);
        }
    }
}

bool startsWith(const std::wstring& s, const wchar_t* prefix)
{
    return s.rfind(prefix, 0) == 0;
}

// Query path in the decoders' TIFF-style metadata -> the path the JPEG encoder takes (APP1 Exif / XMP).
std::wstring jpegPath(const std::wstring& path)
{
    if (startsWith(path, L"/ifd/xmp/"))
    {
        return L"/xmp/" + path.substr(9);
    }
    if (startsWith(path, L"/ifd/exif/") || startsWith(path, L"/ifd/gps/") || startsWith(path, L"/ifd/{"))
    {
        return L"/app1" + path;
    }
    return {};
}

// Copies what the encoder accepts. Returns "kept" (everything), "partial" or "none".
std::wstring copyMetadata(IWICBitmapFrameDecode* frame, IWICBitmapFrameEncode* enc, const GUID& sourceContainer,
                          ConvertTarget target, bool orientationApplied, std::vector<std::wstring>& notes)
{
    // JPEG -> JPEG: the blocks (Exif, XMP, IPTC...) are handed over as they are.
    if (target == ConvertTarget::Jpeg && IsEqualGUID(sourceContainer, GUID_ContainerFormatJpeg))
    {
        auto blockReader = wil::try_com_query_nothrow<IWICMetadataBlockReader>(frame);
        auto blockWriter = wil::try_com_query_nothrow<IWICMetadataBlockWriter>(enc);
        UINT count = 0;
        if (blockReader && blockWriter && SUCCEEDED(blockWriter->InitializeFromBlockReader(blockReader.get())) &&
            SUCCEEDED(blockWriter->GetCount(&count)) && count > 0)
        {
            if (orientationApplied)
            {
                wil::com_ptr_nothrow<IWICMetadataQueryWriter> writer;
                if (SUCCEEDED(enc->GetMetadataQueryWriter(&writer)))
                {
                    PROPVARIANT one;
                    PropVariantInit(&one);
                    one.vt = VT_UI2;
                    one.uiVal = 1;
                    writer->SetMetadataByName(L"/app1/ifd/{ushort=274}", &one); // the pixels are already turned
                }
            }
            return L"kept";
        }
    }
    wil::com_ptr_nothrow<IWICMetadataQueryReader> reader;
    if (FAILED(frame->GetMetadataQueryReader(&reader)))
    {
        return L"none";
    }
    wil::com_ptr_nothrow<IWICMetadataQueryWriter> writer;
    if (FAILED(enc->GetMetadataQueryWriter(&writer)))
    {
        notes.push_back(L"metadata_not_supported");
        return L"none";
    }
    std::vector<MetaItem> items;
    collect(reader.get(), items);
    size_t total = 0;
    size_t written = 0;
    for (auto& item : items)
    {
        std::wstring to;
        if (target == ConvertTarget::Jpeg)
        {
            to = jpegPath(item.path);
        }
        // Skipped on purpose: the orientation once it is applied to the pixels, the maker note (an opaque blob that
        // points into the original file), the embedded thumbnail and the offsets of the original structure.
        const bool skip = to.empty() || (orientationApplied && item.path == L"/ifd/{ushort=274}") ||
                          item.path == L"/ifd/exif/{ushort=37500}" || item.path.find(L"thumb") != std::wstring::npos ||
                          item.value.vt == VT_BLOB || item.value.vt == VT_EMPTY;
        if (!skip)
        {
            ++total;
            if (SUCCEEDED(writer->SetMetadataByName(to.c_str(), &item.value)))
            {
                ++written;
            }
        }
        PropVariantClear(&item.value);
    }
    if (total == 0)
    {
        if (target == ConvertTarget::Png && !items.empty())
        {
            notes.push_back(L"metadata_not_supported_by_png");
        }
        return L"none";
    }
    return written == total ? L"kept" : (written == 0 ? L"none" : L"partial");
}

// --- decoding ------------------------------------------------------------------------------------------------------

wil::com_ptr<IWICBitmapDecoder> openDecoder(IWICImagingFactory* factory, const std::filesystem::path& input,
                                            const ConvertOptions& options, wil::unique_hmodule& module,
                                            ConvertReport& report)
{
    wil::com_ptr<IWICBitmapDecoder> decoder;
    if (options.decoderDll.empty())
    {
        STEP(report, L"decode",
             factory->CreateDecoderFromFilename(input.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                                &decoder));
        return decoder;
    }
    // Test hook: the module's decoder, without any registration (as wickitprobe's inproc mode).
    wil::com_ptr<IStream> stream;
    STEP(report, L"decode",
         SHCreateStreamOnFileEx(input.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, FILE_ATTRIBUTE_NORMAL, FALSE, nullptr,
                                &stream));
    module.reset(LoadLibraryExW(options.decoderDll.c_str(), nullptr,
                                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32));
    if (!module)
    {
        fail(HRESULT_FROM_WIN32(GetLastError()), L"decode", report);
    }
    using GetClassObjectFn = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**);
    const auto getClassObject = reinterpret_cast<GetClassObjectFn>(GetProcAddress(module.get(), "DllGetClassObject"));
    if (!getClassObject || !options.decoderClsid)
    {
        fail(E_INVALIDARG, L"decode", report);
    }
    wil::com_ptr<IClassFactory> classFactory;
    STEP(report, L"decode", getClassObject(*options.decoderClsid, IID_PPV_ARGS(&classFactory)));
    STEP(report, L"decode", classFactory->CreateInstance(nullptr, IID_PPV_ARGS(&decoder)));
    STEP(report, L"decode", decoder->Initialize(stream.get(), WICDecodeMetadataCacheOnDemand));
    return decoder;
}

// EXIF orientation (1..8) of the frame, 1 when absent.
UINT orientationOf(IWICBitmapFrameDecode* frame)
{
    wil::com_ptr_nothrow<IWICMetadataQueryReader> reader;
    if (SUCCEEDED(frame->GetMetadataQueryReader(&reader)))
    {
        // Our decoders expose a TIFF-style tree (/ifd/...), the Windows JPEG decoder /app1/ifd/...
        for (const wchar_t* query : {L"/ifd/{ushort=274}", L"/app1/ifd/{ushort=274}"})
        {
            PROPVARIANT v;
            PropVariantInit(&v);
            const bool found = SUCCEEDED(reader->GetMetadataByName(query, &v)) && v.vt == VT_UI2 && v.uiVal >= 1 && v.uiVal <= 8;
            const UINT value = found ? v.uiVal : 1;
            PropVariantClear(&v);
            if (found)
            {
                return value;
            }
        }
        return 1;
    }
    return 1;
}

// EXIF orientation -> WIC transform (flip is applied before the rotation, see docs/ARCHITECTURE "Resize").
WICBitmapTransformOptions transformFor(UINT orientation)
{
    switch (orientation)
    {
    case 2:
        return WICBitmapTransformFlipHorizontal;
    case 3:
        return WICBitmapTransformRotate180;
    case 4:
        return WICBitmapTransformFlipVertical;
    case 5:
        return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal);
    case 6:
        return WICBitmapTransformRotate90;
    case 7:
        return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
    case 8:
        return WICBitmapTransformRotate270;
    default:
        return WICBitmapTransformRotate0;
    }
}

void addIccProfiles(IWICImagingFactory* factory, IWICBitmapFrameDecode* frame, IWICBitmapFrameEncode* enc,
                    ConvertReport& report)
{
    UINT count = 0;
    if (FAILED(frame->GetColorContexts(0, nullptr, &count)) || count == 0)
    {
        return;
    }
    std::vector<wil::com_ptr<IWICColorContext>> owned(count);
    std::vector<IWICColorContext*> raw(count);
    for (UINT i = 0; i < count; ++i)
    {
        STEP(report, L"encode", factory->CreateColorContext(owned[i].put()));
        raw[i] = owned[i].get();
    }
    if (FAILED(frame->GetColorContexts(count, raw.data(), &count)))
    {
        return;
    }
    // Only ICC profiles: an EXIF color space context makes the PNG encoder fail later.
    std::vector<IWICColorContext*> profiles;
    for (UINT i = 0; i < count; ++i)
    {
        WICColorContextType type{};
        if (SUCCEEDED(raw[i]->GetType(&type)) && type == WICColorContextProfile)
        {
            profiles.push_back(raw[i]);
        }
    }
    if (!profiles.empty() && SUCCEEDED(enc->SetColorContexts(static_cast<UINT>(profiles.size()), profiles.data())))
    {
        report.iccKept = true;
    }
}

HRESULT run(IWICImagingFactory* factory, const std::filesystem::path& input, const ConvertOptions& options,
            ConvertReport& report)
{
    const bool jpeg = options.target == ConvertTarget::Jpeg;
    wil::unique_hmodule module; // outlives every COM object created from it
    auto decoder = openDecoder(factory, input, options, module, report);
    UINT frames = 1;
    decoder->GetFrameCount(&frames);
    GUID container{};
    decoder->GetContainerFormat(&container);
    if (frames > 1)
    {
        report.notes.push_back(L"first_frame_only");
    }
    wil::com_ptr<IWICBitmapFrameDecode> frame;
    STEP(report, L"decode", decoder->GetFrame(0, &frame));
    UINT width = 0;
    UINT height = 0;
    STEP(report, L"decode", frame->GetSize(&width, &height));
    WICPixelFormatGUID sourceFormat{};
    STEP(report, L"decode", frame->GetPixelFormat(&sourceFormat));
    double dpiX = 0;
    double dpiY = 0;
    frame->GetResolution(&dpiX, &dpiY);
    const FormatClass cls = classify(factory, sourceFormat);

    // Orientation is applied to the pixels (PNG has no orientation tag, and JPEG viewers differ).
    wil::com_ptr<IWICBitmapSource> source = frame;
    const UINT orientation = orientationOf(frame.get());
    if (orientation != 1)
    {
        // The rotator wants random access: decode once into memory instead of letting it re-read the decoder.
        wil::com_ptr<IWICBitmap> decoded;
        STEP(report, L"decode", factory->CreateBitmapFromSource(source.get(), WICBitmapCacheOnLoad, &decoded));
        wil::com_ptr<IWICBitmapFlipRotator> rotator;
        STEP(report, L"decode", factory->CreateBitmapFlipRotator(&rotator));
        STEP(report, L"decode", rotator->Initialize(decoded.get(), transformFor(orientation)));
        source = rotator;
        report.notes.push_back(L"orientation_applied");
    }
    UINT outW = 0;
    UINT outH = 0;
    STEP(report, L"decode", source->GetSize(&outW, &outH));
    report.width = outW;
    report.height = outH;

    // Output pixel format and conversion path.
    const bool manual = cls.linear || cls.wide || (jpeg && cls.alpha);
    GUID outFormat = GUID_WICPixelFormat24bppBGR;
    if (cls.gray)
    {
        outFormat = GUID_WICPixelFormat8bppGray;
    }
    else if (!jpeg && cls.alpha)
    {
        outFormat = GUID_WICPixelFormat32bppBGRA;
    }
    if (cls.linear)
    {
        report.notes.push_back(L"hdr_clipped"); // linear -> sRGB curve, above 1.0 clipped
    }
    if (cls.wide || cls.linear || (cls.gray && IsEqualGUID(sourceFormat, GUID_WICPixelFormat16bppGray)))
    {
        report.notes.push_back(L"16bit_to_8bit");
    }
    if (jpeg && cls.alpha)
    {
        report.notes.push_back(L"alpha_flattened"); // JPEG has no alpha: composed over white
    }

    wil::com_ptr<IStream> stream;
    const std::filesystem::path stemSource = input.stem();
    const std::filesystem::path dir = options.outDir ? *options.outDir : input.parent_path();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::wstring ext = jpeg ? L".jpg" : L".png";
    std::filesystem::path output;
    HRESULT createHr = HRESULT_FROM_WIN32(ERROR_FILE_EXISTS);
    for (int n = 1; n < 10000 && createHr == HRESULT_FROM_WIN32(ERROR_FILE_EXISTS); ++n)
    {
        output = dir / (stemSource.wstring() + (n == 1 ? L"" : L" (" + std::to_wstring(n) + L")") + ext);
        // STGM_FAILIFTHERE: an existing file is never touched, whatever happens between the check and the creation.
        createHr = SHCreateStreamOnFileEx(output.c_str(), STGM_WRITE | STGM_FAILIFTHERE | STGM_SHARE_EXCLUSIVE,
                                          FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &stream);
        if (createHr == STG_E_FILEALREADYEXISTS)
        {
            createHr = HRESULT_FROM_WIN32(ERROR_FILE_EXISTS);
        }
    }
    STEP(report, L"output", createHr);
    report.output = output;
    // From here the file is ours: removed when the conversion fails.
    auto cleanup = wil::scope_exit([&] {
        stream.reset();
        if (!report.output.empty() && FAILED(report.hr))
        {
            std::filesystem::remove(report.output, ec);
            report.output.clear();
        }
    });
    report.hr = S_OK;
    try
    {
        wil::com_ptr<IWICBitmapEncoder> encoder;
        STEP(report, L"encode", factory->CreateEncoder(jpeg ? GUID_ContainerFormatJpeg : GUID_ContainerFormatPng, nullptr, &encoder));
        STEP(report, L"encode", encoder->Initialize(stream.get(), WICBitmapEncoderNoCache));
        wil::com_ptr<IWICBitmapFrameEncode> enc;
        wil::com_ptr<IPropertyBag2> bag;
        STEP(report, L"encode", encoder->CreateNewFrame(&enc, &bag));
        if (jpeg)
        {
            PROPBAG2 option{};
            option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
            VARIANT v;
            VariantInit(&v);
            v.vt = VT_R4;
            v.fltVal = static_cast<float>(std::clamp(options.quality, 1, 100)) / 100.0f;
            STEP(report, L"encode", bag->Write(1, &option, &v));
        }
        STEP(report, L"encode", enc->Initialize(bag.get()));
        STEP(report, L"encode", enc->SetSize(outW, outH));
        if (dpiX > 0 && dpiY > 0)
        {
            enc->SetResolution(dpiX, dpiY);
        }
        WICPixelFormatGUID format = outFormat;
        STEP(report, L"encode", enc->SetPixelFormat(&format));
        if (!IsEqualGUID(format, outFormat))
        {
            fail(WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT, L"encode", report);
        }
        if (!cls.linear) // linear (scRGB) pixels are written sRGB-encoded: a source profile would not describe them
        {
            addIccProfiles(factory, frame.get(), enc.get(), report);
        }
        else
        {
            report.notes.push_back(L"icc_not_kept_hdr");
        }
        report.metadata = copyMetadata(frame.get(), enc.get(), container, options.target, orientation != 1, report.notes);

        if (!manual)
        {
            wil::com_ptr<IWICBitmapSource> converted;
            STEP(report, L"convert", WICConvertBitmapSource(outFormat, source.get(), &converted));
            STEP(report, L"encode", enc->WriteSource(converted.get(), nullptr));
        }
        else
        {
            Intermediate kind = Intermediate::Bgra8;
            GUID mid = GUID_WICPixelFormat32bppBGRA;
            if (cls.linear)
            {
                kind = Intermediate::RgbaFloat;
                mid = GUID_WICPixelFormat128bppRGBAFloat;
            }
            else if (cls.wide)
            {
                kind = Intermediate::Rgba16;
                mid = GUID_WICPixelFormat64bppRGBA;
            }
            wil::com_ptr<IWICBitmapSource> src;
            STEP(report, L"convert", WICConvertBitmapSource(mid, source.get(), &src));
            const uint32_t inBytes = intermediateBytes(kind);
            const uint32_t outBytes = IsEqualGUID(outFormat, GUID_WICPixelFormat32bppBGRA) ? 4 : 3;
            const uint32_t inStride = outW * inBytes;
            const uint32_t outStride = (outW * outBytes + 3) & ~3u;
            std::vector<std::byte> in(static_cast<size_t>(inStride) * std::min(kBandLines, outH));
            std::vector<std::byte> outBuf(static_cast<size_t>(outStride) * std::min(kBandLines, outH));
            for (UINT y = 0; y < outH; y += kBandLines)
            {
                const UINT lines = std::min(kBandLines, outH - y);
                const WICRect rect{0, static_cast<INT>(y), static_cast<INT>(outW), static_cast<INT>(lines)};
                STEP(report, L"decode",
                     src->CopyPixels(&rect, inStride, static_cast<UINT>(in.size()), reinterpret_cast<BYTE*>(in.data())));
                for (UINT l = 0; l < lines; ++l)
                {
                    const std::byte* row = in.data() + static_cast<size_t>(l) * inStride;
                    auto* dst = reinterpret_cast<uint8_t*>(outBuf.data() + static_cast<size_t>(l) * outStride);
                    for (UINT x = 0; x < outW; ++x)
                    {
                        const Pixel8 p = readPixel(kind, row + static_cast<size_t>(x) * inBytes);
                        uint8_t* d = dst + static_cast<size_t>(x) * outBytes;
                        if (outBytes == 4)
                        {
                            d[0] = p.b;
                            d[1] = p.g;
                            d[2] = p.r;
                            d[3] = to8(p.a);
                        }
                        else if (cls.alpha)
                        {
                            // Straight alpha over white.
                            d[0] = to8((p.b * p.a + 255.0f * (1.0f - p.a)) / 255.0f);
                            d[1] = to8((p.g * p.a + 255.0f * (1.0f - p.a)) / 255.0f);
                            d[2] = to8((p.r * p.a + 255.0f * (1.0f - p.a)) / 255.0f);
                        }
                        else
                        {
                            d[0] = p.b;
                            d[1] = p.g;
                            d[2] = p.r;
                        }
                    }
                }
                STEP(report, L"encode",
                     enc->WritePixels(lines, outStride, static_cast<UINT>(outStride * lines),
                                      reinterpret_cast<BYTE*>(outBuf.data())));
            }
        }
        STEP(report, L"encode", enc->Commit());
        STEP(report, L"encode", encoder->Commit());
    }
    catch (...)
    {
        report.hr = wil::ResultFromCaughtException();
        throw;
    }
    return S_OK;
}

} // namespace

HRESULT convertFile(IWICImagingFactory* factory, const std::filesystem::path& input, const ConvertOptions& options,
                    ConvertReport& report) noexcept
try
{
    report = ConvertReport{};
    report.input = input;
    report.metadata = L"none";
    try
    {
        return run(factory, input, options, report);
    }
    catch (...)
    {
        report.hr = wil::ResultFromCaughtException();
        if (report.stage.empty())
        {
            report.stage = L"decode";
        }
        return report.hr;
    }
}
catch (...)
{
    return E_OUTOFMEMORY;
}

} // namespace wickit::cli

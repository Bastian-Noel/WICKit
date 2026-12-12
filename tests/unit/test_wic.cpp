// Unit tests of the generic WIC decoder of wickit_core over a synthetic backend:
// IWICBitmapSourceTransform (scaling, crop, rotation/flip checked against WIC's own
// IWICBitmapFlipRotator), metadata (EXIF/XMP rebuilt and decoded by WIC's native readers,
// orientation rule of CLAUDE.md §8), resize helpers, and WIC's conversion of the HDR formats.

#include <windows.h>
#include <shlwapi.h>
#include <propvarutil.h>
#include <wincodec.h>
#include <wincodecsdk.h>

#include <bit>
#include <cmath>
#include <cstring>
#include <print>
#include <string>
#include <vector>

#include <wil/com.h>
#include <wil/resource.h>

#include "wickit/core/backend.h"
#include "wickit/core/embedded.h"
#include "wickit/core/exif.h"
#include "wickit/core/resize.h"
#include "wickit/core/wic_decoder.h"

namespace
{

int g_failures = 0;
int g_checks = 0;

#define EXPECT(cond)                                                                                                   \
    do                                                                                                                 \
    {                                                                                                                  \
        ++g_checks;                                                                                                    \
        if (!(cond))                                                                                                   \
        {                                                                                                              \
            ++g_failures;                                                                                              \
            std::println(stderr, "FAILED {}:{}: {}", __FILE__, __LINE__, #cond);                                       \
        }                                                                                                              \
    } while (0)

// ------------------------------------------------------------------------- synthetic backend

constexpr uint32_t kWidth = 7;
constexpr uint32_t kHeight = 5;

// Big-endian EXIF: IFD0 {Make "Test", Orientation 6, ExifIFD, StripOffsets (dropped)},
// Exif IFD {ExposureTime 1/250}, followed by an IFD1 that must be dropped.
std::vector<std::byte> sampleExif()
{
    std::vector<uint8_t> b = {'M', 'M', 0, 42, 0, 0, 0, 8};
    auto u16 = [&](uint32_t v) {
        b.push_back(static_cast<uint8_t>(v >> 8));
        b.push_back(static_cast<uint8_t>(v));
    };
    auto u32 = [&](uint32_t v) {
        u16(v >> 16);
        u16(v & 0xffff);
    };
    // IFD0 at 8: 4 entries -> 2 + 48 + 4 = 54 bytes, data at 62.
    u16(4);
    u16(271), u16(2), u32(5), u32(62);           // Make -> "Test\0" at 62
    u16(273), u16(4), u32(1), u32(1234);         // StripOffsets (dropped)
    u16(274), u16(3), u32(1), u32(6u << 16);     // Orientation 6 (SHORT, left-justified)
    u16(34665), u16(4), u32(1), u32(68);         // Exif IFD at 68
    u32(200);                                    // next IFD (IFD1): dropped
    for (char c : std::string("Test")) b.push_back(static_cast<uint8_t>(c));
    b.push_back(0);
    b.push_back(0); // pad to 68
    // Exif IFD at 68: 1 entry -> 2 + 12 + 4 = 18 bytes, rational at 86.
    u16(1);
    u16(33434), u16(5), u32(1), u32(86);
    u32(0);
    u32(1), u32(250);
    std::vector<std::byte> out(b.size());
    std::memcpy(out.data(), b.data(), b.size());
    return out;
}

std::vector<std::byte> sampleXmp()
{
    const std::string xmp =
        "<x:xmpmeta xmlns:x='adobe:ns:meta/'><rdf:RDF xmlns:rdf='http://www.w3.org/1999/02/22-rdf-syntax-ns#'>"
        "<rdf:Description rdf:about='' xmlns:tiff='http://ns.adobe.com/tiff/1.0/' "
        "xmlns:xmp='http://ns.adobe.com/xap/1.0/' tiff:Orientation=\"6\" xmp:Rating=\"4\"/>"
        "</rdf:RDF></x:xmpmeta>";
    std::vector<std::byte> out(xmp.size());
    std::memcpy(out.data(), xmp.data(), xmp.size());
    return out;
}

struct BackendConfig
{
    bool withExif = true;
    bool withXmp = true;
    bool orientationApplied = true;
    bool reduced = false; // decodeReduced returns a half-size image
    uint32_t thumbWidth = 0; // embedded thumbnail of the backend (value 77), 0: none
    uint32_t thumbHeight = 0;
    std::vector<std::byte> exifOverride; // replaces sampleExif() when not empty
    std::vector<std::byte> iptc;         // IPTC-NAA records
    bool exifOnlyXmp = false;
};
BackendConfig g_config;
int g_reducedCalls = 0;
int g_fullCalls = 0;

uint8_t pixelValue(uint32_t x, uint32_t y, uint32_t c)
{
    return static_cast<uint8_t>(x * 30 + y * 7 + c * 50);
}

class TestBackend final : public wickit::Backend
{
  public:
    HRESULT open(wickit::StreamReader&) noexcept override
    {
        m_info.width = kWidth;
        m_info.height = kHeight;
        m_info.nativeFormat = wickit::PixelFormat::Bgra8;
        return S_OK;
    }
    [[nodiscard]] const wickit::ImageInfo& info() const noexcept override
    {
        return m_info;
    }
    HRESULT decodeFrame(wickit::StreamReader&, uint32_t, wickit::ImageBuffer& out) noexcept override
    {
        ++g_fullCalls;
        RETURN_IF_FAILED(out.allocate(kWidth, kHeight, wickit::PixelFormat::Bgra8));
        for (uint32_t y = 0; y < kHeight; ++y)
        {
            for (uint32_t x = 0; x < kWidth; ++x)
            {
                for (uint32_t c = 0; c < 4; ++c)
                {
                    out.pixels[y * out.stride + x * 4 + c] = static_cast<std::byte>(c == 3 ? 255 : pixelValue(x, y, c));
                }
            }
        }
        return S_OK;
    }
    HRESULT decodeReduced(wickit::StreamReader&, uint32_t, uint32_t minWidth, uint32_t minHeight,
                          wickit::ImageBuffer& out) noexcept override
    {
        if (!g_config.reduced || minWidth > 4 || minHeight > 3)
        {
            return E_NOTIMPL;
        }
        ++g_reducedCalls;
        RETURN_IF_FAILED(out.allocate(4, 3, wickit::PixelFormat::Bgra8));
        std::fill(out.pixels.begin(), out.pixels.end(), std::byte{100});
        return S_OK;
    }
    HRESULT metadata(wickit::StreamReader&, Metadata& out) noexcept override
    {
        out = {};
        if (g_config.withExif)
        {
            out.exif = g_config.exifOverride.empty() ? sampleExif() : g_config.exifOverride;
        }
        if (g_config.withXmp)
        {
            out.xmp = sampleXmp();
        }
        out.iptc = g_config.iptc;
        out.orientationApplied = g_config.orientationApplied;
        return out.exif.empty() && out.iptc.empty() && out.xmp.empty() ? S_FALSE : S_OK;
    }
    HRESULT embeddedImage(wickit::StreamReader&, EmbeddedImage kind, wickit::ImageBuffer& out) noexcept override
    {
        if (kind != EmbeddedImage::Thumbnail || g_config.thumbWidth == 0)
        {
            return WINCODEC_ERR_CODECNOTHUMBNAIL;
        }
        RETURN_IF_FAILED(out.allocate(g_config.thumbWidth, g_config.thumbHeight, wickit::PixelFormat::Bgra8));
        std::fill(out.pixels.begin(), out.pixels.end(), std::byte{77});
        return S_OK;
    }

  private:
    wickit::ImageInfo m_info;
};

std::unique_ptr<wickit::Backend> createTestBackend()
{
    return std::make_unique<TestBackend>();
}

const CLSID kTestClsid = {0x11111111, 0x2222, 0x3333, {0x44, 0x44, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55}};
const GUID kTestContainer = {0x66666666, 0x7777, 0x8888, {0x99, 0x99, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa}};
const wickit::DecoderDescription kDescription{&kTestClsid, &kTestContainer, &createTestBackend};

wil::com_ptr<IWICBitmapFrameDecode> openFrame()
{
    static const BYTE dummy[4] = {};
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(dummy, sizeof(dummy)));
    wil::com_ptr<IWICBitmapDecoder> decoder;
    THROW_IF_FAILED(wickit::createWicDecoder(kDescription, IID_PPV_ARGS(&decoder)));
    THROW_IF_FAILED(decoder->Initialize(stream.get(), WICDecodeMetadataCacheOnDemand));
    wil::com_ptr<IWICBitmapFrameDecode> frame;
    THROW_IF_FAILED(decoder->GetFrame(0, &frame));
    return frame;
}

wil::com_ptr<IWICImagingFactory> factory()
{
    return wil::CoCreateInstance<IWICImagingFactory>(CLSID_WICImagingFactory);
}

// ------------------------------------------------------------------------------ tests

void testTransformsMatchWic()
{
    auto frame = openFrame();
    auto transform = frame.query<IWICBitmapSourceTransform>();
    auto wic = factory();

    // Reference: the same pixels in a WIC bitmap, rotated/flipped by IWICBitmapFlipRotator.
    wil::com_ptr<IWICBitmap> bitmap;
    THROW_IF_FAILED(wic->CreateBitmapFromSource(frame.get(), WICBitmapCacheOnLoad, &bitmap));

    const WICBitmapTransformOptions all[] = {
        WICBitmapTransformRotate0,
        WICBitmapTransformRotate90,
        WICBitmapTransformRotate180,
        WICBitmapTransformRotate270,
        WICBitmapTransformFlipHorizontal,
        WICBitmapTransformFlipVertical,
        static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal),
        static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal),
        static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate90 | WICBitmapTransformFlipVertical),
        static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate180 | WICBitmapTransformFlipVertical),
    };
    for (const auto t : all)
    {
        BOOL supported = FALSE;
        EXPECT(SUCCEEDED(transform->DoesSupportTransform(t, &supported)) && supported);

        wil::com_ptr<IWICBitmapFlipRotator> rotator;
        THROW_IF_FAILED(wic->CreateBitmapFlipRotator(&rotator));
        THROW_IF_FAILED(rotator->Initialize(bitmap.get(), t));
        UINT rw = 0;
        UINT rh = 0;
        THROW_IF_FAILED(rotator->GetSize(&rw, &rh));
        std::vector<BYTE> expected(rw * rh * 4);
        THROW_IF_FAILED(rotator->CopyPixels(nullptr, rw * 4, static_cast<UINT>(expected.size()), expected.data()));

        UINT w = kWidth;
        UINT h = kHeight;
        EXPECT(SUCCEEDED(transform->GetClosestSize(&w, &h)) && w == kWidth && h == kHeight);
        WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
        std::vector<BYTE> actual(rw * rh * 4, 0xEE);
        const HRESULT hr =
            transform->CopyPixels(nullptr, w, h, &format, t, rw * 4, static_cast<UINT>(actual.size()), actual.data());
        EXPECT(SUCCEEDED(hr));
        EXPECT(actual == expected);
        if (actual != expected)
        {
            std::println(stderr, "  transform {} differs from IWICBitmapFlipRotator", static_cast<int>(t));
        }
    }
    BOOL supported = TRUE;
    EXPECT(SUCCEEDED(transform->DoesSupportTransform(
               static_cast<WICBitmapTransformOptions>(WICBitmapTransformFlipHorizontal | WICBitmapTransformFlipVertical),
               &supported)) &&
           !supported);
}

void testScaling()
{
    g_config = {};
    g_fullCalls = 0;
    auto frame = openFrame();
    auto transform = frame.query<IWICBitmapSourceTransform>();

    UINT w = 100;
    UINT h = 2;
    EXPECT(SUCCEEDED(transform->GetClosestSize(&w, &h)) && w == kWidth && h == kHeight); // no upscaling
    w = 3;
    h = 2;
    EXPECT(SUCCEEDED(transform->GetClosestSize(&w, &h)) && w == 3 && h == 2);
    WICPixelFormatGUID format = GUID_WICPixelFormat64bppRGBA;
    EXPECT(SUCCEEDED(transform->GetClosestPixelFormat(&format)) && IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA));

    // 7x5 -> 3x2 through the transform equals wickit::downscale of the full frame.
    std::vector<BYTE> actual(3 * 2 * 4);
    EXPECT(SUCCEEDED(transform->CopyPixels(nullptr, 3, 2, &format, WICBitmapTransformRotate0, 12, 24, actual.data())));
    wickit::ImageBuffer full;
    wickit::StreamReader unused;
    TestBackend backend;
    (void)backend.open(unused);
    (void)backend.decodeFrame(unused, 0, full);
    wickit::ImageBuffer scaled;
    EXPECT(SUCCEEDED(wickit::downscale(full, 3, 2, scaled)));
    EXPECT(std::memcmp(actual.data(), scaled.pixels.data(), 24) == 0);

    // A crop of the scaled image (scaled coordinates), rotated: 2x1 at (1,1) -> 1x2.
    const WICRect rect{1, 1, 2, 1};
    std::vector<BYTE> part(2 * 4);
    EXPECT(SUCCEEDED(transform->CopyPixels(&rect, 3, 2, &format, WICBitmapTransformRotate90, 4, 8, part.data())));
    EXPECT(std::memcmp(part.data(), scaled.pixels.data() + 1 * scaled.stride + 4, 4) == 0);
    EXPECT(std::memcmp(part.data() + 4, scaled.pixels.data() + 1 * scaled.stride + 8, 4) == 0);

    // Errors: wrong format, larger than the image, rect outside the scaled image.
    WICPixelFormatGUID wrong = GUID_WICPixelFormat64bppRGBA;
    EXPECT(transform->CopyPixels(nullptr, 3, 2, &wrong, WICBitmapTransformRotate0, 24, 48, actual.data()) ==
           WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT);
    EXPECT(FAILED(transform->CopyPixels(nullptr, 8, 5, &format, WICBitmapTransformRotate0, 32, 160, actual.data())));
    const WICRect outside{2, 0, 2, 1};
    EXPECT(FAILED(transform->CopyPixels(&outside, 3, 2, &format, WICBitmapTransformRotate0, 8, 8, part.data())));
    EXPECT(g_fullCalls == 2); // decoded once by the decoder (+1 by this test), scaled result cached

    // Native reduced decoding is used when the backend offers it.
    g_config.reduced = true;
    g_reducedCalls = 0;
    auto frame2 = openFrame();
    auto transform2 = frame2.query<IWICBitmapSourceTransform>();
    std::vector<BYTE> reducedPixels(2 * 2 * 4);
    EXPECT(SUCCEEDED(transform2->CopyPixels(nullptr, 2, 2, &format, WICBitmapTransformRotate0, 8, 16, reducedPixels.data())));
    EXPECT(g_reducedCalls == 1 && reducedPixels[0] == 100 && reducedPixels[15] == 100);
    g_config = {};
}

void testDownscale()
{
    // 4x2 -> 2x1: exact averages; a transparent pixel does not bleed its color.
    wickit::ImageBuffer src;
    EXPECT(SUCCEEDED(src.allocate(4, 2, wickit::PixelFormat::Bgra8)));
    const uint8_t px[2][4][4] = {{{10, 20, 30, 255}, {30, 40, 50, 255}, {200, 200, 200, 0}, {100, 0, 0, 255}},
                                 {{10, 20, 30, 255}, {30, 40, 50, 255}, {100, 0, 0, 255}, {100, 0, 0, 255}}};
    std::memcpy(src.pixels.data(), px, sizeof(px));
    wickit::ImageBuffer out;
    EXPECT(SUCCEEDED(wickit::downscale(src, 2, 1, out)));
    const auto at = [&](int i) { return std::to_integer<int>(out.pixels[i]); };
    EXPECT(at(0) == 20 && at(1) == 30 && at(2) == 40 && at(3) == 255);
    EXPECT(at(4) == 100 && at(5) == 0 && at(6) == 0 && at(7) == 191);

    // Float and half keep values above 1.0 (HDR) and averages.
    wickit::ImageBuffer f;
    EXPECT(SUCCEEDED(f.allocate(2, 1, wickit::PixelFormat::RgbaFloat)));
    const float fv[8] = {4.0f, 0.5f, 0.0f, 1.0f, 2.0f, 0.25f, 0.0f, 1.0f};
    std::memcpy(f.pixels.data(), fv, sizeof(fv));
    EXPECT(SUCCEEDED(wickit::downscale(f, 1, 1, out)));
    float r[4];
    std::memcpy(r, out.pixels.data(), 16);
    EXPECT(r[0] == 3.0f && r[1] == 0.375f && r[3] == 1.0f);

    wickit::ImageBuffer h;
    EXPECT(SUCCEEDED(h.allocate(3, 1, wickit::PixelFormat::RgbaHalf)));
    // 1.0 (0x3C00), 2.0 (0x4000), 65504 (0x7BFF), alpha 1.0
    const uint16_t hv[12] = {0x3C00, 0x4000, 0x7BFF, 0x3C00, 0x3C00, 0x4000, 0x7BFF, 0x3C00,
                             0x3C00, 0x4000, 0x7BFF, 0x3C00};
    std::memcpy(h.pixels.data(), hv, sizeof(hv));
    EXPECT(SUCCEEDED(wickit::downscale(h, 1, 1, out)));
    uint16_t hr[4];
    std::memcpy(hr, out.pixels.data(), 8);
    EXPECT(hr[0] == 0x3C00 && hr[1] == 0x4000 && hr[2] == 0x7BFF && hr[3] == 0x3C00);

    // Non-integer ratio (7 -> 3) on Rgba16: the mean of a constant image is the constant.
    wickit::ImageBuffer c;
    EXPECT(SUCCEEDED(c.allocate(7, 5, wickit::PixelFormat::Rgba16)));
    for (size_t i = 0; i < c.pixels.size(); i += 2)
    {
        const uint16_t v = 40000;
        std::memcpy(c.pixels.data() + i, &v, 2);
    }
    EXPECT(SUCCEEDED(wickit::downscale(c, 3, 2, out)));
    uint16_t cv = 0;
    std::memcpy(&cv, out.pixels.data() + out.stride + 8, 2);
    EXPECT(cv == 40000);
    EXPECT(wickit::downscale(c, 8, 2, out) == E_INVALIDARG);
}

std::wstring queryString(IWICMetadataQueryReader* reader, const wchar_t* query, HRESULT& hr)
{
    PROPVARIANT value;
    PropVariantInit(&value);
    hr = reader->GetMetadataByName(query, &value);
    std::wstring result;
    if (SUCCEEDED(hr))
    {
        wchar_t buffer[256] = {};
        if (SUCCEEDED(PropVariantToString(value, buffer, ARRAYSIZE(buffer))))
        {
            result = buffer;
        }
    }
    PropVariantClear(&value);
    return result;
}

void testMetadata()
{
    g_config = {};
    auto frame = openFrame();
    auto blocks = frame.query<IWICMetadataBlockReader>();
    UINT count = 0;
    EXPECT(SUCCEEDED(blocks->GetCount(&count)) && count == 1);
    GUID container{};
    EXPECT(SUCCEEDED(blocks->GetContainerFormat(&container)) && IsEqualGUID(container, kTestContainer));
    wil::com_ptr<IWICMetadataReader> ifd;
    EXPECT(SUCCEEDED(blocks->GetReaderByIndex(0, &ifd)));
    GUID format{};
    EXPECT(ifd && SUCCEEDED(ifd->GetMetadataFormat(&format)) && IsEqualGUID(format, GUID_MetadataFormatIfd));
    wil::com_ptr<IEnumUnknown> items;
    EXPECT(SUCCEEDED(blocks->GetEnumerator(&items)));

    wil::com_ptr<IWICMetadataQueryReader> query;
    EXPECT(SUCCEEDED(frame->GetMetadataQueryReader(&query)));
    if (!query)
    {
        return;
    }
    HRESULT hr = S_OK;
    EXPECT(queryString(query.get(), L"/ifd/{ushort=271}", hr) == L"Test");
    EXPECT(queryString(query.get(), L"/ifd/{ushort=274}", hr) == L"1"); // reset: pixels already oriented
    PROPVARIANT exposure;
    PropVariantInit(&exposure);
    EXPECT(SUCCEEDED(query->GetMetadataByName(L"/ifd/exif/{ushort=33434}", &exposure)));
    // WIC returns RATIONAL as VT_UI8: numerator in the low 32 bits, denominator in the high ones.
    EXPECT(exposure.vt == VT_UI8 && exposure.uhVal.QuadPart == ((250ull << 32) | 1u));
    PropVariantClear(&exposure);
    EXPECT(queryString(query.get(), L"/ifd/xmp/tiff:Orientation", hr) == L"1");
    EXPECT(queryString(query.get(), L"/ifd/xmp/xmp:Rating", hr) == L"4");
    queryString(query.get(), L"/ifd/{ushort=273}", hr);
    EXPECT(hr == WINCODEC_ERR_PROPERTYNOTFOUND); // strip offsets dropped

    // Orientation kept when the backend does not rotate.
    g_config.orientationApplied = false;
    auto frame2 = openFrame();
    wil::com_ptr<IWICMetadataQueryReader> query2;
    EXPECT(SUCCEEDED(frame2->GetMetadataQueryReader(&query2)));
    if (query2)
    {
        EXPECT(queryString(query2.get(), L"/ifd/{ushort=274}", hr) == L"6");
        EXPECT(queryString(query2.get(), L"/ifd/xmp/tiff:Orientation", hr) == L"6");
    }

    // XMP only.
    g_config = {};
    g_config.withExif = false;
    auto frame3 = openFrame();
    wil::com_ptr<IWICMetadataQueryReader> query3;
    EXPECT(SUCCEEDED(frame3->GetMetadataQueryReader(&query3)));
    if (query3)
    {
        EXPECT(queryString(query3.get(), L"/ifd/xmp/xmp:Rating", hr) == L"4");
    }

    // No metadata: no query reader, no block.
    g_config.withXmp = false;
    auto frame4 = openFrame();
    wil::com_ptr<IWICMetadataQueryReader> query4;
    EXPECT(frame4->GetMetadataQueryReader(&query4) == WINCODEC_ERR_UNSUPPORTEDOPERATION);
    EXPECT(SUCCEEDED(frame4.query<IWICMetadataBlockReader>()->GetCount(&count)) && count == 0);
    g_config = {};
}

void testExifParser()
{
    std::vector<std::byte> out;
    const auto exif = sampleExif();
    EXPECT(SUCCEEDED(wickit::exif::rebuild(exif, {}, out)));
    // Truncations and garbage never crash and never read outside the input.
    for (size_t n = 0; n < exif.size(); ++n)
    {
        (void)wickit::exif::rebuild(std::span(exif).first(n), {}, out);
    }
    // Exif pointer pointing back to IFD0 (loop) is ignored.
    auto selfRef = exif;
    selfRef[8 + 2 + 36 + 8 + 3] = std::byte{8};
    EXPECT(SUCCEEDED(wickit::exif::rebuild(selfRef, {}, out)));

    std::vector<std::byte> prefixed = {std::byte{'E'}, std::byte{'x'}, std::byte{'i'}, std::byte{'f'}, std::byte{0},
                                       std::byte{0}};
    prefixed.insert(prefixed.end(), exif.begin(), exif.end());
    EXPECT(wickit::exif::tiffHeaderOffset(prefixed) == 6u);
    EXPECT(wickit::exif::tiffHeaderOffset(exif) == 0u);
    EXPECT(!wickit::exif::tiffHeaderOffset(std::span(exif).subspan(1)).has_value());

    std::string element = "<tiff:Orientation>8</tiff:Orientation><tiff:Orientation2>";
    std::vector<std::byte> xmp(element.size());
    std::memcpy(xmp.data(), element.data(), element.size());
    EXPECT(wickit::exif::resetXmpOrientation(xmp));
    EXPECT(xmp[18] == std::byte{'1'});
}

// JPEG of width x height (left half black, right half white) written by the WIC JPEG encoder.
std::vector<std::byte> makeJpeg(UINT width, UINT height)
{
    auto wic = factory();
    std::vector<BYTE> pixels(static_cast<size_t>(width) * height * 4, 0);
    for (UINT y = 0; y < height; ++y)
    {
        for (UINT x = width / 2; x < width; ++x)
        {
            std::fill_n(pixels.data() + (static_cast<size_t>(y) * width + x) * 4, 4, BYTE{255});
        }
    }
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(nullptr, 0));
    wil::com_ptr<IWICBitmapEncoder> encoder;
    THROW_IF_FAILED(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder));
    THROW_IF_FAILED(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache));
    wil::com_ptr<IWICBitmapFrameEncode> frame;
    THROW_IF_FAILED(encoder->CreateNewFrame(&frame, nullptr));
    THROW_IF_FAILED(frame->Initialize(nullptr));
    THROW_IF_FAILED(frame->SetSize(width, height));
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    THROW_IF_FAILED(frame->SetPixelFormat(&format));
    wil::com_ptr<IWICBitmap> bitmap;
    THROW_IF_FAILED(wic->CreateBitmapFromMemory(width, height, GUID_WICPixelFormat32bppBGRA, width * 4,
                                                static_cast<UINT>(pixels.size()), pixels.data(), &bitmap));
    THROW_IF_FAILED(frame->WriteSource(bitmap.get(), nullptr));
    THROW_IF_FAILED(frame->Commit());
    THROW_IF_FAILED(encoder->Commit());
    STATSTG stat{};
    THROW_IF_FAILED(stream->Stat(&stat, STATFLAG_NONAME));
    std::vector<std::byte> jpeg(static_cast<size_t>(stat.cbSize.QuadPart));
    LARGE_INTEGER zero{};
    THROW_IF_FAILED(stream->Seek(zero, STREAM_SEEK_SET, nullptr));
    ULONG read = 0;
    THROW_IF_FAILED(stream->Read(jpeg.data(), static_cast<ULONG>(jpeg.size()), &read));
    jpeg.resize(read);
    return jpeg;
}

// Little-endian EXIF: IFD0 {Orientation}, IFD1 {JPEGInterchangeFormat, Length} -> jpeg.
std::vector<std::byte> exifWithThumbnail(const std::vector<std::byte>& jpeg, uint16_t orientation)
{
    std::vector<uint8_t> b = {'I', 'I', 42, 0, 8, 0, 0, 0};
    auto u16 = [&](uint32_t v) {
        b.push_back(static_cast<uint8_t>(v));
        b.push_back(static_cast<uint8_t>(v >> 8));
    };
    auto u32 = [&](uint32_t v) {
        u16(v & 0xffff);
        u16(v >> 16);
    };
    u16(1);
    u16(274), u16(3), u32(1), u32(orientation); // IFD0 at 8: 18 bytes
    u32(26);                                    // IFD1 at 26: 2 + 24 + 4 = 30 bytes, JPEG at 56
    u16(2);
    u16(513), u16(4), u32(1), u32(56);
    u16(514), u16(4), u32(1), u32(static_cast<uint32_t>(jpeg.size()));
    u32(0);
    std::vector<std::byte> out(b.size());
    std::memcpy(out.data(), b.data(), b.size());
    out.insert(out.end(), jpeg.begin(), jpeg.end());
    return out;
}

void testEmbeddedImages()
{
    EXPECT(wickit::sameAspectRatio(1620, 1080, 6024, 4016));
    EXPECT(wickit::sameAspectRatio(161, 107, 6000, 4000));
    EXPECT(!wickit::sameAspectRatio(160, 120, 6000, 4000)); // letterboxed thumbnail
    EXPECT(!wickit::sameAspectRatio(1080, 1620, 6024, 4016)); // other orientation
    EXPECT(!wickit::sameAspectRatio(0, 10, 10, 10));

    // Orientation: 2x1 image [A B]; 6 (90 cw) -> column A over B; 8 -> B over A; 5 (transpose) -> A over B.
    auto twoPixels = [] {
        wickit::ImageBuffer image;
        THROW_IF_FAILED(image.allocate(2, 1, wickit::PixelFormat::Bgra8));
        image.pixels[0] = std::byte{1};
        image.pixels[4] = std::byte{2};
        return image;
    };
    for (const auto& [orientation, first] : {std::pair{6u, 1}, {8u, 2}, {5u, 1}, {7u, 2}, {2u, 2}, {1u, 1}})
    {
        auto image = twoPixels();
        EXPECT(SUCCEEDED(wickit::applyExifOrientation(image, orientation)));
        const bool turned = orientation >= 5;
        EXPECT(image.width == (turned ? 1u : 2u) && image.height == (turned ? 2u : 1u));
        EXPECT(std::to_integer<int>(image.pixels[0]) == first);
    }

    // Conversion of an embedded BGRA image to the native format of the main frame.
    wickit::ImageBuffer bgra;
    THROW_IF_FAILED(bgra.allocate(1, 1, wickit::PixelFormat::Bgra8));
    bgra.pixels = {std::byte{0}, std::byte{128}, std::byte{255}, std::byte{255}};
    wickit::ImageBuffer converted;
    EXPECT(SUCCEEDED(wickit::convertFromBgra8(bgra, wickit::PixelFormat::Rgba16, converted)));
    uint16_t v16[4] = {};
    std::memcpy(v16, converted.pixels.data(), 8);
    EXPECT(v16[0] == 65535 && v16[1] == 128 * 257 && v16[2] == 0 && v16[3] == 65535);
    EXPECT(SUCCEEDED(wickit::convertFromBgra8(bgra, wickit::PixelFormat::RgbaFloat, converted)));
    float vf[4] = {};
    std::memcpy(vf, converted.pixels.data(), 16);
    EXPECT(std::fabs(vf[0] - 1.0f) < 1e-6f && std::fabs(vf[1] - 0.2158605f) < 1e-4f && vf[2] == 0.0f && vf[3] == 1.0f);

    // Backend thumbnail as large as the image: used by the transform, the frame is never decoded.
    g_config = {};
    g_config.thumbWidth = kWidth;
    g_config.thumbHeight = kHeight;
    g_fullCalls = 0;
    auto frame = openFrame();
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    std::vector<BYTE> pixels(3 * 2 * 4);
    EXPECT(SUCCEEDED(frame.query<IWICBitmapSourceTransform>()->CopyPixels(nullptr, 3, 2, &format,
                                                                         WICBitmapTransformRotate0, 12, 24,
                                                                         pixels.data())));
    EXPECT(g_fullCalls == 0 && pixels[0] == 77 && pixels[23] == 77);
    wil::com_ptr<IWICBitmapSource> thumb;
    EXPECT(SUCCEEDED(frame->GetThumbnail(&thumb)));
    UINT tw = 0;
    UINT th = 0;
    EXPECT(thumb && SUCCEEDED(thumb->GetSize(&tw, &th)) && tw == kWidth && th == kHeight);

    // Too small, or another aspect ratio: full decode.
    for (const auto& [w, h] : {std::pair{2u, 1u}, {7u, 3u}})
    {
        g_config.thumbWidth = w;
        g_config.thumbHeight = h;
        g_fullCalls = 0;
        auto other = openFrame();
        EXPECT(SUCCEEDED(other.query<IWICBitmapSourceTransform>()->CopyPixels(nullptr, 3, 2, &format,
                                                                             WICBitmapTransformRotate0, 12, 24,
                                                                             pixels.data())));
        EXPECT(g_fullCalls == 1);
    }

    // No backend thumbnail: the JPEG of the EXIF IFD1, turned like the main image when the backend
    // applies the orientation (stored 5x7, orientation 6 -> 7x5).
    const auto jpeg = makeJpeg(kHeight, kWidth);
    for (const bool applied : {true, false})
    {
        g_config = {};
        g_config.withXmp = false;
        g_config.orientationApplied = applied;
        g_config.exifOverride = exifWithThumbnail(jpeg, 6);
        auto exifFrame = openFrame();
        wil::com_ptr<IWICBitmapSource> exifThumb;
        EXPECT(SUCCEEDED(exifFrame->GetThumbnail(&exifThumb)));
        EXPECT(exifThumb && SUCCEEDED(exifThumb->GetSize(&tw, &th)) &&
               tw == (applied ? kWidth : kHeight) && th == (applied ? kHeight : kWidth));
        if (applied && exifThumb)
        {
            // Stored left half black: after a quarter turn clockwise the top rows are black.
            std::vector<BYTE> t(static_cast<size_t>(tw) * th * 4);
            EXPECT(SUCCEEDED(exifThumb->CopyPixels(nullptr, tw * 4, static_cast<UINT>(t.size()), t.data())));
            EXPECT(t[0] < 60 && t[t.size() - 4] > 200);
        }
    }
    // IFD1 pointing outside the block, or not a JPEG: no thumbnail.
    g_config.orientationApplied = true;
    auto broken = exifWithThumbnail(jpeg, 6);
    broken.resize(broken.size() - 10);
    g_config.exifOverride = broken;
    wil::com_ptr<IWICBitmapSource> none;
    EXPECT(openFrame()->GetThumbnail(&none) == WINCODEC_ERR_CODECNOTHUMBNAIL);
    g_config.exifOverride = exifWithThumbnail(std::vector<std::byte>(64, std::byte{0x42}), 6);
    EXPECT(openFrame()->GetThumbnail(&none) == WINCODEC_ERR_CODECNOTHUMBNAIL);
    g_config = {};
}

// exif::Builder (header-derived metadata of EXR, DPX, TGA...) read back by WIC's native readers.
void testBuilder()
{
    using Ifd = wickit::exif::Builder::Ifd;
    wickit::exif::Builder empty;
    std::vector<std::byte> tiff;
    EXPECT(empty.empty() && FAILED(empty.build(tiff)));

    wickit::exif::Builder b;
    b.ascii(Ifd::Ifd0, 315, std::string_view("Art\nist\x01\xC3\xA9  "));
    b.ascii(Ifd::Ifd0, 270, "");                       // ignored
    b.rational(Ifd::Exif, 33437, 28, 10);
    b.rational(Ifd::Exif, 33434, 1, 0);                // zero denominator ignored
    b.shortValue(Ifd::Exif, 34855, 400);
    b.ascii(Ifd::Gps, 1, "S");
    const uint32_t n[3] = {33, 30, 0};
    const uint32_t d[3] = {1, 1, 1};
    b.rationals(Ifd::Gps, 2, n, d);
    b.ascii(Ifd::Ifd0, 306, std::string(5000, 'x')); // cut to 1024 characters
    EXPECT(!b.empty() && SUCCEEDED(b.build(tiff)));
    std::vector<std::byte> rebuilt;
    EXPECT(SUCCEEDED(wickit::exif::rebuild(tiff, {}, rebuilt)));

    g_config = {};
    g_config.withXmp = false;
    g_config.exifOverride = tiff;
    auto frame = openFrame();
    wil::com_ptr<IWICMetadataQueryReader> query;
    EXPECT(SUCCEEDED(frame->GetMetadataQueryReader(&query)));
    if (query)
    {
        HRESULT hr = S_OK;
        EXPECT(queryString(query.get(), L"/ifd/{ushort=315}", hr) == L"Art ist   ");  // control and non-ASCII -> spaces, trailing spaces kept by WIC? see below
        {
            PROPVARIANT v;
            PropVariantInit(&v);
            EXPECT(SUCCEEDED(query->GetMetadataByName(L"/ifd/{ushort=306}", &v)) && v.vt == VT_LPSTR &&
                   strlen(v.pszVal) == 1024);
            PropVariantClear(&v);
        }
        {
            HRESULT h2 = S_OK;
            const auto a = queryString(query.get(), L"/ifd/{ushort=315}", h2);
            const auto g = queryString(query.get(), L"/ifd/gps/{ushort=1}", h2);
            std::println("  artist='{}' len={} gps1='{}' hr=0x{:08X}", std::string(a.begin(), a.end()), a.size(),
                         std::string(g.begin(), g.end()), static_cast<uint32_t>(h2));
        }
        EXPECT(queryString(query.get(), L"/ifd/exif/{ushort=34855}", hr) == L"400");
        EXPECT(queryString(query.get(), L"/ifd/gps/{ushort=1}", hr) == L"S");
        queryString(query.get(), L"/ifd/{ushort=270}", hr);
        EXPECT(hr == WINCODEC_ERR_PROPERTYNOTFOUND);
        queryString(query.get(), L"/ifd/exif/{ushort=33434}", hr);
        EXPECT(hr == WINCODEC_ERR_PROPERTYNOTFOUND);
    }
    g_config = {};

    // IPTC-NAA records are carried as tag 33723 of the IFD.
    g_config.withExif = false;
    g_config.withXmp = false;
    const std::string title = "Title";
    std::vector<std::byte> iptc = {std::byte{0x1C}, std::byte{2}, std::byte{5}, std::byte{0},
                                   static_cast<std::byte>(title.size())};
    for (const char c : title)
    {
        iptc.push_back(static_cast<std::byte>(c));
    }
    g_config.iptc = iptc;
    auto iptcFrame = openFrame();
    wil::com_ptr<IWICMetadataQueryReader> iptcQuery;
    EXPECT(SUCCEEDED(iptcFrame->GetMetadataQueryReader(&iptcQuery)));
    if (iptcQuery)
    {
        PROPVARIANT value;
        PropVariantInit(&value);
        const HRESULT hr = iptcQuery->GetMetadataByName(L"/ifd/{ushort=33723}", &value);
        std::println("  /ifd/{{ushort=33723}} -> 0x{:08X} vt={}", static_cast<uint32_t>(hr), static_cast<int>(value.vt));
        EXPECT(SUCCEEDED(hr));
        PropVariantClear(&value);
        for (const wchar_t* q : {L"/ifd/iptc/{str=Object Name}", L"/ifd/iptc/{ushort=5}", L"/ifd/iptc/{ushort=2}"})
        {
            PROPVARIANT v;
            PropVariantInit(&v);
            const HRESULT h = iptcQuery->GetMetadataByName(q, &v);
            std::println("  {} -> 0x{:08X}", std::string(q, q + wcslen(q)), static_cast<uint32_t>(h));
            PropVariantClear(&v);
        }
    }
    g_config = {};
}

void testHdrConversions()
{
    // How WIC itself converts our HDR formats (CLAUDE.md §8): float and half are scRGB (linear),
    // the conversion to 8-bit or 16-bit UINT applies the sRGB curve.
    auto wic = factory();
    const float px[4] = {0.5f, 1.0f, 2.0f, 1.0f};
    for (const bool half : {false, true})
    {
        std::vector<BYTE> data(16);
        WICPixelFormatGUID format = GUID_WICPixelFormat128bppRGBAFloat;
        UINT stride = 16;
        if (half)
        {
            const uint16_t hv[4] = {0x3800, 0x3C00, 0x4000, 0x3C00};
            std::memcpy(data.data(), hv, 8);
            format = GUID_WICPixelFormat64bppRGBAHalf;
            stride = 8;
        }
        else
        {
            std::memcpy(data.data(), px, 16);
        }
        wil::com_ptr<IWICBitmap> bitmap;
        THROW_IF_FAILED(wic->CreateBitmapFromMemory(1, 1, format, stride, stride, data.data(), &bitmap));
        wil::com_ptr<IWICBitmapSource> bgra;
        EXPECT(SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, bitmap.get(), &bgra)));
        BYTE out8[4] = {};
        EXPECT(bgra && SUCCEEDED(bgra->CopyPixels(nullptr, 4, 4, out8)));
        // linear 0.5 -> sRGB 188 (gamma 2.2 would give 186); 2.0 clipped to 255.
        std::println("  {} -> 32bppBGRA: B={} G={} R={} A={}", half ? "half" : "float", out8[0], out8[1], out8[2],
                     out8[3]);
        EXPECT(out8[2] >= 186 && out8[2] <= 189 && out8[1] == 255 && out8[0] == 255 && out8[3] == 255);

        wil::com_ptr<IWICBitmapSource> rgba16;
        EXPECT(SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat64bppRGBA, bitmap.get(), &rgba16)));
        uint16_t out16[4] = {};
        EXPECT(rgba16 && SUCCEEDED(rgba16->CopyPixels(nullptr, 8, 8, reinterpret_cast<BYTE*>(out16))));
        std::println("  {} -> 64bppRGBA: R={} G={} B={} A={}", half ? "half" : "float", out16[0], out16[1], out16[2],
                     out16[3]);
        EXPECT(out16[0] > 47000 && out16[0] < 49000 && out16[1] == 65535 && out16[3] == 65535);
    }
}

} // namespace

int main()
{
    const auto com = wil::CoInitializeEx(COINIT_MULTITHREADED);
    try
    {
        testDownscale();
        testTransformsMatchWic();
        testScaling();
        testExifParser();
        testMetadata();
        testEmbeddedImages();
        testBuilder();
        testHdrConversions();
    }
    catch (const wil::ResultException& e)
    {
        std::println(stderr, "unexpected failure: 0x{:08X}", static_cast<uint32_t>(e.GetErrorCode()));
        return 1;
    }
    std::println("{} checks, {} failure(s)", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

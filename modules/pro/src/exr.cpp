// OpenEXR backend (OpenEXR 3.x C++ API over the OpenEXRCore context).
//
// - Input: an Imf::IStream over wickit::StreamReader (no copy of the file); the size is reported so
//   that the core checks chunk offsets against it.
// - Limits per file through Imf::ContextInitializer (setMaxImageSize / setMaxTileSize): no
//   process-wide OpenEXR setting is changed. OpenEXR is linked statically, so even its "global"
//   state (thread pool, default limits) is private to img_pro.dll; we leave it untouched anyway.
// - Threads: 0 (decoding in the calling thread). The Imf thread pool is global to the library and
//   would have to be resized with setGlobalThreadCount, which would start threads that outlive the
//   decoder (DllCanUnloadNow); see docs/notes/pro.md.
// - First part only (InputFile opens part 0 of a multipart file). Deep data: E_NOTIMPL.
// - Channels: R, G, B, A (missing color = 0, missing alpha = 1), Y and YA (gray), or Y + RY/BY
//   (luminance/chroma, converted by Imf::RgbaInputFile). Other channel sets (layers only,
//   arbitrary names) and subsampled RGB channels: E_NOTIMPL.
// - Output: the display window. Pixels of the display window outside the data window are
//   transparent black; the data window outside the display window is cropped.
//   64bpp RGBA half when every channel read is half, 128bpp RGBA float otherwise.

#include <windows.h>
#include <wincodec.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <exception>
#include <memory>
#include <optional>
#include <vector>

#include <Iex.h>
#include <ImfChannelList.h>
#include <ImfContextInit.h>
#include <ImfFrameBuffer.h>
#include <ImfHeader.h>
#include <ImfIO.h>
#include <ImfInputFile.h>
#include <ImfPreviewImage.h>
#include <ImfPreviewImageAttribute.h>
#include <ImfStandardAttributes.h>
#include <ImfRgbaFile.h>
#include <ImfTileDescription.h>

#include <wil/result_macros.h>

#include "wickit/core/exif.h"
#include "pro/backends.h"

namespace wickit::pro
{
namespace
{

// Per-file limits handed to the OpenEXR core (in addition to our 100 Mpx check).
constexpr int kMaxDimension = 1 << 16;
constexpr int kMaxTile = 1 << 14;
constexpr uint32_t kMaxPreviewSide = 4096;
constexpr uint32_t kVersionDeepFlag = 0x800;      // "non-image" (deep data) bit of the version field
constexpr uint32_t kVersionMultipartFlag = 0x1000;

class ExrStream final : public Imf::IStream
{
  public:
    explicit ExrStream(StreamReader& stream) : Imf::IStream("stream"), m_stream(stream)
    {
    }

    bool read(char c[], int n) override
    {
        if (n < 0)
        {
            throw Iex::ArgExc("negative read");
        }
        size_t got = 0;
        if (FAILED(m_stream.readSome(std::span(reinterpret_cast<std::byte*>(c), static_cast<size_t>(n)), got)))
        {
            throw Iex::IoExc("stream read failed");
        }
        if (got != static_cast<size_t>(n))
        {
            throw Iex::InputExc("unexpected end of file");
        }
        return m_stream.tell() < m_stream.size();
    }

    uint64_t tellg() override
    {
        return m_stream.tell();
    }

    void seekg(uint64_t pos) override
    {
        if (FAILED(m_stream.seek(pos)))
        {
            throw Iex::InputExc("seek past the end of the file");
        }
    }

    int64_t size() override
    {
        return static_cast<int64_t>(m_stream.size());
    }

  private:
    StreamReader& m_stream;
};

void silentErrors(exr_const_context_t, exr_result_t, const char*) noexcept
{
}

Imf::ContextInitializer contextFor(ExrStream& stream)
{
    Imf::ContextInitializer init;
    init.setInputStream(&stream)
        .setErrorHandler(&silentErrors)
        .setMaxImageSize(kMaxDimension, kMaxDimension)
        .setMaxTileSize(kMaxTile, kMaxTile)
        .silentHeaderParse(true)
        .strictHeaderValidation(false);
    return init;
}

enum class Layout
{
    Rgb,         // R, G, B (any subset), optional A
    Luminance,   // Y, optional A
    LumaChroma,  // Y, RY, BY (Imf::RgbaInputFile)
};

class ExrBackend final : public Backend
{
  public:
    HRESULT open(StreamReader& stream) noexcept override
    try
    {
        m_info = {};
        m_open = false;
        std::vector<std::byte> head;
        RETURN_IF_FAILED(stream.readHeader(8, head));
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, head.size() < 8 || head[0] != std::byte{0x76} ||
                                                          head[1] != std::byte{0x2f} || head[2] != std::byte{0x31} ||
                                                          head[3] != std::byte{0x01});
        const uint32_t version = std::to_integer<uint32_t>(head[4]) | std::to_integer<uint32_t>(head[5]) << 8 |
                                 std::to_integer<uint32_t>(head[6]) << 16 | std::to_integer<uint32_t>(head[7]) << 24;
        // Single-part deep file: not an image InputFile can read (deep compositing is not implemented).
        RETURN_HR_IF(E_NOTIMPL, (version & kVersionDeepFlag) != 0 && (version & kVersionMultipartFlag) == 0);

        RETURN_IF_FAILED(stream.seek(0));
        ExrStream exrStream(stream);
        std::optional<Imf::InputFile> file;
        try
        {
            file.emplace("stream", contextFor(exrStream), 0);
        }
        catch (const std::exception&)
        {
            return WINCODEC_ERR_BADHEADER;
        }
        const Imf::Header& header = file->header();
        m_display = header.displayWindow();
        m_data = header.dataWindow();
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, m_display.isEmpty() || m_data.isEmpty());

        const Imf::ChannelList& channels = header.channels();
        const auto channel = [&](const char* name) { return channels.findChannel(name); };
        const Imf::Channel* r = channel("R");
        const Imf::Channel* g = channel("G");
        const Imf::Channel* b = channel("B");
        const Imf::Channel* a = channel("A");
        const Imf::Channel* y = channel("Y");
        const bool chroma = channel("RY") != nullptr || channel("BY") != nullptr;
        std::vector<const Imf::Channel*> used;
        if (r != nullptr || g != nullptr || b != nullptr)
        {
            m_layout = Layout::Rgb;
            used = {r, g, b, a};
        }
        else if (y != nullptr && chroma)
        {
            m_layout = Layout::LumaChroma;
        }
        else if (y != nullptr)
        {
            m_layout = Layout::Luminance;
            used = {y, a};
        }
        else
        {
            return E_NOTIMPL; // layered or arbitrary channel names
        }

        bool allHalf = true;
        for (const Imf::Channel* c : used)
        {
            if (c == nullptr)
            {
                continue;
            }
            RETURN_HR_IF(E_NOTIMPL, c->xSampling != 1 || c->ySampling != 1);
            allHalf = allHalf && c->type == Imf::HALF;
        }
        m_info.nativeFormat = allHalf ? PixelFormat::RgbaHalf : PixelFormat::RgbaFloat;
        if (m_layout == Layout::LumaChroma)
        {
            m_info.nativeFormat = PixelFormat::RgbaHalf; // RgbaInputFile produces half
        }

        RETURN_IF_FAILED(dimensions(m_display, m_info.width, m_info.height));
        uint32_t dataWidth = 0;
        uint32_t dataHeight = 0;
        RETURN_IF_FAILED(dimensions(m_data, dataWidth, dataHeight));
        uint32_t stride = 0;
        size_t bytes = 0;
        RETURN_IF_FAILED(checkedImageSize(m_info.width, m_info.height, m_info.nativeFormat, kDefaultMaxPixels, stride,
                                          bytes));
        RETURN_IF_FAILED(
            checkedImageSize(dataWidth, dataHeight, m_info.nativeFormat, kDefaultMaxPixels, stride, bytes));

        const bool covers = m_data.min.x <= m_display.min.x && m_data.min.y <= m_display.min.y &&
                            m_data.max.x >= m_display.max.x && m_data.max.y >= m_display.max.y;
        m_info.hasAlpha = a != nullptr || !covers || (m_layout == Layout::LumaChroma && channel("A") != nullptr);
        m_open = true;
        return S_OK;
    }
    CATCH_RETURN()

    [[nodiscard]] const ImageInfo& info() const noexcept override
    {
        return m_info;
    }

    HRESULT decodeFrame(StreamReader& stream, uint32_t index, ImageBuffer& out) noexcept override
    try
    {
        RETURN_HR_IF(E_UNEXPECTED, !m_open);
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index != 0);
        RETURN_IF_FAILED(out.allocate(m_info.width, m_info.height, m_info.nativeFormat));

        uint32_t dataWidth = 0;
        uint32_t dataHeight = 0;
        RETURN_IF_FAILED(dimensions(m_data, dataWidth, dataHeight));
        const bool direct = m_data == m_display;
        ImageBuffer temp;
        ImageBuffer& target = direct ? out : temp;
        if (!direct)
        {
            RETURN_IF_FAILED(temp.allocate(dataWidth, dataHeight, m_info.nativeFormat));
        }

        RETURN_IF_FAILED(stream.seek(0));
        ExrStream exrStream(stream);
        try
        {
            if (m_layout == Layout::LumaChroma)
            {
                readLumaChroma(exrStream, target);
            }
            else
            {
                readChannels(exrStream, target);
            }
        }
        catch (const std::exception&)
        {
            return WINCODEC_ERR_BADIMAGE;
        }

        if (!direct)
        {
            copyIntoDisplay(temp, out);
        }
        return S_OK;
    }
    CATCH_RETURN()

    // The "preview" attribute (CLAUDE.md §7.2): a small 8-bit RGBA picture of the display window,
    // written by compositing tools. Header only; the size comes from the decoded attribute and is
    // checked against its pixel count. The core refuses it when it is not as large as the request
    // or not the aspect ratio of the image.
    HRESULT embeddedImage(StreamReader& stream, EmbeddedImage kind, ImageBuffer& out) noexcept override
    try
    {
        RETURN_HR_IF(E_UNEXPECTED, !m_open);
        RETURN_HR_IF_EXPECTED(WINCODEC_ERR_CODECNOTHUMBNAIL, kind != EmbeddedImage::Thumbnail);
        RETURN_IF_FAILED(stream.seek(0));
        ExrStream exrStream(stream);
        try
        {
            Imf::InputFile file("stream", contextFor(exrStream), 0);
            const Imf::PreviewImageAttribute* attribute = file.header().findTypedAttribute<Imf::PreviewImageAttribute>("preview");
            RETURN_HR_IF_NULL_EXPECTED(WINCODEC_ERR_CODECNOTHUMBNAIL, attribute);
            const Imf::PreviewImage& preview = attribute->value();
            const uint32_t width = preview.width();
            const uint32_t height = preview.height();
            RETURN_HR_IF(WINCODEC_ERR_CODECNOTHUMBNAIL, width == 0 || height == 0 || width > kMaxPreviewSide ||
                                                            height > kMaxPreviewSide);
            RETURN_IF_FAILED(out.allocate(width, height, PixelFormat::Bgra8));
            const Imf::PreviewRgba* in = preview.pixels();
            for (size_t i = 0; i < static_cast<size_t>(width) * height; ++i)
            {
                auto* d = reinterpret_cast<uint8_t*>(out.pixels.data()) + i * 4;
                d[0] = in[i].b;
                d[1] = in[i].g;
                d[2] = in[i].r;
                d[3] = in[i].a;
            }
        }
        catch (const std::exception&)
        {
            return WINCODEC_ERR_CODECNOTHUMBNAIL;
        }
        return S_OK;
    }
    CATCH_RETURN()

    // EXR has no EXIF: the standard header attributes (owner, comments, capture date, aperture, exposure
    // time, ISO speed, focus distance, GPS) are written as the EXIF tags they correspond to, so that
    // the Details pane shows them. The values come from the header only (never trusted: the builder
    // cuts and sanitizes strings, rationals need a non-zero denominator).
    HRESULT metadata(StreamReader& stream, Metadata& out) noexcept override
    try
    {
        out = {};
        RETURN_HR_IF(E_UNEXPECTED, !m_open);
        RETURN_IF_FAILED(stream.seek(0));
        ExrStream exrStream(stream);
        exif::Builder b;
        try
        {
            Imf::InputFile file("stream", contextFor(exrStream), 0);
            const Imf::Header& h = file.header();
            using Ifd = exif::Builder::Ifd;
            if (Imf::hasOwner(h))
            {
                b.ascii(Ifd::Ifd0, 315, Imf::owner(h)); // Artist
            }
            if (Imf::hasComments(h))
            {
                b.ascii(Ifd::Ifd0, 270, Imf::comments(h)); // ImageDescription
            }
            if (Imf::hasCapDate(h))
            {
                // "YYYY:MM:DD HH:MM:SS" (OpenEXR convention, same layout as EXIF).
                b.ascii(Ifd::Exif, 36867, Imf::capDate(h)); // DateTimeOriginal
            }
            const auto positive = [](float v) { return std::isfinite(v) && v > 0.0f && v < 1.0e7f; };
            if (Imf::hasAperture(h) && positive(Imf::aperture(h)))
            {
                b.rational(Ifd::Exif, 33437, static_cast<uint32_t>(Imf::aperture(h) * 1000.0f + 0.5f), 1000); // FNumber
            }
            if (Imf::hasExpTime(h) && positive(Imf::expTime(h)))
            {
                b.rational(Ifd::Exif, 33434, static_cast<uint32_t>(Imf::expTime(h) * 1.0e6f + 0.5f), 1000000); // ExposureTime
            }
            if (Imf::hasIsoSpeed(h) && positive(Imf::isoSpeed(h)) && Imf::isoSpeed(h) < 65535.0f)
            {
                b.shortValue(Ifd::Exif, 34855, static_cast<uint16_t>(Imf::isoSpeed(h) + 0.5f)); // ISOSpeedRatings
            }
            if (Imf::hasFocus(h) && positive(Imf::focus(h)) && Imf::focus(h) < 1.0e5f)
            {
                b.rational(Ifd::Exif, 37382, static_cast<uint32_t>(Imf::focus(h) * 1000.0f + 0.5f), 1000); // SubjectDistance
            }
            const auto gps = [&](bool has, float v, uint16_t refTag, const char* pos, const char* neg, uint16_t valueTag) {
                if (!has || !std::isfinite(v) || std::fabs(v) > 180.0f)
                {
                    return;
                }
                const double a = std::fabs(static_cast<double>(v));
                const auto deg = static_cast<uint32_t>(a);
                const double minutes = (a - deg) * 60.0;
                const auto min = static_cast<uint32_t>(minutes);
                const auto sec = static_cast<uint32_t>((minutes - min) * 60.0 * 1000.0 + 0.5);
                const uint32_t n[3] = {deg, min, sec};
                const uint32_t d[3] = {1, 1, 1000};
                b.ascii(Ifd::Gps, refTag, v < 0 ? neg : pos);
                b.rationals(Ifd::Gps, valueTag, n, d);
            };
            gps(Imf::hasLatitude(h), Imf::hasLatitude(h) ? Imf::latitude(h) : 0.0f, 1, "N", "S", 2);
            gps(Imf::hasLongitude(h), Imf::hasLongitude(h) ? Imf::longitude(h) : 0.0f, 3, "E", "W", 4);
        }
        catch (const std::exception&)
        {
            return S_FALSE;
        }
        if (b.empty())
        {
            return S_FALSE;
        }
        RETURN_IF_FAILED(b.build(out.exif));
        return S_OK;
    }
    CATCH_RETURN()

  private:
    static HRESULT dimensions(const Imath::Box2i& box, uint32_t& width, uint32_t& height) noexcept
    {
        const int64_t w = static_cast<int64_t>(box.max.x) - box.min.x + 1;
        const int64_t h = static_cast<int64_t>(box.max.y) - box.min.y + 1;
        RETURN_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE, w <= 0 || h <= 0 || w > UINT32_MAX || h > UINT32_MAX);
        width = static_cast<uint32_t>(w);
        height = static_cast<uint32_t>(h);
        return S_OK;
    }

    void checkUnchanged(const Imf::Header& header) const
    {
        if (header.dataWindow() != m_data || header.displayWindow() != m_display)
        {
            throw Iex::InputExc("file changed since open()");
        }
    }

    void readChannels(ExrStream& exrStream, ImageBuffer& target) const
    {
        Imf::InputFile file("stream", contextFor(exrStream), 0);
        checkUnchanged(file.header());
        if (!file.isComplete())
        {
            throw Iex::InputExc("incomplete file");
        }
        const bool half = m_info.nativeFormat == PixelFormat::RgbaHalf;
        const Imf::PixelType type = half ? Imf::HALF : Imf::FLOAT;
        const size_t sample = half ? 2 : 4;
        const size_t pixel = sample * 4;
        std::byte* base = target.pixels.data();
        Imf::FrameBuffer frame;
        const auto slice = [&](int channel, double fill) {
            return Imf::Slice::Make(type, base + channel * sample, m_data, pixel, target.stride, 1, 1, fill);
        };
        if (m_layout == Layout::Luminance)
        {
            frame.insert("Y", slice(0, 0.0));
        }
        else
        {
            frame.insert("R", slice(0, 0.0));
            frame.insert("G", slice(1, 0.0));
            frame.insert("B", slice(2, 0.0));
        }
        frame.insert("A", slice(3, 1.0)); // absent alpha: opaque
        file.setFrameBuffer(frame);
        file.readPixels(m_data.min.y, m_data.max.y);

        if (m_layout == Layout::Luminance)
        {
            for (uint32_t y = 0; y < target.height; ++y)
            {
                std::byte* row = target.pixels.data() + static_cast<size_t>(y) * target.stride;
                for (uint32_t x = 0; x < target.width; ++x)
                {
                    std::byte* px = row + x * pixel;
                    std::memcpy(px + sample, px, sample);
                    std::memcpy(px + 2 * sample, px, sample);
                }
            }
        }
    }

    void readLumaChroma(ExrStream& exrStream, ImageBuffer& target) const
    {
        // RgbaInputFile has no ContextInitializer overload: the same header was validated by
        // open() with the per-file limits, and checkUnchanged() makes sure it is still the same.
        Imf::RgbaInputFile file(exrStream, 0);
        checkUnchanged(file.header());
        if (!file.isComplete())
        {
            throw Iex::InputExc("incomplete file");
        }
        static_assert(sizeof(Imf::Rgba) == 8);
        // Address of pixel (0, 0) of the data window coordinates, computed without forming an
        // out-of-range pointer in C++ terms.
        const auto origin = reinterpret_cast<uintptr_t>(target.pixels.data()) -
                            static_cast<uintptr_t>(static_cast<intptr_t>(m_data.min.x) * 8) -
                            static_cast<uintptr_t>(static_cast<intptr_t>(m_data.min.y) * target.stride);
        file.setFrameBuffer(reinterpret_cast<Imf::Rgba*>(origin), 1, target.stride / 8);
        file.readPixels(m_data.min.y, m_data.max.y);
    }

    void copyIntoDisplay(const ImageBuffer& data, ImageBuffer& out) const noexcept
    {
        const int x0 = std::max(m_data.min.x, m_display.min.x);
        const int x1 = std::min(m_data.max.x, m_display.max.x);
        const int y0 = std::max(m_data.min.y, m_display.min.y);
        const int y1 = std::min(m_data.max.y, m_display.max.y);
        if (x0 > x1 || y0 > y1)
        {
            return; // nothing visible: transparent image
        }
        const size_t pixel = bytesPerPixel(out.format);
        const size_t count = static_cast<size_t>(static_cast<int64_t>(x1) - x0 + 1) * pixel;
        for (int y = y0; y <= y1; ++y)
        {
            const std::byte* src = data.pixels.data() +
                                   static_cast<size_t>(static_cast<int64_t>(y) - m_data.min.y) * data.stride +
                                   static_cast<size_t>(static_cast<int64_t>(x0) - m_data.min.x) * pixel;
            std::byte* dst = out.pixels.data() +
                             static_cast<size_t>(static_cast<int64_t>(y) - m_display.min.y) * out.stride +
                             static_cast<size_t>(static_cast<int64_t>(x0) - m_display.min.x) * pixel;
            std::memcpy(dst, src, count);
        }
    }

    ImageInfo m_info;
    bool m_open = false;
    Layout m_layout = Layout::Rgb;
    Imath::Box2i m_display;
    Imath::Box2i m_data;
};

} // namespace

std::unique_ptr<Backend> createExrBackend()
{
    return std::make_unique<ExrBackend>();
}

} // namespace wickit::pro

// Truevision TGA: uncompressed and RLE, color-mapped (8 bits), true-color (15/16/24/32 bits)
// and grayscale (8 bits, 16 bits = gray + alpha), any origin corner, TGA 2.0 extension area.
// Written from the Truevision TGA 2.0 specification; edge cases checked against KImageFormats
// (logic only, no code copied: docs/DECISIONS.md).

#include "legacy/backends.h"

#include <wincodec.h>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>

#include <wil/result.h>

#include "wickit/core/buffered_reader.h"
#include "wickit/core/byte_reader.h"
#include "wickit/core/exif.h"

namespace wickit::legacy
{

namespace
{

constexpr size_t kHeaderSize = 18;
constexpr size_t kFooterSize = 26;
constexpr size_t kExtensionSize = 495;
constexpr size_t kExtensionAttributesOffset = 494;

enum ImageType : uint8_t
{
    kColorMapped = 1,
    kTrueColor = 2,
    kGray = 3,
    kRleColorMapped = 9,
    kRleTrueColor = 10,
    kRleGray = 11,
};

// TGA 2.0 extension area, "Attributes Type".
enum AlphaAttribute : uint8_t
{
    kNoAlpha = 0,
    kIgnoreAlpha = 1,
    kRetainAlpha = 2,
    kAlpha = 3,
    kPremultipliedAlpha = 4,
    kAlphaUnknown = 255, // no extension area
};

struct Bgra
{
    uint8_t b, g, r, a;
};

Bgra from555(uint16_t v, bool useAlphaBit) noexcept
{
    const auto expand = [](uint32_t c) { return static_cast<uint8_t>((c << 3) | (c >> 2)); };
    return Bgra{expand(v & 0x1F), expand((v >> 5) & 0x1F), expand((v >> 10) & 0x1F),
                static_cast<uint8_t>(useAlphaBit ? ((v & 0x8000) ? 255 : 0) : 255)};
}

class TgaBackend final : public Backend
{
  public:
    HRESULT open(StreamReader& stream) noexcept override
    try
    {
        std::array<std::byte, kHeaderSize> header{};
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, FAILED(stream.readAt(0, header)));
        ByteReader h(header);
        const uint8_t idLength = *h.u8();
        const uint8_t colorMapType = *h.u8();
        m_type = *h.u8();
        m_mapFirst = *h.u16le();
        m_mapLength = *h.u16le();
        m_mapEntryBits = *h.u8();
        h.skip(4); // x/y origin: not used for display
        m_width = *h.u16le();
        m_height = *h.u16le();
        m_pixelBits = *h.u8();
        const uint8_t descriptor = *h.u8();
        m_alphaBits = descriptor & 0x0F;
        m_rightToLeft = (descriptor & 0x10) != 0;
        m_topToBottom = (descriptor & 0x20) != 0;

        // TGA has no magic number: the header is validated strictly.
        const bool mapped = m_type == kColorMapped || m_type == kRleColorMapped;
        const bool gray = m_type == kGray || m_type == kRleGray;
        const bool trueColor = m_type == kTrueColor || m_type == kRleTrueColor;
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, !mapped && !gray && !trueColor);
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, colorMapType > 1);
        // Without a color map, its fields must be zero (spec). Also rejects files of other formats
        // whose first bytes happen to match a TGA pattern (e.g. Windows cursors: 00 00 02 00 ...).
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, colorMapType == 0 && (m_mapFirst != 0 || m_mapLength != 0));
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, m_width == 0 || m_height == 0);
        if (mapped)
        {
            RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, colorMapType != 1 || m_pixelBits != 8 || m_mapLength == 0);
            RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT,
                         m_mapEntryBits != 15 && m_mapEntryBits != 16 && m_mapEntryBits != 24 && m_mapEntryBits != 32);
        }
        else if (gray)
        {
            RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, m_pixelBits != 8 && m_pixelBits != 16);
        }
        else
        {
            RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT,
                         m_pixelBits != 15 && m_pixelBits != 16 && m_pixelBits != 24 && m_pixelBits != 32);
        }
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, m_alphaBits > 8);
        // A color map may be present (and skipped) in a non-mapped image.
        const uint32_t mapEntryBytes = colorMapType == 1 ? (m_mapEntryBits + 7u) / 8u : 0u;
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, colorMapType == 1 && mapEntryBytes == 0);

        const uint64_t mapOffset = kHeaderSize + idLength;
        const uint64_t mapBytes = colorMapType == 1 ? static_cast<uint64_t>(m_mapLength) * mapEntryBytes : 0;
        m_rasterOffset = mapOffset + mapBytes;
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, m_rasterOffset > stream.size());

        readExtensionAlpha(stream);

        if (mapped)
        {
            RETURN_IF_FAILED(readColorMap(stream, mapOffset));
        }

        m_info = ImageInfo{};
        m_info.width = m_width;
        m_info.height = m_height;
        m_info.nativeFormat = PixelFormat::Bgra8;
        m_info.hasAlpha = computeHasAlpha(mapped, gray);

        uint32_t stride = 0;
        size_t bytes = 0;
        RETURN_IF_FAILED(checkedImageSize(m_width, m_height, PixelFormat::Bgra8, kDefaultMaxPixels, stride, bytes));

        // Refuse a raster that cannot fit in the file before allocating anything.
        const uint64_t pixels = static_cast<uint64_t>(m_width) * m_height;
        const uint64_t minBytes = isRle() ? (pixels + 127) / 128 * (1 + bytesPerPixel()) : pixels * bytesPerPixel();
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, stream.size() - m_rasterOffset < minBytes);
        return S_OK;
    }
    CATCH_RETURN()

    const ImageInfo& info() const noexcept override
    {
        return m_info;
    }

    // TGA 2.0 extension area (495 bytes): author name (2, 41 bytes), comments (43, four lines of 81),
    // date/time stamp (367, six u16: month day year hour minute second), software id (426, 41 bytes).
    // Written as Artist, ImageDescription, DateTime and Software.
    HRESULT metadata(StreamReader& stream, Metadata& out) noexcept override
    try
    {
        out = {};
        if (stream.size() < kHeaderSize + kFooterSize)
        {
            return S_FALSE;
        }
        std::array<std::byte, kFooterSize> footer{};
        RETURN_IF_FAILED(stream.readAt(stream.size() - kFooterSize, footer));
        ByteReader f(footer);
        const uint32_t extensionOffset = *f.u32le();
        f.skip(4);
        if (!f.startsWith(std::string_view("TRUEVISION-XFILE.\0", 18)) || extensionOffset == 0 ||
            extensionOffset > stream.size() || stream.size() - extensionOffset < kExtensionSize)
        {
            return S_FALSE;
        }
        std::array<std::byte, kExtensionSize> area{};
        RETURN_IF_FAILED(stream.readAt(extensionOffset, area));
        if (ByteReader(std::span(area).first(2)).u16le() != kExtensionSize)
        {
            return S_FALSE;
        }
        const auto text = [&](size_t offset, size_t length) {
            const char* p = reinterpret_cast<const char*>(area.data()) + offset;
            return std::string_view(p, strnlen(p, length));
        };
        using Ifd = exif::Builder::Ifd;
        exif::Builder b;
        b.ascii(Ifd::Ifd0, 315, text(2, 41)); // Artist
        std::string comment;
        for (size_t line = 0; line < 4; ++line)
        {
            const auto l = text(43 + line * 81, 81);
            if (!l.empty())
            {
                comment += (comment.empty() ? "" : " ");
                comment += l;
            }
        }
        b.ascii(Ifd::Ifd0, 270, comment); // ImageDescription
        b.ascii(Ifd::Ifd0, 305, text(426, 41)); // Software
        ByteReader d(std::span(area).subspan(367, 12));
        const uint32_t month = d.u16le().value_or(0), day = d.u16le().value_or(0), year = d.u16le().value_or(0);
        const uint32_t hour = d.u16le().value_or(99), minute = d.u16le().value_or(99), second = d.u16le().value_or(99);
        if (month >= 1 && month <= 12 && day >= 1 && day <= 31 && year >= 1000 && year <= 9999 && hour < 24 &&
            minute < 60 && second < 60)
        {
            char stamp[32];
            snprintf(stamp, sizeof(stamp), "%04u:%02u:%02u %02u:%02u:%02u", year, month, day, hour, minute, second);
            b.ascii(Ifd::Ifd0, 306, stamp); // DateTime
        }
        if (b.empty())
        {
            return S_FALSE;
        }
        RETURN_IF_FAILED(b.build(out.exif));
        return S_OK;
    }
    CATCH_RETURN()

    HRESULT decodeFrame(StreamReader& stream, uint32_t index, ImageBuffer& out) noexcept override
    try
    {
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index != 0);
        RETURN_IF_FAILED(out.allocate(m_width, m_height, PixelFormat::Bgra8));
        RETURN_IF_FAILED(stream.seek(m_rasterOffset));
        BufferedReader r(stream);

        const uint32_t bpp = bytesPerPixel();
        std::array<std::byte, 4> pixel{};
        const auto px = std::span(pixel).first(bpp);
        uint32_t runLeft = 0;  // pixels left in the current RLE packet
        bool runRepeat = false; // repeat packet: `pixel` holds the value

        const uint64_t total = static_cast<uint64_t>(m_width) * m_height;
        for (uint64_t i = 0; i < total; ++i)
        {
            if (isRle())
            {
                // Packets may span scanlines: the raster is read as one pixel stream.
                if (runLeft == 0)
                {
                    const int c = r.get();
                    RETURN_HR_IF(FAILED(r.error()) ? r.error() : WINCODEC_ERR_BADIMAGE, c < 0);
                    runLeft = (static_cast<uint32_t>(c) & 0x7F) + 1;
                    runRepeat = (c & 0x80) != 0;
                    if (runRepeat)
                    {
                        RETURN_HR_IF(FAILED(r.error()) ? r.error() : WINCODEC_ERR_BADIMAGE, !r.read(px));
                    }
                }
                if (!runRepeat)
                {
                    RETURN_HR_IF(FAILED(r.error()) ? r.error() : WINCODEC_ERR_BADIMAGE, !r.read(px));
                }
                --runLeft;
            }
            else
            {
                RETURN_HR_IF(FAILED(r.error()) ? r.error() : WINCODEC_ERR_BADIMAGE, !r.read(px));
            }

            Bgra color{};
            RETURN_IF_FAILED(convert(px, color));

            const uint32_t sx = static_cast<uint32_t>(i % m_width);
            const uint32_t sy = static_cast<uint32_t>(i / m_width);
            const uint32_t x = m_rightToLeft ? m_width - 1 - sx : sx;
            const uint32_t y = m_topToBottom ? sy : m_height - 1 - sy;
            std::byte* dst = out.pixels.data() + static_cast<size_t>(y) * out.stride + static_cast<size_t>(x) * 4;
            dst[0] = static_cast<std::byte>(color.b);
            dst[1] = static_cast<std::byte>(color.g);
            dst[2] = static_cast<std::byte>(color.r);
            dst[3] = static_cast<std::byte>(m_info.hasAlpha ? color.a : 255);
        }
        return S_OK;
    }
    CATCH_RETURN()

  private:
    bool isRle() const noexcept
    {
        return m_type >= kRleColorMapped;
    }

    uint32_t bytesPerPixel() const noexcept
    {
        return (m_pixelBits + 7u) / 8u;
    }

    // Reads the TGA 2.0 footer and extension area, when present, for the alpha attribute.
    void readExtensionAlpha(StreamReader& stream) noexcept
    {
        m_alphaAttribute = kAlphaUnknown;
        if (stream.size() < kHeaderSize + kFooterSize)
        {
            return;
        }
        std::array<std::byte, kFooterSize> footer{};
        if (FAILED(stream.readAt(stream.size() - kFooterSize, footer)))
        {
            return;
        }
        ByteReader f(footer);
        const uint32_t extensionOffset = *f.u32le();
        f.skip(4);
        if (!f.startsWith(std::string_view("TRUEVISION-XFILE.\0", 18)) || extensionOffset == 0)
        {
            return;
        }
        std::array<std::byte, 2> size{};
        std::array<std::byte, 1> attribute{};
        if (FAILED(stream.readAt(extensionOffset, size)) || ByteReader(size).u16le() != kExtensionSize ||
            FAILED(stream.readAt(static_cast<uint64_t>(extensionOffset) + kExtensionAttributesOffset, attribute)))
        {
            return;
        }
        m_alphaAttribute = std::to_integer<uint8_t>(attribute[0]);
    }

    bool computeHasAlpha(bool mapped, bool gray) const noexcept
    {
        bool hasAlphaData;
        if (mapped)
        {
            hasAlphaData = m_mapEntryBits == 32 || (m_mapEntryBits == 16 && m_alphaBits > 0);
        }
        else if (gray)
        {
            hasAlphaData = m_pixelBits == 16; // gray + alpha (written by GIMP)
        }
        else
        {
            hasAlphaData = (m_pixelBits == 32 || m_pixelBits == 16) && m_alphaBits > 0;
        }
        if (!hasAlphaData)
        {
            return false;
        }
        // The extension area, when present, says whether the alpha data is meaningful.
        if (m_alphaAttribute == kNoAlpha || m_alphaAttribute == kIgnoreAlpha || m_alphaAttribute == kRetainAlpha)
        {
            return false;
        }
        return true;
    }

    HRESULT readColorMap(StreamReader& stream, uint64_t offset)
    {
        const uint32_t entryBytes = (m_mapEntryBits + 7u) / 8u;
        std::vector<std::byte> raw(static_cast<size_t>(m_mapLength) * entryBytes);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, FAILED(stream.readAt(offset, raw)));
        m_palette.resize(m_mapLength);
        for (uint32_t i = 0; i < m_mapLength; ++i)
        {
            const std::byte* e = raw.data() + static_cast<size_t>(i) * entryBytes;
            const auto b = [&](size_t k) { return std::to_integer<uint8_t>(e[k]); };
            switch (entryBytes)
            {
            case 2:
                m_palette[i] = from555(static_cast<uint16_t>(b(0) | b(1) << 8), m_mapEntryBits == 16 && m_alphaBits > 0);
                break;
            case 3:
                m_palette[i] = Bgra{b(0), b(1), b(2), 255};
                break;
            default:
                m_palette[i] = Bgra{b(0), b(1), b(2), b(3)};
                break;
            }
        }
        return S_OK;
    }

    HRESULT convert(std::span<const std::byte> px, Bgra& color) const noexcept
    {
        const auto b = [&](size_t k) { return std::to_integer<uint8_t>(px[k]); };
        switch (m_type)
        {
        case kColorMapped:
        case kRleColorMapped: {
            const uint32_t index = b(0);
            // Indices are relative to the first color map entry.
            RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, index < m_mapFirst || index - m_mapFirst >= m_palette.size());
            color = m_palette[index - m_mapFirst];
            break;
        }
        case kGray:
        case kRleGray:
            color = Bgra{b(0), b(0), b(0), static_cast<uint8_t>(m_pixelBits == 16 ? b(1) : 255)};
            break;
        default:
            if (m_pixelBits <= 16)
            {
                color = from555(static_cast<uint16_t>(b(0) | b(1) << 8), m_pixelBits == 16 && m_alphaBits > 0);
            }
            else if (m_pixelBits == 24)
            {
                color = Bgra{b(0), b(1), b(2), 255};
            }
            else
            {
                color = Bgra{b(0), b(1), b(2), scaleAlpha(b(3))};
            }
            break;
        }
        if (m_alphaAttribute == kPremultipliedAlpha && color.a != 0 && color.a != 255)
        {
            // WIC's 32bppBGRA is straight alpha: undo the premultiplication.
            const auto unpremultiply = [a = color.a](uint8_t c) {
                return static_cast<uint8_t>(std::min(255u, (c * 255u + a / 2u) / a));
            };
            color = Bgra{unpremultiply(color.b), unpremultiply(color.g), unpremultiply(color.r), color.a};
        }
        return S_OK;
    }

    // 32-bit pixels with fewer than 8 alpha bits keep them in the low bits of the fourth byte.
    uint8_t scaleAlpha(uint8_t v) const noexcept
    {
        if (m_alphaBits == 0 || m_alphaBits == 8)
        {
            return v;
        }
        const uint32_t maxv = (1u << m_alphaBits) - 1;
        return static_cast<uint8_t>((std::min<uint32_t>(v, maxv) * 255u + maxv / 2) / maxv);
    }

    ImageInfo m_info;
    uint8_t m_type = 0;
    uint16_t m_mapFirst = 0;
    uint16_t m_mapLength = 0;
    uint8_t m_mapEntryBits = 0;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    uint8_t m_pixelBits = 0;
    uint8_t m_alphaBits = 0;
    bool m_rightToLeft = false;
    bool m_topToBottom = false;
    uint8_t m_alphaAttribute = kAlphaUnknown;
    uint64_t m_rasterOffset = 0;
    std::vector<Bgra> m_palette;
};

} // namespace

std::unique_ptr<Backend> createTgaBackend()
{
    return std::make_unique<TgaBackend>();
}

} // namespace wickit::legacy

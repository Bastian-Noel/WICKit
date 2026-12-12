// ZSoft PCX: 1 bit (1, 3 or 4 planes), 2 bits, 4 bits, 8 bits (palette), 24 bits (3 planes)
// and 32 bits (4 planes), RLE or uncompressed.
// Written from the ZSoft PCX Technical Reference; edge cases checked against KImageFormats
// (logic only, no code copied: docs/DECISIONS.md).

#include "legacy/backends.h"

#include <wincodec.h>

#include <array>
#include <vector>

#include <wil/result.h>

#include "wickit/core/buffered_reader.h"
#include "wickit/core/byte_reader.h"

namespace wickit::legacy
{

namespace
{

constexpr size_t kHeaderSize = 128;
constexpr size_t kHeaderPaletteOffset = 16;
constexpr size_t kVgaPaletteSize = 769; // 0x0C marker + 256 RGB triplets, at the end of the file
constexpr uint8_t kVgaPaletteMarker = 0x0C;

struct Rgb
{
    uint8_t r, g, b;
};

class PcxBackend final : public Backend
{
  public:
    HRESULT open(StreamReader& stream) noexcept override
    try
    {
        std::array<std::byte, kHeaderSize> header{};
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, FAILED(stream.readAt(0, header)));
        ByteReader h(header);
        const uint8_t manufacturer = *h.u8();
        m_version = *h.u8();
        const uint8_t encoding = *h.u8();
        m_bits = *h.u8();
        const uint16_t xmin = *h.u16le();
        const uint16_t ymin = *h.u16le();
        const uint16_t xmax = *h.u16le();
        const uint16_t ymax = *h.u16le();
        const uint16_t hdpi = *h.u16le();
        const uint16_t vdpi = *h.u16le();
        h.seek(65);
        m_planes = *h.u8();
        m_bytesPerLine = *h.u16le();

        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, manufacturer != 0x0A);
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, m_version > 5 || m_version == 1);
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, encoding > 1);
        m_rle = encoding == 1;
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, xmax < xmin || ymax < ymin);
        m_width = static_cast<uint32_t>(xmax - xmin) + 1;
        m_height = static_cast<uint32_t>(ymax - ymin) + 1;

        const bool supported = (m_bits == 1 && (m_planes == 1 || m_planes == 3 || m_planes == 4)) ||
                               (m_bits == 2 && m_planes == 1) || (m_bits == 4 && m_planes == 1) ||
                               (m_bits == 8 && (m_planes == 1 || m_planes == 3 || m_planes == 4));
        RETURN_HR_IF(WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT, !supported);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER,
                     m_bytesPerLine == 0 || m_bytesPerLine < (static_cast<uint64_t>(m_width) * m_bits + 7) / 8);

        // 16-color palette of the header (EGA and 2/4-bit images).
        for (size_t i = 0; i < 16; ++i)
        {
            const auto* e = header.data() + kHeaderPaletteOffset + i * 3;
            m_palette[i] = Rgb{std::to_integer<uint8_t>(e[0]), std::to_integer<uint8_t>(e[1]),
                               std::to_integer<uint8_t>(e[2])};
        }
        if (m_bits == 1 && m_planes == 1)
        {
            m_palette[0] = Rgb{0, 0, 0};
            m_palette[1] = Rgb{255, 255, 255};
        }
        else if (m_bits == 8 && m_planes == 1)
        {
            RETURN_IF_FAILED(readVgaPalette(stream));
        }

        m_info = ImageInfo{};
        m_info.width = m_width;
        m_info.height = m_height;
        m_info.nativeFormat = PixelFormat::Bgra8;
        m_info.hasAlpha = m_bits == 8 && m_planes == 4;
        if (hdpi > 0 && vdpi > 0 && hdpi < 10000 && vdpi < 10000)
        {
            m_info.dpiX = hdpi;
            m_info.dpiY = vdpi;
        }

        uint32_t stride = 0;
        size_t bytes = 0;
        RETURN_IF_FAILED(checkedImageSize(m_width, m_height, PixelFormat::Bgra8, kDefaultMaxPixels, stride, bytes));

        // Minimal encoded size: an RLE byte pair expands to at most 63 bytes.
        const uint64_t decoded = static_cast<uint64_t>(m_bytesPerLine) * m_planes * m_height;
        const uint64_t minBytes = m_rle ? (decoded + 62) / 63 * 2 : decoded;
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, stream.size() - kHeaderSize < minBytes);
        return S_OK;
    }
    CATCH_RETURN()

    const ImageInfo& info() const noexcept override
    {
        return m_info;
    }

    HRESULT decodeFrame(StreamReader& stream, uint32_t index, ImageBuffer& out) noexcept override
    try
    {
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index != 0);
        RETURN_IF_FAILED(out.allocate(m_width, m_height, PixelFormat::Bgra8));
        RETURN_IF_FAILED(stream.seek(kHeaderSize));
        BufferedReader r(stream);

        // One scanline holds every plane, each m_bytesPerLine bytes long.
        std::vector<uint8_t> line(static_cast<size_t>(m_bytesPerLine) * m_planes);
        uint32_t runLeft = 0;
        uint8_t runValue = 0;
        for (uint32_t y = 0; y < m_height; ++y)
        {
            for (auto& b : line)
            {
                if (m_rle)
                {
                    // Runs may continue on the next scanline: the state is kept across lines.
                    while (runLeft == 0)
                    {
                        const int c = r.get();
                        RETURN_HR_IF(FAILED(r.error()) ? r.error() : WINCODEC_ERR_BADIMAGE, c < 0);
                        if ((c & 0xC0) == 0xC0)
                        {
                            runLeft = static_cast<uint32_t>(c) & 0x3F;
                            const int v = r.get();
                            RETURN_HR_IF(FAILED(r.error()) ? r.error() : WINCODEC_ERR_BADIMAGE, v < 0);
                            runValue = static_cast<uint8_t>(v);
                        }
                        else
                        {
                            runLeft = 1;
                            runValue = static_cast<uint8_t>(c);
                        }
                    }
                    b = runValue;
                    --runLeft;
                }
                else
                {
                    const int c = r.get();
                    RETURN_HR_IF(FAILED(r.error()) ? r.error() : WINCODEC_ERR_BADIMAGE, c < 0);
                    b = static_cast<uint8_t>(c);
                }
            }
            storeLine(line, out, y);
        }
        return S_OK;
    }
    CATCH_RETURN()

  private:
    HRESULT readVgaPalette(StreamReader& stream)
    {
        // Grayscale when the file has no VGA palette (versions before 3.0, or missing marker).
        for (uint32_t i = 0; i < 256; ++i)
        {
            m_vga[i] = Rgb{static_cast<uint8_t>(i), static_cast<uint8_t>(i), static_cast<uint8_t>(i)};
        }
        if (stream.size() < kHeaderSize + kVgaPaletteSize)
        {
            return S_OK;
        }
        std::array<std::byte, kVgaPaletteSize> raw{};
        RETURN_IF_FAILED(stream.readAt(stream.size() - kVgaPaletteSize, raw));
        if (std::to_integer<uint8_t>(raw[0]) != kVgaPaletteMarker)
        {
            return S_OK;
        }
        for (uint32_t i = 0; i < 256; ++i)
        {
            m_vga[i] = Rgb{std::to_integer<uint8_t>(raw[1 + i * 3]), std::to_integer<uint8_t>(raw[2 + i * 3]),
                           std::to_integer<uint8_t>(raw[3 + i * 3])};
        }
        return S_OK;
    }

    void storeLine(const std::vector<uint8_t>& line, ImageBuffer& out, uint32_t y) const noexcept
    {
        std::byte* row = out.pixels.data() + static_cast<size_t>(y) * out.stride;
        const size_t bpl = m_bytesPerLine;
        const auto put = [row](uint32_t x, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
            std::byte* p = row + static_cast<size_t>(x) * 4;
            p[0] = static_cast<std::byte>(b);
            p[1] = static_cast<std::byte>(g);
            p[2] = static_cast<std::byte>(r);
            p[3] = static_cast<std::byte>(a);
        };

        for (uint32_t x = 0; x < m_width; ++x)
        {
            if (m_bits == 8)
            {
                if (m_planes == 1)
                {
                    const Rgb& c = m_vga[line[x]];
                    put(x, c.r, c.g, c.b, 255);
                }
                else
                {
                    const uint8_t a = m_planes == 4 ? line[3 * bpl + x] : 255;
                    put(x, line[x], line[bpl + x], line[2 * bpl + x], a);
                }
            }
            else if (m_bits == 1)
            {
                // Bit planes: plane p gives bit p of the palette index.
                uint32_t index = 0;
                for (uint32_t p = 0; p < m_planes; ++p)
                {
                    const uint32_t bit = (line[p * bpl + x / 8] >> (7 - x % 8)) & 1;
                    index |= bit << p;
                }
                const Rgb& c = m_palette[index];
                put(x, c.r, c.g, c.b, 255);
            }
            else
            {
                // Packed pixels, most significant bits first.
                const uint32_t perByte = 8 / m_bits;
                const uint32_t shift = (perByte - 1 - x % perByte) * m_bits;
                const uint32_t index = (line[x / perByte] >> shift) & ((1u << m_bits) - 1);
                const Rgb& c = m_palette[index];
                put(x, c.r, c.g, c.b, 255);
            }
        }
    }

    ImageInfo m_info;
    uint8_t m_version = 0;
    bool m_rle = true;
    uint8_t m_bits = 0;
    uint8_t m_planes = 0;
    uint16_t m_bytesPerLine = 0;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    std::array<Rgb, 16> m_palette{};
    std::array<Rgb, 256> m_vga{};
};

} // namespace

std::unique_ptr<Backend> createPcxBackend()
{
    return std::make_unique<PcxBackend>();
}

} // namespace wickit::legacy

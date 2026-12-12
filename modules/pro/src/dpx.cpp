// DPX backend (SMPTE 268M), written from the specification.
//
// Header (offsets in bytes; all values in the byte order given by the magic number):
//   0     magic "SDPX" (big-endian file) or "XPDS" (little-endian file)
//   4     offset to image data
//   768   orientation (u16), 770 number of image elements (u16),
//   772   pixels per line (u32), 776 lines per image element (u32)
//   780   image element 1 (72 bytes): +0 data sign, +20 descriptor, +21 transfer, +22 colorimetric,
//         +23 bit depth, +24 packing (u16), +26 encoding (u16), +28 offset to data, +32 end-of-line padding
// Undefined fields are all ones.
//
// Supported: first image element; descriptors 50 (RGB), 51 (RGBA), 52 (ABGR), 6 (luma);
// 8, 10, 12 and 16 bits, unsigned, not run-length encoded; packing 1 (filled, method A: padding in
// the low bits) and 2 (filled, method B: padding in the high bits), and for 8/16 bits any packing.
// Lines start on 32-bit boundaries (filled packing), plus the end-of-line padding when defined.
// Orientations 0 to 3 (flips). Everything else returns E_NOTIMPL (see docs/notes/pro.md).
//
// Output: 32bpp BGRA for 8 bits, 64bpp RGBA otherwise (samples rescaled to 16 bits). The code
// values are output as stored: no log -> linear (Cineon / printing density) conversion.

#include <windows.h>
#include <wincodec.h>

#include <array>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include <wil/result_macros.h>

#include "wickit/core/byte_reader.h"
#include "wickit/core/exif.h"
#include "pro/backends.h"

namespace wickit::pro
{
namespace
{

constexpr size_t kHeaderBytes = 1408; // file information + image information headers
constexpr uint32_t kUndefined32 = 0xFFFFFFFF;

class DpxBackend final : public Backend
{
  public:
    HRESULT open(StreamReader& stream) noexcept override
    try
    {
        m_info = {};
        m_open = false;
        std::vector<std::byte> header;
        RETURN_IF_FAILED(stream.readHeader(kHeaderBytes, header));
        ByteReader r(header);
        const auto magic = r.u32be();
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, !magic || (*magic != 0x53445058 && *magic != 0x58504453));
        m_bigEndian = *magic == 0x53445058; // "SDPX" read in big-endian order
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, header.size() < kHeaderBytes);

        const auto u32 = [&](size_t offset) -> uint32_t {
            ByteReader at(header);
            at.seek(offset);
            return (m_bigEndian ? at.u32be() : at.u32le()).value_or(kUndefined32);
        };
        const auto u16 = [&](size_t offset) -> uint32_t {
            ByteReader at(header);
            at.seek(offset);
            return (m_bigEndian ? at.u16be() : at.u16le()).value_or(0xFFFF);
        };
        const auto u8 = [&](size_t offset) -> uint32_t { return std::to_integer<uint32_t>(header[offset]); };

        const uint32_t imageOffset = u32(4);
        uint32_t orientation = u16(768);
        const uint32_t elements = u16(770);
        m_info.width = u32(772);
        m_info.height = u32(776);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, elements == 0 || elements > 8 || m_info.width == 0 ||
                                                 m_info.height == 0 || m_info.width == kUndefined32 ||
                                                 m_info.height == kUndefined32);
        if (orientation == 0xFFFF)
        {
            orientation = 0;
        }
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, orientation > 7);
        RETURN_HR_IF(E_NOTIMPL, orientation > 3); // transposed orientations
        m_flipX = (orientation & 1) != 0;
        m_flipY = (orientation & 2) != 0;

        constexpr size_t e = 780; // first image element
        const uint32_t sign = u32(e + 0);
        const uint32_t descriptor = u8(e + 20);
        m_bits = u8(e + 23);
        const uint32_t packing = u16(e + 24);
        const uint32_t encoding = u16(e + 26);
        uint32_t dataOffset = u32(e + 28);
        const uint32_t eolPadding = u32(e + 32);

        switch (descriptor)
        {
        case 50:
            m_channels = 3;
            break;
        case 51:
        case 52:
            m_channels = 4;
            break;
        case 6:
            m_channels = 1;
            break;
        default:
            return E_NOTIMPL; // single R/G/B/A/depth elements, YCbCr, composite, user-defined
        }
        m_abgr = descriptor == 52;
        RETURN_HR_IF(E_NOTIMPL, sign == 1);                  // signed samples
        RETURN_HR_IF(E_NOTIMPL, encoding != 0 && encoding != 0xFFFF); // run-length encoding
        RETURN_HR_IF(E_NOTIMPL, m_bits != 8 && m_bits != 10 && m_bits != 12 && m_bits != 16);
        if (m_bits == 10 || m_bits == 12)
        {
            RETURN_HR_IF(E_NOTIMPL, packing == 0);          // packed into 32-bit words
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, packing != 1 && packing != 2);
        }
        m_methodA = packing == 1;
        if (dataOffset == 0 || dataOffset == kUndefined32)
        {
            dataOffset = imageOffset;
        }
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, dataOffset == kUndefined32 || dataOffset < kHeaderBytes ||
                                                 dataOffset >= stream.size());
        m_dataOffset = dataOffset;

        m_info.nativeFormat = m_bits == 8 ? PixelFormat::Bgra8 : PixelFormat::Rgba16;
        m_info.hasAlpha = m_channels == 4;
        uint32_t stride = 0;
        size_t bytes = 0;
        RETURN_IF_FAILED(checkedImageSize(m_info.width, m_info.height, m_info.nativeFormat, kDefaultMaxPixels, stride,
                                          bytes));

        // Bytes per line: whole 32-bit words for filled packing, plus the end-of-line padding.
        const uint64_t samples = static_cast<uint64_t>(m_info.width) * m_channels;
        uint64_t packed = 0;
        uint64_t aligned = 0;
        switch (m_bits)
        {
        case 8:
            packed = samples;
            aligned = (samples + 3) / 4 * 4;
            break;
        case 10:
            packed = aligned = (samples + 2) / 3 * 4;
            break;
        default: // 12 and 16 bits: one 16-bit word per sample
            packed = samples * 2;
            aligned = (samples * 2 + 3) / 4 * 4;
            break;
        }
        const uint64_t padding = (eolPadding == kUndefined32) ? 0 : eolPadding;
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, padding > (1u << 20));
        const uint64_t available = stream.size() - m_dataOffset;
        m_rowBytes = aligned + padding;
        m_lineBytes = packed;
        if (m_rowBytes * m_info.height > available && padding == 0 && (packed * m_info.height <= available))
        {
            m_rowBytes = packed; // some writers do not align 8/16-bit lines (FFmpeg accepts them too)
        }
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, m_rowBytes * m_info.height > available || m_rowBytes > SIZE_MAX);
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
        std::vector<std::byte> line(static_cast<size_t>(m_lineBytes));
        std::vector<uint32_t> samples(static_cast<size_t>(m_info.width) * m_channels);
        const uint32_t max = (1u << m_bits) - 1;

        for (uint32_t y = 0; y < m_info.height; ++y)
        {
            const HRESULT hr = stream.readAt(m_dataOffset + static_cast<uint64_t>(y) * m_rowBytes, line);
            RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, FAILED(hr));
            unpack(line, samples);
            const uint32_t row = m_flipY ? m_info.height - 1 - y : y;
            std::byte* dst = out.pixels.data() + static_cast<size_t>(row) * out.stride;
            for (uint32_t x = 0; x < m_info.width; ++x)
            {
                const uint32_t* s = &samples[static_cast<size_t>(x) * m_channels];
                std::array<uint32_t, 4> rgba{};
                if (m_channels == 1)
                {
                    rgba = {s[0], s[0], s[0], max};
                }
                else if (m_channels == 3)
                {
                    rgba = {s[0], s[1], s[2], max};
                }
                else if (m_abgr)
                {
                    rgba = {s[3], s[2], s[1], s[0]};
                }
                else
                {
                    rgba = {s[0], s[1], s[2], s[3]};
                }
                const uint32_t column = m_flipX ? m_info.width - 1 - x : x;
                if (m_bits == 8)
                {
                    const std::array<uint8_t, 4> px{static_cast<uint8_t>(rgba[2]), static_cast<uint8_t>(rgba[1]),
                                                    static_cast<uint8_t>(rgba[0]), static_cast<uint8_t>(rgba[3])};
                    std::memcpy(dst + static_cast<size_t>(column) * 4, px.data(), 4);
                }
                else
                {
                    std::array<uint16_t, 4> px{};
                    for (int c = 0; c < 4; ++c)
                    {
                        px[c] = static_cast<uint16_t>((static_cast<uint64_t>(rgba[c]) * 65535 + max / 2) / max);
                    }
                    std::memcpy(dst + static_cast<size_t>(column) * 8, px.data(), 8);
                }
            }
        }
        return S_OK;
    }
    CATCH_RETURN()

    // Generic file header strings (SMPTE 268M): file name 36, creation date 136, creator 160, project
    // 200 bytes at 260, copyright 200 bytes at 460; NUL padded, all ones when undefined. Written as
    // the EXIF tags DocumentName, DateTime, Software, ImageDescription, Copyright.
    HRESULT metadata(StreamReader& stream, Metadata& out) noexcept override
    try
    {
        out = {};
        std::vector<std::byte> header;
        RETURN_IF_FAILED(stream.readHeader(kHeaderBytes, header));
        if (header.size() < kHeaderBytes)
        {
            return S_FALSE;
        }
        const auto text = [&](size_t offset, size_t length) {
            const char* p = reinterpret_cast<const char*>(header.data()) + offset;
            return std::string_view(p, strnlen(p, length));
        };
        using Ifd = exif::Builder::Ifd;
        exif::Builder b;
        b.ascii(Ifd::Ifd0, 269, text(36, 100));  // DocumentName
        b.ascii(Ifd::Ifd0, 305, text(160, 100)); // Software (creator)
        b.ascii(Ifd::Ifd0, 270, text(260, 200)); // ImageDescription (project name)
        b.ascii(Ifd::Ifd0, 33432, text(460, 200)); // Copyright
        // "YYYY:MM:DD:HH:MM:SS:LTZ" -> "YYYY:MM:DD HH:MM:SS"
        const std::string_view date = text(136, 24);
        const auto digits = [&](size_t at, size_t n) {
            for (size_t i = at; i < at + n; ++i)
            {
                if (i >= date.size() || date[i] < '0' || date[i] > '9')
                {
                    return false;
                }
            }
            return true;
        };
        if (date.size() >= 19 && digits(0, 4) && digits(5, 2) && digits(8, 2) && digits(11, 2) && digits(14, 2) &&
            digits(17, 2))
        {
            std::string stamp(date.substr(0, 19));
            stamp[10] = ' ';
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

  private:
    [[nodiscard]] uint32_t word32(const std::byte* p) const noexcept
    {
        const auto b = [&](int i) { return std::to_integer<uint32_t>(p[i]); };
        return m_bigEndian ? (b(0) << 24 | b(1) << 16 | b(2) << 8 | b(3)) : (b(3) << 24 | b(2) << 16 | b(1) << 8 | b(0));
    }

    [[nodiscard]] uint32_t word16(const std::byte* p) const noexcept
    {
        const auto b = [&](int i) { return std::to_integer<uint32_t>(p[i]); };
        return m_bigEndian ? (b(0) << 8 | b(1)) : (b(1) << 8 | b(0));
    }

    // Unpacks one line (m_lineBytes bytes) into samples.
    void unpack(const std::vector<std::byte>& line, std::vector<uint32_t>& samples) const noexcept
    {
        const size_t count = samples.size();
        switch (m_bits)
        {
        case 8:
            for (size_t i = 0; i < count; ++i)
            {
                samples[i] = std::to_integer<uint32_t>(line[i]);
            }
            break;
        case 10:
            // Three samples per 32-bit word, first in the high bits; method A: bits 31-22, 21-12,
            // 11-2 (2 padding bits at the bottom); method B: bits 29-20, 19-10, 9-0.
            for (size_t i = 0; i < count; ++i)
            {
                const uint32_t w = word32(&line[i / 3 * 4]);
                const uint32_t shift = (m_methodA ? 22u : 20u) - static_cast<uint32_t>(i % 3) * 10;
                samples[i] = (w >> shift) & 0x3FF;
            }
            break;
        case 12:
            // One sample per 16-bit word; method A: in the 12 high bits; method B: in the 12 low bits.
            for (size_t i = 0; i < count; ++i)
            {
                const uint32_t w = word16(&line[i * 2]);
                samples[i] = m_methodA ? (w >> 4) : (w & 0xFFF);
            }
            break;
        default:
            for (size_t i = 0; i < count; ++i)
            {
                samples[i] = word16(&line[i * 2]);
            }
            break;
        }
    }

    ImageInfo m_info;
    bool m_open = false;
    bool m_bigEndian = true;
    bool m_flipX = false;
    bool m_flipY = false;
    bool m_abgr = false;
    bool m_methodA = true;
    uint32_t m_channels = 3;
    uint32_t m_bits = 8;
    uint64_t m_dataOffset = 0;
    uint64_t m_rowBytes = 0;
    uint64_t m_lineBytes = 0;
};

} // namespace

std::unique_ptr<Backend> createDpxBackend()
{
    return std::make_unique<DpxBackend>();
}

} // namespace wickit::pro

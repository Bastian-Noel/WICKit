// Netpbm family: PBM (P1/P4), PGM (P2/P5), PPM (P3/P6) and PAM (P7).
// Format reference: netpbm.sourceforge.net (pbm, pgm, ppm, pam man pages).
//
// Robustness rules (CLAUDE.md §9): header values are never trusted; the image size is
// checked against the pixel limit and against the bytes left in the stream before any
// allocation; every read is bounded.

#include "legacy/backends.h"

#include <wincodec.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <vector>

#include <wil/result.h>

#include "wickit/core/buffered_reader.h"

namespace wickit::legacy
{

namespace
{

constexpr uint32_t kMaxHeaderBytes = 64 * 1024;

bool isSpace(int c) noexcept
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

// Skips whitespace and '#' comments (comments run to the end of the line).
void skipSpaceAndComments(BufferedReader& r) noexcept
{
    for (;;)
    {
        const int c = r.peek();
        if (isSpace(c))
        {
            r.get();
        }
        else if (c == '#')
        {
            int d;
            do
            {
                d = r.get();
            } while (d >= 0 && d != '\n' && d != '\r');
        }
        else
        {
            return;
        }
    }
}

// Reads an unsigned decimal number after optional whitespace/comments.
// Fails on a missing number or a value above `maxValue`.
bool readNumber(BufferedReader& r, uint32_t maxValue, uint32_t& value) noexcept
{
    skipSpaceAndComments(r);
    uint64_t v = 0;
    int digits = 0;
    while (r.peek() >= '0' && r.peek() <= '9')
    {
        v = v * 10 + static_cast<uint64_t>(r.get() - '0');
        if (v > maxValue)
        {
            return false;
        }
        ++digits;
    }
    if (digits == 0)
    {
        return false;
    }
    value = static_cast<uint32_t>(v);
    return true;
}

class PnmBackend final : public Backend
{
  public:
    HRESULT open(StreamReader& stream) noexcept override
    try
    {
        RETURN_IF_FAILED(stream.seek(0));
        BufferedReader r(stream);

        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, r.get() != 'P');
        const int kind = r.get();
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, kind < '1' || kind > '7');
        m_magic = static_cast<char>(kind);
        m_ascii = kind <= '3';

        if (kind == '7')
        {
            RETURN_IF_FAILED(parsePamHeader(r));
        }
        else
        {
            RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, !isSpace(r.peek()) && r.peek() != '#');
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !readNumber(r, UINT32_MAX, m_width));
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !readNumber(r, UINT32_MAX, m_height));
            const bool bitmap = kind == '1' || kind == '4';
            m_maxval = 1;
            if (!bitmap)
            {
                RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !readNumber(r, 65535, m_maxval));
            }
            m_channels = (kind == '3' || kind == '6') ? 3 : 1;
            m_bitmap = bitmap;
            // Exactly one whitespace character separates the header from the raster.
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !isSpace(r.get()));
        }
        RETURN_IF_FAILED(r.error());
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, m_maxval == 0 || m_width == 0 || m_height == 0);
        m_rasterOffset = r.position();

        m_info = ImageInfo{};
        m_info.width = m_width;
        m_info.height = m_height;
        m_info.nativeFormat = m_maxval > 255 ? PixelFormat::Rgba16 : PixelFormat::Bgra8;
        m_info.hasAlpha = m_channels == 2 || m_channels == 4;

        uint32_t stride = 0;
        size_t bytes = 0;
        RETURN_IF_FAILED(checkedImageSize(m_width, m_height, m_info.nativeFormat, kDefaultMaxPixels, stride, bytes));

        // A raster cannot be shorter than its minimal encoding: refuse before allocating.
        const uint64_t available = stream.size() - m_rasterOffset;
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, available < minimalRasterBytes());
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
        RETURN_IF_FAILED(out.allocate(m_width, m_height, m_info.nativeFormat));
        RETURN_IF_FAILED(stream.seek(m_rasterOffset));
        BufferedReader r(stream);

        std::vector<uint32_t> samples(static_cast<size_t>(m_width) * m_channels);
        std::vector<std::byte> raw(rawRowBytes());
        for (uint32_t y = 0; y < m_height; ++y)
        {
            if (m_ascii)
            {
                RETURN_IF_FAILED(readAsciiRow(r, samples));
            }
            else
            {
                RETURN_HR_IF(FAILED(r.error()) ? r.error() : WINCODEC_ERR_BADIMAGE, !r.read(raw));
                unpackRawRow(raw, samples);
            }
            storeRow(samples, out, y);
        }
        return S_OK;
    }
    CATCH_RETURN()

  private:
    HRESULT parsePamHeader(BufferedReader& r)
    {
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, r.get() != '\n');
        bool haveWidth = false;
        bool haveHeight = false;
        bool haveDepth = false;
        bool haveMaxval = false;
        for (;;)
        {
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, r.position() > kMaxHeaderBytes);
            skipSpaceAndComments(r);
            std::string word;
            while (r.peek() >= 0 && !isSpace(r.peek()) && word.size() < 16)
            {
                word.push_back(static_cast<char>(r.get()));
            }
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, word.empty());
            if (word == "ENDHDR")
            {
                // The raster starts after the end of the ENDHDR line.
                RETURN_HR_IF(WINCODEC_ERR_BADHEADER, r.get() != '\n');
                break;
            }
            if (word == "WIDTH")
            {
                RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !readNumber(r, UINT32_MAX, m_width));
                haveWidth = true;
            }
            else if (word == "HEIGHT")
            {
                RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !readNumber(r, UINT32_MAX, m_height));
                haveHeight = true;
            }
            else if (word == "DEPTH")
            {
                RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !readNumber(r, 4, m_channels) || m_channels == 0);
                haveDepth = true;
            }
            else if (word == "MAXVAL")
            {
                RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !readNumber(r, 65535, m_maxval));
                haveMaxval = true;
            }
            else if (word == "TUPLTYPE")
            {
                // Informative only: the layout is fully given by DEPTH and MAXVAL.
                int c;
                do
                {
                    c = r.get();
                } while (c >= 0 && c != '\n');
            }
            else
            {
                return WINCODEC_ERR_BADHEADER;
            }
        }
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !(haveWidth && haveHeight && haveDepth && haveMaxval));
        m_bitmap = false;
        return S_OK;
    }

    // Bytes per stored sample in binary rasters.
    uint32_t sampleBytes() const noexcept
    {
        return m_maxval > 255 ? 2 : 1;
    }

    size_t rawRowBytes() const noexcept
    {
        if (m_ascii)
        {
            return 0;
        }
        if (m_bitmap)
        {
            return (static_cast<size_t>(m_width) + 7) / 8;
        }
        return static_cast<size_t>(m_width) * m_channels * sampleBytes();
    }

    uint64_t minimalRasterBytes() const noexcept
    {
        const uint64_t samples = static_cast<uint64_t>(m_width) * m_height * m_channels;
        if (m_ascii)
        {
            return samples; // at least one digit per sample
        }
        return static_cast<uint64_t>(rawRowBytes()) * m_height;
    }

    HRESULT readAsciiRow(BufferedReader& r, std::vector<uint32_t>& samples) noexcept
    {
        for (auto& s : samples)
        {
            if (m_bitmap)
            {
                // P1: digits may be written without separators.
                skipSpaceAndComments(r);
                const int c = r.get();
                RETURN_HR_IF(FAILED(r.error()) ? r.error() : WINCODEC_ERR_BADIMAGE, c != '0' && c != '1');
                s = c == '1' ? 0u : 1u; // PBM: 1 is black
            }
            else
            {
                uint32_t v = 0;
                RETURN_HR_IF(FAILED(r.error()) ? r.error() : WINCODEC_ERR_BADIMAGE, !readNumber(r, 65535, v));
                s = std::min(v, m_maxval);
            }
        }
        return S_OK;
    }

    void unpackRawRow(std::span<const std::byte> raw, std::vector<uint32_t>& samples) const noexcept
    {
        if (m_bitmap)
        {
            for (uint32_t x = 0; x < m_width; ++x)
            {
                const auto byte = std::to_integer<uint32_t>(raw[x / 8]);
                const uint32_t bit = (byte >> (7 - (x % 8))) & 1;
                samples[x] = bit ? 0u : 1u; // PBM: 1 is black
            }
            return;
        }
        if (sampleBytes() == 1)
        {
            for (size_t i = 0; i < samples.size(); ++i)
            {
                samples[i] = std::min(std::to_integer<uint32_t>(raw[i]), m_maxval);
            }
        }
        else
        {
            for (size_t i = 0; i < samples.size(); ++i)
            {
                const uint32_t v = std::to_integer<uint32_t>(raw[2 * i]) << 8 | std::to_integer<uint32_t>(raw[2 * i + 1]);
                samples[i] = std::min(v, m_maxval);
            }
        }
    }

    void storeRow(const std::vector<uint32_t>& samples, ImageBuffer& out, uint32_t y) const noexcept
    {
        std::byte* row = out.pixels.data() + static_cast<size_t>(y) * out.stride;
        const uint32_t maxval = m_maxval;
        const auto scale8 = [maxval](uint32_t v) { return static_cast<uint8_t>((v * 255u + maxval / 2) / maxval); };
        const auto scale16 = [maxval](uint32_t v) {
            return static_cast<uint16_t>((static_cast<uint64_t>(v) * 65535u + maxval / 2) / maxval);
        };

        for (uint32_t x = 0; x < m_width; ++x)
        {
            const uint32_t* s = samples.data() + static_cast<size_t>(x) * m_channels;
            uint32_t r;
            uint32_t g;
            uint32_t b;
            uint32_t a = maxval;
            switch (m_channels)
            {
            case 1:
                r = g = b = s[0];
                break;
            case 2:
                r = g = b = s[0];
                a = s[1];
                break;
            case 3:
                r = s[0];
                g = s[1];
                b = s[2];
                break;
            default:
                r = s[0];
                g = s[1];
                b = s[2];
                a = s[3];
                break;
            }
            if (out.format == PixelFormat::Bgra8)
            {
                std::byte* p = row + static_cast<size_t>(x) * 4;
                p[0] = static_cast<std::byte>(scale8(b));
                p[1] = static_cast<std::byte>(scale8(g));
                p[2] = static_cast<std::byte>(scale8(r));
                p[3] = static_cast<std::byte>(scale8(a));
            }
            else
            {
                const std::array<uint16_t, 4> px{scale16(r), scale16(g), scale16(b), scale16(a)};
                std::memcpy(row + static_cast<size_t>(x) * 8, px.data(), 8); // little-endian, as WIC expects
            }
        }
    }

    ImageInfo m_info;
    char m_magic = 0;
    bool m_ascii = false;
    bool m_bitmap = false;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    uint32_t m_maxval = 0;
    uint32_t m_channels = 0;
    uint64_t m_rasterOffset = 0;
};

} // namespace

std::unique_ptr<Backend> createPnmBackend()
{
    return std::make_unique<PnmBackend>();
}

} // namespace wickit::legacy

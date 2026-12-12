// Radiance HDR backend (.hdr, .rgbe, .pic), written from the Radiance file format description
// (G. Ward, "The RADIANCE Picture File Format" and Radiance's resolu.c / color.c behavior).
// KImageFormats' hdr.cpp was only read for edge cases (docs/DECISIONS.md, 2026-12-10).
//
// File layout:
//   "#?<program>\n"                 magic line ("#?RADIANCE", "#?RGBE", ...)
//   header lines\n                  FORMAT=32-bit_rle_rgbe | 32-bit_rle_xyze, EXPOSURE=, COLORCORR=, comments...
//   "\n"                            empty line: end of header
//   "-Y <h> +X <w>\n"               resolution line: one of 8 orientations
//   scanlines                       flat RGBE pixels, old RLE (1,1,1,n repeat pixels), or new RLE
//                                   (2, 2, len hi, len lo, then the 4 components run-length coded)
//
// Output: 128bpp RGBA float, linear. Values are the stored ones: EXPOSURE and COLORCORR are not
// divided out (same as Radiance's own viewers and most readers; see docs/notes/pro.md).
// RGBE -> float: mantissa * 2^(exponent - 136) (Ward's rgbe.c), 0 when the exponent is 0.
// XYZE files are converted to RGB with Radiance's standard primaries (equal-energy white).

#include <windows.h>
#include <wincodec.h>

#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include <wil/result_macros.h>

#include "wickit/core/buffered_reader.h"
#include "pro/backends.h"

namespace wickit::pro
{
namespace
{

constexpr size_t kMaxLine = 4096;           // longest header line accepted
constexpr uint64_t kMaxHeader = 1 << 20;    // header (all lines) size limit
constexpr uint32_t kMinRleLength = 8;       // new RLE is only used for 8..32767 pixels per scanline
constexpr uint32_t kMaxRleLength = 0x7fff;

using Matrix3 = std::array<std::array<double, 3>, 3>;

Matrix3 invert(const Matrix3& m) noexcept
{
    const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
                       m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                       m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    Matrix3 r{};
    r[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) / det;
    r[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) / det;
    r[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) / det;
    r[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) / det;
    r[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) / det;
    r[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) / det;
    r[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) / det;
    r[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) / det;
    r[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) / det;
    return r;
}

// XYZ -> RGB for Radiance's standard primaries (src/common/color.h: R 0.640 0.330, G 0.290 0.600,
// B 0.150 0.060, white 1/3 1/3), so that XYZ (1,1,1) maps to RGB (1,1,1).
Matrix3 radianceXyzToRgb() noexcept
{
    constexpr double xy[4][2] = {{0.640, 0.330}, {0.290, 0.600}, {0.150, 0.060}, {1.0 / 3.0, 1.0 / 3.0}};
    Matrix3 p{};
    for (int i = 0; i < 3; ++i)
    {
        p[0][i] = xy[i][0] / xy[i][1];
        p[1][i] = 1.0;
        p[2][i] = (1.0 - xy[i][0] - xy[i][1]) / xy[i][1];
    }
    const std::array<double, 3> white{xy[3][0] / xy[3][1], 1.0, (1.0 - xy[3][0] - xy[3][1]) / xy[3][1]};
    const Matrix3 pi = invert(p);
    std::array<double, 3> s{};
    for (int i = 0; i < 3; ++i)
    {
        s[i] = pi[i][0] * white[0] + pi[i][1] * white[1] + pi[i][2] * white[2];
    }
    Matrix3 rgbToXyz{};
    for (int r = 0; r < 3; ++r)
    {
        for (int c = 0; c < 3; ++c)
        {
            rgbToXyz[r][c] = p[r][c] * s[c];
        }
    }
    return invert(rgbToXyz);
}

// Reads one '\n'-terminated line (without the terminator). False at end of stream, on a line
// longer than kMaxLine, or when the header grows past kMaxHeader.
bool readLine(BufferedReader& in, std::string& line)
{
    line.clear();
    for (;;)
    {
        if (in.position() > kMaxHeader)
        {
            return false;
        }
        const int c = in.get();
        if (c < 0)
        {
            return false;
        }
        if (c == '\n')
        {
            return true;
        }
        if (line.size() >= kMaxLine)
        {
            return false;
        }
        line.push_back(static_cast<char>(c));
    }
}

std::string_view trim(std::string_view s) noexcept
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
    {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
    {
        s.remove_suffix(1);
    }
    return s;
}

// One "<sign><axis> <count>" pair of the resolution line.
bool parseAxis(std::string_view& s, char& sign, char& axis, uint32_t& count) noexcept
{
    s = trim(s);
    if (s.size() < 2 || (s[0] != '+' && s[0] != '-') || (s[1] != 'X' && s[1] != 'Y'))
    {
        return false;
    }
    sign = s[0];
    axis = s[1];
    s.remove_prefix(2);
    if (s.empty() || (s.front() != ' ' && s.front() != '\t'))
    {
        return false;
    }
    s = trim(s);
    uint64_t value = 0;
    size_t digits = 0;
    while (digits < s.size() && s[digits] >= '0' && s[digits] <= '9')
    {
        value = value * 10 + static_cast<uint64_t>(s[digits] - '0');
        if (value > 0x7fffffff)
        {
            return false;
        }
        ++digits;
    }
    if (digits == 0 || value == 0)
    {
        return false;
    }
    count = static_cast<uint32_t>(value);
    s.remove_prefix(digits);
    return true;
}

class HdrBackend final : public Backend
{
  public:
    HRESULT open(StreamReader& stream) noexcept override
    try
    {
        m_info = {};
        std::vector<std::byte> magic;
        RETURN_IF_FAILED(stream.readHeader(2, magic));
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT,
                     magic.size() < 2 || magic[0] != std::byte{'#'} || magic[1] != std::byte{'?'});

        RETURN_IF_FAILED(stream.seek(0));
        BufferedReader in(stream);
        std::string line;
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !readLine(in, line)); // "#?RADIANCE"
        m_xyze = false;
        for (;;)
        {
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !readLine(in, line));
            const std::string_view text = trim(line);
            if (text.empty())
            {
                break; // end of header
            }
            if (line.starts_with("FORMAT="))
            {
                const std::string_view format = trim(std::string_view(line).substr(7));
                if (format == "32-bit_rle_rgbe")
                {
                    m_xyze = false;
                }
                else if (format == "32-bit_rle_xyze")
                {
                    m_xyze = true;
                }
                else
                {
                    return WINCODEC_ERR_BADHEADER;
                }
            }
        }

        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !readLine(in, line));
        std::string_view res = line;
        char sign1 = 0;
        char axis1 = 0;
        char sign2 = 0;
        char axis2 = 0;
        uint32_t n1 = 0;
        uint32_t n2 = 0;
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !parseAxis(res, sign1, axis1, n1) || !parseAxis(res, sign2, axis2, n2));
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !trim(res).empty() || axis1 == axis2);

        m_yMajor = axis1 == 'Y';
        // Radiance's pix2loc: YMAJOR / XDECR / YDECR flags.
        m_xDecreasing = (m_yMajor ? sign2 : sign1) == '-';
        m_yDecreasing = (m_yMajor ? sign1 : sign2) == '-';
        m_info.width = m_yMajor ? n2 : n1;
        m_info.height = m_yMajor ? n1 : n2;
        m_info.nativeFormat = PixelFormat::RgbaFloat;
        m_info.hasAlpha = false;
        m_dataOffset = in.position();

        uint32_t stride = 0;
        size_t bytes = 0;
        RETURN_IF_FAILED(checkedImageSize(m_info.width, m_info.height, m_info.nativeFormat, kDefaultMaxPixels, stride,
                                          bytes));
        // Every scanline takes at least 4 bytes: refuse sizes the file cannot hold before allocating.
        const uint64_t scanlines = m_yMajor ? m_info.height : m_info.width;
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, stream.size() < m_dataOffset || stream.size() - m_dataOffset < scanlines * 4);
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
        RETURN_IF_FAILED(out.allocate(m_info.width, m_info.height, PixelFormat::RgbaFloat));
        RETURN_IF_FAILED(stream.seek(m_dataOffset));
        BufferedReader in(stream);

        const uint32_t scanlines = m_yMajor ? m_info.height : m_info.width;
        const uint32_t length = m_yMajor ? m_info.width : m_info.height;
        std::vector<uint8_t> rgbe(static_cast<size_t>(length) * 4);
        const Matrix3 xyzToRgb = radianceXyzToRgb();

        for (uint32_t s = 0; s < scanlines; ++s)
        {
            if (!readScanline(in, rgbe, length))
            {
                return FAILED(in.error()) ? in.error() : WINCODEC_ERR_BADIMAGE;
            }
            for (uint32_t p = 0; p < length; ++p)
            {
                // Position in Radiance's coordinates (x right, y up), then top-down row.
                uint32_t x = m_yMajor ? p : s;
                uint32_t y = m_yMajor ? s : p;
                if (m_xDecreasing)
                {
                    x = m_info.width - 1 - x;
                }
                if (m_yDecreasing)
                {
                    y = m_info.height - 1 - y;
                }
                const uint32_t row = m_info.height - 1 - y;

                const uint8_t* px = &rgbe[static_cast<size_t>(p) * 4];
                std::array<float, 3> c{0.0f, 0.0f, 0.0f};
                if (px[3] != 0)
                {
                    const float f = std::ldexp(1.0f, static_cast<int>(px[3]) - 136);
                    c = {px[0] * f, px[1] * f, px[2] * f};
                    if (m_xyze)
                    {
                        std::array<float, 3> rgb{};
                        for (int i = 0; i < 3; ++i)
                        {
                            rgb[i] = static_cast<float>(xyzToRgb[i][0] * c[0] + xyzToRgb[i][1] * c[1] +
                                                        xyzToRgb[i][2] * c[2]);
                        }
                        c = rgb;
                    }
                }
                const std::array<float, 4> rgba{c[0], c[1], c[2], 1.0f};
                std::memcpy(out.pixels.data() + static_cast<size_t>(row) * out.stride + static_cast<size_t>(x) * 16,
                            rgba.data(), sizeof(rgba));
            }
        }
        return S_OK;
    }
    CATCH_RETURN()

  private:
    // Flat or old run-length scanline from pixel `start` (Radiance's oldreadcolrs): a pixel
    // (1, 1, 1, n) repeats the previous pixel n << shift times; consecutive repeat pixels add 8 to shift.
    static bool readOldScanline(BufferedReader& in, std::vector<uint8_t>& line, uint32_t start, uint32_t length)
    {
        uint32_t shift = 0;
        uint32_t i = start;
        while (i < length)
        {
            std::array<std::byte, 4> px{};
            if (!in.read(px))
            {
                return false;
            }
            const auto b = [&](int k) { return std::to_integer<uint8_t>(px[static_cast<size_t>(k)]); };
            if (b(0) == 1 && b(1) == 1 && b(2) == 1)
            {
                if (i == 0 || shift > 24)
                {
                    return false; // nothing to repeat, or a count that cannot fit any scanline
                }
                const uint64_t count = static_cast<uint64_t>(b(3)) << shift;
                if (count > length - i)
                {
                    return false;
                }
                for (uint64_t k = 0; k < count; ++k, ++i)
                {
                    std::memcpy(&line[static_cast<size_t>(i) * 4], &line[(static_cast<size_t>(i) - 1) * 4], 4);
                }
                shift += 8;
            }
            else
            {
                std::memcpy(&line[static_cast<size_t>(i) * 4], px.data(), 4);
                ++i;
                shift = 0;
            }
        }
        return true;
    }

    static bool readScanline(BufferedReader& in, std::vector<uint8_t>& line, uint32_t length)
    {
        if (length < kMinRleLength || length > kMaxRleLength)
        {
            return readOldScanline(in, line, 0, length);
        }
        std::array<std::byte, 4> head{};
        if (!in.read(head))
        {
            return false;
        }
        const auto h = [&](int k) { return std::to_integer<uint8_t>(head[static_cast<size_t>(k)]); };
        if (h(0) != 2 || h(1) != 2 || (h(2) & 0x80) != 0)
        {
            // Not a new RLE scanline: these 4 bytes are its first pixel.
            std::memcpy(line.data(), head.data(), 4);
            return readOldScanline(in, line, 1, length);
        }
        if ((static_cast<uint32_t>(h(2)) << 8 | h(3)) != length)
        {
            return false;
        }
        for (uint32_t component = 0; component < 4; ++component)
        {
            uint32_t j = 0;
            while (j < length)
            {
                const int code = in.get();
                if (code < 0)
                {
                    return false;
                }
                if (code > 128)
                {
                    const uint32_t run = static_cast<uint32_t>(code) - 128;
                    const int value = in.get();
                    if (value < 0 || run > length - j)
                    {
                        return false;
                    }
                    for (uint32_t k = 0; k < run; ++k, ++j)
                    {
                        line[static_cast<size_t>(j) * 4 + component] = static_cast<uint8_t>(value);
                    }
                }
                else
                {
                    // Literal bytes (a count of 0 is a no-op, as in Radiance's reader).
                    const auto count = static_cast<uint32_t>(code);
                    if (count > length - j)
                    {
                        return false;
                    }
                    for (uint32_t k = 0; k < count; ++k, ++j)
                    {
                        const int value = in.get();
                        if (value < 0)
                        {
                            return false;
                        }
                        line[static_cast<size_t>(j) * 4 + component] = static_cast<uint8_t>(value);
                    }
                }
            }
        }
        return true;
    }

    ImageInfo m_info;
    uint64_t m_dataOffset = 0;
    bool m_open = false;
    bool m_xyze = false;
    bool m_yMajor = true;
    bool m_xDecreasing = false;
    bool m_yDecreasing = true;
};

} // namespace

std::unique_ptr<Backend> createHdrBackend()
{
    return std::make_unique<HdrBackend>();
}

} // namespace wickit::pro

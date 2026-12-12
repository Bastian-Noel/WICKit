// X PixMap version 3 (XPM3): C source holding quoted strings — values, colors, pixel rows.
// Written from the XPM Manual (version 3.4); colors: None, #RGB .. #RRRRGGGGBBBB,
// grayN/greyN and a table of basic X11 names. An unknown color name fails the decode
// rather than show wrong colors (docs/PROGRESS.md lists the limitation).

#include "legacy/backends.h"

#include <wincodec.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <wil/result.h>

#include "wickit/core/buffered_reader.h"

namespace wickit::legacy
{

namespace
{

constexpr size_t kMaxColorLine = 4096;
constexpr uint32_t kMaxCharsPerPixel = 8;
constexpr uint32_t kMaxColors = 1u << 20;

struct Bgra
{
    uint8_t b, g, r, a;
};

// Basic X11 color names (values from X11 rgb.txt).
struct NamedColor
{
    std::string_view name;
    uint8_t r, g, b;
};
constexpr NamedColor kNamedColors[] = {
    {"black", 0, 0, 0},        {"white", 255, 255, 255}, {"red", 255, 0, 0},       {"green", 0, 255, 0},
    {"blue", 0, 0, 255},       {"yellow", 255, 255, 0},  {"cyan", 0, 255, 255},    {"magenta", 255, 0, 255},
    {"gray", 190, 190, 190},   {"grey", 190, 190, 190},  {"orange", 255, 165, 0},  {"navy", 0, 0, 128},
    {"brown", 165, 42, 42},    {"pink", 255, 192, 203},
};

std::string lower(std::string_view s)
{
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool hexValue(char c, uint32_t& v) noexcept
{
    if (c >= '0' && c <= '9')
    {
        v = static_cast<uint32_t>(c - '0');
    }
    else if (c >= 'a' && c <= 'f')
    {
        v = static_cast<uint32_t>(c - 'a' + 10);
    }
    else if (c >= 'A' && c <= 'F')
    {
        v = static_cast<uint32_t>(c - 'A' + 10);
    }
    else
    {
        return false;
    }
    return true;
}

// Parses a color specification; false for an unknown or malformed value.
bool parseColor(std::string_view spec, Bgra& color)
{
    const std::string name = lower(spec);
    if (name == "none")
    {
        color = Bgra{0, 0, 0, 0};
        return true;
    }
    if (!name.empty() && name[0] == '#')
    {
        const std::string_view hex = std::string_view(name).substr(1);
        if (hex.empty() || hex.size() % 3 != 0 || hex.size() > 12)
        {
            return false;
        }
        const size_t digits = hex.size() / 3;
        std::array<uint8_t, 3> rgb{};
        for (size_t c = 0; c < 3; ++c)
        {
            uint32_t v = 0;
            for (size_t i = 0; i < digits; ++i)
            {
                uint32_t d = 0;
                if (!hexValue(hex[c * digits + i], d))
                {
                    return false;
                }
                v = v << 4 | d;
            }
            const uint32_t maxv = (1u << (4 * digits)) - 1;
            rgb[c] = static_cast<uint8_t>((v * 255u + maxv / 2) / maxv);
        }
        color = Bgra{rgb[2], rgb[1], rgb[0], 255};
        return true;
    }
    for (const std::string_view prefix : {"gray", "grey"})
    {
        if (name.size() > prefix.size() && name.size() <= prefix.size() + 3 && name.starts_with(prefix))
        {
            uint32_t n = 0;
            for (const char c : std::string_view(name).substr(prefix.size()))
            {
                if (c < '0' || c > '9')
                {
                    return false;
                }
                n = n * 10 + static_cast<uint32_t>(c - '0');
            }
            if (n > 100)
            {
                return false;
            }
            const auto v = static_cast<uint8_t>((n * 255u + 50u) / 100u);
            color = Bgra{v, v, v, 255};
            return true;
        }
    }
    for (const auto& named : kNamedColors)
    {
        if (name == named.name)
        {
            color = Bgra{named.b, named.g, named.r, 255};
            return true;
        }
    }
    return false;
}

// Reads the next C string literal, skipping comments and everything outside quotes.
// Returns false at end of stream or when the string is longer than maxLength.
bool nextString(BufferedReader& r, size_t maxLength, std::string& out)
{
    out.clear();
    for (;;)
    {
        const int c = r.get();
        if (c < 0)
        {
            return false;
        }
        if (c == '/' && r.peek() == '*')
        {
            r.get();
            int prev = 0;
            int d;
            while ((d = r.get()) >= 0 && !(prev == '*' && d == '/'))
            {
                prev = d;
            }
            continue;
        }
        if (c == '"')
        {
            break;
        }
    }
    for (;;)
    {
        int c = r.get();
        if (c < 0)
        {
            return false;
        }
        if (c == '"')
        {
            return true;
        }
        if (c == '\\')
        {
            c = r.get();
            if (c < 0)
            {
                return false;
            }
        }
        if (out.size() >= maxLength)
        {
            return false;
        }
        out.push_back(static_cast<char>(c));
    }
}

std::vector<std::string_view> splitWords(std::string_view s)
{
    std::vector<std::string_view> words;
    size_t i = 0;
    while (i < s.size())
    {
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i])))
        {
            ++i;
        }
        const size_t start = i;
        while (i < s.size() && !std::isspace(static_cast<unsigned char>(s[i])))
        {
            ++i;
        }
        if (i > start)
        {
            words.push_back(s.substr(start, i - start));
        }
    }
    return words;
}

bool parseUint(std::string_view s, uint32_t maxValue, uint32_t& v) noexcept
{
    if (s.empty())
    {
        return false;
    }
    uint64_t n = 0;
    for (const char c : s)
    {
        if (c < '0' || c > '9')
        {
            return false;
        }
        n = n * 10 + static_cast<uint64_t>(c - '0');
        if (n > maxValue)
        {
            return false;
        }
    }
    v = static_cast<uint32_t>(n);
    return true;
}

class XpmBackend final : public Backend
{
  public:
    HRESULT open(StreamReader& stream) noexcept override
    try
    {
        RETURN_IF_FAILED(stream.seek(0));
        BufferedReader r(stream);

        // "/* XPM */" must open the file (leading whitespace tolerated).
        while (r.peek() == ' ' || r.peek() == '\t' || r.peek() == '\r' || r.peek() == '\n')
        {
            r.get();
        }
        for (const char expected : std::string_view("/* XPM */"))
        {
            RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, r.get() != expected);
        }

        std::string text;
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !nextString(r, 256, text));
        const auto values = splitWords(text);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, values.size() < 4);
        uint32_t colorCount = 0;
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !parseUint(values[0], UINT32_MAX, m_width) ||
                                                 !parseUint(values[1], UINT32_MAX, m_height) ||
                                                 !parseUint(values[2], kMaxColors, colorCount) ||
                                                 !parseUint(values[3], kMaxCharsPerPixel, m_cpp));
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, m_width == 0 || m_height == 0 || colorCount == 0 || m_cpp == 0);

        uint32_t stride = 0;
        size_t bytes = 0;
        RETURN_IF_FAILED(checkedImageSize(m_width, m_height, PixelFormat::Bgra8, kDefaultMaxPixels, stride, bytes));
        // Each pixel takes cpp characters, each color at least cpp + 3 ("x c y"): refuse before allocating.
        const uint64_t minBytes = static_cast<uint64_t>(m_width) * m_height * m_cpp + uint64_t{colorCount} * (m_cpp + 3);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, stream.size() < minBytes);

        m_colors.clear();
        m_colors.reserve(colorCount);
        bool hasAlpha = false;
        for (uint32_t i = 0; i < colorCount; ++i)
        {
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !nextString(r, kMaxColorLine, text) || text.size() < m_cpp);
            Bgra color{};
            RETURN_IF_FAILED(parseColorLine(std::string_view(text).substr(m_cpp), color));
            hasAlpha = hasAlpha || color.a != 255;
            m_colors.emplace(text.substr(0, m_cpp), color);
        }
        RETURN_IF_FAILED(r.error());
        m_rasterOffset = r.position();

        m_info = ImageInfo{};
        m_info.width = m_width;
        m_info.height = m_height;
        m_info.nativeFormat = PixelFormat::Bgra8;
        m_info.hasAlpha = hasAlpha;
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
        RETURN_IF_FAILED(stream.seek(m_rasterOffset));
        BufferedReader r(stream);

        const size_t rowChars = static_cast<size_t>(m_width) * m_cpp;
        std::string row;
        std::string key(m_cpp, '\0');
        for (uint32_t y = 0; y < m_height; ++y)
        {
            RETURN_HR_IF(FAILED(r.error()) ? r.error() : WINCODEC_ERR_BADIMAGE,
                         !nextString(r, rowChars, row) || row.size() != rowChars);
            std::byte* dst = out.pixels.data() + static_cast<size_t>(y) * out.stride;
            for (uint32_t x = 0; x < m_width; ++x)
            {
                key.assign(row, static_cast<size_t>(x) * m_cpp, m_cpp);
                const auto it = m_colors.find(key);
                RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, it == m_colors.end());
                const Bgra& c = it->second;
                dst[x * 4 + 0] = static_cast<std::byte>(c.b);
                dst[x * 4 + 1] = static_cast<std::byte>(c.g);
                dst[x * 4 + 2] = static_cast<std::byte>(c.r);
                dst[x * 4 + 3] = static_cast<std::byte>(c.a);
            }
        }
        return S_OK;
    }
    CATCH_RETURN()

  private:
    // "<key> <value> [<key> <value>...]" with keys c (color), g, g4 (gray), m (mono), s (symbol).
    // Values may contain spaces ("light gray"). The color key wins, then g, g4, m.
    static HRESULT parseColorLine(std::string_view line, Bgra& color)
    {
        const auto words = splitWords(line);
        constexpr std::array<std::string_view, 5> keys{"c", "g", "g4", "m", "s"};
        std::array<std::string, 5> values{};
        int current = -1;
        for (const auto w : words)
        {
            const auto k = std::find(keys.begin(), keys.end(), w);
            if (k != keys.end())
            {
                current = static_cast<int>(k - keys.begin());
                values[static_cast<size_t>(current)].clear();
            }
            else if (current >= 0)
            {
                auto& v = values[static_cast<size_t>(current)];
                v += v.empty() ? "" : " ";
                v += w;
            }
            else
            {
                return WINCODEC_ERR_BADHEADER;
            }
        }
        for (const size_t k : {0u, 1u, 2u, 3u})
        {
            if (!values[k].empty())
            {
                // An unknown color name is reported, not replaced by a wrong color.
                RETURN_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, !parseColor(values[k], color));
                return S_OK;
            }
        }
        return WINCODEC_ERR_BADHEADER;
    }

    ImageInfo m_info;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    uint32_t m_cpp = 0;
    uint64_t m_rasterOffset = 0;
    std::unordered_map<std::string, Bgra> m_colors;
};

} // namespace

std::unique_ptr<Backend> createXpmBackend()
{
    return std::make_unique<XpmBackend>();
}

} // namespace wickit::legacy

// Parsers shared by the EPS and AI backends: DOS EPS header, DSC comments, EPSI preview, XMP
// thumbnail. Every function works on caller-bounded buffers and trusts no size it reads
// (CLAUDE.md §9); they are fuzzed directly (fuzz_vector_ps_parsers) and through the backends.

#include <windows.h>
#include <wincodec.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>

#include <wil/result_macros.h>

#include "wickit/core/byte_reader.h"
#include "vector/backends.h"

namespace wickit::vector::detail
{
namespace
{

constexpr uint32_t kDosEpsMagic = 0xC6D3D0C5; // bytes C5 D0 D3 C6, little-endian
// EPSI previews: generous but bounded (the preview is a thumbnail).
constexpr uint32_t kMaxEpsiSide = 4096;

bool isSpace(char c) noexcept
{
    return c == ' ' || c == '\t';
}

// Splits `text` into lines (\r, \n or \r\n); calls f(line, offsetOfNextLine) until it returns false.
template <typename F> void forEachLine(std::string_view text, F&& f)
{
    size_t pos = 0;
    while (pos < text.size())
    {
        size_t end = pos;
        while (end < text.size() && text[end] != '\r' && text[end] != '\n')
        {
            ++end;
        }
        size_t next = end;
        if (next < text.size() && text[next] == '\r')
        {
            ++next;
        }
        if (next < text.size() && text[next] == '\n' && (next == end || text[next - 1] == '\r'))
        {
            ++next;
        }
        if (next == end) // end of text without a line break
        {
            next = text.size();
        }
        if (!f(text.substr(pos, end - pos), next))
        {
            return;
        }
        pos = next;
    }
}

std::string_view trimLeft(std::string_view s) noexcept
{
    while (!s.empty() && isSpace(s.front()))
    {
        s.remove_prefix(1);
    }
    return s;
}

// Reads up to `count` numbers separated by blanks. False if fewer, or a token is not a number.
bool parseNumbers(std::string_view s, double* values, size_t count) noexcept
{
    for (size_t i = 0; i < count; ++i)
    {
        s = trimLeft(s);
        size_t end = 0;
        while (end < s.size() && !isSpace(s[end]))
        {
            ++end;
        }
        if (end == 0)
        {
            return false;
        }
        const std::string_view token = s.substr(0, end);
        double v = 0;
        const auto [ptr, ec] = std::from_chars(token.data(), token.data() + token.size(), v);
        if (ec != std::errc{} || ptr != token.data() + token.size() || !std::isfinite(v))
        {
            return false;
        }
        values[i] = v;
        s.remove_prefix(end);
    }
    return true;
}

bool parseBox(std::string_view s, BoundingBox& box) noexcept
{
    double v[4] = {};
    if (!parseNumbers(s, v, 4))
    {
        return false;
    }
    BoundingBox b{v[0], v[1], v[2], v[3]};
    // Sizes are in points: refuse empty, inverted and absurd boxes (1 km).
    constexpr double kLimit = 3'000'000.0;
    for (const double x : v)
    {
        if (std::fabs(x) > kLimit)
        {
            return false;
        }
    }
    if (!(b.width() > 0) || !(b.height() > 0))
    {
        return false;
    }
    box = b;
    return true;
}

bool startsWith(std::string_view s, std::string_view prefix) noexcept
{
    return s.substr(0, prefix.size()) == prefix;
}

bool containsCaseInsensitive(std::string_view hay, std::string_view needle) noexcept
{
    if (needle.empty() || hay.size() < needle.size())
    {
        return needle.empty();
    }
    for (size_t i = 0; i + needle.size() <= hay.size(); ++i)
    {
        size_t j = 0;
        while (j < needle.size() && std::tolower(static_cast<unsigned char>(hay[i + j])) ==
                                        std::tolower(static_cast<unsigned char>(needle[j])))
        {
            ++j;
        }
        if (j == needle.size())
        {
            return true;
        }
    }
    return false;
}

int hexValue(char c) noexcept
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f')
    {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F')
    {
        return c - 'A' + 10;
    }
    return -1;
}

int base64Value(char c) noexcept
{
    if (c >= 'A' && c <= 'Z')
    {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z')
    {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9')
    {
        return c - '0' + 52;
    }
    if (c == '+')
    {
        return 62;
    }
    if (c == '/')
    {
        return 63;
    }
    return -1;
}

// Base64 with XML noise: whitespace and the line-break character references XMP writers use.
bool decodeXmlBase64(std::string_view in, size_t maxBytes, std::vector<std::byte>& out)
{
    out.clear();
    uint32_t acc = 0;
    int bits = 0;
    size_t i = 0;
    bool padding = false;
    while (i < in.size())
    {
        const char c = in[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
        {
            ++i;
            continue;
        }
        if (c == '&')
        {
            for (const std::string_view ref : {"&#xA;", "&#xa;", "&#10;", "&#xD;", "&#xd;", "&#13;", "&#x9;", "&#9;"})
            {
                if (in.substr(i, ref.size()) == ref)
                {
                    i += ref.size();
                    goto next;
                }
            }
            return false;
        }
        if (c == '=')
        {
            padding = true;
            ++i;
            continue;
        }
        {
            const int v = base64Value(c);
            if (v < 0 || padding)
            {
                return false;
            }
            acc = (acc << 6) | static_cast<uint32_t>(v);
            bits += 6;
            if (bits >= 8)
            {
                bits -= 8;
                if (out.size() >= maxBytes)
                {
                    return false;
                }
                out.push_back(static_cast<std::byte>((acc >> bits) & 0xFF));
            }
            ++i;
        }
    next:;
    }
    return true;
}

} // namespace

HRESULT parseDosEpsHeader(std::span<const std::byte> head, uint64_t fileSize, DosEpsHeader& out) noexcept
{
    out = {};
    ByteReader r(head);
    const auto magic = r.u32le();
    RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, !magic || *magic != kDosEpsMagic);
    const auto psOffset = r.u32le();
    const auto psLength = r.u32le();
    const auto wmfOffset = r.u32le();
    const auto wmfLength = r.u32le();
    const auto tiffOffset = r.u32le();
    const auto tiffLength = r.u32le();
    RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !tiffLength || !r.skip(2)); // checksum (FFFF: none), not checked

    // A section is valid when it lies after the header and inside the file.
    const auto inside = [&](uint32_t offset, uint32_t length) {
        return length > 0 && offset >= kDosEpsHeaderSize && uint64_t{offset} + length <= fileSize;
    };
    RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !inside(*psOffset, *psLength));
    out.psOffset = *psOffset;
    out.psLength = *psLength;
    if (inside(*wmfOffset, *wmfLength))
    {
        out.wmfOffset = *wmfOffset;
        out.wmfLength = *wmfLength;
    }
    if (inside(*tiffOffset, *tiffLength))
    {
        out.tiffOffset = *tiffOffset;
        out.tiffLength = *tiffLength;
    }
    return S_OK;
}

HRESULT parsePsHeader(std::string_view text, PsHeader& out) noexcept
try
{
    out = {};
    if (!text.empty() && text.front() == '\x04') // ^D sent to printers before a job
    {
        text.remove_prefix(1);
    }
    RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, !startsWith(text, "%!PS-Adobe-"));

    BoundingBox box{};
    BoundingBox hires{};
    bool hasBox = false;
    bool hasHires = false;
    bool first = true;
    bool inHeader = true;
    const size_t base = 0;
    forEachLine(text, [&](std::string_view line, size_t next) {
        if (first)
        {
            first = false;
            out.eps = line.find(" EPSF-") != std::string_view::npos;
            return true;
        }
        // The header ends at %%EndComments or at the first line that is not a comment.
        if (line.empty() || line.front() != '%')
        {
            return false;
        }
        if (inHeader)
        {
            if (startsWith(line, "%%EndComments"))
            {
                inHeader = false;
            }
            else if (startsWith(line, "%%BoundingBox:"))
            {
                const std::string_view v = trimLeft(line.substr(14));
                if (startsWith(v, "(atend)"))
                {
                    out.boundingBoxAtEnd = !hasBox;
                }
                else if (!hasBox && parseBox(v, box))
                {
                    hasBox = true;
                    out.boundingBoxAtEnd = false;
                }
            }
            else if (startsWith(line, "%%HiResBoundingBox:"))
            {
                hasHires = hasHires || parseBox(line.substr(19), hires);
            }
            else if (startsWith(line, "%%Creator:"))
            {
                out.illustrator = out.illustrator || containsCaseInsensitive(line.substr(10), "Adobe Illustrator");
            }
            else if (!startsWith(line, "%%") && !startsWith(line, "%!") && !startsWith(line, "%ADO") &&
                     !startsWith(line, "%AI"))
            {
                inHeader = false; // a plain comment ends the header (DSC 3.0)
            }
        }
        if (!out.hasPreview && startsWith(line, "%%BeginPreview:"))
        {
            double v[4] = {};
            if (parseNumbers(line.substr(15), v, 4) && v[0] >= 1 && v[1] >= 1 && v[0] <= kMaxEpsiSide &&
                v[1] <= kMaxEpsiSide && (v[2] == 1 || v[2] == 2 || v[2] == 4 || v[2] == 8) && v[3] >= 0 &&
                v[3] <= 1e7 && v[0] == std::floor(v[0]) && v[1] == std::floor(v[1]))
            {
                out.hasPreview = true;
                out.previewWidth = static_cast<uint32_t>(v[0]);
                out.previewHeight = static_cast<uint32_t>(v[1]);
                out.previewDepth = static_cast<uint32_t>(v[2]);
                out.previewLines = static_cast<uint32_t>(v[3]);
                out.previewData = base + next;
            }
            return false; // the preview section follows the header: nothing after it is needed
        }
        return true;
    });

    if (hasBox)
    {
        out.hasBoundingBox = true;
        out.box = box;
        // HiResBoundingBox is the exact box; accept it only if it agrees with the integer one.
        if (hasHires && std::fabs(hires.llx - box.llx) <= 1.5 && std::fabs(hires.lly - box.lly) <= 1.5 &&
            std::fabs(hires.urx - box.urx) <= 1.5 && std::fabs(hires.ury - box.ury) <= 1.5)
        {
            out.box = hires;
        }
    }
    else if (hasHires && !out.boundingBoxAtEnd)
    {
        out.hasBoundingBox = true;
        out.box = hires;
    }
    return S_OK;
}
CATCH_RETURN()

bool parseTrailerBoundingBox(std::string_view trailer, BoundingBox& box) noexcept
try
{
    bool found = false;
    forEachLine(trailer, [&](std::string_view line, size_t) {
        BoundingBox b{};
        if (startsWith(line, "%%BoundingBox:") && parseBox(line.substr(14), b))
        {
            box = b;
            found = true;
        }
        return true;
    });
    return found;
}
catch (...)
{
    return false;
}

HRESULT decodeEpsiPreview(std::string_view text, const PsHeader& header, ImageBuffer& out) noexcept
try
{
    RETURN_HR_IF(WINCODEC_ERR_CODECNOTHUMBNAIL, !header.hasPreview || header.previewData > text.size());
    const uint32_t w = header.previewWidth;
    const uint32_t h = header.previewHeight;
    const uint32_t depth = header.previewDepth;
    const size_t rowBytes = (static_cast<size_t>(w) * depth + 7) / 8;
    const size_t needed = rowBytes * h;
    std::vector<uint8_t> bits;
    bits.reserve(needed);
    std::string_view data = text.substr(header.previewData);
    bool ended = false;
    forEachLine(data, [&](std::string_view line, size_t) {
        if (startsWith(line, "%%EndPreview"))
        {
            ended = true;
            return false;
        }
        if (line.empty() || line.front() != '%')
        {
            return false; // not a preview line: the section is broken
        }
        line.remove_prefix(1);
        int high = -1;
        for (const char c : line)
        {
            if (isSpace(c))
            {
                continue;
            }
            const int v = hexValue(c);
            if (v < 0)
            {
                return false;
            }
            if (high < 0)
            {
                high = v;
            }
            else
            {
                if (bits.size() < needed)
                {
                    bits.push_back(static_cast<uint8_t>(high << 4 | v));
                }
                high = -1;
            }
        }
        return true;
    });
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, bits.size() < needed || !ended);

    RETURN_IF_FAILED(out.allocate(w, h, PixelFormat::Bgra8));
    const uint32_t maxValue = (1u << depth) - 1;
    for (uint32_t y = 0; y < h; ++y)
    {
        const uint8_t* row = bits.data() + rowBytes * y;
        auto* dst = reinterpret_cast<uint8_t*>(out.pixels.data()) + static_cast<size_t>(out.stride) * y;
        for (uint32_t x = 0; x < w; ++x)
        {
            const size_t bit = static_cast<size_t>(x) * depth;
            const uint32_t v = (row[bit / 8] >> (8 - depth - bit % 8)) & maxValue;
            // EPSF 3.0: 0 is white and the maximum value is black.
            const auto gray = static_cast<uint8_t>(255 - v * 255 / maxValue);
            dst[4 * x + 0] = gray;
            dst[4 * x + 1] = gray;
            dst[4 * x + 2] = gray;
            dst[4 * x + 3] = 255;
        }
    }
    return S_OK;
}
CATCH_RETURN()

bool findXmpThumbnail(std::string_view text, size_t maxBytes, std::vector<std::byte>& jpeg) noexcept
try
{
    jpeg.clear();
    for (const std::string_view prefix : {"xmpGImg:image", "xapGImg:image"})
    {
        size_t pos = 0;
        while ((pos = text.find(prefix, pos)) != std::string_view::npos)
        {
            const size_t after = pos + prefix.size();
            std::string_view value;
            if (pos > 0 && text[pos - 1] == '<' && after < text.size() && text[after] == '>')
            {
                // Element form: <xmpGImg:image>DATA</xmpGImg:image>
                const size_t end = text.find('<', after + 1);
                if (end == std::string_view::npos)
                {
                    return false;
                }
                value = text.substr(after + 1, end - after - 1);
            }
            else if (after + 1 < text.size() && text[after] == '=' && (text[after + 1] == '"' || text[after + 1] == '\''))
            {
                // Attribute form: xmpGImg:image="DATA"
                const char quote = text[after + 1];
                const size_t end = text.find(quote, after + 2);
                if (end == std::string_view::npos)
                {
                    return false;
                }
                value = text.substr(after + 2, end - after - 2);
            }
            pos = after;
            // Base64 is 4/3 of the data, plus line breaks: bound the work before decoding.
            if (value.empty() || value.size() > maxBytes * 2 + 1024)
            {
                continue;
            }
            if (decodeXmlBase64(value, maxBytes, jpeg) && jpeg.size() > 4 && jpeg[0] == std::byte{0xFF} &&
                jpeg[1] == std::byte{0xD8})
            {
                return true;
            }
            jpeg.clear();
        }
    }
    return false;
}
catch (...)
{
    jpeg.clear();
    return false;
}

bool mentionsIllustrator(std::string_view text) noexcept
{
    return text.find("Adobe Illustrator") != std::string_view::npos ||
           text.find("/AIMetaData") != std::string_view::npos || text.find("AIPrivateData") != std::string_view::npos;
}

HRESULT pointsToPixels(double w, double h, uint32_t maxLongSide, uint32_t& width, uint32_t& height) noexcept
{
    RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !std::isfinite(w) || !std::isfinite(h) || !(w > 0) || !(h > 0) ||
                                             maxLongSide == 0);
    double pw = w * 96.0 / 72.0;
    double ph = h * 96.0 / 72.0;
    const double longSide = std::max(pw, ph);
    if (longSide > maxLongSide)
    {
        const double scale = maxLongSide / longSide;
        pw *= scale;
        ph *= scale;
    }
    // Round to nearest (a 72 pt box is 96 px), at least 1, at most maxLongSide.
    const auto clamp = [&](double v) {
        return static_cast<uint32_t>(std::clamp(std::floor(v + 0.5), 1.0, static_cast<double>(maxLongSide)));
    };
    width = clamp(pw);
    height = clamp(ph);
    return S_OK;
}

} // namespace wickit::vector::detail

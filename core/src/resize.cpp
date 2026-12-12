#include "wickit/core/resize.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <vector>

#include <wil/result.h>

namespace wickit
{

namespace
{

float halfToFloat(uint16_t h) noexcept
{
    const uint32_t sign = static_cast<uint32_t>(h & 0x8000u) << 16;
    const uint32_t exponent = (h >> 10) & 0x1fu;
    const uint32_t mantissa = h & 0x3ffu;
    if (exponent == 0)
    {
        const float v = std::ldexp(static_cast<float>(mantissa), -24); // zero or subnormal
        return sign != 0 ? -v : v;
    }
    if (exponent == 31)
    {
        return std::bit_cast<float>(sign | 0x7f800000u | (mantissa << 13)); // infinity or NaN
    }
    return std::bit_cast<float>(sign | ((exponent + 112) << 23) | (mantissa << 13));
}

uint16_t floatToHalf(float f) noexcept
{
    const uint32_t x = std::bit_cast<uint32_t>(f);
    const auto sign = static_cast<uint16_t>((x >> 16) & 0x8000u);
    const uint32_t ax = x & 0x7fffffffu;
    if (ax >= 0x7f800000u)
    {
        return static_cast<uint16_t>(sign | 0x7c00u | (ax > 0x7f800000u ? 0x200u : 0u)); // infinity or NaN
    }
    if (ax >= 0x477ff000u)
    {
        return static_cast<uint16_t>(sign | 0x7c00u); // rounds above 65504: infinity
    }
    if (ax < 0x38800000u)
    {
        // Below the smallest normal half (2^-14): subnormal, in units of 2^-24.
        const auto m = static_cast<uint32_t>(std::lrint(std::bit_cast<float>(ax) * 16777216.0f));
        return static_cast<uint16_t>(sign | m);
    }
    const uint32_t mantissa = ax & 0x7fffffu;
    uint32_t h = (((ax >> 23) - 112) << 10) | (mantissa >> 13);
    const uint32_t rest = mantissa & 0x1fffu;
    if (rest > 0x1000u || (rest == 0x1000u && (h & 1u) != 0))
    {
        ++h; // round to nearest even (a carry into the exponent is still correct)
    }
    return static_cast<uint16_t>(sign | h);
}

// Reads pixel x of a row as 4 floats (channel order of the format; alpha is always the 4th).
// Alpha is normalized to [0, 1] for the integer formats; colors stay in their own scale.
void loadRow(const std::byte* row, uint32_t width, PixelFormat format, float* out) noexcept
{
    switch (format)
    {
    case PixelFormat::Bgra8:
        for (uint32_t i = 0; i < width * 4; ++i)
        {
            out[i] = static_cast<float>(std::to_integer<uint8_t>(row[i]));
        }
        for (uint32_t x = 0; x < width; ++x)
        {
            out[x * 4 + 3] *= 1.0f / 255.0f;
        }
        break;
    case PixelFormat::Rgba16:
        for (uint32_t i = 0; i < width * 4; ++i)
        {
            uint16_t v = 0;
            std::memcpy(&v, row + static_cast<size_t>(i) * 2, 2);
            out[i] = static_cast<float>(v);
        }
        for (uint32_t x = 0; x < width; ++x)
        {
            out[x * 4 + 3] *= 1.0f / 65535.0f;
        }
        break;
    case PixelFormat::RgbaHalf:
        for (uint32_t i = 0; i < width * 4; ++i)
        {
            uint16_t v = 0;
            std::memcpy(&v, row + static_cast<size_t>(i) * 2, 2);
            out[i] = halfToFloat(v);
        }
        break;
    case PixelFormat::RgbaFloat:
    default:
        std::memcpy(out, row, static_cast<size_t>(width) * 16);
        break;
    }
}

void storeRow(const float* in, uint32_t width, PixelFormat format, std::byte* row) noexcept
{
    switch (format)
    {
    case PixelFormat::Bgra8:
        for (uint32_t x = 0; x < width; ++x)
        {
            for (int c = 0; c < 4; ++c)
            {
                const float scale = c == 3 ? 255.0f : 1.0f;
                const float v = std::clamp(in[x * 4 + c] * scale + 0.5f, 0.0f, 255.0f);
                row[x * 4 + c] = static_cast<std::byte>(static_cast<uint8_t>(v));
            }
        }
        break;
    case PixelFormat::Rgba16:
        for (uint32_t x = 0; x < width; ++x)
        {
            for (int c = 0; c < 4; ++c)
            {
                const float scale = c == 3 ? 65535.0f : 1.0f;
                const auto v = static_cast<uint16_t>(std::clamp(in[x * 4 + c] * scale + 0.5f, 0.0f, 65535.0f));
                std::memcpy(row + (static_cast<size_t>(x) * 4 + c) * 2, &v, 2);
            }
        }
        break;
    case PixelFormat::RgbaHalf:
        for (uint32_t i = 0; i < width * 4; ++i)
        {
            const uint16_t v = floatToHalf(in[i]);
            std::memcpy(row + static_cast<size_t>(i) * 2, &v, 2);
        }
        break;
    case PixelFormat::RgbaFloat:
    default:
        std::memcpy(row, in, static_cast<size_t>(width) * 16);
        break;
    }
}

// Area coverage of one output sample over the source samples [first, first + weights.size()).
struct Span
{
    uint32_t first = 0;
    std::vector<float> weights; // sum to 1
};

std::vector<Span> spans(uint32_t srcSize, uint32_t dstSize)
{
    std::vector<Span> result(dstSize);
    const double scale = static_cast<double>(srcSize) / dstSize;
    for (uint32_t i = 0; i < dstSize; ++i)
    {
        const double start = i * scale;
        const double end = std::min<double>((i + 1) * scale, srcSize);
        const auto first = static_cast<uint32_t>(start);
        const auto last = std::min<uint32_t>(static_cast<uint32_t>(std::ceil(end)), srcSize); // exclusive
        Span& s = result[i];
        s.first = first;
        double total = 0;
        for (uint32_t j = first; j < std::max(last, first + 1); ++j)
        {
            const double w = std::min<double>(j + 1, end) - std::max<double>(j, start);
            s.weights.push_back(static_cast<float>(std::max(w, 0.0)));
            total += std::max(w, 0.0);
        }
        for (float& w : s.weights)
        {
            w = total > 0 ? static_cast<float>(w / total) : 1.0f / static_cast<float>(s.weights.size());
        }
    }
    return result;
}

// Alpha used to weight the colors: [0, 1], NaN and negative values count as transparent.
float alphaWeight(float a) noexcept
{
    return a > 0.0f ? a : 0.0f;
}

} // namespace

HRESULT downscale(const ImageBuffer& src, uint32_t width, uint32_t height, ImageBuffer& out) noexcept
try
{
    RETURN_HR_IF(E_UNEXPECTED, src.pixels.empty() || src.width == 0 || src.height == 0);
    RETURN_HR_IF(E_INVALIDARG, width == 0 || height == 0 || width > src.width || height > src.height);
    RETURN_IF_FAILED(out.allocate(width, height, src.format, UINT64_MAX));
    if (width == src.width && height == src.height)
    {
        for (uint32_t y = 0; y < height; ++y)
        {
            std::memcpy(out.pixels.data() + static_cast<size_t>(y) * out.stride,
                        src.pixels.data() + static_cast<size_t>(y) * src.stride,
                        static_cast<size_t>(width) * bytesPerPixel(src.format));
        }
        return S_OK;
    }

    const std::vector<Span> columns = spans(src.width, width);
    const std::vector<Span> rows = spans(src.height, height);
    std::vector<float> line(static_cast<size_t>(src.width) * 4);
    std::vector<float> narrow(static_cast<size_t>(width) * 4); // one source row, scaled horizontally, premultiplied
    std::vector<float> accum(static_cast<size_t>(width) * 4);

    for (uint32_t oy = 0; oy < height; ++oy)
    {
        std::fill(accum.begin(), accum.end(), 0.0f);
        const Span& rs = rows[oy];
        for (size_t k = 0; k < rs.weights.size(); ++k)
        {
            const uint32_t sy = rs.first + static_cast<uint32_t>(k);
            loadRow(src.pixels.data() + static_cast<size_t>(sy) * src.stride, src.width, src.format, line.data());
            for (uint32_t ox = 0; ox < width; ++ox)
            {
                const Span& cs = columns[ox];
                float c0 = 0, c1 = 0, c2 = 0, a = 0;
                for (size_t j = 0; j < cs.weights.size(); ++j)
                {
                    const float* p = line.data() + static_cast<size_t>(cs.first + j) * 4;
                    const float w = cs.weights[j];
                    const float wa = w * alphaWeight(p[3]);
                    c0 += wa * p[0];
                    c1 += wa * p[1];
                    c2 += wa * p[2];
                    a += wa;
                }
                const float wy = rs.weights[k];
                float* acc = accum.data() + static_cast<size_t>(ox) * 4;
                acc[0] += wy * c0;
                acc[1] += wy * c1;
                acc[2] += wy * c2;
                acc[3] += wy * a;
            }
        }
        for (uint32_t ox = 0; ox < width; ++ox)
        {
            const float* acc = accum.data() + static_cast<size_t>(ox) * 4;
            float* d = narrow.data() + static_cast<size_t>(ox) * 4;
            const float a = acc[3];
            const float inv = a > 0.0f ? 1.0f / a : 0.0f;
            d[0] = acc[0] * inv;
            d[1] = acc[1] * inv;
            d[2] = acc[2] * inv;
            d[3] = a;
        }
        storeRow(narrow.data(), width, src.format, out.pixels.data() + static_cast<size_t>(oy) * out.stride);
    }
    return S_OK;
}
CATCH_RETURN()

HRESULT convertFromBgra8(const ImageBuffer& src, PixelFormat format, ImageBuffer& out) noexcept
try
{
    RETURN_HR_IF(E_INVALIDARG, src.format != PixelFormat::Bgra8 || src.pixels.empty());
    if (format == PixelFormat::Bgra8)
    {
        out = src;
        return S_OK;
    }
    ImageBuffer result;
    RETURN_IF_FAILED(result.allocate(src.width, src.height, format));
    float linear[256];
    for (int i = 0; i < 256; ++i)
    {
        const float c = static_cast<float>(i) / 255.0f;
        linear[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    }
    std::vector<float> row(static_cast<size_t>(src.width) * 4);
    for (uint32_t y = 0; y < src.height; ++y)
    {
        const auto* s = reinterpret_cast<const uint8_t*>(src.pixels.data()) + static_cast<size_t>(y) * src.stride;
        std::byte* d = result.pixels.data() + static_cast<size_t>(y) * result.stride;
        if (format == PixelFormat::Rgba16)
        {
            for (uint32_t x = 0; x < src.width; ++x)
            {
                const uint16_t v[4] = {static_cast<uint16_t>(s[x * 4 + 2] * 257u), static_cast<uint16_t>(s[x * 4 + 1] * 257u),
                                       static_cast<uint16_t>(s[x * 4 + 0] * 257u), static_cast<uint16_t>(s[x * 4 + 3] * 257u)};
                std::memcpy(d + static_cast<size_t>(x) * 8, v, 8);
            }
            continue;
        }
        for (uint32_t x = 0; x < src.width; ++x)
        {
            row[x * 4 + 0] = linear[s[x * 4 + 2]];
            row[x * 4 + 1] = linear[s[x * 4 + 1]];
            row[x * 4 + 2] = linear[s[x * 4 + 0]];
            row[x * 4 + 3] = static_cast<float>(s[x * 4 + 3]) / 255.0f;
        }
        storeRow(row.data(), src.width, format, d);
    }
    out = std::move(result);
    return S_OK;
}
CATCH_RETURN()

bool isSupportedTransform(WICBitmapTransformOptions transform) noexcept
{
    const auto bits = static_cast<uint32_t>(transform);
    const uint32_t flips = bits & (WICBitmapTransformFlipHorizontal | WICBitmapTransformFlipVertical);
    const uint32_t rest = bits & ~(3u | WICBitmapTransformFlipHorizontal | WICBitmapTransformFlipVertical);
    return rest == 0 && flips != (WICBitmapTransformFlipHorizontal | WICBitmapTransformFlipVertical);
}

HRESULT cropAndTransform(const ImageBuffer& src, const Rect& rect, WICBitmapTransformOptions transform,
                         ImageBuffer& out) noexcept
try
{
    RETURN_HR_IF(E_UNEXPECTED, src.pixels.empty());
    RETURN_HR_IF(E_INVALIDARG, !isSupportedTransform(transform));
    RETURN_HR_IF(E_INVALIDARG, rect.width == 0 || rect.height == 0);
    RETURN_HR_IF(E_INVALIDARG, rect.x > src.width || rect.width > src.width - rect.x);
    RETURN_HR_IF(E_INVALIDARG, rect.y > src.height || rect.height > src.height - rect.y);

    const auto bits = static_cast<uint32_t>(transform);
    const uint32_t rotation = bits & 3u; // quarter turns, clockwise
    const bool flipH = (bits & WICBitmapTransformFlipHorizontal) != 0;
    const bool flipV = (bits & WICBitmapTransformFlipVertical) != 0;
    const uint32_t w = rect.width;
    const uint32_t h = rect.height;
    const bool swapped = (rotation & 1u) != 0;
    const uint32_t outW = swapped ? h : w;
    const uint32_t outH = swapped ? w : h;
    RETURN_IF_FAILED(out.allocate(outW, outH, src.format, UINT64_MAX));
    const size_t bpp = bytesPerPixel(src.format);

    for (uint32_t oy = 0; oy < outH; ++oy)
    {
        std::byte* dst = out.pixels.data() + static_cast<size_t>(oy) * out.stride;
        for (uint32_t ox = 0; ox < outW; ++ox)
        {
            // WIC flips the source first, then rotates (checked against IWICBitmapFlipRotator by core.wic).
            const uint32_t rx = ox;
            const uint32_t ry = oy;
            uint32_t sx = 0;
            uint32_t sy = 0;
            switch (rotation)
            {
            case 0:
                sx = rx;
                sy = ry;
                break;
            case 1: // 90 clockwise
                sx = ry;
                sy = h - 1 - rx;
                break;
            case 2:
                sx = w - 1 - rx;
                sy = h - 1 - ry;
                break;
            default: // 270 clockwise
                sx = w - 1 - ry;
                sy = rx;
                break;
            }
            if (flipH)
            {
                sx = w - 1 - sx;
            }
            if (flipV)
            {
                sy = h - 1 - sy;
            }
            std::memcpy(dst + ox * bpp,
                        src.pixels.data() + static_cast<size_t>(rect.y + sy) * src.stride + (rect.x + sx) * bpp, bpp);
        }
    }
    return S_OK;
}
CATCH_RETURN()

} // namespace wickit

// Test sample generator for the XCF decoder of img_layers (built with the tests only, never shipped).
//
// - XCF files written here from the XCF specification (GIMP devel-docs/xcf.txt): headers v0 to v21,
//   32- and 64-bit pointers, uncompressed / RLE / zlib tiles, layers with offsets, modes, opacity, masks,
//   groups (PROP_ITEM_PATH), every precision, RGB / grayscale / indexed, ICC parasite, resolution.
// - The expected pixels come from a reference compositor written for this generator, in double precision
//   with the exact sRGB transfer curve and conventional HSV / HSL / LCh color models (the decoder uses
//   float, tables and GIMP's closed forms): a check of the decoder, not a copy of it.
//
// <out>/manifest.json lists "cases" (files that must decode, expected pixels at the depth of the PNG
// wickitprobe writes) and "bad" (files that must fail cleanly, wickitprobe exit 2), as make_layers_samples.
//
// Usage: make_xcf_samples <out dir> <icc profile file>

#include <zlib.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using json = nlohmann::json;
using Bytes = std::vector<uint8_t>;

namespace
{

void check(bool ok, const char* what)
{
    if (!ok)
    {
        throw std::runtime_error(what);
    }
}

void writeFile(const fs::path& path, const Bytes& data)
{
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    check(f.good(), "write file");
}

Bytes readFile(const fs::path& path)
{
    std::ifstream f(path, std::ios::binary);
    check(f.good(), "read ICC profile");
    return Bytes(std::istreambuf_iterator<char>(f), {});
}

// ---------------------------------------------------------------------------------------------------
// Model

enum Type : uint32_t
{
    kRgb = 0,
    kRgba = 1,
    kGray = 2,
    kGraya = 3,
    kIndexed = 4,
    kIndexeda = 5,
};

uint32_t channelsOf(uint32_t type)
{
    return type == kRgb ? 3 : type == kRgba ? 4 : (type == kGray || type == kIndexed) ? 1 : 2;
}

bool hasAlpha(uint32_t type)
{
    return type == kRgba || type == kGraya || type == kIndexeda;
}

enum class Kind
{
    UInt,
    Half,
    Float,
    Double
};

struct Prec
{
    uint32_t bytes;
    Kind kind;
    bool linear;
};

Prec precOf(uint32_t precision)
{
    const bool linear = precision % 100 == 0;
    switch (precision / 100)
    {
    case 1:
        return {1, Kind::UInt, linear};
    case 2:
        return {2, Kind::UInt, linear};
    case 3:
        return {4, Kind::UInt, linear};
    case 5:
        return {2, Kind::Half, linear};
    case 6:
        return {4, Kind::Float, linear};
    default:
        return {8, Kind::Double, linear};
    }
}

struct Layer
{
    std::string name = "layer";
    uint32_t type = kRgba;
    uint32_t w = 0;
    uint32_t h = 0;
    int32_t x = 0;
    int32_t y = 0;
    uint32_t mode = 28;
    double opacity = 1.0;
    bool visible = true;
    std::optional<int32_t> blendSpace;
    std::optional<int32_t> compositeSpace;
    std::optional<int32_t> compositeMode;
    std::vector<double> px;   // w * h * channels; indexed: palette index and 0..255 alpha
    std::vector<double> mask; // w * h, empty: no mask
    std::optional<bool> applyMask;
    bool group = false;
    std::vector<Layer> children; // topmost first
    bool noLevel = false;        // level pointer 0: no pixel data
};

enum class Corrupt
{
    None,
    TilePointer,
    Rle,
    Zlib,
    Bpp,
    LevelSize,
};

struct Image
{
    uint32_t version = 12;
    uint32_t w = 0;
    uint32_t h = 0;
    uint32_t base = 0;
    uint32_t precision = 150;
    uint8_t compression = 1;
    std::vector<Layer> layers; // topmost first
    std::vector<uint8_t> palette;
    bool colormapLengthBug = false; // length word 3n instead of 3n + 4 (old GIMP versions)
    std::vector<std::pair<std::string, Bytes>> parasites;
    std::optional<std::pair<float, float>> dpi;
    bool userUnit = false;
    Corrupt corrupt = Corrupt::None;
};

// ---------------------------------------------------------------------------------------------------
// Sample encoding

uint16_t toHalf(float f)
{
    if (f == 0.0f)
    {
        return std::signbit(f) ? 0x8000 : 0;
    }
    if (std::isnan(f))
    {
        return 0x7E00;
    }
    const uint32_t bits = std::bit_cast<uint32_t>(f);
    const uint32_t sign = (bits >> 16) & 0x8000u;
    const int exponent = static_cast<int>((bits >> 23) & 0xFF) - 127 + 15;
    check(exponent > 0 && exponent < 31, "half range (test values are normal numbers)");
    uint32_t mantissa = bits & 0x7FFFFFu;
    uint32_t value = (static_cast<uint32_t>(exponent) << 10) | (mantissa >> 13);
    const uint32_t rest = mantissa & 0x1FFFu;
    if (rest > 0x1000u || (rest == 0x1000u && (value & 1u)))
    {
        ++value;
    }
    return static_cast<uint16_t>(sign | value);
}

float fromHalf(uint16_t h)
{
    const uint32_t sign = (h & 0x8000u) << 16;
    const uint32_t exponent = (h >> 10) & 0x1F;
    const uint32_t mantissa = h & 0x3FF;
    if (exponent == 0)
    {
        return std::ldexp(static_cast<float>(mantissa), -24) * (sign ? -1.0f : 1.0f);
    }
    if (exponent == 31)
    {
        return std::bit_cast<float>(sign | 0x7F800000u | (mantissa << 13));
    }
    return std::bit_cast<float>(sign | ((exponent + 112) << 23) | (mantissa << 13));
}

void putBe(Bytes& out, uint64_t v, uint32_t bytes)
{
    for (uint32_t i = bytes; i-- > 0;)
    {
        out.push_back(static_cast<uint8_t>(v >> (8 * i)));
    }
}

void putSample(Bytes& out, const Prec& p, double v)
{
    switch (p.kind)
    {
    case Kind::UInt: {
        const double max = p.bytes == 1 ? 255.0 : p.bytes == 2 ? 65535.0 : 4294967295.0;
        putBe(out, static_cast<uint64_t>(std::llround(std::clamp(v, 0.0, 1.0) * max)), p.bytes);
        break;
    }
    case Kind::Half:
        putBe(out, toHalf(static_cast<float>(v)), 2);
        break;
    case Kind::Float:
        putBe(out, std::bit_cast<uint32_t>(static_cast<float>(v)), 4);
        break;
    case Kind::Double:
        putBe(out, std::bit_cast<uint64_t>(v), 8);
        break;
    }
}

// The value the decoder sees once the sample is stored.
double stored(const Prec& p, double v)
{
    switch (p.kind)
    {
    case Kind::UInt: {
        const double max = p.bytes == 1 ? 255.0 : p.bytes == 2 ? 65535.0 : 4294967295.0;
        return static_cast<double>(std::llround(std::clamp(v, 0.0, 1.0) * max)) / max;
    }
    case Kind::Half:
        return fromHalf(toHalf(static_cast<float>(v)));
    case Kind::Float:
        return static_cast<float>(v);
    default:
        return v;
    }
}

// ---------------------------------------------------------------------------------------------------
// XCF writer

class Writer
{
  public:
    explicit Writer(uint32_t pointerSize) : m_ps(pointerSize)
    {
    }

    Bytes b;

    size_t pos() const
    {
        return b.size();
    }
    void u8(uint8_t v)
    {
        b.push_back(v);
    }
    void u32(uint32_t v)
    {
        putBe(b, v, 4);
    }
    void raw(const Bytes& d)
    {
        b.insert(b.end(), d.begin(), d.end());
    }
    void str(const std::string& s)
    {
        u32(static_cast<uint32_t>(s.size() + 1));
        b.insert(b.end(), s.begin(), s.end());
        u8(0);
    }
    size_t pointerSlot()
    {
        const size_t at = pos();
        putBe(b, 0, m_ps);
        return at;
    }
    void patch(size_t at, uint64_t v)
    {
        for (uint32_t i = 0; i < m_ps; ++i)
        {
            b[at + i] = static_cast<uint8_t>(v >> (8 * (m_ps - 1 - i)));
        }
    }
    void prop(uint32_t type, const Bytes& payload, std::optional<uint32_t> length = std::nullopt)
    {
        u32(type);
        u32(length.value_or(static_cast<uint32_t>(payload.size())));
        raw(payload);
    }

  private:
    uint32_t m_ps;
};

Bytes be32(uint32_t v)
{
    Bytes out;
    putBe(out, v, 4);
    return out;
}

Bytes beFloat(float f)
{
    return be32(std::bit_cast<uint32_t>(f));
}

Bytes rleEncode(const Bytes& tile, uint32_t bpp)
{
    Bytes out;
    const size_t pixels = tile.size() / bpp;
    for (uint32_t b = 0; b < bpp; ++b)
    {
        Bytes s(pixels);
        for (size_t i = 0; i < pixels; ++i)
        {
            s[i] = tile[i * bpp + b];
        }
        size_t i = 0;
        while (i < pixels)
        {
            size_t run = 1;
            while (i + run < pixels && s[i + run] == s[i])
            {
                ++run;
            }
            if (run >= 3)
            {
                if (run <= 127)
                {
                    out.push_back(static_cast<uint8_t>(run - 1));
                }
                else
                {
                    out.push_back(127);
                    putBe(out, run, 2);
                }
                out.push_back(s[i]);
                i += run;
                continue;
            }
            size_t end = i;
            while (end < pixels)
            {
                if (end + 2 < pixels && s[end] == s[end + 1] && s[end] == s[end + 2])
                {
                    break;
                }
                ++end;
            }
            const size_t length = end - i;
            if (length <= 127)
            {
                out.push_back(static_cast<uint8_t>(256 - length));
            }
            else
            {
                out.push_back(128);
                putBe(out, length, 2);
            }
            out.insert(out.end(), s.begin() + static_cast<ptrdiff_t>(i), s.begin() + static_cast<ptrdiff_t>(end));
            i = end;
        }
    }
    return out;
}

Bytes zlibEncode(const Bytes& data)
{
    uLongf size = compressBound(static_cast<uLong>(data.size()));
    Bytes out(size);
    check(compress2(out.data(), &size, data.data(), static_cast<uLong>(data.size()), 6) == Z_OK, "compress2");
    out.resize(size);
    return out;
}

class XcfBuilder
{
  public:
    explicit XcfBuilder(const Image& image)
        : m_image(image), m_prec(precOf(image.precision)), m_w(image.version >= 11 ? 8 : 4)
    {
    }

    Bytes build()
    {
        Writer& w = m_w;
        char tag[15];
        if (m_image.version == 0)
        {
            std::memcpy(tag, "gimp xcf file", 14);
        }
        else
        {
            std::snprintf(tag, sizeof(tag), "gimp xcf v%03u", m_image.version);
        }
        w.b.insert(w.b.end(), tag, tag + 13);
        w.u8(0);
        w.u32(m_image.w);
        w.u32(m_image.h);
        w.u32(m_image.base);
        if (m_image.version >= 4)
        {
            w.u32(m_image.precision);
        }

        w.prop(17, Bytes{m_image.compression});
        if (!m_image.palette.empty())
        {
            Bytes payload = be32(static_cast<uint32_t>(m_image.palette.size() / 3));
            payload.insert(payload.end(), m_image.palette.begin(), m_image.palette.end());
            w.prop(1, payload,
                   m_image.colormapLengthBug ? std::optional<uint32_t>(static_cast<uint32_t>(m_image.palette.size()))
                                             : std::nullopt);
        }
        if (m_image.dpi)
        {
            Bytes payload = beFloat(m_image.dpi->first);
            const Bytes y = beFloat(m_image.dpi->second);
            payload.insert(payload.end(), y.begin(), y.end());
            w.prop(19, payload);
        }
        if (m_image.userUnit)
        {
            // factor, digits, then 5 strings (3 from XCF 21); the length word is not trusted by readers.
            Writer u(4);
            u.raw(beFloat(2.54f));
            u.u32(2);
            const int strings = m_image.version < 21 ? 5 : 3;
            for (int i = 0; i < strings; ++i)
            {
                u.str(i == 0 ? "centimeter" : "cm");
            }
            w.prop(24, u.b, 0xFFFFu);
        }
        if (!m_image.parasites.empty())
        {
            Writer p(4);
            for (const auto& [name, data] : m_image.parasites)
            {
                p.str(name);
                p.u32(1); // persistent
                p.u32(static_cast<uint32_t>(data.size()));
                p.raw(data);
            }
            w.prop(21, p.b);
        }
        w.prop(0, {});

        std::vector<std::pair<const Layer*, std::vector<uint32_t>>> flat;
        flatten(m_image.layers, {}, flat);
        std::vector<size_t> slots;
        for (size_t i = 0; i < flat.size(); ++i)
        {
            slots.push_back(w.pointerSlot());
        }
        w.pointerSlot(); // end of layers
        w.pointerSlot(); // no channels
        for (size_t i = 0; i < flat.size(); ++i)
        {
            w.patch(slots[i], w.pos());
            writeLayer(*flat[i].first, flat[i].second);
        }
        if (m_tilePointerToCorrupt)
        {
            w.patch(*m_tilePointerToCorrupt, w.pos() + 1000);
        }
        return w.b;
    }

  private:
    static void flatten(const std::vector<Layer>& layers, const std::vector<uint32_t>& parent,
                        std::vector<std::pair<const Layer*, std::vector<uint32_t>>>& out)
    {
        for (uint32_t i = 0; i < layers.size(); ++i)
        {
            auto path = parent;
            path.push_back(i);
            out.emplace_back(&layers[i], path);
            if (layers[i].group)
            {
                flatten(layers[i].children, path, out);
            }
        }
    }

    void writeLayer(const Layer& l, const std::vector<uint32_t>& path)
    {
        Writer& w = m_w;
        w.u32(l.w);
        w.u32(l.h);
        w.u32(l.type);
        w.str(l.name);
        w.prop(6, be32(static_cast<uint32_t>(std::lround(l.opacity * 255.0))));
        if (m_image.version >= 12)
        {
            w.prop(33, beFloat(static_cast<float>(l.opacity)));
        }
        w.prop(7, be32(l.mode));
        w.prop(8, be32(l.visible ? 1 : 0));
        Bytes offsets = be32(static_cast<uint32_t>(l.x));
        const Bytes oy = be32(static_cast<uint32_t>(l.y));
        offsets.insert(offsets.end(), oy.begin(), oy.end());
        w.prop(15, offsets);
        if (l.applyMask)
        {
            w.prop(11, be32(*l.applyMask ? 1 : 0));
        }
        if (l.group)
        {
            w.prop(29, {});
        }
        if (path.size() >= 2)
        {
            Bytes p;
            for (const uint32_t i : path)
            {
                putBe(p, i, 4);
            }
            w.prop(30, p);
        }
        if (l.compositeMode)
        {
            w.prop(35, be32(static_cast<uint32_t>(*l.compositeMode)));
        }
        if (l.compositeSpace)
        {
            w.prop(36, be32(static_cast<uint32_t>(*l.compositeSpace)));
        }
        if (l.blendSpace)
        {
            w.prop(37, be32(static_cast<uint32_t>(*l.blendSpace)));
        }
        w.prop(0, {});
        const size_t hierarchySlot = w.pointerSlot();
        const size_t maskSlot = w.pointerSlot();

        const uint32_t channels = channelsOf(l.type);
        const bool indexed = l.type == kIndexed || l.type == kIndexeda;
        const uint32_t bpp = channels * m_prec.bytes;
        w.patch(hierarchySlot, w.pos());
        if (l.group)
        {
            // GIMP stores the group projection; readers must ignore it: bright magenta here.
            writeHierarchy(l.w, l.h, bpp, false, [&](Bytes& out, size_t) {
                for (uint32_t c = 0; c < channels; ++c)
                {
                    putSample(out, m_prec, c == 1 ? 0.0 : 1.0);
                }
            });
        }
        else
        {
            writeHierarchy(l.w, l.h, bpp, l.noLevel, [&](Bytes& out, size_t i) {
                for (uint32_t c = 0; c < channels; ++c)
                {
                    const double v = l.px[i * channels + c];
                    if (indexed)
                    {
                        out.push_back(static_cast<uint8_t>(v));
                    }
                    else
                    {
                        putSample(out, m_prec, v);
                    }
                }
            });
        }

        if (!l.mask.empty())
        {
            w.patch(maskSlot, w.pos());
            w.u32(l.w);
            w.u32(l.h);
            w.str("mask");
            w.prop(0, {});
            const size_t slot = w.pointerSlot();
            w.patch(slot, w.pos());
            writeHierarchy(l.w, l.h, m_prec.bytes, false,
                           [&](Bytes& out, size_t i) { putSample(out, m_prec, l.mask[i]); });
        }
    }

    void writeHierarchy(uint32_t width, uint32_t height, uint32_t bpp, bool noLevel,
                        const std::function<void(Bytes&, size_t)>& pixel)
    {
        Writer& w = m_w;
        const bool first = !m_wroteFirst;
        m_wroteFirst = true;
        w.u32(width);
        w.u32(height);
        w.u32(first && m_image.corrupt == Corrupt::Bpp ? bpp + 1 : bpp);
        const size_t levelSlot = w.pointerSlot();
        w.pointerSlot(); // no smaller levels
        if (noLevel)
        {
            return;
        }
        w.patch(levelSlot, w.pos());
        w.u32(first && m_image.corrupt == Corrupt::LevelSize ? width + 1 : width);
        w.u32(height);
        const uint32_t cols = (width + 63) / 64;
        const uint32_t rows = (height + 63) / 64;
        std::vector<size_t> slots;
        for (uint32_t i = 0; i < cols * rows; ++i)
        {
            slots.push_back(w.pointerSlot());
        }
        w.pointerSlot();
        for (uint32_t row = 0; row < rows; ++row)
        {
            for (uint32_t col = 0; col < cols; ++col)
            {
                const bool firstTile = first && row == 0 && col == 0;
                w.patch(slots[row * cols + col], w.pos());
                if (firstTile && m_image.corrupt == Corrupt::TilePointer)
                {
                    m_tilePointerToCorrupt = slots[0];
                }
                Bytes tile;
                const uint32_t tw = std::min(64u, width - col * 64);
                const uint32_t th = std::min(64u, height - row * 64);
                for (uint32_t y = 0; y < th; ++y)
                {
                    for (uint32_t x = 0; x < tw; ++x)
                    {
                        pixel(tile, static_cast<size_t>(row * 64 + y) * width + col * 64 + x);
                    }
                }
                switch (m_image.compression)
                {
                case 0:
                    w.raw(tile);
                    break;
                case 1:
                    if (firstTile && m_image.corrupt == Corrupt::Rle)
                    {
                        w.raw(Bytes{127, 0xFF, 0xFF, 1}); // a run longer than the tile
                    }
                    else
                    {
                        w.raw(rleEncode(tile, bpp));
                    }
                    break;
                default:
                    if (firstTile && m_image.corrupt == Corrupt::Zlib)
                    {
                        w.raw(Bytes{0x78, 0x9C, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x11});
                    }
                    else
                    {
                        w.raw(zlibEncode(tile));
                    }
                    break;
                }
            }
        }
    }

    const Image& m_image;
    Prec m_prec;
    Writer m_w;
    bool m_wroteFirst = false;
    std::optional<size_t> m_tilePointerToCorrupt;
};

// ---------------------------------------------------------------------------------------------------
// Reference compositor (double, linear light, straight alpha)

using Rgba = std::array<double, 4>;

double s2l(double v)
{
    const double a = std::fabs(v);
    const double r = a <= 0.04045 ? a / 12.92 : std::pow((a + 0.055) / 1.055, 2.4);
    return v < 0 ? -r : r;
}

double l2s(double v)
{
    const double a = std::fabs(v);
    const double r = a <= 0.0031308 ? a * 12.92 : 1.055 * std::pow(a, 1.0 / 2.4) - 0.055;
    return v < 0 ? -r : r;
}

enum class Sp
{
    Linear,
    Perceptual,
    Lab
};

std::array<double, 3> labOf(const double* l)
{
    const double X = (0.4360747 * l[0] + 0.3850649 * l[1] + 0.1430804 * l[2]) / 0.9642029;
    const double Y = 0.2225045 * l[0] + 0.7168786 * l[1] + 0.0606169 * l[2];
    const double Z = (0.0139322 * l[0] + 0.0971045 * l[1] + 0.7141733 * l[2]) / 0.8249054;
    const auto f = [](double t) { return t > 216.0 / 24389.0 ? std::cbrt(t) : (24389.0 / 27.0 * t + 16.0) / 116.0; };
    return {116.0 * f(Y) - 16.0, 500.0 * (f(X) - f(Y)), 200.0 * (f(Y) - f(Z))};
}

std::array<double, 3> linearOfLab(const double* lab)
{
    const double fy = (lab[0] + 16.0) / 116.0;
    const double fx = fy + lab[1] / 500.0;
    const double fz = fy - lab[2] / 200.0;
    const auto inv = [](double f) { return f > 6.0 / 29.0 ? f * f * f : (116.0 * f - 16.0) / (24389.0 / 27.0); };
    const double X = inv(fx) * 0.9642029, Y = inv(fy), Z = inv(fz) * 0.8249054;
    // Inverse of the matrix above.
    return {3.1338561 * X - 1.6168667 * Y - 0.4906146 * Z, -0.9787684 * X + 1.9161415 * Y + 0.0334540 * Z,
            0.0719453 * X - 0.2289914 * Y + 1.4052427 * Z};
}

std::array<double, 3> toSpace(Sp s, const double* l)
{
    switch (s)
    {
    case Sp::Linear:
        return {l[0], l[1], l[2]};
    case Sp::Perceptual:
        return {l2s(l[0]), l2s(l[1]), l2s(l[2])};
    default:
        return labOf(l);
    }
}

std::array<double, 3> fromSpace(Sp s, const double* v)
{
    switch (s)
    {
    case Sp::Linear:
        return {v[0], v[1], v[2]};
    case Sp::Perceptual:
        return {s2l(v[0]), s2l(v[1]), s2l(v[2])};
    default:
        return linearOfLab(v);
    }
}

// Conventional HSV / HSL (hue in [0, 6)).
void rgb2hsv(const double* c, double& h, double& s, double& v)
{
    const double mx = std::max({c[0], c[1], c[2]}), mn = std::min({c[0], c[1], c[2]}), d = mx - mn;
    v = mx;
    s = mx > 0 ? d / mx : 0;
    h = 0;
    if (d > 0)
    {
        h = c[0] == mx ? (c[1] - c[2]) / d : c[1] == mx ? 2 + (c[2] - c[0]) / d : 4 + (c[0] - c[1]) / d;
        if (h < 0)
        {
            h += 6;
        }
    }
}

void hsv2rgb(double h, double s, double v, double* c)
{
    // Chroma form: C = v s, X = C (1 - |h mod 2 - 1|).
    const double C = v * s;
    const double X = C * (1 - std::fabs(std::fmod(h, 2.0) - 1));
    const double m = v - C;
    double r = 0, g = 0, b = 0;
    if (h < 1)
        r = C, g = X;
    else if (h < 2)
        r = X, g = C;
    else if (h < 3)
        g = C, b = X;
    else if (h < 4)
        g = X, b = C;
    else if (h < 5)
        r = X, b = C;
    else
        r = C, b = X;
    c[0] = r + m, c[1] = g + m, c[2] = b + m;
}

void rgb2hsl(const double* c, double& h, double& s, double& l)
{
    const double mx = std::max({c[0], c[1], c[2]}), mn = std::min({c[0], c[1], c[2]}), d = mx - mn;
    l = (mx + mn) / 2;
    s = d == 0 ? 0 : d / (1 - std::fabs(2 * l - 1));
    double v;
    rgb2hsv(c, h, v, v);
}

void hsl2rgb(double h, double s, double l, double* c)
{
    const double C = (1 - std::fabs(2 * l - 1)) * s;
    const double X = C * (1 - std::fabs(std::fmod(h, 2.0) - 1));
    const double m = l - C / 2;
    double r = 0, g = 0, b = 0;
    if (h < 1)
        r = C, g = X;
    else if (h < 2)
        r = X, g = C;
    else if (h < 3)
        g = C, b = X;
    else if (h < 4)
        g = X, b = C;
    else if (h < 5)
        r = X, b = C;
    else
        r = C, b = X;
    c[0] = r + m, c[1] = g + m, c[2] = b + m;
}

double safeDiv(double a, double b)
{
    if (std::fabs(a) <= 1e-6)
    {
        return 0;
    }
    const double r = a / b;
    return std::isnan(r) ? 0 : std::clamp(r, -1e6, 1e6);
}

double lum(const double* c)
{
    return 0.22248840 * c[0] + 0.71690369 * c[1] + 0.06060791 * c[2];
}

// GIMP 2.10 blend functions (modes 23 to 56), on blend-space values.
std::array<double, 3> blendNew(uint32_t mode, const double* in, const double* l)
{
    std::array<double, 3> o{l[0], l[1], l[2]};
    const auto each = [&](auto f) {
        for (int c = 0; c < 3; ++c)
        {
            o[c] = f(in[c], l[c]);
        }
    };
    switch (mode)
    {
    case 23:
        each([](double a, double b) { return a < 0.5 ? 2 * a * b : 1 - 2 * (1 - a) * (1 - b); });
        break;
    case 24: // LCh hue: hue of the layer, lightness and chroma of the backdrop
    case 25: // LCh chroma
    {
        const double c1 = std::hypot(in[1], in[2]), c2 = std::hypot(l[1], l[2]);
        o = {in[0], in[1], in[2]};
        if (mode == 24 && c2 > 1e-6)
        {
            o[1] = c1 * l[1] / c2, o[2] = c1 * l[2] / c2;
        }
        if (mode == 25 && c1 > 1e-6)
        {
            o[1] = c2 * in[1] / c1, o[2] = c2 * in[2] / c1;
        }
        break;
    }
    case 26:
        o = {in[0], l[1], l[2]};
        break;
    case 27:
        o = {l[0], in[1], in[2]};
        break;
    case 30:
        each([](double a, double b) { return a * b; });
        break;
    case 31:
        each([](double a, double b) { return 1 - (1 - a) * (1 - b); });
        break;
    case 32:
        each([](double a, double b) { return std::fabs(a - b); });
        break;
    case 33:
        each([](double a, double b) { return a + b; });
        break;
    case 34:
        each([](double a, double b) { return a - b; });
        break;
    case 35:
        each([](double a, double b) { return std::min(a, b); });
        break;
    case 36:
        each([](double a, double b) { return std::max(a, b); });
        break;
    case 37: { // HSV hue: hue of the layer (if it has one), saturation and value of the backdrop
        double hl, sl, vl, hi, si, vi;
        rgb2hsv(l, hl, sl, vl);
        rgb2hsv(in, hi, si, vi);
        if (std::max({l[0], l[1], l[2]}) - std::min({l[0], l[1], l[2]}) > 1e-6)
        {
            hsv2rgb(hl, si, vi, o.data());
        }
        else
        {
            o = {in[0], in[1], in[2]};
        }
        break;
    }
    case 38: { // HSV saturation
        double hl, sl, vl, hi, si, vi;
        rgb2hsv(l, hl, sl, vl);
        rgb2hsv(in, hi, si, vi);
        if (std::max({in[0], in[1], in[2]}) - std::min({in[0], in[1], in[2]}) > 1e-6)
        {
            hsv2rgb(hi, sl, vi, o.data());
        }
        else
        {
            o = {vi, vi, vi};
        }
        break;
    }
    case 39: { // HSL color: hue and saturation of the layer, lightness of the backdrop
        double hl, sl, ll, hi, si, li;
        rgb2hsl(l, hl, sl, ll);
        rgb2hsl(in, hi, si, li);
        if (std::fabs(ll) > 1e-6 && std::fabs(1 - ll) > 1e-6)
        {
            hsl2rgb(hl, sl, li, o.data());
        }
        else
        {
            o = {li, li, li};
        }
        break;
    }
    case 40: { // HSV value
        double hl, sl, vl, hi, si, vi;
        rgb2hsv(l, hl, sl, vl);
        rgb2hsv(in, hi, si, vi);
        if (std::fabs(vi) > 1e-6)
        {
            hsv2rgb(hi, si, vl, o.data());
        }
        else
        {
            o = {vl, vl, vl};
        }
        break;
    }
    case 41:
        each([](double a, double b) { return safeDiv(a, b); });
        break;
    case 42:
        each([](double a, double b) { return safeDiv(a, 1 - b); });
        break;
    case 43:
        each([](double a, double b) { return 1 - safeDiv(1 - a, b); });
        break;
    case 44:
        each([](double a, double b) {
            return b > 0.5 ? std::min(1 - (1 - a) * (1 - (b - 0.5) * 2), 1.0) : std::min(a * b * 2, 1.0);
        });
        break;
    case 45:
        each([](double a, double b) { return (1 - a) * (a * b) + a * (1 - (1 - a) * (1 - b)); });
        break;
    case 46:
        each([](double a, double b) { return a - b + 0.5; });
        break;
    case 47:
        each([](double a, double b) { return a + b - 0.5; });
        break;
    case 48:
        each([](double a, double b) {
            return b <= 0.5 ? std::max(1 - safeDiv(1 - a, 2 * b), 0.0) : std::min(safeDiv(a, 2 * (1 - b)), 1.0);
        });
        break;
    case 49:
        each([](double a, double b) { return b > 0.5 ? std::max(a, 2 * (b - 0.5)) : std::min(a, 2 * b); });
        break;
    case 50:
        each([](double a, double b) { return b <= 0.5 ? a + 2 * b - 1 : a + 2 * (b - 0.5); });
        break;
    case 51:
        each([](double a, double b) { return a + b < 1 ? 0.0 : 1.0; });
        break;
    case 52:
        each([](double a, double b) { return 0.5 - 2 * (a - 0.5) * (b - 0.5); });
        break;
    case 53:
        each([](double a, double b) { return a + b - 1; });
        break;
    case 54:
    case 55: {
        const double di = lum(in), dl = lum(l);
        const bool keep = mode == 54 ? di <= dl : di >= dl;
        o = keep ? std::array<double, 3>{in[0], in[1], in[2]} : std::array<double, 3>{l[0], l[1], l[2]};
        break;
    }
    case 56: {
        const double r = safeDiv(lum(l), lum(in));
        o = {in[0] * r, in[1] * r, in[2] * r};
        break;
    }
    default:
        break;
    }
    return o;
}

// GIMP <= 2.8 modes (3 to 21), on perceptual values.
std::array<double, 3> blendLegacy(uint32_t mode, const double* in, const double* l)
{
    std::array<double, 3> o{};
    const auto each = [&](auto f) {
        for (int c = 0; c < 3; ++c)
        {
            o[c] = f(in[c], l[c]);
        }
    };
    const auto clamp01 = [](double v) { return std::isnan(v) ? 0.0 : std::clamp(v, 0.0, 1.0); };
    switch (mode)
    {
    case 3:
        each([](double a, double b) { return a * b; });
        break;
    case 4:
        each([](double a, double b) { return 1 - (1 - a) * (1 - b); });
        break;
    case 6:
        each([](double a, double b) { return std::fabs(a - b); });
        break;
    case 7:
        each([&](double a, double b) { return clamp01(a + b); });
        break;
    case 8:
        each([&](double a, double b) { return clamp01(a - b); });
        break;
    case 9:
        each([](double a, double b) { return std::min(a, b); });
        break;
    case 10:
        each([](double a, double b) { return std::max(a, b); });
        break;
    case 11:
    case 12:
    case 14: {
        double hl, sl, vl, h, s, v;
        rgb2hsv(l, hl, sl, vl);
        rgb2hsv(in, h, s, v);
        if (mode == 11 && sl != 0)
        {
            h = hl;
        }
        if (mode == 12)
        {
            s = sl;
        }
        if (mode == 14)
        {
            v = vl;
        }
        hsv2rgb(h, s, v, o.data());
        break;
    }
    case 13: {
        double hl, sl, ll, h, s, li;
        rgb2hsl(l, hl, sl, ll);
        rgb2hsl(in, h, s, li);
        hsl2rgb(hl, sl, li, o.data());
        break;
    }
    case 15:
        each([&](double a, double b) { return clamp01(a / b); });
        break;
    case 16:
        each([&](double a, double b) { return clamp01(a / (1 - b)); });
        break;
    case 17:
        each([](double a, double b) {
            const double v = 1 - (1 - a) / b;
            return std::isnan(v) ? 1.0 : std::clamp(v, 0.0, 1.0);
        });
        break;
    case 18:
        each([](double a, double b) {
            const double t = 128.0 / 255.0;
            return b > t ? std::min(1 - (1 - a) * (1 - (b - t) * 2), 1.0) : std::min(a * b * 2, 1.0);
        });
        break;
    case 5:
    case 19:
        each([](double a, double b) { return (1 - a) * (a * b) + a * (1 - (1 - a) * (1 - b)); });
        break;
    case 20:
        each([&](double a, double b) { return clamp01(a - b + 128.0 / 255.0); });
        break;
    case 21:
        each([&](double a, double b) { return clamp01(a + b - 128.0 / 255.0); });
        break;
    default:
        o = {l[0], l[1], l[2]};
        break;
    }
    return o;
}

struct Params
{
    uint32_t mode;
    Sp blend;
    Sp comp;
    int compMode; // 1 union, 2 clip to backdrop, 3 clip to layer, 4 intersection
};

Params params(const Layer& l, bool bottom)
{
    uint32_t mode = l.mode;
    const bool unsupported = mode == 1 || mode == 22 || mode == 57 || mode == 58 || mode == 59 || mode == 60 ||
                             mode == 61 || mode > 61;
    if (bottom || unsupported)
    {
        mode = mode <= 22 ? 0 : 28;
    }
    if (mode == 5)
    {
        mode = 19;
    }
    Params p{mode, Sp::Linear, Sp::Linear, 1};
    if (mode <= 22)
    {
        p.blend = p.comp = Sp::Perceptual;
        p.compMode = mode <= 2 ? 1 : 2;
    }
    else if (mode == 28 || mode == 29)
    {
        // linear union
    }
    else
    {
        static const std::vector<uint32_t> perceptual{23, 31, 32, 37, 38, 39, 40, 42, 43, 44, 45, 46,
                                                      47, 48, 49, 50, 51, 52, 53, 54, 55};
        p.compMode = 2;
        if (mode >= 24 && mode <= 27)
        {
            p.blend = Sp::Lab;
        }
        else if (std::find(perceptual.begin(), perceptual.end(), mode) != perceptual.end())
        {
            p.blend = Sp::Perceptual;
        }
    }
    const auto space = [](std::optional<int32_t> v, Sp fallback) {
        if (!v)
        {
            return fallback;
        }
        switch (std::abs(*v))
        {
        case 1:
            return Sp::Linear;
        case 2:
        case 4:
            return Sp::Perceptual;
        case 3:
            return Sp::Lab;
        default:
            return fallback;
        }
    };
    p.blend = space(l.blendSpace, p.blend);
    p.comp = space(l.compositeSpace, p.comp);
    if (p.comp == Sp::Lab)
    {
        p.comp = Sp::Linear;
    }
    if (l.compositeMode && std::abs(*l.compositeMode) >= 1 && std::abs(*l.compositeMode) <= 4)
    {
        p.compMode = std::abs(*l.compositeMode);
    }
    if (bottom)
    {
        p.compMode = 1;
    }
    return p;
}

// Composites `layer` (canvas sized, linear) onto `canvas` with the mask `mask` (canvas sized).
void composite(const Params& p, std::vector<Rgba>& canvas, const std::vector<Rgba>& layer,
               const std::vector<double>& mask, double opacity)
{
    for (size_t i = 0; i < canvas.size(); ++i)
    {
        Rgba& in = canvas[i];
        const Rgba& ly = layer[i];
        const double m = mask.empty() ? 1.0 : mask[i];
        const auto b = toSpace(p.comp, in.data());
        const auto l = toSpace(p.comp, ly.data());
        const double ina = in[3], la0 = ly[3];
        std::array<double, 3> out{};
        if (p.mode >= 3 && p.mode <= 21)
        {
            const double ca = std::min(ina, la0) * opacity * m;
            const double na = ina + (1 - ina) * ca;
            if (ca == 0 || na == 0)
            {
                continue;
            }
            const auto comp = blendLegacy(p.mode, b.data(), l.data());
            const double r = ca / na;
            for (int c = 0; c < 3; ++c)
            {
                out[c] = comp[c] * r + b[c] * (1 - r);
            }
            const auto lin = fromSpace(p.comp, out.data());
            in = {lin[0], lin[1], lin[2], ina};
            continue;
        }
        if (p.mode == 2 || p.mode == 29) // behind
        {
            const double la = la0 * opacity * m;
            const double na = ina + (1 - ina) * la;
            if (la == 0 || na == 0)
            {
                continue;
            }
            const double r = ina / na;
            for (int c = 0; c < 3; ++c)
            {
                out[c] = b[c] * r + l[c] * (1 - r);
            }
            const auto lin = fromSpace(p.comp, out.data());
            in = {lin[0], lin[1], lin[2], na};
            continue;
        }
        std::array<double, 3> comp{l[0], l[1], l[2]};
        if (ina > 0 && la0 > 0)
        {
            const auto bl = toSpace(p.blend, in.data());
            const auto ll = toSpace(p.blend, ly.data());
            const auto r = blendNew(p.mode, bl.data(), ll.data());
            const auto lin = fromSpace(p.blend, r.data());
            comp = toSpace(p.comp, lin.data());
        }
        const double la = la0 * opacity * m;
        double na = ina;
        bool write = true;
        switch (p.compMode)
        {
        case 1:
            na = la + (1 - la) * ina;
            if (la == 0 || na == 0)
            {
                write = false;
                break;
            }
            for (int c = 0; c < 3; ++c)
            {
                out[c] = ina == 0 ? l[c] : (la / na) * (ina * (comp[c] - l[c]) + l[c] - b[c]) + b[c];
            }
            break;
        case 2:
            if (ina == 0 || la == 0)
            {
                write = false;
                break;
            }
            for (int c = 0; c < 3; ++c)
            {
                out[c] = comp[c] * la + b[c] * (1 - la);
            }
            break;
        case 3:
            na = la;
            if (la == 0)
            {
                in[3] = 0;
                write = false;
                break;
            }
            for (int c = 0; c < 3; ++c)
            {
                out[c] = ina == 0 ? l[c] : comp[c] * ina + l[c] * (1 - ina);
            }
            break;
        default:
            na = ina * la;
            if (na == 0)
            {
                in[3] = 0;
                write = false;
                break;
            }
            out = comp;
            break;
        }
        if (write)
        {
            const auto lin = fromSpace(p.comp, out.data());
            in = {lin[0], lin[1], lin[2], na};
        }
    }
}

class Reference
{
  public:
    explicit Reference(const Image& image) : m_image(image), m_prec(precOf(image.precision))
    {
    }

    std::vector<Rgba> render()
    {
        std::vector<Rgba> canvas(static_cast<size_t>(m_image.w) * m_image.h, Rgba{0, 0, 0, 0});
        bool empty = true;
        stack(m_image.layers, canvas, empty);
        return canvas;
    }

  private:
    void stack(const std::vector<Layer>& layers, std::vector<Rgba>& target, bool& empty)
    {
        for (size_t k = layers.size(); k-- > 0;)
        {
            const Layer& l = layers[k];
            if (!l.visible || l.opacity <= 0)
            {
                continue;
            }
            const bool masked = !l.mask.empty() && l.applyMask.value_or(true);
            std::vector<double> mask;
            if (masked)
            {
                mask.assign(target.size(), 0.0);
                forEach(l, [&](size_t i, size_t s) { mask[i] = std::clamp(stored(m_prec, l.mask[s]), 0.0, 1.0); });
            }
            if (l.group)
            {
                if (l.mode == 61 && l.opacity >= 1 && !masked)
                {
                    stack(l.children, target, empty);
                    continue;
                }
                std::vector<Rgba> g(target.size(), Rgba{0, 0, 0, 0});
                bool groupEmpty = true;
                stack(l.children, g, groupEmpty);
                if (groupEmpty)
                {
                    continue;
                }
                Layer normal = l;
                if (normal.mode == 61)
                {
                    normal.mode = 28;
                }
                composite(params(normal, empty), target, g, mask, l.opacity);
                empty = false;
                continue;
            }
            std::vector<Rgba> px(target.size(), Rgba{0, 0, 0, 0});
            if (!l.noLevel)
            {
                forEach(l, [&](size_t i, size_t s) { px[i] = pixel(l, s); });
            }
            composite(params(l, empty), target, px, mask, l.opacity);
            empty = false;
        }
    }

    template <typename F> void forEach(const Layer& l, F&& f)
    {
        for (uint32_t y = 0; y < l.h; ++y)
        {
            for (uint32_t x = 0; x < l.w; ++x)
            {
                const int64_t cx = l.x + int64_t(x), cy = l.y + int64_t(y);
                if (cx >= 0 && cy >= 0 && cx < m_image.w && cy < m_image.h)
                {
                    f(static_cast<size_t>(cy) * m_image.w + static_cast<size_t>(cx), static_cast<size_t>(y) * l.w + x);
                }
            }
        }
    }

    double color(double v) const
    {
        double s = stored(m_prec, v);
        if (!std::isfinite(s))
        {
            return 0;
        }
        return m_prec.linear ? s : s2l(s);
    }

    double alpha(double v) const
    {
        const double s = stored(m_prec, v);
        return std::isfinite(s) ? std::clamp(s, 0.0, 1.0) : 0.0;
    }

    Rgba pixel(const Layer& l, size_t s) const
    {
        const uint32_t ch = channelsOf(l.type);
        const double* p = l.px.data() + s * ch;
        if (l.type == kIndexed || l.type == kIndexeda)
        {
            const size_t index = static_cast<size_t>(p[0]);
            Rgba out{0, 0, 0, 1};
            for (int c = 0; c < 3; ++c)
            {
                out[c] = s2l(m_image.palette[index * 3 + c] / 255.0);
            }
            if (l.type == kIndexeda)
            {
                out[3] = p[1] >= 128 ? 1.0 : 0.0;
            }
            return out;
        }
        if (ch <= 2)
        {
            const double g = color(p[0]);
            return {g, g, g, hasAlpha(l.type) ? alpha(p[1]) : 1.0};
        }
        return {color(p[0]), color(p[1]), color(p[2]), hasAlpha(l.type) ? alpha(p[3]) : 1.0};
    }

    const Image& m_image;
    Prec m_prec;
};

// ---------------------------------------------------------------------------------------------------
// Expected output

using Px = std::array<uint32_t, 4>;

enum class Out
{
    Srgb8,
    Srgb16,
    Linear16,   // linear image with its (linear) ICC profile: values written as they are
    FloatToPng, // half / float outputs, converted by WIC to 16-bit sRGB
};

json expectedRows(const Image& image, const std::vector<Rgba>& canvas, Out out)
{
    json rows = json::array();
    for (uint32_t y = 0; y < image.h; ++y)
    {
        json row = json::array();
        for (uint32_t x = 0; x < image.w; ++x)
        {
            const Rgba& p = canvas[static_cast<size_t>(y) * image.w + x];
            const double a = std::clamp(p[3], 0.0, 1.0);
            const double max = out == Out::Srgb8 ? 255.0 : 65535.0;
            Px px{};
            for (int c = 0; c < 3; ++c)
            {
                const double v = a == 0 ? 0.0 : (out == Out::Linear16 ? p[c] : l2s(p[c]));
                px[c] = static_cast<uint32_t>(std::lround(std::clamp(v, 0.0, 1.0) * max));
            }
            px[3] = static_cast<uint32_t>(std::lround(a * max));
            row.push_back({px[0], px[1], px[2], px[3]});
        }
        rows.push_back(row);
    }
    return rows;
}

// ---------------------------------------------------------------------------------------------------
// Pictures

// Deterministic pseudo-random values in [0, 1].
double noise(uint32_t a, uint32_t b, uint32_t c)
{
    uint32_t h = a * 73856093u ^ b * 19349663u ^ c * 83492791u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return static_cast<double>(h % 1001) / 1000.0;
}

Layer solidLayer(uint32_t type, uint32_t w, uint32_t h, int32_t x, int32_t y,
                 const std::function<std::vector<double>(uint32_t, uint32_t)>& pixel)
{
    Layer l;
    l.type = type;
    l.w = w;
    l.h = h;
    l.x = x;
    l.y = y;
    for (uint32_t yy = 0; yy < h; ++yy)
    {
        for (uint32_t xx = 0; xx < w; ++xx)
        {
            const auto p = pixel(xx, yy);
            check(p.size() == channelsOf(type), "pixel channels");
            l.px.insert(l.px.end(), p.begin(), p.end());
        }
    }
    return l;
}

// Opaque background with a gradient; row 2 half transparent, row 3 transparent (alpha behavior).
Layer background(uint32_t w, uint32_t h, uint32_t seed)
{
    Layer l = solidLayer(kRgba, w, h, 0, 0, [&](uint32_t x, uint32_t y) {
        const double a = y % 4 == 2 ? 0.5 : y % 4 == 3 ? 0.0 : 1.0;
        return std::vector<double>{noise(x, y, seed), noise(x, y, seed + 1), noise(x, y, seed + 2), a};
    });
    l.name = "background";
    return l;
}

// One 2 x h column per mode over the background: column 0 opaque, column 1 alpha 0.6.
Image modeColumns(uint32_t version, uint32_t precision, const std::vector<uint32_t>& modes, double opacity,
                  const std::function<void(Layer&, size_t)>& tweak = {})
{
    Image img;
    img.version = version;
    img.precision = precision;
    img.w = static_cast<uint32_t>(modes.size() * 2);
    img.h = 4;
    for (size_t i = modes.size(); i-- > 0;)
    {
        Layer l = solidLayer(kRgba, 2, 4, static_cast<int32_t>(i * 2), 0, [&](uint32_t x, uint32_t y) {
            return std::vector<double>{noise(x, y, 100 + uint32_t(i)), noise(x, y, 200 + uint32_t(i)),
                                       noise(x, y, 300 + uint32_t(i)), x == 0 ? 1.0 : 0.6};
        });
        l.mode = modes[i];
        l.opacity = opacity;
        l.name = "mode " + std::to_string(modes[i]);
        if (tweak)
        {
            tweak(l, i);
        }
        img.layers.push_back(std::move(l));
    }
    img.layers.push_back(background(img.w, img.h, 7));
    return img;
}

std::vector<uint32_t> range(uint32_t a, uint32_t b)
{
    std::vector<uint32_t> v;
    for (uint32_t i = a; i <= b; ++i)
    {
        v.push_back(i);
    }
    return v;
}

} // namespace

int main(int argc, char** argv)
try
{
    if (argc != 3)
    {
        std::fprintf(stderr, "usage: make_xcf_samples <out dir> <icc profile>\n");
        return 2;
    }
    const fs::path out = argv[1];
    fs::create_directories(out);
    const Bytes icc = readFile(argv[2]);

    json cases = json::array();
    json bad = json::array();
    const auto add = [&](const std::string& name, const Image& image, Out kind, json extra = json::object()) {
        writeFile(out / name, XcfBuilder(image).build());
        const auto canvas = Reference(image).render();
        json c = {{"name", name},
                  {"format", "xcf"},
                  {"depth", kind == Out::Srgb8 ? 8 : 16},
                  {"frames", {expectedRows(image, canvas, kind)}}};
        switch (kind)
        {
        case Out::Srgb8:
            c["pixel_format"] = "32bpp BGRA";
            c["tolerance"] = 2;
            break;
        case Out::Srgb16:
        case Out::Linear16:
            c["pixel_format"] = "64bpp RGBA";
            c["tolerance"] = 40;
            break;
        case Out::FloatToPng:
            c["tolerance"] = 300;
            break;
        }
        c.update(extra);
        cases.push_back(c);
    };
    const auto addBad = [&](const std::string& name, const Bytes& data) {
        writeFile(out / name, data);
        bad.push_back({{"name", name}, {"format", "xcf"}});
    };

    // XCF 0, uncompressed, one RGB layer.
    {
        Image img;
        img.version = 0;
        img.w = 5;
        img.h = 3;
        img.compression = 0;
        img.layers.push_back(solidLayer(kRgb, 5, 3, 0, 0, [](uint32_t x, uint32_t y) {
            return std::vector<double>{noise(x, y, 1), noise(x, y, 2), noise(x, y, 3)};
        }));
        add("rgb_none_v0.xcf", img, Out::Srgb8);
    }
    // XCF 3, RLE, several tiles with edge tiles, negative offsets (cropped), opacity, long runs.
    {
        Image img;
        img.version = 3;
        img.w = 100;
        img.h = 70;
        Layer top = solidLayer(kRgba, 150, 90, -20, -10, [](uint32_t x, uint32_t y) {
            if (y < 40) // long runs of one color (RLE run operations, including the long form)
            {
                return std::vector<double>{x < 75 ? 1.0 : 0.2, 0.5, (y / 8) * 0.1, 1.0};
            }
            return std::vector<double>{noise(x, y, 4), noise(x, y, 5), noise(x, y, 6), noise(x, y, 7)};
        });
        top.opacity = 179.0 / 255.0;
        img.layers.push_back(top);
        Layer bottom = solidLayer(kRgb, 100, 70, 0, 0, [](uint32_t x, uint32_t y) {
            return std::vector<double>{x / 99.0, y / 69.0, 0.25};
        });
        img.layers.push_back(bottom);
        add("rgba_rle_tiles_v3.xcf", img, Out::Srgb8);
    }
    // XCF 11 (64-bit pointers), zlib tiles, layer partly outside the canvas, transparent elsewhere.
    {
        Image img;
        img.version = 11;
        img.precision = 150;
        img.compression = 2;
        img.w = 70;
        img.h = 66;
        img.layers.push_back(solidLayer(kRgba, 80, 64, 3, 4, [](uint32_t x, uint32_t y) {
            return std::vector<double>{noise(x, y, 8), noise(x, y, 9), noise(x, y, 10), noise(x, y, 11)};
        }));
        add("rgba_zlib_v11.xcf", img, Out::Srgb8);
    }
    // Legacy modes (GIMP <= 2.8), including the old overlay (5) that GIMP loads as soft light.
    {
        auto modes = range(3, 21);
        Image img = modeColumns(2, 150, modes, 0.8);
        add("legacy_modes_v2.xcf", img, Out::Srgb8);
    }
    // GIMP 2.10 modes with their default spaces; some layers carry the "auto" values (negative) that
    // GIMP writes. Dissolve, color erase, erase, merge and split are rendered as Normal.
    {
        auto modes = range(23, 60);
        modes.push_back(1);
        Image img = modeColumns(12, 150, modes, 0.85, [&](Layer& l, size_t i) {
            if (i % 2 == 0)
            {
                l.compositeMode = -2;
                l.compositeSpace = -1;
            }
        });
        // Normal and Behind (28, 29) default to union: blend and composite space props stay auto.
        for (auto& l : img.layers)
        {
            if (l.mode == 28 || l.mode == 29)
            {
                l.compositeMode.reset();
                l.compositeSpace.reset();
            }
        }
        img.compression = 2;
        img.version = 12;
        add("modes_v12.xcf", img, Out::Srgb8);
    }
    // Explicit blend / composite spaces and composite modes, 16-bit perceptual precision.
    {
        const std::vector<uint32_t> modes{30, 31, 28, 33, 23, 44, 26, 32};
        Image img = modeColumns(12, 250, modes, 0.9, [](Layer& l, size_t i) {
            switch (i)
            {
            case 0:
                l.blendSpace = 2; // multiply in perceptual space
                break;
            case 1:
                l.blendSpace = 1; // screen in linear space
                break;
            case 2:
                l.compositeSpace = 2; // normal composited in perceptual space
                l.opacity = 0.5;
                break;
            case 3:
                l.compositeMode = 1; // addition with union
                break;
            case 4:
                l.blendSpace = 3; // overlay in LAB
                break;
            case 5:
                l.compositeSpace = 3; // LAB composite space: linear used
                break;
            case 6:
                l.blendSpace = -3;
                break;
            default:
                l.compositeMode = 2;
                l.compositeSpace = 4; // GIMP 3 "perceptual"
                break;
            }
        });
        add("spaces_u16.xcf", img, Out::Srgb16);
    }
    // Clip to layer and intersection: the canvas outside the layer becomes transparent.
    for (const int mode : {3, 4})
    {
        Image img;
        img.w = 6;
        img.h = 4;
        Layer top = solidLayer(kRgba, 3, 2, 1, 1, [](uint32_t x, uint32_t y) {
            return std::vector<double>{noise(x, y, 20), noise(x, y, 21), noise(x, y, 22), x == 2 ? 0.4 : 1.0};
        });
        top.compositeMode = mode;
        top.mode = mode == 3 ? 28 : 30;
        top.opacity = 0.75;
        img.layers.push_back(top);
        img.layers.push_back(background(6, 4, 23));
        add(mode == 3 ? "clip_to_layer.xcf" : "intersection.xcf", img, Out::Srgb8);
    }
    // Layer masks: applied, not applied (PROP_APPLY_MASK 0), on a legacy-mode layer, on a group.
    {
        Image img;
        img.w = 12;
        img.h = 4;
        const auto ramp = [](uint32_t w, uint32_t h) {
            std::vector<double> m;
            for (uint32_t y = 0; y < h; ++y)
            {
                for (uint32_t x = 0; x < w; ++x)
                {
                    m.push_back((x + y * w) / double(w * h - 1));
                }
            }
            return m;
        };
        const auto colored = [](uint32_t seed) {
            return [seed](uint32_t x, uint32_t y) {
                return std::vector<double>{noise(x, y, seed), noise(x, y, seed + 1), noise(x, y, seed + 2), 1.0};
            };
        };
        Layer a = solidLayer(kRgba, 4, 4, 0, 0, colored(30));
        a.mask = ramp(4, 4);
        Layer b = solidLayer(kRgba, 4, 4, 4, 0, colored(33));
        b.mask = ramp(4, 4);
        b.applyMask = false;
        Layer c = solidLayer(kRgba, 4, 4, 8, 0, colored(36));
        c.mask = ramp(4, 4);
        c.mode = 3; // multiply (legacy)
        c.applyMask = true;
        Layer g;
        g.group = true;
        g.name = "masked group";
        g.w = 12;
        g.h = 2;
        g.x = 0;
        g.y = 2;
        g.mask = ramp(12, 2);
        g.children.push_back(solidLayer(kRgba, 12, 2, 0, 2, colored(39)));
        img.layers = {g, a, b, c, background(12, 4, 42)};
        add("masks.xcf", img, Out::Srgb8);
    }
    // Groups: isolated group with opacity, pass-through group, nested groups, invisible layer; the
    // pixels GIMP stores for groups (magenta here) are ignored.
    {
        Image img;
        img.version = 14;
        img.w = 16;
        img.h = 4;
        const auto colored = [](uint32_t seed, double a) {
            return [seed, a](uint32_t x, uint32_t y) {
                return std::vector<double>{noise(x, y, seed), noise(x, y, seed + 1), noise(x, y, seed + 2),
                                           x % 2 ? a : 1.0};
            };
        };
        Layer g1;
        g1.group = true;
        g1.name = "group 1";
        g1.w = 4;
        g1.h = 4;
        g1.opacity = 0.6;
        Layer l1 = solidLayer(kRgba, 4, 4, 0, 0, colored(50, 0.5));
        l1.mode = 30;
        Layer l2 = solidLayer(kRgba, 3, 4, 0, 0, colored(53, 0.7));
        g1.children = {l1, l2};

        Layer pass;
        pass.group = true;
        pass.name = "pass-through";
        pass.mode = 61;
        pass.w = 4;
        pass.h = 4;
        pass.x = 4;
        Layer l3 = solidLayer(kRgba, 4, 4, 4, 0, colored(56, 0.5));
        l3.mode = 31;
        pass.children = {l3};

        Layer outer;
        outer.group = true;
        outer.name = "outer";
        outer.w = 4;
        outer.h = 4;
        outer.x = 8;
        outer.mode = 32; // difference, applied to the group projection
        Layer inner;
        inner.group = true;
        inner.name = "inner";
        inner.w = 4;
        inner.h = 4;
        inner.x = 8;
        Layer l4 = solidLayer(kRgba, 4, 4, 8, 0, colored(59, 0.8));
        l4.mode = 32; // bottom of its stack: rendered as normal
        Layer l5 = solidLayer(kRgba, 2, 4, 8, 0, colored(62, 1.0));
        l5.mode = 47;
        inner.children = {l5, l4};
        outer.children = {inner};

        Layer hidden = solidLayer(kRgba, 4, 4, 12, 0, colored(65, 1.0));
        hidden.visible = false;

        Layer emptyGroup;
        emptyGroup.group = true;
        emptyGroup.name = "empty";
        emptyGroup.w = 1;
        emptyGroup.h = 1;
        emptyGroup.x = 12;

        img.layers = {g1, pass, outer, hidden, emptyGroup, background(16, 4, 68)};
        add("groups_v14.xcf", img, Out::Srgb8);
    }
    // Grayscale, 8-bit (XCF 0) and 16-bit linear.
    {
        Image img;
        img.version = 0;
        img.base = 1;
        img.w = 5;
        img.h = 4;
        Layer top = solidLayer(kGraya, 4, 3, 1, 1, [](uint32_t x, uint32_t y) {
            return std::vector<double>{noise(x, y, 70), 0.25 * (x + 1)};
        });
        Layer bottom = solidLayer(kGray, 5, 4, 0, 0, [](uint32_t x, uint32_t y) {
            return std::vector<double>{noise(x, y, 71)};
        });
        img.layers = {top, bottom};
        add("gray_v0.xcf", img, Out::Srgb8);

        img.version = 12;
        img.precision = 200;
        img.compression = 2;
        add("gray_u16_linear.xcf", img, Out::Srgb16);
    }
    // Indexed with a transparent layer (alpha thresholded at 128), colormap length word of old GIMP.
    {
        Image img;
        img.version = 0;
        img.base = 2;
        img.w = 6;
        img.h = 3;
        img.palette = {255, 0, 0, 0, 255, 0, 0, 0, 255, 10, 20, 30, 200, 210, 220, 255, 255, 255};
        img.colormapLengthBug = true;
        Layer top = solidLayer(kIndexeda, 6, 2, 0, 0, [](uint32_t x, uint32_t y) {
            const double alpha[] = {0, 100, 127, 128, 200, 255};
            return std::vector<double>{double((x + y) % 6), alpha[x]};
        });
        Layer bottom = solidLayer(kIndexed, 6, 3, 0, 0, [](uint32_t x, uint32_t y) {
            return std::vector<double>{double((x * 2 + y) % 6)};
        });
        img.layers = {top, bottom};
        add("indexed_v0.xcf", img, Out::Srgb8);
    }
    // Precisions: 32-bit integer, half, float (with values above 1 and a NaN), double.
    {
        const auto picture = [](uint32_t precision, uint8_t compression, bool hdr) {
            Image img;
            img.version = 12;
            img.precision = precision;
            img.compression = compression;
            img.w = 4;
            img.h = 3;
            Layer top = solidLayer(kRgba, 4, 2, 0, 1, [hdr](uint32_t x, uint32_t y) {
                if (hdr && x == 3 && y == 0)
                {
                    return std::vector<double>{std::numeric_limits<double>::quiet_NaN(), 1.5, 0.25, 1.0};
                }
                return std::vector<double>{noise(x, y, 80), noise(x, y, 81), noise(x, y, 82), 0.25 + 0.25 * x};
            });
            top.mode = 31;
            Layer bottom = solidLayer(kRgb, 4, 3, 0, 0, [](uint32_t x, uint32_t y) {
                return std::vector<double>{noise(x, y, 83), noise(x, y, 84), noise(x, y, 85)};
            });
            img.layers = {top, bottom};
            return img;
        };
        add("rgb_u32_gamma.xcf", picture(350, 1, false), Out::Srgb16);
        add("rgb_half_linear.xcf", picture(500, 1, false), Out::FloatToPng, {{"pixel_format", "64bpp RGBA half"}});
        add("rgb_float_gamma.xcf", picture(650, 0, true), Out::FloatToPng, {{"pixel_format", "128bpp RGBA float"}});
        add("rgb_double_linear.xcf", picture(700, 2, true), Out::FloatToPng, {{"pixel_format", "128bpp RGBA float"}});
    }
    // ICC profile and resolution; linear image with its profile (values kept linear); gray profile.
    {
        Image img;
        img.version = 12;
        img.w = 3;
        img.h = 2;
        img.dpi = std::pair{300.0f, 150.0f};
        img.parasites = {{"gimp-comment", Bytes{'h', 'i', 0}}, {"icc-profile", icc}};
        img.layers.push_back(solidLayer(kRgba, 3, 2, 0, 0, [](uint32_t x, uint32_t y) {
            return std::vector<double>{noise(x, y, 90), noise(x, y, 91), noise(x, y, 92), 0.5 + 0.25 * y};
        }));
        add("icc_dpi.xcf", img, Out::Srgb8, {{"icc", true}, {"dpi", "300.0 x 150.0"}});

        img.precision = 200;
        img.dpi.reset();
        add("icc_linear_u16.xcf", img, Out::Linear16, {{"icc", true}});

        Bytes gray(128, 0);
        std::memcpy(gray.data() + 16, "GRAY", 4);
        img.precision = 150;
        img.base = 1;
        img.parasites = {{"icc-profile", gray}};
        img.layers = {solidLayer(kGray, 3, 2, 0, 0, [](uint32_t x, uint32_t y) {
            return std::vector<double>{noise(x, y, 93)};
        })};
        add("icc_gray.xcf", img, Out::Srgb8);
    }
    // Bottom-most layer with a mode (rendered as normal), a layer without pixel data, opacity 0.
    {
        Image img;
        img.w = 4;
        img.h = 2;
        Layer none = solidLayer(kRgba, 4, 2, 0, 0, [](uint32_t, uint32_t) { return std::vector<double>{1, 1, 1, 1}; });
        none.noLevel = true;
        Layer screen = solidLayer(kRgba, 2, 2, 0, 0, [](uint32_t x, uint32_t y) {
            return std::vector<double>{noise(x, y, 94), 0.5, 0.25, 0.75};
        });
        screen.mode = 31;
        Layer zero = solidLayer(kRgba, 4, 2, 0, 0, [](uint32_t, uint32_t) { return std::vector<double>{1, 0, 0, 1}; });
        zero.opacity = 0;
        Layer bottom = solidLayer(kRgba, 4, 2, 0, 0, [](uint32_t x, uint32_t y) {
            return std::vector<double>{noise(x, y, 95), noise(x, y, 96), noise(x, y, 97), y ? 0.5 : 1.0};
        });
        bottom.mode = 30;
        bottom.opacity = 0.7;
        img.layers = {none, screen, zero, bottom};
        add("bottom_mode.xcf", img, Out::Srgb8);
    }
    // GIMP 3 file: XCF 21 (user unit with 3 strings), "perceptual" precision 175.
    {
        Image img;
        img.version = 21;
        img.precision = 175;
        img.userUnit = true;
        img.w = 3;
        img.h = 3;
        img.layers.push_back(solidLayer(kRgb, 3, 3, 0, 0, [](uint32_t x, uint32_t y) {
            return std::vector<double>{noise(x, y, 98), noise(x, y, 99), 0.5};
        }));
        add("gimp3_v21.xcf", img, Out::Srgb8);
        img.version = 12;
        img.precision = 150;
        img.userUnit = true;
        add("user_unit_v12.xcf", img, Out::Srgb8);
    }

    // Files that must be refused.
    {
        Image base;
        base.version = 12;
        base.w = 4;
        base.h = 4;
        base.layers.push_back(solidLayer(kRgba, 70, 4, 0, 0, [](uint32_t x, uint32_t y) {
            return std::vector<double>{noise(x, y, 1), 0.5, 0.5, 1.0};
        }));
        const auto variant = [&](auto change) {
            Image img = base;
            change(img);
            return XcfBuilder(img).build();
        };
        Bytes v = variant([](Image&) {});
        std::memcpy(v.data() + 10, "999", 3);
        addBad("bad_version.xcf", v);
        v = variant([](Image&) {});
        std::memcpy(v.data() + 10, "1x2", 3);
        addBad("bad_version_digits.xcf", v);
        v = variant([](Image& i) { i.w = 0; });
        addBad("bad_zero_width.xcf", v);
        v = variant([](Image& i) { i.w = 524289; });
        addBad("bad_too_wide.xcf", v);
        v = variant([](Image& i) { i.w = 400000; i.h = 400000; });
        addBad("bad_too_many_pixels.xcf", v);
        v = variant([](Image& i) { i.base = 3; });
        addBad("bad_base_type.xcf", v);
        v = variant([](Image& i) { i.precision = 123; });
        addBad("bad_precision.xcf", v);
        v = variant([](Image& i) { i.version = 11; i.precision = 250; });
        addBad("dev_16bit_v11.xcf", v);
        v = variant([](Image& i) { i.compression = 3; });
        addBad("bad_compression.xcf", v);
        v = variant([](Image& i) { i.corrupt = Corrupt::TilePointer; });
        addBad("bad_tile_pointer.xcf", v);
        v = variant([](Image& i) { i.corrupt = Corrupt::Rle; });
        addBad("bad_rle.xcf", v);
        v = variant([](Image& i) { i.corrupt = Corrupt::Zlib; i.compression = 2; });
        addBad("bad_zlib.xcf", v);
        v = variant([](Image& i) { i.corrupt = Corrupt::Bpp; });
        addBad("bad_bpp.xcf", v);
        v = variant([](Image& i) { i.corrupt = Corrupt::LevelSize; });
        addBad("bad_level_size.xcf", v);
        v = variant([](Image& i) { i.compression = 0; });
        v.resize(v.size() - 1); // last uncompressed tile one byte short
        addBad("bad_short_tile.xcf", v);
        v = variant([](Image& i) { i.base = 2; }); // indexed image without colormap: RGBA layer in it
        addBad("bad_indexed_rgba.xcf", v);
        v = variant([](Image&) {});
        // The layer pointer (first pointer after the image properties) aimed at the header.
        {
            const Bytes clean = variant([](Image&) {});
            // Header 14 + 4 * 4 (v12: precision), properties: compression (9 bytes), end (8 bytes).
            const size_t at = 14 + 16 + 9 + 8;
            for (size_t i = 0; i < 4; ++i)
            {
                v[at + i] = 0;
            }
            v[at + 3] = 14;
            check(clean.size() == v.size(), "layer pointer patch");
        }
        addBad("bad_layer_pointer.xcf", v);
        v = variant([](Image&) {});
        v[14 + 16] = 0xFF;     // first image property: unknown type...
        v[14 + 16 + 4] = 0x7F; // ...with a 2 GiB length
        addBad("bad_property_length.xcf", v);
    }

    const std::string manifest = json{{"cases", cases}, {"bad", bad}}.dump(1);
    writeFile(out / "manifest.json", Bytes(manifest.begin(), manifest.end()));
    std::printf("%zu XCF samples, %zu refused files written to %s\n", cases.size(), bad.size(),
                out.string().c_str());
    return 0;
}
catch (const std::exception& e)
{
    std::fprintf(stderr, "make_xcf_samples: %s\n", e.what());
    return 1;
}

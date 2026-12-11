// make_pro_samples — test-only generator for img_pro (never installed).
//
// Writes test files with known pixels and <dir>/manifest.json:
//   cases: { name, format (formats.toml id), width, height, native (bgra8 | rgba16 | rgbahalf | rgbafloat),
//            pixels: rows of [r, g, b, a] in native units, tolerance (absolute), rel_tolerance (float only) }
//   bad:   { name, format }: corrupt files that must fail cleanly.
// Radiance HDR and DPX files are written here from the specifications; EXR files with OpenEXR's
// writer; JPEG 2000 files with OpenJPEG's encoder.
//
//   make_pro_samples <output dir>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iterator>
#include <fstream>
#include <print>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <ImfChannelList.h>
#include <ImfFrameBuffer.h>
#include <ImfHeader.h>
#include <ImfMultiPartOutputFile.h>
#include <ImfOutputFile.h>
#include <ImfOutputPart.h>
#include <ImfPartType.h>
#include <ImfPreviewImage.h>
#include <ImfStandardAttributes.h>
#include <ImfRgbaFile.h>
#include <ImfTiledOutputFile.h>
#include <half.h>
#include <openjpeg.h>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace
{

fs::path g_dir;
json g_cases = json::array();
json g_bad = json::array();

void writeFile(const std::string& name, const std::vector<uint8_t>& data)
{
    std::ofstream out(g_dir / name, std::ios::binary);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!out)
    {
        throw std::runtime_error("cannot write " + name);
    }
}

void addBad(const std::string& name, const std::string& format, const std::vector<uint8_t>& data)
{
    writeFile(name, data);
    g_bad.push_back({{"name", name}, {"format", format}});
}

// Expected pixels: rows of RGBA values.
using FloatImage = std::vector<std::vector<std::array<double, 4>>>;

void addCase(const std::string& name, const std::string& format, const std::vector<uint8_t>& data,
             const FloatImage& pixels, const std::string& native, json extra = json::object())
{
    writeFile(name, data);
    json c = {{"name", name},
              {"format", format},
              {"width", pixels.empty() ? 0 : pixels[0].size()},
              {"height", pixels.size()},
              {"native", native},
              {"pixels", pixels}};
    c.update(extra);
    g_cases.push_back(c);
}

void append(std::vector<uint8_t>& out, std::string_view text)
{
    out.insert(out.end(), text.begin(), text.end());
}

// ---------------------------------------------------------------------------------------------
// Radiance HDR
// ---------------------------------------------------------------------------------------------

using Rgbe = std::array<uint8_t, 4>;
using RgbeImage = std::vector<std::vector<Rgbe>>; // top-down rows

double rgbeComponent(uint8_t mantissa, uint8_t exponent)
{
    return exponent == 0 ? 0.0 : static_cast<double>(static_cast<float>(mantissa) * std::ldexp(1.0f, exponent - 136));
}

FloatImage rgbeExpected(const RgbeImage& image)
{
    FloatImage out;
    for (const auto& row : image)
    {
        auto& r = out.emplace_back();
        for (const auto& p : row)
        {
            r.push_back({rgbeComponent(p[0], p[3]), rgbeComponent(p[1], p[3]), rgbeComponent(p[2], p[3]), 1.0});
        }
    }
    return out;
}

// Deterministic pixel: never (1,1,1,x) (old RLE marker) nor starting with 2 (new RLE marker).
Rgbe samplePixel(uint32_t x, uint32_t y, uint32_t seed)
{
    const uint32_t v = (x * 73 + y * 151 + seed * 29) & 0xff;
    Rgbe p{static_cast<uint8_t>(128 + (v & 127)), static_cast<uint8_t>((v * 7) & 0xff),
           static_cast<uint8_t>(255 - v), static_cast<uint8_t>(120 + (v % 20))};
    if (p[0] == 2)
    {
        p[0] = 3;
    }
    if (p[0] == 1 && p[1] == 1 && p[2] == 1)
    {
        p[2] = 5;
    }
    return p;
}

std::string hdrHeader(std::string_view magic, std::string_view format, std::string_view extra = {})
{
    std::string h = std::string(magic) + "\n";
    h += "# made by make_pro_samples\n";
    if (!format.empty())
    {
        h += "FORMAT=" + std::string(format) + "\n";
    }
    h += extra;
    h += "\n";
    return h;
}

void flatScanline(std::vector<uint8_t>& out, const std::vector<Rgbe>& line)
{
    for (const auto& p : line)
    {
        out.insert(out.end(), p.begin(), p.end());
    }
}

// New run-length encoding: 2, 2, len hi, len lo, then each component as runs (128 + n, value)
// or literals (n, bytes...).
void rleScanline(std::vector<uint8_t>& out, const std::vector<Rgbe>& line)
{
    const size_t len = line.size();
    out.insert(out.end(), {2, 2, static_cast<uint8_t>(len >> 8), static_cast<uint8_t>(len & 0xff)});
    for (int c = 0; c < 4; ++c)
    {
        size_t i = 0;
        while (i < len)
        {
            size_t run = 1;
            while (i + run < len && run < 127 && line[i + run][c] == line[i][c])
            {
                ++run;
            }
            if (run >= 3)
            {
                out.push_back(static_cast<uint8_t>(128 + run));
                out.push_back(line[i][c]);
                i += run;
                continue;
            }
            size_t lit = 0;
            while (i + lit < len && lit < 128)
            {
                // Stop the literal before a run of 3.
                if (i + lit + 2 < len && line[i + lit][c] == line[i + lit + 1][c] &&
                    line[i + lit][c] == line[i + lit + 2][c])
                {
                    break;
                }
                ++lit;
            }
            out.push_back(static_cast<uint8_t>(lit));
            for (size_t k = 0; k < lit; ++k)
            {
                out.push_back(line[i + k][c]);
            }
            i += lit;
        }
    }
}

// Old run-length encoding: repeat counts as (1, 1, 1, byte) pixels, low byte first.
void oldRleScanline(std::vector<uint8_t>& out, const std::vector<Rgbe>& line)
{
    size_t i = 0;
    while (i < line.size())
    {
        out.insert(out.end(), line[i].begin(), line[i].end());
        size_t repeat = 0;
        while (i + 1 + repeat < line.size() && line[i + 1 + repeat] == line[i])
        {
            ++repeat;
        }
        for (size_t count = repeat; count > 0; count >>= 8)
        {
            out.insert(out.end(), {1, 1, 1, static_cast<uint8_t>(count & 0xff)});
        }
        i += 1 + repeat;
    }
}

RgbeImage makeRgbeImage(uint32_t width, uint32_t height, uint32_t seed)
{
    RgbeImage img(height);
    for (uint32_t y = 0; y < height; ++y)
    {
        for (uint32_t x = 0; x < width; ++x)
        {
            img[y].push_back(samplePixel(x, y, seed));
        }
    }
    return img;
}

void hdrSamples()
{
    // 1. New RLE, standard orientation, special values and runs.
    {
        RgbeImage img = makeRgbeImage(20, 4, 1);
        img[0][0] = {128, 128, 128, 129}; // exactly 1.0
        img[0][1] = {128, 64, 0, 128};    // 0.5, 0.25, 0
        img[0][2] = {200, 100, 50, 0};    // exponent 0: black
        img[0][3] = {255, 255, 255, 160}; // large value (~ 2^24)
        img[0][4] = {1, 1, 1, 100};       // tiny value, and an old-RLE marker as plain data in a new-RLE line
        for (uint32_t x = 5; x < 15; ++x)
        {
            img[1][x] = {90, 90, 90, 130}; // runs in every component
        }
        std::vector<uint8_t> data;
        append(data, hdrHeader("#?RADIANCE", "32-bit_rle_rgbe", "EXPOSURE=2.5\nSOFTWARE=make_pro_samples\n"));
        append(data, "-Y 4 +X 20\n");
        for (const auto& row : img)
        {
            rleScanline(data, row);
        }
        addCase("rle_rgbe.hdr", "hdr", data, rgbeExpected(img), "rgbafloat");
    }
    // 2. Flat pixels, width < 8 (RLE impossible), "#?RGBE" magic, no FORMAT line.
    {
        const RgbeImage img = makeRgbeImage(5, 3, 2);
        std::vector<uint8_t> data;
        append(data, hdrHeader("#?RGBE", ""));
        append(data, "-Y 3 +X 5\n");
        for (const auto& row : img)
        {
            flatScanline(data, row);
        }
        addCase("flat_small.rgbe", "hdr", data, rgbeExpected(img), "rgbafloat");
    }
    // 3. Flat pixels although the width allows RLE (the reader must detect it per scanline).
    {
        const RgbeImage img = makeRgbeImage(10, 2, 3);
        std::vector<uint8_t> data;
        append(data, hdrHeader("#?RADIANCE", "32-bit_rle_rgbe"));
        append(data, "-Y 2 +X 10\n");
        flatScanline(data, img[0]);
        rleScanline(data, img[1]); // mixed: second scanline RLE
        addCase("flat_wide.hdr", "hdr", data, rgbeExpected(img), "rgbafloat");
    }
    // 4. Old RLE with a run of 300 (two repeat pixels: 44 + 1 << 8).
    {
        RgbeImage img = makeRgbeImage(310, 2, 4);
        for (uint32_t x = 3; x < 304; ++x)
        {
            img[0][x] = img[0][3];
        }
        for (uint32_t x = 1; x < 6; ++x)
        {
            img[1][x] = img[1][0];
        }
        std::vector<uint8_t> data;
        append(data, hdrHeader("#?RADIANCE", "32-bit_rle_rgbe"));
        append(data, "-Y 2 +X 310\n");
        for (const auto& row : img)
        {
            oldRleScanline(data, row);
        }
        addCase("old_rle.hdr", "hdr", data, rgbeExpected(img), "rgbafloat");
    }
    // 5. The 8 orientations of a 3x2 image (Radiance's pix2loc: YMAJOR, XDECR, YDECR).
    {
        const RgbeImage img = makeRgbeImage(3, 2, 5);
        const uint32_t w = 3;
        const uint32_t h = 2;
        struct Orientation
        {
            const char* line;
            const char* tag;
            bool yMajor;
            bool xDecr;
            bool yDecr;
        };
        const Orientation orientations[] = {
            {"-Y 2 +X 3", "ny_px", true, false, true},  {"-Y 2 -X 3", "ny_nx", true, true, true},
            {"+Y 2 +X 3", "py_px", true, false, false}, {"+Y 2 -X 3", "py_nx", true, true, false},
            {"+X 3 -Y 2", "px_ny", false, false, true}, {"-X 3 -Y 2", "nx_ny", false, true, true},
            {"+X 3 +Y 2", "px_py", false, false, false}, {"-X 3 +Y 2", "nx_py", false, true, false},
        };
        for (const auto& o : orientations)
        {
            std::vector<uint8_t> data;
            append(data, hdrHeader("#?RADIANCE", "32-bit_rle_rgbe"));
            append(data, std::string(o.line) + "\n");
            const uint32_t scanlines = o.yMajor ? h : w;
            const uint32_t length = o.yMajor ? w : h;
            for (uint32_t s = 0; s < scanlines; ++s)
            {
                for (uint32_t p = 0; p < length; ++p)
                {
                    uint32_t x = o.yMajor ? p : s;
                    uint32_t y = o.yMajor ? s : p;
                    if (o.xDecr)
                    {
                        x = w - 1 - x;
                    }
                    if (o.yDecr)
                    {
                        y = h - 1 - y;
                    }
                    const Rgbe& px = img[h - 1 - y][x]; // y counts from the bottom
                    data.insert(data.end(), px.begin(), px.end());
                }
            }
            addCase(std::string("orient_") + o.tag + ".hdr", "hdr", data, rgbeExpected(img), "rgbafloat");
        }
    }
    // 6. XYZE: converted with Radiance's standard primaries (white E), matrix computed offline.
    {
        RgbeImage img(1);
        img[0] = {{128, 128, 128, 129}, {128, 0, 0, 129}, {0, 128, 0, 129}, {0, 0, 128, 129}, {64, 128, 32, 131}};
        constexpr double m[3][3] = {{2.56531284, -1.16684962, -0.39846323},
                                    {-1.02210817, 1.97828662, 0.04382156},
                                    {0.07472438, -0.25193957, 1.17721519}};
        FloatImage expected(1);
        for (const auto& p : img[0])
        {
            const double xyz[3] = {rgbeComponent(p[0], p[3]), rgbeComponent(p[1], p[3]), rgbeComponent(p[2], p[3])};
            std::array<double, 4> rgb{0, 0, 0, 1};
            for (int i = 0; i < 3; ++i)
            {
                rgb[i] = m[i][0] * xyz[0] + m[i][1] * xyz[1] + m[i][2] * xyz[2];
            }
            expected[0].push_back(rgb);
        }
        std::vector<uint8_t> data;
        append(data, hdrHeader("#?RADIANCE", "32-bit_rle_xyze", "\tpcomb -x 5 -y 1\nPRIMARIES=0.640 0.330 0.290 0.600 0.150 0.060 0.333 0.333\n"));
        append(data, "-Y 1 +X 5\n");
        flatScanline(data, img[0]);
        addCase("xyze.hdr", "hdr", data, expected, "rgbafloat", {{"tolerance", 1e-4}});
    }

    // Corrupt files.
    const std::string header = hdrHeader("#?RADIANCE", "32-bit_rle_rgbe");
    auto bad = [&](const std::string& name, const std::string& resolution, const std::vector<uint8_t>& body,
                   const std::string& head) {
        std::vector<uint8_t> data;
        append(data, head);
        append(data, resolution);
        data.insert(data.end(), body.begin(), body.end());
        addBad(name, "hdr", data);
    };
    bad("bad_resolution.hdr", "-Y 2 -Y 3\n", std::vector<uint8_t>(64, 128), header);
    bad("bad_resolution2.hdr", "-Y 2 +X\n", std::vector<uint8_t>(64, 128), header);
    bad("zero_size.hdr", "-Y 0 +X 4\n", std::vector<uint8_t>(64, 128), header);
    bad("huge_size.hdr", "-Y 200000 +X 200000\n", std::vector<uint8_t>(64, 128), header);
    bad("unknown_format.hdr", "-Y 1 +X 1\n", {128, 128, 128, 129}, hdrHeader("#?RADIANCE", "32-bit_rle_cmyk"));
    bad("no_end_of_header.hdr", "", {}, "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n");
    bad("repeat_first.hdr", "-Y 1 +X 4\n", {1, 1, 1, 3, 1, 1, 1, 3}, header);
    bad("repeat_overflow.hdr", "-Y 1 +X 4\n", {9, 9, 9, 130, 1, 1, 1, 200}, header);
    bad("rle_wrong_length.hdr", "-Y 1 +X 16\n", {2, 2, 0, 17, 145, 0, 145, 0, 145, 0, 145, 0}, header);
    bad("rle_run_overflow.hdr", "-Y 1 +X 16\n", {2, 2, 0, 16, 200, 0, 145, 0, 145, 0, 145, 0}, header);
    bad("rle_literal_overflow.hdr", "-Y 1 +X 8\n", std::vector<uint8_t>{2, 2, 0, 8, 100, 1, 2, 3}, header);
    {
        // Small file announcing many scanlines (refused before allocating).
        bad("too_short.hdr", "-Y 5000 +X 5000\n", std::vector<uint8_t>(16, 128), header);
    }
}


// ---------------------------------------------------------------------------------------------
// OpenEXR (written with OpenEXR's own writer)
// ---------------------------------------------------------------------------------------------

struct ExrChannel
{
    std::string name;
    Imf::PixelType type;
    std::function<double(int, int)> value; // data window coordinates
};

double quantize(Imf::PixelType type, double v)
{
    switch (type)
    {
    case Imf::HALF:
        return static_cast<double>(static_cast<float>(Imath::half(static_cast<float>(v))));
    case Imf::FLOAT:
        return static_cast<double>(static_cast<float>(v));
    default:
        return static_cast<double>(static_cast<uint32_t>(v));
    }
}

Imf::FrameBuffer exrFrameBuffer(const Imath::Box2i& data, const std::vector<ExrChannel>& channels,
                                std::vector<std::vector<char>>& store)
{
    const int w = data.max.x - data.min.x + 1;
    const int h = data.max.y - data.min.y + 1;
    store.clear();
    store.reserve(channels.size());
    Imf::FrameBuffer fb;
    for (const auto& c : channels)
    {
        const size_t elem = c.type == Imf::HALF ? 2 : 4;
        auto& buf = store.emplace_back(static_cast<size_t>(w) * h * elem);
        for (int y = 0; y < h; ++y)
        {
            for (int x = 0; x < w; ++x)
            {
                char* p = buf.data() + (static_cast<size_t>(y) * w + x) * elem;
                const double v = c.value(x + data.min.x, y + data.min.y);
                if (c.type == Imf::HALF)
                {
                    const Imath::half hv(static_cast<float>(v));
                    std::memcpy(p, &hv, 2);
                }
                else if (c.type == Imf::FLOAT)
                {
                    const float fv = static_cast<float>(v);
                    std::memcpy(p, &fv, 4);
                }
                else
                {
                    const uint32_t uv = static_cast<uint32_t>(v);
                    std::memcpy(p, &uv, 4);
                }
            }
        }
        fb.insert(c.name, Imf::Slice::Make(c.type, buf.data(), data, elem, static_cast<size_t>(w) * elem));
    }
    return fb;
}

Imf::Header exrHeader(const Imath::Box2i& display, const Imath::Box2i& data, const std::vector<ExrChannel>& channels,
                      Imf::Compression compression)
{
    Imf::Header h(display, data);
    h.compression() = compression;
    for (const auto& c : channels)
    {
        h.channels().insert(c.name, Imf::Channel(c.type));
    }
    return h;
}

std::vector<uint8_t> readBytes(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// Expected display-window pixels: channel values where the data window covers them, transparent black elsewhere.
FloatImage exrExpected(const Imath::Box2i& display, const Imath::Box2i& data, const std::vector<ExrChannel>& channels,
                       bool luminance)
{
    FloatImage out;
    for (int y = display.min.y; y <= display.max.y; ++y)
    {
        auto& row = out.emplace_back();
        for (int x = display.min.x; x <= display.max.x; ++x)
        {
            std::array<double, 4> px{0, 0, 0, 0};
            if (data.intersects(Imath::V2i(x, y)))
            {
                px[3] = 1.0;
                for (const auto& c : channels)
                {
                    const double v = quantize(c.type, c.value(x, y));
                    if (c.name == "R" || (luminance && c.name == "Y"))
                    {
                        px[0] = v;
                    }
                    if (c.name == "G" || (luminance && c.name == "Y"))
                    {
                        px[1] = v;
                    }
                    if (c.name == "B" || (luminance && c.name == "Y"))
                    {
                        px[2] = v;
                    }
                    if (c.name == "A")
                    {
                        px[3] = v;
                    }
                }
            }
            row.push_back(px);
        }
    }
    return out;
}

void exrCase(const std::string& name, const Imath::Box2i& display, const Imath::Box2i& data,
             const std::vector<ExrChannel>& channels, Imf::Compression compression, bool tiled, const std::string& native,
             bool luminance = false)
{
    const fs::path path = g_dir / name;
    const Imf::Header header = exrHeader(display, data, channels, compression);
    std::vector<std::vector<char>> store;
    const Imf::FrameBuffer fb = exrFrameBuffer(data, channels, store);
    if (tiled)
    {
        Imf::Header th = header;
        th.setTileDescription(Imf::TileDescription(4, 4, Imf::ONE_LEVEL));
        Imf::TiledOutputFile file(path.string().c_str(), th);
        file.setFrameBuffer(fb);
        file.writeTiles(0, file.numXTiles() - 1, 0, file.numYTiles() - 1);
    }
    else
    {
        Imf::OutputFile file(path.string().c_str(), header);
        file.setFrameBuffer(fb);
        file.writePixels(data.max.y - data.min.y + 1);
    }
    addCase(name, "exr", readBytes(path), exrExpected(display, data, channels, luminance), native);
}

void exrCaseFileOnly(const fs::path& path, const Imath::Box2i& window, const std::vector<ExrChannel>& channels)
{
    std::vector<std::vector<char>> store;
    Imf::OutputFile file(path.string().c_str(), exrHeader(window, window, channels, Imf::ZIP_COMPRESSION));
    file.setFrameBuffer(exrFrameBuffer(window, channels, store));
    file.writePixels(window.max.y - window.min.y + 1);
}

void exrSamples()
{
    const auto box = [](int x0, int y0, int x1, int y1) { return Imath::Box2i(Imath::V2i(x0, y0), Imath::V2i(x1, y1)); };
    const auto r = [](int x, int) { return x * 0.5 - 1.0; };
    const auto g = [](int, int y) { return y * 10.3; };
    const auto b = [](int x, int y) { return (x + y) / 7.0; };
    const auto a = [](int x, int) { return x / 6.0; };

    exrCase("rgba_half_zip.exr", box(0, 0, 6, 4), box(0, 0, 6, 4),
            {{"R", Imf::HALF, r}, {"G", Imf::HALF, g}, {"B", Imf::HALF, b}, {"A", Imf::HALF, a}}, Imf::ZIP_COMPRESSION,
            false, "rgbahalf");
    exrCase("rgb_float_piz.exr", box(0, 0, 5, 3), box(0, 0, 5, 3),
            {{"R", Imf::FLOAT, [](int x, int y) { return 1e5 * x + y; }},
             {"G", Imf::FLOAT, [](int x, int) { return 1e-5 * x; }},
             {"B", Imf::FLOAT, [](int x, int y) { return -0.125 * x * y; }}},
            Imf::PIZ_COMPRESSION, false, "rgbafloat");
    exrCase("y_half.exr", box(0, 0, 4, 2), box(0, 0, 4, 2), {{"Y", Imf::HALF, b}}, Imf::NO_COMPRESSION, false,
            "rgbahalf", true);
    exrCase("tiled_rgba_rle.exr", box(0, 0, 8, 6), box(0, 0, 8, 6),
            {{"R", Imf::HALF, r}, {"G", Imf::HALF, g}, {"B", Imf::HALF, b}, {"A", Imf::HALF, a}}, Imf::RLE_COMPRESSION,
            true, "rgbahalf");
    // Data window partly outside the display window (cropped) and not covering it (transparent).
    exrCase("data_window.exr", box(0, 0, 5, 4), box(-2, 2, 3, 6),
            {{"R", Imf::HALF, r}, {"G", Imf::HALF, g}, {"B", Imf::HALF, b}}, Imf::ZIPS_COMPRESSION, false, "rgbahalf");
    exrCase("mixed_types.exr", box(0, 0, 3, 2), box(0, 0, 3, 2),
            {{"R", Imf::HALF, r}, {"G", Imf::FLOAT, g}, {"B", Imf::UINT, [](int x, int y) { return x * 1000.0 + y; }}},
            Imf::ZIP_COMPRESSION, false, "rgbafloat");
    exrCase("display_offset.exr", box(10, 20, 13, 22), box(10, 20, 13, 22),
            {{"R", Imf::HALF, r}, {"G", Imf::HALF, g}, {"B", Imf::HALF, b}, {"A", Imf::HALF, a}}, Imf::PXR24_COMPRESSION,
            false, "rgbahalf");

    // Multipart: the first part is decoded.
    {
        const fs::path path = g_dir / "multipart.exr";
        const Imath::Box2i w0 = box(0, 0, 3, 2);
        const std::vector<ExrChannel> c0{{"R", Imf::HALF, r}, {"G", Imf::HALF, g}, {"B", Imf::HALF, b}};
        const std::vector<ExrChannel> c1{{"Y", Imf::FLOAT, g}};
        Imf::Header headers[2] = {exrHeader(w0, w0, c0, Imf::ZIP_COMPRESSION),
                                  exrHeader(w0, box(0, 0, 1, 1), c1, Imf::ZIP_COMPRESSION)};
        headers[0].setName("beauty");
        headers[0].setType(Imf::SCANLINEIMAGE);
        headers[1].setName("depth");
        headers[1].setType(Imf::SCANLINEIMAGE);
        {
            Imf::MultiPartOutputFile file(path.string().c_str(), headers, 2);
            std::vector<std::vector<char>> s0;
            std::vector<std::vector<char>> s1;
            Imf::OutputPart p0(file, 0);
            p0.setFrameBuffer(exrFrameBuffer(w0, c0, s0));
            p0.writePixels(3);
            Imf::OutputPart p1(file, 1);
            p1.setFrameBuffer(exrFrameBuffer(box(0, 0, 1, 1), c1, s1));
            p1.writePixels(2);
        }
        addCase("multipart.exr", "exr", readBytes(path), exrExpected(w0, w0, c0, false), "rgbahalf");
    }
    // Luminance/chroma (Imf::RgbaOutputFile WRITE_YC): chroma is subsampled, compare with a tolerance.
    {
        const fs::path path = g_dir / "luma_chroma.exr";
        const int w = 8;
        const int h = 8;
        std::vector<Imf::Rgba> pixels(static_cast<size_t>(w) * h);
        FloatImage expected;
        for (int y = 0; y < h; ++y)
        {
            auto& row = expected.emplace_back();
            for (int x = 0; x < w; ++x)
            {
                const float rv = 0.2f + 0.02f * x;
                const float gv = 0.5f;
                const float bv = 0.3f + 0.01f * y;
                pixels[static_cast<size_t>(y) * w + x] = Imf::Rgba(rv, gv, bv, 1.0f);
                row.push_back({rv, gv, bv, 1.0});
            }
        }
        {
            Imf::RgbaOutputFile file(path.string().c_str(), w, h, Imf::WRITE_YC);
            file.setFrameBuffer(pixels.data(), 1, w);
            file.writePixels(h);
        }
        addCase("luma_chroma.exr", "exr", readBytes(path), expected, "rgbahalf", {{"tolerance", 0.02}});
    }

    // "preview" attribute (embedded thumbnail): 3x2 RGBA8 preview of a 6x4 image, written next to the
    // pixels. Not in the manifest of expected pixels twice: same pixels as rgba_half_zip.exr.
    {
        Imf::Header h = exrHeader(box(0, 0, 5, 3), box(0, 0, 5, 3),
                                  {{"R", Imf::HALF, r}, {"G", Imf::HALF, g}, {"B", Imf::HALF, b}}, Imf::ZIP_COMPRESSION);
        Imf::PreviewImage preview(3, 2);
        for (unsigned y = 0; y < 2; ++y)
        {
            for (unsigned x = 0; x < 3; ++x)
            {
                preview.pixel(x, y) = Imf::PreviewRgba(static_cast<unsigned char>(10 + x * 50),
                                                       static_cast<unsigned char>(20 + y * 100), 30, 255);
            }
        }
        h.setPreviewImage(preview);
        // Standard attributes mapped to EXIF by the backend (metadata test of test_pro_backends).
        Imf::addOwner(h, "ExrOwner");
        Imf::addComments(h, "ExrComment");
        Imf::addCapDate(h, "2024:05:06 07:08:09");
        Imf::addAperture(h, 2.8f);
        Imf::addExpTime(h, 0.004f);
        Imf::addIsoSpeed(h, 400.0f);
        Imf::addLatitude(h, -33.5f);
        Imf::addLongitude(h, 151.25f);
        const fs::path path = g_dir / "preview.exr";
        std::vector<std::vector<char>> store;
        const auto window = box(0, 0, 5, 3);
        const std::vector<ExrChannel> channels{{"R", Imf::HALF, r}, {"G", Imf::HALF, g}, {"B", Imf::HALF, b}};
        Imf::OutputFile file(path.string().c_str(), h);
        file.setFrameBuffer(exrFrameBuffer(window, channels, store));
        file.writePixels(4);
    }

    // Corrupt or unsupported files.
    std::vector<uint8_t> junk{0x76, 0x2f, 0x31, 0x01, 0x02, 0x00, 0x00, 0x00};
    for (int i = 0; i < 200; ++i)
    {
        junk.push_back(static_cast<uint8_t>(i * 37));
    }
    addBad("junk.exr", "exr", junk);
    std::vector<uint8_t> deep = junk;
    deep[5] = 0x08; // version flags: non-image (deep data)
    addBad("deep_flag.exr", "exr", deep);
    {
        // Only layered channel names: not mapped (E_NOTIMPL).
        const fs::path path = g_dir / "layers_only.exr";
        const std::vector<ExrChannel> c{{"diffuse.R", Imf::HALF, r}, {"diffuse.G", Imf::HALF, g}};
        exrCaseFileOnly(path, box(0, 0, 2, 2), c);
        addBad("layers_only.exr", "exr", readBytes(path));
    }
}
// ---------------------------------------------------------------------------------------------
// JPEG 2000 (written with OpenJPEG's encoder)
// ---------------------------------------------------------------------------------------------

struct J2kComponent
{
    uint32_t prec;
    bool sgnd;
    uint32_t dx;
    uint32_t dy;
    bool alpha;
    std::function<int(uint32_t, uint32_t)> value; // component grid coordinates
};

std::vector<uint8_t> j2kEncode(const std::string& name, bool container, uint32_t w, uint32_t h,
                               const std::vector<J2kComponent>& comps, OPJ_COLOR_SPACE space, bool lossless,
                               const std::vector<uint8_t>& icc = {})
{
    std::vector<opj_image_cmptparm_t> params(comps.size());
    for (size_t i = 0; i < comps.size(); ++i)
    {
        auto& p = params[i];
        p = {};
        p.dx = comps[i].dx;
        p.dy = comps[i].dy;
        p.w = (w + comps[i].dx - 1) / comps[i].dx;
        p.h = (h + comps[i].dy - 1) / comps[i].dy;
        p.prec = comps[i].prec;
        p.sgnd = comps[i].sgnd ? 1 : 0;
    }
    opj_image_t* image = opj_image_create(static_cast<OPJ_UINT32>(comps.size()), params.data(), space);
    if (image == nullptr)
    {
        throw std::runtime_error("opj_image_create");
    }
    image->x0 = 0;
    image->y0 = 0;
    image->x1 = w;
    image->y1 = h;
    for (size_t i = 0; i < comps.size(); ++i)
    {
        auto& c = image->comps[i];
        c.alpha = comps[i].alpha ? 1 : 0;
        for (uint32_t y = 0; y < c.h; ++y)
        {
            for (uint32_t x = 0; x < c.w; ++x)
            {
                c.data[y * c.w + x] = comps[i].value(x, y);
            }
        }
    }
    std::vector<uint8_t> iccCopy = icc;
    if (!iccCopy.empty())
    {
        image->icc_profile_buf = iccCopy.data();
        image->icc_profile_len = static_cast<OPJ_UINT32>(iccCopy.size());
    }

    opj_cparameters_t cp{};
    opj_set_default_encoder_parameters(&cp);
    cp.tcp_numlayers = 1;
    cp.tcp_rates[0] = lossless ? 0.0f : 20.0f;
    cp.cp_disto_alloc = 1;
    cp.irreversible = lossless ? 0 : 1;
    cp.numresolution = 3;
    cp.tcp_mct = (comps.size() >= 3 && space == OPJ_CLRSPC_SRGB) ? 1 : 0;

    const fs::path path = g_dir / name;
    opj_codec_t* codec = opj_create_compress(container ? OPJ_CODEC_JP2 : OPJ_CODEC_J2K);
    opj_stream_t* stream = opj_stream_create_default_file_stream(path.string().c_str(), OPJ_FALSE);
    const bool ok = codec != nullptr && stream != nullptr && opj_setup_encoder(codec, &cp, image) &&
                    opj_start_compress(codec, image, stream) && opj_encode(codec, stream) &&
                    opj_end_compress(codec, stream);
    if (stream != nullptr)
    {
        opj_stream_destroy(stream);
    }
    if (codec != nullptr)
    {
        opj_destroy_codec(codec);
    }
    image->icc_profile_buf = nullptr; // ours, not OpenJPEG's
    image->icc_profile_len = 0;
    opj_image_destroy(image);
    if (!ok)
    {
        throw std::runtime_error("OpenJPEG could not encode " + name);
    }
    return readBytes(path);
}

double scaleTo(int64_t v, uint32_t prec, uint32_t outMax)
{
    const uint64_t max = (uint64_t{1} << prec) - 1;
    return static_cast<double>((static_cast<uint64_t>(std::clamp<int64_t>(v, 0, static_cast<int64_t>(max))) * outMax + max / 2) / max);
}

void j2kSamples()
{
    const uint32_t w = 13;
    const uint32_t h = 9;
    const auto r8 = [](uint32_t x, uint32_t y) { return static_cast<int>((x * 19 + y * 7) & 0xff); };
    const auto g8 = [](uint32_t x, uint32_t y) { return static_cast<int>((x * 3 + y * 29 + 40) & 0xff); };
    const auto b8 = [](uint32_t x, uint32_t y) { return static_cast<int>((255 - x * 11 - y) & 0xff); };
    const auto a8 = [](uint32_t x, uint32_t) { return static_cast<int>(x * 20); };

    const auto expected = [&](const std::vector<J2kComponent>& comps, bool gray, int alpha, uint32_t outMax) {
        FloatImage img;
        for (uint32_t y = 0; y < h; ++y)
        {
            auto& row = img.emplace_back();
            for (uint32_t x = 0; x < w; ++x)
            {
                std::array<double, 4> px{};
                const auto get = [&](size_t i) {
                    const auto& c = comps[i];
                    const int64_t off = c.sgnd ? (int64_t{1} << (c.prec - 1)) : 0;
                    return scaleTo(c.value(x / c.dx, y / c.dy) + off, c.prec, outMax);
                };
                for (int k = 0; k < 3; ++k)
                {
                    px[k] = get(gray ? 0 : static_cast<size_t>(k));
                }
                px[3] = alpha >= 0 ? get(static_cast<size_t>(alpha)) : outMax;
                row.push_back(px);
            }
        }
        return img;
    };

    {
        const std::vector<J2kComponent> c{{8, false, 1, 1, false, r8}, {8, false, 1, 1, false, g8}, {8, false, 1, 1, false, b8}};
        addCase("rgb8.jp2", "jp2", j2kEncode("rgb8.jp2", true, w, h, c, OPJ_CLRSPC_SRGB, true), expected(c, false, -1, 255),
                "bgra8");
    }
    {
        const std::vector<J2kComponent> c{{8, false, 1, 1, false, r8}, {8, false, 1, 1, false, g8},
                                          {8, false, 1, 1, false, b8}, {8, false, 1, 1, true, a8}};
        addCase("rgba8.jp2", "jp2", j2kEncode("rgba8.jp2", true, w, h, c, OPJ_CLRSPC_SRGB, true), expected(c, false, 3, 255),
                "bgra8");
    }
    {
        const std::vector<J2kComponent> c{{8, false, 1, 1, false, g8}};
        addCase("gray8.j2k", "j2k", j2kEncode("gray8.j2k", false, w, h, c, OPJ_CLRSPC_GRAY, true), expected(c, true, -1, 255),
                "bgra8");
    }
    {
        const std::vector<J2kComponent> c{{12, false, 1, 1, false, [](uint32_t x, uint32_t y) { return static_cast<int>(x * 300 + y * 17); }}};
        addCase("gray12.j2c", "j2k", j2kEncode("gray12.j2c", false, w, h, c, OPJ_CLRSPC_GRAY, true),
                expected(c, true, -1, 65535), "rgba16");
    }
    {
        const std::vector<J2kComponent> c{{8, true, 1, 1, false, [](uint32_t x, uint32_t y) { return static_cast<int>(x * 19) - 128 + static_cast<int>(y); }}};
        addCase("signed8.j2k", "j2k", j2kEncode("signed8.j2k", false, w, h, c, OPJ_CLRSPC_GRAY, true),
                expected(c, true, -1, 255), "bgra8");
    }
    {
        const auto big = [](int k) {
            return [k](uint32_t x, uint32_t y) { return static_cast<int>((x * 4999 + y * 1237 + k * 20011) & 0xffff); };
        };
        const std::vector<J2kComponent> c{{16, false, 1, 1, false, big(0)}, {16, false, 1, 1, false, big(1)},
                                          {16, false, 1, 1, false, big(2)}};
        addCase("rgb16.jpx", "jp2", j2kEncode("rgb16.jpx", true, w, h, c, OPJ_CLRSPC_SRGB, true),
                expected(c, false, -1, 65535), "rgba16");
    }
    {
        // Embedded ICC profile (JP2 colr method 2).
        char* root = nullptr;
        size_t rootLength = 0;
        const std::string systemRoot = (_dupenv_s(&root, &rootLength, "SystemRoot") == 0 && root != nullptr) ? root : "C:\\Windows";
        std::free(root);
        const fs::path profile = fs::path(systemRoot) /
                                 "System32/spool/drivers/color/sRGB Color Space Profile.icm";
        const std::vector<uint8_t> icc = readBytes(profile);
        if (icc.size() < 128)
        {
            throw std::runtime_error("sRGB profile not found: " + profile.string());
        }
        const std::vector<J2kComponent> c{{8, false, 1, 1, false, r8}, {8, false, 1, 1, false, g8}, {8, false, 1, 1, false, b8}};
        addCase("icc.jpf", "jp2", j2kEncode("icc.jpf", true, w, h, c, OPJ_CLRSPC_UNKNOWN, true, icc),
                expected(c, false, -1, 255), "bgra8", {{"icc", true}});
    }
    {
        // 4:2:0 codestream without color information: treated as sYCC (opj_decompress' guess).
        const int cb = 148;
        const int cr = 118;
        const auto luma = [](uint32_t x, uint32_t y) { return static_cast<int>(40 + x * 12 + y * 5); };
        const std::vector<J2kComponent> c{{8, false, 1, 1, false, luma},
                                          {8, false, 2, 2, false, [cb](uint32_t, uint32_t) { return cb; }},
                                          {8, false, 2, 2, false, [cr](uint32_t, uint32_t) { return cr; }}};
        FloatImage img;
        for (uint32_t y = 0; y < h; ++y)
        {
            auto& row = img.emplace_back();
            for (uint32_t x = 0; x < w; ++x)
            {
                const double yy = luma(x, y);
                const double rgb[3] = {yy + 1.402 * (cr - 128), yy - 0.344136 * (cb - 128) - 0.714136 * (cr - 128),
                                       yy + 1.772 * (cb - 128)};
                std::array<double, 4> px{0, 0, 0, 255};
                for (int k = 0; k < 3; ++k)
                {
                    px[k] = std::clamp(std::round(rgb[k]), 0.0, 255.0);
                }
                row.push_back(px);
            }
        }
        addCase("sycc420.jpc", "j2k", j2kEncode("sycc420.jpc", false, w, h, c, OPJ_CLRSPC_UNSPECIFIED, true), img, "bgra8",
                {{"tolerance", 1}});
    }
    {
        // Lossy (irreversible 9/7): close to the source.
        const auto smooth = [](int k) {
            return [k](uint32_t x, uint32_t y) { return static_cast<int>(60 + x * 8 + y * 6 + k * 30); };
        };
        const std::vector<J2kComponent> c{{8, false, 1, 1, false, smooth(0)}, {8, false, 1, 1, false, smooth(1)},
                                          {8, false, 1, 1, false, smooth(2)}};
        addCase("lossy.jp2", "jp2", j2kEncode("lossy.jp2", true, w, h, c, OPJ_CLRSPC_SRGB, false), expected(c, false, -1, 255),
                "bgra8", {{"tolerance", 16}});
    }

    // Corrupt files.
    std::vector<uint8_t> jp2Junk{0x00, 0x00, 0x00, 0x0C, 0x6A, 0x50, 0x20, 0x20, 0x0D, 0x0A, 0x87, 0x0A};
    std::vector<uint8_t> j2kJunk{0xFF, 0x4F, 0xFF, 0x51};
    for (int i = 0; i < 300; ++i)
    {
        jp2Junk.push_back(static_cast<uint8_t>(i * 13));
        j2kJunk.push_back(static_cast<uint8_t>(i * 7 + 1));
    }
    addBad("junk.jp2", "jp2", jp2Junk);
    addBad("junk.j2k", "j2k", j2kJunk);
    addBad("codestream_as_jp2.jp2", "jp2", readBytes(g_dir / "gray8.j2k"));
    addBad("jp2_as_codestream.j2k", "j2k", readBytes(g_dir / "rgb8.jp2"));
}
// ---------------------------------------------------------------------------------------------
// DPX (written from SMPTE 268M)
// ---------------------------------------------------------------------------------------------

struct DpxSpec
{
    bool bigEndian = true;
    uint32_t width = 0;
    uint32_t height = 0;
    uint8_t descriptor = 50; // 50 RGB, 51 RGBA, 52 ABGR, 6 luma
    uint8_t bits = 8;
    uint16_t packing = 1;
    uint16_t orientation = 0;
    uint32_t eolPadding = 0;
    uint16_t encoding = 0;
    uint32_t sign = 0;
};

class DpxWriter
{
  public:
    explicit DpxWriter(bool bigEndian) : m_big(bigEndian)
    {
    }
    void put32(std::vector<uint8_t>& out, size_t at, uint32_t v) const
    {
        for (int i = 0; i < 4; ++i)
        {
            out[at + i] = static_cast<uint8_t>(v >> (m_big ? 24 - 8 * i : 8 * i));
        }
    }
    void put16(std::vector<uint8_t>& out, size_t at, uint32_t v) const
    {
        out[at] = static_cast<uint8_t>(m_big ? v >> 8 : v);
        out[at + 1] = static_cast<uint8_t>(m_big ? v : v >> 8);
    }
    void append32(std::vector<uint8_t>& out, uint32_t v) const
    {
        out.resize(out.size() + 4);
        put32(out, out.size() - 4, v);
    }
    void append16(std::vector<uint8_t>& out, uint32_t v) const
    {
        out.resize(out.size() + 2);
        put16(out, out.size() - 2, v);
    }

  private:
    bool m_big;
};

uint32_t dpxChannels(uint8_t descriptor)
{
    return descriptor == 6 ? 1 : (descriptor == 50 ? 3 : 4);
}

// samples: per stored line, the samples in file order (left to right as stored).
std::vector<uint8_t> dpxFile(const DpxSpec& s, const std::vector<std::vector<uint32_t>>& lines)
{
    const DpxWriter w(s.bigEndian);
    std::vector<uint8_t> out(2048, 0);
    // Undefined fields are all ones (the generic header fields we do not set).
    std::fill(out.begin() + 660, out.begin() + 768, 0xFF);
    out[0] = s.bigEndian ? 'S' : 'X';
    out[1] = s.bigEndian ? 'D' : 'P';
    out[2] = s.bigEndian ? 'P' : 'D';
    out[3] = s.bigEndian ? 'X' : 'S';
    w.put32(out, 4, 2048);
    std::memcpy(&out[8], "V2.0", 4);
    w.put32(out, 24, 1664);
    w.put32(out, 28, 384);
    w.put32(out, 32, 0);
    w.put16(out, 768, s.orientation);
    w.put16(out, 770, 1);
    w.put32(out, 772, s.width);
    w.put32(out, 776, s.height);
    for (int element = 1; element < 8; ++element)
    {
        std::fill(out.begin() + 780 + element * 72, out.begin() + 780 + element * 72 + 72, 0xFF);
    }
    const size_t e = 780;
    w.put32(out, e + 0, s.sign);
    w.put32(out, e + 4, 0);
    w.put32(out, e + 12, (1u << s.bits) - 1);
    out[e + 20] = s.descriptor;
    out[e + 21] = 2; // linear
    out[e + 22] = 2; // linear
    out[e + 23] = s.bits;
    w.put16(out, e + 24, s.packing);
    w.put16(out, e + 26, s.encoding);
    w.put32(out, e + 28, 2048);
    w.put32(out, e + 32, s.eolPadding);
    w.put32(out, e + 36, 0);

    for (const auto& line : lines)
    {
        const size_t start = out.size();
        switch (s.bits)
        {
        case 8:
            for (uint32_t v : line)
            {
                out.push_back(static_cast<uint8_t>(v));
            }
            break;
        case 10:
            for (size_t i = 0; i < line.size(); i += 3)
            {
                uint32_t word = 0;
                for (size_t k = 0; k < 3; ++k)
                {
                    const uint32_t v = i + k < line.size() ? line[i + k] : 0;
                    word |= v << ((s.packing == 1 ? 22 : 20) - 10 * k);
                }
                w.append32(out, word);
            }
            break;
        case 12:
            for (uint32_t v : line)
            {
                w.append16(out, s.packing == 1 ? v << 4 : v);
            }
            break;
        default:
            for (uint32_t v : line)
            {
                w.append16(out, v);
            }
            break;
        }
        while ((out.size() - start) % 4 != 0)
        {
            out.push_back(0);
        }
        out.insert(out.end(), s.eolPadding, 0xEE);
    }
    w.put32(out, 16, static_cast<uint32_t>(out.size()));
    return out;
}

// Builds a test image, writes it with the given orientation and returns the expected pixels.
void dpxCase(const std::string& name, const DpxSpec& s)
{
    const uint32_t channels = dpxChannels(s.descriptor);
    const uint32_t max = (1u << s.bits) - 1;
    // Logical image: samples per pixel in file channel order.
    std::vector<std::vector<std::vector<uint32_t>>> image(s.height);
    for (uint32_t y = 0; y < s.height; ++y)
    {
        for (uint32_t x = 0; x < s.width; ++x)
        {
            std::vector<uint32_t> px;
            for (uint32_t c = 0; c < channels; ++c)
            {
                px.push_back(static_cast<uint32_t>((x * 977 + y * 331 + c * 4099 + 17) % (max + 1)));
            }
            image[y].push_back(px);
        }
    }
    std::vector<std::vector<uint32_t>> lines;
    for (uint32_t row = 0; row < s.height; ++row)
    {
        const uint32_t y = (s.orientation & 2) ? s.height - 1 - row : row;
        auto& line = lines.emplace_back();
        for (uint32_t col = 0; col < s.width; ++col)
        {
            const uint32_t x = (s.orientation & 1) ? s.width - 1 - col : col;
            line.insert(line.end(), image[y][x].begin(), image[y][x].end());
        }
    }
    const uint32_t outMax = s.bits == 8 ? 255 : 65535;
    const auto scale = [&](uint32_t v) { return static_cast<double>((static_cast<uint64_t>(v) * outMax + max / 2) / max); };
    FloatImage expected;
    for (uint32_t y = 0; y < s.height; ++y)
    {
        auto& row = expected.emplace_back();
        for (uint32_t x = 0; x < s.width; ++x)
        {
            const auto& p = image[y][x];
            std::array<uint32_t, 4> rgba{};
            switch (s.descriptor)
            {
            case 6:
                rgba = {p[0], p[0], p[0], max};
                break;
            case 50:
                rgba = {p[0], p[1], p[2], max};
                break;
            case 51:
                rgba = {p[0], p[1], p[2], p[3]};
                break;
            default:
                rgba = {p[3], p[2], p[1], p[0]};
                break;
            }
            row.push_back({scale(rgba[0]), scale(rgba[1]), scale(rgba[2]), scale(rgba[3])});
        }
    }
    addCase(name, "dpx", dpxFile(s, lines), expected, s.bits == 8 ? "bgra8" : "rgba16");
}

void dpxSamples()
{
    dpxCase("rgb8_be.dpx", {.bigEndian = true, .width = 7, .height = 3, .descriptor = 50, .bits = 8});
    dpxCase("rgb10a_be.dpx", {.bigEndian = true, .width = 5, .height = 3, .descriptor = 50, .bits = 10, .packing = 1});
    dpxCase("rgb10b_le.dpx", {.bigEndian = false, .width = 4, .height = 3, .descriptor = 50, .bits = 10, .packing = 2});
    dpxCase("rgba12a_be.dpx", {.bigEndian = true, .width = 3, .height = 2, .descriptor = 51, .bits = 12, .packing = 1});
    dpxCase("rgb12b_le.dpx", {.bigEndian = false, .width = 3, .height = 3, .descriptor = 50, .bits = 12, .packing = 2});
    dpxCase("rgba16_le.dpx", {.bigEndian = false, .width = 3, .height = 2, .descriptor = 51, .bits = 16, .packing = 0});
    dpxCase("abgr8_le.dpx", {.bigEndian = false, .width = 4, .height = 2, .descriptor = 52, .bits = 8});
    dpxCase("luma10.dpx", {.bigEndian = true, .width = 7, .height = 2, .descriptor = 6, .bits = 10, .packing = 1});
    dpxCase("orient1.dpx", {.bigEndian = true, .width = 5, .height = 3, .descriptor = 50, .bits = 8, .orientation = 1});
    dpxCase("orient2.dpx", {.bigEndian = true, .width = 5, .height = 3, .descriptor = 50, .bits = 10, .orientation = 2});
    dpxCase("orient3.dpx", {.bigEndian = false, .width = 5, .height = 3, .descriptor = 51, .bits = 16, .orientation = 3});
    dpxCase("eol_padding.dpx", {.bigEndian = true, .width = 3, .height = 3, .descriptor = 50, .bits = 16, .eolPadding = 8});

    // Unsupported or corrupt files.
    const auto badSpec = [](const std::string& name, DpxSpec s) {
        const uint32_t channels = dpxChannels(s.descriptor == 100 ? 50 : s.descriptor);
        std::vector<std::vector<uint32_t>> lines(s.height, std::vector<uint32_t>(s.width * channels, 1));
        addBad(name, "dpx", dpxFile(s, lines));
    };
    badSpec("float32.dpx", {.width = 2, .height = 2, .descriptor = 50, .bits = 32});
    badSpec("ycbcr422.dpx", {.width = 2, .height = 2, .descriptor = 100, .bits = 8});
    badSpec("rle.dpx", {.width = 2, .height = 2, .descriptor = 50, .bits = 8, .encoding = 1});
    badSpec("packed10.dpx", {.width = 3, .height = 2, .descriptor = 50, .bits = 10, .packing = 0});
    badSpec("signed.dpx", {.width = 2, .height = 2, .descriptor = 50, .bits = 8, .sign = 1});
    badSpec("transposed.dpx", {.width = 2, .height = 2, .descriptor = 50, .bits = 8, .orientation = 4});
    {
        std::vector<std::vector<uint32_t>> lines(2, std::vector<uint32_t>(6, 1));
        auto data = dpxFile({.width = 2, .height = 2, .descriptor = 50, .bits = 8}, lines);
        auto big = data;
        DpxWriter(true).put32(big, 772, 60000); // more pixels than the file holds
        DpxWriter(true).put32(big, 776, 60000);
        addBad("huge.dpx", "dpx", big);
        auto zero = data;
        DpxWriter(true).put32(zero, 772, 0);
        addBad("zero_width.dpx", "dpx", zero);
        auto offset = data;
        DpxWriter(true).put32(offset, 780 + 28, 0x7FFFFFFF); // data offset past the end
        addBad("bad_offset.dpx", "dpx", offset);
        auto bits = data;
        bits[780 + 23] = 11;
        addBad("bits11.dpx", "dpx", bits);
    }
}
} // namespace

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::println(stderr, "usage: make_pro_samples <output dir>");
        return 1;
    }
    try
    {
        g_dir = argv[1];
        fs::create_directories(g_dir);
        hdrSamples();
        exrSamples();
        j2kSamples();
        dpxSamples();
        std::ofstream manifest(g_dir / "manifest.json");
        manifest << json{{"cases", g_cases}, {"bad", g_bad}}.dump(1);
        if (!manifest)
        {
            throw std::runtime_error("cannot write manifest.json");
        }
        std::println("{} cases, {} corrupt files in {}", g_cases.size(), g_bad.size(), g_dir.string());
        return 0;
    }
    catch (const std::exception& e)
    {
        std::println(stderr, "error: {}", e.what());
        return 1;
    }
}

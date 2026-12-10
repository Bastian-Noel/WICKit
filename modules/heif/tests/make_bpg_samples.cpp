// Test sample generator for the BPG decoder of img_heif (built with the tests only, never shipped).
//
// Encodes small BPG files with the reference encoder (libbpg 0.9.8 bpgenc + its JCTVC HEVC encoder,
// overlay port ports/libbpg, MIT + BSD-3-Clause) from known pixels, through the same path as the
// bpgenc command line: a source PNG is written (zlib), then read by bpgenc's load_image() (libpng),
// which does the RGB -> colour space conversion. CMYK has no PNG input: its planes are filled
// directly. Writes <out>/manifest.json in the format of tests/e2e/test_web.py.
//
// Lossless RGB files decode exactly; lossless YCbCr/YCgCo files differ from the source by the
// rounding of the colour conversion only; subsampled files are compared with the source.
//
// Usage: make_bpg_samples <out dir> <icc profile file>

#include <libbpg/bpgenc_api.h>
#include <zlib.h>

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace
{

// RGBA samples of `bits` bits, rows top to bottom.
struct Picture
{
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<std::vector<std::array<uint32_t, 4>>> rows;
};

Picture makePicture(uint32_t w, uint32_t h, auto&& pixel)
{
    Picture p{w, h, {}};
    for (uint32_t y = 0; y < h; ++y)
    {
        auto& row = p.rows.emplace_back();
        for (uint32_t x = 0; x < w; ++x)
        {
            row.push_back(pixel(x, y));
        }
    }
    return p;
}

json rowsJson(const Picture& p)
{
    json rows = json::array();
    for (const auto& row : p.rows)
    {
        json r = json::array();
        for (const auto& px : row)
        {
            r.push_back({px[0], px[1], px[2], px[3]});
        }
        rows.push_back(r);
    }
    return rows;
}

void check(bool ok, const std::string& what)
{
    if (!ok)
    {
        throw std::runtime_error(what);
    }
}

std::vector<uint8_t> readFile(const fs::path& path)
{
    std::ifstream f(path, std::ios::binary);
    check(static_cast<bool>(f), "cannot read " + path.string());
    return {std::istreambuf_iterator<char>(f), {}};
}

void writeFile(const fs::path& path, const std::vector<uint8_t>& data)
{
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    check(static_cast<bool>(f), "cannot write " + path.string());
}

uint32_t to16(uint32_t v, uint32_t bits)
{
    const uint32_t max = (1u << bits) - 1;
    return (v * 65535u + max / 2) / max;
}

Picture expected16(const Picture& p, uint32_t bits)
{
    Picture e = p;
    for (auto& row : e.rows)
    {
        for (auto& px : row)
        {
            for (auto& v : px)
            {
                v = to16(v, bits);
            }
        }
    }
    return e;
}

Picture opaque(const Picture& p)
{
    Picture o = p;
    for (auto& row : o.rows)
    {
        for (auto& px : row)
        {
            px[3] = 255;
        }
    }
    return o;
}

// PNG with `channels` (1 gray, 2 gray + alpha, 3 RGB, 4 RGBA) samples of `bits` bits (8, or more:
// stored as 16-bit samples rescaled from `bits`). Written directly with zlib (no libpng setjmp).
void writePng(const fs::path& path, const Picture& p, int channels, uint32_t bits)
{
    const int depth = bits > 8 ? 16 : 8;
    const uint8_t types[] = {0, 0, 4, 2, 6}; // gray, gray + alpha, RGB, RGBA
    std::vector<uint8_t> raw;
    for (uint32_t y = 0; y < p.height; ++y)
    {
        raw.push_back(0); // filter: none
        for (uint32_t x = 0; x < p.width; ++x)
        {
            const auto& px = p.rows[y][x];
            const uint32_t samples[4][4] = {{px[0]}, {px[0], px[3]}, {px[0], px[1], px[2]}, {px[0], px[1], px[2], px[3]}};
            for (int c = 0; c < channels; ++c)
            {
                const uint32_t v = samples[channels - 1][c];
                if (depth == 16)
                {
                    const uint32_t v16 = to16(v, bits);
                    raw.push_back(static_cast<uint8_t>(v16 >> 8)); // PNG: big endian
                    raw.push_back(static_cast<uint8_t>(v16 & 0xFF));
                }
                else
                {
                    raw.push_back(static_cast<uint8_t>(v));
                }
            }
        }
    }
    uLongf packedSize = compressBound(static_cast<uLong>(raw.size()));
    std::vector<uint8_t> packed(packedSize);
    check(compress2(packed.data(), &packedSize, raw.data(), static_cast<uLong>(raw.size()), 9) == Z_OK, "zlib");
    packed.resize(packedSize);

    std::vector<uint8_t> file = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    auto be32 = [](std::vector<uint8_t>& v, uint32_t n) {
        for (int shift = 24; shift >= 0; shift -= 8)
        {
            v.push_back(static_cast<uint8_t>(n >> shift));
        }
    };
    auto chunk = [&](const char* type, const std::vector<uint8_t>& data) {
        be32(file, static_cast<uint32_t>(data.size()));
        std::vector<uint8_t> body(type, type + 4);
        body.insert(body.end(), data.begin(), data.end());
        file.insert(file.end(), body.begin(), body.end());
        be32(file, static_cast<uint32_t>(crc32(0, body.data(), static_cast<uInt>(body.size()))));
    };
    std::vector<uint8_t> ihdr;
    be32(ihdr, p.width);
    be32(ihdr, p.height);
    ihdr.insert(ihdr.end(), {static_cast<uint8_t>(depth), types[channels], 0, 0, 0}); // deflate, adaptive, no interlace
    chunk("IHDR", ihdr);
    chunk("IDAT", packed);
    chunk("IEND", {});
    writeFile(path, file);
}

struct Options
{
    BPGColorSpaceEnum colorSpace = BPG_CS_RGB;
    BPGImageFormatEnum chroma = BPG_FORMAT_444;
    uint32_t bits = 8;
    int channels = 4;
    bool lossless = true;
    int qp = 20;
    bool limited = false;
    bool premultiplied = false;
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> extensions; // tag, payload
};

int collect(void* opaque, const uint8_t* buf, int len)
{
    auto* out = static_cast<std::vector<uint8_t>*>(opaque);
    out->insert(out->end(), buf, buf + len);
    return len;
}

BPGMetaData* metadata(const Options& o)
{
    BPGMetaData* first = nullptr;
    BPGMetaData** last = &first;
    for (const auto& [tag, payload] : o.extensions)
    {
        BPGMetaData* md = bpg_md_alloc(tag);
        md->buf_len = static_cast<int>(payload.size());
        md->buf = static_cast<uint8_t*>(std::malloc(payload.size()));
        std::memcpy(md->buf, payload.data(), payload.size());
        *last = md;
        last = &md->next;
    }
    return first;
}

BPGEncoderContext* openEncoder(const Options& o, bool animated, BPGEncoderParameters*& params)
{
    params = bpg_encoder_param_alloc();
    params->lossless = o.lossless ? 1 : 0;
    params->qp = o.qp;
    params->preferred_chroma_format = o.chroma;
    params->encoder_type = HEVC_ENCODER_JCTVC;
    params->animated = animated ? 1 : 0;
    params->frame_delay_num = 1;
    params->frame_delay_den = 10;
    BPGEncoderContext* enc = bpg_encoder_open(params);
    check(enc != nullptr, "bpg_encoder_open");
    return enc;
}

// One file from one or more frames (more than one: animation), through a source PNG.
std::vector<uint8_t> encode(const fs::path& work, const std::vector<Picture>& frames, const Options& o)
{
    std::vector<uint8_t> out;
    BPGEncoderParameters* params = nullptr;
    const bool animated = frames.size() > 1;
    BPGEncoderContext* enc = openEncoder(o, animated, params);
    bool first = true;
    for (const Picture& p : frames)
    {
        const fs::path png = work / "source.png";
        writePng(png, p, o.channels, o.bits);
        BPGMetaData* fromPng = nullptr;
        Image* img = load_image(&fromPng, png.string().c_str(), o.colorSpace, static_cast<int>(o.bits), o.limited ? 1 : 0,
                                o.premultiplied ? 1 : 0);
        check(img != nullptr, "load_image");
        bpg_md_free(fromPng);
        if (first)
        {
            bpg_encoder_set_extension_data(enc, metadata(o));
            first = false;
        }
        check(bpg_encoder_encode(enc, img, &collect, &out) == 0, "bpg_encoder_encode");
        image_free(img);
    }
    if (animated)
    {
        check(bpg_encoder_encode(enc, nullptr, &collect, &out) == 0, "bpg_encoder_encode (end)");
    }
    bpg_encoder_close(enc);
    bpg_encoder_param_free(params);
    fs::remove(work / "source.png");
    return out;
}

// CMYK: R, G, B planes hold 1 - C, 1 - M, 1 - Y and the extra plane W = 1 - K (BPG spec 3.2);
// `p` gives R, G, B, W. Lossless 4:4:4, RGB colour space, 8 bits.
std::vector<uint8_t> encodeCmyk(const Picture& p)
{
    Options o;
    BPGEncoderParameters* params = nullptr;
    BPGEncoderContext* enc = openEncoder(o, false, params);
    Image* img = image_alloc(static_cast<int>(p.width), static_cast<int>(p.height), BPG_FORMAT_444, 1, BPG_CS_RGB, 8);
    img->has_w_plane = 1;
    img->limited_range = 0;
    img->premultiplied_alpha = 0;
    // Planes: G (Y), B (Cb), R (Cr), W; 16-bit samples before encoding (pixel_shift 1).
    const int source[4] = {1, 2, 0, 3};
    for (int c = 0; c < 4; ++c)
    {
        for (uint32_t y = 0; y < p.height; ++y)
        {
            auto* row = reinterpret_cast<uint16_t*>(img->data[c] + static_cast<size_t>(img->linesize[c]) * y);
            for (uint32_t x = 0; x < p.width; ++x)
            {
                row[x] = static_cast<uint16_t>(p.rows[y][x][source[c]]);
            }
        }
    }
    std::vector<uint8_t> out;
    check(bpg_encoder_encode(enc, img, &collect, &out) == 0, "bpg_encoder_encode (CMYK)");
    image_free(img);
    bpg_encoder_close(enc);
    bpg_encoder_param_free(params);
    return out;
}

// The 3x2 picture of the other tests: every alpha level, including fully transparent.
const Picture kPic = makePicture(3, 2, [](uint32_t x, uint32_t y) {
    static const std::array<uint32_t, 4> px[2][3] = {
        {{255, 0, 0, 255}, {0, 255, 0, 128}, {0, 0, 255, 0}},
        {{10, 20, 30, 255}, {200, 210, 220, 64}, {255, 255, 255, 255}},
    };
    return px[y][x];
});

Picture gradient(uint32_t w, uint32_t h)
{
    return makePicture(w, h, [&](uint32_t x, uint32_t y) {
        return std::array<uint32_t, 4>{40 + 175 * x / (w - 1), 40 + 175 * y / (h - 1), 215 - 175 * x / (w - 1), 255};
    });
}

} // namespace

int main(int argc, char** argv)
try
{
    if (argc != 3)
    {
        std::fputs("usage: make_bpg_samples <out dir> <icc profile>\n", stderr);
        return 2;
    }
    const fs::path out = argv[1];
    fs::create_directories(out);
    const auto icc = readFile(argv[2]);
    json cases = json::array();

    auto add = [&](const std::string& name, const std::vector<uint8_t>& data, const std::vector<Picture>& expected,
                   uint32_t depth, json extra = json::object()) {
        writeFile(out / name, data);
        json c = {{"name", name}, {"format", "bpg"}, {"depth", depth}};
        json frames = json::array();
        for (const auto& f : expected)
        {
            frames.push_back(rowsJson(f));
        }
        c["frames"] = frames;
        c.update(extra);
        cases.push_back(c);
    };
    // Lossy (or subsampled) file: compared with the source only.
    auto addApprox = [&](const std::string& name, const std::vector<uint8_t>& data, const Picture& source, int limit) {
        writeFile(out / name, data);
        cases.push_back({{"name", name},
                         {"format", "bpg"},
                         {"depth", 8},
                         {"frames", json::array()},
                         {"size", {source.width, source.height}},
                         {"source", rowsJson(source)},
                         {"source_tolerance", limit}});
    };

    // Lossless RGB (G, B, R planes): exact.
    add("rgb_alpha.bpg", encode(out, {kPic}, {}), {kPic}, 8, {{"pixel_format", "32bpp BGRA"}});
    {
        Options o;
        o.channels = 3;
        add("rgb_opaque.bpg", encode(out, {opaque(kPic)}, o), {opaque(kPic)}, 8);
        o.extensions.push_back({2u, icc});
        add("icc.bpg", encode(out, {opaque(kPic)}, o), {opaque(kPic)}, 8, {{"icc", true}});
    }
    for (const uint32_t bits : {9u, 10u, 12u})
    {
        const uint32_t max = (1u << bits) - 1;
        const Picture p = makePicture(3, 2, [&](uint32_t x, uint32_t y) {
            return std::array<uint32_t, 4>{max * x / 2, max - 7 * y - 1, (37 * (x + 3 * y) + 5) % (max + 1), x == 1 ? max / 3 : max};
        });
        Options o;
        o.bits = bits;
        // 16-bit output: libbpg's fixed-point scaling may differ from exact rounding by 1.
        add("rgb" + std::to_string(bits) + ".bpg", encode(out, {p}, o), {expected16(p, bits)}, 16,
            {{"pixel_format", "64bpp RGBA"}, {"tolerance", 1}});
    }
    {
        const Picture gray = makePicture(3, 2, [](uint32_t x, uint32_t y) {
            const uint32_t v = 40 * x + 100 * y + 7;
            return std::array<uint32_t, 4>{v, v, v, 255};
        });
        Options o;
        o.colorSpace = BPG_CS_YCbCr;
        o.channels = 1;
        add("gray.bpg", encode(out, {gray}, o), {gray}, 8);
        // Gray + alpha, 10 bits.
        const Picture ga = makePicture(3, 2, [](uint32_t x, uint32_t y) {
            const uint32_t v = 300 * x + 200 * y + 11;
            return std::array<uint32_t, 4>{v, v, v, 1023 - 400 * x};
        });
        o.channels = 2;
        o.bits = 10;
        add("gray_alpha10.bpg", encode(out, {ga}, o), {expected16(ga, 10)}, 16, {{"tolerance", 1}});
    }
    // Lossless 4:4:4 in the other colour spaces: only the colour conversion rounding remains.
    {
        const Picture p = makePicture(5, 4, [](uint32_t x, uint32_t y) {
            return std::array<uint32_t, 4>{30 + 50 * x, 200 - 40 * y, 60 + 25 * (x + y), 255};
        });
        struct Space
        {
            const char* name;
            BPGColorSpaceEnum space;
            bool limited;
            int tolerance;
        };
        for (const Space& s : {Space{"ycbcr601", BPG_CS_YCbCr, false, 2}, Space{"ycbcr709", BPG_CS_YCbCr_BT709, false, 2},
                               Space{"ycbcr2020", BPG_CS_YCbCr_BT2020, false, 2}, Space{"ycgco", BPG_CS_YCgCo, false, 2},
                               Space{"ycbcr601_limited", BPG_CS_YCbCr, true, 3}, Space{"rgb_limited", BPG_CS_RGB, true, 2}})
        {
            Options o;
            o.colorSpace = s.space;
            o.limited = s.limited;
            o.channels = 3;
            add(std::string(s.name) + ".bpg", encode(out, {p}, o), {p}, 8, {{"tolerance", s.tolerance}});
        }
    }
    {
        // Larger lossless pictures (several coding blocks). bpgenc's lossless mode uses implicit
        // RDPCM with transquant bypass, where H.265 disables the intra boundary filters
        // (disableIntraBoundaryFilter): libavcodec needs the overlay patch
        // ports/ffmpeg/0100-hevc-disable-intra-boundary-filter.patch for these two to decode exactly
        // (without it, ycbcr_large differs by up to 15).
        const Picture g = gradient(33, 25);
        Options o;
        o.channels = 3;
        add("rgb_large.bpg", encode(out, {g}, o), {g}, 8);
        o.colorSpace = BPG_CS_YCbCr;
        add("ycbcr_large.bpg", encode(out, {g}, o), {g}, 8, {{"tolerance", 2}});
    }
    // Chroma subsampling (near-lossless qp 4, then qp 22), JPEG and
    // MPEG2 chroma positions; odd sizes exercise the cropping of the padded HEVC picture.
    {
        const Picture g = gradient(33, 25);
        struct Sub
        {
            const char* name;
            BPGImageFormatEnum chroma;
        };
        for (const Sub& s : {Sub{"420", BPG_FORMAT_420}, Sub{"422", BPG_FORMAT_422}, Sub{"420_video", BPG_FORMAT_420_VIDEO},
                             Sub{"422_video", BPG_FORMAT_422_VIDEO}})
        {
            Options o;
            o.colorSpace = BPG_CS_YCbCr;
            o.chroma = s.chroma;
            o.channels = 3;
            o.lossless = false;
            o.qp = 4;
            addApprox(std::string("sub") + s.name + ".bpg", encode(out, {g}, o), g, 6);
            o.qp = 22;
            addApprox(std::string("lossy") + s.name + ".bpg", encode(out, {g}, o), g, 24);
        }
    }
    {
        // Premultiplied alpha: the decoder returns straight alpha; precision lost at low alpha.
        const Picture p = makePicture(3, 2, [](uint32_t x, uint32_t y) {
            return std::array<uint32_t, 4>{200, 100 + 50 * x, 30 * y + 10, 255 - 60 * x - 30 * y};
        });
        Options o;
        o.premultiplied = true;
        add("premultiplied.bpg", encode(out, {p}, o), {p}, 8, {{"tolerance", 3}});
    }
    {
        // CMYK: sRGB = (R, G, B) * W.
        const Picture rgbw = makePicture(3, 2, [](uint32_t x, uint32_t y) {
            return std::array<uint32_t, 4>{255 - 40 * x, 128 + 60 * y, 30 * x + 20, y == 0 ? 255u : 100 + 70 * x};
        });
        const Picture expected = makePicture(3, 2, [&](uint32_t x, uint32_t y) {
            const auto& s = rgbw.rows[y][x];
            auto mul = [&](uint32_t v) { return (v * s[3] + 127) / 255; };
            return std::array<uint32_t, 4>{mul(s[0]), mul(s[1]), mul(s[2]), 255};
        });
        add("cmyk.bpg", encodeCmyk(rgbw), {expected}, 8);
    }
    {
        // Animation: 3 frames (P frames after the first), alpha.
        std::vector<Picture> frames;
        for (uint32_t f = 0; f < 3; ++f)
        {
            frames.push_back(makePicture(4, 3, [&](uint32_t x, uint32_t y) {
                return std::array<uint32_t, 4>{(60 * f + 20 * x) % 256, 40 * y + 10 * f, 200 - 30 * x, f == 1 ? 128u : 255u};
            }));
        }
        add("animated.bpg", encode(out, frames, {}), frames, 8);
    }
    {
        // Thumbnail extension (tag 4): a smaller BPG inside the file.
        Options t;
        t.channels = 3;
        const auto thumb = encode(out, {gradient(8, 6)}, t);
        Options o;
        o.channels = 3;
        o.extensions.push_back({4u, thumb});
        const Picture g = gradient(16, 12);
        add("thumbnail.bpg", encode(out, {g}, o), {g}, 8, {{"thumbnail", "8x6"}});
    }

    const std::string text = json{{"cases", cases}}.dump(1);
    writeFile(out / "manifest.json", std::vector<uint8_t>(text.begin(), text.end()));
    std::printf("%zu samples written to %s\n", cases.size(), out.string().c_str());
    return 0;
}
catch (const std::exception& e)
{
    std::fprintf(stderr, "make_bpg_samples: %s\n", e.what());
    return 1;
}

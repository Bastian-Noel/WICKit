// Test sample generator for img_heif (built with the tests only, never shipped).
//
// Encodes small AVIF files with libavif + aom, and HEIC files with libheif + its x265 encoder plugin
// (heif-x265.dll, GPL: copied next to this tool only, never next to img_heif.dll), from known
// pixels, and writes <out>/manifest.json in
// the format of tests/e2e/test_web.py: expected decoded frames (rows of RGBA samples of `depth`
// bits, already rotated), or, for lossy files, the source pixels and a tolerance.
// Lossless files use 4:4:4 with the identity matrix, so the decoded RGB is exact.
//
// Usage: make_heif_samples <out dir> <icc profile file>

#include <windows.h>

#include <avif/avif.h>
#include <libheif/heif.h>

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <cstdio>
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

void checkAvif(avifResult r, const char* what)
{
    check(r == AVIF_RESULT_OK, std::string(what) + ": " + avifResultToString(r));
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

// The decoder output for `bits`-bit samples: 8 bits stay 8, more are rescaled to 16 bits.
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

// 90 degrees counter-clockwise (irot angle 1).
Picture rotate90ccw(const Picture& p)
{
    return makePicture(p.height, p.width, [&](uint32_t x, uint32_t y) { return p.rows[x][p.width - 1 - y]; });
}

struct Options
{
    uint32_t bits = 8;
    avifPixelFormat yuv = AVIF_PIXEL_FORMAT_YUV444;
    bool lossless = true;
    int quality = 60;
    bool alpha = true;
    bool premultiplied = false;
    int irot = -1; // -1: none
    const std::vector<uint8_t>* icc = nullptr;
};

avifImage* makeAvifImage(const Picture& p, const Options& o)
{
    avifImage* image = avifImageCreate(p.width, p.height, o.bits, o.yuv);
    check(image != nullptr, "avifImageCreate");
    image->yuvRange = AVIF_RANGE_FULL;
    if (o.lossless && o.yuv == AVIF_PIXEL_FORMAT_YUV444)
    {
        image->matrixCoefficients = AVIF_MATRIX_COEFFICIENTS_IDENTITY;
    }
    image->alphaPremultiplied = o.premultiplied ? AVIF_TRUE : AVIF_FALSE;
    if (o.irot >= 0)
    {
        image->transformFlags |= AVIF_TRANSFORM_IROT;
        image->irot.angle = static_cast<uint8_t>(o.irot);
    }
    if (o.icc)
    {
        checkAvif(avifImageSetProfileICC(image, o.icc->data(), o.icc->size()), "avifImageSetProfileICC");
    }

    avifRGBImage rgb;
    avifRGBImageSetDefaults(&rgb, image);
    rgb.format = o.alpha ? AVIF_RGB_FORMAT_RGBA : AVIF_RGB_FORMAT_RGB;
    rgb.depth = o.bits;
    checkAvif(avifRGBImageAllocatePixels(&rgb), "avifRGBImageAllocatePixels");
    const uint32_t channels = o.alpha ? 4 : 3;
    for (uint32_t y = 0; y < p.height; ++y)
    {
        for (uint32_t x = 0; x < p.width; ++x)
        {
            for (uint32_t c = 0; c < channels; ++c)
            {
                const uint32_t v = p.rows[y][x][c];
                if (o.bits > 8)
                {
                    reinterpret_cast<uint16_t*>(rgb.pixels + y * rgb.rowBytes)[x * channels + c] = static_cast<uint16_t>(v);
                }
                else
                {
                    rgb.pixels[y * rgb.rowBytes + x * channels + c] = static_cast<uint8_t>(v);
                }
            }
        }
    }
    checkAvif(avifImageRGBToYUV(image, &rgb), "avifImageRGBToYUV");
    avifRGBImageFreePixels(&rgb);
    return image;
}

std::vector<uint8_t> encode(const Picture& p, const Options& o)
{
    avifImage* image = makeAvifImage(p, o);

    avifEncoder* encoder = avifEncoderCreate();
    check(encoder != nullptr, "avifEncoderCreate");
    encoder->codecChoice = AVIF_CODEC_CHOICE_AOM;
    encoder->speed = 8;
    encoder->maxThreads = 1;
    encoder->quality = o.lossless ? AVIF_QUALITY_LOSSLESS : o.quality;
    encoder->qualityAlpha = o.lossless ? AVIF_QUALITY_LOSSLESS : o.quality;
    avifRWData out = AVIF_DATA_EMPTY;
    const avifResult r = avifEncoderWrite(encoder, image, &out);
    std::vector<uint8_t> bytes(out.data, out.data + out.size);
    avifRWDataFree(&out);
    avifEncoderDestroy(encoder);
    avifImageDestroy(image);
    checkAvif(r, "avifEncoderWrite");
    return bytes;
}

// Picture cut into a grid of tileSide x tileSide cells (the size must be a multiple of it), lossy 4:2:0.
Picture subPicture(const Picture& p, uint32_t x0, uint32_t y0, uint32_t w, uint32_t h)
{
    return makePicture(w, h, [&](uint32_t x, uint32_t y) { return p.rows[y0 + y][x0 + x]; });
}

std::vector<uint8_t> encodeAvifGrid(const Picture& p, uint32_t tileSide, int quality)
{
    check(p.width % tileSide == 0 && p.height % tileSide == 0, "grid size");
    Options o;
    o.lossless = false;
    o.yuv = AVIF_PIXEL_FORMAT_YUV420;
    o.alpha = false;
    o.quality = quality;
    const uint32_t cols = p.width / tileSide;
    const uint32_t rows = p.height / tileSide;
    std::vector<avifImage*> cells;
    for (uint32_t r = 0; r < rows; ++r)
    {
        for (uint32_t c = 0; c < cols; ++c)
        {
            cells.push_back(makeAvifImage(subPicture(p, c * tileSide, r * tileSide, tileSide, tileSide), o));
        }
    }
    avifEncoder* encoder = avifEncoderCreate();
    check(encoder != nullptr, "avifEncoderCreate");
    encoder->codecChoice = AVIF_CODEC_CHOICE_AOM;
    encoder->speed = 9;
    encoder->maxThreads = 4;
    encoder->quality = quality;
    avifResult r = avifEncoderAddImageGrid(encoder, cols, rows, cells.data(), AVIF_ADD_IMAGE_FLAG_SINGLE);
    avifRWData out = AVIF_DATA_EMPTY;
    if (r == AVIF_RESULT_OK)
    {
        r = avifEncoderFinish(encoder, &out);
    }
    std::vector<uint8_t> bytes(out.data, out.data + out.size);
    avifRWDataFree(&out);
    avifEncoderDestroy(encoder);
    for (avifImage* cell : cells)
    {
        avifImageDestroy(cell);
    }
    checkAvif(r, "avifEncoderAddImageGrid / Finish");
    return bytes;
}

// ------------------------------------------------------------------------------------ HEIC

void checkHeif(heif_error e, const char* what)
{
    check(e.code == heif_error_Ok, std::string(what) + ": " + (e.message ? e.message : "?"));
}

// Loads heif-x265.dll from this executable's folder (libheif was initialized by the caller).
void loadX265Plugin()
{
    char path[MAX_PATH];
    const DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    check(n > 0 && n < MAX_PATH, "GetModuleFileNameA");
    std::string plugin(path, n);
    plugin = plugin.substr(0, plugin.find_last_of('\\') + 1) + "heif-x265.dll";
    const heif_plugin_info* info = nullptr;
    checkHeif(heif_load_plugin(plugin.c_str(), &info), "heif_load_plugin(heif-x265.dll)");
}

struct HeicOptions
{
    uint32_t bits = 8;
    bool alpha = true;
    bool lossless = true; // 4:4:4, RGB (GBR) matrix, full range: exact
    int quality = 60;
};

heif_image* makeHeifImage(const Picture& p, const HeicOptions& o)
{
    const bool deep = o.bits > 8;
    const heif_chroma chroma = o.alpha ? (deep ? heif_chroma_interleaved_RRGGBBAA_LE : heif_chroma_interleaved_RGBA)
                                       : (deep ? heif_chroma_interleaved_RRGGBB_LE : heif_chroma_interleaved_RGB);
    heif_image* image = nullptr;
    checkHeif(heif_image_create(static_cast<int>(p.width), static_cast<int>(p.height), heif_colorspace_RGB, chroma, &image),
              "heif_image_create");
    checkHeif(heif_image_add_plane(image, heif_channel_interleaved, static_cast<int>(p.width), static_cast<int>(p.height),
                                   static_cast<int>(o.bits)),
              "heif_image_add_plane");
    size_t stride = 0;
    uint8_t* plane = heif_image_get_plane2(image, heif_channel_interleaved, &stride);
    check(plane != nullptr, "heif_image_get_plane2");
    const uint32_t channels = o.alpha ? 4 : 3;
    for (uint32_t y = 0; y < p.height; ++y)
    {
        for (uint32_t x = 0; x < p.width; ++x)
        {
            for (uint32_t c = 0; c < channels; ++c)
            {
                const uint32_t v = p.rows[y][x][c];
                if (deep)
                {
                    uint8_t* d = plane + y * stride + (x * channels + c) * 2;
                    d[0] = static_cast<uint8_t>(v & 0xFF);
                    d[1] = static_cast<uint8_t>(v >> 8);
                }
                else
                {
                    plane[y * stride + x * channels + c] = static_cast<uint8_t>(v);
                }
            }
        }
    }
    return image;
}

std::vector<uint8_t> encodeHeic(const Picture& p, const HeicOptions& o)
{
    heif_image* image = makeHeifImage(p, o);

    heif_context* ctx = heif_context_alloc();
    heif_encoder* encoder = nullptr;
    checkHeif(heif_context_get_encoder_for_format(ctx, heif_compression_HEVC, &encoder), "x265 encoder");
    heif_encoding_options* options = heif_encoding_options_alloc();
    heif_color_profile_nclx* nclx = heif_nclx_color_profile_alloc();
    if (o.lossless)
    {
        checkHeif(heif_encoder_set_lossless(encoder, 1), "heif_encoder_set_lossless");
        checkHeif(heif_encoder_set_parameter_string(encoder, "chroma", "444"), "chroma 444");
        checkHeif(heif_nclx_color_profile_set_matrix_coefficients(nclx, heif_matrix_coefficients_RGB_GBR), "nclx matrix");
        nclx->full_range_flag = 1;
        options->output_nclx_profile = nclx;
    }
    else
    {
        checkHeif(heif_encoder_set_lossy_quality(encoder, o.quality), "heif_encoder_set_lossy_quality");
    }
    checkHeif(heif_context_encode_image(ctx, image, encoder, options, nullptr), "heif_context_encode_image");

    std::vector<uint8_t> bytes;
    heif_writer writer{};
    writer.writer_api_version = 1;
    writer.write = [](heif_context*, const void* data, size_t size, void* user) -> heif_error {
        auto* out = static_cast<std::vector<uint8_t>*>(user);
        const auto* b = static_cast<const uint8_t*>(data);
        out->insert(out->end(), b, b + size);
        return heif_error{heif_error_Ok, heif_suberror_Unspecified, "ok"};
    };
    checkHeif(heif_context_write(ctx, &writer, &bytes), "heif_context_write");

    options->output_nclx_profile = nullptr;
    heif_nclx_color_profile_free(nclx);
    heif_encoding_options_free(options);
    heif_encoder_release(encoder);
    heif_context_free(ctx);
    heif_image_release(image);
    return bytes;
}

std::vector<uint8_t> encodeHeicGrid(const Picture& p, uint32_t tileSide, int quality)
{
    check(p.width % tileSide == 0 && p.height % tileSide == 0, "grid size");
    HeicOptions o;
    o.lossless = false;
    o.alpha = false;
    const uint32_t cols = p.width / tileSide;
    const uint32_t rows = p.height / tileSide;
    std::vector<heif_image*> tiles;
    for (uint32_t r = 0; r < rows; ++r)
    {
        for (uint32_t c = 0; c < cols; ++c)
        {
            tiles.push_back(makeHeifImage(subPicture(p, c * tileSide, r * tileSide, tileSide, tileSide), o));
        }
    }
    heif_context* ctx = heif_context_alloc();
    heif_encoder* encoder = nullptr;
    checkHeif(heif_context_get_encoder_for_format(ctx, heif_compression_HEVC, &encoder), "x265 encoder");
    checkHeif(heif_encoder_set_lossy_quality(encoder, quality), "heif_encoder_set_lossy_quality");
    heif_encoding_options* options = heif_encoding_options_alloc();
    heif_image_handle* handle = nullptr;
    checkHeif(heif_context_encode_grid(ctx, tiles.data(), static_cast<uint16_t>(cols), static_cast<uint16_t>(rows), encoder,
                                       options, &handle),
              "heif_context_encode_grid");
    std::vector<uint8_t> bytes;
    heif_writer writer{};
    writer.writer_api_version = 1;
    writer.write = [](heif_context*, const void* data, size_t size, void* user) -> heif_error {
        auto* out = static_cast<std::vector<uint8_t>*>(user);
        const auto* b = static_cast<const uint8_t*>(data);
        out->insert(out->end(), b, b + size);
        return heif_error{heif_error_Ok, heif_suberror_Unspecified, "ok"};
    };
    checkHeif(heif_context_write(ctx, &writer, &bytes), "heif_context_write");
    heif_image_handle_release(handle);
    heif_encoding_options_free(options);
    heif_encoder_release(encoder);
    heif_context_free(ctx);
    for (heif_image* t : tiles)
    {
        heif_image_release(t);
    }
    return bytes;
}

// The 3x2 picture of the other tests: every alpha level, including fully transparent.
const Picture kPic = makePicture(3, 2, [](uint32_t x, uint32_t y) {
    static const std::array<uint32_t, 4> px[2][3] = {
        {{255, 0, 0, 255}, {0, 255, 0, 128}, {0, 0, 255, 0}},
        {{10, 20, 30, 255}, {200, 210, 220, 64}, {255, 255, 255, 255}},
    };
    return px[y][x];
});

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
    const bool big = argc == 4 && std::string(argv[3]) == "--big";
    if (argc != 3 && !big)
    {
        std::fputs("usage: make_heif_samples <out dir> <icc profile> [--big]\n", stderr);
        return 2;
    }
    const fs::path out = argv[1];
    fs::create_directories(out);
    if (big)
    {
        // Timing samples (not used by the tests): 4096 x 3072, 512 px tiles, a textured gradient.
        const Picture g = makePicture(4096, 3072, [](uint32_t x, uint32_t y) {
            const uint32_t n = (x * 2654435761u ^ y * 40503u) >> 27; // 0..31 of noise
            return std::array<uint32_t, 4>{(40 + 175 * x / 4095 + n) & 255, (40 + 175 * y / 3071 + n) & 255,
                                           (215 - 175 * x / 4095 + n) & 255, 255};
        });
        writeFile(out / "big_grid.avif", encodeAvifGrid(g, 512, 60));
        checkHeif(heif_init(nullptr), "heif_init");
        loadX265Plugin();
        writeFile(out / "big_grid.heic", encodeHeicGrid(g, 512, 60));
        heif_deinit();
        std::printf("big samples written to %s\n", out.string().c_str());
        return 0;
    }
    const auto icc = readFile(argv[2]);
    json cases = json::array();

    auto add = [&](const std::string& name, const std::vector<uint8_t>& data, const std::vector<Picture>& expected,
                   uint32_t depth, json extra = json::object()) {
        writeFile(out / name, data);
        const std::string format = name.ends_with(".heic") ? "heic" : "avif";
        json c = {{"name", name}, {"format", format}, {"depth", depth}};
        json frames = json::array();
        for (const auto& f : expected)
        {
            frames.push_back(rowsJson(f));
        }
        c["frames"] = frames;
        c.update(extra);
        cases.push_back(c);
    };

    add("lossless_alpha.avif", encode(kPic, {}), {kPic}, 8, {{"pixel_format", "32bpp BGRA"}});
    {
        Options o;
        o.alpha = false;
        add("lossless_opaque.avif", encode(opaque(kPic), o), {opaque(kPic)}, 8);
        o.icc = &icc;
        add("icc.avif", encode(opaque(kPic), o), {opaque(kPic)}, 8, {{"icc", true}});
        o.icc = nullptr;
        o.irot = 1;
        const Picture tall = makePicture(2, 3, [](uint32_t x, uint32_t y) {
            return std::array<uint32_t, 4>{80 * x + 10, 60 * y + 20, 200, 255};
        });
        add("irot90.avif", encode(tall, o), {rotate90ccw(tall)}, 8);
    }
    for (const uint32_t bits : {10u, 12u})
    {
        const uint32_t max = (1u << bits) - 1;
        const Picture p = makePicture(3, 2, [&](uint32_t x, uint32_t y) {
            return std::array<uint32_t, 4>{max * x / 2, max - 7 * y - 1, (37 * (x + 3 * y) + 5) % (max + 1), x == 1 ? max / 3 : max};
        });
        Options o;
        o.bits = bits;
        add("rgba" + std::to_string(bits) + ".avif", encode(p, o), {expected16(p, bits)}, 16,
            {{"pixel_format", "64bpp RGBA"}});
    }
    {
        // Monochrome (4:0:0): Y = gray exactly for R = G = B in full range; 1 of rounding allowed.
        const Picture gray = makePicture(3, 2, [](uint32_t x, uint32_t y) {
            const uint32_t v = 40 * x + 100 * y + 7;
            return std::array<uint32_t, 4>{v, v, v, 255};
        });
        Options o;
        o.yuv = AVIF_PIXEL_FORMAT_YUV400;
        o.alpha = false;
        add("gray.avif", encode(gray, o), {gray}, 8, {{"tolerance", 1}});
    }
    {
        // Premultiplied alpha ('prem'): the decoder returns straight alpha; rounding of the
        // premultiplied values loses precision at low alpha.
        const Picture p = makePicture(3, 2, [](uint32_t x, uint32_t y) {
            return std::array<uint32_t, 4>{200, 100 + 50 * x, 30 * y + 10, 255 - 60 * x - 30 * y};
        });
        Options o;
        o.premultiplied = true;
        add("premultiplied.avif", encode(p, o), {p}, 8, {{"tolerance", 3}});
    }
    {
        Options o;
        o.lossless = false;
        o.yuv = AVIF_PIXEL_FORMAT_YUV420;
        o.alpha = false;
        const Picture g = gradient(32, 24);
        // 4:2:0: libheif and the Windows AV1 extension upsample chroma differently (both stay as
        // close to the source, mean error ~3.5), hence the wider tolerance between them.
        add("lossy.avif", encode(g, o), {}, 8,
            {{"size", {32, 24}}, {"tolerance", 16}, {"source", rowsJson(g)}, {"source_tolerance", 24}});
    }

    {
        const Picture g = makePicture(512, 384, [](uint32_t x, uint32_t y) {
            const uint32_t tint = 16 * ((x / 128 + y / 128) % 2); // checkerboard of tiles: a swapped tile shows
            return std::array<uint32_t, 4>{40 + 175 * x / 511, 40 + 175 * y / 383, 200 - 175 * x / 511 + tint, 255};
        });
        add("grid.avif", encodeAvifGrid(g, 128, 80), {}, 8,
            {{"size", {512, 384}}, {"tolerance", 32}, {"source", rowsJson(g)}, {"source_tolerance", 40}, {"tiled", true}});
    }

    // HEIC (HEVC through x265).
    checkHeif(heif_init(nullptr), "heif_init");
    loadX265Plugin();
    add("lossless_alpha.heic", encodeHeic(kPic, {}), {kPic}, 8, {{"pixel_format", "32bpp BGRA"}});
    {
        HeicOptions o;
        o.alpha = false;
        add("lossless_opaque.heic", encodeHeic(opaque(kPic), o), {opaque(kPic)}, 8);
    }
    // No 10-bit HEIC sample: the vcpkg x265 is built for 8 bits only (deep HEIC decoding goes
    // through the same RGBA16 path as the 10/12-bit AVIF samples).
    {
        HeicOptions o;
        o.lossless = false;
        o.alpha = false;
        const Picture g = gradient(32, 24);
        // Windows' HEIF extension is further from the source (mean 5.8, max 20) than libheif +
        // FFmpeg (mean 2.7, max 12): its 4:2:0 upsampling differs, hence 24 between them.
        add("lossy.heic", encodeHeic(g, o), {}, 8,
            {{"size", {32, 24}}, {"tolerance", 24}, {"source", rowsJson(g)}, {"source_tolerance", 24}});
    }
    // Tiled images (grids of 128 px tiles, 4 x 3): the reduced decoding works tile by tile. A smooth gradient
    // (little chroma loss) with a checkerboard of tinted tiles, so that a misplaced tile shows up.
    {
        const Picture g = makePicture(512, 384, [](uint32_t x, uint32_t y) {
            const uint32_t tint = 16 * ((x / 128 + y / 128) % 2); // checkerboard of tiles: a swapped tile shows
            return std::array<uint32_t, 4>{40 + 175 * x / 511, 40 + 175 * y / 383, 200 - 175 * x / 511 + tint, 255};
        });
        add("grid.heic", encodeHeicGrid(g, 128, 80), {}, 8,
            {{"size", {512, 384}}, {"tolerance", 32}, {"source", rowsJson(g)}, {"source_tolerance", 40}, {"tiled", true}});
    }
    heif_deinit();

    const std::string text = json{{"cases", cases}}.dump(1);
    writeFile(out / "manifest.json", std::vector<uint8_t>(text.begin(), text.end()));
    std::printf("%zu samples written to %s\n", cases.size(), out.string().c_str());
    return 0;
}
catch (const std::exception& e)
{
    std::fprintf(stderr, "make_heif_samples: %s\n", e.what());
    return 1;
}

// Test sample generator for img_web (built with the tests only, never shipped).
//
// Encodes small WebP, JPEG XL and FLIF files with libwebp / libjxl / libflif (the LGPL encoder library,
// linked here only: the shipped DLL uses the Apache-2.0 decoder library) from known pixels and writes
// <out>/manifest.json: for each file, the expected decoded frames (rows of RGBA samples, already
// oriented and composited) or "system" when the file is lossy and is compared with the decoder
// Windows uses instead (tests/e2e/test_web.py).
//
// Usage: make_web_samples <out dir> <icc profile file>

#include <flif/flif_enc.h>
#include <jxl/color_encoding.h>
#include <jxl/encode.h>
#include <jxl/encode_cxx.h>
#include <webp/encode.h>
#include <webp/mux.h>

#include <nlohmann/json.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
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

// Pixels as RGBA samples of `depth` bits (8 or 16), rows top to bottom.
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

std::vector<uint8_t> rgba8(const Picture& p)
{
    std::vector<uint8_t> out;
    for (const auto& row : p.rows)
    {
        for (const auto& px : row)
        {
            out.insert(out.end(), {uint8_t(px[0]), uint8_t(px[1]), uint8_t(px[2]), uint8_t(px[3])});
        }
    }
    return out;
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

void writeFile(const fs::path& path, const void* data, size_t size)
{
    std::ofstream f(path, std::ios::binary);
    f.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    if (!f)
    {
        throw std::runtime_error("cannot write " + path.string());
    }
}

void check(bool ok, const char* what)
{
    if (!ok)
    {
        throw std::runtime_error(what);
    }
}

// The 3x2 picture of the legacy tests: every alpha level, including fully transparent.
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

// A smooth gradient: lossy encoders keep it close to the source.
Picture gradient(uint32_t w, uint32_t h, bool alpha)
{
    return makePicture(w, h, [&](uint32_t x, uint32_t y) {
        // 40..215: away from saturated corners, where lossy JPEG XL legitimately drifts further.
        return std::array<uint32_t, 4>{40 + x * 175 / (w - 1), 40 + y * 175 / (h - 1), 128,
                                       alpha ? 255 - (x * 200 / (w - 1)) : 255};
    });
}

// ------------------------------------------------------------------------------------ WebP

std::vector<uint8_t> webpEncode(const Picture& p, bool lossless, float quality)
{
    WebPConfig config;
    check(WebPConfigInit(&config) != 0, "WebPConfigInit");
    config.lossless = lossless ? 1 : 0;
    config.quality = quality;
    config.exact = 1; // keep RGB under alpha 0
    WebPPicture pic;
    check(WebPPictureInit(&pic) != 0, "WebPPictureInit");
    pic.use_argb = 1;
    pic.width = static_cast<int>(p.width);
    pic.height = static_cast<int>(p.height);
    const auto pixels = rgba8(p);
    check(WebPPictureImportRGBA(&pic, pixels.data(), static_cast<int>(p.width * 4)) != 0, "WebPPictureImportRGBA");
    WebPMemoryWriter writer;
    WebPMemoryWriterInit(&writer);
    pic.writer = WebPMemoryWrite;
    pic.custom_ptr = &writer;
    const int ok = WebPEncode(&config, &pic);
    WebPPictureFree(&pic);
    std::vector<uint8_t> out(writer.mem, writer.mem + writer.size);
    WebPMemoryWriterClear(&writer);
    check(ok != 0, "WebPEncode");
    return out;
}

std::vector<uint8_t> webpWithIcc(const std::vector<uint8_t>& image, const std::vector<uint8_t>& icc)
{
    WebPMux* mux = WebPMuxNew();
    check(mux != nullptr, "WebPMuxNew");
    const WebPData bitstream{image.data(), image.size()};
    const WebPData profile{icc.data(), icc.size()};
    check(WebPMuxSetImage(mux, &bitstream, 1) == WEBP_MUX_OK, "WebPMuxSetImage");
    check(WebPMuxSetChunk(mux, "ICCP", &profile, 1) == WEBP_MUX_OK, "WebPMuxSetChunk");
    WebPData assembled;
    WebPDataInit(&assembled);
    check(WebPMuxAssemble(mux, &assembled) == WEBP_MUX_OK, "WebPMuxAssemble");
    std::vector<uint8_t> out(assembled.bytes, assembled.bytes + assembled.size);
    WebPDataClear(&assembled);
    WebPMuxDelete(mux);
    return out;
}

std::vector<uint8_t> webpAnimation(const std::vector<Picture>& frames)
{
    WebPAnimEncoderOptions options;
    check(WebPAnimEncoderOptionsInit(&options) != 0, "WebPAnimEncoderOptionsInit");
    WebPAnimEncoder* enc =
        WebPAnimEncoderNew(static_cast<int>(frames[0].width), static_cast<int>(frames[0].height), &options);
    check(enc != nullptr, "WebPAnimEncoderNew");
    WebPConfig config;
    check(WebPConfigInit(&config) != 0, "WebPConfigInit");
    config.lossless = 1;
    config.exact = 1;
    int timestamp = 0;
    for (const auto& f : frames)
    {
        WebPPicture pic;
        check(WebPPictureInit(&pic) != 0, "WebPPictureInit");
        pic.use_argb = 1;
        pic.width = static_cast<int>(f.width);
        pic.height = static_cast<int>(f.height);
        const auto pixels = rgba8(f);
        check(WebPPictureImportRGBA(&pic, pixels.data(), static_cast<int>(f.width * 4)) != 0, "import");
        const int ok = WebPAnimEncoderAdd(enc, &pic, timestamp, &config);
        WebPPictureFree(&pic);
        check(ok != 0, "WebPAnimEncoderAdd");
        timestamp += 100;
    }
    check(WebPAnimEncoderAdd(enc, nullptr, timestamp, nullptr) != 0, "WebPAnimEncoderAdd(end)");
    WebPData data;
    WebPDataInit(&data);
    check(WebPAnimEncoderAssemble(enc, &data) != 0, "WebPAnimEncoderAssemble");
    std::vector<uint8_t> out(data.bytes, data.bytes + data.size);
    WebPDataClear(&data);
    WebPAnimEncoderDelete(enc);
    return out;
}

// ------------------------------------------------------------------------------------ JPEG XL

enum class Space
{
    Srgb,
    LinearSrgb,
    DisplayP3,
};

struct JxlOptions
{
    bool lossless = true;
    bool alpha = false;
    bool gray = false;
    uint32_t bits = 8;           // 8 or 16 (integer samples)
    bool floating = false;       // 32-bit float samples
    JxlOrientation orientation = JXL_ORIENT_IDENTITY;
    Space space = Space::Srgb;
};

// frames: pixel data already in the JxlPixelFormat below (one buffer per frame).
std::vector<uint8_t> jxlEncode(uint32_t w, uint32_t h, const JxlOptions& o, const std::vector<std::vector<uint8_t>>& frames)
{
    auto enc = JxlEncoderMake(nullptr);
    check(enc.get() != nullptr, "JxlEncoderMake");
    check(JxlEncoderUseContainer(enc.get(), JXL_FALSE) == JXL_ENC_SUCCESS, "JxlEncoderUseContainer");
    JxlBasicInfo info;
    JxlEncoderInitBasicInfo(&info);
    info.xsize = w;
    info.ysize = h;
    info.bits_per_sample = o.floating ? 32 : o.bits;
    info.exponent_bits_per_sample = o.floating ? 8 : 0;
    info.num_color_channels = o.gray ? 1 : 3;
    info.alpha_bits = o.alpha ? info.bits_per_sample : 0;
    info.alpha_exponent_bits = o.alpha ? info.exponent_bits_per_sample : 0;
    info.num_extra_channels = o.alpha ? 1 : 0;
    info.uses_original_profile = o.lossless ? JXL_TRUE : JXL_FALSE;
    info.orientation = o.orientation;
    if (frames.size() > 1)
    {
        info.have_animation = JXL_TRUE;
        info.animation.tps_numerator = 10;
        info.animation.tps_denominator = 1;
    }
    check(JxlEncoderSetBasicInfo(enc.get(), &info) == JXL_ENC_SUCCESS, "JxlEncoderSetBasicInfo");

    JxlColorEncoding color{};
    JxlColorEncodingSetToSRGB(&color, o.gray ? JXL_TRUE : JXL_FALSE);
    if (o.space == Space::LinearSrgb)
    {
        color.transfer_function = JXL_TRANSFER_FUNCTION_LINEAR;
    }
    else if (o.space == Space::DisplayP3)
    {
        color.primaries = JXL_PRIMARIES_P3;
    }
    check(JxlEncoderSetColorEncoding(enc.get(), &color) == JXL_ENC_SUCCESS, "JxlEncoderSetColorEncoding");

    JxlEncoderFrameSettings* settings = JxlEncoderFrameSettingsCreate(enc.get(), nullptr);
    check(settings != nullptr, "JxlEncoderFrameSettingsCreate");
    if (o.lossless)
    {
        check(JxlEncoderSetFrameLossless(settings, JXL_TRUE) == JXL_ENC_SUCCESS, "JxlEncoderSetFrameLossless");
        check(JxlEncoderFrameSettingsSetOption(settings, JXL_ENC_FRAME_SETTING_KEEP_INVISIBLE, 1) == JXL_ENC_SUCCESS,
              "KEEP_INVISIBLE");
    }
    else
    {
        check(JxlEncoderSetFrameDistance(settings, 1.0f) == JXL_ENC_SUCCESS, "JxlEncoderSetFrameDistance");
    }

    const uint32_t channels = (o.gray ? 1 : 3) + (o.alpha ? 1 : 0);
    const JxlPixelFormat format{channels, o.floating ? JXL_TYPE_FLOAT : (o.bits > 8 ? JXL_TYPE_UINT16 : JXL_TYPE_UINT8),
                                JXL_NATIVE_ENDIAN, 0};
    for (const auto& frame : frames)
    {
        if (frames.size() > 1)
        {
            JxlFrameHeader header;
            JxlEncoderInitFrameHeader(&header);
            header.duration = 1;
            check(JxlEncoderSetFrameHeader(settings, &header) == JXL_ENC_SUCCESS, "JxlEncoderSetFrameHeader");
        }
        check(JxlEncoderAddImageFrame(settings, &format, frame.data(), frame.size()) == JXL_ENC_SUCCESS,
              "JxlEncoderAddImageFrame");
    }
    JxlEncoderCloseInput(enc.get());

    std::vector<uint8_t> out(4096);
    uint8_t* next = out.data();
    size_t avail = out.size();
    for (;;)
    {
        const JxlEncoderStatus status = JxlEncoderProcessOutput(enc.get(), &next, &avail);
        if (status == JXL_ENC_SUCCESS)
        {
            break;
        }
        check(status == JXL_ENC_NEED_MORE_OUTPUT, "JxlEncoderProcessOutput");
        const size_t used = static_cast<size_t>(next - out.data());
        out.resize(out.size() * 2);
        next = out.data() + used;
        avail = out.size() - used;
    }
    out.resize(static_cast<size_t>(next - out.data()));
    return out;
}

// ------------------------------------------------------------------------------------ FLIF

enum class FlifKind
{
    Rgba8,
    Rgb8,
    Gray8,
    Rgba16,
};

FLIF_IMAGE* flifImage(const Picture& p, FlifKind kind)
{
    FLIF_IMAGE* image = nullptr;
    switch (kind)
    {
    case FlifKind::Rgba8:
        image = flif_create_image(p.width, p.height);
        break;
    case FlifKind::Rgb8:
        image = flif_create_image_RGB(p.width, p.height);
        break;
    case FlifKind::Gray8:
        image = flif_create_image_GRAY(p.width, p.height);
        break;
    case FlifKind::Rgba16:
        image = flif_create_image_HDR(p.width, p.height);
        break;
    }
    check(image != nullptr, "flif_create_image");
    for (uint32_t y = 0; y < p.height; ++y)
    {
        std::vector<uint8_t> row;
        for (const auto& px : p.rows[y])
        {
            if (kind == FlifKind::Gray8)
            {
                row.push_back(static_cast<uint8_t>(px[0]));
            }
            else if (kind == FlifKind::Rgba16)
            {
                for (const uint32_t v : px)
                {
                    row.insert(row.end(), {uint8_t(v & 0xFF), uint8_t(v >> 8)}); // native = little endian
                }
            }
            else
            {
                row.insert(row.end(), {uint8_t(px[0]), uint8_t(px[1]), uint8_t(px[2]), uint8_t(px[3])});
            }
        }
        if (kind == FlifKind::Gray8)
        {
            flif_image_write_row_GRAY8(image, y, row.data(), row.size());
        }
        else if (kind == FlifKind::Rgba16)
        {
            flif_image_write_row_RGBA16(image, y, row.data(), row.size());
        }
        else
        {
            flif_image_write_row_RGBA8(image, y, row.data(), row.size()); // RGB images ignore alpha
        }
    }
    return image;
}

std::vector<uint8_t> flifEncode(const std::vector<Picture>& frames, FlifKind kind, int32_t lossy = 0, bool interlaced = true)
{
    FLIF_ENCODER* enc = flif_create_encoder();
    check(enc != nullptr, "flif_create_encoder");
    flif_encoder_set_interlaced(enc, interlaced ? 1 : 0);
    flif_encoder_set_alpha_zero_lossless(enc); // keep RGB under alpha 0
    flif_encoder_set_lossy(enc, lossy);
    std::vector<FLIF_IMAGE*> images;
    for (const auto& f : frames)
    {
        images.push_back(flifImage(f, kind));
        flif_image_set_frame_delay(images.back(), 100);
        flif_encoder_add_image(enc, images.back());
    }
    void* buffer = nullptr;
    size_t size = 0;
    const int32_t ok = flif_encoder_encode_memory(enc, &buffer, &size);
    std::vector<uint8_t> out;
    if (ok && buffer)
    {
        out.assign(static_cast<uint8_t*>(buffer), static_cast<uint8_t*>(buffer) + size);
    }
    flif_free_memory(buffer);
    for (auto* i : images)
    {
        flif_destroy_image(i);
    }
    flif_destroy_encoder(enc);
    check(ok != 0 && !out.empty(), "flif_encoder_encode_memory");
    return out;
}

std::vector<uint8_t> samples(const Picture& p, bool alpha, bool gray, uint32_t bits)
{
    std::vector<uint8_t> out;
    for (const auto& row : p.rows)
    {
        for (const auto& px : row)
        {
            std::vector<uint32_t> s;
            if (gray)
            {
                s.push_back(px[0]);
            }
            else
            {
                s.insert(s.end(), {px[0], px[1], px[2]});
            }
            if (alpha)
            {
                s.push_back(px[3]);
            }
            for (const uint32_t v : s)
            {
                if (bits > 8)
                {
                    const uint16_t v16 = static_cast<uint16_t>(v);
                    out.insert(out.end(), {uint8_t(v16 & 0xFF), uint8_t(v16 >> 8)}); // little endian = native
                }
                else
                {
                    out.push_back(static_cast<uint8_t>(v));
                }
            }
        }
    }
    return out;
}

// out[y][x] for JXL orientation 6 (rotate 90 degrees clockwise): width and height swap.
Picture rotate90cw(const Picture& p)
{
    return makePicture(p.height, p.width, [&](uint32_t x, uint32_t y) { return p.rows[p.height - 1 - x][y]; });
}

std::vector<uint8_t> readFile(const fs::path& path)
{
    std::ifstream f(path, std::ios::binary);
    check(static_cast<bool>(f), "cannot read the ICC profile");
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

} // namespace

int main(int argc, char** argv)
try
{
    if (argc != 3)
    {
        std::fputs("usage: make_web_samples <out dir> <icc profile>\n", stderr);
        return 2;
    }
    const fs::path out = argv[1];
    fs::create_directories(out);
    const auto icc = readFile(argv[2]);
    json cases = json::array();

    // expected: list of frames (each a Picture), empty for lossy files ("source" then holds the
    // encoded pixels, compared with a loose tolerance, and the Windows decoder is the reference).
    auto add = [&](const std::string& name, const std::string& format, const std::vector<uint8_t>& data,
                   const std::vector<Picture>& expected, uint32_t depth, json extra = json::object()) {
        writeFile(out / name, data.data(), data.size());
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

    // WebP
    add("lossless_alpha.webp", "webp", webpEncode(kPic, true, 100), {kPic}, 8);
    add("lossless_opaque.webp", "webp", webpEncode(opaque(kPic), true, 100), {opaque(kPic)}, 8);
    add("lossy.webp", "webp", webpEncode(gradient(32, 24, false), false, 90), {}, 8,
        {{"size", {32, 24}}, {"tolerance", 6}, {"source", rowsJson(gradient(32, 24, false))}, {"source_tolerance", 16}});
    add("lossy_alpha.webp", "webp", webpEncode(gradient(32, 24, true), false, 90), {}, 8,
        {{"size", {32, 24}}, {"tolerance", 6}, {"source", rowsJson(gradient(32, 24, true))}, {"source_tolerance", 16}});
    add("icc.webp", "webp", webpWithIcc(webpEncode(opaque(kPic), true, 100), icc), {opaque(kPic)}, 8,
        {{"icc", true}});
    {
        std::vector<Picture> frames;
        for (uint32_t i = 0; i < 3; ++i)
        {
            frames.push_back(makePicture(4, 4, [&](uint32_t x, uint32_t y) {
                // Each frame changes only part of the canvas: the encoder emits sub-rectangles.
                const bool changed = x >= i && y >= i;
                return changed ? std::array<uint32_t, 4>{60 * i + 40, 200 - 50 * i, 30 * x, 255}
                               : std::array<uint32_t, 4>{0, 0, 255, 255};
            }));
        }
        add("animated.webp", "webp", webpAnimation(frames), frames, 8);
    }

    // JPEG XL
    add("lossless_alpha.jxl", "jxl", jxlEncode(3, 2, {.alpha = true}, {samples(kPic, true, false, 8)}), {kPic}, 8);
    {
        const Picture p16 = makePicture(3, 2, [](uint32_t x, uint32_t y) {
            return std::array<uint32_t, 4>{1000 + 20000 * x, 65535 - 3000 * y, 257 * (x + y) + 3, 65535};
        });
        add("rgb16.jxl", "jxl", jxlEncode(3, 2, {.bits = 16}, {samples(p16, false, false, 16)}), {p16}, 16,
            {{"pixel_format", "64bpp RGBA"}});
    }
    {
        const Picture gray = makePicture(3, 2, [](uint32_t x, uint32_t y) {
            const uint32_t v = 40 * x + 100 * y + 7;
            return std::array<uint32_t, 4>{v, v, v, 255};
        });
        add("gray.jxl", "jxl", jxlEncode(3, 2, {.gray = true}, {samples(gray, false, true, 8)}), {gray}, 8);
    }
    add("orientation6.jxl", "jxl",
        jxlEncode(3, 2, {.orientation = JXL_ORIENT_ROTATE_90_CW}, {samples(opaque(kPic), false, false, 8)}),
        {rotate90cw(opaque(kPic))}, 8);
    add("lossy.jxl", "jxl", jxlEncode(32, 24, {.lossless = false}, {samples(gradient(32, 24, false), false, false, 8)}),
        {}, 8, {{"size", {32, 24}}, {"tolerance", 6}, {"source", rowsJson(gradient(32, 24, false))}, {"source_tolerance", 24}});
    {
        std::vector<Picture> frames;
        std::vector<std::vector<uint8_t>> data;
        for (uint32_t i = 0; i < 3; ++i)
        {
            frames.push_back(makePicture(4, 4, [&](uint32_t x, uint32_t y) {
                return std::array<uint32_t, 4>{60 * i + 40, 200 - 50 * i, 30 * x + y, 255};
            }));
            data.push_back(samples(frames.back(), false, false, 8));
        }
        add("animated.jxl", "jxl", jxlEncode(4, 4, {}, data), frames, 8);
    }
    {
        // Linear float samples; WIC converts the 128bppRGBAFloat output (scRGB) to sRGB 16-bit PNG.
        const std::vector<float> linear{0.0f, 0.5f, 1.0f, 0.25f, 0.75f, 0.0214f};
        std::vector<uint8_t> bytes(linear.size() * sizeof(float));
        std::memcpy(bytes.data(), linear.data(), bytes.size());
        auto toSrgb16 = [](float v) {
            const double s = v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055;
            return static_cast<uint32_t>(std::lround(s * 65535.0));
        };
        const Picture expected = makePicture(2, 1, [&](uint32_t x, uint32_t) {
            return std::array<uint32_t, 4>{toSrgb16(linear[x * 3]), toSrgb16(linear[x * 3 + 1]),
                                           toSrgb16(linear[x * 3 + 2]), 65535};
        });
        add("float_linear.jxl", "jxl", jxlEncode(2, 1, {.floating = true, .space = Space::LinearSrgb}, {bytes}),
            {expected}, 16, {{"pixel_format", "128bpp RGBA float"}, {"tolerance", 300}});
    }
    add("p3.jxl", "jxl", jxlEncode(3, 2, {.space = Space::DisplayP3}, {samples(opaque(kPic), false, false, 8)}),
        {opaque(kPic)}, 8, {{"icc", true}});

    // FLIF
    add("lossless_alpha.flif", "flif", flifEncode({kPic}, FlifKind::Rgba8), {kPic}, 8);
    add("rgb_noninterlaced.flif", "flif", flifEncode({opaque(kPic)}, FlifKind::Rgb8, 0, false), {opaque(kPic)}, 8);
    {
        const Picture gray = makePicture(3, 2, [](uint32_t x, uint32_t y) {
            const uint32_t v = 40 * x + 100 * y + 7;
            return std::array<uint32_t, 4>{v, v, v, 255};
        });
        add("gray.flif", "flif", flifEncode({gray}, FlifKind::Gray8), {gray}, 8);
        const Picture p16 = makePicture(3, 2, [](uint32_t x, uint32_t y) {
            return std::array<uint32_t, 4>{1000 + 20000 * x, 65535 - 3000 * y, 257 * (x + y) + 3, 65535 - 1000 * x};
        });
        add("rgba16.flif", "flif", flifEncode({p16}, FlifKind::Rgba16), {p16}, 16, {{"pixel_format", "64bpp RGBA"}});
    }
    {
        std::vector<Picture> frames;
        for (uint32_t i = 0; i < 3; ++i)
        {
            frames.push_back(makePicture(4, 4, [&](uint32_t x, uint32_t y) {
                return std::array<uint32_t, 4>{60 * i + 40, 200 - 50 * i, 30 * x + y, 255};
            }));
        }
        add("animated.flif", "flif", flifEncode(frames, FlifKind::Rgba8), frames, 8);
    }
    add("lossy.flif", "flif", flifEncode({gradient(32, 24, false)}, FlifKind::Rgb8, 40), {}, 8,
        {{"size", {32, 24}}, {"tolerance", 6}, {"source", rowsJson(gradient(32, 24, false))}, {"source_tolerance", 24}});

    const std::string text = json{{"cases", cases}}.dump(1);
    writeFile(out / "manifest.json", text.data(), text.size());
    std::printf("%zu samples written to %s\n", cases.size(), out.string().c_str());
    return 0;
}
catch (const std::exception& e)
{
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
}

// Test sample generator for img_layers (built with the tests only, never shipped).
//
// - PSD/PSB files written here from the Adobe "Photoshop File Formats Specification" (header, color mode
//   data, image resources, layer and mask section, planar merged image raw or PackBits).
// - ORA/KRA archives: a minimal ZIP writer (zlib raw deflate, optional data descriptors) and PNG files
//   encoded with libspng. Written independently of minizip-ng, which only reads them in the DLL.
// - Embedded JPEG thumbnails encoded with the JPEG encoder of Windows (WIC).
//
// <out>/manifest.json lists:
//   "cases": files that must decode, with the expected pixels (rows of RGBA samples at the depth of the
//            PNG wickitprobe writes: 8 for 32bppBGRA, 16 for 64bppRGBA and 128bppRGBAFloat) and checks;
//   "bad":   files that must fail cleanly (wickitprobe exit 2).
//
// Usage: make_layers_samples <out dir> <icc profile file>

#include <windows.h>
#include <wincodec.h>

#include <spng.h>
#include <zlib.h>

#include <nlohmann/json.hpp>
#include <wil/com.h>
#include <wil/resource.h>
#include <wil/result.h>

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
    check(static_cast<bool>(f), "cannot write a sample");
}

Bytes readFile(const fs::path& path)
{
    std::ifstream f(path, std::ios::binary);
    check(static_cast<bool>(f), "cannot read the ICC profile");
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

// Big-endian (PSD) and little-endian (ZIP) writers.
struct Writer
{
    Bytes b;
    void u8(uint32_t v)
    {
        b.push_back(uint8_t(v));
    }
    void be16(uint32_t v)
    {
        u8(v >> 8);
        u8(v);
    }
    void be32(uint32_t v)
    {
        be16(v >> 16);
        be16(v);
    }
    void be64(uint64_t v)
    {
        be32(uint32_t(v >> 32));
        be32(uint32_t(v));
    }
    void le16(uint32_t v)
    {
        u8(v);
        u8(v >> 8);
    }
    void le32(uint32_t v)
    {
        le16(v & 0xFFFF);
        le16(v >> 16);
    }
    void str(const std::string& s)
    {
        b.insert(b.end(), s.begin(), s.end());
    }
    void bytes(const Bytes& d)
    {
        b.insert(b.end(), d.begin(), d.end());
    }
};

// ---------------------------------------------------------------------------------------------
// Pictures: RGBA samples (8 or 16 bits), rows top to bottom.
// ---------------------------------------------------------------------------------------------

using Px = std::array<uint32_t, 4>;
using Rows = std::vector<std::vector<Px>>;

Rows makeRows(uint32_t w, uint32_t h, const std::function<Px(uint32_t, uint32_t)>& pixel)
{
    Rows rows(h);
    for (uint32_t y = 0; y < h; ++y)
    {
        for (uint32_t x = 0; x < w; ++x)
        {
            rows[y].push_back(pixel(x, y));
        }
    }
    return rows;
}

json rowsJson(const Rows& rows)
{
    json out = json::array();
    for (const auto& row : rows)
    {
        json r = json::array();
        for (const auto& px : row)
        {
            r.push_back({px[0], px[1], px[2], px[3]});
        }
        out.push_back(r);
    }
    return out;
}

// The 3x2 picture of the other modules: every alpha level, including fully transparent.
const Rows kPic = makeRows(3, 2, [](uint32_t x, uint32_t y) {
    static const Px px[2][3] = {
        {Px{255, 0, 0, 255}, Px{0, 255, 0, 128}, Px{0, 0, 255, 0}},
        {Px{10, 20, 30, 255}, Px{200, 210, 220, 64}, Px{255, 255, 255, 255}},
    };
    return px[y][x];
});

Rows opaque(Rows rows, uint32_t max = 255)
{
    for (auto& row : rows)
    {
        for (auto& px : row)
        {
            px[3] = max;
        }
    }
    return rows;
}

// What a decoder returns for straight alpha: color of fully transparent pixels is 0.
Rows clearTransparent(Rows rows)
{
    for (auto& row : rows)
    {
        for (auto& px : row)
        {
            if (px[3] == 0)
            {
                px = Px{0, 0, 0, 0};
            }
        }
    }
    return rows;
}

// Picture with long runs and short literals, to exercise PackBits.
Rows banded(uint32_t w, uint32_t h)
{
    return makeRows(w, h, [](uint32_t x, uint32_t y) {
        if (y == 0)
        {
            return Px{10, 20, 30, 255};
        }
        if (y == 1)
        {
            return Px{x * 6, 255 - x * 6, (x * 37) & 255, 255};
        }
        return x < 20 ? Px{200, 100, 50, 255} : Px{x, x * 2, 7, 255};
    });
}

// 16-bit picture with distinct high and low bytes.
const Rows kPic16 = makeRows(3, 2, [](uint32_t x, uint32_t y) {
    static const Px px[2][3] = {
        {Px{0xFFFF, 0x0102, 0x8000, 0xFFFF}, Px{0x1234, 0xABCD, 0x00FF, 0x8000}, Px{0, 0, 0xFFFF, 0}},
        {Px{0x0A0B, 0x1415, 0x1E1F, 0xFFFF}, Px{0xC8C9, 0xD2D3, 0xDCDD, 0x4000}, Px{0x7777, 0x8888, 0x9999, 0xFFFF}},
    };
    return px[y][x];
});

// ---------------------------------------------------------------------------------------------
// PSD / PSB writer.
// ---------------------------------------------------------------------------------------------

Bytes packBits(const uint8_t* data, size_t n)
{
    Bytes out;
    size_t i = 0;
    while (i < n)
    {
        size_t run = 1;
        while (i + run < n && run < 128 && data[i + run] == data[i])
        {
            ++run;
        }
        if (run >= 3)
        {
            out.push_back(uint8_t(257 - run)); // -(run - 1)
            out.push_back(data[i]);
            i += run;
            continue;
        }
        // Literal: up to the next run of 3 or 128 bytes.
        size_t len = 0;
        while (i + len < n && len < 128)
        {
            if (i + len + 2 < n && data[i + len] == data[i + len + 1] && data[i + len] == data[i + len + 2])
            {
                break;
            }
            ++len;
        }
        out.push_back(uint8_t(len - 1));
        out.insert(out.end(), data + i, data + i + len);
        i += len;
    }
    return out;
}

struct Psd
{
    uint16_t version = 1;
    uint16_t mode = 3;
    uint16_t depth = 8;
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<Bytes> channels; // height * rowBytes each
    uint16_t compression = 0;    // 0 raw, 1 PackBits; other values written as-is with raw data
    Bytes colorModeData;
    std::vector<std::pair<uint16_t, Bytes>> resources;
    Bytes layerSection; // content of the layer and mask section, without its length
    std::optional<uint16_t> channelCountOverride;
    std::function<void(std::vector<Bytes>&)> tamperRle; // edits the PackBits rows before writing
};

uint64_t rowBytes(const Psd& p)
{
    return p.depth == 1 ? (p.width + 7) / 8 : uint64_t(p.width) * p.depth / 8;
}

Bytes buildPsd(const Psd& p)
{
    Writer w;
    w.str("8BPS");
    w.be16(p.version);
    w.bytes(Bytes(6, 0));
    w.be16(p.channelCountOverride.value_or(uint16_t(p.channels.size())));
    w.be32(p.height);
    w.be32(p.width);
    w.be16(p.depth);
    w.be16(p.mode);
    w.be32(uint32_t(p.colorModeData.size()));
    w.bytes(p.colorModeData);

    Writer r;
    for (const auto& [id, data] : p.resources)
    {
        r.str("8BIM");
        r.be16(id);
        r.be16(0); // empty Pascal name, padded to 2 bytes
        r.be32(uint32_t(data.size()));
        r.bytes(data);
        if (data.size() % 2)
        {
            r.u8(0);
        }
    }
    w.be32(uint32_t(r.b.size()));
    w.bytes(r.b);

    if (p.version == 2)
    {
        w.be64(p.layerSection.size());
    }
    else
    {
        w.be32(uint32_t(p.layerSection.size()));
    }
    w.bytes(p.layerSection);

    w.be16(p.compression);
    const uint64_t rb = rowBytes(p);
    if (p.compression == 1)
    {
        std::vector<Bytes> rows;
        for (const auto& c : p.channels)
        {
            for (uint32_t y = 0; y < p.height; ++y)
            {
                rows.push_back(packBits(c.data() + y * rb, size_t(rb)));
            }
        }
        if (p.tamperRle)
        {
            p.tamperRle(rows);
        }
        for (const auto& row : rows)
        {
            if (p.version == 2)
            {
                w.be32(uint32_t(row.size()));
            }
            else
            {
                w.be16(uint32_t(row.size()));
            }
        }
        for (const auto& row : rows)
        {
            w.bytes(row);
        }
    }
    else
    {
        for (const auto& c : p.channels)
        {
            w.bytes(c);
        }
    }
    return w.b;
}

// Planar channels of `rows` (samples at `depth` bits): `colors` color channels (1 = gray from R, 3 = RGB),
// then the alpha channel if `alpha`. With alpha, colors are matted with white like Photoshop's merged image.
std::vector<Bytes> planes(const Rows& rows, uint16_t depth, uint32_t colors, bool alpha)
{
    const uint32_t max = depth == 16 ? 65535 : 255;
    std::vector<Bytes> out(colors + (alpha ? 1 : 0));
    for (const auto& row : rows)
    {
        for (const auto& px : row)
        {
            for (uint32_t c = 0; c < out.size(); ++c)
            {
                uint32_t v = c == colors ? px[3] : px[c];
                if (alpha && c < colors)
                {
                    const double a = double(px[3]) / max;
                    v = uint32_t(std::lround(v * a + max * (1.0 - a)));
                }
                if (depth == 16)
                {
                    out[c].push_back(uint8_t(v >> 8));
                }
                out[c].push_back(uint8_t(v));
            }
        }
    }
    return out;
}

Bytes floatPlane(const std::vector<float>& values)
{
    Bytes out;
    for (const float v : values)
    {
        const auto bits = std::bit_cast<uint32_t>(v);
        out.insert(out.end(), {uint8_t(bits >> 24), uint8_t(bits >> 16), uint8_t(bits >> 8), uint8_t(bits)});
    }
    return out;
}

// Layer and mask section variants marking the first extra channel as merged transparency.
Bytes negativeLayerCount(bool psb)
{
    // Layer info with a negative layer count (its layer records are not written: the decoder
    // only reads the count), empty global layer mask info.
    Writer w;
    if (psb)
    {
        w.be64(2);
    }
    else
    {
        w.be32(2);
    }
    w.be16(0xFFFF); // -1
    w.be32(0);
    return w.b;
}

Bytes transparencyKey(bool psb, const std::string& key, const Bytes& data = {})
{
    // Empty layer info, empty global mask info, one additional layer information block.
    Writer w;
    if (psb)
    {
        w.be64(0);
    }
    else
    {
        w.be32(0);
    }
    w.be32(0);
    // An unrelated block first, to check the scan goes past it.
    w.str("8BIM");
    w.str("luni");
    w.be32(4);
    w.be32(0);
    w.str("8BIM");
    w.str(key);
    if (psb) // Mtrn, Mt16, Mt32, Lr16, Lr32: 8-byte length in PSB
    {
        w.be64(data.size());
    }
    else
    {
        w.be32(uint32_t(data.size()));
    }
    w.bytes(data);
    return w.b;
}

Bytes resolution(double dpi)
{
    Writer w;
    const auto fixed = uint32_t(std::lround(dpi * 65536));
    w.be32(fixed);
    w.be16(1); // pixels per inch
    w.be16(1); // inches
    w.be32(fixed);
    w.be16(1);
    w.be16(1);
    return w.b;
}

Bytes versionInfo(bool realMergedData)
{
    Writer w;
    w.be32(1);
    w.u8(realMergedData ? 1 : 0);
    w.be32(0); // writer name: empty Unicode string
    w.be32(0); // reader name
    w.be32(1); // file version
    return w.b;
}

Bytes thumbnailResource(uint32_t format, uint32_t width, uint32_t height, const Bytes& payload)
{
    Writer w;
    w.be32(format);
    w.be32(width);
    w.be32(height);
    w.be32((width * 24 + 31) / 32 * 4); // widthbytes
    w.be32((width * 24 + 31) / 32 * 4 * height);
    w.be32(uint32_t(payload.size()));
    w.be16(24);
    w.be16(1);
    w.bytes(payload);
    return w.b;
}

// Raw RGB thumbnail rows padded to 4 bytes. `bgr` writes B, G, R (Photoshop 4.0 resource 1033).
Bytes rawThumbnail(const Rows& rows, bool bgr)
{
    Bytes out;
    const size_t widthBytes = (rows[0].size() * 24 + 31) / 32 * 4;
    for (const auto& row : rows)
    {
        Bytes line;
        for (const auto& px : row)
        {
            if (bgr)
            {
                line.insert(line.end(), {uint8_t(px[2]), uint8_t(px[1]), uint8_t(px[0])});
            }
            else
            {
                line.insert(line.end(), {uint8_t(px[0]), uint8_t(px[1]), uint8_t(px[2])});
            }
        }
        line.resize(widthBytes, 0);
        out.insert(out.end(), line.begin(), line.end());
    }
    return out;
}

// JPEG with the encoder of Windows.
Bytes jpegEncode(const Rows& rows)
{
    const auto com = wil::CoInitializeEx(COINIT_MULTITHREADED);
    auto factory = wil::CoCreateInstance<IWICImagingFactory>(CLSID_WICImagingFactory, CLSCTX_INPROC_SERVER);
    wil::com_ptr<IStream> stream;
    THROW_IF_FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream));
    wil::com_ptr<IWICBitmapEncoder> encoder;
    THROW_IF_FAILED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder));
    THROW_IF_FAILED(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache));
    wil::com_ptr<IWICBitmapFrameEncode> frame;
    wil::com_ptr<IPropertyBag2> props;
    THROW_IF_FAILED(encoder->CreateNewFrame(&frame, &props));
    THROW_IF_FAILED(frame->Initialize(props.get()));
    const auto width = UINT(rows[0].size());
    const auto height = UINT(rows.size());
    THROW_IF_FAILED(frame->SetSize(width, height));
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    THROW_IF_FAILED(frame->SetPixelFormat(&format));
    check(IsEqualGUID(format, GUID_WICPixelFormat24bppBGR), "JPEG encoder pixel format");
    const UINT stride = (width * 3 + 3) & ~3u;
    Bytes pixels(size_t(stride) * height, 0);
    for (UINT y = 0; y < height; ++y)
    {
        for (UINT x = 0; x < width; ++x)
        {
            const auto& px = rows[y][x];
            uint8_t* p = pixels.data() + y * stride + x * 3;
            p[0] = uint8_t(px[2]);
            p[1] = uint8_t(px[1]);
            p[2] = uint8_t(px[0]);
        }
    }
    THROW_IF_FAILED(frame->WritePixels(height, stride, UINT(pixels.size()), pixels.data()));
    THROW_IF_FAILED(frame->Commit());
    THROW_IF_FAILED(encoder->Commit());
    HGLOBAL global = nullptr;
    THROW_IF_FAILED(GetHGlobalFromStream(stream.get(), &global));
    STATSTG stat{};
    THROW_IF_FAILED(stream->Stat(&stat, STATFLAG_NONAME));
    const auto* data = static_cast<const uint8_t*>(GlobalLock(global));
    Bytes out(data, data + stat.cbSize.QuadPart);
    GlobalUnlock(global);
    return out;
}

// ---------------------------------------------------------------------------------------------
// PNG (libspng) and ZIP writers.
// ---------------------------------------------------------------------------------------------

struct Png
{
    uint32_t width = 0;
    uint32_t height = 0;
    uint8_t depth = 8;
    uint8_t colorType = SPNG_COLOR_TYPE_TRUECOLOR_ALPHA;
    std::vector<uint32_t> samples; // host values, row-major, channels of the color type
    Bytes icc;
    std::vector<Px> palette;     // RGBA; alpha below 255 written as tRNS
    double dpi = 0;
};

Bytes pngEncode(const Png& p)
{
    spng_ctx* ctx = spng_ctx_new(SPNG_CTX_ENCODER);
    check(ctx != nullptr, "spng_ctx_new");
    auto guard = wil::scope_exit([&] { spng_ctx_free(ctx); });
    check(spng_set_option(ctx, SPNG_ENCODE_TO_BUFFER, 1) == 0, "SPNG_ENCODE_TO_BUFFER");
    spng_ihdr ihdr{p.width, p.height, p.depth, p.colorType, 0, 0, 0};
    check(spng_set_ihdr(ctx, &ihdr) == 0, "spng_set_ihdr");
    if (!p.palette.empty())
    {
        spng_plte plte{};
        spng_trns trns{};
        plte.n_entries = uint32_t(p.palette.size());
        for (size_t i = 0; i < p.palette.size(); ++i)
        {
            plte.entries[i] = {uint8_t(p.palette[i][0]), uint8_t(p.palette[i][1]), uint8_t(p.palette[i][2]), 255};
            trns.type3_alpha[i] = uint8_t(p.palette[i][3]);
        }
        trns.n_type3_entries = uint32_t(p.palette.size());
        check(spng_set_plte(ctx, &plte) == 0, "spng_set_plte");
        check(spng_set_trns(ctx, &trns) == 0, "spng_set_trns");
    }
    if (!p.icc.empty())
    {
        spng_iccp iccp{};
        std::memcpy(iccp.profile_name, "sRGB", 5);
        iccp.profile_len = p.icc.size();
        iccp.profile = reinterpret_cast<char*>(const_cast<uint8_t*>(p.icc.data()));
        check(spng_set_iccp(ctx, &iccp) == 0, "spng_set_iccp");
    }
    if (p.dpi > 0)
    {
        spng_phys phys{uint32_t(std::lround(p.dpi / 0.0254)), uint32_t(std::lround(p.dpi / 0.0254)), 1};
        check(spng_set_phys(ctx, &phys) == 0, "spng_set_phys");
    }
    Bytes raw;
    for (const uint32_t v : p.samples)
    {
        if (p.depth == 16)
        {
            raw.push_back(uint8_t(v)); // host-endian (little)
            raw.push_back(uint8_t(v >> 8));
        }
        else
        {
            raw.push_back(uint8_t(v));
        }
    }
    check(spng_encode_image(ctx, raw.data(), raw.size(), SPNG_FMT_PNG, SPNG_ENCODE_FINALIZE) == 0, "spng_encode_image");
    size_t len = 0;
    int error = 0;
    void* buffer = spng_get_png_buffer(ctx, &len, &error);
    check(buffer != nullptr && error == 0, "spng_get_png_buffer");
    Bytes out(static_cast<uint8_t*>(buffer), static_cast<uint8_t*>(buffer) + len);
    std::free(buffer);
    return out;
}

Png rgbaPng(const Rows& rows, uint8_t depth)
{
    Png p{uint32_t(rows[0].size()), uint32_t(rows.size()), depth, SPNG_COLOR_TYPE_TRUECOLOR_ALPHA};
    for (const auto& row : rows)
    {
        for (const auto& px : row)
        {
            p.samples.insert(p.samples.end(), px.begin(), px.end());
        }
    }
    return p;
}

// PNG chunk with its CRC.
Bytes pngChunk(const std::string& type, const Bytes& data)
{
    Writer w;
    w.be32(uint32_t(data.size()));
    w.str(type);
    w.bytes(data);
    uLong crc = crc32(0, reinterpret_cast<const Bytef*>(type.data()), 4);
    crc = crc32(crc, data.data(), uInt(data.size()));
    w.be32(uint32_t(crc));
    return w.b;
}

struct ZipEntry
{
    std::string name;
    Bytes data;
    bool deflate = true;
    bool descriptor = false;              // sizes and CRC after the data (general purpose flag bit 3)
    std::optional<uint32_t> declaredSize; // lie about the uncompressed size (zip bomb tests)
};

Bytes rawDeflate(const Bytes& in)
{
    z_stream z{};
    check(deflateInit2(&z, 9, Z_DEFLATED, -15, 9, Z_DEFAULT_STRATEGY) == Z_OK, "deflateInit2");
    Bytes out(deflateBound(&z, uLong(in.size())));
    z.next_in = const_cast<Bytef*>(in.data());
    z.avail_in = uInt(in.size());
    z.next_out = out.data();
    z.avail_out = uInt(out.size());
    check(deflate(&z, Z_FINISH) == Z_STREAM_END, "deflate");
    out.resize(z.total_out);
    deflateEnd(&z);
    return out;
}

Bytes buildZip(const std::vector<ZipEntry>& entries)
{
    Writer w;
    Writer cd;
    for (const auto& e : entries)
    {
        const Bytes stored = e.deflate ? rawDeflate(e.data) : e.data;
        const auto crc = uint32_t(crc32(0, e.data.data(), uInt(e.data.size())));
        const uint32_t size = e.declaredSize.value_or(uint32_t(e.data.size()));
        const uint16_t flags = e.descriptor ? 8 : 0;
        const uint16_t method = e.deflate ? 8 : 0;
        const auto offset = uint32_t(w.b.size());

        w.le32(0x04034b50);
        w.le16(20);
        w.le16(flags);
        w.le16(method);
        w.le16(0);    // time
        w.le16(0x21); // 1980-01-01
        w.le32(e.descriptor ? 0 : crc);
        w.le32(e.descriptor ? 0 : uint32_t(stored.size()));
        w.le32(e.descriptor ? 0 : size);
        w.le16(uint32_t(e.name.size()));
        w.le16(0);
        w.str(e.name);
        w.bytes(stored);
        if (e.descriptor)
        {
            w.le32(0x08074b50);
            w.le32(crc);
            w.le32(uint32_t(stored.size()));
            w.le32(size);
        }

        cd.le32(0x02014b50);
        cd.le16(20);
        cd.le16(20);
        cd.le16(flags);
        cd.le16(method);
        cd.le16(0);
        cd.le16(0x21);
        cd.le32(crc);
        cd.le32(uint32_t(stored.size()));
        cd.le32(size);
        cd.le16(uint32_t(e.name.size()));
        cd.le16(0);
        cd.le16(0);
        cd.le16(0);
        cd.le16(0);
        cd.le32(0);
        cd.le32(offset);
        cd.str(e.name);
    }
    const auto cdOffset = uint32_t(w.b.size());
    w.bytes(cd.b);
    w.le32(0x06054b50);
    w.le16(0);
    w.le16(0);
    w.le16(uint32_t(entries.size()));
    w.le16(uint32_t(entries.size()));
    w.le32(uint32_t(cd.b.size()));
    w.le32(cdOffset);
    w.le16(0);
    return w.b;
}

Bytes text(const std::string& s)
{
    return Bytes(s.begin(), s.end());
}

// OpenRaster / Krita archive: mimetype first and stored, then the other entries.
Bytes archive(const std::string& mimetype, std::vector<ZipEntry> entries)
{
    entries.insert(entries.begin(), ZipEntry{"mimetype", text(mimetype), false});
    return buildZip(entries);
}

const std::string kOraMime = "image/openraster";
const std::string kKraMime = "application/x-krita";

Bytes stackXml(uint32_t w, uint32_t h)
{
    return text("<?xml version='1.0' encoding='UTF-8'?>\n<image version=\"0.0.5\" w=\"" + std::to_string(w) +
                "\" h=\"" + std::to_string(h) +
                "\"><stack><layer name=\"background\" src=\"data/layer0.png\"/></stack></image>\n");
}

uint32_t toSrgb16(float v)
{
    const double s = v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(double(v), 1.0 / 2.4) - 0.055;
    return static_cast<uint32_t>(std::lround(std::clamp(s, 0.0, 1.0) * 65535.0));
}

} // namespace

int main(int argc, char** argv)
try
{
    if (argc != 3)
    {
        std::fputs("usage: make_layers_samples <out dir> <icc profile>\n", stderr);
        return 2;
    }
    const fs::path out = argv[1];
    fs::create_directories(out);
    const Bytes icc = readFile(argv[2]);
    json cases = json::array();
    json bad = json::array();

    auto add = [&](const std::string& name, const std::string& format, const Bytes& data, const Rows& expected,
                   uint32_t depth, json extra = json::object()) {
        writeFile(out / name, data);
        json c = {{"name", name}, {"format", format}, {"depth", depth}, {"frames", {rowsJson(expected)}}};
        c.update(extra);
        cases.push_back(c);
    };
    auto addBad = [&](const std::string& name, const std::string& format, const Bytes& data, const std::string& why) {
        writeFile(out / name, data);
        bad.push_back({{"name", name}, {"format", format}, {"why", why}});
    };

    // ----- PSD / PSB -------------------------------------------------------------------------
    const json bgra = {{"pixel_format", "32bpp BGRA"}};
    {
        // RGB 8-bit raw, with resolution, ICC profile and a raw thumbnail.
        Psd p{.width = 3, .height = 2, .channels = planes(opaque(kPic), 8, 3, false)};
        const Rows thumb = makeRows(4, 3, [](uint32_t x, uint32_t y) { return Px{x * 60, y * 100, 50, 255}; });
        p.resources = {{1005, resolution(300)}, {1039, icc}, {1036, thumbnailResource(0, 4, 3, rawThumbnail(thumb, false))}};
        add("rgb8_raw.psd", "psd", buildPsd(p), opaque(kPic), 8,
            {{"pixel_format", "32bpp BGRA"}, {"dpi", "300.0 x 300.0"}, {"icc", true}, {"thumbnail", "4x3"}});
    }
    {
        // EXIF (1058), XMP (1060) and IPTC (1028) image resources.
        const auto text = [](const std::string& t) { return Bytes(t.begin(), t.end()); };
        // Big-endian TIFF: IFD0 {Make "TestMaker", Orientation 1}.
        Bytes exif = {'M', 'M', 0, 42, 0, 0, 0, 8, 0, 2,
                      0x01, 0x0F, 0, 2, 0, 0, 0, 10, 0, 0, 0, 38, // Make, 10 bytes at 38
                      0x01, 0x12, 0, 3, 0, 0, 0, 1, 0, 1, 0, 0,   // Orientation = 1
                      0, 0, 0, 0};
        for (const char c : std::string("TestMaker")) exif.push_back(static_cast<uint8_t>(c));
        exif.push_back(0);
        const std::string xmpText =
            "<x:xmpmeta xmlns:x='adobe:ns:meta/'><rdf:RDF xmlns:rdf='http://www.w3.org/1999/02/22-rdf-syntax-ns#'>"
            "<rdf:Description rdf:about='' xmlns:xmp='http://ns.adobe.com/xap/1.0/' xmp:Rating=\"4\"/>"
            "</rdf:RDF></x:xmpmeta>";
        const std::string title = "PsdTitle";
        Bytes iptc = {0x1C, 2, 5, 0, static_cast<uint8_t>(title.size())}; // record 2, dataset 5 (object name)
        iptc.insert(iptc.end(), title.begin(), title.end());
        Psd p{.width = 3, .height = 2, .channels = planes(opaque(kPic), 8, 3, false),
              .resources = {{1028, iptc}, {1058, exif}, {1060, text(xmpText)}}};
        add("meta.psd", "psd", buildPsd(p), opaque(kPic), 8, {{"pixel_format", "32bpp BGRA"}, {"meta", json::array({"TestMaker", "xmp:Rating"})}});
    }
    {
        Psd p{.width = 40, .height = 3, .channels = planes(banded(40, 3), 8, 3, false), .compression = 1};
        add("rgb8_rle.psd", "psd", buildPsd(p), banded(40, 3), 8, bgra);
    }
    {
        // Merged transparency signalled by a negative layer count; colors matted with white.
        Psd p{.width = 3, .height = 2, .channels = planes(kPic, 8, 3, true), .compression = 1,
              .layerSection = negativeLayerCount(false)};
        add("rgba8_rle.psd", "psd", buildPsd(p), clearTransparent(kPic), 8, {{"tolerance", 2}});
    }
    {
        // Extra channel without the transparency flags: a saved selection, ignored.
        auto ch = planes(opaque(kPic), 8, 3, false);
        ch.push_back(Bytes{0, 50, 100, 150, 200, 250});
        Psd p{.width = 3, .height = 2, .channels = ch};
        add("rgb8_selection.psd", "psd", buildPsd(p), opaque(kPic), 8, bgra);
    }
    {
        Psd p{.depth = 16, .width = 3, .height = 2, .channels = planes(kPic16, 16, 3, true),
              .layerSection = transparencyKey(false, "Mt16")};
        add("rgba16_mt16.psd", "psd", buildPsd(p), clearTransparent(kPic16), 16,
            {{"pixel_format", "64bpp RGBA"}, {"tolerance", 4}});
    }
    {
        Psd p{.depth = 16, .width = 3, .height = 2, .channels = planes(opaque(kPic16, 65535), 16, 3, false),
              .compression = 1};
        add("rgb16_rle.psd", "psd", buildPsd(p), opaque(kPic16, 65535), 16, {{"pixel_format", "64bpp RGBA"}});
    }
    {
        // 16-bit, layer info in an "Lr16" block with a negative count.
        Psd p{.depth = 16, .width = 3, .height = 2, .channels = planes(kPic16, 16, 3, true),
              .layerSection = transparencyKey(false, "Lr16", Bytes{0xFF, 0xFF})};
        add("rgba16_lr16.psd", "psd", buildPsd(p), clearTransparent(kPic16), 16, {{"tolerance", 4}});
    }
    {
        // 32-bit float, linear: WIC converts the 128bppRGBAFloat output to sRGB 16-bit PNG.
        const std::vector<float> r{0.0f, 0.5f, 1.0f, 0.25f}, g{0.75f, 0.0214f, 0.1f, 1.0f}, b{1.0f, 0.0f, 0.3f, 0.6f};
        Psd p{.depth = 32, .width = 2, .height = 2, .channels = {floatPlane(r), floatPlane(g), floatPlane(b)}};
        const Rows expected = makeRows(2, 2, [&](uint32_t x, uint32_t y) {
            const size_t i = y * 2 + x;
            return Px{toSrgb16(r[i]), toSrgb16(g[i]), toSrgb16(b[i]), 65535};
        });
        add("rgb32.psd", "psd", buildPsd(p), expected, 16, {{"pixel_format", "128bpp RGBA float"}, {"tolerance", 300}});

        // With transparency (negative layer count, colors matted with white: c' = c a + 1 - a).
        const std::vector<float> a{1.0f, 0.5f, 0.0f, 0.25f};
        auto matte = [&](const std::vector<float>& c) {
            std::vector<float> m;
            for (size_t i = 0; i < c.size(); ++i)
            {
                m.push_back(c[i] * a[i] + 1.0f - a[i]);
            }
            return m;
        };
        Psd q{.depth = 32, .width = 2, .height = 2,
              .channels = {floatPlane(matte(r)), floatPlane(matte(g)), floatPlane(matte(b)), floatPlane(a)},
              .compression = 1, .layerSection = negativeLayerCount(false)};
        const Rows expectedAlpha = makeRows(2, 2, [&](uint32_t x, uint32_t y) {
            const size_t i = y * 2 + x;
            if (a[i] == 0.0f)
            {
                return Px{0, 0, 0, 0};
            }
            return Px{toSrgb16(r[i]), toSrgb16(g[i]), toSrgb16(b[i]), uint32_t(std::lround(a[i] * 65535))};
        });
        add("rgba32_rle.psd", "psd", buildPsd(q), expectedAlpha, 16,
            {{"pixel_format", "128bpp RGBA float"}, {"tolerance", 300}});
    }
    {
        const Rows gray = makeRows(5, 3, [](uint32_t x, uint32_t y) {
            const uint32_t v = 30 * x + 50 * y + 7;
            return Px{v, v, v, 255};
        });
        Psd p{.mode = 1, .width = 5, .height = 3, .channels = planes(gray, 8, 1, false)};
        add("gray8.psd", "psd", buildPsd(p), gray, 8, bgra);

        Rows grayAlpha = gray;
        grayAlpha[0][1][3] = 0;
        grayAlpha[1][2][3] = 100;
        grayAlpha[2][4][3] = 200;
        Psd q{.mode = 1, .width = 5, .height = 3, .channels = planes(grayAlpha, 8, 1, true), .compression = 1,
              .layerSection = transparencyKey(false, "Mtrn")};
        add("graya8_mtrn.psd", "psd", buildPsd(q), clearTransparent(grayAlpha), 8, {{"tolerance", 2}});

        const Rows gray16 = makeRows(5, 3, [](uint32_t x, uint32_t y) {
            const uint32_t v = 12000 * x + 301 * y + 3;
            return Px{v, v, v, 65535};
        });
        Psd r{.mode = 1, .depth = 16, .width = 5, .height = 3, .channels = planes(gray16, 16, 1, false), .compression = 1};
        add("gray16_rle.psd", "psd", buildPsd(r), gray16, 16, {{"pixel_format", "64bpp RGBA"}});
    }
    {
        // Indexed: 256-entry palette (R plane, G plane, B plane) and transparency index 5.
        Bytes palette(768);
        for (uint32_t i = 0; i < 256; ++i)
        {
            palette[i] = uint8_t(i);
            palette[256 + i] = uint8_t(255 - i);
            palette[512 + i] = uint8_t((i * 3) & 255);
        }
        const std::vector<uint8_t> indices{0, 5, 5, 5, 5, 200, 255, 1, 2, 3, 3, 3};
        Writer t;
        t.be16(5);
        Psd p{.mode = 2, .width = 6, .height = 2, .channels = {Bytes(indices.begin(), indices.end())}, .compression = 1,
              .colorModeData = palette, .resources = {{1047, t.b}}};
        const Rows expected = makeRows(6, 2, [&](uint32_t x, uint32_t y) {
            const uint32_t i = indices[y * 6 + x];
            return Px{palette[i], palette[256 + i], palette[512 + i], i == 5 ? 0u : 255u};
        });
        add("indexed_rle.psd", "psd", buildPsd(p), expected, 8, bgra);
    }
    {
        // Bitmap: 1 bit per pixel, 1 = black, rows padded to a byte.
        const Rows bits = makeRows(10, 3, [](uint32_t x, uint32_t y) {
            const bool black = ((x + y) % 3) == 0;
            const uint32_t v = black ? 0 : 255;
            return Px{v, v, v, 255};
        });
        Bytes plane;
        for (const auto& row : bits)
        {
            uint8_t a = 0, b = 0;
            for (uint32_t x = 0; x < 10; ++x)
            {
                if (row[x][0] == 0)
                {
                    (x < 8 ? a : b) |= uint8_t(0x80 >> (x % 8));
                }
            }
            plane.insert(plane.end(), {a, b});
        }
        Psd p{.mode = 0, .depth = 1, .width = 10, .height = 3, .channels = {plane}};
        add("bitmap.psd", "psd", buildPsd(p), bits, 8, bgra);
        p.compression = 1;
        add("bitmap_rle.psd", "psd", buildPsd(p), bits, 8, bgra);
    }
    {
        // PSB: 8-byte section lengths, 4-byte PackBits counts, Mtrn with an 8-byte length.
        Psd p{.version = 2, .width = 3, .height = 2, .channels = planes(kPic, 8, 3, true), .compression = 1,
              .layerSection = transparencyKey(true, "Mtrn")};
        add("rgba8.psb", "psd", buildPsd(p), clearTransparent(kPic), 8, {{"tolerance", 2}});
        Psd q{.version = 2, .width = 40, .height = 3, .channels = planes(banded(40, 3), 8, 3, false)};
        add("rgb8_raw.psb", "psd", buildPsd(q), banded(40, 3), 8, bgra);
    }
    {
        // Thumbnails: JPEG (1036) and Photoshop 4.0 raw BGR (1033).
        const Rows thumb = makeRows(8, 6, [](uint32_t x, uint32_t y) { return Px{x * 30, y * 40, 128, 255}; });
        Psd p{.width = 3, .height = 2, .channels = planes(opaque(kPic), 8, 3, false),
              .resources = {{1036, thumbnailResource(1, 8, 6, jpegEncode(thumb))}}};
        add("thumb_jpeg.psd", "psd", buildPsd(p), opaque(kPic), 8, {{"thumbnail", "8x6"}});
        const Rows thumbSmall = makeRows(5, 2, [](uint32_t x, uint32_t) { return Px{x * 50, 10, 200, 255}; });
        Psd q{.width = 3, .height = 2, .channels = planes(opaque(kPic), 8, 3, false),
              .resources = {{1033, thumbnailResource(0, 5, 2, rawThumbnail(thumbSmall, true))}}};
        add("thumb_ps4.psd", "psd", buildPsd(q), opaque(kPic), 8, {{"thumbnail", "5x2"}});
    }

    // PSD files that must be refused.
    {
        Psd base{.width = 3, .height = 2, .channels = planes(opaque(kPic), 8, 3, false)};
        Psd cmyk = base;
        cmyk.mode = 4;
        cmyk.channels.push_back(Bytes(6, 0));
        addBad("cmyk.psd", "psd", buildPsd(cmyk), "CMYK: E_NOTIMPL");
        Psd lab = base;
        lab.mode = 9;
        addBad("lab.psd", "psd", buildPsd(lab), "Lab: E_NOTIMPL");
        Psd duo = base;
        duo.mode = 8;
        duo.channels.resize(1);
        addBad("duotone.psd", "psd", buildPsd(duo), "duotone: E_NOTIMPL");
        Psd noMerged = base;
        noMerged.resources = {{1057, versionInfo(false)}};
        addBad("no_merged.psd", "psd", buildPsd(noMerged), "no real merged data: E_NOTIMPL");
        Psd zip = base;
        zip.compression = 2;
        addBad("zip.psd", "psd", buildPsd(zip), "ZIP compression: E_NOTIMPL");
        Psd wide = base;
        wide.width = 30001;
        addBad("too_wide.psd", "psd", buildPsd(wide), "width above the PSD limit");
        Psd huge = base;
        huge.version = 2;
        huge.width = 300000;
        huge.height = 300000;
        addBad("huge.psb", "psd", buildPsd(huge), "9e10 pixels, refused before allocation");
        Psd depth = base;
        depth.depth = 4;
        addBad("depth4.psd", "psd", buildPsd(depth), "invalid depth");
        Psd noPalette = base;
        noPalette.mode = 2;
        noPalette.channels.resize(1);
        addBad("indexed_no_palette.psd", "psd", buildPsd(noPalette), "indexed without color table");
        Psd channels = base;
        channels.channelCountOverride = 2;
        addBad("rgb_two_channels.psd", "psd", buildPsd(channels), "RGB with 2 channels");
        Psd overflow = base;
        overflow.compression = 1;
        overflow.tamperRle = [](std::vector<Bytes>& rows) { rows[2] = Bytes(4000, 0); };
        addBad("rle_overflow.psd", "psd", buildPsd(overflow), "PackBits row far too long");
        Psd shortRow = base;
        shortRow.compression = 1;
        shortRow.tamperRle = [](std::vector<Bytes>& rows) { rows[1] = Bytes{0x00, 0x10}; };
        addBad("rle_short.psd", "psd", buildPsd(shortRow), "PackBits row shorter than the image");
        Psd missing = base;
        missing.channels[2].resize(2);
        addBad("raw_truncated.psd", "psd", buildPsd(missing), "raw data shorter than the image");
    }

    // ----- OpenRaster / Krita ------------------------------------------------------------------
    const Rows thumb2 = makeRows(2, 2, [](uint32_t x, uint32_t y) { return Px{x * 255, y * 255, 0, 255}; });
    const Bytes thumbPng = pngEncode(rgbaPng(thumb2, 8));
    {
        add("rgba8.ora", "ora",
            archive(kOraMime, {{"stack.xml", stackXml(3, 2)},
                               {"data/layer0.png", pngEncode(rgbaPng(kPic, 8))},
                               {"Thumbnails/thumbnail.png", thumbPng},
                               {"mergedimage.png", pngEncode(rgbaPng(kPic, 8))}}),
            kPic, 8, {{"pixel_format", "32bpp BGRA"}, {"thumbnail", "2x2"}});

        Png rgb16{3, 2, 16, SPNG_COLOR_TYPE_TRUECOLOR};
        for (const auto& row : kPic16)
        {
            for (const auto& px : row)
            {
                rgb16.samples.insert(rgb16.samples.end(), {px[0], px[1], px[2]});
            }
        }
        rgb16.dpi = 300;
        add("rgb16.ora", "ora",
            archive(kOraMime, {{"stack.xml", stackXml(3, 2)}, {"mergedimage.png", pngEncode(rgb16)}}),
            opaque(kPic16, 65535), 16, {{"pixel_format", "64bpp RGBA"}, {"dpi", "300.0 x 300.0"}});

        Png indexed{4, 1, 8, SPNG_COLOR_TYPE_INDEXED};
        indexed.palette = {Px{255, 0, 0, 255}, Px{0, 255, 0, 0}, Px{0, 0, 255, 128}};
        indexed.samples = {0, 1, 2, 0};
        add("palette.ora", "ora",
            archive(kOraMime, {{"mergedimage.png", pngEncode(indexed)}, {"stack.xml", stackXml(4, 1)}}),
            makeRows(4, 1, [&](uint32_t x, uint32_t) { return indexed.palette[indexed.samples[x]]; }), 8);

        Png withIcc = rgbaPng(opaque(kPic), 8);
        withIcc.icc = icc;
        add("icc_descriptor.ora", "ora",
            archive(kOraMime, {{"stack.xml", stackXml(3, 2), true, true},
                               {"mergedimage.png", pngEncode(withIcc), true, true},
                               {"Thumbnails/thumbnail.png", thumbPng, false, true}}),
            opaque(kPic), 8, {{"icc", true}, {"thumbnail", "2x2"}});
    }
    {
        const Rows preview = makeRows(3, 3, [](uint32_t x, uint32_t y) { return Px{x * 80, y * 80, 33, 255}; });
        add("rgba8.kra", "kra",
            archive(kKraMime, {{"maindoc.xml", text("<?xml version=\"1.0\"?><DOC/>")},
                               {"documentinfo.xml", text("<?xml version=\"1.0\"?><document-info/>")},
                               {"preview.png", pngEncode(rgbaPng(preview, 8))},
                               {"mergedimage.png", pngEncode(rgbaPng(kPic, 8))}}),
            kPic, 8, {{"pixel_format", "32bpp BGRA"}, {"thumbnail", "3x3"}});

        Png gray16{4, 2, 16, SPNG_COLOR_TYPE_GRAYSCALE};
        gray16.samples = {0, 1000, 30000, 65535, 0x1234, 0xFEDC, 7, 40000};
        add("gray16.kra", "kra",
            archive(kKraMime, {{"maindoc.xml", text("<DOC/>")}, {"mergedimage.png", pngEncode(gray16), false}}),
            makeRows(4, 2, [&](uint32_t x, uint32_t y) {
                const uint32_t v = gray16.samples[y * 4 + x];
                return Px{v, v, v, 65535};
            }),
            16, {{"pixel_format", "64bpp RGBA"}});
    }

    // ORA / KRA files that must be refused, including zip bombs.
    {
        const Bytes merged = pngEncode(rgbaPng(kPic, 8));
        addBad("no_merged.ora", "ora", archive(kOraMime, {{"stack.xml", stackXml(3, 2)}, {"Thumbnails/thumbnail.png", thumbPng}}),
               "no mergedimage.png: layer compositing not implemented, thumbnail never used as the image");
        addBad("wrong_mime.ora", "ora", archive("image/png", {{"mergedimage.png", merged}}), "mimetype is not image/openraster");
        addBad("kra_mime.ora", "ora", archive(kKraMime, {{"mergedimage.png", merged}}), "Krita document given to the ORA decoder");
        addBad("no_mime.kra", "kra", buildZip({{"mergedimage.png", merged}}), "no mimetype entry");
        addBad("not_png.kra", "kra", archive(kKraMime, {{"mergedimage.png", text("this is not a PNG file at all")}}),
               "mergedimage.png is not a PNG");

        // Zip bomb 1: declared size above the 1 GiB cap (refused before inflating anything).
        addBad("bomb_declared.ora", "ora",
               archive(kOraMime, {{"mergedimage.png", merged, true, false, 0xF0000000u}}), "declared size above the cap");

        // Zip bomb 2: the entry inflates to more than it declares: reading stops at the declared size.
        addBad("bomb_liar.kra", "kra", archive(kKraMime, {{"mergedimage.png", merged, true, false, 60u}}),
               "inflated data larger than declared");

        // Zip bomb 3: 64 MB ancillary chunk of zeros (about 64 KB deflated) before the image data. libspng
        // skips unknown chunks whatever their size: refused by the compression ratio of the entry.
        Bytes chunky(merged.begin(), merged.begin() + 33); // signature + IHDR
        const Bytes big = pngChunk("blOb", Bytes(64u << 20, 0));
        chunky.insert(chunky.end(), big.begin(), big.end());
        chunky.insert(chunky.end(), merged.begin() + 33, merged.end());
        addBad("bomb_chunk.kra", "kra", archive(kKraMime, {{"mergedimage.png", chunky}}), "64 MB entry inflated from about 64 KB: compression ratio guard");

        // Zip bomb 4: IHDR of 30000 x 30000 (900 Mpx), refused from the header.
        Bytes wide = merged;
        Writer ihdr;
        ihdr.be32(30000);
        ihdr.be32(30000);
        std::memcpy(wide.data() + 16, ihdr.b.data(), 8);
        const auto crc = uint32_t(crc32(0, wide.data() + 12, 17));
        Writer c;
        c.be32(crc);
        std::memcpy(wide.data() + 29, c.b.data(), 4);
        addBad("bomb_pixels.ora", "ora", archive(kOraMime, {{"mergedimage.png", wide}}), "900 Mpx image");
    }

    const std::string manifest = json{{"cases", cases}, {"bad", bad}}.dump(1);
    writeFile(out / "manifest.json", Bytes(manifest.begin(), manifest.end()));
    std::printf("%zu samples and %zu bad files written to %s\n", cases.size(), bad.size(), out.string().c_str());
    return 0;
}
catch (const std::exception& e)
{
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
}

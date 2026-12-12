// Unit tests of the img_vector helpers and of the SVG backend over memory streams.

#include <windows.h>
#include <shlwapi.h>
#include <wincodec.h>

#include <zlib.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <print>
#include <string>
#include <string_view>
#include <vector>

#include <wil/com.h>

#include "vector/backends.h"

namespace
{

int g_failures = 0;
int g_checks = 0;

#define EXPECT(cond)                                                                                                   \
    do                                                                                                                 \
    {                                                                                                                  \
        ++g_checks;                                                                                                    \
        if (!(cond))                                                                                                   \
        {                                                                                                              \
            ++g_failures;                                                                                              \
            std::println(stderr, "FAILED {}:{}: {}", __FILE__, __LINE__, #cond);                                       \
        }                                                                                                              \
    } while (0)

using wickit::vector::detail::gunzip;
using wickit::vector::detail::nestingWithin;
using wickit::vector::detail::outputSize;
using wickit::vector::detail::rootIsSvg;

std::vector<std::byte> toBytes(std::string_view s)
{
    std::vector<std::byte> out(s.size());
    std::memcpy(out.data(), s.data(), s.size());
    return out;
}

std::vector<std::byte> gzip(const std::vector<std::byte>& in)
{
    z_stream z{};
    deflateInit2(&z, Z_BEST_COMPRESSION, Z_DEFLATED, 16 + MAX_WBITS, 9, Z_DEFAULT_STRATEGY);
    std::vector<std::byte> out(deflateBound(&z, static_cast<uLong>(in.size())) + 64);
    z.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(in.data()));
    z.avail_in = static_cast<uInt>(in.size());
    z.next_out = reinterpret_cast<Bytef*>(out.data());
    z.avail_out = static_cast<uInt>(out.size());
    deflate(&z, Z_FINISH);
    out.resize(z.total_out);
    deflateEnd(&z);
    return out;
}

void put32(std::vector<std::byte>& v, uint32_t x)
{
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        v.push_back(static_cast<std::byte>((x >> shift) & 0xFF));
    }
}

void pngChunk(std::vector<std::byte>& png, const char* type, const std::vector<std::byte>& data)
{
    put32(png, static_cast<uint32_t>(data.size()));
    std::vector<std::byte> body = toBytes(std::string_view(type, 4));
    body.insert(body.end(), data.begin(), data.end());
    png.insert(png.end(), body.begin(), body.end());
    put32(png, crc32(0, reinterpret_cast<const Bytef*>(body.data()), static_cast<uInt>(body.size())));
}

// 4x4 opaque green PNG (RGB, 8 bits).
std::vector<std::byte> greenPng()
{
    std::vector<std::byte> png = toBytes(std::string_view("\x89PNG\r\n\x1A\n", 8));
    std::vector<std::byte> ihdr;
    put32(ihdr, 4);
    put32(ihdr, 4);
    for (const int b : {8, 2, 0, 0, 0})
    {
        ihdr.push_back(static_cast<std::byte>(b));
    }
    pngChunk(png, "IHDR", ihdr);
    std::vector<std::byte> raw;
    for (int y = 0; y < 4; ++y)
    {
        raw.push_back(std::byte{0});
        for (int x = 0; x < 4; ++x)
        {
            raw.insert(raw.end(), {std::byte{0}, std::byte{255}, std::byte{0}});
        }
    }
    std::vector<std::byte> idat(compressBound(static_cast<uLong>(raw.size())));
    uLongf len = static_cast<uLongf>(idat.size());
    compress(reinterpret_cast<Bytef*>(idat.data()), &len, reinterpret_cast<const Bytef*>(raw.data()),
             static_cast<uLong>(raw.size()));
    idat.resize(len);
    pngChunk(png, "IDAT", idat);
    pngChunk(png, "IEND", {});
    return png;
}

std::string base64(const std::vector<std::byte>& data)
{
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < data.size(); i += 3)
    {
        uint32_t n = static_cast<uint32_t>(data[i]) << 16;
        if (i + 1 < data.size())
        {
            n |= static_cast<uint32_t>(data[i + 1]) << 8;
        }
        if (i + 2 < data.size())
        {
            n |= static_cast<uint32_t>(data[i + 2]);
        }
        out += kAlphabet[(n >> 18) & 63];
        out += kAlphabet[(n >> 12) & 63];
        out += i + 1 < data.size() ? kAlphabet[(n >> 6) & 63] : '=';
        out += i + 2 < data.size() ? kAlphabet[n & 63] : '=';
    }
    return out;
}

struct Decoded
{
    HRESULT openHr = E_FAIL;
    HRESULT decodeHr = E_FAIL;
    wickit::ImageInfo info;
    wickit::ImageBuffer image;

    // BGRA at (x, y).
    [[nodiscard]] const std::byte* at(uint32_t x, uint32_t y) const
    {
        return image.pixels.data() + static_cast<size_t>(y) * image.stride + x * 4u;
    }
    [[nodiscard]] bool pixelIs(uint32_t x, uint32_t y, int b, int g, int r, int a, int tolerance = 2) const
    {
        if (x >= image.width || y >= image.height)
        {
            return false;
        }
        const std::byte* p = at(x, y);
        const int got[4] = {static_cast<int>(p[0]), static_cast<int>(p[1]), static_cast<int>(p[2]),
                            static_cast<int>(p[3])};
        const int want[4] = {b, g, r, a};
        for (int i = 0; i < 4; ++i)
        {
            if (std::abs(got[i] - want[i]) > tolerance)
            {
                std::println(stderr, "  pixel ({},{}) = {},{},{},{} expected {},{},{},{}", x, y, got[0], got[1], got[2],
                             got[3], b, g, r, a);
                return false;
            }
        }
        return true;
    }
};

Decoded decode(const std::vector<std::byte>& data)
{
    Decoded d;
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(data.data()), static_cast<UINT>(data.size())));
    wickit::StreamReader reader;
    if (FAILED(reader.init(stream.get())))
    {
        return d;
    }
    auto backend = wickit::vector::createSvgBackend();
    d.openHr = backend->open(reader);
    if (FAILED(d.openHr))
    {
        return d;
    }
    d.info = backend->info();
    d.decodeHr = backend->decodeFrame(reader, 0, d.image);
    return d;
}

void testRootIsSvg()
{
    EXPECT(rootIsSvg("<svg xmlns='http://www.w3.org/2000/svg'/>"));
    EXPECT(rootIsSvg("<svg>"));
    EXPECT(rootIsSvg("\xEF\xBB\xBF<?xml version=\"1.0\"?>\n<!-- c -->\n<svg width='1'>"));
    EXPECT(rootIsSvg("<?xml version='1.0'?><!DOCTYPE svg PUBLIC \"-//W3C//DTD SVG 1.1//EN\" "
                     "\"http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd\"><svg/>"));
    EXPECT(rootIsSvg("<!DOCTYPE svg [ <!ENTITY ns \"a>b]\"> ]>\r\n<svg:svg xmlns:svg='x'>"));
    EXPECT(rootIsSvg("  \n\t<svg\n>"));
    EXPECT(!rootIsSvg("<html><svg/></html>"));
    EXPECT(!rootIsSvg("<?xml version='1.0'?><svgx/>"));
    EXPECT(!rootIsSvg("<?xml version='1.0'?><rss/>"));
    EXPECT(!rootIsSvg("text <svg/>"));
    EXPECT(!rootIsSvg("<!-- unterminated <svg/>"));
    EXPECT(!rootIsSvg("<?xml"));
    EXPECT(!rootIsSvg("<sv"));
    EXPECT(!rootIsSvg(""));
    EXPECT(!rootIsSvg("\x1F\x8B\x08"));
}

void testNesting()
{
    std::string deep;
    for (int i = 0; i < 10; ++i)
    {
        deep += "<g a='>' b=\"<g>\">";
    }
    EXPECT(nestingWithin("<svg>" + deep + "</svg>", 11));
    EXPECT(!nestingWithin("<svg>" + deep + "</svg>", 10));
    EXPECT(nestingWithin("<svg><g/><g/><g></g><!-- <g><g><g> --><![CDATA[<g><g>]]><?pi <g>?></svg>", 2));
    EXPECT(!nestingWithin("<svg><g><g></g></g></svg>", 2));
    EXPECT(nestingWithin("<svg><g", 1));
    EXPECT(nestingWithin("", 1));
}

void testGunzip()
{
    const auto plain = toBytes("<svg xmlns='http://www.w3.org/2000/svg' width='4' height='4'/>");
    const auto gz = gzip(plain);
    std::vector<std::byte> out;
    EXPECT(SUCCEEDED(gunzip(gz, 1024, false, out)) && out == plain);

    // Bomb: 64 MiB of zeros inflates past a 1 MiB limit.
    std::vector<std::byte> zeros(64u * 1024 * 1024);
    const auto bomb = gzip(zeros);
    EXPECT(bomb.size() < 256 * 1024);
    EXPECT(gunzip(bomb, 1024 * 1024, false, out) == WINCODEC_ERR_IMAGESIZEOUTOFRANGE);
    EXPECT(SUCCEEDED(gunzip(bomb, 4096, true, out)) && out.size() == 4096);

    // Truncated: an error for the full read, a prefix for sniffing.
    const std::vector<std::byte> half(gz.begin(), gz.begin() + gz.size() / 2);
    EXPECT(gunzip(half, 1024, false, out) == WINCODEC_ERR_BADIMAGE);
    EXPECT(SUCCEEDED(gunzip(half, 1024, true, out)));

    // Corrupt deflate data and non-gzip input.
    auto corrupt = gz;
    for (size_t i = 10; i < corrupt.size(); ++i)
    {
        corrupt[i] = std::byte{0xFF};
    }
    EXPECT(gunzip(corrupt, 1024, false, out) == WINCODEC_ERR_BADIMAGE);
    EXPECT(gunzip(plain, 1024, false, out) == WINCODEC_ERR_UNKNOWNIMAGEFORMAT);
}

void testOutputSize()
{
    uint32_t w = 0;
    uint32_t h = 0;
    EXPECT(SUCCEEDED(outputSize(100.0f, 50.0f, 4096, w, h)) && w == 100 && h == 50);
    EXPECT(SUCCEEDED(outputSize(10.5f, 0.2f, 4096, w, h)) && w == 11 && h == 1);
    EXPECT(SUCCEEDED(outputSize(100.0001f, 50.0f, 4096, w, h)) && w == 100 && h == 50);
    EXPECT(SUCCEEDED(outputSize(10000.0f, 5000.0f, 4096, w, h)) && w == 4096 && h == 2048);
    EXPECT(SUCCEEDED(outputSize(1e30f, 1.0f, 4096, w, h)) && w == 4096 && h == 1);
    EXPECT(FAILED(outputSize(0.0f, 10.0f, 4096, w, h)));
    EXPECT(FAILED(outputSize(-1.0f, 10.0f, 4096, w, h)));
    EXPECT(FAILED(outputSize(std::numeric_limits<float>::infinity(), 10.0f, 4096, w, h)));
    EXPECT(FAILED(outputSize(std::numeric_limits<float>::quiet_NaN(), 10.0f, 4096, w, h)));
}

void testBackend()
{
    // Opaque red square on a transparent canvas, half-transparent blue square.
    const std::string svg = "<svg xmlns='http://www.w3.org/2000/svg' width='20' height='10'>"
                            "<rect x='0' y='0' width='10' height='10' fill='#ff0000'/>"
                            "<rect x='10' y='0' width='5' height='10' fill='#0000ff' fill-opacity='0.5'/>"
                            "</svg>";
    auto d = decode(toBytes(svg));
    EXPECT(d.openHr == S_OK && d.decodeHr == S_OK);
    EXPECT(d.info.width == 20 && d.info.height == 10 && d.info.hasAlpha && d.info.frameCount == 1);
    EXPECT(d.pixelIs(5, 5, 0, 0, 255, 255));
    EXPECT(d.pixelIs(12, 5, 255, 0, 0, 128)); // straight alpha: full blue, alpha 0.5
    EXPECT(d.pixelIs(17, 5, 0, 0, 0, 0));

    // Same through gzip.
    auto z = decode(gzip(toBytes(svg)));
    EXPECT(z.openHr == S_OK && z.decodeHr == S_OK && z.pixelIs(5, 5, 0, 0, 255, 255));

    // Not SVG / broken SVG.
    EXPECT(decode(toBytes("<?xml version='1.0'?><html/>")).openHr == WINCODEC_ERR_UNKNOWNIMAGEFORMAT);
    EXPECT(decode(toBytes("<svg xmlns='http://www.w3.org/2000/svg'><rect></svg>")).openHr == WINCODEC_ERR_BADHEADER);
    EXPECT(decode(toBytes("<svg xmlns='http://www.w3.org/2000/svg' width='0' height='10'/>")).openHr ==
           WINCODEC_ERR_BADHEADER);

    // Huge declared size: scaled down to 4096 on the long side, still drawn.
    auto big = decode(toBytes("<svg xmlns='http://www.w3.org/2000/svg' width='100000' height='50000'>"
                              "<rect width='100000' height='50000' fill='#00ff00'/></svg>"));
    EXPECT(big.openHr == S_OK && big.info.width == 4096 && big.info.height == 2048);
    EXPECT(big.pixelIs(4095, 2047, 0, 255, 0, 255));

    // External files are never read: an absolute path to a real PNG renders nothing.
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring png(exe);
    png = png.substr(0, png.find_last_of(L'\\') + 1) + L"test_vector_external.png";
    const auto pngData = greenPng();
    {
        FILE* f = nullptr;
        if (_wfopen_s(&f, png.c_str(), L"wb") == 0 && f)
        {
            fwrite(pngData.data(), 1, pngData.size(), f);
            fclose(f);
        }
    }
    std::string pngUtf8(png.size(), '\0');
    for (size_t i = 0; i < png.size(); ++i)
    {
        pngUtf8[i] = static_cast<char>(png[i] < 0x80 ? png[i] : '_');
    }
    const std::string external = "<svg xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink' "
                                 "width='8' height='8'><image width='8' height='8' xlink:href='" +
                                 pngUtf8 + "'/><image width='8' height='8' href='file:///" + pngUtf8 + "'/></svg>";
    auto ext = decode(toBytes(external));
    EXPECT(ext.openHr == S_OK && ext.decodeHr == S_OK);
    EXPECT(ext.pixelIs(4, 4, 0, 0, 0, 0, 0));
    DeleteFileW(png.c_str());
    // Control: the same PNG as a data: URL is drawn.
    const std::string embedded = "<svg xmlns='http://www.w3.org/2000/svg' width='8' height='8'><image width='8' "
                                 "height='8' href='data:image/png;base64," +
                                 base64(pngData) + "'/></svg>";
    auto emb = decode(toBytes(embedded));
    EXPECT(emb.openHr == S_OK && emb.decodeHr == S_OK && emb.pixelIs(4, 4, 0, 255, 0, 255));

    // Text: the Windows fonts are loaded once per process; a second document reuses them.
    const std::string text = "<svg xmlns='http://www.w3.org/2000/svg' width='200' height='40'>"
                             "<text x='0' y='30' font-family='Arial' font-size='30' fill='#000'>WWWW</text></svg>";
    const auto t0 = std::chrono::steady_clock::now();
    auto t = decode(toBytes(text));
    const auto t1 = std::chrono::steady_clock::now();
    const auto again_start = t1;
    auto again = decode(toBytes(text));
    const auto t3 = std::chrono::steady_clock::now();
    EXPECT(t.openHr == S_OK && t.decodeHr == S_OK && again.openHr == S_OK);
    size_t inked = 0;
    for (uint32_t y = 0; y < t.image.height; ++y)
    {
        for (uint32_t x = 0; x < t.image.width; ++x)
        {
            inked += static_cast<int>(t.at(x, y)[3]) > 128 ? 1 : 0;
        }
    }
    EXPECT(inked > 200); // glyphs drawn (Arial is part of every Windows installation)
    std::println("text: first document {} ms (font loading), second {} ms, {} inked pixels",
                 std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count(),
                 std::chrono::duration_cast<std::chrono::milliseconds>(t3 - again_start).count(), inked);
}

} // namespace

int main()
{
    testRootIsSvg();
    testNesting();
    testGunzip();
    testOutputSize();
    testBackend();
    std::println("{} checks, {} failure(s)", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

// Unit tests for wickit_core. Minimal harness: no external test framework needed.

#include <windows.h>
#include <shlwapi.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <limits>
#include <print>
#include <string>
#include <vector>

#include <wil/com.h>

#include "wickit/core/byte_reader.h"
#include "wickit/core/image.h"
#include "wickit/core/orientation.h"
#include "wickit/core/stream_reader.h"
#include "wickit/core/text.h"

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

template <size_t N> std::array<std::byte, N> bytes(const unsigned char (&raw)[N])
{
    std::array<std::byte, N> out{};
    for (size_t i = 0; i < N; ++i)
    {
        out[i] = static_cast<std::byte>(raw[i]);
    }
    return out;
}

wil::com_ptr<IStream> memoryStream(const std::vector<std::byte>& data)
{
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(data.data()), static_cast<UINT>(data.size())));
    return stream;
}

void testByteReader()
{
    const unsigned char raw[] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 'R', 'I', 'F', 'F'};
    const auto data = bytes(raw);
    wickit::ByteReader r(data);

    EXPECT(r.size() == 12);
    EXPECT(r.u16le() == 0x0201);
    EXPECT(r.u16be() == 0x0304);
    EXPECT(r.position() == 4);
    EXPECT(r.u32le() == 0x08070605u);
    EXPECT(r.startsWith("RIFF"));
    EXPECT(!r.startsWith("RIFX"));
    EXPECT(r.position() == 8); // startsWith never moves the cursor

    // Reading past the end fails and leaves the cursor untouched.
    EXPECT(r.skip(2));
    EXPECT(!r.u32be().has_value());
    EXPECT(r.position() == 10);
    EXPECT(r.u16be() == ('F' << 8 | 'F'));
    EXPECT(!r.u8().has_value());
    EXPECT(r.remaining() == 0);

    EXPECT(!r.seek(13));
    EXPECT(r.seek(12));
    EXPECT(!r.skip(1));
    EXPECT(r.seek(0));
    EXPECT(r.u64be() == 0x0102030405060708ull);
    EXPECT(!r.bytes(5).has_value());
    const auto tail = r.bytes(4);
    EXPECT(tail.has_value() && tail->size() == 4);
    EXPECT(!r.startsWith(std::string_view("x")));

    wickit::ByteReader empty;
    EXPECT(empty.size() == 0 && !empty.u8().has_value() && empty.startsWith(std::string_view()));
}

void testStreamReader()
{
    std::vector<std::byte> data(100);
    for (size_t i = 0; i < data.size(); ++i)
    {
        data[i] = static_cast<std::byte>(i);
    }
    auto stream = memoryStream(data);
    EXPECT(stream);

    // The stream position at init() becomes the origin.
    LARGE_INTEGER ten{};
    ten.QuadPart = 10;
    EXPECT(SUCCEEDED(stream->Seek(ten, STREAM_SEEK_SET, nullptr)));

    wickit::StreamReader reader;
    EXPECT(!reader.valid());
    EXPECT(reader.init(nullptr) == E_INVALIDARG);
    EXPECT(SUCCEEDED(reader.init(stream.get())));
    EXPECT(reader.size() == 90);

    std::array<std::byte, 4> four{};
    EXPECT(SUCCEEDED(reader.read(four)));
    EXPECT(four[0] == std::byte{10} && four[3] == std::byte{13});
    EXPECT(reader.tell() == 4);

    EXPECT(SUCCEEDED(reader.readAt(86, four)));
    EXPECT(four[3] == std::byte{99});
    EXPECT(reader.tell() == 4); // readAt leaves the cursor alone

    constexpr HRESULT eof = HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);
    EXPECT(reader.readAt(87, four) == eof);
    EXPECT(reader.readAt(std::numeric_limits<uint64_t>::max() - 1, four) == eof); // no overflow
    EXPECT(reader.seek(91) == eof);
    EXPECT(SUCCEEDED(reader.seek(88)));
    EXPECT(reader.read(four) == eof);
    EXPECT(reader.tell() == 88);

    size_t got = 0;
    EXPECT(SUCCEEDED(reader.readSome(four, got)));
    EXPECT(got == 2 && reader.tell() == 90);
    EXPECT(SUCCEEDED(reader.readSome(four, got)));
    EXPECT(got == 0);

    std::vector<std::byte> header;
    EXPECT(SUCCEEDED(reader.readHeader(16, header)));
    EXPECT(header.size() == 16 && header[0] == std::byte{10});
    EXPECT(SUCCEEDED(reader.readHeader(1000, header)));
    EXPECT(header.size() == 90);

    std::vector<std::byte> all;
    EXPECT(FAILED(reader.readAll(89, all)));
    EXPECT(SUCCEEDED(reader.readAll(90, all)));
    EXPECT(all.size() == 90 && all[89] == std::byte{99});
}

void testImage()
{
    wickit::PixelFormat f{};
    EXPECT(wickit::fromWicGuid(GUID_WICPixelFormat64bppRGBAHalf, f) && f == wickit::PixelFormat::RgbaHalf);
    EXPECT(!wickit::fromWicGuid(GUID_WICPixelFormat24bppBGR, f));
    EXPECT(IsEqualGUID(wickit::toWicGuid(wickit::PixelFormat::Bgra8), GUID_WICPixelFormat32bppBGRA));
    EXPECT(wickit::bytesPerPixel(wickit::PixelFormat::RgbaFloat) == 16);

    uint32_t stride = 0;
    size_t size = 0;
    EXPECT(SUCCEEDED(wickit::checkedImageSize(3, 2, wickit::PixelFormat::Rgba16, wickit::kDefaultMaxPixels, stride, size)));
    EXPECT(stride == 24 && size == 48);
    EXPECT(wickit::checkedImageSize(0, 2, wickit::PixelFormat::Bgra8, wickit::kDefaultMaxPixels, stride, size) ==
           WINCODEC_ERR_IMAGESIZEOUTOFRANGE);
    EXPECT(wickit::checkedImageSize(10001, 10000, wickit::PixelFormat::Bgra8, wickit::kDefaultMaxPixels, stride, size) ==
           WINCODEC_ERR_IMAGESIZEOUTOFRANGE);
    // Header lying about its size: 2^32-1 wide must be refused even with no pixel limit.
    EXPECT(wickit::checkedImageSize(0xFFFFFFFFu, 1, wickit::PixelFormat::RgbaFloat, UINT64_MAX, stride, size) ==
           WINCODEC_ERR_IMAGESIZEOUTOFRANGE);

    wickit::ImageBuffer image;
    EXPECT(SUCCEEDED(image.allocate(4, 3, wickit::PixelFormat::Bgra8)));
    for (size_t i = 0; i < image.pixels.size(); ++i)
    {
        image.pixels[i] = static_cast<std::byte>(i);
    }
    std::vector<std::byte> out(64, std::byte{0xEE});
    // 2x2 at (1,1) into a 10-byte stride; the last row needs only 8 bytes.
    EXPECT(SUCCEEDED(image.copyTo({1, 1, 2, 2}, 10, std::span(out).first(18))));
    EXPECT(out[0] == std::byte{20} && out[7] == std::byte{27});
    EXPECT(out[8] == std::byte{0xEE});
    EXPECT(out[10] == std::byte{36} && out[17] == std::byte{43});
    EXPECT(image.copyTo({1, 1, 2, 2}, 10, std::span(out).first(17)) == WINCODEC_ERR_INSUFFICIENTBUFFER);
    EXPECT(image.copyTo({3, 0, 2, 1}, 16, out) == E_INVALIDARG);
    EXPECT(image.copyTo({0, 0, 1, 1}, 3, out) == E_INVALIDARG);
    EXPECT(image.copyTo({0, 0, 0, 1}, 16, out) == E_INVALIDARG);
}

void testText()
{
    EXPECT(wickit::toUtf8(L"café") == "caf\xc3\xa9");
    EXPECT(wickit::toUtf16("caf\xc3\xa9") == L"café");
    GUID g{};
    EXPECT(wickit::guidFromString(L"{1B7CFAF4-713F-473C-BBCD-6137425FAEAF}", g));
    EXPECT(IsEqualGUID(g, GUID_ContainerFormatPng));
    EXPECT(wickit::guidToString(g) == "{1B7CFAF4-713F-473C-BBCD-6137425FAEAF}");
    EXPECT(!wickit::guidFromString(L"1B7CFAF4-713F-473C-BBCD-6137425FAEAF", g));
    EXPECT(wickit::hresultToString(E_INVALIDARG).starts_with("0x80070057"));
}

} // namespace

// Minimal TIFF: header, IFD0 with Orientation (and optionally an XMP packet).
std::vector<std::byte> tiff(bool big, uint16_t orientation, bool withTag = true, bool withXmp = false, uint16_t magic = 42)
{
    std::vector<std::byte> v;
    const auto p16 = [&](uint16_t x) {
        v.push_back(static_cast<std::byte>(big ? x >> 8 : x & 0xFF));
        v.push_back(static_cast<std::byte>(big ? x & 0xFF : x >> 8));
    };
    const auto p32 = [&](uint32_t x) {
        if (big)
        {
            p16(static_cast<uint16_t>(x >> 16));
            p16(static_cast<uint16_t>(x & 0xFFFF));
        }
        else
        {
            p16(static_cast<uint16_t>(x & 0xFFFF));
            p16(static_cast<uint16_t>(x >> 16));
        }
    };
    v.push_back(static_cast<std::byte>(big ? 'M' : 'I'));
    v.push_back(static_cast<std::byte>(big ? 'M' : 'I'));
    p16(magic);
    p32(8);
    const std::string xmp = "<x:xmpmeta tiff:Orientation=\"6\"/>";
    const uint16_t entries = static_cast<uint16_t>((withTag ? 1 : 0) + (withXmp ? 1 : 0));
    p16(entries);
    if (withTag)
    {
        p16(274);
        p16(3);
        p32(1);
        p16(orientation);
        p16(0);
    }
    if (withXmp)
    {
        p16(700);
        p16(1);
        p32(static_cast<uint32_t>(xmp.size()));
        p32(static_cast<uint32_t>(8 + 2 + entries * 12 + 4));
    }
    p32(0); // next IFD
    if (withXmp)
    {
        for (const char c : xmp)
        {
            v.push_back(static_cast<std::byte>(c));
        }
    }
    return v;
}

HRESULT locateIn(const std::vector<std::byte>& file, wickit::orientation::Location& loc)
{
    const wickit::orientation::ReadFn read = [&](uint64_t off, std::span<std::byte> out) -> HRESULT {
        if (off > file.size() || out.size() > file.size() - off)
        {
            return E_FAIL;
        }
        std::memcpy(out.data(), file.data() + off, out.size());
        return S_OK;
    };
    return wickit::orientation::locate(read, file.size(), loc);
}

void testOrientation()
{
    using wickit::orientation::Op;
    using wickit::orientation::apply;
    // Known EXIF cases: right = 90 CW, from normal -> 6; left from normal -> 8; 180 -> 3; flips -> 2 and 4.
    EXPECT(apply(1, Op::Right) == 6);
    EXPECT(apply(1, Op::Left) == 8);
    EXPECT(apply(1, Op::Rotate180) == 3);
    EXPECT(apply(1, Op::FlipHorizontal) == 2);
    EXPECT(apply(1, Op::FlipVertical) == 4);
    EXPECT(apply(6, Op::Right) == 3);
    EXPECT(apply(6, Op::Left) == 1);
    EXPECT(apply(8, Op::Left) == 3);
    EXPECT(apply(2, Op::Rotate180) == 4);
    EXPECT(apply(5, Op::Right) == 2); // transpose then 90 CW = mirror H
    EXPECT(apply(0, Op::Right) == 0 && apply(9, Op::Left) == 0);
    for (uint16_t o = 1; o <= 8; ++o)
    {
        EXPECT(apply(apply(o, Op::Right), Op::Left) == o);
        EXPECT(apply(apply(apply(apply(o, Op::Right), Op::Right), Op::Right), Op::Right) == o);
        EXPECT(apply(apply(o, Op::Rotate180), Op::Rotate180) == o);
        EXPECT(apply(apply(o, Op::FlipHorizontal), Op::FlipHorizontal) == o);
        EXPECT(apply(apply(o, Op::FlipVertical), Op::FlipVertical) == o);
        EXPECT(apply(apply(o, Op::Right), Op::Right) == apply(o, Op::Rotate180));
        EXPECT(apply(apply(o, Op::FlipHorizontal), Op::FlipVertical) == apply(o, Op::Rotate180));
        EXPECT(apply(o, Op::Right) >= 1 && apply(o, Op::Right) <= 8);
    }

    wickit::orientation::Location loc;
    for (const bool big : {false, true})
    {
        auto f = tiff(big, 6);
        EXPECT(SUCCEEDED(locateIn(f, loc)) && loc.value == 6 && loc.bigEndian == big && loc.valueOffset == 18 &&
               !loc.xmpDigitOffset);
        f = tiff(big, 3, true, true);
        EXPECT(SUCCEEDED(locateIn(f, loc)) && loc.value == 3 && loc.xmpDigitOffset && loc.xmpValue == 6 &&
               std::to_integer<char>(f[*loc.xmpDigitOffset]) == '6');
    }
    EXPECT(locateIn(tiff(false, 1, false), loc) == HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    EXPECT(locateIn(tiff(false, 9), loc) == HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
    EXPECT(locateIn(tiff(false, 1, true, false, 0x4F52), loc) == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
    EXPECT(locateIn(tiff(false, 1, true, false, 43), loc) == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
    auto bad = tiff(false, 1);
    bad.resize(12); // IFD0 entries cut off
    EXPECT(locateIn(bad, loc) == HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
    bad = tiff(false, 1);
    bad[4] = std::byte{0xFF};
    bad[5] = std::byte{0xFF}; // IFD0 offset far past the end
    EXPECT(FAILED(locateIn(bad, loc)));
    std::vector<std::byte> jpeg{std::byte{0xFF}, std::byte{0xD8}, std::byte{0xFF}, std::byte{0xE1}, std::byte{0}, std::byte{4},
                                std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}};
    EXPECT(locateIn(jpeg, loc) == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
    EXPECT(FAILED(locateIn({}, loc)));
}

int main()
{
    testByteReader();
    testStreamReader();
    testImage();
    testText();
    testOrientation();
    std::println("{} checks, {} failure(s)", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

// Unit tests for omni_core. Minimal harness: no external test framework needed.

#include <windows.h>
#include <shlwapi.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <limits>
#include <print>
#include <vector>

#include <wil/com.h>

#include "omni/core/byte_reader.h"
#include "omni/core/image.h"
#include "omni/core/stream_reader.h"
#include "omni/core/text.h"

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
    omni::ByteReader r(data);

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

    omni::ByteReader empty;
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

    omni::StreamReader reader;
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
    omni::PixelFormat f{};
    EXPECT(omni::fromWicGuid(GUID_WICPixelFormat64bppRGBAHalf, f) && f == omni::PixelFormat::RgbaHalf);
    EXPECT(!omni::fromWicGuid(GUID_WICPixelFormat24bppBGR, f));
    EXPECT(IsEqualGUID(omni::toWicGuid(omni::PixelFormat::Bgra8), GUID_WICPixelFormat32bppBGRA));
    EXPECT(omni::bytesPerPixel(omni::PixelFormat::RgbaFloat) == 16);

    uint32_t stride = 0;
    size_t size = 0;
    EXPECT(SUCCEEDED(omni::checkedImageSize(3, 2, omni::PixelFormat::Rgba16, omni::kDefaultMaxPixels, stride, size)));
    EXPECT(stride == 24 && size == 48);
    EXPECT(omni::checkedImageSize(0, 2, omni::PixelFormat::Bgra8, omni::kDefaultMaxPixels, stride, size) ==
           WINCODEC_ERR_IMAGESIZEOUTOFRANGE);
    EXPECT(omni::checkedImageSize(10001, 10000, omni::PixelFormat::Bgra8, omni::kDefaultMaxPixels, stride, size) ==
           WINCODEC_ERR_IMAGESIZEOUTOFRANGE);
    // Header lying about its size: 2^32-1 wide must be refused even with no pixel limit.
    EXPECT(omni::checkedImageSize(0xFFFFFFFFu, 1, omni::PixelFormat::RgbaFloat, UINT64_MAX, stride, size) ==
           WINCODEC_ERR_IMAGESIZEOUTOFRANGE);

    omni::ImageBuffer image;
    EXPECT(SUCCEEDED(image.allocate(4, 3, omni::PixelFormat::Bgra8)));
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
    EXPECT(omni::toUtf8(L"café") == "caf\xc3\xa9");
    EXPECT(omni::toUtf16("caf\xc3\xa9") == L"café");
    GUID g{};
    EXPECT(omni::guidFromString(L"{1B7CFAF4-713F-473C-BBCD-6137425FAEAF}", g));
    EXPECT(IsEqualGUID(g, GUID_ContainerFormatPng));
    EXPECT(omni::guidToString(g) == "{1B7CFAF4-713F-473C-BBCD-6137425FAEAF}");
    EXPECT(!omni::guidFromString(L"1B7CFAF4-713F-473C-BBCD-6137425FAEAF", g));
    EXPECT(omni::hresultToString(E_INVALIDARG).starts_with("0x80070057"));
}

} // namespace

int main()
{
    testByteReader();
    testStreamReader();
    testImage();
    testText();
    std::println("{} checks, {} failure(s)", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

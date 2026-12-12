// Backend-level checks of img_pro that WIC cannot reach yet: JPEG 2000 reduce factor
// (resolution levels discarded, CLAUDE.md §7.2), compared with the full decode.
//
//   test_pro_backends <pro.e2e samples dir>

#include <windows.h>
#include <shlwapi.h>

#include <algorithm>
#include <cstring>
#include <string_view>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <print>
#include <vector>
#include <string>

#include <wil/com.h>

#include "wickit/core/exif.h"
#include "pro/backends.h"

namespace
{

int g_failures = 0;

void expect(bool cond, const std::string& message)
{
    if (!cond)
    {
        ++g_failures;
        std::println("FAILED: {}", message);
    }
}

bool decode(const std::filesystem::path& file, bool container, uint32_t reduce, wickit::ImageBuffer& out)
{
    wil::com_ptr_nothrow<IStream> stream;
    if (FAILED(SHCreateStreamOnFileEx(file.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, FILE_ATTRIBUTE_NORMAL, FALSE,
                                      nullptr, &stream)))
    {
        return false;
    }
    wickit::StreamReader reader;
    auto backend = wickit::pro::createJpeg2000Backend(container, reduce);
    return SUCCEEDED(reader.init(stream.get())) && SUCCEEDED(backend->open(reader)) &&
           SUCCEEDED(backend->decodeFrame(reader, 0, out)) && out.width == backend->info().width &&
           out.height == backend->info().height;
}

// EXR "preview" attribute as embedded thumbnail (CLAUDE.md §7.2).
void testExrPreview(const std::filesystem::path& dir)
{
    for (const auto& [name, thumb] : {std::pair{"preview.exr", true}, std::pair{"rgba_half_zip.exr", false}})
    {
        wil::com_ptr_nothrow<IStream> stream;
        if (FAILED(SHCreateStreamOnFileEx((dir / name).c_str(), STGM_READ | STGM_SHARE_DENY_WRITE,
                                          FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &stream)))
        {
            expect(false, std::string(name) + ": file missing");
            continue;
        }
        wickit::StreamReader reader;
        auto backend = wickit::pro::createExrBackend();
        expect(SUCCEEDED(reader.init(stream.get())) && SUCCEEDED(backend->open(reader)), std::string(name) + ": open");
        wickit::ImageBuffer image;
        const HRESULT hr = backend->embeddedImage(reader, wickit::Backend::EmbeddedImage::Thumbnail, image);
        if (!thumb)
        {
            expect(hr == WINCODEC_ERR_CODECNOTHUMBNAIL, std::string(name) + ": no preview attribute -> no thumbnail");
            continue;
        }
        expect(SUCCEEDED(hr) && image.width == 3 && image.height == 2 && image.format == wickit::PixelFormat::Bgra8,
               "preview.exr: 3x2 BGRA thumbnail");
        if (SUCCEEDED(hr) && image.width == 3 && image.height == 2)
        {
            // pixel (2,1): r = 10 + 2*50, g = 20 + 100, b = 30, a = 255 (BGRA order)
            const auto* p = reinterpret_cast<const uint8_t*>(image.pixels.data()) + image.stride + 2 * 4;
            expect(p[0] == 30 && p[1] == 120 && p[2] == 110 && p[3] == 255, "preview.exr: pixel values");
        }
        expect(backend->embeddedImage(reader, wickit::Backend::EmbeddedImage::Preview, image) ==
                   WINCODEC_ERR_CODECNOTHUMBNAIL,
               "preview.exr: no separate large preview");
    }
}

std::vector<std::byte> readFile(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    const std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::byte> out(raw.size());
    std::memcpy(out.data(), raw.data(), raw.size());
    return out;
}

// Opens `bytes` with `backend` and reads its metadata; the EXIF blob must be accepted by the core's rebuild.
HRESULT metadataOf(wickit::Backend& backend, const std::vector<std::byte>& bytes, wickit::Backend::Metadata& out)
{
    wil::com_ptr_nothrow<IStream> stream;
    stream.attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(bytes.data()), static_cast<UINT>(bytes.size())));
    wickit::StreamReader reader;
    if (!stream || FAILED(reader.init(stream.get())) || FAILED(backend.open(reader)))
    {
        return E_FAIL;
    }
    return backend.metadata(reader, out);
}

bool contains(const std::vector<std::byte>& blob, std::string_view text)
{
    return std::search(blob.begin(), blob.end(), text.begin(), text.end(),
                       [](std::byte a, char b) { return a == static_cast<std::byte>(b); }) != blob.end();
}

void be32(std::vector<std::byte>& v, uint32_t x)
{
    for (int s = 24; s >= 0; s -= 8)
    {
        v.push_back(static_cast<std::byte>((x >> s) & 0xff));
    }
}

void appendBox(std::vector<std::byte>& file, std::string_view type, std::span<const uint8_t> uuid,
               std::string_view payload)
{
    be32(file, static_cast<uint32_t>(8 + uuid.size() + payload.size()));
    for (const char c : type)
    {
        file.push_back(static_cast<std::byte>(c));
    }
    for (const uint8_t u : uuid)
    {
        file.push_back(static_cast<std::byte>(u));
    }
    for (const char c : payload)
    {
        file.push_back(static_cast<std::byte>(c));
    }
}

// Metadata of the formats that have none of their own: EXR attributes, DPX header strings, JP2 UUID boxes.
void testMetadata(const std::filesystem::path& dir)
{
    {
        auto backend = wickit::pro::createExrBackend();
        wickit::Backend::Metadata m;
        expect(SUCCEEDED(metadataOf(*backend, readFile(dir / "preview.exr"), m)) && !m.exif.empty(), "exr: metadata");
        expect(contains(m.exif, "ExrOwner") && contains(m.exif, "ExrComment") && contains(m.exif, "2024:05:06 07:08:09"),
               "exr: owner, comments and capture date in the EXIF block");
        std::vector<std::byte> rebuilt;
        expect(SUCCEEDED(wickit::exif::rebuild(m.exif, {}, rebuilt)), "exr: EXIF block parses");
        // GPS: latitude -33.5 -> S, 33 deg 30 min 0 s.
        expect(contains(m.exif, "S"), "exr: GPS latitude reference");
        auto plain = wickit::pro::createExrBackend();
        wickit::Backend::Metadata none;
        expect(metadataOf(*plain, readFile(dir / "rgba_half_zip.exr"), none) == S_FALSE && none.exif.empty(),
               "exr: no attributes, no metadata");
    }
    {
        // DPX: strings of the generic header.
        auto bytes = readFile(dir / "rgb8_be.dpx");
        const auto put = [&](size_t offset, std::string_view text) {
            std::memcpy(bytes.data() + offset, text.data(), text.size());
        };
        put(160, "DpxCreator");
        put(260, "DpxProject");
        put(460, "DpxCopyright");
        put(136, "2023:11:12:13:14:15:UTC");
        auto backend = wickit::pro::createDpxBackend();
        wickit::Backend::Metadata m;
        expect(SUCCEEDED(metadataOf(*backend, bytes, m)) && !m.exif.empty(), "dpx: metadata");
        expect(contains(m.exif, "DpxCreator") && contains(m.exif, "DpxProject") && contains(m.exif, "DpxCopyright") &&
                   contains(m.exif, "2023:11:12 13:14:15"),
               "dpx: header strings and creation date");
        auto fresh = wickit::pro::createDpxBackend();
        wickit::Backend::Metadata none;
        expect(metadataOf(*fresh, readFile(dir / "rgb8_be.dpx"), none) == S_FALSE, "dpx: undefined strings -> no metadata");
        // 0xFF filled (undefined) strings are not shown.
        auto ones = readFile(dir / "rgb8_be.dpx");
        std::memset(ones.data() + 160, 0xFF, 100);
        auto again = wickit::pro::createDpxBackend();
        wickit::Backend::Metadata filled;
        expect(metadataOf(*again, ones, filled) == S_FALSE || !contains(filled.exif, "\xFF"), "dpx: 0xFF strings sanitized");
    }
    {
        // JP2: XMP and EXIF in uuid boxes after the codestream, a bogus box length ends the walk.
        static constexpr uint8_t kXmp[16] = {0xBE, 0x7A, 0xCF, 0xCB, 0x97, 0xA9, 0x42, 0xE8,
                                             0x9C, 0x71, 0x99, 0x94, 0x91, 0xE3, 0xAF, 0xAC};
        static constexpr uint8_t kExif[16] = {'J', 'p', 'g', 'T', 'i', 'f', 'f', 'E', 'x', 'i', 'f', '-', '>', 'J', 'P', '2'};
        auto file = readFile(dir / "rgb8.jp2");
        appendBox(file, "uuid", kXmp, "<x:xmpmeta xmlns:x='adobe:ns:meta/'/>");
        std::string tiff = std::string("Exif\0\0", 6) + std::string("II*\0\x08\0\0\0\0\0\0\0\0\0", 14);
        appendBox(file, "uuid", kExif, tiff);
        auto backend = wickit::pro::createJp2Backend();
        wickit::Backend::Metadata m;
        expect(SUCCEEDED(metadataOf(*backend, file, m)) && contains(m.xmp, "xmpmeta") && !m.exif.empty(),
               "jp2: XMP and EXIF boxes");
        // Truncated inside the last box and with a length larger than the file: no crash, XMP still read.
        auto cut = file;
        cut.resize(cut.size() - 5);
        auto backend2 = wickit::pro::createJp2Backend();
        wickit::Backend::Metadata m2;
        expect(SUCCEEDED(metadataOf(*backend2, cut, m2)) && contains(m2.xmp, "xmpmeta") && m2.exif.empty(),
               "jp2: truncated last box ignored");
        auto plain = wickit::pro::createJp2Backend();
        wickit::Backend::Metadata none;
        expect(metadataOf(*plain, readFile(dir / "rgb8.jp2"), none) == S_FALSE, "jp2: no metadata boxes");
    }
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2)
    {
        std::println(stderr, "usage: test_pro_backends <samples dir>");
        return 1;
    }
    const std::filesystem::path dir = argv[1];
    struct Case
    {
        const wchar_t* name;
        bool container;
    };
    for (const Case c : {Case{L"rgb8.jp2", true}, Case{L"gray12.j2c", false}, Case{L"sycc420.jpc", false}})
    {
        const std::string name = std::filesystem::path(c.name).string();
        wickit::ImageBuffer full;
        expect(decode(dir / c.name, c.container, 0, full), name + ": full decode");
        // numresolution = 3 in the generator: levels 1 and 2 are available, 3 is not.
        for (uint32_t reduce = 1; reduce <= 2; ++reduce)
        {
            wickit::ImageBuffer reduced;
            const bool ok = decode(dir / c.name, c.container, reduce, reduced);
            expect(ok, std::format("{}: reduce {} decodes", name, reduce));
            const uint32_t div = 1u << reduce;
            expect(reduced.width == (full.width + div - 1) / div && reduced.height == (full.height + div - 1) / div,
                   std::format("{}: reduce {} size {}x{}", name, reduce, reduced.width, reduced.height));
            if (ok && full.width > 0)
            {
                // Top-left pixel: low-pass of a smooth image, close to the full-resolution one.
                const size_t bpp = wickit::bytesPerPixel(full.format);
                int worst = 0;
                for (size_t i = 0; i < bpp; ++i)
                {
                    worst = std::max(worst, std::abs(std::to_integer<int>(full.pixels[i]) -
                                                     std::to_integer<int>(reduced.pixels[i])));
                }
                std::println("{} reduce {}: {}x{}, top-left byte diff {}", name, reduce, reduced.width, reduced.height, worst);
            }
        }
        wickit::ImageBuffer none;
        expect(!decode(dir / c.name, c.container, 3, none), name + ": reduce 3 refused (only 3 resolution levels)");
    }
    testExrPreview(dir);
    testMetadata(dir);
    std::println("{} failure(s)", g_failures);
    return g_failures == 0 ? 0 : 1;
}

// Backend-level checks of img_pro that WIC cannot reach yet: JPEG 2000 reduce factor
// (resolution levels discarded, CLAUDE.md §7.2), compared with the full decode.
//
//   test_pro_backends <pro.e2e samples dir>

#include <windows.h>
#include <shlwapi.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <filesystem>
#include <print>
#include <string>

#include <wil/com.h>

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

bool decode(const std::filesystem::path& file, bool container, uint32_t reduce, omni::ImageBuffer& out)
{
    wil::com_ptr_nothrow<IStream> stream;
    if (FAILED(SHCreateStreamOnFileEx(file.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, FILE_ATTRIBUTE_NORMAL, FALSE,
                                      nullptr, &stream)))
    {
        return false;
    }
    omni::StreamReader reader;
    auto backend = omni::pro::createJpeg2000Backend(container, reduce);
    return SUCCEEDED(reader.init(stream.get())) && SUCCEEDED(backend->open(reader)) &&
           SUCCEEDED(backend->decodeFrame(reader, 0, out)) && out.width == backend->info().width &&
           out.height == backend->info().height;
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
        omni::ImageBuffer full;
        expect(decode(dir / c.name, c.container, 0, full), name + ": full decode");
        // numresolution = 3 in the generator: levels 1 and 2 are available, 3 is not.
        for (uint32_t reduce = 1; reduce <= 2; ++reduce)
        {
            omni::ImageBuffer reduced;
            const bool ok = decode(dir / c.name, c.container, reduce, reduced);
            expect(ok, std::format("{}: reduce {} decodes", name, reduce));
            const uint32_t div = 1u << reduce;
            expect(reduced.width == (full.width + div - 1) / div && reduced.height == (full.height + div - 1) / div,
                   std::format("{}: reduce {} size {}x{}", name, reduce, reduced.width, reduced.height));
            if (ok && full.width > 0)
            {
                // Top-left pixel: low-pass of a smooth image, close to the full-resolution one.
                const size_t bpp = omni::bytesPerPixel(full.format);
                int worst = 0;
                for (size_t i = 0; i < bpp; ++i)
                {
                    worst = std::max(worst, std::abs(std::to_integer<int>(full.pixels[i]) -
                                                     std::to_integer<int>(reduced.pixels[i])));
                }
                std::println("{} reduce {}: {}x{}, top-left byte diff {}", name, reduce, reduced.width, reduced.height, worst);
            }
        }
        omni::ImageBuffer none;
        expect(!decode(dir / c.name, c.container, 3, none), name + ": reduce 3 refused (only 3 resolution levels)");
    }
    std::println("{} failure(s)", g_failures);
    return g_failures == 0 ? 0 : 1;
}

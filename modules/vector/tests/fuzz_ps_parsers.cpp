// libFuzzer harness for the EPS / AI parsers (CLAUDE.md §9): DOS EPS header, DSC comments,
// trailer bounding box, EPSI preview, XMP thumbnail, Illustrator markers. The backends are fuzzed
// as well (fuzz_backend.cpp with the EPS and AI factories); this harness reaches the parsers
// without PDFium, WIC or Ghostscript in the way.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "vector/backends.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    namespace d = wickit::vector::detail;
    const std::span bytes(reinterpret_cast<const std::byte*>(data), size);
    const std::string_view text(reinterpret_cast<const char*>(data), size);

    d::DosEpsHeader dos;
    (void)d::parseDosEpsHeader(bytes, size, dos);

    d::PsHeader header;
    if (SUCCEEDED(d::parsePsHeader(text, header)))
    {
        wickit::ImageBuffer preview;
        if (SUCCEEDED(d::decodeEpsiPreview(text, header, preview)))
        {
            volatile std::byte sink{};
            for (const auto b : preview.pixels)
            {
                sink = sink ^ b;
            }
        }
    }
    d::BoundingBox box;
    (void)d::parseTrailerBoundingBox(text, box);

    std::vector<std::byte> jpeg;
    (void)d::findXmpThumbnail(text, 64 * 1024, jpeg);
    (void)d::mentionsIllustrator(text);
    return 0;
}

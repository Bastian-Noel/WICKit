// Generic libFuzzer harness for one Backend (CLAUDE.md §9, §14.1): bytes -> pixels.
// Built per backend with OMNI_FUZZ_HEADER and OMNI_FUZZ_BACKEND (factory function).

#include <windows.h>
#include <shlwapi.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include <wil/com.h>

#include "omni/core/backend.h"
#include "omni/core/exif.h"
#include "omni/core/resize.h"
#include OMNI_FUZZ_HEADER

namespace
{
// Smaller than the production limit so that the fuzzer explores instead of allocating.
constexpr uint64_t kFuzzMaxPixels = 4'000'000;
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    if (size > UINT32_MAX)
    {
        return 0;
    }
    wil::com_ptr_nothrow<IStream> stream;
    stream.attach(SHCreateMemStream(data, static_cast<UINT>(size)));
    if (!stream)
    {
        return 0;
    }
    omni::StreamReader reader;
    if (FAILED(reader.init(stream.get())))
    {
        return 0;
    }
    auto backend = OMNI_FUZZ_BACKEND();
    if (FAILED(backend->open(reader)))
    {
        return 0;
    }
    const auto& info = backend->info();
    // Frames count too: a 4x4 file announcing millions of frames is as slow as one huge image.
    if (static_cast<uint64_t>(info.width) * info.height * std::max<uint32_t>(info.frameCount, 1) > kFuzzMaxPixels)
    {
        return 0;
    }
    // Embedded thumbnail and preview (Backend::embeddedImage): most backends have none.
    for (const auto kind : {omni::Backend::EmbeddedImage::Thumbnail, omni::Backend::EmbeddedImage::Preview})
    {
        omni::ImageBuffer thumb;
        if (SUCCEEDED(backend->embeddedImage(reader, kind, thumb)))
        {
            volatile std::byte sink{};
            for (const auto b : thumb.pixels)
            {
                sink = sink ^ b;
            }
        }
    }
    // Metadata blocks and their rebuild (what WicFrame does before WIC's readers see them).
    {
        omni::Backend::Metadata metadata;
        if (SUCCEEDED(backend->metadata(reader, metadata)))
        {
            std::vector<std::byte> block;
            std::span<const std::byte> tiff;
            if (const auto at = omni::exif::tiffHeaderOffset(metadata.exif))
            {
                tiff = std::span<const std::byte>(metadata.exif).subspan(*at);
            }
            omni::exif::resetXmpOrientation(metadata.xmp);
            (void)omni::exif::rebuild(tiff, {metadata.orientationApplied, metadata.xmp}, block);
        }
    }
    // Native reduced decoding (IWICBitmapSourceTransform) to a thumbnail size, then the core scaler.
    {
        const uint32_t w = info.width > 64 ? info.width / 8 : info.width;
        const uint32_t h = info.height > 64 ? info.height / 8 : info.height;
        omni::ImageBuffer reduced;
        if (SUCCEEDED(backend->decodeReduced(reader, 0, w, h, reduced)) && reduced.width >= w &&
            reduced.height >= h && reduced.width <= info.width && reduced.height <= info.height)
        {
            omni::ImageBuffer scaled;
            (void)omni::downscale(reduced, w, h, scaled);
        }
    }
    for (uint32_t i = 0; i < info.frameCount && i < 4; ++i)
    {
        omni::ImageBuffer image;
        if (SUCCEEDED(backend->decodeFrame(reader, i, image)))
        {
            // Touch the output so that a wrong size is caught by ASan.
            volatile std::byte sink{};
            for (const auto b : image.pixels)
            {
                sink = sink ^ b;
            }
        }
    }
    return 0;
}

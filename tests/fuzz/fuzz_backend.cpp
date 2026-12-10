// Generic libFuzzer harness for one Backend (CLAUDE.md §9, §14.1): bytes -> pixels.
// Built per backend with OMNI_FUZZ_HEADER and OMNI_FUZZ_BACKEND (factory function).

#include <windows.h>
#include <shlwapi.h>

#include <cstddef>
#include <cstdint>

#include <wil/com.h>

#include "omni/core/backend.h"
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
    if (static_cast<uint64_t>(info.width) * info.height > kFuzzMaxPixels)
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

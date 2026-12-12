// libFuzzer harness of the img_raw backend (CLAUDE.md §9): bytes -> open, embedded
// thumbnail/preview extraction (LibRaw unpack_thumb_ex; the Windows JPEG decoder is not
// reached because COM is not initialized here) and full development of small images.

#include <windows.h>
#include <shlwapi.h>

#include <cstddef>
#include <cstdint>

#include <wil/com.h>

#include "raw/backends.h"
#include "raw/container_meta.h"
#include "omni/core/exif.h"

namespace
{
// Smaller than the production limit so that the fuzzer explores instead of developing large images.
constexpr uint64_t kFuzzMaxPixels = 4'000'000;

void touch(const omni::ImageBuffer& image)
{
    volatile std::byte sink{};
    for (const auto b : image.pixels)
    {
        sink = sink ^ b;
    }
}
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
    // CR3 / RAF container parsers, reached without LibRaw accepting the file first; the result goes
    // through the core's rebuild like a WicFrame would do.
    {
        omni::Backend::Metadata metadata;
        if (omni::raw::readContainerMetadata(reader, metadata) == S_OK)
        {
            std::vector<std::byte> block;
            (void)omni::exif::rebuild(metadata.exif, {true, metadata.xmp}, block);
        }
    }
    auto backend = omni::raw::createAnyRawBackend();
    if (FAILED(backend->open(reader)))
    {
        return 0;
    }
    for (const auto kind : {omni::Backend::EmbeddedImage::Thumbnail, omni::Backend::EmbeddedImage::Preview})
    {
        omni::ImageBuffer thumb;
        if (SUCCEEDED(backend->embeddedImage(reader, kind, thumb)))
        {
            touch(thumb);
        }
    }
    const auto& info = backend->info();
    if (static_cast<uint64_t>(info.width) * info.height > kFuzzMaxPixels)
    {
        return 0;
    }
    omni::ImageBuffer image;
    if (SUCCEEDED(backend->decodeFrame(reader, 0, image)))
    {
        touch(image);
    }
    return 0;
}

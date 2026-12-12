// FLIF backend (libflif_dec 0.4, Apache-2.0 decoder library; ports/libflif).
//
// open() reads the header only (flif_read_info_from_memory on a prefix). libflif decodes from
// memory and decodes every frame of an animation at once: the first decodeFrame() reads the
// file, decodes it and keeps the decoder; later frames are read from it.
// Truncated files: libflif interpolates the missing part of a progressive file and still reports
// success. The progress callback gives the quality reached (10000 = every pixel decoded); anything
// less is refused, as with the other formats (WIC has no way to say "partial image").
// Output: 8-bit -> BGRA8 (gray and palette expanded by libflif), 16-bit -> RGBA16.
// Not exposed: ICC profile and EXIF/XMP (FLIF stores them as compressed chunks that libflif
// only returns after a full decode, while WIC asks for the color context before CopyPixels).

#include <windows.h>
#include <wincodec.h>

#include <flif/flif_dec.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <vector>

#include <wil/result_macros.h>

#include "web/backends.h"

namespace wickit::web
{
namespace
{

constexpr uint64_t kMaxFileBytes = 512ull * 1024 * 1024;
// libflif keeps every frame in memory: bound frames x pixels, not only one frame.
constexpr uint64_t kMaxTotalPixels = kDefaultMaxPixels;
// The FLIF header (magic, format, sizes, frame count) fits in a few bytes; metadata chunks follow.
constexpr size_t kHeaderBytes = 4096;

struct DecoderDeleter
{
    void operator()(FLIF_DECODER* d) const noexcept
    {
        flif_destroy_decoder(d);
    }
};
struct InfoDeleter
{
    void operator()(FLIF_INFO* i) const noexcept
    {
        flif_destroy_info(i);
    }
};

// Called by libflif when decoding reaches the target quality (10000) or, at the end, with the
// quality actually reached.
uint32_t FLIF_API recordQuality(uint32_t quality, int64_t, uint8_t, void* user, void*)
{
    auto* reached = static_cast<uint32_t*>(user);
    *reached = std::max(*reached, quality);
    return 10000;
}

class FlifBackend final : public Backend
{
  public:
    HRESULT open(StreamReader& stream) noexcept override
    try
    {
        std::vector<std::byte> header;
        RETURN_IF_FAILED(stream.readHeader(kHeaderBytes, header));
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, header.size() < 4 || std::memcmp(header.data(), "FLIF", 4) != 0);

        std::unique_ptr<FLIF_INFO, InfoDeleter> info(flif_read_info_from_memory(header.data(), header.size()));
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !info);
        const uint32_t width = flif_info_get_width(info.get());
        const uint32_t height = flif_info_get_height(info.get());
        const uint8_t channels = flif_info_get_nb_channels(info.get());
        const uint8_t depth = flif_info_get_depth(info.get());
        const size_t frames = flif_info_num_images(info.get());
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, width == 0 || height == 0 || frames == 0);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, channels == 0 || channels > 4 || (depth != 8 && depth != 16));
        RETURN_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE,
                     frames > UINT32_MAX || static_cast<uint64_t>(width) * height > kMaxTotalPixels / frames);

        m_info = {};
        m_info.width = width;
        m_info.height = height;
        m_info.nativeFormat = depth > 8 ? PixelFormat::Rgba16 : PixelFormat::Bgra8;
        m_info.hasAlpha = channels == 4;
        m_info.frameCount = static_cast<uint32_t>(frames);
        m_info.animated = frames > 1;
        uint32_t stride = 0;
        size_t bytes = 0;
        RETURN_IF_FAILED(checkedImageSize(width, height, m_info.nativeFormat, kDefaultMaxPixels, stride, bytes));
        m_decoder.reset();
        return S_OK;
    }
    CATCH_RETURN()

    [[nodiscard]] const ImageInfo& info() const noexcept override
    {
        return m_info;
    }

    HRESULT decodeFrame(StreamReader& stream, uint32_t index, ImageBuffer& out) noexcept override
    try
    {
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index >= m_info.frameCount);
        if (!m_decoder)
        {
            RETURN_IF_FAILED(decodeAll(stream));
        }
        FLIF_IMAGE* image = flif_decoder_get_image(m_decoder.get(), index);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, image == nullptr);
        // The file must match what open() announced.
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, flif_image_get_width(image) != m_info.width ||
                                                flif_image_get_height(image) != m_info.height);

        RETURN_IF_FAILED(out.allocate(m_info.width, m_info.height, m_info.nativeFormat));
        for (uint32_t y = 0; y < m_info.height; ++y)
        {
            std::byte* row = out.pixels.data() + static_cast<size_t>(y) * out.stride;
            if (m_info.nativeFormat == PixelFormat::Rgba16)
            {
                flif_image_read_row_RGBA16(image, y, row, out.stride);
            }
            else
            {
                flif_image_read_row_RGBA8(image, y, row, out.stride);
                for (uint32_t x = 0; x < m_info.width; ++x)
                {
                    std::swap(row[x * 4], row[x * 4 + 2]); // RGBA -> BGRA
                }
            }
        }
        return S_OK;
    }
    CATCH_RETURN()

  private:
    HRESULT decodeAll(StreamReader& stream)
    {
        std::vector<std::byte> data;
        RETURN_IF_FAILED(stream.readAll(kMaxFileBytes, data));
        std::unique_ptr<FLIF_DECODER, DecoderDeleter> decoder(flif_create_decoder());
        RETURN_IF_NULL_ALLOC(decoder.get());
        uint32_t reached = 0;
        flif_decoder_set_crc_check(decoder.get(), 0);
        flif_decoder_set_first_callback_quality(decoder.get(), 10000);
        flif_decoder_set_callback(decoder.get(), &recordQuality, &reached);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, flif_decoder_decode_memory(decoder.get(), data.data(), data.size()) == 0);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, reached < 10000); // truncated: part of the image is interpolated
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, flif_decoder_num_images(decoder.get()) != m_info.frameCount);
        m_decoder = std::move(decoder);
        return S_OK;
    }

    ImageInfo m_info;
    std::unique_ptr<FLIF_DECODER, DecoderDeleter> m_decoder; // all frames, after the first decodeFrame()
};

} // namespace

std::unique_ptr<Backend> createFlifBackend()
{
    return std::make_unique<FlifBackend>();
}

} // namespace wickit::web

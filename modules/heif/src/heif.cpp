// HEIF-family backend (libheif 1.23, loaded from heif.dll next to img_heif.dll; AV1 through the
// heif-dav1d.dll plugin, HEVC through heif-ffmpegdec.dll when it is installed). One backend serves every HEIF brand; the WIC CLSID only says which
// formats.toml entry registered it.
//
// open() parses the boxes (ftyp/meta, never the coded image) through a heif_reader over the
// WIC stream; decodeFrame() decodes the primary image, transformations (irot/imir/clap) applied
// by libheif. Output: 8-bit -> BGRA8, 9 to 16-bit -> RGBA16 (values rescaled to 16 bits).
// Premultiplied alpha ('prem' reference) is converted to straight alpha.
// Thumbnail items -> embeddedImage(); Exif / XMP items -> metadata() (orientation reported as 1).
// Not done yet (docs/PROGRESS.md): image sequences (avis/msf1: first image only), depth/aux
// images, nclx (CICP) to ICC conversion (only embedded ICC profiles are exposed).

#include <windows.h>
#include <delayimp.h>
#include <wincodec.h>

#include <libheif/heif.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <wil/result_macros.h>

#include "heif/backends.h"
#include "library.h"
#include "wickit/core/exif.h"
#include "wickit/core/side_by_side.h"

namespace wickit::heif
{
namespace
{

// A thumbnail item shorter than this on its long side is used only when nothing larger exists.
constexpr uint32_t kMinThumbnailSide = 256;

// Reduced decoding keeps float sums per output pixel (16 bytes): beyond this the core scales the full frame.
constexpr uint64_t kMaxReducedPixels = 8'000'000;

// ---------------------------------------------------------------------------------- reader

struct ContextDeleter
{
    void operator()(heif_context* c) const noexcept
    {
        heif_context_free(c);
    }
};
struct HandleDeleter
{
    void operator()(heif_image_handle* h) const noexcept
    {
        heif_image_handle_release(h);
    }
};
struct ImageDeleter
{
    void operator()(heif_image* i) const noexcept
    {
        heif_image_release(i);
    }
};
struct OptionsDeleter
{
    void operator()(heif_decoding_options* o) const noexcept
    {
        heif_decoding_options_free(o);
    }
};

class HeifBackend final : public Backend
{
  public:
    HRESULT open(StreamReader& stream) noexcept override
    try
    {
        RETURN_IF_FAILED(initLibrary());
        m_stream = &stream;
        m_pos = 0;
        m_handle.reset();
        m_context.reset(heif_context_alloc());
        RETURN_IF_NULL_ALLOC(m_context.get());

        // The process environment must not relax the limits (LIBHEIF_SECURITY_LIMITS=off).
        heif_security_limits* limits = heif_context_get_security_limits(m_context.get());
        RETURN_HR_IF(E_UNEXPECTED, limits == nullptr);
        const heif_security_limits* defaults = heif_get_global_security_limits();
        const uint8_t version = limits->version;
        *limits = *defaults;
        limits->version = std::min(version, defaults->version);
        limits->max_image_size_pixels = std::min<uint64_t>(defaults->max_image_size_pixels, kDefaultMaxPixels);

        heif_error err = heif_context_read_from_reader(m_context.get(), &kReader, this, nullptr);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, err.code != heif_error_Ok);

        heif_image_handle* handle = nullptr;
        err = heif_context_get_primary_image_handle(m_context.get(), &handle);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, err.code != heif_error_Ok || handle == nullptr);
        m_handle.reset(handle);

        const int width = heif_image_handle_get_width(handle);
        const int height = heif_image_handle_get_height(handle);
        const int bits = heif_image_handle_get_luma_bits_per_pixel(handle);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, width <= 0 || height <= 0 || bits <= 0 || bits > 16);

        m_info = {};
        m_info.width = static_cast<uint32_t>(width);
        m_info.height = static_cast<uint32_t>(height);
        m_info.hasAlpha = heif_image_handle_has_alpha_channel(handle) != 0;
        m_info.nativeFormat = bits > 8 ? PixelFormat::Rgba16 : PixelFormat::Bgra8;
        uint32_t stride = 0;
        size_t bytes = 0;
        RETURN_IF_FAILED(checkedImageSize(m_info.width, m_info.height, m_info.nativeFormat, kDefaultMaxPixels, stride, bytes));
        return S_OK;
    }
    CATCH_RETURN()

    [[nodiscard]] const ImageInfo& info() const noexcept override
    {
        return m_info;
    }

    HRESULT decodeFrame(StreamReader& stream, uint32_t index, ImageBuffer& out) noexcept override
    {
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index != 0);
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, !m_handle);
        m_stream = &stream; // WicDecoder moved the reader it gave to open()
        return decodeHandle(m_handle.get(), m_info.nativeFormat == PixelFormat::Rgba16, m_info.width, m_info.height,
                            m_info.hasAlpha, out);
    }

    // Thumbnail items of the primary image (CLAUDE.md §7.2): the iPhone / camera thumbnail of a
    // HEIC, the "thmb" item of an AVIF. Thumbnail: the smallest one at least kMinThumbnailSide
    // pixels long (else the largest); Preview: the largest. Decoded to BGRA, transformations
    // applied by libheif like the primary image.
    HRESULT embeddedImage(StreamReader& stream, EmbeddedImage kind, ImageBuffer& out) noexcept override
    try
    {
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, !m_handle);
        m_stream = &stream;
        const int count = heif_image_handle_get_number_of_thumbnails(m_handle.get());
        RETURN_HR_IF(WINCODEC_ERR_CODECNOTHUMBNAIL, count <= 0);
        std::vector<heif_item_id> ids(static_cast<size_t>(std::min(count, 16)));
        const int listed = heif_image_handle_get_list_of_thumbnail_IDs(m_handle.get(), ids.data(), static_cast<int>(ids.size()));
        ids.resize(static_cast<size_t>(std::clamp(listed, 0, static_cast<int>(ids.size()))));

        std::unique_ptr<heif_image_handle, HandleDeleter> best;
        uint32_t bestSide = 0;
        for (const heif_item_id id : ids)
        {
            heif_image_handle* raw = nullptr;
            if (heif_image_handle_get_thumbnail(m_handle.get(), id, &raw).code != heif_error_Ok || raw == nullptr)
            {
                continue;
            }
            std::unique_ptr<heif_image_handle, HandleDeleter> thumb(raw);
            const int w = heif_image_handle_get_width(raw);
            const int h = heif_image_handle_get_height(raw);
            // A "thumbnail" larger than the image itself is not one.
            if (w <= 0 || h <= 0 || static_cast<uint32_t>(w) > m_info.width || static_cast<uint32_t>(h) > m_info.height)
            {
                continue;
            }
            const auto side = static_cast<uint32_t>(std::max(w, h));
            const bool better = !best || (kind == EmbeddedImage::Preview
                                              ? side > bestSide
                                              : (bestSide < kMinThumbnailSide ? side > bestSide
                                                                              : side >= kMinThumbnailSide && side < bestSide));
            if (better)
            {
                best = std::move(thumb);
                bestSide = side;
            }
        }
        RETURN_HR_IF(WINCODEC_ERR_CODECNOTHUMBNAIL, !best);
        const auto w = static_cast<uint32_t>(heif_image_handle_get_width(best.get()));
        const auto h = static_cast<uint32_t>(heif_image_handle_get_height(best.get()));
        const HRESULT hr = decodeHandle(best.get(), false, w, h, heif_image_handle_has_alpha_channel(best.get()) != 0, out);
        return SUCCEEDED(hr) ? hr : WINCODEC_ERR_CODECNOTHUMBNAIL;
    }
    CATCH_RETURN()

    // Reduced decoding (IWICBitmapSourceTransform, CLAUDE.md §7.2) of tiled images (HEIC and AVIF
    // grids, "iloc"-tiled images): the tiles are decoded one at a time (heif_image_handle_decode_image_tile)
    // and averaged straight into the small output, so the full-size RGBA frame (4 bytes per pixel, 8 for
    // HDR) is never allocated and not converted. Every tile still has to be decoded: AV1 and HEVC have
    // no way to decode a smaller picture, so a reduced size never skips pixels, only memory and the
    // full-size conversion. Images made of a single coded picture: E_NOTIMPL (the core decodes them
    // fully); thumbnail items are used by the core before this is called (embeddedImage).
    HRESULT decodeReduced(StreamReader& stream, uint32_t index, uint32_t minWidth, uint32_t minHeight,
                          ImageBuffer& out) noexcept override
    try
    {
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index != 0);
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, !m_handle);
        m_stream = &stream;
        heif_image_tiling tiling{};
        if (heif_image_handle_get_image_tiling(m_handle.get(), 1, &tiling).code != heif_error_Ok ||
            tiling.number_of_extra_dimensions != 0 || tiling.image_width != m_info.width ||
            tiling.image_height != m_info.height || tiling.num_columns == 0 || tiling.num_rows == 0 ||
            tiling.tile_width == 0 || tiling.tile_height == 0 ||
            static_cast<uint64_t>(tiling.num_columns) * tiling.num_rows <= 1)
        {
            return E_NOTIMPL;
        }
        const uint64_t w = m_info.width;
        const uint64_t h = m_info.height;
        const uint64_t needW = std::max<uint64_t>(minWidth, 1);
        const uint64_t needH = std::max<uint64_t>(minHeight, 1);
        // Largest integer reduction factor that keeps at least the requested size.
        uint64_t factor = std::min(w / needW, h / needH);
        while (factor >= 2 && (((w + factor - 1) / factor) < needW || ((h + factor - 1) / factor) < needH))
        {
            --factor;
        }
        if (factor < 2)
        {
            return E_NOTIMPL;
        }
        factor = std::min<uint64_t>(factor, 2048); // keeps the 32-bit block sums below overflow (255 * 2048^2)
        const auto outW = static_cast<uint32_t>((w + factor - 1) / factor);
        const auto outH = static_cast<uint32_t>((h + factor - 1) / factor);
        if (static_cast<uint64_t>(outW) * outH > kMaxReducedPixels)
        {
            return E_NOTIMPL;
        }

        const bool hdr = m_info.nativeFormat == PixelFormat::Rgba16;
        // Sums per output pixel: premultiplied color (r, g, b) and alpha, as fractions of the full range.
        // 8-bit opaque images (most photos): integer sums, three channels, no alpha handling.
        const bool fast = !hdr && !m_info.hasAlpha;
        std::vector<float> sum(fast ? 0 : static_cast<size_t>(outW) * outH * 4, 0.0f);
        std::vector<uint32_t> isum(fast ? static_cast<size_t>(outW) * outH * 3 : 0, 0u);
        std::unique_ptr<heif_decoding_options, OptionsDeleter> options(heif_decoding_options_alloc());
        RETURN_IF_NULL_ALLOC(options.get());
        options->strict_decoding = 1;
        const bool hasAlpha = m_info.hasAlpha;
        for (uint32_t ty = 0; ty < tiling.num_rows; ++ty)
        {
            for (uint32_t tx = 0; tx < tiling.num_columns; ++tx)
            {
                heif_image* raw = nullptr;
                const heif_error err = heif_image_handle_decode_image_tile(
                    m_handle.get(), &raw, heif_colorspace_RGB,
                    hdr ? heif_chroma_interleaved_RRGGBBAA_LE : heif_chroma_interleaved_RGBA, options.get(), tx, ty);
                std::unique_ptr<heif_image, ImageDeleter> tile(raw);
                RETURN_HR_IF(WINCODEC_ERR_COMPONENTNOTFOUND,
                             err.code == heif_error_Unsupported_feature && err.subcode == heif_suberror_Unsupported_codec);
                RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, err.code != heif_error_Ok || !tile);
                const int tw = heif_image_get_width(tile.get(), heif_channel_interleaved);
                const int th = heif_image_get_height(tile.get(), heif_channel_interleaved);
                size_t stride = 0;
                const uint8_t* src = heif_image_get_plane_readonly2(tile.get(), heif_channel_interleaved, &stride);
                RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, src == nullptr || tw <= 0 || th <= 0);
                RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, stride < static_cast<size_t>(tw) * (hdr ? 8 : 4));
                float scale = 1.0f / 255.0f;
                if (hdr)
                {
                    const int range = heif_image_get_bits_per_pixel_range(tile.get(), heif_channel_interleaved);
                    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, range < 1 || range > 16);
                    scale = 1.0f / static_cast<float>((1u << range) - 1);
                }
                const bool premultiplied = hasAlpha && heif_image_is_premultiplied_alpha(tile.get()) != 0;
                // Position of the tile in the (transformed) image; a rotated or cropped grid may start
                // before the origin.
                const int64_t x0 = static_cast<int64_t>(tx) * tiling.tile_width - static_cast<int64_t>(tiling.left_offset);
                const int64_t y0 = static_cast<int64_t>(ty) * tiling.tile_height - static_cast<int64_t>(tiling.top_offset);
                if (fast)
                {
                    const int64_t colBegin = std::max<int64_t>(0, -x0);
                    const int64_t colEnd = std::min<int64_t>(tw, static_cast<int64_t>(w) - x0);
                    for (int row = 0; row < th && colBegin < colEnd; ++row)
                    {
                        const int64_t y = y0 + row;
                        if (y < 0 || y >= static_cast<int64_t>(h))
                        {
                            continue;
                        }
                        const uint8_t* s = src + static_cast<size_t>(row) * stride + static_cast<size_t>(colBegin) * 4;
                        const auto first = static_cast<uint64_t>(x0 + colBegin);
                        uint32_t* d = isum.data() + (static_cast<size_t>(static_cast<uint64_t>(y) / factor) * outW +
                                                     static_cast<size_t>(first / factor)) * 3;
                        uint64_t rem = first % factor;
                        for (int64_t col = colBegin; col < colEnd; ++col, s += 4)
                        {
                            d[0] += s[0];
                            d[1] += s[1];
                            d[2] += s[2];
                            if (++rem == factor)
                            {
                                rem = 0;
                                d += 3;
                            }
                        }
                    }
                    continue;
                }
                for (int row = 0; row < th; ++row)
                {
                    const int64_t y = y0 + row;
                    if (y < 0 || y >= static_cast<int64_t>(h))
                    {
                        continue;
                    }
                    const uint8_t* s = src + static_cast<size_t>(row) * stride;
                    float* drow = sum.data() + static_cast<size_t>(static_cast<uint64_t>(y) / factor) * outW * 4;
                    for (int col = 0; col < tw; ++col)
                    {
                        const int64_t x = x0 + col;
                        if (x < 0 || x >= static_cast<int64_t>(w))
                        {
                            continue;
                        }
                        float c[4];
                        for (int k = 0; k < 4; ++k)
                        {
                            c[k] = static_cast<float>(hdr ? (s[(col * 4 + k) * 2] | (s[(col * 4 + k) * 2 + 1] << 8))
                                                          : s[col * 4 + k]) * scale;
                        }
                        const float a = hasAlpha ? std::min(c[3], 1.0f) : 1.0f;
                        float* d = drow + (static_cast<uint64_t>(x) / factor) * 4;
                        for (int k = 0; k < 3; ++k)
                        {
                            d[k] += premultiplied ? std::min(c[k], a) : std::min(c[k], 1.0f) * a;
                        }
                        d[3] += a;
                    }
                }
            }
        }
        RETURN_IF_FAILED(out.allocate(outW, outH, m_info.nativeFormat));
        if (fast)
        {
            for (uint32_t y = 0; y < outH; ++y)
            {
                const uint64_t blockH = std::min<uint64_t>(factor, h - static_cast<uint64_t>(y) * factor);
                auto* d = reinterpret_cast<uint8_t*>(out.pixels.data() + static_cast<size_t>(y) * out.stride);
                for (uint32_t x = 0; x < outW; ++x, d += 4)
                {
                    const uint64_t n = std::min<uint64_t>(factor, w - static_cast<uint64_t>(x) * factor) * blockH;
                    const uint32_t* p = isum.data() + (static_cast<size_t>(y) * outW + x) * 3;
                    d[0] = static_cast<uint8_t>((p[2] + n / 2) / n);
                    d[1] = static_cast<uint8_t>((p[1] + n / 2) / n);
                    d[2] = static_cast<uint8_t>((p[0] + n / 2) / n);
                    d[3] = 255;
                }
            }
            return S_OK;
        }
        const float maxValue = hdr ? 65535.0f : 255.0f;
        for (uint32_t y = 0; y < outH; ++y)
        {
            const uint64_t blockH = std::min<uint64_t>(factor, h - static_cast<uint64_t>(y) * factor);
            for (uint32_t x = 0; x < outW; ++x)
            {
                const uint64_t blockW = std::min<uint64_t>(factor, w - static_cast<uint64_t>(x) * factor);
                const float* p = sum.data() + (static_cast<size_t>(y) * outW + x) * 4;
                const float n = static_cast<float>(blockW * blockH);
                const float alpha = p[3] / n;
                float rgb[3] = {0, 0, 0};
                if (p[3] > 0.0f)
                {
                    for (int k = 0; k < 3; ++k)
                    {
                        rgb[k] = std::clamp(p[k] / p[3], 0.0f, 1.0f); // back to straight alpha
                    }
                }
                const auto q = [&](float v) { return static_cast<uint32_t>(std::clamp(v, 0.0f, 1.0f) * maxValue + 0.5f); };
                if (hdr)
                {
                    auto* d = reinterpret_cast<uint16_t*>(out.pixels.data() + static_cast<size_t>(y) * out.stride) + x * 4;
                    d[0] = static_cast<uint16_t>(q(rgb[0]));
                    d[1] = static_cast<uint16_t>(q(rgb[1]));
                    d[2] = static_cast<uint16_t>(q(rgb[2]));
                    d[3] = static_cast<uint16_t>(q(alpha));
                }
                else
                {
                    auto* d = reinterpret_cast<uint8_t*>(out.pixels.data() + static_cast<size_t>(y) * out.stride) + x * 4;
                    d[0] = static_cast<uint8_t>(q(rgb[2]));
                    d[1] = static_cast<uint8_t>(q(rgb[1]));
                    d[2] = static_cast<uint8_t>(q(rgb[0]));
                    d[3] = static_cast<uint8_t>(q(alpha));
                }
            }
        }
        return S_OK;
    }
    CATCH_RETURN()

    // EXIF ("Exif" item: 4-byte offset to the TIFF header first, CLAUDE.md §8) and XMP
    // ("mime" item, application/rdf+xml) attached to the primary image. libheif applies the
    // orientation (irot/imir), so the core reports orientation 1.
    HRESULT metadata(StreamReader& stream, Metadata& out) noexcept override
    try
    {
        out = {};
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, !m_handle);
        m_stream = &stream;
        out.orientationApplied = true;
        const int count = heif_image_handle_get_number_of_metadata_blocks(m_handle.get(), nullptr);
        if (count <= 0)
        {
            return S_FALSE;
        }
        std::vector<heif_item_id> ids(static_cast<size_t>(std::min(count, 64)));
        const int listed = heif_image_handle_get_list_of_metadata_block_IDs(m_handle.get(), nullptr, ids.data(),
                                                                            static_cast<int>(ids.size()));
        ids.resize(static_cast<size_t>(std::clamp(listed, 0, static_cast<int>(ids.size()))));
        for (const heif_item_id id : ids)
        {
            const std::string type = heif_image_handle_get_metadata_type(m_handle.get(), id);
            const std::string contentType = heif_image_handle_get_metadata_content_type(m_handle.get(), id);
            const bool isExif = type == "Exif" && out.exif.empty();
            const bool isXmp = type == "mime" && contentType == "application/rdf+xml" && out.xmp.empty();
            if (!isExif && !isXmp)
            {
                continue;
            }
            const size_t size = heif_image_handle_get_metadata_size(m_handle.get(), id);
            if (size == 0 || size > exif::kMaxMetadataBytes)
            {
                continue;
            }
            std::vector<std::byte> data(size);
            if (heif_image_handle_get_metadata(m_handle.get(), id, data.data()).code != heif_error_Ok)
            {
                continue;
            }
            if (isXmp)
            {
                out.xmp = std::move(data);
                continue;
            }
            // ISO/IEC 23008-12 Annex A.2.1: exif_tiff_header_offset (big-endian), then the payload.
            if (data.size() < 4)
            {
                continue;
            }
            const uint32_t offset = (std::to_integer<uint32_t>(data[0]) << 24) | (std::to_integer<uint32_t>(data[1]) << 16) |
                                    (std::to_integer<uint32_t>(data[2]) << 8) | std::to_integer<uint32_t>(data[3]);
            if (offset > data.size() - 4)
            {
                continue;
            }
            const auto payload = std::span<const std::byte>(data).subspan(4 + offset);
            // Some writers put "Exif\0\0" before the header (and an offset of 0): accept both.
            const auto header = exif::tiffHeaderOffset(payload);
            if (header.has_value())
            {
                out.exif.assign(payload.begin() + static_cast<ptrdiff_t>(*header), payload.end());
            }
        }
        return out.exif.empty() && out.xmp.empty() ? S_FALSE : S_OK;
    }
    CATCH_RETURN()

  private:
    // Decodes `handle` (primary image or thumbnail) to BGRA8 or, when hdr, to RGBA16.
    HRESULT decodeHandle(heif_image_handle* handle, bool hdr, uint32_t width, uint32_t height, bool hasAlpha,
                         ImageBuffer& out) noexcept
    try
    {
        std::unique_ptr<heif_decoding_options, OptionsDeleter> options(heif_decoding_options_alloc());
        RETURN_IF_NULL_ALLOC(options.get());
        // A grid with a missing or broken tile is an error, not an image with a gray hole (libheif's
        // default is to decode what it can): same rule as the other modules, no partial images.
        options->strict_decoding = 1;
        heif_image* raw = nullptr;
        const heif_error err = heif_decode_image(handle, &raw, heif_colorspace_RGB,
                                                 hdr ? heif_chroma_interleaved_RRGGBBAA_LE : heif_chroma_interleaved_RGBA,
                                                 options.get());
        std::unique_ptr<heif_image, ImageDeleter> image(raw);
        // No plugin for the codec (HEVC without heif-ffmpegdec.dll): not a broken file.
        RETURN_HR_IF(WINCODEC_ERR_COMPONENTNOTFOUND,
                     err.code == heif_error_Unsupported_feature && err.subcode == heif_suberror_Unsupported_codec);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, err.code != heif_error_Ok || !image);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE,
                     heif_image_get_width(image.get(), heif_channel_interleaved) != static_cast<int>(width) ||
                         heif_image_get_height(image.get(), heif_channel_interleaved) != static_cast<int>(height));

        size_t srcStride = 0;
        const uint8_t* src = heif_image_get_plane_readonly2(image.get(), heif_channel_interleaved, &srcStride);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, src == nullptr);
        const size_t rowBytes = static_cast<size_t>(width) * (hdr ? 8 : 4);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, srcStride < rowBytes);
        const bool premultiplied = hasAlpha && heif_image_is_premultiplied_alpha(image.get()) != 0;

        RETURN_IF_FAILED(out.allocate(width, height, (hdr ? PixelFormat::Rgba16 : PixelFormat::Bgra8)));
        if (hdr)
        {
            const int range = heif_image_get_bits_per_pixel_range(image.get(), heif_channel_interleaved);
            RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, range < 1 || range > 16);
            const uint32_t maxValue = (1u << range) - 1;
            for (uint32_t y = 0; y < height; ++y)
            {
                const uint8_t* s = src + y * srcStride;
                auto* d = reinterpret_cast<uint16_t*>(out.pixels.data() + static_cast<size_t>(y) * out.stride);
                for (uint32_t i = 0; i < width * 4; ++i)
                {
                    const uint32_t v = std::min<uint32_t>(s[i * 2] | (s[i * 2 + 1] << 8), maxValue);
                    d[i] = static_cast<uint16_t>((v * 65535u + maxValue / 2) / maxValue);
                }
                if (premultiplied)
                {
                    for (uint32_t x = 0; x < width; ++x)
                    {
                        uint16_t* p = d + x * 4;
                        if (p[3] != 0 && p[3] != 65535)
                        {
                            for (int c = 0; c < 3; ++c)
                            {
                                p[c] = static_cast<uint16_t>(std::min<uint32_t>(65535u, (p[c] * 65535u + p[3] / 2) / p[3]));
                            }
                        }
                    }
                }
            }
        }
        else
        {
            for (uint32_t y = 0; y < height; ++y)
            {
                const uint8_t* s = src + y * srcStride;
                auto* d = reinterpret_cast<uint8_t*>(out.pixels.data() + static_cast<size_t>(y) * out.stride);
                for (uint32_t x = 0; x < width; ++x)
                {
                    uint8_t r = s[x * 4], g = s[x * 4 + 1], b = s[x * 4 + 2];
                    const uint8_t a = s[x * 4 + 3];
                    if (premultiplied && a != 0 && a != 255)
                    {
                        r = static_cast<uint8_t>(std::min(255, (r * 255 + a / 2) / a));
                        g = static_cast<uint8_t>(std::min(255, (g * 255 + a / 2) / a));
                        b = static_cast<uint8_t>(std::min(255, (b * 255 + a / 2) / a));
                    }
                    d[x * 4] = b;
                    d[x * 4 + 1] = g;
                    d[x * 4 + 2] = r;
                    d[x * 4 + 3] = a;
                }
            }
        }
        return S_OK;
    }
    CATCH_RETURN()

  public:
    HRESULT colorProfile(std::vector<std::byte>& icc) noexcept override
    try
    {
        icc.clear();
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, !m_handle);
        const heif_color_profile_type type = heif_image_handle_get_color_profile_type(m_handle.get());
        if (type != heif_color_profile_type_prof && type != heif_color_profile_type_rICC)
        {
            return S_FALSE; // nclx only, or nothing: not converted to ICC yet
        }
        const size_t size = heif_image_handle_get_raw_color_profile_size(m_handle.get());
        if (size == 0)
        {
            return S_FALSE;
        }
        icc.resize(size);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE,
                     heif_image_handle_get_raw_color_profile(m_handle.get(), icc.data()).code != heif_error_Ok);
        return S_OK;
    }
    CATCH_RETURN()

  private:
    // heif_reader callbacks: our own position, reads through the current StreamReader.
    static int64_t getPosition(void* user)
    {
        return static_cast<int64_t>(static_cast<HeifBackend*>(user)->m_pos);
    }
    static int read(void* data, size_t size, void* user)
    {
        auto* self = static_cast<HeifBackend*>(user);
        if (self->m_stream == nullptr || self->m_pos > self->m_stream->size() || size > self->m_stream->size() - self->m_pos)
        {
            return 1;
        }
        if (FAILED(self->m_stream->readAt(self->m_pos, {static_cast<std::byte*>(data), size})))
        {
            return 1;
        }
        self->m_pos += size;
        return 0;
    }
    static int seek(int64_t position, void* user)
    {
        auto* self = static_cast<HeifBackend*>(user);
        if (position < 0 || self->m_stream == nullptr || static_cast<uint64_t>(position) > self->m_stream->size())
        {
            return 1;
        }
        self->m_pos = static_cast<uint64_t>(position);
        return 0;
    }
    static heif_reader_grow_status waitForFileSize(int64_t target, void* user)
    {
        auto* self = static_cast<HeifBackend*>(user);
        return target >= 0 && self->m_stream != nullptr && static_cast<uint64_t>(target) <= self->m_stream->size()
                   ? heif_reader_grow_status_size_reached
                   : heif_reader_grow_status_size_beyond_eof;
    }

    static constexpr heif_reader kReader = [] {
        heif_reader r{};
        r.reader_api_version = 1;
        r.get_position = &getPosition;
        r.read = &read;
        r.seek = &seek;
        r.wait_for_file_size = &waitForFileSize;
        return r;
    }();

    ImageInfo m_info;
    StreamReader* m_stream = nullptr;
    uint64_t m_pos = 0;
    std::unique_ptr<heif_context, ContextDeleter> m_context;
    std::unique_ptr<heif_image_handle, HandleDeleter> m_handle;
};

} // namespace

std::unique_ptr<Backend> createHeifBackend()
{
    return std::make_unique<HeifBackend>();
}

} // namespace wickit::heif

// heif.dll is delay-loaded (/DELAYLOAD in modules/heif/CMakeLists.txt): resolve it next to the
// module that links this backend (img_heif.dll, or the fuzzer executable).
extern "C" const PfnDliHook __pfnDliNotifyHook2 = wickit::delayLoadHook;

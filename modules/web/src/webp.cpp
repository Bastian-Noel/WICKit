// WebP backend (libwebp + libwebpdemux).
//
// Still images: open() parses the RIFF header only (WebPGetFeatures on a growing prefix);
// the pixels are decoded straight into the output buffer by WebPDecode.
// Animations: the whole file is needed by WebPAnimDecoder, which composites every frame
// on the canvas (what a viewer or a thumbnail shows). Frames are decoded in order; asking
// for an earlier frame restarts the animation.
// ICC: VP8X files with the ICC flag carry an ICCP chunk right after the VP8X chunk
// (WebP container specification), read without loading the whole file.
// Reduced decoding (IWICBitmapSourceTransform): libwebp's scaler, still images only.
// Metadata: EXIF / XMP chunks through WebPDemux (orientation reported as stored).

#include <windows.h>
#include <wincodec.h>

#include <webp/decode.h>
#include <webp/demux.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <vector>

#include <wil/result_macros.h>

#include "wickit/core/exif.h"
#include "web/backends.h"

namespace wickit::web
{
namespace
{

// libwebp needs the whole file in memory for animations and for WebPDecode.
constexpr uint64_t kMaxFileBytes = 512ull * 1024 * 1024;
constexpr uint32_t kMaxIccBytes = 16u * 1024 * 1024;

// Prefix sizes tried by open(): most headers fit in the first one.
constexpr std::array<size_t, 3> kHeaderSteps{4096, 64 * 1024, 1024 * 1024};

uint32_t le32(const std::byte* p) noexcept
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

bool isWebpSignature(const std::vector<std::byte>& h) noexcept
{
    return h.size() >= 12 && std::memcmp(h.data(), "RIFF", 4) == 0 && std::memcmp(h.data() + 8, "WEBP", 4) == 0;
}

struct AnimDecoderDeleter
{
    void operator()(WebPAnimDecoder* d) const noexcept
    {
        WebPAnimDecoderDelete(d);
    }
};

class WebpBackend final : public Backend
{
  public:
    HRESULT open(StreamReader& stream) noexcept override
    try
    {
        std::vector<std::byte> header;
        WebPBitstreamFeatures features{};
        VP8StatusCode status = VP8_STATUS_NOT_ENOUGH_DATA;
        for (const size_t step : kHeaderSteps)
        {
            RETURN_IF_FAILED(stream.readHeader(step, header));
            if (!isWebpSignature(header))
            {
                return WINCODEC_ERR_UNKNOWNIMAGEFORMAT;
            }
            status = WebPGetFeatures(reinterpret_cast<const uint8_t*>(header.data()), header.size(), &features);
            if (status != VP8_STATUS_NOT_ENOUGH_DATA || header.size() >= stream.size())
            {
                break;
            }
        }
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, status != VP8_STATUS_OK);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, features.width <= 0 || features.height <= 0);

        m_info = {};
        m_info.width = static_cast<uint32_t>(features.width);
        m_info.height = static_cast<uint32_t>(features.height);
        m_info.nativeFormat = PixelFormat::Bgra8;
        m_info.hasAlpha = features.has_alpha != 0;
        uint32_t stride = 0;
        size_t bytes = 0;
        RETURN_IF_FAILED(checkedImageSize(m_info.width, m_info.height, PixelFormat::Bgra8, kDefaultMaxPixels, stride,
                                          bytes));

        RETURN_IF_FAILED(readIcc(stream, header));

        m_anim.reset();
        m_data.clear();
        m_animNext = 0;
        if (features.has_animation)
        {
            RETURN_IF_FAILED(openAnimation(stream));
        }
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
        RETURN_IF_FAILED(out.allocate(m_info.width, m_info.height, PixelFormat::Bgra8));
        if (m_anim)
        {
            return decodeAnimationFrame(index, out);
        }

        return decodeStill(stream, out);
    }
    CATCH_RETURN()

    // libwebp's scaler (WebPDecoderConfig.options.use_scaling) decodes a still image straight to the
    // requested size, cheaper than a full decode followed by the core filter. Animations: E_NOTIMPL.
    HRESULT decodeReduced(StreamReader& stream, uint32_t index, uint32_t minWidth, uint32_t minHeight,
                          ImageBuffer& out) noexcept override
    try
    {
        if (m_anim || index != 0 || minWidth == 0 || minHeight == 0 || minWidth > m_info.width ||
            minHeight > m_info.height)
        {
            return E_NOTIMPL;
        }
        RETURN_IF_FAILED(out.allocate(minWidth, minHeight, PixelFormat::Bgra8));
        return decodeStill(stream, out);
    }
    CATCH_RETURN()

    // EXIF and XMP chunks of an extended (VP8X) file, found with WebPDemux (the whole file is read).
    // libwebp does not apply the EXIF orientation: it is reported as stored.
    HRESULT metadata(StreamReader& stream, Metadata& out) noexcept override
    try
    {
        out = {};
        std::vector<std::byte> header;
        RETURN_IF_FAILED(stream.readHeader(21, header));
        constexpr uint8_t kExifFlag = 0x08;
        constexpr uint8_t kXmpFlag = 0x04;
        if (header.size() < 21 || std::memcmp(header.data() + 12, "VP8X", 4) != 0 ||
            (static_cast<uint8_t>(header[20]) & (kExifFlag | kXmpFlag)) == 0)
        {
            return S_FALSE;
        }
        std::vector<std::byte> data;
        RETURN_IF_FAILED(stream.readAll(kMaxFileBytes, data));
        const WebPData webp{reinterpret_cast<const uint8_t*>(data.data()), data.size()};
        std::unique_ptr<WebPDemuxer, decltype(&WebPDemuxDelete)> demux(WebPDemux(&webp), &WebPDemuxDelete);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !demux);
        WebPChunkIterator chunk{};
        if (WebPDemuxGetChunk(demux.get(), "EXIF", 1, &chunk))
        {
            const std::span payload(reinterpret_cast<const std::byte*>(chunk.chunk.bytes), chunk.chunk.size);
            // The specification stores the TIFF structure; some writers keep the JPEG "Exif\0\0" prefix.
            if (const auto at = exif::tiffHeaderOffset(payload); at.has_value() && payload.size() <= exif::kMaxMetadataBytes)
            {
                out.exif.assign(payload.begin() + static_cast<ptrdiff_t>(*at), payload.end());
            }
            WebPDemuxReleaseChunkIterator(&chunk);
        }
        if (WebPDemuxGetChunk(demux.get(), "XMP ", 1, &chunk))
        {
            if (chunk.chunk.size <= exif::kMaxMetadataBytes)
            {
                const auto* bytes = reinterpret_cast<const std::byte*>(chunk.chunk.bytes);
                out.xmp.assign(bytes, bytes + chunk.chunk.size);
            }
            WebPDemuxReleaseChunkIterator(&chunk);
        }
        return out.exif.empty() && out.xmp.empty() ? S_FALSE : S_OK;
    }
    CATCH_RETURN()

    HRESULT colorProfile(std::vector<std::byte>& icc) noexcept override
    try
    {
        icc = m_icc;
        return icc.empty() ? S_FALSE : S_OK;
    }
    CATCH_RETURN()

  private:
    // Decodes the still image into `out`, already allocated at the full size or a smaller one (scaling).
    HRESULT decodeStill(StreamReader& stream, ImageBuffer& out)
    {
        std::vector<std::byte> data;
        RETURN_IF_FAILED(stream.readAll(kMaxFileBytes, data));
        WebPDecoderConfig config;
        RETURN_HR_IF(E_FAIL, !WebPInitDecoderConfig(&config));
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE,
                     WebPGetFeatures(reinterpret_cast<const uint8_t*>(data.data()), data.size(), &config.input) !=
                         VP8_STATUS_OK);
        // The file must not have changed since open().
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, static_cast<uint32_t>(config.input.width) != m_info.width ||
                                                static_cast<uint32_t>(config.input.height) != m_info.height);
        if (out.width != m_info.width || out.height != m_info.height)
        {
            config.options.use_scaling = 1;
            config.options.scaled_width = static_cast<int>(out.width);
            config.options.scaled_height = static_cast<int>(out.height);
        }
        config.output.colorspace = MODE_BGRA; // straight alpha, as GUID_WICPixelFormat32bppBGRA
        config.output.is_external_memory = 1;
        config.output.u.RGBA.rgba = reinterpret_cast<uint8_t*>(out.pixels.data());
        config.output.u.RGBA.stride = static_cast<int>(out.stride);
        config.output.u.RGBA.size = out.pixels.size();
        const VP8StatusCode status = WebPDecode(reinterpret_cast<const uint8_t*>(data.data()), data.size(), &config);
        WebPFreeDecBuffer(&config.output); // no-op for external memory, kept for symmetry
        RETURN_HR_IF(E_OUTOFMEMORY, status == VP8_STATUS_OUT_OF_MEMORY);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, status != VP8_STATUS_OK);
        return S_OK;
    }

    // Reads the ICCP chunk that follows the VP8X chunk when the VP8X ICC flag is set.
    HRESULT readIcc(StreamReader& stream, const std::vector<std::byte>& header)
    {
        m_icc.clear();
        // RIFF header (12) + "VP8X" + size (8) + flags (4) + canvas (6) = 30 bytes.
        if (header.size() < 30 || std::memcmp(header.data() + 12, "VP8X", 4) != 0)
        {
            return S_OK;
        }
        constexpr uint8_t kIccFlag = 0x20;
        if ((static_cast<uint8_t>(header[20]) & kIccFlag) == 0)
        {
            return S_OK;
        }
        std::array<std::byte, 8> chunk{};
        if (FAILED(stream.readAt(30, chunk)) || std::memcmp(chunk.data(), "ICCP", 4) != 0)
        {
            return S_OK; // flag without the chunk where the specification puts it: ignore the profile
        }
        const uint32_t size = le32(chunk.data() + 4);
        if (size == 0 || size > kMaxIccBytes || 38ull + size > stream.size())
        {
            return S_OK;
        }
        m_icc.resize(size);
        if (FAILED(stream.readAt(38, m_icc)))
        {
            m_icc.clear();
        }
        return S_OK;
    }

    HRESULT openAnimation(StreamReader& stream)
    {
        RETURN_IF_FAILED(stream.readAll(kMaxFileBytes, m_data));
        WebPAnimDecoderOptions options;
        RETURN_HR_IF(E_FAIL, !WebPAnimDecoderOptionsInit(&options));
        options.color_mode = MODE_BGRA;
        options.use_threads = 0;
        WebPData webp{reinterpret_cast<const uint8_t*>(m_data.data()), m_data.size()};
        m_anim.reset(WebPAnimDecoderNew(&webp, &options));
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !m_anim);
        WebPAnimInfo anim{};
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !WebPAnimDecoderGetInfo(m_anim.get(), &anim));
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, anim.frame_count == 0 || anim.canvas_width != m_info.width ||
                                                 anim.canvas_height != m_info.height);
        m_info.frameCount = anim.frame_count;
        m_info.animated = true;
        return S_OK;
    }

    HRESULT decodeAnimationFrame(uint32_t index, ImageBuffer& out)
    {
        if (index < m_animNext)
        {
            WebPAnimDecoderReset(m_anim.get());
            m_animNext = 0;
        }
        uint8_t* canvas = nullptr;
        while (m_animNext <= index)
        {
            int timestamp = 0;
            RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !WebPAnimDecoderHasMoreFrames(m_anim.get()));
            if (!WebPAnimDecoderGetNext(m_anim.get(), &canvas, &timestamp))
            {
                // The decoder state is undefined after an error: restart next time.
                WebPAnimDecoderReset(m_anim.get());
                m_animNext = 0;
                return WINCODEC_ERR_BADIMAGE;
            }
            ++m_animNext;
        }
        const size_t rowBytes = static_cast<size_t>(m_info.width) * 4;
        for (uint32_t y = 0; y < m_info.height; ++y)
        {
            std::memcpy(out.pixels.data() + static_cast<size_t>(y) * out.stride, canvas + y * rowBytes, rowBytes);
        }
        return S_OK;
    }

    ImageInfo m_info;
    std::vector<std::byte> m_icc;
    std::vector<std::byte> m_data; // whole file, animations only (WebPAnimDecoder keeps pointers into it)
    std::unique_ptr<WebPAnimDecoder, AnimDecoderDeleter> m_anim;
    uint32_t m_animNext = 0; // index of the next frame WebPAnimDecoderGetNext returns
};

} // namespace

std::unique_ptr<Backend> createWebpBackend()
{
    return std::make_unique<WebpBackend>();
}

} // namespace wickit::web

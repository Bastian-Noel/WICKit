// JPEG XL backend (libjxl).
//
// The file is fed to the decoder in chunks read from the stream (CLAUDE.md §7.1: no full copy).
// open() stops after the color encoding, except for animations, where it walks the frame
// headers to count the frames (no pixel is decoded).
// Output: 8-bit -> BGRA8, 9 to 16-bit -> RGBA16, float -> RGBA float (linear sRGB, i.e. scRGB,
// when the codestream is XYB and the decoder is free to choose the output space).
// libjxl applies the orientation and composites animation frames (coalescing, the default).

#include <windows.h>
#include <wincodec.h>

#include <jxl/decode.h>
#include <jxl/decode_cxx.h>
#include <jxl/thread_parallel_runner.h>
#include <jxl/thread_parallel_runner_cxx.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <vector>

#include <wil/result_macros.h>

#include "web/backends.h"

namespace omni::web
{
namespace
{

constexpr size_t kChunkBytes = 64 * 1024;
// Decoding threads: the Explorer decodes many thumbnails at once (CLAUDE.md §7.1).
constexpr size_t kThreads = 2;
// Animated files: frames are counted at open(); refuse absurd counts.
constexpr uint32_t kMaxFrames = 100'000;

// Feeds a JxlDecoder from a StreamReader, keeping the bytes the decoder did not consume.
class Feeder
{
  public:
    explicit Feeder(StreamReader& stream) : m_stream(stream), m_buffer(kChunkBytes)
    {
    }

    // JxlDecoderProcessInput, refilling input until the decoder reports something else.
    // Returns JXL_DEC_ERROR on truncated files and read errors (m_error tells which).
    JxlDecoderStatus process(JxlDecoder* dec) noexcept
    {
        for (;;)
        {
            const JxlDecoderStatus status = JxlDecoderProcessInput(dec);
            if (status != JXL_DEC_NEED_MORE_INPUT)
            {
                return status;
            }
            if (m_closed)
            {
                m_error = WINCODEC_ERR_BADIMAGE; // truncated
                return JXL_DEC_ERROR;
            }
            const size_t kept = m_attached ? JxlDecoderReleaseInput(dec) : 0;
            m_attached = false;
            if (kept > m_len)
            {
                m_error = E_UNEXPECTED;
                return JXL_DEC_ERROR;
            }
            // Unconsumed bytes are the tail of the previous input: move them to the front.
            std::memmove(m_buffer.data(), m_buffer.data() + (m_len - kept), kept);
            m_len = kept;
            if (m_len == m_buffer.size())
            {
                // The decoder needs more contiguous bytes than the buffer holds.
                if (m_buffer.size() >= (size_t{64} << 20))
                {
                    m_error = WINCODEC_ERR_BADIMAGE;
                    return JXL_DEC_ERROR;
                }
                m_buffer.resize(m_buffer.size() * 2);
            }
            size_t got = 0;
            const HRESULT hr = m_stream.readSome(std::span(m_buffer).subspan(m_len), got);
            if (FAILED(hr))
            {
                m_error = hr;
                return JXL_DEC_ERROR;
            }
            m_len += got;
            if (JxlDecoderSetInput(dec, reinterpret_cast<const uint8_t*>(m_buffer.data()), m_len) != JXL_DEC_SUCCESS)
            {
                m_error = E_UNEXPECTED;
                return JXL_DEC_ERROR;
            }
            m_attached = true;
            if (got == 0 || m_stream.tell() >= m_stream.size())
            {
                JxlDecoderCloseInput(dec);
                m_closed = true;
            }
        }
    }

    [[nodiscard]] HRESULT error() const noexcept
    {
        return m_error;
    }

  private:
    StreamReader& m_stream;
    std::vector<std::byte> m_buffer;
    size_t m_len = 0;
    bool m_attached = false;
    bool m_closed = false;
    HRESULT m_error = WINCODEC_ERR_BADIMAGE;
};

bool isSrgb(const JxlColorEncoding& c, bool linear) noexcept
{
    return (c.color_space == JXL_COLOR_SPACE_RGB || c.color_space == JXL_COLOR_SPACE_GRAY) &&
           c.white_point == JXL_WHITE_POINT_D65 &&
           (c.color_space == JXL_COLOR_SPACE_GRAY || c.primaries == JXL_PRIMARIES_SRGB) &&
           c.transfer_function == (linear ? JXL_TRANSFER_FUNCTION_LINEAR : JXL_TRANSFER_FUNCTION_SRGB);
}

class JxlBackend final : public Backend
{
  public:
    HRESULT open(StreamReader& stream) noexcept override
    try
    {
        std::vector<std::byte> header;
        RETURN_IF_FAILED(stream.readHeader(16, header));
        const JxlSignature sig = JxlSignatureCheck(reinterpret_cast<const uint8_t*>(header.data()), header.size());
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, sig != JXL_SIG_CODESTREAM && sig != JXL_SIG_CONTAINER);

        m_info = {};
        m_icc.clear();
        RETURN_IF_FAILED(stream.seek(0));
        auto dec = JxlDecoderMake(nullptr);
        RETURN_IF_NULL_ALLOC(dec.get());
        RETURN_HR_IF(E_FAIL, JxlDecoderSubscribeEvents(dec.get(), JXL_DEC_BASIC_INFO | JXL_DEC_COLOR_ENCODING |
                                                                       JXL_DEC_FRAME) != JXL_DEC_SUCCESS);
        Feeder feeder(stream);
        uint32_t frames = 0;
        for (;;)
        {
            const JxlDecoderStatus status = feeder.process(dec.get());
            if (status == JXL_DEC_ERROR)
            {
                // Header errors before the basic info mean a corrupt header.
                return m_haveBasic ? feeder.error() : WINCODEC_ERR_BADHEADER;
            }
            if (status == JXL_DEC_BASIC_INFO)
            {
                RETURN_IF_FAILED(onBasicInfo(dec.get()));
            }
            else if (status == JXL_DEC_COLOR_ENCODING)
            {
                RETURN_IF_FAILED(onColorEncoding(dec.get()));
                if (!m_info.animated)
                {
                    break; // a still image has one frame: no need to read further
                }
            }
            else if (status == JXL_DEC_FRAME)
            {
                RETURN_HR_IF(WINCODEC_ERR_BADHEADER, ++frames > kMaxFrames);
            }
            else if (status == JXL_DEC_SUCCESS)
            {
                break;
            }
            else
            {
                return WINCODEC_ERR_BADHEADER;
            }
        }
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !m_haveBasic);
        if (m_info.animated)
        {
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, frames == 0);
            m_info.frameCount = frames;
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
        RETURN_HR_IF(E_UNEXPECTED, !m_haveBasic);
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index >= m_info.frameCount);
        RETURN_IF_FAILED(out.allocate(m_info.width, m_info.height, m_info.nativeFormat));
        RETURN_IF_FAILED(stream.seek(0));

        auto dec = JxlDecoderMake(nullptr);
        RETURN_IF_NULL_ALLOC(dec.get());
        auto runner = JxlThreadParallelRunnerMake(nullptr, kThreads);
        RETURN_IF_NULL_ALLOC(runner.get());
        RETURN_HR_IF(E_FAIL, JxlDecoderSetParallelRunner(dec.get(), JxlThreadParallelRunner, runner.get()) !=
                                 JXL_DEC_SUCCESS);
        RETURN_HR_IF(E_FAIL, JxlDecoderSubscribeEvents(dec.get(), JXL_DEC_BASIC_INFO | JXL_DEC_COLOR_ENCODING |
                                                                       JXL_DEC_FULL_IMAGE) != JXL_DEC_SUCCESS);
        RETURN_HR_IF(E_FAIL, JxlDecoderSetUnpremultiplyAlpha(dec.get(), JXL_TRUE) != JXL_DEC_SUCCESS);
        if (index > 0)
        {
            JxlDecoderSkipFrames(dec.get(), index);
        }

        const JxlPixelFormat format = pixelFormat(out.stride);
        Feeder feeder(stream);
        for (;;)
        {
            const JxlDecoderStatus status = feeder.process(dec.get());
            if (status == JXL_DEC_ERROR)
            {
                return feeder.error();
            }
            if (status == JXL_DEC_BASIC_INFO)
            {
                JxlBasicInfo basic{};
                RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, JxlDecoderGetBasicInfo(dec.get(), &basic) != JXL_DEC_SUCCESS);
                // The file must not have changed since open().
                RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, basic.xsize != m_basic.xsize || basic.ysize != m_basic.ysize);
                setPreferredProfile(dec.get());
            }
            else if (status == JXL_DEC_COLOR_ENCODING)
            {
                // Nothing to read: the profile was taken at open().
            }
            else if (status == JXL_DEC_NEED_IMAGE_OUT_BUFFER)
            {
                size_t needed = 0;
                RETURN_HR_IF(WINCODEC_ERR_BADIMAGE,
                             JxlDecoderImageOutBufferSize(dec.get(), &format, &needed) != JXL_DEC_SUCCESS);
                RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, needed > out.pixels.size());
                RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, JxlDecoderSetImageOutBuffer(dec.get(), &format, out.pixels.data(),
                                                                                out.pixels.size()) != JXL_DEC_SUCCESS);
            }
            else if (status == JXL_DEC_FULL_IMAGE)
            {
                break; // the requested frame (earlier ones were skipped)
            }
            else
            {
                // JXL_DEC_SUCCESS before the frame: fewer frames than counted at open().
                return WINCODEC_ERR_BADIMAGE;
            }
        }
        if (m_info.nativeFormat == PixelFormat::Bgra8)
        {
            for (uint32_t y = 0; y < out.height; ++y)
            {
                std::byte* row = out.pixels.data() + static_cast<size_t>(y) * out.stride;
                for (uint32_t x = 0; x < out.width; ++x)
                {
                    std::swap(row[x * 4], row[x * 4 + 2]);
                }
            }
        }
        return S_OK;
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
    HRESULT onBasicInfo(JxlDecoder* dec)
    {
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, JxlDecoderGetBasicInfo(dec, &m_basic) != JXL_DEC_SUCCESS);
        m_haveBasic = true;
        uint32_t width = m_basic.xsize;
        uint32_t height = m_basic.ysize;
        if (m_basic.orientation >= JXL_ORIENT_TRANSPOSE)
        {
            std::swap(width, height); // xsize/ysize are given before the orientation is applied
        }
        m_info.width = width;
        m_info.height = height;
        m_info.hasAlpha = m_basic.alpha_bits > 0;
        m_info.animated = m_basic.have_animation != JXL_FALSE;
        if (m_basic.exponent_bits_per_sample > 0)
        {
            m_info.nativeFormat = PixelFormat::RgbaFloat;
        }
        else if (m_basic.bits_per_sample > 8)
        {
            m_info.nativeFormat = PixelFormat::Rgba16;
        }
        else
        {
            m_info.nativeFormat = PixelFormat::Bgra8;
        }
        uint32_t stride = 0;
        size_t bytes = 0;
        RETURN_IF_FAILED(checkedImageSize(width, height, m_info.nativeFormat, kDefaultMaxPixels, stride, bytes));
        setPreferredProfile(dec);
        return S_OK;
    }

    // XYB codestreams (lossy) can be decoded to any space: ask for sRGB (scRGB for float).
    void setPreferredProfile(JxlDecoder* dec) const noexcept
    {
        if (m_basic.uses_original_profile)
        {
            return; // pixels are stored in the original space: keep it, the ICC describes it
        }
        // Same fields as JxlColorEncodingSetToSRGB (declared in encode.h, not needed by the decoder).
        JxlColorEncoding srgb{};
        srgb.color_space = m_basic.num_color_channels == 1 ? JXL_COLOR_SPACE_GRAY : JXL_COLOR_SPACE_RGB;
        srgb.white_point = JXL_WHITE_POINT_D65;
        srgb.primaries = JXL_PRIMARIES_SRGB;
        srgb.transfer_function = JXL_TRANSFER_FUNCTION_SRGB;
        srgb.rendering_intent = JXL_RENDERING_INTENT_PERCEPTUAL;
        if (m_info.nativeFormat == PixelFormat::RgbaFloat)
        {
            srgb.transfer_function = JXL_TRANSFER_FUNCTION_LINEAR;
        }
        JxlDecoderSetPreferredColorProfile(dec, &srgb);
    }

    // Keeps the ICC profile of the output pixels, unless it is the default space of the
    // WIC pixel format (sRGB, or linear sRGB for float), which needs no color context.
    HRESULT onColorEncoding(JxlDecoder* dec)
    {
        m_icc.clear();
        JxlColorEncoding encoded{};
        if (JxlDecoderGetColorAsEncodedProfile(dec, JXL_COLOR_PROFILE_TARGET_DATA, &encoded) == JXL_DEC_SUCCESS &&
            isSrgb(encoded, m_info.nativeFormat == PixelFormat::RgbaFloat))
        {
            return S_OK;
        }
        size_t size = 0;
        if (JxlDecoderGetICCProfileSize(dec, JXL_COLOR_PROFILE_TARGET_DATA, &size) != JXL_DEC_SUCCESS || size == 0)
        {
            return S_OK;
        }
        m_icc.resize(size);
        if (JxlDecoderGetColorAsICCProfile(dec, JXL_COLOR_PROFILE_TARGET_DATA,
                                           reinterpret_cast<uint8_t*>(m_icc.data()), size) != JXL_DEC_SUCCESS)
        {
            m_icc.clear();
        }
        return S_OK;
    }

    [[nodiscard]] JxlPixelFormat pixelFormat(uint32_t stride) const noexcept
    {
        JxlPixelFormat f{};
        f.num_channels = 4; // gray is expanded to RGB, missing alpha is filled with opaque
        f.endianness = JXL_NATIVE_ENDIAN;
        f.align = stride;
        switch (m_info.nativeFormat)
        {
        case PixelFormat::RgbaFloat:
            f.data_type = JXL_TYPE_FLOAT;
            break;
        case PixelFormat::Rgba16:
            f.data_type = JXL_TYPE_UINT16;
            break;
        default:
            f.data_type = JXL_TYPE_UINT8;
            break;
        }
        return f;
    }

    ImageInfo m_info;
    JxlBasicInfo m_basic{};
    bool m_haveBasic = false;
    std::vector<std::byte> m_icc;
};

} // namespace

std::unique_ptr<Backend> createJxlBackend()
{
    return std::make_unique<JxlBackend>();
}

} // namespace omni::web

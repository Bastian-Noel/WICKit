// HEIF-family backend (libheif 1.23, loaded from heif.dll next to img_heif.dll; AV1 through the
// heif-dav1d.dll plugin, HEVC through heif-ffmpegdec.dll when it is installed). One backend serves every HEIF brand; the WIC CLSID only says which
// formats.toml entry registered it.
//
// open() parses the boxes (ftyp/meta, never the coded image) through a heif_reader over the
// WIC stream; decodeFrame() decodes the primary image, transformations (irot/imir/clap) applied
// by libheif. Output: 8-bit -> BGRA8, 9 to 16-bit -> RGBA16 (values rescaled to 16 bits).
// Premultiplied alpha ('prem' reference) is converted to straight alpha.
// Not done yet (docs/PROGRESS.md): image sequences (avis/msf1: first image only), depth/aux
// images, nclx (CICP) to ICC conversion (only embedded ICC profiles are exposed), thumbnails
// through IWICBitmapDecoder::GetThumbnail, EXIF/XMP.

#include <windows.h>
#include <delayimp.h>
#include <wincodec.h>

#include <libheif/heif.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <wil/result_macros.h>

#include "heif/backends.h"
#include "omni/core/side_by_side.h"

namespace omni::heif
{
namespace
{

// --------------------------------------------------------------------------------- library

struct Library
{
    HRESULT status = E_UNEXPECTED;
};

// Loads heif.dll, initializes libheif once per process, then loads the decoder plugins by full
// path. Never undone: heif.dll stays loaded with the module (heif_deinit at DLL unload would race
// with other threads still inside libheif).
HRESULT initLibrary() noexcept
{
    static Library library;
    static std::once_flag once;
    try
    {
        std::call_once(once, [] {
            if (loadSideBySide(L"heif.dll") == nullptr)
            {
                library.status = WINCODEC_ERR_COMPONENTINITIALIZEFAILURE;
                return;
            }
            if (heif_init(nullptr).code != heif_error_Ok)
            {
                library.status = WINCODEC_ERR_COMPONENTINITIALIZEFAILURE;
                return;
            }
            // heif_load_plugin() uses LoadLibraryA: pass the full path in the ANSI code page and
            // refuse a folder that cannot be represented in it.
            const std::wstring folder = thisModuleFolder();
            for (const wchar_t* plugin : {L"heif-dav1d.dll", L"heif-ffmpegdec.dll"})
            {
                const std::wstring path = folder + plugin;
                BOOL lossy = FALSE;
                const int n = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, path.c_str(), -1, nullptr, 0, nullptr, &lossy);
                if (n <= 0 || lossy)
                {
                    continue;
                }
                std::string ansi(static_cast<size_t>(n), '\0');
                WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, path.c_str(), -1, ansi.data(), n, nullptr, &lossy);
                if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES)
                {
                    const heif_plugin_info* info = nullptr;
                    (void)heif_load_plugin(ansi.c_str(), &info); // a missing codec shows up at decode time
                }
            }
            library.status = S_OK;
        });
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return library.status;
}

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
    try
    {
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index != 0);
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, !m_handle);
        m_stream = &stream; // WicDecoder moved the reader it gave to open()

        const bool hdr = m_info.nativeFormat == PixelFormat::Rgba16;
        std::unique_ptr<heif_decoding_options, OptionsDeleter> options(heif_decoding_options_alloc());
        RETURN_IF_NULL_ALLOC(options.get());
        heif_image* raw = nullptr;
        const heif_error err = heif_decode_image(m_handle.get(), &raw, heif_colorspace_RGB,
                                                 hdr ? heif_chroma_interleaved_RRGGBBAA_LE : heif_chroma_interleaved_RGBA,
                                                 options.get());
        std::unique_ptr<heif_image, ImageDeleter> image(raw);
        // No plugin for the codec (HEVC without heif-ffmpegdec.dll): not a broken file.
        RETURN_HR_IF(WINCODEC_ERR_COMPONENTNOTFOUND,
                     err.code == heif_error_Unsupported_feature && err.subcode == heif_suberror_Unsupported_codec);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, err.code != heif_error_Ok || !image);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE,
                     heif_image_get_width(image.get(), heif_channel_interleaved) != static_cast<int>(m_info.width) ||
                         heif_image_get_height(image.get(), heif_channel_interleaved) != static_cast<int>(m_info.height));

        size_t srcStride = 0;
        const uint8_t* src = heif_image_get_plane_readonly2(image.get(), heif_channel_interleaved, &srcStride);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, src == nullptr);
        const size_t rowBytes = static_cast<size_t>(m_info.width) * (hdr ? 8 : 4);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, srcStride < rowBytes);
        const bool premultiplied = m_info.hasAlpha && heif_image_is_premultiplied_alpha(image.get()) != 0;

        RETURN_IF_FAILED(out.allocate(m_info.width, m_info.height, m_info.nativeFormat));
        if (hdr)
        {
            const int range = heif_image_get_bits_per_pixel_range(image.get(), heif_channel_interleaved);
            RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, range < 1 || range > 16);
            const uint32_t maxValue = (1u << range) - 1;
            for (uint32_t y = 0; y < m_info.height; ++y)
            {
                const uint8_t* s = src + y * srcStride;
                auto* d = reinterpret_cast<uint16_t*>(out.pixels.data() + static_cast<size_t>(y) * out.stride);
                for (uint32_t i = 0; i < m_info.width * 4; ++i)
                {
                    const uint32_t v = std::min<uint32_t>(s[i * 2] | (s[i * 2 + 1] << 8), maxValue);
                    d[i] = static_cast<uint16_t>((v * 65535u + maxValue / 2) / maxValue);
                }
                if (premultiplied)
                {
                    for (uint32_t x = 0; x < m_info.width; ++x)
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
            for (uint32_t y = 0; y < m_info.height; ++y)
            {
                const uint8_t* s = src + y * srcStride;
                auto* d = reinterpret_cast<uint8_t*>(out.pixels.data() + static_cast<size_t>(y) * out.stride);
                for (uint32_t x = 0; x < m_info.width; ++x)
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

} // namespace omni::heif

// heif.dll is delay-loaded (/DELAYLOAD in modules/heif/CMakeLists.txt): resolve it next to the
// module that links this backend (img_heif.dll, or the fuzzer executable).
extern "C" const PfnDliHook __pfnDliNotifyHook2 = omni::delayLoadHook;

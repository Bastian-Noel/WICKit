// Camera RAW backend (LibRaw 0.22, linked statically under CDDL-1.0).
//
// - open(): LibRaw parses the header through StreamDatastream (no pixel data read); the
//   output size is predicted with adjust_sizes_info_only() (Fuji rotation, pixel aspect,
//   orientation), then the LibRaw instance is released: WicDecoder moves the StreamReader
//   after open(), so nothing may keep a reference to it.
// - decodeFrame(): a fresh LibRaw instance opens, unpacks and develops the file
//   (dcraw_process), then dcraw_make_mem_image() returns 8-bit RGB with the orientation
//   applied; it is converted to BGRA. Data errors (truncated or corrupt sensor data) fail the
//   decode instead of showing a partial image.
// - embeddedImage(): the camera's own previews (JPEG decoded with the Windows JPEG decoder
//   in-process, or 8-bit bitmaps), turned like the developed image.
// LibRaw objects are ~800 KB: always on the heap. LibRaw throws internally (its API functions
// catch and return error codes); every entry point here also catches everything.

#include <windows.h>
#include <wincodec.h>

#include <libraw.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <new>
#include <vector>

#include <wil/com.h>
#include <wil/result_macros.h>

#include "develop_params.h"
#include "libraw_stream.h"
#include "raw/backends.h"

namespace omni::raw
{
namespace
{

// A thumbnail smaller than this on its long side is only used when nothing larger exists.
constexpr uint32_t kMinThumbnailSide = 256;

// Bytes the sensor data decoders may read past the end of a complete file: bit readers fetch
// ahead (the Olympus decoder reads beyond the end of complete E-3 files). Truncation is mostly
// caught by the data range check; this is a second guard for decoders that read until the end.
constexpr uint64_t kMaxMissingBytes = 1024 * 1024;

// The sensor data range announced by the file must lie inside it: LibRaw skips missing tiles
// and strips of some formats (DNG) without reporting an error.
bool dataInsideFile(LibRaw& lr, uint64_t fileSize) noexcept
{
    const auto& u = lr.get_internal_data_pointer()->unpacker_data;
    if (u.data_offset < 0 || static_cast<uint64_t>(u.data_offset) >= fileSize)
    {
        return false;
    }
    return u.data_size <= 0 || static_cast<uint64_t>(u.data_size) <= fileSize - static_cast<uint64_t>(u.data_offset);
}

std::unique_ptr<LibRaw> makeLibRaw()
{
    auto lr = std::make_unique<LibRaw>(LIBRAW_OPTIONS_NO_DATAERR_CALLBACK);
    applyDevelopParams(*lr);
    return lr;
}

HRESULT openError(int rc) noexcept
{
    switch (rc)
    {
    case LIBRAW_FILE_UNSUPPORTED:
        return WINCODEC_ERR_UNKNOWNIMAGEFORMAT;
    case LIBRAW_UNSUFFICIENT_MEMORY:
        return E_OUTOFMEMORY;
    case LIBRAW_TOO_BIG:
        return WINCODEC_ERR_IMAGESIZEOUTOFRANGE;
    default:
        return WINCODEC_ERR_BADHEADER;
    }
}

HRESULT decodeError(int rc) noexcept
{
    switch (rc)
    {
    case LIBRAW_UNSUFFICIENT_MEMORY:
        return E_OUTOFMEMORY;
    case LIBRAW_TOO_BIG:
        return WINCODEC_ERR_IMAGESIZEOUTOFRANGE;
    case LIBRAW_FILE_UNSUPPORTED:
    case LIBRAW_NOT_IMPLEMENTED:
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    default:
        return WINCODEC_ERR_BADIMAGE;
    }
}

bool belongsTo(const libraw_iparams_t& id, RawFamily family) noexcept
{
    if (family == RawFamily::Any)
    {
        return true;
    }
    if (id.dng_version != 0)
    {
        return family == RawFamily::Dng;
    }
    switch (id.maker_index)
    {
    case LIBRAW_CAMERAMAKER_Canon:
        return family == RawFamily::Canon;
    case LIBRAW_CAMERAMAKER_Nikon:
        return family == RawFamily::Nikon;
    case LIBRAW_CAMERAMAKER_Sony:
        return family == RawFamily::Sony;
    case LIBRAW_CAMERAMAKER_Olympus:
    case LIBRAW_CAMERAMAKER_OmDigital:
        return family == RawFamily::Olympus;
    case LIBRAW_CAMERAMAKER_Fujifilm:
        return family == RawFamily::Fujifilm;
    case LIBRAW_CAMERAMAKER_Panasonic:
    case LIBRAW_CAMERAMAKER_Leica:
        return family == RawFamily::Panasonic;
    case LIBRAW_CAMERAMAKER_Pentax:
    case LIBRAW_CAMERAMAKER_Ricoh:
        return family == RawFamily::Pentax;
    default:
        return family == RawFamily::Other;
    }
}

struct MemImageDeleter
{
    void operator()(libraw_processed_image_t* image) const noexcept
    {
        LibRaw::dcraw_clear_mem(image);
    }
};
using MemImage = std::unique_ptr<libraw_processed_image_t, MemImageDeleter>;

// Output pixel (row, col) of an image turned by LibRaw `flip` comes from source pixel
// flip_index(row, col) (LibRaw::flip_index, used by dcraw_make_mem_image).
HRESULT applyFlip(const ImageBuffer& src, int flip, ImageBuffer& out) noexcept
{
    const bool transpose = (flip & 4) != 0;
    const uint32_t w = transpose ? src.height : src.width;
    const uint32_t h = transpose ? src.width : src.height;
    RETURN_IF_FAILED(out.allocate(w, h, src.format));
    const uint32_t bpp = bytesPerPixel(src.format);
    for (uint32_t row = 0; row < h; ++row)
    {
        std::byte* dst = out.pixels.data() + static_cast<size_t>(row) * out.stride;
        for (uint32_t col = 0; col < w; ++col)
        {
            uint32_t r = row;
            uint32_t c = col;
            if (transpose)
            {
                std::swap(r, c);
            }
            if (flip & 2)
            {
                r = src.height - 1 - r;
            }
            if (flip & 1)
            {
                c = src.width - 1 - c;
            }
            std::memcpy(dst + static_cast<size_t>(col) * bpp,
                        src.pixels.data() + static_cast<size_t>(r) * src.stride + static_cast<size_t>(c) * bpp, bpp);
        }
    }
    return S_OK;
}

// Decodes a JPEG held in memory with the Windows JPEG decoder (Microsoft vendor), to BGRA.
HRESULT decodeJpeg(const void* data, size_t size, ImageBuffer& out) noexcept
try
{
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, data == nullptr || size == 0 || size > UINT32_MAX);
    wil::com_ptr_nothrow<IWICImagingFactory> factory;
    RETURN_IF_FAILED(
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    wil::com_ptr_nothrow<IWICStream> stream;
    RETURN_IF_FAILED(factory->CreateStream(&stream));
    RETURN_IF_FAILED(stream->InitializeFromMemory(static_cast<BYTE*>(const_cast<void*>(data)), static_cast<DWORD>(size)));
    wil::com_ptr_nothrow<IWICBitmapDecoder> decoder;
    RETURN_IF_FAILED(factory->CreateDecoder(GUID_ContainerFormatJpeg, &GUID_VendorMicrosoft, &decoder));
    RETURN_IF_FAILED(decoder->Initialize(stream.get(), WICDecodeMetadataCacheOnDemand));
    wil::com_ptr_nothrow<IWICBitmapFrameDecode> frame;
    RETURN_IF_FAILED(decoder->GetFrame(0, &frame));
    UINT w = 0;
    UINT h = 0;
    RETURN_IF_FAILED(frame->GetSize(&w, &h));
    RETURN_IF_FAILED(out.allocate(w, h, PixelFormat::Bgra8));
    wil::com_ptr_nothrow<IWICFormatConverter> converter;
    RETURN_IF_FAILED(factory->CreateFormatConverter(&converter));
    RETURN_IF_FAILED(converter->Initialize(frame.get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr,
                                           0.0, WICBitmapPaletteTypeCustom));
    RETURN_HR_IF(E_UNEXPECTED, out.pixels.size() > UINT32_MAX);
    return converter->CopyPixels(nullptr, out.stride, static_cast<UINT>(out.pixels.size()),
                                 reinterpret_cast<BYTE*>(out.pixels.data()));
}
CATCH_RETURN()

class RawBackend final : public Backend
{
  public:
    explicit RawBackend(RawFamily family) noexcept : m_family(family)
    {
    }

    HRESULT open(StreamReader& stream) noexcept override
    try
    {
        m_info = {};
        m_thumbs.clear();
        auto lr = makeLibRaw();
        StreamDatastream source(stream);
        const int rc = lr->open_datastream(&source);
        if (rc != LIBRAW_SUCCESS)
        {
            return openError(rc);
        }
        const libraw_data_t& d = lr->imgdata;
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, !belongsTo(d.idata, m_family));
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, d.idata.raw_count == 0 || d.sizes.raw_width == 0 ||
                                                          d.sizes.raw_height == 0 || d.idata.colors < 1 ||
                                                          d.idata.colors > 4);
        // Copied before adjust_sizes_info_only(), which changes the state of the instance.
        m_thumbs.assign(d.thumbs_list.thumblist,
                        d.thumbs_list.thumblist + std::clamp(d.thumbs_list.thumbcount, 0, LIBRAW_THUMBNAIL_MAXCOUNT));
        m_flip = d.sizes.flip;
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, lr->adjust_sizes_info_only() != LIBRAW_SUCCESS);
        m_info.width = d.sizes.iwidth;
        m_info.height = d.sizes.iheight;
        m_info.nativeFormat = PixelFormat::Bgra8;
        m_info.hasAlpha = false;
        m_info.frameCount = 1;
        uint32_t stride = 0;
        size_t bytes = 0;
        RETURN_IF_FAILED(checkedImageSize(m_info.width, m_info.height, PixelFormat::Bgra8, kDefaultMaxPixels, stride,
                                          bytes));
        return S_OK;
    }
    catch (const std::bad_alloc&)
    {
        return E_OUTOFMEMORY;
    }
    catch (...)
    {
        return WINCODEC_ERR_BADHEADER;
    }

    [[nodiscard]] const ImageInfo& info() const noexcept override
    {
        return m_info;
    }

    HRESULT decodeFrame(StreamReader& stream, uint32_t index, ImageBuffer& out) noexcept override
    try
    {
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index != 0);
        auto lr = makeLibRaw();
        StreamDatastream source(stream);
        int rc = lr->open_datastream(&source);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, rc != LIBRAW_SUCCESS);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !dataInsideFile(*lr, stream.size()));
        source.resetMissing();
        rc = lr->unpack();
        if (rc != LIBRAW_SUCCESS)
        {
            return decodeError(rc);
        }
        // Short or corrupt sensor data: LibRaw would develop garbage (WIC cannot report a partial image).
        // Some LibRaw decoders do not notice a truncated file (they leave zeros): reads past the end
        // are counted by the datastream.
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, lr->error_count() != 0 || source.missingBytes() > kMaxMissingBytes);
        rc = lr->dcraw_process();
        if (rc != LIBRAW_SUCCESS)
        {
            return decodeError(rc);
        }
        int err = LIBRAW_SUCCESS;
        MemImage image(lr->dcraw_make_mem_image(&err));
        RETURN_HR_IF(decodeError(err), !image || err != LIBRAW_SUCCESS);
        lr.reset(); // release the working buffers before allocating the output
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, image->type != LIBRAW_IMAGE_BITMAP || image->bits != 8 ||
                                                (image->colors != 3 && image->colors != 1));
        // The file must develop to the size announced by open().
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, image->width != m_info.width || image->height != m_info.height);
        const size_t srcStride = static_cast<size_t>(image->width) * image->colors;
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, image->data_size < srcStride * image->height);
        RETURN_IF_FAILED(out.allocate(m_info.width, m_info.height, PixelFormat::Bgra8));
        toBgra(image->data, srcStride, image->colors, out);
        return S_OK;
    }
    catch (const std::bad_alloc&)
    {
        return E_OUTOFMEMORY;
    }
    catch (...)
    {
        return WINCODEC_ERR_BADIMAGE;
    }

    HRESULT embeddedImage(StreamReader& stream, EmbeddedImage kind, ImageBuffer& out) noexcept override
    try
    {
        std::vector<int> order = candidates(kind);
        RETURN_HR_IF(WINCODEC_ERR_CODECNOTHUMBNAIL, order.empty());
        for (const int index : order)
        {
            ImageBuffer decoded;
            if (SUCCEEDED(decodeThumb(stream, index, decoded)))
            {
                if (m_flip == 0)
                {
                    out = std::move(decoded);
                    return S_OK;
                }
                return applyFlip(decoded, m_flip, out);
            }
        }
        return WINCODEC_ERR_CODECNOTHUMBNAIL;
    }
    catch (const std::bad_alloc&)
    {
        return E_OUTOFMEMORY;
    }
    catch (...)
    {
        return WINCODEC_ERR_CODECNOTHUMBNAIL;
    }

  private:
    static void toBgra(const unsigned char* src, size_t srcStride, int colors, ImageBuffer& out) noexcept
    {
        for (uint32_t y = 0; y < out.height; ++y)
        {
            const unsigned char* s = src + y * srcStride;
            auto* d = reinterpret_cast<unsigned char*>(out.pixels.data()) + static_cast<size_t>(y) * out.stride;
            for (uint32_t x = 0; x < out.width; ++x, d += 4)
            {
                if (colors == 3)
                {
                    d[0] = s[2];
                    d[1] = s[1];
                    d[2] = s[0];
                    s += 3;
                }
                else
                {
                    d[0] = d[1] = d[2] = *s++;
                }
                d[3] = 0xFF;
            }
        }
    }

    // Thumbnail list indices worth trying, best first.
    [[nodiscard]] std::vector<int> candidates(EmbeddedImage kind) const
    {
        struct Entry
        {
            int index;
            uint64_t area;
            uint32_t longSide;
            unsigned length;
        };
        std::vector<Entry> entries;
        for (size_t i = 0; i < m_thumbs.size(); ++i)
        {
            const auto& t = m_thumbs[i];
            switch (t.tformat)
            {
            case LIBRAW_INTERNAL_THUMBNAIL_JPEG:
            case LIBRAW_INTERNAL_THUMBNAIL_PPM:
            case LIBRAW_INTERNAL_THUMBNAIL_KODAK_THUMB:
            case LIBRAW_INTERNAL_THUMBNAIL_KODAK_YCBCR:
            case LIBRAW_INTERNAL_THUMBNAIL_KODAK_RGB:
            case LIBRAW_INTERNAL_THUMBNAIL_DNG_YCBCR:
                break;
            default:
                continue; // JPEG XL, 16-bit, layers... not decoded here
            }
            if (t.tlength == 0)
            {
                continue;
            }
            entries.push_back({static_cast<int>(i), static_cast<uint64_t>(t.twidth) * t.theight,
                               std::max<uint32_t>(t.twidth, t.theight), t.tlength});
        }
        // Largest first (by area, then by byte size when the dimensions are unknown).
        std::ranges::sort(entries, [](const Entry& a, const Entry& b) {
            return a.area != b.area ? a.area > b.area : a.length > b.length;
        });
        if (kind == EmbeddedImage::Thumbnail)
        {
            // Smallest one that is still large enough, then the others from the largest down.
            auto enough = std::ranges::find_if(entries.rbegin(), entries.rend(),
                                               [](const Entry& e) { return e.longSide >= kMinThumbnailSide; });
            if (enough != entries.rend())
            {
                const Entry pick = *enough;
                entries.erase(std::next(enough).base());
                entries.insert(entries.begin(), pick);
            }
        }
        std::vector<int> order;
        for (const auto& e : entries)
        {
            order.push_back(e.index);
        }
        return order;
    }

    HRESULT decodeThumb(StreamReader& stream, int index, ImageBuffer& out) const
    {
        auto lr = makeLibRaw();
        StreamDatastream source(stream);
        RETURN_HR_IF(WINCODEC_ERR_CODECNOTHUMBNAIL, lr->open_datastream(&source) != LIBRAW_SUCCESS);
        RETURN_HR_IF(WINCODEC_ERR_CODECNOTHUMBNAIL, lr->unpack_thumb_ex(index) != LIBRAW_SUCCESS);
        const libraw_thumbnail_t& t = lr->imgdata.thumbnail;
        RETURN_HR_IF(WINCODEC_ERR_CODECNOTHUMBNAIL, t.thumb == nullptr || t.tlength == 0);
        if (t.tformat == LIBRAW_THUMBNAIL_JPEG)
        {
            // Some files list uncompressed previews as JPEG (Canon EOS 20D, IFD2: SOI followed by raw
            // RGB): require SOI and a marker before handing the bytes to the Windows decoder (which
            // logs to stderr).
            const auto* bytes = reinterpret_cast<const unsigned char*>(t.thumb);
            RETURN_HR_IF(WINCODEC_ERR_CODECNOTHUMBNAIL,
                         t.tlength < 4 || bytes[0] != 0xFF || bytes[1] != 0xD8 || bytes[2] != 0xFF);
            return decodeJpeg(t.thumb, t.tlength, out);
        }
        RETURN_HR_IF(WINCODEC_ERR_CODECNOTHUMBNAIL, t.tformat != LIBRAW_THUMBNAIL_BITMAP ||
                                                        (t.tcolors != 3 && t.tcolors != 1) || t.twidth == 0 ||
                                                        t.theight == 0);
        const size_t srcStride = static_cast<size_t>(t.twidth) * t.tcolors;
        RETURN_HR_IF(WINCODEC_ERR_CODECNOTHUMBNAIL, t.tlength < srcStride * t.theight);
        RETURN_IF_FAILED(out.allocate(t.twidth, t.theight, PixelFormat::Bgra8));
        toBgra(reinterpret_cast<const unsigned char*>(t.thumb), srcStride, t.tcolors, out);
        return S_OK;
    }

    RawFamily m_family;
    ImageInfo m_info;
    int m_flip = 0;
    std::vector<libraw_thumbnail_item_t> m_thumbs;
};

} // namespace

std::unique_ptr<Backend> createRawBackend(RawFamily family)
{
    return std::make_unique<RawBackend>(family);
}

} // namespace omni::raw

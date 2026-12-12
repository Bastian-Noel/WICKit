// OpenRaster (.ora) and Krita (.kra): ZIP archives whose composite image is stored as "mergedimage.png".
//
// Written from the OpenRaster specification (baseline 0.0.x: "mimetype" first and stored, content
// "image/openraster"; "mergedimage.png" required since 0.0.5; "Thumbnails/thumbnail.png" at most
// 256x256) and from the layout of Krita documents ("mimetype" = "application/x-krita", "mergedimage.png",
// "preview.png"). KImageFormats was only read for edge cases (logic only, no code copied).
//
// The archive is read through minizip-ng over the WIC stream (no copy of the file); the PNG entry is
// streamed into libspng. Zip bombs are bounded three ways: the declared size of the entry (and a hard
// cap), the bytes actually inflated (never more than declared), the compression ratio of large entries
// (PNG data is already compressed), and libspng limits on image and chunk sizes (100 Mpx, 16 MB per
// ancillary chunk it keeps).

#include "layers/backends.h"

#include <wincodec.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <string_view>
#include <vector>

#include <wil/resource.h>
#include <wil/result.h>

extern "C"
{
#include <mz.h>
#include <mz_strm.h>
#include <mz_zip.h>
}
#include <spng.h>

namespace wickit::layers
{

namespace
{

// A PNG of 100 Mpx in RGBA16 stored without compression is about 800 MB: entries above 1 GiB are refused.
constexpr int64_t kMaxEntryBytes = int64_t{1} << 30;
constexpr int64_t kRatioCheckBytes = 16 << 20;
constexpr int64_t kMaxRatio = 100;
constexpr size_t kMaxMimetypeBytes = 64;
constexpr size_t kMaxIccBytes = 16u << 20;
constexpr size_t kMaxChunkBytes = 16u << 20;    // one ancillary chunk
constexpr size_t kMaxChunkCacheBytes = 64u << 20; // all cached ancillary chunks
constexpr uint32_t kMaxPngSide = 300'000;
constexpr uint32_t kMaxThumbnailSide = 4'096;

// ---------------------------------------------------------------------------------------------
// minizip-ng stream over a StreamReader.
// ---------------------------------------------------------------------------------------------

struct ReaderStream
{
    mz_stream base; // first member: minizip-ng casts the handle to mz_stream*
    StreamReader* reader;
    int32_t error;
};

int32_t rsOpen(void*, const char*, int32_t mode)
{
    return (mode & MZ_OPEN_MODE_WRITE) ? MZ_SUPPORT_ERROR : MZ_OK;
}
int32_t rsIsOpen(void*)
{
    return MZ_OK;
}
int32_t rsRead(void* stream, void* buf, int32_t size)
{
    auto* s = static_cast<ReaderStream*>(stream);
    if (size <= 0)
    {
        return 0;
    }
    size_t got = 0;
    const HRESULT hr = s->reader->readSome(std::span(static_cast<std::byte*>(buf), static_cast<size_t>(size)), got);
    if (FAILED(hr))
    {
        s->error = MZ_READ_ERROR;
        return MZ_READ_ERROR;
    }
    return static_cast<int32_t>(got);
}
int32_t rsWrite(void*, const void*, int32_t)
{
    return MZ_SUPPORT_ERROR;
}
int64_t rsTell(void* stream)
{
    return static_cast<int64_t>(static_cast<ReaderStream*>(stream)->reader->tell());
}
int32_t rsSeek(void* stream, int64_t offset, int32_t origin)
{
    auto* s = static_cast<ReaderStream*>(stream);
    int64_t base = 0;
    switch (origin)
    {
    case MZ_SEEK_SET:
        break;
    case MZ_SEEK_CUR:
        base = static_cast<int64_t>(s->reader->tell());
        break;
    case MZ_SEEK_END:
        base = static_cast<int64_t>(s->reader->size());
        break;
    default:
        return MZ_SEEK_ERROR;
    }
    const int64_t target = base + offset;
    if (target < 0 || FAILED(s->reader->seek(static_cast<uint64_t>(target))))
    {
        return MZ_SEEK_ERROR;
    }
    return MZ_OK;
}
int32_t rsClose(void*)
{
    return MZ_OK;
}
int32_t rsError(void* stream)
{
    return static_cast<ReaderStream*>(stream)->error;
}
void* rsCreate()
{
    return nullptr; // instances are created by ZipArchive, never by minizip-ng
}
void rsDestroy(void**)
{
}
int32_t rsGetProp(void*, int32_t, int64_t*)
{
    return MZ_EXIST_ERROR;
}
int32_t rsSetProp(void*, int32_t, int64_t)
{
    return MZ_EXIST_ERROR;
}

mz_stream_vtbl kReaderStreamVtbl = {rsOpen,  rsIsOpen, rsRead,   rsWrite,  rsTell,    rsSeek,
                                    rsClose, rsError,  rsCreate, rsDestroy, rsGetProp, rsSetProp};

// One open archive and at most one open entry.
class ZipArchive
{
  public:
    ZipArchive() = default;
    ZipArchive(const ZipArchive&) = delete;
    ZipArchive& operator=(const ZipArchive&) = delete;
    ~ZipArchive()
    {
        if (m_zip)
        {
            if (m_entryOpen)
            {
                mz_zip_entry_close(m_zip);
            }
            mz_zip_close(m_zip);
            mz_zip_delete(&m_zip);
        }
    }

    HRESULT open(StreamReader& reader) noexcept
    {
        // Cheap check before minizip-ng looks for the central directory: a local file header first.
        std::array<std::byte, 4> magic{};
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, FAILED(reader.readAt(0, magic)));
        constexpr std::array kLocalHeader{std::byte{'P'}, std::byte{'K'}, std::byte{3}, std::byte{4}};
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, magic != kLocalHeader);
        RETURN_IF_FAILED(reader.seek(0));
        m_stream.base.vtbl = &kReaderStreamVtbl;
        m_stream.base.base = nullptr;
        m_stream.reader = &reader;
        m_stream.error = MZ_OK;
        m_zip = mz_zip_create();
        RETURN_IF_NULL_ALLOC(m_zip);
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, mz_zip_open(m_zip, &m_stream, MZ_OPEN_MODE_READ) != MZ_OK);
        return S_OK;
    }

    // Opens an entry for reading. S_FALSE when the archive has no such file.
    HRESULT openEntry(const char* name) noexcept
    {
        closeEntry();
        if (mz_zip_locate_entry(m_zip, name, 0) != MZ_OK)
        {
            return S_FALSE;
        }
        mz_zip_file* info = nullptr;
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, mz_zip_entry_get_info(m_zip, &info) != MZ_OK || info == nullptr);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, info->uncompressed_size < 0 || info->compressed_size < 0);
        // Zip bomb guard 1: declared size.
        RETURN_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE, info->uncompressed_size > kMaxEntryBytes);
        // Zip bomb guard 3: the entries read are PNG files (or a short text), already deflate-compressed;
        // zip compression cannot shrink them much. A large entry with a huge ratio is a bomb.
        RETURN_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE,
                     info->uncompressed_size > kRatioCheckBytes &&
                         info->uncompressed_size / std::max<int64_t>(info->compressed_size, 1) > kMaxRatio);
        RETURN_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, info->compression_method != MZ_COMPRESS_METHOD_STORE &&
                                                            info->compression_method != MZ_COMPRESS_METHOD_DEFLATE);
        RETURN_HR_IF(WINCODEC_ERR_UNSUPPORTEDOPERATION, (info->flag & MZ_ZIP_FLAG_ENCRYPTED) != 0);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, mz_zip_entry_read_open(m_zip, 0, nullptr) != MZ_OK);
        m_entryOpen = true;
        m_entrySize = info->uncompressed_size;
        m_entryRead = 0;
        return S_OK;
    }

    void closeEntry() noexcept
    {
        if (m_entryOpen)
        {
            mz_zip_entry_close(m_zip);
            m_entryOpen = false;
        }
    }

    // Reads exactly out.size() bytes of the open entry; false at its end or on error.
    // Zip bomb guard 2: never more than the declared size, whatever the deflate stream holds.
    bool read(std::span<std::byte> out) noexcept
    {
        if (!m_entryOpen || static_cast<uint64_t>(m_entrySize - m_entryRead) < out.size())
        {
            return false;
        }
        size_t done = 0;
        while (done < out.size())
        {
            const auto chunk = static_cast<int32_t>(std::min<size_t>(out.size() - done, 1u << 20));
            const int32_t got = mz_zip_entry_read(m_zip, out.data() + done, chunk);
            if (got <= 0)
            {
                return false;
            }
            done += static_cast<size_t>(got);
        }
        m_entryRead += static_cast<int64_t>(done);
        return true;
    }

    [[nodiscard]] int64_t entrySize() const noexcept
    {
        return m_entrySize;
    }

  private:
    ReaderStream m_stream{};
    void* m_zip = nullptr;
    bool m_entryOpen = false;
    int64_t m_entrySize = 0;
    int64_t m_entryRead = 0;
};

// ---------------------------------------------------------------------------------------------
// PNG entry decoding with libspng.
// ---------------------------------------------------------------------------------------------

int spngRead(spng_ctx*, void* user, void* dest, size_t length)
{
    auto* zip = static_cast<ZipArchive*>(user);
    return zip->read(std::span(static_cast<std::byte*>(dest), length)) ? 0 : SPNG_IO_EOF;
}

using unique_spng = wil::unique_any<spng_ctx*, decltype(&spng_ctx_free), spng_ctx_free>;

struct PngHeader
{
    uint32_t width = 0;
    uint32_t height = 0;
    bool sixteen = false;
    bool alpha = false;
    double dpiX = 96.0;
    double dpiY = 96.0;
    std::vector<std::byte> icc;
};

HRESULT spngError(int error) noexcept
{
    switch (error)
    {
    case 0:
        return S_OK;
    case SPNG_EMEM:
        return E_OUTOFMEMORY;
    case SPNG_EUSER_WIDTH:
    case SPNG_EUSER_HEIGHT:
    case SPNG_ECHUNK_LIMITS:
    case SPNG_EOVERFLOW:
        return WINCODEC_ERR_IMAGESIZEOUTOFRANGE;
    default:
        return WINCODEC_ERR_BADIMAGE;
    }
}

// Creates a decoder reading the open entry of `zip`, with the size limits.
HRESULT newPngDecoder(ZipArchive& zip, unique_spng& ctx) noexcept
{
    ctx.reset(spng_ctx_new(0));
    RETURN_IF_NULL_ALLOC(ctx.get());
    RETURN_IF_FAILED(spngError(spng_set_image_limits(ctx.get(), kMaxPngSide, kMaxPngSide)));
    RETURN_IF_FAILED(spngError(spng_set_chunk_limits(ctx.get(), kMaxChunkBytes, kMaxChunkCacheBytes)));
    RETURN_IF_FAILED(spngError(spng_set_png_stream(ctx.get(), spngRead, &zip)));
    return S_OK;
}

// Reads the PNG header and the chunks before the image data (iCCP, tRNS, pHYs).
HRESULT readPngHeader(spng_ctx* ctx, PngHeader& header) noexcept
try
{
    spng_ihdr ihdr{};
    RETURN_IF_FAILED(spngError(spng_get_ihdr(ctx, &ihdr)));
    header.width = ihdr.width;
    header.height = ihdr.height;
    header.sixteen = ihdr.bit_depth == 16;
    spng_trns trns{};
    header.alpha = ihdr.color_type == SPNG_COLOR_TYPE_GRAYSCALE_ALPHA ||
                   ihdr.color_type == SPNG_COLOR_TYPE_TRUECOLOR_ALPHA || spng_get_trns(ctx, &trns) == 0;
    spng_phys phys{};
    if (spng_get_phys(ctx, &phys) == 0 && phys.unit_specifier == 1 && phys.ppu_x > 0 && phys.ppu_y > 0)
    {
        header.dpiX = phys.ppu_x * 0.0254;
        header.dpiY = phys.ppu_y * 0.0254;
    }
    spng_iccp iccp{};
    if (spng_get_iccp(ctx, &iccp) == 0 && iccp.profile != nullptr && iccp.profile_len >= 128 &&
        iccp.profile_len <= kMaxIccBytes)
    {
        const auto* p = reinterpret_cast<const std::byte*>(iccp.profile);
        header.icc.assign(p, p + iccp.profile_len);
    }
    return S_OK;
}
CATCH_RETURN()

// Decodes the whole PNG to RGBA8 (then BGRA8) or RGBA16 into `out`, already allocated to the PNG size.
HRESULT decodePng(spng_ctx* ctx, ImageBuffer& out) noexcept
{
    const int format = out.format == PixelFormat::Rgba16 ? SPNG_FMT_RGBA16 : SPNG_FMT_RGBA8;
    size_t size = 0;
    RETURN_IF_FAILED(spngError(spng_decoded_image_size(ctx, format, &size)));
    // The buffer is unpadded (stride = width * bytes per pixel): decode in place.
    RETURN_HR_IF(E_UNEXPECTED, size != out.pixels.size());
    RETURN_IF_FAILED(spngError(spng_decode_image(ctx, out.pixels.data(), size, format, SPNG_DECODE_TRNS)));
    if (out.format == PixelFormat::Bgra8)
    {
        for (size_t i = 0; i + 3 < out.pixels.size(); i += 4)
        {
            std::swap(out.pixels[i], out.pixels[i + 2]);
        }
    }
    return S_OK;
}

struct ZipImageKind
{
    std::string_view mimetype;
    const char* merged;
    const char* thumbnail;
};

constexpr ZipImageKind kOra{"image/openraster", "mergedimage.png", "Thumbnails/thumbnail.png"};
constexpr ZipImageKind kKra{"application/x-krita", "mergedimage.png", "preview.png"};

class ZipImageBackend final : public Backend
{
  public:
    explicit ZipImageBackend(const ZipImageKind& kind) noexcept : m_kind(kind)
    {
    }

    HRESULT open(StreamReader& stream) noexcept override
    try
    {
        ZipArchive zip;
        RETURN_IF_FAILED(zip.open(stream));
        RETURN_IF_FAILED(checkMimetype(zip));

        // Without the merged image the layers would have to be composited (stack.xml / maindoc.xml):
        // not implemented.
        const HRESULT found = zip.openEntry(m_kind.merged);
        RETURN_IF_FAILED(found);
        RETURN_HR_IF(E_NOTIMPL, found == S_FALSE);

        unique_spng ctx;
        RETURN_IF_FAILED(newPngDecoder(zip, ctx));
        PngHeader header;
        RETURN_IF_FAILED(readPngHeader(ctx.get(), header));

        m_info = ImageInfo{};
        m_info.width = header.width;
        m_info.height = header.height;
        m_info.nativeFormat = header.sixteen ? PixelFormat::Rgba16 : PixelFormat::Bgra8;
        m_info.hasAlpha = header.alpha;
        m_info.dpiX = header.dpiX;
        m_info.dpiY = header.dpiY;
        m_icc = std::move(header.icc);

        uint32_t stride = 0;
        size_t bytes = 0;
        RETURN_IF_FAILED(checkedImageSize(m_info.width, m_info.height, m_info.nativeFormat, kDefaultMaxPixels,
                                          stride, bytes));
        return S_OK;
    }
    CATCH_RETURN()

    const ImageInfo& info() const noexcept override
    {
        return m_info;
    }

    HRESULT decodeFrame(StreamReader& stream, uint32_t index, ImageBuffer& out) noexcept override
    try
    {
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index != 0);
        ZipArchive zip;
        RETURN_IF_FAILED(zip.open(stream));
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, zip.openEntry(m_kind.merged) != S_OK);
        unique_spng ctx;
        RETURN_IF_FAILED(newPngDecoder(zip, ctx));
        PngHeader header;
        RETURN_IF_FAILED(readPngHeader(ctx.get(), header));
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, header.width != m_info.width || header.height != m_info.height);
        RETURN_IF_FAILED(out.allocate(m_info.width, m_info.height, m_info.nativeFormat));
        return decodePng(ctx.get(), out);
    }
    CATCH_RETURN()

    HRESULT colorProfile(std::vector<std::byte>& icc) noexcept override
    try
    {
        icc = m_icc;
        return icc.empty() ? S_FALSE : S_OK;
    }
    CATCH_RETURN()

    // The thumbnail is only a preview: never used in place of a missing merged image.
    HRESULT embeddedImage(StreamReader& stream, EmbeddedImage kind, ImageBuffer& out) noexcept override
    try
    {
        // One small embedded image: the thumbnail; no separate preview.
        RETURN_HR_IF_EXPECTED(WINCODEC_ERR_CODECNOTHUMBNAIL, kind != EmbeddedImage::Thumbnail);
        ZipArchive zip;
        RETURN_IF_FAILED(zip.open(stream));
        const HRESULT found = zip.openEntry(m_kind.thumbnail);
        RETURN_IF_FAILED(found);
        RETURN_HR_IF(WINCODEC_ERR_CODECNOTHUMBNAIL, found == S_FALSE);
        unique_spng ctx;
        RETURN_IF_FAILED(newPngDecoder(zip, ctx));
        PngHeader header;
        RETURN_IF_FAILED(readPngHeader(ctx.get(), header));
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, header.width > kMaxThumbnailSide || header.height > kMaxThumbnailSide);
        RETURN_IF_FAILED(out.allocate(header.width, header.height, PixelFormat::Bgra8));
        return decodePng(ctx.get(), out);
    }
    CATCH_RETURN()

  private:
    // The "mimetype" entry must hold the media type of the format (trailing white space tolerated).
    HRESULT checkMimetype(ZipArchive& zip) const noexcept
    {
        const HRESULT found = zip.openEntry("mimetype");
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, found != S_OK);
        const int64_t size = zip.entrySize();
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, size <= 0 || size > static_cast<int64_t>(kMaxMimetypeBytes));
        std::array<std::byte, kMaxMimetypeBytes> buffer{};
        const auto content = std::span(buffer).first(static_cast<size_t>(size));
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, !zip.read(content));
        zip.closeEntry();
        std::string_view text(reinterpret_cast<const char*>(content.data()), content.size());
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' '))
        {
            text.remove_suffix(1);
        }
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, text != m_kind.mimetype);
        return S_OK;
    }

    const ZipImageKind& m_kind;
    ImageInfo m_info;
    std::vector<std::byte> m_icc;
};

} // namespace

std::unique_ptr<Backend> createOraBackend()
{
    return std::make_unique<ZipImageBackend>(kOra);
}

std::unique_ptr<Backend> createKraBackend()
{
    return std::make_unique<ZipImageBackend>(kKra);
}

} // namespace wickit::layers

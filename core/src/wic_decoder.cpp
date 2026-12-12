#include "wickit/core/wic_decoder.h"

#include <shlwapi.h>
#include <wincodec.h>
#include <wincodecsdk.h>

#include <algorithm>
#include <limits>
#include <span>
#include <vector>

#include <wil/com.h>
#include <wil/resource.h>
#include <wil/result.h>
#include <wrl/ftm.h>
#include <wrl/implements.h>

#include "wickit/core/com_module.h"
#include "wickit/core/embedded.h"
#include "wickit/core/exif.h"
#include "wickit/core/resize.h"

namespace wickit
{

namespace
{

using Microsoft::WRL::ChainInterfaces;
using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::FtmBase;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;

// Restores the position of a stream on scope exit (QueryCapability contract, docs/WINDOWS_REFERENCE.md).
class StreamPositionGuard
{
  public:
    StreamPositionGuard(IStream* stream, ULARGE_INTEGER position) noexcept : m_stream(stream), m_position(position)
    {
    }
    ~StreamPositionGuard()
    {
        LARGE_INTEGER pos{};
        pos.QuadPart = static_cast<LONGLONG>(m_position.QuadPart);
        m_stream->Seek(pos, STREAM_SEEK_SET, nullptr);
    }
    StreamPositionGuard(const StreamPositionGuard&) = delete;
    StreamPositionGuard& operator=(const StreamPositionGuard&) = delete;

  private:
    IStream* m_stream;
    ULARGE_INTEGER m_position;
};

class WicDecoder;

// IEnumUnknown over a fixed list (IWICMetadataBlockReader::GetEnumerator).
class UnknownEnumerator final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IEnumUnknown, FtmBase>
{
  public:
    explicit UnknownEnumerator(std::vector<ComPtr<IUnknown>> items, size_t position = 0) noexcept
        : m_items(std::move(items)), m_position(position)
    {
    }
    IFACEMETHODIMP Next(ULONG count, IUnknown** out, ULONG* fetched) noexcept override
    {
        RETURN_HR_IF_NULL(E_POINTER, out);
        RETURN_HR_IF(E_INVALIDARG, count != 1 && fetched == nullptr);
        ULONG n = 0;
        while (n < count && m_position < m_items.size())
        {
            m_items[m_position++].CopyTo(&out[n++]);
        }
        if (fetched != nullptr)
        {
            *fetched = n;
        }
        return n == count ? S_OK : S_FALSE;
    }
    IFACEMETHODIMP Skip(ULONG count) noexcept override
    {
        const size_t left = m_items.size() - m_position;
        m_position += std::min<size_t>(count, left);
        return count <= left ? S_OK : S_FALSE;
    }
    IFACEMETHODIMP Reset() noexcept override
    {
        m_position = 0;
        return S_OK;
    }
    IFACEMETHODIMP Clone(IEnumUnknown** out) noexcept override
    try
    {
        RETURN_HR_IF_NULL(E_POINTER, out);
        *out = nullptr;
        auto copy = Microsoft::WRL::Make<UnknownEnumerator>(m_items, m_position);
        RETURN_IF_NULL_ALLOC(copy);
        *out = copy.Detach();
        return S_OK;
    }
    CATCH_RETURN()

  private:
    std::vector<ComPtr<IUnknown>> m_items;
    size_t m_position;
    com::ModuleReference m_module;
};

class WicFrame final
    : public RuntimeClass<RuntimeClassFlags<ClassicCom>, ChainInterfaces<IWICBitmapFrameDecode, IWICBitmapSource>,
                          IWICBitmapSourceTransform, IWICMetadataBlockReader, FtmBase>
{
  public:
    WicFrame(ComPtr<WicDecoder> decoder, uint32_t index) noexcept : m_decoder(std::move(decoder)), m_index(index)
    {
    }

    // IWICBitmapSource
    IFACEMETHODIMP GetSize(UINT* width, UINT* height) noexcept override;
    IFACEMETHODIMP GetPixelFormat(WICPixelFormatGUID* format) noexcept override;
    IFACEMETHODIMP GetResolution(double* dpiX, double* dpiY) noexcept override;
    IFACEMETHODIMP CopyPalette(IWICPalette*) noexcept override
    {
        return WINCODEC_ERR_PALETTEUNAVAILABLE;
    }
    IFACEMETHODIMP CopyPixels(const WICRect* rect, UINT stride, UINT bufferSize, BYTE* buffer) noexcept override;

    // IWICBitmapFrameDecode
    IFACEMETHODIMP GetMetadataQueryReader(IWICMetadataQueryReader** reader) noexcept override;
    IFACEMETHODIMP GetColorContexts(UINT count, IWICColorContext** contexts, UINT* actual) noexcept override;
    IFACEMETHODIMP GetThumbnail(IWICBitmapSource** thumbnail) noexcept override;

    // IWICBitmapSourceTransform (CLAUDE.md §6.1): any size up to the full one (native reduced
    // decoding of the backend, then an area filter), every rotation/flip, the native pixel format.
    IFACEMETHODIMP CopyPixels(const WICRect* rect, UINT width, UINT height, WICPixelFormatGUID* format,
                              WICBitmapTransformOptions transform, UINT stride, UINT bufferSize,
                              BYTE* buffer) noexcept override;
    IFACEMETHODIMP GetClosestSize(UINT* width, UINT* height) noexcept override;
    IFACEMETHODIMP GetClosestPixelFormat(WICPixelFormatGUID* format) noexcept override;
    IFACEMETHODIMP DoesSupportTransform(WICBitmapTransformOptions transform, BOOL* supported) noexcept override;

    // IWICMetadataBlockReader (CLAUDE.md §6.1, §8): one TIFF-like IFD block (EXIF, GPS, XMP as tag 700).
    IFACEMETHODIMP GetContainerFormat(GUID* format) noexcept override;
    IFACEMETHODIMP GetCount(UINT* count) noexcept override;
    IFACEMETHODIMP GetReaderByIndex(UINT index, IWICMetadataReader** reader) noexcept override;
    IFACEMETHODIMP GetEnumerator(IEnumUnknown** enumerator) noexcept override;

  private:
    ComPtr<WicDecoder> m_decoder;
    uint32_t m_index;
    com::ModuleReference m_module;
};

class WicDecoder final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IWICBitmapDecoder, FtmBase>
{
  public:
    explicit WicDecoder(const DecoderDescription& description) noexcept : m_description(description)
    {
    }

    // IWICBitmapDecoder
    IFACEMETHODIMP QueryCapability(IStream* stream, DWORD* capability) noexcept override
    try
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, stream);
        RETURN_HR_IF_NULL(E_INVALIDARG, capability);
        *capability = 0;

        ULARGE_INTEGER start{};
        RETURN_IF_FAILED(stream->Seek(LARGE_INTEGER{}, STREAM_SEEK_CUR, &start));
        const StreamPositionGuard restore(stream, start);

        StreamReader reader;
        RETURN_IF_FAILED(reader.init(stream));
        auto backend = m_description.createBackend();
        RETURN_IF_NULL_ALLOC(backend);
        if (SUCCEEDED(backend->open(reader)))
        {
            *capability = WICBitmapDecoderCapabilityCanDecodeAllImages;
        }
        return S_OK;
    }
    CATCH_RETURN()

    IFACEMETHODIMP Initialize(IStream* stream, WICDecodeOptions) noexcept override
    try
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, stream);
        auto lock = m_lock.lock_exclusive();
        RETURN_HR_IF(WINCODEC_ERR_WRONGSTATE, m_backend != nullptr);

        StreamReader reader;
        RETURN_IF_FAILED(reader.init(stream));
        auto backend = m_description.createBackend();
        RETURN_IF_NULL_ALLOC(backend);
        RETURN_IF_FAILED(backend->open(reader));

        const ImageInfo& info = backend->info();
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, info.width == 0 || info.height == 0 || info.frameCount == 0);
        m_frames.resize(info.frameCount);
        m_reader = std::move(reader);
        m_backend = std::move(backend);
        return S_OK;
    }
    CATCH_RETURN()

    IFACEMETHODIMP GetContainerFormat(GUID* format) noexcept override
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, format);
        *format = *m_description.container;
        return S_OK;
    }

    IFACEMETHODIMP GetDecoderInfo(IWICBitmapDecoderInfo** info) noexcept override
    try
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, info);
        *info = nullptr;
        // Only available once the decoder is registered: WIC reads the information from the registry.
        wil::com_ptr_nothrow<IWICImagingFactory> factory;
        RETURN_IF_FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                          IID_PPV_ARGS(&factory)));
        wil::com_ptr_nothrow<IWICComponentInfo> component;
        RETURN_IF_FAILED(factory->CreateComponentInfo(*m_description.clsid, &component));
        return component->QueryInterface(IID_PPV_ARGS(info));
    }
    CATCH_RETURN()

    IFACEMETHODIMP CopyPalette(IWICPalette*) noexcept override
    {
        return WINCODEC_ERR_PALETTEUNAVAILABLE;
    }

    IFACEMETHODIMP GetMetadataQueryReader(IWICMetadataQueryReader** reader) noexcept override
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, reader);
        *reader = nullptr;
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }

    IFACEMETHODIMP GetPreview(IWICBitmapSource** preview) noexcept override
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, preview);
        const HRESULT hr = embeddedImage(Backend::EmbeddedImage::Preview, preview);
        // No embedded image: keep the answer of decoders without preview support.
        return hr == WINCODEC_ERR_CODECNOTHUMBNAIL ? WINCODEC_ERR_UNSUPPORTEDOPERATION : hr;
    }

    IFACEMETHODIMP GetColorContexts(UINT, IWICColorContext**, UINT* actual) noexcept override
    {
        // Color profiles are per frame (IWICBitmapFrameDecode::GetColorContexts).
        RETURN_HR_IF_NULL(E_INVALIDARG, actual);
        *actual = 0;
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }

    IFACEMETHODIMP GetThumbnail(IWICBitmapSource** thumbnail) noexcept override
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, thumbnail);
        return embeddedImage(Backend::EmbeddedImage::Thumbnail, thumbnail);
    }

    IFACEMETHODIMP GetFrameCount(UINT* count) noexcept override
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, count);
        auto lock = m_lock.lock_shared();
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, !m_backend);
        *count = m_backend->info().frameCount;
        return S_OK;
    }

    IFACEMETHODIMP GetFrame(UINT index, IWICBitmapFrameDecode** frame) noexcept override
    try
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, frame);
        *frame = nullptr;
        {
            auto lock = m_lock.lock_shared();
            RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, !m_backend);
            RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index >= m_backend->info().frameCount);
        }
        auto result = Microsoft::WRL::Make<WicFrame>(ComPtr<WicDecoder>(this), index);
        RETURN_IF_NULL_ALLOC(result);
        *frame = result.Detach();
        return S_OK;
    }
    CATCH_RETURN()

    // Used by WicFrame.
    HRESULT frameInfo(ImageInfo& info) noexcept
    {
        auto lock = m_lock.lock_shared();
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, !m_backend);
        info = m_backend->info();
        return S_OK;
    }

    HRESULT copyPixels(uint32_t index, const WICRect* rect, UINT stride, UINT bufferSize, BYTE* buffer) noexcept
    try
    {
        auto lock = m_lock.lock_exclusive();
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, !m_backend);
        RETURN_HR_IF(E_INVALIDARG, index >= m_frames.size());
        RETURN_HR_IF_NULL(E_INVALIDARG, buffer);

        const ImageBuffer* cached = nullptr;
        RETURN_IF_FAILED(fullFrame(index, cached));

        Rect area{0, 0, cached->width, cached->height};
        if (rect != nullptr)
        {
            RETURN_HR_IF(E_INVALIDARG, rect->X < 0 || rect->Y < 0 || rect->Width <= 0 || rect->Height <= 0);
            area = Rect{static_cast<uint32_t>(rect->X), static_cast<uint32_t>(rect->Y),
                        static_cast<uint32_t>(rect->Width), static_cast<uint32_t>(rect->Height)};
        }
        return cached->copyTo(area, stride, std::span(reinterpret_cast<std::byte*>(buffer), bufferSize));
    }
    CATCH_RETURN()

    // Embedded thumbnail or preview (CLAUDE.md §7.2), as an IWICBitmap (pixels copied by WIC).
    HRESULT embeddedImage(Backend::EmbeddedImage kind, IWICBitmapSource** result) noexcept
    try
    {
        *result = nullptr;
        ImageBuffer image;
        {
            auto lock = m_lock.lock_exclusive();
            RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, !m_backend);
            const ImageBuffer* cached = nullptr;
            RETURN_IF_FAILED(embeddedLocked(kind, cached));
            image = *cached;
        }
        wil::com_ptr_nothrow<IWICImagingFactory> factory;
        RETURN_IF_FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                          IID_PPV_ARGS(&factory)));
        wil::com_ptr_nothrow<IWICBitmap> bitmap;
        RETURN_IF_FAILED(factory->CreateBitmapFromMemory(image.width, image.height, toWicGuid(image.format),
                                                         image.stride, static_cast<UINT>(image.pixels.size()),
                                                         reinterpret_cast<BYTE*>(image.pixels.data()), &bitmap));
        *result = bitmap.detach();
        return S_OK;
    }
    CATCH_RETURN()

    HRESULT colorProfile(std::vector<std::byte>& icc) noexcept
    {
        auto lock = m_lock.lock_exclusive();
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, !m_backend);
        return m_backend->colorProfile(icc);
    }

    [[nodiscard]] const GUID& container() const noexcept
    {
        return *m_description.container;
    }

    // IWICBitmapSourceTransform::CopyPixels: frame `index` scaled to width x height (at most the
    // full size), then cropped to `rect` (scaled coordinates), then flipped/rotated.
    HRESULT transformedPixels(uint32_t index, const WICRect* rect, UINT width, UINT height, const GUID& format,
                              WICBitmapTransformOptions transform, UINT stride, UINT bufferSize, BYTE* buffer) noexcept
    try
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, buffer);
        RETURN_HR_IF(E_INVALIDARG, !isSupportedTransform(transform));
        auto lock = m_lock.lock_exclusive();
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, !m_backend);
        RETURN_HR_IF(E_INVALIDARG, index >= m_frames.size());
        const ImageInfo& info = m_backend->info();
        RETURN_HR_IF(WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT, !IsEqualGUID(format, toWicGuid(info.nativeFormat)));
        RETURN_HR_IF(E_INVALIDARG, width == 0 || height == 0 || width > info.width || height > info.height);

        const ImageBuffer* source = nullptr;
        if (width == info.width && height == info.height)
        {
            RETURN_IF_FAILED(fullFrame(index, source));
        }
        else
        {
            RETURN_IF_FAILED(scaledFrame(index, width, height, source));
        }

        Rect area{0, 0, width, height};
        if (rect != nullptr)
        {
            RETURN_HR_IF(E_INVALIDARG, rect->X < 0 || rect->Y < 0 || rect->Width <= 0 || rect->Height <= 0);
            area = Rect{static_cast<uint32_t>(rect->X), static_cast<uint32_t>(rect->Y),
                        static_cast<uint32_t>(rect->Width), static_cast<uint32_t>(rect->Height)};
        }
        const std::span dst(reinterpret_cast<std::byte*>(buffer), bufferSize);
        if (transform == WICBitmapTransformRotate0)
        {
            return source->copyTo(area, stride, dst);
        }
        ImageBuffer transformed;
        RETURN_IF_FAILED(cropAndTransform(*source, area, transform, transformed));
        return transformed.copyTo(Rect{0, 0, transformed.width, transformed.height}, stride, dst);
    }
    CATCH_RETURN()

    // The single metadata block of the image (rebuilt TIFF), computed once. Empty: none.
    HRESULT metadataBlock(std::vector<std::byte>& block) noexcept
    try
    {
        auto lock = m_lock.lock_exclusive();
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, !m_backend);
        ensureMetadata();
        block = m_metadata;
        return S_OK;
    }
    CATCH_RETURN()

    // Metadata reader of the block (WIC's native IFD reader), created once and shared by the frames.
    HRESULT metadataReader(IWICMetadataReader** reader) noexcept
    try
    {
        *reader = nullptr;
        std::vector<std::byte> block;
        RETURN_IF_FAILED(metadataBlock(block));
        RETURN_HR_IF(E_INVALIDARG, block.empty() || block.size() > std::numeric_limits<UINT>::max());
        auto lock = m_lock.lock_exclusive();
        if (!m_metadataReader)
        {
            wil::com_ptr_nothrow<IWICComponentFactory> factory;
            RETURN_IF_FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                              IID_PPV_ARGS(&factory)));
            // SHCreateMemStream copies the bytes: the reader may read them lazily.
            wil::com_ptr_nothrow<IStream> stream;
            stream.attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(block.data()), static_cast<UINT>(block.size())));
            RETURN_IF_NULL_ALLOC(stream);
            // The IFD reader starts at the IFD; offsets are relative to the stream start (TIFF header),
            // byte order from the persist options (exif::rebuild writes little-endian).
            LARGE_INTEGER ifd{};
            ifd.QuadPart = 8;
            RETURN_IF_FAILED(stream->Seek(ifd, STREAM_SEEK_SET, nullptr));
            RETURN_IF_FAILED(factory->CreateMetadataReader(GUID_MetadataFormatIfd, nullptr,
                                                           static_cast<DWORD>(WICPersistOptionLittleEndian) |
                                                               static_cast<DWORD>(WICMetadataCreationFailUnknown),
                                                           stream.get(), &m_metadataReader));
        }
        return m_metadataReader.copy_to(reader);
    }
    CATCH_RETURN()

  private:
    // Reads the metadata of the backend once (lock held): the rebuilt block, the orientation and the
    // EXIF thumbnail (IFD1) used when the backend has no embedded image of its own.
    void ensureMetadata()
    {
        if (m_metadataDone)
        {
            return;
        }
        m_metadataDone = true;
        Backend::Metadata raw;
        if (FAILED(m_backend->metadata(m_reader, raw)))
        {
            return;
        }
        m_orientationApplied = raw.orientationApplied;
        std::span<const std::byte> tiff;
        if (const auto at = exif::tiffHeaderOffset(raw.exif))
        {
            tiff = std::span<const std::byte>(raw.exif).subspan(*at);
            (void)exif::summarize(tiff, m_exifSummary);
        }
        if (raw.orientationApplied)
        {
            exif::resetXmpOrientation(raw.xmp);
        }
        exif::RebuildOptions options;
        options.resetOrientation = raw.orientationApplied;
        options.xmp = raw.xmp;
        options.iptc = raw.iptc;
        if (FAILED(exif::rebuild(tiff, options, m_metadata)) && !tiff.empty() && (!raw.xmp.empty() || !raw.iptc.empty()))
        {
            (void)exif::rebuild({}, options, m_metadata); // broken EXIF: keep the XMP
        }
    }

    // Embedded image of the backend, else (thumbnail only) the JPEG thumbnail of the EXIF IFD1,
    // turned like the main image and validated: never larger than the main image, size taken from
    // the decoded pixels only. minWidth x minHeight: size hint for JPEG decoding (lock held).
    HRESULT decodeEmbedded(Backend::EmbeddedImage kind, uint32_t minWidth, uint32_t minHeight, ImageBuffer& image)
    {
        m_backend->setEmbeddedMinSize(minWidth, minHeight);
        HRESULT hr = m_backend->embeddedImage(m_reader, kind, image);
        m_backend->setEmbeddedMinSize(0, 0);
        if (hr == WINCODEC_ERR_CODECNOTHUMBNAIL && kind == Backend::EmbeddedImage::Thumbnail)
        {
            ensureMetadata();
            if (!m_exifSummary.thumbnailJpeg.empty())
            {
                // The orientation of the hint is the one of the turned image: swap for quarter turns.
                const bool turned = m_orientationApplied && m_exifSummary.orientation >= 5;
                hr = decodeJpegWithWindows(m_exifSummary.thumbnailJpeg, kMaxEmbeddedSide, image,
                                           turned ? minHeight : minWidth, turned ? minWidth : minHeight);
                if (SUCCEEDED(hr) && m_orientationApplied)
                {
                    hr = applyExifOrientation(image, m_exifSummary.orientation);
                }
                hr = SUCCEEDED(hr) ? S_OK : WINCODEC_ERR_CODECNOTHUMBNAIL;
            }
        }
        RETURN_IF_FAILED_EXPECTED(hr);
        uint32_t stride = 0;
        size_t bytes = 0;
        const bool valid = SUCCEEDED(checkedImageSize(image.width, image.height, image.format, kDefaultMaxPixels, stride,
                                                      bytes)) &&
                           image.stride >= stride &&
                           image.pixels.size() >= static_cast<size_t>(image.stride) * image.height &&
                           image.pixels.size() <= std::numeric_limits<UINT>::max() && image.width <= kMaxEmbeddedSide &&
                           image.height <= kMaxEmbeddedSide;
        return valid ? S_OK : WINCODEC_ERR_CODECNOTHUMBNAIL;
    }

    // Whole embedded image (GetThumbnail / GetPreview), decoded once (lock held).
    HRESULT embeddedLocked(Backend::EmbeddedImage kind, const ImageBuffer*& result)
    {
        auto& slot = m_embedded[kind == Backend::EmbeddedImage::Thumbnail ? 0 : 1];
        if (!slot.done)
        {
            slot.done = true;
            ImageBuffer image;
            slot.hr = decodeEmbedded(kind, 0, 0, image);
            if (SUCCEEDED(slot.hr))
            {
                slot.image = std::move(image);
            }
        }
        RETURN_IF_FAILED_EXPECTED(slot.hr);
        result = &slot.image;
        return S_OK;
    }

    // Embedded image usable in place of a reduced decode of frame 0 at width x height: at least that
    // large, same aspect ratio as the main image, converted to the native pixel format (lock held).
    // The thumbnail is tried before the preview (decoded at the smallest size that fits).
    bool embeddedForSize(uint32_t width, uint32_t height, ImageBuffer& out)
    {
        const ImageInfo& info = m_backend->info();
        for (const auto kind : {Backend::EmbeddedImage::Thumbnail, Backend::EmbeddedImage::Preview})
        {
            auto& slot = m_embedded[kind == Backend::EmbeddedImage::Thumbnail ? 0 : 1];
            if (slot.done && FAILED(slot.hr))
            {
                continue; // known to be absent
            }
            ImageBuffer image;
            const HRESULT hr = decodeEmbedded(kind, width, height, image);
            if (FAILED(hr))
            {
                if (!slot.done)
                {
                    slot.done = true; // absent or unusable: do not look again (GetThumbnail answers the same)
                    slot.hr = hr;
                }
                continue;
            }
            if (image.width < width || image.height < height || image.width > info.width || image.height > info.height ||
                !sameAspectRatio(image.width, image.height, info.width, info.height))
            {
                continue;
            }
            if (image.format == info.nativeFormat)
            {
                out = std::move(image);
                return true;
            }
            if (image.format == PixelFormat::Bgra8 && SUCCEEDED(convertFromBgra8(image, info.nativeFormat, out)))
            {
                return true;
            }
        }
        return false;
    }

    // Full frame, decoded once (lock held).
    HRESULT fullFrame(uint32_t index, const ImageBuffer*& result)
    {
        auto& cached = m_frames[index];
        if (!cached)
        {
            auto decoded = std::make_unique<ImageBuffer>();
            RETURN_IF_FAILED(m_backend->decodeFrame(m_reader, index, *decoded));
            const ImageInfo& info = m_backend->info();
            RETURN_HR_IF(E_UNEXPECTED, decoded->width != info.width || decoded->height != info.height ||
                                           decoded->format != info.nativeFormat);
            cached = std::move(decoded);
        }
        result = cached.get();
        return S_OK;
    }

    // Frame scaled to width x height (lock held): native reduced decoding when the backend has
    // one, else the full frame; the last result is kept for the next tiles of the same request.
    HRESULT scaledFrame(uint32_t index, uint32_t width, uint32_t height, const ImageBuffer*& result)
    {
        if (m_scaled && m_scaledIndex == index && m_scaled->width == width && m_scaled->height == height)
        {
            result = m_scaled.get();
            return S_OK;
        }
        m_scaled.reset();
        const ImageInfo& info = m_backend->info();
        const ImageBuffer* source = nullptr;
        ImageBuffer reduced;
        if (!m_frames[index] && index == 0 && embeddedForSize(width, height, reduced))
        {
            source = &reduced; // CLAUDE.md §7.2: the embedded image is large enough, no decoding
        }
        else if (!m_frames[index])
        {
            const HRESULT hr = m_backend->decodeReduced(m_reader, index, width, height, reduced);
            if (SUCCEEDED(hr))
            {
                RETURN_HR_IF(E_UNEXPECTED, reduced.width < width || reduced.height < height ||
                                               reduced.width > info.width || reduced.height > info.height ||
                                               reduced.format != info.nativeFormat || reduced.pixels.empty());
                source = &reduced;
            }
            else if (hr != E_NOTIMPL)
            {
                return hr;
            }
        }
        if (source == nullptr)
        {
            RETURN_IF_FAILED(fullFrame(index, source));
        }
        auto scaled = std::make_unique<ImageBuffer>();
        RETURN_IF_FAILED(downscale(*source, width, height, *scaled));
        m_scaled = std::move(scaled);
        m_scaledIndex = index;
        result = m_scaled.get();
        return S_OK;
    }

    const DecoderDescription& m_description;
    wil::srwlock m_lock;
    StreamReader m_reader;
    std::unique_ptr<Backend> m_backend;
    std::vector<std::unique_ptr<ImageBuffer>> m_frames;
    std::unique_ptr<ImageBuffer> m_scaled;
    uint32_t m_scaledIndex = 0;
    bool m_metadataDone = false;
    bool m_orientationApplied = false;
    exif::Summary m_exifSummary;
    std::vector<std::byte> m_metadata;
    struct EmbeddedSlot
    {
        bool done = false;
        HRESULT hr = WINCODEC_ERR_CODECNOTHUMBNAIL;
        ImageBuffer image;
    };
    EmbeddedSlot m_embedded[2]; // thumbnail, preview
    wil::com_ptr_nothrow<IWICMetadataReader> m_metadataReader;
    com::ModuleReference m_module;
};

IFACEMETHODIMP WicFrame::GetSize(UINT* width, UINT* height) noexcept
{
    RETURN_HR_IF(E_INVALIDARG, width == nullptr || height == nullptr);
    ImageInfo info;
    RETURN_IF_FAILED(m_decoder->frameInfo(info));
    *width = info.width;
    *height = info.height;
    return S_OK;
}

IFACEMETHODIMP WicFrame::GetPixelFormat(WICPixelFormatGUID* format) noexcept
{
    RETURN_HR_IF_NULL(E_INVALIDARG, format);
    ImageInfo info;
    RETURN_IF_FAILED(m_decoder->frameInfo(info));
    *format = toWicGuid(info.nativeFormat);
    return S_OK;
}

IFACEMETHODIMP WicFrame::GetResolution(double* dpiX, double* dpiY) noexcept
{
    RETURN_HR_IF(E_INVALIDARG, dpiX == nullptr || dpiY == nullptr);
    ImageInfo info;
    RETURN_IF_FAILED(m_decoder->frameInfo(info));
    *dpiX = info.dpiX;
    *dpiY = info.dpiY;
    return S_OK;
}

IFACEMETHODIMP WicFrame::CopyPixels(const WICRect* rect, UINT stride, UINT bufferSize, BYTE* buffer) noexcept
{
    return m_decoder->copyPixels(m_index, rect, stride, bufferSize, buffer);
}

IFACEMETHODIMP WicFrame::GetThumbnail(IWICBitmapSource** thumbnail) noexcept
{
    RETURN_HR_IF_NULL(E_INVALIDARG, thumbnail);
    *thumbnail = nullptr;
    // Embedded thumbnails describe the main image: only the first frame has one.
    if (m_index != 0)
    {
        return WINCODEC_ERR_CODECNOTHUMBNAIL;
    }
    return m_decoder->embeddedImage(Backend::EmbeddedImage::Thumbnail, thumbnail);
}

IFACEMETHODIMP WicFrame::GetColorContexts(UINT count, IWICColorContext** contexts, UINT* actual) noexcept
try
{
    RETURN_HR_IF_NULL(E_INVALIDARG, actual);
    *actual = 0;
    std::vector<std::byte> icc;
    RETURN_IF_FAILED(m_decoder->colorProfile(icc));
    if (icc.empty())
    {
        return S_OK;
    }
    *actual = 1;
    if (count == 0 || contexts == nullptr)
    {
        return S_OK;
    }
    RETURN_HR_IF_NULL(E_INVALIDARG, contexts[0]);
    RETURN_HR_IF(E_INVALIDARG, icc.size() > std::numeric_limits<UINT>::max());
    return contexts[0]->InitializeFromMemory(reinterpret_cast<const BYTE*>(icc.data()), static_cast<UINT>(icc.size()));
}
CATCH_RETURN()

IFACEMETHODIMP WicFrame::CopyPixels(const WICRect* rect, UINT width, UINT height, WICPixelFormatGUID* format,
                                    WICBitmapTransformOptions transform, UINT stride, UINT bufferSize,
                                    BYTE* buffer) noexcept
{
    RETURN_HR_IF_NULL(E_INVALIDARG, format);
    return m_decoder->transformedPixels(m_index, rect, width, height, *format, transform, stride, bufferSize, buffer);
}

IFACEMETHODIMP WicFrame::GetClosestSize(UINT* width, UINT* height) noexcept
{
    RETURN_HR_IF(E_INVALIDARG, width == nullptr || height == nullptr);
    ImageInfo info;
    RETURN_IF_FAILED(m_decoder->frameInfo(info));
    // Any smaller size is produced (native reduction + area filter); no upscaling: a larger
    // request gets the original size (WIC "Implementing IWICBitmapSourceTransform").
    if (*width == 0 || *height == 0 || *width > info.width || *height > info.height)
    {
        *width = info.width;
        *height = info.height;
    }
    return S_OK;
}

IFACEMETHODIMP WicFrame::GetClosestPixelFormat(WICPixelFormatGUID* format) noexcept
{
    RETURN_HR_IF_NULL(E_INVALIDARG, format);
    ImageInfo info;
    RETURN_IF_FAILED(m_decoder->frameInfo(info));
    *format = toWicGuid(info.nativeFormat); // no lossless conversion offered: the native format
    return S_OK;
}

IFACEMETHODIMP WicFrame::DoesSupportTransform(WICBitmapTransformOptions transform, BOOL* supported) noexcept
{
    RETURN_HR_IF_NULL(E_INVALIDARG, supported);
    *supported = isSupportedTransform(transform) ? TRUE : FALSE;
    return S_OK;
}

IFACEMETHODIMP WicFrame::GetMetadataQueryReader(IWICMetadataQueryReader** reader) noexcept
try
{
    RETURN_HR_IF_NULL(E_INVALIDARG, reader);
    *reader = nullptr;
    UINT count = 0;
    RETURN_IF_FAILED(GetCount(&count));
    if (count == 0)
    {
        return WINCODEC_ERR_UNSUPPORTEDOPERATION; // no metadata in the file (or not read by the backend)
    }
    wil::com_ptr_nothrow<IWICComponentFactory> factory;
    RETURN_IF_FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    return factory->CreateQueryReaderFromBlockReader(this, reader);
}
CATCH_RETURN()

IFACEMETHODIMP WicFrame::GetContainerFormat(GUID* format) noexcept
{
    RETURN_HR_IF_NULL(E_INVALIDARG, format);
    *format = m_decoder->container();
    return S_OK;
}

IFACEMETHODIMP WicFrame::GetCount(UINT* count) noexcept
try
{
    RETURN_HR_IF_NULL(E_INVALIDARG, count);
    *count = 0;
    std::vector<std::byte> block;
    RETURN_IF_FAILED(m_decoder->metadataBlock(block));
    *count = block.empty() ? 0 : 1;
    return S_OK;
}
CATCH_RETURN()

IFACEMETHODIMP WicFrame::GetReaderByIndex(UINT index, IWICMetadataReader** reader) noexcept
{
    RETURN_HR_IF_NULL(E_INVALIDARG, reader);
    *reader = nullptr;
    UINT count = 0;
    RETURN_IF_FAILED(GetCount(&count));
    RETURN_HR_IF(WINCODEC_ERR_VALUEOUTOFRANGE, index >= count);
    return m_decoder->metadataReader(reader);
}

IFACEMETHODIMP WicFrame::GetEnumerator(IEnumUnknown** enumerator) noexcept
try
{
    RETURN_HR_IF_NULL(E_INVALIDARG, enumerator);
    *enumerator = nullptr;
    UINT count = 0;
    RETURN_IF_FAILED(GetCount(&count));
    std::vector<ComPtr<IUnknown>> items;
    for (UINT i = 0; i < count; ++i)
    {
        ComPtr<IWICMetadataReader> reader;
        RETURN_IF_FAILED(GetReaderByIndex(i, &reader));
        items.emplace_back(std::move(reader));
    }
    auto result = Microsoft::WRL::Make<UnknownEnumerator>(std::move(items));
    RETURN_IF_NULL_ALLOC(result);
    *enumerator = result.Detach();
    return S_OK;
}
CATCH_RETURN()

} // namespace

HRESULT createWicDecoder(const DecoderDescription& description, REFIID riid, void** object) noexcept
try
{
    RETURN_HR_IF_NULL(E_POINTER, object);
    *object = nullptr;
    auto decoder = Microsoft::WRL::Make<WicDecoder>(description);
    RETURN_IF_NULL_ALLOC(decoder);
    return decoder.CopyTo(riid, object);
}
CATCH_RETURN()

} // namespace wickit

#include "omni/core/wic_decoder.h"

#include <wincodec.h>

#include <limits>
#include <span>
#include <vector>

#include <wil/com.h>
#include <wil/resource.h>
#include <wil/result.h>
#include <wrl/ftm.h>
#include <wrl/implements.h>

#include "omni/core/com_module.h"

namespace omni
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

class WicFrame final
    : public RuntimeClass<RuntimeClassFlags<ClassicCom>, ChainInterfaces<IWICBitmapFrameDecode, IWICBitmapSource>,
                          FtmBase>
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
    IFACEMETHODIMP GetMetadataQueryReader(IWICMetadataQueryReader** reader) noexcept override
    {
        RETURN_HR_IF_NULL(E_INVALIDARG, reader);
        *reader = nullptr;
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }
    IFACEMETHODIMP GetColorContexts(UINT count, IWICColorContext** contexts, UINT* actual) noexcept override;
    IFACEMETHODIMP GetThumbnail(IWICBitmapSource** thumbnail) noexcept override;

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

    // Embedded thumbnail or preview of the backend, as an IWICBitmap (pixels copied by WIC).
    HRESULT embeddedImage(Backend::EmbeddedImage kind, IWICBitmapSource** result) noexcept
    try
    {
        *result = nullptr;
        ImageBuffer image;
        {
            auto lock = m_lock.lock_exclusive();
            RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, !m_backend);
            const HRESULT hr = m_backend->embeddedImage(m_reader, kind, image);
            if (FAILED(hr))
            {
                return hr;
            }
        }
        RETURN_HR_IF(E_UNEXPECTED, image.width == 0 || image.height == 0 ||
                                       image.pixels.size() > std::numeric_limits<UINT>::max() ||
                                       image.pixels.size() < static_cast<size_t>(image.stride) * image.height);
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

  private:
    const DecoderDescription& m_description;
    wil::srwlock m_lock;
    StreamReader m_reader;
    std::unique_ptr<Backend> m_backend;
    std::vector<std::unique_ptr<ImageBuffer>> m_frames;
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

} // namespace omni

#include "vector/wic_image.h"

#include <shlwapi.h>

#include <wil/com.h>
#include <wil/result_macros.h>

namespace wickit::vector
{

namespace
{

HRESULT openFrame(std::span<const std::byte> data, const GUID& container,
                  wil::com_ptr_nothrow<IWICBitmapFrameDecode>& frame, UINT& width, UINT& height) noexcept
{
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, data.empty() || data.size() > kMaxPreviewBytes);
    wil::com_ptr_nothrow<IWICImagingFactory> factory;
    RETURN_IF_FAILED(
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    wil::com_ptr_nothrow<IStream> stream;
    stream.attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(data.data()), static_cast<UINT>(data.size())));
    RETURN_IF_NULL_ALLOC(stream);
    wil::com_ptr_nothrow<IWICBitmapDecoder> decoder;
    RETURN_IF_FAILED(factory->CreateDecoder(container, nullptr, &decoder));
    RETURN_IF_FAILED(decoder->Initialize(stream.get(), WICDecodeMetadataCacheOnDemand));
    RETURN_IF_FAILED(decoder->GetFrame(0, &frame));
    RETURN_IF_FAILED(frame->GetSize(&width, &height));
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE,
                 width == 0 || height == 0 || width > kMaxPreviewSide || height > kMaxPreviewSide);
    return S_OK;
}

} // namespace

HRESULT decodeWithWindows(std::span<const std::byte> data, const GUID& container, ImageBuffer& out) noexcept
try
{
    wil::com_ptr_nothrow<IWICBitmapFrameDecode> frame;
    UINT width = 0;
    UINT height = 0;
    RETURN_IF_FAILED(openFrame(data, container, frame, width, height));
    wil::com_ptr_nothrow<IWICBitmapSource> converted;
    RETURN_IF_FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.get(), &converted));
    RETURN_IF_FAILED(out.allocate(width, height, PixelFormat::Bgra8));
    const HRESULT hr = converted->CopyPixels(nullptr, out.stride, static_cast<UINT>(out.pixels.size()),
                                             reinterpret_cast<BYTE*>(out.pixels.data()));
    if (FAILED(hr))
    {
        out = {};
    }
    return hr;
}
CATCH_RETURN()

HRESULT sizeWithWindows(std::span<const std::byte> data, const GUID& container, uint32_t& width,
                        uint32_t& height) noexcept
try
{
    wil::com_ptr_nothrow<IWICBitmapFrameDecode> frame;
    UINT w = 0;
    UINT h = 0;
    RETURN_IF_FAILED(openFrame(data, container, frame, w, h));
    width = w;
    height = h;
    return S_OK;
}
CATCH_RETURN()

} // namespace wickit::vector

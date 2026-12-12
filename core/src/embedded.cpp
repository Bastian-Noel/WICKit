#include "wickit/core/embedded.h"

#include <shlwapi.h>
#include <wincodec.h>

#include <algorithm>
#include <limits>

#include <wil/com.h>
#include <wil/result.h>

#include "wickit/core/resize.h"

namespace wickit
{

HRESULT decodeJpegWithWindows(std::span<const std::byte> jpeg, uint32_t maxSide, ImageBuffer& out, uint32_t minWidth,
                              uint32_t minHeight) noexcept
try
{
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, jpeg.size() < 4 || jpeg.size() > kMaxEmbeddedBytes);
    // SOI marker: anything else is not handed to the JPEG decoder.
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, jpeg[0] != std::byte{0xFF} || jpeg[1] != std::byte{0xD8});
    wil::com_ptr_nothrow<IWICImagingFactory> factory;
    RETURN_IF_FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    // SHCreateMemStream copies the bytes: the decoder may read them after the caller's buffer is gone.
    wil::com_ptr_nothrow<IStream> stream;
    stream.attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(jpeg.data()), static_cast<UINT>(jpeg.size())));
    RETURN_IF_NULL_ALLOC(stream);
    wil::com_ptr_nothrow<IWICBitmapDecoder> decoder;
    RETURN_IF_FAILED(factory->CreateDecoder(GUID_ContainerFormatJpeg, &GUID_VendorMicrosoft, &decoder));
    RETURN_IF_FAILED(decoder->Initialize(stream.get(), WICDecodeMetadataCacheOnDemand));
    wil::com_ptr_nothrow<IWICBitmapFrameDecode> frame;
    RETURN_IF_FAILED(decoder->GetFrame(0, &frame));
    UINT width = 0;
    UINT height = 0;
    RETURN_IF_FAILED(frame->GetSize(&width, &height));
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, width == 0 || height == 0 || width > maxSide || height > maxSide);
    // Largest DCT reduction (1/8, 1/4, 1/2) that keeps the size asked for: WIC's scaler hands the
    // scale to the JPEG decoder (IWICBitmapSourceTransform) instead of decoding everything.
    wil::com_ptr_nothrow<IWICBitmapSource> source = frame;
    if (minWidth > 0 && minHeight > 0)
    {
        for (const UINT d : {8u, 4u, 2u})
        {
            const UINT w = (width + d - 1) / d;
            const UINT h = (height + d - 1) / d;
            if (w >= minWidth && h >= minHeight)
            {
                wil::com_ptr_nothrow<IWICBitmapScaler> scaler;
                RETURN_IF_FAILED(factory->CreateBitmapScaler(&scaler));
                RETURN_IF_FAILED(scaler->Initialize(frame.get(), w, h, WICBitmapInterpolationModeFant));
                source = scaler;
                width = w;
                height = h;
                break;
            }
        }
    }
    wil::com_ptr_nothrow<IWICBitmapSource> converted;
    RETURN_IF_FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, source.get(), &converted));
    ImageBuffer image;
    RETURN_IF_FAILED(image.allocate(width, height, PixelFormat::Bgra8));
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, image.pixels.size() > std::numeric_limits<UINT>::max());
    RETURN_IF_FAILED(converted->CopyPixels(nullptr, image.stride, static_cast<UINT>(image.pixels.size()),
                                           reinterpret_cast<BYTE*>(image.pixels.data())));
    out = std::move(image);
    return S_OK;
}
CATCH_RETURN()

HRESULT applyExifOrientation(ImageBuffer& image, uint32_t orientation) noexcept
try
{
    // cropAndTransform flips the source first, then rotates clockwise.
    static constexpr uint32_t kTransforms[9] = {
        WICBitmapTransformRotate0,
        WICBitmapTransformRotate0,                                        // 1: as stored
        WICBitmapTransformFlipHorizontal,                                 // 2: mirrored
        WICBitmapTransformRotate180,                                      // 3
        WICBitmapTransformFlipVertical,                                   // 4
        WICBitmapTransformFlipHorizontal | WICBitmapTransformRotate270,   // 5: transpose
        WICBitmapTransformRotate90,                                       // 6
        WICBitmapTransformFlipHorizontal | WICBitmapTransformRotate90,    // 7: transverse
        WICBitmapTransformRotate270,                                      // 8
    };
    if (orientation < 2 || orientation > 8)
    {
        return S_OK;
    }
    ImageBuffer turned;
    RETURN_IF_FAILED(cropAndTransform(image, Rect{0, 0, image.width, image.height},
                                      static_cast<WICBitmapTransformOptions>(kTransforms[orientation]), turned));
    image = std::move(turned);
    return S_OK;
}
CATCH_RETURN()

bool sameAspectRatio(uint32_t width, uint32_t height, uint32_t mainWidth, uint32_t mainHeight) noexcept
{
    if (width == 0 || height == 0 || mainWidth == 0 || mainHeight == 0)
    {
        return false;
    }
    // |height - width * mainHeight / mainWidth| <= 1, or the same on the other side.
    const int64_t cross = static_cast<int64_t>(height) * mainWidth - static_cast<int64_t>(width) * mainHeight;
    const int64_t tolerance = std::max(mainWidth, mainHeight);
    return (cross < 0 ? -cross : cross) <= tolerance;
}

} // namespace wickit

#include "wickit/core/image.h"

#include <cstring>
#include <limits>

#include <wil/result.h>

namespace wickit
{

const GUID& toWicGuid(PixelFormat format) noexcept
{
    switch (format)
    {
    case PixelFormat::Rgba16:
        return GUID_WICPixelFormat64bppRGBA;
    case PixelFormat::RgbaHalf:
        return GUID_WICPixelFormat64bppRGBAHalf;
    case PixelFormat::RgbaFloat:
        return GUID_WICPixelFormat128bppRGBAFloat;
    case PixelFormat::Bgra8:
    default:
        return GUID_WICPixelFormat32bppBGRA;
    }
}

bool fromWicGuid(const GUID& guid, PixelFormat& format) noexcept
{
    for (const auto f : {PixelFormat::Bgra8, PixelFormat::Rgba16, PixelFormat::RgbaHalf, PixelFormat::RgbaFloat})
    {
        if (IsEqualGUID(guid, toWicGuid(f)))
        {
            format = f;
            return true;
        }
    }
    return false;
}

uint32_t bytesPerPixel(PixelFormat format) noexcept
{
    switch (format)
    {
    case PixelFormat::Rgba16:
    case PixelFormat::RgbaHalf:
        return 8;
    case PixelFormat::RgbaFloat:
        return 16;
    case PixelFormat::Bgra8:
    default:
        return 4;
    }
}

HRESULT checkedImageSize(uint32_t width, uint32_t height, PixelFormat format, uint64_t maxPixels, uint32_t& stride,
                         size_t& bufferSize) noexcept
{
    stride = 0;
    bufferSize = 0;
    RETURN_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE, width == 0 || height == 0);

    const uint64_t pixels = static_cast<uint64_t>(width) * height; // cannot overflow: 32 x 32 bits
    RETURN_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE, pixels > maxPixels);

    const uint64_t rowBytes = static_cast<uint64_t>(width) * bytesPerPixel(format);
    RETURN_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE, rowBytes > std::numeric_limits<uint32_t>::max());

    // rowBytes <= 2^32 and height < 2^32: check the product against size_t explicitly.
    RETURN_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE, rowBytes != 0 && height > std::numeric_limits<size_t>::max() / rowBytes);

    stride = static_cast<uint32_t>(rowBytes);
    bufferSize = static_cast<size_t>(rowBytes * height);
    return S_OK;
}

HRESULT ImageBuffer::allocate(uint32_t w, uint32_t h, PixelFormat f, uint64_t maxPixels) noexcept
try
{
    uint32_t newStride = 0;
    size_t size = 0;
    RETURN_IF_FAILED(checkedImageSize(w, h, f, maxPixels, newStride, size));
    pixels.assign(size, std::byte{0});
    width = w;
    height = h;
    stride = newStride;
    format = f;
    return S_OK;
}
CATCH_RETURN()

HRESULT ImageBuffer::copyTo(const Rect& rect, uint32_t dstStride, std::span<std::byte> dst) const noexcept
{
    RETURN_HR_IF(E_UNEXPECTED, pixels.empty());
    RETURN_HR_IF(E_INVALIDARG, rect.width == 0 || rect.height == 0);
    RETURN_HR_IF(E_INVALIDARG, rect.x > width || rect.width > width - rect.x);
    RETURN_HR_IF(E_INVALIDARG, rect.y > height || rect.height > height - rect.y);

    const size_t bpp = bytesPerPixel(format);
    const size_t rowBytes = static_cast<size_t>(rect.width) * bpp;
    RETURN_HR_IF(E_INVALIDARG, dstStride < rowBytes);
    // Last row only needs rowBytes, not a full stride (WIC CopyPixels contract).
    const uint64_t needed = static_cast<uint64_t>(dstStride) * (rect.height - 1) + rowBytes;
    RETURN_HR_IF(WINCODEC_ERR_INSUFFICIENTBUFFER, dst.size() < needed);

    for (uint32_t row = 0; row < rect.height; ++row)
    {
        const size_t src = static_cast<size_t>(rect.y + row) * stride + static_cast<size_t>(rect.x) * bpp;
        std::memcpy(dst.data() + static_cast<size_t>(row) * dstStride, pixels.data() + src, rowBytes);
    }
    return S_OK;
}

} // namespace wickit

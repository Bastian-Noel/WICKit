// Image types shared by every backend (CLAUDE.md §6.1, §7.1, §13).
#pragma once

#include <windows.h>
#include <wincodec.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace wickit
{

// Output pixel formats offered to WIC (CLAUDE.md §6.1).
enum class PixelFormat : uint8_t
{
    Bgra8,     // GUID_WICPixelFormat32bppBGRA  (default)
    Rgba16,    // GUID_WICPixelFormat64bppRGBA  (10 to 16 bits per channel)
    RgbaHalf,  // GUID_WICPixelFormat64bppRGBAHalf
    RgbaFloat, // GUID_WICPixelFormat128bppRGBAFloat (HDR)
};

[[nodiscard]] const GUID& toWicGuid(PixelFormat format) noexcept;
[[nodiscard]] bool fromWicGuid(const GUID& guid, PixelFormat& format) noexcept;
[[nodiscard]] uint32_t bytesPerPixel(PixelFormat format) noexcept;

// Default limit on decoded image size (CLAUDE.md §7.1): 100 megapixels.
inline constexpr uint64_t kDefaultMaxPixels = 100'000'000;

// Computes stride and buffer size for width x height pixels without overflow.
// Fails with WINCODEC_ERR_IMAGESIZEOUTOFRANGE for empty images, images above
// maxPixels, or sizes that do not fit in size_t / a 32-bit WIC stride.
[[nodiscard]] HRESULT checkedImageSize(uint32_t width, uint32_t height, PixelFormat format, uint64_t maxPixels,
                                       uint32_t& stride, size_t& bufferSize) noexcept;

struct ImageInfo
{
    uint32_t width = 0;
    uint32_t height = 0;
    PixelFormat nativeFormat = PixelFormat::Bgra8;
    bool hasAlpha = false;
    uint32_t frameCount = 1;
    bool animated = false;
    double dpiX = 96.0;
    double dpiY = 96.0;
};

struct Rect
{
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

// Decoded pixels, top-down, rows of `stride` bytes.
struct ImageBuffer
{
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t stride = 0;
    PixelFormat format = PixelFormat::Bgra8;
    std::vector<std::byte> pixels;

    // Allocates a zeroed buffer after checking the size against maxPixels.
    [[nodiscard]] HRESULT allocate(uint32_t w, uint32_t h, PixelFormat f,
                                   uint64_t maxPixels = kDefaultMaxPixels) noexcept;

    // Copies `rect` into a caller buffer with the WIC CopyPixels contract
    // (rect inside the image, stride and size large enough).
    [[nodiscard]] HRESULT copyTo(const Rect& rect, uint32_t dstStride, std::span<std::byte> dst) const noexcept;
};

} // namespace wickit

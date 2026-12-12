// Helpers for images embedded in a file besides the main frame (CLAUDE.md §7.2, "miniature
// embarquée"): decoding of JPEG thumbnails, orientation, checks before an embedded image is used
// in place of a reduced decode of the main frame.
#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <span>

#include "wickit/core/image.h"

namespace wickit
{

// Largest side accepted for an embedded image (RAW previews reach the sensor size).
inline constexpr uint32_t kMaxEmbeddedSide = 16'384;
// Largest compressed embedded image read in memory.
inline constexpr size_t kMaxEmbeddedBytes = 64u << 20;

// Decodes a JPEG held in memory with the JPEG decoder of Windows (Microsoft vendor) to 32bppBGRA.
// The size is the one of the decoded frame, never the one announced by the container; images with a
// side above maxSide or more than kDefaultMaxPixels pixels are refused (WINCODEC_ERR_BADIMAGE).
// minWidth x minHeight (0: none): the JPEG may be decoded smaller (DCT scaling 1/2, 1/4, 1/8 through
// WIC's scaler) as long as the result stays at least that large in both dimensions.
[[nodiscard]] HRESULT decodeJpegWithWindows(std::span<const std::byte> jpeg, uint32_t maxSide, ImageBuffer& out,
                                            uint32_t minWidth = 0, uint32_t minHeight = 0) noexcept;

// Applies an EXIF orientation (1 to 8, TIFF tag 274) to `image`: the result is what a viewer
// displays. Values outside 2..8 leave the image unchanged.
[[nodiscard]] HRESULT applyExifOrientation(ImageBuffer& image, uint32_t orientation) noexcept;

// True when an embedded image of `width` x `height` has the aspect ratio of the main image
// (`mainWidth` x `mainHeight`), within one pixel of the embedded image. Thumbnails with black
// bars (160x120 for a 3:2 photo) or of another orientation are refused.
[[nodiscard]] bool sameAspectRatio(uint32_t width, uint32_t height, uint32_t mainWidth, uint32_t mainHeight) noexcept;

} // namespace wickit

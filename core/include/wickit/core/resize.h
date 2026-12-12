// Scaling and orientation of decoded images (CLAUDE.md §13 "Resize"), used by the generic
// IWICBitmapSourceTransform of WicFrame.
#pragma once

#include <wincodec.h>

#include "wickit/core/image.h"

namespace wickit
{

// Scales `src` to width x height (at most src's size in each dimension) with an area filter:
// every output pixel is the exact average of the source area it covers. Color channels are
// weighted by alpha so that transparent pixels do not bleed. Same pixel format as src.
// Values are averaged as stored (sRGB-encoded for Bgra8 / Rgba16, linear for half / float).
[[nodiscard]] HRESULT downscale(const ImageBuffer& src, uint32_t width, uint32_t height, ImageBuffer& out) noexcept;

// Copies `rect` of `src`, then applies `transform` (WICBitmapTransformOptions: a rotation
// combined with at most one flip), as IWICBitmapSourceTransform::CopyPixels describes it:
// crop first, flip/rotate last (flip of the source, then rotation, like IWICBitmapFlipRotator). The result is rect.height x rect.width for 90/270 degrees.
[[nodiscard]] HRESULT cropAndTransform(const ImageBuffer& src, const Rect& rect, WICBitmapTransformOptions transform,
                                       ImageBuffer& out) noexcept;

// Converts a 32bppBGRA image (sRGB) to `format`: Rgba16 keeps the sRGB encoding (x 257); half and
// float are linear (scRGB), like the HDR backends' output. Bgra8 is a copy.
[[nodiscard]] HRESULT convertFromBgra8(const ImageBuffer& src, PixelFormat format, ImageBuffer& out) noexcept;

// True for the transforms cropAndTransform accepts.
[[nodiscard]] bool isSupportedTransform(WICBitmapTransformOptions transform) noexcept;

} // namespace wickit

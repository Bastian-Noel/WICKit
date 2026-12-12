// Backends of the img_pro module.
#pragma once

#include <cstdint>
#include <memory>

#include "wickit/core/backend.h"

namespace wickit::pro
{

// Radiance HDR (RGBE / XYZE, flat, old and new RLE, 8 orientations): own parser.
// Output: 128bpp RGBA float, linear (scRGB), stored values (EXPOSURE is not divided out).
std::unique_ptr<Backend> createHdrBackend();

// OpenEXR (first part, scanline or tiled; RGB, RGBA, Y, YA, luminance/chroma): OpenEXR 3.x.
// Output: 64bpp RGBA half when every channel used is half, 128bpp RGBA float otherwise.
std::unique_ptr<Backend> createExrBackend();

// JPEG 2000, JP2 family container (.jp2/.jpf/.jpx) and raw codestream (.j2k/.j2c/.jpc/.jhc): OpenJPEG.
// Output: 32bpp BGRA up to 8 bits per component, 64bpp RGBA above.
std::unique_ptr<Backend> createJp2Backend();
std::unique_ptr<Backend> createJ2kBackend();

// Same with a resolution reduction factor (each level halves the size): fast thumbnails
// (CLAUDE.md §7.2); used by the tests until IWICBitmapSourceTransform exists in core.
std::unique_ptr<Backend> createJpeg2000Backend(bool container, uint32_t reduce);

// DPX (SMPTE 268M): own parser, both byte orders, 8/10/12/16-bit, RGB/RGBA/ABGR/luma.
// Output: 32bpp BGRA for 8-bit, 64bpp RGBA above; code values as stored (no log -> linear).
std::unique_ptr<Backend> createDpxBackend();

} // namespace wickit::pro

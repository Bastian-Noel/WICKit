// Backends of the img_layers module: composite image only, no layer editing (CLAUDE.md §1).
#pragma once

#include <memory>

#include "omni/core/backend.h"

namespace omni::layers
{

// Adobe Photoshop PSD and PSB: merged image data (raw or PackBits), bitmap, grayscale, indexed and RGB,
// 8/16/32 bits, merged transparency, ICC profile, resolution, embedded JPEG/raw thumbnail.
std::unique_ptr<Backend> createPsdBackend();

// OpenRaster (.ora): mergedimage.png, Thumbnails/thumbnail.png as embedded thumbnail.
std::unique_ptr<Backend> createOraBackend();

// Krita (.kra): mergedimage.png, preview.png as embedded thumbnail.
std::unique_ptr<Backend> createKraBackend();

} // namespace omni::layers

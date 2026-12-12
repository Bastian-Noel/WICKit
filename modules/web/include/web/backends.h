// Backends of the img_web module.
#pragma once

#include <memory>

#include "wickit/core/backend.h"

namespace wickit::web
{

// WebP (libwebp): lossy, lossless, alpha, animation (frames composited on the canvas), ICC.
std::unique_ptr<Backend> createWebpBackend();

// JPEG XL (libjxl): 8/16-bit and float, alpha, animation (coalesced frames), ICC, orientation.
std::unique_ptr<Backend> createJxlBackend();

// FLIF (libflif_dec): 8/16-bit, gray, palette, alpha, animation, interlaced or not.
std::unique_ptr<Backend> createFlifBackend();

} // namespace wickit::web

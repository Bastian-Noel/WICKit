// Backends of the img_legacy module.
#pragma once

#include <memory>

#include "wickit/core/backend.h"

namespace wickit::legacy
{

// PBM, PGM, PPM (P1-P6, ASCII and binary) and PAM (P7), 1 to 16 bits per sample.
std::unique_ptr<Backend> createPnmBackend();

// Truevision TGA: color-mapped, true-color and grayscale, uncompressed or RLE.
std::unique_ptr<Backend> createTgaBackend();

// ZSoft PCX: 1/2/4/8-bit palettes, 24 and 32-bit planes, uncompressed or RLE.
std::unique_ptr<Backend> createPcxBackend();

// X PixMap version 3.
std::unique_ptr<Backend> createXpmBackend();

} // namespace wickit::legacy

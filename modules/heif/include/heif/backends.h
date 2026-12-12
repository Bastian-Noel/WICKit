// img_heif backends.
#pragma once

#include <memory>

#include "wickit/core/backend.h"

namespace wickit::heif
{

// HEIF family through libheif (heif.dll, loaded next to the module): AVIF via the dav1d plugin,
// HEIC/HEIF via the FFmpeg plugin when present.
std::unique_ptr<Backend> createHeifBackend();

// BPG: own container parser, HEVC through the libheif HEVC decoder plugin (heif-ffmpegdec.dll);
// open() fails with WINCODEC_ERR_COMPONENTNOTFOUND when no such plugin is installed.
std::unique_ptr<Backend> createBpgBackend();

} // namespace wickit::heif

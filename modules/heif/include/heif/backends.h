// img_heif backends.
#pragma once

#include <memory>

#include "omni/core/backend.h"

namespace omni::heif
{

// HEIF family through libheif (heif.dll, loaded next to the module): AVIF via the dav1d plugin,
// HEIC/HEIF via the FFmpeg plugin when present.
std::unique_ptr<Backend> createHeifBackend();

} // namespace omni::heif

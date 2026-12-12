// Embedded previews (TIFF of DOS EPS, JPEG of XMP thumbnails) decoded with the decoders of Windows.
#pragma once

#include <windows.h>
#include <wincodec.h>

#include <cstddef>
#include <span>

#include "wickit/core/image.h"

namespace wickit::vector
{

inline constexpr size_t kMaxPreviewBytes = 32u * 1024 * 1024;
inline constexpr uint32_t kMaxPreviewSide = 8192;

// Decodes frame 0 of `data` with the WIC decoder of `container` (GUID_ContainerFormatTiff,
// GUID_ContainerFormatJpeg) to 32bppBGRA. Fails for empty, larger than kMaxPreviewBytes or images
// with a side above kMaxPreviewSide.
[[nodiscard]] HRESULT decodeWithWindows(std::span<const std::byte> data, const GUID& container,
                                        ImageBuffer& out) noexcept;

// Size of frame 0 only (header read by the WIC decoder, no pixels decoded); same checks as
// decodeWithWindows.
[[nodiscard]] HRESULT sizeWithWindows(std::span<const std::byte> data, const GUID& container, uint32_t& width,
                                      uint32_t& height) noexcept;

} // namespace wickit::vector

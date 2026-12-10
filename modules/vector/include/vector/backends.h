// Backends of the img_vector module.
#pragma once

#include <cstddef>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include "omni/core/backend.h"

namespace omni::vector
{

// SVG and SVGZ (resvg C API, zlib for SVGZ). External files and URLs are never read.
std::unique_ptr<Backend> createSvgBackend();

// Helpers exposed for the unit tests and the fuzzer.
namespace detail
{

// True when the first element of the XML document is <svg> (any namespace prefix), after an
// optional UTF-8 BOM, XML declaration, processing instructions, comments and DOCTYPE.
// `text` may be a prefix of the document: false when the root element is not reached.
[[nodiscard]] bool rootIsSvg(std::string_view text) noexcept;

// False when elements are nested deeper than `limit` (comments, CDATA, processing instructions,
// DOCTYPE and quoted attribute values are skipped; malformed input is left to the parser).
[[nodiscard]] bool nestingWithin(std::string_view text, uint32_t limit) noexcept;

// Inflates a gzip stream (first member). Fails with WINCODEC_ERR_IMAGESIZEOUTOFRANGE when the
// output exceeds maxOut, unless `prefixOnly`: then stops at maxOut bytes (or at the end of a
// truncated input) and succeeds with what was inflated.
[[nodiscard]] HRESULT gunzip(std::span<const std::byte> in, size_t maxOut, bool prefixOnly,
                             std::vector<std::byte>& out) noexcept;

// Output size for an SVG of w x h user units: same size when the long side is at most
// maxLongSide, otherwise scaled down to fit (aspect kept, at least 1 pixel per side).
// Fails for non-finite or non-positive sizes.
[[nodiscard]] HRESULT outputSize(float w, float h, uint32_t maxLongSide, uint32_t& width, uint32_t& height) noexcept;

} // namespace detail

} // namespace omni::vector

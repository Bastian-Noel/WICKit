// Backends of the img_vector module.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include "wickit/core/backend.h"

namespace wickit::vector
{

// SVG and SVGZ (resvg C API, zlib for SVGZ). External files and URLs are never read.
std::unique_ptr<Backend> createSvgBackend();

// EPS (plain or with a DOS binary header): rendered by Ghostscript in vector_worker.exe; embedded
// TIFF, XMP or EPSI preview as thumbnail. Without Ghostscript, the preview at its own size.
std::unique_ptr<Backend> createEpsBackend();

// Adobe Illustrator: PDF-compatible files rendered by PDFium (pdfium.dll, delay-loaded), XMP
// thumbnail; PostScript AI (Illustrator 8 and earlier) rendered like EPS.
std::unique_ptr<Backend> createAiBackend();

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

// ------------------------------------------------------------------ EPS / AI parsing (ps_parse.cpp)

// DOS EPS binary header (Adobe TN 5002, "Encapsulated PostScript File Format Specification" 3.0,
// "Windows Metafile or TIFF"): magic C5D0D3C6, then little-endian offsets and lengths.
inline constexpr size_t kDosEpsHeaderSize = 30;
struct DosEpsHeader
{
    uint32_t psOffset = 0;
    uint32_t psLength = 0;
    uint32_t wmfOffset = 0;
    uint32_t wmfLength = 0; // 0: no WMF preview
    uint32_t tiffOffset = 0;
    uint32_t tiffLength = 0; // 0: no TIFF preview
};
// WINCODEC_ERR_UNKNOWNIMAGEFORMAT when `head` does not start with the magic; WINCODEC_ERR_BADHEADER
// when a section is empty (PostScript), overlaps the header or ends past fileSize (previews with
// such sections are dropped instead: lengths set to 0).
[[nodiscard]] HRESULT parseDosEpsHeader(std::span<const std::byte> head, uint64_t fileSize,
                                        DosEpsHeader& out) noexcept;

struct BoundingBox
{
    double llx = 0, lly = 0, urx = 0, ury = 0;
    [[nodiscard]] double width() const noexcept
    {
        return urx - llx;
    }
    [[nodiscard]] double height() const noexcept
    {
        return ury - lly;
    }
};

// DSC header comments of a PostScript document (Adobe TN 5001).
struct PsHeader
{
    bool eps = false;          // first line "%!PS-Adobe-n.n EPSF-n.n"
    bool illustrator = false;  // %%Creator names Adobe Illustrator
    bool hasBoundingBox = false;
    bool boundingBoxAtEnd = false; // "%%BoundingBox: (atend)": look in the trailer
    BoundingBox box;           // %%HiResBoundingBox when valid, else %%BoundingBox
    // EPSI preview ("%%BeginPreview: width height depth lines"): offset of the line after it.
    bool hasPreview = false;
    uint32_t previewWidth = 0, previewHeight = 0, previewDepth = 0, previewLines = 0;
    size_t previewData = 0;
};
// `text` starts at the PostScript section (a prefix of it is enough). Fails with
// WINCODEC_ERR_UNKNOWNIMAGEFORMAT when it does not start with "%!PS-Adobe-" (an optional ^D first).
[[nodiscard]] HRESULT parsePsHeader(std::string_view text, PsHeader& out) noexcept;

// Last "%%BoundingBox:" / "%%HiResBoundingBox:" with numbers in `trailer` (end of the document).
[[nodiscard]] bool parseTrailerBoundingBox(std::string_view trailer, BoundingBox& box) noexcept;

// Decodes the EPSI preview described by `header` (hex lines after previewData in `text`) into
// opaque gray BGRA (bit 1 = black, as the EPSF specification says).
[[nodiscard]] HRESULT decodeEpsiPreview(std::string_view text, const PsHeader& header, ImageBuffer& out) noexcept;

// First XMP thumbnail (xmpGImg:image / xapGImg:image, element or attribute form) in `text`,
// base64-decoded (whitespace and &#xA; &#10; &#xD; &#13; character references skipped).
// False unless the result is a JPEG (FF D8) of at most maxBytes.
[[nodiscard]] bool findXmpThumbnail(std::string_view text, size_t maxBytes, std::vector<std::byte>& jpeg) noexcept;

// True when `text` (part of a PDF or PostScript file) shows Illustrator as the producer:
// "Adobe Illustrator", "/AIMetaData" or "AIPrivateData".
[[nodiscard]] bool mentionsIllustrator(std::string_view text) noexcept;

// Pixel size for a page of w x h points: 96 pixels per inch (1 pt = 4/3 px), long side capped at
// maxLongSide (aspect kept, at least 1 pixel per side). Fails for non-finite or non-positive sizes.
[[nodiscard]] HRESULT pointsToPixels(double w, double h, uint32_t maxLongSide, uint32_t& width,
                                     uint32_t& height) noexcept;

} // namespace detail

} // namespace wickit::vector

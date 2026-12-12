// PostScript drawings shared by the EPS and AI backends: header parsing, embedded previews, and
// rendering with Ghostscript through vector_worker.exe.
#pragma once

#include <windows.h>

#include <cstdint>
#include <optional>
#include <vector>
#include <string>

#include "wickit/core/backend.h"
#include "vector/backends.h"

namespace wickit::vector
{

inline constexpr uint32_t kPsMaxLongSide = 4096;
inline constexpr size_t kPsSniffBytes = 64 * 1024;
// XMP thumbnails are looked for in this much of the file (Illustrator writes the XMP packet
// near the start).
inline constexpr size_t kXmpScanBytes = 16u * 1024 * 1024;
inline constexpr size_t kMaxXmpJpegBytes = 4u * 1024 * 1024;

class PostScriptDrawing
{
  public:
    enum class Require : uint8_t
    {
        Eps,         // EPSF first line or a DOS EPS header
        Illustrator, // %%Creator: Adobe Illustrator (or Illustrator markers in the header)
    };

    // Reads the headers only (CLAUDE.md §7.1). With Ghostscript (and vector_worker.exe) the drawing
    // is rendered at its bounding box size; without, the embedded preview at its own size is the
    // image (only its size is read here, its pixels in decode()), and a file without preview fails
    // with WINCODEC_ERR_COMPONENTINITIALIZEFAILURE.
    HRESULT open(StreamReader& stream, Require require) noexcept;
    [[nodiscard]] const ImageInfo& info() const noexcept
    {
        return m_info;
    }
    HRESULT decode(StreamReader& stream, ImageBuffer& out) noexcept;
    // TIFF preview (DOS EPS), else EPSI preview, else XMP thumbnail.
    HRESULT embeddedPreview(StreamReader& stream, ImageBuffer& out) noexcept;

  private:
    enum class Preview : uint8_t
    {
        None,
        Tiff, // DOS EPS header
        Epsi, // %%BeginPreview hex lines
        Xmp,  // xmpGImg:image JPEG (m_xmpJpeg)
    };

    HRESULT readPreview(StreamReader& stream, ImageBuffer& out) noexcept;
    // Preview mode: picks the first usable preview and reads its size only.
    HRESULT probePreview(StreamReader& stream) noexcept;
    HRESULT decodePreview(StreamReader& stream, Preview source, ImageBuffer& out) noexcept;

    ImageInfo m_info;
    uint64_t m_psOffset = 0;
    uint64_t m_psLength = 0;
    detail::DosEpsHeader m_dos;
    detail::PsHeader m_header;
    std::string m_headText; // first kPsSniffBytes of the PostScript section
    detail::BoundingBox m_box;
    std::wstring m_ghostscript; // empty: preview mode
    std::wstring m_worker;
    Preview m_preview = Preview::None; // preview mode (no Ghostscript): source of the image
    std::vector<std::byte> m_xmpJpeg;  // Preview::Xmp: the JPEG found by probePreview
};

} // namespace wickit::vector

// Interface implemented by every image format (CLAUDE.md §13, "Backend").
//
// A backend instance decodes one file. The WIC layer (WicDecoder) owns it, serializes
// calls with its lock, and keeps the decoded frames in cache.
#pragma once

#include <windows.h>

#include <cstdint>
#include <memory>
#include <vector>

#include "wickit/core/image.h"
#include "wickit/core/stream_reader.h"

namespace wickit
{

class Backend
{
  public:
    virtual ~Backend() = default;

    // Reads and validates the header only (CLAUDE.md §7.1): no pixel decoding.
    // Fails with WINCODEC_ERR_UNKNOWNIMAGEFORMAT when the stream is not this format,
    // WINCODEC_ERR_BADHEADER when the header is invalid.
    virtual HRESULT open(StreamReader& stream) noexcept = 0;

    // Valid after a successful open().
    [[nodiscard]] virtual const ImageInfo& info() const noexcept = 0;

    // Decodes a whole frame, in info().nativeFormat.
    virtual HRESULT decodeFrame(StreamReader& stream, uint32_t index, ImageBuffer& out) noexcept = 0;

    // Embedded ICC profile. S_FALSE and an empty vector when the file has none.
    virtual HRESULT colorProfile(std::vector<std::byte>& icc) noexcept
    {
        icc.clear();
        return S_FALSE;
    }

    // Image stored in the file besides the main frame (CLAUDE.md §7.2, "miniature embarquée"),
    // already oriented like decodeFrame's output. Thumbnail: the smallest one that still makes
    // a useful thumbnail; Preview: the largest one. WINCODEC_ERR_CODECNOTHUMBNAIL when the
    // file (or the backend) has none.
    enum class EmbeddedImage : uint8_t
    {
        Thumbnail,
        Preview,
    };
    virtual HRESULT embeddedImage(StreamReader& /*stream*/, EmbeddedImage /*kind*/, ImageBuffer& /*out*/) noexcept
    {
        return WINCODEC_ERR_CODECNOTHUMBNAIL;
    }

    // Size the caller needs from the next embeddedImage() call (0 = the whole image): a backend
    // that decodes a JPEG may decode it smaller (DCT scaling), as long as the result is at least
    // this large in both dimensions. Set by the core before each call.
    void setEmbeddedMinSize(uint32_t width, uint32_t height) noexcept
    {
        m_embeddedMinWidth = width;
        m_embeddedMinHeight = height;
    }

    // Native reduced decoding (IWICBitmapSourceTransform, CLAUDE.md §6.1, §7.2): decodes frame
    // `index` at a size the format makes cheap (JPEG 2000 resolution level, WebP scaling, SVG
    // rendering, RAW half size...), at least minWidth x minHeight and at most info()'s size, in
    // info().nativeFormat and with the same orientation as decodeFrame. The core scales the
    // result to the exact size asked by the caller (area filter).
    // E_NOTIMPL (default): no native shortcut, the core scales the full frame.
    virtual HRESULT decodeReduced(StreamReader& /*stream*/, uint32_t /*index*/, uint32_t /*minWidth*/,
                                  uint32_t /*minHeight*/, ImageBuffer& /*out*/) noexcept
    {
        return E_NOTIMPL;
    }

    // Raw metadata blocks of the image (CLAUDE.md §8), exposed through IWICMetadataBlockReader
    // and the WIC query reader of every frame. Both blocks are optional.
    struct Metadata
    {
        // EXIF as a TIFF structure: starts with the "II*\0" / "MM\0*" header, offsets relative to it
        // (backends strip the HEIF 4-byte offset and the JPEG "Exif\0\0" prefix, see exif.h).
        std::vector<std::byte> exif;
        // XMP packet (UTF-8 XML).
        std::vector<std::byte> xmp;
        // IPTC-NAA records (IIM stream), exposed as tag 33723 of the IFD like TIFF files do.
        std::vector<std::byte> iptc;
        // True when decodeFrame already applies the orientation (libheif, libjxl, LibRaw): the core
        // then reports orientation 1 so that viewers do not rotate twice (CLAUDE.md §8).
        bool orientationApplied = false;
    };
    // S_FALSE (default) and empty blocks when the file has none. Called at most once per decoder.
    virtual HRESULT metadata(StreamReader& /*stream*/, Metadata& out) noexcept
    {
        out = {};
        return S_FALSE;
    }

  protected:
    [[nodiscard]] uint32_t embeddedMinWidth() const noexcept
    {
        return m_embeddedMinWidth;
    }
    [[nodiscard]] uint32_t embeddedMinHeight() const noexcept
    {
        return m_embeddedMinHeight;
    }

  private:
    uint32_t m_embeddedMinWidth = 0;
    uint32_t m_embeddedMinHeight = 0;
};

using BackendFactory = std::unique_ptr<Backend> (*)();

// Everything the generic WIC decoder needs to know about one format.
struct DecoderDescription
{
    const CLSID* clsid;
    const GUID* container;
    BackendFactory createBackend;
};

} // namespace wickit

// Interface implemented by every image format (CLAUDE.md §13, "Backend").
//
// A backend instance decodes one file. The WIC layer (WicDecoder) owns it, serializes
// calls with its lock, and keeps the decoded frames in cache.
#pragma once

#include <windows.h>

#include <cstdint>
#include <memory>
#include <vector>

#include "omni/core/image.h"
#include "omni/core/stream_reader.h"

namespace omni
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
};

using BackendFactory = std::unique_ptr<Backend> (*)();

// Everything the generic WIC decoder needs to know about one format.
struct DecoderDescription
{
    const CLSID* clsid;
    const GUID* container;
    BackendFactory createBackend;
};

} // namespace omni

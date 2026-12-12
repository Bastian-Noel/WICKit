// EPS backend and the PostScript drawing logic shared with PostScript AI files.
//
// open() reads at most the DOS EPS header, the first 64 KiB of the PostScript section and, for
// "%%BoundingBox: (atend)", its last 64 KiB. Rendering (decode) sends the PostScript section to
// vector_worker.exe, which runs Ghostscript out of process (CLAUDE.md §9). Ghostscript is
// optional (AGPL, installed by the user, core/external_tools.h): without it, the embedded preview
// is the image. Previews (CLAUDE.md §7.2, decoded without Ghostscript): the TIFF of the DOS EPS
// header (decoder of Windows), the EPSI bitmap, or the XMP thumbnail (JPEG, decoder of Windows).
// The WMF preview of DOS EPS is not supported (GDI playback in the host process was not wanted).

#include <windows.h>
#include <wincodec.h>

#include <algorithm>
#include <string_view>

#include <wil/result_macros.h>

#include "wickit/core/external_tools.h"
#include "wickit/core/side_by_side.h"
#include "vector/postscript.h"
#include "vector/wic_image.h"
#include "vector/worker_client.h"
#include "vector/worker_protocol.h"

namespace wickit::vector
{
namespace
{

std::string_view asText(const std::vector<std::byte>& data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

bool fileExists(const std::wstring& path) noexcept
{
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

HRESULT readRange(StreamReader& stream, uint64_t offset, uint64_t length, std::vector<std::byte>& out) noexcept
try
{
    out.resize(static_cast<size_t>(length));
    const HRESULT hr = stream.readAt(offset, out);
    if (FAILED(hr))
    {
        out.clear();
    }
    return hr;
}
CATCH_RETURN()

} // namespace

HRESULT PostScriptDrawing::open(StreamReader& stream, Require require) noexcept
try
{
    *this = {};
    std::vector<std::byte> head;
    RETURN_IF_FAILED(stream.readHeader(kPsSniffBytes, head));
    bool dos = false;
    if (head.size() >= 4 && head[0] == std::byte{0xC5} && head[1] == std::byte{0xD0} && head[2] == std::byte{0xD3} &&
        head[3] == std::byte{0xC6})
    {
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, head.size() < detail::kDosEpsHeaderSize);
        RETURN_IF_FAILED(detail::parseDosEpsHeader(head, stream.size(), m_dos));
        dos = true;
        m_psOffset = m_dos.psOffset;
        m_psLength = m_dos.psLength;
        RETURN_IF_FAILED(readRange(stream, m_psOffset, std::min<uint64_t>(m_psLength, kPsSniffBytes), head));
    }
    else
    {
        m_psOffset = 0;
        m_psLength = stream.size();
    }
    m_headText.assign(asText(head));
    if (FAILED(detail::parsePsHeader(m_headText, m_header)))
    {
        return dos ? WINCODEC_ERR_BADHEADER : WINCODEC_ERR_UNKNOWNIMAGEFORMAT;
    }
    if (require == Require::Eps)
    {
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, !dos && !m_header.eps);
    }
    else
    {
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT,
                     !m_header.illustrator && !detail::mentionsIllustrator(m_headText.substr(0, 4096)));
    }

    bool hasBox = m_header.hasBoundingBox;
    m_box = m_header.box;
    if (!hasBox && m_header.boundingBoxAtEnd)
    {
        const uint64_t tail = std::min<uint64_t>(m_psLength, kPsSniffBytes);
        std::vector<std::byte> trailer;
        RETURN_IF_FAILED(readRange(stream, m_psOffset + m_psLength - tail, tail, trailer));
        hasBox = detail::parseTrailerBoundingBox(asText(trailer), m_box);
    }

    external::Ghostscript gs;
    const std::wstring worker = defaultWorkerPath();
    if (hasBox && !worker.empty() && fileExists(worker) && external::findGhostscript(thisModuleFolder(), gs))
    {
        RETURN_IF_FAILED(detail::pointsToPixels(m_box.width(), m_box.height(), kPsMaxLongSide, m_info.width,
                                                m_info.height));
        RETURN_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE, m_psLength > worker::kMaxInputBytes);
        m_ghostscript = gs.exe;
        m_worker = worker;
        m_info.hasAlpha = true; // transparent where nothing is drawn
    }
    else
    {
        // No renderer: the preview is the image (CLAUDE.md §10.2.3, Ghostscript optional). Only its
        // size is read here (§7.1); it is decoded by decode().
        RETURN_HR_IF(WINCODEC_ERR_COMPONENTINITIALIZEFAILURE, FAILED(probePreview(stream)));
        m_info.hasAlpha = false;
    }
    m_info.nativeFormat = PixelFormat::Bgra8;
    m_info.frameCount = 1;
    return S_OK;
}
CATCH_RETURN()

HRESULT PostScriptDrawing::decode(StreamReader& stream, ImageBuffer& out) noexcept
try
{
    if (m_preview != Preview::None)
    {
        RETURN_IF_FAILED(decodePreview(stream, m_preview, out));
        // The size announced by open() must hold (a TIFF or JPEG cannot change between the calls,
        // but the stream might).
        if (out.width != m_info.width || out.height != m_info.height)
        {
            out = {};
            return WINCODEC_ERR_BADIMAGE;
        }
        return S_OK;
    }
    RETURN_HR_IF(E_UNEXPECTED, m_ghostscript.empty());
    std::vector<std::byte> postscript;
    RETURN_IF_FAILED(readRange(stream, m_psOffset, m_psLength, postscript));
    WorkerRequest request;
    request.workerExe = m_worker;
    request.ghostscriptExe = m_ghostscript;
    request.width = m_info.width;
    request.height = m_info.height;
    request.box = m_box;
    request.postscript = postscript;
    return renderWithWorker(request, out);
}
CATCH_RETURN()

HRESULT PostScriptDrawing::embeddedPreview(StreamReader& stream, ImageBuffer& out) noexcept
{
    if (m_preview != Preview::None)
    {
        return decode(stream, out);
    }
    return readPreview(stream, out);
}

HRESULT PostScriptDrawing::decodePreview(StreamReader& stream, Preview source, ImageBuffer& out) noexcept
try
{
    out = {};
    switch (source)
    {
    case Preview::Tiff: {
        std::vector<std::byte> tiff;
        RETURN_HR_IF(WINCODEC_ERR_CODECNOTHUMBNAIL, m_dos.tiffLength == 0 || m_dos.tiffLength > kMaxPreviewBytes);
        RETURN_IF_FAILED(readRange(stream, m_dos.tiffOffset, m_dos.tiffLength, tiff));
        return decodeWithWindows(tiff, GUID_ContainerFormatTiff, out);
    }
    case Preview::Epsi: {
        RETURN_HR_IF(WINCODEC_ERR_CODECNOTHUMBNAIL, !m_header.hasPreview);
        // The EPSI preview follows the header: read enough of the section for its hex lines.
        const uint64_t needed = m_header.previewData +
                                ((uint64_t{m_header.previewWidth} * m_header.previewDepth + 7) / 8 * 2 + 4) *
                                    m_header.previewHeight * 2 +
                                4096;
        std::vector<std::byte> text;
        RETURN_IF_FAILED(
            readRange(stream, m_psOffset, std::min<uint64_t>({m_psLength, needed, kMaxPreviewBytes}), text));
        return detail::decodeEpsiPreview(asText(text), m_header, out);
    }
    case Preview::Xmp: {
        std::vector<std::byte> jpeg = m_xmpJpeg;
        if (jpeg.empty())
        {
            std::vector<std::byte> scan;
            RETURN_IF_FAILED(readRange(stream, m_psOffset, std::min<uint64_t>(m_psLength, kXmpScanBytes), scan));
            RETURN_HR_IF(WINCODEC_ERR_CODECNOTHUMBNAIL,
                         !detail::findXmpThumbnail(asText(scan), kMaxXmpJpegBytes, jpeg));
        }
        return decodeWithWindows(jpeg, GUID_ContainerFormatJpeg, out);
    }
    case Preview::None:
        break;
    }
    return WINCODEC_ERR_CODECNOTHUMBNAIL;
}
CATCH_RETURN()

HRESULT PostScriptDrawing::readPreview(StreamReader& stream, ImageBuffer& out) noexcept
try
{
    for (const Preview source : {Preview::Tiff, Preview::Epsi, Preview::Xmp})
    {
        if (SUCCEEDED(decodePreview(stream, source, out)))
        {
            return S_OK;
        }
    }
    out = {};
    return WINCODEC_ERR_CODECNOTHUMBNAIL;
}
CATCH_RETURN()

HRESULT PostScriptDrawing::probePreview(StreamReader& stream) noexcept
try
{
    m_preview = Preview::None;
    m_xmpJpeg.clear();
    if (m_dos.tiffLength > 0 && m_dos.tiffLength <= kMaxPreviewBytes)
    {
        std::vector<std::byte> tiff;
        if (SUCCEEDED(readRange(stream, m_dos.tiffOffset, m_dos.tiffLength, tiff)) &&
            SUCCEEDED(sizeWithWindows(tiff, GUID_ContainerFormatTiff, m_info.width, m_info.height)))
        {
            m_preview = Preview::Tiff;
            return S_OK;
        }
    }
    if (m_header.hasPreview)
    {
        // Size from %%BeginPreview (checked by parsePsHeader); the hex lines are read by decode().
        m_info.width = m_header.previewWidth;
        m_info.height = m_header.previewHeight;
        m_preview = Preview::Epsi;
        return S_OK;
    }
    std::vector<std::byte> scan;
    std::vector<std::byte> jpeg;
    if (SUCCEEDED(readRange(stream, m_psOffset, std::min<uint64_t>(m_psLength, kXmpScanBytes), scan)) &&
        detail::findXmpThumbnail(asText(scan), kMaxXmpJpegBytes, jpeg) &&
        SUCCEEDED(sizeWithWindows(jpeg, GUID_ContainerFormatJpeg, m_info.width, m_info.height)))
    {
        m_xmpJpeg = std::move(jpeg);
        m_preview = Preview::Xmp;
        return S_OK;
    }
    m_info.width = 0;
    m_info.height = 0;
    return WINCODEC_ERR_CODECNOTHUMBNAIL;
}
CATCH_RETURN()

namespace
{

class EpsBackend final : public Backend
{
  public:
    HRESULT open(StreamReader& stream) noexcept override
    {
        return m_drawing.open(stream, PostScriptDrawing::Require::Eps);
    }
    [[nodiscard]] const ImageInfo& info() const noexcept override
    {
        return m_drawing.info();
    }
    HRESULT decodeFrame(StreamReader& stream, uint32_t index, ImageBuffer& out) noexcept override
    {
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index != 0);
        return m_drawing.decode(stream, out);
    }
    HRESULT embeddedImage(StreamReader& stream, EmbeddedImage, ImageBuffer& out) noexcept override
    {
        return m_drawing.embeddedPreview(stream, out);
    }

  private:
    PostScriptDrawing m_drawing;
};

} // namespace

std::unique_ptr<Backend> createEpsBackend()
{
    return std::make_unique<EpsBackend>();
}

} // namespace wickit::vector

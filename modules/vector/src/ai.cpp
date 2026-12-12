// Adobe Illustrator backend.
//
// - PDF-compatible AI (Illustrator 9 and later, "%PDF-"): page 1 rendered by PDFium (pdfium.dll
//   from bblanchon/pdfium-binaries, delay-loaded and loaded by full path next to this module,
//   CLAUDE.md §4). The page box PDFium uses is the CropBox (clipped to the MediaBox), with /Rotate
//   applied. Output: straight-alpha BGRA on a transparent background, 96 pixels per inch (long side
//   at most 4096 pixels).
// - PostScript AI (Illustrator 8 and earlier, "%!PS-Adobe-"): rendered like EPS (Ghostscript in
//   vector_worker.exe), see eps.cpp.
// A PDF or PostScript document that Illustrator did not write is refused (WIC offers every PDF to
// this decoder: formats.toml patterns).
// Embedded image (CLAUDE.md §7.2): the XMP thumbnail (xmpGImg:image, base64 JPEG) decoded by the
// JPEG decoder of Windows.
//
// PDFium is not thread-safe: every call goes through one process-wide lock. The document is
// opened again for each call (the StreamReader passed to open() does not outlive it).

#include <windows.h>
#include <wincodec.h>
#include <delayimp.h>

#include <fpdfview.h>

#include <algorithm>
#include <mutex>
#include <string_view>

#include <wil/result_macros.h>

#include "wickit/core/side_by_side.h"
#include "vector/backends.h"
#include "vector/postscript.h"
#include "vector/wic_image.h"

// Resolves pdfium.dll next to the module only (core/side_by_side.h).
extern "C" const PfnDliHook __pfnDliNotifyHook2 = wickit::delayLoadHook;

namespace wickit::vector
{
namespace
{

constexpr size_t kSniffBytes = 1024 * 1024;
constexpr size_t kTailBytes = 64 * 1024;
constexpr uint32_t kMaxLongSide = 4096;

std::mutex& pdfiumLock()
{
    static std::mutex lock;
    return lock;
}

// Loads pdfium.dll by full path and initializes PDFium once per process (never undone: other
// threads may still be inside PDFium when the module unloads).
HRESULT initPdfium() noexcept
{
    static HRESULT status = E_UNEXPECTED;
    static std::once_flag once;
    try
    {
        std::call_once(once, [] {
            if (loadSideBySide(L"pdfium.dll") == nullptr)
            {
                status = WINCODEC_ERR_COMPONENTINITIALIZEFAILURE;
                return;
            }
            FPDF_LIBRARY_CONFIG config{};
            config.version = 2;
            config.m_pUserFontPaths = nullptr;
            config.m_pIsolate = nullptr;
            config.m_v8EmbedderSlot = 0;
            FPDF_InitLibraryWithConfig(&config);
            status = S_OK;
        });
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return status;
}

int getBlock(void* param, unsigned long position, unsigned char* buffer, unsigned long size)
{
    auto* stream = static_cast<StreamReader*>(param);
    return SUCCEEDED(stream->readAt(position, std::span(reinterpret_cast<std::byte*>(buffer), size))) ? 1 : 0;
}

struct Document
{
    FPDF_DOCUMENT doc = nullptr;
    FPDF_PAGE page = nullptr;
    FPDF_FILEACCESS access{};
    Document() = default;
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;
    ~Document()
    {
        if (page)
        {
            FPDF_ClosePage(page);
        }
        if (doc)
        {
            FPDF_CloseDocument(doc);
        }
    }
    // Caller holds pdfiumLock(). Without `loadPage`, only the document structure is read (the
    // page content is parsed by FPDF_LoadPage).
    HRESULT open(StreamReader& stream, bool loadPage) noexcept
    {
        RETURN_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE, stream.size() > 0xFFFFFFFFull); // m_FileLen is 32-bit
        access.m_FileLen = static_cast<unsigned long>(stream.size());
        access.m_GetBlock = &getBlock;
        access.m_Param = &stream;
        doc = FPDF_LoadCustomDocument(&access, nullptr);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, doc == nullptr); // damaged, encrypted with a password...
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, FPDF_GetPageCount(doc) < 1);
        if (!loadPage)
        {
            return S_OK;
        }
        page = FPDF_LoadPage(doc, 0);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, page == nullptr);
        return S_OK;
    }
};

std::string_view asText(const std::vector<std::byte>& data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

HRESULT xmpThumbnail(StreamReader& stream, ImageBuffer& out) noexcept
try
{
    std::vector<std::byte> scan;
    RETURN_IF_FAILED(stream.readHeader(kXmpScanBytes, scan));
    std::vector<std::byte> jpeg;
    RETURN_HR_IF(WINCODEC_ERR_CODECNOTHUMBNAIL, !detail::findXmpThumbnail(asText(scan), kMaxXmpJpegBytes, jpeg));
    RETURN_HR_IF(WINCODEC_ERR_CODECNOTHUMBNAIL, FAILED(decodeWithWindows(jpeg, GUID_ContainerFormatJpeg, out)));
    return S_OK;
}
CATCH_RETURN()

class AiBackend final : public Backend
{
  public:
    HRESULT open(StreamReader& stream) noexcept override
    try
    {
        m_info = {};
        m_postscript.reset();
        std::vector<std::byte> head;
        RETURN_IF_FAILED(stream.readHeader(kSniffBytes, head));
        const std::string_view text = asText(head);
        if (text.starts_with("%!PS-Adobe-") || text.starts_with("\x04%!PS-Adobe-"))
        {
            m_postscript.emplace();
            const HRESULT hr = m_postscript->open(stream, PostScriptDrawing::Require::Illustrator);
            if (FAILED(hr))
            {
                m_postscript.reset();
                return hr;
            }
            m_info = m_postscript->info();
            return S_OK;
        }
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, !text.starts_with("%PDF-"));
        bool illustrator = detail::mentionsIllustrator(text);
        if (!illustrator && stream.size() > head.size())
        {
            std::vector<std::byte> tail(static_cast<size_t>(std::min<uint64_t>(kTailBytes, stream.size() - head.size())));
            RETURN_IF_FAILED(stream.readAt(stream.size() - tail.size(), tail));
            illustrator = detail::mentionsIllustrator(asText(tail));
        }
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, !illustrator);

        RETURN_IF_FAILED(initPdfium());
        std::scoped_lock lock(pdfiumLock());
        Document document;
        RETURN_IF_FAILED(document.open(stream, false));
        // Same size as FPDF_GetPageWidthF/HeightF of the loaded page (box and /Rotate applied), without
        // parsing the page content (CLAUDE.md §7.1: Initialize reads the header only).
        FS_SIZEF size{};
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !FPDF_GetPageSizeByIndexF(document.doc, 0, &size));
        RETURN_IF_FAILED(detail::pointsToPixels(size.width, size.height, kMaxLongSide, m_info.width, m_info.height));
        m_info.nativeFormat = PixelFormat::Bgra8;
        m_info.hasAlpha = true;
        m_info.frameCount = 1;
        return S_OK;
    }
    CATCH_RETURN()

    [[nodiscard]] const ImageInfo& info() const noexcept override
    {
        return m_info;
    }

    HRESULT decodeFrame(StreamReader& stream, uint32_t index, ImageBuffer& out) noexcept override
    try
    {
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index != 0);
        if (m_postscript)
        {
            return m_postscript->decode(stream, out);
        }
        RETURN_IF_FAILED(initPdfium());
        RETURN_IF_FAILED(out.allocate(m_info.width, m_info.height, PixelFormat::Bgra8));
        std::scoped_lock lock(pdfiumLock());
        Document document;
        RETURN_IF_FAILED(document.open(stream, true));
        FPDF_BITMAP bitmap = FPDFBitmap_CreateEx(static_cast<int>(m_info.width), static_cast<int>(m_info.height),
                                                 FPDFBitmap_BGRA, out.pixels.data(), static_cast<int>(out.stride));
        RETURN_IF_NULL_ALLOC(bitmap);
        FPDFBitmap_FillRect(bitmap, 0, 0, static_cast<int>(m_info.width), static_cast<int>(m_info.height), 0x00000000);
        // Display rendering (not printing), annotations included, whole page scaled to the bitmap.
        FPDF_RenderPageBitmap(bitmap, document.page, 0, 0, static_cast<int>(m_info.width),
                              static_cast<int>(m_info.height), 0, FPDF_ANNOT);
        FPDFBitmap_Destroy(bitmap); // the buffer is ours (CreateEx with external memory)
        return S_OK;
    }
    CATCH_RETURN()

    HRESULT embeddedImage(StreamReader& stream, EmbeddedImage, ImageBuffer& out) noexcept override
    {
        if (m_postscript)
        {
            return m_postscript->embeddedPreview(stream, out);
        }
        return xmpThumbnail(stream, out);
    }

  private:
    ImageInfo m_info;
    std::optional<PostScriptDrawing> m_postscript;
};

} // namespace

std::unique_ptr<Backend> createAiBackend()
{
    return std::make_unique<AiBackend>();
}

} // namespace wickit::vector

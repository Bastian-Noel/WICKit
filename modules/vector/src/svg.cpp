// SVG / SVGZ backend (resvg C API, zlib).
//
// open() reads the whole file (SVG cannot be sized without parsing it): it checks that the root
// element is <svg>, inflates SVGZ with a size limit, parses the document with resvg and keeps the
// tree; decodeFrame() renders it, decodeReduced() renders it at the size asked through
// IWICBitmapSourceTransform (sharp thumbnails). Safety (CLAUDE.md §9):
//   - external resources are never read: the resvg port is patched so that <image> hrefs other
//     than data: URLs are ignored (usvg never fetches URLs, and ignores external <use> targets);
//     no resources directory is set;
//   - input limits: 64 MiB of file, 64 MiB of SVG text after inflating, long side of the output
//     capped at kMaxLongSide pixels (the image is scaled down to fit);
//   - fonts: only when the document contains a text element, the font files of %WINDIR%\Fonts
//     are loaded once per process (memory-mapped, at most kMaxFontFiles files); never the
//     user's font folder, never a font named by the document.
// The output is straight-alpha BGRA (GUID_WICPixelFormat32bppBGRA), converted from the
// premultiplied RGBA resvg renders.

#include <windows.h>
#include <wincodec.h>

#include <resvg.h>
#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <wil/resource.h>
#include <wil/result_macros.h>

#include "vector/backends.h"

namespace wickit::vector
{
namespace
{

constexpr uint64_t kMaxFileBytes = 64ull * 1024 * 1024;
constexpr size_t kMaxSvgBytes = 64ull * 1024 * 1024;
// Prefix examined to find the root element (and inflated from SVGZ for that check).
constexpr size_t kSniffBytes = 64 * 1024;
// Long side of the rendered image. Explorer thumbnails are at most 2560 pixels; a WIC viewer
// gets a sharp image on a 4K screen. Far below core's 100 Mpx limit (16.7 Mpx).
constexpr uint32_t kMaxLongSide = 4096;
constexpr size_t kMaxFontFiles = 4096;
// Element nesting accepted (real drawings stay far below; usvg itself stops at 1024, but its
// recursive parser can exhaust a 1 MiB stack before that).
constexpr uint32_t kMaxNesting = 256;
// resvg parses and renders recursively: run it on a thread of our own with a large stack rather
// than on the host's thread (Explorer and dllhost threads may have small stacks).
constexpr SIZE_T kRenderStackBytes = 16u * 1024 * 1024;

template <typename F> HRESULT runWithLargeStack(F&& work) noexcept
{
    struct Context
    {
        F* work;
    } context{&work};
    const auto entry = [](void* param) -> DWORD {
        (*static_cast<Context*>(param)->work)();
        return 0;
    };
    wil::unique_handle thread(CreateThread(nullptr, kRenderStackBytes, entry, &context,
                                           STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr));
    RETURN_LAST_ERROR_IF(!thread);
    RETURN_LAST_ERROR_IF(WaitForSingleObject(thread.get(), INFINITE) != WAIT_OBJECT_0);
    return S_OK;
}

bool isGzip(std::span<const std::byte> data) noexcept
{
    return data.size() >= 2 && data[0] == std::byte{0x1F} && data[1] == std::byte{0x8B};
}

std::string_view asText(std::span<const std::byte> data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

// Cheap test for a text element (<text>, <svg:text>, <textPath>...): fonts are loaded only then.
bool mayContainText(std::string_view svg) noexcept
{
    return svg.find("<text") != std::string_view::npos || svg.find(":text") != std::string_view::npos;
}

struct OptionsDeleter
{
    void operator()(resvg_options* o) const noexcept
    {
        resvg_options_destroy(o);
    }
};
using OptionsPtr = std::unique_ptr<resvg_options, OptionsDeleter>;

struct TreeDeleter
{
    void operator()(resvg_render_tree* t) const noexcept
    {
        resvg_tree_destroy(t);
    }
};
using TreePtr = std::unique_ptr<resvg_render_tree, TreeDeleter>;

OptionsPtr makeOptions()
{
    OptionsPtr options(resvg_options_create());
    resvg_options_set_dpi(options.get(), 96.0f);
    // Never relative to the host process' current directory: no resources directory at all
    // (the patched port ignores file hrefs anyway).
    resvg_options_set_resources_dir(options.get(), nullptr);
    return options;
}

std::string toUtf8(const std::wstring& s)
{
    if (s.empty())
    {
        return {};
    }
    const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr,
                                      0, nullptr, nullptr);
    if (n <= 0)
    {
        return {};
    }
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr,
                        nullptr);
    return out;
}

bool isFontFile(std::wstring_view name) noexcept
{
    const size_t dot = name.rfind(L'.');
    if (dot == std::wstring_view::npos)
    {
        return false;
    }
    const std::wstring_view ext = name.substr(dot);
    for (const wchar_t* known : {L".ttf", L".otf", L".ttc", L".otc"})
    {
        if (CompareStringOrdinal(ext.data(), static_cast<int>(ext.size()), known, -1, TRUE) == CSTR_EQUAL)
        {
            return true;
        }
    }
    return false;
}

// Options without fonts (most SVG files: icons, drawings) and options with the Windows fonts,
// built on first use. Both are shared by every decoder of the process: resvg only reads them
// while parsing (the font database is behind an Arc and a LazyLock).
class SharedOptions
{
  public:
    resvg_options* plain()
    {
        std::call_once(m_plainOnce, [this] { m_plain = makeOptions(); });
        return m_plain.get();
    }

    resvg_options* withFonts()
    {
        std::call_once(m_fontsOnce, [this] {
            auto options = makeOptions();
            loadWindowsFonts(options.get());
            m_fonts = std::move(options);
        });
        return m_fonts.get();
    }

  private:
    static void loadWindowsFonts(resvg_options* options)
    {
        wchar_t windir[MAX_PATH];
        const UINT len = GetSystemWindowsDirectoryW(windir, MAX_PATH);
        if (len == 0 || len >= MAX_PATH)
        {
            return;
        }
        const std::wstring dir = std::wstring(windir, len) + L"\\Fonts\\";
        WIN32_FIND_DATAW data{};
        wil::unique_hfind find(FindFirstFileExW((dir + L"*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch,
                                                nullptr, FIND_FIRST_EX_LARGE_FETCH));
        if (!find)
        {
            return;
        }
        size_t count = 0;
        do
        {
            if ((data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0 ||
                !isFontFile(data.cFileName))
            {
                continue;
            }
            const std::string path = toUtf8(dir + data.cFileName);
            if (!path.empty())
            {
                // A file that is not a font is skipped by resvg (warning in its log, which is off).
                resvg_options_load_font_file(options, path.c_str());
            }
        } while (++count < kMaxFontFiles && FindNextFileW(find.get(), &data));
    }

    std::once_flag m_plainOnce;
    std::once_flag m_fontsOnce;
    OptionsPtr m_plain;
    OptionsPtr m_fonts;
};

SharedOptions& sharedOptions()
{
    static SharedOptions options;
    return options;
}

class SvgBackend final : public Backend
{
  public:
    HRESULT open(StreamReader& stream) noexcept override
    try
    {
        m_tree.reset();
        m_info = {};

        std::vector<std::byte> head;
        RETURN_IF_FAILED(stream.readHeader(kSniffBytes, head));
        const bool gzip = isGzip(head);
        if (gzip)
        {
            std::vector<std::byte> prefix;
            if (FAILED(detail::gunzip(head, kSniffBytes, true, prefix)) || !detail::rootIsSvg(asText(prefix)))
            {
                return WINCODEC_ERR_UNKNOWNIMAGEFORMAT;
            }
        }
        else if (!detail::rootIsSvg(asText(head)))
        {
            return WINCODEC_ERR_UNKNOWNIMAGEFORMAT;
        }

        RETURN_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE, stream.size() > kMaxFileBytes);
        std::vector<std::byte> file;
        RETURN_IF_FAILED(stream.readAll(kMaxFileBytes, file));
        std::vector<std::byte> inflated;
        if (gzip)
        {
            RETURN_IF_FAILED(detail::gunzip(file, kMaxSvgBytes, false, inflated));
            file.clear();
            file.shrink_to_fit();
        }
        const std::span<const std::byte> svg = gzip ? std::span<const std::byte>(inflated) : file;
        RETURN_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE, svg.size() > kMaxSvgBytes);

        // resvg recurses over the element tree: refuse deep nesting before parsing.
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !detail::nestingWithin(asText(svg), kMaxNesting));

        resvg_options* options =
            mayContainText(asText(svg)) ? sharedOptions().withFonts() : sharedOptions().plain();
        resvg_render_tree* raw = nullptr;
        int32_t status = RESVG_ERROR_PARSING_FAILED;
        RETURN_IF_FAILED(runWithLargeStack([&] {
            status = resvg_parse_tree_from_data(reinterpret_cast<const char*>(svg.data()), svg.size(), options, &raw);
        }));
        TreePtr tree(raw);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, status != RESVG_OK || !tree);

        const resvg_size size = resvg_get_image_size(tree.get());
        RETURN_IF_FAILED(detail::outputSize(size.width, size.height, kMaxLongSide, m_info.width, m_info.height));
        uint32_t stride = 0;
        size_t bytes = 0;
        RETURN_IF_FAILED(
            checkedImageSize(m_info.width, m_info.height, PixelFormat::Bgra8, kDefaultMaxPixels, stride, bytes));

        m_info.nativeFormat = PixelFormat::Bgra8;
        m_info.hasAlpha = true; // the canvas is transparent where nothing is drawn
        m_scaleX = static_cast<float>(m_info.width) / size.width;
        m_scaleY = static_cast<float>(m_info.height) / size.height;
        m_tree = std::move(tree);
        return S_OK;
    }
    CATCH_RETURN()

    [[nodiscard]] const ImageInfo& info() const noexcept override
    {
        return m_info;
    }

    HRESULT decodeFrame(StreamReader&, uint32_t index, ImageBuffer& out) noexcept override
    {
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index != 0);
        return render(m_info.width, m_info.height, out);
    }

    // Rendering at the target size (CLAUDE.md §7.2): a sharp thumbnail instead of a scaled-down
    // full render, and much less work for large documents.
    HRESULT decodeReduced(StreamReader&, uint32_t index, uint32_t minWidth, uint32_t minHeight,
                          ImageBuffer& out) noexcept override
    {
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index != 0);
        RETURN_HR_IF(E_INVALIDARG, minWidth == 0 || minHeight == 0 || minWidth > m_info.width || minHeight > m_info.height);
        return render(minWidth, minHeight, out);
    }

  private:
    // Renders the whole document stretched to width x height (the aspect ratio of info() is kept by
    // the callers, up to rounding).
    HRESULT render(uint32_t width, uint32_t height, ImageBuffer& out) noexcept
    try
    {
        RETURN_HR_IF(WINCODEC_ERR_WRONGSTATE, !m_tree);
        RETURN_IF_FAILED(out.allocate(width, height, PixelFormat::Bgra8));
        RETURN_HR_IF(E_UNEXPECTED, out.stride != width * 4u); // resvg renders packed rows

        resvg_transform transform = resvg_transform_identity();
        transform.a = m_scaleX * static_cast<float>(width) / static_cast<float>(m_info.width);
        transform.d = m_scaleY * static_cast<float>(height) / static_cast<float>(m_info.height);
        RETURN_IF_FAILED(runWithLargeStack([&] {
            resvg_render(m_tree.get(), transform, width, height, reinterpret_cast<char*>(out.pixels.data()));
        }));

        // Premultiplied RGBA -> straight BGRA.
        auto* p = reinterpret_cast<uint8_t*>(out.pixels.data());
        const size_t count = static_cast<size_t>(width) * height;
        for (size_t i = 0; i < count; ++i, p += 4)
        {
            const uint32_t a = p[3];
            uint32_t r = p[0];
            const uint32_t g = p[1];
            uint32_t b = p[2];
            if (a == 0)
            {
                p[0] = p[1] = p[2] = 0;
                continue;
            }
            if (a != 255)
            {
                r = std::min(255u, (r * 255 + a / 2) / a);
                b = std::min(255u, (b * 255 + a / 2) / a);
                p[1] = static_cast<uint8_t>(std::min(255u, (g * 255 + a / 2) / a));
            }
            p[0] = static_cast<uint8_t>(b);
            p[2] = static_cast<uint8_t>(r);
        }
        return S_OK;
    }
    CATCH_RETURN()

    ImageInfo m_info;
    TreePtr m_tree;
    float m_scaleX = 1.0f;
    float m_scaleY = 1.0f;
};

// --- rootIsSvg helpers --------------------------------------------------------------------

bool isXmlSpace(char c) noexcept
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// Skips the DOCTYPE declaration starting at `pos` ("<!DOCTYPE"), with its internal subset.
size_t skipDoctype(std::string_view t, size_t pos) noexcept
{
    char quote = 0;
    bool inSubset = false;
    for (size_t i = pos + 9; i < t.size(); ++i)
    {
        const char c = t[i];
        if (quote != 0)
        {
            if (c == quote)
            {
                quote = 0;
            }
        }
        else if (c == '"' || c == '\'')
        {
            quote = c;
        }
        else if (c == '[')
        {
            inSubset = true;
        }
        else if (c == ']')
        {
            inSubset = false;
        }
        else if (c == '>' && !inSubset)
        {
            return i + 1;
        }
    }
    return std::string_view::npos;
}

} // namespace

namespace detail
{

bool rootIsSvg(std::string_view t) noexcept
{
    size_t pos = 0;
    if (t.starts_with("\xEF\xBB\xBF"))
    {
        pos = 3;
    }
    while (pos < t.size())
    {
        while (pos < t.size() && isXmlSpace(t[pos]))
        {
            ++pos;
        }
        if (pos >= t.size() || t[pos] != '<')
        {
            return false;
        }
        const std::string_view rest = t.substr(pos);
        size_t next = std::string_view::npos;
        if (rest.starts_with("<?"))
        {
            const size_t end = t.find("?>", pos + 2);
            next = end == std::string_view::npos ? end : end + 2;
        }
        else if (rest.starts_with("<!--"))
        {
            const size_t end = t.find("-->", pos + 4);
            next = end == std::string_view::npos ? end : end + 3;
        }
        else if (rest.starts_with("<!DOCTYPE"))
        {
            next = skipDoctype(t, pos);
        }
        else
        {
            // First element: its local name must be "svg".
            size_t end = pos + 1;
            while (end < t.size() && !isXmlSpace(t[end]) && t[end] != '>' && t[end] != '/')
            {
                ++end;
            }
            if (end >= t.size())
            {
                return false;
            }
            std::string_view name = t.substr(pos + 1, end - pos - 1);
            if (const size_t colon = name.rfind(':'); colon != std::string_view::npos)
            {
                name = name.substr(colon + 1);
            }
            return name == "svg";
        }
        if (next == std::string_view::npos)
        {
            return false;
        }
        pos = next;
    }
    return false;
}

bool nestingWithin(std::string_view t, uint32_t limit) noexcept
{
    uint32_t depth = 0;
    size_t pos = t.find('<');
    while (pos != std::string_view::npos)
    {
        const std::string_view rest = t.substr(pos);
        size_t next = std::string_view::npos;
        if (rest.starts_with("<!--"))
        {
            const size_t end = t.find("-->", pos + 4);
            next = end == std::string_view::npos ? end : end + 3;
        }
        else if (rest.starts_with("<![CDATA["))
        {
            const size_t end = t.find("]]>", pos + 9);
            next = end == std::string_view::npos ? end : end + 3;
        }
        else if (rest.starts_with("<?"))
        {
            const size_t end = t.find("?>", pos + 2);
            next = end == std::string_view::npos ? end : end + 2;
        }
        else if (rest.starts_with("<!DOCTYPE"))
        {
            next = skipDoctype(t, pos);
        }
        else if (rest.starts_with("</"))
        {
            depth -= depth > 0 ? 1 : 0;
            const size_t end = t.find('>', pos + 2);
            next = end == std::string_view::npos ? end : end + 1;
        }
        else
        {
            // Start tag: find its end outside quoted attribute values.
            char quote = 0;
            size_t i = pos + 1;
            for (; i < t.size(); ++i)
            {
                const char c = t[i];
                if (quote != 0)
                {
                    quote = c == quote ? 0 : quote;
                }
                else if (c == '"' || c == '\'')
                {
                    quote = c;
                }
                else if (c == '>')
                {
                    break;
                }
            }
            if (i >= t.size())
            {
                return true; // unterminated tag: the parser reports the error
            }
            if (t[i - 1] != '/' && ++depth > limit)
            {
                return false;
            }
            next = i + 1;
        }
        if (next == std::string_view::npos)
        {
            return true; // unterminated construct: the parser reports the error
        }
        pos = t.find('<', next);
    }
    return true;
}

HRESULT gunzip(std::span<const std::byte> in, size_t maxOut, bool prefixOnly, std::vector<std::byte>& out) noexcept
try
{
    out.clear();
    RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, !isGzip(in));
    RETURN_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE, in.size() > UINT32_MAX);
    z_stream z{};
    RETURN_HR_IF(E_OUTOFMEMORY, inflateInit2(&z, 16 + MAX_WBITS) != Z_OK); // gzip wrapper only
    const auto end = wil::scope_exit([&] { inflateEnd(&z); });
    z.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(in.data()));
    z.avail_in = static_cast<uInt>(in.size());

    // A truncated or corrupt stream is an error, except when only a prefix is wanted.
    const HRESULT broken = prefixOnly ? S_OK : WINCODEC_ERR_BADIMAGE;
    constexpr size_t kChunk = 256 * 1024;
    for (;;)
    {
        if (out.size() >= maxOut)
        {
            return prefixOnly ? S_OK : WINCODEC_ERR_IMAGESIZEOUTOFRANGE;
        }
        const size_t have = out.size();
        const size_t grow = std::min(kChunk, maxOut - have);
        out.resize(have + grow);
        z.next_out = reinterpret_cast<Bytef*>(out.data() + have);
        z.avail_out = static_cast<uInt>(grow);
        const int status = inflate(&z, Z_NO_FLUSH);
        out.resize(have + (grow - z.avail_out));
        switch (status)
        {
        case Z_STREAM_END:
            return S_OK; // first gzip member only; anything after it is ignored
        case Z_OK:
            continue;
        case Z_MEM_ERROR:
            return E_OUTOFMEMORY;
        case Z_BUF_ERROR: // no progress possible: the input ended before the stream
        default:          // Z_DATA_ERROR, Z_NEED_DICT, Z_STREAM_ERROR
            return broken;
        }
    }
}
CATCH_RETURN()

HRESULT outputSize(float w, float h, uint32_t maxLongSide, uint32_t& width, uint32_t& height) noexcept
{
    width = height = 0;
    RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !std::isfinite(w) || !std::isfinite(h) || w <= 0.0f || h <= 0.0f);
    RETURN_HR_IF(E_INVALIDARG, maxLongSide == 0);
    const double longSide = std::max<double>(w, h);
    const double scale = longSide > maxLongSide ? maxLongSide / longSide : 1.0;
    // Like resvg's own CLI: a fractional size is rounded up (tolerance for float noise).
    const auto side = [&](double v) {
        const double scaled = std::ceil(v * scale - 1e-3);
        return static_cast<uint32_t>(std::clamp(scaled, 1.0, static_cast<double>(maxLongSide)));
    };
    width = side(w);
    height = side(h);
    return S_OK;
}

} // namespace detail

std::unique_ptr<Backend> createSvgBackend()
{
    return std::make_unique<SvgBackend>();
}

} // namespace wickit::vector

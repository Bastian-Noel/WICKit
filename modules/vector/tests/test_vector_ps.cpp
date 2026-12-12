// Unit tests of the EPS / AI parsers, of vector_worker.exe driven by the DLL side (with fake_gs.exe
// standing in for Ghostscript: argument and environment checks, timeout and job limits), and of
// the EPS backend over memory streams.
//
// Usage: test_vector_ps   (vector_worker.exe and fake_gs.exe next to the executable)

#include <windows.h>
#include <shlwapi.h>
#include <tlhelp32.h>
#include <wincodec.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <limits>
#include <print>
#include <string>
#include <string_view>
#include <vector>

#include <wil/com.h>
#include <wil/resource.h>

#include "wickit/core/external_tools.h"
#include "wickit/core/side_by_side.h"
#include "vector/backends.h"
#include "vector/worker_client.h"

namespace
{

int g_failures = 0;
int g_checks = 0;

#define EXPECT(cond)                                                                                                   \
    do                                                                                                                 \
    {                                                                                                                  \
        ++g_checks;                                                                                                    \
        if (!(cond))                                                                                                   \
        {                                                                                                              \
            ++g_failures;                                                                                              \
            std::println(stderr, "FAILED {}:{}: {}", __FILE__, __LINE__, #cond);                                       \
        }                                                                                                              \
    } while (0)

namespace d = wickit::vector::detail;
using wickit::ImageBuffer;

std::vector<std::byte> toBytes(std::string_view s)
{
    std::vector<std::byte> out(s.size());
    std::memcpy(out.data(), s.data(), s.size());
    return out;
}

void put32(std::vector<std::byte>& v, size_t at, uint32_t x)
{
    for (int i = 0; i < 4; ++i)
    {
        v[at + i] = static_cast<std::byte>((x >> (8 * i)) & 0xFF);
    }
}

std::vector<std::byte> dosHeader(uint32_t psOff, uint32_t psLen, uint32_t tiffOff, uint32_t tiffLen)
{
    std::vector<std::byte> h(30);
    h[0] = std::byte{0xC5};
    h[1] = std::byte{0xD0};
    h[2] = std::byte{0xD3};
    h[3] = std::byte{0xC6};
    put32(h, 4, psOff);
    put32(h, 8, psLen);
    put32(h, 12, 0);
    put32(h, 16, 0);
    put32(h, 20, tiffOff);
    put32(h, 24, tiffLen);
    h[28] = std::byte{0xFF};
    h[29] = std::byte{0xFF};
    return h;
}

const uint8_t* at(const ImageBuffer& img, uint32_t x, uint32_t y)
{
    return reinterpret_cast<const uint8_t*>(img.pixels.data()) + size_t{img.stride} * y + size_t{x} * 4;
}

void testDosHeader()
{
    d::DosEpsHeader h;
    auto bytes = dosHeader(30, 100, 130, 20);
    EXPECT(d::parseDosEpsHeader(bytes, 150, h) == S_OK);
    EXPECT(h.psOffset == 30 && h.psLength == 100 && h.tiffOffset == 130 && h.tiffLength == 20 && h.wmfLength == 0);
    EXPECT(d::parseDosEpsHeader(bytes, 149, h) == S_OK && h.tiffLength == 0); // preview past the end: dropped
    EXPECT(d::parseDosEpsHeader(bytes, 129, h) == WINCODEC_ERR_BADHEADER);    // PostScript past the end
    bytes = dosHeader(10, 100, 0, 0);
    EXPECT(d::parseDosEpsHeader(bytes, 1000, h) == WINCODEC_ERR_BADHEADER); // overlaps the header
    bytes = dosHeader(30, 0, 0, 0);
    EXPECT(d::parseDosEpsHeader(bytes, 1000, h) == WINCODEC_ERR_BADHEADER); // empty PostScript
    bytes = dosHeader(0xFFFFFFF0u, 0x20, 0, 0);
    EXPECT(d::parseDosEpsHeader(bytes, 0x1'0000'0000ull, h) == WINCODEC_ERR_BADHEADER); // offset + length overflow 32 bits
    bytes = dosHeader(30, 100, 0, 0);
    bytes.resize(20);
    EXPECT(d::parseDosEpsHeader(bytes, 1000, h) == WINCODEC_ERR_BADHEADER);
    const auto ps = toBytes("%!PS-Adobe-3.0 EPSF-3.0\n");
    EXPECT(d::parseDosEpsHeader(ps, ps.size(), h) == WINCODEC_ERR_UNKNOWNIMAGEFORMAT);
}

void testPsHeader()
{
    d::PsHeader h;
    EXPECT(d::parsePsHeader("%!PS-Adobe-3.0 EPSF-3.0\r\n%%Creator: Adobe Illustrator(R) 8.0\r\n%%BoundingBox: 10 20 82 56\r\n"
                            "%%HiResBoundingBox: 10.5 20.25 81.5 55.75\r\n%%EndComments\r\n0 0 moveto\r\n",
                            h) == S_OK);
    EXPECT(h.eps && h.illustrator && h.hasBoundingBox && !h.boundingBoxAtEnd);
    EXPECT(h.box.llx == 10.5 && h.box.lly == 20.25 && h.box.urx == 81.5 && h.box.ury == 55.75);

    EXPECT(d::parsePsHeader("\x04%!PS-Adobe-2.0\r%%BoundingBox: 0 0 100 50\r%%Creator: dvips\r", h) == S_OK);
    EXPECT(!h.eps && !h.illustrator && h.hasBoundingBox && h.box.urx == 100 && h.box.ury == 50);

    // HiResBoundingBox far from the integer box: ignored.
    EXPECT(d::parsePsHeader("%!PS-Adobe-3.0 EPSF-3.0\n%%BoundingBox: 0 0 100 50\n%%HiResBoundingBox: 0 0 10 5\n", h) == S_OK);
    EXPECT(h.box.urx == 100);

    EXPECT(d::parsePsHeader("%!PS-Adobe-3.0 EPSF-3.0\n%%BoundingBox: (atend)\n%%EndComments\n", h) == S_OK);
    EXPECT(!h.hasBoundingBox && h.boundingBoxAtEnd);
    d::BoundingBox box;
    EXPECT(d::parseTrailerBoundingBox("showpage\n%%Trailer\n%%BoundingBox: 1 2 3 4\n%%EOF\n", box));
    EXPECT(box.llx == 1 && box.ury == 4);
    EXPECT(!d::parseTrailerBoundingBox("%%BoundingBox: 3 4 1 2\n", box)); // inverted
    EXPECT(!d::parseTrailerBoundingBox("%%BoundingBox: 0 0 1e300 5\n", box));

    // A box after the header (embedded document) is not the drawing's box.
    EXPECT(d::parsePsHeader("%!PS-Adobe-3.0 EPSF-3.0\n%%EndComments\n%%BoundingBox: 0 0 5 5\n", h) == S_OK);
    EXPECT(!h.hasBoundingBox);
    EXPECT(d::parsePsHeader("%!PS-Adobe-3.0 EPSF-3.0\n%%BoundingBox: 0 0 nan 5\n", h) == S_OK && !h.hasBoundingBox);
    EXPECT(d::parsePsHeader("%!PS-Adobe-3.0 EPSF-3.0\n%%BoundingBox: 0 0 0 5\n", h) == S_OK && !h.hasBoundingBox);
    EXPECT(d::parsePsHeader("%PDF-1.4\n", h) == WINCODEC_ERR_UNKNOWNIMAGEFORMAT);
    EXPECT(d::parsePsHeader("", h) == WINCODEC_ERR_UNKNOWNIMAGEFORMAT);
    EXPECT(d::parsePsHeader("%!PS-Adobe-", h) == S_OK && !h.eps);
}

void testEpsi()
{
    // 8 x 2, 1 bit: first row 0xF0 (4 black, 4 white), second row 0x0F.
    const std::string text = "%!PS-Adobe-3.0 EPSI-3.0\n%%BoundingBox: 0 0 8 2\n%%EndComments\n"
                             "%%BeginPreview: 8 2 1 2\n% F0\n% 0F\n%%EndPreview\n0 0 moveto\n";
    d::PsHeader h;
    EXPECT(d::parsePsHeader(text, h) == S_OK);
    EXPECT(h.hasPreview && h.previewWidth == 8 && h.previewHeight == 2 && h.previewDepth == 1);
    ImageBuffer img;
    EXPECT(d::decodeEpsiPreview(text, h, img) == S_OK);
    if (img.width == 8 && img.height == 2)
    {
        EXPECT(at(img, 0, 0)[0] == 0 && at(img, 4, 0)[0] == 255 && at(img, 0, 1)[0] == 255 && at(img, 7, 1)[0] == 0);
        EXPECT(at(img, 0, 0)[3] == 255);
    }
    // 8-bit: 2 x 1, values 00 and FF.
    const std::string gray = "%!PS-Adobe-3.0 EPSF-3.0\n%%BeginPreview: 2 1 8 1\n%00FF\n%%EndPreview\n";
    EXPECT(d::parsePsHeader(gray, h) == S_OK && h.hasPreview);
    EXPECT(d::decodeEpsiPreview(gray, h, img) == S_OK && at(img, 0, 0)[0] == 255 && at(img, 1, 0)[0] == 0);
    // Truncated data, missing %%EndPreview, bad hex, absurd sizes.
    const std::string shortData = "%!PS-Adobe-3.0 EPSF-3.0\n%%BeginPreview: 8 4 1 4\n% F0\n%%EndPreview\n";
    EXPECT(d::parsePsHeader(shortData, h) == S_OK && d::decodeEpsiPreview(shortData, h, img) == WINCODEC_ERR_BADIMAGE);
    const std::string noEnd = "%!PS-Adobe-3.0 EPSF-3.0\n%%BeginPreview: 8 1 1 1\n% F0\n";
    EXPECT(d::parsePsHeader(noEnd, h) == S_OK && FAILED(d::decodeEpsiPreview(noEnd, h, img)));
    const std::string badHex = "%!PS-Adobe-3.0 EPSF-3.0\n%%BeginPreview: 8 1 1 1\n% G0\n%%EndPreview\n";
    EXPECT(d::parsePsHeader(badHex, h) == S_OK && FAILED(d::decodeEpsiPreview(badHex, h, img)));
    EXPECT(d::parsePsHeader("%!PS-Adobe-3.0 EPSF-3.0\n%%BeginPreview: 100000 1 1 1\n", h) == S_OK && !h.hasPreview);
    EXPECT(d::parsePsHeader("%!PS-Adobe-3.0 EPSF-3.0\n%%BeginPreview: 8 1 3 1\n", h) == S_OK && !h.hasPreview);
}

void testXmp()
{
    std::vector<std::byte> jpeg;
    // "/9j/4AAQ" = FF D8 FF E0 00 10
    EXPECT(d::findXmpThumbnail("<xmpGImg:format>JPEG</xmpGImg:format><xmpGImg:image>/9j/&#xA;4AAQ</xmpGImg:image>",
                               1024, jpeg));
    EXPECT(jpeg.size() == 6 && jpeg[0] == std::byte{0xFF} && jpeg[1] == std::byte{0xD8} && jpeg[5] == std::byte{0x10});
    EXPECT(d::findXmpThumbnail("<rdf:li xapGImg:width=\"8\" xapGImg:image=\"/9j/4AAQ\r\n\"/>", 1024, jpeg) &&
           jpeg.size() == 6);
    EXPECT(!d::findXmpThumbnail("<xmpGImg:image>iVBORw0K</xmpGImg:image>", 1024, jpeg)); // PNG, not JPEG
    EXPECT(!d::findXmpThumbnail("<xmpGImg:image>/9j/4AAQ</xmpGImg:image>", 4, jpeg));    // too large
    EXPECT(!d::findXmpThumbnail("<xmpGImg:image>/9j/4A&amp;AQ</xmpGImg:image>", 1024, jpeg));
    EXPECT(!d::findXmpThumbnail("<xmpGImg:image>/9j/4AAQ", 1024, jpeg)); // no end
    EXPECT(!d::findXmpThumbnail("xmpGImg:image", 1024, jpeg));
    // The second thumbnail is used when the first one is broken.
    EXPECT(d::findXmpThumbnail("<xmpGImg:image>@@@@</xmpGImg:image><xmpGImg:image>/9j/4AAQ</xmpGImg:image>", 1024, jpeg));
    EXPECT(d::mentionsIllustrator("<xmp:CreatorTool>Adobe Illustrator 28.0 (Windows)</xmp:CreatorTool>"));
    EXPECT(d::mentionsIllustrator("/AIMetaData 12 0 R") && !d::mentionsIllustrator("/Creator (Inkscape)"));
}

void testPoints()
{
    uint32_t w = 0;
    uint32_t h = 0;
    EXPECT(d::pointsToPixels(72, 36, 4096, w, h) == S_OK && w == 96 && h == 48);
    EXPECT(d::pointsToPixels(612, 792, 4096, w, h) == S_OK && w == 816 && h == 1056);
    EXPECT(d::pointsToPixels(100000, 50000, 4096, w, h) == S_OK && w == 4096 && h == 2048);
    EXPECT(d::pointsToPixels(100000, 0.001, 4096, w, h) == S_OK && w == 4096 && h == 1);
    EXPECT(FAILED(d::pointsToPixels(0, 10, 4096, w, h)) && FAILED(d::pointsToPixels(-1, 10, 4096, w, h)));
    EXPECT(FAILED(d::pointsToPixels(std::numeric_limits<double>::infinity(), 10, 4096, w, h)));
}

size_t countProcesses(const wchar_t* name)
{
    wil::unique_handle snap(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W e{sizeof(e)};
    size_t n = 0;
    for (BOOL ok = Process32FirstW(snap.get(), &e); ok; ok = Process32NextW(snap.get(), &e))
    {
        n += _wcsicmp(e.szExeFile, name) == 0 ? 1 : 0;
    }
    return n;
}

HRESULT render(const std::string& ps, ImageBuffer& out, DWORD timeoutMs = 10'000, std::wstring gs = {})
{
    const std::wstring folder = wickit::thisModuleFolder();
    wickit::vector::WorkerRequest r;
    r.workerExe = folder + L"vector_worker.exe";
    r.ghostscriptExe = gs.empty() ? folder + L"fake_gs.exe" : gs;
    r.width = 10;
    r.height = 5;
    r.box = {0, 0, 7.5, 3.75};
    const auto bytes = toBytes(ps);
    r.postscript = bytes;
    r.timeoutMs = timeoutMs;
    return wickit::vector::renderWithWorker(r, out);
}

void testWorker()
{
    ImageBuffer img;
    HRESULT hr = render("%!PS-Adobe-3.0 EPSF-3.0\n0 0 moveto\n", img);
    EXPECT(hr == S_OK);
    if (SUCCEEDED(hr))
    {
        EXPECT(img.width == 10 && img.height == 5);
        EXPECT(at(img, 0, 2)[3] == 0 && at(img, 5, 2)[2] == 255 && at(img, 5, 2)[0] == 0 && at(img, 5, 2)[3] == 255);
    }
    EXPECT(FAILED(render("wickit-fake-fail", img)));
    EXPECT(FAILED(render("wickit-fake-garbage", img)));
    EXPECT(render("wickit-fake-spawn", img) == S_OK); // the job refused the third process
    EXPECT(render("wickit-fake-alloc", img) == S_OK); // the job refused 2 GiB
    EXPECT(FAILED(render("x", img, 10'000, L"C:\\nowhere\\gswin64c.exe")));
    EXPECT(FAILED(render("x", img, 10'000, L"relative\\gswin64c.exe")));

    // Infinite loop: everything killed at the deadline.
    const auto t0 = std::chrono::steady_clock::now();
    hr = render("wickit-fake-hang", img, 2'000);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    EXPECT(hr == HRESULT_FROM_WIN32(ERROR_TIMEOUT));
    EXPECT(ms >= 1'900 && ms < 5'000);
    Sleep(200);
    EXPECT(countProcesses(L"fake_gs.exe") == 0);
    std::println("worker: hang stopped after {} ms", ms);

    // Bad requests are refused before starting anything.
    wickit::vector::WorkerRequest bad;
    EXPECT(wickit::vector::renderWithWorker(bad, img) == E_INVALIDARG);
}

struct MemStream
{
    wil::com_ptr_nothrow<IStream> stream;
    wickit::StreamReader reader;
    explicit MemStream(const std::vector<std::byte>& data)
    {
        stream.attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(data.data()), static_cast<UINT>(data.size())));
        (void)reader.init(stream.get());
    }
};

void testEpsBackend()
{
    const std::wstring fake = wickit::thisModuleFolder() + L"fake_gs.exe";
    const std::string eps = "%!PS-Adobe-3.0 EPSF-3.0\n%%BoundingBox: 0 0 72 36\n%%EndComments\n"
                            "%%BeginPreview: 8 2 1 2\n% F0\n% 0F\n%%EndPreview\n0 0 moveto\n";
    const auto bytes = toBytes(eps);

    SetEnvironmentVariableW(wickit::external::kGhostscriptEnv, fake.c_str());
    {
        MemStream s(bytes);
        auto b = wickit::vector::createEpsBackend();
        EXPECT(b->open(s.reader) == S_OK);
        EXPECT(b->info().width == 96 && b->info().height == 48 && b->info().hasAlpha);
        ImageBuffer img;
        EXPECT(b->decodeFrame(s.reader, 0, img) == S_OK && img.width == 96 && at(img, 50, 20)[2] == 255);
        ImageBuffer thumb;
        EXPECT(b->embeddedImage(s.reader, wickit::Backend::EmbeddedImage::Thumbnail, thumb) == S_OK && thumb.width == 8);
        // The DOS header form of the same document.
        auto dos = dosHeader(30, static_cast<uint32_t>(bytes.size()), 0, 0);
        dos.insert(dos.end(), bytes.begin(), bytes.end());
        MemStream s2(dos);
        auto b2 = wickit::vector::createEpsBackend();
        EXPECT(b2->open(s2.reader) == S_OK && b2->info().width == 96);
        // Plain PostScript that is not EPS: refused.
        MemStream s3(toBytes("%!PS-Adobe-3.0\n%%BoundingBox: 0 0 72 36\n"));
        EXPECT(wickit::vector::createEpsBackend()->open(s3.reader) == WINCODEC_ERR_UNKNOWNIMAGEFORMAT);
        // AI backend: PostScript Illustrator files only.
        MemStream s4(toBytes("%!PS-Adobe-3.0\n%%Creator: Adobe Illustrator(R) 8.0\n%%BoundingBox: 0 0 72 36\n"));
        EXPECT(wickit::vector::createAiBackend()->open(s4.reader) == S_OK);
        EXPECT(wickit::vector::createAiBackend()->open(s3.reader) == WINCODEC_ERR_UNKNOWNIMAGEFORMAT);
    }
    // Without Ghostscript: the EPSI preview is the image; no preview, no image.
    SetEnvironmentVariableW(wickit::external::kGhostscriptEnv, L"none");
    {
        MemStream s(bytes);
        auto b = wickit::vector::createEpsBackend();
        EXPECT(b->open(s.reader) == S_OK);
        EXPECT(b->info().width == 8 && b->info().height == 2 && !b->info().hasAlpha);
        ImageBuffer img;
        EXPECT(b->decodeFrame(s.reader, 0, img) == S_OK && img.width == 8 && at(img, 0, 0)[0] == 0);
        MemStream s2(toBytes("%!PS-Adobe-3.0 EPSF-3.0\n%%BoundingBox: 0 0 72 36\n"));
        EXPECT(wickit::vector::createEpsBackend()->open(s2.reader) == WINCODEC_ERR_COMPONENTINITIALIZEFAILURE);
        wickit::external::Ghostscript gs;
        EXPECT(!wickit::external::findGhostscript(wickit::thisModuleFolder(), gs));
        // A broken EPSI preview: the size was announced by open(), decoding fails cleanly.
        MemStream s3(toBytes("%!PS-Adobe-3.0 EPSF-3.0\n%%BoundingBox: 0 0 72 36\n%%EndComments\n"
                             "%%BeginPreview: 8 2 1 2\n% F0\n%%EndPreview\n"));
        auto b3 = wickit::vector::createEpsBackend();
        EXPECT(b3->open(s3.reader) == S_OK && b3->info().width == 8);
        ImageBuffer broken;
        EXPECT(FAILED(b3->decodeFrame(s3.reader, 0, broken)) && broken.pixels.empty());
    }
    // Only drive paths: a UNC path (network access) or a relative one is never used.
    for (const wchar_t* path : {L"\\\\127.0.0.1\\c$\\gs\\gswin64c.exe", L"gswin64c.exe", L"\\\\?\\C:\\gs.exe"})
    {
        SetEnvironmentVariableW(wickit::external::kGhostscriptEnv, path);
        wickit::external::Ghostscript gs;
        EXPECT(!wickit::external::findGhostscript(wickit::thisModuleFolder(), gs));
    }
    SetEnvironmentVariableW(wickit::external::kGhostscriptEnv, nullptr);
    wickit::external::Ghostscript gs;
    if (wickit::external::findGhostscript(wickit::thisModuleFolder(), gs))
    {
        std::wprintf(L"Ghostscript found: %ls (%ls)\n", gs.exe.c_str(), gs.source.c_str());
    }
    else
    {
        std::println("Ghostscript not found on this machine");
    }
}

} // namespace

int main()
{
    auto co = wil::CoInitializeEx(COINIT_MULTITHREADED);
    testDosHeader();
    testPsHeader();
    testEpsi();
    testXmp();
    testPoints();
    testWorker();
    testEpsBackend();
    std::println("{} checks, {} failure(s)", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

// vector_worker.exe: renders one PostScript drawing with Ghostscript, out of the host process
// (CLAUDE.md §3.2, §9). Started by img_vector.dll in a job object (time, memory and process
// limits, kill on close); protocol in vector/worker_protocol.h (stdin: request, stdout: pixels).
//
// Ghostscript (AGPL) is not linked: gswin64c.exe runs as a child process (same job), with
//   -dSAFER -dBATCH -dNOPAUSE -dNOPROMPT -q, the pngalpha device writing to our pipe, the band list
//   kept in memory (-sBandListStorage=memory: no temporary file left behind when the job is killed
//   at the deadline; memory is bounded by the job), PostScript
//   %stdout redirected to stderr (NUL), a minimal environment (no GS_OPTIONS from the host), and the
//   drawing read from its standard input inside a "stopped" context, framed like an included EPS
//   (BeginEPSF/EndEPSF of the EPSF specification: showpage disabled, origin moved to the bounding
//   box, page fixed to the requested size).
// The PNG Ghostscript writes is decoded here with WIC and sent back as raw BGRA.

#include <windows.h>
#include <shlwapi.h>
#include <wincodec.h>

#include <cmath>
#include <cstdio>
#include <format>
#include <string>
#include <thread>
#include <vector>

#include <wil/com.h>
#include <wil/resource.h>
#include <wil/result_macros.h>

#include "vector/worker_protocol.h"

namespace
{

using namespace wickit::vector::worker;

// A PNG of W x H RGBA is at most a little larger than the raw pixels (filter bytes, zlib stored
// blocks): anything bigger is refused.
uint64_t maxPngBytes(uint32_t w, uint32_t h)
{
    return uint64_t{w} * h * 4 + uint64_t{h} * 8 + (1u << 20);
}

bool readExact(HANDLE pipe, void* data, size_t size)
{
    auto* p = static_cast<uint8_t*>(data);
    while (size > 0)
    {
        DWORD got = 0;
        if (!ReadFile(pipe, p, static_cast<DWORD>(std::min<size_t>(size, 1u << 20)), &got, nullptr) || got == 0)
        {
            return false;
        }
        p += got;
        size -= got;
    }
    return true;
}

bool writeExact(HANDLE pipe, const void* data, size_t size)
{
    const auto* p = static_cast<const uint8_t*>(data);
    while (size > 0)
    {
        DWORD written = 0;
        if (!WriteFile(pipe, p, static_cast<DWORD>(std::min<size_t>(size, 1u << 20)), &written, nullptr) ||
            written == 0)
        {
            return false;
        }
        p += written;
        size -= written;
    }
    return true;
}

bool endsWithExe(const std::wstring& path)
{
    return path.size() > 4 && _wcsicmp(path.c_str() + path.size() - 4, L".exe") == 0;
}

// "1.5" whatever the locale (std::format is locale-independent).
std::wstring number(double v)
{
    return std::format(L"{:.6f}", v);
}

// Environment of Ghostscript: only what Windows needs (no GS_OPTIONS, GS_LIB... from the host).
std::wstring minimalEnvironment()
{
    std::wstring block;
    for (const wchar_t* name : {L"SystemRoot", L"SystemDrive", L"TEMP", L"TMP"})
    {
        wchar_t value[1024] = {};
        const DWORD n = GetEnvironmentVariableW(name, value, static_cast<DWORD>(std::size(value)));
        if (n > 0 && n < std::size(value))
        {
            block += std::wstring(name) + L"=" + value;
            block.push_back(L'\0');
        }
    }
    block.push_back(L'\0');
    return block;
}

HRESULT runGhostscript(const std::wstring& exe, const RequestHeader& request, const std::vector<char>& input,
                       std::vector<uint8_t>& png)
{
    const double bw = request.urx - request.llx;
    const double bh = request.ury - request.lly;
    // Resolution that maps the bounding box onto the requested pixels (pixels = points * dpi / 72).
    const double rx = request.width * 72.0 / bw;
    const double ry = request.height * 72.0 / bh;
    RETURN_HR_IF(E_INVALIDARG, !std::isfinite(rx) || !std::isfinite(ry) || rx <= 0 || ry <= 0 || rx > 1e6 || ry > 1e6);

    // BeginEPSF / EndEPSF from the EPSF 3.0 specification (Adobe TN 5002, appendix), then the
    // drawing from standard input; errors in the drawing are caught so that what was drawn is kept.
    const std::wstring code =
        L"/BeginEPSF { /wickit_state save def /wickit_dicts countdictstack def /wickit_ops count 1 sub def "
        L"userdict begin /showpage { } def 0 setgray 0 setlinecap 1 setlinewidth 0 setlinejoin 10 setmiterlimit "
        L"[ ] 0 setdash newpath /languagelevel where { pop languagelevel 1 ne { false setstrokeadjust false "
        L"setoverprint } if } if } bind def "
        L"/EndEPSF { count wickit_ops sub { pop } repeat countdictstack wickit_dicts sub { end } repeat wickit_state "
        L"restore } bind def "
        L"BeginEPSF " + number(request.llx) + L" neg " + number(request.lly) + L" neg translate "
        L"(%stdin) (r) file cvx stopped pop { EndEPSF } stopped pop showpage";

    std::wstring commandLine = L"\"" + exe + L"\"" +
                               L" -dSAFER -dBATCH -dNOPAUSE -dNOPROMPT -q -dFIXEDMEDIA -sBandListStorage=memory"
                               L" -sDEVICE=pngalpha" +
                               std::format(L" -g{}x{}", request.width, request.height) + L" -r" + number(rx) +
                               L"x" + number(ry) +
                               L" -dTextAlphaBits=4 -dGraphicsAlphaBits=4 -sstdout=%stderr -sOutputFile=%stdout" +
                               L" -c \"" + code + L"\"";

    SECURITY_ATTRIBUTES inheritable{sizeof(inheritable), nullptr, TRUE};
    wil::unique_handle inRead, inWrite, outRead, outWrite;
    RETURN_IF_WIN32_BOOL_FALSE(CreatePipe(&inRead, &inWrite, &inheritable, 0));
    RETURN_IF_WIN32_BOOL_FALSE(CreatePipe(&outRead, &outWrite, &inheritable, 0));
    RETURN_IF_WIN32_BOOL_FALSE(SetHandleInformation(inWrite.get(), HANDLE_FLAG_INHERIT, 0));
    RETURN_IF_WIN32_BOOL_FALSE(SetHandleInformation(outRead.get(), HANDLE_FLAG_INHERIT, 0));
    wil::unique_hfile nul(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable,
                                      OPEN_EXISTING, 0, nullptr));
    RETURN_LAST_ERROR_IF(!nul);

    SIZE_T attributeBytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeBytes);
    std::vector<std::byte> attributeBuffer(attributeBytes);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeBuffer.data());
    RETURN_IF_WIN32_BOOL_FALSE(InitializeProcThreadAttributeList(attributes, 1, 0, &attributeBytes));
    const auto deleteAttributes = wil::scope_exit([&] { DeleteProcThreadAttributeList(attributes); });
    HANDLE inherited[] = {inRead.get(), outWrite.get(), nul.get()};
    RETURN_IF_WIN32_BOOL_FALSE(UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                                         sizeof(inherited), nullptr, nullptr));
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = inRead.get();
    startup.StartupInfo.hStdOutput = outWrite.get();
    startup.StartupInfo.hStdError = nul.get();
    startup.lpAttributeList = attributes;

    std::wstring folder = exe.substr(0, exe.find_last_of(L"\\/") + 1);
    std::wstring environment = minimalEnvironment();
    PROCESS_INFORMATION process{};
    // Same job as the worker (inherited): killed with it at the DLL's deadline.
    RETURN_IF_WIN32_BOOL_FALSE(CreateProcessW(exe.c_str(), commandLine.data(), nullptr, nullptr, TRUE,
                                              CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT |
                                                  CREATE_UNICODE_ENVIRONMENT,
                                              environment.data(), folder.c_str(), &startup.StartupInfo, &process));
    wil::unique_handle processHandle(process.hProcess);
    wil::unique_handle threadHandle(process.hThread);
    inRead.reset();
    outWrite.reset();
    nul.reset();

    // Feed the drawing while reading the image (Ghostscript may write before reading everything).
    std::thread feeder([&inWrite, &input] {
        (void)writeExact(inWrite.get(), input.data(), input.size());
        inWrite.reset();
    });
    const uint64_t limit = maxPngBytes(request.width, request.height);
    bool tooLarge = false;
    bool outOfMemory = false;
    for (;;)
    {
        uint8_t buffer[65536];
        DWORD got = 0;
        if (!ReadFile(outRead.get(), buffer, sizeof(buffer), &got, nullptr) || got == 0)
        {
            break;
        }
        if (png.size() + got > limit)
        {
            tooLarge = true;
            TerminateProcess(process.hProcess, 1);
            break;
        }
        try
        {
            png.insert(png.end(), buffer, buffer + got);
        }
        catch (...) // never leave with the feeder thread running (std::terminate)
        {
            outOfMemory = true;
            TerminateProcess(process.hProcess, 1);
            break;
        }
    }
    outRead.reset(); // unblocks Ghostscript if it is still writing
    WaitForSingleObject(process.hProcess, INFINITE);
    feeder.join(); // Ghostscript has exited: the write end is broken, the feeder returns
    RETURN_HR_IF(E_OUTOFMEMORY, outOfMemory);
    RETURN_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE, tooLarge);
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, png.size() < 8);
    return S_OK;
}

HRESULT decodePng(const std::vector<uint8_t>& png, uint32_t width, uint32_t height, std::vector<uint8_t>& bgra)
{
    wil::com_ptr_nothrow<IWICImagingFactory> factory;
    RETURN_IF_FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    wil::com_ptr_nothrow<IStream> stream;
    stream.attach(SHCreateMemStream(png.data(), static_cast<UINT>(png.size())));
    RETURN_IF_NULL_ALLOC(stream);
    wil::com_ptr_nothrow<IWICBitmapDecoder> decoder;
    RETURN_IF_FAILED(factory->CreateDecoder(GUID_ContainerFormatPng, nullptr, &decoder));
    RETURN_IF_FAILED(decoder->Initialize(stream.get(), WICDecodeMetadataCacheOnDemand));
    wil::com_ptr_nothrow<IWICBitmapFrameDecode> frame;
    RETURN_IF_FAILED(decoder->GetFrame(0, &frame));
    UINT w = 0;
    UINT h = 0;
    RETURN_IF_FAILED(frame->GetSize(&w, &h));
    wil::com_ptr_nothrow<IWICBitmapSource> converted;
    RETURN_IF_FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.get(), &converted));
    // Ghostscript gives the requested size; crop or pad (transparent) if it ever differs.
    bgra.assign(size_t{width} * height * 4, 0);
    const UINT cw = std::min<UINT>(w, width);
    const UINT ch = std::min<UINT>(h, height);
    if (cw > 0 && ch > 0)
    {
        const WICRect rect{0, 0, static_cast<INT>(cw), static_cast<INT>(ch)};
        RETURN_IF_FAILED(converted->CopyPixels(&rect, width * 4, static_cast<UINT>(bgra.size()), bgra.data()));
    }
    return S_OK;
}

HRESULT serve(HANDLE in, HANDLE out) noexcept
try
{
    RequestHeader request;
    RETURN_HR_IF(E_INVALIDARG, !readExact(in, &request, sizeof(request)));
    RETURN_HR_IF(E_INVALIDARG, request.magic != kRequestMagic);
    RETURN_HR_IF(E_INVALIDARG, request.width == 0 || request.height == 0 || request.width > kMaxSide ||
                                   request.height > kMaxSide);
    RETURN_HR_IF(E_INVALIDARG, request.exeChars == 0 || request.exeChars > kMaxExeChars);
    RETURN_HR_IF(E_INVALIDARG, request.inputBytes == 0 || request.inputBytes > kMaxInputBytes);
    for (const double v : {request.llx, request.lly, request.urx, request.ury})
    {
        RETURN_HR_IF(E_INVALIDARG, !std::isfinite(v) || std::fabs(v) > 3e6);
    }
    RETURN_HR_IF(E_INVALIDARG, !(request.urx > request.llx) || !(request.ury > request.lly));

    std::wstring exe(request.exeChars, L'\0');
    RETURN_HR_IF(E_INVALIDARG, !readExact(in, exe.data(), exe.size() * sizeof(wchar_t)));
    RETURN_HR_IF(E_INVALIDARG, exe.find(L'\0') != std::wstring::npos || exe.find(L'"') != std::wstring::npos);
    // Drive path only (no UNC, no "\\?\"), as core/external_tools.cpp.
    RETURN_HR_IF(E_INVALIDARG, exe.size() < 3 || !((exe[0] >= L'A' && exe[0] <= L'Z') || (exe[0] >= L'a' && exe[0] <= L'z')) || exe[1] != L':' ||
                                   (exe[2] != L'\\' && exe[2] != L'/') || !endsWithExe(exe));
    const DWORD attributes = GetFileAttributesW(exe.c_str());
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND),
                 attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0);

    std::vector<char> input(static_cast<size_t>(request.inputBytes));
    RETURN_HR_IF(E_INVALIDARG, !readExact(in, input.data(), input.size()));

    std::vector<uint8_t> png;
    RETURN_IF_FAILED(runGhostscript(exe, request, input, png));
    std::vector<uint8_t> bgra;
    RETURN_IF_FAILED(decodePng(png, request.width, request.height, bgra));

    ResponseHeader response;
    response.status = S_OK;
    response.width = request.width;
    response.height = request.height;
    RETURN_HR_IF(E_FAIL, !writeExact(out, &response, sizeof(response)) || !writeExact(out, bgra.data(), bgra.size()));
    return S_OK;
}
CATCH_RETURN()

} // namespace

int wmain()
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    HeapSetInformation(nullptr, HeapEnableTerminationOnCorruption, nullptr, 0);
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (in == nullptr || in == INVALID_HANDLE_VALUE || out == nullptr || out == INVALID_HANDLE_VALUE)
    {
        return 2;
    }
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(hr))
    {
        hr = serve(in, out);
    }
    if (FAILED(hr))
    {
        ResponseHeader response;
        response.status = hr;
        (void)writeExact(out, &response, sizeof(response));
        return 1;
    }
    return 0;
}

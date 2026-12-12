// pro_dump — test tool (never installed): decodes a file through a module DLL loaded unregistered
// (DllGetClassObject, like wickitprobe --dll) and writes the frame in its native pixel format, so
// that the tests can compare exact float / half / 16-bit values (a PNG would clip HDR values).
//
//   pro_dump <module.dll> {decoder-clsid} <input> <output.bin> [--frame <n>]
//
// Output: "WICKDUMP", then little-endian uint32 width, height, format (0 BGRA8, 1 RGBA16,
// 2 RGBA half, 3 RGBA float), bytes per pixel, then the rows top-down without padding.
// Exit codes: 0 success, 1 usage, 2 decoding failure, 3 output failure.

#include <windows.h>
#include <shlwapi.h>
#include <wincodec.h>

#include <cstdio>
#include <cstring>
#include <print>
#include <string>
#include <vector>

#include <wil/com.h>
#include <wil/resource.h>
#include <wil/result.h>

#include "wickit/core/text.h"

namespace
{

struct Failure
{
    const char* step;
    HRESULT hr;
    int code;
};

void check(HRESULT hr, const char* step, int code = 2)
{
    if (FAILED(hr))
    {
        throw Failure{step, hr, code};
    }
}

int run(int argc, wchar_t** argv)
{
    if (argc != 5 && argc != 7)
    {
        std::println(stderr, "usage: pro_dump <module.dll> {{clsid}} <input> <output.bin> [--frame <n>]");
        return 1;
    }
    CLSID clsid{};
    if (!wickit::guidFromString(argv[2], clsid))
    {
        std::println(stderr, "error: invalid CLSID");
        return 1;
    }
    UINT frameIndex = 0;
    if (argc == 7)
    {
        if (std::wstring_view(argv[5]) != L"--frame")
        {
            return 1;
        }
        frameIndex = static_cast<UINT>(wcstoul(argv[6], nullptr, 10));
    }

    const auto com = wil::CoInitializeEx(COINIT_MULTITHREADED);
    wil::unique_hmodule module(LoadLibraryExW(argv[1], nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                                                                    LOAD_LIBRARY_SEARCH_SYSTEM32 |
                                                                    LOAD_LIBRARY_SEARCH_DEFAULT_DIRS));
    check(module ? S_OK : HRESULT_FROM_WIN32(GetLastError()), "LoadLibraryExW");
    using GetClassObjectFn = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**);
    const auto getClassObject = reinterpret_cast<GetClassObjectFn>(GetProcAddress(module.get(), "DllGetClassObject"));
    check(getClassObject ? S_OK : E_NOINTERFACE, "GetProcAddress");

    wil::com_ptr<IStream> stream;
    check(SHCreateStreamOnFileEx(argv[3], STGM_READ | STGM_SHARE_DENY_WRITE, FILE_ATTRIBUTE_NORMAL, FALSE, nullptr,
                                 &stream),
          "open input");
    wil::com_ptr<IClassFactory> factory;
    check(getClassObject(clsid, IID_PPV_ARGS(&factory)), "DllGetClassObject");
    wil::com_ptr<IWICBitmapDecoder> decoder;
    check(factory->CreateInstance(nullptr, IID_PPV_ARGS(&decoder)), "CreateInstance");
    check(decoder->Initialize(stream.get(), WICDecodeMetadataCacheOnDemand), "Initialize");
    wil::com_ptr<IWICBitmapFrameDecode> frame;
    check(decoder->GetFrame(frameIndex, &frame), "GetFrame");

    UINT width = 0;
    UINT height = 0;
    check(frame->GetSize(&width, &height), "GetSize");
    WICPixelFormatGUID format{};
    check(frame->GetPixelFormat(&format), "GetPixelFormat");
    uint32_t code = 0;
    uint32_t bpp = 0;
    if (format == GUID_WICPixelFormat32bppBGRA)
    {
        code = 0;
        bpp = 4;
    }
    else if (format == GUID_WICPixelFormat64bppRGBA)
    {
        code = 1;
        bpp = 8;
    }
    else if (format == GUID_WICPixelFormat64bppRGBAHalf)
    {
        code = 2;
        bpp = 8;
    }
    else if (format == GUID_WICPixelFormat128bppRGBAFloat)
    {
        code = 3;
        bpp = 16;
    }
    else
    {
        check(WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT, "pixel format");
    }
    const size_t stride = static_cast<size_t>(width) * bpp;
    std::vector<BYTE> pixels(stride * height);
    check(frame->CopyPixels(nullptr, static_cast<UINT>(stride), static_cast<UINT>(pixels.size()), pixels.data()),
          "CopyPixels");

    FILE* out = nullptr;
    if (_wfopen_s(&out, argv[4], L"wb") != 0 || out == nullptr)
    {
        check(E_ACCESSDENIED, "open output", 3);
    }
    const uint32_t header[4] = {width, height, code, bpp};
    bool ok = std::fwrite("WICKDUMP", 1, 8, out) == 8;
    ok = ok && std::fwrite(header, sizeof(header), 1, out) == 1;
    ok = ok && std::fwrite(pixels.data(), 1, pixels.size(), out) == pixels.size();
    ok = (std::fclose(out) == 0) && ok;
    check(ok ? S_OK : E_FAIL, "write output", 3);
    std::println("{}x{} format {}", width, height, code);
    return 0;
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    try
    {
        return run(argc, argv);
    }
    catch (const Failure& f)
    {
        std::println(stderr, "error: {} failed: {}", f.step, wickit::hresultToString(f.hr));
        return f.code;
    }
    catch (const std::exception& e)
    {
        std::println(stderr, "error: {}", e.what());
        return 2;
    }
}

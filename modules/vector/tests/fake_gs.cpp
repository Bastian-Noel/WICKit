// Stand-in for gswin64c.exe in the unit tests (test_vector_ps): checks the command line and the
// environment vector_worker.exe gives Ghostscript, reads the drawing from standard input and
// writes a PNG on standard output like the pngalpha device. Behaviour chosen by markers in the
// input:
//   wickit-fake-hang     never returns (the worker must be killed at the deadline)
//   wickit-fake-fail     exits with code 1 and writes nothing
//   wickit-fake-garbage  writes bytes that are not a PNG
//   wickit-fake-spawn    tries to start another process (refused by the job's process limit)
//   wickit-fake-alloc    commits 2 GiB (refused by the job's memory limit)
//   otherwise          a W x H PNG (from -g) filled with opaque red, alpha 0 in the left column.
// Exit code 3 when a required argument is missing or GS_OPTIONS reached the environment.

#include <windows.h>
#include <shlwapi.h>
#include <wincodec.h>

#include <cstdio>
#include <cwchar>
#include <io.h>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <vector>

#include <wil/com.h>
#include <wil/result.h>

int wmain(int argc, wchar_t** argv)
try
{
    std::wstring all;
    unsigned w = 0;
    unsigned h = 0;
    for (int i = 1; i < argc; ++i)
    {
        all += std::wstring(argv[i]) + L"\n";
        const std::wstring_view arg(argv[i]);
        if (arg.starts_with(L"-g"))
        {
            wchar_t* end = nullptr;
            w = static_cast<unsigned>(std::wcstoul(arg.data() + 2, &end, 10));
            h = (end != nullptr && *end == L'x') ? static_cast<unsigned>(std::wcstoul(end + 1, nullptr, 10)) : 0;
        }
    }
    for (const wchar_t* required : {L"-dSAFER\n", L"-dBATCH\n", L"-dNOPAUSE\n", L"-sOutputFile=%stdout\n",
                                    L"-sstdout=%stderr\n", L"-sDEVICE=pngalpha\n", L"-sBandListStorage=memory\n"})
    {
        if (all.find(required) == std::wstring::npos)
        {
            return 3;
        }
    }
    if (GetEnvironmentVariableW(L"GS_OPTIONS", nullptr, 0) != 0 || w == 0 || h == 0 || w > 4096 || h > 4096)
    {
        return 3;
    }

    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    std::string input;
    char buffer[65536];
    size_t n = 0;
    while ((n = std::fread(buffer, 1, sizeof(buffer), stdin)) > 0)
    {
        input.append(buffer, n);
    }
    if (input.find("wickit-fake-hang") != std::string::npos)
    {
        for (;;)
        {
            Sleep(1000);
        }
    }
    if (input.find("wickit-fake-fail") != std::string::npos)
    {
        return 1;
    }
    if (input.find("wickit-fake-garbage") != std::string::npos)
    {
        std::fputs("this is not a PNG file at all", stdout);
        return 0;
    }
    if (input.find("wickit-fake-spawn") != std::string::npos)
    {
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        wchar_t cmd[] = L"cmd.exe /c exit 0";
        if (CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return 4; // the job should have refused it
        }
    }
    if (input.find("wickit-fake-alloc") != std::string::npos)
    {
        void* p = VirtualAlloc(nullptr, 2ull << 30, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (p != nullptr)
        {
            return 5; // the job should have refused it
        }
    }

    auto co = wil::CoInitializeEx(COINIT_MULTITHREADED);
    auto factory = wil::CoCreateInstance<IWICImagingFactory>(CLSID_WICImagingFactory);
    std::vector<BYTE> pixels(size_t{w} * h * 4);
    for (size_t y = 0; y < h; ++y)
    {
        for (size_t x = 0; x < w; ++x)
        {
            BYTE* p = pixels.data() + (y * w + x) * 4;
            p[0] = 0;
            p[1] = 0;
            p[2] = 255;
            p[3] = x == 0 ? 0 : 255;
        }
    }
    wil::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(nullptr, 0));
    wil::com_ptr<IWICBitmapEncoder> encoder;
    THROW_IF_FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder));
    THROW_IF_FAILED(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache));
    wil::com_ptr<IWICBitmapFrameEncode> frame;
    THROW_IF_FAILED(encoder->CreateNewFrame(&frame, nullptr));
    THROW_IF_FAILED(frame->Initialize(nullptr));
    THROW_IF_FAILED(frame->SetSize(w, h));
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    THROW_IF_FAILED(frame->SetPixelFormat(&format));
    THROW_IF_FAILED(frame->WritePixels(h, w * 4, static_cast<UINT>(pixels.size()), pixels.data()));
    THROW_IF_FAILED(frame->Commit());
    THROW_IF_FAILED(encoder->Commit());
    STATSTG stat{};
    THROW_IF_FAILED(stream->Stat(&stat, STATFLAG_NONAME));
    THROW_IF_FAILED(stream->Seek(LARGE_INTEGER{}, STREAM_SEEK_SET, nullptr));
    std::vector<char> png(static_cast<size_t>(stat.cbSize.QuadPart));
    ULONG got = 0;
    THROW_IF_FAILED(stream->Read(png.data(), static_cast<ULONG>(png.size()), &got));
    std::fwrite(png.data(), 1, got, stdout);
    std::fflush(stdout);
    return 0;
}
catch (...)
{
    return 2;
}

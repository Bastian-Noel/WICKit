// wickitconvert — windowless front end of `wickit convert`, run by the Explorer context menu verbs
// (docs/WINDOWS_INTEGRATION.md §6.5):
//   wickitconvert --to png|jpeg [--quality N] [--silent] <file>...
// Nothing is shown when everything works; a message box lists the files that could not be converted
// (--silent: exit code only, for the tests). Exit code: 0 all converted, 1 at least one failed, 2 bad arguments.
#include <windows.h>
#include <shellapi.h>
#include <wincodec.h>

#include <format>
#include <string>
#include <vector>

#include <wil/com.h>
#include <wil/resource.h>

#include "convert.h"

namespace
{

bool french()
{
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_FRENCH;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    int argc = 0;
    wil::unique_hlocal_ptr<PWSTR[]> argv(CommandLineToArgvW(GetCommandLineW(), &argc));
    if (!argv)
    {
        return 2;
    }
    wickit::cli::ConvertOptions options;
    bool haveTarget = false;
    bool silent = false;
    std::vector<std::filesystem::path> files;
    for (int i = 1; i < argc; ++i)
    {
        const std::wstring a = argv[i];
        if (a == L"--silent")
        {
            silent = true;
        }
        else if (a == L"--to" && i + 1 < argc)
        {
            const std::wstring v = argv[++i];
            haveTarget = v == L"png" || v == L"jpeg";
            options.target = v == L"jpeg" ? wickit::cli::ConvertTarget::Jpeg : wickit::cli::ConvertTarget::Png;
        }
        else if (a == L"--quality" && i + 1 < argc)
        {
            options.quality = std::clamp(_wtoi(argv[++i]), 1, 100);
        }
        else if (a.starts_with(L"--"))
        {
            return 2;
        }
        else
        {
            files.emplace_back(a);
        }
    }
    if (!haveTarget || files.empty())
    {
        return 2;
    }

    const auto com = wil::CoInitializeEx_failfast(COINIT_MULTITHREADED);
    wil::com_ptr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
    {
        return 1;
    }
    std::wstring problems;
    for (const auto& file : files)
    {
        wickit::cli::ConvertReport report;
        if (const HRESULT hr = wickit::cli::convertFile(factory.get(), file, options, report); FAILED(hr))
        {
            problems += std::format(L"{} (0x{:08X})\n", file.filename().wstring(), static_cast<unsigned>(hr));
        }
    }
    if (problems.empty())
    {
        return 0;
    }
    if (!silent)
    {
        const std::wstring text = (french() ? L"Ces fichiers n'ont pas pu être convertis :\n\n"
                                            : L"These files could not be converted:\n\n") + problems;
        MessageBoxW(nullptr, text.c_str(), L"WICKit", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
    }
    return 1;
}

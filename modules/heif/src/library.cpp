// libheif loading shared by the img_heif backends.

#include "library.h"

#include <wincodec.h>

#include <libheif/heif.h>
#include <libheif/heif_plugin.h>

#include <mutex>
#include <string>

#include "wickit/core/side_by_side.h"

namespace wickit::heif
{
namespace
{

struct Library
{
    HRESULT status = E_UNEXPECTED;
    const heif_decoder_plugin* hevc = nullptr;
};

Library g_library;

// Keeps `plugin` as the HEVC decoder if it decodes HEVC with a higher priority than the current one.
void considerHevcPlugin(const heif_plugin_info* info) noexcept
{
    if (info == nullptr || info->type != heif_plugin_type_decoder || info->plugin == nullptr)
    {
        return;
    }
    const auto* plugin = static_cast<const heif_decoder_plugin*>(info->plugin);
    // new_decoder2, push_data2, flush_data and decode_next_image2 appeared with plugin API 5.
    if (plugin->plugin_api_version < 5 || plugin->does_support_format == nullptr || plugin->new_decoder2 == nullptr ||
        plugin->free_decoder == nullptr || plugin->push_data2 == nullptr || plugin->flush_data == nullptr ||
        plugin->decode_next_image2 == nullptr)
    {
        return;
    }
    const int priority = plugin->does_support_format(heif_compression_HEVC);
    if (priority <= 0)
    {
        return;
    }
    if (g_library.hevc == nullptr || priority > g_library.hevc->does_support_format(heif_compression_HEVC))
    {
        g_library.hevc = plugin;
    }
}

} // namespace

// Never undone: heif.dll stays loaded with the module (heif_deinit at DLL unload would race with
// other threads still inside libheif).
HRESULT initLibrary() noexcept
{
    static std::once_flag once;
    try
    {
        std::call_once(once, [] {
            if (loadSideBySide(L"heif.dll") == nullptr)
            {
                g_library.status = WINCODEC_ERR_COMPONENTINITIALIZEFAILURE;
                return;
            }
            if (heif_init(nullptr).code != heif_error_Ok)
            {
                g_library.status = WINCODEC_ERR_COMPONENTINITIALIZEFAILURE;
                return;
            }
            // heif_load_plugin() uses LoadLibraryA: pass the full path in the ANSI code page and
            // refuse a folder that cannot be represented in it.
            const std::wstring folder = thisModuleFolder();
            for (const wchar_t* plugin : {L"heif-dav1d.dll", L"heif-ffmpegdec.dll"})
            {
                const std::wstring path = folder + plugin;
                BOOL lossy = FALSE;
                const int n = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, path.c_str(), -1, nullptr, 0, nullptr, &lossy);
                if (n <= 0 || lossy)
                {
                    continue;
                }
                std::string ansi(static_cast<size_t>(n), '\0');
                WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, path.c_str(), -1, ansi.data(), n, nullptr, &lossy);
                if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES)
                {
                    const heif_plugin_info* info = nullptr;
                    // A missing codec shows up at decode time.
                    if (heif_load_plugin(ansi.c_str(), &info).code == heif_error_Ok)
                    {
                        considerHevcPlugin(info);
                    }
                }
            }
            g_library.status = S_OK;
        });
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return g_library.status;
}

const heif_decoder_plugin* hevcDecoderPlugin() noexcept
{
    return g_library.hevc;
}

} // namespace wickit::heif

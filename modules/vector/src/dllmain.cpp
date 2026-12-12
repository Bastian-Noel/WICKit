// img_vector.dll entry points: SVG/SVGZ (resvg), AI (PDFium; PostScript AI through Ghostscript),
// EPS (Ghostscript in vector_worker.exe). formats.toml requires_any / requires_external decide which
// of them can be registered on a machine.

#include <windows.h>

#include <array>

#include "vector/backends.h"
#include "wickit/core/com_module.h"
#include "wickit/core/self_registration.h"
#include "wickit/core/wic_decoder.h"
#include "wickit/formats_generated.h"

namespace
{

using wickit::DecoderDescription;
namespace formats = wickit::formats;

constexpr const formats::Format& format(std::string_view id)
{
    // A missing id is a compile error (formats::find returns nullptr in a constant expression).
    return *formats::find(id);
}

constexpr DecoderDescription kSvg{&format("svg").clsid, &format("svg").container, &wickit::vector::createSvgBackend};
constexpr DecoderDescription kEps{&format("eps").clsid, &format("eps").container, &wickit::vector::createEpsBackend};
constexpr DecoderDescription kAi{&format("ai").clsid, &format("ai").container, &wickit::vector::createAiBackend};

constexpr std::array kClasses{
    wickit::com::ClassEntry{kSvg.clsid, &wickit::createDecoder<kSvg>},
    wickit::com::ClassEntry{kEps.clsid, &wickit::createDecoder<kEps>},
    wickit::com::ClassEntry{kAi.clsid, &wickit::createDecoder<kAi>},
};

} // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) noexcept
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void** object)
{
    return wickit::com::getClassObject(kClasses, clsid, riid, object);
}

STDAPI DllCanUnloadNow()
{
    return wickit::com::canUnloadNow();
}

HMODULE thisModule() noexcept
{
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&thisModule), &module);
    return module;
}

// Writes the real machine (HKLM): used by the installer and regsvr32, never by the tests,
// which go through `wickit install --test-root` (docs/DECISIONS.md).
STDAPI DllRegisterServer()
{
    return wickit::registration::registerModule("vector", thisModule());
}

STDAPI DllUnregisterServer()
{
    return wickit::registration::unregisterModule("vector", thisModule());
}

// img_vector.dll entry points: SVG/SVGZ (resvg), AI (PDFium; PostScript AI through Ghostscript),
// EPS (Ghostscript in vector_worker.exe). formats.toml requires_any / requires_external decide which
// of them can be registered on a machine.

#include <windows.h>

#include <array>

#include "vector/backends.h"
#include "omni/core/com_module.h"
#include "omni/core/self_registration.h"
#include "omni/core/wic_decoder.h"
#include "omni/formats_generated.h"

namespace
{

using omni::DecoderDescription;
namespace formats = omni::formats;

constexpr const formats::Format& format(std::string_view id)
{
    // A missing id is a compile error (formats::find returns nullptr in a constant expression).
    return *formats::find(id);
}

constexpr DecoderDescription kSvg{&format("svg").clsid, &format("svg").container, &omni::vector::createSvgBackend};
constexpr DecoderDescription kEps{&format("eps").clsid, &format("eps").container, &omni::vector::createEpsBackend};
constexpr DecoderDescription kAi{&format("ai").clsid, &format("ai").container, &omni::vector::createAiBackend};

constexpr std::array kClasses{
    omni::com::ClassEntry{kSvg.clsid, &omni::createDecoder<kSvg>},
    omni::com::ClassEntry{kEps.clsid, &omni::createDecoder<kEps>},
    omni::com::ClassEntry{kAi.clsid, &omni::createDecoder<kAi>},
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
    return omni::com::getClassObject(kClasses, clsid, riid, object);
}

STDAPI DllCanUnloadNow()
{
    return omni::com::canUnloadNow();
}

HMODULE thisModule() noexcept
{
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&thisModule), &module);
    return module;
}

// Writes the real machine (HKLM): used by the installer and regsvr32, never by the tests,
// which go through `omnicodec install --test-root` (docs/DECISIONS.md).
STDAPI DllRegisterServer()
{
    return omni::registration::registerModule("vector", thisModule());
}

STDAPI DllUnregisterServer()
{
    return omni::registration::unregisterModule("vector", thisModule());
}

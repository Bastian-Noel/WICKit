// img_web.dll entry points.

#include <windows.h>

#include <array>

#include "web/backends.h"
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

constexpr DecoderDescription kWebp{&format("webp").clsid, &format("webp").container, &wickit::web::createWebpBackend};
constexpr DecoderDescription kJxl{&format("jxl").clsid, &format("jxl").container, &wickit::web::createJxlBackend};
constexpr DecoderDescription kFlif{&format("flif").clsid, &format("flif").container, &wickit::web::createFlifBackend};

constexpr std::array kClasses{
    wickit::com::ClassEntry{kWebp.clsid, &wickit::createDecoder<kWebp>},
    wickit::com::ClassEntry{kJxl.clsid, &wickit::createDecoder<kJxl>},
    wickit::com::ClassEntry{kFlif.clsid, &wickit::createDecoder<kFlif>},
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
    return wickit::registration::registerModule("web", thisModule());
}

STDAPI DllUnregisterServer()
{
    return wickit::registration::unregisterModule("web", thisModule());
}

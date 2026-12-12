// img_layers.dll entry points.

#include <windows.h>

#include <array>

#include "layers/backends.h"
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

constexpr DecoderDescription kPsd{&format("psd").clsid, &format("psd").container, &wickit::layers::createPsdBackend};
constexpr DecoderDescription kOra{&format("ora").clsid, &format("ora").container, &wickit::layers::createOraBackend};
constexpr DecoderDescription kKra{&format("kra").clsid, &format("kra").container, &wickit::layers::createKraBackend};
constexpr DecoderDescription kXcf{&format("xcf").clsid, &format("xcf").container, &wickit::layers::createXcfBackend};

constexpr std::array kClasses{
    wickit::com::ClassEntry{kPsd.clsid, &wickit::createDecoder<kPsd>},
    wickit::com::ClassEntry{kOra.clsid, &wickit::createDecoder<kOra>},
    wickit::com::ClassEntry{kKra.clsid, &wickit::createDecoder<kKra>},
    wickit::com::ClassEntry{kXcf.clsid, &wickit::createDecoder<kXcf>},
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
    return wickit::registration::registerModule("layers", thisModule());
}

STDAPI DllUnregisterServer()
{
    return wickit::registration::unregisterModule("layers", thisModule());
}

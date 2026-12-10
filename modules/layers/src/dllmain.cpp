// img_layers.dll entry points.

#include <windows.h>

#include <array>

#include "layers/backends.h"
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

constexpr DecoderDescription kPsd{&format("psd").clsid, &format("psd").container, &omni::layers::createPsdBackend};
constexpr DecoderDescription kOra{&format("ora").clsid, &format("ora").container, &omni::layers::createOraBackend};
constexpr DecoderDescription kKra{&format("kra").clsid, &format("kra").container, &omni::layers::createKraBackend};
constexpr DecoderDescription kXcf{&format("xcf").clsid, &format("xcf").container, &omni::layers::createXcfBackend};

constexpr std::array kClasses{
    omni::com::ClassEntry{kPsd.clsid, &omni::createDecoder<kPsd>},
    omni::com::ClassEntry{kOra.clsid, &omni::createDecoder<kOra>},
    omni::com::ClassEntry{kKra.clsid, &omni::createDecoder<kKra>},
    omni::com::ClassEntry{kXcf.clsid, &omni::createDecoder<kXcf>},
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
    return omni::registration::registerModule("layers", thisModule());
}

STDAPI DllUnregisterServer()
{
    return omni::registration::unregisterModule("layers", thisModule());
}

// img_legacy.dll entry points.

#include <windows.h>

#include <array>

#include "legacy/backends.h"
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

// One decoder (CLSID) per formats.toml entry; the PNM family shares one backend.
constexpr DecoderDescription kPbm{&format("pbm").clsid, &format("pbm").container, &wickit::legacy::createPnmBackend};
constexpr DecoderDescription kPgm{&format("pgm").clsid, &format("pgm").container, &wickit::legacy::createPnmBackend};
constexpr DecoderDescription kPpm{&format("ppm").clsid, &format("ppm").container, &wickit::legacy::createPnmBackend};
constexpr DecoderDescription kPam{&format("pam").clsid, &format("pam").container, &wickit::legacy::createPnmBackend};
constexpr DecoderDescription kTga{&format("tga").clsid, &format("tga").container, &wickit::legacy::createTgaBackend};
constexpr DecoderDescription kPcx{&format("pcx").clsid, &format("pcx").container, &wickit::legacy::createPcxBackend};
constexpr DecoderDescription kXpm{&format("xpm").clsid, &format("xpm").container, &wickit::legacy::createXpmBackend};

constexpr std::array kClasses{
    wickit::com::ClassEntry{kPbm.clsid, &wickit::createDecoder<kPbm>},
    wickit::com::ClassEntry{kPgm.clsid, &wickit::createDecoder<kPgm>},
    wickit::com::ClassEntry{kPpm.clsid, &wickit::createDecoder<kPpm>},
    wickit::com::ClassEntry{kPam.clsid, &wickit::createDecoder<kPam>},
    wickit::com::ClassEntry{kTga.clsid, &wickit::createDecoder<kTga>},
    wickit::com::ClassEntry{kPcx.clsid, &wickit::createDecoder<kPcx>},
    wickit::com::ClassEntry{kXpm.clsid, &wickit::createDecoder<kXpm>},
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
    return wickit::registration::registerModule("legacy", thisModule());
}

STDAPI DllUnregisterServer()
{
    return wickit::registration::unregisterModule("legacy", thisModule());
}

// img_legacy.dll entry points.

#include <windows.h>

#include <array>

#include "legacy/backends.h"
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

// One decoder (CLSID) per formats.toml entry; the PNM family shares one backend.
constexpr DecoderDescription kPbm{&format("pbm").clsid, &format("pbm").container, &omni::legacy::createPnmBackend};
constexpr DecoderDescription kPgm{&format("pgm").clsid, &format("pgm").container, &omni::legacy::createPnmBackend};
constexpr DecoderDescription kPpm{&format("ppm").clsid, &format("ppm").container, &omni::legacy::createPnmBackend};
constexpr DecoderDescription kPam{&format("pam").clsid, &format("pam").container, &omni::legacy::createPnmBackend};
constexpr DecoderDescription kTga{&format("tga").clsid, &format("tga").container, &omni::legacy::createTgaBackend};
constexpr DecoderDescription kPcx{&format("pcx").clsid, &format("pcx").container, &omni::legacy::createPcxBackend};
constexpr DecoderDescription kXpm{&format("xpm").clsid, &format("xpm").container, &omni::legacy::createXpmBackend};

constexpr std::array kClasses{
    omni::com::ClassEntry{kPbm.clsid, &omni::createDecoder<kPbm>},
    omni::com::ClassEntry{kPgm.clsid, &omni::createDecoder<kPgm>},
    omni::com::ClassEntry{kPpm.clsid, &omni::createDecoder<kPpm>},
    omni::com::ClassEntry{kPam.clsid, &omni::createDecoder<kPam>},
    omni::com::ClassEntry{kTga.clsid, &omni::createDecoder<kTga>},
    omni::com::ClassEntry{kPcx.clsid, &omni::createDecoder<kPcx>},
    omni::com::ClassEntry{kXpm.clsid, &omni::createDecoder<kXpm>},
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
    return omni::registration::registerModule("legacy", thisModule());
}

STDAPI DllUnregisterServer()
{
    return omni::registration::unregisterModule("legacy", thisModule());
}

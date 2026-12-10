// img_heif.dll entry points.

#include <windows.h>

#include <array>

#include "heif/backends.h"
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

constexpr DecoderDescription kHeic{&format("heic").clsid, &format("heic").container, &omni::heif::createHeifBackend};
constexpr DecoderDescription kHeif{&format("heif").clsid, &format("heif").container, &omni::heif::createHeifBackend};
constexpr DecoderDescription kAvif{&format("avif").clsid, &format("avif").container, &omni::heif::createHeifBackend};
constexpr DecoderDescription kBpg{&format("bpg").clsid, &format("bpg").container, &omni::heif::createBpgBackend};

constexpr std::array kClasses{
    omni::com::ClassEntry{kHeic.clsid, &omni::createDecoder<kHeic>},
    omni::com::ClassEntry{kHeif.clsid, &omni::createDecoder<kHeif>},
    omni::com::ClassEntry{kAvif.clsid, &omni::createDecoder<kAvif>},
    omni::com::ClassEntry{kBpg.clsid, &omni::createDecoder<kBpg>},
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
    return omni::registration::registerModule("heif", thisModule());
}

STDAPI DllUnregisterServer()
{
    return omni::registration::unregisterModule("heif", thisModule());
}

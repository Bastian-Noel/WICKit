// img_heif.dll entry points.

#include <windows.h>

#include <array>

#include "heif/backends.h"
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

constexpr DecoderDescription kHeic{&format("heic").clsid, &format("heic").container, &wickit::heif::createHeifBackend};
constexpr DecoderDescription kHeif{&format("heif").clsid, &format("heif").container, &wickit::heif::createHeifBackend};
constexpr DecoderDescription kAvif{&format("avif").clsid, &format("avif").container, &wickit::heif::createHeifBackend};
constexpr DecoderDescription kBpg{&format("bpg").clsid, &format("bpg").container, &wickit::heif::createBpgBackend};

constexpr std::array kClasses{
    wickit::com::ClassEntry{kHeic.clsid, &wickit::createDecoder<kHeic>},
    wickit::com::ClassEntry{kHeif.clsid, &wickit::createDecoder<kHeif>},
    wickit::com::ClassEntry{kAvif.clsid, &wickit::createDecoder<kAvif>},
    wickit::com::ClassEntry{kBpg.clsid, &wickit::createDecoder<kBpg>},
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
    return wickit::registration::registerModule("heif", thisModule());
}

STDAPI DllUnregisterServer()
{
    return wickit::registration::unregisterModule("heif", thisModule());
}

// img_pro.dll entry points.

#include <windows.h>

#include <array>

#include "wickit/core/com_module.h"
#include "wickit/core/self_registration.h"
#include "wickit/core/wic_decoder.h"
#include "wickit/formats_generated.h"
#include "pro/backends.h"

namespace
{

using wickit::DecoderDescription;
namespace formats = wickit::formats;

constexpr const formats::Format& format(std::string_view id)
{
    // A missing id is a compile error (formats::find returns nullptr in a constant expression).
    return *formats::find(id);
}

constexpr DecoderDescription kHdr{&format("hdr").clsid, &format("hdr").container, &wickit::pro::createHdrBackend};

constexpr DecoderDescription kExr{&format("exr").clsid, &format("exr").container, &wickit::pro::createExrBackend};
constexpr DecoderDescription kJp2{&format("jp2").clsid, &format("jp2").container, &wickit::pro::createJp2Backend};
constexpr DecoderDescription kJ2k{&format("j2k").clsid, &format("j2k").container, &wickit::pro::createJ2kBackend};
constexpr DecoderDescription kDpx{&format("dpx").clsid, &format("dpx").container, &wickit::pro::createDpxBackend};

constexpr std::array kClasses{
    wickit::com::ClassEntry{kDpx.clsid, &wickit::createDecoder<kDpx>},
    wickit::com::ClassEntry{kJp2.clsid, &wickit::createDecoder<kJp2>},
    wickit::com::ClassEntry{kJ2k.clsid, &wickit::createDecoder<kJ2k>},
    wickit::com::ClassEntry{kExr.clsid, &wickit::createDecoder<kExr>},
    wickit::com::ClassEntry{kHdr.clsid, &wickit::createDecoder<kHdr>},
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
    return wickit::registration::registerModule("pro", thisModule());
}

STDAPI DllUnregisterServer()
{
    return wickit::registration::unregisterModule("pro", thisModule());
}

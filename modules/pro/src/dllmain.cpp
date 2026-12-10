// img_pro.dll entry points.

#include <windows.h>

#include <array>

#include "omni/core/com_module.h"
#include "omni/core/self_registration.h"
#include "omni/core/wic_decoder.h"
#include "omni/formats_generated.h"
#include "pro/backends.h"

namespace
{

using omni::DecoderDescription;
namespace formats = omni::formats;

constexpr const formats::Format& format(std::string_view id)
{
    // A missing id is a compile error (formats::find returns nullptr in a constant expression).
    return *formats::find(id);
}

constexpr DecoderDescription kHdr{&format("hdr").clsid, &format("hdr").container, &omni::pro::createHdrBackend};

constexpr DecoderDescription kExr{&format("exr").clsid, &format("exr").container, &omni::pro::createExrBackend};
constexpr DecoderDescription kJp2{&format("jp2").clsid, &format("jp2").container, &omni::pro::createJp2Backend};
constexpr DecoderDescription kJ2k{&format("j2k").clsid, &format("j2k").container, &omni::pro::createJ2kBackend};
constexpr DecoderDescription kDpx{&format("dpx").clsid, &format("dpx").container, &omni::pro::createDpxBackend};

constexpr std::array kClasses{
    omni::com::ClassEntry{kDpx.clsid, &omni::createDecoder<kDpx>},
    omni::com::ClassEntry{kJp2.clsid, &omni::createDecoder<kJp2>},
    omni::com::ClassEntry{kJ2k.clsid, &omni::createDecoder<kJ2k>},
    omni::com::ClassEntry{kExr.clsid, &omni::createDecoder<kExr>},
    omni::com::ClassEntry{kHdr.clsid, &omni::createDecoder<kHdr>},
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
    return omni::registration::registerModule("pro", thisModule());
}

STDAPI DllUnregisterServer()
{
    return omni::registration::unregisterModule("pro", thisModule());
}

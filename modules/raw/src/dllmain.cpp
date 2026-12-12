// img_raw.dll entry points.

#include <windows.h>

#include <array>

#include "omni/core/com_module.h"
#include "omni/core/self_registration.h"
#include "omni/core/wic_decoder.h"
#include "omni/formats_generated.h"
#include "raw/backends.h"

namespace
{

using omni::DecoderDescription;
using omni::raw::RawFamily;
using omni::raw::createRawBackendFor;
namespace formats = omni::formats;

constexpr const formats::Format& format(std::string_view id)
{
    // A missing id is a compile error (formats::find returns nullptr in a constant expression).
    return *formats::find(id);
}

template <RawFamily Family> constexpr DecoderDescription describe(std::string_view id)
{
    return DecoderDescription{&format(id).clsid, &format(id).container, &createRawBackendFor<Family>};
}

constexpr DecoderDescription kCanon = describe<RawFamily::Canon>("raw_canon");
constexpr DecoderDescription kNikon = describe<RawFamily::Nikon>("raw_nikon");
constexpr DecoderDescription kSony = describe<RawFamily::Sony>("raw_sony");
constexpr DecoderDescription kOlympus = describe<RawFamily::Olympus>("raw_olympus");
constexpr DecoderDescription kFuji = describe<RawFamily::Fujifilm>("raw_fuji");
constexpr DecoderDescription kDng = describe<RawFamily::Dng>("raw_dng");
constexpr DecoderDescription kPanasonic = describe<RawFamily::Panasonic>("raw_panasonic");
constexpr DecoderDescription kPentax = describe<RawFamily::Pentax>("raw_pentax");
constexpr DecoderDescription kSigma = describe<RawFamily::Sigma>("raw_sigma");
constexpr DecoderDescription kOther = describe<RawFamily::Other>("raw_other");

constexpr std::array kClasses{
    omni::com::ClassEntry{kCanon.clsid, &omni::createDecoder<kCanon>},
    omni::com::ClassEntry{kNikon.clsid, &omni::createDecoder<kNikon>},
    omni::com::ClassEntry{kSony.clsid, &omni::createDecoder<kSony>},
    omni::com::ClassEntry{kOlympus.clsid, &omni::createDecoder<kOlympus>},
    omni::com::ClassEntry{kFuji.clsid, &omni::createDecoder<kFuji>},
    omni::com::ClassEntry{kDng.clsid, &omni::createDecoder<kDng>},
    omni::com::ClassEntry{kPanasonic.clsid, &omni::createDecoder<kPanasonic>},
    omni::com::ClassEntry{kPentax.clsid, &omni::createDecoder<kPentax>},
    omni::com::ClassEntry{kSigma.clsid, &omni::createDecoder<kSigma>},
    omni::com::ClassEntry{kOther.clsid, &omni::createDecoder<kOther>},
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
    return omni::registration::registerModule("raw", thisModule());
}

STDAPI DllUnregisterServer()
{
    return omni::registration::unregisterModule("raw", thisModule());
}

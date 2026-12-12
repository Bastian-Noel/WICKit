// img_raw.dll entry points.

#include <windows.h>

#include <array>

#include "wickit/core/com_module.h"
#include "wickit/core/self_registration.h"
#include "wickit/core/wic_decoder.h"
#include "wickit/formats_generated.h"
#include "raw/backends.h"

namespace
{

using wickit::DecoderDescription;
using wickit::raw::RawFamily;
using wickit::raw::createRawBackendFor;
namespace formats = wickit::formats;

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
    wickit::com::ClassEntry{kCanon.clsid, &wickit::createDecoder<kCanon>},
    wickit::com::ClassEntry{kNikon.clsid, &wickit::createDecoder<kNikon>},
    wickit::com::ClassEntry{kSony.clsid, &wickit::createDecoder<kSony>},
    wickit::com::ClassEntry{kOlympus.clsid, &wickit::createDecoder<kOlympus>},
    wickit::com::ClassEntry{kFuji.clsid, &wickit::createDecoder<kFuji>},
    wickit::com::ClassEntry{kDng.clsid, &wickit::createDecoder<kDng>},
    wickit::com::ClassEntry{kPanasonic.clsid, &wickit::createDecoder<kPanasonic>},
    wickit::com::ClassEntry{kPentax.clsid, &wickit::createDecoder<kPentax>},
    wickit::com::ClassEntry{kSigma.clsid, &wickit::createDecoder<kSigma>},
    wickit::com::ClassEntry{kOther.clsid, &wickit::createDecoder<kOther>},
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
    return wickit::registration::registerModule("raw", thisModule());
}

STDAPI DllUnregisterServer()
{
    return wickit::registration::unregisterModule("raw", thisModule());
}

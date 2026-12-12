// `wickit convert`: decode through WIC (so through our decoders once they are registered) and re-encode with the
// encoders Windows ships (PNG, JPEG). docs/CLI_JSON.md "convert".
//
//  - 8-bit sources go through the WIC format converter; 16-bit and HDR (half/float/fixed, linear scRGB) sources are
//    brought to 8 bits here: 16 -> 8 with rounding, linear -> sRGB transfer curve, values above 1.0 clipped.
//  - The ICC profile is kept (PNG iCCP, JPEG APP2) for integer sources; metadata is copied when the encoder takes it.
//  - Never overwrites: the output name is made unique ("photo.png", "photo (2).png"...), created exclusively.
#pragma once

#include <windows.h>
#include <wincodec.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace wickit::cli
{

enum class ConvertTarget
{
    Png,
    Jpeg,
};

struct ConvertOptions
{
    ConvertTarget target = ConvertTarget::Png;
    std::optional<std::filesystem::path> outDir; // default: the input's folder
    int quality = 90;                            // JPEG, 1..100
    // Tests: decode with this module's decoder instead of the registered one (DllGetClassObject of the DLL).
    std::filesystem::path decoderDll;
    std::optional<GUID> decoderClsid;
};

struct ConvertReport
{
    std::filesystem::path input;
    std::filesystem::path output; // empty when nothing was written
    HRESULT hr = S_OK;
    std::wstring stage;           // what failed ("decode", "encode"...)
    uint32_t width = 0;
    uint32_t height = 0;
    bool iccKept = false;
    std::wstring metadata; // "kept", "partial", "none"
    std::vector<std::wstring> notes; // stable codes: "16bit_to_8bit", "hdr_clipped", "alpha_flattened", "first_frame_only"...
};

// Converts the first frame of `input`. Needs COM initialized. Fills `report` in every case.
HRESULT convertFile(IWICImagingFactory* factory, const std::filesystem::path& input, const ConvertOptions& options,
                    ConvertReport& report) noexcept;

} // namespace wickit::cli

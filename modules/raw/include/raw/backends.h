// Backend of the img_raw module.
#pragma once

#include <cstdint>
#include <memory>

#include "wickit/core/backend.h"

namespace wickit::raw
{

// Brand family served by one decoder CLSID of formats.toml (raw_canon, raw_nikon...).
// LibRaw identifies the camera from the content; open() refuses a file of another family
// (WINCODEC_ERR_UNKNOWNIMAGEFORMAT) so that GetContainerFormat always tells the truth.
// Any DNG belongs to Dng, whatever the camera maker.
enum class RawFamily : uint8_t
{
    Canon,     // CR2, CR3, CRW
    Nikon,     // NEF, NRW
    Sony,      // ARW, SRF, SR2
    Olympus,   // ORF (Olympus, OM Digital)
    Fujifilm,  // RAF
    Dng,       // DNG (any maker)
    Panasonic, // RW2, RWL (Panasonic, non-DNG Leica)
    Pentax,    // PEF (Pentax, non-DNG Ricoh)
    Sigma,     // X3F (Sigma, and the Polaroid cameras that use Foveon sensors)
    Other,     // every other maker (Samsung SRW, Hasselblad 3FR, Phase One IIQ...)
    Any,       // tests and fuzzing only: no family check
};

// Camera RAW through LibRaw: full development (demosaic, camera white balance, sRGB) to
// 8-bit BGRA with the orientation applied; embedded JPEG / bitmap previews as thumbnails.
std::unique_ptr<Backend> createRawBackend(RawFamily family);

template <RawFamily Family> std::unique_ptr<Backend> createRawBackendFor()
{
    return createRawBackend(Family);
}

// No family check (fuzzing, tests).
inline std::unique_ptr<Backend> createAnyRawBackend()
{
    return createRawBackend(RawFamily::Any);
}

} // namespace wickit::raw

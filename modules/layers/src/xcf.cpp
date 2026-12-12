// GIMP XCF: composite of the visible layers (CLAUDE.md §18, "composition des modes courants").
//
// Parser ported from KImageFormats' xcf.cpp (KDE, LGPL-2.1-or-later):
//   SPDX-FileCopyrightText: 2001 lignum Computing Inc. <allen@lignumcomputing.com>
//   SPDX-FileCopyrightText: 2004 Melchior FRANZ <mfranz@kde.org>
// (header and version tag, property lists and their historical length quirks, layer / channel /
// hierarchy / level structures, 64-bit pointers from XCF 11, precisions, RLE tiles), rewritten out of
// Qt onto the bounded StreamReader / ByteReader of `core`. Everything else follows the XCF specification
// (GIMP devel-docs/xcf.txt, 2.10) and the behaviour of GIMP 2.10 / 3.x read from its sources (formulas
// and tables only, no code copied): zlib tiles, layer groups (PROP_ITEM_PATH), layer mode defaults
// (blend space, composite space, composite mode), GIMP 2.10 blend functions and composite modes,
// legacy (GIMP <= 2.8) modes with their own clip formula, linear layer masks.
//
// Rendering differs from KImageFormats on purpose (it composites 8-bit values with QPainter):
// - the canvas is float, linear RGB, straight alpha; every layer is blended in its blend space and
//   composited in its composite space (linear or perceptual = sRGB transfer curve), as GIMP does;
// - layer groups are composited as isolated stacks (their stored pixels are ignored, like GIMP);
// - the image is rendered in horizontal bands: memory does not grow with the image height, and only the
//   tiles that intersect the canvas are read.
// Not rendered (composited as Normal, documented in docs/notes/xcf.md): Dissolve, Color erase, Erase,
// Merge, Split, unknown modes; LAB composite space (linear used); GIMP 3 layer effects (filters).

#include "layers/backends.h"

#include <windows.h>
#include <wincodec.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <wil/result.h>
#include <zlib.h>

#include "wickit/core/byte_reader.h"
#include "wickit/core/exif.h"

namespace wickit::layers
{

namespace
{

constexpr uint32_t kTileSize = 64;
constexpr uint32_t kMaxSide = 524'288;        // GIMP_MAX_IMAGE_SIZE
constexpr uint32_t kMaxVersion = 27;          // GIMP 3.4 (app/xcf/xcf.c, xcf_loaders)
constexpr uint32_t kMaxLayers = 65'536;       // layer pointers read from the image structure
constexpr uint32_t kMaxProperties = 65'536;   // per property list
constexpr uint32_t kMaxPropertyBytes = 64u << 20;
constexpr uint32_t kMaxIccBytes = 16u << 20;
constexpr uint32_t kMaxMetadataBytes = 8u << 20;
constexpr uint32_t kMaxGroupDepth = 64;
constexpr uint64_t kMaxWork = 4'000'000'000;  // layer pixels composited, all layers together
constexpr size_t kBandBudget = 64u << 20;     // bytes of float band buffers

enum Prop : uint32_t
{
    kPropEnd = 0,
    kPropColormap = 1,
    kPropFloatingSelection = 5,
    kPropOpacity = 6,
    kPropMode = 7,
    kPropVisible = 8,
    kPropApplyMask = 11,
    kPropOffsets = 15,
    kPropCompression = 17,
    kPropResolution = 19,
    kPropParasites = 21,
    kPropUserUnit = 24,
    kPropGroupItem = 29,
    kPropItemPath = 30,
    kPropFloatOpacity = 33,
    kPropCompositeMode = 35,
    kPropCompositeSpace = 36,
    kPropBlendSpace = 37,
};

enum ImageType : uint32_t
{
    kRgb = 0,
    kRgba = 1,
    kGray = 2,
    kGraya = 3,
    kIndexed = 4,
    kIndexeda = 5,
};

enum Compression : uint8_t
{
    kNone = 0,
    kRle = 1,
    kZlib = 2,
};

// Layer modes (XCF PROP_MODE, GimpLayerMode).
enum Mode : uint32_t
{
    kNormalLegacy = 0,
    kDissolve = 1,
    kBehindLegacy = 2,
    kMultiplyLegacy = 3,
    kScreenLegacy = 4,
    kOverlayLegacy = 5, // "old broken overlay" = soft light (legacy), GIMP maps it on load
    kDifferenceLegacy = 6,
    kAdditionLegacy = 7,
    kSubtractLegacy = 8,
    kDarkenLegacy = 9,
    kLightenLegacy = 10,
    kHsvHueLegacy = 11,
    kHsvSaturationLegacy = 12,
    kHslColorLegacy = 13,
    kHsvValueLegacy = 14,
    kDivideLegacy = 15,
    kDodgeLegacy = 16,
    kBurnLegacy = 17,
    kHardlightLegacy = 18,
    kSoftlightLegacy = 19,
    kGrainExtractLegacy = 20,
    kGrainMergeLegacy = 21,
    kColorEraseLegacy = 22,
    kOverlay = 23,
    kLchHue = 24,
    kLchChroma = 25,
    kLchColor = 26,
    kLchLightness = 27,
    kNormal = 28,
    kBehind = 29,
    kMultiply = 30,
    kScreen = 31,
    kDifference = 32,
    kAddition = 33,
    kSubtract = 34,
    kDarken = 35,
    kLighten = 36,
    kHsvHue = 37,
    kHsvSaturation = 38,
    kHslColor = 39,
    kHsvValue = 40,
    kDivide = 41,
    kDodge = 42,
    kBurn = 43,
    kHardlight = 44,
    kSoftlight = 45,
    kGrainExtract = 46,
    kGrainMerge = 47,
    kVividLight = 48,
    kPinLight = 49,
    kLinearLight = 50,
    kHardMix = 51,
    kExclusion = 52,
    kLinearBurn = 53,
    kLumaDarken = 54,
    kLumaLighten = 55,
    kLuminance = 56,
    kColorErase = 57,
    kErase = 58,
    kMerge = 59,
    kSplit = 60,
    kPassThrough = 61,
    kModeCount = 62,
};

enum class Space : uint8_t
{
    Linear,
    Perceptual,
    Lab,
};

enum class CompositeMode : uint8_t
{
    Union,
    ClipToBackdrop,
    ClipToLayer,
    Intersection,
};

// GIMP 2.10 defaults per mode (app/operations/layer-modes/gimp-layer-modes.c): blend space, composite
// space and composite mode used when the file says "Auto" or nothing.
struct ModeDefaults
{
    Space blend;
    Space composite;
    CompositeMode compositeMode;
};

constexpr ModeDefaults modeDefaults(uint32_t mode) noexcept
{
    constexpr ModeDefaults legacyUnion{Space::Perceptual, Space::Perceptual, CompositeMode::Union};
    constexpr ModeDefaults legacyClip{Space::Perceptual, Space::Perceptual, CompositeMode::ClipToBackdrop};
    constexpr ModeDefaults linearUnion{Space::Linear, Space::Linear, CompositeMode::Union};
    constexpr ModeDefaults linearClip{Space::Linear, Space::Linear, CompositeMode::ClipToBackdrop};
    constexpr ModeDefaults perceptualClip{Space::Perceptual, Space::Linear, CompositeMode::ClipToBackdrop};
    constexpr ModeDefaults labClip{Space::Lab, Space::Linear, CompositeMode::ClipToBackdrop};
    switch (mode)
    {
    case kNormalLegacy:
    case kDissolve:
    case kBehindLegacy:
        return legacyUnion;
    case kOverlay:
    case kScreen:
    case kDifference:
    case kHsvHue:
    case kHsvSaturation:
    case kHslColor:
    case kHsvValue:
    case kDodge:
    case kBurn:
    case kHardlight:
    case kSoftlight:
    case kGrainExtract:
    case kGrainMerge:
    case kVividLight:
    case kPinLight:
    case kLinearLight:
    case kHardMix:
    case kExclusion:
    case kLinearBurn:
    case kLumaDarken:
    case kLumaLighten:
        return perceptualClip;
    case kLchHue:
    case kLchChroma:
    case kLchColor:
    case kLchLightness:
        return labClip;
    case kMultiply:
    case kAddition:
    case kSubtract:
    case kDarken:
    case kLighten:
    case kDivide:
    case kLuminance:
    case kColorErase:
    case kErase:
    case kSplit:
        return linearClip;
    case kNormal:
    case kBehind:
    case kMerge:
    case kPassThrough:
        return linearUnion;
    default:
        return mode <= kColorEraseLegacy ? legacyClip : linearUnion;
    }
}

constexpr bool isLegacyClipMode(uint32_t mode) noexcept
{
    return mode >= kMultiplyLegacy && mode <= kGrainMergeLegacy;
}

// Modes rendered as Normal (see the file header).
constexpr bool isUnsupportedMode(uint32_t mode) noexcept
{
    return mode == kDissolve || mode == kColorEraseLegacy || mode == kColorErase || mode == kErase ||
           mode == kMerge || mode == kSplit || mode >= kModeCount;
}

// ---------------------------------------------------------------------------------------------------
// Precision

enum class SampleKind : uint8_t
{
    UInt,
    Half,
    Float,
    Double,
};

struct Precision
{
    uint32_t bytes = 1;            // per channel
    SampleKind kind = SampleKind::UInt;
    bool linear = false;           // linear light; otherwise sRGB transfer curve ("gamma", "perceptual")
};

// XCF 7+ precision values (GimpPrecision), including the GIMP 3 "perceptual" ones (x75).
std::optional<Precision> precisionInfo(uint32_t value) noexcept
{
    const uint32_t family = value / 100;
    const uint32_t variant = value % 100;
    if (variant != 0 && variant != 50 && variant != 75)
    {
        return std::nullopt;
    }
    Precision p;
    p.linear = variant == 0;
    switch (family)
    {
    case 1:
        p.bytes = 1;
        break;
    case 2:
        p.bytes = 2;
        break;
    case 3:
        p.bytes = 4;
        break;
    case 5:
        p.bytes = 2;
        p.kind = SampleKind::Half;
        break;
    case 6:
        p.bytes = 4;
        p.kind = SampleKind::Float;
        break;
    case 7:
        p.bytes = 8;
        p.kind = SampleKind::Double;
        break;
    default:
        return std::nullopt;
    }
    return p;
}

// Precision field of the header (KImageFormats readXCFHeader; xcf.txt for XCF 5 and 6).
std::optional<uint32_t> normalizePrecision(uint32_t version, uint32_t raw) noexcept
{
    if (version == 4)
    {
        constexpr std::array<uint32_t, 5> map{150, 250, 300, 500, 600};
        return raw < map.size() ? std::optional<uint32_t>(map[raw]) : std::nullopt;
    }
    if (version == 5 || version == 6)
    {
        switch (raw)
        {
        case 100:
        case 150:
        case 200:
        case 250:
        case 300:
        case 350:
            return raw;
        case 400:
            return 500u;
        case 450:
            return 550u;
        case 500:
            return 600u;
        case 550:
            return 650u;
        default:
            return std::nullopt;
        }
    }
    return raw;
}

float halfToFloat(uint16_t h) noexcept
{
    const uint32_t sign = static_cast<uint32_t>(h & 0x8000u) << 16;
    uint32_t exponent = (h >> 10) & 0x1Fu;
    uint32_t mantissa = h & 0x3FFu;
    uint32_t bits = 0;
    if (exponent == 0)
    {
        if (mantissa == 0)
        {
            bits = sign;
        }
        else
        {
            exponent = 127 - 15 + 1;
            while ((mantissa & 0x400u) == 0)
            {
                mantissa <<= 1;
                --exponent;
            }
            mantissa &= 0x3FFu;
            bits = sign | (exponent << 23) | (mantissa << 13);
        }
    }
    else if (exponent == 31)
    {
        bits = sign | 0x7F800000u | (mantissa << 13);
    }
    else
    {
        bits = sign | ((exponent + 127 - 15) << 23) | (mantissa << 13);
    }
    return std::bit_cast<float>(bits);
}

// Round to nearest even; overflow to infinity, underflow through subnormals.
uint16_t floatToHalf(float f) noexcept
{
    const uint32_t bits = std::bit_cast<uint32_t>(f);
    const uint16_t sign = static_cast<uint16_t>((bits >> 16) & 0x8000u);
    const uint32_t abs = bits & 0x7FFFFFFFu;
    if (abs >= 0x7F800000u)
    {
        return static_cast<uint16_t>(sign | (abs > 0x7F800000u ? 0x7E00u : 0x7C00u));
    }
    if (abs >= 0x477FF000u) // rounds to >= 65520
    {
        return static_cast<uint16_t>(sign | 0x7C00u);
    }
    if (abs < 0x33000001u) // < 2^-25: rounds to zero
    {
        return sign;
    }
    const int32_t exponent = static_cast<int32_t>(abs >> 23) - 127;
    uint32_t mantissa = (abs & 0x7FFFFFu) | 0x800000u;
    int32_t shift = 13;
    uint32_t halfExponent = 0;
    if (exponent < -14)
    {
        shift = 13 + (-14 - exponent);
    }
    else
    {
        halfExponent = static_cast<uint32_t>(exponent + 15);
        mantissa &= 0x7FFFFFu;
    }
    uint32_t value = mantissa >> shift;
    const uint32_t rest = mantissa & ((1u << shift) - 1);
    const uint32_t halfway = 1u << (shift - 1);
    if (rest > halfway || (rest == halfway && (value & 1u)))
    {
        ++value;
    }
    return static_cast<uint16_t>(sign | ((halfExponent << 10) + value));
}

// ---------------------------------------------------------------------------------------------------
// Transfer curve (sRGB), with tables for [0, 1] and the exact formula outside.

float srgbToLinearExact(float v) noexcept
{
    const float a = std::fabs(v);
    const float r = a <= 0.04045f ? a / 12.92f : std::pow((a + 0.055f) / 1.055f, 2.4f);
    return v < 0 ? -r : r;
}

float linearToSrgbExact(float v) noexcept
{
    const float a = std::fabs(v);
    const float r = a <= 0.0031308f ? a * 12.92f : 1.055f * std::pow(a, 1.0f / 2.4f) - 0.055f;
    return v < 0 ? -r : r;
}

class TransferTables
{
  public:
    static const TransferTables& get() noexcept
    {
        static const TransferTables tables;
        return tables;
    }

    float toLinear(float v) const noexcept
    {
        return lookup(m_toLinear, v, &srgbToLinearExact);
    }
    float toSrgb(float v) const noexcept
    {
        return lookup(m_toSrgb, v, &linearToSrgbExact);
    }
    float u8ToLinear(uint8_t v) const noexcept
    {
        return m_u8ToLinear[v];
    }

  private:
    static constexpr size_t kSteps = 4096;

    TransferTables() noexcept
    {
        for (size_t i = 0; i <= kSteps; ++i)
        {
            const float x = static_cast<float>(i) / kSteps;
            m_toLinear[i] = srgbToLinearExact(x);
            m_toSrgb[i] = linearToSrgbExact(x);
        }
        for (size_t i = 0; i < 256; ++i)
        {
            m_u8ToLinear[i] = srgbToLinearExact(static_cast<float>(i) / 255.0f);
        }
    }

    static float lookup(const std::array<float, kSteps + 1>& table, float v, float (*exact)(float)) noexcept
    {
        if (!(v >= 0.0f && v <= 1.0f))
        {
            return exact(v);
        }
        const float position = v * kSteps;
        const auto index = std::min(static_cast<size_t>(position), kSteps - 1);
        const float t = position - static_cast<float>(index);
        return table[index] + (table[index + 1] - table[index]) * t;
    }

    std::array<float, kSteps + 1> m_toLinear{};
    std::array<float, kSteps + 1> m_toSrgb{};
    std::array<float, 256> m_u8ToLinear{};
};

// ---------------------------------------------------------------------------------------------------
// Color models used by the blend functions.

constexpr float kEpsilon = 1e-6f;
constexpr float kSafeDivMax = 1.0f / kEpsilon;

// GIMP's safe_div: 0 when the numerator is (almost) 0, clamped otherwise.
float safeDiv(float a, float b) noexcept
{
    if (std::fabs(a) <= kEpsilon)
    {
        return 0.0f;
    }
    const float r = a / b;
    if (std::isnan(r))
    {
        return 0.0f;
    }
    return std::clamp(r, -kSafeDivMax, kSafeDivMax);
}

// GIMP_RGB_LUMINANCE (GIMP 2.10, sRGB primaries adapted to D50).
float luminance(const float* c) noexcept
{
    return 0.22248840f * c[0] + 0.71690369f * c[1] + 0.06060791f * c[2];
}

struct Hsv
{
    float h, s, v;
};

Hsv rgbToHsv(const float* c) noexcept
{
    const float max = std::max({c[0], c[1], c[2]});
    const float min = std::min({c[0], c[1], c[2]});
    const float delta = max - min;
    Hsv out{0.0f, 0.0f, max};
    if (max > 0.0f)
    {
        out.s = delta / max;
    }
    if (delta > 0.0f)
    {
        float h = 0.0f;
        if (c[0] == max)
        {
            h = (c[1] - c[2]) / delta;
        }
        else if (c[1] == max)
        {
            h = 2.0f + (c[2] - c[0]) / delta;
        }
        else
        {
            h = 4.0f + (c[0] - c[1]) / delta;
        }
        h /= 6.0f;
        if (h < 0.0f)
        {
            h += 1.0f;
        }
        out.h = h;
    }
    return out;
}

void hsvToRgb(const Hsv& hsv, float* c) noexcept
{
    if (hsv.s == 0.0f)
    {
        c[0] = c[1] = c[2] = hsv.v;
        return;
    }
    float h = hsv.h * 6.0f;
    if (h >= 6.0f)
    {
        h = 0.0f;
    }
    const int i = static_cast<int>(h);
    const float f = h - static_cast<float>(i);
    const float p = hsv.v * (1.0f - hsv.s);
    const float q = hsv.v * (1.0f - hsv.s * f);
    const float t = hsv.v * (1.0f - hsv.s * (1.0f - f));
    switch (i)
    {
    case 0:
        c[0] = hsv.v, c[1] = t, c[2] = p;
        break;
    case 1:
        c[0] = q, c[1] = hsv.v, c[2] = p;
        break;
    case 2:
        c[0] = p, c[1] = hsv.v, c[2] = t;
        break;
    case 3:
        c[0] = p, c[1] = q, c[2] = hsv.v;
        break;
    case 4:
        c[0] = t, c[1] = p, c[2] = hsv.v;
        break;
    default:
        c[0] = hsv.v, c[1] = p, c[2] = q;
        break;
    }
}

struct Hsl
{
    float h, s, l;
};

Hsl rgbToHsl(const float* c) noexcept
{
    const float max = std::max({c[0], c[1], c[2]});
    const float min = std::min({c[0], c[1], c[2]});
    const float delta = max - min;
    Hsl out{0.0f, 0.0f, (max + min) / 2.0f};
    if (delta > 0.0f)
    {
        out.s = out.l <= 0.5f ? delta / (max + min) : delta / (2.0f - max - min);
        float h = 0.0f;
        if (c[0] == max)
        {
            h = (c[1] - c[2]) / delta;
        }
        else if (c[1] == max)
        {
            h = 2.0f + (c[2] - c[0]) / delta;
        }
        else
        {
            h = 4.0f + (c[0] - c[1]) / delta;
        }
        h /= 6.0f;
        if (h < 0.0f)
        {
            h += 1.0f;
        }
        out.h = h;
    }
    return out;
}

float hslChannel(float m1, float m2, float h) noexcept
{
    if (h < 0.0f)
    {
        h += 1.0f;
    }
    if (h > 1.0f)
    {
        h -= 1.0f;
    }
    if (h < 1.0f / 6.0f)
    {
        return m1 + (m2 - m1) * h * 6.0f;
    }
    if (h < 0.5f)
    {
        return m2;
    }
    if (h < 2.0f / 3.0f)
    {
        return m1 + (m2 - m1) * (2.0f / 3.0f - h) * 6.0f;
    }
    return m1;
}

void hslToRgb(const Hsl& hsl, float* c) noexcept
{
    if (hsl.s == 0.0f)
    {
        c[0] = c[1] = c[2] = hsl.l;
        return;
    }
    const float m2 = hsl.l <= 0.5f ? hsl.l * (1.0f + hsl.s) : hsl.l + hsl.s - hsl.l * hsl.s;
    const float m1 = 2.0f * hsl.l - m2;
    c[0] = hslChannel(m1, m2, hsl.h + 1.0f / 3.0f);
    c[1] = hslChannel(m1, m2, hsl.h);
    c[2] = hslChannel(m1, m2, hsl.h - 1.0f / 3.0f);
}

// CIE Lab (D50) from linear sRGB, as babl's "CIE Lab alpha float" (sRGB primaries adapted to D50).
constexpr float kD50X = 0.96420288f;
constexpr float kD50Z = 0.82490540f;

float labF(float t) noexcept
{
    return t > 216.0f / 24389.0f ? std::cbrt(t) : (24389.0f / 27.0f * t + 16.0f) / 116.0f;
}

float labFInverse(float f) noexcept
{
    return f > 6.0f / 29.0f ? f * f * f : (116.0f * f - 16.0f) / (24389.0f / 27.0f);
}

void linearToLab(const float* rgb, float* lab) noexcept
{
    const float x = 0.4360747f * rgb[0] + 0.3850649f * rgb[1] + 0.1430804f * rgb[2];
    const float y = 0.2225045f * rgb[0] + 0.7168786f * rgb[1] + 0.0606169f * rgb[2];
    const float z = 0.0139322f * rgb[0] + 0.0971045f * rgb[1] + 0.7141733f * rgb[2];
    const float fx = labF(x / kD50X);
    const float fy = labF(y);
    const float fz = labF(z / kD50Z);
    lab[0] = 116.0f * fy - 16.0f;
    lab[1] = 500.0f * (fx - fy);
    lab[2] = 200.0f * (fy - fz);
}

void labToLinear(const float* lab, float* rgb) noexcept
{
    const float fy = (lab[0] + 16.0f) / 116.0f;
    const float fx = fy + lab[1] / 500.0f;
    const float fz = fy - lab[2] / 200.0f;
    const float x = labFInverse(fx) * kD50X;
    const float y = labFInverse(fy);
    const float z = labFInverse(fz) * kD50Z;
    rgb[0] = 3.1338561f * x - 1.6168667f * y - 0.4906146f * z;
    rgb[1] = -0.9787684f * x + 1.9161415f * y + 0.0334540f * z;
    rgb[2] = 0.0719453f * x - 0.2289914f * y + 1.4052427f * z;
}

// Color conversion between linear RGB and a working space (alpha untouched).
void fromLinear(Space space, const float* in, float* out) noexcept
{
    const auto& t = TransferTables::get();
    switch (space)
    {
    case Space::Linear:
        out[0] = in[0], out[1] = in[1], out[2] = in[2];
        break;
    case Space::Perceptual:
        out[0] = t.toSrgb(in[0]), out[1] = t.toSrgb(in[1]), out[2] = t.toSrgb(in[2]);
        break;
    case Space::Lab:
        linearToLab(in, out);
        break;
    }
}

void toLinear(Space space, const float* in, float* out) noexcept
{
    const auto& t = TransferTables::get();
    switch (space)
    {
    case Space::Linear:
        out[0] = in[0], out[1] = in[1], out[2] = in[2];
        break;
    case Space::Perceptual:
        out[0] = t.toLinear(in[0]), out[1] = t.toLinear(in[1]), out[2] = t.toLinear(in[2]);
        break;
    case Space::Lab:
        labToLinear(in, out);
        break;
    }
}

// ---------------------------------------------------------------------------------------------------
// Blend functions of GIMP 2.10 (gimpoperationlayermode-blend.c), in the blend space. `in` is the
// backdrop, `layer` the layer, `comp` the result (3 channels).

void blendModern(uint32_t mode, const float* in, const float* layer, float* comp) noexcept
{
    switch (mode)
    {
    case kMultiply:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = in[c] * layer[c];
        }
        break;
    case kScreen:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = 1.0f - (1.0f - in[c]) * (1.0f - layer[c]);
        }
        break;
    case kDifference:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = std::fabs(in[c] - layer[c]);
        }
        break;
    case kAddition:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = in[c] + layer[c];
        }
        break;
    case kSubtract:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = in[c] - layer[c];
        }
        break;
    case kDarken:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = std::min(in[c], layer[c]);
        }
        break;
    case kLighten:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = std::max(in[c], layer[c]);
        }
        break;
    case kHsvHue: {
        const float srcMin = std::min({layer[0], layer[1], layer[2]});
        const float srcMax = std::max({layer[0], layer[1], layer[2]});
        const float srcDelta = srcMax - srcMin;
        if (srcDelta > kEpsilon)
        {
            const float destMin = std::min({in[0], in[1], in[2]});
            const float destMax = std::max({in[0], in[1], in[2]});
            const float destDelta = destMax - destMin;
            const float destS = destMax != 0.0f ? destDelta / destMax : 0.0f;
            const float ratio = destS * destMax / srcDelta;
            const float offset = destMax - srcMax * ratio;
            for (int c = 0; c < 3; ++c)
            {
                comp[c] = layer[c] * ratio + offset;
            }
        }
        else
        {
            for (int c = 0; c < 3; ++c)
            {
                comp[c] = in[c];
            }
        }
        break;
    }
    case kHsvSaturation: {
        const float destMin = std::min({in[0], in[1], in[2]});
        const float destMax = std::max({in[0], in[1], in[2]});
        const float destDelta = destMax - destMin;
        if (destDelta > kEpsilon)
        {
            const float srcMin = std::min({layer[0], layer[1], layer[2]});
            const float srcMax = std::max({layer[0], layer[1], layer[2]});
            const float srcS = srcMax != 0.0f ? (srcMax - srcMin) / srcMax : 0.0f;
            const float ratio = srcS * destMax / destDelta;
            const float offset = (1.0f - ratio) * destMax;
            for (int c = 0; c < 3; ++c)
            {
                comp[c] = in[c] * ratio + offset;
            }
        }
        else
        {
            comp[0] = comp[1] = comp[2] = destMax;
        }
        break;
    }
    case kHslColor: {
        float destL = (std::min({in[0], in[1], in[2]}) + std::max({in[0], in[1], in[2]})) / 2.0f;
        float srcL = (std::min({layer[0], layer[1], layer[2]}) + std::max({layer[0], layer[1], layer[2]})) / 2.0f;
        if (std::fabs(srcL) > kEpsilon && std::fabs(1.0f - srcL) > kEpsilon)
        {
            const bool destHigh = destL > 0.5f;
            const bool srcHigh = srcL > 0.5f;
            destL = std::min(destL, 1.0f - destL);
            srcL = std::min(srcL, 1.0f - srcL);
            const float ratio = destL / srcL;
            float offset = 0.0f;
            if (destHigh)
            {
                offset += 1.0f - 2.0f * destL;
            }
            if (srcHigh)
            {
                offset += 2.0f * destL - ratio;
            }
            for (int c = 0; c < 3; ++c)
            {
                comp[c] = layer[c] * ratio + offset;
            }
        }
        else
        {
            comp[0] = comp[1] = comp[2] = destL;
        }
        break;
    }
    case kHsvValue: {
        const float destV = std::max({in[0], in[1], in[2]});
        const float srcV = std::max({layer[0], layer[1], layer[2]});
        if (std::fabs(destV) > kEpsilon)
        {
            const float ratio = srcV / destV;
            for (int c = 0; c < 3; ++c)
            {
                comp[c] = in[c] * ratio;
            }
        }
        else
        {
            comp[0] = comp[1] = comp[2] = srcV;
        }
        break;
    }
    case kDivide:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = safeDiv(in[c], layer[c]);
        }
        break;
    case kDodge:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = safeDiv(in[c], 1.0f - layer[c]);
        }
        break;
    case kBurn:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = 1.0f - safeDiv(1.0f - in[c], layer[c]);
        }
        break;
    case kHardlight:
        for (int c = 0; c < 3; ++c)
        {
            if (layer[c] > 0.5f)
            {
                const float v = (1.0f - in[c]) * (1.0f - (layer[c] - 0.5f) * 2.0f);
                comp[c] = std::min(1.0f - v, 1.0f);
            }
            else
            {
                comp[c] = std::min(in[c] * (layer[c] * 2.0f), 1.0f);
            }
        }
        break;
    case kSoftlight:
        for (int c = 0; c < 3; ++c)
        {
            const float multiply = in[c] * layer[c];
            const float screen = 1.0f - (1.0f - in[c]) * (1.0f - layer[c]);
            comp[c] = (1.0f - in[c]) * multiply + in[c] * screen;
        }
        break;
    case kGrainExtract:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = in[c] - layer[c] + 0.5f;
        }
        break;
    case kGrainMerge:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = in[c] + layer[c] - 0.5f;
        }
        break;
    case kVividLight:
        for (int c = 0; c < 3; ++c)
        {
            if (layer[c] <= 0.5f)
            {
                comp[c] = std::max(1.0f - safeDiv(1.0f - in[c], 2.0f * layer[c]), 0.0f);
            }
            else
            {
                comp[c] = std::min(safeDiv(in[c], 2.0f * (1.0f - layer[c])), 1.0f);
            }
        }
        break;
    case kPinLight:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = layer[c] > 0.5f ? std::max(in[c], 2.0f * (layer[c] - 0.5f)) : std::min(in[c], 2.0f * layer[c]);
        }
        break;
    case kLinearLight:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = layer[c] <= 0.5f ? in[c] + 2.0f * layer[c] - 1.0f : in[c] + 2.0f * (layer[c] - 0.5f);
        }
        break;
    case kHardMix:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = in[c] + layer[c] < 1.0f ? 0.0f : 1.0f;
        }
        break;
    case kExclusion:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = 0.5f - 2.0f * (in[c] - 0.5f) * (layer[c] - 0.5f);
        }
        break;
    case kLinearBurn:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = in[c] + layer[c] - 1.0f;
        }
        break;
    case kLumaDarken:
    case kLumaLighten: {
        const float dest = luminance(in);
        const float src = luminance(layer);
        const bool keepBackdrop = mode == kLumaDarken ? dest <= src : dest >= src;
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = keepBackdrop ? in[c] : layer[c];
        }
        break;
    }
    case kLuminance: {
        const float ratio = safeDiv(luminance(layer), luminance(in));
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = in[c] * ratio;
        }
        break;
    }
    case kOverlay:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = in[c] < 0.5f ? 2.0f * in[c] * layer[c] : 1.0f - 2.0f * (1.0f - layer[c]) * (1.0f - in[c]);
        }
        break;
    case kLchHue: {
        const float c2 = std::hypot(layer[1], layer[2]);
        comp[0] = in[0];
        if (c2 > kEpsilon)
        {
            const float c1 = std::hypot(in[1], in[2]);
            comp[1] = c1 * layer[1] / c2;
            comp[2] = c1 * layer[2] / c2;
        }
        else
        {
            comp[1] = in[1];
            comp[2] = in[2];
        }
        break;
    }
    case kLchChroma: {
        const float c1 = std::hypot(in[1], in[2]);
        comp[0] = in[0];
        if (c1 > kEpsilon)
        {
            const float c2 = std::hypot(layer[1], layer[2]);
            comp[1] = c2 * in[1] / c1;
            comp[2] = c2 * in[2] / c1;
        }
        else
        {
            comp[1] = in[1];
            comp[2] = in[2];
        }
        break;
    }
    case kLchColor:
        comp[0] = in[0];
        comp[1] = layer[1];
        comp[2] = layer[2];
        break;
    case kLchLightness:
        comp[0] = layer[0];
        comp[1] = in[1];
        comp[2] = in[2];
        break;
    default: // Normal, Behind and the modes rendered as Normal
        comp[0] = layer[0];
        comp[1] = layer[1];
        comp[2] = layer[2];
        break;
    }
}

// Clamp to [min, max]; NaN gives min (GIMP's SAFE_CLAMP).
float safeClamp(float v, float min, float max) noexcept
{
    return v > min ? (v < max ? v : max) : min;
}

// Blend functions of the legacy modes (GIMP 2.10 app/operations/layer-modes-legacy, the formulas of
// GIMP <= 2.8 also ported by KImageFormats' mergeRGBToRGB), on perceptual values.
void blendLegacy(uint32_t mode, const float* in, const float* layer, float* comp) noexcept
{
    switch (mode)
    {
    case kMultiplyLegacy:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = layer[c] * in[c];
        }
        break;
    case kScreenLegacy:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = 1.0f - (1.0f - in[c]) * (1.0f - layer[c]);
        }
        break;
    case kDifferenceLegacy:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = std::fabs(in[c] - layer[c]);
        }
        break;
    case kAdditionLegacy:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = std::clamp(in[c] + layer[c], 0.0f, 1.0f);
        }
        break;
    case kSubtractLegacy:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = std::clamp(in[c] - layer[c], 0.0f, 1.0f);
        }
        break;
    case kDarkenLegacy:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = std::min(in[c], layer[c]);
        }
        break;
    case kLightenLegacy:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = std::max(in[c], layer[c]);
        }
        break;
    case kHsvHueLegacy: {
        const Hsv l = rgbToHsv(layer);
        Hsv o = rgbToHsv(in);
        if (l.s != 0.0f) // black would be painted red otherwise (GIMP bug #123296)
        {
            o.h = l.h;
        }
        hsvToRgb(o, comp);
        break;
    }
    case kHsvSaturationLegacy: {
        const Hsv l = rgbToHsv(layer);
        Hsv o = rgbToHsv(in);
        o.s = l.s;
        hsvToRgb(o, comp);
        break;
    }
    case kHsvValueLegacy: {
        const Hsv l = rgbToHsv(layer);
        Hsv o = rgbToHsv(in);
        o.v = l.v;
        hsvToRgb(o, comp);
        break;
    }
    case kHslColorLegacy: {
        const Hsl l = rgbToHsl(layer);
        Hsl o = rgbToHsl(in);
        o.h = l.h;
        o.s = l.s;
        hslToRgb(o, comp);
        break;
    }
    case kDivideLegacy:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = safeClamp(in[c] / layer[c], 0.0f, 1.0f);
        }
        break;
    case kDodgeLegacy:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = safeClamp(in[c] / (1.0f - layer[c]), 0.0f, 1.0f);
        }
        break;
    case kBurnLegacy:
        for (int c = 0; c < 3; ++c)
        {
            const float v = 1.0f - (1.0f - in[c]) / layer[c];
            comp[c] = v < 0.0f ? 0.0f : (v < 1.0f ? v : 1.0f); // NaN (0 / 0) gives 1
        }
        break;
    case kHardlightLegacy:
        for (int c = 0; c < 3; ++c)
        {
            if (layer[c] > 128.0f / 255.0f)
            {
                const float v = (1.0f - in[c]) * (1.0f - (layer[c] - 128.0f / 255.0f) * 2.0f);
                comp[c] = std::min(1.0f - v, 1.0f);
            }
            else
            {
                comp[c] = std::min(in[c] * (layer[c] * 2.0f), 1.0f);
            }
        }
        break;
    case kSoftlightLegacy:
        for (int c = 0; c < 3; ++c)
        {
            const float multiply = in[c] * layer[c];
            const float screen = 1.0f - (1.0f - in[c]) * (1.0f - layer[c]);
            comp[c] = (1.0f - in[c]) * multiply + in[c] * screen;
        }
        break;
    case kGrainExtractLegacy:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = std::clamp(in[c] - layer[c] + 128.0f / 255.0f, 0.0f, 1.0f);
        }
        break;
    case kGrainMergeLegacy:
        for (int c = 0; c < 3; ++c)
        {
            comp[c] = std::clamp(in[c] + layer[c] - 128.0f / 255.0f, 0.0f, 1.0f);
        }
        break;
    default:
        comp[0] = layer[0], comp[1] = layer[1], comp[2] = layer[2];
        break;
    }
}

// How one layer (or isolated group) is composited.
struct LayerMode
{
    uint32_t mode = kNormal;
    bool legacyClip = false; // legacy formula (GIMP <= 2.8 modes)
    bool behind = false;
    Space blend = Space::Linear;
    Space composite = Space::Linear;
    CompositeMode compositeMode = CompositeMode::Union;
    float opacity = 1.0f;
};

// Composites one pixel: `in` is the backdrop (linear, straight alpha, updated in place), `layer` the
// layer pixel (linear, straight alpha), `mask` the layer mask value.
void compositePixel(const LayerMode& m, float* in, const float* layer, float mask) noexcept
{
    float b[4];
    float l[4];
    fromLinear(m.composite == Space::Lab ? Space::Linear : m.composite, in, b);
    fromLinear(m.composite == Space::Lab ? Space::Linear : m.composite, layer, l);
    b[3] = in[3];
    l[3] = layer[3];
    const Space compositeSpace = m.composite == Space::Lab ? Space::Linear : m.composite;
    float out[4];

    if (m.legacyClip)
    {
        const float compAlpha = std::min(b[3], l[3]) * m.opacity * mask;
        const float newAlpha = b[3] + (1.0f - b[3]) * compAlpha;
        if (compAlpha == 0.0f || newAlpha == 0.0f)
        {
            return;
        }
        float comp[3];
        blendLegacy(m.mode, b, l, comp);
        const float ratio = compAlpha / newAlpha;
        for (int c = 0; c < 3; ++c)
        {
            out[c] = comp[c] * ratio + b[c] * (1.0f - ratio);
        }
        out[3] = b[3];
        toLinear(compositeSpace, out, in);
        return;
    }

    if (m.behind)
    {
        const float layerAlpha = l[3] * m.opacity * mask;
        const float newAlpha = b[3] + (1.0f - b[3]) * layerAlpha;
        if (layerAlpha == 0.0f || newAlpha == 0.0f)
        {
            return;
        }
        const float ratio = b[3] / newAlpha;
        for (int c = 0; c < 3; ++c)
        {
            out[c] = b[c] * ratio + l[c] * (1.0f - ratio);
        }
        toLinear(compositeSpace, out, in);
        in[3] = newAlpha;
        return;
    }

    // Blend (only where both pixels are visible, as GIMP), in the blend space.
    float comp[3] = {l[0], l[1], l[2]};
    if (b[3] != 0.0f && l[3] != 0.0f)
    {
        if (m.blend == compositeSpace)
        {
            blendModern(m.mode, b, l, comp);
        }
        else
        {
            float lin[3];
            float bb[3];
            float bl[3];
            toLinear(compositeSpace, b, lin);
            fromLinear(m.blend, lin, bb);
            toLinear(compositeSpace, l, lin);
            fromLinear(m.blend, lin, bl);
            float r[3];
            blendModern(m.mode, bb, bl, r);
            toLinear(m.blend, r, lin);
            fromLinear(compositeSpace, lin, comp);
        }
    }

    const float layerAlpha = l[3] * m.opacity * mask;
    switch (m.compositeMode)
    {
    case CompositeMode::Union: {
        const float newAlpha = layerAlpha + (1.0f - layerAlpha) * b[3];
        if (layerAlpha == 0.0f || newAlpha == 0.0f)
        {
            return;
        }
        if (b[3] == 0.0f)
        {
            out[0] = l[0], out[1] = l[1], out[2] = l[2];
        }
        else
        {
            const float ratio = layerAlpha / newAlpha;
            for (int c = 0; c < 3; ++c)
            {
                out[c] = ratio * (b[3] * (comp[c] - l[c]) + l[c] - b[c]) + b[c];
            }
        }
        toLinear(compositeSpace, out, in);
        in[3] = newAlpha;
        return;
    }
    case CompositeMode::ClipToBackdrop:
        if (b[3] == 0.0f || layerAlpha == 0.0f)
        {
            return;
        }
        for (int c = 0; c < 3; ++c)
        {
            out[c] = comp[c] * layerAlpha + b[c] * (1.0f - layerAlpha);
        }
        toLinear(compositeSpace, out, in);
        return;
    case CompositeMode::ClipToLayer:
        if (layerAlpha != 0.0f)
        {
            if (b[3] == 0.0f)
            {
                out[0] = l[0], out[1] = l[1], out[2] = l[2];
            }
            else
            {
                for (int c = 0; c < 3; ++c)
                {
                    out[c] = comp[c] * b[3] + l[c] * (1.0f - b[3]);
                }
            }
            toLinear(compositeSpace, out, in);
        }
        in[3] = layerAlpha;
        return;
    case CompositeMode::Intersection: {
        const float newAlpha = b[3] * layerAlpha;
        if (newAlpha != 0.0f)
        {
            toLinear(compositeSpace, comp, in);
        }
        in[3] = newAlpha;
        return;
    }
    }
}

// ---------------------------------------------------------------------------------------------------
// Structures read from the file.

struct Hierarchy
{
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t bpp = 0;
    uint64_t level = 0; // level structure (0: no pixel data, everything transparent)
};

struct Item
{
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t type = kRgba;
    int32_t x = 0;
    int32_t y = 0;
    uint32_t mode = kNormalLegacy;
    float opacity = 1.0f;
    bool visible = true;
    bool group = false;
    bool floating = false;
    bool applyMaskSet = false;
    bool applyMask = true;
    int32_t compositeMode = 0; // raw absolute values, 0 = Auto
    int32_t compositeSpace = 0;
    int32_t blendSpace = 0;
    std::vector<uint32_t> path;
    uint64_t hierarchyOffset = 0;
    uint64_t maskOffset = 0;
    Hierarchy pixels;
    bool hasMask = false;
    Hierarchy mask;
    std::vector<size_t> children; // topmost first
};

// Sequential big-endian reader over the stream; the first failure sticks.
class Cursor
{
  public:
    Cursor(StreamReader& stream, uint64_t pos, uint32_t pointerSize) noexcept
        : m_stream(stream), m_pos(pos), m_pointerSize(pointerSize)
    {
    }

    [[nodiscard]] bool ok() const noexcept
    {
        return m_ok;
    }
    [[nodiscard]] uint64_t pos() const noexcept
    {
        return m_pos;
    }
    void fail() noexcept
    {
        m_ok = false;
    }

    bool bytes(std::span<std::byte> out) noexcept
    {
        if (!m_ok || FAILED(m_stream.readAt(m_pos, out)))
        {
            m_ok = false;
            return false;
        }
        m_pos += out.size();
        return true;
    }

    bool skip(uint64_t count) noexcept
    {
        if (!m_ok || count > m_stream.size() || m_pos > m_stream.size() - count)
        {
            m_ok = false;
            return false;
        }
        m_pos += count;
        return true;
    }

    uint32_t u32() noexcept
    {
        std::array<std::byte, 4> b{};
        if (!bytes(b))
        {
            return 0;
        }
        return (uint32_t(std::to_integer<uint8_t>(b[0])) << 24) | (uint32_t(std::to_integer<uint8_t>(b[1])) << 16) |
               (uint32_t(std::to_integer<uint8_t>(b[2])) << 8) | uint32_t(std::to_integer<uint8_t>(b[3]));
    }

    int32_t i32() noexcept
    {
        return static_cast<int32_t>(u32());
    }

    float f32() noexcept
    {
        return std::bit_cast<float>(u32());
    }

    // POINTER: 32 bits up to XCF 10, 64 bits from XCF 11. Must point inside the file.
    uint64_t pointer() noexcept
    {
        uint64_t value = u32();
        if (m_pointerSize == 8)
        {
            value = (value << 32) | u32();
        }
        if (m_ok && value >= m_stream.size())
        {
            m_ok = false;
        }
        return m_ok ? value : 0;
    }

    // STRING: length including the terminating zero, then the bytes. Skipped, not stored.
    void skipString() noexcept
    {
        const uint32_t length = u32();
        skip(length);
    }

  private:
    StreamReader& m_stream;
    uint64_t m_pos;
    uint32_t m_pointerSize;
    bool m_ok = true;
};

// One property record. Payload position and length; colormap and user unit lengths are computed
// (historical GIMP versions wrote wrong length words for them: xcf.txt, KImageFormats loadProperty).
struct Property
{
    uint32_t type = 0;
    uint64_t payload = 0;
    uint32_t length = 0;
};

bool readProperty(Cursor& c, uint32_t version, Property& p) noexcept
{
    p.type = c.u32();
    uint32_t length = c.u32();
    p.payload = c.pos();
    if (!c.ok())
    {
        return false;
    }
    if (p.type == kPropColormap)
    {
        const uint32_t count = c.u32();
        if (!c.ok() || count > 256)
        {
            return false;
        }
        p.payload = c.pos() - 4;
        length = 4 + 3 * count;
        c.skip(3 * count);
    }
    else if (p.type == kPropUserUnit)
    {
        c.skip(8); // factor, digits
        const int strings = version < 21 ? 5 : 3;
        for (int i = 0; i < strings && c.ok(); ++i)
        {
            c.skipString();
        }
        const uint64_t actual = c.pos() - p.payload;
        if (!c.ok() || actual > kMaxPropertyBytes)
        {
            return false;
        }
        length = static_cast<uint32_t>(actual);
    }
    else
    {
        if (length > kMaxPropertyBytes)
        {
            return false;
        }
        c.skip(length);
    }
    p.length = length;
    return c.ok();
}

std::optional<std::vector<std::byte>> readPayload(StreamReader& stream, const Property& p) noexcept
try
{
    std::vector<std::byte> data(p.length);
    if (FAILED(stream.readAt(p.payload, data)))
    {
        return std::nullopt;
    }
    return data;
}
catch (...)
{
    return std::nullopt;
}

std::optional<uint32_t> payloadU32(StreamReader& stream, const Property& p, uint32_t index = 0) noexcept
{
    if (p.length < (index + 1) * 4)
    {
        return std::nullopt;
    }
    std::array<std::byte, 4> b{};
    if (FAILED(stream.readAt(p.payload + index * 4, b)))
    {
        return std::nullopt;
    }
    return ByteReader(b).u32be();
}

constexpr uint32_t channelsOf(uint32_t type) noexcept
{
    switch (type)
    {
    case kRgb:
        return 3;
    case kRgba:
        return 4;
    case kGray:
    case kIndexed:
        return 1;
    default:
        return 2;
    }
}

constexpr bool hasAlphaChannel(uint32_t type) noexcept
{
    return type == kRgba || type == kGraya || type == kIndexeda;
}

// ---------------------------------------------------------------------------------------------------
// Band buffers: rows of linear RGBA float, the full canvas width.

struct Band
{
    uint32_t y0 = 0;
    uint32_t rows = 0;
    uint32_t width = 0;
    std::vector<float> px;

    float* at(uint32_t x, uint32_t row) noexcept
    {
        return px.data() + (static_cast<size_t>(row) * width + x) * 4;
    }
};

class XcfBackend final : public Backend
{
  public:
    HRESULT open(StreamReader& stream) noexcept override
    try
    {
        std::array<std::byte, 14> tag{};
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, FAILED(stream.readAt(0, tag)));
        ByteReader t(tag);
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, !t.startsWith("gimp xcf "));
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, tag[13] != std::byte{0});
        t.skip(9);
        if (t.startsWith("file"))
        {
            m_version = 0;
        }
        else
        {
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, tag[9] != std::byte{'v'});
            uint32_t version = 0;
            for (size_t i = 10; i < 13; ++i)
            {
                const auto ch = std::to_integer<char>(tag[i]);
                RETURN_HR_IF(WINCODEC_ERR_BADHEADER, ch < '0' || ch > '9');
                version = version * 10 + static_cast<uint32_t>(ch - '0');
            }
            m_version = version;
        }
        // Newer versions may store pixels in ways this reader does not know (CinePaint used v100+).
        RETURN_HR_IF(E_NOTIMPL, m_version > kMaxVersion);
        m_pointerSize = m_version >= 11 ? 8 : 4;

        Cursor c(stream, 14, m_pointerSize);
        m_width = c.u32();
        m_height = c.u32();
        m_baseType = c.u32();
        uint32_t precision = 150;
        if (m_version >= 4)
        {
            const auto normalized = normalizePrecision(m_version, c.u32());
            RETURN_HR_IF(E_NOTIMPL, !normalized);
            precision = *normalized;
        }
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !c.ok());
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, m_width == 0 || m_height == 0 || m_width > kMaxSide || m_height > kMaxSide);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, m_baseType > 2);
        const auto info = precisionInfo(precision);
        RETURN_HR_IF(E_NOTIMPL, !info);
        m_precision = *info;
        // XCF 7 to 11 with more than 8 bits come from development versions of GIMP: byte order unknown.
        RETURN_HR_IF(E_NOTIMPL, m_precision.bytes > 1 && m_version < 12);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, m_baseType == 2 && (m_precision.bytes != 1 || m_precision.linear));

        RETURN_IF_FAILED(readImageProperties(stream, c));

        // Layer pointers, topmost first.
        std::vector<uint64_t> layerOffsets;
        while (true)
        {
            const uint64_t offset = c.pointer();
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !c.ok());
            if (offset == 0)
            {
                break;
            }
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, layerOffsets.size() >= kMaxLayers);
            layerOffsets.push_back(offset);
        }

        m_items.clear();
        m_items.reserve(layerOffsets.size());
        for (const uint64_t offset : layerOffsets)
        {
            Item item;
            RETURN_IF_FAILED(readLayer(stream, offset, item));
            m_items.push_back(std::move(item));
        }
        buildTree();
        RETURN_IF_FAILED(checkVisibleItems(stream));

        m_info = ImageInfo{};
        m_info.width = m_width;
        m_info.height = m_height;
        switch (m_precision.kind)
        {
        case SampleKind::UInt:
            m_info.nativeFormat = m_precision.bytes == 1 ? PixelFormat::Bgra8 : PixelFormat::Rgba16;
            break;
        case SampleKind::Half:
            m_info.nativeFormat = PixelFormat::RgbaHalf;
            break;
        default:
            m_info.nativeFormat = PixelFormat::RgbaFloat;
            break;
        }
        m_info.hasAlpha = true;
        m_info.dpiX = m_dpiX;
        m_info.dpiY = m_dpiY;

        uint32_t stride = 0;
        size_t bytes = 0;
        RETURN_IF_FAILED(checkedImageSize(m_width, m_height, m_info.nativeFormat, kDefaultMaxPixels, stride, bytes));
        return S_OK;
    }
    CATCH_RETURN()

    const ImageInfo& info() const noexcept override
    {
        return m_info;
    }

    HRESULT decodeFrame(StreamReader& stream, uint32_t index, ImageBuffer& out) noexcept override
    try
    {
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index != 0);
        RETURN_IF_FAILED(out.allocate(m_width, m_height, m_info.nativeFormat));
        m_work = 0;

        // Band height: the band buffers (one per group depth, plus the layer band) stay within budget.
        const size_t perRow = static_cast<size_t>(m_width) * 4 * sizeof(float) * (m_depth + 3);
        const uint32_t bandRows =
            static_cast<uint32_t>(std::clamp<size_t>(kBandBudget / std::max<size_t>(perRow, 1), 1, kTileSize));
        m_layerBand = makeBand(bandRows);
        m_maskBand.assign(static_cast<size_t>(bandRows) * m_width, 1.0f);
        m_groupBands.clear();
        for (uint32_t d = 0; d < m_depth; ++d)
        {
            m_groupBands.push_back(makeBand(bandRows));
        }
        Band canvas = makeBand(bandRows);

        for (uint32_t y0 = 0; y0 < m_height; y0 += bandRows)
        {
            const uint32_t rows = std::min(bandRows, m_height - y0);
            setBand(canvas, y0, rows);
            bool empty = true;
            RETURN_IF_FAILED(renderStack(stream, m_roots, canvas, empty, 0));
            storeBand(canvas, out);
        }
        return S_OK;
    }
    CATCH_RETURN()

    // EXIF / XMP parasites; the image comment becomes ImageDescription when there is no EXIF block.
    HRESULT metadata(StreamReader&, Metadata& out) noexcept override
    try
    {
        out = {};
        out.exif = m_exif;
        out.xmp = m_xmp;
        if (out.exif.empty() && !m_comment.empty())
        {
            exif::Builder b;
            b.ascii(exif::Builder::Ifd::Ifd0, 270, m_comment);
            if (!b.empty())
            {
                RETURN_IF_FAILED(b.build(out.exif));
            }
        }
        return out.exif.empty() && out.xmp.empty() ? S_FALSE : S_OK;
    }
    CATCH_RETURN()

    HRESULT colorProfile(std::vector<std::byte>& icc) noexcept override
    try
    {
        icc.clear();
        // The output is RGB: a grayscale profile does not describe it. Float outputs are linear scRGB
        // (WIC convention), whatever the profile says.
        if (m_icc.size() < 20 || m_info.nativeFormat == PixelFormat::RgbaHalf ||
            m_info.nativeFormat == PixelFormat::RgbaFloat)
        {
            return S_FALSE;
        }
        if (ByteReader(std::span(m_icc).subspan(16, 4)).u32be() != 0x52474220u) // "RGB "
        {
            return S_FALSE;
        }
        icc = m_icc;
        return S_OK;
    }
    CATCH_RETURN()

  private:
    HRESULT readImageProperties(StreamReader& stream, Cursor& c)
    {
        for (uint32_t n = 0;; ++n)
        {
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, n >= kMaxProperties);
            Property p;
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !readProperty(c, m_version, p));
            if (p.type == kPropEnd)
            {
                return S_OK;
            }
            switch (p.type)
            {
            case kPropCompression: {
                RETURN_HR_IF(WINCODEC_ERR_BADHEADER, p.length < 1);
                std::array<std::byte, 1> b{};
                RETURN_HR_IF(WINCODEC_ERR_BADHEADER, FAILED(stream.readAt(p.payload, b)));
                m_compression = std::to_integer<uint8_t>(b[0]);
                RETURN_HR_IF(E_NOTIMPL, m_compression > kZlib); // 3: "fractal", never used
                break;
            }
            case kPropResolution: {
                const auto x = payloadU32(stream, p, 0);
                const auto y = payloadU32(stream, p, 1);
                if (x && y)
                {
                    const float dx = std::bit_cast<float>(*x);
                    const float dy = std::bit_cast<float>(*y);
                    if (std::isfinite(dx) && std::isfinite(dy) && dx >= 1.0f && dy >= 1.0f && dx <= 1e6f && dy <= 1e6f)
                    {
                        m_dpiX = dx;
                        m_dpiY = dy;
                    }
                }
                break;
            }
            case kPropColormap: {
                const auto data = readPayload(stream, p);
                RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !data);
                ByteReader r(*data);
                const uint32_t count = *r.u32be();
                m_palette.assign(static_cast<size_t>(count) * 3, 0);
                for (auto& v : m_palette)
                {
                    v = *r.u8();
                }
                break;
            }
            case kPropParasites:
                readParasites(stream, p);
                break;
            default:
                break;
            }
        }
    }

    // Parasites: name (STRING), flags, size, data. "icc-profile" is kept (the last one wins).
    void readParasites(StreamReader& stream, const Property& p)
    {
        const auto data = readPayload(stream, p);
        if (!data)
        {
            return;
        }
        ByteReader r(*data);
        while (r.remaining() > 0)
        {
            const auto nameLength = r.u32be();
            if (!nameLength)
            {
                return;
            }
            const auto name = r.bytes(*nameLength);
            const auto flags = r.u32be();
            const auto size = r.u32be();
            if (!name || !flags || !size)
            {
                return;
            }
            const auto payload = r.bytes(*size);
            if (!payload)
            {
                return;
            }
            constexpr std::string_view kIcc = "icc-profile";
            const bool isIcc = name->size() == kIcc.size() + 1 && name->back() == std::byte{0} &&
                               std::memcmp(name->data(), kIcc.data(), kIcc.size()) == 0;
            if (isIcc && payload->size() <= kMaxIccBytes)
            {
                m_icc.assign(payload->begin(), payload->end());
            }
            // Metadata parasites: "exif-data" / "jpeg-exif-data" (GIMP 2.8 and earlier: an EXIF block,
            // with or without the "Exif\0\0" prefix), "gimp-metadata" (XMP packet when it is one),
            // "gimp-comment" (UTF-8 text).
            const auto is = [&](std::string_view wanted) {
                return name->size() == wanted.size() + 1 && name->back() == std::byte{0} &&
                       std::memcmp(name->data(), wanted.data(), wanted.size()) == 0;
            };
            if (payload->size() <= kMaxMetadataBytes)
            {
                if (is("exif-data") || is("jpeg-exif-data"))
                {
                    m_exif.assign(payload->begin(), payload->end());
                }
                else if (is("gimp-metadata") || is("gimp-image-metadata"))
                {
                    constexpr std::string_view kMarker = "xmpmeta";
                    if (std::search(payload->begin(), payload->end(), kMarker.begin(), kMarker.end(),
                                    [](std::byte a, char b) { return a == static_cast<std::byte>(b); }) != payload->end())
                    {
                        m_xmp.assign(payload->begin(), payload->end());
                    }
                }
                else if (is("gimp-comment"))
                {
                    m_comment.assign(reinterpret_cast<const char*>(payload->data()), payload->size());
                    m_comment.resize(strnlen(m_comment.c_str(), m_comment.size()));
                }
            }
        }
    }

    HRESULT readLayer(StreamReader& stream, uint64_t offset, Item& item)
    {
        Cursor c(stream, offset, m_pointerSize);
        item.width = c.u32();
        item.height = c.u32();
        item.type = c.u32();
        c.skipString(); // name
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !c.ok());
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, item.type > kIndexeda);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, item.width > kMaxSide || item.height > kMaxSide);

        bool floatOpacity = false;
        for (uint32_t n = 0;; ++n)
        {
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, n >= kMaxProperties);
            Property p;
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !readProperty(c, m_version, p));
            if (p.type == kPropEnd)
            {
                break;
            }
            switch (p.type)
            {
            case kPropOpacity:
                if (const auto v = payloadU32(stream, p); v && !floatOpacity)
                {
                    item.opacity = static_cast<float>(std::min(*v, 255u)) / 255.0f;
                }
                break;
            case kPropFloatOpacity:
                if (const auto v = payloadU32(stream, p))
                {
                    const float f = std::bit_cast<float>(*v);
                    if (std::isfinite(f))
                    {
                        item.opacity = std::clamp(f, 0.0f, 1.0f);
                        floatOpacity = true;
                    }
                }
                break;
            case kPropMode:
                if (const auto v = payloadU32(stream, p))
                {
                    item.mode = *v == kOverlayLegacy ? kSoftlightLegacy : *v;
                }
                break;
            case kPropVisible:
                if (const auto v = payloadU32(stream, p))
                {
                    item.visible = *v != 0;
                }
                break;
            case kPropApplyMask:
                if (const auto v = payloadU32(stream, p))
                {
                    item.applyMaskSet = true;
                    item.applyMask = *v != 0;
                }
                break;
            case kPropOffsets: {
                const auto x = payloadU32(stream, p, 0);
                const auto y = payloadU32(stream, p, 1);
                if (x && y)
                {
                    // GIMP resets out-of-range offsets to 0 (xcf-load.c).
                    const auto clampOffset = [](uint32_t raw) {
                        const auto v = static_cast<int32_t>(raw);
                        return v < -static_cast<int32_t>(kMaxSide) || v > static_cast<int32_t>(kMaxSide) ? 0 : v;
                    };
                    item.x = clampOffset(*x);
                    item.y = clampOffset(*y);
                }
                break;
            }
            case kPropFloatingSelection:
                item.floating = true;
                break;
            case kPropGroupItem:
                item.group = true;
                break;
            case kPropItemPath: {
                const auto data = readPayload(stream, p);
                if (data && data->size() % 4 == 0 && data->size() / 4 <= kMaxGroupDepth + 1)
                {
                    ByteReader r(*data);
                    item.path.clear();
                    while (r.remaining() >= 4)
                    {
                        item.path.push_back(*r.u32be());
                    }
                }
                break;
            }
            case kPropCompositeMode:
            case kPropCompositeSpace:
            case kPropBlendSpace:
                if (const auto v = payloadU32(stream, p))
                {
                    // Negative: "Auto", stored as minus the value Auto meant when saving (xcf.txt).
                    const auto raw = static_cast<int32_t>(*v);
                    const int32_t value = raw == std::numeric_limits<int32_t>::min() ? 0 : std::abs(raw);
                    (p.type == kPropCompositeMode   ? item.compositeMode
                     : p.type == kPropCompositeSpace ? item.compositeSpace
                                                     : item.blendSpace) = value;
                }
                break;
            default:
                break;
            }
        }
        item.hierarchyOffset = c.pointer();
        item.maskOffset = c.pointer();
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !c.ok());
        return S_OK;
    }

    // Layer tree from the item paths (full path of indices from the top level, the last one being
    // the item's own index). Layers whose path does not lead to a group are kept at the top level.
    void buildTree()
    {
        m_roots.clear();
        for (auto& item : m_items)
        {
            item.children.clear();
        }
        for (size_t i = 0; i < m_items.size(); ++i)
        {
            const Item& item = m_items[i];
            std::vector<size_t>* container = &m_roots;
            bool placed = false;
            if (item.path.size() >= 2)
            {
                size_t parent = SIZE_MAX;
                std::vector<size_t>* level = &m_roots;
                bool found = true;
                for (size_t k = 0; k + 1 < item.path.size(); ++k)
                {
                    if (item.path[k] >= level->size())
                    {
                        found = false;
                        break;
                    }
                    parent = (*level)[item.path[k]];
                    level = &m_items[parent].children;
                }
                if (found && parent != SIZE_MAX && m_items[parent].group)
                {
                    container = &m_items[parent].children;
                    placed = true;
                }
            }
            (void)placed;
            container->push_back(i);
        }
    }

    HRESULT readHierarchy(StreamReader& stream, uint64_t offset, Hierarchy& h)
    {
        Cursor c(stream, offset, m_pointerSize);
        h.width = c.u32();
        h.height = c.u32();
        h.bpp = c.u32();
        h.level = c.pointer();
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !c.ok());
        if (h.level != 0)
        {
            Cursor l(stream, h.level, m_pointerSize);
            const uint32_t w = l.u32();
            const uint32_t hh = l.u32();
            RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !l.ok() || w != h.width || hh != h.height);

            // Only the tiles that intersect the canvas are decoded, so a file truncated in an off-canvas
            // tile would otherwise be accepted (GIMP refuses it). The tile table is not trusted: the last
            // tile must be present and, uncompressed, entirely inside the file (O(1) per level).
            const uint64_t cols = (static_cast<uint64_t>(w) + kTileSize - 1) / kTileSize;
            const uint64_t rows = (static_cast<uint64_t>(hh) + kTileSize - 1) / kTileSize;
            if (cols != 0 && rows != 0)
            {
                Cursor t(stream, h.level + 8 + (cols * rows - 1) * m_pointerSize, m_pointerSize);
                const uint64_t last = t.pointer(); // inside the file when ok()
                RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !t.ok() || last == 0);
                if (m_compression == kNone)
                {
                    const uint64_t lastW = w - (cols - 1) * kTileSize;
                    const uint64_t lastH = hh - (rows - 1) * kTileSize;
                    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, lastW * lastH * h.bpp > stream.size() - last);
                }
            }
        }
        return S_OK;
    }

    // Checks the pixel structures of the visible items (open() fails early on a broken file) and
    // computes the group depth.
    HRESULT checkVisibleItems(StreamReader& stream)
    {
        m_depth = 0;
        return checkStack(stream, m_roots, 0);
    }

    HRESULT checkStack(StreamReader& stream, const std::vector<size_t>& stack, uint32_t depth)
    {
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, depth > kMaxGroupDepth);
        for (const size_t index : stack)
        {
            Item& item = m_items[index];
            if (!item.visible || item.floating)
            {
                continue;
            }
            if (item.group)
            {
                m_depth = std::max(m_depth, depth + 1);
                RETURN_IF_FAILED(checkStack(stream, item.children, depth + 1));
            }
            else
            {
                RETURN_IF_FAILED(readHierarchy(stream, item.hierarchyOffset, item.pixels));
                const uint32_t channels = channelsOf(item.type);
                RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, item.pixels.width != item.width ||
                                                       item.pixels.height != item.height ||
                                                       item.pixels.bpp != channels * m_precision.bytes);
                // Layer types follow the image base type (RGB, grayscale, indexed).
                RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, item.type / 2 != m_baseType);
            }
            item.hasMask = false;
            if (item.maskOffset != 0 && (!item.applyMaskSet || item.applyMask))
            {
                // Channel: width, height, name, properties, hierarchy pointer.
                Cursor c(stream, item.maskOffset, m_pointerSize);
                const uint32_t w = c.u32();
                const uint32_t h = c.u32();
                c.skipString();
                for (uint32_t n = 0; c.ok(); ++n)
                {
                    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, n >= kMaxProperties);
                    Property p;
                    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !readProperty(c, m_version, p));
                    if (p.type == kPropEnd)
                    {
                        break;
                    }
                }
                const uint64_t hierarchy = c.pointer();
                RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !c.ok() || w != item.width || h != item.height);
                RETURN_IF_FAILED(readHierarchy(stream, hierarchy, item.mask));
                RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, item.mask.width != w || item.mask.height != h ||
                                                       item.mask.bpp != m_precision.bytes);
                item.hasMask = true;
            }
        }
        return S_OK;
    }

    // ------------------------------------------------------------------------------------------------
    // Rendering

    Band makeBand(uint32_t rows) const
    {
        Band band;
        band.width = m_width;
        band.rows = rows;
        band.px.assign(static_cast<size_t>(rows) * m_width * 4, 0.0f);
        return band;
    }

    static void setBand(Band& band, uint32_t y0, uint32_t rows) noexcept
    {
        band.y0 = y0;
        band.rows = rows;
        std::fill_n(band.px.data(), static_cast<size_t>(rows) * band.width * 4, 0.0f);
    }

    LayerMode layerMode(const Item& item, bool forceNormal) const noexcept
    {
        LayerMode m;
        m.opacity = item.opacity;
        uint32_t mode = item.mode;
        if (forceNormal || isUnsupportedMode(mode) || mode == kPassThrough)
        {
            // GIMP ignores the mode of the bottom-most visible layer (xcf.txt, PROP_MODE).
            mode = mode <= kColorEraseLegacy ? kNormalLegacy : kNormal;
        }
        m.mode = mode;
        const ModeDefaults defaults = modeDefaults(mode);
        m.legacyClip = isLegacyClipMode(mode);
        m.behind = mode == kBehind || mode == kBehindLegacy;
        const auto space = [](int32_t raw, Space fallback) {
            switch (raw)
            {
            case 1:
                return Space::Linear;
            case 2: // RGB (perceptual) up to GIMP 2.10, RGB (non-linear) from XCF 23
            case 4: // RGB (perceptual) from XCF 23
                return Space::Perceptual;
            case 3:
                return Space::Lab;
            default:
                return fallback;
            }
        };
        m.blend = space(item.blendSpace, defaults.blend);
        m.composite = space(item.compositeSpace, defaults.composite);
        if (m.composite == Space::Lab)
        {
            m.composite = Space::Linear; // not supported as a composite space
        }
        switch (item.compositeMode)
        {
        case 1:
            m.compositeMode = CompositeMode::Union;
            break;
        case 2:
            m.compositeMode = CompositeMode::ClipToBackdrop;
            break;
        case 3:
            m.compositeMode = CompositeMode::ClipToLayer;
            break;
        case 4:
            m.compositeMode = CompositeMode::Intersection;
            break;
        default:
            m.compositeMode = defaults.compositeMode;
            break;
        }
        if (forceNormal || mode == kNormalLegacy || mode == kNormal)
        {
            if (forceNormal)
            {
                m.compositeMode = CompositeMode::Union;
            }
        }
        return m;
    }

    // Composites the items of `stack` (topmost first) onto `target`, bottom to top.
    HRESULT renderStack(StreamReader& stream, const std::vector<size_t>& stack, Band& target, bool& empty,
                        uint32_t depth)
    {
        for (size_t k = stack.size(); k-- > 0;)
        {
            const Item& item = m_items[stack[k]];
            if (!item.visible || item.floating || item.opacity <= 0.0f)
            {
                continue;
            }
            if (item.group)
            {
                const bool passThrough = item.mode == kPassThrough && item.opacity >= 1.0f && !item.hasMask;
                if (passThrough)
                {
                    RETURN_IF_FAILED(renderStack(stream, item.children, target, empty, depth + 1));
                    continue;
                }
                Band& group = m_groupBands[depth];
                setBand(group, target.y0, target.rows);
                bool groupEmpty = true;
                RETURN_IF_FAILED(renderStack(stream, item.children, group, groupEmpty, depth + 1));
                if (groupEmpty)
                {
                    continue;
                }
                const bool hasMask = fillMask(stream, item, target.y0, target.rows);
                RETURN_IF_FAILED(m_maskError);
                compositeBand(layerMode(item, empty), target, group, hasMask, 0, m_width);
                empty = false;
                continue;
            }

            // Canvas columns covered by the layer.
            const int64_t x0 = std::max<int64_t>(0, item.x);
            const int64_t x1 = std::min<int64_t>(m_width, static_cast<int64_t>(item.x) + item.width);
            const int64_t y0 = std::max<int64_t>(target.y0, item.y);
            const int64_t y1 = std::min<int64_t>(target.y0 + target.rows, static_cast<int64_t>(item.y) + item.height);
            const LayerMode mode = layerMode(item, empty);
            const bool wholeBand = mode.compositeMode == CompositeMode::ClipToLayer ||
                                   mode.compositeMode == CompositeMode::Intersection;
            const bool covers = x0 < x1 && y0 < y1;
            // The layer counts as composited (GIMP's bottom-most layer rule) even when it does not
            // touch this band: the rule is about the layer stack, not about pixels.
            if (!covers && !wholeBand)
            {
                empty = false;
                continue;
            }
            m_work += static_cast<uint64_t>(wholeBand ? m_width : (x1 - x0)) * target.rows;
            RETURN_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE, m_work > kMaxWork);

            setBand(m_layerBand, target.y0, target.rows);
            if (covers)
            {
                RETURN_IF_FAILED(fillLayer(stream, item, static_cast<uint32_t>(x0), static_cast<uint32_t>(x1),
                                           static_cast<uint32_t>(y0), static_cast<uint32_t>(y1)));
            }
            const bool hasMask = fillMask(stream, item, target.y0, target.rows);
            RETURN_IF_FAILED(m_maskError);
            if (wholeBand)
            {
                compositeBand(mode, target, m_layerBand, hasMask, 0, m_width);
            }
            else
            {
                compositeRows(mode, target, m_layerBand, hasMask, static_cast<uint32_t>(x0), static_cast<uint32_t>(x1),
                              static_cast<uint32_t>(y0 - target.y0), static_cast<uint32_t>(y1 - target.y0));
            }
            empty = false;
        }
        return S_OK;
    }

    void compositeBand(const LayerMode& mode, Band& target, Band& layer, bool hasMask, uint32_t x0, uint32_t x1)
    {
        compositeRows(mode, target, layer, hasMask, x0, x1, 0, target.rows);
    }

    void compositeRows(const LayerMode& mode, Band& target, Band& layer, bool hasMask, uint32_t x0, uint32_t x1,
                       uint32_t r0, uint32_t r1)
    {
        for (uint32_t r = r0; r < r1; ++r)
        {
            for (uint32_t x = x0; x < x1; ++x)
            {
                const float mask = hasMask ? m_maskBand[static_cast<size_t>(r) * m_width + x] : 1.0f;
                compositePixel(mode, target.at(x, r), layer.at(x, r), mask);
            }
        }
    }

    // Fills m_maskBand with the item's mask for the band (0 outside the mask). False when the item has
    // no applied mask. Errors are reported in m_maskError.
    bool fillMask(StreamReader& stream, const Item& item, uint32_t bandY0, uint32_t rows)
    {
        m_maskError = S_OK;
        if (!item.hasMask)
        {
            return false;
        }
        std::fill_n(m_maskBand.data(), static_cast<size_t>(rows) * m_width, 0.0f);
        const int64_t x0 = std::max<int64_t>(0, item.x);
        const int64_t x1 = std::min<int64_t>(m_width, static_cast<int64_t>(item.x) + item.width);
        const int64_t y0 = std::max<int64_t>(bandY0, item.y);
        const int64_t y1 = std::min<int64_t>(bandY0 + rows, static_cast<int64_t>(item.y) + item.height);
        if (x0 >= x1 || y0 >= y1 || item.mask.level == 0)
        {
            return true;
        }
        m_maskError = forEachTile(stream, item, item.mask, 1, static_cast<uint32_t>(x0), static_cast<uint32_t>(x1),
                                  static_cast<uint32_t>(y0), static_cast<uint32_t>(y1),
                                  [&](std::span<const std::byte> tile, uint32_t tileW, uint32_t lx0, uint32_t ly0,
                                      uint32_t cx0, uint32_t cx1, uint32_t cy0, uint32_t cy1) {
                                      for (uint32_t cy = cy0; cy < cy1; ++cy)
                                      {
                                          const uint32_t ty = cy - static_cast<uint32_t>(item.y) - ly0;
                                          float* dst = m_maskBand.data() + static_cast<size_t>(cy - bandY0) * m_width;
                                          for (uint32_t cx = cx0; cx < cx1; ++cx)
                                          {
                                              const uint32_t tx = cx - static_cast<uint32_t>(item.x) - lx0;
                                              const size_t i = static_cast<size_t>(ty) * tileW + tx;
                                              // Layer masks are linear (gimp_babl_mask_format).
                                              const float v = sample(tile, i);
                                              dst[cx] = std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f;
                                          }
                                      }
                                  });
        return true;
    }

    // One sample (channel value) of the image precision, index in samples, as float (no transfer curve).
    float sample(std::span<const std::byte> data, size_t index) const noexcept
    {
        const std::byte* p = data.data() + index * m_precision.bytes;
        const auto b = [p](size_t i) { return static_cast<uint64_t>(std::to_integer<uint8_t>(p[i])); };
        switch (m_precision.kind)
        {
        case SampleKind::UInt:
            switch (m_precision.bytes)
            {
            case 1:
                return static_cast<float>(b(0)) / 255.0f;
            case 2:
                return static_cast<float>((b(0) << 8) | b(1)) / 65535.0f;
            default:
                return static_cast<float>(static_cast<double>((b(0) << 24) | (b(1) << 16) | (b(2) << 8) | b(3)) /
                                          4294967295.0);
            }
        case SampleKind::Half:
            return halfToFloat(static_cast<uint16_t>((b(0) << 8) | b(1)));
        case SampleKind::Float:
            return std::bit_cast<float>(static_cast<uint32_t>((b(0) << 24) | (b(1) << 16) | (b(2) << 8) | b(3)));
        default: {
            uint64_t v = 0;
            for (size_t i = 0; i < 8; ++i)
            {
                v = (v << 8) | b(i);
            }
            return static_cast<float>(std::bit_cast<double>(v));
        }
        }
    }

    // Color sample converted to linear light (precision transfer curve).
    float colorSample(std::span<const std::byte> data, size_t index) const noexcept
    {
        if (m_precision.kind == SampleKind::UInt && m_precision.bytes == 1 && !m_precision.linear)
        {
            return TransferTables::get().u8ToLinear(std::to_integer<uint8_t>(data[index]));
        }
        float v = sample(data, index);
        if (!std::isfinite(v))
        {
            return 0.0f;
        }
        return m_precision.linear ? v : TransferTables::get().toLinear(v);
    }

    HRESULT fillLayer(StreamReader& stream, const Item& item, uint32_t x0, uint32_t x1, uint32_t y0, uint32_t y1)
    {
        if (item.pixels.level == 0)
        {
            return S_OK; // no pixel data: transparent
        }
        const uint32_t channels = channelsOf(item.type);
        const bool alpha = hasAlphaChannel(item.type);
        const bool indexed = item.type == kIndexed || item.type == kIndexeda;
        return forEachTile(
            stream, item, item.pixels, channels, x0, x1, y0, y1,
            [&](std::span<const std::byte> tile, uint32_t tileW, uint32_t lx0, uint32_t ly0, uint32_t cx0, uint32_t cx1,
                uint32_t cy0, uint32_t cy1) {
                const auto& tables = TransferTables::get();
                for (uint32_t cy = cy0; cy < cy1; ++cy)
                {
                    const uint32_t ty = cy - static_cast<uint32_t>(item.y) - ly0;
                    for (uint32_t cx = cx0; cx < cx1; ++cx)
                    {
                        const uint32_t tx = cx - static_cast<uint32_t>(item.x) - lx0;
                        const size_t s = (static_cast<size_t>(ty) * tileW + tx) * channels;
                        float* dst = m_layerBand.at(cx, cy - m_layerBand.y0);
                        if (indexed)
                        {
                            const size_t index = std::to_integer<uint8_t>(tile[s]);
                            if (index * 3 + 2 < m_palette.size())
                            {
                                for (int c = 0; c < 3; ++c)
                                {
                                    dst[c] = tables.u8ToLinear(m_palette[index * 3 + c]);
                                }
                            }
                            else
                            {
                                dst[0] = dst[1] = dst[2] = 0.0f;
                            }
                            // GIMP has no partial transparency in indexed images (xcf.txt, Layer).
                            dst[3] = alpha ? (std::to_integer<uint8_t>(tile[s + 1]) >= 128 ? 1.0f : 0.0f) : 1.0f;
                        }
                        else if (channels <= 2)
                        {
                            dst[0] = dst[1] = dst[2] = colorSample(tile, s);
                            dst[3] = alpha ? alphaSample(tile, s + 1) : 1.0f;
                        }
                        else
                        {
                            dst[0] = colorSample(tile, s);
                            dst[1] = colorSample(tile, s + 1);
                            dst[2] = colorSample(tile, s + 2);
                            dst[3] = alpha ? alphaSample(tile, s + 3) : 1.0f;
                        }
                    }
                }
            });
    }

    float alphaSample(std::span<const std::byte> data, size_t index) const noexcept
    {
        const float v = sample(data, index);
        return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f;
    }

    // Calls fn(tileBytes, tileWidth, tileLayerX, tileLayerY, canvasX0, canvasX1, canvasY0, canvasY1) for
    // every tile of `h` that intersects the canvas rectangle [x0, x1) x [y0, y1).
    template <typename Fn>
    HRESULT forEachTile(StreamReader& stream, const Item& item, const Hierarchy& h, uint32_t channels, uint32_t x0,
                        uint32_t x1, uint32_t y0, uint32_t y1, Fn&& fn)
    {
        const uint32_t cols = (h.width + kTileSize - 1) / kTileSize;
        const uint32_t rows = (h.height + kTileSize - 1) / kTileSize;
        const auto lx0 = static_cast<uint32_t>(static_cast<int64_t>(x0) - item.x);
        const auto lx1 = static_cast<uint32_t>(static_cast<int64_t>(x1) - item.x);
        const auto ly0 = static_cast<uint32_t>(static_cast<int64_t>(y0) - item.y);
        const auto ly1 = static_cast<uint32_t>(static_cast<int64_t>(y1) - item.y);
        for (uint32_t row = ly0 / kTileSize; row <= (ly1 - 1) / kTileSize && row < rows; ++row)
        {
            for (uint32_t col = lx0 / kTileSize; col <= (lx1 - 1) / kTileSize && col < cols; ++col)
            {
                const uint32_t tileX = col * kTileSize;
                const uint32_t tileY = row * kTileSize;
                const uint32_t tileW = std::min(kTileSize, h.width - tileX);
                const uint32_t tileH = std::min(kTileSize, h.height - tileY);
                RETURN_IF_FAILED(readTile(stream, h, static_cast<uint64_t>(row) * cols + col,
                                          static_cast<size_t>(tileW) * tileH * channels * m_precision.bytes));
                // Clipped in signed arithmetic: with a negative layer offset the tile starts left of / above
                // the canvas, and a cast to unsigned there would wrap and drop the whole tile.
                const int64_t tileCanvasX = static_cast<int64_t>(item.x) + tileX;
                const int64_t tileCanvasY = static_cast<int64_t>(item.y) + tileY;
                const auto cx0 = static_cast<uint32_t>(std::max<int64_t>(x0, tileCanvasX));
                const auto cx1 = static_cast<uint32_t>(std::min<int64_t>(x1, tileCanvasX + tileW));
                const auto cy0 = static_cast<uint32_t>(std::max<int64_t>(y0, tileCanvasY));
                const auto cy1 = static_cast<uint32_t>(std::min<int64_t>(y1, tileCanvasY + tileH));
                fn(std::span<const std::byte>(m_tile), tileW, tileX, tileY, cx0, cx1, cy0, cy1);
            }
        }
        return S_OK;
    }

    // Reads tile `index` of the level into m_tile (`size` bytes, pixels interleaved, big-endian).
    HRESULT readTile(StreamReader& stream, const Hierarchy& h, uint64_t index, size_t size)
    {
        Cursor c(stream, h.level + 8 + index * m_pointerSize, m_pointerSize);
        const uint64_t offset = c.pointer();
        const uint64_t next = c.pointer(); // 0 after the last tile
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !c.ok() || offset == 0);
        m_tile.resize(size);

        if (m_compression == kNone)
        {
            RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, FAILED(stream.readAt(offset, m_tile)));
            return S_OK;
        }

        // Compressed size: distance to the next tile (tiles of a level are contiguous), bounded. RLE never
        // needs more than two bytes per byte of output (a one-byte literal run), plus slack.
        const uint64_t bound = static_cast<uint64_t>(size) * 2 + 64;
        uint64_t available = std::min<uint64_t>(bound, stream.size() - offset);
        if (next > offset)
        {
            available = std::min(available, next - offset);
        }
        m_packed.resize(static_cast<size_t>(available));
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, FAILED(stream.readAt(offset, m_packed)));

        if (m_compression == kRle)
        {
            RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !decodeRle(m_packed, m_tile, size / bppOfTile(h)));
            return S_OK;
        }
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !inflateTile(m_packed, m_tile));
        return S_OK;
    }

    static uint32_t bppOfTile(const Hierarchy& h) noexcept
    {
        return std::max<uint32_t>(h.bpp, 1);
    }

    // RLE (xcf.txt chapter 7; KImageFormats loadTileRLE): one stream per byte of the pixel, each holding
    // that byte for every pixel. Operations never span two streams.
    static bool decodeRle(std::span<const std::byte> in, std::span<std::byte> out, size_t pixels) noexcept
    {
        if (pixels == 0 || out.size() % pixels != 0)
        {
            return false;
        }
        const size_t bpp = out.size() / pixels;
        size_t i = 0;
        for (size_t b = 0; b < bpp; ++b)
        {
            size_t done = 0;
            while (done < pixels)
            {
                if (i >= in.size())
                {
                    return false;
                }
                const uint32_t op = std::to_integer<uint8_t>(in[i++]);
                size_t length = 0;
                bool literal = false;
                if (op <= 126)
                {
                    length = op + 1;
                }
                else if (op == 127 || op == 128)
                {
                    if (in.size() - i < 2)
                    {
                        return false;
                    }
                    length = (static_cast<size_t>(std::to_integer<uint8_t>(in[i])) << 8) | std::to_integer<uint8_t>(in[i + 1]);
                    i += 2;
                    literal = op == 128;
                }
                else
                {
                    length = 256 - op;
                    literal = true;
                }
                if (length > pixels - done)
                {
                    return false;
                }
                if (literal)
                {
                    if (in.size() - i < length)
                    {
                        return false;
                    }
                    for (size_t k = 0; k < length; ++k)
                    {
                        out[(done + k) * bpp + b] = in[i + k];
                    }
                    i += length;
                }
                else
                {
                    if (i >= in.size())
                    {
                        return false;
                    }
                    const std::byte value = in[i++];
                    for (size_t k = 0; k < length; ++k)
                    {
                        out[(done + k) * bpp + b] = value;
                    }
                }
                done += length;
            }
        }
        return true;
    }

    // zlib tile (XCF 8+): the pixels compressed as-is. Output bounded by the tile size.
    static bool inflateTile(std::span<const std::byte> in, std::span<std::byte> out) noexcept
    {
        z_stream z{};
        if (inflateInit(&z) != Z_OK)
        {
            return false;
        }
        z.next_in = reinterpret_cast<Bytef*>(const_cast<std::byte*>(in.data()));
        z.avail_in = static_cast<uInt>(in.size());
        z.next_out = reinterpret_cast<Bytef*>(out.data());
        z.avail_out = static_cast<uInt>(out.size());
        const int result = inflate(&z, Z_FINISH);
        const bool complete = z.avail_out == 0 && (result == Z_STREAM_END || result == Z_BUF_ERROR || result == Z_OK);
        inflateEnd(&z);
        return complete;
    }

    // Converts the composited band to the output format.
    void storeBand(Band& band, ImageBuffer& out) const noexcept
    {
        const auto& tables = TransferTables::get();
        // Integer outputs are sRGB-encoded, except linear images whose ICC profile is exposed (GIMP writes
        // a linear-TRC profile for them: the profile then describes the linear values).
        const bool integerOut = out.format == PixelFormat::Bgra8 || out.format == PixelFormat::Rgba16;
        const bool keepLinear = integerOut && m_precision.linear && exposesIcc();
        for (uint32_t r = 0; r < band.rows; ++r)
        {
            std::byte* line = out.pixels.data() + static_cast<size_t>(band.y0 + r) * out.stride;
            for (uint32_t x = 0; x < m_width; ++x)
            {
                const float* p = band.at(x, r);
                const float a = std::isfinite(p[3]) ? std::clamp(p[3], 0.0f, 1.0f) : 0.0f;
                float c[3];
                for (int i = 0; i < 3; ++i)
                {
                    const float v = std::isfinite(p[i]) ? p[i] : 0.0f;
                    c[i] = a == 0.0f ? 0.0f : v;
                }
                switch (out.format)
                {
                case PixelFormat::Bgra8: {
                    auto* d = reinterpret_cast<uint8_t*>(line + static_cast<size_t>(x) * 4);
                    const auto q = [&](float v) {
                        v = keepLinear ? v : tables.toSrgb(v);
                        return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
                    };
                    d[0] = q(c[2]);
                    d[1] = q(c[1]);
                    d[2] = q(c[0]);
                    d[3] = static_cast<uint8_t>(a * 255.0f + 0.5f);
                    break;
                }
                case PixelFormat::Rgba16: {
                    auto* d = reinterpret_cast<uint16_t*>(line + static_cast<size_t>(x) * 8);
                    const auto q = [&](float v) {
                        v = keepLinear ? v : tables.toSrgb(v);
                        return static_cast<uint16_t>(std::clamp(v, 0.0f, 1.0f) * 65535.0f + 0.5f);
                    };
                    d[0] = q(c[0]);
                    d[1] = q(c[1]);
                    d[2] = q(c[2]);
                    d[3] = static_cast<uint16_t>(a * 65535.0f + 0.5f);
                    break;
                }
                case PixelFormat::RgbaHalf: {
                    auto* d = reinterpret_cast<uint16_t*>(line + static_cast<size_t>(x) * 8);
                    d[0] = floatToHalf(c[0]);
                    d[1] = floatToHalf(c[1]);
                    d[2] = floatToHalf(c[2]);
                    d[3] = floatToHalf(a);
                    break;
                }
                case PixelFormat::RgbaFloat: {
                    auto* d = reinterpret_cast<float*>(line + static_cast<size_t>(x) * 16);
                    d[0] = c[0];
                    d[1] = c[1];
                    d[2] = c[2];
                    d[3] = a;
                    break;
                }
                }
            }
        }
    }

    bool exposesIcc() const noexcept
    {
        return m_icc.size() >= 20 && std::to_integer<uint8_t>(m_icc[16]) == 'R' &&
               std::to_integer<uint8_t>(m_icc[17]) == 'G' && std::to_integer<uint8_t>(m_icc[18]) == 'B' &&
               std::to_integer<uint8_t>(m_icc[19]) == ' ';
    }

    ImageInfo m_info;
    uint32_t m_version = 0;
    uint32_t m_pointerSize = 4;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    uint32_t m_baseType = 0;
    Precision m_precision;
    uint8_t m_compression = kRle; // GIMP's default when the property is missing (KImageFormats)
    double m_dpiX = 96.0;
    double m_dpiY = 96.0;
    std::vector<uint8_t> m_palette;
    std::vector<std::byte> m_icc;
    std::vector<std::byte> m_exif;
    std::vector<std::byte> m_xmp;
    std::string m_comment;
    std::vector<Item> m_items;
    std::vector<size_t> m_roots;
    uint32_t m_depth = 0;

    // Decoding state.
    uint64_t m_work = 0;
    Band m_layerBand;
    std::vector<float> m_maskBand;
    std::vector<Band> m_groupBands;
    std::vector<std::byte> m_tile;
    std::vector<std::byte> m_packed;
    HRESULT m_maskError = S_OK;
};

} // namespace

std::unique_ptr<Backend> createXcfBackend()
{
    return std::make_unique<XcfBackend>();
}

} // namespace wickit::layers

// BPG (Better Portable Graphics, bellard.org/bpg, specification 0.9.5) backend.
//
// The BPG container is parsed here (bounded reads, ByteReader); the HEVC bitstream is decoded by
// the libheif HEVC decoder plugin loaded next to img_heif.dll (heif-ffmpegdec.dll: libavcodec's
// maintained HEVC decoder), driven directly through its plugin interface (libheif/heif_plugin.h).
// libbpg's own decoder (a 2014 fork of FFmpeg's HEVC decoder, unmaintained) is not used:
// docs/notes/bpg.md. Without an HEVC plugin (release preset, CLAUDE.md §3.3) open() fails and
// formats.toml `requires_any` keeps .bpg unregistered.
//
// BPG stores no VPS/SPS: a short "hevc_header" holds the SPS fields that are not implied by the
// picture header. We rebuild a standard VPS + SPS from it (spec §3.2) for the colour stream and,
// when there is an alpha (or CMYK "W") plane, for a second monochrome stream whose NAL units carry
// nuh_layer_id = 1 in the file (rewritten to 0 before decoding).
//
// Output: 8-bit files -> BGRA8, 9 to 12 bits -> RGBA16. The chroma upsampling filters, the colour
// conversions (YCbCr BT.601/709/2020, RGB, YCgCo, limited or full range) and the alpha division
// for premultiplied files reproduce libbpg 0.9.8 (libbpg.c, MIT, Fabrice Bellard), so that our
// pixels match the reference decoder. CMYK files (W plane) are converted to RGB as R*W, G*W, B*W
// (spec §3.2, exact rounding instead of libbpg's ">> bit_depth"). ICC profile (extension tag 2)
// exposed; thumbnail extension (tag 4, a nested BPG) used as the embedded thumbnail; animations
// expose every frame (frame durations, loop count, EXIF and XMP are not exposed: no metadata
// reader in core yet). 13- and 14-bit files are refused (libavcodec decodes HEVC up to 12 bits).

#include <windows.h>
#include <wincodec.h>

#include <libheif/heif.h>
#include <libheif/heif_plugin.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <wil/result_macros.h>

#include "heif/backends.h"
#include "library.h"
#include "wickit/core/byte_reader.h"

namespace wickit::heif
{
namespace
{

constexpr uint32_t kMagic = 0x425047FB;
// Extension data (ICC, EXIF, XMP, thumbnail) read at open(): bounded.
constexpr uint32_t kMaxExtensionBytes = 64u << 20;
constexpr size_t kMaxMetadataBytes = 8u << 20;
// hevc_header_and_data read into memory at decode (or at open for animations).
constexpr uint64_t kMaxDataBytes = 512ull << 20;
constexpr size_t kMaxFrames = 65536;
// Fixed part of the header: magic, 2 flag bytes, up to 4 ue7(32) of at most 5 bytes.
constexpr size_t kMaxFixedHeader = 4 + 2 + 4 * 5;
// Bytes appended to the last NAL unit of an open-ended file to detect a truncation (no zero byte:
// no start code, no trailing_zero_8bits). See BpgImage::checkTail.
constexpr std::array<uint8_t, 16> kTailProbe = {0x5A, 0xC3, 0x96, 0x3C, 0xA5, 0x69, 0xF0, 0x0F,
                                                0x81, 0x7E, 0x24, 0xDB, 0x42, 0xBD, 0x99, 0x66};

// ------------------------------------------------------------------------------- bit tools

// ue7(32): big-endian groups of 7 bits, high bit set on every byte but the last; the shortest
// encoding only (spec §2).
std::optional<uint32_t> readUe7(ByteReader& r) noexcept
{
    uint32_t value = 0;
    for (int i = 0; i < 5; ++i)
    {
        const auto b = r.u8();
        if (!b || (i == 0 && *b == 0x80) || value > (UINT32_MAX >> 7))
        {
            return std::nullopt;
        }
        value = (value << 7) | (*b & 0x7Fu);
        if ((*b & 0x80) == 0)
        {
            return value;
        }
    }
    return std::nullopt;
}

class BitReader
{
  public:
    explicit BitReader(std::span<const std::byte> data) noexcept : m_data(data)
    {
    }
    std::optional<uint32_t> bits(int count) noexcept
    {
        uint32_t v = 0;
        for (int i = 0; i < count; ++i)
        {
            if (m_pos >= m_data.size() * 8)
            {
                return std::nullopt;
            }
            const uint32_t bit = (static_cast<uint32_t>(m_data[m_pos / 8]) >> (7 - m_pos % 8)) & 1;
            v = (v << 1) | bit;
            ++m_pos;
        }
        return v;
    }
    // ue(v), at most 31 leading zeros.
    std::optional<uint32_t> ue() noexcept
    {
        int zeros = 0;
        for (;;)
        {
            const auto b = bits(1);
            if (!b)
            {
                return std::nullopt;
            }
            if (*b)
            {
                break;
            }
            if (++zeros > 31)
            {
                return std::nullopt;
            }
        }
        const auto rest = bits(zeros);
        if (!rest)
        {
            return std::nullopt;
        }
        return static_cast<uint32_t>(((uint64_t{1} << zeros) - 1) + *rest);
    }

  private:
    std::span<const std::byte> m_data;
    size_t m_pos = 0;
};

// RBSP writer for the rebuilt parameter sets.
class BitWriter
{
  public:
    void put(int count, uint64_t value)
    {
        for (int i = count - 1; i >= 0; --i)
        {
            m_acc = static_cast<uint8_t>((m_acc << 1) | ((value >> i) & 1));
            if (++m_bits == 8)
            {
                m_bytes.push_back(m_acc);
                m_acc = 0;
                m_bits = 0;
            }
        }
    }
    void ue(uint32_t value)
    {
        const uint64_t v = uint64_t{value} + 1;
        const int length = static_cast<int>(std::bit_width(v));
        put(length - 1, 0);
        put(length, v);
    }
    // rbsp_trailing_bits, then the NAL unit (2-byte header, emulation prevention).
    std::vector<uint8_t> nal(uint8_t type)
    {
        put(1, 1);
        while (m_bits != 0)
        {
            put(1, 0);
        }
        std::vector<uint8_t> out{static_cast<uint8_t>(type << 1), 1};
        int zeros = 0;
        for (const uint8_t b : m_bytes)
        {
            if (zeros >= 2 && b <= 3)
            {
                out.push_back(3);
                zeros = 0;
            }
            out.push_back(b);
            zeros = b == 0 ? zeros + 1 : 0;
        }
        return out;
    }

  private:
    std::vector<uint8_t> m_bytes;
    uint8_t m_acc = 0;
    int m_bits = 0;
};

// ----------------------------------------------------------------------------------- header

struct Header
{
    uint32_t width = 0;
    uint32_t height = 0;
    uint8_t pixelFormat = 0; // 0 gray, 1 4:2:0, 2 4:2:2, 3 4:4:4, 4 4:2:0 MPEG2, 5 4:2:2 MPEG2
    uint8_t bitDepth = 8;
    uint8_t colorSpace = 0; // 0 YCbCr 601, 1 RGB, 2 YCgCo, 3 YCbCr 709, 4 YCbCr 2020
    bool alpha1 = false;
    bool alpha2 = false;
    bool limitedRange = false;
    bool animation = false;
    uint32_t pictureDataLength = 0; // 0: up to the end of the file
    uint64_t dataOffset = 0;        // hevc_header_and_data
    uint64_t dataSize = 0;
    std::vector<std::byte> icc;
    std::vector<std::byte> exif;      // EXIF extension (tag 1)
    std::vector<std::byte> xmp;       // XMP extension (tag 3)
    std::vector<std::byte> thumbnail; // nested BPG file (tag 4)

    [[nodiscard]] bool extraPlane() const noexcept
    {
        return alpha1 || alpha2;
    }
    [[nodiscard]] bool hasAlpha() const noexcept
    {
        return alpha1;
    }
    [[nodiscard]] bool premultiplied() const noexcept
    {
        return alpha1 && alpha2;
    }
    [[nodiscard]] bool wPlane() const noexcept
    {
        return !alpha1 && alpha2;
    }
    [[nodiscard]] uint32_t chromaFormatIdc() const noexcept
    {
        constexpr uint8_t kIdc[6] = {0, 1, 2, 3, 1, 2};
        return kIdc[pixelFormat];
    }
    // Horizontal chroma position: JPEG (between luma samples) or MPEG2 (co-sited).
    [[nodiscard]] bool chromaCosited() const noexcept
    {
        return pixelFormat >= 4;
    }
};

struct FixedPart
{
    size_t length = 0; // bytes of the fixed part, extension_data_length included
    uint32_t extensionLength = 0;
    bool extensionPresent = false;
};

// Magic, flags, sizes, picture_data_length and extension_data_length.
HRESULT parseFixed(std::span<const std::byte> bytes, Header& h, FixedPart& fixed) noexcept
{
    ByteReader r(bytes);
    const auto magic = r.u32be();
    RETURN_HR_IF_EXPECTED(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, !magic || *magic != kMagic);
    const auto flags1 = r.u8();
    const auto flags2 = r.u8();
    RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !flags1 || !flags2);
    h.pixelFormat = static_cast<uint8_t>(*flags1 >> 5);
    h.alpha1 = ((*flags1 >> 4) & 1) != 0;
    h.bitDepth = static_cast<uint8_t>((*flags1 & 0x0F) + 8);
    h.colorSpace = static_cast<uint8_t>(*flags2 >> 4);
    fixed.extensionPresent = ((*flags2 >> 3) & 1) != 0;
    h.alpha2 = ((*flags2 >> 2) & 1) != 0;
    h.limitedRange = ((*flags2 >> 1) & 1) != 0;
    h.animation = (*flags2 & 1) != 0;
    RETURN_HR_IF(WINCODEC_ERR_BADHEADER, h.pixelFormat > 5 || h.bitDepth > 14 || h.colorSpace > 4);
    RETURN_HR_IF(WINCODEC_ERR_BADHEADER, h.pixelFormat == 0 && (h.colorSpace != 0 || h.wPlane()));

    const auto width = readUe7(r);
    const auto height = readUe7(r);
    const auto dataLength = readUe7(r);
    RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !width || !height || !dataLength || *width == 0 || *height == 0);
    h.width = *width;
    h.height = *height;
    h.pictureDataLength = *dataLength;
    fixed.extensionLength = 0;
    if (fixed.extensionPresent)
    {
        const auto ext = readUe7(r);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !ext || *ext > kMaxExtensionBytes);
        fixed.extensionLength = *ext;
    }
    fixed.length = r.position();
    return S_OK;
}

// extension_data(): ICC and thumbnail kept, animation control checked (spec §3.1).
HRESULT parseExtensions(std::span<const std::byte> bytes, Header& h, bool keepThumbnail) noexcept
try
{
    ByteReader r(bytes);
    bool animationControl = false;
    while (r.remaining() > 0)
    {
        const auto tag = readUe7(r);
        const auto length = readUe7(r);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !tag || !length);
        const auto payload = r.bytes(*length);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !payload);
        switch (*tag)
        {
        case 2: // ICC profile
            h.icc.assign(payload->begin(), payload->end());
            break;
        case 4: // thumbnail, itself a BPG file
            if (keepThumbnail)
            {
                h.thumbnail.assign(payload->begin(), payload->end());
            }
            break;
        case 5: // animation control: loop_count, frame_period_num, frame_period_den (ue7(16))
        {
            ByteReader a(*payload);
            const auto loops = readUe7(a);
            const auto num = readUe7(a);
            const auto den = readUe7(a);
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !loops || !num || !den || *loops > 0xFFFF || *num == 0 ||
                                                     *num > 0xFFFF || *den == 0 || *den > 0xFFFF);
            animationControl = true;
            break;
        }
        case 1: // EXIF: a TIFF structure, with or without the "Exif\0\0" prefix (checked by the core)
        case 3: // XMP packet
            if (payload->size() <= kMaxMetadataBytes)
            {
                (*tag == 1 ? h.exif : h.xmp).assign(payload->begin(), payload->end());
            }
            break;
        default: // unknown tags are ignored (a decoder must skip them, spec §3.1)
            break;
        }
    }
    // Like libbpg: an animation needs its control extension.
    RETURN_HR_IF(WINCODEC_ERR_BADHEADER, h.animation && !animationControl);
    return S_OK;
}
CATCH_RETURN()

// --------------------------------------------------------------------------------- HEVC data

struct SpsFields
{
    uint32_t log2MinCb = 3;
    uint32_t diffMaxMinCb = 0;
    uint32_t log2MinTb = 2;
    uint32_t diffMaxMinTb = 0;
    uint32_t depthIntra = 0;
    uint32_t sao = 0;
    uint32_t pcm = 0;
    uint32_t pcmBitsLuma = 0, pcmBitsChroma = 0, pcmLog2Min = 0, pcmDiff = 0, pcmLoopFilterDisabled = 0;
    uint32_t strongIntraSmoothing = 0;
    uint32_t extension = 0;
    uint32_t rangeExtension = 0;
    uint32_t rangeFlags = 0; // 9 bits
};

// hevc_header(): ue7 length, then the SPS fields (spec §3.1). Advances `r` past it.
HRESULT parseHevcHeader(ByteReader& r, uint8_t bitDepth, SpsFields& s) noexcept
{
    const auto length = readUe7(r);
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !length);
    const auto body = r.bytes(*length);
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !body);
    BitReader b(*body);
    const auto cb = b.ue();
    const auto diffCb = b.ue();
    const auto tb = b.ue();
    const auto diffTb = b.ue();
    const auto depth = b.ue();
    const auto sao = b.bits(1);
    const auto pcm = b.bits(1);
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !cb || !diffCb || !tb || !diffTb || !depth || !sao || !pcm);
    s.log2MinCb = *cb + 3;
    s.diffMaxMinCb = *diffCb;
    s.log2MinTb = *tb + 2;
    s.diffMaxMinTb = *diffTb;
    s.depthIntra = *depth;
    s.sao = *sao;
    s.pcm = *pcm;
    // HEVC ranges: coding blocks 8..64, transform blocks 4..32 and smaller than the minimum CB.
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, s.log2MinCb > 6 || s.log2MinCb + s.diffMaxMinCb > 6 || s.log2MinTb > 5 ||
                                            s.log2MinTb + s.diffMaxMinTb > 5 || s.log2MinTb >= s.log2MinCb ||
                                            s.depthIntra > 4);
    if (s.pcm)
    {
        const auto luma = b.bits(4);
        const auto chroma = b.bits(4);
        const auto log2Min = b.ue();
        const auto diff = b.ue();
        const auto loop = b.bits(1);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !luma || !chroma || !log2Min || !diff || !loop);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, *luma + 1u > bitDepth || *chroma + 1u > bitDepth || *log2Min > 2 ||
                                                *log2Min + *diff > 2);
        s.pcmBitsLuma = *luma;
        s.pcmBitsChroma = *chroma;
        s.pcmLog2Min = *log2Min;
        s.pcmDiff = *diff;
        s.pcmLoopFilterDisabled = *loop;
    }
    const auto strong = b.bits(1);
    const auto extension = b.bits(1);
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !strong || !extension);
    s.strongIntraSmoothing = *strong;
    s.extension = *extension;
    if (s.extension)
    {
        const auto range = b.bits(1);
        const auto others = b.bits(7);
        // Multilayer, 3D, SCC extensions and sps_extension_4bits would need data BPG cannot carry.
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !range || !others || *others != 0);
        s.rangeExtension = *range;
        if (s.rangeExtension)
        {
            const auto flags = b.bits(9);
            RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !flags);
            s.rangeFlags = *flags;
        }
    }
    return S_OK;
}

void putProfileTierLevel(BitWriter& w)
{
    w.put(2, 0);          // general_profile_space
    w.put(1, 0);          // general_tier_flag
    w.put(5, 4);          // general_profile_idc: format range extensions (spec §3.3: Main 4:4:4 16 Still Picture)
    w.put(32, 1u << 27);  // general_profile_compatibility_flag[4]
    w.put(4, 0b1001);     // progressive_source, interlaced_source, non_packed_constraint, frame_only_constraint
    w.put(43, 0);         // general_*_constraint_flags
    w.put(1, 0);          // general_inbld_flag / reserved
    w.put(8, 186);        // general_level_idc: 6.2
}

// VPS + SPS (Annex B payloads without start code) implied by the BPG header (spec §3.2).
void buildParameterSets(const SpsFields& s, uint32_t width, uint32_t height, uint32_t chromaFormatIdc,
                        uint32_t bitDepth, std::vector<uint8_t>& vps, std::vector<uint8_t>& sps)
{
    {
        BitWriter w;
        w.put(4, 0);      // vps_video_parameter_set_id
        w.put(1, 1);      // vps_base_layer_internal_flag
        w.put(1, 1);      // vps_base_layer_available_flag
        w.put(6, 0);      // vps_max_layers_minus1
        w.put(3, 0);      // vps_max_sub_layers_minus1
        w.put(1, 1);      // vps_temporal_id_nesting_flag
        w.put(16, 0xFFFF);
        putProfileTierLevel(w);
        w.put(1, 1);      // vps_sub_layer_ordering_info_present_flag
        w.ue(1);          // vps_max_dec_pic_buffering_minus1: DPB of 2 (animations, spec §3.3)
        w.ue(0);          // vps_max_num_reorder_pics
        w.ue(0);          // vps_max_latency_increase_plus1
        w.put(6, 0);      // vps_max_layer_id
        w.ue(0);          // vps_num_layer_sets_minus1
        w.put(1, 0);      // vps_timing_info_present_flag
        w.put(1, 0);      // vps_extension_flag
        vps = w.nal(32);
    }
    const uint32_t cbSize = 1u << s.log2MinCb;
    BitWriter w;
    w.put(4, 0); // sps_video_parameter_set_id
    w.put(3, 0); // sps_max_sub_layers_minus1
    w.put(1, 1); // sps_temporal_id_nesting_flag
    putProfileTierLevel(w);
    w.ue(0); // sps_seq_parameter_set_id
    w.ue(chromaFormatIdc);
    if (chromaFormatIdc == 3)
    {
        w.put(1, 0); // separate_colour_plane_flag
    }
    w.ue(static_cast<uint32_t>((uint64_t{width} + cbSize - 1) / cbSize * cbSize));
    w.ue(static_cast<uint32_t>((uint64_t{height} + cbSize - 1) / cbSize * cbSize));
    w.put(1, 0); // conformance_window_flag: cropped by us
    w.ue(bitDepth - 8);
    w.ue(bitDepth - 8);
    w.ue(4);     // log2_max_pic_order_cnt_lsb_minus4
    w.put(1, 1); // sps_sub_layer_ordering_info_present_flag
    w.ue(1);
    w.ue(0);
    w.ue(0);
    w.ue(s.log2MinCb - 3);
    w.ue(s.diffMaxMinCb);
    w.ue(s.log2MinTb - 2);
    w.ue(s.diffMaxMinTb);
    w.ue(s.depthIntra); // max_transform_hierarchy_depth_inter = intra
    w.ue(s.depthIntra);
    w.put(1, 0); // scaling_list_enabled_flag
    w.put(1, 1); // amp_enabled_flag
    w.put(1, s.sao);
    w.put(1, s.pcm);
    if (s.pcm)
    {
        w.put(4, s.pcmBitsLuma);
        w.put(4, s.pcmBitsChroma);
        w.ue(s.pcmLog2Min);
        w.ue(s.pcmDiff);
        w.put(1, s.pcmLoopFilterDisabled);
    }
    w.ue(0);     // num_short_term_ref_pic_sets
    w.put(1, 0); // long_term_ref_pics_present_flag
    w.put(1, 1); // sps_temporal_mvp_enabled_flag
    w.put(1, s.strongIntraSmoothing);
    w.put(1, 0); // vui_parameters_present_flag
    w.put(1, s.extension);
    if (s.extension)
    {
        w.put(1, s.rangeExtension);
        w.put(7, 0); // multilayer, 3d, scc, 4bits
        if (s.rangeExtension)
        {
            w.put(9, s.rangeFlags);
        }
    }
    sps = w.nal(33);
}

// One NAL unit (without start code) inside the file data.
struct Nal
{
    size_t offset = 0;
    size_t size = 0;
};
using AccessUnit = std::vector<Nal>;

bool isVcl(uint8_t type) noexcept
{
    return type < 32;
}
// Non-VCL NAL units that start a new access unit once the current one has a slice (H.265 §7.4.2.4.4).
bool startsAccessUnit(uint8_t type) noexcept
{
    return (type >= 32 && type <= 35) || type == 39 || (type >= 41 && type <= 44) || (type >= 48 && type <= 55);
}

struct Stream
{
    std::vector<uint8_t> vps;
    std::vector<uint8_t> sps;
    std::vector<AccessUnit> units;
    AccessUnit current;
    bool currentHasSlice = false;

    void add(const Nal& nal, uint8_t type, bool firstSlice)
    {
        if (currentHasSlice && ((isVcl(type) && firstSlice) || startsAccessUnit(type)))
        {
            units.push_back(std::move(current));
            current.clear();
            currentHasSlice = false;
        }
        current.push_back(nal);
        currentHasSlice = currentHasSlice || isVcl(type);
    }
    void finish()
    {
        if (currentHasSlice)
        {
            units.push_back(std::move(current));
        }
        current.clear();
        currentHasSlice = false;
    }
};

struct ImageDeleter
{
    void operator()(heif_image* i) const noexcept
    {
        heif_image_release(i);
    }
};
using ImagePtr = std::unique_ptr<heif_image, ImageDeleter>;

// One decoder instance of the HEVC plugin, fed with whole access units.
class PluginDecoder
{
  public:
    PluginDecoder() = default;
    PluginDecoder(const PluginDecoder&) = delete;
    PluginDecoder& operator=(const PluginDecoder&) = delete;
    ~PluginDecoder()
    {
        if (m_decoder != nullptr)
        {
            m_plugin->free_decoder(m_decoder);
        }
    }

    HRESULT open(const heif_decoder_plugin* plugin, const heif_security_limits* limits) noexcept
    {
        m_plugin = plugin;
        heif_decoder_plugin_options options{};
        options.format = heif_compression_HEVC;
        options.strict_decoding = 1;
        options.num_threads = 1;
        options.limits = limits;
        m_limits = limits;
        void* decoder = nullptr;
        const heif_error err = plugin->new_decoder2(&decoder, &options);
        m_decoder = decoder;
        RETURN_HR_IF(WINCODEC_ERR_COMPONENTINITIALIZEFAILURE, err.code != heif_error_Ok || decoder == nullptr);
        return S_OK;
    }

    // `units` as 4-byte big-endian length-prefixed NAL units (the plugin's input format); the
    // parameter sets go in front of the first one. The NAL unit at offset `padded`, if any, gets
    // kTailProbe appended (truncation check, BpgImage::checkTail).
    HRESULT pushAll(std::span<const std::byte> data, const Stream& stream, size_t count, size_t padded = SIZE_MAX)
    try
    {
        std::vector<uint8_t> packet;
        auto append = [&](const uint8_t* p, size_t n, std::span<const uint8_t> extra) {
            const size_t total = n + extra.size();
            packet.push_back(static_cast<uint8_t>(total >> 24));
            packet.push_back(static_cast<uint8_t>(total >> 16));
            packet.push_back(static_cast<uint8_t>(total >> 8));
            packet.push_back(static_cast<uint8_t>(total));
            packet.insert(packet.end(), p, p + n);
            packet.insert(packet.end(), extra.begin(), extra.end());
        };
        for (size_t i = 0; i < count; ++i)
        {
            packet.clear();
            if (i == 0)
            {
                append(stream.vps.data(), stream.vps.size(), {});
                append(stream.sps.data(), stream.sps.size(), {});
            }
            for (const Nal& nal : stream.units[i])
            {
                append(reinterpret_cast<const uint8_t*>(data.data()) + nal.offset, nal.size,
                       nal.offset == padded ? std::span<const uint8_t>(kTailProbe) : std::span<const uint8_t>{});
            }
            RETURN_HR_IF(WINCODEC_ERR_BADIMAGE,
                         m_plugin->push_data2(m_decoder, packet.data(), packet.size(), i).code != heif_error_Ok);
        }
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, m_plugin->flush_data(m_decoder).code != heif_error_Ok);
        m_inputs = count + 1;
        return S_OK;
    }
    CATCH_RETURN()

    // Next decoded picture, in decoding order (no reordering: P slices only, spec §3.3).
    HRESULT next(ImagePtr& image) noexcept
    {
        image.reset();
        // Every call consumes at most one queued input; a few more drain the decoder.
        while (m_calls < m_inputs + 4)
        {
            ++m_calls;
            heif_image* raw = nullptr;
            uintptr_t user = 0;
            const heif_error err = m_plugin->decode_next_image2(m_decoder, &raw, &user, m_limits);
            image.reset(raw);
            RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, err.code != heif_error_Ok);
            if (image)
            {
                return S_OK;
            }
        }
        return WINCODEC_ERR_BADIMAGE; // fewer pictures than access units
    }

  private:
    const heif_decoder_plugin* m_plugin = nullptr;
    const heif_security_limits* m_limits = nullptr;
    void* m_decoder = nullptr;
    size_t m_inputs = 0;
    size_t m_calls = 0;
};

// ------------------------------------------------------------------------------ conversion

// Planes of a decoded picture, cropped to the BPG picture size by the readers below.
struct Plane
{
    const uint8_t* data = nullptr;
    size_t stride = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    bool wide = false; // 16-bit samples

    [[nodiscard]] int32_t at(uint32_t x, uint32_t y) const noexcept
    {
        const uint8_t* row = data + y * stride;
        return wide ? static_cast<int32_t>(row[x * 2] | (row[x * 2 + 1] << 8)) : row[x];
    }
};

HRESULT getPlane(const heif_image* image, heif_channel channel, uint32_t minWidth, uint32_t minHeight,
                 uint32_t bitDepth, Plane& plane) noexcept
{
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !heif_image_has_channel(image, channel));
    const int w = heif_image_get_width(image, channel);
    const int h = heif_image_get_height(image, channel);
    const int bits = heif_image_get_bits_per_pixel_range(image, channel);
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, w < 0 || h < 0 || static_cast<uint32_t>(w) < minWidth ||
                                            static_cast<uint32_t>(h) < minHeight || bits != static_cast<int>(bitDepth));
    size_t stride = 0;
    plane.data = heif_image_get_plane_readonly2(image, channel, &stride);
    plane.wide = bitDepth > 8;
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, plane.data == nullptr || stride < static_cast<size_t>(w) * (plane.wide ? 2 : 1));
    plane.stride = stride;
    plane.width = minWidth;
    plane.height = minHeight;
    return S_OK;
}

// libbpg's ColorConvertState (convert_init in libbpg.c).
struct Converter
{
    int64_t cOne = 0, cRnd = 0, yOne = 0, yOffset = 0;
    int64_t crR = 0, cbG = 0, crG = 0, cbB = 0;
    int shift = 0;
    int32_t center = 0;
    int32_t outMax = 0;

    Converter(int inBits, int outBits, uint8_t colorSpace, bool limited) noexcept
    {
        shift = 30 - outBits;
        const double inMax = static_cast<double>((1 << inBits) - 1);
        outMax = (1 << outBits) - 1;
        const double mult = outMax * static_cast<double>(1 << shift) / inMax;
        double multY = mult;
        double multC = mult;
        if (limited)
        {
            multY = outMax * static_cast<double>(1 << shift) / static_cast<double>(219 << (inBits - 8));
            multC = outMax * static_cast<double>(1 << shift) / static_cast<double>(224 << (inBits - 8));
        }
        double kr = 0.299;
        double kb = 0.114;
        if (colorSpace == 3)
        {
            kr = 0.2126;
            kb = 0.0722;
        }
        else if (colorSpace == 4)
        {
            kr = 0.2627;
            kb = 0.0593;
        }
        crR = std::lrint(2 * (1 - kr) * multC);
        cbG = std::lrint(2 * kb * (1 - kb) / (1 - kb - kr) * multC);
        crG = std::lrint(2 * kr * (1 - kr) / (1 - kb - kr) * multC);
        cbB = std::lrint(2 * (1 - kb) * multC);
        cOne = std::lrint(mult);
        cRnd = int64_t{1} << (shift - 1);
        center = 1 << (inBits - 1);
        if (limited)
        {
            yOne = std::lrint(multY);
            yOffset = -(int64_t{16} << (inBits - 8)) * yOne + cRnd;
        }
        else
        {
            yOne = cOne;
            yOffset = cRnd;
        }
    }
    [[nodiscard]] int32_t clamp(int64_t v) const noexcept
    {
        return static_cast<int32_t>(std::clamp<int64_t>(v >> shift, 0, outMax));
    }
};

// libbpg's 2x interpolation filters (libbpg.c: interp2p0_*, interp2p1_*, interp2_vh).
constexpr std::array<int32_t, 7> kPhaseHalf = {-1, 4, -10, 57, 18, -6, 2}; // IP1C0..IP1C6

// Horizontal 2x upsampling of `n2` samples `t` (index clamped at the edges) into `n` outputs.
// `fracBits` is the number of fractional bits of `t` beyond `bits` (0 for plain samples, 6 + ...).
void upsampleRow(const int32_t* t, uint32_t n2, uint32_t n, bool cosited, int bits, int extraBits, int32_t* out) noexcept
{
    auto s = [&](int64_t i) { return t[std::clamp<int64_t>(i, 0, int64_t{n2} - 1)]; };
    const int32_t pixelMax = (1 << bits) - 1;
    auto clampPix = [&](int32_t v) { return std::clamp(v, 0, pixelMax); };
    const int shift1 = 6 + extraBits;
    const int32_t offset1 = 1 << (shift1 - 1);
    for (uint32_t k = 0; 2 * k < n; ++k)
    {
        const int64_t i = k;
        if (cosited)
        {
            const int32_t shift0 = extraBits;
            const int32_t offset0 = shift0 > 0 ? (1 << shift0) >> 1 : 0;
            out[2 * k] = clampPix((s(i) + offset0) >> shift0);
            if (2 * k + 1 < n)
            {
                const int32_t sum = (s(i - 3) + s(i + 4)) * -1 + (s(i - 2) + s(i + 3)) * 4 + (s(i - 1) + s(i + 2)) * -11 +
                                    (s(i) + s(i + 1)) * 40;
                out[2 * k + 1] = clampPix((sum + offset1) >> shift1);
            }
        }
        else
        {
            int32_t even = 0;
            int32_t odd = 0;
            for (int j = 0; j < 7; ++j)
            {
                even += s(i - 3 + j) * kPhaseHalf[6 - j];
                odd += s(i - 3 + j) * kPhaseHalf[j];
            }
            out[2 * k] = clampPix((even + offset1) >> shift1);
            if (2 * k + 1 < n)
            {
                out[2 * k + 1] = clampPix((odd + offset1) >> shift1);
            }
        }
    }
}

// Chroma row `y` (luma coordinates) of `plane`, upsampled to `width` samples.
void chromaRow(const Plane& plane, const Header& h, uint32_t y, std::vector<int32_t>& tmp, int32_t* out) noexcept
{
    const uint32_t width = h.width;
    const uint32_t fmt = h.chromaFormatIdc();
    const int bits = h.bitDepth;
    if (fmt == 3)
    {
        for (uint32_t x = 0; x < width; ++x)
        {
            out[x] = plane.at(x, y);
        }
        return;
    }
    const uint32_t w2 = (width + 1) / 2;
    if (fmt == 2) // 4:2:2: horizontal only, on plain samples
    {
        for (uint32_t i = 0; i < w2; ++i)
        {
            tmp[i] = plane.at(i, y);
        }
        upsampleRow(tmp.data(), w2, width, h.chromaCosited(), bits, 0, out);
        return;
    }
    // 4:2:0: vertical filter first (chroma between two luma rows), kept with 14 - bits extra
    // fractional bits, then horizontal.
    const uint32_t h2 = (h.height + 1) / 2;
    const int64_t y2 = y >> 1;
    const bool frac = (y & 1) != 0;
    const int vshift = bits - 8;
    const int32_t rnd = (1 << vshift) >> 1;
    for (uint32_t i = 0; i < w2; ++i)
    {
        int32_t sum = 0;
        for (int j = 0; j < 7; ++j)
        {
            const auto row = static_cast<uint32_t>(std::clamp<int64_t>(y2 - 3 + j, 0, int64_t{h2} - 1));
            sum += plane.at(i, row) * (frac ? kPhaseHalf[j] : kPhaseHalf[6 - j]);
        }
        tmp[i] = (sum + rnd) >> vshift;
    }
    upsampleRow(tmp.data(), w2, width, h.chromaCosited(), bits, 14 - bits, out);
}

// Writes one output row (BGRA8 or RGBA16) from the decoded planes.
template <typename Sample>
void convertRow(const Header& h, const Converter& cvt, const int32_t* yRow, const int32_t* cb, const int32_t* cr,
                const int32_t* extra, Sample* dst) noexcept
{
    constexpr bool kEight = sizeof(Sample) == 1;
    const int32_t outMax = cvt.outMax;
    for (uint32_t x = 0; x < h.width; ++x)
    {
        int32_t r = 0;
        int32_t g = 0;
        int32_t b = 0;
        const int64_t yv = yRow[x];
        if (h.pixelFormat == 0)
        {
            r = g = b = cvt.clamp(yv * cvt.yOne + cvt.yOffset);
        }
        else
        {
            switch (h.colorSpace)
            {
            case 1: // RGB: G in Y, B in Cb, R in Cr
                r = cvt.clamp(int64_t{cr[x]} * cvt.yOne + cvt.yOffset);
                g = cvt.clamp(yv * cvt.yOne + cvt.yOffset);
                b = cvt.clamp(int64_t{cb[x]} * cvt.yOne + cvt.yOffset);
                break;
            case 2: // YCgCo: Cg in Cb, Co in Cr
            {
                const int64_t cg = cb[x] - cvt.center;
                const int64_t co = cr[x] - cvt.center;
                r = cvt.clamp((yv - cg + co) * cvt.yOne + cvt.yOffset);
                g = cvt.clamp((yv + cg) * cvt.yOne + cvt.yOffset);
                b = cvt.clamp((yv - cg - co) * cvt.yOne + cvt.yOffset);
                break;
            }
            default: // YCbCr BT.601 / 709 / 2020
            {
                const int64_t y1 = yv * cvt.yOne;
                const int64_t cbv = cb[x] - cvt.center;
                const int64_t crv = cr[x] - cvt.center;
                r = cvt.clamp(y1 + cvt.crR * crv + cvt.yOffset);
                g = cvt.clamp(y1 - cvt.cbG * cbv - cvt.crG * crv + cvt.yOffset);
                b = cvt.clamp(y1 + cvt.cbB * cbv + cvt.yOffset);
                break;
            }
            }
        }
        int32_t a = outMax;
        if (h.wPlane())
        {
            // CMYK stored as R = 1 - C, G = 1 - M, B = 1 - Y, W = 1 - K: sRGB = R * W (spec §3.2).
            const int64_t wMax = (int64_t{1} << h.bitDepth) - 1;
            const int64_t w = extra[x];
            r = static_cast<int32_t>((r * w + wMax / 2) / wMax);
            g = static_cast<int32_t>((g * w + wMax / 2) / wMax);
            b = static_cast<int32_t>((b * w + wMax / 2) / wMax);
        }
        else if (h.hasAlpha())
        {
            a = static_cast<int32_t>((int64_t{extra[x]} * cvt.cOne + cvt.cRnd) >> cvt.shift); // full range
            if (h.premultiplied())
            {
                if (a == 0)
                {
                    r = g = b = outMax;
                }
                else if constexpr (kEight)
                {
                    const uint64_t inv = ((255ull << 16) + a / 2 + 128) / a;
                    auto div = [&](int32_t v) {
                        return v >= a ? 255 : static_cast<int32_t>((v * inv + (1ull << 15)) >> 16);
                    };
                    r = div(r);
                    g = div(g);
                    b = div(b);
                }
                else
                {
                    const uint64_t inv = ((65535ull << 15) + a / 2) / a;
                    auto div = [&](int32_t v) {
                        return v >= a ? 65535 : static_cast<int32_t>((v * inv + (1ull << 14)) >> 15);
                    };
                    r = div(r);
                    g = div(g);
                    b = div(b);
                }
            }
        }
        Sample* p = dst + x * 4;
        if constexpr (kEight)
        {
            p[0] = static_cast<Sample>(b);
            p[1] = static_cast<Sample>(g);
            p[2] = static_cast<Sample>(r);
        }
        else
        {
            p[0] = static_cast<Sample>(r);
            p[1] = static_cast<Sample>(g);
            p[2] = static_cast<Sample>(b);
        }
        p[3] = static_cast<Sample>(a);
    }
}

HRESULT convertPicture(const Header& h, const heif_image* color, const heif_image* extra, ImageBuffer& out) noexcept
try
{
    const uint32_t fmt = h.chromaFormatIdc();
    const heif_chroma expected[4] = {heif_chroma_monochrome, heif_chroma_420, heif_chroma_422, heif_chroma_444};
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, heif_image_get_chroma_format(color) != expected[fmt]);
    Plane yPlane;
    Plane cbPlane;
    Plane crPlane;
    Plane extraPlane;
    RETURN_IF_FAILED(getPlane(color, heif_channel_Y, h.width, h.height, h.bitDepth, yPlane));
    if (fmt != 0)
    {
        const uint32_t cw = fmt == 3 ? h.width : (h.width + 1) / 2;
        const uint32_t ch = fmt == 1 ? (h.height + 1) / 2 : h.height;
        RETURN_IF_FAILED(getPlane(color, heif_channel_Cb, cw, ch, h.bitDepth, cbPlane));
        RETURN_IF_FAILED(getPlane(color, heif_channel_Cr, cw, ch, h.bitDepth, crPlane));
    }
    if (h.extraPlane())
    {
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, extra == nullptr || heif_image_get_chroma_format(extra) != heif_chroma_monochrome);
        RETURN_IF_FAILED(getPlane(extra, heif_channel_Y, h.width, h.height, h.bitDepth, extraPlane));
    }

    const bool eight = h.bitDepth == 8;
    RETURN_IF_FAILED(out.allocate(h.width, h.height, eight ? PixelFormat::Bgra8 : PixelFormat::Rgba16));
    const Converter cvt(h.bitDepth, eight ? 8 : 16, h.colorSpace, h.limitedRange);
    std::vector<int32_t> yRow(h.width);
    std::vector<int32_t> cb(h.width);
    std::vector<int32_t> cr(h.width);
    std::vector<int32_t> ex(h.width);
    std::vector<int32_t> tmp((h.width + 1) / 2);
    for (uint32_t y = 0; y < h.height; ++y)
    {
        for (uint32_t x = 0; x < h.width; ++x)
        {
            yRow[x] = yPlane.at(x, y);
        }
        if (fmt != 0)
        {
            chromaRow(cbPlane, h, y, tmp, cb.data());
            chromaRow(crPlane, h, y, tmp, cr.data());
        }
        if (h.extraPlane())
        {
            for (uint32_t x = 0; x < h.width; ++x)
            {
                ex[x] = extraPlane.at(x, y);
            }
        }
        std::byte* row = out.pixels.data() + static_cast<size_t>(y) * out.stride;
        if (eight)
        {
            convertRow(h, cvt, yRow.data(), cb.data(), cr.data(), ex.data(), reinterpret_cast<uint8_t*>(row));
        }
        else
        {
            convertRow(h, cvt, yRow.data(), cb.data(), cr.data(), ex.data(), reinterpret_cast<uint16_t*>(row));
        }
    }
    return S_OK;
}
CATCH_RETURN()

// ------------------------------------------------------------------------------- one image

// A parsed BPG file whose hevc_header_and_data is in memory: demuxes the streams and decodes
// frames in order (an animation is decoded from its first frame again when a previous frame is
// asked for).
//
// Truncated files: bpgenc writes picture_data_length = 0 ("up to the end of the file") and the
// NAL units are delimited by start codes, so a file cut anywhere is still well formed: its last
// NAL unit is only shorter, and libavcodec's CABAC decoder reads zeros past its end and conceals
// the missing part without reporting anything. For such open-ended data the last NAL unit is
// checked once (checkTail): its access unit is decoded a second time with kTailProbe appended. A
// complete slice segment ends with end_of_slice_segment_flag and the stop bit, and the CABAC
// decoder reads nothing past the stop bit (H.265 9.3.4.3.5), so the bytes after it cannot change
// the picture; a cut slice is decoded from the appended bytes instead of zeros and the pictures
// differ. Cost: the stream holding the last NAL unit is decoded twice up to that access unit.
class BpgImage
{
  public:
    Header header;

    // `data`: hevc_header_and_data. `openEnded`: picture_data_length was 0 (the data runs to the
    // end of the file, which may have been cut).
    HRESULT load(std::vector<std::byte> data, bool openEnded) noexcept
    try
    {
        m_data = std::move(data);
        ByteReader r(m_data);
        SpsFields extraFields;
        SpsFields colorFields;
        if (header.extraPlane())
        {
            RETURN_IF_FAILED(parseHevcHeader(r, header.bitDepth, extraFields));
        }
        RETURN_IF_FAILED(parseHevcHeader(r, header.bitDepth, colorFields));
        buildParameterSets(colorFields, header.width, header.height, header.chromaFormatIdc(), header.bitDepth,
                           m_color.vps, m_color.sps);
        if (header.extraPlane())
        {
            buildParameterSets(extraFields, header.width, header.height, 0, header.bitDepth, m_extra.vps, m_extra.sps);
        }
        RETURN_IF_FAILED(demux(r.position()));
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, m_color.units.empty());
        if (header.extraPlane())
        {
            // Every frame of an animation has its alpha (or W) picture: a different count means a
            // cut (or corrupt) file.
            RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, header.animation ? m_extra.units.size() != m_color.units.size()
                                                                 : m_extra.units.empty());
        }
        // Only a last NAL unit that is decoded needs the check.
        m_tailState = openEnded && m_tail.found && m_tail.unit < frameCount() ? TailState::Pending : TailState::None;
        return S_OK;
    }
    CATCH_RETURN()

    [[nodiscard]] uint32_t frameCount() const noexcept
    {
        return header.animation ? static_cast<uint32_t>(m_color.units.size()) : 1;
    }

    HRESULT decode(uint32_t index, const heif_decoder_plugin* plugin, const heif_security_limits* limits,
                   ImageBuffer& out) noexcept
    try
    {
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index >= frameCount());
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, m_tailState == TailState::Failed);
        if (!m_session || index < m_session->next)
        {
            m_session.reset();
            auto session = std::make_unique<Session>();
            const size_t count = frameCount();
            RETURN_IF_FAILED(session->color.open(plugin, limits));
            RETURN_IF_FAILED(session->color.pushAll(m_data, m_color, count));
            if (header.extraPlane())
            {
                RETURN_IF_FAILED(session->extra.open(plugin, limits));
                RETURN_IF_FAILED(session->extra.pushAll(m_data, m_extra, count));
            }
            m_session = std::move(session);
        }
        // Until the last NAL unit is checked, decoding goes on to its access unit (the requested
        // frame is converted on the way).
        bool converted = false;
        while (!converted || m_tailState == TailState::Pending)
        {
            ImagePtr color;
            ImagePtr extra;
            HRESULT hr = m_session->color.next(color);
            if (SUCCEEDED(hr) && header.extraPlane())
            {
                hr = m_session->extra.next(extra);
            }
            const uint32_t current = m_session->next++;
            if (SUCCEEDED(hr) && m_tailState == TailState::Pending && current == m_tail.unit)
            {
                hr = checkTail(m_tail.extra ? extra.get() : color.get(), plugin, limits);
                m_tailState = SUCCEEDED(hr) ? TailState::Checked : TailState::Failed;
            }
            if (SUCCEEDED(hr) && current == index)
            {
                hr = convertPicture(header, color.get(), extra.get(), out);
                converted = true;
            }
            if (FAILED(hr))
            {
                m_session.reset();
                return hr;
            }
        }
        return S_OK;
    }
    CATCH_RETURN()

  private:
    // Splits hevc_data (from `start`) into NAL units: the first one has no start code, the others
    // follow 00 00 01 or 00 00 00 01 (spec §3.2). Layer 0: colour; layer 1: alpha / W.
    HRESULT demux(size_t start)
    {
        const auto* d = reinterpret_cast<const uint8_t*>(m_data.data());
        const size_t end = m_data.size();
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, start >= end);
        size_t pos = start;
        while (pos < end)
        {
            size_t next = pos;
            size_t nalEnd = end;
            for (; next + 2 < end; ++next)
            {
                if (d[next] == 0 && d[next + 1] == 0 && d[next + 2] == 1)
                {
                    nalEnd = next;
                    break;
                }
            }
            next = nalEnd == end ? end : nalEnd + 3;
            while (nalEnd > pos && d[nalEnd - 1] == 0)
            {
                --nalEnd; // trailing_zero_8bits (four-byte start codes)
            }
            const size_t size = nalEnd - pos;
            if (size > 0)
            {
                RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, size < 3 || (d[pos] & 0x80) != 0);
                const auto type = static_cast<uint8_t>((d[pos] >> 1) & 0x3F);
                const uint32_t layer = ((d[pos] & 1u) << 5) | (d[pos + 1] >> 3);
                const bool firstSlice = (d[pos + 2] & 0x80) != 0;
                Stream* target = nullptr;
                if (layer == 0)
                {
                    target = &m_color;
                }
                else if (layer == 1 && header.extraPlane())
                {
                    m_data[pos + 1] = static_cast<std::byte>(d[pos + 1] & 0x07); // nuh_layer_id 1 -> 0
                    target = &m_extra;
                }
                if (target != nullptr)
                {
                    target->add({pos, size}, type, firstSlice);
                    if (next == end)
                    {
                        // Last NAL unit of the data, in the access unit being built.
                        m_tail = {true, target == &m_extra, target->units.size(), pos};
                    }
                }
                RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, m_color.units.size() > kMaxFrames || m_extra.units.size() > kMaxFrames);
                if (!header.animation && !m_color.units.empty() && (!header.extraPlane() || !m_extra.units.empty()))
                {
                    break; // still image: the first picture is all that is decoded
                }
            }
            pos = next;
        }
        m_color.finish();
        m_extra.finish();
        return S_OK;
    }

    // Decodes the stream holding the last NAL unit again, up to its access unit, with kTailProbe
    // appended to that NAL unit, and compares the picture with `decoded` (class comment).
    HRESULT checkTail(const heif_image* decoded, const heif_decoder_plugin* plugin,
                      const heif_security_limits* limits) noexcept
    {
        const Stream& stream = m_tail.extra ? m_extra : m_color;
        PluginDecoder probe;
        RETURN_IF_FAILED(probe.open(plugin, limits));
        // Any failure of the probe decode also means the data past the end mattered.
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, FAILED(probe.pushAll(m_data, stream, m_tail.unit + 1, m_tail.offset)));
        ImagePtr picture;
        for (size_t i = 0; i <= m_tail.unit; ++i)
        {
            RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, FAILED(probe.next(picture)));
        }
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !samePixels(decoded, picture.get())); // truncated file
        return S_OK;
    }

    // Same planes, same sizes, same samples (the whole decoded planes, padding included).
    static bool samePixels(const heif_image* a, const heif_image* b) noexcept
    {
        if (a == nullptr || b == nullptr || heif_image_get_chroma_format(a) != heif_image_get_chroma_format(b))
        {
            return false;
        }
        for (const heif_channel channel : {heif_channel_Y, heif_channel_Cb, heif_channel_Cr})
        {
            const bool has = heif_image_has_channel(a, channel) != 0;
            if (has != (heif_image_has_channel(b, channel) != 0))
            {
                return false;
            }
            if (!has)
            {
                continue;
            }
            const int w = heif_image_get_width(a, channel);
            const int h = heif_image_get_height(a, channel);
            const int bits = heif_image_get_bits_per_pixel(a, channel);
            if (w <= 0 || h <= 0 || bits <= 0 || w != heif_image_get_width(b, channel) ||
                h != heif_image_get_height(b, channel) || bits != heif_image_get_bits_per_pixel(b, channel))
            {
                return false;
            }
            size_t strideA = 0;
            size_t strideB = 0;
            const uint8_t* pa = heif_image_get_plane_readonly2(a, channel, &strideA);
            const uint8_t* pb = heif_image_get_plane_readonly2(b, channel, &strideB);
            const size_t rowBytes = static_cast<size_t>(w) * ((static_cast<size_t>(bits) + 7) / 8);
            if (pa == nullptr || pb == nullptr || strideA < rowBytes || strideB < rowBytes)
            {
                return false;
            }
            for (int y = 0; y < h; ++y)
            {
                if (std::memcmp(pa + strideA * static_cast<size_t>(y), pb + strideB * static_cast<size_t>(y), rowBytes) != 0)
                {
                    return false;
                }
            }
        }
        return true;
    }

    struct Session
    {
        PluginDecoder color;
        PluginDecoder extra;
        uint32_t next = 0;
    };
    struct Tail
    {
        bool found = false;
        bool extra = false; // in the alpha / W stream
        size_t unit = 0;    // access unit index in its stream
        size_t offset = 0;  // NAL unit offset in m_data
    };
    enum class TailState
    {
        None,    // nothing to check (data length declared, or last NAL unit not decoded)
        Pending, // checked when its access unit is decoded
        Checked,
        Failed, // truncated: every decode fails
    };

    std::vector<std::byte> m_data;
    Stream m_color;
    Stream m_extra;
    Tail m_tail;
    TailState m_tailState = TailState::None;
    std::unique_ptr<Session> m_session;
};

// Parses a whole BPG file held in memory (the thumbnail extension).
HRESULT parseInMemory(std::span<const std::byte> file, BpgImage& image) noexcept
try
{
    FixedPart fixed;
    RETURN_IF_FAILED(parseFixed(file, image.header, fixed));
    RETURN_HR_IF(WINCODEC_ERR_BADHEADER, fixed.length + uint64_t{fixed.extensionLength} > file.size());
    RETURN_IF_FAILED(parseExtensions(file.subspan(fixed.length, fixed.extensionLength), image.header, false));
    const size_t start = fixed.length + fixed.extensionLength;
    size_t size = file.size() - start;
    if (image.header.pictureDataLength != 0)
    {
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, image.header.pictureDataLength > size);
        size = image.header.pictureDataLength;
    }
    image.header.animation = false; // first frame only
    // The nested file ends with its extension payload, whose length was checked: not open-ended.
    return image.load({file.begin() + static_cast<ptrdiff_t>(start), file.begin() + static_cast<ptrdiff_t>(start + size)},
                      false);
}
CATCH_RETURN()

// --------------------------------------------------------------------------------- backend

class BpgBackend final : public Backend
{
  public:
    HRESULT open(StreamReader& stream) noexcept override
    try
    {
        m_image = std::make_unique<BpgImage>();
        m_loaded = false;
        Header& h = m_image->header;

        std::vector<std::byte> head;
        RETURN_IF_FAILED(stream.readHeader(kMaxFixedHeader, head));
        FixedPart fixed;
        RETURN_IF_FAILED(parseFixed(head, h, fixed));
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, fixed.length + uint64_t{fixed.extensionLength} > stream.size());
        if (fixed.extensionLength > 0)
        {
            std::vector<std::byte> ext(fixed.extensionLength);
            RETURN_IF_FAILED(stream.readAt(fixed.length, ext));
            RETURN_IF_FAILED(parseExtensions(ext, h, true));
        }
        else
        {
            RETURN_IF_FAILED(parseExtensions({}, h, true));
        }
        h.dataOffset = fixed.length + fixed.extensionLength;
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, h.dataOffset >= stream.size());
        h.dataSize = stream.size() - h.dataOffset;
        if (h.pictureDataLength != 0)
        {
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, h.pictureDataLength > h.dataSize);
            h.dataSize = h.pictureDataLength;
        }
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, h.dataSize > kMaxDataBytes);

        // libavcodec decodes HEVC at 8, 9, 10 and 12 bits only.
        RETURN_HR_IF(WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT, h.bitDepth == 11 || h.bitDepth > 12);
        m_info = {};
        m_info.width = h.width;
        m_info.height = h.height;
        m_info.hasAlpha = h.hasAlpha();
        m_info.nativeFormat = h.bitDepth > 8 ? PixelFormat::Rgba16 : PixelFormat::Bgra8;
        uint32_t stride = 0;
        size_t bytes = 0;
        RETURN_IF_FAILED(checkedImageSize(h.width, h.height, m_info.nativeFormat, kDefaultMaxPixels, stride, bytes));

        // No HEVC decoder plugin next to the module: the format is not available (CLAUDE.md §3.3).
        RETURN_IF_FAILED(initLibrary());
        m_plugin = hevcDecoderPlugin();
        RETURN_HR_IF(WINCODEC_ERR_COMPONENTNOTFOUND, m_plugin == nullptr);
        initLimits();

        if (h.animation)
        {
            // The frames are counted from the NAL units: the whole bitstream is read now.
            RETURN_IF_FAILED(loadData(stream));
            m_info.frameCount = m_image->frameCount();
            m_info.animated = m_info.frameCount > 1;
        }
        return S_OK;
    }
    CATCH_RETURN()

    [[nodiscard]] const ImageInfo& info() const noexcept override
    {
        return m_info;
    }

    HRESULT decodeFrame(StreamReader& stream, uint32_t index, ImageBuffer& out) noexcept override
    {
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, !m_image || m_plugin == nullptr);
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index >= m_info.frameCount);
        RETURN_IF_FAILED(loadData(stream));
        return m_image->decode(index, m_plugin, &m_limits, out);
    }

    HRESULT colorProfile(std::vector<std::byte>& icc) noexcept override
    try
    {
        icc.clear();
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, !m_image);
        if (m_image->header.icc.empty())
        {
            return S_FALSE;
        }
        icc = m_image->header.icc;
        return S_OK;
    }
    CATCH_RETURN()

    // EXIF (tag 1) and XMP (tag 3) extensions. libbpg does not apply the EXIF orientation: reported as is.
    HRESULT metadata(StreamReader&, Metadata& out) noexcept override
    try
    {
        out = {};
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, !m_image);
        out.exif = m_image->header.exif;
        out.xmp = m_image->header.xmp;
        return out.exif.empty() && out.xmp.empty() ? S_FALSE : S_OK;
    }
    CATCH_RETURN()

    // The thumbnail extension (tag 4), a smaller BPG; there is no larger preview.
    HRESULT embeddedImage(StreamReader&, EmbeddedImage kind, ImageBuffer& out) noexcept override
    {
        RETURN_HR_IF(WINCODEC_ERR_NOTINITIALIZED, !m_image || m_plugin == nullptr);
        if (kind != EmbeddedImage::Thumbnail || m_image->header.thumbnail.empty())
        {
            return WINCODEC_ERR_CODECNOTHUMBNAIL;
        }
        BpgImage thumbnail;
        RETURN_IF_FAILED(parseInMemory(m_image->header.thumbnail, thumbnail));
        const Header& t = thumbnail.header;
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, t.bitDepth == 11 || t.bitDepth > 12);
        uint32_t stride = 0;
        size_t bytes = 0;
        RETURN_IF_FAILED(checkedImageSize(t.width, t.height, PixelFormat::Rgba16, kDefaultMaxPixels, stride, bytes));
        return thumbnail.decode(0, m_plugin, &m_limits, out);
    }

  private:
    void initLimits() noexcept
    {
        m_limits = *heif_get_global_security_limits();
        m_limits.max_image_size_pixels = std::min<uint64_t>(m_limits.max_image_size_pixels, kDefaultMaxPixels);
    }

    HRESULT loadData(StreamReader& stream) noexcept
    try
    {
        if (m_loaded)
        {
            return S_OK;
        }
        const Header& h = m_image->header;
        std::vector<std::byte> data(static_cast<size_t>(h.dataSize));
        RETURN_IF_FAILED(stream.readAt(h.dataOffset, data));
        RETURN_IF_FAILED(m_image->load(std::move(data), h.pictureDataLength == 0));
        m_loaded = true;
        return S_OK;
    }
    CATCH_RETURN()

    ImageInfo m_info;
    std::unique_ptr<BpgImage> m_image;
    bool m_loaded = false;
    const heif_decoder_plugin* m_plugin = nullptr;
    heif_security_limits m_limits{};
};

} // namespace

std::unique_ptr<Backend> createBpgBackend()
{
    return std::make_unique<BpgBackend>();
}

} // namespace wickit::heif

// JPEG 2000 backend (OpenJPEG 2.5, BSD-2): JP2 family container and raw codestream.
//
// - Input: OpenJPEG stream callbacks over wickit::StreamReader (no copy of the file).
// - open() reads the main header only (opj_read_header); decodeFrame() decodes in strict mode, so
//   that a truncated codestream fails instead of returning a partial image (WIC cannot signal one).
// - JP2 palettes (pclr), component mapping (cmap) and channel definitions (cdef) are applied by
//   OpenJPEG; alpha is the component flagged by cdef, else the 2nd of 2 or the 4th of 4.
// - Color: sRGB / gray / unspecified as is; sYCC (enumerated, or guessed for codestreams with
//   subsampled chroma, as opj_decompress does) converted to RGB here; embedded ICC exposed through
//   colorProfile(). CMYK, e-sYCC and CIELab: E_NOTIMPL.
// - Components are mapped to the output grid by nearest neighbor (subsampled components).
// - Output: 32bpp BGRA when every component has at most 8 bits, 64bpp RGBA otherwise; samples
//   rescaled to the full output range (signed components shifted to unsigned first).
// - Reduce factor (resolution levels discarded) for fast thumbnails: decodeReduced()
//   (IWICBitmapSourceTransform), and a fixed one for tests: createJpeg2000Backend().

#include <windows.h>
#include <wincodec.h>

#include <openjpeg.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <span>
#include <vector>

#include <wil/result_macros.h>

#include "pro/backends.h"

namespace wickit::pro
{
namespace
{

constexpr int kMaxBoxes = 256;                 // top-level boxes looked at
constexpr uint64_t kMaxMetadataBox = 8u << 20;
constexpr char kXmpMarker[] = "xmpmeta";
constexpr uint32_t kThreads = 2; // CLAUDE.md §7.1: 1-2 decoding threads
constexpr uint64_t kMaxSamples = 4 * kDefaultMaxPixels;
constexpr std::array<uint8_t, 12> kJp2Signature{0x00, 0x00, 0x00, 0x0C, 0x6A, 0x50, 0x20, 0x20, 0x0D, 0x0A, 0x87, 0x0A};
constexpr std::array<uint8_t, 4> kCodestreamSignature{0xFF, 0x4F, 0xFF, 0x51};

OPJ_SIZE_T readCallback(void* buffer, OPJ_SIZE_T bytes, void* user) noexcept
{
    auto& stream = *static_cast<StreamReader*>(user);
    size_t got = 0;
    if (FAILED(stream.readSome(std::span(static_cast<std::byte*>(buffer), bytes), got)) || got == 0)
    {
        return static_cast<OPJ_SIZE_T>(-1);
    }
    return got;
}

OPJ_OFF_T skipCallback(OPJ_OFF_T bytes, void* user) noexcept
{
    auto& stream = *static_cast<StreamReader*>(user);
    const int64_t target = static_cast<int64_t>(stream.tell()) + bytes;
    if (bytes < 0 || target < 0 || static_cast<uint64_t>(target) > stream.size())
    {
        (void)stream.seek(stream.size());
        return -1;
    }
    return SUCCEEDED(stream.seek(static_cast<uint64_t>(target))) ? bytes : -1;
}

OPJ_BOOL seekCallback(OPJ_OFF_T position, void* user) noexcept
{
    auto& stream = *static_cast<StreamReader*>(user);
    return position >= 0 && SUCCEEDED(stream.seek(static_cast<uint64_t>(position))) ? OPJ_TRUE : OPJ_FALSE;
}

void quietHandler(const char*, void*) noexcept
{
}

struct CodecDeleter
{
    void operator()(opj_codec_t* c) const noexcept
    {
        opj_destroy_codec(c);
    }
};
struct StreamDeleter
{
    void operator()(opj_stream_t* s) const noexcept
    {
        opj_stream_destroy(s);
    }
};
struct ImageDeleter
{
    void operator()(opj_image_t* i) const noexcept
    {
        opj_image_destroy(i);
    }
};
using CodecPtr = std::unique_ptr<opj_codec_t, CodecDeleter>;
using StreamPtr = std::unique_ptr<opj_stream_t, StreamDeleter>;
using ImagePtr = std::unique_ptr<opj_image_t, ImageDeleter>;

// One decoding session: codec + stream over the StreamReader + header.
struct Session
{
    CodecPtr codec;
    StreamPtr stream;
    ImagePtr image;
};

HRESULT startSession(StreamReader& reader, bool container, uint32_t reduce, Session& s) noexcept
{
    RETURN_IF_FAILED(reader.seek(0));
    s.codec.reset(opj_create_decompress(container ? OPJ_CODEC_JP2 : OPJ_CODEC_J2K));
    RETURN_IF_NULL_ALLOC(s.codec);
    opj_set_error_handler(s.codec.get(), &quietHandler, nullptr);
    opj_set_warning_handler(s.codec.get(), &quietHandler, nullptr);
    opj_set_info_handler(s.codec.get(), &quietHandler, nullptr);
    opj_dparameters_t params{};
    opj_set_default_decoder_parameters(&params);
    params.cp_reduce = reduce;
    RETURN_HR_IF(E_FAIL, !opj_setup_decoder(s.codec.get(), &params));
    RETURN_HR_IF(E_FAIL, !opj_decoder_set_strict_mode(s.codec.get(), OPJ_TRUE));
    opj_codec_set_threads(s.codec.get(), static_cast<int>(kThreads)); // ignored without thread support

    s.stream.reset(opj_stream_create(64 * 1024, OPJ_TRUE));
    RETURN_IF_NULL_ALLOC(s.stream);
    opj_stream_set_user_data(s.stream.get(), &reader, nullptr);
    opj_stream_set_user_data_length(s.stream.get(), reader.size());
    opj_stream_set_read_function(s.stream.get(), &readCallback);
    opj_stream_set_skip_function(s.stream.get(), &skipCallback);
    opj_stream_set_seek_function(s.stream.get(), &seekCallback);

    opj_image_t* image = nullptr;
    const OPJ_BOOL ok = opj_read_header(s.stream.get(), s.codec.get(), &image);
    s.image.reset(image);
    RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !ok || !s.image || s.image->numcomps == 0 || s.image->comps == nullptr);
    return S_OK;
}

uint32_t reducedSpan(uint32_t a, uint32_t b, uint32_t reduce) noexcept
{
    const uint64_t div = uint64_t{1} << reduce;
    return static_cast<uint32_t>((b + div - 1) / div - (a + div - 1) / div);
}

class Jpeg2000Backend final : public Backend
{
  public:
    Jpeg2000Backend(bool container, uint32_t reduce) noexcept : m_container(container), m_reduce(reduce)
    {
    }

    HRESULT open(StreamReader& stream) noexcept override
    try
    {
        m_info = {};
        m_open = false;
        m_icc.clear();
        std::vector<std::byte> head;
        RETURN_IF_FAILED(stream.readHeader(12, head));
        const auto matches = [&](const auto& sig) {
            return head.size() >= sig.size() &&
                   std::equal(sig.begin(), sig.end(), head.begin(), [](uint8_t a, std::byte b) { return std::byte{a} == b; });
        };
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, !matches(m_container ? std::span<const uint8_t>(kJp2Signature)
                                                                           : std::span<const uint8_t>(kCodestreamSignature)));

        Session s;
        RETURN_IF_FAILED(startSession(stream, m_container, m_reduce, s));
        const opj_image_t& img = *s.image;
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, img.x1 <= img.x0 || img.y1 <= img.y0);
        // CIELab is signaled by a non-null "ICC" buffer of length 0 (OpenJPEG convention).
        RETURN_HR_IF(E_NOTIMPL, img.color_space == OPJ_CLRSPC_CMYK || img.color_space == OPJ_CLRSPC_EYCC ||
                                    (img.icc_profile_buf != nullptr && img.icc_profile_len == 0));
        m_header = {img.x0, img.y0, img.x1, img.y1};
        m_info.width = reducedSpan(img.x0, img.x1, m_reduce);
        m_info.height = reducedSpan(img.y0, img.y1, m_reduce);
        uint32_t maxPrec = 0;
        uint64_t samples = 0;
        for (uint32_t c = 0; c < img.numcomps; ++c)
        {
            const opj_image_comp_t& comp = img.comps[c];
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, comp.prec == 0 || comp.prec > 31 || comp.dx == 0 || comp.dy == 0);
            maxPrec = std::max(maxPrec, comp.prec);
            samples += (static_cast<uint64_t>(img.x1 - img.x0) / comp.dx + 1) *
                       (static_cast<uint64_t>(img.y1 - img.y0) / comp.dy + 1);
        }
        RETURN_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE, samples > kMaxSamples);
        m_info.nativeFormat = maxPrec > 8 ? PixelFormat::Rgba16 : PixelFormat::Bgra8;
        m_info.hasAlpha = img.numcomps == 2 || img.numcomps >= 4;
        uint32_t stride = 0;
        size_t bytes = 0;
        RETURN_IF_FAILED(checkedImageSize(m_info.width, m_info.height, m_info.nativeFormat, kDefaultMaxPixels, stride,
                                          bytes));
        if (img.icc_profile_buf != nullptr && img.icc_profile_len > 0)
        {
            const auto* p = reinterpret_cast<const std::byte*>(img.icc_profile_buf);
            m_icc.assign(p, p + img.icc_profile_len);
        }
        m_open = true;
        return S_OK;
    }
    CATCH_RETURN()

    [[nodiscard]] const ImageInfo& info() const noexcept override
    {
        return m_info;
    }

    HRESULT decodeFrame(StreamReader& stream, uint32_t index, ImageBuffer& out) noexcept override
    try
    {
        RETURN_HR_IF(E_UNEXPECTED, !m_open);
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index != 0);
        Session s;
        RETURN_IF_FAILED(startSession(stream, m_container, m_reduce, s));
        const opj_image_t& head = *s.image;
        const std::array<uint32_t, 4> bounds{head.x0, head.y0, head.x1, head.y1};
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, bounds != m_header); // the file changed since open()
        RETURN_IF_FAILED(out.allocate(m_info.width, m_info.height, m_info.nativeFormat));
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !opj_decode(s.codec.get(), s.stream.get(), s.image.get()));
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !opj_end_decompress(s.codec.get(), s.stream.get()));
        return convert(*s.image, out);
    }
    CATCH_RETURN()

    // Resolution levels (CLAUDE.md §7.2): OpenJPEG's reduce factor discards the finest levels, so a
    // thumbnail decodes 1/2^n of the pixels. Picks the largest discard that still gives at least
    // minWidth x minHeight.
    HRESULT decodeReduced(StreamReader& stream, uint32_t index, uint32_t minWidth, uint32_t minHeight,
                          ImageBuffer& out) noexcept override
    try
    {
        RETURN_HR_IF(E_UNEXPECTED, !m_open);
        RETURN_HR_IF(WINCODEC_ERR_FRAMEMISSING, index != 0);
        uint32_t maxReduce = 0;
        {
            Session s;
            RETURN_IF_FAILED(startSession(stream, m_container, m_reduce, s));
            opj_codestream_info_v2_t* cstr = opj_get_cstr_info(s.codec.get());
            RETURN_HR_IF(E_NOTIMPL, cstr == nullptr);
            uint32_t resolutions = UINT32_MAX;
            if (cstr->m_default_tile_info.tccp_info != nullptr && cstr->nbcomps > 0)
            {
                for (uint32_t c = 0; c < cstr->nbcomps; ++c)
                {
                    resolutions = std::min<uint32_t>(resolutions, cstr->m_default_tile_info.tccp_info[c].numresolutions);
                }
            }
            opj_destroy_cstr_info(&cstr);
            if (resolutions == UINT32_MAX || resolutions == 0)
            {
                return E_NOTIMPL;
            }
            maxReduce = resolutions - 1;
        }
        const auto [x0, y0, x1, y1] = m_header;
        uint32_t reduce = m_reduce;
        while (reduce < maxReduce && reduce < 31 && reducedSpan(x0, x1, reduce + 1) >= minWidth &&
               reducedSpan(y0, y1, reduce + 1) >= minHeight)
        {
            ++reduce;
        }
        if (reduce == m_reduce)
        {
            return E_NOTIMPL; // no level small enough: the core scales the full decode
        }
        Session s;
        RETURN_IF_FAILED(startSession(stream, m_container, reduce, s));
        const opj_image_t& head = *s.image;
        const std::array<uint32_t, 4> bounds{head.x0, head.y0, head.x1, head.y1};
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, bounds != m_header); // the file changed since open()
        RETURN_IF_FAILED(out.allocate(reducedSpan(x0, x1, reduce), reducedSpan(y0, y1, reduce), m_info.nativeFormat));
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !opj_decode(s.codec.get(), s.stream.get(), s.image.get()));
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !opj_end_decompress(s.codec.get(), s.stream.get()));
        return convert(*s.image, out);
    }
    CATCH_RETURN()

    // XMP and EXIF of the JP2 family (ISO 15444-1 Annex I.7, the de-facto UUID boxes of Adobe and
    // Exiv2): top-level "uuid" boxes, plus "xml " boxes that hold an XMP packet. The box list is
    // walked with bounded seeks (the codestream box is skipped, not read); nothing is trusted: a box
    // that does not fit in the file ends the walk. Raw codestreams have no boxes.
    HRESULT metadata(StreamReader& stream, Metadata& out) noexcept override
    try
    {
        out = {};
        if (!m_container)
        {
            return S_FALSE;
        }
        static constexpr std::array<uint8_t, 16> kXmpUuid{0xBE, 0x7A, 0xCF, 0xCB, 0x97, 0xA9, 0x42, 0xE8,
                                                          0x9C, 0x71, 0x99, 0x94, 0x91, 0xE3, 0xAF, 0xAC};
        static constexpr std::array<uint8_t, 16> kExifUuid{'J', 'p', 'g', 'T', 'i', 'f', 'f', 'E',
                                                           'x', 'i', 'f', '-', '>', 'J', 'P', '2'};
        const uint64_t size = stream.size();
        uint64_t pos = 0;
        for (int boxes = 0; boxes < kMaxBoxes && pos + 8 <= size; ++boxes)
        {
            std::array<std::byte, 16> head{};
            const size_t headSize = static_cast<size_t>(std::min<uint64_t>(16, size - pos));
            RETURN_IF_FAILED(stream.readAt(pos, std::span(head).first(headSize)));
            const auto be32 = [&](size_t at) {
                return (std::to_integer<uint32_t>(head[at]) << 24) | (std::to_integer<uint32_t>(head[at + 1]) << 16) |
                       (std::to_integer<uint32_t>(head[at + 2]) << 8) | std::to_integer<uint32_t>(head[at + 3]);
            };
            uint64_t length = be32(0);
            const uint32_t type = be32(4);
            uint64_t headerBytes = 8;
            if (length == 1)
            {
                if (headSize < 16)
                {
                    break;
                }
                length = (static_cast<uint64_t>(be32(8)) << 32) | be32(12);
                headerBytes = 16;
            }
            else if (length == 0)
            {
                length = size - pos; // last box: up to the end of the file
            }
            if (length < headerBytes || length > size - pos)
            {
                break;
            }
            const uint64_t payload = length - headerBytes;
            const bool isUuid = type == 0x75756964u; // "uuid"
            const bool isXml = type == 0x786D6C20u;  // "xml "
            if ((isUuid || isXml) && payload <= kMaxMetadataBox && payload > (isUuid ? 16u : 0u))
            {
                std::vector<std::byte> data(static_cast<size_t>(payload));
                RETURN_IF_FAILED(stream.readAt(pos + headerBytes, data));
                const auto matches = [&](const auto& uuid) {
                    return std::equal(uuid.begin(), uuid.end(), data.begin(),
                                      [](uint8_t a, std::byte b) { return std::byte{a} == b; });
                };
                if (isUuid && matches(kXmpUuid) && out.xmp.empty())
                {
                    out.xmp.assign(data.begin() + 16, data.end());
                }
                else if (isUuid && matches(kExifUuid) && out.exif.empty())
                {
                    out.exif.assign(data.begin() + 16, data.end());
                }
                else if (isXml && out.xmp.empty() &&
                         std::search(data.begin(), data.end(), std::begin(kXmpMarker), std::end(kXmpMarker) - 1,
                                     [](std::byte a, char b) { return a == static_cast<std::byte>(b); }) != data.end())
                {
                    out.xmp = std::move(data);
                }
            }
            pos += length;
        }
        return out.exif.empty() && out.xmp.empty() ? S_FALSE : S_OK;
    }
    CATCH_RETURN()

    HRESULT colorProfile(std::vector<std::byte>& icc) noexcept override
    try
    {
        icc = m_icc;
        return icc.empty() ? S_FALSE : S_OK;
    }
    CATCH_RETURN()

  private:
    struct Plane
    {
        const opj_image_comp_t* comp = nullptr;
        uint32_t max = 0;    // 2^prec - 1
        int64_t offset = 0;  // added to signed samples
    };

    HRESULT convert(const opj_image_t& img, ImageBuffer& out) const
    {
        RETURN_HR_IF(E_NOTIMPL, img.color_space == OPJ_CLRSPC_CMYK || img.color_space == OPJ_CLRSPC_EYCC);
        std::vector<Plane> planes(img.numcomps);
        for (uint32_t c = 0; c < img.numcomps; ++c)
        {
            const opj_image_comp_t& comp = img.comps[c];
            RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, comp.data == nullptr || comp.w == 0 || comp.h == 0 || comp.prec == 0 ||
                                                    comp.prec > 31);
            planes[c] = {&comp, static_cast<uint32_t>((uint64_t{1} << comp.prec) - 1),
                         comp.sgnd ? (int64_t{1} << (comp.prec - 1)) : 0};
        }

        // Color components and alpha.
        int alpha = -1;
        for (uint32_t c = 0; c < img.numcomps; ++c)
        {
            if (img.comps[c].alpha != 0)
            {
                alpha = static_cast<int>(c);
                break;
            }
        }
        const uint32_t colorCount = img.numcomps - (alpha >= 0 ? 1 : 0);
        if (alpha < 0 && (img.numcomps == 2 || img.numcomps == 4))
        {
            alpha = static_cast<int>(img.numcomps) - 1;
        }
        std::array<int, 3> color{};
        std::vector<int> others;
        for (uint32_t c = 0; c < img.numcomps; ++c)
        {
            if (static_cast<int>(c) != alpha)
            {
                others.push_back(static_cast<int>(c));
            }
        }
        const bool gray = others.size() < 3 || img.color_space == OPJ_CLRSPC_GRAY;
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, others.empty() || colorCount == 0);
        color = gray ? std::array<int, 3>{others[0], others[0], others[0]}
                     : std::array<int, 3>{others[0], others[1], others[2]};
        const bool sycc = !gray && (img.color_space == OPJ_CLRSPC_SYCC ||
                                    ((img.color_space == OPJ_CLRSPC_UNSPECIFIED || img.color_space == OPJ_CLRSPC_UNKNOWN) &&
                                     !m_container && img.comps[color[0]].dx == 1 &&
                                     (img.comps[color[1]].dx > 1 || img.comps[color[1]].dy > 1)));

        const bool wide = out.format == PixelFormat::Rgba16;
        const uint64_t outMax = wide ? 65535 : 255;
        const auto sample = [&](int c, uint32_t x, uint32_t y) -> int64_t {
            const Plane& p = planes[static_cast<size_t>(c)];
            const uint64_t cx = static_cast<uint64_t>(x) * p.comp->w / out.width;
            const uint64_t cy = static_cast<uint64_t>(y) * p.comp->h / out.height;
            return static_cast<int64_t>(p.comp->data[cy * p.comp->w + cx]) + p.offset;
        };
        const auto scale = [&](int64_t v, uint32_t max) -> uint64_t {
            const uint64_t clamped = static_cast<uint64_t>(std::clamp<int64_t>(v, 0, max));
            return (clamped * outMax + max / 2) / max;
        };

        for (uint32_t y = 0; y < out.height; ++y)
        {
            std::byte* row = out.pixels.data() + static_cast<size_t>(y) * out.stride;
            for (uint32_t x = 0; x < out.width; ++x)
            {
                std::array<uint64_t, 4> rgba{};
                if (sycc)
                {
                    const Plane& p0 = planes[static_cast<size_t>(color[0])];
                    const double half = static_cast<double>(uint64_t{1} << (p0.comp->prec - 1));
                    const double yy = static_cast<double>(sample(color[0], x, y));
                    const double cb = static_cast<double>(sample(color[1], x, y)) - half;
                    const double cr = static_cast<double>(sample(color[2], x, y)) - half;
                    const double rgb[3] = {yy + 1.402 * cr, yy - 0.344136 * cb - 0.714136 * cr, yy + 1.772 * cb};
                    for (int i = 0; i < 3; ++i)
                    {
                        rgba[i] = scale(std::llround(rgb[i]), p0.max);
                    }
                }
                else
                {
                    for (int i = 0; i < 3; ++i)
                    {
                        rgba[i] = scale(sample(color[i], x, y), planes[static_cast<size_t>(color[i])].max);
                    }
                }
                rgba[3] = alpha >= 0 ? scale(sample(alpha, x, y), planes[static_cast<size_t>(alpha)].max) : outMax;
                if (wide)
                {
                    const std::array<uint16_t, 4> px{static_cast<uint16_t>(rgba[0]), static_cast<uint16_t>(rgba[1]),
                                                     static_cast<uint16_t>(rgba[2]), static_cast<uint16_t>(rgba[3])};
                    std::memcpy(row + static_cast<size_t>(x) * 8, px.data(), 8);
                }
                else
                {
                    const std::array<uint8_t, 4> px{static_cast<uint8_t>(rgba[2]), static_cast<uint8_t>(rgba[1]),
                                                    static_cast<uint8_t>(rgba[0]), static_cast<uint8_t>(rgba[3])};
                    std::memcpy(row + static_cast<size_t>(x) * 4, px.data(), 4);
                }
            }
        }
        return S_OK;
    }

    bool m_container;
    uint32_t m_reduce;
    ImageInfo m_info;
    bool m_open = false;
    std::array<uint32_t, 4> m_header{};
    std::vector<std::byte> m_icc;
};

} // namespace

std::unique_ptr<Backend> createJpeg2000Backend(bool container, uint32_t reduce)
{
    return std::make_unique<Jpeg2000Backend>(container, reduce);
}

std::unique_ptr<Backend> createJp2Backend()
{
    return createJpeg2000Backend(true, 0);
}

std::unique_ptr<Backend> createJ2kBackend()
{
    return createJpeg2000Backend(false, 0);
}

} // namespace wickit::pro

// Adobe Photoshop PSD (version 1) and PSB (version 2, "large document format"): composite image only.
//
// Written from the Adobe "Photoshop File Formats Specification". Edge cases (white matting of the
// merged image when it has transparency, "has real merged data" flag of the version info resource,
// 57 channels, 32-bit toning data in the color mode section) checked against KImageFormats (logic only,
// no code copied: docs/DECISIONS.md).
//
// File layout: header (26 bytes), color mode data, image resources, layer and mask information, image
// data. Only the last section is decoded: the merged ("composite", "Maximize compatibility") image,
// planar, raw or PackBits. Resources read: resolution (1005), thumbnail (1036, or 1033 for Photoshop 4,
// BGR), ICC profile (1039), transparency index (1047), version info (1057). The layer section is only
// scanned for the merged transparency flags (negative layer count, Mtrn/Mt16/Mt32 keys).

#include "layers/backends.h"

#include <windows.h>
#include <shlwapi.h>
#include <wincodec.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <vector>

#include <wil/com.h>
#include <wil/result.h>

#include "omni/core/byte_reader.h"

namespace omni::layers
{

namespace
{

constexpr size_t kHeaderSize = 26;
constexpr uint32_t kPsdMaxSide = 30'000;  // specification, version 1
constexpr uint32_t kPsbMaxSide = 300'000; // specification, version 2
constexpr uint16_t kMaxChannels = 57;     // spec says 56; Photoshop writes 56 + transparency

enum ColorMode : uint16_t
{
    kBitmap = 0,
    kGrayscale = 1,
    kIndexed = 2,
    kRgb = 3,
    kCmyk = 4,
    kMultichannel = 7,
    kDuotone = 8,
    kLab = 9,
};

enum ResourceId : uint16_t
{
    kResolutionInfo = 1005,
    kThumbnailPs4 = 1033, // same layout as 1036, but BGR
    kThumbnail = 1036,
    kIccProfile = 1039,
    kTransparencyIndex = 1047,
    kVersionInfo = 1057,
};

// Bounds on what is read from the optional sections (resources, layer section scan).
constexpr uint32_t kMaxResourceBlocks = 65'536;
constexpr uint32_t kMaxAdditionalInfoBlocks = 4'096;
constexpr uint32_t kMaxIccBytes = 16u << 20;
constexpr uint32_t kMaxThumbnailBytes = 16u << 20;
constexpr uint32_t kMaxThumbnailSide = 4'096;

constexpr uint32_t fourcc(const char (&s)[5]) noexcept
{
    return (uint32_t(uint8_t(s[0])) << 24) | (uint32_t(uint8_t(s[1])) << 16) | (uint32_t(uint8_t(s[2])) << 8) |
           uint32_t(uint8_t(s[3]));
}

// Big-endian integer at `offset` of the stream.
template <typename T> std::optional<T> readBe(StreamReader& stream, uint64_t offset) noexcept
{
    std::array<std::byte, sizeof(T)> raw{};
    if (FAILED(stream.readAt(offset, raw)))
    {
        return std::nullopt;
    }
    T value = 0;
    for (const auto b : raw)
    {
        value = static_cast<T>((static_cast<uint64_t>(value) << 8) | std::to_integer<uint8_t>(b));
    }
    return value;
}

// PackBits (Apple TN1023), as used by Photoshop. Fails when the input ends before `out` is full;
// output past the end of the row is dropped (tolerated, never written).
bool unpackBits(std::span<const std::byte> in, std::span<std::byte> out) noexcept
{
    size_t i = 0;
    size_t o = 0;
    while (o < out.size())
    {
        if (i >= in.size())
        {
            return false;
        }
        const auto n = static_cast<int8_t>(std::to_integer<uint8_t>(in[i++]));
        if (n >= 0)
        {
            const size_t len = static_cast<size_t>(n) + 1;
            if (len > in.size() - i)
            {
                return false;
            }
            const size_t copy = std::min(len, out.size() - o);
            std::memcpy(out.data() + o, in.data() + i, copy);
            i += len;
            o += copy;
        }
        else if (n != -128)
        {
            const size_t len = static_cast<size_t>(1 - n);
            if (i >= in.size())
            {
                return false;
            }
            const std::byte value = in[i++];
            const size_t fill = std::min(len, out.size() - o);
            std::fill_n(out.data() + o, fill, value);
            o += fill;
        }
    }
    return true;
}

// Decodes a JPEG (embedded thumbnail) with the JPEG decoder of Windows, to 32bppBGRA.
HRESULT decodeJpeg(std::span<const std::byte> jpeg, ImageBuffer& out) noexcept
try
{
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, jpeg.empty() || jpeg.size() > kMaxThumbnailBytes);
    wil::com_ptr_nothrow<IWICImagingFactory> factory;
    RETURN_IF_FAILED(
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    wil::com_ptr_nothrow<IStream> stream;
    stream.attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(jpeg.data()), static_cast<UINT>(jpeg.size())));
    RETURN_IF_NULL_ALLOC(stream);
    wil::com_ptr_nothrow<IWICBitmapDecoder> decoder;
    RETURN_IF_FAILED(factory->CreateDecoder(GUID_ContainerFormatJpeg, nullptr, &decoder));
    RETURN_IF_FAILED(decoder->Initialize(stream.get(), WICDecodeMetadataCacheOnDemand));
    wil::com_ptr_nothrow<IWICBitmapFrameDecode> frame;
    RETURN_IF_FAILED(decoder->GetFrame(0, &frame));
    UINT width = 0;
    UINT height = 0;
    RETURN_IF_FAILED(frame->GetSize(&width, &height));
    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE,
                 width == 0 || height == 0 || width > kMaxThumbnailSide || height > kMaxThumbnailSide);
    wil::com_ptr_nothrow<IWICBitmapSource> converted;
    RETURN_IF_FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.get(), &converted));
    RETURN_IF_FAILED(out.allocate(width, height, PixelFormat::Bgra8));
    return converted->CopyPixels(nullptr, out.stride, static_cast<UINT>(out.pixels.size()),
                                 reinterpret_cast<BYTE*>(out.pixels.data()));
}
CATCH_RETURN()

class PsdBackend final : public Backend
{
  public:
    HRESULT open(StreamReader& stream) noexcept override
    try
    {
        std::array<std::byte, kHeaderSize> header{};
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, FAILED(stream.readAt(0, header)));
        ByteReader h(header);
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, *h.u32be() != fourcc("8BPS"));
        const uint16_t version = *h.u16be();
        RETURN_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, version != 1 && version != 2);
        m_psb = version == 2;
        h.skip(6); // reserved
        m_channels = *h.u16be();
        m_height = *h.u32be();
        m_width = *h.u32be();
        m_depth = *h.u16be();
        m_mode = *h.u16be();

        const uint32_t maxSide = m_psb ? kPsbMaxSide : kPsdMaxSide;
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, m_channels == 0 || m_channels > kMaxChannels);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, m_width == 0 || m_height == 0 || m_width > maxSide || m_height > maxSide);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, m_depth != 1 && m_depth != 8 && m_depth != 16 && m_depth != 32);
        switch (m_mode)
        {
        case kBitmap:
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, m_depth != 1);
            m_colorChannels = 1;
            break;
        case kIndexed:
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, m_depth != 8);
            m_colorChannels = 1;
            break;
        case kGrayscale:
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, m_depth == 1);
            m_colorChannels = 1;
            break;
        case kRgb:
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, m_depth == 1);
            m_colorChannels = 3;
            break;
        case kCmyk:
        case kMultichannel:
        case kDuotone:
        case kLab:
            // No exact conversion to RGB without a color management engine (CMYK, duotone inks,
            // multichannel spot colors) or not written yet (Lab): docs/notes/layers.md.
            return E_NOTIMPL;
        default:
            return WINCODEC_ERR_BADHEADER;
        }
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, m_channels < m_colorChannels);

        // Color mode data: the palette of indexed images (256 R, then 256 G, then 256 B).
        uint64_t pos = kHeaderSize;
        const auto colorModeLength = readBe<uint32_t>(stream, pos);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !colorModeLength);
        pos += 4;
        if (m_mode == kIndexed)
        {
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, *colorModeLength < 768);
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, FAILED(stream.readAt(pos, m_palette)));
        }
        pos += *colorModeLength;
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, pos > stream.size());

        // Image resources.
        const auto resourcesLength = readBe<uint32_t>(stream, pos);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !resourcesLength);
        pos += 4;
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, *resourcesLength > stream.size() - std::min(pos, stream.size()));
        scanResources(stream, pos, *resourcesLength);
        pos += *resourcesLength;

        // Layer and mask information (8-byte length in PSB).
        uint64_t layersLength = 0;
        if (m_psb)
        {
            const auto length = readBe<uint64_t>(stream, pos);
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !length);
            layersLength = *length;
            pos += 8;
        }
        else
        {
            const auto length = readBe<uint32_t>(stream, pos);
            RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !length);
            layersLength = *length;
            pos += 4;
        }
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, layersLength > stream.size() - std::min(pos, stream.size()));
        scanLayerSection(stream, pos, layersLength);
        pos += layersLength;

        // Image data: compression, then the planar merged image.
        const auto compression = readBe<uint16_t>(stream, pos);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, !compression);
        // 2 and 3 (ZIP without / with prediction) are defined for layer channels; never seen in the
        // merged image data and not implemented.
        RETURN_HR_IF(E_NOTIMPL, *compression == 2 || *compression == 3);
        RETURN_HR_IF(WINCODEC_ERR_BADHEADER, *compression > 1);
        m_rle = *compression == 1;
        m_dataOffset = pos + 2;

        // Files saved without "Maximize compatibility": the image data is not the composite.
        // Compositing the layers is not implemented.
        RETURN_HR_IF(E_NOTIMPL, !m_hasRealMergedData);

        // The first extra channel holds the transparency of the merged image only when the layer
        // section says so (specification: negative layer count; Mtrn/Mt16/Mt32 keys). Otherwise extra
        // channels are saved selections or spot channels and are ignored.
        m_alpha = m_channels > m_colorChannels && (m_mode == kRgb || m_mode == kGrayscale) && m_mergedTransparency;
        m_usedChannels = m_colorChannels + (m_alpha ? 1u : 0u);
        m_rowBytes = m_depth == 1 ? (static_cast<uint64_t>(m_width) + 7) / 8
                                  : static_cast<uint64_t>(m_width) * (m_depth / 8);

        m_info = ImageInfo{};
        m_info.width = m_width;
        m_info.height = m_height;
        m_info.nativeFormat = m_depth == 32 ? PixelFormat::RgbaFloat
                              : m_depth == 16 ? PixelFormat::Rgba16
                                              : PixelFormat::Bgra8;
        m_info.hasAlpha = m_alpha || (m_mode == kIndexed && m_transparentIndex < 256);
        m_info.dpiX = m_dpiX;
        m_info.dpiY = m_dpiY;

        uint32_t stride = 0;
        size_t bytes = 0;
        RETURN_IF_FAILED(checkedImageSize(m_width, m_height, m_info.nativeFormat, kDefaultMaxPixels, stride, bytes));

        // Refuse image data that cannot fit in the file before allocating anything.
        const uint64_t available = stream.size() - std::min(m_dataOffset, stream.size());
        const uint64_t rows = static_cast<uint64_t>(m_usedChannels) * m_height;
        const uint64_t minBytes = m_rle ? rows * (countSize() + 2) : rows * m_rowBytes;
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, available < minBytes);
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

        // Start of every row of the channels used (they are the first ones in the file).
        const uint64_t rows = static_cast<uint64_t>(m_usedChannels) * m_height;
        std::vector<uint64_t> rowOffsets(rows);
        std::vector<uint32_t> rowSizes(rows);
        if (m_rle)
        {
            // Byte counts of every row of every channel (2 bytes, 4 in PSB), then the data.
            const uint64_t tableBytes = static_cast<uint64_t>(m_channels) * m_height * countSize();
            RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, tableBytes > stream.size() - m_dataOffset);
            std::vector<std::byte> table(static_cast<size_t>(rows * countSize()));
            RETURN_IF_FAILED_EXPECTED(stream.readAt(m_dataOffset, table));
            ByteReader t(table);
            // PackBits never needs more than one header byte per 128 data bytes, plus a few slack bytes
            // for writers that split runs differently.
            const uint64_t maxRow = m_rowBytes + m_rowBytes / 64 + 16;
            uint64_t offset = m_dataOffset + tableBytes;
            for (uint64_t i = 0; i < rows; ++i)
            {
                const uint32_t count = m_psb ? *t.u32be() : *t.u16be();
                RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, count > maxRow);
                rowOffsets[i] = offset;
                rowSizes[i] = count;
                offset += count;
            }
            RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, offset > stream.size());
        }
        else
        {
            for (uint64_t i = 0; i < rows; ++i)
            {
                rowOffsets[i] = m_dataOffset + i * m_rowBytes;
                rowSizes[i] = static_cast<uint32_t>(m_rowBytes);
            }
            RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, m_dataOffset + rows * m_rowBytes > stream.size());
        }

        std::vector<std::byte> row(static_cast<size_t>(m_rowBytes));
        std::vector<std::byte> packed;
        for (uint32_t c = 0; c < m_usedChannels; ++c)
        {
            for (uint32_t y = 0; y < m_height; ++y)
            {
                const uint64_t i = static_cast<uint64_t>(c) * m_height + y;
                if (m_rle)
                {
                    packed.resize(rowSizes[i]);
                    RETURN_IF_FAILED_EXPECTED(stream.readAt(rowOffsets[i], packed));
                    RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !unpackBits(packed, row));
                }
                else
                {
                    RETURN_IF_FAILED_EXPECTED(stream.readAt(rowOffsets[i], row));
                }
                storeRow(c, y, row, out);
            }
        }
        if (m_alpha)
        {
            removeWhiteMatte(out);
        }
        return S_OK;
    }
    CATCH_RETURN()

    HRESULT colorProfile(std::vector<std::byte>& icc) noexcept override
    try
    {
        icc.clear();
        // A grayscale profile does not describe the BGRA output, and 32-bit output is linear scRGB
        // (WIC convention for 128bppRGBAFloat): the profile is exposed for RGB and indexed only.
        if (m_icc.empty() || m_depth == 32 || (m_mode != kRgb && m_mode != kIndexed))
        {
            return S_FALSE;
        }
        // ICC header: data color space at offset 16.
        if (ByteReader(std::span(m_icc).subspan(16, 4)).u32be() != fourcc("RGB "))
        {
            return S_FALSE;
        }
        icc = m_icc;
        return S_OK;
    }
    CATCH_RETURN()

    HRESULT embeddedImage(StreamReader& stream, EmbeddedImage kind, ImageBuffer& out) noexcept override
    try
    {
        // One small embedded image: the thumbnail; no separate preview.
        RETURN_HR_IF_EXPECTED(WINCODEC_ERR_CODECNOTHUMBNAIL, kind != EmbeddedImage::Thumbnail);
        RETURN_HR_IF(WINCODEC_ERR_CODECNOTHUMBNAIL, m_thumbnailSize == 0);
        std::vector<std::byte> data(m_thumbnailSize);
        RETURN_IF_FAILED(stream.readAt(m_thumbnailOffset, data));
        ByteReader r(data);
        // 28-byte header: format, width, height, widthbytes, total size, compressed size, bits per pixel, planes.
        const auto format = r.u32be();
        const auto width = r.u32be();
        const auto height = r.u32be();
        const auto widthBytes = r.u32be();
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !r.skip(8));
        const auto bitsPerPixel = r.u16be();
        const auto planes = r.u16be();
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, !planes);
        RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, *width == 0 || *height == 0 || *width > kMaxThumbnailSide ||
                                                *height > kMaxThumbnailSide);
        const auto payload = std::span(data).subspan(r.position());
        if (*format == 1) // kJpegRGB
        {
            RETURN_IF_FAILED(decodeJpeg(payload, out));
        }
        else if (*format == 0) // kRawRGB: rows of `widthbytes` bytes, 24 bits per pixel
        {
            RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, *bitsPerPixel != 24 || *planes != 1);
            RETURN_HR_IF(WINCODEC_ERR_BADIMAGE, *widthBytes < static_cast<uint64_t>(*width) * 3 ||
                                                    payload.size() / *widthBytes < *height);
            RETURN_IF_FAILED(out.allocate(*width, *height, PixelFormat::Bgra8));
            for (uint32_t y = 0; y < *height; ++y)
            {
                const std::byte* src = payload.data() + static_cast<size_t>(y) * *widthBytes;
                std::byte* dst = out.pixels.data() + static_cast<size_t>(y) * out.stride;
                for (uint32_t x = 0; x < *width; ++x)
                {
                    dst[x * 4 + 0] = src[x * 3 + 2];
                    dst[x * 4 + 1] = src[x * 3 + 1];
                    dst[x * 4 + 2] = src[x * 3 + 0];
                    dst[x * 4 + 3] = std::byte{255};
                }
            }
        }
        else
        {
            return WINCODEC_ERR_BADIMAGE;
        }
        if (m_thumbnailBgr)
        {
            // Photoshop 4.0 thumbnail (resource 1033): red and blue swapped.
            for (uint32_t y = 0; y < out.height; ++y)
            {
                std::byte* p = out.pixels.data() + static_cast<size_t>(y) * out.stride;
                for (uint32_t x = 0; x < out.width; ++x)
                {
                    std::swap(p[x * 4 + 0], p[x * 4 + 2]);
                }
            }
        }
        return S_OK;
    }
    CATCH_RETURN()

  private:
    uint32_t countSize() const noexcept
    {
        return m_psb ? 4u : 2u;
    }

    // Image resource blocks: signature, id, Pascal name (padded to even), size, data (padded to even).
    // Optional data: a damaged section stops the scan, it never fails the file.
    void scanResources(StreamReader& stream, uint64_t start, uint64_t length) noexcept
    {
        const uint64_t end = start + length;
        uint64_t pos = start;
        bool thumbnailFound = false;
        for (uint32_t block = 0; block < kMaxResourceBlocks && end - pos >= 12; ++block)
        {
            const auto signature = readBe<uint32_t>(stream, pos);
            const auto id = readBe<uint16_t>(stream, pos + 4);
            const auto nameLength = readBe<uint8_t>(stream, pos + 6);
            if (!signature || !id || !nameLength)
            {
                return;
            }
            // Photoshop writes "8BIM"; ImageReady and others "MeSa", "PHUT", "AgHg", "DCSR".
            const uint64_t nameField = (1u + *nameLength + 1u) & ~uint64_t{1};
            const uint64_t sizeOffset = pos + 6 + nameField;
            if (sizeOffset + 4 > end)
            {
                return;
            }
            const auto size = readBe<uint32_t>(stream, sizeOffset);
            if (!size)
            {
                return;
            }
            const uint64_t dataOffset = sizeOffset + 4;
            if (*size > end - dataOffset)
            {
                return;
            }
            if (*signature == fourcc("8BIM"))
            {
                onResource(stream, *id, dataOffset, *size, thumbnailFound);
            }
            pos = dataOffset + ((static_cast<uint64_t>(*size) + 1) & ~uint64_t{1});
            if (pos > end)
            {
                return;
            }
        }
    }

    void onResource(StreamReader& stream, uint16_t id, uint64_t offset, uint32_t size, bool& thumbnailFound) noexcept
    {
        switch (id)
        {
        case kResolutionInfo:
            if (size >= 16)
            {
                // hRes (16.16 fixed, pixels per inch), hResUnit, widthUnit, vRes, vResUnit, heightUnit.
                const auto h = readBe<uint32_t>(stream, offset);
                const auto v = readBe<uint32_t>(stream, offset + 8);
                if (h && v && *h > 0 && *v > 0 && *h <= (100'000u << 16) && *v <= (100'000u << 16))
                {
                    m_dpiX = *h / 65536.0;
                    m_dpiY = *v / 65536.0;
                }
            }
            break;
        case kThumbnail:
        case kThumbnailPs4:
            // 1036 takes precedence over the older 1033.
            if (size > 28 && size <= kMaxThumbnailBytes && (!thumbnailFound || id == kThumbnail))
            {
                m_thumbnailOffset = offset;
                m_thumbnailSize = size;
                m_thumbnailBgr = id == kThumbnailPs4;
                thumbnailFound = id == kThumbnail;
            }
            break;
        case kIccProfile:
            if (size >= 128 && size <= kMaxIccBytes)
            {
                // Read now: header data, and the stream is not kept by the backend.
                m_icc.resize(size);
                if (FAILED(stream.readAt(offset, m_icc)))
                {
                    m_icc.clear();
                }
            }
            break;
        case kTransparencyIndex:
            if (size >= 2)
            {
                if (const auto index = readBe<uint16_t>(stream, offset); index && *index < 256)
                {
                    m_transparentIndex = *index;
                }
            }
            break;
        case kVersionInfo:
            // Version (4 bytes), then "hasRealMergedData".
            if (size >= 5)
            {
                if (const auto flag = readBe<uint8_t>(stream, offset + 4))
                {
                    m_hasRealMergedData = *flag != 0;
                }
            }
            break;
        default:
            break;
        }
    }

    // Looks for the merged transparency flags. Optional data: a damaged section stops the scan.
    void scanLayerSection(StreamReader& stream, uint64_t start, uint64_t length) noexcept
    {
        if (length == 0)
        {
            return;
        }
        const uint64_t end = start + length;
        uint64_t pos = start;

        // Layer info: length (8 bytes in PSB), layer count. "If it is a negative number, its absolute
        // value is the number of layers and the first alpha channel contains the transparency data for
        // the merged result."
        const uint32_t lengthSize = m_psb ? 8u : 4u;
        if (end - pos < lengthSize)
        {
            return;
        }
        const auto layerInfoLength = m_psb ? readBe<uint64_t>(stream, pos)
                                           : readBe<uint32_t>(stream, pos).transform([](uint32_t v) { return uint64_t{v}; });
        if (!layerInfoLength || *layerInfoLength > end - pos - lengthSize)
        {
            return;
        }
        if (*layerInfoLength >= 2)
        {
            if (const auto count = readBe<uint16_t>(stream, pos + lengthSize); count && static_cast<int16_t>(*count) < 0)
            {
                m_mergedTransparency = true;
            }
        }
        pos += lengthSize + *layerInfoLength;

        // Global layer mask info (always a 4-byte length).
        if (end - pos < 4)
        {
            return;
        }
        const auto maskLength = readBe<uint32_t>(stream, pos);
        if (!maskLength || *maskLength > end - pos - 4)
        {
            return;
        }
        pos += 4 + *maskLength;

        // Additional layer information blocks: signature "8BIM" or "8B64", key, length (8 bytes for
        // some keys in PSB), data.
        for (uint32_t block = 0; block < kMaxAdditionalInfoBlocks && end - pos >= 12; ++block)
        {
            const auto signature = readBe<uint32_t>(stream, pos);
            const auto key = readBe<uint32_t>(stream, pos + 4);
            if (!signature || !key || (*signature != fourcc("8BIM") && *signature != fourcc("8B64")))
            {
                return;
            }
            const bool longLength = *signature == fourcc("8B64") || (m_psb && isLongLengthKey(*key));
            std::optional<uint64_t> size;
            if (longLength)
            {
                if (end - pos < 16)
                {
                    return;
                }
                size = readBe<uint64_t>(stream, pos + 8);
            }
            else
            {
                size = readBe<uint32_t>(stream, pos + 8).transform([](uint32_t v) { return uint64_t{v}; });
            }
            const uint64_t dataOffset = pos + 8 + (longLength ? 8 : 4);
            if (!size || *size > end - dataOffset)
            {
                return;
            }
            if (*key == fourcc("Mtrn") || *key == fourcc("Mt16") || *key == fourcc("Mt32"))
            {
                m_mergedTransparency = true; // "saving merged transparency": no data
            }
            else if ((*key == fourcc("Lr16") || *key == fourcc("Lr32")) && *size >= 2)
            {
                // Layer info of 16 and 32-bit documents: same layout as the layer info section,
                // starting with the layer count.
                if (const auto count = readBe<uint16_t>(stream, dataOffset); count && static_cast<int16_t>(*count) < 0)
                {
                    m_mergedTransparency = true;
                }
            }
            pos = dataOffset + *size;
        }
    }

    static bool isLongLengthKey(uint32_t key) noexcept
    {
        // Specification: in PSB, these keys have an 8-byte length.
        static constexpr std::array kKeys{fourcc("LMsk"), fourcc("Lr16"), fourcc("Lr32"), fourcc("Layr"),
                                          fourcc("Mt16"), fourcc("Mt32"), fourcc("Mtrn"), fourcc("Alph"),
                                          fourcc("FMsk"), fourcc("lnk2"), fourcc("FEid"), fourcc("FXid"),
                                          fourcc("PxSD")};
        return std::ranges::find(kKeys, key) != kKeys.end();
    }

    // Writes one decoded row of channel `c` into the output.
    void storeRow(uint32_t c, uint32_t y, std::span<const std::byte> row, ImageBuffer& out) const noexcept
    {
        std::byte* line = out.pixels.data() + static_cast<size_t>(y) * out.stride;
        const auto u8 = [&](size_t i) { return std::to_integer<uint8_t>(row[i]); };
        if (m_depth == 1)
        {
            // Bitmap mode: 1 is black.
            for (uint32_t x = 0; x < m_width; ++x)
            {
                const bool black = (u8(x >> 3) >> (7 - (x & 7))) & 1;
                const auto v = black ? std::byte{0} : std::byte{255};
                std::byte* p = line + static_cast<size_t>(x) * 4;
                p[0] = p[1] = p[2] = v;
                p[3] = std::byte{255};
            }
            return;
        }
        if (m_depth == 8)
        {
            for (uint32_t x = 0; x < m_width; ++x)
            {
                std::byte* p = line + static_cast<size_t>(x) * 4;
                const std::byte v = row[x];
                if (m_mode == kIndexed)
                {
                    const uint8_t index = u8(x);
                    p[0] = m_palette[512 + index];
                    p[1] = m_palette[256 + index];
                    p[2] = m_palette[index];
                    p[3] = index == m_transparentIndex ? std::byte{0} : std::byte{255};
                }
                else if (c == m_colorChannels) // transparency
                {
                    p[3] = v;
                }
                else if (m_colorChannels == 1)
                {
                    p[0] = p[1] = p[2] = v;
                    p[3] = std::byte{255};
                }
                else
                {
                    p[2 - c] = v; // R, G, B -> BGRA
                    p[3] = c == 0 ? std::byte{255} : p[3];
                }
            }
            return;
        }
        // 16-bit -> RGBA16, 32-bit float -> RGBA float. Samples are big-endian.
        for (uint32_t x = 0; x < m_width; ++x)
        {
            if (m_depth == 16)
            {
                const auto v = static_cast<uint16_t>((u8(x * 2) << 8) | u8(x * 2 + 1));
                auto* p = reinterpret_cast<uint16_t*>(line + static_cast<size_t>(x) * 8);
                setSample(p, c, v, uint16_t{0xFFFF});
            }
            else
            {
                const uint32_t bits = (uint32_t(u8(x * 4)) << 24) | (uint32_t(u8(x * 4 + 1)) << 16) |
                                      (uint32_t(u8(x * 4 + 2)) << 8) | uint32_t(u8(x * 4 + 3));
                float v = std::bit_cast<float>(bits);
                if (!std::isfinite(v))
                {
                    v = 0.0f;
                }
                auto* p = reinterpret_cast<float*>(line + static_cast<size_t>(x) * 16);
                setSample(p, c, v, 1.0f);
            }
        }
    }

    template <typename T> void setSample(T* p, uint32_t c, T v, T opaque) const noexcept
    {
        if (c == m_colorChannels)
        {
            p[3] = v;
        }
        else if (m_colorChannels == 1)
        {
            p[0] = p[1] = p[2] = v;
            p[3] = opaque;
        }
        else
        {
            p[c] = v;
            if (c == 0)
            {
                p[3] = opaque;
            }
        }
    }

    // The merged image of a document with transparency is composited over white:
    // stored = color * alpha + white * (1 - alpha). Recovers the color (straight alpha).
    void removeWhiteMatte(ImageBuffer& out) const noexcept
    {
        for (uint32_t y = 0; y < m_height; ++y)
        {
            std::byte* line = out.pixels.data() + static_cast<size_t>(y) * out.stride;
            for (uint32_t x = 0; x < m_width; ++x)
            {
                if (m_depth == 8)
                {
                    auto* p = reinterpret_cast<uint8_t*>(line + static_cast<size_t>(x) * 4);
                    unmatte(p, 255u);
                }
                else if (m_depth == 16)
                {
                    auto* p = reinterpret_cast<uint16_t*>(line + static_cast<size_t>(x) * 8);
                    unmatte(p, 65535u);
                }
                else
                {
                    auto* p = reinterpret_cast<float*>(line + static_cast<size_t>(x) * 16);
                    const float a = p[3];
                    for (int i = 0; i < 3; ++i)
                    {
                        p[i] = a > 0.0f ? (p[i] - (1.0f - a)) / a : 0.0f;
                    }
                }
            }
        }
    }

    // Integer version, rounded to nearest; color channels at 0..2, alpha at 3 (BGRA or RGBA alike).
    template <typename T> static void unmatte(T* p, uint32_t max) noexcept
    {
        const uint32_t a = p[3];
        for (int i = 0; i < 3; ++i)
        {
            if (a == 0)
            {
                p[i] = 0;
                continue;
            }
            const int64_t premultiplied = static_cast<int64_t>(p[i]) - (max - a); // color * alpha / max
            const int64_t value = (premultiplied * max + a / 2) / a;
            p[i] = static_cast<T>(std::clamp<int64_t>(value, 0, max));
        }
    }

    ImageInfo m_info;
    bool m_psb = false;
    uint16_t m_channels = 0;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    uint16_t m_depth = 0;
    uint16_t m_mode = 0;
    uint32_t m_colorChannels = 0;
    uint32_t m_usedChannels = 0;
    uint64_t m_rowBytes = 0;
    bool m_rle = false;
    uint64_t m_dataOffset = 0;
    bool m_alpha = false;
    bool m_mergedTransparency = false;
    bool m_hasRealMergedData = true;
    std::array<std::byte, 768> m_palette{};
    uint32_t m_transparentIndex = 0x10000; // none
    double m_dpiX = 96.0;
    double m_dpiY = 96.0;
    std::vector<std::byte> m_icc;
    uint64_t m_thumbnailOffset = 0;
    uint32_t m_thumbnailSize = 0;
    bool m_thumbnailBgr = false;
};

} // namespace

std::unique_ptr<Backend> createPsdBackend()
{
    return std::make_unique<PsdBackend>();
}

} // namespace omni::layers

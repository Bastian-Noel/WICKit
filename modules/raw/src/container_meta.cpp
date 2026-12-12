// EXIF / XMP of CR3 and RAF containers (see raw/container_meta.h).

#include "raw/container_meta.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <functional>
#include <span>
#include <vector>

#include "wickit/core/exif.h"

namespace wickit::raw
{
namespace
{

constexpr uint64_t kMaxBoxes = 256;           // per container level
constexpr size_t kMaxCmtBytes = 256 * 1024;   // one CMTn TIFF structure
constexpr size_t kMaxXmpBytes = 4u << 20;
constexpr size_t kMaxIfdEntries = 512;
constexpr size_t kMaxJpegSegments = 64;

constexpr std::array<uint8_t, 16> kCanonUuid = {0x85, 0xc0, 0xb6, 0x87, 0x82, 0x0f, 0x11, 0xe0,
                                                0x81, 0x11, 0xf4, 0xce, 0x46, 0x2b, 0x6a, 0x48};
constexpr std::array<uint8_t, 16> kXmpUuid = {0xbe, 0x7a, 0xcf, 0xcb, 0x97, 0xa9, 0x42, 0xe8,
                                              0x9c, 0x71, 0x99, 0x94, 0x91, 0xe3, 0xaf, 0xac};

uint32_t be32(const uint8_t* p) noexcept
{
    return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | p[3];
}

// Reads `size` bytes at `offset` when they lie inside the stream.
bool readBlock(StreamReader& s, uint64_t offset, uint64_t size, std::vector<std::byte>& out) noexcept
try
{
    if (offset > s.size() || size > s.size() - offset)
    {
        return false;
    }
    out.resize(static_cast<size_t>(size));
    return SUCCEEDED(s.readAt(offset, out));
}
catch (...)
{
    return false;
}

// ------------------------------------------------------------------------------- ISO BMFF

struct Box
{
    uint32_t type = 0;
    std::array<uint8_t, 16> uuid{};
    uint64_t payload = 0; // first byte after the header (and the uuid)
    uint64_t end = 0;
};

constexpr uint32_t fourcc(const char (&s)[5]) noexcept
{
    return (uint32_t(uint8_t(s[0])) << 24) | (uint32_t(uint8_t(s[1])) << 16) | (uint32_t(uint8_t(s[2])) << 8) |
           uint32_t(uint8_t(s[3]));
}

// Calls `fn` for each box in [begin, end); stops when fn returns false or the structure is invalid.
void forEachBox(StreamReader& s, uint64_t begin, uint64_t end, const std::function<bool(const Box&)>& fn) noexcept
{
    end = std::min(end, s.size());
    uint64_t pos = begin;
    for (uint64_t n = 0; n < kMaxBoxes && pos + 8 <= end; ++n)
    {
        uint8_t h[16] = {};
        const size_t want = pos + 16 <= end ? 16 : 8;
        if (FAILED(s.readAt(pos, {reinterpret_cast<std::byte*>(h), want})))
        {
            return;
        }
        Box box;
        box.type = be32(h + 4);
        uint64_t size = be32(h);
        uint64_t header = 8;
        if (size == 1)
        {
            if (want < 16)
            {
                return;
            }
            size = (uint64_t{be32(h + 8)} << 32) | be32(h + 12);
            header = 16;
        }
        else if (size == 0)
        {
            size = end - pos;
        }
        if (size < header || size > end - pos)
        {
            return;
        }
        box.payload = pos + header;
        box.end = pos + size;
        if (box.type == fourcc("uuid"))
        {
            if (box.payload + 16 > box.end ||
                FAILED(s.readAt(box.payload, {reinterpret_cast<std::byte*>(box.uuid.data()), 16})))
            {
                return;
            }
            box.payload += 16;
        }
        if (!fn(box))
        {
            return;
        }
        pos = box.end;
    }
}

// ------------------------------------------------------------------------------- TIFF IFD

uint32_t typeSize(uint16_t type) noexcept
{
    switch (type)
    {
    case 1: case 2: case 6: case 7: return 1;
    case 3: case 8: return 2;
    case 4: case 9: case 11: case 13: return 4;
    case 5: case 10: case 12: return 8;
    default: return 0;
    }
}

// Width of the units to swap for big-endian data (a RATIONAL is two LONGs).
uint32_t swapUnit(uint16_t type) noexcept
{
    switch (type)
    {
    case 3: case 8: return 2;
    case 4: case 9: case 11: case 13: case 5: case 10: return 4;
    case 12: return 8;
    default: return 1;
    }
}

// Copies the entries of IFD0 of `tiff` into `builder` (little-endian values), skipping the
// pointers and image-data tags the Builder cannot represent.
void copyIfd(std::span<const std::byte> tiff, exif::Builder::Ifd target, exif::Builder& builder) noexcept
try
{
    if (tiff.size() < 8)
    {
        return;
    }
    const auto u8 = [&](size_t i) { return std::to_integer<uint8_t>(tiff[i]); };
    bool big = false;
    if (u8(0) == 'I' && u8(1) == 'I' && u8(2) == 42 && u8(3) == 0)
    {
        big = false;
    }
    else if (u8(0) == 'M' && u8(1) == 'M' && u8(2) == 0 && u8(3) == 42)
    {
        big = true;
    }
    else
    {
        return;
    }
    const auto u16 = [&](size_t i) -> uint32_t { return big ? (u8(i) << 8) | u8(i + 1) : (u8(i + 1) << 8) | u8(i); };
    const auto rd32 = [&](size_t i) -> uint64_t {
        return big ? (uint64_t{u8(i)} << 24) | (u8(i + 1) << 16) | (u8(i + 2) << 8) | u8(i + 3)
                   : (uint64_t{u8(i + 3)} << 24) | (u8(i + 2) << 16) | (u8(i + 1) << 8) | u8(i);
    };
    const uint64_t ifd = rd32(4);
    if (ifd < 8 || ifd + 2 > tiff.size())
    {
        return;
    }
    const size_t count = std::min<size_t>(u16(static_cast<size_t>(ifd)), kMaxIfdEntries);
    for (size_t i = 0; i < count; ++i)
    {
        const uint64_t e = ifd + 2 + i * 12;
        if (e + 12 > tiff.size())
        {
            return;
        }
        const uint16_t tag = static_cast<uint16_t>(u16(static_cast<size_t>(e)));
        const uint16_t type = static_cast<uint16_t>(u16(static_cast<size_t>(e) + 2));
        const uint64_t n = rd32(static_cast<size_t>(e) + 4);
        const uint32_t unit = typeSize(type);
        if (unit == 0 || n == 0)
        {
            continue;
        }
        switch (tag)
        {
        case 0x8769: case 0x8825: case 0xA005: case 0x014A: case 0x0111: case 0x0117: case 0x0144: case 0x0145:
        case 0x0201: case 0x0202: case 0x927C: case 0x02BC: case 0x83BB: case 0x8649: case 0x8773:
            continue; // sub-IFD pointers, image data, maker note / packets stored elsewhere
        default:
            break;
        }
        const uint64_t bytes = uint64_t{unit} * n;
        uint64_t at = e + 8;
        if (bytes > 4)
        {
            at = rd32(static_cast<size_t>(e) + 8);
        }
        if (bytes > 8192 || at + bytes > tiff.size())
        {
            continue;
        }
        std::vector<std::byte> value(tiff.begin() + static_cast<ptrdiff_t>(at),
                                     tiff.begin() + static_cast<ptrdiff_t>(at + bytes));
        if (big)
        {
            const uint32_t w = swapUnit(type);
            for (size_t k = 0; w > 1 && k + w <= value.size(); k += w)
            {
                std::reverse(value.begin() + static_cast<ptrdiff_t>(k), value.begin() + static_cast<ptrdiff_t>(k + w));
            }
        }
        builder.raw(target, tag, type, static_cast<uint32_t>(n), value);
    }
}
catch (...)
{
}

// ------------------------------------------------------------------------------- CR3

HRESULT readCr3(StreamReader& s, Backend::Metadata& out) noexcept
try
{
    std::vector<std::byte> header;
    if (FAILED(s.readHeader(12, header)) || header.size() < 12 || std::memcmp(header.data() + 4, "ftyp", 4) != 0 ||
        std::memcmp(header.data() + 8, "crx ", 4) != 0)
    {
        return S_FALSE;
    }
    exif::Builder builder;
    std::vector<std::byte> xmp;
    const auto readCmt = [&](const Box& b, exif::Builder::Ifd ifd) {
        std::vector<std::byte> tiff;
        if (b.end - b.payload <= kMaxCmtBytes && readBlock(s, b.payload, b.end - b.payload, tiff))
        {
            copyIfd(tiff, ifd, builder);
        }
    };
    forEachBox(s, 0, s.size(), [&](const Box& top) {
        if (top.type == fourcc("uuid") && top.uuid == kXmpUuid)
        {
            if (xmp.empty() && top.end - top.payload <= kMaxXmpBytes)
            {
                (void)readBlock(s, top.payload, top.end - top.payload, xmp);
            }
        }
        else if (top.type == fourcc("moov"))
        {
            forEachBox(s, top.payload, top.end, [&](const Box& inner) {
                if (inner.type == fourcc("uuid") && inner.uuid == kCanonUuid)
                {
                    forEachBox(s, inner.payload, inner.end, [&](const Box& cmt) {
                        if (cmt.type == fourcc("CMT1"))
                        {
                            readCmt(cmt, exif::Builder::Ifd::Ifd0);
                        }
                        else if (cmt.type == fourcc("CMT2"))
                        {
                            readCmt(cmt, exif::Builder::Ifd::Exif);
                        }
                        else if (cmt.type == fourcc("CMT4"))
                        {
                            readCmt(cmt, exif::Builder::Ifd::Gps);
                        }
                        return true;
                    });
                }
                return true;
            });
        }
        return true;
    });
    out.orientationApplied = true;
    if (!builder.empty())
    {
        if (FAILED(builder.build(out.exif)))
        {
            out.exif.clear();
        }
    }
    out.xmp = std::move(xmp);
    return out.exif.empty() && out.xmp.empty() ? S_FALSE : S_OK;
}
catch (...)
{
    return S_FALSE;
}

// ------------------------------------------------------------------------------- RAF

HRESULT readRaf(StreamReader& s, Backend::Metadata& out) noexcept
try
{
    std::vector<std::byte> header;
    constexpr char kMagic[] = "FUJIFILMCCD-RAW ";
    if (FAILED(s.readHeader(0x5C, header)) || header.size() < 0x5C || std::memcmp(header.data(), kMagic, 16) != 0)
    {
        return S_FALSE;
    }
    const auto* h = reinterpret_cast<const uint8_t*>(header.data());
    const uint64_t jpegOffset = be32(h + 0x54);
    const uint64_t jpegLength = be32(h + 0x58);
    if (jpegOffset < 0x5C || jpegOffset > s.size() || jpegLength < 4 || jpegLength > s.size() - jpegOffset)
    {
        return S_FALSE;
    }
    const uint64_t jpegEnd = jpegOffset + jpegLength;
    uint8_t soi[2] = {};
    if (FAILED(s.readAt(jpegOffset, {reinterpret_cast<std::byte*>(soi), 2})) || soi[0] != 0xFF || soi[1] != 0xD8)
    {
        return S_FALSE;
    }
    constexpr char kExif[] = {'E', 'x', 'i', 'f', 0, 0};
    constexpr char kXmpNs[] = "http://ns.adobe.com/xap/1.0/";
    uint64_t pos = jpegOffset + 2;
    std::vector<std::byte> tiff;
    std::vector<std::byte> xmp;
    for (size_t n = 0; n < kMaxJpegSegments && pos + 4 <= jpegEnd; ++n)
    {
        uint8_t m[4] = {};
        if (FAILED(s.readAt(pos, {reinterpret_cast<std::byte*>(m), 4})) || m[0] != 0xFF)
        {
            break;
        }
        const uint8_t marker = m[1];
        if (marker == 0xFF) // fill byte
        {
            ++pos;
            continue;
        }
        if (marker == 0xDA || marker == 0xD9) // SOS, EOI: no more metadata segments
        {
            break;
        }
        if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD8))
        {
            pos += 2;
            continue;
        }
        const uint32_t length = (uint32_t{m[2]} << 8) | m[3];
        if (length < 2 || pos + 2 + length > jpegEnd)
        {
            break;
        }
        if (marker == 0xE1)
        {
            std::vector<std::byte> payload;
            if (readBlock(s, pos + 4, length - 2, payload))
            {
                if (tiff.empty() && payload.size() > 6 && std::memcmp(payload.data(), kExif, 6) == 0)
                {
                    tiff.assign(payload.begin() + 6, payload.end());
                }
                else if (xmp.empty() && payload.size() > sizeof(kXmpNs) &&
                         std::memcmp(payload.data(), kXmpNs, sizeof(kXmpNs)) == 0) // includes the NUL
                {
                    xmp.assign(payload.begin() + static_cast<ptrdiff_t>(sizeof(kXmpNs)), payload.end());
                }
            }
        }
        pos += 2 + length;
    }
    out.orientationApplied = true;
    if (!tiff.empty() && SUCCEEDED(exif::rebuild(tiff, {}, out.exif)))
    {
        // compact copy of the source TIFF structure
    }
    else
    {
        out.exif.clear();
    }
    out.xmp = std::move(xmp);
    return out.exif.empty() && out.xmp.empty() ? S_FALSE : S_OK;
}
catch (...)
{
    return S_FALSE;
}

} // namespace

HRESULT readContainerMetadata(StreamReader& stream, Backend::Metadata& out) noexcept
{
    out = {};
    std::vector<std::byte> head;
    if (FAILED(stream.readHeader(16, head)) || head.size() < 12)
    {
        return S_FALSE;
    }
    HRESULT hr = readCr3(stream, out);
    if (hr == S_FALSE && head.size() >= 16)
    {
        out = {};
        hr = readRaf(stream, out);
    }
    if (hr != S_OK)
    {
        out = {};
    }
    return hr;
}

} // namespace wickit::raw

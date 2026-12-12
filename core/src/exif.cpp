#include "wickit/core/exif.h"

#include <wincodec.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <optional>
#include <string_view>

#include <wil/result.h>

namespace wickit::exif
{

namespace
{

constexpr uint16_t kTagOrientation = 274;
constexpr uint16_t kTagXmp = 700;
constexpr uint16_t kTagIptc = 33723;
constexpr uint16_t kTagExifIfd = 34665;
constexpr uint16_t kTagGpsIfd = 34853;
constexpr uint16_t kTagInteropIfd = 40965;
constexpr uint16_t kTypeShort = 3;
constexpr uint16_t kTypeLong = 4;
constexpr uint16_t kTypeIfd = 13;
constexpr uint16_t kTagJpegOffset = 513; // JPEGInterchangeFormat (IFD1 thumbnail)
constexpr uint16_t kTagJpegLength = 514;
constexpr int kDepthIfd1 = 3;            // Parser::ifd depth of IFD1: no sub-IFD, nothing dropped
constexpr uint32_t kMaxEntries = 1024; // per IFD

// Image data and structure tags dropped from IFD0: they point into the original file.
constexpr uint16_t kDroppedTags[] = {273, 279, 324, 325, 330, 513, 514};

// Size of one element of a TIFF field type, 0 for unknown types.
uint32_t typeSize(uint16_t type) noexcept
{
    switch (type)
    {
    case 1:  // BYTE
    case 2:  // ASCII
    case 6:  // SBYTE
    case 7:  // UNDEFINED
        return 1;
    case 3:  // SHORT
    case 8:  // SSHORT
        return 2;
    case 4:  // LONG
    case 9:  // SLONG
    case 11: // FLOAT
    case 13: // IFD
        return 4;
    case 5:  // RATIONAL
    case 10: // SRATIONAL
    case 12: // DOUBLE
        return 8;
    default:
        return 0;
    }
}

// Byte-swap unit of a type (RATIONAL is two LONGs).
uint32_t swapUnit(uint16_t type) noexcept
{
    switch (type)
    {
    case 5:
    case 10:
        return 4;
    default:
        return typeSize(type);
    }
}

struct IfdTable;

struct Entry
{
    uint16_t tag = 0;
    uint16_t type = 0;
    uint32_t count = 0;
    std::vector<std::byte> data; // little-endian values
    std::unique_ptr<IfdTable> sub;    // Exif / GPS / Interop pointer
};

struct IfdTable
{
    std::vector<Entry> entries;
};

class Parser
{
  public:
    Parser(const ReadFn& read, uint64_t size) noexcept : m_read(read), m_size(size)
    {
    }

    HRESULT header(uint32_t& firstIfd)
    {
        std::byte h[8];
        RETURN_HR_IF(WINCODEC_ERR_BADMETADATAHEADER, m_size < 8);
        RETURN_IF_FAILED(m_read(0, h));
        if (h[0] == std::byte{'I'} && h[1] == std::byte{'I'})
        {
            m_bigEndian = false;
        }
        else if (h[0] == std::byte{'M'} && h[1] == std::byte{'M'})
        {
            m_bigEndian = true;
        }
        else
        {
            return WINCODEC_ERR_BADMETADATAHEADER;
        }
        const uint16_t magic = u16(h + 2);
        // 42: TIFF; ORF uses "RO" / "SR", RW2 0x55 with the same IFD layout.
        RETURN_HR_IF(WINCODEC_ERR_BADMETADATAHEADER, magic != 42 && magic != 0x4F52 && magic != 0x5352 && magic != 0x55);
        firstIfd = u32(h + 4);
        return S_OK;
    }

    // Reads the IFD at `offset`. depth 0 = IFD0, 1 = Exif / GPS, 2 = Interop.
    HRESULT ifd(uint32_t offset, int depth, IfdTable& out)
    {
        RETURN_HR_IF(WINCODEC_ERR_BADMETADATAHEADER, offset < 8 || offset > m_size || m_size - offset < 2);
        for (const uint32_t seen : m_visited)
        {
            RETURN_HR_IF(WINCODEC_ERR_BADMETADATAHEADER, seen == offset); // loop
        }
        m_visited.push_back(offset);
        std::byte countBytes[2];
        RETURN_IF_FAILED(m_read(offset, countBytes));
        const uint32_t count = u16(countBytes);
        RETURN_HR_IF(WINCODEC_ERR_BADMETADATAHEADER, count > kMaxEntries);
        const uint64_t tableBytes = static_cast<uint64_t>(count) * 12;
        RETURN_HR_IF(WINCODEC_ERR_BADMETADATAHEADER, m_size - offset - 2 < tableBytes);
        std::vector<std::byte> table(static_cast<size_t>(tableBytes));
        RETURN_IF_FAILED(m_read(offset + 2, table));

        for (uint32_t i = 0; i < count; ++i)
        {
            const std::byte* e = table.data() + static_cast<size_t>(i) * 12;
            Entry entry;
            entry.tag = u16(e);
            entry.type = u16(e + 2);
            entry.count = u32(e + 4);
            if (depth == 0 && std::ranges::find(kDroppedTags, entry.tag) != std::end(kDroppedTags))
            {
                continue;
            }
            const uint32_t size = typeSize(entry.type);
            if (size == 0 || entry.count == 0)
            {
                continue; // unknown type: skipped like WIC would
            }
            const bool pointer = (depth == 0 && (entry.tag == kTagExifIfd || entry.tag == kTagGpsIfd)) ||
                                 (depth == 1 && entry.tag == kTagInteropIfd);
            if (pointer)
            {
                if ((entry.type != kTypeLong && entry.type != kTypeIfd) || entry.count != 1)
                {
                    continue;
                }
                auto sub = std::make_unique<IfdTable>();
                if (FAILED(ifd(u32(e + 8), depth + 1, *sub)))
                {
                    continue; // a broken sub-IFD does not invalidate the rest
                }
                entry.sub = std::move(sub);
                out.entries.push_back(std::move(entry));
                continue;
            }
            const uint64_t bytes = static_cast<uint64_t>(entry.count) * size;
            if (bytes > kMaxMetadataBytes || m_total + bytes > kMaxMetadataBytes)
            {
                continue;
            }
            entry.data.resize(static_cast<size_t>(bytes));
            if (bytes <= 4)
            {
                std::memcpy(entry.data.data(), e + 8, static_cast<size_t>(bytes));
            }
            else
            {
                const uint32_t at = u32(e + 8);
                if (at > m_size || m_size - at < bytes || FAILED(m_read(at, entry.data)))
                {
                    continue; // value outside the block
                }
            }
            if (m_bigEndian)
            {
                const uint32_t unit = swapUnit(entry.type);
                for (size_t k = 0; unit > 1 && k + unit <= entry.data.size(); k += unit)
                {
                    std::reverse(entry.data.begin() + static_cast<ptrdiff_t>(k),
                                 entry.data.begin() + static_cast<ptrdiff_t>(k + unit));
                }
            }
            m_total += bytes;
            out.entries.push_back(std::move(entry));
        }
        return S_OK;
    }

    // Offset of the IFD that follows the one at `offset` (0: none). The IFD was read by ifd().
    HRESULT nextIfd(uint32_t offset, uint32_t& next)
    {
        next = 0;
        std::byte countBytes[2];
        RETURN_IF_FAILED(m_read(offset, countBytes));
        const uint64_t at = static_cast<uint64_t>(offset) + 2 + static_cast<uint64_t>(u16(countBytes)) * 12;
        RETURN_HR_IF(WINCODEC_ERR_BADMETADATAHEADER, at > m_size || m_size - at < 4);
        std::byte pointer[4];
        RETURN_IF_FAILED(m_read(at, pointer));
        next = u32(pointer);
        return S_OK;
    }

    [[nodiscard]] HRESULT read(uint64_t offset, std::span<std::byte> out) const
    {
        RETURN_HR_IF(WINCODEC_ERR_BADMETADATAHEADER, offset > m_size || m_size - offset < out.size());
        return m_read(offset, out);
    }

  private:
    [[nodiscard]] uint16_t u16(const std::byte* p) const noexcept
    {
        const auto a = std::to_integer<uint16_t>(p[0]);
        const auto b = std::to_integer<uint16_t>(p[1]);
        return static_cast<uint16_t>(m_bigEndian ? (a << 8) | b : (b << 8) | a);
    }
    [[nodiscard]] uint32_t u32(const std::byte* p) const noexcept
    {
        const uint32_t hi = u16(m_bigEndian ? p : p + 2);
        const uint32_t lo = u16(m_bigEndian ? p + 2 : p);
        return (hi << 16) | lo;
    }

    const ReadFn& m_read;
    uint64_t m_size;
    bool m_bigEndian = false;
    uint64_t m_total = 0;
    std::vector<uint32_t> m_visited;
};

void put16(std::vector<std::byte>& out, size_t at, uint32_t v)
{
    out[at] = static_cast<std::byte>(v & 0xff);
    out[at + 1] = static_cast<std::byte>((v >> 8) & 0xff);
}
void put32(std::vector<std::byte>& out, size_t at, uint32_t v)
{
    put16(out, at, v & 0xffff);
    put16(out, at + 2, v >> 16);
}

// Appends `ifd` (entries sorted by tag, no next IFD) and its values; returns its offset.
uint32_t write(IfdTable& ifd, std::vector<std::byte>& out)
{
    std::ranges::stable_sort(ifd.entries, {}, &Entry::tag);
    if (out.size() % 2 != 0)
    {
        out.push_back(std::byte{0});
    }
    const size_t start = out.size();
    const size_t n = ifd.entries.size();
    out.resize(start + 2 + n * 12 + 4, std::byte{0});
    put16(out, start, static_cast<uint32_t>(n));
    for (size_t i = 0; i < n; ++i)
    {
        Entry& e = ifd.entries[i];
        const size_t at = start + 2 + i * 12;
        put16(out, at, e.tag);
        if (e.sub)
        {
            put16(out, at + 2, kTypeLong);
            put32(out, at + 4, 1);
            const uint32_t subOffset = write(*e.sub, out);
            put32(out, at + 8, subOffset);
            continue;
        }
        put16(out, at + 2, e.type);
        put32(out, at + 4, e.count);
        if (e.data.size() <= 4)
        {
            std::memcpy(out.data() + at + 8, e.data.data(), e.data.size());
        }
        else
        {
            if (out.size() % 2 != 0)
            {
                out.push_back(std::byte{0});
            }
            put32(out, at + 8, static_cast<uint32_t>(out.size()));
            out.insert(out.end(), e.data.begin(), e.data.end());
        }
    }
    return static_cast<uint32_t>(start);
}

} // namespace

std::optional<size_t> tiffHeaderOffset(std::span<const std::byte> payload) noexcept
{
    auto startsWith = [&](size_t at, std::string_view text) {
        if (payload.size() < at + text.size())
        {
            return false;
        }
        for (size_t i = 0; i < text.size(); ++i)
        {
            if (payload[at + i] != static_cast<std::byte>(text[i]))
            {
                return false;
            }
        }
        return true;
    };
    using namespace std::string_view_literals;
    size_t at = 0;
    if (startsWith(0, "Exif\0\0"sv))
    {
        at = 6;
    }
    if (startsWith(at, "II*\0"sv) || startsWith(at, "MM\0*"sv))
    {
        return at;
    }
    return std::nullopt;
}

HRESULT rebuild(const ReadFn& read, uint64_t sourceSize, const RebuildOptions& options, std::vector<std::byte>& out) noexcept
try
{
    out.clear();
    RETURN_HR_IF(WINCODEC_ERR_BADMETADATAHEADER, sourceSize == 0 && options.xmp.empty() && options.iptc.empty());
    RETURN_HR_IF(WINCODEC_ERR_TOOMUCHMETADATA, options.xmp.size() > kMaxMetadataBytes);

    IfdTable ifd0;
    if (sourceSize > 0)
    {
        Parser parser(read, sourceSize);
        uint32_t first = 0;
        RETURN_IF_FAILED(parser.header(first));
        RETURN_IF_FAILED(parser.ifd(first, 0, ifd0));
    }
    if (!options.xmp.empty())
    {
        std::erase_if(ifd0.entries, [](const Entry& e) { return e.tag == kTagXmp; });
        Entry xmp;
        xmp.tag = kTagXmp;
        xmp.type = 1; // BYTE, as written by TIFF encoders
        xmp.count = static_cast<uint32_t>(options.xmp.size());
        xmp.data.assign(options.xmp.begin(), options.xmp.end());
        ifd0.entries.push_back(std::move(xmp));
    }
    if (!options.iptc.empty())
    {
        RETURN_HR_IF(WINCODEC_ERR_TOOMUCHMETADATA, options.iptc.size() > kMaxMetadataBytes);
        std::erase_if(ifd0.entries, [](const Entry& e) { return e.tag == kTagIptc; });
        Entry iptc;
        iptc.tag = kTagIptc;
        iptc.type = 7; // UNDEFINED
        iptc.count = static_cast<uint32_t>(options.iptc.size());
        iptc.data.assign(options.iptc.begin(), options.iptc.end());
        ifd0.entries.push_back(std::move(iptc));
    }
    if (options.resetOrientation)
    {
        for (Entry& e : ifd0.entries)
        {
            if (e.tag == kTagOrientation && (e.type == kTypeShort || e.type == kTypeLong) && !e.data.empty())
            {
                std::fill(e.data.begin(), e.data.end(), std::byte{0});
                e.data[0] = std::byte{1};
                e.count = 1;
                e.data.resize(typeSize(e.type));
            }
        }
    }
    RETURN_HR_IF(WINCODEC_ERR_BADMETADATAHEADER, ifd0.entries.empty());

    out = {std::byte{'I'}, std::byte{'I'}, std::byte{42}, std::byte{0}, std::byte{8}, std::byte{0}, std::byte{0},
           std::byte{0}};
    const uint32_t first = write(ifd0, out);
    RETURN_HR_IF(E_UNEXPECTED, first != 8);
    RETURN_HR_IF(WINCODEC_ERR_TOOMUCHMETADATA, out.size() > 2 * kMaxMetadataBytes + 4096);
    return S_OK;
}
CATCH_RETURN()

HRESULT rebuild(std::span<const std::byte> tiff, const RebuildOptions& options, std::vector<std::byte>& out) noexcept
{
    const ReadFn read = [tiff](uint64_t offset, std::span<std::byte> dst) -> HRESULT {
        if (offset > tiff.size() || tiff.size() - offset < dst.size())
        {
            return HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);
        }
        std::memcpy(dst.data(), tiff.data() + offset, dst.size());
        return S_OK;
    };
    return rebuild(read, tiff.size(), options, out);
}

struct Builder::State
{
    IfdTable ifds[3];
    size_t total = 0;
};

Builder::Builder() : m_state(std::make_unique<State>())
{
}
Builder::~Builder() = default;
Builder::Builder(Builder&&) noexcept = default;
Builder& Builder::operator=(Builder&&) noexcept = default;

namespace
{
constexpr size_t kMaxBuilderBytes = 64 * 1024;
constexpr size_t kMaxBuilderText = 1024;

void addEntry(Builder::State& state, Builder::Ifd ifd, uint16_t tag, uint16_t type, uint32_t count,
              std::vector<std::byte> data)
{
    if (count == 0 || state.total + data.size() > kMaxBuilderBytes)
    {
        return;
    }
    auto& entries = state.ifds[static_cast<size_t>(ifd)].entries;
    std::erase_if(entries, [tag](const Entry& e) { return e.tag == tag; });
    state.total += data.size();
    Entry e;
    e.tag = tag;
    e.type = type;
    e.count = count;
    e.data = std::move(data);
    entries.push_back(std::move(e));
}

void le32(std::vector<std::byte>& out, uint32_t v)
{
    for (int i = 0; i < 4; ++i)
    {
        out.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xff));
    }
}
} // namespace

void Builder::ascii(Ifd ifd, uint16_t tag, std::string_view text)
{
    text = text.substr(0, std::min(text.size(), kMaxBuilderText));
    while (!text.empty() && (text.back() == '\0' || text.back() == ' '))
    {
        text.remove_suffix(1);
    }
    if (text.empty())
    {
        return;
    }
    std::vector<std::byte> data;
    for (const char c : text)
    {
        const auto u = static_cast<unsigned char>(c);
        data.push_back(static_cast<std::byte>(u < 0x20 || u >= 0x7f ? ' ' : u));
    }
    data.push_back(std::byte{0});
    const auto count = static_cast<uint32_t>(data.size());
    addEntry(*m_state, ifd, tag, 2, count, std::move(data));
}

void Builder::shortValue(Ifd ifd, uint16_t tag, uint16_t value)
{
    addEntry(*m_state, ifd, tag, kTypeShort, 1,
             {static_cast<std::byte>(value & 0xff), static_cast<std::byte>(value >> 8)});
}

void Builder::longValue(Ifd ifd, uint16_t tag, uint32_t value)
{
    std::vector<std::byte> data;
    le32(data, value);
    addEntry(*m_state, ifd, tag, kTypeLong, 1, std::move(data));
}

void Builder::rational(Ifd ifd, uint16_t tag, uint32_t numerator, uint32_t denominator)
{
    const uint32_t n[1] = {numerator};
    const uint32_t d[1] = {denominator};
    rationals(ifd, tag, n, d);
}

void Builder::signedRational(Ifd ifd, uint16_t tag, int32_t numerator, int32_t denominator)
{
    if (denominator == 0)
    {
        return;
    }
    std::vector<std::byte> data;
    le32(data, static_cast<uint32_t>(numerator));
    le32(data, static_cast<uint32_t>(denominator));
    addEntry(*m_state, ifd, tag, 10, 1, std::move(data));
}

void Builder::rationals(Ifd ifd, uint16_t tag, std::span<const uint32_t> numerators,
                        std::span<const uint32_t> denominators)
{
    if (numerators.empty() || numerators.size() != denominators.size() || numerators.size() > 16)
    {
        return;
    }
    std::vector<std::byte> data;
    for (size_t i = 0; i < numerators.size(); ++i)
    {
        if (denominators[i] == 0)
        {
            return;
        }
        le32(data, numerators[i]);
        le32(data, denominators[i]);
    }
    const auto count = static_cast<uint32_t>(numerators.size());
    addEntry(*m_state, ifd, tag, 5, count, std::move(data));
}

void Builder::raw(Ifd ifd, uint16_t tag, uint16_t type, uint32_t count, std::span<const std::byte> bytes)
{
    if (typeSize(type) == 0 || static_cast<uint64_t>(typeSize(type)) * count != bytes.size())
    {
        return;
    }
    addEntry(*m_state, ifd, tag, type, count, std::vector<std::byte>(bytes.begin(), bytes.end()));
}

bool Builder::empty() const noexcept
{
    return std::ranges::all_of(m_state->ifds, [](const IfdTable& i) { return i.entries.empty(); });
}

HRESULT Builder::build(std::vector<std::byte>& tiff) const noexcept
try
{
    tiff.clear();
    RETURN_HR_IF(WINCODEC_ERR_BADMETADATAHEADER, empty());
    // Work on a copy: write() sorts the entries and moves nothing, but the sub-IFDs are owned by entries.
    IfdTable ifd0;
    for (const Entry& e : m_state->ifds[0].entries)
    {
        Entry copy;
        copy.tag = e.tag;
        copy.type = e.type;
        copy.count = e.count;
        copy.data = e.data;
        ifd0.entries.push_back(std::move(copy));
    }
    const auto addSub = [&](size_t which, uint16_t pointerTag) {
        if (m_state->ifds[which].entries.empty())
        {
            return;
        }
        Entry pointer;
        pointer.tag = pointerTag;
        pointer.type = kTypeLong;
        pointer.count = 1;
        pointer.sub = std::make_unique<IfdTable>();
        for (const Entry& e : m_state->ifds[which].entries)
        {
            Entry copy;
            copy.tag = e.tag;
            copy.type = e.type;
            copy.count = e.count;
            copy.data = e.data;
            pointer.sub->entries.push_back(std::move(copy));
        }
        ifd0.entries.push_back(std::move(pointer));
    };
    addSub(1, kTagExifIfd);
    addSub(2, kTagGpsIfd);
    tiff = {std::byte{'I'}, std::byte{'I'}, std::byte{42}, std::byte{0}, std::byte{8}, std::byte{0}, std::byte{0},
            std::byte{0}};
    const uint32_t first = write(ifd0, tiff);
    RETURN_HR_IF(E_UNEXPECTED, first != 8);
    return S_OK;
}
CATCH_RETURN()

HRESULT summarize(std::span<const std::byte> tiff, Summary& out) noexcept
try
{
    out = {};
    const ReadFn read = [tiff](uint64_t offset, std::span<std::byte> dst) -> HRESULT {
        RETURN_HR_IF(WINCODEC_ERR_BADMETADATAHEADER, offset > tiff.size() || tiff.size() - offset < dst.size());
        std::memcpy(dst.data(), tiff.data() + offset, dst.size());
        return S_OK;
    };
    Parser parser(read, tiff.size());
    uint32_t first = 0;
    RETURN_IF_FAILED(parser.header(first));
    IfdTable ifd0;
    RETURN_IF_FAILED(parser.ifd(first, 0, ifd0));
    for (const Entry& e : ifd0.entries)
    {
        if (e.tag == kTagOrientation && e.type == kTypeShort && e.data.size() >= 2)
        {
            const uint32_t v = std::to_integer<uint32_t>(e.data[0]) | (std::to_integer<uint32_t>(e.data[1]) << 8);
            out.orientation = v >= 1 && v <= 8 ? v : 0;
        }
    }
    uint32_t next = 0;
    if (FAILED(parser.nextIfd(first, next)) || next == 0)
    {
        return S_OK;
    }
    IfdTable ifd1;
    if (FAILED(parser.ifd(next, kDepthIfd1, ifd1)))
    {
        return S_OK; // a broken IFD1 does not invalidate IFD0
    }
    auto longValue = [&](uint16_t tag) -> std::optional<uint32_t> {
        for (const Entry& e : ifd1.entries)
        {
            if (e.tag == tag && e.count == 1 && (e.type == kTypeLong || e.type == kTypeShort))
            {
                uint32_t v = 0;
                std::memcpy(&v, e.data.data(), std::min<size_t>(e.data.size(), 4)); // little-endian values
                return v;
            }
        }
        return std::nullopt;
    };
    const auto offset = longValue(kTagJpegOffset);
    const auto length = longValue(kTagJpegLength);
    if (offset && length && *length > 0 && *length <= kMaxMetadataBytes)
    {
        std::vector<std::byte> jpeg(*length);
        if (SUCCEEDED(parser.read(*offset, jpeg)))
        {
            out.thumbnailJpeg = std::move(jpeg);
        }
    }
    return S_OK;
}
CATCH_RETURN()

bool resetXmpOrientation(std::vector<std::byte>& xmp) noexcept
{
    const std::string_view text(reinterpret_cast<const char*>(xmp.data()), xmp.size());
    constexpr std::string_view kName = "tiff:Orientation";
    bool changed = false;
    for (size_t pos = text.find(kName); pos != std::string_view::npos; pos = text.find(kName, pos + 1))
    {
        size_t i = pos + kName.size();
        auto skipSpaces = [&] {
            while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n'))
            {
                ++i;
            }
        };
        skipSpaces();
        if (i < text.size() && text[i] == '=')
        {
            ++i;
            skipSpaces();
            if (i < text.size() && (text[i] == '"' || text[i] == '\''))
            {
                ++i;
            }
            else
            {
                continue;
            }
        }
        else if (i < text.size() && text[i] == '>')
        {
            ++i;
            skipSpaces();
        }
        else
        {
            continue;
        }
        if (i < text.size() && text[i] >= '2' && text[i] <= '8' &&
            (i + 1 >= text.size() || text[i + 1] < '0' || text[i + 1] > '9'))
        {
            xmp[i] = std::byte{'1'};
            changed = true;
        }
    }
    return changed;
}

} // namespace wickit::exif

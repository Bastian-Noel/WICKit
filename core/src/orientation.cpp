// SPDX-License-Identifier: GPL-3.0-or-later
#include "wickit/core/orientation.h"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

#include <wil/resource.h>
#include <wil/result.h>

namespace wickit::orientation
{

namespace
{

// Orientation as a 2x2 integer matrix acting on (x right, y down): stored pixel -> displayed position.
// EXIF values: 1 normal, 2 mirror H, 3 rot 180, 4 mirror V, 5 transpose, 6 rotate 90 CW, 7 transverse, 8 rotate 90 CCW.
struct Mat
{
    int a, b, c, d; // [[a b] [c d]]
    bool operator==(const Mat&) const = default;
};

constexpr std::array<Mat, 8> kOrientations = {{
    {1, 0, 0, 1},   // 1
    {-1, 0, 0, 1},  // 2
    {-1, 0, 0, -1}, // 3
    {1, 0, 0, -1},  // 4
    {0, 1, 1, 0},   // 5
    {0, -1, 1, 0},  // 6
    {0, -1, -1, 0}, // 7
    {0, 1, -1, 0},  // 8
}};

constexpr Mat opMatrix(Op op) noexcept
{
    switch (op)
    {
    case Op::Left:
        return {0, 1, -1, 0};
    case Op::Right:
        return {0, -1, 1, 0};
    case Op::Rotate180:
        return {-1, 0, 0, -1};
    case Op::FlipHorizontal:
        return {-1, 0, 0, 1};
    case Op::FlipVertical:
        return {1, 0, 0, -1};
    }
    return {1, 0, 0, 1};
}

constexpr Mat mul(const Mat& l, const Mat& r) noexcept
{
    return {l.a * r.a + l.b * r.c, l.a * r.b + l.b * r.d, l.c * r.a + l.d * r.c, l.c * r.b + l.d * r.d};
}

constexpr size_t kMaxIfdEntries = 4096;
constexpr uint64_t kMaxXmpBytes = 4u << 20;

class Cursor
{
  public:
    Cursor(const ReadFn& read, uint64_t size, bool big) : m_read(read), m_size(size), m_big(big)
    {
    }
    void setBig(bool big) noexcept
    {
        m_big = big;
    }
    HRESULT bytes(uint64_t offset, std::span<std::byte> out) const noexcept
    {
        RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_INVALID_DATA), offset > m_size || out.size() > m_size - offset);
        return m_read(offset, out);
    }
    HRESULT u16(uint64_t offset, uint16_t& v) const noexcept
    {
        std::array<std::byte, 2> b{};
        RETURN_IF_FAILED(bytes(offset, b));
        v = m_big ? static_cast<uint16_t>((std::to_integer<unsigned>(b[0]) << 8) | std::to_integer<unsigned>(b[1]))
                  : static_cast<uint16_t>((std::to_integer<unsigned>(b[1]) << 8) | std::to_integer<unsigned>(b[0]));
        return S_OK;
    }
    HRESULT u32(uint64_t offset, uint32_t& v) const noexcept
    {
        std::array<std::byte, 4> b{};
        RETURN_IF_FAILED(bytes(offset, b));
        uint32_t x = 0;
        for (size_t i = 0; i < 4; ++i)
        {
            x |= std::to_integer<uint32_t>(b[m_big ? 3 - i : i]) << (8 * i);
        }
        v = x;
        return S_OK;
    }

  private:
    const ReadFn& m_read;
    uint64_t m_size;
    bool m_big;
};

// Finds a single-digit tiff:Orientation (attribute or element form) in an XMP packet.
std::optional<std::pair<size_t, uint16_t>> findXmpDigit(std::span<const std::byte> packet) noexcept
{
    const std::string_view text(reinterpret_cast<const char*>(packet.data()), packet.size());
    constexpr std::string_view key = "tiff:Orientation";
    size_t pos = text.find(key);
    while (pos != std::string_view::npos)
    {
        size_t p = pos + key.size();
        // attribute: tiff:Orientation="6"   element: <tiff:Orientation>6</tiff:Orientation>
        if (p + 3 < text.size() && text[p] == '=' && (text[p + 1] == '"' || text[p + 1] == '\'') &&
            text[p + 2] >= '1' && text[p + 2] <= '8' && text[p + 3] == text[p + 1])
        {
            return std::pair{p + 2, static_cast<uint16_t>(text[p + 2] - '0')};
        }
        if (p + 2 < text.size() && text[p] == '>' && text[p + 1] >= '1' && text[p + 1] <= '8' && text[p + 2] == '<')
        {
            return std::pair{p + 1, static_cast<uint16_t>(text[p + 1] - '0')};
        }
        pos = text.find(key, pos + 1);
    }
    return std::nullopt;
}

} // namespace

uint16_t apply(uint16_t current, Op op) noexcept
{
    if (current < 1 || current > 8)
    {
        return 0;
    }
    const Mat m = mul(opMatrix(op), kOrientations[current - 1]);
    for (size_t i = 0; i < kOrientations.size(); ++i)
    {
        if (kOrientations[i] == m)
        {
            return static_cast<uint16_t>(i + 1);
        }
    }
    return 0;
}

HRESULT locate(const ReadFn& read, uint64_t fileSize, Location& out) noexcept
try
{
    out = Location{};
    std::array<std::byte, 8> head{};
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), fileSize < head.size());
    RETURN_IF_FAILED(read(0, head));
    const auto b0 = std::to_integer<unsigned>(head[0]);
    const auto b1 = std::to_integer<unsigned>(head[1]);
    const bool little = b0 == 'I' && b1 == 'I';
    const bool big = b0 == 'M' && b1 == 'M';
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), !little && !big);
    Cursor c(read, fileSize, big);
    uint16_t magic = 0;
    RETURN_IF_FAILED(c.u16(2, magic));
    // Only the classic TIFF magic (42): ORF ("IIRO"), RW2 (0x55) and BigTIFF (43) have their own layouts.
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), magic != 42);
    uint32_t ifd0 = 0;
    RETURN_IF_FAILED(c.u32(4, ifd0));
    uint16_t count = 0;
    RETURN_IF_FAILED(c.u16(ifd0, count));
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_NOT_FOUND), count == 0); // empty IFD0: no Orientation entry
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_INVALID_DATA), count > kMaxIfdEntries);
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_INVALID_DATA), static_cast<uint64_t>(ifd0) + 2 + count * 12ull > fileSize);

    bool found = false;
    for (uint32_t i = 0; i < count; ++i)
    {
        const uint64_t entry = static_cast<uint64_t>(ifd0) + 2 + i * 12ull;
        uint16_t tag = 0;
        uint16_t type = 0;
        uint32_t n = 0;
        RETURN_IF_FAILED(c.u16(entry, tag));
        RETURN_IF_FAILED(c.u16(entry + 2, type));
        RETURN_IF_FAILED(c.u32(entry + 4, n));
        if (tag == 274)
        {
            RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_INVALID_DATA), type != 3 || n != 1 || found);
            uint16_t v = 0;
            RETURN_IF_FAILED(c.u16(entry + 8, v));
            RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_INVALID_DATA), v < 1 || v > 8);
            out.bigEndian = big;
            out.valueOffset = entry + 8;
            out.value = v;
            found = true;
        }
        else if (tag == 700 && (type == 1 || type == 7) && n > 0 && n <= kMaxXmpBytes && !out.xmpDigitOffset)
        {
            // XMP packet: out-of-line (more than 4 bytes), best effort, never an error.
            uint32_t off = 0;
            if (n > 4 && SUCCEEDED(c.u32(entry + 8, off)) && static_cast<uint64_t>(off) + n <= fileSize)
            {
                std::vector<std::byte> packet(n);
                if (SUCCEEDED(c.bytes(off, packet)))
                {
                    if (const auto digit = findXmpDigit(packet))
                    {
                        out.xmpDigitOffset = static_cast<uint64_t>(off) + digit->first;
                        out.xmpValue = digit->second;
                    }
                }
            }
        }
    }
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_NOT_FOUND), !found);
    out.bigEndian = big;
    return S_OK;
}
CATCH_RETURN()

namespace
{

HRESULT readAt(HANDLE file, uint64_t offset, std::span<std::byte> out) noexcept
{
    OVERLAPPED ov{};
    ov.Offset = static_cast<DWORD>(offset & 0xFFFFFFFF);
    ov.OffsetHigh = static_cast<DWORD>(offset >> 32);
    DWORD got = 0;
    RETURN_IF_WIN32_BOOL_FALSE(ReadFile(file, out.data(), static_cast<DWORD>(out.size()), &got, &ov));
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_HANDLE_EOF), got != out.size());
    return S_OK;
}

HRESULT writeAt(HANDLE file, uint64_t offset, std::span<const std::byte> data) noexcept
{
    OVERLAPPED ov{};
    ov.Offset = static_cast<DWORD>(offset & 0xFFFFFFFF);
    ov.OffsetHigh = static_cast<DWORD>(offset >> 32);
    DWORD put = 0;
    RETURN_IF_WIN32_BOOL_FALSE(WriteFile(file, data.data(), static_cast<DWORD>(data.size()), &put, &ov));
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT), put != data.size());
    return S_OK;
}

std::array<std::byte, 2> encode(uint16_t v, bool big) noexcept
{
    const auto hi = static_cast<std::byte>(v >> 8);
    const auto lo = static_cast<std::byte>(v & 0xFF);
    return big ? std::array{hi, lo} : std::array{lo, hi};
}

HRESULT locateInFile(HANDLE file, Location& loc) noexcept
{
    LARGE_INTEGER size{};
    RETURN_IF_WIN32_BOOL_FALSE(GetFileSizeEx(file, &size));
    const ReadFn read = [file](uint64_t offset, std::span<std::byte> out) { return readAt(file, offset, out); };
    return locate(read, static_cast<uint64_t>(size.QuadPart), loc);
}

} // namespace

HRESULT rotateFile(const std::filesystem::path& path, Op op, bool dryRun, Report& out) noexcept
try
{
    out = Report{};
    Location loc;
    {
        wil::unique_hfile in(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                         FILE_ATTRIBUTE_NORMAL, nullptr));
        RETURN_LAST_ERROR_IF(!in);
        RETURN_IF_FAILED(locateInFile(in.get(), loc));
    }
    const uint16_t next = apply(loc.value, op);
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_INVALID_DATA), next == 0);
    out.before = loc.value;
    out.after = next;
    out.xmpUpdated = loc.xmpDigitOffset.has_value();
    if (dryRun || next == loc.value)
    {
        return S_OK; // nothing to write (a flip of a symmetrical case never happens, but stay safe)
    }

    // A read-only file is the user's way to say "do not modify": honored (ReplaceFileW would refuse anyway).
    const DWORD attributes = GetFileAttributesW(path.c_str());
    RETURN_LAST_ERROR_IF(attributes == INVALID_FILE_ATTRIBUTES);
    RETURN_HR_IF(E_ACCESSDENIED, (attributes & FILE_ATTRIBUTE_READONLY) != 0);

    // Temporary copy in the same folder (same volume: ReplaceFileW is then an atomic swap).
    std::filesystem::path tmp = path;
    tmp += L".wickitrot-" + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    RETURN_IF_WIN32_BOOL_FALSE(CopyFileW(path.c_str(), tmp.c_str(), TRUE));
    auto cleanup = wil::scope_exit([&] { DeleteFileW(tmp.c_str()); });
    {
        wil::unique_hfile f(CreateFileW(tmp.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                        FILE_ATTRIBUTE_NORMAL, nullptr));
        RETURN_LAST_ERROR_IF(!f);
        const auto value = encode(next, loc.bigEndian);
        RETURN_IF_FAILED(writeAt(f.get(), loc.valueOffset, value));
        if (loc.xmpDigitOffset)
        {
            const std::byte digit = static_cast<std::byte>('0' + next);
            RETURN_IF_FAILED(writeAt(f.get(), *loc.xmpDigitOffset, std::span(&digit, 1)));
        }
        RETURN_IF_WIN32_BOOL_FALSE(FlushFileBuffers(f.get()));
        // Verify what was written before swapping it in.
        Location check;
        RETURN_IF_FAILED(locateInFile(f.get(), check));
        RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT), check.value != next || check.valueOffset != loc.valueOffset);
    }
    RETURN_IF_WIN32_BOOL_FALSE(ReplaceFileW(path.c_str(), tmp.c_str(), nullptr, 0, nullptr, nullptr));
    cleanup.release(); // the temporary file is gone (it became the original)
    return S_OK;
}
CATCH_RETURN()

} // namespace wickit::orientation

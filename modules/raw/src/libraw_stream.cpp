#include "libraw_stream.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <limits>
#include <span>

namespace wickit::raw
{

StreamDatastream::StreamDatastream(StreamReader& stream)
    : m_stream(stream),
      m_size(static_cast<INT64>(std::min<uint64_t>(stream.size(), std::numeric_limits<INT64>::max()))),
      m_window(kWindow)
{
}

size_t StreamDatastream::readDirect(std::byte* out, size_t bytes) noexcept
{
    if (m_pos < 0 || m_pos >= m_size || bytes == 0)
    {
        return 0;
    }
    bytes = static_cast<size_t>(std::min<INT64>(static_cast<INT64>(bytes), m_size - m_pos));
    size_t got = 0;
    if (FAILED(m_stream.seek(static_cast<uint64_t>(m_pos))) ||
        FAILED(m_stream.readSome(std::span(out, bytes), got)))
    {
        return 0;
    }
    return got;
}

bool StreamDatastream::fillAt(INT64 offset) noexcept
{
    if (offset >= m_windowStart && offset < m_windowStart + static_cast<INT64>(m_windowLen))
    {
        return true;
    }
    if (offset < 0 || offset >= m_size)
    {
        return false;
    }
    m_windowLen = 0;
    const size_t bytes = static_cast<size_t>(std::min<INT64>(static_cast<INT64>(kWindow), m_size - offset));
    size_t got = 0;
    if (FAILED(m_stream.seek(static_cast<uint64_t>(offset))) ||
        FAILED(m_stream.readSome(std::span(m_window.data(), bytes), got)) || got == 0)
    {
        return false;
    }
    m_windowStart = offset;
    m_windowLen = got;
    return true;
}

// fread semantics: returns the number of complete items read.
int StreamDatastream::read(void* ptr, size_t size, size_t count) noexcept
{
    if (ptr == nullptr || size == 0 || count == 0 || count > std::numeric_limits<size_t>::max() / size)
    {
        return 0;
    }
    const size_t requested = size * count;
    if (m_pos < 0 || m_pos >= m_size)
    {
        m_missing += requested;
        return 0;
    }
    const size_t wanted =
        static_cast<size_t>(std::min<INT64>(static_cast<INT64>(std::min<size_t>(requested, INT64_MAX)), m_size - m_pos));
    auto* out = static_cast<std::byte*>(ptr);
    size_t done = 0;
    while (done < wanted)
    {
        const size_t left = wanted - done;
        if (m_pos >= m_windowStart && m_pos < m_windowStart + static_cast<INT64>(m_windowLen))
        {
            const size_t offset = static_cast<size_t>(m_pos - m_windowStart);
            const size_t n = std::min(left, m_windowLen - offset);
            std::memcpy(out + done, m_window.data() + offset, n);
            done += n;
            m_pos += static_cast<INT64>(n);
            continue;
        }
        if (left >= kWindow)
        {
            const size_t n = readDirect(out + done, left);
            done += n;
            m_pos += static_cast<INT64>(n);
            break;
        }
        if (!fillAt(m_pos))
        {
            break;
        }
    }
    m_missing += requested - done;
    const size_t items = done / size;
    return static_cast<int>(std::min<size_t>(items, static_cast<size_t>(std::numeric_limits<int>::max())));
}

// fseek semantics: 0 on success, -1 for an invalid whence or a negative position.
// Positions beyond the end are allowed (reads then return nothing), like a file.
int StreamDatastream::seek(INT64 offset, int whence) noexcept
{
    INT64 base = 0;
    switch (whence)
    {
    case SEEK_SET:
        base = 0;
        break;
    case SEEK_CUR:
        base = m_pos;
        break;
    case SEEK_END:
        base = m_size;
        break;
    default:
        return -1;
    }
    if ((offset > 0 && base > std::numeric_limits<INT64>::max() - offset) ||
        (offset < 0 && base + offset < 0))
    {
        return -1;
    }
    m_pos = base + offset;
    return 0;
}

int StreamDatastream::get_char() noexcept
{
    if (m_pos < 0 || m_pos >= m_size || !fillAt(m_pos))
    {
        ++m_missing;
        return -1;
    }
    const auto c = static_cast<unsigned char>(m_window[static_cast<size_t>(m_pos - m_windowStart)]);
    ++m_pos;
    return c;
}

// fgets semantics: at most size-1 characters, stops after '\n', always terminated.
// nullptr when nothing could be read.
char* StreamDatastream::gets(char* str, int size) noexcept
{
    if (str == nullptr || size < 1)
    {
        return nullptr;
    }
    int n = 0;
    while (n < size - 1)
    {
        const int c = get_char();
        if (c < 0)
        {
            break;
        }
        str[n++] = static_cast<char>(c);
        if (c == '\n')
        {
            break;
        }
    }
    str[n] = '\0';
    return (n == 0 && size > 1) ? nullptr : str;
}

// fscanf semantics for the only two formats LibRaw uses ("%d" and "%f"): skips leading
// white space, converts one number from at most 63 characters, advances past it.
int StreamDatastream::scanf_one(const char* format, void* value) noexcept
{
    if (format == nullptr || value == nullptr)
    {
        return -1;
    }
    const bool isInt = std::strcmp(format, "%d") == 0;
    if (!isInt && std::strcmp(format, "%f") != 0)
    {
        return -1;
    }
    int c = get_char();
    while (c >= 0 && std::isspace(c))
    {
        c = get_char();
    }
    if (c < 0)
    {
        return -1; // EOF
    }
    --m_pos; // unread the first non-space character
    char text[64]{};
    const INT64 start = m_pos;
    size_t len = 0;
    while (len < sizeof(text) - 1)
    {
        c = get_char();
        if (c < 0 || std::isspace(c))
        {
            break;
        }
        text[len++] = static_cast<char>(c);
    }
    int consumed = 0;
    const int converted = isInt ? sscanf_s(text, "%d%n", static_cast<int*>(value), &consumed)
                                : sscanf_s(text, "%f%n", static_cast<float*>(value), &consumed);
    m_pos = start + (converted == 1 ? consumed : 0);
    return converted == 1 ? 1 : 0;
}

} // namespace wickit::raw

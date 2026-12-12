#include "wickit/core/buffered_reader.h"

#include <algorithm>
#include <cstring>

namespace wickit
{

bool BufferedReader::fill() noexcept
{
    if (FAILED(m_error))
    {
        return false;
    }
    m_offset += m_len;
    m_pos = 0;
    m_len = 0;
    if (const HRESULT hr = m_stream.seek(m_offset); FAILED(hr))
    {
        m_error = hr;
        return false;
    }
    size_t got = 0;
    if (const HRESULT hr = m_stream.readSome(std::span(m_buffer), got); FAILED(hr))
    {
        m_error = hr;
        return false;
    }
    m_len = got;
    return got > 0;
}

int BufferedReader::peek() noexcept
{
    if (m_pos == m_len && !fill())
    {
        return -1;
    }
    return std::to_integer<int>(m_buffer[m_pos]);
}

int BufferedReader::get() noexcept
{
    const int c = peek();
    if (c >= 0)
    {
        ++m_pos;
    }
    return c;
}

bool BufferedReader::read(std::span<std::byte> out) noexcept
{
    size_t done = 0;
    while (done < out.size())
    {
        if (m_pos == m_len && !fill())
        {
            return false;
        }
        const size_t n = std::min(out.size() - done, m_len - m_pos);
        std::memcpy(out.data() + done, m_buffer.data() + m_pos, n);
        m_pos += n;
        done += n;
    }
    return true;
}

} // namespace wickit

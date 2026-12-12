#include "wickit/core/stream_reader.h"

#include <algorithm>
#include <limits>

#include <wil/result.h>

namespace wickit
{

namespace
{
constexpr HRESULT kEof = HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);
}

HRESULT StreamReader::init(IStream* stream) noexcept
{
    RETURN_HR_IF_NULL(E_INVALIDARG, stream);

    ULARGE_INTEGER current{};
    RETURN_IF_FAILED(stream->Seek(LARGE_INTEGER{}, STREAM_SEEK_CUR, &current));

    // Stat is cheaper, but not every IStream implements it: fall back to seeking to the end.
    uint64_t total = 0;
    STATSTG stat{};
    if (SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME)))
    {
        total = stat.cbSize.QuadPart;
    }
    else
    {
        ULARGE_INTEGER end{};
        RETURN_IF_FAILED(stream->Seek(LARGE_INTEGER{}, STREAM_SEEK_END, &end));
        total = end.QuadPart;
        LARGE_INTEGER back{};
        back.QuadPart = static_cast<LONGLONG>(current.QuadPart);
        RETURN_IF_FAILED(stream->Seek(back, STREAM_SEEK_SET, nullptr));
    }
    RETURN_HR_IF(E_INVALIDARG, current.QuadPart > total);

    m_stream = stream;
    m_base = current.QuadPart;
    m_size = total - current.QuadPart;
    m_pos = 0;
    return S_OK;
}

HRESULT StreamReader::seek(uint64_t offset) noexcept
{
    RETURN_HR_IF(E_UNEXPECTED, !m_stream);
    RETURN_HR_IF(kEof, offset > m_size);
    m_pos = offset;
    return S_OK;
}

HRESULT StreamReader::rawRead(uint64_t offset, std::span<std::byte> out, size_t& got) noexcept
{
    got = 0;
    RETURN_HR_IF(E_UNEXPECTED, !m_stream);
    if (offset >= m_size || out.empty())
    {
        return S_OK;
    }
    const uint64_t available = m_size - offset;
    const size_t wanted = static_cast<size_t>(std::min<uint64_t>(out.size(), available));

    LARGE_INTEGER where{};
    where.QuadPart = static_cast<LONGLONG>(m_base + offset);
    RETURN_IF_FAILED(m_stream->Seek(where, STREAM_SEEK_SET, nullptr));

    // IStream::Read may return fewer bytes than requested before the end: loop.
    while (got < wanted)
    {
        const ULONG chunk = static_cast<ULONG>(std::min<size_t>(wanted - got, std::numeric_limits<ULONG>::max()));
        ULONG n = 0;
        const HRESULT hr = m_stream->Read(out.data() + got, chunk, &n);
        RETURN_HR_IF(hr, FAILED(hr));
        if (n == 0)
        {
            break;
        }
        got += n;
    }
    return S_OK;
}

HRESULT StreamReader::read(std::span<std::byte> out) noexcept
{
    RETURN_IF_FAILED(readAt(m_pos, out));
    m_pos += out.size();
    return S_OK;
}

HRESULT StreamReader::readAt(uint64_t offset, std::span<std::byte> out) noexcept
{
    RETURN_HR_IF(E_UNEXPECTED, !m_stream);
    RETURN_HR_IF(kEof, offset > m_size || out.size() > m_size - offset);
    size_t got = 0;
    RETURN_IF_FAILED(rawRead(offset, out, got));
    RETURN_HR_IF(kEof, got != out.size());
    return S_OK;
}

HRESULT StreamReader::readSome(std::span<std::byte> out, size_t& got) noexcept
{
    RETURN_IF_FAILED(rawRead(m_pos, out, got));
    m_pos += got;
    return S_OK;
}

HRESULT StreamReader::readHeader(size_t maxBytes, std::vector<std::byte>& out) noexcept
try
{
    RETURN_HR_IF(E_UNEXPECTED, !m_stream);
    const size_t count = static_cast<size_t>(std::min<uint64_t>(maxBytes, m_size));
    out.resize(count);
    size_t got = 0;
    RETURN_IF_FAILED(rawRead(0, out, got));
    out.resize(got);
    return S_OK;
}
CATCH_RETURN()

HRESULT StreamReader::readAll(uint64_t maxBytes, std::vector<std::byte>& out) noexcept
try
{
    RETURN_HR_IF(E_UNEXPECTED, !m_stream);
    RETURN_HR_IF(E_OUTOFMEMORY, m_size > maxBytes || m_size > std::numeric_limits<size_t>::max());
    out.resize(static_cast<size_t>(m_size));
    RETURN_IF_FAILED(readAt(0, out));
    return S_OK;
}
CATCH_RETURN()

} // namespace wickit

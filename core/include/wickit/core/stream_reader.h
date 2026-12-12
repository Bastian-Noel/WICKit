// Bounded, seekable reader over an IStream (CLAUDE.md §13).
//
// The position of the stream when init() is called becomes offset 0: WIC may hand
// a decoder a stream that does not start at the beginning of the container.
// Not thread-safe: the owning COM object serializes access with its own lock.
#pragma once

#include <windows.h>
#include <objidl.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <wil/com.h>

namespace wickit
{

class StreamReader
{
  public:
    StreamReader() = default;

    // Takes a reference on `stream`, records its current position as the origin
    // and measures the readable size. Fails on a null or non-seekable stream.
    HRESULT init(IStream* stream) noexcept;

    [[nodiscard]] bool valid() const noexcept
    {
        return static_cast<bool>(m_stream);
    }
    [[nodiscard]] uint64_t size() const noexcept
    {
        return m_size;
    }
    [[nodiscard]] uint64_t tell() const noexcept
    {
        return m_pos;
    }
    [[nodiscard]] IStream* stream() const noexcept
    {
        return m_stream.get();
    }

    // Logical seek, checked against size(). Does not touch the underlying stream.
    HRESULT seek(uint64_t offset) noexcept;

    // Reads exactly out.size() bytes at the cursor, or fails with
    // HRESULT_FROM_WIN32(ERROR_HANDLE_EOF) without moving the cursor.
    HRESULT read(std::span<std::byte> out) noexcept;

    // Reads exactly out.size() bytes at `offset` (cursor unchanged).
    HRESULT readAt(uint64_t offset, std::span<std::byte> out) noexcept;

    // Reads up to `count` bytes at the cursor; `got` receives the amount read.
    HRESULT readSome(std::span<std::byte> out, size_t& got) noexcept;

    // Reads min(size(), maxBytes) bytes from offset 0, for format probing.
    HRESULT readHeader(size_t maxBytes, std::vector<std::byte>& out) noexcept;

    // Reads the whole stream, refusing anything larger than maxBytes
    // (only for libraries that cannot read incrementally, CLAUDE.md §7.1).
    HRESULT readAll(uint64_t maxBytes, std::vector<std::byte>& out) noexcept;

  private:
    HRESULT rawRead(uint64_t offset, std::span<std::byte> out, size_t& got) noexcept;

    wil::com_ptr_nothrow<IStream> m_stream;
    uint64_t m_base = 0;
    uint64_t m_size = 0;
    uint64_t m_pos = 0;
};

} // namespace wickit

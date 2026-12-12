// Byte-at-a-time reader with an internal buffer over a StreamReader, for formats
// parsed token by token (PNM, XPM...). Every read is bounded by the stream size.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "wickit/core/stream_reader.h"

namespace wickit
{

class BufferedReader
{
  public:
    // Starts reading at the current cursor of `stream`. The StreamReader must outlive this object.
    // Allocates its buffer on the heap (may throw std::bad_alloc): hosts may run us on small stacks.
    explicit BufferedReader(StreamReader& stream) : m_stream(stream), m_offset(stream.tell()), m_buffer(kBufferSize)
    {
    }

    // Next byte, or -1 at the end of the stream. A read error is sticky: see error().
    int peek() noexcept;
    int get() noexcept;

    // Reads exactly out.size() bytes; false at end of stream or on error.
    bool read(std::span<std::byte> out) noexcept;

    // Absolute position of the next byte in the stream.
    [[nodiscard]] uint64_t position() const noexcept
    {
        return m_offset + m_pos;
    }
    [[nodiscard]] HRESULT error() const noexcept
    {
        return m_error;
    }

  private:
    bool fill() noexcept;

    StreamReader& m_stream;
    uint64_t m_offset; // stream offset of m_buffer[0]
    static constexpr size_t kBufferSize = 64 * 1024;
    std::vector<std::byte> m_buffer;
    size_t m_pos = 0;
    size_t m_len = 0;
    HRESULT m_error = S_OK;
};

} // namespace wickit

// LibRaw datastream over wickit::StreamReader (CLAUDE.md §7.1: no full copy of the file).
//
// LibRaw parses headers with many tiny reads (get_char, 2/4-byte reads, seeks): a 64 KB
// window is cached; reads larger than the window go straight to the stream. A stream
// error reads as end of file (LibRaw then reports an I/O or data error).
// Never throws: every method is noexcept and the buffer is allocated by the constructor
// (which may throw std::bad_alloc, outside LibRaw).
#pragma once

#include <libraw.h>

#include <cstddef>
#include <cstdint>
#include <vector>

#include "wickit/core/stream_reader.h"

namespace wickit::raw
{

class StreamDatastream final : public LibRaw_abstract_datastream
{
  public:
    explicit StreamDatastream(StreamReader& stream);

    int valid() noexcept override
    {
        return m_stream.valid() ? 1 : 0;
    }
    int read(void* ptr, size_t size, size_t count) noexcept override;
    int seek(INT64 offset, int whence) noexcept override;
    INT64 tell() noexcept override
    {
        return m_pos;
    }
    INT64 size() noexcept override
    {
        return m_size;
    }
    int get_char() noexcept override;
    char* gets(char* str, int size) noexcept override;
    int scanf_one(const char* format, void* value) noexcept override;
    int eof() noexcept override
    {
        return m_pos >= m_size ? 1 : 0;
    }
    // No libjpeg in our LibRaw build (no dng-lossy): lossy DNG is unsupported.
    int jpeg_src(void*) noexcept override
    {
        return -1;
    }

    // Bytes LibRaw asked for that the stream could not supply (reads past the end, I/O errors).
    // LibRaw does not notice every truncation (some decoders leave zeros): the backend checks this.
    [[nodiscard]] uint64_t missingBytes() const noexcept
    {
        return m_missing;
    }
    void resetMissing() noexcept
    {
        m_missing = 0;
    }

  private:
    // Makes [m_pos, m_pos + 1) available in the window; false at end of stream or on error.
    bool fillAt(INT64 offset) noexcept;
    size_t readDirect(std::byte* out, size_t bytes) noexcept;

    StreamReader& m_stream;
    INT64 m_size;
    INT64 m_pos = 0;
    static constexpr size_t kWindow = 64 * 1024;
    std::vector<std::byte> m_window;
    INT64 m_windowStart = 0;
    size_t m_windowLen = 0;
    uint64_t m_missing = 0;
};

} // namespace wickit::raw

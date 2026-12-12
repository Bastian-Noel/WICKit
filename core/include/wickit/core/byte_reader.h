// Bounds-checked reader over an in-memory buffer (CLAUDE.md §9).
// Every read either succeeds completely or fails without moving the cursor.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace wickit
{

class ByteReader
{
  public:
    constexpr ByteReader() noexcept = default;
    constexpr explicit ByteReader(std::span<const std::byte> data) noexcept : m_data(data)
    {
    }

    [[nodiscard]] constexpr size_t size() const noexcept
    {
        return m_data.size();
    }
    [[nodiscard]] constexpr size_t position() const noexcept
    {
        return m_pos;
    }
    [[nodiscard]] constexpr size_t remaining() const noexcept
    {
        return m_data.size() - m_pos;
    }

    // Moves the cursor to an absolute offset; fails if the offset is past the end.
    constexpr bool seek(size_t offset) noexcept
    {
        if (offset > m_data.size())
        {
            return false;
        }
        m_pos = offset;
        return true;
    }

    constexpr bool skip(size_t count) noexcept
    {
        if (count > remaining())
        {
            return false;
        }
        m_pos += count;
        return true;
    }

    [[nodiscard]] constexpr std::optional<std::span<const std::byte>> bytes(size_t count) noexcept
    {
        if (count > remaining())
        {
            return std::nullopt;
        }
        auto result = m_data.subspan(m_pos, count);
        m_pos += count;
        return result;
    }

    [[nodiscard]] constexpr std::optional<uint8_t> u8() noexcept
    {
        return readUnsigned<uint8_t>(false);
    }
    [[nodiscard]] constexpr std::optional<uint16_t> u16le() noexcept
    {
        return readUnsigned<uint16_t>(false);
    }
    [[nodiscard]] constexpr std::optional<uint16_t> u16be() noexcept
    {
        return readUnsigned<uint16_t>(true);
    }
    [[nodiscard]] constexpr std::optional<uint32_t> u32le() noexcept
    {
        return readUnsigned<uint32_t>(false);
    }
    [[nodiscard]] constexpr std::optional<uint32_t> u32be() noexcept
    {
        return readUnsigned<uint32_t>(true);
    }
    [[nodiscard]] constexpr std::optional<uint64_t> u64le() noexcept
    {
        return readUnsigned<uint64_t>(false);
    }
    [[nodiscard]] constexpr std::optional<uint64_t> u64be() noexcept
    {
        return readUnsigned<uint64_t>(true);
    }

    // True if the bytes at the cursor equal `signature`; never moves the cursor.
    [[nodiscard]] constexpr bool startsWith(std::span<const std::byte> signature) const noexcept
    {
        if (signature.size() > remaining())
        {
            return false;
        }
        for (size_t i = 0; i < signature.size(); ++i)
        {
            if (m_data[m_pos + i] != signature[i])
            {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] constexpr bool startsWith(std::string_view ascii) const noexcept
    {
        if (ascii.size() > remaining())
        {
            return false;
        }
        for (size_t i = 0; i < ascii.size(); ++i)
        {
            if (m_data[m_pos + i] != static_cast<std::byte>(ascii[i]))
            {
                return false;
            }
        }
        return true;
    }

  private:
    template <typename T> constexpr std::optional<T> readUnsigned(bool bigEndian) noexcept
    {
        if (sizeof(T) > remaining())
        {
            return std::nullopt;
        }
        T value = 0;
        for (size_t i = 0; i < sizeof(T); ++i)
        {
            const auto b = static_cast<T>(std::to_integer<uint8_t>(m_data[m_pos + i]));
            const size_t shift = bigEndian ? (sizeof(T) - 1 - i) * 8 : i * 8;
            value = static_cast<T>(value | static_cast<T>(b << shift));
        }
        m_pos += sizeof(T);
        return value;
    }

    std::span<const std::byte> m_data;
    size_t m_pos = 0;
};

} // namespace wickit

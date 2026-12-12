// EXIF / XMP helpers (CLAUDE.md §8, §13 "Exif").
//
// Metadata blocks found in HEIF, JPEG XL, WebP, RAW... files are rebuilt into one compact,
// little-endian TIFF structure that WIC's native IFD reader decodes (WicFrame exposes it through
// IWICMetadataBlockReader): IFD0 with its Exif, GPS and Interoperability sub-IFDs, the XMP
// packet as tag 700 (like a TIFF file), no image data (strips, tiles, SubIFDs, IFD1 thumbnail).
// Parsing is bounds-checked and never trusts counts or offsets (CLAUDE.md §9).
#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace wickit::exif
{

// Reads exactly out.size() bytes at `offset` (relative to the TIFF header).
using ReadFn = std::function<HRESULT(uint64_t offset, std::span<std::byte> out)>;

// Upper bound of a rebuilt block: EXIF + XMP of a photo are a few hundred kilobytes at most.
inline constexpr size_t kMaxMetadataBytes = 16u << 20;

struct RebuildOptions
{
    // Writes Orientation (tag 274) = 1: the decoder already applied it (CLAUDE.md §8).
    bool resetOrientation = false;
    // XMP packet stored as tag 700 of IFD0 (replaces the one of the source). May be empty.
    std::span<const std::byte> xmp;
    // IPTC-NAA records (IIM) stored as tag 33723 of IFD0, like TIFF files do. May be empty.
    std::span<const std::byte> iptc;
};

// Offset of the TIFF header in an EXIF payload: 0 for "II*\0" / "MM\0*", 6 after "Exif\0\0".
[[nodiscard]] std::optional<size_t> tiffHeaderOffset(std::span<const std::byte> payload) noexcept;

// Rebuilds the TIFF structure read through `read` (sourceSize bytes from the TIFF header).
// sourceSize == 0: no EXIF, only the XMP packet (fails when there is none either).
// WINCODEC_ERR_BADMETADATAHEADER when the source is not a TIFF structure.
[[nodiscard]] HRESULT rebuild(const ReadFn& read, uint64_t sourceSize, const RebuildOptions& options,
                              std::vector<std::byte>& out) noexcept;
[[nodiscard]] HRESULT rebuild(std::span<const std::byte> tiff, const RebuildOptions& options,
                              std::vector<std::byte>& out) noexcept;

// Builds an EXIF TIFF structure from values a backend read in a file that has no EXIF of its own
// (EXR header attributes, DPX header, ...), so that the Details pane shows them. Only the standard
// tags of IFD0, Exif and GPS make sense here; no value is trusted: strings are cut and sanitized.
class Builder
{
  public:
    enum class Ifd : uint8_t
    {
        Ifd0,
        Exif,
        Gps,
    };
    Builder();
    ~Builder();
    Builder(Builder&&) noexcept;
    Builder& operator=(Builder&&) noexcept;

    // ASCII value (NUL added, at most 1024 bytes kept, control characters replaced by spaces);
    // empty strings are ignored.
    void ascii(Ifd ifd, uint16_t tag, std::string_view text);
    void shortValue(Ifd ifd, uint16_t tag, uint16_t value);
    void longValue(Ifd ifd, uint16_t tag, uint32_t value);
    // RATIONAL (denominator 0 ignored) / SRATIONAL.
    void rational(Ifd ifd, uint16_t tag, uint32_t numerator, uint32_t denominator);
    void signedRational(Ifd ifd, uint16_t tag, int32_t numerator, int32_t denominator);
    // Several RATIONALs (GPS coordinates: degrees, minutes, seconds).
    void rationals(Ifd ifd, uint16_t tag, std::span<const uint32_t> numerators, std::span<const uint32_t> denominators);
    // Raw value of a given TIFF type (BYTE = 1, UNDEFINED = 7...), little-endian multi-byte values.
    void raw(Ifd ifd, uint16_t tag, uint16_t type, uint32_t count, std::span<const std::byte> bytes);

    [[nodiscard]] bool empty() const noexcept;
    // WINCODEC_ERR_BADMETADATAHEADER when empty.
    [[nodiscard]] HRESULT build(std::vector<std::byte>& tiff) const noexcept;

    struct State; // implementation detail

  private:
    std::unique_ptr<State> m_state;
};

// What the core needs from the EXIF of a file besides the rebuilt block.
struct Summary
{
    // Orientation (tag 274) of IFD0, 0 when absent or invalid.
    uint32_t orientation = 0;
    // JPEG thumbnail of IFD1 (JPEGInterchangeFormat / JPEGInterchangeFormatLength), empty when absent.
    // Bytes only: its size is known once decoded (never trusted from the tags).
    std::vector<std::byte> thumbnailJpeg;
};
[[nodiscard]] HRESULT summarize(std::span<const std::byte> tiff, Summary& out) noexcept;

// Sets tiff:Orientation to 1 in an XMP packet (attribute or element form). True if changed.
bool resetXmpOrientation(std::vector<std::byte>& xmp) noexcept;

} // namespace wickit::exif

// SPDX-License-Identifier: GPL-3.0-or-later
//
// Lossless rotation of TIFF-structured photo files (docs/DECISIONS.md "Rotation sans perte"): only the 2-byte
// Orientation value (EXIF/TIFF tag 274, IFD0) is changed; pixels are never touched. The file is copied to a
// temporary file next to the original, patched there, verified, then swapped in with ReplaceFileW.
// Refused (never guessed): files that are not a TIFF structure (JPEG XL, HEIF/CR3, RAF, CRW...), files whose IFD0 has no
// Orientation entry (adding one would move data), anything that does not parse with every offset in bounds.
#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>

namespace wickit::orientation
{

// What the user asks for, applied to the image as displayed (after the current orientation).
enum class Op : uint8_t
{
    Left,  // 90 degrees counter-clockwise
    Right, // 90 degrees clockwise
    Rotate180,
    FlipHorizontal,
    FlipVertical,
};

// EXIF orientation (1..8, docs: System.Photo.Orientation) after `op`; 0 when `current` is not in 1..8.
[[nodiscard]] uint16_t apply(uint16_t current, Op op) noexcept;

// Reads exactly out.size() bytes at the absolute file offset.
using ReadFn = std::function<HRESULT(uint64_t offset, std::span<std::byte> out)>;

struct Location
{
    bool bigEndian = false;
    uint64_t valueOffset = 0; // 2-byte SHORT of the Orientation entry in IFD0
    uint16_t value = 0;       // current value (1..8)
    // Single digit of tiff:Orientation inside the XMP packet of IFD0 (tag 700), when there is one to keep in step.
    std::optional<uint64_t> xmpDigitOffset;
    uint16_t xmpValue = 0;
};

// HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED): not a TIFF structure; ERROR_NOT_FOUND: no Orientation entry in IFD0;
// ERROR_INVALID_DATA: structure out of bounds or value outside 1..8.
[[nodiscard]] HRESULT locate(const ReadFn& read, uint64_t fileSize, Location& out) noexcept;

struct Report
{
    uint16_t before = 0;
    uint16_t after = 0;
    bool xmpUpdated = false;
};

// Rotates `path`. dryRun: computes the result, writes nothing. On failure the original file is untouched and no
// temporary file is left.
[[nodiscard]] HRESULT rotateFile(const std::filesystem::path& path, Op op, bool dryRun, Report& out) noexcept;

} // namespace wickit::orientation

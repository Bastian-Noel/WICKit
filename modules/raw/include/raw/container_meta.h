// EXIF / XMP of the RAW containers that are not TIFF files themselves (CLAUDE.md §8, §9).
//
//  - CR3 (Canon): ISO base media file. The moov box holds a Canon uuid box with the TIFF
//    structures CMT1 (IFD0), CMT2 (Exif IFD), CMT3 (maker note, not read) and CMT4 (GPS IFD);
//    an XMP packet sits in another uuid box at the top level.
//  - RAF (Fujifilm): big-endian header ("FUJIFILMCCD-RAW ") that points at an embedded JPEG whose
//    APP1 segments carry the Exif TIFF structure (and sometimes an XMP packet).
// Parsers are bounded: box and segment counts, block sizes and every offset are checked against
// the stream; nothing the file announces is trusted.
#pragma once

#include <windows.h>

#include "omni/core/backend.h"
#include "omni/core/stream_reader.h"

namespace omni::raw
{

// S_OK: `out` holds an EXIF structure and/or an XMP packet (orientationApplied is set: the
// RAW backend develops the image with the orientation applied). S_FALSE: the stream is neither
// a CR3 nor a RAF container, or it carries no usable metadata.
HRESULT readContainerMetadata(StreamReader& stream, Backend::Metadata& out) noexcept;

} // namespace omni::raw

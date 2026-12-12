// Generic WIC decoder over a Backend (CLAUDE.md §6.1, §13).
//
// - Initialize reads the header only; pixels are decoded on the first CopyPixels
//   of a frame and kept in cache until the decoder is released (CLAUDE.md §7.1).
// - ThreadingModel=Both: objects aggregate the free-threaded marshaler and every
//   method takes the decoder lock.
// - No C++ exception crosses the COM boundary.
#pragma once

#include "wickit/core/backend.h"

namespace wickit
{

// Creates a decoder for `description` and returns the requested interface.
// Usable as a com::CreateInstanceFn through createDecoder<Description>.
HRESULT createWicDecoder(const DecoderDescription& description, REFIID riid, void** object) noexcept;

template <const DecoderDescription& Description> HRESULT createDecoder(REFIID riid, void** object) noexcept
{
    return createWicDecoder(Description, riid, object);
}

} // namespace wickit

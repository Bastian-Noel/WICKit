// LibRaw settings shared by the backend and the test reference tool (raw_reference), so
// that both develop a file the same way.
//
// Choices (docs/notes/raw.md):
// - camera white balance (as shot), camera matrix, sRGB primaries;
// - 16-bit output (CLAUDE.md §8, no forced 8-bit reduction) with the sRGB tone curve (power 2.4,
//   toe slope 12.92) instead of LibRaw's default BT.709 curve (2.222, 4.5): WIC treats UINT
//   formats (64bppRGBA as well as 32bppBGRA) as sRGB;
// - LibRaw's automatic brightness (default, 1 % of the pixels may clip), as a viewer shows it;
// - AHD demosaicing (LibRaw's default quality, set explicitly);
// - Fuji SuperCCD rotation and non-square pixel stretching applied (sizes predicted by
//   adjust_sizes_info_only()).
#pragma once

#include <libraw.h>

namespace wickit::raw
{

// LibRaw refuses raw buffers above this size (default 2048 MB): an Explorer thumbnail must
// never reserve gigabytes. 1 GB still fits 100+ megapixel medium-format files (16 bits per photosite).
inline constexpr unsigned kMaxRawMemoryMb = 1024;

inline void applyDevelopParams(LibRaw& lr) noexcept
{
    libraw_output_params_t& p = lr.imgdata.params;
    p.use_camera_wb = 1;
    p.use_camera_matrix = 1;
    p.output_color = 1; // sRGB
    p.output_bps = 16;
    p.gamm[0] = 1.0 / 2.4;
    p.gamm[1] = 12.92;
    p.user_qual = 3; // AHD
    p.half_size = 0;
    p.use_fuji_rotate = 1;
    p.user_flip = -1; // orientation from the file
    lr.imgdata.rawparams.max_raw_memory_mb = kMaxRawMemoryMb;
}

} // namespace wickit::raw

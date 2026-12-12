// libheif loading shared by the img_heif backends (HEIF family, BPG).
#pragma once

#include <windows.h>

struct heif_decoder_plugin;

namespace wickit::heif
{

// Loads heif.dll next to the module, initializes libheif once per process and loads the decoder
// plugins found next to the module (heif-dav1d.dll, heif-ffmpegdec.dll) by full path.
HRESULT initLibrary() noexcept;

// Decoder plugin used for raw HEVC bitstreams (BPG): the loaded decoder plugin with the highest
// priority for HEVC that offers the push/flush/decode-next interface (plugin API 5 or later).
// nullptr when none is installed (release preset: no software HEVC plugin, CLAUDE.md §3.3).
// Valid after a successful initLibrary(); never unloaded.
const heif_decoder_plugin* hevcDecoderPlugin() noexcept;

} // namespace wickit::heif

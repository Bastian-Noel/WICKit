// Messages between img_vector.dll and vector_worker.exe (anonymous pipes, CLAUDE.md §3.2, §9).
//
// The DLL writes one request on the worker's standard input:
//     RequestHeader, the Ghostscript executable path (UTF-16, exeChars characters, no NUL),
//     then inputBytes bytes of PostScript (the EPS section only, without a DOS EPS header).
// The worker answers on its standard output:
//     ResponseHeader, then, if SUCCEEDED(status), width * height * 4 bytes of straight-alpha BGRA,
//     top-down, rows of width * 4 bytes.
// Every field is checked by the reader against the limits below; the DLL also checks that the
// answer has the size it asked for.
#pragma once

#include <cstdint>

namespace wickit::vector::worker
{

inline constexpr uint32_t kRequestMagic = 0x3151564F;  // "OVQ1"
inline constexpr uint32_t kResponseMagic = 0x3152564F; // "OVR1"
inline constexpr uint32_t kMaxSide = 4096;
inline constexpr uint64_t kMaxInputBytes = 256ull * 1024 * 1024;
inline constexpr uint32_t kMaxExeChars = 32767;

#pragma pack(push, 1)
struct RequestHeader
{
    uint32_t magic = kRequestMagic;
    uint32_t width = 0;  // output pixels
    uint32_t height = 0;
    uint32_t exeChars = 0;
    double llx = 0, lly = 0, urx = 0, ury = 0; // bounding box of the drawing, in points
    uint64_t inputBytes = 0;
};

struct ResponseHeader
{
    uint32_t magic = kResponseMagic;
    int32_t status = 0; // HRESULT
    uint32_t width = 0;
    uint32_t height = 0;
};
#pragma pack(pop)

static_assert(sizeof(RequestHeader) == 56);
static_assert(sizeof(ResponseHeader) == 16);

} // namespace wickit::vector::worker

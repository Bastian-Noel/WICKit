#!/usr/bin/env python3
"""End-to-end test of the TGA, PCX and XPM decoders of img_legacy.dll, loaded unregistered.

Each case is written here by an independent encoder from a list of RGBA pixels; wickitprobe
decodes it through the DLL (inproc mode, CLSID from formats.toml) and writes a PNG that must
match the pixels exactly. Corrupt files must fail cleanly. Files also seed the fuzz corpora
(<work>/fuzz_<format>).

Usage: python -I test_legacy_formats.py <wickitprobe.exe> <img_legacy.dll> <formats.toml> <work dir>
"""

from __future__ import annotations

import struct
import subprocess
import sys
import tomllib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pngread import read_png  # noqa: E402

# A 3x2 test picture (rows top to bottom), RGBA.
PIC = [
    [(255, 0, 0, 255), (0, 255, 0, 128), (0, 0, 255, 0)],
    [(10, 20, 30, 255), (200, 210, 220, 64), (255, 255, 255, 255)],
]
OPAQUE = [[(r, g, b, 255) for (r, g, b, _a) in row] for row in PIC]


def expand5(c: int) -> int:
    return (c << 3) | (c >> 2)


def to555(r: int, g: int, b: int, a: int) -> int:
    return (a >= 128) << 15 | (r >> 3) << 10 | (g >> 3) << 5 | (b >> 3)


def from555(v: int, alpha: bool) -> tuple[int, int, int, int]:
    return (expand5((v >> 10) & 31), expand5((v >> 5) & 31), expand5(v & 31), (255 if v & 0x8000 else 0) if alpha else 255)


# ---------------------------------------------------------------------------------------- TGA


def tga_header(image_type, width, height, bits, descriptor, *, id_len=0, cmap=None):
    cmap_type, first, length, entry_bits = (1, *cmap) if cmap else (0, 0, 0, 0)
    return struct.pack("<BBBHHBHHHHBB", id_len, cmap_type, image_type, first, length, entry_bits,
                       0, 0, width, height, bits, descriptor)


def tga_rle(pixels: list[bytes]) -> bytes:
    """RLE over the whole raster (packets may cross scanlines). Mixes repeat and raw packets."""
    out = bytearray()
    i = 0
    while i < len(pixels):
        run = 1
        while i + run < len(pixels) and run < 128 and pixels[i + run] == pixels[i]:
            run += 1
        if run > 1:
            out += bytes((0x80 | (run - 1),)) + pixels[i]
            i += run
        else:
            j = i
            while j < len(pixels) and j - i < 128 and (j + 1 >= len(pixels) or pixels[j + 1] != pixels[j]):
                j += 1
            j = max(j, i + 1)
            out += bytes((j - i - 1,)) + b"".join(pixels[i:j])
            i = j
    return bytes(out)


def tga_footer(ext_offset: int) -> bytes:
    return struct.pack("<II", ext_offset, 0) + b"TRUEVISION-XFILE.\0"


def tga_extension(attribute: int) -> bytes:
    ext = bytearray(495)
    ext[0:2] = struct.pack("<H", 495)
    ext[494] = attribute
    return bytes(ext)


def tga_cases():
    cases = []
    w, h = 3, 2

    def bgr(p):
        return bytes((p[2], p[1], p[0]))

    def bgra(p):
        return bytes((p[2], p[1], p[0], p[3]))

    # 24 bits, bottom-up (default origin), with an image ID field.
    raster = b"".join(bgr(p) for row in reversed(OPAQUE) for p in row)
    cases.append(("rgb24_bottomup.tga", tga_header(2, w, h, 24, 0x00, id_len=5) + b"hello" + raster, OPAQUE))

    # 32 bits, 8 alpha bits, top-down.
    raster = b"".join(bgra(p) for row in PIC for p in row)
    cases.append(("rgba32_topdown.tga", tga_header(2, w, h, 32, 0x28) + raster, PIC))

    # 32 bits without alpha bits: alpha ignored.
    cases.append(("rgb32_noalpha.tga", tga_header(2, w, h, 32, 0x20) + raster, OPAQUE))

    # Right-to-left, top-down.
    raster_rtl = b"".join(bgr(p) for row in OPAQUE for p in reversed(row))
    cases.append(("rgb24_rtl.tga", tga_header(2, w, h, 24, 0x30) + raster_rtl, OPAQUE))

    # 16 bits with 1 alpha bit, and 15 bits.
    values = [[to555(*p) for p in row] for row in PIC]
    exp16 = [[from555(v, True) for v in row] for row in values]
    exp15 = [[from555(v, False) for v in row] for row in values]
    raster = b"".join(struct.pack("<H", v) for row in values for v in row)
    cases.append(("argb1555.tga", tga_header(2, w, h, 16, 0x21) + raster, exp16))
    cases.append(("rgb555.tga", tga_header(2, w, h, 15, 0x20) + raster, exp15))

    # Grayscale 8 bits, and gray + alpha (16 bits, 8 alpha bits).
    grays = [[0, 128, 255], [1, 77, 200]]
    alphas = [[255, 0, 10], [128, 255, 1]]
    raster = b"".join(bytes((g,)) for row in grays for g in row)
    exp = [[(g, g, g, 255) for g in row] for row in grays]
    cases.append(("gray8.tga", tga_header(3, w, h, 8, 0x20) + raster, exp))
    raster = b"".join(bytes((g, a)) for gr, ar in zip(grays, alphas) for g, a in zip(gr, ar))
    exp = [[(g, g, g, a) for g, a in zip(gr, ar)] for gr, ar in zip(grays, alphas)]
    cases.append(("graya16.tga", tga_header(3, w, h, 16, 0x28) + raster, exp))

    # Color-mapped, 24-bit entries, uncompressed and RLE.
    palette = [(255, 0, 0), (0, 0, 0), (12, 34, 56), (255, 255, 255)]
    indices = [[0, 2, 2], [2, 2, 3]]
    pal = b"".join(bytes((b, g, r)) for (r, g, b) in palette)
    exp = [[(*palette[i], 255) for i in row] for row in indices]
    raster = b"".join(bytes((i,)) for row in indices for i in row)
    cases.append(("mapped8.tga", tga_header(1, w, h, 8, 0x20, cmap=(0, 4, 24)) + pal + raster, exp))
    rle = tga_rle([bytes((i,)) for row in indices for i in row])
    cases.append(("mapped8_rle.tga", tga_header(9, w, h, 8, 0x20, cmap=(0, 4, 24)) + pal + rle, exp))

    # RLE true color, runs crossing the scanline boundary (5x3 picture).
    big = [[(9, 9, 9, 255)] * 4 + [(1, 2, 3, 255)], [(1, 2, 3, 255)] * 2 + [(7, 8, 9, 255)] * 3,
           [(7, 8, 9, 255), (4, 5, 6, 255), (40, 50, 60, 255), (7, 8, 9, 255), (7, 8, 9, 255)]]
    rle = tga_rle([bgr(p) for row in big for p in row])
    cases.append(("rgb24_rle.tga", tga_header(10, 5, 3, 24, 0x20) + rle, big))

    # TGA 2.0 extension area: "retain" alpha means undefined data -> opaque.
    raster = b"".join(bgra(p) for row in PIC for p in row)
    body = tga_header(2, w, h, 32, 0x28) + raster
    cases.append(("ext_retain.tga", body + tga_extension(2) + tga_footer(len(body)), OPAQUE))

    # Premultiplied alpha is converted to straight alpha.
    pm = [[(100, 50, 0, 128), (0, 0, 0, 0)], [(255, 255, 255, 255), (64, 32, 16, 64)]]
    raster = b"".join(bgra(p) for row in pm for p in row)
    body = tga_header(2, 2, 2, 32, 0x28) + raster

    def unpm(c, a):
        return c if a in (0, 255) else min(255, (c * 255 + a // 2) // a)

    exp = [[(unpm(r, a), unpm(g, a), unpm(b, a), a) for (r, g, b, a) in row] for row in pm]
    cases.append(("ext_premultiplied.tga", body + tga_extension(4) + tga_footer(len(body)), exp))
    return cases


def tga_bad_cases():
    ok = tga_header(2, 3, 2, 24, 0x20) + bytes(18)
    return [
        ("bad_type.tga", tga_header(5, 3, 2, 24, 0x20) + bytes(18), False),
        ("zero_width.tga", tga_header(2, 0, 2, 24, 0x20) + bytes(18), False),
        ("bad_depth.tga", tga_header(2, 3, 2, 12, 0x20) + bytes(18), False),
        ("truncated.tga", ok[:-5], False),
        ("huge.tga", tga_header(2, 65535, 65535, 32, 0x20) + bytes(64), False),
        ("mapped_no_map.tga", tga_header(1, 3, 2, 8, 0x20) + bytes(6), False),
        # Windows cursor header (00 00 02 00 count...): matches a TGA pattern, must be refused.
        ("cursor_like.tga", bytes((0, 0, 2, 0, 1, 0)) + bytes((32, 32, 0, 0, 1, 0, 1, 0)) + (300).to_bytes(4, "little")
         + (22).to_bytes(4, "little") + bytes(300), False),
        # Valid header, index beyond the color map: fails at CopyPixels.
        ("bad_index.tga", tga_header(1, 2, 1, 8, 0x20, cmap=(0, 2, 24)) + bytes(6) + bytes((0, 9)), True),
        # Valid header, RLE stream ends early: fails at CopyPixels.
        ("rle_short.tga", tga_header(10, 3, 2, 24, 0x20) + bytes((0x81, 1, 2, 3)), True),
        ("empty.tga", b"", False),
    ]


# ---------------------------------------------------------------------------------------- PCX


def pcx_header(bits, planes, width, height, bpl, *, version=5, encoding=1, palette16=b"", dpi=(0, 0)):
    h = bytearray(128)
    struct.pack_into("<BBBBHHHHHH", h, 0, 0x0A, version, encoding, bits, 0, 0, width - 1, height - 1, *dpi)
    h[16:16 + len(palette16)] = palette16
    struct.pack_into("<BHH", h, 65, planes, bpl, 1)
    return bytes(h)


def pcx_rle(data: bytes) -> bytes:
    out = bytearray()
    i = 0
    while i < len(data):
        run = 1
        while i + run < len(data) and run < 63 and data[i + run] == data[i]:
            run += 1
        if run > 1 or data[i] >= 0xC0:
            out += bytes((0xC0 | run, data[i]))
        else:
            out.append(data[i])
        i += run
    return bytes(out)


def pack_bits(values, bits, bpl):
    out = bytearray(bpl)
    per = 8 // bits
    for x, v in enumerate(values):
        out[x // per] |= v << ((per - 1 - x % per) * bits)
    return bytes(out)


def pcx_cases():
    cases = []
    # 8 bits with VGA palette, odd width (padding byte), index >= 0xC0 and runs.
    palette = [(i, 255 - i, (i * 7) & 255) for i in range(256)]
    indices = [[0xC5, 0xC5, 3], [3, 3, 0xFF]]
    raw = b"".join(bytes(row) + b"\0" for row in indices)
    vga = b"\x0c" + b"".join(bytes(c) for c in palette)
    exp = [[(*palette[i], 255) for i in row] for row in indices]
    cases.append(("pal8.pcx", pcx_header(8, 1, 3, 2, 4, dpi=(300, 300)) + pcx_rle(raw) + vga, exp))

    # 8 bits, uncompressed, version 3 without VGA palette: grayscale.
    raw = b"".join(bytes(row) + b"\0" for row in indices)
    exp = [[(i, i, i, 255) for i in row] for row in indices]
    cases.append(("gray8_raw.pcx", pcx_header(8, 1, 3, 2, 4, version=3, encoding=0) + raw, exp))

    # 24 bits (3 planes) and 32 bits (4 planes).
    for planes, name, expected in ((3, "rgb24.pcx", OPAQUE), (4, "rgba32.pcx", PIC)):
        raw = bytearray()
        for row in PIC:
            for c in range(planes):
                raw += bytes(p[c] for p in row) + b"\0"
        cases.append((name, pcx_header(8, planes, 3, 2, 4) + pcx_rle(bytes(raw)), expected))

    # 1 bit, 1 plane: black and white.
    bits_rows = [[1, 0, 1, 1, 0, 0, 0, 0, 1], [0, 1, 0, 0, 1, 1, 1, 1, 0]]
    raw = b"".join(pack_bits(row, 1, 2) for row in bits_rows)
    exp = [[(255, 255, 255, 255) if b else (0, 0, 0, 255) for b in row] for row in bits_rows]
    cases.append(("mono.pcx", pcx_header(1, 1, 9, 2, 2) + pcx_rle(raw), exp))

    # 16 colors in 4 bit planes, header palette.
    ega = [((i * 17) & 255, (i * 50) & 255, (255 - i * 16) & 255) for i in range(16)]
    pal16 = b"".join(bytes(c) for c in ega)
    idx = [[0, 5, 10, 15, 1], [2, 4, 8, 3, 12]]
    raw = bytearray()
    for row in idx:
        for p in range(4):
            raw += pack_bits([(v >> p) & 1 for v in row], 1, 2)
    exp = [[(*ega[v], 255) for v in row] for row in idx]
    cases.append(("ega16_planes.pcx", pcx_header(1, 4, 5, 2, 2, palette16=pal16) + pcx_rle(bytes(raw)), exp))

    # 2 bits and 4 bits packed, header palette.
    for bits, name in ((2, "packed2.pcx"), (4, "packed4.pcx")):
        top = (1 << bits) - 1
        idx = [[0, top, 1, top - 1, 1], [top, 0, 0, 1, top]]
        bpl = 4  # wider than needed: padding
        raw = b"".join(pack_bits(row, bits, bpl) for row in idx)
        exp = [[(*ega[v], 255) for v in row] for row in idx]
        cases.append((name, pcx_header(bits, 1, 5, 2, bpl, palette16=pal16) + pcx_rle(raw), exp))

    # Run continuing on the next scanline (encoders such as old Paintbrush do this).
    raw = bytes([7] * 8)
    data = bytes((0xC8, 7))  # one run of 8 bytes for two 4-byte lines
    exp = [[(7, 7, 7, 255)] * 3] * 2
    cases.append(("run_across_lines.pcx", pcx_header(8, 1, 3, 2, 4, version=3) + data, exp))
    return cases


def pcx_bad_cases():
    return [
        ("bad_magic.pcx", b"\x0b" + pcx_header(8, 1, 3, 2, 4)[1:] + bytes(16), False),
        ("bad_planes.pcx", pcx_header(8, 2, 3, 2, 4) + bytes(16), False),
        ("bpl_too_small.pcx", pcx_header(8, 1, 30, 2, 4) + bytes(16), False),
        ("inverted_box.pcx", struct.pack("<BBBBHHHH", 10, 5, 1, 8, 5, 5, 1, 1) + bytes(120) + bytes(16), False),
        ("huge.pcx", pcx_header(8, 1, 65535, 65535, 65535) + bytes(64), False),
        ("truncated_raw.pcx", pcx_header(8, 1, 3, 2, 4, encoding=0) + bytes(5), False),
        # Valid header, RLE data ends before the last line: fails at CopyPixels.
        ("rle_short.pcx", pcx_header(8, 1, 3, 40, 4) + bytes(5) + bytes((0xC1,)), True),
        ("empty.pcx", b"", False),
    ]


# ---------------------------------------------------------------------------------------- XPM


def xpm_cases():
    cases = []
    text = """/* XPM */
static char *test[] = {
/* columns rows colors chars-per-pixel */
"3 2 4 1",
"  c None",
"r c #FF0000",
". s background m white c #00ff00",
"b c blue",
/* pixels */
"r. ",
"bbr"
};
"""
    exp = [[(255, 0, 0, 255), (0, 255, 0, 255), (0, 0, 0, 0)],
           [(0, 0, 255, 255), (0, 0, 255, 255), (255, 0, 0, 255)]]
    cases.append(("basic.xpm", text.encode(), exp))

    text = """/* XPM */
static const char * two[] = {
"2 2 4 2 0 0",
"aa c #F00",
"bb c #000080008000",
"cc g gray20",
"dd m black c gray100",
"aabb",
"ccdd"};
"""
    exp = [[(255, 0, 0, 255), (0, 128, 128, 255)], [(51, 51, 51, 255), (255, 255, 255, 255)]]
    cases.append(("cpp2_hotspot.xpm", text.encode(), exp))
    return cases


def xpm_bad_cases():
    return [
        ("no_magic.xpm", b'static char *x[] = {"1 1 1 1", "a c red", "a"};', False),
        ("zero_size.xpm", b'/* XPM */\n{"0 1 1 1", "a c red", "a"};', False),
        ("cpp_too_big.xpm", b'/* XPM */\n{"1 1 1 9", "aaaaaaaaa c red", "aaaaaaaaa"};', False),
        ("unknown_color.xpm", b'/* XPM */\n{"1 1 1 1", "a c notacolor", "a"};', False),
        ("bad_hex.xpm", b'/* XPM */\n{"1 1 1 1", "a c #12345", "a"};', False),
        ("huge.xpm", b'/* XPM */\n{"100000 100000 1 1", "a c red", "a"};', False),
        # Valid header and colors, unknown key in the pixels: fails at CopyPixels.
        ("bad_pixel_key.xpm", b'/* XPM */\n{"2 1 1 1", "a c red", "az"};', True),
        ("short_row.xpm", b'/* XPM */\n{"4 1 1 1", "a c red", "aa", "aaaa"};', True),
        ("empty.xpm", b"", False),
    ]


# ---------------------------------------------------------------------------------------- run


def main() -> int:
    exe, dll, formats_toml, work = (Path(a) for a in sys.argv[1:5])
    work.mkdir(parents=True, exist_ok=True)
    clsid = {f["id"]: f["clsid"] for f in tomllib.loads(formats_toml.read_text(encoding="utf-8"))["format"] if "clsid" in f}
    failures: list[str] = []

    def expect(cond: bool, message: str) -> None:
        if not cond:
            failures.append(message)
            print(f"FAILED: {message}")

    def probe(fmt: str, path: Path, out: Path | None = None) -> subprocess.CompletedProcess[str]:
        args = [str(exe), str(path), "--dll", str(dll), "--clsid", clsid[fmt]]
        if out:
            args += ["--out", str(out)]
        res = subprocess.run(args, capture_output=True, text=True, encoding="utf-8", timeout=60)
        print(f"$ wickitprobe {path.name} ({fmt}) -> exit {res.returncode}")
        print(res.stdout + res.stderr)
        return res

    suites = [("tga", tga_cases(), tga_bad_cases()), ("pcx", pcx_cases(), pcx_bad_cases()),
              ("xpm", xpm_cases(), xpm_bad_cases())]
    for fmt, good, bad in suites:
        corpus = work / f"fuzz_{fmt}"
        corpus.mkdir(exist_ok=True)
        for name, data, pixels in good:
            src = work / name
            src.write_bytes(data)
            (corpus / name).write_bytes(data)
            out = work / (name + ".png")
            out.unlink(missing_ok=True)
            res = probe(fmt, src, out)
            expect(res.returncode == 0, f"{name}: exit 0")
            expect("capability    : 0x2 all-images" in res.stdout, f"{name}: QueryCapability accepts the file")
            height, width = len(pixels), len(pixels[0])
            expect(f"frame         : #0 {width}x{height}" in res.stdout, f"{name}: size {width}x{height}")
            if out.exists():
                w, h, depth, rows = read_png(out)
                expect(depth == 8, f"{name}: PNG depth {depth}, expected 8")
                expect(rows == pixels, f"{name}: pixels match\n  got      {rows}\n  expected {pixels}")
            else:
                expect(False, f"{name}: PNG written")

        for name, data, raster_only in bad:
            src = work / name
            src.write_bytes(data)
            (corpus / name).write_bytes(data)
            res = probe(fmt, src)
            expect(res.returncode == 2, f"{name}: fails cleanly with exit 2")
            # Only the header is read before CopyPixels (CLAUDE.md §7.1).
            if raster_only:
                expect("decode (CopyPixels) failed" in res.stderr, f"{name}: fails when decoding pixels")
            else:
                expect("capability    : 0x0" in res.stdout, f"{name}: QueryCapability reports 0")

    print(f"{len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

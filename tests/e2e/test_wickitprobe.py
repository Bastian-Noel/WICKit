#!/usr/bin/env python3
"""End-to-end test of wickitprobe (CLAUDE.md §14.1), using Windows' own codecs.

* system mode: a generated BMP is decoded by the decoder Windows chooses, written as
  PNG, and the PNG pixels are compared with the source pixels;
* inproc mode: the BMP decoder is loaded directly from WindowsCodecs.dll by CLSID,
  which exercises the path used later for unregistered WICKit modules;
* error paths: truncated file, unknown format, bad arguments -> clean non-zero exit.

Usage: python -I test_wickitprobe.py <wickitprobe.exe> <work dir>
"""

from __future__ import annotations

import os
import re
import struct
import subprocess
import sys
import zlib
from pathlib import Path

# 3x2 image, rows top to bottom, RGB.
PIXELS = [
    [(255, 0, 0), (0, 255, 0), (0, 0, 255)],
    [(255, 255, 255), (0, 0, 0), (18, 52, 86)],
]


def write_bmp(path: Path) -> None:
    width, height = len(PIXELS[0]), len(PIXELS)
    row_size = (width * 3 + 3) & ~3
    data = bytearray()
    for row in reversed(PIXELS):  # BMP is bottom-up
        line = bytearray()
        for r, g, b in row:
            line += bytes((b, g, r))
        line += b"\0" * (row_size - len(line))
        data += line
    header = struct.pack("<2sIHHI", b"BM", 54 + len(data), 0, 0, 54)
    info = struct.pack("<IiiHHIIiiII", 40, width, height, 1, 24, 0, len(data), 2835, 2835, 0, 0)
    path.write_bytes(header + info + data)


def read_png_rgb(path: Path) -> list[list[tuple[int, int, int]]]:
    """Minimal PNG reader: 8-bit RGB/RGBA/BGRA-as-RGBA, non-interlaced, all filters."""
    raw = path.read_bytes()
    assert raw[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG file"
    pos, idat = 8, b""
    width = height = depth = color = None
    while pos < len(raw):
        length, kind = struct.unpack(">I4s", raw[pos : pos + 8])
        body = raw[pos + 8 : pos + 8 + length]
        if kind == b"IHDR":
            width, height, depth, color, _, _, interlace = struct.unpack(">IIBBBBB", body)
            assert interlace == 0, "interlaced PNG not supported by the test reader"
        elif kind == b"IDAT":
            idat += body
        pos += 12 + length
    assert depth == 8 and color in (2, 6), f"unexpected PNG format depth={depth} color={color}"
    bpp = 3 if color == 2 else 4
    stride = width * bpp
    data = zlib.decompress(idat)
    rows, prev = [], bytearray(stride)
    for y in range(height):
        ftype = data[y * (stride + 1)]
        line = bytearray(data[y * (stride + 1) + 1 : (y + 1) * (stride + 1)])
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if ftype == 1:
                line[x] = (line[x] + a) & 0xFF
            elif ftype == 2:
                line[x] = (line[x] + b) & 0xFF
            elif ftype == 3:
                line[x] = (line[x] + (a + b) // 2) & 0xFF
            elif ftype == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pred = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
                line[x] = (line[x] + pred) & 0xFF
        rows.append([tuple(line[i * bpp : i * bpp + 3]) for i in range(width)])
        prev = line
    return rows


def run(exe: Path, *args: str) -> subprocess.CompletedProcess[str]:
    result = subprocess.run([str(exe), *args], capture_output=True, text=True, encoding="utf-8", timeout=60)
    print(f"$ wickitprobe {' '.join(args)}  -> exit {result.returncode}")
    print(result.stdout + result.stderr)
    return result


def main() -> int:
    exe, work = Path(sys.argv[1]), Path(sys.argv[2])
    work.mkdir(parents=True, exist_ok=True)
    failures: list[str] = []

    def expect(cond: bool, message: str) -> None:
        if not cond:
            failures.append(message)
            print(f"FAILED: {message}")

    bmp = work / "sample.bmp"
    write_bmp(bmp)

    # --- list decoders, find the BMP decoder CLSID --------------------------------------
    listing = run(exe, "--list-decoders")
    expect(listing.returncode == 0, "--list-decoders exits 0")
    bmp_clsid = None
    for line in listing.stdout.splitlines():
        m = re.match(r"(\{[0-9A-F-]{36}\})\s+(.*)\[(.*)\]", line)
        if m and ".bmp" in m.group(3).lower().split(","):
            bmp_clsid = m.group(1)
    expect(bmp_clsid is not None, "a decoder claiming .bmp is listed")

    # --- system mode -----------------------------------------------------------------------
    out_system = work / "system.png"
    out_system.unlink(missing_ok=True)
    res = run(exe, str(bmp), "--out", str(out_system))
    expect(res.returncode == 0, "system mode exits 0")
    expect("frame         : #0 3x2" in res.stdout, "system mode reports 3x2")
    expect(bmp_clsid is not None and f"decoder clsid : {bmp_clsid}" in res.stdout, "system mode picks the BMP decoder")
    if out_system.exists():
        expect(read_png_rgb(out_system) == PIXELS, "system mode PNG pixels match the source")
    else:
        expect(False, "system mode writes the PNG")

    # --- inproc mode -------------------------------------------------------------------------
    if bmp_clsid:
        dll = Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32" / "WindowsCodecs.dll"
        out_inproc = work / "inproc.png"
        out_inproc.unlink(missing_ok=True)
        res = run(exe, str(bmp), "--dll", str(dll), "--clsid", bmp_clsid, "--out", str(out_inproc))
        expect(res.returncode == 0, "inproc mode exits 0")
        expect("mode          : inproc" in res.stdout, "inproc mode is reported")
        expect("capability    :" in res.stdout, "inproc mode queries capability")
        if out_inproc.exists():
            expect(read_png_rgb(out_inproc) == PIXELS, "inproc mode PNG pixels match the source")
        else:
            expect(False, "inproc mode writes the PNG")

        res = run(exe, str(bmp), "--dll", str(work / "missing.dll"), "--clsid", bmp_clsid)
        expect(res.returncode == 2 and "LoadLibraryExW failed" in res.stderr, "missing DLL is reported")

    # --- error paths -------------------------------------------------------------------------
    truncated = work / "truncated.bmp"
    truncated.write_bytes(bmp.read_bytes()[:40])
    res = run(exe, str(truncated))
    expect(res.returncode == 2, "truncated BMP fails cleanly with exit 2")

    unknown = work / "unknown.xyz"
    unknown.write_bytes(b"this is not an image" * 10)
    res = run(exe, str(unknown))
    expect(res.returncode == 2 and "CreateDecoderFromStream failed" in res.stderr, "unknown format fails cleanly")

    res = run(exe, str(bmp), "--frame", "5")
    expect(res.returncode == 1, "out-of-range frame is a usage error")

    res = run(exe, str(bmp), "--dll", "x.dll")
    expect(res.returncode == 1, "--dll without --clsid is a usage error")

    res = run(exe, str(bmp), "--clsid", "not-a-guid", "--dll", "x.dll")
    expect(res.returncode == 1, "invalid CLSID is a usage error")

    print(f"{len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

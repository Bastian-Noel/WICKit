"""Minimal PNG reader for tests: non-interlaced, gray/RGB/gray+alpha/RGBA, 8 or 16 bits, and palette
(1, 2, 4 or 8 bits, tRNS applied; returned as 8-bit RGBA).

Returns (width, height, depth, rows) where rows[y][x] is an (r, g, b, a) tuple at the
file's bit depth (a = max value when the file has no alpha).
"""

from __future__ import annotations

import struct
import zlib
from pathlib import Path

CHANNELS = {0: 1, 2: 3, 4: 2, 6: 4}


def _unfilter(data: bytes, height: int, stride: int, bpp: int) -> list[bytearray]:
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
            elif ftype != 0:
                raise ValueError(f"bad PNG filter {ftype}")
        rows.append(line)
        prev = line
    return rows


def read_png(path: Path) -> tuple[int, int, int, list[list[tuple[int, int, int, int]]]]:
    raw = path.read_bytes()
    if raw[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG file")
    pos, idat = 8, b""
    width = height = depth = color = None
    palette, trns = b"", b""
    while pos < len(raw):
        length, kind = struct.unpack(">I4s", raw[pos : pos + 8])
        body = raw[pos + 8 : pos + 8 + length]
        if kind == b"IHDR":
            width, height, depth, color, _, _, interlace = struct.unpack(">IIBBBBB", body)
            if interlace:
                raise ValueError("interlaced PNG not supported")
        elif kind == b"IDAT":
            idat += body
        elif kind == b"PLTE":
            palette = body
        elif kind == b"tRNS":
            trns = body
        pos += 12 + length
    if color == 3:
        return _read_palette(width, height, depth, zlib.decompress(idat), palette, trns)
    if depth not in (8, 16) or color not in CHANNELS:
        raise ValueError(f"unsupported PNG depth={depth} color={color}")
    channels = CHANNELS[color]
    bytes_per_sample = depth // 8
    bpp = channels * bytes_per_sample
    lines = _unfilter(zlib.decompress(idat), height, width * bpp, bpp)
    maxv = (1 << depth) - 1
    rows = []
    for line in lines:
        if depth == 8:
            samples = list(line)
        else:
            samples = [line[i] << 8 | line[i + 1] for i in range(0, len(line), 2)]
        row = []
        for x in range(width):
            s = samples[x * channels : (x + 1) * channels]
            if channels == 1:
                row.append((s[0], s[0], s[0], maxv))
            elif channels == 2:
                row.append((s[0], s[0], s[0], s[1]))
            elif channels == 3:
                row.append((s[0], s[1], s[2], maxv))
            else:
                row.append(tuple(s))
        rows.append(row)
    return width, height, depth, rows


def _read_palette(width, height, depth, data, palette, trns):
    if depth not in (1, 2, 4, 8) or not palette or len(palette) % 3:
        raise ValueError(f"unsupported palette PNG depth={depth}")
    stride = (width * depth + 7) // 8
    lines = _unfilter(data, height, stride, 1)
    per_byte = 8 // depth
    mask = (1 << depth) - 1
    rows = []
    for line in lines:
        row = []
        for x in range(width):
            byte = line[x // per_byte]
            index = (byte >> ((per_byte - 1 - x % per_byte) * depth)) & mask
            if 3 * index + 2 >= len(palette):
                raise ValueError(f"palette index {index} out of range")
            alpha = trns[index] if index < len(trns) else 255
            row.append((palette[3 * index], palette[3 * index + 1], palette[3 * index + 2], alpha))
        rows.append(row)
    return width, height, 8, rows

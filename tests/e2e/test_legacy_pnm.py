#!/usr/bin/env python3
"""End-to-end test of the PNM decoders of img_legacy.dll, loaded unregistered by wickitprobe.

For every PNM variant, a file is generated with known samples; wickitprobe decodes it through
the DLL (inproc mode, decoder CLSID read from formats.toml) and writes a PNG whose pixels are
compared with the expected values (linear scaling to 8 or 16 bits, as the Netpbm specs define).
Corrupt files must fail cleanly. Generated files also seed the fuzz corpus.

Usage: python -I test_legacy_pnm.py <wickitprobe.exe> <img_legacy.dll> <formats.toml> <work dir>
"""

from __future__ import annotations

import subprocess
import sys
import tomllib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pngread import read_png  # noqa: E402


def scale(v: int, maxval: int, bits: int) -> int:
    top = (1 << bits) - 1
    return (v * top + maxval // 2) // maxval


def expected_rows(pixels, maxval):
    """pixels: rows of tuples with 1 (gray), 2 (gray+alpha), 3 (rgb) or 4 (rgba) samples."""
    bits = 16 if maxval > 255 else 8
    rows = []
    for row in pixels:
        out = []
        for p in row:
            if len(p) == 1:
                r = g = b = p[0]
                a = maxval
            elif len(p) == 2:
                r = g = b = p[0]
                a = p[1]
            elif len(p) == 3:
                r, g, b = p
                a = maxval
            else:
                r, g, b, a = p
            out.append(tuple(scale(v, maxval, bits) for v in (r, g, b, a)))
        rows.append(out)
    return bits, rows


def raw_samples(pixels, maxval) -> bytes:
    out = bytearray()
    for row in pixels:
        for p in row:
            for v in p:
                out += v.to_bytes(2, "big") if maxval > 255 else bytes((v,))
    return bytes(out)


def make_cases():
    cases = []

    # P1: 1 = black. Second row written without separators, with a comment in the header.
    bits = [[1, 0, 1, 1], [0, 0, 1, 0]]
    data = b"P1\n# a comment\n4 2\n1 0 1 1\n0010\n"
    gray = [[(0 if b else 1,) for b in row] for row in bits]
    cases.append(("pbm", "p1.pbm", data, gray, 1))

    # P4: width 10 (not a multiple of 8), rows padded to whole bytes.
    bits = [[1, 0, 0, 0, 0, 0, 0, 1, 1, 0], [0, 1, 0, 1, 0, 1, 0, 1, 0, 1]]
    packed = bytearray()
    for row in bits:
        for start in range(0, 10, 8):
            byte = 0
            for i, bit in enumerate(row[start : start + 8]):
                byte |= bit << (7 - i)
            packed.append(byte)
    gray = [[(0 if b else 1,) for b in row] for row in bits]
    cases.append(("pbm", "p4.pbm", b"P4 10 2\n" + bytes(packed), gray, 1))

    # P2: maxval 15, ASCII.
    px = [[(0,), (5,), (15,)], [(7,), (8,), (1,)]]
    cases.append(("pgm", "p2.pgm", b"P2\n3 2\n15\n0 5 15\n7 8 1\n", px, 15))

    # P5: 8 and 16 bits.
    px = [[(0,), (128,), (255,)], [(1,), (2,), (3,)]]
    cases.append(("pgm", "p5_8.pgm", b"P5\n3 2\n255\n" + raw_samples(px, 255), px, 255))
    px = [[(0,), (500,), (1000,)], [(999,), (1,), (250,)]]
    cases.append(("pgm", "p5_16.pgm", b"P5 3 2 1000\n" + raw_samples(px, 1000), px, 1000))

    # P3 and P6.
    px = [[(255, 0, 0), (0, 255, 0)], [(0, 0, 255), (18, 52, 86)]]
    cases.append(("ppm", "p3.ppm", b"P3 2 2 255\n255 0 0  0 255 0\n0 0 255 18 52 86\n", px, 255))
    cases.append(("ppm", "p6_8.ppm", b"P6\n2 2\n255\n" + raw_samples(px, 255), px, 255))
    px16 = [[(65535, 0, 1), (256, 4660, 65534)], [(0, 0, 0), (40000, 30000, 20000)]]
    cases.append(("ppm", "p6_16.ppm", b"P6\n2 2\n65535\n" + raw_samples(px16, 65535), px16, 65535))

    # P7 (PAM) with alpha.
    px = [[(255, 0, 0, 255), (0, 255, 0, 128)], [(0, 0, 255, 0), (10, 20, 30, 40)]]
    header = b"P7\nWIDTH 2\nHEIGHT 2\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n"
    cases.append(("pam", "rgba.pam", header + raw_samples(px, 255), px, 255))
    px = [[(0, 65535), (30000, 1)], [(65535, 0), (12345, 54321)]]
    header = b"P7\n# comment\nWIDTH 2\nHEIGHT 2\nDEPTH 2\nMAXVAL 65535\nTUPLTYPE GRAYSCALE_ALPHA\nENDHDR\n"
    cases.append(("pam", "graya16.pam", header + raw_samples(px, 65535), px, 65535))
    return cases


BAD_CASES = [
    ("ppm", "truncated.ppm", b"P6\n4 4\n255\n" + b"\x01" * 20),
    ("pgm", "huge.pgm", b"P5\n100000 100000\n255\n" + b"\0" * 64),
    ("pgm", "overflow.pgm", b"P5\n99999999999 1\n255\n" + b"\0" * 64),
    ("pgm", "maxval0.pgm", b"P5\n1 1\n0\n\0"),
    ("pgm", "maxval_big.pgm", b"P5\n1 1\n65536\n\0\0"),
    ("pam", "no_endhdr.pam", b"P7\nWIDTH 1\nHEIGHT 1\nDEPTH 1\nMAXVAL 255\n\0"),
    ("pam", "depth5.pam", b"P7\nWIDTH 1\nHEIGHT 1\nDEPTH 5\nMAXVAL 255\nENDHDR\n\0\0\0\0\0"),
    ("pbm", "bad_digit.pbm", b"P1\n2 1\n1 2\n"),
    ("pbm", "not_pnm.pbm", b"GIF89a this is not a netpbm file"),
    ("pbm", "empty.pbm", b""),
]

RASTER_ONLY_ERRORS = {"bad_digit.pbm"}


def main() -> int:
    exe, dll, formats_toml, work = (Path(a) for a in sys.argv[1:5])
    work.mkdir(parents=True, exist_ok=True)
    corpus = work / "fuzz_corpus"
    corpus.mkdir(exist_ok=True)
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

    for fmt, name, data, pixels, maxval in make_cases():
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
            bits, expected = expected_rows(pixels, maxval)
            w, h, depth, rows = read_png(out)
            expect(depth == bits, f"{name}: PNG depth {depth}, expected {bits}")
            expect(rows == expected, f"{name}: pixels match\n  got      {rows}\n  expected {expected}")
        else:
            expect(False, f"{name}: PNG written")

    for fmt, name, data in BAD_CASES:
        src = work / name
        src.write_bytes(data)
        (corpus / name).write_bytes(data)
        res = probe(fmt, src)
        expect(res.returncode == 2, f"{name}: fails cleanly with exit 2")
        # Only the header is read before CopyPixels (CLAUDE.md §7.1): a file whose header is
        # valid but whose raster is corrupt is accepted by QueryCapability and fails later.
        if name in RASTER_ONLY_ERRORS:
            expect("decode (CopyPixels) failed" in res.stderr, f"{name}: fails when decoding pixels")
        else:
            expect("capability    : 0x0" in res.stdout, f"{name}: QueryCapability reports 0")

    print(f"{len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

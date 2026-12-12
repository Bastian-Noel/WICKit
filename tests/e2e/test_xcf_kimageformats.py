#!/usr/bin/env python3
"""Compares the XCF decoder of img_layers.dll with the expected images of the KImageFormats autotests.

The KImageFormats test files (autotests/read/xcf, LGPL-2.1-or-later) are read from the reference clone
(<work folder>/donnees/reference, WICKIT_KIMAGEFORMATS_DIR; never built, never bundled). Without
the clone the test is skipped (exit 77).

For each <name>.xcf with a <name>.png, wickitprobe decodes the file through the DLL (inproc mode) and writes
a PNG; both images are compared at 8 bits:
- KImageFormats writes the raw values of the image, without color conversion: for linear images (half /
  float precisions, decoded here to linear scRGB that WIC writes as sRGB) our pixels are converted back to
  linear before the comparison;
- fully transparent pixels are compared on alpha only.
KImageFormats composites the layers with QPainter on 8-bit perceptual values while GIMP 2.10 (and this
decoder) composites "Normal" layers of XCF 12+ files in linear light: semi-transparent overlaps differ.
LIMITS gives, per file, the share of pixels allowed beyond the tolerance (docs/notes/xcf.md explains each).

Usage: python -I test_xcf_kimageformats.py <wickitprobe.exe> <img_layers.dll> <formats.toml> <xcf dir> <work dir>
"""

from __future__ import annotations

import struct
import subprocess
import sys
import tomllib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pngread import read_png  # noqa: E402

TOLERANCE = 3  # 8-bit levels

# Share of pixels (percent) allowed beyond TOLERANCE, default DEFAULT_LIMIT.
DEFAULT_LIMIT = 0.5
# fruktpilot (8/16/32-bit integer, perceptual): a 60 % "yellow" layer and a Darken only layer over the
# picture. KImageFormats composites them on 8-bit perceptual values, GIMP 2.10 in linear light: its own
# expected images of the gamma and linear versions of this image differ on 4.4 % of the pixels (up to 74
# levels), while ours are identical for both precisions and match its linear references
# (fruktpilot16fplin_icc, fruktpilot32fplin_icc) within the tolerance (docs/notes/xcf.md).
LIMITS: dict[str, float] = {
    "fruktpilot.xcf": 5.0,
    "fruktpilot_icc.xcf": 5.0,
    "fruktpilot16_icc.xcf": 5.0,
    "fruktpilot32_icc.xcf": 5.0,
}


def precision(path: Path) -> int:
    head = path.read_bytes()[:30]
    if head[9:13] == b"file" or int(head[10:13]) < 4:
        return 150
    return struct.unpack(">I", head[26:30])[0]


def srgb_to_linear(v: float) -> float:
    return v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4


def main() -> int:
    exe, dll, formats_toml, xcf_dir, work = (Path(a) for a in sys.argv[1:6])
    if not xcf_dir.is_dir():
        print(f"SKIPPED: no KImageFormats test files in {xcf_dir}")
        return 77
    work.mkdir(parents=True, exist_ok=True)
    clsid = next(f["clsid"] for f in tomllib.loads(formats_toml.read_text(encoding="utf-8"))["format"]
                 if f["id"] == "xcf")

    failures: list[str] = []
    files = sorted(p for p in xcf_dir.glob("*.xcf") if p.with_suffix(".png").exists())
    for src in files:
        out = work / (src.stem + ".png")
        out.unlink(missing_ok=True)
        res = subprocess.run([str(exe), str(src), "--dll", str(dll), "--clsid", clsid, "--out", str(out)],
                             capture_output=True, text=True, encoding="utf-8", timeout=300)
        if res.returncode != 0 or not out.exists():
            print(res.stdout + res.stderr)
            failures.append(f"{src.name}: wickitprobe exit {res.returncode}")
            print(f"FAILED: {failures[-1]}")
            continue
        w, h, depth, got = read_png(out)
        ew, eh, edepth, expected = read_png(src.with_suffix(".png"))
        if (w, h) != (ew, eh):
            failures.append(f"{src.name}: size {w}x{h}, expected {ew}x{eh}")
            print(f"FAILED: {failures[-1]}")
            continue
        linear = precision(src) % 100 == 0 and precision(src) >= 500
        gmax, emax = (1 << depth) - 1, (1 << edepth) - 1

        def ours(v: int) -> float:
            x = v / gmax
            return srgb_to_linear(x) if linear else x

        beyond = 0
        worst = 0
        total = 0.0
        for gr, er in zip(got, expected):
            for gp, ep in zip(gr, er):
                ga = round(gp[3] / gmax * 255)
                ea = round(ep[3] / emax * 255)
                channels = [abs(ga - ea)]
                if ga or ea:
                    channels += [abs(round(ours(gp[c]) * 255) - round(ep[c] / emax * 255)) for c in range(3)]
                d = max(channels)
                worst = max(worst, d)
                total += d
                beyond += d > TOLERANCE
        share = 100.0 * beyond / (w * h)
        limit = LIMITS.get(src.name, DEFAULT_LIMIT)
        print(f"{src.name}: {w}x{h} precision {precision(src)}, {share:.3f}% pixels beyond {TOLERANCE} "
              f"(limit {limit}%), max diff {worst}, mean {total / (w * h):.3f}")
        if share > limit:
            failures.append(f"{src.name}: {share:.3f}% pixels differ by more than {TOLERANCE} (limit {limit}%)")
            print(f"FAILED: {failures[-1]}")

    print(f"{len(files)} KImageFormats files, {len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

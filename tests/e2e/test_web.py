#!/usr/bin/env python3
"""End-to-end test of a decoder DLL loaded unregistered: img_web (WebP, JPEG XL, FLIF), img_heif (AVIF, HEIC, BPG).

make_web_samples (libwebp / libjxl encoders) writes the test files and manifest.json with the
expected pixels. For each file wickitprobe decodes every frame through the DLL (inproc mode) and
writes a PNG that must match:
  - exactly for lossless files (within "tolerance" when the manifest gives one);
  - for lossy files ("frames" empty): within "source_tolerance" of the encoded pixels, and within
    "tolerance" of the decoder Windows itself uses when it has one that works.
When Windows has its own decoder for the format (WebP, JPEG XL on Windows 11), every file is also
compared with it, which checks the generator as well. Corrupt and truncated files must fail cleanly.
Tiled images ("tiled": true: HEIC / AVIF grids) are also decoded reduced through IWICBitmapSourceTransform
(wickitprobe --size): the size must be the one asked and the pixels close to the source averaged by blocks.
The container thumbnail size is checked when the manifest gives one ("thumbnail": "WxH").
Files also seed the fuzz corpora (<work>/fuzz_<format>).

Usage: python -I test_web.py <wickitprobe.exe> <module.dll> <formats.toml> <sample generator.exe> <work dir>
"""

from __future__ import annotations

import json
import os
import re
import subprocess
import sys
import tomllib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pngread import read_png  # noqa: E402

ICC = Path(os.environ.get("SystemRoot", r"C:\Windows")) / r"System32\spool\drivers\color\sRGB Color Space Profile.icm"

failures: list[str] = []


def expect(cond: bool, message: str) -> None:
    if not cond:
        failures.append(message)
        print(f"FAILED: {message}")


def to8(rows, depth):
    if depth == 8:
        return rows
    return [[tuple(v >> 8 for v in px) for px in row] for row in rows]


def max_diff(a, b, ignore_transparent_rgb=False):
    """Largest sample difference, or None when the sizes differ."""
    if len(a) != len(b) or any(len(ra) != len(rb) for ra, rb in zip(a, b)):
        return None
    worst = 0
    for ra, rb in zip(a, b):
        for pa, pb in zip(ra, rb):
            channels = range(4)
            if ignore_transparent_rgb and pa[3] == 0 and pb[3] == 0:
                channels = (3,)  # RGB under alpha 0 is not visible: decoders may differ
            worst = max(worst, *(abs(pa[c] - pb[c]) for c in channels))
    return worst


def box_average(rows, factor):
    """Source rows reduced by averaging factor x factor blocks (partial blocks at the edges)."""
    out = []
    for y0 in range(0, len(rows), factor):
        band = rows[y0:y0 + factor]
        line = []
        for x0 in range(0, len(rows[0]), factor):
            block = [px for row in band for px in row[x0:x0 + factor]]
            line.append(tuple(round(sum(px[c] for px in block) / len(block)) for c in range(4)))
        out.append(line)
    return out


def bad_cases(samples: Path, manifest) -> list[tuple[str, str, bytes]]:
    out = []
    for case in manifest["cases"]:
        data = (samples / case["name"]).read_bytes()
        stem, fmt = case["name"].rsplit(".", 1)[0], case["format"]
        out.append((f"{stem}_half.{fmt}", fmt, data[: len(data) // 2]))
        out.append((f"{stem}_head.{fmt}", fmt, data[:16]))
    out.append(("junk.webp", "webp", b"RIFF\x40\x00\x00\x00WEBPVP8 \x30\x00\x00\x00" + bytes(range(200))))
    out.append(("bad_size.webp", "webp", b"RIFF\xff\xff\xff\x7fWEBPVP8L\x05\x00\x00\x00\x2f\xff\xff\xff\xff"))
    out.append(("junk.jxl", "jxl", b"\xff\x0a" + bytes(range(255, 0, -1))))
    out.append(("junk.flif", "flif", b"FLIF" + bytes(range(1, 200))))
    out.append(("huge.flif", "flif", b"FLIF\x34\x31\xff\xff\xff\x7f\xff\xff\xff\x7f" + bytes(64)))
    out.append(("junk_container.jxl", "jxl", bytes.fromhex("0000000C4A584C200D0A870A") + b"\x00" * 64))
    # HEIF family (img_heif): valid ftyp, then no meta box or a broken one.
    out.append(("ftyp_only.avif", "avif", bytes.fromhex("0000001C667479706176696600000000617669666D696631") + b"\x00" * 4))
    out.append(("junk_meta.avif", "avif", bytes.fromhex("0000001C667479706176696600000000617669666D696631")
                + bytes.fromhex("FFFFFFF06D657461") + bytes(range(64))))
    # BPG (img_heif): junk after the magic, absurd size, extension length past the end, and a valid
    # file announced as 14 bits (beyond libavcodec's 12 bits).
    out.append(("junk.bpg", "bpg", bytes.fromhex("425047FB") + bytes(range(255, 0, -3))))
    out.append(("huge.bpg", "bpg", bytes.fromhex("425047FB" "6000" "8FFFFFFF7F" "8FFFFFFF7F" "00") + bytes(64)))
    out.append(("bad_ext.bpg", "bpg", bytes.fromhex("425047FB" "6008" "03" "02" "00" "8FFFFFFF7F") + bytes(32)))
    opaque_bpg = samples / "rgb_opaque.bpg"
    if opaque_bpg.exists():
        data = bytearray(opaque_bpg.read_bytes())
        data[4] = (data[4] & 0xF0) | 6  # bit_depth_minus_8 = 6: 14 bits
        out.append(("depth14.bpg", "bpg", bytes(data)))
    # Keep only the formats this run covers (the script serves img_web and img_heif).
    present = {case["format"] for case in manifest["cases"]}
    return [c for c in out if c[1] in present]


def main() -> int:
    exe, dll, formats_toml, generator, work = (Path(a) for a in sys.argv[1:6])
    work.mkdir(parents=True, exist_ok=True)
    table = tomllib.loads(formats_toml.read_text(encoding="utf-8"))["format"]
    clsid = {f["id"]: f["clsid"] for f in table if "clsid" in f}
    # Formats whose decoder plugin (formats.toml requires_any) is not next to the DLL in this build
    # (HEIC without heif-ffmpegdec.dll in the release preset): the file must be refused cleanly.
    missing_plugin = {f["id"] for f in table
                      if f.get("requires_any") and not any((dll.parent / r).exists() for r in f["requires_any"])}

    samples = work / "samples"
    res = subprocess.run([str(generator), str(samples), str(ICC)], capture_output=True, text=True, timeout=120)
    print(res.stdout + res.stderr)
    if res.returncode != 0:
        print("FAILED: sample generator")
        return 1
    manifest = json.loads((samples / "manifest.json").read_text(encoding="utf-8"))

    def probe(path: Path, fmt: str | None, out: Path | None = None, frame: int = 0) -> subprocess.CompletedProcess[str]:
        args = [str(exe), str(path)]
        if fmt:
            args += ["--dll", str(dll), "--clsid", clsid[fmt]]
        if out:
            out.unlink(missing_ok=True)
            args += ["--out", str(out)]
        if frame:
            args += ["--frame", str(frame)]
        res = subprocess.run(args, capture_output=True, text=True, encoding="utf-8", timeout=60)
        mode = fmt or "system"
        print(f"$ wickitprobe {path.name} ({mode}, frame {frame}) -> exit {res.returncode}")
        print(res.stdout + res.stderr)
        return res

    def check_reduced(src: Path, fmt: str, case, work: Path) -> None:
        name = case["name"]
        width, height = case["size"]
        for side, factor in ((128, 4), (100, None)):
            out = work / f"{name}.reduced{side}.png"
            out.unlink(missing_ok=True)
            res = subprocess.run([str(exe), str(src), "--dll", str(dll), "--clsid", clsid[fmt], "--size", str(side),
                                  "--out", str(out)], capture_output=True, text=True, encoding="utf-8", timeout=120)
            print(f"$ wickitprobe {name} --size {side} -> exit {res.returncode}")
            print(res.stdout + res.stderr)
            expect(res.returncode == 0, f"{name}: --size {side} exit 0")
            want_w, want_h = side, round(height * side / width)
            m = re.search(r"reduced\s+:\s+(\d+)x(\d+) .*through IWICBitmapSourceTransform", res.stdout)
            expect(m is not None and (int(m.group(1)), int(m.group(2))) == (want_w, want_h),
                   f"{name}: reduced size {m.groups() if m else None}, expected {(want_w, want_h)}")
            if not out.exists():
                expect(False, f"{name}: reduced PNG written ({side})")
                continue
            w, h, _, rows = read_png(out)
            expect((w, h) == (want_w, want_h), f"{name}: reduced PNG is {w}x{h}, expected {want_w}x{want_h}")
            if factor:
                d = max_diff(rows, box_average(case["source"], factor))
                expect(d is not None and d <= 40, f"{name}: reduced pixels close to the source blocks (max diff {d})")

    system_decoders: dict[str, bool] = {}
    for case in manifest["cases"]:
        name, fmt, depth = case["name"], case["format"], case["depth"]
        src = samples / name
        corpus = work / f"fuzz_{fmt}"
        corpus.mkdir(exist_ok=True)
        (corpus / name).write_bytes(src.read_bytes())
        if fmt in missing_plugin:
            res = probe(src, fmt)
            expect(res.returncode == 2, f"{name}: refused cleanly without its decoder plugin (exit {res.returncode})")
            print(f"note: no decoder plugin for {fmt} in this build: {name} must be refused")
            continue
        frames = case["frames"]
        tolerance = case.get("tolerance", 0)
        frame_count = max(len(frames), 1)

        for index in range(frame_count):
            out = work / f"{name}.{index}.png"
            res = probe(src, fmt, out, index)
            expect(res.returncode == 0, f"{name}#{index}: exit 0")
            expect("capability    : 0x2 all-images" in res.stdout, f"{name}: QueryCapability accepts the file")
            expect(f"frames        : {frame_count}" in res.stdout, f"{name}: {frame_count} frame(s)")
            if "pixel_format" in case:
                expect(f"pixel format  : {case['pixel_format']}" in res.stdout, f"{name}: pixel format {case['pixel_format']}")
            if "thumbnail" in case:
                expect(f"thumbnail     : {case['thumbnail']}" in res.stdout, f"{name}: thumbnail {case['thumbnail']}")
            if case.get("icc"):
                expect("color [0]     : ICC profile" in res.stdout, f"{name}: ICC profile exposed")
            elif index == 0:
                expect("color         : no color context" in res.stdout, f"{name}: no color context")
            if not out.exists():
                expect(False, f"{name}#{index}: PNG written")
                continue
            w, h, got_depth, rows = read_png(out)
            expect(got_depth == depth, f"{name}#{index}: PNG depth {got_depth}, expected {depth}")
            if frames:
                d = max_diff(rows, frames[index])
                expect(d is not None and d <= tolerance,
                       f"{name}#{index}: pixels match (max diff {d}, tolerance {tolerance})\n"
                       f"  got      {rows}\n  expected {frames[index]}")
            else:
                expect([w, h] == case["size"], f"{name}: size {w}x{h}, expected {case['size']}")
                # Lossy: close to the encoded source in any case (q90 gradient).
                limit = case["source_tolerance"]
                d = max_diff(rows, case["source"], ignore_transparent_rgb=True)
                expect(d is not None and d <= limit, f"{name}: close to the source pixels (max diff {d}, limit {limit})")

            if index == 0 and case.get("tiled"):
                check_reduced(src, fmt, case, work)

            # Same frame through the decoder Windows picks (not ours: the DLL is not registered).
            sys_out = work / f"{name}.{index}.system.png"
            sys_res = probe(src, None, sys_out, index)
            if sys_res.returncode != 0 or not sys_out.exists():
                if fmt not in system_decoders:
                    print(f"note: no Windows decoder for {fmt}: comparison skipped")
                system_decoders.setdefault(fmt, False)
                continue
            system_decoders[fmt] = True
            _, _, sys_depth, sys_rows = read_png(sys_out)
            d = max_diff(to8(rows, got_depth), to8(sys_rows, sys_depth), ignore_transparent_rgb=True)
            limit = max(2, tolerance if depth == 8 else tolerance >> 8)
            expect(d is not None and d <= limit,
                   f"{name}#{index}: same pixels as the Windows decoder (max diff {d}, limit {limit})")

    for name, fmt, data in bad_cases(samples, manifest):
        src = work / name
        src.write_bytes(data)
        (work / f"fuzz_{fmt}" / name).write_bytes(data)
        res = probe(src, fmt, work / (name + ".png"))
        expect(res.returncode == 2, f"{name}: fails cleanly with exit 2")

    print("Windows decoders used for comparison:", system_decoders)
    print(f"{len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

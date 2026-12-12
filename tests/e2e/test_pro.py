#!/usr/bin/env python3
"""End-to-end test of the img_pro decoders (HDR, EXR, JPEG 2000, DPX), DLL loaded unregistered.

make_pro_samples writes the test files and manifest.json with the expected pixels in the native
output format. For each file:
  - wickitprobe (inproc) must accept it in QueryCapability, report 1 frame and the expected pixel
    format, and convert the frame to PNG through WIC (exit 0);
  - pro_dump decodes it through the DLL and dumps the native pixels (float / half / 16-bit / 8-bit),
    compared with the manifest: exactly, or within "tolerance" (absolute) plus "rel_tolerance"
    (relative, float formats).
Corrupt files from the manifest, plus the first half and the first 16 bytes of every sample,
must fail cleanly (exit 2). Every file also seeds the fuzz corpus of its format (<work>/fuzz_<id>).
Windows' own decoder is tried on every sample and reported (none is expected for these formats).

Usage: python -I test_pro.py <wickitprobe.exe> <img_pro.dll> <formats.toml> <make_pro_samples.exe>
       <pro_dump.exe> <work dir>
"""

from __future__ import annotations

import json
import struct
import subprocess
import sys
import tomllib
from pathlib import Path

failures: list[str] = []

PIXEL_FORMAT = {
    "bgra8": "32bpp BGRA",
    "rgba16": "64bpp RGBA",
    "rgbahalf": "64bpp RGBA half",
    "rgbafloat": "128bpp RGBA float",
}
DUMP_CODES = {0: "bgra8", 1: "rgba16", 2: "rgbahalf", 3: "rgbafloat"}


def expect(cond: bool, message: str) -> None:
    if not cond:
        failures.append(message)
        print(f"FAILED: {message}")


def read_dump(path: Path):
    data = path.read_bytes()
    if data[:8] != b"WICKDUMP":
        raise ValueError("not a dump")
    width, height, code, bpp = struct.unpack_from("<4I", data, 8)
    body = data[24:]
    fmt = {0: "B", 1: "H", 2: "e", 3: "f"}[code]
    values = struct.unpack(f"<{width * height * 4}{fmt}", body)
    rows = []
    for y in range(height):
        row = []
        for x in range(width):
            px = list(values[(y * width + x) * 4:(y * width + x) * 4 + 4])
            if code == 0:
                px = [px[2], px[1], px[0], px[3]]  # BGRA -> RGBA
            row.append(px)
        rows.append(row)
    return width, height, DUMP_CODES[code], rows


def compare(got, want, tolerance: float, rel: float):
    """Largest excess over the tolerance (<= 0 means within), and the first bad pixel."""
    worst = 0.0
    where = None
    for y, (rg, rw) in enumerate(zip(got, want)):
        for x, (pg, pw) in enumerate(zip(rg, rw)):
            for c in range(4):
                diff = abs(pg[c] - pw[c]) - tolerance - rel * abs(pw[c])
                if diff > worst:
                    worst, where = diff, (x, y, pg, pw)
    return worst, where


def main() -> int:
    exe, dll, formats_toml, generator, dumper, work = (Path(a) for a in sys.argv[1:7])
    work.mkdir(parents=True, exist_ok=True)
    clsid = {f["id"]: f["clsid"] for f in tomllib.loads(formats_toml.read_text(encoding="utf-8"))["format"] if "clsid" in f}

    samples = work / "samples"
    res = subprocess.run([str(generator), str(samples)], capture_output=True, text=True, timeout=300)
    print(res.stdout + res.stderr)
    if res.returncode != 0:
        print("FAILED: sample generator")
        return 1
    manifest = json.loads((samples / "manifest.json").read_text(encoding="utf-8"))

    def probe(path: Path, fmt: str | None, out: Path | None = None) -> subprocess.CompletedProcess[str]:
        args = [str(exe), str(path)]
        if fmt:
            args += ["--dll", str(dll), "--clsid", clsid[fmt]]
        if out:
            out.unlink(missing_ok=True)
            args += ["--out", str(out)]
        res = subprocess.run(args, capture_output=True, text=True, encoding="utf-8", timeout=60)
        print(f"$ wickitprobe {path.name} ({fmt or 'system'}) -> exit {res.returncode}")
        print(res.stdout + res.stderr)
        return res

    windows: dict[str, bool] = {}
    for case in manifest["cases"]:
        name, fmt, native = case["name"], case["format"], case["native"]
        src = samples / name
        corpus = work / f"fuzz_{fmt}"
        corpus.mkdir(exist_ok=True)
        (corpus / name).write_bytes(src.read_bytes())

        out = work / f"{name}.png"
        res = probe(src, fmt, out)
        expect(res.returncode == 0, f"{name}: wickitprobe exit 0")
        expect("capability    : 0x2 all-images" in res.stdout, f"{name}: QueryCapability accepts the file")
        expect("frames        : 1" in res.stdout, f"{name}: 1 frame")
        expect(f"pixel format  : {PIXEL_FORMAT[native]}" in res.stdout, f"{name}: pixel format {PIXEL_FORMAT[native]}")
        expect(f"frame         : #0 {case['width']}x{case['height']}" in res.stdout,
               f"{name}: size {case['width']}x{case['height']}")
        if case.get("icc"):
            expect("color [0]     : ICC profile" in res.stdout, f"{name}: ICC profile exposed")
        else:
            expect("color         : no color context" in res.stdout, f"{name}: no color context")
        expect(out.exists(), f"{name}: PNG written through WIC")

        dump = work / f"{name}.bin"
        dump.unlink(missing_ok=True)
        dres = subprocess.run([str(dumper), str(dll), clsid[fmt], str(src), str(dump)],
                              capture_output=True, text=True, timeout=60)
        print(f"$ pro_dump {name} -> exit {dres.returncode}: {dres.stdout.strip()} {dres.stderr.strip()}")
        expect(dres.returncode == 0, f"{name}: pro_dump exit 0")
        if dres.returncode == 0:
            w, h, got_native, rows = read_dump(dump)
            expect(got_native == native, f"{name}: native format {got_native}, expected {native}")
            expect([w, h] == [case["width"], case["height"]], f"{name}: dump size {w}x{h}")
            if [w, h] == [case["width"], case["height"]]:
                floating = native in ("rgbahalf", "rgbafloat")
                rel = case.get("rel_tolerance", 1e-6 if floating else 0.0)
                worst, where = compare(rows, case["pixels"], case.get("tolerance", 0), rel)
                expect(worst <= 0, f"{name}: pixels match (excess {worst}, first bad pixel {where})")

        sys_res = probe(src, None)
        windows[fmt] = windows.get(fmt, False) or sys_res.returncode == 0

    bad = [(b["name"], b["format"], (samples / b["name"]).read_bytes()) for b in manifest["bad"]]
    for case in manifest["cases"]:
        data = (samples / case["name"]).read_bytes()
        stem, ext = case["name"].rsplit(".", 1)
        bad.append((f"{stem}_half.{ext}", case["format"], data[: len(data) // 2]))
        bad.append((f"{stem}_head.{ext}", case["format"], data[:16]))
    for name, fmt, data in bad:
        src = work / name
        src.write_bytes(data)
        (work / f"fuzz_{fmt}").mkdir(exist_ok=True)
        (work / f"fuzz_{fmt}" / name).write_bytes(data)
        res = probe(src, fmt, work / (name + ".png"))
        expect(res.returncode == 2, f"{name}: fails cleanly with exit 2 (got {res.returncode})")

    print("Windows decodes (system mode):", windows)
    print(f"{len(manifest['cases'])} samples, {len(bad)} corrupt files, {len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

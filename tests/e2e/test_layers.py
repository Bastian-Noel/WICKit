#!/usr/bin/env python3
"""End-to-end test of the PSD/PSB, OpenRaster and Krita decoders of img_layers.dll, loaded unregistered.

make_layers_samples writes the test files (PSD/PSB per specification, ORA/KRA zips with libspng PNGs)
and manifest.json with the expected pixels. For each file wickitprobe decodes the image through the DLL
(inproc mode) and writes a PNG that must match within the manifest tolerance (0 by default). Pixel format,
ICC profile, resolution and embedded thumbnail size are checked when the manifest gives them.
Files Windows itself can decode are reported (none expected: no PSD/ORA/KRA decoder in Windows).
Refused files ("bad" in the manifest: unsupported modes, zip bombs...) and truncated copies of every
sample must fail cleanly (exit 2). Every file also seeds the fuzz corpora (<work>/fuzz_<format>).

Usage: python -I test_layers.py <wickitprobe.exe> <img_layers.dll> <formats.toml> <make_layers_samples.exe> <work dir>
"""

from __future__ import annotations

import json
import os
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


def max_diff(a, b):
    """Largest sample difference (color ignored where both pixels are fully transparent), None if sizes differ."""
    if len(a) != len(b) or any(len(ra) != len(rb) for ra, rb in zip(a, b)):
        return None
    worst = 0
    for ra, rb in zip(a, b):
        for pa, pb in zip(ra, rb):
            channels = (3,) if pa[3] == 0 and pb[3] == 0 else range(4)
            worst = max(worst, *(abs(pa[c] - pb[c]) for c in channels))
    return worst


def main() -> int:
    exe, dll, formats_toml, generator, work = (Path(a) for a in sys.argv[1:6])
    work.mkdir(parents=True, exist_ok=True)
    clsid = {f["id"]: f["clsid"] for f in tomllib.loads(formats_toml.read_text(encoding="utf-8"))["format"] if "clsid" in f}

    samples = work / "samples"
    res = subprocess.run([str(generator), str(samples), str(ICC)], capture_output=True, text=True, timeout=300)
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
        res = subprocess.run(args, capture_output=True, text=True, encoding="utf-8", timeout=120)
        print(f"$ wickitprobe {path.name} ({fmt or 'system'}) -> exit {res.returncode}")
        print(res.stdout + res.stderr)
        return res

    def seed(fmt: str, name: str, data: bytes) -> None:
        corpus = work / f"fuzz_{fmt}"
        corpus.mkdir(exist_ok=True)
        if len(data) <= 16384:  # the fuzzers run with -max_len=16384
            (corpus / name).write_bytes(data)

    windows_decodes: list[str] = []
    for case in manifest["cases"]:
        name, fmt, depth = case["name"], case["format"], case["depth"]
        src = samples / name
        seed(fmt, name, src.read_bytes())
        out = work / f"{name}.png"
        res = probe(src, fmt, out)
        expect(res.returncode == 0, f"{name}: exit 0")
        expect("capability    : 0x2 all-images" in res.stdout, f"{name}: QueryCapability accepts the file")
        expect("frames        : 1" in res.stdout, f"{name}: one frame")
        if "pixel_format" in case:
            expect(f"pixel format  : {case['pixel_format']}" in res.stdout, f"{name}: pixel format {case['pixel_format']}")
        if case.get("icc"):
            expect("color [0]     : ICC profile" in res.stdout, f"{name}: ICC profile exposed")
        else:
            expect("color         : no color context" in res.stdout, f"{name}: no color context")
        dpi = case.get("dpi", "96.0 x 96.0")
        expect(f"resolution    : {dpi} dpi" in res.stdout, f"{name}: resolution {dpi}")
        if "thumbnail" in case:
            expect(f"thumbnail     : {case['thumbnail']}" in res.stdout, f"{name}: container thumbnail {case['thumbnail']}")
            expect(f"frame thumb   : {case['thumbnail']}" in res.stdout, f"{name}: frame thumbnail {case['thumbnail']}")
        else:
            expect("thumbnail     : none" in res.stdout, f"{name}: no thumbnail")
        if "meta" in case:
            # Metadata dump through the WIC query reader (EXIF / XMP / IPTC rebuilt by the core).
            dump = subprocess.run([str(exe), str(src), "--dll", str(dll), "--clsid", clsid[fmt], "--metadata"],
                                  capture_output=True, text=True, encoding="utf-8", timeout=120).stdout
            print(dump)
            for needle in case["meta"]:
                expect(needle in dump, f"{name}: metadata contains {needle!r}")
        if not out.exists():
            expect(False, f"{name}: PNG written")
            continue
        _, _, got_depth, rows = read_png(out)
        expect(got_depth == depth, f"{name}: PNG depth {got_depth}, expected {depth}")
        tolerance = case.get("tolerance", 0)
        d = max_diff(rows, case["frames"][0])
        expect(d is not None and d <= tolerance,
               f"{name}: pixels match (max diff {d}, tolerance {tolerance})\n  got      {rows}\n  expected {case['frames'][0]}")

        # The decoder Windows picks (img_layers is not registered).
        if probe(src, None).returncode == 0:
            windows_decodes.append(name)

    bad = [(b["name"], b["format"], (samples / b["name"]).read_bytes()) for b in manifest["bad"]]
    for case in manifest["cases"]:
        data = (samples / case["name"]).read_bytes()
        stem, ext = case["name"].rsplit(".", 1)
        bad.append((f"{stem}_half.{ext}", case["format"], data[: len(data) // 2]))
        bad.append((f"{stem}_head.{ext}", case["format"], data[:40]))
    bad.append(("junk.psd", "psd", b"8BPS\x00\x01" + bytes(range(200))))
    bad.append(("junk.ora", "ora", b"PK\x03\x04" + bytes(range(200))))
    bad.append(("empty.kra", "kra", b""))
    for name, fmt, data in bad:
        src = work / name
        src.write_bytes(data)
        seed(fmt, name, data)
        res = probe(src, fmt, work / (name + ".png"))
        expect(res.returncode == 2, f"{name}: fails cleanly with exit 2")

    print("Files decoded by Windows itself:", windows_decodes or "none")
    print(f"{len(manifest['cases'])} samples, {len(bad)} refused files, {len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

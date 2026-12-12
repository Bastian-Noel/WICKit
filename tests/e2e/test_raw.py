#!/usr/bin/env python3
"""End-to-end test of the camera RAW decoders of img_raw.dll, loaded unregistered (inproc).

There is no RAW encoder: the samples are real camera files from raw.pixls.us (CC0), downloaded by
tests/corpus/fetch_raw.ps1 into <work folder>\\donnees\\corpus\\raw (WICKIT_RAW_CORPUS). Without them the test
reports SKIP (exit 77) after writing the synthetic fuzz seeds.

For every sample, through the decoder CLSID of its extension (formats.toml):
  - wickitprobe decodes it: QueryCapability accepts it, 1 frame, 32bpp BGRA, expected container;
  - raw_reference (LibRaw used directly, same settings, file path) gives the developed size and
    compares its pixels with wickitprobe's PNG (max difference 1 allowed, 0 expected);
  - the embedded thumbnail (IWICBitmapDecoder and frame GetThumbnail) has the orientation and
    roughly the aspect ratio of the developed image;
  - the decoder of another brand family refuses it.
TIFF-based samples are also rewritten with Orientation = 6 and 8 (IFD0 tag 0x0112): the decoder
must turn the image like LibRaw, and the thumbnail with it.
Corrupt, truncated and non-RAW files (a plain TIFF, junk) must fail cleanly (wickitprobe exit 2).
Every case seeds the fuzz corpus (<work>/fuzz_raw, first 64 KB of each file).
The samples are checked in parallel (WICKIT_TEST_WORKERS, default 6); each sample's log is printed in one
piece, in corpus order.

Usage: python -I test_raw.py <wickitprobe.exe> <img_raw.dll> <formats.toml> <raw_reference.exe>
       <corpus dir> <work dir>
"""

from __future__ import annotations

import json
import os
import re
import struct
import subprocess
import sys
import threading
import tomllib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

SKIP = 77
FUZZ_SEED_BYTES = 64 * 1024
# Corpus files that are not decodable RAW files: they must fail cleanly.
# samsung_smg973u.dng is a JFIF JPEG named .dng on raw.pixls.us.
UNSUPPORTED = {"samsung_smg973u.dng"}

# EXIF / XMP read from the containers that are not TIFF files (CR3: CMT1/2/4 boxes + XMP uuid box, RAF:
# embedded JPEG), as dumped by `wickitprobe --metadata`. Rationals are shown packed (denominator << 32 | numerator):
# 17179869185 = 1/4 s, 4294967321 = 25/1, 4294967496 = 200/1 (focal length), 29205777612810 = 10/6800 s (1/680).
# The orientation is reported as 1: the developed image is already turned.
EXPECTED_METADATA = {
    "canon_eosr6.cr3": [
        "/ifd/{ushort=271} = Canon",
        "/ifd/{ushort=272} = Canon EOS R6",
        "/ifd/{ushort=274} = 1",
        "/ifd/{ushort=306} = 2021:05:12 12:21:21",
        "/ifd/{ushort=315} = Johannes Kimmel",
        "/ifd/{ushort=34665}/{ushort=33434} = 17179869185",
        "/ifd/{ushort=34665}/{ushort=33437} = 4294967321",
        "/ifd/{ushort=34665}/{ushort=34855} = 100",
        "/ifd/{ushort=34665}/{ushort=36867} = 2021:05:12 12:21:21",
        "/ifd/{ushort=34665}/{ushort=37386} = 4294967496",
        "/ifd/{ushort=34665}/{ushort=42036} = RF70-200mm F2.8 L IS USM",
        "/ifd/{ushort=34853}/{ushort=0} = 2; 3; 0; 0",  # GPS (CMT4)
        "/ifd/{ushort=700}/xmp:Rating = 0",             # XMP uuid box
    ],
    "fujifilm_s5000.raf": [
        "/ifd/{ushort=271} = FUJIFILM",
        "/ifd/{ushort=272} = FinePix S5000",
        "/ifd/{ushort=274} = 1",
        "/ifd/{ushort=306} = 2007:09:12 03:59:21",
        "/ifd/{ushort=34665}/{ushort=33434} = 29205777612810",
        "/ifd/{ushort=34665}/{ushort=34855} = 200",
        "/ifd/{ushort=34665}/{ushort=36867} = 2007:09:12 03:59:21",
    ],
}

failures: list[str] = []
_failures_lock = threading.Lock()
# Per-thread log of the sample being checked (None on the main thread: print directly).
_log = threading.local()


def say(text: str) -> None:
    lines = getattr(_log, "lines", None)
    if lines is None:
        print(text)
    else:
        lines.append(text)


def expect(cond: bool, message: str) -> None:
    if not cond:
        with _failures_lock:
            failures.append(message)
        say(f"FAILED: {message}")


def plain_tiff() -> bytes:
    """4x2 RGB 8-bit uncompressed TIFF (little endian): Windows' own format, never ours."""
    w, h = 4, 2
    pixels = bytes(range(w * h * 3))
    entries = [
        (256, 3, 1, w), (257, 3, 1, h), (258, 3, 1, 8), (259, 3, 1, 1), (262, 3, 1, 2),
        (273, 4, 1, 0), (277, 3, 1, 3), (278, 3, 1, h), (279, 4, 1, len(pixels)),
    ]
    ifd_offset = 8
    data_offset = ifd_offset + 2 + 12 * len(entries) + 4
    out = bytearray(b"II*\x00" + struct.pack("<I", ifd_offset))
    out += struct.pack("<H", len(entries))
    for tag, typ, count, value in entries:
        if tag == 273:
            value = data_offset
        out += struct.pack("<HHI", tag, typ, count)
        out += struct.pack("<HH", value, 0) if typ == 3 else struct.pack("<I", value)
    out += struct.pack("<I", 0)
    return bytes(out + pixels)


def with_orientation(data: bytes, orientation: int) -> bytes | None:
    """Copy of a TIFF-structured file with the IFD0 Orientation tag set, or None without one."""
    if len(data) < 8 or data[:2] not in (b"II", b"MM"):
        return None
    endian = "<" if data[:2] == b"II" else ">"
    (ifd,) = struct.unpack(endian + "I", data[4:8])
    if ifd + 2 > len(data):
        return None
    (count,) = struct.unpack(endian + "H", data[ifd : ifd + 2])
    for i in range(count):
        entry = ifd + 2 + 12 * i
        if entry + 12 > len(data):
            return None
        tag, typ, n = struct.unpack(endian + "HHI", data[entry : entry + 8])
        if tag == 0x0112 and typ == 3 and n == 1:
            out = bytearray(data)
            out[entry + 8 : entry + 10] = struct.pack(endian + "H", orientation)
            return bytes(out)
    return None


def main() -> int:
    exe, dll, formats_toml, reference, corpus, work = (Path(a) for a in sys.argv[1:7])
    work.mkdir(parents=True, exist_ok=True)
    fuzz = work / "fuzz_raw"
    fuzz.mkdir(exist_ok=True)

    fmts = [f for f in tomllib.loads(formats_toml.read_text(encoding="utf-8"))["format"] if f["module"] == "raw"]
    by_ext = {ext: f for f in fmts for ext in f["extensions"]}

    def probe(path: Path, fmt: dict, out: Path | None = None) -> subprocess.CompletedProcess[str]:
        args = [str(exe), str(path), "--dll", str(dll), "--clsid", fmt["clsid"]]
        if out:
            out.unlink(missing_ok=True)
            args += ["--out", str(out)]
        res = subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=600)
        say(f"$ wickitprobe {path.name} ({fmt['id']}) -> exit {res.returncode}")
        say(res.stdout + res.stderr)
        return res

    def ref(path: Path, png: Path | None = None) -> dict | None:
        args = [str(reference), str(path)] + ([str(png)] if png else [])
        res = subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=600)
        say(f"$ raw_reference {path.name} -> exit {res.returncode}: {res.stdout.strip()} {res.stderr.strip()}")
        return json.loads(res.stdout) if res.returncode == 0 else None

    # Synthetic bad cases: always run (they also seed the fuzzer when the corpus is absent).
    bad: list[tuple[str, bytes]] = [
        ("plain.tif", plain_tiff()),
        ("junk.nef", b"II*\x00\x08\x00\x00\x00" + bytes(range(256)) * 4),
        ("junk_be.dng", b"MM\x00*\x00\x00\x00\x08" + b"\xff" * 1024),
        ("empty.cr2", b""),
        ("fuji_head.raf", b"FUJIFILMCCD-RAW 0201FF383501" + bytes(100)),
        ("crx_head.cr3", bytes.fromhex("00000018667479706372782000000001637278206973 6f6d".replace(" ", ""))),
    ]
    synthetic_formats = {fid: next(f for f in fmts if f["id"] == fid) for fid in ("raw_dng", "raw_nikon", "raw_canon", "raw_fuji")}
    for name, data in bad:
        (fuzz / name).write_bytes(data[:FUZZ_SEED_BYTES])
        src = work / name
        src.write_bytes(data)
        targets = [synthetic_formats["raw_dng"], synthetic_formats["raw_nikon"]] if name.endswith((".tif", ".nef", ".dng")) \
            else [by_ext[Path(name).suffix]]
        for fmt in targets:
            res = probe(src, fmt, work / (name + ".png"))
            expect(res.returncode == 2, f"{name} ({fmt['id']}): fails cleanly with exit 2")

    samples = sorted(p for p in corpus.glob("*") if p.suffix.lower() in by_ext) if corpus.is_dir() else []
    if not samples:
        print(f"SKIP: no RAW sample in {corpus} (run tests/corpus/fetch_raw.ps1); synthetic cases: "
              f"{len(failures)} failure(s)")
        return 1 if failures else SKIP

    def _check(src: Path) -> int:
        rotated = 0
        name = src.name
        fmt = by_ext[src.suffix.lower()]
        data = src.read_bytes()
        (fuzz / name).write_bytes(data[:FUZZ_SEED_BYTES])

        if name in UNSUPPORTED:
            res = probe(src, fmt, work / (name + ".png"))
            expect(res.returncode == 2, f"{name}: unsupported by LibRaw, fails cleanly with exit 2")
            return 0

        if name in EXPECTED_METADATA:
            meta = subprocess.run([str(exe), str(src), "--dll", str(dll), "--clsid", fmt["clsid"], "--metadata"],
                                  capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=600)
            say(f"$ wickitprobe {name} --metadata -> exit {meta.returncode}")
            lines = {line.strip() for line in meta.stdout.splitlines()}
            for want in EXPECTED_METADATA[name]:
                expect(want in lines or want + " " in {ln[: len(want) + 1] for ln in lines},
                       f"{name}: metadata {want!r}")
            expect("/ifd/{ushort=274} = 1" in lines, f"{name}: orientation reported as 1")

        variants = [(src, None)]
        for orientation in (6, 8):
            patched = with_orientation(data, orientation)
            if patched is not None:
                rot = work / f"rot{orientation}_{name}"
                rot.write_bytes(patched)
                variants.append((rot, orientation))

        base_size = None
        for path, orientation in variants:
            out = work / (path.name + ".png")
            res = probe(path, fmt, out)
            info = ref(path, out if res.returncode == 0 else None)
            expect(info is not None, f"{path.name}: LibRaw develops the file")
            if info is None:
                continue
            if orientation is not None and info["flip"] == 0:
                say(f"note: {path.name}: LibRaw ignores the IFD0 orientation of this camera, variant skipped")
                continue
            expect(res.returncode == 0, f"{path.name}: exit 0")
            if res.returncode != 0:
                continue
            w, h = info["width"], info["height"]
            expect("capability    : 0x2 all-images" in res.stdout, f"{path.name}: QueryCapability accepts the file")
            expect("frames        : 1" in res.stdout, f"{path.name}: 1 frame")
            expect(f"frame         : #0 {w}x{h}" in res.stdout, f"{path.name}: frame size {w}x{h}")
            expect("pixel format  : 64bpp RGBA" in res.stdout, f"{path.name}: 64bpp RGBA (16-bit development)")
            # Non-JPEG previews must not reach the Windows JPEG decoder (it logs to stderr).
            expect("Corrupt JPEG" not in res.stderr and "JPEG datastream" not in res.stderr,
                   f"{path.name}: no JPEG decoder warning")
            expect(f"container     : {fmt['container']}" in res.stdout, f"{path.name}: container {fmt['container']}")
            cmp = info.get("compare", {})
            expect(cmp.get("max_diff", -1) == 0 and cmp.get("differing", -1) == 0,
                   f"{path.name}: same pixels as LibRaw ({cmp})")
            if orientation is None:
                base_size = (w, h)
            else:
                rotated += 1
                expect(base_size is not None and (w, h) == (base_size[1], base_size[0]),
                       f"{path.name}: orientation {orientation} applied ({w}x{h}, unrotated {base_size})")

            jpeg_thumbs = [t for t in info["thumbs"] if t["format"] == 4]
            for label in ("thumbnail     ", "frame thumb   "):
                m = re.search(rf"^{label}: (\d+)x(\d+)", res.stdout, re.M)
                if not jpeg_thumbs:
                    say(f"note: {path.name}: no JPEG thumbnail in the file")
                    continue
                expect(m is not None, f"{path.name}: {label.strip()} from the embedded JPEG")
                if m:
                    tw, th = int(m.group(1)), int(m.group(2))
                    expect((tw >= th) == (w >= h), f"{path.name}: {label.strip()} {tw}x{th} turned like the image {w}x{h}")
                    ratio = (tw / th) / (w / h)
                    expect(0.8 < ratio < 1.25, f"{path.name}: {label.strip()} {tw}x{th} aspect close to {w}x{h}")

        # Another family's decoder refuses the file (GetContainerFormat must tell the truth).
        other = next(f for f in fmts if f["id"] != fmt["id"])
        res = probe(src, other)
        expect(res.returncode == 2 and "capability    : 0x0" in res.stdout,
               f"{name}: refused by the {other['id']} decoder")

        # Truncated copies: never a partial image.
        for label, cut in (("half", len(data) // 2), ("head", 4096)):
            bad_path = work / f"{label}_{name}"
            bad_path.write_bytes(data[:cut])
            (fuzz / bad_path.name).write_bytes(data[: min(cut, FUZZ_SEED_BYTES)])
            res = probe(bad_path, fmt, work / (bad_path.name + ".png"))
            expect(res.returncode == 2, f"{bad_path.name}: fails cleanly with exit 2")
        return rotated

    def check_sample(src: Path) -> tuple[list[str], int]:
        lines: list[str] = []
        _log.lines = lines
        try:
            lines_rotated = _check(src)
        finally:
            _log.lines = None
        return lines, lines_rotated

    workers = max(1, min(len(samples), int(os.environ.get("WICKIT_TEST_WORKERS", "6"))))
    rotated_checked = 0
    with ThreadPoolExecutor(max_workers=workers) as pool:
        for lines, rotated in pool.map(check_sample, samples):
            print("\n".join(lines))
            rotated_checked += rotated

    expect(rotated_checked > 0, "at least one rotated sample checked")
    print(f"{len(samples)} sample(s), {rotated_checked} rotated variant(s), {len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

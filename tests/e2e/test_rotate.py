#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""`omnicodec rotate` (docs/CLI_JSON.md "rotate") and `omnicodec props` on synthetic files in a work folder.

rotate changes only the Orientation value of TIFF-structured files:
  1. every operation on every starting orientation gives the expected EXIF value (little and big endian), exactly
     the 2 bytes of the value change (and the single digit of tiff:Orientation in an XMP packet), size unchanged;
  2. four right turns give back a byte-identical file; left undoes right;
  3. --dry-run writes nothing;
  4. refused without touching the file: JPEG, ORF-style magic, no Orientation entry, truncated IFD, empty file,
     read-only file; no temporary file is left behind; the other files of the same command are still rotated;
  5. bad arguments: exit 2.
props reads the Windows Shell property system: a 24-bit BMP gives its dimensions and bit depth.

Usage: python -I test_rotate.py <omnicodec.exe> <work dir>
"""

from __future__ import annotations

import json
import os
import shutil
import stat
import struct
import subprocess
import sys
from pathlib import Path

failures: list[str] = []


def expect(cond: bool, message: str) -> None:
    if not cond:
        failures.append(message)
        print(f"FAILED: {message}")


XMP = b'<x:xmpmeta xmlns:tiff="http://ns.adobe.com/tiff/1.0/" tiff:Orientation="{o}"/>'


def make_tiff(big: bool, orientation: int, tag: bool = True, xmp: bool = False, magic: int = 42, extra: bytes = b"") -> bytes:
    e = ">" if big else "<"
    entries = []
    if tag:
        entries.append((274, 3, 1, orientation))
    packet = XMP.replace(b"{o}", str(orientation).encode()) if xmp else b""
    n = len(entries) + (1 if xmp else 0)
    data_off = 8 + 2 + n * 12 + 4
    body = b"II" if not big else b"MM"
    body += struct.pack(e + "HI", magic, 8) + struct.pack(e + "H", n)
    for t, ty, c, v in entries:
        body += struct.pack(e + "HHIHH", t, ty, c, v, 0)
    if xmp:
        body += struct.pack(e + "HHII", 700, 1, len(packet), data_off)
    body += struct.pack(e + "I", 0) + packet
    return body + extra  # `extra`: stand-in for image data, must never change


def run(exe: Path, *args: str, code: int | None = 0):
    res = subprocess.run([str(exe), *args], capture_output=True, text=True, encoding="utf-8", timeout=60)
    if code is not None:
        expect(res.returncode == code, f"omnicodec {' '.join(args)}: exit {res.returncode}, expected {code}\n{res.stdout}{res.stderr}")
    return res


def diff_positions(a: bytes, b: bytes) -> list[int]:
    return [i for i, (x, y) in enumerate(zip(a, b)) if x != y]


# Reference: EXIF orientation after an operation on the displayed image. Derived independently of the C++ code:
# orientation = (flip, rotation clockwise) with the flip applied first; operations act after it.
def model(o: int, op: str) -> int:
    table = {1: (0, 0), 2: (1, 0), 3: (0, 180), 4: (1, 180), 5: (1, 270), 6: (0, 90), 7: (1, 90), 8: (0, 270)}
    inverse = {v: k for k, v in table.items()}
    f, r = table[o]
    if op == "--right":
        r = (r + 90) % 360
    elif op == "--left":
        r = (r - 90) % 360
    elif op == "--180":
        r = (r + 180) % 360
    elif op == "--flip-h":
        f ^= 1
        r = (-r) % 360
    elif op == "--flip-v":
        f ^= 1
        r = (180 - r) % 360
    return inverse[(f, r)]


def main() -> int:
    exe = Path(sys.argv[1]).resolve()
    work = Path(sys.argv[2]).resolve()
    def clear(func, path, _exc):  # read-only leftovers of an earlier run
        os.chmod(path, stat.S_IWRITE)
        func(path)

    shutil.rmtree(work, onexc=clear) if work.exists() else None
    work.mkdir(parents=True)
    pixels = bytes(range(256)) * 8  # stand-in for image data

    # 1. All operations from all orientations, both byte orders, with and without XMP.
    for big in (False, True):
        for xmp in (False, True):
            for o in range(1, 9):
                for op in ("--right", "--left", "--180", "--flip-h", "--flip-v"):
                    f = work / f"t_{int(big)}{int(xmp)}{o}.nef"
                    src = make_tiff(big, o, xmp=xmp, extra=pixels)
                    f.write_bytes(src)
                    res = run(exe, "rotate", str(f), op, "--json")
                    j = json.loads(res.stdout)
                    want = model(o, op)
                    expect(j["ok"] and j["rotated"][0]["orientation_before"] == o and j["rotated"][0]["orientation_after"] == want,
                           f"{op} from {o}: report {j['rotated'][0]}, expected {want}")
                    out = f.read_bytes()
                    expect(len(out) == len(src), "size unchanged")
                    expect(out[len(out) - len(pixels):] == pixels, "image data untouched")
                    changed = diff_positions(src, out)
                    expect(len(changed) <= (3 if xmp else 2), f"{op} from {o}: only the value bytes changed ({changed})")
                    if want != o:
                        expect(len(changed) >= 1, f"{op} from {o}: value written")
                    expect(j["rotated"][0]["xmp_updated"] == xmp, "xmp_updated")
                    if xmp:
                        expect(f'tiff:Orientation="{want}"'.encode() in out, f"XMP orientation follows ({want})")
                    f.unlink()

    # 2. Four right turns, left undoes right: byte-identical.
    f = work / "cycle.dng"
    src = make_tiff(False, 6, xmp=True, extra=pixels)
    f.write_bytes(src)
    for _ in range(4):
        run(exe, "rotate", str(f), "--right")
    expect(f.read_bytes() == src, "four right turns: identical file")
    run(exe, "rotate", str(f), "--right")
    run(exe, "rotate", str(f), "--left")
    expect(f.read_bytes() == src, "right then left: identical file")

    # 3. Dry run.
    res = run(exe, "rotate", str(f), "--left", "--dry-run", "--json")
    j = json.loads(res.stdout)
    expect(j["ok"] and j["rotated"][0]["dry_run"] and j["rotated"][0]["orientation_after"] == 1, f"dry run report {j['rotated']}")
    expect(f.read_bytes() == src, "dry run writes nothing")

    # 4. Refusals leave files untouched, others still rotate.
    bad = {
        "photo.jpg": (b"\xff\xd8\xff\xe1\x00\x04\x00\x00" + pixels, "unsupported_format"),
        "olympus.orf": (make_tiff(False, 1, magic=0x4F52, extra=pixels), "unsupported_format"),
        "bigtiff.dng": (make_tiff(False, 1, magic=43, extra=pixels), "unsupported_format"),
        "notag.nef": (make_tiff(False, 1, tag=False, extra=pixels), "no_orientation_tag"),
        "badval.nef": (make_tiff(False, 9, extra=pixels), "invalid_file"),
        "cut.nef": (make_tiff(False, 1)[:12], "invalid_file"),
        "empty.nef": (b"", "unsupported_format"),
    }
    paths = []
    for name, (data, _) in bad.items():
        p = work / name
        p.write_bytes(data)
        paths.append(p)
    good = work / "good.nef"
    good.write_bytes(make_tiff(True, 1, extra=pixels))
    res = run(exe, "rotate", *map(str, paths), str(good), "--right", "--json", code=1)
    j = json.loads(res.stdout)
    expect(not j["ok"] and j["error"] == "rotate_failed", f"overall failure: {j['error']}")
    for item, (name, (data, code)) in zip(j["rotated"], bad.items()):
        expect(not item["ok"] and item["error"] == code, f"{name}: error {item.get('error')}, expected {code}")
        expect((work / name).read_bytes() == data, f"{name}: untouched")
    expect(j["rotated"][-1]["ok"] and good.read_bytes() == make_tiff(True, 6, extra=pixels), "good file rotated despite the others")

    ro = work / "readonly.nef"
    ro.write_bytes(make_tiff(False, 1, extra=pixels))
    os.chmod(ro, stat.S_IREAD)
    res = run(exe, "rotate", str(ro), "--right", "--json", code=1)
    expect(json.loads(res.stdout)["rotated"][0]["ok"] is False, "read-only file refused")
    expect(ro.read_bytes() == make_tiff(False, 1, extra=pixels), "read-only file untouched")
    os.chmod(ro, stat.S_IWRITE | stat.S_IREAD)

    res = run(exe, "rotate", str(work / "missing.nef"), "--right", "--json", code=1)
    expect(json.loads(res.stdout)["rotated"][0]["error"] == "file_not_found", "missing file")

    leftovers = [p.name for p in work.iterdir() if ".omnirot-" in p.name]
    expect(not leftovers, f"no temporary file left: {leftovers}")

    # 5. Bad arguments.
    run(exe, "rotate", str(good), code=2)
    run(exe, "rotate", "--right", code=2)
    run(exe, "rotate", str(good), "--right", "--left", code=2)

    # props: Windows' own BMP handler, through the same Shell property system Explorer uses.
    w, h = 3, 2
    row = (w * 3 + 3) & ~3
    data = b"".join(b"\x10\x20\x30" * w + b"\0" * (row - w * 3) for _ in range(h))
    bmp = work / "tiny.bmp"
    bmp.write_bytes(struct.pack("<2sIHHI", b"BM", 54 + len(data), 0, 0, 54)
                    + struct.pack("<IiiHHIIiiII", 40, w, h, 1, 24, 0, len(data), 2835, 2835, 0, 0) + data)
    res = run(exe, "props", str(bmp), "--json")
    j = json.loads(res.stdout)
    props = j["files"][0]["properties"]
    expect(props["System.Image.HorizontalSize"]["value"] == "3", f"props width {props['System.Image.HorizontalSize']}")
    expect(props["System.Image.VerticalSize"]["value"] == "2", "props height")
    expect(props["System.Image.BitDepth"]["value"] == "24", "props bit depth")
    expect("3" in (props["System.Image.Dimensions"]["display"] or "") and "2" in props["System.Image.Dimensions"]["display"], "props dimensions")
    run(exe, "props", str(work / "missing.bmp"), "--json", code=1)
    run(exe, "props", code=2)

    if failures:
        print(f"{len(failures)} failure(s)")
        return 1
    print("rotate / props: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())

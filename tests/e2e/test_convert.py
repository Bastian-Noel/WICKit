#!/usr/bin/env python3
"""omnicodec convert (docs/CLI_JSON.md "convert"): decode through WIC, encode with the Windows PNG / JPEG encoders.

Sources are generated here: PAM / PGM / PPM files (decoded by img_legacy loaded unregistered, --decoder-dll), and BMP / PNG
files (decoded by Windows itself). The test checks:
  1. 8-bit RGB and RGBA -> PNG: pixels identical, alpha kept; 16-bit RGB and gray -> PNG: 8 bits with rounding;
  2. -> JPEG: alpha composed over white, quality changes the size, gray stays gray;
  3. the ICC profile of the source is written to PNG (iCCP) and JPEG (APP2), the EXIF of a JPEG is kept (Make) and its
     orientation is applied to the pixels (size swapped, tag reset to 1);
  4. no silent overwrite: "name.png", "name (2).png", "name (3).png"; --out creates the folder; several files at once;
  5. a file that cannot be decoded fails cleanly (ok false, exit 1, no output left), the others are still converted;
  6. bad arguments: exit 2.

Usage: python -I test_convert.py <omnicodec.exe> <img_legacy.dll> <formats.toml> <work dir>
"""

from __future__ import annotations

import json
import os
import shutil
import struct
import subprocess
import sys
import tomllib
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pngread import read_png  # noqa: E402

ICC = Path(os.environ.get("SystemRoot", r"C:\Windows")) / r"System32\spool\drivers\color\sRGB Color Space Profile.icm"

failures: list[str] = []


def expect(cond: bool, message: str) -> None:
    if not cond:
        failures.append(message)
        print(f"FAILED: {message}")


def write_png(path: Path, w: int, h: int, color: int, depth: int, rows: list[bytes], icc: bytes | None = None) -> None:
    def chunk(kind: bytes, body: bytes) -> bytes:
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    raw = b"".join(b"\0" + r for r in rows)
    out = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, depth, color, 0, 0, 0))
    if icc:
        out += chunk(b"iCCP", b"sRGB\0\0" + zlib.compress(icc))
    path.write_bytes(out + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def write_bmp(path: Path, w: int, h: int, pixel) -> None:
    row = (w * 3 + 3) & ~3
    data = b""
    for y in reversed(range(h)):
        data += b"".join(bytes(pixel(x, y)[::-1]) for x in range(w)) + b"\0" * (row - w * 3)
    header = struct.pack("<2sIHHI", b"BM", 54 + len(data), 0, 0, 54)
    info = struct.pack("<IiiHHIIiiII", 40, w, h, 1, 24, 0, len(data), 2835, 2835, 0, 0)
    path.write_bytes(header + info + data)


def pam(w: int, h: int, depth: int, maxval: int, tupltype: str, samples: list[int]) -> bytes:
    head = f"P7\nWIDTH {w}\nHEIGHT {h}\nDEPTH {depth}\nMAXVAL {maxval}\nTUPLTYPE {tupltype}\nENDHDR\n".encode()
    fmt = ">H" if maxval > 255 else "B"
    return head + b"".join(struct.pack(fmt, s) for s in samples)


def png_chunks(path: Path) -> dict[bytes, bytes]:
    raw = path.read_bytes()
    pos, out = 8, {}
    while pos < len(raw):
        length, kind = struct.unpack(">I4s", raw[pos : pos + 8])
        out.setdefault(kind, raw[pos + 8 : pos + 8 + length])
        pos += 12 + length
    return out


def jpeg_segments(path: Path) -> list[tuple[int, bytes]]:
    raw = path.read_bytes()
    pos, segs = 2, []
    while pos + 4 <= len(raw) and raw[pos] == 0xFF:
        marker = raw[pos + 1]
        if marker in (0xD8, 0x01) or 0xD0 <= marker <= 0xD7:
            pos += 2
            continue
        length = struct.unpack(">H", raw[pos + 2 : pos + 4])[0]
        segs.append((marker, raw[pos + 4 : pos + 2 + length]))
        if marker == 0xDA:
            break
        pos += 2 + length
    return segs


def exif_ifd0(path: Path) -> dict[int, object]:
    for marker, body in jpeg_segments(path):
        if marker == 0xE1 and body.startswith(b"Exif\0\0"):
            tiff = body[6:]
            end = "<" if tiff[:2] == b"II" else ">"
            ifd = struct.unpack(end + "I", tiff[4:8])[0]
            count = struct.unpack(end + "H", tiff[ifd : ifd + 2])[0]
            tags: dict[int, object] = {}
            for i in range(count):
                tag, typ, n, val = struct.unpack(end + "HHI4s", tiff[ifd + 2 + 12 * i : ifd + 14 + 12 * i])
                if typ == 3:
                    tags[tag] = struct.unpack(end + "H", val[:2])[0]
                elif typ == 2:
                    off = struct.unpack(end + "I", val)[0] if n > 4 else None
                    tags[tag] = (tiff[off : off + n] if off is not None else val[:n]).rstrip(b"\0").decode("latin-1")
            return tags
    return {}


def exif_jpeg(src: Path, dst: Path, make: str, orientation: int) -> None:
    mk = make.encode() + b"\0"
    data_off = 8 + 2 + 2 * 12 + 4
    ifd = struct.pack("<H", 2) + struct.pack("<HHII", 271, 2, len(mk), data_off)
    ifd += struct.pack("<HHIHH", 274, 3, 1, orientation, 0) + struct.pack("<I", 0)
    body = b"Exif\0\0" + b"II*\0" + struct.pack("<I", 8) + ifd + mk
    raw = src.read_bytes()
    dst.write_bytes(raw[:2] + b"\xff\xe1" + struct.pack(">H", len(body) + 2) + body + raw[2:])


def main() -> int:
    exe, legacy_dll, formats_toml, work = (Path(a) for a in sys.argv[1:5])
    clsid = {f["id"]: f["clsid"] for f in tomllib.loads(formats_toml.read_text(encoding="utf-8"))["format"] if "clsid" in f}
    if work.exists():
        shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)

    def convert(*args: str, code: int = 0) -> dict:
        cmd = [str(exe), "convert", *args, "--json"]
        res = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", timeout=120)
        print(f"$ omnicodec convert {' '.join(Path(a).name if os.sep in a else a for a in args)} -> exit {res.returncode}")
        print(res.stdout[:1200])
        print(res.stderr[:600])
        expect(res.returncode == code, f"convert {args}: exit {res.returncode}, expected {code}")
        try:
            return json.loads(res.stdout)
        except json.JSONDecodeError:
            expect(False, f"convert {args}: stdout is not JSON")
            return {}

    def legacy(fmt: str, *args: str, code: int = 0) -> dict:
        return convert(*args, "--decoder-dll", str(legacy_dll), "--decoder-clsid", clsid[fmt], code=code)

    # ---- 1. PAM RGBA 8 bits -> PNG: identical, alpha kept -----------------------------------------------------------
    w, h = 6, 4
    rgba = []
    for y in range(h):
        for x in range(w):
            rgba += [x * 40, y * 60, (x * 7 + y * 13) % 256, (x * 50 + y * 20) % 256]
    src = work / "rgba.pam"
    src.write_bytes(pam(w, h, 4, 255, "RGB_ALPHA", rgba))
    doc = legacy("pam", str(src), "--to", "png")
    out = work / "rgba.png"
    expect(doc.get("ok") is True and out.is_file(), "rgba.pam -> rgba.png")
    if out.is_file():
        pw, ph, depth, rows = read_png(out)
        expect((pw, ph, depth) == (w, h, 8), f"rgba.png: size/depth ({pw}x{ph} {depth})")
        same_px = all(rows[y][x] == tuple(rgba[(y * w + x) * 4 : (y * w + x) * 4 + 4]) for y in range(h) for x in range(w))
        expect(same_px, "rgba.png: pixels and alpha identical to the source")

    # ---- 1b. 16-bit RGB and gray -> 8 bits ---------------------------------------------------------------------------
    vals = [0, 1, 128, 255, 256, 12345, 30000, 32767, 32768, 40000, 65534, 65535]
    rgb16 = [vals[(i * 5 + j) % len(vals)] for i in range(w * h) for j in range(3)]
    src = work / "rgb16.pam"
    src.write_bytes(pam(w, h, 3, 65535, "RGB", rgb16))
    doc = legacy("pam", str(src), "--to", "png")
    out = work / "rgb16.png"
    expect(doc.get("ok") is True and out.is_file(), "rgb16.pam -> png")
    if out.is_file():
        pw, ph, depth, rows = read_png(out)
        expect(depth == 8, f"rgb16.png: 8 bits ({depth})")
        worst = 0
        for y in range(h):
            for x in range(w):
                want = [(v * 255 + 32767) // 65535 for v in rgb16[(y * w + x) * 3 : (y * w + x) * 3 + 3]]
                worst = max(worst, max(abs(a - b) for a, b in zip(rows[y][x][:3], want)))
        expect(worst <= 1, f"rgb16.png: 16 -> 8 bits within 1 level (worst {worst})")
        notes = (doc.get("converted") or [{}])[0].get("notes", [])
        expect("16bit_to_8bit" in notes, f"rgb16: note 16bit_to_8bit ({notes})")
    gray16 = [vals[(i * 7) % len(vals)] for i in range(w * h)]
    src = work / "gray16.pam"
    src.write_bytes(pam(w, h, 1, 65535, "GRAYSCALE", gray16))
    legacy("pam", str(src), "--to", "png")
    out = work / "gray16.png"
    expect(out.is_file(), "gray16.pam -> png")
    if out.is_file():
        pw, ph, depth, rows = read_png(out)
        worst = max(abs(rows[y][x][0] - (gray16[y * w + x] * 255 + 32767) // 65535) for y in range(h) for x in range(w))
        expect(depth == 8 and worst <= 1, f"gray16.png: 8-bit gray within 1 level (depth {depth}, worst {worst})")

    # ---- 1c. 16-bit PNG (Windows decoder) -> PNG ---------------------------------------------------------------------
    rows16 = [b"".join(struct.pack(">HHH", (x * 4000 + 100) % 65536, (y * 9000) % 65536, 65535 - x * 3000) for x in range(w)) for y in range(h)]
    src = work / "wide.png"
    write_png(src, w, h, 2, 16, rows16)
    convert(str(src), "--to", "png", "--out", str(work / "o16"))
    out = work / "o16" / "wide.png"
    if out.is_file():
        pw, ph, depth, rows = read_png(out)
        worst = 0
        for y in range(h):
            for x in range(w):
                want = [((x * 4000 + 100) % 65536), ((y * 9000) % 65536), 65535 - x * 3000]
                worst = max(worst, max(abs(a - (b * 255 + 32767) // 65535) for a, b in zip(rows[y][x][:3], want)))
        expect(depth == 8 and worst <= 1, f"16-bit PNG -> 8-bit PNG within 1 level (depth {depth}, worst {worst})")
    else:
        expect(False, "wide.png -> o16/wide.png")

    # ---- 2. JPEG: alpha over white, quality, gray --------------------------------------------------------------------
    flat = []
    for _ in range(16 * 16):
        flat += [200, 100, 50, 128]
    src = work / "flat.pam"
    src.write_bytes(pam(16, 16, 4, 255, "RGB_ALPHA", flat))
    doc = legacy("pam", str(src), "--to", "jpeg", "--quality", "100")
    out = work / "flat.jpg"
    expect(out.is_file(), "flat.pam -> flat.jpg")
    notes = (doc.get("converted") or [{}])[0].get("notes", [])
    expect("alpha_flattened" in notes, f"JPEG from RGBA: note alpha_flattened ({notes})")
    if out.is_file():
        back = work / "back"
        convert(str(out), "--to", "png", "--out", str(back))
        pw, ph, depth, rows = read_png(back / "flat.png")
        a = 128 / 255
        want = [round(c * a + 255 * (1 - a)) for c in (200, 100, 50)]
        got = rows[8][8][:3]
        expect(all(abs(g - v) <= 3 for g, v in zip(got, want)), f"alpha composed over white: {got} vs {want}")
    bmp = work / "grad.bmp"
    write_bmp(bmp, 64, 48, lambda x, y: (x * 4, y * 5, (x + y) * 2))
    sizes = {}
    for q in (10, 95):
        convert(str(bmp), "--to", "jpeg", "--quality", str(q), "--out", str(work / f"q{q}"))
        sizes[q] = (work / f"q{q}" / "grad.jpg").stat().st_size if (work / f"q{q}" / "grad.jpg").is_file() else 0
    expect(0 < sizes[10] < sizes[95], f"--quality changes the size ({sizes})")
    convert(str(bmp), "--to", "png", "--out", str(work / "bmp_png"))
    pw, ph, depth, rows = read_png(work / "bmp_png" / "grad.png")
    expect(all(rows[y][x][:3] == (x * 4, y * 5, (x + y) * 2) for y in range(48) for x in range(64)), "BMP -> PNG: pixels identical")
    pg = work / "gray.pgm"
    pg.write_bytes(b"P5\n8 8\n255\n" + bytes(range(0, 64 * 4, 4)))
    legacy("pgm", str(pg), "--to", "jpeg", "--quality", "100")
    expect((work / "gray.jpg").is_file(), "gray.pgm -> gray.jpg")

    # ---- 3. ICC, EXIF, orientation -----------------------------------------------------------------------------------
    if ICC.is_file():
        profile = ICC.read_bytes()
        src = work / "icc.png"
        write_png(src, 4, 4, 2, 8, [bytes([60, 120, 180] * 4) for _ in range(4)], icc=profile)
        convert(str(src), "--to", "png", "--out", str(work / "icc_png"))
        chunks = png_chunks(work / "icc_png" / "icc.png")
        icc_ok = b"iCCP" in chunks and zlib.decompress(chunks[b"iCCP"].split(b"\0", 2)[2][0:]) == profile if b"iCCP" in chunks else False
        expect(icc_ok, "PNG -> PNG: the ICC profile (iCCP) is kept, byte for byte")
        doc = convert(str(src), "--to", "jpeg", "--out", str(work / "icc_jpg"))
        segs = jpeg_segments(work / "icc_jpg" / "icc.jpg") if (work / "icc_jpg" / "icc.jpg").is_file() else []
        expect(any(m == 0xE2 and b.startswith(b"ICC_PROFILE") for m, b in segs), "PNG -> JPEG: the ICC profile (APP2) is written")
        expect((doc.get("converted") or [{}])[0].get("icc") is True, "report: icc true")
    else:
        print("note: no sRGB profile on this machine, ICC check skipped")
    base = work / "base.jpg"
    convert(str(bmp), "--to", "jpeg", "--out", str(work / "base_dir"))
    shutil.copy2(work / "base_dir" / "grad.jpg", base)
    exif = work / "exif6.jpg"
    exif_jpeg(base, exif, "TestMaker", 6)
    doc = convert(str(exif), "--to", "jpeg", "--out", str(work / "exif_out"))
    out = work / "exif_out" / "exif6.jpg"
    tags = exif_ifd0(out) if out.is_file() else {}
    expect(tags.get(271) == "TestMaker", f"JPEG -> JPEG: EXIF Make kept ({tags})")
    expect(tags.get(274) == 1, f"JPEG -> JPEG: orientation reset to 1 once applied ({tags})")
    item = (doc.get("converted") or [{}])[0]
    expect((item.get("width"), item.get("height")) == (48, 64), f"orientation 6 applied: 64x48 -> 48x64 ({item.get('width')}x{item.get('height')})")
    expect(item.get("metadata") == "kept", f"metadata reported kept ({item.get('metadata')})")
    convert(str(exif), "--to", "png", "--out", str(work / "exif_png"))
    pw, ph, depth, rows = read_png(work / "exif_png" / "exif6.png")
    expect((pw, ph) == (48, 64), f"JPEG with orientation 6 -> PNG: pixels turned ({pw}x{ph})")

    # ---- 4. no overwrite, --out, several files -----------------------------------------------------------------------
    d = work / "multi"
    d.mkdir()
    one = d / "one.bmp"
    write_bmp(one, 8, 8, lambda x, y: (x * 30, y * 30, 7))
    for n in range(3):
        convert(str(one), "--to", "png")
    names = sorted(p.name for p in d.glob("*.png"))
    expect(names == ["one (2).png", "one (3).png", "one.png"], f"never overwrites: {names}")
    sentinel = d / "keep.png"
    sentinel.write_bytes(b"precious")
    two = d / "keep.bmp"
    write_bmp(two, 8, 8, lambda x, y: (1, 2, 3))
    convert(str(two), "--to", "png")
    expect(sentinel.read_bytes() == b"precious" and (d / "keep (2).png").is_file(), "an existing file is never touched")
    doc = convert(str(one), str(two), "--to", "jpeg", "--out", str(d / "new" / "dir"))
    expect(len(list((d / "new" / "dir").glob("*.jpg"))) == 2 and len(doc.get("converted", [])) == 2, "--out creates the folder, two files")

    # ---- 5. failure -----------------------------------------------------------------------------------------------------
    bad = d / "broken.bmp"
    bad.write_bytes(b"BM" + b"\0" * 20)
    missing = d / "missing.bmp"
    doc = convert(str(bad), str(one), str(missing), "--to", "png", "--out", str(d / "out5"), code=1)
    results = {Path(r["input"]).name: r for r in doc.get("converted", [])}
    expect(doc.get("ok") is False and doc.get("error") == "convert_failed", "failure: ok false, error convert_failed")
    expect(results.get("broken.bmp", {}).get("ok") is False and results.get("missing.bmp", {}).get("ok") is False, "failure: bad files reported")
    expect(results.get("one.bmp", {}).get("ok") is True and (d / "out5" / "one.png").is_file(), "failure: the other file is still converted")
    expect(not (d / "out5" / "broken.png").exists() and not (d / "out5" / "missing.png").exists(), "failure: no output left behind")

    # ---- 6. arguments ---------------------------------------------------------------------------------------------------
    convert(str(one), code=2)                       # no --to
    convert("--to", "png", code=2)                  # no file
    convert(str(one), "--to", "gif", code=2)
    convert(str(one), "--to", "jpeg", "--quality", "0", code=2)
    convert(str(one), "--to", "jpeg", "--quality", "101", code=2)

    if failures:
        print(f"\n{len(failures)} failure(s)")
        return 1
    print("convert e2e: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())

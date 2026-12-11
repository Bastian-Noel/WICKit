#!/usr/bin/env python3
"""End-to-end test of the AI and EPS decoders of img_vector.dll, loaded unregistered (omniprobe inproc).

The script writes its own samples with shapes of known colors at known places:
  - AI (PDF-compatible): hand-written PDF with Illustrator XMP metadata (CreatorTool, xmpGImg
    thumbnail: JPEG from make_vector_previews), filled rectangles, 50 % opacity, CropBox smaller than
    the MediaBox, transparent background; a PDF not written by Illustrator must be refused;
  - AI (PostScript, Illustrator 8) and EPS: plain, DOS EPS with a TIFF preview (make_vector_previews),
    "%%BoundingBox: (atend)", EPSI preview, PostScript errors, -dSAFER file access attempts, output on
    PostScript %stdout, an infinite loop (killed at the worker deadline), a huge bounding box.
EPS rendering needs Ghostscript (found like core/external_tools.h does); without it those checks are
skipped with a message. In every case the files are also decoded with OMNICODEC_GHOSTSCRIPT=none:
the embedded preview is then the image, files without preview fail cleanly.
Corrupt and truncated files fail cleanly (exit 2). Samples seed the fuzz corpora (<work>/fuzz_eps,
fuzz_ai, fuzz_parsers).

Usage: python -I test_vector_ps.py <omniprobe.exe> <img_vector.dll> <formats.toml> <make_vector_previews.exe> <work dir>
"""

from __future__ import annotations

import base64
import os
import struct
import subprocess
import sys
import time
import tomllib
import winreg
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pngread import read_png  # noqa: E402

failures: list[str] = []
WORKER_TIMEOUT_S = 10  # kWorkerTimeoutMs in worker_client.h


def expect(cond: bool, message: str) -> None:
    if not cond:
        failures.append(message)
        print(f"FAILED: {message}")


def find_ghostscript() -> str | None:
    """Same search as core/external_tools.cpp (environment, then registry)."""
    env = os.environ.get("OMNICODEC_GHOSTSCRIPT")
    if env:
        return None if env.lower() == "none" or not Path(env).is_file() else env
    for hive in (winreg.HKEY_CURRENT_USER, winreg.HKEY_LOCAL_MACHINE):
        try:
            with winreg.OpenKey(hive, r"Software\GPL Ghostscript", 0, winreg.KEY_READ | winreg.KEY_WOW64_64KEY) as root:
                versions = [winreg.EnumKey(root, i) for i in range(winreg.QueryInfoKey(root)[0])]
                versions.sort(key=lambda v: [int(p) for p in v.split(".") if p.isdigit()], reverse=True)
                for v in versions:
                    if not v.split(".")[0].isdigit() or int(v.split(".")[0]) < 10:
                        continue
                    with winreg.OpenKey(root, v) as key:
                        exe = Path(winreg.QueryValueEx(key, "GS_DLL")[0]).parent / "gswin64c.exe"
                        if exe.is_file():
                            return str(exe)
        except OSError:
            pass
    return None


# ------------------------------------------------------------------------------------------ PDF

def xmp(thumb_jpeg: bytes | None, creator: str = "Adobe Illustrator 28.0 (Windows)") -> bytes:
    thumb = ""
    if thumb_jpeg is not None:
        b64 = base64.b64encode(thumb_jpeg).decode()
        # Illustrator wraps the base64 text with &#xA; character references.
        wrapped = "&#xA;".join(b64[i:i + 76] for i in range(0, len(b64), 76))
        thumb = ('<xmp:Thumbnails><rdf:Alt><rdf:li rdf:parseType="Resource"><xmpGImg:width>32</xmpGImg:width>'
                 '<xmpGImg:height>16</xmpGImg:height><xmpGImg:format>JPEG</xmpGImg:format>'
                 f'<xmpGImg:image>{wrapped}</xmpGImg:image></rdf:li></rdf:Alt></xmp:Thumbnails>')
    return ('<?xpacket begin="\ufeff" id="W5M0MpCehiHzreSzNTczkc9d"?>\n'
            '<x:xmpmeta xmlns:x="adobe:ns:meta/"><rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">'
            '<rdf:Description rdf:about="" xmlns:xmp="http://ns.adobe.com/xap/1.0/" '
            'xmlns:xmpGImg="http://ns.adobe.com/xap/1.0/g/img/">'
            f'<xmp:CreatorTool>{creator}</xmp:CreatorTool>{thumb}</rdf:Description></rdf:RDF></x:xmpmeta>\n'
            '<?xpacket end="w"?>').encode("utf-8")


def pdf(content: str, media: str, crop: str | None = None, metadata: bytes | None = None) -> bytes:
    page = f"<< /Type /Page /Parent 2 0 R /MediaBox [{media}] "
    if crop:
        page += f"/CropBox [{crop}] "
    page += "/Contents 4 0 R /Resources << /ExtGState << /G1 5 0 R >> >> >>"
    catalog = "<< /Type /Catalog /Pages 2 0 R" + (" /Metadata 6 0 R" if metadata else "") + " >>"
    body = content.encode()
    objects = [catalog.encode(), b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>", page.encode(),
               b"<< /Length %d >>\nstream\n" % len(body) + body + b"\nendstream",
               b"<< /Type /ExtGState /ca 0.5 /CA 0.5 >>"]
    if metadata:
        objects.append(b"<< /Type /Metadata /Subtype /XML /Length %d >>\nstream\n" % len(metadata) + metadata
                       + b"\nendstream")
    out = b"%PDF-1.6\n%\xe2\xe3\xcf\xd3\n"
    offsets = []
    for i, obj in enumerate(objects, 1):
        offsets.append(len(out))
        out += b"%d 0 obj\n" % i + obj + b"\nendobj\n"
    xref = len(out)
    out += b"xref\n0 %d\n0000000000 65535 f \n" % (len(objects) + 1)
    for off in offsets:
        out += b"%010d 00000 n \n" % off
    out += b"trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n" % (len(objects) + 1, xref)
    return out


# ------------------------------------------------------------------------------------------ EPS

def dos_eps(ps: bytes, tiff: bytes | None) -> bytes:
    tiff = tiff or b""
    ps_off = 30
    tiff_off = ps_off + len(ps) if tiff else 0
    header = struct.pack("<IIIIIIIH", 0xC6D3D0C5, ps_off, len(ps), 0, 0, tiff_off, len(tiff), 0xFFFF)
    return header + ps + tiff


EPS_BOX = "%%BoundingBox: 10 20 82 56"
TWO_SQUARES = "1 0 0 setrgbcolor 10 20 36 36 rectfill 0 0 1 setrgbcolor 46 20 36 36 rectfill"


def eps(body: str, box: str = EPS_BOX, extra_header: str = "", trailer: str = "") -> bytes:
    return (f"%!PS-Adobe-3.0 EPSF-3.0\n{box}\n%%Creator: OmniCodec test\n{extra_header}%%EndComments\n"
            f"{body}\nshowpage\n{trailer}%%EOF\n").encode()


RED = (255, 0, 0, 255)
BLUE = (0, 0, 255, 255)
GREEN = (0, 255, 0, 255)
CLEAR = (0, 0, 0, 0)


def main() -> int:
    exe, dll, formats_toml, previews, work = (Path(a) for a in sys.argv[1:6])
    work.mkdir(parents=True, exist_ok=True)
    folder = work / "samples"
    folder.mkdir(exist_ok=True)
    corpora = {k: work / f"fuzz_{k}" for k in ("eps", "ai", "parsers")}
    for c in corpora.values():
        c.mkdir(exist_ok=True)
    clsid = {f["id"]: f["clsid"] for f in tomllib.loads(formats_toml.read_text(encoding="utf-8"))["format"]
             if "clsid" in f}
    gs = find_ghostscript()
    print(f"note: Ghostscript: {gs or 'not found: EPS and PostScript AI rendering checks are SKIPPED'}")

    def make_preview(kind: str, w: int, h: int, rgb: str) -> bytes:
        path = folder / f"preview_{w}x{h}_{rgb}.{kind}"
        res = subprocess.run([str(previews), kind, str(path), str(w), str(h), rgb], capture_output=True, text=True,
                             timeout=60)
        expect(res.returncode == 0, f"make_vector_previews {kind}: {res.stderr}")
        return path.read_bytes()

    jpeg = make_preview("jpeg", 32, 16, "00FF00")
    tiff = make_preview("tiff", 20, 10, "00FF00")

    def probe(path: Path, fmt: str, out: Path | None = None, no_gs: bool = False,
              system: bool = False) -> tuple[subprocess.CompletedProcess[str], float]:
        args = [str(exe), str(path)]
        if not system:
            args += ["--dll", str(dll), "--clsid", clsid[fmt]]
        if out:
            out.unlink(missing_ok=True)
            args += ["--out", str(out)]
        env = dict(os.environ)
        if no_gs:
            env["OMNICODEC_GHOSTSCRIPT"] = "none"
        start = time.perf_counter()
        res = subprocess.run(args, capture_output=True, text=True, encoding="utf-8", timeout=120, env=env)
        elapsed = time.perf_counter() - start
        mode = "system" if system else ("inproc, no Ghostscript" if no_gs else "inproc")
        print(f"$ omniprobe {path.name} ({mode}) -> exit {res.returncode} in {elapsed:.2f} s")
        print(res.stdout + res.stderr)
        return res, elapsed

    def check_image(name: str, res, out: Path, size, pixels) -> None:
        expect(res.returncode == 0, f"{name}: exit 0")
        expect("capability    : 0x2 all-images" in res.stdout, f"{name}: QueryCapability accepts the file")
        expect("pixel format  : 32bpp BGRA (" in res.stdout, f"{name}: 32bppBGRA")
        if not out.exists():
            expect(False, f"{name}: PNG written")
            return
        w, h, _, rows = read_png(out)
        expect((w, h) == size, f"{name}: size {w}x{h}, expected {size}")
        for x, y, want, tol in pixels:
            if y >= h or x >= w:
                expect(False, f"{name}: pixel ({x},{y}) outside the image")
                continue
            got = rows[y][x]
            ok = got[3] == 0 if want[3] == 0 else all(abs(g - e) <= tol for g, e in zip(got, want))
            expect(ok, f"{name}: pixel ({x},{y}) = {got}, expected {want} (tolerance {tol})")

    # ---------------------------------------------------------------- AI, PDF-compatible (PDFium)
    meta = xmp(jpeg)
    ai_cases = [
        # 72 x 36 pt -> 96 x 48 px: opaque red left, 50 % blue right.
        {"name": "ai_rect.ai", "size": (96, 48), "thumb": "32x16",
         "data": pdf("1 0 0 rg 0 0 36 36 re f /G1 gs 0 0 1 rg 36 0 36 36 re f", "0 0 72 36", metadata=meta),
         "pixels": [(24, 24, RED, 0), (72, 24, (0, 0, 255, 128), 2)]},
        # CropBox: only [36 36 108 108] of a 144 pt page; red left half of the crop, green elsewhere.
        {"name": "ai_cropbox.ai", "size": (96, 96), "thumb": "32x16",
         "data": pdf("0 1 0 rg 0 0 144 144 re f 1 0 0 rg 36 36 36 72 re f", "0 0 144 144", "36 36 108 108", meta),
         "pixels": [(20, 48, RED, 0), (76, 48, GREEN, 0), (1, 1, RED, 0), (94, 94, GREEN, 0)]},
        # Transparent background where nothing is drawn; no thumbnail in the XMP.
        {"name": "ai_partial.ai", "size": (96, 96), "thumb": None,
         "data": pdf("0 0 1 rg 0 0 36 36 re f", "0 0 72 72", metadata=xmp(None)),
         "pixels": [(24, 72, BLUE, 0), (72, 24, CLEAR, 0), (72, 72, CLEAR, 0)]},
        # Marker in the document information only (no XMP): still an Illustrator file.
        {"name": "ai_info_only.ai", "size": (96, 96), "thumb": None,
         "data": pdf("0 1 0 rg 0 0 72 72 re f", "0 0 72 72") + b"% Creator: Adobe Illustrator 10.0\n",
         "pixels": [(48, 48, GREEN, 0)]},
    ]
    for case in ai_cases:
        name = case["name"]
        src = folder / name
        src.write_bytes(case["data"])
        (corpora["ai"] / name).write_bytes(case["data"])
        (corpora["parsers"] / name).write_bytes(case["data"])
        for no_gs in (False, True):  # PDFium does not depend on Ghostscript
            out = work / f"{name}{'.nogs' if no_gs else ''}.png"
            res, _ = probe(src, "ai", out, no_gs=no_gs)
            check_image(name, res, out, case["size"], case["pixels"])
            want = f"thumbnail     : {case['thumb']}" if case["thumb"] else "thumbnail     : none"
            expect(want in res.stdout, f"{name}: {want}")

    # ---------------------------------------------------------------- EPS and PostScript AI
    marker = work / "safer_written.txt"
    marker.unlink(missing_ok=True)
    win_ini = (Path(os.environ.get("SystemRoot", r"C:\Windows")) / "win.ini").as_posix()
    plain = eps(TWO_SQUARES)
    two = [(24, 24, RED, 0), (72, 24, BLUE, 0)]
    ps_cases = [
        {"name": "eps_plain.eps", "fmt": "eps", "data": plain, "size": (96, 48), "pixels": two,
         "no_gs": None, "thumb": None},
        {"name": "eps_partial.eps", "fmt": "eps", "data": eps("1 0 0 setrgbcolor 10 20 36 36 rectfill"),
         "size": (96, 48), "pixels": [(24, 24, RED, 0), (72, 24, CLEAR, 0)], "no_gs": None, "thumb": None},
        {"name": "eps_dos_tiff.eps", "fmt": "eps", "data": dos_eps(plain, tiff), "size": (96, 48), "pixels": two,
         "no_gs": ((20, 10), [(10, 5, GREEN, 2)]), "thumb": "20x10"},
        {"name": "eps_atend.eps", "fmt": "eps", "size": (96, 48), "pixels": two, "no_gs": None, "thumb": None,
         "data": eps(TWO_SQUARES, box="%%BoundingBox: (atend)", trailer="%%Trailer\n" + EPS_BOX + "\n")},
        {"name": "eps_epsi.epsi", "fmt": "eps", "size": (96, 48), "pixels": two, "thumb": "8x2",
         "data": eps(TWO_SQUARES, extra_header="%%BeginPreview: 8 2 1 2\n% F0\n% 0F\n%%EndPreview\n"),
         "no_gs": ((8, 2), [(0, 0, (0, 0, 0, 255), 0), (7, 0, (255, 255, 255, 255), 0)])},
        # An error in the drawing keeps what was drawn before it.
        {"name": "eps_error.eps", "fmt": "eps", "size": (96, 48), "pixels": [(24, 24, RED, 0)], "no_gs": None,
         "thumb": None, "data": eps("1 0 0 setrgbcolor 10 20 36 36 rectfill omni_undefined_operator")},
        # -dSAFER: reading another file and writing a file are refused (red = refused).
        {"name": "eps_safer.eps", "fmt": "eps", "size": (96, 48), "pixels": [(24, 24, RED, 0), (72, 24, RED, 0)],
         "no_gs": None, "thumb": None,
         "data": eps(f"{{ ({win_ini}) (r) file pop 0 1 0 setrgbcolor }} stopped {{ 1 0 0 setrgbcolor }} if "
                     f"{{ ({marker.as_posix()}) (w) file closefile }} stopped pop 10 20 72 36 rectfill")},
        # PostScript output on %stdout must not corrupt the image (-sstdout=%stderr).
        {"name": "eps_print.eps", "fmt": "eps", "size": (96, 48), "pixels": two, "no_gs": None, "thumb": None,
         "data": eps("(\\211PNG junk printed on stdout) print flush " + TWO_SQUARES)},
        # Long side capped at 4096 pixels.
        {"name": "eps_huge.eps", "fmt": "eps", "size": (4096, 2048), "no_gs": None, "thumb": None,
         "data": eps("0 1 0 setrgbcolor 0 0 100000 50000 rectfill", box="%%BoundingBox: 0 0 100000 50000"),
         "pixels": [(2048, 1024, GREEN, 0)]},
        # PostScript Illustrator 8 file through the AI decoder.
        {"name": "ai_ps.ai", "fmt": "ai", "size": (96, 48), "pixels": [(48, 24, GREEN, 0)], "no_gs": None,
         "thumb": None,
         "data": b"%!PS-Adobe-3.0\n%%Creator: Adobe Illustrator(R) 8.0\n%%BoundingBox: 0 0 72 36\n%%EndComments\n"
                 b"0 1 0 setrgbcolor 0 0 72 36 rectfill\n%%EOF\n"},
    ]
    for case in ps_cases:
        name, fmt = case["name"], case["fmt"]
        src = folder / name
        src.write_bytes(case["data"])
        if len(case["data"]) <= 65536:
            (corpora[fmt] / name).write_bytes(case["data"])
            (corpora["parsers"] / name).write_bytes(case["data"])
        if gs:
            out = work / f"{name}.png"
            res, _ = probe(src, fmt, out)
            check_image(name, res, out, case["size"], case["pixels"])
            if case["thumb"]:
                expect(f"thumbnail     : {case['thumb']}" in res.stdout, f"{name}: thumbnail {case['thumb']}")
        # Without Ghostscript: the preview, or a clean failure.
        out = work / f"{name}.nogs.png"
        res, _ = probe(src, fmt, out, no_gs=True)
        if case["no_gs"]:
            size, pixels = case["no_gs"]
            check_image(f"{name} (no Ghostscript)", res, out, size, pixels)
        else:
            expect(res.returncode == 2, f"{name} (no Ghostscript): fails cleanly with exit 2")
    expect(not marker.exists(), "-dSAFER: the EPS could not write a file")

    # Infinite loop: killed at the worker deadline (kWorkerTimeoutMs), the probe fails cleanly.
    hang = folder / "eps_hang.eps"
    hang.write_bytes(eps("{ } loop"))
    if gs:
        res, elapsed = probe(hang, "eps", work / "eps_hang.png")
        expect(res.returncode == 2, "eps_hang.eps: fails with exit 2")
        expect(WORKER_TIMEOUT_S - 1 <= elapsed < WORKER_TIMEOUT_S + 5,
               f"eps_hang.eps: stopped at the deadline ({elapsed:.1f} s, limit {WORKER_TIMEOUT_S} s)")
        left = subprocess.run(["tasklist", "/FI", "IMAGENAME eq gswin64c.exe", "/NH"], capture_output=True, text=True)
        print(left.stdout)
    else:
        print("SKIPPED: eps_hang.eps (no Ghostscript; the timeout is covered by vector.ps.unit with a fake)")

    # What Windows does on its own (our DLL is not registered).
    res, _ = probe(folder / "eps_plain.eps", "eps", system=True)
    print(f"note: Windows decodes EPS through WIC: {res.returncode == 0}")
    res, _ = probe(folder / "ai_rect.ai", "ai", system=True)
    print(f"note: Windows decodes AI through WIC: {res.returncode == 0}")

    # ---------------------------------------------------------------- invalid files
    rect = (folder / "ai_rect.ai").read_bytes()
    dos = (folder / "eps_dos_tiff.eps").read_bytes()
    bad = [
        ("not_illustrator.ai", "ai", pdf("0 0 1 rg 0 0 72 72 re f", "0 0 72 72", metadata=xmp(None, "Inkscape")), (2,)),
        ("ai_head.ai", "ai", rect[:16], (2,)),
        ("ai_half.ai", "ai", rect[: len(rect) // 2], (0, 2)),  # PDFium may rebuild a damaged file
        ("ai_empty_pages.ai", "ai", rect.replace(b"/Count 1", b"/Count 0").replace(b"/Kids [3 0 R]", b"/Kids []"),
         (2,)),
        ("ai_zero_box.ai", "ai", pdf("", "0 0 0 0", metadata=xmp(None)), (0, 2)),
        ("ps_not_illustrator.ai", "ai", b"%!PS-Adobe-3.0\n%%Creator: dvips\n%%BoundingBox: 0 0 10 10\n", (2,)),
        ("junk.ai", "ai", b"%PDF-1.7\n" + bytes(range(256)) * 4 + b"Adobe Illustrator", (2,)),
        ("not_eps.eps", "eps", b"%!PS-Adobe-3.0\n%%BoundingBox: 0 0 10 10\nshowpage\n", (2,)),
        ("dos_head.eps", "eps", dos[:16], (2,)),
        ("dos_bad_offsets.eps", "eps", struct.pack("<IIIIIIIH", 0xC6D3D0C5, 30, 0x7FFFFFFF, 0, 0, 0, 0, 0xFFFF)
         + plain, (2,)),
        ("dos_truncated_tiff.eps", "eps", dos[: len(dos) - 20], (0, 2)),  # preview dropped, PostScript intact
        ("dos_bad_tiff.eps", "eps", dos_eps(plain, b"II*\x00" + bytes(64)), (0, 2)),
        ("eps_no_box.eps", "eps", b"%!PS-Adobe-3.0 EPSF-3.0\n%%EndComments\n0 0 10 10 rectfill\n", (2,)),
        ("empty.eps", "eps", b"", (2,)),
    ]
    for name, fmt, data, codes in bad:
        src = work / name
        src.write_bytes(data)
        (corpora[fmt] / name).write_bytes(data)
        (corpora["parsers"] / name).write_bytes(data)
        res, _ = probe(src, fmt, work / (name + ".png"))
        expect(res.returncode in codes, f"{name}: exit {res.returncode}, expected one of {codes}")
        res, _ = probe(src, fmt, work / (name + ".nogs.png"), no_gs=True)
        expect(res.returncode in codes + (2,), f"{name} (no Ghostscript): exit {res.returncode}")

    print(f"{len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

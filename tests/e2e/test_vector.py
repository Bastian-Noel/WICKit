#!/usr/bin/env python3
"""End-to-end test of the SVG/SVGZ decoder of img_vector.dll, loaded unregistered (wickitprobe inproc).

The test writes its own samples (SVG text, gzip for SVGZ) with shapes of known colors at known
pixels, then checks the PNG wickitprobe writes (tolerance for antialiasing). It also checks that:
  - external resources are never read: <image> pointing to an existing file (relative, absolute,
    file: URL) renders nothing, and nothing connects to a local HTTP server named by <image>,
    <use>, <feImage> or a CSS @import;
  - huge declared sizes are scaled down to 4096 pixels on the long side;
  - corrupt, truncated, non-SVG and oversized (gzip bomb) files fail cleanly with exit 2.
Every sample seeds the fuzz corpus (<work>/fuzz_svg). The Windows decoder (if any) is reported.

Usage: python -I test_vector.py <wickitprobe.exe> <img_vector.dll> <formats.toml> <work dir>
"""

from __future__ import annotations

import base64
import gzip
import socket
import struct
import subprocess
import sys
import threading
import time
import tomllib
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pngread import read_png  # noqa: E402

failures: list[str] = []
NS = 'xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"'


def expect(cond: bool, message: str) -> None:
    if not cond:
        failures.append(message)
        print(f"FAILED: {message}")


def png_rgb(w: int, h: int, rgb: tuple[int, int, int]) -> bytes:
    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    raw = b"".join(b"\x00" + bytes(rgb) * w for _ in range(h))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


class Listener:
    """Counts TCP connections to a local port (an SVG that fetched a URL would connect)."""

    def __init__(self) -> None:
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(16)
        self.sock.settimeout(0.2)
        self.port = self.sock.getsockname()[1]
        self.connections = 0
        self.stop = False
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self) -> None:
        while not self.stop:
            try:
                conn, _ = self.sock.accept()
                self.connections += 1
                conn.close()
            except OSError:
                pass

    def close(self) -> None:
        self.stop = True
        self.thread.join()
        self.sock.close()


def samples(folder: Path, port: int) -> tuple[list[dict], list[tuple[str, bytes, tuple[int, ...]]]]:
    """Returns (good cases, bad cases). A good case: name, data, size, pixel checks
    [(x, y, (r, g, b, a), tolerance)]. A bad case: (name, data, accepted exit codes)."""
    ext_png = folder / "external.png"
    ext_png.write_bytes(png_rgb(4, 4, (0, 255, 0)))
    data_png = base64.b64encode(png_rgb(4, 4, (0, 255, 0))).decode()

    shapes = (f'<svg {NS} width="40" height="20">'
              '<rect x="0" y="0" width="20" height="20" fill="#ff0000"/>'
              '<rect x="20" y="0" width="20" height="10" fill="#00ff00"/>'
              '<rect x="20" y="10" width="10" height="10" fill="#0000ff" fill-opacity="0.5"/>'
              '<circle cx="10" cy="10" r="5" fill="#ffff00"/>'
              '</svg>').encode()
    shapes_px = [(3, 3, (255, 0, 0, 255), 0), (10, 10, (255, 255, 0, 255), 0), (30, 5, (0, 255, 0, 255), 0),
                 (25, 15, (0, 0, 255, 128), 2), (35, 15, (0, 0, 0, 0), 0)]
    good = [
        {"name": "shapes.svg", "data": shapes, "size": (40, 20), "pixels": shapes_px},
        {"name": "shapes.svgz", "data": gzip.compress(shapes), "size": (40, 20), "pixels": shapes_px},
        {"name": "gradient.svg", "size": (100, 10),
         "data": (f'<svg {NS} width="100" height="10"><defs><linearGradient id="g">'
                  '<stop offset="0" stop-color="#000000"/><stop offset="1" stop-color="#ffffff"/>'
                  '</linearGradient></defs><rect width="100" height="10" fill="url(#g)"/></svg>').encode(),
         "pixels": [(0, 5, (1, 1, 1, 255), 4), (50, 5, (129, 129, 129, 255), 4), (99, 5, (254, 254, 254, 255), 4)]},
        {"name": "viewbox.svg", "size": (64, 32),
         "data": (f'<svg {NS} width="64" height="32" viewBox="0 0 8 4">'
                  '<rect width="4" height="4" fill="#ff0000"/><rect x="4" width="4" height="4" fill="#0000ff"/>'
                  '</svg>').encode(),
         "pixels": [(16, 16, (255, 0, 0, 255), 0), (48, 16, (0, 0, 255, 255), 0), (31, 31, (255, 0, 0, 255), 0),
                    (32, 0, (0, 0, 255, 255), 0)]},
        {"name": "viewbox_only.svg", "size": (30, 10),
         "data": f'<svg {NS} viewBox="0 0 30 10"><rect width="30" height="10" fill="#808080"/></svg>'.encode(),
         "pixels": [(15, 5, (128, 128, 128, 255), 0)]},
        {"name": "bom_doctype.svg", "size": (10, 10),
         "data": ('﻿<?xml version="1.0" encoding="UTF-8"?>\n<!-- comment -->\n'
                  '<!DOCTYPE svg PUBLIC "-//W3C//DTD SVG 1.1//EN" "http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd">\n'
                  f'<svg {NS} width="10" height="10"><rect width="10" height="10" fill="#00ffff"/></svg>').encode(),
         "pixels": [(5, 5, (0, 255, 255, 255), 0)]},
        {"name": "huge.svg", "size": (4096, 2048),
         "data": (f'<svg {NS} width="1000000" height="500000"><rect width="500000" height="500000" fill="#ff0000"/>'
                  '<rect x="500000" width="500000" height="500000" fill="#0000ff"/></svg>').encode(),
         "pixels": [(100, 100, (255, 0, 0, 255), 0), (4000, 2000, (0, 0, 255, 255), 0)]},
        {"name": "embedded_png.svg", "size": (8, 8),
         "data": f'<svg {NS} width="8" height="8"><image width="8" height="8" href="data:image/png;base64,{data_png}"/></svg>'.encode(),
         "pixels": [(4, 4, (0, 255, 0, 255), 2)]},
        {"name": "external.svg", "size": (40, 10),
         "data": (f'<svg {NS} width="40" height="10">'
                  f'<style>@import url(http://127.0.0.1:{port}/style.css);</style>'
                  '<image x="0" width="8" height="10" href="external.png"/>'
                  f'<image x="8" width="8" height="10" xlink:href="{ext_png.resolve()}"/>'
                  f'<image x="16" width="8" height="10" href="{ext_png.resolve().as_uri()}"/>'
                  f'<image x="24" width="8" height="10" href="http://127.0.0.1:{port}/image.png"/>'
                  f'<use href="http://127.0.0.1:{port}/other.svg#shape"/>'
                  '<filter id="f"><feImage href="external.png"/></filter>'
                  '<rect x="32" width="8" height="10" fill="#ff00ff"/></svg>').encode(),
         "pixels": [(4, 5, (0, 0, 0, 0), 0), (12, 5, (0, 0, 0, 0), 0), (20, 5, (0, 0, 0, 0), 0),
                    (28, 5, (0, 0, 0, 0), 0), (36, 5, (255, 0, 255, 255), 0)]},
        {"name": "nested_200.svg", "size": (10, 10),
         "data": (f'<svg {NS} width="10" height="10">' + "<g>" * 200 + '<rect width="10" height="10" fill="#ff0000"/>'
                  + "</g>" * 200 + "</svg>").encode(),
         "pixels": [(5, 5, (255, 0, 0, 255), 0)]},
        {"name": "text.svg", "size": (200, 40), "ink": 200,
         "data": (f'<svg {NS} width="200" height="40"><text x="0" y="32" font-family="Arial" font-size="32" '
                  'fill="#000000">WWWWW</text></svg>').encode(),
         "pixels": []},
    ]

    deep = f'<svg {NS} width="10" height="10">' + "<g>" * 5000 + "</g>" * 5000 + "</svg>"
    laughs = ('<?xml version="1.0"?><!DOCTYPE svg [<!ENTITY a "aaaaaaaaaa">'
              + "".join(f'<!ENTITY {chr(98 + i)} "{("&" + chr(97 + i) + ";") * 10}">' for i in range(8))
              + f']><svg {NS} width="10" height="10"><text>&i;</text></svg>')
    bomb = gzip.compress(b'<svg xmlns="http://www.w3.org/2000/svg" width="1" height="1">' + b" " * (80 * 1024 * 1024)
                         + b"</svg>", compresslevel=9)
    bad = [
        ("broken.svg", f'<svg {NS}><rect></svg>'.encode(), (2,)),
        ("not_svg.svg", b'<?xml version="1.0"?><html><body/></html>', (2,)),
        ("svg_inside_html.svg", b"<html><svg/></html>", (2,)),
        ("zero_size.svg", f'<svg {NS} width="0" height="10"/>'.encode(), (2,)),
        ("negative_size.svg", f'<svg {NS} width="-5" height="10"/>'.encode(), (2,)),
        ("empty.svg", b"", (2,)),
        ("junk.svg", b"<svg" + bytes(range(256)), (2,)),
        ("truncated.svg", shapes[: len(shapes) // 2], (2,)),
        ("truncated.svgz", gzip.compress(shapes)[:30], (2,)),
        ("corrupt.svgz", b"\x1f\x8b\x08\x00" + b"\xff" * 64, (2,)),
        ("gzip_not_svg.svgz", gzip.compress(b"hello world, not an svg"), (2,)),
        ("bomb.svgz", bomb, (2,)),
        ("too_deep.svg", deep.encode(), (2,)),
        ("billion_laughs.svg", laughs.encode(), (0, 2)),
    ]
    return good, bad


def main() -> int:
    exe, dll, formats_toml, work = (Path(a) for a in sys.argv[1:5])
    work.mkdir(parents=True, exist_ok=True)
    folder = work / "samples"
    folder.mkdir(exist_ok=True)
    corpus = work / "fuzz_svg"
    corpus.mkdir(exist_ok=True)
    clsid = {f["id"]: f["clsid"] for f in tomllib.loads(formats_toml.read_text(encoding="utf-8"))["format"]
             if "clsid" in f}["svg"]

    def probe(path: Path, out: Path | None = None, system: bool = False) -> subprocess.CompletedProcess[str]:
        args = [str(exe), str(path)]
        if not system:
            args += ["--dll", str(dll), "--clsid", clsid]
        if out:
            out.unlink(missing_ok=True)
            args += ["--out", str(out)]
        start = time.perf_counter()
        res = subprocess.run(args, capture_output=True, text=True, encoding="utf-8", timeout=120)
        mode = "system" if system else "inproc"
        print(f"$ wickitprobe {path.name} ({mode}) -> exit {res.returncode} in {time.perf_counter() - start:.2f} s")
        print(res.stdout + res.stderr)
        return res

    listener = Listener()
    try:
        good, bad = samples(folder, listener.port)
        for case in good:
            name = case["name"]
            src = folder / name
            src.write_bytes(case["data"])
            if len(case["data"]) <= 16384:
                (corpus / name).write_bytes(case["data"])
            out = work / f"{name}.png"
            res = probe(src, out)
            expect(res.returncode == 0, f"{name}: exit 0")
            expect("capability    : 0x2 all-images" in res.stdout, f"{name}: QueryCapability accepts the file")
            expect("frames        : 1" in res.stdout, f"{name}: 1 frame")
            expect("pixel format  : 32bpp BGRA (" in res.stdout, f"{name}: 32bppBGRA")
            if not out.exists():
                expect(False, f"{name}: PNG written")
                continue
            w, h, depth, rows = read_png(out)
            expect((w, h) == case["size"], f"{name}: size {w}x{h}, expected {case['size']}")
            for x, y, want, tol in case["pixels"]:
                if y >= h or x >= w:
                    expect(False, f"{name}: pixel ({x},{y}) outside the image")
                    continue
                got = rows[y][x]
                if want[3] == 0:
                    ok = got[3] == 0
                else:
                    ok = all(abs(g - e) <= tol for g, e in zip(got, want))
                expect(ok, f"{name}: pixel ({x},{y}) = {got}, expected {want} (tolerance {tol})")
            if "ink" in case:
                ink = sum(1 for row in rows for px in row if px[3] > 128)
                print(f"note: {name}: {ink} inked pixels")
                expect(ink >= case["ink"], f"{name}: text drawn ({ink} inked pixels)")

        # What Windows does with an SVG on its own (our DLL is not registered).
        res = probe(folder / "shapes.svg", work / "shapes.system.png", system=True)
        print(f"note: Windows decodes SVG through WIC: {res.returncode == 0}")

        for name, data, codes in bad:
            src = work / name
            src.write_bytes(data)
            if len(data) <= 16384:
                (corpus / name).write_bytes(data)
            res = probe(src, work / (name + ".png"))
            expect(res.returncode in codes, f"{name}: exit {res.returncode}, expected one of {codes}")
    finally:
        time.sleep(0.3)
        listener.close()
    expect(listener.connections == 0, f"no network access ({listener.connections} connection(s) to the local server)")

    print(f"{len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Builds the multi-size .ico files of the icon pack from the PNG logos in assets/icons/source/.

    python tools/make-icons.py [--sheet contact-sheet.png]

Every logo is cropped to its visible content, scaled to fit a transparent square (no distortion,
a small margin) and written as assets/icons/ico/<name>.ico with the frames 16, 20, 24, 32, 40,
48, 64 and 256 (PNG-compressed frames, supported since Windows Vista). Small frames are
downscaled in steps from the large master and lightly sharpened so that 16 and 32 px stay crisp.
Logos of formats that Windows already handles (jpeg, png) are skipped.
Needs Pillow. The generated .ico files are committed: the build does not run this script.
"""
import argparse
import io
import struct
import sys
from pathlib import Path

from PIL import Image, ImageFilter

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / "assets" / "icons" / "source"
OUT = ROOT / "assets" / "icons" / "ico"
SIZES = (16, 20, 24, 32, 40, 48, 64, 256)
SKIP = {"jpeg", "png"}  # Windows already shows its own icon
MASTER = 512


def square_master(path: Path) -> Image.Image:
    im = Image.open(path).convert("RGBA")
    im = im.crop(im.getbbox())
    w, h = im.size
    inner = MASTER - 2 * 12  # small transparent margin
    scale = inner / max(w, h)
    im = im.resize((max(1, round(w * scale)), max(1, round(h * scale))), Image.LANCZOS)
    canvas = Image.new("RGBA", (MASTER, MASTER), (0, 0, 0, 0))
    canvas.paste(im, ((MASTER - im.width) // 2, (MASTER - im.height) // 2), im)
    return canvas


def frame(master: Image.Image, size: int) -> Image.Image:
    im = master
    # Halve while far above the target (keeps detail), then one final Lanczos step.
    while im.width >= size * 4:
        im = im.resize((im.width // 2, im.height // 2), Image.LANCZOS)
    im = im.resize((size, size), Image.LANCZOS)
    if size <= 48:
        # Premultiplied sharpening avoids dark fringes on the transparent edge.
        amount = 90 if size <= 32 else 60
        im = im.filter(ImageFilter.UnsharpMask(radius=0.6, percent=amount, threshold=0))
    return im


def write_ico(path: Path, frames: list[Image.Image]) -> None:
    blobs = []
    for f in frames:
        buf = io.BytesIO()
        f.save(buf, "PNG", optimize=True)
        blobs.append(buf.getvalue())
    out = bytearray(struct.pack("<HHH", 0, 1, len(frames)))
    offset = 6 + 16 * len(frames)
    for f, blob in zip(frames, blobs):
        wh = 0 if f.width >= 256 else f.width
        out += struct.pack("<BBBBHHII", wh, wh, 0, 0, 1, 32, len(blob), offset)
        offset += len(blob)
    for blob in blobs:
        out += blob
    path.write_bytes(bytes(out))


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--sheet", help="also write a contact sheet PNG (16/32/48/256 px on light and dark)")
    args = ap.parse_args()
    logos = sorted(p for p in SOURCE.glob("*/*.png") if p.stem not in SKIP)
    OUT.mkdir(parents=True, exist_ok=True)
    keep = set()
    for p in logos:
        master = square_master(p)
        frames = [frame(master, s) for s in SIZES]
        write_ico(OUT / f"{p.stem}.ico", frames)
        keep.add(p.stem)
    for stale in OUT.glob("*.ico"):
        if stale.stem not in keep:
            stale.unlink()
    print(f"{len(keep)} icons written to {OUT}")
    if args.sheet:
        show = (16, 32, 48, 256)
        cell = 56
        rows = len(keep)
        names = sorted(keep)
        for bg in ((255, 255, 255, 255), (32, 32, 32, 255)):
            pass
        w = 70 + sum(s + 8 for s in show[:3]) + 256 + 20
        sheet = Image.new("RGBA", (2 * w, 270 * ((rows + 1) // 2)), (255, 255, 255, 255))
        for i, n in enumerate(names):
            col, row = divmod(i, (rows + 1) // 2)
            x0, y0 = col * w, row * 270
            ico = Image.open(OUT / f"{n}.ico")
            x = x0 + 4
            for s in show:
                ico.size = (s, s)
                f = ico.copy().convert("RGBA")
                bg = (240, 240, 240, 255) if s != 16 else (32, 32, 32, 255)
                sheet.paste(Image.new("RGBA", (s, s), bg), (x, y0 + 4))
                sheet.alpha_composite(f, (x, y0 + 4))
                x += s + 8
            from PIL import ImageDraw
            ImageDraw.Draw(sheet).text((x0 + 4, y0 + 262 - 12), n, fill=(0, 0, 0, 255))
        sheet.convert("RGB").save(args.sheet)
    return 0


if __name__ == "__main__":
    sys.exit(main())

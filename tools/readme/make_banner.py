"""Draws the README / wiki banner (assets/readme/banner.png).

A gradient panel with the title, and format cards that overflow the panel to the left and the bottom onto the
transparent background. The title font is not in the repository (commercial licence): pass its path.

Usage: python tools/readme/make_banner.py --title-font <path to Varial Two Ultra .ttf/.woff2>
Needs Pillow (and fontTools + brotli for a .woff2 font).
"""
import argparse
import tempfile
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = Path(__file__).resolve().parents[2]
ICONS = ROOT / "assets" / "icons" / "source"
LOGO = ROOT / "assets" / "branding" / "wickit-logo.png"
OUT = ROOT / "assets" / "readme" / "banner.png"
UI_BOLD = r"C:\Windows\Fonts\segoeuib.ttf"
UI_SEMI = r"C:\Windows\Fonts\seguisb.ttf"

W, H = 1800, 660
PANEL = (300, 24, W - 24, 500)          # left, top, right, bottom
STOPS = [(0.0, (8, 214, 255)), (0.45, (10, 86, 255)), (1.0, (122, 0, 255))]
CARDS = [  # icon, label, centre x, centre y, angle
    ("appareil/raw.png", "RAW", 128, 318, -10),
    ("fichier/jxl.png", "JXL", 300, 392, -3),
    ("appareil/heic.png", "HEIC", 472, 448, 4),
    ("pile/psd.png", "PSD", 644, 486, 11),
]
CARD = (200, 262)
TEXT_X = 800           # title and subtitle, in canvas coordinates


def font_path(p: str) -> str:
    if p.lower().endswith(".woff2"):
        from fontTools.ttLib import TTFont
        f = TTFont(p)
        f.flavor = None
        out = Path(tempfile.gettempdir()) / (Path(p).stem + ".ttf")
        f.save(out)
        return str(out)
    return p


def count_formats() -> int:
    import tomllib
    with open(ROOT / "formats.toml", "rb") as f:
        return sum(1 for x in tomllib.load(f)["format"] if x["kind"] == "picture")


def gradient(size, stops, diagonal=True):
    w, h = size
    g = Image.new("RGB", (256, 1))
    for i in range(256):
        t = i / 255
        for (t0, c0), (t1, c1) in zip(stops, stops[1:]):
            if t0 <= t <= t1:
                u = (t - t0) / (t1 - t0)
                g.putpixel((i, 0), tuple(int(c0[k] + (c1[k] - c0[k]) * u) for k in range(3)))
                break
    if not diagonal:
        return g.resize((w, h))
    import numpy as np
    lut = np.asarray(g)[0]
    yy, xx = np.mgrid[0:h, 0:w]
    t = (xx / max(w - 1, 1)) * 0.75 + (yy / max(h - 1, 1)) * 0.25
    return Image.fromarray(lut[(t * 255).astype(np.int32)].astype(np.uint8), "RGB")


def rounded_mask(size, radius):
    m = Image.new("L", size, 0)
    ImageDraw.Draw(m).rounded_rectangle([0, 0, size[0] - 1, size[1] - 1], radius=radius, fill=255)
    return m


def shadow(layer, offset=(0, 18), blur=22, opacity=110):
    a = layer.getchannel("A").point(lambda v: v * opacity // 255)
    s = Image.new("RGBA", layer.size, (8, 6, 40, 0))
    s.putalpha(a)
    s = s.filter(ImageFilter.GaussianBlur(blur))
    out = Image.new("RGBA", layer.size, (0, 0, 0, 0))
    out.alpha_composite(s, offset)
    return out


def panel(title_font):
    l, t, r, b = PANEL
    w, h = r - l, b - t
    p = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    g = gradient((w, h), STOPS).convert("RGBA")
    deco = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(deco)
    # Pixel squares drifting off the right edge, as in the logo.
    for i, (x, y, s, a) in enumerate([(w - 150, 40, 70, 60), (w - 70, 120, 46, 45), (w - 210, 150, 40, 40),
                                      (w - 120, 230, 58, 35), (w - 60, 330, 36, 30), (w - 250, 300, 30, 25)]):
        d.rounded_rectangle([x, y, x + s, y + s], radius=s // 4, fill=(255, 255, 255, a))
    g.alpha_composite(deco)
    g.putalpha(rounded_mask((w, h), 56))
    p.alpha_composite(g)
    d = ImageDraw.Draw(p)
    x0 = TEXT_X - PANEL[0]
    big = ImageFont.truetype(title_font, 210)
    d.text((x0, 18), "WICKIT", font=big, fill=(255, 255, 255, 255))
    sub = ImageFont.truetype(UI_BOLD, 46)
    d.text((x0 + 6, 248), "Every image format, native in Windows", font=sub, fill=(255, 255, 255, 255))
    small = ImageFont.truetype(UI_SEMI, 29)
    d.text((x0 + 8, 316), "Thumbnails · previews · metadata · any WIC app", font=small, fill=(225, 240, 255, 255))
    # Chips.
    chip = ImageFont.truetype(UI_BOLD, 24)
    x, y = x0 + 6, 380
    for text in (f"{count_formats()} IMAGE FORMATS", "FREE & OPEN SOURCE"):
        tw = d.textlength(text, font=chip)
        d.rounded_rectangle([x, y, x + tw + 36, y + 46], radius=23, fill=(255, 255, 255, 46),
                            outline=(255, 255, 255, 120), width=2)
        d.text((x + 18, y + 8), text, font=chip, fill=(255, 255, 255, 255))
        x += tw + 52
    return p


def card(icon_rel, label, title_font):
    cw, ch = CARD
    c = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))
    bg = gradient((cw, ch), [(0.0, (30, 34, 70)), (1.0, (12, 14, 34))]).convert("RGBA")
    bg.putalpha(rounded_mask((cw, ch), 26))
    c.alpha_composite(bg)
    d = ImageDraw.Draw(c)
    d.rounded_rectangle([0, 0, cw - 1, ch - 1], radius=26, outline=(255, 255, 255, 255), width=7)
    icon = Image.open(ICONS / icon_rel).convert("RGBA")
    icon.thumbnail((150, 150), Image.LANCZOS)
    c.alpha_composite(icon, ((cw - icon.width) // 2, 26 + (150 - icon.height) // 2))
    size = 60
    while True:
        f = ImageFont.truetype(title_font, size)
        tw = d.textlength("." + label, font=f)
        if tw <= cw - 36 or size <= 20:
            break
        size -= 2
    d.text(((cw - tw) / 2, 186 + (60 - size) * 0.6), "." + label, font=f, fill=(255, 255, 255, 255))
    return c


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--title-font", required=True)
    args = ap.parse_args()
    tf = font_path(args.title_font)
    img = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    p = panel(tf)
    layer = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    layer.alpha_composite(p, PANEL[:2])
    img.alpha_composite(shadow(layer, (0, 14), 20, 70))
    img.alpha_composite(layer)
    for icon_rel, label, cx, cy, angle in CARDS:
        c = card(icon_rel, label, tf).rotate(angle, resample=Image.BICUBIC, expand=True)
        cl = Image.new("RGBA", (W, H), (0, 0, 0, 0))
        cl.alpha_composite(c, (cx - c.width // 2, cy - c.height // 2))
        img.alpha_composite(shadow(cl))
        img.alpha_composite(cl)
    OUT.parent.mkdir(parents=True, exist_ok=True)
    img.save(OUT, optimize=True)
    print(OUT)


if __name__ == "__main__":
    main()

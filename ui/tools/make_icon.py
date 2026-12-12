"""Builds the WICKit app icon (ui/src/WICKit.App/Assets/WICKit.ico) from the logo artwork.

Source: assets/branding/wickit-logo-source.webp (the author's artwork, transparent background). Isolated specks
are dropped, the logo is cropped, centred on a transparent square, and written as:
  - assets/branding/wickit-logo.png (1024 x 1024, transparent), for the README and documents;
  - Assets/WICKit.ico with the sizes Windows uses (16 to 256 px).

Usage: python ui/tools/make_icon.py   (needs Pillow and numpy; the outputs are committed, so this only runs to
change the logo)
"""
from pathlib import Path

import numpy as np
from PIL import Image, ImageFilter

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "assets" / "branding" / "wickit-logo-source.webp"
PNG_OUT = ROOT / "assets" / "branding" / "wickit-logo.png"
ICO_OUT = ROOT / "ui" / "src" / "WICKit.App" / "Assets" / "WICKit.ico"
ICO_SIZES = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]
def clean(img: Image.Image) -> Image.Image:
    """The artwork is already on a transparent background; drop the few isolated specks around it."""
    img = img.convert("RGBA")
    a = np.asarray(img).copy()
    mask = Image.fromarray(((a[..., 3] > 8) * 255).astype(np.uint8))
    # Opening finds the real shapes (specks smaller than 5 px vanish); a wider dilation keeps their soft edges.
    keep = np.asarray(mask.filter(ImageFilter.MinFilter(5)).filter(ImageFilter.MaxFilter(11))) > 0
    a[..., 3] = np.where(keep, a[..., 3], 0)
    return Image.fromarray(a, "RGBA")


def square(logo: Image.Image, size: int = 1024, margin: float = 0.04) -> Image.Image:
    box = logo.getchannel("A").point(lambda v: 255 if v > 8 else 0).getbbox()
    logo = logo.crop(box)
    inner = int(size * (1 - 2 * margin))
    scale = inner / max(logo.size)
    logo = logo.resize((max(1, round(logo.width * scale)), max(1, round(logo.height * scale))), Image.LANCZOS)
    canvas = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    canvas.paste(logo, ((size - logo.width) // 2, (size - logo.height) // 2), logo)
    return canvas


if __name__ == "__main__":
    big = square(clean(Image.open(SOURCE)))
    big.save(PNG_OUT)
    big.save(ICO_OUT, sizes=[(s, s) for s in ICO_SIZES])
    print(PNG_OUT)
    print(ICO_OUT)

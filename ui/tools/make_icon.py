"""Draws the OmniCodec app icon (Assets/OmniCodec.ico): rounded square, diagonal gradient, image ring.

Usage: python ui/tools/make_icon.py   (needs Pillow; the .ico is committed, so this only runs to change it)
"""
from pathlib import Path
from PIL import Image, ImageDraw

SIZE = 256


def draw(size: int = SIZE) -> Image.Image:
    img = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    grad = Image.new("RGBA", (size, size))
    top, bottom = (0, 120, 212), (136, 23, 152)
    px = grad.load()
    for y in range(size):
        for x in range(size):
            t = (x + y) / (2 * (size - 1))
            px[x, y] = tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3)) + (255,)
    mask = Image.new("L", (size, size), 0)
    ImageDraw.Draw(mask).rounded_rectangle([8, 8, size - 9, size - 9], radius=size // 5, fill=255)
    img.paste(grad, (0, 0), mask)
    d = ImageDraw.Draw(img)
    c, r, w = size // 2, size * 0.30, size // 11
    d.ellipse([c - r, c - r, c + r, c + r], outline=(255, 255, 255, 255), width=w)
    # A small "mountain" inside the ring: the picture symbol.
    m = size * 0.16
    d.polygon([(c - m, c + m * 0.8), (c - m * 0.1, c - m * 0.5), (c + m, c + m * 0.8)], fill=(255, 255, 255, 235))
    d.ellipse([c + m * 0.25, c - m * 1.05, c + m * 0.75, c - m * 0.55], fill=(255, 255, 255, 235))
    return img


if __name__ == "__main__":
    out = Path(__file__).resolve().parents[1] / "src" / "OmniCodec.App" / "Assets" / "OmniCodec.ico"
    draw().save(out, sizes=[(16, 16), (20, 20), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
    print(out)

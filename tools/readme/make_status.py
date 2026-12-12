"""Draws the status cards of the README and the wiki (assets/readme/*.svg).

Format counts come from formats.toml; the rest is the STATUS block below: update it with each release.
Usage: python tools/readme/make_status.py
"""
import tomllib
from html import escape
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "assets" / "readme"
FONT = "'Segoe UI', Ubuntu, 'Helvetica Neue', Arial, sans-serif"

# ---- Update with each release -------------------------------------------------------------------------------------
STATUS = {
    "version": "0.3.0",
    "tests": [("C++ tests (full level)", "57"), ("App tests (C#)", "226"), ("Sandbox install checks", "69")],
    "features": [  # label, share done 0..1, note
        ("Image decoding", 1.0, "all image formats"),
        ("Metadata & fast thumbnails", 1.0, "EXIF/XMP, fast reduction, embedded previews"),
        ("App & installer", 0.9, "on-screen checks pending"),
        ("Explorer extras", 1.0, "icons, Convert to PNG/JPEG, property columns"),
        ("Video thumbnails", 0.0, "next milestone"),
    ],
    "milestones": [  # number, title, state: done | partial | planned, note
        (0, "Foundations", "done", "build, core, probe"),
        (1, "First decoders", "done", "legacy, WebP, JXL"),
        (2, "Everyday formats", "done", "HEIC, RAW, EXR"),
        (3, "App & installer", "partial", "app done, video next"),
        (4, "Full coverage", "done", "PSD, SVG, metadata"),
        (5, "Polish", "planned", "encoders, HDR, ARM64"),
    ],
}
MODULE_TITLES = {
    "legacy": "Legacy", "web": "Web", "heif": "HEIF family", "raw": "Camera RAW", "pro": "Pro & HDR",
    "layers": "Layered", "vector": "Vector", "video": "Video", "video_pro": "Pro video",
}
# --------------------------------------------------------------------------------------------------------------------

BG = ("#0f1530", "#1a1446")
ACCENT = ("#08d6ff", "#0a56ff", "#7a00ff")
GREEN, ORANGE, GREY, TEXT, MUTED = "#3ddc97", "#ffb547", "#5b6488", "#ffffff", "#aab4d6"


def frame(w, h, body, title):
    return f"""<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" viewBox="0 0 {w} {h}" role="img" aria-label="{escape(title)}">
<title>{escape(title)}</title>
<defs>
  <linearGradient id="bg" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="{BG[0]}"/><stop offset="1" stop-color="{BG[1]}"/></linearGradient>
  <linearGradient id="ac" x1="0" y1="0" x2="1" y2="0"><stop offset="0" stop-color="{ACCENT[0]}"/><stop offset=".5" stop-color="{ACCENT[1]}"/><stop offset="1" stop-color="{ACCENT[2]}"/></linearGradient>
</defs>
<rect x="1" y="1" width="{w - 2}" height="{h - 2}" rx="18" fill="url(#bg)" stroke="#2c3566" stroke-width="2"/>
<rect x="24" y="1" width="{w - 48}" height="4" rx="2" fill="url(#ac)"/>
<g font-family="{FONT}">
{body}
</g>
</svg>
"""


def text(x, y, s, size=16, fill=TEXT, weight=400, anchor="start"):
    return f'<text x="{x}" y="{y}" font-size="{size}" font-weight="{weight}" fill="{fill}" text-anchor="{anchor}">{escape(s)}</text>'


def formats():
    with open(ROOT / "formats.toml", "rb") as f:
        return tomllib.load(f)["format"]


def status_svg(fmts):
    pics = [f for f in fmts if f["kind"] == "picture"]
    vids = [f for f in fmts if f["kind"] == "video"]
    exts = sum(len(f["extensions"]) for f in pics)
    w, h = 900, 330
    b = [text(32, 50, "Project status", 24, weight=700), text(w - 32, 50, f"v{STATUS['version']}", 18, MUTED, 600, "end")]
    # Ring: image formats.
    cx, cy, r = 120, 170, 70
    b.append(f'<circle cx="{cx}" cy="{cy}" r="{r}" fill="none" stroke="#28305e" stroke-width="14"/>')
    b.append(f'<circle cx="{cx}" cy="{cy}" r="{r}" fill="none" stroke="url(#ac)" stroke-width="14" stroke-linecap="round"/>')
    b.append(text(cx, cy + 4, f"{len(pics)}", 40, weight=800, anchor="middle"))
    b.append(text(cx, cy + 28, "image formats", 14, MUTED, anchor="middle"))
    b.append(text(cx, cy + 102, f"{exts} extensions · {len(vids)} video planned", 13, MUTED, anchor="middle"))
    # Bars.
    x0, y = 250, 92
    for label, done, note in STATUS["features"]:
        colour = GREEN if done >= 1 else (ORANGE if done > 0 else GREY)
        b.append(text(x0, y, label, 16, weight=600))
        b.append(text(x0 + 330, y, note, 13, MUTED))
        b.append(f'<rect x="{x0}" y="{y + 8}" width="300" height="8" rx="4" fill="#28305e"/>')
        if done > 0:
            b.append(f'<rect x="{x0}" y="{y + 8}" width="{300 * done:.0f}" height="8" rx="4" fill="{colour}"/>')
        y += 40
    # Tests line.
    tx = 250
    for label, value in STATUS["tests"]:
        b.append(text(tx, h - 22, value, 15, GREEN, 700))
        b.append(text(tx + 10 + 9 * len(value), h - 22, label, 13, MUTED))
        tx += 22 + 9 * len(value) + 7 * len(label) + 30
    return frame(w, h, "\n".join(b), "WICKit project status")


def formats_svg(fmts):
    order = list(MODULE_TITLES)
    rows = [(m, [f for f in fmts if f["module"] == m]) for m in order]
    w, row_h = 900, 46
    h = 100 + row_h * len(rows) - 6
    b = [text(32, 50, "Formats", 24, weight=700)]
    lx = w - 32
    for label, colour in reversed([("Works", GREEN), ("Off by default", ORANGE), ("Planned", GREY)]):
        tw = 8 * len(label) + 26
        lx -= tw
        b.append(f'<circle cx="{lx + 6}" cy="45" r="6" fill="{colour}"/>')
        b.append(text(lx + 18, 50, label, 13, MUTED))
        lx -= 14
    y = 100
    for m, fs in rows:
        b.append(text(32, y + 6, MODULE_TITLES[m], 15, weight=700))
        x = 170
        for f in fs:
            label = f["extensions"][0].lstrip(".").upper()
            colour = GREY if f["kind"] == "video" else (GREEN if f["default"] else ORANGE)
            cw = 16 + 9 * len(label)
            b.append(f'<rect x="{x}" y="{y - 12}" width="{cw}" height="26" rx="13" fill="{colour}" fill-opacity="0.18" stroke="{colour}" stroke-width="1.5"/>')
            b.append(text(x + cw / 2, y + 6, label, 13, TEXT, 600, "middle"))
            x += cw + 8
        y += row_h
    return frame(w, h, "\n".join(b), "WICKit formats")


def roadmap_svg():
    ms = STATUS["milestones"]
    w, h = 900, 230
    b = [text(32, 50, "Roadmap", 24, weight=700)]
    x0, x1, y = 95, w - 95, 120
    step = (x1 - x0) / (len(ms) - 1)
    b.append(f'<line x1="{x0}" y1="{y}" x2="{x1}" y2="{y}" stroke="#28305e" stroke-width="6" stroke-linecap="round"/>')
    last_done = max((i for i, m in enumerate(ms) if m[2] != "planned"), default=0)
    b.append(f'<line x1="{x0}" y1="{y}" x2="{x0 + step * last_done:.0f}" y2="{y}" stroke="url(#ac)" stroke-width="6" stroke-linecap="round"/>')
    for i, (n, title, state, note) in enumerate(ms):
        x = x0 + step * i
        colour = {"done": GREEN, "partial": ORANGE, "planned": GREY}[state]
        b.append(f'<circle cx="{x:.0f}" cy="{y}" r="17" fill="{BG[0]}" stroke="{colour}" stroke-width="4"/>')
        mark = {"done": "✓", "partial": "…", "planned": str(n)}[state]
        b.append(text(x, y + 6, mark, 16, colour, 800, "middle"))
        b.append(text(x, y + 48, f"{n} · {title}", 14, TEXT, 700, "middle"))
        b.append(text(x, y + 70, note, 12, MUTED, anchor="middle"))
    return frame(w, h, "\n".join(b), "WICKit roadmap")


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    fmts = formats()
    for name, svg in (("status.svg", status_svg(fmts)), ("formats.svg", formats_svg(fmts)), ("roadmap.svg", roadmap_svg())):
        (OUT / name).write_text(svg, encoding="utf-8", newline="\n")
        print(OUT / name)


if __name__ == "__main__":
    main()

# Changelog

All notable changes to WICKit are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and the project uses [Semantic Versioning](https://semver.org/)
(0.x: the command-line JSON contract and the registry layout may still change between minor versions).

The detailed engineering history (decisions and their reasons) is in French in [`docs/DECISIONS.md`](docs/DECISIONS.md)
and [`docs/PROGRESS.md`](docs/PROGRESS.md).

## [Unreleased]

## [0.3.0-beta.1] - 2026-12-12

First public beta: 36 image formats for Windows, the command line and the single-file application.

### Added
- **Application**: `WICKit.exe`, a single self-contained WinUI 3 executable embedding the CLI and the codecs, with
  Formats (search, Apply, per-family and per-extension choice), Status, External components (guided Ghostscript
  install), Preview (real Explorer view, optional sample pack) and Settings pages.
- **Portable and Installer modes**, Start menu shortcut, entry in Settings › Apps, silent install
  (`--install --silent`), update and downgrade detection, rollback of files on failure.
- **CLI** (`wickit.exe`): `list`, `status`, `doctor`, `install`, `uninstall` (`--all`, `--orphans`), `runtime install`,
  `clear-cache`, `fetch`, all with `--json` (contract in `docs/CLI_JSON.md`).
- **Optional icon pack** for file types with no icon (`install --icons`).
- **Metadata and fast thumbnails**: EXIF/XMP/IPTC for WebP, JPEG XL, HEIF/AVIF, RAW, PSD, EXR, JPEG 2000, DPX, TGA;
  `IWICBitmapSourceTransform` reduced decoding where the format allows it; embedded previews (RAW, PSD, KRA/ORA, EXR,
  BPG) validated against the main image.
- **BPG** decoder; Sigma **X3F** through LibRaw (off by default); test levels (`quick`, `full`, `long`).
- Ghostscript 10.03.1 minimum (CVE-2023-36664, CVE-2024-29510).
- "Open with" entry (Installer mode): WICKit is listed in Explorer's "Open with" menu for every enabled image extension
  (ProgID `WICKit.Image` + `OpenWithProgids` value, saved in `install.json` and removed on uninstall or when a format is turned
  off; the default program is never changed; nothing in Portable mode). `wickit install --open-with` / `uninstall --open-with`,
  `status.open_with`, a Settings checkbox (greyed out in Portable mode) and a line in the first-launch summary. `WICKit.exe <file>`
  hands the image to the Windows Photo Viewer before WinUI starts (no window, fast), or offers to open the folder if the viewer
  is missing.
- The app speaks English, French, Spanish, German, Italian and Portuguese (Brazil). It starts in the Windows display
  language (first of the user's preferred languages that is supported, region ignored: fr-CA is French) and falls back
  to English; Settings has a "Language" list (Windows language, or one of the six written in their own language), applied
  after a restart. Texts live in `.resx` files embedded in the single exe. The CLI (`wickit.exe`) and its JSON are not
  translated; the app turns result codes into its own sentences.
- Formats page: Cards / List display (remembered), "select all" and "select none" icon buttons next to "Recommended", the
  recommended selection pre-checked when nothing is activated yet, a puzzle piece (red when missing, green when present)
  for formats that need Ghostscript (EPS) on the card and on each extension concerned, and one administrator prompt
  to copy the decoders to the runtime folder and activate the formats when the start-up assistant was skipped.
- "Icônes et aperçu" page (formerly Aperçu) with the icon pack options moved from Settings: full extension list with
  per-extension exclusion and the choice "only if the file has no icon" / "also replace the icon of applications".
  CLI: `install --icons --icons-exclude=.pcx,.tga` (kept in `install.json`, `status.icons.excluded`, applied to updates);
  `status` extensions carry `has_icon`.
- First-launch wizard (Welcome, Mode, Formats, Summary) shown before the interface, with a single administrator prompt and
  none for Portable + Skip; it can be run again from the Status page.
- Status page: dynamic Install / Update action showing the installed and the app version side by side; in Installer mode the
  update also replaces the installed app when the exe is newer. The Microsoft Store extensions section lists every known
  extension (get it in the Store, uninstall, advice on HEVC/HEIF) and a "Uninstall all" for the image extensions WICKit replaces.
- Explorer properties for image formats: the Details tab, Preview Pane, tooltip and Extended Tiles property lists
  (`FullDetails`, `PreviewDetails`, `InfoTip`, `ExtendedTileInfo`) are registered with each image extension and restored
  on uninstall; the values themselves come from Windows' photo property handler. `wickit props` shows what the Shell
  property system reports for a file.
- `wickit rotate`: lossless rotation and flips of TIFF-structured photos (NEF, ARW, DNG, PEF, TIFF...) by rewriting only the
  EXIF orientation value, through a verified temporary copy and an atomic replace; other formats are refused, untouched.
- GPL-3.0-or-later licensing: `LICENSE`, `docs/LICENSING.md` (dependency audit), `tools/collect-licenses.ps1`.
- README (English and French), contributing guide, security policy, code of conduct, issue and pull request templates.
- CI and release workflows (`.github/workflows/`), `docs/RELEASING.md`.

### Changed
- FLIF is off by default (abandoned format); two defects fixed in libflif (plane type confusion, unbounded metadata
  chunk) with a regression corpus.
- HEIC/HEIF/BPG are not enabled in the public package until a patent-free HEVC path exists (Windows decoder).
- One project version (0.3.0) from `project(VERSION)` in CMake for the CLI, `install.json`, `vcpkg.json` and the app; SemVer comparison,
  the "older/newer install" message only appears when versions really differ.
- LibRaw is redistributed under its LGPL-2.1 option (not CDDL-1.0), which is compatible with the GPL.
- Documentation cleanup: broken links, personal paths, stale statuses.

### Known limitations
- Beta: tested in Windows Sandbox and on the development machine, not yet on many PCs. Report problems in the issues.
- Translations other than French and English were machine-made and have not been reviewed by native speakers.
- HEIC/HEIF/BPG are not enabled in the public package (no patent-free HEVC decoder yet); video formats are not supported yet.

### Not signed
- The executable is not code-signed; verify the SHA-256 published with each release.

## Earlier development (milestones 0 to 2, never released as separate versions)

### Milestone 2, 2026-12-10/11
- Modules **heif** (AVIF, HEIC/HEIF through libheif with a FFmpeg HEVC plugin in non-public builds), **raw** (LibRaw:
  Canon, Nikon, Sony, Olympus, Fujifilm, Panasonic, Pentax, DNG and others), **pro** (OpenEXR, JPEG 2000, DPX, Radiance
  HDR), **layers** (PSD/PSB, GIMP XCF, Krita, OpenRaster), **vector** (SVG/SVGZ through resvg, EPS through an
  out-of-process Ghostscript worker, AI through PDFium).
- Windows Sandbox registration tests (299/299 checks), libFuzzer targets for every backend.

### Milestones 0 and 1, 2026-12-09/10
- Repository foundation: CMake and vcpkg presets (`dev`, `release`, `full`, `minimal`), `core` (bounded readers, generic
  WIC decoder, registration with registry backup and restore), `wickitprobe`, `formats.toml`.
- Modules **legacy** (TGA, PCX, XPM, PBM/PGM/PPM/PAM) and **web** (WebP, JPEG XL, FLIF).

[Unreleased]: https://github.com/Bastian-Noel/WICKit/compare/v0.3.0-beta.1...HEAD
[0.3.0-beta.1]: https://github.com/Bastian-Noel/WICKit/releases/tag/v0.3.0-beta.1

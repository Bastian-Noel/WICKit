<p align="center"><img src="assets/branding/wickit-logo.png" alt="WICKit logo" width="160"></p>

# WICKit

[![License: GPL-3.0-or-later](https://img.shields.io/badge/license-GPL--3.0--or--later-blue.svg)](LICENSE)
![Platform: Windows 10/11 x64](https://img.shields.io/badge/platform-Windows%2010%20%7C%2011%20x64-0078d4.svg)
[![CI](https://github.com/Bastian-Noel/WICKit/actions/workflows/ci.yml/badge.svg)](https://github.com/Bastian-Noel/WICKit/actions/workflows/ci.yml)

*Français : [README.fr.md](README.fr.md)*

**Native Windows support for the image formats Windows does not open.** WICKit adds WIC decoders, so that
HEIC/AVIF, WebP, JPEG XL, camera RAW, OpenEXR, PSD, SVG, TGA and many more show up as **thumbnails and metadata in File
Explorer** and open in **Photos, Paint, Office** and any other WIC-based application. It never replaces what Windows
already handles well (JPEG, PNG…): every format it adds is optional and can be switched off, and uninstalling restores
the registry exactly as it was.

> **Status: 0.3.0, pre-release.** Decoders for 36 image formats are written and tested (unit, end-to-end, fuzzing,
> Windows Sandbox). Explorer thumbnails still need broader manual validation on real machines, video thumbnails are not
> written yet, and the installer app has been tested mostly in the Sandbox. See [Status](#status-and-roadmap).

## Features

- **WIC decoders** for 36 image formats in seven modules (see [Supported formats](#supported-formats)): thumbnails, the
  Details pane, EXIF/XMP/IPTC metadata, embedded previews, color profiles, HDR/float images, animations (as frames).
- **One file to download: `WICKit.exe`.** A WinUI 3 app that contains the command-line tool and the codecs. Pick the
  families or the individual extensions you want, see what Windows already handles, preview the result in a real
  Explorer view, install or uninstall.
- **Portable or Installer mode.** *Portable*: the app stays where you put it; only the codecs go to
  `C:\Program Files\WICKit`. *Installer*: the app is installed too, with a Start menu shortcut and an entry in
  Settings › Apps.
- **Reversible.** Registry keys are backed up before they are changed and restored on uninstall; formats Windows already
  decodes are left alone unless you force them.
- **Hardened for untrusted files.** Explorer opens every file it displays, so every decoder is fuzzed, built with
  AddressSanitizer in testing, bounded in memory and size, and PostScript (EPS) runs out of process. See
  [Security](#security).
- **Scriptable.** `wickit.exe` does all the work (`--json` output) and is what the app calls; silent install for
  deployment tools.
- **Optional file-type icons** for formats that have none (opt-in).

## Supported formats

| Module | Formats (extensions) | Library |
|---|---|---|
| **legacy** | TGA (`.tga .icb .vda .vst`), PCX, XPM, PBM/PGM/PPM/PAM (`.pbm .pgm .ppm .pnm .pam`) | written in-tree |
| **web** | WebP, JPEG XL, FLIF (`.flif`, off by default: abandoned format) | libwebp, libjxl, libflif |
| **heif** | AVIF; HEIC/HEIF (`.heic .hif .heif`) and BPG need an HEVC decoder (see note) | libheif, dav1d |
| **raw** | Canon (CR2/CR3/CRW), Nikon, Sony, Olympus, Fujifilm, Panasonic/Leica, Pentax, Adobe DNG, Samsung, Hasselblad, Mamiya, Leaf, Kodak, Phase One, Epson, Sigma X3F (off by default) | LibRaw |
| **pro** | OpenEXR, JPEG 2000 (`.jp2 .jpf .jpx .j2k .j2c`), DPX, Radiance HDR (`.hdr .rgbe .pic`) | OpenEXR, OpenJPEG |
| **layers** | Photoshop PSD/PSB, GIMP XCF, Krita KRA, OpenRaster ORA (composite image) | in-tree, minizip-ng, libspng |
| **vector** | SVG/SVGZ; AI (PDF-compatible, page 1); EPS (needs [Ghostscript](https://ghostscript.com/), installed by you) | resvg, PDFium |

Notes:

- **HEIC, HEIF and BPG** use the HEVC codec, which is covered by patents. The public package ships **no software HEVC
  decoder**; these formats are enabled only when a decoder is available next to the codec. The plan is to use the HEVC
  decoder that Windows can install from the Microsoft Store.
- **EPS** is rendered by Ghostscript (AGPL) as a separate program, never bundled. WICKit checks it is
  version 10.03.1 or later.
- Video thumbnails and properties (FLV, RealMedia, VOB, VVC…) are planned (`video` module), as are the proprietary
  Blackmagic RAW and RED formats (SDKs you download yourself).
- The complete list, with defaults, is [`formats.toml`](formats.toml); implementation status is in
  [`docs/PROGRESS.md`](docs/PROGRESS.md).

## Install

Requirements: Windows 10 or 11, x64. (ARM64 is planned.)

1. Download `WICKit.exe` and `SHA256SUMS` from the [latest release](https://github.com/Bastian-Noel/WICKit/releases/latest)
   and compare the hash (`Get-FileHash WICKit.exe`). The executable is **not code-signed**: SmartScreen may warn on
   first launch (*More info* › *Run anyway*), so verify the hash.
2. Run it. On first launch the app offers **Install**, **Portable**, or **Later**. One administrator prompt is needed to
   copy the codecs to `C:\Program Files\WICKit` and register them.
3. In **Formats**, tick the families or extensions you want, then **Apply**. Formats Windows already handles are not
   ticked by default.

Silent / scripted install:

```powershell
.\WICKit.exe --install --silent --modules heif,web --ext +.jxl,-.flif   # add --portable for Portable mode
```

Exit codes: `0` success, `1` failure, `2` invalid arguments; log in `%TEMP%\WICKit-install.log`.

Uninstall from **Settings › Apps** (or `wickit.exe uninstall --all`): decoders, registry values, shortcut and folder
are removed and the previous registry state is restored.

## Command line

`wickit.exe` (in `C:\Program Files\WICKit\tools`) is the engine behind the app. Every command accepts `--json`
(one JSON document on stdout; contract in [`docs/CLI_JSON.md`](docs/CLI_JSON.md)).

```text
wickit list      [--json]
wickit status    [--json]
wickit doctor    [--json]
wickit install   [--modules a,b] [--ext +.x,-.y] [--icons] [--dry-run] [--json]
wickit uninstall [--modules a,b | --all | --icons] [--restart-explorer] [--json]
wickit clear-cache [--restart-explorer] [--json]
wickit fetch --list | <sdk> [--file F]
```

Writes to `HKLM` and Program Files need an elevated prompt. `wickitprobe.exe` (a development tool) decodes a file through
WIC, or through a DLL without installing it, and writes a PNG: `wickitprobe image.webp --out image.png`.

## Build from source

Prerequisites: Visual Studio 2022 Build Tools (C++ workload with CMake, Ninja and vcpkg), Git, Python 3.11+, Rust
(for resvg), .NET SDK 10 (for the app). Dependencies are built by vcpkg (overlay ports in [`ports/`](ports/)).

```powershell
git clone https://github.com/Bastian-Noel/WICKit.git
cd WICKit
$env:VCPKG_ROOT = "C:\path\to\vcpkg"     # or use the vcpkg bundled with Visual Studio
.\tools\build.ps1 -Preset dev                # Debug + ASan + fuzzers, then tests
.\tools\build.ps1 -Preset release -Tests none
```

| Preset | Content |
|---|---|
| `dev` | Debug, AddressSanitizer, fuzzers, all image modules, software HEVC |
| `release` | All public modules, no software HEVC, no proprietary SDK — the published package |
| `full` | `release` + software HEVC and encoders (patent-encumbered, build at your own risk) |
| `minimal` | `core` + `legacy` + `web` (fast validation) |

If the repository sits in a deep folder, MSVC may fail on paths over ~250 characters: use `-BuildRoot C:\b\wickit`.
Details: [`docs/BUILD.md`](docs/BUILD.md). To build the single-file app from a `release` package:
`.\ui\tools\publish-app.ps1 -Package out\release\package`.

## Tests

```powershell
.\tools\build.ps1 -Preset dev -Tests quick   # unit + end-to-end + registration (default, ~2 min)
.\tools\build.ps1 -Preset dev -Tests full    # + 20 s of fuzzing per decoder
.\tools\build.ps1 -Preset dev -Tests long    # 1 h of fuzzing per decoder
dotnet test ui\tests\WICKit.Core.Tests    # app logic (xunit)
```

Integration tests that register real codecs run in **Windows Sandbox** ([`tools/sandbox`](tools/sandbox)), never on your
machine. See [`docs/TESTING.md`](docs/TESTING.md) and [`docs/MANUAL_TESTS.md`](docs/MANUAL_TESTS.md).

## Security

Because File Explorer decodes every file it shows, decoders are treated as an attack surface: libFuzzer on every
backend, AddressSanitizer in tests, bounds-checked readers, no trust in sizes from headers, a 100-megapixel limit,
Ghostscript only out of process (`-dSAFER`, timeout, job object), SVG external resources ignored. Report
vulnerabilities privately — see [SECURITY.md](SECURITY.md).

## Status and roadmap

Done: the WIC core, seven image modules (36 formats), registration/uninstall with backup, the CLI, the WinUI 3 app
(Formats, Status, External components, Preview, Settings), single-file packaging, Portable/Installer modes, silent
install, optional icon pack, sample files.

Next: video thumbnails and properties, HEVC through the Windows decoder (HEIC/HEIF/BPG in the public package),
Blackmagic RAW and RED, WIC encoders, ARM64, long-run fuzzing, validation on real Explorer setups.
Details: [`docs/ROADMAP.md`](docs/ROADMAP.md), [`docs/PROGRESS.md`](docs/PROGRESS.md), [`CHANGELOG.md`](CHANGELOG.md).

## Documentation

[`docs/README.md`](docs/README.md) indexes the technical documentation (in French): architecture, Windows integration,
installer, build, tests, decisions, per-module notes.

## Contributing

Issues and pull requests are welcome: [CONTRIBUTING.md](CONTRIBUTING.md) ([Code of Conduct](CODE_OF_CONDUCT.md)).

## License

WICKit is free software under the **GNU General Public License, version 3 or (at your option) any later version**
([`LICENSE`](LICENSE)). Third-party libraries keep their own licenses, all compatible with the GPL;
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) lists them and [`docs/LICENSING.md`](docs/LICENSING.md) explains
what each package contains and the obligations that follow. Ghostscript and the proprietary RAW SDKs are not
distributed with WICKit. An additional permission under GPL section 7
([`LICENSE-EXCEPTION.md`](LICENSE-EXCEPTION.md)) allows WICKit to be conveyed with the Microsoft Windows App SDK,
WinUI 3 and .NET runtime components that the app contains.

<p align="center"><img src="assets/readme/banner.png" alt="WICKit: every image format, native in Windows" width="100%"></p>

<p align="center">
  <a href="https://github.com/Bastian-Noel/WICKit/actions/workflows/ci-native.yml"><img alt="CI codecs" src="https://img.shields.io/github/actions/workflow/status/Bastian-Noel/WICKit/ci-native.yml?branch=main&style=for-the-badge&label=codecs&logo=githubactions&logoColor=white"></a>
  <a href="https://github.com/Bastian-Noel/WICKit/actions/workflows/ci-app.yml"><img alt="CI app" src="https://img.shields.io/github/actions/workflow/status/Bastian-Noel/WICKit/ci-app.yml?branch=main&style=for-the-badge&label=app&logo=githubactions&logoColor=white"></a>
  <img alt="Version 0.3.0" src="https://img.shields.io/badge/version-0.3.0-0a56ff?style=for-the-badge">
  <img alt="36 image formats" src="https://img.shields.io/badge/image%20formats-36-3ddc97?style=for-the-badge">
  <img alt="Windows 10 and 11, x64" src="https://img.shields.io/badge/Windows%2010%20%7C%2011-x64-0078D4?style=for-the-badge&logo=windows11&logoColor=white">
  <a href="LICENSE"><img alt="GPL-3.0-or-later" src="https://img.shields.io/badge/license-GPL--3.0+-7a00ff?style=for-the-badge"></a>
</p>
<p align="center">
  <img alt="C++20" src="https://img.shields.io/badge/C%2B%2B20-WIC%20decoders-00599C?style=flat-square&logo=cplusplus&logoColor=white">
  <img alt=".NET 10" src="https://img.shields.io/badge/.NET%2010-WinUI%203-512BD4?style=flat-square&logo=dotnet&logoColor=white">
  <img alt="Fuzzed" src="https://img.shields.io/badge/fuzzed-libFuzzer%20%2B%20ASan-ff6b6b?style=flat-square">
  <img alt="Sandbox" src="https://img.shields.io/badge/sandbox%20tested-69%20checks-08d6ff?style=flat-square">
</p>

<p align="center">
  <b>WICKit makes Windows understand the image formats it does not open:</b><br>
  thumbnails and details in File Explorer, opening in Photos, Paint, Office and every WIC application.
</p>

<p align="center">
  <a href="#-quick-start"><b>Install</b></a> ·
  <a href="https://github.com/Bastian-Noel/WICKit/wiki/Supported-Formats"><b>Formats</b></a> ·
  <a href="https://github.com/Bastian-Noel/WICKit/wiki/How-It-Works"><b>How it works</b></a> ·
  <a href="https://github.com/Bastian-Noel/WICKit/wiki/Project-Status"><b>Status</b></a> ·
  <a href="https://github.com/Bastian-Noel/WICKit/wiki"><b>Wiki</b></a> ·
  <a href="README.fr.md">Français</a>
</p>

---

## ✨ Highlights

| | |
|---|---|
| 🖼️ **36 image formats**<br>HEIC/AVIF, WebP, JPEG XL, camera RAW, OpenEXR, JPEG 2000, PSD, XCF, Krita, SVG, EPS, TGA… | ⚡ **Fast in Explorer**<br>Embedded previews, decoding straight at thumbnail size, metadata in the Details pane and columns. |
| 🧩 **One app, one file**<br>`WICKit.exe`: a short wizard, then pick formats by family or one by one. Installer or Portable. In English, French, Spanish, German, Italian or Portuguese (Windows language by default). | ↩️ **Fully reversible**<br>Never replaces JPEG/PNG and the other formats Windows handles; uninstall restores the registry exactly. |
| 🛡️ **Built for untrusted files**<br>Every decoder fuzzed, AddressSanitizer in tests, size limits, PostScript out of process. | 🧰 **Explorer extras**<br>File-type icons, right-click *Convert to PNG/JPEG*, lossless rotation, a scriptable CLI. |

## 📊 Status

<p align="center"><img src="assets/readme/status.svg" alt="Project status" width="100%"></p>

> [!NOTE]
> **0.3.0, pre-release.** Image decoding is complete and tested (unit, end-to-end, fuzzing, Windows Sandbox). Video
> thumbnails are the next milestone. Details: [Project Status](https://github.com/Bastian-Noel/WICKit/wiki/Project-Status) · [Roadmap](https://github.com/Bastian-Noel/WICKit/wiki/Roadmap).

<details>
<summary><b>All formats</b></summary>
<br>
<p align="center"><img src="assets/readme/formats.svg" alt="Formats by family" width="100%"></p>

HEIC and BPG need an HEVC decoder (patents): the public package will use the one Windows offers in the Microsoft Store.
EPS needs [Ghostscript](https://ghostscript.com/), which you install yourself. Full list: [`formats.toml`](formats.toml).
</details>

<p align="center"><img src="assets/readme/roadmap.svg" alt="Roadmap" width="100%"></p>

## 🚀 Quick start

1. Download **`WICKit.exe`** from the [Releases page](https://github.com/Bastian-Noel/WICKit/releases) (newest version at the top).
2. Run it. Windows may show a blue SmartScreen warning the first time (the exe is not code-signed): click
   *More info* › *Run anyway*. Then the wizard asks **Installer** or **Portable**, then **recommended formats** or **skip**, and shows a summary
   before the single administrator prompt.
3. Change formats at any time in the **Formats** page. Uninstall from *Settings › Apps*.

<details>
<summary><b>For developers and IT: verify the download, silent install</b></summary>
<br>

Check the file before running it: download `SHA256SUMS` from the same release and compare.

```powershell
Get-FileHash .\WICKit.exe -Algorithm SHA256   # must match the WICKit.exe line of SHA256SUMS
```

Silent install for deployment: `WICKit.exe --install --silent` ([options](https://github.com/Bastian-Noel/WICKit/wiki/Installation)).
</details>

## 📚 Documentation

| Get started | How it works | Project | Develop |
|---|---|---|---|
| [Installation](https://github.com/Bastian-Noel/WICKit/wiki/Installation) | [How It Works](https://github.com/Bastian-Noel/WICKit/wiki/How-It-Works) | [Project Status](https://github.com/Bastian-Noel/WICKit/wiki/Project-Status) | [Building from Source](https://github.com/Bastian-Noel/WICKit/wiki/Building-from-Source) |
| [Using the App](https://github.com/Bastian-Noel/WICKit/wiki/Using-the-App) | [Architecture](https://github.com/Bastian-Noel/WICKit/wiki/Architecture) | [Roadmap](https://github.com/Bastian-Noel/WICKit/wiki/Roadmap) | [Testing](https://github.com/Bastian-Noel/WICKit/wiki/Testing) |
| [Supported Formats](https://github.com/Bastian-Noel/WICKit/wiki/Supported-Formats) | [Windows Integration](https://github.com/Bastian-Noel/WICKit/wiki/Windows-Integration) | [Quality & Security](https://github.com/Bastian-Noel/WICKit/wiki/Quality-and-Security) | [Contributing](https://github.com/Bastian-Noel/WICKit/wiki/Contributing) |
| [Troubleshooting & FAQ](https://github.com/Bastian-Noel/WICKit/wiki/Troubleshooting-and-FAQ) | | [Changelog](CHANGELOG.md) | [Licensing](https://github.com/Bastian-Noel/WICKit/wiki/Licensing) |

The detailed technical specifications (in French) stay in [`docs/`](docs/README.md).

## 🤝 Contributing, security, license

- Issues and pull requests are welcome: [CONTRIBUTING.md](CONTRIBUTING.md) · [Code of Conduct](CODE_OF_CONDUCT.md).
- Found a vulnerability? Never describe it in a public issue: see [SECURITY.md](SECURITY.md).
- WICKit is free software under the **GPL-3.0-or-later** ([`LICENSE`](LICENSE)), with an additional permission for the
  Microsoft components the app contains ([`LICENSE-EXCEPTION.md`](LICENSE-EXCEPTION.md)). Third-party libraries keep
  their own licenses: [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).

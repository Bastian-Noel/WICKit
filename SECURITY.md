# Security policy

## Why this matters for OmniCodec

OmniCodec adds image decoders that **Windows File Explorer, Photos, Office and other applications load automatically**
for every file they display, including files downloaded from the internet that nobody has opened on purpose. A memory
corruption bug in a decoder can therefore be reachable by simply browsing to a folder. We treat every decoder as an
attack surface that parses **untrusted input**.

## Reporting a vulnerability

**Do not open a public issue.** Use GitHub's private reporting: the repository's **Security** tab › **Report a
vulnerability**. If that is unavailable, contact a maintainer privately through the address on their GitHub profile.

Please include: the affected format and module (`img_web`, `img_raw`…), the OmniCodec version, a minimal file that
triggers the problem (or the fuzzer artifact), and what you observed (crash, hang, memory use, information leak).
We aim to acknowledge a report within 7 days and to publish a fix and an advisory within 90 days, crediting the reporter
if wanted. A crash, an out-of-bounds read or an unbounded allocation/hang on a crafted file is in scope; so are
problems in the installer (privilege escalation, DLL planting, unsafe extraction).

Supported versions: the latest release (0.x: only the most recent version receives fixes).

## What is already done

- **Fuzzing**: a libFuzzer target per backend (bytes in, pixels and metadata out), run for 20 s in the `full` test level
  and for hours in `long` (`docs/TESTING.md`); crash files become regression tests (`tests/regression/`).
- **AddressSanitizer** on the whole test suite in the `dev` preset.
- **Bounds-checked readers** (`ByteReader`, `StreamReader`, `std::span`) for all in-tree parsing; sizes announced by a
  header are never trusted; a 100-megapixel limit and per-format allocation bounds; zip bombs are bounded (KRA, ORA).
- **No side effects at open time**: `Initialize` reads only the header, decoding happens at the first `CopyPixels`;
  no UI, no network, no exception through COM.
- **DLL loading**: external DLLs are loaded by full path next to the module; `SetDllDirectory`, the current directory and
  environment-selected plugin folders are not used (libheif's `LIBHEIF_PLUGIN_PATH` is patched out).
- **Ghostscript (EPS, AI PostScript) never runs in the Explorer process.** A separate `vector_worker.exe` starts it with
  `-dSAFER`, a time limit and a Windows job object (kill on close, bounded processes), and checks its version
  (10.03.1 or later). Without Ghostscript, EPS falls back to its embedded preview.
- **SVG**: external resources (files, URLs) are never read (resvg patched: `<image>` accepts `data:` URLs only).
- **Installer**: the app and the codecs are copied to `Program Files`, never registered from a user-writable folder;
  the embedded package is extracted to `%TEMP%` with name and SHA-256 checks, which are checked again before each
  elevated command.
- Dependencies are pinned (vcpkg baseline, SHA-512 of downloaded sources) and reviewed in `docs/LICENSING.md`.

## Known limits

- PDFium (AI files) runs inside the host process, with no time limit.
- Decoders for FLIF are off by default because the format and its library are abandoned.
- Memory budgets inside some third-party libraries (e.g. libjxl) rely on the global pixel limit only.
- The executable is not code-signed: verify the SHA-256 in `SHA256SUMS` of each release.

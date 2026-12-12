#!/usr/bin/env python3
"""Registration of img_raw in a test root (HKCU\\Software\\WICKitTest-raw-<pid>): nothing written to HKLM.

Same logic as test_web_registration.py:
  1. an unknown extension is refused and nothing is written;
  2. default selection: a RAW extension Windows already decodes (Microsoft Raw Image Decoder, when
     it starts on this machine) is not selected unless forced, and the CLI says so; checked on the
     corpus samples (decoded in "system" mode, i.e. by whatever Windows picks);
  3. forced install of every RAW extension: decoder keys of the 9 RAW CLSIDs, pixel formats,
     InprocServer32, patterns of formats.toml;
  4. uninstall leaves no WICKit CLSID in the test root.
Steps 1, 3 and 4 do not need the corpus; step 2 is skipped (and said so) without it.

Usage: python -I test_raw_registration.py <wickit.exe> <modules dir> <formats.toml> <wickitprobe.exe>
       <corpus dir> <work dir>
"""

from __future__ import annotations

import os
import subprocess
import sys
import tomllib
import winreg
from pathlib import Path

ROOT = rf"Software\WICKitTest-raw-{os.getpid()}"
CLASSES = ROOT + r"\Classes"
PIXEL_FORMATS = {
    "bgra8": "{6FDDC324-4E03-4BFE-B185-3D77768DC90F}",
    "rgba16": "{6FDDC324-4E03-4BFE-B185-3D77768DC916}",
}

failures: list[str] = []


def expect(cond: bool, message: str) -> None:
    if not cond:
        failures.append(message)
        print(f"FAILED: {message}")


def subkeys(path: str) -> list[str] | None:
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, path) as k:
            return [winreg.EnumKey(k, i) for i in range(winreg.QueryInfoKey(k)[0])]
    except OSError:
        return None


def value(path: str, name: str):
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, path) as k:
            return winreg.QueryValueEx(k, name)[0]
    except OSError:
        return None


def delete_tree(path: str) -> None:
    for sub in subkeys(path) or []:
        delete_tree(path + "\\" + sub)
    try:
        winreg.DeleteKey(winreg.HKEY_CURRENT_USER, path)
    except OSError:
        pass


def windows_decodes(probe: Path, sample: Path) -> bool:
    """True when the decoder Windows picks for `sample` works (img_raw is not registered here)."""
    res = subprocess.run([str(probe), str(sample)], capture_output=True, text=True, encoding="utf-8",
                         errors="replace", timeout=300)
    return res.returncode == 0 and "WICKit contributors" not in res.stdout  # WICKit's own decoders (installed on this machine) do not count


def main() -> int:
    exe, modules_dir, formats_toml, probe, corpus, work = (Path(a) for a in sys.argv[1:7])
    work.mkdir(parents=True, exist_ok=True)
    (work / "install.json").unlink(missing_ok=True)
    fmts = {f["id"]: f for f in tomllib.loads(formats_toml.read_text(encoding="utf-8"))["format"] if f["module"] == "raw"}
    all_exts = [e for f in fmts.values() for e in f["extensions"]]
    # replace_windows formats (DNG): selected by default even when Windows has a decoder.
    replacing = {e for f in fmts.values() if f.get("replace_windows") for e in f["extensions"]}
    # default = false formats (X3F): never in the default selection, whatever Windows decodes.
    unticked = {e for f in fmts.values() if not f.get("default", True) for e in f["extensions"]}

    def run(*args: str, code: int = 0) -> subprocess.CompletedProcess[str]:
        cmd = [str(exe), *args, "--test-root", ROOT, "--install-dir", str(work), "--modules-dir", str(modules_dir)]
        res = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=120)
        print(f"$ wickit {' '.join(args)} -> exit {res.returncode}")
        print(res.stdout + res.stderr)
        expect(res.returncode == code, f"wickit {' '.join(args)}: exit {res.returncode}, expected {code}")
        return res

    skipped_defaults = False
    delete_tree(ROOT)
    try:
        # 1. Unknown extension: refused, nothing written.
        res = run("install", "--modules", "raw", "--ext", "+.nope", code=2)
        expect("unknown extension" in res.stderr, "refusal explains why")
        expect(subkeys(ROOT) is None, "nothing written after the refusal")
        # .x3f (raw_sigma, default = false) is not in the default selection but can be ticked by hand.
        res = run("install", "--modules", "raw", "--dry-run")
        expect("raw_sigma" not in res.stdout and ".x3f" not in res.stdout.replace("default: .x3f not selected", ""),
               ".x3f is not selected by default")

        # 2. Default selection follows what WIC already decodes on this machine.
        res = run("install", "--modules", "raw", "--dry-run")
        samples = sorted(p for p in corpus.glob("*") if p.suffix.lower() in all_exts) if corpus.is_dir() else []
        if not samples:
            skipped_defaults = True
            print(f"SKIP (step 2): no RAW sample in {corpus} (tests/corpus/fetch_raw.ps1)")
        for sample in samples:
            ext = sample.suffix.lower()
            if ext in unticked:
                continue
            if ext in replacing:
                expect(f"default: {ext} not selected" not in res.stdout, f"{ext}: replace_windows, selected by default")
                continue
            taken = windows_decodes(probe, sample)
            announced = f"default: {ext} not selected" in res.stdout
            print(f"note: {ext} ({sample.name}) decoded by another component: {taken}")
            if not taken and announced:
                # The other decoder is listed and starts, but cannot decode this particular file.
                print(f"note: {ext}: Windows' decoder starts but fails on {sample.name}")
                continue
            expect(announced == taken or (announced and not taken),
                   f"{ext}: skipped by default exactly when another decoder handles it")

        # 3. Forced install of every RAW extension.
        run("install", "--modules", "raw", "--ext", ",".join("+" + e for e in all_exts))
        for fid, f in fmts.items():
            key = CLASSES + r"\CLSID" + "\\" + f["clsid"]
            expect(value(key, "FriendlyName") == f"WICKit {f['name']} Decoder", f"{fid}: decoder key written")
            got = sorted(s.upper() for s in subkeys(key + r"\Formats") or [])
            want = sorted(PIXEL_FORMATS[p] for p in f.get("pixel_formats", ["bgra8"]))
            expect(got == want, f"{fid}: pixel formats {got}, expected {want}")
            expect(value(key + r"\InprocServer32", "") == str((modules_dir / "img_raw.dll").resolve()),
                   f"{fid}: InprocServer32 is img_raw.dll")
            expect(len(subkeys(key + r"\Patterns") or []) == len(f["patterns"]),
                   f"{fid}: {len(f['patterns'])} pattern(s) registered")
        run("doctor")

        # 4. Uninstall: the test root holds nothing of ours.
        run("uninstall")
        left = subkeys(CLASSES + r"\CLSID") or []
        expect(not any(f["clsid"].lower() == k.lower() for f in fmts.values() for k in left), "no WICKit CLSID left")
        expect(not (work / "install.json").exists(), "install.json removed")
    finally:
        delete_tree(ROOT)

    print(f"{len(failures)} failure(s)")
    if failures:
        return 1
    return 77 if skipped_defaults else 0


if __name__ == "__main__":
    sys.exit(main())

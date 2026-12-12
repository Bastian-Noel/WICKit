#!/usr/bin/env python3
"""Registration of img_layers in a test root (HKCU\\Software\\WICKitTest-layers-<pid>): nothing written to HKLM.

Checks what is specific to img_layers (the generic round trip is test_registration.py):
  1. an unknown extension is refused and nothing is written;
  2. default selection: PSD/PSB, ORA, KRA and XCF are selected unless a working Windows decoder already
     handles them (none expected), and the choice follows what WIC decodes;
  3. install: decoder keys, pixel formats, patterns, InprocServer32;
  4. uninstall leaves the test root empty.

Usage: python -I test_layers_registration.py <wickit.exe> <modules dir> <formats.toml> <wickitprobe.exe>
       <layers.e2e samples dir> <layers.xcf.e2e samples dir> <work dir>
"""

from __future__ import annotations

import os
import subprocess
import sys
import tomllib
import winreg
from pathlib import Path

ROOT = rf"Software\WICKitTest-layers-{os.getpid()}"
CLASSES = ROOT + r"\Classes"
PIXEL_FORMATS = {
    "bgra8": "{6FDDC324-4E03-4BFE-B185-3D77768DC90F}",
    "rgba16": "{6FDDC324-4E03-4BFE-B185-3D77768DC916}",
    "rgbahalf": "{6FDDC324-4E03-4BFE-B185-3D77768DC93A}",
    "rgbafloat": "{6FDDC324-4E03-4BFE-B185-3D77768DC919}",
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
    """True when the decoder Windows picks for `sample` works (img_layers is not registered here)."""
    res = subprocess.run([str(probe), str(sample)], capture_output=True, text=True, encoding="utf-8", timeout=60)
    return res.returncode == 0 and "WICKit contributors" not in res.stdout  # WICKit's own decoders (installed on this machine) do not count


def main() -> int:
    exe, modules_dir, formats_toml, probe, samples, xcf_samples, work = (Path(a) for a in sys.argv[1:8])
    work.mkdir(parents=True, exist_ok=True)
    (work / "install.json").unlink(missing_ok=True)
    fmts = {f["id"]: f for f in tomllib.loads(formats_toml.read_text(encoding="utf-8"))["format"]}

    def run(*args: str, code: int = 0) -> subprocess.CompletedProcess[str]:
        cmd = [str(exe), *args, "--test-root", ROOT, "--install-dir", str(work), "--modules-dir", str(modules_dir)]
        res = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", timeout=60)
        print(f"$ wickit {' '.join(args)} -> exit {res.returncode}")
        print(res.stdout + res.stderr)
        expect(res.returncode == code, f"wickit {' '.join(args)}: exit {res.returncode}, expected {code}")
        return res

    delete_tree(ROOT)
    try:
        # 1. Refusals: nothing written.
        res = run("install", "--modules", "layers", "--ext", "+.nope", code=2)
        expect("unknown extension" in res.stderr, "refusal explains why")
        expect(subkeys(ROOT) is None, "nothing written after the refusals")

        # 2. Default selection follows what WIC already decodes on this machine.
        res = run("install", "--modules", "layers", "--dry-run")
        for ext, sample in ((".psd", samples / "rgb8_raw.psd"), (".psb", samples / "rgb8_raw.psb"),
                            (".ora", samples / "rgba8.ora"), (".kra", samples / "rgba8.kra"),
                            (".xcf", xcf_samples / "rgb_none_v0.xcf")):
            taken = windows_decodes(probe, sample)
            announced = f"default: {ext} not selected" in res.stdout
            print(f"note: {ext} decoded by another component: {taken}")
            expect(announced == taken, f"{ext}: skipped by default exactly when another decoder handles it")

        # 3. Install (forced, in case this machine had a working decoder).
        run("install", "--modules", "layers", "--ext", "+.psd,+.psb,+.ora,+.kra,+.xcf")
        for fid in ("psd", "ora", "kra", "xcf"):
            key = CLASSES + r"\CLSID" + "\\" + fmts[fid]["clsid"]
            expect(value(key, "FriendlyName") == f"WICKit {fmts[fid]['name']} Decoder", f"{fid}: decoder key written")
            got = sorted(s.upper() for s in subkeys(key + r"\Formats") or [])
            want = sorted(PIXEL_FORMATS[p] for p in fmts[fid].get("pixel_formats", ["bgra8"]))
            expect(got == want, f"{fid}: pixel formats {got}, expected {want}")
            expect(len(subkeys(key + r"\Patterns") or []) == len(fmts[fid]["patterns"]), f"{fid}: patterns written")
            expect(value(key + r"\InprocServer32", "") == str((modules_dir / "img_layers.dll").resolve()),
                   f"{fid}: InprocServer32 is img_layers.dll")
            for ext in fmts[fid]["extensions"]:
                expect(value(CLASSES + "\\" + ext, "Content Type") == fmts[fid]["mime"][0], f"{ext}: Content Type")
        run("doctor")

        # 4. Uninstall: the test root holds nothing of ours.
        run("uninstall")
        left = subkeys(CLASSES + r"\CLSID") or []
        expect(not any(fmts[f].get("clsid", "").lower() == k.lower() for f in fmts for k in left), "no WICKit CLSID left")
        expect(not (work / "install.json").exists(), "install.json removed")
    finally:
        delete_tree(ROOT)

    print(f"{len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

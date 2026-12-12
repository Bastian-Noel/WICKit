#!/usr/bin/env python3
"""Registration of img_pro in a test root (HKCU\\Software\\WICKitTest-pro-<pid>): nothing written to HKLM.

Same logic as test_web_registration.py, for img_pro:
  1. an unknown extension is refused and nothing is written;
  2. default selection: a format is planned exactly when no working Windows decoder takes its
     sample, and formats with implemented = false are never planned;
  3. install with the defaults: decoder keys, pixel formats, InprocServer32;
  4. uninstall leaves no WICKit CLSID and removes install.json.

Usage: python -I test_pro_registration.py <wickit.exe> <modules dir> <formats.toml> <wickitprobe.exe>
       <pro.e2e samples dir> <work dir>
"""

from __future__ import annotations

import json
import os
import subprocess
import sys
import tomllib
import winreg
from pathlib import Path

ROOT = rf"Software\WICKitTest-pro-{os.getpid()}"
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


def main() -> int:
    exe, modules_dir, formats_toml, probe, samples, work = (Path(a) for a in sys.argv[1:7])
    work.mkdir(parents=True, exist_ok=True)
    (work / "install.json").unlink(missing_ok=True)
    fmts = {f["id"]: f for f in tomllib.loads(formats_toml.read_text(encoding="utf-8"))["format"] if f["module"] == "pro"}
    manifest = json.loads((samples / "manifest.json").read_text(encoding="utf-8"))

    def run(*args: str, code: int = 0) -> subprocess.CompletedProcess[str]:
        cmd = [str(exe), *args, "--test-root", ROOT, "--install-dir", str(work), "--modules-dir", str(modules_dir)]
        res = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", timeout=60)
        print(f"$ wickit {' '.join(args)} -> exit {res.returncode}")
        print(res.stdout + res.stderr)
        expect(res.returncode == code, f"wickit {' '.join(args)}: exit {res.returncode}, expected {code}")
        return res

    implemented = [fid for fid, f in fmts.items() if f.get("implemented", True)]
    print("implemented formats:", implemented)

    delete_tree(ROOT)
    try:
        # 1. Unknown extension: refused, nothing written.
        res = run("install", "--modules", "pro", "--ext", "+.nope", code=2)
        expect("unknown extension" in res.stderr, "refusal explains why")
        expect(subkeys(ROOT) is None, "nothing written after the refusal")

        # 2. Default selection.
        res = run("install", "--modules", "pro", "--dry-run")
        taken_by_windows: dict[str, bool] = {}
        for fid in implemented:
            sample = next(c["name"] for c in manifest["cases"] if c["format"] == fid)
            probe_res = subprocess.run([str(probe), str(samples / sample)], capture_output=True, text=True,
                                       encoding="utf-8", timeout=60)
            taken_by_windows[fid] = probe_res.returncode == 0 and "WICKit contributors" not in probe_res.stdout  # WICKit's own decoders (installed on this machine) do not count
            print(f"note: {fid} decoded by another component: {taken_by_windows[fid]}")
            for ext in fmts[fid]["extensions"]:
                announced = f"default: {ext} not selected" in res.stdout
                expect(announced == taken_by_windows[fid], f"{ext}: skipped by default exactly when Windows decodes it")
                expect(ext in res.stdout, f"{ext}: listed in the plan")
        for fid, f in fmts.items():
            if fid not in implemented:
                for ext in f["extensions"]:
                    expect(f" {ext}" not in res.stdout.split("module pro:")[-1].split("\n")[0],
                           f"{ext}: not planned (implemented = false)")

        # 3. Install with the defaults (forcing the formats Windows would already take).
        forced = [ext for fid in implemented if taken_by_windows[fid] for ext in fmts[fid]["extensions"]]
        args = ["install", "--modules", "pro"]
        if forced:
            args += ["--ext", ",".join("+" + e for e in forced)]
        run(*args)
        for fid, f in fmts.items():
            key = CLASSES + r"\CLSID" + "\\" + f["clsid"]
            if fid not in implemented:
                expect(subkeys(key) is None, f"{fid}: not registered (implemented = false)")
                continue
            expect(value(key, "FriendlyName") == f"WICKit {f['name']} Decoder", f"{fid}: decoder key written")
            got = sorted(s.upper() for s in subkeys(key + r"\Formats") or [])
            want = sorted(PIXEL_FORMATS[p] for p in f.get("pixel_formats", ["bgra8"]))
            expect(got == want, f"{fid}: pixel formats {got}, expected {want}")
            expect(value(key + r"\InprocServer32", "") == str((modules_dir / "img_pro.dll").resolve()),
                   f"{fid}: InprocServer32 is img_pro.dll")
            for ext in f["extensions"]:
                expect(value(CLASSES + "\\" + ext, "Content Type") == f["mime"][0], f"{ext}: Content Type")
        run("doctor")

        # 4. Uninstall.
        run("uninstall")
        left = subkeys(CLASSES + r"\CLSID") or []
        expect(not any(f["clsid"].lower() == k.lower() for f in fmts.values() for k in left), "no WICKit CLSID left")
        expect(not (work / "install.json").exists(), "install.json removed")
    finally:
        delete_tree(ROOT)

    print(f"{len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

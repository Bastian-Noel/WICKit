#!/usr/bin/env python3
"""Registration of img_vector in a test root (HKCU\\Software\\WICKitTest-vector-<pid>): nothing written to HKLM.

Checks what is specific to img_vector (the generic round trip is test_registration.py):
  1. EPS needs Ghostscript (formats.toml requires_external): with WICKIT_GHOSTSCRIPT=none it is
     refused with an explanation, not selected by default, and `doctor` says why; nothing is written;
  2. default selection: .svg/.svgz are selected unless another decoder Windows uses handles SVG;
     .ai is selected (pdfium.dll next to the DLL), .eps exactly when Ghostscript is found;
  3. install: decoder keys, extensions, patterns, pixel format, InprocServer32 for SVG, AI and EPS
     (EPS only when Ghostscript is found, else installed without EPS);
  4. uninstall leaves the test root empty.

Usage: python -I test_vector_registration.py <wickit.exe> <modules dir> <formats.toml> <wickitprobe.exe>
       <vector.e2e samples dir> <work dir>
"""

from __future__ import annotations

import json
import os
import subprocess
import sys
import tomllib
import winreg
from pathlib import Path

ROOT = rf"Software\WICKitTest-vector-{os.getpid()}"
CLASSES = ROOT + r"\Classes"
BGRA8 = "{6FDDC324-4E03-4BFE-B185-3D77768DC90F}"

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
    fmts = {f["id"]: f for f in tomllib.loads(formats_toml.read_text(encoding="utf-8"))["format"]}

    def run(*args: str, code: int = 0, no_gs: bool = False, gs: str | None = None) -> subprocess.CompletedProcess[str]:
        cmd = [str(exe), *args, "--test-root", ROOT, "--install-dir", str(work), "--modules-dir", str(modules_dir)]
        env = dict(os.environ)
        if no_gs:
            env["WICKIT_GHOSTSCRIPT"] = "none"
        if gs is not None:
            env["WICKIT_GHOSTSCRIPT"] = gs
        res = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", timeout=60, env=env)
        print(f"$ wickit {' '.join(args)} -> exit {res.returncode}")
        print(res.stdout + res.stderr)
        expect(res.returncode == code, f"wickit {' '.join(args)}: exit {res.returncode}, expected {code}")
        return res

    delete_tree(ROOT)
    try:
        # 1. EPS without Ghostscript: refused with the reason, not selected, explained by doctor.
        res = run("install", "--modules", "vector", "--ext", "+.eps", code=1, no_gs=True)
        expect("Ghostscript" in res.stderr + res.stdout, ".eps: the refusal names Ghostscript")
        expect(subkeys(ROOT) is None, ".eps: nothing written after the refusal")
        res = run("install", "--modules", "vector", "--dry-run", no_gs=True)
        expect(".ai" in res.stdout and ".eps" not in res.stdout, "no Ghostscript: .ai selected, .eps not")
        res = run("doctor", no_gs=True)
        expect("unavailable   : eps" in res.stdout and "Ghostscript" in res.stdout, "doctor explains why EPS is unavailable")
        expect(subkeys(ROOT) is None, "dry run and doctor write nothing")
        # status tells the app what a format needs and whether it is missing (badge "Nécessite Ghostscript").
        res = run("status", "--json", no_gs=True)
        doc = json.loads(res.stdout)
        eps = next(f for m in doc["modules"] for f in m["formats"] if f["id"] == "eps")
        expect(eps["requires_external"] == ["ghostscript"] and eps["external_missing"] == ["ghostscript"],
               "status: eps needs Ghostscript, missing")
        expect(eps["available"] is True, "status: eps stays checkable (available ignores external components)")
        expect(all(e["catalog_default"] is True and e["default"] is False for e in eps["extensions"]),
               "status: eps not default without Ghostscript, recommended by the catalog")
        ai = next(f for m in doc["modules"] for f in m["formats"] if f["id"] == "ai")
        expect(ai["requires_external"] == [] and ai["external_missing"] == [], "status: ai needs nothing external")
        # A Ghostscript older than 10.03.1 (-dSAFER bypasses) is refused like an absent one, and said so.
        # whoami.exe stands in for it: its file version (10.0.x) is below the minimum.
        whoami = os.path.expandvars(r"%SystemRoot%\System32\whoami.exe")
        res = run("install", "--modules", "vector", "--ext", "+.eps", code=1, gs=whoami)
        expect("too old" in res.stderr + res.stdout, ".eps with a too old Ghostscript: refused, says too old")
        res = run("doctor", gs=whoami)
        expect("too old" in res.stdout, "doctor: Ghostscript too old")
        res = run("install", "--modules", "vector", "--dry-run")
        gs_found = "unavailable   : eps" not in run("doctor").stdout
        print(f"note: Ghostscript found on this machine: {gs_found}")
        expect((".eps" in res.stdout) == gs_found, ".eps selected by default exactly when Ghostscript is found")

        # 2. Default selection: SVG skipped only if the decoder Windows picks for an SVG works.
        res = subprocess.run([str(probe), str(samples / "shapes.svg")], capture_output=True, text=True,
                             encoding="utf-8", timeout=60)
        taken = res.returncode == 0 and "WICKit contributors" not in res.stdout  # WICKit's own decoders (installed on this machine) do not count
        print(f"note: SVG decoded by another WIC component: {taken}")
        res = run("install", "--modules", "vector", "--dry-run")
        announced = "default: .svg not selected" in res.stdout
        expect(announced == taken, ".svg: skipped by default exactly when another decoder handles it")

        # 3. Install (forced, so that the test does not depend on the machine).
        exts = "+.svg,+.svgz,+.ai" + (",+.eps,+.epsf,+.epsi" if gs_found else "")
        run("install", "--modules", "vector", "--ext", exts)
        svg = fmts["svg"]
        key = CLASSES + r"\CLSID" + "\\" + svg["clsid"]
        expect(value(key, "FriendlyName") == f"WICKit {svg['name']} Decoder", "svg: decoder key written")
        expect(str(value(key, "FileExtensions") or "").lower() == ".svg,.svgz", "svg: FileExtensions = .svg,.svgz")
        expect(value(key, "SupportAnimation") == 0, "svg: SupportAnimation = 0")
        got = sorted(s.upper() for s in subkeys(key + r"\Formats") or [])
        expect(got == [BGRA8], f"svg: pixel formats {got}")
        patterns = sorted(bytes(value(key + r"\Patterns" + "\\" + p, "Pattern") or b"")
                          for p in subkeys(key + r"\Patterns") or [])
        want = sorted([b"<?xml", b"<svg", b"<!--", b"<!DOCTYPE", b"\xef\xbb\xbf<?xml", b"\xef\xbb\xbf<svg", b"\x1f\x8b\x08"])
        expect(patterns == want, f"svg: patterns {patterns}")
        expect(value(key + r"\InprocServer32", "") == str((modules_dir / "img_vector.dll").resolve()),
               "svg: InprocServer32 is img_vector.dll")
        for fid, exts_want, pats in (("ai", ".ai", [b"%PDF-", b"%!PS-Adobe-"]),
                                     ("eps", ".eps,.epsf,.epsi", [b"\xc5\xd0\xd3\xc6", b"%!PS-Adobe-"])):
            key = CLASSES + r"\CLSID" + "\\" + fmts[fid]["clsid"]
            if fid == "eps" and not gs_found:
                expect(subkeys(key) is None, "eps: not registered without Ghostscript")
                continue
            expect(str(value(key, "FileExtensions") or "").lower() == exts_want, f"{fid}: FileExtensions = {exts_want}")
            got = sorted(bytes(value(key + r"\Patterns" + "\\" + p, "Pattern") or b"")
                         for p in subkeys(key + r"\Patterns") or [])
            expect(got == sorted(pats), f"{fid}: patterns {got}")
            expect(value(key + r"\InprocServer32", "") == str((modules_dir / "img_vector.dll").resolve()),
                   f"{fid}: InprocServer32 is img_vector.dll")
        for ext in (".svg", ".svgz"):
            expect(value(CLASSES + "\\" + ext, "Content Type") == "image/svg+xml", f"{ext}: Content Type")
        run("doctor")

        # 4. Uninstall: the test root holds nothing of ours.
        run("uninstall")
        left = subkeys(CLASSES + r"\CLSID") or []
        expect(not any(fmts[f].get("clsid", "").lower() == k.lower() for f in fmts for k in left),
               "no WICKit CLSID left")
        expect(not (work / "install.json").exists(), "install.json removed")
    finally:
        delete_tree(ROOT)

    print(f"{len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

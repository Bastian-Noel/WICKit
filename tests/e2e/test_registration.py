#!/usr/bin/env python3
"""Round trip of `omnicodec install / doctor / uninstall` in a test root (HKCU\\Software\\OmniCodecTest-e2e-<pid>).

Nothing is written outside that key: the CLI redirects HKLM\\SOFTWARE\\Classes and HKLM\\SOFTWARE
to <root>\\Classes and <root>\\Software. The test:
  1. seeds values other software would own (existing .tga Content Type, a foreign thumbnail
     handler on .xpm, KindMap entries...), then snapshots the whole test tree;
  2. checks --dry-run writes nothing;
  3. installs the legacy module and checks every key against docs/WINDOWS_REFERENCE.md;
  4. changes the selection (-.xpm,-.vst then +.xpm) and checks backups are restored and re-applied;
  5. simulates another program changing one of our values: doctor reports it, uninstall leaves it;
  6. uninstalls and checks the tree equals the snapshot (except the value changed in step 5).

Usage: python -I test_registration.py <omnicodec.exe> <modules dir> <formats.toml> <work dir>
"""

from __future__ import annotations

import json
import os
import subprocess
import sys
import tomllib
import winreg
from pathlib import Path

ROOT = rf"Software\OmniCodecTest-e2e-{os.getpid()}"
CLASSES = ROOT + r"\Classes"
SOFTWARE = ROOT + r"\Software"
KINDMAP = SOFTWARE + r"\Microsoft\Windows\CurrentVersion\Explorer\KindMap"
PROPHANDLERS = SOFTWARE + r"\Microsoft\Windows\CurrentVersion\PropertySystem\PropertyHandlers"
THUMB_IID = "{e357fccd-a995-4576-b01f-234630154e96}"
PHOTO_THUMB = "{C7657C4A-9F68-40fa-A4DF-96BC08EB3551}"
PHOTO_PROPS = "{a38b883c-1682-497e-97b0-0a3a9e801682}"
CATEGORY = "{7ED96837-96F0-4812-B211-F13C24117ED3}"
BGRA = "{6FDDC324-4E03-4BFE-B185-3D77768DC90F}"
RGBA64 = "{6FDDC324-4E03-4BFE-B185-3D77768DC916}"

failures: list[str] = []


def expect(cond: bool, message: str) -> None:
    if not cond:
        failures.append(message)
        print(f"FAILED: {message}")


def set_value(path: str, name: str, value, kind=winreg.REG_SZ) -> None:
    with winreg.CreateKeyEx(winreg.HKEY_CURRENT_USER, path, 0, winreg.KEY_WRITE) as k:
        winreg.SetValueEx(k, name, 0, kind, value)


def get_value(path: str, name: str):
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, path) as k:
            return winreg.QueryValueEx(k, name)
    except FileNotFoundError:
        return None


def key_exists(path: str) -> bool:
    try:
        winreg.OpenKey(winreg.HKEY_CURRENT_USER, path).Close()
        return True
    except FileNotFoundError:
        return False


def snapshot(path: str) -> dict:
    """{relative key: {value name: (type, data)}} for the whole tree."""
    out: dict = {}

    def walk(rel: str) -> None:
        full = path + ("\\" + rel if rel else "")
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, full) as k:
            values = {}
            i = 0
            while True:
                try:
                    name, data, kind = winreg.EnumValue(k, i)
                except OSError:
                    break
                values[name] = (kind, data)
                i += 1
            out[rel.lower()] = values
            subs = []
            i = 0
            while True:
                try:
                    subs.append(winreg.EnumKey(k, i))
                except OSError:
                    break
                i += 1
        for s in subs:
            walk(rel + "\\" + s if rel else s)

    walk("")
    return out


def delete_tree(path: str) -> None:
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, path, 0, winreg.KEY_ALL_ACCESS) as k:
            while True:
                try:
                    sub = winreg.EnumKey(k, 0)
                except OSError:
                    break
                delete_tree(path + "\\" + sub)
        winreg.DeleteKey(winreg.HKEY_CURRENT_USER, path)
    except FileNotFoundError:
        pass


def main() -> int:
    exe, modules_dir, formats_toml, work = (Path(a) for a in sys.argv[1:5])
    work.mkdir(parents=True, exist_ok=True)
    state_file = work / "install.json"
    state_file.unlink(missing_ok=True)
    fmts = {f["id"]: f for f in tomllib.loads(formats_toml.read_text(encoding="utf-8"))["format"]}
    vendor = tomllib.loads(formats_toml.read_text(encoding="utf-8"))["vendor"]
    dll = str((modules_dir / "img_legacy.dll").resolve())

    def run(*args: str, code: int = 0) -> subprocess.CompletedProcess[str]:
        cmd = [str(exe), *args, "--test-root", ROOT, "--install-dir", str(work), "--modules-dir", str(modules_dir)]
        res = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", timeout=60)
        print(f"$ omnicodec {' '.join(args)} -> exit {res.returncode}")
        print(res.stdout + res.stderr)
        expect(res.returncode == code, f"omnicodec {' '.join(args)}: exit {res.returncode}, expected {code}")
        return res

    delete_tree(ROOT)
    try:
        # 1. Values owned by "other software" before we install.
        set_value(CLASSES + r"\.tga", "", "OtherApp.Targa")
        set_value(CLASSES + r"\.tga", "Content Type", "image/targa")
        set_value(CLASSES + r"\.xpm\ShellEx" + "\\" + THUMB_IID, "", "{11111111-2222-3333-4444-555555555555}")
        set_value(KINDMAP, ".pcx", "document")
        set_value(CLASSES + r"\SystemFileAssociations\.pcx", "InfoTip", "prop:System.Foo")  # other software's tooltip list
        set_value(KINDMAP, ".jpg", "picture")  # unrelated entry, must survive
        set_value(CLASSES + r"\CLSID\{00000000-0000-0000-0000-000000000001}", "", "unrelated")
        before = snapshot(ROOT)

        # 2. Dry run.
        res = run("install", "--modules", "legacy", "--dry-run")
        expect("dry run: nothing written" in res.stdout, "dry run announced")
        expect(snapshot(ROOT) == before, "dry run writes nothing")
        expect(not state_file.exists(), "dry run writes no install.json")

        # 3. Install the defaults of the legacy module.
        run("install", "--modules", "legacy")
        expect(state_file.exists(), "install.json written")
        state = json.loads(state_file.read_text(encoding="utf-8"))
        expect(state["root"] == f"test:{ROOT}", "install.json bound to the test root")
        exts = state["modules"][0]["extensions"]
        expect(".tga" in exts and ".pbm" in exts and ".xpm" in exts, f"default extensions installed: {exts}")

        for fid in ("tga", "pcx", "xpm", "pbm", "pgm", "ppm", "pam"):
            f = fmts[fid]
            clsid = f["clsid"]
            key = CLASSES + r"\CLSID" + "\\" + clsid
            expect(get_value(key + r"\InprocServer32", "") == (dll, winreg.REG_SZ), f"{fid}: InprocServer32 = {dll}")
            expect(get_value(key + r"\InprocServer32", "ThreadingModel") == ("Both", winreg.REG_SZ), f"{fid}: ThreadingModel")
            expect(get_value(key, "ContainerFormat") == (f["container"], winreg.REG_SZ), f"{fid}: ContainerFormat")
            expect(get_value(key, "Vendor") == (vendor, winreg.REG_SZ), f"{fid}: Vendor")
            expect(get_value(key, "FileExtensions") == (",".join(f["extensions"]), winreg.REG_SZ), f"{fid}: FileExtensions")
            expect(get_value(key, "MimeTypes") == (",".join(f["mime"]), winreg.REG_SZ), f"{fid}: MimeTypes")
            for flag, want in (("SupportAnimation", 0), ("SupportMultiframe", 0), ("SupportLossless", 1), ("SupportChromaKey", 0)):
                expect(get_value(key, flag) == (want, winreg.REG_DWORD), f"{fid}: {flag} = {want} (REG_DWORD)")
            expect(key_exists(key + r"\Formats" + "\\" + BGRA), f"{fid}: Formats\\32bppBGRA")
            expect(key_exists(key + r"\Formats" + "\\" + RGBA64) == (fid in ("pgm", "ppm", "pam")), f"{fid}: Formats\\64bppRGBA")
            for i, p in enumerate(f.get("patterns", [])):
                raw = bytes.fromhex(p["pattern"]) if "pattern" in p else p["text"].encode("ascii")
                pk = key + rf"\Patterns\{i}"
                expect(get_value(pk, "Position") == (p["position"], winreg.REG_DWORD), f"{fid}: pattern {i} Position")
                expect(get_value(pk, "Length") == (len(raw), winreg.REG_DWORD), f"{fid}: pattern {i} Length")
                expect(get_value(pk, "Pattern") == (raw, winreg.REG_BINARY), f"{fid}: pattern {i} bytes")
                mask = bytes.fromhex(p["mask"]) if "mask" in p else b"\xff" * len(raw)
                expect(get_value(pk, "Mask") == (mask, winreg.REG_BINARY), f"{fid}: pattern {i} Mask")
            inst = CLASSES + rf"\CLSID\{CATEGORY}\Instance" + "\\" + clsid
            expect(get_value(inst, "CLSID") == (clsid, winreg.REG_SZ), f"{fid}: category instance")
            for ext in f["extensions"]:
                expect(get_value(CLASSES + "\\" + ext, "Content Type") == (f["mime"][0], winreg.REG_SZ), f"{ext}: Content Type")
                expect(get_value(CLASSES + "\\" + ext, "PerceivedType") == ("image", winreg.REG_SZ), f"{ext}: PerceivedType")
                expect(get_value(CLASSES + "\\" + ext + r"\ShellEx" + "\\" + THUMB_IID, "") == (PHOTO_THUMB, winreg.REG_SZ), f"{ext}: thumbnail provider")
                expect(get_value(PROPHANDLERS + "\\" + ext, "") == (PHOTO_PROPS, winreg.REG_SZ), f"{ext}: property handler")
                expect(get_value(KINDMAP, ext) == ("picture", winreg.REG_SZ), f"{ext}: KindMap")
                for name in ("FullDetails", "PreviewDetails", "InfoTip", "ExtendedTileInfo"):
                    got = get_value(CLASSES + r"\SystemFileAssociations" + "\\" + ext, name)
                    expect(got is not None and got[1] == winreg.REG_SZ and got[0].startswith("prop:System."), f"{ext}: {name}")
                full = get_value(CLASSES + r"\SystemFileAssociations" + "\\" + ext, "FullDetails")
                for prop in ("System.Image.Dimensions", "System.Image.BitDepth", "System.Photo.CameraModel", "System.Photo.DateTaken"):
                    expect(full is not None and prop in full[0], f"{ext}: FullDetails lists {prop}")
        expect(get_value(CLASSES + r"\.tga", "") == ("OtherApp.Targa", winreg.REG_SZ), ".tga ProgID untouched")

        res = run("doctor")
        expect("doctor: OK" in res.stdout, "doctor OK after install")

        # Re-running install changes nothing.
        after_install = snapshot(ROOT)
        run("install", "--modules", "legacy")
        expect(snapshot(ROOT) == after_install, "install is idempotent")

        # 4. Uncheck .xpm and .vst: backups restored, the TGA decoder lists 3 extensions.
        run("install", "--ext", "-.xpm,-.vst")
        expect(get_value(CLASSES + r"\.xpm\ShellEx" + "\\" + THUMB_IID, "") == ("{11111111-2222-3333-4444-555555555555}", winreg.REG_SZ),
               ".xpm: foreign thumbnail handler restored")
        expect(not key_exists(CLASSES + rf"\CLSID\{fmts['xpm']['clsid']}"), ".xpm: decoder removed (no extension left)")
        expect(get_value(KINDMAP, ".vst") is None, ".vst: KindMap entry removed")
        expect(not key_exists(CLASSES + r"\.vst"), ".vst: key created by us removed")
        expect(get_value(CLASSES + rf"\CLSID\{fmts['tga']['clsid']}", "FileExtensions") == (".tga,.icb,.vda", winreg.REG_SZ),
               "TGA decoder lists the remaining extensions")
        run("install", "--ext", "+.xpm")
        expect(get_value(CLASSES + r"\.xpm\ShellEx" + "\\" + THUMB_IID, "") == (PHOTO_THUMB, winreg.REG_SZ), ".xpm re-enabled")

        # 5. Another program takes over .pcx in KindMap after us.
        set_value(KINDMAP, ".pcx", "other-program")
        res = run("doctor", code=1)
        expect("changed by another program" in res.stdout and ".pcx" in res.stdout, "doctor reports the changed value")

        # 6. Uninstall: everything back, except the value the other program owns now.
        res = run("uninstall")
        expect("left as is" in res.stdout, "uninstall warns about the changed value")
        expect(not state_file.exists(), "install.json removed after a full uninstall")
        after = snapshot(ROOT)
        expected = json.loads(json.dumps(before, default=str))
        expected_after = json.loads(json.dumps(after, default=str))
        kindmap_rel = KINDMAP[len(ROOT) + 1:].lower()
        expect(expected_after.get(kindmap_rel, {}).get(".pcx") == [1, "other-program"], "changed value left in place")
        expected.setdefault(kindmap_rel, {})[".pcx"] = [1, "other-program"]
        if expected_after != expected:
            for k in sorted(set(expected) | set(expected_after)):
                if expected.get(k) != expected_after.get(k):
                    print(f"  diff {k!r}: before {expected.get(k)} / after {expected_after.get(k)}")
        expect(expected_after == expected, "registry tree identical to the snapshot after uninstall")
    finally:
        delete_tree(ROOT)

    print(f"{len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

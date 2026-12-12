#!/usr/bin/env python3
"""omnicodec Explorer context menu (docs/WINDOWS_INTEGRATION.md §6.5): install --context-menu / uninstall --context-menu,
in a test root (HKCU\\Software\\OmniCodecTest-menu-<pid>) and <work>; nothing on the machine changes.

  0. nothing is registered unless asked for;
  1. install --modules legacy --context-menu: for each extension of the module, the verbs
     SystemFileAssociations\\<ext>\\shell\\OmniCodec.ConvertPng / OmniCodec.ConvertJpeg (MUIVerb, Icon, command running
     the windowless converter with the file as %1); status.context_menu; running again changes nothing;
  2. a module change follows: removing an extension removes its verbs (and the keys we created for them), another
     program's verb on the same extension is never touched;
  3. the registered command, run the way Explorer runs it, converts a file (BMP -> PNG / JPEG);
  4. uninstall --context-menu: verbs gone, modules stay; uninstall: registry identical to the snapshot taken before;
  5. install again, then runtime install --from: the verbs follow the runtime; uninstall --all: identical again.

Usage: python -I test_context_menu.py <omnicodec.exe> <omniconvert.exe> <img_legacy.dll> <formats.toml> <work dir>
"""

from __future__ import annotations

import json
import os
import shutil
import struct
import subprocess
import sys
import tomllib
import winreg
from pathlib import Path

ROOT = rf"Software\OmniCodecTest-menu-{os.getpid()}"
CLASSES = ROOT + r"\Classes"

failures: list[str] = []


def expect(cond: bool, message: str) -> None:
    if not cond:
        failures.append(message)
        print(f"FAILED: {message}")


def get_value(path: str, name: str = ""):
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, path) as k:
            return winreg.QueryValueEx(k, name)
    except FileNotFoundError:
        return None


def key_exists(path: str) -> bool:
    try:
        winreg.CloseKey(winreg.OpenKey(winreg.HKEY_CURRENT_USER, path))
        return True
    except FileNotFoundError:
        return False


def set_value(path: str, name: str, value, kind=winreg.REG_SZ) -> None:
    with winreg.CreateKeyEx(winreg.HKEY_CURRENT_USER, path, 0, winreg.KEY_WRITE) as k:
        winreg.SetValueEx(k, name, 0, kind, value)


def snapshot(path: str) -> dict:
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


def same(a: dict, b: dict, what: str) -> bool:
    # The empty Software\\... parents of a test root are not removed (HKLM\\SOFTWARE always exists): ignored.
    a, b = ({k: v for k, v in d.items() if v or not k.startswith("software")} for d in (a, b))
    if a == b:
        return True
    for k in sorted(set(a) | set(b)):
        if a.get(k) != b.get(k):
            print(f"  {what}: key {k!r}: {a.get(k)} != {b.get(k)}")
    return False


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


def run(exe: Path, *args: str, code: int = 0) -> dict | None:
    cmd = [str(exe), *args, "--json", "--test-root", ROOT]
    res = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", timeout=120)
    print(f"$ omnicodec {' '.join(args)} --json -> exit {res.returncode}")
    print(res.stdout[:2500])
    print(res.stderr[:1500])
    expect(res.returncode == code, f"omnicodec {' '.join(args)}: exit {res.returncode}, expected {code}")
    try:
        return json.loads(res.stdout)
    except json.JSONDecodeError as e:
        expect(False, f"omnicodec {' '.join(args)}: stdout is not one JSON document ({e})")
        return None


def run(exe: Path, *args: str, code: int = 0) -> dict | None:
    cmd = [str(exe), *args, "--json", "--test-root", ROOT]
    res = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", timeout=120)
    print(f"$ omnicodec {' '.join(args)} --json -> exit {res.returncode}")
    print(res.stdout[:1500])
    print(res.stderr[:1000])
    expect(res.returncode == code, f"omnicodec {' '.join(args)}: exit {res.returncode}, expected {code}")
    try:
        return json.loads(res.stdout)
    except json.JSONDecodeError as e:
        expect(False, f"omnicodec {' '.join(args)}: stdout is not one JSON document ({e})")
        return None


VERBS = {"OmniCodec.ConvertPng": "png", "OmniCodec.ConvertJpeg": "jpeg"}


def verb_key(ext: str, verb: str) -> str:
    return CLASSES + "\\SystemFileAssociations\\" + ext + "\\shell\\" + verb


def write_bmp(path: Path) -> None:
    w, h = 4, 3
    row = (w * 3 + 3) & ~3
    data = b""
    for y in reversed(range(h)):  # BMP is bottom-up
        data += b"".join(bytes((200, 20 * y, 10 * x)) for x in range(w)) + b"\0" * (row - w * 3)
    header = struct.pack("<2sIHHI", b"BM", 54 + len(data), 0, 0, 54)
    info = struct.pack("<IiiHHIIiiII", 40, w, h, 1, 24, 0, len(data), 2835, 2835, 0, 0)
    path.write_bytes(header + info + data)


def main() -> int:
    exe, conv, legacy_dll, formats_toml, work = (Path(a) for a in sys.argv[1:6])
    fmts = tomllib.loads(formats_toml.read_text(encoding="utf-8"))
    if work.exists():
        shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    package = work / "package"
    (package / "tools").mkdir(parents=True)
    (package / "modules").mkdir()
    (package / "icons").mkdir()
    shutil.copy2(exe, package / "tools" / exe.name)
    shutil.copy2(conv, package / "tools" / conv.name)
    shutil.copy2(legacy_dll, package / "modules" / legacy_dll.name)
    for dll in exe.parent.glob("clang_rt.asan*.dll"):
        shutil.copy2(dll, package / "tools" / dll.name)
        shutil.copy2(dll, package / "modules" / dll.name)
    pkg_exe = package / "tools" / exe.name
    rt = work / "rt"
    legacy_exts = [e for f in fmts["format"] if f["module"] == "legacy" for e in f["extensions"]]

    delete_tree(ROOT)
    try:
        # Another program already has a verb on .pcx.
        set_value(CLASSES + r"\SystemFileAssociations\.pcx\shell\other\command", "", r"C:\other.exe %1")
        before = snapshot(ROOT)

        # 0. Nothing unless asked.
        doc = run(pkg_exe, "install", "--modules", "legacy")
        expect(not any(key_exists(verb_key(e, v)) for e in legacy_exts for v in VERBS), "install without --context-menu: no verb")
        expect(doc is not None and "context_menu" not in doc, "install without --context-menu: no context_menu field")
        run(pkg_exe, "uninstall")
        expect(same(snapshot(ROOT), before, "after uninstall"), "uninstall: registry identical to the start")

        # 1. install --context-menu
        doc = run(pkg_exe, "install", "--modules", "legacy", "--context-menu")
        conv_path = package / "tools" / conv.name
        for ext in legacy_exts:
            for verb, target in VERBS.items():
                k = verb_key(ext, verb)
                expect(key_exists(k), f"{ext}: {verb} exists")
                expect(get_value(k, "MUIVerb") is not None and get_value(k, "MUIVerb")[0], f"{ext}: {verb} MUIVerb")
                expect(get_value(k, "Icon") == (f'"{conv_path}",0', winreg.REG_SZ), f"{ext}: {verb} Icon")
                expect(get_value(k + r"\command") == (f'"{conv_path}" --to {target} "%1"', winreg.REG_SZ),
                       f"{ext}: {verb} command ({get_value(k + chr(92) + 'command')})")
        expect(set((doc or {}).get("context_menu", {}).get("extensions", [])) == set(legacy_exts), "install: context_menu.extensions")
        doc = run(pkg_exe, "status")
        cm = (doc or {}).get("context_menu", {})
        expect(cm.get("enabled") is True and set(cm.get("extensions", [])) == set(legacy_exts), f"status: context_menu ({cm})")
        snap = snapshot(ROOT)
        run(pkg_exe, "install", "--context-menu")
        expect(snapshot(ROOT) == snap, "install --context-menu again: registry unchanged")
        doc = run(pkg_exe, "doctor")
        expect(doc is not None and not any(i["severity"] == "error" for i in doc.get("issues", [])), "doctor: no error")

        # 2. A module change follows.
        run(pkg_exe, "install", "--ext", "-.xpm")
        expect(not key_exists(CLASSES + r"\SystemFileAssociations\.xpm"), ".xpm removed: verbs and the keys created for them are gone")
        expect(key_exists(verb_key(".pcx", "OmniCodec.ConvertPng")), ".pcx: verbs still there")
        expect(key_exists(CLASSES + r"\SystemFileAssociations\.pcx\shell\other\command"), ".pcx: the other program's verb is untouched")

        # 3. The registered command, as Explorer runs it.
        bmp = work / "sample.bmp"
        write_bmp(bmp)
        for verb, target in VERBS.items():
            command = get_value(verb_key(".pcx", verb) + r"\command")[0].replace("%1", str(bmp))
            res = subprocess.run(command, capture_output=True, timeout=60)
            expect(res.returncode == 0, f"{verb}: command exit {res.returncode}")
        expect((work / "sample.png").is_file() and (work / "sample.jpg").is_file(), "the verbs converted the BMP to PNG and JPEG")
        res = subprocess.run(
            get_value(verb_key(".pcx", "OmniCodec.ConvertPng") + r"\command")[0].replace("%1", str(bmp)), capture_output=True, timeout=60)
        expect((work / "sample (2).png").is_file(), "a second run does not overwrite: sample (2).png")

        # 4. uninstall --context-menu, then uninstall.
        run(pkg_exe, "uninstall", "--context-menu")
        expect(not any(key_exists(verb_key(e, v)) for e in legacy_exts for v in VERBS), "uninstall --context-menu: verbs gone")
        expect(get_value(CLASSES + r"\.pcx", "Content Type") is not None, "uninstall --context-menu: the module is still registered")
        doc = run(pkg_exe, "status")
        expect((doc or {}).get("context_menu", {}).get("enabled") is False, "status: context menu disabled")
        doc = run(pkg_exe, "uninstall", "--context-menu")
        expect(doc is not None and doc.get("ok") is True, "uninstall --context-menu twice: ok")
        run(pkg_exe, "install", "--context-menu")
        run(pkg_exe, "uninstall")
        expect(same(snapshot(ROOT), before, "after uninstall"), "uninstall: registry identical to the start (verbs follow the modules)")

        # 5. runtime install, uninstall --all.
        run(pkg_exe, "install", "--modules", "legacy", "--context-menu")
        run(pkg_exe, "runtime", "install", "--from", str(package), "--runtime-dir", str(rt))
        rt_conv = rt / "tools" / conv.name
        expect((rt_conv).is_file(), "runtime install: converter copied")
        expect(get_value(verb_key(".tga", "OmniCodec.ConvertPng") + r"\command") == (f'"{rt_conv}" --to png "%1"', winreg.REG_SZ),
               "runtime install: the verbs run the runtime's converter")
        run(rt / "tools" / exe.name, "uninstall", "--all")
        expect(not key_exists(CLASSES + r"\SystemFileAssociations\.tga"), "uninstall --all: verbs gone")
        expect(same(snapshot(ROOT), before, "after uninstall --all"), "uninstall --all: registry identical to the start")
    finally:
        delete_tree(ROOT)

    if failures:
        print(f"\n{len(failures)} failure(s)")
        return 1
    print("context menu e2e: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())

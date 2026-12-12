#!/usr/bin/env python3
"""wickit "Open with" entry (docs/WINDOWS_INTEGRATION.md §6.7), in a test root (HKCU\\Software\\WICKitTest-openwith-<pid>)
and <work>; nothing on the machine changes.

  0. Portable mode (runtime without the app): nothing is registered, `install --open-with` is refused;
  1. Installer mode (runtime install --app): `install --modules legacy` registers by default the ProgID WICKit.Image
     (shell\\open\\command = "<runtime>\\WICKit.exe" "%1") and the value WICKit.Image in
     <ext>\\OpenWithProgids of every image extension; the default program of an extension and another program's
     OpenWithProgids value never change; status.open_with; running again changes nothing; doctor has no error;
  2. a module change follows (an extension removed loses its value and the keys created for it);
  3. uninstall --open-with: everything gone, modules stay, not registered again by a later install, back with --open-with;
  4. uninstall --all: registry identical to the snapshot taken before.

Usage: python -I test_open_with.py <wickit.exe> <img_legacy.dll> <formats.toml> <work dir>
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

ROOT = rf"Software\WICKitTest-openwith-{os.getpid()}"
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
    print(f"$ wickit {' '.join(args)} --json -> exit {res.returncode}")
    print(res.stdout[:2500])
    print(res.stderr[:1500])
    expect(res.returncode == code, f"wickit {' '.join(args)}: exit {res.returncode}, expected {code}")
    try:
        return json.loads(res.stdout)
    except json.JSONDecodeError as e:
        expect(False, f"wickit {' '.join(args)}: stdout is not one JSON document ({e})")
        return None


def run(exe: Path, *args: str, code: int = 0) -> dict | None:
    cmd = [str(exe), *args, "--json", "--test-root", ROOT]
    res = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", timeout=120)
    print(f"$ wickit {' '.join(args)} --json -> exit {res.returncode}")
    print(res.stdout[:1500])
    print(res.stderr[:1000])
    expect(res.returncode == code, f"wickit {' '.join(args)}: exit {res.returncode}, expected {code}")
    try:
        return json.loads(res.stdout)
    except json.JSONDecodeError as e:
        expect(False, f"wickit {' '.join(args)}: stdout is not one JSON document ({e})")
        return None


PROG = "WICKit.Image"


def owp(ext: str) -> str:
    return CLASSES + "\\" + ext + "\\OpenWithProgids"


def main() -> int:
    exe, legacy_dll, formats_toml, work = (Path(a) for a in sys.argv[1:5])
    fmts = tomllib.loads(formats_toml.read_text(encoding="utf-8"))
    if work.exists():
        shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    package = work / "package"
    (package / "tools").mkdir(parents=True)
    (package / "modules").mkdir()
    (package / "icons").mkdir()
    shutil.copy2(exe, package / "tools" / exe.name)
    shutil.copy2(legacy_dll, package / "modules" / legacy_dll.name)
    for dll in exe.parent.glob("clang_rt.asan*.dll"):
        shutil.copy2(dll, package / "tools" / dll.name)
        shutil.copy2(dll, package / "modules" / dll.name)
    pkg_exe = package / "tools" / exe.name
    rt = work / "rt"
    rt_exe = rt / "tools" / exe.name
    app = work / "WICKit.exe"
    app.write_bytes(b"MZ fake app")
    legacy = [f for f in fmts["format"] if f["module"] == "legacy"]
    picture_exts = [e for f in legacy if f.get("kind", "picture") == "picture" for e in f["extensions"]]
    all_exts = [e for f in legacy for e in f["extensions"]]
    expect(len(picture_exts) > 3, "the legacy module has image extensions")

    delete_tree(ROOT)
    try:
        # Another program is the default for .pcx and also offers itself in "Open with".
        set_value(CLASSES + r"\.pcx", "", "Other.Pcx")
        set_value(CLASSES + r"\.pcx\OpenWithProgids", "Other.Pcx", "")
        before = snapshot(ROOT)

        # 0. Portable: nothing, and an explicit request is refused.
        run(pkg_exe, "runtime", "install", "--from", str(package), "--runtime-dir", str(rt))
        doc = run(rt_exe, "install", "--modules", "legacy")
        expect(not key_exists(CLASSES + "\\" + PROG), "portable: no ProgID")
        expect(all(get_value(owp(e), PROG) is None for e in all_exts), "portable: no OpenWithProgids value")
        expect(doc is not None and "open_with" not in doc, "portable: no open_with field")
        doc = run(rt_exe, "install", "--open-with", code=1)
        expect(doc is not None and doc.get("error") == "open_with_portable", "portable: --open-with is refused (open_with_portable)")
        doc = run(rt_exe, "status")
        ow = (doc or {}).get("open_with", {})
        expect(ow.get("available") is False and ow.get("enabled") is False, f"status portable: open_with ({ow})")
        run(rt_exe, "uninstall", "--all")
        expect(same(snapshot(ROOT), before, "after portable uninstall"), "portable: registry identical to the start")

        # 1. Installer mode: registered by default.
        run(pkg_exe, "runtime", "install", "--from", str(package), "--runtime-dir", str(rt), "--app", str(app),
            "--shortcut-dir", str(work / "startmenu"))
        expect((rt / "WICKit.exe").is_file(), "installer: app copied")
        doc = run(rt_exe, "install", "--modules", "legacy")
        rt_app = rt / "WICKit.exe"
        expect(get_value(CLASSES + "\\" + PROG + r"\shell\open\command") == (f'"{rt_app}" "%1"', winreg.REG_SZ),
               f"ProgID command ({get_value(CLASSES + chr(92) + PROG + chr(92) + 'shell' + chr(92) + 'open' + chr(92) + 'command')})")
        expect(not key_exists(CLASSES + "\\" + PROG + r"\DefaultIcon"),
               "ProgID has no DefaultIcon (it would make the icon pack skip the extensions)")
        for ext in picture_exts:
            v = get_value(owp(ext), PROG)
            expect(v is not None and v == ("", winreg.REG_SZ), f"{ext}: OpenWithProgids\\{PROG} = '' REG_SZ ({v})")
        for ext in all_exts:
            if ext not in picture_exts:
                expect(get_value(owp(ext), PROG) is None, f"{ext}: not an image, no entry")
        expect(get_value(CLASSES + r"\.pcx", "") == ("Other.Pcx", winreg.REG_SZ), ".pcx: the default program is unchanged")
        expect(get_value(owp(".pcx"), "Other.Pcx") is not None, ".pcx: the other program's OpenWithProgids value is untouched")
        for ext in picture_exts:  # the default program is never set by this entry
            d = get_value(CLASSES + "\\" + ext, "")
            expect(d is None or d[0] != PROG, f"{ext}: (default) is not {PROG}")
        expect(set((doc or {}).get("open_with", {}).get("extensions", [])) == set(picture_exts), "install: open_with.extensions")
        doc = run(rt_exe, "status")
        ow = (doc or {}).get("open_with", {})
        expect(ow.get("enabled") is True and ow.get("available") is True and set(ow.get("extensions", [])) == set(picture_exts),
               f"status: open_with ({ow})")
        snap = snapshot(ROOT)
        run(rt_exe, "install")
        expect(snapshot(ROOT) == snap, "install again: registry unchanged")
        doc = run(rt_exe, "doctor")
        expect(doc is not None and not any(i["severity"] == "error" for i in doc.get("issues", [])), "doctor: no error")

        # 2. A module change follows.
        run(rt_exe, "install", "--ext", "-.xpm")
        expect(get_value(owp(".xpm"), PROG) is None, ".xpm removed: no entry")
        expect(not key_exists(CLASSES + r"\.xpm"), ".xpm removed: the keys created for it are gone")
        expect(get_value(owp(".tga"), PROG) is not None, ".tga: entry still there")

        # 3. uninstall --open-with.
        run(rt_exe, "uninstall", "--open-with")
        expect(not key_exists(CLASSES + "\\" + PROG), "uninstall --open-with: ProgID gone")
        expect(all(get_value(owp(e), PROG) is None for e in picture_exts), "uninstall --open-with: values gone")
        expect(get_value(owp(".pcx"), "Other.Pcx") is not None, "uninstall --open-with: the other program's value stays")
        expect(get_value(CLASSES + r"\.pcx", "") == ("Other.Pcx", winreg.REG_SZ), "uninstall --open-with: default program unchanged")
        expect(get_value(CLASSES + r"\.tga", "Content Type") is not None, "uninstall --open-with: modules stay")
        doc = run(rt_exe, "uninstall", "--open-with")
        expect(doc is not None and doc.get("ok") is True, "uninstall --open-with twice: ok")
        run(rt_exe, "install")
        expect(not key_exists(CLASSES + "\\" + PROG), "install after turning it off: not registered again")
        doc = run(rt_exe, "status")
        ow = (doc or {}).get("open_with", {})
        expect(ow.get("enabled") is False and ow.get("turned_off") is True, f"status: turned off ({ow})")
        run(rt_exe, "install", "--open-with")
        expect(key_exists(CLASSES + "\\" + PROG) and get_value(owp(".tga"), PROG) is not None, "install --open-with: back")

        # A value changed by another program since: left as is.
        set_value(owp(".tga"), PROG, "changed")
        run(rt_exe, "uninstall", "--open-with")
        expect(get_value(owp(".tga"), PROG) == ("changed", winreg.REG_SZ), "a value changed by another program is left")
        delete_tree(owp(".tga"))
        run(rt_exe, "install", "--open-with")

        # 4. uninstall --all.
        run(rt_exe, "uninstall", "--all")
        expect(same(snapshot(ROOT), before, "after uninstall --all"), "uninstall --all: registry identical to the start")
    finally:
        delete_tree(ROOT)

    if failures:
        print(f"\n{len(failures)} failure(s)")
        return 1
    print("open with e2e: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())

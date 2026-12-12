#!/usr/bin/env python3
"""omnicodec icon pack (docs/WINDOWS_INTEGRATION.md §6.4): install --icons / uninstall --icons, in a test
root (HKCU\\Software\\OmniCodecTest-icons-<pid>) and <work>; nothing on the machine changes.

  1. install --modules legacy --icons: ProgID OmniCodec.<ext> (FriendlyTypeName, DefaultIcon = <icons>\\<logo>.ico),
     OpenWithProgids, extension default; the logo of a family (.icb -> tga, .pnm -> ppm);
  2. an extension that already has an icon (.pcx), and one associated to a program without icon (.xpm), are left
     untouched and reported in "skipped";
  3. running it again changes nothing; status --json icons;
  4. uninstall --icons: the pack is gone, the modules stay; the pre-existing values are back;
  5. install --icons, then runtime install --from: icons copied, DefaultIcon follows the runtime folder;
  6. uninstall --all from the runtime: the registry tree is identical to the snapshot taken before everything;
  7. --replace-icons (docs/WINDOWS_INTEGRATION.md §6.4): the icon a program already provides is replaced only when asked
     (by extension, or for all), the association is never changed, status.icons.replaced lists it, and the original
     icon comes back exactly (replace=none, uninstall --icons, uninstall --all, a value changed by another program is
     left alone); the request survives `runtime install`.
  8. --icons-exclude: extensions left out of the pack get no icon; kept by status, later runs and module updates.

Usage: python -I test_icons.py <omnicodec.exe> <img_legacy.dll> <formats.toml> <ico dir> <work dir>
"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import tomllib
import winreg
from pathlib import Path

ROOT = rf"Software\OmniCodecTest-icons-{os.getpid()}"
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


def icon_of(ext: str):
    """(ProgID, icon path) the way the shell resolves them in the test root."""
    prog = get_value(CLASSES + "\\" + ext)
    if not prog or not prog[0]:
        return None
    icon = get_value(CLASSES + "\\" + prog[0] + r"\DefaultIcon")
    return prog[0], (icon[0] if icon else None)


def main() -> int:
    exe, legacy_dll, formats_toml, ico_dir, work = (Path(a) for a in sys.argv[1:6])
    fmts = tomllib.loads(formats_toml.read_text(encoding="utf-8"))
    if work.exists():
        shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)

    package = work / "package"
    (package / "tools").mkdir(parents=True)
    (package / "modules").mkdir()
    shutil.copy2(exe, package / "tools" / exe.name)
    shutil.copy2(legacy_dll, package / "modules" / legacy_dll.name)
    for dll in exe.parent.glob("clang_rt.asan*.dll"):
        shutil.copy2(dll, package / "tools" / dll.name)
        shutil.copy2(dll, package / "modules" / dll.name)
    shutil.copytree(ico_dir, package / "icons")
    pkg_exe = package / "tools" / exe.name
    rt = work / "rt"

    legacy_exts = [e for f in fmts["format"] if f["module"] == "legacy" for e in f["extensions"]]
    logos = {}
    for f in fmts["format"]:
        for e in f["extensions"]:
            logos[e] = f.get("icon_overrides", {}).get(e, f.get("icon"))

    delete_tree(ROOT)
    try:
        # What the machine has before: .pcx already shows an icon, .xpm belongs to a program with no icon.
        set_value(CLASSES + r"\.pcx", "", "PCXFile")
        set_value(CLASSES + r"\PCXFile\DefaultIcon", "", r"C:\Windows\system32\shell32.dll,1")
        set_value(CLASSES + r"\.xpm", "", "SomeEditor.xpm")
        set_value(CLASSES + r"\SomeEditor.xpm\shell\open\command", "", r"C:\editor.exe %1")
        before = snapshot(ROOT)

        # 0. Icons are never registered unless asked for.
        doc = run(pkg_exe, "install", "--modules", "legacy")
        expect(not key_exists(CLASSES + r"\OmniCodec.tga"), "install without --icons: no ProgID")
        expect(doc is not None and "icons" not in doc, "install without --icons: no icons field")
        doc = run(pkg_exe, "uninstall")
        expect(same(snapshot(ROOT), before, "after uninstall"), "uninstall: registry identical to the start")

        # 1-2. install --icons
        doc = run(pkg_exe, "install", "--modules", "legacy", "--icons")
        icons = (doc or {}).get("icons", {})
        for ext in legacy_exts:
            logo = logos[ext]
            if ext in (".pcx", ".xpm"):
                continue
            prog, path = icon_of(ext) or (None, None)
            expect(prog == "OmniCodec." + ext[1:], f"{ext}: default ProgID is ours")
            expect(path is not None and Path(path) == package / "icons" / f"{logo}.ico", f"{ext}: DefaultIcon -> {logo}.ico")
            expect(path is not None and Path(path).is_file(), f"{ext}: the .ico file exists")
            expect(get_value(CLASSES + r"\OmniCodec." + ext[1:], "FriendlyTypeName") is not None, f"{ext}: FriendlyTypeName")
            expect(get_value(CLASSES + "\\" + ext + r"\OpenWithProgids", "OmniCodec." + ext[1:]) is not None,
                   f"{ext}: OpenWithProgids")
            expect(ext in icons.get("registered", []), f"{ext}: reported as registered")
        expect(icon_of(".icb") and Path(icon_of(".icb")[1]).name == "tga.ico", ".icb uses the TGA logo")
        expect(icon_of(".pnm") and Path(icon_of(".pnm")[1]).name == "ppm.ico", ".pnm uses the PNM logo")
        # An icon that Windows already shows is not replaced; neither is a program's association.
        expect(get_value(CLASSES + r"\.pcx") == ("PCXFile", winreg.REG_SZ), ".pcx: default untouched")
        expect(not key_exists(CLASSES + r"\OmniCodec.pcx"), ".pcx: no ProgID of ours")
        expect(get_value(CLASSES + r"\.pcx\OpenWithProgids", "OmniCodec.pcx") is None, ".pcx: not in OpenWithProgids")
        expect(get_value(CLASSES + r"\.xpm") == ("SomeEditor.xpm", winreg.REG_SZ), ".xpm: association untouched")
        expect(not key_exists(CLASSES + r"\OmniCodec.xpm"), ".xpm: no ProgID of ours")
        skipped = {s["ext"]: s["reason"] for s in icons.get("skipped", [])}
        expect(skipped.get(".pcx") == "has_icon", f".pcx skipped: has_icon ({skipped})")
        expect(skipped.get(".xpm") == "associated", f".xpm skipped: associated ({skipped})")

        # 3. status, idempotence.
        doc = run(pkg_exe, "status")
        ic = (doc or {}).get("icons", {})
        expect(ic.get("enabled") is True and ".tga" in ic.get("extensions", []) and ".pcx" not in ic.get("extensions", []),
               "status: icons enabled with the registered extensions")
        expect(Path(ic.get("dir") or "") == package / "icons", "status: icons dir")
        snap = snapshot(ROOT)
        run(pkg_exe, "install", "--icons")
        expect(snapshot(ROOT) == snap, "install --icons again: registry unchanged")
        doc = run(pkg_exe, "doctor")
        expect(doc is not None and not any(i["severity"] == "error" for i in doc.get("issues", [])), "doctor: no error")

        # A program that takes the extension afterwards: its association is not restored over.
        set_value(CLASSES + r"\.tga", "", "Other.tga")

        # 4. uninstall --icons: the modules stay.
        run(pkg_exe, "uninstall", "--icons")
        expect(not key_exists(CLASSES + r"\OmniCodec.tga"), "uninstall --icons: ProgID gone")
        expect(get_value(CLASSES + r"\.tga") == ("Other.tga", winreg.REG_SZ), "uninstall --icons: a changed value is left")
        expect(get_value(CLASSES + r"\.icb") is None or get_value(CLASSES + r"\.icb")[0] == "", ".icb: default restored")
        expect(get_value(CLASSES + r"\.icb\OpenWithProgids", "OmniCodec.icb") is None, ".icb: OpenWithProgids value gone")
        expect(get_value(CLASSES + r"\.icb", "Content Type") is not None, "uninstall --icons: the module is still registered")
        doc = run(pkg_exe, "status")
        expect((doc or {}).get("icons", {}).get("enabled") is False, "status: icons disabled")
        doc = run(pkg_exe, "uninstall", "--icons")
        expect(doc is not None and doc.get("ok") is True, "uninstall --icons twice: ok")
        run(pkg_exe, "uninstall")
        delete_tree(CLASSES + r"\.tga")
        delete_tree(CLASSES + r"\Other.tga")
        before = snapshot(ROOT)

        # 5. install --icons from the package, then runtime install: the icons follow the runtime.
        run(pkg_exe, "install", "--modules", "legacy", "--icons")
        doc = run(pkg_exe, "runtime", "install", "--from", str(package), "--runtime-dir", str(rt))
        expect((rt / "icons" / "tga.ico").is_file(), "runtime install: icons copied")
        prog = icon_of(".tga")
        expect(prog is not None and Path(prog[1]) == rt / "icons" / "tga.ico", "runtime install: DefaultIcon in the runtime")
        expect(icon_of(".pcx") == ("PCXFile", r"C:\Windows\system32\shell32.dll,1"), "runtime install: .pcx still untouched")
        rt_exe = rt / "tools" / exe.name
        doc = run(rt_exe, "status")
        expect(Path((doc or {}).get("icons", {}).get("dir") or "") == rt / "icons", "status: icons dir in the runtime")

        # 6. uninstall --all: everything back.
        snap_runtime_before = snapshot(ROOT)
        doc = run(rt_exe, "uninstall", "--all")
        expect(not key_exists(CLASSES + r"\OmniCodec.tga"), "uninstall --all: ProgID gone")
        after = snapshot(ROOT)
        # The runtime entry lives under Software\Microsoft\...\Uninstall; compare what was there at the start.
        expect(same(after, before, "after uninstall --all"), "uninstall --all: registry identical to the snapshot")
        _ = snap_runtime_before

        # 7. --replace-icons. .pcx: PCXFile gives the icon; .pgm: the icon sits on the extension key itself.
        set_value(CLASSES + r"\.pgm\DefaultIcon", "", r"C:\Windows\system32\shell32.dll,2")
        base = snapshot(ROOT)
        pcx_original = (r"C:\Windows\system32\shell32.dll,1", winreg.REG_SZ)
        expect(get_value(CLASSES + r"\PCXFile\DefaultIcon") == pcx_original, "7: PCXFile icon at the start")

        # No --icons and no pack: refused, exit 2.
        run(pkg_exe, "install", "--modules", "legacy", "--replace-icons", code=2)
        expect(snapshot(ROOT) == base, "7: --replace-icons without --icons changes nothing")
        run(pkg_exe, "install", "--modules", "legacy", "--replace-icons=.nope", "--icons", code=2)

        # Default: not replaced.
        doc = run(pkg_exe, "install", "--modules", "legacy", "--icons")
        expect(get_value(CLASSES + r"\PCXFile\DefaultIcon") == pcx_original, "7: icon kept without --replace-icons")
        expect((doc or {}).get("icons", {}).get("replaced") == [], "7: nothing replaced by default")

        # By extension.
        doc = run(pkg_exe, "install", "--icons", "--replace-icons=.pcx")
        ours = str(package / "icons" / "pcx.ico")
        got = get_value(CLASSES + r"\PCXFile\DefaultIcon")
        expect(got is not None and Path(got[0]) == Path(ours), f"7: PCXFile\\DefaultIcon -> our pcx.ico ({got})")
        expect(get_value(CLASSES + r"\.pcx") == ("PCXFile", winreg.REG_SZ), "7: .pcx association untouched")
        expect(not key_exists(CLASSES + r"\OmniCodec.pcx"), "7: no ProgID of ours for .pcx (only the icon changes)")
        expect(get_value(CLASSES + r"\.pgm\DefaultIcon") == (r"C:\Windows\system32\shell32.dll,2", winreg.REG_SZ),
               "7: .pgm not asked: untouched")
        replaced = {r["ext"]: r for r in (doc or {}).get("icons", {}).get("replaced", [])}
        expect(set(replaced) == {".pcx"} and replaced[".pcx"]["progId"] == "PCXFile", f"7: reported replaced ({replaced})")
        expect(replaced.get(".pcx", {}).get("previous") == pcx_original[0], "7: previous icon reported")
        doc = run(pkg_exe, "status")
        ic = (doc or {}).get("icons", {})
        expect(ic.get("replaced") == [".pcx"] and ic.get("replace", {}).get("extensions") == [".pcx"],
               f"7: status.icons.replaced ({ic})")
        doc = run(pkg_exe, "doctor")
        expect(doc is not None and not any(i["severity"] == "error" for i in doc.get("issues", [])), "7: doctor: no error")
        snap = snapshot(ROOT)
        run(pkg_exe, "install", "--icons", "--replace-icons=.pcx")
        expect(snapshot(ROOT) == snap, "7: again: registry unchanged")
        run(pkg_exe, "install", "--icons")  # no --replace-icons: the previous choice stays
        expect(snapshot(ROOT) == snap, "7: without --replace-icons the previous choice stays")

        # Narrowing the request gives the icon back; widening replaces the extension-level icon too.
        run(pkg_exe, "install", "--icons", "--replace-icons=none")
        expect(get_value(CLASSES + r"\PCXFile\DefaultIcon") == pcx_original, "7: replace=none restores PCXFile icon")
        doc = run(pkg_exe, "install", "--icons", "--replace-icons")
        expect(doc is not None and doc.get("icons", {}).get("replaced") is not None, "7: replace all")
        got = get_value(CLASSES + r"\.pgm\DefaultIcon")
        expect(got is not None and Path(got[0]) == package / "icons" / f"{logos['.pgm']}.ico",
               f"7: .pgm\\DefaultIcon (icon on the extension key) replaced ({got})")
        skipped = {s["ext"]: s["reason"] for s in (doc or {}).get("icons", {}).get("skipped", [])}
        expect(skipped.get(".xpm") == "associated", "7: .xpm (program without icon) still skipped even with replace all")
        doc = run(pkg_exe, "status")
        expect(set((doc or {}).get("icons", {}).get("replaced", [])) == {".pcx", ".pgm"}, "7: status: .pcx and .pgm replaced")
        expect((doc or {}).get("icons", {}).get("replace", {}).get("all") is True, "7: status: replace all")

        # The request follows a runtime install.
        run(pkg_exe, "runtime", "install", "--from", str(package), "--runtime-dir", str(rt))
        got = get_value(CLASSES + r"\PCXFile\DefaultIcon")
        expect(got is not None and Path(got[0]) == rt / "icons" / "pcx.ico", f"7: runtime install: icon moves ({got})")
        rt_exe = rt / "tools" / exe.name
        doc = run(rt_exe, "status")
        expect(set((doc or {}).get("icons", {}).get("replaced", [])) == {".pcx", ".pgm"}, "7: runtime: still replaced")

        # Another program changes the icon afterwards: uninstall --icons leaves it (and says so).
        set_value(CLASSES + r"\.pgm\DefaultIcon", "", r"C:\other\app.exe,0")
        doc = run(rt_exe, "uninstall", "--icons")
        expect(get_value(CLASSES + r"\PCXFile\DefaultIcon") == pcx_original, "7: uninstall --icons: PCXFile icon restored exactly")
        expect(get_value(CLASSES + r"\.pgm\DefaultIcon") == (r"C:\other\app.exe,0", winreg.REG_SZ),
               "7: a value changed by another program is left")
        expect(any(w.get("code") == "value_changed" for w in (doc or {}).get("warnings", [])),
               "7: the changed value is reported (value_changed)")
        set_value(CLASSES + r"\.pgm\DefaultIcon", "", r"C:\Windows\system32\shell32.dll,2")
        run(rt_exe, "uninstall", "--all")
        expect(same(snapshot(ROOT), base, "after replace uninstall"), "7: uninstall --all: registry identical to the start")

        # 8. --icons-exclude: extensions the user leaves out of the pack get no icon; the choice is kept by status,
        #    by later runs without the option and by module changes; "none" gives them back.
        run(pkg_exe, "install", "--modules", "legacy", "--icons-exclude=.tga", code=2)  # no pack yet
        expect(snapshot(ROOT) == base, "8: --icons-exclude without --icons changes nothing")
        run(pkg_exe, "install", "--modules", "legacy", "--icons", "--icons-exclude=.nope", code=2)
        doc = run(pkg_exe, "install", "--modules", "legacy", "--icons", "--icons-exclude=.tga,.pnm")
        expect(not key_exists(CLASSES + r"\OmniCodec.tga"), "8: .tga excluded: no ProgID")
        expect(not key_exists(CLASSES + r"\OmniCodec.pnm"), "8: .pnm excluded: no ProgID")
        expect(key_exists(CLASSES + r"\OmniCodec.icb"), "8: .icb (same logo as .tga) not excluded: has its icon")
        expect(".tga" not in (doc or {}).get("icons", {}).get("registered", []), "8: .tga not reported as registered")
        doc = run(pkg_exe, "status")
        ic = (doc or {}).get("icons", {})
        expect(ic.get("excluded") == [".pnm", ".tga"] and ".tga" not in ic.get("extensions", []) and ".icb" in ic.get("extensions", []),
               f"8: status.icons.excluded ({ic})")
        snap = snapshot(ROOT)
        run(pkg_exe, "install", "--icons")  # no option: the exclusion stays
        run(pkg_exe, "install", "--modules", "legacy")  # a module update keeps it too
        expect(snapshot(ROOT) == snap, "8: the exclusion survives later runs and module updates")
        run(pkg_exe, "install", "--icons", "--icons-exclude=.icb")  # the list is replaced, .tga comes back
        expect(key_exists(CLASSES + r"\OmniCodec.tga") and not key_exists(CLASSES + r"\OmniCodec.icb"),
               "8: new list: .tga back, .icb out")
        run(pkg_exe, "install", "--icons", "--icons-exclude=none")
        expect(key_exists(CLASSES + r"\OmniCodec.icb") and key_exists(CLASSES + r"\OmniCodec.tga"), "8: none: everything back")
        doc = run(pkg_exe, "status")
        expect((doc or {}).get("icons", {}).get("excluded") == [], "8: status: nothing excluded")
        run(pkg_exe, "install", "--icons", "--icons-exclude=.tga")
        run(pkg_exe, "uninstall", "--all")
        expect(same(snapshot(ROOT), base, "after exclude uninstall"), "8: uninstall --all: registry identical to the start")
    finally:
        delete_tree(ROOT)

    if failures:
        print(f"\n{len(failures)} failure(s)")
        return 1
    print("icons e2e: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""omnicodec CLI: --json contract (docs/CLI_JSON.md), runtime install, Settings > Apps entry,
uninstall --all, clear-cache. Everything happens in a test root (HKCU\\Software\\OmniCodecTest-cli-<pid>)
and in <work>: nothing on the machine changes.

  1. argument errors (exit 2), list --json;
  1b. fetch: --list, unknown component, --file on an unsigned file (signature_invalid), a fake Downloads
     folder with only a partial download (timeout) then a complete unsigned file (signature_invalid);
  1c. an orphan registration (our CLSID pointing at a folder without install.json): status other_installs,
     doctor orphan_registration, uninstall --orphans removes it;
  2. status --json before anything (runtime not installed), contract fields;
  3. runtime install of a package built from the build tree into <work>\\rt: files, Apps entry values,
     install.json "runtime"; install --modules legacy resolves the runtime through the Apps entry and
     registers the DLL of <work>\\rt;
  4. status / doctor --json; runtime install again changes nothing; a stale file is removed; a DLL
     in use (mapped as an image) is replaced by rename;
  5. uninstall --all from <work>\\rt\\tools\\omnicodec.exe: registry tree identical to the snapshot taken
     before, runtime folder gone once the CLI has exited;
  5b. Installer mode (--app, --shortcut-dir): app copied as OmniCodec.exe, Start menu shortcut, mode in
     install.json and status, Apps DisplayIcon; a later runtime install without --app keeps it; uninstall
     --all removes app and shortcut;
  5c. rollback: a first runtime install whose copy fails (package file locked) leaves no folder and no
     Apps entry;
  6. clear-cache --cache-dir on a fake cache with a locked file;
  7. without elevation, a write to the real machine fails with "elevation_required" (skipped when
     elevated: it would write HKLM).

Usage: python -I test_cli.py <omnicodec.exe> <img_legacy.dll> <formats.toml> <work dir>
"""

from __future__ import annotations

import ctypes
import json
import os
import shutil
import subprocess
import sys
import time
import tomllib
import winreg
from pathlib import Path

ROOT = rf"Software\OmniCodecTest-cli-{os.getpid()}"
CLASSES = ROOT + r"\Classes"
APPS = ROOT + r"\Software\Microsoft\Windows\CurrentVersion\Uninstall\OmniCodec"

failures: list[str] = []


def expect(cond: bool, message: str) -> None:
    if not cond:
        failures.append(message)
        print(f"FAILED: {message}")


def get_value(path: str, name: str):
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, path) as k:
            return winreg.QueryValueEx(k, name)
    except FileNotFoundError:
        return None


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


def run(exe: Path, *args: str, code: int = 0, test_root: bool = True,
        env: dict[str, str] | None = None) -> tuple[subprocess.CompletedProcess[str], dict | None]:
    cmd = [str(exe), *args, "--json"] + (["--test-root", ROOT] if test_root else [])
    res = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", timeout=120,
                         env={**os.environ, **env} if env else None)
    print(f"$ omnicodec {' '.join(args)} --json -> exit {res.returncode}")
    print(res.stdout[:3000] + ("..." if len(res.stdout) > 3000 else ""))
    print(res.stderr[:2000])
    expect(res.returncode == code, f"omnicodec {' '.join(args)}: exit {res.returncode}, expected {code}")
    doc = None
    try:
        doc = json.loads(res.stdout)
    except json.JSONDecodeError as e:
        expect(False, f"omnicodec {' '.join(args)}: stdout is not one JSON document ({e})")
    return res, doc


def check_write_result(doc: dict | None, what: str, ok: bool = True) -> None:
    if doc is None:
        return
    for field in ("schema", "ok", "error", "message", "changed"):
        expect(field in doc, f"{what}: field {field}")
    expect(doc.get("schema") == 1, f"{what}: schema 1")
    expect(doc.get("ok") is ok, f"{what}: ok = {ok}")
    expect((doc.get("error") is None) == ok, f"{what}: error null iff ok")
    expect(isinstance(doc.get("changed"), list), f"{what}: changed is a list")


def map_as_image(path: Path):
    """Maps a DLL as Explorer would hold it (image section): it can be renamed, not overwritten."""
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.LoadLibraryExW.restype = ctypes.c_void_p
    kernel32.LoadLibraryExW.argtypes = [ctypes.c_wchar_p, ctypes.c_void_p, ctypes.c_uint32]
    kernel32.FreeLibrary.argtypes = [ctypes.c_void_p]
    handle = kernel32.LoadLibraryExW(str(path), None, 0x20)  # LOAD_LIBRARY_AS_IMAGE_RESOURCE
    return handle, kernel32


def main() -> int:
    exe, legacy_dll, formats_toml, work = (Path(a) for a in sys.argv[1:5])
    fmts = tomllib.loads(formats_toml.read_text(encoding="utf-8"))
    if work.exists():
        shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)

    # Package laid out as tools\build.ps1 installs it: tools\omnicodec.exe, modules\img_legacy.dll,
    # with the DLLs the build tree has next to them (ASan runtime in the dev preset).
    package = work / "package"
    (package / "tools").mkdir(parents=True)
    (package / "modules").mkdir()
    shutil.copy2(exe, package / "tools" / exe.name)
    shutil.copy2(legacy_dll, package / "modules" / legacy_dll.name)
    for dll in exe.parent.glob("clang_rt.asan*.dll"):
        shutil.copy2(dll, package / "tools" / dll.name)
        shutil.copy2(dll, package / "modules" / dll.name)
    pkg_exe = package / "tools" / exe.name
    rt = work / "rt"

    delete_tree(ROOT)
    try:
        # 1. Arguments, fetch, list.
        _, doc = run(pkg_exe, "install", "--ext", "+.nope", code=2)
        expect(doc is not None and doc.get("error") == "unknown_extension", "unknown extension: error code")
        _, doc = run(pkg_exe, "frobnicate", code=2)
        expect(doc is not None and doc.get("ok") is False, "unknown command: JSON with ok false")
        _, doc = run(pkg_exe, "fetch", "braw", code=2)
        expect(doc is not None and doc.get("error") == "unknown_sdk", "fetch: unknown_sdk")
        _, doc = run(pkg_exe, "list", test_root=False)
        expect(doc is not None and any(m["id"] == "legacy" for m in doc["modules"]), "list --json lists legacy")

        # 1b. fetch (never runs the file; the fake Downloads folder is under <work>).
        _, doc = run(pkg_exe, "fetch", "--list")
        gs = next((s for s in (doc or {}).get("sdks", []) if s["id"] == "ghostscript"), None)
        expect(gs is not None, "fetch --list: ghostscript")
        if gs:
            for f in ("id", "name", "page", "patterns", "publisher", "action", "modules", "installed", "detail",
                      "too_old", "version", "minimum_version"):
                expect(f in gs, f"fetch --list field {f}")
            expect(gs["minimum_version"] == "10.03.1", "fetch --list: minimum Ghostscript 10.03.1")
        # A Ghostscript older than 10.03.1 (-dSAFER bypasses) is reported and never used. whoami.exe stands in:
        # its file version (10.0.x) is below the minimum and it does not exist as a gs copy.
        whoami = os.path.expandvars(r"%SystemRoot%\System32\whoami.exe")
        _, doc = run(pkg_exe, "fetch", "--list", env={"OMNICODEC_GHOSTSCRIPT": whoami})
        old = next((s for s in (doc or {}).get("sdks", []) if s["id"] == "ghostscript"), None)
        expect(old is not None and old["installed"] is False and old["too_old"] is True, "too old Ghostscript: not installed, too_old")
        expect(old is not None and "trop ancienne" in (old.get("detail") or ""), "too old Ghostscript: message")
        downloads = work / "downloads"
        downloads.mkdir()
        unsigned = work / "gs10051w64.exe"
        unsigned.write_bytes(b"MZ" + b"\0" * 4094)
        _, doc = run(pkg_exe, "fetch", "ghostscript", "--file", str(unsigned), code=1)
        check_write_result(doc, "fetch --file", ok=False)
        if doc:
            expect(doc.get("error") == "signature_invalid", "fetch --file unsigned: signature_invalid")
            expect(doc["signature"]["valid"] is False and doc["next"] is None, "fetch --file unsigned: no next step")
            expect(len(doc.get("sha256") or "") == 64, "fetch --file: sha256")
        _, doc = run(pkg_exe, "fetch", "ghostscript", "--file", str(work / "missing.exe"), code=1)
        expect(doc is not None and doc.get("error") == "file_not_found", "fetch --file missing: file_not_found")
        (downloads / "gs10051w64.exe.crdownload").write_bytes(b"MZ")
        res, doc = run(pkg_exe, "fetch", "ghostscript", "--downloads", str(downloads), "--no-open", "--timeout", "3",
                       "--progress", code=1 if not (gs and gs["installed"]) else 0)
        if gs and gs["installed"]:
            print("Ghostscript is installed here: the Downloads checks are skipped")
            expect(doc is not None and doc.get("already_installed") is True, "fetch: already_installed")
        else:
            expect(doc is not None and doc.get("error") == "timeout", "fetch: a partial download is not taken")
            expect('"progress"' in res.stderr, "fetch --progress: progress lines on stderr")
            shutil.copy2(unsigned, downloads / "gs10051w64.exe")
            _, doc = run(pkg_exe, "fetch", "ghostscript", "--downloads", str(downloads), "--no-open", "--timeout", "3",
                         code=1)
            if doc:
                expect(doc.get("error") == "signature_invalid", "fetch Downloads unsigned: signature_invalid")
                expect(doc.get("found_existing") is True, "fetch Downloads: existing file found")
                expect(Path(doc.get("file") or "").name == "gs10051w64.exe", "fetch Downloads: complete file chosen")
        _, doc = run(pkg_exe, "fetch", "--timeout", "0", "ghostscript", code=2)

        # 1c. Orphan registration (a decoder CLSID registered from a folder that has no install.json).
        tga_clsid = next(f["clsid"] for f in fmts["format"] if f["id"] == "tga")
        old_dll = work / "old" / "modules" / "img_legacy.dll"
        set_value(CLASSES + rf"\CLSID\{tga_clsid}\InprocServer32", "", str(old_dll))
        _, doc = run(pkg_exe, "status", "--install-dir", str(work / "none"))
        others = (doc or {}).get("other_installs", [])
        expect(len(others) == 1 and others[0]["kind"] == "orphan", "status: one orphan install")
        if others:
            expect(Path(others[0]["install_dir"]) == work / "old", "orphan: install dir (modules\\.. rule)")
            expect(others[0]["modules"] == ["legacy"] and others[0]["install_json"] is False, "orphan: module, no install.json")
            expect(others[0]["dlls_present"] is False, "orphan: DLL missing")
        _, doc = run(pkg_exe, "doctor", "--install-dir", str(work / "none"), code=1)
        expect(doc is not None and any(i["code"] == "orphan_registration" for i in doc["issues"]), "doctor: orphan_registration")
        _, doc = run(pkg_exe, "uninstall", "--orphans", "--install-dir", str(work / "none"))
        check_write_result(doc, "uninstall --orphans")
        expect(doc is not None and doc.get("removed") == [tga_clsid], "uninstall --orphans: CLSID removed")
        expect(get_value(CLASSES + rf"\CLSID\{tga_clsid}\InprocServer32", "") is None, "orphan CLSID key gone")
        _, doc = run(pkg_exe, "status", "--install-dir", str(work / "none"))
        expect(doc is not None and doc.get("other_installs") == [], "status: no other install after --orphans")

        # 2. status before anything.
        _, doc = run(pkg_exe, "status", "--install-dir", str(work / "none"))
        if doc:
            expect(doc.get("schema") == 1 and "version" in doc, "status: schema, version")
            expect(doc["runtime"] == {"installed": False, "path": None, "version": None, "mode": None,
                                      "update_available": False, "running_from_runtime": False}, "status: no runtime")
            expect(doc.get("icons") == {"enabled": False, "extensions": [], "dir": None, "replaced": [],
                                        "replace": {"all": False, "extensions": []}, "excluded": []},
                   "status: icons")
            expect(doc.get("context_menu") == {"enabled": False, "extensions": [], "exe": None}, "status: context_menu")
            legacy = next(m for m in doc["modules"] if m["id"] == "legacy")
            for f in ("id", "name", "dll", "present", "installed", "formats"):
                expect(f in legacy, f"status module field {f}")
            expect(legacy["present"] is True and legacy["installed"] is False, "status: legacy present, not installed")
            tga = next(f for f in legacy["formats"] if f["id"] == "tga")
            for f in ("id", "name", "implemented", "available", "extensions"):
                expect(f in tga, f"status format field {f}")
            e = tga["extensions"][0]
            for f in ("ext", "default", "selected", "has_icon", "windows_decoder", "wic_choice"):
                expect(f in e, f"status extension field {f}")
            expect(e["ext"] == ".tga" and e["selected"] is False, "status: .tga not selected")
            expect(e["has_icon"] is True, "status: .tga has an icon in the pack")

        # 3. Runtime install + Apps entry.
        set_value(CLASSES + r"\.tga", "Content Type", "image/targa")  # foreign value, must come back
        set_value(ROOT + r"\Software\Unrelated", "", "x")  # the hives exist on a real machine
        before = snapshot(ROOT)
        _, doc = run(pkg_exe, "runtime", "install", "--from", str(package), "--runtime-dir", str(rt), "--progress")
        check_write_result(doc, "runtime install")
        for rel in ("tools/omnicodec.exe", "modules/img_legacy.dll"):
            expect((rt / rel).is_file(), f"runtime: {rel} copied")
        expect(get_value(APPS, "DisplayName") == ("OmniCodec", winreg.REG_SZ), "Apps: DisplayName")
        expect(get_value(APPS, "Publisher") == ("OmniCodec", winreg.REG_SZ), "Apps: Publisher")
        expect(doc is not None and get_value(APPS, "DisplayVersion") == (doc["runtime"]["version"], winreg.REG_SZ),
               "Apps: DisplayVersion = runtime version")
        expect(get_value(APPS, "InstallLocation") == (str(rt), winreg.REG_SZ), "Apps: InstallLocation")
        expect(get_value(APPS, "UninstallString") ==
               (f'"{rt / "tools" / "omnicodec.exe"}" uninstall --all --elevate', winreg.REG_SZ), "Apps: UninstallString")
        size = get_value(APPS, "EstimatedSize")
        expect(size is not None and size[1] == winreg.REG_DWORD and size[0] > 0, "Apps: EstimatedSize (DWORD, KB)")
        expect(get_value(APPS, "NoModify") == (1, winreg.REG_DWORD), "Apps: NoModify")
        state = json.loads((rt / "install.json").read_text(encoding="utf-8"))
        expect(state.get("runtime", {}).get("path") == str(rt), "install.json: runtime.path")
        expect("tools\\omnicodec.exe" in state["runtime"]["files"], "install.json: runtime.files")
        expect(state["runtime"].get("mode") == "portable" and "shortcut" not in state["runtime"],
               "install.json: portable mode, no shortcut")
        expect(get_value(APPS, "DisplayIcon") == (f'{rt / "tools" / "omnicodec.exe"},0', winreg.REG_SZ),
               "Apps: DisplayIcon (portable: the CLI)")

        # install without --install-dir: the runtime is found through the Apps entry of the root.
        _, doc = run(pkg_exe, "install", "--modules", "legacy")
        check_write_result(doc, "install")
        expect(doc is not None and ".tga" in doc["changed"], "install: .tga in changed")
        tga_clsid = next(f for f in fmts["format"] if f["id"] == "tga")["clsid"]
        expect(get_value(CLASSES + rf"\CLSID\{tga_clsid}\InprocServer32", "") ==
               (str(rt / "modules" / "img_legacy.dll"), winreg.REG_SZ), "registered DLL is in the runtime folder")

        # 4. status, doctor, idempotence, upgrade.
        _, doc = run(pkg_exe, "status")
        if doc:
            expect(doc["runtime"]["installed"] is True and doc["runtime"]["path"] == str(rt), "status: runtime installed")
            legacy = next(m for m in doc["modules"] if m["id"] == "legacy")
            expect(legacy["installed"] is True, "status: legacy installed")
            tga = next(f for f in legacy["formats"] if f["id"] == "tga")
            expect(tga["extensions"][0]["selected"] is True, "status: .tga selected")
        _, doc = run(pkg_exe, "doctor")
        expect(doc is not None and doc.get("ok") is True and isinstance(doc.get("issues"), list), "doctor --json OK")
        installed = snapshot(ROOT)
        _, doc = run(pkg_exe, "runtime", "install", "--from", str(package), "--runtime-dir", str(rt))
        check_write_result(doc, "runtime install again")
        expect(doc is not None and doc["files"]["copied"] == [] and doc["changed"] == [], "runtime install again: nothing copied")
        expect(snapshot(ROOT) == installed, "runtime install again: registry unchanged")

        # Stale file of an older package is removed.
        (package / "modules" / "stale.txt").write_text("x")
        run(pkg_exe, "runtime", "install", "--from", str(package), "--runtime-dir", str(rt))
        expect((rt / "modules" / "stale.txt").is_file(), "extra package file copied")
        (package / "modules" / "stale.txt").unlink()
        run(pkg_exe, "runtime", "install", "--from", str(package), "--runtime-dir", str(rt))
        expect(not (rt / "modules" / "stale.txt").exists(), "file gone from the package removed from the runtime")

        # DLL in use: renamed aside, new copy in place.
        handle, kernel32 = map_as_image(rt / "modules" / "img_legacy.dll")
        expect(bool(handle), "runtime DLL mapped as an image")
        with open(package / "modules" / "img_legacy.dll", "ab") as f:
            f.write(b"\0" * 16)  # overlay after the PE image: still a valid DLL, different bytes
        _, doc = run(pkg_exe, "runtime", "install", "--from", str(package), "--runtime-dir", str(rt))
        check_write_result(doc, "runtime install over a DLL in use")
        expect(doc is not None and any("img_legacy.dll" in p for p in doc["files"]["replaced_in_use"]),
               "DLL in use replaced by rename")
        expect((rt / "modules" / "img_legacy.dll").read_bytes() == (package / "modules" / "img_legacy.dll").read_bytes(),
               "new DLL in place")
        if handle:
            kernel32.FreeLibrary(handle)
        run(pkg_exe, "runtime", "install", "--from", str(package), "--runtime-dir", str(rt))
        expect(not list((rt / "modules").glob("*.old-*")), "leftover renamed DLL deleted by the next runtime install")
        _, doc = run(pkg_exe, "doctor")
        expect(doc is not None and doc.get("ok") is True, "doctor OK after the upgrade")

        # 5. uninstall --all from the runtime itself (what Settings > Apps runs, minus --elevate).
        _, doc = run(rt / "tools" / "omnicodec.exe", "uninstall", "--all")
        check_write_result(doc, "uninstall --all")
        expect(doc is not None and doc.get("runtime_removed") is True, "uninstall --all: runtime removed")
        after = snapshot(ROOT)
        if after != before:
            for k in sorted(set(before) | set(after)):
                if before.get(k) != after.get(k):
                    print(f"  diff {k!r}: before {before.get(k)} / after {after.get(k)}")
        expect(after == before, "registry tree identical to the snapshot after uninstall --all")
        deadline = time.time() + 20
        while rt.exists() and time.time() < deadline:
            time.sleep(0.25)
        expect(not rt.exists(), "runtime folder deleted once the CLI has exited")

        # 5b. Installer mode.
        fake_app = work / "downloads-app" / "OmniCodec.exe"
        fake_app.parent.mkdir()
        fake_app.write_bytes(b"MZ fake app")
        start_menu = work / "startmenu"
        _, doc = run(pkg_exe, "runtime", "install", "--from", str(package), "--runtime-dir", str(rt),
                     "--app", str(fake_app), "--shortcut-dir", str(start_menu))
        check_write_result(doc, "runtime install --app")
        lnk = start_menu / "OmniCodec.lnk"
        expect((rt / "OmniCodec.exe").is_file() and (rt / "OmniCodec.exe").read_bytes() == fake_app.read_bytes(),
               "installer: app copied")
        expect(lnk.is_file(), "installer: Start menu shortcut")
        if doc:
            expect(doc["runtime"]["mode"] == "installer" and doc["runtime"]["shortcut"] == str(lnk), "installer: JSON mode, shortcut")
        state = json.loads((rt / "install.json").read_text(encoding="utf-8"))["runtime"]
        expect(state.get("mode") == "installer" and state.get("shortcut") == str(lnk) and "OmniCodec.exe" in state["files"],
               "install.json: installer mode, shortcut, app in files")
        expect(get_value(APPS, "DisplayIcon") == (f'{rt / "OmniCodec.exe"},0', winreg.REG_SZ), "Apps: DisplayIcon (the app)")
        _, doc = run(pkg_exe, "status")
        expect(doc is not None and doc["runtime"]["mode"] == "installer", "status: mode installer")
        _, doc = run(pkg_exe, "runtime", "install", "--from", str(package), "--runtime-dir", str(rt))
        check_write_result(doc, "runtime install without --app over an Installer install")
        expect(doc is not None and doc["runtime"]["mode"] == "installer", "update from a portable exe keeps Installer mode")
        expect((rt / "OmniCodec.exe").is_file() and lnk.is_file(), "update keeps the app and the shortcut")
        _, doc = run(rt / "tools" / "omnicodec.exe", "uninstall", "--all")
        check_write_result(doc, "uninstall --all (installer)")
        expect(not lnk.exists(), "uninstall --all: shortcut removed")
        deadline = time.time() + 20
        while rt.exists() and time.time() < deadline:
            time.sleep(0.25)
        expect(not rt.exists(), "uninstall --all: runtime folder with the app deleted")
        expect(snapshot(ROOT) == before, "registry identical after the Installer round trip")

        # 5c. Rollback of a first install whose copy fails (a package file opened without sharing).
        rt2 = work / "rt2"
        k32 = ctypes.WinDLL("kernel32", use_last_error=True)
        k32.CreateFileW.restype = ctypes.c_void_p
        k32.CreateFileW.argtypes = [ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p,
                                    ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p]
        k32.CloseHandle.argtypes = [ctypes.c_void_p]
        GENERIC_READ, OPEN_EXISTING = 0x80000000, 3
        locked = k32.CreateFileW(str(package / "modules" / "img_legacy.dll"), GENERIC_READ, 0, None, OPEN_EXISTING, 0, None)
        expect(locked not in (None, ctypes.c_void_p(-1).value), "package DLL opened without sharing")
        try:
            _, doc = run(pkg_exe, "runtime", "install", "--from", str(package), "--runtime-dir", str(rt2), code=1)
        finally:
            k32.CloseHandle(locked)
        expect(doc is not None and doc.get("ok") is False and doc.get("rolled_back") is True, "failed copy: rolled_back")
        expect(not rt2.exists(), "failed first install: no runtime folder left")
        expect(get_value(APPS, "DisplayName") is None, "failed first install: no Apps entry")
        expect(snapshot(ROOT) == before, "failed first install: registry unchanged")

        # 6. clear-cache on a fake cache folder (the real one is never touched by this test).
        cache = work / "cache"
        cache.mkdir()
        for name in ("thumbcache_32.db", "thumbcache_idx.db", "iconcache_32.db"):
            (cache / name).write_bytes(b"x")
        with open(cache / "thumbcache_idx.db", "rb"):  # CRT open: no FILE_SHARE_DELETE, like Explorer
            _, doc = run(pkg_exe, "clear-cache", "--cache-dir", str(cache), test_root=False)
        check_write_result(doc, "clear-cache")
        if doc:
            expect(doc["deleted"] == ["thumbcache_32.db"], "clear-cache: unlocked file deleted")
            expect(doc["locked"] == ["thumbcache_idx.db"], "clear-cache: locked file reported")
            expect(doc["restart_explorer_needed"] is True, "clear-cache: restart needed")
            expect(doc["handler"]["run"] is False, "clear-cache: no cleanup handler on a test folder")
        expect((cache / "iconcache_32.db").exists(), "clear-cache: icon cache untouched")

        # 7. Elevation.
        if not ctypes.windll.shell32.IsUserAnAdmin():
            _, doc = run(pkg_exe, "install", "--modules", "legacy", "--install-dir", str(work / "none"), code=1, test_root=False)
            expect(doc is not None and doc.get("error") == "elevation_required", "install on HKLM: elevation_required")
            _, doc = run(pkg_exe, "uninstall", "--all", "--install-dir", str(work / "none"), code=1, test_root=False)
            expect(doc is not None and doc.get("error") == "elevation_required", "uninstall on HKLM: elevation_required")
            _, doc = run(pkg_exe, "runtime", "install", "--from", str(package), "--runtime-dir", str(work / "none"),
                         code=1, test_root=False)
            expect(doc is not None and doc.get("error") == "elevation_required", "runtime install on HKLM: elevation_required")
            expect(not (work / "none").exists(), "nothing written before the elevation check")
        else:
            print("elevated: elevation checks skipped (they would write HKLM)")
    finally:
        delete_tree(ROOT)

    print(f"{len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Validate formats.toml (CLAUDE.md §3.1).

Checks:
  * WIC formats have a unique decoder CLSID and container GUID;
  * every extension is claimed by exactly one format (and so one module);
  * every format references a declared module, has a unique id, MIME types and a valid kind;
  * extensions are lowercase with a leading dot;
  * WIC patterns are valid hex (or ASCII text), masks have the same length as patterns;
  * patterns are only declared for WIC modules, demuxers only for the video modules.

Usage:
  python tools/check_formats.py [formats.toml] [--dump]

Exit code 0 when the table is valid, 1 otherwise. --dump prints every pattern decoded
as ASCII so signatures can be reviewed by eye.
"""

from __future__ import annotations

import re
import sys
import tomllib
from pathlib import Path

EXT_RE = re.compile(r"^\.[a-z0-9]+$")
ID_RE = re.compile(r"^[a-z0-9_]+$")
HEX_RE = re.compile(r"^(?:[0-9A-Fa-f]{2})+$")
DLL_NAME_RE = re.compile(r"^[A-Za-z0-9_.-]+\.(dll|exe)$")
# External components a decoder may need (core/external_tools.h).
KNOWN_EXTERNAL = {"ghostscript"}
VALID_KINDS = {"picture", "video"}
VALID_HANDLERS = {"wic", "shell"}
VALID_PIXEL_FORMATS = {"bgra8", "rgba16", "rgbahalf", "rgbafloat"}
OPTION_RE = re.compile(r"^WICKIT_MODULE_[A-Z_]+$")
GUID_RE = re.compile(r"^\{[0-9A-F]{8}-[0-9A-F]{4}-[0-9A-F]{4}-[0-9A-F]{4}-[0-9A-F]{12}\}$")


def pattern_bytes(p: dict) -> bytes | None:
    """Return the pattern bytes of a pattern entry, or None if malformed."""
    if ("pattern" in p) == ("text" in p):
        return None
    if "text" in p:
        text = p["text"]
        if not isinstance(text, str) or not text or not text.isascii():
            return None
        return text.encode("ascii")
    hexstr = p["pattern"]
    if not isinstance(hexstr, str) or not HEX_RE.match(hexstr):
        return None
    return bytes.fromhex(hexstr)


def check(data: dict) -> list[str]:
    errors: list[str] = []

    if data.get("schema_version") != 1:
        errors.append("schema_version must be 1")

    vendor = data.get("vendor")
    if not isinstance(vendor, str) or not GUID_RE.match(vendor):
        errors.append("vendor must be a GUID like {XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}")

    modules = data.get("modules", {})
    if not modules:
        errors.append("no [modules.*] table")
    options_seen: dict[str, str] = {}
    for key, mod in modules.items():
        where = f"modules.{key}"
        if not ID_RE.match(key):
            errors.append(f"{where}: invalid module key")
        if mod.get("handler") not in VALID_HANDLERS:
            errors.append(f"{where}: handler must be one of {sorted(VALID_HANDLERS)}")
        dll = mod.get("dll", "")
        if not isinstance(dll, str) or not dll.lower().endswith(".dll"):
            errors.append(f"{where}: dll must end with .dll")
        option = mod.get("option", "")
        if not isinstance(option, str) or not OPTION_RE.match(option):
            errors.append(f"{where}: option must match {OPTION_RE.pattern}")
        elif option in options_seen:
            errors.append(f"{where}: option {option} already used by modules.{options_seen[option]}")
        else:
            options_seen[option] = key
        if not isinstance(mod.get("milestone"), int):
            errors.append(f"{where}: milestone must be an integer")

    formats = data.get("format", [])
    if not formats:
        errors.append("no [[format]] entry")

    ext_owner: dict[str, str] = {}
    guids: dict[str, str] = {}
    if isinstance(vendor, str):
        guids[vendor.upper()] = "vendor"
    ids: set[str] = set()
    for index, fmt in enumerate(formats):
        fid = fmt.get("id", f"#{index}")
        where = f"format {fid}"

        if not isinstance(fid, str) or not ID_RE.match(fid):
            errors.append(f"{where}: invalid id")
        elif fid in ids:
            errors.append(f"{where}: duplicate id")
        ids.add(fid)

        if not fmt.get("name"):
            errors.append(f"{where}: missing name")

        module_key = fmt.get("module")
        module = modules.get(module_key)
        if module is None:
            errors.append(f"{where}: unknown module {module_key!r}")

        exts = fmt.get("extensions", [])
        if not exts:
            errors.append(f"{where}: no extension")
        for ext in exts:
            if not isinstance(ext, str) or not EXT_RE.match(ext):
                errors.append(f"{where}: invalid extension {ext!r} (lowercase, leading dot)")
                continue
            owner = ext_owner.get(ext)
            if owner is not None:
                errors.append(f"{where}: extension {ext} already claimed by format {owner}")
            else:
                ext_owner[ext] = fid

        mime = fmt.get("mime", [])
        if not mime or not all(isinstance(m, str) and "/" in m for m in mime):
            errors.append(f"{where}: mime must be a non-empty list of type/subtype strings")

        if fmt.get("kind") not in VALID_KINDS:
            errors.append(f"{where}: kind must be one of {sorted(VALID_KINDS)}")

        if not isinstance(fmt.get("default"), bool):
            errors.append(f"{where}: default must be true or false")

        handler = module.get("handler") if module else None
        patterns = fmt.get("patterns")
        for key in ("clsid", "container"):
            value = fmt.get(key)
            if handler == "wic":
                if not isinstance(value, str) or not GUID_RE.match(value):
                    errors.append(f"{where}: {key} must be a GUID like {{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}}")
                elif value.upper() in guids:
                    errors.append(f"{where}: {key} {value} already used by {guids[value.upper()]}")
                else:
                    guids[value.upper()] = f"{fid}.{key}"
            elif value is not None:
                errors.append(f"{where}: {key} is only valid for WIC modules")
        if handler == "wic":
            if patterns is None:
                errors.append(f"{where}: WIC format must declare patterns (possibly empty)")
                patterns = []
            for pi, p in enumerate(patterns):
                pwhere = f"{where} pattern #{pi}"
                pos = p.get("position")
                if not isinstance(pos, int) or pos < 0:
                    errors.append(f"{pwhere}: position must be a non-negative integer")
                data_bytes = pattern_bytes(p)
                if data_bytes is None:
                    errors.append(f"{pwhere}: needs exactly one of pattern (hex) or text (ASCII)")
                    continue
                if len(data_bytes) < 2:
                    errors.append(f"{pwhere}: pattern shorter than 2 bytes is too weak")
                mask = p.get("mask")
                if mask is not None:
                    if not isinstance(mask, str) or not HEX_RE.match(mask):
                        errors.append(f"{pwhere}: mask is not valid hex")
                    elif len(bytes.fromhex(mask)) != len(data_bytes):
                        errors.append(f"{pwhere}: mask length differs from pattern length")
                unknown = set(p) - {"position", "pattern", "text", "mask"}
                if unknown:
                    errors.append(f"{pwhere}: unknown keys {sorted(unknown)}")
            if "demuxer" in fmt:
                errors.append(f"{where}: demuxer is only valid for shell (video) modules")
            pixel_formats = fmt.get("pixel_formats", ["bgra8"])
            if not pixel_formats or not all(pf in VALID_PIXEL_FORMATS for pf in pixel_formats):
                errors.append(f"{where}: pixel_formats must be a non-empty list of {sorted(VALID_PIXEL_FORMATS)}")
            for flag in ("lossless", "animation", "multiframe", "implemented", "replace_windows"):
                if flag in fmt and not isinstance(fmt[flag], bool):
                    errors.append(f"{where}: {flag} must be true or false")
            req = fmt.get("requires_any", [])
            if not isinstance(req, list) or not all(isinstance(r, str) and DLL_NAME_RE.match(r) for r in req):
                errors.append(f"{where}: requires_any must be a list of DLL or EXE file names (no path)")
            ext_req = fmt.get("requires_external", [])
            if not isinstance(ext_req, list) or not all(isinstance(r, str) and r in KNOWN_EXTERNAL for r in ext_req):
                errors.append(f"{where}: requires_external must be a list of {sorted(KNOWN_EXTERNAL)}")
            if fmt.get("replace_windows") and not fmt.get("default"):
                errors.append(f"{where}: replace_windows needs default = true")
            if fmt.get("replace_windows") and not fmt.get("overlap"):
                errors.append(f"{where}: replace_windows needs overlap (the Windows component it replaces)")
        elif handler == "shell":
            for key in ("pixel_formats", "lossless", "animation", "multiframe", "implemented", "requires_any", "requires_external", "replace_windows"):
                if key in fmt:
                    errors.append(f"{where}: {key} is only valid for WIC modules")
            if patterns:
                errors.append(f"{where}: patterns are only valid for WIC modules")
            if fmt.get("kind") != "video":
                errors.append(f"{where}: shell modules handle video formats only")

    icon_dir = Path(__file__).resolve().parent.parent / "assets" / "icons" / "ico"
    for fmt in formats:
        where = f"format {fmt.get('id', '?')}"
        icon = fmt.get("icon")
        if icon is not None and not (isinstance(icon, str) and (icon_dir / f"{icon}.ico").is_file()):
            errors.append(f"{where}: icon {icon!r} has no assets/icons/ico/{icon}.ico (run tools/make-icons.py)")
        ov = fmt.get("icon_overrides", {})
        if ov and icon is None:
            errors.append(f"{where}: icon_overrides needs icon")
        if not isinstance(ov, dict):
            errors.append(f"{where}: icon_overrides must be a table")
            continue
        for e, i in ov.items():
            if e not in fmt.get("extensions", []):
                errors.append(f"{where}: icon_overrides: {e} is not an extension of the format")
            if not (icon_dir / f"{i}.ico").is_file():
                errors.append(f"{where}: icon_overrides: no assets/icons/ico/{i}.ico")

    used_modules = {f.get("module") for f in formats}
    for key in modules:
        if key not in used_modules:
            errors.append(f"modules.{key}: declared but no format uses it")

    return errors


def dump(data: dict) -> None:
    for fmt in data.get("format", []):
        for p in fmt.get("patterns", []) or []:
            raw = pattern_bytes(p)
            if raw is None:
                continue
            shown = "".join(chr(b) if 32 <= b < 127 else "." for b in raw)
            print(f"{fmt['id']:<14} @{p['position']:<3} {raw.hex().upper():<56} {shown}")


def main(argv: list[str]) -> int:
    args = [a for a in argv if not a.startswith("--")]
    path = Path(args[0]) if args else Path(__file__).resolve().parent.parent / "formats.toml"
    try:
        data = tomllib.loads(path.read_text(encoding="utf-8"))
    except (OSError, tomllib.TOMLDecodeError) as exc:
        print(f"error: cannot read {path}: {exc}", file=sys.stderr)
        return 1

    if "--dump" in argv:
        dump(data)

    errors = check(data)
    for e in errors:
        print(f"error: {e}", file=sys.stderr)
    if errors:
        print(f"{path.name}: {len(errors)} error(s)", file=sys.stderr)
        return 1

    n_ext = sum(len(f["extensions"]) for f in data["format"])
    print(f"{path.name}: OK - {len(data['modules'])} modules, {len(data['format'])} formats, {n_ext} extensions")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

#!/usr/bin/env python3
"""Generate wickit/formats_generated.h from formats.toml (single source of truth).

Usage: python -I tools/gen_formats_header.py <formats.toml> <output header>

The header exposes, for every format, its identifiers, extensions, MIME types, WIC
patterns, and (for WIC modules) decoder CLSID and container GUID, as constexpr data.
The output is only rewritten when its content changes, to avoid needless rebuilds.
"""

from __future__ import annotations

import sys
import tomllib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from check_formats import check, pattern_bytes  # noqa: E402


def guid_initializer(text: str) -> str:
    h = text.strip("{}").replace("-", "")
    d4 = ", ".join(f"0x{h[16 + 2 * i:18 + 2 * i]}" for i in range(8))
    return f"GUID{{0x{h[0:8]}, 0x{h[8:12]}, 0x{h[12:16]}, {{{d4}}}}}"


def cpp_string(text: str, wide: bool = False) -> str:
    escaped = text.replace("\\", "\\\\").replace('"', '\\"')
    return f'{"L" if wide else ""}"{escaped}"'


def byte_array(data: bytes) -> str:
    return ", ".join(f"0x{b:02X}" for b in data)


def generate(data: dict) -> str:
    out: list[str] = []
    w = out.append
    w("// Generated from formats.toml by tools/gen_formats_header.py. Do not edit.")
    w("#pragma once")
    w("")
    w("#include <windows.h>")
    w("")
    w("#include <cstdint>")
    w("#include <span>")
    w("#include <string_view>")
    w("")
    w("namespace wickit::formats")
    w("{")
    w("")
    w("struct Pattern")
    w("{")
    w("    uint32_t position;")
    w("    std::span<const uint8_t> bytes;")
    w("    std::span<const uint8_t> mask; // same length as bytes")
    w("};")
    w("")
    w("enum class Kind : uint8_t { Picture, Video };")
    w("")
    w("// Same values as wickit::PixelFormat (core/image.h).")
    w("enum class PixelFormat : uint8_t { Bgra8, Rgba16, RgbaHalf, RgbaFloat };")
    w("")
    w("struct IconOverride")
    w("{")
    w("    std::wstring_view extension; // \".psb\"")
    w("    std::wstring_view icon;      // icon name (assets/icons/ico/<icon>.ico)")
    w("};")
    w("")
    w("struct Format")
    w("{")
    w("    std::string_view id;")
    w("    std::wstring_view name;")
    w("    std::string_view module;")
    w("    bool isWic;")
    w("    GUID clsid;     // GUID_NULL for non-WIC formats")
    w("    GUID container; // GUID_NULL for non-WIC formats")
    w("    std::span<const std::wstring_view> extensions;")
    w("    std::span<const std::wstring_view> mimeTypes;")
    w("    std::span<const Pattern> patterns;")
    w("    Kind kind;")
    w("    bool enabledByDefault;")
    w("    std::span<const PixelFormat> pixelFormats; // WIC formats only")
    w("    bool lossless;")
    w("    bool animation;")
    w("    bool multiframe;")
    w("    std::wstring_view overlap; // empty when no other Windows component claims the format")
    w("    bool implemented; // false: the module DLL has no decoder for it yet, never registered")
    w("    // Plugin files of which at least one must sit next to the module DLL (HEVC decoders for HEIC);")
    w("    // empty: none. Without one the format is neither selected nor registered (CLAUDE.md §3.3).")
    w("    std::span<const std::wstring_view> requiresAny;")
    w("    // true: selected by default even when a working Windows decoder already claims the extension")
    w("    // (that decoder is known to be incomplete, e.g. the built-in DNG decoder renders only the preview).")
    w("    bool replaceWindows;")
    w("    // External components (not shipped with WICKit) the decoder needs, all of them; known names:")
    w("    // \"ghostscript\" (core/external_tools.h). Without them the format is neither selected nor registered.")
    w("    std::span<const std::wstring_view> requiresExternal;")
    w("    // Logo of the icon pack for every extension of the format (empty: none), and the extensions whose logo differs.")
    w("    std::wstring_view icon;")
    w("    std::span<const IconOverride> iconOverrides;")
    w("};")
    w("")
    w("struct Module")
    w("{")
    w("    std::string_view id;")
    w("    std::wstring_view dll;")
    w("    bool isWic;")
    w("};")
    w("")
    w("namespace detail")
    w("{")
    null_guid = "GUID{0, 0, 0, {0, 0, 0, 0, 0, 0, 0, 0}}"
    entries: list[str] = []
    for fmt in data["format"]:
        fid = fmt["id"]
        is_wic = data["modules"][fmt["module"]]["handler"] == "wic"
        exts = ", ".join(cpp_string(e, wide=True) for e in fmt["extensions"])
        mimes = ", ".join(cpp_string(m, wide=True) for m in fmt["mime"])
        w(f"inline constexpr std::wstring_view f_{fid}_ext[] = {{{exts}}};")
        w(f"inline constexpr std::wstring_view f_{fid}_mime[] = {{{mimes}}};")
        pattern_refs: list[str] = []
        for i, p in enumerate(fmt.get("patterns", []) or []):
            raw = pattern_bytes(p)
            assert raw is not None
            mask = bytes.fromhex(p["mask"]) if "mask" in p else b"\xff" * len(raw)
            w(f"inline constexpr uint8_t f_{fid}_p{i}[] = {{{byte_array(raw)}}};")
            w(f"inline constexpr uint8_t f_{fid}_m{i}[] = {{{byte_array(mask)}}};")
            pattern_refs.append(f"Pattern{{{p['position']}, f_{fid}_p{i}, f_{fid}_m{i}}}")
        if pattern_refs:
            w(f"inline constexpr Pattern f_{fid}_patterns[] = {{{', '.join(pattern_refs)}}};")
        patterns_span = f"detail::f_{fid}_patterns" if pattern_refs else "std::span<const Pattern>{}"
        clsid = guid_initializer(fmt["clsid"]) if is_wic else null_guid
        container = guid_initializer(fmt["container"]) if is_wic else null_guid
        kind = "Kind::Picture" if fmt["kind"] == "picture" else "Kind::Video"
        pf_names = {"bgra8": "Bgra8", "rgba16": "Rgba16", "rgbahalf": "RgbaHalf", "rgbafloat": "RgbaFloat"}
        pfs = fmt.get("pixel_formats", ["bgra8"]) if is_wic else []
        if pfs:
            w(f"inline constexpr PixelFormat f_{fid}_pf[] = {{{', '.join('PixelFormat::' + pf_names[p] for p in pfs)}}};")
        pf_span = f"detail::f_{fid}_pf" if pfs else "std::span<const PixelFormat>{}"
        flags = ", ".join("true" if fmt.get(k, d) else "false" for k, d in (("lossless", True), ("animation", False), ("multiframe", False)))
        req = fmt.get("requires_any", [])
        if req:
            w(f"inline constexpr std::wstring_view f_{fid}_req[] = {{{', '.join(cpp_string(r, wide=True) for r in req)}}};")
        req_span = f"detail::f_{fid}_req" if req else "std::span<const std::wstring_view>{}"
        ext_req = fmt.get("requires_external", [])
        if ext_req:
            w(f"inline constexpr std::wstring_view f_{fid}_ext_req[] = {{{', '.join(cpp_string(r, wide=True) for r in ext_req)}}};")
        ext_req_span = f"detail::f_{fid}_ext_req" if ext_req else "std::span<const std::wstring_view>{}"
        overrides = fmt.get("icon_overrides", {})
        if overrides:
            ov = ", ".join(f"IconOverride{{{cpp_string(e, wide=True)}, {cpp_string(i, wide=True)}}}" for e, i in overrides.items())
            w(f"inline constexpr IconOverride f_{fid}_icons[] = {{{ov}}};")
        ov_span = f"detail::f_{fid}_icons" if overrides else "std::span<const IconOverride>{}"
        entries.append(
            f"    Format{{{cpp_string(fid)}, {cpp_string(fmt['name'], wide=True)}, {cpp_string(fmt['module'])}, "
            f"{'true' if is_wic else 'false'}, {clsid}, {container}, detail::f_{fid}_ext, detail::f_{fid}_mime, {patterns_span}, "
            f"{kind}, {'true' if fmt['default'] else 'false'}, {pf_span}, {flags}, {cpp_string(fmt.get('overlap', ''), wide=True)}, {'true' if fmt.get('implemented', True) else 'false'}, {req_span}, {'true' if fmt.get('replace_windows', False) else 'false'}, {ext_req_span}, {cpp_string(fmt.get('icon', ''), wide=True)}, {ov_span}}},"
        )
    w("} // namespace detail")
    w("")
    w("inline constexpr Format kAll[] = {")
    out.extend(entries)
    w("};")
    w("")
    w(f"inline constexpr GUID kVendor = {guid_initializer(data['vendor'])};")
    w("")
    w("inline constexpr Module kModules[] = {")
    for key, mod in data["modules"].items():
        w(f"    Module{{{cpp_string(key)}, {cpp_string(mod['dll'], wide=True)}, {'true' if mod['handler'] == 'wic' else 'false'}}},")
    w("};")
    w("")
    w("// Returns the format with this id, or nullptr.")
    w("constexpr const Format* find(std::string_view id) noexcept")
    w("{")
    w("    for (const auto& f : kAll)")
    w("    {")
    w("        if (f.id == id)")
    w("        {")
    w("            return &f;")
    w("        }")
    w("    }")
    w("    return nullptr;")
    w("}")
    w("")
    w("} // namespace wickit::formats")
    w("")
    return "\n".join(out)


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print(__doc__, file=sys.stderr)
        return 1
    src, dst = Path(argv[0]), Path(argv[1])
    data = tomllib.loads(src.read_text(encoding="utf-8"))
    errors = check(data)
    if errors:
        for e in errors:
            print(f"error: {e}", file=sys.stderr)
        return 1
    text = generate(data)
    if not dst.exists() or dst.read_text(encoding="utf-8") != text:
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_text(text, encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

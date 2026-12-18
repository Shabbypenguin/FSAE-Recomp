#!/usr/bin/env python3
# [MODS] Unified modder CLI for Four Swords Recomp:
#   extract-rom <rom.nds> <out_dir> [--unpack-all]  -> extract NitroFS (+ unpack all supported formats)
#   new-mod <mod_dir> [--name ...] [--author ...]    -> scaffold a clean mod folder for mods/
"""All-in-one NitroFS extractor, workspace unpacker, and mod scaffolder."""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import shutil
import struct
import sys
import tempfile
from collections import Counter, defaultdict
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import archive_tool
import kmsg_tool
import nftr_tool
import ntr_gfx_tool
import sdat_tool
import wave_tool
import zeldat_tool
import arm9_map_meta


def extract_nitrofs(rom_path: Path, out_dir: Path) -> list[Path]:
    """Extracts all named NitroFS files from an NDS/DSiWare .nds ROM using FNT+FAT."""
    data = rom_path.read_bytes()
    if len(data) < 0x160:
        raise ValueError("ROM file too small")
    fnt_off, fnt_sz, fat_off, fat_sz = struct.unpack_from("<4I", data, 0x40)
    if fnt_off + fnt_sz > len(data) or fat_off + fat_sz > len(data):
        raise ValueError("ROM FNT/FAT out of bounds")

    extracted: list[Path] = []

    def walk(dir_id: int, prefix: str) -> None:
        idx = dir_id & 0x0FFF
        if idx * 8 + 8 > fnt_sz:
            return
        sub_off, fid = struct.unpack_from("<IH", data, fnt_off + idx * 8)
        p = fnt_off + sub_off
        end_fnt = fnt_off + fnt_sz
        while p < end_fnt:
            ln = data[p]
            p += 1
            if ln == 0:
                break
            is_dir = (ln & 0x80) != 0
            nlen = ln & 0x7F
            name = data[p : p + nlen].decode("ascii", errors="replace")
            p += nlen
            if is_dir:
                sub_id = struct.unpack_from("<H", data, p)[0]
                p += 2
                walk(sub_id, f"{prefix}{name}/")
            else:
                if fid * 8 + 8 <= fat_sz:
                    s, e = struct.unpack_from("<2I", data, fat_off + fid * 8)
                    dst = out_dir / f"{prefix}{name}"
                    dst.parent.mkdir(parents=True, exist_ok=True)
                    dst.write_bytes(data[s:e])
                    extracted.append(dst)
                fid += 1

    walk(0xF000, "")
    return extracted


def unpack_workspace(raw_dir: Path, unpacked_dir: Path) -> None:
    """Runs appropriate Stage B unpackers across all extracted NitroFS files."""
    import json

    for src in sorted(raw_dir.rglob("*")):
        if not src.is_file():
            continue
        rel = src.relative_to(raw_dir)
        name_l = src.name.lower()
        if name_l.endswith(".kmsg"):
            doc = kmsg_tool.unpack_kmsg(src.read_bytes())
            dst = unpacked_dir / (rel.as_posix() + ".json")
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_text(json.dumps(doc, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
            print(f"  [kmsg]    {rel} -> {dst.relative_to(unpacked_dir)}")
        elif name_l.endswith(".blz") or name_l.endswith(".cmp"):
            dst = unpacked_dir / rel
            archive_tool.unpack_auto(src, dst)
            print(f"  [archive] {rel} -> {dst.relative_to(unpacked_dir)}/")
        elif name_l.startswith("zeldat") or name_l == "zelmap.bin":
            dst = unpacked_dir / rel
            zeldat_tool.unpack_zeldat(src.read_bytes(), dst)
            print(f"  [zeldat]  {rel} -> {dst.relative_to(unpacked_dir)}/")
        elif name_l.endswith(".nftr"):
            dst = unpacked_dir / rel
            nftr_tool.unpack_nftr(src, dst)
            print(f"  [nftr]    {rel} -> {dst.relative_to(unpacked_dir)}/")
        elif name_l.endswith(".wave"):
            fmt, rate = wave_tool.infer_spec(src, None, None)
            raw = src.read_bytes()
            samples = wave_tool.decode_ds_adpcm(raw) if fmt == "adpcm" else wave_tool.decode_pcm8(raw)
            dst = unpacked_dir / rel.with_suffix(".wav")
            wave_tool.write_wav_mono16(dst, samples, rate)
            print(f"  [wave]    {rel} -> {dst.relative_to(unpacked_dir)}")


def scaffold_mod(mod_dir: Path, name: str, author: str) -> None:
    (mod_dir / "rom").mkdir(parents=True, exist_ok=True)
    (mod_dir / "entries" / "us.kmsg").mkdir(parents=True, exist_ok=True)
    (mod_dir / "mod.ini").write_text(
        f"name={name}\nversion=0.1.0\nauthor={author}\npriority=0\nenabled=true\n",
        encoding="utf-8",
    )
    (mod_dir / "README.txt").write_text(
        f"{name}\n\n"
        "- Place whole NitroFS file replacements inside rom/ (e.g. rom/zelda_tit.wave).\n"
        "- Place per-entry overrides inside entries/<archive_name>/ (e.g. entries/us.kmsg/patch.json).\n"
        "- Put this folder inside <FourSwordsRecomp>/mods/.\n",
        encoding="utf-8",
    )


# Fixed 16-entry display ramp used for 4bpp tilesheet PNGs: palette index == colour index.
_DISPLAY_PAL_RGB = [
    (0, 0, 0), (255, 0, 0), (0, 255, 0), (0, 0, 255),
    (255, 255, 0), (255, 0, 255), (0, 255, 255), (255, 128, 0),
    (128, 0, 255), (0, 128, 255), (128, 255, 0), (255, 0, 128),
    (128, 128, 128), (192, 192, 192), (64, 64, 64), (255, 255, 255),
]


def _rgb_to_bgr555_int(r: int, g: int, b: int) -> int:
    return (r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10)


DISPLAY_PAL555 = [_rgb_to_bgr555_int(r, g, b) for (r, g, b) in _DISPLAY_PAL_RGB]


def _write_indexed_png_opaque(path: Path, width: int, height: int, indices: list[int], pal555: list[int]) -> None:
    """Write an 8-bit indexed (color type 3) PNG with no tRNS chunk (fully opaque)."""
    import zlib

    def chunk(tag: bytes, payload: bytes) -> bytes:
        crc = zlib.crc32(tag + payload) & 0xFFFFFFFF
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", crc)

    plte = bytearray()
    for c in pal555[:256]:
        r = ((c & 0x1F) * 255) // 31
        g = (((c >> 5) & 0x1F) * 255) // 31
        b = (((c >> 10) & 0x1F) * 255) // 31
        plte.extend((r & 0xFF, g & 0xFF, b & 0xFF))
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 3, 0, 0, 0)
    raw = bytearray()
    for y in range(height):
        raw.append(0)
        raw.extend(indices[y * width : (y + 1) * width])
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"PLTE", bytes(plte))
        + chunk(b"IDAT", zlib.compress(bytes(raw), level=6))
        + chunk(b"IEND", b"")
    )
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(png)


def _sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _sha256_file(path: Path) -> str:
    return _sha256_bytes(Path(path).read_bytes())


def _sdat_files_list(edit_path: Path) -> list[dict]:
    """List the WAV sample files present under an sdat edit dir with their sha256."""
    out = []
    if not edit_path.is_dir():
        return out
    for wav in sorted(edit_path.glob("*.wav"), key=lambda p: p.name):
        if not wav.is_file():
            continue
        out.append({"rel": wav.name, "sha256": _sha256_file(wav)})
    return out


def _sdat_dir_hash(files_list: list[dict]) -> str:
    """Digest over a sorted rel+sha256 list for an sdat edit dir."""
    canonical = sorted(files_list, key=lambda x: x["rel"])
    payload = json.dumps(canonical, sort_keys=True, separators=(",", ":")).encode("utf-8")
    return _sha256_bytes(payload)


def _classify_nitrofs(name: str) -> str:
    low = name.lower()
    if low.endswith(".kmsg"):
        return "text"
    if low.endswith(".nftr"):
        return "font"
    if low.endswith(".wave"):
        return "audio"
    if low.endswith(".sdat"):
        return "sfx"
    if low == "zelmap.bin":
        return "terrain"
    if low.endswith(".blz") or low.endswith(".cmp") or low.startswith("zeldat"):
        return "archive"
    return "raw"


def _write_rgb_png(path: Path, width: int, height: int, pixels: list[tuple[int, int, int]]) -> None:
    """Write a minimal 8-bit RGB PNG using only stdlib zlib."""
    import zlib

    def chunk(tag: bytes, payload: bytes) -> bytes:
        crc = zlib.crc32(tag + payload) & 0xFFFFFFFF
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", crc)

    raw = bytearray()
    for y in range(height):
        raw.append(0)
        for x in range(width):
            r, g, b = pixels[y * width + x]
            raw.extend((r & 0xFF, g & 0xFF, b & 0xFF))
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(bytes(raw), level=6))
        + chunk(b"IEND", b"")
    )
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(png)




def _old_terrain_preview(preview_path, side, rows):
    """Fallback colour-index preview (pre-composed era)."""
    img_side = side * 4
    pixels = [(0, 0, 0)] * (img_side * img_side)
    for cy in range(side):
        for cx in range(side):
            mid = rows[cy][cx]
            hsh = hashlib.sha256(str(mid).encode("ascii")).digest()
            color = (hsh[0], hsh[1], hsh[2])
            for dy in range(4):
                for dx in range(4):
                    pixels[(cy * 4 + dy) * img_side + (cx * 4 + dx)] = color
    _write_rgb_png(preview_path, img_side, img_side, pixels)


def dump_workspace(rom_path: Path, workspace_dir: Path) -> dict:
    rom_path = Path(rom_path)
    workspace_dir = Path(workspace_dir)

    if workspace_dir.exists():
        if any(workspace_dir.iterdir()):
            raise ValueError(f"workspace already exists and is non-empty: {workspace_dir}")
    else:
        workspace_dir.mkdir(parents=True, exist_ok=True)

    rom_dir = workspace_dir / "rom"
    baseline_dir = workspace_dir / "baseline"
    edit_dir = workspace_dir / "edit"
    rom_dir.mkdir(parents=True, exist_ok=True)
    baseline_dir.mkdir(parents=True, exist_ok=True)
    edit_dir.mkdir(parents=True, exist_ok=True)

    files_meta_list = []
    extracted = extract_nitrofs(rom_path, rom_dir)
    # Baseline native unpacked tree (same layout as extract-rom --unpack-all).
    unpack_workspace(rom_dir, baseline_dir / "unpacked")

    # Collect top-level NitroFS files.
    top_files = sorted([p for p in rom_dir.iterdir() if p.is_file()], key=lambda p: p.name)

    files_meta = []
    for src in top_files:
        data = src.read_bytes()
        files_meta.append(
            {
                "name": src.name,
                "size": len(data),
                "sha256": _sha256_bytes(data),
                "kind": _classify_nitrofs(src.name),
                "editable": True,
            }
        )

    items: list[dict] = []
    previews: list[dict] = []

    # Text (.kmsg)
    text_count = 0
    for src in top_files:
        if not src.name.lower().endswith(".kmsg"):
            continue
        text_count += 1
        doc = kmsg_tool.unpack_kmsg(src.read_bytes())
        edit_rel = f"edit/text/{src.name}.json"
        edit_path = workspace_dir / edit_rel
        edit_path.parent.mkdir(parents=True, exist_ok=True)
        edit_path.write_text(json.dumps(doc, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        items.append(
            {
                "edit": edit_rel,
                "kind": "kmsg_json",
                "slot": {"file": src.name},
                "native": None,
                "baseline_sha256": _sha256_file(edit_path),
            }
        )

    # Fonts (.nftr)
    font_count = 0
    for src in top_files:
        if not src.name.lower().endswith(".nftr"):
            continue
        font_count += 1
        out_dir = edit_dir / "fonts" / src.name
        nftr_tool.unpack_nftr(src, out_dir)
        edit_rel = f"edit/fonts/{src.name}"
        # Represent the directory by its metrics file for a stable baseline hash.
        metrics_path = out_dir / "_metrics.json"
        items.append(
            {
                "edit": edit_rel,
                "kind": "nftr_dir",
                "slot": {"file": src.name},
                "native": None,
                "baseline_sha256": _sha256_file(metrics_path) if metrics_path.is_file() else None,
            }
        )

    # Audio (.wave)
    audio_count = 0
    for src in top_files:
        if not src.name.lower().endswith(".wave"):
            continue
        audio_count += 1
        fmt, rate = wave_tool.infer_spec(src, None, None)
        raw = src.read_bytes()
        samples = wave_tool.decode_ds_adpcm(raw) if fmt == "adpcm" else wave_tool.decode_pcm8(raw)
        edit_rel = f"edit/audio/{src.name}.wav"
        edit_path = workspace_dir / edit_rel
        wave_tool.write_wav_mono16(edit_path, samples, rate)
        items.append(
            {
                "edit": edit_rel,
                "kind": "wave_wav",
                "slot": {"file": src.name},
                "native": None,
                "params": {"format": fmt, "rate": rate},
                "baseline_sha256": _sha256_file(edit_path),
            }
        )

    # SFX (.sdat)
    sfx_count = 0
    sfx_samples = 0
    for src in top_files:
        if not src.name.lower().endswith(".sdat"):
            continue
        sfx_count += 1
        out_dir = edit_dir / "sfx" / src.name
        sdat_tool.unpack(src, out_dir)
        edit_rel = f"edit/sfx/{src.name}"
        files_list = _sdat_files_list(out_dir)
        sfx_samples += len(files_list)
        items.append(
            {
                "edit": edit_rel,
                "kind": "sdat_dir",
                "slot": {"file": src.name},
                "files": files_list,
                "baseline_sha256": _sdat_dir_hash(files_list),
            }
        )

    # Terrain (zelmap.bin)
    terrain_grids = 0
    terrain_skipped = 0
    zelmap_src = None
    for src in top_files:
        if src.name.lower() == "zelmap.bin":
            zelmap_src = src
            break
    # ARM9-derived per-room map metadata (cfg -> tileset group + palette bank).
    arm9_meta = None
    arm9_configs = None
    try:
        arm9_meta = arm9_map_meta.build_map_metadata(rom_path.read_bytes())
        arm9_configs = arm9_meta["configs"]
        arm9_maps = arm9_meta["maps"]
    except Exception as e:
        print(f"warning: ARM9 metadata extraction failed: {e}", file=sys.stderr)
        arm9_maps = {}
    maps_list = []
    if zelmap_src is not None:
        unpacked_dir = baseline_dir / "unpacked" / zelmap_src.name
        if unpacked_dir.is_dir():
            for entry_path in sorted(unpacked_dir.iterdir(), key=lambda p: p.name):
                if not entry_path.is_file() or entry_path.name == "_manifest.json":
                    continue
                data = entry_path.read_bytes()
                # Only real room maps: 28x28 (1568 B) or 63x63 (7938 B) uint16 grids.
                if len(data) not in (1568, 7938):
                    terrain_skipped += 1
                    continue
                n = len(data) // 2
                side = math.isqrt(n)
                if side * side != n:
                    terrain_skipped += 1
                    continue
                values_flat = list(struct.unpack(f"<{n}H", data))
                rows = [values_flat[i * side : (i + 1) * side] for i in range(side)]
                entry_name = entry_path.name
                edit_rel = f"edit/terrain/{entry_name}.json"
                edit_path = workspace_dir / edit_rel
                edit_path.parent.mkdir(parents=True, exist_ok=True)
                doc = {"entry": entry_name, "width": side, "height": side, "values": rows}
                edit_path.write_text(json.dumps(doc, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
                terrain_grids += 1

                meta = arm9_maps.get(entry_name.split(".")[0]) if arm9_maps else None
                source = meta.get("source") if meta else None
                cfg_val = meta.get("cfg") if meta else None
                group_val = meta.get("group") if meta else None
                palette_val = meta.get("palette") if meta else None

                # Composed preview PNG from ARM9 metadata; fallback to old index-map if missing.
                preview_rel = f"edit/terrain/{entry_name}.png"
                preview_path = workspace_dir / preview_rel
                if meta is not None and arm9_configs is not None:
                    try:
                        png_bytes = arm9_map_meta.render_room_preview(
                            workspace_dir, entry_name, meta, arm9_configs
                        )
                        preview_path.parent.mkdir(parents=True, exist_ok=True)
                        preview_path.write_bytes(png_bytes)
                    except Exception as e:
                        print(f"warning: composed render failed for {entry_name}: {e}", file=sys.stderr)
                        # fallback to old preview
                        _old_preview(preview_path, side, rows)
                else:
                    _old_preview(preview_path, side, rows)

                previews.append({
                    "png": preview_rel,
                    "from": edit_rel,
                    "readonly": True,
                    "cfg": cfg_val,
                    "group": group_val,
                    "palette": palette_val,
                    "source": source,
                })

                item = {
                    "edit": edit_rel,
                    "kind": "terrain_grid_json",
                    "slot": {"file": zelmap_src.name, "entry": entry_name},
                    "native": f"baseline/unpacked/{zelmap_src.name}/{entry_name}",
                    "baseline_sha256": _sha256_file(edit_path),
                }
                if meta is not None:
                    item["room"] = {
                        "cfg": cfg_val,
                        "group": group_val,
                        "palette": palette_val,
                        "source": source,
                        "m_idx": meta.get("m_idx"),
                    }
                items.append(item)

                # maps.json entry
                if meta is not None:
                    maps_list.append({
                        "entry": entry_name,
                        "width": side,
                        "height": side,
                        "m_idx": meta.get("m_idx"),
                        "cfg": cfg_val,
                        "group": group_val,
                        "palette": "zeldat.bin/%04d.bin" % palette_val if palette_val is not None else None,
                        "source": source,
                        "area": meta.get("area"),
                        "kind": meta.get("kind"),
                    })

    # Write edit/terrain/maps.json (sorted by entry).
    if maps_list:
        maps_list.sort(key=lambda x: x["entry"])
        maps_path = edit_dir / "terrain" / "maps.json"
        maps_path.parent.mkdir(parents=True, exist_ok=True)
        maps_path.write_text(json.dumps(maps_list, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    # Graphics (NCGR/RGCN) for every unpacked archive.
    gfx_count = 0
    gfx_base = edit_dir / "gfx"
    unpacked_root = baseline_dir / "unpacked"
    if unpacked_root.is_dir():
        for archive_dir in sorted([p for p in unpacked_root.iterdir() if p.is_dir()], key=lambda p: p.name):
            out_dir = gfx_base / archive_dir.name
            metas = ntr_gfx_tool.export_archive_pngs(archive_dir, out_dir)
            for m in metas:
                gfx_count += 1
                native_rel = f"baseline/unpacked/{archive_dir.name}/{m['src_rel']}"
                palette_rel = (
                    f"baseline/unpacked/{archive_dir.name}/{m['palette_rel']}" if m["palette_rel"] else None
                )
                items.append(
                    {
                        "edit": f"edit/gfx/{archive_dir.name}/{m['png_rel']}",
                        "kind": "ncgr_png",
                        "slot": {"file": archive_dir.name, "entry": m["src_rel"]},
                        "native": native_rel,
                        "palette": palette_rel,
                        "width": m["width"],
                        "height": m["height"],
                        "bpp": m["bpp"],
                        "baseline_sha256": _sha256_file(workspace_dir / "edit" / "gfx" / archive_dir.name / m["png_rel"]),
                    }
                )

    # Palettes (zeldat.bin entries 0000..0145 are BGR555 palette chunks).
    palette_count = 0
    # Tilesheets (4bpp 8x8 tile chunks) across zeldat files.
    tilesheet_count = 0
    _zeldat_files = ["zeldat.bin", "zeldat_us_en.bin", "zeldat_us_fr.bin", "zeldat_us_sp.bin"]
    for zname in _zeldat_files:
        unpacked_dir = baseline_dir / "unpacked" / zname
        if not unpacked_dir.is_dir():
            continue
        for entry_path in sorted(
            [p for p in unpacked_dir.iterdir() if p.is_file() and p.name != "_manifest.json"],
            key=lambda p: p.name,
        ):
            data = entry_path.read_bytes()
            if not data:
                continue
            try:
                idx = int(entry_path.stem)
            except ValueError:
                idx = -1

            # Palette chunks: only zeldat.bin entries 0000..0145.
            is_palette = (zname == "zeldat.bin" and 0 <= idx <= 145)
            # Tile chunks.
            if zname == "zeldat.bin":
                is_tile = (146 <= idx <= 658) and (len(data) % 32 == 0)
            else:
                is_tile = (len(data) % 32 == 0)

            if is_palette:
                count = len(data) // 2
                colors: list[str] = []
                for i in range(count):
                    val = struct.unpack_from("<H", data, i * 2)[0]
                    r5 = val & 0x1F
                    g5 = (val >> 5) & 0x1F
                    b5 = (val >> 10) & 0x1F
                    r8 = (r5 << 3) | (r5 >> 2)
                    g8 = (g5 << 3) | (g5 >> 2)
                    b8 = (b5 << 3) | (b5 >> 2)
                    colors.append(f"#{r8:02x}{g8:02x}{b8:02x}")
                edit_rel = f"edit/palettes/{zname}/{entry_path.name}.json"
                edit_path = workspace_dir / edit_rel
                edit_path.parent.mkdir(parents=True, exist_ok=True)
                doc = {"entry": entry_path.name, "count": count, "colors": colors}
                edit_path.write_text(json.dumps(doc, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
                items.append(
                    {
                        "edit": edit_rel,
                        "kind": "palette_json",
                        "slot": {"file": zname, "entry": entry_path.name},
                        "native": f"baseline/unpacked/{zname}/{entry_path.name}",
                        "baseline_sha256": _sha256_file(edit_path),
                    }
                )
                palette_count += 1

            if is_tile:
                ntiles = len(data) // 32
                cols = 16
                width = 128
                height = math.ceil(ntiles / cols) * 8
                indices = ntr_gfx_tool._tiles_to_indices(data, width, height, 4, False)
                edit_rel = f"edit/tilesheets/{zname}/{entry_path.name}.png"
                edit_path = workspace_dir / edit_rel
                _write_indexed_png_opaque(edit_path, width, height, indices, DISPLAY_PAL555)
                items.append(
                    {
                        "edit": edit_rel,
                        "kind": "tilesheet_png",
                        "slot": {"file": zname, "entry": entry_path.name},
                        "native": f"baseline/unpacked/{zname}/{entry_path.name}",
                        "tiles": ntiles,
                        "cols": cols,
                        "width": width,
                        "height": height,
                        "bpp": 4,
                        "baseline_sha256": _sha256_file(edit_path),
                    }
                )
                tilesheet_count += 1

    # Raw files (no converter above): byte copy.
    raw_count = 0
    for src in top_files:
        kind = _classify_nitrofs(src.name)
        if kind != "raw":
            continue
        raw_count += 1
        edit_rel = f"edit/raw/{src.name}"
        edit_path = workspace_dir / edit_rel
        edit_path.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, edit_path)
        items.append(
            {
                "edit": edit_rel,
                "kind": "raw_file",
                "slot": {"file": src.name},
                "native": None,
                "baseline_sha256": _sha256_file(edit_path),
            }
        )

    # Sort items and files deterministically.
    items.sort(key=lambda x: x["edit"])
    files_meta.sort(key=lambda x: x["name"])
    previews.sort(key=lambda x: x["png"])

    manifest = {
        "version": 1,
        "tool": "modkit dump",
        "files": files_meta,
        "items": items,
        "previews": previews,
        "summary": {
            "nitrofs_files": len(files_meta),
            "text": text_count,
            "gfx_png": gfx_count,
            "fonts": font_count,
            "audio": audio_count,
            "sfx": sfx_count,
            "sfx_samples": sfx_samples,
            "terrain_grids": terrain_grids,
            "terrain_skipped_chunks": terrain_skipped,
            "palettes": palette_count,
            "tilesheets": tilesheet_count,
            "raw_files": raw_count,
        },
    }
    (workspace_dir / "manifest.json").write_text(
        json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )

    print(
        "Dumped workspace -> "
        f"{workspace_dir} (nitrofs_files={len(files_meta)}, text={text_count}, "
        f"gfx_png={gfx_count}, fonts={font_count}, audio={audio_count}, "
        f"sfx={sfx_count}, sfx_samples={sfx_samples}, "
        f"terrain_grids={terrain_grids}, terrain_skipped_chunks={terrain_skipped}, "
        f"palettes={palette_count}, tilesheets={tilesheet_count}, "
        f"raw_files={raw_count})"
    )
    return manifest


def _kmsg_patch_bytes(workspace_dir: Path, item: dict) -> bytes | None:
    """Return a Stage C KMSG patch for a changed kmsg JSON, or None if no semantic diff."""
    slot = item["slot"]
    file_name = slot["file"]
    orig_path = workspace_dir / "rom" / file_name
    if not orig_path.is_file():
        raise ValueError(f"original ROM file missing: rom/{file_name}")
    orig_doc = kmsg_tool.unpack_kmsg(orig_path.read_bytes())
    edited_path = workspace_dir / item["edit"]
    edited_doc = json.loads(edited_path.read_text(encoding="utf-8"))

    if not isinstance(edited_doc, dict):
        raise ValueError("edited KMSG JSON must be an object")
    allowed_keys = {"format", "version", "unk", "entries"}
    if set(edited_doc) - allowed_keys:
        raise ValueError(f"unexpected top-level keys: {sorted(set(edited_doc) - allowed_keys)}")

    if edited_doc.get("format") != orig_doc.get("format"):
        raise ValueError("KMSG 'format' changed (not representable as a patch)")
    if edited_doc.get("version") != orig_doc.get("version"):
        raise ValueError("KMSG 'version' changed (not representable as a patch)")
    if edited_doc.get("unk") != orig_doc.get("unk"):
        raise ValueError("KMSG 'unk' changed (not representable as a patch)")

    orig_entries = orig_doc.get("entries", [])
    edited_entries = edited_doc.get("entries", [])
    if not isinstance(orig_entries, list) or not isinstance(edited_entries, list):
        raise ValueError("KMSG 'entries' must be an array")

    orig_by_id: dict[int, dict] = {}
    for entry in orig_entries:
        if not isinstance(entry, dict) or "id" not in entry:
            raise ValueError("invalid original KMSG entry")
        orig_by_id[int(entry["id"])] = entry
    edited_by_id: dict[int, dict] = {}
    for entry in edited_entries:
        if not isinstance(entry, dict) or "id" not in entry:
            raise ValueError("invalid edited KMSG entry")
        eid = int(entry["id"])
        if eid in edited_by_id:
            raise ValueError(f"duplicate KMSG entry id {eid}")
        edited_by_id[eid] = entry

    if set(orig_by_id) != set(edited_by_id):
        raise ValueError(
            "KMSG entry ids changed (add/remove is not representable as a patch)"
        )

    patch_entries: list[dict] = []
    for eid, orig_entry in orig_by_id.items():
        edited_entry = edited_by_id[eid]
        orig_strings = orig_entry.get("strings", {})
        edited_strings = edited_entry.get("strings", {})
        if not isinstance(orig_strings, dict) or not isinstance(edited_strings, dict):
            raise ValueError(f"KMSG entry {eid} strings must be an object")
        changed_strings: dict[str, str] = {}
        for lang in set(orig_strings) | set(edited_strings):
            old_val = orig_strings.get(lang, "")
            new_val = edited_strings.get(lang, "")
            if old_val is None:
                old_val = ""
            if new_val is None:
                new_val = ""
            if not isinstance(old_val, str) or not isinstance(new_val, str):
                raise ValueError(
                    f"KMSG entry {eid} language {lang!r} value must be a string"
                )
            if new_val != old_val:
                changed_strings[lang] = new_val
        if changed_strings:
            patch_entries.append({"id": eid, "strings": changed_strings})

    if not patch_entries:
        return None
    return (json.dumps({"entries": patch_entries}, ensure_ascii=False, indent=2) + "\n").encode(
        "utf-8"
    )


def build_mod(workspace_dir: Path, mod_dir: Path, name: str | None, author: str | None) -> int:
    workspace_dir = Path(workspace_dir)
    mod_dir = Path(mod_dir)
    manifest_path = workspace_dir / "manifest.json"
    if not manifest_path.is_file():
        raise ValueError(f"manifest not found: {manifest_path}")
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    items = manifest.get("items", [])

    outputs: list[tuple[str, bytes]] = []
    changed_kinds: Counter = Counter()

    # Convert everything in memory first; any failure aborts before writing mod_dir.
    for item in items:
        edit_rel = item["edit"]
        edit_path = workspace_dir / edit_rel
        if not edit_path.exists():
            print(f"warning: deleted editable file, skipping: {edit_rel}", file=sys.stderr)
            continue
        kind_peek = item.get("kind")
        if edit_path.is_file():
            current_hash = _sha256_file(edit_path)
        elif edit_path.is_dir():
            if kind_peek == "sdat_dir":
                current_files_peek = _sdat_files_list(edit_path)
                current_hash = _sdat_dir_hash(current_files_peek)
            else:
                metrics_path = edit_path / "_metrics.json"
                current_hash = _sha256_file(metrics_path) if metrics_path.is_file() else None
        else:
            current_hash = None
        if current_hash is not None and current_hash == item.get("baseline_sha256"):
            continue
        if current_hash is None:
            # Unknown directory layout: treat as changed.
            pass

        kind = item["kind"]
        slot = item["slot"]
        file_name = slot["file"]
        try:
            if kind == "ncgr_png":
                native_rel = item.get("native")
                if not native_rel:
                    raise ValueError("missing native template path")
                template = (workspace_dir / native_rel).read_bytes()
                info = ntr_gfx_tool.parse_ncgr(template)
                native_w = info["tiles_w"] * 8
                native_h = info["tiles_h"] * 8
                if native_w != item.get("width") or native_h != item.get("height"):
                    raise ValueError(
                        f"manifest dimensions {item.get('width')}x{item.get('height')} "
                        f"do not match native {native_w}x{native_h}"
                    )
                pal_rel = item.get("palette")
                if pal_rel:
                    pal555 = ntr_gfx_tool.parse_nclr((workspace_dir / pal_rel).read_bytes())
                else:
                    pal555 = [((i * 31 // 255) * 0x0421) for i in range(256)]
                out_bytes = ntr_gfx_tool.import_ncgr_from_png(
                    edit_path, template, pal555, item["width"], item["height"]
                )
                out_rel = f"entries/{file_name}/{slot['entry']}"

            elif kind == "terrain_grid_json":
                doc = json.loads(edit_path.read_text(encoding="utf-8"))
                if not isinstance(doc, dict):
                    raise ValueError("terrain JSON must be an object")
                if doc.get("entry") != slot["entry"]:
                    raise ValueError(
                        f"terrain entry {doc.get('entry')!r} does not match slot {slot['entry']!r}"
                    )
                width = doc.get("width")
                height = doc.get("height")
                values = doc.get("values")
                if not isinstance(width, int) or not isinstance(height, int) or width <= 0 or height <= 0:
                    raise ValueError("invalid terrain width/height")
                if not isinstance(values, list) or len(values) != height:
                    raise ValueError(f"terrain values must have {height} rows")
                flat: list[int] = []
                for row in values:
                    if not isinstance(row, list) or len(row) != width:
                        raise ValueError(f"terrain row must have {width} values")
                    for value in row:
                        if isinstance(value, bool) or not isinstance(value, int):
                            raise ValueError("terrain values must be integers")
                        if value < 0 or value > 65535:
                            raise ValueError("terrain value out of uint16 range")
                        flat.append(value)
                out_bytes = struct.pack(f"<{width * height}H", *flat)
                native_rel = item.get("native")
                if native_rel:
                    native_bytes = (workspace_dir / native_rel).read_bytes()
                    if len(native_bytes) != len(out_bytes):
                        raise ValueError(
                            f"terrain output {len(out_bytes)} bytes != native {len(native_bytes)} bytes"
                        )
                out_rel = f"entries/{file_name}/{slot['entry']}"

            elif kind == "kmsg_json":
                patch_bytes = _kmsg_patch_bytes(workspace_dir, item)
                if patch_bytes is None:
                    continue
                out_bytes = patch_bytes
                out_rel = f"entries/{file_name}/patch.json"

            elif kind == "wave_wav":
                params = item.get("params") or {}
                fmt = params.get("format")
                rate = params.get("rate")
                if fmt is None or rate is None:
                    inferred_fmt, inferred_rate = wave_tool.infer_spec(Path(file_name), None, None)
                    fmt = inferred_fmt if fmt is None else fmt
                    rate = inferred_rate if rate is None else rate
                samples, src_rate = wave_tool.read_wav_mono(edit_path)
                samples = wave_tool.resample_linear(samples, src_rate, int(rate))
                if fmt == "adpcm":
                    out_bytes = wave_tool.encode_ds_adpcm(samples)
                else:
                    out_bytes = wave_tool.encode_pcm8(samples)
                match_size = params.get("match_size")
                if match_size:
                    if len(out_bytes) < int(match_size):
                        out_bytes = out_bytes + b"\x00" * (int(match_size) - len(out_bytes))
                    elif len(out_bytes) > int(match_size):
                        out_bytes = out_bytes[: int(match_size)]
                out_rel = f"rom/{file_name}"

            elif kind == "nftr_dir":
                out_bytes = nftr_tool.repack_nftr(edit_path)
                out_rel = f"rom/{file_name}"

            elif kind == "raw_file":
                out_bytes = edit_path.read_bytes()
                out_rel = f"rom/{file_name}"

            elif kind == "sdat_dir":
                recorded = item.get("files") or []
                recorded_map = {f["rel"]: f["sha256"] for f in recorded if isinstance(f, dict)}
                current_files = _sdat_files_list(edit_path)
                current_map = {f["rel"]: f["sha256"] for f in current_files}
                if set(current_map) != set(recorded_map):
                    added = sorted(set(current_map) - set(recorded_map))
                    removed = sorted(set(recorded_map) - set(current_map))
                    raise ValueError(
                        f"SFX sample set changed (added={added}, removed={removed}); "
                        "only modifying existing samples is allowed"
                    )
                fd, tmp_name = tempfile.mkstemp(prefix="sdat_repack_", suffix=".sdat")
                os.close(fd)
                tmp_path = Path(tmp_name)
                try:
                    if tmp_path.exists():
                        tmp_path.unlink()
                    sdat_tool.repack(edit_path, tmp_path)
                    out_bytes = tmp_path.read_bytes()
                finally:
                    try:
                        tmp_path.unlink()
                    except FileNotFoundError:
                        pass
                out_rel = f"rom/{file_name}"

            elif kind == "palette_json":
                doc = json.loads(edit_path.read_text(encoding="utf-8"))
                if not isinstance(doc, dict):
                    raise ValueError("palette JSON must be an object")
                if doc.get("entry") != slot["entry"]:
                    raise ValueError(
                        f"palette entry {doc.get('entry')!r} does not match slot {slot['entry']!r}"
                    )
                count = doc.get("count")
                colors = doc.get("colors")
                if isinstance(count, bool) or not isinstance(count, int) or count <= 0:
                    raise ValueError("invalid palette count")
                if not isinstance(colors, list) or len(colors) != count:
                    raise ValueError(
                        f"palette colors length {len(colors) if isinstance(colors, list) else '?'} "
                        f"!= count {count}"
                    )
                native_rel = item.get("native")
                if not native_rel:
                    raise ValueError("missing native template path")
                native_bytes = (workspace_dir / native_rel).read_bytes()
                if len(native_bytes) != count * 2:
                    raise ValueError(
                        f"palette native size {len(native_bytes)} != count*2 {count * 2}"
                    )
                import re as _re
                out = bytearray()
                for c in colors:
                    if not isinstance(c, str) or _re.fullmatch(r"#[0-9a-fA-F]{6}", c) is None:
                        raise ValueError(f"invalid colour string {c!r}")
                    r8 = int(c[1:3], 16)
                    g8 = int(c[3:5], 16)
                    b8 = int(c[5:7], 16)
                    r5 = r8 >> 3
                    g5 = g8 >> 3
                    b5 = b8 >> 3
                    val = r5 | (g5 << 5) | (b5 << 10)
                    out += struct.pack("<H", val)
                if len(out) != len(native_bytes):
                    raise ValueError(
                        f"palette output {len(out)} bytes != native {len(native_bytes)} bytes"
                    )
                out_bytes = bytes(out)
                out_rel = f"entries/{file_name}/{slot['entry']}"

            elif kind == "tilesheet_png":
                native_rel = item.get("native")
                if not native_rel:
                    raise ValueError("missing native template path")
                native_bytes = (workspace_dir / native_rel).read_bytes()
                if len(native_bytes) == 0 or len(native_bytes) % 32 != 0:
                    raise ValueError("native is not a whole number of 4bpp tiles")
                expected_w = item.get("width")
                expected_h = item.get("height")
                if isinstance(expected_w, bool) or not isinstance(expected_w, int):
                    raise ValueError("invalid tilesheet width")
                if isinstance(expected_h, bool) or not isinstance(expected_h, int):
                    raise ValueError("invalid tilesheet height")
                indices = ntr_gfx_tool.png_to_indices(
                    edit_path, expected_w, expected_h, DISPLAY_PAL555, 4
                )
                full = ntr_gfx_tool._indices_to_tiles(indices, expected_w, expected_h, 4, False)
                out_bytes = full[: len(native_bytes)]
                if len(out_bytes) != len(native_bytes):
                    raise ValueError(
                        f"tilesheet output {len(out_bytes)} bytes != native {len(native_bytes)} bytes"
                    )
                out_rel = f"entries/{file_name}/{slot['entry']}"

            else:
                # Backwards-tolerant: skip unknown kinds instead of aborting.
                print(f"warning: unknown item kind {kind!r}, skipping: {edit_rel}", file=sys.stderr)
                continue

        except Exception as exc:
            print(f"error: {edit_rel}: {exc}", file=sys.stderr)
            return 1

        outputs.append((out_rel, out_bytes))
        changed_kinds[kind] += 1

    if not outputs:
        print("no changes")
        return 0

    mod_dir.mkdir(parents=True, exist_ok=True)
    mod_ini = mod_dir / "mod.ini"
    if not mod_ini.exists():
        mod_name = name or mod_dir.name
        mod_author = author or "Modder"
        mod_ini.write_text(
            f"name={mod_name}\nversion=0.1.0\nauthor={mod_author}\npriority=0\nenabled=true\n",
            encoding="utf-8",
        )

    for out_rel, out_bytes in outputs:
        dst = mod_dir / out_rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(out_bytes)

    # Accept the edited files as the new baseline so a subsequent build with no
    # further edits reports "no changes".
    for item in items:
        edit_path = workspace_dir / item["edit"]
        if not edit_path.exists():
            continue
        if edit_path.is_file():
            item["baseline_sha256"] = _sha256_file(edit_path)
        elif edit_path.is_dir():
            if item.get("kind") == "sdat_dir":
                files_list = _sdat_files_list(edit_path)
                item["files"] = files_list
                item["baseline_sha256"] = _sdat_dir_hash(files_list)
            else:
                metrics_path = edit_path / "_metrics.json"
                if metrics_path.is_file():
                    item["baseline_sha256"] = _sha256_file(metrics_path)
    manifest_path.write_text(
        json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )

    kind_summary = ", ".join(f"{k}={v}" for k, v in sorted(changed_kinds.items()))
    print(f"Built mod -> {mod_dir} ({len(outputs)} changed item(s): {kind_summary})")
    for out_rel, _ in outputs:
        print(f"  {out_rel}")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Four Swords Recomp modding toolkit CLI.")
    sub = ap.add_subparsers(dest="cmd", required=False)

    p_ex = sub.add_parser("extract-rom", help="Extract all NitroFS files from rom.nds (and optionally unpack them).")
    p_ex.add_argument("rom", type=Path)
    p_ex.add_argument("out_dir", type=Path)
    p_ex.add_argument("--unpack-all", action="store_true", help="Also unpack KMSG, NARC/BLZ, LZ11, zeldat, NFTR, and .wave into out_dir/unpacked.")

    p_new = sub.add_parser("new-mod", help="Create a starter mod folder ready for mods/.")
    p_new.add_argument("mod_dir", type=Path)
    p_new.add_argument("--name", default=None)
    p_new.add_argument("--author", default="Modder")

    p_dump = sub.add_parser("dump", help="Dump a ROM into an editable modkit workspace with manifest.")
    p_dump.add_argument("rom", type=Path)
    p_dump.add_argument("workspace_dir", type=Path)

    p_build = sub.add_parser("build", help="Build a per-entry mod from an edited workspace.")
    p_build.add_argument("workspace_dir", type=Path)
    p_build.add_argument("mod_dir", type=Path)
    p_build.add_argument("--name", default=None)
    p_build.add_argument("--author", default="Modder")

    p_gui = sub.add_parser("gui", help="Open the modkit graphical interface.")
    p_gui.add_argument("--smoke-test", action="store_true", help=argparse.SUPPRESS)

    args = ap.parse_args(argv)

    if args.cmd is None:
        try:
            from modkit_gui import run_gui
        except Exception as exc:
            ap.print_help()
            print(f"\n(GUI unavailable: {exc})", file=sys.stderr)
            return 2
        return run_gui()

    if args.cmd == "extract-rom":
        raw_dir = args.out_dir / "rom" if args.unpack_all else args.out_dir
        files = extract_nitrofs(args.rom, raw_dir)
        print(f"Extracted {len(files)} NitroFS files -> {raw_dir}")
        if args.unpack_all:
            unpack_workspace(raw_dir, args.out_dir / "unpacked")
        return 0

    if args.cmd == "new-mod":
        mod_name = args.name or args.mod_dir.name
        scaffold_mod(args.mod_dir, mod_name, args.author)
        print(f"Created mod template -> {args.mod_dir}")
        return 0

    if args.cmd == "dump":
        dump_workspace(args.rom, args.workspace_dir)
        return 0

    if args.cmd == "build":
        return build_mod(args.workspace_dir, args.mod_dir, args.name, args.author)

    if args.cmd == "gui":
        try:
            from modkit_gui import run_gui
        except Exception as exc:
            print(f"GUI unavailable: {exc}", file=sys.stderr)
            return 2
        return run_gui(smoke_test=bool(getattr(args, "smoke_test", False)))

    return 2


if __name__ == "__main__":
    raise SystemExit(main())

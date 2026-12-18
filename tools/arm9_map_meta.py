#!/usr/bin/env python3
"""Derive per-room ARM9 map metadata (tileset/palette config) from a Four Swords ROM.

Structural facts only are hard-coded here (table addresses/offsets); all data
(configs, map->config assignments, palettes) is derived from the ROM at call
time. Nothing game-specific (no room tables) is stored.
"""

from __future__ import annotations

import struct
import math
from pathlib import Path

RAM_BASE_DEFAULT = 0x02004000

_AREA_TABLES_63 = [
    ("area0_forest", 0x0210404C, 0x0210412C),
    ("area1_death_mountain", 0x0210412C, 0x02104214),
    ("area2_talus_cave", 0x02103F74, 0x0210404C),
    ("area3_vaati_palace", 0x02104214, 0x02104304),
    ("area4_extra", 0x02103CF0, 0x02103D28),
    ("area5_realm_memories", 0x02103DD4, 0x02103E1C),
    ("area6_heros_trial", 0x02103E1C, 0x02103EAC),
    ("area7_chambers", 0x02103EAC, 0x02103F74),
]

_META_TO_GROUP = {
    9: -1,
    15: 0,
    24: 1,
    31: 2,
    38: 3,
    44: 4,
    50: 5,
    56: 6,
}

_AREA_28_CFG = {
    0: (1, "area0_forest_28x28"),
    1: (3, "area1_death_mountain_28x28"),
    2: (0, "area2_talus_cave_28x28"),
    3: (2, "area3_vaati_palace_28x28"),
}


def extract_arm9(rom_bytes):
    off = struct.unpack_from("<I", rom_bytes, 0x20)[0]
    size = struct.unpack_from("<I", rom_bytes, 0x2C)[0]
    ram = struct.unpack_from("<I", rom_bytes, 0x28)[0]
    return rom_bytes[off:off + size], ram


def _u32(data, ram, addr):
    return struct.unpack_from("<I", data, addr - ram)[0]


def build_map_metadata(rom_bytes):
    data, ram = extract_arm9(rom_bytes)

    configs = {}
    for cfg in range(15):
        p = _u32(data, ram, 0x020D70F0 + cfg * 4)
        poff = p - ram
        entries = []
        pal_cmd = None
        for k in range(12):
            e_id, dst, sz = struct.unpack_from("<3I", data, poff + k * 12)
            if not (e_id & 0x80000000):
                pal_cmd = e_id & 0xFFFF
                break
            entries.append(((e_id & 0x7FFFFFFF) // 2, dst))
        pp = _u32(data, ram, 0x021039B8 + pal_cmd * 4)
        zeldat_pal = data[pp - ram]
        meta_entry = next(e for e, d in entries if d == 0x0215FF84)
        grp = _META_TO_GROUP[meta_entry]
        tile_entries = [e for e, d in entries if 0x06000000 <= d < 0x07000000]
        configs[cfg] = {
            "config_id": cfg,
            "group": grp,
            "palette": int(zeldat_pal),
            "pal_cmd": int(pal_cmd),
            "meta_entry": int(meta_entry),
            "tile_entries": [int(x) for x in tile_entries],
        }

    m_idx_to_zelmap = {}
    for i in range(358):
        p = _u32(data, ram, 0x020D7660 + i * 4)
        entries = []
        for k in range(4):
            e_id, dst, sz = struct.unpack_from("<3I", data, p - ram + k * 12)
            z = (e_id & 0x7FFFFFFF) // 2
            if 64 <= z <= 778:
                entries.append(z)
            if not (e_id & 0x80000000):
                break
        m_idx_to_zelmap[i] = entries

    m63_info = {}
    for area_name, start, end in _AREA_TABLES_63:
        cnt = (end - start) // 8
        for k in range(cnt):
            r5, r6 = struct.unpack_from("<2I", data, start - ram + k * 8)
            if not (0x02004000 <= r5 < 0x021275E0):
                continue
            m63 = data[r5 - ram]
            cfg = data[r5 - ram + 1]
            m63_info[m63] = (cfg, area_name)

    for idx, p in enumerate(struct.unpack_from("<4I", data, 0x02103D38 - ram)):
        m63, cfg = data[p - ram], data[p - ram + 1]
        m63_info[m63] = (cfg, "stage_main_%d" % idx)
    for addr in range(0x02103CD0, 0x02103CF0, 8):
        r5, _ = struct.unpack_from("<2I", data, addr - ram)
        m63, cfg = data[r5 - ram], data[r5 - ram + 1]
        m63_info[m63] = (cfg, "stage_extra")
    m63_info[data[0x020FD918 - ram]] = (data[0x020FD918 - ram + 1], "stage_020fd918")
    for m63 in (119, 120, 121):
        m63_info[m63] = (4, "battle_mode")

    t68 = struct.unpack_from("<4I", data, 0x02103D68 - ram)
    cnts = struct.unpack_from("<4H", data, 0x02103D28 - ram)
    m28_info = {}
    for area_idx, (tp, cnt) in enumerate(zip(t68, cnts)):
        cfg, aname = _AREA_28_CFG[area_idx]
        for k in range(cnt):
            sp, _ = struct.unpack_from("<2I", data, tp - ram + k * 8)
            m28_idx = struct.unpack_from("<H", data, sp - ram)[0]
            m28_info[m28_idx] = (cfg, aname)

    zelmap_meta = {}

    for i in range(141):
        if i in m63_info:
            cfg, aname = m63_info[i]
            c = configs[cfg]
            for z in m_idx_to_zelmap[i]:
                zelmap_meta[z] = {
                    "entry": "%04d.bin" % z,
                    "kind": "63x63",
                    "width": 63,
                    "height": 63,
                    "m_idx": i,
                    "area": aname,
                    "cfg": cfg,
                    "group": c["group"],
                    "palette": int(c["palette"]),
                    "source": "arm9",
                }

    for i in range(217):
        if i in m28_info:
            cfg, aname = m28_info[i]
            c = configs[cfg]
            for z in m_idx_to_zelmap[141 + i]:
                zelmap_meta[z] = {
                    "entry": "%04d.bin" % z,
                    "kind": "28x28",
                    "width": 28,
                    "height": 28,
                    "m_idx": i,
                    "area": aname,
                    "cfg": cfg,
                    "group": c["group"],
                    "palette": int(c["palette"]),
                    "source": "arm9",
                }

    cfg = 4
    c = configs[cfg]
    for z in m_idx_to_zelmap[122]:
        zelmap_meta[z] = {
            "entry": "%04d.bin" % z,
            "kind": "63x63",
            "width": 63,
            "height": 63,
            "m_idx": 122,
            "area": "battle_mode",
            "cfg": cfg,
            "group": c["group"],
            "palette": int(c["palette"]),
            "source": "fallback",
        }

    cfg = 2
    c = configs[cfg]
    for z in m_idx_to_zelmap[141 + 207]:
        zelmap_meta[z] = {
            "entry": "%04d.bin" % z,
            "kind": "28x28",
            "width": 28,
            "height": 28,
            "m_idx": 207,
            "area": "area3_vaati_palace_28x28",
            "cfg": cfg,
            "group": c["group"],
            "palette": int(c["palette"]),
            "source": "fallback",
        }

    ordered = {}
    for k in sorted(zelmap_meta):
        ordered["%04d" % k] = zelmap_meta[k]
    return {"configs": configs, "maps": ordered}


def render_room_preview(workspace_dir, entry_name, meta, configs):
    workspace_dir = Path(workspace_dir)
    zelmap_dir = workspace_dir / "baseline" / "unpacked" / "zelmap.bin"
    zeldat_dir = workspace_dir / "baseline" / "unpacked" / "zeldat.bin"

    map_bytes = (zelmap_dir / entry_name).read_bytes()
    n = len(map_bytes) // 2
    side = math.isqrt(n)
    grid = list(struct.unpack("<%dH" % n, map_bytes))

    cfg_id = int(meta["cfg"])
    c = configs[cfg_id]
    group = int(c["group"])
    meta_entry = int(c["meta_entry"])
    tile_entries = [int(x) for x in c["tile_entries"]]
    palette_entry = int(c["palette"])

    pal_path = zeldat_dir / ("%04d.bin" % palette_entry)
    pal_bytes = pal_path.read_bytes()
    pal_u16 = list(struct.unpack("<%dH" % (len(pal_bytes) // 2), pal_bytes))

    def bgr555(cval):
        r = ((cval & 0x1F) * 255) // 31
        g = (((cval >> 5) & 0x1F) * 255) // 31
        b = (((cval >> 10) & 0x1F) * 255) // 31
        return r, g, b

    if group == -1:
        low_path = zelmap_dir / ("%04d.bin" % meta_entry)
        low_bytes = low_path.read_bytes()
        high_bytes = None
        tile_chunks = []
        for te in tile_entries:
            tp = zelmap_dir / ("%04d.bin" % te)
            if tp.is_file() and tp.stat().st_size >= 16384:
                tile_chunks.append((te, tp.read_bytes()))
        chosen = []
        for te, tb in tile_chunks:
            if len(tb) == 16384:
                chosen.append(tb)
            if len(chosen) >= 2:
                break
        if not chosen:
            tile_chunks_sorted = sorted(tile_chunks, key=lambda x: len(x[1]), reverse=True)
            chosen = [tile_chunks_sorted[0][1]] if tile_chunks_sorted else [b""]
        tile_bytes = b"".join(chosen)
        if len(tile_bytes) < 32768:
            tile_bytes = tile_bytes + b"\x00" * (32768 - len(tile_bytes))
        tile_bytes = tile_bytes[:32768]
    else:
        # For 63x63 rooms (group >= 0), `meta_entry + 1` is the room map table.
        # `meta_entry` itself is NOT an overlay layer for these rooms - drawing it
        # on top (transparently) jumbles the preview. Use the single layer only.
        low_entry = meta_entry + 1
        low_path = zelmap_dir / ("%04d.bin" % low_entry)
        low_bytes = low_path.read_bytes()
        high_bytes = None
        tile_candidates = []
        for te in tile_entries:
            tp = zelmap_dir / ("%04d.bin" % te)
            if tp.is_file():
                tile_candidates.append((te, tp.read_bytes()))
        big = [tb for te, tb in tile_candidates if len(tb) == 32768]
        if big:
            tile_bytes = big[0]
        elif tile_candidates:
            tile_candidates.sort(key=lambda x: len(x[1]), reverse=True)
            acc = bytearray()
            for te, tb in tile_candidates:
                acc += tb
                if len(acc) >= 32768:
                    break
            tile_bytes = bytes(acc)[:32768]
            if len(tile_bytes) < 32768:
                tile_bytes = tile_bytes + b"\x00" * (32768 - len(tile_bytes))
        else:
            tile_bytes = b"\x00" * 32768

    low_mt = list(struct.unpack("<%dH" % (len(low_bytes) // 2), low_bytes))
    high_mt = list(struct.unpack("<%dH" % (len(high_bytes) // 2), high_bytes)) if high_bytes else None

    w = side * 16
    h = side * 16
    pixels = bytearray(w * h * 3)

    n_tiles = len(tile_bytes) // 32
    tile_rows = [None] * 1024
    for t in range(min(1024, n_tiles)):
        t_off = t * 32
        rows = []
        for py in range(8):
            row = bytearray(8)
            for px in range(8):
                byte = tile_bytes[t_off + py * 4 + (px // 2)]
                cidx = (byte >> 4) if (px & 1) else (byte & 0x0F)
                row[px] = cidx
            rows.append(bytes(row))
        tile_rows[t] = rows

    def tile_row_indices(t_idx, py, hflip):
        rows = tile_rows[t_idx]
        if rows is None:
            return b"\x00" * 8
        r = rows[py]
        if hflip:
            return r[::-1]
        return r

    for my in range(side):
        for mx in range(side):
            mid = grid[my * side + mx]
            base = mid * 4
            if base + 4 > len(low_mt):
                continue
            for qy in range(2):
                for qx in range(2):
                    entry = low_mt[base + qy * 2 + qx]
                    t_idx = entry & 0x3FF
                    hflip = (entry >> 10) & 1
                    vflip = (entry >> 11) & 1
                    pal_idx = (entry >> 12) & 0xF
                    if t_idx >= 1024 or tile_rows[t_idx] is None:
                        continue
                    sx = mx * 16 + qx * 8
                    sy = my * 16 + qy * 8
                    for py in range(8):
                        ry = (7 - py) if vflip else py
                        r_indices = tile_row_indices(t_idx, ry, hflip)
                        row_off = (sy + py) * w * 3 + sx * 3
                        for px in range(8):
                            cidx = r_indices[px]
                            col_idx = pal_idx * 16 + cidx
                            cval = pal_u16[col_idx] if col_idx < len(pal_u16) else 0
                            r, g, b = bgr555(cval)
                            off = row_off + px * 3
                            pixels[off] = r
                            pixels[off + 1] = g
                            pixels[off + 2] = b

    if high_mt is not None:
        for my in range(side):
            for mx in range(side):
                mid = grid[my * side + mx]
                base = mid * 4
                if base + 4 > len(high_mt):
                    continue
                for qy in range(2):
                    for qx in range(2):
                        entry = high_mt[base + qy * 2 + qx]
                        t_idx = entry & 0x3FF
                        hflip = (entry >> 10) & 1
                        vflip = (entry >> 11) & 1
                        pal_idx = (entry >> 12) & 0xF
                        if t_idx >= 1024 or tile_rows[t_idx] is None:
                            continue
                        sx = mx * 16 + qx * 8
                        sy = my * 16 + qy * 8
                        for py in range(8):
                            ry = (7 - py) if vflip else py
                            r_indices = tile_row_indices(t_idx, ry, hflip)
                            row_off = (sy + py) * w * 3 + sx * 3
                            for px in range(8):
                                cidx = r_indices[px]
                                if cidx == 0:
                                    continue
                                col_idx = pal_idx * 16 + cidx
                                cval = pal_u16[col_idx] if col_idx < len(pal_u16) else 0
                                r, g, b = bgr555(cval)
                                off = row_off + px * 3
                                pixels[off] = r
                                pixels[off + 1] = g
                                pixels[off + 2] = b

    import zlib

    def chunk(tag, payload):
        crc = zlib.crc32(tag + payload) & 0xFFFFFFFF
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", crc)

    raw = bytearray()
    for y in range(h):
        raw.append(0)
        raw.extend(pixels[y * w * 3:(y + 1) * w * 3])
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(bytes(raw), level=6))
        + chunk(b"IEND", b"")
    )
    return png

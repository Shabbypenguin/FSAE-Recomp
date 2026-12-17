#!/usr/bin/env python3
# [MODS] Stage B3 graphics helper: zero-dependency Nintendo DS NCGR/NCLR and raw 4bpp/8bpp
# tile/palette converter <-> PNG for KQ9E UI, font/subtask sheets, and zeldat sprites.
"""Convert Nintendo DS 2D graphics (NCGR/RGCN + NCLR/RLCN or raw tiles/palettes) <-> PNG."""

from __future__ import annotations

import argparse
import binascii
import struct
import zlib
from pathlib import Path


def _bgr555_to_rgba(c: int, index: int, transparent_zero: bool = True) -> tuple[int, int, int, int]:
    r = ((c & 0x1F) * 255) // 31
    g = (((c >> 5) & 0x1F) * 255) // 31
    b = (((c >> 10) & 0x1F) * 255) // 31
    a = 0 if (transparent_zero and index == 0) else 255
    return (r, g, b, a)


def _rgba_to_bgr555(r: int, g: int, b: int) -> int:
    return ((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3)


def parse_nclr(data: bytes) -> list[int]:
    if len(data) >= 40 and data[:4] == b"RLCN":
        pos = 16
        while pos + 8 <= len(data):
            sm, ss = struct.unpack_from("<4sI", data, pos)
            if sm == b"TTLP":
                fmt, _, pal_sz, start = struct.unpack_from("<IIII", data, pos + 8)
                pal_off = pos + 8 + start
                n_cols = min(pal_sz, len(data) - pal_off) // 2
                return list(struct.unpack_from(f"<{n_cols}H", data, pal_off))
            pos += ss
        raise ValueError("RLCN missing TTLP section")
    n_cols = len(data) // 2
    return list(struct.unpack_from(f"<{n_cols}H", data, 0))


def parse_ncgr(data: bytes) -> dict:
    if len(data) >= 48 and data[:4] == b"RGCN":
        pos = 16
        while pos + 8 <= len(data):
            sm, ss = struct.unpack_from("<4sI", data, pos)
            if sm == b"RAHC":
                tiles_h, tiles_w, fmt, mapping, flags, data_sz, data_off = struct.unpack_from("<HHIIIII", data, pos + 8)
                bpp = 4 if fmt == 3 else 8
                px_start = pos + 8 + data_off
                return {
                    "kind": "rgcn",
                    "rahc_pos": pos,
                    "tiles_w": tiles_w if tiles_w != 0xFFFF else 16,
                    "tiles_h": tiles_h if tiles_h != 0xFFFF else max(1, (data_sz * 8 // bpp) // (16 * 64)),
                    "bpp": bpp,
                    "linear": (mapping & 0xFF) == 1,
                    "pixels_raw": data[px_start : px_start + data_sz],
                    "px_offset": px_start,
                    "px_size": data_sz,
                    "full_bytes": data,
                }
            pos += ss
    raise ValueError("not an RGCN/NCGR file")


def _tiles_to_indices(raw: bytes, width: int, height: int, bpp: int, linear: bool) -> list[int]:
    total = width * height
    indices = [0] * total
    if linear:
        if bpp == 8:
            for i in range(min(total, len(raw))):
                indices[i] = raw[i]
        else:
            for i in range(min(total // 2, len(raw))):
                indices[i * 2] = raw[i] & 0x0F
                indices[i * 2 + 1] = raw[i] >> 4
        return indices

    tiles_x = width // 8
    tiles_y = height // 8
    tile_bytes = 64 if bpp == 8 else 32
    for ty in range(tiles_y):
        for tx in range(tiles_x):
            t_idx = ty * tiles_x + tx
            base = t_idx * tile_bytes
            if base + tile_bytes > len(raw):
                continue
            for py in range(8):
                y = ty * 8 + py
                if bpp == 8:
                    row_base = base + py * 8
                    for px in range(8):
                        indices[y * width + tx * 8 + px] = raw[row_base + px]
                else:
                    row_base = base + py * 4
                    for px in range(0, 8, 2):
                        byte = raw[row_base + (px // 2)]
                        indices[y * width + tx * 8 + px] = byte & 0x0F
                        indices[y * width + tx * 8 + px + 1] = byte >> 4
    return indices


def _indices_to_tiles(indices: list[int], width: int, height: int, bpp: int, linear: bool) -> bytes:
    if linear:
        if bpp == 8:
            return bytes(x & 0xFF for x in indices)
        out = bytearray(len(indices) // 2)
        for i in range(len(out)):
            out[i] = (indices[i * 2] & 0x0F) | ((indices[i * 2 + 1] & 0x0F) << 4)
        return bytes(out)

    tiles_x = width // 8
    tiles_y = height // 8
    tile_bytes = 64 if bpp == 8 else 32
    out = bytearray(tiles_x * tiles_y * tile_bytes)
    for ty in range(tiles_y):
        for tx in range(tiles_x):
            t_idx = ty * tiles_x + tx
            base = t_idx * tile_bytes
            for py in range(8):
                y = ty * 8 + py
                if bpp == 8:
                    row_base = base + py * 8
                    for px in range(8):
                        out[row_base + px] = indices[y * width + tx * 8 + px] & 0xFF
                else:
                    row_base = base + py * 4
                    for px in range(0, 8, 2):
                        lo = indices[y * width + tx * 8 + px] & 0x0F
                        hi = indices[y * width + tx * 8 + px + 1] & 0x0F
                        out[row_base + (px // 2)] = lo | (hi << 4)
    return bytes(out)


def _png_chunk(tag: bytes, payload: bytes) -> bytes:
    crc = binascii.crc32(tag + payload) & 0xFFFFFFFF
    return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", crc)


def write_indexed_png(path: Path, width: int, height: int, indices: list[int], pal555: list[int]) -> None:
    pal = list(pal555[:256])
    if not pal:
        pal = [((i * 31 // 255) * 0x0421) for i in range(256)]
    plte = bytearray()
    trns = bytearray([0])
    for idx, c in enumerate(pal):
        r, g, b, _ = _bgr555_to_rgba(c, idx, transparent_zero=True)
        plte.extend((r, g, b))
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 3, 0, 0, 0)
    raw = bytearray()
    for y in range(height):
        raw.append(0)
        raw.extend(indices[y * width : (y + 1) * width])
    idat = zlib.compress(bytes(raw), level=6)
    png = (
        b"\x89PNG\r\n\x1a\n"
        + _png_chunk(b"IHDR", ihdr)
        + _png_chunk(b"PLTE", bytes(plte))
        + _png_chunk(b"tRNS", bytes(trns))
        + _png_chunk(b"IDAT", idat)
        + _png_chunk(b"IEND", b"")
    )
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(png)


def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def read_png_pixels(path: Path) -> tuple[int, int, int, bytes, bytes | None]:
    """Returns (width, height, color_type, raw_pixels, plte_or_none) for 8-bit PNGs."""
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG file")
    pos = 8
    ihdr = None
    plte = None
    idat_parts = []
    while pos + 8 <= len(data):
        ln, tag = struct.unpack_from(">I4s", data, pos)
        payload = data[pos + 8 : pos + 8 + ln]
        pos += 12 + ln
        if tag == b"IHDR":
            ihdr = struct.unpack(">IIBBBBB", payload)
        elif tag == b"PLTE":
            plte = payload
        elif tag == b"IDAT":
            idat_parts.append(payload)
        elif tag == b"IEND":
            break
    if ihdr is None:
        raise ValueError("PNG missing IHDR")
    w, h, bit_depth, color_type, comp, filt, interlace = ihdr
    if bit_depth != 8 or interlace != 0:
        raise ValueError(f"unsupported PNG format (depth={bit_depth}, interlace={interlace}); use 8-bit non-interlaced")
    bpp = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}.get(color_type)
    if bpp is None:
        raise ValueError(f"unsupported PNG color_type {color_type}")
    decomp = zlib.decompress(b"".join(idat_parts))
    stride = w * bpp
    recon = bytearray(h * stride)
    src = 0
    for y in range(h):
        ftype = decomp[src]
        src += 1
        row_out = y * stride
        prev_out = (y - 1) * stride
        for i in range(stride):
            x = decomp[src + i]
            a = recon[row_out + i - bpp] if i >= bpp else 0
            b = recon[prev_out + i] if y > 0 else 0
            c = recon[prev_out + i - bpp] if (y > 0 and i >= bpp) else 0
            if ftype == 0:
                val = x
            elif ftype == 1:
                val = (x + a) & 0xFF
            elif ftype == 2:
                val = (x + b) & 0xFF
            elif ftype == 3:
                val = (x + ((a + b) >> 1)) & 0xFF
            elif ftype == 4:
                val = (x + _paeth(a, b, c)) & 0xFF
            else:
                raise ValueError(f"unknown PNG filter {ftype}")
            recon[row_out + i] = val
        src += stride
    return w, h, color_type, bytes(recon), plte


def png_to_indices(path: Path, width: int, height: int, pal555: list[int], bpp: int) -> list[int]:
    pw, ph, ctype, px, plte = read_png_pixels(path)
    if (pw, ph) != (width, height):
        raise ValueError(f"PNG dimensions {pw}x{ph} do not match expected {width}x{height}")
    max_colors = 16 if bpp == 4 else 256
    usable = pal555[:max_colors]
    if ctype == 3 and plte is not None:
        # Preserve direct palette indices if already indexed and within range.
        return [min(max_colors - 1, v) for v in px]

    stride = 3 if ctype == 2 else (4 if ctype == 6 else (1 if ctype == 0 else 2))
    rgba_pal = [_bgr555_to_rgba(c, idx, transparent_zero=False)[:3] for idx, c in enumerate(usable)]
    cache: dict[tuple[int, int, int, int], int] = {}
    indices = [0] * (width * height)
    for i in range(width * height):
        off = i * stride
        if stride == 4:
            r, g, b, a = px[off : off + 4]
            if a < 128:
                indices[i] = 0
                continue
        elif stride == 3:
            r, g, b = px[off : off + 3]
        elif stride == 1:
            r = g = b = px[off]
        else:
            r = g = b = px[off]
            if px[off + 1] < 128:
                indices[i] = 0
                continue
        key = (r, g, b, 255)
        hit = cache.get(key)
        if hit is None:
            best_idx = 0
            best_dist = 1 << 30
            for idx, (pr, pg, pb) in enumerate(rgba_pal):
                if idx == 0 and stride == 4:
                    continue
                d = (r - pr) ** 2 + (g - pg) ** 2 + (b - pb) ** 2
                if d < best_dist:
                    best_dist = d
                    best_idx = idx
            hit = best_idx
            cache[key] = hit
        indices[i] = hit
    return indices


def export_archive_pngs(in_dir: Path, out_dir: Path, on_export=None) -> list[dict]:
    """Export every RGCN/NCGR under ``in_dir`` to indexed PNGs under ``out_dir``.

    Returns a list of metadata dicts (one per exported image) so callers such as
    modkit can record slot/palette/dimension information without re-parsing.
    Palette selection mirrors the historical batch-export behaviour: same-stem
    NCLR first, then a sibling/first palette, then a synthetic grayscale ramp.
    """
    in_dir = Path(in_dir)
    out_dir = Path(out_dir)
    pals = sorted([p for p in in_dir.rglob("*") if p.is_file() and p.read_bytes()[:4] == b"RLCN"])
    ncgrs = sorted([p for p in in_dir.rglob("*") if p.is_file() and p.read_bytes()[:4] == b"RGCN"])
    exported_meta: list[dict] = []
    for gfx_p in ncgrs:
        info = parse_ncgr(gfx_p.read_bytes())
        # Pick same-stem palette first, else nearest preceding RLCN with matching bpp, else first RLCN.
        pal_p = None
        for cand in pals:
            if cand.stem == gfx_p.stem and cand.parent == gfx_p.parent:
                pal_p = cand
                break
        if pal_p is None:
            for cand in pals:
                if cand.parent == gfx_p.parent:
                    pal_p = cand
                    if cand.name < gfx_p.name:
                        continue
                    break
        if pal_p is None and pals:
            pal_p = pals[0]
        if pal_p is not None:
            pal555 = parse_nclr(pal_p.read_bytes())
        else:
            pal555 = [((i * 31 // 255) * 0x0421) for i in range(256)]
        w, h, bpp, linear, raw_px = (
            info["tiles_w"] * 8,
            info["tiles_h"] * 8,
            info["bpp"],
            info["linear"],
            info["pixels_raw"],
        )
        rel = gfx_p.relative_to(in_dir)
        out_png = out_dir / rel.with_suffix(".png")
        write_indexed_png(out_png, w, h, _tiles_to_indices(raw_px, w, h, bpp, linear), pal555)
        meta = {
            "src_rel": rel.as_posix(),
            "png_rel": rel.with_suffix(".png").as_posix(),
            "width": w,
            "height": h,
            "bpp": bpp,
            "palette_rel": (pal_p.relative_to(in_dir).as_posix() if pal_p is not None else None),
            "synthetic_palette": pal_p is None,
        }
        if on_export is not None:
            on_export(meta, gfx_p, pal_p)
        exported_meta.append(meta)
    return exported_meta


def import_ncgr_from_png(in_png: Path, template_gfx: bytes, pal555: list[int],
                        expected_width: int | None = None,
                        expected_height: int | None = None) -> bytes:
    """Import an indexed/RGB PNG into an existing NCGR template's pixel data.

    Reuses the same snapping/dimension rules as ``from-png``/``batch-import``:
    indexed PNGs keep their palette indices, RGB/RGBA colours snap to the
    nearest original-palette colour, and alpha < 128 becomes index 0.
    """
    info = parse_ncgr(template_gfx)
    width = info["tiles_w"] * 8
    height = info["tiles_h"] * 8
    if expected_width is not None and width != expected_width:
        raise ValueError(
            f"NCGR width {width} does not match expected {expected_width}"
        )
    if expected_height is not None and height != expected_height:
        raise ValueError(
            f"NCGR height {height} does not match expected {expected_height}"
        )
    indices = png_to_indices(Path(in_png), width, height, pal555, info["bpp"])
    tile_bytes = _indices_to_tiles(indices, width, height, info["bpp"], info["linear"])
    if len(tile_bytes) != info["px_size"]:
        raise ValueError(
            f"encoded tile size {len(tile_bytes)} != RGCN RAHC size {info['px_size']}"
        )
    out = bytearray(template_gfx)
    out[info["px_offset"] : info["px_offset"] + info["px_size"]] = tile_bytes
    return bytes(out)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Convert DS 2D graphics (NCGR/NCLR or raw tiles) <-> PNG.")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_to = sub.add_parser("to-png", help="Export NCGR (or raw tiles) + optional NCLR palette -> PNG.")
    p_to.add_argument("gfx", type=Path)
    p_to.add_argument("out_png", type=Path)
    p_to.add_argument("--pal", type=Path, default=None, help="NCLR/RLCN or raw BGR555 palette file.")
    p_to.add_argument("--bpp", type=int, choices=(4, 8), default=8, help="Used for raw tile files.")
    p_to.add_argument("--width", type=int, default=256, help="Width in pixels for raw tile files.")
    p_to.add_argument("--linear", action="store_true", help="Treat raw tile data as linear instead of 8x8 tiled.")

    p_from = sub.add_parser("from-png", help="Import PNG back into existing NCGR (or raw tiles) using its palette.")
    p_from.add_argument("in_png", type=Path)
    p_from.add_argument("template_gfx", type=Path, help="Original NCGR (or raw tile file for size/format).")
    p_from.add_argument("out_gfx", type=Path)
    p_from.add_argument("--pal", type=Path, default=None, help="NCLR/RLCN or raw BGR555 palette file.")
    p_from.add_argument("--bpp", type=int, choices=(4, 8), default=8)
    p_from.add_argument("--width", type=int, default=256)
    p_from.add_argument("--linear", action="store_true")

    # [MODS] Batch export/import helpers for unpacked NARC/subtask graphic directories.
    p_be = sub.add_parser("batch-export", help="Export all NCGR/RGCN files in an unpacked folder using matching NCLR palettes.")
    p_be.add_argument("in_dir", type=Path)
    p_be.add_argument("out_png_dir", type=Path)

    p_bi = sub.add_parser("batch-import", help="Re-import edited PNGs from out_png_dir back over in_dir NCGR files.")
    p_bi.add_argument("png_dir", type=Path)
    p_bi.add_argument("orig_dir", type=Path)
    p_bi.add_argument("out_dir", type=Path)

    args = ap.parse_args(argv)
    if args.cmd == "batch-export":
        metas = export_archive_pngs(args.in_dir, args.out_png_dir)
        print(f"Batch exported {len(metas)} NCGR image(s) -> {args.out_png_dir}")
        return 0

    if args.cmd == "batch-import":
        pals = sorted([p for p in args.orig_dir.rglob("*") if p.is_file() and p.read_bytes()[:4] == b"RLCN"])
        imported = 0
        for png_p in sorted(args.png_dir.rglob("*.png")):
            rel = png_p.relative_to(args.png_dir)
            orig_gfx = None
            for ext in (".ncgr", ".NCGR", ".bin"):
                cand = args.orig_dir / rel.with_suffix(ext)
                if cand.is_file():
                    orig_gfx = cand
                    break
            if orig_gfx is None:
                continue
            tpl = orig_gfx.read_bytes()
            if tpl[:4] != b"RGCN":
                continue
            pal_p = None
            for cand in pals:
                if cand.parent == orig_gfx.parent:
                    pal_p = cand
                    break
            if pal_p is None and pals:
                pal_p = pals[0]
            pal555 = parse_nclr(pal_p.read_bytes()) if pal_p else [((i * 31 // 255) * 0x0421) for i in range(256)]
            info = parse_ncgr(tpl)
            w, h, bpp, linear = info["tiles_w"] * 8, info["tiles_h"] * 8, info["bpp"], info["linear"]
            tile_bytes = _indices_to_tiles(png_to_indices(png_p, w, h, pal555, bpp), w, h, bpp, linear)
            out_b = bytearray(tpl)
            out_b[info["px_offset"] : info["px_offset"] + info["px_size"]] = tile_bytes
            dst = args.out_dir / orig_gfx.relative_to(args.orig_dir)
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(bytes(out_b))
            imported += 1
        print(f"Batch imported {imported} PNG image(s) -> {args.out_dir}")
        return 0

    pal555 = parse_nclr(args.pal.read_bytes()) if args.pal else [((i * 31 // 255) * 0x0421) for i in range(256)]

    if args.cmd == "to-png":
        raw_gfx = args.gfx.read_bytes()
        if raw_gfx[:4] == b"RGCN":
            info = parse_ncgr(raw_gfx)
            w, h, bpp, linear, raw_px = (
                info["tiles_w"] * 8,
                info["tiles_h"] * 8,
                info["bpp"],
                info["linear"],
                info["pixels_raw"],
            )
        else:
            raw_px = raw_gfx
            bpp = args.bpp
            w = args.width
            px_cnt = len(raw_px) * (2 if bpp == 4 else 1)
            h = max(8, (px_cnt + w - 1) // w)
            linear = args.linear
        indices = _tiles_to_indices(raw_px, w, h, bpp, linear)
        write_indexed_png(args.out_png, w, h, indices, pal555)
        print(f"Exported {w}x{h} ({bpp}bpp) -> {args.out_png}")
        return 0

    if args.cmd == "from-png":
        tpl = args.template_gfx.read_bytes()
        if tpl[:4] == b"RGCN":
            info = parse_ncgr(tpl)
            w, h, bpp, linear = info["tiles_w"] * 8, info["tiles_h"] * 8, info["bpp"], info["linear"]
            indices = png_to_indices(args.in_png, w, h, pal555, bpp)
            tile_bytes = _indices_to_tiles(indices, w, h, bpp, linear)
            if len(tile_bytes) != info["px_size"]:
                raise ValueError(f"encoded tile size {len(tile_bytes)} != RGCN RAHC size {info['px_size']}")
            out = bytearray(tpl)
            out[info["px_offset"] : info["px_offset"] + info["px_size"]] = tile_bytes
        else:
            bpp = args.bpp
            w = args.width
            px_cnt = len(tpl) * (2 if bpp == 4 else 1)
            h = max(8, (px_cnt + w - 1) // w)
            indices = png_to_indices(args.in_png, w, h, pal555, bpp)
            out = bytearray(_indices_to_tiles(indices, w, h, bpp, args.linear)[: len(tpl)])
        args.out_gfx.parent.mkdir(parents=True, exist_ok=True)
        args.out_gfx.write_bytes(bytes(out))
        print(f"Imported {w}x{h} ({bpp}bpp) -> {args.out_gfx}")
        return 0

    return 2


if __name__ == "__main__":
    raise SystemExit(main())

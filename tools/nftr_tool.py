#!/usr/bin/env python3
# [MODS] Stage B font tool: unpack/repack Nintendo DS NFTR/RTFN fonts (font_ltn.nftr)
# <-> editable PNG glyph sheet + _metrics.json (glyph widths & Unicode mapping).
"""Unpack, repack, and verify Nintendo DS NFTR fonts <-> PNG sprite sheet + JSON."""

from __future__ import annotations

import argparse
import json
import struct
import sys
import tempfile
from pathlib import Path

from ntr_gfx_tool import read_png_pixels, write_indexed_png


def parse_nftr(data: bytes) -> dict:
    if len(data) < 16 or data[:4] != b"RTFN":
        raise ValueError("not an NFTR/RTFN file")
    bom, ver, total_sz, hdr_sz, n_chunks = struct.unpack_from("<HHIHH", data, 4)

    fnif = None
    plgc = None
    hdwc = None
    pamcs: list[bytes] = []

    pos = hdr_sz
    while pos + 8 <= len(data):
        tag, sz = struct.unpack_from("<4sI", data, pos)
        body = data[pos + 8 : pos + sz]
        if tag == b"FNIF":
            fnif = body
        elif tag == b"PLGC":
            plgc = body
        elif tag == b"HDWC":
            hdwc = body
        elif tag == b"PAMC":
            pamcs.append(body)
        pos += sz

    if plgc is None or hdwc is None or fnif is None:
        raise ValueError("NFTR missing required sections")

    cell_w, cell_h, cell_sz, baseline, max_w, bpp, rot = struct.unpack_from("<BBHBBBB", plgc, 0)
    glyph_data = plgc[8:]
    # HDWC: u16 first_glyph, u16 last_glyph, u32 unk, then (last - first + 1) * 3 signed/unsigned bytes
    first_g, last_g = struct.unpack_from("<HH", hdwc, 0)
    n_glyphs = last_g - first_g + 1
    widths = [list(struct.unpack_from("<bBB", hdwc, 8 + i * 3)) for i in range(n_glyphs)]

    return {
        "bom": bom,
        "ver": ver,
        "fnif": fnif,
        "cell_w": cell_w,
        "cell_h": cell_h,
        "cell_sz": cell_sz,
        "baseline": baseline,
        "max_w": max_w,
        "bpp": bpp,
        "rot": rot,
        "plgc_tail_len": len(glyph_data) - n_glyphs * cell_sz,
        "plgc_tail": glyph_data[n_glyphs * cell_sz :],
        "glyph_data": glyph_data[: n_glyphs * cell_sz],
        "first_g": first_g,
        "last_g": last_g,
        "hdwc_hdr_u32": struct.unpack_from("<I", hdwc, 4)[0],
        "hdwc_tail": hdwc[8 + n_glyphs * 3 :],
        "widths": widths,
        "pamcs": pamcs,
    }


def decode_glyph_pixels(cell_bytes: bytes, w: int, h: int, bpp: int) -> list[int]:
    bits_needed = w * h * bpp
    out = [0] * (w * h)
    mask = (1 << bpp) - 1
    for px in range(w * h):
        bit_pos = px * bpp
        if bit_pos // 8 >= len(cell_bytes):
            break
        val = 0
        for b in range(bpp):
            bp = bit_pos + b
            byte_idx = bp >> 3
            bit_idx = 7 - (bp & 7)
            bit = (cell_bytes[byte_idx] >> bit_idx) & 1
            val = (val << 1) | bit
        out[px] = val & mask
    return out


def encode_glyph_pixels(pixels: list[int], w: int, h: int, bpp: int, cell_sz: int) -> bytes:
    buf = bytearray(cell_sz)
    for px in range(w * h):
        val = pixels[px]
        bit_pos = px * bpp
        for b in range(bpp):
            bp = bit_pos + b
            bit = (val >> (bpp - 1 - b)) & 1
            if bit:
                buf[bp >> 3] |= 1 << (7 - (bp & 7))
    return bytes(buf)


def unpack_nftr(src: Path, out_dir: Path) -> None:
    info = parse_nftr(src.read_bytes())
    n = len(info["widths"])
    w, h, bpp, cell_sz = info["cell_w"], info["cell_h"], info["bpp"], info["cell_sz"]
    cols = 16
    rows = (n + cols - 1) // cols
    sheet_w, sheet_h = cols * w, rows * h
    sheet = [0] * (sheet_w * sheet_h)

    for gid in range(n):
        gx = (gid % cols) * w
        gy = (gid // cols) * h
        cell = info["glyph_data"][gid * cell_sz : (gid + 1) * cell_sz]
        px = decode_glyph_pixels(cell, w, h, bpp)
        for y in range(h):
            for x in range(w):
                sheet[(gy + y) * sheet_w + (gx + x)] = px[y * w + x]

    # Build a crisp grayscale/alpha palette for 1bpp/2bpp editing.
    levels = 1 << bpp
    pal555 = []
    for i in range(levels):
        v = (i * 31) // max(1, levels - 1)
        pal555.append(v | (v << 5) | (v << 10))

    out_dir.mkdir(parents=True, exist_ok=True)
    write_indexed_png(out_dir / "font_sheet.png", sheet_w, sheet_h, sheet, pal555)

    meta = {
        "cell_w": w,
        "cell_h": h,
        "cell_sz": cell_sz,
        "baseline": info["baseline"],
        "max_w": info["max_w"],
        "bpp": bpp,
        "rot": info["rot"],
        "cols": cols,
        "first_glyph": info["first_g"],
        "last_glyph": info["last_g"],
        "hdwc_hdr_u32": info["hdwc_hdr_u32"],
        "fnif_hex": info["fnif"].hex(),
        "plgc_tail_hex": info["plgc_tail"].hex(),
        "hdwc_tail_hex": info["hdwc_tail"].hex(),
        "pamcs_hex": [p.hex() for p in info["pamcs"]],
        "widths": [{"left": wi[0], "width": wi[1], "advance": wi[2]} for wi in info["widths"]],
    }
    (out_dir / "_metrics.json").write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")


def repack_nftr(in_dir: Path) -> bytes:
    meta = json.loads((in_dir / "_metrics.json").read_text(encoding="utf-8"))
    w, h, bpp, cell_sz = int(meta["cell_w"]), int(meta["cell_h"]), int(meta["bpp"]), int(meta["cell_sz"])
    cols = int(meta["cols"])
    widths = meta["widths"]
    n = len(widths)

    pw, ph, ctype, px_bytes, _ = read_png_pixels(in_dir / "font_sheet.png")
    stride = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ctype]
    levels = (1 << bpp) - 1

    def sample_val(x: int, y: int) -> int:
        if x >= pw or y >= ph:
            return 0
        off = (y * pw + x) * stride
        if ctype == 3:
            return min(levels, px_bytes[off])
        if stride == 4:
            if px_bytes[off + 3] < 128:
                return 0
            lum = (px_bytes[off] + px_bytes[off + 1] + px_bytes[off + 2]) // 3
        elif stride == 3:
            lum = (px_bytes[off] + px_bytes[off + 1] + px_bytes[off + 2]) // 3
        else:
            lum = px_bytes[off]
        return (lum * levels + 127) // 255

    glyph_buf = bytearray()
    for gid in range(n):
        gx = (gid % cols) * w
        gy = (gid // cols) * h
        cell_px = [sample_val(gx + x, gy + y) for y in range(h) for x in range(w)]
        glyph_buf.extend(encode_glyph_pixels(cell_px, w, h, bpp, cell_sz))

    fnif_body = bytes.fromhex(meta["fnif_hex"])
    plgc_body = (
        struct.pack(
            "<BBHBBBB",
            w,
            h,
            cell_sz,
            int(meta["baseline"]),
            int(meta["max_w"]),
            bpp,
            int(meta["rot"]),
        )
        + bytes(glyph_buf)
        + bytes.fromhex(meta.get("plgc_tail_hex", ""))
    )

    hdwc_body = bytearray(
        struct.pack("<HHI", int(meta["first_glyph"]), int(meta["last_glyph"]), int(meta["hdwc_hdr_u32"]))
    )
    for wi in widths:
        hdwc_body.extend(struct.pack("<bBB", int(wi["left"]), int(wi["width"]), int(wi["advance"])))
    hdwc_body.extend(bytes.fromhex(meta.get("hdwc_tail_hex", "")))

    sections = [
        struct.pack("<4sI", b"FNIF", 8 + len(fnif_body)) + fnif_body,
        struct.pack("<4sI", b"PLGC", 8 + len(plgc_body)) + plgc_body,
        struct.pack("<4sI", b"HDWC", 8 + len(hdwc_body)) + bytes(hdwc_body),
    ]
    for ph in meta["pamcs_hex"]:
        pb = bytes.fromhex(ph)
        sections.append(struct.pack("<4sI", b"PAMC", 8 + len(pb)) + pb)

    total = 16 + sum(len(s) for s in sections)
    hdr = struct.pack("<4sHHIHH", b"RTFN", 0xFEFF, 0x0102, total, 16, len(sections))
    return hdr + b"".join(sections)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Unpack/repack Nintendo DS NFTR fonts <-> PNG sprite sheet.")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p_un = sub.add_parser("unpack")
    p_un.add_argument("input", type=Path)
    p_un.add_argument("output_dir", type=Path)

    p_re = sub.add_parser("repack")
    p_re.add_argument("input_dir", type=Path)
    p_re.add_argument("output", type=Path)

    p_chk = sub.add_parser("verify")
    p_chk.add_argument("input", type=Path)

    args = ap.parse_args(argv)
    if args.cmd == "unpack":
        unpack_nftr(args.input, args.output_dir)
        print(f"Unpacked NFTR -> {args.output_dir}")
        return 0
    if args.cmd == "repack":
        out = repack_nftr(args.input_dir)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_bytes(out)
        print(f"Repacked NFTR ({len(out)} bytes) -> {args.output}")
        return 0
    if args.cmd == "verify":
        raw = args.input.read_bytes()
        with tempfile.TemporaryDirectory() as td:
            tdp = Path(td)
            unpack_nftr(args.input, tdp / "u")
            reb = repack_nftr(tdp / "u")
        if reb == raw:
            print(f"OK: NFTR round-trip byte-for-byte identical ({len(raw)} bytes)")
            return 0
        print(f"MISMATCH: len {len(raw)} vs {len(reb)}", file=sys.stderr)
        return 1
    return 2


if __name__ == "__main__":
    raise SystemExit(main())

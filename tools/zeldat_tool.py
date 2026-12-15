#!/usr/bin/env python3
# [MODS] Stage B3 tool: unpack/repack KQ9E zeldat/zelmap chunk archives
# (zeldat.bin, zeldat_us_*.bin, zelmap.bin) with automatic LZ11 entry decompression.
"""Unpack, repack, and verify zeldat.bin, zeldat_us_*.bin, and zelmap.bin archives."""

from __future__ import annotations

import argparse
import json
import struct
import sys
import tempfile
from pathlib import Path

from archive_tool import EXT_BY_MAGIC, compress_lz11, decompress_lz11


def unpack_zeldat(data: bytes, out_dir: Path) -> dict:
    if len(data) < 8:
        raise ValueError("archive too small")
    first_off = struct.unpack_from("<I", data, 0)[0]
    if first_off < 8 or first_off % 8 != 0 or first_off > len(data):
        raise ValueError(f"invalid entry table offset 0x{first_off:x}")
    count = first_off // 8

    out_dir.mkdir(parents=True, exist_ok=True)
    entries_meta: list[dict] = []
    for i in range(count):
        off, size_flag = struct.unpack_from("<2I", data, i * 8)
        sz = size_flag & 0x7FFFFFFF
        is_comp = (size_flag & 0x80000000) != 0
        raw_chunk = data[off : off + sz]
        payload = decompress_lz11(raw_chunk) if is_comp and sz > 0 else raw_chunk
        ext = EXT_BY_MAGIC.get(payload[:4], ".bin")
        fname = f"{i:04d}{ext}"
        (out_dir / fname).write_bytes(payload)
        entries_meta.append({"file": fname, "compressed": is_comp})

    meta = {"format": "zeldat", "align": 4, "entries": entries_meta}
    (out_dir / "_manifest.json").write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")
    return meta


def repack_zeldat(in_dir: Path) -> bytes:
    meta = json.loads((in_dir / "_manifest.json").read_text(encoding="utf-8"))
    if meta.get("format") != "zeldat":
        raise ValueError("manifest format is not 'zeldat'")
    align = int(meta.get("align", 4))
    entries_meta = meta["entries"]
    count = len(entries_meta)
    table_sz = count * 8
    table = bytearray(table_sz)
    body = bytearray()

    for i, item in enumerate(entries_meta):
        payload = (in_dir / item["file"]).read_bytes()
        is_comp = bool(item.get("compressed", False))
        chunk = compress_lz11(payload) if is_comp and payload else payload
        while (table_sz + len(body)) % align != 0:
            body.append(0)
        off = table_sz + len(body)
        body.extend(chunk)
        sz_flag = len(chunk) | (0x80000000 if is_comp else 0)
        struct.pack_into("<2I", table, i * 8, off, sz_flag)

    while (table_sz + len(body)) % align != 0:
        body.append(0)
    return bytes(table + body)


def verify_zeldat(src: Path) -> int:
    orig = src.read_bytes()
    first_off = struct.unpack_from("<I", orig, 0)[0]
    count = first_off // 8
    with tempfile.TemporaryDirectory() as td:
        td_p = Path(td)
        meta = unpack_zeldat(orig, td_p / "u")
        rebuilt = repack_zeldat(td_p / "u")

    first_off_2 = struct.unpack_from("<I", rebuilt, 0)[0]
    if first_off_2 != first_off:
        print(f"MISMATCH: entry count {count} vs {first_off_2 // 8}", file=sys.stderr)
        return 1

    for i in range(count):
        o0, sf0 = struct.unpack_from("<2I", orig, i * 8)
        o1, sf1 = struct.unpack_from("<2I", rebuilt, i * 8)
        c0 = (sf0 & 0x80000000) != 0
        c1 = (sf1 & 0x80000000) != 0
        if c0 != c1:
            print(f"MISMATCH compression flag at entry {i}", file=sys.stderr)
            return 1
        raw0 = orig[o0 : o0 + (sf0 & 0x7FFFFFFF)]
        raw1 = rebuilt[o1 : o1 + (sf1 & 0x7FFFFFFF)]
        dec0 = decompress_lz11(raw0) if c0 else raw0
        dec1 = decompress_lz11(raw1) if c1 else raw1
        if dec0 != dec1:
            print(f"MISMATCH decoded payload at entry {i}", file=sys.stderr)
            return 1

    comp_n = sum(1 for e in meta["entries"] if e["compressed"])
    print(
        f"OK (zeldat, {count} entries, {comp_n} LZ11): all payloads identical, "
        f"repacked {len(rebuilt)} B (orig {len(orig)} B)"
    )
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Unpack/repack KQ9E zeldat.bin / zeldat_us_*.bin / zelmap.bin archives.")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_un = sub.add_parser("unpack", help="Unpack archive entries and decompress LZ11 payloads.")
    p_un.add_argument("input", type=Path)
    p_un.add_argument("output", type=Path)

    p_re = sub.add_parser("repack", help="Repack unpacked directory + _manifest.json into archive.")
    p_re.add_argument("input", type=Path)
    p_re.add_argument("output", type=Path)

    p_chk = sub.add_parser("verify", help="Verify lossless unpack -> repack round-trip.")
    p_chk.add_argument("input", type=Path)

    args = ap.parse_args(argv)
    if args.cmd == "unpack":
        meta = unpack_zeldat(args.input.read_bytes(), args.output)
        print(f"Unpacked {len(meta['entries'])} entries -> {args.output}")
        return 0
    if args.cmd == "repack":
        out = repack_zeldat(args.input)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_bytes(out)
        print(f"Repacked {args.input} ({len(out)} bytes) -> {args.output}")
        return 0
    if args.cmd == "verify":
        return verify_zeldat(args.input)
    return 2


if __name__ == "__main__":
    raise SystemExit(main())

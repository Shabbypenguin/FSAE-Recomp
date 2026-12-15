#!/usr/bin/env python3
# [MODS] Stage B2 tool: unpack/repack KQ9E NARC/BLZ/LZ11 archives
# (m2dres_narc.blz, manpages_narc_us.blz, subtask.cmp, subtask_us_*.cmp).
"""Unpack, repack, and verify NARC, BLZ, LZ11, and offset-table archives."""

from __future__ import annotations

import argparse
import json
import struct
import sys
from collections import defaultdict
from pathlib import Path

EXT_BY_MAGIC = {
    b"RGCN": ".ncgr",
    b"RLCN": ".nclr",
    b"RCSN": ".nscr",
    b"RNCE": ".ncer",
    b"RNAN": ".nanr",
    b"RTFN": ".nftr",
    b"NTLI": ".ntli",
    b"NTMC": ".ntmc",
    b"NTPG": ".ntpg",
}


def decompress_blz(data: bytes) -> bytes:
    if len(data) < 8:
        raise ValueError("BLZ input too small")
    enc_info, extra = struct.unpack_from("<II", data, len(data) - 8)
    footer_len = enc_info >> 24
    enc_len = enc_info & 0xFFFFFF
    if enc_len > len(data) or footer_len > enc_len:
        raise ValueError("BLZ invalid footer")
    out = bytearray(len(data) + extra)
    out[: len(data)] = data
    src = len(data) - footer_len
    dst = len(out)
    end = len(data) - enc_len
    while src > end:
        src -= 1
        flags = out[src]
        for _ in range(8):
            if src <= end:
                break
            if flags & 0x80:
                if src < end + 2:
                    raise ValueError("BLZ truncated backreference")
                src -= 2
                v = struct.unpack_from("<H", out, src)[0]
                disp = (v & 0x0FFF) + 3
                ln = (v >> 12) + 3
                for _ in range(ln):
                    dst -= 1
                    out[dst] = out[dst + disp]
            else:
                src -= 1
                dst -= 1
                out[dst] = out[src]
            flags = (flags << 1) & 0xFF
    return bytes(out)


def compress_blz(raw: bytes) -> bytes:
    """Compresses raw bytes using Nintendo backwards-LZ (MI_UncompressBackward)."""
    if not raw:
        return b"\x00" * 8
    rev = raw[::-1]
    n = len(rev)
    tokens: list[tuple[bool, int, int]] = []  # (is_match, val_or_disp, len_or_0)
    buckets: dict[bytes, list[int]] = defaultdict(list)

    pos = 0
    while pos < n:
        best_len = 0
        best_disp = 0
        if pos + 3 <= n:
            key = rev[pos : pos + 3]
            cands = buckets.get(key)
            if cands:
                min_off = max(0, pos - 4098)
                for prev in reversed(cands):
                    if prev < min_off:
                        break
                    disp = pos - prev
                    if disp < 3:
                        continue
                    max_l = min(18, n - pos)
                    ln = 3
                    while ln < max_l and rev[prev + ln] == rev[pos + ln]:
                        ln += 1
                    if ln > best_len:
                        best_len = ln
                        best_disp = disp
                        if best_len == 18:
                            break
        if best_len >= 3:
            tokens.append((True, best_disp, best_len))
            for k in range(best_len):
                if pos + k + 3 <= n:
                    b = buckets[rev[pos + k : pos + k + 3]]
                    b.append(pos + k)
                    if len(b) > 16:
                        del b[0]
            pos += best_len
        else:
            tokens.append((False, rev[pos], 0))
            if pos + 3 <= n:
                b = buckets[rev[pos : pos + 3]]
                b.append(pos)
                if len(b) > 16:
                    del b[0]
            pos += 1

    # Emit compressed bytes in reverse stream order and trim any non-saving prefix so
    # decompressor src never crosses dst in-place.
    stream_rev = bytearray()
    token_records: list[tuple[int, int, int]] = []  # (stream_byte_pos_after, raw_consumed_total)
    raw_consumed = 0
    ti = 0
    while ti < len(tokens):
        flag_pos = len(stream_rev)
        stream_rev.append(0)
        flags = 0
        for bit in range(8):
            if ti >= len(tokens):
                break
            is_m, a, b = tokens[ti]
            ti += 1
            if is_m:
                flags |= 0x80 >> bit
                val = ((b - 3) << 12) | ((a - 3) & 0x0FFF)
                # Write high byte first in stream_rev so forward-in-file [src-2:src] reads LE u16.
                stream_rev.append((val >> 8) & 0xFF)
                stream_rev.append(val & 0xFF)
                raw_consumed += b
            else:
                stream_rev.append(a)
                raw_consumed += 1
        stream_rev[flag_pos] = flags
        token_records.append((len(stream_rev), raw_consumed))

    # Find largest saved margin (raw_consumed - comp_bytes) to determine optimal compressed suffix.
    best_idx = -1
    best_save = 0
    for idx, (comp_len, raw_len) in enumerate(token_records):
        save = raw_len - comp_len
        if save >= best_save:
            best_save = save
            best_idx = idx

    if best_idx < 0 or best_save <= 8:
        # Store uncompressed with no-op BLZ header if data doesn't shrink.
        out = bytearray(raw)
        while len(out) % 4 != 0:
            out.append(0xFF)
        pad = len(out) - len(raw)
        footer_len = 8 + pad
        out.extend(struct.pack("<II", footer_len << 24 | footer_len, 0))
        return bytes(out)

    comp_len, comp_raw_len = token_records[best_idx]
    prefix_len = len(raw) - comp_raw_len
    comp_fwd = bytes(stream_rev[:comp_len][::-1])
    out = bytearray(raw[:prefix_len])
    out.extend(comp_fwd)
    pad = (4 - ((len(out) + 8) % 4)) % 4
    out.extend(b"\xFF" * pad)
    footer_len = 8 + pad
    enc_len = comp_len + footer_len
    extra = len(raw) - (len(out) + 8)
    out.extend(struct.pack("<II", (footer_len << 24) | enc_len, extra))
    res = bytes(out)
    if decompress_blz(res) != raw:
        raise AssertionError("BLZ self-check round-trip failed")
    return res


def decompress_lz11(data: bytes) -> bytes:
    if not data or data[0] != 0x11:
        raise ValueError("not an LZ11 stream (expected byte 0 == 0x11)")
    usz = int.from_bytes(data[1:4], "little")
    p = 4
    if usz == 0:
        usz = int.from_bytes(data[4:8], "little")
        p = 8
    out = bytearray()
    n = len(data)
    while len(out) < usz and p < n:
        flags = data[p]
        p += 1
        for _ in range(8):
            if len(out) >= usz or p >= n:
                break
            if not (flags & 0x80):
                out.append(data[p])
                p += 1
            else:
                b0 = data[p]
                p += 1
                top = b0 >> 4
                if top == 0:
                    b1, b2 = data[p], data[p + 1]
                    p += 2
                    ln = (((b0 & 0x0F) << 4) | (b1 >> 4)) + 0x11
                    disp = (((b1 & 0x0F) << 8) | b2) + 1
                elif top == 1:
                    b1, b2, b3 = data[p], data[p + 1], data[p + 2]
                    p += 3
                    ln = (((b0 & 0x0F) << 12) | (b1 << 4) | (b2 >> 4)) + 0x111
                    disp = (((b2 & 0x0F) << 8) | b3) + 1
                else:
                    b1 = data[p]
                    p += 1
                    ln = top + 1
                    disp = (((b0 & 0x0F) << 8) | b1) + 1
                for _ in range(ln):
                    out.append(out[-disp])
            flags = (flags << 1) & 0xFF
    return bytes(out)


def compress_lz11(raw: bytes) -> bytes:
    n = len(raw)
    out = bytearray()
    if n < 0x1000000:
        out.append(0x11)
        out.extend(n.to_bytes(3, "little"))
    else:
        out.extend(b"\x11\x00\x00\x00")
        out.extend(n.to_bytes(4, "little"))

    buckets: dict[bytes, list[int]] = defaultdict(list)
    pos = 0
    while pos < n:
        flag_pos = len(out)
        out.append(0)
        flags = 0
        for bit in range(8):
            if pos >= n:
                break
            best_len = 0
            best_disp = 0
            if pos + 3 <= n:
                cands = buckets.get(raw[pos : pos + 3])
                if cands:
                    min_off = max(0, pos - 4096)
                    for prev in reversed(cands):
                        if prev < min_off:
                            break
                        disp = pos - prev
                        max_l = min(0x10110, n - pos)
                        ln = 3
                        while ln < max_l and raw[prev + ln] == raw[pos + ln]:
                            ln += 1
                        if ln > best_len:
                            best_len = ln
                            best_disp = disp
                            if best_len >= 272:
                                break
            if best_len >= 3:
                flags |= 0x80 >> bit
                d1 = best_disp - 1
                if best_len <= 16:
                    out.append(((best_len - 1) << 4) | (d1 >> 8))
                    out.append(d1 & 0xFF)
                elif best_len <= 272:
                    l1 = best_len - 0x11
                    out.append(l1 >> 4)
                    out.append(((l1 & 0x0F) << 4) | (d1 >> 8))
                    out.append(d1 & 0xFF)
                else:
                    l1 = best_len - 0x111
                    out.append(0x10 | (l1 >> 12))
                    out.append((l1 >> 4) & 0xFF)
                    out.append(((l1 & 0x0F) << 4) | (d1 >> 8))
                    out.append(d1 & 0xFF)
                for k in range(best_len):
                    if pos + k + 3 <= n:
                        b = buckets[raw[pos + k : pos + k + 3]]
                        b.append(pos + k)
                        if len(b) > 16:
                            del b[0]
                pos += best_len
            else:
                out.append(raw[pos])
                if pos + 3 <= n:
                    b = buckets[raw[pos : pos + 3]]
                    b.append(pos)
                    if len(b) > 16:
                        del b[0]
                pos += 1
        out[flag_pos] = flags

    while len(out) % 4 != 0:
        out.append(0)
    return bytes(out)


def _parse_narc_names(btnf: bytes) -> dict[int, str]:
    names: dict[int, str] = {}

    def walk(dir_id: int, prefix: str) -> None:
        idx = dir_id & 0x0FFF
        if idx * 8 + 8 > len(btnf):
            return
        off, fid = struct.unpack_from("<IH", btnf, idx * 8)
        p = off
        while p < len(btnf):
            ln = btnf[p]
            p += 1
            if ln == 0:
                break
            is_dir = (ln & 0x80) != 0
            nm = btnf[p : p + (ln & 0x7F)].decode("ascii", errors="replace")
            p += ln & 0x7F
            if is_dir:
                sub = struct.unpack_from("<H", btnf, p)[0]
                p += 2
                walk(sub, f"{prefix}{nm}/")
            else:
                names[fid] = f"{prefix}{nm}"
                fid += 1

    if len(btnf) >= 8:
        walk(0xF000, "")
    return names


def unpack_narc(dec: bytes, out_dir: Path, wrapper: str) -> dict:
    if dec[:4] != b"NARC":
        raise ValueError("not a NARC archive")
    secs: dict[bytes, bytes] = {}
    pos = 16
    while pos < len(dec):
        sm, ss = struct.unpack_from("<4sI", dec, pos)
        secs[sm] = dec[pos + 8 : pos + ss]
        pos += ss

    btaf = secs[b"BTAF"]
    btnf = secs[b"BTNF"]
    gmif = secs[b"GMIF"]
    count = struct.unpack_from("<I", btaf, 0)[0]
    entries = [struct.unpack_from("<2I", btaf, 4 + i * 8) for i in range(count)]
    names = _parse_narc_names(btnf)

    # Detect GMIF alignment (32-byte vs 4-byte) and padding byte (0xFF vs 0x00) for clean round-trip.
    gmif_align = 4
    pad_byte = 0xFF
    if all(s % 32 == 0 for s, _ in entries):
        gmif_align = 32
    for idx in range(len(entries) - 1):
        _, e0 = entries[idx]
        s1, _ = entries[idx + 1]
        if s1 > e0:
            pad_byte = gmif[e0]
            break
    if entries and len(gmif) > entries[-1][1]:
        pad_byte = gmif[entries[-1][1]]

    out_dir.mkdir(parents=True, exist_ok=True)
    file_list: list[str] = []
    for fid, (s, e) in enumerate(entries):
        rel = names.get(fid, f"{fid:04d}.bin")
        dst = out_dir / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(gmif[s:e])
        file_list.append(rel)

    return {
        "format": "narc",
        "wrapper": wrapper,
        "gmif_align": gmif_align,
        "pad_byte": pad_byte,
        "btnf_hex": btnf.hex(),
        "files": file_list,
    }


def repack_narc(in_dir: Path, meta: dict) -> bytes:
    btnf = bytes.fromhex(meta["btnf_hex"])
    align = int(meta.get("gmif_align", 4))
    pad_byte = int(meta.get("pad_byte", 0xFF))
    files = meta["files"]

    btaf = bytearray(4 + len(files) * 8)
    struct.pack_into("<I", btaf, 0, len(files))
    gmif = bytearray()

    for idx, rel in enumerate(files):
        blob = (in_dir / rel).read_bytes()
        while len(gmif) % align != 0:
            gmif.append(pad_byte)
        s = len(gmif)
        gmif.extend(blob)
        e = len(gmif)
        struct.pack_into("<2I", btaf, 4 + idx * 8, s, e)
    while len(gmif) % align != 0:
        gmif.append(pad_byte)

    sec_btaf = struct.pack("<4sI", b"BTAF", 8 + len(btaf)) + btaf
    sec_btnf = struct.pack("<4sI", b"BTNF", 8 + len(btnf)) + btnf
    sec_gmif = struct.pack("<4sI", b"GMIF", 8 + len(gmif)) + gmif
    total = 16 + len(sec_btaf) + len(sec_btnf) + len(sec_gmif)
    # Header is: 4s magic, H bom (bytes fe ff -> 0xfffe LE), H ver, I total, H header_size, H chunk_count = 16 bytes
    hdr = struct.pack("<4sHHIHH", b"NARC", 0xFFFE, 0x0100, total, 16, 3)
    return hdr + sec_btaf + sec_btnf + sec_gmif


def unpack_otab(dec: bytes, out_dir: Path, wrapper: str) -> dict:
    """Unpacks a u32 offset-table archive (e.g. decompressed subtask*.cmp) ending with end sentinel."""
    if len(dec) < 8:
        raise ValueError("offset-table archive too small")
    first = struct.unpack_from("<I", dec, 0)[0]
    if first % 4 != 0 or first < 8 or first > len(dec):
        raise ValueError("not a valid offset-table archive")
    n_u32 = first // 4
    offs = list(struct.unpack_from(f"<{n_u32}I", dec, 0))
    if offs[-1] != len(dec):
        raise ValueError(f"last offset 0x{offs[-1]:x} != length 0x{len(dec):x}")

    out_dir.mkdir(parents=True, exist_ok=True)
    file_list: list[str] = []
    for i in range(n_u32 - 1):
        chunk = dec[offs[i] : offs[i + 1]]
        ext = EXT_BY_MAGIC.get(chunk[:4], ".bin")
        rel = f"{i:04d}{ext}"
        (out_dir / rel).write_bytes(chunk)
        file_list.append(rel)

    return {
        "format": "offset_table",
        "wrapper": wrapper,
        "align": 4,
        "files": file_list,
    }


def repack_otab(in_dir: Path, meta: dict) -> bytes:
    files = meta["files"]
    align = int(meta.get("align", 4))
    n_u32 = len(files) + 1
    table_sz = n_u32 * 4
    table = bytearray(table_sz)
    body = bytearray()
    for i, rel in enumerate(files):
        while (table_sz + len(body)) % align != 0:
            body.append(0)
        struct.pack_into("<I", table, i * 4, table_sz + len(body))
        body.extend((in_dir / rel).read_bytes())
    while (table_sz + len(body)) % align != 0:
        body.append(0)
    struct.pack_into("<I", table, len(files) * 4, table_sz + len(body))
    return bytes(table + body)


def unpack_auto(src: Path, out_dir: Path) -> dict:
    raw = src.read_bytes()
    wrapper = "raw"
    dec = raw
    is_raw_narc = (
        len(raw) >= 16
        and raw[:4] == b"NARC"
        and struct.unpack_from("<IHH", raw, 8) == (len(raw), 16, 3)
    )
    if not is_raw_narc and (src.suffix.lower() == ".blz" or raw[:4] == b"NARC"):
        wrapper = "blz"
        dec = decompress_blz(raw)
    elif raw[:1] == b"\x11":
        wrapper = "lz11"
        dec = decompress_lz11(raw)

    if dec[:4] == b"NARC":
        meta = unpack_narc(dec, out_dir, wrapper)
    else:
        meta = unpack_otab(dec, out_dir, wrapper)

    (out_dir / "_manifest.json").write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")
    return meta


def repack_auto(in_dir: Path, dst: Path) -> bytes:
    meta = json.loads((in_dir / "_manifest.json").read_text(encoding="utf-8"))
    fmt = meta["format"]
    if fmt == "narc":
        dec = repack_narc(in_dir, meta)
    elif fmt == "offset_table":
        dec = repack_otab(in_dir, meta)
    else:
        raise ValueError(f"unknown manifest format {fmt!r}")

    wrapper = meta.get("wrapper", "raw")
    if wrapper == "blz":
        out = compress_blz(dec)
    elif wrapper == "lz11":
        out = compress_lz11(dec)
    else:
        out = dec

    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_bytes(out)
    return out


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Unpack/repack NARC, BLZ, LZ11, and subtask offset-table archives.")
    sub = ap.add_subparsers(dest="cmd", required=True)

    for name, fn in [
        ("unpack", "Unpack .blz/.cmp/.narc archive into directory with _manifest.json"),
        ("repack", "Repack directory + _manifest.json back to archive"),
        ("verify", "Verify lossless unpack -> repack on an archive"),
    ]:
        p = sub.add_parser(name, help=fn)
        p.add_argument("input", type=Path)
        if name != "verify":
            p.add_argument("output", type=Path)

    for cname in ("blz-decompress", "blz-compress", "lz11-decompress", "lz11-compress"):
        p = sub.add_parser(cname)
        p.add_argument("input", type=Path)
        p.add_argument("output", type=Path)

    args = ap.parse_args(argv)
    if args.cmd == "unpack":
        meta = unpack_auto(args.input, args.output)
        print(f"Unpacked {len(meta['files'])} files ({meta['wrapper']}+{meta['format']}) -> {args.output}")
        return 0
    if args.cmd == "repack":
        out = repack_auto(args.input, args.output)
        print(f"Repacked {args.input} ({len(out)} bytes) -> {args.output}")
        return 0
    if args.cmd == "verify":
        import tempfile

        raw = args.input.read_bytes()
        with tempfile.TemporaryDirectory() as td:
            td_p = Path(td)
            meta = unpack_auto(args.input, td_p / "u")
            repacked = repack_auto(td_p / "u", td_p / "out.bin")
            # Compare decompressed container payloads (exact match even if compression tokens differ)
            dec_orig = (
                decompress_blz(raw)
                if meta["wrapper"] == "blz"
                else (decompress_lz11(raw) if meta["wrapper"] == "lz11" else raw)
            )
            dec_new = (
                decompress_blz(repacked)
                if meta["wrapper"] == "blz"
                else (decompress_lz11(repacked) if meta["wrapper"] == "lz11" else repacked)
            )
            if dec_orig != dec_new:
                print(
                    f"MISMATCH: decompressed len {len(dec_orig)} vs {len(dec_new)}",
                    file=sys.stderr,
                )
                return 1
            print(
                f"OK ({meta['wrapper']}+{meta['format']}, {len(meta['files'])} files): "
                f"decompressed {len(dec_orig)} B identical, repacked {len(repacked)} B (orig {len(raw)} B)"
            )
            return 0
    if args.cmd == "blz-decompress":
        args.output.write_bytes(decompress_blz(args.input.read_bytes()))
        return 0
    if args.cmd == "blz-compress":
        args.output.write_bytes(compress_blz(args.input.read_bytes()))
        return 0
    if args.cmd == "lz11-decompress":
        args.output.write_bytes(decompress_lz11(args.input.read_bytes()))
        return 0
    if args.cmd == "lz11-compress":
        args.output.write_bytes(compress_lz11(args.input.read_bytes()))
        return 0
    return 2


if __name__ == "__main__":
    raise SystemExit(main())

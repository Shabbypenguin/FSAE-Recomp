#!/usr/bin/env python3
# [MODS] Unified modder CLI for Four Swords Recomp:
#   extract-rom <rom.nds> <out_dir> [--unpack-all]  -> extract NitroFS (+ unpack all supported formats)
#   new-mod <mod_dir> [--name ...] [--author ...]    -> scaffold a clean mod folder for mods/
"""All-in-one NitroFS extractor, workspace unpacker, and mod scaffolder."""

from __future__ import annotations

import argparse
import shutil
import struct
import sys
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import archive_tool
import kmsg_tool
import nftr_tool
import wave_tool
import zeldat_tool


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


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Four Swords Recomp modding toolkit CLI.")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_ex = sub.add_parser("extract-rom", help="Extract all NitroFS files from rom.nds (and optionally unpack them).")
    p_ex.add_argument("rom", type=Path)
    p_ex.add_argument("out_dir", type=Path)
    p_ex.add_argument("--unpack-all", action="store_true", help="Also unpack KMSG, NARC/BLZ, LZ11, zeldat, NFTR, and .wave into out_dir/unpacked.")

    p_new = sub.add_parser("new-mod", help="Create a starter mod folder ready for mods/.")
    p_new.add_argument("mod_dir", type=Path)
    p_new.add_argument("--name", default=None)
    p_new.add_argument("--author", default="Modder")

    args = ap.parse_args(argv)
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

    return 2


if __name__ == "__main__":
    raise SystemExit(main())

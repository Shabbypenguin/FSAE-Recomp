#!/usr/bin/env python3
"""Unpack/repack/verify/info for Nintendo DS SDAT sound archives.

stdlib only. Reuses tools/wave_tool.py for PCM8 / IMA-ADPCM codecs.
"""
from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
import shutil
import struct
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import wave_tool  # noqa: E402

TEMP_ROOT = Path(os.environ.get("TEMP", tempfile.gettempdir())) / "opencode"


def sha256_bytes(b: bytes) -> str:
    return hashlib.sha256(b).hexdigest()


def parse_header(data: bytes) -> dict:
    if data[:4] != b"SDAT":
        raise ValueError("not an SDAT file (bad magic)")
    numblocks = struct.unpack_from("<H", data, 14)[0]
    blocks = {}
    order = []
    for i in range(numblocks):
        off, sz = struct.unpack_from("<II", data, 0x10 + i * 8)
        magic = data[off:off + 4]
        blocks[magic.decode("ascii", "replace")] = {"offset": off, "size": sz}
        order.append(magic)
    fat_off = struct.unpack_from("<I", data, 0x20)[0]
    info_off = struct.unpack_from("<I", data, 0x18)[0]
    return {
        "filesize": struct.unpack_from("<I", data, 8)[0],
        "headersize": struct.unpack_from("<H", data, 12)[0],
        "numblocks": numblocks,
        "blocks": blocks,
        "block_order": [m.decode("ascii", "replace") for m in order],
        "info_offset": info_off,
        "fat_offset": fat_off,
    }


def parse_fat(data: bytes, fat_off: int) -> list[dict]:
    if data[fat_off:fat_off + 4] != b"FAT ":
        raise ValueError("bad FAT magic")
    num_files = struct.unpack_from("<I", data, fat_off + 8)[0]
    entries = []
    for i in range(num_files):
        off, size = struct.unpack_from("<II", data, fat_off + 12 + i * 16)
        magic = data[off:off + 4] if off + 4 <= len(data) else b"????"
        entries.append({"file_id": i, "offset": off, "size": size, "magic": magic})
    return entries


def parse_info(data: bytes, info_off: int) -> dict:
    names = ["SSEQ", "SSAR", "SBNK", "SWAR", "PLAYER", "GROUP", "PLAYER2", "STRM"]
    rec_offs = [struct.unpack_from("<I", data, info_off + 8 + i * 4)[0] for i in range(8)]
    records = {}
    for idx, r in enumerate(rec_offs):
        if r == 0:
            records[names[idx]] = []
            continue
        base = info_off + r
        cnt = struct.unpack_from("<I", data, base)[0]
        entries = []
        for j in range(cnt):
            eo = struct.unpack_from("<I", data, base + 4 + j * 4)[0]
            if eo == 0:
                entries.append(None)
            else:
                entries.append(info_off + eo)
        records[names[idx]] = entries
    return records


def parse_sseq_entry(data, ebase):
    return {"file_id": struct.unpack_from("<H", data, ebase)[0]}


def parse_ssar_entry(data, ebase):
    return {"file_id": struct.unpack_from("<H", data, ebase)[0]}


def parse_sbnk_entry(data, ebase):
    file_id = struct.unpack_from("<H", data, ebase)[0]
    wa = list(struct.unpack_from("<4h", data, ebase + 4))
    return {"file_id": file_id, "wa": wa}


def parse_swar_entry(data, ebase):
    return {"file_id": struct.unpack_from("<H", data, ebase)[0]}


def parse_strm_entry(data, ebase):
    return {"file_id": struct.unpack_from("<H", data, ebase)[0]}


WAVE_TYPE_NAMES = {0: "PCM8", 1: "PCM16", 2: "IMA-ADPCM"}


def parse_swar(data: bytes, swar_file_id: int, fat_entry: dict, bank_context: list[int]) -> list[dict]:
    base = fat_entry["offset"]
    if data[base:base + 4] != b"SWAR":
        raise ValueError(f"file {swar_file_id} is not SWAR")
    # NDS header 16 bytes, then DATA block
    data_block = base + 16
    if data[data_block:data_block + 4] != b"DATA":
        raise ValueError(f"SWAR {swar_file_id} bad DATA block")
    num_samples = struct.unpack_from("<I", data, data_block + 40)[0]
    table_base = data_block + 44
    sample_offsets = [struct.unpack_from("<I", data, table_base + i * 4)[0] for i in range(num_samples)]
    samples = []
    for idx, so in enumerate(sample_offsets):
        wave_base = base + so  # relative to SWAR file start (embedded file)
        wave_type = data[wave_base]
        is_looped = bool(data[wave_base + 1])
        sample_rate = struct.unpack_from("<H", data, wave_base + 2)[0]
        time = struct.unpack_from("<H", data, wave_base + 4)[0]
        loop_offset = struct.unpack_from("<H", data, wave_base + 6)[0]
        non_loop_len = struct.unpack_from("<I", data, wave_base + 8)[0]
        total_length = loop_offset + non_loop_len
        data_length = total_length * 4
        data_offset = wave_base + 12
        header_offset = wave_base
        fmt = WAVE_TYPE_NAMES.get(wave_type, f"unknown({wave_type})")
        samples.append({
            "wav_file": f"wave_{swar_file_id}_{idx}.wav",
            "swar_file_id": swar_file_id,
            "swar_info_index": None,  # filled by caller
            "index": idx,
            "format": fmt,
            "wave_type": wave_type,
            "sample_rate": sample_rate,
            "time": time,
            "is_looped": is_looped,
            "loop_offset_words": loop_offset,
            "non_loop_length_words": non_loop_len,
            "total_length_words": total_length,
            "header_offset": header_offset,
            "data_offset": data_offset,
            "data_length": data_length,
            "bank_context": list(bank_context),
        })
    return samples


def parse_samples(data: bytes, fat: list[dict], info_records: dict) -> list[dict]:
    # Build SWAR info list: index -> file_id
    swar_entries = []
    for ebase in info_records.get("SWAR", []) or []:
        if ebase is None:
            swar_entries.append(None)
            continue
        swar_entries.append(parse_swar_entry(data, ebase))
    # map info index -> fat file id
    swar_info_to_fileid = {}
    for i, e in enumerate(swar_entries):
        if e is not None:
            swar_info_to_fileid[i] = e["file_id"]

    # banks
    banks = []
    for ebase in info_records.get("SBNK", []) or []:
        if ebase is None:
            continue
        banks.append(parse_sbnk_entry(data, ebase))

    # bank context per swar info index
    bank_context_by_info = {i: [] for i in range(len(swar_entries))}
    for b in banks:
        for wa in b.get("wa", []):
            if wa is None:
                continue
            if wa == -1:
                continue
            if 0 <= wa < len(swar_entries) and swar_entries[wa] is not None:
                bank_context_by_info[wa].append(b["file_id"])

    # map file_id -> fat entry
    fat_by_id = {e["file_id"]: e for e in fat}

    samples = []
    # SWAR files
    for info_idx, e in enumerate(swar_entries):
        if e is None:
            continue
        fid = e["file_id"]
        fat_entry = fat_by_id.get(fid)
        if fat_entry is None:
            continue
        if fat_entry["magic"] != b"SWAR":
            continue
        ctx = bank_context_by_info.get(info_idx, [])
        sw_samples = parse_swar(data, fid, fat_entry, ctx)
        for s in sw_samples:
            s["swar_info_index"] = info_idx
            s["bank_context"] = ctx
        samples.extend(sw_samples)

    # standalone SWAV files in FAT
    for fe in fat:
        if fe["magic"] == b"SWAV":
            # parse SWAV file
            base = fe["offset"]
            # info at base+0x18
            wave_type = data[base + 0x18]
            is_looped = bool(data[base + 0x19])
            sample_rate = struct.unpack_from("<H", data, base + 0x1A)[0]
            time = struct.unpack_from("<H", data, base + 0x1C)[0]
            loop_offset = struct.unpack_from("<H", data, base + 0x1E)[0]
            non_loop_len = struct.unpack_from("<I", data, base + 0x20)[0]
            total_length = loop_offset + non_loop_len
            data_length = total_length * 4
            data_offset = base + 0x24
            fmt = WAVE_TYPE_NAMES.get(wave_type, f"unknown({wave_type})")
            samples.append({
                "wav_file": f"sample_{fe['file_id']}.wav",
                "swar_file_id": None,
                "swar_info_index": None,
                "index": 0,
                "format": fmt,
                "wave_type": wave_type,
                "sample_rate": sample_rate,
                "time": time,
                "is_looped": is_looped,
                "loop_offset_words": loop_offset,
                "non_loop_length_words": non_loop_len,
                "total_length_words": total_length,
                "header_offset": base,
                "data_offset": data_offset,
                "data_length": data_length,
                "bank_context": [],
            })
    return samples


def build_manifest(data: bytes, basename: str) -> dict:
    hdr = parse_header(data)
    fat = parse_fat(data, hdr["fat_offset"])
    info_records = parse_info(data, hdr["info_offset"])
    samples = parse_samples(data, fat, info_records)

    # info counts
    info_counts = {k: len(v) if isinstance(v, list) else 0 for k, v in info_records.items()}

    blocks_out = {}
    for name, info in hdr["blocks"].items():
        blocks_out[name] = {"offset": info["offset"], "size": info["size"]}

    fat_out = []
    for e in fat:
        o, s = e["offset"], e["size"]
        fat_out.append({
            "file_id": e["file_id"],
            "offset": o,
            "size": s,
            "magic": e["magic"].decode("ascii", "replace").rstrip(),
            "raw_sha256": sha256_bytes(data[o:o + s]),
        })

    # sample list with placeholders
    sample_out = []
    for s in samples:
        sample_out.append({
            "wav_file": s["wav_file"],
            "file_id": s.get("swar_file_id"),
            "swar_file_id": s.get("swar_file_id"),
            "swar_info_index": s.get("swar_info_index"),
            "index": s["index"],
            "format": s["format"],
            "wave_type": s["wave_type"],
            "sample_rate": s["sample_rate"],
            "time": s["time"],
            "is_looped": s["is_looped"],
            "loop_offset_words": s["loop_offset_words"],
            "non_loop_length_words": s["non_loop_length_words"],
            "total_length_words": s["total_length_words"],
            "header_offset": s["header_offset"],
            "data_offset": s["data_offset"],
            "data_length": s["data_length"],
            "raw_sha256": None,  # filled in unpack
            "wav_sha256": None,  # filled in unpack
            "bank_context": s.get("bank_context", []),
        })

    manifest = {
        "format": "sdat",
        "source_basename": basename,
        "original_size": len(data),
        "original_sha256": sha256_bytes(data),
        "original_sdat_b64": base64.b64encode(data).decode("ascii"),
        "header": {
            "filesize": hdr["filesize"],
            "headersize": hdr["headersize"],
            "numblocks": hdr["numblocks"],
            "block_order": hdr["block_order"],
        },
        "blocks": blocks_out,
        "info_counts": info_counts,
        "fat": fat_out,
        "samples": sample_out,
    }
    return manifest


def decode_sample(data: bytes, s: dict) -> list[int]:
    region = data[s["data_offset"]:s["data_offset"] + s["data_length"]]
    if s["format"] == "PCM8":
        return wave_tool.decode_pcm8(region)
    if s["format"] == "PCM16":
        return wave_tool.decode_pcm16(region)
    if s["format"] == "IMA-ADPCM":
        return wave_tool.decode_ds_adpcm(region)
    raise ValueError(f"unknown format {s['format']}")


def encode_sample(s: dict, samples16: list[int]) -> bytes:
    if s["format"] == "PCM8":
        return wave_tool.encode_pcm8(samples16)
    if s["format"] == "PCM16":
        return wave_tool.encode_pcm16(samples16)
    if s["format"] == "IMA-ADPCM":
        return wave_tool.encode_ds_adpcm(samples16)
    raise ValueError(f"unknown format {s['format']}")


def unpack(input_path: Path, out_dir: Path) -> dict:
    data = input_path.read_bytes()
    manifest = build_manifest(data, input_path.name)
    out_dir.mkdir(parents=True, exist_ok=True)
    for s in manifest["samples"]:
        samples16 = decode_sample(data, s)
        wav_path = out_dir / s["wav_file"]
        wave_tool.write_wav_mono16(wav_path, samples16, s["sample_rate"])
        s["wav_sha256"] = sha256_bytes(wav_path.read_bytes())
        # raw sample region hash (header+data)
        hr = s["header_offset"]
        raw_region = data[hr:hr + 12 + s["data_length"]]
        s["raw_sha256"] = sha256_bytes(raw_region)
    (out_dir / "_manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    return manifest


def repack(in_dir: Path, output_path: Path) -> None:
    manifest_path = in_dir / "_manifest.json"
    if not manifest_path.exists():
        raise SystemExit(f"missing manifest: {manifest_path}")
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    data = bytearray(base64.b64decode(manifest["original_sdat_b64"]))
    for s in manifest["samples"]:
        wav_path = in_dir / s["wav_file"]
        if not wav_path.exists():
            raise SystemExit(f"missing wav: {wav_path}")
        wav_bytes = wav_path.read_bytes()
        if sha256_bytes(wav_bytes) == s["wav_sha256"]:
            continue
        # changed: re-encode
        samples16, rate = wave_tool.read_wav_mono(wav_path)
        if rate != s["sample_rate"]:
            samples16 = wave_tool.resample_linear(samples16, rate, s["sample_rate"])
        enc = encode_sample(s, samples16)
        if len(enc) != s["data_length"]:
            raise SystemExit(
                f"v1 requires same-length samples: {s['wav_file']} encoded {len(enc)} bytes "
                f"vs original {s['data_length']} bytes (sample count changed)"
            )
        off = s["data_offset"]
        data[off:off + s["data_length"]] = enc
    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_bytes(data)


def cmd_unpack(args) -> int:
    unpack(Path(args.input), Path(args.out_dir))
    m = json.loads((Path(args.out_dir) / "_manifest.json").read_text(encoding="utf-8"))
    print(f"unpacked: {len(m['samples'])} samples, {len(m['fat'])} files -> {args.out_dir}")
    return 0


def cmd_repack(args) -> int:
    repack(Path(args.in_dir), Path(args.output))
    print(f"repacked -> {args.output}")
    return 0


def cmd_info(args) -> int:
    data = Path(args.input).read_bytes()
    hdr = parse_header(data)
    fat = parse_fat(data, hdr["fat_offset"])
    info_records = parse_info(data, hdr["info_offset"])
    manifest = build_manifest(data, Path(args.input).name)
    print(f"SDAT: {Path(args.input).name} size={len(data)}")
    blocks_str = ", ".join(f"{k}@{v['offset']}" for k, v in hdr["blocks"].items())
    print(f"blocks: {blocks_str}")
    print("counts by type (INFO): " + ", ".join(f"{k}={len(v)}" for k, v in info_records.items()))
    print(f"FAT files: {len(fat)}")
    # sample summary
    samples = manifest["samples"]
    from collections import Counter
    fmt_counts = Counter(s["format"] for s in samples)
    rate_counts = Counter(s["sample_rate"] for s in samples)
    print(f"samples: {len(samples)}")
    print("formats: " + ", ".join(f"{k}={v}" for k, v in sorted(fmt_counts.items())))
    print("rates: " + ", ".join(f"{k}Hz={v}" for k, v in sorted(rate_counts.items())))
    # FAT magic counts
    magic_counts = Counter(e["magic"].decode("ascii", "replace").rstrip() for e in fat)
    print("fat magics: " + ", ".join(f"{k}={v}" for k, v in sorted(magic_counts.items())))
    return 0


def cmd_verify(args) -> int:
    input_path = Path(args.input)
    data = input_path.read_bytes()
    tmp = TEMP_ROOT / ("sdat-verify-" + hashlib.sha256(data).hexdigest()[:8])
    if tmp.exists():
        shutil.rmtree(tmp)
    tmp.mkdir(parents=True, exist_ok=True)
    try:
        unpack(input_path, tmp)
        out_path = tmp / "repacked.sdat"
        repack(tmp, out_path)
        out_data = out_path.read_bytes()
        if out_data != data:
            print("verify: FAIL (not byte-identical)", file=sys.stderr)
            return 1
        manifest = json.loads((tmp / "_manifest.json").read_text(encoding="utf-8"))
        print(f"verify: {len(manifest['samples'])} samples, {len(manifest['fat'])} files, OK")
        return 0
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="SDAT sound archive tool")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("unpack", help="Unpack SDAT samples to WAVs")
    p.add_argument("input", type=Path)
    p.add_argument("out_dir", type=Path)
    p.set_defaults(func=cmd_unpack)

    p = sub.add_parser("repack", help="Repack SDAT from manifest + WAVs")
    p.add_argument("in_dir", type=Path)
    p.add_argument("output", type=Path)
    p.set_defaults(func=cmd_repack)

    p = sub.add_parser("verify", help="Round-trip verify (byte-identical)")
    p.add_argument("input", type=Path)
    p.set_defaults(func=cmd_verify)

    p = sub.add_parser("info", help="Print SDAT summary")
    p.add_argument("input", type=Path)
    p.set_defaults(func=cmd_info)

    args = ap.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
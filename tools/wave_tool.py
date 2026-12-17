#!/usr/bin/env python3
# [MODS] Stage B audio tool: convert KQ9E streaming BGM .wave files <-> standard .wav
# Supports signed 8-bit PCM streams (zelda_*.wave, yum_*.wave @ 16384 Hz) and
# Nintendo DS 4-bit IMA-ADPCM streams (tri_*.wave @ 23802 Hz).
"""Convert KQ9E .wave BGM streams <-> standard RIFF .wav files."""

from __future__ import annotations

import argparse
import struct
import sys
import wave
from pathlib import Path

INDEX_TABLE = (-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8)
STEP_TABLE = (
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
    12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
)

# Metadata discovered from the KQ9E BGM stream descriptor table.
KNOWN_TRACKS = {
    "zelda_tit.wave": ("pcm8", 16384),
    "zelda_gnd.wave": ("pcm8", 16384),
    "zelda_und.wave": ("pcm8", 16384),
    "yum_fie.wave": ("pcm8", 16384),
    "yum_tal.wave": ("pcm8", 16384),
    "yum_dng.wave": ("pcm8", 16384),
    "tri_gnd.wave": ("adpcm", 23802),
    "tri_cas.wave": ("adpcm", 23802),
}


def infer_spec(path: Path, fmt: str | None, rate: int | None) -> tuple[str, int]:
    preset = KNOWN_TRACKS.get(path.name.lower())
    if fmt is None:
        fmt = preset[0] if preset else "pcm8"
    if rate is None:
        rate = preset[1] if preset else (23802 if fmt == "adpcm" else 16384)
    return fmt, rate


def decode_pcm8(raw: bytes) -> list[int]:
    return [struct.unpack_from("b", raw, i)[0] * 256 for i in range(len(raw))]


def decode_pcm16(raw: bytes) -> list[int]:
    n = len(raw) // 2
    return list(struct.unpack(f"<{n}h", raw[: n * 2]))


def encode_pcm8(samples: list[int]) -> bytes:
    out = bytearray(max(-128, min(127, (s + 128) >> 8)) & 0xFF for s in samples)
    while len(out) % 4 != 0:
        out.append(0)
    return bytes(out)


def encode_pcm16(samples: list[int]) -> bytes:
    out = bytearray()
    for s in samples:
        v = max(-32768, min(32767, int(s)))
        out += struct.pack("<h", v)
    while len(out) % 4 != 0:
        out.append(0)
    return bytes(out)


def decode_ds_adpcm(raw: bytes) -> list[int]:
    if len(raw) < 4:
        return []
    pred, idx, _ = struct.unpack_from("<hBB", raw, 0)
    idx = max(0, min(88, idx))
    out: list[int] = []
    for byte in raw[4:]:
        for nib in (byte & 0x0F, byte >> 4):
            step = STEP_TABLE[idx]
            diff = step >> 3
            if nib & 1:
                diff += step >> 2
            if nib & 2:
                diff += step >> 1
            if nib & 4:
                diff += step
            if nib & 8:
                diff = -diff
            pred = max(-32768, min(32767, pred + diff))
            idx = max(0, min(88, idx + INDEX_TABLE[nib]))
            out.append(pred)
    return out


def encode_ds_adpcm(samples: list[int]) -> bytes:
    if not samples:
        return b"\x00\x00\x00\x00"
    pred = samples[0]
    idx = 0
    out = bytearray(struct.pack("<hBB", pred, idx, 0))

    def enc_nibble(target: int) -> int:
        nonlocal pred, idx
        step = STEP_TABLE[idx]
        diff = target - pred
        nib = 0
        if diff < 0:
            nib = 8
            diff = -diff
        delta = step >> 3
        if diff >= step:
            nib |= 4
            diff -= step
            delta += step
        step >>= 1
        if diff >= step:
            nib |= 2
            diff -= step
            delta += step
        step >>= 1
        if diff >= step:
            nib |= 1
            delta += step
        if nib & 8:
            pred = max(-32768, pred - delta)
        else:
            pred = min(32767, pred + delta)
        idx = max(0, min(88, idx + INDEX_TABLE[nib]))
        return nib

    it = samples[1:]
    if len(it) % 2 != 0:
        it = list(it) + [samples[-1]]
    for i in range(0, len(it), 2):
        lo = enc_nibble(it[i])
        hi = enc_nibble(it[i + 1])
        out.append(lo | (hi << 4))
    while len(out) % 4 != 0:
        out.append(0)
    return bytes(out)


def read_wav_mono(path: Path) -> tuple[list[int], int]:
    with wave.open(str(path), "rb") as w:
        ch = w.getnchannels()
        sw = w.getsampwidth()
        rate = w.getframerate()
        n = w.getnframes()
        raw = w.readframes(n)

    samples: list[int] = []
    if sw == 1:
        # 8-bit WAV is unsigned 0..255
        for i in range(n):
            acc = 0
            for c in range(ch):
                acc += (raw[i * ch + c] - 128) * 256
            samples.append(acc // ch)
    elif sw == 2:
        vals = struct.unpack(f"<{n * ch}h", raw)
        for i in range(n):
            acc = sum(vals[i * ch + c] for c in range(ch))
            samples.append(acc // ch)
    elif sw == 3:
        for i in range(n):
            acc = 0
            for c in range(ch):
                off = (i * ch + c) * 3
                s24 = int.from_bytes(raw[off : off + 3], "little", signed=True)
                acc += s24 >> 8
            samples.append(acc // ch)
    else:
        raise ValueError(f"unsupported WAV sample width {sw} bytes (use 8, 16, or 24-bit)")
    return samples, rate


def resample_linear(samples: list[int], src_rate: int, dst_rate: int) -> list[int]:
    if src_rate == dst_rate or len(samples) <= 1:
        return samples
    out_len = max(1, int(round(len(samples) * dst_rate / src_rate)))
    ratio = src_rate / dst_rate
    out = [0] * out_len
    n1 = len(samples) - 1
    for i in range(out_len):
        pos = i * ratio
        idx = int(pos)
        if idx >= n1:
            out[i] = samples[n1]
        else:
            frac = pos - idx
            out[i] = int(round(samples[idx] * (1.0 - frac) + samples[idx + 1] * frac))
    return out


def write_wav_mono16(path: Path, samples: list[int], rate: int) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(struct.pack(f"<{len(samples)}h", *[max(-32768, min(32767, s)) for s in samples]))


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Convert KQ9E .wave BGM files <-> standard .wav.")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_to = sub.add_parser("to-wav", help="Decode KQ9E .wave -> 16-bit mono .wav.")
    p_to.add_argument("input", type=Path)
    p_to.add_argument("output", type=Path)
    p_to.add_argument("--format", choices=("pcm8", "adpcm"), default=None)
    p_to.add_argument("--rate", type=int, default=None)

    p_from = sub.add_parser("from-wav", help="Encode .wav -> KQ9E .wave (auto-mix/resample).")
    p_from.add_argument("input", type=Path)
    p_from.add_argument("output", type=Path)
    p_from.add_argument("--format", choices=("pcm8", "adpcm"), default=None)
    p_from.add_argument("--rate", type=int, default=None)
    p_from.add_argument("--match-size", type=int, default=0, help="Pad/trim encoded .wave to exact byte count.")

    args = ap.parse_args(argv)
    if args.cmd == "to-wav":
        fmt, rate = infer_spec(args.input, args.format, args.rate)
        raw = args.input.read_bytes()
        samples = decode_ds_adpcm(raw) if fmt == "adpcm" else decode_pcm8(raw)
        write_wav_mono16(args.output, samples, rate)
        print(f"Decoded {args.input.name} ({fmt}, {rate} Hz, {len(samples)} samples) -> {args.output}")
        return 0

    if args.cmd == "from-wav":
        fmt, rate = infer_spec(args.output, args.format, args.rate)
        samples, src_rate = read_wav_mono(args.input)
        samples = resample_linear(samples, src_rate, rate)
        out = encode_ds_adpcm(samples) if fmt == "adpcm" else encode_pcm8(samples)
        if args.match_size > 0:
            if len(out) < args.match_size:
                out = out + b"\x00" * (args.match_size - len(out))
            elif len(out) > args.match_size:
                out = out[: args.match_size]
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_bytes(out)
        print(f"Encoded {args.input.name} -> {args.output} ({fmt}, {rate} Hz, {len(out)} bytes)")
        return 0

    return 2


if __name__ == "__main__":
    raise SystemExit(main())

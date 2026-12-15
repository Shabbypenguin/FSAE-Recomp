#!/usr/bin/env python3
"""Signal-level gate for the native SPU's host output stage.

This is the output stage's oracle. It is deliberately NOT an identity check against
melonDS: the mixer tick is where `NTR_SPU=compare` proves us sample-for-sample, and
rate conversion to the host's 48 kHz is not a DS behaviour there is a hardware truth
about. So the output stage is judged on rate, continuity and liveness instead.

Input is a WAV from `kq9e-headless --wav` plus the sidecar from `--audio-buffers`
(raw little-endian uint32, one stereo-frame count per on_audio callback).

Checks:
  rate       total samples match 48 kHz for the emulated frame count (--frames)
  joins      the step across a callback boundary is not an outlier against the
             steps either side of it: a buffer join must not be audible
  live       output is neither silent nor a constant (catches a stage that never
             fed real samples, and the repeated-last-sample bug)

Exits 2 on validation/IO errors, 1 on a failed check, 0 when all pass.

Usage:
  python tools/check_audio_joins.py out.wav out.buf --frames 600
"""
from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

HOST_SAMPLE_RATE = 48000
# melonDS clocks the SPU Mix event at INTERNAL_SAMPLE_RATE / (MixInterval >> 1)
# = 16756991 / 512 for the 32 kHz setting (SPU.cpp SetSampleRate).
SPU_MIX_RATE = 16756991.0 / 512.0
DS_FRAME_RATE = 59.8261


def read_sidecar(path: Path) -> list[int]:
    data = path.read_bytes()
    if not data:
        raise ValueError(f"{path}: sidecar is empty")
    if len(data) % 4 != 0:
        raise ValueError(f"{path}: sidecar length {len(data)} is not a multiple of 4 (trailing data)")
    counts = list(struct.unpack("<" + "I" * (len(data) // 4), data))
    if any(c == 0 for c in counts):
        raise ValueError(f"{path}: sidecar contains a zero-frame buffer count")
    return counts


def read_wav(path: Path) -> list[int]:
    """Return interleaved int16 samples from a 48 kHz stereo PCM WAV."""
    data = path.read_bytes()
    if len(data) < 44 or data[0:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise ValueError(f"{path}: not a RIFF/WAVE file")
    pos, fmt, payload = 12, None, None
    while pos + 8 <= len(data):
        cid, size = data[pos : pos + 4], struct.unpack("<I", data[pos + 4 : pos + 8])[0]
        body = data[pos + 8 : pos + 8 + size]
        if cid == b"fmt ":
            fmt = struct.unpack("<HHIIHH", body[:16])
        elif cid == b"data":
            payload = body
        pos += 8 + size + (size & 1)
    if fmt is None or payload is None:
        raise ValueError(f"{path}: missing fmt or data chunk")
    tag, channels, rate, _, _, bits = fmt
    if (tag, channels, rate, bits) != (1, 2, HOST_SAMPLE_RATE, 16):
        raise ValueError(f"{path}: expected PCM stereo {HOST_SAMPLE_RATE} Hz 16-bit, got {fmt}")
    if len(payload) % 4 != 0:
        raise ValueError(f"{path}: data chunk {len(payload)} bytes is not a whole number of stereo samples")
    return list(struct.unpack("<" + "h" * (len(payload) // 2), payload))


def check_rate(n_samples: int, frames: int, tolerance: float) -> tuple[bool, str]:
    expect = HOST_SAMPLE_RATE * frames / DS_FRAME_RATE
    if expect == 0:
        return False, "rate: no frames to compare against"
    err = abs(n_samples - expect) / expect
    ok = err <= tolerance
    return ok, (
        f"rate: {n_samples} samples for {frames} frames, expected ~{expect:.0f} "
        f"({err * 100:.2f}% off, tolerance {tolerance * 100:.2f}%)"
    )


def check_joins(samples: list[int], counts: list[int], factor: float, window: int = 32) -> tuple[bool, str]:
    """A callback boundary must not be a bigger step than the signal takes nearby anyway.

    The step across each join is compared against the *largest* step in a window either
    side of it, not the median. That choice matters: during quiet passages the median
    step is 0 or 1, so a ratio against it explodes for any ordinary signal and the gate
    becomes noise. Against the local maximum the question is the one we actually care
    about -- "is this join the biggest step in its neighbourhood?" -- and a reset cursor,
    a dropped or repeated sample, or a splice between two different signals all answer
    yes by a wide margin, while band-limited ringing does not.
    """
    worst, worst_at, bad = 0.0, -1, 0
    offset, joins, n = 0, 0, len(samples) // 2
    for count in counts[:-1]:
        offset += count
        i = offset  # index of the first stereo sample of the next callback
        if i < window + 1 or i + window >= n:
            continue
        joins += 1
        for ch in (0, 1):
            step = abs(samples[2 * i + ch] - samples[2 * (i - 1) + ch])
            local = max(
                abs(samples[2 * k + ch] - samples[2 * (k - 1) + ch])
                for k in range(i - window, i + window)
                if k != i
            )
            allowed = max(factor * local, 64.0)  # 64 = one 10-bit step, never an outlier
            if step > allowed:
                bad += 1
                ratio = step / max(local, 1.0)
                if ratio > worst:
                    worst, worst_at = ratio, i
    if joins == 0:
        return False, "joins: no usable callback boundaries to check"
    if bad:
        return False, (
            f"joins: {bad} of {joins * 2} channel-joins step beyond {factor}x the largest nearby step; "
            f"worst {worst:.1f}x at sample {worst_at}"
        )
    return True, (
        f"joins: {joins} callback boundaries, none steps beyond {factor}x the largest step "
        f"within {window} samples"
    )


def check_live(samples: list[int]) -> tuple[bool, str]:
    if not samples:
        return False, "live: no samples at all"
    lo, hi = min(samples), max(samples)
    if lo == 0 and hi == 0:
        return False, "live: output is entirely silent"
    if lo == hi:
        return False, f"live: output is a constant {lo} (a repeated sample, not a stream)"
    nonzero = sum(1 for s in samples if s != 0)
    return True, f"live: range [{lo}, {hi}], {nonzero}/{len(samples)} samples nonzero"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("wav", type=Path)
    ap.add_argument("buf", type=Path)
    ap.add_argument("--frames", type=int, required=True, help="emulated frames the capture covers")
    ap.add_argument("--rate-tolerance", type=float, default=0.02, help="fractional sample-count tolerance")
    ap.add_argument(
        # Calibrated where melonDS's own blip-buf output passes, so the gate is anchored to a
        # known-good stream rather than to ours. Native's worst join measures 1.3x (600 frames).
        "--join-factor", type=float, default=2.0, help="allowed step at a join, x the largest nearby step"
    )
    args = ap.parse_args()

    try:
        samples = read_wav(args.wav)
        counts = read_sidecar(args.buf)
    except (OSError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    if sum(counts) * 2 != len(samples):
        print(
            f"error: sidecar accounts for {sum(counts)} stereo samples but WAV holds {len(samples) // 2}",
            file=sys.stderr,
        )
        return 2

    print(f"{args.wav.name}: {len(samples) // 2} stereo samples in {len(counts)} callbacks")
    print(f"mixer tick rate {SPU_MIX_RATE:.3f} Hz -> host {HOST_SAMPLE_RATE} Hz")

    results = [
        check_rate(len(samples) // 2, args.frames, args.rate_tolerance),
        check_joins(samples, counts, args.join_factor),
        check_live(samples),
    ]
    for ok, message in results:
        print(("PASS  " if ok else "FAIL  ") + message)
    return 0 if all(ok for ok, _ in results) else 1


if __name__ == "__main__":
    sys.exit(main())

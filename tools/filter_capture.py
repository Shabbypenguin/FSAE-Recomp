#!/usr/bin/env python3
"""Capture synthetic flat-field filter sweeps and report row-uniformity metrics."""

import argparse
import csv
import math
import os
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image


FILTERS = ("scanlines", "crt", "crtplus", "lcdgrid")
SCALES = (2.0, 2.06, 2.25, 2.5, 2.9, 3.0, 3.3)


def measure_row_metrics(row_luma: np.ndarray) -> tuple[float, float]:
    """Return max adjacent-row contrast and maximum 8-row drift, each as a fraction."""
    rows = np.asarray(row_luma, dtype=np.float64)
    if rows.ndim != 1 or rows.size < 8:
        raise ValueError("row_luma must be a 1-D array with at least 8 rows")
    mean = float(rows.mean())
    if mean <= 0:
        return 0.0, 0.0
    alternation = float(np.max(np.abs(np.diff(rows))) / mean)
    moving = np.convolve(rows, np.ones(8, dtype=np.float64) / 8.0, mode="valid")
    banding = float(np.max(np.abs(moving - mean)) / mean)
    return alternation, banding


def _smoothstep(edge0: float, edge1: float, value: np.ndarray) -> np.ndarray:
    t = np.clip((value - edge0) / (edge1 - edge0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def source_row_brightness_stats(scale: float) -> tuple[float, float]:
    """Numerically integrate the eight-tap periodic scanline profile over a source row."""
    starts = np.arange(32, dtype=np.float64) / 32.0
    samples = np.arange(256, dtype=np.float64) / 256.0
    taps = np.arange(8, dtype=np.float64)
    offsets = ((taps + 0.5) / 8.0 - 0.5) / scale
    y = starts[:, None, None] + samples[None, :, None] + offsets[None, None, :]
    phase = np.mod(y, 1.0)
    dark = 1.0 - _smoothstep(0.16, 0.18, np.abs(phase - 0.75))
    factor = 1.0 - 0.30 * dark
    row_means = factor.mean(axis=(1, 2))
    mean = float(row_means.mean())
    return mean, float((row_means.max() - row_means.min()) / mean)


def measure_capture(path: Path, scale: float) -> tuple[float, float]:
    image = np.asarray(Image.open(path).convert("RGB"), dtype=np.float64)
    dst_w, dst_h = round(256 * scale), round(192 * scale)
    x0 = (image.shape[1] - dst_w) // 2
    y0 = (image.shape[0] - dst_h) // 2
    if x0 < 0 or y0 < 0:
        raise ValueError(f"capture too small for {scale:g}x destination: {path}")
    screen = image[y0:y0 + dst_h, x0:x0 + dst_w]
    if screen.shape[:2] != (dst_h, dst_w):
        raise ValueError(f"could not crop {dst_w}x{dst_h} screen from {path}")
    # Use the center 30% of the flat field: CRT Plus intentionally curves/vignettes the outer
    # field, while this vertical ROI still spans multiple beat cycles at the tested scales.
    y1, y2 = round(dst_h * 0.35), round(dst_h * 0.65)
    screen = screen[y1:y2]
    row_luma = screen @ np.array([0.2126, 0.7152, 0.0722])
    return measure_row_metrics(row_luma.mean(axis=1))


def capture_one(exe: Path, outdir: Path, name: str, scale: float, strength: int,
                pattern: str, filename: str) -> Path:
    output = outdir / filename
    env = dict(os.environ)
    env.update({
        "KQ9E_UI_SCENE": f"filter-{name}",
        "KQ9E_UI_SHOT": str(output),
        "KQ9E_UI_SCALE": "1",
        "KQ9E_UI_FILTER_SCALE": str(scale),
        "KQ9E_UI_FILTER_PATTERN": pattern,
        "KQ9E_UI_FILTER_STRENGTH": str(strength),
    })
    result = subprocess.run([str(exe)], env=env, check=False, timeout=120)
    if result.returncode != 0 or not output.is_file():
        raise RuntimeError(f"capture failed for {name} at scale {scale:g} (exit {result.returncode})")
    return output


def capture(exe: Path, outdir: Path, filters: tuple[str, ...], scales: tuple[float, ...]) -> None:
    outdir.mkdir(parents=True, exist_ok=True)
    for name in filters:
        for scale in scales:
            capture_one(exe, outdir, name, scale, 100, "flat",
                        f"filter-{name}_scale-{scale:g}.png")


def verify_strength_zero(exe: Path, outdir: Path, filters: tuple[str, ...],
                         scales: tuple[float, ...]) -> None:
    zero_dir = outdir / "strength-zero"
    zero_dir.mkdir(parents=True, exist_ok=True)
    for scale in scales:
        reference_path = capture_one(exe, zero_dir, "none", scale, 100, "gradient-x",
                                     f"filter-none_scale-{scale:g}.png")
        reference = np.asarray(Image.open(reference_path).convert("RGB"), dtype=np.int16)
        for name in filters:
            actual_path = capture_one(exe, zero_dir, name, scale, 0, "gradient-x",
                                      f"filter-{name}_scale-{scale:g}.png")
            actual = np.asarray(Image.open(actual_path).convert("RGB"), dtype=np.int16)
            if actual.shape != reference.shape:
                raise ValueError(f"strength-zero image size differs for {name} at scale {scale:g}")
            delta = int(np.max(np.abs(actual - reference)))
            if delta:
                raise ValueError(f"{name} strength 0 differs from no filter at scale {scale:g} (max channel delta {delta})")
        print(f"strength 0 == no filter at scale {scale:g}: PASS")


def read_metrics(outdir: Path, filters: tuple[str, ...], scales: tuple[float, ...]) -> dict[tuple[str, float], tuple[float, float]]:
    return {
        (name, scale): measure_capture(outdir / f"filter-{name}_scale-{scale:g}.png", scale)
        for name in filters
        for scale in scales
    }


def write_metrics(path: Path, rows: dict[tuple[str, float], tuple[float, float]]) -> None:
    with path.open("w", newline="", encoding="utf-8") as stream:
        writer = csv.writer(stream)
        writer.writerow(("filter", "scale", "alternation", "banding"))
        for (name, scale), (alternation, banding) in rows.items():
            writer.writerow((name, f"{scale:g}", f"{alternation:.8f}", f"{banding:.8f}"))


def read_metrics_csv(path: Path) -> dict[tuple[str, float], tuple[float, float]]:
    with path.open(newline="", encoding="utf-8") as stream:
        return {
            (row["filter"], float(row["scale"])):
                (float(row["alternation"]), float(row["banding"]))
            for row in csv.DictReader(stream)
        }


def print_table(after: dict[tuple[str, float], tuple[float, float]],
                before: dict[tuple[str, float], tuple[float, float]] | None = None) -> None:
    print("filter     scale   alternation (before -> after)   banding (before -> after)")
    for (name, scale), (alternation, banding) in after.items():
        if before is None:
            print(f"{name:<10} {scale:>5g}   {alternation * 100:>7.2f}%                      {banding * 100:>7.2f}%")
        else:
            old_alt, old_band = before[(name, scale)]
            print(f"{name:<10} {scale:>5g}   {old_alt * 100:>7.2f}% -> {alternation * 100:>7.2f}%"
                  f"       {old_band * 100:>7.2f}% -> {banding * 100:>7.2f}%")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("outdir", type=Path, help="directory for synthetic PNG captures and metrics.csv")
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--filters", nargs="+", choices=FILTERS, default=FILTERS)
    parser.add_argument("--scales", nargs="+", type=float, default=SCALES)
    parser.add_argument("--baseline-csv", type=Path)
    parser.add_argument("--measure-only", action="store_true",
                        help="measure existing captures without launching the app")
    parser.add_argument("--verify-zero", action="store_true",
                        help="compare each filter at strength 0 with the unfiltered GPU capture")
    args = parser.parse_args()
    if not args.exe.is_file():
        parser.error(f"executable not found: {args.exe}")
    if any(not math.isfinite(scale) or scale <= 0 for scale in args.scales):
        parser.error("scales must be finite and positive")
    try:
        if not args.measure_only:
            capture(args.exe.resolve(), args.outdir, tuple(args.filters), tuple(args.scales))
        if args.verify_zero:
            verify_strength_zero(args.exe.resolve(), args.outdir, tuple(args.filters), (2.0, 2.06))
        after = read_metrics(args.outdir, tuple(args.filters), tuple(args.scales))
        write_metrics(args.outdir / "metrics.csv", after)
        before = read_metrics_csv(args.baseline_csv) if args.baseline_csv else None
        print_table(after, before)
        print(f"capture folder: {args.outdir.resolve()}")
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"filter capture failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

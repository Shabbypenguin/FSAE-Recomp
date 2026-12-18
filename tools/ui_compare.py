#!/usr/bin/env python3
"""Compare scale-2 UI captures against local reference PNGs (optional; see --ref-dir)."""

import argparse
import sys
from pathlib import Path

from PIL import Image, ImageDraw

SCENE_TO_REF = {
    "setup-ask": "setup-ask-rom.png",
    "setup-building": "setup-building.png",
    "setup-error": "setup-error.png",
    "setup-amber": "setup-amber.png",
    "prefs-video": "preferences-video.png",
    "prefs-audio": "preferences-audio.png",
    "prefs-controls": "preferences-controls.png",
    "prefs-general": "preferences-general.png",
    "online-not-in-room": "online-not-in-room.png",
}

NO_REFERENCE = {"prefs-controls-short", "filter-none", "filter-crtplus", "filter-edgesmoothing", "filter-dscolour", "prefs-video-narrow", "prefs-audio-narrow", "prefs-controls-narrow", "prefs-general-narrow", "online-not-in-room-narrow"}

TARGET_W = 1400
DIVIDER = 4
LABEL_H = 22


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("capture_dir", help="directory containing <scene>_scale2.png")
    ap.add_argument("--ref-dir", default=None, help="directory containing reference PNGs")
    ap.add_argument("--out-dir", default=None, help="directory for <scene>_compare.png")
    args = ap.parse_args()

    root = Path(__file__).resolve().parent.parent
    capdir = Path(args.capture_dir)
    # References are a local-only, untracked aid; when absent the tool
    # falls back to copying the capture alone (below).
    refdir = Path(args.ref_dir) if args.ref_dir else (root / "design" / "png")
    outdir = Path(args.out_dir) if args.out_dir else capdir
    outdir.mkdir(parents=True, exist_ok=True)

    produced = []
    for scene, refname in SCENE_TO_REF.items():
        cap_path = capdir / "{}_scale2.png".format(scene)
        ref_path = refdir / refname
        if not cap_path.is_file():
            print("missing capture: " + str(cap_path), file=sys.stderr)
            continue
        if not ref_path.is_file() or scene in NO_REFERENCE:
            if cap_path.is_file():
                import shutil
                shutil.copyfile(cap_path, outdir / "{}_compare.png".format(scene))
                produced.append(str(outdir / "{}_compare.png".format(scene)))
            print("no reference for " + scene + ": copied capture only", file=sys.stderr)
            continue

        ref = Image.open(ref_path).convert("RGB")
        cap = Image.open(cap_path).convert("RGB")

        def resize(im):
            h = int(round(im.height * TARGET_W / im.width))
            return im.resize((TARGET_W, h), Image.LANCZOS)

        ref_r = resize(ref)
        cap_r = resize(cap)
        maxh = max(ref_r.height, cap_r.height)
        total_w = TARGET_W + DIVIDER + TARGET_W
        total_h = LABEL_H + maxh

        canvas = Image.new("RGB", (total_w, total_h), (0, 0, 0))
        canvas.paste(ref_r, (0, LABEL_H))
        canvas.paste(cap_r, (TARGET_W + DIVIDER, LABEL_H))

        draw = ImageDraw.Draw(canvas)
        draw.rectangle((TARGET_W, 0, TARGET_W + DIVIDER - 1, total_h - 1), fill=(255, 255, 255))
        # labels
        draw.text((TARGET_W // 2, 4), "REFERENCE", fill=(255, 255, 255))
        draw.text((TARGET_W + DIVIDER + TARGET_W // 2, 4), "ACTUAL", fill=(255, 255, 255))

        out_path = outdir / "{}_compare.png".format(scene)
        canvas.save(out_path)
        produced.append(str(out_path))

    # Build a contact sheet of filter captures (baseline + each filter) if present.
    filter_scenes = ["filter-none", "filter-crtplus", "filter-edgesmoothing", "filter-dscolour"]
    imgs = []
    for sc in filter_scenes:
        cp = capdir / "{}_scale2.png".format(sc)
        if cp.is_file():
            imgs.append((sc, Image.open(cp).convert("RGB")))
    if imgs:
        tw = 640
        resized = []
        for sc, im in imgs:
            h = int(round(im.height * tw / im.width))
            resized.append((sc, im.resize((tw, h), Image.LANCZOS)))
        maxh = max(im.height for _, im in resized)
        cols = len(resized)
        canvas = Image.new("RGB", (tw * cols, maxh + 24), (0, 0, 0))
        draw = ImageDraw.Draw(canvas)
        for i, (sc, im) in enumerate(resized):
            canvas.paste(im, (i * tw, 24))
            draw.text((i * tw + 4, 4), sc, fill=(255, 255, 255))
        canvas.save(outdir / "filters_sheet.png")
        produced.append(str(outdir / "filters_sheet.png"))
    for p in produced:
        print(p)
    return 0


if __name__ == "__main__":
    sys.exit(main())

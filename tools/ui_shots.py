#!/usr/bin/env python3
"""Run every developer UI scene at scale 1 and 2, writing PNGs to an output dir."""

import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

SCENES = [
    "setup-ask",
    "setup-ask-banner",
    "setup-confirm-usa",
    "setup-confirm-eu",
    "setup-building",
    "setup-error",
    "setup-amber",
    "setup-console-building",
    "setup-console-error",
    "setup-console-ask-banner",
    "setup-console-confirm-usa",
    "setup-console-amber",
    "prefs-video",
    "game-swap-hint",
    "game-swap-hint-toast",
    "update-notice",
    "prefs-audio",
    "prefs-controls",
    "prefs-controls-short",
    "prefs-general",
    "prefs-video-narrow",
    "prefs-audio-narrow",
    "prefs-controls-narrow",
    "prefs-general-narrow",
    "about",
    "online-not-in-room-narrow",
    "online-not-in-room",
    "filter-none",
    "filter-crtplus",
    "filter-edgesmoothing",
    "filter-dscolour",
    "online-in-room",
    "online-real-1p",
    "online-real-3p",
    "online-connecting",
    "online-connection-lost",
    "online-create-room-dialog",
    "online-password-dialog",
    "online-relay-dialog",
    "console-home-play",
    "console-home-online",
    "console-home-preferences",
    "console-home-quit",
    "console-home-quit-holding",
    "console-prefs-general",
    "console-prefs-audio",
    "console-prefs-video",
    "console-prefs-controls",
    "console-online-rooms",
    "console-online-room",
    "console-online-relays-dialog",
    "console-online-delete-relay-confirm",
    "console-online-create-room",
    "console-online-create-room-error",
    "console-online-password-dialog",
    "console-online-password-error",
]

ONLINE_REFERENCES = {
    "online-not-in-room": "online-not-in-room.png",
    "online-in-room": "online-in-room.png",
    "online-connecting": "online-connecting.png",
    "online-connection-lost": "online-connection-lost.png",
    "online-create-room-dialog": "online-create-room-dialog.png",
    "online-password-dialog": "online-password-dialog.png",
    "online-relay-dialog": "online-relay-dialog.png",
}

# Real-path modal width regression: Relay dialog at the default (514-wide) window
# and narrow/wide viewports, with the Online window open at its clamped size.
MODAL_WIDTH_SCENES = [
    ("online-relay-dialog", "514x822"),
    ("online-relay-dialog", "512x790"),
    ("online-relay-dialog", "1120x800"),
]
MIN_INPUT_WIDTH_1X = 120.0  # px at ui scale 1


def check_modal_widths(exe, outdir):
    failures = []
    for scene, viewport in MODAL_WIDTH_SCENES:
        w, h = map(int, viewport.lower().split("x"))
        name = "{}_{}x{}.png".format(scene, w, h)
        outpath = outdir / name
        env = dict(os.environ)
        env["KQ9E_UI_SCENE"] = scene
        env["KQ9E_UI_SHOT"] = str(outpath)
        env["KQ9E_UI_SCALE"] = "1"
        env["KQ9E_UI_VIEWPORT"] = viewport
        proc = subprocess.run([str(exe)], env=env, capture_output=True, text=True, timeout=120)
        stderr = proc.stderr or ""
        # collect modal item widths (may repeat per frame; keep last-seen per label)
        items = {}
        order = []
        for line in stderr.splitlines():
            m = re.match(r"ui-modal-item:\s+(\S+)\s+w=([0-9.]+)\s+h=([0-9.]+)", line.strip())
            if m:
                label = m.group(1)
                val = (float(m.group(2)), float(m.group(3)))
                if label not in items:
                    order.append(label)
                items[label] = val
        print(f"{scene} @{viewport}: {len(order)} inputs")
        for label in order:
            iw, ih = items[label]
            print(f"  {label}: w={iw:.1f} h={ih:.1f}")
            if iw < MIN_INPUT_WIDTH_1X:
                failures.append(f"{scene}@{viewport} {label} width {iw:.1f} < {MIN_INPUT_WIDTH_1X}")
        if not order:
            failures.append(f"{scene}@{viewport}: no ui-modal-item lines captured")
            # help debug
            for line in stderr.splitlines()[-20:]:
                print("  stderr: " + line)
        if not outpath.is_file():
            failures.append(f"{scene}@{viewport}: screenshot missing {outpath}")
        else:
            print(f"  shot: {outpath}")
    return failures


def check_console_layout(outpath):
    report = Path(str(outpath) + ".layout.txt")
    if not report.is_file():
        return [f"console layout report missing: {report}"]
    values = {}
    floats = {}
    for line in report.read_text(encoding="utf-8", errors="replace").splitlines():
        if "=" in line:
            key, value = line.split("=", 1)
            if key in ("OVERLAP_COUNT", "text_outside_content", "outside_safe"):
                try:
                    values[key] = int(value)
                except ValueError:
                    pass
            if key in ("panel_bottom", "hint_line"):
                try:
                    floats[key] = float(value)
                except ValueError:
                    pass
    missing = {"OVERLAP_COUNT", "text_outside_content", "outside_safe"} - values.keys()
    if missing:
        return [f"console layout report incomplete ({', '.join(sorted(missing))}): {report}"]
    failures = [f"console layout failed: {report} ({key}={value})"
                for key, value in values.items() if value != 0]
    if "panel_bottom" in floats and "hint_line" in floats:
        pb = floats["panel_bottom"]
        hl = floats["hint_line"]
        print(f"  layout: overlaps={values['OVERLAP_COUNT']} text_outside={values['text_outside_content']} "
              f"outside_safe={values['outside_safe']} panel_bottom={pb:.1f} hint_line={hl:.1f}")
        if pb > hl - 1:
            failures.append(f"console setup panel crosses hint divider: {report} "
                            f"(panel_bottom={pb:.1f} hint_line={hl:.1f})")
    else:
        print(f"  layout: overlaps={values['OVERLAP_COUNT']} text_outside={values['text_outside_content']} outside_safe={values['outside_safe']}")
    return failures


def check_game_hint_layout(outpath):
    report = Path(str(outpath) + ".layout.txt")
    if not report.is_file():
        return [f"game hint layout report missing: {report}"]
    rects = {}
    for line in report.read_text(encoding="utf-8", errors="replace").splitlines():
        key, sep, value = line.partition("=")
        if sep and key in ("hint_rect", "toast_rect"):
            try:
                rects[key] = tuple(float(part) for part in value.split(","))
            except ValueError:
                pass
    if set(rects) != {"hint_rect", "toast_rect"} or any(len(rect) != 4 for rect in rects.values()):
        return [f"game hint rectangles missing or invalid: {report}"]
    hint = rects["hint_rect"]
    toast = rects["toast_rect"]
    overlaps = toast[2] > toast[0] and toast[3] > toast[1] and \
        hint[0] < toast[2] and hint[2] > toast[0] and hint[1] < toast[3] and hint[3] > toast[1]
    print(f"  game hint: drawn_rect={hint} toast_rect={toast} overlap={int(overlaps)}")
    return [f"game hint overlaps toast: {report}"] if overlaps else []


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("outdir", nargs="?", default=None, help="output directory for PNGs")
    ap.add_argument("--exe", default=None, help="path to FourSwordsRecomp.exe")
    ap.add_argument("--compare", action="store_true", help="run ui_compare.py after capturing")
    ap.add_argument("--only", choices=SCENES, help="capture one scene only")
    ap.add_argument("--viewport", help="capture at a specific width x height (for example 514x822)")
    ap.add_argument("--pad", choices=("xbox", "playstation", "nintendo", "keyboard"),
                    help="force console footer/controller hints for a scene")
    ap.add_argument("--check-modals", action="store_true",
                    help="capture relay dialog at 514x822/512x790/1120x800 and fail if any input width < 120px")
    args = ap.parse_args()

    root = Path(__file__).resolve().parent.parent
    exe = Path(args.exe) if args.exe else root / "build" / "release" / "kq9e" / "FourSwordsRecomp.exe"
    if not exe.is_file():
        print("exe not found: " + str(exe), file=sys.stderr)
        return 2

    if args.outdir is None:
        import tempfile
        outdir = Path(tempfile.mkdtemp(prefix="uishots-"))
    else:
        outdir = Path(args.outdir)
    outdir.mkdir(parents=True, exist_ok=True)

    if args.check_modals:
        failures = check_modal_widths(exe, outdir)
        if failures:
            print("MODAL WIDTH CHECK FAILED:", file=sys.stderr)
            for f in failures:
                print("  - " + f, file=sys.stderr)
            return 1
        print("MODAL WIDTH CHECK PASSED")
        return 0

    produced = []
    failures = []
    for scene in ([args.only] if args.only else SCENES):
        for scale in ((1,) if args.viewport else (1, 2)):
            name = "{}_scale{}.png".format(scene, scale)
            if args.viewport:
                name = "{}_{}x{}.png".format(scene, *map(int, args.viewport.lower().split("x")))
            outpath = outdir / name
            env = dict(os.environ)
            env["KQ9E_UI_SCENE"] = scene
            env["KQ9E_UI_SHOT"] = str(outpath)
            env["KQ9E_UI_SCALE"] = str(scale)
            if args.pad:
                env["KQ9E_UI_PAD"] = args.pad
            if args.viewport:
                env["KQ9E_UI_VIEWPORT"] = args.viewport
            # keep other env clean
            proc = subprocess.run([str(exe)], env=env, capture_output=True, text=True,
                                  check=False, timeout=120)
            produced.append(str(outpath))
            if scene.startswith("console-home-"):
                if proc.returncode:
                    failures.append(f"{scene}: app exited {proc.returncode}")
                    print((proc.stderr or "")[-2000:], file=sys.stderr)
                failures.extend(check_console_layout(outpath))
            elif scene.startswith("console-online-"):
                if proc.returncode:
                    failures.append(f"{scene}: app exited {proc.returncode}")
                    print((proc.stderr or "")[-2000:], file=sys.stderr)
                failures.extend(check_console_layout(outpath))
            elif scene.startswith("console-prefs-"):
                if proc.returncode:
                    failures.append(f"{scene}: app exited {proc.returncode}")
                    print((proc.stderr or "")[-2000:], file=sys.stderr)
                failures.extend(check_console_layout(outpath))
            elif scene.startswith("game-swap-hint"):
                if proc.returncode:
                    failures.append(f"{scene}: app exited {proc.returncode}")
                    print((proc.stderr or "")[-2000:], file=sys.stderr)
                failures.extend(check_game_hint_layout(outpath))
            elif scene.startswith("setup-console-"):
                if proc.returncode:
                    failures.append(f"{scene}: app exited {proc.returncode}")
                    print((proc.stderr or "")[-2000:], file=sys.stderr)
                failures.extend(check_console_layout(outpath))

    if args.compare:
        compare_script = root / "tools" / "ui_compare.py"
        subprocess.run([sys.executable, "-I", str(compare_script), str(outdir)], check=False)
        from PIL import Image, ImageDraw
        for scene, refname in ONLINE_REFERENCES.items():
            cap_path = outdir / "{}_scale2.png".format(scene)
            # Local-only reference PNGs (untracked); missing refs are skipped.
            ref_path = root / "design" / "png" / refname
            if not cap_path.is_file() or not ref_path.is_file():
                print("missing comparison input: " + str(cap_path if not cap_path.is_file() else ref_path), file=sys.stderr)
                continue
            ref = Image.open(ref_path).convert("RGB")
            cap = Image.open(cap_path).convert("RGB")
            target_w, divider, label_h = 1400, 4, 22
            def resize(im):
                return im.resize((target_w, int(round(im.height * target_w / im.width))), Image.LANCZOS)
            ref, cap = resize(ref), resize(cap)
            height = max(ref.height, cap.height) + label_h
            canvas = Image.new("RGB", (target_w * 2 + divider, height), (0, 0, 0))
            canvas.paste(ref, (0, label_h))
            canvas.paste(cap, (target_w + divider, label_h))
            draw = ImageDraw.Draw(canvas)
            draw.rectangle((target_w, 0, target_w + divider - 1, height - 1), fill=(255, 255, 255))
            draw.text((target_w // 2, 4), "REFERENCE", fill=(255, 255, 255))
            draw.text((target_w + divider + target_w // 2, 4), "ACTUAL", fill=(255, 255, 255))
            canvas.save(outdir / "{}_compare.png".format(scene))

    for p in produced:
        print(p)
    print("output dir: " + str(outdir))
    if failures:
        print("UI LAYOUT CHECK FAILED:", file=sys.stderr)
        for failure in failures:
            print("  - " + failure, file=sys.stderr)
        return 1
    if any(Path(p).stem.startswith("console-home-") for p in produced):
        print("UI LAYOUT CHECK PASSED")
    return 0

if __name__ == "__main__":
    sys.exit(main())

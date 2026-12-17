#!/usr/bin/env python3
"""Generate original PS5 branding art for Four Swords Recomp."""
from __future__ import annotations

import math
import struct
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "ps5" / "branding"
PREVIEW = Path(r"C:\Users\ShabbyPenguin\AppData\Local\Temp\opencode")
W, H = 3840, 2160
GOLD = (231, 213, 149)


# BC7 mode-6 encoder adapted from PokeMMO-Prospero tools/make_branding.py
# (GPL-3.0-or-later; same owner).
def encode_bc7_dds(image_rgb: Image.Image, h: int, w: int) -> bytes:
    rgba = np.asarray(image_rgb.convert("RGBA"), dtype=np.int32)
    blocks = rgba.reshape(h // 4, 4, w // 4, 4, 4).transpose(0, 2, 1, 3, 4).reshape(-1, 16, 4)
    low, high = blocks.min(axis=1), blocks.max(axis=1)
    e0, e1 = low >> 1, high >> 1
    q0, q1 = (e0 << 1).astype(np.float32), (e1 << 1).astype(np.float32)
    axis = q1 - q0
    length = (axis * axis).sum(axis=1)
    t = ((blocks - q0[:, None, :]) * axis[:, None, :]).sum(axis=2) / np.where(length > 0, length, 1)[:, None]
    indices = np.clip(np.rint(t * 15), 0, 15).astype(np.int64)
    swap = indices[:, 0] >= 8
    e0[swap], e1[swap] = e1[swap].copy(), e0[swap].copy()
    indices[swap] = 15 - indices[swap]
    bits = [(np.full(len(blocks), 1 << 6, np.int64), 7)]
    for channel in range(4):
        bits.extend(((e0[:, channel].astype(np.int64), 7), (e1[:, channel].astype(np.int64), 7)))
    bits.extend(((np.zeros(len(blocks), np.int64), 1), (np.zeros(len(blocks), np.int64), 1)))
    bits.extend((indices[:, i], 3 if i == 0 else 4) for i in range(16))
    lo = np.zeros(len(blocks), np.uint64)
    hi = np.zeros(len(blocks), np.uint64)
    offset = 0
    for value, width in bits:
        for b in range(width):
            bit = ((value >> b) & 1).astype(np.uint64)
            pos = offset + b
            if pos < 64:
                lo |= bit << np.uint64(pos)
            else:
                hi |= bit << np.uint64(pos - 64)
        offset += width
    assert offset == 128
    payload = np.stack([lo, hi], axis=1).astype("<u8").tobytes()
    header = b"DDS " + struct.pack("<7I", 124, 0x1 | 0x2 | 0x4 | 0x1000 | 0x80000, h, w, len(payload), 0, 1)
    header += b"\0" * 44 + struct.pack("<2I", 32, 0x4) + b"DX10" + b"\0" * 20
    header += struct.pack("<5I", 0x1000, 0, 0, 0, 0) + struct.pack("<5I", 98, 3, 0, 1, 0)
    return header + payload


def make_background() -> Image.Image:
    y, x = np.mgrid[0:H, 0:W]
    t = np.clip((x / W + y / H) * 0.5, 0, 1)[..., None]
    c0 = np.array([0x23, 0x46, 0x29], dtype=np.float32)
    c1 = np.array([0x10, 0x29, 0x1b], dtype=np.float32)
    rgb = c0 * (1 - t) + c1 * t
    glow = np.exp(-(((x - 2860) / 1450) ** 2 + ((y - 930) / 1050) ** 2) * 1.6)[..., None]
    rgb += glow * np.array([15, 14, 4], dtype=np.float32)
    # Soft pale-gold diagonal band, blended at approximately five percent.
    distance = np.abs((x + y * 0.72) - 2600) / 80
    sweep = np.clip(1 - distance, 0, 1)[..., None] * 0.05
    rgb = rgb * (1 - sweep) + np.array(GOLD, dtype=np.float32) * sweep
    image = Image.fromarray(np.uint8(np.clip(rgb, 0, 255)), "RGB").convert("RGBA")

    overlay = Image.new("RGBA", (W, H))
    d = ImageDraw.Draw(overlay)
    # Fine inset frame and deliberately restrained corner ticks.
    d.rectangle((48, 48, W - 49, H - 49), outline=(*GOLD, 125), width=3)
    for px, py, sx, sy in ((48,48,1,1),(W-49,48,-1,1),(48,H-49,1,-1),(W-49,H-49,-1,-1)):
        d.line((px, py + sy*70, px, py, px + sx*70, py), fill=(*GOLD, 220), width=5)

    from make_icon import emblem_image
    art = emblem_image(1100)
    shadow = Image.new("RGBA", art.size, (0, 0, 0, 0))
    shadow.alpha_composite(art)
    shadow.putalpha(art.getchannel("A").filter(ImageFilter.GaussianBlur(42)).point(lambda a: a * 0.35))
    overlay.alpha_composite(shadow, (2860 - 550 + 22, 930 - 550 + 24))
    overlay.alpha_composite(art, (2860 - 550, 930 - 550))
    image = Image.alpha_composite(image, overlay).convert("RGB")

    title = Image.new("RGBA", (W, H))
    td = ImageDraw.Draw(title)
    font = ImageFont.truetype(str(ROOT / "assets/fonts/KQ9EPagella-Bold.ttf"), 120)
    text = "FOUR SWORDS RECOMP"
    box = td.textbbox((0, 0), text, font=font, stroke_width=0)
    tx = 2860 - (box[2] - box[0]) // 2
    td.text((tx, 1670), text, font=font, fill=(*GOLD, 255))
    td.line((tx + 40, 1645, tx + (box[2]-box[0]) - 40, 1645), fill=(*GOLD, 170), width=3)
    return Image.alpha_composite(image.convert("RGBA"), title).convert("RGB")


def main() -> None:
    OUT.mkdir(parents=True, exist_ok=True)
    PREVIEW.mkdir(parents=True, exist_ok=True)
    import sys
    sys.path.insert(0, str(ROOT / "tools"))
    from make_icon import render
    icon = render(512)
    tile = Image.new("RGBA", icon.size, "#171C26")
    tile.alpha_composite(icon)
    icon_path = OUT / "icon0.png"
    tile.save(icon_path)

    background = make_background()
    dds_path = OUT / "background.dds"
    dds_path.write_bytes(encode_bc7_dds(background, H, W))
    background.resize((1920, 1080), Image.Resampling.LANCZOS).save(PREVIEW / "ps5-background-preview.png")
    tile.save(PREVIEW / "ps5-icon-preview.png")
    for path in (icon_path, dds_path, PREVIEW / "ps5-background-preview.png", PREVIEW / "ps5-icon-preview.png"):
        print(f"wrote {path} ({path.stat().st_size:,} bytes)")


if __name__ == "__main__":
    main()

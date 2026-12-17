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


# BC7 mode-6 encoder. Per-block PCA endpoints with p-bit choice, nearest-
# neighbour indices (non-uniform BC7 weights) and a least-squares refinement
# pass, adapted from the rx_bc7 reference (HookshotBuilder) and the
# PokeMMO-Prospero make_branding.py container format.
_BC7_WEIGHTS = (0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64)


def _bc7_quantize(vec):
    # vec: 4 floats. Returns (q: 4 ints 0..127, p: int 0/1) minimising error,
    # with a single p-bit shared across all channels (mode-6 layout).
    best_err = None
    best_q = None
    best_p = 0
    for pb in (0, 1):
        q = [0, 0, 0, 0]
        err = 0.0
        for c in range(4):
            t = int(round((vec[c] - pb) * 0.5))
            t = max(0, min(127, t))
            q[c] = t
            recon = t * 2 + pb
            err += (vec[c] - recon) ** 2
        if best_err is None or err < best_err:
            best_err = err
            best_q = q
            best_p = pb
    return best_q, best_p


def _bc7_encode_block(px):
    # px: (16, 4) uint8/int. Returns (q0, p0, q1, p1, idx[16]).
    pxf = px.astype(np.float64)
    mean = pxf.mean(axis=0)
    d = pxf - mean
    cov = (d.T @ d) / 16.0
    axis = np.diag(cov).copy()
    for _ in range(8):
        n = cov @ axis
        m = float(np.max(np.abs(n)))
        if m < 1e-6:
            break
        axis = n / m
    ln = float(np.sqrt((axis * axis).sum()))
    tmin = tmax = 0.0
    if ln > 1e-6:
        axis = axis / ln
        ts = d @ axis
        tmin = float(ts.min())
        tmax = float(ts.max())
    e0 = np.clip(mean + axis * tmin, 0.0, 255.0)
    e1 = np.clip(mean + axis * tmax, 0.0, 255.0)
    q0, p0 = _bc7_quantize(e0)
    q1, p1 = _bc7_quantize(e1)
    e0r = [q0[c] * 2 + p0 for c in range(4)]
    e1r = [q1[c] * 2 + p1 for c in range(4)]
    pal = np.zeros((16, 4))
    for k in range(16):
        w = _BC7_WEIGHTS[k]
        for c in range(4):
            pal[k, c] = ((64 - w) * e0r[c] + w * e1r[c] + 32) // 64
    diff = pxf[:, None, :] - pal[None, :, :]
    dist = (diff * diff).sum(axis=2)
    idx = dist.argmin(axis=1).astype(np.int64)
    err = 0
    for i in range(16):
        err += int(((pxf[i] - pal[idx[i]]) ** 2).sum())
    # Also try a plain min/max endpoint candidate. Prefer it when it lowers
    # the worst single-pixel error (helps avoid blocky outliers), tie-break
    # by total squared error.
    lo = pxf.min(axis=0)
    hi = pxf.max(axis=0)
    q0m, p0m = _bc7_quantize(lo)
    q1m, p1m = _bc7_quantize(hi)
    e0mr = [q0m[c] * 2 + p0m for c in range(4)]
    e1mr = [q1m[c] * 2 + p1m for c in range(4)]
    palm = np.zeros((16, 4))
    for k in range(16):
        w = _BC7_WEIGHTS[k]
        for c in range(4):
            palm[k, c] = ((64 - w) * e0mr[c] + w * e1mr[c] + 32) // 64
    diffm = pxf[:, None, :] - palm[None, :, :]
    distm = (diffm * diffm).sum(axis=2)
    idxm = distm.argmin(axis=1).astype(np.int64)
    reconm = palm[idxm]
    maxpx_m = float(np.abs(pxf - reconm).max())
    errm = int(((pxf - reconm) ** 2).sum())
    reconp = pal[idx]
    maxpx_p = float(np.abs(pxf - reconp).max())
    errp = int(((pxf - reconp) ** 2).sum())
    if (maxpx_m < maxpx_p) or (maxpx_m == maxpx_p and errm < errp):
        q0, p0 = list(q0m), p0m
        q1, p1 = list(q1m), p1m
        idx = idxm
        err = errm

    # refinement pass (least squares) if the block is not already tight.
    if err > 64:
        aa = 0.0
        ab = 0.0
        bb = 0.0
        ax = np.zeros(4)
        bx = np.zeros(4)
        for i in range(16):
            b = _BC7_WEIGHTS[idx[i]] / 64.0
            a = 1.0 - b
            aa += a * a
            ab += a * b
            bb += b * b
            ax += a * pxf[i]
            bx += b * pxf[i]
        det = aa * bb - ab * ab
        if abs(det) > 1e-6:
            r0 = (bb * ax - ab * bx) / det
            r1 = (aa * bx - ab * ax) / det
            r0 = np.clip(r0, 0.0, 255.0)
            r1 = np.clip(r1, 0.0, 255.0)
            q0r, p0r = _bc7_quantize(r0)
            q1r, p1r = _bc7_quantize(r1)
            e0rr = [q0r[c] * 2 + p0r for c in range(4)]
            e1rr = [q1r[c] * 2 + p1r for c in range(4)]
            palr = np.zeros((16, 4))
            for k in range(16):
                w = _BC7_WEIGHTS[k]
                for c in range(4):
                    palr[k, c] = ((64 - w) * e0rr[c] + w * e1rr[c] + 32) // 64
            diffr = pxf[:, None, :] - palr[None, :, :]
            distr = (diffr * diffr).sum(axis=2)
            idxr = distr.argmin(axis=1).astype(np.int64)
            errr = 0
            for i in range(16):
                errr += int(((pxf[i] - palr[idxr[i]]) ** 2).sum())
            reconr = palr[idxr]
            maxpx_r = float(np.abs(pxf - reconr).max())
            # current best maxpx
            if idx is idxm:
                cur_max = maxpx_m
            else:
                cur_max = maxpx_p
            # accept refinement only if it helps squared error AND does not worsen max pixel
            if errr < err and maxpx_r <= cur_max + 1e-9:
                q0, p0 = q0r, p0r
                q1, p1 = q1r, p1r
                idx = idxr
                err = errr
    # anchor: index 0 must fit in 3 bits (top bit implicit 0).
    if int(idx[0]) & 8:
        q0, q1 = list(q1), list(q0)
        p0, p1 = p1, p0
        idx = 15 - idx
    return q0, p0, q1, p1, idx



def _bc7_pack(q0, p0, q1, p1, idx) -> bytes:
    w0 = 0
    w1 = 0
    pos = 0

    def put(val, n):
        nonlocal w0, w1, pos
        val = int(val)
        if pos < 64:
            w0 |= val << pos
            if pos + n > 64:
                w1 |= val >> (64 - pos)
        else:
            w1 |= val << (pos - 64)
        pos += n

    put(1 << 6, 7)
    for c in range(4):
        put(int(q0[c]), 7)
        put(int(q1[c]), 7)
    put(int(p0), 1)
    put(int(p1), 1)
    put(int(idx[0]), 3)
    for i in range(1, 16):
        put(int(idx[i]), 4)
    assert pos == 128
    return (w0 | (w1 << 64)).to_bytes(16, 'little')


def encode_bc7_dds(image_rgb: Image.Image, h: int, w: int) -> bytes:
    rgba = np.asarray(image_rgb.convert("RGBA"), dtype=np.int32)
    blocks = rgba.reshape(h // 4, 4, w // 4, 4, 4).transpose(0, 2, 1, 3, 4).reshape(-1, 16, 4)
    num = blocks.shape[0]
    payload = bytearray(num * 16)
    for bi in range(num):
        q0, p0, q1, p1, idx = _bc7_encode_block(blocks[bi])
        payload[bi * 16:(bi + 1) * 16] = _bc7_pack(q0, p0, q1, p1, idx)
    header = b"DDS " + struct.pack("<7I", 124, 0x1 | 0x2 | 0x4 | 0x1000 | 0x80000, h, w, len(payload), 0, 1)
    header += b"\0" * 44 + struct.pack("<2I", 32, 0x4) + b"DX10" + b"\0" * 20
    header += struct.pack("<5I", 0x1000, 0, 0, 0, 0) + struct.pack("<5I", 98, 3, 0, 1, 0)
    return header + bytes(payload)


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

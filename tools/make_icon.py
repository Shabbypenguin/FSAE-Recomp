#!/usr/bin/env python3
"""Generate the FourSwordsRecomp application icon (original art, no Nintendo assets).

Writes:
  kq9e/res/app.ico          multi-size Windows icon (16..256)
  kq9e/res/icon256.png      256x256 PNG (runtime window/taskbar icon source)
"""
from __future__ import annotations

from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
RES = ROOT / "kq9e" / "res"

SIZES = [16, 24, 32, 48, 64, 128, 256]

# Four-crystal compass emblem (16x16 viewBox) from design/preferences-comp.html.
POLYS = [
    ([(8, 1), (11, 6), (8, 8), (5, 6)], "#38a856"),   # north, green
    ([(15, 8), (10, 11), (8, 8), (10, 5)], "#cf443c"),  # east, red
    ([(8, 15), (5, 10), (8, 8), (11, 10)], "#3c78d0"),  # south, blue
    ([(1, 8), (6, 5), (8, 8), (6, 11)], "#8c52c4"),     # west, violet
    ([(8, 6), (10, 8), (8, 10), (6, 8)], "#e2c163"),    # centre, gold
]

BG = "#171C26"
BORDER = "#B89644"


def intersection(subject, clip):
    """Sutherland-Hodgman intersection of two convex polygons."""
    output = subject
    area = sum(
        clip[i][0] * clip[(i + 1) % len(clip)][1]
        - clip[(i + 1) % len(clip)][0] * clip[i][1]
        for i in range(len(clip))
    )
    orientation = 1 if area >= 0 else -1
    for i, a in enumerate(clip):
        b = clip[(i + 1) % len(clip)]
        edge_x, edge_y = b[0] - a[0], b[1] - a[1]

        def side(p):
            return orientation * (edge_x * (p[1] - a[1]) - edge_y * (p[0] - a[0]))

        source, output = output, []
        if not source:
            break
        previous = source[-1]
        for current in source:
            prev_side, cur_side = side(previous), side(current)
            if (prev_side < 0) != (cur_side < 0):
                t = prev_side / (prev_side - cur_side)
                output.append((
                    previous[0] + t * (current[0] - previous[0]),
                    previous[1] + t * (current[1] - previous[1]),
                ))
            if cur_side >= 0:
                output.append(current)
            previous = current
    return output


def emblem_image(size: int) -> Image.Image:
    """Render the transparent crystal emblem with antialiased edges."""
    ss = 4
    emblem = size * 0.8
    scale = emblem * ss / 16.0
    off = (size - emblem) / 2.0 * ss
    img = Image.new("RGBA", (size * ss, size * ss), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)
    scaled_polys = [
        ([(x * scale + off, y * scale + off) for x, y in pts], color)
        for pts, color in POLYS[:4]
    ]
    for points, color in scaled_polys:
        draw.polygon(points, fill=color)
    for winner, loser in ((1, 0), (2, 1), (3, 2), (0, 3)):
        wedge = intersection(scaled_polys[winner][0], scaled_polys[loser][0])
        if wedge:
            draw.polygon(wedge, fill=scaled_polys[winner][1])
    points, color = POLYS[4]
    draw.polygon([(x * scale + off, y * scale + off) for x, y in points], fill=color)
    return img.resize((size, size), Image.LANCZOS)


def render(size: int) -> Image.Image:
    ss = 4
    canvas = size * ss
    img = Image.new("RGBA", (canvas, canvas), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)

    # Thin gold border on a dark rounded square.
    border_px = max(1, int(size * 0.015 + 0.5)) * ss
    radius = int(canvas * 0.18)
    inset = border_px // 2
    draw.rounded_rectangle(
        (inset, inset, canvas - 1 - inset, canvas - 1 - inset),
        radius=radius,
        fill=BG,
        outline=BORDER,
        width=border_px,
    )

    # The emblem is shared with PS5 branding; composite the same antialiased art.
    img.alpha_composite(emblem_image(size).resize((canvas, canvas), Image.Resampling.LANCZOS))

    return img.resize((size, size), Image.LANCZOS)


def write_ico(images: list[Image.Image], path: Path) -> None:
    # Pillow keys the allowed sizes off the base image's dimensions, so use the
    # largest (256) as the base and pass the explicit size list.
    base = images[-1]
    base.save(path, format="ICO", sizes=[(s, s) for s in SIZES], append_images=images)


def write_png(img: Image.Image, path: Path) -> None:
    img.save(path, format="PNG")


def main() -> None:
    RES.mkdir(parents=True, exist_ok=True)
    images = [render(s) for s in SIZES]
    by_size = {img.width: img for img in images}
    write_ico(images, RES / "app.ico")
    write_png(by_size[256], RES / "icon256.png")
    print(f"wrote {RES / 'app.ico'} ({len(images)} sizes)")
    print(f"wrote {RES / 'icon256.png'}")


if __name__ == "__main__":
    main()

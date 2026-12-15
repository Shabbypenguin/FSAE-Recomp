#!/usr/bin/env python3
"""Generate kq9e/res/icon_png.h from kq9e/res/icon256.png.

Embeds the PNG bytes as a C array so the runtime can decode it with
SDL_LoadPNG_IO (no extra dependency, no 1.6 MB raw RGBA header).
Stdlib only.
"""
from __future__ import annotations

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PNG = ROOT / "kq9e" / "res" / "icon256.png"
OUT = ROOT / "kq9e" / "res" / "icon_png.h"


def main() -> None:
    data = PNG.read_bytes()
    # Sanity: PNG signature
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise SystemExit(f"{PNG} is not a PNG")
    with OUT.open("w", newline="\n") as f:
        f.write("// Generated from kq9e/res/icon256.png by tools/make_icon_header.py. Do not hand-edit.\n")
        f.write("#pragma once\n")
        f.write("#include <cstddef>\n")
        f.write("#include <cstdint>\n\n")
        f.write("inline constexpr int kIconWidth = 256;\n")
        f.write("inline constexpr int kIconHeight = 256;\n\n")
        f.write("inline constexpr unsigned char kIconPng[] = {\n")
        for i in range(0, len(data), 16):
            chunk = data[i:i + 16]
            f.write("    " + ", ".join(f"0x{b:02X}" for b in chunk) + ",\n")
        f.write("};\n")
        f.write("inline constexpr size_t kIconPngSize = sizeof(kIconPng);\n")
    print(f"{OUT}: {len(data)} bytes PNG -> {OUT.stat().st_size} bytes header")


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Reproduce the generated/patched sources that CMake configure produces.

Runs with cwd = repo root. Usage: python3 ps5/gen_sources.py --out <DIR>
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def to_crlf_bytes(s: str) -> bytes:
    return s.replace("\n", "\r\n").encode("latin-1")


def read_norm(path: Path) -> str:
    return path.read_bytes().decode("latin-1").replace("\r\n", "\n")


def write_bytes(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def parse_quoted(s: str, i: int, var_values: dict) -> tuple:
    assert i < len(s) and s[i] == '"', f"expected quote at {i}"
    i += 1
    chars = []
    n = len(s)
    while i < n:
        c = s[i]
        if c == "\\":
            if i + 1 < n:
                nxt = s[i + 1]
                if nxt == "n":
                    chars.append("\n"); i += 2; continue
                if nxt == "t":
                    chars.append("\t"); i += 2; continue
                if nxt == "r":
                    chars.append("\r"); i += 2; continue
                if nxt == '"':
                    chars.append('"'); i += 2; continue
                if nxt == "\\":
                    chars.append("\\"); i += 2; continue
                if nxt == ";":
                    chars.append(";"); i += 2; continue
            chars.append(c); i += 1; continue
        if c == '"':
            i += 1
            break
        if c == "$" and i + 1 < n and s[i + 1] == "{":
            j = s.find("}", i)
            name = s[i + 2:j]
            if name in var_values:
                chars.append(var_values[name])
            i = j + 1
            continue
        chars.append(c)
        i += 1
    return "".join(chars), i


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    args = ap.parse_args()
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)

    # ------------------------------------------------------------------ #
    # 1. kq9e_version.h
    # ------------------------------------------------------------------ #
    version_lines = (ROOT / "VERSION").read_text(encoding="latin-1").splitlines()
    version = version_lines[0].strip() if version_lines else ""
    parts = version.split(".")
    while len(parts) < 4:
        parts.append("0")
    dot4 = ".".join(parts[:4])

    git_commit = ""
    if (ROOT / ".git").exists():
        try:
            r = subprocess.run(
                ["git", "rev-parse", "--short", "HEAD"],
                cwd=str(ROOT), capture_output=True, text=True,
            )
            if r.returncode == 0:
                g = r.stdout.strip()
                if g:
                    git_commit = g
        except (OSError, FileNotFoundError):
            pass

    version_h = (
        "#pragma once\n"
        f'#define KQ9E_VERSION_STRING "{version}"\n'
        f'#define KQ9E_VERSION_DOT4 "{dot4}"\n'
        f'#define KQ9E_GIT_COMMIT "{git_commit}"\n'
    )
    write_bytes(out / "kq9e_version.h", to_crlf_bytes(version_h))

    # ------------------------------------------------------------------ #
    # 2. kq9e_assets.cpp  (replicate cmake/EmbedFiles.cmake)
    # ------------------------------------------------------------------ #
    asset_specs = [
        (ROOT / "kq9e" / "config" / "functions.txt", "kq9e/functions.txt"),
        (ROOT / "kq9e" / "config" / "arm7.txt", "kq9e/arm7.txt"),
        (ROOT / "kq9e" / "config" / "labels.txt", "kq9e/labels.txt"),
        (ROOT / "kq9e" / "config" / "hooks.txt", "kq9e/hooks.txt"),
        (ROOT / "kq9e" / "config" / "regions.txt", "kq9e/regions.txt"),
        (ROOT / "kq9e" / "config" / "eu" / "functions.txt", "kq9e/eu/functions.txt"),
        (ROOT / "kq9e" / "config" / "eu" / "arm7.txt", "kq9e/eu/arm7.txt"),
        (ROOT / "kq9e" / "config" / "eu" / "labels.txt", "kq9e/eu/labels.txt"),
        (ROOT / "kq9e" / "config" / "eu" / "hooks.txt", "kq9e/eu/hooks.txt"),
        (ROOT / "kq9e" / "config" / "eu" / "regions.txt", "kq9e/eu/regions.txt"),
        (ROOT / "runtime" / "include" / "ntr" / "recomp.h", "recomp.h"),
    ]
    # TinyCC headers embedded for on-console module recompilation (PS5-only use).
    # Appended after the original 11 assets so existing indices stay stable.
    tcc_inc = ROOT / "third_party" / "tinycc" / "include"
    for p in sorted(tcc_inc.iterdir()):
        if p.is_file():
            asset_specs.append((p, f"tcc/{p.name}"))
    shim_stdint = ROOT / "third_party" / "tinycc" / "shim" / "stdint.h"
    asset_specs.append((shim_stdint, "tcc/stdint.h"))
    # UI fonts embedded for the PS5 package (the title ships only eboot.bin, no fonts/ folder).
    for font_name in ("selawk.ttf", "KQ9EPagella-Bold.ttf", "Inconsolata-Regular.ttf"):
        asset_specs.append((ROOT / "assets" / "fonts" / font_name, f"fonts/{font_name}"))

    out_lines = [
        "// Generated by cmake/EmbedFiles.cmake. Do not edit.",
        '#include "ui_assets.hpp"',
        "",
        "namespace ui {",
        "namespace {",
    ]
    table_lines = []
    for i, (src, rel) in enumerate(asset_specs):
        data = src.read_bytes()
        hexstr = "".join(f"0x{b:02x}," for b in data)
        out_lines.append(f"const unsigned char k{i}[] = {{")
        out_lines.append(f"{hexstr}0}};")
        table_lines.append(f'    {{"{rel}", k{i}, {len(data)}}},')
    out_lines.append("}  // namespace")
    out_lines.append("")
    out_lines.append("const Asset kAssets[] = {")
    out_lines.extend(table_lines)
    out_lines.append("};")
    out_lines.append(f"const size_t kAssetCount = {len(asset_specs)};")
    out_lines.append("")
    out_lines.append("}  // namespace ui")
    assets_cpp = "\n".join(out_lines) + "\n"
    write_bytes(out / "kq9e_assets.cpp", to_crlf_bytes(assets_cpp))

    # ------------------------------------------------------------------ #
    # 3. melonDS patched + gen
    # ------------------------------------------------------------------ #
    cmake_path = ROOT / "third_party" / "CMakeLists.txt"
    cmake_text = cmake_path.read_text(encoding="latin-1").replace("\r\n", "\n")

    MS = ROOT / "third_party" / "melonDS" / "src"

    var_sources = {
        "gpu3d_src": MS / "GPU3D.cpp",
        "gpu3d_gl_src": MS / "GPU3D_OpenGL.cpp",
        "gpu_gl_src": MS / "GPU_OpenGL.cpp",
        "gpu2d_gl_src": MS / "GPU2D_OpenGL.cpp",
        "ndscart_src": MS / "NDSCart.cpp",
        "shader_2DCompositorVS": MS / "OpenGL_shaders" / "2DCompositorVS.glsl",
        "shader_2DCompositorFS": MS / "OpenGL_shaders" / "2DCompositorFS.glsl",
        "shader_2DSpriteVS": MS / "OpenGL_shaders" / "2DSpriteVS.glsl",
        "shader_FinalPassFS": MS / "OpenGL_shaders" / "FinalPassFS.glsl",
        "shader_CaptureFS": MS / "OpenGL_shaders" / "CaptureFS.glsl",
        "shader_3DRenderFS": MS / "OpenGL_shaders" / "3DRenderFS.glsl",
    }
    bases = {v: read_norm(p) for v, p in var_sources.items()}

    stable_uv_body = read_norm(ROOT / "third_party" / "kq9e_stable_uv.inc")
    smooth_tex_body = read_norm(ROOT / "third_party" / "kq9e_smooth_tex.glsl")
    var_values = {
        "kq9e_stable_uv_body": stable_uv_body,
        "kq9e_smooth_tex_body": smooth_tex_body,
    }

    # parse kq9e_patch calls in file order
    calls = []
    search_from = 0
    while True:
        idx = cmake_text.find("kq9e_patch(", search_from)
        if idx == -1:
            break
        depth = 0
        j = idx + len("kq9e_patch")
        while j < len(cmake_text):
            c = cmake_text[j]
            if c == '"':
                j += 1
                while j < len(cmake_text):
                    if cmake_text[j] == "\\":
                        j += 2
                        continue
                    if cmake_text[j] == '"':
                        j += 1
                        break
                    j += 1
                continue
            if c == "(":
                depth += 1
            elif c == ")":
                depth -= 1
                if depth == 0:
                    break
            j += 1
        call_text = cmake_text[idx:j + 1]
        inner = call_text[len("kq9e_patch("):-1]
        k = 0
        n = len(inner)
        while k < n and inner[k].isspace():
            k += 1
        vstart = k
        while k < n and not inner[k].isspace():
            k += 1
        var = inner[vstart:k]
        while k < n and inner[k].isspace():
            k += 1
        fstart = k
        while k < n and not inner[k].isspace():
            k += 1
        filearg = inner[fstart:k]
        while k < n and inner[k].isspace():
            k += 1
        frm, k = parse_quoted(inner, k, var_values)
        while k < n and inner[k].isspace():
            k += 1
        to, k = parse_quoted(inner, k, var_values)
        calls.append((var, filearg, frm, to))
        search_from = j + 1

    for var, filearg, frm, to in calls:
        if var not in bases:
            continue
        content = bases[var]
        cnt = content.count(frm)
        if cnt != 1:
            raise SystemExit(
                f"kq9e_patch: expected 1 occurrence, found {cnt} in {filearg} "
                f"(old={frm[:80]!r})"
            )
        bases[var] = content.replace(frm, to)

    patched_dir = out / "melonds_patched"
    out_rel = {
        "gpu3d_src": "GPU3D.cpp",
        "gpu3d_gl_src": "GPU3D_OpenGL.cpp",
        "gpu_gl_src": "GPU_OpenGL.cpp",
        "gpu2d_gl_src": "GPU2D_OpenGL.cpp",
        "ndscart_src": "NDSCart.cpp",
        "shader_2DCompositorVS": "OpenGL_shaders/2DCompositorVS.glsl",
        "shader_2DCompositorFS": "OpenGL_shaders/2DCompositorFS.glsl",
        "shader_2DSpriteVS": "OpenGL_shaders/2DSpriteVS.glsl",
        "shader_FinalPassFS": "OpenGL_shaders/FinalPassFS.glsl",
        "shader_CaptureFS": "OpenGL_shaders/CaptureFS.glsl",
        "shader_3DRenderFS": "OpenGL_shaders/3DRenderFS.glsl",
    }
    for var, rel in out_rel.items():
        write_bytes(patched_dir / rel, to_crlf_bytes(bases[var]))

    # melonds_gen
    gen_dir = out / "melonds_gen"
    gen_dir.mkdir(parents=True, exist_ok=True)

    # version.h
    template = read_norm(ROOT / "third_party" / "melonDS" / "src" / "version.h.in")
    template = template.replace("${melonDS_HOMEPAGE_URL}", "https://melonds.kuribo64.net")
    template = template.replace("${melonDS_VERSION}", "1.1")
    template = template.replace("${MELONDS_VERSION_SUFFIX}", "-kq9e")
    template = re.sub(r"\$\{[^}]*\}", "", template)
    write_bytes(gen_dir / "version.h", to_crlf_bytes(template))

    # shader list from CMake
    m = re.search(r"set\(MELONDS_SHADERS\s+(.*?)\)", cmake_text, re.S)
    shader_names = m.group(1).split() if m else []

    patched_names = {
        "2DCompositorVS", "2DCompositorFS", "2DSpriteVS",
        "FinalPassFS", "CaptureFS", "3DRenderFS",
    }

    shader_gen_dir = gen_dir / "OpenGL_shaders"
    shader_gen_dir.mkdir(parents=True, exist_ok=True)
    for name in shader_names:
        if name in patched_names:
            src_text = bases["shader_" + name]
        else:
            src_text = read_norm(MS / "OpenGL_shaders" / f"{name}.glsl")
        content = f'const char* k{name} = R"({src_text})";\n'
        write_bytes(shader_gen_dir / f"{name}.h", to_crlf_bytes(content))

    print(f"Generated into {out}")


if __name__ == "__main__":
    main()
    sys.exit(0)

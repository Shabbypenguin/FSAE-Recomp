#!/bin/sh
# Compiles the screen filters to SPIR-V and embeds them as headers (committed: builds need no shader compiler).
# Needs glslang (glslang-tools) and python3. Run after editing a .frag or common.glsl.
set -e
cd "$(dirname "$0")"
for f in sharp smooth crt scanlines lcdgrid handheld lcdhandheld crtplus edgesmoothing dscolour; do
    glslangValidator -V --target-env vulkan1.0 -o "$f.spv" "$f.frag" >/dev/null 2>&1 || glslang -V --target-env vulkan1.0 -o "$f.spv" "$f.frag" >/dev/null
    python3 embed.py "kShader_$f" "$f.spv" > "$f.spv.h"
    rm "$f.spv"
done
# The same filters as GLSL 330 core for the PS5 shim's GL renderer (screen_filter_glsl.h, also committed).
python3 build_gl.py
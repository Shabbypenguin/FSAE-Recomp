#version 450
#extension GL_GOOGLE_include_directive : require
// Sharp bilinear: each source pixel stays a solid block, only the one-pixel seams between blocks are blended, so
// pixels look the same size at any window size (no uneven nearest-neighbour columns, no bilinear blur).
// The texture is sampled with linear filtering here.
#include "common.glsl"

void main() {
    vec2 pos = v_uv * P.src.xy;
    vec2 scale = max(floor(P.dst.xy * P.src.zw), vec2(1.0));
    vec2 region = 0.5 - 0.5 / scale;
    vec2 d = fract(pos) - 0.5;
    vec2 f = (d - clamp(d, -region, region)) * scale + 0.5;
    vec2 uv = (floor(pos) + f) * P.src.zw;
    o_color = vec4(texture(u_texture, uv).rgb, 1.0) * v_color;
}

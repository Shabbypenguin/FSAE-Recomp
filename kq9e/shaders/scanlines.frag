#version 450
#extension GL_GOOGLE_include_directive : require
// Scanlines (240p): clean horizontal scanlines per source pixel row, no phosphor bloom. Strength controls line darkness.
// Samples like the sharp-bilinear path (linear filtering, same uv reconstruction) so pixels stay the same size.
#include "common.glsl"

void main() {
    vec2 pos = v_uv * P.src.xy;
    vec2 scale = max(floor(P.dst.xy * P.src.zw), vec2(1.0));
    vec2 region = 0.5 - 0.5 / scale;
    vec2 d = fract(pos) - 0.5;
    vec2 f = (d - clamp(d, -region, region)) * scale + 0.5;
    vec2 uv = (floor(pos) + f) * P.src.zw;
    vec3 color = texture(u_texture, uv).rgb;
    float strength = P.opts.x;
    if (strength <= 0.0) {
        o_color = vec4(texture(u_texture, v_uv).rgb, 1.0) * v_color;
        return;
    }
    float scale_y = P.dst.y * P.src.w;
    float factor = mix(1.0, integrated_scanline(pos.y, scale_y), strength);
    o_color = vec4(color * factor, 1.0) * v_color;
}

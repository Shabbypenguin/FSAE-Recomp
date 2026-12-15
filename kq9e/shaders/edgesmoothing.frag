#version 450
#extension GL_GOOGLE_include_directive : require
// Edge Smoothing: a single-pass, edge-aware upscale for pixel art. Inspired by the family of
// Scale2x/EPX and xBR-style algorithms (independent implementation, no copied shader code).
// For each output pixel the nearest source texel is chosen, then diagonal edges in the 3x3
// neighbourhood are detected and the corner texels are blended along them.
#include "common.glsl"

vec3 eq(vec3 a, vec3 b) { return step(abs(a - b), vec3(0.08)); }

void main() {
    float strength = P.opts.x;
    vec2 pos = v_uv * P.src.xy;
    ivec2 ic = ivec2(floor(pos));
    // 3x3 neighbourhood (clamped by texel())
    vec3 a = texel(ic + ivec2(-1, -1)), b = texel(ic + ivec2(0, -1)), c = texel(ic + ivec2(1, -1));
    vec3 d = texel(ic + ivec2(-1, 0)),  e = texel(ic),                    f = texel(ic + ivec2(1, 0));
    vec3 g = texel(ic + ivec2(-1, 1)),  h = texel(ic + ivec2(0, 1)),     i = texel(ic + ivec2(1, 1));

    vec3 col = e;
    // EPX-style diagonal smoothing: if a diagonal neighbour equals the centre's two orthogonal
    // neighbours but differs from the centre, blend toward it.
    if (all(equal(eq(a, d), vec3(1.0))) && all(equal(eq(a, b), vec3(1.0))) && !all(equal(eq(a, e), vec3(1.0)))) {
        col = mix(col, a, 0.5 * strength);
    }
    if (all(equal(eq(c, b), vec3(1.0))) && all(equal(eq(c, f), vec3(1.0))) && !all(equal(eq(c, e), vec3(1.0)))) {
        col = mix(col, c, 0.5 * strength);
    }
    if (all(equal(eq(g, d), vec3(1.0))) && all(equal(eq(g, h), vec3(1.0))) && !all(equal(eq(g, e), vec3(1.0)))) {
        col = mix(col, g, 0.5 * strength);
    }
    if (all(equal(eq(i, f), vec3(1.0))) && all(equal(eq(i, h), vec3(1.0))) && !all(equal(eq(i, e), vec3(1.0)))) {
        col = mix(col, i, 0.5 * strength);
    }
    // mild bilinear softening toward the output pixel's fractional position
    vec2 fr = fract(pos);
    vec3 bilin = mix(mix(e, f, fr.x), mix(d, texel(ic + ivec2(1,1)), fr.x), fr.y);
    col = mix(col, bilin, (1.0 - strength) * 0.25);

    o_color = vec4(clamp(col, 0.0, 1.0), 1.0) * v_color;
}
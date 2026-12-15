#version 450
#extension GL_GOOGLE_include_directive : require
// LCD Grid (DSi Subpixel): subpixel RGB stripes anchored to the source pixel, plus one-output-pixel gaps.
// Strength controls grid visibility; brightness is roughly preserved. Samples like the sharp-bilinear path.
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

    // subpixel RGB stripes anchored to the SOURCE pixel (fract(pos.x) thirds)
    float t = fract(pos.x);
    float w = 0.04;
    float bR = 1.0 - smoothstep(1.0 / 3.0 - w, 1.0 / 3.0 + w, t);
    float bG = smoothstep(1.0 / 3.0 - w, 1.0 / 3.0 + w, t)
             * (1.0 - smoothstep(2.0 / 3.0 - w, 2.0 / 3.0 + w, t));
    float bB = smoothstep(2.0 / 3.0 - w, 2.0 / 3.0 + w, t);
    // raw 0.95 (low) / 1.10 (stripe), normalised so per-channel average ~1.0
    vec3 weights = vec3(0.95 + 0.15 * bR,
                        0.95 + 0.15 * bG,
                        0.95 + 0.15 * bB);
    // fade stripes out at low scale to avoid aliasing
    float stripeMix = smoothstep(2.0, 4.0, scale.x);
    vec3 sub = mix(vec3(1.0), weights, stripeMix);

    // gaps: one output pixel wide, along the right + bottom edge of each source pixel
    float minScale = min(scale.x, scale.y);
    float scale_y = P.dst.y * P.src.w;
    float gw = min(1.0 / max(scale_y, 1.0), 0.15);
    float gapFade = smoothstep(1.0, 2.0, minScale);
    float ex = smoothstep(0.0, gw, 1.0 - fract(pos.x));
    float ey = integrated_row_gap(pos.y, scale_y, gw);
    float gap = ex * ey;

    float gap_fraction = 2.0 * gw - gw * gw;
    float depth = strength * gapFade;
    // gap multiplier stays in [0.78, 1.0] so gaps never go fully black
    float gapMul = mix(0.78, 1.0, gap);
    float denom = max(1.0 - gap_fraction * 0.22 * depth, 0.5);

    vec3 masked = color * sub * mix(1.0, gapMul, gapFade);
    vec3 outc = mix(color, masked, strength);
    // analytical brightness compensation for gap darkening
    outc *= 1.0 / denom;
    o_color = vec4(clamp(outc, 0.0, 1.0), 1.0) * v_color;
}

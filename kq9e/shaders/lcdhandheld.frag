#version 450
#extension GL_GOOGLE_include_directive : require
// LCD Grid + Handheld Color: handheld color curve, then the DSi subpixel grid.
// Samples like the sharp-bilinear path.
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

    // handheld color curve (full effect; strength applied in final blend)
    vec3 gray = vec3(dot(color, vec3(0.299, 0.587, 0.114)));
    vec3 washed = mix(gray, color, 0.55);
    washed = pow(clamp(washed, 0.0, 1.0), vec3(1.15));
    washed.r *= 1.06;
    washed.b *= 0.92;
    vec3 c = washed;

    // subpixel RGB stripes anchored to the SOURCE pixel (fract(pos.x) thirds)
    float t = fract(pos.x);
    float w = 0.04;
    float bR = 1.0 - smoothstep(1.0 / 3.0 - w, 1.0 / 3.0 + w, t);
    float bG = smoothstep(1.0 / 3.0 - w, 1.0 / 3.0 + w, t)
             * (1.0 - smoothstep(2.0 / 3.0 - w, 2.0 / 3.0 + w, t));
    float bB = smoothstep(2.0 / 3.0 - w, 2.0 / 3.0 + w, t);
    vec3 weights = vec3(0.95 + 0.15 * bR,
                        0.95 + 0.15 * bG,
                        0.95 + 0.15 * bB);
    float stripeMix = smoothstep(2.0, 4.0, scale.x);
    vec3 sub = mix(vec3(1.0), weights, stripeMix);

    // gaps: one output pixel wide, along the right + bottom edge of each source pixel
    float minScale = min(scale.x, scale.y);
    float gw = min(1.0 / minScale, 0.15);
    float gapFade = smoothstep(1.0, 2.0, minScale);
    float ex = smoothstep(0.0, gw, 1.0 - fract(pos.x));
    float ey = smoothstep(0.0, gw, 1.0 - fract(pos.y));
    float gap = ex * ey;

    float gap_fraction = 2.0 * gw - gw * gw;
    float depth = strength * gapFade;
    float gapMul = mix(0.78, 1.0, gap);
    float denom = max(1.0 - gap_fraction * 0.22 * depth, 0.5);

    vec3 masked = c * sub * mix(1.0, gapMul, gapFade);
    vec3 outc = mix(color, masked, strength);
    outc *= 1.0 / denom;
    o_color = vec4(clamp(outc, 0.0, 1.0), 1.0) * v_color;
}

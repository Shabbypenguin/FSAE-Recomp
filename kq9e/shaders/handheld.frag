#version 450
#extension GL_GOOGLE_include_directive : require
// Handheld Color (GBA LUT): tames sRGB oversaturation to the washed, warm gamma of early-2000s handheld LCDs.
// A simple gamma and channel-mix curve (no 3D LUT); strength blends from original to curve.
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

    vec3 gray = vec3(dot(color, vec3(0.299, 0.587, 0.114)));
    vec3 washed = mix(gray, color, 0.55);     // desaturate
    washed = pow(clamp(washed, 0.0, 1.0), vec3(1.15));  // gamma
    washed.r *= 1.06;                          // warm
    washed.b *= 0.92;
    vec3 outc = mix(color, washed, strength);
    o_color = vec4(clamp(outc, 0.0, 1.0), 1.0) * v_color;
}

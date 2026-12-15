#version 450
#extension GL_GOOGLE_include_directive : require
// DS Colour: approximates the original DS/DSi LCD look (lifted blacks, lower contrast, cool
// washed gamma, desaturated-then-tinted primaries, blue-ish whitepoint). Original implementation.
#include "common.glsl"

void main() {
    float strength = P.opts.x;
    vec2 pos = v_uv * P.src.xy;
    vec3 c = texel(ivec2(floor(pos)));
    // lifted blacks + reduced contrast
    vec3 graded = c * 0.85 + 0.06;
    // desaturate
    float luma = dot(graded, vec3(0.299, 0.587, 0.114));
    graded = mix(graded, vec3(luma), 0.35);
    // cool tint / blue whitepoint
    graded *= vec3(0.92, 0.95, 1.08);
    // mild gamma lift
    graded = pow(clamp(graded, 0.0, 1.0), vec3(0.9));
    vec3 outc = mix(c, graded, strength);
    o_color = vec4(clamp(outc, 0.0, 1.0), 1.0) * v_color;
}
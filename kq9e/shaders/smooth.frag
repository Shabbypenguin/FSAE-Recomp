#version 450
#extension GL_GOOGLE_include_directive : require
// Smooth edges: an edge-directed upscaler in the spirit of xBR level 1. Each output pixel looks at the source pixel
// it falls in and the neighbours toward its corner; where the two side neighbours match each other and differ from
// the pixel (a stair-step on a diagonal edge), the corner beyond the diagonal takes their colour, with a soft edge.
// Flat areas and straight edges stay exactly as drawn.
#include "common.glsl"

float diff(vec3 a, vec3 b) {  // perceptual-ish distance (YUV weights)
    vec3 d = a - b;
    float y = dot(d, vec3(0.299, 0.587, 0.114));
    float u = dot(d, vec3(-0.169, -0.331, 0.5));
    float v = dot(d, vec3(0.5, -0.419, -0.081));
    return abs(y) * 48.0 + abs(u) * 7.0 + abs(v) * 6.0;
}
bool same(vec3 a, vec3 b) { return diff(a, b) < 1.0; }

void main() {
    vec2 pos = v_uv * P.src.xy;
    ivec2 ip = ivec2(floor(pos));
    vec2 fp = fract(pos);
    ivec2 dir = ivec2(fp.x < 0.5 ? -1 : 1, fp.y < 0.5 ? -1 : 1);

    vec3 e = texel(ip);
    vec3 h = texel(ip + ivec2(dir.x, 0));   // side neighbour (horizontal)
    vec3 v = texel(ip + ivec2(0, dir.y));   // side neighbour (vertical)
    vec3 c = texel(ip + dir);               // corner
    vec3 ho = texel(ip - ivec2(dir.x, 0));  // the opposite sides
    vec3 vo = texel(ip - ivec2(0, dir.y));

    vec3 color = e;
    if (same(h, v) && !same(e, h) && (!same(h, ho) || !same(v, vo) || same(c, h))) {
        // distance toward the corner along the diagonal: 0 at the centre, 1 on the diagonal through the side midpoints
        vec2 q = abs(fp - 0.5) * 2.0;
        float d = q.x + q.y;
        float aa = max(fwidth(d), 0.02) * 0.75;
        float w = smoothstep(1.0 - aa, 1.0 + aa, d) * P.opts.x;
        color = mix(e, h, w);
    }
    o_color = vec4(color, 1.0) * v_color;
}

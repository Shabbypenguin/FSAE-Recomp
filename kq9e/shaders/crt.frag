#version 450
#extension GL_GOOGLE_include_directive : require
// CRT: each source line is drawn as a bright beam that fades toward the gap between lines (scanlines), colours bleed
// slightly sideways, and an aperture-grille mask (red, green, blue columns) runs across at the window's pixel size.
// Brightness is compensated so the picture keeps about its overall level. Works in linear light (gamma 2.2).
#include "common.glsl"

vec3 lin(vec3 c) { return pow(c, vec3(2.2)); }

void main() {
    vec2 pos = v_uv * P.src.xy;
    float strength = P.opts.x;  // 0: plain, 1: full effect
    if (strength <= 0.0) {
        o_color = vec4(texture(u_texture, v_uv).rgb, 1.0) * v_color;
        return;
    }
    // horizontally: a soft blend of the two nearest pixels (a little sharper than linear)
    float x = pos.x - 0.5;
    float fx = fract(x);
    fx = smoothstep(0.0, 1.0, fx);
    int ix = int(floor(x));
    int iy = int(floor(pos.y));
    float fy = fract(pos.y) - 0.5;  // -0.5..0.5 across the line
    // this line and the nearer neighbour line, each as a gaussian beam
    int ny = fy < 0.0 ? iy - 1 : iy + 1;
    vec3 a = mix(lin(texel(ivec2(ix, iy))), lin(texel(ivec2(ix + 1, iy))), fx);
    vec3 b = mix(lin(texel(ivec2(ix, ny))), lin(texel(ivec2(ix + 1, ny))), fx);
    // brighter colours make wider beams (as on a real tube)
    vec3 wa = mix(vec3(0.30), vec3(0.45), sqrt(a));
    vec3 wb = mix(vec3(0.30), vec3(0.45), sqrt(b));
    vec3 beam = a * exp(-0.5 * (fy * fy) / (wa * wa)) + b * exp(-0.5 * ((1.0 - abs(fy)) * (1.0 - abs(fy))) / (wb * wb));
    beam *= 1.25;  // the beams' average over a line is about 0.8
    // Integrate the scanline factor over each output pixel's source-space vertical footprint.
    beam *= mix(1.0, integrated_scanline(pos.y, P.dst.y * P.src.w), strength);
    // aperture grille: every three window pixels a red, a green and a blue column (only at 3x size and up)
    vec3 mask = vec3(1.0);
    if (P.dst.x * P.src.z >= 3.0) {
        int col = int(mod(gl_FragCoord.x, 3.0));
        mask = col == 0 ? vec3(1.0, 0.7, 0.7) : col == 1 ? vec3(0.7, 1.0, 0.7) : vec3(0.7, 0.7, 1.0);
        beam *= 1.2;
    }
    vec3 plain = lin(texel(ivec2(floor(pos))));
    vec3 c = mix(plain, beam * mask, strength);
    o_color = vec4(pow(clamp(c, 0.0, 1.0), vec3(1.0 / 2.2)), 1.0) * v_color;
}

#version 450
#extension GL_GOOGLE_include_directive : require
// CRT Plus: curved tube, phosphor mask, scanline beams, soft bloom, vignette. One pass.
#include "common.glsl"

vec3 lin(vec3 c) { return pow(c, vec3(2.2)); }
vec3 srgb(vec3 c) { return pow(clamp(c, 0.0, 1.0), vec3(1.0 / 2.2)); }

void main() {
    float strength = P.opts.x;
    if (strength <= 0.0) {
        o_color = vec4(texture(u_texture, v_uv).rgb, 1.0) * v_color;
        return;
    }
    vec2 uv = v_uv;
    vec2 cc = uv * 2.0 - 1.0;
    float r2 = dot(cc, cc);
    cc *= 1.0 + 0.10 * strength * r2;
    uv = cc * 0.5 + 0.5;
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) { o_color = vec4(0,0,0,1) * v_color; return; }

    vec2 pos = uv * P.src.xy;
    ivec2 ip = ivec2(floor(pos));
    vec3 plain = lin(texel(ip));

    // Integrate the scanline factor over each output pixel's source-space vertical footprint.
    float scan = mix(1.0, integrated_scanline(pos.y, P.dst.y * P.src.w), strength);

    vec3 mask = vec3(1.0);
    if (P.dst.x * P.src.z >= 2.0) {
        int col = int(mod(gl_FragCoord.x, 3.0));
        mask = col == 0 ? vec3(1.15, 0.8, 0.8) : col == 1 ? vec3(0.8, 1.15, 0.8) : vec3(0.8, 0.8, 1.15);
        mask = mix(vec3(1.0), mask, strength);
    }

    vec3 bloom = vec3(0.0);
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++)
            bloom += lin(texel(ip + ivec2(dx, dy)));
    bloom /= 9.0;
    bloom = smoothstep(0.3, 0.8, bloom) * bloom * 0.4 * strength;

    vec3 c = plain * scan * mask + bloom;
    c *= 1.0 - 0.35 * strength * r2;

    o_color = vec4(srgb(clamp(c, 0.0, 1.0)), 1.0) * v_color;
}

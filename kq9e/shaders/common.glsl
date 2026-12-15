// Shared by the screen filters (SDL_GPURenderState fragment shaders for SDL's GPU renderer). SDL's vertex shader
// passes the vertex colour at location 0 and the texture coordinate at location 1; fragment textures are in set 2 and
// fragment uniforms in set 3 (SDL_CreateGPUShader).
layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 2, binding = 0) uniform sampler2D u_texture;
layout(set = 3, binding = 0) uniform Params {
    vec4 src;   // screen size in pixels (w, h), and 1/w, 1/h
    vec4 dst;   // size drawn on the window in pixels (w, h), and 1/w, 1/h
    vec4 opts;  // x: filter strength (0..1), y, z, w: per filter
} P;

vec3 texel(ivec2 p) {
    return texelFetch(u_texture, clamp(p, ivec2(0), ivec2(P.src.xy) - 1), 0).rgb;
}

// Average a thin lower-half scanline over one output pixel's vertical source-space footprint.
float integrated_scanline(float source_y, float scale_y) {
    float footprint = 1.0 / max(scale_y, 0.0001);
    float line = 0.0;
    for (int tap = 0; tap < 8; tap++) {
        float offset = ((float(tap) + 0.5) / 8.0 - 0.5) * footprint;
        float phase = fract(source_y + offset);
        float dark = 1.0 - smoothstep(0.16, 0.18, abs(phase - 0.75));
        line += 1.0 - 0.30 * dark;
    }
    return line / 8.0;
}

// Average LCD Grid's bottom-edge row gap over the same destination-pixel footprint.
float integrated_row_gap(float source_y, float scale_y, float gap_width) {
    float footprint = 1.0 / max(scale_y, 0.0001);
    float gap = 0.0;
    for (int tap = 0; tap < 8; tap++) {
        float offset = ((float(tap) + 0.5) / 8.0 - 0.5) * footprint;
        float phase = fract(source_y + offset);
        gap += smoothstep(0.0, gap_width, 1.0 - phase);
    }
    return gap / 8.0;
}

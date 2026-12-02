#version 450
// Grease Pencil fragments: the coverage of gp_fragment_coverage (gpencil_gpu.c) and the layer's opacity and tint (or the
// onion ghost's). Straight into the window (the direct path) the linear color is written as sRGB (the window's format is
// UNORM); into a view's layer target it is premultiplied linear, plus the true depth in the second attachment.

layout(push_constant) uniform GpPush {
    mat4 mvp;
    vec4 eye;
    vec4 tint;
    vec2 viewport;
    float opacity;
    float min_px;
    uint flags;
    uint pad0;
    vec2 pad1;
} pc;

layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_across_along;
layout(location = 2) in float v_half_px;
layout(location = 3) in float v_fade;
layout(location = 4) flat in float v_softness;
layout(location = 5) flat in uint v_round;

layout(location = 6) in vec2 v_zw;

layout(location = 0) out vec4 out_color;
layout(location = 1) out float out_z; // the layer pass only

const uint PUSH_LAYER = 2u, PUSH_EDGES = 4u, PUSH_FRONT = 8u, PUSH_SELECT = 16u; // GPPUSH_*
const float INTERIOR = 0.998;                // GP_GPU_INTERIOR

float coverage(float across, float along, float half_px, float softness, bool round_cap) {
    if (half_px <= 0.0) return 1.0;
    float d = round_cap ? sqrt(across * across + along * along) : abs(across);
    float c = clamp(0.5 + (1.0 - d) * half_px, 0.0, 1.0);
    if (softness > 0.0) {
        float t = clamp((1.0 - d) / softness, 0.0, 1.0);
        c = min(c, t * t * (3.0 - 2.0 * t));
    }
    return c;
}

vec3 srgb(vec3 c) {
    c = max(c, vec3(0.0));
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
}

void main() {
    out_z = 0.0;
    if ((pc.flags & PUSH_SELECT) != 0u) { // Edit Mode's highlight: the pushed color, hard edged, into the window
        float line = coverage(v_across_along.x, v_across_along.y, v_half_px, 0.0, v_round != 0u) * pc.opacity;
        if (line <= 0.002) discard;
        out_color = vec4(srgb(pc.tint.rgb), line);
        return;
    }
    float cov = coverage(v_across_along.x, v_across_along.y, v_half_px, v_softness, v_round != 0u);
    float a = min(v_color.a * pc.opacity * v_fade * cov, 1.0);
    if (a <= 0.002) discard; // before the depth write: an empty fragment never keeps the stroke's place
    vec3 color = mix(v_color.rgb, pc.tint.rgb, pc.tint.a);
    if ((pc.flags & PUSH_LAYER) == 0u) {
        out_color = vec4(srgb(color), a);
        return;
    }
    // each block is drawn twice: fills and the lines' interiors, then the lines' edges
    bool fill = v_half_px <= 0.0;
    bool inside = !fill && cov >= INTERIOR;
    if ((pc.flags & PUSH_EDGES) != 0u ? (fill || inside) : (!fill && !inside)) discard;
    float z = v_zw.x / v_zw.y;
    if (z < 0.0 || z > 1.0) discard; // the near and far clip the band depth replaced
    out_z = (pc.flags & PUSH_FRONT) != 0u ? 0.0 : z; // In Front: the composite passes the scene's depth
    out_color = vec4(color * a, a);
}

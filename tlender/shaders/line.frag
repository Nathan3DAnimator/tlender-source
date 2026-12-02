#version 450

layout(location = 0) in vec4 v_col;
layout(location = 1) in vec3 v_pos;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 color;
    vec4 cam_fade;
    vec4 params;
} pc;

layout(location = 0) out vec4 out_color;

void main() {
    vec4 c = v_col;
    if (pc.cam_fade.w > 0.0) {
        float d = distance(v_pos, pc.cam_fade.xyz);
        c.a *= 1.0 - smoothstep(pc.cam_fade.w * 0.35, pc.cam_fade.w, d);
    }
    // params.w: dashes along the object-space Y of a unit segment (relationship lines)
    if (pc.params.w > 0.0 && fract(v_pos.y * pc.params.w) > 0.5) discard;
    if (c.a <= 0.002) discard;
    out_color = c;
}

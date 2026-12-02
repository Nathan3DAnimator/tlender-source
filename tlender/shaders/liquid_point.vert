#version 450
// The liquid's particles in the viewport (src/renderer_liquid.c): round points sized in metres, coloured on the CPU.
layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec4 in_col;

// params.x: point size in pixels at distance 1 (perspective) or in pixels (orthographic, params.y 1); z, w: min, max px
layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 color;
    vec4 cam_fade;
    vec4 params;
} pc;

layout(location = 0) out vec4 v_col;

void main() {
    gl_Position = pc.mvp * vec4(in_pos, 1.0);
    float px = pc.params.y > 0.5 ? pc.params.x : pc.params.x / max(gl_Position.w, 1e-4);
    gl_PointSize = clamp(px, pc.params.z, pc.params.w);
    v_col = in_col * pc.color;
}

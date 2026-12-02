#version 450

// Edit Mode overlay: vertex positions with their selection flag (edges, points, face dots).
layout(location = 0) in vec3 in_pos;
layout(location = 1) in uint in_sel;

// color: selected, cam_fade: unselected (the LinePush layout of line.vert), params as line.vert.
layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 color;
    vec4 cam_fade;
    vec4 params;
} pc;

layout(location = 0) out float v_sel;

void main() {
    gl_Position = pc.mvp * vec4(in_pos, 1.0);
    gl_Position.z -= pc.params.x * (gl_Position.w - gl_Position.z) + pc.params.y * gl_Position.w;
    gl_PointSize = max(pc.params.z, 1.0);
    v_sel = float(in_sel & 1u);
    if ((in_sel & 2u) != 0u) gl_Position = vec4(0.0, 0.0, -2.0, 1.0); // hidden (Edit Mode's H): clipped away

}

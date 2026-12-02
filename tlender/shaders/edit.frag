#version 450

// An edge is selected when both its vertices are: then the flag is 1 all along it (any other edge goes below 1
// somewhere, and is drawn unselected).
layout(location = 0) in float v_sel;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 color;
    vec4 cam_fade;
    vec4 params;
} pc;

layout(location = 0) out vec4 out_color;

void main() {
    out_color = v_sel > 0.99995 ? pc.color : pc.cam_fade;
}

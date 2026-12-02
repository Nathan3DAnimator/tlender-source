#version 450

// Sculpt Mode: the session's leaves (sculpt.h), one vertex per (vertex, face set) of the leaf: the position, the
// normal, the face set tint (rgb) with the mask (a, already scaled by the overlay's opacity) and the flat flag.
layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_nrm;
layout(location = 2) in vec4 in_col;
layout(location = 3) in vec4 in_extra;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 n0;
    vec4 n1;
    vec4 n2;
    vec4 color;
} pc;

layout(location = 0) out vec3 v_nrm;
layout(location = 1) out vec4 v_col;
layout(location = 2) out vec3 v_pos;
layout(location = 3) flat out float v_flat;

void main() {
    gl_Position = pc.mvp * vec4(in_pos, 1.0);
    mat3 nm = mat3(pc.n0.xyz, pc.n1.xyz, pc.n2.xyz);
    v_nrm = nm * in_nrm;
    v_pos = nm * in_pos; // only for the flat faces' derivatives (the normal matrix keeps their orientation)
    v_col = in_col;
    v_flat = in_extra.x;
}

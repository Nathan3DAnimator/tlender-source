#version 450

// Texture / UV Grid shading: the mesh shader with a UV per corner.
layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_nrm;
layout(location = 2) in vec2 in_uv;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 n0;
    vec4 n1;
    vec4 n2;
    vec4 color;
} pc;

layout(location = 0) out vec3 v_nrm;
layout(location = 1) out vec2 v_uv;

invariant gl_Position; // as mesh.vert: the same depth as the outline and effects passes

void main() {
    gl_Position = pc.mvp * vec4(in_pos, 1.0);
    v_nrm = mat3(pc.n0.xyz, pc.n1.xyz, pc.n2.xyz) * in_nrm;
    v_uv = in_uv;
}

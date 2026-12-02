#version 450

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_nrm;

// n0..n2: columns of the normal matrix; their .w holds the world-space light direction.
// color.a: sign of the model matrix determinant (mirrored objects flip face winding).
layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 n0;
    vec4 n1;
    vec4 n2;
    vec4 color;
} pc;

layout(location = 0) out vec3 v_nrm;

// The same depth in every pass that draws a mesh (the outline and the effects compare them).
invariant gl_Position;

void main() {
    gl_Position = pc.mvp * vec4(in_pos, 1.0);
    v_nrm = mat3(pc.n0.xyz, pc.n1.xyz, pc.n2.xyz) * in_nrm;
}

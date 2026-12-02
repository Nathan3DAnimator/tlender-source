#version 450
// The reduced proxy of a deformed mesh while animating: positions only (the GPU skinning's), flat shaded in proxy.frag.

layout(location = 0) in vec3 in_pos;

// As mesh.vert: n0..n2 the normal matrix (.w the light direction), color.a the mirror sign.
layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 n0;
    vec4 n1;
    vec4 n2;
    vec4 color;
} pc;

layout(location = 0) out vec3 v_pos;

void main() {
    gl_Position = pc.mvp * vec4(in_pos, 1.0);
    v_pos = mat3(pc.n0.xyz, pc.n1.xyz, pc.n2.xyz) * in_pos; // the normals' space, where the light is
}

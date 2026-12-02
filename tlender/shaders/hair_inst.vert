#version 450
// Objects scattered by a hair system (hair_gpu.c): the object's mesh drawn once per instance, its matrix (3 rows of a
// 3x4, in the hair's space) read from the buffer hair.comp wrote. Shaded by mesh.frag.

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_nrm;

layout(std430, set = 0, binding = 0) readonly buffer Mats { float m[]; };

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 n0;
    vec4 n1;
    vec4 n2;
    vec4 color;
} pc;

layout(location = 0) out vec3 v_nrm;

void main() {
    uint o = 12u * uint(gl_InstanceIndex);
    vec3 r0 = vec3(m[o], m[o + 1u], m[o + 2u]);
    vec3 r1 = vec3(m[o + 4u], m[o + 5u], m[o + 6u]);
    vec3 r2 = vec3(m[o + 8u], m[o + 9u], m[o + 10u]);
    vec3 p = vec3(dot(r0, in_pos) + m[o + 3u], dot(r1, in_pos) + m[o + 7u], dot(r2, in_pos) + m[o + 11u]);
    vec3 n = vec3(dot(r0, in_nrm), dot(r1, in_nrm), dot(r2, in_nrm)); // uniform scale: the rotation's direction
    gl_Position = pc.mvp * vec4(p, 1.0);
    v_nrm = mat3(pc.n0.xyz, pc.n1.xyz, pc.n2.xyz) * n;
}

#version 450
// The geometry pass of Solid's screen-space effects (cavity, shadow, the objects' outline): the object id and the
// world normal facing the viewer.

layout(location = 0) in vec3 v_nrm;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 n0;
    vec4 n1;
    vec4 n2;
    vec4 color; // r: the id, a: mirror sign
} pc;

layout(location = 0) out uint out_id;
layout(location = 1) out vec4 out_nrm;

void main() {
    vec3 n = normalize(v_nrm);
    if (gl_FrontFacing != (pc.color.a >= 0.0)) n = -n;
    out_id = uint(pc.color.r + 0.5);
    out_nrm = vec4(n, 1.0);
}

#version 450
// Object ids for the selection outline (renderer_overlay.c): color.r holds the id as a float (exact below 2^24).

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 n0;
    vec4 n1;
    vec4 n2;
    vec4 color;
} pc;

layout(location = 0) out uint out_id;

void main() { out_id = uint(pc.color.r + 0.5); }

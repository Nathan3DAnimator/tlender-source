#version 450
// Hair strands: Kajiya-Kay shading against the camera-relative key light of the solid view (diffuse sin(T, L) and a
// highlight), roots a little darker; the color per strand (the material modes) or the hair's.

layout(location = 0) in vec3 v_tan;
layout(location = 1) in float v_t;
layout(location = 2) in vec3 v_col;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 n0;
    vec4 n1;
    vec4 n2;
    vec4 color;
} pc;

layout(location = 0) out vec4 out_color;

void main() {
    vec3 t = normalize(v_tan);
    vec3 key = normalize(vec3(pc.n0.w, pc.n1.w, pc.n2.w));
    float tl = dot(t, key);
    float s = sqrt(max(1.0 - tl * tl, 0.0));
    float shade = 0.32 + 0.58 * s + 0.35 * pow(s, 48.0);
    out_color = vec4(v_col * shade * mix(0.55, 1.0, v_t), 1.0);
}

#version 450

layout(location = 0) in vec3 v_nrm;
layout(location = 1) in vec3 v_col;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 n0;
    vec4 n1;
    vec4 n2;
    vec4 color;
} pc;

layout(location = 0) out vec4 out_color;

void main() {
    vec3 n = normalize(v_nrm);
    bool front = gl_FrontFacing == (pc.color.a >= 0.0);
    if (!front) n = -n;
    // The studio lighting of mesh.frag, softer so the colors stay readable.
    vec3 key = normalize(vec3(pc.n0.w, pc.n1.w, pc.n2.w));
    float diffuse = max(dot(n, key), 0.0);
    float fill = max(dot(n, -key), 0.0);
    float shade = 0.62 + 0.38 * diffuse + 0.06 * fill;
    out_color = vec4(v_col * shade, 1.0);
}

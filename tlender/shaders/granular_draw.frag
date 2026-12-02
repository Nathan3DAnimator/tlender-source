#version 450
layout(location = 0) in vec3 v_col;
layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_col;

layout(push_constant) uniform PC {
    mat4 viewproj;
    vec4 right;
    vec4 up;
    vec4 light;
} pc;

void main() {
    float r2 = dot(v_uv, v_uv);
    if (r2 > 1.0) discard;
    vec3 n = vec3(v_uv, sqrt(1.0 - r2));
    float l = 0.35 + 0.65 * max(dot(n, normalize(pc.light.xyz)), 0.0);
    o_col = vec4(v_col * l, 1.0);
}

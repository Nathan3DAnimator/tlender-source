#version 450
// The deformable terrain's loose grains (granular_draw.c): one camera-facing quad per grain (instanced, the grain's
// position + radius and color as instance attributes), shaded as a sphere by the fragment shader.
layout(location = 0) in vec4 in_grain; // xyz, radius
layout(location = 1) in vec4 in_color;

layout(push_constant) uniform PC {
    mat4 viewproj;
    vec4 right; // camera axes (world)
    vec4 up;
    vec4 light; // view space key light
} pc;

layout(location = 0) out vec3 v_col;
layout(location = 1) out vec2 v_uv;

void main() {
    vec2 corners[6] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0));
    vec2 c = corners[gl_VertexIndex];
    vec3 p = in_grain.xyz + (pc.right.xyz * c.x + pc.up.xyz * c.y) * in_grain.w;
    gl_Position = pc.viewproj * vec4(p, 1.0);
    v_uv = c;
    v_col = in_color.rgb;
}

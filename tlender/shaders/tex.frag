#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec3 v_nrm;
layout(location = 1) in vec2 v_uv;

// Row 0 of the texture is the image's bottom (v = 0), so UVs sample it directly. REPEAT sampler, mipmapped.
layout(set = 1, binding = 0) uniform sampler2D tex;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 n0; // .w metallic
    vec4 n1; // .w roughness
    vec4 n2; // .w draw flags
    vec4 color; // tint (white with a texture), .a: sign of the model matrix determinant
} pc;

#include "view.glsl"

layout(location = 0) out vec4 out_color;

void main() {
    vec3 n = normalize(v_nrm);
    bool front = gl_FrontFacing == (pc.color.a >= 0.0);
    if (!front) n = -n;
    int flags = int(pc.n2.w + 0.5);
    vec4 t = texture(tex, v_uv);
    texture_alpha_test(t.a, flags, front);
    vec3 base = pc.color.rgb * t.rgb;
    vec3 c = shade_surface(base, n, pc.n0.w, pc.n1.w, flags);
    out_color = vec4(face_orientation(c, front), 1.0);
}

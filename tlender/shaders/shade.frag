#version 450
#extension GL_GOOGLE_include_directive : require
// The scene's meshes in Solid and Material Preview shading: the view's lighting (view.glsl) on one color per draw.

layout(location = 0) in vec3 v_nrm;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 n0; // .w metallic
    vec4 n1; // .w roughness
    vec4 n2; // .w draw flags (DF_*)
    vec4 color; // .a: sign of the model matrix determinant
} pc;

#include "view.glsl"

layout(location = 0) out vec4 out_color;

void main() {
    vec3 n = normalize(v_nrm);
    bool front = gl_FrontFacing == (pc.color.a >= 0.0);
    if (!front) n = -n;
    vec3 c = shade_surface(pc.color.rgb, n, pc.n0.w, pc.n1.w, int(pc.n2.w + 0.5));
    out_color = vec4(face_orientation(c, front), 1.0);
}

#version 450
#extension GL_GOOGLE_include_directive : require
// Sculpt Mode's leaves in the view's shading (Studio, MatCap, Flat, Material Preview: view.glsl) on the object's color
// tinted by the face sets, darkened by the mask. Flat faces take the normal from the screen-space derivatives (the draw
// lists keep one vertex per vertex and face set).

layout(location = 0) in vec3 v_nrm;
layout(location = 1) in vec4 v_col;
layout(location = 2) in vec3 v_pos;
layout(location = 3) flat in float v_flat;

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
    bool front = gl_FrontFacing == (pc.color.a >= 0.0);
    vec3 n;
    if (v_flat > 0.5) {
        n = normalize(cross(dFdy(v_pos), dFdx(v_pos))); // facing the viewer, as proxy.frag
    } else {
        n = normalize(v_nrm);
        if (!front) n = -n;
    }
    vec3 c = shade_surface(pc.color.rgb * v_col.rgb, n, pc.n0.w, pc.n1.w, int(pc.n2.w + 0.5));
    out_color = vec4(face_orientation(c * (1.0 - v_col.a), front), 1.0);
}

#version 450
// Grass blades in the viewport (grass_gpu.c): no vertex buffer, one instance per blade (a multi-draw of the plan's tiles,
// grass.h), its vertices a triangle strip up the blade, made by the shared kernel (src/grass_kernel.h, also in
// grass.c and grass_render.c: the render's blades are the same). The instance index is the root's index with the LOD
// tier (its segments) in the top bits; a blade past the density kept at its distance collapses off screen.
#extension GL_GOOGLE_include_directive : require
#define KERNEL_GLSL 1
layout(constant_id = 0) const int SHADOW = 0; // 1: the shadow map's pass (position only)

layout(std430, set = 1, binding = 0) readonly buffer Roots { vec4 g_roots[]; };
layout(std430, set = 1, binding = 1) readonly buffer Dyn { float g_dyn[]; };  // GKP_SIZE parameters, then the wind grid
layout(std430, set = 1, binding = 2) readonly buffer Tram { uint g_tram[]; }; // the trampled grid

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 m0, m1, m2; // object -> world (rows)
    vec4 eye;        // world, w: the plan's scale of the density
} pc;

#define KG_ARG_GK
#define GK_PASS_GK
#define GK_PARAM(i) g_dyn[i]
#define GK_WIND(i) g_dyn[GKP_SIZE + (i)]
#define GK_TRAMPLE(i) g_tram[i]
#include "grass_kernel.h"

layout(location = 0) out vec3 v_nrm;
layout(location = 1) out vec3 v_col;
layout(location = 2) out vec3 v_wpos;

vec3 to_world(vec3 p) { return vec3(dot(pc.m0, vec4(p, 1.0)), dot(pc.m1, vec4(p, 1.0)), dot(pc.m2, vec4(p, 1.0))); }
vec3 dir_world(vec3 d) { return vec3(dot(pc.m0.xyz, d), dot(pc.m1.xyz, d), dot(pc.m2.xyz, d)); }

void main() {
    uint idx = uint(gl_InstanceIndex);
    uint tier = idx >> GK_TIER_SHIFT, id = idx & GK_ROOT_MASK;
    vec4 R = g_roots[id];
    uint w = floatBitsToUint(R.w);
    vec3 wroot = to_world(R.xyz);
    float d = length(wroot - pc.eye.xyz);
    float wl = gk_lod_width(gk_lod_keep(d) * pc.eye.w, gk_root_rank(w));
    v_nrm = vec3(0.0, 0.0, 1.0);
    v_col = vec3(0.0);
    v_wpos = wroot;
    if (!(wl > 0.0)) {
        gl_Position = vec4(0.0, 0.0, -2.0, 1.0); // clipped
        return;
    }
    GkBlade b = gk_blade(R.xyz, gk_root_normal(w), id);
    int segs = max(int(GK_PARAM(GKP_SEGS + int(tier))), 1);
    int i = min(gl_VertexIndex >> 1, segs);
    float k = (gl_VertexIndex & 1) != 0 ? 1.0 : -1.0;
    float t = float(i) / float(segs);
    vec3 side = normalize(dir_world(b.side));
    float s = abs(dot(side, normalize(pc.eye.xyz - wroot)));
    vec3 p = gk_point(b, t, k, GK_PARAM(GKP_TIP_WIDTH), wl * gk_edge_widen(s));
    gl_Position = pc.mvp * vec4(p, 1.0);
    if (SHADOW != 0) return;
    v_nrm = normalize(dir_world(gk_normal(b, t, k)));
    v_col = gk_color(b, t);
    v_wpos = to_world(p);
}

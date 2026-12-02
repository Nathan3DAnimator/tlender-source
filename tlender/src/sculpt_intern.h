// What the sculpt files share (sculpt.c, sculpt_brush.c, sculpt_tools.c, sculpt_dyntopo.c, sculpt_remesh.c,
// sculpt_multires.c): the session's rebuild steps and small helpers.
#pragma once
#include "sculpt.h"

bool sculpt_session_rebuild(SculptSession* ss);     // triangles, adjacency, tree, normals from the mesh
bool sculpt_build_tree(SculptSession* ss);          // the tree over the live triangles
bool sculpt_session_verts(SculptSession* ss, uint32_t cap); // the per-vertex arrays at capacity cap
void sculpt_all_normals(SculptSession* ss);
void sculpt_fset_boundaries(SculptSession* ss);
void sculpt_leaf_bounds(SculptSession* ss, SculptNode* n);
void sculpt_inner_bounds(SculptSession* ss, int node);
void sculpt_update_bounds_all(SculptSession* ss);
void sculpt_dyntopo_write_mesh(SculptSession* ss);  // dyntopo's triangles back into the mesh (compacted, rebuilt)

#define SCULPT_PAR_CHUNK 16384

static inline float sculpt_sq(float x) { return x * x; }
static inline vec3 sculpt_lerp3(vec3 a, vec3 b, float t) { return v3_add(a, v3_scale(v3_sub(b, a), t)); }
// The closest point of a plane (point p0, unit normal n) to p
static inline vec3 sculpt_plane_project(vec3 p, vec3 p0, vec3 n) { return v3_sub(p, v3_scale(n, v3_dot(v3_sub(p, p0), n))); }
static inline float sculpt_plane_dist(vec3 p, vec3 p0, vec3 n) { return v3_dot(v3_sub(p, p0), n); }
// A unit vector perpendicular to n
static inline vec3 sculpt_perp(vec3 n) {
    vec3 a = fabsf(n.x) < 0.8f ? v3(1, 0, 0) : v3(0, 1, 0);
    return v3_norm(v3_cross(n, a));
}
// Rotation of p about an axis through c (unit axis, angle radians)
static inline vec3 sculpt_rotate_about(vec3 p, vec3 c, vec3 axis, float angle) {
    vec3 d = v3_sub(p, c);
    float cs = cosf(angle), sn = sinf(angle);
    vec3 r = v3_add(v3_add(v3_scale(d, cs), v3_scale(v3_cross(axis, d), sn)), v3_scale(axis, v3_dot(axis, d) * (1.0f - cs)));
    return v3_add(c, r);
}
static inline uint32_t sculpt_hash(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
static inline float sculpt_rand01(uint32_t* s) {
    *s = sculpt_hash(*s + 0x9e3779b9u);
    return (float)(*s & 0xffffff) / (float)0x1000000;
}

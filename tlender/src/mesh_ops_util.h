// Small vector helpers shared by the mesh operators (mesh_ops_*.c), in Blender's names where they mirror BLI_math.
#pragma once
#include <math.h>

#include "math3d.h"

static inline float mo_normalize(vec3* a) {
    float l = v3_len(*a);
    if (l > 1e-35f) *a = v3_scale(*a, 1.0f / l);
    else *a = v3(0, 0, 0);
    return l;
}
static inline float mo_len_sq(vec3 a) { return v3_dot(a, a); }
static inline float mo_dist(vec3 a, vec3 b) { return v3_len(v3_sub(a, b)); }
static inline vec3 mo_lerp(vec3 a, vec3 b, float t) { return v3_add(a, v3_scale(v3_sub(b, a), t)); }
static inline vec3 mo_mid(vec3 a, vec3 b) { return v3_scale(v3_add(a, b), 0.5f); }
static inline vec3 mo_madd(vec3 a, vec3 b, float s) { return v3_add(a, v3_scale(b, s)); }
static inline bool mo_is_zero(vec3 a) { return a.x == 0.0f && a.y == 0.0f && a.z == 0.0f; }
// angle_normalized_v3v3 (stable near 0 and pi)
static inline float mo_angle_normalized(vec3 a, vec3 b) {
    if (v3_dot(a, b) >= 0.0f) return 2.0f * asinf(clampf(mo_dist(a, b) / 2.0f, -1.0f, 1.0f));
    vec3 nb = v3_scale(b, -1.0f);
    return TL_PI - 2.0f * asinf(clampf(mo_dist(a, nb) / 2.0f, -1.0f, 1.0f));
}
static inline float mo_angle(vec3 a, vec3 b) {
    mo_normalize(&a);
    mo_normalize(&b);
    return mo_angle_normalized(a, b);
}
// angle_v3v3v3: the angle at b
static inline float mo_angle3(vec3 a, vec3 b, vec3 c) { return mo_angle(v3_sub(a, b), v3_sub(c, b)); }

// isect_line_line_v3: closest points r_i1 (on line v1-v2) and r_i2 (on v3-v4). 0: parallel, 1: they meet, 2: skew.
static inline int mo_isect_line_line(vec3 v1, vec3 v2, vec3 v3, vec3 v4, vec3* r_i1, vec3* r_i2) {
    vec3 a = v3_sub(v2, v1), b = v3_sub(v4, v3), c = v3_sub(v3, v1);
    vec3 ab = v3_cross(a, b);
    float d = v3_dot(c, ab);
    float div = v3_dot(ab, ab);
    if (div == 0.0f) return 0; // parallel
    if (fabsf(d) < 0.000001f) { // coplanar
        vec3 cb = v3_cross(c, b);
        float t = v3_dot(cb, ab) / div;
        *r_i1 = mo_madd(v1, a, t);
        *r_i2 = *r_i1;
        return 1;
    }
    // offset the second line until it is coplanar with the first, intersect, then take the offset back
    vec3 t = v3_sub(v1, v3);
    vec3 n = v3_cross(a, b);
    t = v3_scale(n, v3_dot(t, n) / v3_dot(n, n));
    vec3 v3t = v3_add(v3, t), v4t = v3_add(v4, t);
    c = v3_sub(v3t, v1);
    b = v3_sub(v4t, v3t);
    ab = v3_cross(a, b);
    vec3 cb = v3_cross(c, b);
    *r_i1 = mo_madd(v1, a, v3_dot(cb, ab) / v3_dot(ab, ab));
    *r_i2 = v3_sub(*r_i1, t);
    return 2;
}

// isect_line_plane_v3: the point where the line l1-l2 meets the plane (co, no); false when parallel.
static inline bool mo_isect_line_plane(vec3 l1, vec3 l2, vec3 co, vec3 no, vec3* out) {
    vec3 u = v3_sub(l2, l1), h = v3_sub(l1, co);
    float dot = v3_dot(no, u);
    if (fabsf(dot) > 1e-35f) {
        *out = mo_madd(l1, u, -v3_dot(no, h) / dot);
        return true;
    }
    return false;
}

static inline vec3 mo_closest_to_plane(vec3 p, vec3 pco, vec3 pno) {
    return v3_sub(p, v3_scale(pno, v3_dot(v3_sub(p, pco), pno)));
}
// closest_to_line_v3: the closest point to p on the line l1-l2, and its parameter
static inline float mo_closest_to_line(vec3 p, vec3 l1, vec3 l2, vec3* out) {
    vec3 u = v3_sub(l2, l1);
    float uu = v3_dot(u, u);
    float t = uu > 0.0f ? v3_dot(v3_sub(p, l1), u) / uu : 0.0f;
    *out = mo_madd(l1, u, t);
    return t;
}

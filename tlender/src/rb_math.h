// Small math for the rigid body solver (rb_*.c): quaternions as {x, y, z, w}, 3x3 matrices (row-major, r[row][col])
// and the helpers the collision and the solver use. Header only; nothing else depends on it.
#pragma once
#include <math.h>
#include <stdbool.h>

#include "math3d.h"

typedef struct rbq { float x, y, z, w; } rbq;
typedef struct rbm3 { float m[3][3]; } rbm3;

static inline rbq rbq_identity(void) { rbq q = { 0.0f, 0.0f, 0.0f, 1.0f }; return q; }
static inline rbq rbq_mul(rbq a, rbq b) {
    rbq r = { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
              a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
    return r;
}
static inline rbq rbq_conj(rbq q) { rbq r = { -q.x, -q.y, -q.z, q.w }; return r; }
static inline rbq rbq_norm(rbq q) {
    float l = sqrtf(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (l < 1e-20f) return rbq_identity();
    l = 1.0f / l;
    rbq r = { q.x * l, q.y * l, q.z * l, q.w * l };
    return r;
}
static inline vec3 rbq_rot(rbq q, vec3 v) { // q v q*
    vec3 u = v3(q.x, q.y, q.z);
    vec3 t = v3_scale(v3_cross(u, v), 2.0f);
    return v3_add(v3_add(v, v3_scale(t, q.w)), v3_cross(u, t));
}
static inline vec3 rbq_irot(rbq q, vec3 v) { return rbq_rot(rbq_conj(q), v); }
static inline rbq rbq_axis_angle(vec3 axis, float a) {
    vec3 n = v3_norm(axis);
    float s = sinf(0.5f * a);
    rbq q = { n.x * s, n.y * s, n.z * s, cosf(0.5f * a) };
    return q;
}
// q advanced by angular velocity w over h (first order, normalized), like Box2D v3 / Jolt.
static inline rbq rbq_integrate(rbq q, vec3 w, float h) {
    rbq dw = { w.x * h * 0.5f, w.y * h * 0.5f, w.z * h * 0.5f, 0.0f };
    rbq d = rbq_mul(dw, q);
    rbq r = { q.x + d.x, q.y + d.y, q.z + d.z, q.w + d.w };
    return rbq_norm(r);
}
// Rotation vector (axis * angle) of q, the shorter way.
static inline vec3 rbq_log(rbq q) {
    if (q.w < 0.0f) q = (rbq){ -q.x, -q.y, -q.z, -q.w };
    float s = sqrtf(q.x * q.x + q.y * q.y + q.z * q.z);
    if (s < 1e-9f) return v3(2.0f * q.x, 2.0f * q.y, 2.0f * q.z);
    float a = 2.0f * atan2f(s, q.w);
    return v3_scale(v3(q.x, q.y, q.z), a / s);
}
static inline rbm3 rbm3_from_q(rbq q) {
    float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z, xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    rbm3 r = { { { 1 - 2 * (yy + zz), 2 * (xy - wz), 2 * (xz + wy) },
                 { 2 * (xy + wz), 1 - 2 * (xx + zz), 2 * (yz - wx) },
                 { 2 * (xz - wy), 2 * (yz + wx), 1 - 2 * (xx + yy) } } };
    return r;
}
static inline rbq rbq_from_m3(const rbm3* a) {
    const float(*m)[3] = a->m;
    float tr = m[0][0] + m[1][1] + m[2][2];
    rbq q;
    if (tr > 0.0f) {
        float s = sqrtf(tr + 1.0f) * 2.0f;
        q = (rbq){ (m[2][1] - m[1][2]) / s, (m[0][2] - m[2][0]) / s, (m[1][0] - m[0][1]) / s, 0.25f * s };
    } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
        float s = sqrtf(1.0f + m[0][0] - m[1][1] - m[2][2]) * 2.0f;
        q = (rbq){ 0.25f * s, (m[0][1] + m[1][0]) / s, (m[0][2] + m[2][0]) / s, (m[2][1] - m[1][2]) / s };
    } else if (m[1][1] > m[2][2]) {
        float s = sqrtf(1.0f + m[1][1] - m[0][0] - m[2][2]) * 2.0f;
        q = (rbq){ (m[0][1] + m[1][0]) / s, 0.25f * s, (m[1][2] + m[2][1]) / s, (m[0][2] - m[2][0]) / s };
    } else {
        float s = sqrtf(1.0f + m[2][2] - m[0][0] - m[1][1]) * 2.0f;
        q = (rbq){ (m[0][2] + m[2][0]) / s, (m[1][2] + m[2][1]) / s, 0.25f * s, (m[1][0] - m[0][1]) / s };
    }
    return rbq_norm(q);
}
static inline vec3 rbm3_mul(const rbm3* a, vec3 v) {
    return v3(a->m[0][0] * v.x + a->m[0][1] * v.y + a->m[0][2] * v.z, a->m[1][0] * v.x + a->m[1][1] * v.y + a->m[1][2] * v.z,
              a->m[2][0] * v.x + a->m[2][1] * v.y + a->m[2][2] * v.z);
}
static inline vec3 rbm3_tmul(const rbm3* a, vec3 v) { // a^T v
    return v3(a->m[0][0] * v.x + a->m[1][0] * v.y + a->m[2][0] * v.z, a->m[0][1] * v.x + a->m[1][1] * v.y + a->m[2][1] * v.z,
              a->m[0][2] * v.x + a->m[1][2] * v.y + a->m[2][2] * v.z);
}
static inline vec3 rbm3_col(const rbm3* a, int c) { return v3(a->m[0][c], a->m[1][c], a->m[2][c]); }
static inline rbm3 rbm3_mulm(const rbm3* a, const rbm3* b) {
    rbm3 r;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) r.m[i][j] = a->m[i][0] * b->m[0][j] + a->m[i][1] * b->m[1][j] + a->m[i][2] * b->m[2][j];
    return r;
}
static inline rbm3 rbm3_transpose(const rbm3* a) {
    rbm3 r;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) r.m[i][j] = a->m[j][i];
    return r;
}
static inline bool rbm3_inverse(const rbm3* a, rbm3* out) {
    const float(*m)[3] = a->m;
    float c00 = m[1][1] * m[2][2] - m[1][2] * m[2][1], c01 = m[1][2] * m[2][0] - m[1][0] * m[2][2],
          c02 = m[1][0] * m[2][1] - m[1][1] * m[2][0];
    float det = m[0][0] * c00 + m[0][1] * c01 + m[0][2] * c02;
    if (fabsf(det) < 1e-30f) return false;
    float id = 1.0f / det;
    out->m[0][0] = c00 * id;
    out->m[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * id;
    out->m[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * id;
    out->m[1][0] = c01 * id;
    out->m[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * id;
    out->m[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * id;
    out->m[2][0] = c02 * id;
    out->m[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * id;
    out->m[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * id;
    return true;
}

// Symmetric 3x3 (world inverse inertia): xx yy zz xy xz yz.
typedef struct rbsym { float xx, yy, zz, xy, xz, yz; } rbsym;
static inline vec3 rbsym_mul(const rbsym* s, vec3 v) {
    return v3(s->xx * v.x + s->xy * v.y + s->xz * v.z, s->xy * v.x + s->yy * v.y + s->yz * v.z,
              s->xz * v.x + s->yz * v.y + s->zz * v.z);
}
// R diag(d) R^T
static inline rbsym rbsym_rotate_diag(rbq q, vec3 d) {
    rbm3 r = rbm3_from_q(q);
    rbsym s;
    s.xx = r.m[0][0] * r.m[0][0] * d.x + r.m[0][1] * r.m[0][1] * d.y + r.m[0][2] * r.m[0][2] * d.z;
    s.yy = r.m[1][0] * r.m[1][0] * d.x + r.m[1][1] * r.m[1][1] * d.y + r.m[1][2] * r.m[1][2] * d.z;
    s.zz = r.m[2][0] * r.m[2][0] * d.x + r.m[2][1] * r.m[2][1] * d.y + r.m[2][2] * r.m[2][2] * d.z;
    s.xy = r.m[0][0] * r.m[1][0] * d.x + r.m[0][1] * r.m[1][1] * d.y + r.m[0][2] * r.m[1][2] * d.z;
    s.xz = r.m[0][0] * r.m[2][0] * d.x + r.m[0][1] * r.m[2][1] * d.y + r.m[0][2] * r.m[2][2] * d.z;
    s.yz = r.m[1][0] * r.m[2][0] * d.x + r.m[1][1] * r.m[2][1] * d.y + r.m[1][2] * r.m[2][2] * d.z;
    return s;
}

// Rigid transform (rotation, translation).
typedef struct rbx { rbq q; vec3 p; } rbx;
static inline vec3 rbx_point(rbx t, vec3 v) { return v3_add(rbq_rot(t.q, v), t.p); }
static inline vec3 rbx_ipoint(rbx t, vec3 v) { return rbq_irot(t.q, v3_sub(v, t.p)); }
static inline rbx rbx_mul(rbx a, rbx b) { rbx r = { rbq_mul(a.q, b.q), rbx_point(a, b.p) }; return r; }
static inline rbx rbx_inv(rbx a) { rbq c = rbq_conj(a.q); rbx r = { c, v3_scale(rbq_rot(c, a.p), -1.0f) }; return r; }
static inline rbx rbx_identity(void) { rbx r = { { 0, 0, 0, 1 }, { 0, 0, 0 } }; return r; }
// a^-1 * b
static inline rbx rbx_rel(rbx a, rbx b) { return rbx_mul(rbx_inv(a), b); }

static inline float rb_minf(float a, float b) { return a < b ? a : b; }
static inline float rb_maxf(float a, float b) { return a > b ? a : b; }
static inline float rb_clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline vec3 rb_vmin(vec3 a, vec3 b) { return v3(a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y, a.z < b.z ? a.z : b.z); }
static inline vec3 rb_vmax(vec3 a, vec3 b) { return v3(a.x > b.x ? a.x : b.x, a.y > b.y ? a.y : b.y, a.z > b.z ? a.z : b.z); }
static inline float rb_len2(vec3 a) { return v3_dot(a, a); }
// Two unit vectors perpendicular to n (and to each other).
static inline void rb_basis(vec3 n, vec3* t1, vec3* t2) {
    if (fabsf(n.x) >= 0.57735f) *t1 = v3_norm(v3(n.y, -n.x, 0.0f));
    else *t1 = v3_norm(v3(0.0f, n.z, -n.y));
    *t2 = v3_cross(n, *t1);
}

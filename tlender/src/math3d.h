// Small 3D math library. Z-up, right-handed (same convention as Blender).
// Matrices are column-major: m[col * 4 + row].
#pragma once
#include <math.h>
#include <stdbool.h>
#include <string.h>

#define TL_PI 3.14159265358979323846f
#define TL_DEG2RAD(d) ((d) * (TL_PI / 180.0f))
#define TL_RAD2DEG(r) ((r) * (180.0f / TL_PI))

typedef struct vec3 { float x, y, z; } vec3;
typedef struct vec4 { float x, y, z, w; } vec4;
typedef struct mat4 { float m[16]; } mat4;

static inline vec3 v3(float x, float y, float z) { vec3 r = { x, y, z }; return r; }
static inline vec3 v3_add(vec3 a, vec3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline vec3 v3_sub(vec3 a, vec3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline vec3 v3_scale(vec3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
static inline vec3 v3_mul(vec3 a, vec3 b) { return v3(a.x * b.x, a.y * b.y, a.z * b.z); }
static inline float v3_dot(vec3 a, vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline vec3 v3_cross(vec3 a, vec3 b) {
    return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static inline float v3_len(vec3 a) { return sqrtf(v3_dot(a, a)); }
static inline vec3 v3_norm(vec3 a) {
    float l = v3_len(a);
    return l > 1e-12f ? v3_scale(a, 1.0f / l) : v3(0, 0, 0);
}
// fminf/fmaxf without the call MSVC makes of them (bounds and BVH builds are full of these): the same result, NaN included
// (the other value wins over a NaN).
static inline float tl_minf(float a, float b) { return a < b ? a : (b == b ? b : a); }
static inline float tl_maxf(float a, float b) { return a > b ? a : (b == b ? b : a); }
static inline vec3 v3_min(vec3 a, vec3 b) { return v3(tl_minf(a.x, b.x), tl_minf(a.y, b.y), tl_minf(a.z, b.z)); }
static inline vec3 v3_max(vec3 a, vec3 b) { return v3(tl_maxf(a.x, b.x), tl_maxf(a.y, b.y), tl_maxf(a.z, b.z)); }
static inline float v3_get(vec3 a, int i) { return i == 0 ? a.x : (i == 1 ? a.y : a.z); }
static inline void v3_set(vec3* a, int i, float v) { if (i == 0) a->x = v; else if (i == 1) a->y = v; else a->z = v; }

static inline mat4 mat4_identity(void) {
    mat4 r = { { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 } };
    return r;
}

static inline mat4 mat4_mul(mat4 a, mat4 b) {
    mat4 r;
    for (int c = 0; c < 4; c++)
        for (int row = 0; row < 4; row++) {
            float s = 0.0f;
            for (int k = 0; k < 4; k++) s += a.m[k * 4 + row] * b.m[c * 4 + k];
            r.m[c * 4 + row] = s;
        }
    return r;
}

static inline mat4 mat4_translate(vec3 t) {
    mat4 r = mat4_identity();
    r.m[12] = t.x; r.m[13] = t.y; r.m[14] = t.z;
    return r;
}

static inline mat4 mat4_scale(vec3 s) {
    mat4 r = mat4_identity();
    r.m[0] = s.x; r.m[5] = s.y; r.m[10] = s.z;
    return r;
}

static inline mat4 mat4_rot_x(float a) {
    mat4 r = mat4_identity();
    float c = cosf(a), s = sinf(a);
    r.m[5] = c; r.m[6] = s; r.m[9] = -s; r.m[10] = c;
    return r;
}

static inline mat4 mat4_rot_y(float a) {
    mat4 r = mat4_identity();
    float c = cosf(a), s = sinf(a);
    r.m[0] = c; r.m[2] = -s; r.m[8] = s; r.m[10] = c;
    return r;
}

static inline mat4 mat4_rot_z(float a) {
    mat4 r = mat4_identity();
    float c = cosf(a), s = sinf(a);
    r.m[0] = c; r.m[1] = s; r.m[4] = -s; r.m[5] = c;
    return r;
}

// Euler XYZ (Blender's default): R = Rz * Ry * Rx.
static inline mat4 mat4_euler_xyz(vec3 e) {
    return mat4_mul(mat4_rot_z(e.z), mat4_mul(mat4_rot_y(e.y), mat4_rot_x(e.x)));
}

// Rotation about an arbitrary unit axis (Rodrigues).
static inline mat4 mat4_rot_axis(vec3 axis, float angle) {
    vec3 a = v3_norm(axis);
    float c = cosf(angle), s = sinf(angle), t = 1.0f - c;
    mat4 r = mat4_identity();
    r.m[0] = t * a.x * a.x + c;       r.m[4] = t * a.x * a.y - s * a.z; r.m[8] = t * a.x * a.z + s * a.y;
    r.m[1] = t * a.x * a.y + s * a.z; r.m[5] = t * a.y * a.y + c;       r.m[9] = t * a.y * a.z - s * a.x;
    r.m[2] = t * a.x * a.z - s * a.y; r.m[6] = t * a.y * a.z + s * a.x; r.m[10] = t * a.z * a.z + c;
    return r;
}

// Inverse of mat4_euler_xyz for a pure rotation matrix.
static inline vec3 mat4_to_euler_xyz(mat4 r) {
    float r20 = r.m[2];
    vec3 e;
    if (r20 < 0.99999f && r20 > -0.99999f) {
        e.y = asinf(-r20);
        e.x = atan2f(r.m[6], r.m[10]);
        e.z = atan2f(r.m[1], r.m[0]);
    } else {
        e.y = r20 <= -0.99999f ? TL_PI * 0.5f : -TL_PI * 0.5f;
        e.x = 0.0f;
        e.z = atan2f(-r.m[4], r.m[5]);
    }
    return e;
}

static inline mat4 mat4_trs(vec3 t, vec3 euler, vec3 s) {
    return mat4_mul(mat4_translate(t), mat4_mul(mat4_euler_xyz(euler), mat4_scale(s)));
}

// Right-handed perspective, depth range [0, 1], Y flipped for Vulkan.
static inline mat4 mat4_perspective(float fovy, float aspect, float zn, float zf) {
    float f = 1.0f / tanf(fovy * 0.5f);
    mat4 r;
    memset(&r, 0, sizeof r);
    r.m[0] = f / aspect;
    r.m[5] = -f;
    r.m[10] = zf / (zn - zf);
    r.m[11] = -1.0f;
    r.m[14] = zn * zf / (zn - zf);
    return r;
}

static inline mat4 mat4_ortho(float l, float r_, float b, float t, float zn, float zf) {
    mat4 r = mat4_identity();
    r.m[0] = 2.0f / (r_ - l);
    r.m[5] = -2.0f / (t - b);
    r.m[10] = 1.0f / (zn - zf);
    r.m[12] = -(r_ + l) / (r_ - l);
    r.m[13] = (t + b) / (t - b);
    r.m[14] = zn / (zn - zf);
    return r;
}

static inline mat4 mat4_look_at(vec3 eye, vec3 target, vec3 up) {
    vec3 f = v3_norm(v3_sub(target, eye));
    vec3 s = v3_norm(v3_cross(f, up));
    vec3 u = v3_cross(s, f);
    mat4 r = mat4_identity();
    r.m[0] = s.x; r.m[4] = s.y; r.m[8] = s.z;
    r.m[1] = u.x; r.m[5] = u.y; r.m[9] = u.z;
    r.m[2] = -f.x; r.m[6] = -f.y; r.m[10] = -f.z;
    r.m[12] = -v3_dot(s, eye);
    r.m[13] = -v3_dot(u, eye);
    r.m[14] = v3_dot(f, eye);
    return r;
}

static inline bool mat4_inverse(mat4 a, mat4* out) {
    const float* m = a.m;
    float inv[16];
    inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    float det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (fabsf(det) < 1e-20f) return false;
    det = 1.0f / det;
    for (int i = 0; i < 16; i++) out->m[i] = inv[i] * det;
    return true;
}

static inline float mat4_det3(mat4 a) {
    const float* m = a.m;
    return m[0] * (m[5] * m[10] - m[9] * m[6]) - m[4] * (m[1] * m[10] - m[9] * m[2]) + m[8] * (m[1] * m[6] - m[5] * m[2]);
}

static inline vec4 mat4_mul_v4(mat4 a, vec4 v) {
    const float* m = a.m;
    vec4 r = {
        m[0] * v.x + m[4] * v.y + m[8] * v.z + m[12] * v.w,
        m[1] * v.x + m[5] * v.y + m[9] * v.z + m[13] * v.w,
        m[2] * v.x + m[6] * v.y + m[10] * v.z + m[14] * v.w,
        m[3] * v.x + m[7] * v.y + m[11] * v.z + m[15] * v.w,
    };
    return r;
}

// Frustum culling: the box bmin..bmax seen through mvp lies wholly past one of the four side planes of clip space (x or
// y beyond +-w), perspective or orthographic; a box partly behind the eye is never wholly past one of them unless it is
// out of the view. The box grows a little (float noise, flat meshes).
static inline bool mat4_box_outside_clip(mat4 mvp, vec3 bmin, vec3 bmax) {
    float px = (bmax.x - bmin.x) * 0.02f + 1e-4f, py = (bmax.y - bmin.y) * 0.02f + 1e-4f, pz = (bmax.z - bmin.z) * 0.02f + 1e-4f;
    float lo[3] = { bmin.x - px, bmin.y - py, bmin.z - pz }, hi[3] = { bmax.x + px, bmax.y + py, bmax.z + pz };
    int out[4] = { 0, 0, 0, 0 };
    for (int c = 0; c < 8; c++) {
        vec4 q = mat4_mul_v4(mvp, (vec4){ c & 1 ? hi[0] : lo[0], c & 2 ? hi[1] : lo[1], c & 4 ? hi[2] : lo[2], 1.0f });
        out[0] += q.x < -q.w;
        out[1] += q.x > q.w;
        out[2] += q.y < -q.w;
        out[3] += q.y > q.w;
    }
    return out[0] == 8 || out[1] == 8 || out[2] == 8 || out[3] == 8;
}

static inline vec3 mat4_mul_point(mat4 a, vec3 p) {
    vec4 r = mat4_mul_v4(a, (vec4){ p.x, p.y, p.z, 1.0f });
    float w = fabsf(r.w) > 1e-20f ? r.w : 1.0f;
    return v3(r.x / w, r.y / w, r.z / w);
}

static inline vec3 mat4_mul_dir(mat4 a, vec3 d) {
    vec4 r = mat4_mul_v4(a, (vec4){ d.x, d.y, d.z, 0.0f });
    return v3(r.x, r.y, r.z);
}

static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// --- Quaternions (w, x, y, z), the rotation mode of Blender's pose bones ---------------------------------------------

static inline void quat_identity(float q[4]) { q[0] = 1.0f; q[1] = q[2] = q[3] = 0.0f; }

static inline void quat_normalize(float q[4]) {
    float l = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (l < 1e-12f) { quat_identity(q); return; }
    for (int i = 0; i < 4; i++) q[i] /= l;
}

static inline void quat_mul(const float a[4], const float b[4], float out[4]) {
    float r[4] = { a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3],
                   a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2],
                   a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1],
                   a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0] };
    memcpy(out, r, sizeof r);
}

static inline void quat_conjugate(const float q[4], float out[4]) {
    out[0] = q[0]; out[1] = -q[1]; out[2] = -q[2]; out[3] = -q[3];
}

static inline void quat_from_axis_angle(vec3 axis, float angle, float q[4]) {
    vec3 n = v3_norm(axis);
    float s = sinf(angle * 0.5f);
    q[0] = cosf(angle * 0.5f); q[1] = n.x * s; q[2] = n.y * s; q[3] = n.z * s;
}

// Spherical interpolation along the shorter arc (normalized result).
static inline void quat_slerp(const float a[4], const float b[4], float t, float out[4]) {
    float bb[4] = { b[0], b[1], b[2], b[3] };
    float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    if (d < 0.0f) { d = -d; for (int i = 0; i < 4; i++) bb[i] = -bb[i]; }
    float wa, wb;
    if (d > 0.9995f) { wa = 1.0f - t; wb = t; }
    else {
        float th = acosf(d), s = sinf(th);
        wa = sinf((1.0f - t) * th) / s; wb = sinf(t * th) / s;
    }
    for (int i = 0; i < 4; i++) out[i] = wa * a[i] + wb * bb[i];
    quat_normalize(out);
}

// Shortest rotation taking direction a to direction b.
static inline void quat_between(vec3 a, vec3 b, float q[4]) {
    a = v3_norm(a); b = v3_norm(b);
    float d = v3_dot(a, b);
    if (d > 0.999999f) { quat_identity(q); return; }
    if (d < -0.999999f) { // half turn about any axis perpendicular to a
        vec3 ax = v3_cross(v3(1, 0, 0), a);
        if (v3_len(ax) < 1e-4f) ax = v3_cross(v3(0, 1, 0), a);
        quat_from_axis_angle(ax, 3.14159265358979f, q);
        return;
    }
    vec3 c = v3_cross(a, b);
    q[0] = 1.0f + d; q[1] = c.x; q[2] = c.y; q[3] = c.z;
    quat_normalize(q);
}

// q^t (the rotation scaled by t along its own axis), w >= 0 side.
static inline void quat_pow(const float q[4], float t, float out[4]) {
    float a[4] = { q[0], q[1], q[2], q[3] };
    if (a[0] < 0.0f) for (int i = 0; i < 4; i++) a[i] = -a[i];
    float s = sqrtf(a[1] * a[1] + a[2] * a[2] + a[3] * a[3]);
    if (s < 1e-9f) { quat_identity(out); return; }
    float ang = 2.0f * atan2f(s, a[0]) * t;
    quat_from_axis_angle(v3(a[1] / s, a[2] / s, a[3] / s), ang, out);
}

static inline mat4 mat4_from_quat(const float q[4]) {
    float w = q[0], x = q[1], y = q[2], z = q[3];
    mat4 r = mat4_identity();
    r.m[0] = 1 - 2 * (y * y + z * z); r.m[4] = 2 * (x * y - w * z);     r.m[8] = 2 * (x * z + w * y);
    r.m[1] = 2 * (x * y + w * z);     r.m[5] = 1 - 2 * (x * x + z * z); r.m[9] = 2 * (y * z - w * x);
    r.m[2] = 2 * (x * z - w * y);     r.m[6] = 2 * (y * z + w * x);     r.m[10] = 1 - 2 * (x * x + y * y);
    return r;
}

// Rotation of a matrix whose 3x3 part is orthonormal (Shepperd's method), w >= 0.
static inline void quat_from_mat4(mat4 m, float q[4]) {
    float r00 = m.m[0], r11 = m.m[5], r22 = m.m[10], tr = r00 + r11 + r22;
    if (tr > 0.0f) {
        float s = 0.5f / sqrtf(tr + 1.0f);
        q[0] = 0.25f / s;
        q[1] = (m.m[6] - m.m[9]) * s;
        q[2] = (m.m[8] - m.m[2]) * s;
        q[3] = (m.m[1] - m.m[4]) * s;
    } else if (r00 > r11 && r00 > r22) {
        float s = 2.0f * sqrtf(1.0f + r00 - r11 - r22);
        q[0] = (m.m[6] - m.m[9]) / s;
        q[1] = 0.25f * s;
        q[2] = (m.m[4] + m.m[1]) / s;
        q[3] = (m.m[8] + m.m[2]) / s;
    } else if (r11 > r22) {
        float s = 2.0f * sqrtf(1.0f + r11 - r00 - r22);
        q[0] = (m.m[8] - m.m[2]) / s;
        q[1] = (m.m[4] + m.m[1]) / s;
        q[2] = 0.25f * s;
        q[3] = (m.m[9] + m.m[6]) / s;
    } else {
        float s = 2.0f * sqrtf(1.0f + r22 - r00 - r11);
        q[0] = (m.m[1] - m.m[4]) / s;
        q[1] = (m.m[8] + m.m[2]) / s;
        q[2] = (m.m[9] + m.m[6]) / s;
        q[3] = 0.25f * s;
    }
    if (q[0] < 0.0f)
        for (int i = 0; i < 4; i++) q[i] = -q[i];
    quat_normalize(q);
}

// Location, rotation (orthonormal 3x3 in a mat4) and scale of an affine matrix, as Blender's mat4_to_loc_rot_size:
// a mirrored matrix gets a negative scale on every axis.
static inline void mat4_decompose(mat4 m, vec3* loc, mat4* rot, vec3* scale) {
    vec3 c[3];
    for (int i = 0; i < 3; i++) c[i] = v3(m.m[i * 4], m.m[i * 4 + 1], m.m[i * 4 + 2]);
    vec3 s = v3(v3_len(c[0]), v3_len(c[1]), v3_len(c[2]));
    if (mat4_det3(m) < 0.0f) s = v3_scale(s, -1.0f);
    mat4 r = mat4_identity();
    for (int i = 0; i < 3; i++) {
        float k = fabsf(v3_get(s, i)) > 1e-12f ? 1.0f / v3_get(s, i) : 0.0f;
        r.m[i * 4] = c[i].x * k;
        r.m[i * 4 + 1] = c[i].y * k;
        r.m[i * 4 + 2] = c[i].z * k;
    }
    if (loc) *loc = v3(m.m[12], m.m[13], m.m[14]);
    if (rot) *rot = r;
    if (scale) *scale = s;
}

// Euler XYZ of a rotation, each angle the one closest to old (Blender's compatible Euler: no 360-degree jumps).
static inline vec3 mat4_to_euler_compat(mat4 r, vec3 old) {
    vec3 e = mat4_to_euler_xyz(r);
    for (int i = 0; i < 3; i++) {
        float a = v3_get(e, i), o = v3_get(old, i);
        a += 2.0f * TL_PI * roundf((o - a) / (2.0f * TL_PI));
        v3_set(&e, i, a);
    }
    return e;
}

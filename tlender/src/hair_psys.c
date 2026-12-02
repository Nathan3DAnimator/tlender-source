// Blender's legacy hair particles, strand by strand (hair_psys.h). Every step follows the order and the float math of
// Blender's particle code (distribution, path cache, child paths and modifiers) so the strands match its evaluated
// ones; what is not reproduced is flagged (HairPsysStrands.approx) and listed in notas-dev.
#include "hair_psys.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "hair.h"
#include "mod_ops.h"
#include "modifier.h"
#include "nodes.h"
#include "platform.h"

#include "hair_psys_tables.inc"
#include "hair_psys_util.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#ifndef M_PI_2
#define M_PI_2 1.57079632679489661923
#endif
#ifndef M_SQRT2
#define M_SQRT2 1.41421356237309504880
#endif

// ---------------------------------------------------------------------------------------------------------------------
// Blender's math (BLI_math), with its operation order
// ---------------------------------------------------------------------------------------------------------------------

static inline void cp3(float r[3], const float a[3]) { r[0] = a[0], r[1] = a[1], r[2] = a[2]; }
static inline void zero3(float r[3]) { r[0] = r[1] = r[2] = 0.0f; }
static inline void add3(float r[3], const float a[3]) { r[0] += a[0], r[1] += a[1], r[2] += a[2]; }
static inline void sub3(float r[3], const float a[3], const float b[3]) { r[0] = a[0] - b[0], r[1] = a[1] - b[1], r[2] = a[2] - b[2]; }
static inline void mul3(float r[3], float f) { r[0] *= f, r[1] *= f, r[2] *= f; }
static inline void madd3(float r[3], const float a[3], float f) { r[0] += a[0] * f, r[1] += a[1] * f, r[2] += a[2] * f; }
static inline float dot3(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static inline float len3(const float a[3]) { return sqrtf(dot3(a, a)); }
static inline float lenv3(const float a[3], const float b[3]) {
    float d[3];
    sub3(d, a, b);
    return len3(d);
}
static inline void cross3(float r[3], const float a[3], const float b[3]) {
    r[0] = a[1] * b[2] - a[2] * b[1];
    r[1] = a[2] * b[0] - a[0] * b[2];
    r[2] = a[0] * b[1] - a[1] * b[0];
}
static float norm3(float v[3]) { // normalize_v3: returns the length
    float d = dot3(v, v);
    if (d > 1.0e-35f) {
        d = sqrtf(d);
        mul3(v, 1.0f / d);
    } else {
        zero3(v);
        d = 0.0f;
    }
    return d;
}
static inline void interp3(float r[3], const float a[3], const float b[3], float t) {
    float s = 1.0f - t;
    r[0] = s * a[0] + t * b[0], r[1] = s * a[1] + t * b[1], r[2] = s * a[2] + t * b[2];
}
static inline void interp4v3(float r[3], const float a[3], const float b[3], const float c[3], const float d[3], const float w[4]) {
    for (int k = 0; k < 3; k++) r[k] = a[k] * w[0] + b[k] * w[1] + c[k] * w[2] + d[k] * w[3];
}
static void project3(float r[3], const float p[3], const float v[3]) {
    float d = dot3(v, v);
    if (d == 0.0f) {
        zero3(r);
        return;
    }
    float m = dot3(p, v) / d;
    r[0] = m * v[0], r[1] = m * v[1], r[2] = m * v[2];
}
static float saacos(float f) { return f <= -1.0f ? (float)M_PI : (f >= 1.0f ? 0.0f : acosf(f)); }

// Matrices as Blender's float[4][4]: m[column][row]
typedef float m44[4][4];
typedef float m33[3][3];

static void m44_from(m44 r, mat4 a) {
    for (int c = 0; c < 4; c++)
        for (int k = 0; k < 4; k++) r[c][k] = a.m[c * 4 + k];
}
static void m44_mul_v3(const m44 m, float r[3]) { // mul_m4_v3
    float x = r[0], y = r[1];
    r[0] = x * m[0][0] + y * m[1][0] + m[2][0] * r[2] + m[3][0];
    r[1] = x * m[0][1] + y * m[1][1] + m[2][1] * r[2] + m[3][1];
    r[2] = x * m[0][2] + y * m[1][2] + m[2][2] * r[2] + m[3][2];
}
static void m44_mul3_v3(const m44 m, float r[3]) { // mul_mat3_m4_v3
    float x = r[0], y = r[1];
    r[0] = x * m[0][0] + y * m[1][0] + m[2][0] * r[2];
    r[1] = x * m[0][1] + y * m[1][1] + m[2][1] * r[2];
    r[2] = x * m[0][2] + y * m[1][2] + m[2][2] * r[2];
}
static void m44_mul(m44 r, const m44 a, const m44 b) { // mul_m4_m4m4: r = a * b
    m44 t;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) t[i][j] = b[i][0] * a[0][j] + b[i][1] * a[1][j] + b[i][2] * a[2][j] + b[i][3] * a[3][j];
    memcpy(r, t, sizeof t);
}
static void m33_mul_v3(const m33 m, float r[3]) {
    float x = r[0], y = r[1];
    r[0] = x * m[0][0] + y * m[1][0] + m[2][0] * r[2];
    r[1] = x * m[0][1] + y * m[1][1] + m[2][1] * r[2];
    r[2] = x * m[0][2] + y * m[1][2] + m[2][2] * r[2];
}
static void axis_angle_norm_m33(m33 m, const float n[3], float angle) { // axis_angle_normalized_to_mat3
    float s = sinf(angle), c = cosf(angle), ic = 1.0f - c;
    float n00 = n[0] * n[0] * ic, n11 = n[1] * n[1] * ic, n22 = n[2] * n[2] * ic;
    float n01 = n[0] * n[1] * ic, n02 = n[0] * n[2] * ic, n12 = n[1] * n[2] * ic;
    float n0 = n[0] * s, n1 = n[1] * s, n2 = n[2] * s;
    m[0][0] = n00 + c, m[0][1] = n01 + n2, m[0][2] = n02 - n1;
    m[1][0] = n01 - n2, m[1][1] = n11 + c, m[1][2] = n12 + n0;
    m[2][0] = n02 + n1, m[2][1] = n12 - n0, m[2][2] = n22 + c;
}
static void rotate_v3(float r[3], const float p[3], const float axis[3], float angle) { // rotate_v3_v3v3fl
    float a[3];
    cp3(a, axis);
    norm3(a);
    float c = cosf(angle), s = sinf(angle);
    r[0] = ((c + (1 - c) * a[0] * a[0]) * p[0]) + (((1 - c) * a[0] * a[1] - a[2] * s) * p[1]) +
           (((1 - c) * a[0] * a[2] + a[1] * s) * p[2]);
    r[1] = (((1 - c) * a[0] * a[1] + a[2] * s) * p[0]) + ((c + (1 - c) * a[1] * a[1]) * p[1]) +
           (((1 - c) * a[1] * a[2] - a[0] * s) * p[2]);
    r[2] = (((1 - c) * a[0] * a[2] - a[1] * s) * p[0]) + (((1 - c) * a[1] * a[2] + a[0] * s) * p[1]) +
           ((c + (1 - c) * a[2] * a[2]) * p[2]);
}

// Quaternions (w, x, y, z)
static void qt_unit(float q[4]) { q[0] = 1.0f, q[1] = q[2] = q[3] = 0.0f; }
static void qt_mul(float q[4], const float a[4], const float b[4]) {
    float t0 = a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3];
    float t1 = a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2];
    float t2 = a[0] * b[2] + a[2] * b[0] + a[3] * b[1] - a[1] * b[3];
    q[3] = a[0] * b[3] + a[3] * b[0] + a[1] * b[2] - a[2] * b[1];
    q[0] = t0, q[1] = t1, q[2] = t2;
}
static void qt_mul_v3(const float q[4], float r[3]) {
    float t0 = -q[1] * r[0] - q[2] * r[1] - q[3] * r[2];
    float t1 = q[0] * r[0] + q[2] * r[2] - q[3] * r[1];
    float t2 = q[0] * r[1] + q[3] * r[0] - q[1] * r[2];
    r[2] = q[0] * r[2] + q[1] * r[1] - q[2] * r[0];
    r[0] = t1, r[1] = t2;
    t1 = t0 * -q[1] + r[0] * q[0] - r[1] * q[3] + r[2] * q[2];
    t2 = t0 * -q[2] + r[1] * q[0] - r[2] * q[1] + r[0] * q[3];
    r[2] = t0 * -q[3] + r[2] * q[0] - r[0] * q[2] + r[1] * q[1];
    r[0] = t1, r[1] = t2;
}
static void axis_angle_qt(float q[4], const float axis[3], float angle) {
    float n[3];
    cp3(n, axis);
    if (norm3(n) == 0.0f) {
        qt_unit(q);
        return;
    }
    float phi = 0.5f * angle, si = sinf(phi), co = cosf(phi);
    q[0] = co, q[1] = n[0] * si, q[2] = n[1] * si, q[3] = n[2] * si;
}
static void qt_to_m33(m33 m, const float q[4]) {
    double q0 = M_SQRT2 * (double)q[0], q1 = M_SQRT2 * (double)q[1], q2 = M_SQRT2 * (double)q[2], q3 = M_SQRT2 * (double)q[3];
    double qda = q0 * q1, qdb = q0 * q2, qdc = q0 * q3, qaa = q1 * q1, qab = q1 * q2, qac = q1 * q3, qbb = q2 * q2,
           qbc = q2 * q3, qcc = q3 * q3;
    m[0][0] = (float)(1.0 - qbb - qcc), m[0][1] = (float)(qdc + qab), m[0][2] = (float)(-qdb + qac);
    m[1][0] = (float)(-qdc + qab), m[1][1] = (float)(1.0 - qaa - qcc), m[1][2] = (float)(qda + qbc);
    m[2][0] = (float)(qdb + qac), m[2][1] = (float)(-qda + qbc), m[2][2] = (float)(1.0 - qaa - qbb);
}
static bool m33_invert(m33 r, const m33 a) {
    float det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[1][0] * (a[0][1] * a[2][2] - a[0][2] * a[2][1]) +
                a[2][0] * (a[0][1] * a[1][2] - a[0][2] * a[1][1]);
    if (det == 0.0f) {
        memset(r, 0, sizeof(m33));
        return false;
    }
    m33 adj;
    adj[0][0] = a[1][1] * a[2][2] - a[1][2] * a[2][1];
    adj[0][1] = -a[0][1] * a[2][2] + a[0][2] * a[2][1];
    adj[0][2] = a[0][1] * a[1][2] - a[0][2] * a[1][1];
    adj[1][0] = -a[1][0] * a[2][2] + a[1][2] * a[2][0];
    adj[1][1] = a[0][0] * a[2][2] - a[0][2] * a[2][0];
    adj[1][2] = -a[0][0] * a[1][2] + a[0][2] * a[1][0];
    adj[2][0] = a[1][0] * a[2][1] - a[1][1] * a[2][0];
    adj[2][1] = -a[0][0] * a[2][1] + a[0][1] * a[2][0];
    adj[2][2] = a[0][0] * a[1][1] - a[0][1] * a[1][0];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) r[i][j] = adj[i][j] / det;
    return true;
}
static void mat3_to_quat_legacy(float q[4], const m33 wmat) {
    m33 mat, matr, matn;
    memcpy(mat, wmat, sizeof mat);
    for (int i = 0; i < 3; i++) norm3(mat[i]);
    float nor[3] = { mat[2][1], -mat[2][0], 0.0f };
    norm3(nor);
    float co = mat[2][2];
    float angle = 0.5f * saacos(co);
    co = cosf(angle);
    float si = sinf(angle);
    float q1[4] = { co, -nor[0] * si, -nor[1] * si, -nor[2] * si }, q2[4];
    qt_to_m33(matr, q1);
    m33_invert(matn, matr);
    m33_mul_v3(matn, mat[0]);
    angle = 0.5f * atan2f(mat[0][1], mat[0][0]);
    co = cosf(angle);
    si = sinf(angle);
    q2[0] = co, q2[1] = 0.0f, q2[2] = 0.0f, q2[3] = si;
    qt_mul(q, q1, q2);
}
static void interp_qt(float r[4], const float a[4], const float b[4], float t) { // interp_qt_qtqt
    float quat[4], cosom = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    if (cosom < 0.0f) {
        cosom = -cosom;
        for (int k = 0; k < 4; k++) quat[k] = -a[k];
    } else {
        for (int k = 0; k < 4; k++) quat[k] = a[k];
    }
    float w0, w1;
    if (1.0f - cosom > 0.0001f) {
        float omega = acosf(cosom), sinom = sinf(omega);
        w0 = sinf((1.0f - t) * omega) / sinom;
        w1 = sinf(t * omega) / sinom;
    } else {
        w0 = 1.0f - t, w1 = t;
    }
    for (int k = 0; k < 4; k++) r[k] = w0 * quat[k] + w1 * b[k];
}

// ---------------------------------------------------------------------------------------------------------------------
// Random numbers: BLI_rng (drand48) and the particle tables (psys_init_rng)
// ---------------------------------------------------------------------------------------------------------------------

#define FRAND_COUNT 1024
static float g_frand_base[FRAND_COUNT];
static uint32_t g_frand_off[FRAND_COUNT], g_frand_mul[FRAND_COUNT];
static volatile int32_t g_frand_state; // 0 none, 1 being made, 2 ready
static void frand_init(void) {
    BRng r;
    rng_srandom(&r, 5831);
    for (int i = 0; i < FRAND_COUNT; i++) {
        g_frand_base[i] = rng_float(&r);
        g_frand_off[i] = (uint32_t)rng_int(&r);
        g_frand_mul[i] = (uint32_t)rng_int(&r);
    }
}
static void frand_ensure(void) {
    if (tl_atomic_load(&g_frand_state) == 2) return;
    if (tl_atomic_cas(&g_frand_state, 0, 1)) {
        frand_init();
        tl_atomic_store(&g_frand_state, 2);
    } else {
        while (tl_atomic_load(&g_frand_state) != 2) {}
    }
}
static inline float psys_frand(int pseed, uint32_t seed) {
    uint32_t off = g_frand_off[(uint32_t)pseed % FRAND_COUNT], mul = g_frand_mul[(uint32_t)pseed % FRAND_COUNT];
    return g_frand_base[(off + seed * mul) % FRAND_COUNT];
}
static inline void psys_frand_vec(int pseed, uint32_t seed, float v[3]) {
    uint32_t off = g_frand_off[(uint32_t)pseed % FRAND_COUNT], mul = g_frand_mul[(uint32_t)pseed % FRAND_COUNT];
    v[0] = g_frand_base[(off + (seed + 0) * mul) % FRAND_COUNT];
    v[1] = g_frand_base[(off + (seed + 1) * mul) % FRAND_COUNT];
    v[2] = g_frand_base[(off + (seed + 2) * mul) % FRAND_COUNT];
}

// ---------------------------------------------------------------------------------------------------------------------
// Noise: Blender's improved Perlin (newPerlin), generic turbulence and Voronoi
// ---------------------------------------------------------------------------------------------------------------------

static inline float npfade(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }
static inline float nlerp(float t, float a, float b) { return a + t * (b - a); }
static inline float ngrad(int hv, float x, float y, float z) {
    int h = hv & 15;
    float u = h < 8 ? x : y, v = h < 4 ? y : (h == 12 || h == 14 ? x : z);
    return ((h & 1) == 0 ? u : -u) + ((h & 2) == 0 ? v : -v);
}
static float new_perlin(float x, float y, float z) {
    const uint8_t* hash = k_noise_hash;
    float u = floorf(x), v = floorf(y), w = floorf(z);
    int X = ((int)u) & 255, Y = ((int)v) & 255, Z = ((int)w) & 255;
    x -= u, y -= v, z -= w;
    u = npfade(x), v = npfade(y), w = npfade(z);
    int A = hash[X] + Y, AA = hash[A] + Z, AB = hash[A + 1] + Z;
    int B = hash[X + 1] + Y, BA = hash[B] + Z, BB = hash[B + 1] + Z;
    return nlerp(w,
                 nlerp(v, nlerp(u, ngrad(hash[AA], x, y, z), ngrad(hash[BA], x - 1, y, z)),
                       nlerp(u, ngrad(hash[AB], x, y - 1, z), ngrad(hash[BB], x - 1, y - 1, z))),
                 nlerp(v, nlerp(u, ngrad(hash[AA + 1], x, y, z - 1), ngrad(hash[BA + 1], x - 1, y, z - 1)),
                       nlerp(u, ngrad(hash[AB + 1], x, y - 1, z - 1), ngrad(hash[BB + 1], x - 1, y - 1, z - 1))));
}
static inline float new_perlin_u(float x, float y, float z) { return 0.5f + 0.5f * new_perlin(x, y, z); }

// BLI_noise_generic_turbulence(size, x, y, z, oct 2, soft, new Perlin)
static float turbulence2(float size, float x, float y, float z) {
    if (size != 0.0f) {
        size = 1.0f / size;
        x *= size, y *= size, z *= size;
    }
    float sum = 0.0f, amp = 1.0f, fscale = 1.0f;
    for (int i = 0; i <= 2; i++, amp *= 0.5f, fscale *= 2.0f) sum += new_perlin_u(fscale * x, fscale * y, fscale * z) * amp;
    return sum * ((float)(1 << 2) / (float)((1 << 3) - 1));
}

// BLI_noise_voronoi with the real distance: the nearest feature point only (da[0], pa[0..2])
static void voronoi_nearest(float x, float y, float z, float pa[3]) {
    int xi = (int)floorf(x), yi = (int)floorf(y), zi = (int)floorf(z);
    float d0 = 1e10f;
    for (int xx = xi - 1; xx <= xi + 1; xx++)
        for (int yy = yi - 1; yy <= yi + 1; yy++)
            for (int zz = zi - 1; zz <= zi + 1; zz++) {
                const float* p = k_noise_pnt + 3 * k_noise_hash[(k_noise_hash[(k_noise_hash[zz & 255] + yy) & 255] + xx) & 255];
                float xd = x - (p[0] + (float)xx), yd = y - (p[1] + (float)yy), zd = z - (p[2] + (float)zz);
                float d = sqrtf(xd * xd + yd * yd + zd * zd);
                if (d < d0) {
                    d0 = d;
                    pa[0] = p[0] + (float)xx, pa[1] = p[1] + (float)yy, pa[2] = p[2] + (float)zz;
                }
            }
}

// ---------------------------------------------------------------------------------------------------------------------
// Data
// ---------------------------------------------------------------------------------------------------------------------

HairPsys* hair_psys_new(void) {
    HairPsys* p = calloc(1, sizeof *p);
    if (!p) return NULL;
    p->childtype = HPSYS_CHILD_INTERPOLATED;
    p->child_nbr = 10, p->ren_child_nbr = 100;
    p->draw_step = 2, p->ren_step = 3;
    p->from = 1;
    p->flag = HPSYS_TRAND;
    p->childrad = 0.2f, p->childflat = 0.0f;
    p->clump_noise_size = 1.0f;
    p->rough1_size = 1.0f, p->rough2_size = 1.0f, p->rough_end_shape = 1.0f;
    p->kink_amp = 0.2f, p->kink_freq = 2.0f, p->kink_axis = 2, p->kink_extra_steps = 4;
    p->clength = 1.0f;
    p->parting_min = 0.0f, p->parting_max = 0.0f;
    p->path_start = 0.0f, p->path_end = 1.0f;
    p->rad_root = 1.0f, p->rad_tip = 0.0f, p->rad_scale = 0.01f;
    for (int k = 0; k < 16; k++) p->world[k] = (k % 5) == 0 ? 1.0f : 0.0f;
    p->texspace_auto = true;
    p->texsize[0] = p->texsize[1] = p->texsize[2] = 1.0f;
    return p;
}

HairPsys* hair_psys_copy(const HairPsys* p) {
    if (!p) return NULL;
    HairPsys* r = malloc(sizeof *r);
    if (!r) return NULL;
    *r = *p;
    r->pa = NULL, r->key_time = NULL;
    if (p->parent_count && p->pa) {
        r->pa = malloc(sizeof *r->pa * p->parent_count);
        if (r->pa) memcpy(r->pa, p->pa, sizeof *r->pa * p->parent_count);
        else r->parent_count = 0;
    }
    if (p->key_time_count && p->key_time) {
        r->key_time = malloc(sizeof *r->key_time * p->key_time_count);
        if (r->key_time) memcpy(r->key_time, p->key_time, sizeof *r->key_time * p->key_time_count);
        else r->key_time_count = 0;
    }
    return r;
}

void hair_psys_free(HairPsys* p) {
    if (!p) return;
    free(p->pa);
    free(p->key_time);
    free(p);
}

void hair_psys_strands_free(HairPsysStrands* s) {
    free(s->pts);
    free(s->n);
    free(s->tri);
    free(s->bary);
    free(s->len);
    memset(s, 0, sizeof *s);
}

float hair_psys_radius(const HairPsys* p, float t, bool last) {
    float r = p->rad_scale * 0.5f, root = r * p->rad_root, tip = r * p->rad_tip;
    if (last && (p->flag & HPSYS_CLOSE_TIP)) return 0.0f;
    float radius = 1.0f - t;
    if (p->shape != 0.0f) radius = p->shape < 0.0f ? powf(radius, 1.0f + p->shape) : powf(radius, 1.0f / (1.0f - p->shape));
    return radius * (root - tip) + tip;
}

// ---------------------------------------------------------------------------------------------------------------------
// The legacy faces
// ---------------------------------------------------------------------------------------------------------------------

HairTessFace* hair_tessfaces(const Mesh* m, uint32_t* count) {
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t k = m->face_size[f];
        n += k <= 4 ? 1 : k - 2;
    }
    HairTessFace* t = calloc(n ? n : 1, sizeof *t);
    if (!t) return NULL;
    uint32_t i = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t k = m->face_size[f], s = m->face_start[f];
        if (k <= 4) {
            HairTessFace* x = &t[i++];
            x->nv = (int)k;
            x->face = f;
            for (uint32_t q = 0; q < k; q++) x->v[q] = m->loops[s + q];
            if (k == 3 && x->v[2] == 0) { // test_index_face: no vertex 0 at the last corner
                uint32_t a = x->v[0], b = x->v[1], c0 = x->v[2];
                x->v[0] = b, x->v[1] = c0, x->v[2] = a;
            } else if (k == 4 && (x->v[2] == 0 || x->v[3] == 0)) {
                uint32_t a = x->v[0], b = x->v[1];
                x->v[0] = x->v[2], x->v[1] = x->v[3], x->v[2] = a, x->v[3] = b;
            }
        } else {
            for (uint32_t q = 1; q + 1 < k; q++) {
                HairTessFace* x = &t[i++];
                x->nv = 3;
                x->face = f;
                x->v[0] = m->loops[s], x->v[1] = m->loops[s + q], x->v[2] = m->loops[s + q + 1];
                x->fan = true;
            }
        }
    }
    *count = n;
    return t;
}

static void tf_point(const Mesh* m, const HairTessFace* tf, const float w[4], float r[3]) { // psys_interpolate_face
    zero3(r);
    for (int k = 0; k < tf->nv; k++) {
        vec3 c = m->co[tf->v[k]];
        r[0] += c.x * w[k], r[1] += c.y * w[k], r[2] += c.z * w[k];
    }
}

// psys_mat_hair_to_object as Blender's float[4][4]
static void hair_mat(const Mesh* m, const HairTessFace* tf, const float fuv[4], m44 r) {
    float v1[3], v2[3], v3[3];
    vec3 a = m->co[tf->v[0]], b = m->co[tf->v[1]], c = m->co[tf->v[2]];
    v1[0] = a.x, v1[1] = a.y, v1[2] = a.z, v2[0] = b.x, v2[1] = b.y, v2[2] = b.z, v3[0] = c.x, v3[1] = c.y, v3[2] = c.z;
    memset(r, 0, sizeof(m44));
    r[3][3] = 1.0f;
    float n1[3], n2[3]; // normal_tri_v3
    sub3(n1, v1, v2);
    sub3(n2, v2, v3);
    cross3(r[2], n1, n2);
    norm3(r[2]);
    sub3(r[1], v2, v1);
    norm3(r[1]);
    cross3(r[0], r[1], r[2]);
    tf_point(m, tf, fuv, r[3]);
}

mat4 hair_psys_frame(const Mesh* m, const HairTessFace* tf, const float fuv[4]) {
    m44 a;
    hair_mat(m, tf, fuv, a);
    mat4 r;
    for (int c = 0; c < 4; c++)
        for (int k = 0; k < 4; k++) r.m[c * 4 + k] = a[c][k];
    return r;
}

static float area_tri(const float a[3], const float b[3], const float c[3]) {
    float d1[3], d2[3], n[3];
    sub3(d1, b, a);
    sub3(d2, c, a);
    cross3(n, d1, d2);
    return len3(n) / 2.0f;
}
static float area_quad(const float v1[3], const float v2[3], const float v3[3], const float v4[3]) { // area_quad_v3
    // by the diagonals (measured: the sum of the two triangles picks other faces on the WitheredBonnie's curved quads)
    float d1[3], d2[3], n[3];
    sub3(d1, v2, v4);
    sub3(d2, v3, v1);
    cross3(n, d1, d2);
    return len3(n) * 0.5f;
}

// interp_weights_poly_v3 (mean value coordinates) of a unit square, z = 0
static void weights_quad(float w[4], const float co[3]) {
    static const float v[4][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 1, 0 }, { 0, 1, 0 } };
    const float eps = 1e-5f, eps_sq = eps * eps;
    float d[4][3], len[4];
    for (int i = 0; i < 4; i++) {
        sub3(d[i], v[i], co);
        len[i] = len3(d[i]);
        if (len[i] * len[i] < eps_sq) { // on a corner
            for (int k = 0; k < 4; k++) w[k] = k == i ? 1.0f : 0.0f;
            return;
        }
    }
    for (int i = 0; i < 4; i++) { // on an edge: linear between its corners
        int j = (i + 1) % 4;
        float e[3], p[3];
        sub3(e, v[j], v[i]);
        sub3(p, co, v[i]);
        float el = dot3(e, e), t = dot3(p, e) / el;
        float q[3] = { v[i][0] + e[0] * t - co[0], v[i][1] + e[1] * t - co[1], v[i][2] + e[2] * t - co[2] };
        if (t > 0.0f && t < 1.0f && dot3(q, q) < eps_sq) {
            for (int k = 0; k < 4; k++) w[k] = 0.0f;
            w[i] = 1.0f - t, w[j] = t;
            return;
        }
    }
    float ht[4], tot = 0.0f;
    for (int i = 0; i < 4; i++) {
        int j = (i + 1) % 4;
        float c[3];
        cross3(c, d[i], d[j]);
        float area = len3(c), r = 0.0f;
        if (area != 0.0f) {
            float dt = dot3(d[i], d[j]), l = len[i] * len[j];
            r = (l - dt) / area;
            if (!isfinite(r)) r = 0.0f;
        }
        ht[i] = r;
    }
    for (int i = 0; i < 4; i++) {
        int prev = (i + 3) % 4;
        w[i] = (ht[prev] + ht[i]) / len[i];
        tot += w[i];
    }
    if (tot != 0.0f)
        for (int i = 0; i < 4; i++) w[i] *= 1.0f / tot;
}

// psys_uv_to_w
static void uv_to_w(float s, float t, bool quad, float w[4]) {
    if (!quad) {
        if (s + t > 1.0f) {
            s = 1.0f - s;
            t = 1.0f - t;
        }
        // interp_weights_tri_v3 of (s, t): measured against Blender, the weights are (s, 1 - s - t, t)
        float co[3] = { s, t, 0 };
        static const float v[3][3] = { { 1, 0, 0 }, { 0, 0, 0 }, { 0, 1, 0 } };
        // barycentric_weights with the z axis dominant: signed 2D areas
        float w0 = (v[1][0] - co[0]) * (v[2][1] - co[1]) - (v[2][0] - co[0]) * (v[1][1] - co[1]);
        float w1 = (v[2][0] - co[0]) * (v[0][1] - co[1]) - (v[0][0] - co[0]) * (v[2][1] - co[1]);
        float w2 = (v[0][0] - co[0]) * (v[1][1] - co[1]) - (v[1][0] - co[0]) * (v[0][1] - co[1]);
        float tot = w0 + w1 + w2;
        if (fabsf(tot) > 1.1920928955078125e-07f) {
            w[0] = w0 / tot, w[1] = w1 / tot, w[2] = w2 / tot;
        } else {
            w[0] = w[1] = w[2] = 1.0f / 3.0f;
        }
        w[3] = 0.0f;
        return;
    }
    float co[3] = { s, t, 0 };
    weights_quad(w, co);
}

// ---------------------------------------------------------------------------------------------------------------------
// The strands
// ---------------------------------------------------------------------------------------------------------------------

typedef struct PKey { // ParticleCacheKey
    float co[3], vel[3], rot[4], time;
} PKey;

typedef struct Child { // ChildParticle
    int num, parent;
    int pa[4];
    float w[4], fuv[4], foffset;
} Child;

typedef struct Gen {
    const HairPsys* p;
    const Hair* h;
    const Mesh* m;
    m44 obmat;
    float texloc[3], texsize[3];
    HairTessFace* tf;
    uint32_t ntf;
    int totpart, totchild, totparent, segments, extra, keys; // keys per strand
    PKey* pcache;          // totpart * keys
    m44* phairmat;         // per parent: hair to world
    float (*porco)[3];     // per parent: its root's orco (normalized texture space)
    PKey* ccache;          // totchild * keys
    int* csegs;            // per child: its segments (-1 hidden)
    Child* child;
    const float* vg[HPSYS_VG_COUNT]; // per vertex weights (inverted when vg_neg)
    float* vg_mem[HPSYS_VG_COUNT];
    struct Node* curve_node[3]; // clump, rough, twist
    bool between;
} Gen;

static float curve_eval(const Gen* g, int which, float x) {
    const struct Node* n = g->curve_node[which];
    return n ? node_curve_eval_channel(n, 0, x) : 1.0f;
}

static struct Node* curve_make(const HairPsysCurve* c) {
    if (c->count < 1) return NULL;
    Node* n = calloc(1, sizeof *n);
    if (!n) return NULL;
    node_init(n, NODE_FLOAT_CURVE);
    n->ramp_count = 0;
    for (int i = 0; i < c->count && i < RAMP_MAX_STOPS; i++) {
        float* r = n->ramp[n->ramp_count++];
        r[0] = c->x[i], r[1] = c->y[i], r[2] = 0.0f, r[3] = (float)c->handle[i], r[4] = 0.0f;
    }
    n->prop[0] = c->extrapolate ? 1 : 0;
    return n;
}

// The particles' orco (textures, roughness 1, the clump noise, the virtual parents' search): the emitter's mesh has no
// ORCO layer for them, so Blender copies the point itself (object space at rest; measured: normalizing it to the texture
// space made roughness 1 and the clump noise 1-2 cm off).

// Where the interpolated children search their 3 nearest parents: the point taken from its orco "back" by the texture
// space (BKE_mesh_orco_verts_transform with invert, applied to the object-space point): co * size + location. Measured on
// the WitheredBonnie (a flat patch: an anisotropic box), the plain distance picked other parents for 3/4 of the children.
static void kd_space(const Gen* g, float co[3]) {
    for (int k = 0; k < 3; k++) co[k] = co[k] * g->texsize[k] + g->texloc[k];
}

static float vg_value(const Gen* g, int vg, const HairTessFace* tf, const float fuv[4]) {
    const float* w = g->vg[vg];
    float r = 0.0f;
    for (int k = 0; k < tf->nv; k++) r += w[tf->v[k]] * fuv[k];
    return r;
}

// The parents' path cache (psys_cache_paths)
static void parent_path(Gen* g, int p) {
    const HairPsys* ps = g->p;
    const HairGuides* gd = &g->h->guides;
    uint32_t a = gd->start[p], nk = gd->start[p + 1] - a;
    PKey* ca = g->pcache + (size_t)p * g->keys;
    memset(ca, 0, sizeof *ca * g->keys);
    const HairTessFace* tf = &g->tf[ps->pa[p].num];
    m44 hm;
    hair_mat(g->m, tf, ps->pa[p].fuv, hm);
    m44_mul(g->phairmat[p], g->obmat, hm);
    float wroot[3];
    tf_point(g->m, tf, ps->pa[p].fuv, wroot);
    cp3(g->porco[p], wroot);
    // key times
    float tbuf[256];
    const float* kt = NULL;
    if (ps->key_time && ps->key_time_count == gd->pt_count) kt = ps->key_time + a;
    if (!kt) {
        for (uint32_t k = 0; k < nk && k < 256; k++) tbuf[k] = nk > 1 ? (float)k / (float)(nk - 1) * 100.0f : 0.0f;
        kt = tbuf;
    }
    float birth = kt[0], die = kt[nk - 1];
    if (ps->flag & HPSYS_ABS_PATH_TIME) {
        birth = fmaxf(birth, ps->path_start);
        die = fminf(die, ps->path_end);
    } else {
        float tb = birth;
        birth = tb + ps->path_start * (kt[nk - 1] - tb);
        die = tb + ps->path_end * (kt[nk - 1] - tb);
    }
    if (birth >= die) {
        for (int k = 0; k < g->keys; k++) {
            vec3 q = gd->pts[a];
            ca[k].co[0] = q.x, ca[k].co[1] = q.y, ca[k].co[2] = q.z;
            m44_mul_v3(g->obmat, ca[k].co);
        }
        return;
    }
    uint32_t k1 = 1; // hkey[1]
    bool bspline = (ps->flag & HPSYS_BSPLINE) != 0;
    for (int k = 0; k <= g->segments; k++) {
        float time = (float)k / (float)g->segments;
        float t = birth + time * (die - birth);
        while (k1 < nk - 1 && kt[k1] < t) k1++;
        uint32_t k0 = k1 - 1;
        uint32_t km = k0 > 0 ? k0 - 1 : k0, kp = k1 < nk - 1 ? k1 + 1 : k1;
        float dfra = kt[k1] - kt[k0];
        float kt01 = (t - kt[k0]) / dfra;
        float w[4], t2 = kt01 * kt01, t3 = t2 * kt01;
        if (bspline) {
            w[0] = -0.16666666f * t3 + 0.5f * t2 - 0.5f * kt01 + 0.16666666f;
            w[1] = 0.5f * t3 - t2 + 0.66666666f;
            w[2] = -0.5f * t3 + 0.5f * t2 + 0.5f * kt01 + 0.16666666f;
            w[3] = 0.16666666f * t3;
        } else {
            const float fc = 0.71f;
            w[0] = -fc * t3 + 2.0f * fc * t2 - fc * kt01;
            w[1] = (2.0f - fc) * t3 + (fc - 3.0f) * t2 + 1.0f;
            w[2] = (fc - 2.0f) * t3 + (3.0f - 2.0f * fc) * t2 + fc * kt01;
            w[3] = fc * t3 - fc * t2;
        }
        // the guides' points are the hair keys in the object's space (hair space x the frame: the same interpolation)
        float c[4][3];
        uint32_t ks[4] = { km, k0, k1, kp };
        for (int q = 0; q < 4; q++) {
            vec3 v = gd->pts[a + ks[q]];
            c[q][0] = v.x, c[q][1] = v.y, c[q][2] = v.z;
        }
        interp4v3(ca[k].co, c[0], c[1], c[2], c[3], w);
        m44_mul_v3(g->obmat, ca[k].co);
    }
    // rotation & velocity
    float prev_tangent[3] = { 0, 0, 0 };
    for (int k = 1; k <= g->segments; k++) {
        PKey *k0 = &ca[k], *km = &ca[k - 1];
        if (k == 1) {
            sub3(prev_tangent, k0->co, km->co);
            norm3(prev_tangent);
            qt_unit(km->rot);
        } else {
            PKey* k2 = &ca[k - 2];
            float tangent[3], normal[3], q[4];
            sub3(tangent, k0->co, km->co);
            norm3(tangent);
            float cosangle = dot3(tangent, prev_tangent);
            if (cosangle > 0.999999f) {
                memcpy(km->rot, k2->rot, sizeof km->rot);
            } else {
                float angle = saacos(cosangle);
                cross3(normal, prev_tangent, tangent);
                axis_angle_qt(q, normal, angle);
                qt_mul(km->rot, q, k2->rot);
            }
            cp3(prev_tangent, tangent);
        }
        if (k == g->segments) memcpy(k0->rot, km->rot, sizeof k0->rot);
        sub3(k0->vel, k0->co, km->co);
        if (k == 1) cp3(km->vel, k0->vel);
        k0->time = (float)k / (float)g->segments;
    }
    m33 rotmat;
    for (int k = 0; k < 3; k++) rotmat[0][k] = g->phairmat[p][2][k], rotmat[1][k] = g->phairmat[p][1][k], rotmat[2][k] = g->phairmat[p][0][k];
    mat3_to_quat_legacy(ca[0].rot, rotmat);
}

static int bsearch_sum(const float* sum, int n, float value) { // distribute_binary_search
    int mid, low = 0, high = n - 1;
    if (high == low) return low;
    if (sum[low] >= value) return low;
    if (sum[high - 1] < value) return high;
    while (low < high) {
        mid = (low + high) / 2;
        if (sum[mid] >= value && sum[mid - 1] < value) return mid;
        if (sum[mid] > value) high = mid - 1;
        else low = mid + 1;
    }
    return low;
}

static const HairTessFace* g_sort_tf;
static int cmp_elem(const void* a, const void* b) {
    int x = *(const int*)a, y = *(const int*)b;
    uint32_t fx = g_sort_tf[x].face, fy = g_sort_tf[y].face;
    return fx < fy ? -1 : fx > fy ? 1 : (x < y ? -1 : x > y);
}

#define PSYS_RND_DIST_SKIP 3

// Interpolated children on the faces (distribute_particles_on_dm for PART_FROM_CHILD)
static bool distribute_children(Gen* g, bool* approx) {
    const HairPsys* ps = g->p;
    const Mesh* m = g->m;
    int totelem = (int)g->ntf, totpart = g->totchild;
    float* weight = calloc((size_t)totelem + 1, sizeof *weight);
    float* sum = malloc(sizeof *sum * ((size_t)totelem + 1));
    int* map = malloc(sizeof *map * ((size_t)totelem + 1));
    int* elem = malloc(sizeof *elem * ((size_t)totpart + 1));
    if (!weight || !sum || !map || !elem) {
        free(weight), free(sum), free(map), free(elem);
        return false;
    }
    float totarea = 0.0f;
    for (int i = 0; i < totelem; i++) {
        const HairTessFace* t = &g->tf[i];
        float c[4][3];
        for (int k = 0; k < t->nv; k++) c[k][0] = m->co[t->v[k]].x, c[k][1] = m->co[t->v[k]].y, c[k][2] = m->co[t->v[k]].z;
        float cur = t->nv == 4 ? area_quad(c[0], c[1], c[2], c[3]) : area_tri(c[0], c[1], c[2]);
        weight[i] = cur;
        totarea += cur;
        if (t->fan) *approx = true;
    }
    for (int i = 0; i < totelem; i++) weight[i] /= totarea;
    if (g->vg[HPSYS_VG_DENSITY]) {
        const float* vw = g->vg[HPSYS_VG_DENSITY];
        for (int i = 0; i < totelem; i++) {
            const HairTessFace* t = &g->tf[i];
            float tw = vw[t->v[0]] + vw[t->v[1]] + vw[t->v[2]];
            if (t->nv == 4) {
                tw += vw[t->v[3]];
                tw /= 4.0f;
            } else {
                tw /= 3.0f;
            }
            weight[i] *= tw;
        }
    }
    int totmapped = 0;
    float totweight = 0.0f;
    for (int i = 0; i < totelem; i++)
        if (weight[i] > 0.0f) totmapped++, totweight += weight[i];
    if (totmapped == 0) {
        free(weight), free(sum), free(map), free(elem);
        return false;
    }
    float inv = 1.0f / totweight;
    int i = 0, im = 0;
    for (; i < totelem && weight[i] == 0.0f; i++) {}
    sum[im] = weight[i] * inv;
    map[im] = i;
    im++;
    for (i++; i < totelem; i++) {
        if (weight[i] > 0.0f) {
            sum[im] = sum[im - 1] + weight[i] * inv;
            if (sum[im] > sum[im - 1]) {
                map[im] = i;
                im++;
            }
        }
    }
    totmapped = im;
    BRng rng;
    rng_srandom(&rng, (uint32_t)(31415926 + ps->seed + ps->child_seed));
    if (ps->flag & HPSYS_TRAND) {
        for (int p = 0; p < totpart; p++) {
            float pos = rng_float(&rng) * sum[totmapped - 1];
            elem[p] = map[bsearch_sum(sum, totmapped, pos)];
        }
    } else {
        double step = totpart < 2 ? 0.5 : 1.0 / (double)totpart;
        double pos = totpart < totmapped ? 0.5 / (double)totmapped : step * 0.5;
        int e = 0;
        for (int p = 0; p < totpart; p++, pos += step) {
            for (; e < totmapped - 1 && pos > (double)sum[e]; e++) {}
            elem[p] = map[e];
        }
    }
    if (ps->parents == 0.0f) { // for hair, sorted by the original face (not with virtual parents)
        g_sort_tf = g->tf;
        qsort(elem, (size_t)totpart, sizeof *elem, cmp_elem);
    }
    // the kd-tree of the parents' roots (object space)
    f3* pco = malloc(sizeof *pco * ((size_t)g->totpart + 1));
    KdTree kd = { 0 };
    if (!pco) {
        free(weight), free(sum), free(map), free(elem);
        return false;
    }
    for (int p = 0; p < g->totpart; p++) {
        tf_point(m, &g->tf[ps->pa[p].num], ps->pa[p].fuv, pco[p]);
        kd_space(g, pco[p]);
    }
    bool ok = kd_make(&kd, pco, NULL, g->totpart);
    free(pco);
    if (!ok) {
        free(weight), free(sum), free(map), free(elem);
        return false;
    }
    BRng trng;
    rng_seed(&trng, (uint32_t)(31415926 + ps->seed));
    for (int p = 0; p < totpart; p++) {
        Child* c = &g->child[p];
        memset(c, 0, sizeof *c);
        const HairTessFace* t = &g->tf[elem[p]];
        float ru = rng_float(&trng), rv = rng_float(&trng);
        for (int s = 0; s < PSYS_RND_DIST_SKIP - 2; s++) rng_step(&trng);
        uv_to_w(ru, rv, t->nv == 4, c->fuv);
        c->num = elem[p];
        float co1[3];
        tf_point(m, t, c->fuv, co1);
        kd_space(g, co1);
        KdNear ptn[3];
        int maxw = kd_nearest(&kd, co1, ptn, 3);
        float maxd = ptn[maxw - 1].dist, totw = 0.0f;
        int w = 0;
        for (; w < maxw && w < 4; w++) {
            c->pa[w] = ptn[w].index;
            c->w[w] = (float)pow(2.0, (double)(-6.0f * ptn[w].dist / maxd));
            totw += c->w[w];
        }
        for (; w < 4; w++) c->pa[w] = -1, c->w[w] = 0.0f;
        if (totw > 0.0f)
            for (w = 0; w < 4; w++) c->w[w] /= totw;
        c->parent = c->pa[0];
    }
    free(kd.n);
    free(weight), free(sum), free(map), free(elem);
    return true;
}

static void distribute_simple(Gen* g) {
    const HairPsys* ps = g->p;
    BRng rng;
    rng_srandom(&rng, (uint32_t)(31415926 + ps->seed + ps->child_seed));
    int nbr = g->totpart ? g->totchild / g->totpart : 0;
    Child* c = g->child;
    for (int i = 0; i < nbr; i++)
        for (int p = 0; p < g->totpart; p++, c++) {
            memset(c, 0, sizeof *c);
            float length = 2.0f;
            c->parent = p;
            while (length >= 1.0f) {
                c->fuv[0] = 2.0f * rng_float(&rng) - 1.0f;
                c->fuv[1] = 2.0f * rng_float(&rng) - 1.0f;
                c->fuv[2] = 2.0f * rng_float(&rng) - 1.0f;
                length = len3(c->fuv);
            }
            c->num = -1;
        }
}

// ---------------------------------------------------------------------------------------------------------------------
// The parents of an unedited system (distribute_particles_on_dm, from the faces)
// ---------------------------------------------------------------------------------------------------------------------

// BLI_jitterate1 / BLI_jitterate2 (jitter_2d.cc)
static void jitterate1(float (*jit1)[2], float (*jit2)[2], int num, float radius1) {
    for (int i = num - 1; i >= 0; i--) {
        float dvecx = 0.0f, dvecy = 0.0f, x = jit1[i][0], y = jit1[i][1];
        for (int j = num - 1; j >= 0; j--) {
            if (i == j) continue;
            float vecx = jit1[j][0] - x - 1.0f, vecy = jit1[j][1] - y - 1.0f;
            for (int k = 3; k > 0; k--) {
                for (int q = 0; q < 3; q++) {
                    if (fabsf(vecx) < radius1 && fabsf(vecy) < radius1) {
                        float len = sqrtf(vecx * vecx + vecy * vecy);
                        if (len > 0.0f && len < radius1) {
                            len = len / radius1;
                            dvecx += vecx / len;
                            dvecy += vecy / len;
                        }
                    }
                    if (q < 2) vecx += 1.0f;
                }
                vecx -= 2.0f;
                vecy += 1.0f;
            }
        }
        x -= dvecx / 18.0f;
        y -= dvecy / 18.0f;
        x -= floorf(x);
        y -= floorf(y);
        jit2[i][0] = x;
        jit2[i][1] = y;
    }
    memcpy(jit1, jit2, sizeof(float[2]) * (size_t)num);
}

static void jitterate2(float (*jit1)[2], float (*jit2)[2], int num, float radius2) {
    for (int i = num - 1; i >= 0; i--) {
        float dvecx = 0.0f, dvecy = 0.0f, x = jit1[i][0], y = jit1[i][1];
        for (int j = num - 1; j >= 0; j--) {
            if (i == j) continue;
            float vecx = jit1[j][0] - x - 1.0f, vecy = jit1[j][1] - y - 1.0f;
            if (fabsf(vecx) < radius2) dvecx += vecx * radius2;
            vecx += 1.0f;
            if (fabsf(vecx) < radius2) dvecx += vecx * radius2;
            vecx += 1.0f;
            if (fabsf(vecx) < radius2) dvecx += vecx * radius2;
            if (fabsf(vecy) < radius2) dvecy += vecy * radius2;
            vecy += 1.0f;
            if (fabsf(vecy) < radius2) dvecy += vecy * radius2;
            vecy += 1.0f;
            if (fabsf(vecy) < radius2) dvecy += vecy * radius2;
        }
        x -= dvecx / 2.0f;
        y -= dvecy / 2.0f;
        x -= floorf(x);
        y -= floorf(y);
        jit2[i][0] = x;
        jit2[i][1] = y;
    }
    memcpy(jit1, jit2, sizeof(float[2]) * (size_t)num);
}

// init_mv_jit (particle_distribute.cc)
static void init_mv_jit(float* jit, int num, int seed2, float amount) {
    if (num == 0) return;
    float rad1 = 1.0f / sqrtf((float)num), rad2 = 1.0f / (float)num, rad3 = sqrtf((float)num) / (float)num;
    BRng rng;
    rng_seed(&rng, (uint32_t)(31415926 + num + seed2));
    float x = 0.0f;
    int num2 = 2 * num;
    for (int i = 0; i < num2; i += 2) {
        jit[i] = x + amount * rad1 * (0.5f - rng_float(&rng));
        jit[i + 1] = (float)i / (2.0f * (float)num) + amount * rad1 * (0.5f - rng_float(&rng));
        jit[i] -= (float)floor(jit[i]);
        jit[i + 1] -= (float)floor(jit[i + 1]);
        x += rad3;
        x -= (float)floor(x);
    }
    float* jit2 = malloc(sizeof *jit2 * (12 + 2 * (size_t)num));
    if (!jit2) return;
    for (int i = 0; i < 4; i++) {
        jitterate1((float (*)[2])jit, (float (*)[2])jit2, num, rad1);
        jitterate1((float (*)[2])jit, (float (*)[2])jit2, num, rad1);
        jitterate2((float (*)[2])jit, (float (*)[2])jit2, num, rad2);
    }
    free(jit2);
}

// BLI_array_randomize: BLI_rng_shuffle_array of float[2] items
static void shuffle_pairs(float* data, int n, uint32_t seed) {
    if (n <= 1) return;
    BRng rng;
    rng_seed(&rng, seed);
    uint32_t i = (uint32_t)n;
    while (i--) {
        uint32_t j = rng_uint(&rng) % (uint32_t)n;
        if (i != j) {
            float a = data[2 * i], b = data[2 * i + 1];
            data[2 * i] = data[2 * j], data[2 * i + 1] = data[2 * j + 1];
            data[2 * j] = a, data[2 * j + 1] = b;
        }
    }
}

int hair_psys_distribute(const HairPsys* p, const Mesh* m, int totpart, int distr, int userjit, float jitfac, bool even,
                         HairPsysParent* out) {
    if (!p || !m || totpart <= 0 || !out) return 0;
    uint32_t ntf = 0;
    HairTessFace* tf = hair_tessfaces(m, &ntf);
    int totelem = (int)ntf;
    if (!tf || totelem == 0) {
        free(tf);
        return 0;
    }
    float* weight = calloc((size_t)totelem + 1, sizeof *weight);
    float* jitoff = calloc((size_t)totelem + 1, sizeof *jitoff);
    float* sum = malloc(sizeof *sum * ((size_t)totelem + 1));
    int* map = malloc(sizeof *map * ((size_t)totelem + 1));
    int* elem = malloc(sizeof *elem * ((size_t)totpart + 1));
    float* vw = NULL;
    int placed = 0;
    if (!weight || !jitoff || !sum || !map || !elem) goto done;
    // the weights: face areas (even distribution) or the same for all
    if (even) {
        float totarea = 0.0f;
        for (int i = 0; i < totelem; i++) {
            const HairTessFace* t = &tf[i];
            float c[4][3];
            for (int k = 0; k < t->nv; k++) c[k][0] = m->co[t->v[k]].x, c[k][1] = m->co[t->v[k]].y, c[k][2] = m->co[t->v[k]].z;
            float cur = t->nv == 4 ? area_quad(c[0], c[1], c[2], c[3]) : area_tri(c[0], c[1], c[2]);
            weight[i] = cur;
            totarea += cur;
        }
        for (int i = 0; i < totelem; i++) weight[i] /= totarea;
    } else {
        float mn = 1.0f / (float)(totelem < totpart ? totelem : totpart);
        for (int i = 0; i < totelem; i++) weight[i] = mn;
    }
    // the density group (psys_cache_vgroup)
    if (p->vgroup[HPSYS_VG_DENSITY][0])
        for (int g = 0; g < m->vgroup_count; g++)
            if (strcmp(m->vgroups[g].name, p->vgroup[HPSYS_VG_DENSITY]) == 0) {
                vw = malloc(sizeof *vw * (m->vert_count + 1));
                if (!vw) break;
                bool neg = (p->vg_neg & (1u << HPSYS_VG_DENSITY)) != 0;
                for (uint32_t v = 0; v < m->vert_count; v++) {
                    float x = m->vgroups[g].w ? m->vgroups[g].w[v] : 0.0f;
                    vw[v] = neg ? 1.0f - x : x;
                }
                break;
            }
    if (vw)
        for (int i = 0; i < totelem; i++) {
            const HairTessFace* t = &tf[i];
            float w = vw[t->v[0]] + vw[t->v[1]] + vw[t->v[2]];
            if (t->nv == 4) {
                w += vw[t->v[3]];
                w /= 4.0f;
            } else {
                w /= 3.0f;
            }
            weight[i] *= w;
        }
    int totmapped = 0;
    float totweight = 0.0f;
    for (int i = 0; i < totelem; i++)
        if (weight[i] > 0.0f) totmapped++, totweight += weight[i];
    if (totmapped == 0) goto done;
    {
        float inv = 1.0f / totweight;
        int i = 0, im = 0;
        for (; i < totelem && weight[i] == 0.0f; i++) {}
        sum[im] = weight[i] * inv;
        map[im] = i;
        im++;
        for (i++; i < totelem; i++) {
            if (weight[i] > 0.0f) {
                sum[im] = sum[im - 1] + weight[i] * inv;
                if (sum[im] > sum[im - 1]) {
                    map[im] = i;
                    im++;
                }
            }
        }
        totmapped = im;
    }
    // the faces of the particles (jitter_offset: the last particle's position along the sums, per face)
    BRng rng;
    rng_srandom(&rng, (uint32_t)(31415926 + p->seed));
    if (p->flag & HPSYS_TRAND) {
        for (int q = 0; q < totpart; q++) {
            float pos = rng_float(&rng) * sum[totmapped - 1];
            elem[q] = map[bsearch_sum(sum, totmapped, pos)];
            jitoff[elem[q]] = pos;
        }
    } else {
        double step = totpart < 2 ? 0.5 : 1.0 / (double)totpart;
        double pos = totpart < totmapped ? 0.5 / (double)totmapped : step * 0.5;
        int e = 0;
        for (int q = 0; q < totpart; q++, pos += step) {
            for (; e < totmapped - 1 && pos > (double)sum[e]; e++) {}
            elem[q] = map[e];
            jitoff[elem[q]] = (float)pos;
        }
    }
    // for hair, sorted by the polygon (Blender's qsort: stable here for equal polygons)
    if (p->childtype != HPSYS_CHILD_INTERPOLATED || p->parents == 0.0f) {
        g_sort_tf = tf;
        qsort(elem, (size_t)totpart, sizeof *elem, cmp_elem);
    }
    int jitlevel = 1;
    float* jit = NULL;
    if (distr == 0) {
        jitlevel = userjit;
        if (jitlevel == 0) {
            jitlevel = totpart / totelem;
            if (even) jitlevel *= 2;
            if (jitlevel < 3) jitlevel = 3;
        }
        jit = calloc(2 + (size_t)jitlevel * 2, sizeof *jit);
        if (!jit) goto done;
        init_mv_jit(jit, jitlevel, p->seed, jitfac);
        shuffle_pairs(jit, jitlevel, (uint32_t)p->seed);
    }
    // distribute_from_faces_exec (the random generator steps PSYS_RND_DIST_SKIP per particle from the task's start)
    BRng trng;
    rng_seed(&trng, (uint32_t)(31415926 + p->seed));
    for (int q = 0; q < totpart; q++) {
        HairPsysParent* a = &out[q];
        const HairTessFace* t = &tf[elem[q]];
        a->num = elem[q];
        a->foffset = 0.0f;
        memset(a->fuv, 0, sizeof a->fuv);
        if (distr == 0) {
            if (jitlevel == 1) {
                uv_to_w(t->nv == 4 ? 0.5f : 1.0f / 3.0f, t->nv == 4 ? 0.5f : 1.0f / 3.0f, t->nv == 4, a->fuv);
            } else {
                float offset = fmodf(jitoff[elem[q]] + (float)q, (float)jitlevel);
                if (!isnan(offset)) uv_to_w(jit[2 * (int)offset], jit[2 * (int)offset + 1], t->nv == 4, a->fuv);
            }
            for (int s = 0; s < PSYS_RND_DIST_SKIP; s++) rng_step(&trng);
        } else {
            float ru = rng_float(&trng), rv = rng_float(&trng);
            for (int s = 0; s < PSYS_RND_DIST_SKIP - 2; s++) rng_step(&trng);
            uv_to_w(ru, rv, t->nv == 4, a->fuv);
        }
    }
    free(jit);
    placed = totpart;
done:
    free(tf), free(weight), free(jitoff), free(sum), free(map), free(elem), free(vw);
    return placed;
}

void hair_psys_parent_root(const Mesh* m, const HairTessFace* tf, const float fuv[4], vec3* co, vec3* nor) {
    m44 a;
    hair_mat(m, tf, fuv, a);
    *co = v3(a[3][0], a[3][1], a[3][2]);
    *nor = v3(a[2][0], a[2][1], a[2][2]);
}

// psys_find_parents: virtual parents, the nearest by orco
static void find_parents(Gen* g, bool render) {
    const HairPsys* ps = g->p;
    int totparent = (int)((float)g->totchild * ps->parents * 0.3f);
    if (render && ps->child_nbr && ps->ren_child_nbr) totparent = (int)((float)totparent * ((float)ps->child_nbr / (float)ps->ren_child_nbr));
    if (g->totpart < totparent) totparent = g->totpart;
    if (totparent <= 0) return;
    f3* co = malloc(sizeof *co * (size_t)totparent);
    int* ids = malloc(sizeof *ids * (size_t)totparent);
    if (!co || !ids) {
        free(co), free(ids);
        return;
    }
    for (int p = 0; p < totparent; p++) {
        tf_point(g->m, &g->tf[g->child[p].num], g->child[p].fuv, co[p]);
        ids[p] = p;
    }
    KdTree kd = { 0 };
    if (kd_make(&kd, co, ids, totparent)) {
        for (int p = totparent; p < g->totchild; p++) {
            float o[3];
            tf_point(g->m, &g->tf[g->child[p].num], g->child[p].fuv, o);
            KdNear n;
            if (kd_nearest(&kd, o, &n, 1)) g->child[p].parent = n.index;
        }
        free(kd.n);
    }
    free(co), free(ids);
}

typedef struct PTex { float length, clump, kink_freq, kink_amp, rough1, rough2, roughe, twist, exist; } PTex;

typedef struct ModCtx {
    const Gen* g;
    const PTex* ptex;
    const Child* cpa;
    int i;
    const float* orco;
    const float* par_co;
    const float* par_vel;
    const float* par_rot;
    const float* par_orco;
    const PKey* parent_keys;
} ModCtx;

static void do_twist(const ModCtx* mc, PKey* state, float time) {
    const HairPsys* ps = mc->g->p;
    if (!mc->parent_keys || ps->twist == 0.0f) return;
    int num_segments = mc->g->segments;
    int index = (int)(time * (float)num_segments);
    index = index < 0 ? 0 : (index > num_segments ? num_segments : index);
    float axis[3];
    if (index > 0) sub3(axis, mc->parent_keys[index].co, mc->parent_keys[index - 1].co);
    else sub3(axis, mc->parent_keys[index + 1].co, mc->parent_keys[index].co);
    float angle = ps->twist;
    if (mc->ptex) angle *= (mc->ptex->twist - 0.5f) * 2.0f;
    if (ps->flag & HPSYS_TWIST_CURVE) {
        float integral = 0.0f, x = 0.0f, step = 1.0f / (float)num_segments;
        while (x < time) {
            float y = curve_eval(mc->g, 2, x);
            y = y < 0.0f ? 0.0f : (y > 1.0f ? 1.0f : y);
            integral += y * step;
            x += step;
        }
        angle *= integral;
    } else {
        angle *= time;
    }
    float vec[3];
    sub3(vec, state->co, mc->par_co);
    rotate_v3(state->co, vec, axis, angle * 2.0f * (float)M_PI);
    add3(state->co, mc->par_co);
}

static float clump_level(float result[3], const float co[3], const float par_co[3], float time, float clumpfac,
                         float clumppow, float pa_clump, const Gen* g) {
    float clump = 0.0f;
    if (g->p->flag & HPSYS_CLUMP_CURVE) {
        float y = curve_eval(g, 0, time);
        clump = pa_clump * (1.0f - (y < 0.0f ? 0.0f : (y > 1.0f ? 1.0f : y)));
        interp3(result, co, par_co, clump);
    } else if (clumpfac != 0.0f) {
        float cpow = clumppow < 0.0f ? 1.0f + clumppow : 1.0f + 9.0f * clumppow;
        if (clumpfac < 0.0f) clump = -clumpfac * pa_clump * (float)pow(1.0 - (double)time, (double)cpow);
        else clump = clumpfac * pa_clump * (float)pow((double)time, (double)cpow);
        interp3(result, co, par_co, clump);
    }
    return clump;
}

static float do_clump(const ModCtx* mc, PKey* state, float time, const float orco_offset[3], float pa_clump) {
    const HairPsys* ps = mc->g->p;
    if ((ps->flag & HPSYS_CLUMP_NOISE) && ps->clump_noise_size != 0.0f) {
        float center[3], nv[3], pa[3];
        cp3(nv, orco_offset);
        mul3(nv, 1.0f / ps->clump_noise_size);
        voronoi_nearest(nv[0], nv[1], nv[2], pa);
        mul3(pa, ps->clump_noise_size);
        center[0] = mc->par_co[0] + pa[0], center[1] = mc->par_co[1] + pa[1], center[2] = mc->par_co[2] + pa[2];
        float r[3];
        clump_level(r, state->co, center, time, ps->clumpfac, ps->clumppow, pa_clump, mc->g);
        if ((ps->flag & HPSYS_CLUMP_CURVE) || ps->clumpfac != 0.0f) cp3(state->co, r);
    }
    float r[3];
    float clump = clump_level(r, state->co, mc->par_co, time, ps->clumpfac, ps->clumppow, pa_clump, mc->g);
    if ((ps->flag & HPSYS_CLUMP_CURVE) || ps->clumpfac != 0.0f) cp3(state->co, r);
    return clump;
}

static void do_kink(PKey* state, const float par_co[3], const float par_vel[3], const float par_rot[4], float time,
                    float freq, float shape, float amplitude, float flat, int type, int axis, const m44 obmat, bool smooth_start) {
    float kink[3] = { 1.0f, 0.0f, 0.0f }, par_vec[3], q1[4];
    float t, dt = 1.0f, result[3];
    if (type == HPSYS_KINK_NO || type == HPSYS_KINK_SPIRAL) return;
    time = time < 0.0f ? 0.0f : (time > 1.0f ? 1.0f : time);
    if (shape != 0.0f && type != HPSYS_KINK_BRAID) {
        if (shape < 0.0f) time = (float)pow(time, 1.0f + shape);
        else time = (float)pow(time, 1.0f / (1.0f - shape));
    }
    t = time * freq * (float)M_PI;
    if (smooth_start) {
        dt = fabsf(t);
        dt = dt < 0.0f ? 0.0f : (dt > (float)M_PI ? (float)M_PI : dt);
        dt = sinf(dt / 2.0f);
    }
    if (type != HPSYS_KINK_RADIAL) {
        float temp[3];
        kink[axis] = 1.0f;
        m44_mul3_v3(obmat, kink);
        qt_mul_v3(par_rot, kink);
        project3(temp, kink, par_vel);
        kink[0] -= temp[0], kink[1] -= temp[1], kink[2] -= temp[2];
        norm3(kink);
    }
    cp3(result, state->co);
    sub3(par_vec, par_co, state->co);
    switch (type) {
    case HPSYS_KINK_CURL: {
        float curl_offset[3];
        cp3(curl_offset, kink);
        mul3(curl_offset, amplitude);
        axis_angle_qt(q1, par_vel, t);
        qt_mul_v3(q1, curl_offset);
        interp3(par_vec, state->co, par_co, flat);
        result[0] = par_vec[0] + curl_offset[0], result[1] = par_vec[1] + curl_offset[1], result[2] = par_vec[2] + curl_offset[2];
        break;
    }
    case HPSYS_KINK_RADIAL: {
        if (flat > 0.0f) {
            float proj[3];
            project3(proj, par_vec, par_vel);
            madd3(result, proj, flat);
        }
        madd3(result, par_vec, -amplitude * sinf(t));
        break;
    }
    case HPSYS_KINK_WAVE: {
        madd3(result, kink, amplitude * sinf(t));
        if (flat > 0.0f) {
            float proj[3];
            project3(proj, par_vec, kink);
            madd3(result, proj, flat);
            project3(proj, par_vec, par_vel);
            madd3(result, proj, flat);
        }
        break;
    }
    case HPSYS_KINK_BRAID: {
        float y_vec[3] = { 0.0f, 1.0f, 0.0f }, z_vec[3] = { 0.0f, 0.0f, 1.0f }, vec_one[3], state_co[3];
        if (par_rot) {
            qt_mul_v3(par_rot, y_vec);
            qt_mul_v3(par_rot, z_vec);
        }
        mul3(par_vec, -1.0f);
        cp3(vec_one, par_vec);
        norm3(vec_one);
        float inp_y = dot3(y_vec, vec_one), inp_z = dot3(z_vec, vec_one);
        if (inp_y > 0.5f) {
            cp3(state_co, y_vec);
            mul3(y_vec, amplitude * cosf(t));
            mul3(z_vec, amplitude / 2.0f * sinf(2.0f * t));
        } else if (inp_z > 0.0f) {
            cp3(state_co, z_vec);
            mul3(state_co, sinf((float)M_PI / 3.0f));
            madd3(state_co, y_vec, -0.5f);
            mul3(y_vec, -amplitude * cosf(t + (float)M_PI / 3.0f));
            mul3(z_vec, amplitude / 2.0f * cosf(2.0f * t + (float)M_PI / 6.0f));
        } else {
            cp3(state_co, z_vec);
            mul3(state_co, -sinf((float)M_PI / 3.0f));
            madd3(state_co, y_vec, -0.5f);
            mul3(y_vec, amplitude * -sinf(t + (float)M_PI / 6.0f));
            mul3(z_vec, amplitude / 2.0f * -sinf(2.0f * t + (float)M_PI / 3.0f));
        }
        mul3(state_co, amplitude);
        add3(state_co, par_co);
        sub3(par_vec, state->co, state_co);
        float length = norm3(par_vec);
        mul3(par_vec, fminf(length, amplitude / 2.0f));
        state_co[0] = par_co[0] + y_vec[0], state_co[1] = par_co[1] + y_vec[1], state_co[2] = par_co[2] + y_vec[2];
        add3(state_co, z_vec);
        add3(state_co, par_vec);
        shape = 2.0f * (float)M_PI * (1.0f + shape);
        if (t < shape) {
            shape = t / shape;
            shape = (float)sqrt((double)shape);
            interp3(result, result, state_co, shape);
        } else {
            cp3(result, state_co);
        }
        break;
    }
    }
    if (dt < 1.0f) interp3(state->co, state->co, result, dt);
    else cp3(state->co, result);
}

static void do_rough(const float loc[3], const m44 mat, float t, float fac, float size, float thres, PKey* state) {
    float rough[3], rco[3];
    if (thres != 0.0f && fabsf(-1.5f + loc[0] + loc[1] + loc[2]) < 1.5f * thres) return;
    cp3(rco, loc);
    mul3(rco, t);
    rough[0] = -1.0f + 2.0f * turbulence2(size, rco[0], rco[1], rco[2]);
    rough[1] = -1.0f + 2.0f * turbulence2(size, rco[1], rco[2], rco[0]);
    rough[2] = -1.0f + 2.0f * turbulence2(size, rco[2], rco[0], rco[1]);
    madd3(state->co, mat[0], fac * rough[0]);
    madd3(state->co, mat[1], fac * rough[1]);
    madd3(state->co, mat[2], fac * rough[2]);
}

static void do_rough_end(const float loc[3], const m44 mat, float t, float fac, float shape, PKey* state) {
    float roughfac = fac * (float)pow((double)t, shape);
    float rough[2] = { loc[0], loc[1] };
    rough[0] = -1.0f + 2.0f * rough[0];
    rough[1] = -1.0f + 2.0f * rough[1];
    rough[0] *= roughfac, rough[1] *= roughfac;
    madd3(state->co, mat[0], rough[0]);
    madd3(state->co, mat[1], rough[1]);
}

static void do_child_modifiers(const ModCtx* mc, const m44 mat, PKey* state, float t) {
    const Gen* g = mc->g;
    const HairPsys* ps = g->p;
    const PTex* ptex = mc->ptex;
    float kink_amp = ps->kink_amp, kink_amp_clump = ps->kink_amp_clump, kink_freq = ps->kink_freq;
    float rough1 = ps->rough1, rough2 = ps->rough2, rough_end = ps->rough_end;
    if (ptex) {
        kink_amp *= ptex->kink_amp;
        kink_freq *= ptex->kink_freq;
        rough1 *= ptex->rough1;
        rough2 *= ptex->rough2;
        rough_end *= ptex->roughe;
    }
    do_twist(mc, state, t);
    {
        float orco_offset[3];
        sub3(orco_offset, mc->orco, mc->par_orco);
        float clump = do_clump(mc, state, t, orco_offset, ptex ? ptex->clump : 1.0f);
        if (kink_freq != 0.0f) {
            kink_amp *= (1.0f - kink_amp_clump * clump);
            do_kink(state, mc->par_co, mc->par_vel, mc->par_rot, t, kink_freq, ps->kink_shape, kink_amp, ps->kink_flat,
                    ps->kink, ps->kink_axis, g->obmat, ps->childtype == HPSYS_CHILD_INTERPOLATED);
        }
    }
    if (ps->flag & HPSYS_ROUGH_CURVE) {
        float fac = rough1;
        float y = curve_eval(g, 1, t);
        fac *= y < 0.0f ? 0.0f : (y > 1.0f ? 1.0f : y);
        float rough[3], rco[3];
        cp3(rco, mc->orco);
        mul3(rco, t);
        rough[0] = -1.0f + 2.0f * turbulence2(ps->rough1_size, rco[0], rco[1], rco[2]);
        rough[1] = -1.0f + 2.0f * turbulence2(ps->rough1_size, rco[1], rco[2], rco[0]);
        rough[2] = -1.0f + 2.0f * turbulence2(ps->rough1_size, rco[2], rco[0], rco[1]);
        madd3(state->co, mat[0], fac * rough[0]);
        madd3(state->co, mat[1], fac * rough[1]);
        madd3(state->co, mat[2], fac * rough[2]);
    } else {
        if (rough1 > 0.0f) do_rough(mc->orco, mat, t, rough1, ps->rough1_size, 0.0f, state);
        if (rough2 > 0.0f) {
            float vec[3];
            psys_frand_vec(ps->seed, (uint32_t)mc->i + 27, vec);
            do_rough(vec, mat, t, rough2, ps->rough2_size, ps->rough2_thres, state);
        }
        if (rough_end > 0.0f) {
            float vec[3];
            psys_frand_vec(ps->seed, (uint32_t)mc->i + 27, vec);
            do_rough_end(vec, mat, t, rough_end, ps->rough_end_shape, state);
        }
    }
}

static void spiral_deform(PKey* state, const float dir[3], const float kink[3], float time, float freq, float shape,
                          float amplitude, const float spiral_start[3]) {
    time = time < 0.0f ? 0.0f : (time > 1.0f ? 1.0f : time);
    const float b = shape * (1.0f + sqrtf(5.0f)) / (float)M_PI * 0.25f;
    const float start_angle = ((b != 0.0f) ? atanf(1.0f / b) : (float)-M_PI_2) + (b > 0.0f ? -(float)M_PI_2 : (float)M_PI_2);
    float spiral_axis[3], vec[3];
    m33 rot;
    float theta = freq * time * 2.0f * (float)M_PI;
    float radius = amplitude * expf(b * theta);
    if (amplitude < 0.0f) theta = -theta;
    cross3(spiral_axis, dir, kink);
    norm3(spiral_axis);
    cp3(vec, kink);
    mul3(vec, -radius);
    axis_angle_norm_m33(rot, spiral_axis, theta);
    m33_mul_v3(rot, vec);
    madd3(vec, kink, amplitude);
    axis_angle_norm_m33(rot, spiral_axis, -start_angle);
    m33_mul_v3(rot, vec);
    state->co[0] = spiral_start[0] + vec[0], state->co[1] = spiral_start[1] + vec[1], state->co[2] = spiral_start[2] + vec[2];
}

static void path_iter_parent_rot(const PKey* parent, int index, float r[4]) {
    if (index > 0) qt_mul(r, parent[index].rot, parent[0].rot);
    else memcpy(r, parent[0].rot, sizeof(float) * 4);
}

// psys_apply_child_modifiers; returns the strand's segments (-1 hidden)
static int apply_child_modifiers(const Gen* g, const Child* cpa, int i, const PTex* ptex, const float orco[3],
                                 const m44 hairmat, PKey* keys, const PKey* parent_keys, const float parent_orco[3]) {
    const HairPsys* ps = g->p;
    bool use_length_check = ps->kink != HPSYS_KINK_SPIRAL;
    int totkeys, segments = g->segments;
    float max_length;
    ModCtx mc = { 0 };
    mc.g = g, mc.ptex = ptex, mc.cpa = cpa, mc.i = i, mc.orco = orco, mc.par_orco = parent_orco;
    // Blender's twist reads the parent's keys from the modifier context, which its child paths never fill in: measured
    // in 4.0-5.3, twist 1.2-2 (with its curve, a vertex group, on the spiral) changes no point. Kept the same here.
    mc.parent_keys = NULL;
    if (ps->kink == HPSYS_KINK_SPIRAL) {
        int seed = ps->child_seed + i;
        int tk = g->segments + 1, extrakeys = g->extra;
        float kink_amp = ps->kink_amp * (1.0f - ps->kink_amp_random * psys_frand(ps->seed, (uint32_t)(93541 + seed)));
        float kink_freq = ps->kink_freq, kink_shape = ps->kink_shape, kink_axis_random = ps->kink_axis_random;
        if (ptex) kink_amp *= ptex->kink_amp, kink_freq *= ptex->kink_freq;
        float cut_time = (float)(tk - 1) * ptex->length;
        float spiral_start[3] = { 0, 0, 0 }, spiral_par_co[3] = { 0, 0, 0 }, spiral_par_vel[3] = { 0, 0, 0 };
        float spiral_par_rot[4] = { 1, 0, 0, 0 }, spiral_start_time = 0.0f, dir[3] = { 0, 0, 0 }, kink_base[3] = { 0, 0, 0 };
        int start_index = 0, end_index = 0;
        for (int k = 0; k < tk - 1; k++) {
            if ((float)(k + 1) >= cut_time) {
                float fac = cut_time - (float)k;
                const PKey* par = parent_keys + k;
                start_index = k + 1;
                end_index = start_index + extrakeys;
                spiral_start_time = ((float)k + fac) / (float)(tk - 1);
                interp3(spiral_start, keys[k].co, keys[k + 1].co, fac);
                interp3(spiral_par_co, par->co, (par + 1)->co, fac);
                interp3(spiral_par_vel, par->vel, (par + 1)->vel, fac);
                interp_qt(spiral_par_rot, par->rot, (par + 1)->rot, fac);
                break;
            }
        }
        kink_base[ps->kink_axis] = 1.0f;
        m44_mul3_v3(g->obmat, kink_base);
        for (int k = 0; k < end_index; k++) {
            PKey* key = &keys[k];
            float par_time;
            const float *par_co, *par_vel, *par_rot;
            if (k < start_index) {
                sub3(dir, keys[k + 1].co, key->co);
                norm3(dir);
                par_time = (float)k / (float)(tk - 1);
                par_co = parent_keys[k].co, par_vel = parent_keys[k].vel, par_rot = parent_keys[k].rot;
            } else {
                float spiral_time = (float)(k - start_index) / (float)(extrakeys - 1);
                float kink[3], tmp[3];
                par_time = spiral_start_time;
                par_co = spiral_par_co, par_vel = spiral_par_vel, par_rot = spiral_par_rot;
                project3(tmp, kink_base, dir);
                sub3(kink, kink_base, tmp);
                norm3(kink);
                if (kink_axis_random > 0.0f) {
                    float a = kink_axis_random * (psys_frand(ps->seed, (uint32_t)(7112 + seed)) * 2.0f - 1.0f) * (float)M_PI;
                    m33 rot;
                    axis_angle_norm_m33(rot, dir, a);
                    m33_mul_v3(rot, kink);
                }
                spiral_deform(key, dir, kink, spiral_time, kink_freq, kink_shape, kink_amp, spiral_start);
            }
            mc.par_co = par_co, mc.par_vel = par_vel, mc.par_rot = par_rot;
            do_child_modifiers(&mc, hairmat, key, par_time);
        }
        float totlen = 0.0f;
        for (int k = 0; k < end_index - 1; k++) totlen += lenv3(keys[k + 1].co, keys[k].co);
        totkeys = end_index;
        max_length = totlen;
        segments = totkeys - 1;
    } else {
        totkeys = g->segments + 1;
        max_length = ptex->length;
        for (int k = 0; k < totkeys; k++) {
            float rot[4];
            path_iter_parent_rot(parent_keys, k, rot);
            mc.par_co = parent_keys[k].co, mc.par_vel = parent_keys[k].vel, mc.par_rot = rot;
            do_child_modifiers(&mc, hairmat, &keys[k], (float)k / (float)(totkeys - 1));
        }
    }
    const float step_length = 1.0f / (float)(totkeys - 1);
    float cur_length = 0.0f;
    if (max_length <= 0.0f) {
        segments = -1;
        totkeys = 0;
    }
    for (int k = 0; k < totkeys; k++) {
        if (use_length_check && k > 0) {
            if (cur_length + step_length > max_length) {
                float dvec[3];
                sub3(dvec, keys[k].co, keys[k - 1].co);
                mul3(dvec, (max_length - cur_length) / step_length);
                keys[k].co[0] = keys[k - 1].co[0] + dvec[0], keys[k].co[1] = keys[k - 1].co[1] + dvec[1],
                keys[k].co[2] = keys[k - 1].co[2] + dvec[2];
                segments = k;
                break;
            }
            cur_length += step_length;
        }
    }
    return segments;
}

static void child_ptex(const Gen* g, const Child* cpa, int i, const HairTessFace* tf, const float* fuv, PTex* pt) {
    const HairPsys* ps = g->p;
    pt->clump = pt->kink_freq = pt->kink_amp = pt->rough1 = pt->rough2 = pt->roughe = pt->twist = pt->exist = 1.0f;
    pt->length = 1.0f - ps->randlength * psys_frand(ps->seed, (uint32_t)i + 26);
    // the child length's threshold draws number i + 27 (measured; i + 25 cut a third of the strands wrong)
    pt->length *= ps->clength_thres < psys_frand(ps->seed, (uint32_t)i + 27) ? ps->clength : 1.0f;
    (void)cpa;
    if (!tf) return;
    if (g->vg[HPSYS_VG_LENGTH]) pt->length *= vg_value(g, HPSYS_VG_LENGTH, tf, fuv);
    if (g->vg[HPSYS_VG_CLUMP]) pt->clump *= vg_value(g, HPSYS_VG_CLUMP, tf, fuv);
    if (g->vg[HPSYS_VG_KINK]) pt->kink_freq *= vg_value(g, HPSYS_VG_KINK, tf, fuv);
    if (g->vg[HPSYS_VG_ROUGH1]) pt->rough1 *= vg_value(g, HPSYS_VG_ROUGH1, tf, fuv);
    if (g->vg[HPSYS_VG_ROUGH2]) pt->rough2 *= vg_value(g, HPSYS_VG_ROUGH2, tf, fuv);
    if (g->vg[HPSYS_VG_ROUGHE]) pt->roughe *= vg_value(g, HPSYS_VG_ROUGHE, tf, fuv);
    if (g->vg[HPSYS_VG_TWIST]) pt->twist *= vg_value(g, HPSYS_VG_TWIST, tf, fuv);
}

// psys_thread_create_path for child i
static void child_path(Gen* g, int i) {
    const HairPsys* ps = g->p;
    const Child* cpa = &g->child[i];
    PKey* child_keys = g->ccache + (size_t)i * g->keys;
    memset(child_keys, 0, sizeof *child_keys * g->keys);
    const PKey* key[4];
    float weight[4], off1[4][3], off2[4][3], orco[3], dvec[3];
    m44 hairmat;
    const HairTessFace* cpa_tf;
    const float* cpa_fuv;
    if (g->between) {
        float p_min = ps->parting_min, p_max = ps->parting_max, p_fac = ps->parents > 0.0f ? 0.0f : ps->parting_fac, wsum = 0.0f;
        for (int w = 0; w < 4; w++) {
            if (cpa->pa[w] >= 0) {
                key[w] = g->pcache + (size_t)cpa->pa[w] * g->keys;
                weight[w] = cpa->w[w];
            } else {
                key[w] = g->pcache;
                weight[w] = 0.0f;
            }
        }
        if (p_fac > 0.0f) {
            const PKey* key0_last = key[0] + (g->segments > 0 ? g->segments - 1 : 0);
            for (int w = 0; w < 4; w++) {
                if (w && weight[w] > 0.0f) {
                    const PKey* keyw_last = key[w] + (g->segments > 0 ? g->segments - 1 : 0);
                    float d;
                    if (ps->flag & HPSYS_LONG_HAIR) {
                        float d1 = lenv3(key[0]->co, key[w]->co), d2 = lenv3(key0_last->co, keyw_last->co);
                        d = d1 > 0.0f ? d2 / d1 - 1.0f : 10000.0f;
                    } else {
                        float v1[3], v2[3];
                        sub3(v1, key0_last->co, key[0]->co);
                        sub3(v2, keyw_last->co, key[w]->co);
                        norm3(v1);
                        norm3(v2);
                        d = saacos(dot3(v1, v2)) * (float)(180.0 / M_PI);
                    }
                    if (p_max > p_min) d = (d - p_min) / (p_max - p_min);
                    else d = (d - p_min) <= 0.0f ? 0.0f : 1.0f;
                    d = d < 0.0f ? 0.0f : (d > 1.0f ? 1.0f : d);
                    if (d > 0.0f) weight[w] *= (1.0f - d);
                }
                wsum += weight[w];
            }
            for (int w = 0; w < 4; w++) weight[w] /= wsum;
            for (int w = 0; w < 4; w++) weight[w] = (1.0f - p_fac) * cpa->w[w] + p_fac * weight[w];
        }
        cpa_tf = &g->tf[cpa->num];
        cpa_fuv = cpa->fuv;
        float co[3];
        tf_point(g->m, cpa_tf, cpa->fuv, co);
        cp3(orco, co);
        m44_mul_v3(g->obmat, co);
        for (int w = 0; w < 4; w++) sub3(off1[w], co, key[w]->co);
        memcpy(hairmat, g->phairmat[cpa->pa[0] >= 0 ? cpa->pa[0] : 0], sizeof hairmat);
    } else {
        int pp = cpa->parent;
        key[0] = g->pcache + (size_t)pp * g->keys;
        cpa_tf = &g->tf[ps->pa[pp].num];
        cpa_fuv = ps->pa[pp].fuv;
        cp3(orco, g->porco[pp]);
        memcpy(hairmat, g->phairmat[pp], sizeof hairmat);
    }
    PTex ptex;
    child_ptex(g, cpa, i, cpa_tf, cpa_fuv, &ptex);
    if (ptex.exist < psys_frand(ps->seed, (uint32_t)i + 24)) {
        g->csegs[i] = -1;
        return;
    }
    for (int k = 0; k <= g->segments; k++) {
        PKey* child = &child_keys[k];
        if (g->between) {
            zero3(child->co);
            zero3(child->vel);
            qt_unit(child->rot);
            for (int w = 0; w < 4; w++) {
                cp3(off2[w], off1[w]);
                if (ps->flag & HPSYS_LONG_HAIR) {
                    if (k) qt_mul_v3(key[w][k].rot, off2[w]);
                    project3(dvec, off2[w], key[w][k].vel);
                    madd3(off2[w], dvec, -(float)k / (float)g->segments);
                }
                add3(off2[w], key[w][k].co);
            }
            interp4v3(child->co, off2[0], off2[1], off2[2], off2[3], weight);
            interp4v3(child->vel, key[0][k].vel, key[1][k].vel, key[2][k].vel, key[3][k].vel, weight);
            memcpy(child->rot, key[0][k].rot, sizeof child->rot);
        } else {
            float rot[4];
            const float* par_rot;
            if (k) {
                qt_mul(rot, key[0][k].rot, key[0][0].rot);
                par_rot = rot;
            } else {
                par_rot = key[0][0].rot;
            }
            // offset_child
            cp3(child->co, cpa->fuv);
            mul3(child->co, ps->childrad);
            child->co[0] *= ps->childflat;
            cp3(child->vel, key[0][k].vel);
            qt_mul_v3(par_rot, child->co);
            memcpy(child->rot, par_rot, sizeof child->rot);
            add3(child->co, key[0][k].co);
        }
        child->time = (float)k / (float)g->segments;
    }
    // the modifiers, with the parent (a virtual one, or the real particle)
    const PKey* par = NULL;
    int pa_index = -1;
    if (g->totparent) {
        if (i >= g->totparent) {
            pa_index = cpa->parent;
            par = g->ccache + (size_t)cpa->parent * g->keys;
        }
    } else if (cpa->parent >= 0) {
        pa_index = cpa->parent;
        par = g->pcache + (size_t)cpa->parent * g->keys;
    }
    int segs = g->segments;
    if (pa_index >= 0) {
        segs = apply_child_modifiers(g, cpa, i, &ptex, orco, hairmat, child_keys, par, g->porco[pa_index]);
    }
    if (i < g->totparent) segs = -1;
    g->csegs[i] = segs;
}

typedef struct ChildJob { Gen* g; int from, to; } ChildJob;
#define CHILD_CHUNK 1024
static void child_job(void* arg, int chunk) {
    ChildJob* j = arg;
    int a = j->from + chunk * CHILD_CHUNK, b = a + CHILD_CHUNK < j->to ? a + CHILD_CHUNK : j->to;
    for (int i = a; i < b; i++) child_path(j->g, i);
}

// ---------------------------------------------------------------------------------------------------------------------
// The roots on the emitter's subdivided surface (HPSYS_SUBSURF)
// ---------------------------------------------------------------------------------------------------------------------

// Blender evaluates the particle system on the subdivided mesh: a root of base face f at weights w goes to its
// ORIGSPACE coordinates (psys_w_to_origspace: u = w1 + w2, v = w2 + w3; the base quads' and triangles' corners at
// (0,0) (1,0) (1,1) (0,1)), the subdivided face whose ORIGSPACE quad holds them (psys_particle_dm_face_lookup) and the
// mean value weights there (psys_origspace_to_w) on its corners: the subdivided mesh at the viewport's or the render's
// level, flat between its vertices. mod_subsurf's faces: level 1 one per base loop (corner j of f: its vertex, the next
// edge's point, the face point, the previous edge's point; ORIGSPACE interpolated linearly), and face g's four
// children 4g..4g+3 at each next level.
typedef struct SubMap {
    Mesh out;
    int levels;
} SubMap;

static bool submap_make(const HairPsys* p, const Mesh* m, bool render, SubMap* sm) {
    memset(sm, 0, sizeof *sm);
    int levels = render ? p->sub_render_levels : p->sub_levels;
    if (!(p->flag & HPSYS_SUBSURF) || !m->face_count || levels <= 0) return false;
    if (levels > 6) levels = 6;
    SubsurfSettings ss;
    memset(&ss, 0, sizeof ss);
    ss.levels = ss.render_levels = levels;
    ss.quality = 3;
    ss.boundary = p->sub_boundary;
    ss.creases = p->sub_creases;
    ss.limit_surface = p->sub_limit;
    ss.simple = p->sub_simple;
    if (!mod_subsurf(m, &sm->out, &ss, levels, false)) {
        mesh_free(&sm->out);
        memset(sm, 0, sizeof *sm);
        return false;
    }
    sm->levels = levels;
    return true;
}

static void submap_free(SubMap* sm) {
    mesh_free(&sm->out);
    memset(sm, 0, sizeof *sm);
}

// interp_weights_poly_v2 for a quad (mean value coordinates)
static void mvc_quad2(const float v[4][2], const float co[2], float w[4]) {
    const float eps = 1e-5f, eps_sq = eps * eps;
    float d[4][2], len[4];
    for (int i = 0; i < 4; i++) {
        d[i][0] = v[i][0] - co[0], d[i][1] = v[i][1] - co[1];
        len[i] = sqrtf(d[i][0] * d[i][0] + d[i][1] * d[i][1]);
        if (len[i] * len[i] < eps_sq) {
            for (int k = 0; k < 4; k++) w[k] = k == i ? 1.0f : 0.0f;
            return;
        }
    }
    for (int i = 0; i < 4; i++) { // on an edge
        int j = (i + 1) % 4;
        float e[2] = { v[j][0] - v[i][0], v[j][1] - v[i][1] }, pp[2] = { co[0] - v[i][0], co[1] - v[i][1] };
        float el = e[0] * e[0] + e[1] * e[1];
        if (el <= 0.0f) continue;
        float t = (pp[0] * e[0] + pp[1] * e[1]) / el;
        float q[2] = { v[i][0] + e[0] * t - co[0], v[i][1] + e[1] * t - co[1] };
        if (t > 0.0f && t < 1.0f && q[0] * q[0] + q[1] * q[1] < eps_sq) {
            for (int k = 0; k < 4; k++) w[k] = 0.0f;
            w[i] = 1.0f - t, w[j] = t;
            return;
        }
    }
    float ht[4], tot = 0.0f;
    for (int i = 0; i < 4; i++) {
        int j = (i + 1) % 4;
        float area = d[i][0] * d[j][1] - d[i][1] * d[j][0], r = 0.0f;
        if (area != 0.0f) {
            float dt = d[i][0] * d[j][0] + d[i][1] * d[j][1], l = len[i] * len[j];
            r = (l - dt) / area; // tan(angle / 2), signed (outside: some weights negative)
            if (!isfinite(r)) r = 0.0f;
        }
        ht[i] = r;
    }
    for (int i = 0; i < 4; i++) {
        w[i] = (ht[(i + 3) % 4] + ht[i]) / len[i];
        tot += w[i];
    }
    if (tot != 0.0f)
        for (int i = 0; i < 4; i++) w[i] *= 1.0f / tot;
}

static float min4(const float w[4]) { return fminf(fminf(w[0], w[1]), fminf(w[2], w[3])); }

// The four children of a quad of ORIGSPACE corners q (one per corner j: q_j, the next edge's middle, the center, the
// previous edge's middle); n corners (3 or 4) only at the base face
static void os_child(const float q[4][2], int n, int j, float r[4][2]) {
    int jn = (j + 1) % n, jp = (j + n - 1) % n;
    float cu = 0.0f, cv = 0.0f;
    for (int k = 0; k < n; k++) cu += q[k][0], cv += q[k][1];
    cu /= (float)n, cv /= (float)n;
    r[0][0] = q[j][0], r[0][1] = q[j][1];
    r[1][0] = 0.5f * (q[j][0] + q[jn][0]), r[1][1] = 0.5f * (q[j][1] + q[jn][1]);
    r[2][0] = cu, r[2][1] = cv;
    r[3][0] = 0.5f * (q[jp][0] + q[j][0]), r[3][1] = 0.5f * (q[jp][1] + q[j][1]);
}

// How far the root at weights w of face tf moves from the base mesh to Blender's place on the subdivided mesh
static vec3 submap_delta(const SubMap* sm, const Mesh* m, const HairTessFace* tf, const float w[4]) {
    vec3 cage = v3(0, 0, 0), S = v3(0, 0, 0);
    for (int k = 0; k < tf->nv; k++) cage = v3_add(cage, v3_scale(m->co[tf->v[k]], w[k]));
    uint32_t f = tf->face, n = m->face_size[f];
    const Mesh* o = &sm->out;
    if (tf->fan || n > 4 || n < 3) { // an n-gon: the vertices' moves, interpolated (ORIGSPACE projected: not done)
        for (int k = 0; k < tf->nv; k++)
            if (tf->v[k] < o->vert_count) S = v3_add(S, v3_scale(v3_sub(o->co[tf->v[k]], m->co[tf->v[k]]), w[k]));
        return S;
    }
    static const float osf[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    float uv[2] = { w[1] + w[2], w[2] + w[3] };
    float q[4][2];
    memcpy(q, osf, sizeof q);
    int qn = (int)n;
    uint32_t g = 0;
    for (int level = 1; level <= sm->levels; level++) {
        int best = 0;
        float bestw = -INFINITY, r[4][2], rb[4][2];
        for (int j = 0; j < qn; j++) {
            os_child(q, qn, j, r);
            float cw[4];
            mvc_quad2(r, uv, cw);
            float mw = min4(cw);
            if (mw > bestw) {
                bestw = mw, best = j;
                memcpy(rb, r, sizeof rb);
            }
            if (mw >= -1e-6f) break;
        }
        g = level == 1 ? m->face_start[f] + (uint32_t)best : 4 * g + (uint32_t)best;
        memcpy(q, rb, sizeof q);
        qn = 4;
    }
    if (g >= o->face_count || o->face_size[g] != 4) return v3(0, 0, 0);
    float cw[4];
    mvc_quad2(q, uv, cw);
    for (int k = 0; k < 4; k++) S = v3_add(S, v3_scale(o->co[o->loops[o->face_start[g] + (uint32_t)k]], cw[k]));
    return v3_sub(S, cage);
}

// The Tlender triangle of a point of tessellated face tf (the triangles of its polygon)
static void root_triangle(const Mesh* m, const uint32_t* face_tri, const uint32_t* face_tri_start, const HairTessFace* tf,
                          const float p[3], uint32_t* tri, float bary[2]) {
    *tri = UINT32_MAX;
    bary[0] = bary[1] = 0.0f;
    float best = INFINITY;
    for (uint32_t k = face_tri_start[tf->face]; k < face_tri_start[tf->face + 1]; k++) {
        uint32_t t = face_tri[k];
        vec3 a = m->co[m->loops[m->rindices[3 * t]]], b = m->co[m->loops[m->rindices[3 * t + 1]]],
             c = m->co[m->loops[m->rindices[3 * t + 2]]];
        vec3 q = v3(p[0], p[1], p[2]);
        vec3 e1 = v3_sub(b, a), e2 = v3_sub(c, a), d = v3_sub(q, a);
        float d11 = v3_dot(e1, e1), d12 = v3_dot(e1, e2), d22 = v3_dot(e2, e2), dp1 = v3_dot(d, e1), dp2 = v3_dot(d, e2);
        float den = d11 * d22 - d12 * d12;
        if (den == 0.0f) continue;
        float u = (d22 * dp1 - d12 * dp2) / den, v = (d11 * dp2 - d12 * dp1) / den;
        float out = fmaxf(0.0f, -u) + fmaxf(0.0f, -v) + fmaxf(0.0f, u + v - 1.0f);
        if (out < best) {
            best = out;
            *tri = t;
            bary[0] = fminf(fmaxf(u, 0.0f), 1.0f), bary[1] = fminf(fmaxf(v, 0.0f), 1.0f - bary[0]);
        }
    }
}

bool hair_psys_build(const HairPsys* p, const Hair* h, const Mesh* m, mat4 world, int nbr, int steps, bool render,
                     HairPsysStrands* out) {
    memset(out, 0, sizeof *out);
    frand_ensure();
    const HairGuides* gd = &h->guides;
    if (!p || !m || !m->vert_count || p->parent_count != gd->count || !p->pa || gd->count == 0) return false;
    Gen g;
    memset(&g, 0, sizeof g);
    g.p = p, g.h = h, g.m = m;
    m44_from(g.obmat, world);
    g.tf = hair_tessfaces(m, &g.ntf);
    if (!g.tf) return false;
    for (uint32_t i = 0; i < gd->count; i++)
        if (p->pa[i].num < 0 || (uint32_t)p->pa[i].num >= g.ntf || gd->start[i + 1] - gd->start[i] < 2) {
            free(g.tf);
            return false;
        }
    for (int k = 0; k < HPSYS_VG_COUNT; k++) {
        if (!p->vgroup[k][0]) continue;
        for (int vg = 0; vg < m->vgroup_count; vg++)
            if (strcmp(m->vgroups[vg].name, p->vgroup[k]) == 0) {
                float* w = malloc(sizeof *w * m->vert_count);
                if (!w) break;
                for (uint32_t v = 0; v < m->vert_count; v++) {
                    float x = m->vgroups[vg].w ? m->vgroups[vg].w[v] : 0.0f;
                    w[v] = (p->vg_neg & (1u << k)) ? 1.0f - x : x;
                }
                g.vg_mem[k] = w;
                g.vg[k] = w;
                break;
            }
    }
    if (p->flag & HPSYS_CLUMP_CURVE) g.curve_node[0] = curve_make(&p->clumpcurve);
    if (p->flag & HPSYS_ROUGH_CURVE) g.curve_node[1] = curve_make(&p->roughcurve);
    if (p->flag & HPSYS_TWIST_CURVE) g.curve_node[2] = curve_make(&p->twistcurve);
    if (p->texspace_auto) { // BKE_mesh_texspace_calc
        float mn[3] = { INFINITY, INFINITY, INFINITY }, mx[3] = { -INFINITY, -INFINITY, -INFINITY };
        for (uint32_t v = 0; v < m->vert_count; v++) {
            float c[3] = { m->co[v].x, m->co[v].y, m->co[v].z };
            for (int k = 0; k < 3; k++) mn[k] = fminf(mn[k], c[k]), mx[k] = fmaxf(mx[k], c[k]);
        }
        for (int k = 0; k < 3; k++) {
            g.texloc[k] = (mn[k] + mx[k]) / 2.0f;
            float sz = (mx[k] - mn[k]) / 2.0f;
            if (sz == 0.0f) sz = 1.0f;
            else if (sz > 0.0f && sz < 0.00001f) sz = 0.00001f;
            g.texsize[k] = sz;
        }
    } else {
        for (int k = 0; k < 3; k++) g.texloc[k] = p->texloc[k], g.texsize[k] = p->texsize[k];
    }
    g.totpart = (int)gd->count;
    g.segments = 1 << (steps < 0 ? 0 : (steps > 6 ? 6 : steps));
    g.extra = p->kink == HPSYS_KINK_SPIRAL ? p->kink_extra_steps : 0;
    g.keys = g.segments + 1 + g.extra;
    int children = p->childtype != HPSYS_CHILD_NONE && nbr > 0 ? nbr : 0;
    g.totchild = g.totpart * children;
    g.between = p->childtype == HPSYS_CHILD_INTERPOLATED;
    g.pcache = calloc((size_t)g.totpart * g.keys, sizeof *g.pcache);
    g.phairmat = malloc(sizeof *g.phairmat * g.totpart);
    g.porco = malloc(sizeof *g.porco * g.totpart);
    g.child = calloc((size_t)g.totchild + 1, sizeof *g.child);
    g.ccache = calloc((size_t)g.totchild * g.keys + 1, sizeof *g.ccache);
    g.csegs = calloc((size_t)g.totchild + 1, sizeof *g.csegs);
    bool ok = g.pcache && g.phairmat && g.porco && g.child && g.ccache && g.csegs;
    if (ok)
        for (int i = 0; i < g.totpart; i++) parent_path(&g, i);
    if (ok && g.totchild) {
        if (g.between) ok = distribute_children(&g, &out->approx);
        else distribute_simple(&g);
    }
    if (ok && g.totchild && g.between) {
        g.totparent = (int)((float)g.totchild * p->parents * 0.3f);
        if (render && p->child_nbr && p->ren_child_nbr)
            g.totparent = (int)((float)g.totparent * ((float)p->child_nbr / (float)p->ren_child_nbr));
        if (p->parents > 0.0f) find_parents(&g, render);
    }
    if (ok && g.totchild) {
        ChildJob j = { &g, 0, g.totparent < g.totchild ? g.totparent : g.totchild };
        tl_parallel_for((j.to - j.from + CHILD_CHUNK - 1) / CHILD_CHUNK, child_job, &j); // the virtual parents first
        j.from = j.to, j.to = g.totchild;
        tl_parallel_for((j.to - j.from + CHILD_CHUNK - 1) / CHILD_CHUNK, child_job, &j);
    }
    // out: the parents when drawn, then the children; in the object's space
    uint32_t np = (uint32_t)g.totpart;
    bool parents_drawn = !g.totchild || (p->flag & HPSYS_DRAW_PARENT);
    out->count = np + (uint32_t)g.totchild;
    out->points = g.keys;
    out->parents = np;
    out->parents_drawn = parents_drawn;
    if (ok) {
        out->pts = malloc(sizeof *out->pts * (size_t)out->count * out->points + 1);
        out->n = malloc(sizeof *out->n * (size_t)out->count + 1);
        out->tri = malloc(sizeof *out->tri * (size_t)out->count + 1);
        out->bary = malloc(sizeof *out->bary * (size_t)out->count + 1);
        out->len = malloc(sizeof *out->len * (size_t)out->count + 1);
        ok = out->pts && out->n && out->tri && out->bary && out->len;
    }
    uint32_t* face_tri = NULL;
    uint32_t* face_start = NULL;
    if (ok) {
        face_tri = malloc(sizeof *face_tri * (m->tri_count + 1));
        face_start = calloc((size_t)m->face_count + 2, sizeof *face_start);
        ok = face_tri && face_start;
        if (ok) {
            for (uint32_t t = 0; t < m->tri_count; t++) face_start[m->tri_face[t] + 1]++;
            for (uint32_t f = 0; f < m->face_count; f++) face_start[f + 1] += face_start[f];
            uint32_t* fill = calloc((size_t)m->face_count + 1, sizeof *fill);
            if (!fill) ok = false;
            else {
                for (uint32_t t = 0; t < m->tri_count; t++) {
                    uint32_t f = m->tri_face[t];
                    face_tri[face_start[f] + fill[f]++] = t;
                }
                free(fill);
            }
        }
    }
    mat4 inv;
    if (!mat4_inverse(world, &inv)) inv = mat4_identity();
    SubMap sm;
    bool sub = ok && submap_make(p, m, render, &sm);
    for (uint32_t s = 0; ok && s < out->count; s++) {
        const PKey* keys;
        int segs;
        const HairTessFace* tf;
        const float* fuv;
        if (s < np) {
            keys = g.pcache + (size_t)s * g.keys;
            segs = g.segments;
            tf = &g.tf[p->pa[s].num];
            fuv = p->pa[s].fuv;
        } else {
            int c = (int)(s - np);
            keys = g.ccache + (size_t)c * g.keys;
            segs = g.csegs[c];
            const Child* cp = &g.child[c];
            if (g.between) {
                tf = &g.tf[cp->num];
                fuv = cp->fuv;
            } else {
                tf = &g.tf[p->pa[cp->parent].num];
                fuv = p->pa[cp->parent].fuv;
            }
        }
        int n = segs < 0 ? 0 : segs + 1;
        out->n[s] = (uint16_t)(s < np && !parents_drawn ? 0 : n);
        vec3* o = out->pts + (size_t)s * out->points;
        float len = 0.0f;
        for (int k = 0; k < out->points; k++) {
            int kk = n ? (k < n ? k : n - 1) : 0;
            o[k] = mat4_mul_point(inv, v3(keys[kk].co[0], keys[kk].co[1], keys[kk].co[2]));
            if (k > 0 && k < n) len += v3_len(v3_sub(o[k], o[k - 1]));
        }
        out->len[s] = len;
        if (sub) { // the root on the subdivided surface (the strand keeps its shape)
            vec3 d = submap_delta(&sm, m, tf, fuv);
            for (int k = 0; k < out->points; k++) o[k] = v3_add(o[k], d);
        }
        float rp[3];
        tf_point(m, tf, fuv, rp);
        root_triangle(m, face_tri, face_start, tf, rp, &out->tri[s], out->bary[s]);
    }
    free(face_tri);
    free(face_start);
    if (sub) submap_free(&sm);
    if (!ok) hair_psys_strands_free(out);
    for (int k = 0; k < 3; k++) free(g.curve_node[k]);
    for (int k = 0; k < HPSYS_VG_COUNT; k++) free(g.vg_mem[k]);
    free(g.tf), free(g.pcache), free(g.phairmat), free(g.porco), free(g.child), free(g.ccache), free(g.csegs);
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// .tlend lines
// ---------------------------------------------------------------------------------------------------------------------

#define PSYS_NFLOATS 39
static float* psys_float_ptr(HairPsys* p, int i) {
    float* f[PSYS_NFLOATS] = { &p->childrad, &p->childflat, &p->clumpfac, &p->clumppow, &p->clump_noise_size, &p->rough1,
                               &p->rough1_size, &p->rough2, &p->rough2_size, &p->rough2_thres, &p->rough_end,
                               &p->rough_end_shape, &p->kink_amp, &p->kink_amp_clump, &p->kink_freq, &p->kink_shape,
                               &p->kink_flat, &p->kink_amp_random, &p->kink_axis_random, &p->twist, &p->clength,
                               &p->clength_thres, &p->randlength, &p->parting_fac, &p->parting_min, &p->parting_max,
                               &p->parents, &p->path_start, &p->path_end, &p->rad_root, &p->rad_tip, &p->rad_scale,
                               &p->shape, &p->texloc[0], &p->texloc[1], &p->texloc[2], &p->texsize[0],
                               &p->texsize[1], &p->texsize[2] };
    return f[i];
}

void hair_psys_write_text(FILE* f, const HairPsys* p) {
    if (!p) return;
    fprintf(f, "hpsys 1 %d %d %d %d %d %d %d %d %u %d %d %d %d %u %u %u\n", p->childtype, p->child_nbr, p->ren_child_nbr,
            p->draw_step, p->ren_step, p->from, p->seed, p->child_seed, p->flag, p->kink, p->kink_axis, p->kink_extra_steps,
            p->texspace_auto ? 1 : 0, (unsigned)p->vg_neg, p->parent_count, p->key_time_count);
    fprintf(f, "hpsysf");
    for (int i = 0; i < PSYS_NFLOATS; i++) fprintf(f, " %.9g", *psys_float_ptr((HairPsys*)p, i));
    fputc('\n', f);
    fprintf(f, "hpsysw");
    for (int i = 0; i < 16; i++) fprintf(f, " %.9g", p->world[i]);
    fputc('\n', f);
    const HairPsysCurve* cv[3] = { &p->clumpcurve, &p->roughcurve, &p->twistcurve };
    for (int c = 0; c < 3; c++) {
        fprintf(f, "hpsysc %d %d %d", c, cv[c]->count, cv[c]->extrapolate ? 1 : 0);
        for (int i = 0; i < cv[c]->count; i++) fprintf(f, " %.9g %.9g %d", cv[c]->x[i], cv[c]->y[i], cv[c]->handle[i]);
        fputc('\n', f);
    }
    for (int k = 0; k < HPSYS_VG_COUNT; k++)
        if (p->vgroup[k][0]) fprintf(f, "hpsysv %d %s\n", k, p->vgroup[k]);
    if (p->flag & HPSYS_SUBSURF) // v96 (older versions skip the line)
        fprintf(f, "hpsyss %d %d %d %d %d %d\n", p->sub_levels, p->sub_render_levels, p->sub_boundary, p->sub_creases ? 1 : 0,
                p->sub_limit ? 1 : 0, p->sub_simple ? 1 : 0);
    for (uint32_t i = 0; i < p->parent_count; i++) {
        const HairPsysParent* a = &p->pa[i];
        fprintf(f, "hpsysp %d %.9g %.9g %.9g %.9g %.9g\n", a->num, a->fuv[0], a->fuv[1], a->fuv[2], a->fuv[3], a->foffset);
    }
    if (p->key_time_count) {
        fprintf(f, "hpsyst");
        for (uint32_t i = 0; i < p->key_time_count; i++) fprintf(f, " %.9g", p->key_time[i]);
        fputc('\n', f);
    }
    fprintf(f, "hpsysend\n");
}

static char* psys_line(FILE* f, char** buf, size_t* cap) {
    size_t n = 0;
    if (!*buf) {
        *cap = 4096;
        if (!(*buf = malloc(*cap))) return NULL;
    }
    for (;;) {
        if (!fgets(*buf + n, (int)(*cap - n), f)) {
            if (n == 0) return NULL;
            break;
        }
        n += strlen(*buf + n);
        if (n && (*buf)[n - 1] == '\n') break;
        if (n + 1 >= *cap) {
            char* nb = realloc(*buf, *cap * 2);
            if (!nb) return NULL;
            *buf = nb;
            *cap *= 2;
        }
    }
    while (n && ((*buf)[n - 1] == '\n' || (*buf)[n - 1] == '\r')) (*buf)[--n] = '\0';
    return *buf;
}

HairPsys* hair_psys_read_text(FILE* f, const char* line) {
    HairPsys* p = hair_psys_new();
    if (!p) return NULL;
    int ver, ta;
    unsigned vn, pc, kc, flag;
    if (sscanf(line, "hpsys %d %d %d %d %d %d %d %d %d %u %d %d %d %d %u %u %u", &ver, &p->childtype, &p->child_nbr,
               &p->ren_child_nbr, &p->draw_step, &p->ren_step, &p->from, &p->seed, &p->child_seed, &flag, &p->kink,
               &p->kink_axis, &p->kink_extra_steps, &ta, &vn, &pc, &kc) != 17 || pc > 50000000u || kc > 500000000u ||
        p->kink_axis < 0 || p->kink_axis > 2) {
        hair_psys_free(p);
        return NULL;
    }
    p->flag = flag, p->texspace_auto = ta != 0, p->vg_neg = (uint16_t)vn;
    p->pa = calloc(pc ? pc : 1, sizeof *p->pa);
    p->key_time = kc ? calloc(kc, sizeof *p->key_time) : NULL;
    if (!p->pa || (kc && !p->key_time)) {
        hair_psys_free(p);
        return NULL;
    }
    char* buf = NULL;
    size_t cap = 0;
    uint32_t np = 0;
    bool ok = false;
    while (psys_line(f, &buf, &cap)) {
        if (strcmp(buf, "hpsysend") == 0) {
            ok = np == pc;
            break;
        }
        char* s = buf;
        int used = 0;
        if (strncmp(s, "hpsysf ", 7) == 0) {
            s += 6;
            for (int i = 0; i < PSYS_NFLOATS; i++, s += used)
                if (sscanf(s, " %f%n", psys_float_ptr(p, i), &used) != 1) goto done;
        } else if (strncmp(s, "hpsysw ", 7) == 0) {
            s += 6;
            for (int i = 0; i < 16; i++, s += used)
                if (sscanf(s, " %f%n", &p->world[i], &used) != 1) goto done;
        } else if (strncmp(s, "hpsysc ", 7) == 0) {
            int c, n, ex;
            if (sscanf(s, "hpsysc %d %d %d%n", &c, &n, &ex, &used) != 3 || c < 0 || c > 2 || n < 0 || n > HPSYS_CURVE_MAX) goto done;
            HairPsysCurve* cv = c == 0 ? &p->clumpcurve : c == 1 ? &p->roughcurve : &p->twistcurve;
            cv->count = n, cv->extrapolate = ex != 0;
            s += used;
            for (int i = 0; i < n; i++, s += used) {
                int hd;
                if (sscanf(s, " %f %f %d%n", &cv->x[i], &cv->y[i], &hd, &used) != 3) goto done;
                cv->handle[i] = (uint8_t)hd;
            }
        } else if (strncmp(s, "hpsysv ", 7) == 0) {
            int k;
            if (sscanf(s, "hpsysv %d %n", &k, &used) < 1 || k < 0 || k >= HPSYS_VG_COUNT) goto done;
            snprintf(p->vgroup[k], sizeof p->vgroup[k], "%s", s + used);
        } else if (strncmp(s, "hpsyss ", 7) == 0) {
            int lv, rl, bd, cr, li, si;
            if (sscanf(s, "hpsyss %d %d %d %d %d %d", &lv, &rl, &bd, &cr, &li, &si) != 6) goto done;
            p->sub_levels = lv, p->sub_render_levels = rl, p->sub_boundary = (uint8_t)bd, p->sub_creases = cr != 0;
            p->sub_limit = li != 0;
            p->sub_simple = si != 0;
        } else if (strncmp(s, "hpsysp ", 7) == 0) {
            if (np >= pc) goto done;
            HairPsysParent* a = &p->pa[np++];
            if (sscanf(s, "hpsysp %d %f %f %f %f %f", &a->num, &a->fuv[0], &a->fuv[1], &a->fuv[2], &a->fuv[3], &a->foffset) != 6)
                goto done;
        } else if (strncmp(s, "hpsyst", 6) == 0) {
            s += 6;
            for (uint32_t i = 0; i < kc; i++, s += used)
                if (sscanf(s, " %f%n", &p->key_time[i], &used) != 1) goto done;
            p->key_time_count = kc;
        }
    }
done:
    free(buf);
    if (!ok) {
        hair_psys_free(p);
        return NULL;
    }
    p->parent_count = pc;
    return p;
}

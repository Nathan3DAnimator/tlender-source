#include "rig_euler.h"

#include <math.h>

// Blender's RotOrderInfo: the axes in order and the parity
static const int k_axes[ROT_ORDER_COUNT][3] = { { 0, 1, 2 }, { 0, 1, 2 }, { 0, 2, 1 }, { 1, 0, 2 }, { 1, 2, 0 }, { 2, 0, 1 }, { 2, 1, 0 } };
static const bool k_parity[ROT_ORDER_COUNT] = { false, false, true, true, false, false, true };

static int order_ok(int order) { return order >= ROT_ORDER_XYZ && order < ROT_ORDER_COUNT ? order : ROT_ORDER_XYZ; }

// M[c][r] as Blender indexes its float[3][3] (column c, row r); Tlender's mat4 is column-major too
#define M(mat_, col_, row_) ((mat_).m[(col_) * 4 + (row_)])

mat4 euler_order_to_mat(vec3 e, int order) {
    order = order_ok(order);
    int i = k_axes[order][0], j = k_axes[order][1], k = k_axes[order][2];
    double ti = v3_get(e, i), tj = v3_get(e, j), th = v3_get(e, k);
    if (k_parity[order]) ti = -ti, tj = -tj, th = -th;
    double ci = cos(ti), cj = cos(tj), ch = cos(th), si = sin(ti), sj = sin(tj), sh = sin(th);
    double cc = ci * ch, cs = ci * sh, sc = si * ch, ss = si * sh;
    mat4 m = mat4_identity();
    M(m, i, i) = (float)(cj * ch);
    M(m, j, i) = (float)(sj * sc - cs);
    M(m, k, i) = (float)(sj * cc + ss);
    M(m, i, j) = (float)(cj * sh);
    M(m, j, j) = (float)(sj * ss + cc);
    M(m, k, j) = (float)(sj * cs - sc);
    M(m, i, k) = (float)(-sj);
    M(m, j, k) = (float)(cj * si);
    M(m, k, k) = (float)(cj * ci);
    return m;
}

static mat4 normalized3(mat4 m) {
    mat4 r = mat4_identity();
    for (int c = 0; c < 3; c++) {
        vec3 v = v3(M(m, c, 0), M(m, c, 1), M(m, c, 2));
        float l = v3_len(v);
        if (l > 1e-35f) v = v3_scale(v, 1.0f / l);
        M(r, c, 0) = v.x, M(r, c, 1) = v.y, M(r, c, 2) = v.z;
    }
    return r;
}

// Blender's mat3_normalized_to_eulo2: the two Euler solutions of a rotation.
static void two_solutions(mat4 m, int order, vec3* e1, vec3* e2) {
    int i = k_axes[order][0], j = k_axes[order][1], k = k_axes[order][2];
    float cy = hypotf(M(m, i, i), M(m, i, j));
    float a[3], b[3];
    if (cy > 16.0f * 1.1920929e-7f) {
        a[i] = atan2f(M(m, j, k), M(m, k, k));
        a[j] = atan2f(-M(m, i, k), cy);
        a[k] = atan2f(M(m, i, j), M(m, i, i));
        b[i] = atan2f(-M(m, j, k), -M(m, k, k));
        b[j] = atan2f(-M(m, i, k), -cy);
        b[k] = atan2f(-M(m, i, j), -M(m, i, i));
    } else {
        a[i] = atan2f(-M(m, k, j), M(m, j, j));
        a[j] = atan2f(-M(m, i, k), cy);
        a[k] = 0.0f;
        b[0] = a[0], b[1] = a[1], b[2] = a[2];
    }
    float s = k_parity[order] ? -1.0f : 1.0f;
    *e1 = v3(a[0] * s, a[1] * s, a[2] * s);
    *e2 = v3(b[0] * s, b[1] * s, b[2] * s);
}

vec3 euler_order_from_mat(mat4 m, int order) {
    order = order_ok(order);
    vec3 e1, e2;
    two_solutions(normalized3(m), order, &e1, &e2);
    float d1 = fabsf(e1.x) + fabsf(e1.y) + fabsf(e1.z), d2 = fabsf(e2.x) + fabsf(e2.y) + fabsf(e2.z);
    return d1 > d2 ? e2 : e1;
}

void euler_compatible(vec3* e, vec3 old) {
    const float pi_thresh = 5.1f, pi_x2 = 6.28318531f;
    float eu[3] = { e->x, e->y, e->z }, od[3] = { old.x, old.y, old.z }, d[3];
    for (int i = 0; i < 3; i++) {
        d[i] = eu[i] - od[i];
        if (d[i] > pi_thresh) {
            eu[i] -= floorf(d[i] / pi_x2 + 0.5f) * pi_x2;
            d[i] = eu[i] - od[i];
        } else if (d[i] < -pi_thresh) {
            eu[i] += floorf(-d[i] / pi_x2 + 0.5f) * pi_x2;
            d[i] = eu[i] - od[i];
        }
    }
    for (int i = 0; i < 3; i++) { // one axis over 180 degrees and the other two small
        int j = (i + 1) % 3, k = (i + 2) % 3;
        if (fabsf(d[i]) > 3.2f && fabsf(d[j]) < 1.6f && fabsf(d[k]) < 1.6f) eu[i] += d[i] > 0.0f ? -pi_x2 : pi_x2;
    }
    *e = v3(eu[0], eu[1], eu[2]);
}

vec3 euler_order_from_mat_compatible(mat4 m, vec3 old, int order) {
    order = order_ok(order);
    vec3 e1, e2;
    two_solutions(normalized3(m), order, &e1, &e2);
    euler_compatible(&e1, old);
    euler_compatible(&e2, old);
    float d1 = fabsf(e1.x - old.x) + fabsf(e1.y - old.y) + fabsf(e1.z - old.z);
    float d2 = fabsf(e2.x - old.x) + fabsf(e2.y - old.y) + fabsf(e2.z - old.z);
    return d1 > d2 ? e2 : e1;
}

void euler_order_rotate(vec3* e, int order, int axis, float angle) {
    vec3 a = v3(0, 0, 0);
    v3_set(&a, axis, angle);
    mat4 r = mat4_mul(euler_order_to_mat(*e, order), euler_order_to_mat(a, order));
    *e = euler_order_from_mat(r, order);
}

static vec3 unit_len(vec3 v, float* len) {
    float l = v3_len(v);
    *len = l;
    return l > 1e-35f ? v3_scale(v, 1.0f / l) : v3(0, 0, 0);
}

// Blender's orthogonalize_stable (v1 the reference)
static void ortho_stable(vec3* v1, vec3* v2, vec3* v3p, bool normalize) {
    float l1 = v3_dot(*v1, *v1);
    if (l1 > 0.0f) {
        *v2 = v3_sub(*v2, v3_scale(*v1, v3_dot(*v2, *v1) / l1));
        *v3p = v3_sub(*v3p, v3_scale(*v1, v3_dot(*v3p, *v1) / l1));
        if (normalize) *v1 = v3_scale(*v1, 1.0f / sqrtf(l1));
    }
    float len2, len3;
    vec3 n2 = unit_len(*v2, &len2), n3 = unit_len(*v3p, &len3);
    float c = v3_dot(n2, n3), ac = fabsf(c);
    if (ac > 1e-4f && ac < 1.0f - 1.1920929e-7f) { // FLT_EPSILON
        float angle = acosf(c), target = angle + (1.57079633f - angle) / 2.0f;
        n2 = v3_sub(n2, v3_scale(n3, c));
        n2 = v3_scale(n2, sinf(target) / v3_len(n2));
        n2 = v3_add(n2, v3_scale(n3, cosf(target)));
        float dummy;
        n3 = unit_len(v3_cross(v3_cross(n2, n3), n2), &dummy);
        if (!normalize) {
            float f = sqrtf(sinf(angle));
            *v2 = v3_scale(n2, f * len2);
            *v3p = v3_scale(n3, f * len3);
        }
    }
    if (normalize) {
        *v2 = n2;
        *v3p = n3;
    }
}

void mat4_ortho_stable(mat4* m, int axis, bool normalize) {
    vec3 c[3];
    for (int k = 0; k < 3; k++) c[k] = v3(M(*m, k, 0), M(*m, k, 1), M(*m, k, 2));
    if (axis == 0) ortho_stable(&c[0], &c[1], &c[2], normalize);
    else if (axis == 1) ortho_stable(&c[1], &c[0], &c[2], normalize);
    else ortho_stable(&c[2], &c[0], &c[1], normalize);
    for (int k = 0; k < 3; k++) M(*m, k, 0) = c[k].x, M(*m, k, 1) = c[k].y, M(*m, k, 2) = c[k].z;
}

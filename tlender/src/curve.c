// Curve objects: data and evaluation (curve.h). The evaluation follows Blender's own code closely, in float like it,
// so the mesh comes out the same (tests/test_curve.c against Blender 5.1).
#include "curve.h"
#include "text3d.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#ifndef M_PI_2
#define M_PI_2 1.57079632679489661923
#endif
#ifndef M_SQRT2
#define M_SQRT2 1.41421356237309504880
#endif

// ---------------------------------------------------------------------------------------------------------------
// Blender's small vector and quaternion functions (BLI_math), float as there
// ---------------------------------------------------------------------------------------------------------------

static void copy3(float r[3], const float a[3]) { r[0] = a[0], r[1] = a[1], r[2] = a[2]; }
static void sub3(float r[3], const float a[3], const float b[3]) { r[0] = a[0] - b[0], r[1] = a[1] - b[1], r[2] = a[2] - b[2]; }
static float dot3(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static float len3(const float a[3]) { return sqrtf(dot3(a, a)); }
static void cross3(float r[3], const float a[3], const float b[3]) {
    float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
    r[0] = x, r[1] = y, r[2] = z;
}
static float normalize3(float v[3]) {
    float d = dot3(v, v);
    if (d > 1.0e-35f) {
        d = sqrtf(d);
        float k = 1.0f / d;
        v[0] *= k, v[1] *= k, v[2] *= k;
    } else {
        v[0] = v[1] = v[2] = 0.0f;
        d = 0.0f;
    }
    return d;
}
static bool is_zero3(const float v[3]) { return v[0] == 0.0f && v[1] == 0.0f && v[2] == 0.0f; }
static float saasin(float f) { return f <= -1.0f ? -(float)M_PI_2 : (f >= 1.0f ? (float)M_PI_2 : asinf(f)); }
static float saacos(float f) { return f <= -1.0f ? (float)M_PI : (f >= 1.0f ? 0.0f : acosf(f)); }
static float angle_normalized3(const float a[3], const float b[3]) {
    float d[3];
    if (dot3(a, b) >= 0.0f) {
        sub3(d, a, b);
        return 2.0f * saasin(len3(d) / 2.0f);
    }
    d[0] = a[0] + b[0], d[1] = a[1] + b[1], d[2] = a[2] + b[2];
    return (float)M_PI - 2.0f * saasin(len3(d) / 2.0f);
}
static void bisect3(float r[3], const float a[3], const float b[3], const float c[3]) {
    float d12[3], d23[3];
    sub3(d12, b, a);
    sub3(d23, c, b);
    normalize3(d12);
    normalize3(d23);
    r[0] = d12[0] + d23[0], r[1] = d12[1] + d23[1], r[2] = d12[2] + d23[2];
    normalize3(r);
}
static bool compare3(const float a[3], const float b[3], float limit) {
    return fabsf(a[0] - b[0]) <= limit && fabsf(a[1] - b[1]) <= limit && fabsf(a[2] - b[2]) <= limit;
}

static void unit_qt(float q[4]) { q[0] = 1.0f, q[1] = q[2] = q[3] = 0.0f; }
static void mul_qt_qtqt(float q[4], const float a[4], const float b[4]) {
    float t0 = a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3];
    float t1 = a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2];
    float t2 = a[0] * b[2] + a[2] * b[0] + a[3] * b[1] - a[1] * b[3];
    q[3] = a[0] * b[3] + a[3] * b[0] + a[1] * b[2] - a[2] * b[1];
    q[0] = t0, q[1] = t1, q[2] = t2;
}
static void mul_qt_v3(const float q[4], float r[3]) {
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
static void axis_angle_normalized_to_quat(float q[4], const float axis[3], float angle) {
    float phi = 0.5f * angle, si = sinf(phi), co = cosf(phi);
    q[0] = co, q[1] = axis[0] * si, q[2] = axis[1] * si, q[3] = axis[2] * si;
}
static void axis_angle_to_quat(float q[4], const float axis[3], float angle) {
    float n[3] = { axis[0], axis[1], axis[2] };
    if (normalize3(n) != 0.0f) axis_angle_normalized_to_quat(q, n, angle);
    else unit_qt(q);
}
static void normalize_qt(float q[4]) {
    float len = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (len != 0.0f) {
        float k = 1.0f / len;
        q[0] *= k, q[1] *= k, q[2] *= k, q[3] *= k;
    } else {
        q[1] = 1.0f;
        q[0] = q[2] = q[3] = 0.0f;
    }
}
static void interp_qt_qtqt(float q[4], const float a[4], const float b[4], float t) {
    float quat[4], cosom = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3], sc1, sc2;
    if (cosom < 0.0f) {
        cosom = -cosom;
        for (int i = 0; i < 4; i++) quat[i] = -a[i];
    } else {
        for (int i = 0; i < 4; i++) quat[i] = a[i];
    }
    if ((1.0f - cosom) > 0.0001f) {
        float omega = acosf(cosom), sinom = sinf(omega);
        sc1 = sinf((1.0f - t) * omega) / sinom;
        sc2 = sinf(t * omega) / sinom;
    } else {
        sc1 = 1.0f - t;
        sc2 = t;
    }
    for (int i = 0; i < 4; i++) q[i] = sc1 * quat[i] + sc2 * b[i];
}
// m[c] is the image of axis c (Blender's column-major float[3][3])
static void quat_to_mat3(float m[3][3], const float q[4]) {
    double q0 = M_SQRT2 * (double)q[0], q1 = M_SQRT2 * (double)q[1], q2 = M_SQRT2 * (double)q[2], q3 = M_SQRT2 * (double)q[3];
    double qda = q0 * q1, qdb = q0 * q2, qdc = q0 * q3, qaa = q1 * q1, qab = q1 * q2, qac = q1 * q3, qbb = q2 * q2,
           qbc = q2 * q3, qcc = q3 * q3;
    m[0][0] = (float)(1.0 - qbb - qcc), m[0][1] = (float)(qdc + qab), m[0][2] = (float)(-qdb + qac);
    m[1][0] = (float)(-qdc + qab), m[1][1] = (float)(1.0 - qaa - qcc), m[1][2] = (float)(qda + qbc);
    m[2][0] = (float)(qdb + qac), m[2][1] = (float)(-qda + qbc), m[2][2] = (float)(1.0 - qaa - qbb);
}
static bool invert_m3(float r[3][3], float m[3][3]) {
    float a = m[0][0], b = m[0][1], c = m[0][2], d = m[1][0], e = m[1][1], f = m[1][2], g = m[2][0], h = m[2][1], i = m[2][2];
    float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (det == 0.0f) return false;
    float k = 1.0f / det;
    r[0][0] = (e * i - f * h) * k, r[0][1] = (c * h - b * i) * k, r[0][2] = (b * f - c * e) * k;
    r[1][0] = (f * g - d * i) * k, r[1][1] = (a * i - c * g) * k, r[1][2] = (c * d - a * f) * k;
    r[2][0] = (d * h - e * g) * k, r[2][1] = (b * g - a * h) * k, r[2][2] = (a * e - b * d) * k;
    return true;
}
static void mul_m3_v3(float m[3][3], float v[3]) {
    float x = v[0], y = v[1], z = v[2];
    v[0] = m[0][0] * x + m[1][0] * y + m[2][0] * z;
    v[1] = m[0][1] * x + m[1][1] * y + m[2][1] * z;
    v[2] = m[0][2] * x + m[1][2] * y + m[2][2] * z;
}

// Blender's vec_to_quat: the rotation that takes the axis (0..2 +X/Y/Z, 3..5 -X/Y/Z) to vec, upflag up.
static void vec_to_quat(float q[4], const float vec[3], int axis, int upflag) {
    const float eps = 1e-4f;
    float nor[3], tvec[3], co;
    unit_qt(q);
    float len = len3(vec);
    if (len == 0.0f) return;
    if (axis > 2) {
        copy3(tvec, vec);
        axis -= 3;
    } else {
        tvec[0] = -vec[0], tvec[1] = -vec[1], tvec[2] = -vec[2];
    }
    if (axis == 0) {
        nor[0] = 0.0f, nor[1] = -tvec[2], nor[2] = tvec[1];
        if (fabsf(tvec[1]) + fabsf(tvec[2]) < eps) nor[1] = 1.0f;
        co = tvec[0];
    } else if (axis == 1) {
        nor[0] = tvec[2], nor[1] = 0.0f, nor[2] = -tvec[0];
        if (fabsf(tvec[0]) + fabsf(tvec[2]) < eps) nor[2] = 1.0f;
        co = tvec[1];
    } else {
        nor[0] = -tvec[1], nor[1] = tvec[0], nor[2] = 0.0f;
        if (fabsf(tvec[0]) + fabsf(tvec[1]) < eps) nor[0] = 1.0f;
        co = tvec[2];
    }
    co /= len;
    normalize3(nor);
    axis_angle_normalized_to_quat(q, nor, saacos(co));
    if (axis != upflag) {
        float mat[3][3], q2[4], angle;
        const float* fp = mat[2];
        quat_to_mat3(mat, q);
        if (axis == 0) angle = upflag == 1 ? 0.5f * atan2f(fp[2], fp[1]) : -0.5f * atan2f(fp[1], fp[2]);
        else if (axis == 1) angle = upflag == 0 ? -0.5f * atan2f(fp[2], fp[0]) : 0.5f * atan2f(fp[0], fp[2]);
        else angle = upflag == 0 ? 0.5f * atan2f(-fp[1], -fp[0]) : -0.5f * atan2f(-fp[0], -fp[1]);
        co = cosf(angle);
        float si = sinf(angle) / len;
        q2[0] = co, q2[1] = tvec[0] * si, q2[2] = tvec[1] * si, q2[3] = tvec[2] * si;
        mul_qt_qtqt(q, q2, q);
    }
}

// Blender's tri_to_quat with v1 at the origin: z to the triangle's normal, x along v1 -> v2.
static void tri_to_quat(float quat[4], const float v1[3], const float v2[3], const float v3[3]) {
    float vec[3], q1[4], q2[4], n[3], mat[3][3], imat[3][3], e1[3], e2[3];
    sub3(e1, v1, v2);
    sub3(e2, v2, v3);
    cross3(vec, e1, e2);
    normalize3(vec);
    n[0] = vec[1], n[1] = -vec[0], n[2] = 0.0f;
    normalize3(n);
    if (n[0] == 0.0f && n[1] == 0.0f) n[0] = 1.0f;
    float angle = -0.5f * saacos(vec[2]), co = cosf(angle), si = sinf(angle);
    q1[0] = co, q1[1] = n[0] * si, q1[2] = n[1] * si, q1[3] = 0.0f;
    quat_to_mat3(mat, q1);
    if (!invert_m3(imat, mat)) memset(imat, 0, sizeof imat);
    sub3(vec, v2, v1);
    mul_m3_v3(imat, vec);
    vec[2] = 0.0f;
    normalize3(vec);
    angle = 0.5f * atan2f(vec[1], vec[0]);
    co = cosf(angle), si = sinf(angle);
    q2[0] = co, q2[1] = 0.0f, q2[2] = 0.0f, q2[3] = si;
    mul_qt_qtqt(quat, q1, q2);
}

// ---------------------------------------------------------------------------------------------------------------
// Data
// ---------------------------------------------------------------------------------------------------------------

void curve_point_default(CurvePoint* p) {
    memset(p, 0, sizeof *p);
    p->ht1 = p->ht2 = CV_HANDLE_AUTO;
    p->w = 1.0f;
    p->radius = 1.0f;
}

void spline_init(CurveSpline* sp, int type, int resolu) {
    memset(sp, 0, sizeof *sp);
    sp->type = (uint8_t)type;
    sp->order = 4;
    sp->resolu = resolu > 0 ? resolu : 12;
    sp->smooth = true;
}

void curve_reset(Curve* cu) {
    memset(cu, 0, sizeof *cu);
    cu->used = true;
    cu->is_3d = true;
    cu->resolu = 12;
    cu->twist_mode = CURVE_TWIST_MINIMUM;
    cu->bevel_res = 4;
    cu->path = true;
    cu->path_duration = 100;
    cu->path_radius = true;
    cu->active_spline = cu->active_point = -1;
    cu->revision = 1;
}

void curve_free(Curve* cu) {
    curve_eval_cache_free(cu->eval_cache);
    free(cu->text);
    for (int i = 0; i < cu->spline_count; i++) free(cu->splines[i].pts);
    free(cu->splines);
    memset(cu, 0, sizeof *cu);
}

bool curve_copy(Curve* dst, const Curve* src) {
    *dst = *src;
    dst->eval_cache = NULL;
    dst->text = NULL;
    if (src->text && (dst->text = malloc(sizeof *dst->text)) != NULL) *dst->text = *src->text; // I28
    dst->splines = NULL;
    dst->spline_cap = 0;
    if (src->spline_count) {
        dst->splines = malloc(sizeof *dst->splines * (size_t)src->spline_count);
        if (!dst->splines) {
            dst->spline_count = 0;
            return false;
        }
        dst->spline_cap = src->spline_count;
        for (int i = 0; i < src->spline_count; i++) {
            dst->splines[i] = src->splines[i];
            dst->splines[i].pts = NULL;
            dst->splines[i].cap = 0;
            int n = src->splines[i].count;
            if (n) {
                dst->splines[i].pts = malloc(sizeof(CurvePoint) * (size_t)n);
                if (!dst->splines[i].pts) {
                    dst->spline_count = i;
                    return false;
                }
                memcpy(dst->splines[i].pts, src->splines[i].pts, sizeof(CurvePoint) * (size_t)n);
                dst->splines[i].cap = n;
            }
        }
    }
    return true;
}

void curve_changed(Curve* cu) {
    for (int i = 0; i < cu->spline_count; i++) spline_handles_calc(&cu->splines[i]);
    cu->revision++;
}

CurveSpline* curve_add_spline(Curve* cu, int type) {
    if (cu->spline_count == cu->spline_cap) {
        int cap = cu->spline_cap ? cu->spline_cap * 2 : 4;
        CurveSpline* p = realloc(cu->splines, sizeof *p * (size_t)cap);
        if (!p) return NULL;
        cu->splines = p;
        cu->spline_cap = cap;
    }
    CurveSpline* sp = &cu->splines[cu->spline_count++];
    spline_init(sp, type, cu->resolu);
    return sp;
}

void curve_remove_spline(Curve* cu, int index) {
    if (index < 0 || index >= cu->spline_count) return;
    free(cu->splines[index].pts);
    memmove(cu->splines + index, cu->splines + index + 1, sizeof *cu->splines * (size_t)(cu->spline_count - index - 1));
    cu->spline_count--;
    if (cu->active_spline == index) cu->active_spline = cu->active_point = -1;
    else if (cu->active_spline > index) cu->active_spline--;
}

static bool spline_reserve(CurveSpline* sp, int n) {
    if (n <= sp->cap) return true;
    int cap = sp->cap ? sp->cap * 2 : 4;
    while (cap < n) cap *= 2;
    CurvePoint* p = realloc(sp->pts, sizeof *p * (size_t)cap);
    if (!p) return false;
    sp->pts = p;
    sp->cap = cap;
    return true;
}

CurvePoint* spline_add_point(CurveSpline* sp) {
    if (!spline_reserve(sp, sp->count + 1)) return NULL;
    CurvePoint* p = &sp->pts[sp->count++];
    curve_point_default(p);
    return p;
}

bool spline_insert_point(CurveSpline* sp, int at, const CurvePoint* p) {
    if (at < 0) at = 0;
    if (at > sp->count) at = sp->count;
    if (!spline_reserve(sp, sp->count + 1)) return false;
    memmove(sp->pts + at + 1, sp->pts + at, sizeof *sp->pts * (size_t)(sp->count - at));
    sp->pts[at] = *p;
    sp->count++;
    return true;
}

void spline_remove_point(CurveSpline* sp, int index) {
    if (index < 0 || index >= sp->count) return;
    memmove(sp->pts + index, sp->pts + index + 1, sizeof *sp->pts * (size_t)(sp->count - index - 1));
    sp->count--;
}

const char* curve_spline_type_name(int type) {
    switch (type) {
    case CURVE_POLY: return N_("Poly");
    case CURVE_BEZIER: return N_("Bézier");
    case CURVE_NURBS: return N_("NURBS");
    default: return "?";
    }
}

const char* curve_handle_type_name(int type) {
    switch (type) {
    case CV_HANDLE_FREE: return N_("Livre");
    case CV_HANDLE_AUTO: return N_("Automática");
    case CV_HANDLE_VECTOR: return N_("Vetor");
    case CV_HANDLE_ALIGNED: return N_("Alinhada");
    case CV_HANDLE_AUTO_CLAMPED: return N_("Automática presa");
    default: return "?";
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Bezier handles (Blender's calchandleNurb_intern for curves: lengths in 3D, no F-curve smoothing)
// ---------------------------------------------------------------------------------------------------------------

static bool is_auto(int h) { return h == CV_HANDLE_AUTO || h == CV_HANDLE_AUTO_CLAMPED; }

static void calc_handle(CurvePoint* bezt, const CurvePoint* prev, const CurvePoint* next) {
    if (bezt->ht1 == CV_HANDLE_FREE && bezt->ht2 == CV_HANDLE_FREE) return;
    float p2[3] = { bezt->co.x, bezt->co.y, bezt->co.z }, pt[3], p1[3], p3[3];
    float h1[3] = { bezt->h1.x, bezt->h1.y, bezt->h1.z }, h2[3] = { bezt->h2.x, bezt->h2.y, bezt->h2.z };
    if (!prev) {
        float n[3] = { next->co.x, next->co.y, next->co.z };
        for (int i = 0; i < 3; i++) pt[i] = 2.0f * p2[i] - n[i];
        copy3(p1, pt);
    } else {
        p1[0] = prev->co.x, p1[1] = prev->co.y, p1[2] = prev->co.z;
    }
    if (!next) {
        for (int i = 0; i < 3; i++) p3[i] = 2.0f * p2[i] - p1[i];
    } else {
        p3[0] = next->co.x, p3[1] = next->co.y, p3[2] = next->co.z;
    }
    float dvec_a[3], dvec_b[3];
    sub3(dvec_a, p2, p1);
    sub3(dvec_b, p3, p2);
    float len_a = len3(dvec_a), len_b = len3(dvec_b);
    if (len_a == 0.0f) len_a = 1.0f;
    if (len_b == 0.0f) len_b = 1.0f;
    if (is_auto(bezt->ht1) || is_auto(bezt->ht2)) {
        float tvec[3];
        for (int i = 0; i < 3; i++) tvec[i] = dvec_b[i] / len_b + dvec_a[i] / len_a;
        float len = len3(tvec) * 2.5614f;
        if (len != 0.0f) {
            if (len_a > 5.0f * len_b) len_a = 5.0f * len_b;
            if (len_b > 5.0f * len_a) len_b = 5.0f * len_a;
            if (is_auto(bezt->ht1)) {
                float la = len_a / len;
                for (int i = 0; i < 3; i++) h1[i] = p2[i] - tvec[i] * la;
                if (bezt->ht1 == CV_HANDLE_AUTO_CLAMPED && next && prev) { // keep horizontal (Y) at extremes
                    float y1 = prev->co.y - p2[1], y2 = next->co.y - p2[1];
                    if ((y1 <= 0.0f && y2 <= 0.0f) || (y1 >= 0.0f && y2 >= 0.0f)) h1[1] = p2[1];
                    else if (y1 <= 0.0f ? prev->co.y > h1[1] : prev->co.y < h1[1]) h1[1] = prev->co.y;
                }
            }
            if (is_auto(bezt->ht2)) {
                float lb = len_b / len;
                for (int i = 0; i < 3; i++) h2[i] = p2[i] + tvec[i] * lb;
                if (bezt->ht2 == CV_HANDLE_AUTO_CLAMPED && next && prev) {
                    float y1 = prev->co.y - p2[1], y2 = next->co.y - p2[1];
                    if ((y1 <= 0.0f && y2 <= 0.0f) || (y1 >= 0.0f && y2 >= 0.0f)) h2[1] = p2[1];
                    else if (y1 <= 0.0f ? next->co.y < h2[1] : next->co.y > h2[1]) h2[1] = next->co.y;
                }
            }
        }
    }
    if (bezt->ht1 == CV_HANDLE_VECTOR)
        for (int i = 0; i < 3; i++) h1[i] = p2[i] - dvec_a[i] / 3.0f;
    if (bezt->ht2 == CV_HANDLE_VECTOR)
        for (int i = 0; i < 3; i++) h2[i] = p2[i] + dvec_b[i] / 3.0f;
    bool skip_align = bezt->ht1 == CV_HANDLE_FREE || bezt->ht2 == CV_HANDLE_FREE ||
                      (is_auto(bezt->ht1) && is_auto(bezt->ht2));
    if (!skip_align) {
        float d1[3], d2[3];
        sub3(d1, p2, h1);
        sub3(d2, p2, h2);
        len_a = len3(d1);
        len_b = len3(d2);
        if (len_a == 0.0f) len_a = 1.0f;
        if (len_b == 0.0f) len_b = 1.0f;
        float ratio = len_a / len_b;
        const float eps = 1e-5f;
        // Order of calculation: the selected left handle leads (Blender's f1 test).
        if (bezt->sel & CURVE_SEL_H1) {
            if (bezt->ht2 == CV_HANDLE_ALIGNED && len_a > eps)
                for (int i = 0; i < 3; i++) h2[i] = p2[i] + (1.0f / ratio) * (p2[i] - h1[i]);
            if (bezt->ht1 == CV_HANDLE_ALIGNED && len_b > eps)
                for (int i = 0; i < 3; i++) h1[i] = p2[i] + ratio * (p2[i] - h2[i]);
        } else {
            if (bezt->ht1 == CV_HANDLE_ALIGNED && len_b > eps)
                for (int i = 0; i < 3; i++) h1[i] = p2[i] + ratio * (p2[i] - h2[i]);
            if (bezt->ht2 == CV_HANDLE_ALIGNED && len_a > eps)
                for (int i = 0; i < 3; i++) h2[i] = p2[i] + (1.0f / ratio) * (p2[i] - h1[i]);
        }
    }
    bezt->h1 = v3(h1[0], h1[1], h1[2]);
    bezt->h2 = v3(h2[0], h2[1], h2[2]);
}

void spline_handles_calc(CurveSpline* sp) {
    if (sp->type != CURVE_BEZIER || sp->count < 2) return;
    int a = sp->count;
    CurvePoint* bezt = sp->pts;
    CurvePoint* prev = sp->cyclic ? bezt + (a - 1) : NULL;
    CurvePoint* next = bezt + 1;
    while (a--) {
        calc_handle(bezt, prev, next);
        prev = bezt;
        if (a == 1) next = sp->cyclic ? sp->pts : NULL;
        else if (next) next++;
        bezt++;
    }
}

// ---------------------------------------------------------------------------------------------------------------
// NURBS (Blender 5's bke::curves::nurbs: knots, the span-by-span sampling, the control points when invalid)
// ---------------------------------------------------------------------------------------------------------------

bool spline_valid(const CurveSpline* sp) {
    if (sp->count <= 1) return false;
    if (sp->type != CURVE_NURBS) return true;
    int order = sp->order;
    if (order < 2 || sp->count < order) return false;
    if (sp->bezier) {
        if (!sp->endpoint && sp->count <= order) return false;
        return !sp->cyclic || sp->count % (order - 1) == 0;
    }
    return true;
}

static int knots_count(const CurveSpline* sp) { return sp->count + sp->order + (sp->cyclic ? sp->order - 1 : 0); }

int spline_knots(const CurveSpline* sp, float* knots, int cap) {
    int order = sp->order, n = knots_count(sp);
    if (!knots || cap < n) return n;
    bool cyclic = sp->cyclic, bezier = sp->bezier, end_point = sp->endpoint;
    int repeat_inner = bezier ? order - 1 : 1;
    int head = end_point ? (order - (cyclic ? 1 : 0)) : (bezier ? (2 < repeat_inner ? 2 : repeat_inner) : 1);
    int tail = cyclic ? 2 * order - 1 : (end_point ? order : 0);
    int r = head;
    float current = 0.0f;
    int offset = end_point && cyclic ? 1 : 0;
    if (offset) {
        knots[0] = current;
        current += 1.0f;
    }
    for (int i = offset; i < n - tail; i++) {
        knots[i] = current;
        if (--r == 0) {
            current += 1.0f;
            r = repeat_inner;
        }
    }
    int tail_index = n - tail;
    for (int i = 0; i < tail; i++) knots[tail_index + i] = current + (knots[i] - knots[0]);
    return n;
}

// One evaluated sample: position, tilt, radius (BevPoint's inputs).
typedef struct Sample {
    float co[3];
    float tilt, radius, weight;
} Sample;

// Blender's calculate_basis_for_point: the order weights at parameter t and the first control point they apply to.
static void nurbs_basis(float t, int points_num, int degree, const float* knots, int knots_n, float* w, int* r_start) {
    int order = degree + 1, start = 0, end = 0;
    for (int i = 0; i < points_num + degree; i++) {
        bool equal = knots[i] == knots[i + 1];
        if (equal || t < knots[i] || t > knots[i + 1]) continue;
        start = i - degree > 0 ? i - degree : 0;
        end = i;
        break;
    }
    float buf[2 * TL_CURVE_MAX_ORDER + 2] = { 0 };
    buf[end - start] = 1.0f;
    for (int i_order = 2; i_order <= degree + 1; i_order++) {
        if (end + i_order >= knots_n) end = points_num + degree - i_order;
        for (int i = 0; i <= end - start; i++) {
            int k = start + i;
            float nb = 0.0f;
            if (buf[i] != 0.0f) nb += ((t - knots[k]) * buf[i]) / (knots[k + i_order - 1] - knots[k]);
            if (buf[i + 1] != 0.0f) nb += ((knots[k + i_order] - t) * buf[i + 1]) / (knots[k + i_order] - knots[k + 1]);
            buf[i] = nb;
        }
    }
    for (int i = end - start + 1; i < order; i++) buf[i] = 0.0f;
    memcpy(w, buf, sizeof(float) * (size_t)order);
    *r_start = start;
}

// NURBS samples (cap, or NULL to count); returns the count.
static int nurbs_samples(const CurveSpline* sp, int resolu, Sample* out, int cap) {
    int n = sp->count;
    if (!spline_valid(sp)) { // Blender 5: an invalid NURBS evaluates to its control points
        if (out)
            for (int i = 0; i < n && i < cap; i++) {
                const CurvePoint* p = &sp->pts[i];
                out[i] = (Sample){ { p->co.x, p->co.y, p->co.z }, p->tilt, p->radius, 1.0f };
            }
        return n;
    }
    int order = sp->order, degree = order - 1, nk = knots_count(sp);
    float knots[1024 + 2 * TL_CURVE_MAX_ORDER];
    float* kn = nk <= (int)(sizeof knots / sizeof knots[0]) ? knots : malloc(sizeof(float) * (size_t)nk);
    if (!kn) return 0;
    spline_knots(sp, kn, nk);
    int last = sp->cyclic ? n + degree : n;
    int spans = 0;
    for (int i = degree; i < last; i++)
        if (kn[i + 1] > kn[i]) spans++;
    int res = resolu > 0 ? resolu : 1;
    int count = res * spans + (sp->cyclic ? 0 : 1);
    if (out) {
        int segs = sp->cyclic ? count : count - 1;
        float start = kn[degree], end = kn[last], step = segs > 0 ? (end - start) / (float)segs : 0.0f;
        bool rational = false;
        for (int i = 0; i < n; i++)
            if (sp->pts[i].w != 1.0f) rational = true;
        for (int s = 0; s < count && s < cap; s++) {
            float t = start + step * (float)s;
            if (t < kn[0]) t = kn[0];
            if (t > kn[n + degree]) t = kn[n + degree];
            float w[TL_CURVE_MAX_ORDER];
            int first = 0;
            nurbs_basis(t, last, degree, kn, nk, w, &first);
            Sample o = { { 0, 0, 0 }, 0, 0, 1.0f };
            float sum = 0.0f;
            if (rational) {
                for (int j = 0; j < order; j++) {
                    w[j] *= sp->pts[(first + j) % n].w;
                    sum += w[j];
                }
                if (sum != 0.0f)
                    for (int j = 0; j < order; j++) w[j] /= sum;
            }
            for (int j = 0; j < order; j++) {
                const CurvePoint* p = &sp->pts[(first + j) % n];
                o.co[0] += w[j] * p->co.x;
                o.co[1] += w[j] * p->co.y;
                o.co[2] += w[j] * p->co.z;
                o.tilt += w[j] * p->tilt;
                o.radius += w[j] * p->radius;
            }
            out[s] = o;
        }
    }
    if (kn != knots) free(kn);
    return count;
}

// Blender's basisNurb (the legacy evaluation the bevel list still uses).
static void basis_nurb(float t, int order, int pnts, const float* knots, float* basis, int* start, int* end) {
    int i, i1 = 0, i2 = 0, j, orderpluspnts = order + pnts, opp2 = orderpluspnts - 1;
    if (t < knots[0]) t = knots[0];
    else if (t > knots[opp2]) t = knots[opp2];
    int o2 = order + 1;
    for (i = 0; i < opp2; i++) {
        if (knots[i] != knots[i + 1] && t >= knots[i] && t <= knots[i + 1]) {
            basis[i] = 1.0f;
            i1 = i - o2;
            if (i1 < 0) i1 = 0;
            i2 = i;
            i++;
            while (i < opp2) basis[i++] = 0.0f;
            break;
        }
        basis[i] = 0.0f;
    }
    basis[i] = 0.0f;
    for (j = 2; j <= order; j++) {
        if (i2 + j >= orderpluspnts) i2 = opp2 - j;
        for (i = i1; i <= i2; i++) {
            float d = basis[i] != 0.0f ? ((t - knots[i]) * basis[i]) / (knots[i + j - 1] - knots[i]) : 0.0f;
            float e = basis[i + 1] != 0.0f ? ((knots[i + j] - t) * basis[i + 1]) / (knots[i + j] - knots[i + 1]) : 0.0f;
            basis[i] = d + e;
        }
    }
    *start = 1000;
    *end = 0;
    for (i = i1; i <= i2; i++)
        if (basis[i] > 0.0f) {
            *end = i;
            if (*start == 1000) *start = i;
        }
}

// Blender's BKE_nurb_makeCurve: resolu * segments samples at a uniform parameter step (the bevel list's NURBS).
static int nurbs_samples_legacy(const CurveSpline* sp, int resolu, Sample* out, int cap) {
    int n = sp->count, order = sp->order;
    if (!spline_valid(sp)) return 0;
    int segs = sp->cyclic ? n : n - 1, total = resolu * segs;
    if (!out || total <= 0) return total > 0 ? total : 0;
    int nk = knots_count(sp);
    float* kn = malloc(sizeof(float) * (size_t)(nk + 1));
    float* basis = malloc(sizeof(float) * (size_t)(nk + 1));
    float* sum = malloc(sizeof(float) * (size_t)(n + order));
    if (!kn || !basis || !sum) {
        free(kn), free(basis), free(sum);
        return 0;
    }
    spline_knots(sp, kn, nk);
    float ustart = kn[order - 1], uend = sp->cyclic ? kn[n + order - 1] : kn[n];
    float ustep = (uend - ustart) / (float)(total - (sp->cyclic ? 0 : 1));
    int cycl = sp->cyclic ? order - 1 : 0;
    float u = ustart;
    const float eps = 1e-6f;
    for (int s = 0; s < total && s < cap; s++, u += ustep) {
        int istart, iend;
        basis_nurb(u, order, n + cycl, kn, basis, &istart, &iend);
        float sumdiv = 0.0f;
        for (int i = istart, k = 0; i <= iend; i++, k++) {
            const CurvePoint* bp = &sp->pts[i >= n ? i - n : i];
            sum[k] = basis[i] * bp->w;
            sumdiv += sum[k];
        }
        if (sumdiv != 0.0f && (sumdiv < 1.0f - eps || sumdiv > 1.0f + eps))
            for (int i = istart, k = 0; i <= iend; i++, k++) sum[k] /= sumdiv;
        Sample o = { { 0, 0, 0 }, 0, 0, 1.0f };
        for (int i = istart, k = 0; i <= iend; i++, k++) {
            const CurvePoint* bp = &sp->pts[i >= n ? i - n : i];
            if (sum[k] != 0.0f) {
                o.co[0] += bp->co.x * sum[k];
                o.co[1] += bp->co.y * sum[k];
                o.co[2] += bp->co.z * sum[k];
                o.tilt += sum[k] * bp->tilt;
                o.radius += sum[k] * bp->radius;
            }
        }
        out[s] = o;
    }
    free(kn), free(basis), free(sum);
    return total;
}

// ---------------------------------------------------------------------------------------------------------------
// Bezier sampling (Blender's BKE_curve_forward_diff_bezier and tilt_bezpart)
// ---------------------------------------------------------------------------------------------------------------

static void forward_diff_bezier(float q0, float q1, float q2, float q3, float* p, int it, int stride_floats) {
    float f = (float)it;
    float rt0 = q0, rt1 = 3.0f * (q1 - q0) / f;
    f *= f;
    float rt2 = 3.0f * (q0 - 2.0f * q1 + q2) / f;
    f *= (float)it;
    float rt3 = (q3 - q0 + 3.0f * (q1 - q2)) / f;
    q0 = rt0;
    q1 = rt1 + rt2 + rt3;
    q2 = 2 * rt2 + 6 * rt3;
    q3 = 6 * rt3;
    for (int a = 0; a <= it; a++) {
        *p = q0;
        p += stride_floats;
        q0 += q1;
        q1 += q2;
        q2 += q3;
    }
}

static void key_curve_position_weights(float t, float data[4], int type) {
    float t2 = t * t, t3 = t2 * t;
    if (type == CURVE_INTERP_CARDINAL) {
        const float fc = 0.71f;
        data[0] = -fc * t3 + 2.0f * fc * t2 - fc * t;
        data[1] = (2.0f - fc) * t3 + (fc - 3.0f) * t2 + 1.0f;
        data[2] = (fc - 2.0f) * t3 + (3.0f - 2.0f * fc) * t2 + fc * t;
        data[3] = fc * t3 - fc * t2;
    } else if (type == CURVE_INTERP_BSPLINE) {
        data[0] = -0.16666666f * t3 + 0.5f * t2 - 0.5f * t + 0.16666666f;
        data[1] = 0.5f * t3 - t2 + 0.66666666f;
        data[2] = -0.5f * t3 + 0.5f * t2 + 0.5f * t + 0.16666666f;
        data[3] = 0.16666666f * t3;
    } else {
        data[0] = 0.0f;
        data[1] = -t + 1.0f;
        data[2] = t;
        data[3] = 0.0f;
    }
}

// Tilt and radius over a segment (resolu samples from prev, the next segment's first sample excluded).
static void tilt_bezpart(const CurveSpline* sp, int iprev, int ibezt, Sample* out, int resolu) {
    const CurvePoint* pts = sp->pts;
    const CurvePoint *prev = &pts[iprev], *bezt = &pts[ibezt];
    int last = sp->count - 1;
    const CurvePoint* pprev = iprev == 0 ? (sp->cyclic ? &pts[last] : prev) : &pts[iprev - 1];
    const CurvePoint* next = ibezt == last ? (sp->cyclic ? &pts[0] : bezt) : &pts[ibezt + 1];
    float fac = 0.0f, dfac = 1.0f / (float)resolu, t[4];
    for (int a = 0; a < resolu; a++, fac += dfac) {
        if (sp->tilt_interp == CURVE_INTERP_EASE) {
            out[a].tilt = prev->tilt + (bezt->tilt - prev->tilt) * (3.0f * fac * fac - 2.0f * fac * fac * fac);
        } else {
            key_curve_position_weights(fac, t, sp->tilt_interp);
            out[a].tilt = t[0] * pprev->tilt + t[1] * prev->tilt + t[2] * bezt->tilt + t[3] * next->tilt;
        }
        if (sp->radius_interp == CURVE_INTERP_EASE) {
            out[a].radius = prev->radius + (bezt->radius - prev->radius) * (3.0f * fac * fac - 2.0f * fac * fac * fac);
        } else {
            key_curve_position_weights(fac, t, sp->radius_interp);
            out[a].radius = t[0] * pprev->radius + t[1] * prev->radius + t[2] * bezt->radius + t[3] * next->radius;
        }
    }
}

static void bezier_segment(const CurvePoint* a, const CurvePoint* b, Sample* out, int resolu) {
    const float q[4][3] = { { a->co.x, a->co.y, a->co.z }, { a->h2.x, a->h2.y, a->h2.z }, { b->h1.x, b->h1.y, b->h1.z },
                            { b->co.x, b->co.y, b->co.z } };
    for (int j = 0; j < 3; j++)
        forward_diff_bezier(q[0][j], q[1][j], q[2][j], q[3][j], &out[0].co[j], resolu, (int)(sizeof(Sample) / sizeof(float)));
}

static bool vector_segment(const CurvePoint* a, const CurvePoint* b) {
    return a->ht2 == CV_HANDLE_VECTOR && b->ht1 == CV_HANDLE_VECTOR;
}

// The wire samples of a spline, as curve_to_displist: Bezier without dropping doubles (a vector segment is its first
// point), NURBS, Poly. *cyclic: the samples close (DL_POLY). Returns the count (out may be NULL).
static int wire_samples(const CurveSpline* sp, int resolu, Sample* out, int cap, bool* cyclic) {
    int n = sp->count;
    *cyclic = false;
    if (sp->type == CURVE_BEZIER) {
        int samples = 0;
        for (int i = 1; i < n; i++) samples += vector_segment(&sp->pts[i - 1], &sp->pts[i]) ? 1 : resolu;
        if (sp->cyclic) samples += vector_segment(&sp->pts[n - 1], &sp->pts[0]) ? 1 : resolu;
        else samples++;
        *cyclic = sp->cyclic && samples != 2;
        if (!out) return samples;
        if (cap < samples + 1) return 0; // forward differencing writes one past the segment
        int k = 0;
        for (int i = 1; i <= n; i++) {
            if (i == n && !sp->cyclic) break;
            const CurvePoint *a = &sp->pts[i - 1], *b = &sp->pts[i % n];
            if (vector_segment(a, b)) {
                out[k++] = (Sample){ { a->co.x, a->co.y, a->co.z }, a->tilt, a->radius, 1.0f };
            } else {
                bezier_segment(a, b, &out[k], resolu);
                k += resolu;
            }
        }
        if (!sp->cyclic) {
            const CurvePoint* l = &sp->pts[n - 1];
            out[k++] = (Sample){ { l->co.x, l->co.y, l->co.z }, l->tilt, l->radius, 1.0f };
        }
        return samples;
    }
    if (sp->type == CURVE_NURBS) {
        *cyclic = sp->cyclic;
        return nurbs_samples(sp, resolu, out, cap);
    }
    *cyclic = sp->cyclic && n != 2;
    if (out)
        for (int i = 0; i < n && i < cap; i++) {
            const CurvePoint* p = &sp->pts[i];
            out[i] = (Sample){ { p->co.x, p->co.y, p->co.z }, p->tilt, p->radius, 1.0f };
        }
    return n;
}

static int spline_resolu(const Curve* cu, const CurveSpline* sp, bool render) {
    int r = render && cu && cu->resolu_ren > 0 ? cu->resolu_ren : sp->resolu;
    return r < 1 ? 1 : (r > TL_CURVE_MAX_RESOLU ? TL_CURVE_MAX_RESOLU : r);
}

int spline_eval_points(const CurveSpline* sp, int resolu, vec3* pts, int cap, bool* cyclic) {
    bool cyc = false;
    if (cyclic) *cyclic = false;
    if (!spline_valid(sp) && sp->type != CURVE_NURBS) return 0;
    int r = resolu < 1 ? 1 : resolu;
    int n = wire_samples(sp, r, NULL, 0, &cyc);
    if (cyclic) *cyclic = cyc;
    if (!pts) return n;
    Sample* s = malloc(sizeof *s * (size_t)(n + 1));
    if (!s) return 0;
    wire_samples(sp, r, s, n + 1, &cyc);
    int k = n < cap ? n : cap;
    for (int i = 0; i < k; i++) pts[i] = v3(s[i].co[0], s[i].co[1], s[i].co[2]);
    free(s);
    return k;
}

// ---------------------------------------------------------------------------------------------------------------
// The bevel list (Blender's BKE_curve_bevelList_make): points with their orientation
// ---------------------------------------------------------------------------------------------------------------

typedef struct BevPoint {
    float vec[3];
    float tilt, radius, weight;
    float sina, cosa;
    float dir[3], tan[3], quat[4];
    bool dupe_tag;
} BevPoint;

typedef struct BevList {
    BevPoint* p;
    int nr, dupe_nr;
    int poly;            // -1: open; >= 0: cyclic (its number after the hole sort)
    int hole;
    int spline;          // its spline
} BevList;

static void bevlist_firstlast_dir_from_points(const CurveSpline* sp, BevList* bl) {
    if (sp->count <= 1) return;
    const CurvePoint *f = &sp->pts[0], *l = &sp->pts[sp->count - 1];
    BevPoint *fb = &bl->p[0], *lb = &bl->p[bl->nr - 1];
    float a[3] = { sp->pts[1].co.x - f->co.x, sp->pts[1].co.y - f->co.y, sp->pts[1].co.z - f->co.z };
    copy3(fb->dir, a);
    normalize3(fb->dir);
    const CurvePoint* l2 = &sp->pts[sp->count - 2];
    float b[3] = { l->co.x - l2->co.x, l->co.y - l2->co.y, l->co.z - l2->co.z };
    copy3(lb->dir, b);
    normalize3(lb->dir);
}

static void forward_diff_bezier_cotangent(const float p0[3], const float p1[3], const float p2[3], const float p3[3],
                                          BevPoint* out, int it) {
    for (int a = 0; a <= it; a++) {
        float t = (float)a / (float)it;
        for (int i = 0; i < 3; i++)
            out[a].tan[i] = (-6.0f * t + 6.0f) * p0[i] + (18.0f * t - 12.0f) * p1[i] + (-18.0f * t + 6.0f) * p2[i] +
                            (6.0f * t) * p3[i];
        normalize3(out[a].tan);
    }
}

static void bevel_list_calc_bisect(BevList* bl) {
    BevPoint *bevp2, *bevp1, *bevp0;
    int nr;
    bool is_cyclic = bl->poly != -1;
    if (is_cyclic) {
        bevp2 = bl->p;
        bevp1 = bevp2 + (bl->nr - 1);
        bevp0 = bevp1 - 1;
        nr = bl->nr;
    } else {
        bevp0 = bl->p;
        bevp1 = bevp0 + 1;
        bevp2 = bevp1 + 1;
        nr = bl->nr - 2;
    }
    while (nr-- > 0) {
        bisect3(bevp1->dir, bevp0->vec, bevp1->vec, bevp2->vec);
        bevp0 = bevp1;
        bevp1 = bevp2;
        bevp2++;
    }
    if (!is_cyclic) {
        bevp0 = &bl->p[0];
        bevp1 = &bl->p[1];
        if (is_zero3(bevp0->dir)) {
            sub3(bevp0->dir, bevp1->vec, bevp0->vec);
            if (normalize3(bevp0->dir) == 0.0f) copy3(bevp0->dir, bevp1->dir);
        }
        bevp0 = &bl->p[bl->nr - 2];
        bevp1 = &bl->p[bl->nr - 1];
        if (is_zero3(bevp1->dir)) {
            sub3(bevp1->dir, bevp1->vec, bevp0->vec);
            if (normalize3(bevp1->dir) == 0.0f) copy3(bevp1->dir, bevp0->dir);
        }
    }
}

static void minimum_twist_between_two_points(BevPoint* cur, const BevPoint* prev) {
    float angle = angle_normalized3(prev->dir, cur->dir);
    if (angle > 0.0f) {
        float cross[3], q[4];
        cross3(cross, prev->dir, cur->dir);
        axis_angle_to_quat(q, cross, angle);
        mul_qt_qtqt(cur->quat, q, prev->quat);
    } else {
        memcpy(cur->quat, prev->quat, sizeof cur->quat);
    }
}

static void make_bevel_list_3d_minimum_twist(BevList* bl) {
    const int nr_init = bl->nr - (bl->poly != -1 ? 1 : 2);
    BevPoint *bevp2, *bevp1, *bevp0;
    bevel_list_calc_bisect(bl);
    bevp2 = bl->p;
    bevp1 = bevp2 + (bl->nr - 1);
    bevp0 = bevp1 - 1;
    int nr = bl->nr;
    while (nr--) {
        if (nr >= nr_init) vec_to_quat(bevp1->quat, bevp1->dir, 5, 1); // cyclic: only the last point starts it
        else minimum_twist_between_two_points(bevp1, bevp0);
        bevp0 = bevp1;
        bevp1 = bevp2;
        bevp2++;
    }
    if (bl->poly != -1) {
        // The start and end don't match: the tilt difference is spread over the whole curve (the split is between
        // the last and the second last point, the order being 1, 2, ..., n-1, 0).
        float vec_1[3] = { 0, 1, 0 }, vec_2[3] = { 0, 1, 0 }, cross_tmp[3], q[4];
        BevPoint* first = bl->p + (bl->nr - 1);
        BevPoint* last = first - 1;
        mul_qt_v3(first->quat, vec_1);
        mul_qt_v3(last->quat, vec_2);
        normalize3(vec_1);
        normalize3(vec_2);
        cross3(cross_tmp, last->dir, first->dir);
        float angle = angle_normalized3(first->dir, last->dir);
        axis_angle_to_quat(q, cross_tmp, angle);
        mul_qt_v3(q, vec_2);
        angle = angle_normalized3(vec_1, vec_2);
        cross3(cross_tmp, vec_1, vec_2);
        normalize3(cross_tmp);
        if (angle_normalized3(first->dir, cross_tmp) < (float)(M_PI / 2.0)) angle = -angle;
        bevp2 = bl->p;
        bevp1 = bevp2 + (bl->nr - 1);
        nr = bl->nr;
        while (nr--) {
            float ang_fac = angle * (1.0f - ((float)nr / (float)bl->nr));
            axis_angle_to_quat(q, bevp1->dir, ang_fac);
            mul_qt_qtqt(bevp1->quat, q, bevp1->quat);
            bevp1 = bevp2;
            bevp2++;
        }
    } else {
        // The first and last only had their own direction: twist them from their neighbors.
        minimum_twist_between_two_points(&bl->p[0], &bl->p[1]);
        minimum_twist_between_two_points(&bl->p[bl->nr - 1], &bl->p[bl->nr - 2]);
    }
}

static void bevel_list_flip_tangents(BevList* bl) {
    BevPoint *bevp2 = bl->p, *bevp1 = bevp2 + (bl->nr - 1), *bevp0 = bevp1 - 1;
    int nr = bl->nr;
    while (nr--) {
        if (angle_normalized3(bevp0->tan, bevp1->tan) > (float)(M_PI / 2.0)) {
            bevp1->tan[0] = -bevp1->tan[0], bevp1->tan[1] = -bevp1->tan[1], bevp1->tan[2] = -bevp1->tan[2];
        }
        bevp0 = bevp1;
        bevp1 = bevp2;
        bevp2++;
    }
}

static void make_bevel_list_3d_tangent(BevList* bl) {
    bevel_list_calc_bisect(bl);
    bevel_list_flip_tangents(bl);
    BevPoint *bevp2 = bl->p, *bevp1 = bevp2 + (bl->nr - 1);
    int nr = bl->nr;
    while (nr--) {
        float cross[3];
        cross3(cross, bevp1->tan, bevp1->dir);
        cross3(bevp1->tan, cross, bevp1->dir);
        normalize3(bevp1->tan);
        bevp1 = bevp2;
        bevp2++;
    }
    bevp2 = bl->p;
    bevp1 = bevp2 + (bl->nr - 1);
    nr = bl->nr;
    while (nr--) {
        float cross[3];
        const float zero[3] = { 0, 0, 0 };
        cross3(cross, bevp1->tan, bevp1->dir);
        normalize3(cross);
        tri_to_quat(bevp1->quat, zero, cross, bevp1->tan);
        bevp1 = bevp2;
        bevp2++;
    }
}

static void make_bevel_list_3d_zup(BevList* bl) {
    bevel_list_calc_bisect(bl);
    for (int i = 0; i < bl->nr; i++) vec_to_quat(bl->p[i].quat, bl->p[i].dir, 5, 1);
}

static void bevel_list_smooth(BevList* bl, int smooth_iter) {
    float q[4], bevp0_quat[4];
    for (int a = 0; a < smooth_iter; a++) {
        BevPoint *bevp2 = bl->p, *bevp1 = bevp2 + (bl->nr - 1), *bevp0 = bevp1 - 1;
        int nr = bl->nr;
        if (bl->poly == -1) { // skip the first point
            bevp1 = bevp2;
            bevp2++;
            nr--;
            bevp0 = bevp1;
            bevp1 = bevp2;
            bevp2++;
            nr--;
        }
        memcpy(bevp0_quat, bevp0->quat, sizeof bevp0_quat);
        while (nr-- > 0) {
            float zaxis[3] = { 0, 0, 1 }, cross[3], q2[4];
            interp_qt_qtqt(q, bevp0_quat, bevp2->quat, 0.5f);
            normalize_qt(q);
            mul_qt_v3(q, zaxis);
            cross3(cross, zaxis, bevp1->dir);
            axis_angle_to_quat(q2, cross, angle_normalized3(zaxis, bevp1->dir));
            normalize_qt(q2);
            memcpy(bevp0_quat, bevp1->quat, sizeof bevp0_quat);
            mul_qt_qtqt(q, q2, q);
            interp_qt_qtqt(bevp1->quat, bevp1->quat, q, 0.5f);
            normalize_qt(bevp1->quat);
            bevp1 = bevp2;
            bevp2++;
        }
    }
}

static void bevel_list_apply_tilt(BevList* bl) {
    for (int i = 0; i < bl->nr; i++) {
        BevPoint* b = &bl->p[i];
        float q[4];
        axis_angle_to_quat(q, b->dir, b->tilt);
        mul_qt_qtqt(b->quat, q, b->quat);
        normalize_qt(b->quat);
    }
}

static void make_bevel_list_segment_3d(BevList* bl) {
    BevPoint *bevp2 = bl->p, *bevp1 = bevp2 + 1;
    float q[4];
    sub3(bevp1->dir, bevp1->vec, bevp2->vec);
    normalize3(bevp1->dir);
    vec_to_quat(bevp1->quat, bevp1->dir, 5, 1);
    axis_angle_to_quat(q, bevp1->dir, bevp1->tilt);
    mul_qt_qtqt(bevp1->quat, q, bevp1->quat);
    normalize_qt(bevp1->quat);
    copy3(bevp2->dir, bevp1->dir);
    vec_to_quat(bevp2->quat, bevp2->dir, 5, 1);
    axis_angle_to_quat(q, bevp2->dir, bevp2->tilt);
    mul_qt_qtqt(bevp2->quat, q, bevp2->quat);
    normalize_qt(bevp2->quat);
}

static void calc_bevel_sin_cos(float x1, float y1, float x2, float y2, float* r_sina, float* r_cosa) {
    float t01 = sqrtf(x1 * x1 + y1 * y1), t02 = sqrtf(x2 * x2 + y2 * y2);
    if (t01 == 0.0f) t01 = 1.0f;
    if (t02 == 0.0f) t02 = 1.0f;
    x1 /= t01, y1 /= t01, x2 /= t02, y2 /= t02;
    t02 = x1 * x2 + y1 * y2;
    if (fabsf(t02) >= 1.0f) t02 = (float)M_PI_2;
    else t02 = saacos(t02) / 2.0f;
    t02 = sinf(t02);
    if (t02 == 0.0f) t02 = 1.0f;
    float x3 = x1 - x2, y3 = y1 - y2;
    if (x3 == 0 && y3 == 0) {
        x3 = y1;
        y3 = -x1;
    } else {
        t01 = sqrtf(x3 * x3 + y3 * y3);
        x3 /= t01;
        y3 /= t01;
    }
    *r_sina = -y3 / t02;
    *r_cosa = x3 / t02;
}

static void make_bevel_list_segment_2d(BevList* bl) {
    BevPoint *bevp2 = bl->p, *bevp1 = bevp2 + 1;
    float x1 = bevp1->vec[0] - bevp2->vec[0], y1 = bevp1->vec[1] - bevp2->vec[1];
    calc_bevel_sin_cos(x1, y1, -x1, -y1, &bevp1->sina, &bevp1->cosa);
    bevp2->sina = bevp1->sina;
    bevp2->cosa = bevp1->cosa;
    make_bevel_list_segment_3d(bl);
}

static void make_bevel_list_2d(BevList* bl) {
    BevPoint *bevp0, *bevp1, *bevp2;
    int nr;
    if (bl->poly != -1) {
        bevp2 = bl->p;
        bevp1 = bevp2 + (bl->nr - 1);
        bevp0 = bevp1 - 1;
        nr = bl->nr;
    } else {
        bevp0 = bl->p;
        bevp1 = bevp0 + 1;
        bevp2 = bevp1 + 1;
        nr = bl->nr - 2;
    }
    while (nr-- > 0) {
        float x1 = bevp1->vec[0] - bevp0->vec[0], x2 = bevp1->vec[0] - bevp2->vec[0];
        float y1 = bevp1->vec[1] - bevp0->vec[1], y2 = bevp1->vec[1] - bevp2->vec[1];
        calc_bevel_sin_cos(x1, y1, x2, y2, &bevp1->sina, &bevp1->cosa);
        bisect3(bevp1->dir, bevp0->vec, bevp1->vec, bevp2->vec);
        vec_to_quat(bevp1->quat, bevp1->dir, 5, 1);
        bevp0 = bevp1;
        bevp1 = bevp2;
        bevp2++;
    }
    if (bl->poly == -1) {
        BevPoint* b = bl->p;
        float angle = atan2f(b->dir[0], b->dir[1]) - (float)M_PI_2;
        b->sina = sinf(angle);
        b->cosa = cosf(angle);
        vec_to_quat(b->quat, b->dir, 5, 1);
        b = bl->p + (bl->nr - 1);
        angle = atan2f(b->dir[0], b->dir[1]) - (float)M_PI_2;
        b->sina = sinf(angle);
        b->cosa = cosf(angle);
        vec_to_quat(b->quat, b->dir, 5, 1);
    }
}

// Is the first point of bl2 inside bl1 (Blender's bevelinside): crossings of a ray to +X, counted left and right.
static bool bevel_inside(const BevList* bl1, const BevList* bl2) {
    const float* h1 = bl2->p[0].vec;
    float hx = h1[0], hy = h1[1], h2x = hx + 1000.0f, h2y = hy;
    int links = 0, rechts = 0;
    const BevPoint *bevp = bl1->p, *prevbevp = bevp + (bl1->nr - 1);
    for (int nr = bl1->nr; nr--; prevbevp = bevp, bevp++) {
        float min = prevbevp->vec[1], max = bevp->vec[1];
        if (max < min) {
            min = max;
            max = prevbevp->vec[1];
        }
        if (min == max || !(min <= hy && max >= hy)) continue;
        const float *v1 = prevbevp->vec, *v2 = bevp->vec;
        float deler = (v1[0] - v2[0]) * (hy - h2y) - (hx - h2x) * (v1[1] - v2[1]);
        if (deler == 0.0f) continue; // collinear
        float lab = (v1[1] - hy) * (hx - h2x) - (v1[0] - hx) * (hy - h2y);
        lab = -(lab / deler);
        float vx = lab * (v2[0] - v1[0]) + v1[0];
        if (lab != 0.0f) {
            if (vx < hx) links++;
            else rechts++;
        }
    }
    return (links & 1) && (rechts & 1);
}

typedef struct BevelSort {
    BevList* bl;
    float left;
    int dir;
} BevelSort;

static int bevel_sort_cmp(const void* a, const void* b) {
    const BevelSort *x = a, *y = b;
    return x->left > y->left ? 1 : (x->left < y->left ? -1 : 0);
}

typedef struct BevLists {
    BevList* l;
    int n;
} BevLists;

static void bevlists_free(BevLists* bls) {
    for (int i = 0; i < bls->n; i++) free(bls->l[i].p);
    free(bls->l);
    bls->l = NULL;
    bls->n = 0;
}

// STEP 1 of Blender's BKE_curve_bevelList_make for one spline: its evaluated points (nr 0 when it can't evaluate).
static bool bevlist_spline(const Curve* cu, int si, bool render, BevList* bl) {
    const CurveSpline* sp = &cu->splines[si];
    memset(bl, 0, sizeof *bl);
    bl->spline = si;
    bl->poly = -1;
    if (!spline_valid(sp)) return true;
    int resolu = spline_resolu(cu, sp, render);
    bool do_tilt = cu->is_3d;
    if (sp->type == CURVE_POLY) {
        int len = sp->count;
        bl->p = calloc((size_t)len, sizeof *bl->p);
        if (!bl->p) return false;
        bl->poly = sp->cyclic ? 0 : -1;
        bl->nr = len;
        for (int i = 0; i < len; i++) {
            const CurvePoint* p = &sp->pts[i];
            BevPoint* b = &bl->p[i];
            b->vec[0] = p->co.x, b->vec[1] = p->co.y, b->vec[2] = p->co.z;
            b->tilt = p->tilt;
            b->radius = p->radius;
        }
        if (!sp->cyclic) bevlist_firstlast_dir_from_points(sp, bl);
    } else if (sp->type == CURVE_BEZIER) {
        int segcount = sp->cyclic ? sp->count : sp->count - 1;
        int len = segcount * resolu + 1;
        bl->p = calloc((size_t)len + 1, sizeof *bl->p);
        Sample* sm = malloc(sizeof *sm * (size_t)(resolu + 1));
        if (!bl->p || !sm) {
            free(sm);
            return false;
        }
        bl->poly = sp->cyclic ? 0 : -1;
        int a = sp->count - 1, ip = 0, ib = 1;
        if (sp->cyclic) {
            a++;
            ip = sp->count - 1;
            ib = 0;
        }
        BevPoint* bevp = bl->p;
        {
            const CurvePoint* pb = &sp->pts[ip];
            float d[3] = { pb->h2.x - pb->co.x, pb->h2.y - pb->co.y, pb->h2.z - pb->co.z };
            copy3(bevp->dir, d);
            normalize3(bevp->dir);
        }
        while (a--) {
            const CurvePoint *prevbezt = &sp->pts[ip], *bezt = &sp->pts[ib];
            if (vector_segment(prevbezt, bezt)) {
                bevp->vec[0] = prevbezt->co.x, bevp->vec[1] = prevbezt->co.y, bevp->vec[2] = prevbezt->co.z;
                bevp->tilt = do_tilt ? prevbezt->tilt : 0.0f;
                bevp->radius = prevbezt->radius;
                bevp->dupe_tag = false;
                bevp++;
                bl->nr++;
                bl->dupe_nr = 1;
            } else {
                bezier_segment(prevbezt, bezt, sm, resolu);
                tilt_bezpart(sp, ip, ib, sm, resolu);
                for (int k = 0; k <= resolu; k++) {
                    copy3(bevp[k].vec, sm[k].co);
                    if (k < resolu) {
                        bevp[k].tilt = do_tilt ? sm[k].tilt : 0.0f;
                        bevp[k].radius = sm[k].radius;
                    }
                }
                if (cu->twist_mode == CURVE_TWIST_TANGENT) {
                    const float p0[3] = { prevbezt->co.x, prevbezt->co.y, prevbezt->co.z };
                    const float p1[3] = { prevbezt->h2.x, prevbezt->h2.y, prevbezt->h2.z };
                    const float p2[3] = { bezt->h1.x, bezt->h1.y, bezt->h1.z };
                    const float p3[3] = { bezt->co.x, bezt->co.y, bezt->co.z };
                    forward_diff_bezier_cotangent(p0, p1, p2, p3, bevp, resolu);
                }
                bevp += resolu;
                bl->nr += resolu;
            }
            ip = ib;
            ib++;
        }
        if (!sp->cyclic) {
            const CurvePoint* prevbezt = &sp->pts[ip];
            bevp->vec[0] = prevbezt->co.x, bevp->vec[1] = prevbezt->co.y, bevp->vec[2] = prevbezt->co.z;
            bevp->tilt = do_tilt ? prevbezt->tilt : 0.0f;
            bevp->radius = prevbezt->radius;
            float d[3] = { prevbezt->co.x - prevbezt->h1.x, prevbezt->co.y - prevbezt->h1.y, prevbezt->co.z - prevbezt->h1.z };
            copy3(bevp->dir, d);
            normalize3(bevp->dir);
            bl->nr++;
        }
        free(sm);
    } else { // NURBS
        int len = nurbs_samples_legacy(sp, resolu, NULL, 0);
        bl->p = calloc((size_t)len + 1, sizeof *bl->p);
        Sample* sm = malloc(sizeof *sm * (size_t)(len + 1));
        if (!bl->p || !sm) {
            free(sm);
            return false;
        }
        nurbs_samples_legacy(sp, resolu, sm, len);
        bl->nr = len;
        bl->poly = sp->cyclic ? 0 : -1;
        for (int i = 0; i < len; i++) {
            copy3(bl->p[i].vec, sm[i].co);
            bl->p[i].tilt = do_tilt ? sm[i].tilt : 0.0f;
            bl->p[i].radius = sm[i].radius;
        }
        free(sm);
        if (!sp->cyclic) bevlist_firstlast_dir_from_points(sp, bl);
    }
    return true;
}

// The resolution Blender's bevel list ends with: the last evaluable spline's (it sets the double point threshold and
// the twist smoothing iterations of every spline).
static int bevlist_last_resolu(const Curve* cu, bool render) {
    int resolu = 1;
    for (int si = 0; si < cu->spline_count; si++)
        if (spline_valid(&cu->splines[si])) resolu = spline_resolu(cu, &cu->splines[si], render);
    return resolu;
}

// STEP 2: double points.
static void bevlist_dupes(BevList* bl, int last_resolu) {
    if (bl->nr == 0) return;
    const float threshold_resolu = 0.00001f / (float)last_resolu;
    bool is_cyclic = bl->poly != -1;
    BevPoint *bevp0, *bevp1;
    if (is_cyclic) {
        bevp1 = bl->p;
        bevp0 = bevp1 + (bl->nr - 1);
    } else {
        bevp0 = bl->p;
        bevp1 = bevp0 + 1;
    }
    int nr = bl->nr - 1;
    while (nr-- > 0) {
        if (compare3(bevp0->vec, bevp1->vec, threshold_resolu)) {
            bevp0->dupe_tag = true;
            bl->dupe_nr++;
        }
        bevp0 = bevp1;
        bevp1++;
    }
    if (bl->dupe_nr == 0) return;
    int w = 0;
    for (int k = 0; k < bl->nr; k++)
        if (!bl->p[k].dupe_tag) bl->p[w++] = bl->p[k];
    bl->nr = w;
    bl->dupe_nr = 0;
}

// STEP 3: polys count and auto hole (2D curves: outlines turn one way, holes the other). Every spline together.
static bool bevlists_holes(const Curve* cu, BevList* l, int n) {
    int poly = 0;
    for (int i = 0; i < n; i++) {
        BevList* bl = &l[i];
        if (bl->nr && bl->poly >= 0) {
            poly++;
            bl->poly = poly;
            bl->hole = 0;
        }
    }
    if (poly == 0) return true;
    BevelSort* sortdata = malloc(sizeof *sortdata * (size_t)poly);
    if (!sortdata) return false;
    BevelSort* sd = sortdata;
    for (int i = 0; i < n; i++) {
        BevList* bl = &l[i];
        if (bl->poly <= 0) continue;
        BevPoint *bevp = bl->p, *bevp1 = bl->p, *bevp0, *bevp2;
        float min = bevp1->vec[0];
        for (int nr = 0; nr < bl->nr; nr++, bevp++)
            if (min > bevp->vec[0]) {
                min = bevp->vec[0];
                bevp1 = bevp;
            }
        sd->bl = bl;
        sd->left = min;
        bevp = bl->p;
        bevp0 = bevp1 == bevp ? bevp + (bl->nr - 1) : bevp1 - 1;
        bevp = bevp + (bl->nr - 1);
        bevp2 = bevp1 == bevp ? bl->p : bevp1 + 1;
        float inp = (bevp1->vec[0] - bevp0->vec[0]) * (bevp0->vec[1] - bevp2->vec[1]) +
                    (bevp0->vec[1] - bevp1->vec[1]) * (bevp0->vec[0] - bevp2->vec[0]);
        sd->dir = inp > 0.0f ? 1 : 0;
        sd++;
    }
    qsort(sortdata, (size_t)poly, sizeof *sortdata, bevel_sort_cmp);
    for (int a = 1; a < poly; a++) {
        BevList* bl = sortdata[a].bl;
        for (int b = a - 1; b >= 0; b--)
            if (bevel_inside(sortdata[b].bl, bl)) {
                bl->hole = 1 - sortdata[b].bl->hole;
                break;
            }
    }
    if (!cu->is_3d)
        for (int a = 0; a < poly; a++)
            if (sortdata[a].bl->hole == sortdata[a].dir) {
                BevList* bl = sortdata[a].bl;
                for (int k = 0; k < bl->nr / 2; k++) {
                    BevPoint t = bl->p[k];
                    bl->p[k] = bl->p[bl->nr - 1 - k];
                    bl->p[bl->nr - 1 - k] = t;
                }
            }
    free(sortdata);
    return true;
}

// STEP 4: 2D sines / cosines or 3D orientation of one spline.
static void bevlist_orient(const Curve* cu, BevList* bl, int last_resolu) {
    if (bl->nr == 0) return;
    if (bl->nr < 2) {
        unit_qt(bl->p[0].quat);
    } else if (!cu->is_3d) {
        if (bl->nr == 2) make_bevel_list_segment_2d(bl);
        else make_bevel_list_2d(bl);
    } else if (bl->nr == 2) {
        make_bevel_list_segment_3d(bl);
    } else {
        if (cu->twist_mode == CURVE_TWIST_TANGENT) make_bevel_list_3d_tangent(bl);
        else if (cu->twist_mode == CURVE_TWIST_MINIMUM) make_bevel_list_3d_minimum_twist(bl);
        else make_bevel_list_3d_zup(bl);
        int smooth_iter = (int)((float)last_resolu * cu->twist_smooth);
        if (smooth_iter) bevel_list_smooth(bl, smooth_iter);
        bevel_list_apply_tilt(bl);
    }
}

// Blender's BKE_curve_bevelList_make: every spline's bevel list.
static bool bevlist_make(const Curve* cu, bool render, BevLists* out) {
    out->n = 0;
    out->l = calloc((size_t)(cu->spline_count ? cu->spline_count : 1), sizeof *out->l);
    if (!out->l) return false;
    int last_resolu = bevlist_last_resolu(cu, render);
    for (int si = 0; si < cu->spline_count; si++) {
        if (!bevlist_spline(cu, si, render, &out->l[out->n++])) return false;
        bevlist_dupes(&out->l[si], last_resolu);
    }
    if (!bevlists_holes(cu, out->l, out->n)) return false;
    for (int i = 0; i < out->n; i++) bevlist_orient(cu, &out->l[i], last_resolu);
    return true;
}

// ---------------------------------------------------------------------------------------------------------------
// Display lists (Blender's DispList)
// ---------------------------------------------------------------------------------------------------------------

enum { DL_POLY = 0, DL_SEGM = 1, DL_SURF = 2, DL_INDEX3 = 4 };
enum { DL_CYCL_U = 1, DL_CYCL_V = 2, DL_FRONT_CURVE = 4, DL_BACK_CURVE = 8 };

typedef struct DispList {
    int type, flag;
    int nr, parts;
    float* verts;        // 3 * nr * parts
    int* tri;            // DL_INDEX3: 3 * parts, already in the mesh's winding
    int col;
    bool smooth;
} DispList;

typedef struct DispLists {
    DispList* d;
    int n, cap;
} DispLists;

static void displists_free(DispLists* l) {
    for (int i = 0; i < l->n; i++) {
        free(l->d[i].verts);
        free(l->d[i].tri);
    }
    free(l->d);
    memset(l, 0, sizeof *l);
}

static DispList* dl_add(DispLists* l, bool head) {
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 8;
        DispList* p = realloc(l->d, sizeof *p * (size_t)cap);
        if (!p) return NULL;
        l->d = p;
        l->cap = cap;
    }
    if (head) memmove(l->d + 1, l->d, sizeof *l->d * (size_t)l->n);
    DispList* d = head ? &l->d[0] : &l->d[l->n];
    l->n++;
    memset(d, 0, sizeof *d);
    return d;
}

// The round bevel profile (Blender's BKE_curve_bevel_make, ROUND): Y across the curve, Z up.
static bool bevel_make_round(const Curve* cu, DispLists* out) {
    float ext1 = cu->extrude, ext2 = cu->bevel_depth;
    bool use_extrude = ext1 != 0.0f, use_bevel = ext2 != 0.0f;
    if (!use_extrude && !use_bevel) return true;
    if (use_extrude && !use_bevel) { // only extrude: a segment from -ext1 to ext1
        DispList* dl = dl_add(out, false);
        if (!dl || !(dl->verts = calloc(6, sizeof(float)))) return false;
        dl->type = DL_SEGM;
        dl->parts = 1;
        dl->flag = DL_FRONT_CURVE | DL_BACK_CURVE;
        dl->nr = 2;
        dl->verts[2] = -ext1;
        dl->verts[5] = ext1;
        return true;
    }
    int res = cu->bevel_res < 0 ? 0 : (cu->bevel_res > TL_CURVE_MAX_BEVEL_RESOLU ? TL_CURVE_MAX_BEVEL_RESOLU : cu->bevel_res);
    int fill = cu->fill & (CURVE_FILL_FRONT | CURVE_FILL_BACK);
    // fill type of the bevel: FULL (no flag), HALF (both), FRONT or BACK
    enum { F_BACK, F_FRONT, F_HALF, F_FULL } ft = !fill ? F_FULL : (fill == 3 ? F_HALF : (fill & CURVE_FILL_FRONT ? F_FRONT : F_BACK));
    DispList* dl = dl_add(out, false);
    if (!dl) return false;
    if (ft == F_FULL && !use_extrude) { // a full circle (the previous code path, still Blender's)
        int nr = 4 + 2 * res;
        if (!(dl->verts = malloc(sizeof(float) * 3 * (size_t)nr))) return false;
        dl->type = DL_POLY;
        dl->parts = 1;
        dl->flag = DL_BACK_CURVE;
        dl->nr = nr;
        float dangle = 2.0f * (float)M_PI / (float)nr, angle = -(float)(nr - 1) * dangle;
        float* fp = dl->verts;
        for (int a = 0; a < nr; a++, fp += 3) {
            fp[0] = 0.0f;
            fp[1] = cosf(angle) * ext2;
            fp[2] = sinf(angle) * ext2 - ext1;
            angle += dangle;
        }
        return true;
    }
    float qx[TL_CURVE_MAX_BEVEL_RESOLU + 1], qy[TL_CURVE_MAX_BEVEL_RESOLU + 1];
    {
        float angle = 0.0f, dangle = (float)M_PI_2 / (float)(res + 1);
        for (int i = 0; i < res + 1; i++) {
            qx[i] = cosf(angle) * ext2;
            qy[i] = sinf(angle) * ext2;
            angle += dangle;
        }
    }
    int nr;
    if (ft == F_FULL) {
        nr = 4 * res + 6;
        dl->flag = DL_FRONT_CURVE | DL_BACK_CURVE;
    } else if (ft == F_HALF) {
        nr = 2 * (res + 1) + (use_extrude ? 2 : 1);
        dl->flag = DL_FRONT_CURVE | DL_BACK_CURVE;
    } else {
        nr = use_extrude ? res + 3 : res + 2;
        dl->flag = ft == F_FRONT ? DL_FRONT_CURVE : DL_BACK_CURVE;
    }
    if (!(dl->verts = malloc(sizeof(float) * 3 * (size_t)nr))) return false;
    dl->type = ft == F_FULL ? DL_POLY : DL_SEGM;
    dl->parts = 1;
    dl->nr = nr;
    float* fp = dl->verts;
    int k = 0;
#define PUT(y, z) (fp[3 * k] = 0.0f, fp[3 * k + 1] = (y), fp[3 * k + 2] = (z), k++)
    if (ft != F_FRONT) { // back: from the bottom pole up to the side
        PUT(0.0f, -ext2 - ext1);
        for (int i = res; i >= 0; i--) PUT(qx[i], -qy[i] - ext1);
        if (ft == F_BACK && use_extrude) PUT(qx[0], ext1);
    }
    if (ft != F_BACK) { // front: from the side up to the top pole
        int first = (ft == F_HALF && !use_extrude) ? 1 : 0;
        if (ft == F_FRONT && use_extrude) PUT(qx[0], -ext1);
        for (int i = first; i <= res; i++) PUT(qx[i], qy[i] + ext1);
        PUT(0.0f, ext2 + ext1);
    }
    if (ft == F_FULL) { // the other side, down to the bottom
        for (int i = res; i >= 0; i--) PUT(-qx[i], qy[i] + ext1);
        for (int i = 0; i <= res; i++) PUT(-qx[i], -qy[i] - ext1);
    }
#undef PUT
    dl->nr = k;
    return true;
}

// The bevel object's profile (Blender's curve_bevel_make_from_object): its wire, X across, Y up, scaled.
static bool bevel_make_object(const Curve* bev, const float scale[2], DispLists* out) {
    if (!bev || bev->extrude != 0.0f || bev->bevel_depth != 0.0f) return true;
    for (int si = 0; si < bev->spline_count; si++) {
        const CurveSpline* sp = &bev->splines[si];
        if (!spline_valid(sp) && sp->type != CURVE_NURBS) continue;
        bool cyclic = false;
        int r = spline_resolu(bev, sp, false);
        int n = wire_samples(sp, r, NULL, 0, &cyclic);
        if (n <= 0) continue;
        Sample* s = malloc(sizeof *s * (size_t)(n + 1));
        DispList* dl = s ? dl_add(out, false) : NULL;
        if (!dl || !(dl->verts = malloc(sizeof(float) * 3 * (size_t)n))) {
            free(s);
            return false;
        }
        wire_samples(sp, r, s, n + 1, &cyclic);
        dl->type = cyclic ? DL_POLY : DL_SEGM;
        dl->flag = cyclic ? 0 : (DL_FRONT_CURVE | DL_BACK_CURVE);
        dl->nr = n;
        dl->parts = 1;
        for (int i = 0; i < n; i++) {
            dl->verts[3 * i + 0] = 0.0f;
            dl->verts[3 * i + 1] = -s[i].co[0] * scale[0];
            dl->verts[3 * i + 2] = s[i].co[1] * scale[1];
        }
        free(s);
    }
    return true;
}

// Blender's displist_calc_taper: Y of the taper curve's first spline at fraction fac of its X extent.
static float calc_taper(const float* tp, int tn, float fac) {
    if (!tp || tn <= 0) return 0.0f;
    float minx = tp[0], dx = tp[3 * (tn - 1)] - minx;
    if (dx > 0.0f) {
        const float* fp = tp;
        for (int a = 0; a < tn; a++, fp += 3) {
            if ((fp[0] - minx) / dx >= fac) {
                if (a > 0) {
                    float fac1 = (fp[-3] - minx) / dx, fac2 = (fp[0] - minx) / dx;
                    if (fac1 != fac2) return fp[1] * (fac1 - fac) / (fac1 - fac2) + fp[-2] * (fac - fac2) / (fac1 - fac2);
                }
                return fp[1];
            }
        }
        return fp[-2];
    }
    return 0.0f;
}

static void rotate_bevel_piece(const Curve* cu, const BevPoint* bevp, const BevPoint* nbevp, const DispList* dlb,
                               float bev_blend, float widfac, float radius_factor, float** r_data) {
    const float* fp = dlb->verts;
    float* data = *r_data;
    for (int b = 0; b < dlb->nr; b++, fp += 3, data += 3) {
        if (cu->is_3d) {
            float vec[3] = { fp[1] + widfac, fp[2], 0.0f }, quat[4];
            if (!nbevp) {
                copy3(data, bevp->vec);
                memcpy(quat, bevp->quat, sizeof quat);
            } else {
                for (int i = 0; i < 3; i++) data[i] = bevp->vec[i] + (nbevp->vec[i] - bevp->vec[i]) * bev_blend;
                interp_qt_qtqt(quat, bevp->quat, nbevp->quat, bev_blend);
            }
            mul_qt_v3(quat, vec);
            data[0] += radius_factor * vec[0];
            data[1] += radius_factor * vec[1];
            data[2] += radius_factor * vec[2];
        } else {
            float sina, cosa;
            if (!nbevp) {
                copy3(data, bevp->vec);
                sina = bevp->sina;
                cosa = bevp->cosa;
            } else {
                for (int i = 0; i < 3; i++) data[i] = bevp->vec[i] + (nbevp->vec[i] - bevp->vec[i]) * bev_blend;
                sina = nbevp->sina * bev_blend + bevp->sina * (1.0f - bev_blend);
                cosa = nbevp->cosa * bev_blend + bevp->cosa * (1.0f - bev_blend);
            }
            data[0] += radius_factor * (widfac + fp[1]) * sina;
            data[1] += radius_factor * (widfac + fp[1]) * cosa;
            data[2] += radius_factor * fp[2];
        }
    }
    *r_data = data;
}

// ---------------------------------------------------------------------------------------------------------------
// Fills (Blender's BKE_displist_fill with scanfill: polygons with holes, one triangulation per material)
// ---------------------------------------------------------------------------------------------------------------

typedef struct FillPoly {
    const float* verts;
    int nr;
    int col;
    int first;           // index of its first vertex in the output vertex list
} FillPoly;

// 2D coordinates of a point projected along nrm (the plane's axes u, v).
static void proj2(const float u[3], const float v[3], const float p[3], double out[2]) {
    out[0] = (double)dot3(u, p);
    out[1] = (double)dot3(v, p);
}

static double area2(const double (*p)[2], const int* idx, int n) {
    double a = 0.0;
    for (int i = 0, j = n - 1; i < n; j = i++) a += p[idx[j]][0] * p[idx[i]][1] - p[idx[i]][0] * p[idx[j]][1];
    return a * 0.5;
}

static bool point_in_poly(const double (*p)[2], const int* idx, int n, const double q[2]) {
    bool in = false;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        const double *a = p[idx[i]], *b = p[idx[j]];
        if ((a[1] > q[1]) != (b[1] > q[1]) && q[0] < (b[0] - a[0]) * (q[1] - a[1]) / (b[1] - a[1]) + a[0]) in = !in;
    }
    return in;
}

static double cross2(const double* o, const double* a, const double* b) {
    return (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0]);
}

static bool tri_contains(const double* a, const double* b, const double* c, const double* q) {
    double d1 = cross2(a, b, q), d2 = cross2(b, c, q), d3 = cross2(c, a, q);
    return d1 >= 0 && d2 >= 0 && d3 >= 0;
}

static bool segs_cross(const double* a, const double* b, const double* c, const double* d) {
    double d1 = cross2(c, d, a), d2 = cross2(c, d, b), d3 = cross2(a, b, c), d4 = cross2(a, b, d);
    return ((d1 > 0 && d2 < 0) || (d1 < 0 && d2 > 0)) && ((d3 > 0 && d4 < 0) || (d3 < 0 && d4 > 0));
}

// The 2D axes scanfill projects on (Blender's axis_dominant_v3_to_m3_negate: ortho_basis_v3v3_v3 of -nrm); u x v = -nrm.
static void fill_plane_axes(const float nrm[3], float u[3], float v[3]) {
    float n[3] = { -nrm[0], -nrm[1], -nrm[2] };
    if (normalize3(n) == 0.0f) n[2] = 1.0f;
    float f = n[0] * n[0] + n[1] * n[1];
    if (f > FLT_EPSILON) {
        float d = 1.0f / sqrtf(f);
        u[0] = n[1] * d, u[1] = -n[0] * d, u[2] = 0.0f;
        v[0] = -n[2] * u[1], v[1] = n[2] * u[0], v[2] = n[0] * u[1] - n[1] * u[0];
    } else {
        u[0] = n[2] < 0.0f ? -1.0f : 1.0f, u[1] = u[2] = 0.0f;
        v[0] = v[2] = 0.0f, v[1] = 1.0f;
    }
}

// Ear clipping of a counter-clockwise ring (indices into p, holes already bridged). Triangles appended to tris
// (counter-clockwise). Returns the count, -1 without memory.
static int ear_clip(const double (*p)[2], int* ring, int n, int* tris) {
    int count = 0, guard = 0, limit = n * n + 16;
    while (n > 3 && guard < limit) {
        bool cut = false;
        for (int i = 0; i < n && !cut; i++) {
            int i0 = ring[(i + n - 1) % n], i1 = ring[i], i2 = ring[(i + 1) % n];
            if (cross2(p[i0], p[i1], p[i2]) <= 1e-18) continue; // reflex or flat
            bool empty = true;
            for (int k = 0; k < n && empty; k++) {
                int q = ring[k];
                if (q == i0 || q == i1 || q == i2) continue;
                if ((p[q][0] == p[i0][0] && p[q][1] == p[i0][1]) || (p[q][0] == p[i1][0] && p[q][1] == p[i1][1]) ||
                    (p[q][0] == p[i2][0] && p[q][1] == p[i2][1]))
                    continue; // a bridge's duplicate
                if (tri_contains(p[i0], p[i1], p[i2], p[q])) empty = false;
            }
            if (!empty) continue;
            tris[3 * count + 0] = i0, tris[3 * count + 1] = i1, tris[3 * count + 2] = i2;
            count++;
            memmove(ring + i, ring + i + 1, sizeof *ring * (size_t)(n - i - 1));
            n--;
            cut = true;
        }
        if (!cut) { // degenerate: cut the flattest corner anyway
            int best = 0;
            double bv = -1e300;
            for (int i = 0; i < n; i++) {
                double c = cross2(p[ring[(i + n - 1) % n]], p[ring[i]], p[ring[(i + 1) % n]]);
                if (c > bv) bv = c, best = i;
            }
            tris[3 * count + 0] = ring[(best + n - 1) % n], tris[3 * count + 1] = ring[best];
            tris[3 * count + 2] = ring[(best + 1) % n];
            count++;
            memmove(ring + best, ring + best + 1, sizeof *ring * (size_t)(n - best - 1));
            n--;
        }
        guard++;
    }
    if (n == 3) {
        tris[3 * count + 0] = ring[0], tris[3 * count + 1] = ring[1], tris[3 * count + 2] = ring[2];
        count++;
    }
    return count;
}

// Bridges hole rings into the outer ring (both as index lists into p): a segment from each hole's rightmost vertex
// to the nearest outer vertex it can see. ring grows (cap entries). Returns the new length, -1 when it doesn't fit.
static int bridge_hole(const double (*p)[2], int* ring, int n, int cap, const int* hole, int hn, const int* const* all,
                       const int* all_n, int all_count) {
    int hm = 0;
    for (int i = 1; i < hn; i++)
        if (p[hole[i]][0] > p[hole[hm]][0]) hm = i;
    const double* m = p[hole[hm]];
    int best = -1;
    double bestd = 1e300;
    for (int i = 0; i < n; i++) {
        const double* c = p[ring[i]];
        double d = (c[0] - m[0]) * (c[0] - m[0]) + (c[1] - m[1]) * (c[1] - m[1]);
        if (d >= bestd) continue;
        bool blocked = false;
        for (int k = 0; k < n && !blocked; k++) { // the ring itself
            int a = ring[k], b = ring[(k + 1) % n];
            if (a == ring[i] || b == ring[i]) continue;
            if (segs_cross(m, c, p[a], p[b])) blocked = true;
        }
        for (int h = 0; h < all_count && !blocked; h++) // every hole (the ones not bridged yet too)
            for (int k = 0; k < all_n[h] && !blocked; k++) {
                int a = all[h][k], b = all[h][(k + 1) % all_n[h]];
                if (a == hole[hm] || b == hole[hm]) continue;
                if (segs_cross(m, c, p[a], p[b])) blocked = true;
            }
        if (!blocked) {
            bestd = d;
            best = i;
        }
    }
    if (best < 0) best = 0;
    if (n + hn + 2 > cap) return -1;
    // ring[0..best], hole from hm around back to hm, ring[best], ring[best+1..]
    int tail = n - best - 1;
    memmove(ring + best + 1 + hn + 2, ring + best + 1, sizeof *ring * (size_t)tail);
    int k = best + 1;
    for (int i = 0; i <= hn; i++) ring[k++] = hole[(hm + i) % hn];
    ring[k++] = ring[best];
    return n + hn + 2;
}

// Triangulates the polygons verts (rings of counts[i] points, one after another), holes found by containment, in
// the plane across nrm: triangles (indices into verts) facing -nrm, or +nrm with flip. Returns the count, -1 without
// memory. tris needs 3 * (total + 2 * rings) entries.
static int fill_polys(const float* verts, const int* counts, int rings, const float nrm[3], bool flip, int* tris) {
    int total = 0;
    for (int r = 0; r < rings; r++) total += counts[r];
    if (total < 3) return 0;
    float u[3], v[3];
    fill_plane_axes(nrm, u, v);
    double(*p)[2] = malloc(sizeof *p * (size_t)total);
    int* first = malloc(sizeof(int) * (size_t)rings);
    int* depth = calloc((size_t)rings, sizeof(int));
    int** idx = calloc((size_t)rings, sizeof(int*));
    int* ring = malloc(sizeof(int) * (size_t)(total + 4 * rings + 8));
    int count = 0;
    bool ok = p && first && depth && idx && ring;
    for (int r = 0, k = 0; ok && r < rings; r++) {
        first[r] = k;
        idx[r] = malloc(sizeof(int) * (size_t)(counts[r] ? counts[r] : 1));
        if (!idx[r]) ok = false;
        for (int i = 0; ok && i < counts[r]; i++, k++) {
            proj2(u, v, verts + 3 * k, p[k]);
            idx[r][i] = k;
        }
    }
    if (ok) {
        for (int r = 0; r < rings; r++) // containment depth: odd = hole
            for (int o = 0; o < rings; o++)
                if (o != r && counts[o] >= 3 && counts[r] >= 1 && point_in_poly((const double(*)[2])p, idx[o], counts[o], p[idx[r][0]]))
                    depth[r]++;
        for (int r = 0; r < rings; r++) {
            if (depth[r] & 1 || counts[r] < 3) continue;
            // outer ring, counter-clockwise
            int n0 = counts[r];
            memcpy(ring, idx[r], sizeof(int) * (size_t)n0);
            if (area2((const double(*)[2])p, ring, n0) < 0.0)
                for (int i = 0; i < n0 / 2; i++) {
                    int t = ring[i];
                    ring[i] = ring[n0 - 1 - i];
                    ring[n0 - 1 - i] = t;
                }
            // its holes (depth + 1, inside it), clockwise, rightmost first
            int hcount = 0;
            int* hl = malloc(sizeof(int) * (size_t)rings);
            const int** hrings = malloc(sizeof(int*) * (size_t)rings);
            int* hn = malloc(sizeof(int) * (size_t)rings);
            if (!hl || !hrings || !hn) {
                free(hl), free(hrings), free(hn);
                ok = false;
                break;
            }
            for (int h = 0; h < rings; h++)
                if (depth[h] == depth[r] + 1 && counts[h] >= 3 &&
                    point_in_poly((const double(*)[2])p, idx[r], counts[r], p[idx[h][0]])) {
                    if (area2((const double(*)[2])p, idx[h], counts[h]) > 0.0)
                        for (int i = 0; i < counts[h] / 2; i++) {
                            int t = idx[h][i];
                            idx[h][i] = idx[h][counts[h] - 1 - i];
                            idx[h][counts[h] - 1 - i] = t;
                        }
                    hl[hcount++] = h;
                }
            for (int a = 1; a < hcount; a++) // rightmost hole first
                for (int b = a; b > 0; b--) {
                    double xa = -1e300, xb = -1e300;
                    for (int i = 0; i < counts[hl[b]]; i++) xa = fmax(xa, p[idx[hl[b]][i]][0]);
                    for (int i = 0; i < counts[hl[b - 1]]; i++) xb = fmax(xb, p[idx[hl[b - 1]][i]][0]);
                    if (xa <= xb) break;
                    int t = hl[b];
                    hl[b] = hl[b - 1];
                    hl[b - 1] = t;
                }
            for (int h = 0; h < hcount; h++) {
                hrings[h] = idx[hl[h]];
                hn[h] = counts[hl[h]];
            }
            int n1 = n0;
            for (int h = 0; h < hcount && n1 >= 0; h++)
                n1 = bridge_hole((const double(*)[2])p, ring, n1, total + 4 * rings + 8, idx[hl[h]], counts[hl[h]],
                                 hrings + h + 1, hn + h + 1, hcount - h - 1);
            free(hl), free(hrings), free(hn);
            if (n1 < 3) continue;
            int got = ear_clip((const double(*)[2])p, ring, n1, tris + 3 * count);
            count += got;
        }
    }
    if (ok && flip)
        for (int t = 0; t < count; t++) {
            int s = tris[3 * t + 1];
            tris[3 * t + 1] = tris[3 * t + 2];
            tris[3 * t + 2] = s;
        }
    if (idx)
        for (int r = 0; r < rings; r++) free(idx[r]);
    free(idx), free(p), free(first), free(depth), free(ring);
    return ok ? count : -1;
}

// The vertex order scanfill leaves (BLI_scanfill_calc_ex with holes): rings whose 2D bounds touch form a group (the
// lowest ring is its target); each group is split out of the list in turn and the last one ends first. The verts
// are reordered the same way and the triangles follow. False without memory.
static bool scanfill_order(float* verts, const int* counts, int rings, const float nrm[3], int* tris, int tot) {
    if (rings < 2) return true;
    float u[3], v[3];
    fill_plane_axes(nrm, u, v);
    float(*bb)[4] = malloc(sizeof *bb * (size_t)rings); // min x, min y, max x, max y
    int *target = malloc(sizeof(int) * (size_t)rings), *first = malloc(sizeof(int) * (size_t)rings);
    int *temp = malloc(sizeof(int) * (size_t)rings), *work = malloc(sizeof(int) * (size_t)rings);
    int total = 0;
    for (int r = 0; r < rings; r++) total += counts[r];
    int* newpos = malloc(sizeof(int) * (size_t)total);
    float* nv = malloc(sizeof(float) * 3 * (size_t)total);
    bool ok = bb && target && first && temp && work && newpos && nv;
    if (ok) {
        for (int r = 0, k = 0; r < rings; r++) {
            first[r] = k;
            bb[r][0] = bb[r][1] = 1e20f;
            bb[r][2] = bb[r][3] = -1e20f;
            for (int i = 0; i < counts[r]; i++, k++) {
                float x = dot3(u, verts + 3 * k), y = dot3(v, verts + 3 * k);
                bb[r][0] = fminf(bb[r][0], x), bb[r][1] = fminf(bb[r][1], y);
                bb[r][2] = fmaxf(bb[r][2], x), bb[r][3] = fmaxf(bb[r][3], y);
            }
            target[r] = r;
        }
        // fill_target_map_recursive: each untouched ring takes the rings its bounds touch, recursively
        for (int a = 0; a < rings; a++) {
            if (target[a] != a) continue;
            int stack_n = 1;
            temp[0] = a;
            while (stack_n) {
                int t = temp[--stack_n];
                for (int b = a + 1; b < rings; b++) {
                    if (target[b] != b || counts[b] < 2 || counts[t] < 2) continue;
                    if (bb[t][2] < bb[b][0] || bb[t][3] < bb[b][1] || bb[t][0] > bb[b][2] || bb[t][1] > bb[b][3]) continue;
                    target[b] = a;
                    temp[stack_n++] = b;
                }
            }
        }
        int nt = rings, nw = 0;
        for (int r = 0; r < rings; r++) temp[r] = r;
        for (int a = 0; a < rings; a++) {
            if (target[a] != a || counts[a] < 2) continue;
            for (int i = 0; i < nw; i++) temp[nt++] = work[i]; // the working list goes back to the end
            nw = 0;
            int keep = 0;
            for (int i = 0; i < nt; i++) {
                if (target[temp[i]] == a) work[nw++] = temp[i];
                else temp[keep++] = temp[i];
            }
            nt = keep;
        }
        int k = 0;
        for (int i = 0; i < nw + nt; i++) {
            int r = i < nw ? work[i] : temp[i - nw];
            for (int j = 0; j < counts[r]; j++, k++) {
                newpos[first[r] + j] = k;
                copy3(nv + 3 * k, verts + 3 * (first[r] + j));
            }
        }
        memcpy(verts, nv, sizeof(float) * 3 * (size_t)total);
        for (int i = 0; i < 3 * tot; i++) tris[i] = newpos[tris[i]];
    }
    free(bb), free(target), free(first), free(temp), free(work), free(newpos), free(nv);
    return ok;
}

// Blender's BKE_displist_fill: the DL_POLY entries of src, one fill per material, each put at the head of `to`.
static bool displist_fill(const DispLists* src, DispLists* to, const float normal_proj[3], bool flip) {
    int maxcol = -1;
    for (int i = 0; i < src->n; i++)
        if (src->d[i].type == DL_POLY && src->d[i].col > maxcol) maxcol = src->d[i].col;
    for (int col = 0; col <= maxcol; col++) {
        int total = 0, rings = 0, flag = 0;
        bool smooth = false;
        for (int i = 0; i < src->n; i++) {
            const DispList* dl = &src->d[i];
            if (dl->type != DL_POLY || dl->col != col) continue;
            flag |= dl->flag;
            smooth |= dl->smooth;
            total += dl->nr;
            rings++;
        }
        if (!rings || total < 3) continue;
        float* verts = malloc(sizeof(float) * 3 * (size_t)total);
        int* counts = malloc(sizeof(int) * (size_t)rings);
        int* tris = malloc(sizeof(int) * 3 * (size_t)(total + 2 * rings + 4));
        if (!verts || !counts || !tris) {
            free(verts), free(counts), free(tris);
            return false;
        }
        int k = 0, r = 0;
        for (int i = 0; i < src->n; i++) {
            const DispList* dl = &src->d[i];
            if (dl->type != DL_POLY || dl->col != col) continue;
            memcpy(verts + 3 * k, dl->verts, sizeof(float) * 3 * (size_t)dl->nr);
            counts[r++] = dl->nr;
            k += dl->nr;
        }
        int tot = fill_polys(verts, counts, rings, normal_proj, flip, tris);
        if (tot > 0 && !scanfill_order(verts, counts, rings, normal_proj, tris, tot)) tot = -1;
        free(counts);
        if (tot <= 0) {
            free(verts), free(tris);
            if (tot < 0) return false;
            continue;
        }
        DispList* dl = dl_add(to, true);
        if (!dl) {
            free(verts), free(tris);
            return false;
        }
        dl->type = DL_INDEX3;
        dl->flag = flag & (DL_BACK_CURVE | DL_FRONT_CURVE);
        dl->smooth = smooth;
        dl->col = col;
        dl->nr = total;
        dl->parts = tot;
        dl->verts = verts;
        dl->tri = tris;
    }
    return true;
}

// Blender's bevels_to_filledpoly: the front and back outlines of the bevelled 2D curves, filled.
static bool bevels_to_filledpoly(const Curve* cu, DispLists* disp) {
    DispLists front = { 0 }, back = { 0 };
    bool ok = true;
    for (int i = 0; i < disp->n && ok; i++) {
        const DispList* dl = &disp->d[i];
        if (dl->type != DL_SURF || !(dl->flag & DL_CYCL_V) || (dl->flag & DL_CYCL_U)) continue;
        if ((cu->fill & CURVE_FILL_BACK) && (dl->flag & DL_BACK_CURVE)) {
            DispList* d = dl_add(&front, false);
            if (!d || !(d->verts = malloc(sizeof(float) * 3 * (size_t)dl->parts))) {
                ok = false;
                break;
            }
            dl = &disp->d[i];
            d->nr = dl->parts;
            d->parts = 1;
            d->type = DL_POLY;
            d->flag = DL_BACK_CURVE;
            d->col = dl->col;
            for (int k = 0; k < dl->parts; k++) copy3(d->verts + 3 * k, dl->verts + 3 * k * dl->nr);
        }
        if ((cu->fill & CURVE_FILL_FRONT) && (dl->flag & DL_FRONT_CURVE)) {
            DispList* d = dl_add(&back, false);
            if (!d || !(d->verts = malloc(sizeof(float) * 3 * (size_t)dl->parts))) {
                ok = false;
                break;
            }
            dl = &disp->d[i];
            d->nr = dl->parts;
            d->parts = 1;
            d->type = DL_POLY;
            d->flag = DL_FRONT_CURVE;
            d->col = dl->col;
            for (int k = 0; k < dl->parts; k++) copy3(d->verts + 3 * k, dl->verts + 3 * (k * dl->nr + dl->nr - 1));
        }
    }
    const float z_up[3] = { 0.0f, 0.0f, -1.0f };
    if (ok) ok = displist_fill(&front, disp, z_up, true);
    if (ok) ok = displist_fill(&back, disp, z_up, false);
    displists_free(&front);
    displists_free(&back);
    if (ok) ok = displist_fill(disp, disp, z_up, false);
    return ok;
}

// Blender's curve_to_displist for one spline: its wire (no bevel, extrude or offset).
static bool spline_wire_displist(const Curve* cu, int si, bool render, DispLists* out) {
    const CurveSpline* sp = &cu->splines[si];
    if (!spline_valid(sp) && !(sp->type == CURVE_NURBS && sp->count > 1)) return true;
    bool cyclic = false;
    int r = spline_resolu(cu, sp, render);
    int n = wire_samples(sp, r, NULL, 0, &cyclic);
    if (n <= 0) return true;
    Sample* s = malloc(sizeof *s * (size_t)(n + 1));
    DispList* dl = s ? dl_add(out, false) : NULL;
    if (!dl || !(dl->verts = malloc(sizeof(float) * 3 * (size_t)n))) {
        free(s);
        return false;
    }
    wire_samples(sp, r, s, n + 1, &cyclic);
    dl->type = cyclic ? DL_POLY : DL_SEGM;
    dl->parts = 1;
    dl->nr = n;
    dl->col = sp->mat;
    dl->smooth = false; // Blender leaves its rt unset: the fills of plain 2D curves are flat
    for (int i = 0; i < n; i++) copy3(dl->verts + 3 * i, s[i].co);
    free(s);
    return true;
}

// Blender's fillBevelCap: a ring of the bevel surface becomes a polygon to fill.
static bool add_cap(DispLists* caps, const float* ring, const DispList* dlb, const CurveSpline* nu) {
    DispList* dl = dl_add(caps, false);
    if (!dl || !(dl->verts = malloc(sizeof(float) * 3 * (size_t)dlb->nr))) return false;
    memcpy(dl->verts, ring, sizeof(float) * 3 * (size_t)dlb->nr);
    dl->type = DL_POLY;
    dl->parts = 1;
    dl->flag = dlb->flag & (DL_FRONT_CURVE | DL_BACK_CURVE);
    dl->nr = dlb->nr;
    dl->col = nu->mat;
    dl->smooth = nu->smooth;
    return true;
}

// What every spline's geometry shares (the profile, the taper, the settings).
typedef struct EvalShared {
    const Curve* cu;
    bool render;
    bool wire;           // no bevel / extrude / offset that counts: the splines' wires
    DispLists dlbev;     // the bevel profile
    float* taper;
    int taper_n;
    int last_resolu;
} EvalShared;

// One spline's display lists, in Blender's order: surf goes after the earlier splines' ones; caps (top, bottom)
// before the earlier splines' caps (Blender puts each fill at the head of the list).
typedef struct SplineGeo {
    uint64_t key;        // what it was made from (the spline and the shared settings)
    DispLists surf, caps;
} SplineGeo;

static void spline_geo_free(SplineGeo* g) {
    displists_free(&g->surf);
    displists_free(&g->caps);
}

// The surfaces (and caps) of one spline from its oriented bevel list (Blender's evaluate_curve_type_object loop).
static bool spline_geometry(const EvalShared* sh, const BevList* bl, SplineGeo* g) {
    const Curve* cu = sh->cu;
    const CurveSpline* nu = &cu->splines[bl->spline];
    if (bl->nr == 0) return true;
    float widfac = cu->offset;
    if (sh->dlbev.n == 0) { // without bevel or extrude, with an offset
        DispList* dl = dl_add(&g->surf, false);
        if (!dl || !(dl->verts = malloc(sizeof(float) * 3 * (size_t)bl->nr))) return false;
        dl->type = bl->poly != -1 ? DL_POLY : DL_SEGM;
        if (dl->type == DL_SEGM) dl->flag = DL_FRONT_CURVE | DL_BACK_CURVE;
        dl->parts = 1;
        dl->nr = bl->nr;
        dl->col = nu->mat;
        dl->smooth = nu->smooth;
        for (int a = 0; a < bl->nr; a++) {
            const BevPoint* bevp = &bl->p[a];
            dl->verts[3 * a + 0] = bevp->vec[0] + widfac * bevp->sina;
            dl->verts[3 * a + 1] = bevp->vec[1] + widfac * bevp->cosa;
            dl->verts[3 * a + 2] = bevp->vec[2];
        }
        return true;
    }
    bool ok = true;
    DispLists bottom = { 0 }, top = { 0 };
    float bottom_no[3] = { 0 }, top_no[3] = { 0 };
    int steps = bl->nr; // the default start / end mapping
    float first_blend = 1.0f, last_blend = 1.0f;
    for (int di = 0; di < sh->dlbev.n && ok; di++) {
        const DispList* dlb = &sh->dlbev.d[di];
        DispList* dl = dl_add(&g->surf, false);
        if (!dl || !(dl->verts = malloc(sizeof(float) * 3 * (size_t)dlb->nr * (size_t)steps))) {
            ok = false;
            break;
        }
        dl->type = DL_SURF;
        dl->flag = dlb->flag & (DL_FRONT_CURVE | DL_BACK_CURVE);
        if (dlb->type == DL_POLY) dl->flag |= DL_CYCL_U;
        if (bl->poly >= 0 && steps > 2) dl->flag |= DL_CYCL_V;
        dl->parts = steps;
        dl->nr = dlb->nr;
        dl->col = nu->mat;
        dl->smooth = nu->smooth;
        float* data = dl->verts;
        const BevPoint *first = bl->p, *last = &bl->p[bl->nr - 1];
        for (int i = 0, a = 0; a < steps; i++, a++) {
            const BevPoint* bevp = &bl->p[i];
            float radius_factor = 1.0f;
            float* cur_data = data;
            if (!sh->taper) {
                radius_factor = bevp->radius;
            } else {
                float taper_factor;
                if (cu->map_taper) {
                    float len = (float)(steps - 3) + first_blend + last_blend;
                    if (a == 0) taper_factor = 0.0f;
                    else if (a == steps - 1) taper_factor = 1.0f;
                    else taper_factor = ((float)a - (1.0f - first_blend)) / len;
                } else {
                    float len = (float)(bl->nr - 1);
                    taper_factor = (float)i / len;
                    if (a == 0) taper_factor += (1.0f - first_blend) / len;
                    else if (a == steps - 1) taper_factor -= (1.0f - last_blend) / len;
                }
                radius_factor = calc_taper(sh->taper, sh->taper_n, taper_factor);
                if (cu->taper_mode == CURVE_TAPER_MULTIPLY) radius_factor *= bevp->radius;
                else if (cu->taper_mode == CURVE_TAPER_ADD) radius_factor += bevp->radius;
            }
            if (a == 0 && bevp != last) rotate_bevel_piece(cu, bevp, bevp + 1, dlb, 1.0f - first_blend, widfac, radius_factor, &data);
            else if (a == steps - 1 && bevp != first)
                rotate_bevel_piece(cu, bevp, bevp - 1, dlb, 1.0f - last_blend, widfac, radius_factor, &data);
            else rotate_bevel_piece(cu, bevp, NULL, dlb, 0.0f, widfac, radius_factor, &data);
            if (cu->fill_caps && !nu->cyclic) {
                if (a == 1) {
                    if (!add_cap(&bottom, cur_data - 3 * dlb->nr, dlb, nu)) ok = false;
                    copy3(bottom_no, bevp->dir);
                }
                if (a == steps - 1) {
                    if (!add_cap(&top, cur_data, dlb, nu)) ok = false;
                    top_no[0] = -bevp->dir[0], top_no[1] = -bevp->dir[1], top_no[2] = -bevp->dir[2];
                }
            }
        }
    }
    if (ok && bottom.n) ok = displist_fill(&bottom, &g->caps, bottom_no, false) && displist_fill(&top, &g->caps, top_no, false);
    displists_free(&bottom);
    displists_free(&top);
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------
// The evaluated mesh, spline by spline (in parallel) with a cache: an edit re-evaluates only the splines it changed
// ---------------------------------------------------------------------------------------------------------------

struct CurveEvalCache {
    uint64_t shared_key; // the settings, links and (2D) every spline: a change re-evaluates all
    int n;
    SplineGeo* sg;
    uint64_t layout;     // the topology of the last mesh (counts, fills): the same layout updates positions only
    float* pos;          // its vertex positions
    uint32_t pos_n;
};

void curve_eval_cache_free(struct CurveEvalCache* c) {
    if (!c) return;
    for (int i = 0; i < c->n; i++) spline_geo_free(&c->sg[i]);
    free(c->sg);
    free(c->pos);
    free(c);
}

static uint64_t hash64(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

static uint64_t spline_hash(const CurveSpline* sp) {
    uint64_t h = 1469598103934665603ull;
    h = hash64(h, &sp->type, sizeof sp->type);
    h = hash64(h, &sp->cyclic, sizeof sp->cyclic);
    h = hash64(h, &sp->endpoint, sizeof sp->endpoint);
    h = hash64(h, &sp->bezier, sizeof sp->bezier);
    h = hash64(h, &sp->order, sizeof sp->order);
    h = hash64(h, &sp->resolu, sizeof sp->resolu);
    h = hash64(h, &sp->smooth, sizeof sp->smooth);
    h = hash64(h, &sp->mat, sizeof sp->mat);
    h = hash64(h, &sp->tilt_interp, sizeof sp->tilt_interp);
    h = hash64(h, &sp->radius_interp, sizeof sp->radius_interp);
    h = hash64(h, &sp->count, sizeof sp->count);
    for (int i = 0; i < sp->count; i++) { // the evaluation's inputs only (not the selection)
        const CurvePoint* p = &sp->pts[i];
        h = hash64(h, &p->co, sizeof p->co);
        h = hash64(h, &p->h1, sizeof p->h1);
        h = hash64(h, &p->h2, sizeof p->h2);
        h = hash64(h, &p->ht1, 2);
        h = hash64(h, &p->w, sizeof(float) * 3);
    }
    return h;
}

static uint64_t curve_shared_hash(const Curve* cu, const CurveEvalLinks* links, bool render, int last_resolu) {
    uint64_t h = 1469598103934665603ull;
    h = hash64(h, &cu->is_3d, sizeof cu->is_3d);
    h = hash64(h, &render, sizeof render);
    if (render) h = hash64(h, &cu->resolu_ren, sizeof cu->resolu_ren);
    h = hash64(h, &cu->twist_mode, sizeof cu->twist_mode);
    h = hash64(h, &cu->twist_smooth, sizeof cu->twist_smooth);
    h = hash64(h, &cu->fill, sizeof cu->fill);
    h = hash64(h, &cu->fill_caps, sizeof cu->fill_caps);
    h = hash64(h, &cu->offset, sizeof cu->offset);
    h = hash64(h, &cu->extrude, sizeof cu->extrude);
    h = hash64(h, &cu->bevel_depth, sizeof cu->bevel_depth);
    h = hash64(h, &cu->bevel_res, sizeof cu->bevel_res);
    h = hash64(h, &cu->bevel_mode, sizeof cu->bevel_mode);
    h = hash64(h, &cu->taper_mode, sizeof cu->taper_mode);
    h = hash64(h, &cu->map_taper, sizeof cu->map_taper);
    h = hash64(h, &last_resolu, sizeof last_resolu);
    const Curve* lk[2] = { links ? links->bevel : NULL, links ? links->taper : NULL };
    for (int k = 0; k < 2; k++) {
        bool has = lk[k] != NULL;
        h = hash64(h, &has, sizeof has);
        if (!has) continue;
        h = hash64(h, &lk[k]->revision, sizeof lk[k]->revision);
        h = hash64(h, &lk[k], sizeof lk[k]);
    }
    if (links && links->bevel) h = hash64(h, links->bevel_scale, sizeof links->bevel_scale);
    if (!cu->is_3d) // 2D: the holes and turning directions tie every spline to the others
        for (int i = 0; i < cu->spline_count; i++) {
            uint64_t s = spline_hash(&cu->splines[i]);
            h = hash64(h, &s, sizeof s);
        }
    return h;
}

typedef struct EvalJob {
    const EvalShared* sh;
    BevList* bls;        // 2D: the bevel lists made beforehand (holes need them all)
    const int* todo;     // splines to evaluate
    SplineGeo* sg;
    bool* failed;
    int stage;           // 0: 3D or wire, everything; 1: 2D bevel list; 2: 2D orientation and geometry
} EvalJob;

static void eval_spline_job(void* arg, int index) {
    EvalJob* j = arg;
    int si = j->todo[index];
    const EvalShared* sh = j->sh;
    SplineGeo* g = &j->sg[si];
    if (j->stage == 0 && sh->wire) {
        if (!spline_wire_displist(sh->cu, si, sh->render, &g->surf)) *j->failed = true;
        return;
    }
    BevList local = { 0 };
    BevList* bl = j->bls ? &j->bls[si] : &local;
    if (j->stage <= 1) {
        if (!bevlist_spline(sh->cu, si, sh->render, bl)) {
            *j->failed = true;
            return;
        }
        bevlist_dupes(bl, sh->last_resolu);
        if (j->stage == 1) return;
    }
    bevlist_orient(sh->cu, bl, sh->last_resolu);
    if (!spline_geometry(sh, bl, g)) *j->failed = true;
    if (!j->bls) free(local.p);
}

static void run_jobs(EvalJob* j, int count) {
    if (count <= 0) return;
    if (count == 1) eval_spline_job(j, 0);
    else tl_parallel_for(count, eval_spline_job, j);
}

static bool eval_shared_init(const Curve* cu, const CurveEvalLinks* links, bool render, EvalShared* sh) {
    memset(sh, 0, sizeof *sh);
    sh->cu = cu;
    sh->render = render;
    sh->last_resolu = bevlist_last_resolu(cu, render);
    bool ok;
    if (cu->bevel_mode == CURVE_BEVEL_OBJECT) {
        const float one[2] = { 1.0f, 1.0f };
        ok = bevel_make_object(links ? links->bevel : NULL, links ? links->bevel_scale : one, &sh->dlbev);
    } else {
        ok = bevel_make_round(cu, &sh->dlbev);
    }
    const Curve* tcu = links ? links->taper : NULL;
    if (ok && tcu && tcu->spline_count > 0) { // the taper curve's first spline, as its display list
        const CurveSpline* tsp = &tcu->splines[0];
        bool cyc = false;
        int r = spline_resolu(tcu, tsp, false);
        int n = spline_valid(tsp) || tsp->type == CURVE_NURBS ? wire_samples(tsp, r, NULL, 0, &cyc) : 0;
        Sample* s = n > 0 ? malloc(sizeof *s * (size_t)(n + 1)) : NULL;
        sh->taper = s ? malloc(sizeof(float) * 3 * (size_t)n) : NULL;
        if (sh->taper) {
            wire_samples(tsp, r, s, n + 1, &cyc);
            for (int i = 0; i < n; i++) copy3(sh->taper + 3 * i, s[i].co);
            sh->taper_n = n;
        }
        free(s);
    }
    bool filled_2d = !cu->is_3d && (cu->fill & (CURVE_FILL_FRONT | CURVE_FILL_BACK));
    sh->wire = sh->dlbev.n == 0 && (cu->offset == 0.0f || !filled_2d); // Blender 5: wires ignore the offset
    return ok;
}

static void eval_shared_free(EvalShared* sh) {
    displists_free(&sh->dlbev);
    free(sh->taper);
}

// Brings the cache's spline geometry up to date; returns false without memory.
static bool cache_update(const Curve* cu, const CurveEvalLinks* links, bool render, struct CurveEvalCache* c) {
    EvalShared sh;
    bool ok = eval_shared_init(cu, links, render, &sh);
    uint64_t shared = curve_shared_hash(cu, links, render, sh.last_resolu);
    if (ok && c->n != cu->spline_count) { // splines added or removed: the old geometry is re-keyed below
        SplineGeo* sg = calloc((size_t)(cu->spline_count ? cu->spline_count : 1), sizeof *sg);
        if (!sg) ok = false;
        else {
            for (int i = 0; i < c->n; i++) spline_geo_free(&c->sg[i]);
            free(c->sg);
            c->sg = sg;
            c->n = cu->spline_count;
        }
    }
    int* todo = ok ? malloc(sizeof(int) * (size_t)(cu->spline_count ? cu->spline_count : 1)) : NULL;
    int nt = 0;
    if (todo) {
        bool all = shared != c->shared_key;
        for (int i = 0; i < cu->spline_count; i++) {
            uint64_t key = spline_hash(&cu->splines[i]) ^ shared;
            if (!all && c->sg[i].key == key && (c->sg[i].surf.n || c->sg[i].caps.n || !spline_valid(&cu->splines[i]))) continue;
            spline_geo_free(&c->sg[i]);
            c->sg[i].key = key;
            todo[nt++] = i;
        }
        c->shared_key = shared;
    } else {
        ok = false;
    }
    bool failed = false;
    if (ok && nt) {
        EvalJob job = { &sh, NULL, todo, c->sg, &failed, 0 };
        if (cu->is_3d || sh.wire) {
            run_jobs(&job, nt);
        } else { // 2D: every bevel list first, then the holes, then each spline's geometry
            job.bls = calloc((size_t)cu->spline_count, sizeof *job.bls);
            if (!job.bls) failed = true;
            else {
                job.stage = 1;
                run_jobs(&job, nt);
                if (!failed && !bevlists_holes(cu, job.bls, cu->spline_count)) failed = true;
                job.stage = 2;
                if (!failed) run_jobs(&job, nt);
                for (int i = 0; i < cu->spline_count; i++) free(job.bls[i].p);
                free(job.bls);
            }
        }
    }
    if (failed) {
        ok = false;
        for (int i = 0; i < c->n; i++) c->sg[i].key = 0; // retried next time
    }
    free(todo);
    eval_shared_free(&sh);
    return ok;
}

// The display lists in Blender's order: the caps (last spline's first), the surfaces, then the 2D fills (owned, at
// the head of list). list holds shallow copies; *owned is how many entries at its head belong to it.
static bool cache_displists(const Curve* cu, const struct CurveEvalCache* c, DispLists* list, int* owned) {
    *owned = 0;
    for (int i = c->n - 1; i >= 0; i--)
        for (int k = 0; k < c->sg[i].caps.n; k++) {
            DispList* d = dl_add(list, false);
            if (!d) return false;
            *d = c->sg[i].caps.d[k];
        }
    for (int i = 0; i < c->n; i++)
        for (int k = 0; k < c->sg[i].surf.n; k++) {
            DispList* d = dl_add(list, false);
            if (!d) return false;
            *d = c->sg[i].surf.d[k];
        }
    if (!cu->is_3d && (cu->fill & (CURVE_FILL_FRONT | CURVE_FILL_BACK))) { // 2D fill
        int before = list->n;
        bool ok;
        if (list->n && list->d[0].type == DL_SURF) {
            ok = bevels_to_filledpoly(cu, list);
        } else {
            const float z_up[3] = { 0.0f, 0.0f, -1.0f };
            ok = displist_fill(list, list, z_up, false);
        }
        *owned = list->n - before;
        if (!ok) return false;
    }
    return true;
}

typedef struct MeshFill {
    const DispList* dl;
    bool conv_polys;
    uint32_t v0, f0, l0, e0; // where its vertices, faces, loops and loose edges start
} MeshFill;

typedef struct MeshFillJob {
    MeshFill* items;
    Mesh* m;
    bool positions_only;
} MeshFillJob;

static void dl_counts(const DispList* dl, bool conv_polys, uint32_t* nv, uint32_t* nf, uint32_t* nl, uint32_t* ne) {
    *nv = *nf = *nl = *ne = 0;
    if (dl->type == DL_SEGM) {
        *nv = (uint32_t)(dl->parts * dl->nr);
        *ne = dl->nr > 1 ? (uint32_t)(dl->parts * (dl->nr - 1)) : 0;
    } else if (dl->type == DL_POLY && conv_polys) {
        *nv = (uint32_t)(dl->parts * dl->nr);
        *ne = dl->nr > 1 ? (uint32_t)(dl->parts * dl->nr) : 0;
        if (dl->nr == 2) *ne = (uint32_t)dl->parts * 2; // both ways, as Blender (the second is dropped below)
    } else if (dl->type == DL_SURF && dl->parts) {
        *nv = (uint32_t)(dl->parts * dl->nr);
        *nf = (uint32_t)(((dl->flag & DL_CYCL_U) ? 1 : 0) + (dl->nr - 1)) * (uint32_t)(((dl->flag & DL_CYCL_V) ? 1 : 0) + (dl->parts - 1));
        *nl = *nf * 4;
    } else if (dl->type == DL_INDEX3) {
        *nv = (uint32_t)dl->nr;
        *nf = (uint32_t)dl->parts;
        *nl = *nf * 3;
    }
}

static void mesh_fill_job(void* arg, int index) {
    MeshFillJob* j = arg;
    const MeshFill* it = &j->items[index];
    const DispList* dl = it->dl;
    Mesh* m = j->m;
    if (dl->type == DL_POLY && !it->conv_polys) return;
    uint32_t sv = it->v0;
    int nv = dl->type == DL_INDEX3 ? dl->nr : dl->parts * dl->nr;
    for (int k = 0; k < nv; k++) m->co[sv + (uint32_t)k] = v3(dl->verts[3 * k], dl->verts[3 * k + 1], dl->verts[3 * k + 2]);
    if (j->positions_only) return;
    if (dl->type == DL_SEGM || dl->type == DL_POLY) {
        uint32_t e = it->e0;
        for (int a = 0; a < dl->parts; a++) {
            uint32_t ofs = sv + (uint32_t)(a * dl->nr);
            for (int b = 1; b < dl->nr; b++, e++) m->loose[e][0] = ofs + (uint32_t)b - 1, m->loose[e][1] = ofs + (uint32_t)b;
            if (dl->type == DL_POLY && dl->nr > 1) m->loose[e][0] = ofs, m->loose[e][1] = ofs + (uint32_t)dl->nr - 1, e++;
        }
    } else if (dl->type == DL_INDEX3) {
        for (int t = 0; t < dl->parts; t++) {
            uint32_t f = it->f0 + (uint32_t)t, l = it->l0 + 3 * (uint32_t)t;
            m->face_start[f] = l;
            m->face_size[f] = 3;
            m->face_mat[f] = (uint16_t)dl->col;
            m->fflag[f] = dl->smooth ? MESH_FACE_SMOOTH : 0;
            for (int c = 0; c < 3; c++) {
                m->loops[l + (uint32_t)c] = sv + (uint32_t)dl->tri[3 * t + c];
                m->uv[l + (uint32_t)c][0] = (float)dl->tri[3 * t + c] / (float)(dl->nr - 1);
                m->uv[l + (uint32_t)c][1] = 0.0f;
            }
        }
    } else if (dl->type == DL_SURF) {
        int orco_u = dl->nr - 1, orco_v = dl->parts - 1;
        if (dl->flag & DL_CYCL_U) {
            orco_u++;
            if (dl->flag & DL_CYCL_V) orco_v++;
        } else if (dl->flag & DL_CYCL_V) {
            orco_v++;
        }
        uint32_t f = it->f0;
        for (int a = 0; a < dl->parts; a++) {
            if (!(dl->flag & DL_CYCL_V) && a == dl->parts - 1) break;
            uint32_t p1, p2, p3, p4;
            int b;
            if (dl->flag & DL_CYCL_U) {
                p1 = sv + (uint32_t)(dl->nr * a);
                p2 = p1 + (uint32_t)dl->nr - 1;
                p3 = p1 + (uint32_t)dl->nr;
                p4 = p2 + (uint32_t)dl->nr;
                b = 0;
            } else {
                p2 = sv + (uint32_t)(dl->nr * a);
                p1 = p2 + 1;
                p4 = p2 + (uint32_t)dl->nr;
                p3 = p1 + (uint32_t)dl->nr;
                b = 1;
            }
            if ((dl->flag & DL_CYCL_V) && a == dl->parts - 1) {
                p3 -= (uint32_t)(dl->parts * dl->nr);
                p4 -= (uint32_t)(dl->parts * dl->nr);
            }
            for (; b < dl->nr; b++, f++) {
                uint32_t vv[4] = { p1, p3, p4, p2 }, l = 4 * (f - it->f0) + it->l0;
                m->face_start[f] = l;
                m->face_size[f] = 4;
                m->face_mat[f] = (uint16_t)dl->col;
                m->fflag[f] = dl->smooth ? MESH_FACE_SMOOTH : 0;
                for (int c = 0; c < 4; c++) {
                    int v = (int)(vv[c] - sv);
                    float* uv = m->uv[l + (uint32_t)c];
                    m->loops[l + (uint32_t)c] = vv[c];
                    uv[0] = (float)(v / dl->nr) / (float)orco_v;
                    uv[1] = (float)(v % dl->nr) / (float)orco_u;
                    if ((c == 1 || c == 2) && uv[0] == 0.0f) uv[0] = 1.0f;
                    if ((c == 0 || c == 1) && uv[1] == 0.0f) uv[1] = 1.0f;
                }
                p4 = p3;
                p3++;
                p2 = p1;
                p1++;
            }
        }
    }
}

// The topology of a list (Blender's mesh_nurbs_displist_to_mesh output shape): equal layouts make equal faces.
static uint64_t displist_layout(const DispLists* l) {
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < l->n; i++) {
        const DispList* d = &l->d[i];
        int head[6] = { d->type, d->flag, d->nr, d->parts, d->col, d->smooth };
        h = hash64(h, head, sizeof head);
        if (d->type == DL_INDEX3 && d->tri) h = hash64(h, d->tri, sizeof(int) * 3 * (size_t)d->parts);
    }
    return h;
}

// The mesh of the display lists (Blender's mesh_nurbs_displist_to_mesh), with its UV map: every list writes its own
// ranges of the arrays, in parallel. positions_only: m already has this layout, only the vertices move.
static bool displist_to_mesh(const Curve* cu, const DispLists* disp, Mesh* m, bool positions_only) {
    bool conv_polys = !(!cu->is_3d && (cu->fill & (CURVE_FILL_FRONT | CURVE_FILL_BACK)));
    MeshFill* items = malloc(sizeof *items * (size_t)(disp->n ? disp->n : 1));
    if (!items) return false;
    uint32_t tv = 0, tf = 0, tl = 0, te = 0;
    for (int i = 0; i < disp->n; i++) {
        uint32_t nv, nf, nl, ne;
        dl_counts(&disp->d[i], conv_polys, &nv, &nf, &nl, &ne);
        items[i] = (MeshFill){ &disp->d[i], conv_polys, tv, tf, tl, te };
        tv += nv, tf += nf, tl += nl, te += ne;
    }
    if (positions_only && m->vert_count != tv) positions_only = false;
    if (!positions_only) {
        mesh_free(m);
        mesh_reset(m);
        m->co = malloc(sizeof *m->co * (tv ? tv : 1));
        m->vsel = calloc(tv ? tv : 1, 1);
        m->loops = malloc(sizeof *m->loops * (tl ? tl : 1));
        m->uv = calloc(tl ? tl : 1, sizeof *m->uv);
        m->lflag = calloc(tl ? tl : 1, 1);
        m->face_start = malloc(sizeof *m->face_start * (tf ? tf : 1));
        m->face_size = malloc(sizeof *m->face_size * (tf ? tf : 1));
        m->face_mat = calloc(tf ? tf : 1, sizeof *m->face_mat);
        m->face_pick = calloc(tf ? tf : 1, sizeof *m->face_pick);
        m->fflag = calloc(tf ? tf : 1, 1);
        m->loose = malloc(sizeof *m->loose * (te ? te : 1));
        if (!m->co || !m->vsel || !m->loops || !m->uv || !m->lflag || !m->face_start || !m->face_size || !m->face_mat ||
            !m->face_pick || !m->fflag || !m->loose) {
            mesh_free(m);
            mesh_reset(m);
            free(items);
            return false;
        }
        m->vert_count = m->vert_cap = tv;
        m->loop_count = m->loop_cap = tl;
        m->face_count = m->face_cap = tf;
        m->loose_count = m->loose_cap = te;
        if (!tv) m->vert_cap = 1;
        if (!tl) m->loop_cap = 1;
        if (!tf) m->face_cap = 1;
        if (!te) m->loose_cap = 1;
    }
    MeshFillJob job = { items, m, positions_only };
    uint32_t big = tv > 20000 ? 1 : 0;
    if (big && disp->n > 1) tl_parallel_for(disp->n, mesh_fill_job, &job);
    else
        for (int i = 0; i < disp->n; i++) mesh_fill_job(&job, i);
    free(items);
    if (positions_only) {
        mesh_update_positions(m);
        return true;
    }
    // The loose edges as the mesh keeps them (smaller vertex first); a two point cyclic wire's edge only once.
    uint32_t w = 0;
    for (uint32_t e = 0; e < m->loose_count; e++) {
        uint32_t a = m->loose[e][0], b = m->loose[e][1];
        if (a == b) continue;
        if (a > b) m->loose[e][0] = b, m->loose[e][1] = a;
        if (w && m->loose[w - 1][0] == m->loose[e][0] && m->loose[w - 1][1] == m->loose[e][1]) continue;
        if (w != e) m->loose[w][0] = m->loose[e][0], m->loose[w][1] = m->loose[e][1];
        w++;
    }
    m->loose_count = w;
    m->no_uv = tf == 0;
    mesh_rebuild(m);
    return true;
}

// Evaluates through a cache (created on the first call): returns false without memory. *in_place: the layout was the
// one target had, so only its vertices were rewritten (mesh_update_positions); else out holds a new mesh.
static bool curve_eval_cached(const Curve* cu, const CurveEvalLinks* links, bool render, struct CurveEvalCache** cachep,
                              Mesh* target, Mesh* out, bool* in_place) {
    *in_place = false;
    if (!*cachep) {
        *cachep = calloc(1, sizeof **cachep);
        if (!*cachep) return false;
    }
    struct CurveEvalCache* c = *cachep;
    if (!cache_update(cu, links, render, c)) return false;
    DispLists list = { 0 };
    int owned = 0;
    bool ok = cache_displists(cu, c, &list, &owned);
    if (ok) {
        uint64_t layout = displist_layout(&list);
        if (target && layout == c->layout && target->vert_count == c->pos_n && target->vert_count) {
            ok = displist_to_mesh(cu, &list, target, true);
            *in_place = ok;
        } else {
            ok = displist_to_mesh(cu, &list, out, false);
            c->layout = ok ? layout : 0;
            c->pos_n = ok ? out->vert_count : 0;
        }
    }
    for (int i = 0; i < owned; i++) { // the fills this call made (the rest belongs to the cache)
        free(list.d[i].verts);
        free(list.d[i].tri);
    }
    free(list.d);
    return ok;
}

bool curve_to_mesh(const Curve* cu, const CurveEvalLinks* links, bool render, Mesh* out) {
    struct CurveEvalCache* c = NULL;
    bool in_place = false;
    bool ok = curve_eval_cached(cu, links, render, &c, NULL, out, &in_place);
    curve_eval_cache_free(c);
    return ok;
}

bool curve_mesh_update(Curve* cu, const CurveEvalLinks* links, Mesh* target, Mesh* out, bool* in_place) {
    return curve_eval_cached(cu, links, false, &cu->eval_cache, target, out, in_place);
}

// ---------------------------------------------------------------------------------------------------------------
// Convert: mesh to curve (Blender's BKE_mesh_to_curve_nurblist: loose edges, then boundary edges)
// ---------------------------------------------------------------------------------------------------------------

int curve_from_mesh(Curve* cu, const Mesh* m) {
    // edge users: loose edges 0, face edges by how many faces use them
    uint32_t ne = m->edge_count + m->loose_count;
    if (ne == 0) return 0;
    uint32_t(*edges)[2] = malloc(sizeof *edges * ne);
    int* users = calloc(ne, sizeof(int));
    uint8_t* used = calloc(ne, 1);
    if (!edges || !users || !used) {
        free(edges), free(users), free(used);
        return 0;
    }
    for (uint32_t e = 0; e < m->loose_count; e++) edges[e][0] = m->loose[e][0], edges[e][1] = m->loose[e][1];
    for (uint32_t e = 0; e < m->edge_count; e++) {
        edges[m->loose_count + e][0] = m->edges[e][0];
        edges[m->loose_count + e][1] = m->edges[e][1];
    }
    // face users of the face edges
    for (uint32_t f = 0; f < m->face_count; f++)
        for (uint32_t k = 0; k < m->face_size[f]; k++) {
            uint32_t a = m->loops[m->face_start[f] + k], b = m->loops[m->face_start[f] + (k + 1) % m->face_size[f]];
            for (uint32_t e = m->loose_count; e < ne; e++)
                if ((edges[e][0] == a && edges[e][1] == b) || (edges[e][0] == b && edges[e][1] == a)) {
                    users[e]++;
                    break;
                }
        }
    int made = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (uint32_t e0 = 0; e0 < ne; e0++) {
            if (used[e0] || users[e0] != pass) continue;
            // chain from e0 both ways over edges with the same user count
            uint32_t* chain = malloc(sizeof(uint32_t) * (ne + 2));
            if (!chain) break;
            int n = 0;
            used[e0] = 1;
            chain[n++] = edges[e0][0];
            chain[n++] = edges[e0][1];
            bool closed = false;
            for (int dir = 0; dir < 2 && !closed; dir++) {
                for (;;) {
                    uint32_t tip = dir == 0 ? chain[n - 1] : chain[0];
                    uint32_t found = UINT32_MAX, other = 0;
                    for (uint32_t e = 0; e < ne; e++) {
                        if (used[e] || users[e] != pass) continue;
                        if (edges[e][0] == tip) found = e, other = edges[e][1];
                        else if (edges[e][1] == tip) found = e, other = edges[e][0];
                        if (found != UINT32_MAX) break;
                    }
                    if (found == UINT32_MAX) break;
                    used[found] = 1;
                    uint32_t start = dir == 0 ? chain[0] : chain[n - 1];
                    if (other == start) {
                        closed = true;
                        break;
                    }
                    if (dir == 0) {
                        chain[n++] = other;
                    } else {
                        memmove(chain + 1, chain, sizeof *chain * (size_t)n);
                        chain[0] = other;
                        n++;
                    }
                }
            }
            CurveSpline* sp = curve_add_spline(cu, CURVE_POLY);
            if (sp) {
                sp->cyclic = closed;
                for (int i = 0; i < n; i++) {
                    CurvePoint* p = spline_add_point(sp);
                    if (p) {
                        p->co = m->co[chain[i]];
                        p->sel = CURVE_SEL_ALL;
                    }
                }
                made++;
            }
            free(chain);
        }
    }
    free(edges), free(users), free(used);
    if (made) cu->revision++;
    return made;
}

// ---------------------------------------------------------------------------------------------------------------
// Frames along a spline
// ---------------------------------------------------------------------------------------------------------------

int curve_spline_frames(const Curve* cu, int spline, CurveFrame* frames, int cap) {
    if (spline < 0 || spline >= cu->spline_count) return 0;
    BevLists bls = { 0 };
    if (!bevlist_make(cu, false, &bls)) {
        bevlists_free(&bls);
        return 0;
    }
    const BevList* bl = &bls.l[spline];
    int n = bl->nr;
    if (frames)
        for (int i = 0; i < n && i < cap; i++) {
            const BevPoint* b = &bl->p[i];
            float m[3][3];
            quat_to_mat3(m, b->quat);
            CurveFrame* f = &frames[i];
            f->pos = v3(b->vec[0], b->vec[1], b->vec[2]);
            f->tan = v3(b->dir[0], b->dir[1], b->dir[2]);
            f->nor = v3(m[0][0], m[0][1], m[0][2]); // the bevel's X (across the curve)
            f->bin = v3(m[1][0], m[1][1], m[1][2]);
            f->radius = b->radius;
            f->tilt = b->tilt;
        }
    bevlists_free(&bls);
    return n;
}

// ---------------------------------------------------------------------------------------------------------------
// Text form (the .tlend block and the Ctrl+C buffer of objects)
// ---------------------------------------------------------------------------------------------------------------

static void write_name(FILE* f, const char* tag, const char* name) {
    char clean[TL_CURVE_NAME_LEN];
    snprintf(clean, sizeof clean, "%s", name);
    for (char* c = clean; *c; c++)
        if (*c == '\n' || *c == '\r') *c = ' ';
    fprintf(f, "%s %s\n", tag, clean);
}

bool curve_write_text(FILE* f, const Curve* cu) {
    fprintf(f, "cv %d %d %d %d %.9g %d %d %.9g %.9g %.9g %d %d %d %d %d %d %d %d %d %d %d %d\n", cu->is_3d ? 1 : 0, cu->resolu,
            cu->resolu_ren, cu->twist_mode, cu->twist_smooth, cu->fill, cu->fill_caps ? 1 : 0, cu->offset, cu->extrude,
            cu->bevel_depth, cu->bevel_res, cu->bevel_mode, cu->taper_mode, cu->map_taper ? 1 : 0, cu->path ? 1 : 0,
            cu->path_duration, cu->path_follow ? 1 : 0, cu->path_radius ? 1 : 0, cu->path_stretch ? 1 : 0, cu->active_spline,
            cu->active_point, cu->spline_count);
    write_name(f, "cvbev", cu->bevel_object);
    write_name(f, "cvtap", cu->taper_object);
    for (int s = 0; s < cu->spline_count; s++) {
        const CurveSpline* sp = &cu->splines[s];
        fprintf(f, "sp %d %d %d %d %d %d %d %d %d %d %d\n", sp->type, sp->cyclic ? 1 : 0, sp->endpoint ? 1 : 0,
                sp->bezier ? 1 : 0, sp->order, sp->resolu, sp->smooth ? 1 : 0, sp->mat, sp->tilt_interp, sp->radius_interp,
                sp->count);
        for (int i = 0; i < sp->count; i++) {
            const CurvePoint* p = &sp->pts[i];
            if (sp->type == CURVE_BEZIER)
                fprintf(f, "p %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %d %d %d %d %.9g %.9g\n", p->co.x, p->co.y, p->co.z,
                        p->h1.x, p->h1.y, p->h1.z, p->h2.x, p->h2.y, p->h2.z, p->ht1, p->ht2, p->sel, p->hide ? 1 : 0, p->tilt,
                        p->radius);
            else
                fprintf(f, "q %.9g %.9g %.9g %.9g %d %d %.9g %.9g\n", p->co.x, p->co.y, p->co.z, p->w, p->sel, p->hide ? 1 : 0,
                        p->tilt, p->radius);
        }
    }
    return !ferror(f);
}

static bool read_text_line(FILE* f, char* buf, int cap) {
    if (!fgets(buf, cap, f)) return false;
    size_t n = strlen(buf);
    while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = '\0';
    return true;
}

static void read_name(const char* line, const char* tag, char* out) {
    size_t t = strlen(tag);
    const char* v = strncmp(line, tag, t) == 0 ? line + t : "";
    if (*v == ' ') v++;
    snprintf(out, TL_CURVE_NAME_LEN, "%s", v);
}

bool curve_read_text(FILE* f, Curve* cu) {
    char line[512];
    curve_reset(cu);
    int is3d, caps, mt, path, fol, prad, str, ns, fill;
    if (!read_text_line(f, line, sizeof line) ||
        sscanf(line, "cv %d %d %d %d %f %d %d %f %f %f %d %d %d %d %d %d %d %d %d %d %d %d", &is3d, &cu->resolu, &cu->resolu_ren,
               &cu->twist_mode, &cu->twist_smooth, &fill, &caps, &cu->offset, &cu->extrude, &cu->bevel_depth, &cu->bevel_res,
               &cu->bevel_mode, &cu->taper_mode, &mt, &path, &cu->path_duration, &fol, &prad, &str, &cu->active_spline,
               &cu->active_point, &ns) != 22 ||
        ns < 0)
        return false;
    cu->is_3d = is3d != 0, cu->fill = (uint8_t)(fill & 3), cu->fill_caps = caps != 0, cu->map_taper = mt != 0;
    cu->path = path != 0, cu->path_follow = fol != 0, cu->path_radius = prad != 0, cu->path_stretch = str != 0;
    if (!read_text_line(f, line, sizeof line) || strncmp(line, "cvbev", 5) != 0) return false;
    read_name(line, "cvbev", cu->bevel_object);
    if (!read_text_line(f, line, sizeof line) || strncmp(line, "cvtap", 5) != 0) return false;
    read_name(line, "cvtap", cu->taper_object);
    for (int s = 0; s < ns; s++) {
        int type, cyc, endp, bez, order, res, smooth, mat, ti, ri, np;
        if (!read_text_line(f, line, sizeof line) ||
            sscanf(line, "sp %d %d %d %d %d %d %d %d %d %d %d", &type, &cyc, &endp, &bez, &order, &res, &smooth, &mat, &ti, &ri,
                   &np) != 11 ||
            np < 0 || (type != CURVE_POLY && type != CURVE_BEZIER && type != CURVE_NURBS))
            return false;
        CurveSpline* sp = curve_add_spline(cu, type);
        if (!sp || (np && !spline_reserve(sp, np))) return false;
        sp->cyclic = cyc != 0, sp->endpoint = endp != 0, sp->bezier = bez != 0;
        sp->order = (uint8_t)(order >= 2 && order <= TL_CURVE_MAX_ORDER ? order : 4);
        sp->resolu = res >= 1 && res <= TL_CURVE_MAX_RESOLU ? res : 12;
        sp->smooth = smooth != 0, sp->mat = (uint16_t)(mat >= 0 && mat < TL_MAX_SLOTS ? mat : 0);
        sp->tilt_interp = (uint8_t)(ti >= 0 && ti <= 3 ? ti : 0), sp->radius_interp = (uint8_t)(ri >= 0 && ri <= 3 ? ri : 0);
        for (int i = 0; i < np; i++) {
            CurvePoint* p = spline_add_point(sp);
            int h1 = 1, h2 = 1, sel = 0, hide = 0;
            if (!read_text_line(f, line, sizeof line)) return false;
            if (type == CURVE_BEZIER) {
                if (sscanf(line, "p %f %f %f %f %f %f %f %f %f %d %d %d %d %f %f", &p->co.x, &p->co.y, &p->co.z, &p->h1.x, &p->h1.y,
                           &p->h1.z, &p->h2.x, &p->h2.y, &p->h2.z, &h1, &h2, &sel, &hide, &p->tilt, &p->radius) != 15)
                    return false;
            } else if (sscanf(line, "q %f %f %f %f %d %d %f %f", &p->co.x, &p->co.y, &p->co.z, &p->w, &sel, &hide, &p->tilt,
                              &p->radius) != 8) {
                return false;
            }
            p->ht1 = (uint8_t)(h1 >= 0 && h1 < CV_HANDLE_COUNT ? h1 : 1);
            p->ht2 = (uint8_t)(h2 >= 0 && h2 < CV_HANDLE_COUNT ? h2 : 1);
            p->sel = (uint8_t)(sel & CURVE_SEL_ALL);
            p->hide = hide != 0;
        }
    }
    if (cu->active_spline >= cu->spline_count) cu->active_spline = cu->active_point = -1;
    cu->revision++;
    return true;
}

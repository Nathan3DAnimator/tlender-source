// The body in several cameras (MC5; mocap_body.h says what it does): the calibration by the actor, the moving
// camera, the robust triangulation and the bench's joints.
#include "mocap_body.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "movieclip.h"
#include "platform.h"
#include "scene.h"
#include "track_internal.h"
#include "track_solve.h"
#include "tracking.h"

// The points the calibration uses (the 17 of the body and the 6 of the feet) and the left/right pairs.
#define MBD_CAL 23
static const int k_lr[][2] = { { 1, 2 }, { 3, 4 }, { 5, 6 }, { 7, 8 }, { 9, 10 }, { 11, 12 }, { 13, 14 }, { 15, 16 },
                               { 17, 20 }, { 18, 21 }, { 19, 22 }, { 91, 112 }, { 103, 124 } };
#define MBD_LR ((int)(sizeof k_lr / sizeof k_lr[0]))
// The points triangulated: the body, the feet, the wrists of the hands and the middle fingers' tips.
static const int k_tri_pts[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 91, 103, 112, 124 };
#define MBD_TRI ((int)(sizeof k_tri_pts / sizeof k_tri_pts[0]))

static uint32_t mbd_hash(uint32_t x) {
    x ^= x >> 16, x *= 0x7feb352dU, x ^= x >> 15, x *= 0x846ca68bU, x ^= x >> 16;
    return x;
}

// --- Views and cameras --------------------------------------------------------------------------------------------
double mocap_view_frame_at(const MocapView* v, double take_time) {
    double st = (take_time - v->sync_offset) / (v->sync_scale != 0.0 ? v->sync_scale : 1.0);
    if (!v->frame_time) return st * v->fps;
    const double* ft = v->frame_time;
    int n = v->frames;
    if (n <= 0) return -1.0;
    if (st <= ft[0]) return n > 1 ? (st - ft[0]) / (ft[1] - ft[0]) : 0.0;
    if (st >= ft[n - 1]) return n > 1 ? (n - 1) + (st - ft[n - 1]) / (ft[n - 1] - ft[n - 2]) : 0.0;
    int lo = 0, hi = n - 1;
    while (hi - lo > 1) {
        int m = (lo + hi) / 2;
        if (ft[m] <= st) lo = m;
        else hi = m;
    }
    return lo + (st - ft[lo]) / (ft[hi] - ft[lo]);
}

double mocap_view_take_time(const MocapView* v, double frame) {
    double st;
    if (v->frame_time && v->frames > 0) {
        int k = (int)floor(frame);
        if (k < 0) k = 0;
        if (k >= v->frames - 1) k = v->frames > 1 ? v->frames - 2 : 0;
        double a = frame - k;
        st = v->frames > 1 ? v->frame_time[k] + a * (v->frame_time[k + 1] - v->frame_time[k]) : v->frame_time[0];
    } else {
        st = frame / v->fps;
    }
    return v->sync_offset + v->sync_scale * st;
}

static const float* view_kp(const MocapView* v, int frame, int p) { return &v->kp[((size_t)frame * MBD_POINTS + p) * 3]; }

// A view's point p at a fractional frame: between the two frames when both have it (and it did not jump), else the
// nearer within half a frame (trusted a little less).
static bool view_point(const MocapView* v, double fr, int p, float minc, double* u, double* w, double* c) {
    int k0 = (int)floor(fr);
    double a = fr - k0;
    if (k0 < -1 || k0 >= v->frames) return false;
    const float* p0 = k0 >= 0 ? view_kp(v, k0, p) : NULL;
    const float* p1 = k0 + 1 < v->frames ? view_kp(v, k0 + 1, p) : NULL;
    bool g0 = p0 && p0[2] >= minc, g1 = p1 && p1[2] >= minc;
    if (g0 && g1) {
        double jump = hypot(p1[0] - p0[0], p1[1] - p0[1]);
        if (jump < 0.06 * v->width) {
            *u = p0[0] + a * (p1[0] - p0[0]);
            *w = p0[1] + a * (p1[1] - p0[1]);
            *c = (1 - a) * p0[2] + a * p1[2];
            return true;
        }
    }
    const float* n = a < 0.5 ? (g0 ? p0 : NULL) : (g1 ? p1 : NULL);
    if (!n) return false;
    *u = n[0], *w = n[1], *c = 0.8 * n[2];
    return true;
}

void mocap_cam_calib_free(MocapCamCalib* c) {
    if (!c) return;
    free(c->Rf), free(c->tf), free(c->valid), free(c->mirror);
    c->Rf = c->tf = NULL;
    c->valid = c->mirror = NULL;
}

static void rot_to_quat(const double* R, double q[4]) {
    double tr = R[0] + R[4] + R[8];
    if (tr > 0) {
        double s = sqrt(tr + 1.0) * 2;
        q[0] = 0.25 * s, q[1] = (R[7] - R[5]) / s, q[2] = (R[2] - R[6]) / s, q[3] = (R[3] - R[1]) / s;
    } else if (R[0] > R[4] && R[0] > R[8]) {
        double s = sqrt(1.0 + R[0] - R[4] - R[8]) * 2;
        q[0] = (R[7] - R[5]) / s, q[1] = 0.25 * s, q[2] = (R[1] + R[3]) / s, q[3] = (R[2] + R[6]) / s;
    } else if (R[4] > R[8]) {
        double s = sqrt(1.0 + R[4] - R[0] - R[8]) * 2;
        q[0] = (R[2] - R[6]) / s, q[1] = (R[1] + R[3]) / s, q[2] = 0.25 * s, q[3] = (R[5] + R[7]) / s;
    } else {
        double s = sqrt(1.0 + R[8] - R[0] - R[4]) * 2;
        q[0] = (R[3] - R[1]) / s, q[1] = (R[2] + R[6]) / s, q[2] = (R[5] + R[7]) / s, q[3] = 0.25 * s;
    }
}
static void quat_to_rot(const double q0[4], double* R) {
    double l = sqrt(q0[0] * q0[0] + q0[1] * q0[1] + q0[2] * q0[2] + q0[3] * q0[3]);
    double w = q0[0] / l, x = q0[1] / l, y = q0[2] / l, z = q0[3] / l;
    R[0] = 1 - 2 * (y * y + z * z), R[1] = 2 * (x * y - w * z), R[2] = 2 * (x * z + w * y);
    R[3] = 2 * (x * y + w * z), R[4] = 1 - 2 * (x * x + z * z), R[5] = 2 * (y * z - w * x);
    R[6] = 2 * (x * z - w * y), R[7] = 2 * (y * z + w * x), R[8] = 1 - 2 * (x * x + y * y);
}

bool mocap_cam_pose_at(const MocapCamCalib* c, double frame, double R[9], double t[3]) {
    if (!c->ok) return false;
    if (!c->moving) {
        memcpy(R, c->R, sizeof c->R);
        memcpy(t, c->t, sizeof c->t);
        return true;
    }
    int k0 = (int)floor(frame);
    double a = frame - k0;
    bool g0 = k0 >= 0 && k0 < c->frames && c->valid[k0], g1 = k0 + 1 >= 0 && k0 + 1 < c->frames && c->valid[k0 + 1];
    if (g0 && g1 && a > 1e-9) { // between two poses: the center and the rotation interpolated
        double q0[4], q1[4], q[4], C0[3], C1[3];
        const double* R0 = &c->Rf[(size_t)k0 * 9];
        const double* R1 = &c->Rf[(size_t)(k0 + 1) * 9];
        rot_to_quat(R0, q0), rot_to_quat(R1, q1);
        double d = q0[0] * q1[0] + q0[1] * q1[1] + q0[2] * q1[2] + q0[3] * q1[3];
        for (int k = 0; k < 4; k++) q[k] = q0[k] + a * ((d < 0 ? -q1[k] : q1[k]) - q0[k]);
        quat_to_rot(q, R);
        const double* t0 = &c->tf[(size_t)k0 * 3];
        const double* t1 = &c->tf[(size_t)(k0 + 1) * 3];
        for (int i = 0; i < 3; i++) {
            C0[i] = -(R0[i] * t0[0] + R0[3 + i] * t0[1] + R0[6 + i] * t0[2]);
            C1[i] = -(R1[i] * t1[0] + R1[3 + i] * t1[1] + R1[6 + i] * t1[2]);
        }
        double C[3] = { C0[0] + a * (C1[0] - C0[0]), C0[1] + a * (C1[1] - C0[1]), C0[2] + a * (C1[2] - C0[2]) };
        for (int i = 0; i < 3; i++) t[i] = -(R[i * 3] * C[0] + R[i * 3 + 1] * C[1] + R[i * 3 + 2] * C[2]);
        return true;
    }
    int k = a < 0.5 ? k0 : k0 + 1;
    if (!(k >= 0 && k < c->frames && c->valid[k])) k = k == k0 ? k0 + 1 : k0;
    if (!(k >= 0 && k < c->frames && c->valid[k]) || fabs(frame - k) > 1.0) return false;
    memcpy(R, &c->Rf[(size_t)k * 9], 9 * sizeof(double));
    memcpy(t, &c->tf[(size_t)k * 3], 3 * sizeof(double));
    return true;
}

bool mocap_cam_project(const MocapCamCalib* c, double frame, const double X[3], double* u, double* v) {
    double R[9], t[3];
    if (!mocap_cam_pose_at(c, frame, R, t)) return false;
    double x = R[0] * X[0] + R[1] * X[1] + R[2] * X[2] + t[0];
    double y = R[3] * X[0] + R[4] * X[1] + R[5] * X[2] + t[1];
    double z = R[6] * X[0] + R[7] * X[1] + R[8] * X[2] + t[2];
    if (z <= 1e-6) return false;
    *u = c->f * x / z + c->cx;
    *v = c->f * y / z + c->cy;
    return true;
}

bool mocap_cam_center(const MocapCamCalib* c, double frame, double C[3]) {
    double R[9], t[3];
    if (!mocap_cam_pose_at(c, frame, R, t)) return false;
    for (int i = 0; i < 3; i++) C[i] = -(R[i] * t[0] + R[3 + i] * t[1] + R[6 + i] * t[2]);
    return true;
}

// --- Triangulation of one point ------------------------------------------------------------------------------------
typedef struct Ray {
    double R[9], t[3], f, cx, cy;
    double u, v, w; // the pixel and its weight
} Ray;

static bool ray_project(const Ray* r, const double* X, double* u, double* v) {
    double x = r->R[0] * X[0] + r->R[1] * X[1] + r->R[2] * X[2] + r->t[0];
    double y = r->R[3] * X[0] + r->R[4] * X[1] + r->R[5] * X[2] + r->t[1];
    double z = r->R[6] * X[0] + r->R[7] * X[1] + r->R[8] * X[2] + r->t[2];
    if (z <= 1e-6) return false;
    *u = r->f * x / z + r->cx, *v = r->f * y / z + r->cy;
    return true;
}
static double ray_error(const Ray* r, const double* X) {
    double u, v;
    if (!ray_project(r, X, &u, &v)) return 1e9;
    return hypot(u - r->u, v - r->v);
}

// The weighted DLT over the rays idx[0..n), then a few Gauss-Newton steps on the pixels.
static bool tri_rays(const Ray* rays, const int* idx, int n, double* X) {
    if (n < 2) return false;
    double A[16] = { 0 };
    for (int i = 0; i < n; i++) {
        const Ray* r = &rays[idx[i]];
        double xn = (r->u - r->cx) / r->f, yn = (r->v - r->cy) / r->f;
        double P[12] = { r->R[0], r->R[1], r->R[2], r->t[0], r->R[3], r->R[4], r->R[5], r->t[1], r->R[6], r->R[7], r->R[8], r->t[2] };
        double row[2][4];
        for (int k = 0; k < 4; k++) row[0][k] = xn * P[8 + k] - P[k], row[1][k] = yn * P[8 + k] - P[4 + k];
        for (int q = 0; q < 2; q++)
            for (int a = 0; a < 4; a++)
                for (int b = 0; b < 4; b++) A[a * 4 + b] += r->w * row[q][a] * row[q][b];
    }
    double w[4], V[16];
    tk_eigen_sym(A, 4, w, V);
    double h = V[3 * 4 + 0];
    if (fabs(h) < 1e-12) return false;
    for (int k = 0; k < 3; k++) X[k] = V[k * 4 + 0] / h;
    // Gauss-Newton on the reprojection (numeric 3x3)
    for (int it = 0; it < 4; it++) {
        double JtJ[9] = { 0 }, g[3] = { 0 };
        bool any = false;
        for (int i = 0; i < n; i++) {
            const Ray* r = &rays[idx[i]];
            double u0, v0;
            if (!ray_project(r, X, &u0, &v0)) continue;
            double J[2][3];
            for (int k = 0; k < 3; k++) {
                double Xe[3] = { X[0], X[1], X[2] };
                Xe[k] += 1e-5;
                double u1, v1;
                if (!ray_project(r, Xe, &u1, &v1)) u1 = u0, v1 = v0;
                J[0][k] = (u1 - u0) / 1e-5, J[1][k] = (v1 - v0) / 1e-5;
            }
            double e[2] = { u0 - r->u, v0 - r->v };
            for (int q = 0; q < 2; q++)
                for (int a = 0; a < 3; a++) {
                    g[a] += r->w * J[q][a] * e[q];
                    for (int b = 0; b < 3; b++) JtJ[a * 3 + b] += r->w * J[q][a] * J[q][b];
                }
            any = true;
        }
        if (!any) break;
        for (int a = 0; a < 3; a++) JtJ[a * 4] += 1e-9 + 1e-6 * JtJ[a * 4], g[a] = -g[a];
        if (!tk_cholesky_solve(JtJ, g, 3)) break;
        for (int k = 0; k < 3; k++) X[k] += g[k];
        if (fabs(g[0]) + fabs(g[1]) + fabs(g[2]) < 1e-7) break;
    }
    for (int i = 0; i < n; i++)
        if (ray_error(&rays[idx[i]], X) > 1e8) return false; // behind a camera
    return true;
}

// Robust: the pair whose point most views agree with (within thr pixels, per view scaled), then all of them.
static int tri_robust(const Ray* rays, int n, const double* thr, double* X, int* inl, double* rms) {
    int idx[16], best_n = 0, best_in[16];
    double best_err = 1e30;
    for (int a = 0; a < n; a++)
        for (int b = a + 1; b < n; b++) {
            int pair[2] = { a, b };
            double Y[3];
            if (!tri_rays(rays, pair, 2, Y)) continue;
            int m = 0;
            double err = 0;
            for (int k = 0; k < n; k++) {
                double e = ray_error(&rays[k], Y);
                if (e < thr[k]) idx[m++] = k, err += e / thr[k];
            }
            if (m > best_n || (m == best_n && err < best_err)) {
                best_n = m, best_err = err;
                memcpy(best_in, idx, sizeof(int) * (size_t)m);
            }
        }
    if (best_n < 2) return 0;
    if (!tri_rays(rays, best_in, best_n, X)) return 0;
    // the views that agree with the refined point (one more pass)
    int m = 0;
    for (int k = 0; k < n; k++)
        if (ray_error(&rays[k], X) < thr[k]) idx[m++] = k;
    if (m >= 2 && m != best_n) {
        double Y[3];
        if (tri_rays(rays, idx, m, Y)) memcpy(X, Y, sizeof Y), best_n = m, memcpy(best_in, idx, sizeof(int) * (size_t)m);
    }
    double s = 0;
    for (int k = 0; k < best_n; k++) {
        double e = ray_error(&rays[best_in[k]], X);
        s += e * e;
    }
    *rms = sqrt(s / best_n);
    if (inl) memcpy(inl, best_in, sizeof(int) * (size_t)best_n);
    return best_n;
}

// --- The essential matrix ------------------------------------------------------------------------------------------
typedef struct Corr {
    double x1, y1, x2, y2; // pixels relative to each image's center
    double w;
    int key;               // instant * MBD_CAL + point
} Corr;

// The essential matrix of the matches (8 or more) by the 8 point algorithm with Hartley's normalization (each image's
// points centered and scaled to a mean distance of sqrt 2: an actor small in the frame makes the plain one hopeless).
static void ess_from(const Corr* c, const int* idx, int n, double f1, double f2, double* E) {
    double m1[2] = { 0, 0 }, m2[2] = { 0, 0 }, d1 = 0, d2 = 0, ws = 0;
    for (int i = 0; i < n; i++) {
        const Corr* q = &c[idx ? idx[i] : i];
        m1[0] += q->w * q->x1 / f1, m1[1] += q->w * q->y1 / f1, m2[0] += q->w * q->x2 / f2, m2[1] += q->w * q->y2 / f2, ws += q->w;
    }
    if (ws <= 0) ws = 1;
    for (int e = 0; e < 2; e++) m1[e] /= ws, m2[e] /= ws;
    for (int i = 0; i < n; i++) {
        const Corr* q = &c[idx ? idx[i] : i];
        d1 += q->w * hypot(q->x1 / f1 - m1[0], q->y1 / f1 - m1[1]), d2 += q->w * hypot(q->x2 / f2 - m2[0], q->y2 / f2 - m2[1]);
    }
    double s1 = d1 > 1e-12 ? sqrt(2.0) * ws / d1 : 1, s2 = d2 > 1e-12 ? sqrt(2.0) * ws / d2 : 1;
    double A[81] = { 0 };
    for (int i = 0; i < n; i++) {
        const Corr* q = &c[idx ? idx[i] : i];
        double a = (q->x1 / f1 - m1[0]) * s1, b = (q->y1 / f1 - m1[1]) * s1, x = (q->x2 / f2 - m2[0]) * s2, y = (q->y2 / f2 - m2[1]) * s2;
        double r[9] = { x * a, x * b, x, y * a, y * b, y, a, b, 1 };
        for (int k = 0; k < 9; k++)
            for (int l = k; l < 9; l++) A[k * 9 + l] += q->w * r[k] * r[l];
    }
    for (int k = 0; k < 9; k++)
        for (int l = 0; l < k; l++) A[k * 9 + l] = A[l * 9 + k];
    double w[9], V[81];
    tk_eigen_sym(A, 9, w, V);
    double Mn[9];
    for (int k = 0; k < 9; k++) Mn[k] = V[k * 9 + 0];
    // back to the normalized camera coordinates: M = T2^T Mn T1, T = [s 0 -s m; 0 s -s m; 0 0 1]
    double T1[9] = { s1, 0, -s1 * m1[0], 0, s1, -s1 * m1[1], 0, 0, 1 }, T2t[9] = { s2, 0, 0, 0, s2, 0, -s2 * m2[0], -s2 * m2[1], 1 };
    double tmp[9], M[9];
    m3_mul(Mn, T1, tmp);
    m3_mul(T2t, tmp, M);
    double U[9], s[3], Vt[9];
    tk_svd3(M, U, s, Vt);
    double m = 0.5 * (s[0] + s[1]);
    // E = U diag(m, m, 0) V^T
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) E[i * 3 + j] = m * (U[i * 3] * Vt[j * 3] + U[i * 3 + 1] * Vt[j * 3 + 1]);
}

// The Sampson distance in pixels (f the mean focal).
static double sampson_px(const double* E, const Corr* q, double f1, double f2) {
    double a = q->x1 / f1, b = q->y1 / f1, x = q->x2 / f2, y = q->y2 / f2;
    double e1[3] = { E[0] * a + E[1] * b + E[2], E[3] * a + E[4] * b + E[5], E[6] * a + E[7] * b + E[8] };
    double e2[3] = { E[0] * x + E[3] * y + E[6], E[1] * x + E[4] * y + E[7], E[2] * x + E[5] * y + E[8] };
    double num = x * e1[0] + y * e1[1] + e1[2];
    double den = e1[0] * e1[0] + e1[1] * e1[1] + e2[0] * e2[0] + e2[1] * e2[1];
    return den > 1e-300 ? fabs(num) / sqrt(den) * 0.5 * (f1 + f2) : 1e9;
}

// The relative pose (camera 2 from camera 1) out of E: the one of the four that puts the points in front of both.
static bool ess_pose(const double* E, const Corr* c, const int* idx, int n, double f1, double f2, double* R, double* t) {
    double U[9], s[3], V[9];
    tk_svd3(E, U, s, V);
    if (m3_det(U) < 0)
        for (int i = 0; i < 3; i++) U[i * 3 + 2] = -U[i * 3 + 2];
    if (m3_det(V) < 0)
        for (int i = 0; i < 3; i++) V[i * 3 + 2] = -V[i * 3 + 2];
    double W[9] = { 0, -1, 0, 1, 0, 0, 0, 0, 1 }, Wt[9] = { 0, 1, 0, -1, 0, 0, 0, 0, 1 }, Vt[9], tmp[9];
    m3_transpose(V, Vt);
    double Rs[2][9];
    m3_mul(U, W, tmp), m3_mul(tmp, Vt, Rs[0]);
    m3_mul(U, Wt, tmp), m3_mul(tmp, Vt, Rs[1]);
    int best = -1, best_front = -1;
    for (int k = 0; k < 4; k++) {
        const double* Rk = Rs[k / 2];
        double sg = k & 1 ? -1 : 1;
        double tk[3] = { sg * U[2], sg * U[5], sg * U[8] };
        Ray rays[2];
        memset(rays, 0, sizeof rays);
        m3_identity(rays[0].R);
        memcpy(rays[1].R, Rk, sizeof rays[1].R);
        memcpy(rays[1].t, tk, sizeof tk);
        rays[0].f = f1, rays[1].f = f2, rays[0].w = rays[1].w = 1;
        int front = 0;
        int step = n > 60 ? n / 60 : 1;
        for (int i = 0; i < n; i += step) {
            const Corr* q = &c[idx[i]];
            rays[0].u = q->x1, rays[0].v = q->y1, rays[1].u = q->x2, rays[1].v = q->y2;
            int pr[2] = { 0, 1 };
            double X[3];
            if (tri_rays(rays, pr, 2, X)) front++;
        }
        if (front > best_front) best_front = front, best = k;
    }
    if (best < 0) return false;
    memcpy(R, Rs[best / 2], 9 * sizeof(double));
    double sg = best & 1 ? -1 : 1;
    t[0] = sg * U[2], t[1] = sg * U[5], t[2] = sg * U[8];
    return true;
}

typedef struct PairFit {
    double f1, f2, R[9], t[3];
    double score;
    int inliers;
    unsigned char* in; // per correspondence
} PairFit;

// RANSAC + pose + the truncated reprojection error of the triangulated correspondences, for a focal pair.
// How much the actor's limbs change length over the take (their median absolute deviation over the median, averaged
// over the limbs): a wrong focal length stretches the actor as it walks nearer and farther. X: per key (instant *
// MBD_CAL + point) x y z and 1 when present.
static const int k_limbs[][2] = { { 5, 7 }, { 7, 9 }, { 6, 8 }, { 8, 10 }, { 11, 13 }, { 13, 15 }, { 12, 14 }, { 14, 16 },
                                  { 5, 6 }, { 11, 12 }, { 5, 11 }, { 6, 12 } };
static int cmp_dbl(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y ? 1 : 0;
}
static double bone_cv(const double* X, int nkeys) {
    int nt = nkeys / MBD_CAL;
    double* L = malloc(sizeof(double) * (size_t)(nt > 0 ? nt : 1));
    if (!L) return 1.0;
    double sum = 0;
    int nl = 0;
    for (int l = 0; l < (int)(sizeof k_limbs / sizeof k_limbs[0]); l++) {
        int m = 0;
        for (int i = 0; i < nt; i++) {
            const double* a = &X[((size_t)i * MBD_CAL + k_limbs[l][0]) * 4];
            const double* b = &X[((size_t)i * MBD_CAL + k_limbs[l][1]) * 4];
            if (a[3] <= 0 || b[3] <= 0) continue;
            L[m++] = sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
        }
        if (m < 8) continue;
        qsort(L, (size_t)m, sizeof(double), cmp_dbl);
        double med = L[m / 2];
        for (int i = 0; i < m; i++) L[i] = fabs(L[i] - med);
        qsort(L, (size_t)m, sizeof(double), cmp_dbl);
        if (med > 1e-12) sum += 1.4826 * L[m / 2] / med, nl++;
    }
    free(L);
    return nl ? sum / nl : 1.0;
}
#define MBD_BONE_WEIGHT 6.0 // the limbs' change of length against the reprojection (in thresholds) in a pair's score

static double pair_try(const Corr* c, int n, int nkeys, double f1, double f2, double thr_px, uint32_t seed, PairFit* out, unsigned char* in) {
    double best_E[9];
    int best_n = -1;
    // the actor far away is nearly an affine view: 8 points are hopelessly noisy, so the model comes from many points.
    // (1) all of them by least squares, reweighted by their Sampson distance (Cauchy) a few times
    {
        Corr* cw = malloc(sizeof(Corr) * (size_t)n);
        if (cw) {
            memcpy(cw, c, sizeof(Corr) * (size_t)n);
            double E[9];
            for (int it = 0; it < 10; it++) {
                ess_from(cw, NULL, n, f1, f2, E);
                int m = 0;
                for (int i = 0; i < n; i++) {
                    double d = sampson_px(E, &c[i], f1, f2);
                    cw[i].w = c[i].w / (1.0 + (d / thr_px) * (d / thr_px));
                    m += d < thr_px;
                }
                if (m > best_n) best_n = m, memcpy(best_E, E, sizeof E);
            }
            free(cw);
        }
    }
    // (2) RANSAC with samples of 24 matches from 24 instants
    int sample[24];
    for (int it = 0; it < 60 && n >= 24; it++) {
        for (int k = 0; k < 24; k++) {
            int r;
            bool again = true;
            for (int tries = 0; again && tries < 50; tries++) {
                r = (int)(mbd_hash(seed + (uint32_t)it * 977u + (uint32_t)k * 131u) % (uint32_t)n);
                again = false;
                for (int q = 0; q < k; q++) again |= c[sample[q]].key / MBD_CAL == c[r].key / MBD_CAL; // spread over instants
                seed += 7;
            }
            sample[k] = r;
        }
        double E[9];
        ess_from(c, sample, 24, f1, f2, E);
        int m = 0;
        for (int i = 0; i < n; i++) m += sampson_px(E, &c[i], f1, f2) < thr_px;
        if (m > best_n) best_n = m, memcpy(best_E, E, sizeof E);
    }
    int* idx = malloc(sizeof(int) * (size_t)n);
    if (!idx) return 1e30;
    int m = 0;
    for (int i = 0; i < n; i++)
        if (sampson_px(best_E, &c[i], f1, f2) < thr_px) idx[m++] = i;
    if (m < 8) {
        free(idx);
        return 1e30;
    }
    // the best model as it is (a plain least squares on its inliers is pulled off by the near-affine view)
    double E[9];
    memcpy(E, best_E, sizeof E);
    double R[9], t[3];
    if (!ess_pose(E, c, idx, m, f1, f2, R, t)) {
        free(idx);
        return 1e30;
    }
    // score: every correspondence triangulated, its larger reprojection error truncated
    Ray rays[2];
    memset(rays, 0, sizeof rays);
    m3_identity(rays[0].R);
    memcpy(rays[1].R, R, sizeof rays[1].R);
    memcpy(rays[1].t, t, sizeof rays[1].t);
    rays[0].f = f1, rays[1].f = f2, rays[0].w = rays[1].w = 1;
    double T = 4.0 * thr_px, sum = 0;
    int inl = 0;
    double* XK = calloc((size_t)nkeys * 4, sizeof(double));
    for (int i = 0; i < n; i++) {
        rays[0].u = c[i].x1, rays[0].v = c[i].y1, rays[1].u = c[i].x2, rays[1].v = c[i].y2;
        int pr[2] = { 0, 1 };
        double X[3], e = T;
        if (tri_rays(rays, pr, 2, X)) e = fmin(T, fmax(ray_error(&rays[0], X), ray_error(&rays[1], X)));
        sum += e * e;
        bool ok = e < thr_px;
        inl += ok;
        if (in) in[i] = ok;
        if (ok && XK && c[i].key >= 0 && c[i].key < nkeys) {
            double* d = &XK[(size_t)c[i].key * 4];
            d[0] = X[0], d[1] = X[1], d[2] = X[2], d[3] = 1;
        }
    }
    free(idx);
    double cv = XK ? bone_cv(XK, nkeys) : 1.0;
    free(XK);
    double score = sqrt(sum / n) / thr_px + MBD_BONE_WEIGHT * cv;
    if (out) {
        out->f1 = f1, out->f2 = f2, out->score = score, out->inliers = inl;
        memcpy(out->R, R, sizeof out->R);
        memcpy(out->t, t, sizeof out->t);
    }
    return score;
}

// The focal pair (a grid of fields of view, then finer around the best) whose pose explains the matches best.
static bool pair_fit(const Corr* c, int n, int nkeys, int w1, int w2, double thr_px, double known_f1, double known_f2, PairFit* out) {
    double best = 1e30, bf1 = 0, bf2 = 0;
    double fov_lo = 24, fov_hi = 104, step = 8;
    for (int pass = 0; pass < 2; pass++) {
        double c1 = bf1 > 0 ? 2.0 * atan(0.5 * w1 / bf1) * 180.0 / M_PI : 0, c2 = bf2 > 0 ? 2.0 * atan(0.5 * w2 / bf2) * 180.0 / M_PI : 0;
        double lo1 = pass ? c1 - 6 : fov_lo, hi1 = pass ? c1 + 6.01 : fov_hi, lo2 = pass ? c2 - 6 : fov_lo, hi2 = pass ? c2 + 6.01 : fov_hi;
        double st = pass ? 2 : step;
        for (double a = lo1; a <= hi1; a += st) {
            double f1 = known_f1 > 0 ? known_f1 : 0.5 * w1 / tan(0.5 * a * M_PI / 180.0);
            for (double b = lo2; b <= hi2; b += st) {
                double f2 = known_f2 > 0 ? known_f2 : 0.5 * w2 / tan(0.5 * b * M_PI / 180.0);
                PairFit pf;
                double sc = pair_try(c, n, nkeys, f1, f2, thr_px, 1234u, &pf, NULL);
                if (sc < best) best = sc, *out = pf, bf1 = f1, bf2 = f2;
                if (known_f2 > 0) break;
            }
            if (known_f1 > 0) break;
        }
        if (known_f1 > 0 && known_f2 > 0) break;
    }
    if (best >= 1e29) return false;
    out->in = malloc((size_t)n);
    if (!out->in) return false;
    pair_try(c, n, nkeys, out->f1, out->f2, thr_px, 1234u, out, out->in);
    return true;
}

// --- PnP (a camera from 3D-2D matches; its focal known) ------------------------------------------------------------
typedef struct P3 {
    double X[3], u, v, w;
} P3;

static double pnp_cost(const P3* m, int n, double f, double cx, double cy, const double* R, const double* t, double huber, double* rms) {
    double c = 0, s = 0;
    int k = 0;
    for (int i = 0; i < n; i++) {
        Ray r;
        memcpy(r.R, R, sizeof r.R), memcpy(r.t, t, sizeof r.t);
        r.f = f, r.cx = cx, r.cy = cy, r.u = m[i].u, r.v = m[i].v;
        double e = ray_error(&r, m[i].X);
        if (e > 1e8) e = 50 * huber;
        c += m[i].w * (e <= huber ? e * e : 2 * huber * e - huber * huber);
        s += e * e, k++;
    }
    if (rms) *rms = k ? sqrt(s / k) : 0;
    return c;
}

static bool pnp_dlt(const P3* m, const int* idx, int n, double f, double cx, double cy, double* R, double* t) {
    if (n < 6) return false;
    double ctr[3] = { 0, 0, 0 }, sc = 0;
    for (int i = 0; i < n; i++)
        for (int k = 0; k < 3; k++) ctr[k] += m[idx ? idx[i] : i].X[k] / n;
    for (int i = 0; i < n; i++) {
        const double* X = m[idx ? idx[i] : i].X;
        sc += sqrt((X[0] - ctr[0]) * (X[0] - ctr[0]) + (X[1] - ctr[1]) * (X[1] - ctr[1]) + (X[2] - ctr[2]) * (X[2] - ctr[2])) / n;
    }
    if (sc < 1e-9) return false;
    double A[144] = { 0 };
    for (int i = 0; i < n; i++) {
        const P3* q = &m[idx ? idx[i] : i];
        double X = (q->X[0] - ctr[0]) / sc, Y = (q->X[1] - ctr[1]) / sc, Z = (q->X[2] - ctr[2]) / sc;
        double x = (q->u - cx) / f, y = (q->v - cy) / f;
        double r0[12] = { X, Y, Z, 1, 0, 0, 0, 0, -x * X, -x * Y, -x * Z, -x };
        double r1[12] = { 0, 0, 0, 0, X, Y, Z, 1, -y * X, -y * Y, -y * Z, -y };
        for (int a = 0; a < 12; a++)
            for (int b = 0; b < 12; b++) A[a * 12 + b] += q->w * (r0[a] * r0[b] + r1[a] * r1[b]);
    }
    double w[12], V[144];
    tk_eigen_sym(A, 12, w, V);
    double P[12];
    for (int k = 0; k < 12; k++) P[k] = V[k * 12];
    double M[9] = { P[0], P[1], P[2], P[4], P[5], P[6], P[8], P[9], P[10] };
    double det = m3_det(M);
    double s = cbrt(fabs(det));
    if (s < 1e-12) return false;
    double sg = det < 0 ? -1 : 1;
    for (int k = 0; k < 9; k++) M[k] *= sg / s;
    double T[3] = { sg * P[3] / s, sg * P[7] / s, sg * P[11] / s };
    tk_orthonormalize(M, R);
    // undo the normalization: x = R (X - ctr) / sc + T  ->  x ~ R X + (sc T - R ctr) (scaled by sc, same projection)
    for (int i = 0; i < 3; i++) t[i] = sc * T[i] - (R[i * 3] * ctr[0] + R[i * 3 + 1] * ctr[1] + R[i * 3 + 2] * ctr[2]);
    return true;
}

// Levenberg-Marquardt on the pose (rotation vector on the left, translation). Returns the cost.
static double pnp_refine(const P3* m, int n, double f, double cx, double cy, double* R, double* t, double huber, int its) {
    double cost = pnp_cost(m, n, f, cx, cy, R, t, huber, NULL), mu = 1e-3;
    for (int it = 0; it < its; it++) {
        double JtJ[36] = { 0 }, g[6] = { 0 };
        for (int i = 0; i < n; i++) {
            Ray r;
            memcpy(r.R, R, sizeof r.R), memcpy(r.t, t, sizeof r.t);
            r.f = f, r.cx = cx, r.cy = cy, r.u = m[i].u, r.v = m[i].v;
            double u0, v0;
            if (!ray_project(&r, m[i].X, &u0, &v0)) continue;
            double e[2] = { u0 - m[i].u, v0 - m[i].v };
            double en = hypot(e[0], e[1]);
            double rw = m[i].w * (en <= huber ? 1.0 : huber / en);
            double J[2][6];
            for (int p = 0; p < 6; p++) {
                Ray q = r;
                if (p < 3) {
                    double dw[3] = { 0, 0, 0 }, dR[9];
                    dw[p] = 1e-6;
                    m3_from_rotvec(dv3(dw[0], dw[1], dw[2]), dR);
                    m3_mul(dR, R, q.R);
                } else {
                    q.t[p - 3] += 1e-6;
                }
                double u1, v1;
                if (!ray_project(&q, m[i].X, &u1, &v1)) u1 = u0, v1 = v0;
                J[0][p] = (u1 - u0) / 1e-6, J[1][p] = (v1 - v0) / 1e-6;
            }
            for (int a = 0; a < 6; a++) {
                g[a] += rw * (J[0][a] * e[0] + J[1][a] * e[1]);
                for (int b = 0; b < 6; b++) JtJ[a * 6 + b] += rw * (J[0][a] * J[0][b] + J[1][a] * J[1][b]);
            }
        }
        bool ok = false;
        for (int tries = 0; tries < 6; tries++) {
            double A[36], d[6];
            memcpy(A, JtJ, sizeof A);
            for (int a = 0; a < 6; a++) A[a * 7] += mu * (JtJ[a * 7] + 1e-9), d[a] = -g[a];
            if (!tk_cholesky_solve(A, d, 6)) {
                mu *= 10;
                continue;
            }
            double dR[9], R2[9], t2[3];
            m3_from_rotvec(dv3(d[0], d[1], d[2]), dR);
            m3_mul(dR, R, R2);
            for (int k = 0; k < 3; k++) t2[k] = t[k] + d[3 + k];
            double c2 = pnp_cost(m, n, f, cx, cy, R2, t2, huber, NULL);
            if (c2 < cost) {
                double rel = (cost - c2) / (cost + 1e-30);
                memcpy(R, R2, sizeof R2), memcpy(t, t2, sizeof t2);
                cost = c2, mu = fmax(mu * 0.3, 1e-9), ok = true;
                if (rel < 1e-8) it = its;
                break;
            }
            mu *= 10;
        }
        if (!ok) break;
    }
    return cost;
}

// A pose from the matches: from the guess (when given) and from a RANSAC of DLTs, the better refined.
static bool pnp_solve(const P3* m, int n, double f, double cx, double cy, const double* Rg, const double* tg, double huber, double* R,
                      double* t, double* rms) {
    if (n < 6) return false;
    double bestc = 1e300, bR[9], bt[3];
    if (Rg) {
        memcpy(bR, Rg, sizeof bR), memcpy(bt, tg, sizeof bt);
        bestc = pnp_refine(m, n, f, cx, cy, bR, bt, huber, 15);
    }
    int idx[6];
    uint32_t seed = (uint32_t)n * 7919u;
    for (int it = 0; it < 24; it++) {
        for (int k = 0; k < 6; k++) {
            bool again = true;
            for (int tries = 0; again && tries < 100; tries++) {
                idx[k] = (int)(mbd_hash(seed++) % (uint32_t)n);
                again = false;
                for (int q = 0; q < k; q++) again |= idx[q] == idx[k];
            }
        }
        double R2[9], t2[3];
        if (!pnp_dlt(m, idx, 6, f, cx, cy, R2, t2)) continue;
        double c = pnp_cost(m, n, f, cx, cy, R2, t2, huber, NULL);
        if (c < bestc * 1.5) {
            c = pnp_refine(m, n, f, cx, cy, R2, t2, huber, 15);
            if (c < bestc) bestc = c, memcpy(bR, R2, sizeof bR), memcpy(bt, t2, sizeof bt);
        }
    }
    if (bestc >= 1e299) {
        double R2[9], t2[3];
        if (!pnp_dlt(m, NULL, n, f, cx, cy, R2, t2)) return false;
        bestc = pnp_refine(m, n, f, cx, cy, R2, t2, huber, 20);
        memcpy(bR, R2, sizeof bR), memcpy(bt, t2, sizeof bt);
    }
    memcpy(R, bR, sizeof bR), memcpy(t, bt, sizeof bt);
    pnp_cost(m, n, f, cx, cy, R, t, huber, rms);
    return true;
}

// --- Local quadratic smoothing (unweighted, zero phase) -----------------------------------------------------------
static void smooth_series(double* v, const unsigned char* ok, int n, int H) {
    double* o = malloc(sizeof(double) * (size_t)n);
    if (!o) return;
    for (int i = 0; i < n; i++) {
        o[i] = v[i];
        if (ok && !ok[i]) continue;
        double S[5] = { 0 }, T[3] = { 0 };
        for (int k = i - H; k <= i + H; k++) {
            if (k < 0 || k >= n || (ok && !ok[k])) continue;
            double u = (double)(k - i) / (H + 1), kern = 1 - fabs(u * u * u);
            kern = kern * kern * kern;
            double tt = k - i, tp = 1;
            for (int e = 0; e < 5; e++) S[e] += kern * tp, tp *= tt;
            T[0] += kern * v[k], T[1] += kern * v[k] * tt, T[2] += kern * v[k] * tt * tt;
        }
        double M[9] = { S[0], S[1], S[2], S[1], S[2], S[3], S[2], S[3], S[4] }, b[3] = { T[0], T[1], T[2] };
        if (S[0] > 0 && tk_cholesky_solve(M, b, 3)) o[i] = b[0];
    }
    memcpy(v, o, sizeof(double) * (size_t)n);
    free(o);
}

// Smooths a moving camera's poses (centers and rotations) over +-H frames.
static void smooth_poses(MocapCamCalib* c, int H) {
    int n = c->frames;
    double* buf = malloc(sizeof(double) * (size_t)n * 7);
    if (!buf) return;
    double prev[4] = { 1, 0, 0, 0 };
    for (int k = 0; k < n; k++) {
        if (!c->valid[k]) continue;
        double C[3], q[4];
        const double* R0 = &c->Rf[(size_t)k * 9];
        const double* t0 = &c->tf[(size_t)k * 3];
        for (int i = 0; i < 3; i++) C[i] = -(R0[i] * t0[0] + R0[3 + i] * t0[1] + R0[6 + i] * t0[2]);
        rot_to_quat(R0, q);
        if (q[0] * prev[0] + q[1] * prev[1] + q[2] * prev[2] + q[3] * prev[3] < 0)
            for (int e = 0; e < 4; e++) q[e] = -q[e];
        memcpy(prev, q, sizeof q);
        for (int e = 0; e < 3; e++) buf[(size_t)e * n + k] = C[e];
        for (int e = 0; e < 4; e++) buf[(size_t)(3 + e) * n + k] = q[e];
    }
    for (int e = 0; e < 7; e++) smooth_series(&buf[(size_t)e * n], c->valid, n, H);
    for (int k = 0; k < n; k++) {
        if (!c->valid[k]) continue;
        double q[4] = { buf[3 * (size_t)n + k], buf[4 * (size_t)n + k], buf[5 * (size_t)n + k], buf[6 * (size_t)n + k] };
        double* R = &c->Rf[(size_t)k * 9];
        quat_to_rot(q, R);
        double C[3] = { buf[k], buf[(size_t)n + k], buf[2 * (size_t)n + k] };
        for (int i = 0; i < 3; i++) c->tf[(size_t)k * 3 + i] = -(R[i * 3] * C[0] + R[i * 3 + 1] * C[1] + R[i * 3 + 2] * C[2]);
    }
    free(buf);
}

// --- Settings -------------------------------------------------------------------------------------------------------
void mocap_calib_settings_default(MocapCalibSettings* s) {
    memset(s, 0, sizeof *s);
    s->actor_height = 1.75f;
    s->min_conf = 0.45f;
    s->rate = 15.0;
    s->scene_tracking = true;
}

void mocap_tri_settings_default(MocapTriSettings* s) {
    memset(s, 0, sizeof *s);
    s->rate = 120.0;
    s->min_conf = 0.3f;
    s->ransac_px = 12.0f;
    s->robust = true;
    s->swap_lr = true;
}

void mocap_tri_free(MocapTri3D* t) {
    if (!t) return;
    free(t->pts);
    memset(t, 0, sizeof *t);
}

// The take span a view covers.
static void view_span(const MocapView* v, double* a, double* b) {
    double x = mocap_view_take_time(v, 0), y = mocap_view_take_time(v, v->frames - 1);
    *a = fmin(x, y), *b = fmax(x, y);
}

// --- Triangulation over a grid (used by the calibration for the moving cameras too) --------------------------------
// The rays of point p at take time tt from the views in `use` (NULL: all) whose camera is posed there.
static int gather_rays(const MocapView* views, const MocapCamCalib* cams, int n, const bool* use, int p, double tt, float minc, Ray* rays,
                       int* view_of) {
    int m = 0;
    for (int i = 0; i < n && m < 16; i++) {
        if ((use && !use[i]) || !cams[i].ok) continue;
        const MocapView* v = &views[i];
        double fr = mocap_view_frame_at(v, tt);
        double u, w, c;
        if (!view_point(v, fr, p, minc, &u, &w, &c)) continue;
        Ray* r = &rays[m];
        if (!mocap_cam_pose_at(&cams[i], fr, r->R, r->t)) continue;
        r->f = cams[i].f, r->cx = cams[i].cx, r->cy = cams[i].cy, r->u = u, r->v = w, r->w = c;
        if (view_of) view_of[m] = i;
        m++;
    }
    return m;
}

typedef struct TriJob {
    const MocapView* views;
    const MocapCamCalib* cams;
    int n;
    const bool* use;
    const MocapTriSettings* s;
    MocapTri3D* out;
    int swaps, outliers, used; // summed after (per frame counts in the arrays below)
    int* fswaps;
    int* fout;
    int* fused;
} TriJob;

// The left/right of each view checked against the other views at this instant: a view whose points agree much better
// swapped is marked (it came mirrored: a back view).
static int lr_mirror(int p) {
    for (int l = 0; l < MBD_LR; l++) {
        if (k_lr[l][0] == p) return k_lr[l][1];
        if (k_lr[l][1] == p) return k_lr[l][0];
    }
    return p;
}

// The rays of point p at take time tt, each view giving its mirror point when it is marked swapped.
static int gather_labeled(const TriJob* J, double tt, int p, const bool* swapped, Ray* rays, int* vof) {
    int m = 0;
    for (int i = 0; i < J->n && m < 16; i++) {
        if ((J->use && !J->use[i]) || !J->cams[i].ok) continue;
        bool one[16] = { false };
        one[i] = true;
        Ray r;
        int vv;
        if (gather_rays(J->views, J->cams, J->n, one, swapped[i] ? lr_mirror(p) : p, tt, J->s->min_conf, &r, &vv) == 1) {
            rays[m] = r;
            if (vof) vof[m] = vv;
            m++;
        }
    }
    return m;
}

// How badly the views disagree on the body's left/right points with these labels: every pair's points triangulated
// from all the views, their reprojection errors summed (held under 100 px each).
static double swap_cost(const TriJob* J, double tt, const bool* swapped) {
    double cost = 0;
    for (int q = 0; q < 11; q++)
        for (int side = 0; side < 2; side++) {
            Ray rays[16];
            int m = gather_labeled(J, tt, k_lr[q][side], swapped, rays, NULL);
            if (m < 2) continue;
            int all[16];
            for (int k = 0; k < m; k++) all[k] = k;
            double X[3];
            if (!tri_rays(rays, all, m, X)) {
                cost += 100.0 * m;
                continue;
            }
            for (int k = 0; k < m; k++) cost += fmin(ray_error(&rays[k], X), 100.0);
        }
    return cost;
}

// The left/right of each view at this instant: a view whose body came mirrored (seen from behind, the 2D network
// often names the sides as if it faced the camera) is turned back where that makes the views agree much better. With
// two views either one can be the mirrored one: the body's chirality decides after the triangulation.
static void tri_check_swaps(TriJob* J, double tt, bool* swapped) {
    int n = J->n;
    for (int i = 0; i < n; i++) swapped[i] = false;
    if (!J->s->swap_lr || !J->s->robust) return;
    double best = swap_cost(J, tt, swapped);
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n; i++) {
            if ((J->use && !J->use[i]) || !J->cams[i].ok) continue;
            swapped[i] = !swapped[i];
            double c = swap_cost(J, tt, swapped);
            if (c < 0.7 * best) best = c;
            else swapped[i] = !swapped[i];
        }
}

// A body whose left side came out on its right (every view mirrored: the left/right names swapped in 3D) turned back:
// the left shoulder must be on the left of the face's front.
static bool fix_chirality(float* P) {
    const float *no = &P[0], *le = &P[3 * 4], *re = &P[4 * 4], *ls = &P[5 * 4], *rs = &P[6 * 4], *lh = &P[11 * 4], *rh = &P[12 * 4];
    if (no[3] <= 0 || ls[3] <= 0 || rs[3] <= 0 || lh[3] <= 0 || rh[3] <= 0) return false;
    const float *ea = le, *eb = re;
    if (ea[3] <= 0 || eb[3] <= 0) ea = &P[1 * 4], eb = &P[2 * 4];
    if (ea[3] <= 0 || eb[3] <= 0) return false;
    float up[3], fw[3], lf[3], d[3];
    for (int e = 0; e < 3; e++) {
        up[e] = 0.5f * (ls[e] + rs[e]) - 0.5f * (lh[e] + rh[e]);
        fw[e] = no[e] - 0.5f * (ea[e] + eb[e]);
        d[e] = ls[e] - rs[e];
    }
    lf[0] = up[1] * fw[2] - up[2] * fw[1], lf[1] = up[2] * fw[0] - up[0] * fw[2], lf[2] = up[0] * fw[1] - up[1] * fw[0];
    if (lf[0] * d[0] + lf[1] * d[1] + lf[2] * d[2] >= 0) return false;
    for (int l = 0; l < MBD_LR; l++)
        for (int e = 0; e < 4; e++) {
            float t = P[k_lr[l][0] * 4 + e];
            P[k_lr[l][0] * 4 + e] = P[k_lr[l][1] * 4 + e], P[k_lr[l][1] * 4 + e] = t;
        }
    return true;
}

static void tri_frame(void* arg, int fi) {
    TriJob* J = arg;
    MocapTri3D* out = J->out;
    double tt = out->t0 + fi / out->rate;
    float* P = &out->pts[(size_t)fi * MBD_POINTS * 4];
    for (int k = 0; k < MBD_POINTS * 4; k++) P[k] = 0.0f;
    bool swapped[16] = { false };
    tri_check_swaps(J, tt, swapped);
    int nsw = 0;
    for (int i = 0; i < J->n && i < 16; i++) nsw += swapped[i];
    J->fswaps[fi] = nsw;
    int outl = 0, used = 0;
    for (int q = 0; q < MBD_TRI; q++) {
        int p = k_tri_pts[q];
        Ray rays[16];
        int vof[16];
        // a swapped view gives its other side's point for this one
        int m = gather_labeled(J, tt, p, swapped, rays, vof);
        if (m < 2) continue;
        double X[3], rms = 0, thr[16];
        for (int k = 0; k < m; k++) thr[k] = J->s->ransac_px * J->views[vof[k]].width / 1000.0;
        int nin = 0;
        double wsum = 0;
        if (J->s->robust) {
            int inl[16];
            nin = tri_robust(rays, m, thr, X, inl, &rms);
            if (nin < 2) {
                outl += m;
                continue;
            }
            for (int k = 0; k < nin; k++) wsum += rays[inl[k]].w;
            outl += m - nin;
        } else {
            int all[16];
            for (int k = 0; k < m; k++) all[k] = k, wsum += rays[k].w;
            if (!tri_rays(rays, all, m, X)) continue;
            nin = m;
            double s = 0;
            for (int k = 0; k < m; k++) {
                double e = ray_error(&rays[k], X);
                s += e * e;
            }
            rms = sqrt(s / m);
        }
        used += nin;
        double thr0 = thr[0];
        double conf = wsum / nin * (nin >= 3 ? 1.0 : 0.85) * exp(-(rms / thr0) * (rms / thr0));
        P[p * 4] = (float)X[0], P[p * 4 + 1] = (float)X[1], P[p * 4 + 2] = (float)X[2];
        P[p * 4 + 3] = (float)fmin(conf, 1.0);
    }
    if (J->s->swap_lr && fix_chirality(P)) J->fswaps[fi] += 1000; // counted apart: thousands are whole bodies turned
    J->fout[fi] = outl;
    J->fused[fi] = used;
}

static bool triangulate_views(const MocapView* views, const MocapCamCalib* cams, int n, const bool* use, const MocapTriSettings* s,
                              MocapTri3D* out) {
    memset(out, 0, sizeof *out);
    // the span seen by at least two views
    double a[16], b[16];
    int m = 0;
    for (int i = 0; i < n && m < 16; i++) {
        if ((use && !use[i]) || !cams[i].ok) continue;
        view_span(&views[i], &a[m], &b[m]);
        m++;
    }
    if (m < 2) return false;
    // second largest start, second smallest end
    double s1 = -1e30, s2 = -1e30, e1 = 1e30, e2 = 1e30;
    for (int i = 0; i < m; i++) {
        if (a[i] > s1) s2 = s1, s1 = a[i];
        else if (a[i] > s2) s2 = a[i];
        if (b[i] < e1) e2 = e1, e1 = b[i];
        else if (b[i] < e2) e2 = b[i];
    }
    double rate = s->rate > 0 ? s->rate : 120.0;
    double t0 = ceil(s2 * rate) / rate;
    int frames = (int)floor((e2 - t0) * rate + 1e-9) + 1;
    if (frames < 2) return false;
    out->pts = calloc((size_t)frames * MBD_POINTS * 4, sizeof(float));
    int* cnt = calloc((size_t)frames * 3, sizeof(int));
    if (!out->pts || !cnt) {
        free(out->pts), free(cnt);
        out->pts = NULL;
        return false;
    }
    out->frames = frames, out->t0 = t0, out->rate = rate;
    TriJob J = { views, cams, n, use, s, out, 0, 0, 0, cnt, cnt + frames, cnt + 2 * frames };
    tl_parallel_for(frames, tri_frame, &J);
    for (int i = 0; i < frames; i++)
        out->swaps += cnt[i] % 1000, out->mirrored += cnt[i] / 1000, out->outliers += cnt[frames + i], out->used += cnt[2 * frames + i];
    free(cnt);
    return true;
}

bool mocap_triangulate(const MocapView* views, const MocapCamCalib* cams, int n, const MocapTriSettings* s, MocapTri3D* out) {
    MocapTriSettings d;
    if (!s) mocap_tri_settings_default(&d), s = &d;
    return triangulate_views(views, cams, n, NULL, s, out);
}

// The point p of a triangulation at take time tt (linear between its frames); false when missing.
static bool tri_at(const MocapTri3D* T, int p, double tt, double* X) {
    double fr = (tt - T->t0) * T->rate;
    int k = (int)floor(fr);
    double a = fr - k;
    if (k < 0 || k + 1 >= T->frames) {
        if (k == T->frames - 1 && a < 1e-6) a = 0;
        else return false;
    }
    const float* p0 = &T->pts[((size_t)k * MBD_POINTS + p) * 4];
    const float* p1 = k + 1 < T->frames ? &T->pts[((size_t)(k + 1) * MBD_POINTS + p) * 4] : p0;
    if (p0[3] <= 0.05f || p1[3] <= 0.05f) return false;
    for (int e = 0; e < 3; e++) X[e] = p0[e] + a * (p1[e] - p0[e]);
    return true;
}

// --- A moving camera by the actor (PnP) ----------------------------------------------------------------------------
// The matches of frame k: its 2D points (their left and right swapped when mirror) with the actor's 3D points then.
static int moving_matches(const MocapView* v, int k, const MocapTri3D* T, float minc, bool mirror, P3* m) {
    double tt = mocap_view_take_time(v, k);
    int n = 0;
    for (int p = 0; p < MBD_CAL; p++) {
        const float* q = view_kp(v, k, mirror ? lr_mirror(p) : p);
        if (q[2] < minc) continue;
        double X[3];
        if (!tri_at(T, p, tt, X)) continue;
        memcpy(m[n].X, X, sizeof X);
        m[n].u = q[0], m[n].v = q[1], m[n].w = q[2];
        n++;
    }
    return n;
}

static bool calib_moving_pnp(const MocapView* v, const MocapTri3D* T, float minc, MocapCamCalib* c) {
    c->moving = true;
    c->frames = v->frames;
    c->cx = 0.5 * v->width, c->cy = 0.5 * v->height;
    c->Rf = calloc((size_t)v->frames * 9, sizeof(double));
    c->tf = calloc((size_t)v->frames * 3, sizeof(double));
    c->valid = calloc((size_t)v->frames, 1);
    c->mirror = calloc((size_t)v->frames, 1);
    if (!c->Rf || !c->tf || !c->valid || !c->mirror) return false;
    double huber = 0.006 * v->width;
    P3 m[MBD_CAL];
    // the focal length: a search over the field of view on a sample of frames
    if (c->f <= 0) {
        double best = 1e300, bf = 0;
        for (int pass = 0; pass < 2; pass++) {
            double c0 = bf > 0 ? 2.0 * atan(0.5 * v->width / bf) * 180.0 / M_PI : 0;
            double lo = pass ? c0 - 4 : 20, hi = pass ? c0 + 4.01 : 104, st = pass ? 1 : 4;
            for (double fov = lo; fov <= hi; fov += st) {
                double f = 0.5 * v->width / tan(0.5 * fov * M_PI / 180.0), sum = 0;
                int used = 0;
                for (int s = 0; s < 30; s++) {
                    int k = (int)((s + 0.5) * v->frames / 30);
                    double bc = 1e300;
                    for (int mi = 0; mi < 2; mi++) {
                        int n = moving_matches(v, k, T, minc, mi == 1, m);
                        double R[9], t[3], rms;
                        if (n < 8 || !pnp_solve(m, n, f, c->cx, c->cy, NULL, NULL, huber, R, t, &rms)) continue;
                        bc = fmin(bc, pnp_cost(m, n, f, c->cx, c->cy, R, t, huber, NULL) / n);
                    }
                    if (bc < 1e299) sum += bc, used++;
                }
                if (used >= 5 && sum / used < best) best = sum / used, bf = f;
            }
        }
        if (bf <= 0) return false;
        c->f = bf;
    }
    // every frame from the one before
    bool have = false;
    double Rp[9], tp[3];
    int posed = 0;
    for (int k = 0; k < v->frames; k++) {
        // both labelings of the frame's left and right: the one the actor explains better
        double R[9], t[3], rms = 1e300, bc = 1e300;
        for (int mi = 0; mi < 2; mi++) {
            int n = moving_matches(v, k, T, minc, mi == 1, m);
            double R2[9], t2[3], r2;
            if (n < 8 || !pnp_solve(m, n, c->f, c->cx, c->cy, have ? Rp : NULL, have ? tp : NULL, huber, R2, t2, &r2)) continue;
            double cc = pnp_cost(m, n, c->f, c->cx, c->cy, R2, t2, huber, NULL) / n;
            if (cc < bc) bc = cc, rms = r2, memcpy(R, R2, sizeof R), memcpy(t, t2, sizeof t), c->mirror[k] = (unsigned char)mi;
        }
        if (bc >= 1e299 || rms > 6 * huber) continue;
        memcpy(&c->Rf[(size_t)k * 9], R, sizeof R);
        memcpy(&c->tf[(size_t)k * 3], t, sizeof t);
        c->valid[k] = 1;
        memcpy(Rp, R, sizeof R), memcpy(tp, t, sizeof t);
        have = true;
        posed++;
    }
    if (getenv("MBODY_DEBUG")) {
        double e2 = 0;
        int ne = 0;
        for (int k = 0; k < v->frames; k++) {
            if (!c->valid[k]) continue;
            int n = moving_matches(v, k, T, minc, c->mirror[k], m);
            double rms;
            pnp_cost(m, n, c->f, c->cx, c->cy, &c->Rf[(size_t)k * 9], &c->tf[(size_t)k * 3], huber, &rms);
            e2 += rms, ne++;
        }
        printf("      [pnp %s] focal %.1f, %d de %d quadros, rms médio %.2f px\n", v->name, c->f, posed, v->frames, ne ? e2 / ne : -1.0);
    }
    if (posed < v->frames / 4) return false;
    smooth_poses(c, (int)ceil(0.12 * (v->fps > 0 ? v->fps : 30)));
    c->ok = true;
    return true;
}

// --- A moving camera by the scene's tracking, registered to the actor ----------------------------------------------
// The actor's box at frame k (pixels), enlarged; false without points.
static bool actor_box(const MocapView* v, int k, float minc, double* box) {
    double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    int n = 0;
    for (int p = 0; p < MBD_CAL; p++) {
        const float* q = view_kp(v, k, p);
        if (q[2] < minc * 0.5f) continue;
        x0 = fmin(x0, q[0]), y0 = fmin(y0, q[1]), x1 = fmax(x1, q[0]), y1 = fmax(y1, q[1]);
        n++;
    }
    if (n < 4) return false;
    double w = x1 - x0, h = y1 - y0;
    box[0] = x0 - 0.35 * w - 0.08 * h, box[1] = y0 - 0.20 * h, box[2] = x1 + 0.35 * w + 0.08 * h, box[3] = y1 + 0.12 * h;
    return true;
}

// A moving camera's error on the actor (pixels, rms with each error held under 20).
static double moving_rms(const MocapView* v, const MocapTri3D* T, float minc, const MocapCamCalib* c) {
    double e2 = 0;
    int ne = 0;
    P3 mm[MBD_CAL];
    for (int k = 0; k < v->frames; k++) {
        if (!c->valid[k]) continue;
        int nm = moving_matches(v, k, T, minc, c->mirror && c->mirror[k], mm);
        for (int q = 0; q < nm; q++) {
            double u, w;
            if (!mocap_cam_project(c, k, mm[q].X, &u, &w)) continue;
            double e = hypot(u - mm[q].u, w - mm[q].v);
            e2 += fmin(e * e, 400.0), ne++;
        }
    }
    return ne ? sqrt(e2 / ne) : 1e9;
}

static bool calib_moving_scene(const MocapView* v, const MocapTri3D* T, float minc, bool focal_known, MocapCamCalib* c, char* msg, size_t cap) {
    Scene* s = calloc(1, sizeof(Scene));
    if (!s) return false;
    scene_init_empty(s);
    char err[256] = "";
    int ci = clip_open(s, v->video, err, sizeof err);
    bool ok = ci >= 0;
    MovieClip* clip = ok ? &s->tracking->clips[ci] : NULL;
    if (ok && (clip->width != v->width || clip->height != v->height)) ok = false;
    if (ok) {
        AutoTrackSettings as;
        auto_track_defaults(&as);
        as.count = 220;
        TrackRunStats st;
        int made = track_auto(clip, 0, 1, clip->frames, &as, NULL, &st);
        // the tracks on the actor move with it: out
        for (int ti = clip->track_count - 1; ti >= 0; ti--) {
            MovieTrack* tr = &clip->tracks[ti];
            int on = 0, all = 0;
            for (int mk = 0; mk < tr->marker_count; mk++) {
                const TrackMarker* mm = &tr->markers[mk];
                if (mm->flags & MARKER_DISABLED) continue;
                int k = mm->frame - 1;
                double box[4];
                all++;
                if (k < 0 || k >= v->frames || !actor_box(v, k, minc, box)) continue;
                double px = mm->pos[0] * v->width, py = (1.0 - mm->pos[1]) * v->height;
                on += px > box[0] && px < box[2] && py > box[1] && py < box[3];
            }
            if (all == 0 || on > all / 10) clip_track_remove(clip, ti);
        }
        // a focal length from the file is kept; the actor's estimate is not good enough to start from (the solver searches)
        clip->camera.focal_mm = focal_known && c->f > 0 ? (float)(c->f * clip->camera.sensor_mm / v->width) : 0.0f;
        SolveSettings ss;
        solve_settings_default(&ss);
        ss.refine_focal = !focal_known;
        ss.refine_k1 = ss.refine_k2 = ss.refine_k3 = false;
        SolveReport r = { 0 };
        ok = made > 20 && clip->track_count >= 12 && track_solve(clip, &ss, NULL, &r) && r.cameras > v->frames / 2;
        if (!ok && focal_known && made > 20 && clip->track_count >= 12) { // the solver's own search of the lens, then
            clip->camera.focal_mm = 0.0f;
            ss.refine_focal = true;
            ok = track_solve(clip, &ss, NULL, &r) && r.cameras > v->frames / 2;
        }
        ok = ok && r.error < 1.5f;
        if (msg)
            snprintf(msg, cap, "cena: %d trilhas (%d fora do ator), lente %.1f mm, %s", made, clip->track_count, clip->camera.focal_mm, r.message);
    }
    if (ok) {
        // the poses of the solve, and the similarity onto the actor's world: the rotation by the mean of the frames posed
        // both ways, the scale and the offset by the centers (least squares, the far ones out), then refined on the
        // actor's reprojection
        TrackObject* to = &clip->objects[0];
        double fts = clip_focal_px(clip);
        int nf = v->frames;
        double* Rts = calloc((size_t)nf * 9, sizeof(double));
        double* Cts = calloc((size_t)nf * 3, sizeof(double));
        unsigned char* has = calloc((size_t)nf, 1);
        ok = Rts && Cts && has;
        for (int i = 0; ok && i < to->cam_count; i++) {
            int k = to->cams[i].frame - 1;
            if (k < 0 || k >= nf) continue;
            for (int e = 0; e < 9; e++) Rts[(size_t)k * 9 + e] = to->cams[i].R[e];
            double t[3] = { to->cams[i].t.x, to->cams[i].t.y, to->cams[i].t.z };
            const double* R = &Rts[(size_t)k * 9];
            for (int e = 0; e < 3; e++) Cts[(size_t)k * 3 + e] = -(R[e] * t[0] + R[3 + e] * t[1] + R[6 + e] * t[2]);
            has[k] = 1;
        }
        double M[9] = { 0 };
        int both = 0;
        for (int k = 0; ok && k < nf; k++) {
            if (!has[k] || !c->valid[k]) continue;
            // Q = Rp^T Rts (camera-to-world of the actor times world-to-camera of the solve)
            const double* Rp = &c->Rf[(size_t)k * 9];
            const double* Rt = &Rts[(size_t)k * 9];
            for (int i = 0; i < 3; i++)
                for (int j = 0; j < 3; j++) M[i * 3 + j] += Rp[i] * Rt[j] + Rp[3 + i] * Rt[3 + j] + Rp[6 + i] * Rt[6 + j];
            both++;
        }
        double Rs[9];
        ok = ok && both >= 10;
        if (ok) tk_orthonormalize(M, Rs);
        double sc = 1, Toff[3] = { 0, 0, 0 };
        unsigned char* keep = ok ? malloc((size_t)nf) : NULL;
        for (int pass = 0; ok && keep && pass < 3; pass++) {
            double ma[3] = { 0 }, mb[3] = { 0 }, num = 0, den = 0;
            int cnt = 0;
            for (int k = 0; k < nf; k++) {
                if (pass == 0) keep[k] = has[k] && c->valid[k];
                if (!keep[k]) continue;
                double A[3], B[3];
                const double* C = &Cts[(size_t)k * 3];
                for (int e = 0; e < 3; e++) A[e] = Rs[e * 3] * C[0] + Rs[e * 3 + 1] * C[1] + Rs[e * 3 + 2] * C[2];
                mocap_cam_center(c, k, B);
                for (int e = 0; e < 3; e++) ma[e] += A[e], mb[e] += B[e];
                cnt++;
            }
            if (cnt < 10) {
                ok = false;
                break;
            }
            for (int e = 0; e < 3; e++) ma[e] /= cnt, mb[e] /= cnt;
            for (int k = 0; k < nf; k++) {
                if (!keep[k]) continue;
                double A[3], B[3];
                const double* C = &Cts[(size_t)k * 3];
                for (int e = 0; e < 3; e++) A[e] = Rs[e * 3] * C[0] + Rs[e * 3 + 1] * C[1] + Rs[e * 3 + 2] * C[2];
                mocap_cam_center(c, k, B);
                for (int e = 0; e < 3; e++) num += (A[e] - ma[e]) * (B[e] - mb[e]), den += (A[e] - ma[e]) * (A[e] - ma[e]);
            }
            sc = den > 1e-12 ? num / den : 1;
            for (int e = 0; e < 3; e++) Toff[e] = mb[e] - sc * ma[e];
            // the far ones out
            double* d = malloc(sizeof(double) * (size_t)nf);
            int nd = 0;
            for (int k = 0; d && k < nf; k++) {
                if (!keep[k]) continue;
                double B[3];
                const double* C = &Cts[(size_t)k * 3];
                mocap_cam_center(c, k, B);
                double e2 = 0;
                for (int e = 0; e < 3; e++) {
                    double A = sc * (Rs[e * 3] * C[0] + Rs[e * 3 + 1] * C[1] + Rs[e * 3 + 2] * C[2]) + Toff[e];
                    e2 += (A - B[e]) * (A - B[e]);
                }
                d[nd++] = sqrt(e2);
            }
            double med = 0;
            if (nd) {
                double* srt = malloc(sizeof(double) * (size_t)nd);
                if (srt) {
                    memcpy(srt, d, sizeof(double) * (size_t)nd);
                    for (int i = 1; i < nd; i++)
                        for (int j = i; j > 0 && srt[j] < srt[j - 1]; j--) {
                            double tmp = srt[j];
                            srt[j] = srt[j - 1], srt[j - 1] = tmp;
                        }
                    med = srt[nd / 2];
                    free(srt);
                }
            }
            int q = 0;
            for (int k = 0; k < nf; k++)
                if (keep[k]) keep[k] = d[q++] <= 3 * med + 1e-9;
            free(d);
        }
        // refine the similarity (7 numbers) on the actor's reprojection over every frame the solve posed
        if (ok) {
            P3* mm = malloc(sizeof(P3) * (size_t)MBD_CAL);
            double params[7] = { 0, 0, 0, log(sc), Toff[0], Toff[1], Toff[2] };
            double huber = 0.006 * v->width;
            int step = nf > 120 ? nf / 120 : 1;
            for (int it = 0; mm && it < 12; it++) {
                // cost and numeric gradient over a sample of frames
                double JtJ[49] = { 0 }, g[7] = { 0 }, cost0 = 0;
                for (int k = 0; k < nf; k += step) {
                    if (!has[k]) continue;
                    int n = moving_matches(v, k, T, minc, c->mirror && c->mirror[k], mm);
                    if (n < 6) continue;
                    double res0[2 * MBD_CAL], res1[2 * MBD_CAL], Jcol[7][2 * MBD_CAL];
                    for (int p = -1; p < 7; p++) {
                        double pr[7];
                        memcpy(pr, params, sizeof pr);
                        if (p >= 0) pr[p] += 1e-6;
                        double dR[9], R2[9], Rw[9], C[3];
                        m3_from_rotvec(dv3(pr[0], pr[1], pr[2]), dR);
                        m3_mul(dR, Rs, R2);
                        const double* C0 = &Cts[(size_t)k * 3];
                        double s2 = exp(pr[3]);
                        for (int e = 0; e < 3; e++) C[e] = s2 * (R2[e * 3] * C0[0] + R2[e * 3 + 1] * C0[1] + R2[e * 3 + 2] * C0[2]) + pr[4 + e];
                        // world -> camera: Rts * R2^T
                        double R2t[9];
                        m3_transpose(R2, R2t);
                        m3_mul(&Rts[(size_t)k * 9], R2t, Rw);
                        Ray r;
                        memcpy(r.R, Rw, sizeof Rw);
                        for (int e = 0; e < 3; e++) r.t[e] = -(Rw[e * 3] * C[0] + Rw[e * 3 + 1] * C[1] + Rw[e * 3 + 2] * C[2]);
                        r.f = fts, r.cx = c->cx, r.cy = c->cy;
                        double* res = p < 0 ? res0 : res1;
                        for (int i = 0; i < n; i++) {
                            double u, w;
                            if (!ray_project(&r, mm[i].X, &u, &w)) u = mm[i].u + 50, w = mm[i].v;
                            res[2 * i] = u - mm[i].u, res[2 * i + 1] = w - mm[i].v;
                        }
                        if (p < 0) {
                            for (int i = 0; i < n; i++) {
                                double e = hypot(res0[2 * i], res0[2 * i + 1]);
                                cost0 += mm[i].w * (e <= huber ? e * e : 2 * huber * e - huber * huber);
                            }
                            continue;
                        }
                        for (int i = 0; i < 2 * n; i++) res1[i] = (res1[i] - res0[i]) / 1e-6;
                        // the column of parameter p (JtJ needs all of them: kept until the last)
                        memcpy(Jcol[p], res1, sizeof(double) * 2 * (size_t)n);
                        if (p == 6) {
                            for (int i = 0; i < n; i++) {
                                double e = hypot(res0[2 * i], res0[2 * i + 1]);
                                double rw = mm[i].w * (e <= huber ? 1.0 : huber / e);
                                for (int q2 = 0; q2 < 2; q2++)
                                    for (int a = 0; a < 7; a++) {
                                        g[a] += rw * Jcol[a][2 * i + q2] * res0[2 * i + q2];
                                        for (int b = 0; b < 7; b++) JtJ[a * 7 + b] += rw * Jcol[a][2 * i + q2] * Jcol[b][2 * i + q2];
                                    }
                            }
                        }
                    }
                }
                double A[49], d[7];
                memcpy(A, JtJ, sizeof A);
                for (int a = 0; a < 7; a++) A[a * 8] += 1e-3 * JtJ[a * 8] + 1e-12, d[a] = -g[a];
                if (!tk_cholesky_solve(A, d, 7)) break;
                double step_n = 0;
                for (int a = 0; a < 7; a++) params[a] += d[a], step_n += fabs(d[a]);
                (void)cost0;
                if (step_n < 1e-9) break;
            }
            free(mm);
            // the poses: the solve's, in the world
            double dR[9], R2[9], R2t[9];
            m3_from_rotvec(dv3(params[0], params[1], params[2]), dR);
            m3_mul(dR, Rs, R2);
            m3_transpose(R2, R2t);
            double s2 = exp(params[3]);
            memset(c->valid, 0, (size_t)nf);
            for (int k = 0; k < nf; k++) {
                if (!has[k]) continue;
                double* Rw = &c->Rf[(size_t)k * 9];
                m3_mul(&Rts[(size_t)k * 9], R2t, Rw);
                const double* C0 = &Cts[(size_t)k * 3];
                double C[3];
                for (int e = 0; e < 3; e++) C[e] = s2 * (R2[e * 3] * C0[0] + R2[e * 3 + 1] * C0[1] + R2[e * 3 + 2] * C0[2]) + params[4 + e];
                for (int e = 0; e < 3; e++) c->tf[(size_t)k * 3 + e] = -(Rw[e * 3] * C[0] + Rw[e * 3 + 1] * C[1] + Rw[e * 3 + 2] * C[2]);
                c->valid[k] = 1;
            }
            c->f = fts;
            c->scene_tracked = true;
        }
        free(keep), free(Rts), free(Cts), free(has);
    }
    scene_clear(s);
    free(s);
    return ok;
}

// --- The calibration ------------------------------------------------------------------------------------------------
// The matches of view q against the reference at every instant (q's left and right swapped where swq says).
static int build_corr(const double* obs, int nt, int ref, int q, const unsigned char* swq, Corr* cr) {
    int m = 0;
    for (int i = 0; i < nt; i++)
        for (int p = 0; p < MBD_CAL; p++) {
            const double* a = &obs[(((size_t)ref * nt + i) * MBD_CAL + p) * 3];
            const double* b = &obs[(((size_t)q * nt + i) * MBD_CAL + (swq[i] ? lr_mirror(p) : p)) * 3];
            if (a[2] <= 0 || b[2] <= 0) continue;
            cr[m].x1 = a[0], cr[m].y1 = a[1], cr[m].x2 = b[0], cr[m].y2 = b[1], cr[m].w = fmin(a[2], b[2]), cr[m].key = i * MBD_CAL + p;
            m++;
        }
    return m;
}

static double ba_rms(const TkProblem* P) {
    double e2 = 0;
    int n = 0;
    for (int k = 0; k < P->nobs; k++) {
        if (P->obs[k].w <= 0) continue;
        double e = tk_obs_error(P, &P->obs[k]);
        e2 += fmin(e * e, 1e4), n++;
    }
    return n ? sqrt(e2 / n) : 0;
}

// The focal lengths: the valley of the reprojection is long and flat when the actor is small in the frame (a longer
// lens farther away looks almost the same), and the adjustment stops early in it. Each camera's focal restarted a
// little longer and shorter (the whole adjustment rerun from there), kept where the reprojection ends lower.
static void ba_focal_restarts(TkProblem* P) {
    TkCam* cams0 = malloc(sizeof(TkCam) * (size_t)P->ncam);
    TkPoint* pts0 = malloc(sizeof(TkPoint) * (size_t)P->npt);
    TkCam* bc = malloc(sizeof(TkCam) * (size_t)P->ncam);
    TkPoint* bp = malloc(sizeof(TkPoint) * (size_t)P->npt);
    if (!cams0 || !pts0 || !bc || !bp) {
        free(cams0), free(pts0), free(bc), free(bp);
        return;
    }
    TkBaResult br;
    double best = ba_rms(P);
    static const double mult[2][4] = { { 0.80, 0.90, 1.12, 1.25 }, { 0.95, 0.975, 1.025, 1.05 } };
    for (int round = 0; round < 2; round++)
        for (int c = 0; c < P->ncam; c++) {
            memcpy(cams0, P->cams, sizeof(TkCam) * (size_t)P->ncam);
            memcpy(pts0, P->pts, sizeof(TkPoint) * (size_t)P->npt);
            bool better = false;
            for (int k = 0; k < 4; k++) {
                memcpy(P->cams, cams0, sizeof(TkCam) * (size_t)P->ncam);
                memcpy(P->pts, pts0, sizeof(TkPoint) * (size_t)P->npt);
                P->cams[c].f *= mult[round][k];
                tk_bundle_adjust(P, 40, NULL, &br);
                double r = ba_rms(P);
                if (r < best - 0.002) {
                    best = r, better = true;
                    memcpy(bc, P->cams, sizeof(TkCam) * (size_t)P->ncam);
                    memcpy(bp, P->pts, sizeof(TkPoint) * (size_t)P->npt);
                }
            }
            memcpy(P->cams, better ? bc : cams0, sizeof(TkCam) * (size_t)P->ncam);
            memcpy(P->pts, better ? bp : pts0, sizeof(TkPoint) * (size_t)P->npt);
        }
    free(cams0), free(pts0), free(bc), free(bp);
}

static int cmp_double(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y ? 1 : 0;
}
static double percentile(double* v, int n, double q) {
    if (n <= 0) return 0;
    qsort(v, (size_t)n, sizeof(double), cmp_double);
    int i = (int)(q * (n - 1) + 0.5);
    return v[i < 0 ? 0 : i >= n ? n - 1 : i];
}

bool mocap_calibrate(const MocapView* views, int n, const MocapCalibSettings* sp, MocapCamCalib* out, MocapCalibReport* rep) {
    MocapCalibReport lrep;
    if (!rep) rep = &lrep;
    memset(rep, 0, sizeof *rep);
    double t_start = tl_time_seconds();
    MocapCalibSettings s;
    if (sp) s = *sp;
    else mocap_calib_settings_default(&s);
    if (s.actor_height <= 0) s.actor_height = 1.75f;
    if (s.min_conf <= 0) s.min_conf = 0.45f;
    if (s.rate <= 0) s.rate = 15.0;
    rep->views = n;
    int fixed[16], nfix = 0;
    for (int i = 0; i < n && i < 16; i++) {
        double keep_f = s.known_focal ? out[i].f : 0.0;
        memset(&out[i], 0, sizeof out[i]);
        out[i].f = keep_f;
        out[i].cx = 0.5 * views[i].width, out[i].cy = 0.5 * views[i].height;
        if (!views[i].moving) fixed[nfix++] = i;
    }
    if (nfix < 2) {
        snprintf(rep->message, sizeof rep->message, "a calibração precisa de pelo menos 2 câmeras paradas (há %d)", nfix);
        return false;
    }
    // 1. the instants seen by every fixed camera, their points
    double t0 = -1e30, t1 = 1e30;
    for (int q = 0; q < nfix; q++) {
        double a, b;
        view_span(&views[fixed[q]], &a, &b);
        t0 = fmax(t0, a), t1 = fmin(t1, b);
    }
    int nt = (int)floor((t1 - t0) * s.rate) + 1;
    if (nt < 10) {
        snprintf(rep->message, sizeof rep->message, "as câmeras paradas se cruzam por pouco tempo (%.2f s)", t1 - t0);
        return false;
    }
    // obs[q][instant][point]: x y (centered pixels) conf
    double* obs = calloc((size_t)nfix * nt * MBD_CAL * 3, sizeof(double));
    if (!obs) return snprintf(rep->message, sizeof rep->message, "sem memória"), false;
#define OBS(q, i, p) (&obs[(((size_t)(q) * nt + (i)) * MBD_CAL + (p)) * 3])
    int count[16] = { 0 };
    for (int q = 0; q < nfix; q++) {
        const MocapView* v = &views[fixed[q]];
        for (int i = 0; i < nt; i++) {
            double tt = t0 + i / s.rate, fr = mocap_view_frame_at(v, tt);
            for (int p = 0; p < MBD_CAL; p++) {
                double u, w, c;
                if (!view_point(v, fr, p, s.min_conf, &u, &w, &c)) continue;
                double* o = OBS(q, i, p);
                o[0] = u - 0.5 * v->width, o[1] = w - 0.5 * v->height, o[2] = c;
                count[q]++;
            }
        }
    }
    int ref = 0;
    for (int q = 1; q < nfix; q++)
        if (count[q] > count[ref]) ref = q;
    // 2. each fixed camera against the reference
    PairFit pf[16];
    memset(pf, 0, sizeof pf);
    Corr* cr = malloc(sizeof(Corr) * (size_t)nt * MBD_CAL);
    int pair_n[16] = { 0 };
    Corr* pair_c[16] = { NULL };
    bool ok = cr != NULL;
    double fref_est[16];
    int nfest = 0;
    unsigned char* sw = calloc((size_t)nfix * nt, 1); // view q's left/right at instant i swapped against the reference's
    ok = ok && sw;
    for (int q = 0; ok && q < nfix; q++) {
        if (q == ref) continue;
        // both namings of the whole view's left and right (a camera behind the actor often gets them mirrored), the
        // better pair kept; then instant by instant the naming whose matches lie nearer that pose's epipolar lines
        PairFit best;
        memset(&best, 0, sizeof best);
        bool have = false;
        int best_mi = 0;
        double thr = 0.006 * 0.5 * (views[fixed[ref]].width + views[fixed[q]].width);
        double kf1 = s.known_focal ? out[fixed[ref]].f : 0, kf2 = s.known_focal ? out[fixed[q]].f : 0;
        for (int mi = 0; mi < 2; mi++) {
            memset(&sw[(size_t)q * nt], mi, (size_t)nt);
            int m = build_corr(obs, nt, ref, q, &sw[(size_t)q * nt], cr);
            PairFit t;
            memset(&t, 0, sizeof t);
            if (m < 30 || !pair_fit(cr, m, nt * MBD_CAL, views[fixed[ref]].width, views[fixed[q]].width, thr, kf1, kf2, &t)) continue;
            if (!have || t.score < best.score) {
                free(best.in);
                best = t, have = true, best_mi = mi;
            } else {
                free(t.in);
            }
        }
        if (!have) continue;
        double E[9], tx[9] = { 0, -best.t[2], best.t[1], best.t[2], 0, -best.t[0], -best.t[1], best.t[0], 0 };
        m3_mul(tx, best.R, E);
        int flipped = 0;
        for (int i = 0; i < nt; i++) {
            double as_is = 0, mir = 0;
            int cnt = 0;
            for (int l = 0; l < 11; l++)
                for (int side = 0; side < 2; side++) {
                    int pa = k_lr[l][side], pb = k_lr[l][1 - side];
                    const double* a = &obs[(((size_t)ref * nt + i) * MBD_CAL + pa) * 3];
                    const double* b0 = &obs[(((size_t)q * nt + i) * MBD_CAL + pa) * 3];
                    const double* b1 = &obs[(((size_t)q * nt + i) * MBD_CAL + pb) * 3];
                    if (a[2] <= 0 || b0[2] <= 0 || b1[2] <= 0) continue;
                    Corr c0 = { a[0], a[1], b0[0], b0[1], 1, 0 }, c1 = { a[0], a[1], b1[0], b1[1], 1, 0 };
                    as_is += fmin(sampson_px(E, &c0, best.f1, best.f2), 50), mir += fmin(sampson_px(E, &c1, best.f1, best.f2), 50);
                    cnt++;
                }
            sw[(size_t)q * nt + i] = (unsigned char)(cnt >= 6 ? mir < as_is : best_mi);
            flipped += sw[(size_t)q * nt + i];
        }
        free(best.in);
        int m = build_corr(obs, nt, ref, q, &sw[(size_t)q * nt], cr);
        if (m < 30 || !pair_fit(cr, m, nt * MBD_CAL, views[fixed[ref]].width, views[fixed[q]].width, thr, best.f1, best.f2, &pf[q])) continue;
        if (getenv("MBODY_DEBUG"))
            printf("      [par %s-%s] %d pares, %d dentro, focais %.1f %.1f, nota %.3f, %d de %d instantes com esquerda/direita trocadas\n",
                   views[fixed[ref]].name, views[fixed[q]].name, m, pf[q].inliers, pf[q].f1, pf[q].f2, pf[q].score, flipped, nt);
        // the view's points renamed where they came swapped (the bundle adjustment reads them so)
        for (int i = 0; i < nt; i++) {
            if (!sw[(size_t)q * nt + i]) continue;
            for (int l = 0; l < 11; l++) {
                double* a = &obs[(((size_t)q * nt + i) * MBD_CAL + k_lr[l][0]) * 3];
                double* b = &obs[(((size_t)q * nt + i) * MBD_CAL + k_lr[l][1]) * 3];
                for (int e = 0; e < 3; e++) {
                    double t2 = a[e];
                    a[e] = b[e], b[e] = t2;
                }
            }
        }
        pair_c[q] = malloc(sizeof(Corr) * (size_t)m);
        if (pair_c[q]) memcpy(pair_c[q], cr, sizeof(Corr) * (size_t)m), pair_n[q] = m;
        fref_est[nfest++] = pf[q].f1;
    }
    free(sw);
    free(cr);
    if (nfest < 1) {
        for (int q = 0; q < nfix; q++) free(pf[q].in), free(pair_c[q]);
        free(obs);
        snprintf(rep->message, sizeof rep->message, "nenhum par de câmeras se acertou pelo ator");
        return false;
    }
    double fref = percentile(fref_est, nfest, 0.5);
    // 3. one scale: the pair with the most inliers is the unit; the others by the depths of the points both triangulate
    int unit = -1;
    for (int q = 0; q < nfix; q++)
        if (pair_c[q] && (unit < 0 || pf[q].inliers > pf[unit].inliers)) unit = q;
    double* depth_unit = calloc((size_t)nt * MBD_CAL, sizeof(double));
    for (int pass = 0; depth_unit && pass < 2; pass++)
        for (int q = 0; q < nfix; q++) {
            if (!pair_c[q] || (pass == 0) != (q == unit)) continue;
            Ray rays[2];
            memset(rays, 0, sizeof rays);
            m3_identity(rays[0].R);
            memcpy(rays[1].R, pf[q].R, sizeof rays[1].R);
            memcpy(rays[1].t, pf[q].t, sizeof rays[1].t);
            rays[0].f = fref, rays[1].f = pf[q].f2, rays[0].w = rays[1].w = 1;
            double* ratio = malloc(sizeof(double) * (size_t)pair_n[q]);
            int nr = 0;
            for (int k = 0; ratio && k < pair_n[q]; k++) {
                if (!pf[q].in[k]) continue;
                const Corr* c = &pair_c[q][k];
                rays[0].u = c->x1, rays[0].v = c->y1, rays[1].u = c->x2, rays[1].v = c->y2;
                int pr[2] = { 0, 1 };
                double X[3];
                if (!tri_rays(rays, pr, 2, X)) continue;
                double d = sqrt(X[0] * X[0] + X[1] * X[1] + X[2] * X[2]);
                if (q == unit) depth_unit[c->key] = d;
                else if (depth_unit[c->key] > 0) ratio[nr++] = depth_unit[c->key] / d;
            }
            double sc = q == unit ? 1.0 : (nr >= 10 ? percentile(ratio, nr, 0.5) : 0.0);
            if (getenv("MBODY_DEBUG")) printf("      [escala %s] %d pontos em comum, %.3f\n", views[fixed[q]].name, nr, sc);
            free(ratio);
            if (sc <= 0) {
                free(pair_c[q]);
                pair_c[q] = NULL;
                continue;
            }
            for (int e = 0; e < 3; e++) pf[q].t[e] *= sc;
        }
    free(depth_unit);
    // 4. the bundle adjustment: every fixed camera (the reference fixed), every point of every instant
    TkProblem P;
    memset(&P, 0, sizeof P);
    P.per_cam_focal = true;
    P.refine_cam_focal = !s.known_focal;
    P.huber = 0.005 * views[fixed[ref]].width;
    P.cams = calloc((size_t)nfix, sizeof(TkCam));
    P.pts = calloc((size_t)nt * MBD_CAL, sizeof(TkPoint));
    P.obs = calloc((size_t)nt * MBD_CAL * nfix, sizeof(TkObs));
    int* pt_key = calloc((size_t)nt * MBD_CAL, sizeof(int));
    int cam_of[16];
    ok = P.cams && P.pts && P.obs && pt_key;
    for (int q = 0; ok && q < nfix; q++) {
        cam_of[q] = -1;
        if (q != ref && !pair_c[q]) continue;
        TkCam* c = &P.cams[P.ncam];
        if (q == ref) m3_identity(c->R), c->t = dv3(0, 0, 0), c->fixed = true, c->f = fref;
        else memcpy(c->R, pf[q].R, sizeof c->R), c->t = dv3(pf[q].t[0], pf[q].t[1], pf[q].t[2]), c->f = pf[q].f2;
        cam_of[q] = P.ncam++;
    }
    for (int i = 0; ok && i < nt; i++)
        for (int p = 0; p < MBD_CAL; p++) {
            Ray rays[16];
            int qs[16], m = 0;
            for (int q = 0; q < nfix; q++) {
                const double* o = OBS(q, i, p);
                if (cam_of[q] < 0 || o[2] <= 0) continue;
                const TkCam* c = &P.cams[cam_of[q]];
                Ray* r = &rays[m];
                memcpy(r->R, c->R, sizeof r->R);
                r->t[0] = c->t.x, r->t[1] = c->t.y, r->t[2] = c->t.z;
                r->f = c->f, r->cx = r->cy = 0, r->u = o[0], r->v = o[1], r->w = o[2];
                qs[m++] = q;
            }
            if (m < 2) continue;
            double X[3], rms, thr[16];
            for (int k = 0; k < m; k++) thr[k] = 4.0 * P.huber;
            int inl[16];
            int nin = tri_robust(rays, m, thr, X, inl, &rms);
            if (nin < 2) continue;
            int pi = P.npt++;
            P.pts[pi].X = dv3(X[0], X[1], X[2]);
            pt_key[pi] = i * MBD_CAL + p;
            for (int k = 0; k < m; k++) {
                TkObs* ob = &P.obs[P.nobs++];
                ob->cam = cam_of[qs[k]], ob->pt = pi, ob->u = rays[k].u, ob->v = rays[k].v, ob->w = rays[k].w;
            }
        }
    TkBaResult br;
    memset(&br, 0, sizeof br);
    if (ok && P.npt >= 20) {
        tk_bundle_adjust(&P, 80, NULL, &br);
        int outl = 0;
        for (int k = 0; k < P.nobs; k++)
            if (tk_obs_error(&P, &P.obs[k]) > 4.0 * P.huber) P.obs[k].w = 0, outl++;
        tk_bundle_adjust(&P, 80, NULL, &br);
        if (!s.known_focal) ba_focal_restarts(&P);
        double e2 = 0;
        int ne = 0;
        for (int k = 0; k < P.nobs; k++) {
            if (P.obs[k].w <= 0) continue;
            double e = tk_obs_error(&P, &P.obs[k]);
            e2 += e * e, ne++;
        }
        rep->rms_px = ne ? (float)sqrt(e2 / ne) : 0;
        rep->outliers = outl, rep->points = P.npt, rep->observations = P.nobs;
    } else {
        ok = false;
        snprintf(rep->message, sizeof rep->message, "poucos pontos do ator vistos por duas câmeras");
    }
    // 5. the world: floor, up, scale, origin
    double up0[3] = { 0, 0, 0 };
    if (ok) {
        // the reconstruction's points by instant and point
        double* X = calloc((size_t)nt * MBD_CAL * 4, sizeof(double)); // x y z has
        for (int k = 0; X && k < P.npt; k++) {
            double* d = &X[(size_t)pt_key[k] * 4];
            d[0] = P.pts[k].X.x, d[1] = P.pts[k].X.y, d[2] = P.pts[k].X.z, d[3] = 1;
        }
#define XP(i, p) (&X[((size_t)(i) * MBD_CAL + (p)) * 4])
        int n_ank = 0;
        for (int i = 0; X && i < nt; i++) {
            const double *ls = XP(i, 5), *rs = XP(i, 6), *la = XP(i, 15), *ra = XP(i, 16);
            if (!ls[3] || !rs[3] || !la[3] || !ra[3]) continue;
            double d[3], l = 0;
            for (int e = 0; e < 3; e++) d[e] = 0.5 * (ls[e] + rs[e]) - 0.5 * (la[e] + ra[e]), l += d[e] * d[e];
            l = sqrt(l);
            for (int e = 0; e < 3; e++) up0[e] += d[e] / l;
            n_ank++;
        }
        if (n_ank < 20) up0[0] = up0[1] = up0[2] = 0; // a few ankles (guessed at a frame's edge): not the up
        double lu = sqrt(up0[0] * up0[0] + up0[1] * up0[1] + up0[2] * up0[2]);
        // no ankle seen by two cameras (a webcam that shows the actor from the waist up beside a phone that shows the
        // whole body): the up from the shoulders over the hips, the floor from the hips' height standing (below)
        bool by_hips = false;
        if (X && lu <= 1e-9) {
            for (int i = 0; i < nt; i++) {
                const double *ls = XP(i, 5), *rs = XP(i, 6), *lh = XP(i, 11), *rh = XP(i, 12);
                if (!ls[3] || !rs[3] || !lh[3] || !rh[3]) continue;
                double d[3], l = 0;
                for (int e = 0; e < 3; e++) d[e] = 0.5 * (ls[e] + rs[e]) - 0.5 * (lh[e] + rh[e]), l += d[e] * d[e];
                l = sqrt(l);
                for (int e = 0; l > 0 && e < 3; e++) up0[e] += d[e] / l;
            }
            lu = sqrt(up0[0] * up0[0] + up0[1] * up0[1] + up0[2] * up0[2]);
            by_hips = lu > 1e-9;
            // the cameras' right axes are level (a phone or a webcam is not held rolled; it may tilt up or down): two of
            // them looking from different sides span the floor, and the up is across both (a person's lean and the
            // hips guessed at a frame's edge tilted the up 20 degrees)
            double best = 0, cu[3] = { 0, 0, 0 };
            for (int qa = 0; by_hips && qa < nfix; qa++)
                for (int qb = qa + 1; qb < nfix; qb++) {
                    if (cam_of[qa] < 0 || cam_of[qb] < 0) continue;
                    const double *ra = P.cams[cam_of[qa]].R, *rb = P.cams[cam_of[qb]].R; // row 0: the camera's x in the world
                    double c[3] = { ra[1] * rb[2] - ra[2] * rb[1], ra[2] * rb[0] - ra[0] * rb[2], ra[0] * rb[1] - ra[1] * rb[0] };
                    double l = sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
                    if (l > best) best = l, cu[0] = c[0] / l, cu[1] = c[1] / l, cu[2] = c[2] / l;
                }
            if (getenv("TLENDER_CALIB_DEBUG") && by_hips)
                fprintf(stderr, "  [calib] eixos das cameras: %.3f, contra o do corpo %.3f%c", best,
                        best > 0 ? fabs(cu[0] * up0[0] + cu[1] * up0[1] + cu[2] * up0[2]) / lu : 0, 10);
            if (best > 0.5) { // at least 30 degrees between the two views
                double d = cu[0] * up0[0] + cu[1] * up0[1] + cu[2] * up0[2];
                if (d < 0) cu[0] = -cu[0], cu[1] = -cu[1], cu[2] = -cu[2], d = -d;
                if (d / lu > 0.7) up0[0] = cu[0] * lu, up0[1] = cu[1] * lu, up0[2] = cu[2] * lu; // within 45 degrees of the body's
            }
        }
        ok = X && lu > 1e-9;
        if (ok)
            for (int e = 0; e < 3; e++) up0[e] /= lu;
        // body size (shoulders over ankles) in the reconstruction's units
        double* tmp = ok ? malloc(sizeof(double) * (size_t)nt * 8) : NULL;
        int nb = 0;
        for (int i = 0; tmp && i < nt; i++) {
            const double *ls = XP(i, 5), *rs = XP(i, 6), *la = XP(i, 15), *ra = XP(i, 16);
            if (!ls[3] || !rs[3] || !la[3] || !ra[3]) continue;
            double d = 0;
            for (int e = 0; e < 3; e++) d += (0.5 * (ls[e] + rs[e] - la[e] - ra[e])) * up0[e];
            tmp[nb++] = d;
        }
        if (tmp && by_hips) // the shoulders over the hips (0.288 of the stature) for the shoulders over the ankles (0.743)
            for (int i = 0; i < nt; i++) {
                const double *ls = XP(i, 5), *rs = XP(i, 6), *lh = XP(i, 11), *rh = XP(i, 12);
                if (!ls[3] || !rs[3] || !lh[3] || !rh[3]) continue;
                double d = 0;
                for (int e = 0; e < 3; e++) d += (0.5 * (ls[e] + rs[e] - lh[e] - rh[e])) * up0[e];
                tmp[nb++] = d * (0.743 / 0.288);
            }
        double body = nb ? percentile(tmp, nb, 0.5) : 0; // ~1.30 m for 1.75 m
        ok = ok && body > 0;
        // the floor: the feet's lowest points, a plane through them
        double n[3] = { up0[0], up0[1], up0[2] }, cpt[3] = { 0, 0, 0 };
        int nfp = 0;
        double* fp = ok ? malloc(sizeof(double) * (size_t)nt * 6 * 3) : NULL;
        for (int i = 0; fp && i < nt; i++)
            for (int p = 17; p <= 22; p++) {
                const double* x = XP(i, p);
                if (!x[3]) continue;
                memcpy(&fp[nfp * 3], x, 3 * sizeof(double));
                nfp++;
            }
        if (getenv("TLENDER_CALIB_DEBUG"))
            fprintf(stderr, "  [calib] instantes %d, pontos %d, tornozelos %d, de pé pelo %s, corpo %.3f (%d), pés %d, ok %d%c", nt,
                    P.npt, n_ank, by_hips ? "quadril" : "tornozelo", body, nb, nfp, ok, 10);
        if (getenv("TLENDER_CALIB_DEBUG") && X) {
            fprintf(stderr, "  [calib] por ponto:");
            for (int p = 0; p < MBD_CAL; p++) {
                int c = 0;
                for (int i = 0; i < nt; i++) c += XP(i, p)[3] != 0;
                fprintf(stderr, " %d:%d", p, c);
            }
            fputc(10, stderr);
        }
        if (fp && nfp >= 20) {
            for (int it = 0; it < 4; it++) {
                double* h = malloc(sizeof(double) * (size_t)nfp);
                if (!h) break;
                for (int k = 0; k < nfp; k++) h[k] = fp[k * 3] * n[0] + fp[k * 3 + 1] * n[1] + fp[k * 3 + 2] * n[2];
                double* hs = malloc(sizeof(double) * (size_t)nfp);
                if (!hs) {
                    free(h);
                    break;
                }
                memcpy(hs, h, sizeof(double) * (size_t)nfp);
                double base = percentile(hs, nfp, 0.08);
                free(hs);
                double band = (it == 0 ? 0.05 : 0.025) * body / 1.30;
                double C[9] = { 0 }, mean[3] = { 0 };
                int m = 0;
                for (int k = 0; k < nfp; k++)
                    if (h[k] < base + band) m++, mean[0] += fp[k * 3], mean[1] += fp[k * 3 + 1], mean[2] += fp[k * 3 + 2];
                if (m < 10) {
                    free(h);
                    break;
                }
                for (int e = 0; e < 3; e++) mean[e] /= m;
                for (int k = 0; k < nfp; k++) {
                    if (h[k] >= base + band) continue;
                    double d[3] = { fp[k * 3] - mean[0], fp[k * 3 + 1] - mean[1], fp[k * 3 + 2] - mean[2] };
                    for (int a = 0; a < 3; a++)
                        for (int b = 0; b < 3; b++) C[a * 3 + b] += d[a] * d[b];
                }
                free(h);
                double w[3], V[9];
                tk_eigen_sym(C, 3, w, V);
                double nn[3] = { V[0], V[3], V[6] };
                if (nn[0] * up0[0] + nn[1] * up0[1] + nn[2] * up0[2] < 0)
                    for (int e = 0; e < 3; e++) nn[e] = -nn[e];
                double cosang = nn[0] * up0[0] + nn[1] * up0[1] + nn[2] * up0[2];
                if (cosang > cos(20.0 * M_PI / 180.0)) memcpy(n, nn, sizeof nn); // else: keep the actor's up
                memcpy(cpt, mean, sizeof mean);
            }
            rep->floor_tilt_deg = (float)(acos(fmin(1.0, n[0] * up0[0] + n[1] * up0[1] + n[2] * up0[2])) * 180.0 / M_PI);
        } else if (ok) { // the floor under the hips: their height standing (the 85th percentile) is 0.713 of the body
            double* hh = malloc(sizeof(double) * (size_t)(nt > 0 ? nt : 1));
            int nh = 0, last = -1;
            for (int i = 0; hh && i < nt; i++) {
                const double *lh = XP(i, 11), *rh = XP(i, 12);
                if (!lh[3] || !rh[3]) continue;
                double h = 0;
                for (int e = 0; e < 3; e++) h += 0.5 * (lh[e] + rh[e]) * n[e];
                hh[nh++] = h, last = i;
            }
            if (nh >= 10) {
                double stand = percentile(hh, nh, 0.85), floor_h = stand - 0.713 * body;
                const double *lh = XP(last, 11), *rh = XP(last, 12);
                double hm[3] = { 0.5 * (lh[0] + rh[0]), 0.5 * (lh[1] + rh[1]), 0.5 * (lh[2] + rh[2]) };
                double h = hm[0] * n[0] + hm[1] * n[1] + hm[2] * n[2];
                for (int e = 0; e < 3; e++) cpt[e] = hm[e] - (h - floor_h) * n[e];
                rep->floor_by_hips = true;
            } else {
                ok = false;
                snprintf(rep->message, sizeof rep->message, "os pés não foram vistos o bastante para achar o chão");
            }
            free(hh);
        } else {
            snprintf(rep->message, sizeof rep->message, "os pés não foram vistos o bastante para achar o chão");
        }
        free(fp);
        // the scale: the eyes' height standing (90th percentile above the floor) is 0.936 of the stature; the feet's
        // points sit ~2 cm above the floor
        double scale = 1;
        if (ok) {
            int ne = 0;
            for (int i = 0; i < nt; i++) {
                const double *le = XP(i, 1), *re = XP(i, 2);
                if (!le[3] || !re[3]) continue;
                double h = 0;
                for (int e = 0; e < 3; e++) h += (0.5 * (le[e] + re[e]) - cpt[e]) * n[e];
                tmp[ne++] = h;
            }
            double eye = ne >= 5 ? percentile(tmp, ne, 0.9) : 0;
            ok = eye > 0;
            if (ok) scale = (0.936 * s.actor_height - 0.02) / eye;
            else snprintf(rep->message, sizeof rep->message, "os olhos do ator não foram vistos para medir a altura");
        }
        // the frame: Z = the floor's normal, X = the reference camera's right on the floor, the origin under the hips
        if (ok) {
            double Xa[3] = { 1, 0, 0 }, dn = n[0];
            for (int e = 0; e < 3; e++) Xa[e] -= dn * n[e];
            double lx = sqrt(Xa[0] * Xa[0] + Xa[1] * Xa[1] + Xa[2] * Xa[2]);
            for (int e = 0; e < 3; e++) Xa[e] /= lx;
            double Ya[3] = { n[1] * Xa[2] - n[2] * Xa[1], n[2] * Xa[0] - n[0] * Xa[2], n[0] * Xa[1] - n[1] * Xa[0] };
            double Rw[9] = { Xa[0], Xa[1], Xa[2], Ya[0], Ya[1], Ya[2], n[0], n[1], n[2] };
            double o[3];
            memcpy(o, cpt, sizeof o);
            for (int e = 0; e < 3; e++) o[e] -= (0.02 / scale) * n[e]; // the floor under the feet's points
            for (int i = 0; i < nt; i++) {
                const double *lh = XP(i, 11), *rh = XP(i, 12);
                if (!lh[3] || !rh[3]) continue;
                double hm[3] = { 0.5 * (lh[0] + rh[0]), 0.5 * (lh[1] + rh[1]), 0.5 * (lh[2] + rh[2]) };
                double hh = (hm[0] - o[0]) * n[0] + (hm[1] - o[1]) * n[1] + (hm[2] - o[2]) * n[2];
                for (int e = 0; e < 3; e++) o[e] = hm[e] - hh * n[e];
                break;
            }
            double Rwt[9];
            m3_transpose(Rw, Rwt);
            for (int q = 0; q < nfix; q++) {
                if (cam_of[q] < 0) continue;
                const TkCam* c = &P.cams[cam_of[q]];
                MocapCamCalib* oc = &out[fixed[q]];
                m3_mul(c->R, Rwt, oc->R);
                double Ro[3];
                for (int e = 0; e < 3; e++) Ro[e] = c->R[e * 3] * o[0] + c->R[e * 3 + 1] * o[1] + c->R[e * 3 + 2] * o[2];
                oc->t[0] = scale * (Ro[0] + c->t.x), oc->t[1] = scale * (Ro[1] + c->t.y), oc->t[2] = scale * (Ro[2] + c->t.z);
                oc->f = c->f;
                oc->ok = true;
                rep->views_ok++;
            }
            rep->scale = (float)scale;
        }
        free(tmp);
        free(X);
#undef XP
    }
    // the reprojection error per fixed camera
    free(P.cams), free(P.pts), free(P.obs), free(pt_key);
    for (int q = 0; q < nfix; q++) free(pf[q].in), free(pair_c[q]);
    free(obs);
#undef OBS
    (void)fref;
    // 6. the moving cameras: by the actor triangulated from the fixed ones, then by the scene
    if (ok) {
        bool use[16] = { false };
        for (int q = 0; q < nfix; q++) use[fixed[q]] = out[fixed[q]].ok;
        MocapTriSettings ts;
        mocap_tri_settings_default(&ts);
        ts.rate = 60.0;
        MocapTri3D T;
        bool have_t = false;
        for (int i = 0; i < n; i++) {
            if (!views[i].moving) continue;
            if (!have_t) have_t = triangulate_views(views, out, n, use, &ts, &T);
            if (!have_t) break;
            if (!calib_moving_pnp(&views[i], &T, s.min_conf, &out[i])) continue;
            out[i].rms_px = (float)moving_rms(&views[i], &T, s.min_conf, &out[i]);
            if (s.scene_tracking && views[i].video && views[i].video[0]) {
                char msg[256] = "";
                MocapCamCalib keep = out[i];
                keep.mirror = NULL; // shared with out[i]: not freed with the copy
                // a copy of the actor's poses: the scene's tracking replaces them only when it reprojects the actor better
                keep.Rf = malloc(sizeof(double) * (size_t)keep.frames * 9);
                keep.tf = malloc(sizeof(double) * (size_t)keep.frames * 3);
                keep.valid = malloc((size_t)keep.frames);
                if (keep.Rf && keep.tf && keep.valid) {
                    memcpy(keep.Rf, out[i].Rf, sizeof(double) * (size_t)keep.frames * 9);
                    memcpy(keep.tf, out[i].tf, sizeof(double) * (size_t)keep.frames * 3);
                    memcpy(keep.valid, out[i].valid, (size_t)keep.frames);
                    bool scene = calib_moving_scene(&views[i], &T, s.min_conf, s.known_focal, &out[i], msg, sizeof msg);
                    double rs = scene ? moving_rms(&views[i], &T, s.min_conf, &out[i]) : 1e9;
                    // the scene's poses are one rigid path (the actor's are free per frame and fit its points closer even
                    // with a wrong lens): kept unless they put the actor much farther
                    if (!scene || rs > 1.6 * out[i].rms_px + 0.5) { // back to the actor's poses
                        memcpy(out[i].Rf, keep.Rf, sizeof(double) * (size_t)keep.frames * 9);
                        memcpy(out[i].tf, keep.tf, sizeof(double) * (size_t)keep.frames * 3);
                        memcpy(out[i].valid, keep.valid, (size_t)keep.frames);
                        out[i].f = keep.f;
                        out[i].scene_tracked = false;
                        if (scene) {
                            size_t l = strlen(msg);
                            snprintf(msg + l, sizeof msg - l, " (o ator reprojeta melhor sem ela: %.2f contra %.2f px)", out[i].rms_px, rs);
                        }
                    } else {
                        out[i].rms_px = (float)rs;
                    }
                }
                mocap_cam_calib_free(&keep);
                snprintf(rep->message, sizeof rep->message, "%s", msg);
            }
            rep->views_ok++;
        }
        if (have_t) mocap_tri_free(&T);
    }
    rep->seconds = tl_time_seconds() - t_start;
    if (ok && !rep->message[0]) snprintf(rep->message, sizeof rep->message, "%d de %d câmeras", rep->views_ok, n);
    return ok;
}

// --- The bench's joints ---------------------------------------------------------------------------------------------
void mocap_body_joints(const float* pts, float height, float* joints, float* conf) {
    for (int j = 0; j < MBJ_COUNT; j++) {
        joints[j * 3] = joints[j * 3 + 1] = joints[j * 3 + 2] = 0.0f;
        conf[j] = 0.0f;
    }
    float s = (height > 0 ? height : 1.75f) / 1.75f;
#define PT(p) (&pts[(p) * 4])
#define SET(j, p) (joints[(j) * 3] = PT(p)[0], joints[(j) * 3 + 1] = PT(p)[1], joints[(j) * 3 + 2] = PT(p)[2], conf[j] = PT(p)[3])
    SET(MBJ_L_UPPER_ARM, 5), SET(MBJ_R_UPPER_ARM, 6), SET(MBJ_L_LOWER_ARM, 7), SET(MBJ_R_LOWER_ARM, 8);
    SET(MBJ_L_HAND, 9), SET(MBJ_R_HAND, 10), SET(MBJ_L_UPPER_LEG, 11), SET(MBJ_R_UPPER_LEG, 12);
    SET(MBJ_L_LOWER_LEG, 13), SET(MBJ_R_LOWER_LEG, 14), SET(MBJ_L_FOOT, 15), SET(MBJ_R_FOOT, 16);
    SET(MBJ_L_HAND_TIP, 103), SET(MBJ_R_HAND_TIP, 124);
    // the toes' tips: between the big and the small toe
    for (int side = 0; side < 2; side++) {
        int a = side ? 20 : 17, b = side ? 21 : 18, j = side ? MBJ_R_TOE_TIP : MBJ_L_TOE_TIP;
        if (PT(a)[3] <= 0 || PT(b)[3] <= 0) continue;
        for (int e = 0; e < 3; e++) joints[j * 3 + e] = 0.5f * (PT(a)[e] + PT(b)[e]);
        conf[j] = fminf(PT(a)[3], PT(b)[3]);
    }
    // the head: the ears give its center and its sideways axis, the nose its front; the head's joint (the top of the
    // neck) 8 cm below the ears' line and its top 12.5 cm above, for a stature of 1.75 m
    const float *le = PT(3), *re = PT(4), *no = PT(0);
    if (le[3] > 0 && re[3] > 0 && no[3] > 0) {
        float mid[3], X[3], F[3], U[3];
        for (int e = 0; e < 3; e++) mid[e] = 0.5f * (le[e] + re[e]), X[e] = le[e] - re[e], F[e] = no[e] - mid[e];
        float lx = sqrtf(X[0] * X[0] + X[1] * X[1] + X[2] * X[2]);
        if (lx > 1e-4f) {
            for (int e = 0; e < 3; e++) X[e] /= lx;
            float d = F[0] * X[0] + F[1] * X[1] + F[2] * X[2];
            for (int e = 0; e < 3; e++) F[e] -= d * X[e];
            float lf = sqrtf(F[0] * F[0] + F[1] * F[1] + F[2] * F[2]);
            if (lf > 1e-4f) {
                for (int e = 0; e < 3; e++) F[e] /= lf;
                U[0] = F[1] * X[2] - F[2] * X[1], U[1] = F[2] * X[0] - F[0] * X[2], U[2] = F[0] * X[1] - F[1] * X[0];
                float c = fminf(fminf(le[3], re[3]), no[3]);
                for (int e = 0; e < 3; e++) {
                    joints[MBJ_HEAD * 3 + e] = mid[e] - 0.080f * s * U[e];
                    joints[MBJ_HEAD_TOP * 3 + e] = mid[e] + 0.125f * s * U[e];
                }
                conf[MBJ_HEAD] = conf[MBJ_HEAD_TOP] = 0.8f * c;
            }
        }
    }
#undef SET
#undef PT
}

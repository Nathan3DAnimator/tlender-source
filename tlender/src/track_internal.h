// Inside the camera solver (track_solve.c, track_ba.c, track_geom.c): small dense linear algebra, the projection
// model and the bundle adjustment problem.
#pragma once
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// --- 3-vectors and 3x3 matrices (row-major, double) ----------------------------------------------------------------
typedef struct dvec3 { double x, y, z; } dvec3;
static inline dvec3 dv3(double x, double y, double z) { dvec3 r = { x, y, z }; return r; }
static inline dvec3 dv3_add(dvec3 a, dvec3 b) { return dv3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline dvec3 dv3_sub(dvec3 a, dvec3 b) { return dv3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline dvec3 dv3_scale(dvec3 a, double s) { return dv3(a.x * s, a.y * s, a.z * s); }
static inline double dv3_dot(dvec3 a, dvec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline dvec3 dv3_cross(dvec3 a, dvec3 b) {
    return dv3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static inline double dv3_len(dvec3 a) { return sqrt(dv3_dot(a, a)); }
static inline dvec3 dv3_norm(dvec3 a) {
    double l = dv3_len(a);
    return l > 1e-300 ? dv3_scale(a, 1.0 / l) : a;
}
static inline dvec3 m3_mul_v(const double* m, dvec3 v) {
    return dv3(m[0] * v.x + m[1] * v.y + m[2] * v.z, m[3] * v.x + m[4] * v.y + m[5] * v.z,
               m[6] * v.x + m[7] * v.y + m[8] * v.z);
}
static inline dvec3 m3t_mul_v(const double* m, dvec3 v) { // m^T v
    return dv3(m[0] * v.x + m[3] * v.y + m[6] * v.z, m[1] * v.x + m[4] * v.y + m[7] * v.z,
               m[2] * v.x + m[5] * v.y + m[8] * v.z);
}
static inline void m3_mul(const double* a, const double* b, double* r) {
    double t[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) t[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] + a[i * 3 + 2] * b[6 + j];
    memcpy(r, t, sizeof t);
}
static inline void m3_transpose(const double* a, double* r) {
    double t[9] = { a[0], a[3], a[6], a[1], a[4], a[7], a[2], a[5], a[8] };
    memcpy(r, t, sizeof t);
}
static inline void m3_identity(double* r) {
    memset(r, 0, sizeof(double) * 9);
    r[0] = r[4] = r[8] = 1;
}
static inline double m3_det(const double* m) {
    return m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
}
// Rodrigues: exp of a rotation vector
static inline void m3_from_rotvec(dvec3 w, double* R) {
    double th = dv3_len(w);
    if (th < 1e-12) {
        m3_identity(R);
        R[1] = -w.z, R[2] = w.y, R[3] = w.z, R[5] = -w.x, R[6] = -w.y, R[7] = w.x;
        return;
    }
    dvec3 k = dv3_scale(w, 1.0 / th);
    double c = cos(th), s = sin(th), v = 1 - c;
    R[0] = c + k.x * k.x * v, R[1] = k.x * k.y * v - k.z * s, R[2] = k.x * k.z * v + k.y * s;
    R[3] = k.y * k.x * v + k.z * s, R[4] = c + k.y * k.y * v, R[5] = k.y * k.z * v - k.x * s;
    R[6] = k.z * k.x * v - k.y * s, R[7] = k.z * k.y * v + k.x * s, R[8] = c + k.z * k.z * v;
}

// Symmetric eigen decomposition (cyclic Jacobi) of an n x n matrix (n <= 16): eigenvalues ascending in w, vectors in
// the columns of V (row-major n x n). A is destroyed.
void tk_eigen_sym(double* A, int n, double* w, double* V);
// SVD of a 3x3 matrix: A = U diag(s) V^T, s descending.
void tk_svd3(const double* A, double* U, double* s, double* V);
// Nearest rotation (polar factor with det +1).
void tk_orthonormalize(const double* M, double* R);
// Cholesky solve of a symmetric positive definite n x n system (row-major, destroyed); false when not definite.
bool tk_cholesky_solve(double* A, double* b, int n);
// Inverts a symmetric positive definite n x n matrix in place (n <= 8); false when not definite.
bool tk_spd_inverse(double* A, int n);

// --- The lens model of the solver (Brown: radial k1 k2 k3, tangential p1 p2; Polynomial = Brown with p 0) -------------
enum { TKI_F = 0, TKI_CX, TKI_CY, TKI_K1, TKI_K2, TKI_K3, TKI_P1, TKI_P2, TKI_COUNT };
typedef struct TkIntrinsics {
    double v[TKI_COUNT];
} TkIntrinsics;

// A projection with what its Jacobians need: the pixel, the undistorted (xn, yn) and distorted (xd, yd) normalized
// coordinates, r2, and (jac) d(u, v) / d Xc as a 2 x 3 row-major D.
typedef struct TkProj {
    double u, v, xn, yn, r2, xd, yd;
    double D[6];
} TkProj;
// f: the focal to use (K's, or a camera's own). False behind the camera. The model is the clip's Brown one
// (movieclip.c distort_norm), the RealScan's: xd = x rad + 2 p1 x y + p2 (r2 + 2 x^2), yd = y rad + p1 (r2 + 2 y^2) + 2 p2 x y.
static inline bool tk_project_full(const TkIntrinsics* K, double f, dvec3 Xc, bool jac, TkProj* o) {
    if (Xc.z <= 1e-9) return false;
    const double* k = K->v;
    double iz = 1.0 / Xc.z, x = Xc.x * iz, y = Xc.y * iz;
    double r2 = x * x + y * y;
    double rad = 1 + k[TKI_K1] * r2 + k[TKI_K2] * r2 * r2 + k[TKI_K3] * r2 * r2 * r2;
    double p1 = k[TKI_P1], p2 = k[TKI_P2];
    o->xn = x, o->yn = y, o->r2 = r2;
    o->xd = x * rad + 2 * p1 * x * y + p2 * (r2 + 2 * x * x);
    o->yd = y * rad + p1 * (r2 + 2 * y * y) + 2 * p2 * x * y;
    o->u = f * o->xd + k[TKI_CX];
    o->v = f * o->yd + k[TKI_CY];
    if (jac) {
        double dr = k[TKI_K1] + 2 * k[TKI_K2] * r2 + 3 * k[TKI_K3] * r2 * r2; // d rad / d r2
        double a00 = rad + 2 * x * x * dr + 2 * p1 * y + 6 * p2 * x;
        double a01 = 2 * x * y * dr + 2 * p1 * x + 2 * p2 * y;
        double a10 = a01;
        double a11 = rad + 2 * y * y * dr + 6 * p1 * y + 2 * p2 * x;
        // d(x, y) / d Xc = [[iz, 0, -x iz], [0, iz, -y iz]]
        o->D[0] = f * a00 * iz, o->D[1] = f * a01 * iz, o->D[2] = -f * (a00 * x + a01 * y) * iz;
        o->D[3] = f * a10 * iz, o->D[4] = f * a11 * iz, o->D[5] = -f * (a10 * x + a11 * y) * iz;
    }
    return true;
}
// d(u, v) / d K.v[idx] of a projection (f: the focal used).
static inline void tk_intrinsic_jac(const TkProj* o, double f, int idx, double* du, double* dv) {
    double x = o->xn, y = o->yn, r2 = o->r2;
    *du = *dv = 0;
    switch (idx) {
    case TKI_F: *du = o->xd, *dv = o->yd; break;
    case TKI_CX: *du = 1; break;
    case TKI_CY: *dv = 1; break;
    case TKI_K1: *du = f * x * r2, *dv = f * y * r2; break;
    case TKI_K2: *du = f * x * r2 * r2, *dv = f * y * r2 * r2; break;
    case TKI_K3: *du = f * x * r2 * r2 * r2, *dv = f * y * r2 * r2 * r2; break;
    case TKI_P1: *du = f * 2 * x * y, *dv = f * (r2 + 2 * y * y); break;
    case TKI_P2: *du = f * (r2 + 2 * x * x), *dv = f * 2 * x * y; break;
    }
}
// Projects a camera-frame point; false behind the camera.
static inline bool tk_project(const TkIntrinsics* K, dvec3 Xc, double* u, double* v) {
    TkProj o;
    if (!tk_project_full(K, K->v[TKI_F], Xc, false, &o)) return false;
    *u = o.u, *v = o.v;
    return true;
}
// Undistorted normalized coordinates of a pixel (Newton on the radial factor; on the whole model with p1 p2).
void tk_unproject(const TkIntrinsics* K, double u, double v, double* xn, double* yn);

// --- Rolling shutter (B1, the RealScan's model: core/rs_solve.c) -----------------------------------------------------
// A frame's pose is the one of its middle sensor line; a line read tau (frames) after it sees the camera at
// R(tau) = Exp(w tau) R, C(tau) = C + vel tau, so x = Exp(w tau) (R (X - vel tau) + t). w and vel are the frame's
// rotation rate (left, world -> camera) and center velocity per frame, from its solved neighbors.
typedef struct TkMotion {
    dvec3 w, vel;
} TkMotion;
// The sensor line of a pixel, 0 at the first line read, 1 at the last (RollingAxis of scene.h: 0 rows from the top,
// 1 rows from the bottom, 2 columns from the left, 3 columns from the right), and its time from the middle line, in
// frames (readout: the time to read a whole frame, in frames).
static inline double tk_line_time(double readout, int axis, double u, double v, int w, int h) {
    if (readout <= 0) return 0;
    double line = axis == 0 ? v / h : axis == 1 ? 1.0 - v / h : axis == 2 ? u / w : 1.0 - u / w;
    return readout * (line - 0.5);
}
// The camera-frame point of X seen tau frames from the middle line (tripod: no translation); E: Exp(w tau) when the
// caller needs it (the Jacobians), RXm: R (X - vel tau).
static inline dvec3 tk_cam_point_rs(const double* R, dvec3 t, bool tripod, const TkMotion* m, double tau, dvec3 X,
                                    double* E, dvec3* RXm) {
    dvec3 Xm = X;
    if (m && tau != 0 && !tripod) Xm = dv3_sub(X, dv3_scale(m->vel, tau));
    dvec3 rx = m3_mul_v(R, Xm);
    if (RXm) *RXm = rx;
    dvec3 Y = tripod ? rx : dv3_add(rx, t);
    if (m && tau != 0 && (m->w.x != 0 || m->w.y != 0 || m->w.z != 0)) {
        double Er[9];
        m3_from_rotvec(dv3_scale(m->w, tau), Er);
        if (E) memcpy(E, Er, sizeof Er);
        return m3_mul_v(Er, Y);
    }
    if (E) m3_identity(E);
    return Y;
}
// The rotation vector of a rotation matrix (log map).
static inline dvec3 m3_log(const double* R) {
    double c = (R[0] + R[4] + R[8] - 1) * 0.5;
    c = c > 1 ? 1 : c < -1 ? -1 : c;
    double th = acos(c);
    dvec3 a = dv3(R[7] - R[5], R[2] - R[6], R[3] - R[1]);
    if (th < 1e-7) return dv3_scale(a, 0.5);
    if (th > M_PI - 1e-6) { // near pi: the axis from the diagonal
        double x = sqrt(fmax(0.0, (R[0] + 1) * 0.5)), y = sqrt(fmax(0.0, (R[4] + 1) * 0.5)), z = sqrt(fmax(0.0, (R[8] + 1) * 0.5));
        if (R[1] < 0) y = -y;
        if (R[2] < 0) z = -z;
        return dv3_scale(dv3_norm(dv3(x, y, z)), th);
    }
    return dv3_scale(a, th / (2 * sin(th)));
}

// --- Bundle adjustment -------------------------------------------------------------------------------------------
typedef struct TkObs {
    int cam, pt;
    double u, v;   // pixels
    double w;      // weight (the track's)
    double tau;    // its sensor line's time from the middle line (frames; 0 global shutter): used with TkProblem.motion
} TkObs;

// A camera's pose prior (B1: an ARCore pose; the RealScan's 3 degrees / 5 cm): residuals log(R R0^T) / sigma_rot and
// (C - C0) / sigma_pos added to the problem.
typedef struct TkPosePrior {
    bool on;
    double R[9]; // world -> camera
    dvec3 C;     // the camera center
} TkPosePrior;

typedef struct TkCam {
    double R[9];
    dvec3 t;
    bool fixed;    // gauge: not optimized
    double f;      // this camera's focal (pixels) when the problem has per_cam_focal (the mocap's cameras, MC5)
} TkCam;

typedef struct TkPoint {
    dvec3 X;
    bool fixed;
} TkPoint;

typedef struct TkProblem {
    TkCam* cams;
    int ncam;
    TkPoint* pts;
    int npt;
    TkObs* obs;
    int nobs;
    TkIntrinsics K;
    bool refine[TKI_COUNT]; // which intrinsics move
    bool tripod;            // points are directions (cameras at the origin, t fixed 0)
    double huber;           // pixels (robust loss)
    bool per_cam_focal;     // each camera has its own focal (TkCam.f) instead of K's
    bool refine_cam_focal;  // and it is optimized (with per_cam_focal; not with tripod)
    // B1, all optional (NULL / 0 by the memset): the rolling shutter (each camera's motion, held during the
    // adjustment; the observations' tau), the cameras' pose priors and the intrinsics' prior (k_sigma[i] > 0: the
    // residual (K.v[i] - k_prior.v[i]) / k_sigma[i]).
    const TkMotion* motion;
    const TkPosePrior* prior;
    double prior_rot, prior_pos; // radians, world units
    TkIntrinsics k_prior;
    double k_sigma[TKI_COUNT];
} TkProblem;

typedef struct TkBaResult {
    double initial_rms, final_rms; // pixels
    int iterations;
    bool converged;
} TkBaResult;

// Levenberg-Marquardt with the Schur complement (the cameras' reduced system solved by conjugate gradients with a
// block Jacobi preconditioner, the products implicit: no camera-camera blocks). Parallel over points and cameras.
bool tk_bundle_adjust(TkProblem* p, int max_iterations, volatile int* cancel, TkBaResult* res);
// Reprojection error of one observation (pixels; 1e9 behind the camera).
double tk_obs_error(const TkProblem* p, const TkObs* o);
// The cost of the priors alone (sum of the squared residuals).
double tk_prior_cost(const TkProblem* p);
// A camera's rotation rate and center velocity (per frame) from the poses of the frames before (a) and after (b),
// dt frames apart: Exp(w dt) R_a = R_b.
void tk_motion_between(const double* Ra, dvec3 ta, const double* Rb, dvec3 tb, double dt, bool tripod, TkMotion* m);

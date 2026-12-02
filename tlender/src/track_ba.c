// The camera solver's linear algebra and bundle adjustment (track_internal.h).
#include <float.h>
#include <stdlib.h>

#include "platform.h"
#include "tasks.h"
#include "track_internal.h"

// --- Dense helpers -----------------------------------------------------------------------------------------------

void tk_eigen_sym(double* A, int n, double* w, double* V) {
    for (int i = 0; i < n; i++)
        for (int j = 0; j < n; j++) V[i * n + j] = i == j ? 1 : 0;
    for (int sweep = 0; sweep < 60; sweep++) {
        double off = 0;
        for (int p = 0; p < n; p++)
            for (int q = p + 1; q < n; q++) off += A[p * n + q] * A[p * n + q];
        if (off < 1e-30) break;
        for (int p = 0; p < n; p++)
            for (int q = p + 1; q < n; q++) {
                double apq = A[p * n + q];
                if (fabs(apq) < 1e-300) continue;
                double app = A[p * n + p], aqq = A[q * n + q];
                double theta = (aqq - app) / (2 * apq);
                double t = (theta >= 0 ? 1 : -1) / (fabs(theta) + sqrt(theta * theta + 1));
                double c = 1 / sqrt(t * t + 1), s = t * c;
                for (int k = 0; k < n; k++) {
                    double akp = A[k * n + p], akq = A[k * n + q];
                    A[k * n + p] = c * akp - s * akq;
                    A[k * n + q] = s * akp + c * akq;
                }
                for (int k = 0; k < n; k++) {
                    double apk = A[p * n + k], aqk = A[q * n + k];
                    A[p * n + k] = c * apk - s * aqk;
                    A[q * n + k] = s * apk + c * aqk;
                }
                for (int k = 0; k < n; k++) {
                    double vkp = V[k * n + p], vkq = V[k * n + q];
                    V[k * n + p] = c * vkp - s * vkq;
                    V[k * n + q] = s * vkp + c * vkq;
                }
            }
    }
    for (int i = 0; i < n; i++) w[i] = A[i * n + i];
    // sort ascending (selection, swapping the columns)
    for (int i = 0; i < n; i++) {
        int m = i;
        for (int j = i + 1; j < n; j++)
            if (w[j] < w[m]) m = j;
        if (m == i) continue;
        double t = w[i];
        w[i] = w[m];
        w[m] = t;
        for (int k = 0; k < n; k++) {
            t = V[k * n + i];
            V[k * n + i] = V[k * n + m];
            V[k * n + m] = t;
        }
    }
}

void tk_svd3(const double* A, double* U, double* s, double* V) {
    double AtA[9], w[3], Vt[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) AtA[i * 3 + j] = A[i] * A[j] + A[3 + i] * A[3 + j] + A[6 + i] * A[6 + j];
    tk_eigen_sym(AtA, 3, w, Vt);
    // descending
    int order[3] = { 2, 1, 0 };
    for (int c = 0; c < 3; c++) {
        int k = order[c];
        s[c] = w[k] > 0 ? sqrt(w[k]) : 0;
        for (int r = 0; r < 3; r++) V[r * 3 + c] = Vt[r * 3 + k];
    }
    // U = A V / s (Gram-Schmidt for the small ones)
    dvec3 u[3];
    for (int c = 0; c < 3; c++) {
        dvec3 v = dv3(V[c], V[3 + c], V[6 + c]);
        u[c] = m3_mul_v(A, v);
    }
    u[0] = dv3_norm(u[0]);
    u[1] = dv3_sub(u[1], dv3_scale(u[0], dv3_dot(u[1], u[0])));
    if (dv3_len(u[1]) < 1e-12 * (s[0] + 1e-300)) {
        dvec3 a = fabs(u[0].x) < 0.9 ? dv3(1, 0, 0) : dv3(0, 1, 0);
        u[1] = dv3_cross(u[0], a);
    }
    u[1] = dv3_norm(u[1]);
    u[2] = dv3_cross(u[0], u[1]);
    // keep U's third column's sign consistent with A V's
    dvec3 av2 = m3_mul_v(A, dv3(V[2], V[5], V[8]));
    if (dv3_dot(av2, u[2]) < 0 && s[2] > 1e-12 * s[0]) u[2] = dv3_scale(u[2], -1);
    for (int c = 0; c < 3; c++) U[c] = (&u[c].x)[0], U[3 + c] = (&u[c].x)[1], U[6 + c] = (&u[c].x)[2];
}

void tk_orthonormalize(const double* M, double* R) {
    double U[9], s[3], V[9], Vt[9];
    tk_svd3(M, U, s, V);
    m3_transpose(V, Vt);
    m3_mul(U, Vt, R);
    if (m3_det(R) < 0) {
        for (int r = 0; r < 3; r++) U[r * 3 + 2] = -U[r * 3 + 2];
        m3_mul(U, Vt, R);
    }
}

bool tk_cholesky_solve(double* A, double* b, int n) {
    for (int j = 0; j < n; j++) {
        double d = A[j * n + j];
        for (int k = 0; k < j; k++) d -= A[j * n + k] * A[j * n + k];
        if (d <= 1e-300) return false;
        d = sqrt(d);
        A[j * n + j] = d;
        for (int i = j + 1; i < n; i++) {
            double s = A[i * n + j];
            for (int k = 0; k < j; k++) s -= A[i * n + k] * A[j * n + k];
            A[i * n + j] = s / d;
        }
    }
    for (int i = 0; i < n; i++) {
        double s = b[i];
        for (int k = 0; k < i; k++) s -= A[i * n + k] * b[k];
        b[i] = s / A[i * n + i];
    }
    for (int i = n - 1; i >= 0; i--) {
        double s = b[i];
        for (int k = i + 1; k < n; k++) s -= A[k * n + i] * b[k];
        b[i] = s / A[i * n + i];
    }
    return true;
}

bool tk_spd_inverse(double* A, int n) {
    double L[64], inv[64];
    memcpy(L, A, sizeof(double) * n * n);
    for (int c = 0; c < n; c++) {
        double e[8] = { 0 };
        e[c] = 1;
        double M[64];
        memcpy(M, A, sizeof(double) * n * n);
        if (!tk_cholesky_solve(M, e, n)) return false;
        for (int r = 0; r < n; r++) inv[r * n + c] = e[r];
    }
    (void)L;
    memcpy(A, inv, sizeof(double) * n * n);
    return true;
}

void tk_unproject(const TkIntrinsics* K, double u, double v, double* xn, double* yn) {
    double f = K->v[TKI_F];
    double xd = (u - K->v[TKI_CX]) / f, yd = (v - K->v[TKI_CY]) / f;
    double k1 = K->v[TKI_K1], k2 = K->v[TKI_K2], k3 = K->v[TKI_K3];
    if (K->v[TKI_P1] != 0 || K->v[TKI_P2] != 0) {
        // the tangential terms: Newton on the whole model (2 x 2, the Jacobian of tk_project_full)
        TkIntrinsics N = *K;
        N.v[TKI_F] = 1, N.v[TKI_CX] = N.v[TKI_CY] = 0;
        double x = xd, y = yd;
        for (int it = 0; it < 20; it++) {
            TkProj o;
            tk_project_full(&N, 1.0, dv3(x, y, 1), true, &o);
            double ex = o.u - xd, ey = o.v - yd;
            if (fabs(ex) + fabs(ey) < 1e-15) break;
            // D is d(u, v) / d Xc at z = 1: its first two columns are d / d(x, y)
            double a = o.D[0], b = o.D[1], c = o.D[3], d = o.D[4], det = a * d - b * c;
            if (fabs(det) < 1e-12) break;
            x -= (d * ex - b * ey) / det;
            y -= (-c * ex + a * ey) / det;
        }
        *xn = x, *yn = y;
        return;
    }
    if (k1 == 0 && k2 == 0 && k3 == 0) {
        *xn = xd, *yn = yd;
        return;
    }
    // r_d = r (1 + k1 r^2 + k2 r^4 + k3 r^6): Newton on r
    double rd = sqrt(xd * xd + yd * yd);
    if (rd < 1e-15) {
        *xn = xd, *yn = yd;
        return;
    }
    double r = rd;
    for (int it = 0; it < 20; it++) {
        double r2 = r * r;
        double f0 = r * (1 + k1 * r2 + k2 * r2 * r2 + k3 * r2 * r2 * r2) - rd;
        double d = 1 + 3 * k1 * r2 + 5 * k2 * r2 * r2 + 7 * k3 * r2 * r2 * r2;
        if (fabs(d) < 1e-12) break;
        double nr = r - f0 / d;
        if (nr < 0) nr = r * 0.5;
        if (fabs(nr - r) < 1e-14) {
            r = nr;
            break;
        }
        r = nr;
    }
    *xn = xd * r / rd, *yn = yd * r / rd;
}

// --- Bundle adjustment -------------------------------------------------------------------------------------------

double tk_obs_error(const TkProblem* p, const TkObs* o) {
    const TkCam* c = &p->cams[o->cam];
    dvec3 Xc = tk_cam_point_rs(c->R, c->t, p->tripod, p->motion ? &p->motion[o->cam] : NULL, o->tau, p->pts[o->pt].X,
                               NULL, NULL);
    TkProj pr;
    if (!tk_project_full(&p->K, p->per_cam_focal ? c->f : p->K.v[TKI_F], Xc, false, &pr)) return 1e9;
    return hypot(pr.u - o->u, pr.v - o->v);
}

void tk_motion_between(const double* Ra, dvec3 ta, const double* Rb, dvec3 tb, double dt, bool tripod, TkMotion* m) {
    memset(m, 0, sizeof *m);
    if (!(dt > 1e-9)) return;
    double Rat[9], D[9];
    m3_transpose(Ra, Rat);
    m3_mul(Rb, Rat, D); // R_b = D R_a
    m->w = dv3_scale(m3_log(D), 1.0 / dt);
    if (!tripod) {
        dvec3 Ca = dv3_scale(m3t_mul_v(Ra, ta), -1), Cb = dv3_scale(m3t_mul_v(Rb, tb), -1);
        m->vel = dv3_scale(dv3_sub(Cb, Ca), 1.0 / dt);
    }
}

// A camera's pose prior: the residuals (rotation 3, then position 3 unless tripod) and their Jacobians (rows of 6:
// the rotation on the left, the translation), as the adjustment's camera parameters move. Returns the residual count.
static int pose_prior_terms(const TkProblem* p, const TkCam* c, const TkPosePrior* pr, double* r, double (*J)[6]) {
    if (!pr->on || !(p->prior_rot > 0 || p->prior_pos > 0)) return 0;
    int n = 0;
    if (p->prior_rot > 0) {
        double R0t[9], D[9];
        m3_transpose(pr->R, R0t);
        m3_mul(c->R, R0t, D);
        dvec3 phi = m3_log(D); // Exp(d) R R0^T: d log / d d ~ I
        double is = 1.0 / p->prior_rot;
        for (int k = 0; k < 3; k++) {
            r[n] = (&phi.x)[k] * is;
            memset(J[n], 0, sizeof J[n]);
            J[n][k] = is;
            n++;
        }
    }
    if (p->prior_pos > 0 && !p->tripod) {
        // C = -R^T t; R <- Exp(d) R, t <- t + e: dC/dd = -R^T [t]x, dC/de = -R^T
        dvec3 C = dv3_scale(m3t_mul_v(c->R, c->t), -1);
        double is = 1.0 / p->prior_pos;
        const double* R = c->R;
        dvec3 t = c->t;
        double tx[9] = { 0, -t.z, t.y, t.z, 0, -t.x, -t.y, t.x, 0 };
        for (int k = 0; k < 3; k++) {
            r[n] = ((&C.x)[k] - (&pr->C.x)[k]) * is;
            for (int a = 0; a < 3; a++) {
                double s = 0; // (R^T [t]x)[k][a] = sum_m R[m][k] tx[m][a]
                for (int m = 0; m < 3; m++) s += R[m * 3 + k] * tx[m * 3 + a];
                J[n][a] = -s * is;
                J[n][3 + a] = -R[a * 3 + k] * is;
            }
            n++;
        }
    }
    return n;
}

double tk_prior_cost(const TkProblem* p) {
    double c = 0;
    for (int i = 0; p->prior && i < p->ncam; i++) {
        double r[6], J[6][6];
        int n = pose_prior_terms(p, &p->cams[i], &p->prior[i], r, J);
        for (int k = 0; k < n; k++) c += r[k] * r[k];
    }
    for (int k = 0; k < TKI_COUNT; k++)
        if (p->k_sigma[k] > 0) {
            double e = (p->K.v[k] - p->k_prior.v[k]) / p->k_sigma[k];
            c += e * e;
        }
    return c;
}

typedef struct BaWork {
    TkProblem* p;
    int cdim, nk;        // camera parameters (6, tripod 3), free intrinsics
    int kidx[TKI_COUNT]; // their indices
    int* cam_start;      // CSR obs of each camera
    int* cam_list;
    int* pt_start;
    int* pt_list;
    int* cam_param;      // camera -> its block index among the free ones (-1 fixed)
    int nfree_cam;
    // per observation
    double* Jc;   // 2 x cdim
    double* Jp;   // 2 x 3
    double* Jk;   // 2 x nk
    double* r;    // 2
    double* rw;   // robust weight
    double* W;    // cdim x 3
    double* Wk;   // nk x 3
    // per camera / point
    double* U;    // cdim^2
    double* Uck;  // cdim x nk
    double* gc;   // cdim
    double* V;    // 9
    double* gp;   // 3
    double* Vinv; // 9 (damped)
    double* Pinv; // cdim^2 preconditioner inverses
    double Uk[TKI_COUNT * TKI_COUNT], gk[TKI_COUNT], Pk[TKI_COUNT * TKI_COUNT];
    double lambda;
    // PCG vectors over the reduced system (nfree_cam * cdim + nk)
    double *x, *rr, *z, *d, *q, *b;
    double* ytmp; // 3 per point
    double* kpart; // nk per camera
} BaWork;

static double huber_cost(double e, double delta) { return e <= delta ? e * e : 2 * delta * e - delta * delta; }

static double total_cost(const TkProblem* p) {
    double c = 0;
    for (int i = 0; i < p->nobs; i++) {
        double e = tk_obs_error(p, &p->obs[i]);
        if (e > 1e8) e = 1e3; // behind: a large, bounded cost
        c += p->obs[i].w * huber_cost(e, p->huber);
    }
    return c + tk_prior_cost(p);
}

typedef struct JacJob {
    BaWork* w;
} JacJob;

static void jac_item(void* arg, int i) {
    BaWork* w = ((JacJob*)arg)->w;
    TkProblem* p = w->p;
    const TkObs* o = &p->obs[i];
    const TkCam* cam = &p->cams[o->cam];
    const TkPoint* pt = &p->pts[o->pt];
    int cd = w->cdim, nk = w->nk;
    double* Jc = w->Jc + (size_t)i * 2 * cd;
    double* Jp = w->Jp + (size_t)i * 6;
    double* Jk = w->Jk + (size_t)i * 2 * (nk ? nk : 1);
    double* r = w->r + (size_t)i * 2;
    memset(Jc, 0, sizeof(double) * 2 * cd);
    memset(Jp, 0, sizeof(double) * 6);
    if (nk) memset(Jk, 0, sizeof(double) * 2 * nk);
    // W / Wk too: an observation behind the camera returns early, and its blocks (malloc'd) went into the Schur
    // products with whatever was in memory (B1: the corridor clip solved differently run to run)
    memset(w->W + (size_t)i * cd * 3, 0, sizeof(double) * cd * 3);
    if (nk) memset(w->Wk + (size_t)i * nk * 3, 0, sizeof(double) * nk * 3);
    r[0] = r[1] = 0;
    w->rw[i] = 0;
    // the rolling shutter: the line's pose Exp(w tau) (R (X - vel tau) + t); the Jacobians go through E = Exp(w tau)
    // (d Xc / d rotation = -E [R Xm]x, d / d t = E, d / d X = E R), the motion held still
    double E[9];
    dvec3 RX;
    dvec3 Xc = tk_cam_point_rs(cam->R, cam->t, p->tripod, p->motion ? &p->motion[o->cam] : NULL, o->tau, pt->X, E, &RX);
    double f = p->per_cam_focal ? cam->f : p->K.v[TKI_F];
    TkProj pr;
    if (!tk_project_full(&p->K, f, Xc, true, &pr)) return; // behind: no gradient (the cost counts it)
    double ex = pr.u - o->u, ey = pr.v - o->v;
    double e = sqrt(ex * ex + ey * ey);
    double rob = e <= p->huber ? 1.0 : p->huber / e;
    double sw = sqrt(rob * o->w);
    w->rw[i] = rob;
    r[0] = sw * ex, r[1] = sw * ey;
    // d(u, v) / d(the point before E) = D E (2 x 3), weighted
    double D[6];
    for (int row = 0; row < 2; row++)
        for (int c = 0; c < 3; c++)
            D[row * 3 + c] = sw * (pr.D[row * 3] * E[c] + pr.D[row * 3 + 1] * E[3 + c] + pr.D[row * 3 + 2] * E[6 + c]);
    // camera: rotation (d Xc / d w = -[RX]x), translation (identity)
    if (w->cam_param[o->cam] >= 0) {
        // -[a]x = [[0, a.z, -a.y], [-a.z, 0, a.x], [a.y, -a.x, 0]]
        double S[9] = { 0, RX.z, -RX.y, -RX.z, 0, RX.x, RX.y, -RX.x, 0 };
        for (int row = 0; row < 2; row++)
            for (int c = 0; c < 3; c++)
                Jc[row * cd + c] = D[row * 3] * S[c] + D[row * 3 + 1] * S[3 + c] + D[row * 3 + 2] * S[6 + c];
        if (!p->tripod)
            for (int row = 0; row < 2; row++)
                for (int c = 0; c < 3; c++) Jc[row * cd + 3 + c] = D[row * 3 + c];
        if (p->refine_cam_focal && p->per_cam_focal) Jc[cd - 1] = sw * pr.xd, Jc[cd + cd - 1] = sw * pr.yd;
    }
    if (!pt->fixed)
        for (int row = 0; row < 2; row++)
            for (int c = 0; c < 3; c++)
                Jp[row * 3 + c] = D[row * 3] * cam->R[c] + D[row * 3 + 1] * cam->R[3 + c] + D[row * 3 + 2] * cam->R[6 + c];
    for (int k = 0; k < nk; k++) {
        double du, dv;
        tk_intrinsic_jac(&pr, f, w->kidx[k], &du, &dv);
        Jk[k] = sw * du, Jk[nk + k] = sw * dv;
    }
    // W = Jc^T Jp, Wk = Jk^T Jp
    double* W = w->W + (size_t)i * cd * 3;
    for (int a = 0; a < cd; a++)
        for (int b = 0; b < 3; b++) W[a * 3 + b] = Jc[a] * Jp[b] + Jc[cd + a] * Jp[3 + b];
    double* Wk = w->Wk + (size_t)i * (nk ? nk : 1) * 3;
    for (int a = 0; a < nk; a++)
        for (int b = 0; b < 3; b++) Wk[a * 3 + b] = Jk[a] * Jp[b] + Jk[nk + a] * Jp[3 + b];
}

static void cam_blocks_item(void* arg, int c) {
    BaWork* w = arg;
    int cd = w->cdim, nk = w->nk;
    double* U = w->U + (size_t)c * cd * cd;
    double* Uck = w->Uck + (size_t)c * cd * (nk ? nk : 1);
    double* g = w->gc + (size_t)c * cd;
    memset(U, 0, sizeof(double) * cd * cd);
    if (nk) memset(Uck, 0, sizeof(double) * cd * nk);
    memset(g, 0, sizeof(double) * cd);
    for (int k = w->cam_start[c]; k < w->cam_start[c + 1]; k++) {
        int i = w->cam_list[k];
        const double* J = w->Jc + (size_t)i * 2 * cd;
        const double* Jk = w->Jk + (size_t)i * 2 * (nk ? nk : 1);
        const double* r = w->r + (size_t)i * 2;
        for (int a = 0; a < cd; a++) {
            g[a] += J[a] * r[0] + J[cd + a] * r[1];
            for (int b = 0; b < cd; b++) U[a * cd + b] += J[a] * J[b] + J[cd + a] * J[cd + b];
            for (int b = 0; b < nk; b++) Uck[a * nk + b] += J[a] * Jk[b] + J[cd + a] * Jk[nk + b];
        }
    }
    if (w->p->prior) { // the pose prior (its first 6 parameters; tripod: the rotation's 3)
        double r[6], J[6][6];
        int n = pose_prior_terms(w->p, &w->p->cams[c], &w->p->prior[c], r, J);
        int m = cd < 6 ? cd : 6;
        for (int k = 0; k < n; k++)
            for (int a = 0; a < m; a++) {
                g[a] += J[k][a] * r[k];
                for (int b = 0; b < m; b++) U[a * cd + b] += J[k][a] * J[k][b];
            }
    }
}

static void pt_blocks_item(void* arg, int j) {
    BaWork* w = arg;
    double* V = w->V + (size_t)j * 9;
    double* g = w->gp + (size_t)j * 3;
    memset(V, 0, sizeof(double) * 9);
    memset(g, 0, sizeof(double) * 3);
    for (int k = w->pt_start[j]; k < w->pt_start[j + 1]; k++) {
        int i = w->pt_list[k];
        const double* J = w->Jp + (size_t)i * 6;
        const double* r = w->r + (size_t)i * 2;
        for (int a = 0; a < 3; a++) {
            g[a] += J[a] * r[0] + J[3 + a] * r[1];
            for (int b = 0; b < 3; b++) V[a * 3 + b] += J[a] * J[b] + J[3 + a] * J[3 + b];
        }
    }
}

static void vinv_item(void* arg, int j) {
    BaWork* w = arg;
    double* Vi = w->Vinv + (size_t)j * 9;
    const double* V = w->V + (size_t)j * 9;
    if (w->p->pts[j].fixed || w->pt_start[j + 1] == w->pt_start[j]) {
        memset(Vi, 0, sizeof(double) * 9);
        return;
    }
    double tr = (V[0] + V[4] + V[8]) / 3.0;
    for (int k = 0; k < 9; k++) Vi[k] = V[k];
    for (int k = 0; k < 3; k++) Vi[k * 4] += w->lambda * V[k * 4] + 1e-9 * (tr + 1e-12);
    if (!tk_spd_inverse(Vi, 3)) memset(Vi, 0, sizeof(double) * 9);
}

// Preconditioner block of a camera: U_d - sum W Vinv W^T
static void precond_item(void* arg, int c) {
    BaWork* w = arg;
    int cd = w->cdim;
    double* P = w->Pinv + (size_t)c * cd * cd;
    const double* U = w->U + (size_t)c * cd * cd;
    if (w->cam_param[c] < 0) return;
    for (int k = 0; k < cd * cd; k++) P[k] = U[k];
    double tr = 0;
    for (int k = 0; k < cd; k++) tr += U[k * cd + k];
    tr /= cd;
    for (int k = 0; k < cd; k++) P[k * cd + k] += w->lambda * U[k * cd + k] + 1e-9 * (tr + 1e-12);
    for (int k = w->cam_start[c]; k < w->cam_start[c + 1]; k++) {
        int i = w->cam_list[k];
        const double* W = w->W + (size_t)i * cd * 3;
        const double* Vi = w->Vinv + (size_t)w->p->obs[i].pt * 9;
        double WV[21];
        for (int a = 0; a < cd; a++)
            for (int b = 0; b < 3; b++) WV[a * 3 + b] = W[a * 3] * Vi[b] + W[a * 3 + 1] * Vi[3 + b] + W[a * 3 + 2] * Vi[6 + b];
        for (int a = 0; a < cd; a++)
            for (int b = 0; b < cd; b++)
                P[a * cd + b] -= WV[a * 3] * W[b * 3] + WV[a * 3 + 1] * W[b * 3 + 1] + WV[a * 3 + 2] * W[b * 3 + 2];
    }
    if (!tk_spd_inverse(P, cd)) {
        memset(P, 0, sizeof(double) * cd * cd);
        for (int k = 0; k < cd; k++) P[k * cd + k] = 1.0 / (U[k * cd + k] + 1e-9);
    }
}

// Reduced vector layout: camera c's block at cam_param[c] * cdim, intrinsics at nfree_cam * cdim.
static int red_dim(const BaWork* w) { return w->nfree_cam * w->cdim + w->nk; }

typedef struct MvJob {
    BaWork* w;
    const double* x;
    double* out;
} MvJob;

static void mv_points(void* arg, int j) {
    MvJob* m = arg;
    BaWork* w = m->w;
    int cd = w->cdim, nk = w->nk;
    const double* xk = m->x + (size_t)w->nfree_cam * cd;
    double y[3] = { 0, 0, 0 };
    for (int k = w->pt_start[j]; k < w->pt_start[j + 1]; k++) {
        int i = w->pt_list[k];
        int cp = w->cam_param[w->p->obs[i].cam];
        if (cp >= 0) {
            const double* W = w->W + (size_t)i * cd * 3;
            const double* xc = m->x + (size_t)cp * cd;
            for (int a = 0; a < cd; a++) {
                y[0] += W[a * 3] * xc[a];
                y[1] += W[a * 3 + 1] * xc[a];
                y[2] += W[a * 3 + 2] * xc[a];
            }
        }
        if (nk) {
            const double* Wk = w->Wk + (size_t)i * nk * 3;
            for (int a = 0; a < nk; a++) {
                y[0] += Wk[a * 3] * xk[a];
                y[1] += Wk[a * 3 + 1] * xk[a];
                y[2] += Wk[a * 3 + 2] * xk[a];
            }
        }
    }
    const double* Vi = w->Vinv + (size_t)j * 9;
    double* z = w->ytmp + (size_t)j * 3;
    z[0] = Vi[0] * y[0] + Vi[1] * y[1] + Vi[2] * y[2];
    z[1] = Vi[3] * y[0] + Vi[4] * y[1] + Vi[5] * y[2];
    z[2] = Vi[6] * y[0] + Vi[7] * y[1] + Vi[8] * y[2];
}

static void mv_cams(void* arg, int c) {
    MvJob* m = arg;
    BaWork* w = m->w;
    int cd = w->cdim, nk = w->nk;
    int cp = w->cam_param[c];
    double* kp = w->kpart + (size_t)c * (nk ? nk : 1);
    if (nk) memset(kp, 0, sizeof(double) * nk);
    const double* xk = m->x + (size_t)w->nfree_cam * cd;
    double out[7] = { 0, 0, 0, 0, 0, 0, 0 };
    if (cp >= 0) {
        const double* U = w->U + (size_t)c * cd * cd;
        const double* Uck = w->Uck + (size_t)c * cd * (nk ? nk : 1);
        const double* xc = m->x + (size_t)cp * cd;
        for (int a = 0; a < cd; a++) {
            double s = 0;
            for (int b = 0; b < cd; b++) s += U[a * cd + b] * xc[b];
            s += w->lambda * U[a * cd + a] * xc[a] + 1e-9 * xc[a];
            for (int b = 0; b < nk; b++) s += Uck[a * nk + b] * xk[b];
            out[a] = s;
        }
        // the intrinsics' share of U_ck^T x_c
        for (int b = 0; b < nk; b++) {
            double s = 0;
            for (int a = 0; a < cd; a++) s += Uck[a * nk + b] * xc[a];
            kp[b] += s;
        }
    }
    for (int k = w->cam_start[c]; k < w->cam_start[c + 1]; k++) {
        int i = w->cam_list[k];
        const double* z = w->ytmp + (size_t)w->p->obs[i].pt * 3;
        if (cp >= 0) {
            const double* W = w->W + (size_t)i * cd * 3;
            for (int a = 0; a < cd; a++) out[a] -= W[a * 3] * z[0] + W[a * 3 + 1] * z[1] + W[a * 3 + 2] * z[2];
        }
        if (nk) {
            const double* Wk = w->Wk + (size_t)i * nk * 3;
            for (int a = 0; a < nk; a++) kp[a] -= Wk[a * 3] * z[0] + Wk[a * 3 + 1] * z[1] + Wk[a * 3 + 2] * z[2];
        }
    }
    if (cp >= 0) memcpy(m->out + (size_t)cp * cd, out, sizeof(double) * cd);
}

static void schur_mul(BaWork* w, const double* x, double* out) {
    MvJob m = { w, x, out };
    tl_parallel_for(w->p->npt, mv_points, &m);
    tl_parallel_for(w->p->ncam, mv_cams, &m);
    int nk = w->nk;
    if (!nk) return;
    double* ok = out + (size_t)w->nfree_cam * w->cdim;
    const double* xk = x + (size_t)w->nfree_cam * w->cdim;
    for (int a = 0; a < nk; a++) {
        double s = 0;
        for (int b = 0; b < nk; b++) s += w->Uk[a * nk + b] * xk[b];
        s += w->lambda * w->Uk[a * nk + a] * xk[a] + 1e-9 * xk[a];
        ok[a] = s;
    }
    for (int c = 0; c < w->p->ncam; c++)
        for (int a = 0; a < nk; a++) ok[a] += w->kpart[(size_t)c * nk + a];
}

static void precond_apply(BaWork* w, const double* r, double* z) {
    int cd = w->cdim;
    for (int c = 0; c < w->p->ncam; c++) {
        int cp = w->cam_param[c];
        if (cp < 0) continue;
        const double* P = w->Pinv + (size_t)c * cd * cd;
        const double* rc = r + (size_t)cp * cd;
        double* zc = z + (size_t)cp * cd;
        for (int a = 0; a < cd; a++) {
            double s = 0;
            for (int b = 0; b < cd; b++) s += P[a * cd + b] * rc[b];
            zc[a] = s;
        }
    }
    int nk = w->nk;
    const double* rk = r + (size_t)w->nfree_cam * cd;
    double* zk = z + (size_t)w->nfree_cam * cd;
    for (int a = 0; a < nk; a++) {
        double s = 0;
        for (int b = 0; b < nk; b++) s += w->Pk[a * nk + b] * rk[b];
        zk[a] = s;
    }
}

static double dot(const double* a, const double* b, int n) {
    double s = 0;
    for (int i = 0; i < n; i++) s += a[i] * b[i];
    return s;
}

// Intrinsics preconditioner: Uk_d - sum_obs Wk Vinv Wk^T
static void precond_k(BaWork* w) {
    int nk = w->nk;
    if (!nk) return;
    double P[TKI_COUNT * TKI_COUNT];
    for (int k = 0; k < nk * nk; k++) P[k] = w->Uk[k];
    for (int k = 0; k < nk; k++) P[k * nk + k] += w->lambda * w->Uk[k * nk + k] + 1e-9;
    for (int i = 0; i < w->p->nobs; i++) {
        const double* Wk = w->Wk + (size_t)i * nk * 3;
        const double* Vi = w->Vinv + (size_t)w->p->obs[i].pt * 9;
        for (int a = 0; a < nk; a++) {
            double t0 = Wk[a * 3] * Vi[0] + Wk[a * 3 + 1] * Vi[3] + Wk[a * 3 + 2] * Vi[6];
            double t1 = Wk[a * 3] * Vi[1] + Wk[a * 3 + 1] * Vi[4] + Wk[a * 3 + 2] * Vi[7];
            double t2 = Wk[a * 3] * Vi[2] + Wk[a * 3 + 1] * Vi[5] + Wk[a * 3 + 2] * Vi[8];
            for (int b = 0; b < nk; b++) P[a * nk + b] -= t0 * Wk[b * 3] + t1 * Wk[b * 3 + 1] + t2 * Wk[b * 3 + 2];
        }
    }
    if (!tk_spd_inverse(P, nk)) {
        memset(P, 0, sizeof P);
        for (int k = 0; k < nk; k++) P[k * nk + k] = 1.0 / (w->Uk[k * nk + k] + 1e-9);
    }
    memcpy(w->Pk, P, sizeof P);
}

// Solves the damped system; the updates go to dc (reduced layout) and dp (3 per point). False when it fails.
static bool solve_step(BaWork* w, double* dc, double* dp) {
    TkProblem* p = w->p;
    int n = red_dim(w), cd = w->cdim, nk = w->nk;
    tl_parallel_for(p->npt, vinv_item, w);
    tl_parallel_for(p->ncam, precond_item, w);
    precond_k(w);
    // b = -g_c + W Vinv g_p  (as a matrix product: the same as -(g_c) - S-part with x = 0 ... computed directly)
    double* b = w->b;
    memset(b, 0, sizeof(double) * n);
    for (int c = 0; c < p->ncam; c++) {
        int cp = w->cam_param[c];
        if (cp < 0) continue;
        for (int a = 0; a < cd; a++) b[(size_t)cp * cd + a] = -w->gc[(size_t)c * cd + a];
    }
    for (int a = 0; a < nk; a++) b[(size_t)w->nfree_cam * cd + a] = -w->gk[a];
    for (int i = 0; i < p->nobs; i++) {
        const TkObs* o = &p->obs[i];
        const double* Vi = w->Vinv + (size_t)o->pt * 9;
        const double* g = w->gp + (size_t)o->pt * 3;
        double vg[3] = { Vi[0] * g[0] + Vi[1] * g[1] + Vi[2] * g[2], Vi[3] * g[0] + Vi[4] * g[1] + Vi[5] * g[2],
                         Vi[6] * g[0] + Vi[7] * g[1] + Vi[8] * g[2] };
        int cp = w->cam_param[o->cam];
        if (cp >= 0) {
            const double* W = w->W + (size_t)i * cd * 3;
            for (int a = 0; a < cd; a++) b[(size_t)cp * cd + a] += W[a * 3] * vg[0] + W[a * 3 + 1] * vg[1] + W[a * 3 + 2] * vg[2];
        }
        if (nk) {
            const double* Wk = w->Wk + (size_t)i * nk * 3;
            for (int a = 0; a < nk; a++)
                b[(size_t)w->nfree_cam * cd + a] += Wk[a * 3] * vg[0] + Wk[a * 3 + 1] * vg[1] + Wk[a * 3 + 2] * vg[2];
        }
    }
    // PCG
    double *x = w->x, *r = w->rr, *z = w->z, *d = w->d, *q = w->q;
    memset(x, 0, sizeof(double) * n);
    memcpy(r, b, sizeof(double) * n);
    precond_apply(w, r, z);
    memcpy(d, z, sizeof(double) * n);
    double rz = dot(r, z, n);
    double b2 = dot(b, b, n);
    if (b2 <= 1e-300) {
        memset(dc, 0, sizeof(double) * n);
    } else {
        int maxit = n < 150 ? n + 20 : 150; // an inexact Newton step: LM needs no exact solve
        for (int it = 0; it < maxit; it++) {
            schur_mul(w, d, q);
            double dq = dot(d, q, n);
            if (dq <= 1e-300) break;
            double alpha = rz / dq;
            for (int k = 0; k < n; k++) x[k] += alpha * d[k], r[k] -= alpha * q[k];
            if (dot(r, r, n) < 1e-8 * b2) break;
            precond_apply(w, r, z);
            double rz2 = dot(r, z, n);
            double beta = rz2 / rz;
            rz = rz2;
            for (int k = 0; k < n; k++) d[k] = z[k] + beta * d[k];
        }
        memcpy(dc, x, sizeof(double) * n);
    }
    // back substitution: dp = Vinv (-g_p - W^T dc)
    for (int j = 0; j < p->npt; j++) {
        double y[3] = { -w->gp[j * 3], -w->gp[j * 3 + 1], -w->gp[j * 3 + 2] };
        for (int k = w->pt_start[j]; k < w->pt_start[j + 1]; k++) {
            int i = w->pt_list[k];
            int cp = w->cam_param[p->obs[i].cam];
            if (cp >= 0) {
                const double* W = w->W + (size_t)i * cd * 3;
                const double* xc = dc + (size_t)cp * cd;
                for (int a = 0; a < cd; a++) {
                    y[0] -= W[a * 3] * xc[a];
                    y[1] -= W[a * 3 + 1] * xc[a];
                    y[2] -= W[a * 3 + 2] * xc[a];
                }
            }
            if (nk) {
                const double* Wk = w->Wk + (size_t)i * nk * 3;
                const double* xk = dc + (size_t)w->nfree_cam * cd;
                for (int a = 0; a < nk; a++) {
                    y[0] -= Wk[a * 3] * xk[a];
                    y[1] -= Wk[a * 3 + 1] * xk[a];
                    y[2] -= Wk[a * 3 + 2] * xk[a];
                }
            }
        }
        const double* Vi = w->Vinv + (size_t)j * 9;
        dp[j * 3] = Vi[0] * y[0] + Vi[1] * y[1] + Vi[2] * y[2];
        dp[j * 3 + 1] = Vi[3] * y[0] + Vi[4] * y[1] + Vi[5] * y[2];
        dp[j * 3 + 2] = Vi[6] * y[0] + Vi[7] * y[1] + Vi[8] * y[2];
    }
    return true;
}

static void apply_step(BaWork* w, const TkCam* cams0, const TkPoint* pts0, const TkIntrinsics* K0, const double* dc,
                       const double* dp) {
    TkProblem* p = w->p;
    int cd = w->cdim;
    for (int c = 0; c < p->ncam; c++) {
        p->cams[c] = cams0[c];
        int cp = w->cam_param[c];
        if (cp < 0) continue;
        const double* x = dc + (size_t)cp * cd;
        double dR[9], R[9];
        m3_from_rotvec(dv3(x[0], x[1], x[2]), dR);
        m3_mul(dR, cams0[c].R, R);
        memcpy(p->cams[c].R, R, sizeof R);
        if (!p->tripod) p->cams[c].t = dv3_add(cams0[c].t, dv3(x[3], x[4], x[5]));
        if (p->refine_cam_focal && p->per_cam_focal) p->cams[c].f = fmax(cams0[c].f + x[cd - 1], 1.0);
    }
    for (int j = 0; j < p->npt; j++) {
        p->pts[j] = pts0[j];
        if (pts0[j].fixed) continue;
        p->pts[j].X = dv3_add(pts0[j].X, dv3(dp[j * 3], dp[j * 3 + 1], dp[j * 3 + 2]));
        if (p->tripod) p->pts[j].X = dv3_norm(p->pts[j].X);
    }
    p->K = *K0;
    const double* xk = dc + (size_t)w->nfree_cam * cd;
    for (int a = 0; a < w->nk; a++) p->K.v[w->kidx[a]] += xk[a];
}

bool tk_bundle_adjust(TkProblem* p, int max_iterations, volatile int* cancel, TkBaResult* res) {
    TkBaResult local;
    if (!res) res = &local;
    memset(res, 0, sizeof *res);
    if (p->nobs == 0 || p->ncam == 0) return false;
    BaWork w;
    memset(&w, 0, sizeof w);
    w.p = p;
    if (p->tripod) p->refine_cam_focal = false;
    w.cdim = (p->tripod ? 3 : 6) + (p->refine_cam_focal && p->per_cam_focal ? 1 : 0);
    for (int k = 0; k < TKI_COUNT; k++)
        if (p->refine[k]) w.kidx[w.nk++] = k;
    int nc = p->ncam, np = p->npt, no = p->nobs, cd = w.cdim, nk = w.nk;
    w.cam_start = calloc((size_t)nc + 1, sizeof(int));
    w.cam_list = malloc(sizeof(int) * (size_t)no);
    w.pt_start = calloc((size_t)np + 1, sizeof(int));
    w.pt_list = malloc(sizeof(int) * (size_t)no);
    w.cam_param = malloc(sizeof(int) * (size_t)nc);
    w.Jc = malloc(sizeof(double) * (size_t)no * 2 * cd);
    w.Jp = malloc(sizeof(double) * (size_t)no * 6);
    w.Jk = malloc(sizeof(double) * (size_t)no * 2 * (nk ? nk : 1));
    w.r = malloc(sizeof(double) * (size_t)no * 2);
    w.rw = malloc(sizeof(double) * (size_t)no);
    w.W = malloc(sizeof(double) * (size_t)no * cd * 3);
    w.Wk = malloc(sizeof(double) * (size_t)no * (nk ? nk : 1) * 3);
    w.U = malloc(sizeof(double) * (size_t)nc * cd * cd);
    w.Uck = malloc(sizeof(double) * (size_t)nc * cd * (nk ? nk : 1));
    w.gc = malloc(sizeof(double) * (size_t)nc * cd);
    w.Pinv = malloc(sizeof(double) * (size_t)nc * cd * cd);
    w.V = malloc(sizeof(double) * (size_t)np * 9);
    w.gp = malloc(sizeof(double) * (size_t)np * 3);
    w.Vinv = malloc(sizeof(double) * (size_t)np * 9);
    w.ytmp = malloc(sizeof(double) * (size_t)np * 3);
    w.kpart = malloc(sizeof(double) * (size_t)nc * (nk ? nk : 1));
    int ndim = nc * cd + nk + 1;
    w.x = malloc(sizeof(double) * ndim);
    w.rr = malloc(sizeof(double) * ndim);
    w.z = malloc(sizeof(double) * ndim);
    w.d = malloc(sizeof(double) * ndim);
    w.q = malloc(sizeof(double) * ndim);
    w.b = malloc(sizeof(double) * ndim);
    double* dc = malloc(sizeof(double) * ndim);
    double* dp = malloc(sizeof(double) * (size_t)np * 3 + 1);
    TkCam* cams0 = malloc(sizeof(TkCam) * (size_t)nc);
    TkPoint* pts0 = malloc(sizeof(TkPoint) * (size_t)np);
    bool ok = w.cam_start && w.cam_list && w.pt_start && w.pt_list && w.cam_param && w.Jc && w.Jp && w.Jk && w.r &&
              w.rw && w.W && w.Wk && w.U && w.Uck && w.gc && w.Pinv && w.V && w.gp && w.Vinv && w.ytmp && w.kpart &&
              w.x && w.rr && w.z && w.d && w.q && w.b && dc && dp && cams0 && pts0;
    if (ok) {
        for (int i = 0; i < no; i++) w.cam_start[p->obs[i].cam + 1]++, w.pt_start[p->obs[i].pt + 1]++;
        for (int c = 0; c < nc; c++) w.cam_start[c + 1] += w.cam_start[c];
        for (int j = 0; j < np; j++) w.pt_start[j + 1] += w.pt_start[j];
        int* fc = calloc((size_t)nc, sizeof(int));
        int* fp = calloc((size_t)np, sizeof(int));
        ok = fc && fp;
        for (int i = 0; ok && i < no; i++) {
            int c = p->obs[i].cam, j = p->obs[i].pt;
            w.cam_list[w.cam_start[c] + fc[c]++] = i;
            w.pt_list[w.pt_start[j] + fp[j]++] = i;
        }
        free(fc);
        free(fp);
        for (int c = 0; c < nc; c++) w.cam_param[c] = p->cams[c].fixed ? -1 : w.nfree_cam++;
    }
    double cost = ok ? total_cost(p) : 0;
    double rms0 = 0;
    for (int i = 0; ok && i < no; i++) {
        double e = tk_obs_error(p, &p->obs[i]);
        rms0 += e < 1e8 ? e * e : 1e6;
    }
    res->initial_rms = ok ? sqrt(rms0 / no) : 0;
    w.lambda = 1e-4;
    int it = 0;
    for (; ok && it < max_iterations; it++) {
        if (cancel && *cancel) break;
        task_pump(); // a long solve keeps the window and its progress bar drawn (no-op outside a busy task)
        JacJob jj = { &w };
        tl_parallel_for(no, jac_item, &jj);
        tl_parallel_for(nc, cam_blocks_item, &w);
        tl_parallel_for(np, pt_blocks_item, &w);
        memset(w.Uk, 0, sizeof w.Uk);
        memset(w.gk, 0, sizeof w.gk);
        for (int i = 0; nk && i < no; i++) {
            const double* Jk = w.Jk + (size_t)i * 2 * nk;
            const double* r = w.r + (size_t)i * 2;
            for (int a = 0; a < nk; a++) {
                w.gk[a] += Jk[a] * r[0] + Jk[nk + a] * r[1];
                for (int b = 0; b < nk; b++) w.Uk[a * nk + b] += Jk[a] * Jk[b] + Jk[nk + a] * Jk[nk + b];
            }
        }
        for (int a = 0; a < nk; a++) { // the intrinsics' prior
            int k = w.kidx[a];
            if (!(p->k_sigma[k] > 0)) continue;
            double is2 = 1.0 / (p->k_sigma[k] * p->k_sigma[k]);
            w.Uk[a * nk + a] += is2;
            w.gk[a] += (p->K.v[k] - p->k_prior.v[k]) * is2;
        }
        memcpy(cams0, p->cams, sizeof(TkCam) * (size_t)nc);
        memcpy(pts0, p->pts, sizeof(TkPoint) * (size_t)np);
        TkIntrinsics K0 = p->K;
        bool accepted = false;
        for (int tries = 0; tries < 8; tries++) {
            solve_step(&w, dc, dp);
            apply_step(&w, cams0, pts0, &K0, dc, dp);
            double nc2 = total_cost(p);
            if (nc2 < cost && isfinite(nc2)) {
                double rel = (cost - nc2) / (cost + 1e-300);
                cost = nc2;
                w.lambda = w.lambda / 3 > 1e-9 ? w.lambda / 3 : 1e-9;
                accepted = true;
                if (rel < 1e-7) it = max_iterations, res->converged = true;
                break;
            }
            w.lambda *= 6;
        }
        if (!accepted) {
            memcpy(p->cams, cams0, sizeof(TkCam) * (size_t)nc);
            memcpy(p->pts, pts0, sizeof(TkPoint) * (size_t)np);
            p->K = K0;
            res->converged = true;
            break;
        }
    }
    res->iterations = it;
    double rms = 0;
    for (int i = 0; ok && i < no; i++) {
        double e = tk_obs_error(p, &p->obs[i]);
        rms += e < 1e8 ? e * e : 1e6;
    }
    res->final_rms = ok ? sqrt(rms / no) : 0;
    free(w.cam_start), free(w.cam_list), free(w.pt_start), free(w.pt_list), free(w.cam_param);
    free(w.Jc), free(w.Jp), free(w.Jk), free(w.r), free(w.rw), free(w.W), free(w.Wk);
    free(w.U), free(w.Uck), free(w.gc), free(w.Pinv), free(w.V), free(w.gp), free(w.Vinv), free(w.ytmp), free(w.kpart);
    free(w.x), free(w.rr), free(w.z), free(w.d), free(w.q), free(w.b);
    free(dc), free(dp), free(cams0), free(pts0);
    return ok;
}

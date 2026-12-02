// "Ajustar à imagem" for the mocap engine's result (mocap_engine_fit.h, plan RG4). The camera math is the old flow's
// (mocap_mono.c: the robust perspective-n-point and the per frame re-placing, 20/11/2026), copied here so the new tab
// does not depend on the old pipeline (RG8 takes it off the PC).
#include "mocap_engine_fit.h"
#include "i18n.h"
#include "io_json.h"
#include "io_npy.h"
#include "mocap_engine.h"
#include "mocap_models.h"
#include "mocap_nn.h"
#include "mocap_presence.h"
#include "mocap_session.h"
#include "platform.h"
#include "platform_files.h"
#include "video_in.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void mef_fit_free(MefFit* f) {
    if (!f) return;
    free(f->moves);
    memset(f, 0, sizeof *f);
}

// --- The 2D -------------------------------------------------------------------------------------------------------------
// COCO-WholeBody's index of each fit point
static const int8_t k_coco_of[MEF_POINTS] = { 5, 6, 7, 8, 9, 10, 11, 12, 0, 13, 14, 15, 16 };

void mef_points_from_coco(const float* kp, int width, int height, float* out) {
    memset(out, 0, sizeof(float) * MEF_POINTS * 3);
    uint8_t ok[23];
    mocap_presence_points(kp, width, height, ok);
    // strictly down the chains (mocap_presence_points lets a point deep inside the frame count without its parent)
    static const int8_t chain[][2] = { { 7, 5 }, { 8, 6 }, { 9, 7 }, { 10, 8 }, { 13, 11 }, { 14, 12 }, { 15, 13 }, { 16, 14 } };
    for (size_t i = 0; i < sizeof chain / sizeof chain[0]; i++)
        if (!ok[chain[i][1]]) ok[chain[i][0]] = 0;
    for (int p = 0; p < MEF_POINTS; p++) {
        int k = k_coco_of[p];
        const float* q = kp + k * 3;
        if (!ok[k] || !mocap_presence_in_frame(q[0], q[1], width, height)) continue;
        out[p * 3] = q[0], out[p * 3 + 1] = q[1], out[p * 3 + 2] = fminf(1.0f, q[2]);
    }
}

// The result's bone of each fit point (Humanoid52: Mixamo's names without a prefix); the nose on the head's
static const char* const k_rig_bone[MEF_POINTS] = { "LeftArm", "RightArm", "LeftForeArm", "RightForeArm", "LeftHand", "RightHand",
                                                    "LeftUpLeg", "RightUpLeg", "Head", "LeftLeg", "RightLeg", "LeftFoot", "RightFoot" };

bool mef_points_from_rig(const MocapRigMotion* m, float* out) {
    int idx[MEF_POINTS];
    for (int p = 0; p < MEF_POINTS; p++) {
        idx[p] = -1;
        for (int b = 0; b < m->bones; b++) {
            const char* n = m->names[b];
            const char* colon = strrchr(n, ':'); // a prefixed rig ("mixamorig:") counts too
            if (!strcmp(colon ? colon + 1 : n, k_rig_bone[p])) idx[p] = b;
        }
        if (idx[p] < 0) return false;
    }
    for (int f = 0; f < m->frames; f++)
        for (int p = 0; p < MEF_POINTS; p++) {
            const float* M = m->world + ((size_t)f * (size_t)m->bones + (size_t)idx[p]) * 16;
            float* o = out + ((size_t)f * MEF_POINTS + p) * 3;
            o[0] = M[3], o[1] = M[7], o[2] = M[11];
        }
    return true;
}

// --- The camera math (from mocap_mono.c) --------------------------------------------------------------------------------
typedef struct PnpPair {
    double X[3];
    double u, v, w;
} PnpPair;

static void m3d_mul_v(const double* R, const double* x, double* o) {
    for (int r = 0; r < 3; r++) o[r] = R[r * 3] * x[0] + R[r * 3 + 1] * x[1] + R[r * 3 + 2] * x[2];
}

// Rodrigues: the rotation of the vector w (radians), row major
static void rot_exp(const double* w, double* R) {
    double th = sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
    double k[3] = { 0, 0, 0 };
    if (th > 1e-12) k[0] = w[0] / th, k[1] = w[1] / th, k[2] = w[2] / th;
    double c = cos(th), s = sin(th), v = 1 - c;
    R[0] = c + k[0] * k[0] * v, R[1] = k[0] * k[1] * v - k[2] * s, R[2] = k[0] * k[2] * v + k[1] * s;
    R[3] = k[1] * k[0] * v + k[2] * s, R[4] = c + k[1] * k[1] * v, R[5] = k[1] * k[2] * v - k[0] * s;
    R[6] = k[2] * k[0] * v - k[1] * s, R[7] = k[2] * k[1] * v + k[0] * s, R[8] = c + k[2] * k[2] * v;
}

// The rotation vector of a rotation matrix (row major)
static void rot_log(const double* R, double* w) {
    double c = 0.5 * (R[0] + R[4] + R[8] - 1.0);
    c = c > 1 ? 1 : (c < -1 ? -1 : c);
    double th = acos(c);
    double v[3] = { R[7] - R[5], R[2] - R[6], R[3] - R[1] };
    if (th < 1e-9) {
        w[0] = 0.5 * v[0], w[1] = 0.5 * v[1], w[2] = 0.5 * v[2];
        return;
    }
    double s = sin(th);
    if (s < 1e-6) { // near half a turn: the axis from the diagonal
        double ax[3] = { sqrt(fmax(0, (R[0] + 1) * 0.5)), sqrt(fmax(0, (R[4] + 1) * 0.5)), sqrt(fmax(0, (R[8] + 1) * 0.5)) };
        if (R[1] < 0) ax[1] = -ax[1];
        if (R[2] < 0) ax[2] = -ax[2];
        w[0] = th * ax[0], w[1] = th * ax[1], w[2] = th * ax[2];
        return;
    }
    double k = th / (2 * s);
    w[0] = k * v[0], w[1] = k * v[1], w[2] = k * v[2];
}

// The robust (Huber) reprojection cost of the pairs under R, t; with H/g the Gauss-Newton system of a small motion of
// the camera's points (Xc' = Xc + w x Xc + tau)
static double pnp_cost(const PnpPair* P, int n, const double* R, const double* t, const MefCamera* L, double delta, double* H, double* g) {
    double cost = 0;
    if (H) memset(H, 0, sizeof(double) * 36), memset(g, 0, sizeof(double) * 6);
    for (int i = 0; i < n; i++) {
        double Xc[3];
        m3d_mul_v(R, P[i].X, Xc);
        for (int k = 0; k < 3; k++) Xc[k] += t[k];
        if (Xc[2] < 0.05) { // behind the camera: dearer than any point in front, no gradient (the steps there are refused)
            double span = 4.0 * (L->width > 0 ? L->width : 2000) + 4.0 * (L->height > 0 ? L->height : 2000);
            cost += P[i].w * delta * (span + 1000.0 * (0.05 - Xc[2]));
            continue;
        }
        double iz = 1.0 / Xc[2];
        double ru = L->fx * Xc[0] * iz + L->cx - P[i].u, rv = L->fy * Xc[1] * iz + L->cy - P[i].v;
        double r = sqrt(ru * ru + rv * rv);
        double hw = r <= delta ? 1.0 : delta / r;
        cost += P[i].w * (r <= delta ? 0.5 * r * r : delta * (r - 0.5 * delta));
        if (!H) continue;
        double du[3] = { L->fx * iz, 0, -L->fx * Xc[0] * iz * iz }, dv[3] = { 0, L->fy * iz, -L->fy * Xc[1] * iz * iz };
        double Ju[6], Jv[6];
        for (int k = 0; k < 3; k++) {
            double e[3] = { 0, 0, 0 }, c[3];
            e[k] = 1;
            c[0] = e[1] * Xc[2] - e[2] * Xc[1], c[1] = e[2] * Xc[0] - e[0] * Xc[2], c[2] = e[0] * Xc[1] - e[1] * Xc[0];
            Ju[k] = du[0] * c[0] + du[1] * c[1] + du[2] * c[2];
            Jv[k] = dv[0] * c[0] + dv[1] * c[1] + dv[2] * c[2];
            Ju[3 + k] = du[k], Jv[3 + k] = dv[k];
        }
        double ww = P[i].w * hw;
        for (int a = 0; a < 6; a++) {
            g[a] += ww * (Ju[a] * ru + Jv[a] * rv);
            for (int b = 0; b < 6; b++) H[a * 6 + b] += ww * (Ju[a] * Ju[b] + Jv[a] * Jv[b]);
        }
    }
    return cost;
}

static bool solve6(double* H, double* g, double* x) {
    double A[6][7];
    for (int r = 0; r < 6; r++) {
        for (int c = 0; c < 6; c++) A[r][c] = H[r * 6 + c];
        A[r][6] = -g[r];
    }
    for (int c = 0; c < 6; c++) {
        int p = c;
        for (int r = c + 1; r < 6; r++)
            if (fabs(A[r][c]) > fabs(A[p][c])) p = r;
        if (fabs(A[p][c]) < 1e-15) return false;
        if (p != c)
            for (int k = 0; k < 7; k++) {
                double q = A[c][k];
                A[c][k] = A[p][k], A[p][k] = q;
            }
        for (int r = 0; r < 6; r++) {
            if (r == c) continue;
            double f = A[r][c] / A[c][c];
            for (int k = c; k < 7; k++) A[r][k] -= f * A[c][k];
        }
    }
    for (int r = 0; r < 6; r++) x[r] = A[r][6] / A[r][r];
    return true;
}

// Levenberg-Marquardt from (R, t); returns the final cost
static double pnp_refine(const PnpPair* P, int n, double* R, double* t, const MefCamera* L, double delta, int iters) {
    double H[36], g[6], lam = 1e-3;
    double cost = pnp_cost(P, n, R, t, L, delta, H, g);
    for (int it = 0; it < iters; it++) {
        double Hd[36], x[6], gg[6];
        memcpy(Hd, H, sizeof Hd);
        for (int k = 0; k < 6; k++) Hd[k * 6 + k] *= 1.0 + lam, Hd[k * 6 + k] += 1e-9;
        memcpy(gg, g, sizeof gg);
        if (!solve6(Hd, gg, x)) break;
        double dR[9], R2[9], t2[3];
        rot_exp(x, dR);
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) R2[r * 3 + c] = dR[r * 3] * R[c] + dR[r * 3 + 1] * R[3 + c] + dR[r * 3 + 2] * R[6 + c];
        m3d_mul_v(dR, t, t2);
        for (int k = 0; k < 3; k++) t2[k] += x[3 + k];
        double H2[36], g2[6];
        double c2 = pnp_cost(P, n, R2, t2, L, delta, H2, g2);
        if (c2 < cost) {
            memcpy(R, R2, sizeof R2), memcpy(t, t2, sizeof t2), memcpy(H, H2, sizeof H2), memcpy(g, g2, sizeof g2);
            double rel = (cost - c2) / (cost > 1e-12 ? cost : 1e-12);
            cost = c2, lam *= 0.3;
            if (rel < 1e-7) break;
        } else {
            lam *= 10;
            if (lam > 1e8) break;
        }
    }
    return cost;
}

static int cmp_dbl(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

static double pair_px(const PnpPair* q, const double* R, const double* t, const MefCamera* L) {
    double Xc[3];
    m3d_mul_v(R, q->X, Xc);
    for (int c = 0; c < 3; c++) Xc[c] += t[c];
    return Xc[2] < 0.05 ? 1e9 : hypot(L->fx * Xc[0] / Xc[2] + L->cx - q->u, L->fy * Xc[1] / Xc[2] + L->cy - q->v);
}

static double median_px(const PnpPair* P, int n, const double* R, const double* t, const MefCamera* L) {
    double* e = malloc(sizeof(double) * (size_t)(n > 0 ? n : 1));
    if (!e || n <= 0) {
        free(e);
        return -1;
    }
    for (int i = 0; i < n; i++) e[i] = pair_px(&P[i], R, t, L);
    qsort(e, (size_t)n, sizeof(double), cmp_dbl);
    double m = e[n / 2];
    free(e);
    return m;
}

bool mef_still_camera(const float* pts, const float* obs, int frames, MefCamera* cam, float* px) {
    if (!pts || !obs || frames < 1 || !cam || cam->fx <= 0) return false;
    PnpPair* P = malloc(sizeof(PnpPair) * (size_t)frames * MEF_POINTS);
    if (!P) return false;
    int n = 0;
    double C[3] = { 0, 0, 0 }, hm_sum = 0, hp_sum = 0;
    int nh = 0;
    for (int k = 0; k < frames; k++) {
        double ylo = 1e30, yhi = -1e30, zlo = 1e30, zhi = -1e30;
        int seen = 0;
        for (int p = 0; p < MEF_POINTS; p++) {
            if (p == MEF_NOSE) continue; // the head's joint is not the nose: only the per frame turn uses it
            const float* o = obs + ((size_t)k * MEF_POINTS + p) * 3;
            const float* X = pts + ((size_t)k * MEF_POINTS + p) * 3;
            if (o[2] < 0.4f) continue;
            PnpPair* q = &P[n++];
            for (int c = 0; c < 3; c++) q->X[c] = X[c];
            q->u = o[0], q->v = o[1], q->w = fminf(1.0f, o[2]);
            ylo = fmin(ylo, o[1]), yhi = fmax(yhi, o[1]);
            zlo = fmin(zlo, X[1]), zhi = fmax(zhi, X[1]); // the result's up is Y
            seen++;
        }
        if (seen >= 6 && yhi - ylo > 20 && zhi - zlo > 0.2) hp_sum += yhi - ylo, hm_sum += zhi - zlo, nh++;
        const float* hl = pts + ((size_t)k * MEF_POINTS + MEF_L_HIP) * 3;
        const float* hr = pts + ((size_t)k * MEF_POINTS + MEF_R_HIP) * 3;
        for (int c = 0; c < 3; c++) C[c] += 0.5 * (hl[c] + hr[c]) / frames;
    }
    bool ok = n >= 30;
    double R[9], tt[3], best = 1e300;
    if (ok) {
        double D = nh ? cam->fy * (hm_sum / nh) / (hp_sum / nh) : 3.0; // the distance that gives the actor's size in pixels
        D = fmin(30.0, fmax(0.5, D));
        int stride = n > 3000 ? n / 3000 : 1, ns = 0;
        PnpPair* S = malloc(sizeof(PnpPair) * (size_t)(n / stride + 1));
        for (int i = 0; S && i < n; i += stride) S[ns++] = P[i];
        double delta = 0.02 * (cam->width > 0 ? cam->width : 1000);
        // the start: a ring of viewpoints around the body (Y up), each refined a little on a subsample
        for (int yi = 0; S && yi < 24; yi++)
            for (int pi = -2; pi <= 2; pi++) {
                double yaw = yi * (2 * 3.14159265358979 / 24), pitch = pi * (10.0 * 3.14159265358979 / 180.0);
                double f[3] = { cos(pitch) * cos(yaw), -sin(pitch), cos(pitch) * sin(yaw) }; // forward
                double d0[3] = { 0, -1, 0 }, dn = d0[0] * f[0] + d0[1] * f[1] + d0[2] * f[2];  // the camera's down
                double dw[3] = { d0[0] - dn * f[0], d0[1] - dn * f[1], d0[2] - dn * f[2] };
                double dl = sqrt(dw[0] * dw[0] + dw[1] * dw[1] + dw[2] * dw[2]);
                for (int c = 0; c < 3; c++) dw[c] /= dl;
                double rt[3] = { dw[1] * f[2] - dw[2] * f[1], dw[2] * f[0] - dw[0] * f[2], dw[0] * f[1] - dw[1] * f[0] }; // down x forward
                double R0[9] = { rt[0], rt[1], rt[2], dw[0], dw[1], dw[2], f[0], f[1], f[2] };
                double Cc[3] = { C[0] - D * f[0], C[1] - D * f[1], C[2] - D * f[2] }, t0[3];
                m3d_mul_v(R0, Cc, t0);
                for (int c = 0; c < 3; c++) t0[c] = -t0[c];
                double cst = pnp_refine(S, ns, R0, t0, cam, delta, 12);
                if (cst < best) best = cst, memcpy(R, R0, sizeof R), memcpy(tt, t0, sizeof tt);
            }
        free(S);
        ok = best < 1e299;
        if (ok) {
            pnp_refine(P, n, R, tt, cam, delta, 40);
            // trimmed: the camera again from the pairs that agree with it (a model's drift and the 2D's wrong points pull
            // a robust fit too), three rounds
            double* e = malloc(sizeof(double) * (size_t)n);
            PnpPair* K = malloc(sizeof(PnpPair) * (size_t)n);
            for (int round = 0; e && K && round < 3; round++) {
                for (int i = 0; i < n; i++) e[i] = pair_px(&P[i], R, tt, cam);
                double* srt = malloc(sizeof(double) * (size_t)n);
                if (!srt) break;
                memcpy(srt, e, sizeof(double) * (size_t)n);
                qsort(srt, (size_t)n, sizeof(double), cmp_dbl);
                double cut = fmax(1.5 * srt[n / 2], 0.03 * (cam->width > 0 ? cam->width : 1000));
                free(srt);
                int ne = 0;
                for (int i = 0; i < n; i++)
                    if (e[i] <= cut) K[ne++] = P[i];
                if (ne < 30) break;
                pnp_refine(K, ne, R, tt, cam, 0.5 * delta, 30);
            }
            free(e), free(K);
        }
    }
    if (ok) {
        for (int i = 0; i < 9; i++) cam->R[i] = (float)R[i];
        for (int i = 0; i < 3; i++) cam->t[i] = (float)tt[i];
        if (px) *px = (float)median_px(P, n, R, tt, cam);
    }
    free(P);
    return ok;
}

int mef_body_moves(const float* pts, const float* obs, int frames, double fps, const MefCamera* cam, float smooth_s, float* moves) {
    if (!pts || !obs || frames < 1 || !cam || cam->fx <= 0 || !moves) return 0;
    double Rg[9], tg[3];
    for (int i = 0; i < 9; i++) Rg[i] = cam->R[i];
    for (int i = 0; i < 3; i++) tg[i] = cam->t[i];
    double* M = calloc((size_t)frames * 7, sizeof(double)); // rotation vector (3), shift (3), has
    if (!M) return 0;
    const char* dl = getenv("TLENDER_MEF_DELTA"); // the per frame fit's Huber threshold, in widths (to study)
    double delta = (dl ? atof(dl) : 0.03) * (cam->width > 0 ? cam->width : 1000);
    const char* use_env = getenv("TLENDER_MEF_POINTS"); // the points that move the body (to study): 9 (default) or 13
    int nuse = use_env ? atoi(use_env) : MEF_MOVE_POINTS;
    if (nuse < 1 || nuse > MEF_POINTS) nuse = MEF_MOVE_POINTS;
    int own = 0;
    double Rl[9], tl[3];
    bool have_last = false;
    for (int k = 0; k < frames; k++) {
        PnpPair P[MEF_POINTS];
        int n = 0;
        for (int p = 0; p < nuse; p++) {
            const float* o = obs + ((size_t)k * MEF_POINTS + p) * 3;
            if (o[2] < 0.4f) continue;
            const float* X = pts + ((size_t)k * MEF_POINTS + p) * 3;
            P[n].X[0] = X[0], P[n].X[1] = X[1], P[n].X[2] = X[2];
            P[n].u = o[0], P[n].v = o[1], P[n].w = 1.0;
            n++;
        }
        if (n < 6) continue;
        // from the still camera and from the last frame's (a few points leave local minima: the start matters); the
        // better one
        double R[9], tt[3];
        memcpy(R, Rg, sizeof R), memcpy(tt, tg, sizeof tt);
        double c0 = pnp_cost(P, n, R, tt, cam, delta, NULL, NULL);
        double c1 = pnp_refine(P, n, R, tt, cam, delta, 30);
        if (have_last) {
            double R2[9], t2[3];
            memcpy(R2, Rl, sizeof R2), memcpy(t2, tl, sizeof t2);
            double c2 = pnp_refine(P, n, R2, t2, cam, delta, 30);
            if (c2 < c1) memcpy(R, R2, sizeof R), memcpy(tt, t2, sizeof tt), c1 = c2;
        }
        if (!(c1 <= c0)) continue;
        memcpy(Rl, R, sizeof Rl), memcpy(tl, tt, sizeof tl), have_last = true;
        // the move in the world: Rm = Rg^T Rk, sm = Rg^T (tk - tg)
        double Rm[9], d[3] = { tt[0] - tg[0], tt[1] - tg[1], tt[2] - tg[2] };
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) Rm[r * 3 + c] = Rg[r] * R[c] + Rg[3 + r] * R[3 + c] + Rg[6 + r] * R[6 + c];
        double* m = M + (size_t)k * 7;
        rot_log(Rm, m);
        for (int c = 0; c < 3; c++) m[3 + c] = Rg[c] * d[0] + Rg[3 + c] * d[1] + Rg[6 + c] * d[2];
        m[6] = 1, own++;
    }
    double sg = fmax(0.5, smooth_s * (fps > 0 ? fps : 30.0));
    int H = (int)ceil(3 * sg);
    for (int k = 0; k < frames; k++) {
        double acc[6] = { 0, 0, 0, 0, 0, 0 }, ws = 0;
        for (int r = 1; ws == 0 && r <= 8; r *= 2) // widen until a frame with its own move is in
            for (int q = k - H * r; q <= k + H * r; q++) {
                if (q < 0 || q >= frames || M[(size_t)q * 7 + 6] == 0) continue;
                double g = exp(-0.5 * (q - k) * (q - k) / (sg * sg * r * r));
                for (int c = 0; c < 6; c++) acc[c] += g * M[(size_t)q * 7 + c];
                ws += g;
            }
        for (int c = 0; c < 6; c++) moves[(size_t)k * 6 + c] = ws > 0 ? (float)(acc[c] / ws) : 0.0f;
    }
    free(M);
    return own;
}

void mef_move_point(const MefFit* f, int k, const float in[3], float out[3]) {
    if (!f || !f->moves || k < 0 || k >= f->frames) {
        memcpy(out, in, sizeof(float) * 3);
        return;
    }
    const float* m = f->moves + (size_t)k * 6;
    double w[3] = { m[0], m[1], m[2] }, R[9], x[3] = { in[0], in[1], in[2] }, y[3];
    rot_exp(w, R);
    m3d_mul_v(R, x, y);
    for (int c = 0; c < 3; c++) out[c] = (float)(y[c] + m[3 + c]);
}

// The median 2D distance of the moving points of every frame under the still camera (with or without the moves)
static float fit_px(const float* pts, const float* obs, int frames, const MefFit* f, bool moved) {
    PnpPair* P = malloc(sizeof(PnpPair) * (size_t)frames * MEF_MOVE_POINTS + 1);
    int n = 0;
    for (int k = 0; P && k < frames; k++)
        for (int p = 0; p < MEF_MOVE_POINTS; p++) {
            const float* o = obs + ((size_t)k * MEF_POINTS + p) * 3;
            if (o[2] < 0.4f || p == MEF_NOSE) continue;
            float X[3];
            if (moved) mef_move_point(f, k, pts + ((size_t)k * MEF_POINTS + p) * 3, X);
            else memcpy(X, pts + ((size_t)k * MEF_POINTS + p) * 3, sizeof X);
            P[n].X[0] = X[0], P[n].X[1] = X[1], P[n].X[2] = X[2], P[n].u = o[0], P[n].v = o[1], P[n].w = 1;
            n++;
        }
    double R[9], t[3];
    for (int i = 0; i < 9; i++) R[i] = f->cam.R[i];
    for (int i = 0; i < 3; i++) t[i] = f->cam.t[i];
    float m = P && n ? (float)median_px(P, n, R, t, &f->cam) : -1.0f;
    free(P);
    return m;
}

bool mef_fit(const float* pts, const float* obs, int frames, double fps, const MefCamera* lens, float smooth_s, MefFit* out,
             char* err, size_t cap) {
    memset(out, 0, sizeof *out);
    if (cap) err[0] = 0;
    if (!pts || !obs || frames < 2 || !lens || lens->fx <= 0) {
        snprintf(err, cap, "%s", TR("Sem quadros para ajustar à imagem."));
        return false;
    }
    out->cam = *lens;
    out->frames = frames;
    out->fps = (float)fps;
    if (!mef_still_camera(pts, obs, frames, &out->cam, NULL)) {
        snprintf(err, cap, "%s", TR("A imagem mostra pontos de menos do corpo para achar a câmera."));
        return false;
    }
    out->moves = calloc((size_t)frames * 6, sizeof(float));
    if (!out->moves) {
        snprintf(err, cap, "%s", TR("Sem memória."));
        return false;
    }
    out->own = mef_body_moves(pts, obs, frames, fps, &out->cam, smooth_s, out->moves);
    out->px_before = fit_px(pts, obs, frames, out, false);
    out->px_after = fit_px(pts, obs, frames, out, true);
    return true;
}

void mef_apply(MocapRigMotion* m, const MefFit* f) {
    if (!m || !m->world || !f || !f->moves) return;
    int frames = m->frames < f->frames ? m->frames : f->frames;
    for (int k = 0; k < frames; k++) {
        const float* mv = f->moves + (size_t)k * 6;
        double w[3] = { mv[0], mv[1], mv[2] }, R[9];
        rot_exp(w, R);
        for (int b = 0; b < m->bones; b++) {
            float* M = m->world + ((size_t)k * (size_t)m->bones + (size_t)b) * 16;
            float N[16];
            for (int r = 0; r < 3; r++) {
                for (int c = 0; c < 4; c++) N[r * 4 + c] = (float)(R[r * 3] * M[c] + R[r * 3 + 1] * M[4 + c] + R[r * 3 + 2] * M[8 + c]);
                N[r * 4 + 3] += mv[3 + r];
            }
            memcpy(M, N, sizeof(float) * 12);
        }
    }
}

// --- Saved next to the result ---------------------------------------------------------------------------------------------
void mef_fit_path(const char* project, const char* kind, char* out, size_t cap) {
    snprintf(out, cap, "%s/%s_tlender_fit.json", project, kind);
}

void mef_view_paths(const char* project, char* camera, char* points, size_t cap) {
    if (camera) snprintf(camera, cap, "%s/tlender_camera.json", project);
    if (points) snprintf(points, cap, "%s/tlender_points.npz", project);
}

// The result's stamp: its json's size and time (the export writes it again with every new result)
static void result_stamp(const char* project, const char* kind, char* out, size_t cap) {
    char p[2048];
    snprintf(p, sizeof p, "%s/%s_mixamo.json", project, kind);
    int64_t sz = 0, mt = 0;
    if (!tl_file_info(p, &sz, &mt)) sz = mt = -1;
    snprintf(out, cap, "%lld:%lld", (long long)sz, (long long)mt);
}

bool mef_save(const char* project, const char* kind, const MefFit* f, char* err, size_t cap) {
    char path[2048], stamp[64];
    mef_fit_path(project, kind, path, sizeof path);
    result_stamp(project, kind, stamp, sizeof stamp);
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kint(&w, "version", 1);
    jw_kstr(&w, "kind", kind);
    jw_kstr(&w, "result_stamp", stamp);
    jw_kstr(&w, "source", f->source);
    jw_kint(&w, "frames", f->frames);
    jw_kfloat(&w, "fps", f->fps);
    jw_kfloat(&w, "px_before", f->px_before);
    jw_kfloat(&w, "px_after", f->px_after);
    jw_kint(&w, "own", f->own);
    float lens[4] = { f->cam.fx, f->cam.fy, f->cam.cx, f->cam.cy };
    jw_kfloats(&w, "lens", lens, 4);
    jw_kint(&w, "width", f->cam.width);
    jw_kint(&w, "height", f->cam.height);
    jw_kfloats(&w, "R", f->cam.R, 9);
    jw_kfloats(&w, "t", f->cam.t, 3);
    jw_key(&w, "moves");
    jw_arr_begin(&w);
    for (int k = 0; k < f->frames; k++)
        for (int c = 0; c < 6; c++) jw_float(&w, f->moves[(size_t)k * 6 + c]);
    jw_arr_end(&w);
    jw_obj_end(&w);
    bool ok = !w.fail;
    char tmp[2100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* fp = ok ? tl_fopen(tmp, "wb") : NULL;
    ok = fp && fwrite(w.buf, 1, w.len, fp) == w.len;
    if (fp) ok = fclose(fp) == 0 && ok;
    jw_free(&w);
    ok = ok && tl_replace_file(tmp, path);
    if (!ok) snprintf(err, cap, TR("Não deu para gravar %s."), path);
    return ok;
}

static char* read_all(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* t = n > 0 && n < (256l << 20) ? malloc((size_t)n + 1) : NULL;
    if (t && fread(t, 1, (size_t)n, f) == (size_t)n) t[n] = 0, *len = (size_t)n;
    else free(t), t = NULL;
    fclose(f);
    return t;
}

bool mef_load(const char* project, const char* kind, MefFit* f, char* err, size_t cap) {
    memset(f, 0, sizeof *f);
    if (cap) err[0] = 0;
    char path[2048], stamp[64];
    mef_fit_path(project, kind, path, sizeof path);
    size_t len = 0;
    char* text = read_all(path, &len);
    if (!text) return false;
    JsonDoc d;
    char jerr[128];
    bool ok = json_parse(text, len, &d, jerr, sizeof jerr);
    free(text);
    if (!ok) {
        snprintf(err, cap, "%s: %s", path, jerr);
        return false;
    }
    result_stamp(project, kind, stamp, sizeof stamp);
    const JsonValue* r = &d.root;
    const JsonValue* mv = json_get(r, "moves");
    f->frames = json_get_int(r, "frames", 0);
    ok = json_get_int(r, "version", 0) == 1 && !strcmp(json_get_str(r, "result_stamp", ""), stamp) && f->frames > 0 &&
         json_len(mv) == (size_t)f->frames * 6;
    if (!ok) snprintf(err, cap, "%s", TR("O ajuste à imagem é de outro resultado: ajuste de novo."));
    if (ok) {
        f->fps = (float)json_get_num(r, "fps", 30);
        f->px_before = (float)json_get_num(r, "px_before", -1);
        f->px_after = (float)json_get_num(r, "px_after", -1);
        f->own = json_get_int(r, "own", 0);
        snprintf(f->source, sizeof f->source, "%s", json_get_str(r, "source", ""));
        float lens[4] = { 0, 0, 0, 0 };
        json_get_floats(r, "lens", lens, 4);
        f->cam.fx = lens[0], f->cam.fy = lens[1], f->cam.cx = lens[2], f->cam.cy = lens[3];
        f->cam.width = json_get_int(r, "width", 0), f->cam.height = json_get_int(r, "height", 0);
        json_get_floats(r, "R", f->cam.R, 9);
        json_get_floats(r, "t", f->cam.t, 3);
        f->moves = malloc(sizeof(float) * (size_t)f->frames * 6);
        ok = f->moves != NULL;
        for (size_t i = 0; ok && i < (size_t)f->frames * 6; i++) f->moves[i] = (float)json_num(json_at(mv, i), 0);
    }
    json_free(&d);
    if (!ok) mef_fit_free(f);
    return ok;
}

// --- The project's 2D -------------------------------------------------------------------------------------------------------
static bool project_size(const char* project, int* w, int* h) {
    char p[2048];
    snprintf(p, sizeof p, "%s/project.json", project);
    size_t len = 0;
    char* text = read_all(p, &len);
    if (!text) return false;
    JsonDoc d;
    char jerr[64];
    bool ok = json_parse(text, len, &d, jerr, sizeof jerr);
    free(text);
    if (!ok) return false;
    *w = json_get_int(&d.root, "width", 0), *h = json_get_int(&d.root, "height", 0);
    json_free(&d);
    return *w > 0 && *h > 0;
}

bool mef_project_lens(const char* project, int width, int height, float hfov_deg, MefCamera* cam) {
    memset(cam, 0, sizeof *cam);
    if (width <= 0 || height <= 0) project_size(project, &width, &height);
    if (width <= 0 || height <= 0) return false;
    cam->width = width, cam->height = height;
    char p[2048], err[256];
    snprintf(p, sizeof p, "%s/tracking.npz", project);
    TlNpz z;
    bool ok = npz_read_file(p, &z, err, sizeof err);
    const TlNpy* K = ok ? npz_get(&z, "K") : NULL;
    if (K && K->count >= 9) { // one K, or one per frame (the first)
        cam->fx = K->data[0], cam->fy = K->data[4], cam->cx = K->data[2], cam->cy = K->data[5];
    }
    if (ok) npz_free(&z);
    // RGB MoCap's K is a guess, not a measure: the focal length is the picture's diagonal (47 degrees across 16:9, as
    // GVHMR's default). Measured on the webcam take (20/11/2026, its true field 68 degrees from the two cameras): the
    // fit with that lens 97-104 mm, with 60-80 degrees 90-95 mm. The automatic lens is then the old flow's 60 degrees.
    double diag = sqrt((double)width * width + (double)height * height);
    bool guess = cam->fx <= 0 || fabs(cam->fx - diag) < 0.01 * diag;
    const char* hf = getenv("TLENDER_MEF_HFOV"); // to study
    if (hf && atof(hf) > 1) hfov_deg = (float)atof(hf);
    if (hfov_deg <= 1 && guess) hfov_deg = 60.0f;
    if (hfov_deg > 1) {
        cam->fx = cam->fy = (float)(width * 0.5 / tan(hfov_deg * 0.5 * 3.14159265358979 / 180.0));
        cam->cx = width * 0.5f, cam->cy = height * 0.5f;
    }
    return cam->fx > 0;
}

float* mef_project_2d(const char* project, MefSource src, int frames, int* width, int* height, char used[16], MefProgress progress,
                      void* user, char* err, size_t cap) {
    if (cap) err[0] = 0;
    used[0] = 0;
    int w = 0, h = 0;
    project_size(project, &w, &h);
    float* obs = calloc((size_t)(frames > 0 ? frames : 1) * MEF_POINTS * 3, sizeof(float));
    if (!obs) return NULL;
    char p[2048];
    TlNpz z;
    // RGB MoCap's own (ExMR's Sapiens2, exported by tlender_view.py)
    if (src != MEF_2D_RTMW) {
        mef_view_paths(project, NULL, p, sizeof p);
        bool ok = npz_read_file(p, &z, err, cap);
        const TlNpy* P = ok ? npz_get(&z, "points") : NULL;
        if (P && P->ndim == 3 && P->shape[0] == frames && P->shape[1] >= 23 && P->shape[2] == 3 && w > 0) {
            int np = (int)P->shape[1];
            // Sapiens2's raw scores top out near 0.75 (the presence rule wants RTMW's 0..1): scaled by 1 / 0.75. Measured on
            // the webcam take: 798 -> 866 frames with their own move, 95.3 -> 89.9 mm (RTMW-x on the same frames: 89.9)
            const char* cs = getenv("TLENDER_MEF_CONF_SCALE"); // to study
            float scale = cs ? (float)atof(cs) : 1.0f / 0.75f;
            float kp[23 * 3];
            for (int k = 0; k < frames; k++) {
                memcpy(kp, P->data + (size_t)k * np * 3, sizeof kp);
                for (int i = 0; i < 23; i++) kp[i * 3 + 2] *= scale;
                mef_points_from_coco(kp, w, h, obs + (size_t)k * MEF_POINTS * 3);
            }
            snprintf(used, 16, "sapiens2");
        } else if (src == MEF_2D_ENGINE && !err[0])
            snprintf(err, cap, "%s", TR("O modelo não guardou pontos 2D (só o ExMR guarda): use o RTMW-x."));
        if (ok) npz_free(&z);
        if (used[0]) {
            *width = w, *height = h;
            return obs;
        }
        if (src == MEF_2D_ENGINE) {
            free(obs);
            return NULL;
        }
        err[0] = 0;
    }
    // Tlender's RTMW-x on the project's video (30 frames a second from the trim's start: the result's frames), in the box
    // RGB MoCap tracked
    snprintf(p, sizeof p, "%s/tracking.npz", project);
    if (!npz_read_file(p, &z, err, cap)) {
        free(obs);
        return NULL;
    }
    const TlNpy* B = npz_get(&z, "boxes");
    const TlNpy* O = npz_get(&z, "observed");
    if (!B || B->ndim != 2 || B->shape[1] != 4 || B->shape[0] < frames) {
        snprintf(err, cap, TR("%s não tem as caixas do rastreio."), p);
        npz_free(&z), free(obs);
        return NULL;
    }
    MocapNn* nn = mocap_nn_open(MOCAP_SET_HIGH, MOCAP_NN_BODY, NN_DEVICE_AUTO, err, cap);
    if (!nn) {
        npz_free(&z), free(obs);
        return NULL;
    }
    char video[2048];
    snprintf(video, sizeof video, "%s/input.mp4", project);
    bool ok = true;
    for (int k = 0; ok && k < frames; k++) {
        if (progress && !progress(user, (float)k / (float)frames)) {
            snprintf(err, cap, "%s", TR("Cancelado."));
            ok = false;
            break;
        }
        if (O && O->count > (size_t)k && O->data[k] == 0) continue;
        const float* b = B->data + (size_t)k * 4;
        if (!(b[2] > b[0] && b[3] > b[1])) continue;
        int fw = 0, fh = 0;
        uint8_t* px = video_in_read_rgba(video, VIDEO_MOVIE, k + 1, &fw, &fh);
        if (!px) continue;
        MocapImage im = { px, fw, fh, fw * 4, 4 };
        MocapBox box = { b[0], b[1], b[2], b[3], 1.0f };
        MocapBody2D body;
        if (mocap_nn_body(nn, &im, NULL, &box, 1, &body, err, cap)) {
            float kp[23 * 3];
            for (int i = 0; i < 23; i++) kp[i * 3] = body.kp[i][0], kp[i * 3 + 1] = body.kp[i][1], kp[i * 3 + 2] = body.conf[i];
            mef_points_from_coco(kp, fw, fh, obs + (size_t)k * MEF_POINTS * 3);
            w = fw, h = fh;
        } else ok = false;
        free(px);
    }
    mocap_nn_close(nn);
    npz_free(&z);
    if (!ok) {
        free(obs);
        return NULL;
    }
    snprintf(used, 16, "rtmw-x");
    *width = w, *height = h;
    return obs;
}

// --- The step in the tab's queue ------------------------------------------------------------------------------------------
typedef struct MefJob {
    char home[1024], project[1024], kind[64];
    bool fit;
    int src;
    float smooth, hfov;
    volatile int32_t done, cancel, ok, progress_milli;
    char status[512]; // what it did (read once done)
    char stage[64];   // what it does now (set before the part starts)
    TlThread* th;
} MefJob;

static bool job_progress(void* user, float done) {
    MefJob* j = user;
    tl_atomic_store(&j->progress_milli, (int32_t)(done * 1000.0f));
    return tl_atomic_load(&j->cancel) == 0;
}

// _tlender/tlender_view.py: RGB MoCap's camera and 2D for the preview and the fit (a failure is a note, not an error)
static void run_view_helper(MefJob* j, char* note, size_t cap) {
    char python[1100], script[1100], cam[1100], pts[1100];
    snprintf(python, sizeof python, "%s/runtime/python.exe", j->home);
    snprintf(script, sizeof script, "%s/_tlender/tlender_view.py", j->home);
    mef_view_paths(j->project, cam, pts, sizeof cam);
    const char* argv[] = { python, "-I", "-X", "utf8", "-u", "-B", script, "--project", j->project, "--keypoints", pts, "--camera", cam };
    char err[512] = "";
    MocapJob* p = mocap_engine_start_argv(argv, 13, j->home, err, sizeof err);
    if (!p) {
        snprintf(note, cap, "%s", err);
        return;
    }
    int code = -1;
    double t0 = tl_time_seconds();
    while (!mocap_job_done(p, &code)) {
        if (tl_atomic_load(&j->cancel) || tl_time_seconds() - t0 > 180) {
            mocap_job_cancel(p);
            break;
        }
        tl_sleep_seconds(0.05);
    }
    MocapEvent ev;
    while (mocap_job_next(p, &ev)) {
        if (ev.kind == MEV_FAILED) snprintf(note, cap, "%s", ev.message);
        else if (ev.kind == MEV_COMPLETE) {
            JsonDoc d;
            char jerr[64];
            if (json_parse(ev.json, strlen(ev.json), &d, jerr, sizeof jerr)) {
                const JsonValue* e = json_get(&d.root, "errors");
                if (json_len(e)) snprintf(note, cap, "%s", json_str(json_at(e, 0), ""));
                json_free(&d);
            }
        }
    }
    if (code != 0 && !note[0]) snprintf(note, cap, "%s", mocap_job_log_tail(p));
    mocap_job_free(p);
}

static int job_thread(void* arg) {
    MefJob* j = arg;
    char note[512] = "";
    snprintf(j->stage, sizeof j->stage, "%s", TR("câmera e pontos do RGB MoCap"));
    run_view_helper(j, note, sizeof note);
    bool ok = true;
    if (j->fit && !tl_atomic_load(&j->cancel)) {
        snprintf(j->stage, sizeof j->stage, "%s", TR("ajustando à imagem"));
        MocapRigMotion m;
        char err[512] = "";
        ok = mocap_rig_motion_load(j->project, j->kind, &m, err, sizeof err);
        float* pts = ok ? malloc(sizeof(float) * (size_t)m.frames * MEF_POINTS * 3) : NULL;
        if (ok && (!pts || !mef_points_from_rig(&m, pts))) {
            snprintf(err, sizeof err, "%s", TR("O resultado não tem os ossos do corpo (Humanoid52)."));
            ok = false;
        }
        int w = 0, h = 0;
        char used[16] = "";
        float* obs = ok ? mef_project_2d(j->project, (MefSource)j->src, m.frames, &w, &h, used, job_progress, j, err, sizeof err) : NULL;
        ok = ok && obs;
        MefCamera lens;
        if (ok && !mef_project_lens(j->project, w, h, j->hfov, &lens)) {
            snprintf(err, sizeof err, "%s", TR("O projeto não tem a lente do rastreio (tracking.npz)."));
            ok = false;
        }
        MefFit f;
        memset(&f, 0, sizeof f);
        if (ok) ok = mef_fit(pts, obs, m.frames, m.fps, &lens, 0.6f, &f, err, sizeof err);
        if (ok) {
            snprintf(f.source, sizeof f.source, "%s", used);
            ok = mef_save(j->project, j->kind, &f, err, sizeof err);
        }
        if (ok)
            snprintf(j->status, sizeof j->status, TR("Ajustado à imagem (2D %s): %.0f -> %.0f px, %d de %d quadros."), used, f.px_before,
                     f.px_after, f.own, f.frames);
        else snprintf(j->status, sizeof j->status, TR("Sem o ajuste à imagem: %s"), err);
        mef_fit_free(&f);
        free(obs), free(pts);
        if (m.world || m.bones) mocap_rig_motion_free(&m);
    }
    if (note[0] && ok) {
        size_t l = strlen(j->status);
        snprintf(j->status + l, sizeof j->status - l, TR("%sPrévia sem a câmera do RGB MoCap: %s"), l ? " " : "", note);
    }
    tl_atomic_store(&j->ok, ok ? 1 : 0);
    tl_atomic_store(&j->done, 1);
    return 0;
}

static void job_free(MocapSession* ms) {
    MefJob* j = ms->fit_job;
    if (!j) return;
    tl_atomic_store(&j->cancel, 1);
    tl_thread_join(j->th);
    free(j);
    ms->fit_job = NULL;
}

static bool job_start(MocapSession* ms) {
    MefJob* j = calloc(1, sizeof *j);
    if (!j) return false;
    snprintf(j->home, sizeof j->home, "%s", ms->eng.home);
    snprintf(j->project, sizeof j->project, "%s", ms->project);
    snprintf(j->kind, sizeof j->kind, "%s", ms->kind);
    j->fit = ms->set.fit_image;
    j->src = ms->set.fit_2d;
    j->hfov = ms->set.fit_hfov;
    j->th = tl_thread_start(job_thread, j);
    if (!j->th) {
        free(j);
        return false;
    }
    ms->fit_job = j;
    snprintf(ms->stage, sizeof ms->stage, "%s", "tlender_view");
    ms->current = 0, ms->total = 0;
    return true;
}

bool ms_fit_poll(MocapSession* ms) {
    if (ms->fit_state == 2 || !ms->project[0]) return false;
    if (!ms->fit_job) {
        if (ms->fit_state == 1 || !job_start(ms)) {
            ms->fit_state = 2;
            return false;
        }
        ms->fit_state = 1;
        return true;
    }
    MefJob* j = ms->fit_job;
    if (!tl_atomic_load(&j->done)) {
        int pm = tl_atomic_load(&j->progress_milli);
        ms->current = pm, ms->total = pm > 0 ? 1000 : 0;
        snprintf(ms->status, sizeof ms->status, "%s", j->stage);
        return true;
    }
    char status[512];
    snprintf(status, sizeof status, "%s", j->status);
    job_free(ms);
    ms->fit_state = 2;
    if (status[0]) {
        size_t l = strlen(ms->console), n = strlen(status);
        if (l + n + 2 < sizeof ms->console) memcpy(ms->console + l, status, n), ms->console[l + n] = '\n', ms->console[l + n + 1] = 0;
        snprintf(ms->fit_note, sizeof ms->fit_note, "%s", status);
    }
    return false;
}

bool ms_fit_only(MocapSession* ms) {
    if (ms_busy(ms) || !ms->project[0] || !ms->kind[0] || !ms->engine_ok) return false;
    ms->njobs = ms->head = 0;
    ms->fit_state = 0;
    ms->fit_note[0] = 0;
    ms->state = MS_RUNNING;
    ms->result_ready = false;
    ms->status[0] = 0;
    return true;
}

void ms_fit_cancel(MocapSession* ms) {
    job_free(ms);
    ms->fit_state = 2;
}

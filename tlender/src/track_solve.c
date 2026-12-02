// The camera solver: structure from motion of the 2D tracks (track_solve.h).
#include "track_solve.h"

#include <float.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

#include "artake.h"
#include "i18n.h"
#include "platform.h"
#include "tasks.h"
#include "track_internal.h"

// TLENDER_TRACK_DEBUG=1 prints the solver's steps
// A focal sweep is flat (the focal length ill conditioned) when its best score is above this share of the median score
#define TRACK_FOCAL_FLAT 0.95 // measured: 0.46 and 0.79 with parallax (synthetic, rendered), 0.82 still (caught by the turn)

static bool track_debug(void) {
    static int on = -1;
    if (on < 0) on = getenv("TLENDER_TRACK_DEBUG") != NULL;
    return on > 0;
}

void solve_settings_default(SolveSettings* s) {
    memset(s, 0, sizeof *s);
    s->refine_focal = true;
    s->refine_k1 = true;
    s->refine_k2 = true;
    // only the Brown lens has p1 p2 (B1); off by default: from the image alone on a real phone clip they trade with
    // the focal (the S23: 1095 px with them, 1255 without; the RealScan 1254)
    s->refine_tangential = false;
    // the RealScan's weak lens priors (B1): around the clip's k and p, sigma 0.2 and 0.01; with weak parallax the
    // focal and the distortion trade (the corridor clip went to k2 8.0)
    s->prior_k = 0.2f;
    s->prior_p = 0.01f;
    s->outlier_px = 3.0f;
    s->clean_tracks = false;
}

// --- The problem ----------------------------------------------------------------------------------------------------

typedef struct SObs {
    int fi, ti;     // frame and track indices of the solver
    double u, v;    // pixels (y down)
    double xn, yn;  // undistorted normalized
    double tau;     // its sensor line's time from the middle line (frames; 0 without a rolling shutter)
    bool out;       // dropped (outlier)
} SObs;

typedef struct Solver {
    MovieClip* c;
    int object;
    int nf;
    int* frames;     // clip frames, sorted
    int ntr;
    int* tracks;     // clip track indices
    double* tw;      // track weights
    SObs* obs;
    int nobs;
    int* f_start;    // CSR by frame (obs sorted by track inside)
    int* f_list;
    int* t_start;    // CSR by track (sorted by frame)
    bool dense;      // the clip's tracks are dense (B3, MovieClip.detect_dense)
    int* t_list;
    TkIntrinsics K;
    bool* solved;
    double (*R)[9];
    dvec3* t;
    bool* has_X;
    dvec3* X;
    bool tripod;
    double thr_px;
    volatile int* cancel;
    uint32_t rng;
    // B1: the rolling shutter (readout: frames to read a whole frame, 0 global shutter; rs_axis: RollingAxis) and each
    // frame's motion from its solved neighbors (update_motion); the priors (pose: per frame, NULL none; the lens').
    double readout;
    int rs_axis;
    TkMotion* mo;
    int motion_span; // clip frames a frame's motion looks for solved neighbors in (TRACK_MOTION_SPAN)
    // the smallest triangulation angles (degrees) of the initial pair's points and of the keyframes' (0.5, 1; lower
    // with a pair of little parallax: a walk towards the far end of a corridor)
    double ang_pair, ang_key;
    // the random stream's base (TLENDER_TRACK_SEED changes it) and the full reconstruction's try (reconstruct_tries):
    // each reconstruction starts its stream from them, so the same solve gives the same result whatever ran before
    uint32_t seed;
    int attempt;
    TkPosePrior* prior;
    double prior_rot, prior_pos;
    TkIntrinsics k_prior;
    double k_sigma[TKI_COUNT];
} Solver;

static uint32_t rnd(Solver* S) {
    S->rng ^= S->rng << 13;
    S->rng ^= S->rng >> 17;
    S->rng ^= S->rng << 5;
    return S->rng;
}

static void solver_free(Solver* S) {
    free(S->frames), free(S->tracks), free(S->tw), free(S->obs);
    free(S->f_start), free(S->f_list), free(S->t_start), free(S->t_list);
    free(S->solved), free(S->R), free(S->t), free(S->has_X), free(S->X), free(S->mo), free(S->prior);
    memset(S, 0, sizeof *S);
}

static int frame_index(const Solver* S, int frame) {
    int lo = 0, hi = S->nf;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (S->frames[m] < frame) lo = m + 1;
        else hi = m;
    }
    return lo < S->nf && S->frames[lo] == frame ? lo : -1;
}

static int int_cmp(const void* a, const void* b) { return *(const int*)a - *(const int*)b; }

static bool solver_build(Solver* S, MovieClip* c, int object) {
    memset(S, 0, sizeof *S);
    S->c = c;
    S->object = object;
    S->rng = 0x9E3779B9u;
    int total = 0;
    for (int i = 0; i < c->track_count; i++)
        if (c->tracks[i].object == object) total += c->tracks[i].marker_count;
    int* fr = malloc(sizeof(int) * (size_t)(total + 1));
    S->tracks = malloc(sizeof(int) * (size_t)(c->track_count + 1));
    S->tw = malloc(sizeof(double) * (size_t)(c->track_count + 1));
    if (!fr || !S->tracks || !S->tw) {
        free(fr);
        return false;
    }
    int nfr = 0;
    for (int i = 0; i < c->track_count; i++) {
        const MovieTrack* t = &c->tracks[i];
        if (t->object != object || (t->flags & TRACK_HIDDEN)) continue;
        int good = 0;
        for (int k = 0; k < t->marker_count; k++)
            good += !(t->markers[k].flags & MARKER_DISABLED) && !clip_frame_excluded(c, t->markers[k].frame);
        if (good < 2) continue;
        S->tw[S->ntr] = t->weight > 0 ? t->weight : 1.0;
        S->tracks[S->ntr++] = i;
        for (int k = 0; k < t->marker_count; k++) // the stretches left out of the solve (B2) give no observation
            if (!(t->markers[k].flags & MARKER_DISABLED) && !clip_frame_excluded(c, t->markers[k].frame))
                fr[nfr++] = t->markers[k].frame;
    }
    qsort(fr, (size_t)nfr, sizeof(int), int_cmp);
    S->frames = malloc(sizeof(int) * (size_t)(nfr + 1));
    if (!S->frames) {
        free(fr);
        return false;
    }
    for (int i = 0; i < nfr; i++)
        if (S->nf == 0 || S->frames[S->nf - 1] != fr[i]) S->frames[S->nf++] = fr[i];
    S->obs = malloc(sizeof(SObs) * (size_t)(nfr + 1));
    free(fr);
    if (!S->obs) return false;
    for (int ti = 0; ti < S->ntr; ti++) {
        const MovieTrack* t = &c->tracks[S->tracks[ti]];
        for (int k = 0; k < t->marker_count; k++) {
            const TrackMarker* m = &t->markers[k];
            if ((m->flags & MARKER_DISABLED) || clip_frame_excluded(c, m->frame)) continue;
            int fi = frame_index(S, m->frame);
            if (fi < 0) continue;
            SObs* o = &S->obs[S->nobs++];
            memset(o, 0, sizeof *o);
            o->fi = fi, o->ti = ti;
            o->u = (double)m->pos[0] * c->width;
            o->v = (1.0 - (double)m->pos[1]) * c->height;
        }
    }
    S->f_start = calloc((size_t)S->nf + 1, sizeof(int));
    S->t_start = calloc((size_t)S->ntr + 1, sizeof(int));
    S->f_list = malloc(sizeof(int) * (size_t)(S->nobs + 1));
    S->t_list = malloc(sizeof(int) * (size_t)(S->nobs + 1));
    S->solved = calloc((size_t)S->nf + 1, sizeof(bool));
    S->R = calloc((size_t)S->nf + 1, sizeof *S->R);
    S->t = calloc((size_t)S->nf + 1, sizeof(dvec3));
    S->has_X = calloc((size_t)S->ntr + 1, sizeof(bool));
    S->X = calloc((size_t)S->ntr + 1, sizeof(dvec3));
    S->mo = calloc((size_t)S->nf + 1, sizeof(TkMotion));
    if (!S->f_start || !S->t_start || !S->f_list || !S->t_list || !S->solved || !S->R || !S->t || !S->has_X || !S->X ||
        !S->mo)
        return false;
    for (int i = 0; i < S->nobs; i++) S->f_start[S->obs[i].fi + 1]++, S->t_start[S->obs[i].ti + 1]++;
    for (int i = 0; i < S->nf; i++) S->f_start[i + 1] += S->f_start[i];
    for (int i = 0; i < S->ntr; i++) S->t_start[i + 1] += S->t_start[i];
    int* fc = calloc((size_t)S->nf + 1, sizeof(int));
    int* tc = calloc((size_t)S->ntr + 1, sizeof(int));
    if (!fc || !tc) {
        free(fc), free(tc);
        return false;
    }
    for (int i = 0; i < S->nobs; i++) { // obs are in track order, frames ascending inside a track
        S->f_list[S->f_start[S->obs[i].fi] + fc[S->obs[i].fi]++] = i;
        S->t_list[S->t_start[S->obs[i].ti] + tc[S->obs[i].ti]++] = i;
    }
    free(fc), free(tc);
    return true;
}

static void undistort_all(Solver* S) {
    for (int i = 0; i < S->nobs; i++) tk_unproject(&S->K, S->obs[i].u, S->obs[i].v, &S->obs[i].xn, &S->obs[i].yn);
}

// The observation of track ti on frame fi, -1.
static int obs_of(const Solver* S, int ti, int fi) {
    int lo = S->t_start[ti], hi = S->t_start[ti + 1];
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (S->obs[S->t_list[m]].fi < fi) lo = m + 1;
        else hi = m;
    }
    return lo < S->t_start[ti + 1] && S->obs[S->t_list[lo]].fi == fi ? S->t_list[lo] : -1;
}

static dvec3 cam_center(const double* R, dvec3 t) { return dv3_scale(m3t_mul_v(R, t), -1); }

// --- Rolling shutter (B1) ------------------------------------------------------------------------------------------

// Frames (clip frames) a frame's motion looks for solved neighbors in: the RealScan's 3, a little more for the
// keyframes (every few frames) while the frames between are still unposed
#define TRACK_MOTION_SPAN 6

static void update_motion(Solver* S);

static void set_rolling(Solver* S, double readout, int axis) {
    S->readout = readout > 0 ? readout : 0;
    S->rs_axis = axis;
    for (int i = 0; i < S->nobs; i++)
        S->obs[i].tau = tk_line_time(S->readout, axis, S->obs[i].u, S->obs[i].v, S->c->width, S->c->height);
    memset(S->mo, 0, sizeof(TkMotion) * (size_t)S->nf);
    update_motion(S); // (a solution kept with this time needs its motion: the errors and poses use it)
}

// Each frame's rotation rate and center velocity (per frame) from the solved frames around it (the RealScan's
// velocities(): the nearest before and after within the span, the frame itself when one side has none).
static void update_motion(Solver* S) {
    if (S->readout <= 0) return;
    for (int fi = 0; fi < S->nf; fi++) {
        int a = -1, b = -1;
        for (int k = fi - 1; k >= 0 && S->frames[fi] - S->frames[k] <= S->motion_span; k--)
            if (S->solved[k]) {
                a = k;
                break;
            }
        for (int k = fi + 1; k < S->nf && S->frames[k] - S->frames[fi] <= S->motion_span; k++)
            if (S->solved[k]) {
                b = k;
                break;
            }
        if (a < 0 && S->solved[fi]) a = fi;
        if (b < 0 && S->solved[fi]) b = fi;
        if (a < 0 || b < 0 || a == b) {
            memset(&S->mo[fi], 0, sizeof(TkMotion));
            continue;
        }
        tk_motion_between(S->R[a], S->t[a], S->R[b], S->t[b], (double)(S->frames[b] - S->frames[a]), S->tripod, &S->mo[fi]);
    }
}

static inline const TkMotion* frame_motion(const Solver* S, int fi) { return S->readout > 0 ? &S->mo[fi] : NULL; }

static double reproj_px(const Solver* S, int fi, dvec3 X, const SObs* o) {
    dvec3 Xc = tk_cam_point_rs(S->R[fi], S->t[fi], S->tripod, frame_motion(S, fi), o->tau, X, NULL, NULL);
    double u, v;
    if (!tk_project(&S->K, Xc, &u, &v)) return 1e9;
    return hypot(u - o->u, v - o->v);
}

// --- Two-view geometry ------------------------------------------------------------------------------------------

// E from n >= 8 correspondences (normalized coordinates), with the singular values forced to (s, s, 0).
static bool eight_point(const double* x1, const double* x2, const int* idx, int n, double* E) {
    double A[81];
    memset(A, 0, sizeof A);
    for (int k = 0; k < n; k++) {
        int i = idx ? idx[k] : k;
        double a = x1[i * 2], b = x1[i * 2 + 1], c = x2[i * 2], d = x2[i * 2 + 1];
        double r[9] = { c * a, c * b, c, d * a, d * b, d, a, b, 1 };
        for (int p = 0; p < 9; p++)
            for (int q = 0; q < 9; q++) A[p * 9 + q] += r[p] * r[q];
    }
    double w[9], V[81];
    tk_eigen_sym(A, 9, w, V);
    double F[9];
    for (int p = 0; p < 9; p++) F[p] = V[p * 9 + 0];
    double U[9], s[3], Vv[9];
    tk_svd3(F, U, s, Vv);
    double m = 0.5 * (s[0] + s[1]);
    if (m < 1e-12) return false;
    double D[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 0 }, T[9], Vt[9];
    m3_transpose(Vv, Vt);
    m3_mul(U, D, T);
    m3_mul(T, Vt, E);
    return true;
}

static double sampson(const double* E, const double* p1, const double* p2) {
    dvec3 a = dv3(p1[0], p1[1], 1), b = dv3(p2[0], p2[1], 1);
    dvec3 Ea = m3_mul_v(E, a), Etb = m3t_mul_v(E, b);
    double num = dv3_dot(b, Ea);
    double den = Ea.x * Ea.x + Ea.y * Ea.y + Etb.x * Etb.x + Etb.y * Etb.y;
    return den > 1e-300 ? num * num / den : 1e300;
}

// max_iters: the samples at most (400 for the pairs' evaluation; the reconstruction's pair takes more, B1: with half
// the points inliers 400 samples found 33 to 55 of the 64 inliers, and the solve could start from one point)
static int essential_ransac(Solver* S, const double* x1, const double* x2, int n, double thr, double* E, bool* in,
                            int max_iters) {
    int best = 0;
    double best_cost = DBL_MAX;
    double thr2 = thr * thr;
    int iters = max_iters;
    int idx[8];
    double Ec[9];
    int* lo_idx = malloc(sizeof(int) * (size_t)n);
    for (int it = 0; it < iters; it++) {
        for (int k = 0; k < 8; k++) {
            bool dup;
            do {
                idx[k] = (int)(rnd(S) % (uint32_t)n);
                dup = false;
                for (int q = 0; q < k; q++) dup |= idx[q] == idx[k];
            } while (dup);
        }
        if (!eight_point(x1, x2, idx, 8, Ec)) continue;
        int cnt = 0;
        double cost = 0; // MSAC: the truncated error breaks the ties between models with as many inliers
        for (int i = 0; i < n; i++) {
            double e = sampson(Ec, &x1[i * 2], &x2[i * 2]);
            cnt += e < thr2;
            cost += e < thr2 ? e : thr2;
        }
        if (cnt > best || (cnt == best && cost < best_cost)) {
            // local optimization (LO-RANSAC): a minimal sample of noisy points with little parallax explains only part
            // of the inliers; the fit on its inliers at twice the threshold often explains all of them (0.10: the
            // pair's RANSAC found 36 of 201 where the pair's evaluation had found 201, and the solve fell apart)
            for (int lo = 0; lo < 4 && lo_idx; lo++) {
                int m = 0;
                for (int i = 0; i < n; i++)
                    if (sampson(Ec, &x1[i * 2], &x2[i * 2]) < 4 * thr2) lo_idx[m++] = i;
                double El[9];
                if (m < 8 || !eight_point(x1, x2, lo_idx, m, El)) break;
                int cl = 0;
                for (int i = 0; i < n; i++) cl += sampson(El, &x1[i * 2], &x2[i * 2]) < thr2;
                if (cl <= cnt) break;
                cnt = cl;
                memcpy(Ec, El, sizeof El);
            }
            if (cnt < best) continue;
            if (cnt > best) {
                cost = 0;
                for (int i = 0; i < n; i++) {
                    double e = sampson(Ec, &x1[i * 2], &x2[i * 2]);
                    cost += e < thr2 ? e : thr2;
                }
            }
            best = cnt;
            best_cost = cost;
            memcpy(E, Ec, sizeof Ec);
            double ratio = (double)cnt / n;
            double p = 1 - pow(ratio, 8);
            if (p < 1e-12) p = 1e-12;
            // at least 200 samples (B1): with most points inliers the adaptive count fell to 30 and kept a model with
            // 102 of the 118 inliers a better sample finds (a portrait clip then solved into a focal 12% off)
            int need = (int)(log(0.001) / log(p)) + 1;
            if (need < iters) iters = need > 200 ? need : 200;
        }
    }
    free(lo_idx);
    if (best < 8) return 0;
    // refit on the inliers (local optimization), kept only while it doesn't lose inliers: the algebraic fit on many
    // points can land on a worse model than the sample's
    int* ii = malloc(sizeof(int) * (size_t)n);
    for (int pass = 0; ii && pass < 3; pass++) {
        int m = 0;
        for (int i = 0; i < n; i++)
            if (sampson(E, &x1[i * 2], &x2[i * 2]) < thr2) ii[m++] = i;
        if (m < 8 || !eight_point(x1, x2, ii, m, Ec)) break;
        int cnt = 0;
        for (int i = 0; i < n; i++) cnt += sampson(Ec, &x1[i * 2], &x2[i * 2]) < thr2;
        if (cnt < m) break;
        memcpy(E, Ec, sizeof Ec);
        if (cnt == m) break;
    }
    free(ii);
    best = 0;
    for (int i = 0; i < n; i++) {
        in[i] = sampson(E, &x1[i * 2], &x2[i * 2]) < thr2;
        best += in[i];
    }
    return best;
}

// Point of two normalized rays (DLT, cameras P1 = [I|0], P2 = [R|t]); w < 0 behind.
static dvec3 triangulate2(const double* R, dvec3 t, const double* a, const double* b, bool* front) {
    double P2[12] = { R[0], R[1], R[2], t.x, R[3], R[4], R[5], t.y, R[6], R[7], R[8], t.z };
    double P1[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
    double A[16] = { 0 };
    const double* P[2] = { P1, P2 };
    const double* x[2] = { a, b };
    for (int v = 0; v < 2; v++)
        for (int r = 0; r < 2; r++) {
            double row[4];
            for (int k = 0; k < 4; k++) row[k] = x[v][r] * P[v][8 + k] - P[v][r * 4 + k];
            for (int p = 0; p < 4; p++)
                for (int q = 0; q < 4; q++) A[p * 4 + q] += row[p] * row[q];
        }
    double w[4], V[16];
    tk_eigen_sym(A, 4, w, V);
    double h = V[12];
    if (fabs(h) < 1e-15) h = 1e-15;
    dvec3 X = dv3(V[0] / h, V[4] / h, V[8] / h);
    dvec3 X2 = dv3_add(m3_mul_v(R, X), t);
    *front = X.z > 0 && X2.z > 0;
    return X;
}

static int decompose_essential(const double* E, const double* x1, const double* x2, const bool* in, int n, double* Rout,
                               dvec3* tout) {
    double U[9], s[3], V[9];
    tk_svd3(E, U, s, V);
    if (m3_det(U) < 0)
        for (int r = 0; r < 3; r++) U[r * 3 + 2] = -U[r * 3 + 2];
    if (m3_det(V) < 0)
        for (int r = 0; r < 3; r++) V[r * 3 + 2] = -V[r * 3 + 2];
    double W[9] = { 0, -1, 0, 1, 0, 0, 0, 0, 1 }, Wt[9], Vt[9], T[9];
    m3_transpose(W, Wt);
    m3_transpose(V, Vt);
    double Rs[2][9];
    m3_mul(U, W, T);
    m3_mul(T, Vt, Rs[0]);
    m3_mul(U, Wt, T);
    m3_mul(T, Vt, Rs[1]);
    dvec3 tc = dv3(U[2], U[5], U[8]);
    int best = -1;
    for (int ri = 0; ri < 2; ri++)
        for (int si = 0; si < 2; si++) {
            dvec3 t = si ? dv3_scale(tc, -1) : tc;
            int cnt = 0;
            for (int i = 0; i < n; i++) {
                if (in && !in[i]) continue;
                bool f;
                triangulate2(Rs[ri], t, &x1[i * 2], &x2[i * 2], &f);
                cnt += f;
            }
            if (cnt > best) {
                best = cnt;
                memcpy(Rout, Rs[ri], sizeof(double) * 9);
                *tout = t;
            }
        }
    return best;
}

// Homography (normalized coordinates, 4+ points) by DLT
static bool homography_dlt(const double* x1, const double* x2, const int* idx, int n, double* H) {
    double A[81] = { 0 };
    for (int k = 0; k < n; k++) {
        int i = idx ? idx[k] : k;
        double u = x1[i * 2], v = x1[i * 2 + 1], x = x2[i * 2], y = x2[i * 2 + 1];
        double r0[9] = { -u, -v, -1, 0, 0, 0, x * u, x * v, x };
        double r1[9] = { 0, 0, 0, -u, -v, -1, y * u, y * v, y };
        for (int p = 0; p < 9; p++)
            for (int q = 0; q < 9; q++) A[p * 9 + q] += r0[p] * r0[q] + r1[p] * r1[q];
    }
    double w[9], V[81];
    tk_eigen_sym(A, 9, w, V);
    for (int p = 0; p < 9; p++) H[p] = V[p * 9];
    return fabs(H[8]) > 1e-15 || 1;
}

static double h_err(const double* H, const double* a, const double* b) {
    double z = H[6] * a[0] + H[7] * a[1] + H[8];
    if (fabs(z) < 1e-15) return 1e300;
    double x = (H[0] * a[0] + H[1] * a[1] + H[2]) / z, y = (H[3] * a[0] + H[4] * a[1] + H[5]) / z;
    return (x - b[0]) * (x - b[0]) + (y - b[1]) * (y - b[1]);
}

static int homography_ransac(Solver* S, const double* x1, const double* x2, int n, double thr, double* H) {
    int best = 0;
    double thr2 = thr * thr;
    int idx[4];
    double Hc[9];
    for (int it = 0; it < 200; it++) {
        for (int k = 0; k < 4; k++) {
            bool dup;
            do {
                idx[k] = (int)(rnd(S) % (uint32_t)n);
                dup = false;
                for (int q = 0; q < k; q++) dup |= idx[q] == idx[k];
            } while (dup);
        }
        homography_dlt(x1, x2, idx, 4, Hc);
        int cnt = 0;
        for (int i = 0; i < n; i++) cnt += h_err(Hc, &x1[i * 2], &x2[i * 2]) < thr2;
        if (cnt > best) best = cnt, memcpy(H, Hc, sizeof Hc);
    }
    return best;
}

// Shared observations of two frames: normalized coordinates and the track indices.
static int pair_points(const Solver* S, int fa, int fb, double* x1, double* x2, int* tis) {
    int n = 0;
    for (int k = S->f_start[fa]; k < S->f_start[fa + 1]; k++) {
        const SObs* oa = &S->obs[S->f_list[k]];
        if (oa->out) continue;
        int ob = obs_of(S, oa->ti, fb);
        if (ob < 0 || S->obs[ob].out) continue;
        x1[n * 2] = oa->xn, x1[n * 2 + 1] = oa->yn;
        x2[n * 2] = S->obs[ob].xn, x2[n * 2 + 1] = S->obs[ob].yn;
        if (tis) tis[n] = oa->ti;
        n++;
    }
    return n;
}

typedef struct PairEval {
    int fa, fb;
    int n, inliers, hinliers;
    double parallax_deg;
    double score;
} PairEval;

static int dbl_cmp(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y;
}

static void eval_pair(Solver* S, PairEval* pe) {
    int cap = S->f_start[pe->fa + 1] - S->f_start[pe->fa];
    pe->score = 0;
    if (cap < 8) return;
    double* x1 = malloc(sizeof(double) * 4 * (size_t)cap);
    bool* in = malloc(sizeof(bool) * (size_t)cap);
    double* ang = malloc(sizeof(double) * (size_t)cap);
    if (!x1 || !in || !ang) {
        free(x1), free(in), free(ang);
        return;
    }
    double* x2 = x1 + 2 * cap;
    int n = pair_points(S, pe->fa, pe->fb, x1, x2, NULL);
    pe->n = n;
    if (n >= 8) {
        double E[9], H[9], R[9];
        dvec3 t;
        double thr = S->thr_px / S->K.v[TKI_F];
        pe->inliers = essential_ransac(S, x1, x2, n, thr, E, in, 400);
        pe->hinliers = homography_ransac(S, x1, x2, n, thr, H);
        if (pe->inliers >= 8) {
            decompose_essential(E, x1, x2, in, n, R, &t);
            int m = 0;
            for (int i = 0; i < n; i++) {
                if (!in[i]) continue;
                dvec3 a = dv3_norm(m3_mul_v(R, dv3(x1[i * 2], x1[i * 2 + 1], 1)));
                dvec3 b = dv3_norm(dv3(x2[i * 2], x2[i * 2 + 1], 1));
                double c = dv3_dot(a, b);
                ang[m++] = acos(c > 1 ? 1 : c < -1 ? -1 : c) * 180.0 / M_PI;
            }
            qsort(ang, (size_t)m, sizeof(double), dbl_cmp);
            pe->parallax_deg = m ? ang[m / 2] : 0;
            double par = pe->parallax_deg / 3.0;
            if (par > 1) par = 1;
            double hratio = (double)pe->hinliers / (double)pe->inliers;
            double degenerate = hratio > 0.95 ? 0.25 : 1.0;
            pe->score = pe->inliers * par * degenerate;
        }
    }
    free(x1), free(in), free(ang);
}

typedef struct PairJob {
    Solver* S;
    PairEval* pe;
} PairJob;

static void pair_item(void* arg, int i) {
    PairJob* j = arg;
    Solver local = *j->S; // its own random stream
    local.rng = 0x12345u + (uint32_t)i * 2654435761u;
    eval_pair(&local, &j->pe[i]);
}

// The keyframe pair: the best of up to ~300 pairs of sampled frames. False when nothing has enough tracks.
static bool choose_pair(Solver* S, int* fa, int* fb, double* parallax) {
    int cand[32], nc = 0;
    int good = 0;
    for (int f = 0; f < S->nf; f++) good += S->f_start[f + 1] - S->f_start[f] >= 8;
    if (good < 2) return false;
    int stride = good > 24 ? good / 24 : 1;
    int k = 0;
    for (int f = 0; f < S->nf && nc < 32; f++) {
        if (S->f_start[f + 1] - S->f_start[f] < 8) continue;
        if (k++ % stride == 0) cand[nc++] = f;
    }
    PairEval* pe = malloc(sizeof *pe * (size_t)(nc * nc));
    if (!pe) return false;
    int np = 0;
    for (int a = 0; a < nc; a++)
        for (int b = a + 1; b < nc; b++) {
            if (S->frames[cand[b]] - S->frames[cand[a]] < 3) continue;
            memset(&pe[np], 0, sizeof *pe);
            pe[np].fa = cand[a], pe[np].fb = cand[b];
            np++;
        }
    PairJob j = { S, pe };
    tl_parallel_for(np, pair_item, &j);
    // pairs that share few of the tracks are left out (a lucky handful with parallax is not a start)
    int maxn = 0;
    for (int i = 0; i < np; i++) maxn = pe[i].n > maxn ? pe[i].n : maxn;
    int minn = maxn * 4 / 10 < 60 ? maxn * 4 / 10 : 60;
    if (minn < 8) minn = 8;
    int best = -1;
    for (int i = 0; i < np; i++)
        if (pe[i].score > 0 && pe[i].n >= minn && (best < 0 || pe[i].score > pe[best].score)) best = i;
    double maxpar = 0;
    int bestn = -1;
    for (int i = 0; i < np; i++) {
        if (pe[i].parallax_deg > maxpar) maxpar = pe[i].parallax_deg;
        if (pe[i].inliers >= 8 && (bestn < 0 || pe[i].inliers > pe[bestn].inliers)) bestn = i;
    }
    if (track_debug() && best >= 0)
        printf("  [track] par %d-%d: %d em comum, %d inliers E, %d H, paralaxe %.2f graus (%d pares)\n", pe[best].fa,
               pe[best].fb, pe[best].n, pe[best].inliers, pe[best].hinliers, pe[best].parallax_deg, np);
    bool ok = best >= 0;
    if (ok) {
        *fa = pe[best].fa, *fb = pe[best].fb;
        *parallax = pe[best].parallax_deg;
    } else if (bestn >= 0) {
        *fa = pe[bestn].fa, *fb = pe[bestn].fb;
        *parallax = 0;
        ok = true;
    }
    free(pe);
    return ok;
}

// --- Multi-view ------------------------------------------------------------------------------------------------------

// TLENDER_TRACK_DEBUG: why tracks were not triangulated (few views, behind, error, parallax)
static int g_tri_why[4];

// Triangulates a track from its solved, kept observations. False when too few / too little parallax / bad error
// (*why: 0 few views, 1 behind, 2 error, 3 parallax).
static bool triangulate_plain(Solver* S, int ti, double min_angle_deg, dvec3* out, int* why) {
    *why = -1;
    double A[16] = { 0 };
    int n = 0;
    dvec3 dirs[3];
    int first = -1, last = -1;
    for (int k = S->t_start[ti]; k < S->t_start[ti + 1]; k++) {
        const SObs* o = &S->obs[S->t_list[k]];
        if (o->out || !S->solved[o->fi]) continue;
        const double* R = S->R[o->fi];
        dvec3 t = S->t[o->fi];
        double P[12] = { R[0], R[1], R[2], t.x, R[3], R[4], R[5], t.y, R[6], R[7], R[8], t.z };
        double x[2] = { o->xn, o->yn };
        for (int r = 0; r < 2; r++) {
            double row[4];
            for (int q = 0; q < 4; q++) row[q] = x[r] * P[8 + q] - P[r * 4 + q];
            for (int p = 0; p < 4; p++)
                for (int q = 0; q < 4; q++) A[p * 4 + q] += row[p] * row[q];
        }
        if (first < 0) first = S->t_list[k];
        last = S->t_list[k];
        n++;
    }
    if (n < 2) {
        *why = 0;
        return false;
    }
    // parallax: the rays of the first, middle and last views
    int mid = -1, cnt = 0;
    for (int k = S->t_start[ti]; k < S->t_start[ti + 1]; k++) {
        const SObs* o = &S->obs[S->t_list[k]];
        if (o->out || !S->solved[o->fi]) continue;
        if (cnt++ == n / 2) mid = S->t_list[k];
    }
    int pick[3] = { first, mid, last };
    for (int q = 0; q < 3; q++) {
        const SObs* o = &S->obs[pick[q]];
        dirs[q] = dv3_norm(m3t_mul_v(S->R[o->fi], dv3(o->xn, o->yn, 1)));
    }
    double w[4], V[16];
    tk_eigen_sym(A, 4, w, V);
    double h = V[12];
    if (fabs(h) < 1e-14) return false;
    dvec3 X = dv3(V[0] / h, V[4] / h, V[8] / h);
    // refine by Gauss-Newton on the normalized reprojection
    for (int it = 0; it < 6; it++) {
        double JtJ[9] = { 0 }, Jtr[3] = { 0 };
        for (int k = S->t_start[ti]; k < S->t_start[ti + 1]; k++) {
            const SObs* o = &S->obs[S->t_list[k]];
            if (o->out || !S->solved[o->fi]) continue;
            const double* R = S->R[o->fi];
            dvec3 Xc = dv3_add(m3_mul_v(R, X), S->t[o->fi]);
            if (Xc.z <= 1e-9) continue;
            double iz = 1 / Xc.z, xn = Xc.x * iz, yn = Xc.y * iz;
            double r[2] = { xn - o->xn, yn - o->yn };
            double J[6];
            for (int c = 0; c < 3; c++) {
                J[c] = (R[c] - xn * R[6 + c]) * iz;
                J[3 + c] = (R[3 + c] - yn * R[6 + c]) * iz;
            }
            for (int a = 0; a < 3; a++) {
                Jtr[a] += J[a] * r[0] + J[3 + a] * r[1];
                for (int b = 0; b < 3; b++) JtJ[a * 3 + b] += J[a] * J[b] + J[3 + a] * J[3 + b];
            }
        }
        for (int a = 0; a < 3; a++) JtJ[a * 4] *= 1.0 + 1e-6, JtJ[a * 4] += 1e-12, Jtr[a] = -Jtr[a];
        if (!tk_cholesky_solve(JtJ, Jtr, 3)) break;
        X = dv3_add(X, dv3(Jtr[0], Jtr[1], Jtr[2]));
        if (fabs(Jtr[0]) + fabs(Jtr[1]) + fabs(Jtr[2]) < 1e-12) break;
    }
    // checks: in front, small error, parallax
    for (int k = S->t_start[ti]; k < S->t_start[ti + 1]; k++) {
        const SObs* o = &S->obs[S->t_list[k]];
        if (o->out || !S->solved[o->fi]) continue;
        dvec3 Xc = dv3_add(m3_mul_v(S->R[o->fi], X), S->t[o->fi]);
        if (Xc.z <= 0) {
            *why = 1;
            return false;
        }
        if (reproj_px(S, o->fi, X, o) > 4 * S->thr_px) {
            *why = 2;
            return false;
        }
    }
    double maxang = 0;
    for (int a = 0; a < 3; a++)
        for (int b = a + 1; b < 3; b++) {
            const SObs* oa = &S->obs[pick[a]];
            const SObs* ob = &S->obs[pick[b]];
            dvec3 ca = cam_center(S->R[oa->fi], S->t[oa->fi]), cb = cam_center(S->R[ob->fi], S->t[ob->fi]);
            dvec3 ra = dv3_norm(dv3_sub(X, ca)), rb = dv3_norm(dv3_sub(X, cb));
            double c = dv3_dot(ra, rb);
            double ang = acos(c > 1 ? 1 : c < -1 ? -1 : c) * 180.0 / M_PI;
            if (ang > maxang) maxang = ang;
        }
    (void)dirs;
    if (maxang < min_angle_deg) {
        *why = 3;
        return false;
    }
    *out = X;
    return true;
}

// The point of two observations (DLT on their poses)
static bool tri_two(const Solver* S, const SObs* a, const SObs* b, dvec3* X) {
    double A[16] = { 0 };
    const SObs* ob[2] = { a, b };
    for (int v = 0; v < 2; v++) {
        const double* R = S->R[ob[v]->fi];
        dvec3 t = S->t[ob[v]->fi];
        double P[12] = { R[0], R[1], R[2], t.x, R[3], R[4], R[5], t.y, R[6], R[7], R[8], t.z };
        double x[2] = { ob[v]->xn, ob[v]->yn };
        for (int r = 0; r < 2; r++) {
            double row[4];
            for (int q = 0; q < 4; q++) row[q] = x[r] * P[8 + q] - P[r * 4 + q];
            for (int i = 0; i < 4; i++)
                for (int q = 0; q < 4; q++) A[i * 4 + q] += row[i] * row[q];
        }
    }
    double w[4], V[16];
    tk_eigen_sym(A, 4, w, V);
    if (fabs(V[12]) < 1e-14) return false;
    *X = dv3(V[0] / V[12], V[4] / V[12], V[8] / V[12]);
    return true;
}

// A track's point, robustly (B1, as COLMAP's): the plain triangulation first; when a few of its observations are off
// (a tracker that slipped for a while, a marker on an occlusion edge) the whole track used to be refused (the
// corridor clip: 496 of 837 trackers). Then the point of the pair of views that most observations agree with (within
// twice the outlier limit), and the plain triangulation again on those: the others leave the solve. At least 80% of
// the views and 4 of them must agree (60% let wrong points in early, with few frames posed).
static bool triangulate_track(Solver* S, int ti, double min_angle_deg, dvec3* out) {
    int why;
    if (triangulate_plain(S, ti, min_angle_deg, out, &why)) return true;
    if (why != 1 && why != 2) {
        if (why >= 0) g_tri_why[why]++;
        return false;
    }
    int n = 0;
    for (int k = S->t_start[ti]; k < S->t_start[ti + 1]; k++) {
        const SObs* o = &S->obs[S->t_list[k]];
        n += !o->out && S->solved[o->fi];
    }
    int* ids = n >= 4 ? malloc(sizeof(int) * (size_t)n) : NULL;
    bool* was = n >= 3 ? malloc(sizeof(bool) * (size_t)n) : NULL;
    if (!ids || !was) {
        free(ids), free(was);
        g_tri_why[why]++;
        return false;
    }
    int m = 0;
    for (int k = S->t_start[ti]; k < S->t_start[ti + 1]; k++) {
        const SObs* o = &S->obs[S->t_list[k]];
        if (!o->out && S->solved[o->fi]) ids[m++] = S->t_list[k];
    }
    int best = 0;
    dvec3 bestX = dv3(0, 0, 0);
    double lim = 2 * S->thr_px;
    for (int trial = 0; trial < 40; trial++) {
        int a, b;
        if (trial == 0) a = 0, b = n - 1;
        else if (trial == 1) a = 0, b = n / 2;
        else if (trial == 2) a = n / 2, b = n - 1;
        else {
            a = (int)(rnd(S) % (uint32_t)n), b = (int)(rnd(S) % (uint32_t)n);
            if (a == b) continue;
        }
        dvec3 X;
        if (!tri_two(S, &S->obs[ids[a]], &S->obs[ids[b]], &X)) continue;
        int cnt = 0;
        for (int i = 0; i < n; i++) {
            const SObs* o = &S->obs[ids[i]];
            dvec3 Xc = dv3_add(m3_mul_v(S->R[o->fi], X), S->t[o->fi]);
            cnt += Xc.z > 0 && reproj_px(S, o->fi, X, o) < lim;
        }
        if (cnt > best) best = cnt, bestX = X;
        if (best == n) break;
    }
    bool ok = false;
    if (best >= 4 && best * 10 >= n * 8) {
        for (int i = 0; i < n; i++) { // the views that disagree leave (kept if the track is refused after all)
            SObs* o = &S->obs[ids[i]];
            was[i] = o->out;
            dvec3 Xc = dv3_add(m3_mul_v(S->R[o->fi], bestX), S->t[o->fi]);
            if (!(Xc.z > 0 && reproj_px(S, o->fi, bestX, o) < lim)) o->out = true;
        }
        int why2;
        ok = triangulate_plain(S, ti, min_angle_deg, out, &why2);
        if (!ok)
            for (int i = 0; i < n; i++) S->obs[ids[i]].out = was[i];
    }
    if (!ok) g_tri_why[why]++;
    free(ids), free(was);
    return ok;
}

// Tripod: a track's direction (mean of its rays in the world)
static bool direction_track(Solver* S, int ti, dvec3* out) {
    dvec3 s = dv3(0, 0, 0);
    int n = 0;
    for (int k = S->t_start[ti]; k < S->t_start[ti + 1]; k++) {
        const SObs* o = &S->obs[S->t_list[k]];
        if (o->out || !S->solved[o->fi]) continue;
        s = dv3_add(s, dv3_norm(m3t_mul_v(S->R[o->fi], dv3(o->xn, o->yn, 1))));
        n++;
    }
    if (n < 2) return false;
    *out = dv3_norm(s);
    return true;
}

// Robust pose refinement of a frame against the bundles (pixels, Huber), from R / t. Returns the inliers.
static int pose_refine(const Solver* S, int fi, double* R, dvec3* t, int iterations, double* rms_out) {
    double huber = S->thr_px;
    int inl = 0;
    for (int it = 0; it < iterations; it++) {
        double JtJ[36] = { 0 }, Jtr[6] = { 0 };
        int nobs = 0;
        double cost = 0;
        int cd = S->tripod ? 3 : 6;
        for (int k = S->f_start[fi]; k < S->f_start[fi + 1]; k++) {
            const SObs* o = &S->obs[S->f_list[k]];
            if (o->out || !S->has_X[o->ti]) continue;
            double E[9];
            dvec3 RX;
            dvec3 Xc = tk_cam_point_rs(R, *t, S->tripod, frame_motion(S, fi), o->tau, S->X[o->ti], E, &RX);
            TkProj pr;
            if (!tk_project_full(&S->K, S->K.v[TKI_F], Xc, true, &pr)) continue;
            double ex = pr.u - o->u, ey = pr.v - o->v;
            double e = sqrt(ex * ex + ey * ey);
            double w = e <= huber ? 1 : huber / e;
            cost += e <= huber ? e * e : 2 * huber * e - huber * huber;
            double D[6]; // d(u, v) / d(the point before the rolling shutter's E)
            for (int row = 0; row < 2; row++)
                for (int c = 0; c < 3; c++)
                    D[row * 3 + c] = pr.D[row * 3] * E[c] + pr.D[row * 3 + 1] * E[3 + c] + pr.D[row * 3 + 2] * E[6 + c];
            double Sk[9] = { 0, RX.z, -RX.y, -RX.z, 0, RX.x, RX.y, -RX.x, 0 };
            double J[12];
            for (int row = 0; row < 2; row++) {
                for (int c = 0; c < 3; c++)
                    J[row * 6 + c] = D[row * 3] * Sk[c] + D[row * 3 + 1] * Sk[3 + c] + D[row * 3 + 2] * Sk[6 + c];
                for (int c = 0; c < 3; c++) J[row * 6 + 3 + c] = D[row * 3 + c];
            }
            double r[2] = { ex, ey };
            for (int a = 0; a < cd; a++) {
                Jtr[a] += w * (J[a] * r[0] + J[6 + a] * r[1]);
                for (int b = 0; b < cd; b++) JtJ[a * cd + b] += w * (J[a] * J[b] + J[6 + a] * J[6 + b]);
            }
            nobs++;
        }
        if (nobs < 3) return 0;
        for (int a = 0; a < cd; a++) JtJ[a * cd + a] = JtJ[a * cd + a] * 1.001 + 1e-9, Jtr[a] = -Jtr[a];
        if (!tk_cholesky_solve(JtJ, Jtr, cd)) break;
        double dR[9], Rn[9];
        m3_from_rotvec(dv3(Jtr[0], Jtr[1], Jtr[2]), dR);
        m3_mul(dR, R, Rn);
        memcpy(R, Rn, sizeof Rn);
        if (!S->tripod) *t = dv3_add(*t, dv3(Jtr[3], Jtr[4], Jtr[5]));
        double step = fabs(Jtr[0]) + fabs(Jtr[1]) + fabs(Jtr[2]);
        if (step < 1e-10) break;
        (void)cost;
    }
    tk_orthonormalize(R, R);
    double sum = 0;
    inl = 0;
    for (int k = S->f_start[fi]; k < S->f_start[fi + 1]; k++) {
        const SObs* o = &S->obs[S->f_list[k]];
        if (o->out || !S->has_X[o->ti]) continue;
        dvec3 Xc = tk_cam_point_rs(R, *t, S->tripod, frame_motion(S, fi), o->tau, S->X[o->ti], NULL, NULL);
        double u, v;
        if (!tk_project(&S->K, Xc, &u, &v)) continue;
        double e = hypot(u - o->u, v - o->v);
        if (e < 2 * S->thr_px) inl++, sum += e * e;
    }
    if (rms_out) *rms_out = inl ? sqrt(sum / inl) : 1e9;
    return inl;
}

// DLT PnP in RANSAC (normalized coordinates); writes R / t when found.
static bool pnp_dlt_ransac(Solver* S, int fi, double* Rout, dvec3* tout) {
    int cap = S->f_start[fi + 1] - S->f_start[fi];
    int* ids = malloc(sizeof(int) * (size_t)(cap + 1));
    if (!ids) return false;
    int n = 0;
    for (int k = S->f_start[fi]; k < S->f_start[fi + 1]; k++) {
        const SObs* o = &S->obs[S->f_list[k]];
        if (!o->out && S->has_X[o->ti]) ids[n++] = S->f_list[k];
    }
    bool found = false;
    int best = 0;
    if (n >= 6) {
        // normalization of the 3D points
        dvec3 m = dv3(0, 0, 0);
        for (int i = 0; i < n; i++) m = dv3_add(m, S->X[S->obs[ids[i]].ti]);
        m = dv3_scale(m, 1.0 / n);
        double sc = 0;
        for (int i = 0; i < n; i++) sc += dv3_len(dv3_sub(S->X[S->obs[ids[i]].ti], m));
        sc = sc > 0 ? sqrt(3.0) * n / sc : 1;
        for (int it = 0; it < 300; it++) {
            int pick[6];
            for (int k = 0; k < 6; k++) {
                bool dup;
                do {
                    pick[k] = (int)(rnd(S) % (uint32_t)n);
                    dup = false;
                    for (int q = 0; q < k; q++) dup |= pick[q] == pick[k];
                } while (dup);
            }
            double A[144] = { 0 };
            for (int k = 0; k < 6; k++) {
                const SObs* o = &S->obs[ids[pick[k]]];
                dvec3 X = dv3_scale(dv3_sub(S->X[o->ti], m), sc);
                double r0[12] = { X.x, X.y, X.z, 1, 0, 0, 0, 0, -o->xn * X.x, -o->xn * X.y, -o->xn * X.z, -o->xn };
                double r1[12] = { 0, 0, 0, 0, X.x, X.y, X.z, 1, -o->yn * X.x, -o->yn * X.y, -o->yn * X.z, -o->yn };
                for (int p = 0; p < 12; p++)
                    for (int q = 0; q < 12; q++) A[p * 12 + q] += r0[p] * r0[q] + r1[p] * r1[q];
            }
            double w[12], V[144];
            tk_eigen_sym(A, 12, w, V);
            double P[12];
            for (int p = 0; p < 12; p++) P[p] = V[p * 12];
            double M[9] = { P[0], P[1], P[2], P[4], P[5], P[6], P[8], P[9], P[10] };
            double U[9], s[3], Vv[9];
            tk_svd3(M, U, s, Vv);
            double scale = (s[0] + s[1] + s[2]) / 3;
            if (scale < 1e-12) continue;
            double sign = m3_det(M) < 0 ? -1 : 1;
            double R[9];
            for (int k = 0; k < 9; k++) M[k] *= sign;
            tk_orthonormalize(M, R);
            // P maps normalized points: x ~ R (sc (X - m)) + p4 / scale  ->  t = p4 / scale - sc R m ... with sc folded:
            dvec3 p4 = dv3(P[3] * sign / scale, P[7] * sign / scale, P[11] * sign / scale);
            // x ~ M (sc (X - m)) + p4 = sc R X + (p4 - sc R m): divide by sc
            dvec3 t = dv3_scale(dv3_sub(p4, dv3_scale(m3_mul_v(R, m), sc)), 1.0 / sc);
            int cnt = 0;
            for (int i = 0; i < n; i++) {
                const SObs* o = &S->obs[ids[i]];
                dvec3 Xc = dv3_add(m3_mul_v(R, S->X[o->ti]), t);
                double u, v;
                if (tk_project(&S->K, Xc, &u, &v) && hypot(u - o->u, v - o->v) < 2 * S->thr_px) cnt++;
            }
            if (cnt > best) {
                best = cnt;
                memcpy(Rout, R, sizeof R);
                *tout = t;
                found = true;
            }
        }
    }
    free(ids);
    return found && best >= 6;
}

// Registers a frame: from the nearest solved frame's pose, else by PnP. True when its pose is good.
static bool register_pose(Solver* S, int fi, double* Rout, dvec3* tout) {
    int near = -1;
    for (int d = 1; d < S->nf && near < 0; d++) {
        if (fi - d >= 0 && S->solved[fi - d]) near = fi - d;
        else if (fi + d < S->nf && S->solved[fi + d]) near = fi + d;
    }
    double R[9];
    dvec3 t = dv3(0, 0, 0);
    double rms = 1e9;
    int inl = 0;
    int nX = 0;
    for (int k = S->f_start[fi]; k < S->f_start[fi + 1]; k++) nX += !S->obs[S->f_list[k]].out && S->has_X[S->obs[S->f_list[k]].ti];
    int need = S->tripod ? 3 : 6;
    if (nX < need) return false;
    if (near >= 0) {
        memcpy(R, S->R[near], sizeof R);
        t = S->t[near];
        inl = pose_refine(S, fi, R, &t, 25, &rms);
    }
    if ((inl < need || rms > 2 * S->thr_px || inl < nX / 2) && !S->tripod) {
        double R2[9];
        dvec3 t2;
        if (pnp_dlt_ransac(S, fi, R2, &t2)) {
            double rms2 = 1e9;
            int inl2 = pose_refine(S, fi, R2, &t2, 25, &rms2);
            if (inl2 > inl || (inl2 == inl && rms2 < rms)) memcpy(R, R2, sizeof R), t = t2, inl = inl2, rms = rms2;
        }
    }
    if (inl < need || inl < nX / 3 || rms > 3 * S->thr_px) {
        if (track_debug() && getenv("TLENDER_TRACK_DEBUG_POSE"))
            printf("  [track] quadro %d recusado: %d pontos, %d inliers, rms %.2f px (vizinho %d)\n", S->frames[fi], nX,
                   inl, rms, near >= 0 ? S->frames[near] : -1);
        return false;
    }
    memcpy(Rout, R, sizeof R);
    *tout = S->tripod ? dv3(0, 0, 0) : t;
    return true;
}

static bool register_frame(Solver* S, int fi) {
    double R[9];
    dvec3 t;
    if (!register_pose(S, fi, R, &t)) return false;
    memcpy(S->R[fi], R, sizeof R);
    S->t[fi] = t;
    S->solved[fi] = true;
    return true;
}

static void triangulate_new(Solver* S, double min_angle) {
    for (int ti = 0; ti < S->ntr; ti++) {
        if (S->has_X[ti]) continue;
        dvec3 X;
        if (S->tripod ? direction_track(S, ti, &X) : triangulate_track(S, ti, min_angle, &X)) {
            S->X[ti] = X;
            S->has_X[ti] = true;
        }
    }
}

// Bundle adjustment of the solved frames and bundles; fix: the frame whose pose is held (gauge; -1 none: the pose
// priors hold it). The rolling shutter's motion is taken from the poses first and held during the adjustment.
static bool run_ba(Solver* S, int fix, const bool* refine, int iterations, double* rms) {
    update_motion(S);
    int* cam_of = malloc(sizeof(int) * (size_t)S->nf);
    int* pt_of = malloc(sizeof(int) * (size_t)S->ntr);
    TkProblem p;
    memset(&p, 0, sizeof p);
    p.cams = malloc(sizeof(TkCam) * (size_t)S->nf);
    p.pts = malloc(sizeof(TkPoint) * (size_t)S->ntr);
    p.obs = malloc(sizeof(TkObs) * (size_t)S->nobs);
    TkMotion* mo = S->readout > 0 ? malloc(sizeof(TkMotion) * (size_t)S->nf) : NULL;
    TkPosePrior* pp = S->prior ? malloc(sizeof(TkPosePrior) * (size_t)S->nf) : NULL;
    bool ok = cam_of && pt_of && p.cams && p.pts && p.obs && (mo || S->readout <= 0) && (pp || !S->prior);
    if (ok) {
        for (int f = 0; f < S->nf; f++) {
            cam_of[f] = -1;
            if (!S->solved[f]) continue;
            TkCam* c = &p.cams[p.ncam];
            memcpy(c->R, S->R[f], sizeof c->R);
            c->t = S->t[f];
            c->fixed = f == fix;
            if (mo) mo[p.ncam] = S->mo[f];
            if (pp) pp[p.ncam] = S->prior[f];
            cam_of[f] = p.ncam++;
        }
        for (int ti = 0; ti < S->ntr; ti++) {
            pt_of[ti] = -1;
            if (!S->has_X[ti]) continue;
            p.pts[p.npt].X = S->X[ti];
            p.pts[p.npt].fixed = false;
            pt_of[ti] = p.npt++;
        }
        for (int i = 0; i < S->nobs; i++) {
            const SObs* o = &S->obs[i];
            if (o->out || cam_of[o->fi] < 0 || pt_of[o->ti] < 0) continue;
            TkObs* b = &p.obs[p.nobs++];
            b->cam = cam_of[o->fi], b->pt = pt_of[o->ti];
            b->u = o->u, b->v = o->v;
            b->w = S->tw[o->ti];
            b->tau = o->tau;
        }
        p.K = S->K;
        p.motion = mo;
        p.prior = pp;
        p.prior_rot = S->prior_rot, p.prior_pos = S->prior_pos;
        p.k_prior = S->k_prior;
        memcpy(p.k_sigma, S->k_sigma, sizeof p.k_sigma);
        for (int k = 0; k < TKI_COUNT; k++) p.refine[k] = refine ? refine[k] : false;
        p.tripod = S->tripod;
        p.huber = S->thr_px;
        TkBaResult res;
        ok = tk_bundle_adjust(&p, iterations, S->cancel, &res);
        if (ok) {
            for (int f = 0; f < S->nf; f++)
                if (cam_of[f] >= 0) memcpy(S->R[f], p.cams[cam_of[f]].R, sizeof(double) * 9), S->t[f] = p.cams[cam_of[f]].t;
            for (int ti = 0; ti < S->ntr; ti++)
                if (pt_of[ti] >= 0) S->X[ti] = p.pts[pt_of[ti]].X;
            S->K = p.K;
            if (rms) *rms = res.final_rms;
        }
    }
    free(cam_of), free(pt_of), free(p.cams), free(p.pts), free(p.obs), free(mo), free(pp);
    return ok;
}

// Drops observations far off and the bundles that lost too many; returns how many were dropped.
static int drop_outliers(Solver* S, double thr) {
    int dropped = 0;
    for (int i = 0; i < S->nobs; i++) {
        SObs* o = &S->obs[i];
        if (o->out || !S->solved[o->fi] || !S->has_X[o->ti]) continue;
        if (reproj_px(S, o->fi, S->X[o->ti], o) > thr) o->out = true, dropped++;
    }
    for (int ti = 0; ti < S->ntr; ti++) {
        if (!S->has_X[ti]) continue;
        int kept = 0;
        for (int k = S->t_start[ti]; k < S->t_start[ti + 1]; k++) {
            const SObs* o = &S->obs[S->t_list[k]];
            kept += !o->out && S->solved[o->fi];
        }
        if (kept < 2) S->has_X[ti] = false;
    }
    return dropped;
}

// Whole tracks that drifted (a corner on an occlusion edge slides along it, a pattern that changed): their mean error
// is far above the others'. All their observations leave the solve.
static int drop_bad_tracks(Solver* S, double thr) {
    double* te = malloc(sizeof(double) * (size_t)S->ntr);
    double* sorted = malloc(sizeof(double) * (size_t)S->ntr);
    if (!te || !sorted) {
        free(te), free(sorted);
        return 0;
    }
    int nt = 0;
    for (int ti = 0; ti < S->ntr; ti++) {
        te[ti] = -1;
        if (!S->has_X[ti]) continue;
        double s = 0;
        int n = 0;
        for (int k = S->t_start[ti]; k < S->t_start[ti + 1]; k++) {
            const SObs* o = &S->obs[S->t_list[k]];
            if (o->out || !S->solved[o->fi]) continue;
            double e = reproj_px(S, o->fi, S->X[ti], o);
            if (e < 1e8) s += e, n++;
        }
        if (n) te[ti] = s / n, sorted[nt++] = te[ti];
    }
    int dropped = 0;
    if (nt >= 8) {
        qsort(sorted, (size_t)nt, sizeof(double), dbl_cmp);
        double med = sorted[nt / 2];
        double limit = fmax(thr, 4.0 * med);
        for (int ti = 0; ti < S->ntr; ti++) {
            if (te[ti] <= limit) continue;
            for (int k = S->t_start[ti]; k < S->t_start[ti + 1]; k++) S->obs[S->t_list[k]].out = true;
            S->has_X[ti] = false;
            dropped++;
        }
    }
    free(te), free(sorted);
    return dropped;
}

static double mean_error(const Solver* S, int* count) {
    double s = 0;
    int n = 0;
    for (int i = 0; i < S->nobs; i++) {
        const SObs* o = &S->obs[i];
        if (o->out || !S->solved[o->fi] || !S->has_X[o->ti]) continue;
        double e = reproj_px(S, o->fi, S->X[o->ti], o);
        if (e > 1e8) continue;
        s += e, n++;
    }
    if (count) *count = n;
    return n ? s / n : 1e9;
}

// --- The pipeline ----------------------------------------------------------------------------------------------------

typedef struct NonKeyJob {
    Solver* S;
    const int* frames;
    double (*R)[9];
    dvec3* t;
    bool* ok;
} NonKeyJob;

// Poses a frame between the keyframes against the bundles; the shared state is only read (solved[] changes after).
static void nonkey_item(void* arg, int i) {
    NonKeyJob* j = arg;
    Solver local = *j->S;
    int fi = j->frames[i];
    local.rng = 0xABCDu + (uint32_t)fi * 2246822519u; // a worker's own random stream (the PnP's RANSAC)
    j->ok[i] = register_pose(&local, fi, j->R[i], &j->t[i]);
}

// Grows the solution over the frames still unposed (the 0.10 bug: good tracks starting mid-clip left the frames before
// unsolved, the camera still there). The keyframes from the pair only see the tracks triangulated at 1 degree; a stretch
// whose tracks are short and hand over to each other needs the frames posed one at a time outward from the solved
// ones (backward and forward), each new frame triangulating the tracks it shares with its neighbors, at smaller
// parallax in later rounds (far or barely seen points still fix the pose), a bundle adjustment as it grows.
static void grow(Solver* S, int fix) {
    static const double angles[] = { 1.0, 0.5, 0.25, 0.1 };
    int solved = 0;
    for (int f = 0; f < S->nf; f++) solved += S->solved[f];
    int last_ba = solved;
    for (int round = 0; round < 4 && solved < S->nf; round++) {
        double ang = S->tripod ? 0 : angles[round];
        triangulate_new(S, ang);
        bool progress = true;
        while (progress && solved < S->nf) {
            if (track_cancelled(S->cancel)) return;
            progress = false;
            for (int f = 0; f < S->nf; f++) {
                if (S->solved[f]) continue;
                bool next = (f > 0 && S->solved[f - 1]) || (f + 1 < S->nf && S->solved[f + 1]);
                if (!next || !register_frame(S, f)) continue;
                solved++;
                progress = true;
                triangulate_new(S, ang);
                // backward: keep walking down from here in this pass (the loop goes up)
                for (int g = f - 1; g >= 0 && !S->solved[g]; g--) {
                    if (!register_frame(S, g)) break;
                    solved++;
                    triangulate_new(S, ang);
                }
                if (solved >= last_ba + 8 && solved >= last_ba + last_ba / 10) {
                    run_ba(S, fix, NULL, 6, NULL);
                    drop_outliers(S, 6 * S->thr_px);
                    last_ba = solved;
                }
            }
        }
        if (track_debug())
            printf("  [track] crescer (%.2f graus): %d de %d quadros, %.2f s\n", ang, solved, S->nf, tl_time_seconds());
    }
    if (solved > last_ba) run_ba(S, fix, NULL, 8, NULL);
}

// The reconstruction from an initial pair; focal fixed unless the BA refines it. Returns the mean error.
static double reconstruct(Solver* S, int fa, int fb, int step, bool full, const bool* refine) {
    // (B1) its own random stream: of the pair, the step, the mode, the try and the focal (the sweep's fields of view)
    S->rng = S->seed ^ ((uint32_t)(fa * 73856093u) + (uint32_t)(fb * 19349663u) + (uint32_t)step * 83492791u +
                        (full ? 0x5bd1e995u : 0u) + (uint32_t)S->attempt * 2654435761u + (uint32_t)(S->K.v[TKI_F] * 16.0));
    if (!S->rng) S->rng = 0x9E3779B9u;
    memset(S->solved, 0, sizeof(bool) * (size_t)S->nf);
    memset(S->has_X, 0, sizeof(bool) * (size_t)S->ntr);
    for (int i = 0; i < S->nobs; i++) S->obs[i].out = false;
    undistort_all(S);
    int cap = S->f_start[fa + 1] - S->f_start[fa];
    double* x1 = malloc(sizeof(double) * 4 * (size_t)(cap + 1));
    int* tis = malloc(sizeof(int) * (size_t)(cap + 1));
    bool* in = malloc(sizeof(bool) * (size_t)(cap + 1));
    if (!x1 || !tis || !in) {
        free(x1), free(tis), free(in);
        return 1e9;
    }
    double* x2 = x1 + 2 * (cap + 1);
    int n = pair_points(S, fa, fb, x1, x2, tis);
    double thr = S->thr_px / S->K.v[TKI_F];
    m3_identity(S->R[fa]);
    S->t[fa] = dv3(0, 0, 0);
    if (S->tripod) {
        double H[9];
        int hin = n >= 4 ? homography_ransac(S, x1, x2, n, thr, H) : 0;
        if (hin < 4) {
            free(x1), free(tis), free(in);
            return 1e9;
        }
        double R[9];
        tk_orthonormalize(H, R);
        if (m3_det(H) < 0) { // H up to sign
            for (int k = 0; k < 9; k++) H[k] = -H[k];
            tk_orthonormalize(H, R);
        }
        memcpy(S->R[fb], R, sizeof R);
        S->t[fb] = dv3(0, 0, 0);
    } else {
        double E[9], R[9];
        dvec3 t;
        // a few RANSAC runs, the one whose pose puts the most inliers in front of both cameras (B1): a narrow view
        // (a small object) or a sample that explains most points but not all gives an essential matrix whose
        // decomposition leaves half the points behind, and the reconstruction starts from nothing or a wrong focal
        int ninl = 0, front = -1;
        bool* in2 = malloc(sizeof(bool) * (size_t)(cap + 1));
        for (int run = 0; run < 4 && n >= 8; run++) {
            double Er[9], Rr[9];
            dvec3 tr;
            bool* ir = run == 0 || !in2 ? in : in2;
            int ni = essential_ransac(S, x1, x2, n, thr, Er, ir, 1000);
            if (ni < 8) continue;
            int fr = decompose_essential(Er, x1, x2, ir, n, Rr, &tr);
            if (fr > front || (fr == front && ni > ninl)) {
                front = fr, ninl = ni;
                memcpy(E, Er, sizeof Er), memcpy(R, Rr, sizeof Rr), t = tr;
                if (ir != in) memcpy(in, ir, sizeof(bool) * (size_t)n);
            }
            if (!in2) break;
        }
        free(in2);
        if (ninl < 8) {
            free(x1), free(tis), free(in);
            return 1e9;
        }
        if (track_debug()) {
            // the pair's reprojection with this R, t (normalized -> px)
            double se = 0;
            int ne = 0;
            for (int i = 0; i < n; i++) {
                if (!in[i]) continue;
                bool f;
                dvec3 X = triangulate2(R, t, &x1[i * 2], &x2[i * 2], &f);
                dvec3 X2 = dv3_add(m3_mul_v(R, X), t);
                if (X.z <= 0 || X2.z <= 0) continue;
                double e1 = hypot(X.x / X.z - x1[i * 2], X.y / X.z - x1[i * 2 + 1]);
                double e2 = hypot(X2.x / X2.z - x2[i * 2], X2.y / X2.z - x2[i * 2 + 1]);
                se += (e1 + e2) * 0.5 * S->K.v[TKI_F], ne++;
            }
            printf("  [track] E: %d de %d inliers, %d na frente, erro do par %.3f px\n", ninl, n, front,
                   ne ? se / ne : -1.0);
        }
        memcpy(S->R[fb], R, sizeof R);
        S->t[fb] = dv3_norm(t);
        for (int i = 0; i < n; i++) {
            if (!in[i]) {
                int o = obs_of(S, tis[i], fb);
                if (o >= 0) S->obs[o].out = true;
            }
        }
    }
    free(x1), free(tis), free(in);
    S->solved[fa] = S->solved[fb] = true;
    triangulate_new(S, S->tripod ? 0 : S->ang_pair);
    int nb = 0;
    for (int ti = 0; ti < S->ntr; ti++) nb += S->has_X[ti];
    if (track_debug()) printf("  [track] reconstruct %d-%d passo %d: %d pontos iniciais\n", fa, fb, step, nb);
    if (nb < (S->tripod ? 4 : 6)) return 1e9;
    double rms;
    run_ba(S, fa, NULL, 15, &rms);
    // the linear essential matrix is a little off: the pair refined by the bundle adjustment triangulates the tracks
    // it rejected (too much error) the first time
    for (int pass = 0; pass < 2; pass++) {
        int before = 0, after = 0;
        for (int ti = 0; ti < S->ntr; ti++) before += S->has_X[ti];
        triangulate_new(S, S->tripod ? 0 : S->ang_pair);
        for (int ti = 0; ti < S->ntr; ti++) after += S->has_X[ti];
        if (after == before) break;
        run_ba(S, fa, NULL, 10, &rms);
        if (track_debug()) printf("  [track] par refinado: %d pontos\n", after);
    }
    // Keyframes: every `step` frames out from the pair, both ends included
    int* order = malloc(sizeof(int) * (size_t)S->nf * 2);
    if (!order) return 1e9;
    int no = 0;
    for (int f = fa + 1; f < fb; f++)
        if ((f - fa) % step == 0) order[no++] = f;
    for (int f = fb + 1; f < S->nf; f++)
        if ((f - fb) % step == 0 || f == S->nf - 1) order[no++] = f;
    for (int f = fa - 1; f >= 0; f--)
        if ((fa - f) % step == 0 || f == 0) order[no++] = f;
    int last_ba = 2, solved = 2;
    for (int k = 0; k < no; k++) {
        if (track_cancelled(S->cancel)) break;
        int f = order[k];
        if (S->solved[f]) continue;
        if (register_frame(S, f)) {
            solved++;
            triangulate_new(S, S->tripod ? 0 : S->ang_key);
            if (solved >= last_ba + 3 && solved >= (last_ba * 5) / 4) {
                run_ba(S, fa, NULL, 8, NULL);
                drop_outliers(S, 6 * S->thr_px);
                last_ba = solved;
            }
        }
        if (full) task_step(0.15f + 0.45f * (float)(k + 1) / (float)no);
        else task_pump(); // the focal search: many coarse solves, each keyframe redraws the window
    }
    free(order);
    run_ba(S, fa, refine, full ? 20 : 10, NULL);
    if (full) {
        // The frames between: posed against the bundles in parallel
        int* rest = malloc(sizeof(int) * (size_t)S->nf);
        int nr = 0;
        for (int f = 0; rest && f < S->nf; f++)
            if (!S->solved[f]) rest[nr++] = f;
        if (rest && nr) {
            NonKeyJob j = { S, rest, malloc(sizeof(double) * 9 * (size_t)nr), malloc(sizeof(dvec3) * (size_t)nr),
                            calloc((size_t)nr, sizeof(bool)) };
            if (j.R && j.t && j.ok) {
                tl_parallel_for(nr, nonkey_item, &j);
                for (int i = 0; i < nr; i++) {
                    if (!j.ok[i]) continue;
                    memcpy(S->R[rest[i]], j.R[i], sizeof(double) * 9);
                    S->t[rest[i]] = j.t[i];
                    S->solved[rest[i]] = true;
                }
            }
            free(j.R), free(j.t), free(j.ok);
            // frames that failed (gaps): try once more sequentially now that neighbors exist
            for (int i = 0; i < nr; i++)
                if (!S->solved[rest[i]]) register_frame(S, rest[i]);
        }
        free(rest);
        grow(S, fa);
        task_step(0.7f);
        triangulate_new(S, S->tripod ? 0 : S->ang_key);
        run_ba(S, fa, refine, 25, NULL);
        task_step(0.85f);
        drop_outliers(S, S->thr_px * 2.5);
        int bad = drop_bad_tracks(S, S->thr_px);
        triangulate_new(S, S->tripod ? 0 : S->ang_key);
        run_ba(S, fa, refine, 20, NULL);
        bad += drop_bad_tracks(S, S->thr_px);
        drop_outliers(S, S->thr_px * 2);
        run_ba(S, fa, refine, 10, NULL);
        if (track_debug()) printf("  [track] %d trackers que derivaram fora, %.2f s\n", bad, tl_time_seconds());
    }
    if (track_debug()) {
        int ns = 0, nx = 0;
        for (int f = 0; f < S->nf; f++) ns += S->solved[f];
        for (int ti = 0; ti < S->ntr; ti++) nx += S->has_X[ti];
        printf("  [track] %d de %d quadros, erro %.4f px, %d pontos de %d trackers\n", ns, S->nf, mean_error(S, NULL), nx,
               S->ntr);
        memset(g_tri_why, 0, sizeof g_tri_why);
        for (int ti = 0; !S->tripod && ti < S->ntr; ti++) { // counted only (nothing added)
            dvec3 X;
            int why;
            if (!S->has_X[ti] && !triangulate_plain(S, ti, 1.0, &X, &why) && why >= 0) g_tri_why[why]++;
        }
        printf("  [track] recusas: %d com menos de 2 vistas, %d atrás, %d erro > %.1f px, %d paralaxe < 1 grau\n",
               g_tri_why[0], g_tri_why[1], g_tri_why[2], 4 * S->thr_px, g_tri_why[3]);
    }
    return mean_error(S, NULL);
}

// --- B1: the rolling shutter's estimate and the pose priors -----------------------------------------------------------

typedef struct SolverSnap {
    double (*R)[9];
    dvec3* t;
    bool* solved;
    bool* has_X;
    dvec3* X;
    bool* out;
    TkIntrinsics K;
} SolverSnap;

static bool snap_take(const Solver* S, SolverSnap* n) {
    n->R = malloc(sizeof *n->R * (size_t)(S->nf + 1));
    n->t = malloc(sizeof(dvec3) * (size_t)(S->nf + 1));
    n->solved = malloc(sizeof(bool) * (size_t)(S->nf + 1));
    n->has_X = malloc(sizeof(bool) * (size_t)(S->ntr + 1));
    n->X = malloc(sizeof(dvec3) * (size_t)(S->ntr + 1));
    n->out = malloc(sizeof(bool) * (size_t)(S->nobs + 1));
    if (!n->R || !n->t || !n->solved || !n->has_X || !n->X || !n->out) return false;
    memcpy(n->R, S->R, sizeof *n->R * (size_t)S->nf);
    memcpy(n->t, S->t, sizeof(dvec3) * (size_t)S->nf);
    memcpy(n->solved, S->solved, sizeof(bool) * (size_t)S->nf);
    memcpy(n->has_X, S->has_X, sizeof(bool) * (size_t)S->ntr);
    memcpy(n->X, S->X, sizeof(dvec3) * (size_t)S->ntr);
    for (int i = 0; i < S->nobs; i++) n->out[i] = S->obs[i].out;
    n->K = S->K;
    return true;
}

static void snap_restore(Solver* S, const SolverSnap* n) {
    memcpy(S->R, n->R, sizeof *n->R * (size_t)S->nf);
    memcpy(S->t, n->t, sizeof(dvec3) * (size_t)S->nf);
    memcpy(S->solved, n->solved, sizeof(bool) * (size_t)S->nf);
    memcpy(S->has_X, n->has_X, sizeof(bool) * (size_t)S->ntr);
    memcpy(S->X, n->X, sizeof(dvec3) * (size_t)S->ntr);
    for (int i = 0; i < S->nobs; i++) S->obs[i].out = n->out[i];
    S->K = n->K;
}

static void snap_free(SolverSnap* n) {
    free(n->R), free(n->t), free(n->solved), free(n->has_X), free(n->X), free(n->out);
    memset(n, 0, sizeof *n);
}

// The robust score of a solution: the mean error of the kept observations, each capped at twice the outlier limit
// (the RealScan's robust cost of rs_sfm.c), over the same observations for every candidate.
static double rs_score(const Solver* S) {
    double s = 0, cap = 2 * S->thr_px;
    int n = 0;
    for (int i = 0; i < S->nobs; i++) {
        const SObs* o = &S->obs[i];
        if (o->out || !S->solved[o->fi] || !S->has_X[o->ti]) continue;
        double e = reproj_px(S, o->fi, S->X[o->ti], o);
        s += e < cap ? e : cap, n++;
    }
    return n ? s / n : 1e9;
}

// Read-out times tried (ms; the RealScan's grid, 0 to a frame at 30 fps) in each reading direction (RollingAxis)
static const double rs_grid_ms[] = { 8, 16, 24, 33 };
// The estimate must beat the global shutter by this share (the RealScan's 3%)
#define TRACK_RS_GAIN 0.97
// Dense tracks with more points than this (B3: 2400 points made the 21 short adjustments 40 s): the read-out time
// is chosen on the longest tracks only; the solution keeps every point (the pattern trackers are never thinned)
#define TRACK_RS_POINTS 600

static int rs_len_cmp(const void* a, const void* b) {
    const int* x = a;
    const int* y = b;
    if (x[0] != y[0]) return y[0] - x[0]; // longer first
    return x[1] - y[1];                   // then by index (deterministic)
}

// Leaves has_X on the TRACK_RS_POINTS reconstructed tracks with the most observations kept; false: no change.
static bool rs_thin_points(Solver* S) {
    int n = 0;
    for (int ti = 0; ti < S->ntr; ti++) n += S->has_X[ti];
    if (!S->dense || n <= TRACK_RS_POINTS) return false;
    int* key = malloc(sizeof(int) * 2 * (size_t)n);
    if (!key) return false;
    int k = 0;
    for (int ti = 0; ti < S->ntr; ti++) {
        if (!S->has_X[ti]) continue;
        int m = 0;
        for (int j = S->t_start[ti]; j < S->t_start[ti + 1]; j++) {
            const SObs* o = &S->obs[S->t_list[j]];
            m += !o->out && S->solved[o->fi];
        }
        key[k * 2] = m, key[k * 2 + 1] = ti, k++;
    }
    qsort(key, (size_t)n, sizeof(int) * 2, rs_len_cmp);
    for (int j = TRACK_RS_POINTS; j < n; j++) S->has_X[key[j * 2 + 1]] = false;
    free(key);
    return true;
}

// The rolling shutter of a clip without one (the RealScan's estimate of rs_sfm.c, both axes here since a phone's
// portrait clip reads by columns): from the global-shutter solution, a short adjustment per read-out time and
// direction, the best one if it fits clearly better; then 4 and 2 ms around it. around_ms > 0: only that refinement,
// around the read-out time in use (axis kept). *readout (frames) and *axis; false: the global shutter (or, refining,
// the time in use) stays.
static bool estimate_rolling(Solver* S, int fix, const bool* refine, double fps, double around_ms, double* readout,
                             int* axis) {
    *readout = S->readout, *axis = S->rs_axis;
    SolverSnap full, sn;
    memset(&full, 0, sizeof full);
    memset(&sn, 0, sizeof sn);
    if (!snap_take(S, &full)) {
        snap_free(&full);
        return false;
    }
    // (B3) thousands of points: the candidates are compared on the longest tracks (sn is that thinned state)
    if (!rs_thin_points(S) || !snap_take(S, &sn)) {
        snap_free(&sn);
        sn = full;
        memset(&full, 0, sizeof full);
    }
    double keep = S->readout;
    int keep_ax = S->rs_axis;
    set_rolling(S, around_ms > 0 ? around_ms * 1e-3 * fps : 0, keep_ax);
    run_ba(S, fix, refine, 8, NULL);
    double base = rs_score(S), best = base, best_ms = around_ms > 0 ? around_ms : 0;
    int best_ax = around_ms > 0 ? keep_ax : 0;
    if (track_debug()) printf("  [track] rolling shutter: %.0f ms (base) %.4f\n", best_ms, base);
    for (int ax = 0; around_ms <= 0 && ax < 4 && !track_cancelled(S->cancel); ax++)
        for (int k = 0; k < (int)(sizeof rs_grid_ms / sizeof rs_grid_ms[0]); k++) {
            snap_restore(S, &sn);
            set_rolling(S, rs_grid_ms[k] * 1e-3 * fps, ax);
            run_ba(S, fix, refine, 8, NULL);
            double sc = rs_score(S);
            if (track_debug()) printf("  [track] rolling shutter %.0f ms, sentido %d: %.4f\n", rs_grid_ms[k], ax, sc);
            if (sc < best) best = sc, best_ms = rs_grid_ms[k], best_ax = ax;
            task_pump();
        }
    // 4 ms to each side of the best (the RealScan's refinement), then 2 ms around the new best
    double center = best_ms;
    for (int k = 0; best_ms > 0 && k < 4 && !track_cancelled(S->cancel); k++) {
        if (k == 2) center = best_ms;
        double m = center + (k < 2 ? 4.0 : 2.0) * (k % 2 ? 1 : -1);
        if (m <= 0) continue;
        snap_restore(S, &sn);
        set_rolling(S, m * 1e-3 * fps, best_ax);
        run_ba(S, fix, refine, 8, NULL);
        double sc = rs_score(S);
        if (track_debug()) printf("  [track] rolling shutter %.0f ms, sentido %d: %.4f\n", m, best_ax, sc);
        if (sc < best) best = sc, best_ms = m;
        task_pump();
    }
    snap_restore(S, full.R ? &full : &sn);
    snap_free(&sn);
    snap_free(&full);
    bool use = around_ms > 0 ? best_ms != around_ms : best_ms > 0 && best < base * TRACK_RS_GAIN;
    use = use && !track_cancelled(S->cancel);
    if (track_debug()) printf("  [track] rolling shutter escolhido: %s %.0f ms, sentido %d (%.4f contra %.4f)\n",
                              use ? "" : "NENHUM,", best_ms, best_ax, best, base);
    if (use) set_rolling(S, best_ms * 1e-3 * fps, best_ax);
    else set_rolling(S, keep, keep_ax);
    *readout = S->readout, *axis = S->rs_axis;
    return use;
}

// The pose priors (SolveSettings.pose_priors): the solution moved to their world by the similarity of the solved
// frames with one (the rotation from their orientations, then the scale and the position from their centers), then
// adjusted with every camera free and the priors holding the gauge. Returns the priors used (0: none, too few solved).
static int apply_pose_priors(Solver* S, const SolveSettings* s, const bool* refine) {
    if (!s->pose_priors || s->pose_prior_count <= 0 || S->tripod) return 0;
    S->prior = calloc((size_t)S->nf + 1, sizeof(TkPosePrior));
    if (!S->prior) return 0;
    for (int i = 0; i < s->pose_prior_count; i++) {
        const TrackPosePrior* q = &s->pose_priors[i];
        int fi = frame_index(S, q->frame);
        if (fi < 0) continue;
        TkPosePrior* p = &S->prior[fi];
        p->on = true;
        for (int k = 0; k < 9; k++) p->R[k] = q->R[k];
        tk_orthonormalize(p->R, p->R);
        p->C = dv3(q->C.x, q->C.y, q->C.z);
    }
    // the similarity: X_w = sc Q X + T
    double M[9] = { 0 };
    dvec3 ms = dv3(0, 0, 0), mw = dv3(0, 0, 0);
    int n = 0;
    for (int f = 0; f < S->nf; f++) {
        if (!S->solved[f] || !S->prior[f].on) continue;
        double Rwt[9], Q[9]; // R_sfm = R_w Q  ->  Q = R_w^T R_sfm
        m3_transpose(S->prior[f].R, Rwt);
        m3_mul(Rwt, S->R[f], Q);
        for (int k = 0; k < 9; k++) M[k] += Q[k];
        ms = dv3_add(ms, cam_center(S->R[f], S->t[f]));
        mw = dv3_add(mw, S->prior[f].C);
        n++;
    }
    if (n < 2) {
        free(S->prior);
        S->prior = NULL;
        return 0;
    }
    double Q[9];
    tk_orthonormalize(M, Q);
    ms = dv3_scale(ms, 1.0 / n), mw = dv3_scale(mw, 1.0 / n);
    double num = 0, den = 0;
    for (int f = 0; f < S->nf; f++) {
        if (!S->solved[f] || !S->prior[f].on) continue;
        dvec3 a = m3_mul_v(Q, dv3_sub(cam_center(S->R[f], S->t[f]), ms)), b = dv3_sub(S->prior[f].C, mw);
        num += dv3_dot(a, b), den += dv3_dot(a, a);
    }
    double sc = den > 1e-18 && num > 0 ? num / den : 1.0;
    dvec3 T = dv3_sub(mw, dv3_scale(m3_mul_v(Q, ms), sc));
    double Qt[9];
    m3_transpose(Q, Qt);
    for (int f = 0; f < S->nf; f++) { // x = R X + t with X = Q^T (X_w - T) / sc, times sc: R Q^T X_w + sc t - R Q^T T
        if (!S->solved[f]) continue;
        double Rn[9];
        m3_mul(S->R[f], Qt, Rn);
        memcpy(S->R[f], Rn, sizeof Rn);
        S->t[f] = dv3_sub(dv3_scale(S->t[f], sc), m3_mul_v(Rn, T));
    }
    for (int ti = 0; ti < S->ntr; ti++)
        if (S->has_X[ti]) S->X[ti] = dv3_add(dv3_scale(m3_mul_v(Q, S->X[ti]), sc), T);
    S->prior_rot = (s->prior_rot_deg > 0 ? s->prior_rot_deg : 3.0) * M_PI / 180.0;
    S->prior_pos = s->prior_pos > 0 ? s->prior_pos : 0.05;
    if (track_debug()) printf("  [track] priors de pose: %d quadros, escala %.4f\n", n, sc);
    run_ba(S, -1, refine, 20, NULL);
    drop_outliers(S, S->thr_px * 2);
    run_ba(S, -1, refine, 10, NULL);
    return n;
}

// The full reconstruction, again (another random stream for the pair's RANSAC) when it fails: a clip whose pair has
// few shared tracks solved whole on one try and not at all on another (B1: the S23 phone clip, its markers rounded
// differently in the file)
static double reconstruct_tries(Solver* S, int fa, int fb, int step, const bool* refine) {
    double err = 1e9;
    for (int k = 0; k < 3 && err >= 1e8 && !track_cancelled(S->cancel); k++) {
        if (k && track_debug()) printf("  [track] reconstrução de novo (tentativa %d)\n", k + 1);
        S->attempt = k;
        err = reconstruct(S, fa, fb, step, true, refine);
    }
    S->attempt = 0;
    return err;
}

static void write_results(Solver* S, SolveReport* r) {
    MovieClip* c = S->c;
    TrackObject* obj = &c->objects[S->object];
    clip_object_clear_solution(obj);
    int ncams = 0;
    for (int f = 0; f < S->nf; f++) {
        if (!S->solved[f]) continue;
        ReconCamera rc;
        memset(&rc, 0, sizeof rc);
        rc.frame = S->frames[f];
        for (int k = 0; k < 9; k++) rc.R[k] = (float)S->R[f][k];
        rc.t = v3((float)S->t[f].x, (float)S->t[f].y, (float)S->t[f].z);
        double s = 0;
        int n = 0;
        for (int k = S->f_start[f]; k < S->f_start[f + 1]; k++) {
            const SObs* o = &S->obs[S->f_list[k]];
            if (o->out || !S->has_X[o->ti]) continue;
            double e = reproj_px(S, f, S->X[o->ti], o);
            if (e < 1e8) s += e, n++;
        }
        rc.error = n ? (float)(s / n) : 0;
        clip_object_set_camera(obj, &rc);
        ncams++;
    }
    int nb = 0;
    for (int ti = 0; ti < S->ntr; ti++) {
        MovieTrack* t = &c->tracks[S->tracks[ti]];
        if (!S->has_X[ti]) {
            t->flags &= ~TRACK_HAS_BUNDLE;
            t->error = 0;
            continue;
        }
        dvec3 X = S->tripod ? dv3_scale(S->X[ti], 10.0) : S->X[ti];
        t->bundle = v3((float)X.x, (float)X.y, (float)X.z);
        t->flags |= TRACK_HAS_BUNDLE;
        double s = 0;
        int n = 0;
        for (int k = S->t_start[ti]; k < S->t_start[ti + 1]; k++) {
            const SObs* o = &S->obs[S->t_list[k]];
            if (!S->solved[o->fi]) continue;
            double e = reproj_px(S, o->fi, S->X[ti], o);
            if (e < 1e8) s += e, n++;
        }
        t->error = n ? (float)(s / n) : 0;
        nb++;
    }
    int cnt;
    double err = mean_error(S, &cnt);
    obj->error = (float)err;
    obj->keyframe_a = S->frames[r->keyframe_a >= 0 ? r->keyframe_a : 0];
    if (S->object == 0) {
        clip_set_focal_px(c, (float)S->K.v[TKI_F]);
        c->camera.principal[0] = (float)S->K.v[TKI_CX];
        c->camera.principal[1] = (float)S->K.v[TKI_CY];
        if (c->camera.model == LENS_POLYNOMIAL || c->camera.model == LENS_BROWN)
            for (int k = 0; k < 3; k++) c->camera.k[k] = (float)S->K.v[TKI_K1 + k];
        if (c->camera.model == LENS_BROWN) c->camera.p[0] = (float)S->K.v[TKI_P1], c->camera.p[1] = (float)S->K.v[TKI_P2];
    }
    r->cameras = ncams;
    r->frames = S->nf;
    r->bundles = nb;
    r->observations = cnt;
    r->error = (float)err;
    r->focal_px = (float)S->K.v[TKI_F];
    for (int k = 0; k < 3; k++) r->k[k] = (float)S->K.v[TKI_K1 + k];
    int out = 0;
    for (int i = 0; i < S->nobs; i++) out += S->obs[i].out;
    r->outliers = out;
    c->revision++;
}

// The widest turn of the solved cameras from the first one (degrees).
static double solver_turn_deg(const Solver* S) {
    int f0 = -1;
    double best = 0;
    for (int f = 0; f < S->nf; f++) {
        if (!S->solved[f]) continue;
        if (f0 < 0) {
            f0 = f;
            continue;
        }
        double tr = 0;
        for (int k = 0; k < 9; k++) tr += S->R[f0][k] * S->R[f][k]; // trace(R0^T R)
        double a = acos(fmax(-1.0, fmin(1.0, (tr - 1.0) * 0.5))) * 180.0 / M_PI;
        best = a > best ? a : best;
    }
    return best;
}

// The note added to the kept focal length when the clip had none (a guess: the user should give it)
static const char* keep_unknown_text(const MovieClip* c) {
    return c->camera.focal_mm <= 0 ? TR(", um palpite: informe a focal em Câmera") : "";
}

static bool solve_main(MovieClip* c, const SolveSettings* set, volatile int* cancel, SolveReport* r);

// (B4) a clip opened from an ARCore take (MovieClip.artake): its poses are the solve's priors (metric scale, gravity),
// unless the caller gives its own (TLENDER_TRACK_NO_ARCORE: without them, measures)
bool track_solve(MovieClip* c, const SolveSettings* set, volatile int* cancel, SolveReport* r) {
    SolveSettings s;
    if (set) s = *set;
    else solve_settings_default(&s);
    TrackPosePrior* own = NULL;
    ArTake take;
    if (c && c->artake && s.object == 0 && !s.pose_priors && getenv("TLENDER_TRACK_NO_ARCORE") == NULL &&
        artake_of_clip(c, &take)) {
        int n = artake_priors(&take, &own);
        if (n >= 2) {
            s.pose_priors = own, s.pose_prior_count = n;
            if (s.prior_rot_deg <= 0) s.prior_rot_deg = 3.0f; // the RealScan's ARCore sigmas
            if (s.prior_pos <= 0) s.prior_pos = 0.05f;
        }
        artake_free(&take);
    }
    bool ok = solve_main(c, &s, cancel, r);
    free(own);
    return ok;
}

static bool solve_main(MovieClip* c, const SolveSettings* set, volatile int* cancel, SolveReport* r) {
    SolveReport local;
    if (!r) r = &local;
    memset(r, 0, sizeof *r);
    SolveSettings s;
    if (set) s = *set;
    else solve_settings_default(&s);
    double t0 = tl_time_seconds();
    // (B3) dense tracks measure the optical center too: refined around the frame's (the RealScan's 3% prior)
    if (c->detect_dense && s.object == 0 && !s.refine_principal && getenv("TLENDER_TRACK_NO_PRINCIPAL") == NULL) {
        s.refine_principal = true;
        if (s.prior_principal_px <= 0) s.prior_principal_px = 0.03f * (float)(c->width > c->height ? c->width : c->height);
    }
    if (c->width <= 0 || s.object < 0 || s.object >= TL_TRACK_OBJECTS || !c->objects[s.object].used) {
        snprintf(r->message, sizeof r->message, "%s", TR("Clipe sem quadros."));
        return false;
    }
    Solver S;
    if (!solver_build(&S, c, s.object)) {
        solver_free(&S);
        snprintf(r->message, sizeof r->message, "%s", TR("Sem memória."));
        return false;
    }
    S.cancel = cancel;
    S.dense = c->detect_dense;
    S.motion_span = TRACK_MOTION_SPAN;
    S.ang_pair = 0.5, S.ang_key = 1.0;
    const char* seed = getenv("TLENDER_TRACK_SEED"); // debugging: another random stream for the RANSACs (robustness runs)
    if (seed && atoi(seed)) S.rng ^= (uint32_t)atoi(seed) * 2654435761u;
    S.seed = S.rng;
    S.thr_px = s.outlier_px > 0 ? s.outlier_px * 0.5 : 1.5;
    if (S.ntr < 8 || S.nf < 2) {
        solver_free(&S);
        snprintf(r->message, sizeof r->message, "%s",
                 TR("Poucos trackers: o solver precisa de pelo menos 8 trackers vistos em vários quadros."));
        return false;
    }
    // Intrinsics: the clip's (the moving objects use the camera's and never refine it)
    float cx, cy;
    clip_principal(c, &cx, &cy);
    S.K.v[TKI_CX] = cx, S.K.v[TKI_CY] = cy;
    bool poly = c->camera.model == LENS_POLYNOMIAL, brown = c->camera.model == LENS_BROWN;
    bool inner = poly || brown; // modeled (and refined) inside the solver; the Division lens is undistorted once
    for (int k = 0; k < 3; k++) S.K.v[TKI_K1 + k] = inner ? c->camera.k[k] : 0;
    S.K.v[TKI_P1] = brown ? c->camera.p[0] : 0, S.K.v[TKI_P2] = brown ? c->camera.p[1] : 0;
    if (!inner) { // other models: the observations are undistorted once, the solver sees a pinhole
        float f0 = clip_focal_px(c);
        for (int i = 0; i < S.nobs; i++) {
            float xn, yn;
            clip_undistort(&c->camera, f0, cx, cy, (float)S.obs[i].u, (float)S.obs[i].v, &xn, &yn);
            S.obs[i].u = xn * f0 + cx, S.obs[i].v = yn * f0 + cy;
        }
    }
    bool unknown_focal = c->camera.focal_mm <= 0 && s.object == 0;
    S.K.v[TKI_F] = clip_focal_px(c);
    const double f_initial = S.K.v[TKI_F];
    int focal_note = TRACK_FOCAL_MEASURED;
    bool refine[TKI_COUNT] = { false };
    if (s.object == 0) {
        refine[TKI_F] = s.refine_focal || unknown_focal;
        refine[TKI_CX] = refine[TKI_CY] = s.refine_principal;
        refine[TKI_K1] = inner && s.refine_k1;
        refine[TKI_K2] = inner && s.refine_k2;
        refine[TKI_K3] = inner && s.refine_k3;
        refine[TKI_P1] = refine[TKI_P2] = brown && s.refine_tangential;
    }
    // The lens prior (B1): around the clip's values (the focal only when known)
    S.k_prior = S.K;
    if (!unknown_focal && s.prior_focal > 0) S.k_sigma[TKI_F] = s.prior_focal * f_initial;
    if (s.prior_principal_px > 0) S.k_sigma[TKI_CX] = S.k_sigma[TKI_CY] = s.prior_principal_px;
    for (int k = 0; k < 3 && s.prior_k > 0; k++) S.k_sigma[TKI_K1 + k] = s.prior_k;
    if (s.prior_p > 0) S.k_sigma[TKI_P1] = S.k_sigma[TKI_P2] = s.prior_p;
    // The rolling shutter (B1): the clip's read-out time, held (frames: seconds times the frame rate)
    double fps = c->fps > 0 ? c->fps : 0;
    bool rs_known = s.rolling >= 0 && c->camera.rolling_s > 0 && fps > 0;
    if (rs_known) set_rolling(&S, c->camera.rolling_s * fps, c->camera.rolling_axis);
    undistort_all(&S);
    task_step(0.02f);
    // The keyframe pair
    int fa = -1, fb = -1;
    double parallax = 0;
    if (s.keyframe_a > 0 && s.keyframe_b > 0) {
        fa = frame_index(&S, s.keyframe_a);
        fb = frame_index(&S, s.keyframe_b);
        if (fa > fb) {
            int tmp = fa;
            fa = fb;
            fb = tmp;
        }
    }
    if (fa < 0 || fb < 0 || fa == fb) {
        if (!choose_pair(&S, &fa, &fb, &parallax)) {
            solver_free(&S);
            snprintf(r->message, sizeof r->message, "%s",
                     TR("Nenhum par de quadros com trackers em comum suficientes para começar."));
            return false;
        }
    }
    // TLENDER_TRACK_PROFILE: the time of each stage (B3: thousands of dense tracks)
    bool prof = getenv("TLENDER_TRACK_PROFILE") != NULL;
    double tp_pair = tl_time_seconds() - t0, tp_sweep = 0, tp_rs = 0, tp_full = 0;
    S.tripod = s.tripod > 0 || (s.tripod == 0 && parallax > 0 && parallax < 0.25);
    if (parallax > 0) { // (B1) a pair of little parallax triangulates its points at a smaller angle (at least 0.15)
        S.ang_pair = fmin(0.5, fmax(0.15, 0.5 * parallax));
        S.ang_key = fmin(1.0, fmax(0.3, parallax));
    }
    int step = s.keyframe_step > 0 ? s.keyframe_step : (S.nf > 120 ? (S.nf + 119) / 120 : 1);
    if (step > 1 && step > (fb - fa)) step = fb - fa > 1 ? fb - fa : 1;
    task_step(0.08f);
    // the coarse keyframes of the focal sweep
    int coarse = step * 3 > 2 ? step * 3 : 2;
    if (coarse < S.nf / 12) coarse = S.nf / 12;
    if (coarse > fb - fa && fb - fa > 1) coarse = fb - fa;
    {   // (B1) the coarse keyframes share tracks: at most a quarter of the median track's length apart (the corridor
        // clip: tracks of ~50 frames, keyframes 17 apart posed 2 to 19 of them and the sweep was noise)
        int* len = malloc(sizeof(int) * (size_t)(S.ntr + 1));
        if (len) {
            for (int ti = 0; ti < S.ntr; ti++) len[ti] = S.t_start[ti + 1] - S.t_start[ti];
            qsort(len, (size_t)S.ntr, sizeof(int), int_cmp);
            int cap = len[S.ntr / 2] / 4;
            if (cap < step) cap = step;
            if (cap < 2) cap = 2;
            if (coarse > cap) coarse = cap;
            free(len);
        }
    }
    // Unknown focal length: the field of view that reprojects best on the keyframes
    if (unknown_focal) {
        // a coarse sweep of fields of view on a few keyframes, then two steps around the best; the final bundle
        // adjustment refines the focal length from there
        static const double fovs[] = { 25, 40, 55, 70, 90 };
        enum { NFOV = sizeof fovs / sizeof fovs[0], NTRY = NFOV + 2 };
        // The score is the error per solved frame: a wrong focal length often poses only a few keyframes, with a low
        // error on them (0.10, a phone's portrait clip: 540 px posed 3 keyframes at 0.98 px and won over 1484 px,
        // 14 at 1.20; the structure from the wrong lens then didn't fit the clip's first half, left unsolved)
        double best_err = DBL_MAX, best_f = S.K.v[TKI_F], coarse_score[NFOV], contrast = 0;
        double tried_f[NTRY], tried_s[NTRY];
        int nfin = 0;
        // A flat sweep on the coarse keyframes is tried again on the solve's own keyframes (B1: the S23 phone clip's
        // coarse sweep posed ~50 of 272 frames per field of view and came out flat, 0.954, the focal left a guess)
        for (int pass = 0; pass < 2; pass++) {
            int ks = pass ? step : coarse;
            best_err = DBL_MAX, best_f = S.K.v[TKI_F] = f_initial;
            for (int ci = 0; ci < NFOV; ci++) coarse_score[ci] = DBL_MAX; /* cancelar a varredura não deixa lixo */
            for (int i = 0; i < NTRY; i++) {
                if (track_cancelled(cancel)) break;
                double f = i < NFOV ? 0.5 * c->width / tan(fovs[i] * M_PI / 360.0) : best_f * (i == NFOV ? 0.88 : 1.12);
                S.K.v[TKI_F] = f;
                double e = reconstruct(&S, fa, fb, ks, false, NULL);
                int ns = 0;
                for (int k = 0; k < S.nf; k++) ns += S.solved[k];
                double score = e < 1e8 && ns > 0 ? e * (double)S.nf / ns : DBL_MAX;
                if (track_debug()) printf("  [track] focal %.1f px (passo %d): erro %.4f em %d quadros (%.3f)\n", f, ks, e, ns, score);
                if (i < NFOV) coarse_score[i] = score;
                tried_f[i] = f, tried_s[i] = track_cancelled(cancel) ? DBL_MAX : score;
                if (score < best_err) best_err = score, best_f = f;
                task_step(0.08f + 0.07f * (float)(i + 1) / (float)NTRY);
            }
            // A flat sweep (weak parallax): the best field of view barely beats the median of the coarse ones, so the
            // focal length is ill conditioned; keep the initial one instead of a guess (and don't let the BA move it)
            double sorted[NFOV];
            nfin = 0;
            for (int i = 0; i < NFOV; i++)
                if (coarse_score[i] < DBL_MAX) sorted[nfin++] = coarse_score[i];
            for (int i = 1; i < nfin; i++)
                for (int j = i; j > 0 && sorted[j] < sorted[j - 1]; j--) {
                    double tmp = sorted[j];
                    sorted[j] = sorted[j - 1], sorted[j - 1] = tmp;
                }
            contrast = nfin >= 3 && best_err < DBL_MAX ? best_err / sorted[nfin / 2] : 0;
            if (track_debug()) printf("  [track] varredura da focal (passo %d): melhor/mediana %.3f (%d campos)\n", ks, contrast, nfin);
            if (!(nfin >= 3 && contrast > TRACK_FOCAL_FLAT) || ks <= step || track_cancelled(cancel)) break;
        }
        // (B1) two fields of view that tie on the keyframes (within 10%, focal lengths 15% apart): the full solve of
        // each decides, by its error per solved frame (the corridor clip: 2637 and 1371 px at 14.6 and 15.0; the
        // first posed 312 frames with k2 2.3, the second 335 with a sane lens)
        if (!(nfin >= 3 && contrast > TRACK_FOCAL_FLAT) && best_err < DBL_MAX && !track_cancelled(cancel)) {
            double f2 = 0, s2 = DBL_MAX;
            for (int i = 0; i < NTRY; i++)
                if (fabs(tried_f[i] - best_f) > 0.15 * best_f && tried_s[i] < s2) s2 = tried_s[i], f2 = tried_f[i];
            if (f2 > 0 && s2 < best_err * 1.10) {
                double fc[2] = { best_f, f2 }, sc[2];
                for (int k = 0; k < 2; k++) {
                    S.K.v[TKI_F] = fc[k];
                    for (int q = 0; q < 3; q++) S.K.v[TKI_K1 + q] = inner ? c->camera.k[q] : 0;
                    S.K.v[TKI_P1] = brown ? c->camera.p[0] : 0, S.K.v[TKI_P2] = brown ? c->camera.p[1] : 0;
                    S.K.v[TKI_CX] = cx, S.K.v[TKI_CY] = cy;
                    double e = reconstruct_tries(&S, fa, fb, step, refine);
                    int ns = 0;
                    for (int q = 0; q < S.nf; q++) ns += S.solved[q];
                    sc[k] = e < 1e8 && ns > 0 ? e * (double)S.nf / ns : DBL_MAX;
                    if (track_debug()) printf("  [track] desempate da focal %.1f px: erro %.4f em %d quadros (%.3f)\n", fc[k], e, ns, sc[k]);
                }
                if (sc[1] < sc[0]) best_f = f2;
            }
        }
        // (with fewer than 3 fields that pose anything the sweep is decisive, not flat: the rest failed)
        if (nfin >= 3 && contrast > TRACK_FOCAL_FLAT) {
            focal_note = TRACK_FOCAL_WEAK;
            best_f = f_initial;
            refine[TKI_F] = false;
        }
        S.K.v[TKI_F] = best_f;
        for (int k = 0; k < 3; k++) S.K.v[TKI_K1 + k] = inner ? c->camera.k[k] : 0;
        S.K.v[TKI_P1] = brown ? c->camera.p[0] : 0, S.K.v[TKI_P2] = brown ? c->camera.p[1] : 0;
        S.K.v[TKI_CX] = cx, S.K.v[TKI_CY] = cy;
    }
    // The rolling shutter of a clip without one (B1), first on the keyframes with the sweep's lens (the
    // RealScan estimates it on its keyframes): a full global-shutter solve can slide into another focal length that
    // takes the rolling shutter in (a portrait clip read by columns went to -12%) and then nothing fits better
    tp_sweep = tl_time_seconds() - t0;
    bool rs_auto = s.object == 0 && s.rolling == 0 && !rs_known && fps > 0 && !S.tripod;
    bool rs_est = false;
    double rs_readout = 0;
    int rs_axis = 0;
    if (rs_auto && !track_cancelled(cancel)) {
        // the keyframes of the solve (every step frames: close enough for the motion), the lens held
        double ek = reconstruct(&S, fa, fb, step, false, NULL);
        S.motion_span = step + 1 > TRACK_MOTION_SPAN ? step + 1 : TRACK_MOTION_SPAN;
        if (ek < 1e8) rs_est = estimate_rolling(&S, fa, refine, fps, 0, &rs_readout, &rs_axis);
        S.motion_span = TRACK_MOTION_SPAN;
        task_step(0.15f);
    }
    tp_rs = tl_time_seconds() - t0;
    double err = reconstruct_tries(&S, fa, fb, step, refine);
    tp_full = tl_time_seconds() - t0;
    if (err >= 1e8 && rs_est && !track_cancelled(cancel)) { // (B1) with the keyframes' rolling shutter it failed: without
        rs_est = false;
        set_rolling(&S, 0, 0);
        err = reconstruct_tries(&S, fa, fb, step, refine);
    }
    double turn = S.tripod && err < 1e8 ? solver_turn_deg(&S) : 0;
    if (S.tripod && err < 1e8 && turn < TRACK_TRIPOD_MIN_TURN_DEG && s.object == 0 && !track_cancelled(cancel) &&
        (S.K.v[TKI_F] != f_initial || refine[TKI_F] || refine[TKI_K1] || refine[TKI_K2] || refine[TKI_K3] || refine[TKI_CX])) {
        // a camera that only turns a little: neither the sweep nor the BA has anything to measure the focal length
        // with (any field of view fits), nor the distortion; solved again with the initial lens, fixed
        if (track_debug()) printf("  [track] tripé com %.2f° de giro: focal %.1f -> a inicial %.1f\n", turn, S.K.v[TKI_F], f_initial);
        S.K.v[TKI_F] = f_initial;
        for (int k = 0; k < 3; k++) S.K.v[TKI_K1 + k] = inner ? c->camera.k[k] : 0;
        S.K.v[TKI_P1] = brown ? c->camera.p[0] : 0, S.K.v[TKI_P2] = brown ? c->camera.p[1] : 0;
        S.K.v[TKI_CX] = cx, S.K.v[TKI_CY] = cy;
        refine[TKI_F] = refine[TKI_CX] = refine[TKI_CY] = false;
        refine[TKI_K1] = refine[TKI_K2] = refine[TKI_K3] = false;
        refine[TKI_P1] = refine[TKI_P2] = false;
        err = reconstruct(&S, fa, fb, step, true, refine);
        turn = err < 1e8 ? solver_turn_deg(&S) : 0;
    }
    if (S.tripod && turn < TRACK_TRIPOD_MIN_TURN_DEG && s.object == 0) focal_note = TRACK_FOCAL_TRIPOD;
    // Then on the whole solution: the time refined around the keyframes' one (the frames next to each other give the
    // motion better), or, when the keyframes found none, the whole estimate (when it fits clearly better, the whole
    // reconstruction again with it: the frames posed line by line, the outliers it explains back in)
    if (rs_auto && err < 1e8 && !S.tripod && !track_cancelled(cancel)) {
        if (rs_est) {
            if (estimate_rolling(&S, fa, refine, fps, S.readout / fps * 1000.0, &rs_readout, &rs_axis)) {
                run_ba(&S, fa, refine, 20, NULL);
                drop_outliers(&S, S.thr_px * 2);
                run_ba(&S, fa, refine, 10, NULL);
                err = mean_error(&S, NULL);
            }
        } else {
            SolverSnap keep;
            memset(&keep, 0, sizeof keep);
            if (snap_take(&S, &keep) && (rs_est = estimate_rolling(&S, fa, refine, fps, 0, &rs_readout, &rs_axis))) {
                double err2 = reconstruct_tries(&S, fa, fb, step, refine);
                if (err2 < 1e8) err = err2;
                else { // the solution without it stays (whole: the failed attempt left the solver's state behind)
                    snap_restore(&S, &keep);
                    rs_est = false;
                    set_rolling(&S, 0, 0);
                }
            }
            snap_free(&keep);
        }
    }
    if (prof)
        fprintf(stderr, "[track_solve] %d trilhas, %d observacoes: par %.1f s, focal %.1f, rolling %.1f, solve %.1f, rolling na solucao %.1f s\n",
                S.ntr, S.nobs, tp_pair, tp_sweep - tp_pair, tp_rs - tp_sweep, tp_full - tp_rs,
                tl_time_seconds() - t0 - tp_full);
    int priors_used = err < 1e8 && !track_cancelled(cancel) ? apply_pose_priors(&S, &s, refine) : 0;
    if (priors_used) err = mean_error(&S, NULL);
    bool ok = err < 1e8 && !track_cancelled(cancel);
    r->priors_used = priors_used;
    r->rolling_s = fps > 0 ? (float)(S.readout / fps) : 0;
    r->rolling_axis = S.rs_axis;
    r->rolling_estimated = rs_est;
    r->rotation_deg = (float)turn;
    r->focal_note = focal_note;
    r->keyframe_a = fa;
    r->keyframe_b = fb;
    r->tripod = S.tripod;
    if (ok) {
        r->keyframe_a = fa;
        float keep_focal_mm = c->camera.focal_mm;
        write_results(&S, r);
        if (focal_note != TRACK_FOCAL_MEASURED && s.object == 0) c->camera.focal_mm = keep_focal_mm; // unknown stays unknown
        if (rs_est) c->camera.rolling_s = r->rolling_s, c->camera.rolling_axis = rs_axis; // the render (R5) uses it
        c->objects[s.object].focal_note = (uint8_t)focal_note;
        r->keyframe_a = S.frames[fa];
        r->keyframe_b = S.frames[fb];
        c->objects[s.object].keyframe_a = S.frames[fa];
        c->objects[s.object].keyframe_b = S.frames[fb];
        if (s.clean_tracks) {
            for (int ti = S.ntr - 1; ti >= 0; ti--) {
                MovieTrack* t = &c->tracks[S.tracks[ti]];
                if ((t->flags & TRACK_HAS_BUNDLE) && t->error > s.outlier_px) t->flags &= ~TRACK_HAS_BUNDLE;
            }
        }
        snprintf(r->message, sizeof r->message, TR("Resolvido: erro médio %.3f px, %d de %d quadros, %d pontos."),
                 r->error, r->cameras, r->frames, r->bundles);
        r->unsolved_count = track_unsolved_ranges(c, s.object, r->unsolved, 8, r->unsolved_reason,
                                                  sizeof r->unsolved_reason);
        if (focal_note != TRACK_FOCAL_MEASURED || S.tripod) {
            size_t l = strlen(r->message);
            float fmm = (float)(f_initial * (c->camera.sensor_mm > 0 ? c->camera.sensor_mm : 36.0f) / c->width);
            if (focal_note == TRACK_FOCAL_TRIPOD)
                snprintf(r->message + l, sizeof r->message - l,
                         TR(" Câmera parada ou só girando (modo tripé, %.1f° de giro): sem paralaxe, a focal não pôde ser medida e ficou a inicial (%.1f mm%s)."),
                         turn, fmm, keep_unknown_text(c));
            else if (focal_note == TRACK_FOCAL_WEAK)
                snprintf(r->message + l, sizeof r->message - l,
                         TR(" Paralaxe fraca: a focal ficou mal condicionada e não foi estimada; ficou a inicial (%.1f mm%s)."), fmm,
                         keep_unknown_text(c));
            else
                snprintf(r->message + l, sizeof r->message - l, TR(" Câmera só girando (modo tripé, %.1f° de giro): os pontos não têm profundidade."),
                         turn);
        }
        if (rs_est) {
            static const char* dirs[4] = { N_("de cima para baixo"), N_("de baixo para cima"), N_("da esquerda para a direita"),
                                           N_("da direita para a esquerda") };
            size_t l = strlen(r->message);
            snprintf(r->message + l, sizeof r->message - l, TR(" Rolling shutter estimado: %.0f ms, lendo %s."),
                     r->rolling_s * 1000.0f, TR(dirs[rs_axis & 3]));
        }
        if (r->unsolved_count > 0) {
            char ranges[128];
            int nr = r->unsolved_count < 8 ? r->unsolved_count : 8;
            track_ranges_text((const int(*)[2])r->unsolved, nr, ranges, sizeof ranges);
            size_t l = strlen(r->message);
            snprintf(r->message + l, sizeof r->message - l, TR(" Sem solução: %s (%s); a câmera fica parada neles."),
                     ranges, r->unsolved_reason);
        }
    } else {
        snprintf(r->message, sizeof r->message, "%s",
                 track_cancelled(cancel) ? TR("Cancelado.") : TR("O solver não conseguiu reconstruir a câmera."));
    }
    r->ok = ok;
    r->seconds = tl_time_seconds() - t0;
    task_step(1.0f);
    solver_free(&S);
    return ok;
}

// --- Queries ---------------------------------------------------------------------------------------------------------

bool track_object_tripod(const MovieClip* c, int object, float* turn_deg) {
    if (turn_deg) *turn_deg = 0;
    if (object < 0 || object >= TL_TRACK_OBJECTS) return false;
    const TrackObject* o = &c->objects[object];
    if (o->cam_count < 2) return false;
    // tripod solves keep every camera at the origin (t = 0)
    for (int i = 0; i < o->cam_count; i++)
        if (fabsf(o->cams[i].t.x) + fabsf(o->cams[i].t.y) + fabsf(o->cams[i].t.z) > 1e-6f) return false;
    double best = 0;
    for (int i = 1; i < o->cam_count; i++) {
        double tr = 0;
        for (int k = 0; k < 9; k++) tr += (double)o->cams[0].R[k] * o->cams[i].R[k];
        double a = acos(fmax(-1.0, fmin(1.0, (tr - 1.0) * 0.5))) * 180.0 / M_PI;
        best = a > best ? a : best;
    }
    if (turn_deg) *turn_deg = (float)best;
    return true;
}

int track_unsolved_ranges(const MovieClip* c, int object, int (*out)[2], int cap, char* reason, size_t reason_cap) {
    if (reason && reason_cap) reason[0] = 0;
    if (object < 0 || object >= TL_TRACK_OBJECTS || !c->objects[object].used) return 0;
    const TrackObject* o = &c->objects[object];
    if (!o->cam_count) return 0;
    // the span: the clip's frames for the camera, the frames with the object's markers for a moving object
    int f0 = 1, f1 = c->frames, mlo = INT_MAX, mhi = INT_MIN;
    for (int i = 0; i < c->track_count; i++) {
        const MovieTrack* t = &c->tracks[i];
        if (t->object != object || !t->marker_count) continue;
        mlo = t->markers[0].frame < mlo ? t->markers[0].frame : mlo;
        mhi = t->markers[t->marker_count - 1].frame > mhi ? t->markers[t->marker_count - 1].frame : mhi;
    }
    if (object > 0 || f1 <= 0) {
        if (mlo > mhi) return 0;
        f0 = mlo, f1 = mhi;
    }
    int n = 0, first_a = 0, first_b = -1;
    for (int f = f0; f <= f1; f++) {
        if (clip_object_camera(o, f) || clip_frame_excluded(c, f)) continue; // left out on purpose: not "unsolved"
        int a = f;
        while (f + 1 <= f1 && !clip_object_camera(o, f + 1) && !clip_frame_excluded(c, f + 1)) f++;
        if (n < cap) out[n][0] = a, out[n][1] = f;
        if (n == 0) first_a = a, first_b = f;
        n++;
    }
    if (n && reason && reason_cap) {
        // why the first stretch failed: its markers per frame, and how many of those have a 3D point
        int most = 0, most_b = 0;
        for (int f = first_a; f <= first_b; f++) {
            int m = 0, b = 0;
            for (int i = 0; i < c->track_count; i++) {
                const MovieTrack* t = &c->tracks[i];
                if (t->object != object || (t->flags & TRACK_HIDDEN)) continue;
                const TrackMarker* mk = clip_track_marker_c(t, f);
                if (!mk || mk->frame != f || (mk->flags & MARKER_DISABLED)) continue;
                m++;
                b += (t->flags & TRACK_HAS_BUNDLE) != 0;
            }
            most = m > most ? m : most;
            most_b = b > most_b ? b : most_b;
        }
        if (most == 0) snprintf(reason, reason_cap, "%s", TR("nenhum tracker nesses quadros"));
        else if (most < 6)
            snprintf(reason, reason_cap, TR("só %d trackers nesses quadros, são precisos 6 ou mais"), most);
        else if (most_b < 6)
            snprintf(reason, reason_cap,
                     TR("os trackers desses quadros quase não aparecem na parte resolvida (%d com ponto 3D): rastreie "
                        "mais pontos ou estenda os trackers até ela"),
                     most_b);
        else snprintf(reason, reason_cap, "%s", TR("os trackers desses quadros não se encaixam na solução"));
    }
    return n;
}

void track_ranges_text(const int (*r)[2], int n, char* out, size_t cap) {
    size_t l = 0;
    out[0] = 0;
    for (int i = 0; i < n && l + 1 < cap; i++) {
        int k = r[i][0] == r[i][1] ? snprintf(out + l, cap - l, "%s%d", i ? ", " : "", r[i][0])
                                   : snprintf(out + l, cap - l, "%s%d-%d", i ? ", " : "", r[i][0], r[i][1]);
        if (k < 0) break;
        l += (size_t)k;
    }
    if (l >= cap) l = cap - 1;
    out[l] = 0;
}

// A solved frame's pose in doubles
static void recon_pose(const ReconCamera* rc, double* R, dvec3* t) {
    for (int k = 0; k < 9; k++) R[k] = rc->R[k];
    *t = dv3(rc->t.x, rc->t.y, rc->t.z);
}

// A solved frame's rolling shutter motion from the solved frames around it (as the solver's update_motion)
static bool recon_motion(const TrackObject* o, int frame, bool tripod, TkMotion* m) {
    const ReconCamera *a = NULL, *b = NULL;
    for (int d = 1; d <= TRACK_MOTION_SPAN && !a; d++) a = clip_object_camera(o, frame - d);
    for (int d = 1; d <= TRACK_MOTION_SPAN && !b; d++) b = clip_object_camera(o, frame + d);
    const ReconCamera* self = clip_object_camera(o, frame);
    if (!a) a = self;
    if (!b) b = self;
    if (!a || !b || a == b) return false;
    double Ra[9], Rb[9];
    dvec3 ta, tb;
    recon_pose(a, Ra, &ta), recon_pose(b, Rb, &tb);
    tk_motion_between(Ra, ta, Rb, tb, (double)(b->frame - a->frame), tripod, m);
    return true;
}

bool track_project(const MovieClip* c, int object, int frame, vec3 X, float* px, float* py) {
    const TrackObject* obj = &c->objects[object];
    const ReconCamera* rc = clip_object_camera(obj, frame);
    if (!rc) return false;
    TkIntrinsics K;
    memset(&K, 0, sizeof K);
    float cx, cy;
    clip_principal(c, &cx, &cy);
    K.v[TKI_F] = clip_focal_px(c);
    K.v[TKI_CX] = cx, K.v[TKI_CY] = cy;
    bool brown = c->camera.model == LENS_BROWN, inner = brown || c->camera.model == LENS_POLYNOMIAL;
    for (int k = 0; k < 3; k++) K.v[TKI_K1 + k] = inner ? c->camera.k[k] : 0;
    if (brown) K.v[TKI_P1] = c->camera.p[0], K.v[TKI_P2] = c->camera.p[1];
    double R[9];
    dvec3 t, Xw = dv3(X.x, X.y, X.z);
    recon_pose(rc, R, &t);
    // the rolling shutter (B1): the point seen at the time of the line it lands on (three passes: the line depends on
    // the projection itself, the RealScan's rs_solve_project)
    TkMotion mo;
    double readout = c->camera.rolling_s > 0 && c->fps > 0 ? c->camera.rolling_s * c->fps : 0;
    bool tripod = rc->t.x == 0 && rc->t.y == 0 && rc->t.z == 0;
    bool rs = readout > 0 && recon_motion(obj, frame, tripod, &mo);
    double u = 0.5 * c->width, v = 0.5 * c->height;
    for (int pass = 0; pass < (rs ? 3 : 1); pass++) {
        double tau = rs ? tk_line_time(readout, c->camera.rolling_axis, u, v, c->width, c->height) : 0;
        dvec3 Xc = tk_cam_point_rs(R, t, false, rs ? &mo : NULL, tau, Xw, NULL, NULL);
        if (Xc.z <= 1e-9) return false;
        if (!inner) {
            float fu, fv;
            clip_distort(&c->camera, (float)K.v[TKI_F], cx, cy, (float)(Xc.x / Xc.z), (float)(Xc.y / Xc.z), &fu, &fv);
            u = fu, v = fv;
        } else if (!tk_project(&K, Xc, &u, &v)) {
            return false;
        }
    }
    *px = (float)u, *py = (float)v;
    return true;
}

float track_solve_error(const MovieClip* c, int object) {
    double s = 0;
    int n = 0;
    for (int i = 0; i < c->track_count; i++) {
        const MovieTrack* t = &c->tracks[i];
        if (t->object != object || !(t->flags & TRACK_HAS_BUNDLE)) continue;
        for (int k = 0; k < t->marker_count; k++) {
            const TrackMarker* m = &t->markers[k];
            if (m->flags & MARKER_DISABLED) continue;
            float px, py;
            if (!track_project(c, object, m->frame, t->bundle, &px, &py)) continue;
            float mx, my;
            clip_norm_to_px(c, m->pos, &mx, &my);
            double e = hypot(px - mx, py - my);
            if (e > 50) continue; // dropped outliers
            s += e, n++;
        }
    }
    return n ? (float)(s / n) : -1.0f;
}

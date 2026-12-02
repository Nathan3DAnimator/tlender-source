// The mocap's cleanup (MC9; mocap_clean.h says what it does). Double precision inside, floats at the edges.
#include "mocap_clean.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "mocap_hands.h"
#include "mocap_take.h"
#include "platform.h"

#define MCC_ANKLE_HEIGHT 0.08 // the template's ankle above the floor (mocap_skel.c's MSK_ANKLE_HEIGHT)

// --- Small math -------------------------------------------------------------------------------------------------------
typedef struct cq {
    double w, x, y, z;
} cq;
static cq cq_id(void) { cq q = { 1, 0, 0, 0 }; return q; }
static cq cq_mul(cq a, cq b) {
    cq r = { a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
             a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w };
    return r;
}
static cq cq_conj(cq a) { cq r = { a.w, -a.x, -a.y, -a.z }; return r; }
static double cq_dot(cq a, cq b) { return a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z; }
static cq cq_norm(cq a) {
    double n = sqrt(cq_dot(a, a));
    if (n < 1e-12) return cq_id();
    cq r = { a.w / n, a.x / n, a.y / n, a.z / n };
    return r;
}
static void cq_rot(cq q, const double* v, double* out) {
    // v + 2 w (u x v) + 2 u x (u x v)
    double ux = q.x, uy = q.y, uz = q.z;
    double cx = uy * v[2] - uz * v[1], cy = uz * v[0] - ux * v[2], cz = ux * v[1] - uy * v[0];
    double dx = uy * cz - uz * cy, dy = uz * cx - ux * cz, dz = ux * cy - uy * cx;
    out[0] = v[0] + 2.0 * (q.w * cx + dx), out[1] = v[1] + 2.0 * (q.w * cy + dy), out[2] = v[2] + 2.0 * (q.w * cz + dz);
}
static cq cq_axis(const double* n, double ang) {
    double s = sin(ang * 0.5);
    cq r = { cos(ang * 0.5), n[0] * s, n[1] * s, n[2] * s };
    return r;
}
// The smallest rotation taking direction a to direction b
static cq cq_between(const double* a, const double* b) {
    double la = sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]), lb = sqrt(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
    if (la < 1e-12 || lb < 1e-12) return cq_id();
    double c = (a[0] * b[0] + a[1] * b[1] + a[2] * b[2]) / (la * lb);
    double x[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
    if (c < -0.999999) { // opposite: any perpendicular axis
        double t[3] = { fabs(a[0]) < 0.9 ? 1.0 : 0.0, fabs(a[0]) < 0.9 ? 0.0 : 1.0, 0.0 };
        double p[3] = { a[1] * t[2] - a[2] * t[1], a[2] * t[0] - a[0] * t[2], a[0] * t[1] - a[1] * t[0] };
        double lp = sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
        cq r = { 0, p[0] / lp, p[1] / lp, p[2] / lp };
        return r;
    }
    cq r = { la * lb * (1.0 + c), x[0], x[1], x[2] };
    return cq_norm(r);
}
static cq cq_from_f(const float* q) { cq r = { q[0], q[1], q[2], q[3] }; return cq_norm(r); }
static void cq_to_f(cq q, float* out) { out[0] = (float)q.w, out[1] = (float)q.x, out[2] = (float)q.y, out[3] = (float)q.z; }
static cq cq_slerp(cq a, cq b, double t) {
    double d = cq_dot(a, b);
    if (d < 0) b.w = -b.w, b.x = -b.x, b.y = -b.y, b.z = -b.z, d = -d;
    if (d > 0.9995) {
        cq r = { a.w + (b.w - a.w) * t, a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t };
        return cq_norm(r);
    }
    double th = acos(d), s = sin(th), wa = sin((1.0 - t) * th) / s, wb = sin(t * th) / s;
    cq r = { a.w * wa + b.w * wb, a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb };
    return r;
}
static double smoothstep(double u) {
    if (u <= 0) return 0;
    if (u >= 1) return 1;
    return u * u * (3.0 - 2.0 * u);
}
static int cmp_double(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}
static double median_d(double* v, int n) {
    if (n <= 0) return 0;
    qsort(v, (size_t)n, sizeof(double), cmp_double);
    return n & 1 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}
// 3x3 solve (Gaussian elimination, partial pivoting); false when singular
static bool solve3(double* M, double* b) {
    for (int c = 0; c < 3; c++) {
        int piv = c;
        for (int r = c + 1; r < 3; r++)
            if (fabs(M[r * 3 + c]) > fabs(M[piv * 3 + c])) piv = r;
        if (fabs(M[piv * 3 + c]) < 1e-12) return false;
        if (piv != c) {
            for (int k = 0; k < 3; k++) {
                double t = M[c * 3 + k];
                M[c * 3 + k] = M[piv * 3 + k], M[piv * 3 + k] = t;
            }
            double t = b[c];
            b[c] = b[piv], b[piv] = t;
        }
        for (int r = c + 1; r < 3; r++) {
            double f = M[r * 3 + c] / M[c * 3 + c];
            for (int k = c; k < 3; k++) M[r * 3 + k] -= f * M[c * 3 + k];
            b[r] -= f * b[c];
        }
    }
    for (int c = 2; c >= 0; c--) {
        double s = b[c];
        for (int k = c + 1; k < 3; k++) s -= M[c * 3 + k] * b[k];
        b[c] = s / M[c * 3 + c];
    }
    return true;
}

// --- The skeleton ----------------------------------------------------------------------------------------------------
static void offsets(const MocapActorProfile* p, double (*off)[3]) {
    for (int j = 0; j < MBJ_COUNT; j++)
        for (int k = 0; k < 3; k++) off[j][k] = p->offset[j][k];
}
// joints (MBJ_COUNT * 3) and world rotations of a frame (parents come before their children)
static void fk(const double (*off)[3], const MocapSkelFrame* f, double* J, cq* G) {
    for (int j = 0; j < MBJ_COUNT; j++) {
        int p = mocap_skel_parent(j);
        cq r = cq_from_f(f->rot[j]);
        if (p < 0) {
            G[j] = r;
            for (int k = 0; k < 3; k++) J[j * 3 + k] = f->root[k];
            continue;
        }
        double d[3];
        cq_rot(G[p], off[j], d);
        for (int k = 0; k < 3; k++) J[j * 3 + k] = J[p * 3 + k] + d[k];
        G[j] = cq_mul(G[p], r);
    }
}
static void refresh(const MocapActorProfile* p, MocapSkelFrame* f) {
    mocap_skel_fk(p, f->root, (const float (*)[4])f->rot, f->joints);
}
static float ankle_height(const MocapActorProfile* p) {
    return (float)(MCC_ANKLE_HEIGHT * mocap_skel_bone_length(p, MBJ_L_FOOT) / 0.40);
}

// --- The two bone IK ----------------------------------------------------------------------------------------------------
// The bend's axis in j1's frame when the limb is straight: the knees bend about X (the shin goes back), the elbows
// about -Z (left) / +Z (right): the forearm goes forward (the bench's and the template's convention)
static void bend_axis(int j1, double* a) {
    a[0] = a[1] = a[2] = 0;
    if (j1 == MBJ_L_LOWER_LEG || j1 == MBJ_R_LOWER_LEG) a[0] = 1;
    else if (j1 == MBJ_L_LOWER_ARM) a[2] = -1;
    else a[2] = 1;
}

static bool ik_off(const double (*off)[3], MocapSkelFrame* f, int j0, int j1, int j2, const double* T) {
    double J[MBJ_COUNT * 3];
    cq G[MBJ_COUNT];
    fk(off, f, J, G);
    const double *H = &J[j0 * 3], *K = &J[j1 * 3], *A = &J[j2 * 3];
    double u[3], v[3], h[3];
    for (int k = 0; k < 3; k++) u[k] = K[k] - H[k], v[k] = A[k] - K[k], h[k] = T[k] - H[k];
    double a = sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]), b = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    double d = sqrt(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]);
    if (a < 1e-6 || b < 1e-6 || d < 1e-9) return false;
    bool reach = true;
    double dmin = fabs(a - b) + 1e-4, dmax = (a + b) * (1.0 - 1e-4);
    if (d > dmax) d = dmax, reach = false;
    if (d < dmin) d = dmin, reach = false;
    // the bend about the joint's own hinge (the knee's and the elbow's axis in the upper bone's frame, as mocap_skel's
    // limits): the angle phi about it that puts the end at distance d. With v = v_par + v_perp along the axis n,
    // u . R(phi) v = P + Q cos(phi) + S sin(phi) must be C = (d^2 - a^2 - b^2) / 2.
    double al[3], n[3];
    bend_axis(j1, al);
    cq_rot(G[j0], al, n);
    double vn = v[0] * n[0] + v[1] * n[1] + v[2] * n[2];
    double vp[3] = { v[0] - vn * n[0], v[1] - vn * n[1], v[2] - vn * n[2] };
    double nxv[3] = { n[1] * vp[2] - n[2] * vp[1], n[2] * vp[0] - n[0] * vp[2], n[0] * vp[1] - n[1] * vp[0] };
    double P = vn * (u[0] * n[0] + u[1] * n[1] + u[2] * n[2]);
    double Q = u[0] * vp[0] + u[1] * vp[1] + u[2] * vp[2], S = u[0] * nxv[0] + u[1] * nxv[1] + u[2] * nxv[2];
    double C = (d * d - a * a - b * b) * 0.5, M = sqrt(Q * Q + S * S);
    double phi = 0;
    if (M > 1e-9) {
        double cc = (C - P) / M;
        if (cc > 1) cc = 1, reach = false;
        if (cc < -1) cc = -1, reach = false;
        double p0 = atan2(S, Q), da = acos(cc);
        // two solutions: the one that leaves the joint flexed (positive about its hinge), the nearer if both do
        double best = 1e30;
        for (int sgn = -1; sgn <= 1; sgn += 2) {
            double ph = remainder(p0 + sgn * da, 2.0 * 3.14159265358979323846);
            double v2[3], cr[3];
            cq_rot(cq_axis(n, ph), v, v2);
            cr[0] = u[1] * v2[2] - u[2] * v2[1], cr[1] = u[2] * v2[0] - u[0] * v2[2], cr[2] = u[0] * v2[1] - u[1] * v2[0];
            double flex = atan2(cr[0] * n[0] + cr[1] * n[1] + cr[2] * n[2], u[0] * v2[0] + u[1] * v2[1] + u[2] * v2[2]);
            double score = fabs(ph) + (flex < -0.05 ? 10.0 : 0.0);
            if (score < best) best = score, phi = ph;
        }
    }
    cq Rb = cq_axis(n, phi);
    double v2[3], from[3];
    cq_rot(Rb, v, v2);
    for (int k = 0; k < 3; k++) from[k] = K[k] + v2[k] - H[k];
    cq Rs = cq_between(from, h);
    cq G0 = cq_norm(cq_mul(Rs, G[j0])), G1 = cq_norm(cq_mul(cq_mul(Rs, Rb), G[j1]));
    int pj = mocap_skel_parent(j0);
    cq Gp = pj >= 0 ? G[pj] : cq_id();
    cq_to_f(cq_norm(cq_mul(cq_conj(Gp), G0)), f->rot[j0]);
    cq_to_f(cq_norm(cq_mul(cq_conj(G0), G1)), f->rot[j1]);
    cq_to_f(cq_norm(cq_mul(cq_conj(G1), G[j2])), f->rot[j2]); // the end keeps its world rotation
    return reach;
}

bool mocap_clean_ik(const MocapActorProfile* p, MocapSkelFrame* f, int j0, int j1, int j2, const float target[3]) {
    double off[MBJ_COUNT][3], T[3] = { target[0], target[1], target[2] };
    offsets(p, off);
    bool ok = ik_off((const double (*)[3])off, f, j0, j1, j2, T);
    refresh(p, f);
    return ok;
}

// --- The center of mass ---------------------------------------------------------------------------------------------
// Segments (proximal joint, distal joint, mass fraction, the CoM's place along it): an adult (de Leva / Winter)
static const struct { int a, b; float m, at; } k_segs[] = {
    { MBJ_HIPS, MBJ_SPINE, 0.140f, 0.5f },       { MBJ_SPINE, MBJ_CHEST, 0.120f, 0.5f },
    { MBJ_CHEST, MBJ_UPPER_CHEST, 0.120f, 0.5f }, { MBJ_UPPER_CHEST, MBJ_NECK, 0.117f, 0.5f },
    { MBJ_NECK, MBJ_HEAD_TOP, 0.081f, 0.6f },
    { MBJ_L_UPPER_ARM, MBJ_L_LOWER_ARM, 0.027f, 0.436f }, { MBJ_L_LOWER_ARM, MBJ_L_HAND, 0.016f, 0.43f },
    { MBJ_L_HAND, MBJ_L_HAND_TIP, 0.006f, 0.5f },
    { MBJ_R_UPPER_ARM, MBJ_R_LOWER_ARM, 0.027f, 0.436f }, { MBJ_R_LOWER_ARM, MBJ_R_HAND, 0.016f, 0.43f },
    { MBJ_R_HAND, MBJ_R_HAND_TIP, 0.006f, 0.5f },
    { MBJ_L_UPPER_LEG, MBJ_L_LOWER_LEG, 0.100f, 0.433f }, { MBJ_L_LOWER_LEG, MBJ_L_FOOT, 0.0465f, 0.433f },
    { MBJ_L_FOOT, MBJ_L_TOE_TIP, 0.0145f, 0.5f },
    { MBJ_R_UPPER_LEG, MBJ_R_LOWER_LEG, 0.100f, 0.433f }, { MBJ_R_LOWER_LEG, MBJ_R_FOOT, 0.0465f, 0.433f },
    { MBJ_R_FOOT, MBJ_R_TOE_TIP, 0.0145f, 0.5f },
};

void mocap_clean_com(const float* joints, float com[3]) {
    double c[3] = { 0, 0, 0 }, m = 0;
    for (size_t i = 0; i < sizeof k_segs / sizeof k_segs[0]; i++) {
        const float *a = &joints[k_segs[i].a * 3], *b = &joints[k_segs[i].b * 3];
        for (int k = 0; k < 3; k++) c[k] += k_segs[i].m * (a[k] + (b[k] - a[k]) * k_segs[i].at);
        m += k_segs[i].m;
    }
    for (int k = 0; k < 3; k++) com[k] = (float)(c[k] / m);
}

// --- Settings ---------------------------------------------------------------------------------------------------------
void mocap_clean_settings_default(MocapCleanSettings* s) {
    memset(s, 0, sizeof *s);
    s->filter = true;
    s->smooth_ms = 60.0f;
    s->rot_smooth_ms = 35.0f;
    s->keep_impacts = true;
    s->impact_min_speed = 1.5f;
    s->impact_sigma = 4.0f;
    s->lock_feet = s->lock_hands = true;
    s->detect_feet = true;
    s->detect_gate = MCD_LOW_STILL;
    s->keep_jumps = true;
    s->lock_blend_ms = 150.0f;
    s->lock_blend_max_ms = 500.0f;
    s->lock_blend_speed = 0.0f; // measured neutral (no correction on the benches nor the videos needs more than 150 ms)
    s->lock_blend_slope = MCB_MONOTONE;
    s->anchor_split_m = 0.0f; // measured neutral: off
    s->root_spline = true;
    s->floor_from_feet = false;
    s->root_dead_m = 0.01f;
    s->lock_max = 0.0f;
    s->min_noise_mm = 3.0f;
    s->min_contact_ms = 100.0f;
    s->physics = true;
    s->balance = true;
    s->balance_tolerance = 0.02f;
    s->balance_max = 0.10f;
    s->floor = true;
}

void mocap_clean_settings_parse(MocapCleanSettings* s, const char* words) {
    if (!s || !words || !words[0]) return;
    char buf[512];
    snprintf(buf, sizeof buf, "%s", words);
    for (char* tok = strtok(buf, " "); tok; tok = strtok(NULL, " ")) {
        char* eq = strchr(tok, '=');
        if (!eq) continue;
        *eq = 0;
        float v = (float)atof(eq + 1);
        if (!strcmp(tok, "smooth")) s->smooth_ms = v;
        else if (!strcmp(tok, "rot")) s->rot_smooth_ms = v;
        else if (!strcmp(tok, "impacts")) s->keep_impacts = v != 0;
        else if (!strcmp(tok, "sigma")) s->impact_sigma = v;
        else if (!strcmp(tok, "speed")) s->impact_min_speed = v;
        else if (!strcmp(tok, "physics")) s->physics = v != 0;
        else if (!strcmp(tok, "balance")) s->balance = v != 0;
        else if (!strcmp(tok, "feet")) s->lock_feet = v != 0;
        else if (!strcmp(tok, "filter")) s->filter = v != 0;
        else if (!strcmp(tok, "lockmax")) s->lock_max = v;
        else if (!strcmp(tok, "blend")) s->lock_blend_ms = v;
        else if (!strcmp(tok, "blendmax")) s->lock_blend_max_ms = v;
        else if (!strcmp(tok, "blendspeed")) s->lock_blend_speed = v;
        else if (!strcmp(tok, "slope")) s->lock_blend_slope = (int)v;
        else if (!strcmp(tok, "gate")) s->detect_gate = (int)v;
        else if (!strcmp(tok, "jumps")) s->keep_jumps = v != 0;
        else if (!strcmp(tok, "split")) s->anchor_split_m = v;
        else if (!strcmp(tok, "spline")) s->root_spline = v != 0;
        else if (!strcmp(tok, "floorfeet")) s->floor_from_feet = v != 0;
        else if (!strcmp(tok, "dead")) s->root_dead_m = v;
    }
}

void mocap_clean_result_free(MocapCleanResult* r) {
    if (!r) return;
    free(r->f), free(r->contact), free(r->impacts);
    memset(r, 0, sizeof *r);
}

// --- 1. Impacts -------------------------------------------------------------------------------------------------------
static const int k_ends[] = { MBJ_L_HAND, MBJ_R_HAND, MBJ_L_TOES, MBJ_R_TOES, MBJ_HEAD, MBJ_HIPS };
#define MCC_ENDS ((int)(sizeof k_ends / sizeof k_ends[0]))

static int cmp_impact(const void* a, const void* b) {
    const McImpact *x = a, *y = b;
    return x->frame != y->frame ? (x->frame < y->frame ? -1 : 1) : (x->joint < y->joint ? -1 : (x->joint > y->joint));
}

// The fits of one axis around frame i (t = k - i on [-W, W]): the kink (c + vl t for t < 0, c + vr t for t > 0) and the
// quadratic; their residual sums
static void kink_fit(const double* x, int i, int W, double* vl, double* vr, double* rss_kink, double* rss_quad) {
    double Mk[9] = { 0 }, bk[3] = { 0 }, Mq[9] = { 0 }, bq[3] = { 0 };
    for (int t = -W; t <= W; t++) {
        double y = x[i + t];
        double fk3[3] = { 1.0, t < 0 ? (double)t : 0.0, t > 0 ? (double)t : 0.0 };
        double fq[3] = { 1.0, (double)t, (double)t * t };
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) Mk[r * 3 + c] += fk3[r] * fk3[c], Mq[r * 3 + c] += fq[r] * fq[c];
            bk[r] += fk3[r] * y, bq[r] += fq[r] * y;
        }
    }
    double ck[3] = { bk[0], bk[1], bk[2] }, cqq[3] = { bq[0], bq[1], bq[2] };
    bool okk = solve3(Mk, ck), okq = solve3(Mq, cqq);
    *vl = okk ? ck[1] : 0, *vr = okk ? ck[2] : 0;
    double sk = 0, sq = 0;
    for (int t = -W; t <= W; t++) {
        double y = x[i + t];
        double ek = y - (ck[0] + (t < 0 ? ck[1] * t : 0) + (t > 0 ? ck[2] * t : 0));
        double eq = y - (cqq[0] + cqq[1] * t + cqq[2] * t * t);
        sk += ek * ek, sq += eq * eq;
    }
    *rss_kink = okk ? sk : 1e30, *rss_quad = okq ? sq : 0;
}

int mocap_clean_find_impacts(const float* joints, int frames, float rate, const MocapCleanSettings* s, McImpact* out,
                             int cap) {
    MocapCleanSettings def;
    if (!s) mocap_clean_settings_default(&def), s = &def;
    if (rate <= 0) rate = 60.0f;
    int W = (int)lround(0.07 * rate);
    if (W < 2) W = 2;
    if (!joints || frames < 2 * W + 3) return 0;
    double* x = malloc(sizeof(double) * (size_t)frames * 3);
    double* score = malloc(sizeof(double) * (size_t)frames);
    double* tmp = malloc(sizeof(double) * (size_t)frames * 3);
    if (!x || !score || !tmp) {
        free(x), free(score), free(tmp);
        return 0;
    }
    int n = 0;
    double S1 = (double)W * (W + 1) * (2 * W + 1) / 6.0; // sum of t^2 on one side
    for (int e = 0; e < MCC_ENDS; e++) {
        int j = k_ends[e];
        for (int f = 0; f < frames; f++)
            for (int k = 0; k < 3; k++) x[k * frames + f] = joints[((size_t)f * MBJ_COUNT + j) * 3 + k];
        // the noise: the median absolute second difference (all axes)
        int m = 0;
        for (int k = 0; k < 3; k++)
            for (int f = 1; f + 1 < frames; f++) tmp[m++] = fabs(x[k * frames + f + 1] - 2.0 * x[k * frames + f] + x[k * frames + f - 1]);
        double sigma = 1.4826 * median_d(tmp, m) / sqrt(6.0);
        if (sigma < 0.003) sigma = 0.003; // a video never gives better than a few mm
        double sig_d = sqrt(3.0) * sqrt(2.0 / S1) * sigma * rate; // the noise of |vr - vl| (m/s)
        double thr = fmax(s->impact_min_speed, s->impact_sigma * sig_d);
        for (int f = 0; f < frames; f++) {
            score[f] = 0;
            if (f < W || f + W >= frames) continue;
            double dv2 = 0, sk = 0, sq = 0;
            for (int k = 0; k < 3; k++) {
                double vl, vr, rk, rq;
                kink_fit(&x[k * frames], f, W, &vl, &vr, &rk, &rq);
                dv2 += (vr - vl) * (vr - vl);
                sk += rk, sq += rq;
            }
            double D = sqrt(dv2) * rate;
            // a kink, not a smooth turn: the two lines explain the frames clearly better than a parabola, beyond the
            // noise and by a large part of what the parabola leaves
            if (D > thr && sq - sk > 12.0 * sigma * sigma && sk < 0.8 * sq) score[f] = D;
        }
        for (int f = 0; f < frames; f++) {
            if (score[f] <= 0) continue;
            bool best = true;
            for (int g = f - W; g <= f + W && best; g++)
                if (g >= 0 && g < frames && g != f && (score[g] > score[f] || (score[g] == score[f] && g < f))) best = false;
            if (!best) continue;
            if (n < cap && out) out[n].frame = f, out[n].joint = j, out[n].speed_change = (float)score[f];
            n++;
        }
    }
    free(x), free(score), free(tmp);
    if (out) qsort(out, (size_t)(n < cap ? n : cap), sizeof(McImpact), cmp_impact);
    return n;
}

// --- 1. The filter ----------------------------------------------------------------------------------------------------
// The groups of channels that an impact cuts
enum { GR_ROOT = 0, GR_SPINE, GR_HEAD, GR_LARM, GR_RARM, GR_LLEG, GR_RLEG, GR_COUNT };
static int bone_group(int j) {
    switch (j) {
    case MBJ_HIPS: return GR_ROOT;
    case MBJ_SPINE: case MBJ_CHEST: case MBJ_UPPER_CHEST: return GR_SPINE;
    case MBJ_NECK: case MBJ_HEAD: return GR_HEAD;
    case MBJ_L_SHOULDER: case MBJ_L_UPPER_ARM: case MBJ_L_LOWER_ARM: case MBJ_L_HAND: return GR_LARM;
    case MBJ_R_SHOULDER: case MBJ_R_UPPER_ARM: case MBJ_R_LOWER_ARM: case MBJ_R_HAND: return GR_RARM;
    case MBJ_L_UPPER_LEG: case MBJ_L_LOWER_LEG: case MBJ_L_FOOT: case MBJ_L_TOES: return GR_LLEG;
    default: return GR_RLEG;
    }
}
// The groups an impact at end j cuts (bits)
static unsigned impact_groups(int j) {
    switch (j) {
    case MBJ_L_HAND: return 1u << GR_LARM | 1u << GR_SPINE;
    case MBJ_R_HAND: return 1u << GR_RARM | 1u << GR_SPINE;
    case MBJ_L_TOES: return 1u << GR_LLEG;
    case MBJ_R_TOES: return 1u << GR_RLEG;
    case MBJ_HEAD: return 1u << GR_HEAD;
    default: return 1u << GR_ROOT | 1u << GR_SPINE;
    }
}

// The local quadratic (tricube kernel of half width H around i, weights w) of v on frames [lo, hi], at frame i
static double lq_at(const double* v, const double* w, int lo, int hi, int i, int H) {
    double M[9] = { 0 }, b[3] = { 0 }, sw = 0, swv = 0;
    int cnt = 0;
    int a = i - H > lo ? i - H : lo, e = i + H < hi ? i + H : hi;
    for (int k = a; k <= e; k++) {
        double u = (double)(k - i) / (double)(H + 1);
        double kern = 1.0 - fabs(u * u * u);
        kern = kern * kern * kern * (w ? w[k] : 1.0);
        if (kern <= 0) continue;
        double t = (double)(k - i), f3[3] = { 1.0, t, t * t };
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) M[r * 3 + c] += kern * f3[r] * f3[c];
            b[r] += kern * f3[r] * v[k];
        }
        sw += kern, swv += kern * v[k], cnt++;
    }
    if (sw <= 1e-12) return v[i];
    double M2[4] = { M[0], M[1], M[3], M[4] }, b2[2] = { b[0], b[1] }; // solve3 overwrites M and b
    if (cnt >= 4 && solve3(M, b)) return b[0];
    // too few points for a parabola: a line, else the mean
    double det = M2[0] * M2[3] - M2[1] * M2[2];
    if (cnt >= 2 && fabs(det) > 1e-12 * (M2[0] * M2[3] + 1e-30)) return (M2[3] * b2[0] - M2[1] * b2[1]) / det;
    return swv / sw;
}

// Solves the n x n system (n <= 8) in place (Gaussian elimination, partial pivoting); false when singular
static bool solve_n(double* M, double* b, int n) {
    for (int c = 0; c < n; c++) {
        int piv = c;
        for (int r = c + 1; r < n; r++)
            if (fabs(M[r * n + c]) > fabs(M[piv * n + c])) piv = r;
        if (fabs(M[piv * n + c]) < 1e-12) return false;
        if (piv != c) {
            for (int k = 0; k < n; k++) {
                double t = M[c * n + k];
                M[c * n + k] = M[piv * n + k], M[piv * n + k] = t;
            }
            double t = b[c];
            b[c] = b[piv], b[piv] = t;
        }
        for (int r = c + 1; r < n; r++) {
            double f = M[r * n + c] / M[c * n + c];
            for (int k = c; k < n; k++) M[r * n + k] -= f * M[c * n + k];
            b[r] -= f * b[c];
        }
    }
    for (int c = n - 1; c >= 0; c--) {
        double s = b[c];
        for (int k = c + 1; k < n; k++) s -= M[c * n + k] * b[k];
        b[c] = s / M[c * n + c];
    }
    return true;
}

// The impact's model around frame k on [lo, hi]: one place at the impact, a parabola on each side (x = c + v1 t + a1 t^2
// before, c + v2 t + a2 t^2 after, t = frame - k): the place comes from both sides together (little noise), the speeds
// from each side alone (the kink kept). par: c v1 a1 v2 a2. false with too few frames on a side.
static bool kink_model(const double* v, const double* w, int lo, int hi, int k, double* par) {
    if (k - lo < 3 || hi - k < 3) return false;
    int nl = 0, nr = 0; // confident frames on each side
    for (int i = lo; i <= hi; i++)
        if (!w || w[i] > 0.05) nl += i < k, nr += i > k;
    if (nl < 3 || nr < 3) return false;
    double M[25] = { 0 }, b[5] = { 0 };
    for (int i = lo; i <= hi; i++) {
        double t = (double)(i - k), wt = w ? w[i] : 1.0;
        double f5[5] = { 1.0, t < 0 ? t : 0.0, t < 0 ? t * t : 0.0, t > 0 ? t : 0.0, t > 0 ? t * t : 0.0 };
        for (int r = 0; r < 5; r++) {
            for (int c = 0; c < 5; c++) M[r * 5 + c] += wt * f5[r] * f5[c];
            b[r] += wt * f5[r] * v[i];
        }
    }
    if (!solve_n(M, b, 5)) return false;
    memcpy(par, b, sizeof b);
    return true;
}

// v smoothed into out (zero phase, half width H); around each frame where cut[] is set the result becomes the impact's
// model (kink_model on up to 2H + 1 frames a side, never past the next impact), eased into the smoothing around it.
static void smooth_pass(const double* v, const double* w, int n, int H, const uint8_t* cut, double* out) {
    for (int i = 0; i < n; i++) out[i] = lq_at(v, w, 0, n - 1, i, H);
    if (!cut) return;
    int W2 = 2 * H + 1, prev = 0;
    for (int k = 0; k < n; k++) {
        if (!cut[k]) continue;
        int next = k + 1;
        while (next < n && !cut[next]) next++;
        if (next >= n) next = n - 1;
        int lo = k - W2 > prev ? k - W2 : prev, hi = k + W2 < next ? k + W2 : next;
        prev = k;
        double par[5];
        if (!kink_model(v, w, lo, hi, k, par)) continue;
        for (int i = k - H - 1; i <= k + H + 1; i++) {
            if (i < lo || i > hi) continue;
            double t = (double)(i - k), u = fabs(t) / (H + 1);
            double beta = 1.0 - smoothstep((u - 0.5) / 0.5);
            double m = t < 0 ? par[0] + par[1] * t + par[2] * t * t : par[0] + par[3] * t + par[4] * t * t;
            out[i] = beta * m + (1.0 - beta) * out[i];
        }
    }
}

// smooth_pass made robust: frames far from the smooth curve (a glitch, a flipped frame) lose their weight (Tukey's
// biweight at 8 robust sigmas of the residuals, never below min_c: only gross outliers; a clean take keeps all its
// frames), once. w2: n doubles of scratch. (On the bench's Gaussian noise no reweighting is a hair better; real takes
// have glitches: MC6's left/right swaps.)
static void smooth_cut(const double* v, const double* w, int n, int H, const uint8_t* cut, double* out, double* w2,
                       double min_c) {
    smooth_pass(v, w, n, H, cut, out);
    for (int it = 0; it < 1; it++) {
        int m = 0;
        for (int i = 0; i < n; i++)
            if (!w || w[i] > 0) w2[m++] = fabs(v[i] - out[i]);
        double c = fmax(8.0 * 1.4826 * median_d(w2, m), min_c);
        for (int i = 0; i < n; i++) {
            double r = fabs(v[i] - out[i]) / c, t = r < 1 ? (1 - r * r) * (1 - r * r) : 0;
            w2[i] = (w ? w[i] : 1.0) * t;
        }
        smooth_pass(v, w2, n, H, cut, out);
    }
}

void mocap_clean_filter(const MocapActorProfile* p, MocapSkelFrame* f, int frames, float rate, const float* conf,
                        const McImpact* impacts, int impact_count, float smooth_ms) {
    if (!p || !f || frames < 3) return;
    if (rate <= 0) rate = 60.0f;
    int H = (int)lround(smooth_ms * 0.001 * rate);
    if (H < 1) H = 1;
    uint8_t* cut = calloc((size_t)frames * GR_COUNT, 1);
    double* v = malloc(sizeof(double) * (size_t)frames * 4);
    if (!cut || !v) {
        free(cut), free(v);
        return;
    }
    double *w = v + frames, *o = v + 2 * frames, *w2 = v + 3 * frames;
    for (int i = 0; i < impact_count; i++) {
        int fr = impacts[i].frame;
        if (fr <= 0 || fr >= frames - 1) continue;
        unsigned g = impact_groups(impacts[i].joint);
        for (int k = 0; k < GR_COUNT; k++)
            if (g & (1u << k)) cut[(size_t)k * frames + fr] = 1;
    }
    // the root's place (the frame's mean confidence as the weight)
    for (int fr = 0; fr < frames; fr++) {
        double c = 0;
        if (conf)
            for (int j = 0; j < MBJ_COUNT; j++) c += conf[(size_t)fr * MBJ_COUNT + j];
        w[fr] = conf ? 0.05 + c / MBJ_COUNT : 1.0;
    }
    for (int k = 0; k < 3; k++) {
        for (int fr = 0; fr < frames; fr++) v[fr] = f[fr].root[k];
        smooth_cut(v, w, frames, H, &cut[(size_t)GR_ROOT * frames], o, w2, 0.02);
        for (int fr = 0; fr < frames; fr++) f[fr].root[k] = (float)o[fr];
    }
    // each bone's rotation (the hemispheres lined up), weighted by its children's confidence
    for (int j = 0; j < MBJ_COUNT; j++) {
        if (mocap_skel_is_tip(j)) continue;
        for (int fr = 0; fr < frames; fr++) {
            double c = 0;
            int nc = 0;
            for (int ch = 0; conf && ch < MBJ_COUNT; ch++)
                if (mocap_skel_parent(ch) == j) c += conf[(size_t)fr * MBJ_COUNT + ch], nc++;
            w[fr] = nc ? 0.05 + c / nc : 1.0;
        }
        for (int fr = 1; fr < frames; fr++) {
            float* q = f[fr].rot[j];
            const float* pq = f[fr - 1].rot[j];
            if (q[0] * pq[0] + q[1] * pq[1] + q[2] * pq[2] + q[3] * pq[3] < 0) q[0] = -q[0], q[1] = -q[1], q[2] = -q[2], q[3] = -q[3];
        }
        const uint8_t* cg = &cut[(size_t)bone_group(j) * frames];
        for (int k = 0; k < 4; k++) {
            for (int fr = 0; fr < frames; fr++) v[fr] = f[fr].rot[j][k];
            smooth_cut(v, w, frames, H, cg, o, w2, 0.02); // 2 cm, or ~2.3 degrees of a rotation
            for (int fr = 0; fr < frames; fr++) f[fr].rot[j][k] = (float)o[fr];
        }
        for (int fr = 0; fr < frames; fr++) cq_to_f(cq_from_f(f[fr].rot[j]), f[fr].rot[j]);
    }
    for (int fr = 0; fr < frames; fr++) refresh(p, &f[fr]);
    free(cut), free(v);
}

// The take's noise (m): per joint the robust sigma of its third differences (/ sqrt 20), the median over the joints that
// move at all. A smoothed or solved take (MC6's, MC5's smoothed) is ~1 mm; a raw triangulation ~10 mm.
float mocap_clean_noise(const float* joints, int frames) {
    if (!joints || frames < 5) return 0;
    double* d = malloc(sizeof(double) * (size_t)frames * 3);
    double js[MBJ_COUNT];
    int nj = 0;
    if (!d) return 0;
    for (int j = 0; j < MBJ_COUNT; j++) {
        int m = 0;
        for (int k = 0; k < 3; k++)
            for (int f = 1; f + 2 < frames; f++) { // third differences: the motion's own acceleration cancels
                const float* a = &joints[((size_t)(f - 1) * MBJ_COUNT + j) * 3];
                const float* b = &joints[((size_t)f * MBJ_COUNT + j) * 3];
                const float* c = &joints[((size_t)(f + 1) * MBJ_COUNT + j) * 3];
                const float* e = &joints[((size_t)(f + 2) * MBJ_COUNT + j) * 3];
                d[m++] = fabs(e[k] - 3.0 * c[k] + 3.0 * b[k] - a[k]);
            }
        double sg = 1.4826 * median_d(d, m) / sqrt(20.0);
        if (sg > 1e-7) js[nj++] = sg;
    }
    double r = nj ? median_d(js, nj) : 0;
    free(d);
    return (float)r;
}

// The joints before the skeleton's fit: each joint's place smoothed (zero phase, robust: a glitch is dropped) and the
// short holes filled, never across an impact of its limb
static int joint_group(int j) {
    switch (j) {
    case MBJ_HEAD_TOP: return GR_HEAD;
    case MBJ_L_HAND_TIP: return GR_LARM;
    case MBJ_R_HAND_TIP: return GR_RARM;
    case MBJ_L_TOE_TIP: return GR_LLEG;
    case MBJ_R_TOE_TIP: return GR_RLEG;
    default: return bone_group(j);
    }
}

int mocap_clean_joints(const float* joints3d, const float* conf, int frames, float rate, const MocapCleanSettings* settings,
                       float* out, float* out_conf, McImpact* impacts, int cap) {
    if (!joints3d || !out || frames <= 0) return 0;
    MocapCleanSettings s;
    if (settings) s = *settings;
    else mocap_clean_settings_default(&s);
    if (rate <= 0) rate = 60.0f;
    size_t nj = (size_t)frames * MBJ_COUNT;
    const float min_conf = 0.05f;
    float* filled = malloc(sizeof(float) * nj * 3);
    double* v = malloc(sizeof(double) * (size_t)frames * 4);
    uint8_t* cut = calloc((size_t)frames * GR_COUNT, 1);
    McImpact* imp = malloc(sizeof(McImpact) * (size_t)(frames + 1));
    if (!filled || !v || !cut || !imp) {
        free(filled), free(v), free(cut), free(imp);
        if (out != joints3d) memcpy(out, joints3d, sizeof(float) * nj * 3);
        return 0;
    }
    // the holes bridged by a line (for the impacts' search only)
    memcpy(filled, joints3d, sizeof(float) * nj * 3);
    for (int j = 0; conf && j < MBJ_COUNT; j++) {
        int last = -1;
        for (int f = 0; f <= frames; f++) {
            bool ok = f < frames && conf[(size_t)f * MBJ_COUNT + j] >= min_conf;
            if (f < frames && !ok) continue;
            for (int g = last + 1; g < f; g++) // the gap (last, f)
                for (int k = 0; k < 3; k++) {
                    float a = last >= 0 ? joints3d[((size_t)last * MBJ_COUNT + j) * 3 + k] : (f < frames ? joints3d[((size_t)f * MBJ_COUNT + j) * 3 + k] : 0);
                    float b = f < frames ? joints3d[((size_t)f * MBJ_COUNT + j) * 3 + k] : a;
                    float t = last >= 0 && f < frames ? (float)(g - last) / (float)(f - last) : 0.0f;
                    filled[((size_t)g * MBJ_COUNT + j) * 3 + k] = a + (b - a) * t;
                }
            last = f;
        }
    }
    if (mocap_clean_noise(filled, frames) * 1000.0f < s.min_noise_mm) { // already smooth: kept as it is
        memcpy(out, joints3d, sizeof(float) * nj * 3);
        for (size_t i = 0; out_conf && i < nj; i++) out_conf[i] = conf ? conf[i] : 1.0f;
        free(filled), free(v), free(cut), free(imp);
        return 0;
    }
    int n = s.keep_impacts ? mocap_clean_find_impacts(filled, frames, rate, &s, imp, frames + 1) : 0;
    if (n > frames + 1) n = frames + 1;
    for (int i = 0; i < n; i++) {
        unsigned g = impact_groups(imp[i].joint);
        for (int k = 0; k < GR_COUNT; k++)
            if ((g & (1u << k)) && imp[i].frame > 0 && imp[i].frame < frames - 1) cut[(size_t)k * frames + imp[i].frame] = 1;
    }
    int H = (int)lround(s.smooth_ms * 0.001 * rate);
    if (H < 1) H = 1;
    double *w = v + frames, *o = v + 2 * frames, *w2 = v + 3 * frames;
    for (int j = 0; j < MBJ_COUNT; j++) {
        for (int f = 0; f < frames; f++) {
            float c = conf ? conf[(size_t)f * MBJ_COUNT + j] : 1.0f;
            w[f] = c >= min_conf ? c : 0.0;
        }
        const uint8_t* cg = &cut[(size_t)joint_group(j) * frames];
        for (int k = 0; k < 3; k++) {
            for (int f = 0; f < frames; f++) v[f] = joints3d[((size_t)f * MBJ_COUNT + j) * 3 + k];
            smooth_cut(v, w, frames, H, cg, o, w2, 0.02); // 2 cm, or ~2.3 degrees of a rotation
            for (int f = 0; f < frames; f++) out[((size_t)f * MBJ_COUNT + j) * 3 + k] = (float)o[f];
        }
        if (!out_conf) continue;
        for (int f = 0; f < frames; f++) { // a hole within the smoothing's reach is filled, trusted less
            float c = conf ? conf[(size_t)f * MBJ_COUNT + j] : 1.0f;
            if (c < min_conf) {
                double ws = 0;
                for (int g = f - H; g <= f + H; g++)
                    if (g >= 0 && g < frames && w[g] > 0) ws += 1;
                c = ws >= H ? 0.5f * (float)(ws / (2 * H + 1)) : 0.0f;
            }
            out_conf[(size_t)f * MBJ_COUNT + j] = c;
        }
    }
    if (impacts)
        for (int i = 0; i < n && i < cap; i++) impacts[i] = imp[i];
    free(filled), free(v), free(cut), free(imp);
    return n;
}

// --- 2. Contacts ------------------------------------------------------------------------------------------------------
// Runs of 1 shorter than min_len cleared, gaps of 0 shorter than gap filled (one limb, stride MCL_LIMBS)
static void clean_runs(uint8_t* c, int frames, int limb, int min_len, int gap) {
    for (int f = 0; f < frames;) { // fill the short gaps between two contacts
        if (c[(size_t)f * MCL_LIMBS + limb]) {
            f++;
            continue;
        }
        int e = f;
        while (e < frames && !c[(size_t)e * MCL_LIMBS + limb]) e++;
        if (f > 0 && e < frames && e - f <= gap)
            for (int g = f; g < e; g++) c[(size_t)g * MCL_LIMBS + limb] = 1;
        f = e;
    }
    for (int f = 0; f < frames;) {
        if (!c[(size_t)f * MCL_LIMBS + limb]) {
            f++;
            continue;
        }
        int e = f;
        while (e < frames && c[(size_t)e * MCL_LIMBS + limb]) e++;
        if (e - f < min_len)
            for (int g = f; g < e; g++) c[(size_t)g * MCL_LIMBS + limb] = 0;
        f = e;
    }
}

// The lowest point of the feet over the floor's plane at frame f (the balls and the tips: the sole), m
static double sole_low(const float* joints, int f) {
    static const int js[4] = { MBJ_L_TOES, MBJ_R_TOES, MBJ_L_TOE_TIP, MBJ_R_TOE_TIP };
    double lo = 1e30;
    for (int i = 0; i < 4; i++) lo = fmin(lo, joints[((size_t)f * MBJ_COUNT + js[i]) * 3 + 2]);
    return lo;
}

int mocap_clean_flight(const float* joints, int frames, float rate, uint8_t* flight) {
    if (!flight) return 0;
    memset(flight, 0, (size_t)frames);
    if (!joints || frames < 5) return 0;
    if (rate <= 0) rate = 60.0f;
    double* buf = malloc(sizeof(double) * (size_t)frames * 4);
    if (!buf) return 0;
    double *h = buf, *base = buf + frames, *sm = buf + 2 * frames, *vel = buf + 3 * frames;
    for (int f = 0; f < frames; f++) h[f] = sole_low(joints, f);
    // the lower envelope over 4 s around (a long take's slow drift of the world's height is not a jump) and the heights
    // smoothed (Gaussian, 30 ms)
    int reach = (int)lround(4.0 * rate);
    if (reach < 2) reach = 2;
    if (reach > frames) reach = frames;
    for (int f = 0; f < frames; f++) {
        double m = h[f];
        for (int k = f - reach; k <= f + reach; k++)
            if (k >= 0 && k < frames && h[k] < m) m = h[k];
        base[f] = m;
    }
    double sig = fmax(0.5, 0.03 * rate);
    int K = (int)ceil(3.0 * sig);
    for (int f = 0; f < frames; f++) {
        double a = 0, w = 0;
        for (int k = f - K; k <= f + K; k++) {
            int q = k < 0 ? 0 : (k >= frames ? frames - 1 : k);
            double g = exp(-0.5 * (k - f) * (k - f) / (sig * sig));
            a += g * h[q], w += g;
        }
        sm[f] = a / w;
    }
    for (int f = 0; f < frames; f++) {
        int a = f > 0 ? f - 1 : f, b = f + 1 < frames ? f + 1 : f;
        vel[f] = b > a ? (sm[b] - sm[a]) * rate / (b - a) : 0;
    }
    int n = 0;
    for (int f = 0; f < frames;) { // the arcs raised 15 cm or more over the envelope
        if (h[f] - base[f] <= 0.15) {
            f++;
            continue;
        }
        int end = f;
        while (end < frames && h[end] - base[end] > 0.15) end++;
        int peak = f;
        for (int k = f; k < end; k++)
            if (sm[k] > sm[peak]) peak = k;
        int lo = peak - reach < 0 ? 0 : peak - reach, hi = peak + reach + 1 > frames ? frames : peak + reach + 1;
        f = end;
        if (peak == lo || peak + 1 == hi) continue;
        double left = 1e30, right = 1e30, top = sm[peak];
        for (int k = lo; k < peak; k++) left = fmin(left, sm[k]);
        for (int k = peak + 1; k < hi; k++) right = fmin(right, sm[k]);
        if (top - fmax(left, right) < 0.15) continue; // lower frames on BOTH sides: a rise and a landing seen
        int before = -1, after = -1;
        for (int k = lo; k < peak; k++)
            if (sm[k] < left + 0.06) before = k;
        for (int k = peak + 1; k < hi && after < 0; k++)
            if (sm[k] < right + 0.06) after = k;
        if (before < 0 || after < 0) continue;
        int start = before + 1, stop = after;
        // the landing can come back to another inferred height: the end of the fast descent, not the old floor
        double cum = 1e30;
        for (int k = peak + 1; k <= stop && k < frames; k++) {
            cum = fmin(cum, vel[k]);
            if (cum < -0.8 && vel[k] > -0.35 && top - sm[k] > 0.15) {
                stop = k;
                break;
            }
        }
        if (stop - start > 8.0 * rate) continue;
        for (int k = start; k < stop && k < frames; k++)
            if (!flight[k]) flight[k] = 1, n++;
    }
    free(buf);
    return n;
}

void mocap_clean_detect_feet(const float* joints, int frames, float rate, float floor_z, const MocapCleanSettings* settings,
                             uint8_t* contact) {
    if (!joints || !contact || frames <= 0) return;
    MocapCleanSettings def;
    if (!settings) mocap_clean_settings_default(&def), settings = &def;
    if (rate <= 0) rate = 60.0f;
    double* buf = malloc(sizeof(double) * (size_t)frames * 6);
    uint8_t* flight = calloc((size_t)frames, 1);
    if (!buf || !flight) {
        free(buf), free(flight);
        return;
    }
    double *z = buf, *sp = buf + frames, *tmp = buf + 2 * frames, *vz = buf + 3 * frames, *zo = buf + 4 * frames;
    int g = (int)lround(0.04 * rate), L = (int)lround(1.0 * rate);
    if (g < 1) g = 1;
    int gate = settings->detect_gate;
    if (settings->keep_jumps) mocap_clean_flight(joints, frames, rate, flight);
    for (int side = 0; side < 2; side++) {
        int jb = side ? MBJ_R_TOES : MBJ_L_TOES, jo = side ? MBJ_L_TOES : MBJ_R_TOES;
        for (int f = 0; f < frames; f++) {
            int a = f - g < 0 ? 0 : f - g, b = f + g >= frames ? frames - 1 : f + g;
            const float *pa = &joints[((size_t)a * MBJ_COUNT + jb) * 3], *pb = &joints[((size_t)b * MBJ_COUNT + jb) * 3];
            z[f] = joints[((size_t)f * MBJ_COUNT + jb) * 3 + 2];
            zo[f] = joints[((size_t)f * MBJ_COUNT + jo) * 3 + 2];
            sp[f] = b > a ? hypot(pb[0] - pa[0], pb[1] - pa[1]) * rate / (b - a) : 0;
            vz[f] = b > a ? fabs(pb[2] - pa[2]) * rate / (b - a) : 0;
            tmp[f] = sp[f];
        }
        // still: slower than a quarter of how fast this foot swings (a noisy take's planted foot still jitters), within
        // 0.3 to 0.8 m/s
        qsort(tmp, (size_t)frames, sizeof(double), cmp_double);
        double vthr = 0.25 * tmp[(frames * 9) / 10];
        vthr = vthr < 0.3 ? 0.3 : (vthr > 0.8 ? 0.8 : vthr);
        for (int f = 0; f < frames; f++) tmp[f] = z[f];
        qsort(tmp, (size_t)frames, sizeof(double), cmp_double);
        double stand = tmp[frames / 10];
        for (int f = 0; f < frames; f++) {
            bool on = true;
            if (gate != MCD_GEOMETRY) {
                // low: near where this foot stands in the take and near its lowest in the second around (a floor that a
                // monocular take tilts or drifts)
                double lo = z[f];
                for (int k = f - L; k <= f + L; k++)
                    if (k >= 0 && k < frames && z[k] < lo) lo = z[k];
                bool low = z[f] < lo + 0.035 && z[f] < (stand > floor_z ? stand : floor_z) + 0.08;
                on = low && sp[f] < vthr;
            }
            if (gate != MCD_LOW_STILL) // RGBMocap's gate: slow on the floor and vertically, within 12 cm of the lower foot
                on = on && sp[f] < 0.7 && vz[f] < 0.8 && z[f] - fmin(z[f], zo[f]) < 0.12;
            contact[(size_t)f * MCL_LIMBS + side] = on && !flight[f];
        }
        double min_ms = gate == MCD_GEOMETRY ? fmin(60.0, settings->min_contact_ms) : settings->min_contact_ms;
        int min_len = (int)ceil(min_ms * 0.001 * rate);
        if (min_len < 2) min_len = 2;
        clean_runs(contact, frames, side, min_len, gate == MCD_GEOMETRY ? 0 : (int)lround(0.06 * rate));
        if (gate == MCD_GEOMETRY) continue;
        // a planted foot stays in one place: a span whose ball wanders (median distance from its middle > 4 cm) was a
        // slow swing, not a contact
        for (int f = 0; f < frames;) {
            if (!contact[(size_t)f * MCL_LIMBS + side]) {
                f++;
                continue;
            }
            int e = f;
            while (e < frames && contact[(size_t)e * MCL_LIMBS + side]) e++;
            double mid[2];
            for (int k = 0; k < 2; k++) {
                int n = 0;
                for (int q = f; q < e; q++) tmp[n++] = joints[((size_t)q * MBJ_COUNT + jb) * 3 + k];
                mid[k] = median_d(tmp, n);
            }
            int n = 0;
            for (int q = f; q < e; q++)
                tmp[n++] = hypot(joints[((size_t)q * MBJ_COUNT + jb) * 3] - mid[0], joints[((size_t)q * MBJ_COUNT + jb) * 3 + 1] - mid[1]);
            if (median_d(tmp, n) > 0.04)
                for (int q = f; q < e; q++) contact[(size_t)q * MCL_LIMBS + side] = 0;
            f = e;
        }
    }
    free(buf), free(flight);
}

void mocap_clean_contacts_from_feet(const uint8_t* feet, int frames, uint8_t* contact) {
    for (int f = 0; f < frames; f++) {
        contact[(size_t)f * MCL_LIMBS + MCL_L_FOOT] = feet ? feet[f * 2] != 0 : 0;
        contact[(size_t)f * MCL_LIMBS + MCL_R_FOOT] = feet ? feet[f * 2 + 1] != 0 : 0;
        contact[(size_t)f * MCL_LIMBS + MCL_L_HAND] = contact[(size_t)f * MCL_LIMBS + MCL_R_HAND] = 0;
    }
}

void mocap_clean_hand_contacts(const struct MhHandResult* left, const struct MhHandResult* right, int frames,
                               int (*collider_joint)(void* user, int id), void* user, uint8_t* contact,
                               int8_t* contact_ref) {
    for (int f = 0; f < frames; f++)
        for (int h = 0; h < 2; h++) {
            const MhHandResult* r = h ? (right ? &right[f] : NULL) : (left ? &left[f] : NULL);
            int limb = h ? MCL_R_HAND : MCL_L_HAND;
            int id = -1;
            if (r) {
                if ((r->contact & MH_C_PALM) && r->contact_id[5] >= 0) id = r->contact_id[5];
                else { // three fingertips or more on the same collider
                    for (int a = 0; a < 5 && id < 0; a++) {
                        if (!(r->contact & (1u << a)) || r->contact_id[a] < 0) continue;
                        int same = 0;
                        for (int b = 0; b < 5; b++)
                            if ((r->contact & (1u << b)) && r->contact_id[b] == r->contact_id[a]) same++;
                        if (same >= 3) id = r->contact_id[a];
                    }
                }
            }
            if (contact) contact[(size_t)f * MCL_LIMBS + limb] = id >= 0;
            if (contact_ref) contact_ref[(size_t)f * MCL_LIMBS + limb] = (int8_t)(id >= 0 && collider_joint ? collider_joint(user, id) : -1);
        }
}

// The limbs: the IK chain and the held point (the mean of two joints, rigid with the end)
static const struct { int j0, j1, j2, pa, pb; } k_limbs[MCL_LIMBS] = {
    { MBJ_L_UPPER_LEG, MBJ_L_LOWER_LEG, MBJ_L_FOOT, MBJ_L_TOES, MBJ_L_TOES },
    { MBJ_R_UPPER_LEG, MBJ_R_LOWER_LEG, MBJ_R_FOOT, MBJ_R_TOES, MBJ_R_TOES },
    { MBJ_L_UPPER_ARM, MBJ_L_LOWER_ARM, MBJ_L_HAND, MBJ_L_HAND, MBJ_L_HAND_TIP },
    { MBJ_R_UPPER_ARM, MBJ_R_LOWER_ARM, MBJ_R_HAND, MBJ_R_HAND, MBJ_R_HAND_TIP },
};
static void held_point(const double* J, int limb, double* p) {
    for (int k = 0; k < 3; k++) p[k] = 0.5 * (J[k_limbs[limb].pa * 3 + k] + J[k_limbs[limb].pb * 3 + k]);
}
static bool in_chain(int limb, int j) {
    for (int x = j; x >= 0; x = mocap_skel_parent(x))
        if (x == k_limbs[limb].j0) return true;
    return false;
}

// A cubic Hermite from p0 (slope m0 per frame) to p1 (slope m1) at frame k of a transition that lasts dur frames
// (the samples are the interior ones: k = 1..dur, the curve's own length dur + 1)
static double hermite_k(double p0, double m0, double p1, double m1, int k, int dur) {
    double T = (double)(dur + 1), t = (double)k / T, t2 = t * t, t3 = t2 * t;
    return (2 * t3 - 3 * t2 + 1) * p0 + (t3 - 2 * t2 + t) * T * m0 + (-2 * t3 + 3 * t2) * p1 + (t3 - t2) * T * m1;
}

// Holds every contact span of one limb. Inside a contact the correction is exact; outside it eases in and out by a cubic
// Hermite whose slope matches the correction's at the contact's edge (the speed stays continuous), lasting as long as the
// correction takes at lock_blend_speed (between lock_blend_ms and lock_blend_max_ms), never into a flight; two contacts
// closer than that are bridged by one Hermite (RGBMocap's contact_offsets). A foot that walks farther than anchor_split_m
// inside one contact gets a new anchor there, the handoff between the anchors smoothed over 0.2 s. Returns the spans held.
static int lock_limb(const MocapActorProfile* p, const double (*off)[3], MocapSkelFrame* f, int frames, int limb,
                     const uint8_t* contact, const int8_t* ref, const uint8_t* flight, const MocapCleanSettings* s, float rate,
                     float floor_z, bool use_floor, float* max_corr) {
    double* c = calloc((size_t)frames * 3, sizeof(double)); // the correction xyz
    uint8_t* inside = calloc((size_t)frames, 1);
    double* tmp = malloc(sizeof(double) * (size_t)frames);
    double* pt = malloc(sizeof(double) * (size_t)frames * 9); // per frame: the held point, then scratch
    double* anc = malloc(sizeof(double) * (size_t)frames * 3); // the anchor per frame
    if (!c || !inside || !tmp || !pt || !anc) {
        free(c), free(inside), free(tmp), free(pt), free(anc);
        return 0;
    }
    int minB = (int)lround(s->lock_blend_ms * 0.001 * rate), maxB = (int)lround(s->lock_blend_max_ms * 0.001 * rate);
    if (minB < 1) minB = 1;
    if (maxB < minB) maxB = minB;
    int min_len = (int)ceil(s->min_contact_ms * 0.001 * rate), R = (int)lround(0.2 * rate);
    if (min_len < 1) min_len = 1;
    if (R < 3) R = 3;
    int spans = 0;
    for (int s0 = 0; s0 < frames;) {
        if (!contact[(size_t)s0 * MCL_LIMBS + limb]) {
            s0++;
            continue;
        }
        int e = s0;
        while (e < frames && contact[(size_t)e * MCL_LIMBS + limb]) e++;
        e--; // [s0, e]
        int r = ref ? ref[(size_t)s0 * MCL_LIMBS + limb] : -1;
        if (r >= MBJ_COUNT || (r >= 0 && in_chain(limb, r))) r = -1;
        bool foot = limb <= MCL_R_FOOT;
        // per frame: the held point P and its target T
        for (int g = s0; g <= e; g++) {
            double J[MBJ_COUNT * 3];
            cq G[MBJ_COUNT];
            fk(off, &f[g], J, G);
            double* P = &pt[(size_t)g * 9];
            if (foot) { // the ankle and the ball, the pivot between them below
                for (int k = 0; k < 3; k++) P[3 + k] = J[k_limbs[limb].j2 * 3 + k], P[6 + k] = J[k_limbs[limb].pa * 3 + k];
            } else if (r >= 0) { // the hand's point in the touched part's frame
                double h[3], d[3];
                held_point(J, limb, h);
                for (int k = 0; k < 3; k++) d[k] = h[k] - J[r * 3 + k], P[k] = h[k];
                cq_rot(cq_conj(G[r]), d, &P[3]);
            } else {
                held_point(J, limb, P);
            }
        }
        if (foot) {
            // a rolling foot: the pivot goes from the ankle (heel down) to the ball (heel up) as the ankle rises over its
            // lowest in this contact; the pivot point stands still, and moves along the foot only as it rolls
            int n = 0;
            for (int g = s0; g <= e; g++) tmp[n++] = pt[(size_t)g * 9 + 5];
            double low = n > 4 ? (qsort(tmp, (size_t)n, sizeof(double), cmp_double), tmp[n / 10]) : median_d(tmp, n);
            double roll[3] = { 0, 0, 0 }, lam_prev = 0;
            for (int g = s0; g <= e; g++) {
                double* P = &pt[(size_t)g * 9];
                double lam = smoothstep((P[5] - low - 0.01) / 0.03);
                if (g > s0)
                    for (int k = 0; k < 3; k++) roll[k] += (lam - lam_prev) * (P[6 + k] - P[3 + k]);
                lam_prev = lam;
                for (int k = 0; k < 3; k++) P[k] = P[3 + k] + lam * (P[6 + k] - P[3 + k]), P[3 + k] = roll[k];
            }
            // the pin (the pivot less its roll) per frame; one anchor per stretch that stays within anchor_split_m of its
            // start (the data's foot that walks inside one contact gets a new anchor), a short tail joins the one before
            float ah = ankle_height(p) * 0.75f;
            int nseg = 0, segs[2][64]; // [start, end] of each anchor's stretch (at most 64: longer contacts keep the last)
            for (int start = s0; start <= e;) {
                int stop = start + 1;
                const double* P0 = &pt[(size_t)start * 9];
                while (stop <= e) {
                    const double* Pk = &pt[(size_t)stop * 9];
                    if (s->anchor_split_m > 0 && nseg < 63 &&
                        hypot(Pk[0] - Pk[3] - (P0[0] - P0[3]), Pk[1] - Pk[4] - (P0[1] - P0[4])) >= s->anchor_split_m) break;
                    stop++;
                }
                if (e + 1 - stop < min_len) stop = e + 1;
                segs[0][nseg] = start, segs[1][nseg] = stop - 1, nseg++;
                double anchor[3];
                for (int k = 0; k < 3; k++) { // the start of the pivot's path: the median of where the data puts it
                    n = 0;
                    for (int g = start; g < stop; g++) tmp[n++] = pt[(size_t)g * 9 + k] - pt[(size_t)g * 9 + 3 + k];
                    anchor[k] = median_d(tmp, n);
                }
                if (use_floor && anchor[2] < floor_z + ah) anchor[2] = floor_z + ah;
                for (int g = start; g < stop; g++) memcpy(&anc[(size_t)g * 3], anchor, sizeof anchor);
                start = stop;
            }
            for (int i = 0; i + 1 < nseg; i++) { // the handoff between two anchors: smoothed over 0.2 s around the boundary
                int bnd = segs[0][i + 1], w0 = bnd - R > segs[0][i] ? bnd - R : segs[0][i], w1 = bnd + R < segs[1][i + 1] + 1 ? bnd + R : segs[1][i + 1] + 1;
                double A[3], B[3];
                memcpy(A, &anc[(size_t)segs[0][i] * 3], sizeof A), memcpy(B, &anc[(size_t)segs[1][i + 1] * 3], sizeof B);
                for (int g = w0; g < w1; g++) {
                    double u = smoothstep(((double)(g - w0) + 0.5) / (double)(w1 - w0));
                    for (int k = 0; k < 3; k++) anc[(size_t)g * 3 + k] = A[k] + (B[k] - A[k]) * u;
                }
            }
        } else {
            double anchor[3];
            for (int k = 0; k < 3; k++) { // the held point's median, in the world or in the touched part's frame
                int n = 0;
                for (int g = s0; g <= e; g++) tmp[n++] = pt[(size_t)g * 9 + (r >= 0 ? 3 : 0) + k];
                anchor[k] = median_d(tmp, n);
            }
            for (int g = s0; g <= e; g++) memcpy(&anc[(size_t)g * 3], anchor, sizeof anchor);
        }
        double worst = 0;
        for (int g = s0; g <= e; g++) { // the corrections (in pt's scratch), the largest
            double* P = &pt[(size_t)g * 9];
            const double* anchor = &anc[(size_t)g * 3];
            double T[3];
            if (foot) {
                for (int k = 0; k < 3; k++) T[k] = anchor[k] + P[3 + k];
            } else if (r >= 0) {
                double J[MBJ_COUNT * 3];
                cq G[MBJ_COUNT];
                fk(off, &f[g], J, G);
                cq_rot(G[r], anchor, T);
                for (int k = 0; k < 3; k++) T[k] += J[r * 3 + k];
            } else {
                for (int k = 0; k < 3; k++) T[k] = anchor[k];
            }
            for (int k = 0; k < 3; k++) P[6 + k] = T[k] - P[k];
            worst = fmax(worst, sqrt(P[6] * P[6] + P[7] * P[7] + P[8] * P[8]));
        }
        if (s->lock_max > 0 && worst > s->lock_max) { // not a contact the data holds (a slow swing, a wrong detection)
            s0 = e + 1;
            continue;
        }
        for (int g = s0; g <= e; g++) {
            double* cc = &c[(size_t)g * 3];
            for (int k = 0; k < 3; k++) cc[k] = pt[(size_t)g * 9 + 6 + k];
            inside[g] = 1; // inside a span: exact
            float m = (float)sqrt(cc[0] * cc[0] + cc[1] * cc[1] + cc[2] * cc[2]);
            if (m > *max_corr) *max_corr = m;
        }
        spans++;
        s0 = e + 1;
    }
    // the transitions: every stretch outside the holds (a flight frame ends it: the correction never reaches a jump)
    for (int first = 0; first < frames;) {
        if (inside[first] || (flight && flight[first])) {
            first++;
            continue;
        }
        int end = first;
        while (end < frames && !inside[end] && !(flight && flight[end])) end++;
        bool left = first > 0 && inside[first - 1], right = end < frames && inside[end];
        int count = end - first;
        if ((!left && !right) || count <= 0) {
            first = end;
            continue;
        }
        double lv[3] = { 0, 0, 0 }, rv[3] = { 0, 0, 0 }, lval[3] = { 0, 0, 0 }, rval[3] = { 0, 0, 0 };
        if (left) {
            memcpy(lval, &c[(size_t)(first - 1) * 3], sizeof lval);
            if (s->lock_blend_slope && first >= 2 && inside[first - 2])
                for (int k = 0; k < 3; k++) lv[k] = c[(size_t)(first - 1) * 3 + k] - c[(size_t)(first - 2) * 3 + k];
        }
        if (right) {
            memcpy(rval, &c[(size_t)end * 3], sizeof rval);
            if (s->lock_blend_slope && end + 1 < frames && inside[end + 1])
                for (int k = 0; k < 3; k++) rv[k] = c[(size_t)(end + 1) * 3 + k] - c[(size_t)end * 3 + k];
        }
        // a larger correction takes longer to let go of (at lock_blend_speed)
        double lm = sqrt(lval[0] * lval[0] + lval[1] * lval[1] + lval[2] * lval[2]), rm = sqrt(rval[0] * rval[0] + rval[1] * rval[1] + rval[2] * rval[2]);
        int lext = left ? (s->lock_blend_speed > 0 ? (int)ceil(lm * rate / s->lock_blend_speed) : minB) : 0;
        int rext = right ? (s->lock_blend_speed > 0 ? (int)ceil(rm * rate / s->lock_blend_speed) : minB) : 0;
        if (left) lext = lext < minB ? minB : (lext > maxB ? maxB : lext);
        if (right) rext = rext < minB ? minB : (rext > maxB ? maxB : rext);
        int lcount = lext < count ? lext : count, rcount = rext < count ? rext : count;
        // MCB_MONOTONE: per axis, a slope that heads away from where the curve goes is dropped, one that heads there is
        // limited to 3 x the distance over the curve's length (the cubic then never passes its ends)
        bool bridged = left && right && lcount + rcount >= count;
        if (s->lock_blend_slope == MCB_MONOTONE)
            for (int q = 0; q < 3; q++) {
                double lt = bridged ? rval[q] - lval[q] : -lval[q], rt = bridged ? rval[q] - lval[q] : rval[q];
                int nl = (bridged ? count : (end == frames ? lext : lcount)) + 1;
                int nr = (bridged ? count : (first == 0 ? rext : rcount)) + 1;
                if (lv[q] * lt <= 0) lv[q] = 0;
                else if (fabs(lv[q]) * nl > 3.0 * fabs(lt)) lv[q] = 3.0 * lt / nl;
                if (rv[q] * rt <= 0) rv[q] = 0;
                else if (fabs(rv[q]) * nr > 3.0 * fabs(rt)) rv[q] = 3.0 * rt / nr;
            }
        if (bridged) { // one curve from the first hold's edge to the next's
            for (int k = 1; k <= count; k++)
                for (int q = 0; q < 3; q++) c[(size_t)(first + k - 1) * 3 + q] = hermite_k(lval[q], lv[q], rval[q], rv[q], k, count);
        } else {
            if (left) { // let go toward the data (the end of the take is no sign the foot went back: a whole release, cut)
                int dur = end == frames ? lext : lcount;
                for (int k = 1; k <= lcount; k++)
                    for (int q = 0; q < 3; q++) c[(size_t)(first + k - 1) * 3 + q] = hermite_k(lval[q], lv[q], 0, 0, k, dur);
            }
            if (right) {
                int dur = first == 0 ? rext : rcount;
                for (int k = 1; k <= rcount; k++)
                    for (int q = 0; q < 3; q++) c[(size_t)(end - rcount + k - 1) * 3 + q] = hermite_k(0, 0, rval[q], rv[q], dur - rcount + k, dur);
            }
        }
        first = end;
    }
    for (int g = 0; g < frames; g++) {
        const double* cc = &c[(size_t)g * 3];
        if (cc[0] * cc[0] + cc[1] * cc[1] + cc[2] * cc[2] < 1e-14) continue;
        double J[MBJ_COUNT * 3], T[3];
        cq G[MBJ_COUNT];
        fk(off, &f[g], J, G);
        for (int k = 0; k < 3; k++) T[k] = J[k_limbs[limb].j2 * 3 + k] + cc[k];
        ik_off(off, &f[g], k_limbs[limb].j0, k_limbs[limb].j1, k_limbs[limb].j2, T);
    }
    free(c), free(inside), free(tmp), free(pt), free(anc);
    return spans;
}

// --- 3. Light physics -------------------------------------------------------------------------------------------------
// The floor margin of each joint (the joint's center sits this far above the floor at least)
static float floor_margin(const MocapActorProfile* p, int j) {
    float ah = ankle_height(p);
    switch (j) {
    case MBJ_L_FOOT: case MBJ_R_FOOT: return ah * 0.75f;
    case MBJ_L_TOES: case MBJ_R_TOES: return fmaxf(0.005f, (ah + p->offset[MBJ_L_TOES][2]) * 0.5f);
    case MBJ_L_TOE_TIP: case MBJ_R_TOE_TIP: return 0.0f;
    case MBJ_L_HAND_TIP: case MBJ_R_HAND_TIP: return 0.01f;
    case MBJ_L_HAND: case MBJ_R_HAND: return 0.02f;
    case MBJ_HIPS: return 0.08f;
    case MBJ_HEAD: case MBJ_HEAD_TOP: return 0.08f;
    default: return 0.05f;
    }
}
static bool is_foot_joint(int j) {
    return j == MBJ_L_FOOT || j == MBJ_R_FOOT || j == MBJ_L_TOES || j == MBJ_R_TOES || j == MBJ_L_TOE_TIP || j == MBJ_R_TOE_TIP;
}

// The body raised by its hips where a joint other than the feet goes under the floor (the lift spread over its
// neighbors so it does not pop). Returns the deepest point before (m).
static float floor_root(const MocapActorProfile* p, MocapSkelFrame* f, int frames, float rate, float floor_z) {
    double* L = calloc((size_t)frames * 2, sizeof(double));
    if (!L) return 0;
    float deepest = 0;
    for (int g = 0; g < frames; g++)
        for (int j = 0; j < MBJ_COUNT; j++) {
            float pen = floor_z + floor_margin(p, j) - f[g].joints[j * 3 + 2];
            if (pen > deepest) deepest = pen;
            if (!is_foot_joint(j) && pen > L[g]) L[g] = pen;
        }
    int R = (int)lround(0.1 * rate);
    if (R < 1) R = 1;
    double* D = L + frames;
    for (int g = 0; g < frames; g++) { // the largest lift nearby, then its mean: >= the need, eased
        double m = 0;
        for (int k = g - R; k <= g + R; k++)
            if (k >= 0 && k < frames && L[k] > m) m = L[k];
        D[g] = m;
    }
    for (int g = 0; g < frames; g++) {
        double s = 0, ws = 0;
        for (int k = g - R; k <= g + R; k++) {
            if (k < 0 || k >= frames) continue;
            double w = 1.0 - fabs((double)(k - g)) / (R + 1);
            s += w * D[k], ws += w;
        }
        double lift = fmax(ws > 0 ? s / ws : 0, L[g]);
        if (lift > 0) f[g].root[2] += (float)lift, refresh(p, &f[g]);
    }
    free(L);
    return deepest;
}

// The feet under the floor raised by their leg (after the holds)
static void floor_feet(const MocapActorProfile* p, const double (*off)[3], MocapSkelFrame* f, int frames, float floor_z) {
    for (int g = 0; g < frames; g++)
        for (int side = 0; side < 2; side++) {
            const int js[3] = { side ? MBJ_R_FOOT : MBJ_L_FOOT, side ? MBJ_R_TOES : MBJ_L_TOES, side ? MBJ_R_TOE_TIP : MBJ_L_TOE_TIP };
            double pen = 0;
            for (int i = 0; i < 3; i++) pen = fmax(pen, floor_z + floor_margin(p, js[i]) - f[g].joints[js[i] * 3 + 2]);
            if (pen <= 1e-5) continue;
            int limb = side ? MCL_R_FOOT : MCL_L_FOOT;
            double T[3] = { f[g].joints[js[0] * 3], f[g].joints[js[0] * 3 + 1], f[g].joints[js[0] * 3 + 2] + pen };
            ik_off(off, &f[g], k_limbs[limb].j0, k_limbs[limb].j1, k_limbs[limb].j2, T);
            refresh(p, &f[g]);
        }
}

// The base of support: the convex hull (counterclockwise) of the feet in contact, on the floor plane
static int cross_sign(const double* o, const double* a, const double* b) {
    double c = (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0]);
    return c > 1e-12 ? 1 : (c < -1e-12 ? -1 : 0);
}
static int cmp_pt(const void* a, const void* b) {
    const double *p = a, *q = b;
    return p[0] != q[0] ? (p[0] < q[0] ? -1 : 1) : (p[1] < q[1] ? -1 : (p[1] > q[1]));
}
static int hull(double (*pts)[2], int n, double (*out)[2]) {
    qsort(pts, (size_t)n, sizeof pts[0], cmp_pt);
    if (n < 3) {
        for (int i = 0; i < n; i++) out[i][0] = pts[i][0], out[i][1] = pts[i][1];
        return n;
    }
    int k = 0;
    for (int i = 0; i < n; i++) {
        while (k >= 2 && cross_sign(out[k - 2], out[k - 1], pts[i]) <= 0) k--;
        out[k][0] = pts[i][0], out[k][1] = pts[i][1], k++;
    }
    for (int i = n - 2, t = k + 1; i >= 0; i--) {
        while (k >= t && cross_sign(out[k - 2], out[k - 1], pts[i]) <= 0) k--;
        out[k][0] = pts[i][0], out[k][1] = pts[i][1], k++;
    }
    return k - 1;
}
// The distance of q outside polygon P (negative inside: minus the distance to its edge) and the closest edge point
static double outside(const double (*P)[2], int n, const double* q, double* close) {
    if (n <= 0) return 0;
    bool in = n >= 3;
    double best = 1e30;
    for (int i = 0; i < n; i++) {
        const double *a = P[i], *b = P[(i + 1) % n];
        if (n >= 3 && cross_sign(a, b, q) < 0) in = false;
        double ab[2] = { b[0] - a[0], b[1] - a[1] }, l2 = ab[0] * ab[0] + ab[1] * ab[1];
        double t = l2 > 0 ? ((q[0] - a[0]) * ab[0] + (q[1] - a[1]) * ab[1]) / l2 : 0;
        t = t < 0 ? 0 : (t > 1 ? 1 : t);
        double c[2] = { a[0] + ab[0] * t, a[1] + ab[1] * t }, d = hypot(q[0] - c[0], q[1] - c[1]);
        if (d < best) best = d, close[0] = c[0], close[1] = c[1];
        if (n == 1) break;
    }
    return in ? -best : best;
}
static int support(const float* J, const uint8_t* con, double (*poly)[2]) {
    double pts[12][2];
    int n = 0;
    for (int side = 0; side < 2; side++) {
        if (!con[side]) continue;
        const float *A = &J[(side ? MBJ_R_FOOT : MBJ_L_FOOT) * 3], *B = &J[(side ? MBJ_R_TOES : MBJ_L_TOES) * 3];
        const float* T = &J[(side ? MBJ_R_TOE_TIP : MBJ_L_TOE_TIP) * 3];
        double ax[2] = { T[0] - A[0], T[1] - A[1] }, l = hypot(ax[0], ax[1]);
        if (l < 1e-6) ax[0] = 0, ax[1] = 1, l = 1;
        ax[0] /= l, ax[1] /= l;
        double lat[2] = { -ax[1] * 0.045, ax[0] * 0.045 };
        double heel[2] = { A[0] - ax[0] * 0.06, A[1] - ax[1] * 0.06 };
        for (int s = -1; s <= 1; s += 2) {
            pts[n][0] = heel[0] + s * lat[0], pts[n][1] = heel[1] + s * lat[1], n++;
            pts[n][0] = B[0] + s * lat[0], pts[n][1] = B[1] + s * lat[1], n++;
        }
        pts[n][0] = T[0], pts[n][1] = T[1], n++;
    }
    return n ? hull(pts, n, poly) : 0;
}

// The center of mass kept over the feet in contact while the body stands (about still) by shifting the hips along the
// floor, the feet in contact kept where they are. Counts the frames outside before and after.
static void balance(const MocapActorProfile* p, const double (*off)[3], MocapSkelFrame* f, int frames, float rate,
                    const uint8_t* contact, const MocapCleanSettings* s, MocapCleanResult* out) {
    size_t F = (size_t)frames;
    double* buf = calloc(F * 13, sizeof(double));
    MocapSkelFrame* w = malloc(sizeof(MocapSkelFrame) * F);
    float* feet = malloc(sizeof(float) * F * 6);
    uint8_t* flag = calloc(F, 1); // off balance at first: brought back until 1 cm inside
    if (!buf || !w || !feet || !flag) {
        free(buf), free(w), free(feet), free(flag);
        return;
    }
    double *shift = buf, *com = buf + F * 2, *sm = buf + F * 5, *viol = buf + F * 8, *vs = buf + F * 10, *stand = buf + F * 12;
    for (size_t g = 0; g < F; g++)
        for (int side = 0; side < 2; side++)
            memcpy(&feet[g * 6 + side * 3], &f[g].joints[(side ? MBJ_R_FOOT : MBJ_L_FOOT) * 3], sizeof(float) * 3);
    int H = (int)lround(0.15 * rate), ga = (int)lround(0.04 * rate), R = (int)lround(0.25 * rate), RS = (int)lround(0.2 * rate);
    if (H < 2) H = 2;
    if (ga < 1) ga = 1;
    if (R < 1) R = 1;
    for (int it = 0; it < 8; it++) {
        // the pose with the shift, the feet in contact back where they were
        for (size_t g = 0; g < F; g++) {
            w[g] = f[g];
            w[g].root[0] += (float)shift[g * 2], w[g].root[1] += (float)shift[g * 2 + 1];
            if (shift[g * 2] != 0 || shift[g * 2 + 1] != 0)
                for (int side = 0; side < 2; side++) {
                    if (!contact[g * MCL_LIMBS + side]) continue;
                    double T[3] = { feet[g * 6 + side * 3], feet[g * 6 + side * 3 + 1], feet[g * 6 + side * 3 + 2] };
                    ik_off(off, &w[g], k_limbs[side].j0, k_limbs[side].j1, k_limbs[side].j2, T);
                }
            refresh(p, &w[g]);
            float c[3];
            mocap_clean_com(w[g].joints, c);
            for (int k = 0; k < 3; k++) com[g * 3 + k] = c[k];
        }
        // the CoM smoothed, against the support
        for (int k = 0; k < 2; k++) {
            for (size_t g = 0; g < F; g++) viol[g] = com[g * 3 + k];
            for (int g = 0; g < frames; g++) sm[g * 3 + k] = lq_at(viol, NULL, 0, frames - 1, g, H);
        }
        if (it == 0) { // standing: the CoM about still for 0.4 s around (a walk or a run is balanced by its steps, not
                       // over one foot, and the data's own dynamics are trusted there)
            for (int g = 0; g < frames; g++) {
                int a = g - ga < 0 ? 0 : g - ga, b = g + ga >= frames ? frames - 1 : g + ga;
                double v = b > a ? hypot(sm[b * 3] - sm[a * 3], sm[b * 3 + 1] - sm[a * 3 + 1]) * rate / (b - a) : 0;
                vs[g] = 1.0 - smoothstep((v - 0.10) / 0.15);
            }
            for (int g = 0; g < frames; g++) {
                double m = 1.0;
                for (int k = g - RS; k <= g + RS; k++)
                    if (k >= 0 && k < frames && vs[k] < m) m = vs[k];
                stand[g] = m;
            }
        }
        int outside_n = 0, pending = 0;
        for (int g = 0; g < frames; g++) {
            viol[g * 2] = viol[g * 2 + 1] = 0;
            const uint8_t* con = &contact[(size_t)g * MCL_LIMBS];
            if (!con[0] && !con[1]) continue;
            double poly[32][2]; // the hull is built in up to 2n + 1 places
            int n = support(w[g].joints, con, poly);
            if (stand[g] <= 0) continue;
            // the CoM over the floor (the ZMP's acceleration term is left out: it only acts where the body is about
            // still, where the two agree, and the term would amplify the noise and the shift's own changes)
            double zmp[2] = { sm[g * 3], sm[g * 3 + 1] }, close[2];
            double d = outside((const double (*)[2])poly, n, zmp, close);
            if (d > s->balance_tolerance) outside_n++, flag[g] |= it == 0;
            if (!flag[g] || d <= -0.008) continue;
            pending++;
            double l = fabs(d) > 1e-6 ? fabs(d) : 1e-6, k2 = (d + 0.01) / l * stand[g] * (d > 0 ? 1.0 : -1.0);
            viol[g * 2] = (close[0] - zmp[0]) * k2, viol[g * 2 + 1] = (close[1] - zmp[1]) * k2; // inward, to 1 cm inside
        }
        if (it == 0) out->balance_frames = outside_n;
        out->balance_frames_after = outside_n;
        if (!pending || it == 7) break;
        // the shift grows by the violation spread over its neighbors (zero phase)
        for (int g = 0; g < frames; g++) {
            double sx = 0, sy = 0, ws = 0;
            for (int k = g - R; k <= g + R; k++) {
                if (k < 0 || k >= frames) continue;
                double u = (double)(k - g) / (R + 1), wk = (1.0 - u * u) * (1.0 - u * u);
                sx += wk * viol[k * 2], sy += wk * viol[k * 2 + 1], ws += wk;
            }
            vs[g * 2] = sx / ws, vs[g * 2 + 1] = sy / ws;
        }
        for (int g = 0; g < frames; g++) {
            shift[g * 2] += vs[g * 2], shift[g * 2 + 1] += vs[g * 2 + 1];
            double l = hypot(shift[g * 2], shift[g * 2 + 1]);
            if (l > s->balance_max) shift[g * 2] *= s->balance_max / l, shift[g * 2 + 1] *= s->balance_max / l;
        }
    }
    for (int g = 0; g < frames; g++) {
        double l = hypot(shift[g * 2], shift[g * 2 + 1]);
        if (l > out->balance_max_m) out->balance_max_m = (float)l;
        f[g] = w[g];
    }
    free(buf), free(w), free(feet), free(flag);
}

// Solves the symmetric pentadiagonal system (d: the diagonal, o1: the first off diagonal (n - 1), o2: the second (n - 2))
// in place into x (b on input); the matrix is positive definite here, so no pivoting
static void solve_penta(double* d, double* o1, double* o2, double* x, int n) {
    for (int i = 1; i < n; i++) { // LDL^T: the row below and the one after
        double m1 = o1[i - 1] / d[i - 1];
        d[i] -= m1 * o1[i - 1];
        if (i < n - 1) {
            double m2 = o2[i - 1] / d[i - 1];
            o1[i] -= m2 * o1[i - 1];
            d[i + 1] -= m2 * o2[i - 1];
            x[i + 1] -= m2 * x[i - 1];
            o2[i - 1] = m2;
        }
        x[i] -= m1 * x[i - 1];
        o1[i - 1] = m1;
    }
    for (int i = 0; i < n; i++) x[i] /= d[i];
    for (int i = n - 2; i >= 0; i--) {
        x[i] -= o1[i] * x[i + 1];
        if (i < n - 2) x[i] -= o2[i] * x[i + 2];
    }
}

// How high a foot's joint stands over the floor when the sole is flat on it (the template's: the ankle at its height,
// the ball and the tip by the foot's own bones from there)
static double stand_height(const MocapActorProfile* p, int j) {
    double ah = ankle_height(p);
    double ball = ah + p->offset[MBJ_L_TOES][2], tip = ball + p->offset[MBJ_L_TOE_TIP][2];
    if (j == MBJ_L_FOOT || j == MBJ_R_FOOT) return ah;
    if (j == MBJ_L_TOES || j == MBJ_R_TOES) return fmax(0.0, ball);
    return fmax(0.0, tip);
}

// The root's height: the standing feet put on the floor by one smooth curve (RGBMocap's root target). Per frame the
// support height is the lowest sole point (ankle, ball, tip less their floor margins) of the feet in contact; the shift
// wanted is floor - support on the standing frames, carried across the frames in the air, then a smoothing spline
// (weights 1 standing, 0.02 in the air, RGBMocap's stiffness 4 (rate / 30)^4 on the second difference) gives the shift
// applied to the root. The floor is floor_z, or the 5th percentile of the support heights (floor_from_feet). Returns the
// largest shift (m); *floor_out the floor used.
static float root_spline(const MocapActorProfile* p, MocapSkelFrame* f, int frames, float rate, const uint8_t* contact,
                         const uint8_t* flight, float floor_z, bool floor_from_feet, double dead, float* floor_out) {
    *floor_out = floor_z;
    if (frames < 5) return 0;
    double* buf = malloc(sizeof(double) * (size_t)frames * 5);
    if (!buf) return 0;
    double *h = buf, *d = buf + frames, *o1 = buf + 2 * frames, *o2 = buf + 3 * frames, *x = buf + 4 * frames;
    int ns = 0;
    for (int g = 0; g < frames; g++) {
        h[g] = 1e30;
        for (int side = 0; side < 2; side++) {
            if (!contact[(size_t)g * MCL_LIMBS + side]) continue;
            const int js[3] = { side ? MBJ_R_FOOT : MBJ_L_FOOT, side ? MBJ_R_TOES : MBJ_L_TOES, side ? MBJ_R_TOE_TIP : MBJ_L_TOE_TIP };
            for (int i = 0; i < 3; i++) h[g] = fmin(h[g], f[g].joints[js[i] * 3 + 2] - stand_height(p, js[i]));
        }
        ns += h[g] < 1e29;
    }
    if (!ns) {
        free(buf);
        return 0;
    }
    double floor = floor_z;
    if (floor_from_feet) {
        int n = 0;
        for (int g = 0; g < frames; g++)
            if (h[g] < 1e29) x[n++] = h[g];
        qsort(x, (size_t)n, sizeof(double), cmp_double);
        floor = x[n / 20];
    }
    *floor_out = (float)floor;
    // the shift wanted on the standing frames, a line across the others (held at the ends)
    int last = -1;
    for (int g = 0; g <= frames; g++) {
        bool sup = g < frames && h[g] < 1e29;
        if (g < frames && !sup) continue;
        double v = sup ? fmin(0.75, fmax(-0.75, floor - h[g])) : 0;
        if (dead > 0) v = v > dead ? v - dead : (v < -dead ? v + dead : 0); // a take whose feet already stand is left alone
        for (int k = last + 1; k < g; k++) {
            double a = last >= 0 ? x[last] : v, b = sup ? v : a;
            double t = last >= 0 && sup ? (double)(k - last) / (double)(g - last) : 0.0;
            x[k] = a + (b - a) * t;
        }
        if (sup) x[g] = v;
        last = g;
    }
    double lam = 4.0 * pow(rate / 30.0, 4.0);
    for (int g = 0; g < frames; g++) {
        double w = h[g] < 1e29 ? 1.0 : 0.02;
        double dd = g == 0 || g == frames - 1 ? 1.0 : (g == 1 || g == frames - 2 ? 5.0 : 6.0);
        d[g] = w + lam * dd;
        x[g] *= w;
        if (g < frames - 1) o1[g] = -2.0 * lam * (g == 0 || g == frames - 2 ? 1.0 : 2.0);
        if (g < frames - 2) o2[g] = lam;
    }
    solve_penta(d, o1, o2, x, frames);
    for (int g = 0; flight && g < frames;) { // a jump keeps its own arc: the shift across it is the line between its edges
        if (!flight[g]) {
            g++;
            continue;
        }
        int e = g;
        while (e < frames && flight[e]) e++;
        double xa = g > 0 ? x[g - 1] : (e < frames ? x[e] : 0), xb = e < frames ? x[e] : xa;
        for (int k = g; k < e; k++) x[k] = xa + (xb - xa) * (double)(k - g + 1) / (double)(e - g + 1);
        g = e;
    }
    float worst = 0;
    for (int g = 0; g < frames; g++) {
        if (fabs(x[g]) > worst) worst = (float)fabs(x[g]);
        if (fabs(x[g]) > 1e-6) f[g].root[2] += (float)x[g], refresh(p, &f[g]);
    }
    free(buf);
    return worst;
}

// --- The whole cleanup ----------------------------------------------------------------------------------------------
bool mocap_clean_run(const MocapCleanInput* in, const MocapCleanSettings* settings, MocapCleanResult* out) {
    memset(out, 0, sizeof *out);
    if (!in || !in->profile || !in->f || in->frames <= 0) return false;
    double t0 = tl_time_seconds();
    MocapCleanSettings s;
    if (settings) s = *settings;
    else mocap_clean_settings_default(&s);
    float rate = in->rate > 0 ? in->rate : 60.0f;
    int F = in->frames;
    const MocapActorProfile* p = in->profile;
    out->f = malloc(sizeof(MocapSkelFrame) * (size_t)F);
    out->contact = calloc((size_t)F * MCL_LIMBS, 1);
    int8_t* ref = malloc((size_t)F * MCL_LIMBS);
    if (!out->f || !out->contact || !ref) {
        free(ref);
        mocap_clean_result_free(out);
        return false;
    }
    out->frames = F;
    memcpy(out->f, in->f, sizeof(MocapSkelFrame) * (size_t)F);
    for (int g = 0; g < F; g++) refresh(p, &out->f[g]);
    double off[MBJ_COUNT][3];
    offsets(p, off);
    // 1. the filter, the impacts kept (a take already smooth is left as it is: smoothing it again blurs its holds)
    float* J0 = malloc(sizeof(float) * (size_t)F * MBJ_COUNT * 3);
    if (J0) {
        for (int g = 0; g < F; g++) memcpy(&J0[(size_t)g * MBJ_COUNT * 3], out->f[g].joints, sizeof(float) * MBJ_COUNT * 3);
        out->noise_mm = mocap_clean_noise(J0, F) * 1000.0f;
        free(J0);
    }
    if (s.filter && F >= 5 && (in->impacts ? in->impact_count > 0 || out->noise_mm >= s.min_noise_mm : out->noise_mm >= s.min_noise_mm)) {
        float* J = malloc(sizeof(float) * (size_t)F * MBJ_COUNT * 3);
        if (J) {
            for (int g = 0; g < F; g++) memcpy(&J[(size_t)g * MBJ_COUNT * 3], out->f[g].joints, sizeof(float) * MBJ_COUNT * 3);
            int n = in->impacts ? in->impact_count : mocap_clean_find_impacts(J, F, rate, &s, NULL, 0);
            if (n > 0) {
                out->impacts = malloc(sizeof(McImpact) * (size_t)n);
                if (out->impacts && in->impacts) memcpy(out->impacts, in->impacts, sizeof(McImpact) * (size_t)n), out->impact_count = n;
                else if (out->impacts) out->impact_count = mocap_clean_find_impacts(J, F, rate, &s, out->impacts, n);
            }
            free(J);
        }
        mocap_clean_filter(p, out->f, F, rate, in->conf, s.keep_impacts ? out->impacts : NULL, s.keep_impacts ? out->impact_count : 0,
                           s.rot_smooth_ms);
    }
    // the contacts: given, or the feet found
    if (in->contact) memcpy(out->contact, in->contact, (size_t)F * MCL_LIMBS);
    for (size_t i = 0; i < (size_t)F * MCL_LIMBS; i++) ref[i] = in->contact_ref ? in->contact_ref[i] : -1;
    if (!in->contact && s.detect_feet) {
        float* J = malloc(sizeof(float) * (size_t)F * MBJ_COUNT * 3);
        if (J) {
            for (int g = 0; g < F; g++) memcpy(&J[(size_t)g * MBJ_COUNT * 3], out->f[g].joints, sizeof(float) * MBJ_COUNT * 3);
            mocap_clean_detect_feet(J, F, rate, in->floor_z, &s, out->contact);
            free(J);
        }
    }
    int min_len = (int)ceil(s.min_contact_ms * 0.001 * rate);
    for (int limb = 0; limb < MCL_LIMBS; limb++) clean_runs(out->contact, F, limb, min_len, 0);
    // the flights (a jump is kept: no contact in it, no transition reaching into it)
    uint8_t* flight = s.keep_jumps ? calloc((size_t)F, 1) : NULL;
    if (flight) {
        float* J = malloc(sizeof(float) * (size_t)F * MBJ_COUNT * 3);
        if (J) {
            for (int g = 0; g < F; g++) memcpy(&J[(size_t)g * MBJ_COUNT * 3], out->f[g].joints, sizeof(float) * MBJ_COUNT * 3);
            out->flight_frames = mocap_clean_flight(J, F, rate, flight);
            free(J);
        }
        for (int g = 0; g < F; g++)
            if (flight[g])
                for (int side = 0; side < 2; side++) out->contact[(size_t)g * MCL_LIMBS + side] = 0;
    }
    // 3. light physics on the hips: the standing feet on the floor by the root's smooth height, off the floor, the balance
    float floor_z = in->floor_z;
    if (s.physics && s.floor && s.root_spline)
        out->root_lift_m = root_spline(p, out->f, F, rate, out->contact, flight, in->floor_z, s.floor_from_feet, s.root_dead_m, &floor_z);
    out->floor_z = floor_z;
    if (s.physics && s.floor) out->floor_max_m = floor_root(p, out->f, F, rate, floor_z);
    if (s.physics && s.balance) balance(p, (const double (*)[3])off, out->f, F, rate, out->contact, &s, out);
    // 2. the holds
    for (int limb = 0; limb < MCL_LIMBS; limb++) {
        if (limb <= MCL_R_FOOT ? !s.lock_feet : !s.lock_hands) continue;
        out->locks += lock_limb(p, (const double (*)[3])off, out->f, F, limb, out->contact, ref, limb <= MCL_R_FOOT ? flight : NULL,
                                &s, rate, floor_z, s.physics && s.floor, &out->lock_max_m);
    }
    for (int g = 0; g < F; g++) refresh(p, &out->f[g]);
    if (s.physics && s.floor) floor_feet(p, (const double (*)[3])off, out->f, F, floor_z);
    free(ref), free(flight);
    out->seconds = tl_time_seconds() - t0;
    return true;
}

bool mocap_clean_from_joints(const MocapActorProfile* p, const float* joints3d, const float* conf, int frames, float rate,
                             const uint8_t* contact, const int8_t* contact_ref, float floor_z,
                             const MocapCleanSettings* settings, MocapCleanResult* out) {
    memset(out, 0, sizeof *out);
    if (!p || !joints3d || frames <= 0) return false;
    MocapCleanSettings s;
    if (settings) s = *settings;
    else mocap_clean_settings_default(&s);
    if (rate <= 0) rate = 60.0f;
    size_t nj = (size_t)frames * MBJ_COUNT;
    float* J = malloc(sizeof(float) * nj * 3);
    float* C = malloc(sizeof(float) * nj);
    if (!J || !C) {
        free(J), free(C);
        return false;
    }
    double t0 = tl_time_seconds();
    McImpact* imp = NULL;
    int nimp = 0;
    if (s.filter && mocap_clean_noise(joints3d, frames) * 1000.0f < s.min_noise_mm) s.filter = false; // already smooth
    if (s.filter) {
        imp = malloc(sizeof(McImpact) * (size_t)(frames + 1));
        nimp = mocap_clean_joints(joints3d, conf, frames, rate, &s, J, C, imp, imp ? frames + 1 : 0);
        if (nimp > frames + 1) nimp = frames + 1;
    } else {
        memcpy(J, joints3d, sizeof(float) * nj * 3);
        for (size_t i = 0; i < nj; i++) C[i] = conf ? conf[i] : 1.0f;
    }
    MocapSkelSettings ss;
    mocap_skel_settings_default(&ss, rate);
    ss.smooth = false, ss.use_floor = true, ss.floor_z = floor_z;
    MocapSkelResult sk;
    bool ok = mocap_skel_fit(p, J, C, frames, &ss, &sk);
    if (ok) {
        MocapCleanInput in = { p, frames, rate, sk.f, C, contact, contact_ref, floor_z, imp, imp ? nimp : 0 };
        ok = mocap_clean_run(&in, &s, out);
        mocap_skel_result_free(&sk);
        if (ok) out->seconds = tl_time_seconds() - t0;
    }
    free(J), free(C), free(imp);
    return ok;
}

// --- 5. Quality per span ----------------------------------------------------------------------------------------------
void mocap_quality_settings_default(McQualitySettings* s) {
    s->green = 0.7f, s->yellow = 0.4f;
    s->min_span_ms = 250.0f;
}

const char* mocap_quality_level_label(int level) {
    static const char* const names[3] = { N_("Bom"), N_("Revisar"), N_("Ruim") };
    return level >= 0 && level < 3 ? names[level] : names[0];
}
const char* mocap_quality_reason_label(int reason) {
    static const char* const names[MCQ_R_COUNT] = { "", N_("OclusÃ£o"), N_("Fora do quadro"), N_("Baixa confianÃ§a"),
                                                    N_("Desfocado") };
    return reason >= 0 && reason < MCQ_R_COUNT ? names[reason] : "";
}

int mocap_quality_spans(const McQualityInput* in, const McQualitySettings* settings, float* score_out, McSpan* out,
                        int cap) {
    if (!in || !in->conf || in->frames <= 0) return 0;
    McQualitySettings s;
    if (settings) s = *settings;
    else mocap_quality_settings_default(&s);
    float rate = in->rate > 0 ? in->rate : 60.0f;
    int F = in->frames;
    double* sc = malloc(sizeof(double) * (size_t)F * 2);
    int* reason = malloc(sizeof(int) * (size_t)F);
    int* level = malloc(sizeof(int) * (size_t)F);
    if (!sc || !reason || !level) {
        free(sc), free(reason), free(level);
        return 0;
    }
    // the joints the source gives at all
    bool seen[MBJ_COUNT];
    int nseen = 0;
    for (int j = 0; j < MBJ_COUNT; j++) {
        int c = 0;
        for (int g = 0; g < F; g++) c += in->conf[(size_t)g * MBJ_COUNT + j] > 0.05f;
        seen[j] = c >= F / 5 && c > 0;
        nseen += seen[j];
    }
    if (!nseen)
        for (int j = 0; j < MBJ_COUNT; j++) seen[j] = true, nseen++;
    for (int g = 0; g < F; g++) {
        double m = 0;
        int out_n = 0, occ_n = 0, low = 0;
        for (int j = 0; j < MBJ_COUNT; j++) {
            if (!seen[j]) continue;
            float c = in->conf[(size_t)g * MBJ_COUNT + j];
            m += c;
            low += c < 0.3f;
            if (in->flags) out_n += (in->flags[(size_t)g * MBJ_COUNT + j] & MCQ_F_OUT_OF_FRAME) != 0,
                           occ_n += (in->flags[(size_t)g * MBJ_COUNT + j] & MCQ_F_OCCLUDED) != 0;
        }
        m /= nseen;
        double sharp = in->sharpness ? in->sharpness[g] : 1.0;
        if (sharp < 0.5) m *= fmax(0.3, sharp / 0.5);
        if (in->error && in->error[g] > 0.03f) m *= fmax(0.3, 1.0 - (in->error[g] - 0.03) / 0.07);
        sc[g] = m;
        double fo = (double)out_n / nseen, fc = (double)occ_n / nseen, fl = (double)low / nseen;
        if (fo >= 0.2) reason[g] = MCQ_R_OUT_OF_FRAME;
        else if (sharp < 0.4) reason[g] = MCQ_R_BLUR;
        else if (fc >= 0.2 || (fl >= 0.1 && fl <= 0.7)) reason[g] = MCQ_R_OCCLUSION; // some joints lost, others fine
        else reason[g] = MCQ_R_LOW_CONF;
    }
    // the score's median over 0.2 s (no flicker)
    int R = (int)lround(0.1 * rate);
    double* tmp = sc + F;
    for (int g = 0; g < F; g++) {
        double win[256];
        int n = 0;
        for (int k = g - R; k <= g + R && n < 256; k++)
            if (k >= 0 && k < F) win[n++] = sc[k];
        tmp[g] = median_d(win, n);
    }
    for (int g = 0; g < F; g++) {
        if (score_out) score_out[g] = (float)tmp[g];
        level[g] = tmp[g] >= s.green ? MCQ_GREEN : (tmp[g] >= s.yellow ? MCQ_YELLOW : MCQ_RED);
    }
    // the runs, the short ones joined to their longer neighbor
    int min_len = (int)ceil(s.min_span_ms * 0.001 * rate);
    for (int pass = 0; pass < F; pass++) {
        int bs = -1, be = -1, blen = F + 1;
        for (int a = 0; a < F;) {
            int b = a;
            while (b + 1 < F && level[b + 1] == level[a]) b++;
            if (b - a + 1 < min_len && b - a + 1 < blen && !(a == 0 && b == F - 1)) bs = a, be = b, blen = b - a + 1;
            a = b + 1;
        }
        if (bs < 0) break;
        int ll = 0, rl = 0;
        for (int k = bs - 1; k >= 0 && level[k] == level[bs - 1]; k--) ll++;
        for (int k = be + 1; k < F && level[k] == level[be + 1]; k++) rl++;
        int to = ll >= rl && bs > 0 ? level[bs - 1] : (be + 1 < F ? level[be + 1] : level[bs - 1]);
        for (int k = bs; k <= be; k++) level[k] = to;
    }
    int n = 0;
    for (int a = 0; a < F;) {
        int b = a;
        while (b + 1 < F && level[b + 1] == level[a]) b++;
        if (out && n < cap) {
            McSpan* sp = &out[n];
            sp->first = a, sp->last = b, sp->level = level[a];
            double m = 0;
            int votes[MCQ_R_COUNT] = { 0 }, any = 0;
            for (int k = a; k <= b; k++) {
                m += tmp[k];
                if (tmp[k] < s.green) votes[reason[k]]++, any++;
            }
            sp->score = (float)(m / (b - a + 1));
            sp->reason = MCQ_R_NONE;
            if (sp->level != MCQ_GREEN && any) {
                int best = MCQ_R_LOW_CONF;
                for (int r = 1; r < MCQ_R_COUNT; r++)
                    if (votes[r] > votes[best]) best = r;
                sp->reason = best;
            }
        }
        n++;
        a = b + 1;
    }
    free(sc), free(reason), free(level);
    return n;
}

float mocap_quality_sharpness(const uint8_t* gray, int width, int height, int stride, int x0, int y0, int x1, int y1) {
    if (!gray || width < 3 || height < 3) return 0;
    if (x0 < 1) x0 = 1;
    if (y0 < 1) y0 = 1;
    if (x1 > width - 1) x1 = width - 1;
    if (y1 > height - 1) y1 = height - 1;
    double s = 0, s2 = 0;
    long n = 0;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            const uint8_t* p = gray + (size_t)y * stride + x;
            double l = 4.0 * p[0] - p[-1] - p[1] - p[-stride] - p[stride];
            s += l, s2 += l * l, n++;
        }
    if (n < 4) return 0;
    double var = s2 / n - (s / n) * (s / n);
    // the variance of the Laplacian: ~20 is a soft image, ~400+ a sharp one
    return (float)(var / (var + 120.0));
}

// --- 6. Redo a span ---------------------------------------------------------------------------------------------------
static void blend_frame(const MocapSkelFrame* a, const MocapSkelFrame* b, double w, MocapSkelFrame* out) {
    MocapSkelFrame r = *a;
    for (int k = 0; k < 3; k++) r.root[k] = (float)(a->root[k] + (b->root[k] - a->root[k]) * w);
    for (int j = 0; j < MBJ_COUNT; j++) cq_to_f(cq_slerp(cq_from_f(a->rot[j]), cq_from_f(b->rot[j]), w), r.rot[j]);
    r.error = (float)(a->error + (b->error - a->error) * w);
    *out = r;
}

void mocap_clean_splice(const MocapActorProfile* p, MocapSkelFrame* f, int frames, const MocapSkelFrame* src, int a,
                        int b, int blend) {
    if (!f || !src || a < 0 || b >= frames || a > b) return;
    if (blend < 0) blend = 0;
    for (int k = a; k <= b; k++) {
        // the weight of the new frames: 0 at an edge that has old frames beyond it, 1 inside
        double wl = a == 0 || blend == 0 ? 1.0 : smoothstep((double)(k - a) / blend);
        double wr = b == frames - 1 || blend == 0 ? 1.0 : smoothstep((double)(b - k) / blend);
        double w = wl < wr ? wl : wr;
        blend_frame(&f[k], &src[k - a], w, &f[k]);
        refresh(p, &f[k]);
    }
}

bool mocap_clean_redo(const MocapActorProfile* p, MocapSkelFrame* f, int frames, const float* joints3d,
                      const float* conf, int a, int b, const MocapSkelSettings* settings, float blend_ms) {
    if (!p || !f || !joints3d || a < 0 || b >= frames || a > b) return false;
    MocapSkelSettings s;
    if (settings) s = *settings;
    else mocap_skel_settings_default(&s, 60.0f);
    float rate = s.rate > 0 ? s.rate : 60.0f;
    int m = (int)lround(0.3 * rate);
    int aa = a - m < 0 ? 0 : a - m, bb = b + m >= frames ? frames - 1 : b + m;
    MocapSkelResult r;
    if (!mocap_skel_fit(p, joints3d + (size_t)aa * MBJ_COUNT * 3, conf ? conf + (size_t)aa * MBJ_COUNT : NULL, bb - aa + 1,
                        &s, &r))
        return false;
    int blend = (int)lround(blend_ms * 0.001 * rate);
    if (blend > m) blend = m;
    int sa = a - blend < aa ? aa : a - blend, sb = b + blend > bb ? bb : b + blend; // the ease outside [a, b]
    mocap_clean_splice(p, f, frames, r.f + (sa - aa), sa, sb, blend);
    mocap_skel_result_free(&r);
    return true;
}

static double hermite(double p0, double m0, double p1, double m1, double t) {
    double t2 = t * t, t3 = t2 * t;
    return (2 * t3 - 3 * t2 + 1) * p0 + (t3 - 2 * t2 + t) * m0 + (-2 * t3 + 3 * t2) * p1 + (t3 - t2) * m1;
}

void mocap_clean_bridge(const MocapActorProfile* p, MocapSkelFrame* f, int frames, int a, int b) {
    if (!f || a < 0 || b >= frames || a > b) return;
    if (a == 0 && b == frames - 1) return;
    if (a == 0 || b == frames - 1) { // one side only: hold that side's frame
        const MocapSkelFrame hold = a == 0 ? f[b + 1] : f[a - 1];
        for (int k = a; k <= b; k++) f[k] = hold, refresh(p, &f[k]);
        return;
    }
    int i0 = a - 1, i1 = b + 1, T = i1 - i0;
    int ip = i0 - 2 >= 0 ? i0 - 2 : (i0 - 1 >= 0 ? i0 - 1 : i0), in1 = i1 + 2 < frames ? i1 + 2 : (i1 + 1 < frames ? i1 + 1 : i1);
    // the speeds at both ends (per frame), damped for long bridges (no overshoot), scaled to the bridge's length
    double damp = T > 30 ? 30.0 / T : 1.0;
    double s0 = i0 > ip ? (double)T / (i0 - ip) * damp : 0, s1 = in1 > i1 ? (double)T / (in1 - i1) * damp : 0;
    MocapSkelFrame A = f[i0], B = f[i1], Ap = f[ip], Bn = f[in1];
    for (int k = a; k <= b; k++) {
        double t = (double)(k - i0) / T;
        MocapSkelFrame r = A;
        for (int c = 0; c < 3; c++)
            r.root[c] = (float)hermite(A.root[c], (A.root[c] - Ap.root[c]) * s0, B.root[c], (Bn.root[c] - B.root[c]) * s1, t);
        for (int j = 0; j < MBJ_COUNT; j++) {
            cq qa = cq_from_f(A.rot[j]), qb = cq_from_f(B.rot[j]), qp = cq_from_f(Ap.rot[j]), qn = cq_from_f(Bn.rot[j]);
            if (cq_dot(qa, qb) < 0) qb.w = -qb.w, qb.x = -qb.x, qb.y = -qb.y, qb.z = -qb.z;
            if (cq_dot(qa, qp) < 0) qp.w = -qp.w, qp.x = -qp.x, qp.y = -qp.y, qp.z = -qp.z;
            if (cq_dot(qb, qn) < 0) qn.w = -qn.w, qn.x = -qn.x, qn.y = -qn.y, qn.z = -qn.z;
            cq q = { hermite(qa.w, (qa.w - qp.w) * s0, qb.w, (qn.w - qb.w) * s1, t),
                     hermite(qa.x, (qa.x - qp.x) * s0, qb.x, (qn.x - qb.x) * s1, t),
                     hermite(qa.y, (qa.y - qp.y) * s0, qb.y, (qn.y - qb.y) * s1, t),
                     hermite(qa.z, (qa.z - qp.z) * s0, qb.z, (qn.z - qb.z) * s1, t) };
            cq_to_f(cq_norm(q), r.rot[j]);
        }
        r.error = 0, r.used = 0;
        f[k] = r;
        refresh(p, &f[k]);
    }
}

// --- 7. The correction layer ------------------------------------------------------------------------------------------
void mocap_layer_init(McLayer* l, const char* name, int falloff) {
    memset(l, 0, sizeof *l);
    snprintf(l->name, sizeof l->name, "%s", name ? name : "");
    l->enabled = true;
    l->weight = 1.0f;
    l->falloff = falloff < 0 ? 0 : falloff;
}
void mocap_layer_free(McLayer* l) {
    if (!l) return;
    free(l->keys);
    l->keys = NULL, l->count = l->cap = 0;
}

static int key_cmp(int bone_a, int frame_a, int bone_b, int frame_b) {
    return bone_a != bone_b ? (bone_a < bone_b ? -1 : 1) : (frame_a < frame_b ? -1 : (frame_a > frame_b));
}

bool mocap_layer_set_key(McLayer* l, int frame, int bone, const float rot[4], const float offset[3]) {
    int i = 0;
    while (i < l->count && key_cmp(l->keys[i].bone, l->keys[i].frame, bone, frame) < 0) i++;
    if (i >= l->count || l->keys[i].bone != bone || l->keys[i].frame != frame) {
        if (l->count >= l->cap) {
            int nc = l->cap ? l->cap * 2 : 16;
            McKey* k = realloc(l->keys, sizeof(McKey) * (size_t)nc);
            if (!k) return false;
            l->keys = k, l->cap = nc;
        }
        memmove(&l->keys[i + 1], &l->keys[i], sizeof(McKey) * (size_t)(l->count - i));
        l->count++;
    }
    McKey* k = &l->keys[i];
    k->frame = frame, k->bone = bone;
    if (rot) cq_to_f(cq_from_f(rot), k->rot);
    else k->rot[0] = 1, k->rot[1] = k->rot[2] = k->rot[3] = 0;
    for (int c = 0; c < 3; c++) k->offset[c] = offset ? offset[c] : 0.0f;
    return true;
}

bool mocap_layer_key_rotation(McLayer* l, const MocapSkelFrame* base, int frame, int bone, const float want[4]) {
    if (!base || bone < 0 || bone >= MBJ_COUNT) return false;
    float d[4];
    cq_to_f(cq_norm(cq_mul(cq_conj(cq_from_f(base[frame].rot[bone])), cq_from_f(want))), d);
    return mocap_layer_set_key(l, frame, bone, d, NULL);
}
bool mocap_layer_key_root(McLayer* l, const MocapSkelFrame* base, int frame, const float want[3]) {
    if (!base) return false;
    float o[3] = { want[0] - base[frame].root[0], want[1] - base[frame].root[1], want[2] - base[frame].root[2] };
    return mocap_layer_set_key(l, frame, MCL_ROOT, NULL, o);
}
bool mocap_layer_remove_key(McLayer* l, int frame, int bone) {
    for (int i = 0; i < l->count; i++)
        if (l->keys[i].frame == frame && l->keys[i].bone == bone) {
            memmove(&l->keys[i], &l->keys[i + 1], sizeof(McKey) * (size_t)(l->count - i - 1));
            l->count--;
            return true;
        }
    return false;
}

void mocap_layer_eval(const McLayer* l, int bone, float frame, float rot[4], float offset[3]) {
    cq q = cq_id();
    double o[3] = { 0, 0, 0 };
    int a = 0, b;
    if (l && l->enabled && l->weight > 0) {
        while (a < l->count && l->keys[a].bone < bone) a++;
        b = a;
        while (b < l->count && l->keys[b].bone == bone) b++;
        if (b > a) {
            const McKey *first = &l->keys[a], *last = &l->keys[b - 1];
            const McKey *k0 = NULL, *k1 = NULL;
            double w = 1.0;
            if (frame <= first->frame) {
                k0 = k1 = first;
                w = l->falloff > 0 ? smoothstep(1.0 - (first->frame - frame) / (double)l->falloff) : 1.0;
            } else if (frame >= last->frame) {
                k0 = k1 = last;
                w = l->falloff > 0 ? smoothstep(1.0 - (frame - last->frame) / (double)l->falloff) : 1.0;
            } else {
                for (int i = a; i + 1 < b; i++)
                    if (frame >= l->keys[i].frame && frame <= l->keys[i + 1].frame) k0 = &l->keys[i], k1 = &l->keys[i + 1];
            }
            if (k0 && k1) {
                double u = k1->frame > k0->frame ? smoothstep((frame - k0->frame) / (double)(k1->frame - k0->frame)) : 0.0;
                q = cq_slerp(cq_from_f(k0->rot), cq_from_f(k1->rot), u);
                for (int c = 0; c < 3; c++) o[c] = k0->offset[c] + (k1->offset[c] - k0->offset[c]) * u;
                w *= l->weight;
                q = cq_slerp(cq_id(), q, w);
                for (int c = 0; c < 3; c++) o[c] *= w;
            }
        }
    }
    if (rot) cq_to_f(q, rot);
    if (offset)
        for (int c = 0; c < 3; c++) offset[c] = (float)o[c];
}

void mocap_layer_apply(const MocapActorProfile* p, const McLayer* layers, int layer_count, const MocapSkelFrame* base,
                       int frames, MocapSkelFrame* out) {
    for (int g = 0; g < frames; g++) {
        out[g] = base[g];
        for (int li = 0; li < layer_count; li++) {
            const McLayer* l = &layers[li];
            if (!l->enabled || l->count == 0) continue;
            float o[3], r[4];
            mocap_layer_eval(l, MCL_ROOT, (float)g, NULL, o);
            for (int c = 0; c < 3; c++) out[g].root[c] += o[c];
            for (int j = 0; j < MBJ_COUNT; j++) {
                if (mocap_skel_is_tip(j)) continue;
                mocap_layer_eval(l, j, (float)g, r, NULL);
                if (r[0] >= 0.9999999f) continue;
                cq_to_f(cq_norm(cq_mul(cq_from_f(out[g].rot[j]), cq_from_f(r))), out[g].rot[j]);
            }
        }
        refresh(p, &out[g]);
    }
}

#define MCL_TRACK_FLOATS 10
static void layer_track_name(const char* name, char* out, size_t cap) { snprintf(out, cap, "clean_layer:%s", name); }

bool mocap_layer_to_take(const McLayer* l, struct MocapTake* k) {
    char name[64];
    layer_track_name(l->name, name, sizeof name);
    int ti = mocap_take_add_track(k, name, MOCAP_TRACK_CURVES, -1, l->count + 1, 1, MCL_TRACK_FLOATS);
    if (ti < 0) return false;
    MocapTrack* t = &k->tracks[ti];
    float* h = mocap_track_at(t, 0, 0); // the header row: weight, falloff, enabled
    h[0] = l->weight, h[1] = (float)l->falloff, h[2] = l->enabled ? 1.0f : 0.0f;
    for (int i = 0; i < l->count; i++) {
        float* r = mocap_track_at(t, i + 1, 0);
        const McKey* key = &l->keys[i];
        r[0] = (float)key->frame, r[1] = (float)key->bone;
        memcpy(&r[2], key->rot, sizeof key->rot);
        memcpy(&r[6], key->offset, sizeof key->offset);
    }
    return true;
}

bool mocap_layer_from_take(McLayer* l, const struct MocapTake* k, const char* name) {
    char tn[64];
    layer_track_name(name, tn, sizeof tn);
    int ti = mocap_take_find_track(k, tn, -1);
    if (ti < 0) return false;
    const MocapTrack* t = &k->tracks[ti];
    if (t->channels != MCL_TRACK_FLOATS || t->point_count != 1 || t->frame_count < 1 || !t->data) return false;
    const float* h = t->data;
    mocap_layer_init(l, name, (int)h[1]);
    l->weight = h[0], l->enabled = h[2] != 0;
    for (int i = 1; i < t->frame_count; i++) {
        const float* r = t->data + (size_t)i * MCL_TRACK_FLOATS;
        if (!mocap_layer_set_key(l, (int)lroundf(r[0]), (int)lroundf(r[1]), &r[2], &r[6])) {
            mocap_layer_free(l);
            return false;
        }
    }
    return true;
}

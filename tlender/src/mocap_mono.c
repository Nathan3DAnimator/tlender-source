// The body from one camera (MC6). mocap_mono.h has the method; the tuning numbers were measured on MC4's bench
// (tlender_tests mocap-mono, notas-dev/onda-mocap-2/mc6.md).
#include "mocap_mono.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mocap_nn.h"
#include "mocap_pose3d.h"
#include "mocap_presence.h"
#include "mocap_skel.h"
#include "platform.h"

#define NP MMP_COUNT
#define NV (NP * 3)

static const char* const k_names[NP] = {
    "Hips", "Spine", "Chest", "UpperChest", "Neck", "Head", "HeadTop",
    "LeftShoulder", "LeftUpperArm", "LeftLowerArm", "LeftHand", "LeftHandTip",
    "RightShoulder", "RightUpperArm", "RightLowerArm", "RightHand", "RightHandTip",
    "LeftUpperLeg", "LeftLowerLeg", "LeftFoot", "LeftToes", "LeftToeTip",
    "RightUpperLeg", "RightLowerLeg", "RightFoot", "RightToes", "RightToeTip",
    "Nose", "LeftEye", "RightEye", "LeftEar", "RightEar", "LeftHeel", "RightHeel",
};
const char* mocap_mono_point_name(int p) { return p >= 0 && p < NP ? k_names[p] : ""; }

static const int8_t k_parent[NP] = {
    -1, MBJ_HIPS, MBJ_SPINE, MBJ_CHEST, MBJ_UPPER_CHEST, MBJ_NECK, MBJ_HEAD,
    MBJ_UPPER_CHEST, MBJ_L_SHOULDER, MBJ_L_UPPER_ARM, MBJ_L_LOWER_ARM, MBJ_L_HAND,
    MBJ_UPPER_CHEST, MBJ_R_SHOULDER, MBJ_R_UPPER_ARM, MBJ_R_LOWER_ARM, MBJ_R_HAND,
    MBJ_HIPS, MBJ_L_UPPER_LEG, MBJ_L_LOWER_LEG, MBJ_L_FOOT, MBJ_L_TOES,
    MBJ_HIPS, MBJ_R_UPPER_LEG, MBJ_R_LOWER_LEG, MBJ_R_FOOT, MBJ_R_TOES,
    MBJ_HEAD, MBJ_HEAD, MBJ_HEAD, MBJ_HEAD, MBJ_HEAD, MBJ_L_FOOT, MBJ_R_FOOT,
};

// The feet's points (contacts, floor) and the side of each
static const int k_foot_pts[2][4] = { { MBJ_L_FOOT, MMP_L_HEEL, MBJ_L_TOES, MBJ_L_TOE_TIP },
                                      { MBJ_R_FOOT, MMP_R_HEEL, MBJ_R_TOES, MBJ_R_TOE_TIP } };

void mocap_mono_defaults(MocapMonoSettings* s) {
    memset(s, 0, sizeof *s);
    s->height = 1.75f;
    s->px_sigma = 3.0f;
    s->prior_weight = 1.0f;
    s->smooth = 1.0f;
    s->measure_limbs = true;
    s->contacts = true;
    s->sweeps = 6;
    s->rigid_skeleton = true;
}

void mocap_mono_result_free(MocapMonoResult* r) {
    if (!r) return;
    free(r->t), free(r->joints), free(r->conf), free(r->contact), free(r->points), free(r->cam), free(r->rot);
    memset(r, 0, sizeof *r);
}

// --- Small vector helpers -----------------------------------------------------------------------------------------------
static inline float v3dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static inline float v3len(const float* a) { return sqrtf(v3dot(a, a)); }
static inline void v3sub(const float* a, const float* b, float* o) { o[0] = a[0] - b[0], o[1] = a[1] - b[1], o[2] = a[2] - b[2]; }
static inline void v3cross(const float* a, const float* b, float* o) {
    float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
    o[0] = x, o[1] = y, o[2] = z;
}
static inline bool v3norm(float* a) {
    float l = v3len(a);
    if (l < 1e-12f) return false;
    a[0] /= l, a[1] /= l, a[2] /= l;
    return true;
}
static inline void m3v(const float* R, const float* v, float* o) { // o = R v (row major)
    float x = R[0] * v[0] + R[1] * v[1] + R[2] * v[2], y = R[3] * v[0] + R[4] * v[1] + R[5] * v[2],
          z = R[6] * v[0] + R[7] * v[1] + R[8] * v[2];
    o[0] = x, o[1] = y, o[2] = z;
}
static inline void m3tv(const float* R, const float* v, float* o) { // o = R^T v
    float x = R[0] * v[0] + R[3] * v[1] + R[6] * v[2], y = R[1] * v[0] + R[4] * v[1] + R[7] * v[2],
          z = R[2] * v[0] + R[5] * v[1] + R[8] * v[2];
    o[0] = x, o[1] = y, o[2] = z;
}
static void m3mul(const float* A, const float* B, float* O) {
    float r[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) r[i * 3 + j] = A[i * 3] * B[j] + A[i * 3 + 1] * B[3 + j] + A[i * 3 + 2] * B[6 + j];
    memcpy(O, r, sizeof r);
}

// Kabsch: R (row major) rotating the centered a onto the centered b (weights w), by the polar part of the 3x3 covariance
// (Horn's quaternion method).
static void kabsch(const float (*a)[3], const float (*b)[3], const float* w, int n, float R[9], float ca[3], float cb[3]) {
    double sw = 0, A[3] = { 0, 0, 0 }, B[3] = { 0, 0, 0 };
    for (int i = 0; i < n; i++) {
        double wi = w ? w[i] : 1.0;
        sw += wi;
        for (int k = 0; k < 3; k++) A[k] += wi * a[i][k], B[k] += wi * b[i][k];
    }
    if (sw <= 0) sw = 1;
    for (int k = 0; k < 3; k++) A[k] /= sw, B[k] /= sw, ca[k] = (float)A[k], cb[k] = (float)B[k];
    double S[3][3] = { { 0 } };
    for (int i = 0; i < n; i++) {
        double wi = w ? w[i] : 1.0;
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) S[r][c] += wi * (a[i][r] - A[r]) * (b[i][c] - B[c]);
    }
    double N[4][4] = {
        { S[0][0] + S[1][1] + S[2][2], S[1][2] - S[2][1], S[2][0] - S[0][2], S[0][1] - S[1][0] },
        { S[1][2] - S[2][1], S[0][0] - S[1][1] - S[2][2], S[0][1] + S[1][0], S[2][0] + S[0][2] },
        { S[2][0] - S[0][2], S[0][1] + S[1][0], -S[0][0] + S[1][1] - S[2][2], S[1][2] + S[2][1] },
        { S[0][1] - S[1][0], S[2][0] + S[0][2], S[1][2] + S[2][1], -S[0][0] - S[1][1] + S[2][2] },
    };
    // the largest eigenvector by power iteration on N + shift
    double q[4] = { 1, 0, 0, 0 }, sh = 0;
    for (int r = 0; r < 4; r++) {
        double s = 0;
        for (int c = 0; c < 4; c++) s += fabs(N[r][c]);
        if (s > sh) sh = s;
    }
    for (int it = 0; it < 60; it++) {
        double nq[4];
        for (int r = 0; r < 4; r++) {
            nq[r] = sh * q[r];
            for (int c = 0; c < 4; c++) nq[r] += N[r][c] * q[c];
        }
        double l = sqrt(nq[0] * nq[0] + nq[1] * nq[1] + nq[2] * nq[2] + nq[3] * nq[3]);
        if (l < 1e-300) break;
        for (int r = 0; r < 4; r++) q[r] = nq[r] / l;
    }
    double w0 = q[0], x = q[1], y = q[2], z = q[3];
    R[0] = (float)(1 - 2 * (y * y + z * z)), R[1] = (float)(2 * (x * y - w0 * z)), R[2] = (float)(2 * (x * z + w0 * y));
    R[3] = (float)(2 * (x * y + w0 * z)), R[4] = (float)(1 - 2 * (x * x + z * z)), R[5] = (float)(2 * (y * z - w0 * x));
    R[6] = (float)(2 * (x * z - w0 * y)), R[7] = (float)(2 * (y * z + w0 * x)), R[8] = (float)(1 - 2 * (x * x + y * y));
}

// --- The skeleton (PROVISIONAL: MC5's mocap_skel.h replaces it at the merge) ----------------------------------------------

typedef struct MmLink {
    uint8_t a, b;
    float len, w; // the distance and its weight (1 / sigma^2)
} MmLink;

#define MM_MAX_LINKS 200

typedef struct MmSkel {
    float tpl[NP][3];  // rest pose: x the actor's right, y forward, z up (m; right handed)
    float rest_z[NP];  // the height of each point standing (the feet's above the floor)
    MmLink link[MM_MAX_LINKS];
    int nlink;
    float k;           // height / 1.75
} MmSkel;

// Limb lengths (m) for a 1.75 m actor; measured ones replace them
typedef struct MmLimbs {
    float thigh, shin, upper_arm, forearm;
} MmLimbs;

static void skel_links(MmSkel* S);

// The actor's profile: each known bone takes its length along the template's direction (parents come first in the
// point order), the points below it follow
static void skel_profile(MmSkel* S, const float* profile) {
    float old[NP][3];
    memcpy(old, S->tpl, sizeof old);
    for (int p = 1; p < NP; p++) {
        int q = k_parent[p];
        float d[3];
        v3sub(old[p], old[q], d);
        float len = v3len(d);
        if (p < MBJ_COUNT && profile[p] > 0.005f && len > 1e-6f)
            for (int k = 0; k < 3; k++) d[k] *= profile[p] / len;
        for (int k = 0; k < 3; k++) S->tpl[p][k] = S->tpl[q][k] + d[k];
    }
    float low = fminf(S->tpl[MBJ_L_TOE_TIP][2], S->tpl[MBJ_R_TOE_TIP][2]) - 0.01f * S->k;
    for (int i = 0; i < NP; i++) S->rest_z[i] = S->tpl[i][2] - low;
    skel_links(S);
}

static void skel_template(MmSkel* S, float height, const MmLimbs* lim) {
    float k = height / 1.75f;
    S->k = k;
    float thigh = lim ? lim->thigh : 0.41f * k, shin = lim ? lim->shin : 0.42f * k;
    float ua = lim ? lim->upper_arm : 0.29f * k, fa = lim ? lim->forearm : 0.25f * k;
    float(*T)[3] = S->tpl;
    memset(T, 0, sizeof S->tpl);
#define P(i, x, y, z) (T[i][0] = (x), T[i][1] = (y), T[i][2] = (z))
    float zul = 0.91f * k;
    P(MBJ_HIPS, 0, 0, 0.95f * k);
    P(MBJ_SPINE, 0, -0.01f * k, 1.05f * k);
    P(MBJ_CHEST, 0, -0.01f * k, 1.20f * k);
    P(MBJ_UPPER_CHEST, 0, -0.01f * k, 1.32f * k);
    P(MBJ_NECK, 0, 0, 1.45f * k);
    P(MBJ_HEAD, 0, 0.01f * k, 1.55f * k);
    P(MBJ_HEAD_TOP, 0, 0, 1.75f * k);
    P(MMP_NOSE, 0, 0.105f * k, 1.62f * k);
    for (int s = 0; s < 2; s++) {
        float x = s == 0 ? -1.0f : 1.0f; // the left side at -x
        int sh = s == 0 ? MBJ_L_SHOULDER : MBJ_R_SHOULDER;
        P(sh, x * 0.03f * k, 0, 1.40f * k);
        P(sh + 1, x * 0.18f * k, 0, 1.40f * k);
        P(sh + 2, x * 0.18f * k, 0, 1.40f * k - ua);
        P(sh + 3, x * 0.18f * k, 0, 1.40f * k - ua - fa);
        P(sh + 4, x * 0.18f * k, 0, 1.40f * k - ua - fa - 0.18f * k);
        int ul = s == 0 ? MBJ_L_UPPER_LEG : MBJ_R_UPPER_LEG;
        float za = zul - thigh - shin; // the ankle
        P(ul, x * 0.09f * k, 0, zul);
        P(ul + 1, x * 0.09f * k, 0, zul - thigh);
        P(ul + 2, x * 0.09f * k, 0, za);
        P(ul + 3, x * 0.09f * k, 0.13f * k, za - 0.06f * k);
        P(ul + 4, x * 0.09f * k, 0.20f * k, za - 0.07f * k);
        P(s == 0 ? MMP_L_HEEL : MMP_R_HEEL, x * 0.09f * k, -0.05f * k, za - 0.06f * k);
        P(s == 0 ? MMP_L_EYE : MMP_R_EYE, x * 0.032f * k, 0.085f * k, 1.66f * k);
        P(s == 0 ? MMP_L_EAR : MMP_R_EAR, x * 0.075f * k, 0, 1.63f * k);
    }
    // the floor under the template: the lowest foot point (the toe tip) 1 cm above it
    float low = T[MBJ_L_TOE_TIP][2] - 0.01f * k;
    for (int i = 0; i < NP; i++) S->rest_z[i] = T[i][2] - low;
#undef P
    skel_links(S);
}

// The links from the rest pose: bones, rigid groups, soft ones
static void skel_links(MmSkel* S) {
    float(*T)[3] = S->tpl;
    S->nlink = 0;
#define L(a_, b_, sig)                                                                                                 \
    do {                                                                                                               \
        if (S->nlink < MM_MAX_LINKS) {                                                                                 \
            MmLink* l_ = &S->link[S->nlink++];                                                                         \
            l_->a = (uint8_t)(a_), l_->b = (uint8_t)(b_);                                                              \
            float d_[3];                                                                                               \
            v3sub(T[a_], T[b_], d_);                                                                                   \
            l_->len = v3len(d_), l_->w = 1.0f / ((sig) * (sig));                                                       \
        }                                                                                                              \
    } while (0)
    for (int i = 0; i < NP; i++)
        if (k_parent[i] >= 0) L(i, k_parent[i], 0.005f);
    static const int head[] = { MBJ_HEAD, MBJ_HEAD_TOP, MMP_NOSE, MMP_L_EYE, MMP_R_EYE, MMP_L_EAR, MMP_R_EAR };
    static const int pelvis[] = { MBJ_HIPS, MBJ_SPINE, MBJ_L_UPPER_LEG, MBJ_R_UPPER_LEG };
    static const int chest[] = { MBJ_CHEST, MBJ_UPPER_CHEST, MBJ_NECK, MBJ_L_SHOULDER, MBJ_R_SHOULDER };
    static const struct { const int* p; int n; float sig; } groups[] = {
        { head, 7, 0.008f }, { pelvis, 4, 0.008f }, { chest, 5, 0.01f },
    };
    for (int g = 0; g < 3; g++)
        for (int i = 0; i < groups[g].n; i++)
            for (int j = i + 1; j < groups[g].n; j++) {
                int a = groups[g].p[i], b = groups[g].p[j];
                if (k_parent[a] == b || k_parent[b] == a) continue;
                L(a, b, groups[g].sig);
            }
    for (int s = 0; s < 2; s++) {
        int ua_ = s == 0 ? MBJ_L_UPPER_ARM : MBJ_R_UPPER_ARM, ul = s == 0 ? MBJ_L_UPPER_LEG : MBJ_R_UPPER_LEG;
        int ft = s == 0 ? MBJ_L_FOOT : MBJ_R_FOOT, he = s == 0 ? MMP_L_HEEL : MMP_R_HEEL;
        L(ua_, MBJ_NECK, 0.02f); L(ua_, MBJ_UPPER_CHEST, 0.02f); L(ua_, MBJ_CHEST, 0.025f);
        L(ua_, s == 0 ? MBJ_R_UPPER_ARM : MBJ_L_UPPER_ARM, 0.03f);
        L(ul, ua_, 0.04f);                         // the torso bends and twists a little
        L(he, ft + 1, 0.006f); L(ft, ft + 2, 0.02f); // heel - toes rigid; ankle - toe tip (the toes bend)
        L(he, ft + 2, 0.02f);
    }
    L(MBJ_HIPS, MBJ_CHEST, 0.03f); L(MBJ_HIPS, MBJ_UPPER_CHEST, 0.04f); L(MBJ_SPINE, MBJ_UPPER_CHEST, 0.02f);
    L(MBJ_L_UPPER_LEG, MBJ_CHEST, 0.04f); L(MBJ_R_UPPER_LEG, MBJ_CHEST, 0.04f);
#undef L
}

// --- The per frame solve ------------------------------------------------------------------------------------------------

// The pairs the 3D guess gives as directions
static const uint8_t k_prior_pairs[][2] = {
    { MBJ_L_UPPER_ARM, MBJ_L_LOWER_ARM }, { MBJ_L_LOWER_ARM, MBJ_L_HAND }, { MBJ_L_HAND, MBJ_L_HAND_TIP },
    { MBJ_R_UPPER_ARM, MBJ_R_LOWER_ARM }, { MBJ_R_LOWER_ARM, MBJ_R_HAND }, { MBJ_R_HAND, MBJ_R_HAND_TIP },
    { MBJ_L_UPPER_LEG, MBJ_L_LOWER_LEG }, { MBJ_L_LOWER_LEG, MBJ_L_FOOT }, { MBJ_L_FOOT, MMP_L_HEEL }, { MBJ_L_FOOT, MBJ_L_TOE_TIP },
    { MBJ_R_UPPER_LEG, MBJ_R_LOWER_LEG }, { MBJ_R_LOWER_LEG, MBJ_R_FOOT }, { MBJ_R_FOOT, MMP_R_HEEL }, { MBJ_R_FOOT, MBJ_R_TOE_TIP },
    { MBJ_R_UPPER_ARM, MBJ_L_UPPER_ARM }, { MBJ_R_UPPER_LEG, MBJ_L_UPPER_LEG },
    { MBJ_L_UPPER_LEG, MBJ_L_UPPER_ARM }, { MBJ_R_UPPER_LEG, MBJ_R_UPPER_ARM },
    { MMP_R_EAR, MMP_L_EAR }, { MMP_L_EAR, MMP_NOSE }, { MMP_R_EAR, MMP_NOSE },
};
#define NPAIRS ((int)(sizeof k_prior_pairs / sizeof k_prior_pairs[0]))

typedef struct MmCam {
    float Rcw[9]; // world -> camera
    float C[3];   // the center in the world
} MmCam;

typedef struct MmFrame {
    const float* obs;        // NP * 3
    float pdir[NPAIRS][4];   // the guess's directions (world, unit) and confidence (0: none)
    MmCam cam;
    float tgt[NP][3];        // temporal target and its weight (0: none)
    float tw[NP];
    const float* anchor;     // NP * 4: x y z weight (contacts), NULL
    bool floor;              // the floor at z = 0 is known (world solve)
    bool valid;              // enough 2D to solve
} MmFrame;

typedef struct MmSolver {
    const MmSkel* S;
    MocapMonoLens lens;
    float px_w;              // 1 / sigma_px^2
    float prior_w;
    double* H;               // NV * NV
    double* Hc;              // its factored copy
    double* g;
} MmSolver;

static void sys_add1(MmSolver* s, int pa, const float* ja, int pb, const float* jb, float r, float w) {
    // one residual r with Jacobian ja on point pa and jb on point pb (pb -1: none)
    int idx[2] = { pa, pb };
    const float* J[2] = { ja, jb };
    for (int A = 0; A < 2; A++) {
        if (idx[A] < 0) continue;
        for (int i = 0; i < 3; i++) {
            int ri = idx[A] * 3 + i;
            s->g[ri] += (double)w * J[A][i] * r;
            for (int B = 0; B < 2; B++) {
                if (idx[B] < 0) continue;
                for (int j = 0; j < 3; j++) s->H[(size_t)ri * NV + idx[B] * 3 + j] += (double)w * J[A][i] * J[B][j];
            }
        }
    }
}

// The cost and (when build) the normal equations at X
static double frame_cost(MmSolver* s, const MmFrame* f, const float* X, bool build, const float fwd[3]) {
    const MmSkel* S = s->S;
    double cost = 0;
    if (build) memset(s->H, 0, sizeof(double) * NV * NV), memset(s->g, 0, sizeof(double) * NV);
    const MocapMonoLens* L = &s->lens;
    // the 2D, robust (Huber at 2.5 sigma)
    for (int p = 0; p < NP && f->valid; p++) {
        float c = f->obs[p * 3 + 2];
        if (c <= 0) continue;
        float d[3], xc[3];
        v3sub(X + p * 3, f->cam.C, d);
        m3v(f->cam.Rcw, d, xc);
        if (xc[2] < 0.05f) continue;
        float iz = 1.0f / xc[2];
        float u = L->fx * xc[0] * iz + L->cx, v = L->fy * xc[1] * iz + L->cy;
        float ru = u - f->obs[p * 3], rv = v - f->obs[p * 3 + 1];
        float w = s->px_w * c;
        float e = sqrtf((ru * ru + rv * rv) * w), k = 2.5f;
        float hw = e <= k ? 1.0f : k / e;
        cost += e <= k ? 0.5 * e * e : k * (e - 0.5 * k);
        if (!build) continue;
        // d u / d X = [fx/z, 0, -fx x/z^2] Rcw
        float du[3] = { L->fx * iz, 0, -L->fx * xc[0] * iz * iz }, dv[3] = { 0, L->fy * iz, -L->fy * xc[1] * iz * iz };
        float ju[3], jv[3];
        m3tv(f->cam.Rcw, du, ju);
        m3tv(f->cam.Rcw, dv, jv);
        sys_add1(s, p, ju, -1, NULL, ru, w * hw);
        sys_add1(s, p, jv, -1, NULL, rv, w * hw);
    }
    // the skeleton's lengths
    for (int i = 0; i < S->nlink; i++) {
        const MmLink* l = &S->link[i];
        float d[3];
        v3sub(X + l->a * 3, X + l->b * 3, d);
        float len = v3len(d);
        if (len < 1e-6f) continue;
        float r = len - l->len;
        cost += 0.5 * l->w * r * r;
        if (!build) continue;
        float n[3] = { d[0] / len, d[1] / len, d[2] / len }, nn[3] = { -n[0], -n[1], -n[2] };
        sys_add1(s, l->a, n, l->b, nn, r, l->w);
    }
    // the 3D guess: b - a = len * dir
    for (int i = 0; i < NPAIRS && s->prior_w > 0; i++) {
        float c = f->pdir[i][3];
        if (c <= 0) continue;
        int a = k_prior_pairs[i][0], b = k_prior_pairs[i][1];
        float tl[3];
        v3sub(S->tpl[b], S->tpl[a], tl);
        float len = v3len(tl), w = s->prior_w * c;
        for (int k = 0; k < 3; k++) {
            float r = X[b * 3 + k] - X[a * 3 + k] - len * f->pdir[i][k];
            cost += 0.5 * w * r * r;
            if (!build) continue;
            float ja[3] = { 0, 0, 0 }, jb[3] = { 0, 0, 0 };
            ja[k] = -1, jb[k] = 1;
            sys_add1(s, a, ja, b, jb, r, w);
        }
    }
    // time
    for (int p = 0; p < NP; p++) {
        if (f->tw[p] <= 0) continue;
        for (int k = 0; k < 3; k++) {
            float r = X[p * 3 + k] - f->tgt[p][k];
            cost += 0.5 * f->tw[p] * r * r;
            if (!build) continue;
            float j[3] = { 0, 0, 0 };
            j[k] = 1;
            sys_add1(s, p, j, -1, NULL, r, f->tw[p]);
        }
    }
    // contacts
    for (int p = 0; f->anchor && p < NP; p++) {
        float w = f->anchor[p * 4 + 3];
        if (w <= 0) continue;
        for (int k = 0; k < 3; k++) {
            float r = X[p * 3 + k] - f->anchor[p * 4 + k];
            float wk = k == 2 ? w * 0.25f : w;
            cost += 0.5 * wk * r * r;
            if (!build) continue;
            float j[3] = { 0, 0, 0 };
            j[k] = 1;
            sys_add1(s, p, j, -1, NULL, r, wk);
        }
    }
    // the floor (one-sided): every foot point at least its standing height minus a little
    if (f->floor) {
        float wf = 1.0f / (0.01f * 0.01f);
        for (int sd = 0; sd < 2; sd++)
            for (int q = 0; q < 4; q++) {
                int p = k_foot_pts[sd][q];
                float lo = S->rest_z[p] - 0.015f * S->k;
                float r = X[p * 3 + 2] - lo;
                if (r >= 0) continue;
                cost += 0.5 * wf * r * r;
                if (!build) continue;
                float j[3] = { 0, 0, 1 };
                sys_add1(s, p, j, -1, NULL, r, wf);
            }
    }
    // knees forward, toes forward, nose forward (relative to the body's forward, held fixed in this step)
    if (fwd) {
        float wl = 1.0f / (0.02f * 0.02f);
        for (int sd = 0; sd < 2; sd++) {
            int ul = sd == 0 ? MBJ_L_UPPER_LEG : MBJ_R_UPPER_LEG;
            // knee: (knee - (hip + ankle) / 2) . fwd >= 0
            float e = 0;
            for (int k = 0; k < 3; k++) e += (X[(ul + 1) * 3 + k] - 0.5f * (X[ul * 3 + k] + X[(ul + 2) * 3 + k])) * fwd[k];
            if (e < 0) {
                cost += 0.5 * wl * e * e;
                if (build) {
                    float jk[3] = { fwd[0], fwd[1], fwd[2] }, jh[3] = { -0.5f * fwd[0], -0.5f * fwd[1], -0.5f * fwd[2] };
                    sys_add1(s, ul + 1, jk, ul, jh, e, wl);
                    sys_add1(s, ul + 2, jh, -1, NULL, e, wl);
                }
            }
            // toes: (toe tip - heel) . fwd >= 0
            int he = sd == 0 ? MMP_L_HEEL : MMP_R_HEEL;
            e = 0;
            for (int k = 0; k < 3; k++) e += (X[(ul + 4) * 3 + k] - X[he * 3 + k]) * fwd[k];
            if (e < 0) {
                cost += 0.5 * wl * e * e;
                if (build) {
                    float jt[3] = { fwd[0], fwd[1], fwd[2] }, jh[3] = { -fwd[0], -fwd[1], -fwd[2] };
                    sys_add1(s, ul + 4, jt, he, jh, e, wl);
                }
            }
        }
        float e = 0;
        for (int k = 0; k < 3; k++) e += (X[MMP_NOSE * 3 + k] - 0.5f * (X[MMP_L_EAR * 3 + k] + X[MMP_R_EAR * 3 + k])) * fwd[k];
        if (e < 0) {
            cost += 0.5 * wl * e * e;
            if (build) {
                float jn[3] = { fwd[0], fwd[1], fwd[2] }, je[3] = { -0.5f * fwd[0], -0.5f * fwd[1], -0.5f * fwd[2] };
                sys_add1(s, MMP_NOSE, jn, MMP_L_EAR, je, e, wl);
                sys_add1(s, MMP_R_EAR, je, -1, NULL, e, wl);
            }
        }
    }
    return cost;
}

// The body's forward (world): left (right -> left hip and shoulder) x up (hips -> neck)
static bool body_axes(const float* X, float fwd[3], float up[3]) {
    float left[3], a[3], b[3];
    v3sub(X + MBJ_L_UPPER_LEG * 3, X + MBJ_R_UPPER_LEG * 3, a);
    v3sub(X + MBJ_L_UPPER_ARM * 3, X + MBJ_R_UPPER_ARM * 3, b);
    for (int k = 0; k < 3; k++) left[k] = a[k] + b[k];
    v3sub(X + MBJ_NECK * 3, X + MBJ_HIPS * 3, up);
    if (!v3norm(up)) return false;
    v3cross(left, up, fwd);
    return v3norm(fwd);
}

// Cholesky solve of (H + lambda diag) x = -g; false when not positive
static bool chol_solve(double* H, const double* g, double lambda, double* x) {
    int n = NV;
    for (int i = 0; i < n; i++) H[(size_t)i * n + i] += lambda * (H[(size_t)i * n + i] + 1e-6);
    for (int j = 0; j < n; j++) {
        double d = H[(size_t)j * n + j];
        for (int k = 0; k < j; k++) d -= H[(size_t)j * n + k] * H[(size_t)j * n + k];
        if (d <= 1e-18) return false;
        d = sqrt(d);
        H[(size_t)j * n + j] = d;
        for (int i = j + 1; i < n; i++) {
            double s = H[(size_t)i * n + j];
            for (int k = 0; k < j; k++) s -= H[(size_t)i * n + k] * H[(size_t)j * n + k];
            H[(size_t)i * n + j] = s / d;
        }
    }
    for (int i = 0; i < n; i++) {
        double s = -g[i];
        for (int k = 0; k < i; k++) s -= H[(size_t)i * n + k] * x[k];
        x[i] = s / H[(size_t)i * n + i];
    }
    for (int i = n - 1; i >= 0; i--) {
        double s = x[i];
        for (int k = i + 1; k < n; k++) s -= H[(size_t)k * n + i] * x[k];
        x[i] = s / H[(size_t)i * n + i];
    }
    return true;
}

// Gauss-Newton with a little damping on one frame (X in, out)
static void solve_frame(MmSolver* s, const MmFrame* f, float* X, int iters, bool limits) {
    double dx[NV];
    float Xn[NV];
    double lambda = 1e-4;
    for (int it = 0; it < iters; it++) {
        float fwd[3], up[3];
        bool ax = limits && body_axes(X, fwd, up);
        double c0 = frame_cost(s, f, X, true, ax ? fwd : NULL);
        bool stepped = false;
        for (int tries = 0; tries < 4 && !stepped; tries++) {
            memcpy(s->Hc, s->H, sizeof(double) * NV * NV);
            bool ok = chol_solve(s->Hc, s->g, lambda, dx);
            if (!ok) {
                lambda *= 10;
                continue;
            }
            for (int i = 0; i < NV; i++) Xn[i] = X[i] + (float)dx[i];
            double c1 = frame_cost(s, f, Xn, false, ax ? fwd : NULL);
            if (c1 <= c0) {
                memcpy(X, Xn, sizeof Xn);
                lambda = lambda * 0.3 > 1e-7 ? lambda * 0.3 : 1e-7;
                stepped = true;
            } else {
                lambda *= 10;
            }
        }
        if (!stepped) break;
    }
}

// --- Initialization -------------------------------------------------------------------------------------------------------

// Fill the points not set (has[p] false) from the template turned by the body's rotation (Kabsch of the set points),
// walking the skeleton from the set ones.
static void fill_missing(const MmSkel* S, float* X, bool* has) {
    float a[NP][3], b[NP][3], R[9], ca[3], cb[3];
    int n = 0;
    for (int p = 0; p < NP; p++)
        if (has[p]) memcpy(a[n], S->tpl[p], 12), memcpy(b[n], X + p * 3, 12), n++;
    if (n < 3) return;
    kabsch((const float(*)[3])a, (const float(*)[3])b, NULL, n, R, ca, cb);
    // a few passes: a point next to a set one (parent or child) takes the template's offset turned
    for (int pass = 0; pass < 8; pass++) {
        bool any = false;
        for (int p = 0; p < NP; p++) {
            if (has[p]) continue;
            int ref = -1;
            if (k_parent[p] >= 0 && has[k_parent[p]]) ref = k_parent[p];
            for (int c = 0; c < NP && ref < 0; c++)
                if (k_parent[c] == p && has[c]) ref = c;
            if (ref < 0) continue;
            float d[3], r[3];
            v3sub(S->tpl[p], S->tpl[ref], d);
            m3v(R, d, r);
            for (int k = 0; k < 3; k++) X[p * 3 + k] = X[ref * 3 + k] + r[k];
            has[p] = true, any = true;
        }
        if (!any) break;
    }
    for (int p = 0; p < NP; p++) // whatever stayed unset (no neighbor at all): the template, placed
        if (!has[p]) {
            float d[3], r[3];
            v3sub(S->tpl[p], ca, d);
            m3v(R, d, r);
            for (int k = 0; k < 3; k++) X[p * 3 + k] = cb[k] + r[k];
            has[p] = true;
        }
}

// One frame's first guess in the camera's coordinates. false: too little to go on.
static bool init_frame(const MmSkel* S, const MocapMonoLens* L, const float* obs, const float* prior, float* X) {
    bool has[NP] = { false };
    int nobs = 0;
    for (int p = 0; p < NP; p++) nobs += obs[p * 3 + 2] > 0;
    if (nobs < 5) return false;
    int npr = 0;
    for (int p = 0; prior && p < NP; p++) npr += prior[p * 4 + 3] > 0.2f && obs[p * 3 + 2] > 0;
    if (npr >= 6) {
        // the guess scaled to the skeleton (the pairs' lengths), then placed by its 2D (a linear fit of the translation)
        double sl = 0, sp = 0;
        for (int i = 0; i < NPAIRS; i++) {
            int a = k_prior_pairs[i][0], b = k_prior_pairs[i][1];
            if (prior[a * 4 + 3] <= 0.2f || prior[b * 4 + 3] <= 0.2f) continue;
            float d[3], t[3];
            v3sub(prior + b * 4, prior + a * 4, d);
            v3sub(S->tpl[b], S->tpl[a], t);
            sl += v3len(t), sp += v3len(d);
        }
        float sc = sp > 1e-6 ? (float)(sl / sp) : 1.0f;
        double A[3][3] = { { 0 } }, B[3] = { 0, 0, 0 };
        for (int p = 0; p < NP; p++) {
            if (prior[p * 4 + 3] <= 0.2f || obs[p * 3 + 2] <= 0) continue;
            float Q[3] = { prior[p * 4] * sc, prior[p * 4 + 1] * sc, prior[p * 4 + 2] * sc };
            float a = (obs[p * 3] - L->cx) / L->fx, b = (obs[p * 3 + 1] - L->cy) / L->fy, w = obs[p * 3 + 2];
            // tx - a tz = a Qz - Qx ; ty - b tz = b Qz - Qy
            double r1[3] = { 1, 0, -a }, r2[3] = { 0, 1, -b }, y1 = a * Q[2] - Q[0], y2 = b * Q[2] - Q[1];
            for (int i = 0; i < 3; i++) {
                for (int j = 0; j < 3; j++) A[i][j] += w * (r1[i] * r1[j] + r2[i] * r2[j]);
                B[i] += w * (r1[i] * y1 + r2[i] * y2);
            }
        }
        // 3x3 solve (Cramer)
        double det = A[0][0] * (A[1][1] * A[2][2] - A[1][2] * A[2][1]) - A[0][1] * (A[1][0] * A[2][2] - A[1][2] * A[2][0]) +
                     A[0][2] * (A[1][0] * A[2][1] - A[1][1] * A[2][0]);
        if (fabs(det) > 1e-12) {
            double t[3];
            for (int c = 0; c < 3; c++) {
                double M[3][3];
                memcpy(M, A, sizeof M);
                for (int r = 0; r < 3; r++) M[r][c] = B[r];
                t[c] = (M[0][0] * (M[1][1] * M[2][2] - M[1][2] * M[2][1]) - M[0][1] * (M[1][0] * M[2][2] - M[1][2] * M[2][0]) +
                        M[0][2] * (M[1][0] * M[2][1] - M[1][1] * M[2][0])) / det;
            }
            double zmin = 1e30; // every placed point in front of the camera
            for (int p = 0; p < NP; p++)
                if (prior[p * 4 + 3] > 0.2f && prior[p * 4 + 2] * sc + t[2] < zmin) zmin = prior[p * 4 + 2] * sc + t[2];
            if (zmin > 0.3) {
                for (int p = 0; p < NP; p++)
                    if (prior[p * 4 + 3] > 0.2f) {
                        for (int k = 0; k < 3; k++) X[p * 3 + k] = prior[p * 4 + k] * sc + (float)t[k];
                        has[p] = true;
                    }
                fill_missing(S, X, has);
                return true;
            }
        }
    }
    // no guess: every seen point at the depth the torso's size gives
    float best = 0, z = 0;
    static const int pairs[][2] = { { MBJ_L_UPPER_ARM, MBJ_L_UPPER_LEG }, { MBJ_R_UPPER_ARM, MBJ_R_UPPER_LEG },
                                    { MBJ_L_UPPER_LEG, MBJ_L_LOWER_LEG }, { MBJ_R_UPPER_LEG, MBJ_R_LOWER_LEG },
                                    { MBJ_L_LOWER_LEG, MBJ_L_FOOT }, { MBJ_R_LOWER_LEG, MBJ_R_FOOT } };
    for (int i = 0; i < 6; i++) {
        int a = pairs[i][0], b = pairs[i][1];
        if (obs[a * 3 + 2] <= 0 || obs[b * 3 + 2] <= 0) continue;
        float du = (obs[a * 3] - obs[b * 3]) / L->fx, dv = (obs[a * 3 + 1] - obs[b * 3 + 1]) / L->fy;
        float d2 = sqrtf(du * du + dv * dv);
        float t[3];
        v3sub(S->tpl[a], S->tpl[b], t);
        if (d2 > best) best = d2, z = v3len(t) / d2; // the longest in the image: the least foreshortened
    }
    if (best <= 0) return false;
    for (int p = 0; p < NP; p++)
        if (obs[p * 3 + 2] > 0) {
            X[p * 3] = (obs[p * 3] - L->cx) / L->fx * z, X[p * 3 + 1] = (obs[p * 3 + 1] - L->cy) / L->fy * z, X[p * 3 + 2] = z;
            has[p] = true;
        }
    fill_missing(S, X, has);
    // a standing body facing the camera: push the template's depth in (feet and nose toward the camera)
    return true;
}

// --- The take -------------------------------------------------------------------------------------------------------------

typedef struct MmTake {
    int F;
    const MocapMonoInput* in;
    const MocapMonoSettings* set;
    MmSkel S;
    MmFrame* fr;
    float* X;        // F * NV
    bool* valid;
    float* anchor;   // F * NP * 4
    MmCam* cam;      // per frame (world solve)
    float* obs;      // F * NP * 3: the input's 2D (a copy: the steps to come may fix it)
    float* prior;    // F * NP * 4: the input's 3D guess (a copy; NULL: none)
} MmTake;

// The temporal targets of frame t from its neighbors (the acceleration's Gauss-Seidel step)
static void temporal_target(MmTake* T, int t, float strength) {
    MmFrame* f = &T->fr[t];
    memset(f->tw, 0, sizeof f->tw);
    if (strength <= 0) return;
    int F = T->F;
    const double* tt = T->in->t;
    double dt = 1.0 / 30.0;
    if (t > 0 && t + 1 < F) dt = (tt[t + 1] - tt[t - 1]) * 0.5;
    else if (t + 1 < F) dt = tt[t + 1] - tt[t];
    else if (t > 0) dt = tt[t] - tt[t - 1];
    if (dt <= 1e-4) dt = 1.0 / 30.0;
    for (int p = 0; p < NP; p++) {
        // the acceleration the joint may have (m/s^2): hands and feet move faster
        bool fast = p == MBJ_L_HAND || p == MBJ_R_HAND || p == MBJ_L_HAND_TIP || p == MBJ_R_HAND_TIP || p == MBJ_L_FOOT ||
                    p == MBJ_R_FOOT || p == MBJ_L_TOES || p == MBJ_R_TOES || p == MBJ_L_TOE_TIP || p == MBJ_R_TOE_TIP ||
                    p == MMP_L_HEEL || p == MMP_R_HEEL || p == MBJ_L_LOWER_ARM || p == MBJ_R_LOWER_ARM;
        float acc = (fast ? 40.0f : 20.0f) / strength;
        float sig = acc * (float)(dt * dt);
        float lam = 1.0f / (sig * sig);
        const float* Xm1 = t >= 1 ? T->X + (size_t)(t - 1) * NV + p * 3 : NULL;
        const float* Xp1 = t + 1 < F ? T->X + (size_t)(t + 1) * NV + p * 3 : NULL;
        const float* Xm2 = t >= 2 ? T->X + (size_t)(t - 2) * NV + p * 3 : NULL;
        const float* Xp2 = t + 2 < F ? T->X + (size_t)(t + 2) * NV + p * 3 : NULL;
        if (Xm1 && Xp1 && Xm2 && Xp2) {
            for (int k = 0; k < 3; k++) f->tgt[p][k] = (4.0f * (Xm1[k] + Xp1[k]) - (Xm2[k] + Xp2[k])) / 6.0f;
            f->tw[p] = 6.0f * lam;
        } else if (Xm1 && Xp1) {
            for (int k = 0; k < 3; k++) f->tgt[p][k] = 0.5f * (Xm1[k] + Xp1[k]);
            f->tw[p] = 4.0f * lam;
        } else if (Xp1 && Xp2) {
            for (int k = 0; k < 3; k++) f->tgt[p][k] = 2.0f * Xp1[k] - Xp2[k];
            f->tw[p] = lam;
        } else if (Xm1 && Xm2) {
            for (int k = 0; k < 3; k++) f->tgt[p][k] = 2.0f * Xm1[k] - Xm2[k];
            f->tw[p] = lam;
        }
    }
}

// The 3D guess's directions for frame t in the solve's world
static void frame_prior(MmTake* T, int t) {
    MmFrame* f = &T->fr[t];
    memset(f->pdir, 0, sizeof f->pdir);
    const float* pr = T->prior ? T->prior + (size_t)t * NP * 4 : NULL;
    if (!pr) return;
    for (int i = 0; i < NPAIRS; i++) {
        int a = k_prior_pairs[i][0], b = k_prior_pairs[i][1];
        float c = fminf(pr[a * 4 + 3], pr[b * 4 + 3]);
        // the confidence is 0.3 + 0.7 x the network's visibility (BlazePose) or score (RTMW3D): below half visible the
        // guess is a point the network made up (a knee under the frame's edge, an ankle at the top of the picture:
        // measured on a webcam take, 20/11), and it steered the legs anywhere
        if (c < 0.65f) continue;
        float d[3], w[3];
        v3sub(pr + b * 4, pr + a * 4, d);
        if (!v3norm(d)) continue;
        m3tv(f->cam.Rcw, d, w); // camera -> world
        f->pdir[i][0] = w[0], f->pdir[i][1] = w[1], f->pdir[i][2] = w[2], f->pdir[i][3] = c;
    }
}

static void sweeps(MmTake* T, MmSolver* s, int n, float smooth, bool limits) {
    int F = T->F;
    for (int sw = 0; sw < n; sw++) {
        bool back = sw & 1;
        for (int i = 0; i < F; i++) {
            int t = back ? F - 1 - i : i;
            temporal_target(T, t, smooth);
            MmFrame* f = &T->fr[t];
            f->anchor = T->anchor ? T->anchor + (size_t)t * NP * 4 : NULL;
            solve_frame(s, f, T->X + (size_t)t * NV, f->valid ? 3 : 2, limits);
        }
    }
}

// The camera of frame t from the tracking (R camera -> track world, C), or identity for a still camera
static void track_cam(const MocapMonoInput* in, int t, float R[9], float C[3]) {
    static const float I[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
    memcpy(R, I, sizeof I), C[0] = C[1] = C[2] = 0;
    if (!in->cam_track) return;
    // the nearest frame with a camera
    for (int d = 0; d < in->frames; d++)
        for (int sgn = -1; sgn <= 1; sgn += 2) {
            int u = t + sgn * d;
            if (u < 0 || u >= in->frames) continue;
            const float* c = in->cam_track + (size_t)u * 12;
            if (fabsf(c[0]) + fabsf(c[4]) + fabsf(c[8]) < 1e-6f) continue;
            memcpy(R, c, sizeof(float) * 9), memcpy(C, c + 9, sizeof(float) * 3);
            return;
        }
}

static int cmp_float(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

// Contacts from the world solve: a foot low and still. Fills T->anchor and contact (F * 2); returns the spans.
static int find_contacts(MmTake* T, uint8_t* contact) {
    int F = T->F, spans = 0;
    const double* tt = T->in->t;
    float k = T->S.k;
    memset(contact, 0, (size_t)F * 2);
    if (T->anchor) memset(T->anchor, 0, sizeof(float) * (size_t)F * NP * 4);
    for (int sd = 0; sd < 2; sd++) {
        int ankle = k_foot_pts[sd][0];
        float* speed = malloc(sizeof(float) * (size_t)F);
        float* gnd = malloc(sizeof(float) * (size_t)F * 4 * 3); // per frame, per foot point: x y on the floor, seen
        if (!speed || !gnd) {
            free(speed), free(gnd);
            return spans;
        }
        // A still foot, depth free. A still camera: the foot's points still in the image (in leg lengths per second).
        // A moving camera: the ray of each foot point's pixel cut by the floor at that point's standing height (the
        // tracked camera of each frame) stays put. The slowest of the foot's points seen, over ~0.1 s.
        bool image = T->in->cam_track == NULL;
        for (int t = 0; t < F; t++)
            for (int q = 0; q < 4; q++) {
                int p = k_foot_pts[sd][q];
                const float* o = T->obs + ((size_t)t * NP + p) * 3;
                float* g = gnd + ((size_t)t * 4 + q) * 3;
                g[2] = -1; // none
                if (o[2] <= 0) continue;
                const MmCam* cm = &T->fr[t].cam;
                float rc[3] = { (o[0] - T->in->lens.cx) / T->in->lens.fx, (o[1] - T->in->lens.cy) / T->in->lens.fy, 1.0f }, d[3];
                m3tv(cm->Rcw, rc, d);
                float h = T->S.rest_z[p];
                if (d[2] > -1e-4f) continue; // the ray does not go down to the floor
                float lam = (h - cm->C[2]) / d[2];
                if (lam <= 0 || lam > 200.0f) continue;
                g[0] = cm->C[0] + lam * d[0], g[1] = cm->C[1] + lam * d[1], g[2] = 1;
            }
        for (int t = 0; t < F; t++) {
            int a = t, b = t; // a span of about 0.1 s around t (the 2D noise over one frame of a 60 fps video is a speed)
            while (a > 0 && tt[t] - tt[a] < 0.05) a--;
            while (b + 1 < F && tt[b] - tt[t] < 0.05) b++;
            double dt = tt[b] - tt[a];
            speed[t] = 1e9f;
            if (dt <= 1e-6) continue;
            if (image) {
                const float* oa = T->obs + (size_t)a * NP * 3;
                const float* ob = T->obs + (size_t)b * NP * 3;
                const float* ot = T->obs + (size_t)t * NP * 3;
                int hip = sd == 0 ? MBJ_L_UPPER_LEG : MBJ_R_UPPER_LEG;
                if (ot[hip * 3 + 2] <= 0 || ot[ankle * 3 + 2] <= 0) continue;
                float leg = hypotf(ot[hip * 3] - ot[ankle * 3], ot[hip * 3 + 1] - ot[ankle * 3 + 1]);
                for (int q = 0; q < 4 && leg > 4.0f; q++) {
                    int p = k_foot_pts[sd][q];
                    if (oa[p * 3 + 2] <= 0 || ob[p * 3 + 2] <= 0) continue;
                    float v = hypotf(ob[p * 3] - oa[p * 3], ob[p * 3 + 1] - oa[p * 3 + 1]) / (float)dt / leg;
                    if (v < speed[t]) speed[t] = v;
                }
                continue;
            }
            for (int q = 0; q < 4; q++) {
                const float* ga = gnd + ((size_t)a * 4 + q) * 3;
                const float* gb = gnd + ((size_t)b * 4 + q) * 3;
                if (ga[2] < 0 || gb[2] < 0) continue;
                float v = hypotf(gb[0] - ga[0], gb[1] - ga[1]) / (float)dt;
                if (v < speed[t]) speed[t] = v;
            }
        }
        bool in = false;
        int start = 0;
        for (int t = 0; t <= F; t++) {
            bool low = false, still = false;
            if (t < F) {
                const float* X = T->X + (size_t)t * NV;
                float h = X[ankle * 3 + 2] - T->S.rest_z[ankle];
                // the floor says still; the 3D only that this foot is the lower one or near the floor
                int other = k_foot_pts[1 - sd][0];
                float ho = X[other * 3 + 2] - T->S.rest_z[other];
                low = h < (in ? 0.10f : 0.07f) * k || h < ho + 0.03f * k;
                still = speed[t] < (in ? 0.40f : 0.25f);
            }
            bool on = t < F && low && still;
            if (on && !in) in = true, start = t;
            else if (!on && in) {
                in = false;
                int end = t; // [start, end)
                if (end - start >= 3) {
                    spans++;
                    float mean[4][3] = { { 0 } }, gm[4][2] = { { 0 } };
                    int gn[4] = { 0 };
                    for (int u = start; u < end; u++)
                        for (int q = 0; q < 4; q++) {
                            for (int c = 0; c < 3; c++) mean[q][c] += T->X[(size_t)u * NV + k_foot_pts[sd][q] * 3 + c] / (float)(end - start);
                            const float* g = gnd + ((size_t)u * 4 + q) * 3;
                            if (g[2] > 0) gm[q][0] += g[0], gm[q][1] += g[1], gn[q]++;
                        }
                    for (int q = 0; q < 4 && !image; q++) // a moving camera: where the floor rays put the foot
                        if (gn[q] >= 2) {
                            float gx = gm[q][0] / gn[q], gy = gm[q][1] / gn[q];
                            if (hypotf(gx - mean[q][0], gy - mean[q][1]) < 0.3f) mean[q][0] = gx, mean[q][1] = gy;
                        }
                    for (int u = start; u < end; u++) {
                        contact[u * 2 + sd] = 1;
                        if (!T->anchor) continue;
                        // ramp the hold in and out over 2 frames (no step at the edges)
                        int edge = u - start < end - 1 - u ? u - start : end - 1 - u;
                        float w = (1.0f / (0.008f * 0.008f)) * (edge >= 2 ? 1.0f : (float)(edge + 1) / 3.0f);
                        for (int q = 0; q < 4; q++) {
                            float* A = T->anchor + ((size_t)u * NP + k_foot_pts[sd][q]) * 4;
                            A[0] = mean[q][0], A[1] = mean[q][1];
                            A[2] = fmaxf(mean[q][2], T->S.rest_z[k_foot_pts[sd][q]]);
                            A[3] = w;
                        }
                    }
                }
            }
        }
        free(speed), free(gnd);
    }
    return spans;
}

// The floor (in the coordinates of P: foot points over the take with their standing heights) given the up guess.
// Writes n (unit, toward up) and d (floor: n . x = d). Robust: three trims.
static bool fit_floor(const float* pts, const float* rest, const float* wts, int n, const float up[3], float nrm[3], float* d) {
    memcpy(nrm, up, 12);
    // start: the low percentile of the heights
    float* h = malloc(sizeof(float) * (size_t)(n ? n : 1));
    if (!h) return false;
    for (int i = 0; i < n; i++) h[i] = v3dot(pts + i * 3, nrm) - rest[i];
    qsort(h, (size_t)n, sizeof(float), cmp_float);
    *d = n ? h[n / 5] : 0;
    free(h);
    for (int it = 0; it < 4; it++) {
        // the points near the floor: a weighted plane fit of (p - rest n)
        double sw = 0, c[3] = { 0, 0, 0 }, M[3][3] = { { 0 } };
        float tol = it == 0 ? 0.06f : 0.03f;
        for (int i = 0; i < n; i++) {
            float q[3] = { pts[i * 3] - rest[i] * nrm[0], pts[i * 3 + 1] - rest[i] * nrm[1], pts[i * 3 + 2] - rest[i] * nrm[2] };
            float r = v3dot(q, nrm) - *d;
            if (fabsf(r) > tol) continue;
            double w = wts ? wts[i] : 1.0;
            sw += w;
            for (int k = 0; k < 3; k++) c[k] += w * q[k];
        }
        if (sw < 10) break;
        for (int k = 0; k < 3; k++) c[k] /= sw;
        for (int i = 0; i < n; i++) {
            float q[3] = { pts[i * 3] - rest[i] * nrm[0], pts[i * 3 + 1] - rest[i] * nrm[1], pts[i * 3 + 2] - rest[i] * nrm[2] };
            float r = v3dot(q, nrm) - *d;
            if (fabsf(r) > tol) continue;
            double w = wts ? wts[i] : 1.0;
            for (int a = 0; a < 3; a++)
                for (int b = 0; b < 3; b++) M[a][b] += w * (q[a] - c[a]) * (q[b] - c[b]);
        }
        // the smallest eigenvector: inverse power iteration on M + small (by solving with the up as start)
        double v[3] = { nrm[0], nrm[1], nrm[2] };
        double tr = M[0][0] + M[1][1] + M[2][2];
        for (int k = 0; k < 3; k++) M[k][k] += 1e-9 + 1e-6 * tr;
        for (int pit = 0; pit < 30; pit++) {
            // solve M x = v (Cramer)
            double det = M[0][0] * (M[1][1] * M[2][2] - M[1][2] * M[2][1]) - M[0][1] * (M[1][0] * M[2][2] - M[1][2] * M[2][0]) +
                         M[0][2] * (M[1][0] * M[2][1] - M[1][1] * M[2][0]);
            if (fabs(det) < 1e-30) break;
            double x[3];
            for (int col = 0; col < 3; col++) {
                double Q[3][3];
                memcpy(Q, M, sizeof Q);
                for (int r = 0; r < 3; r++) Q[r][col] = v[r];
                x[col] = (Q[0][0] * (Q[1][1] * Q[2][2] - Q[1][2] * Q[2][1]) - Q[0][1] * (Q[1][0] * Q[2][2] - Q[1][2] * Q[2][0]) +
                          Q[0][2] * (Q[1][0] * Q[2][1] - Q[1][1] * Q[2][0])) / det;
            }
            double l = sqrt(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
            if (l < 1e-300) break;
            for (int k = 0; k < 3; k++) v[k] = x[k] / l;
        }
        float nv[3] = { (float)v[0], (float)v[1], (float)v[2] };
        if (v3dot(nv, up) < 0) nv[0] = -nv[0], nv[1] = -nv[1], nv[2] = -nv[2];
        // a feet spread too thin (one place, a line) gives no tilt: keep the up then
        if (v3dot(nv, up) > cosf(0.35f)) memcpy(nrm, nv, 12);
        float cc[3] = { (float)c[0], (float)c[1], (float)c[2] };
        *d = v3dot(cc, nrm);
    }
    return true;
}

// The limbs' lengths seen in the video: the longest each looks at its depth (the 90th percentile), both sides averaged,
// within 25% of the template's
static void measure_limbs(MmTake* T, MmLimbs* out) {
    static const int lim[4][2][2] = {
        { { MBJ_L_UPPER_LEG, MBJ_L_LOWER_LEG }, { MBJ_R_UPPER_LEG, MBJ_R_LOWER_LEG } },
        { { MBJ_L_LOWER_LEG, MBJ_L_FOOT }, { MBJ_R_LOWER_LEG, MBJ_R_FOOT } },
        { { MBJ_L_UPPER_ARM, MBJ_L_LOWER_ARM }, { MBJ_R_UPPER_ARM, MBJ_R_LOWER_ARM } },
        { { MBJ_L_LOWER_ARM, MBJ_L_HAND }, { MBJ_R_LOWER_ARM, MBJ_R_HAND } },
    };
    float tplv[4] = { 0.41f * T->S.k, 0.42f * T->S.k, 0.29f * T->S.k, 0.25f * T->S.k };
    float res[4];
    int F = T->F;
    float* v = malloc(sizeof(float) * (size_t)F * 2);
    const MocapMonoLens* L = &T->in->lens;
    for (int l = 0; l < 4; l++) {
        int n = 0;
        for (int t = 0; v && t < F; t++) {
            if (!T->valid[t]) continue;
            const float* o = T->obs + (size_t)t * NP * 3;
            for (int s = 0; s < 2; s++) {
                int a = lim[l][s][0], b = lim[l][s][1];
                if (o[a * 3 + 2] < 0.5f || o[b * 3 + 2] < 0.5f) continue;
                // depth of the two points in this frame's camera
                const MmCam* cm = &T->fr[t].cam;
                float da[3], db[3], ca[3], cb[3];
                v3sub(T->X + (size_t)t * NV + a * 3, cm->C, da), m3v(cm->Rcw, da, ca);
                v3sub(T->X + (size_t)t * NV + b * 3, cm->C, db), m3v(cm->Rcw, db, cb);
                // the two rays at their own depths: the 3D distance of the back-projected 2D points
                float pa[3] = { (o[a * 3] - L->cx) / L->fx * ca[2], (o[a * 3 + 1] - L->cy) / L->fy * ca[2], ca[2] };
                float pb[3] = { (o[b * 3] - L->cx) / L->fx * cb[2], (o[b * 3 + 1] - L->cy) / L->fy * cb[2], cb[2] };
                float d[3];
                v3sub(pa, pb, d);
                v[n++] = v3len(d);
            }
        }
        float val = tplv[l];
        if (n >= 20) {
            qsort(v, (size_t)n, sizeof(float), cmp_float);
            val = v[(int)(n * 0.9f)];
        }
        float lo = tplv[l] * 0.75f, hi = tplv[l] * 1.25f;
        res[l] = val < lo ? lo : (val > hi ? hi : val);
    }
    free(v);
    out->thigh = res[0], out->shin = res[1], out->upper_arm = res[2], out->forearm = res[3];
}

// --- The actor's skeleton (MC5's solver, mocap_skel.h) ---------------------------------------------------------------------

// The profile for mocap_skel: the template's rest directions with the actor's bone lengths (the settings' profile where
// known, else the lifting's own lengths), the height from the settings.
static void skel_actor_profile(const MocapMonoSettings* s, const float* len, MocapActorProfile* p) {
    mocap_skel_profile_default(p, s->height);
    for (int j = 0; j < MBJ_COUNT; j++) {
        if (j == MBJ_HIPS) continue;
        float L = s->profile[j] > 0.005f ? s->profile[j] : (len ? len[j] : 0.0f);
        float cur = mocap_skel_bone_length(p, j);
        if (L <= 0.005f || cur <= 1e-6f) continue;
        for (int k = 0; k < 3; k++) p->offset[j][k] *= L / cur;
        p->measured[j] = true;
    }
}

static void skel_settings(MocapSkelSettings* ks, float rate) {
    mocap_skel_settings_default(ks, rate > 1.0f ? rate : 30.0f);
    ks->smooth = false; // the lifting already smooths over time (and holds the contacts)
    ks->use_floor = true, ks->floor_z = 0.0f;
}

bool mocap_mono_solve(const MocapMonoInput* in, const MocapMonoSettings* set_in, MocapMonoResult* out, char* err, size_t cap) {
    char tmp[64];
    if (!err) err = tmp, cap = sizeof tmp;
    memset(out, 0, sizeof *out);
    MocapMonoSettings set;
    if (set_in) set = *set_in;
    else mocap_mono_defaults(&set);
    if (set.height <= 0.5f) set.height = 1.75f;
    if (set.sweeps <= 0) set.sweeps = 6;
    int F = in->frames;
    if (F < 3 || !in->obs || !in->t || in->lens.fx <= 0) {
        snprintf(err, cap, "mocap mono: entrada vazia");
        return false;
    }
    double t0 = tl_time_seconds();
    MmTake T;
    memset(&T, 0, sizeof T);
    T.F = F, T.in = in, T.set = &set;
    skel_template(&T.S, set.height, NULL);
    bool has_profile = false;
    for (int j = 0; j < MBJ_COUNT; j++) has_profile |= set.profile[j] > 0.005f;
    if (has_profile) skel_profile(&T.S, set.profile);
    T.fr = calloc((size_t)F, sizeof(MmFrame));
    T.X = calloc((size_t)F * NV, sizeof(float));
    T.valid = calloc((size_t)F, sizeof(bool));
    T.anchor = calloc((size_t)F * NP * 4, sizeof(float));
    T.obs = malloc(sizeof(float) * (size_t)F * NP * 3);
    T.prior = in->prior ? malloc(sizeof(float) * (size_t)F * NP * 4) : NULL;
    if (T.obs) memcpy(T.obs, in->obs, sizeof(float) * (size_t)F * NP * 3);
    if (T.prior) memcpy(T.prior, in->prior, sizeof(float) * (size_t)F * NP * 4);
    // TLENDER_MONO_PRIOR_MEDIAN=1 (study): the 3D guess steadied in time, each point's camera coordinates through a
    // median over three source frames (where all three see it), against the one-frame depth flips of the guess (on a
    // real webcam take, 20/11: 0-2% of the frames with BlazePose, 3-19% with RTMW3D). Measured and left off: the bench
    // moved 56.5 -> 56.1 mm (PA, cam1), 78.7 -> 77.8 (cam2), and the webcam take's shake 3.25 -> 3.49 mm/frame^2: noise.
    if (T.prior && F >= 3 && getenv("TLENDER_MONO_PRIOR_MEDIAN") && atoi(getenv("TLENDER_MONO_PRIOR_MEDIAN")) != 0) {
        for (int t = 1; t + 1 < F; t++)
            for (int p = 0; p < NP; p++) {
                const float *a = in->prior + ((size_t)(t - 1) * NP + p) * 4, *b = in->prior + ((size_t)t * NP + p) * 4,
                            *c = in->prior + ((size_t)(t + 1) * NP + p) * 4;
                if (a[3] <= 0.2f || b[3] <= 0.2f || c[3] <= 0.2f) continue;
                float* o = T.prior + ((size_t)t * NP + p) * 4;
                for (int k = 0; k < 3; k++) {
                    float lo = fminf(a[k], fminf(b[k], c[k])), hi = fmaxf(a[k], fmaxf(b[k], c[k]));
                    o[k] = a[k] + b[k] + c[k] - lo - hi;
                }
            }
    }
    MmSolver s = { 0 };
    s.H = malloc(sizeof(double) * NV * NV);
    s.Hc = malloc(sizeof(double) * NV * NV);
    s.g = malloc(sizeof(double) * NV);
    out->contact = calloc((size_t)F * 2, 1);
    bool ok = T.fr && T.X && T.valid && T.anchor && T.obs && (!in->prior || T.prior) && s.H && s.Hc && s.g && out->contact;
    if (!ok) {
        snprintf(err, cap, "mocap mono: memória");
        goto done;
    }
    s.S = &T.S, s.lens = in->lens;
    s.px_w = 1.0f / (set.px_sigma * set.px_sigma);
    s.prior_w = in->prior ? set.prior_weight / (0.06f * 0.06f) : 0;

    // 1. each frame in its camera's coordinates
    int nvalid = 0;
    for (int t = 0; t < F; t++) {
        MmFrame* f = &T.fr[t];
        f->obs = T.obs + (size_t)t * NP * 3;
        static const float I[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        memcpy(f->cam.Rcw, I, sizeof I);
        f->valid = init_frame(&T.S, &in->lens, f->obs, T.prior ? T.prior + (size_t)t * NP * 4 : NULL, T.X + (size_t)t * NV);
        T.valid[t] = f->valid;
        nvalid += f->valid;
        frame_prior(&T, t);
    }
    if (nvalid < 3) {
        snprintf(err, cap, "mocap mono: o corpo não aparece no vídeo");
        ok = false;
        goto done;
    }
    // frames without a body: the nearest valid one's points
    for (int t = 0; t < F; t++) {
        if (T.valid[t]) continue;
        int best = -1;
        for (int d = 1; d < F && best < 0; d++) {
            if (t - d >= 0 && T.valid[t - d]) best = t - d;
            else if (t + d < F && T.valid[t + d]) best = t + d;
        }
        if (best >= 0) memcpy(T.X + (size_t)t * NV, T.X + (size_t)best * NV, sizeof(float) * NV);
    }
    // the camera-space solve: a moving camera turns the body between frames, so less smoothing there
    float sm_cam = set.smooth * (in->cam_track ? 0.25f : 1.0f);
    memset(T.anchor, 0, sizeof(float) * (size_t)F * NP * 4);
    float* keep_anchor = T.anchor;
    T.anchor = NULL;
    sweeps(&T, &s, 3, sm_cam, true);
    if (set.measure_limbs && !has_profile) {
        MmLimbs lim;
        measure_limbs(&T, &lim);
        skel_template(&T.S, set.height, &lim);
        sweeps(&T, &s, 2, sm_cam, true);
    }

    // 2. the world: the track's rotation and center (scaled), up from the body, the floor under the standing feet
    {
        float(*Rt)[9] = malloc(sizeof(float[9]) * (size_t)F);
        float(*Ct)[3] = malloc(sizeof(float[3]) * (size_t)F);
        if (!Rt || !Ct) {
            free(Rt), free(Ct);
            ok = false;
            goto done;
        }
        float up[3] = { 0, 0, 0 };
        for (int t = 0; t < F; t++) {
            track_cam(in, t, Rt[t], Ct[t]);
            if (!T.valid[t]) continue;
            float u[3], w[3];
            v3sub(T.X + (size_t)t * NV + MBJ_NECK * 3, T.X + (size_t)t * NV + MBJ_HIPS * 3, u);
            if (!v3norm(u)) continue;
            m3v(Rt[t], u, w);
            for (int k = 0; k < 3; k++) up[k] += w[k];
        }
        if (!v3norm(up)) up[1] = -1;
        // the scale of a moving camera
        float scale = 1.0f;
        if (in->cam_track && in->track_floor) {
            // the scene's floor is z = 0: in each frame the lowest foot point stands on it (its standing height), so
            // s = (rest - (R X)_z) / C_z; the median over the frames
            up[0] = up[1] = 0, up[2] = 1;
            float* sv = malloc(sizeof(float) * (size_t)F);
            int ns = 0;
            for (int t = 0; sv && t < F; t++) {
                if (!T.valid[t] || Ct[t][2] < 1e-6f) continue;
                float lo = 1e30f, rest = 0;
                for (int sd = 0; sd < 2; sd++)
                    for (int q = 1; q < 4; q++) {
                        int p = k_foot_pts[sd][q];
                        float w[3];
                        m3v(Rt[t], T.X + (size_t)t * NV + p * 3, w);
                        if (w[2] - T.S.rest_z[p] < lo) lo = w[2] - T.S.rest_z[p], rest = T.S.rest_z[p];
                    }
                (void)rest;
                float v = -lo / Ct[t][2];
                if (v > 0) sv[ns++] = v;
            }
            if (ns >= 5) {
                qsort(sv, (size_t)ns, sizeof(float), cmp_float);
                scale = sv[ns / 2];
            }
            free(sv);
        } else if (in->cam_track) {
            float* dc = malloc(sizeof(float) * (size_t)F);
            int nd = 0;
            for (int t = 1; dc && t < F; t++) {
                float d[3];
                v3sub(Ct[t], Ct[t - 1], d);
                dc[nd++] = v3len(d);
            }
            float med = 0;
            if (nd) {
                qsort(dc, (size_t)nd, sizeof(float), cmp_float);
                med = dc[nd / 2];
            }
            free(dc);
            if (med > 1e-9f) {
                // the scale that makes the hips move most smoothly in the world: the hips' acceleration over ~0.25 s is
                // A + s B (A the body's turned into the track's axes, B the camera's own): least squares in s. The
                // camera's motion must not show in the body; the depth's noise is not tied to it, so it does not bias s.
                int k = 1;
                while (k < F / 4 && in->t[k] - in->t[0] < 0.25) k++;
                double ab = 0, bb = 0;
                for (int t = k; t + k < F; t++) {
                    if (!T.valid[t] || !T.valid[t - k] || !T.valid[t + k]) continue;
                    float pa[3], pb[3], pc[3];
                    m3v(Rt[t - k], T.X + (size_t)(t - k) * NV + MBJ_HIPS * 3, pa);
                    m3v(Rt[t], T.X + (size_t)t * NV + MBJ_HIPS * 3, pb);
                    m3v(Rt[t + k], T.X + (size_t)(t + k) * NV + MBJ_HIPS * 3, pc);
                    for (int e = 0; e < 3; e++) {
                        double A = pa[e] - 2.0 * pb[e] + pc[e], Bv = Ct[t - k][e] - 2.0 * Ct[t][e] + Ct[t + k][e];
                        ab += A * Bv, bb += Bv * Bv;
                    }
                }
                if (bb > 1e-20 && -ab / bb > 0) scale = (float)(-ab / bb);
                else scale = 0.03f / med; // a camera that does not turn: about 1 m/s at 30 fps
            }
        }
        // the floor: the feet's points in the (scaled) track world, weighted toward the still lower ones
        int np = 0;
        float* fp = malloc(sizeof(float) * (size_t)F * 8 * 3);
        float* fr = malloc(sizeof(float) * (size_t)F * 8);
        float* fw = malloc(sizeof(float) * (size_t)F * 8);
        for (int t = 1; fp && fr && fw && t + 1 < F; t++) {
            if (!T.valid[t]) continue;
            for (int sd = 0; sd < 2; sd++)
                for (int q = 0; q < 4; q++) {
                    int p = k_foot_pts[sd][q];
                    float a[3], b[3];
                    m3v(Rt[t], T.X + (size_t)t * NV + p * 3, a);
                    m3v(Rt[t + 1], T.X + (size_t)(t + 1) * NV + p * 3, b);
                    for (int k = 0; k < 3; k++) a[k] += scale * Ct[t][k], b[k] += scale * Ct[t + 1][k];
                    float d[3];
                    v3sub(b, a, d);
                    double dt = in->t[t + 1] - in->t[t];
                    float v = dt > 1e-6 ? v3len(d) / (float)dt : 0;
                    if (v > 0.5f) continue;
                    memcpy(fp + np * 3, a, 12);
                    fr[np] = T.S.rest_z[p];
                    fw[np] = 1.0f / (0.1f + v);
                    np++;
                }
        }
        float nrm[3], d = 0;
        if (in->cam_track && in->track_floor) memcpy(nrm, up, 12), d = 0;
        else if (np < 10 || !fit_floor(fp, fr, fw, np, up, nrm, &d)) memcpy(nrm, up, 12), d = 0;
        free(fp), free(fr), free(fw);
        // the world: Z = the floor's normal, Y = the first camera's forward on the floor, origin under that camera
        float Z[3] = { nrm[0], nrm[1], nrm[2] }, f0[3], Y[3], Xa[3];
        m3v(Rt[0], (float[3]){ 0, 0, 1 }, f0);
        float fz = v3dot(f0, Z);
        for (int k = 0; k < 3; k++) Y[k] = f0[k] - fz * Z[k];
        if (!v3norm(Y)) Y[0] = 1, Y[1] = Y[2] = 0;
        v3cross(Y, Z, Xa);
        v3norm(Xa);
        float M[9] = { Xa[0], Xa[1], Xa[2], Y[0], Y[1], Y[2], Z[0], Z[1], Z[2] }; // track -> world (rows)
        float c0[3] = { scale * Ct[0][0], scale * Ct[0][1], scale * Ct[0][2] }, mc0[3];
        m3v(M, c0, mc0);
        float Tw[3] = { -mc0[0], -mc0[1], -d }; // x, y: under the first camera; z: the floor (n . x = d) at 0
        out->scale = scale;
        out->cam_height = v3dot(c0, Z) - d;
        out->floor_tilt_deg = (float)(asin(fmaxf(-1.0f, fminf(1.0f, -fz))) * 180.0 / 3.14159265358979);
        // every frame to the world and its camera
        for (int t = 0; t < F; t++) {
            float* X = T.X + (size_t)t * NV;
            float RM[9];
            m3mul(M, Rt[t], RM); // camera -> world
            float ct[3] = { scale * Ct[t][0], scale * Ct[t][1], scale * Ct[t][2] }, C[3];
            m3v(M, ct, C);
            for (int k = 0; k < 3; k++) C[k] += Tw[k];
            for (int p = 0; p < NP; p++) {
                float w[3];
                m3v(RM, X + p * 3, w);
                for (int k = 0; k < 3; k++) X[p * 3 + k] = w[k] + C[k];
            }
            MmCam* cm = &T.fr[t].cam;
            for (int i = 0; i < 3; i++)
                for (int j = 0; j < 3; j++) cm->Rcw[i * 3 + j] = RM[j * 3 + i];
            memcpy(cm->C, C, 12);
            frame_prior(&T, t);
            T.fr[t].floor = true;
        }
        free(Rt), free(Ct);
    }

    // 3. the world solve, the contacts, solved again holding them
    sweeps(&T, &s, set.sweeps, set.smooth, true);
    T.anchor = keep_anchor;
    if (set.contacts) {
        for (int round = 0; round < 2; round++) {
            out->contacts_found = find_contacts(&T, out->contact);
            sweeps(&T, &s, set.sweeps / 2 + 1, set.smooth, true);
        }
        // the flags of the final pose
        float* a = T.anchor;
        T.anchor = NULL;
        out->contacts_found = find_contacts(&T, out->contact);
        T.anchor = a;
    }

    // 4. out
    out->frames = F;
    out->t = malloc(sizeof(double) * (size_t)F);
    out->joints = malloc(sizeof(float) * (size_t)F * MBJ_COUNT * 3);
    out->conf = malloc(sizeof(float) * (size_t)F * MBJ_COUNT);
    out->points = malloc(sizeof(float) * (size_t)F * NV);
    out->cam = malloc(sizeof(float) * (size_t)F * 12);
    if (!out->t || !out->joints || !out->conf || !out->points || !out->cam) {
        ok = false;
        goto done;
    }
    memcpy(out->t, in->t, sizeof(double) * (size_t)F);
    memcpy(out->points, T.X, sizeof(float) * (size_t)F * NV);
    double rsum = 0;
    int rn = 0;
    for (int t = 0; t < F; t++) {
        const float* X = T.X + (size_t)t * NV;
        memcpy(out->joints + (size_t)t * MBJ_COUNT * 3, X, sizeof(float) * MBJ_COUNT * 3);
        const MmCam* cm = &T.fr[t].cam;
        float* oc = out->cam + (size_t)t * 12;
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) oc[i * 3 + j] = cm->Rcw[j * 3 + i];
        memcpy(oc + 9, cm->C, 12);
        // confidence: the 2D's (smoothed by the neighbors), the 2D error, the parent's for the points not seen
        float pc[NP];
        const float* o = T.obs + (size_t)t * NP * 3;
        for (int p = 0; p < NP; p++) {
            float c = o[p * 3 + 2];
            if (c > 0) {
                float d[3], xc[3];
                v3sub(X + p * 3, cm->C, d);
                m3v(cm->Rcw, d, xc);
                if (xc[2] > 0.05f) {
                    float u = in->lens.fx * xc[0] / xc[2] + in->lens.cx, v = in->lens.fy * xc[1] / xc[2] + in->lens.cy;
                    float e = sqrtf((u - o[p * 3]) * (u - o[p * 3]) + (v - o[p * 3 + 1]) * (v - o[p * 3 + 1]));
                    if (c > 0.5f) rsum += e, rn++;
                    c *= expf(-e * e / (2.0f * 15.0f * 15.0f));
                }
            }
            pc[p] = c;
        }
        for (int p = 0; p < NP; p++)
            if (pc[p] <= 0) {
                float c = 0;
                if (k_parent[p] >= 0) c = pc[k_parent[p]];
                for (int ch = 0; ch < NP; ch++)
                    if (k_parent[ch] == p) c = fmaxf(c, pc[ch]);
                pc[p] = 0.7f * c;
            }
        for (int j = 0; j < MBJ_COUNT; j++) out->conf[(size_t)t * MBJ_COUNT + j] = T.valid[t] ? fminf(1.0f, pc[j]) : 0.0f;
    }
    out->reproj_px = rn ? (float)(rsum / rn) : 0;
    for (int p = 0; p < NP; p++) {
        if (k_parent[p] < 0) continue;
        float d[3];
        v3sub(T.S.tpl[p], T.S.tpl[k_parent[p]], d);
        out->len[p] = v3len(d);
    }
    if (getenv("TLENDER_MV_STAGES")) { // the lifting's joints before the skeleton fit (a look from outside)
        char path[1200];
        snprintf(path, sizeof path, "%s/stage_0_lifting.csv", getenv("TLENDER_MV_STAGES"));
        FILE* f = fopen(path, "wb");
        for (int t = 0; f && t < F; t++) {
            fprintf(f, "%.4f", in->t[t]);
            for (int j = 0; j < MBJ_COUNT; j++) {
                const float* p = out->joints + ((size_t)t * MBJ_COUNT + j) * 3;
                fprintf(f, ",%.4f,%.4f,%.4f,%.3f", p[0], p[1], p[2], out->conf[(size_t)t * MBJ_COUNT + j]);
            }
            fputc(10, f);
        }
        if (f) fclose(f);
    }
    if (set.rigid_skeleton) { // the actor's skeleton (MC5): fixed bones, limits, the floor; the rotations out
        MocapActorProfile prof;
        skel_actor_profile(&set, out->len, &prof);
        MocapSkelSettings ks;
        double span = in->t[F - 1] - in->t[0];
        skel_settings(&ks, span > 0 ? (float)((F - 1) / span) : 30.0f);
        MocapSkelResult sk;
        out->rot = malloc(sizeof(float) * (size_t)F * MBJ_COUNT * 4);
        if (out->rot && mocap_skel_fit(&prof, out->joints, out->conf, F, &ks, &sk)) {
            out->profile = prof;
            for (int t = 0; t < F; t++) {
                memcpy(out->joints + (size_t)t * MBJ_COUNT * 3, sk.f[t].joints, sizeof(float) * MBJ_COUNT * 3);
                memcpy(out->rot + (size_t)t * MBJ_COUNT * 4, sk.f[t].rot, sizeof(float) * MBJ_COUNT * 4);
            }
            out->skel_error = sk.mean_error;
            mocap_skel_result_free(&sk);
        } else {
            free(out->rot), out->rot = NULL;
        }
    }
    out->seconds = tl_time_seconds() - t0;
done:
    free(T.fr), free(T.X), free(T.valid), free(T.anchor), free(T.obs), free(T.prior);
    free(s.H), free(s.Hc), free(s.g);
    if (!ok) mocap_mono_result_free(out);
    return ok;
}

// --- Live -----------------------------------------------------------------------------------------------------------------

// The 1 euro filter (Casiez et al.): a low pass whose cutoff rises with the speed
typedef struct Euro {
    float x, dx;
    bool init;
} Euro;
static float euro_alpha(float cutoff, float dt) {
    float tau = 1.0f / (2.0f * 3.14159265f * cutoff);
    return 1.0f / (1.0f + tau / dt);
}
static float euro(Euro* e, float x, float dt, float mincut, float beta) {
    if (!e->init) {
        e->x = x, e->dx = 0, e->init = true;
        return x;
    }
    float dx = (x - e->x) / dt;
    float ad = euro_alpha(1.0f, dt);
    e->dx = e->dx + ad * (dx - e->dx);
    float cut = mincut + beta * fabsf(e->dx);
    float a = euro_alpha(cut, dt);
    e->x = e->x + a * (x - e->x);
    return e->x;
}

struct MocapMonoLive {
    MocapMonoSettings set;
    MocapMonoLens lens;
    MmSkel S;
    MmSolver s;
    float X[NV], Xm1[NV], Xm2[NV]; // camera space, this frame and the two before
    int have;                        // frames solved so far (0, 1, 2+)
    double t_last;
    // the floor, running: up and offset in camera space from the frames so far
    float up_sum[3];
    float* low;                      // ring of the lower foot's heights (along the up)
    int low_n, low_cap;
    float nrm[3], d;
    bool floor_ok;
    int floor_frames;
    float M[9], Tw[3];               // camera -> world
    Euro eu[MBJ_COUNT * 3];
    // contacts
    float anchor[2][3];
    bool on[2];
    float last_out[MBJ_COUNT * 3];
    MocapSkelLive* sk; // MC5's skeleton, the last step (rigid_skeleton)
    float rot[MBJ_COUNT * 4];
    bool has_rot;
    // the last frames' 2D (a ring): a foot still in the image over ~0.1 s is a contact (depth free)
    float ring_obs[16][MMP_COUNT * 3];
    double ring_t[16];
    int ring_n;
    double seconds;
    int frames;
};

MocapMonoLive* mocap_mono_live_new(const MocapMonoSettings* s, const MocapMonoLens* lens) {
    MocapMonoLive* l = calloc(1, sizeof *l);
    if (!l) return NULL;
    if (s) l->set = *s;
    else mocap_mono_defaults(&l->set);
    if (l->set.height <= 0.5f) l->set.height = 1.75f;
    l->lens = *lens;
    skel_template(&l->S, l->set.height, NULL);
    bool has_profile = false;
    for (int j = 0; j < MBJ_COUNT; j++) has_profile |= l->set.profile[j] > 0.005f;
    if (has_profile) skel_profile(&l->S, l->set.profile);
    l->s.S = &l->S, l->s.lens = *lens;
    l->s.px_w = 1.0f / (l->set.px_sigma * l->set.px_sigma);
    l->s.prior_w = l->set.prior_weight / (0.06f * 0.06f);
    l->s.H = malloc(sizeof(double) * NV * NV);
    l->s.Hc = malloc(sizeof(double) * NV * NV);
    l->s.g = malloc(sizeof(double) * NV);
    l->low_cap = 300;
    l->low = malloc(sizeof(float) * (size_t)l->low_cap);
    if (!l->s.H || !l->s.Hc || !l->s.g || !l->low) {
        mocap_mono_live_free(l);
        return NULL;
    }
    // until the floor is found: the camera level at 1.5 m (y down in the camera = -Z in the world)
    float M[9] = { 1, 0, 0, 0, 0, 1, 0, -1, 0 };
    memcpy(l->M, M, sizeof M);
    l->Tw[0] = l->Tw[1] = 0, l->Tw[2] = 1.5f;
    if (l->set.rigid_skeleton) {
        float len[MBJ_COUNT] = { 0 };
        for (int j = 1; j < MBJ_COUNT; j++) {
            float dv[3];
            v3sub(l->S.tpl[j], l->S.tpl[k_parent[j]], dv);
            len[j] = v3len(dv);
        }
        MocapActorProfile prof;
        skel_actor_profile(&l->set, len, &prof);
        MocapSkelSettings ks;
        skel_settings(&ks, 30.0f);
        ks.iterations = 3; // live: the joints are already a skeleton's; only the rotations are wanted (cost)
        l->sk = mocap_skel_live_new(&prof, &ks);
    }
    return l;
}

void mocap_mono_live_free(MocapMonoLive* l) {
    if (!l) return;
    free(l->s.H), free(l->s.Hc), free(l->s.g), free(l->low);
    mocap_skel_live_free(l->sk);
    free(l);
}

bool mocap_mono_live_rot(const MocapMonoLive* l, float* rot) {
    if (!l || !l->has_rot) return false;
    memcpy(rot, l->rot, sizeof l->rot);
    return true;
}

void mocap_mono_live_stats(const MocapMonoLive* l, double* seconds, int* frames) {
    if (seconds) *seconds = l ? l->seconds : 0;
    if (frames) *frames = l ? l->frames : 0;
}

bool mocap_mono_live_camera(const MocapMonoLive* l, float cam[12]) {
    // camera -> world: R = M, C = Tw
    memcpy(cam, l->M, sizeof(float) * 9);
    memcpy(cam + 9, l->Tw, 12);
    return l->floor_ok;
}

// The live world from the running floor
static void live_world(MocapMonoLive* l) {
    float Z[3] = { l->nrm[0], l->nrm[1], l->nrm[2] }, f0[3] = { 0, 0, 1 }, Y[3], Xa[3];
    float fz = v3dot(f0, Z);
    for (int k = 0; k < 3; k++) Y[k] = f0[k] - fz * Z[k];
    if (!v3norm(Y)) Y[0] = 1, Y[1] = Y[2] = 0;
    v3cross(Y, Z, Xa);
    v3norm(Xa);
    float M[9] = { Xa[0], Xa[1], Xa[2], Y[0], Y[1], Y[2], Z[0], Z[1], Z[2] };
    memcpy(l->M, M, sizeof M);
    l->Tw[0] = l->Tw[1] = 0, l->Tw[2] = -l->d;
}

bool mocap_mono_live_push(MocapMonoLive* l, double t, const float* obs, const float* prior, float* joints, float* conf,
                          uint8_t contact[2]) {
    double t0 = tl_time_seconds();
    MmFrame f;
    memset(&f, 0, sizeof f);
    f.obs = obs;
    static const float I[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
    memcpy(f.cam.Rcw, I, sizeof I);
    int nobs = 0;
    for (int p = 0; p < NP; p++) nobs += obs[p * 3 + 2] > 0;
    f.valid = nobs >= 5;
    if (!f.valid && l->have == 0) return false;
    // the 3D guess in camera space
    if (prior)
        for (int i = 0; i < NPAIRS; i++) {
            int a = k_prior_pairs[i][0], b = k_prior_pairs[i][1];
            float c = fminf(prior[a * 4 + 3], prior[b * 4 + 3]);
            if (c <= 0.2f) continue;
            float d[3];
            v3sub(prior + b * 4, prior + a * 4, d);
            if (!v3norm(d)) continue;
            f.pdir[i][0] = d[0], f.pdir[i][1] = d[1], f.pdir[i][2] = d[2], f.pdir[i][3] = c;
        }
    float dt = l->have ? (float)(t - l->t_last) : 1.0f / 30.0f;
    if (dt <= 1e-4f) dt = 1.0f / 30.0f;
    // the start: the previous pose moved on by its speed, else a fresh guess
    float X[NV];
    if (l->have >= 2) {
        for (int i = 0; i < NV; i++) X[i] = 2.0f * l->X[i] - l->Xm1[i];
    } else if (l->have == 1) memcpy(X, l->X, sizeof X);
    if (l->have == 0 || (f.valid && l->have < 2)) {
        if (!init_frame(&l->S, &l->lens, obs, prior, X)) {
            if (l->have == 0) return false;
            memcpy(X, l->X, sizeof X);
        }
    }
    // the time term: toward the prediction (a causal smoothing; the acceleration it allows)
    if (l->have >= 2 && l->set.smooth > 0) {
        for (int p = 0; p < NP; p++) {
            float acc = 60.0f / l->set.smooth, sig = acc * dt * dt;
            for (int k = 0; k < 3; k++) f.tgt[p][k] = 2.0f * l->X[p * 3 + k] - l->Xm1[p * 3 + k];
            f.tw[p] = 1.0f / (sig * sig);
        }
    }
    solve_frame(&l->s, &f, X, f.valid ? 4 : 1, true);
    memcpy(l->Xm2, l->Xm1, sizeof X);
    memcpy(l->Xm1, l->X, sizeof X);
    memcpy(l->X, X, sizeof X);
    l->have = l->have < 2 ? l->have + 1 : 2;
    l->t_last = t;
    // the floor: up from the body, the lower foot's heights over the last seconds
    float u[3];
    v3sub(X + MBJ_NECK * 3, X + MBJ_HIPS * 3, u);
    if (f.valid && v3norm(u))
        for (int k = 0; k < 3; k++) l->up_sum[k] += u[k];
    float up[3] = { l->up_sum[0], l->up_sum[1], l->up_sum[2] };
    if (v3norm(up)) {
        float lo = 1e30f;
        for (int sd = 0; sd < 2; sd++)
            for (int q = 1; q < 4; q++) {
                int p = k_foot_pts[sd][q];
                float h = v3dot(X + p * 3, up) - l->S.rest_z[p];
                if (h < lo) lo = h;
            }
        if (f.valid) {
            l->low[l->low_n % l->low_cap] = lo;
            l->low_n++;
            l->floor_frames++;
        }
        int n = l->low_n < l->low_cap ? l->low_n : l->low_cap;
        if (n >= 10) {
            float tmpv[300];
            memcpy(tmpv, l->low, sizeof(float) * (size_t)n);
            qsort(tmpv, (size_t)n, sizeof(float), cmp_float);
            memcpy(l->nrm, up, 12);
            l->d = tmpv[n / 5];
            l->floor_ok = l->floor_frames >= 45;
            live_world(l);
        }
    }
    // to the world, contacts (a foot low and still: held where it landed), the 1 euro filter
    float W[MBJ_COUNT * 3];
    for (int j = 0; j < MBJ_COUNT; j++) {
        float w[3];
        m3v(l->M, X + j * 3, w);
        for (int k = 0; k < 3; k++) W[j * 3 + k] = w[k] + l->Tw[k];
    }
    int slot = l->ring_n % 16;
    memcpy(l->ring_obs[slot], obs, sizeof l->ring_obs[slot]);
    l->ring_t[slot] = t;
    l->ring_n++;
    int back = -1; // the ring's frame about 0.1 s ago
    for (int i = 1; i < 16 && i < l->ring_n; i++) {
        int r = (l->ring_n - 1 - i) % 16;
        back = r;
        if (t - l->ring_t[r] >= 0.1) break;
    }
    for (int sd = 0; sd < 2; sd++) {
        int a = k_foot_pts[sd][0];
        float h = W[a * 3 + 2] - l->S.rest_z[a];
        int other = k_foot_pts[1 - sd][0];
        float ho = W[other * 3 + 2] - l->S.rest_z[other];
        float v = 1e9f; // the slowest foot point in the image, leg lengths per second
        int hip = sd == 0 ? MBJ_L_UPPER_LEG : MBJ_R_UPPER_LEG;
        if (back >= 0 && obs[hip * 3 + 2] > 0 && obs[a * 3 + 2] > 0) {
            float leg = hypotf(obs[hip * 3] - obs[a * 3], obs[hip * 3 + 1] - obs[a * 3 + 1]);
            double span = t - l->ring_t[back];
            const float* ob = l->ring_obs[back];
            for (int q = 0; q < 4 && leg > 4.0f && span > 1e-4; q++) {
                int p = k_foot_pts[sd][q];
                if (obs[p * 3 + 2] <= 0 || ob[p * 3 + 2] <= 0) continue;
                float vv = hypotf(obs[p * 3] - ob[p * 3], obs[p * 3 + 1] - ob[p * 3 + 1]) / (float)span / leg;
                if (vv < v) v = vv;
            }
        }
        bool low = h < (l->on[sd] ? 0.10f : 0.07f) * l->S.k || h < ho + 0.03f * l->S.k;
        bool on = l->have >= 2 && low && v < (l->on[sd] ? 0.40f : 0.25f);
        if (on && !l->on[sd]) memcpy(l->anchor[sd], W + a * 3, 12);
        l->on[sd] = on;
        if (contact) contact[sd] = on;
        if (on) { // the foot's joints moved by the same offset as the ankle back to its anchor (horizontal)
            float ox = l->anchor[sd][0] - W[a * 3], oy = l->anchor[sd][1] - W[a * 3 + 1];
            for (int q = 0; q < 4; q++) {
                int p = k_foot_pts[sd][q];
                if (p >= MBJ_COUNT) continue;
                W[p * 3] += ox, W[p * 3 + 1] += oy;
            }
        }
    }
    for (int i = 0; i < MBJ_COUNT * 3; i++) {
        int j = i / 3;
        bool foot_held = (l->on[0] && (j == MBJ_L_FOOT || j == MBJ_L_TOES || j == MBJ_L_TOE_TIP)) ||
                         (l->on[1] && (j == MBJ_R_FOOT || j == MBJ_R_TOES || j == MBJ_R_TOE_TIP));
        float v = euro(&l->eu[i], W[i], dt, 2.0f, 0.8f);
        joints[i] = foot_held ? W[i] : v;
        if (foot_held) l->eu[i].x = W[i];
    }
    memcpy(l->last_out, W, sizeof W);
    for (int j = 0; conf && j < MBJ_COUNT; j++) {
        float c = obs[j * 3 + 2];
        if (c <= 0 && k_parent[j] >= 0) c = 0.7f * obs[k_parent[j] * 3 + 2];
        conf[j] = f.valid ? fminf(1.0f, c) : 0.0f;
    }
    // The bones' rotations by MC5's skeleton (rigid_skeleton). Live, the joints out stay the lifting's: measured on the
    // bench, putting the skeleton's joints out instead let the held foot slide (cam0 49 -> 89 cm per contact) and the
    // fit's full iterations doubled the cost per frame (9 -> 18 ms); offline the skeleton's joints are as good or better.
    if (l->sk && f.valid) {
        float jc[MBJ_COUNT];
        for (int j = 0; j < MBJ_COUNT; j++) jc[j] = conf ? fmaxf(conf[j], 0.3f) : 1.0f;
        MocapSkelFrame sf;
        if (mocap_skel_live_step(l->sk, joints, jc, &sf)) {
            memcpy(l->rot, sf.rot, sizeof sf.rot);
            l->has_rot = true;
        }
    }
    l->seconds += tl_time_seconds() - t0;
    l->frames++;
    return f.valid;
}

// --- From the networks ------------------------------------------------------------------------------------------------------

// COCO-WholeBody: 0 nose, 1/2 eyes, 3/4 ears, 5/6 shoulders, 7/8 elbows, 9/10 wrists, 11/12 hips, 13/14 knees,
// 15/16 ankles, 17/18 big/small toe left, 19 heel left, 20/21/22 the right foot's; 91.. the left hand (21), 112..
// the right; the middle finger's tip is the hand's 12th
static const struct { int p, k, k2; float w; } k_coco_map[] = {
    { MMP_NOSE, 0, -1, 1 }, { MMP_L_EYE, 1, -1, 1 }, { MMP_R_EYE, 2, -1, 1 }, { MMP_L_EAR, 3, -1, 1 }, { MMP_R_EAR, 4, -1, 1 },
    { MBJ_L_UPPER_ARM, 5, -1, 1 }, { MBJ_R_UPPER_ARM, 6, -1, 1 }, { MBJ_L_LOWER_ARM, 7, -1, 1 }, { MBJ_R_LOWER_ARM, 8, -1, 1 },
    { MBJ_L_HAND, 9, -1, 1 }, { MBJ_R_HAND, 10, -1, 1 }, { MBJ_L_UPPER_LEG, 11, -1, 1 }, { MBJ_R_UPPER_LEG, 12, -1, 1 },
    { MBJ_L_LOWER_LEG, 13, -1, 1 }, { MBJ_R_LOWER_LEG, 14, -1, 1 }, { MBJ_L_FOOT, 15, -1, 1 }, { MBJ_R_FOOT, 16, -1, 1 },
    { MBJ_L_TOE_TIP, 17, 18, 1 }, { MMP_L_HEEL, 19, -1, 1 }, { MBJ_R_TOE_TIP, 20, 21, 1 }, { MMP_R_HEEL, 22, -1, 1 },
    { MBJ_L_HAND_TIP, 91 + 12, 91 + 9, 0.5f }, { MBJ_R_HAND_TIP, 112 + 12, 112 + 9, 0.5f },
};
#define COCO_MAP_N ((int)(sizeof k_coco_map / sizeof k_coco_map[0]))

void mocap_mono_obs_keep_seen(float* obs, const MocapBody2D* b, int width, int height) {
    if (!obs || !b) return;
    float kp[23 * 3];
    for (int p = 0; p < 23; p++) kp[p * 3] = b->kp[p][0], kp[p * 3 + 1] = b->kp[p][1], kp[p * 3 + 2] = b->conf[p];
    uint8_t ok[23];
    mocap_presence_points(kp, width, height, ok);
    // strictly down the chains (mocap_presence_points lets a point deep inside the frame count without its parent)
    static const int8_t chain[][2] = { { 7, 5 }, { 8, 6 }, { 9, 7 }, { 10, 8 }, { 13, 11 }, { 14, 12 }, { 15, 13 }, { 16, 14 },
                                       { 17, 15 }, { 18, 15 }, { 19, 15 }, { 20, 16 }, { 21, 16 }, { 22, 16 } };
    for (size_t i = 0; i < sizeof chain / sizeof chain[0]; i++)
        if (!ok[chain[i][1]]) ok[chain[i][0]] = 0;
    for (int i = 0; i < COCO_MAP_N; i++) {
        int k = k_coco_map[i].k, k2 = k_coco_map[i].k2;
        bool seen;
        if (k < 23) seen = ok[k] || (k2 >= 0 && k2 < 23 && ok[k2]);
        else seen = k_coco_map[i].p == MBJ_L_HAND_TIP ? ok[9] : ok[10]; // the hand's tip with its wrist
        if (!seen) obs[k_coco_map[i].p * 3 + 2] = 0;
    }
}

// One mapped point of the 133 (the pair averaged when both are confident): false below min_conf
static bool coco_point(const float (*kp)[2], const float* conf, const float* z, int i, float min_conf, float out[4]) {
    int k = k_coco_map[i].k, k2 = k_coco_map[i].k2;
    float c = conf[k], x = kp[k][0], y = kp[k][1], d = z ? z[k] : 0.0f;
    if (k2 >= 0 && conf[k2] >= min_conf) {
        float c2 = conf[k2];
        if (c >= min_conf) x = (x + kp[k2][0]) * 0.5f, y = (y + kp[k2][1]) * 0.5f, d = (d + (z ? z[k2] : 0.0f)) * 0.5f, c = (c + c2) * 0.5f;
        else x = kp[k2][0], y = kp[k2][1], d = z ? z[k2] : 0.0f, c = c2 * 0.8f;
    }
    if (c < min_conf) return false;
    out[0] = x, out[1] = y, out[2] = d, out[3] = fminf(1.0f, c);
    return true;
}

void mocap_mono_frame_from_nn(const MocapBody2D* b, const MocapPose3D* p3, float min_conf, float* obs, float* prior) {
    memset(obs, 0, sizeof(float) * NP * 3);
    if (prior) memset(prior, 0, sizeof(float) * NP * 4);
    if (b) {
        for (int i = 0; i < COCO_MAP_N; i++) {
            float q[4];
            if (!coco_point(b->kp, b->conf, NULL, i, min_conf, q)) continue;
            float* o = obs + k_coco_map[i].p * 3;
            o[0] = q[0], o[1] = q[1], o[2] = q[3] * k_coco_map[i].w;
        }
    }
    if (p3 && prior && p3->presence > 0.5f) {
        // BlazePose: 0 nose, 2/5 eyes, 7/8 ears, 11/12 shoulders, 13/14 elbows, 15/16 wrists, 17-22 hand points
        // (pinky, index, thumb), 23/24 hips, 25/26 knees, 27/28 ankles, 29/30 heels, 31/32 foot index (the toes' tip).
        // The world points are image axes (x right, y down) and z away from the camera: the camera's axes.
        static const struct { int p, k, k2; } m[] = {
            { MMP_NOSE, 0, -1 }, { MMP_L_EYE, 2, -1 }, { MMP_R_EYE, 5, -1 }, { MMP_L_EAR, 7, -1 }, { MMP_R_EAR, 8, -1 },
            { MBJ_L_UPPER_ARM, 11, -1 }, { MBJ_R_UPPER_ARM, 12, -1 }, { MBJ_L_LOWER_ARM, 13, -1 }, { MBJ_R_LOWER_ARM, 14, -1 },
            { MBJ_L_HAND, 15, -1 }, { MBJ_R_HAND, 16, -1 }, { MBJ_L_HAND_TIP, 17, 19 }, { MBJ_R_HAND_TIP, 18, 20 },
            { MBJ_L_UPPER_LEG, 23, -1 }, { MBJ_R_UPPER_LEG, 24, -1 }, { MBJ_L_LOWER_LEG, 25, -1 }, { MBJ_R_LOWER_LEG, 26, -1 },
            { MBJ_L_FOOT, 27, -1 }, { MBJ_R_FOOT, 28, -1 }, { MMP_L_HEEL, 29, -1 }, { MMP_R_HEEL, 30, -1 },
            { MBJ_L_TOE_TIP, 31, -1 }, { MBJ_R_TOE_TIP, 32, -1 },
        };
        for (size_t i = 0; i < sizeof m / sizeof m[0]; i++) {
            float* o = prior + m[i].p * 4;
            const float* w = p3->world[m[i].k];
            float x = w[0], y = w[1], z = w[2], c = p3->vis[m[i].k];
            if (m[i].k2 >= 0) {
                const float* w2 = p3->world[m[i].k2];
                x = (x + w2[0]) * 0.5f, y = (y + w2[1]) * 0.5f, z = (z + w2[2]) * 0.5f, c = fminf(c, p3->vis[m[i].k2]);
            }
            // the depth of hidden points is a guess too: keep them with less weight
            o[0] = x, o[1] = y, o[2] = z, o[3] = 0.3f + 0.7f * c;
        }
    }
}

void mocap_mono_prior_from_body3d(const MocapBody3D* b3, const MocapMonoLens* lens, float height, float min_conf, float* prior) {
    memset(prior, 0, sizeof(float) * NP * 4);
    if (!b3 || !lens || lens->fx <= 0 || lens->fy <= 0) return;
    float q[NP][4];
    bool has[NP];
    memset(has, 0, sizeof has);
    for (int i = 0; i < COCO_MAP_N; i++) has[k_coco_map[i].p] = coco_point(b3->kp, b3->conf, b3->z, i, min_conf, q[k_coco_map[i].p]);
    // the normalized rays (x, y at depth 1) and the relative depth of each point
    float ray[NP][2];
    for (int p = 0; p < NP; p++)
        if (has[p]) ray[p][0] = (q[p][0] - lens->cx) / lens->fx, ray[p][1] = (q[p][1] - lens->cy) / lens->fy;
    // the shoulders' and hips' centers as extra points (the torso's length)
    float mid_sh[3], mid_hip[3];
    bool torso = has[MBJ_L_UPPER_ARM] && has[MBJ_R_UPPER_ARM] && has[MBJ_L_UPPER_LEG] && has[MBJ_R_UPPER_LEG];
    if (torso) {
        for (int k = 0; k < 2; k++) {
            mid_sh[k] = 0.5f * (ray[MBJ_L_UPPER_ARM][k] + ray[MBJ_R_UPPER_ARM][k]);
            mid_hip[k] = 0.5f * (ray[MBJ_L_UPPER_LEG][k] + ray[MBJ_R_UPPER_LEG][k]);
        }
        mid_sh[2] = 0.5f * (q[MBJ_L_UPPER_ARM][2] + q[MBJ_R_UPPER_ARM][2]);
        mid_hip[2] = 0.5f * (q[MBJ_L_UPPER_LEG][2] + q[MBJ_R_UPPER_LEG][2]);
    }
    // the hips' depth Z0: for a pair at rays ra, rb with relative depths za, zb and a known length L,
    // |ra (Z0 + za) - rb (Z0 + zb)|^2 + (za - zb)^2 = L^2, a quadratic in Z0; the median over the pairs
    float k = (height > 0.5f ? height : 1.75f) / 1.75f;
    const struct { int a, b; float len; } pairs[] = {
        { MBJ_L_UPPER_ARM, MBJ_R_UPPER_ARM, 0.36f }, { MBJ_L_UPPER_LEG, MBJ_R_UPPER_LEG, 0.18f },
        { MBJ_L_UPPER_ARM, MBJ_L_LOWER_ARM, 0.29f }, { MBJ_R_UPPER_ARM, MBJ_R_LOWER_ARM, 0.29f },
        { MBJ_L_LOWER_ARM, MBJ_L_HAND, 0.25f }, { MBJ_R_LOWER_ARM, MBJ_R_HAND, 0.25f },
        { MBJ_L_UPPER_LEG, MBJ_L_LOWER_LEG, 0.41f }, { MBJ_R_UPPER_LEG, MBJ_R_LOWER_LEG, 0.41f },
        { MBJ_L_LOWER_LEG, MBJ_L_FOOT, 0.42f }, { MBJ_R_LOWER_LEG, MBJ_R_FOOT, 0.42f },
        { -1, -1, 0.49f }, // the torso (the centers)
    };
    float z0s[12];
    int nz = 0;
    for (size_t i = 0; i < sizeof pairs / sizeof pairs[0]; i++) {
        const float *ra, *rb;
        float za, zb;
        if (pairs[i].a < 0) {
            if (!torso) continue;
            ra = mid_sh, rb = mid_hip, za = mid_sh[2], zb = mid_hip[2];
        } else {
            if (!has[pairs[i].a] || !has[pairs[i].b]) continue;
            if (q[pairs[i].a][3] < 0.6f || q[pairs[i].b][3] < 0.6f) continue; // the depth from the points seen well
            ra = ray[pairs[i].a], rb = ray[pairs[i].b], za = q[pairs[i].a][2], zb = q[pairs[i].b][2];
        }
        float L = pairs[i].len * k;
        float A[2] = { ra[0] - rb[0], ra[1] - rb[1] }, B[2] = { ra[0] * za - rb[0] * zb, ra[1] * za - rb[1] * zb }, c = za - zb;
        float a2 = A[0] * A[0] + A[1] * A[1], a1 = 2.0f * (A[0] * B[0] + A[1] * B[1]), a0 = B[0] * B[0] + B[1] * B[1] + c * c - L * L;
        if (a2 < 1e-10f) continue; // the pair on one ray: no depth from it
        float disc = a1 * a1 - 4.0f * a2 * a0;
        float z0;
        if (disc < 0) z0 = -a1 / (2.0f * a2); // the pair looks shorter than its length at any depth: the closest fit
        else z0 = (-a1 + sqrtf(disc)) / (2.0f * a2);
        if (z0 > 0.3f && z0 < 50.0f) z0s[nz++] = z0;
    }
    if (nz < 2) return; // the depth needs two agreeing pairs at least
    qsort(z0s, (size_t)nz, sizeof(float), cmp_float);
    float Z0 = nz % 2 ? z0s[nz / 2] : 0.5f * (z0s[nz / 2 - 1] + z0s[nz / 2]);
    for (int p = 0; p < NP; p++) {
        if (!has[p]) continue;
        float Z = Z0 + q[p][2];
        if (Z < 0.05f) Z = 0.05f;
        float* o = prior + p * 4;
        o[0] = ray[p][0] * Z, o[1] = ray[p][1] * Z, o[2] = Z, o[3] = 0.3f + 0.7f * q[p][3];
    }
}

float mocap_mono_prior_facing(const float* prior) {
    const float *ls = prior + MBJ_L_UPPER_ARM * 4, *rs = prior + MBJ_R_UPPER_ARM * 4, *lh = prior + MBJ_L_UPPER_LEG * 4,
                *rh = prior + MBJ_R_UPPER_LEG * 4;
    if (ls[3] <= 0 || rs[3] <= 0 || lh[3] <= 0 || rh[3] <= 0) return 0.0f;
    float left[3], up[3];
    for (int k = 0; k < 3; k++) left[k] = ls[k] - rs[k], up[k] = 0.5f * (ls[k] + rs[k]) - 0.5f * (lh[k] + rh[k]);
    float fz = left[0] * up[1] - left[1] * up[0]; // (left x up).z
    float n = v3len(left) * v3len(up);
    return n > 1e-9f ? fz / n : 0.0f;
}

// --- A temporal model's motion as the 3D guess -------------------------------------------------------------------------

typedef struct PnpPair {
    double X[3]; // the model's joint (world)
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

// The robust (Huber) reprojection cost of the pairs under R, t; and, with H/g, the Gauss-Newton system of a small motion of the
// camera's points (Xc' = Xc + w x Xc + tau)
static double pnp_cost(const PnpPair* P, int n, const double* R, const double* t, const MocapMonoLens* L, double delta, double* H,
                       double* g) {
    double cost = 0;
    if (H) memset(H, 0, sizeof(double) * 36), memset(g, 0, sizeof(double) * 6);
    for (int i = 0; i < n; i++) {
        double Xc[3];
        m3d_mul_v(R, P[i].X, Xc);
        for (int k = 0; k < 3; k++) Xc[k] += t[k];
        if (Xc[2] < 0.05) { // behind the camera: dearer than any point in front however far off in the picture (else
            // a start that sees the actor from the wrong side pushed the whole body behind the camera), no gradient: the
            // steps that would put points there are refused
            double span = 4.0 * (L->width > 0 ? L->width : 2000) + 4.0 * (L->height > 0 ? L->height : 2000);
            cost += P[i].w * delta * (span + 1000.0 * (0.05 - Xc[2]));
            continue;
        }
        double iz = 1.0 / Xc[2];
        double ru = L->fx * Xc[0] * iz + L->cx - P[i].u, rv = L->fy * Xc[1] * iz + L->cy - P[i].v;
        double r = sqrt(ru * ru + rv * rv);
        double hw = r <= delta ? 1.0 : delta / r; // Huber's weight
        cost += P[i].w * (r <= delta ? 0.5 * r * r : delta * (r - 0.5 * delta));
        if (!H) continue;
        // d(u, v)/dXc
        double du[3] = { L->fx * iz, 0, -L->fx * Xc[0] * iz * iz }, dv[3] = { 0, L->fy * iz, -L->fy * Xc[1] * iz * iz };
        // dXc/dw = -[Xc]x, dXc/dtau = I
        double Ju[6], Jv[6];
        // (-[Xc]x)^T d = Xc x d ... the column k of -[Xc]x applied: -[Xc]x e_k = e_k x Xc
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
static double pnp_refine(const PnpPair* P, int n, double* R, double* t, const MocapMonoLens* L, double delta, int iters) {
    double H[36], g[6], lam = 1e-3;
    double cost = pnp_cost(P, n, R, t, L, delta, H, g);
    for (int it = 0; it < iters; it++) {
        double Hd[36], x[6];
        memcpy(Hd, H, sizeof Hd);
        for (int k = 0; k < 6; k++) Hd[k * 6 + k] *= 1.0 + lam, Hd[k * 6 + k] += 1e-9;
        double gg[6];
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

bool mocap_mono_prior_from_motion(const float* joints, const float* conf, int mframes, double mt0, double mrate,
                                  const double* t, const float* obs, int frames, const MocapMonoLens* L, float* prior,
                                  float cam[12], float* reproj_px) {
    if (!joints || mframes < 1 || !t || !obs || frames < 1 || !L || L->fx <= 0 || !prior) return false;
    if (mrate <= 0) mrate = 60.0;
    // each source frame's motion (the grid sampled at its time), -1: not covered
    float* J = malloc(sizeof(float) * (size_t)frames * MBJ_COUNT * 4);
    PnpPair* P = malloc(sizeof(PnpPair) * (size_t)frames * MBJ_COUNT);
    if (!J || !P) {
        free(J), free(P);
        return false;
    }
    int n = 0;
    double Csum[3] = { 0, 0, 0 }, hm_sum = 0, hp_sum = 0;
    int nc = 0, nh = 0;
    for (int k = 0; k < frames; k++) {
        float* Jk = J + (size_t)k * MBJ_COUNT * 4;
        double s = (t[k] - mt0) * mrate;
        if (s < -0.5 || s > mframes - 0.5) {
            for (int j = 0; j < MBJ_COUNT; j++) Jk[j * 4 + 3] = -1;
            continue;
        }
        if (s < 0) s = 0;
        if (s > mframes - 1) s = mframes - 1;
        int i0 = (int)floor(s), i1 = i0 + 1 < mframes ? i0 + 1 : i0;
        double a = s - i0;
        for (int j = 0; j < MBJ_COUNT; j++) {
            const float *p0 = joints + ((size_t)i0 * MBJ_COUNT + j) * 3, *p1 = joints + ((size_t)i1 * MBJ_COUNT + j) * 3;
            for (int c = 0; c < 3; c++) Jk[j * 4 + c] = (float)(p0[c] * (1 - a) + p1[c] * a);
            float cf = conf ? (float)(conf[(size_t)i0 * MBJ_COUNT + j] * (1 - a) + conf[(size_t)i1 * MBJ_COUNT + j] * a) : 1.0f;
            Jk[j * 4 + 3] = cf;
        }
        // the pairs, the actor's size (meters and pixels: the confident points' vertical spread)
        double ylo = 1e30, yhi = -1e30, zlo = 1e30, zhi = -1e30;
        int seen = 0;
        for (int j = 0; j < MBJ_COUNT; j++) {
            const float* o = obs + ((size_t)k * NP + j) * 3;
            if (o[2] < 0.4f || Jk[j * 4 + 3] < 0.2f) continue;
            PnpPair* q = &P[n++];
            for (int c = 0; c < 3; c++) q->X[c] = Jk[j * 4 + c];
            q->u = o[0], q->v = o[1], q->w = fminf(1.0f, o[2]);
            if (o[1] < ylo) ylo = o[1];
            if (o[1] > yhi) yhi = o[1];
            if (Jk[j * 4 + 2] < zlo) zlo = Jk[j * 4 + 2];
            if (Jk[j * 4 + 2] > zhi) zhi = Jk[j * 4 + 2];
            seen++;
        }
        if (seen >= 6 && yhi - ylo > 20 && zhi - zlo > 0.2) hp_sum += yhi - ylo, hm_sum += zhi - zlo, nh++;
        if (Jk[MBJ_HIPS * 4 + 3] >= 0)
            for (int c = 0; c < 3; c++) Csum[c] += Jk[MBJ_HIPS * 4 + c];
        if (Jk[MBJ_HIPS * 4 + 3] >= 0) nc++;
    }
    bool ok = n >= 30 && nc > 0;
    double R[9], tt[3], best_cost = 1e300;
    if (ok) {
        double C[3] = { Csum[0] / nc, Csum[1] / nc, Csum[2] / nc };
        double D = nh ? L->fy * (hm_sum / nh) / (hp_sum / nh) : 3.0; // the distance that gives the actor's size in pixels
        if (D < 0.5) D = 0.5;
        if (D > 30) D = 30;
        // the start: a ring of viewpoints, each refined a little on a subsample; the best one refined on all the pairs
        int stride = n > 3000 ? n / 3000 : 1, ns = 0;
        PnpPair* S = malloc(sizeof(PnpPair) * (size_t)(n / stride + 1));
        for (int i = 0; S && i < n; i += stride) S[ns++] = P[i];
        double delta = 0.02 * (L->width > 0 ? L->width : 1000); // 2% of the picture's width
        for (int yi = 0; S && yi < 24; yi++)
            for (int pi = -2; pi <= 2; pi++) {
                double yaw = yi * (2 * 3.14159265358979 / 24), pitch = pi * (10.0 * 3.14159265358979 / 180.0);
                double f[3] = { cos(pitch) * cos(yaw), cos(pitch) * sin(yaw), -sin(pitch) };
                double d0[3] = { 0, 0, -1 }, dn = d0[0] * f[0] + d0[1] * f[1] + d0[2] * f[2];
                double dw[3] = { d0[0] - dn * f[0], d0[1] - dn * f[1], d0[2] - dn * f[2] };
                double dl = sqrt(dw[0] * dw[0] + dw[1] * dw[1] + dw[2] * dw[2]);
                for (int c = 0; c < 3; c++) dw[c] /= dl;
                double rt[3] = { dw[1] * f[2] - dw[2] * f[1], dw[2] * f[0] - dw[0] * f[2], dw[0] * f[1] - dw[1] * f[0] }; // down x forward
                double R0[9] = { rt[0], rt[1], rt[2], dw[0], dw[1], dw[2], f[0], f[1], f[2] };
                double Cc[3] = { C[0] - D * f[0], C[1] - D * f[1], C[2] - D * f[2] }, t0[3];
                m3d_mul_v(R0, Cc, t0);
                for (int c = 0; c < 3; c++) t0[c] = -t0[c];
                double cst = pnp_refine(S, ns, R0, t0, L, delta, 12);
                if (cst < best_cost) best_cost = cst, memcpy(R, R0, sizeof R), memcpy(tt, t0, sizeof tt);
            }
        free(S);
        ok = best_cost < 1e299;
        if (ok) {
            pnp_refine(P, n, R, tt, L, delta, 40);
            // trimmed: the camera again from the pairs that agree with it (a model's drift over part of the take and the
            // 2D's wrong points pull a robust fit too; RANSAC's consensus, by iterating), three rounds
            double* e = malloc(sizeof(double) * (size_t)n);
            PnpPair* K = malloc(sizeof(PnpPair) * (size_t)n);
            for (int round = 0; e && K && round < 3; round++) {
                int ne = 0;
                for (int i = 0; i < n; i++) {
                    double Xc[3];
                    m3d_mul_v(R, P[i].X, Xc);
                    for (int c = 0; c < 3; c++) Xc[c] += tt[c];
                    e[i] = Xc[2] < 0.05 ? 1e9 : hypot(L->fx * Xc[0] / Xc[2] + L->cx - P[i].u, L->fy * Xc[1] / Xc[2] + L->cy - P[i].v);
                }
                double* srt = malloc(sizeof(double) * (size_t)n);
                if (!srt) break;
                memcpy(srt, e, sizeof(double) * (size_t)n);
                qsort(srt, (size_t)n, sizeof(double), cmp_dbl);
                double cut = fmax(1.5 * srt[n / 2], 0.03 * (L->width > 0 ? L->width : 1000)); // 1.5 x the median, at least 3% of the width
                free(srt);
                for (int i = 0; i < n; i++)
                    if (e[i] <= cut) K[ne++] = P[i];
                if (ne < 30) break;
                pnp_refine(K, ne, R, tt, L, 0.5 * delta, 30);
            }
            free(e), free(K);
        }
    }
    if (ok) {
        double* e = malloc(sizeof(double) * (size_t)n);
        int ne = 0;
        for (int i = 0; e && i < n; i++) {
            double Xc[3];
            m3d_mul_v(R, P[i].X, Xc);
            for (int c = 0; c < 3; c++) Xc[c] += tt[c];
            if (Xc[2] < 0.05) continue;
            e[ne++] = hypot(L->fx * Xc[0] / Xc[2] + L->cx - P[i].u, L->fy * Xc[1] / Xc[2] + L->cy - P[i].v);
        }
        if (e && ne) qsort(e, (size_t)ne, sizeof(double), cmp_dbl);
        if (reproj_px) *reproj_px = e && ne ? (float)e[ne / 2] : -1.0f;
        free(e);
        memset(prior, 0, sizeof(float) * (size_t)frames * NP * 4);
        for (int k = 0; k < frames; k++) {
            const float* Jk = J + (size_t)k * MBJ_COUNT * 4;
            float* pr = prior + (size_t)k * NP * 4;
            for (int j = 0; j < MBJ_COUNT; j++) {
                if (Jk[j * 4 + 3] < 0) continue;
                double X[3] = { Jk[j * 4], Jk[j * 4 + 1], Jk[j * 4 + 2] }, Xc[3];
                m3d_mul_v(R, X, Xc);
                for (int c = 0; c < 3; c++) pr[j * 4 + c] = (float)(Xc[c] + tt[c]);
                pr[j * 4 + 3] = 0.3f + 0.7f * fminf(1.0f, fmaxf(0.0f, Jk[j * 4 + 3]));
            }
        }
        if (cam) {
            for (int i = 0; i < 9; i++) cam[i] = (float)R[i];
            for (int i = 0; i < 3; i++) cam[9 + i] = (float)tt[i];
        }
    }
    free(J), free(P);
    return ok;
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

int mocap_mono_prior_replace(float* prior, int frames, const double* t, const float* obs, const MocapMonoLens* L,
                             float smooth_s, float* moves) {
    if (!prior || frames < 1 || !obs || !L || L->fx <= 0) return 0;
    double* M = calloc((size_t)frames * 7, sizeof(double)); // w (3), shift (3), has
    PnpPair P[MBJ_COUNT];
    if (!M) return 0;
    double delta = 0.02 * (L->width > 0 ? L->width : 1000);
    int own = 0;
    for (int k = 0; k < frames; k++) {
        const float* pr = prior + (size_t)k * NP * 4;
        if (pr[MBJ_HIPS * 4 + 3] <= 0) continue;
        int n = 0;
        for (int j = 0; j < MBJ_COUNT; j++) {
            const float* o = obs + ((size_t)k * NP + j) * 3;
            if (o[2] < 0.4f || pr[j * 4 + 3] <= 0 || pr[j * 4 + 2] < 0.1f) continue;
            for (int c = 0; c < 3; c++) P[n].X[c] = pr[j * 4 + c];
            P[n].u = o[0], P[n].v = o[1], P[n].w = fminf(1.0f, o[2]);
            n++;
        }
        if (n < 6) continue;
        double R[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }, tt[3] = { 0, 0, 0 };
        pnp_refine(P, n, R, tt, L, delta, 15);
        // as a turn about the hips and the hips' shift: R (X - h) + (R h + t)
        const float* h = pr + MBJ_HIPS * 4;
        double hd[3] = { h[0], h[1], h[2] }, Rh[3];
        m3d_mul_v(R, hd, Rh);
        double* m = M + (size_t)k * 7;
        rot_log(R, m);
        for (int c = 0; c < 3; c++) m[3 + c] = Rh[c] + tt[c] - hd[c];
        // a move far beyond what a model drifts (a turn past 60 degrees, a shift past 1.5 m) is a wrong fit
        if (sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]) > 1.05 || sqrt(m[3] * m[3] + m[4] * m[4] + m[5] * m[5]) > 1.5) continue;
        m[6] = 1, own++;
    }
    // the moves smoothed in time (Gaussian over smooth_s, only the frames with their own), then applied
    double rate = frames > 1 && t[frames - 1] > t[0] ? (frames - 1) / (t[frames - 1] - t[0]) : 30.0;
    double sg = fmax(0.5, smooth_s * rate);
    int H = (int)ceil(3 * sg);
    float* S = malloc(sizeof(float) * (size_t)frames * 6);
    for (int k = 0; S && k < frames; k++) {
        double acc[6] = { 0, 0, 0, 0, 0, 0 }, ws = 0;
        for (int r = 1; ws == 0 && r <= 4; r++) // widen the window until it holds a frame with its own move
            for (int q = k - H * r; q <= k + H * r; q++) {
                if (q < 0 || q >= frames || M[(size_t)q * 7 + 6] == 0) continue;
                double g = exp(-0.5 * (q - k) * (q - k) / (sg * sg * r * r));
                for (int c = 0; c < 6; c++) acc[c] += g * M[(size_t)q * 7 + c];
                ws += g;
            }
        for (int c = 0; c < 6; c++) S[(size_t)k * 6 + c] = ws > 0 ? (float)(acc[c] / ws) : 0.0f;
    }
    for (int k = 0; S && k < frames; k++) {
        float* pr = prior + (size_t)k * NP * 4;
        if (pr[MBJ_HIPS * 4 + 3] <= 0) continue;
        double w[3] = { S[k * 6], S[k * 6 + 1], S[k * 6 + 2] }, R[9];
        rot_exp(w, R);
        double h[3] = { pr[MBJ_HIPS * 4], pr[MBJ_HIPS * 4 + 1], pr[MBJ_HIPS * 4 + 2] };
        for (int p = 0; p < NP; p++) {
            float* q = pr + p * 4;
            if (q[3] <= 0) continue;
            double d[3] = { q[0] - h[0], q[1] - h[1], q[2] - h[2] }, r[3];
            m3d_mul_v(R, d, r);
            for (int c = 0; c < 3; c++) q[c] = (float)(h[c] + r[c] + S[k * 6 + 3 + c]);
        }
        if (moves) memcpy(moves + (size_t)k * 6, S + (size_t)k * 6, sizeof(float) * 6);
    }
    free(S), free(M);
    return own;
}

int mocap_mono_motion_replace(float* joints, int frames, const double* t, const float* obs, const MocapMonoLens* L,
                              const float cam[12], float smooth_s) {
    if (!joints || frames < 1 || !t || !obs || !L || L->fx <= 0 || !cam) return 0;
    double Rg[9], tg[3];
    for (int i = 0; i < 9; i++) Rg[i] = cam[i];
    for (int i = 0; i < 3; i++) tg[i] = cam[9 + i];
    double* M = calloc((size_t)frames * 7, sizeof(double)); // rotation vector (3), shift (3), has
    if (!M) return 0;
    PnpPair P[MBJ_COUNT + 1];
    const char* dl = getenv("TLENDER_MV_REPLACE_DELTA"); // the per frame fit's Huber threshold, in widths (to study)
    double delta = (dl ? atof(dl) : 0.03) * (L->width > 0 ? L->width : 1000);
    int own = 0;
    double Rl[9], tl[3];
    bool have_last = false;
    for (int k = 0; k < frames; k++) {
        int n = 0;
        // the joints both the 2D and the model place well (shoulders, elbows, wrists, hips, knees, ankles: not the hands'
        // and feet's tips, which the 2D takes from the fingers and toes and a model's skeleton puts elsewhere), and the
        // nose on the head's joint (the head sets the body's turn about the vertical, which the trunk alone leaves loose)
        static const int8_t use[] = { MBJ_L_UPPER_ARM, MBJ_R_UPPER_ARM, MBJ_L_LOWER_ARM, MBJ_R_LOWER_ARM, MBJ_L_HAND, MBJ_R_HAND,
                                      MBJ_L_UPPER_LEG, MBJ_R_UPPER_LEG, -1, MBJ_L_LOWER_LEG, MBJ_R_LOWER_LEG, MBJ_L_FOOT, MBJ_R_FOOT };
        int nuse = getenv("TLENDER_MV_REPLACE_LEGS") ? (int)sizeof use : 9; // the trunk, the arms and the nose (legs: to study)
        for (int u = 0; u < nuse; u++) {
            int oi = use[u] >= 0 ? use[u] : MMP_NOSE, ji = use[u] >= 0 ? use[u] : MBJ_HEAD;
            const float* o = obs + ((size_t)k * NP + oi) * 3;
            if (o[2] < 0.4f) continue;
            const float* X = joints + ((size_t)k * MBJ_COUNT + ji) * 3;
            P[n].X[0] = X[0], P[n].X[1] = X[1], P[n].X[2] = X[2];
            P[n].u = o[0], P[n].v = o[1], P[n].w = 1.0;
            n++;
        }
        if (n < 6) continue;
        // from the still camera, and from the last frame's camera (a few points leave local minima: the start matters);
        // the better one
        double R[9], tt[3];
        memcpy(R, Rg, sizeof R), memcpy(tt, tg, sizeof tt);
        double c0 = pnp_cost(P, n, R, tt, L, delta, NULL, NULL);
        double c1 = pnp_refine(P, n, R, tt, L, delta, 30);
        if (have_last) {
            double R2[9], t2[3];
            memcpy(R2, Rl, sizeof R2), memcpy(t2, tl, sizeof t2);
            double c2 = pnp_refine(P, n, R2, t2, L, delta, 30);
            if (c2 < c1) memcpy(R, R2, sizeof R), memcpy(tt, t2, sizeof tt), c1 = c2;
        }
        if (!(c1 <= c0)) continue;
        memcpy(Rl, R, sizeof Rl), memcpy(tl, tt, sizeof tl), have_last = true;
        // the move in the world: Rm = Rg^T Rk, tm = Rg^T (tk - tg)
        double Rm[9], d[3] = { tt[0] - tg[0], tt[1] - tg[1], tt[2] - tg[2] };
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) Rm[r * 3 + c] = Rg[r] * R[c] + Rg[3 + r] * R[3 + c] + Rg[6 + r] * R[6 + c];
        double* m = M + (size_t)k * 7;
        rot_log(Rm, m);
        for (int c = 0; c < 3; c++) m[3 + c] = Rg[c] * d[0] + Rg[3 + c] * d[1] + Rg[6 + c] * d[2];
        m[6] = 1, own++;
    }
    if (getenv("TLENDER_MV_MOVES")) { // the raw per frame moves (to study): k, has, w (3), shift (3)
        FILE* f = fopen(getenv("TLENDER_MV_MOVES"), "wb");
        for (int k = 0; f && k < frames; k++) {
            const double* m = M + (size_t)k * 7;
            fprintf(f, "%d,%d,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f\n", k, (int)m[6], m[0], m[1], m[2], m[3], m[4], m[5]);
        }
        if (f) fclose(f);
    }
    double rate = frames > 1 && t[frames - 1] > t[0] ? (frames - 1) / (t[frames - 1] - t[0]) : 30.0;
    double sg = fmax(0.5, smooth_s * rate);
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
        if (ws <= 0) continue;
        double w[3] = { acc[0] / ws, acc[1] / ws, acc[2] / ws }, R[9];
        rot_exp(w, R);
        for (int j = 0; j < MBJ_COUNT; j++) {
            float* X = joints + ((size_t)k * MBJ_COUNT + j) * 3;
            double x[3] = { X[0], X[1], X[2] }, y[3];
            m3d_mul_v(R, x, y);
            for (int c = 0; c < 3; c++) X[c] = (float)(y[c] + acc[3 + c] / ws);
        }
    }
    free(M);
    return own;
}

float mocap_mono_fit_motion_2d(float* joints, int frames, const float* obs, const MocapMonoLens* L, const float cam[12],
                               float sigma_px, float sigma_m, float smooth_s, double rate) {
    if (!joints || frames < 1 || !obs || !L || !cam || sigma_px <= 0 || sigma_m <= 0) return 0.0f;
    double R[9], tt[3];
    for (int i = 0; i < 9; i++) R[i] = cam[i];
    for (int i = 0; i < 3; i++) tt[i] = cam[9 + i];
    // per joint and frame: the move in the camera's axes and its weight (0: none)
    float* D = calloc((size_t)frames * MBJ_COUNT * 4, sizeof(float));
    if (!D) return 0.0f;
    double w3 = 1.0 / (sigma_m * sigma_m);
    for (int k = 0; k < frames; k++)
        for (int j = 0; j < MBJ_COUNT; j++) {
            const float* o = obs + ((size_t)k * NP + j) * 3;
            if (o[2] < 0.3f) continue;
            float* X = joints + ((size_t)k * MBJ_COUNT + j) * 3;
            double Xw[3] = { X[0], X[1], X[2] }, Xc[3];
            m3d_mul_v(R, Xw, Xc);
            for (int c = 0; c < 3; c++) Xc[c] += tt[c];
            if (Xc[2] < 0.1) continue;
            double iz = 1.0 / Xc[2];
            double ru = o[0] - (L->fx * Xc[0] * iz + L->cx), rv = o[1] - (L->fy * Xc[1] * iz + L->cy);
            double sp = sigma_px / fmax(0.2, o[2]);
            if (hypot(ru, rv) > 12.0 * sigma_px) continue; // a wrong 2D (a swapped side, a guess): no pull
            double w2 = 1.0 / (sp * sp);
            // (w2 Jp^T Jp + w3 I) d = w2 Jp^T r, Jp = d(u, v)/dXc
            double Ju[3] = { L->fx * iz, 0, -L->fx * Xc[0] * iz * iz }, Jv[3] = { 0, L->fy * iz, -L->fy * Xc[1] * iz * iz };
            double A[9], b[3];
            for (int a = 0; a < 3; a++) {
                b[a] = w2 * (Ju[a] * ru + Jv[a] * rv);
                for (int c = 0; c < 3; c++) A[a * 3 + c] = w2 * (Ju[a] * Ju[c] + Jv[a] * Jv[c]) + (a == c ? w3 : 0.0);
            }
            // 3x3 solve (Cramer)
            double det = A[0] * (A[4] * A[8] - A[5] * A[7]) - A[1] * (A[3] * A[8] - A[5] * A[6]) + A[2] * (A[3] * A[7] - A[4] * A[6]);
            if (fabs(det) < 1e-18) continue;
            double d[3];
            for (int c = 0; c < 3; c++) {
                double M[9];
                memcpy(M, A, sizeof M);
                M[c] = b[0], M[3 + c] = b[1], M[6 + c] = b[2];
                d[c] = (M[0] * (M[4] * M[8] - M[5] * M[7]) - M[1] * (M[3] * M[8] - M[5] * M[6]) + M[2] * (M[3] * M[7] - M[4] * M[6])) / det;
            }
            float* q = D + ((size_t)k * MBJ_COUNT + j) * 4;
            q[0] = (float)d[0], q[1] = (float)d[1], q[2] = (float)d[2], q[3] = fminf(1.0f, o[2]);
        }
    // the move smoothed in time (weighted Gaussian; where nothing pulls the move fades to the neighbors' or to zero)
    int H = smooth_s > 0 && rate > 0 ? (int)ceil(3.0 * smooth_s * rate) : 0;
    double sg = smooth_s * rate;
    double sum_move = 0;
    int n_move = 0;
    for (int j = 0; j < MBJ_COUNT; j++)
        for (int k = 0; k < frames; k++) {
            double acc[3] = { 0, 0, 0 }, ws = 0, wall = 0;
            for (int m = k - H; m <= k + H; m++) {
                if (m < 0 || m >= frames) continue;
                double g = H ? exp(-0.5 * (m - k) * (m - k) / (sg * sg)) : 1.0;
                const float* q = D + ((size_t)m * MBJ_COUNT + j) * 4;
                wall += g;
                if (q[3] <= 0) continue;
                for (int c = 0; c < 3; c++) acc[c] += g * q[3] * q[c];
                ws += g * q[3];
            }
            if (ws <= 0) continue;
            // the share of the window that pulls: a lone pull among unseen frames moves less
            double cover = wall > 0 ? fmin(1.0, ws / (0.5 * wall)) : 0;
            double dc[3] = { acc[0] / ws * cover, acc[1] / ws * cover, acc[2] / ws * cover }, dw[3];
            // camera axes -> the model's world: R^T
            dw[0] = R[0] * dc[0] + R[3] * dc[1] + R[6] * dc[2];
            dw[1] = R[1] * dc[0] + R[4] * dc[1] + R[7] * dc[2];
            dw[2] = R[2] * dc[0] + R[5] * dc[1] + R[8] * dc[2];
            float* X = joints + ((size_t)k * MBJ_COUNT + j) * 3;
            // stored for after the pass (the next k reads D, not the joints)
            X[0] += (float)dw[0], X[1] += (float)dw[1], X[2] += (float)dw[2];
            sum_move += sqrt(dw[0] * dw[0] + dw[1] * dw[1] + dw[2] * dw[2]), n_move++;
        }
    free(D);
    return n_move ? (float)(sum_move / n_move) : 0.0f;
}

void mocap_mono_prior_reflect(float* prior) {
    float zc = 0;
    int n = 0;
    for (int p = 0; p < NP; p++)
        if (prior[p * 4 + 3] > 0) zc += prior[p * 4 + 2], n++;
    if (!n) return;
    zc /= (float)n;
    for (int p = 0; p < NP; p++)
        if (prior[p * 4 + 3] > 0) prior[p * 4 + 2] = 2.0f * zc - prior[p * 4 + 2];
}

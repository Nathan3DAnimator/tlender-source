// Several angles of one scene fused into one motion (mocap_fuse.h).
#include "mocap_fuse.h"

#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "io_npy.h"
#include "io_json.h"
#include "mocap_engine_fit.h"
#include "mocap_presence.h"
#include "mocap_sync.h"
#include "platform.h"
#include "platform_files.h"
#include "track_internal.h" // tk_svd3
#include "video_in.h"

void mfu_default_options(MfuOptions* o) {
    memset(o, 0, sizeof *o);
    o->pose = MFU_POSE_BOTH;
    o->weight_smooth_s = 0.3f;
    o->move_smooth_s = 0.2f;
    o->agree_deg = 25.0f;
    o->aim_limbs = false;
    o->refine_sync = true;
    o->markers = true;
    o->min_points = 4;
}

// --- Small math (row major 3x3, quaternions w x y z) ----------------------------------------------------------------------
static void fm3_mul(const float a[9], const float b[9], float o[9]) {
    float t[9];
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) t[r * 3 + c] = a[r * 3] * b[c] + a[r * 3 + 1] * b[3 + c] + a[r * 3 + 2] * b[6 + c];
    memcpy(o, t, sizeof t);
}
static void fm3_tmul(const float a[9], const float b[9], float o[9]) { // a^T b
    float t[9];
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) t[r * 3 + c] = a[r] * b[c] + a[3 + r] * b[3 + c] + a[6 + r] * b[6 + c];
    memcpy(o, t, sizeof t);
}
static void fm3_mult(const float a[9], const float b[9], float o[9]) { // a b^T
    float t[9];
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) t[r * 3 + c] = a[r * 3] * b[c * 3] + a[r * 3 + 1] * b[c * 3 + 1] + a[r * 3 + 2] * b[c * 3 + 2];
    memcpy(o, t, sizeof t);
}
static void fm3_v(const float a[9], const float v[3], float o[3]) {
    float t[3] = { a[0] * v[0] + a[1] * v[1] + a[2] * v[2], a[3] * v[0] + a[4] * v[1] + a[5] * v[2], a[6] * v[0] + a[7] * v[1] + a[8] * v[2] };
    memcpy(o, t, sizeof t);
}
static void fm3_tv(const float a[9], const float v[3], float o[3]) { // a^T v
    float t[3] = { a[0] * v[0] + a[3] * v[1] + a[6] * v[2], a[1] * v[0] + a[4] * v[1] + a[7] * v[2], a[2] * v[0] + a[5] * v[1] + a[8] * v[2] };
    memcpy(o, t, sizeof t);
}

static void fquat_from_m3(const float m[9], float q[4]) {
    float tr = m[0] + m[4] + m[8];
    if (tr > 0) {
        float s = sqrtf(tr + 1.0f) * 2;
        q[0] = 0.25f * s, q[1] = (m[7] - m[5]) / s, q[2] = (m[2] - m[6]) / s, q[3] = (m[3] - m[1]) / s;
    } else if (m[0] > m[4] && m[0] > m[8]) {
        float s = sqrtf(1.0f + m[0] - m[4] - m[8]) * 2;
        q[0] = (m[7] - m[5]) / s, q[1] = 0.25f * s, q[2] = (m[1] + m[3]) / s, q[3] = (m[2] + m[6]) / s;
    } else if (m[4] > m[8]) {
        float s = sqrtf(1.0f + m[4] - m[0] - m[8]) * 2;
        q[0] = (m[2] - m[6]) / s, q[1] = (m[1] + m[3]) / s, q[2] = 0.25f * s, q[3] = (m[5] + m[7]) / s;
    } else {
        float s = sqrtf(1.0f + m[8] - m[0] - m[4]) * 2;
        q[0] = (m[3] - m[1]) / s, q[1] = (m[2] + m[6]) / s, q[2] = (m[5] + m[7]) / s, q[3] = 0.25f * s;
    }
    float l = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (int i = 0; i < 4; i++) q[i] /= l > 0 ? l : 1;
}
static void fm3_from_quat(const float q[4], float m[9]) {
    float w = q[0], x = q[1], y = q[2], z = q[3];
    m[0] = 1 - 2 * (y * y + z * z), m[1] = 2 * (x * y - w * z), m[2] = 2 * (x * z + w * y);
    m[3] = 2 * (x * y + w * z), m[4] = 1 - 2 * (x * x + z * z), m[5] = 2 * (y * z - w * x);
    m[6] = 2 * (x * z - w * y), m[7] = 2 * (y * z + w * x), m[8] = 1 - 2 * (x * x + y * y);
}
static float quat_dot(const float a[4], const float b[4]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]; }
static void quat_norm(float q[4]) {
    float l = sqrtf(quat_dot(q, q));
    if (l < 1e-12f) {
        q[0] = 1, q[1] = q[2] = q[3] = 0;
        return;
    }
    for (int i = 0; i < 4; i++) q[i] /= l;
}
static float quat_angle_deg(const float a[4], const float b[4]) {
    float d = fabsf(quat_dot(a, b));
    if (d > 1) d = 1;
    return 2.0f * acosf(d) * 57.29578f;
}
// a rotation vector <-> matrix
static void fm3_from_rotvec(const float w[3], float R[9]) {
    float th = sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
    if (th < 1e-9f) {
        float I[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        memcpy(R, I, sizeof I);
        return;
    }
    float k[3] = { w[0] / th, w[1] / th, w[2] / th }, c = cosf(th), s = sinf(th), v = 1 - c;
    R[0] = c + k[0] * k[0] * v, R[1] = k[0] * k[1] * v - k[2] * s, R[2] = k[0] * k[2] * v + k[1] * s;
    R[3] = k[1] * k[0] * v + k[2] * s, R[4] = c + k[1] * k[1] * v, R[5] = k[1] * k[2] * v - k[0] * s;
    R[6] = k[2] * k[0] * v - k[1] * s, R[7] = k[2] * k[1] * v + k[0] * s, R[8] = c + k[2] * k[2] * v;
}
static void frotvec_from_m3(const float R[9], float w[3]) {
    float q[4];
    fquat_from_m3(R, q);
    if (q[0] < 0)
        for (int i = 0; i < 4; i++) q[i] = -q[i];
    float s = sqrtf(q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    float th = 2.0f * atan2f(s, q[0]);
    float f = s > 1e-9f ? th / s : 2.0f;
    w[0] = q[1] * f, w[1] = q[2] * f, w[2] = q[3] * f;
}

// Weighted similarity b ~ s R a + t (Umeyama; with_scale false: s = 1). False with fewer than 3 weighted points.
static bool fit_similarity(const float (*a)[3], const float (*b)[3], const float* w, int n, bool with_scale, float R[9], float* s,
                           float t[3]) {
    double W = 0, ca[3] = { 0, 0, 0 }, cb[3] = { 0, 0, 0 };
    int used = 0;
    for (int i = 0; i < n; i++) {
        if (w[i] <= 0) continue;
        W += w[i], used++;
        for (int k = 0; k < 3; k++) ca[k] += w[i] * a[i][k], cb[k] += w[i] * b[i][k];
    }
    if (used < 3 || W <= 0) return false;
    for (int k = 0; k < 3; k++) ca[k] /= W, cb[k] /= W;
    double H[9] = { 0 }, va = 0;
    for (int i = 0; i < n; i++) {
        if (w[i] <= 0) continue;
        double da[3], db[3];
        for (int k = 0; k < 3; k++) da[k] = a[i][k] - ca[k], db[k] = b[i][k] - cb[k];
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) H[r * 3 + c] += w[i] * da[r] * db[c];
        va += w[i] * (da[0] * da[0] + da[1] * da[1] + da[2] * da[2]);
    }
    double U[9], S[3], V[9];
    tk_svd3(H, U, S, V);
    // R = V D U^T
    double det = (V[0] * (V[4] * V[8] - V[5] * V[7]) - V[1] * (V[3] * V[8] - V[5] * V[6]) + V[2] * (V[3] * V[7] - V[4] * V[6])) *
                 (U[0] * (U[4] * U[8] - U[5] * U[7]) - U[1] * (U[3] * U[8] - U[5] * U[6]) + U[2] * (U[3] * U[7] - U[4] * U[6]));
    double D[3] = { 1, 1, det < 0 ? -1 : 1 };
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) {
            double v = 0;
            for (int k = 0; k < 3; k++) v += V[r * 3 + k] * D[k] * U[c * 3 + k];
            R[r * 3 + c] = (float)v;
        }
    double sc = 1;
    if (with_scale && va > 1e-12) sc = (S[0] * D[0] + S[1] * D[1] + S[2] * D[2]) / va;
    *s = (float)sc;
    float cam[3] = { (float)ca[0], (float)ca[1], (float)ca[2] }, rc[3];
    fm3_v(R, cam, rc);
    for (int k = 0; k < 3; k++) t[k] = (float)cb[k] - (float)sc * rc[k];
    return true;
}

// --- The rig --------------------------------------------------------------------------------------------------------------
static int bone_index(const MocapRigMotion* m, const char* name) {
    for (int b = 0; b < m->bones; b++) {
        const char* n = m->names[b];
        const char* colon = strrchr(n, ':');
        if (!strcmp(colon ? colon + 1 : n, name)) return b;
    }
    return -1;
}

static const char* const k_coco_bone[MFU_KP] = { "Head", NULL, NULL, NULL, NULL, "LeftArm", "RightArm", "LeftForeArm", "RightForeArm",
                                                 "LeftHand", "RightHand", "LeftUpLeg", "RightUpLeg", "LeftLeg", "RightLeg", "LeftFoot",
                                                 "RightFoot", NULL, NULL, NULL, NULL, NULL, NULL };

int mfu_bone_of_coco(const MocapRigMotion* m, int coco) {
    if (coco < 0 || coco >= MFU_KP || !k_coco_bone[coco]) return -1;
    return bone_index(m, k_coco_bone[coco]);
}

// The parts the pose is chosen by
enum { G_TORSO, G_LARM, G_RARM, G_LLEG, G_RLEG, G_COUNT };
static int group_of_bone(const char* name) {
    const char* colon = strrchr(name, ':');
    const char* n = colon ? colon + 1 : name;
    bool left = !strncmp(n, "Left", 4), right = !strncmp(n, "Right", 5);
    const char* rest = left ? n + 4 : right ? n + 5 : n;
    bool leg = !strncmp(rest, "UpLeg", 5) || !strncmp(rest, "Leg", 3) || !strncmp(rest, "Foot", 4) || !strncmp(rest, "Toe", 3);
    bool arm = !strncmp(rest, "Shoulder", 8) || !strncmp(rest, "Arm", 3) || !strncmp(rest, "ForeArm", 7) || !strncmp(rest, "Hand", 4);
    if (left && leg) return G_LLEG;
    if (right && leg) return G_RLEG;
    if (left && arm) return G_LARM;
    if (right && arm) return G_RARM;
    return G_TORSO;
}
// The 2D points that tell how well an angle sees each part
static const int8_t k_group_pts[G_COUNT][8] = { { 0, 5, 6, 11, 12, -1 }, { 5, 7, 9, -1 }, { 6, 8, 10, -1 },
                                                { 11, 13, 15, 17, 19, -1 }, { 12, 14, 16, 20, 22, -1 } };
// The bones (as COCO point pairs) whose direction is compared with the triangulated points
static const int8_t k_group_pairs[G_COUNT][4][2] = { { { -1, -1 } },
                                                     { { 5, 7 }, { 7, 9 }, { -1, -1 } },
                                                     { { 6, 8 }, { 8, 10 }, { -1, -1 } },
                                                     { { 11, 13 }, { 13, 15 }, { -1, -1 } },
                                                     { { 12, 14 }, { 14, 16 }, { -1, -1 } } };

// Per angle: the joints' rotations in their bones' rest frames, the root, the points
typedef struct FuView {
    const MfuView* v;
    int frames, bones;
    float* q;     // frames * bones * 4 (bone 0: the root's world axes)
    float* root;  // frames * 3
    float* pts;   // frames * MFU_KP * 3 (bone heads; 0 where the rig has none)
    int coco_bone[MFU_KP];
    float S_R[9], S_s, S_t[3]; // the angle's world -> the shared one
    bool S_ok;
    int group[MOCAP_RIG_MAX_BONES];
} FuView;

static void bone_axes(const MocapRigMotion* m, int k, int b, float A[9], float p[3]) {
    const float* W = m->world + ((size_t)k * m->bones + b) * 16;
    float R[9] = { W[0], W[1], W[2], W[4], W[5], W[6], W[8], W[9], W[10] };
    fm3_mul(R, m->display[b], A);
    p[0] = W[3], p[1] = W[7], p[2] = W[11];
}

// rest local rotation of bone b: rf_par^T rf_b
static void rest_local(const MocapRigMotion* m, int b, float L[9]) { fm3_tmul(m->rest_frames[m->parents[b]], m->rest_frames[b], L); }

static bool fu_view_init(FuView* f, const MfuView* v) {
    memset(f, 0, sizeof *f);
    f->v = v;
    const MocapRigMotion* m = v->m;
    f->frames = m->frames, f->bones = m->bones;
    f->q = malloc(sizeof(float) * (size_t)m->frames * m->bones * 4);
    f->root = malloc(sizeof(float) * (size_t)m->frames * 3);
    f->pts = calloc((size_t)m->frames * MFU_KP * 3, sizeof(float));
    if (!f->q || !f->root || !f->pts) return false;
    for (int c = 0; c < MFU_KP; c++) f->coco_bone[c] = mfu_bone_of_coco(m, c);
    for (int b = 0; b < m->bones; b++) f->group[b] = group_of_bone(m->names[b]);
    float* A = malloc(sizeof(float) * (size_t)m->bones * 9);
    float* P = malloc(sizeof(float) * (size_t)m->bones * 3);
    if (!A || !P) {
        free(A), free(P);
        return false;
    }
    for (int k = 0; k < m->frames; k++) {
        for (int b = 0; b < m->bones; b++) bone_axes(m, k, b, A + b * 9, P + b * 3);
        for (int b = 0; b < m->bones; b++) {
            float* q = f->q + ((size_t)k * m->bones + b) * 4;
            if (b == 0 || m->parents[b] < 0) {
                fquat_from_m3(A, q);
                continue;
            }
            float L[9], Lr[9], Q[9];
            fm3_tmul(A + m->parents[b] * 9, A + b * 9, L);
            rest_local(m, b, Lr);
            fm3_tmul(Lr, L, Q);
            fquat_from_m3(Q, q);
        }
        memcpy(f->root + k * 3, P, sizeof(float) * 3);
        for (int c = 0; c < MFU_KP; c++)
            if (f->coco_bone[c] >= 0) memcpy(f->pts + ((size_t)k * MFU_KP + c) * 3, P + f->coco_bone[c] * 3, sizeof(float) * 3);
    }
    free(A), free(P);
    return true;
}
static void fu_view_free(FuView* f) { free(f->q), free(f->root), free(f->pts); }

// The forward kinematics of skeleton m from a root (axes A0, head p0) and the joints' rotations q (bones * 4, bone 0
// unused): A (bones * 9), P (bones * 3)
static void fk(const MocapRigMotion* m, const float A0[9], const float p0[3], const float* q, float* A, float* P) {
    memcpy(A, A0, sizeof(float) * 9);
    memcpy(P, p0, sizeof(float) * 3);
    for (int b = 1; b < m->bones; b++) {
        int par = m->parents[b];
        float Lr[9], Q[9], T[9], d[3], o[3], w[3];
        rest_local(m, b, Lr);
        fm3_from_quat(q + b * 4, Q);
        fm3_mul(Lr, Q, T);
        fm3_mul(A + par * 9, T, A + b * 9);
        for (int k = 0; k < 3; k++) d[k] = m->rest[b][k] - m->rest[par][k];
        fm3_tv(m->rest_frames[par], d, o);
        fm3_v(A + par * 9, o, w);
        for (int k = 0; k < 3; k++) P[b * 3 + k] = P[par * 3 + k] + w[k];
    }
}

// An angle's frame at a reference second (fractional; -1 outside its clip)
static double view_frame(const FuView* f, double ref_s) {
    double fr = (ref_s - f->v->offset) * f->v->m->fps;
    if (fr < -0.5 || fr > f->frames - 0.5) return -1;
    if (fr < 0) fr = 0;
    if (fr > f->frames - 1) fr = f->frames - 1;
    return fr;
}
static int view_frame_i(const FuView* f, double ref_s) {
    double fr = view_frame(f, ref_s);
    return fr < 0 ? -1 : (int)floor(fr + 0.5);
}
// joint rotation of bone b at a fractional frame (nlerp between the two frames)
static void view_q(const FuView* f, double fr, int b, float out[4]) {
    int k0 = (int)floor(fr), k1 = k0 + 1 < f->frames ? k0 + 1 : k0;
    float a = (float)(fr - k0);
    const float* q0 = f->q + ((size_t)k0 * f->bones + b) * 4;
    const float* q1 = f->q + ((size_t)k1 * f->bones + b) * 4;
    float s = quat_dot(q0, q1) < 0 ? -1.0f : 1.0f;
    for (int i = 0; i < 4; i++) out[i] = q0[i] * (1 - a) + s * q1[i] * a;
    quat_norm(out);
}
static void view_root(const FuView* f, double fr, float out[3]) {
    int k0 = (int)floor(fr), k1 = k0 + 1 < f->frames ? k0 + 1 : k0;
    float a = (float)(fr - k0);
    for (int i = 0; i < 3; i++) out[i] = f->root[k0 * 3 + i] * (1 - a) + f->root[k1 * 3 + i] * a;
}
static void view_pt(const FuView* f, double fr, int c, float out[3]) {
    int k0 = (int)floor(fr), k1 = k0 + 1 < f->frames ? k0 + 1 : k0;
    float a = (float)(fr - k0);
    for (int i = 0; i < 3; i++)
        out[i] = f->pts[((size_t)k0 * MFU_KP + c) * 3 + i] * (1 - a) + f->pts[((size_t)k1 * MFU_KP + c) * 3 + i] * a;
}

// The triangulated points (Z up) at a reference second, in RGB MoCap's axes (Y up): X[MFU_KP][3], conf
static void tri_sample(const MocapTri3D* T, double s, float X[MFU_KP][3], float conf[MFU_KP]) {
    memset(conf, 0, sizeof(float) * MFU_KP);
    if (!T || T->frames <= 0) return;
    double fi = (s - T->t0) * T->rate;
    if (fi < -0.5 || fi > T->frames - 0.5) return;
    int i0 = (int)floor(fi);
    if (i0 < 0) i0 = 0;
    int i1 = i0 + 1 < T->frames ? i0 + 1 : i0;
    float a = (float)(fi - i0);
    if (a < 0) a = 0;
    for (int c = 0; c < MFU_KP; c++) {
        const float* p0 = T->pts + ((size_t)i0 * MBD_POINTS + c) * 4;
        const float* p1 = T->pts + ((size_t)i1 * MBD_POINTS + c) * 4;
        const float* p = NULL;
        float z[4];
        if (p0[3] > 0 && p1[3] > 0) {
            for (int k = 0; k < 4; k++) z[k] = p0[k] * (1 - a) + p1[k] * a;
            p = z;
        } else if (p0[3] > 0 && a < 0.5f) p = p0;
        else if (p1[3] > 0 && a >= 0.5f) p = p1;
        if (!p) continue;
        X[c][0] = p[0], X[c][1] = p[2], X[c][2] = -p[1];
        conf[c] = p[3];
    }
}

static float obs_conf(const MfuView* v, int k, int c) {
    if (!v->obs || k < 0 || k >= v->m->frames) return 0;
    return v->obs[((size_t)k * MFU_KP + c) * 3 + 2];
}

static void box_smooth(float* x, int n, int stride, int half) {
    if (half <= 0 || n <= 1) return;
    float* t = malloc(sizeof(float) * (size_t)n);
    if (!t) return;
    for (int i = 0; i < n; i++) {
        double s = 0;
        int c = 0;
        for (int j = i - half; j <= i + half; j++)
            if (j >= 0 && j < n) s += x[(size_t)j * stride], c++;
        t[i] = (float)(s / (c ? c : 1));
    }
    for (int i = 0; i < n; i++) x[(size_t)i * stride] = t[i];
    free(t);
}

// --- The fusion -------------------------------------------------------------------------------------------------------
static int cmp_float(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y;
}

// The stature of the result's rest (the calibration's scale): head top over the feet
static float rest_stature(const MocapRigMotion* m) {
    float lo = FLT_MAX, hi = -FLT_MAX;
    for (int b = 0; b < m->bones; b++) lo = fminf(lo, m->rest[b][1]), hi = fmaxf(hi, m->rest[b][1]);
    int head = bone_index(m, "Head");
    if (head >= 0) {
        float tip = sqrtf(m->tip[head][0] * m->tip[head][0] + m->tip[head][1] * m->tip[head][1] + m->tip[head][2] * m->tip[head][2]);
        hi = fmaxf(hi, m->rest[head][1] + tip);
    }
    float h = hi - lo + 0.03f; // the sole under the ankle-to-toe bones
    return h > 1.0f && h < 2.4f ? h : 1.75f;
}

// The angle's world mapped onto the shared one: the similarity that best lays its points on the triangulated ones
static void view_similarity(FuView* f, const FuView* ref, const MocapTri3D* T, const unsigned char* drop) {
    int n = 0, cap = ref->frames * 12;
    float(*a)[3] = malloc(sizeof(float) * 3 * (size_t)cap);
    float(*b)[3] = malloc(sizeof(float) * 3 * (size_t)cap);
    float* w = malloc(sizeof(float) * (size_t)cap);
    if (!a || !b || !w) goto done;
    for (int k = 0; k < ref->frames; k++) {
        if (drop && f != ref && drop[k]) continue;
        double s = k / (double)ref->v->m->fps;
        double fr = view_frame(f, s);
        if (fr < 0) continue;
        float X[MFU_KP][3], cf[MFU_KP];
        tri_sample(T, s, X, cf);
        for (int c = 5; c <= 16; c++) {
            if (cf[c] < 0.5f || f->coco_bone[c] < 0 || n >= cap) continue;
            view_pt(f, fr, c, a[n]);
            memcpy(b[n], X[c], sizeof b[n]);
            w[n++] = cf[c];
        }
    }
    // two rounds dropping the pairs far off the median
    for (int round = 0; round < 3 && n >= 12; round++) {
        f->S_ok = fit_similarity((const float(*)[3])a, (const float(*)[3])b, w, n, true, f->S_R, &f->S_s, f->S_t);
        if (!f->S_ok || round == 2) break;
        float* r = malloc(sizeof(float) * (size_t)n);
        if (!r) break;
        int m = 0;
        for (int i = 0; i < n; i++) {
            if (w[i] <= 0) continue;
            float y[3];
            fm3_v(f->S_R, a[i], y);
            float d = 0;
            for (int k = 0; k < 3; k++) d += powf(f->S_s * y[k] + f->S_t[k] - b[i][k], 2);
            r[m++] = sqrtf(d);
        }
        float* srt = malloc(sizeof(float) * (size_t)(m ? m : 1));
        if (srt) {
            memcpy(srt, r, sizeof(float) * (size_t)m);
            qsort(srt, (size_t)m, sizeof(float), cmp_float);
            float thr = fmaxf(0.05f, 2.5f * srt[m / 2]);
            int j = 0;
            for (int i = 0; i < n; i++)
                if (w[i] > 0 && r[j++] > thr) w[i] = 0;
            free(srt);
        }
        free(r);
    }
done:
    if (!f->S_ok) { // nothing to lay it on: its own world as is
        float I[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        memcpy(f->S_R, I, sizeof I);
        f->S_s = 1, f->S_t[0] = f->S_t[1] = f->S_t[2] = 0;
    }
    free(a), free(b), free(w);
}

static void map_point(const FuView* f, const float in[3], float out[3]) {
    float y[3];
    fm3_v(f->S_R, in, y);
    for (int k = 0; k < 3; k++) out[k] = f->S_s * y[k] + f->S_t[k];
}

// How well angle f's limbs of part g agree with the triangulated points at reference second s (degrees; < 0: unknown)
static float part_agreement(const FuView* f, double fr, int g, const float X[MFU_KP][3], const float* cf) {
    // the angle's torso laid on the triangulated torso (rotation about the centroids)
    static const int torso[4] = { 5, 6, 11, 12 };
    float a[4][3], b[4][3], w[4];
    int used = 0;
    for (int i = 0; i < 4; i++) {
        int c = torso[i];
        float p[3];
        view_pt(f, fr, c, p);
        map_point(f, p, a[i]);
        memcpy(b[i], X[c], sizeof b[i]);
        w[i] = cf[c] > 0.4f && f->coco_bone[c] >= 0 ? cf[c] : 0;
        used += w[i] > 0;
    }
    if (used < 3) return -1;
    float R[9], sc, t[3];
    if (!fit_similarity((const float(*)[3])a, (const float(*)[3])b, w, 4, false, R, &sc, t)) return -1;
    if (g == G_TORSO) { // the torso: its residual after the fit, as an angle over a 25 cm half width
        double e = 0, W = 0;
        for (int i = 0; i < 4; i++) {
            if (w[i] <= 0) continue;
            float y[3];
            fm3_v(R, a[i], y);
            float d = 0;
            for (int k = 0; k < 3; k++) d += powf(y[k] + t[k] - b[i][k], 2);
            e += w[i] * sqrtf(d), W += w[i];
        }
        return W > 0 ? (float)(atan2(e / W, 0.25) * 57.29578) : -1;
    }
    double e = 0;
    int cnt = 0;
    for (int i = 0; i < 4 && k_group_pairs[g][i][0] >= 0; i++) {
        int c0 = k_group_pairs[g][i][0], c1 = k_group_pairs[g][i][1];
        if (cf[c0] < 0.4f || cf[c1] < 0.4f || f->coco_bone[c0] < 0 || f->coco_bone[c1] < 0) continue;
        float p0[3], p1[3], d[3], dv[3], dt[3];
        view_pt(f, fr, c0, p0), view_pt(f, fr, c1, p1);
        for (int k = 0; k < 3; k++) d[k] = p1[k] - p0[k];
        float y[3];
        fm3_v(f->S_R, d, y);
        fm3_v(R, y, dv);
        for (int k = 0; k < 3; k++) dt[k] = X[c1][k] - X[c0][k];
        float lv = sqrtf(dv[0] * dv[0] + dv[1] * dv[1] + dv[2] * dv[2]), lt = sqrtf(dt[0] * dt[0] + dt[1] * dt[1] + dt[2] * dt[2]);
        if (lv < 1e-4f || lt < 1e-4f) continue;
        float cs = (dv[0] * dt[0] + dv[1] * dt[1] + dv[2] * dt[2]) / (lv * lt);
        if (cs > 1) cs = 1;
        if (cs < -1) cs = -1;
        e += acos(cs) * 57.29578, cnt++;
    }
    return cnt ? (float)(e / cnt) : -1;
}

bool mfu_motion_copy(MocapRigMotion* dst, const MocapRigMotion* src) {
    *dst = *src;
    size_t n = (size_t)src->frames * src->bones * 16;
    dst->world = malloc(sizeof(float) * (n ? n : 1));
    if (!dst->world) return false;
    memcpy(dst->world, src->world, sizeof(float) * n);
    return true;
}

void mfu_motion_transform(MocapRigMotion* m, const float R[9], const float t[3]) {
    for (int k = 0; k < m->frames; k++)
        for (int b = 0; b < m->bones; b++) {
            float* W = m->world + ((size_t)k * m->bones + b) * 16;
            float A[9] = { W[0], W[1], W[2], W[4], W[5], W[6], W[8], W[9], W[10] }, B[9], p[3] = { W[3], W[7], W[11] }, q[3];
            fm3_mul(R, A, B);
            fm3_v(R, p, q);
            W[0] = B[0], W[1] = B[1], W[2] = B[2], W[4] = B[3], W[5] = B[4], W[6] = B[5], W[8] = B[6], W[9] = B[7], W[10] = B[8];
            W[3] = q[0] + t[0], W[7] = q[1] + t[1], W[11] = q[2] + t[2];
        }
}

static void write_bone(MocapRigMotion* m, int k, int b, const float A[9], const float p[3]) {
    float* W = m->world + ((size_t)k * m->bones + b) * 16;
    float R[9];
    fm3_mult(A, m->display[b], R); // the frame's rotation = axes x display^T
    W[0] = R[0], W[1] = R[1], W[2] = R[2], W[3] = p[0];
    W[4] = R[3], W[5] = R[4], W[6] = R[5], W[7] = p[1];
    W[8] = R[6], W[9] = R[7], W[10] = R[8], W[11] = p[2];
    W[12] = W[13] = W[14] = 0, W[15] = 1;
}

// The 3D direction from bone b's head that bone b's child should take (the swing turning A so its axis to the child
// points at dir): updates q[b] so that the FK lays the child on dir
static void aim_bone(const MocapRigMotion* m, const float* A, const float* P, int b, int child, const float dir[3], float* q) {
    float cur[3];
    for (int k = 0; k < 3; k++) cur[k] = P[child * 3 + k] - P[b * 3 + k];
    float lc = sqrtf(cur[0] * cur[0] + cur[1] * cur[1] + cur[2] * cur[2]), ld = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    if (lc < 1e-5f || ld < 1e-5f) return;
    float u[3] = { cur[0] / lc, cur[1] / lc, cur[2] / lc }, v[3] = { dir[0] / ld, dir[1] / ld, dir[2] / ld };
    float ax[3] = { u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0] };
    float s = sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]), c = u[0] * v[0] + u[1] * v[1] + u[2] * v[2];
    float th = atan2f(s, c);
    if (th < 1e-4f || s < 1e-6f) return;
    float w[3] = { ax[0] / s * th, ax[1] / s * th, ax[2] / s * th }, D[9];
    fm3_from_rotvec(w, D);
    // new A_b = D A_b; q_b = (A_par Lr_b)^T A_b'
    float Ab[9], Lr[9], AL[9], Q[9];
    fm3_mul(D, A + b * 9, Ab);
    rest_local(m, b, Lr);
    fm3_mul(A + m->parents[b] * 9, Lr, AL);
    fm3_tmul(AL, Ab, Q);
    fquat_from_m3(Q, q + b * 4);
    (void)P;
}

// --- The delay refined by the geometry ------------------------------------------------------------------------------------
// The 2D of an angle at a fractional frame (both frames seen: interpolated)
static bool obs_at(const MfuView* v, double fr, int c, double* u, double* w) {
    if (fr < 0 || fr > v->m->frames - 1) return false;
    int k0 = (int)floor(fr), k1 = k0 + 1 < v->m->frames ? k0 + 1 : k0;
    const float* a = v->obs + ((size_t)k0 * MFU_KP + c) * 3;
    const float* b = v->obs + ((size_t)k1 * MFU_KP + c) * 3;
    if (a[2] < 0.5f || b[2] < 0.5f) return false;
    double t = fr - k0;
    *u = a[0] * (1 - t) + b[0] * t, *w = a[1] * (1 - t) + b[1] * t;
    return true;
}

// The shift (seconds) of angle b's delay that minimizes the epipolar distance of its 2D to the reference's under the
// calibrated cameras (a robust mean of the Sampson distance over the body's points), within +-0.3 s
static double refine_offset(const MfuView* a, const MfuView* b, const MocapCamCalib* ca, const MocapCamCalib* cb, const unsigned char* drop) {
    if (!ca->ok || !cb->ok || ca->moving || cb->moving) return 0;
    // F = Kb^-T [t]x R Ka^-1 with R, t the reference's camera to b's
    double R[9], t[3], E[9], F[9];
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) R[r * 3 + c] = cb->R[r * 3] * ca->R[c * 3] + cb->R[r * 3 + 1] * ca->R[c * 3 + 1] + cb->R[r * 3 + 2] * ca->R[c * 3 + 2];
    for (int r = 0; r < 3; r++) t[r] = cb->t[r] - (R[r * 3] * ca->t[0] + R[r * 3 + 1] * ca->t[1] + R[r * 3 + 2] * ca->t[2]);
    double tx[9] = { 0, -t[2], t[1], t[2], 0, -t[0], -t[1], t[0], 0 };
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) E[r * 3 + c] = tx[r * 3] * R[c] + tx[r * 3 + 1] * R[3 + c] + tx[r * 3 + 2] * R[6 + c];
    double Ka[9] = { 1 / ca->f, 0, -ca->cx / ca->f, 0, 1 / ca->f, -ca->cy / ca->f, 0, 0, 1 }; // Ka^-1
    double Kb[9] = { 1 / cb->f, 0, -cb->cx / cb->f, 0, 1 / cb->f, -cb->cy / cb->f, 0, 0, 1 }; // Kb^-1
    double T[9];
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) T[r * 3 + c] = E[r * 3] * Ka[c] + E[r * 3 + 1] * Ka[3 + c] + E[r * 3 + 2] * Ka[6 + c];
    for (int r = 0; r < 3; r++) // Kb^-T T
        for (int c = 0; c < 3; c++) F[r * 3 + c] = Kb[r] * T[c] + Kb[3 + r] * T[3 + c] + Kb[6 + r] * T[6 + c];
    const double range = 0.3, step = 1.0 / 240.0;
    int ns = (int)(2 * range / step) + 1;
    double best = 1e30, cost[512];
    int bi = -1;
    for (int si = 0; si < ns && si < 512; si++) {
        double d = -range + si * step, sum = 0;
        int cnt = 0;
        for (int k = 0; k < a->m->frames; k += 2) {
            if (drop && drop[k]) continue;
            double s = k / (double)a->m->fps;
            double fr = (s - (b->offset + d)) * b->m->fps;
            for (int c = 0; c < 17; c++) {
                double u0, v0, u1, v1;
                if (!obs_at(a, k, c, &u0, &v0) || !obs_at(b, fr, c, &u1, &v1)) continue;
                double x0[3] = { u0, v0, 1 }, x1[3] = { u1, v1, 1 }, Fx[3], Ftx[3];
                for (int r = 0; r < 3; r++) Fx[r] = F[r * 3] * x0[0] + F[r * 3 + 1] * x0[1] + F[r * 3 + 2];
                for (int r = 0; r < 3; r++) Ftx[r] = F[r] * x1[0] + F[3 + r] * x1[1] + F[6 + r];
                double e = x1[0] * Fx[0] + x1[1] * Fx[1] + Fx[2];
                double den = Fx[0] * Fx[0] + Fx[1] * Fx[1] + Ftx[0] * Ftx[0] + Ftx[1] * Ftx[1];
                if (den <= 0) continue;
                double dist = sqrt(e * e / den);
                sum += dist < 20 ? dist : 20, cnt++;
            }
        }
        cost[si] = cnt > 50 ? sum / cnt : 1e30;
        if (cost[si] < best) best = cost[si], bi = si;
    }
    if (bi <= 0 || bi >= ns - 1 || best >= 1e29) return 0;
    double c0 = cost[bi - 1], c1 = cost[bi], c2 = cost[bi + 1], den = c0 - 2 * c1 + c2;
    double frac = den > 1e-12 ? 0.5 * (c0 - c2) / den : 0;
    if (getenv("TLENDER_MFU_SYNC_DEBUG"))
        printf("    sincronia pela geometria: %+.4f s (%.2f px; sem mexer %.2f px)\n", -range + (bi + frac) * step, c1, cost[ns / 2]);
    return -range + (bi + frac) * step;
}

bool mfu_fuse(const MfuView* views, int n, const MfuOptions* optp, MocapRigMotion* out, MfuReport* rep, MocapCamCalib* cams_out) {
    double t_start = tl_time_seconds();
    MfuReport dummy;
    if (!rep) rep = &dummy;
    memset(rep, 0, sizeof *rep);
    memset(out, 0, sizeof *out);
    MfuOptions opt;
    if (optp) opt = *optp;
    else mfu_default_options(&opt);
    if (n < 2 || n > MFU_MAX_VIEWS) {
        snprintf(rep->message, sizeof rep->message, "%s", TR("A fusão precisa de 2 a 8 ângulos."));
        return false;
    }
    for (int i = 0; i < n; i++)
        if (!views[i].m || !views[i].m->world || views[i].m->frames < 2 || !views[i].obs || views[i].width <= 0) {
            snprintf(rep->message, sizeof rep->message, TR("O ângulo %d não tem o resultado ou os pontos 2D."), i + 1);
            return false;
        }
    rep->views = n;
    MfuView vloc[MFU_MAX_VIEWS]; // the offsets may be refined by the geometry
    memcpy(vloc, views, sizeof(MfuView) * (size_t)n);
    views = vloc;
    const MocapRigMotion* M0 = views[0].m;
    FuView fv[MFU_MAX_VIEWS];
    memset(fv, 0, sizeof fv);
    bool ok = true;
    for (int i = 0; i < n && ok; i++) ok = fu_view_init(&fv[i], &views[i]);
    // 2.-3. the cameras by the actor and the triangulation
    MocapView mv[MFU_MAX_VIEWS];
    float* kp[MFU_MAX_VIEWS] = { 0 };
    memset(mv, 0, sizeof mv);
    for (int i = 0; i < n && ok; i++) {
        const MfuView* v = &views[i];
        kp[i] = calloc((size_t)v->m->frames * MBD_POINTS * 3, sizeof(float));
        if (!kp[i]) {
            ok = false;
            break;
        }
        for (int k = 0; k < v->m->frames; k++) {
            bool dropped = false;
            if (opt.drop && i > 0) { // leave-out: this angle's 2D off where the reference's frame says so
                int rk = (int)floor((k / (double)v->m->fps + v->offset) * M0->fps + 0.5);
                dropped = rk >= 0 && rk < M0->frames && opt.drop[rk];
            }
            if (dropped) continue;
            memcpy(kp[i] + (size_t)k * MBD_POINTS * 3, v->obs + (size_t)k * MFU_KP * 3, sizeof(float) * MFU_KP * 3);
        }
        snprintf(mv[i].name, sizeof mv[i].name, "%d", i + 1);
        mv[i].width = v->width, mv[i].height = v->height, mv[i].frames = v->m->frames;
        mv[i].fps = v->m->fps;
        mv[i].sync_offset = v->offset, mv[i].sync_scale = 1.0;
        mv[i].kp = kp[i];
    }
    MocapCamCalib cams[MFU_MAX_VIEWS];
    memset(cams, 0, sizeof cams);
    MocapCalibReport crep;
    memset(&crep, 0, sizeof crep);
    MocapTri3D tri;
    memset(&tri, 0, sizeof tri);
    if (ok) {
        MocapCalibSettings cs;
        mocap_calib_settings_default(&cs);
        cs.actor_height = rest_stature(M0);
        cs.scene_tracking = false;
        bool known = true;
        for (int i = 0; i < n; i++) known = known && views[i].focal > 0;
        if (known) {
            cs.known_focal = true;
            for (int i = 0; i < n; i++) cams[i].f = views[i].focal;
        }
        if (opt.cams) { // given: fixed cameras (no arrays to own), copied
            for (int i = 0; i < n; i++) cams[i] = opt.cams[i], cams[i].Rf = cams[i].tf = NULL, cams[i].valid = cams[i].mirror = NULL;
            crep.rms_px = opt.cams[0].rms_px;
        } else {
            ok = mocap_calibrate(mv, n, &cs, cams, &crep);
            if (!ok) snprintf(rep->message, sizeof rep->message, TR("Não deu para calibrar as câmeras pelo ator: %s"), crep.message);
        }
    }
    // the delays refined by the geometry: the shift that best puts each angle's 2D on the epipolar lines of the
    // reference's, then the cameras again with it
    if (ok && opt.refine_sync && !opt.cams) {
        bool moved = false;
        for (int i = 1; i < n; i++) {
            double d = refine_offset(&views[0], &views[i], &cams[0], &cams[i], opt.drop);
            rep->sync_shift[i] = (float)d;
            if (fabs(d) > 0.25 / M0->fps) vloc[i].offset += d, mv[i].sync_offset = vloc[i].offset, moved = true;
        }
        if (moved) {
            MocapCamCalib again[MFU_MAX_VIEWS];
            memset(again, 0, sizeof again);
            MocapCalibReport r2;
            memset(&r2, 0, sizeof r2);
            MocapCalibSettings cs;
            mocap_calib_settings_default(&cs);
            cs.actor_height = rest_stature(M0);
            cs.scene_tracking = false;
            if (mocap_calibrate(mv, n, &cs, again, &r2)) {
                for (int i = 0; i < n; i++) mocap_cam_calib_free(&cams[i]), cams[i] = again[i];
                crep = r2;
            } else
                for (int i = 0; i < n; i++) mocap_cam_calib_free(&again[i]);
        }
    }
    for (int i = 0; i < n; i++) rep->offset[i] = views[i].offset;
    rep->calib_px = crep.rms_px;
    for (int i = 0; i < n; i++) rep->focal[i] = (float)cams[i].f;
    if (ok) {
        MocapTriSettings ts;
        mocap_tri_settings_default(&ts);
        // the angles are separate models' 2D (a detector's joints drift a few pixels between views): 30 px at 1000 px
        // instead of 12 keeps the points that agree that well (real take: 240 -> 884 of 905 frames laid, 72.9 -> 71.0 mm)
        ts.ransac_px = 30.0f;
        if (getenv("TLENDER_MFU_RANSAC")) ts.ransac_px = (float)atof(getenv("TLENDER_MFU_RANSAC"));
        ok = mocap_triangulate(mv, cams, n, &ts, &tri);
        if (!ok) snprintf(rep->message, sizeof rep->message, "%s", TR("Os ângulos não se cruzam no tempo (sincronia?)."));
    }
    int F = M0->frames, B = M0->bones;
    float* w = NULL;  // F * n * G_COUNT
    float* moves = NULL;
    unsigned char* own = NULL;
    float* q = NULL;
    float* A = NULL;
    float* P = NULL;
    float* base_root = NULL;
    float* base_axes = NULL;
    if (ok) {
        for (int i = 0; i < n; i++) view_similarity(&fv[i], &fv[0], &tri, opt.drop);
        for (int i = 0; i < n; i++) rep->scale[i] = fv[i].S_s;
        w = calloc((size_t)F * n * G_COUNT, sizeof(float));
        moves = calloc((size_t)F * 6, sizeof(float));
        own = calloc((size_t)F, 1);
        q = malloc(sizeof(float) * (size_t)F * B * 4);
        A = malloc(sizeof(float) * (size_t)B * 9);
        P = malloc(sizeof(float) * (size_t)B * 3);
        base_root = malloc(sizeof(float) * (size_t)F * 3);
        base_axes = malloc(sizeof(float) * (size_t)F * 9);
        ok = w && moves && own && q && A && P && base_root && base_axes && mfu_motion_copy(out, M0);
        if (!ok) snprintf(rep->message, sizeof rep->message, "%s", TR("Sem memória."));
    }
    if (ok) {
        // 4. the parts' weights
        for (int k = 0; k < F; k++) {
            double s = k / (double)M0->fps;
            float X[MFU_KP][3], cf[MFU_KP];
            tri_sample(&tri, s, X, cf);
            if (opt.drop && opt.drop[k]) memset(cf, 0, sizeof cf);
            for (int i = 0; i < n; i++) {
                double fr = view_frame(&fv[i], s);
                if (fr < 0 || (opt.drop && i > 0 && opt.drop[k])) continue;
                int ki = (int)floor(fr + 0.5);
                for (int g = 0; g < G_COUNT; g++) {
                    float vis = 0;
                    int cnt = 0;
                    for (int j = 0; j < 8 && k_group_pts[g][j] >= 0; j++) vis += obs_conf(&views[i], ki, k_group_pts[g][j]), cnt++;
                    vis = cnt ? vis / cnt : 0;
                    float wt;
                    switch (opt.pose) {
                    case MFU_POSE_REF: wt = i == 0 ? 1.0f : 0.0f; break;
                    case MFU_POSE_MEAN: wt = 1.0f; break;
                    case MFU_POSE_VIS: wt = vis * vis + 1e-3f; break;
                    default: {
                        float e = part_agreement(&fv[i], fr, g, (const float(*)[3])X, cf);
                        float ag = e < 0 ? 0.5f : expf(-(e / opt.agree_deg) * (e / opt.agree_deg));
                        wt = opt.pose == MFU_POSE_AGREE ? ag + 1e-3f : (vis * vis + 1e-3f) * (ag + 0.05f);
                    } break;
                    }
                    w[((size_t)k * n + i) * G_COUNT + g] = wt;
                }
            }
        }
        int half = (int)(opt.weight_smooth_s * M0->fps * 0.5f + 0.5f);
        for (int i = 0; i < n; i++)
            for (int g = 0; g < G_COUNT; g++) box_smooth(w + (size_t)i * G_COUNT + g, F, n * G_COUNT, half);
        double share[MFU_MAX_VIEWS] = { 0 }, total = 0;
        for (int k = 0; k < F; k++)
            for (int g = 0; g < G_COUNT; g++) {
                double sum = 0;
                for (int i = 0; i < n; i++) {
                    // an angle without that frame weighs nothing (the smoothing spread it)
                    if (view_frame(&fv[i], k / (double)M0->fps) < 0) w[((size_t)k * n + i) * G_COUNT + g] = 0;
                    sum += w[((size_t)k * n + i) * G_COUNT + g];
                }
                for (int i = 0; i < n; i++) {
                    float* x = &w[((size_t)k * n + i) * G_COUNT + g];
                    *x = sum > 1e-9 ? (float)(*x / sum) : (i == 0 ? 1.0f : 0.0f);
                    share[i] += *x, total += *x;
                }
            }
        for (int i = 0; i < n; i++) rep->weight[i] = total > 0 ? (float)(share[i] / total) : 0;
        // the pose and the base placement (the angles' own, mapped into the shared world)
        for (int k = 0; k < F; k++) {
            double s = k / (double)M0->fps;
            float* qk = q + (size_t)k * B * 4;
            const float* wk = w + (size_t)k * n * G_COUNT;
            float rootq[4] = { 0, 0, 0, 0 }, rp[3] = { 0, 0, 0 }, rw = 0, ref_rootq[4];
            { // the reference's root axes in the shared world: the hemisphere of the blend
                float qr[4], Ar[9], As[9];
                view_q(&fv[0], (double)k, 0, qr);
                fm3_from_quat(qr, Ar);
                fm3_mul(fv[0].S_R, Ar, As);
                fquat_from_m3(As, ref_rootq);
            }
            for (int b = 0; b < B; b++) {
                float acc[4] = { 0, 0, 0, 0 }, refq[4];
                int g = fv[0].group[b];
                view_q(&fv[0], (double)k, b, refq);
                for (int i = 0; i < n; i++) {
                    float wi = wk[i * G_COUNT + g];
                    if (wi <= 0) continue;
                    double fr = view_frame(&fv[i], s);
                    if (fr < 0) continue;
                    int bi = b < fv[i].bones && !strcmp(fv[i].v->m->names[b], M0->names[b]) ? b : bone_index(fv[i].v->m, M0->names[b]);
                    if (bi < 0) continue;
                    float qi[4];
                    view_q(&fv[i], fr, bi, qi);
                    if (b == 0) { // the root's world axes into the shared world
                        float Ai[9], As[9];
                        fm3_from_quat(qi, Ai);
                        fm3_mul(fv[i].S_R, Ai, As);
                        fquat_from_m3(As, qi);
                        float r[3], rs[3];
                        view_root(&fv[i], fr, r);
                        map_point(&fv[i], r, rs);
                        for (int c = 0; c < 3; c++) rp[c] += wi * rs[c];
                        rw += wi;
                    }
                    float sg = quat_dot(qi, b == 0 ? ref_rootq : refq) < 0 ? -1.0f : 1.0f;
                    for (int c = 0; c < 4; c++) acc[c] += wi * sg * qi[c];
                }
                quat_norm(acc);
                memcpy(qk + b * 4, acc, sizeof acc);
                if (b == 0) memcpy(rootq, acc, sizeof rootq);
            }
            for (int c = 0; c < 3; c++) base_root[k * 3 + c] = rw > 0 ? rp[c] / rw : 0;
            fm3_from_quat(rootq, base_axes + k * 9);
        }
        // 5. the place: the body laid on the triangulated points (a move about its root). Two passes: the first lays the
        // bones' heads on the points and learns where each 2D point sits on its bone (a detector's hip or ear is not the
        // skeleton's joint: a fixed offset in the bone's axes, the median over the frames), the second lays those markers
        // (the face's points on the head too) on the points.
        float off[MFU_KP][3];
        bool has_off[MFU_KP];
        memset(off, 0, sizeof off);
        memset(has_off, 0, sizeof has_off);
        int face_bone = bone_index(M0, "Head");
        const char* env_min = getenv("TLENDER_MFU_MIN_POINTS");
        int min_points = env_min ? atoi(env_min) : opt.min_points;
        bool use_markers = getenv("TLENDER_MFU_MARKERS") ? atoi(getenv("TLENDER_MFU_MARKERS")) != 0 : opt.markers;
        for (int pass = 0; pass < (use_markers ? 2 : 1); pass++) {
            int cap_obs = F;
            float* samples = pass == 0 && use_markers ? malloc(sizeof(float) * (size_t)cap_obs * MFU_KP * 3) : NULL;
            int* ns = calloc(MFU_KP, sizeof(int));
            memset(own, 0, (size_t)F);
            rep->tri_frames = 0;
            for (int k = 0; k < F; k++) {
                if (opt.drop && opt.drop[k]) continue;
                double s = k / (double)M0->fps;
                float X[MFU_KP][3], cf[MFU_KP];
                tri_sample(&tri, s, X, cf);
                fk(M0, base_axes + k * 9, base_root + k * 3, q + (size_t)k * B * 4, A, P);
                float a[MFU_KP][3], b[MFU_KP][3], wt[MFU_KP];
                int m = 0, body = 0;
                for (int c = 0; c <= 16; c++) {
                    int bb = c <= 4 ? (pass == 1 && has_off[c] ? face_bone : -1) : fv[0].coco_bone[c];
                    if (bb < 0 || cf[c] < 0.4f) continue;
                    float mk[3];
                    fm3_v(A + bb * 9, off[c], mk);
                    for (int d = 0; d < 3; d++) a[m][d] = P[bb * 3 + d] + mk[d] - P[d], b[m][d] = X[c][d] - P[d];
                    wt[m++] = cf[c] * (c <= 4 ? 0.5f : 1.0f);
                    body += c > 4;
                }
                if (getenv("TLENDER_MFU_DEBUG") && k % 60 == 0 && pass == 0) {
                    printf("    quadro %d:", k);
                    for (int c = 0; c <= 16; c++) printf(" %.2f", cf[c]);
                    printf("\n");
                }
                if (body < (pass == 1 ? min_points : 6) || m < 4) continue;
                float R[9], sc, t[3];
                if (!fit_similarity((const float(*)[3])a, (const float(*)[3])b, wt, m, false, R, &sc, t)) continue;
                frotvec_from_m3(R, moves + k * 6);
                memcpy(moves + k * 6 + 3, t, sizeof t); // about the root: X' = R (X - root) + root + t
                own[k] = 1;
                rep->tri_frames++;
                if (samples) { // where each point sits in its bone's axes once the body is laid on the points
                    float Rm[9], A0[9], p0[3];
                    fm3_from_rotvec(moves + k * 6, Rm);
                    fm3_mul(Rm, base_axes + k * 9, A0);
                    for (int d = 0; d < 3; d++) p0[d] = base_root[k * 3 + d] + t[d];
                    fk(M0, A0, p0, q + (size_t)k * B * 4, A, P);
                    for (int c = 0; c <= 16; c++) {
                        int bb = c <= 4 ? face_bone : fv[0].coco_bone[c];
                        if (bb < 0 || cf[c] < 0.6f || ns[c] >= cap_obs) continue;
                        float d[3] = { X[c][0] - P[bb * 3], X[c][1] - P[bb * 3 + 1], X[c][2] - P[bb * 3 + 2] }, o[3];
                        fm3_tv(A + bb * 9, d, o);
                        memcpy(samples + ((size_t)c * cap_obs + ns[c]++) * 3, o, sizeof o);
                    }
                }
            }
            if (samples) {
                float* tmp = malloc(sizeof(float) * (size_t)cap_obs);
                for (int c = 0; tmp && c <= 16; c++) {
                    if (ns[c] < 20) continue;
                    for (int d = 0; d < 3; d++) {
                        for (int i = 0; i < ns[c]; i++) tmp[i] = samples[((size_t)c * cap_obs + i) * 3 + d];
                        qsort(tmp, (size_t)ns[c], sizeof(float), cmp_float);
                        off[c][d] = tmp[ns[c] / 2];
                    }
                    float l = sqrtf(off[c][0] * off[c][0] + off[c][1] * off[c][1] + off[c][2] * off[c][2]);
                    has_off[c] = l < 0.25f; // more than 25 cm off its bone is not that point
                    if (!has_off[c]) off[c][0] = off[c][1] = off[c][2] = 0;
                }
                free(tmp);
                if (getenv("TLENDER_MFU_DEBUG"))
                    for (int c = 0; c <= 16; c++)
                        if (has_off[c]) printf("    marcador %d: (%.3f %.3f %.3f) m, %d quadros\n", c, off[c][0], off[c][1], off[c][2], ns[c]);
            }
            free(samples), free(ns);
        }
        // smoothed over the own moves; a frame far from any own move fades back to the base placement over 1 s
        float sigma = fmaxf(opt.move_smooth_s * 0.5f * M0->fps, 0.5f);
        int reach = (int)ceilf(3 * sigma);
        float* sm = malloc(sizeof(float) * (size_t)F * 6);
        int* near = malloc(sizeof(int) * (size_t)F);
        if (sm && near) {
            int last = -1;
            for (int k = 0; k < F; k++) {
                if (own[k]) last = k;
                near[k] = last;
            }
            last = -1;
            for (int k = F - 1; k >= 0; k--) {
                if (own[k]) last = k;
                if (last >= 0 && (near[k] < 0 || last - k < k - near[k])) near[k] = last;
            }
            for (int k = 0; k < F; k++) {
                double acc[6] = { 0 }, W = 0;
                for (int j = k - reach; j <= k + reach; j++) {
                    if (j < 0 || j >= F || !own[j]) continue;
                    double g = exp(-0.5 * (j - k) * (j - k) / (sigma * sigma));
                    for (int c = 0; c < 6; c++) acc[c] += g * moves[j * 6 + c];
                    W += g;
                }
                if (W > 1e-3) {
                    for (int c = 0; c < 6; c++) sm[k * 6 + c] = (float)(acc[c] / W);
                } else if (near[k] >= 0) {
                    float fade = 1.0f - fabsf((float)(k - near[k])) / M0->fps;
                    if (fade < 0) fade = 0;
                    for (int c = 0; c < 6; c++) sm[k * 6 + c] = moves[near[k] * 6 + c] * fade;
                } else memset(sm + k * 6, 0, sizeof(float) * 6);
            }
            memcpy(moves, sm, sizeof(float) * (size_t)F * 6);
        }
        free(sm), free(near);
        // the result: the moved root, the pose (optionally the limbs aimed at the triangulated points)
        static const int8_t aims[8][2] = { { 5, 7 }, { 7, 9 }, { 6, 8 }, { 8, 10 }, { 11, 13 }, { 13, 15 }, { 12, 14 }, { 14, 16 } };
        for (int k = 0; k < F; k++) {
            float Rm[9], A0[9], p0[3];
            fm3_from_rotvec(moves + k * 6, Rm);
            fm3_mul(Rm, base_axes + k * 9, A0);
            for (int c = 0; c < 3; c++) p0[c] = base_root[k * 3 + c] + moves[k * 6 + 3 + c];
            float* qk = q + (size_t)k * B * 4;
            fk(M0, A0, p0, qk, A, P);
            if ((getenv("TLENDER_MFU_AIM") ? atoi(getenv("TLENDER_MFU_AIM")) != 0 : opt.aim_limbs) && !(opt.drop && opt.drop[k])) {
                float X[MFU_KP][3], cf[MFU_KP];
                tri_sample(&tri, k / (double)M0->fps, X, cf);
                for (int i = 0; i < 8; i++) {
                    int c0 = aims[i][0], c1 = aims[i][1], b0 = fv[0].coco_bone[c0], b1 = fv[0].coco_bone[c1];
                    if (b0 < 0 || b1 < 0 || cf[c0] < 0.6f || cf[c1] < 0.6f) continue;
                    float d[3] = { X[c1][0] - X[c0][0], X[c1][1] - X[c0][1], X[c1][2] - X[c0][2] };
                    aim_bone(M0, A, P, b0, b1, d, qk);
                    fk(M0, A0, p0, qk, A, P);
                }
            }
            for (int b = 0; b < B; b++) write_bone(out, k, b, A + b * 9, P + b * 3);
        }
    }
    snprintf(out->model, sizeof out->model, "%s", M0->model);
    if (ok) {
        snprintf(rep->message, sizeof rep->message, TR("%d ângulos fundidos: câmeras a %.1f px, corpo triangulado em %d de %d quadros."), n,
                 (double)rep->calib_px, rep->tri_frames, F);
        snprintf(out->kind, sizeof out->kind, "%.40s_fused", M0->kind);
    } else mocap_rig_motion_free(out);
    rep->frames = F;
    free(w), free(moves), free(own), free(q), free(A), free(P), free(base_root), free(base_axes);
    mocap_tri_free(&tri);
    for (int i = 0; i < n; i++) {
        free(kp[i]);
        fu_view_free(&fv[i]);
        if (cams_out && ok) cams_out[i] = cams[i];
        else mocap_cam_calib_free(&cams[i]);
    }
    rep->seconds = tl_time_seconds() - t_start;
    return ok;
}

// --- The pose distance (people across angles) ----------------------------------------------------------------------------
float mfu_pose_distance(const MocapRigMotion* a, const MocapRigMotion* b, double offset) {
    MfuView va = { a, NULL, 1, 1, 0, 0 }, vb = { b, NULL, 1, 1, offset, 0 };
    FuView fa, fb;
    if (!fu_view_init(&fa, &va) || !fu_view_init(&fb, &vb)) {
        fu_view_free(&fa), fu_view_free(&fb);
        return 180.0f;
    }
    static const char* const body[] = { "Spine", "Spine1", "Spine2", "Neck", "Head", "LeftArm", "LeftForeArm", "RightArm", "RightForeArm",
                                        "LeftUpLeg", "LeftLeg", "RightUpLeg", "RightLeg" };
    int ia[13], ib[13];
    for (int j = 0; j < 13; j++) ia[j] = bone_index(a, body[j]), ib[j] = bone_index(b, body[j]);
    double sum = 0;
    int cnt = 0;
    for (int k = 0; k < a->frames; k += 2) {
        double fr = view_frame(&fb, k / (double)a->fps);
        if (fr < 0) continue;
        for (int j = 0; j < 13; j++) {
            if (ia[j] <= 0 || ib[j] <= 0) continue;
            float qa[4], qb[4];
            view_q(&fa, k, ia[j], qa);
            view_q(&fb, fr, ib[j], qb);
            sum += quat_angle_deg(qa, qb), cnt++;
        }
    }
    fu_view_free(&fa), fu_view_free(&fb);
    return cnt >= 13 * 10 ? (float)(sum / cnt) : 180.0f;
}

bool mfu_apply_fit(const char* project, const char* kind, MocapRigMotion* m, float hfov_deg, bool compute, char* err, size_t cap) {
    MefFit f;
    memset(&f, 0, sizeof f);
    bool ok = mef_load(project, kind, &f, err, cap);
    if (!ok && compute) {
        float* pts = malloc(sizeof(float) * (size_t)m->frames * MEF_POINTS * 3);
        int w = 0, h = 0;
        char used[16];
        float* obs = pts && mef_points_from_rig(m, pts) ? mef_project_2d(project, MEF_2D_AUTO, m->frames, &w, &h, used, NULL, NULL, err, cap) : NULL;
        MefCamera lens;
        ok = obs && mef_project_lens(project, w, h, hfov_deg, &lens) && mef_fit(pts, obs, m->frames, m->fps, &lens, 0.6f, &f, err, cap);
        free(pts), free(obs);
    }
    if (ok && f.frames == m->frames) mef_apply(m, &f);
    else ok = false;
    mef_fit_free(&f);
    return ok;
}

// --- The project's 2D --------------------------------------------------------------------------------------------------
static char* read_text(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* t = n > 0 && n < (64l << 20) ? (char*)malloc((size_t)n + 1) : NULL;
    if (t && fread(t, 1, (size_t)n, f) == (size_t)n) {
        t[n] = 0;
        *len = (size_t)n;
    } else {
        free(t);
        t = NULL;
    }
    fclose(f);
    return t;
}

static void project_size(const char* project, int* w, int* h) {
    char p[2048];
    snprintf(p, sizeof p, "%s/project.json", project);
    size_t len = 0;
    char* text = read_text(p, &len);
    *w = *h = 0;
    if (!text) return;
    JsonDoc d;
    char err[64];
    if (json_parse(text, len, &d, err, sizeof err)) {
        *w = json_get_int(&d.root, "width", 0), *h = json_get_int(&d.root, "height", 0);
        json_free(&d);
    }
    free(text);
}

float* mfu_view_load_2d(const char* project, int frames, int* width, int* height, char* err, size_t cap) {
    if (cap) err[0] = 0;
    int w = 0, h = 0;
    project_size(project, &w, &h);
    char p[2048];
    snprintf(p, sizeof p, "%s/tlender_points.npz", project);
    TlNpz z;
    if (!npz_read_file(p, &z, err, cap)) return NULL;
    const TlNpy* P = npz_get(&z, "points");
    float* obs = NULL;
    if (P && P->ndim == 3 && P->shape[0] == frames && P->shape[1] >= MFU_KP && P->shape[2] == 3 && w > 0 && h > 0) {
        obs = calloc((size_t)frames * MFU_KP * 3, sizeof(float));
        int np = (int)P->shape[1];
        for (int k = 0; obs && k < frames; k++) {
            float kp[MFU_KP * 3];
            memcpy(kp, P->data + (size_t)k * np * 3, sizeof kp);
            for (int i = 0; i < MFU_KP; i++) kp[i * 3 + 2] = fminf(1.0f, kp[i * 3 + 2] / 0.75f); // Sapiens2's scores (the fit's scale)
            uint8_t seen[23];
            mocap_presence_points(kp, w, h, seen);
            float* o = obs + (size_t)k * MFU_KP * 3;
            for (int i = 0; i < MFU_KP; i++)
                if (seen[i] && mocap_presence_in_frame(kp[i * 3], kp[i * 3 + 1], w, h)) memcpy(o + i * 3, kp + i * 3, sizeof(float) * 3);
        }
    } else
        snprintf(err, cap, TR("%s não tem os pontos 2D do corpo (só o ExMR guarda)."), p);
    npz_free(&z);
    if (obs) *width = w, *height = h;
    return obs;
}

// --- The sync ----------------------------------------------------------------------------------------------------------
bool mfu_sync(const MfuSyncView* v, int n, double* offsets, float* conf, int* method, char* msg, size_t cap) {
    if (cap) msg[0] = 0;
    if (n < 2 || n > MOCAP_SYNC_MAX_SOURCES) return false;
    MocapSource src[MOCAP_SYNC_MAX_SOURCES];
    MocapSyncInput in[MOCAP_SYNC_MAX_SOURCES];
    float* pts[MOCAP_SYNC_MAX_SOURCES] = { 0 };
    float* pcf[MOCAP_SYNC_MAX_SOURCES] = { 0 };
    float* audio[MOCAP_SYNC_MAX_SOURCES] = { 0 };
    float* luma[MOCAP_SYNC_MAX_SOURCES] = { 0 };
    memset(src, 0, sizeof src);
    memset(in, 0, sizeof in);
    for (int i = 0; i < n; i++) {
        src[i].frame_count = v[i].frames, src[i].fps_nominal = v[i].fps, src[i].sync_scale = 1;
        in[i].src = &src[i];
        pts[i] = malloc(sizeof(float) * (size_t)v[i].frames * MFU_KP * 2);
        pcf[i] = malloc(sizeof(float) * (size_t)v[i].frames * MFU_KP);
        if (pts[i] && pcf[i] && v[i].obs) {
            for (int k = 0; k < v[i].frames * MFU_KP; k++) {
                pts[i][k * 2] = v[i].obs[k * 3], pts[i][k * 2 + 1] = v[i].obs[k * 3 + 1];
                pcf[i][k] = v[i].obs[k * 3 + 2];
            }
            in[i].points = pts[i], in[i].point_conf = pcf[i], in[i].point_count = MFU_KP;
        }
        if (v[i].audio_path && v[i].audio_path[0]) {
            int64_t frames = 0;
            int rate = 0;
            char err[256];
            if (mocap_sync_load_audio(v[i].audio_path, &audio[i], &frames, &rate, err, sizeof err) && frames > 0) {
                in[i].audio = audio[i], in[i].audio_frames = frames, in[i].audio_channels = 1, in[i].audio_rate = rate;
                in[i].audio_start = -v[i].start; // the clip's second 0 is the source's `start`
            } else if (getenv("TLENDER_MFU_SYNC_DEBUG"))
                printf("    sincronia: sem o som de %s (%s)\n", v[i].audio_path, err);
        }
    }
    MocapSyncOptions opt;
    mocap_sync_default_options(&opt);
    opt.reference = 0;
    opt.methods = 1u << MOCAP_SYNC_AUDIO | 1u << MOCAP_SYNC_MOTION; // the brightness only when these cannot (mocap_wizard.c)
    opt.fit_drift = false; // one take of a few seconds: a drift estimate only adds its noise (a synthetic take: 57 -> ms)
    MocapSyncResult* r = calloc(1, sizeof *r);
    bool ran = r && mocap_sync_run(in, n, NULL, 0, &opt, r);
    int missing = 0;
    for (int i = 0; ran && i < n; i++) missing += !r->linked[i];
    if (r && (!ran || missing)) {
        for (int i = 0; i < n; i++)
            if (v[i].luma_path && v[i].luma_path[0] && (luma[i] = malloc(sizeof(float) * (size_t)v[i].frames)) &&
                mocap_sync_luma_from_video(v[i].luma_path, VIDEO_MOVIE, v[i].frames, luma[i]))
                in[i].luma = luma[i];
        mocap_sync_default_options(&opt);
        opt.reference = 0;
        opt.fit_drift = false;
        ran = mocap_sync_run(in, n, NULL, 0, &opt, r);
    }
    if (getenv("TLENDER_MFU_SYNC_DEBUG") && r)
        for (int j = 1; j < n; j++)
            for (int m = 0; m < MOCAP_SYNC_METHOD_COUNT; m++) {
                const MocapSyncEstimate* e = &r->pair[0][j][m];
                if (e->method != MOCAP_SYNC_NONE || e->tried)
                    printf("    sincronia 1-%d %s: ok %d, atraso %+.4f escala %.6f, confiança %.2f, resíduo %.1f ms, %d/%d\n", j + 1,
                           mocap_sync_method_id(m), e->ok, e->offset, e->scale, e->confidence, e->residual_ms, e->used, e->tried);
            }
    int linked = 0;
    for (int i = 0; i < n; i++) {
        bool l = ran && r->linked[i];
        offsets[i] = l ? r->offset[i] : 0;
        if (conf) conf[i] = l ? r->confidence[i] : 0;
        if (method) method[i] = l ? r->method[i] : MOCAP_SYNC_NONE;
        linked += l && i > 0;
    }
    if (ran && r->reference != 0) // the take's clock onto the first angle's
        for (int i = n - 1; i >= 0; i--) offsets[i] -= offsets[0];
    if (cap) {
        if (linked == n - 1) snprintf(msg, cap, TR("Sincronizados em %.0f ms."), ran ? r->ms_total : 0.0);
        else snprintf(msg, cap, "%s", TR("Não deu para sincronizar todos os ângulos (som, movimento e brilho): ajuste o atraso à mão."));
    }
    for (int i = 0; i < n; i++) free(pts[i]), free(pcf[i]), free(audio[i]), free(luma[i]);
    free(r);
    return linked == n - 1;
}

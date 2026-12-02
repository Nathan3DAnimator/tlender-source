// The video mocap's hands and fingers (MC8): the hand model, forward kinematics, the solver with the anatomical limits,
// triangulation, the tracker (filter, hidden hand, contacts). See mocap_hands.h.
#include "mocap_hands.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "livecap.h"
#include "platform.h"

#define PI_F 3.14159265358979f
#define DEG(x) ((x) * (PI_F / 180.0f))

// --- Small math ----------------------------------------------------------------------------------------------------

static inline float dot3(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static inline void sub3(const float a[3], const float b[3], float o[3]) { o[0] = a[0] - b[0], o[1] = a[1] - b[1], o[2] = a[2] - b[2]; }
static inline void add3(const float a[3], const float b[3], float o[3]) { o[0] = a[0] + b[0], o[1] = a[1] + b[1], o[2] = a[2] + b[2]; }
static inline void scale3(float a[3], float s) { a[0] *= s, a[1] *= s, a[2] *= s; }
static inline float len3(const float a[3]) { return sqrtf(dot3(a, a)); }
static inline void cross3(const float a[3], const float b[3], float o[3]) {
    float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
    o[0] = x, o[1] = y, o[2] = z;
}
static inline float dist3(const float a[3], const float b[3]) {
    float d[3];
    sub3(a, b, d);
    return len3(d);
}
static inline bool norm3(float a[3]) {
    float l = len3(a);
    if (l < 1e-12f) return false;
    scale3(a, 1.0f / l);
    return true;
}
static inline float mh_clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

void mh_quat_mul(const float a[4], const float b[4], float o[4]) {
    float w = a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3];
    float x = a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2];
    float y = a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1];
    float z = a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0];
    o[0] = w, o[1] = x, o[2] = y, o[3] = z;
}

void mh_quat_rotate(const float q[4], const float v[3], float o[3]) {
    // v + 2 w (u x v) + 2 u x (u x v)
    const float* u = q + 1;
    float t[3], t2[3];
    cross3(u, v, t);
    scale3(t, 2.0f);
    cross3(u, t, t2);
    o[0] = v[0] + q[0] * t[0] + t2[0], o[1] = v[1] + q[0] * t[1] + t2[1], o[2] = v[2] + q[0] * t[2] + t2[2];
}

static void quat_conj(const float q[4], float o[4]) { o[0] = q[0], o[1] = -q[1], o[2] = -q[2], o[3] = -q[3]; }
static void quat_norm(float q[4]) {
    float l = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (l < 1e-12f) {
        q[0] = 1, q[1] = q[2] = q[3] = 0;
        return;
    }
    for (int i = 0; i < 4; i++) q[i] /= l;
}

void mh_quat_from_axis_angle(const float axis[3], float angle, float q[4]) {
    float s = sinf(angle * 0.5f);
    q[0] = cosf(angle * 0.5f), q[1] = axis[0] * s, q[2] = axis[1] * s, q[3] = axis[2] * s;
}

// Rotations about the frame's own axes
static void qx(float a, float q[4]) { q[0] = cosf(a * 0.5f), q[1] = sinf(a * 0.5f), q[2] = q[3] = 0; }
static void qy(float a, float q[4]) { q[0] = cosf(a * 0.5f), q[2] = sinf(a * 0.5f), q[1] = q[3] = 0; }
static void qz(float a, float q[4]) { q[0] = cosf(a * 0.5f), q[3] = sinf(a * 0.5f), q[1] = q[2] = 0; }

// A rotation vector to a quaternion (exp) and back (log)
static void quat_exp(const float v[3], float q[4]) {
    float a = len3(v);
    if (a < 1e-9f) {
        q[0] = 1, q[1] = v[0] * 0.5f, q[2] = v[1] * 0.5f, q[3] = v[2] * 0.5f;
        quat_norm(q);
        return;
    }
    float ax[3] = { v[0] / a, v[1] / a, v[2] / a };
    mh_quat_from_axis_angle(ax, a, q);
}
static void quat_log(const float q[4], float v[3]) {
    float w = q[0], s = sqrtf(q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    float sign = w < 0 ? -1.0f : 1.0f; // the short way
    if (s < 1e-9f) {
        v[0] = 2 * q[1] * sign, v[1] = 2 * q[2] * sign, v[2] = 2 * q[3] * sign;
        return;
    }
    float a = 2.0f * atan2f(s, fabsf(w));
    v[0] = q[1] / s * a * sign, v[1] = q[2] / s * a * sign, v[2] = q[3] / s * a * sign;
}

float mh_quat_angle(const float a[4], const float b[4]) {
    // 2 atan2(|imag of a^-1 b|, |real|): exact near 0
    float ca[4], r[4];
    quat_conj(a, ca);
    mh_quat_mul(ca, b, r);
    float s = sqrtf(r[1] * r[1] + r[2] * r[2] + r[3] * r[3]);
    return 2.0f * atan2f(s, fabsf(r[0]));
}

void mh_quat_to_mat(const float q[4], float m[9]) {
    float w = q[0], x = q[1], y = q[2], z = q[3];
    m[0] = 1 - 2 * (y * y + z * z), m[1] = 2 * (x * y - w * z), m[2] = 2 * (x * z + w * y);
    m[3] = 2 * (x * y + w * z), m[4] = 1 - 2 * (x * x + z * z), m[5] = 2 * (y * z - w * x);
    m[6] = 2 * (x * z - w * y), m[7] = 2 * (y * z + w * x), m[8] = 1 - 2 * (x * x + y * y);
}

void mh_mat_to_quat(const float m[9], float q[4]) {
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
    quat_norm(q);
}

// --- Names and limits ------------------------------------------------------------------------------------------------

const char* mh_bone_name(int hand, int bone) {
    int b = mh_bone_lcb(hand, bone);
    return b >= 0 ? livecap_bone_name(b) : "";
}
int mh_bone_lcb(int hand, int bone) {
    if (bone < 0 || bone >= MH_BONES) return -1;
    return (hand == MH_LEFT ? LCB_LEFT_THUMB_PROXIMAL : LCB_RIGHT_THUMB_PROXIMAL) + bone;
}

static const char* const k_angle_names[MH_ANGLES] = {
    "polegar CMC flexão", "polegar CMC abdução", "polegar CMC torção", "polegar MCP flexão", "polegar IP flexão",
    "indicador MCP flexão", "indicador MCP abdução", "indicador PIP flexão", "indicador DIP flexão",
    "médio MCP flexão", "médio MCP abdução", "médio PIP flexão", "médio DIP flexão",
    "anelar MCP flexão", "anelar MCP abdução", "anelar PIP flexão", "anelar DIP flexão",
    "mínimo MCP flexão", "mínimo MCP abdução", "mínimo PIP flexão", "mínimo DIP flexão",
};
const char* mh_angle_name(int a) { return a >= 0 && a < MH_ANGLES ? k_angle_names[a] : ""; }

// The anatomical ranges (degrees): the active ranges of motion of the literature (MCP -30..90, PIP 0..110,
// DIP -10..80, the fingers' spread around their rest; the thumb's base three axes), a few degrees of slack.
static const float k_limits[MH_ANGLES][2] = {
    { -25, 55 }, { -20, 50 }, { -25, 70 }, { -15, 75 }, { -20, 85 },
    { -35, 95 }, { -22, 30 }, { -5, 115 }, { -15, 90 },
    { -35, 95 }, { -18, 18 }, { -5, 115 }, { -15, 90 },
    { -35, 95 }, { -25, 15 }, { -5, 115 }, { -15, 90 },
    { -35, 95 }, { -40, 12 }, { -5, 115 }, { -15, 90 },
};
void mh_angle_limits(int a, float* lo, float* hi) {
    *lo = a >= 0 && a < MH_ANGLES ? DEG(k_limits[a][0]) : -PI_F;
    *hi = a >= 0 && a < MH_ANGLES ? DEG(k_limits[a][1]) : PI_F;
}

// A relaxed hand (what a hand left alone looks like): the long hold eases to it, and a weak pull keeps the unseen
// angles near it
static const float k_relaxed[MH_ANGLES] = { 10, 10, 20, 12, 10, 15, 5, 25, 12, 18, 0, 28, 14, 20, -4, 30, 15, 22, -10, 30, 15 };

// --- The hand model ------------------------------------------------------------------------------------------------

void mh_model_default(MhHandModel* m, float hand_length) {
    // An adult hand of 0.185 m (wrist to the middle finger's tip): anatomical axes (x along, y toward the thumb,
    // z palmar). The middle MCP on the x axis and the index and little MCP with z = 0 so that the frame read from the
    // points is this one (mh_frame_from_points).
    static const float base[5][3] = {
        { 0.022f, 0.024f, 0.012f }, { 0.085f, 0.022f, 0.0f }, { 0.088f, 0.0f, 0.0f }, { 0.082f, -0.019f, 0.003f },
        { 0.073f, -0.036f, 0.0f },
    };
    static const float len[5][3] = {
        { 0.042f, 0.032f, 0.027f }, { 0.043f, 0.025f, 0.021f }, { 0.046f, 0.029f, 0.022f }, { 0.043f, 0.027f, 0.022f },
        { 0.034f, 0.020f, 0.020f },
    };
    float k = hand_length > 0 ? hand_length / 0.185f : 1.0f;
    for (int f = 0; f < 5; f++)
        for (int i = 0; i < 3; i++) m->base[f][i] = base[f][i] * k, m->len[f][i] = len[f][i] * k;
    m->thumb_rest[0] = DEG(38), m->thumb_rest[1] = DEG(28), m->thumb_rest[2] = DEG(65);
    m->tip_radius = 0.0075f * k;
    m->hand_length = m->base[2][0] + m->len[2][0] + m->len[2][1] + m->len[2][2];
}

// --- Forward kinematics --------------------------------------------------------------------------------------------

static inline float hand_sign(int hand) { return hand == MH_LEFT ? 1.0f : -1.0f; }

// The thumb's rest frame relative to the hand's
static void thumb_rest_q(const MhHandModel* m, float s, float q[4]) {
    float a[4], b[4], c[4], t[4];
    qz(s * m->thumb_rest[0], a), qy(-m->thumb_rest[1], b), qx(s * m->thumb_rest[2], c);
    mh_quat_mul(a, b, t), mh_quat_mul(t, c, q);
}

// The local rotations of the 15 bones (relative to the parent; the thumb's proximal to its rest frame)
static void local_rots(int hand, const float* a, float local[MH_BONES][4]) {
    float s = hand_sign(hand), q1[4], q2[4], q3[4], t[4];
    // thumb: abduction, flexion, then the twist about its own axis
    qz(s * a[MHA_THUMB_CMC_ABD], q1), qy(-a[MHA_THUMB_CMC_FLEX], q2), qx(s * a[MHA_THUMB_CMC_TWIST], q3);
    mh_quat_mul(q1, q2, t), mh_quat_mul(t, q3, local[0]);
    qy(-a[MHA_THUMB_MCP_FLEX], local[1]);
    qy(-a[MHA_THUMB_IP_FLEX], local[2]);
    for (int f = 1; f < 5; f++) {
        const float* g = a + MHA_FINGER0 + 4 * (f - 1);
        qz(s * g[MHA_MCP_ABD], q1), qy(-g[MHA_MCP_FLEX], q2);
        mh_quat_mul(q1, q2, local[f * 3]);
        qy(-g[MHA_PIP_FLEX], local[f * 3 + 1]);
        qy(-g[MHA_DIP_FLEX], local[f * 3 + 2]);
    }
}

void mh_pose_local(const MhHandModel* m, int hand, const MhPose* p, float local[MH_BONES][4]) {
    (void)m;
    local_rots(hand, p->a, local);
}

static void base_world(const MhHandModel* m, int hand, const MhPose* p, int f, float out[3]) {
    float s = hand_sign(hand), v[3] = { m->base[f][0], s * m->base[f][1], m->base[f][2] }, w[3];
    mh_quat_rotate(p->rot, v, w);
    add3(p->wrist, w, out);
}

void mh_pose_points(const MhHandModel* m, int hand, const MhPose* p, float pts[MH_POINTS][3], float bones[MH_BONES][4]) {
    float local[MH_BONES][4], s = hand_sign(hand);
    local_rots(hand, p->a, local);
    memcpy(pts[0], p->wrist, sizeof(float) * 3);
    for (int f = 0; f < 5; f++) {
        float parent[4];
        if (f == 0) {
            float tr[4];
            thumb_rest_q(m, s, tr);
            mh_quat_mul(p->rot, tr, parent);
        } else {
            memcpy(parent, p->rot, sizeof parent);
        }
        int p0 = 1 + 4 * f;
        base_world(m, hand, p, f, pts[p0]);
        for (int k = 0; k < 3; k++) {
            float F[4], d[3], x[3] = { m->len[f][k], 0, 0 };
            mh_quat_mul(parent, local[f * 3 + k], F);
            if (bones) memcpy(bones[f * 3 + k], F, sizeof F);
            mh_quat_rotate(F, x, d);
            add3(pts[p0 + k], d, pts[p0 + k + 1]);
            memcpy(parent, F, sizeof F);
        }
    }
}

void mh_pose_rest(MhPose* p, const float wrist[3], const float rot[4]) {
    memset(p, 0, sizeof *p);
    if (wrist) memcpy(p->wrist, wrist, sizeof p->wrist);
    if (rot) memcpy(p->rot, rot, sizeof p->rot);
    else p->rot[0] = 1;
}

bool mh_frame_from_points(int hand, const float pts[MH_POINTS][3], float rot[4]) {
    float X[3], a[3], b[3], Z[3], Y[3];
    sub3(pts[9], pts[0], X);
    if (!norm3(X)) return false;
    sub3(pts[5], pts[0], a), sub3(pts[17], pts[0], b);
    cross3(a, b, Z);
    scale3(Z, hand == MH_LEFT ? -1.0f : 1.0f); // palmar on both hands
    float d = dot3(Z, X);
    Z[0] -= d * X[0], Z[1] -= d * X[1], Z[2] -= d * X[2];
    if (!norm3(Z)) return false;
    cross3(Z, X, Y);
    float m[9] = { X[0], Y[0], Z[0], X[1], Y[1], Z[1], X[2], Y[2], Z[2] };
    mh_mat_to_quat(m, rot);
    return true;
}

// The angles straight from the points (mask: which points are usable; the rest keeps out's angles)
static void pose_from_points_masked(const MhHandModel* m, int hand, const float pts[MH_POINTS][3], const bool* ok,
                                    MhPose* out) {
    float s = hand_sign(hand), cr[4];
    memcpy(out->wrist, pts[0], sizeof out->wrist);
    if (!ok || (ok[0] && ok[5] && ok[9] && ok[17])) mh_frame_from_points(hand, pts, out->rot); // else: keeps out->rot
    quat_conj(out->rot, cr);
    for (int f = 0; f < 5; f++) {
        int p0 = 1 + 4 * f;
        float parent[4];
        if (f == 0) {
            float tr[4];
            thumb_rest_q(m, s, tr);
            mh_quat_mul(out->rot, tr, parent);
        } else {
            memcpy(parent, out->rot, sizeof parent);
        }
        float* g = f == 0 ? out->a : out->a + MHA_FINGER0 + 4 * (f - 1);
        // the proximal bone: abduction and flexion from its direction
        if (ok && !(ok[p0] && ok[p0 + 1])) continue;
        float d[3], cp[4], l[3];
        sub3(pts[p0 + 1], pts[p0], d);
        quat_conj(parent, cp);
        mh_quat_rotate(cp, d, l);
        if (!norm3(l)) continue;
        float abd = atan2f(s * l[1], l[0]), flex = asinf(mh_clampf(l[2], -1, 1));
        float F[4], q1[4], q2[4], t[4];
        if (f == 0) {
            g[MHA_THUMB_CMC_ABD] = abd, g[MHA_THUMB_CMC_FLEX] = flex;
            qz(s * abd, q1), qy(-flex, q2);
            mh_quat_mul(q1, q2, t);
            mh_quat_mul(parent, t, F);
            // the twist: the plane the thumb bends in (from the next bones)
            if (!ok || (ok[p0 + 2] && ok[p0 + 3])) {
                float b2[3], cf[4], bl[3];
                sub3(pts[p0 + 3], pts[p0 + 1], b2); // MCP to the tip
                quat_conj(F, cf);
                mh_quat_rotate(cf, b2, bl);
                float perp = sqrtf(bl[1] * bl[1] + bl[2] * bl[2]);
                if (perp > 0.15f * len3(bl)) g[MHA_THUMB_CMC_TWIST] = s * atan2f(-bl[1], bl[2]);
            }
            float q3[4];
            qx(s * g[MHA_THUMB_CMC_TWIST], q3);
            mh_quat_mul(F, q3, t);
            memcpy(F, t, sizeof F);
        } else {
            g[MHA_MCP_ABD] = abd, g[MHA_MCP_FLEX] = flex;
            qz(s * abd, q1), qy(-flex, q2);
            mh_quat_mul(q1, q2, t);
            mh_quat_mul(parent, t, F);
        }
        // the hinges
        for (int k = 1; k < 3; k++) {
            if (ok && !(ok[p0 + k] && ok[p0 + k + 1])) break;
            float cf[4], dl[3];
            sub3(pts[p0 + k + 1], pts[p0 + k], d);
            quat_conj(F, cf);
            mh_quat_rotate(cf, d, dl);
            float ang = atan2f(dl[2], dl[0]);
            if (f == 0) g[k == 1 ? MHA_THUMB_MCP_FLEX : MHA_THUMB_IP_FLEX] = ang;
            else g[k == 1 ? MHA_PIP_FLEX : MHA_DIP_FLEX] = ang;
            float qh[4];
            qy(-ang, qh);
            mh_quat_mul(F, qh, t);
            memcpy(F, t, sizeof F);
        }
    }
}

void mh_pose_from_points(const MhHandModel* m, int hand, const float pts[MH_POINTS][3], MhPose* out) {
    memset(out, 0, sizeof *out);
    out->rot[0] = 1;
    pose_from_points_masked(m, hand, pts, NULL, out);
}

// --- Calibration -----------------------------------------------------------------------------------------------------

static int cmp_float(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}
static float median(float* v, int n) {
    if (n <= 0) return 0;
    qsort(v, (size_t)n, sizeof(float), cmp_float);
    return n % 2 ? v[n / 2] : 0.5f * (v[n / 2 - 1] + v[n / 2]);
}

int mh_model_calibrate(MhHandModel* m, int hand, const float (*pts)[MH_POINTS][3], const float (*w)[MH_POINTS], int frames,
                       float hand_length) {
    if (frames <= 0) return 0;
    // per quantity (15 base coordinates, 15 bone lengths): the samples of the frames where its points are confident
    float* buf = malloc(sizeof(float) * (size_t)frames * 30);
    int cnt[30] = { 0 }, used = 0;
    if (!buf) return 0;
    float s = hand_sign(hand);
#define OK(p) (!w || w[f][p] >= 0.5f)
    for (int f = 0; f < frames; f++) {
        float rot[4], cr[4];
        bool frame_ok = OK(0) && OK(5) && OK(9) && OK(17) && mh_frame_from_points(hand, pts[f], rot);
        bool any = false;
        if (frame_ok) quat_conj(rot, cr);
        for (int fi = 0; fi < 5; fi++) {
            int b = 1 + 4 * fi;
            if (frame_ok && OK(b)) {
                float d[3], l[3];
                sub3(pts[f][b], pts[f][0], d);
                mh_quat_rotate(cr, d, l);
                l[1] *= s;
                for (int q = 0; q < 3; q++) buf[(size_t)(fi * 3 + q) * frames + cnt[fi * 3 + q]++] = l[q];
                any = true;
            }
            for (int k = 0; k < 3; k++)
                if (OK(b + k) && OK(b + k + 1)) {
                    int c = 15 + fi * 3 + k;
                    buf[(size_t)c * frames + cnt[c]++] = dist3(pts[f][b + k], pts[f][b + k + 1]);
                    any = true;
                }
        }
        used += any;
    }
#undef OK
    for (int c = 0; c < 30; c++) {
        if (cnt[c] < 3) continue; // keeps the model's value
        float* col = buf + (size_t)c * frames;
        float v = median(col, cnt[c]);
        if (c < 15) {
            m->base[c / 3][c % 3] = v;
            continue;
        }
        // a length measured from noisy points is long by about the noise across it squared over the length (|d + n| >
        // |d|); the noise along it shows as the samples' spread (robust: 1.4826 MAD), the same across (isotropic)
        for (int i = 0; i < cnt[c]; i++) col[i] = fabsf(col[i] - v);
        float sd = 1.4826f * median(col, cnt[c]);
        m->len[(c - 15) / 3][(c - 15) % 3] = v > 2 * sd ? v - sd * sd / v : v;
    }
    // the frame's own definition: middle MCP on x, index and little MCP at z = 0
    m->base[2][1] = m->base[2][2] = 0, m->base[1][2] = m->base[4][2] = 0;
    m->hand_length = m->base[2][0] + m->len[2][0] + m->len[2][1] + m->len[2][2];
    if (hand_length > 0 && m->hand_length > 1e-4f) {
        float k = hand_length / m->hand_length;
        for (int f = 0; f < 5; f++)
            for (int i2 = 0; i2 < 3; i2++) m->base[f][i2] *= k, m->len[f][i2] *= k;
        m->hand_length = hand_length;
    }
    m->tip_radius = 0.0075f * m->hand_length / 0.185f;
    free(buf);
    return used;
}

// --- Cameras and triangulation -------------------------------------------------------------------------------------------

bool mh_cam_project(const MhCam* c, const float X[3], float uv[2]) {
    float x = c->R[0] * X[0] + c->R[1] * X[1] + c->R[2] * X[2] + c->t[0];
    float y = c->R[3] * X[0] + c->R[4] * X[1] + c->R[5] * X[2] + c->t[1];
    float z = c->R[6] * X[0] + c->R[7] * X[1] + c->R[8] * X[2] + c->t[2];
    if (z < 1e-4f) return false;
    uv[0] = c->fx * x / z + c->cx, uv[1] = c->fy * y / z + c->cy;
    return true;
}

static float cam_depth(const MhCam* c, const float X[3]) {
    return c->R[6] * X[0] + c->R[7] * X[1] + c->R[8] * X[2] + c->t[2];
}

void mh_cam_from_axes(MhCam* c, const float pos[3], const float fwd[3], const float right[3], const float up[3],
                      float half_w, float half_h, int width, int height) {
    // rows: right, down (= -up), forward
    for (int i = 0; i < 3; i++) c->R[i] = right[i], c->R[3 + i] = -up[i], c->R[6 + i] = fwd[i];
    for (int r = 0; r < 3; r++) c->t[r] = -(c->R[r * 3] * pos[0] + c->R[r * 3 + 1] * pos[1] + c->R[r * 3 + 2] * pos[2]);
    c->fx = (float)width * 0.5f / half_w, c->fy = (float)height * 0.5f / half_h;
    c->cx = (float)width * 0.5f, c->cy = (float)height * 0.5f;
    c->width = width, c->height = height;
}

// Solves the symmetric n x n system A x = b in place by Cholesky (A is overwritten). False when not positive definite.
static bool chol_solve(double* A, double* b, int n) {
    for (int j = 0; j < n; j++) {
        double d = A[j * n + j];
        for (int k = 0; k < j; k++) d -= A[j * n + k] * A[j * n + k];
        if (d <= 1e-18) return false;
        d = sqrt(d);
        A[j * n + j] = d;
        for (int i = j + 1; i < n; i++) {
            double v = A[i * n + j];
            for (int k = 0; k < j; k++) v -= A[i * n + k] * A[j * n + k];
            A[i * n + j] = v / d;
        }
    }
    for (int i = 0; i < n; i++) {
        double v = b[i];
        for (int k = 0; k < i; k++) v -= A[i * n + k] * b[k];
        b[i] = v / A[i * n + i];
    }
    for (int i = n - 1; i >= 0; i--) {
        double v = b[i];
        for (int k = i + 1; k < n; k++) v -= A[k * n + i] * b[k];
        b[i] = v / A[i * n + i];
    }
    return true;
}

// Weighted DLT + Gauss-Newton over the views in use[] (pixels); returns the RMS reprojection error (px), < 0 failed
static float tri_views(const MhObs* o, int point, const bool* use, float X[3], float* errs) {
    // DLT: minimize |A X|, rows u * P3 - P1, v * P3 - P2, by the normal equations of a 4 vector with X4 = 1
    double AtA[9] = { 0 }, Atb[3] = { 0 };
    int n = 0;
    for (int v = 0; v < o->views; v++) {
        if (!use[v]) continue;
        const MhCam* c = o->view[v].cam;
        float w = o->view[v].conf[point];
        float u = (o->view[v].pt[point][0] - c->cx) / c->fx, vv = (o->view[v].pt[point][1] - c->cy) / c->fy;
        // normalized coordinates: u * (R3 X + t3) = R1 X + t1
        for (int r = 0; r < 2; r++) {
            double row[4];
            float q = r == 0 ? u : vv;
            for (int k = 0; k < 3; k++) row[k] = q * c->R[6 + k] - c->R[r * 3 + k];
            row[3] = q * c->t[2] - c->t[r];
            for (int i = 0; i < 3; i++) {
                for (int j = 0; j < 3; j++) AtA[i * 3 + j] += w * row[i] * row[j];
                Atb[i] -= w * row[i] * row[3];
            }
        }
        n++;
    }
    if (n < 2 || !chol_solve(AtA, Atb, 3)) return -1;
    for (int i = 0; i < 3; i++) X[i] = (float)Atb[i];
    // Gauss-Newton on the pixel errors
    for (int it = 0; it < 4; it++) {
        double H[9] = { 0 }, g[3] = { 0 };
        for (int v = 0; v < o->views; v++) {
            if (!use[v]) continue;
            const MhCam* c = o->view[v].cam;
            float uv[2];
            if (!mh_cam_project(c, X, uv)) return -1;
            float e[2] = { uv[0] - o->view[v].pt[point][0], uv[1] - o->view[v].pt[point][1] };
            float J[2][3];
            for (int k = 0; k < 3; k++) {
                float Xp[3] = { X[0], X[1], X[2] }, up[2];
                Xp[k] += 1e-4f;
                mh_cam_project(c, Xp, up);
                J[0][k] = (up[0] - uv[0]) / 1e-4f, J[1][k] = (up[1] - uv[1]) / 1e-4f;
            }
            float w = o->view[v].conf[point];
            for (int r = 0; r < 2; r++)
                for (int i = 0; i < 3; i++) {
                    for (int j = 0; j < 3; j++) H[i * 3 + j] += w * J[r][i] * J[r][j];
                    g[i] -= w * J[r][i] * e[r];
                }
        }
        if (!chol_solve(H, g, 3)) break;
        X[0] += (float)g[0], X[1] += (float)g[1], X[2] += (float)g[2];
    }
    float sum = 0;
    int m = 0;
    for (int v = 0; v < o->views; v++) {
        if (!use[v]) continue;
        float uv[2];
        if (!mh_cam_project(o->view[v].cam, X, uv)) return -1;
        float e = hypotf(uv[0] - o->view[v].pt[point][0], uv[1] - o->view[v].pt[point][1]);
        if (errs) errs[v] = e;
        sum += e * e, m++;
    }
    return sqrtf(sum / (float)(m ? m : 1));
}

int mh_triangulate(const MhObs* o, int point, float min_conf, float X[3], float* err_px) {
    bool use[MH_MAX_VIEWS] = { 0 };
    int n = 0;
    for (int v = 0; v < o->views && v < MH_MAX_VIEWS; v++)
        if (o->view[v].cam && o->view[v].conf[point] >= min_conf) use[v] = true, n++;
    if (n < 2) return 0;
    // with 3+ views, leave each one out: a view far from where the others put the point is an outlier (or a hidden
    // point guessed wrong); drop the worst while it is far off
    while (n >= 3) {
        int worst = -1;
        float worst_ratio = 0;
        for (int v = 0; v < o->views; v++) {
            if (!use[v]) continue;
            use[v] = false;
            float Xv[3], errs[MH_MAX_VIEWS], rms = tri_views(o, point, use, Xv, errs);
            use[v] = true;
            float uv[2];
            if (rms < 0 || !mh_cam_project(o->view[v].cam, Xv, uv)) continue;
            float e = hypotf(uv[0] - o->view[v].pt[point][0], uv[1] - o->view[v].pt[point][1]);
            float ratio = e / (4.0f * rms + 8.0f); // far beyond the others' agreement (8 px floor: 2 views always agree)
            if (ratio > worst_ratio) worst_ratio = ratio, worst = v;
        }
        if (worst < 0 || worst_ratio < 1.0f) break;
        use[worst] = false, n--;
    }
    float e = tri_views(o, point, use, X, NULL);
    if (e < 0) return 0;
    if (err_px) *err_px = e;
    return n;
}

// --- The solver ------------------------------------------------------------------------------------------------------

void mh_solve_defaults(MhSolveOpts* o) {
    memset(o, 0, sizeof *o);
    o->iterations = 12;
    o->min_conf = 0.2f;
    o->robust_px = 0.06f;
    o->w_local3d = 1.0f;
    o->w_wrist = 2.0f;
    o->w_prior = 0.0f;
    o->w_coupling = 0.02f; // fingers bend the DIP with the PIP; measured on the bench (mocap-hands, MH_COUPLING)
    o->limits = true;
}

typedef struct SolveCtx {
    const MhHandModel* m;
    int hand;
    const MhObs* obs;
    const MhPose* prior;
    const MhSolveOpts* o;
    float view_scale[MH_MAX_VIEWS]; // the hand's size in the view (px)
    float local3d_scale;            // the actor's hand / the network's hand
    float prior_w[MH_ANGLES];       // per angle: the prior's weight (stronger where the finger is not seen)
    float robust_w[MH_MAX_VIEWS][MH_POINTS], robust_l3[MH_POINTS];
    bool seen[MH_POINTS];
} SolveCtx;

#define MAX_RES 1024

// The pose of a parameter vector around a base pose (wrist offset, rotation increment, absolute angles)
static void apply_params(const MhPose* base, const double* p, MhPose* out) {
    *out = *base;
    out->wrist[0] += (float)p[0], out->wrist[1] += (float)p[1], out->wrist[2] += (float)p[2];
    float v[3] = { (float)p[3], (float)p[4], (float)p[5] }, dq[4], r[4];
    quat_exp(v, dq);
    mh_quat_mul(base->rot, dq, r);
    quat_norm(r);
    memcpy(out->rot, r, sizeof r);
    for (int i = 0; i < MH_ANGLES; i++) out->a[i] = (float)p[6 + i];
}

// The residuals of a pose; with robust weights from the context (fixed during one linearization)
static int residuals(SolveCtx* c, const MhPose* P, double* r) {
    const MhSolveOpts* o = c->o;
    const MhObs* ob = c->obs;
    float pts[MH_POINTS][3];
    mh_pose_points(c->m, c->hand, P, pts, NULL);
    float L = c->m->hand_length;
    int n = 0;
    for (int v = 0; v < ob->views; v++) {
        const MhView* vw = &ob->view[v];
        if (!vw->cam) continue;
        for (int j = 0; j < MH_POINTS; j++) {
            if (vw->conf[j] < o->min_conf || n + 2 > MAX_RES) continue;
            float uv[2];
            if (!mh_cam_project(vw->cam, pts[j], uv)) {
                r[n++] = 0, r[n++] = 0;
                continue;
            }
            float w = sqrtf(vw->conf[j] * c->robust_w[v][j]) / c->view_scale[v];
            r[n++] = w * (uv[0] - vw->pt[j][0]);
            r[n++] = w * (uv[1] - vw->pt[j][1]);
        }
    }
    if (ob->has_local3d && o->w_local3d > 0 && ob->local3d_view >= 0 && ob->local3d_view < ob->views) {
        const MhCam* cam = ob->view[ob->local3d_view].cam;
        for (int j = 1; j < MH_POINTS && cam && n + 3 <= MAX_RES; j++) {
            float d[3], dc[3];
            sub3(pts[j], pts[0], d);
            for (int k = 0; k < 3; k++) dc[k] = cam->R[k * 3] * d[0] + cam->R[k * 3 + 1] * d[1] + cam->R[k * 3 + 2] * d[2];
            float w = sqrtf(o->w_local3d * ob->local3d_conf * c->robust_l3[j]) / L;
            for (int k = 0; k < 3; k++)
                r[n++] = w * (dc[k] - (ob->local3d[j][k] - ob->local3d[0][k]) * c->local3d_scale);
        }
    }
    if (ob->has_wrist && o->w_wrist > 0 && n + 3 <= MAX_RES) {
        float w = sqrtf(o->w_wrist * ob->wrist_conf) / L;
        for (int k = 0; k < 3; k++) r[n++] = w * (pts[0][k] - ob->wrist[k]);
    }
    if (c->prior && n + MH_ANGLES + 6 <= MAX_RES) {
        for (int i = 0; i < MH_ANGLES; i++) r[n++] = sqrtf(c->prior_w[i]) * (P->a[i] - c->prior->a[i]);
        float wp = sqrtf(o->w_prior);
        if (wp > 0) {
            for (int k = 0; k < 3; k++) r[n++] = wp * (P->wrist[k] - c->prior->wrist[k]) / L;
            float cq[4], dq[4], lv[3];
            quat_conj(c->prior->rot, cq);
            mh_quat_mul(cq, P->rot, dq);
            quat_log(dq, lv);
            for (int k = 0; k < 3; k++) r[n++] = wp * lv[k];
        } else {
            for (int k = 0; k < 6; k++) r[n++] = 0;
        }
    }
    // the anatomy: the DIP follows the PIP (2/3), a weak pull to a relaxed hand for what nothing else decides
    for (int f = 1; f < 5 && n + 1 <= MAX_RES; f++) {
        const float* g = P->a + MHA_FINGER0 + 4 * (f - 1);
        r[n++] = sqrtf(o->w_coupling) * (g[MHA_DIP_FLEX] - 0.67f * g[MHA_PIP_FLEX]);
    }
    for (int i = 0; i < MH_ANGLES && n + 1 <= MAX_RES; i++) r[n++] = 0.005f * (P->a[i] - DEG(k_relaxed[i]));
    if (o->limits)
        for (int i = 0; i < MH_ANGLES && n + 1 <= MAX_RES; i++) {
            float lo, hi;
            mh_angle_limits(i, &lo, &hi);
            r[n++] = 10.0f * (P->a[i] < lo ? lo - P->a[i] : (P->a[i] > hi ? P->a[i] - hi : 0.0f));
        }
    for (int t = 0; t < o->targets && t < 16 && n + 3 <= MAX_RES; t++) {
        int j = o->target_point[t];
        float w = sqrtf(o->target_w[t]) / L;
        for (int k = 0; k < 3; k++) r[n++] = j >= 0 && j < MH_POINTS ? w * (pts[j][k] - o->target_pos[t][k]) : 0;
    }
    return n;
}

static double sumsq(const double* r, int n) {
    double s = 0;
    for (int i = 0; i < n; i++) s += r[i] * r[i];
    return s;
}

// The robust (Cauchy) weights of the image points at a pose
static void robust_weights(SolveCtx* c, const MhPose* P) {
    float pts[MH_POINTS][3];
    mh_pose_points(c->m, c->hand, P, pts, NULL);
    const MhObs* ob = c->obs;
    for (int v = 0; v < ob->views; v++) {
        const MhView* vw = &ob->view[v];
        // the hand's size in this view: its length at the wrist's depth
        float z = vw->cam ? cam_depth(vw->cam, pts[0]) : 1.0f;
        c->view_scale[v] = vw->cam && z > 1e-3f ? c->m->hand_length * vw->cam->fx / z : 100.0f;
        if (c->view_scale[v] < 4.0f) c->view_scale[v] = 4.0f;
        float k = c->o->robust_px * c->view_scale[v];
        for (int j = 0; j < MH_POINTS; j++) {
            float uv[2];
            c->robust_w[v][j] = 1.0f;
            if (!vw->cam || vw->conf[j] < c->o->min_conf || !mh_cam_project(vw->cam, pts[j], uv)) continue;
            float e = hypotf(uv[0] - vw->pt[j][0], uv[1] - vw->pt[j][1]) / k;
            c->robust_w[v][j] = 1.0f / (1.0f + e * e);
        }
    }
    if (ob->has_local3d && ob->local3d_view >= 0 && ob->local3d_view < ob->views && ob->view[ob->local3d_view].cam) {
        const MhCam* cam = ob->view[ob->local3d_view].cam;
        for (int j = 1; j < MH_POINTS; j++) {
            float d[3], dc[3];
            sub3(pts[j], pts[0], d);
            for (int k = 0; k < 3; k++) dc[k] = cam->R[k * 3] * d[0] + cam->R[k * 3 + 1] * d[1] + cam->R[k * 3 + 2] * d[2];
            float e = 0;
            for (int k = 0; k < 3; k++) {
                float q = dc[k] - (ob->local3d[j][k] - ob->local3d[0][k]) * c->local3d_scale;
                e += q * q;
            }
            e = sqrtf(e) / (0.08f * c->m->hand_length);
            c->robust_l3[j] = 1.0f / (1.0f + e * e);
        }
    }
}

static float local3d_length(const MhObs* ob) {
    // the network's hand: wrist to the middle MCP plus the middle finger's bones
    float L = 0;
    for (int j = 9; j < 12; j++) L += dist3(ob->local3d[j], ob->local3d[j + 1]);
    return L + dist3(ob->local3d[0], ob->local3d[9]);
}

bool mh_solve(const MhHandModel* m, int hand, const MhObs* obs, const MhPose* prior, const MhSolveOpts* o, MhPose* pose,
              MhSolveStats* st) {
    MhSolveOpts def;
    if (!o) mh_solve_defaults(&def), o = &def;
    SolveCtx c = { 0 };
    c.m = m, c.hand = hand, c.obs = obs, c.prior = prior, c.o = o;
    c.local3d_scale = 1.0f;
    if (obs->has_local3d) {
        float l = local3d_length(obs);
        if (l > 1e-3f) c.local3d_scale = m->hand_length / l;
    }
    for (int j = 0; j < MH_POINTS; j++) c.robust_l3[j] = 1.0f;
    // what is seen: a point in any view, or the network's 3D
    int seen_n = 0;
    for (int j = 0; j < MH_POINTS; j++) {
        for (int v = 0; v < obs->views; v++)
            if (obs->view[v].cam && obs->view[v].conf[j] >= o->min_conf) c.seen[j] = true;
        if (obs->has_local3d && obs->local3d_conf >= o->min_conf) c.seen[j] = true;
        seen_n += c.seen[j];
    }
    // the prior: everywhere o->w_prior; strong for a finger whose points are not seen (kept by context)
    for (int i = 0; i < MH_ANGLES; i++) c.prior_w[i] = o->w_prior;
    if (prior)
        for (int f = 0; f < 5; f++) {
            int p0 = 1 + 4 * f, vis = c.seen[p0 + 1] + c.seen[p0 + 2] + c.seen[p0 + 3];
            int a0 = f == 0 ? 0 : MHA_FINGER0 + 4 * (f - 1), na = f == 0 ? 5 : 4;
            float extra = vis == 0 ? 2.0f : (vis == 1 ? 0.3f : 0.0f);
            for (int i = 0; i < na; i++) c.prior_w[a0 + i] += extra;
        }
    double* r = malloc(sizeof(double) * MAX_RES * (MH_PARAMS + 2));
    if (!r) return false;
    double* r2 = r + MAX_RES;
    double* J = r + 2 * MAX_RES; // MAX_RES x MH_PARAMS (column major by parameter)
    MhPose base = *pose;
    double p[MH_PARAMS] = { 0 };
    for (int i = 0; i < MH_ANGLES; i++) p[6 + i] = base.a[i];
    robust_weights(&c, &base);
    MhPose cur;
    apply_params(&base, p, &cur);
    int nr = residuals(&c, &cur, r);
    double cost = sumsq(r, nr), cost0 = cost, lambda = 1e-3;
    int it = 0;
    for (; it < o->iterations; it++) {
        // the Jacobian by forward differences
        for (int k = 0; k < MH_PARAMS; k++) {
            double save = p[k], h = k < 3 ? 1e-5 : 1e-4;
            p[k] += h;
            MhPose q;
            apply_params(&base, p, &q);
            residuals(&c, &q, r2);
            for (int i = 0; i < nr; i++) J[(size_t)k * MAX_RES + i] = (r2[i] - r[i]) / h;
            p[k] = save;
        }
        double H[MH_PARAMS * MH_PARAMS], g[MH_PARAMS];
        for (int a = 0; a < MH_PARAMS; a++) {
            const double* Ja = J + (size_t)a * MAX_RES;
            double s = 0;
            for (int i = 0; i < nr; i++) s += Ja[i] * r[i];
            g[a] = -s;
            for (int b = 0; b <= a; b++) {
                const double* Jb = J + (size_t)b * MAX_RES;
                double t = 0;
                for (int i = 0; i < nr; i++) t += Ja[i] * Jb[i];
                H[a * MH_PARAMS + b] = H[b * MH_PARAMS + a] = t;
            }
        }
        bool improved = false;
        for (int tries = 0; tries < 6 && !improved; tries++) {
            double A[MH_PARAMS * MH_PARAMS], d[MH_PARAMS];
            memcpy(A, H, sizeof A);
            memcpy(d, g, sizeof d);
            for (int a = 0; a < MH_PARAMS; a++) A[a * MH_PARAMS + a] += lambda * (H[a * MH_PARAMS + a] + 1e-6);
            if (!chol_solve(A, d, MH_PARAMS)) {
                lambda *= 10;
                continue;
            }
            double pn[MH_PARAMS];
            for (int a = 0; a < MH_PARAMS; a++) pn[a] = p[a] + d[a];
            if (o->limits)
                for (int i = 0; i < MH_ANGLES; i++) {
                    float lo, hi;
                    mh_angle_limits(i, &lo, &hi);
                    pn[6 + i] = pn[6 + i] < lo ? lo : (pn[6 + i] > hi ? hi : pn[6 + i]);
                }
            MhPose q;
            apply_params(&base, pn, &q);
            int n2 = residuals(&c, &q, r2);
            double c2 = sumsq(r2, n2);
            if (c2 < cost) {
                // fold the rotation into the base, start again from 0
                base = q;
                memset(p, 0, sizeof(double) * 6);
                for (int i = 0; i < MH_ANGLES; i++) p[6 + i] = q.a[i];
                cur = q;
                memcpy(r, r2, sizeof(double) * (size_t)n2);
                nr = n2;
                bool small = cost - c2 < 1e-7 * (cost + 1e-12);
                cost = c2;
                lambda = lambda * 0.3 > 1e-7 ? lambda * 0.3 : 1e-7;
                improved = true;
                if (small) it = o->iterations;
            } else {
                lambda *= 10;
            }
        }
        if (!improved) break;
        if (it % 3 == 2) { // the robust weights follow the pose
            robust_weights(&c, &cur);
            nr = residuals(&c, &cur, r);
            cost = sumsq(r, nr);
        }
    }
    *pose = cur;
    if (st) {
        st->iterations = it, st->residuals = nr, st->points_seen = seen_n;
        st->cost0 = (float)cost0, st->cost = (float)cost;
        float pts[MH_POINTS][3], sum = 0;
        int cnt = 0;
        mh_pose_points(m, hand, &cur, pts, NULL);
        for (int v = 0; v < obs->views; v++)
            for (int j = 0; j < MH_POINTS; j++) {
                float uv[2];
                if (!obs->view[v].cam || obs->view[v].conf[j] < o->min_conf || !mh_cam_project(obs->view[v].cam, pts[j], uv))
                    continue;
                sum += hypotf(uv[0] - obs->view[v].pt[j][0], uv[1] - obs->view[v].pt[j][1]), cnt++;
            }
        st->rms_px = cnt ? sum / (float)cnt : 0;
    }
    free(r);
    return true;
}

bool mh_initial_pose(const MhHandModel* m, int hand, const MhObs* obs, float min_conf, MhPose* out) {
    float pts[MH_POINTS][3];
    bool ok[MH_POINTS] = { 0 };
    int n = 0;
    memset(out, 0, sizeof *out);
    out->rot[0] = 1;
    for (int j = 0; j < MH_POINTS; j++) out->a[j] = DEG(k_relaxed[j]);
    for (int j = 0; j < MH_POINTS; j++) {
        float e;
        if (mh_triangulate(obs, j, min_conf, pts[j], &e) >= 2) ok[j] = true, n++;
    }
    if (n >= 8 && ok[0] && ok[5] && ok[9] && ok[17]) {
        pose_from_points_masked(m, hand, pts, ok, out);
        return true;
    }
    if (obs->has_local3d && obs->local3d_view >= 0 && obs->local3d_view < obs->views && obs->view[obs->local3d_view].cam) {
        const MhCam* cam = obs->view[obs->local3d_view].cam;
        const MhView* vw = &obs->view[obs->local3d_view];
        float l = local3d_length(obs), k = l > 1e-3f ? m->hand_length / l : 1.0f;
        // the shape in the world's axes (camera to world: R^T), at the wrist
        float wp[MH_POINTS][3];
        for (int j = 0; j < MH_POINTS; j++) {
            float d[3];
            sub3(obs->local3d[j], obs->local3d[0], d);
            scale3(d, k);
            for (int r = 0; r < 3; r++) wp[j][r] = cam->R[r] * d[0] + cam->R[3 + r] * d[1] + cam->R[6 + r] * d[2];
        }
        float wrist[3];
        if (obs->has_wrist) {
            memcpy(wrist, obs->wrist, sizeof wrist);
        } else {
            // the depth from the hand's size in the image against its size in meters
            float s2 = 0, s3 = 0;
            int cnt = 0;
            for (int j = 1; j < MH_POINTS; j++) {
                if (vw->conf[j] < min_conf || vw->conf[0] < min_conf) continue;
                s2 += hypotf(vw->pt[j][0] - vw->pt[0][0], vw->pt[j][1] - vw->pt[0][1]);
                float d[3];
                sub3(obs->local3d[j], obs->local3d[0], d);
                s3 += hypotf(d[0], d[1]) * k;
                cnt++;
            }
            if (cnt < 5 || s2 < 1) return false;
            float z = cam->fx * s3 / s2;
            float xc = (vw->pt[0][0] - cam->cx) / cam->fx * z, yc = (vw->pt[0][1] - cam->cy) / cam->fy * z, d[3] = { xc, yc, z };
            float q[3] = { d[0] - cam->t[0], d[1] - cam->t[1], d[2] - cam->t[2] };
            for (int r = 0; r < 3; r++) wrist[r] = cam->R[r] * q[0] + cam->R[3 + r] * q[1] + cam->R[6 + r] * q[2];
        }
        for (int j = 0; j < MH_POINTS; j++) add3(wp[j], wrist, pts[j]);
        pose_from_points_masked(m, hand, pts, NULL, out);
        return true;
    }
    // only 2D points in one camera: try the 24 turns of a cube and keep the best fit
    const MhView* vw = NULL;
    for (int v = 0; v < obs->views && !vw; v++) {
        int c = 0;
        for (int j = 0; j < MH_POINTS; j++) c += obs->view[v].cam && obs->view[v].conf[j] >= min_conf;
        if (c >= 8 && obs->view[v].conf[0] >= min_conf) vw = &obs->view[v];
    }
    if (!vw && !obs->has_wrist) return false;
    if (obs->has_wrist) memcpy(out->wrist, obs->wrist, sizeof out->wrist);
    else {
        // the wrist's pixel at the depth the hand's size in the image gives
        const MhCam* cam = vw->cam;
        float span = 0;
        for (int j = 1; j < MH_POINTS; j++)
            if (vw->conf[j] >= min_conf) span = fmaxf(span, hypotf(vw->pt[j][0] - vw->pt[0][0], vw->pt[j][1] - vw->pt[0][1]));
        if (span < 2) return false;
        float z = cam->fx * 0.8f * m->hand_length / span;
        float d[3] = { (vw->pt[0][0] - cam->cx) / cam->fx * z - cam->t[0], (vw->pt[0][1] - cam->cy) / cam->fy * z - cam->t[1], z - cam->t[2] };
        for (int r = 0; r < 3; r++) out->wrist[r] = cam->R[r] * d[0] + cam->R[3 + r] * d[1] + cam->R[6 + r] * d[2];
    }
    if (!vw) return true;
    MhSolveOpts so;
    mh_solve_defaults(&so);
    so.iterations = 8, so.limits = true;
    float best = FLT_MAX;
    MhPose bp = *out;
    for (int c = 0; c < 24; c++) {
        // the cube's rotations: X to one of 6 axes, then Y to one of the 4 perpendicular to it
        static const float ax[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
        const float* X = ax[c / 4];
        int k = 0;
        float Y[3] = { 0, 0, 0 };
        for (int a = 0; a < 6; a++) {
            if (fabsf(dot3(ax[a], X)) > 0.5f) continue;
            if (k++ == c % 4) memcpy(Y, ax[a], sizeof Y);
        }
        float Z[3];
        cross3(X, Y, Z);
        float mat[9] = { X[0], Y[0], Z[0], X[1], Y[1], Z[1], X[2], Y[2], Z[2] };
        MhPose p = *out;
        mh_mat_to_quat(mat, p.rot);
        MhSolveStats st;
        mh_solve(m, hand, obs, NULL, &so, &p, &st);
        if (st.cost < best) best = st.cost, bp = p;
    }
    *out = bp;
    return true;
}

// --- Contacts ------------------------------------------------------------------------------------------------------

float mh_capsule_dist(const MhCollider* c, const float p[3], float surf[3], float normal[3]) {
    float ab[3], ap[3];
    sub3(c->b, c->a, ab), sub3(p, c->a, ap);
    float l2 = dot3(ab, ab), t = l2 > 1e-12f ? mh_clampf(dot3(ap, ab) / l2, 0, 1) : 0;
    float q[3] = { c->a[0] + ab[0] * t, c->a[1] + ab[1] * t, c->a[2] + ab[2] * t }, n[3];
    sub3(p, q, n);
    float d = len3(n);
    if (d < 1e-9f) n[0] = 0, n[1] = 0, n[2] = 1;
    else scale3(n, 1.0f / d);
    if (normal) memcpy(normal, n, sizeof n);
    if (surf)
        for (int k = 0; k < 3; k++) surf[k] = q[k] + n[k] * c->r;
    return d - c->r;
}

float mh_fit_sphere(const float (*p)[3], int n, float c[3], float* r) {
    // |x|^2 = 2 c.x + (r^2 - |c|^2): linear least squares in (c, k)
    if (n < 4) return FLT_MAX;
    double A[16] = { 0 }, b[4] = { 0 };
    for (int i = 0; i < n; i++) {
        double row[4] = { 2 * p[i][0], 2 * p[i][1], 2 * p[i][2], 1 }, y = dot3(p[i], p[i]);
        for (int a = 0; a < 4; a++) {
            for (int k = 0; k < 4; k++) A[a * 4 + k] += row[a] * row[k];
            b[a] += row[a] * y;
        }
    }
    if (!chol_solve(A, b, 4)) return FLT_MAX;
    c[0] = (float)b[0], c[1] = (float)b[1], c[2] = (float)b[2];
    double r2 = b[3] + dot3(c, c);
    if (r2 <= 0) return FLT_MAX;
    *r = (float)sqrt(r2);
    double s = 0;
    for (int i = 0; i < n; i++) {
        double e = dist3(p[i], c) - *r;
        s += e * e;
    }
    return (float)sqrt(s / n);
}

// --- The tracker ---------------------------------------------------------------------------------------------------

void mh_track_defaults(MhTrackOpts* o) {
    memset(o, 0, sizeof *o);
    mh_solve_defaults(&o->solve);
    o->solve.w_prior = 0.02f;
    o->min_cutoff_hz = 0.7f; // measured on the bench (mocap-hands): less jitter, the same error as 1.5 / 0.6
    o->beta = 0.5f;
    o->hold_seconds = 1.5f;
    o->blend_seconds = 0.4f;
    o->contact_dist = 0.010f;
    o->pinch_dist = 0.022f;
    o->contacts = o->objects = o->filter = true;
}

// The One Euro filter (Casiez et al. 2012) of one value
typedef struct Euro {
    float x, dx;
    bool init;
} Euro;
static float euro_alpha(float cutoff, float dt) {
    float tau = 1.0f / (2.0f * PI_F * cutoff);
    return 1.0f / (1.0f + tau / dt);
}
static float euro_step(Euro* e, float x, float dt, float min_cutoff, float beta) {
    if (!e->init || dt <= 0) {
        e->x = x, e->dx = 0, e->init = true;
        return x;
    }
    float dx = (x - e->x) / dt;
    float ad = euro_alpha(1.0f, dt);
    e->dx = e->dx + ad * (dx - e->dx);
    float a = euro_alpha(min_cutoff + beta * fabsf(e->dx), dt);
    e->x = e->x + a * (x - e->x);
    return e->x;
}

// One step of the One Euro filter on a rotation: from prev toward q by the speed-dependent alpha
static void slerp_toward(const float prev[4], const float q[4], float dt, float min_cutoff, float beta, float out[4]) {
    float c[4], d[4], lv[3], dq[4];
    quat_conj(prev, c);
    mh_quat_mul(c, q, d);
    quat_log(d, lv);
    float a = euro_alpha(min_cutoff + beta * len3(lv) / dt, dt);
    scale3(lv, a);
    quat_exp(lv, dq);
    mh_quat_mul(prev, dq, out);
    quat_norm(out);
}

// The contacts' state between frames: the pinch (hysteresis), the held object (fixed in the hand's frame), the fingers'
// curl (a grasp is found only when the hand is still; the object is let go when a finger closes through it)
typedef struct ContactState {
    bool pinch_on;
    int pinch_f;
    float object[4];     // center in the hand's frame (from the wrist), the object's surface radius (0: none)
    float curl0[5];      // the fingers' curl when it was found
    float prev_curl[5]; // smoothed
    int still;           // frames the curl has stayed still
} ContactState;

#define EURO_N (MH_ANGLES + 6) // the angles, the wrist (3), the rotation (a rotation vector from the last output: 3)

struct MhTracker {
    MhHandModel m;
    int hand;
    MhTrackOpts o;
    bool have;            // a pose exists
    MhPose last;          // the last output (filtered)
    MhPose last_raw;      // the last solve
    MhPose held_from;     // the pose when the hand was lost (or when it came back: the blend's start)
    double last_t, lost_t, back_t;
    bool lost, blending;
    Euro e[EURO_N];
    ContactState cs;
};

MhTracker* mh_tracker_new(const MhHandModel* m, int hand, const MhTrackOpts* o) {
    MhTracker* t = calloc(1, sizeof *t);
    if (!t) return NULL;
    t->m = *m, t->hand = hand;
    if (o) t->o = *o;
    else mh_track_defaults(&t->o);
    return t;
}
void mh_tracker_free(MhTracker* t) { free(t); }
void mh_tracker_reset(MhTracker* t) {
    MhHandModel m = t->m;
    int hand = t->hand;
    MhTrackOpts o = t->o;
    memset(t, 0, sizeof *t);
    t->m = m, t->hand = hand, t->o = o;
}

static int count_seen(const MhObs* obs, float min_conf, int* views_seen) {
    int n = 0, vs = 0;
    for (int j = 0; j < MH_POINTS; j++) {
        bool s = obs->has_local3d && obs->local3d_conf >= min_conf;
        for (int v = 0; v < obs->views; v++)
            if (obs->view[v].cam && obs->view[v].conf[j] >= min_conf) s = true;
        n += s;
    }
    for (int v = 0; v < obs->views; v++) {
        int c = 0;
        for (int j = 0; j < MH_POINTS; j++) c += obs->view[v].cam && obs->view[v].conf[j] >= min_conf;
        vs += c >= 6;
    }
    if (views_seen) *views_seen = vs;
    return n;
}

static void lerp_pose(const MhPose* a, const MhPose* b, float t, MhPose* out) {
    MhPose r = *a;
    for (int k = 0; k < 3; k++) r.wrist[k] = a->wrist[k] + (b->wrist[k] - a->wrist[k]) * t;
    for (int i = 0; i < MH_ANGLES; i++) r.a[i] = a->a[i] + (b->a[i] - a->a[i]) * t;
    float ca[4], d[4], lv[3], dq[4];
    quat_conj(a->rot, ca);
    mh_quat_mul(ca, b->rot, d);
    quat_log(d, lv);
    scale3(lv, t);
    quat_exp(lv, dq);
    mh_quat_mul(a->rot, dq, r.rot);
    quat_norm(r.rot);
    *out = r;
}

static void relaxed_pose(const MhPose* from, MhPose* out) {
    *out = *from;
    for (int i = 0; i < MH_ANGLES; i++) out->a[i] = DEG(k_relaxed[i]);
}


static int contacts(const MhHandModel* m, int hand, const MhTrackOpts* o, const MhPose* P, const MhCollider* cols, int ncols,
                    ContactState* cs, MhHandResult* out, MhSolveOpts* so) {
    float pts[MH_POINTS][3];
    mh_pose_points(m, hand, P, pts, NULL);
    static const int tips[5] = { 4, 8, 12, 16, 20 };
    int nt = 0;
    out->contact = 0, out->pinch_finger = 0;
    for (int i = 0; i < 6; i++) out->contact_id[i] = -1;
    memset(out->object, 0, sizeof out->object);
    float rt = m->tip_radius, L = m->hand_length;
    // the palm's surface point: the middle of the palm, out on the palmar side
    float rot[4], Z[3], zax[3] = { 0, 0, 1 }, palm[3] = { 0, 0, 0 };
    memcpy(rot, P->rot, sizeof rot);
    mh_quat_rotate(rot, zax, Z);
    static const int pp[5] = { 0, 5, 9, 13, 17 };
    for (int i = 0; i < 5; i++) add3(palm, pts[pp[i]], palm);
    scale3(palm, 0.2f);
    for (int k = 0; k < 3; k++) palm[k] += Z[k] * 0.012f * L / 0.185f;
    // the body and the scene's objects
    for (int c = 0; c < ncols && cols; c++) {
        for (int i = 0; i < 6; i++) {
            const float* p = i < 5 ? pts[tips[i]] : palm;
            float surf[3], nrm[3], d = mh_capsule_dist(&cols[c], p, surf, nrm) - (i < 5 ? rt : 0.0f);
            if (d < o->contact_dist && out->contact_id[i] < 0) {
                out->contact |= 1u << i, out->contact_id[i] = cols[c].id;
                // touching: on the surface (nothing goes through the body; a near miss closes)
                if (so && nt < 12) {
                    float target[3];
                    for (int k = 0; k < 3; k++) target[k] = surf[k] + nrm[k] * (i < 5 ? rt : 0.0f);
                    if (i < 5) {
                        so->target_point[nt] = tips[i];
                        memcpy(so->target_pos[nt], target, sizeof target);
                        so->target_w[nt++] = d < 0 ? 4.0f : 1.0f;
                    } else {
                        // the palm: the wrist and the MCPs move by the same push
                        for (int q = 0; q < 5 && nt < 16; q++) {
                            so->target_point[nt] = pp[q];
                            for (int k = 0; k < 3; k++) so->target_pos[nt][k] = pts[pp[q]][k] + (target[k] - palm[k]);
                            so->target_w[nt++] = d < 0 ? 2.0f : 0.5f;
                        }
                    }
                }
            }
        }
    }
    // the pinch: the thumb's tip on another fingertip (closed to two pads)
    int best = 0;
    float bd = FLT_MAX;
    for (int f = 1; f < 5; f++) {
        float d = dist3(pts[4], pts[tips[f]]);
        if (d < bd) bd = d, best = f;
    }
    float enter = o->pinch_dist, leave = o->pinch_dist * 1.35f;
    if (cs->pinch_on ? (bd < leave && best == cs->pinch_f) : bd < enter) {
        cs->pinch_on = true, cs->pinch_f = best;
        out->contact |= MH_C_PINCH | MH_C_THUMB | (1u << best);
        out->pinch_finger = best;
        if (so && nt + 2 <= 16) {
            float mid[3], dir[3];
            add3(pts[4], pts[tips[best]], mid);
            scale3(mid, 0.5f);
            sub3(pts[4], pts[tips[best]], dir);
            if (!norm3(dir)) dir[0] = 1, dir[1] = dir[2] = 0;
            for (int s = 0; s < 2; s++) {
                so->target_point[nt] = s == 0 ? 4 : tips[best];
                for (int k = 0; k < 3; k++) so->target_pos[nt][k] = mid[k] + dir[k] * rt * (s == 0 ? 1.0f : -1.0f);
                so->target_w[nt++] = 2.0f;
            }
        }
    } else {
        cs->pinch_on = false, cs->pinch_f = 0;
    }
    // a held object: found when a grasping hand (every finger curled, the tips away from the palm) has its tips and
    // palm on a sphere while the hand is still; from then on it stays fixed in the hand's frame (the fingers that open
    // leave it), let go when fewer than three fingertips touch it, one sinks into it, a finger closes 25 degrees past
    // its grasp, or a pinch starts
    if (o->objects) {
        float curl[5];
        for (int f = 0; f < 5; f++) {
            const float* g = f == 0 ? P->a : P->a + MHA_FINGER0 + 4 * (f - 1);
            curl[f] = f == 0 ? g[MHA_THUMB_CMC_FLEX] + g[MHA_THUMB_MCP_FLEX] : g[MHA_MCP_FLEX] + g[MHA_PIP_FLEX];
        }
        // still: the curl smoothed (the live solve is not filtered yet) hardly moves
        float moved = 0;
        for (int f = 0; f < 5; f++) {
            float sm = cs->still || cs->prev_curl[f] != 0 ? 0.6f * cs->prev_curl[f] + 0.4f * curl[f] : curl[f];
            moved = fmaxf(moved, fabsf(sm - cs->prev_curl[f]));
            cs->prev_curl[f] = sm;
        }
        cs->still = moved < DEG(3) ? cs->still + 1 : 0;
        bool had = cs->object[3] > 0;
        bool through = false;
        for (int f = 1; f < 5 && had; f++)
            if (curl[f] > cs->curl0[f] + DEG(25)) through = true;
        if (had && (through || cs->pinch_on)) cs->object[3] = 0, had = false;
        if (!had && !cs->pinch_on && cs->still >= 5) {
            float tipd = 0;
            bool curled = true;
            for (int f = 1; f < 5; f++) {
                const float* g = P->a + MHA_FINGER0 + 4 * (f - 1);
                float c = g[MHA_MCP_FLEX] + g[MHA_PIP_FLEX];
                if (c < DEG(40) || c > DEG(150)) curled = false;
                tipd += dist3(pts[tips[f]], palm) / 4.0f;
            }
            float sp[6][3], c[3], r = 0;
            for (int i = 0; i < 5; i++) memcpy(sp[i], pts[tips[i]], sizeof sp[i]);
            memcpy(sp[5], palm, sizeof sp[5]);
            float rms = curled && tipd > 0.25f * L ? mh_fit_sphere((const float(*)[3])sp, 6, c, &r) : FLT_MAX;
            if (rms < 0.15f * r && r > 0.10f * L && r < 0.5f * L) {
                float cr[4], d[3];
                quat_conj(P->rot, cr);
                sub3(c, P->wrist, d);
                mh_quat_rotate(cr, d, cs->object);
                cs->object[3] = r - rt; // the object's surface (the tips are the pads' centers)
                memcpy(cs->curl0, curl, sizeof curl);
                had = true;
            }
        }
        if (had) {
            float c[3];
            mh_quat_rotate(P->rot, cs->object, c);
            add3(c, P->wrist, c);
            MhCollider ball = { { c[0], c[1], c[2] }, { c[0], c[1], c[2] }, cs->object[3], -2, MH_COL_OBJECT };
            int touching = 0, nt0 = nt;
            bool sunk = false;
            uint32_t bits = 0;
            for (int i = 0; i < 6; i++) {
                const float* p = i < 5 ? pts[tips[i]] : palm;
                float surf[3], nrm[3], d = mh_capsule_dist(&ball, p, surf, nrm) - (i < 5 ? rt : 0.0f);
                if (i < 5 && d < -1.5f * o->contact_dist) sunk = true;
                if (d >= o->contact_dist || out->contact_id[i] >= 0) continue;
                bits |= 1u << i, touching += i < 5;
                if (so && i < 5 && nt < 16) {
                    so->target_point[nt] = tips[i];
                    for (int k = 0; k < 3; k++) so->target_pos[nt][k] = surf[k] + nrm[k] * rt;
                    so->target_w[nt++] = 1.0f;
                }
            }
            if (touching >= 3 && !sunk) {
                out->contact |= bits;
                for (int i = 0; i < 6; i++)
                    if (bits & (1u << i)) out->contact_id[i] = -2;
                memcpy(out->object, c, sizeof c), out->object[3] = cs->object[3];
            } else {
                cs->object[3] = 0, nt = nt0; // let go
            }
        }
    }
    return nt;
}

static void fill_result(const MhHandModel* m, int hand, const MhPose* P, MhHandResult* out) {
    out->pose = *P;
    mh_pose_points(m, hand, P, out->pts, NULL);
    local_rots(hand, P->a, out->local);
}

void mh_tracker_step(MhTracker* t, double time, const MhObs* obs, const MhCollider* cols, int ncols, MhHandResult* out) {
    double t0 = tl_time_seconds();
    memset(out, 0, sizeof *out);
    out->t = time;
    const MhTrackOpts* o = &t->o;
    int vs = 0, seen = count_seen(obs, o->solve.min_conf, &vs);
    bool visible = seen >= 6 && (vs >= 1 || obs->has_local3d);
    float dt = t->have ? (float)(time - t->last_t) : 0.0f;
    if (dt <= 0) dt = 1.0f / 30.0f;
    ContactState cs = t->cs;
    if (visible) {
        MhPose pose;
        bool fresh = !t->have || (t->lost && time - t->lost_t > o->hold_seconds);
        if (fresh) {
            if (!mh_initial_pose(&t->m, t->hand, obs, o->solve.min_conf, &pose)) {
                if (t->have) pose = t->last_raw;
                else {
                    visible = false;
                    goto held;
                }
            }
        } else {
            pose = t->last_raw;
            if (obs->has_wrist && t->lost) memcpy(pose.wrist, obs->wrist, sizeof pose.wrist);
        }
        // a hand back from hidden: its place and turn from the observations, its fingers from before
        if (!fresh && t->lost) {
            MhPose init;
            if (mh_initial_pose(&t->m, t->hand, obs, o->solve.min_conf, &init)) {
                memcpy(pose.wrist, init.wrist, sizeof pose.wrist);
                memcpy(pose.rot, init.rot, sizeof pose.rot);
            }
        }
        MhPose prior = t->have ? t->last_raw : pose;
        MhSolveOpts so = o->solve;
        mh_solve(&t->m, t->hand, obs, t->have && !fresh ? &prior : NULL, &so, &pose, NULL);
        t->last_raw = pose;
        // the filter: the angles and the wrist by One Euro; the rotation by the same on its rotation vector
        MhPose f = pose;
        if (o->filter && t->have && !t->lost) {
            for (int i = 0; i < MH_ANGLES; i++) f.a[i] = euro_step(&t->e[i], pose.a[i], dt, o->min_cutoff_hz, o->beta);
            for (int k = 0; k < 3; k++)
                f.wrist[k] = euro_step(&t->e[MH_ANGLES + k], pose.wrist[k] / t->m.hand_length, dt, o->min_cutoff_hz, o->beta * 4) *
                             t->m.hand_length;
            slerp_toward(t->last.rot, pose.rot, dt, o->min_cutoff_hz, o->beta, f.rot);
        } else {
            for (int i = 0; i < MH_ANGLES; i++) t->e[i].init = false, euro_step(&t->e[i], pose.a[i], dt, 1, 0);
            for (int k = 0; k < 3; k++) t->e[MH_ANGLES + k].init = false, euro_step(&t->e[MH_ANGLES + k], pose.wrist[k] / t->m.hand_length, dt, 1, 0);
        }
        // coming back from hidden: blend from the held pose
        if (t->lost) {
            t->lost = false, t->blending = true, t->back_t = time, t->held_from = t->last;
        }
        if (t->blending) {
            float k = o->blend_seconds > 0 ? (float)((time - t->back_t) / o->blend_seconds) : 1.0f;
            if (k >= 1) t->blending = false;
            else {
                k = k * k * (3 - 2 * k);
                lerp_pose(&t->held_from, &f, k, &f);
            }
        }
        // the contacts on the filtered pose (a still hand is a grasp); touching surfaces pull it by a short solve
        if (o->contacts) {
            MhSolveOpts s2 = o->solve;
            s2.targets = 0;
            int nt = contacts(&t->m, t->hand, o, &f, cols, ncols, &cs, out, &s2);
            if (nt > 0) {
                MhPose pr = f;
                s2.targets = nt, s2.iterations = 6, s2.w_prior = 0.5f;
                mh_solve(&t->m, t->hand, obs, &pr, &s2, &f, NULL);
            }
        } else {
            cs.pinch_on = false;
        }
        t->last = f, t->have = true, t->last_t = time;
        fill_result(&t->m, t->hand, &f, out);
        out->state = seen >= MH_POINTS - 2 ? MH_SEEN : MH_PARTIAL;
        out->conf = (float)seen / (float)MH_POINTS;
    } else {
    held:
        if (!t->have) {
            out->state = MH_HELD, out->conf = 0;
            return;
        }
        if (!t->lost) t->lost = true, t->lost_t = time, t->held_from = t->last;
        MhPose h = t->held_from;
        // the wrist follows the body when the body knows it
        if (obs->has_wrist) {
            float d[3];
            sub3(obs->wrist, h.wrist, d);
            add3(h.wrist, d, h.wrist);
        }
        float age = (float)(time - t->lost_t);
        if (age > o->hold_seconds) { // a long hold eases to a relaxed hand (1 s)
            float k = mh_clampf(age - o->hold_seconds, 0, 1);
            k = k * k * (3 - 2 * k);
            MhPose rx;
            relaxed_pose(&h, &rx);
            lerp_pose(&h, &rx, k, &h);
        }
        t->last = h, t->last_t = time;
        fill_result(&t->m, t->hand, &h, out);
        out->state = MH_HELD;
        out->conf = 0;
        if (o->contacts) contacts(&t->m, t->hand, o, &h, cols, ncols, &cs, out, NULL);
    }
    t->cs = cs;
    out->solve_ms = (float)((tl_time_seconds() - t0) * 1000.0);
}

// --- Offline -----------------------------------------------------------------------------------------------------------

// Zero lag: the One Euro forward and backward, averaged (each lags the other way)
static void smooth_track(float* x, const double* times, int n, int stride, float min_cutoff, float beta) {
    float* f = malloc(sizeof(float) * (size_t)n * 2);
    if (!f) return;
    float* b = f + n;
    Euro e = { 0 };
    for (int i = 0; i < n; i++) {
        float dt = i ? (float)(times[i] - times[i - 1]) : 0;
        f[i] = euro_step(&e, x[(size_t)i * stride], dt > 0 ? dt : 1.0f / 30, min_cutoff, beta);
    }
    e.init = false;
    for (int i = n - 1; i >= 0; i--) {
        float dt = i < n - 1 ? (float)(times[i + 1] - times[i]) : 0;
        b[i] = euro_step(&e, x[(size_t)i * stride], dt > 0 ? dt : 1.0f / 30, min_cutoff, beta);
    }
    for (int i = 0; i < n; i++) x[(size_t)i * stride] = 0.5f * (f[i] + b[i]);
    free(f);
}

void mh_track_offline(const MhHandModel* m, int hand, const MhTrackOpts* o, const double* times, const MhObs* obs, int frames,
                      MhCollidersFn cols_fn, void* user, MhHandResult* out) {
    if (frames <= 0) return;
    MhTrackOpts def;
    if (!o) mh_track_defaults(&def), o = &def;
    bool* vis = calloc((size_t)frames, sizeof(bool));
    MhPose* raw = calloc((size_t)frames, sizeof(MhPose));
    MhCollider* cols = malloc(sizeof(MhCollider) * MH_MAX_COLLIDERS);
    if (!vis || !raw || !cols) {
        free(vis), free(raw), free(cols);
        return;
    }
    // 1. Each frame: the solve, the previous frame as a weak prior (no contacts yet: they come on the smoothed pose)
    MhTrackOpts oo = *o;
    oo.contacts = false;
    bool have = false;
    MhPose prev = { 0 };
    for (int f = 0; f < frames; f++) {
        double t0 = tl_time_seconds();
        memset(&out[f], 0, sizeof out[f]);
        out[f].t = times[f];
        int vs = 0, seen = count_seen(&obs[f], o->solve.min_conf, &vs);
        vis[f] = seen >= 6 && (vs >= 1 || obs[f].has_local3d);
        if (vis[f]) {
            MhPose p;
            if (have && f > 0 && vis[f - 1]) p = prev; // continuity: from the last frame
            else if (!mh_initial_pose(m, hand, &obs[f], o->solve.min_conf, &p)) {
                if (!have) {
                    vis[f] = false;
                    continue;
                }
                p = prev;
            }
            MhSolveOpts so = o->solve;
            mh_solve(m, hand, &obs[f], have && f > 0 && vis[f - 1] ? &prev : NULL, &so, &p, NULL);
            raw[f] = p, prev = p, have = true;
            out[f].state = seen >= MH_POINTS - 2 ? MH_SEEN : MH_PARTIAL;
            out[f].conf = (float)seen / (float)MH_POINTS;
        } else {
            out[f].state = MH_HELD;
        }
        out[f].solve_ms = (float)((tl_time_seconds() - t0) * 1000.0);
    }
    // 2. The hidden spans: bridged from both sides (a smooth step between the last pose before and the first after;
    //    only one side: held, easing to relaxed after hold_seconds); the wrist from the body when it knows
    for (int f = 0; f < frames;) {
        if (vis[f]) {
            f++;
            continue;
        }
        int a = f;
        while (f < frames && !vis[f]) f++;
        int b = f; // [a, b) hidden
        bool left = a > 0, right = b < frames;
        for (int i = a; i < b; i++) {
            MhPose p;
            if (left && right) {
                float k = (float)((times[i] - times[a - 1]) / (times[b] - times[a - 1]));
                k = k * k * (3 - 2 * k);
                lerp_pose(&raw[a - 1], &raw[b], k, &p);
            } else if (left || right) {
                const MhPose* s = left ? &raw[a - 1] : &raw[b];
                p = *s;
                float age = (float)fabs(times[i] - (left ? times[a - 1] : times[b]));
                if (age > o->hold_seconds) {
                    float k = mh_clampf(age - o->hold_seconds, 0, 1);
                    MhPose rx;
                    relaxed_pose(s, &rx);
                    lerp_pose(s, &rx, k * k * (3 - 2 * k), &p);
                }
            } else {
                mh_pose_rest(&p, NULL, NULL);
            }
            if (obs[i].has_wrist) memcpy(p.wrist, obs[i].wrist, sizeof p.wrist);
            raw[i] = p;
        }
    }
    // 3. Zero-lag smoothing of the angles and the wrist; the rotation by the same on its log around the first frame
    if (o->filter && frames > 2) {
        for (int i = 0; i < MH_ANGLES; i++) smooth_track(&raw[0].a[i], times, frames, (int)(sizeof(MhPose) / sizeof(float)), o->min_cutoff_hz, o->beta);
        float L = m->hand_length;
        for (int k = 0; k < 3; k++) {
            for (int f = 0; f < frames; f++) raw[f].wrist[k] /= L;
            smooth_track(&raw[0].wrist[k], times, frames, (int)(sizeof(MhPose) / sizeof(float)), o->min_cutoff_hz, o->beta * 4);
            for (int f = 0; f < frames; f++) raw[f].wrist[k] *= L;
        }
        // the rotation: the same filter as a slerp toward each frame, forward and backward, met halfway
        float(*qf)[4] = malloc(sizeof(float[4]) * (size_t)frames);
        if (qf) {
            for (int f = 0; f < frames; f++) {
                if (f == 0) {
                    memcpy(qf[0], raw[0].rot, sizeof qf[0]);
                    continue;
                }
                float dt = (float)(times[f] - times[f - 1]);
                slerp_toward(qf[f - 1], raw[f].rot, dt > 0 ? dt : 1.0f / 30, o->min_cutoff_hz, o->beta, qf[f]);
            }
            float qb[4], nb[4];
            memcpy(qb, raw[frames - 1].rot, sizeof qb);
            for (int f = frames - 1; f >= 0; f--) {
                if (f < frames - 1) {
                    float dt = (float)(times[f + 1] - times[f]);
                    slerp_toward(qb, raw[f].rot, dt > 0 ? dt : 1.0f / 30, o->min_cutoff_hz, o->beta, nb);
                    memcpy(qb, nb, sizeof qb);
                }
                float c[4], d[4], lv[3], dq[4];
                quat_conj(qf[f], c);
                mh_quat_mul(c, qb, d);
                quat_log(d, lv);
                scale3(lv, 0.5f);
                quat_exp(lv, dq);
                mh_quat_mul(qf[f], dq, raw[f].rot);
                quat_norm(raw[f].rot);
            }
            free(qf);
        }
    }
    // 4. The contacts on the smoothed poses: touching surfaces become targets of a short solve held near the pose
    ContactState cs = { 0 };
    for (int f = 0; f < frames; f++) {
        double t0 = tl_time_seconds();
        MhPose p = raw[f];
        int nc = cols_fn ? cols_fn(user, f, cols, MH_MAX_COLLIDERS) : 0;
        if (o->contacts) {
            MhSolveOpts s2 = o->solve;
            s2.targets = 0;
            MhHandResult tmp = { 0 };
            int nt = contacts(m, hand, o, &p, cols, nc, &cs, &tmp, &s2);
            if (nt > 0 && vis[f]) {
                MhPose prior = raw[f];
                s2.targets = nt, s2.iterations = 6, s2.w_prior = 0.5f;
                mh_solve(m, hand, &obs[f], &prior, &s2, &p, NULL);
            } else if (nt > 0) {
                MhObs none = { 0 };
                MhPose prior = raw[f];
                s2.targets = nt, s2.iterations = 6, s2.w_prior = 0.5f;
                mh_solve(m, hand, &none, &prior, &s2, &p, NULL);
            }
            int st = out[f].state;
            float conf = out[f].conf, ms = out[f].solve_ms;
            fill_result(m, hand, &p, &out[f]);
            out[f].contact = tmp.contact, out[f].pinch_finger = tmp.pinch_finger;
            memcpy(out[f].contact_id, tmp.contact_id, sizeof tmp.contact_id);
            memcpy(out[f].object, tmp.object, sizeof tmp.object);
            out[f].state = st, out[f].conf = conf, out[f].solve_ms = ms;
        } else {
            int st = out[f].state;
            float conf = out[f].conf, ms = out[f].solve_ms;
            fill_result(m, hand, &p, &out[f]);
            out[f].state = st, out[f].conf = conf, out[f].solve_ms = ms;
        }
        out[f].t = times[f];
        out[f].solve_ms += (float)((tl_time_seconds() - t0) * 1000.0);
    }
    free(vis), free(raw), free(cols);
}

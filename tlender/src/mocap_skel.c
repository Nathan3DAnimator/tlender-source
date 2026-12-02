// The mocap's skeleton solver (MC5; mocap_skel.h says what it does). Double precision inside, floats at the edges.
#include "mocap_skel.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

// --- The skeleton's shape -------------------------------------------------------------------------------------------
static const int k_parent[MBJ_COUNT] = {
    -1, MBJ_HIPS, MBJ_SPINE, MBJ_CHEST, MBJ_UPPER_CHEST, MBJ_NECK, MBJ_HEAD,
    MBJ_UPPER_CHEST, MBJ_L_SHOULDER, MBJ_L_UPPER_ARM, MBJ_L_LOWER_ARM, MBJ_L_HAND,
    MBJ_UPPER_CHEST, MBJ_R_SHOULDER, MBJ_R_UPPER_ARM, MBJ_R_LOWER_ARM, MBJ_R_HAND,
    MBJ_HIPS, MBJ_L_UPPER_LEG, MBJ_L_LOWER_LEG, MBJ_L_FOOT, MBJ_L_TOES,
    MBJ_HIPS, MBJ_R_UPPER_LEG, MBJ_R_LOWER_LEG, MBJ_R_FOOT, MBJ_R_TOES,
};
// The template (an adult 1.75 m tall; the bench's mannequin): offsets in the parent's frame, T pose.
static const float k_template[MBJ_COUNT][3] = {
    { 0, 0, 0.95f },     { 0, 0, 0.10f },  { 0, 0, 0.15f },  { 0, 0, 0.12f },  { 0, 0, 0.13f }, { 0, 0, 0.10f }, { 0, 0, 0.20f },
    { 0.03f, 0, 0.08f }, { 0.12f, 0, 0 },  { 0.27f, 0, 0 },  { 0.25f, 0, 0 },  { 0.18f, 0, 0 },
    { -0.03f, 0, 0.08f }, { -0.12f, 0, 0 }, { -0.27f, 0, 0 }, { -0.25f, 0, 0 }, { -0.18f, 0, 0 },
    { 0.09f, 0, -0.05f }, { 0, 0, -0.42f }, { 0, 0, -0.40f }, { 0, -0.13f, -0.06f }, { 0, -0.06f, 0 },
    { -0.09f, 0, -0.05f }, { 0, 0, -0.42f }, { 0, 0, -0.40f }, { 0, -0.13f, -0.06f }, { 0, -0.06f, 0 },
};
#define MSK_TEMPLATE_HEIGHT 1.75f
#define MSK_ANKLE_HEIGHT 0.08f // the template's ankle above the floor

int mocap_skel_parent(int j) { return j >= 0 && j < MBJ_COUNT ? k_parent[j] : -1; }
bool mocap_skel_is_tip(int j) {
    return j == MBJ_HEAD_TOP || j == MBJ_L_HAND_TIP || j == MBJ_R_HAND_TIP || j == MBJ_L_TOE_TIP || j == MBJ_R_TOE_TIP;
}
float mocap_skel_bone_length(const MocapActorProfile* p, int j) {
    if (j <= 0 || j >= MBJ_COUNT) return 0.0f;
    const float* o = p->offset[j];
    return sqrtf(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
}

// The height of a profile: its head's top in the rest pose, the floor under the ankles.
static float msk_rest_height(const MocapActorProfile* p) {
    float head = p->offset[MBJ_HIPS][2];
    static const int up[] = { MBJ_SPINE, MBJ_CHEST, MBJ_UPPER_CHEST, MBJ_NECK, MBJ_HEAD, MBJ_HEAD_TOP };
    for (int i = 0; i < 6; i++) head += p->offset[up[i]][2];
    return head;
}

// The hips' height from the legs (the ankle's own height scaled with the shin).
static void msk_set_hips_height(MocapActorProfile* p) {
    float shin = mocap_skel_bone_length(p, MBJ_L_FOOT);
    float ankle = MSK_ANKLE_HEIGHT * shin / 0.40f;
    p->offset[MBJ_HIPS][0] = p->offset[MBJ_HIPS][1] = 0.0f;
    p->offset[MBJ_HIPS][2] = -(p->offset[MBJ_L_UPPER_LEG][2] + p->offset[MBJ_L_LOWER_LEG][2] + p->offset[MBJ_L_FOOT][2]) + ankle;
}

void mocap_skel_profile_default(MocapActorProfile* p, float height) {
    memset(p, 0, sizeof *p);
    float s = height > 0.0f ? height / MSK_TEMPLATE_HEIGHT : 1.0f;
    for (int j = 0; j < MBJ_COUNT; j++)
        for (int k = 0; k < 3; k++) p->offset[j][k] = k_template[j][k] * s;
    p->height = height > 0.0f ? height : MSK_TEMPLATE_HEIGHT;
}

// --- Measuring an actor ---------------------------------------------------------------------------------------------
static int cmp_float(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

static float msk_median(float* v, int n) {
    if (n <= 0) return 0.0f;
    qsort(v, (size_t)n, sizeof(float), cmp_float);
    return n & 1 ? v[n / 2] : 0.5f * (v[n / 2 - 1] + v[n / 2]);
}

static const float* jt(const float* joints, int f, int j) { return &joints[((size_t)f * MBJ_COUNT + j) * 3]; }
static float cf(const float* conf, int f, int j) { return conf ? conf[(size_t)f * MBJ_COUNT + j] : 1.0f; }
static float dist3(const float* a, const float* b) {
    float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return sqrtf(dx * dx + dy * dy + dz * dz);
}

// The median over the confident frames of the distance between the points a0(+a1)/2 and b0(+b1)/2 (a1/b1 -1: single).
static int msk_measure(const float* joints, const float* conf, int frames, int a0, int a1, int b0, int b1, float* buf, float* out) {
    int n = 0;
    for (int f = 0; f < frames; f++) {
        int ids[4] = { a0, a1, b0, b1 };
        bool ok = true;
        for (int k = 0; k < 4; k++)
            if (ids[k] >= 0 && cf(conf, f, ids[k]) < 0.5f) ok = false;
        if (!ok) continue;
        float pa[3], pb[3];
        for (int k = 0; k < 3; k++) {
            pa[k] = a1 >= 0 ? 0.5f * (jt(joints, f, a0)[k] + jt(joints, f, a1)[k]) : jt(joints, f, a0)[k];
            pb[k] = b1 >= 0 ? 0.5f * (jt(joints, f, b0)[k] + jt(joints, f, b1)[k]) : jt(joints, f, b0)[k];
        }
        buf[n++] = dist3(pa, pb);
    }
    *out = msk_median(buf, n);
    return n;
}

bool mocap_skel_profile_measure(MocapActorProfile* p, const float* joints, const float* conf, int frames, float height) {
    mocap_skel_profile_default(p, 0.0f);
    if (!joints || frames <= 0) return false;
    float* buf = malloc((size_t)frames * sizeof(float));
    if (!buf) return false;
    // a measure: template distance between two (pairs of) joints -> the scale of some bones' offsets
    typedef struct { int a0, a1, b0, b1; int bones[6]; int nb; int axis; } Measure; // axis -1: whole offset, 0..2: one component
    static const Measure ms[] = {
        { MBJ_L_UPPER_LEG, -1, MBJ_L_LOWER_LEG, -1, { MBJ_L_LOWER_LEG }, 1, -1 },
        { MBJ_R_UPPER_LEG, -1, MBJ_R_LOWER_LEG, -1, { MBJ_R_LOWER_LEG }, 1, -1 },
        { MBJ_L_LOWER_LEG, -1, MBJ_L_FOOT, -1, { MBJ_L_FOOT }, 1, -1 },
        { MBJ_R_LOWER_LEG, -1, MBJ_R_FOOT, -1, { MBJ_R_FOOT }, 1, -1 },
        { MBJ_L_FOOT, -1, MBJ_L_TOE_TIP, -1, { MBJ_L_TOES, MBJ_L_TOE_TIP }, 2, -1 },
        { MBJ_R_FOOT, -1, MBJ_R_TOE_TIP, -1, { MBJ_R_TOES, MBJ_R_TOE_TIP }, 2, -1 },
        { MBJ_L_UPPER_ARM, -1, MBJ_L_LOWER_ARM, -1, { MBJ_L_LOWER_ARM }, 1, -1 },
        { MBJ_R_UPPER_ARM, -1, MBJ_R_LOWER_ARM, -1, { MBJ_R_LOWER_ARM }, 1, -1 },
        { MBJ_L_LOWER_ARM, -1, MBJ_L_HAND, -1, { MBJ_L_HAND }, 1, -1 },
        { MBJ_R_LOWER_ARM, -1, MBJ_R_HAND, -1, { MBJ_R_HAND }, 1, -1 },
        { MBJ_L_HAND, -1, MBJ_L_HAND_TIP, -1, { MBJ_L_HAND_TIP }, 1, -1 },
        { MBJ_R_HAND, -1, MBJ_R_HAND_TIP, -1, { MBJ_R_HAND_TIP }, 1, -1 },
        { MBJ_L_UPPER_LEG, -1, MBJ_R_UPPER_LEG, -1, { MBJ_L_UPPER_LEG, MBJ_R_UPPER_LEG }, 2, 0 },
        { MBJ_L_UPPER_ARM, -1, MBJ_R_UPPER_ARM, -1, { MBJ_L_SHOULDER, MBJ_R_SHOULDER, MBJ_L_UPPER_ARM, MBJ_R_UPPER_ARM }, 4, 0 },
        { MBJ_L_UPPER_LEG, MBJ_R_UPPER_LEG, MBJ_L_UPPER_ARM, MBJ_R_UPPER_ARM,
          { MBJ_SPINE, MBJ_CHEST, MBJ_UPPER_CHEST, MBJ_L_SHOULDER, MBJ_R_SHOULDER }, 5, 2 },
        { MBJ_L_UPPER_ARM, MBJ_R_UPPER_ARM, MBJ_HEAD, -1, { MBJ_NECK, MBJ_HEAD }, 2, 2 },
        { MBJ_HEAD, -1, MBJ_HEAD_TOP, -1, { MBJ_HEAD_TOP }, 1, -1 },
    };
    int nm = (int)(sizeof ms / sizeof ms[0]);
    // the template's distances: its own joints in the T pose
    float rest[MBJ_COUNT * 3];
    float idq[MBJ_COUNT][4];
    for (int j = 0; j < MBJ_COUNT; j++) idq[j][0] = 1, idq[j][1] = idq[j][2] = idq[j][3] = 0;
    float zero[3] = { 0, 0, 0 };
    mocap_skel_fk(p, zero, (const float (*)[4])idq, rest);
    float scale_sum = 0.0f;
    int scale_n = 0, used_max = 0;
    float ratio[sizeof ms / sizeof ms[0]];
    int count[sizeof ms / sizeof ms[0]];
    for (int i = 0; i < nm; i++) {
        const Measure* m = &ms[i];
        float pa[3], pb[3];
        for (int k = 0; k < 3; k++) {
            pa[k] = m->a1 >= 0 ? 0.5f * (rest[m->a0 * 3 + k] + rest[m->a1 * 3 + k]) : rest[m->a0 * 3 + k];
            pb[k] = m->b1 >= 0 ? 0.5f * (rest[m->b0 * 3 + k] + rest[m->b1 * 3 + k]) : rest[m->b0 * 3 + k];
        }
        float dt = dist3(pa, pb), dm = 0.0f;
        count[i] = msk_measure(joints, conf, frames, m->a0, m->a1, m->b0, m->b1, buf, &dm);
        ratio[i] = count[i] >= 10 && dt > 1e-4f ? dm / dt : 0.0f;
        if (ratio[i] > 0.3f && ratio[i] < 3.0f) scale_sum += ratio[i], scale_n++;
        else ratio[i] = 0.0f;
        if (count[i] > used_max) used_max = count[i];
    }
    free(buf);
    float overall = scale_n ? scale_sum / (float)scale_n : (height > 0.0f ? height / MSK_TEMPLATE_HEIGHT : 1.0f);
    // the left and the right of the paired measures averaged (an actor is symmetric; it halves the noise)
    for (int i = 0; i + 1 < 12; i += 2) {
        float a = ratio[i], b = ratio[i + 1];
        float r = a > 0 && b > 0 ? 0.5f * (a + b) : a > 0 ? a : b;
        ratio[i] = ratio[i + 1] = r;
    }
    // every offset starts at the overall scale; the measured bones take their own
    for (int j = 0; j < MBJ_COUNT; j++)
        for (int k = 0; k < 3; k++) p->offset[j][k] = k_template[j][k] * overall;
    for (int i = 0; i < nm; i++) {
        if (ratio[i] <= 0.0f) continue;
        const Measure* m = &ms[i];
        for (int b = 0; b < m->nb; b++) {
            int j = m->bones[b];
            if (m->axis < 0)
                for (int k = 0; k < 3; k++) p->offset[j][k] = k_template[j][k] * ratio[i];
            else
                p->offset[j][m->axis] = k_template[j][m->axis] * ratio[i];
            p->measured[j] = true;
        }
    }
    // the torso measure covers the hips -> shoulders height: the legs' -0.05 of the template stays at the overall scale
    msk_set_hips_height(p);
    p->frames_used = used_max;
    p->height = height > 0.0f ? height : msk_rest_height(p);
    bool limbs = ratio[0] > 0 && ratio[2] > 0 && ratio[6] > 0 && ratio[8] > 0;
    return limbs;
}

// --- Quaternions (double, w x y z) ----------------------------------------------------------------------------------
typedef struct { double w, x, y, z; } dq;
static dq dq_id(void) { dq q = { 1, 0, 0, 0 }; return q; }
static dq dq_mul(dq a, dq b) {
    dq r = { a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
             a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w };
    return r;
}
static dq dq_conj(dq a) { dq r = { a.w, -a.x, -a.y, -a.z }; return r; }
static dq dq_norm(dq a) {
    double l = sqrt(a.w * a.w + a.x * a.x + a.y * a.y + a.z * a.z);
    if (l < 1e-300) return dq_id();
    dq r = { a.w / l, a.x / l, a.y / l, a.z / l };
    return r;
}
static void dq_rot(dq q, const double* v, double* out) {
    // v' = q v q*
    double tx = 2 * (q.y * v[2] - q.z * v[1]), ty = 2 * (q.z * v[0] - q.x * v[2]), tz = 2 * (q.x * v[1] - q.y * v[0]);
    out[0] = v[0] + q.w * tx + (q.y * tz - q.z * ty);
    out[1] = v[1] + q.w * ty + (q.z * tx - q.x * tz);
    out[2] = v[2] + q.w * tz + (q.x * ty - q.y * tx);
}
static dq dq_exp(const double* v) {
    double th = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    double s = th > 1e-12 ? sin(0.5 * th) / th : 0.5;
    dq r = { cos(0.5 * th), v[0] * s, v[1] * s, v[2] * s };
    return r;
}
static void dq_log(dq q, double* v) {
    if (q.w < 0) q.w = -q.w, q.x = -q.x, q.y = -q.y, q.z = -q.z;
    double s = sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
    double th = 2.0 * atan2(s, q.w);
    double k = s > 1e-12 ? th / s : 2.0;
    v[0] = q.x * k, v[1] = q.y * k, v[2] = q.z * k;
}
// The shortest rotation taking unit a to unit b.
static dq dq_between(const double* a, const double* b) {
    double c[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
    double d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    if (d < -0.999999) { // opposite: any perpendicular axis
        double ax[3] = { 0, -a[2], a[1] };
        if (fabs(a[0]) > 0.9) ax[0] = -a[1], ax[1] = a[0], ax[2] = 0;
        double l = sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
        dq r = { 0, ax[0] / l, ax[1] / l, ax[2] / l };
        return r;
    }
    dq r = { 1 + d, c[0], c[1], c[2] };
    return dq_norm(r);
}
static dq dq_from_f(const float* q) { dq r = { q[0], q[1], q[2], q[3] }; return dq_norm(r); }
static void dq_to_f(dq q, float* out) { out[0] = (float)q.w, out[1] = (float)q.x, out[2] = (float)q.y, out[3] = (float)q.z; }

// --- Forward kinematics ---------------------------------------------------------------------------------------------
typedef struct Pose {
    double root[3];
    dq rot[MBJ_COUNT];
} Pose;

// joints (MBJ_COUNT * 3) and global rotations of a pose (the joints are in parent-before-child order).
static void pose_fk(const double (*off)[3], const Pose* ps, double* joints, dq* G) {
    for (int j = 0; j < MBJ_COUNT; j++) {
        int p = k_parent[j];
        if (p < 0) {
            G[j] = ps->rot[j];
            for (int k = 0; k < 3; k++) joints[j * 3 + k] = ps->root[k];
            continue;
        }
        double d[3];
        dq_rot(G[p], off[j], d);
        for (int k = 0; k < 3; k++) joints[j * 3 + k] = joints[p * 3 + k] + d[k];
        G[j] = dq_mul(G[p], ps->rot[j]);
    }
}

void mocap_skel_fk(const MocapActorProfile* p, const float root[3], const float (*rot)[4], float* joints) {
    double off[MBJ_COUNT][3], jd[MBJ_COUNT * 3];
    dq G[MBJ_COUNT];
    Pose ps;
    for (int j = 0; j < MBJ_COUNT; j++) {
        for (int k = 0; k < 3; k++) off[j][k] = p->offset[j][k];
        ps.rot[j] = dq_from_f(rot[j]);
    }
    for (int k = 0; k < 3; k++) ps.root[k] = root[k];
    pose_fk((const double (*)[3])off, &ps, jd, G);
    for (int i = 0; i < MBJ_COUNT * 3; i++) joints[i] = (float)jd[i];
}

// --- The fit of one frame -------------------------------------------------------------------------------------------
// The bones that rotate (every joint but the tips), their parameters: the root's place (3) then 3 per bone.
static int g_bones[MBJ_COUNT], g_nbones = -1;
static void msk_bones_init(void) {
    if (g_nbones >= 0) return;
    int n = 0;
    for (int j = 0; j < MBJ_COUNT; j++)
        if (!mocap_skel_is_tip(j)) g_bones[n++] = j;
    g_nbones = n;
}
#define MSK_MAXP (3 + 3 * MBJ_COUNT)
#define MSK_MAXR (3 * MBJ_COUNT + 200)

typedef struct FitCtx {
    double off[MBJ_COUNT][3];
    const float* x;       // MBJ_COUNT * 3 given joints
    double w[MBJ_COUNT];  // their weights (confidence, 0: free)
    const MocapSkelSettings* s;
    bool has_prev;
    Pose prev;
    double *r0, *r1, *Jm, *A, *JtJ, *g; // the solver's buffers (ctx_init)
} FitCtx;

// The hinge axis of a joint and its range (radians, about that axis); the other two axes are held near 0.
typedef struct Hinge { int joint, axis; double lo, hi; } Hinge;
static const Hinge k_hinges[] = {
    { MBJ_L_LOWER_LEG, 0, -0.05, 2.6 },  { MBJ_R_LOWER_LEG, 0, -0.05, 2.6 },
    { MBJ_L_LOWER_ARM, 2, -2.7, 0.05 },  { MBJ_R_LOWER_ARM, 2, -0.05, 2.7 },
};

static int fit_residuals(const FitCtx* c, const Pose* ps, double* r) {
    double J[MBJ_COUNT * 3];
    dq G[MBJ_COUNT];
    pose_fk(c->off, ps, J, G);
    int n = 0;
    for (int j = 0; j < MBJ_COUNT; j++) {
        if (c->w[j] <= 0.0) continue;
        double sw = sqrt(c->w[j]);
        for (int k = 0; k < 3; k++) r[n++] = sw * (J[j * 3 + k] - c->x[j * 3 + k]);
    }
    if (!c->s->limits) goto floor_terms;
    // hinges: the elbow and the knee bend about one axis, within a range; the forearm may twist about its own axis
    for (size_t h = 0; h < sizeof k_hinges / sizeof k_hinges[0]; h++) {
        double v[3];
        dq_log(ps->rot[k_hinges[h].joint], v);
        int a = k_hinges[h].axis;
        bool arm = k_hinges[h].joint == MBJ_L_LOWER_ARM || k_hinges[h].joint == MBJ_R_LOWER_ARM;
        for (int k = 0; k < 3; k++) {
            if (k == a) {
                double e = v[k] < k_hinges[h].lo ? v[k] - k_hinges[h].lo : v[k] > k_hinges[h].hi ? v[k] - k_hinges[h].hi : 0.0;
                r[n++] = 0.5 * e;
            } else {
                r[n++] = (arm && k == 0 ? 0.01 : 0.06) * v[k]; // the forearm's twist (about X) is free-ish
            }
        }
    }
    // the spine's pieces share the bend; the neck follows the head a little
    {
        static const int pairs[][2] = { { MBJ_SPINE, MBJ_CHEST }, { MBJ_CHEST, MBJ_UPPER_CHEST }, { MBJ_NECK, MBJ_HEAD } };
        static const double wt[] = { 0.12, 0.12, 0.04 };
        for (int i = 0; i < 3; i++) {
            double a[3], b[3];
            dq_log(ps->rot[pairs[i][0]], a);
            dq_log(ps->rot[pairs[i][1]], b);
            for (int k = 0; k < 3; k++) r[n++] = wt[i] * (a[k] - b[k]);
        }
    }
    // the clavicles and the toes move little; the spine pieces cannot bend much each
    {
        static const int js[] = { MBJ_L_SHOULDER, MBJ_R_SHOULDER, MBJ_L_TOES, MBJ_R_TOES, MBJ_SPINE, MBJ_CHEST, MBJ_UPPER_CHEST,
                                  MBJ_L_HAND, MBJ_R_HAND, MBJ_L_FOOT, MBJ_R_FOOT };
        static const double wt[] = { 0.05, 0.05, 0.04, 0.04, 0.02, 0.02, 0.02, 0.01, 0.01, 0.01, 0.01 };
        for (int i = 0; i < (int)(sizeof js / sizeof js[0]); i++) {
            double v[3];
            dq_log(ps->rot[js[i]], v);
            for (int k = 0; k < 3; k++) r[n++] = wt[i] * v[k];
        }
    }
floor_terms:
    if (c->s->use_floor) {
        static const int fj[] = { MBJ_L_FOOT, MBJ_R_FOOT, MBJ_L_TOES, MBJ_R_TOES, MBJ_L_TOE_TIP, MBJ_R_TOE_TIP };
        for (int i = 0; i < 6; i++) {
            double z = J[fj[i] * 3 + 2] - c->s->floor_z;
            r[n++] = z < 0.0 ? 2.0 * z : 0.0;
        }
    }
    // a faint pull toward the frame before (keeps the free joints from wandering)
    if (c->has_prev) {
        for (int b = 0; b < g_nbones; b++) {
            int j = g_bones[b];
            double v[3];
            dq_log(dq_mul(dq_conj(c->prev.rot[j]), ps->rot[j]), v);
            double wt = c->w[j] > 0.0 ? 0.002 : 0.01;
            for (int k = 0; k < 3; k++) r[n++] = wt * v[k];
        }
    }
    return n;
}

static double sumsq(const double* r, int n) {
    double s = 0;
    for (int i = 0; i < n; i++) s += r[i] * r[i];
    return s;
}

static void pose_step(const Pose* in, const double* d, Pose* out) {
    *out = *in;
    for (int k = 0; k < 3; k++) out->root[k] += d[k];
    for (int b = 0; b < g_nbones; b++) {
        int j = g_bones[b];
        out->rot[j] = dq_norm(dq_mul(in->rot[j], dq_exp(&d[3 + b * 3])));
    }
}

// Cholesky solve of an n x n SPD system (A destroyed); false when not definite.
static bool chol_solve(double* A, double* b, int n) {
    for (int j = 0; j < n; j++) {
        double s = A[j * n + j];
        for (int k = 0; k < j; k++) s -= A[j * n + k] * A[j * n + k];
        if (s <= 1e-18) return false;
        double l = sqrt(s);
        A[j * n + j] = l;
        for (int i = j + 1; i < n; i++) {
            double t = A[i * n + j];
            for (int k = 0; k < j; k++) t -= A[i * n + k] * A[j * n + k];
            A[i * n + j] = t / l;
        }
    }
    for (int i = 0; i < n; i++) {
        double t = b[i];
        for (int k = 0; k < i; k++) t -= A[i * n + k] * b[k];
        b[i] = t / A[i * n + i];
    }
    for (int i = n - 1; i >= 0; i--) {
        double t = b[i];
        for (int k = i + 1; k < n; k++) t -= A[k * n + i] * b[k];
        b[i] = t / A[i * n + i];
    }
    return true;
}

// Levenberg-Marquardt from *ps; returns the final cost.
static double fit_frame(FitCtx* c, Pose* ps, int iterations) {
    int np = 3 + 3 * g_nbones;
    double *r0 = c->r0, *r1 = c->r1, *Jm = c->Jm, *A = c->A, *g = c->g, *JtJ = c->JtJ;
    int nr = fit_residuals(c, ps, r0);
    double cost = sumsq(r0, nr), mu = 1e-3;
    for (int it = 0; it < iterations; it++) {
        // the Jacobian by forward differences
        const double eps = 1e-6;
        double d[MSK_MAXP];
        memset(d, 0, sizeof d);
        for (int p = 0; p < np; p++) {
            Pose q;
            d[p] = eps;
            pose_step(ps, d, &q);
            d[p] = 0;
            fit_residuals(c, &q, r1);
            for (int i = 0; i < nr; i++) Jm[(size_t)i * np + p] = (r1[i] - r0[i]) / eps;
        }
        for (int a = 0; a < np; a++) {
            double s = 0;
            for (int i = 0; i < nr; i++) s += Jm[(size_t)i * np + a] * r0[i];
            g[a] = s;
            for (int b = a; b < np; b++) {
                double t = 0;
                for (int i = 0; i < nr; i++) t += Jm[(size_t)i * np + a] * Jm[(size_t)i * np + b];
                JtJ[a * np + b] = JtJ[b * np + a] = t;
            }
        }
        bool improved = false;
        for (int tries = 0; tries < 6; tries++) {
            for (int k = 0; k < np * np; k++) A[k] = JtJ[k];
            for (int a = 0; a < np; a++) A[a * np + a] += mu * (JtJ[a * np + a] + 1e-6), d[a] = -g[a];
            if (!chol_solve(A, d, np)) {
                mu *= 10;
                continue;
            }
            Pose q;
            pose_step(ps, d, &q);
            int n2 = fit_residuals(c, &q, r1);
            double c2 = sumsq(r1, n2);
            if (c2 < cost) {
                double rel = (cost - c2) / (cost + 1e-30);
                *ps = q;
                memcpy(r0, r1, sizeof(double) * (size_t)n2);
                nr = n2;
                cost = c2;
                mu = fmax(mu * 0.3, 1e-7);
                improved = true;
                if (rel < 1e-6) it = iterations;
                break;
            }
            mu *= 10;
        }
        if (!improved) break;
    }
    return cost;
}

// A pose straight from the given joints: the hips' frame from the legs and the shoulders, each limb bone turned the
// shortest way onto its child's direction (the twist left as the parent's).
static void init_from_joints(const FitCtx* c, Pose* ps) {
    for (int j = 0; j < MBJ_COUNT; j++) ps->rot[j] = dq_id();
    const float* x = c->x;
    double ll[3], rl[3], la[3], ra[3];
    bool legs = c->w[MBJ_L_UPPER_LEG] > 0 && c->w[MBJ_R_UPPER_LEG] > 0, arms = c->w[MBJ_L_UPPER_ARM] > 0 && c->w[MBJ_R_UPPER_ARM] > 0;
    for (int k = 0; k < 3; k++) {
        ll[k] = x[MBJ_L_UPPER_LEG * 3 + k], rl[k] = x[MBJ_R_UPPER_LEG * 3 + k];
        la[k] = x[MBJ_L_UPPER_ARM * 3 + k], ra[k] = x[MBJ_R_UPPER_ARM * 3 + k];
    }
    double X[3] = { 1, 0, 0 }, Z[3] = { 0, 0, 1 }, hip_mid[3] = { 0, 0, 0 };
    if (legs || arms) {
        const double* a = legs ? ll : la;
        const double* b = legs ? rl : ra;
        for (int k = 0; k < 3; k++) X[k] = a[k] - b[k];
        if (legs && arms)
            for (int k = 0; k < 3; k++) Z[k] = 0.5 * (la[k] + ra[k]) - 0.5 * (ll[k] + rl[k]);
    }
    double lx = sqrt(X[0] * X[0] + X[1] * X[1] + X[2] * X[2]);
    for (int k = 0; k < 3; k++) X[k] /= lx > 1e-9 ? lx : 1;
    double dz = Z[0] * X[0] + Z[1] * X[1] + Z[2] * X[2];
    for (int k = 0; k < 3; k++) Z[k] -= dz * X[k];
    double lz = sqrt(Z[0] * Z[0] + Z[1] * Z[1] + Z[2] * Z[2]);
    if (lz < 1e-9) Z[0] = 0, Z[1] = 0, Z[2] = 1, lz = 1;
    for (int k = 0; k < 3; k++) Z[k] /= lz;
    double Y[3] = { Z[1] * X[2] - Z[2] * X[1], Z[2] * X[0] - Z[0] * X[2], Z[0] * X[1] - Z[1] * X[0] };
    // the rotation with columns X Y Z
    double m[9] = { X[0], Y[0], Z[0], X[1], Y[1], Z[1], X[2], Y[2], Z[2] };
    double tr = m[0] + m[4] + m[8];
    dq q;
    if (tr > 0) {
        double s = sqrt(tr + 1.0) * 2;
        q.w = 0.25 * s, q.x = (m[7] - m[5]) / s, q.y = (m[2] - m[6]) / s, q.z = (m[3] - m[1]) / s;
    } else if (m[0] > m[4] && m[0] > m[8]) {
        double s = sqrt(1.0 + m[0] - m[4] - m[8]) * 2;
        q.w = (m[7] - m[5]) / s, q.x = 0.25 * s, q.y = (m[1] + m[3]) / s, q.z = (m[2] + m[6]) / s;
    } else if (m[4] > m[8]) {
        double s = sqrt(1.0 + m[4] - m[0] - m[8]) * 2;
        q.w = (m[2] - m[6]) / s, q.x = (m[1] + m[3]) / s, q.y = 0.25 * s, q.z = (m[5] + m[7]) / s;
    } else {
        double s = sqrt(1.0 + m[8] - m[0] - m[4]) * 2;
        q.w = (m[3] - m[1]) / s, q.x = (m[2] + m[6]) / s, q.y = (m[5] + m[7]) / s, q.z = 0.25 * s;
    }
    ps->rot[MBJ_HIPS] = dq_norm(q);
    // the root: the legs' middle minus the rotated mean leg offset
    if (legs) {
        for (int k = 0; k < 3; k++) hip_mid[k] = 0.5 * (ll[k] + rl[k]);
        double mo[3] = { 0.5 * (c->off[MBJ_L_UPPER_LEG][0] + c->off[MBJ_R_UPPER_LEG][0]), 0.5 * (c->off[MBJ_L_UPPER_LEG][1] + c->off[MBJ_R_UPPER_LEG][1]),
                         0.5 * (c->off[MBJ_L_UPPER_LEG][2] + c->off[MBJ_R_UPPER_LEG][2]) }, d[3];
        dq_rot(ps->rot[MBJ_HIPS], mo, d);
        for (int k = 0; k < 3; k++) ps->root[k] = hip_mid[k] - d[k];
    } else {
        int any = -1;
        for (int j = 0; j < MBJ_COUNT && any < 0; j++)
            if (c->w[j] > 0) any = j;
        for (int k = 0; k < 3; k++) ps->root[k] = any >= 0 ? x[any * 3 + k] : 0.0;
    }
    // limbs: each bone with a single child turned onto the child's direction
    double J[MBJ_COUNT * 3];
    dq G[MBJ_COUNT];
    static const int chain[] = { MBJ_L_UPPER_ARM, MBJ_L_LOWER_ARM, MBJ_L_HAND, MBJ_R_UPPER_ARM, MBJ_R_LOWER_ARM, MBJ_R_HAND,
                                 MBJ_L_UPPER_LEG, MBJ_L_LOWER_LEG, MBJ_L_FOOT, MBJ_R_UPPER_LEG, MBJ_R_LOWER_LEG, MBJ_R_FOOT };
    static const int child[] = { MBJ_L_LOWER_ARM, MBJ_L_HAND, MBJ_L_HAND_TIP, MBJ_R_LOWER_ARM, MBJ_R_HAND, MBJ_R_HAND_TIP,
                                 MBJ_L_LOWER_LEG, MBJ_L_FOOT, MBJ_L_TOE_TIP, MBJ_R_LOWER_LEG, MBJ_R_FOOT, MBJ_R_TOE_TIP };
    for (int i = 0; i < 12; i++) {
        int j = chain[i], ch = child[i];
        if (c->w[j] <= 0 || c->w[ch] <= 0) continue;
        pose_fk(c->off, ps, J, G);
        double now[3], want[3];
        for (int k = 0; k < 3; k++) now[k] = J[ch * 3 + k] - J[j * 3 + k], want[k] = x[ch * 3 + k] - x[j * 3 + k];
        double ln = sqrt(now[0] * now[0] + now[1] * now[1] + now[2] * now[2]), lw = sqrt(want[0] * want[0] + want[1] * want[1] + want[2] * want[2]);
        if (ln < 1e-9 || lw < 1e-9) continue;
        for (int k = 0; k < 3; k++) now[k] /= ln, want[k] /= lw;
        dq turn = dq_between(now, want); // world
        // the bone's global becomes turn * G[j]; its local = G[parent]^-1 * turn * G[j]
        int p = k_parent[j];
        dq Gj = dq_mul(turn, G[j]);
        ps->rot[j] = dq_norm(dq_mul(dq_conj(G[p]), Gj));
    }
}

static void pose_from_frame(const MocapSkelFrame* f, Pose* ps) {
    for (int k = 0; k < 3; k++) ps->root[k] = f->root[k];
    for (int j = 0; j < MBJ_COUNT; j++) ps->rot[j] = dq_from_f(f->rot[j]);
}

static void frame_from_pose(const FitCtx* c, const Pose* ps, MocapSkelFrame* f) {
    double J[MBJ_COUNT * 3];
    dq G[MBJ_COUNT];
    pose_fk(c->off, ps, J, G);
    for (int k = 0; k < 3; k++) f->root[k] = (float)ps->root[k];
    for (int j = 0; j < MBJ_COUNT; j++) dq_to_f(mocap_skel_is_tip(j) ? dq_id() : ps->rot[j], f->rot[j]);
    for (int i = 0; i < MBJ_COUNT * 3; i++) f->joints[i] = (float)J[i];
    double e = 0, wsum = 0;
    int used = 0;
    for (int j = 0; j < MBJ_COUNT; j++) {
        if (c->w[j] <= 0) continue;
        double dx = J[j * 3] - c->x[j * 3], dy = J[j * 3 + 1] - c->x[j * 3 + 1], dz = J[j * 3 + 2] - c->x[j * 3 + 2];
        e += c->w[j] * sqrt(dx * dx + dy * dy + dz * dz);
        wsum += c->w[j];
        used++;
    }
    f->error = wsum > 0 ? (float)(e / wsum) : 0.0f;
    f->used = used;
}

static void ctx_free(FitCtx* c) { free(c->r0); c->r0 = NULL; }
static bool ctx_init(FitCtx* c, const MocapActorProfile* p, const MocapSkelSettings* s) {
    memset(c, 0, sizeof *c);
    size_t n = 2 * MSK_MAXR + (size_t)MSK_MAXR * MSK_MAXP + 2 * MSK_MAXP * MSK_MAXP + MSK_MAXP;
    c->r0 = malloc(n * sizeof(double));
    if (!c->r0) return false;
    c->r1 = c->r0 + MSK_MAXR;
    c->Jm = c->r1 + MSK_MAXR;
    c->A = c->Jm + (size_t)MSK_MAXR * MSK_MAXP;
    c->JtJ = c->A + MSK_MAXP * MSK_MAXP;
    c->g = c->JtJ + MSK_MAXP * MSK_MAXP;
    for (int j = 0; j < MBJ_COUNT; j++)
        for (int k = 0; k < 3; k++) c->off[j][k] = p->offset[j][k];
    c->s = s;
    return true;
}

// Fits one frame from the frame before (prev NULL: from the joints alone). Returns false with nothing to fit.
static bool fit_one(FitCtx* c, const float* x, const float* conf, const MocapSkelFrame* prev, MocapSkelFrame* out) {
    c->x = x;
    int given = 0;
    for (int j = 0; j < MBJ_COUNT; j++) {
        float w = conf ? conf[j] : 1.0f;
        c->w[j] = w >= c->s->min_conf && isfinite(x[j * 3]) ? (double)w : 0.0;
        given += c->w[j] > 0;
    }
    if (given < 4) {
        if (prev && out != prev) *out = *prev;
        return false;
    }
    int its = c->s->iterations > 0 ? c->s->iterations : 8;
    Pose a, b;
    init_from_joints(c, &b);
    c->has_prev = prev != NULL;
    if (prev) {
        pose_from_frame(prev, &a);
        c->prev = a;
        double ca = fit_frame(c, &a, its);
        double cb = fit_frame(c, &b, its);
        frame_from_pose(c, ca <= cb ? &a : &b, out);
    } else {
        fit_frame(c, &b, its * 3);
        frame_from_pose(c, &b, out);
    }
    return true;
}

// --- Smoothing ------------------------------------------------------------------------------------------------------
// The local quadratic fit (weights w, tricube kernel of half width H frames) of series v (stride, n values) at every
// frame; frames whose window has too little weight keep their value. out may not alias v.
static void local_quadratic(const double* v, const double* w, int n, int H, double* out, double* wout) {
    for (int i = 0; i < n; i++) {
        double S[5] = { 0, 0, 0, 0, 0 }, T[3] = { 0, 0, 0 }, ws = 0;
        for (int k = i - H; k <= i + H; k++) {
            if (k < 0 || k >= n) continue;
            double wk = w ? w[k] : 1.0;
            if (wk <= 0) continue;
            double u = (double)(k - i) / (double)(H + 1);
            double kern = 1.0 - fabs(u * u * u);
            kern = kern * kern * kern * wk;
            double t = (double)(k - i), tp = 1.0;
            for (int e = 0; e < 5; e++) S[e] += kern * tp, tp *= t;
            T[0] += kern * v[k], T[1] += kern * v[k] * t, T[2] += kern * v[k] * t * t;
            ws += wk;
        }
        // solve [S0 S1 S2; S1 S2 S3; S2 S3 S4] a = T for a[0]
        double M[9] = { S[0], S[1], S[2], S[1], S[2], S[3], S[2], S[3], S[4] }, b[3] = { T[0], T[1], T[2] };
        if (S[0] <= 1e-12) {
            out[i] = v[i];
            if (wout) wout[i] = 0;
            continue;
        }
        bool ok = chol_solve(M, b, 3);
        if (!ok) { // too few points for a quadratic: the weighted mean
            out[i] = T[0] / S[0];
        } else {
            out[i] = b[0];
        }
        if (wout) wout[i] = ws / (double)(2 * H + 1);
    }
}

// The feet in contact held still: a stretch where an ankle is low (within 3.5 cm of its standing height over the
// floor) and slow (< 0.3 m/s along the floor) for at least 0.12 s has the ankle's and the toes' place on the floor
// set to its median, eased in and out over a few frames; the fit then bends the leg to it.
static void pin_feet(const MocapActorProfile* p, float* x, const float* c, int frames, float rate, float floor_z, float minc) {
    float ankle = MSK_ANKLE_HEIGHT * mocap_skel_bone_length(p, MBJ_L_FOOT) / 0.40f;
    unsigned char* con = malloc((size_t)frames);
    float* buf = malloc(sizeof(float) * (size_t)frames * 3); // pairs, then a scratch
    if (!con || !buf) {
        free(con), free(buf);
        return;
    }
    int min_len = (int)ceilf(0.12f * rate), ramp = (int)ceilf(0.03f * rate);
    for (int side = 0; side < 2; side++) {
        int jf = side ? MBJ_R_FOOT : MBJ_L_FOOT;
        int pin[3] = { jf, side ? MBJ_R_TOES : MBJ_L_TOES, side ? MBJ_R_TOE_TIP : MBJ_L_TOE_TIP };
        // the ankle's standing height: the profile's, or lower in the take when the points sit higher (a video's ankle
        // point is often above the joint)
        int nz = 0;
        for (int f = 0; f < frames; f++)
            if (c[(size_t)f * MBJ_COUNT + jf] >= minc) buf[nz++] = x[((size_t)f * MBJ_COUNT + jf) * 3 + 2] - floor_z;
        float stand = ankle;
        if (nz >= 10) {
            float* tmp = buf;
            qsort(tmp, (size_t)nz, sizeof(float), cmp_float);
            stand = fmaxf(ankle, tmp[nz / 10]);
        }
        for (int f = 0; f < frames; f++) {
            int a = f > 0 ? f - 1 : f, b = f + 1 < frames ? f + 1 : f;
            const float* pa = &x[((size_t)a * MBJ_COUNT + jf) * 3];
            const float* pb = &x[((size_t)b * MBJ_COUNT + jf) * 3];
            const float* pf = &x[((size_t)f * MBJ_COUNT + jf) * 3];
            float v = b > a ? sqrtf((pb[0] - pa[0]) * (pb[0] - pa[0]) + (pb[1] - pa[1]) * (pb[1] - pa[1])) * rate / (float)(b - a) : 0.0f;
            con[f] = c[(size_t)f * MBJ_COUNT + jf] >= minc && pf[2] < floor_z + stand + 0.035f && v < 0.3f;
        }
        for (int f = 0; f < frames;) {
            if (!con[f]) {
                f++;
                continue;
            }
            int e = f;
            while (e < frames && con[e]) e++;
            if (e - f >= min_len)
                for (int q = 0; q < 3; q++) {
                    int j = pin[q], n = 0;
                    for (int g = f; g < e; g++) {
                        if (c[(size_t)g * MBJ_COUNT + j] < minc) continue;
                        buf[n * 2] = x[((size_t)g * MBJ_COUNT + j) * 3], buf[n * 2 + 1] = x[((size_t)g * MBJ_COUNT + j) * 3 + 1];
                        n++;
                    }
                    if (n < 3) continue;
                    float med[2];
                    for (int k = 0; k < 2; k++) { // the median of each coordinate (buf's second half as scratch)
                        float* tmp = &buf[(size_t)frames * 2];
                        for (int i = 0; i < n; i++) tmp[i] = buf[i * 2 + k];
                        med[k] = msk_median(tmp, n);
                    }
                    for (int g = f; g < e; g++) {
                        float w = fminf(1.0f, (float)(fmin(g - f, e - 1 - g) + 1) / (float)(ramp + 1));
                        float* pg = &x[((size_t)g * MBJ_COUNT + j) * 3];
                        pg[0] += (med[0] - pg[0]) * w, pg[1] += (med[1] - pg[1]) * w;
                    }
                }
            f = e;
        }
    }
    free(con), free(buf);
}

void mocap_skel_settings_default(MocapSkelSettings* s, float rate) {
    memset(s, 0, sizeof *s);
    s->rate = rate > 0 ? rate : 60.0f;
    s->smooth = true;
    s->smooth_ms = 60.0f;
    s->limits = true;
    s->iterations = 8;
    s->min_conf = 0.05f;
}

void mocap_skel_result_free(MocapSkelResult* r) {
    if (!r) return;
    free(r->f);
    memset(r, 0, sizeof *r);
}

bool mocap_skel_fit(const MocapActorProfile* p, const float* joints3d, const float* conf, int frames,
                    const MocapSkelSettings* settings, MocapSkelResult* out) {
    memset(out, 0, sizeof *out);
    if (!p || !joints3d || frames <= 0) return false;
    msk_bones_init();
    double t0 = tl_time_seconds();
    MocapSkelSettings s;
    if (settings) s = *settings;
    else mocap_skel_settings_default(&s, 60.0f);
    if (s.rate <= 0) s.rate = 60.0f;
    if (s.min_conf <= 0) s.min_conf = 0.05f;
    size_t nj = (size_t)frames * MBJ_COUNT;
    out->f = calloc((size_t)frames, sizeof(MocapSkelFrame));
    float* x = malloc(nj * 3 * sizeof(float));
    float* c = malloc(nj * sizeof(float));
    double* sv = malloc((size_t)frames * sizeof(double) * 4);
    if (!out->f || !x || !c || !sv) {
        free(out->f), free(x), free(c), free(sv);
        out->f = NULL;
        return false;
    }
    out->frames = frames;
    memcpy(x, joints3d, nj * 3 * sizeof(float));
    for (size_t i = 0; i < nj; i++) c[i] = conf ? conf[i] : 1.0f;
    int H = (int)ceil(s.smooth_ms * 0.001 * s.rate);
    double *a = sv, *w = sv + frames, *o = sv + 2 * frames, *wo = sv + 3 * frames;
    // 1. the given joints smoothed in time (zero phase), the holes of a few frames filled
    if (s.smooth && H >= 1) {
        for (int j = 0; j < MBJ_COUNT; j++) {
            for (int f = 0; f < frames; f++) w[f] = c[(size_t)f * MBJ_COUNT + j] >= s.min_conf ? c[(size_t)f * MBJ_COUNT + j] : 0.0;
            for (int k = 0; k < 3; k++) {
                for (int f = 0; f < frames; f++) a[f] = x[((size_t)f * MBJ_COUNT + j) * 3 + k];
                local_quadratic(a, w, frames, H, o, wo);
                for (int f = 0; f < frames; f++) x[((size_t)f * MBJ_COUNT + j) * 3 + k] = (float)o[f];
            }
            for (int f = 0; f < frames; f++) {
                float* cc = &c[(size_t)f * MBJ_COUNT + j];
                if (*cc < s.min_conf && wo[f] > 0.25) *cc = (float)fmin(wo[f], 0.5); // a short hole filled, trusted less
            }
        }
    }
    // the feet on the floor held where they stand
    if (s.use_floor) pin_feet(p, x, c, frames, s.rate, s.floor_z, s.min_conf);
    // 2. frame by frame from the one before
    FitCtx ctx;
    if (!ctx_init(&ctx, p, &s)) {
        free(out->f), free(x), free(c), free(sv);
        out->f = NULL;
        return false;
    }
    double esum = 0;
    int en = 0;
    bool have = false;
    for (int f = 0; f < frames; f++) {
        const float* xf = &x[(size_t)f * MBJ_COUNT * 3];
        const float* cfp = &c[(size_t)f * MBJ_COUNT];
        bool ok = fit_one(&ctx, xf, cfp, have ? &out->f[f - 1] : NULL, &out->f[f]);
        if (!ok && !have) continue;
        if (ok) esum += out->f[f].error, en++;
        have = true;
    }
    // frames before the first fitted one take it
    int first = -1;
    for (int f = 0; f < frames && first < 0; f++)
        if (out->f[f].used) first = f;
    for (int f = 0; first > 0 && f < first; f++) out->f[f] = out->f[first], out->f[f].used = 0;
    // 3. the result smoothed: the root's place and every bone's rotation (hemispheres aligned), then the kinematics again
    if (s.smooth && H >= 1 && first >= 0) {
        int H2 = (H + 1) / 2;
        for (int k = 0; k < 3; k++) {
            for (int f = 0; f < frames; f++) a[f] = out->f[f].root[k];
            local_quadratic(a, NULL, frames, H2, o, NULL);
            for (int f = 0; f < frames; f++) out->f[f].root[k] = (float)o[f];
        }
        for (int b = 0; b < g_nbones; b++) {
            int j = g_bones[b];
            for (int f = 1; f < frames; f++) {
                float* q = out->f[f].rot[j];
                const float* pq = out->f[f - 1].rot[j];
                if (q[0] * pq[0] + q[1] * pq[1] + q[2] * pq[2] + q[3] * pq[3] < 0) q[0] = -q[0], q[1] = -q[1], q[2] = -q[2], q[3] = -q[3];
            }
            for (int k = 0; k < 4; k++) {
                for (int f = 0; f < frames; f++) a[f] = out->f[f].rot[j][k];
                local_quadratic(a, NULL, frames, H2, o, NULL);
                for (int f = 0; f < frames; f++) out->f[f].rot[j][k] = (float)o[f];
            }
            for (int f = 0; f < frames; f++) dq_to_f(dq_from_f(out->f[f].rot[j]), out->f[f].rot[j]);
        }
        for (int f = 0; f < frames; f++) mocap_skel_fk(p, out->f[f].root, (const float (*)[4])out->f[f].rot, out->f[f].joints);
    }
    ctx_free(&ctx);
    free(x), free(c), free(sv);
    out->mean_error = en ? (float)(esum / en) : 0.0f;
    out->seconds = tl_time_seconds() - t0;
    return first >= 0;
}

// --- Live -----------------------------------------------------------------------------------------------------------
typedef struct OneEuro {
    double x, dx;
    bool init;
} OneEuro;

struct MocapSkelLive {
    MocapActorProfile p;
    MocapSkelSettings s;
    FitCtx ctx;
    OneEuro f[MBJ_COUNT * 3];
    MocapSkelFrame last;
    bool have;
};

static double oe_alpha(double cutoff, double dt) {
    double tau = 1.0 / (2.0 * 3.14159265358979323846 * cutoff);
    return 1.0 / (1.0 + tau / dt);
}

static double oe_step(OneEuro* e, double x, double dt, double min_cut, double beta) {
    if (!e->init) {
        e->x = x, e->dx = 0, e->init = true;
        return x;
    }
    double dx = (x - e->x) / dt;
    double ad = oe_alpha(2.0, dt);
    e->dx += ad * (dx - e->dx);
    double cut = min_cut + beta * fabs(e->dx);
    double a = oe_alpha(cut, dt);
    e->x += a * (x - e->x);
    return e->x;
}

MocapSkelLive* mocap_skel_live_new(const MocapActorProfile* p, const MocapSkelSettings* settings) {
    MocapSkelLive* l = calloc(1, sizeof *l);
    if (!l) return NULL;
    msk_bones_init();
    l->p = *p;
    if (settings) l->s = *settings;
    else mocap_skel_settings_default(&l->s, 30.0f);
    if (l->s.rate <= 0) l->s.rate = 30.0f;
    if (l->s.min_conf <= 0) l->s.min_conf = 0.05f;
    if (!ctx_init(&l->ctx, &l->p, &l->s)) {
        free(l);
        return NULL;
    }
    return l;
}
void mocap_skel_live_free(MocapSkelLive* l) {
    if (l) ctx_free(&l->ctx);
    free(l);
}
void mocap_skel_live_reset(MocapSkelLive* l) {
    if (!l) return;
    memset(l->f, 0, sizeof l->f);
    l->have = false;
}

bool mocap_skel_live_step(MocapSkelLive* l, const float* joints, const float* conf, MocapSkelFrame* out) {
    float x[MBJ_COUNT * 3];
    double dt = 1.0 / l->s.rate;
    double min_cut = l->s.smooth ? 1000.0 / (2.0 * 3.14159265358979323846 * fmax(l->s.smooth_ms, 1.0)) : 1e6;
    for (int j = 0; j < MBJ_COUNT; j++) {
        bool given = (conf ? conf[j] : 1.0f) >= l->s.min_conf;
        for (int k = 0; k < 3; k++) {
            OneEuro* e = &l->f[j * 3 + k];
            x[j * 3 + k] = given && l->s.smooth ? (float)oe_step(e, joints[j * 3 + k], dt, min_cut, 20.0) : joints[j * 3 + k];
        }
    }
    bool ok = fit_one(&l->ctx, x, conf, l->have ? &l->last : NULL, out);
    if (ok) l->last = *out, l->have = true;
    else if (l->have) *out = l->last;
    return ok;
}

// What the camera did not see stays still: see mocap_presence.h.
#include "mocap_presence.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// COCO-WholeBody's body and feet points
enum { KP_NOSE = 0, KP_L_SH = 5, KP_R_SH = 6, KP_L_EL = 7, KP_R_EL = 8, KP_L_WR = 9, KP_R_WR = 10, KP_L_HIP = 11, KP_R_HIP = 12,
       KP_L_KNEE = 13, KP_R_KNEE = 14, KP_L_ANK = 15, KP_R_ANK = 16, KP_L_BIG_TOE = 17, KP_L_SMALL_TOE = 18, KP_R_BIG_TOE = 20,
       KP_R_SMALL_TOE = 21 };
#define PRES_MIN_CONF 0.5f
#define PRES_MARGIN 0.025f

bool mocap_presence_in_frame(float x, float y, int width, int height) {
    float mx = width * PRES_MARGIN, my = height * PRES_MARGIN;
    return x >= mx && y >= my && x <= width - 1 - mx && y <= height - 1 - my;
}

void mocap_presence_points(const float* kp, int width, int height, uint8_t ok[23]) {
    bool s[23];
    for (int p = 0; p < 23; p++) {
        const float* q = &kp[p * 3];
        s[p] = q[2] >= PRES_MIN_CONF && mocap_presence_in_frame(q[0], q[1], width, height);
    }
    // a limb's points the network guesses outside the frame pile up just inside its edge: a point counts only with its
    // parent seen and the bone between them not collapsed (at least a fifth of the shoulders' width; a bone straight at
    // the camera is shorter, but then its end is seen again a moment later)
    float shw = s[KP_L_SH] && s[KP_R_SH] ? hypotf(kp[KP_L_SH * 3] - kp[KP_R_SH * 3], kp[KP_L_SH * 3 + 1] - kp[KP_R_SH * 3 + 1]) : 0.0f;
    static const int8_t chain[][2] = { { KP_L_EL, KP_L_SH }, { KP_R_EL, KP_R_SH }, { KP_L_WR, KP_L_EL }, { KP_R_WR, KP_R_EL },
                                       { KP_L_HIP, KP_L_SH }, { KP_R_HIP, KP_R_SH }, { KP_L_KNEE, KP_L_HIP }, { KP_R_KNEE, KP_R_HIP },
                                       { KP_L_ANK, KP_L_KNEE }, { KP_R_ANK, KP_R_KNEE }, { KP_L_BIG_TOE, KP_L_ANK },
                                       { KP_L_SMALL_TOE, KP_L_ANK }, { 19, KP_L_ANK }, { KP_R_BIG_TOE, KP_R_ANK },
                                       { KP_R_SMALL_TOE, KP_R_ANK }, { 22, KP_R_ANK } };
    for (size_t i = 0; i < sizeof chain / sizeof chain[0]; i++) { // in order: a parent is settled before its children
        int c = chain[i][0], pa = chain[i][1];
        if (!s[c]) continue;
        // well inside the frame (8% from every edge) a point is seen whatever its parent: a knee in the middle of the
        // picture with the hip just off its edge (the actor leaning back in a chair, a leg raised) was held down
        const float* q = &kp[c * 3];
        bool deep = q[0] >= 0.08f * width && q[0] <= 0.92f * width && q[1] >= 0.08f * height && q[1] <= 0.92f * height;
        if (!s[pa]) {
            s[c] = deep;
            continue;
        }
        float len = hypotf(kp[c * 3] - kp[pa * 3], kp[c * 3 + 1] - kp[pa * 3 + 1]);
        bool toe = c >= 17, arm = c <= KP_R_WR;
        // an arm's bone can be short in the image when it points at the camera (a punch): only the legs' collapse,
        // which is the networks piling guesses on the frame's lower edge, counts
        s[c] = arm || shw <= 0 || len >= (toe ? 0.08f : 0.2f) * shw;
    }
    for (int p = 0; p < 23; p++) ok[p] = s[p];
}

void mocap_presence_from_2d(const float* kp, int width, int height, const float* vis, uint8_t* seen) {
    uint8_t s[23];
    mocap_presence_points(kp, width, height, s);
    int head = s[0] + s[1] + s[2] + s[3] + s[4];
    bool sh = s[KP_L_SH] && s[KP_R_SH];
    uint8_t v[MBJ_COUNT] = { 0 };
    v[MBJ_HEAD] = v[MBJ_HEAD_TOP] = head >= 2;
    // the trunk: both shoulders, or one with a hip (three of its corners hold its turn)
    bool trunk = sh || ((s[KP_L_SH] || s[KP_R_SH]) && (s[KP_L_HIP] || s[KP_R_HIP]));
    v[MBJ_SPINE] = v[MBJ_CHEST] = v[MBJ_UPPER_CHEST] = v[MBJ_NECK] = trunk;
    v[MBJ_L_SHOULDER] = v[MBJ_L_UPPER_ARM] = s[KP_L_SH];
    v[MBJ_R_SHOULDER] = v[MBJ_R_UPPER_ARM] = s[KP_R_SH];
    v[MBJ_L_LOWER_ARM] = s[KP_L_EL], v[MBJ_R_LOWER_ARM] = s[KP_R_EL];
    v[MBJ_L_HAND] = v[MBJ_L_HAND_TIP] = s[KP_L_WR];
    v[MBJ_R_HAND] = v[MBJ_R_HAND_TIP] = s[KP_R_WR];
    // the pelvis: both hips, or one with its thigh seen to the knee
    v[MBJ_HIPS] = (s[KP_L_HIP] && s[KP_R_HIP]) || (s[KP_L_HIP] && s[KP_L_KNEE]) || (s[KP_R_HIP] && s[KP_R_KNEE]);
    v[MBJ_L_UPPER_LEG] = s[KP_L_HIP], v[MBJ_R_UPPER_LEG] = s[KP_R_HIP];
    v[MBJ_L_LOWER_LEG] = s[KP_L_KNEE], v[MBJ_R_LOWER_LEG] = s[KP_R_KNEE];
    v[MBJ_L_FOOT] = s[KP_L_ANK], v[MBJ_R_FOOT] = s[KP_R_ANK];
    v[MBJ_L_TOES] = v[MBJ_L_TOE_TIP] = s[KP_L_BIG_TOE] || s[KP_L_SMALL_TOE];
    v[MBJ_R_TOES] = v[MBJ_R_TOE_TIP] = s[KP_R_BIG_TOE] || s[KP_R_SMALL_TOE];
    if (vis) {
        static const int8_t legs[] = { MBJ_L_LOWER_LEG, MBJ_L_FOOT, MBJ_L_TOES, MBJ_L_TOE_TIP, MBJ_R_LOWER_LEG, MBJ_R_FOOT, MBJ_R_TOES, MBJ_R_TOE_TIP };
        static const int8_t arms[] = { MBJ_L_LOWER_ARM, MBJ_L_HAND, MBJ_L_HAND_TIP, MBJ_R_LOWER_ARM, MBJ_R_HAND, MBJ_R_HAND_TIP };
        for (size_t i = 0; i < sizeof legs; i++)
            if (vis[legs[i]] >= 0 && vis[legs[i]] <= 0.5f) v[legs[i]] = 0;
        (void)arms; // the arms: the 2D inside the frame decides (BlazePose's visibility drops on a blurred punch)
        // a foot needs its knee, a hand its elbow (the chain again after the visibilities)
        if (!v[MBJ_L_LOWER_LEG]) v[MBJ_L_FOOT] = v[MBJ_L_TOES] = v[MBJ_L_TOE_TIP] = 0;
        if (!v[MBJ_R_LOWER_LEG]) v[MBJ_R_FOOT] = v[MBJ_R_TOES] = v[MBJ_R_TOE_TIP] = 0;
        if (!v[MBJ_L_LOWER_ARM]) v[MBJ_L_HAND] = v[MBJ_L_HAND_TIP] = 0;
        if (!v[MBJ_R_LOWER_ARM]) v[MBJ_R_HAND] = v[MBJ_R_HAND_TIP] = 0;
    }
    for (int j = 0; j < MBJ_COUNT; j++) seen[j] |= v[j];
}

// The joint a bone's rotation places (its main child); -1 for the tips
static int bone_child(int j) {
    switch (j) {
    case MBJ_SPINE: return MBJ_CHEST;
    case MBJ_CHEST: return MBJ_UPPER_CHEST;
    case MBJ_UPPER_CHEST: return MBJ_NECK;
    case MBJ_NECK: return MBJ_HEAD;
    case MBJ_HEAD: return MBJ_HEAD_TOP;
    case MBJ_L_SHOULDER: return MBJ_L_UPPER_ARM;
    case MBJ_L_UPPER_ARM: return MBJ_L_LOWER_ARM;
    case MBJ_L_LOWER_ARM: return MBJ_L_HAND;
    case MBJ_L_HAND: return MBJ_L_HAND_TIP;
    case MBJ_R_SHOULDER: return MBJ_R_UPPER_ARM;
    case MBJ_R_UPPER_ARM: return MBJ_R_LOWER_ARM;
    case MBJ_R_LOWER_ARM: return MBJ_R_HAND;
    case MBJ_R_HAND: return MBJ_R_HAND_TIP;
    case MBJ_L_UPPER_LEG: return MBJ_L_LOWER_LEG;
    case MBJ_L_LOWER_LEG: return MBJ_L_FOOT;
    case MBJ_L_FOOT: return MBJ_L_TOES;
    case MBJ_L_TOES: return MBJ_L_TOE_TIP;
    case MBJ_R_UPPER_LEG: return MBJ_R_LOWER_LEG;
    case MBJ_R_LOWER_LEG: return MBJ_R_FOOT;
    case MBJ_R_FOOT: return MBJ_R_TOES;
    case MBJ_R_TOES: return MBJ_R_TOE_TIP;
    default: return -1;
    }
}

// --- Quaternions (w x y z) ------------------------------------------------------------------------------------------------
static void q_mul(const float* a, const float* b, float* o) {
    float r[4] = { a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3], a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2],
                   a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1], a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0] };
    memcpy(o, r, sizeof r);
}
static void q_norm(float* q) {
    float l = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (l < 1e-12f) {
        q[0] = 1, q[1] = q[2] = q[3] = 0;
        return;
    }
    for (int k = 0; k < 4; k++) q[k] /= l;
}
static void q_rotate(const float* q, const float* v, float* o) { // o = q v q*
    float p[4] = { 0, v[0], v[1], v[2] }, c[4] = { q[0], -q[1], -q[2], -q[3] }, t[4];
    q_mul(q, p, t);
    q_mul(t, c, t);
    o[0] = t[1], o[1] = t[2], o[2] = t[3];
}
static void q_nlerp(const float* a, const float* b, float s, float* o) {
    float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3], sg = d < 0 ? -1.0f : 1.0f;
    for (int k = 0; k < 4; k++) o[k] = a[k] * (1 - s) + sg * b[k] * s;
    q_norm(o);
}

// Flicker out: unseen gaps shorter than gap frames become seen, then seen runs shorter than run frames become unseen.
static void clean_runs(uint8_t* s, int n, int gap, int run) {
    for (int i = 0; i < n;) {
        if (s[i]) {
            i++;
            continue;
        }
        int e = i;
        while (e < n && !s[e]) e++;
        if (i > 0 && e < n && e - i < gap) memset(s + i, 1, (size_t)(e - i));
        i = e;
    }
    for (int i = 0; i < n;) {
        if (!s[i]) {
            i++;
            continue;
        }
        int e = i;
        while (e < n && s[e]) e++;
        if (e - i < run) memset(s + i, 0, (size_t)(e - i));
        i = e;
    }
}

static float smoothstep01(float x) { return x <= 0 ? 0 : (x >= 1 ? 1 : x * x * (3 - 2 * x)); }

// The hold over a channel of `dim` floats per frame at stride: seen frames kept; each unseen run between seen frames a
// (before) and b (after) is filled. Short (max_hold frames or less; max_hold < 0: always short): a held, turning into b
// over the run's last `blend` frames (before the first seen: b; after the last: a). Long: a eases to rest over `ease`
// frames, rest, then rest eases into b. rest: also the value when nothing is seen. quat: nlerp (4 floats) instead of
// lerp. Returns the frames changed.
static void mix(const float* a, const float* b, float x, int dim, bool quat, float* o) {
    if (quat) q_nlerp(a, b, x, o);
    else
        for (int c = 0; c < dim; c++) o[c] = a[c] * (1 - x) + b[c] * x;
}

static int hold(float* v, int n, size_t stride, int dim, const uint8_t* s, int blend, int max_hold, int ease, const float* rest,
                bool quat) {
    int changed = 0;
    for (int i = 0; i < n;) {
        if (s[i]) {
            i++;
            continue;
        }
        int e = i;
        while (e < n && !s[e]) e++;
        int a = i - 1, b = e < n ? e : -1, len = e - i;
        float va[4], vb[4];
        if (a >= 0) memcpy(va, v + (size_t)a * stride, sizeof(float) * (size_t)dim);
        if (b >= 0) memcpy(vb, v + (size_t)b * stride, sizeof(float) * (size_t)dim);
        bool longer = (a < 0 && b < 0) || (max_hold >= 0 && len > max_hold);
        for (int k = i; k < e; k++, changed++) {
            float* o = v + (size_t)k * stride;
            if (!longer) {
                if (a < 0) memcpy(o, vb, sizeof(float) * (size_t)dim);
                else if (b < 0) memcpy(o, va, sizeof(float) * (size_t)dim);
                else {
                    int B = blend < len ? blend : len, into = k - (e - B);
                    mix(va, vb, into < 0 ? 0.0f : smoothstep01((float)(into + 1) / (float)(B + 1)), dim, quat, o);
                }
                continue;
            }
            int d0 = k - i, d1 = e - 1 - k;
            if (a >= 0 && d0 < ease) mix(va, rest, smoothstep01((float)(d0 + 1) / (float)(ease + 1)), dim, quat, o);
            else if (b >= 0 && d1 < ease) mix(rest, vb, smoothstep01((float)(ease - d1) / (float)(ease + 1)), dim, quat, o);
            else memcpy(o, rest, sizeof(float) * (size_t)dim);
        }
        i = e;
    }
    return changed;
}

static int cmp_float(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y;
}

bool mocap_presence_apply(const MocapActorProfile* prof, int n, double rate, float* joints, float* conf, float* rot,
                          const uint8_t* seen, int mode, MocapPresenceReport* rep) {
    MocapPresenceReport dummy;
    if (!rep) rep = &dummy;
    memset(rep, 0, sizeof *rep);
    if (!prof || n < 1 || !joints || !rot || !seen) return false;
    if (rate <= 0) rate = 30.0;
    int gap = (int)(0.12 * rate + 0.5), run = (int)(0.2 * rate + 0.5), blend = (int)(0.25 * rate + 0.5);
    int ease = (int)(0.5 * rate + 0.5), max_hold = mode == MOCAP_PRESENCE_HOLD ? -1 : (mode == MOCAP_PRESENCE_REST ? 0 : (int)(2.0 * rate + 0.5));
    if (ease < 1) ease = 1;
    if (gap < 1) gap = 1;
    if (run < 1) run = 1;
    if (blend < 1) blend = 1;
    uint8_t* bs = malloc((size_t)n * MBJ_COUNT); // each bone seen (cleaned), frame major per bone: bs[j * n + i]
    float* dz = calloc((size_t)n, sizeof(float));
    float* tmp = malloc(sizeof(float) * (size_t)n * 2);
    if (!bs || !dz || !tmp) {
        free(bs), free(dz), free(tmp);
        return false;
    }
    for (int j = 0; j < MBJ_COUNT; j++) {
        int c = bone_child(j);
        for (int i = 0; i < n; i++) {
            const uint8_t* s = &seen[(size_t)i * MBJ_COUNT];
            bs[(size_t)j * n + i] = j == MBJ_HIPS ? s[MBJ_HIPS] : (c >= 0 && s[j] && s[c]);
        }
        if (c >= 0 || j == MBJ_HIPS) clean_runs(&bs[(size_t)j * n], n, gap, run);
    }
    bool any = false;
    const uint8_t* hs = &bs[(size_t)MBJ_HIPS * n];
    // the hips' place over the floor follows the video only with a whole leg seen too: one camera's depth of a pelvis
    // alone (a webcam's lower edge) wanders tens of centimeters, and the character walked 45 m standing still
    uint8_t* rs = malloc((size_t)n);
    if (!rs) {
        free(bs), free(dz), free(tmp);
        return false;
    }
    for (int i = 0; i < n; i++) {
        bool leg = (bs[(size_t)MBJ_L_UPPER_LEG * n + i] && bs[(size_t)MBJ_L_LOWER_LEG * n + i]) ||
                   (bs[(size_t)MBJ_R_UPPER_LEG * n + i] && bs[(size_t)MBJ_R_LOWER_LEG * n + i]);
        rs[i] = hs[i] && leg;
    }
    // 1. the hips unseen (or both thighs: legs that hang straight from a leaning pelvis would look like a fall): they
    // turn about the vertical with the chest (where its left points over the floor: a pelvis guessed facing away no
    // longer spins the character), and what the pelvis had besides (its lean, its twist
    // against the chest) goes into the spine: the chest stays exactly as the solve put it (the trunk the video shows is
    // the solve's best part: 2.5 degrees on the image; clamping its lean turned it away from the video)
    for (int i = 0; i < n; i++) {
        if (hs[i] && (bs[(size_t)MBJ_L_UPPER_LEG * n + i] || bs[(size_t)MBJ_R_UPPER_LEG * n + i])) continue;
        float* R = &rot[(size_t)i * MBJ_COUNT * 4];
        float* qh = &R[MBJ_HIPS * 4];
        float g[4];
        memcpy(g, qh, sizeof g);
        static const int chain[3] = { MBJ_SPINE, MBJ_CHEST, MBJ_UPPER_CHEST };
        for (int c = 0; c < 3; c++) q_mul(g, &R[chain[c] * 4], g);
        // where the chest's left points over the floor (its twist about Z broke with the trunk leaning far into the lens:
        // the pelvis spun round under it)
        float ax[3] = { 1, 0, 0 }, v[3];
        q_rotate(g, ax, v);
        if (hypotf(v[0], v[1]) < 0.2f) q_rotate(qh, ax, v); // the chest's left straight up or down: the pelvis's
        float yw = atan2f(v[1], v[0]);
        float qy[4] = { cosf(0.5f * yw), 0, 0, sinf(0.5f * yw) };
        float qyi[4] = { qy[0], 0, 0, -qy[3] }, d[4];
        q_mul(qyi, qh, d); // qy^-1 qh: what goes into the spine
        float* qs = &R[MBJ_SPINE * 4];
        q_mul(d, qs, qs);
        q_norm(qs);
        memcpy(qh, qy, sizeof qy);
    }
    // 2. every bone held where unseen
    static const float idq[4] = { 1, 0, 0, 0 };
    for (int j = 0; j < MBJ_COUNT; j++) {
        if (j == MBJ_HIPS || bone_child(j) < 0) continue;
        const uint8_t* s = &bs[(size_t)j * n];
        int ns = 0;
        for (int i = 0; i < n; i++) ns += s[i];
        if (ns == n) {
            rep->ever_seen[j] = rep->ever_seen[bone_child(j)] = 1;
            continue;
        }
        if (ns) rep->ever_seen[j] = rep->ever_seen[bone_child(j)] = 1, rep->held_bones++;
        else rep->rest_bones++;
        rep->held_frames += hold(&rot[(size_t)j * 4], n, MBJ_COUNT * 4, 4, s, blend, max_hold, ease, idq, true);
        any = true;
        if (conf) {
            int c = bone_child(j);
            for (int i = 0; i < n; i++)
                if (!s[i]) conf[(size_t)i * MBJ_COUNT + c] = fminf(conf[(size_t)i * MBJ_COUNT + c], ns ? 0.15f : 0.0f);
        }
    }
    // 3. the hips' place over the floor held the same way (x, y); never seen: the median of the solve
    int nh = 0, nr = 0;
    for (int i = 0; i < n; i++) nh += hs[i], nr += rs[i];
    if (nh) rep->ever_seen[MBJ_HIPS] = 1;
    if (nr < n) {
        rep->root_held = true;
        any = true;
        float med[3] = { 0, 0, 0 };
        for (int c = 0; c < 2; c++) {
            for (int i = 0; i < n; i++) tmp[i] = joints[(size_t)i * MBJ_COUNT * 3 + c];
            qsort(tmp, (size_t)n, sizeof(float), cmp_float);
            med[c] = tmp[n / 2];
        }
        float* root = malloc(sizeof(float) * (size_t)n * 3);
        if (root) {
            for (int i = 0; i < n; i++) memcpy(&root[i * 3], &joints[(size_t)i * MBJ_COUNT * 3], sizeof(float) * 3);
            hold(root, n, 3, 2, rs, blend, -1, ease, med, false); // the place: always held
            for (int i = 0; i < n; i++) memcpy(&joints[(size_t)i * MBJ_COUNT * 3], &root[i * 3], sizeof(float) * 2);
            free(root);
        }
    }
    if (!any) {
        free(bs), free(dz), free(tmp), free(rs);
        return false;
    }
    // 4. the joints again from the rotations
    for (int i = 0; i < n; i++) {
        float* J = &joints[(size_t)i * MBJ_COUNT * 3];
        float root[3] = { J[0], J[1], J[2] };
        mocap_skel_fk(prof, root, (const float (*)[4]) & rot[(size_t)i * MBJ_COUNT * 4], J);
    }
    // 5. where the hips or a leg is held, the lower foot on the floor (the shift smoothed over ~0.15 s each side)
    static const int feet[] = { MBJ_L_FOOT, MBJ_L_TOES, MBJ_L_TOE_TIP, MBJ_R_FOOT, MBJ_R_TOES, MBJ_R_TOE_TIP };
    static const int legs[] = { MBJ_L_UPPER_LEG, MBJ_L_LOWER_LEG, MBJ_R_UPPER_LEG, MBJ_R_LOWER_LEG };
    uint8_t* plant = malloc((size_t)n);
    if (plant) {
        for (int i = 0; i < n; i++) {
            bool p = !rs[i];
            for (int l = 0; l < 4; l++) p = p || !bs[(size_t)legs[l] * n + i];
            plant[i] = p;
            if (!p) continue;
            float lo = 1e30f;
            for (int f = 0; f < 6; f++) lo = fminf(lo, joints[((size_t)i * MBJ_COUNT + feet[f]) * 3 + 2]);
            dz[i] = -lo;
        }
        int r = (int)(0.15 * rate + 0.5);
        for (int i = 0; i < n; i++) {
            float acc = 0;
            int m = 0;
            for (int k = i - r; k <= i + r; k++) {
                int kk = k < 0 ? 0 : (k >= n ? n - 1 : k);
                acc += plant[kk] ? dz[kk] : 0.0f, m++;
            }
            tmp[i] = acc / (float)m;
        }
        for (int i = 0; i < n; i++)
            for (int j = 0; j < MBJ_COUNT; j++) joints[((size_t)i * MBJ_COUNT + j) * 3 + 2] += tmp[i];
        free(plant);
    }
    if (conf && nh == 0)
        for (int i = 0; i < n; i++) conf[(size_t)i * MBJ_COUNT + MBJ_HIPS] = fminf(conf[(size_t)i * MBJ_COUNT + MBJ_HIPS], 0.15f);
    free(bs), free(dz), free(tmp), free(rs);
    return true;
}

// --- Steady -----------------------------------------------------------------------------------------------------------------
static float median_of(float* v, int n) {
    for (int i = 1; i < n; i++) { // a few values: insertion sort
        float x = v[i];
        int j = i - 1;
        while (j >= 0 && v[j] > x) v[j + 1] = v[j], j--;
        v[j + 1] = x;
    }
    return n % 2 ? v[n / 2] : 0.5f * (v[n / 2 - 1] + v[n / 2]);
}

// One channel of `dim` floats at stride over n frames: a median over +-mr frames (a pop of a frame or two out), then a
// centered Gaussian of sigma frames (no lag). quat: the quaternions on one side first, renormalized after.
static void steady_channel(float* v, int n, size_t stride, int dim, int mr, float sigma, bool quat, float* a, float* b) {
    for (int i = 0; i < n; i++) memcpy(&a[(size_t)i * dim], v + (size_t)i * stride, sizeof(float) * (size_t)dim);
    if (quat)
        for (int i = 1; i < n; i++) {
            float* q = &a[(size_t)i * 4];
            const float* p = &a[(size_t)(i - 1) * 4];
            if (q[0] * p[0] + q[1] * p[1] + q[2] * p[2] + q[3] * p[3] < 0)
                for (int k = 0; k < 4; k++) q[k] = -q[k];
        }
    float win[64];
    for (int i = 0; i < n; i++)
        for (int c = 0; c < dim; c++) {
            int m = 0;
            for (int d = -mr; d <= mr && m < 64; d++) {
                int j = i + d < 0 ? 0 : (i + d >= n ? n - 1 : i + d);
                win[m++] = a[(size_t)j * dim + c];
            }
            b[(size_t)i * dim + c] = median_of(win, m);
        }
    int r = (int)ceilf(3.0f * sigma);
    for (int i = 0; i < n; i++) {
        float acc[4] = { 0, 0, 0, 0 }, wsum = 0;
        for (int d = -r; d <= r; d++) {
            int j = i + d < 0 ? 0 : (i + d >= n ? n - 1 : i + d);
            float w = sigma > 0 ? expf(-0.5f * d * d / (sigma * sigma)) : (d == 0);
            for (int c = 0; c < dim; c++) acc[c] += w * b[(size_t)j * dim + c];
            wsum += w;
        }
        float* o = v + (size_t)i * stride;
        for (int c = 0; c < dim; c++) o[c] = acc[c] / wsum;
        if (quat) q_norm(o);
    }
}

void mocap_motion_steady(const MocapActorProfile* prof, int n, double rate, float* joints, float* rot, float source_fps) {
    if (!prof || n < 5 || !joints || !rot) return;
    if (rate <= 0) rate = 60.0;
    if (source_fps <= 0) source_fps = 30.0f;
    // the video's own frame: a pop lasts one or two of them on the motion's grid
    float vf = (float)(rate / source_fps);
    int mr = (int)ceilf(1.0f * vf); // +-1 video frame: a one-frame pop out, a punch's peak (2-3 frames) kept
    if (mr > 31) mr = 31;
    float* a = malloc(sizeof(float) * 4 * (size_t)n);
    float* b = malloc(sizeof(float) * 4 * (size_t)n);
    if (!a || !b) {
        free(a), free(b);
        return;
    }
    // each bone's turn in the world (its parents' turns and its own), smoothed there and turned back into a local one:
    // smoothed one by one, a pelvis that swung round and the spine that undid it were smoothed apart, and the chest the
    // video showed still facing the camera spun half a turn for a few frames
    bool order = true;
    for (int j = 1; j < MBJ_COUNT; j++) order &= mocap_skel_parent(j) < j;
    float* G = order ? malloc(sizeof(float) * 4 * MBJ_COUNT * (size_t)n) : NULL;
    if (G)
        for (int i = 0; i < n; i++) {
            const float* L = &rot[(size_t)i * MBJ_COUNT * 4];
            float* g = &G[(size_t)i * MBJ_COUNT * 4];
            for (int j = 0; j < MBJ_COUNT; j++) {
                int pj = mocap_skel_parent(j);
                if (pj < 0) memcpy(&g[j * 4], &L[j * 4], sizeof(float) * 4);
                else q_mul(&g[pj * 4], &L[j * 4], &g[j * 4]);
            }
        }
    float* src = G ? G : rot;
    for (int j = 0; j < MBJ_COUNT; j++) {
        if (j != MBJ_HIPS && bone_child(j) < 0) continue; // the tips have no turn
        bool core = j == MBJ_HIPS || j == MBJ_SPINE || j == MBJ_CHEST || j == MBJ_UPPER_CHEST || j == MBJ_NECK || j == MBJ_HEAD;
        float sigma = (float)((core ? 0.08 : 0.035) * rate); // the trunk steady, the limbs keep their gestures and hits
        steady_channel(&src[(size_t)j * 4], n, MBJ_COUNT * 4, 4, mr, sigma, true, a, b);
    }
    if (G) {
        for (int i = 0; i < n; i++) {
            float* L = &rot[(size_t)i * MBJ_COUNT * 4];
            const float* g = &G[(size_t)i * MBJ_COUNT * 4];
            for (int j = 0; j < MBJ_COUNT; j++) {
                if (j != MBJ_HIPS && bone_child(j) < 0) continue;
                int pj = mocap_skel_parent(j);
                if (pj < 0) {
                    memcpy(&L[j * 4], &g[j * 4], sizeof(float) * 4);
                    continue;
                }
                // the parent's world turn as rebuilt (a tip's parent: the smoothed one; all bones with a child are)
                float gp[4] = { g[pj * 4], -g[pj * 4 + 1], -g[pj * 4 + 2], -g[pj * 4 + 3] };
                q_mul(gp, &g[j * 4], &L[j * 4]);
                q_norm(&L[j * 4]);
            }
        }
        free(G);
    }
    steady_channel(joints, n, MBJ_COUNT * 3, 3, mr, (float)(0.15 * rate), false, a, b); // the hips' place
    for (int i = 0; i < n; i++) {
        float* J = &joints[(size_t)i * MBJ_COUNT * 3];
        float root[3] = { J[0], J[1], J[2] };
        mocap_skel_fk(prof, root, (const float (*)[4]) & rot[(size_t)i * MBJ_COUNT * 4], J);
    }
    free(a), free(b);
}

// --- Despin -------------------------------------------------------------------------------------------------------------------
// The turn each frame should have: the window's medoid (the sample nearest all the others by angle)
static void quat_reference(const float* q, int n, int r, float* ref) {
    for (int i = 0; i < n; i++) {
        int a = i - r < 0 ? 0 : i - r, b = i + r >= n ? n - 1 : i + r;
        float best = 1e30f;
        int bk = i;
        for (int k = a; k <= b; k++) {
            float s = 0;
            const float* p = &q[(size_t)k * 4];
            for (int m = a; m <= b && s < best; m++) {
                const float* o = &q[(size_t)m * 4];
                float d = fabsf(p[0] * o[0] + p[1] * o[1] + p[2] * o[2] + p[3] * o[3]);
                s += 2.0f * acosf(fminf(1.0f, d));
            }
            if (s < best) best = s, bk = k;
        }
        memcpy(&ref[(size_t)i * 4], &q[(size_t)bk * 4], sizeof(float) * 4);
    }
}

static float spike_weight(float dev) {
    float a = fabsf(dev), lo = 0.698f, hi = 1.2217f; // 40, 70 degrees
    if (a <= lo) return 0;
    if (a >= hi) return 1;
    float t = (a - lo) / (hi - lo);
    return t * t * (3 - 2 * t);
}

// q to the power s (q's shortest form: w >= 0)
static void q_pow(const float* q, float s, float* o) {
    float w = q[0], v[3] = { q[1], q[2], q[3] };
    if (w < 0) w = -w, v[0] = -v[0], v[1] = -v[1], v[2] = -v[2];
    float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l < 1e-7f) {
        o[0] = 1, o[1] = o[2] = o[3] = 0;
        return;
    }
    float th = 2.0f * atan2f(l, w) * s, sh = sinf(0.5f * th) / l;
    o[0] = cosf(0.5f * th), o[1] = v[0] * sh, o[2] = v[1] * sh, o[3] = v[2] * sh;
}
static float q_angle(const float* q) {
    float l = sqrtf(q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    return 2.0f * atan2f(l, fabsf(q[0]));
}
static void q_inv(const float* q, float* o) { o[0] = q[0], o[1] = -q[1], o[2] = -q[2], o[3] = -q[3]; }

// The trunk as a spine bends: the turn from the pelvis to the upper chest (what places the shoulders and the arms) kept,
// spread evenly over the three spine bones, at most 110 degrees (the pelvis takes the rest); the neck at most 60 degrees
// (the head keeps its turn in the world). With only the face and the shoulders on the picture nothing holds the spine:
// the solve folded it (a spine bone half a turn round, the chest turning it back), and a smoothing of those turns
// tumbled the chest over.
static bool trunk_as_spine(float* R) {
    float* qh = &R[MBJ_HIPS * 4];
    float* qs = &R[MBJ_SPINE * 4];
    float* qc = &R[MBJ_CHEST * 4];
    float* qu = &R[MBJ_UPPER_CHEST * 4];
    float t[4], e[4];
    q_mul(qs, qc, t);
    q_mul(t, qu, t);
    q_norm(t);
    bool changed = false;
    float most = 1.9199f; // 110 degrees
    float th = q_angle(t);
    if (th > most) { // the pelvis turns by what is past the most: hips' = hips T T'^-1 (the upper chest stays)
        float tc[4], ti[4];
        q_pow(t, most / th, tc);
        q_inv(tc, ti);
        q_mul(qh, t, e);
        q_mul(e, ti, qh);
        q_norm(qh);
        memcpy(t, tc, sizeof t);
        changed = true;
    }
    float third[4];
    q_pow(t, 1.0f / 3.0f, third);
    if (q_angle(qs) + q_angle(qc) + q_angle(qu) > q_angle(t) + 0.05f) changed = true; // a fold: more turn than the trunk's
    memcpy(qs, third, sizeof third), memcpy(qc, third, sizeof third), memcpy(qu, third, sizeof third);
    float* qn = &R[MBJ_NECK * 4];
    float* qd = &R[MBJ_HEAD * 4];
    float nmost = 1.0472f; // 60 degrees
    float nt = q_angle(qn);
    if (nt > nmost) { // head' = neck'^-1 neck head
        float nc[4], ni[4];
        q_pow(qn, nmost / nt, nc);
        q_inv(nc, ni);
        q_mul(ni, qn, e);
        q_mul(e, qd, qd);
        q_norm(qd);
        memcpy(qn, nc, sizeof nc);
        changed = true;
    }
    return changed;
}

// A bone's world turn g brought toward the typical one f, in two parts: where the bone points (axis: its child's rest
// offset, in its own frame), a visible spin, turned back; then its twist about itself, which moves no joint (the
// solve's chest and collarbones spun round their own length with the joints still: straightened along the shortest
// way, the shoulders swung and the hands popped). Each part from 40 degrees off, fully past 70. false: left as it was.
static bool fix_turn(const float* g, const float* f, const float* axis, float* ng) {
    float dg[3], df[3];
    q_rotate(g, axis, dg);
    q_rotate(f, axis, df);
    float cs = fmaxf(-1.0f, fminf(1.0f, dg[0] * df[0] + dg[1] * df[1] + dg[2] * df[2]));
    float ws = spike_weight(acosf(cs));
    memcpy(ng, g, sizeof(float) * 4);
    bool changed = false;
    if (ws > 0) { // the swing from dg to df, part ws
        float ax[3] = { dg[1] * df[2] - dg[2] * df[1], dg[2] * df[0] - dg[0] * df[2], dg[0] * df[1] - dg[1] * df[0] };
        float l = sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
        float th = acosf(cs) * ws;
        if (l < 1e-6f) ax[0] = dg[1], ax[1] = -dg[0], ax[2] = 0, l = hypotf(dg[0], dg[1]) + 1e-9f; // opposite
        float sh = sinf(0.5f * th) / l, sw[4] = { cosf(0.5f * th), ax[0] * sh, ax[1] * sh, ax[2] * sh };
        q_mul(sw, ng, ng);
        q_norm(ng);
        changed = true;
    }
    // the twist about where the bone now points
    float d[3], gi[4], c[4];
    q_rotate(ng, axis, d);
    q_inv(ng, gi);
    q_mul(f, gi, c);
    float pr = c[1] * d[0] + c[2] * d[1] + c[3] * d[2];
    float tw[4] = { c[0], d[0] * pr, d[1] * pr, d[2] * pr };
    float tl = sqrtf(tw[0] * tw[0] + tw[1] * tw[1] + tw[2] * tw[2] + tw[3] * tw[3]);
    if (tl > 1e-6f) {
        for (int k = 0; k < 4; k++) tw[k] /= tl;
        float wt = spike_weight(q_angle(tw));
        if (wt > 0) {
            float tp[4];
            q_pow(tw, wt, tp);
            q_mul(tp, ng, ng);
            q_norm(ng);
            changed = true;
        }
    }
    return changed;
}

static void bone_axis(const MocapActorProfile* prof, int child, float* axis) {
    const float* o = prof->offset[child];
    float l = sqrtf(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
    if (l < 1e-6f) axis[0] = 0, axis[1] = 0, axis[2] = 1;
    else axis[0] = o[0] / l, axis[1] = o[1] / l, axis[2] = o[2] / l;
}

int mocap_motion_despin(const MocapActorProfile* prof, int n, double rate, float* joints, float* rot) {
    if (!prof || n < 5 || !joints || !rot) return 0;
    if (rate <= 0) rate = 60.0;
    int r = (int)ceilf(0.3f * (float)rate);
    if (r > 120) r = 120;
    uint8_t* fixed = calloc((size_t)n, 1);
    if (!fixed) return 0;
    int folds = 0;
    // 1. the hips' turn in the world, then 2. the upper chest's (what places the shoulders) over them
    float* Q = malloc(sizeof(float) * 8 * (size_t)n);
    if (!Q) {
        free(fixed);
        return 0;
    }
    float* QR = Q + 4 * (size_t)n;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < n; i++) {
            const float* R = &rot[(size_t)i * MBJ_COUNT * 4];
            float* g = &Q[(size_t)i * 4];
            memcpy(g, &R[MBJ_HIPS * 4], sizeof(float) * 4);
            if (pass) {
                static const int up3[3] = { MBJ_SPINE, MBJ_CHEST, MBJ_UPPER_CHEST };
                for (int c = 0; c < 3; c++) q_mul(g, &R[up3[c] * 4], g);
            }
        }
        quat_reference(Q, n, r, QR);
        for (int i = 0; i < n; i++) {
            float* g = &Q[(size_t)i * 4];
            float ng[4], axis[3];
            bone_axis(prof, pass ? MBJ_NECK : MBJ_SPINE, axis);
            if (!fix_turn(g, &QR[(size_t)i * 4], axis, ng)) continue;
            // what the video sees keeps its turn in the world: the hips' fix leaves the upper chest where it was, the
            // upper chest's leaves the arms (they matched the picture)
            float* R = &rot[(size_t)i * MBJ_COUNT * 4];
            float uc[4], hi[4], t[4];
            memcpy(uc, &R[MBJ_HIPS * 4], sizeof uc);
            static const int up3[3] = { MBJ_SPINE, MBJ_CHEST, MBJ_UPPER_CHEST };
            for (int k = 0; k < 3; k++) q_mul(uc, &R[up3[k] * 4], uc);
            float target[4]; // the upper chest's turn in the world after the fix
            if (!pass) { // thigh' = hips'^-1 hips thigh (the legs keep their turn)
                float ni[4], d[4];
                q_inv(ng, ni);
                q_mul(ni, &R[MBJ_HIPS * 4], d);
                static const int th[2] = { MBJ_L_UPPER_LEG, MBJ_R_UPPER_LEG };
                for (int k = 0; k < 2; k++) q_mul(d, &R[th[k] * 4], &R[th[k] * 4]), q_norm(&R[th[k] * 4]);
                memcpy(target, uc, sizeof uc), memcpy(&R[MBJ_HIPS * 4], ng, sizeof ng);
            } else
                memcpy(target, ng, sizeof ng);
            q_inv(&R[MBJ_HIPS * 4], hi);
            q_mul(hi, target, t); // the trunk from the hips to it, spread over the spine
            q_norm(t);
            static const float idq[4] = { 1, 0, 0, 0 };
            memcpy(&R[MBJ_SPINE * 4], t, sizeof t);
            memcpy(&R[MBJ_CHEST * 4], idq, sizeof idq), memcpy(&R[MBJ_UPPER_CHEST * 4], idq, sizeof idq);
            trunk_as_spine(R);
            if (pass) { // child' = new^-1 old child: the neck and the collarbones keep their turn
                float nw[4], ni[4], d[4];
                memcpy(nw, &R[MBJ_HIPS * 4], sizeof nw);
                for (int k = 0; k < 3; k++) q_mul(nw, &R[up3[k] * 4], nw);
                q_inv(nw, ni);
                q_mul(ni, uc, d);
                static const int kids[3] = { MBJ_NECK, MBJ_L_SHOULDER, MBJ_R_SHOULDER };
                for (int k = 0; k < 3; k++) q_mul(d, &R[kids[k] * 4], &R[kids[k] * 4]), q_norm(&R[kids[k] * 4]);
            }
            fixed[i] = 1;
        }
    }
    // 3. the collarbones (where the shoulders are), the upper arms keeping their turn
    for (int side = 0; side < 2; side++) {
        int c = side ? MBJ_R_SHOULDER : MBJ_L_SHOULDER, u = side ? MBJ_R_UPPER_ARM : MBJ_L_UPPER_ARM;
        for (int i = 0; i < n; i++) {
            const float* R = &rot[(size_t)i * MBJ_COUNT * 4];
            float* g = &Q[(size_t)i * 4];
            memcpy(g, &R[MBJ_HIPS * 4], sizeof(float) * 4);
            static const int up3c[3] = { MBJ_SPINE, MBJ_CHEST, MBJ_UPPER_CHEST };
            for (int k = 0; k < 3; k++) q_mul(g, &R[up3c[k] * 4], g);
            q_mul(g, &R[c * 4], g);
        }
        quat_reference(Q, n, r, QR);
        for (int i = 0; i < n; i++) {
            float* g = &Q[(size_t)i * 4];
            float ng[4], ngi[4], d[4], ci[4], pg[4], pgi[4], axis[3];
            bone_axis(prof, u, axis);
            if (!fix_turn(g, &QR[(size_t)i * 4], axis, ng)) continue;
            float* R = &rot[(size_t)i * MBJ_COUNT * 4];
            q_inv(ng, ngi); // upper arm' = new^-1 old upper arm
            q_mul(ngi, g, d);
            q_mul(d, &R[u * 4], &R[u * 4]);
            q_norm(&R[u * 4]);
            q_inv(&R[c * 4], ci); // collarbone' = parent^-1 new, the parent's turn = old collarbone^-1
            q_mul(g, ci, pg);
            q_inv(pg, pgi);
            q_mul(pgi, ng, &R[c * 4]);
            q_norm(&R[c * 4]);
            fixed[i] = 1;
        }
    }
    free(Q);
    // 4. every frame's trunk bent as a spine bends (after the turns came back: a chest spun round its own length,
    // spread over the spine, bent it all over and the shoulders jumped)
    for (int i = 0; i < n; i++) folds += trunk_as_spine(&rot[(size_t)i * MBJ_COUNT * 4]);
    int nf = folds;
    for (int i = 0; i < n; i++) {
        nf += fixed[i];
        float* J = &joints[(size_t)i * MBJ_COUNT * 3];
        float root[3] = { J[0], J[1], J[2] };
        mocap_skel_fk(prof, root, (const float (*)[4]) & rot[(size_t)i * MBJ_COUNT * 4], J);
    }
    free(fixed);
    return nf;
}

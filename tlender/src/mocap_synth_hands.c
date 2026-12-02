// The bench of the hands (MC8): known gestures, the cameras, the networks' noise, the measures. See mocap_synth_hands.h.
#include "mocap_synth_hands.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PI_F 3.14159265358979f
#define DEG(x) ((x) * (PI_F / 180.0f))
#define TRANSITION 0.45f // seconds from one gesture to the next

static const char* const k_gesture_names[MHS_G_N] = {
    "aberta", "punho", "apontar", "pinça", "contar 1", "contar 2", "contar 3", "contar 4", "contar 5", "segurar",
    "palma no peito",
};
const char* mhs_gesture_name(int g) { return g >= 0 && g < MHS_G_N ? k_gesture_names[g] : "transição"; }

// The gestures' angles (degrees, mocap_hands.h's order: the thumb's CMC flexion, abduction, twist, MCP, IP; then per
// finger MCP flexion, abduction, PIP, DIP). The pinch and the hold are then closed onto their contact by the solver.
static const float k_gestures[MHS_G_N][MH_ANGLES] = {
    /* aberta  */ { 0, 30, 10, 5, 5, 5, 10, 8, 5, 5, 0, 8, 5, 5, -8, 8, 5, 5, -18, 8, 5 },
    /* punho   */ { 40, 2, 50, 40, 30, 85, 3, 100, 55, 88, 0, 102, 58, 88, -3, 100, 58, 85, -6, 98, 55 },
    /* apontar */ { 38, 5, 45, 32, 22, 0, 5, 3, 2, 88, 0, 102, 58, 88, -3, 100, 58, 85, -6, 98, 55 },
    /* pinça   */ { 30, 30, 45, 15, 10, 35, 5, 40, 25, 40, 0, 50, 30, 45, -4, 60, 35, 50, -10, 65, 40 },
    /* contar1 */ { 38, 5, 45, 32, 22, 0, 5, 3, 2, 88, 0, 102, 58, 88, -3, 100, 58, 85, -6, 98, 55 },
    /* contar2 */ { 38, 5, 45, 30, 22, 0, 10, 3, 2, 0, -5, 3, 2, 88, -3, 100, 58, 85, -6, 98, 55 },
    /* contar3 */ { 36, 5, 45, 30, 22, 0, 10, 3, 2, 0, -2, 3, 2, 2, -8, 4, 2, 85, -6, 98, 55 },
    /* contar4 */ { 36, 2, 50, 35, 25, 0, 10, 3, 2, 0, -2, 3, 2, 2, -8, 4, 2, 3, -18, 5, 3 },
    /* contar5 */ { 0, 40, 10, 0, 0, 0, 10, 3, 2, 0, -2, 3, 2, 2, -8, 4, 2, 3, -18, 5, 3 },
    /* segurar */ { 40, 25, 50, 15, 10, 40, 0, 45, 25, 40, 0, 45, 25, 40, -3, 45, 25, 40, -8, 45, 25 },
    /* peito   */ { 0, 15, 0, 0, 0, 3, 6, 3, 2, 3, 0, 3, 2, 3, -5, 3, 2, 3, -10, 3, 2 },
};

typedef struct Seg {
    uint8_t g;
    float hold;
} Seg;
// ~18 s per hand. Right: the gestures in order, the palm on the chest, a short hidden span while it changes from 3 to 4.
// Left: holds the ball (hidden for 0.9 s while holding it), then the others.
static const Seg k_right[] = {
    { MHS_G_OPEN, 0.8f },   { MHS_G_FIST, 1.2f },   { MHS_G_POINT, 1.2f },  { MHS_G_PINCH, 1.4f },
    { MHS_G_COUNT1, 0.8f }, { MHS_G_COUNT2, 0.8f }, { MHS_G_COUNT3, 0.8f }, { MHS_G_COUNT4, 0.8f },
    { MHS_G_COUNT5, 0.8f }, { MHS_G_HOLD, 1.4f },   { MHS_G_PALM_BODY, 1.6f }, { MHS_G_OPEN, 3.0f },
};
static const Seg k_left[] = {
    { MHS_G_OPEN, 0.8f },   { MHS_G_HOLD, 3.0f },   { MHS_G_PINCH, 1.2f },  { MHS_G_COUNT1, 0.7f },
    { MHS_G_COUNT2, 0.7f }, { MHS_G_COUNT3, 0.7f }, { MHS_G_COUNT4, 0.7f }, { MHS_G_COUNT5, 0.7f },
    { MHS_G_FIST, 1.2f },   { MHS_G_POINT, 1.2f },  { MHS_G_OPEN, 4.6f },
};
#define N_RIGHT ((int)(sizeof k_right / sizeof k_right[0]))
#define N_LEFT ((int)(sizeof k_left / sizeof k_left[0]))

// --- Small math ----------------------------------------------------------------------------------------------------

static inline float dot3(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static inline void sub3(const float a[3], const float b[3], float o[3]) { o[0] = a[0] - b[0], o[1] = a[1] - b[1], o[2] = a[2] - b[2]; }
static inline float len3(const float a[3]) { return sqrtf(dot3(a, a)); }
static inline float dist3(const float a[3], const float b[3]) {
    float d[3];
    sub3(a, b, d);
    return len3(d);
}
static inline void norm3(float a[3]) {
    float l = len3(a);
    if (l > 1e-12f) a[0] /= l, a[1] /= l, a[2] /= l;
}
static inline void cross3(const float a[3], const float b[3], float o[3]) {
    float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
    o[0] = x, o[1] = y, o[2] = z;
}
static inline float smooth(float k) {
    k = k < 0 ? 0 : (k > 1 ? 1 : k);
    return k * k * (3 - 2 * k);
}

static void quat_from_cols(const float X[3], const float Y[3], const float Z[3], float q[4]) {
    float m[9] = { X[0], Y[0], Z[0], X[1], Y[1], Z[1], X[2], Y[2], Z[2] };
    mh_mat_to_quat(m, q);
}

static void slerp(const float a[4], const float b[4], float t, float o[4]) {
    float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3], bb[4] = { b[0], b[1], b[2], b[3] };
    if (d < 0) d = -d, bb[0] = -b[0], bb[1] = -b[1], bb[2] = -b[2], bb[3] = -b[3];
    float wa, wb;
    if (d > 0.9995f) wa = 1 - t, wb = t;
    else {
        float th = acosf(d), s = sinf(th);
        wa = sinf((1 - t) * th) / s, wb = sinf(t * th) / s;
    }
    float l = 0;
    for (int i = 0; i < 4; i++) o[i] = wa * a[i] + wb * bb[i], l += o[i] * o[i];
    l = sqrtf(l);
    for (int i = 0; i < 4; i++) o[i] /= l;
}

static uint32_t rng_u32(uint32_t* s) {
    uint32_t x = *s ? *s : 0x9e3779b9u;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return *s = x;
}
static float rng_unit(uint32_t* s) { return (float)(rng_u32(s) >> 8) / 16777216.0f; }
static float rng_normal(uint32_t* s) {
    float u = rng_unit(s), v = rng_unit(s);
    if (u < 1e-7f) u = 1e-7f;
    return sqrtf(-2.0f * logf(u)) * cosf(2.0f * PI_F * v);
}

// --- The actor and the gestures --------------------------------------------------------------------------------------

// The actor's hand: an average hand of 0.178 m, each bone and base a little different (the solver measures it)
static void actor_hand(MhHandModel* m, uint32_t* rng) {
    mh_model_default(m, 0.178f);
    for (int f = 0; f < 5; f++) {
        for (int k = 0; k < 3; k++) m->len[f][k] *= 1.0f + 0.06f * (2 * rng_unit(rng) - 1);
        for (int i = 0; i < 3; i++) m->base[f][i] += 0.003f * (2 * rng_unit(rng) - 1);
    }
    m->base[2][1] = m->base[2][2] = 0, m->base[1][2] = m->base[4][2] = 0; // the frame's definition (mocap_hands.h)
    m->hand_length = m->base[2][0] + m->len[2][0] + m->len[2][1] + m->len[2][2];
}

static void palm_center(const float pts[MH_POINTS][3], const float rot[4], float L, float out[3]) {
    static const int pp[5] = { 0, 5, 9, 13, 17 };
    float Z[3], z[3] = { 0, 0, 1 };
    mh_quat_rotate(rot, z, Z);
    out[0] = out[1] = out[2] = 0;
    for (int i = 0; i < 5; i++)
        for (int k = 0; k < 3; k++) out[k] += pts[pp[i]][k] * 0.2f;
    for (int k = 0; k < 3; k++) out[k] += Z[k] * 0.012f * L / 0.185f;
}

// Closes a pose onto targets by the solver itself (no images): the pinch's tips together, the hold's tips on the ball
static void close_pose(const MhHandModel* m, int hand, MhPose* p, int g, float ball_local[4]) {
    static const int tips[5] = { 4, 8, 12, 16, 20 };
    MhSolveOpts o;
    mh_solve_defaults(&o);
    o.w_prior = 0.3f, o.w_coupling = 0.0f, o.iterations = 30;
    MhObs none;
    memset(&none, 0, sizeof none);
    MhPose prior = *p;
    for (int round = 0; round < 8; round++) {
        float pts[MH_POINTS][3];
        mh_pose_points(m, hand, p, pts, NULL);
        o.targets = 0;
        if (g == MHS_G_PINCH) {
            // the thumb's pad on the index's: the tips two pad radii apart, the index held
            float d[3];
            sub3(pts[4], pts[8], d);
            norm3(d);
            o.target_point[0] = 4, o.target_point[1] = 8;
            for (int k = 0; k < 3; k++) o.target_pos[0][k] = pts[8][k] + d[k] * 2 * m->tip_radius, o.target_pos[1][k] = pts[8][k];
            o.target_w[0] = 400, o.target_w[1] = 100;
            o.targets = 2;
        } else {
            // each tip on the ball's surface (its pad: the radius plus the tip's)
            float c[3];
            mh_quat_rotate(p->rot, ball_local, c);
            for (int k = 0; k < 3; k++) c[k] += p->wrist[k];
            for (int i = 0; i < 5; i++) {
                float d[3];
                sub3(pts[tips[i]], c, d);
                norm3(d);
                o.target_point[i] = tips[i];
                for (int k = 0; k < 3; k++) o.target_pos[i][k] = c[k] + d[k] * (ball_local[3] + m->tip_radius);
                o.target_w[i] = 400;
            }
            o.targets = 5;
        }
        mh_solve(m, hand, &none, &prior, &o, p, NULL);
        memcpy(prior.a, p->a, sizeof prior.a); // the prior keeps the wrist and the rotation; the angles follow
    }
}

typedef struct HandPlan {
    const Seg* seg;
    int n;
    float start[16];        // each segment's start (s)
    float angles[MHS_G_N][MH_ANGLES]; // radians, the pinch and the hold closed
    float ball_local[4];    // the ball in the hand's frame (center, radius)
    MhPose body_pose;       // the palm on the chest
    float hide0, hide1;     // the hidden span (s)
} HandPlan;

static void free_pose(int hand, double t, MhPose* p) {
    float s = hand == MH_LEFT ? 1.0f : -1.0f; // the left hand at +x (the actor faces -y)
    float ph = hand == MH_LEFT ? 1.3f : 0.0f;
    float tt = (float)t;
    p->wrist[0] = s * 0.20f + 0.05f * sinf(0.7f * tt + ph);
    p->wrist[1] = -0.42f + 0.025f * cosf(0.9f * tt + ph);
    p->wrist[2] = 1.18f + 0.03f * sinf(1.1f * tt + ph);
    // the fingers ahead and up, the palm toward the middle; it turns (pronation +-63 degrees) and bends (+-20)
    float X[3] = { 0, -0.6f, 0.8f }, Z[3] = { -s, 0, 0 }, Y[3], base[4], q1[4], q2[4], t1[4];
    cross3(Z, X, Y);
    quat_from_cols(X, Y, Z, base);
    float ax[3] = { 1, 0, 0 }, ay[3] = { 0, 1, 0 };
    mh_quat_from_axis_angle(ax, 1.1f * sinf(0.45f * tt + ph), q1);
    mh_quat_from_axis_angle(ay, 0.35f * sinf(0.8f * tt + 2 * ph), q2);
    mh_quat_mul(base, q1, t1);
    mh_quat_mul(t1, q2, p->rot);
}

static void plan_hand(HandPlan* hp, const MhHandModel* m, int hand, const MhCollider* torso) {
    hp->seg = hand == MH_LEFT ? k_left : k_right;
    hp->n = hand == MH_LEFT ? N_LEFT : N_RIGHT;
    float t = 0;
    for (int i = 0; i < hp->n; i++) hp->start[i] = t, t += hp->seg[i].hold + TRANSITION;
    for (int g = 0; g < MHS_G_N; g++)
        for (int a = 0; a < MH_ANGLES; a++) hp->angles[g][a] = DEG(k_gestures[g][a]);
    float L = m->hand_length;
    // the pinch, closed at a neutral hand
    MhPose p;
    float q0[4] = { 1, 0, 0, 0 }, zero[3] = { 0, 0, 0 };
    mh_pose_rest(&p, zero, q0);
    memcpy(p.a, hp->angles[MHS_G_PINCH], sizeof p.a);
    close_pose(m, hand, &p, MHS_G_PINCH, NULL);
    memcpy(hp->angles[MHS_G_PINCH], p.a, sizeof p.a);
    // the ball (8 cm across for a hand of 0.185 m) against the palm
    float pts[MH_POINTS][3], pc[3];
    mh_pose_rest(&p, zero, q0);
    memcpy(p.a, hp->angles[MHS_G_HOLD], sizeof p.a);
    mh_pose_points(m, hand, &p, pts, NULL);
    palm_center(pts, q0, L, pc);
    float R = 0.040f * L / 0.185f;
    hp->ball_local[0] = pc[0] + 0.012f * L / 0.185f, hp->ball_local[1] = pc[1], hp->ball_local[2] = pc[2] + R, hp->ball_local[3] = R;
    close_pose(m, hand, &p, MHS_G_HOLD, hp->ball_local);
    memcpy(hp->angles[MHS_G_HOLD], p.a, sizeof p.a);
    // the palm on the chest: fingers up, the palm against the torso's surface on the hand's side
    MhPose b;
    mh_pose_rest(&b, zero, q0);
    memcpy(b.a, hp->angles[MHS_G_PALM_BODY], sizeof b.a);
    float side = hand == MH_LEFT ? 0.07f : -0.07f, n[3] = { side, -sqrtf(torso->r * torso->r - side * side), 0 };
    norm3(n);
    float X[3] = { 0, 0, 1 }, Z[3] = { -n[0], -n[1], -n[2] }, Y[3];
    cross3(Z, X, Y);
    quat_from_cols(X, Y, Z, b.rot);
    mh_pose_points(m, hand, &b, pts, NULL);
    palm_center(pts, b.rot, L, pc);
    float surf[3] = { n[0] * torso->r, n[1] * torso->r, 1.24f };
    for (int k = 0; k < 3; k++) b.wrist[k] = surf[k] - pc[k];
    hp->body_pose = b;
    // the hidden span
    if (hand == MH_LEFT) hp->hide0 = hp->start[1] + 1.0f, hp->hide1 = hp->hide0 + 0.9f; // holding the ball
    else hp->hide0 = hp->start[6] + 0.5f, hp->hide1 = hp->hide0 + 0.6f; // from 3 to 4 while hidden
}

// The truth of a hand at time t
static void truth_at(const HandPlan* hp, int hand, double t, MhPose* out, int* gesture, float ball[4]) {
    int i = hp->n - 1;
    for (int k = 0; k < hp->n; k++)
        if (t < hp->start[k] + hp->seg[k].hold + TRANSITION) {
            i = k;
            break;
        }
    float local_t = (float)(t - hp->start[i]);
    int g0 = hp->seg[i].g, g1 = i + 1 < hp->n ? hp->seg[i + 1].g : g0;
    float k = local_t <= hp->seg[i].hold ? 0.0f : smooth((local_t - hp->seg[i].hold) / TRANSITION);
    *gesture = k == 0.0f ? g0 : 255;
    // angles: the gestures blended, plus small living moves (not where a contact must hold)
    bool fixed0 = g0 == MHS_G_PINCH || g0 == MHS_G_HOLD || g0 == MHS_G_PALM_BODY;
    bool fixed1 = g1 == MHS_G_PINCH || g1 == MHS_G_HOLD || g1 == MHS_G_PALM_BODY;
    float wig = (1 - k) * (fixed0 ? 0.0f : 1.0f) + k * (fixed1 ? 0.0f : 1.0f);
    MhPose p;
    for (int a = 0; a < MH_ANGLES; a++) {
        float v = hp->angles[g0][a] * (1 - k) + hp->angles[g1][a] * k;
        v += wig * DEG(3.0f) * sinf((float)t * (1.7f + 0.13f * (float)a) + (float)a * 0.7f + (float)hand);
        p.a[a] = v;
    }
    // the wrist: free, or on the chest (blended in and out)
    free_pose(hand, t, &p);
    float wb = (g0 == MHS_G_PALM_BODY ? 1 - k : 0) + (g1 == MHS_G_PALM_BODY ? k : 0);
    if (wb > 0) {
        for (int c = 0; c < 3; c++) p.wrist[c] = p.wrist[c] * (1 - wb) + hp->body_pose.wrist[c] * wb;
        float r[4];
        slerp(p.rot, hp->body_pose.rot, wb, r);
        memcpy(p.rot, r, sizeof r);
    }
    *out = p;
    // the ball while holding: from the middle of the grasp to the middle of the release (the fingers still around it;
    // the contacts follow the geometry)
    memset(ball, 0, sizeof(float) * 4);
    if ((g0 == MHS_G_HOLD && k < 0.5f) || (g1 == MHS_G_HOLD && k >= 0.5f)) {
        float c[3];
        mh_quat_rotate(p.rot, hp->ball_local, c);
        for (int q = 0; q < 3; q++) ball[q] = c[q] + p.wrist[q];
        ball[3] = hp->ball_local[3];
    }
}

static void look_at(MhCam* c, const float pos[3], const float target[3], float half_w, int w, int h) {
    float fwd[3], up[3] = { 0, 0, 1 }, right[3], u[3];
    sub3(target, pos, fwd);
    norm3(fwd);
    cross3(fwd, up, right);
    norm3(right);
    cross3(right, fwd, u);
    mh_cam_from_axes(c, pos, fwd, right, u, half_w, half_w * (float)h / (float)w, w, h);
}

// The true contacts of a pose: fingertips and palm within 6 mm of the body or the ball; the pinch
static uint32_t true_contacts(const MhHandModel* m, const MhPose* p, const float pts[MH_POINTS][3], const MhCollider* body,
                              int nbody, const float ball[4]) {
    static const int tips[5] = { 4, 8, 12, 16, 20 };
    float pc[3];
    palm_center(pts, p->rot, m->hand_length, pc);
    uint32_t c = 0;
    for (int i = 0; i < 6; i++) {
        const float* q = i < 5 ? pts[tips[i]] : pc;
        float r = i < 5 ? m->tip_radius : 0.0f;
        for (int b = 0; b < nbody; b++)
            if (mh_capsule_dist(&body[b], q, NULL, NULL) - r < 0.006f) c |= 1u << i;
        if (ball[3] > 0) {
            MhCollider s = { { ball[0], ball[1], ball[2] }, { ball[0], ball[1], ball[2] }, ball[3], -2, MH_COL_OBJECT };
            if (mh_capsule_dist(&s, q, NULL, NULL) - r < 0.006f) c |= 1u << i;
        }
    }
    for (int f = 1; f < 5; f++)
        if (dist3(pts[4], pts[tips[f]]) < 2 * m->tip_radius + 0.004f) c |= MH_C_PINCH | MH_C_THUMB | (1u << f);
    return c;
}

bool mhs_generate(MhsTake* k, double rate, uint32_t seed) {
    memset(k, 0, sizeof *k);
    uint32_t rng = seed ? seed : 1;
    k->rate = rate > 0 ? rate : 30;
    // the body: the torso and the head (the actor stands at the origin and faces -y)
    k->body[0] = (MhCollider){ { 0, 0, 0.95f }, { 0, 0, 1.38f }, 0.15f, 1, MH_COL_BODY };
    k->body[1] = (MhCollider){ { 0, 0, 1.62f }, { 0, 0, 1.62f }, 0.11f, 2, MH_COL_BODY };
    HandPlan plan[2];
    float dur = 0;
    for (int h = 0; h < 2; h++) {
        actor_hand(&k->model[h], &rng);
        plan_hand(&plan[h], &k->model[h], h, &k->body[0]);
        float d = plan[h].start[plan[h].n - 1] + plan[h].seg[plan[h].n - 1].hold;
        dur = d > dur ? d : dur;
    }
    k->frames = (int)(dur * k->rate);
    int n = k->frames;
    k->t = malloc(sizeof(double) * (size_t)n);
    for (int h = 0; h < 2; h++) {
        k->pose[h] = malloc(sizeof(MhPose) * (size_t)n);
        k->pts[h] = malloc(sizeof(float[MH_POINTS][3]) * (size_t)n);
        k->local[h] = malloc(sizeof(float[MH_BONES][4]) * (size_t)n);
        k->contact[h] = calloc((size_t)n, sizeof(uint32_t));
        k->gesture[h] = malloc((size_t)n);
        k->hidden[h] = calloc((size_t)n, 1);
        k->ball[h] = calloc((size_t)n, sizeof(float[4]));
        if (!k->pose[h] || !k->pts[h] || !k->local[h] || !k->contact[h] || !k->gesture[h] || !k->hidden[h] || !k->ball[h]) {
            mhs_free(k);
            return false;
        }
    }
    for (int f = 0; f < n; f++) {
        double t = (double)f / k->rate;
        k->t[f] = t;
        for (int h = 0; h < 2; h++) {
            int g;
            truth_at(&plan[h], h, t, &k->pose[h][f], &g, k->ball[h][f]);
            k->gesture[h][f] = (uint8_t)g;
            mh_pose_points(&k->model[h], h, &k->pose[h][f], k->pts[h][f], NULL);
            mh_pose_local(&k->model[h], h, &k->pose[h][f], k->local[h][f]);
            k->contact[h][f] = true_contacts(&k->model[h], &k->pose[h][f], k->pts[h][f], k->body, 2, k->ball[h][f]);
            k->hidden[h][f] = t >= plan[h].hide0 && t < plan[h].hide1;
        }
    }
    // the cameras: four 1080p around the actor at 3.2 m (front left, left, back, right), a webcam close to the hands
    static const float az[4] = { -20, 70, 160, 250 }, hgt[4] = { 1.6f, 1.7f, 1.6f, 1.8f };
    float target[3] = { 0, -0.3f, 1.2f };
    for (int c = 0; c < 4; c++) {
        float a = DEG(az[c]), pos[3] = { 3.2f * sinf(a), -3.2f * cosf(a), hgt[c] };
        look_at(&k->cam[c], pos, target, tanf(DEG(27)), 1920, 1080);
        snprintf(k->cam_name[c], sizeof k->cam_name[c], "cam%d (1080p, 3,2 m)", c);
    }
    float wpos[3] = { 0, -1.0f, 1.4f }, wt[3] = { 0, -0.4f, 1.2f };
    look_at(&k->cam[4], wpos, wt, tanf(DEG(32)), 1280, 720);
    snprintf(k->cam_name[4], sizeof k->cam_name[4], "webcam (720p, 0,6 m)");
    k->cams = 5;
    return true;
}

void mhs_free(MhsTake* k) {
    free(k->t);
    for (int h = 0; h < 2; h++) {
        free(k->pose[h]), free(k->pts[h]), free(k->local[h]), free(k->contact[h]), free(k->gesture[h]);
        free(k->hidden[h]), free(k->ball[h]);
    }
    memset(k, 0, sizeof *k);
}

int mhs_colliders(const MhsTake* k, int f, MhCollider* out, int cap) {
    (void)f;
    int n = 0;
    for (int i = 0; i < 2 && n < cap; i++) out[n++] = k->body[i];
    return n;
}

// --- The observations ----------------------------------------------------------------------------------------------

void mhs_noise_crop(MhsNoise* n) {
    memset(n, 0, sizeof *n);
    n->frac = 0.02f, n->tip_mult = 1.4f, n->temporal = 0.6f, n->outlier = 0.01f;
    n->conf_seen = 0.9f, n->conf_hidden = 0.45f, n->hidden_mult = 3.0f;
    n->local3d_mm = 4.0f, n->local3d_scale = 1.07f, n->wrist_mm = 15.0f;
}
void mhs_noise_body(MhsNoise* n) {
    memset(n, 0, sizeof *n);
    n->frac = 0.05f, n->tip_mult = 1.5f, n->temporal = 0.6f, n->outlier = 0.03f;
    n->conf_seen = 0.3f, n->conf_hidden = 0.22f, n->hidden_mult = 2.5f;
    n->local3d_mm = 0, n->wrist_mm = 15.0f;
}

// The distance between two segments
static float seg_seg(const float p1[3], const float q1[3], const float p2[3], const float q2[3]) {
    float d1[3], d2[3], r[3];
    sub3(q1, p1, d1), sub3(q2, p2, d2), sub3(p1, p2, r);
    float a = dot3(d1, d1), e = dot3(d2, d2), f = dot3(d2, r), s, t;
    if (a < 1e-12f && e < 1e-12f) return len3(r);
    if (a < 1e-12f) {
        s = 0, t = f / e;
        t = t < 0 ? 0 : (t > 1 ? 1 : t);
    } else {
        float c = dot3(d1, r);
        if (e < 1e-12f) {
            t = 0, s = -c / a;
            s = s < 0 ? 0 : (s > 1 ? 1 : s);
        } else {
            float b = dot3(d1, d2), den = a * e - b * b;
            s = den > 1e-12f ? (b * f - c * e) / den : 0;
            s = s < 0 ? 0 : (s > 1 ? 1 : s);
            t = (b * s + f) / e;
            if (t < 0) t = 0, s = -c / a;
            else if (t > 1) t = 1, s = (b - c) / a;
            s = s < 0 ? 0 : (s > 1 ? 1 : s);
        }
    }
    float c1[3], c2[3];
    for (int k = 0; k < 3; k++) c1[k] = p1[k] + d1[k] * s, c2[k] = p2[k] + d2[k] * t;
    return dist3(c1, c2);
}

static void cam_center(const MhCam* c, float o[3]) {
    for (int r = 0; r < 3; r++) o[r] = -(c->R[r] * c->t[0] + c->R[3 + r] * c->t[1] + c->R[6 + r] * c->t[2]);
}

// Is point j of the hand hidden from the camera center C (by the hand itself, the ball, the body)?
static bool occluded(const MhsTake* k, int hand, int f, int j, const float C[3]) {
    const float(*P)[3] = k->pts[hand][f];
    float target[3], d[3];
    sub3(P[j], C, d);
    float l = len3(d);
    for (int q = 0; q < 3; q++) target[q] = C[q] + d[q] * (1.0f - 0.012f / l); // stop short of the point's own surface
    // the fingers' bones (not the ones that end at j)
    for (int fi = 0; fi < 5; fi++)
        for (int s = 0; s < 3; s++) {
            int a = 1 + 4 * fi + s, b = a + 1;
            if (a == j || b == j) continue;
            if (seg_seg(C, target, P[a], P[b]) < 0.0085f) return true;
        }
    // the palm: wrist to each knuckle and across the knuckles (thick)
    static const int palm[8][2] = { { 0, 1 }, { 0, 5 }, { 0, 9 }, { 0, 13 }, { 0, 17 }, { 5, 9 }, { 9, 13 }, { 13, 17 } };
    for (int i = 0; i < 8; i++) {
        if (palm[i][0] == j || palm[i][1] == j) continue;
        if (seg_seg(C, target, P[palm[i][0]], P[palm[i][1]]) < 0.014f) return true;
    }
    const float* ball = k->ball[hand][f];
    if (ball[3] > 0 && seg_seg(C, target, ball, ball) < ball[3]) return true;
    for (int b = 0; b < 2; b++)
        if (seg_seg(C, target, k->body[b].a, k->body[b].b) < k->body[b].r) return true;
    // the other hand
    const float(*O)[3] = k->pts[1 - hand][f];
    for (int fi = 0; fi < 5; fi++)
        for (int s = 0; s < 3; s++)
            if (seg_seg(C, target, O[1 + 4 * fi + s], O[2 + 4 * fi + s]) < 0.0085f) return true;
    for (int i = 0; i < 5; i++)
        if (seg_seg(C, target, O[palm[i][0]], O[palm[i][1]]) < 0.014f) return true;
    return false;
}

void mhs_observe(const MhsTake* k, int f, int hand, const int* cams, int ncams, const MhsNoise* nz, MhsObsState* st,
                 MhObs* out) {
    memset(out, 0, sizeof *out);
    if (!st->init) {
        memset(st->err, 0, sizeof st->err);
        for (int c = 0; c < MHS_MAX_CAMS; c++)
            for (int j = 0; j < MH_POINTS; j++) st->err[c][j][0] = rng_normal(&st->rng), st->err[c][j][1] = rng_normal(&st->rng);
        for (int q = 0; q < 3; q++) st->wrist_err[q] = rng_normal(&st->rng);
        for (int j = 0; j < MH_POINTS; j++)
            for (int q = 0; q < 3; q++) st->l3_err[j][q] = rng_normal(&st->rng);
        st->init = true;
    }
    float rho = nz->temporal, w = sqrtf(1 - rho * rho);
    const float(*P)[3] = k->pts[hand][f];
    bool hidden = k->hidden[hand][f] != 0;
    out->views = ncams < MH_MAX_VIEWS ? ncams : MH_MAX_VIEWS;
    for (int v = 0; v < out->views; v++) {
        int ci = cams[v];
        const MhCam* cam = &k->cam[ci];
        MhView* vw = &out->view[v];
        vw->cam = cam;
        float C[3], uv0[2];
        cam_center(cam, C);
        float z = cam->R[6] * P[0][0] + cam->R[7] * P[0][1] + cam->R[8] * P[0][2] + cam->t[2];
        float size = z > 0.05f ? k->model[hand].hand_length * cam->fx / z : 0;
        bool front = mh_cam_project(cam, P[0], uv0);
        for (int j = 0; j < MH_POINTS; j++) {
            for (int q = 0; q < 2; q++) st->err[ci][j][q] = rho * st->err[ci][j][q] + w * rng_normal(&st->rng);
            float uv[2];
            if (hidden || !front || size < 3 || !mh_cam_project(cam, P[j], uv) || uv[0] < 0 || uv[1] < 0 ||
                uv[0] > (float)cam->width || uv[1] > (float)cam->height) {
                vw->conf[j] = 0;
                continue;
            }
            bool occ = occluded(k, hand, f, j, C);
            bool tip = j == 4 || j == 8 || j == 12 || j == 16 || j == 20;
            float sigma = nz->frac * size * (tip ? nz->tip_mult : 1.0f) * (occ ? nz->hidden_mult : 1.0f);
            vw->pt[j][0] = uv[0] + sigma * st->err[ci][j][0];
            vw->pt[j][1] = uv[1] + sigma * st->err[ci][j][1];
            if (rng_unit(&st->rng) < nz->outlier) {
                float a = 2 * PI_F * rng_unit(&st->rng);
                vw->pt[j][0] += 0.25f * size * cosf(a), vw->pt[j][1] += 0.25f * size * sinf(a);
            }
            vw->conf[j] = occ ? nz->conf_hidden : nz->conf_seen;
        }
    }
    // the network's metric 3D of the hand, in the first camera's axes, around the hand's center
    for (int j = 0; j < MH_POINTS; j++)
        for (int q = 0; q < 3; q++) st->l3_err[j][q] = 0.6f * st->l3_err[j][q] + 0.8f * rng_normal(&st->rng);
    if (nz->local3d_mm > 0 && out->views > 0 && !hidden) {
        int seen = 0;
        for (int j = 0; j < MH_POINTS; j++) seen += out->view[0].conf[j] > 0;
        if (seen >= 10) {
            const MhCam* cam = out->view[0].cam;
            float c[3] = { 0, 0, 0 };
            for (int j = 0; j < MH_POINTS; j++)
                for (int q = 0; q < 3; q++) c[q] += P[j][q] / MH_POINTS;
            for (int j = 0; j < MH_POINTS; j++) {
                float d[3];
                sub3(P[j], c, d);
                for (int r = 0; r < 3; r++) {
                    float x = (cam->R[r * 3] * d[0] + cam->R[r * 3 + 1] * d[1] + cam->R[r * 3 + 2] * d[2]) * nz->local3d_scale;
                    out->local3d[j][r] = x + st->l3_err[j][r] * nz->local3d_mm * 0.001f * (r == 2 ? 2.0f : 1.0f);
                }
            }
            out->has_local3d = true, out->local3d_view = 0, out->local3d_conf = 0.9f;
        }
    }
    // the wrist from the body's solver (it follows the arm even when the hand is hidden)
    for (int q = 0; q < 3; q++) st->wrist_err[q] = 0.9f * st->wrist_err[q] + 0.436f * rng_normal(&st->rng);
    if (nz->wrist_mm > 0) {
        for (int q = 0; q < 3; q++) out->wrist[q] = P[0][q] + st->wrist_err[q] * nz->wrist_mm * 0.001f;
        out->has_wrist = true, out->wrist_conf = 0.5f;
    }
}

void mhs_visibility(const MhsTake* k, int hand, float out[MHS_MAX_CAMS]) {
    for (int c = 0; c < k->cams; c++) {
        float C[3];
        cam_center(&k->cam[c], C);
        int seen = 0, total = 0;
        for (int f = 0; f < k->frames; f += 3)
            for (int j = 0; j < MH_POINTS; j++) {
                float uv[2];
                total++;
                if (k->hidden[hand][f] || !mh_cam_project(&k->cam[c], k->pts[hand][f][j], uv)) continue;
                if (uv[0] < 0 || uv[1] < 0 || uv[0] > (float)k->cam[c].width || uv[1] > (float)k->cam[c].height) continue;
                seen += !occluded(k, hand, f, j, C);
            }
        out[c] = total ? (float)seen / (float)total : 0;
    }
}

// --- The measures ----------------------------------------------------------------------------------------------------

void mhs_metrics(const MhsTake* k, int hand, const MhHandResult* res, double ms, MhsMetrics* m) {
    memset(m, 0, sizeof *m);
    static const int tips[5] = { 4, 8, 12, 16, 20 };
    double jsum = 0, tsum = 0, wsum = 0, rsum = 0, hsum = 0, jit = 0, jit_t = 0, hid = 0;
    int n = 0, nj = 0, nh = 0;
    long tp = 0, fp = 0, fn = 0, ptp = 0, pfp = 0, pfn = 0;
    double gap = 0;
    int ngap = 0;
    double gmm[MHS_G_N] = { 0 }, gdeg[MHS_G_N] = { 0 };
    int gn[MHS_G_N] = { 0 };
    for (int f = 0; f < k->frames; f++) {
        const float(*T)[3] = k->pts[hand][f];
        const float(*R)[3] = res[f].pts;
        double fj = 0, fr = 0;
        for (int j = 1; j < MH_POINTS; j++) {
            float a[3], b[3];
            sub3(R[j], R[0], a), sub3(T[j], T[0], b);
            fj += dist3(a, b) / 20.0;
        }
        for (int i = 0; i < 5; i++) {
            float a[3], b[3];
            sub3(R[tips[i]], R[0], a), sub3(T[tips[i]], T[0], b);
            tsum += dist3(a, b) / 5.0;
        }
        for (int j = 0; j < MH_POINTS; j++) wsum += dist3(R[j], T[j]) / 21.0;
        for (int b = 0; b < MH_BONES; b++) fr += mh_quat_angle(res[f].local[b], k->local[hand][f][b]) / 15.0;
        hsum += mh_quat_angle(res[f].pose.rot, k->pose[hand][f].rot);
        jsum += fj, rsum += fr, n++;
        if (k->hidden[hand][f]) hid += fj, nh++;
        int g = k->gesture[hand][f];
        if (g < MHS_G_N) gmm[g] += fj, gdeg[g] += fr, gn[g]++;
        if (f > 0) {
            for (int a = 0; a < MH_ANGLES; a++) {
                float dr = res[f].pose.a[a] - res[f - 1].pose.a[a], dt = k->pose[hand][f].a[a] - k->pose[hand][f - 1].a[a];
                jit += fabsf(dr - dt), jit_t += fabsf(dt);
            }
            nj++;
        }
        // contacts: the fingertips and the palm (bits 0..5), the pinch
        uint32_t tc = k->contact[hand][f], rc = res[f].contact;
        for (int b = 0; b < 6; b++) {
            bool t = (tc >> b) & 1, r = (rc >> b) & 1;
            tp += t && r, fp += !t && r, fn += t && !r;
        }
        bool tpin = tc & MH_C_PINCH, rpin = rc & MH_C_PINCH;
        ptp += tpin && rpin, pfp += !tpin && rpin, pfn += tpin && !rpin;
        if (tpin) gap += fabs(dist3(R[4], R[8]) - dist3(T[4], T[8])), ngap++;
    }
    // the hidden spans: the largest one-frame change of an angle from 0.3 s before to 0.3 s after each
    int pad = (int)(0.3 * k->rate);
    for (int f = 1; f < k->frames; f++) {
        bool near = false;
        for (int q = f - pad; q <= f + pad && !near; q++)
            if (q >= 0 && q < k->frames && k->hidden[hand][q]) near = true;
        if (!near) continue;
        for (int a = 0; a < MH_ANGLES; a++) {
            double dr = fabs(res[f].pose.a[a] - res[f - 1].pose.a[a]), dt = fabs(k->pose[hand][f].a[a] - k->pose[hand][f - 1].a[a]);
            if (dr > m->hidden_jump_deg) m->hidden_jump_deg = dr;
            if (dt > m->hidden_jump_truth_deg) m->hidden_jump_truth_deg = dt;
        }
    }
    const double r2d = 180.0 / 3.14159265358979;
    m->hidden_jump_deg *= r2d, m->hidden_jump_truth_deg *= r2d;
    m->frames = n;
    m->joint_mm = n ? jsum / n * 1000 : 0;
    m->tip_mm = n ? tsum / n * 1000 : 0;
    m->world_mm = n ? wsum / n * 1000 : 0;
    m->rot_deg = n ? rsum / n * r2d : 0;
    m->hand_rot_deg = n ? hsum / n * r2d : 0;
    m->jitter_deg = nj ? jit / nj / MH_ANGLES * r2d : 0;
    m->jitter_truth_deg = nj ? jit_t / nj / MH_ANGLES * r2d : 0;
    m->hidden_mm = nh ? hid / nh * 1000 : -1;
    m->contact_precision = tp + fp ? (double)tp / (double)(tp + fp) : 1;
    m->contact_recall = tp + fn ? (double)tp / (double)(tp + fn) : 1;
    m->pinch_precision = ptp + pfp ? (double)ptp / (double)(ptp + pfp) : 1;
    m->pinch_recall = ptp + pfn ? (double)ptp / (double)(ptp + pfn) : 1;
    m->pinch_gap_mm = ngap ? gap / ngap * 1000 : -1;
    m->ms = ms;
    for (int g = 0; g < MHS_G_N; g++) {
        m->gesture_frames[g] = gn[g];
        m->gesture_mm[g] = gn[g] ? gmm[g] / gn[g] * 1000 : -1;
        m->gesture_deg[g] = gn[g] ? gdeg[g] / gn[g] * r2d : -1;
    }
}

void mhs_metrics_merge(const MhsMetrics* a, const MhsMetrics* b, MhsMetrics* o) {
    double na = a->frames, nb = b->frames, n = na + nb;
    MhsMetrics r = *a;
    if (n <= 0) {
        *o = r;
        return;
    }
#define AVG(x) r.x = (a->x * na + b->x * nb) / n
    AVG(joint_mm), AVG(tip_mm), AVG(world_mm), AVG(rot_deg), AVG(hand_rot_deg), AVG(jitter_deg), AVG(jitter_truth_deg);
    AVG(contact_precision), AVG(contact_recall), AVG(ms);
#undef AVG
    r.frames = (int)n;
    r.hidden_mm = a->hidden_mm < 0 ? b->hidden_mm : (b->hidden_mm < 0 ? a->hidden_mm : 0.5 * (a->hidden_mm + b->hidden_mm));
    r.hidden_jump_deg = fmax(a->hidden_jump_deg, b->hidden_jump_deg);
    r.hidden_jump_truth_deg = fmax(a->hidden_jump_truth_deg, b->hidden_jump_truth_deg);
    r.pinch_precision = 0.5 * (a->pinch_precision + b->pinch_precision);
    r.pinch_recall = 0.5 * (a->pinch_recall + b->pinch_recall);
    r.pinch_gap_mm = a->pinch_gap_mm < 0 ? b->pinch_gap_mm : (b->pinch_gap_mm < 0 ? a->pinch_gap_mm : 0.5 * (a->pinch_gap_mm + b->pinch_gap_mm));
    for (int g = 0; g < MHS_G_N; g++) {
        int fa = a->gesture_frames[g], fb = b->gesture_frames[g];
        r.gesture_frames[g] = fa + fb;
        r.gesture_mm[g] = fa + fb ? ((fa ? a->gesture_mm[g] * fa : 0) + (fb ? b->gesture_mm[g] * fb : 0)) / (fa + fb) : -1;
        r.gesture_deg[g] = fa + fb ? ((fa ? a->gesture_deg[g] * fa : 0) + (fb ? b->gesture_deg[g] * fb : 0)) / (fa + fb) : -1;
    }
    *o = r;
}

// `tlender_tests mocap-videos`: several videos on the Mocap tab (mocap_videos.h) and several angles fused into one motion
// (mocap_fuse.h). Offline: the list (add, remove, roles "new person" / "another angle of", the groups, saved and read
// back), and a synthetic scene with a known truth: one actor (the skeleton of tests/data/mocap_engine/rig) seen by two
// cameras, each angle's "model result" with the drift of a model in the world and a wrong arm or leg where that camera
// does not see it, the second angle starting later; the sync by the 2D movement, the cameras by the actor, the fused
// motion against the truth (and against each angle alone), the people matched across the angles by their pose.
// With TLENDER_MOCAP_VIDEOS_PROJECTS="<model project A>;<model project B>" (TLENDER_MOCAP_VIDEOS_KIND, _OFFSET to skip
// the sync, _OUT=<folder>, _AUDIO="<video A>;<video B>", _START="<s>;<s>"): the real fusion of a two-camera take, the
// numbers, and the motions as mocap-video's motion.csv for tools/mocap_vs_truth.py (fused in every mode, each angle
// alone, with and without the fit, and the leave-out). Included by test_core.c.
#include "mocap_fuse.h"
#include "mocap_videos.h"
#include "mocap_engine_fit.h"

// --- The synthetic scene ------------------------------------------------------------------------------------------------
static void tmv_m3_mul(const float a[9], const float b[9], float o[9]) {
    float t[9];
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) t[r * 3 + c] = a[r * 3] * b[c] + a[r * 3 + 1] * b[3 + c] + a[r * 3 + 2] * b[6 + c];
    memcpy(o, t, sizeof t);
}
static void tmv_m3_v(const float a[9], const float v[3], float o[3]) {
    float t[3] = { a[0] * v[0] + a[1] * v[1] + a[2] * v[2], a[3] * v[0] + a[4] * v[1] + a[5] * v[2], a[6] * v[0] + a[7] * v[1] + a[8] * v[2] };
    memcpy(o, t, sizeof t);
}
static void tmv_rot(const float axis[3], float deg, float R[9]) {
    float l = sqrtf(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
    float k[3] = { axis[0] / l, axis[1] / l, axis[2] / l }, th = deg * 3.14159265f / 180.0f, c = cosf(th), s = sinf(th), v = 1 - c;
    R[0] = c + k[0] * k[0] * v, R[1] = k[0] * k[1] * v - k[2] * s, R[2] = k[0] * k[2] * v + k[1] * s;
    R[3] = k[1] * k[0] * v + k[2] * s, R[4] = c + k[1] * k[1] * v, R[5] = k[1] * k[2] * v - k[0] * s;
    R[6] = k[2] * k[0] * v - k[1] * s, R[7] = k[2] * k[1] * v + k[0] * s, R[8] = c + k[2] * k[2] * v;
}
static int tmv_bone(const MocapRigMotion* m, const char* name) {
    for (int b = 0; b < m->bones; b++)
        if (!strcmp(m->names[b], name)) return b;
    return -1;
}

// The pose of the actor at second t: each bone's rotation in its rest frame (R[bones][9]) and the root's axes and head
typedef struct TmvPose {
    float R[MOCAP_RIG_MAX_BONES][9];
    float A0[9], p0[3];
} TmvPose;

static void tmv_pose(const MocapRigMotion* sk, double t, TmvPose* p) {
    for (int b = 0; b < sk->bones; b++) {
        float I[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        memcpy(p->R[b], I, sizeof I);
    }
    struct {
        const char* bone;
        float axis[3], amp, freq, phase, bias;
    } k[] = { { "LeftArm", { 0, 0, 1 }, 35, 0.40f, 0.0f, -10 },  { "LeftArm", { 1, 0, 0 }, 25, 0.25f, 1.0f, 0 },
              { "LeftForeArm", { 0, 0, 1 }, 40, 0.55f, 0.5f, 30 }, { "RightArm", { 0, 0, 1 }, 30, 0.35f, 2.0f, 10 },
              { "RightArm", { 1, 0, 0 }, 25, 0.30f, 0.3f, 0 },   { "RightForeArm", { 0, 0, 1 }, 35, 0.50f, 1.5f, -30 },
              { "LeftUpLeg", { 1, 0, 0 }, 25, 0.45f, 0.0f, 0 },  { "LeftLeg", { 1, 0, 0 }, 25, 0.45f, 1.2f, 25 },
              { "RightUpLeg", { 1, 0, 0 }, 25, 0.45f, 3.14f, 0 }, { "RightLeg", { 1, 0, 0 }, 25, 0.45f, 4.3f, 25 },
              { "Spine1", { 1, 0, 0 }, 10, 0.20f, 0.0f, 5 },     { "Spine1", { 0, 1, 0 }, 15, 0.15f, 1.0f, 0 },
              { "Neck", { 0, 1, 0 }, 25, 0.30f, 0.7f, 0 },       { "Head", { 1, 0, 0 }, 15, 0.35f, 2.2f, 0 } };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        int b = tmv_bone(sk, k[i].bone);
        if (b < 0) continue;
        float R[9];
        tmv_rot(k[i].axis, k[i].bias + k[i].amp * sinf((float)(2 * 3.14159265 * k[i].freq * t) + k[i].phase), R);
        tmv_m3_mul(p->R[b], R, p->R[b]);
    }
    float up[3] = { 0, 1, 0 };
    tmv_rot(up, (float)(40.0 * sin(0.21 * t) + 15.0 * t), p->A0); // turning slowly, all the way round
    float A0[9];
    tmv_m3_mul(p->A0, sk->rest_frames[0], A0);
    memcpy(p->A0, A0, sizeof A0);
    p->p0[0] = (float)(0.6 * sin(0.3 * t)), p->p0[1] = sk->rest[0][1] + (float)(0.03 * sin(2.0 * t)), p->p0[2] = (float)(0.4 * cos(0.23 * t));
}

// FK as the result's files have it: axes A_b = A_par (rf_par^T rf_b) R_b, heads by the rest offsets; written into
// frame k of m (W = [A display^T | p])
static void tmv_write(MocapRigMotion* m, int k, const TmvPose* p, const float G[9], const float g[3]) {
    float A[MOCAP_RIG_MAX_BONES][9], P[MOCAP_RIG_MAX_BONES][3];
    tmv_m3_mul(G, p->A0, A[0]);
    tmv_m3_v(G, p->p0, P[0]);
    for (int c = 0; c < 3; c++) P[0][c] += g[c];
    for (int b = 1; b < m->bones; b++) {
        int par = m->parents[b];
        float Lr[9], T[9], d[3], o[3], w[3];
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++)
                Lr[r * 3 + c] = m->rest_frames[par][r] * m->rest_frames[b][c] + m->rest_frames[par][3 + r] * m->rest_frames[b][3 + c] +
                                m->rest_frames[par][6 + r] * m->rest_frames[b][6 + c];
        tmv_m3_mul(Lr, p->R[b], T);
        tmv_m3_mul(A[par], T, A[b]);
        for (int c = 0; c < 3; c++) d[c] = m->rest[b][c] - m->rest[par][c];
        for (int c = 0; c < 3; c++) o[c] = m->rest_frames[par][c] * d[0] + m->rest_frames[par][3 + c] * d[1] + m->rest_frames[par][6 + c] * d[2];
        tmv_m3_v(A[par], o, w);
        for (int c = 0; c < 3; c++) P[b][c] = P[par][c] + w[c];
    }
    for (int b = 0; b < m->bones; b++) {
        float* W = m->world + ((size_t)k * m->bones + b) * 16;
        const float* D = m->display[b];
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) W[r * 4 + c] = A[b][r * 3] * D[c * 3] + A[b][r * 3 + 1] * D[c * 3 + 1] + A[b][r * 3 + 2] * D[c * 3 + 2];
        W[3] = P[b][0], W[7] = P[b][1], W[11] = P[b][2];
        W[12] = W[13] = W[14] = 0, W[15] = 1;
    }
}

static void tmv_head(const MocapRigMotion* m, int k, int b, float out[3]) {
    const float* W = m->world + ((size_t)k * m->bones + b) * 16;
    out[0] = W[3], out[1] = W[7], out[2] = W[11];
}

typedef struct TmvCam {
    float f, cx, cy;
    int w, h;
    float R[9], t[3]; // world (Y up) -> OpenCV camera
} TmvCam;

static void tmv_look(TmvCam* c, const float eye[3], const float at[3]) {
    float z[3] = { at[0] - eye[0], at[1] - eye[1], at[2] - eye[2] }, l = sqrtf(z[0] * z[0] + z[1] * z[1] + z[2] * z[2]);
    for (int i = 0; i < 3; i++) z[i] /= l;
    float down[3] = { 0, -1, 0 };
    float x[3] = { down[1] * z[2] - down[2] * z[1], down[2] * z[0] - down[0] * z[2], down[0] * z[1] - down[1] * z[0] };
    l = sqrtf(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
    for (int i = 0; i < 3; i++) x[i] /= l;
    float y[3] = { z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0] };
    for (int i = 0; i < 3; i++) c->R[i] = x[i], c->R[3 + i] = y[i], c->R[6 + i] = z[i];
    for (int r = 0; r < 3; r++) c->t[r] = -(c->R[r * 3] * eye[0] + c->R[r * 3 + 1] * eye[1] + c->R[r * 3 + 2] * eye[2]);
}

static bool tmv_project(const TmvCam* c, const float X[3], float uv[2]) {
    float x[3];
    tmv_m3_v(c->R, X, x);
    for (int i = 0; i < 3; i++) x[i] += c->t[i];
    if (x[2] < 0.1f) return false;
    uv[0] = c->f * x[0] / x[2] + c->cx, uv[1] = c->f * x[1] / x[2] + c->cy;
    return uv[0] > 20 && uv[1] > 20 && uv[0] < c->w - 20 && uv[1] < c->h - 20;
}

static uint32_t tmv_seed = 12345;
static float tmv_gauss(void) {
    double u = 0;
    for (int i = 0; i < 12; i++) {
        tmv_seed = tmv_seed * 1664525u + 1013904223u;
        u += (tmv_seed >> 8) / 16777216.0;
    }
    return (float)(u - 6.0);
}

// The 2D a camera sees of the truth's frame (COCO 23: the fusion's points; eyes, ears and the small toes not drawn)
static void tmv_obs(const MocapRigMotion* truth, int k, const TmvCam* c, float* out, bool hide_left_arm, bool hide_right_leg) {
    memset(out, 0, sizeof(float) * MFU_KP * 3);
    // the face (nose, eyes, ears) from the head: up, the body's right-to-left and forward
    float head[3], ls[3], rs[3], up[3] = { 0, 1, 0 }, lr[3], fw[3];
    tmv_head(truth, k, tmv_bone(truth, "Head"), head);
    tmv_head(truth, k, tmv_bone(truth, "LeftArm"), ls);
    tmv_head(truth, k, tmv_bone(truth, "RightArm"), rs);
    for (int c = 0; c < 3; c++) lr[c] = ls[c] - rs[c];
    float l = sqrtf(lr[0] * lr[0] + lr[1] * lr[1] + lr[2] * lr[2]);
    for (int c = 0; c < 3; c++) lr[c] /= l;
    fw[0] = lr[1] * up[2] - lr[2] * up[1], fw[1] = lr[2] * up[0] - lr[0] * up[2], fw[2] = lr[0] * up[1] - lr[1] * up[0];
    static const float face[5][3] = { { 0.05f, 0.11f, 0 }, { 0.09f, 0.08f, 0.035f }, { 0.09f, 0.08f, -0.035f }, { 0.07f, 0, 0.075f }, { 0.07f, 0, -0.075f } };
    for (int p = 0; p < MFU_KP; p++) {
        int b = mfu_bone_of_coco(truth, p);
        if (p == 17) b = tmv_bone(truth, "LeftToeBase");
        if (p == 20) b = tmv_bone(truth, "RightToeBase");
        if (b < 0 && p > 4) continue;
        float X[3], uv[2];
        if (p <= 4)
            for (int c = 0; c < 3; c++) X[c] = head[c] + face[p][0] * up[c] + face[p][1] * fw[c] + face[p][2] * lr[c];
        else tmv_head(truth, k, b, X);
        if (!tmv_project(c, X, uv)) continue;
        float conf = 0.9f;
        if (hide_left_arm && (p == 7 || p == 9)) conf = 0.1f;
        if (hide_right_leg && (p == 14 || p == 16 || p == 20)) conf = 0.1f;
        out[p * 3] = uv[0] + 1.5f * tmv_gauss(), out[p * 3 + 1] = uv[1] + 1.5f * tmv_gauss(), out[p * 3 + 2] = conf;
    }
}

// The mean distance of the 13 body points of a against b after one similarity for the whole take (b's frames at a's
// times + offset); per part when part >= 0 (the left forearm's angle)
static double tmv_world_error(const MocapRigMotion* a, const MocapRigMotion* b, int frames) {
    static const char* const pts[] = { "LeftArm", "RightArm", "LeftForeArm", "RightForeArm", "LeftHand", "RightHand", "LeftUpLeg",
                                       "RightUpLeg", "LeftLeg", "RightLeg", "LeftFoot", "RightFoot", "Head" };
    int n = 0;
    float* A = malloc(sizeof(float) * 3 * (size_t)frames * 13);
    float* B = malloc(sizeof(float) * 3 * (size_t)frames * 13);
    for (int k = 0; k < frames; k++)
        for (int j = 0; j < 13; j++) {
            int ia = tmv_bone(a, pts[j]), ib = tmv_bone(b, pts[j]);
            tmv_head(a, k, ia, A + n * 3);
            tmv_head(b, k, ib, B + n * 3);
            n++;
        }
    float R[9], s, t[3];
    mb_procrustes(A, B, n, R, &s, t);
    double e = 0;
    for (int i = 0; i < n; i++) {
        float y[3];
        tmv_m3_v(R, A + i * 3, y);
        double d = 0;
        for (int c = 0; c < 3; c++) d += pow(s * y[c] + t[c] - B[i * 3 + c], 2);
        e += sqrt(d);
    }
    free(A), free(B);
    return n ? e / n * 1000.0 : 0;
}

// the angle of bone b's direction to its child between two motions at frame k (degrees)
static double tmv_bone_angle(const MocapRigMotion* a, const MocapRigMotion* b, int k, const char* bone, const char* child) {
    float a0[3], a1[3], b0[3], b1[3];
    tmv_head(a, k, tmv_bone(a, bone), a0), tmv_head(a, k, tmv_bone(a, child), a1);
    tmv_head(b, k, tmv_bone(b, bone), b0), tmv_head(b, k, tmv_bone(b, child), b1);
    float u[3], v[3];
    for (int c = 0; c < 3; c++) u[c] = a1[c] - a0[c], v[c] = b1[c] - b0[c];
    double cs = (u[0] * v[0] + u[1] * v[1] + u[2] * v[2]) / (sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]) * sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) + 1e-12);
    return acos(cs > 1 ? 1 : cs < -1 ? -1 : cs) * 57.29578;
}

static void test_mocap_fuse_synthetic(void) {
    char dir[1100], err[512];
    snprintf(dir, sizeof dir, "%s/tests/data/mocap_engine/rig", TLENDER_SOURCE_DIR);
    MocapRigMotion sk;
    bool ok = mocap_rig_motion_load(dir, "sample", &sk, err, sizeof err);
    CHECK(ok, "fusão sintética: o esqueleto da amostra abre (%s)", err);
    if (!ok) return;
    const int F = 600, FB = 540; // 20 s at 30 fps; the second angle starts 2 s later and ends 0 s earlier
    const double fps = 30.0, off_b = 2.0;
    MocapRigMotion truth = sk, va = sk, vb = sk;
    truth.frames = va.frames = F, vb.frames = FB;
    truth.fps = va.fps = vb.fps = (float)fps;
    truth.world = malloc(sizeof(float) * (size_t)F * sk.bones * 16);
    va.world = malloc(sizeof(float) * (size_t)F * sk.bones * 16);
    vb.world = malloc(sizeof(float) * (size_t)FB * sk.bones * 16);
    float* obs_a = calloc((size_t)F * MFU_KP * 3, sizeof(float));
    float* obs_b = calloc((size_t)FB * MFU_KP * 3, sizeof(float));
    TmvCam ca = { 1400, 960, 540, 1920, 1080, { 0 }, { 0 } }, cb = { 1800, 540, 960, 1080, 1920, { 0 }, { 0 } };
    float eye_a[3] = { 0.3f, 1.5f, 4.2f }, at[3] = { 0, 0.9f, 0 }, eye_b[3] = { 4.0f, 1.2f, 1.2f };
    tmv_look(&ca, eye_a, at);
    tmv_look(&cb, eye_b, at);
    float I[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }, zero[3] = { 0, 0, 0 }, up[3] = { 0, 1, 0 };
    int la = tmv_bone(&sk, "LeftArm"), lfa = tmv_bone(&sk, "LeftForeArm"), rul = tmv_bone(&sk, "RightUpLeg"), rl = tmv_bone(&sk, "RightLeg");
    for (int k = 0; k < F; k++) {
        double t = k / fps;
        TmvPose p;
        tmv_pose(&sk, t, &p);
        tmv_write(&truth, k, &p, I, zero);
        // angle A's model: its world turned 30 degrees and shifted, drifting in turn and depth; its left arm wrong in the
        // seconds 8..16 (the camera does not see it there)
        bool hide_la = t >= 8 && t < 16;
        TmvPose pa = p;
        if (hide_la) {
            float R[9], ax[3] = { 1, 0.3f, 0 };
            tmv_rot(ax, 35, R);
            tmv_m3_mul(pa.R[la], R, pa.R[la]);
            tmv_rot(ax, -30, R);
            tmv_m3_mul(pa.R[lfa], R, pa.R[lfa]);
        }
        float G[9], g[3] = { 0.5f, 0.1f, -2.0f + (float)(0.25 * sin(0.17 * t)) };
        tmv_rot(up, 30.0f + (float)(8.0 * sin(0.31 * t)), G);
        tmv_write(&va, k, &pa, G, g);
        tmv_obs(&truth, k, &ca, obs_a + (size_t)k * MFU_KP * 3, hide_la, false);
        // angle B: another world; its right leg wrong in the seconds 3..9
        double tb = t - off_b;
        if (tb < 0 || k - (int)(off_b * fps) >= FB) continue;
        int kb = k - (int)(off_b * fps);
        bool hide_rl = t >= 3 && t < 9;
        TmvPose pb = p;
        if (hide_rl) {
            float R[9], ax[3] = { 1, 0, 0.4f };
            tmv_rot(ax, 30, R);
            tmv_m3_mul(pb.R[rul], R, pb.R[rul]);
            tmv_rot(ax, 25, R);
            tmv_m3_mul(pb.R[rl], R, pb.R[rl]);
        }
        float GB[9], gb[3] = { -1.0f, -0.05f, 3.0f + (float)(0.3 * sin(0.13 * t + 1)) };
        tmv_rot(up, -95.0f + (float)(10.0 * sin(0.23 * t)), GB);
        tmv_write(&vb, kb, &pb, GB, gb);
        tmv_obs(&truth, k, &cb, obs_b + (size_t)kb * MFU_KP * 3, false, hide_rl);
    }
    // the sync by the 2D movement
    MfuSyncView sv[2] = { { obs_a, F, fps, NULL, 0, NULL }, { obs_b, FB, fps, NULL, 0, NULL } };
    double offs[2];
    float conf[2];
    int meth[2];
    char msg[256];
    double t0 = tl_time_seconds();
    bool synced = mfu_sync(sv, 2, offs, conf, meth, msg, sizeof msg);
    CHECK(synced && fabs(offs[1] - off_b) < 1.0 / fps, "fusão sintética: sincronia pelo movimento 2D (%.4f s, a verdade %.1f; %s, %.1f s)", offs[1], off_b,
          mocap_sync_method_id(meth[1]), tl_time_seconds() - t0);
    // the fusion
    MfuView views[2] = { { &va, obs_a, 1920, 1080, 0, 0 }, { &vb, obs_b, 1080, 1920, synced ? offs[1] : off_b, 0 } };
    MfuOptions o;
    mfu_default_options(&o);
    MocapRigMotion fused;
    MfuReport rep;
    MocapCamCalib cams[MFU_MAX_VIEWS];
    t0 = tl_time_seconds();
    ok = mfu_fuse(views, 2, &o, &fused, &rep, cams);
    CHECK(ok && fused.frames == F && fused.bones == sk.bones, "fusão sintética: %s (%.1f s)", rep.message, tl_time_seconds() - t0);
    if (ok) {
        printf("  fusão sintética: lentes %.0f / %.0f px (verdade 1400 / 1800), pesos %.2f / %.2f, escala %.3f / %.3f\n", rep.focal[0], rep.focal[1],
               rep.weight[0], rep.weight[1], rep.scale[0], rep.scale[1]);
        CHECK(fabs(rep.focal[0] - 1400) < 140 && fabs(rep.focal[1] - 1800) < 180, "fusão sintética: as lentes pelo ator (%.0f, %.0f px)", rep.focal[0],
              rep.focal[1]);
        double e_a = tmv_world_error(&va, &truth, F), e_f = tmv_world_error(&fused, &truth, F);
        printf("  fusão sintética: no mundo %.1f mm (o ângulo A sozinho %.1f mm)\n", e_f, e_a);
        CHECK(e_f < 30 && e_f < 0.5 * e_a, "fusão sintética: no mundo %.1f mm (o ângulo A sozinho %.1f mm)", e_f, e_a);
        // the left arm where A did not see it, the right leg where B did not
        double arm_a = 0, arm_f = 0, leg_f = 0;
        int na = 0, nl = 0;
        for (int k = 0; k < F; k++) {
            double t = k / fps;
            if (t >= 9 && t < 15) arm_a += tmv_bone_angle(&va, &truth, k, "LeftForeArm", "LeftHand"), arm_f += tmv_bone_angle(&fused, &truth, k, "LeftForeArm", "LeftHand"), na++;
            if (t >= 4 && t < 8) {
                leg_f += tmv_bone_angle(&fused, &truth, k, "RightUpLeg", "RightLeg"), nl++;
            }
        }
        arm_a /= na, arm_f /= na, leg_f /= nl;
        printf("  fusão sintética: antebraço que A não vê %.1f° (A sozinho %.1f°), coxa que B não vê %.1f°\n", arm_f, arm_a, leg_f);
        CHECK(arm_f < 8 && arm_a > 20, "fusão sintética: o braço que A não vê vem de B (antebraço %.1f°, A sozinho %.1f°)", arm_f, arm_a);
        CHECK(leg_f < 8, "fusão sintética: a perna que B não vê vem de A (coxa %.1f°)", leg_f);
        // the modes
        static const char* const names[] = { "visível x concorda", "só visível", "só concorda", "pose da referência", "média" };
        for (int mode = 1; mode <= MFU_POSE_MEAN; mode++) {
            MfuOptions om = o;
            om.pose = (MfuPoseMode)mode;
            MocapRigMotion fm;
            if (mfu_fuse(views, 2, &om, &fm, NULL, NULL)) {
                double af = 0;
                for (int k = 9 * 30; k < 15 * 30; k++) af += tmv_bone_angle(&fm, &truth, k, "LeftForeArm", "LeftHand");
                printf("  fusão sintética, modo %s: mundo %.1f mm, antebraço escondido %.1f°\n", names[mode], tmv_world_error(&fm, &truth, F), af / 180);
                mocap_rig_motion_free(&fm);
            }
        }
        // the same person across the angles: close; another motion: far
        float same = mfu_pose_distance(&va, &vb, off_b), other = mfu_pose_distance(&va, &vb, off_b + 1.3);
        CHECK(same < 8 && other > 2 * same, "pessoas entre ângulos: a mesma pessoa %.1f°, outra hora/pessoa %.1f°", same, other);
        mocap_rig_motion_free(&fused);
        for (int i = 0; i < 2; i++) mocap_cam_calib_free(&cams[i]);
    }
    free(obs_a), free(obs_b);
    free(truth.world), free(va.world), free(vb.world);
    mocap_rig_motion_free(&sk);
}

// --- The real take ------------------------------------------------------------------------------------------------------
// mocap-video's motion.csv (t, then the bench's 27 joints x y z conf, Tlender's axes) of a result
static void tmv_write_csv(const char* path, const MocapRigMotion* m, const MefFit* fit, double offset) {
    static const char* const map[27] = { "Hips", "Spine", "Spine1", "Spine2", "Neck", "Head", "Head!", "LeftShoulder", "LeftArm",
                                         "LeftForeArm", "LeftHand", "LeftHandMiddle1", "RightShoulder", "RightArm", "RightForeArm",
                                         "RightHand", "RightHandMiddle1", "LeftUpLeg", "LeftLeg", "LeftFoot", "LeftToeBase", "LeftToeBase!",
                                         "RightUpLeg", "RightLeg", "RightFoot", "RightToeBase", "RightToeBase!" };
    FILE* f = tl_fopen(path, "wb");
    if (!f) return;
    for (int k = 0; k < m->frames; k++) {
        fprintf(f, "%.5f", offset + k / (double)m->fps);
        for (int j = 0; j < 27; j++) {
            char name[48];
            snprintf(name, sizeof name, "%s", map[j]);
            char* bang = strchr(name, '!');
            if (bang) *bang = 0;
            int b = tmv_bone(m, name);
            float X[3] = { 0, 0, 0 }, Y[3];
            if (b >= 0) {
                const float* W = m->world + ((size_t)k * m->bones + b) * 16;
                X[0] = W[3], X[1] = W[7], X[2] = W[11];
                if (bang) {
                    float A[9];
                    for (int r = 0; r < 3; r++)
                        for (int c = 0; c < 3; c++)
                            A[r * 3 + c] = W[r * 4] * m->display[b][c] + W[r * 4 + 1] * m->display[b][3 + c] + W[r * 4 + 2] * m->display[b][6 + c];
                    for (int r = 0; r < 3; r++) X[r] += A[r * 3] * m->tip[b][0] + A[r * 3 + 1] * m->tip[b][1] + A[r * 3 + 2] * m->tip[b][2];
                }
            }
            if (fit) mef_move_point(fit, k, X, Y);
            else memcpy(Y, X, sizeof Y);
            fprintf(f, ",%.5f,%.5f,%.5f,%.3f", Y[0], -Y[2], Y[1], b >= 0 ? 1.0 : 0.0);
        }
        fputc('\n', f);
    }
    fclose(f);
}

static int tmv_split(const char* s, char out[][1100], int cap) {
    int n = 0;
    while (s && *s && n < cap) {
        const char* e = strchr(s, ';');
        size_t l = e ? (size_t)(e - s) : strlen(s);
        if (l >= 1100) l = 1099;
        memcpy(out[n], s, l), out[n][l] = 0;
        n++;
        s = e ? e + 1 : NULL;
    }
    return n;
}

static void tmv_write_cams(const char* path, const MocapCamCalib* cams, const MfuView* v, int n, const double* offsets) {
    FILE* f = tl_fopen(path, "wb");
    if (!f) return;
    fprintf(f, "{\"cameras\": [");
    for (int i = 0; i < n; i++) {
        const MocapCamCalib* c = &cams[i];
        fprintf(f, "%s{\"f\": %.4f, \"cx\": %.3f, \"cy\": %.3f, \"width\": %d, \"height\": %d, \"offset\": %.6f, \"fps\": %.4f, \"R\": [", i ? ", " : "", c->f,
                c->cx, c->cy, v[i].width, v[i].height, offsets[i], (double)v[i].m->fps);
        for (int k = 0; k < 9; k++) fprintf(f, "%s%.8f", k ? ", " : "", c->R[k]);
        fprintf(f, "], \"t\": [%.6f, %.6f, %.6f]}", c->t[0], c->t[1], c->t[2]);
    }
    fprintf(f, "]}\n");
    fclose(f);
}

static void test_mocap_fuse_real(void) {
    const char* list = getenv("TLENDER_MOCAP_VIDEOS_PROJECTS");
    if (!list || !list[0]) {
        printf("  (fusão real: sem TLENDER_MOCAP_VIDEOS_PROJECTS: a fusão do take de duas câmeras foi pulada)\n");
        return;
    }
    char proj[MFU_MAX_VIEWS][1100], audio[MFU_MAX_VIEWS][1100], starts[MFU_MAX_VIEWS][1100];
    int n = tmv_split(list, proj, MFU_MAX_VIEWS);
    int na = tmv_split(getenv("TLENDER_MOCAP_VIDEOS_AUDIO"), audio, MFU_MAX_VIEWS);
    int ns = tmv_split(getenv("TLENDER_MOCAP_VIDEOS_START"), starts, MFU_MAX_VIEWS);
    const char* kind = getenv("TLENDER_MOCAP_VIDEOS_KIND");
    if (!kind || !kind[0]) kind = "corrected_initial";
    const char* outdir = getenv("TLENDER_MOCAP_VIDEOS_OUT");
    MocapRigMotion m[MFU_MAX_VIEWS], mfit[MFU_MAX_VIEWS];
    bool has_fit[MFU_MAX_VIEWS] = { 0 };
    float* obs[MFU_MAX_VIEWS] = { 0 };
    MfuView v[MFU_MAX_VIEWS];
    MfuSyncView sv[MFU_MAX_VIEWS];
    memset(m, 0, sizeof m), memset(v, 0, sizeof v), memset(sv, 0, sizeof sv);
    bool ok = n >= 2;
    char err[512] = "";
    for (int i = 0; i < n && ok; i++) {
        ok = mocap_rig_motion_load(proj[i], kind, &m[i], err, sizeof err);
        CHECK(ok, "fusão real: o resultado %d abre (%s)", i + 1, err);
        if (!ok) break;
        const char* fitted = getenv("TLENDER_MOCAP_VIDEOS_FITTED"); // 0: the raw results (as RGB MoCap gives them)
        if (!fitted || atoi(fitted)) {
            MocapRigMotion copy;
            if (mfu_motion_copy(&copy, &m[i])) {
                if (mfu_apply_fit(proj[i], kind, &copy, 0, true, err, sizeof err)) {
                    mfit[i] = copy;
                    has_fit[i] = true;
                } else mocap_rig_motion_free(&copy);
            }
        }
        obs[i] = mfu_view_load_2d(proj[i], m[i].frames, &v[i].width, &v[i].height, err, sizeof err);
        ok = obs[i] != NULL;
        CHECK(ok, "fusão real: o 2D do ângulo %d (%s)", i + 1, err);
        v[i].m = has_fit[i] ? &mfit[i] : &m[i], v[i].obs = obs[i];
        sv[i].obs = obs[i], sv[i].frames = m[i].frames, sv[i].fps = m[i].fps;
        sv[i].audio_path = i < na ? audio[i] : NULL, sv[i].start = i < ns ? atof(starts[i]) : 0;
    }
    if (ok) {
        double offs[MFU_MAX_VIEWS] = { 0 };
        float conf[MFU_MAX_VIEWS];
        int meth[MFU_MAX_VIEWS];
        char msg[256];
        double t0 = tl_time_seconds();
        bool synced = mfu_sync(sv, n, offs, conf, meth, msg, sizeof msg);
        printf("  fusão real: sincronia %s em %.1f s: %s\n", synced ? "ok" : "falhou", tl_time_seconds() - t0, msg);
        for (int i = 1; i < n; i++) printf("    ângulo %d: atraso %+.4f s (%s, confiança %.2f)\n", i + 1, offs[i], mocap_sync_method_id(meth[i]), conf[i]);
        const char* fo = getenv("TLENDER_MOCAP_VIDEOS_OFFSET");
        if (fo && fo[0]) {
            char o[MFU_MAX_VIEWS][1100];
            int no = tmv_split(fo, o, MFU_MAX_VIEWS);
            for (int i = 1; i < n && i - 1 < no; i++) offs[i] = atof(o[i - 1]);
            printf("    atraso dado: %+.4f s\n", offs[1]);
        }
        for (int i = 0; i < n; i++) v[i].offset = offs[i];
        static const char* const modes[] = { "both", "vis", "agree", "ref", "mean" };
        MfuOptions o;
        mfu_default_options(&o);
        const char* mo = getenv("TLENDER_MOCAP_VIDEOS_MODES"); // "all" runs every mode (and the aimed limbs)
        bool all = mo && !strcmp(mo, "all");
        for (int pass = 0; pass < (all ? 7 : 1); pass++) {
            MfuOptions om = o;
            char label[64];
            if (pass < 5) om.pose = (MfuPoseMode)pass, snprintf(label, sizeof label, "%s", modes[pass]);
            else if (pass == 5) om.aim_limbs = true, snprintf(label, sizeof label, "both_aim");
            else om.move_smooth_s = 0.6f, snprintf(label, sizeof label, "both_s06");
            MocapRigMotion fused;
            MfuReport rep;
            MocapCamCalib cams[MFU_MAX_VIEWS];
            t0 = tl_time_seconds();
            bool fok = mfu_fuse(v, n, &om, &fused, &rep, cams);
            CHECK(fok, "fusão real (%s): %s", label, rep.message);
            if (!fok) continue;
            printf("  fusão real (%s): %s %.1f s; lentes", label, rep.message, tl_time_seconds() - t0);
            for (int i = 0; i < n; i++) printf(" %.0f", rep.focal[i]);
            printf(" px; pesos");
            for (int i = 0; i < n; i++) printf(" %.2f", rep.weight[i]);
            printf("\n");
            if (outdir && outdir[0]) {
                char p[1300];
                tl_make_dirs(outdir);
                snprintf(p, sizeof p, "%s/fused_%s.csv", outdir, label);
                tmv_write_csv(p, &fused, NULL, 0.0);
                if (pass == 0) {
                    snprintf(p, sizeof p, "%s/cams.json", outdir);
                    tmv_write_cams(p, cams, v, n, rep.offset);
                }
            }
            for (int i = 0; i < n; i++) mocap_cam_calib_free(&cams[i]);
            mocap_rig_motion_free(&fused);
        }
        // the leave-out: the second angle's 2D off in every other 4 s block
        if (all || (getenv("TLENDER_MOCAP_VIDEOS_LEAVEOUT") && outdir)) {
            unsigned char* drop = calloc((size_t)m[0].frames, 1);
            for (int k = 0; k < m[0].frames; k++) drop[k] = ((int)(k / m[0].fps / 4.0)) % 2 == 1;
            MfuOptions om = o;
            om.drop = drop;
            MocapRigMotion fused;
            MfuReport rep;
            if (mfu_fuse(v, n, &om, &fused, &rep, NULL)) {
                printf("  fusão real (deixando o ângulo 2 de fora a cada 4 s): %s\n", rep.message);
                if (outdir && outdir[0]) {
                    char p[1300];
                    snprintf(p, sizeof p, "%s/fused_leaveout.csv", outdir);
                    tmv_write_csv(p, &fused, NULL, 0.0);
                }
                mocap_rig_motion_free(&fused);
            }
            free(drop);
        }
        // each angle alone, raw and with the fit (on its own clock moved onto the reference's)
        for (int i = 0; outdir && outdir[0] && i < n; i++) {
            char p[1300];
            snprintf(p, sizeof p, "%s/view%d_raw.csv", outdir, i + 1);
            tmv_write_csv(p, &m[i], NULL, v[i].offset);
            if (has_fit[i]) {
                snprintf(p, sizeof p, "%s/view%d_fit.csv", outdir, i + 1);
                tmv_write_csv(p, &mfit[i], NULL, v[i].offset);
            }
        }
    }
    for (int i = 0; i < n; i++) {
        free(obs[i]), mocap_rig_motion_free(&m[i]);
        if (has_fit[i]) mocap_rig_motion_free(&mfit[i]);
    }
}

// --- The list ----------------------------------------------------------------------------------------------------------
static void test_mocap_videos_list(void) {
    MvList l;
    mv_init(&l);
    int a = mv_add(&l, "C:/v/webcam.mp4", 30, 15, 1920, 1080), b = mv_add(&l, "C:/v/celular.mp4", 34, 30, 2160, 3840),
        c = mv_add(&l, "C:/v/outra.mp4", 10, 30, 1280, 720), again = mv_add(&l, "c:\\V\\WEBCAM.mp4", 30, 15, 1920, 1080);
    CHECK(a == 0 && b == 1 && c == 2 && again == 0 && l.count == 3 && l.active == 0, "lista: três vídeos, o mesmo arquivo não entra duas vezes");
    CHECK(l.items[1].role == MV_ROLE_PERSON && l.items[1].trim1 == 34, "lista: um vídeo novo é \"Pessoa nova\" com o vídeo inteiro");
    CHECK(mv_set_role(&l, 1, MV_ROLE_ANGLE, 0) && mv_reference(&l, 1) == 0, "lista: o celular é outro ângulo da webcam");
    CHECK(!mv_set_role(&l, 0, MV_ROLE_ANGLE, 0) && !mv_set_role(&l, 0, MV_ROLE_ANGLE, 1), "lista: um vídeo não é ângulo dele mesmo (nem do próprio ângulo)");
    // an angle of an angle goes to the group's reference
    CHECK(mv_set_role(&l, 2, MV_ROLE_ANGLE, 1) && l.items[2].angle_of == l.items[0].id, "lista: ângulo de um ângulo vai para a referência do grupo");
    int refs[MV_MAX], mem[MV_MAX];
    int ng = mv_groups(&l, refs, MV_MAX), nm = mv_group(&l, 0, mem, MV_MAX);
    CHECK(ng == 1 && nm == 3 && mem[0] == 0, "lista: um grupo de três ângulos com a webcam de referência (%d grupos, %d membros)", ng, nm);
    char lab[300];
    mv_role_label(&l, 2, lab, sizeof lab);
    CHECK(strstr(lab, "webcam.mp4") != NULL, "lista: o seletor diz \"%s\"", lab);
    // the reference becomes a new person's angle: its angles go along; removed: the first angle takes its place
    l.items[1].offset = -2.27, l.items[1].synced = true, l.items[1].offset_manual = true;
    char path[1100], err[256];
    snprintf(path, sizeof path, "%s/tlender_mocap_videos.json", getenv("TEMP") ? getenv("TEMP") : ".");
    CHECK(mv_save(&l, path, err, sizeof err), "lista: gravada (%s)", err);
    MvList r;
    bool ok = mv_load(&r, path, err, sizeof err);
    CHECK(ok && r.count == 3 && r.items[1].role == MV_ROLE_ANGLE && r.items[1].angle_of == r.items[0].id && fabs(r.items[1].offset + 2.27) < 1e-6 &&
              r.items[1].offset_manual && !strcmp(r.items[2].path, "C:/v/outra.mp4"),
          "lista: lida de volta (papéis, atraso manual, caminhos)");
    mv_remove(&l, 0);
    CHECK(l.count == 2 && l.items[0].role == MV_ROLE_PERSON && l.items[1].role == MV_ROLE_ANGLE && l.items[1].angle_of == l.items[0].id &&
              !l.items[0].synced,
          "lista: tirar a referência deixa o 1º ângulo como referência dos outros");
    CHECK(mv_set_role(&l, 1, MV_ROLE_PERSON, -1) && mv_groups(&l, refs, MV_MAX) == 2, "lista: \"Pessoa nova\" separa o grupo (2 grupos)");
    mv_add(&l, "C:/v/d.mp4", 5, 30, 640, 480);
    mv_set_role(&l, 2, MV_ROLE_ANGLE, 1);
    mv_set_role(&l, 1, MV_ROLE_ANGLE, 0); // a reference with an angle becomes an angle: its angle goes along
    CHECK(mv_reference(&l, 2) == 0 && mv_groups(&l, refs, MV_MAX) == 1, "lista: a referência que vira ângulo leva os ângulos dela");
    tl_remove_file(path);
}

// What each video is for (21/11/2026): "Corpo e rosto", "Só corpo", "Só rosto"
static void test_mocap_videos_content(void) {
    static MvList l; // big (each video keeps its takes): not on the stack
    mv_init(&l);
    int body = mv_add(&l, "C:/v/corpo.mp4", 30, 30, 1920, 1080), face = mv_add(&l, "C:/v/rosto.mp4", 31, 30, 1080, 1920);
    CHECK(l.items[body].content == MV_CONTENT_BOTH && l.items[face].content == MV_CONTENT_BOTH, "conteúdo: um vídeo novo é \"Corpo e rosto\"");
    CHECK(mv_face_source(&l, body) == body && mv_face_source(&l, face) == face, "conteúdo: sem papéis, cada um dá o próprio rosto");
    // the face video alone becomes the face of the body's group
    CHECK(mv_set_content(&l, face, MV_CONTENT_FACE) && l.items[face].role == MV_ROLE_ANGLE && mv_reference(&l, face) == body,
          "conteúdo: \"Só rosto\" sozinho entra no grupo do vídeo com corpo");
    CHECK(!mv_has_body(&l, face) && mv_has_body(&l, body), "conteúdo: o vídeo do rosto não tem corpo");
    CHECK(mv_face_source(&l, body) == face && mv_face_source(&l, face) == face, "conteúdo: o grupo usa o rosto do vídeo \"Só rosto\"");
    mv_set_content(&l, body, MV_CONTENT_BODY);
    CHECK(mv_face_source(&l, body) == face, "conteúdo: \"Só corpo\" + \"Só rosto\": o rosto vem do vídeo do rosto");
    mv_set_content(&l, face, MV_CONTENT_BOTH);
    CHECK(mv_face_source(&l, body) == face, "conteúdo: sem \"Só rosto\", o primeiro \"Corpo e rosto\" do grupo");
    mv_set_content(&l, face, MV_CONTENT_BODY);
    CHECK(mv_face_source(&l, body) == -1, "conteúdo: todos \"Só corpo\": o grupo não tem rosto");
    // a face-only reference hands the group to its first angle with the body
    static MvList g;
    mv_init(&g);
    int r = mv_add(&g, "C:/v/a.mp4", 10, 30, 640, 480), x = mv_add(&g, "C:/v/b.mp4", 10, 30, 640, 480);
    mv_set_role(&g, x, MV_ROLE_ANGLE, r);
    CHECK(mv_set_content(&g, r, MV_CONTENT_FACE) && mv_reference(&g, r) == x && g.items[x].role == MV_ROLE_PERSON,
          "conteúdo: a referência que vira \"Só rosto\" passa o grupo para o ângulo com corpo");
    // saved and read back
    char path[1100], err[256];
    snprintf(path, sizeof path, "%s/tlender_mocap_videos_conteudo.json", getenv("TEMP") ? getenv("TEMP") : ".");
    mv_set_content(&l, face, MV_CONTENT_FACE);
    CHECK(mv_save(&l, path, err, sizeof err), "conteúdo: lista gravada (%s)", err);
    static MvList back;
    bool ok = mv_load(&back, path, err, sizeof err);
    CHECK(ok && back.items[body].content == MV_CONTENT_BODY && back.items[face].content == MV_CONTENT_FACE, "conteúdo: lido de volta");
    tl_remove_file(path);
    CHECK(!strcmp(mv_content_name(MV_CONTENT_FACE), "Só rosto") && !strcmp(mv_content_name(MV_CONTENT_BODY), "Só corpo") &&
              !strcmp(mv_content_name(MV_CONTENT_BOTH), "Corpo e rosto"),
          "conteúdo: os nomes");
}

static void test_mocap_videos(void) {
    test_mocap_videos_content();
    test_mocap_videos_list();
    test_mocap_fuse_synthetic();
    test_mocap_fuse_real();
}

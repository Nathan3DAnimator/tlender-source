// The face of the video mocap (MC7, src/mocap_face.h): the bench's realistic head in its four rigs (shapes, bones,
// mixed, faceboard), the tracker and the solver onto the character, measured against the truth.
//   tlender_tests mocap-face            A: the points as the network would give them (the head's own deformation
//                                       projected, with noise), always; B: the rendered head through the face
//                                       network (external/mocap; skipped without it): close camera and the face small
//                                       in a far camera. Prints the tables (shapes, bones, controls, eyes, ms).
//   tlender_tests mocap-face rapido     only A
//   tlender_tests mocap-face olhar      renders the four heads into mocap_bench/rosto (TLENDER_FACE_DOTS: the network's
//                                       points drawn)
// Knobs for looking closer (environment): TLENDER_FACE_RIG=n (A: one rig), TLENDER_FACE_B=n (only B's pass n),
// TLENDER_FACE_NOISE=px (A's noise), TLENDER_FACE_RAW (no filters), TLENDER_FACE_CPU (CPU path tracer),
// TLENDER_FACE_EYES / TLENDER_FACE_HEAD (per frame gaze / head error prints).
#include "mocap_face.h"
#include "mocap_sync.h"

static bool mf_gpu_ready(void) {
    static int state = 0; // 0 unknown, 1 yes, 2 no
    if (state == 0) {
        char e[256] = "";
        g_gpu_ok = test_gpu_device(e, sizeof e);
        state = g_gpu_ok ? 1 : 2;
    }
    return state == 1;
}

static MocapNn* mf_open_nn(void) {
    char root[1024];
    if (!mnn_root(root, sizeof root)) return NULL;
    char models[1100];
    snprintf(models, sizeof models, "%s/models", root);
    mnn_setenv("TLENDER_MOCAP_MODELS", models);
    char err[256] = "";
    MocapNn* nn = mocap_nn_open(MOCAP_SET_LIVE, MOCAP_NN_FACE, NN_DEVICE_AUTO, err, sizeof err);
    if (!nn) printf("  (rede do rosto não abriu: %s)\n", err);
    return nn;
}

static void mf_dot(uint8_t* px, int w, int h, float x, float y, uint8_t r, uint8_t g, uint8_t b) {
    int cx = (int)floorf(x), cy = (int)floorf(y);
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
            int u = cx + dx, v = cy + dy;
            if (u < 0 || v < 0 || u >= w || v >= h || (dx && dy)) continue;
            uint8_t* p = &px[((size_t)v * w + u) * 4];
            p[0] = r, p[1] = g, p[2] = b;
        }
}

// The face network on one frame: the face found (tracked from the last points, the detector, zoomed tiles).
static bool mf_nn_face(MocapNn* nn, const uint8_t* rgba, int w, int h, MocapFace2D* out, const MocapFace2D* prev, const char** how) {
    MocapImage im = { rgba, w, h, w * 4, 4 };
    MocapFaceRoi roi;
    char err[256] = "";
    if (!mf_find_face(nn, &im, prev, NULL, &roi, how, err, sizeof err)) return false;
    if (!mocap_nn_face(nn, &im, NULL, &roi, 1, out, err, sizeof err)) return false;
    if (out->presence <= 0.5f && prev) { // the tracked region lost it: look again
        if (!mf_find_face(nn, &im, NULL, NULL, &roi, how, err, sizeof err)) return false;
        if (!mocap_nn_face(nn, &im, NULL, &roi, 1, out, err, sizeof err)) return false;
    }
    return out->presence > 0.5f;
}

static bool mf_render(Scene* s, const RenderCamera* rc, uint8_t* px, char* err, size_t cap) {
    return mf_gpu_ready() && !getenv("TLENDER_FACE_CPU") ? mm_render_gpu(NULL, s, rc, px, err, cap) : mf_render_cpu(s, rc, px, err, cap);
}

// --- Projection and noise ----------------------------------------------------------------------------------------------
static bool mf_project(const float* cam, int w, int h, vec3 p, float* u, float* v, float* depth) {
    vec3 d = v3_sub(p, v3(cam[0], cam[1], cam[2]));
    float z = v3_dot(d, v3(cam[3], cam[4], cam[5]));
    if (z <= 1e-4f) return false;
    float sx = v3_dot(d, v3(cam[6], cam[7], cam[8])) / z / cam[12], sy = v3_dot(d, v3(cam[9], cam[10], cam[11])) / z / cam[13];
    *u = (sx + 1.0f) * 0.5f * w, *v = (1.0f - sy) * 0.5f * h, *depth = z;
    return true;
}
static void mf_cam_to_world(const float* cam, float* m) { // OpenCV axes (x right, y down, z forward) -> world
    memset(m, 0, 16 * sizeof(float));
    m[0] = cam[6], m[1] = cam[7], m[2] = cam[8];
    m[4] = -cam[9], m[5] = -cam[10], m[6] = -cam[11];
    m[8] = cam[3], m[9] = cam[4], m[10] = cam[5];
    m[12] = cam[0], m[13] = cam[1], m[14] = cam[2], m[15] = 1.0f;
}
static float mf_gauss(uint32_t a, uint32_t b) {
    uint32_t h1 = (a * 0x9E3779B9U) ^ (b * 0x85EBCA6BU), h2 = h1 * 0xC2B2AE35U + 0x27D4EB2FU;
    h1 ^= h1 >> 15, h1 *= 0x2C1B3C6DU, h1 ^= h1 >> 12;
    h2 ^= h2 >> 13, h2 *= 0x297A2D39U, h2 ^= h2 >> 16;
    float u1 = ((h1 >> 8) + 0.5f) / 16777216.0f, u2 = (h2 >> 8) / 16777216.0f;
    return sqrtf(-2.0f * logf(u1)) * cosf(6.2831853f * u2);
}

// --- A take of the head without rendering: its own deformation at the bound points, projected ---------------------------
typedef struct MfTake {
    MfTruth tr;
    MocapFace2D* fr; // per frame (presence 0 when none)
    double* t_take;
} MfTake;

static void mf_take_free(MfTake* k) {
    mf_truth_free(&k->tr);
    free(k->fr), free(k->t_take);
    memset(k, 0, sizeof *k);
}

static void mf_arkit_to_mp(const float* arkit, float* mp, uint32_t seed, int f, float noise) {
    for (int i = 0; i < MOCAP_FACE_SHAPES; i++) {
        int a = face_arkit_find(mocap_face_shape_name(i));
        float v = a >= 0 ? arkit[a] : 0.0f;
        mp[i] = fminf(1.0f, fmaxf(0.0f, v + noise * mf_gauss(seed + 7u, (uint32_t)(f * 64 + i))));
    }
}

// The truth's records at frame f (the head's scene posed) and the network-like points (noise_px on x/y, 3x on z).
static bool mf_ideal_take(MfHead* h, MfChar* c, const MfSynthSettings* o, float noise_px, MfTake* k, char* err, size_t cap) {
    memset(k, 0, sizeof *k);
    MfTruth* tr = &k->tr;
    int w = o->wide ? o->wide_w : o->size, hh = o->wide ? o->wide_h : o->size;
    double dur = mf_motion_duration(&o->motion);
    int n = (int)floor((dur - o->sync_offset) / o->sync_scale * o->fps + 1e-9) + 1;
    tr->rig = o->rig, tr->frames = n, tr->fps = o->fps, tr->sync_offset = o->sync_offset, tr->sync_scale = o->sync_scale;
    tr->width = w, tr->height = hh, tr->eye_span = h->eye_span;
    Scene* s = h->s;
    Armature* a = object_armature(s, &s->objects[h->arm]);
    for (int b = 0; b < MF_MAX_BONES && b < 20; b++)
        if (h->bone[b] >= 0) snprintf(tr->bone_name[tr->bone_count++], MB_NAME_LEN, "%s", mf_head_bone_name(b));
    tr->ctrl_count = h->ctrl_count;
    for (int i = 0; i < tr->ctrl_count; i++) {
        int b = h->ctrl_bone[i / 2];
        snprintf(tr->ctrl_name[i], MB_NAME_LEN, "%s.%c", b >= 0 && a ? a->bones[b].name : "?", i % 2 ? 'y' : 'x');
    }
    Mesh* hm = &s->meshes[s->objects[h->mesh[0]].mesh];
    tr->key_count = hm->sk ? hm->sk->count - 1 : 0;
    for (int q = 0; q < tr->key_count; q++) snprintf(tr->key_name[q], sizeof tr->key_name[q], "%s", hm->sk->keys[q + 1].name);
    tr->arkit = malloc((size_t)n * MF_ARKIT * sizeof(float));
    tr->extra = malloc((size_t)n * MF_EXTRA_KEYS * sizeof(float));
    tr->bones = malloc((size_t)n * (tr->bone_count ? tr->bone_count : 1) * MB_FBONE_FLOATS * sizeof(float));
    tr->ctrl = malloc((size_t)n * (tr->ctrl_count ? tr->ctrl_count : 1) * sizeof(float));
    tr->keys = malloc((size_t)n * (tr->key_count ? tr->key_count : 1) * sizeof(float));
    tr->cam = malloc((size_t)n * MB_CAM_FLOATS * sizeof(float));
    k->fr = calloc((size_t)n, sizeof(MocapFace2D));
    k->t_take = malloc((size_t)n * sizeof(double));
    if (!tr->arkit || !tr->extra || !tr->bones || !tr->ctrl || !tr->keys || !tr->cam || !k->fr || !k->t_take) {
        mf_take_free(k);
        return snprintf(err, cap, "sem memória"), false;
    }
    const int* st;
    int nst = mf_stable_points(&st);
    vec3 pts[MF_LM];
    for (int f = 0; f < n; f++) {
        double t = o->sync_offset + o->sync_scale * (f / o->fps);
        k->t_take[f] = t;
        float hr[3], hp[3];
        mf_motion_at(&o->motion, t, &tr->arkit[(size_t)f * MF_ARKIT], &tr->extra[(size_t)f * MF_EXTRA_KEYS], hr, hp);
        mf_head_pose(h, &o->motion, t, &tr->bones[(size_t)f * tr->bone_count * MB_FBONE_FLOATS],
                     tr->ctrl_count ? &tr->ctrl[(size_t)f * tr->ctrl_count] : NULL);
        for (int q = 0; q < tr->key_count; q++) tr->keys[(size_t)f * tr->key_count + q] = hm->sk->keys[q + 1].value;
        RenderCamera rc;
        mf_head_camera(h, t, o->wide, w, hh, &rc);
        float* cr = &tr->cam[(size_t)f * MB_CAM_FLOATS];
        cr[0] = rc.pos.x, cr[1] = rc.pos.y, cr[2] = rc.pos.z, cr[3] = rc.fwd.x, cr[4] = rc.fwd.y, cr[5] = rc.fwd.z;
        cr[6] = rc.right.x, cr[7] = rc.right.y, cr[8] = rc.right.z, cr[9] = rc.up.x, cr[10] = rc.up.y, cr[11] = rc.up.z;
        cr[12] = rc.half_w, cr[13] = rc.half_h;
        mf_char_scene_points(c, pts);
        MocapFace2D* F = &k->fr[f];
        float fpx = 0.5f * w / cr[12];
        double zref = 0.0;
        int zn = 0;
        for (int i = 0; i < nst; i++) {
            vec3 b;
            if (!mf_char_bound(c, st[i], &b)) continue;
            float u, v, z;
            if (mf_project(cr, w, hh, pts[st[i]], &u, &v, &z)) zref += z, zn++;
        }
        zref = zn ? zref / zn : 0.5;
        F->presence = 1.0f;
        for (int i = 0; i < MF_LM; i++) {
            vec3 b;
            float u = 0, v = 0, z = (float)zref;
            if (mf_char_bound(c, i, &b)) mf_project(cr, w, hh, pts[i], &u, &v, &z);
            F->lm[i][0] = u + noise_px * mf_gauss(11u, (uint32_t)(f * 1500 + i * 3));
            F->lm[i][1] = v + noise_px * mf_gauss(11u, (uint32_t)(f * 1500 + i * 3 + 1));
            F->lm[i][2] = (float)((z - zref) * fpx / zref) + 3.0f * noise_px * mf_gauss(11u, (uint32_t)(f * 1500 + i * 3 + 2));
        }
        mf_arkit_to_mp(&tr->arkit[(size_t)f * MF_ARKIT], F->shapes, 3u, f, 0.05f);
    }
    return true;
}

// The rendered take through the face network.
static bool mf_nn_take(MocapNn* nn, const MfSynthSettings* o, MfTake* k, double* ms_nn, int* found, char* err, size_t cap) {
    memset(k, 0, sizeof *k);
    if (!mf_synth_generate(o, &k->tr, NULL, NULL, NULL, err, cap)) return false;
    MfTruth* tr = &k->tr;
    k->fr = calloc((size_t)tr->frames, sizeof(MocapFace2D));
    k->t_take = malloc((size_t)tr->frames * sizeof(double));
    if (!k->fr || !k->t_take) return snprintf(err, cap, "sem memória"), false;
    double t0 = tl_time_seconds();
    *found = 0;
    for (int f = 0; f < tr->frames; f++) {
        k->t_take[f] = tr->sync_offset + tr->sync_scale * (f / tr->fps);
        const uint8_t* px = &tr->rgba[(size_t)f * tr->width * tr->height * 4];
        const char* how = "";
        bool ok = mf_nn_face(nn, px, tr->width, tr->height, &k->fr[f], f > 0 && k->fr[f - 1].presence > 0.5f ? &k->fr[f - 1] : NULL, &how);
        if (!ok) k->fr[f].presence = 0.0f;
        else (*found)++;
    }
    *ms_nn = 1000.0 * (tl_time_seconds() - t0) / (tr->frames ? tr->frames : 1);
    return true;
}

// --- The pipeline and its measures -----------------------------------------------------------------------------------
typedef struct MfScore {
    int frames, solved;
    double key_mae, key_max; int key_n;   // the character's keys against the truth's
    double own_mae; int own_n;            // keys that are not ARKit's
    double net_mae; int net_n;            // the tracker's calibrated 52 against the truth (the plain ARKit path)
    double ctrl_mae; int ctrl_n;
    bool has_bones;
    MbMetrics bones;
    double gaze_deg; int gaze_n;          // the tracked gaze against the truth (degrees)
    double gaze_fix_deg; int gaze_fix_n;  // the same while fixating
    double jitter_deg, jitter_truth_deg; int jitter_n; // frame to frame movement while the truth fixates
    double blink_mae; int blink_n;
    double ms_track, ms_solve, ms_nn;
    double rms_mm, fit_px;
    bool has_sm;                          // the whole take's shapes (tracked raw) smoothed by each mf_smooth_shapes mode
    double sm_mae[4], sm_trem[4], sm_trem_truth; // against the truth (0..1) and the tremor (mean |2nd difference|)
} MfScore;

// The truth's gaze of each eye (yaw + to the actor's left, up +) at frame f.
static void mf_truth_gaze(const MfTruth* tr, int f, float g[2][2], float blink[2]) {
    const float* v = &tr->arkit[(size_t)f * MF_ARKIT];
#define FV(n) v[face_arkit_find(n)]
    if (tr->ctrl_count) {
        const float* c = &tr->ctrl[(size_t)f * tr->ctrl_count];
        float cx = 0, cy = 0, lid[2] = { 0, 0 };
        for (int i = 0; i < tr->ctrl_count; i++) {
            if (strstr(tr->ctrl_name[i], "Olhos.x")) cx = c[i];
            if (strstr(tr->ctrl_name[i], "Olhos.y")) cy = c[i];
            if (strstr(tr->ctrl_name[i], "Palpebra.R.y")) lid[0] = c[i];
            if (strstr(tr->ctrl_name[i], "Palpebra.L.y")) lid[1] = c[i];
        }
        for (int e = 0; e < 2; e++) g[e][0] = 0.40f * cx, g[e][1] = 0.33f * cy, blink[e] = fmaxf(0.0f, -lid[e]);
    } else {
        g[1][0] = 0.40f * (FV("eyeLookOutLeft") - FV("eyeLookInLeft")), g[0][0] = -0.40f * (FV("eyeLookOutRight") - FV("eyeLookInRight"));
        g[1][1] = 0.30f * FV("eyeLookUpLeft") - 0.35f * FV("eyeLookDownLeft");
        g[0][1] = 0.30f * FV("eyeLookUpRight") - 0.35f * FV("eyeLookDownRight");
        blink[0] = FV("eyeBlinkRight"), blink[1] = FV("eyeBlinkLeft");
    }
#undef FV
}

static int mf_find_name(char (*names)[64], int n, const char* x) {
    for (int i = 0; i < n; i++)
        if (strcmp(names[i], x) == 0) return i;
    return -1;
}

// Calibration (neutral, ROM) and the performance solved onto the character. frames: how many were solved.
static void mf_evaluate(MfChar* c, const MfTake* k, const MfMotion* mo, const MfSolveOptions* so, bool smooth, MfScore* sc, MfFrame** tracked) {
    memset(sc, 0, sizeof *sc);
    const MfTruth* tr = &k->tr;
    int n = tr->frames;
    MfTrackOptions to;
    mf_track_defaults(&to);
    to.focal_px = 0.5f * tr->width / tr->cam[12];
    to.smooth = false;
    MfActor actor;
    mf_actor_init(&actor);
    // the actor's size: the outer eye corners of the head (the bench's actor is the character)
    vec3 e0, e1;
    if (mf_char_bound(c, MF_P_EYE_R_OUT, &e0) && mf_char_bound(c, MF_P_EYE_L_OUT, &e1)) actor.eye_span_m = v3_len(v3_sub(e1, e0));
    MocapFace2D* neutral = malloc((size_t)n * sizeof(MocapFace2D));
    int nn = 0;
    for (int f = 0; neutral && f < n; f++)
        if (mf_motion_segment(mo, k->t_take[f]) == 0 && k->fr[f].presence > 0.5f) neutral[nn++] = k->fr[f];
    char err[256] = "";
    bool ok = nn > 0 && mf_actor_neutral(&actor, neutral, nn, tr->width, tr->height, &to, err, sizeof err);
    free(neutral);
    if (!ok) {
        printf("  calibração neutra falhou: %s\n", err);
        return;
    }
    // the range of motion
    MfTracker* t = mf_tracker_new(&to, &actor);
    MfFrame* rom = malloc((size_t)n * sizeof(MfFrame));
    int nr = 0;
    for (int f = 0; t && rom && f < n; f++)
        if (mf_motion_segment(mo, k->t_take[f]) == 1 && k->fr[f].presence > 0.5f &&
            mf_track(t, &k->fr[f], tr->width, tr->height, f / tr->fps, &rom[nr]))
            nr++;
    mf_actor_rom(&actor, rom, nr);
    free(rom);
    mf_tracker_free(t);
    if (!mf_char_fit_actor(c, &actor)) {
        printf("  o ator não casou com o personagem\n");
        return;
    }
    // the performance
    to.smooth = smooth;
    t = mf_tracker_new(&to, &actor);
    MfPose pose;
    mf_pose_rest(c, &pose);
    int perf0 = 0;
    while (perf0 < n && mf_motion_segment(mo, k->t_take[perf0]) != 2) perf0++;
    int np = n - perf0;
    MbTake T, R;
    memset(&T, 0, sizeof T), memset(&R, 0, sizeof R);
    sc->has_bones = tr->bone_count > 0 && np > 0;
    if (sc->has_bones) {
        T.fbone_count = tr->bone_count;
        for (int b = 0; b < tr->bone_count; b++) snprintf(T.fbone_name[b], MB_NAME_LEN, "%s", tr->bone_name[b]);
        T.fbone_t = malloc((size_t)np * sizeof(double));
        T.fbone = malloc((size_t)np * tr->bone_count * MB_FBONE_FLOATS * sizeof(float));
        R.fbone_count = mf_char_bone_count(c) + 1;
        snprintf(R.fbone_name[0], MB_NAME_LEN, "%s", mf_char_head_name(c));
        for (int b = 0; b < mf_char_bone_count(c); b++) snprintf(R.fbone_name[b + 1], MB_NAME_LEN, "%s", mf_char_bone_name(c, b));
        R.fbone_t = malloc((size_t)np * sizeof(double));
        R.fbone = malloc((size_t)np * R.fbone_count * MB_FBONE_FLOATS * sizeof(float));
    }
    if (tracked) *tracked = calloc((size_t)n, sizeof(MfFrame));
    float prev_g[2][2] = { { 0 } }, prev_tg[2][2] = { { 0 } };
    bool have_prev = false;
    int still = 0; // frames the truth's gaze has not moved
    for (int f = perf0; t && f < n; f++) {
        sc->frames++;
        if (k->fr[f].presence <= 0.5f) {
            have_prev = false;
            continue;
        }
        MfFrame fr;
        double a0 = tl_time_seconds();
        bool got = mf_track(t, &k->fr[f], tr->width, tr->height, f / tr->fps, &fr);
        double a1 = tl_time_seconds();
        if (!got) {
            have_prev = false;
            continue;
        }
        if (tracked) (*tracked)[f] = fr;
        float cw[16];
        mf_cam_to_world(&tr->cam[(size_t)f * MB_CAM_FLOATS], cw);
        if (!mf_solve(c, &fr, cw, so, &pose)) continue;
        double a2 = tl_time_seconds();
        sc->ms_track += 1000.0 * (a1 - a0), sc->ms_solve += 1000.0 * (a2 - a1);
        sc->rms_mm += pose.rms_mm, sc->fit_px += fr.fit_px;
        int j = sc->solved++;
        // keys
        for (int q = 0; q < mf_char_key_count(c); q++) {
            int ti = mf_find_name((char (*)[64])tr->key_name, tr->key_count, mf_char_key_name(c, q));
            if (ti < 0) continue;
            float d = fabsf(pose.key[q] - tr->keys[(size_t)f * tr->key_count + ti]);
            sc->key_mae += d, sc->key_max = fmax(sc->key_max, d), sc->key_n++;
            if (face_arkit_find(mf_char_key_name(c, q)) < 0) sc->own_mae += d, sc->own_n++;
        }
        for (int i = 0; i < MF_ARKIT; i++) {
            if (strcmp(face_arkit_name(i), "tongueOut") == 0) continue;
            sc->net_mae += fabsf(fr.arkit[i] - tr->arkit[(size_t)f * MF_ARKIT + i]), sc->net_n++;
        }
        for (int i = 0; i < mf_char_ctrl_count(c); i++)
            for (int q = 0; q < tr->ctrl_count; q++)
                if (strcmp(tr->ctrl_name[q], mf_char_ctrl_name(c, i)) == 0)
                    sc->ctrl_mae += fabsf(pose.ctrl[i] - tr->ctrl[(size_t)f * tr->ctrl_count + q]), sc->ctrl_n++;
        // eyes
        float tg[2][2], tb[2];
        mf_truth_gaze(tr, f, tg, tb);
        if (getenv("TLENDER_FACE_EYES") && (f % 30) == 0) {
            vec3 ia = v3(0, 0, 0);
            for (int q = 0; q < 5; q++) ia = v3_add(ia, v3(fr.lm[473 + q][0], fr.lm[473 + q][1], fr.lm[473 + q][2]));
            ia = v3_scale(ia, 0.2f);
            vec3 o = v3(fr.lm[263][0], fr.lm[263][1], fr.lm[263][2]), in = v3(fr.lm[362][0], fr.lm[362][1], fr.lm[362][2]);
            vec3 mid = v3_scale(v3_add(o, in), 0.5f);
            printf("      cabeça: cantos %.4f m, íris E - meio (%.4f %.4f %.4f), íris 473 a 468 %.4f m\n",
                   v3_len(v3_sub(v3(fr.lm[33][0], fr.lm[33][1], fr.lm[33][2]), v3(fr.lm[263][0], fr.lm[263][1], fr.lm[263][2]))),
                   ia.x - mid.x, ia.y - mid.y, ia.z - mid.z,
                   v3_len(v3_sub(v3(fr.lm[473][0], fr.lm[473][1], fr.lm[473][2]), v3(fr.lm[468][0], fr.lm[468][1], fr.lm[468][2]))));
        }
        if (getenv("TLENDER_FACE_EYES") && (f % 6) == 0)
            printf("      olhos t %.2f: est D %+.3f %+.3f E %+.3f %+.3f | verdade D %+.3f %+.3f E %+.3f %+.3f\n", k->t_take[f], fr.gaze[0][0], fr.gaze[0][1],
                   fr.gaze[1][0], fr.gaze[1][1], tg[0][0], tg[0][1], tg[1][0], tg[1][1]);
        bool moved = !have_prev;
        for (int e = 0; e < 2; e++)
            for (int d = 0; d < 2; d++) moved |= fabsf(tg[e][d] - prev_tg[e][d]) >= 1e-4f;
        still = moved ? 0 : still + 1;
        bool fix = have_prev && still >= 4; // fixating: the truth still for 4 frames (the filter settled after the jump)
        for (int e = 0; e < 2; e++) {
            for (int d = 0; d < 2; d++) {
                float err_d = fabsf(fr.gaze[e][d] - tg[e][d]) * 57.29578f;
                sc->gaze_deg += err_d, sc->gaze_n++;
                if (fix) sc->gaze_fix_deg += err_d, sc->gaze_fix_n++;
            }
            sc->blink_mae += fabsf(fr.arkit[face_arkit_find(e ? "eyeBlinkLeft" : "eyeBlinkRight")] - tb[e]), sc->blink_n++;
        }
        if (fix)
            for (int e = 0; e < 2; e++)
                for (int d = 0; d < 2; d++) {
                    double dg = (fr.gaze[e][d] - prev_g[e][d]) * 57.29578;
                    sc->jitter_deg += dg * dg, sc->jitter_n++;
                }
        memcpy(prev_g, fr.gaze, sizeof prev_g), memcpy(prev_tg, tg, sizeof prev_tg);
        have_prev = true;
        if (getenv("TLENDER_FACE_HEAD") && (f % 10) == 0 && tr->bone_count) {
            float rec[(MF_MAX_BONES + 1) * MB_FBONE_FLOATS];
            mf_char_bone_records(c, &pose, rec);
            const float* q1 = &tr->bones[(size_t)f * tr->bone_count * MB_FBONE_FLOATS + 3];
            float d = fabsf(q1[0] * rec[3] + q1[1] * rec[4] + q1[2] * rec[5] + q1[3] * rec[6]);
            printf("      cabeça t %.2f: erro %.2f graus, posição %.1f %.1f %.1f mm\n", k->t_take[f], 2.0 * acos(fmin(1.0, d)) * 57.29578,
                   1000.0 * (rec[0] - q1[-3]), 1000.0 * (rec[1] - q1[-2]), 1000.0 * (rec[2] - q1[-1]));
        }
        if (sc->has_bones) {
            T.fbone_t[j] = R.fbone_t[j] = k->t_take[f];
            memcpy(&T.fbone[(size_t)j * T.fbone_count * MB_FBONE_FLOATS], &tr->bones[(size_t)f * tr->bone_count * MB_FBONE_FLOATS],
                   (size_t)T.fbone_count * MB_FBONE_FLOATS * sizeof(float));
            mf_char_bone_records(c, &pose, &R.fbone[(size_t)j * R.fbone_count * MB_FBONE_FLOATS]);
        }
    }
    mf_tracker_free(t);
    // the take's way (the wizard's): tracked raw, then the whole take smoothed afterwards by each mode
    to.smooth = false;
    t = mf_tracker_new(&to, &actor);
    float* raw = np > 0 ? malloc(sizeof(float) * (size_t)np * MF_ARKIT) : NULL;
    float* work = np > 0 ? malloc(sizeof(float) * (size_t)np * MF_ARKIT) : NULL;
    uint8_t* okr = np > 0 ? calloc((size_t)np, 1) : NULL;
    if (t && raw && work && okr) {
        for (int f = perf0; f < n; f++) {
            MfFrame fr;
            int i = f - perf0;
            okr[i] = k->fr[f].presence > 0.5f && mf_track(t, &k->fr[f], tr->width, tr->height, f / tr->fps, &fr);
            if (okr[i]) memcpy(&raw[(size_t)i * MF_ARKIT], fr.arkit, sizeof fr.arkit);
            else memset(&raw[(size_t)i * MF_ARKIT], 0, sizeof(float) * MF_ARKIT);
        }
        int tongue = face_arkit_find("tongueOut");
        for (int mode = 0; mode < 4; mode++) {
            memcpy(work, raw, sizeof(float) * (size_t)np * MF_ARKIT);
            mf_smooth_shapes(work, okr, np, (float)tr->fps, mode);
            double e = 0, d2 = 0, d2t = 0;
            long ne = 0, nd = 0;
            for (int i = 0; i < np; i++) {
                if (!okr[i]) continue;
                bool tri = i >= 2 && okr[i - 1] && okr[i - 2];
                for (int c = 0; c < MF_ARKIT; c++) {
                    if (c == tongue) continue;
                    const float* w = &work[(size_t)i * MF_ARKIT + c];
                    e += fabs(w[0] - tr->arkit[(size_t)(i + perf0) * MF_ARKIT + c]), ne++;
                    if (tri) {
                        d2 += fabs(w[0] - 2.0 * w[-MF_ARKIT] + w[-2 * MF_ARKIT]);
                        const float* q = &tr->arkit[(size_t)(i + perf0) * MF_ARKIT + c];
                        d2t += fabs(q[0] - 2.0 * q[-MF_ARKIT] + q[-2 * MF_ARKIT]);
                        nd++;
                    }
                }
            }
            sc->sm_mae[mode] = ne ? e / ne : 0, sc->sm_trem[mode] = nd ? d2 / nd : 0, sc->sm_trem_truth = nd ? d2t / nd : 0;
        }
        sc->has_sm = true;
    }
    free(raw), free(work), free(okr);
    if (t) mf_tracker_free(t);
    if (sc->solved) {
        sc->ms_track /= sc->solved, sc->ms_solve /= sc->solved, sc->rms_mm /= sc->solved, sc->fit_px /= sc->solved;
    }
    if (sc->key_n) sc->key_mae /= sc->key_n;
    if (sc->own_n) sc->own_mae /= sc->own_n;
    if (sc->net_n) sc->net_mae /= sc->net_n;
    if (sc->ctrl_n) sc->ctrl_mae /= sc->ctrl_n;
    if (sc->gaze_n) sc->gaze_deg /= sc->gaze_n;
    if (sc->gaze_fix_n) sc->gaze_fix_deg /= sc->gaze_fix_n;
    if (sc->blink_n) sc->blink_mae /= sc->blink_n;
    if (sc->jitter_n) sc->jitter_deg = sqrt(sc->jitter_deg / sc->jitter_n);
    if (sc->has_bones && sc->solved > 1) {
        T.fbone_frames = R.fbone_frames = sc->solved;
        mb_metrics_compute(&T, &R, &sc->bones);
    } else {
        sc->has_bones = false;
    }
    mb_take_free(&T), mb_take_free(&R);
}

static void mf_print_score(const char* title, int rig, const MfScore* s) {
    printf("  %s, rosto %s: %d quadros, %d resolvidos\n", title, mf_rig_name(rig), s->frames, s->solved);
    if (s->key_n) printf("    shape keys do personagem: erro médio %.4f, maior %.3f (0..1)%s\n", s->key_mae, s->key_max, s->own_n ? "" : "");
    if (s->own_n) printf("      as próprias (não ARKit): erro médio %.4f\n", s->own_mae);
    printf("    as 52 ARKit do rastreio (calibradas): erro médio %.4f\n", s->net_mae);
    if (s->ctrl_n) printf("    controles (faceboard, -1..1): erro médio %.4f\n", s->ctrl_mae);
    if (s->has_bones) {
        if (s->bones.fbones > 0)
            printf("    ossos do rosto: rotação %.2f graus (maior %.1f), posição %.2f mm (maior %.1f), %d ossos\n", s->bones.fbone_rot_deg,
                   s->bones.fbone_rot_max_deg, s->bones.fbone_pos_mm, s->bones.fbone_pos_max_mm, s->bones.fbones);
        printf("    cabeça no mundo: rotação %.2f graus, posição %.1f mm\n", s->bones.fhead_rot_deg, s->bones.fhead_pos_mm);
    }
    printf("    olhos: direção %.2f graus (fixando %.2f), tremor fixando %.3f graus/quadro, piscar %.3f\n", s->gaze_deg, s->gaze_fix_deg,
           s->jitter_deg, s->blink_mae);
    printf("    encaixe: pontos estáveis %.2f px, personagem %.2f mm; ms por quadro: rastreio %.2f + solver %.2f%s\n", s->fit_px, s->rms_mm,
           s->ms_track, s->ms_solve, s->ms_nn > 0.0 ? "" : "");
    if (s->ms_nn > 0.0) printf("    ms por quadro da rede (achar o rosto + 478 pontos + formas): %.2f\n", s->ms_nn);
    if (s->has_sm) {
        static const char* const names[4] = { "sem", "janela 50 ms", "One Euro por canal", "One Euro ida e volta" };
        printf("    as 52 do take inteiro suavizadas depois (verdade: tremor %.4f):", s->sm_trem_truth);
        for (int m = 0; m < 4; m++) printf(" %s erro %.4f tremor %.4f%s", names[m], s->sm_mae[m], s->sm_trem[m], m < 3 ? " |" : "\n");
    }
}

// The head's own deformation against the solver's model, at a few frames (keys, bones, the head; the controls' rig too).
static double mf_model_check(MfHead* h, MfChar* c, const MfMotion* mo) {
    double worst = 0.0;
    vec3 sp[MF_LM], mp[MF_LM];
    for (int i = 0; i < 6; i++) {
        double t = mf_motion_duration(mo) * (0.08 + 0.15 * i);
        mf_head_pose(h, mo, t, NULL, NULL);
        MfPose p;
        mf_char_pose_from_scene(c, &p);
        mf_char_scene_points(c, sp);
        mf_char_eval_points(c, &p, mp);
        if (getenv("TLENDER_FACE_EYES"))
            for (int b = 0; b < mf_char_bone_count(c); b++)
                if (strcmp(mf_char_bone_name(c, b), "Olho.L") == 0) {
                    float v[MF_ARKIT], ex[MF_EXTRA_KEYS], hr[3], hp[3];
                    mf_motion_at(mo, t, v, ex, hr, hp);
                    float yaw = 0.40f * (v[face_arkit_find("eyeLookOutLeft")] - v[face_arkit_find("eyeLookInLeft")]);
                    float pit = 0.30f * v[face_arkit_find("eyeLookUpLeft")] - 0.35f * v[face_arkit_find("eyeLookDownLeft")];
                    printf("      olho L na cena: rotação %.3f rad (%.3f %.3f %.3f); motion yaw %.3f up %.3f\n",
                           sqrtf(p.rot[b][0] * p.rot[b][0] + p.rot[b][1] * p.rot[b][1] + p.rot[b][2] * p.rot[b][2]), p.rot[b][0], p.rot[b][1],
                           p.rot[b][2], yaw, pit);
                }
        mat4 Hw;
        memcpy(Hw.m, p.head, sizeof Hw.m);
        Armature* a = object_armature(h->s, &h->s->objects[h->arm]);
        mat4 hri;
        if (!mat4_inverse(a->bones[h->bone[0]].rest, &hri)) hri = mat4_identity();
        mat4 G = mat4_mul(Hw, hri);
        for (int q = 0; q < MF_LM; q++) {
            vec3 b;
            if (!mf_char_bound(c, q, &b)) continue;
            worst = fmax(worst, v3_len(v3_sub(mat4_mul_point(G, mp[q]), sp[q])));
        }
    }
    return worst;
}

// The face's source and the body's put on the take's clock by MC2's sync (sound: claps heard by both), then the
// tracked jawOpen against the truth on the take's clock, with and without the sync.
static void mf_sync_check(const MfTake* k, const MfFrame* tracked, const MfMotion* mo) {
    const MfTruth* tr = &k->tr;
    double dur = mf_motion_duration(mo);
    const int rate = 16000;
    int64_t na = (int64_t)(dur * rate), nb = (int64_t)((dur - tr->sync_offset) / tr->sync_scale * rate);
    float* A = malloc((size_t)na * sizeof(float));
    float* B = malloc((size_t)nb * sizeof(float));
    if (!A || !B) {
        free(A), free(B);
        return;
    }
    // the world's sound: claps (bursts of noise) every 0.9 s from 0.7 s, quiet noise
    for (int pass = 0; pass < 2; pass++) {
        float* x = pass ? B : A;
        int64_t m = pass ? nb : na;
        for (int64_t i = 0; i < m; i++) {
            double ts = (double)i / rate, tt = pass ? tr->sync_offset + tr->sync_scale * ts : ts;
            // claps at irregular times (0.5 to 1.4 s apart: a regular beat would match at several offsets)
            double c = 0.7, ph = -1.0;
            for (int q = 0; q < 64 && c <= tt; q++) {
                if (tt - c < 0.025) ph = tt - c;
                c += 0.5 + 0.9 * (mf_gauss(77u, (uint32_t)q) * 0.25 + 0.5 > 1.0 ? 1.0 : fmax(0.0, mf_gauss(77u, (uint32_t)q) * 0.25 + 0.5));
            }
            float clap = ph >= 0.0 ? 0.8f * expf(-(float)ph * 120.0f) * mf_gauss(5u, (uint32_t)(tt * 48000.0)) : 0.0f;
            x[i] = clap + 0.01f * mf_gauss(pass ? 9u : 8u, (uint32_t)i);
        }
    }
    MocapSource sa, sb;
    mocap_source_init(&sa), mocap_source_init(&sb);
    sa.fps_nominal = 30.0, sa.frame_count = (int)(dur * 30.0);
    sb.fps_nominal = tr->fps, sb.frame_count = tr->frames;
    MocapSyncInput in[2];
    memset(in, 0, sizeof in);
    in[0].src = &sa, in[0].audio = A, in[0].audio_frames = na, in[0].audio_channels = 1, in[0].audio_rate = rate;
    in[1].src = &sb, in[1].audio = B, in[1].audio_frames = nb, in[1].audio_channels = 1, in[1].audio_rate = rate;
    MocapSyncOptions opt;
    mocap_sync_default_options(&opt);
    opt.reference = 0;
    MocapSyncResult* r = calloc(1, sizeof *r);
    bool ok = r && mocap_sync_run(in, 2, NULL, 0, &opt, r);
    double off = ok ? (r->offset[1] - r->offset[0]) / r->scale[0] : 0.0, scale = ok ? r->scale[1] / r->scale[0] : 1.0;
    CHECK(ok && fabs(off - tr->sync_offset) < 0.004 && fabs(scale - tr->sync_scale) < 2e-4,
          "rosto e corpo de fontes diferentes: sincronia do MC2 pelo som acha offset %.4f s (verdade %.4f) e escala %.6f (%.6f)", off,
          tr->sync_offset, scale, tr->sync_scale);
    // the tracked frames on the take's clock
    MfFrame* src = malloc((size_t)tr->frames * sizeof(MfFrame));
    MfFrame* out = malloc((size_t)(dur * 30.0 + 2) * sizeof(MfFrame));
    int ns = 0;
    for (int f = 0; src && f < tr->frames; f++)
        if (tracked[f].ok) src[ns] = tracked[f], src[ns].t = f / tr->fps, ns++;
    double err_sync = 0.0, err_none = 0.0;
    int cnt = 0;
    if (src && out && ns > 2) {
        int jo = face_arkit_find("jawOpen");
        int m = mf_frames_to_take(src, ns, off, scale, 30.0, dur, 0.2, out, (int)(dur * 30.0 + 2));
        MfFrame* raw = malloc((size_t)(dur * 30.0 + 2) * sizeof(MfFrame));
        int m2 = raw ? mf_frames_to_take(src, ns, 0.0, 1.0, 30.0, dur, 0.2, raw, (int)(dur * 30.0 + 2)) : 0;
        for (int i = 0; i < m && i < m2; i++) {
            if (!out[i].ok || !raw[i].ok || mf_motion_segment(mo, out[i].t) != 2) continue;
            float v[MF_ARKIT], e[MF_EXTRA_KEYS], hr[3], hp[3];
            mf_motion_at(mo, out[i].t, v, e, hr, hp);
            err_sync += fabsf(out[i].arkit[jo] - v[jo]), err_none += fabsf(raw[i].arkit[jo] - v[jo]), cnt++;
        }
        free(raw);
    }
    if (cnt) err_sync /= cnt, err_none /= cnt;
    printf("  rosto (fonte própria) e corpo juntos pela sincronia do MC2 (som): offset %.4f s (verdade %.4f), escala %.6f (%.6f);\n"
           "    jawOpen no relógio do take: erro %.4f com a sincronia, %.4f sem (%d quadros)\n",
           off, tr->sync_offset, scale, tr->sync_scale, err_sync, err_none, cnt);
    CHECK(cnt > 30 && err_sync < 0.6 * err_none, "rosto no relógio do take: jawOpen com sincronia %.4f, sem %.4f (%d quadros a 30 fps)", err_sync,
          err_none, cnt);
    free(src), free(out), free(r), free(A), free(B);
    mocap_source_free(&sa), mocap_source_free(&sb);
}

static void mfd_mat_check(void) {
    // the renderer: an object with a scene's second material renders its color (a regression of the main once made every
    // material but the first black)
    Scene* s = mf_scene_new();
    MfHead h;
    char err[256] = "";
    if (!mf_head_build(s, MF_RIG_SHAPES, &h, err, sizeof err)) {
        mf_scene_free(s);
        return;
    }
    s->render.samples = 4;
    mf_head_rest(&h);
    RenderCamera rc;
    mf_head_camera(&h, 0.0, false, 64, 64, &rc);
    uint8_t px[64 * 64 * 4];
    bool ok = mf_render_cpu(s, &rc, px, err, sizeof err);
    int bg = px[(2 * 64 + 2) * 4] + px[(2 * 64 + 2) * 4 + 1] + px[(2 * 64 + 2) * 4 + 2];
    CHECK(ok && bg > 60, "o fundo da cabeça (o 10º material da cena) renderiza com cor (soma RGB %d)", bg);
    mf_scene_free(s);
}

static void test_mocap_face_all(const char* what) {
    printf("\n== MC7: o rosto do mocap por vídeo ==\n");
    double t_all = tl_time_seconds();
    bool only_a = what && strcmp(what, "rapido") == 0;
    mfd_mat_check();
    // the actor's file round trip
    {
        MfActor a, b;
        mf_actor_init(&a);
        for (int i = 0; i < MF_LM; i++) a.neutral[i][0] = 0.001f * i, a.neutral[i][1] = -0.002f * i, a.neutral[i][2] = 0.5f;
        a.has_neutral = true, a.rom_max[3] = 0.7f, a.gaze_rom[1][2] = 0.31f;
        char err[256] = "";
        tl_make_dirs("mocap_bench/rosto");
        bool ok = mf_actor_save(&a, "mocap_bench/rosto/ator.txt", err, sizeof err) && mf_actor_load(&b, "mocap_bench/rosto/ator.txt", err, sizeof err);
        CHECK(ok && b.has_neutral && fabsf(b.neutral[477][1] - a.neutral[477][1]) < 1e-6f && fabsf(b.rom_max[3] - 0.7f) < 1e-6f &&
                  fabsf(b.gaze_rom[1][2] - 0.31f) < 1e-6f,
              "perfil do ator gravado e relido (%s)", ok ? "ok" : err);
    }
    MfSolveOptions so;
    mf_solve_defaults(&so);
    // --- A: the points as a network gives them -----------------------------------------------------------------------
    if (getenv("TLENDER_FACE_B")) goto part_b;
    printf("-- A: pontos ideais (a deformação da própria cabeça projetada, ruído 0,5 px; formas da rede = verdade ± 0,05)\n");
    MfFrame* tracked_shapes = NULL;
    MfTake keep;
    memset(&keep, 0, sizeof keep);
    int only = getenv("TLENDER_FACE_RIG") ? atoi(getenv("TLENDER_FACE_RIG")) : -1;
    for (int rig = 0; rig < MF_RIG_COUNT; rig++) {
        if (only >= 0 && rig != only) continue;
        Scene* s = mf_scene_new();
        MfHead h;
        char err[256] = "";
        if (!s || !mf_head_build(s, rig, &h, err, sizeof err)) {
            CHECK(false, "cabeça %s: %s", mf_rig_name(rig), err);
            mf_scene_free(s);
            continue;
        }
        MfChar* c = mf_char_new(s, h.arm, h.mesh, h.mesh_count, "Cabeca", rig == MF_RIG_CONTROLS, err, sizeof err);
        if (!c) {
            CHECK(false, "personagem %s: %s", mf_rig_name(rig), err);
            mf_scene_free(s);
            continue;
        }
        char sum[200];
        mf_char_summary(c, sum, sizeof sum);
        int kind = mf_char_kind(c);
        CHECK(rig == MF_RIG_SHAPES ? kind == MF_FACE_SHAPES : (rig == MF_RIG_BONES ? kind == MF_FACE_BONES : kind == MF_FACE_MIXED),
              "rosto %s detectado como %s (%s)", mf_rig_name(rig), kind == MF_FACE_SHAPES ? "morph targets" : kind == MF_FACE_BONES ? "ossos" : "misto", sum);
        mf_head_rest(&h);
        vec3 lm[MF_LM];
        bool use[MF_LM];
        mf_head_landmarks(&h, lm, use);
        int bound = mf_char_bind_points(c, lm, use);
        CHECK(bound >= 470, "%s: %d pontos presos à superfície", mf_rig_name(rig), bound);
        MfSynthSettings o;
        mf_synth_defaults(&o, rig, true);
        double worst = mf_model_check(&h, c, &o.motion);
        CHECK(worst < 1e-4, "%s: o modelo do solver deforma como a cena (maior diferença %.4f mm)", mf_rig_name(rig), worst * 1000.0);
        MfTake k;
        float noise = getenv("TLENDER_FACE_NOISE") ? (float)atof(getenv("TLENDER_FACE_NOISE")) : 0.5f;
        if (!mf_ideal_take(&h, c, &o, noise, &k, err, sizeof err)) {
            CHECK(false, "take %s: %s", mf_rig_name(rig), err);
        } else {
            MfScore sc;
            MfSolveOptions so2 = so;
            so2.controls = rig == MF_RIG_CONTROLS;
            mf_evaluate(c, &k, &o.motion, &so2, !getenv("TLENDER_FACE_RAW"), &sc, rig == MF_RIG_SHAPES ? &tracked_shapes : NULL);
            mf_print_score("A", rig, &sc);
            if (rig == MF_RIG_SHAPES) { // the same from the points only (no prior from the tracker's 52)
                MfScore sp;
                MfSolveOptions so3 = so2;
                so3.w_prior = 0.0f;
                mf_evaluate(c, &k, &o.motion, &so3, !getenv("TLENDER_FACE_RAW"), &sp, NULL);
                printf("    só pelos pontos (sem as 52 do rastreio como prior): shape keys %.4f, as próprias %.4f\n", sp.key_mae, sp.own_mae);
                CHECK(sc.solved > 100 && sc.key_mae < 0.05, "formas: as 54 shape keys (pontos + as 52 como prior), erro médio %.4f", sc.key_mae);
                CHECK(sc.own_n > 0 && sc.own_mae < 0.12, "formas: as 2 próprias do personagem (fora das 52, só pelos pontos), erro médio %.4f", sc.own_mae);
            }
            if (rig == MF_RIG_BONES || rig == MF_RIG_MIXED)
                CHECK(sc.has_bones && sc.bones.fbone_rot_deg < 1.5 && sc.bones.fbone_pos_mm < 1.5,
                      "%s: ossos do rosto %.2f graus, %.2f mm", mf_rig_name(rig), sc.bones.fbone_rot_deg, sc.bones.fbone_pos_mm);
            if (rig == MF_RIG_CONTROLS)
                CHECK(sc.ctrl_n > 0 && sc.ctrl_mae < 0.06, "controles: o faceboard pelos pontos, erro médio %.4f", sc.ctrl_mae);
            CHECK(sc.gaze_fix_deg < 1.5 && sc.jitter_deg < 1.0, "%s: olhos %.2f graus fixando, tremor %.3f graus/quadro", mf_rig_name(rig),
                  sc.gaze_fix_deg, sc.jitter_deg);
            if (rig == MF_RIG_SHAPES) keep = k;
            else mf_take_free(&k);
        }
        mf_char_free(c);
        mf_scene_free(s);
    }
    if (tracked_shapes && keep.tr.frames) {
        MfMotion mo;
        MfSynthSettings o;
        mf_synth_defaults(&o, 0, true);
        mo = o.motion;
        mf_sync_check(&keep, tracked_shapes, &mo);
    }
    free(tracked_shapes);
    mf_take_free(&keep);
    // --- B: the rendered head through the face network -----------------------------------------------------------------
part_b:;
    MocapNn* nn = only_a ? NULL : mf_open_nn();
    if (!nn) {
        printf("-- B: pulado (%s)\n", only_a ? "modo rápido" : "sem external/mocap");
    } else {
        printf("-- B: a cabeça renderizada (%s) pela rede do rosto (%s)\n", mf_gpu_ready() ? "path tracer da GPU" : "path tracer da CPU",
               mocap_nn_device(nn));
        int only_b = getenv("TLENDER_FACE_B") ? atoi(getenv("TLENDER_FACE_B")) : -1;
        for (int pass = 0; pass < MF_RIG_COUNT + 1; pass++) {
            if (only_b >= 0 && pass != only_b) continue;
            int rig = pass < MF_RIG_COUNT ? pass : MF_RIG_SHAPES;
            bool wide = pass == MF_RIG_COUNT;
            MfSynthSettings o;
            mf_synth_defaults(&o, rig, true);
            o.wide = wide;
            if (mf_gpu_ready() && !getenv("TLENDER_FACE_CPU")) o.render = mm_render_gpu;
            Scene* s = mf_scene_new();
            MfHead h;
            char err[256] = "";
            if (!s || !mf_head_build(s, rig, &h, err, sizeof err)) {
                mf_scene_free(s);
                continue;
            }
            s->render.samples = o.samples, s->render.max_bounces = o.bounces;
            MfChar* c = mf_char_new(s, h.arm, h.mesh, h.mesh_count, "Cabeca", rig == MF_RIG_CONTROLS, err, sizeof err);
            // binding: the network on a render of the character at rest, its points' rays onto the meshes
            mf_head_rest(&h);
            RenderCamera rc;
            mf_head_camera(&h, 0.0, false, o.size, o.size, &rc);
            uint8_t* px = malloc((size_t)o.size * o.size * 4);
            MocapFace2D rest;
            const char* how = "";
            bool ok = c && px && mf_render(s, &rc, px, err, sizeof err) && mf_nn_face(nn, px, o.size, o.size, &rest, NULL, &how);
            int bound = ok ? mf_char_bind_rays(c, &rc, (const float (*)[3])rest.lm, NULL) : 0;
            free(px);
            CHECK(bound > 400, "B %s%s: %d dos 478 pontos da rede presos ao personagem pelo render em repouso", mf_rig_name(rig), wide ? " (longe)" : "", bound);
            MfTake k;
            double ms_nn = 0.0, t0 = tl_time_seconds();
            int found = 0;
            if (bound > 400 && mf_nn_take(nn, &o, &k, &ms_nn, &found, err, sizeof err)) {
                printf("  B %s%s: %d quadros renderizados e rastreados em %.1f s (rosto achado em %d)\n", mf_rig_name(rig), wide ? " longe" : "",
                       k.tr.frames, tl_time_seconds() - t0, found);
                MfScore sc;
                MfSolveOptions so2 = so;
                so2.controls = rig == MF_RIG_CONTROLS;
                mf_evaluate(c, &k, &o.motion, &so2, true, &sc, NULL);
                sc.ms_nn = ms_nn;
                mf_print_score(wide ? "B (rosto pequeno, câmera longe: recorte ampliado)" : "B", rig, &sc);
                CHECK(found >= k.tr.frames * 9 / 10, "B %s%s: rosto achado em %d de %d quadros", mf_rig_name(rig), wide ? " longe" : "", found, k.tr.frames);
                if (rig == MF_RIG_BONES || rig == MF_RIG_MIXED || rig == MF_RIG_CONTROLS)
                    CHECK(sc.has_bones && sc.bones.fbone_rot_deg < 3.0 && sc.bones.fbone_pos_mm < 4.0, "B %s: ossos do rosto %.2f graus, %.2f mm",
                          mf_rig_name(rig), sc.bones.fbone_rot_deg, sc.bones.fbone_pos_mm);
                if (rig == MF_RIG_CONTROLS) CHECK(sc.ctrl_mae < 0.2, "B controles: erro médio %.4f", sc.ctrl_mae);
                if (rig == MF_RIG_SHAPES && !wide) CHECK(sc.key_mae < 0.25, "B formas: shape keys %.4f", sc.key_mae);
                CHECK(sc.gaze_fix_deg < (wide ? 8.0 : 6.0), "B %s%s: olhos %.2f graus fixando", mf_rig_name(rig), wide ? " longe" : "", sc.gaze_fix_deg);
                mf_take_free(&k);
            } else if (bound > 400) {
                CHECK(false, "B %s: %s", mf_rig_name(rig), err);
            }
            mf_char_free(c);
            mf_scene_free(s);
        }
        mocap_nn_close(nn);
    }
    printf("MC7: %.1f s\n", tl_time_seconds() - t_all);
}

// --- olhar: pictures of the four heads ---------------------------------------------------------------------------------
static int mocap_face_look(void) {
    tl_make_dirs("mocap_bench/rosto");
    MocapNn* nn = mf_open_nn();
    int only = getenv("TLENDER_FACE_RIG") ? atoi(getenv("TLENDER_FACE_RIG")) : -1;
    for (int rig = 0; rig < MF_RIG_COUNT; rig++) {
        if (only >= 0 && rig != only) continue;
        Scene* s = mf_scene_new();
        MfHead h;
        char err[256] = "";
        if (!s || !mf_head_build(s, rig, &h, err, sizeof err)) {
            printf("%s: %s\n", mf_rig_name(rig), err);
            mf_scene_free(s);
            continue;
        }
        s->render.samples = 16;
        s->render.max_bounces = 3;
        MfSynthSettings o;
        mf_synth_defaults(&o, rig, false);
        const MfMotion* mo = &o.motion;
        double r0 = mo->neutral_s, rs = mo->rom_s / 23.0, p0 = mo->neutral_s + mo->rom_s;
        double times[] = { 0.0, r0 + rs * 0.5, r0 + rs * 1.5, r0 + rs * 3.5, r0 + rs * 5.5, r0 + rs * 9.5, r0 + rs * 11.5,
                           p0 + 1.0, p0 + 2.6, p0 + 3.9, p0 + 5.5, -1.0 };
        for (int i = 0; times[i] >= 0.0; i++) {
            if (i == 0) mf_head_rest(&h);
            else mf_head_pose(&h, mo, times[i], NULL, NULL);
            for (int wide = 0; wide < (i == 0 ? 2 : 1); wide++) {
                int w = wide ? 640 : 320, hh = wide ? 360 : 320;
                RenderCamera rc;
                mf_head_camera(&h, times[i], wide != 0, w, hh, &rc);
                uint8_t* px = malloc((size_t)w * hh * 4);
                if (!px || !mf_render(s, &rc, px, err, sizeof err)) {
                    printf("render: %s\n", err);
                    free(px);
                    continue;
                }
                char path[256];
                snprintf(path, sizeof path, "mocap_bench/rosto/%s_%02d%s.png", mf_rig_name(rig), i, wide ? "_longe" : "");
                if (nn) {
                    MocapFace2D f;
                    const char* how = "";
                    bool found = mf_nn_face(nn, px, w, hh, &f, NULL, &how);
                    printf("%s quadro %d%s: rosto %s (%s), presença %.2f\n", mf_rig_name(rig), i, wide ? " longe" : "", found ? "achado" : "NÃO achado",
                           how, found ? f.presence : 0.0f);
                    if (found && getenv("TLENDER_FACE_DOTS"))
                        for (int p = 0; p < MF_LM; p++) mf_dot(px, w, hh, f.lm[p][0], f.lm[p][1], p >= 468 ? 0 : 40, 255, p >= 468 ? 255 : 40);
                }
                png_write_rgba(path, px, w, hh);
                free(px);
            }
        }
        mf_scene_free(s);
    }
    if (nn) mocap_nn_close(nn);
    printf("imagens em mocap_bench/rosto\n");
    return 0;
}

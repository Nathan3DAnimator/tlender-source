// MC6 (`tlender_tests mocap-mono`): the body from one camera (mocap_mono.h) measured on MC4's bench.
//   - the solver alone: each fixed camera's true 2D (the truth's joints projected) with 2 px of noise, no 3D guess;
//   - the high quality mode: each body camera's video through the networks (RTMW-x + BlazePose heavy), the drone's
//     camera path from the scene's camera tracking (track_auto + track_solve on the same video);
//   - the live mode: the light networks (RTMW-m + BlazePose full) frame by frame, causal, with the time per frame
//     (fps) and the motion's lag behind the truth.
// Each result is aligned to the truth's world by a turn about Z and a shift (the one camera knows neither where the
// world's origin is nor its heading; the floor, up and the scale are its own) and measured by mocap_metrics.c.
// The bench: mocap_bench/completo/estudio (made by `tlender_tests mocap-metrics completo mocap_bench/completo 0`,
// ~7 min on the GPU) or TLENDER_MOCAP_BENCH; the networks: external/mocap (tools/fetch_mocap_models.ps1).
//   tlender_tests mocap-mono               everything (~2 min on an RTX 3060)
//   tlender_tests mocap-mono solver        only the solver on the true 2D (seconds)
// To study the method (environment): TLENDER_MONO_OPTS="profile=0 limbs=0 contacts=0 smooth=2 prior=0.3 px=3 sweeps=8
// height=1.8", TLENDER_MONO_SRC="cam1,drone" (only those sources), TLENDER_MONO_LIVE=0 (not the live part),
// TLENDER_MONO_CACHE=1 (the networks' outputs kept in mocap_bench/mono_cache), TLENDER_MONO_MIX=2d|3d (the networks'
// 2D or 3D replaced by the truth's: which input limits), TLENDER_MONO_NOFLOOR=1 (the drone without the scene's floor).
// Included by test_core.c after test_mocap_metrics.c.
#include "mocap_mono.h"
#include "mocap_mono_run.h"
#include "mocap_pose3d.h"
#include "movieclip.h"
#include "track_scene.h"
#include "track_solve.h"
#include "tracking.h"
#include "video_in.h"

static float mmo_gauss(uint32_t a, uint32_t b) {
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u;
    h ^= h >> 15, h *= 0x2C1B3C6Du, h ^= h >> 12, h *= 0x297A2D39u, h ^= h >> 15;
    uint32_t h2 = h * 0x165667B1u + 0x27D4EB2Fu;
    h2 ^= h2 >> 13, h2 *= 0x85EBCA6Bu, h2 ^= h2 >> 16;
    double u1 = ((h & 0xFFFFFF) + 1.0) / 16777217.0, u2 = (h2 & 0xFFFFFF) / 16777216.0;
    return (float)(sqrt(-2.0 * log(u1)) * cos(6.283185307179586 * u2));
}

static int mmo_cmpf(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

static bool mmo_bench(char* dir, size_t cap) {
    const char* env = getenv("TLENDER_MOCAP_BENCH");
    snprintf(dir, cap, "%s", env && env[0] ? env : "mocap_bench/completo/estudio");
    char p[1100];
    snprintf(p, sizeof p, "%s/verdade.txt", dir);
    int64_t size = 0, mt = 0;
    return tl_file_info(p, &size, &mt);
}

// The lens of a bench source (its first frame's camera); net: the networks' pixel convention (centers at integers)
static void mmo_lens(const MbSource* s, MocapMonoLens* L, bool net) {
    const float* c = s->cam;
    L->width = s->width, L->height = s->height;
    L->fx = (float)s->width / (2.0f * c[12]), L->fy = (float)s->height / (2.0f * c[13]);
    L->cx = s->width * 0.5f - (net ? 0.5f : 0.0f), L->cy = s->height * 0.5f - (net ? 0.5f : 0.0f);
}

// A result as a bench take (to measure)
static bool mmo_take(const MocapMonoResult* r, MbTake* k) {
    memset(k, 0, sizeof *k);
    snprintf(k->scene, sizeof k->scene, "mono");
    k->joint_count = MBJ_COUNT;
    for (int j = 0; j < MBJ_COUNT; j++) k->joint_id[j] = j;
    k->frames = r->frames;
    k->t = malloc(sizeof(double) * (size_t)r->frames);
    k->joints = malloc(sizeof(float) * (size_t)r->frames * MBJ_COUNT * 3);
    if (!k->t || !k->joints) return false;
    memcpy(k->t, r->t, sizeof(double) * (size_t)r->frames);
    memcpy(k->joints, r->joints, sizeof(float) * (size_t)r->frames * MBJ_COUNT * 3);
    k->duration = r->t[r->frames - 1];
    return true;
}

// The best turn about Z and shift of the result onto the truth (all joints, all frames)
static void mmo_align(const MbTake* truth, MbTake* res, double* yaw_deg, double* shift_m) {
    double ca[3] = { 0 }, cb[3] = { 0 };
    int n = 0;
    float* tj = malloc(sizeof(float) * (size_t)res->frames * MBJ_COUNT * 3);
    if (!tj) return;
    for (int f = 0; f < res->frames; f++) {
        bool has[MBJ_COUNT];
        mb_take_joints_at(truth, res->t[f], tj + (size_t)f * MBJ_COUNT * 3, has);
        for (int j = 0; j < MBJ_COUNT; j++)
            for (int k = 0; k < 3; k++) ca[k] += res->joints[((size_t)f * MBJ_COUNT + j) * 3 + k], cb[k] += tj[((size_t)f * MBJ_COUNT + j) * 3 + k];
        n += MBJ_COUNT;
    }
    for (int k = 0; k < 3; k++) ca[k] /= n, cb[k] /= n;
    double sxx = 0, sxy = 0;
    for (size_t i = 0; i < (size_t)res->frames * MBJ_COUNT; i++) {
        double ax = res->joints[i * 3] - ca[0], ay = res->joints[i * 3 + 1] - ca[1];
        double bx = tj[i * 3] - cb[0], by = tj[i * 3 + 1] - cb[1];
        sxx += ax * bx + ay * by, sxy += ax * by - ay * bx;
    }
    double th = atan2(sxy, sxx), c = cos(th), s = sin(th);
    for (size_t i = 0; i < (size_t)res->frames * MBJ_COUNT; i++) {
        double ax = res->joints[i * 3] - ca[0], ay = res->joints[i * 3 + 1] - ca[1];
        res->joints[i * 3] = (float)(c * ax - s * ay + cb[0]);
        res->joints[i * 3 + 1] = (float)(s * ax + c * ay + cb[1]);
        res->joints[i * 3 + 2] = (float)(res->joints[i * 3 + 2] - ca[2] + cb[2]);
    }
    *yaw_deg = th * 180.0 / 3.141592653589793;
    *shift_m = sqrt((cb[0] - ca[0]) * (cb[0] - ca[0]) + (cb[1] - ca[1]) * (cb[1] - ca[1]));
    free(tj);
}

typedef struct MmoRow {
    char name[48];
    MbMetrics m;
    double cam_h_err, tilt_err, height_err_mm, contact_f1, seconds, ms_frame, lag_total_ms;
    int frames;
    bool ok;
} MmoRow;
static MmoRow g_mmo_rows[24];
static int g_mmo_nrows;

// Measures a result against the truth, prints its line, keeps the row
static MmoRow* mmo_measure(const char* name, const MbTake* truth, const MbSource* src, const MocapMonoResult* r) {
    MmoRow* row = g_mmo_nrows < 24 ? &g_mmo_rows[g_mmo_nrows++] : &g_mmo_rows[23];
    memset(row, 0, sizeof *row);
    snprintf(row->name, sizeof row->name, "%s", name);
    MbTake k;
    if (!mmo_take(r, &k)) return row;
    double yaw = 0, shift = 0;
    mmo_align(truth, &k, &yaw, &shift);
    mb_metrics_compute(truth, &k, &row->m);
    // the camera's height and the floor's tilt against the truth's camera (its first frame)
    const float* c = src->cam;
    double true_h = c[2] - truth->ground_z, true_tilt = asin(-c[5]) * 180.0 / 3.141592653589793;
    row->cam_h_err = r->cam_height - true_h;
    row->tilt_err = r->floor_tilt_deg - true_tilt;
    // the actor's height: head top over the floor (median) against the truth's
    double hs = 0, ht = 0;
    int nh = 0;
    for (int f = 0; f < r->frames; f += 4) {
        float tj[MBJ_COUNT * 3];
        bool has[MBJ_COUNT];
        mb_take_joints_at(truth, r->t[f], tj, has);
        hs += r->joints[((size_t)f * MBJ_COUNT + MBJ_HEAD_TOP) * 3 + 2] - fminf(r->joints[((size_t)f * MBJ_COUNT + MBJ_L_TOE_TIP) * 3 + 2], r->joints[((size_t)f * MBJ_COUNT + MBJ_R_TOE_TIP) * 3 + 2]);
        ht += tj[MBJ_HEAD_TOP * 3 + 2] - fminf(tj[MBJ_L_TOE_TIP * 3 + 2], tj[MBJ_R_TOE_TIP * 3 + 2]);
        nh++;
    }
    row->height_err_mm = nh ? (hs - ht) / nh * 1000.0 : 0;
    // the contacts against the truth's (F1 over the frames)
    int tp = 0, fp = 0, fn = 0;
    for (int f = 0; truth->contact && f < r->frames; f++) {
        int tf = 0;
        double best = 1e9;
        for (int i = 0; i < truth->frames; i++) // nearest truth frame (the grid is regular)
            if (fabs(truth->t[i] - r->t[f]) < best) best = fabs(truth->t[i] - r->t[f]), tf = i;
        for (int sd = 0; sd < 2; sd++) {
            bool a = r->contact[f * 2 + sd], b = truth->contact[tf * 2 + sd];
            tp += a && b, fp += a && !b, fn += !a && b;
        }
    }
    row->contact_f1 = tp ? 2.0 * tp / (2.0 * tp + fp + fn) : 0;
    row->seconds = r->seconds, row->frames = r->frames, row->ok = true;
    printf("    %-22s MPJPE mundo %6.1f  raiz %6.1f  PA %6.1f mm | jerk %7.1f (verdade %6.1f) | pé %5.2f cm | "
           "contatos F1 %.2f | atraso %5.1f ms | câmera %+5.2f m, %+5.1f° | altura %+4.0f mm | giro %+6.1f°\n",
           name, row->m.mpjpe_world_mm, row->m.mpjpe_mm, row->m.pa_mpjpe_mm, row->m.jerk_result, row->m.jerk_truth,
           row->m.foot_slide_cm, row->contact_f1, row->m.lag_ms, row->cam_h_err, row->tilt_err, row->height_err_mm, yaw);
    // the result's text (for a look: tlender_tests mocap-metrics medir <bench> <file>)
    tl_make_dirs("mocap_bench/mono_resultados");
    char file[96], err[256];
    snprintf(file, sizeof file, "%s.txt", name);
    for (char* p = file; *p; p++)
        if (*p == ' ' || *p == '/') *p = '_';
    k.contact = NULL;
    mb_take_write(&k, "mocap_bench/mono_resultados", file, err, sizeof err);
    mb_take_free(&k);
    return row;
}

// TLENDER_MONO_OPTS="limbs=0 contacts=0 smooth=0.5 prior=2 px=3 sweeps=8": the settings changed (to study them)
static float g_mmo_prof[MBJ_COUNT]; // the actor's profile: the truth's bone lengths (what MC5's calibration measures)
static int g_mmo_use_prof = 1;

static void mmo_settings(MocapMonoSettings* s) {
    mocap_mono_defaults(s);
    if (g_mmo_use_prof) memcpy(s->profile, g_mmo_prof, sizeof g_mmo_prof);
    const char* e = getenv("TLENDER_MONO_OPTS");
    if (!e) return;
    char buf[256];
    snprintf(buf, sizeof buf, "%s", e);
    for (char* tok = strtok(buf, " "); tok; tok = strtok(NULL, " ")) {
        char* eq = strchr(tok, '=');
        if (!eq) continue;
        *eq = 0;
        float v = (float)atof(eq + 1);
        if (!strcmp(tok, "limbs")) s->measure_limbs = v != 0;
        else if (!strcmp(tok, "contacts")) s->contacts = v != 0;
        else if (!strcmp(tok, "smooth")) s->smooth = v;
        else if (!strcmp(tok, "prior")) s->prior_weight = v;
        else if (!strcmp(tok, "px")) s->px_sigma = v;
        else if (!strcmp(tok, "sweeps")) s->sweeps = (int)v;
        else if (!strcmp(tok, "height")) s->height = v;
        else if (!strcmp(tok, "profile") && v == 0) memset(s->profile, 0, sizeof s->profile);
    }
}

// The source's take time of its frame k (the truth's timing: what MC2 finds)
static double mmo_take_time(const MbSource* s, int k) { return s->sync_offset + s->sync_scale * (double)k / s->fps_nominal; }

// 1. The solver alone on the true 2D: without a 3D guess (the geometry alone), and with the true 3D as the guess (the
// ceiling: what the solver and its provisional skeleton give when the depth is right)
static void test_mocap_mono_solver(const MbTake* truth) {
    for (int variant = 0; variant < 2; variant++) {
        printf(variant == 0 ? "  o solver com o 2D verdadeiro (+2 px de ruído), sem palpite 3D:\n"
                            : "  o solver com o 2D verdadeiro (+2 px) e o 3D verdadeiro como palpite (o teto):\n");
        for (int si = 0; si < truth->source_count; si++) {
            const MbSource* s = &truth->src[si];
            if (s->kind != MB_SRC_FIXED || !s->uv || !s->cam) continue;
            int F = s->frame_count;
            float* obs = calloc((size_t)F * MMP_COUNT * 3, sizeof(float));
            float* prior = variant ? calloc((size_t)F * MMP_COUNT * 4, sizeof(float)) : NULL;
            double* t = malloc(sizeof(double) * (size_t)F);
            if (!obs || !t || (variant && !prior)) {
                free(obs), free(t), free(prior);
                return;
            }
            for (int f = 0; f < F; f++) {
                t[f] = mmo_take_time(s, f);
                float tj[MBJ_COUNT * 3];
                bool has[MBJ_COUNT];
                mb_take_joints_at(truth, t[f], tj, has);
                const float* c = s->cam + (size_t)f * MB_CAM_FLOATS;
                for (int j = 0; j < MBJ_COUNT; j++) {
                    const float* uv = s->uv + ((size_t)f * MBJ_COUNT + j) * 2;
                    if (uv[0] < 0 || uv[0] >= s->width || uv[1] < 0 || uv[1] >= s->height) continue;
                    float* o = obs + ((size_t)f * MMP_COUNT + j) * 3;
                    o[0] = uv[0] + 2.0f * mmo_gauss((uint32_t)(f * 64 + j), 11u + si);
                    o[1] = uv[1] + 2.0f * mmo_gauss((uint32_t)(f * 64 + j), 977u + si);
                    o[2] = 1.0f;
                    if (!prior) continue;
                    // the camera's axes: x right, y down, z forward
                    float d[3] = { tj[j * 3] - c[0], tj[j * 3 + 1] - c[1], tj[j * 3 + 2] - c[2] };
                    float* q = prior + ((size_t)f * MMP_COUNT + j) * 4;
                    q[0] = d[0] * c[6] + d[1] * c[7] + d[2] * c[8];
                    q[1] = -(d[0] * c[9] + d[1] * c[10] + d[2] * c[11]);
                    q[2] = d[0] * c[3] + d[1] * c[4] + d[2] * c[5];
                    q[3] = 1.0f;
                }
            }
            MocapMonoInput in = { 0 };
            in.frames = F, in.t = t, in.obs = obs, in.prior = prior;
            mmo_lens(s, &in.lens, false);
            MocapMonoSettings set;
            mmo_settings(&set);
            MocapMonoResult r;
            char err[256] = "", name[48];
            bool ok = mocap_mono_solve(&in, &set, &r, err, sizeof err);
            CHECK(ok, "mocap-mono: %s: %s", s->name, err);
            snprintf(name, sizeof name, "%s 2D verdadeiro%s", s->name, variant ? " + 3D" : "");
            if (ok) {
                MmoRow* row = mmo_measure(name, truth, s, &r);
                row->ms_frame = r.seconds * 1000.0 / F;
                printf("      %d quadros em %.2f s (%.1f ms/quadro), erro 2D %.2f px, %d contatos\n", F, r.seconds,
                       row->ms_frame, r.reproj_px, r.contacts_found);
                mocap_mono_result_free(&r);
            }
            free(obs), free(t), free(prior);
        }
    }
}

// The drone's camera from the scene's camera tracking of its own video: frames * 12 (R camera -> track world, C)
static float* mmo_track_camera(const char* video, const MocapMonoLens* L, int F, double* sec, float* err_px, bool* floor) {
    Scene sc;
    scene_init_empty(&sc);
    char err[256] = "";
    int ci = clip_open(&sc, video, err, sizeof err);
    float* cam = NULL;
    if (ci < 0) {
        printf("      clipe: %s\n", err);
        scene_clear(&sc);
        return NULL;
    }
    MovieClip* c = &sc.tracking->clips[ci];
    double t0 = tl_time_seconds();
    AutoTrackSettings as;
    auto_track_defaults(&as);
    as.count = 200;
    TrackRunStats st;
    int made = track_auto(c, 0, 1, c->frames, &as, NULL, &st);
    clip_set_focal_px(c, L->fx);
    SolveSettings ss;
    solve_settings_default(&ss);
    ss.refine_focal = ss.refine_k1 = ss.refine_k2 = false;
    SolveReport rep;
    bool ok = track_solve(c, &ss, NULL, &rep);
    *sec = tl_time_seconds() - t0;
    *err_px = rep.error;
    printf("      camera tracking: %d trackers, %s (%.1f s)\n", made, rep.message, *sec);
    // the scene's floor among its points (z = 0, Z up; the scale stays the track's own: the body finds it)
    *floor = ok && track_orient_auto(c, 0.0f);
    printf("      chão da cena: %s\n", *floor ? "achado" : "não achado (o do corpo)");
    if (ok) {
        cam = calloc((size_t)F * 12, sizeof(float));
        for (int f = 0; cam && f < F; f++) {
            mat4 M;
            if (!track_camera_world(c, (float)(f + 1), &M)) continue;
            float* o = cam + (size_t)f * 12;
            // the camera's axes x right, y down, z forward = Tlender's x, -y, -z
            for (int i = 0; i < 3; i++) {
                o[i * 3 + 0] = M.m[0 + i];
                o[i * 3 + 1] = -M.m[4 + i];
                o[i * 3 + 2] = -M.m[8 + i];
            }
            o[9] = M.m[12], o[10] = M.m[13], o[11] = M.m[14];
        }
    }
    scene_clear(&sc);
    return cam;
}

// The networks' inputs against the truth: the 2D error of the points that are joints (pixels), and the 3D guess's bone
// directions against the true ones in the camera (degrees; also with its z and its x flipped, to check the axes)
static void mmo_inputs_check(const MbTake* truth, const MbSource* s, const double* t, const float* obs, const float* prior, int F) {
    static const int pairs[][2] = { { MBJ_L_UPPER_ARM, MBJ_L_LOWER_ARM }, { MBJ_L_LOWER_ARM, MBJ_L_HAND },
                                    { MBJ_R_UPPER_ARM, MBJ_R_LOWER_ARM }, { MBJ_R_LOWER_ARM, MBJ_R_HAND },
                                    { MBJ_L_UPPER_LEG, MBJ_L_LOWER_LEG }, { MBJ_L_LOWER_LEG, MBJ_L_FOOT },
                                    { MBJ_R_UPPER_LEG, MBJ_R_LOWER_LEG }, { MBJ_R_LOWER_LEG, MBJ_R_FOOT },
                                    { MBJ_R_UPPER_ARM, MBJ_L_UPPER_ARM }, { MBJ_R_UPPER_LEG, MBJ_L_UPPER_LEG } };
    double e2[MBJ_COUNT] = { 0 }, ang[3] = { 0 };
    int n2[MBJ_COUNT] = { 0 }, na = 0, sgn_n = 0, sgn_ok = 0, runs = 0;
    bool wrong_run[16] = { false };
    for (int f = 0; f < F && f < s->frame_count; f++) {
        float tj[MBJ_COUNT * 3], tc[MBJ_COUNT * 3];
        bool has[MBJ_COUNT];
        mb_take_joints_at(truth, t[f], tj, has);
        const float* c = s->cam + (size_t)f * MB_CAM_FLOATS;
        for (int j = 0; j < MBJ_COUNT; j++) {
            float d[3] = { tj[j * 3] - c[0], tj[j * 3 + 1] - c[1], tj[j * 3 + 2] - c[2] };
            tc[j * 3] = d[0] * c[6] + d[1] * c[7] + d[2] * c[8];
            tc[j * 3 + 1] = -(d[0] * c[9] + d[1] * c[10] + d[2] * c[11]);
            tc[j * 3 + 2] = d[0] * c[3] + d[1] * c[4] + d[2] * c[5];
            const float* o = obs + ((size_t)f * MMP_COUNT + j) * 3;
            const float* uv = s->uv + ((size_t)f * MBJ_COUNT + j) * 2;
            if (o[2] > 0.3f && uv[0] >= 0) {
                e2[j] += hypot(o[0] + 0.5 - uv[0], o[1] + 0.5 - uv[1]);
                n2[j]++;
            }
        }
        for (size_t i = 0; i < sizeof pairs / sizeof pairs[0]; i++) {
            const float* pa = prior + ((size_t)f * MMP_COUNT + pairs[i][0]) * 4;
            const float* pb = prior + ((size_t)f * MMP_COUNT + pairs[i][1]) * 4;
            if (pa[3] <= 0 || pb[3] <= 0) continue;
            float dp[3] = { pb[0] - pa[0], pb[1] - pa[1], pb[2] - pa[2] };
            float dt[3] = { tc[pairs[i][1] * 3] - tc[pairs[i][0] * 3], tc[pairs[i][1] * 3 + 1] - tc[pairs[i][0] * 3 + 1],
                            tc[pairs[i][1] * 3 + 2] - tc[pairs[i][0] * 3 + 2] };
            float lp = sqrtf(dp[0] * dp[0] + dp[1] * dp[1] + dp[2] * dp[2]), lt = sqrtf(dt[0] * dt[0] + dt[1] * dt[1] + dt[2] * dt[2]);
            if (lp < 1e-6f || lt < 1e-6f) continue;
            if (fabsf(dt[2]) > 0.25f * lt) { // the depth's sign of a bone clearly toward or away from the camera
                sgn_n++;
                bool good = (dp[2] > 0) == (dt[2] > 0);
                sgn_ok += good;
                if (!good && !wrong_run[i]) runs++;
                wrong_run[i] = !good;
            }
            for (int v = 0; v < 3; v++) {
                float q[3] = { dp[0] * (v == 2 ? -1 : 1), dp[1], dp[2] * (v == 1 ? -1 : 1) };
                float cs = (q[0] * dt[0] + q[1] * dt[1] + q[2] * dt[2]) / (lp * lt);
                ang[v] += acos(fmax(-1.0, fmin(1.0, cs))) * 180.0 / 3.141592653589793;
            }
            na++;
        }
    }
    // frames whose legs (arms) come with the sides swapped: the swapped labels nearer the truth's projection
    int swl = 0, swa = 0, nl = 0;
    for (int f = 0; f < F && f < s->frame_count; f++) {
        for (int part = 0; part < 2; part++) {
            int a0 = part == 0 ? MBJ_L_UPPER_LEG : MBJ_L_UPPER_ARM, b0 = part == 0 ? MBJ_R_UPPER_LEG : MBJ_R_UPPER_ARM;
            double same = 0, sw = 0;
            int n = 0;
            for (int k = 1; k < 3; k++) { // knee and ankle; elbow and wrist
                const float* oa = obs + ((size_t)f * MMP_COUNT + a0 + k) * 3;
                const float* ob = obs + ((size_t)f * MMP_COUNT + b0 + k) * 3;
                const float* ua = s->uv + ((size_t)f * MBJ_COUNT + a0 + k) * 2;
                const float* ub = s->uv + ((size_t)f * MBJ_COUNT + b0 + k) * 2;
                if (oa[2] <= 0 || ob[2] <= 0) continue;
                same += hypot(oa[0] + 0.5 - ua[0], oa[1] + 0.5 - ua[1]) + hypot(ob[0] + 0.5 - ub[0], ob[1] + 0.5 - ub[1]);
                sw += hypot(oa[0] + 0.5 - ub[0], oa[1] + 0.5 - ub[1]) + hypot(ob[0] + 0.5 - ua[0], ob[1] + 0.5 - ua[1]);
                n++;
            }
            if (n == 2 && sw + 10.0 < same) *(part == 0 ? &swl : &swa) += 1;
            if (part == 0 && n == 2) nl++;
        }
    }
    printf("      lados trocados no 2D: pernas %d, braços %d de %d quadros\n", swl, swa, nl);
    printf("      2D (px):");
    static const int show[] = { MBJ_L_UPPER_ARM, MBJ_L_LOWER_ARM, MBJ_L_HAND, MBJ_L_UPPER_LEG, MBJ_L_LOWER_LEG, MBJ_L_FOOT, MBJ_L_TOE_TIP };
    for (size_t i = 0; i < sizeof show / sizeof show[0]; i++)
        printf(" %s %.1f", mb_joint_name(show[i]), n2[show[i]] ? e2[show[i]] / n2[show[i]] : -1.0);
    if (na)
        printf("\n      palpite 3D: ângulo médio dos ossos %.1f° (z invertido %.1f°, x invertido %.1f°); sinal da profundidade certo "
               "em %.1f%% dos ossos inclinados (os erros em trechos de %.1f quadros em média)", ang[0] / na, ang[1] / na, ang[2] / na,
               sgn_n ? 100.0 * sgn_ok / sgn_n : -1.0, runs ? (double)(sgn_n - sgn_ok) / runs : 0.0);
    printf("\n");
}

// 2. A source's video through the networks: offline (the whole take) or live (frame by frame, causal)
static void test_mocap_mono_video(const MbTake* truth, const char* dir, const MbSource* s, int set, bool live) {
    char video[1200], err[512] = "";
    snprintf(video, sizeof video, "%s/%s", dir, s->video);
    const VideoInfo* vi = video_info(video, VIDEO_MOVIE);
    if (!vi || vi->kind == VIDEO_NONE) {
        CHECK(false, "mocap-mono: vídeo %s: %s", video, vi ? vi->error : "?");
        return;
    }
    int F = vi->frame_count < s->frame_count ? vi->frame_count : s->frame_count;
    MocapMonoTracker tr;
    if (!mocap_mono_tracker_open(&tr, set, NN_DEVICE_AUTO, true, err, sizeof err)) {
        CHECK(false, "mocap-mono: redes: %s", err);
        return;
    }
    tr.det_every = live ? 8 : 4;
    MocapMonoLens L;
    mmo_lens(s, &L, true);
    float* obs = calloc((size_t)F * MMP_COUNT * 3, sizeof(float));
    float* prior = calloc((size_t)F * MMP_COUNT * 4, sizeof(float));
    double* t = malloc(sizeof(double) * (size_t)F);
    MocapMonoResult r;
    memset(&r, 0, sizeof r);
    MocapMonoLive* lv = NULL;
    MocapMonoSettings set_m;
    mmo_settings(&set_m);
    mocap_mono_tracker_set_lens(&tr, &L, set_m.height); // the RTMW3D depths become points through this lens
    if (live) {
        lv = mocap_mono_live_new(&set_m, &L);
        r.frames = F;
        r.t = malloc(sizeof(double) * (size_t)F);
        r.joints = calloc((size_t)F * MBJ_COUNT * 3, sizeof(float));
        r.conf = calloc((size_t)F * MBJ_COUNT, sizeof(float));
        r.contact = calloc((size_t)F * 2, 1);
    }
    double sec_decode = 0, sec_frames = 0, worst = 0;
    int solved = 0;
    bool ok = obs && prior && t;
    // TLENDER_MONO_CACHE=1: the networks' outputs of the offline runs kept in mocap_bench/mono_cache (to study the solver)
    char cache[256];
    snprintf(cache, sizeof cache, "mocap_bench/mono_cache/%s_%d%s.bin", s->name, set, tr.body3d ? "_rtmw3d" : "");
    bool use_cache = !live && getenv("TLENDER_MONO_CACHE") && atoi(getenv("TLENDER_MONO_CACHE")) != 0, cached = false;
    if (use_cache && ok) {
        FILE* fc = tl_fopen(cache, "rb");
        int fF = 0;
        if (fc && fread(&fF, sizeof fF, 1, fc) == 1 && fF == F && fread(&sec_frames, sizeof sec_frames, 1, fc) == 1 &&
            fread(obs, sizeof(float), (size_t)F * MMP_COUNT * 3, fc) == (size_t)F * MMP_COUNT * 3 &&
            fread(prior, sizeof(float), (size_t)F * MMP_COUNT * 4, fc) == (size_t)F * MMP_COUNT * 4) {
            cached = true;
            for (int f = 0; f < F; f++) t[f] = mmo_take_time(s, f);
        }
        if (fc) fclose(fc);
    }
    for (int f = 0; ok && !cached && f < F; f++) {
        double t0 = tl_time_seconds();
        int w = 0, h = 0;
        uint8_t* px = video_in_read_rgba(video, VIDEO_MOVIE, f + 1, &w, &h);
        double t1 = tl_time_seconds();
        sec_decode += t1 - t0;
        t[f] = mmo_take_time(s, f);
        if (!px) continue;
        MocapImage img = { px, w, h, w * 4, 4 };
        ok = mocap_mono_tracker_frame(&tr, &img, obs + (size_t)f * MMP_COUNT * 3, prior + (size_t)f * MMP_COUNT * 4, err, sizeof err);
        free(px);
        if (ok && live) {
            float* J = r.joints + (size_t)f * MBJ_COUNT * 3;
            bool good = mocap_mono_live_push(lv, t[f], obs + (size_t)f * MMP_COUNT * 3, prior + (size_t)f * MMP_COUNT * 4, J,
                                             r.conf + (size_t)f * MBJ_COUNT, r.contact + f * 2);
            if (!good && f > 0) memcpy(J, J - MBJ_COUNT * 3, sizeof(float) * MBJ_COUNT * 3);
            solved += good;
        }
        double dt = tl_time_seconds() - t1; // the networks (and the live solve): the decoder is not the camera's
        sec_frames += dt;
        if (f >= 5 && dt > worst) worst = dt;
    }
    CHECK(ok, "mocap-mono: %s: %s", s->name, err);
    if (use_cache && ok && !cached) {
        tl_make_dirs("mocap_bench/mono_cache");
        FILE* fc = tl_fopen(cache, "wb");
        if (fc) {
            fwrite(&F, sizeof F, 1, fc), fwrite(&sec_frames, sizeof sec_frames, 1, fc);
            fwrite(obs, sizeof(float), (size_t)F * MMP_COUNT * 3, fc), fwrite(prior, sizeof(float), (size_t)F * MMP_COUNT * 4, fc);
            fclose(fc);
        }
    }
    char name[64];
    const char* mix_name = getenv("TLENDER_MONO_MIX");
    snprintf(name, sizeof name, "%s %s%s%s", s->name, live ? "ao vivo" : (set == MOCAP_SET_HIGH ? "redes alta" : "redes leves"),
             tr.body3d ? " RTMW3D" : "", !live && mix_name && strstr(mix_name, "model") ? " + modelo" : "");
    if (ok && !live) mmo_inputs_check(truth, s, t, obs, prior, F);
    // TLENDER_MONO_MIX=2d: the networks' 2D replaced by the truth's (the joints); =3d: the 3D guess by the truth's (to
    // see which input limits)
    const char* mix = getenv("TLENDER_MONO_MIX");
    for (int f = 0; ok && !live && mix && f < F && f < s->frame_count; f++) {
        float tj[MBJ_COUNT * 3];
        bool has[MBJ_COUNT];
        mb_take_joints_at(truth, t[f], tj, has);
        const float* c = s->cam + (size_t)f * MB_CAM_FLOATS;
        for (int j = 0; j < MBJ_COUNT; j++) {
            if (strstr(mix, "2d")) {
                const float* uv = s->uv + ((size_t)f * MBJ_COUNT + j) * 2;
                float* o = obs + ((size_t)f * MMP_COUNT + j) * 3;
                if (uv[0] >= 0) o[0] = uv[0] - 0.5f, o[1] = uv[1] - 0.5f, o[2] = 1.0f;
                else o[2] = 0;
            }
            if (strstr(mix, "3d")) {
                float d[3] = { tj[j * 3] - c[0], tj[j * 3 + 1] - c[1], tj[j * 3 + 2] - c[2] };
                float* q = prior + ((size_t)f * MMP_COUNT + j) * 4;
                q[0] = d[0] * c[6] + d[1] * c[7] + d[2] * c[8];
                q[1] = -(d[0] * c[9] + d[1] * c[10] + d[2] * c[11]);
                q[2] = d[0] * c[3] + d[1] * c[4] + d[2] * c[5];
                q[3] = 1.0f;
            }
        }
        if (strstr(mix, "2d"))
            for (int p = MBJ_COUNT; p < MMP_COUNT; p++) obs[((size_t)f * MMP_COUNT + p) * 3 + 2] = 0;
        if (strstr(mix, "3d"))
            for (int p = MBJ_COUNT; p < MMP_COUNT; p++) prior[((size_t)f * MMP_COUNT + p) * 4 + 3] = 0;
    }
    // TLENDER_MONO_MIX=model: the 3D guess from a temporal model's motion (mocap_mono_prior_from_motion), here the truth
    // put in a world of its own (turned 37 degrees, moved) with a smooth error per joint of TLENDER_MONO_MODEL_ERR cm
    // (3; a model is steady but off by centimeters that drift): the camera is found from the networks' 2D
    if (ok && !live && mix && strstr(mix, "model") && F > 2) {
        float err_cm = getenv("TLENDER_MONO_MODEL_ERR") ? (float)atof(getenv("TLENDER_MONO_MODEL_ERR")) : 3.0f;
        float* M = malloc(sizeof(float) * (size_t)F * MBJ_COUNT * 3);
        const double yaw = 37.0 * 3.14159265358979 / 180.0, cy = cos(yaw), sy = sin(yaw), off[3] = { 0.7, -1.3, 0.1 };
        for (int f = 0; M && f < F; f++) {
            float tj[MBJ_COUNT * 3];
            bool has[MBJ_COUNT];
            mb_take_joints_at(truth, t[f], tj, has);
            for (int j = 0; j < MBJ_COUNT; j++) {
                double x = tj[j * 3], y = tj[j * 3 + 1], z = tj[j * 3 + 2];
                float* m = M + ((size_t)f * MBJ_COUNT + j) * 3;
                for (int c = 0; c < 3; c++) { // the drift: two slow waves per axis, a phase per joint
                    double e = 0.01 * err_cm * (0.7 * sin(2.51 * t[f] + 1.7 * j + 2.1 * c) + 0.3 * sin(0.93 * t[f] + 0.6 * j + 1.3 * c));
                    if (c == 0) x += e;
                    else if (c == 1) y += e;
                    else z += e;
                }
                m[0] = (float)(cy * x - sy * y + off[0]), m[1] = (float)(sy * x + cy * y + off[1]), m[2] = (float)(z + off[2]);
            }
        }
        float camf[12], rp = -1;
        double rate = (F - 1) / (t[F - 1] - t[0] > 1e-6 ? t[F - 1] - t[0] : 1.0);
        bool got = M && mocap_mono_prior_from_motion(M, NULL, F, t[0], rate, t, obs, F, &L, prior, camf, &rp);
        CHECK(got, "mocap-mono: %s: a câmera do movimento do modelo não foi achada", s->name);
        if (got) { // the camera's forward found (model world) turned back to the truth's world, against the true one
            double fm[3] = { camf[6], camf[7], camf[8] };
            double ft[3] = { cy * fm[0] + sy * fm[1], -sy * fm[0] + cy * fm[1], fm[2] };
            const float* c0 = s->cam;
            double dot = ft[0] * c0[3] + ft[1] * c0[4] + ft[2] * c0[5];
            double ang = acos(dot > 1 ? 1 : (dot < -1 ? -1 : dot)) * 180.0 / 3.14159265358979;
            printf("      movimento de modelo (erro %.1f cm): câmera achada a %.1f° da verdadeira, 2D %.1f px\n", err_cm, ang, rp);
            CHECK(ang < 5.0, "mocap-mono: %s: câmera do modelo a %.1f° da verdadeira", s->name, ang);
            // the model's motion pinned to the picture (mocap_mono_fit_motion_2d), measured against the truth: the joints
            // (world and from the hips) before and after
            float* M2 = malloc(sizeof(float) * (size_t)F * MBJ_COUNT * 3);
            const char* fs = getenv("TLENDER_MONO_FIT"); // "sigma_px,sigma_cm,smooth_s"
            float spx = 3.0f, scm = 3.0f, ssm = 0.05f;
            if (fs) sscanf(fs, "%f,%f,%f", &spx, &scm, &ssm);
            for (int pass = 0; M2 && pass < 2; pass++) {
                memcpy(M2, M, sizeof(float) * (size_t)F * MBJ_COUNT * 3);
                float mv = pass ? mocap_mono_fit_motion_2d(M2, F, obs, &L, camf, spx, 0.01f * scm, ssm, rate) : 0.0f;
                double ew = 0, er = 0;
                int ne = 0;
                for (int f = 0; f < F; f++) {
                    float tj[MBJ_COUNT * 3];
                    bool has[MBJ_COUNT];
                    mb_take_joints_at(truth, t[f], tj, has);
                    double back[MBJ_COUNT][3];
                    for (int j = 0; j < MBJ_COUNT; j++) { // the model's world back to the truth's
                        const float* m = M2 + ((size_t)f * MBJ_COUNT + j) * 3;
                        double x = m[0] - off[0], y = m[1] - off[1];
                        back[j][0] = cy * x + sy * y, back[j][1] = -sy * x + cy * y, back[j][2] = m[2] - off[2];
                    }
                    for (int j = 0; j < MBJ_COUNT; j++) {
                        if (!has[j]) continue;
                        double d[3], dr[3];
                        for (int c = 0; c < 3; c++)
                            d[c] = back[j][c] - tj[j * 3 + c], dr[c] = d[c] - (back[MBJ_HIPS][c] - tj[MBJ_HIPS * 3 + c]);
                        ew += sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]), er += sqrt(dr[0] * dr[0] + dr[1] * dr[1] + dr[2] * dr[2]), ne++;
                    }
                }
                printf("      %s: MPJPE mundo %.1f mm, raiz %.1f mm%s", pass ? "modelo ajustado à imagem" : "modelo sozinho      ",
                       ne ? 1000 * ew / ne : 0, ne ? 1000 * er / ne : 0, pass ? "" : "\n");
                if (pass) printf(" (move médio %.1f mm; %.0f px, %.0f cm, %.2f s)\n", 1000 * mv, spx, scm, ssm);
            }
            free(M2);
        }
        free(M);
    }
    if (ok && !live) {
        MocapMonoInput in = { 0 };
        in.frames = F, in.t = t, in.obs = obs, in.prior = prior, in.lens = L;
        float* cam = NULL;
        if (s->kind == MB_SRC_DRONE) {
            double tsec = 0;
            float terr = 0;
            bool floor = false;
            cam = mmo_track_camera(video, &L, F, &tsec, &terr, &floor);
            in.track_floor = floor && !(getenv("TLENDER_MONO_NOFLOOR"));
            CHECK(cam != NULL, "mocap-mono: o camera tracking do drone falhou");
            in.cam_track = cam;
        }
        if (s->kind != MB_SRC_DRONE || cam) {
            ok = mocap_mono_solve(&in, &set_m, &r, err, sizeof err);
            CHECK(ok, "mocap-mono: %s: %s", name, err);
            if (ok) {
                MmoRow* row = mmo_measure(name, truth, s, &r);
                row->ms_frame = sec_frames * 1000.0 / F;
                printf("      %d quadros: redes %.1f ms/quadro (%s), solver %.2f s, erro 2D %.2f px, escala %.4g, %d contatos\n", F,
                       row->ms_frame, mocap_nn_device(tr.nn), r.seconds, r.reproj_px, r.scale, r.contacts_found);
            }
        }
        if (cam && ok) { // the tracking's true scale: the camera path's lengths in the truth over those in the track
            double lt = 0, lk = 0;
            for (int f = 1; f < F && f < s->frame_count; f++) {
                const float* a = s->cam + (size_t)f * MB_CAM_FLOATS;
                const float* k = cam + (size_t)f * 12;
                lt += sqrt((a[0] - s->cam[0]) * (a[0] - s->cam[0]) + (a[1] - s->cam[1]) * (a[1] - s->cam[1]) + (a[2] - s->cam[2]) * (a[2] - s->cam[2]));
                lk += sqrt((k[9] - cam[9]) * (k[9] - cam[9]) + (k[10] - cam[10]) * (k[10] - cam[10]) + (k[11] - cam[11]) * (k[11] - cam[11]));
            }
            if (lk > 0) printf("      escala do tracking: achada %.4f, verdadeira %.4f (%+.1f%%)\n", r.scale, lt / lk, (r.scale / (lt / lk) - 1.0) * 100.0);
        }
        free(cam);
    } else if (ok && live) {
        double solve_sec = 0;
        int nf = 0;
        mocap_mono_live_stats(lv, &solve_sec, &nf);
        memcpy(r.t, t, sizeof(double) * (size_t)F);
        float cam12[12];
        bool floor_ok = mocap_mono_live_camera(lv, cam12);
        r.cam_height = cam12[11];
        r.floor_tilt_deg = (float)(asin(fmaxf(-1.0f, fminf(1.0f, -cam12[8]))) * 180.0 / 3.141592653589793); // forward's z
        r.seconds = sec_frames;
        MmoRow* row = mmo_measure(name, truth, s, &r);
        row->ms_frame = sec_frames * 1000.0 / F;
        // the delay from the moment the frame exists to the pose: the processing of that frame + the filter's lag
        row->lag_total_ms = row->ms_frame + (row->m.lag_ms > 0 ? row->m.lag_ms : 0);
        printf("      %d quadros (%d resolvidos, chão %s): %.1f ms/quadro = %.0f fps (pior %.1f ms; detector %.1f, corpo %.1f, 3D "
               "%.1f, solver %.2f ms/quadro; %s); atraso total %.0f ms\n", F, solved, floor_ok ? "achado" : "provisório", row->ms_frame,
               1000.0 / row->ms_frame, worst * 1000.0, tr.sec_detect * 1000.0 / F, tr.sec_body * 1000.0 / F, tr.sec_3d * 1000.0 / F,
               solve_sec * 1000.0 / (nf ? nf : 1), mocap_nn_device(tr.nn), row->lag_total_ms);
    }
    printf("      (decodificar o vídeo: %.1f ms/quadro, fora da conta)\n", sec_decode * 1000.0 / F);
    mocap_mono_result_free(&r);
    mocap_mono_live_free(lv);
    free(obs), free(prior), free(t);
    mocap_mono_tracker_close(&tr);
}

static void test_mocap_mono_all(bool only_solver) {
    printf("MC6: o corpo com uma câmera (mocap-mono)\n");
    char dir[1024];
    if (!mmo_bench(dir, sizeof dir)) {
        printf("  sem o banco em %s (tlender_tests mocap-metrics completo mocap_bench/completo 0): pulado\n", dir);
        return;
    }
    MbTake truth;
    char err[512] = "";
    if (!mb_take_read(&truth, dir, "verdade.txt", true, err, sizeof err)) {
        CHECK(false, "mocap-mono: banco: %s", err);
        return;
    }
    printf("  banco %s: %.1f s, %d fontes\n", dir, truth.duration, truth.source_count);
    // the actor's profile: each bone's median length in the truth
    for (int j = 1; j < MBJ_COUNT; j++) {
        int pj = mb_joint_parent(j);
        float* v = malloc(sizeof(float) * (size_t)truth.frames);
        if (!v || pj < 0) {
            free(v);
            continue;
        }
        for (int f = 0; f < truth.frames; f++) {
            const float* a = truth.joints + ((size_t)f * truth.joint_count + j) * 3;
            const float* b = truth.joints + ((size_t)f * truth.joint_count + pj) * 3;
            v[f] = sqrtf((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
        }
        qsort(v, (size_t)truth.frames, sizeof(float), mmo_cmpf);
        g_mmo_prof[j] = v[truth.frames / 2];
        free(v);
    }
    g_mmo_nrows = 0;
    test_mocap_mono_solver(&truth);
    if (!only_solver) {
        char root[1024], models[1100], why[512];
        if (!mnn_root(root, sizeof root) || !nn_runtime_available(why, sizeof why)) {
            printf("  sem external/mocap ou o ONNX Runtime: as redes ficam de fora\n");
        } else {
            snprintf(models, sizeof models, "%s/models", root);
            mnn_setenv("TLENDER_MOCAP_MODELS", models);
            char dl[1100];
            snprintf(dl, sizeof dl, "%s/downloads", root);
            for (int i = 0; i < mocap_model_count(); i++) { // the 3D networks (converted from the official TFLite)
                const MocapModelInfo* m = mocap_model_at(i);
                if ((m->kind != MOCAP_MODEL_POSE3D && m->kind != MOCAP_MODEL_BODY3D) || mocap_model_installed(m)) continue;
                double t0 = tl_time_seconds();
                bool ok = mocap_model_install(m, dl, NULL, NULL, err, sizeof err);
                CHECK(ok, "mocap-mono: instalar %s: %s", m->id, err);
                printf("  instalado %s em %.1f s\n", m->id, tl_time_seconds() - t0);
            }
            // TLENDER_MONO_SRC="cam0,drone": only those sources; TLENDER_MONO_LIVE=0: not the live part
            const char* only = getenv("TLENDER_MONO_SRC");
            const char* lv = getenv("TLENDER_MONO_LIVE");
            printf("  alta qualidade (RTMW-x + BlazePose heavy; TLENDER_MONO_3D=rtmw3d troca pelo RTMW3D-L; o take inteiro):\n");
            for (int si = 0; si < truth.source_count; si++)
                if ((truth.src[si].kind == MB_SRC_FIXED || truth.src[si].kind == MB_SRC_DRONE) && (!only || strstr(only, truth.src[si].name)))
                    test_mocap_mono_video(&truth, dir, &truth.src[si], MOCAP_SET_HIGH, false);
            if (!lv || atoi(lv) != 0) {
                printf("  ao vivo (RTMW-m + BlazePose full, quadro a quadro):\n");
                for (int si = 0; si < truth.source_count; si++)
                    if (truth.src[si].kind == MB_SRC_FIXED && si < 2 && (!only || strstr(only, truth.src[si].name)))
                        test_mocap_mono_video(&truth, dir, &truth.src[si], MOCAP_SET_LIVE, true);
            }
        }
    }
    // the table
    printf("\n  | Fonte e modo | MPJPE mundo | MPJPE raiz | PA-MPJPE | jerk (verdade) | pé (cm) | contatos F1 | atraso | ms/quadro |\n");
    printf("  |---|---|---|---|---|---|---|---|---|\n");
    for (int i = 0; i < g_mmo_nrows; i++) {
        const MmoRow* r = &g_mmo_rows[i];
        if (!r->ok) continue;
        printf("  | %s | %.1f | %.1f | %.1f | %.0f (%.0f) | %.2f | %.2f | %.0f ms | %.1f |\n", r->name, r->m.mpjpe_world_mm,
               r->m.mpjpe_mm, r->m.pa_mpjpe_mm, r->m.jerk_result, r->m.jerk_truth, r->m.foot_slide_cm, r->contact_f1,
               r->m.lag_ms, r->ms_frame);
    }
    // the guards (the numbers of notas-dev/onda-mocap-2/mc6.md with a margin): the ceiling (the solver with the true
    // depth), the high quality mode where the networks see the actor well, the drone, the live mode
    for (int i = 0; i < g_mmo_nrows; i++) {
        const MmoRow* r = &g_mmo_rows[i];
        if (!r->ok) continue;
        if (strstr(r->name, "+ 3D")) {
            CHECK(r->m.pa_mpjpe_mm < 15.0 && r->m.mpjpe_world_mm < 40.0, "mocap-mono: %s: o teto (PA %.1f, mundo %.1f mm)", r->name,
                  r->m.pa_mpjpe_mm, r->m.mpjpe_world_mm);
            CHECK(r->contact_f1 > 0.7, "mocap-mono: %s: contatos F1 %.2f", r->name, r->contact_f1);
        }
        if (strstr(r->name, "cam1 redes") || strstr(r->name, "cam2 redes")) {
            CHECK(r->m.pa_mpjpe_mm < 90.0, "mocap-mono: %s: PA-MPJPE %.1f mm", r->name, r->m.pa_mpjpe_mm);
            CHECK(r->contact_f1 > 0.8 && r->m.foot_slide_cm < 25.0, "mocap-mono: %s: contatos F1 %.2f, pé %.1f cm", r->name,
                  r->contact_f1, r->m.foot_slide_cm);
        }
        if (strstr(r->name, "drone redes"))
            CHECK(r->m.mpjpe_world_mm < 500.0 && r->contact_f1 > 0.3, "mocap-mono: %s: mundo %.1f mm, contatos F1 %.2f", r->name,
                  r->m.mpjpe_world_mm, r->contact_f1);
        if (strstr(r->name, "cam1 ao vivo")) {
            CHECK(r->contact_f1 > 0.6, "mocap-mono: %s: contatos F1 %.2f", r->name, r->contact_f1);
            CHECK(r->ms_frame < 50.0, "mocap-mono: %s: %.1f ms por quadro", r->name, r->ms_frame);
        }
    }
    mb_take_free(&truth);
}

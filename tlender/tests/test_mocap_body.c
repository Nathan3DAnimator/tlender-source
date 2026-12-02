// MC5: the body in several cameras (tlender_tests mocap-body). Included by test_core.c after test_mocap_metrics.c and
// test_mocap_nn.c (it uses their GPU renderer and helpers).
//   mocap-body            the bench "corpo" (generated when missing: the human of mocap_synth.c, MB_CHAR_HUMAN, and the
//                         mannequin, 4 fixed cameras and the drone, 6 s, the GPU path tracer), MC3's 2D networks on every
//                         frame (kept next to the movies), then per set of cameras: the calibration by the actor, the
//                         triangulation, the skeleton solver; measured against the truth before (the true cameras, a plain
//                         triangulation, no skeleton) and after; the skeleton solver's own checks on the truth
//   mocap-body gerar      the bench again;   mocap-body olhar   a quick look (1 camera, 0.5 s)
#include "mocap_body.h"
#include "mocap_bench.h"
#include "mocap_skel.h"

#define MBODY_ROOT "mocap_bench/corpo"
static int cmp_double_asc(const void* a, const void* b);

static void mbody_settings(MbSynthSettings* o, int character) {
    mb_synth_defaults(o, 1, MB_LOOK_STUDIO);
    snprintf(o->scene, sizeof o->scene, "%s", character == MB_CHAR_HUMAN ? "humano" : "manequim");
    o->character = character;
    o->hair = true;
    o->duration = 6.0;
    o->width = 640, o->height = 360;
    o->face_cam = o->face_bones_cam = false;
    o->samples = 16, o->bounces = 2;
}

static bool mbody_generate(int character, bool quick) {
    char gerr[256] = "";
    if (!g_gpu_ok) g_gpu_ok = test_gpu_device(gerr, sizeof gerr);
    MbSynthSettings o;
    mbody_settings(&o, character);
    if (quick) {
        o.fixed_cameras = 1, o.drone = false, o.duration = 0.5;
        snprintf(o.scene, sizeof o.scene, "%s_olhar", character == MB_CHAR_HUMAN ? "humano" : "manequim");
    }
    if (g_gpu_ok) o.render = mm_render_gpu;
    MbSynthReport rep;
    char err[256] = "";
    printf("MC5: gerando o banco %s/%s (%s)\n", MBODY_ROOT, o.scene, g_gpu_ok ? g_gpu.name : "CPU");
    bool ok = mb_synth_generate(&o, MBODY_ROOT, NULL, &rep, mm_progress, NULL, err, sizeof err);
    printf("\n  %s: %d quadros, %.1f s (%.0f ms por quadro); pose x verdade %.3f mm; projeção %d/%d; personagem: %d papéis, %d de %d principais; corpo %d vértices, %d faces\n",
           ok ? "ok" : err, rep.frames_rendered, rep.seconds_total, 1000.0 * rep.seconds_render / (rep.frames_rendered ? rep.frames_rendered : 1),
           rep.pose_check_m * 1000.0f, rep.proj_hits, rep.proj_checks, rep.char_roles, rep.char_main, rep.char_main_total, rep.body_verts,
           rep.body_faces);
    CHECK(ok, "MC5: banco %s gerado (%s)", o.scene, ok ? "ok" : err);
    if (ok && character == MB_CHAR_HUMAN) {
        CHECK(rep.pose_check_m < 0.001f, "MC5: o humano pelo retarget fica nas juntas da verdade (maior distância %.3f mm)", rep.pose_check_m * 1000.0f);
        CHECK(rep.char_main == rep.char_main_total && rep.char_main_total > 0, "MC5: a definição de personagem do humano: %d de %d papéis principais",
              rep.char_main, rep.char_main_total);
        CHECK(rep.proj_hits == rep.proj_checks && rep.proj_checks > 0, "MC5: a camisa no peito projetado em todas as câmeras (%d/%d)", rep.proj_hits, rep.proj_checks);
    }
    return ok;
}

// --- The 2D points of every frame (MC3's high quality networks), kept in <source>_2d.bin ----------------------------
static float* mbody_2d(const char* dir, const MbSource* src, MocapNn** nn, double* seconds) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%s_2d.bin", dir, src->name);
    size_t want = (size_t)src->frame_count * MBD_POINTS * 3;
    float* kp = malloc(want * sizeof(float));
    if (!kp) return NULL;
    FILE* f = tl_fopen(path, "rb");
    if (f) {
        int hdr[2] = { 0, 0 };
        bool ok = fread(hdr, sizeof hdr, 1, f) == 1 && hdr[0] == src->frame_count && hdr[1] == MBD_POINTS && fread(kp, sizeof(float), want, f) == want;
        fclose(f);
        if (ok) return kp;
    }
    char err[512] = "";
    if (!*nn) {
        *nn = mocap_nn_open(MOCAP_SET_HIGH, MOCAP_NN_BODY, NN_DEVICE_AUTO, err, sizeof err);
        if (!*nn) {
            printf("  redes 2D: %s\n", err);
            free(kp);
            return NULL;
        }
    }
    char video[1200];
    snprintf(video, sizeof video, "%s/%s", dir, src->video);
    double t0 = tl_time_seconds();
    MocapBody2D body;
    MocapBox box;
    bool have = false;
    for (int k = 0; k < src->frame_count; k++) {
        float* o = &kp[(size_t)k * MBD_POINTS * 3];
        memset(o, 0, sizeof(float) * MBD_POINTS * 3);
        int w = 0, h = 0;
        uint8_t* px = video_in_read_rgba(video, VIDEO_MOVIE, k + 1, &w, &h);
        if (!px) continue;
        MocapImage im = { px, w, h, w * 4, 4 };
        if (!have || k % 8 == 0) { // the detector every 8 frames, else the box follows the points
            MocapBox det[8];
            int nd = mocap_nn_detect(*nn, &im, det, 8, err, sizeof err);
            if (nd > 0) {
                int best = 0;
                if (have) { // the one nearest the person followed
                    double bd = 1e30;
                    for (int q = 0; q < nd; q++) {
                        double dx = 0.5 * (det[q].x0 + det[q].x1 - box.x0 - box.x1), dy = 0.5 * (det[q].y0 + det[q].y1 - box.y0 - box.y1);
                        if (dx * dx + dy * dy < bd) bd = dx * dx + dy * dy, best = q;
                    }
                }
                box = det[best], have = true;
            } else if (k % 8 == 0) {
                have = have && false;
            }
        }
        if (have && mocap_nn_body(*nn, &im, NULL, &box, 1, &body, err, sizeof err)) {
            for (int p = 0; p < MBD_POINTS; p++) o[p * 3] = body.kp[p][0], o[p * 3 + 1] = body.kp[p][1], o[p * 3 + 2] = body.conf[p];
            have = mocap_box_from_body(&body, w, h, &box);
        }
        free(px);
    }
    *seconds += tl_time_seconds() - t0;
    f = tl_fopen(path, "wb");
    if (f) {
        int hdr[2] = { src->frame_count, MBD_POINTS };
        fwrite(hdr, sizeof hdr, 1, f);
        fwrite(kp, sizeof(float), want, f);
        fclose(f);
    }
    video_in_reload(video);
    return kp;
}

// The 2D networks against the truth's projected joints: frames with a person, the 12 limb joints' error.
static const int k_mbody_pairs[12][2] = { { 5, MBJ_L_UPPER_ARM }, { 6, MBJ_R_UPPER_ARM }, { 7, MBJ_L_LOWER_ARM }, { 8, MBJ_R_LOWER_ARM },
                                          { 9, MBJ_L_HAND },      { 10, MBJ_R_HAND },     { 11, MBJ_L_UPPER_LEG }, { 12, MBJ_R_UPPER_LEG },
                                          { 13, MBJ_L_LOWER_LEG }, { 14, MBJ_R_LOWER_LEG }, { 15, MBJ_L_FOOT },    { 16, MBJ_R_FOOT } };
typedef struct Mbody2DStats {
    int frames, found;
    double conf, err_px, pck; // mean confidence of the 12, median error (px), fraction within 5% of the person's height
} Mbody2DStats;

static void mbody_2d_stats(const MbSource* s, const float* kp, Mbody2DStats* st) {
    memset(st, 0, sizeof *st);
    double* e = malloc(sizeof(double) * (size_t)s->frame_count * 12);
    int ne = 0, good = 0;
    double csum = 0;
    for (int k = 0; e && k < s->frame_count; k++) {
        const float* o = &kp[(size_t)k * MBD_POINTS * 3];
        const float* uv = &s->uv[(size_t)k * MBJ_COUNT * 2];
        st->frames++;
        if (uv[MBJ_HEAD_TOP * 2] < 0) continue;
        float hgt = fabsf(uv[MBJ_HEAD_TOP * 2 + 1] - uv[MBJ_L_TOE_TIP * 2 + 1]);
        double cs = 0;
        for (int q = 0; q < 12; q++) cs += o[k_mbody_pairs[q][0] * 3 + 2];
        if (cs / 12 < 0.3) continue;
        st->found++;
        csum += cs / 12;
        for (int q = 0; q < 12; q++) {
            const float* p = &o[k_mbody_pairs[q][0] * 3];
            const float* t = &uv[k_mbody_pairs[q][1] * 2];
            double d = hypot(p[0] - t[0], p[1] - t[1]);
            e[ne++] = d;
            good += d < 0.05 * hgt;
        }
    }
    if (ne) {
        qsort(e, (size_t)ne, sizeof(double), cmp_double_asc);
        st->err_px = e[ne / 2];
        st->pck = (double)good / ne;
    }
    st->conf = st->found ? csum / st->found : 0;
    free(e);
}

// --- The true cameras as a calibration (the "before": what a perfect calibration gives) ---------------------------
static void mbody_true_cam(const MbSource* s, int f, double* R, double* t, double* fo) {
    const float* c = &s->cam[(size_t)f * MB_CAM_FLOATS];
    double right[3] = { c[6], c[7], c[8] }, up[3] = { c[9], c[10], c[11] }, fwd[3] = { c[3], c[4], c[5] }, pos[3] = { c[0], c[1], c[2] };
    for (int e = 0; e < 3; e++) R[e] = right[e], R[3 + e] = -up[e], R[6 + e] = fwd[e];
    for (int e = 0; e < 3; e++) t[e] = -(R[e * 3] * pos[0] + R[e * 3 + 1] * pos[1] + R[e * 3 + 2] * pos[2]);
    *fo = 0.5 * s->width / c[12];
}

static void mbody_true_calib(const MbSource* s, bool moving, MocapCamCalib* c) {
    memset(c, 0, sizeof *c);
    c->ok = true, c->moving = moving;
    c->cx = 0.5 * s->width, c->cy = 0.5 * s->height;
    mbody_true_cam(s, 0, c->R, c->t, &c->f);
    if (!moving) return;
    c->frames = s->frame_count;
    c->Rf = malloc(sizeof(double) * 9 * (size_t)s->frame_count);
    c->tf = malloc(sizeof(double) * 3 * (size_t)s->frame_count);
    c->valid = malloc((size_t)s->frame_count);
    for (int k = 0; k < s->frame_count; k++) {
        double fo;
        mbody_true_cam(s, k, &c->Rf[(size_t)k * 9], &c->tf[(size_t)k * 3], &fo);
        c->valid[k] = 1;
    }
}

// --- The result as a take; the world's gauge (heading and place on the floor) aligned once ------------------------
static void mbody_take_init(MbTake* r, const char* name, int frames, double t0, double rate) {
    memset(r, 0, sizeof *r);
    snprintf(r->scene, sizeof r->scene, "%s", name);
    r->joint_count = MBJ_COUNT;
    for (int j = 0; j < MBJ_COUNT; j++) r->joint_id[j] = j;
    r->frames = frames;
    r->t = malloc(sizeof(double) * (size_t)frames);
    r->joints = calloc((size_t)frames * MBJ_COUNT * 3, sizeof(float));
    for (int i = 0; i < frames; i++) r->t[i] = t0 + i / rate;
}

// The heading and the place on the floor (the world's gauge of a calibration by the actor) that best put the result on
// the truth, over the whole take (one transform: z, the scale and the motion untouched). Returns the angle (rad);
// applied to r and to the cameras' centers given (n of them, may be 0).
static double mbody_align(const MbTake* truth, MbTake* r, double* tx, double* ty) {
    double sa = 0, sb = 0, mx[2] = { 0, 0 }, my[2] = { 0, 0 };
    int n = 0;
    float tj[MBJ_COUNT * 3];
    bool has[MBJ_COUNT];
    for (int i = 0; i < r->frames; i += 2) {
        mb_take_joints_at(truth, r->t[i], tj, has);
        for (int j = 0; j < MBJ_COUNT; j++) {
            if (!has[j]) continue;
            mx[0] += r->joints[((size_t)i * MBJ_COUNT + j) * 3], mx[1] += r->joints[((size_t)i * MBJ_COUNT + j) * 3 + 1];
            my[0] += tj[j * 3], my[1] += tj[j * 3 + 1];
            n++;
        }
    }
    if (!n) return 0;
    for (int e = 0; e < 2; e++) mx[e] /= n, my[e] /= n;
    for (int i = 0; i < r->frames; i += 2) {
        mb_take_joints_at(truth, r->t[i], tj, has);
        for (int j = 0; j < MBJ_COUNT; j++) {
            if (!has[j]) continue;
            double ax = r->joints[((size_t)i * MBJ_COUNT + j) * 3] - mx[0], ay = r->joints[((size_t)i * MBJ_COUNT + j) * 3 + 1] - mx[1];
            double bx = tj[j * 3] - my[0], by = tj[j * 3 + 1] - my[1];
            sa += ax * bx + ay * by, sb += ax * by - ay * bx;
        }
    }
    double th = atan2(sb, sa), c = cos(th), s = sin(th);
    *tx = my[0] - (c * mx[0] - s * mx[1]), *ty = my[1] - (s * mx[0] + c * mx[1]);
    for (size_t k = 0; k < (size_t)r->frames * MBJ_COUNT; k++) {
        float* p = &r->joints[k * 3];
        double x = p[0], y = p[1];
        p[0] = (float)(c * x - s * y + *tx), p[1] = (float)(s * x + c * y + *ty);
    }
    return th;
}

// --- One run: a set of views through the pipeline -------------------------------------------------------------------
typedef struct MbodyRun {
    const char* label;
    bool self_calib;     // the calibration by the actor (else the true cameras)
    bool robust;         // the robust triangulation (else a plain DLT of all views)
    bool skeleton;       // the skeleton solver (else the joints as triangulated)
    bool scene_tracking; // the drone also by the scene's tracking
    bool known_focal;    // the focal lengths given (as a phone's or a drone's file says them)
} MbodyRun;

typedef struct MbodyOut {
    MbMetrics m;
    bool ok;
    double focal_err_pct, cam_pos_cm; // the calibration against the truth (mean over the cameras; the moving one per frame)
    float calib_rms, calib_s, tri_s, skel_s;
    int swaps, outliers;
    char msg[256];
} MbodyOut;

static void mbody_run(const MbTake* truth, MocapView* views, const int* src_of, int nv, const MbodyRun* run, float height, MbodyOut* o) {
    memset(o, 0, sizeof *o);
    MocapCamCalib cams[8];
    memset(cams, 0, sizeof cams);
    double t0 = tl_time_seconds();
    if (run->self_calib) {
        MocapCalibSettings cs;
        mocap_calib_settings_default(&cs);
        cs.actor_height = height;
        cs.scene_tracking = run->scene_tracking;
        cs.known_focal = run->known_focal;
        for (int i = 0; run->known_focal && i < nv; i++) {
            double R[9], t[3];
            mbody_true_cam(&truth->src[src_of[i]], 0, R, t, &cams[i].f);
        }
        MocapCalibReport cr;
        o->ok = mocap_calibrate(views, nv, &cs, cams, &cr);
        o->calib_rms = cr.rms_px;
        snprintf(o->msg, sizeof o->msg, "%s", cr.message);
        if (!o->ok) {
            for (int i = 0; i < nv; i++) mocap_cam_calib_free(&cams[i]);
            return;
        }
    } else {
        for (int i = 0; i < nv; i++) mbody_true_calib(&truth->src[src_of[i]], views[i].moving, &cams[i]);
        o->ok = true;
    }
    o->calib_s = (float)(tl_time_seconds() - t0);
    t0 = tl_time_seconds();
    MocapTriSettings ts;
    mocap_tri_settings_default(&ts);
    ts.robust = run->robust;
    ts.swap_lr = run->robust;
    MocapTri3D T;
    o->ok = mocap_triangulate(views, cams, nv, &ts, &T);
    o->tri_s = (float)(tl_time_seconds() - t0);
    if (!o->ok) {
        snprintf(o->msg, sizeof o->msg, "a triangulação falhou");
        for (int i = 0; i < nv; i++) mocap_cam_calib_free(&cams[i]);
        return;
    }
    o->swaps = T.swaps, o->outliers = T.outliers;
    if (getenv("MBODY_DEBUG")) { // each point's reprojection error in the views (pixels, median), with these cameras
        static const int pts[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 103, 124 };
        printf("    [%s] reprojeção por ponto (px, mediana):", run->label);
        double* e = malloc(sizeof(double) * (size_t)T.frames * 8);
        for (size_t q = 0; e && q < sizeof pts / sizeof pts[0]; q++) {
            int p = pts[q], ne = 0;
            for (int i = 0; i < T.frames; i += 3) {
                const float* X = &T.pts[((size_t)i * MBD_POINTS + p) * 4];
                if (X[3] <= 0) continue;
                double tt = T.t0 + i / T.rate, Xd[3] = { X[0], X[1], X[2] };
                for (int v = 0; v < nv; v++) {
                    double fr = mocap_view_frame_at(&views[v], tt);
                    int k = (int)floor(fr + 0.5);
                    if (k < 0 || k >= views[v].frames || fabs(fr - k) > 0.1) continue;
                    const float* o2 = &views[v].kp[((size_t)k * MBD_POINTS + p) * 3];
                    double u, w;
                    if (o2[2] < 0.3f || !mocap_cam_project(&cams[v], fr, Xd, &u, &w)) continue;
                    e[ne++] = hypot(u - o2[0], w - o2[1]);
                }
            }
            if (ne) qsort(e, (size_t)ne, sizeof(double), cmp_double_asc), printf(" %d:%.1f", p, e[ne / 2]);
        }
        printf("\n");
        free(e);
    }
    // the joints
    float* J = malloc(sizeof(float) * (size_t)T.frames * MBJ_COUNT * 3);
    float* C = malloc(sizeof(float) * (size_t)T.frames * MBJ_COUNT);
    for (int i = 0; i < T.frames; i++) mocap_body_joints(&T.pts[(size_t)i * MBD_POINTS * 4], height, &J[(size_t)i * MBJ_COUNT * 3], &C[(size_t)i * MBJ_COUNT]);
    MbTake r;
    mbody_take_init(&r, run->label, T.frames, T.t0, T.rate);
    t0 = tl_time_seconds();
    if (run->skeleton) {
        MocapActorProfile prof;
        mocap_skel_profile_measure(&prof, J, C, T.frames, height);
        MocapSkelSettings ss;
        mocap_skel_settings_default(&ss, (float)T.rate);
        ss.use_floor = true, ss.floor_z = 0.0f;
        MocapSkelResult sr;
        if (mocap_skel_fit(&prof, J, C, T.frames, &ss, &sr)) {
            for (int i = 0; i < T.frames; i++) memcpy(&r.joints[(size_t)i * MBJ_COUNT * 3], sr.f[i].joints, sizeof(float) * MBJ_COUNT * 3);
            mocap_skel_result_free(&sr);
        } else {
            o->ok = false;
        }
    } else { // the triangulated joints as they are; the ones never given (spine...) left out of the measure
        r.joint_count = 0;
        static const int given[] = { MBJ_HEAD, MBJ_HEAD_TOP, MBJ_L_UPPER_ARM, MBJ_L_LOWER_ARM, MBJ_L_HAND, MBJ_L_HAND_TIP, MBJ_R_UPPER_ARM,
                                     MBJ_R_LOWER_ARM, MBJ_R_HAND, MBJ_R_HAND_TIP, MBJ_L_UPPER_LEG, MBJ_L_LOWER_LEG, MBJ_L_FOOT, MBJ_L_TOE_TIP,
                                     MBJ_R_UPPER_LEG, MBJ_R_LOWER_LEG, MBJ_R_FOOT, MBJ_R_TOE_TIP };
        int ng = (int)(sizeof given / sizeof given[0]);
        // a hole (no point) keeps the last value seen: the measure sees what a user would
        float last[MBJ_COUNT * 3] = { 0 };
        for (int i = 0; i < T.frames; i++) {
            for (int q = 0; q < ng; q++) {
                int j = given[q];
                if (C[(size_t)i * MBJ_COUNT + j] > 0) memcpy(&last[j * 3], &J[((size_t)i * MBJ_COUNT + j) * 3], sizeof(float) * 3);
                memcpy(&r.joints[((size_t)i * ng + q) * 3], &last[j * 3], sizeof(float) * 3);
            }
        }
        r.joint_count = ng;
        for (int q = 0; q < ng; q++) r.joint_id[q] = given[q];
    }
    o->skel_s = (float)(tl_time_seconds() - t0);
    // the gauge of a calibration by the actor: heading and place on the floor (one transform for the whole take)
    double tx = 0, ty = 0, th = 0;
    if (run->self_calib) {
        // align by a copy with every joint (the raw one has fewer columns: the same code works on what it has)
        MbTake tmp = r;
        if (r.joint_count != MBJ_COUNT) { // the raw: align on its own columns
            MbTake a;
            mbody_take_init(&a, "a", r.frames, r.t[0], T.rate);
            float tj[MBJ_COUNT * 3];
            bool has[MBJ_COUNT];
            (void)tj, (void)has;
            for (int i = 0; i < r.frames; i++)
                for (int q = 0; q < r.joint_count; q++)
                    memcpy(&a.joints[((size_t)i * MBJ_COUNT + r.joint_id[q]) * 3], &r.joints[((size_t)i * r.joint_count + q) * 3], sizeof(float) * 3);
            th = mbody_align(truth, &a, &tx, &ty);
            mb_take_free(&a);
            double c = cos(th), s = sin(th);
            for (int i = 0; i < r.frames; i++)
                for (int q = 0; q < r.joint_count; q++) {
                    float* p = &r.joints[((size_t)i * r.joint_count + q) * 3];
                    double x = p[0], y = p[1];
                    p[0] = (float)(c * x - s * y + tx), p[1] = (float)(s * x + c * y + ty);
                }
        } else {
            th = mbody_align(truth, &tmp, &tx, &ty);
        }
    }
    mb_metrics_compute(truth, &r, &o->m);
    if (getenv("MBODY_DEBUG")) { // per joint (world) and per camera
        double je[MBJ_COUNT] = { 0 };
        int jn[MBJ_COUNT] = { 0 };
        float tj[MBJ_COUNT * 3];
        bool has[MBJ_COUNT];
        for (int i = 0; i < r.frames; i += 4) {
            mb_take_joints_at(truth, r.t[i], tj, has);
            for (int q = 0; q < r.joint_count; q++) {
                int j = r.joint_id[q];
                const float* p = &r.joints[((size_t)i * r.joint_count + q) * 3];
                je[j] += sqrt((p[0] - tj[j * 3]) * (p[0] - tj[j * 3]) + (p[1] - tj[j * 3 + 1]) * (p[1] - tj[j * 3 + 1]) + (p[2] - tj[j * 3 + 2]) * (p[2] - tj[j * 3 + 2]));
                jn[j]++;
            }
        }
        printf("    [%s] calibração: %s; triangulação: %d vistas viradas, %d descartadas\n", run->label, o->msg, o->swaps, o->outliers);
        printf("    [%s] atraso %.1f ms; por junta (mm):", run->label, o->m.lag_ms);
        for (int j = 0; j < MBJ_COUNT; j++)
            if (jn[j]) printf(" %s %.0f", mb_joint_name(j), 1000.0 * je[j] / jn[j]);
        printf("\n      viés no quadro do corpo (esquerda, frente, cima; mm):");
        for (int q = 0; q < r.joint_count; q++) {
            int j = r.joint_id[q];
            double b[3] = { 0, 0, 0 };
            int nb = 0;
            for (int i = 0; i < r.frames; i += 4) {
                mb_take_joints_at(truth, r.t[i], tj, has);
                double X[3] = { tj[MBJ_L_UPPER_LEG * 3] - tj[MBJ_R_UPPER_LEG * 3], tj[MBJ_L_UPPER_LEG * 3 + 1] - tj[MBJ_R_UPPER_LEG * 3 + 1], 0 };
                double l = hypot(X[0], X[1]);
                if (l < 1e-6) continue;
                X[0] /= l, X[1] /= l;
                double F[2] = { X[1], -X[0] }; // front = -Y when left = +X: rotate left by -90 degrees
                const float* p = &r.joints[((size_t)i * r.joint_count + q) * 3];
                double d[3] = { p[0] - tj[j * 3], p[1] - tj[j * 3 + 1], p[2] - tj[j * 3 + 2] };
                b[0] += d[0] * X[0] + d[1] * X[1], b[1] += d[0] * F[0] + d[1] * F[1], b[2] += d[2], nb++;
            }
            if (nb) printf(" %s(%.0f %.0f %.0f)", mb_joint_name(j), 1000 * b[0] / nb, 1000 * b[1] / nb, 1000 * b[2] / nb);
        }
        printf("\n");
    }
    // the calibration against the truth: focal (%), camera centers (cm, in the aligned world)
    double fe = 0, pe = 0;
    int nfe = 0, npe = 0;
    double c = cos(th), s = sin(th);
    for (int i = 0; i < nv; i++) {
        if (!cams[i].ok) continue;
        const MbSource* src = &truth->src[src_of[i]];
        double R[9], t[3], ft;
        mbody_true_cam(src, 0, R, t, &ft);
        fe += fabs(cams[i].f - ft) / ft * 100.0, nfe++;
        double pe1 = 0;
        int npe1 = 0;
        for (int k = 0; k < src->frame_count; k += cams[i].moving ? 3 : src->frame_count) {
            double C3[3];
            if (!mocap_cam_center(&cams[i], k, C3)) continue;
            double x = c * C3[0] - s * C3[1] + tx, y = s * C3[0] + c * C3[1] + ty;
            const float* tc = &src->cam[(size_t)k * MB_CAM_FLOATS];
            double d = sqrt((x - tc[0]) * (x - tc[0]) + (y - tc[1]) * (y - tc[1]) + (C3[2] - tc[2]) * (C3[2] - tc[2])) * 100.0;
            pe += d, npe++, pe1 += d, npe1++;
        }
        if (getenv("MBODY_DEBUG"))
            printf("      câmera %s: focal %.1f (verdade %.1f), centro %.1f cm%s, rms %.2f px\n", src->name, cams[i].f, ft, npe1 ? pe1 / npe1 : -1.0,
                   cams[i].scene_tracked ? " (pela cena)" : "", cams[i].rms_px);
    }
    o->focal_err_pct = nfe ? fe / nfe : -1;
    o->cam_pos_cm = npe ? pe / npe : -1;
    mb_take_free(&r);
    free(J), free(C);
    mocap_tri_free(&T);
    for (int i = 0; i < nv; i++) mocap_cam_calib_free(&cams[i]);
}

// --- The skeleton solver on the truth (no cameras): noise, holes, stretch -------------------------------------------
static void test_mocap_skel_truth(const MbTake* truth) {
    printf("MC5: o solver de esqueleto sobre a verdade (ruído de 15 mm, buracos, juntas que o vídeo não dá)\n");
    int n = truth->frames;
    double rate = 1.0 / (truth->t[1] - truth->t[0]);
    float* J = malloc(sizeof(float) * (size_t)n * MBJ_COUNT * 3);
    float* C = malloc(sizeof(float) * (size_t)n * MBJ_COUNT);
    for (int i = 0; i < n; i++)
        for (int j = 0; j < MBJ_COUNT; j++) {
            float* p = &J[((size_t)i * MBJ_COUNT + j) * 3];
            const float* t = &truth->joints[((size_t)i * MBJ_COUNT + j) * 3];
            for (int e = 0; e < 3; e++) p[e] = t[e] + 0.015f * mm_gauss((uint32_t)(i * 97 + j), (uint32_t)e + 5u);
            // the joints a video does not give, and 5% holes
            bool hidden = j == MBJ_HIPS || j == MBJ_SPINE || j == MBJ_CHEST || j == MBJ_UPPER_CHEST || j == MBJ_NECK || j == MBJ_L_SHOULDER ||
                          j == MBJ_R_SHOULDER || j == MBJ_L_TOES || j == MBJ_R_TOES;
            C[(size_t)i * MBJ_COUNT + j] = hidden || mm_unif((uint32_t)i, (uint32_t)j + 77u) < 0.05f ? 0.0f : 1.0f;
        }
    // the raw (noisy, with holes held) as a result
    MbTake raw, fit;
    mbody_take_init(&raw, "cru", n, truth->t[0], rate);
    mbody_take_init(&fit, "esqueleto", n, truth->t[0], rate);
    float last[MBJ_COUNT * 3];
    memcpy(last, J, sizeof last);
    for (int i = 0; i < n; i++)
        for (int j = 0; j < MBJ_COUNT; j++) {
            if (C[(size_t)i * MBJ_COUNT + j] > 0) memcpy(&last[j * 3], &J[((size_t)i * MBJ_COUNT + j) * 3], sizeof(float) * 3);
            memcpy(&raw.joints[((size_t)i * MBJ_COUNT + j) * 3], &last[j * 3], sizeof(float) * 3);
        }
    // only the joints given are measured in the raw (the hidden ones would be its first frame)
    MocapActorProfile prof, truth_prof;
    bool measured = mocap_skel_profile_measure(&prof, J, C, n, 1.75f);
    mocap_skel_profile_measure(&truth_prof, truth->joints, NULL, n, 1.75f);
    double len_err = 0;
    int nl = 0;
    for (int j = 1; j < MBJ_COUNT; j++) {
        if (!prof.measured[j]) continue;
        len_err = fmax(len_err, fabs(mocap_skel_bone_length(&prof, j) - mocap_skel_bone_length(&truth_prof, j)));
        nl++;
    }
    CHECK(measured && len_err < 0.01, "MC5: o perfil do ator medido com ruído: %d ossos, maior erro de comprimento %.1f mm", nl, len_err * 1000.0);
    MocapSkelSettings ss;
    mocap_skel_settings_default(&ss, (float)rate);
    ss.use_floor = true;
    MocapSkelResult sr;
    bool ok = mocap_skel_fit(&prof, J, C, n, &ss, &sr);
    CHECK(ok && sr.frames == n, "MC5: o ajuste do esqueleto (%d quadros em %.2f s, %.2f ms por quadro)", sr.frames, sr.seconds, 1000.0 * sr.seconds / n);
    if (!ok) {
        mb_take_free(&raw), mb_take_free(&fit), free(J), free(C);
        return;
    }
    // bone lengths fixed: every frame's lengths equal the profile's
    double stretch = 0;
    for (int i = 0; i < n; i++) {
        memcpy(&fit.joints[(size_t)i * MBJ_COUNT * 3], sr.f[i].joints, sizeof(float) * MBJ_COUNT * 3);
        for (int j = 1; j < MBJ_COUNT; j++) {
            const float* a = &sr.f[i].joints[j * 3];
            const float* b = &sr.f[i].joints[mocap_skel_parent(j) * 3];
            double l = sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
            stretch = fmax(stretch, fabs(l - mocap_skel_bone_length(&prof, j)));
        }
    }
    // the knees and the elbows never bend backwards
    int bent_back = 0;
    for (int i = 0; i < n; i++) {
        static const int hj[4] = { MBJ_L_LOWER_LEG, MBJ_R_LOWER_LEG, MBJ_L_LOWER_ARM, MBJ_R_LOWER_ARM };
        static const int ax[4] = { 1, 1, 3, 3 };
        static const float sg[4] = { 1, 1, -1, 1 };
        for (int h = 0; h < 4; h++) {
            const float* q = sr.f[i].rot[hj[h]];
            float ang = 2.0f * atan2f(q[ax[h]], q[0]) * sg[h];
            bent_back += ang < -0.15f;
        }
    }
    MbMetrics mr, mf;
    raw.joint_count = 0;
    {
        int q = 0;
        for (int j = 0; j < MBJ_COUNT; j++) {
            bool given = !(j == MBJ_HIPS || j == MBJ_SPINE || j == MBJ_CHEST || j == MBJ_UPPER_CHEST || j == MBJ_NECK || j == MBJ_L_SHOULDER ||
                           j == MBJ_R_SHOULDER || j == MBJ_L_TOES || j == MBJ_R_TOES);
            if (given) raw.joint_id[q++] = j;
        }
        // compacted to the given columns (a take's joints are frames * joint_count * 3)
        float* cj = malloc(sizeof(float) * (size_t)n * q * 3);
        for (int i = 0; cj && i < n; i++)
            for (int k = 0; k < q; k++) memcpy(&cj[((size_t)i * q + k) * 3], &raw.joints[((size_t)i * MBJ_COUNT + raw.joint_id[k]) * 3], sizeof(float) * 3);
        if (cj) free(raw.joints), raw.joints = cj;
        raw.joint_count = q;
    }
    mb_metrics_compute(truth, &raw, &mr);
    mb_metrics_compute(truth, &fit, &mf);
    printf("    cru: MPJPE %.1f mm, jerk %.0f m/s3, pé %.2f cm | esqueleto: MPJPE %.1f mm (todas as 27 juntas), jerk %.0f (verdade %.0f), pé %.2f cm, atraso %.1f ms\n",
           mr.mpjpe_world_mm, mr.jerk_result, mr.foot_slide_cm, mf.mpjpe_world_mm, mf.jerk_result, mf.jerk_truth, mf.foot_slide_cm, mf.lag_ms);
    printf("    ossos: maior estiramento %.3f mm; joelhos/cotovelos dobrados para trás: %d quadros-junta\n", stretch * 1000.0, bent_back);
    CHECK(stretch < 0.0005, "MC5: os ossos não esticam (maior diferença %.3f mm)", stretch * 1000.0);
    CHECK(bent_back == 0, "MC5: nenhum joelho ou cotovelo dobra para trás (%d)", bent_back);
    CHECK(mf.mpjpe_world_mm < mr.mpjpe_world_mm, "MC5: o esqueleto chega mais perto que o cru (%.1f contra %.1f mm)", mf.mpjpe_world_mm, mr.mpjpe_world_mm);
    CHECK(mf.jerk_result < 0.2 * mr.jerk_result, "MC5: a tremedeira cai (jerk %.0f contra %.0f m/s3)", mf.jerk_result, mr.jerk_result);
    CHECK(fabs(mf.lag_ms) < 4.0, "MC5: sem atraso (%.1f ms)", mf.lag_ms);
    // live (causal): the same frames one by one
    MocapSkelLive* lv = mocap_skel_live_new(&prof, &ss);
    MbTake live;
    mbody_take_init(&live, "ao vivo", n, truth->t[0], rate);
    double t0 = tl_time_seconds();
    for (int i = 0; lv && i < n; i++) {
        MocapSkelFrame fr;
        mocap_skel_live_step(lv, &J[(size_t)i * MBJ_COUNT * 3], &C[(size_t)i * MBJ_COUNT], &fr);
        memcpy(&live.joints[(size_t)i * MBJ_COUNT * 3], fr.joints, sizeof fr.joints);
    }
    double ms = 1000.0 * (tl_time_seconds() - t0) / n;
    mocap_skel_live_free(lv);
    MbMetrics ml;
    mb_metrics_compute(truth, &live, &ml);
    printf("    ao vivo: MPJPE %.1f mm, jerk %.0f m/s3, atraso %.1f ms, %.2f ms por quadro\n", ml.mpjpe_world_mm, ml.jerk_result, ml.lag_ms, ms);
    CHECK(ml.mpjpe_world_mm < mr.mpjpe_world_mm && fabs(ml.lag_ms) < 15.0 && ml.jerk_result < 0.5 * mr.jerk_result,
          "MC5: ao vivo (causal): MPJPE %.1f mm (cru %.1f), atraso %.1f ms, jerk %.0f (cru %.0f)", ml.mpjpe_world_mm, mr.mpjpe_world_mm, ml.lag_ms,
          ml.jerk_result, mr.jerk_result);
    mb_take_free(&live);
    mocap_skel_result_free(&sr);
    mb_take_free(&raw), mb_take_free(&fit);
    free(J), free(C);
}

// --- The calibration on perfect points: the truth's joints projected (no network), with and without the focals ------
static void test_mocap_calib_perfect(const MbTake* truth) {
    printf("MC5: calibração com pontos 2D perfeitos (as juntas da verdade projetadas nas 4 câmeras paradas)\n");
    static const int map[][2] = { { 1, MBJ_HEAD_TOP }, { 2, MBJ_HEAD_TOP }, { 5, MBJ_L_UPPER_ARM }, { 6, MBJ_R_UPPER_ARM }, { 7, MBJ_L_LOWER_ARM },
                                  { 8, MBJ_R_LOWER_ARM }, { 9, MBJ_L_HAND }, { 10, MBJ_R_HAND }, { 11, MBJ_L_UPPER_LEG }, { 12, MBJ_R_UPPER_LEG },
                                  { 13, MBJ_L_LOWER_LEG }, { 14, MBJ_R_LOWER_LEG }, { 15, MBJ_L_FOOT }, { 16, MBJ_R_FOOT }, { 17, MBJ_L_TOE_TIP },
                                  { 18, MBJ_L_TOE_TIP }, { 19, MBJ_L_TOES }, { 20, MBJ_R_TOE_TIP }, { 21, MBJ_R_TOE_TIP }, { 22, MBJ_R_TOES } };
    MocapView vs[4];
    float* kp[4] = { NULL };
    int so[4], nv = 0;
    for (int si = 0; si < truth->source_count && nv < 4; si++) {
        const MbSource* s = &truth->src[si];
        if (s->kind != MB_SRC_FIXED) continue;
        kp[nv] = calloc((size_t)s->frame_count * MBD_POINTS * 3, sizeof(float));
        for (int k = 0; k < s->frame_count; k++)
            for (size_t q = 0; q < sizeof map / sizeof map[0]; q++) {
                const float* uv = &s->uv[((size_t)k * MBJ_COUNT + map[q][1]) * 2];
                float* o = &kp[nv][((size_t)k * MBD_POINTS + map[q][0]) * 3];
                o[0] = uv[0], o[1] = uv[1], o[2] = uv[0] >= 0 ? 1.0f : 0.0f;
            }
        MocapView* v = &vs[nv];
        memset(v, 0, sizeof *v);
        snprintf(v->name, sizeof v->name, "%s", s->name);
        v->width = s->width, v->height = s->height, v->frames = s->frame_count, v->fps = s->fps_nominal;
        v->sync_offset = s->sync_offset, v->sync_scale = s->sync_scale, v->kp = kp[nv];
        so[nv++] = si;
    }
    for (int known = 0; known < 2; known++) {
        MocapCamCalib cams[4];
        memset(cams, 0, sizeof cams);
        for (int i = 0; known && i < nv; i++) {
            double R[9], t[3];
            mbody_true_cam(&truth->src[so[i]], 0, R, t, &cams[i].f);
        }
        MocapCalibSettings cs;
        mocap_calib_settings_default(&cs);
        cs.known_focal = known;
        MocapCalibReport cr;
        bool ok = mocap_calibrate(vs, nv, &cs, cams, &cr);
        double fe = 0;
        for (int i = 0; ok && i < nv; i++) {
            double R[9], t[3], ft;
            mbody_true_cam(&truth->src[so[i]], 0, R, t, &ft);
            fe = fmax(fe, fabs(cams[i].f - ft) / ft * 100.0);
        }
        printf("    focal %s: %s, %d câmeras, rms %.3f px, maior erro de focal %.2f%%\n", known ? "dada" : "livre", ok ? "ok" : cr.message,
               cr.views_ok, cr.rms_px, fe);
        CHECK(ok && cr.views_ok == nv && cr.rms_px < 0.5f && fe < 2.0, "MC5: calibração com pontos perfeitos, focal %s: %d de %d câmeras, rms %.3f px, focal %.2f%%",
              known ? "dada" : "livre", cr.views_ok, nv, cr.rms_px, fe);
        for (int i = 0; i < nv; i++) mocap_cam_calib_free(&cams[i]);
    }
    for (int i = 0; i < 4; i++) free(kp[i]);
}

// Debug: the epipolar distance (pixels in view b) of the networks' points between two views with the true cameras.
static void mbody_epipolar_debug(const MbTake* truth, const MocapView* va, const MocapView* vb, int sa, int sb) {
    double Ra[9], ta[3], fa, Rb[9], tb[3], fb;
    mbody_true_cam(&truth->src[sa], 0, Ra, ta, &fa);
    mbody_true_cam(&truth->src[sb], 0, Rb, tb, &fb);
    // relative: Xb = R Xa + t with R = Rb Ra^T, t = tb - R ta
    double R[9], t[3];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) R[i * 3 + j] = Rb[i * 3] * Ra[j * 3] + Rb[i * 3 + 1] * Ra[j * 3 + 1] + Rb[i * 3 + 2] * Ra[j * 3 + 2];
    for (int i = 0; i < 3; i++) t[i] = tb[i] - (R[i * 3] * ta[0] + R[i * 3 + 1] * ta[1] + R[i * 3 + 2] * ta[2]);
    double tx[9] = { 0, -t[2], t[1], t[2], 0, -t[0], -t[1], t[0], 0 }, E[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) E[i * 3 + j] = tx[i * 3] * R[j] + tx[i * 3 + 1] * R[3 + j] + tx[i * 3 + 2] * R[6 + j];
    double* d = malloc(sizeof(double) * 100000);
    double* dm = malloc(sizeof(double) * 100000);
    int n = 0;
    for (double tt = 1.0; tt < 5.5 && n < 99000; tt += 1.0 / 15) {
        double fra = mocap_view_frame_at(va, tt), frb = mocap_view_frame_at(vb, tt);
        int ka = (int)floor(fra + 0.5), kb = (int)floor(frb + 0.5);
        if (ka < 0 || kb < 0 || ka >= va->frames || kb >= vb->frames) continue;
        for (int p = 0; p < 23; p++) {
            const float* A = &va->kp[((size_t)ka * MBD_POINTS + p) * 3];
            const float* B = &vb->kp[((size_t)kb * MBD_POINTS + p) * 3];
            if (A[2] < 0.45f || B[2] < 0.45f) continue;
            double a[3] = { (A[0] - 0.5 * va->width) / fa, (A[1] - 0.5 * va->height) / fa, 1 };
            double l[3] = { E[0] * a[0] + E[1] * a[1] + E[2], E[3] * a[0] + E[4] * a[1] + E[5], E[6] * a[0] + E[7] * a[1] + E[8] };
            double b[2] = { (B[0] - 0.5 * vb->width) / fb, (B[1] - 0.5 * vb->height) / fb };
            d[n] = fabs(l[0] * b[0] + l[1] * b[1] + l[2]) / hypot(l[0], l[1]) * fb;
            // the same with b's left/right swapped
            static const int mir[23] = { 0, 2, 1, 4, 3, 6, 5, 8, 7, 10, 9, 12, 11, 14, 13, 16, 15, 20, 21, 22, 17, 18, 19 };
            const float* Bm = &vb->kp[((size_t)kb * MBD_POINTS + mir[p]) * 3];
            double bm[2] = { (Bm[0] - 0.5 * vb->width) / fb, (Bm[1] - 0.5 * vb->height) / fb };
            dm[n] = fabs(l[0] * bm[0] + l[1] * bm[1] + l[2]) / hypot(l[0], l[1]) * fb;
            n++;
        }
    }
    qsort(d, (size_t)n, sizeof(double), cmp_double_asc);
    qsort(dm, (size_t)n, sizeof(double), cmp_double_asc);
    printf("      [epipolar %s-%s] %d pontos: mediana %.2f px, p90 %.2f px | espelhado: mediana %.2f px\n", va->name, vb->name, n, n ? d[n / 2] : -1,
           n ? d[n * 9 / 10] : -1, n ? dm[n / 2] : -1);
    free(d), free(dm);
}

// --- The whole measure ----------------------------------------------------------------------------------------------
static int cmp_double_asc(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

static void mbody_print_row(const char* cfg, const char* label, const MbodyOut* o) {
    if (!o->ok) {
        printf("  %-22s %-34s falhou: %s\n", cfg, label, o->msg);
        return;
    }
    printf("  %-22s %-34s %7.1f %7.1f %7.1f %9.0f %7.2f %6.1f %6.1f %6.2f  %4.1f/%4.1f/%4.1f s\n", cfg, label, o->m.mpjpe_world_mm, o->m.mpjpe_mm,
           o->m.pa_mpjpe_mm, o->m.jerk_result, o->m.foot_slide_cm, o->focal_err_pct, o->cam_pos_cm, o->calib_rms, o->calib_s, o->tri_s, o->skel_s);
}

static void test_mocap_body_measure(void) {
    char dir[600], err[256] = "";
    snprintf(dir, sizeof dir, "%s/humano", MBODY_ROOT);
    MbTake truth, mtruth;
    if (!mb_take_read(&truth, dir, "verdade.txt", true, err, sizeof err)) {
        mbody_generate(MB_CHAR_HUMAN, false);
        if (!mb_take_read(&truth, dir, "verdade.txt", true, err, sizeof err)) {
            CHECK(false, "MC5: o banco humano: %s", err);
            return;
        }
    }
    if (!getenv("MBODY_ONLY") || atoi(getenv("MBODY_ONLY")) == -2) test_mocap_skel_truth(&truth);
    if (!getenv("MBODY_ONLY") || atoi(getenv("MBODY_ONLY")) == -1) test_mocap_calib_perfect(&truth);
    if (getenv("MBODY_ONLY") && atoi(getenv("MBODY_ONLY")) < 0) {
        mb_take_free(&truth);
        return;
    }
    char mdir[600];
    snprintf(mdir, sizeof mdir, "%s/manequim", MBODY_ROOT);
    bool have_m = mb_take_read(&mtruth, mdir, "verdade.txt", true, err, sizeof err);
    if (!have_m && mbody_generate(MB_CHAR_MANNEQUIN, false)) have_m = mb_take_read(&mtruth, mdir, "verdade.txt", true, err, sizeof err);
    // the 2D networks (needs the models)
    char root[1024], models[1100];
    if (!mnn_root(root, sizeof root)) {
        printf("MC5: sem external/mocap (modelos do MC3): a medida pelas redes 2D foi pulada\n");
        mb_take_free(&truth);
        if (have_m) mb_take_free(&mtruth);
        return;
    }
    snprintf(models, sizeof models, "%s/models", root);
    mnn_setenv("TLENDER_MOCAP_MODELS", models);
    MocapNn* nn = NULL;
    double nn_s = 0;
    float* kp[MB_MAX_SOURCES] = { NULL };
    float* mkp[MB_MAX_SOURCES] = { NULL };
    printf("MC5: as redes 2D do MC3 (alta qualidade) em cada quadro das fontes (guardadas em <fonte>_2d.bin)\n");
    printf("  %-10s %-9s %9s %9s %9s %9s\n", "fonte", "ator", "achado", "confiança", "erro(px)", "PCK 5%");
    for (int si = 0; si < truth.source_count; si++) {
        kp[si] = mbody_2d(dir, &truth.src[si], &nn, &nn_s);
        Mbody2DStats st;
        if (kp[si]) {
            mbody_2d_stats(&truth.src[si], kp[si], &st);
            printf("  %-10s %-9s %8.1f%% %9.2f %9.1f %8.1f%%\n", truth.src[si].name, "humano", 100.0 * st.found / st.frames, st.conf, st.err_px,
                   100.0 * st.pck);
            CHECK(st.found == st.frames && st.pck > 0.85, "MC5: as redes 2D acham o humano em %s: %d de %d quadros, PCK a 5%% %.1f%%", truth.src[si].name,
                  st.found, st.frames, 100.0 * st.pck);
        }
        if (have_m && si < mtruth.source_count) {
            mkp[si] = mbody_2d(mdir, &mtruth.src[si], &nn, &nn_s);
            Mbody2DStats ms;
            if (mkp[si]) {
                mbody_2d_stats(&mtruth.src[si], mkp[si], &ms);
                printf("  %-10s %-9s %8.1f%% %9.2f %9.1f %8.1f%%\n", "", "manequim", 100.0 * ms.found / ms.frames, ms.conf, ms.err_px, 100.0 * ms.pck);
            }
        }
    }
    if (nn) mocap_nn_close(nn);
    printf("  (redes: %.1f s nos quadros que faltavam)\n", nn_s);
    // the views (the sync is the truth's: MC2 measures its own error)
    MocapView views[MB_MAX_SOURCES];
    char vpath[MB_MAX_SOURCES][1200];
    for (int si = 0; si < truth.source_count; si++) {
        MocapView* v = &views[si];
        const MbSource* s = &truth.src[si];
        memset(v, 0, sizeof *v);
        snprintf(v->name, sizeof v->name, "%s", s->name);
        v->width = s->width, v->height = s->height, v->frames = s->frame_count, v->fps = s->fps_nominal;
        v->sync_offset = s->sync_offset, v->sync_scale = s->sync_scale;
        v->kp = kp[si];
        v->moving = s->kind == MB_SRC_DRONE;
        snprintf(vpath[si], sizeof vpath[si], "%s/%s", dir, s->video);
        v->video = v->moving ? vpath[si] : NULL;
    }
    if (getenv("MBODY_DEBUG"))
        for (int b = 1; b < 4 && b < truth.source_count; b++) mbody_epipolar_debug(&truth, &views[0], &views[b], 0, b);
    int idx_drone = -1;
    for (int si = 0; si < truth.source_count; si++)
        if (truth.src[si].kind == MB_SRC_DRONE) idx_drone = si;
    static const struct { const char* name; int fixed; bool drone; } cfgs[] = {
        { "2 câmeras", 2, false }, { "3 câmeras", 3, false }, { "4 câmeras", 4, false }, { "2 câmeras + drone", 2, true }, { "4 câmeras + drone", 4, true },
    };
    static const MbodyRun runs[] = {
        { "antes: câmeras certas, DLT, cru", false, false, false, false },
        { "câmeras certas, robusta, esqueleto", false, true, true, false },
        { "depois: calibrada pelo ator, tudo", true, true, true, true, false },
        { "depois, com a focal dos metadados", true, true, true, true, true },
    };
    printf("MC5: corpo em várias câmeras, banco humano (6 s, 640x360); mm, m/s3, cm, %%, px, s\n");
    printf("  %-22s %-34s %7s %7s %7s %9s %7s %6s %6s %6s  %s\n", "câmeras", "como", "MPJPE", "raiz", "PA", "jerk", "pé", "focal", "câm", "rms",
           "calib/tri/esq");
    MbodyOut res[5][4];
    for (int c = 0; c < 5; c++) {
        if (cfgs[c].drone && idx_drone < 0) continue;
        if (getenv("MBODY_ONLY") && atoi(getenv("MBODY_ONLY")) != c) continue;
        MocapView vs[8];
        int so[8], nv = 0;
        for (int si = 0; si < truth.source_count && nv < cfgs[c].fixed; si++)
            if (truth.src[si].kind == MB_SRC_FIXED && kp[si]) vs[nv] = views[si], so[nv++] = si;
        if (cfgs[c].drone && kp[idx_drone]) vs[nv] = views[idx_drone], so[nv++] = idx_drone;
        for (int r = 0; r < 4; r++) {
            mbody_run(&truth, vs, so, nv, &runs[r], 1.75f, &res[c][r]);
            mbody_print_row(r == 0 ? cfgs[c].name : "", runs[r].label, &res[c][r]);
        }
        if (cfgs[c].drone) { // the drone by the actor alone (no scene tracking)
            MbodyRun nr = runs[2];
            nr.label = "  (drone só pelo ator)";
            nr.scene_tracking = false;
            MbodyOut o2;
            mbody_run(&truth, vs, so, nv, &nr, 1.75f, &o2);
            mbody_print_row("", nr.label, &o2);
        }
        CHECK(res[c][2].ok, "MC5: %s: o pipeline inteiro calibrado pelo ator roda (%s)", cfgs[c].name, res[c][2].msg);
    }
    printf("  (MPJPE no mundo depois de um só alinhamento de rumo e lugar no chão para o take inteiro; raiz = quadril alinhado;\n"
           "   PA = Procrustes por quadro; focal e câm = erro da calibração contra as câmeras verdadeiras)\n");
    if (res[2][2].ok) {
        CHECK(res[2][2].m.mpjpe_world_mm < 80.0, "MC5: 4 câmeras calibradas pelo ator: MPJPE %.1f mm", res[2][2].m.mpjpe_world_mm);
        CHECK(res[2][2].focal_err_pct < 5.0, "MC5: 4 câmeras: focal com erro de %.2f%%", res[2][2].focal_err_pct);
        CHECK(res[2][2].m.jerk_result < 0.25 * res[2][0].m.jerk_result, "MC5: 4 câmeras: a tremedeira cai (%.0f contra %.0f m/s3)",
              res[2][2].m.jerk_result, res[2][0].m.jerk_result);
    }
    for (int si = 0; si < MB_MAX_SOURCES; si++) free(kp[si]), free(mkp[si]);
    mb_take_free(&truth);
    if (have_m) mb_take_free(&mtruth);
}

static int mocap_body_main(int argc, char** argv) {
    if (argc > 2 && strcmp(argv[2], "olhar") == 0) {
        mbody_generate(MB_CHAR_HUMAN, true);
    } else if (argc > 2 && strcmp(argv[2], "gerar") == 0) {
        mbody_generate(MB_CHAR_HUMAN, false);
        mbody_generate(MB_CHAR_MANNEQUIN, false);
    } else {
        test_mocap_body_measure();
    }
    if (g_gpu_ok) rt_device_release(&g_gpu), gpu_device_destroy(&g_gpu), g_gpu_ok = false;
    return 0;
}

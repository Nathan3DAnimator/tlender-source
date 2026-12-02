// `tlender_tests mocap-engine-fit`: "Ajustar à imagem" and the camera preview of the new Mocap tab (plan RG4,
// mocap_engine_fit.h, mocap_engine_view.h). Offline: the 2D kept where the picture shows it, the fit on a synthetic take
// with a model's drift (as test_mocap_replace did for the old flow), the moves on an armature, the saved fit tied to its
// result, and the preview's projection against RGB MoCap's numbers (a small project in tests/data/mocap_engine/view:
// 12 frames of the webcam take's ExMR result, its camera as tlender_view.py exports it, and the pixels RGB MoCap's
// Camera Preview computes, mocap/camera_ui.py's formula, written by make_expected.py). The scene camera ("Câmera na
// cena") projects the bones to the same pixels. With TLENDER_MOCAP_FIT_PROJECT=<model project> (and
// TLENDER_MOCAP_FIT_KIND, TLENDER_MOCAP_FIT_OUT=<motion.csv>): the real fit on a whole project, written as
// mocap-video's motion.csv for tools/mocap_vs_truth.py. Included by test_core.c.
#include "camera.h"
#include "mocap_engine_fit.h"
#include "mocap_engine_view.h"
#include "render.h"

// A body of the fit's points (Y up, facing +Z) at time t: the arms swing, the rest stands
static void mtf_body(double t, float out[MEF_POINTS][3]) {
    const float base[MEF_POINTS][3] = {
        { 0.18f, 1.45f, 0 }, { -0.18f, 1.45f, 0 }, { 0.20f, 1.17f, 0 }, { -0.20f, 1.17f, 0 }, { 0.22f, 0.92f, 0.05f },
        { -0.22f, 0.92f, 0.05f }, { 0.10f, 0.95f, 0 }, { -0.10f, 0.95f, 0 }, { 0, 1.62f, 0.06f }, { 0.11f, 0.52f, 0.02f },
        { -0.11f, 0.52f, 0.02f }, { 0.11f, 0.08f, 0 }, { -0.11f, 0.08f, 0 } };
    memcpy(out, base, sizeof base);
    float a = 0.9f * sinf((float)(2.0 * 3.14159 * 0.7 * t)), b = 0.6f * sinf((float)(2.0 * 3.14159 * 0.5 * t + 1.0));
    // the elbows and wrists swing forward about the shoulders (about X)
    for (int s = 0; s < 2; s++) {
        float ang = s == 0 ? a : b;
        const float* sh = out[MEF_L_SHOULDER + s];
        for (int p = MEF_L_ELBOW + s; p <= MEF_L_WRIST + s; p += 2) {
            float dy = out[p][1] - sh[1], dz = out[p][2] - sh[2];
            out[p][1] = sh[1] + cosf(ang) * dy - sinf(ang) * dz;
            out[p][2] = sh[2] + sinf(ang) * dy + cosf(ang) * dz;
        }
    }
    out[MEF_L_HIP][0] += 0.05f * sinf((float)t), out[MEF_R_HIP][0] += 0.05f * sinf((float)t);
}

static void mtf_project(const MefCamera* c, const float X[3], float uv[2]) {
    float x[3];
    for (int r = 0; r < 3; r++) x[r] = c->R[r * 3] * X[0] + c->R[r * 3 + 1] * X[1] + c->R[r * 3 + 2] * X[2] + c->t[r];
    uv[0] = c->fx * x[0] / x[2] + c->cx, uv[1] = c->fy * x[1] / x[2] + c->cy;
}

// The take's mean joint distance after one rigid alignment onto the truth (the turn about the vertical and a shift: the
// worlds of the model and the truth differ by that) over the moving points
static double mtf_world_error(const float* X, const float* truth, int frames) {
    double ca[3] = { 0, 0, 0 }, cb[3] = { 0, 0, 0 };
    int nn = frames * MEF_POINTS;
    for (int i = 0; i < nn; i++)
        for (int c = 0; c < 3; c++) ca[c] += X[i * 3 + c] / nn, cb[c] += truth[i * 3 + c] / nn;
    double sxx = 0, sxy = 0; // the turn about Y (closed form in the floor's plane, x and z)
    for (int i = 0; i < nn; i++) {
        double ax = X[i * 3] - ca[0], az = X[i * 3 + 2] - ca[2], bx = truth[i * 3] - cb[0], bz = truth[i * 3 + 2] - cb[2];
        sxx += ax * bx + az * bz, sxy += az * bx - ax * bz;
    }
    double th = atan2(sxy, sxx), c = cos(th), s = sin(th), e = 0;
    for (int i = 0; i < nn; i++) {
        double ax = X[i * 3] - ca[0], ay = X[i * 3 + 1] - ca[1], az = X[i * 3 + 2] - ca[2];
        double px = c * ax + s * az + cb[0], pz = -s * ax + c * az + cb[2], py = ay + cb[1];
        e += sqrt((px - truth[i * 3]) * (px - truth[i * 3]) + (py - truth[i * 3 + 1]) * (py - truth[i * 3 + 1]) +
                  (pz - truth[i * 3 + 2]) * (pz - truth[i * 3 + 2]));
    }
    return e / nn;
}

static void test_mocap_engine_fit_synthetic(void) {
    const int F = 180; // 6 s at 30 fps
    const double fps = 30.0;
    float* truth = malloc(sizeof(float) * F * MEF_POINTS * 3);
    float* model = malloc(sizeof(float) * F * MEF_POINTS * 3);
    float* moved = malloc(sizeof(float) * F * MEF_POINTS * 3);
    float* obs = calloc((size_t)F * MEF_POINTS * 3, sizeof(float));
    if (!truth || !model || !moved || !obs) {
        CHECK(false, "ajuste: memória");
        free(truth), free(model), free(moved), free(obs);
        return;
    }
    // the camera 3 m in front of the actor (who faces +Z) at the chest's height, looking at it
    MefCamera cam = { 1500, 1500, 960, 540, 1920, 1080, { -1, 0, 0, 0, -1, 0, 0, 0, -1 }, { 0, 0, 0 } };
    const float C[3] = { 0, 1.2f, 3.0f };
    for (int r = 0; r < 3; r++) cam.t[r] = -(cam.R[r * 3] * C[0] + cam.R[r * 3 + 1] * C[1] + cam.R[r * 3 + 2] * C[2]);
    unsigned seed = 7;
    for (int f = 0; f < F; f++) {
        double t = f / fps;
        float B[MEF_POINTS][3];
        mtf_body(t, B);
        // the drift: a turn about the vertical through the hips and a shift, slow (a model's error)
        float yaw = (float)(0.35 * sin(0.9 * t)), sx = (float)(0.4 * sin(0.6 * t + 0.5)), sz = (float)(0.3 * sin(0.45 * t));
        float hx = 0.5f * (B[MEF_L_HIP][0] + B[MEF_R_HIP][0]), hz = 0.5f * (B[MEF_L_HIP][2] + B[MEF_R_HIP][2]);
        for (int p = 0; p < MEF_POINTS; p++) {
            float* T = truth + ((size_t)f * MEF_POINTS + p) * 3;
            float* M = model + ((size_t)f * MEF_POINTS + p) * 3;
            memcpy(T, B[p], sizeof(float) * 3);
            float dx = B[p][0] - hx, dz = B[p][2] - hz;
            M[0] = hx + cosf(yaw) * dx + sinf(yaw) * dz + sx, M[1] = B[p][1], M[2] = hz - sinf(yaw) * dx + cosf(yaw) * dz + sz;
            // the 2D of the truth: what a webcam shows (no knees nor ankles), 2 px of noise
            if (p >= MEF_MOVE_POINTS) continue;
            float uv[2];
            mtf_project(&cam, B[p], uv);
            seed = seed * 1103515245u + 12345u;
            float n1 = ((seed >> 16) % 1000) / 500.0f - 1.0f;
            seed = seed * 1103515245u + 12345u;
            float n2 = ((seed >> 16) % 1000) / 500.0f - 1.0f;
            float* o = obs + ((size_t)f * MEF_POINTS + p) * 3;
            o[0] = uv[0] + 2.0f * n1, o[1] = uv[1] + 2.0f * n2, o[2] = 1.0f;
        }
    }
    MefCamera lens = cam;
    memset(lens.R, 0, sizeof lens.R), memset(lens.t, 0, sizeof lens.t);
    MefFit fit;
    char err[256];
    bool ok = mef_fit(model, obs, F, fps, &lens, 0.2f, &fit, err, sizeof err);
    CHECK(ok, "ajuste: a câmera parada foi achada (%s)", err);
    if (ok) {
        for (int f = 0; f < F; f++)
            for (int p = 0; p < MEF_POINTS; p++)
                mef_move_point(&fit, f, model + ((size_t)f * MEF_POINTS + p) * 3, moved + ((size_t)f * MEF_POINTS + p) * 3);
        double before = mtf_world_error(model, truth, F), after = mtf_world_error(moved, truth, F);
        printf("  ajuste: deriva sintética %.0f -> %.0f mm no mundo, 2D %.1f -> %.1f px, %d de %d quadros com o próprio\n", 1000 * before,
               1000 * after, fit.px_before, fit.px_after, fit.own, F);
        CHECK(before > 0.15 && after < 0.35 * before && after < 0.08, "ajuste: a deriva do modelo cai (%.0f -> %.0f mm)", 1000 * before,
              1000 * after);
        CHECK(fit.px_after < 10.0f && fit.px_after < fit.px_before / 3, "ajuste: o corpo movido cai sobre o 2D (%.1f px)", fit.px_after);
        CHECK(fit.own == F, "ajuste: todo quadro com o próprio movimento (%d de %d)", fit.own, F);
    }
    // the moves on an armature: every bone of a frame moved as one body, the same as the points
    MocapRigMotion m;
    memset(&m, 0, sizeof m);
    m.bones = 2, m.frames = F, m.fps = 30;
    m.parents[0] = -1, m.parents[1] = 0;
    m.world = calloc((size_t)F * 2 * 16, sizeof(float));
    for (int f = 0; m.world && f < F; f++)
        for (int b = 0; b < 2; b++) {
            float* W = m.world + ((size_t)f * 2 + b) * 16;
            W[0] = W[5] = W[10] = W[15] = 1;
            W[3] = 0.1f * b, W[7] = 1.0f + 0.3f * b, W[11] = 0.05f * f / F;
        }
    if (ok && m.world) {
        MocapRigMotion orig = m;
        orig.world = malloc(sizeof(float) * F * 2 * 16);
        memcpy(orig.world, m.world, sizeof(float) * F * 2 * 16);
        mef_apply(&m, &fit);
        double worst = 0, worst_axis = 0;
        for (int f = 0; f < F; f++)
            for (int b = 0; b < 2; b++) {
                const float* W0 = orig.world + ((size_t)f * 2 + b) * 16;
                const float* W1 = m.world + ((size_t)f * 2 + b) * 16;
                float p[3] = { W0[3], W0[7], W0[11] }, q[3], y0[3] = { W0[3] + W0[1], W0[7] + W0[5], W0[11] + W0[9] }, y1[3];
                mef_move_point(&fit, f, p, q);
                mef_move_point(&fit, f, y0, y1); // the bone's Y axis turns with the body
                worst = fmax(worst, sqrt((q[0] - W1[3]) * (q[0] - W1[3]) + (q[1] - W1[7]) * (q[1] - W1[7]) + (q[2] - W1[11]) * (q[2] - W1[11])));
                float ax[3] = { y1[0] - q[0], y1[1] - q[1], y1[2] - q[2] };
                worst_axis = fmax(worst_axis, fabs(ax[0] - W1[1]) + fabs(ax[1] - W1[5]) + fabs(ax[2] - W1[9]));
            }
        CHECK(worst < 1e-5 && worst_axis < 1e-5, "ajuste: os ossos movidos como um corpo (%.2g m, eixo %.2g)", worst, worst_axis);
        free(orig.world);
    }
    // saved next to a result and tied to it: a new export makes it stale
    char dir[1024], p[1100];
    const char* tmp = getenv("TEMP");
    snprintf(dir, sizeof dir, "%s/tlender_mef_test", tmp && tmp[0] ? tmp : ".");
    tl_make_dirs(dir);
    snprintf(p, sizeof p, "%s/initial_mixamo.json", dir);
    FILE* fp = tl_fopen(p, "wb");
    if (fp) fputs("{\"names\": []}", fp), fclose(fp);
    if (ok) {
        snprintf(fit.source, sizeof fit.source, "teste");
        bool saved = mef_save(dir, "initial", &fit, err, sizeof err);
        MefFit back;
        bool loaded = saved && mef_load(dir, "initial", &back, err, sizeof err);
        bool same = loaded && back.frames == F && fabsf(back.moves[F * 3 + 4] - fit.moves[F * 3 + 4]) < 1e-6f &&
                    fabsf(back.cam.R[4] - fit.cam.R[4]) < 1e-6f && fabsf(back.cam.fx - 1500) < 1e-3f && !strcmp(back.source, "teste");
        CHECK(same, "ajuste: salvo e lido de volta (%s)", err);
        if (loaded) mef_fit_free(&back);
        tl_sleep_seconds(1.1); // the file time's resolution
        fp = tl_fopen(p, "wb");
        if (fp) fputs("{\"names\": [], \"de novo\": 1}", fp), fclose(fp);
        CHECK(!mef_load(dir, "initial", &back, err, sizeof err), "ajuste: um resultado novo invalida o ajuste salvo");
        mef_fit_free(&fit);
    }
    free(m.world);
    free(truth), free(model), free(moved), free(obs);
}

// The 2D kept where the picture shows it: a webcam's legs (on the lower edge, or with their parent unseen) drop
static void test_mocap_engine_fit_points(void) {
    float kp[23 * 3];
    memset(kp, 0, sizeof kp);
    const float pts[13][3] = { { 960, 300, 0.9f }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 1100, 500, 0.9f }, { 820, 500, 0.9f },
                               { 1180, 700, 0.9f }, { 740, 700, 0.9f }, { 1200, 880, 0.9f }, { 720, 1075, 0.9f }, { 1060, 1000, 0.8f },
                               { 860, 1000, 0.8f } };
    for (int i = 0; i < 13; i++) kp[i * 3] = pts[i][0], kp[i * 3 + 1] = pts[i][1], kp[i * 3 + 2] = pts[i][2];
    // knees and ankles "guessed" on the lower edge
    kp[13 * 3] = 1060, kp[13 * 3 + 1] = 1078, kp[13 * 3 + 2] = 0.9f;
    kp[14 * 3] = 860, kp[14 * 3 + 1] = 1078, kp[14 * 3 + 2] = 0.9f;
    kp[15 * 3] = 1060, kp[15 * 3 + 1] = 1079, kp[15 * 3 + 2] = 0.9f;
    float o[MEF_POINTS * 3];
    mef_points_from_coco(kp, 1920, 1080, o);
    CHECK(o[MEF_L_SHOULDER * 3 + 2] > 0 && o[MEF_L_ELBOW * 3 + 2] > 0 && o[MEF_L_WRIST * 3 + 2] > 0 && o[MEF_NOSE * 3 + 2] > 0,
          "ajuste: ombros, cotovelos, punho e nariz vistos ficam");
    CHECK(o[MEF_R_WRIST * 3 + 2] == 0, "ajuste: o punho na borda de baixo sai");
    CHECK(o[MEF_L_KNEE * 3 + 2] == 0 && o[MEF_R_KNEE * 3 + 2] == 0 && o[MEF_L_ANKLE * 3 + 2] == 0, "ajuste: joelhos e tornozelos inventados saem");
    CHECK(o[MEF_L_SHOULDER * 3] == 1100 && o[MEF_L_SHOULDER * 3 + 1] == 500, "ajuste: o ombro esquerdo é o ponto 5 do COCO");
}

// The preview against RGB MoCap's numbers (tests/data/mocap_engine/view)
static void test_mocap_engine_view_data(void) {
    char dir[1024], p[1200], err[512];
    snprintf(dir, sizeof dir, "%s/tests/data/mocap_engine/view", TLENDER_SOURCE_DIR);
    MocapRigMotion m;
    bool ok = mocap_rig_motion_load(dir, "corrected_initial", &m, err, sizeof err);
    CHECK(ok, "prévia: o resultado de amostra abre (%s)", err);
    if (!ok) return;
    MocapEngineView v;
    memset(&v, 0, sizeof v);
    mev_set(&v, dir, "corrected_initial", &m, NULL);
    CHECK(v.have_cam && v.cam.count == m.frames && v.nboxes == m.frames, "prévia: a câmera do RGB MoCap e as caixas (%d matrizes, %d caixas; %s)",
          v.cam.count, v.nboxes, v.note);
    // expected.json: per frame, per bone, the head's pixel by RGB MoCap's formula
    snprintf(p, sizeof p, "%s/expected.json", dir);
    FILE* f = tl_fopen(p, "rb");
    char* text = NULL;
    long n = 0;
    if (f) {
        fseek(f, 0, SEEK_END), n = ftell(f), fseek(f, 0, SEEK_SET);
        text = malloc((size_t)n + 1);
        if (text && fread(text, 1, (size_t)n, f) == (size_t)n) text[n] = 0;
        fclose(f);
    }
    JsonDoc d;
    char jerr[64];
    bool have = text && json_parse(text, (size_t)n, &d, jerr, sizeof jerr);
    free(text);
    CHECK(have, "prévia: expected.json lido");
    if (have) {
        const JsonValue* px = json_get(&d.root, "heads");
        double worst = 0;
        int count = 0, missing = 0;
        for (int fr = 0; fr < m.frames && fr < (int)json_len(px); fr++) {
            const JsonValue* row = json_at(px, (size_t)fr);
            for (int b = 0; b < m.bones && b < (int)json_len(row); b++) {
                const JsonValue* q = json_at(row, (size_t)b);
                const float* W = m.world + ((size_t)fr * m.bones + b) * 16;
                float X[3] = { W[3], W[7], W[11] }, uv[2];
                if (!mev_project_point(&v, fr, X, uv)) {
                    missing++;
                    continue;
                }
                worst = fmax(worst, hypot(uv[0] - json_num(json_at(q, 0), 0), uv[1] - json_num(json_at(q, 1), 0)));
                count++;
            }
        }
        CHECK(count == m.frames * m.bones && worst < 0.01, "prévia: os ossos projetados como o RGB MoCap (%d pontos, pior %.4f px, %d fora)",
              count, worst, missing);
        int segs = 0;
        float seg[4 * 128];
        segs = mev_project_bones(&v, 0, seg, 128);
        CHECK(segs >= m.bones - 1, "prévia: os segmentos do quadro 0 (%d)", segs);
        json_free(&d);
        // the scene camera ("Câmera na cena") puts the bones on the same pixels: Tlender's camera, its lens and the
        // render size
        static Scene s;
        scene_init_empty(&s);
        int c = scene_add_camera(&s, v3(0, 0, 0), v3(0, 0, 0));
        float w2c[16], wtl[16], lens, sx, sy;
        mev_camera_at(&v, 3, w2c);
        mev_camera_world_tl(w2c, wtl);
        mat4 M;
        memcpy(M.m, wtl, sizeof wtl);
        object_set_world_matrix(&s.objects[c], M);
        mev_camera_lens_tl(&v.cam, &lens, &sx, &sy);
        s.objects[c].cam_lens_mm = lens, s.objects[c].cam.shift_x = sx, s.objects[c].cam.shift_y = sy;
        s.render.res_x = v.cam.width, s.render.res_y = v.cam.height, s.render.res_percent = 100;
        scene_update_world(&s);
        mat4 cw = object_matrix(&s.objects[c]);
        double worst_cam = 0;
        CameraView cv; // Tlender's own camera: a pixel's tangents in the camera's frame (x right, y up, z forward)
        camera_view_params(&s.objects[c].cam, s.objects[c].cam_lens_mm, v.cam.width, v.cam.height, &cv);
        for (int b = 0; b < m.bones; b++) {
            float X[3], uv[2], wt[16];
            mocap_rig_motion_bone_world(&m, 3, b, wt); // the bone's head in Tlender's axes (the armature's)
            const float* W = m.world + ((size_t)3 * m.bones + b) * 16;
            X[0] = W[3], X[1] = W[7], X[2] = W[11];
            if (!mev_project_point(&v, 3, X, uv)) continue;
            // into the camera object's space (its -Z forward, +Y up), then the pinhole of its field of view
            float d[3] = { wt[12] - cw.m[12], wt[13] - cw.m[13], wt[14] - cw.m[14] }, l[3];
            for (int k = 0; k < 3; k++) {
                float len = sqrtf(cw.m[k * 4] * cw.m[k * 4] + cw.m[k * 4 + 1] * cw.m[k * 4 + 1] + cw.m[k * 4 + 2] * cw.m[k * 4 + 2]);
                l[k] = (d[0] * cw.m[k * 4] + d[1] * cw.m[k * 4 + 1] + d[2] * cw.m[k * 4 + 2]) / (len * len);
            }
            float ndx = (l[0] / -l[2] - cv.off_x) / cv.half_w, ndy = (l[1] / -l[2] - cv.off_y) / cv.half_h;
            float u = (ndx + 1) * 0.5f * v.cam.width, vv = (1 - ndy) * 0.5f * v.cam.height;
            worst_cam = fmax(worst_cam, hypot(u - uv[0], vv - uv[1]));
        }
        CHECK(worst_cam < 0.75, "prévia: a câmera na cena vê os ossos nos mesmos pixels (pior %.3f px, lente %.1f mm)", worst_cam, lens);
        scene_clear(&s);
    }
    mev_free(&v);
    mocap_rig_motion_free(&m);
}

// The real fit on a whole project (TLENDER_MOCAP_FIT_PROJECT): the 2D, the fit, the numbers, and the motion as
// mocap-video's motion.csv (t, then per bench joint x y z conf; tools/mocap_vs_truth.py) with and without the moves
static void mtf_write_csv(const char* path, const MocapRigMotion* m, const MefFit* fit, double offset) {
    // the bench's 27 joints from the Humanoid52 bones (heads; the tips from the leaves' ends)
    static const char* const map[27] = { "Hips", "Spine", "Spine1", "Spine2", "Neck", "Head", "Head!", "LeftShoulder", "LeftArm",
                                         "LeftForeArm", "LeftHand", "LeftHandMiddle1", "RightShoulder", "RightArm", "RightForeArm",
                                         "RightHand", "RightHandMiddle1", "LeftUpLeg", "LeftLeg", "LeftFoot", "LeftToeBase", "LeftToeBase!",
                                         "RightUpLeg", "RightLeg", "RightFoot", "RightToeBase", "RightToeBase!" };
    int idx[27];
    for (int j = 0; j < 27; j++) {
        idx[j] = -1;
        char name[48];
        snprintf(name, sizeof name, "%s", map[j]);
        char* bang = strchr(name, '!');
        if (bang) *bang = 0;
        for (int b = 0; b < m->bones; b++)
            if (!strcmp(m->names[b], name)) idx[j] = b;
    }
    FILE* f = tl_fopen(path, "wb");
    if (!f) return;
    for (int k = 0; k < m->frames; k++) {
        fprintf(f, "%.5f", offset + k / (double)m->fps);
        for (int j = 0; j < 27; j++) {
            float X[3] = { 0, 0, 0 }, Y[3], T[3];
            int b = idx[j];
            if (b >= 0) {
                const float* W = m->world + ((size_t)k * m->bones + b) * 16;
                X[0] = W[3], X[1] = W[7], X[2] = W[11];
                if (strchr(map[j], '!')) { // a tip: the head moved along the bone's displayed axes by its tip
                    float A[9];
                    for (int r = 0; r < 3; r++)
                        for (int c = 0; c < 3; c++)
                            A[r * 3 + c] = W[r * 4] * m->display[b][c] + W[r * 4 + 1] * m->display[b][3 + c] + W[r * 4 + 2] * m->display[b][6 + c];
                    for (int r = 0; r < 3; r++) X[r] += A[r * 3] * m->tip[b][0] + A[r * 3 + 1] * m->tip[b][1] + A[r * 3 + 2] * m->tip[b][2];
                }
            }
            if (fit) mef_move_point(fit, k, X, Y);
            else memcpy(Y, X, sizeof Y);
            T[0] = Y[0], T[1] = -Y[2], T[2] = Y[1]; // Tlender's axes (Z up)
            fprintf(f, ",%.5f,%.5f,%.5f,%.3f", T[0], T[1], T[2], b >= 0 ? 1.0 : 0.0);
        }
        fputc('\n', f);
    }
    fclose(f);
}

static void test_mocap_engine_fit_real(void) {
    const char* project = getenv("TLENDER_MOCAP_FIT_PROJECT");
    if (!project || !project[0]) {
        printf("  (ajuste: sem TLENDER_MOCAP_FIT_PROJECT: o ajuste de um projeto de verdade foi pulado)\n");
        return;
    }
    const char* kind = getenv("TLENDER_MOCAP_FIT_KIND");
    if (!kind || !kind[0]) kind = "corrected_initial";
    MocapRigMotion m;
    char err[512];
    bool ok = mocap_rig_motion_load(project, kind, &m, err, sizeof err);
    CHECK(ok, "ajuste real: o resultado abre (%s)", err);
    if (!ok) return;
    float* pts = malloc(sizeof(float) * (size_t)m.frames * MEF_POINTS * 3);
    ok = pts && mef_points_from_rig(&m, pts);
    CHECK(ok, "ajuste real: os pontos da armature");
    const char* srcs = getenv("TLENDER_MOCAP_FIT_SOURCE"); // engine | rtmw (default: automatic)
    MefSource src = srcs && !strcmp(srcs, "rtmw") ? MEF_2D_RTMW : srcs && !strcmp(srcs, "engine") ? MEF_2D_ENGINE : MEF_2D_AUTO;
    int w = 0, h = 0;
    char used[16];
    double t0 = tl_time_seconds();
    float* obs = ok ? mef_project_2d(project, src, m.frames, &w, &h, used, NULL, NULL, err, sizeof err) : NULL;
    double t2d = tl_time_seconds() - t0;
    CHECK(obs != NULL, "ajuste real: o 2D do projeto (%s)", err);
    MefCamera lens;
    ok = obs && mef_project_lens(project, w, h, getenv("TLENDER_MOCAP_FIT_HFOV") ? (float)atof(getenv("TLENDER_MOCAP_FIT_HFOV")) : 0.0f, &lens);
    CHECK(ok, "ajuste real: a lente do rastreio");
    MefFit fit;
    memset(&fit, 0, sizeof fit);
    const char* ss = getenv("TLENDER_MOCAP_FIT_SMOOTH");
    t0 = tl_time_seconds();
    ok = ok && mef_fit(pts, obs, m.frames, m.fps, &lens, ss ? (float)atof(ss) : 0.6f, &fit, err, sizeof err);
    CHECK(ok, "ajuste real: o ajuste (%s)", err);
    if (ok) {
        printf("  ajuste real: 2D %s (%.1f s), lente f %.0f px, câmera %.1f -> %.1f px, %d de %d quadros com o próprio, %.2f s\n", used, t2d,
               lens.fx, fit.px_before, fit.px_after, fit.own, fit.frames, tl_time_seconds() - t0);
        const char* out = getenv("TLENDER_MOCAP_FIT_OUT");
        if (out && out[0]) {
            char raw[1100];
            snprintf(raw, sizeof raw, "%s.sem_ajuste.csv", out);
            mtf_write_csv(out, &m, &fit, 0.0);
            mtf_write_csv(raw, &m, NULL, 0.0);
            printf("  ajuste real: %s e %s\n", out, raw);
        }
    }
    mef_fit_free(&fit);
    free(obs), free(pts);
    mocap_rig_motion_free(&m);
}

static void test_mocap_engine_fit(void) {
    test_mocap_engine_fit_points();
    test_mocap_engine_fit_synthetic();
    test_mocap_engine_view_data();
    test_mocap_engine_fit_real();
}

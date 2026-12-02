// MC8: the video mocap's hands and fingers (src/mocap_hands.h, src/mocap_hands_nn.h, src/mocap_synth_hands.c).
//   tlender_tests mocap-hands            the solver's checks, the bench of gestures (finger error in mm and degrees,
//                                        stability, hidden hand, contacts, ms per frame), and the hand network against
//                                        the Python references (tools/mocap_hands_ref.py; skipped without
//                                        external/mocap)
//   tlender_tests mocap-hands banco      only the bench's table
// Included by test_core.c after test_mocap_nn.c (uses its mnn_* helpers).
// Probes of the bench (environment): MH_ORACLE=1 gives the solver the actor's true hand (what the calibration costs);
// MH_MC / MH_BETA change the One Euro filter, MH_COUPLING the DIP-PIP coupling (the defaults were chosen with them).
#include "mocap_hands.h"
#include "mocap_hands_nn.h"
#include "mocap_synth_hands.h"

// --- The network against the references --------------------------------------------------------------------------------

// A converted TFLite model against LiteRT (the TLMT file of the reference: batch of 2 in one run)
static void mh_check_tflite(const char* root, const char* model, const char* file) {
    const MocapModelInfo* mi = mocap_model_find("hand-mediapipe");
    char p[1200], err[512] = "";
    snprintf(p, sizeof p, "%s/ref/tfl_hand_%s.bin", root, model);
    size_t n = 0;
    uint8_t* b = mnn_read(p, &n);
    int32_t hdr[3] = { 0 };
    if (b && n > 16) memcpy(hdr, b + 4, 12);
    if (!b || memcmp(b, "TLMT", 4) != 0 || hdr[0] != 2 || hdr[2] < 1 || hdr[2] > 4) {
        CHECK(false, "mãos: referência %s", p);
        free(b);
        return;
    }
    int batch = hdr[0], inc = hdr[1], nout = hdr[2];
    int32_t oc[4];
    memcpy(oc, b + 16, 4 * (size_t)nout);
    const float* in = (const float*)(b + 16 + 4 * nout);
    const float* ref = in + (size_t)batch * inc;
    mocap_model_path(mi, file, p, sizeof p);
    NnSession* s = nn_open_file(p, NN_DEVICE_CPU, 0, err, sizeof err);
    CHECK(s != NULL, "mãos: abrir %s: %s", file, err);
    if (!s) {
        free(b);
        return;
    }
    int64_t shape[NN_MAX_DIMS];
    int nd = nn_input_shape(s, 0, shape);
    shape[0] = batch;
    NnTensor t = { nn_input_name(s, 0), in, { 0 }, nd, NN_F32 };
    for (int k = 0; k < nd; k++) t.shape[k] = shape[k];
    NnOutput o[4];
    memset(o, 0, sizeof o);
    for (int k = 0; k < nout; k++) o[k].name = nn_output_name(s, k), o[k].alloc = true;
    bool ok = nn_run(s, &t, 1, o, nout, err, sizeof err);
    CHECK(ok, "mãos: rodar %s: %s", file, err);
    double worst = 0;
    for (int k = 0; ok && k < nout; k++) {
        CHECK(o[k].count == (size_t)batch * oc[k], "mãos: %s saída %d com %zu valores (esperado %d)", model, k, o[k].count,
              batch * oc[k]);
        if (o[k].count != (size_t)batch * oc[k]) continue;
        double scale = 1e-6, diff = 0;
        for (size_t j = 0; j < o[k].count; j++) {
            double r = ref[j], g = ((const float*)o[k].data)[j];
            scale = fmax(scale, fabs(r));
            diff = fmax(diff, fabs(g - r));
        }
        worst = fmax(worst, diff / scale);
        ref += o[k].count;
    }
    for (int k = 0; k < nout; k++) free(o[k].data);
    printf("    TFLite -> ONNX %s: diferença máxima %.2e (relativa à escala), lote de %d\n", model, worst, batch);
    CHECK(ok && worst < 1e-4, "mãos: %s convertido difere do LiteRT (%.2e)", model, worst);
    nn_close(s);
    free(b);
}

typedef struct MhRefHand {
    float right;
    float lm[MH_POINTS][3];
    float world[MH_POINTS][3];
} MhRefHand;

static int mh_read_ref(const char* root, const char* name, MhRefHand* out, int max) {
    char p[1200];
    snprintf(p, sizeof p, "%s/ref/hand_%s.bin", root, name);
    size_t n = 0;
    uint8_t* b = mnn_read(p, &n);
    int cnt = 0;
    if (b && n >= 8 && memcmp(b, "TLMH", 4) == 0) {
        memcpy(&cnt, b + 4, 4);
        if (cnt > max) cnt = max;
        if (n < 8 + (size_t)cnt * sizeof(MhRefHand)) cnt = 0;
        memcpy(out, b + 8, sizeof(MhRefHand) * (size_t)cnt);
    }
    free(b);
    return cnt;
}

static void test_mocap_hands_nn(void) {
    char root[1024];
    if (!mnn_root(root, sizeof root)) {
        printf("  mocap-hands: sem %s/ref (rode tools/fetch_mocap_models.ps1): rede pulada\n", root);
        return;
    }
    char models[1100], why[512], p[1200];
    snprintf(models, sizeof models, "%s/models", root);
    mnn_setenv("TLENDER_MOCAP_MODELS", models);
    if (!nn_runtime_available(why, sizeof why)) {
        printf("  mocap-hands: %s: rede pulada\n", why);
        return;
    }
    snprintf(p, sizeof p, "%s/ref/hand_images.txt", root);
    int64_t fs = 0, mt = 0;
    if (!tl_file_info(p, &fs, &mt)) {
        printf("  mocap-hands: sem %s (rode tools/mocap_hands_ref.py): rede pulada\n", p);
        return;
    }
    const MocapModelInfo* mi = mocap_model_find("hand-mediapipe");
    CHECK(mi != NULL, "mãos: o modelo está no catálogo");
    if (!mi) return;
    if (!mocap_model_installed(mi)) {
        char dl[1100], err[512] = "";
        snprintf(dl, sizeof dl, "%s/downloads", root);
        double t0 = tl_time_seconds();
        bool ok = mocap_model_install(mi, dl, NULL, NULL, err, sizeof err);
        CHECK(ok, "mãos: instalar: %s", err);
        if (!ok) return;
        printf("    instalado %s em %.1f s (TFLite -> ONNX)\n", mi->id, tl_time_seconds() - t0);
    }
    mh_check_tflite(root, "hand_detector", "mp_hand_detector.onnx");
    mh_check_tflite(root, "hand_landmarks_detector", "mp_hand_landmarks.onnx");

    char names[16][64];
    int nimg = 0;
    FILE* f = tl_fopen(p, "rb");
    while (f && nimg < 16 && fgets(names[nimg], 64, f)) {
        char* e = names[nimg] + strlen(names[nimg]);
        while (e > names[nimg] && (e[-1] == '\n' || e[-1] == '\r')) *--e = 0;
        if (names[nimg][0]) nimg++;
    }
    if (f) fclose(f);

    for (int dev = 0; dev < 2; dev++) {
        char err[512] = "";
        MocapHandNn* nn = mocap_hand_nn_open(true, dev == 0 ? NN_DEVICE_AUTO : NN_DEVICE_CPU, err, sizeof err);
        CHECK(nn != NULL, "mãos: abrir a rede: %s", err);
        if (!nn) continue;
        double worst_med = 0, worst_max = 0, worst_world = 0, worst_right = 0, ms_sum = 0;
        int found = 0, expected = 0;
        for (int i = 0; i < nimg; i++) {
            MocapImage im;
            uint8_t* px = NULL;
            if (!mnn_load_image(root, names[i], &im, &px)) {
                CHECK(false, "mãos: imagem %s", names[i]);
                continue;
            }
            MhRefHand ref[4];
            int nref = mh_read_ref(root, names[i], ref, 4);
            expected += nref;
            MocapHandRoi rois[4];
            MocapHand2D hands[4];
            int nd = 0;
            double t0 = tl_time_seconds();
            for (int rep = 0; rep < (dev == 0 ? 6 : 3); rep++) { // the first run builds the graph
                if (rep == 1) t0 = tl_time_seconds();
                nd = mocap_hand_detect(nn, &im, rois, 2, err, sizeof err);
                if (nd > 0 && !mocap_hand_landmarks(nn, &im, NULL, rois, nd, hands, err, sizeof err)) nd = -1;
            }
            ms_sum += (tl_time_seconds() - t0) * 1000.0 / (dev == 0 ? 5 : 2);
            CHECK(nd >= 0, "mãos: %s: %s", names[i], err);
            for (int r = 0; r < nref && nd > 0; r++) {
                // the hand of the reference: the nearest wrist
                int best = -1;
                float bd = 1e30f;
                for (int k = 0; k < nd; k++) {
                    float d = hypotf(hands[k].lm[0][0] - ref[r].lm[0][0], hands[k].lm[0][1] - ref[r].lm[0][1]);
                    if (d < bd) bd = d, best = k;
                }
                if (best < 0) continue;
                found++;
                float size = 0, e[MH_POINTS], ew = 0;
                for (int k = 1; k < MH_POINTS; k++)
                    size = fmaxf(size, hypotf(ref[r].lm[k][0] - ref[r].lm[0][0], ref[r].lm[k][1] - ref[r].lm[0][1]));
                for (int k = 0; k < MH_POINTS; k++) {
                    e[k] = hypotf(hands[best].lm[k][0] - ref[r].lm[k][0], hands[best].lm[k][1] - ref[r].lm[k][1]);
                    float dw = 0;
                    for (int c = 0; c < 3; c++) dw += (hands[best].world[k][c] - ref[r].world[k][c]) * (hands[best].world[k][c] - ref[r].world[k][c]);
                    ew = fmaxf(ew, sqrtf(dw));
                }
                float mx = 0;
                for (int k = 0; k < MH_POINTS; k++) mx = fmaxf(mx, e[k]);
                qsort(e, MH_POINTS, sizeof(float), mnn_cmp_float);
                worst_med = fmax(worst_med, e[MH_POINTS / 2] / size), worst_max = fmax(worst_max, mx / size);
                worst_world = fmax(worst_world, ew);
                worst_right = fmax(worst_right, fabsf(hands[best].right - ref[r].right));
                if (dev == 0)
                    printf("    %-20s presença %.3f, direita %.3f (ref %.3f); pontos: mediana %.2f px, máx %.2f px (mão de %.0f px); 3D máx %.2f mm\n",
                           names[i], hands[best].presence, hands[best].right, ref[r].right, e[MH_POINTS / 2], mx, size, ew * 1000);
            }
            free(px);
        }
        printf("    %s: %d de %d mãos; pontos a mediana %.2f%% / máx %.2f%% do tamanho da mão; 3D máx %.2f mm; direita %.3f; %.1f ms por imagem (palma + pontos)\n",
               mocap_hand_nn_device(nn), found, expected, worst_med * 100, worst_max * 100, worst_world * 1000, worst_right, ms_sum / (nimg ? nimg : 1));
        CHECK(found == expected, "mãos (%s): %d de %d mãos achadas", mocap_hand_nn_device(nn), found, expected);
        // The network is LiteRT's to 1e-5 (above); the whole pipeline lands within a few percent of the hand's size of
        // MediaPipe's own task (its crop is not reproduced exactly: notas-dev/onda-mocap-2/mc8.md)
        CHECK(worst_med < 0.04 && worst_max < 0.08, "mãos (%s): pontos longe da referência (mediana %.3f, máx %.3f do tamanho)",
              mocap_hand_nn_device(nn), worst_med, worst_max);
        CHECK(worst_world < 0.035, "mãos (%s): 3D longe da referência (%.2f mm)", mocap_hand_nn_device(nn), worst_world * 1000);
        CHECK(worst_right < 0.05, "mãos (%s): lateralidade difere (%.3f)", mocap_hand_nn_device(nn), worst_right);
        mocap_hand_nn_close(nn);
    }

    // The real pipeline on the body images: the people (YOLOX), their 133 points (RTMW), each hand's crop from the body's
    // 21 points of the hand, the hand network on all crops at once
    char err[512] = "";
    MocapNn* body = mocap_nn_open(MOCAP_SET_LIVE, MOCAP_NN_BODY, NN_DEVICE_AUTO, err, sizeof err);
    MocapHandNn* hn = body ? mocap_hand_nn_open(false, NN_DEVICE_AUTO, err, sizeof err) : NULL;
    CHECK(body && hn, "mãos: abrir corpo + mãos: %s", err);
    char bnames[16][64];
    int nb = mnn_images(root, bnames), crops = 0, present = 0, agree_n = 0, big_n = 0, big_found = 0;
    double agree = 0, ms_crop = 0, ms_two = 0;
    for (int i = 0; body && hn && i < nb; i++) {
        MocapImage im;
        uint8_t* px = NULL;
        if (!mnn_load_image(root, bnames[i], &im, &px)) continue;
        MocapBox boxes[8];
        int np = mocap_nn_detect(body, &im, boxes, 8, err, sizeof err);
        MocapBody2D* people = np > 0 ? malloc(sizeof(MocapBody2D) * (size_t)np) : NULL;
        if (people && mocap_nn_body(body, &im, NULL, boxes, np, people, err, sizeof err)) {
            MocapHandRoi rois[16];
            int from[16][2], nr = 0;
            for (int q = 0; q < np && nr < 16; q++)
                for (int h = 0; h < 2 && nr < 16; h++)
                    if (mocap_hand_roi_from_body(&people[q], h, &rois[nr])) from[nr][0] = q, from[nr][1] = h, nr++;
            MocapHand2D hands[16];
            if (nr > 0 && mocap_hand_landmarks(hn, &im, NULL, rois, nr, hands, err, sizeof err)) {
                double t0 = tl_time_seconds();
                for (int rep = 0; rep < 5; rep++) mocap_hand_landmarks(hn, &im, NULL, rois, nr, hands, err, sizeof err);
                ms_crop += (tl_time_seconds() - t0) * 1000 / 5 / nr;
                t0 = tl_time_seconds();
                for (int rep = 0; rep < 5; rep++) mocap_hand_landmarks(hn, &im, NULL, rois, nr < 2 ? nr : 2, hands, err, sizeof err);
                ms_two += (tl_time_seconds() - t0) * 1000 / 5;
                mocap_hand_landmarks(hn, &im, NULL, rois, nr, hands, err, sizeof err);
                for (int r = 0; r < nr; r++) {
                    crops++;
                    // a hand big enough for its network (the crop >= 64 px) that the body sees well
                    const MocapBody2D* bb = &people[from[r][0]];
                    float mc = 0;
                    for (int k2 = 0; k2 < MH_POINTS; k2++) mc += bb->conf[(from[r][1] == MH_LEFT ? 91 : 112) + k2] / MH_POINTS;
                    bool big = rois[r].w >= 64 && mc >= 0.6f;
                    big_n += big, big_found += big && hands[r].presence >= 0.5f;
                    if (hands[r].presence < 0.5f) continue;
                    present++;
                    // against the body's own hand points (the confident ones): the same hand found
                    const MocapBody2D* b = &people[from[r][0]];
                    int first = from[r][1] == MH_LEFT ? 91 : 112;
                    float e[MH_POINTS], size = rois[r].w / 2.0f;
                    int ne = 0;
                    for (int k2 = 0; k2 < MH_POINTS; k2++)
                        if (b->conf[first + k2] >= 0.5f)
                            e[ne++] = hypotf(hands[r].lm[k2][0] - b->kp[first + k2][0], hands[r].lm[k2][1] - b->kp[first + k2][1]) / size;
                    if (ne >= 5) {
                        qsort(e, (size_t)ne, sizeof(float), mnn_cmp_float);
                        agree += e[ne / 2], agree_n++;
                    }
                }
            }
        }
        free(people);
        free(px);
    }
    printf("    corpo -> mãos (%s): %d recortes das mãos pelos pontos do corpo em %d imagens, %d com a mão achada (presença > 0,5);\n"
           "      dos recortes >= 64 px com os pontos do corpo confiáveis: %d de %d (os menores ficam com os pontos do corpo);\n"
           "      pontos da rede da mão a %.1f%% (mediana) do tamanho da mão dos pontos do corpo; %.2f ms por recorte em lote, %.2f ms para 2 mãos\n",
           mocap_hand_nn_device(hn), crops, nb, present, big_found, big_n, agree_n ? agree / agree_n * 100 : -1.0, nb ? ms_crop / nb : 0,
           nb ? ms_two / nb : 0);
    CHECK(big_n > 0 && big_found * 3 >= big_n * 2, "mãos: o recorte pelo corpo acha as mãos grandes (%d de %d)", big_found, big_n);
    mocap_hand_nn_close(hn);
    mocap_nn_close(body);
}

// --- The solver's own checks ---------------------------------------------------------------------------------------------

static uint32_t g_mh_rng = 12345;
static float mh_rand(void) {
    g_mh_rng ^= g_mh_rng << 13, g_mh_rng ^= g_mh_rng >> 17, g_mh_rng ^= g_mh_rng << 5;
    return (float)(g_mh_rng >> 8) / 16777216.0f;
}

// A random pose inside the limits, anatomical: the DIP follows the PIP (about 2/3, +-10 degrees: a DIP cannot bend on
// its own), the thumb bent enough for its twist to show
static void mh_random_pose(MhPose* p) {
    float ax[3] = { mh_rand() - 0.5f, mh_rand() - 0.5f, mh_rand() - 0.5f }, l = sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
    for (int k = 0; k < 3; k++) ax[k] /= l > 1e-6f ? l : 1;
    mh_quat_from_axis_angle(ax, 3.0f * mh_rand(), p->rot);
    p->wrist[0] = mh_rand() - 0.5f, p->wrist[1] = mh_rand() - 0.5f, p->wrist[2] = 1 + mh_rand() * 0.5f;
    for (int a = 0; a < MH_ANGLES; a++) {
        float lo, hi;
        mh_angle_limits(a, &lo, &hi);
        p->a[a] = lo + (hi - lo) * (0.1f + 0.8f * mh_rand());
    }
    if (p->a[MHA_THUMB_MCP_FLEX] < 0.4f) p->a[MHA_THUMB_MCP_FLEX] = 0.4f;
    for (int f = 1; f < 5; f++) {
        float* g = p->a + MHA_FINGER0 + 4 * (f - 1);
        g[MHA_DIP_FLEX] = 0.67f * g[MHA_PIP_FLEX] + 0.35f * (mh_rand() - 0.5f);
    }
}

static void test_mocap_hands_solver(void) {
    MhHandModel m;
    mh_model_default(&m, 0.18f);
    CHECK(fabsf(m.hand_length - 0.18f) < 1e-5f, "mãos: comprimento do modelo padrão (%.4f)", m.hand_length);
    CHECK(strcmp(mh_bone_name(MH_LEFT, 0), "LeftThumbProximal") == 0 && strcmp(mh_bone_name(MH_RIGHT, 14), "RightLittleDistal") == 0,
          "mãos: nomes dos ossos (%s, %s)", mh_bone_name(MH_LEFT, 0), mh_bone_name(MH_RIGHT, 14));
    // forward and back: the angles read from the points are the pose's; the frame read from the points is its rotation
    double worst_a = 0, worst_r = 0, worst_mirror = 0;
    for (int it = 0; it < 200; it++) {
        int hand = it & 1;
        MhPose p, q;
        mh_random_pose(&p);
        float pts[MH_POINTS][3], rot[4];
        mh_pose_points(&m, hand, &p, pts, NULL);
        mh_frame_from_points(hand, pts, rot);
        worst_r = fmax(worst_r, mh_quat_angle(rot, p.rot));
        mh_pose_from_points(&m, hand, pts, &q);
        for (int a = 0; a < MH_ANGLES; a++) worst_a = fmax(worst_a, fabsf(q.a[a] - p.a[a]));
        // the two hands are mirror images: the left's points mirrored through the hand's XZ plane are the right's
        if (hand == MH_LEFT) {
            float pr[MH_POINTS][3], cq[4];
            mh_pose_points(&m, MH_RIGHT, &p, pr, NULL);
            cq[0] = p.rot[0], cq[1] = -p.rot[1], cq[2] = -p.rot[2], cq[3] = -p.rot[3];
            for (int j = 0; j < MH_POINTS; j++) {
                float dl[3], dr[3], ll[3], lr[3];
                for (int k = 0; k < 3; k++) dl[k] = pts[j][k] - p.wrist[k], dr[k] = pr[j][k] - p.wrist[k];
                mh_quat_rotate(cq, dl, ll), mh_quat_rotate(cq, dr, lr);
                worst_mirror = fmax(worst_mirror, fabs(ll[0] - lr[0]) + fabs(ll[1] + lr[1]) + fabs(ll[2] - lr[2]));
            }
        }
    }
    printf("    cinemática ida e volta: ângulos %.2e rad, quadro da mão %.2e rad, espelho %.2e m\n", worst_a, worst_r, worst_mirror);
    CHECK(worst_a < 2e-3 && worst_r < 1e-3, "mãos: ida e volta dos ângulos (%.2e) e do quadro (%.2e)", worst_a, worst_r);
    CHECK(worst_mirror < 1e-5, "mãos: as duas mãos espelhadas (%.2e)", worst_mirror);

    // the solver from perfect pixels in 4 cameras, starting from a rest hand near it
    MhsTake k;
    CHECK(mhs_generate(&k, 30, 7), "mãos: banco gerado");
    double worst_mm = 0, worst_deg = 0, ms = 0, mean_mm = 0, mean_deg = 0;
    for (int it = 0; it < 40; it++) {
        int hand = it & 1;
        MhPose p;
        mh_random_pose(&p);
        p.wrist[0] = 0.25f * (mh_rand() - 0.5f), p.wrist[1] = -0.4f, p.wrist[2] = 1.2f;
        float pts[MH_POINTS][3];
        mh_pose_points(&m, hand, &p, pts, NULL);
        MhObs o;
        memset(&o, 0, sizeof o);
        o.views = 4;
        for (int v = 0; v < 4; v++) {
            o.view[v].cam = &k.cam[v];
            for (int j = 0; j < MH_POINTS; j++) o.view[v].conf[j] = mh_cam_project(&k.cam[v], pts[j], o.view[v].pt[j]) ? 1.0f : 0.0f;
        }
        MhPose s;
        double t0 = tl_time_seconds();
        bool ok = mh_initial_pose(&m, hand, &o, 0.2f, &s);
        MhSolveOpts so;
        mh_solve_defaults(&so);
        so.iterations = 30;
        if (ok) mh_solve(&m, hand, &o, NULL, &so, &s, NULL);
        ms += (tl_time_seconds() - t0) * 1000;
        float sp[MH_POINTS][3], ls[MH_BONES][4], lt[MH_BONES][4];
        mh_pose_points(&m, hand, &s, sp, NULL);
        mh_pose_local(&m, hand, &s, ls), mh_pose_local(&m, hand, &p, lt);
        for (int j = 0; j < MH_POINTS; j++) {
            float d = sqrtf((sp[j][0] - pts[j][0]) * (sp[j][0] - pts[j][0]) + (sp[j][1] - pts[j][1]) * (sp[j][1] - pts[j][1]) +
                            (sp[j][2] - pts[j][2]) * (sp[j][2] - pts[j][2]));
            worst_mm = fmax(worst_mm, d * 1000), mean_mm += d * 1000 / (40 * MH_POINTS);
        }
        for (int b = 0; b < MH_BONES; b++) {
            double a = mh_quat_angle(ls[b], lt[b]) * 57.2958;
            worst_deg = fmax(worst_deg, a), mean_deg += a / (40 * MH_BONES);
        }
    }
    // (the DIP-PIP coupling prior pulls a DIP that is off the 2/3 a little: the price of holding unseen fingertips)
    printf("    solver, pixels perfeitos em 4 câmeras: juntas %.3f mm (pior %.3f), ossos %.3f graus (pior %.3f), %.2f ms por mão\n",
           mean_mm, worst_mm, mean_deg, worst_deg, ms / 40);
    CHECK(mean_mm < 0.3 && mean_deg < 2.0 && worst_mm < 1.5 && worst_deg < 8.0, "mãos: solver com dados perfeitos (%.3f / %.3f mm, %.3f / %.3f graus)",
          mean_mm, worst_mm, mean_deg, worst_deg);
    // triangulation and calibration from perfect points
    float X[3], e = 0;
    MhObs o;
    memset(&o, 0, sizeof o);
    o.views = 4;
    float P[3] = { -0.2f, -0.45f, 1.21f };
    for (int v = 0; v < 4; v++) o.view[v].cam = &k.cam[v], o.view[v].conf[0] = 1, mh_cam_project(&k.cam[v], P, o.view[v].pt[0]);
    o.view[2].pt[0][0] += 40; // one view far off: dropped
    int used = mh_triangulate(&o, 0, 0.2f, X, &e);
    float d = sqrtf((X[0] - P[0]) * (X[0] - P[0]) + (X[1] - P[1]) * (X[1] - P[1]) + (X[2] - P[2]) * (X[2] - P[2]));
    CHECK(used == 3 && d < 1e-4f, "mãos: triangulação sem a vista errada (%d vistas, %.2e m)", used, d);
    MhHandModel cal = m;
    mh_model_default(&cal, 0.2f);
    int used_frames = mh_model_calibrate(&cal, MH_RIGHT, (const float(*)[MH_POINTS][3])k.pts[MH_RIGHT], NULL, k.frames, 0);
    double wl = 0, wb = 0;
    for (int f = 0; f < 5; f++)
        for (int i = 0; i < 3; i++) {
            wl = fmax(wl, fabsf(cal.len[f][i] - k.model[MH_RIGHT].len[f][i]));
            wb = fmax(wb, fabsf(cal.base[f][i] - k.model[MH_RIGHT].base[f][i]));
        }
    printf("    calibração da mão (pontos perfeitos, %d quadros): ossos %.3f mm, bases %.3f mm\n", used_frames, wl * 1000, wb * 1000);
    CHECK(wl < 2e-4 && wb < 2e-4, "mãos: calibração recupera a mão do ator (%.2e, %.2e)", wl, wb);
    // the bench's own truth: the pinch closes, the ball and the chest touch
    int pinch = 0, hold = 0, chest = 0;
    for (int f = 0; f < k.frames; f++) {
        for (int h = 0; h < 2; h++) {
            if (k.gesture[h][f] == MHS_G_PINCH) pinch += (k.contact[h][f] & MH_C_PINCH) != 0;
            if (k.gesture[h][f] == MHS_G_HOLD) hold += ((k.contact[h][f] & 31) == 31);
            if (k.gesture[h][f] == MHS_G_PALM_BODY) chest += (k.contact[h][f] & MH_C_PALM) != 0;
        }
    }
    printf("    banco: %d quadros a %.0f Hz; pinça fechada em %d quadros, bola com as 5 pontas em %d, palma no peito em %d\n",
           k.frames, k.rate, pinch, hold, chest);
    CHECK(pinch > 30 && hold > 30 && chest > 30, "mãos: os contatos da verdade (%d, %d, %d)", pinch, hold, chest);
    mhs_free(&k);
}

// --- The bench: the configurations and the table ---------------------------------------------------------------------------

typedef struct MhCfg {
    const char* name;
    int cams[4], ncams;
    bool body_only;
} MhCfg;

typedef struct MhColCtx {
    const MhsTake* k;
} MhColCtx;
static int mh_cols_fn(void* user, int frame, MhCollider* out, int cap) {
    return mhs_colliders(((MhColCtx*)user)->k, frame, out, cap);
}

static void mh_print_row(const char* label, const MhsMetrics* m, bool contacts) {
    if (m->frames <= 0) {
        printf("    %-15s %6s  (sem 3D: só pontos 2D numa câmera)\n", label, "-");
        return;
    }
    printf("    %-15s %6.1f %7.1f %7.1f %6.1f %6.2f %7.1f %6.1f", label, m->joint_mm, m->tip_mm, m->world_mm, m->rot_deg,
           m->jitter_deg, m->hidden_mm, m->hidden_jump_deg);
    if (contacts)
        printf("   %4.0f/%-3.0f %4.0f/%-3.0f %6.1f", m->contact_precision * 100, m->contact_recall * 100, m->pinch_precision * 100,
               m->pinch_recall * 100, m->pinch_gap_mm);
    else
        printf("   %8s %8s %6.1f", "-", "-", m->pinch_gap_mm);
    printf(" %6.2f\n", m->ms);
}

// The plain result of a frame: points triangulated (2+ cameras) or the network's 3D at the body's wrist (one), the
// angles read from them; what is missing keeps the previous frame
static void mh_naive(const MhHandModel* m, int hand, const MhObs* o, const MhHandResult* prev, MhHandResult* out) {
    double t0 = tl_time_seconds();
    float pts[MH_POINTS][3];
    bool have = prev != NULL;
    if (have) memcpy(pts, prev->pts, sizeof pts);
    else memset(pts, 0, sizeof pts);
    int got = 0;
    if (o->views >= 2) {
        for (int j = 0; j < MH_POINTS; j++) {
            float X[3], e;
            if (mh_triangulate(o, j, 0.2f, X, &e) >= 2) memcpy(pts[j], X, sizeof X), got++;
        }
    } else if (o->has_local3d && o->has_wrist) {
        const MhCam* c = o->view[o->local3d_view].cam;
        for (int j = 0; j < MH_POINTS; j++) {
            float d[3] = { o->local3d[j][0] - o->local3d[0][0], o->local3d[j][1] - o->local3d[0][1], o->local3d[j][2] - o->local3d[0][2] };
            for (int r = 0; r < 3; r++) pts[j][r] = o->wrist[r] + c->R[r] * d[0] + c->R[3 + r] * d[1] + c->R[6 + r] * d[2];
        }
        got = MH_POINTS;
    }
    memset(out, 0, sizeof *out);
    if (got == 0 && prev) {
        *out = *prev;
    } else {
        memcpy(out->pts, pts, sizeof pts);
        mh_pose_from_points(m, hand, pts, &out->pose);
        mh_pose_local(m, hand, &out->pose, out->local);
    }
    out->solve_ms = (float)((tl_time_seconds() - t0) * 1000);
}

static void mh_bench(bool verbose) {
    MhsTake k;
    if (!mhs_generate(&k, 30, 2026)) {
        CHECK(false, "mãos: banco");
        return;
    }
    float vis[2][MHS_MAX_CAMS];
    mhs_visibility(&k, MH_LEFT, vis[0]), mhs_visibility(&k, MH_RIGHT, vis[1]);
    printf("    banco: %.1f s a %.0f Hz, 2 mãos; pontos visíveis por câmera (esq/dir):", k.frames / k.rate, k.rate);
    for (int c = 0; c < k.cams; c++) printf(" %s %.0f/%.0f%%", c < 4 ? (const char*[]){ "cam0", "cam1", "cam2", "cam3" }[c] : "webcam", vis[0][c] * 100, vis[1][c] * 100);
    printf("\n");
    static const MhCfg cfgs[] = {
        { "webcam perto (1 câmera, rede da mão)", { 4 }, 1, false },
        { "1 câmera do corpo (1080p, rede da mão no recorte)", { 0 }, 1, false },
        { "1 câmera do corpo, só os pontos do corpo (RTMW, sem recorte)", { 0 }, 1, true },
        { "2 câmeras do corpo", { 0, 1 }, 2, false },
        { "4 câmeras do corpo", { 0, 1, 2, 3 }, 4, false },
    };
    MhsMetrics best_off = { 0 }, web_off = { 0 };
    MhsMetrics keep[5][3];
    int n = k.frames;
    MhObs* obs = malloc(sizeof(MhObs) * (size_t)n);
    MhHandResult* res = malloc(sizeof(MhHandResult) * (size_t)n);
    float(*cpts)[MH_POINTS][3] = malloc(sizeof(float[MH_POINTS][3]) * (size_t)n);
    float(*cw)[MH_POINTS] = malloc(sizeof(float[MH_POINTS]) * (size_t)n);
    if (!obs || !res || !cpts || !cw) {
        free(obs), free(res), free(cpts), free(cw);
        mhs_free(&k);
        return;
    }
    MhColCtx cc = { &k };
    for (int ci = 0; ci < (int)(sizeof cfgs / sizeof cfgs[0]); ci++) {
        const MhCfg* cfg = &cfgs[ci];
        MhsNoise nz;
        if (cfg->body_only) mhs_noise_body(&nz);
        else mhs_noise_crop(&nz);
        MhsMetrics mm[3][2];
        for (int hand = 0; hand < 2; hand++) {
            MhsObsState st = { 0 };
            st.rng = 1000u + 17u * (uint32_t)ci + (uint32_t)hand;
            for (int f = 0; f < n; f++) mhs_observe(&k, f, hand, cfg->cams, cfg->ncams, &nz, &st, &obs[f]);
            // the actor's hand: measured from the take (several cameras: the triangulated frames; one: the network's
            // 3D), scaled to the profile's hand length (here the truth's, 2% off)
            MhHandModel model;
            float profile = k.model[hand].hand_length * 1.02f;
            mh_model_default(&model, profile);
            int cal = 0;
            for (int f = 0; f < n; f++) {
                int ok = 0;
                for (int j = 0; j < MH_POINTS; j++) {
                    float e = 0;
                    cw[cal][j] = 0;
                    if (cfg->ncams >= 2) // a point seen (not guessed) by 2+ cameras that agree
                        cw[cal][j] = mh_triangulate(&obs[f], j, 0.5f * nz.conf_seen + 0.5f * nz.conf_hidden + 0.01f, cpts[cal][j], &e) >= 2 &&
                                             e < 0.03f * 1900 * k.model[hand].hand_length / 3.2f ? 1.0f : 0.0f;
                    else if (obs[f].has_local3d)
                        memcpy(cpts[cal][j], obs[f].local3d[j], sizeof(float) * 3), cw[cal][j] = 1;
                    ok += cw[cal][j] > 0;
                }
                if (ok >= 6) cal++;
            }
            int used = cal >= 10 ? mh_model_calibrate(&model, hand, (const float(*)[MH_POINTS][3])cpts, (const float(*)[MH_POINTS])cw, cal,
                                                       cfg->ncams >= 2 ? 0 : profile)
                                 : 0;
            if (getenv("MH_ORACLE")) model = k.model[hand]; // (a probe: the true hand)
            if (verbose && hand == MH_RIGHT)
                printf("    [%s] mão do ator medida em %d quadros: comprimento %.1f mm (verdade %.1f)\n", cfg->name, used,
                       model.hand_length * 1000, k.model[hand].hand_length * 1000);
            // 1. the plain result
            double ms = 0;
            for (int f = 0; f < n; f++) {
                mh_naive(&model, hand, &obs[f], f ? &res[f - 1] : NULL, &res[f]);
                ms += res[f].solve_ms;
            }
            mhs_metrics(&k, hand, res, ms / n, &mm[0][hand]);
            // 2. live
            MhTrackOpts to;
            mh_track_defaults(&to);
            if (getenv("MH_MC")) to.min_cutoff_hz = (float)atof(getenv("MH_MC")); // (probes of the filter)
            if (getenv("MH_BETA")) to.beta = (float)atof(getenv("MH_BETA"));
            if (getenv("MH_COUPLING")) to.solve.w_coupling = (float)atof(getenv("MH_COUPLING"));
            MhTracker* tr = mh_tracker_new(&model, hand, &to);
            ms = 0;
            for (int f = 0; f < n; f++) {
                MhCollider cols[4];
                int nc = mhs_colliders(&k, f, cols, 4);
                mh_tracker_step(tr, k.t[f], &obs[f], cols, nc, &res[f]);
                ms += res[f].solve_ms;
            }
            mh_tracker_free(tr);
            mhs_metrics(&k, hand, res, ms / n, &mm[1][hand]);
            // 3. offline (high quality)
            double t0 = tl_time_seconds();
            mh_track_offline(&model, hand, &to, k.t, obs, n, mh_cols_fn, &cc, res);
            mhs_metrics(&k, hand, res, (tl_time_seconds() - t0) * 1000 / n, &mm[2][hand]);
        }
        printf("\n  %s\n", cfg->name);
        printf("    %-15s %6s %7s %7s %6s %6s %7s %6s   %8s %8s %6s %6s\n", "", "juntas", "pontas", "mundo", "ossos", "tremor",
               "escond.", "salto", "contato", "pinça", "folga", "ms");
        printf("    %-15s %6s %7s %7s %6s %6s %7s %6s   %8s %8s %6s %6s\n", "", "mm", "mm", "mm", "graus", "g/quad", "mm", "g/quad",
               "P/R %", "P/R %", "mm", "quadro");
        const char* labels[3] = { "ingênuo", "ao vivo", "alta qualidade" };
        for (int r = 0; r < 3; r++) {
            mhs_metrics_merge(&mm[r][0], &mm[r][1], &keep[ci][r]);
            if (r == 0 && cfg->body_only) keep[ci][0].frames = 0;
            mh_print_row(labels[r], &keep[ci][r], r > 0);
        }
        printf("    (a verdade: %.2f graus por quadro em média, maior salto %.1f; o tremor é a mudança a mais por quadro)\n",
               keep[ci][2].jitter_truth_deg, keep[ci][2].hidden_jump_truth_deg);
        if (ci == 4) best_off = keep[ci][2];
        if (ci == 0) web_off = keep[ci][2];
    }
    // by gesture (high quality): 4 cameras and the webcam
    printf("\n  por gesto (alta qualidade): juntas mm / ossos graus\n    %-16s %18s %18s\n", "", "4 câmeras", "webcam");
    for (int g = 0; g < MHS_G_N; g++)
        printf("    %-16s %9.1f / %-6.1f %9.1f / %-6.1f\n", mhs_gesture_name(g), best_off.gesture_mm[g], best_off.gesture_deg[g],
               web_off.gesture_mm[g], web_off.gesture_deg[g]);
    // what the bench must show (the plan's "ready": better than the plain way, stable, no jumps, contacts found)
    for (int ci = 0; ci < 5; ci++) {
        const MhsMetrics *nv = &keep[ci][0], *lv = &keep[ci][1], *hq = &keep[ci][2];
        CHECK(cfgs[ci].body_only || hq->joint_mm < nv->joint_mm, "mãos [%s]: alta qualidade (%.1f mm) não melhora o ingênuo (%.1f mm)",
              cfgs[ci].name, hq->joint_mm, nv->joint_mm);
        CHECK(cfgs[ci].body_only || lv->jitter_deg < nv->jitter_deg, "mãos [%s]: ao vivo treme mais (%.2f) que o ingênuo (%.2f)", cfgs[ci].name,
              lv->jitter_deg, nv->jitter_deg);
        CHECK(hq->hidden_jump_deg < hq->hidden_jump_truth_deg + 3.0, "mãos [%s]: salto na mão escondida (%.1f graus, verdade %.1f)",
              cfgs[ci].name, hq->hidden_jump_deg, hq->hidden_jump_truth_deg);
    }
    CHECK(keep[4][2].joint_mm < 12.0 && keep[4][2].rot_deg < 12.0, "mãos: 4 câmeras, alta qualidade (%.1f mm, %.1f graus)", keep[4][2].joint_mm,
          keep[4][2].rot_deg);
    CHECK(keep[4][2].pinch_recall > 0.8 && keep[4][2].contact_recall > 0.6, "mãos: contatos com 4 câmeras (pinça %.2f, contato %.2f)",
          keep[4][2].pinch_recall, keep[4][2].contact_recall);
    CHECK(keep[1][1].ms < 5.0, "mãos: ao vivo cabe no quadro (%.2f ms por mão)", keep[1][1].ms);
    free(obs), free(res), free(cpts), free(cw);
    mhs_free(&k);
}

static void test_mocap_hands_bench_only(void) { mh_bench(true); }

static void test_mocap_hands_all(void) {
    test_mocap_hands_solver();
    mh_bench(true);
    test_mocap_hands_nn();
}

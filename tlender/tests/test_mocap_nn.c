// The mocap's networks (MC3): the downloader/installer (mocap_models.c), the TFLite -> ONNX converter
// (tflite_onnx.c) and the 2D networks (mocap_nn.c) against the Python references of tools/mocap_nn_ref.py (made by
// tools/fetch_mocap_models.ps1 into external/mocap; without that folder the part is skipped).
//   tlender_tests mocap-nn          the checks
//   tlender_tests bench-mocap-nn    ms per 1080p frame (GPU and CPU, live and high quality)
#include "mocap_models.h"
#include "mocap_nn.h"
#include "tflite_onnx.h"

static bool mnn_root(char* out, size_t cap) {
    const char* env = getenv("TLENDER_MOCAP_TESTDATA");
    if (env && env[0]) snprintf(out, cap, "%s", env);
    else snprintf(out, cap, "%s/external/mocap", TLENDER_SOURCE_DIR);
    char p[1200];
    snprintf(p, sizeof p, "%s/ref/images.txt", out);
    int64_t size = 0, mtime = 0;
    return tl_file_info(p, &size, &mtime);
}

static void mnn_setenv(const char* k, const char* v) {
#ifdef _WIN32
    _putenv_s(k, v);
#else
    setenv(k, v, 1);
#endif
}

static uint8_t* mnn_read(const char* path, size_t* n) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* b = malloc(len > 0 ? (size_t)len : 1);
    if (b && fread(b, 1, (size_t)len, f) != (size_t)len) free(b), b = NULL;
    fclose(f);
    *n = b ? (size_t)len : 0;
    return b;
}

static int mnn_images(const char* root, char names[16][64]) {
    char p[1200];
    snprintf(p, sizeof p, "%s/ref/images.txt", root);
    FILE* f = tl_fopen(p, "rb");
    int n = 0;
    while (f && n < 16 && fgets(names[n], 64, f)) {
        char* e = names[n] + strlen(names[n]);
        while (e > names[n] && (e[-1] == '\n' || e[-1] == '\r')) *--e = 0;
        if (names[n][0]) n++;
    }
    if (f) fclose(f);
    return n;
}

static bool mnn_load_image(const char* root, const char* name, MocapImage* im, uint8_t** px) {
    char p[1200], err[256];
    snprintf(p, sizeof p, "%s/ref/%s.png", root, name);
    int w = 0, h = 0;
    *px = png_read_rgba(p, &w, &h, err, sizeof err);
    if (!*px) return false;
    im->px = *px, im->w = w, im->h = h, im->stride = w * 4, im->channels = 4;
    return true;
}

static int mnn_cmp_float(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

// The installer: size and SHA-256 checked, a wrong file refused, the models installed from external/mocap/downloads
static void test_mocap_models_install(const char* root) {
    char dl[1100];
    snprintf(dl, sizeof dl, "%s/downloads", root);
    for (int i = 0; i < mocap_model_count(); i++) {
        const MocapModelInfo* m = mocap_model_at(i);
        // (the key's matting: tlender_tests key; the key's PBR maps come from external/pbr and are installed and
        // checked by tlender_tests key-pbr, not from external/mocap/downloads)
        if (m->kind == MOCAP_MODEL_RUNTIME || m->kind == MOCAP_MODEL_MATTE || m->kind == MOCAP_MODEL_PBR) continue;
        if (mocap_model_installed(m)) continue;
        char err[512] = "";
        double t0 = tl_time_seconds();
        bool ok = mocap_model_install(m, dl, NULL, NULL, err, sizeof err);
        CHECK(ok, "mocap: instalar %s: %s", m->id, err);
        printf("    instalado %s em %.1f s\n", m->id, tl_time_seconds() - t0);
    }
    // a file of the right name with other bytes is refused (and nothing installed)
    char bad[1100], p[1200];
    snprintf(bad, sizeof bad, "%s/bad_download", root);
    tl_make_dirs(bad);
    const MocapModelInfo* face = mocap_model_find("face-mediapipe");
    snprintf(p, sizeof p, "%s/face_landmarker.task", bad);
    FILE* f = tl_fopen(p, "wb");
    if (f) {
        static uint8_t junk[4096];
        for (uint64_t k = 0; k < face->size; k += sizeof junk) fwrite(junk, 1, face->size - k < sizeof junk ? (size_t)(face->size - k) : sizeof junk, f);
        fclose(f);
    }
    char saved[1200];
    char models[1100];
    mocap_models_dir(models, sizeof models);
    snprintf(saved, sizeof saved, "%s/bad_models", root);
    mnn_setenv("TLENDER_MOCAP_MODELS", saved);
    char err[512] = "";
    bool ok = mocap_model_install(face, bad, NULL, NULL, err, sizeof err);
    CHECK(!ok && strstr(err, "SHA-256") && !mocap_model_installed(face), "mocap: arquivo errado recusado (%s)", err);
    mnn_setenv("TLENDER_MOCAP_MODELS", models);
    tl_remove_file(p);
    CHECK(mocap_models_ready(MOCAP_SET_LIVE) && mocap_models_ready(MOCAP_SET_HIGH), "mocap: os dois conjuntos instalados");
    // the sets: the PC has no runtime entry; the light set has the tiny detector and RTMW-m
    const MocapModelInfo* set[8];
    int n = mocap_model_set(MOCAP_SET_LIVE, set, 8);
    // (+ MC8's hands and MC6's body 3D, the full pose landmarks)
    CHECK(n == 5 && strcmp(set[0]->id, "det-yolox-tiny") == 0 && strcmp(set[1]->id, "body-rtmw-m") == 0 &&
          strcmp(set[3]->id, "hand-mediapipe") == 0 && strcmp(set[4]->id, "pose3d-full") == 0,
          "mocap: conjunto ao vivo (%d)", n);
}

// The converted TFLite models against LiteRT (batch of 2 in one run)
static void test_mocap_tflite(const char* root) {
    const char* models[3] = { "face_detector", "face_landmarks_detector", "face_blendshapes" };
    const char* files[3] = { "mp_face_detector.onnx", "mp_face_landmarks.onnx", "mp_face_blendshapes.onnx" };
    const MocapModelInfo* face = mocap_model_find("face-mediapipe");
    for (int m = 0; m < 3; m++) {
        char p[1200], err[512] = "";
        snprintf(p, sizeof p, "%s/ref/tfl_%s.bin", root, models[m]);
        size_t n = 0;
        uint8_t* b = mnn_read(p, &n);
        int32_t hdr[3] = { 0 };
        if (b && n > 16) memcpy(hdr, b + 4, 12);
        if (!b || memcmp(b, "TLMT", 4) != 0 || hdr[0] != 2 || hdr[2] < 1 || hdr[2] > 4) {
            CHECK(false, "mocap: referência %s", p);
            free(b);
            continue;
        }
        int batch = hdr[0], inc = hdr[1], nout = hdr[2];
        int32_t oc[4];
        memcpy(oc, b + 16, 4 * (size_t)nout);
        const float* in = (const float*)(b + 16 + 4 * nout);
        const float* ref = in + (size_t)batch * inc;
        mocap_model_path(face, files[m], p, sizeof p);
        NnSession* s = nn_open_file(p, NN_DEVICE_CPU, 0, err, sizeof err);
        CHECK(s != NULL, "mocap: abrir %s: %s", files[m], err);
        if (!s) {
            free(b);
            continue;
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
        CHECK(ok, "mocap: rodar %s: %s", files[m], err);
        double worst = 0;
        for (int k = 0; ok && k < nout; k++) {
            CHECK(o[k].count == (size_t)batch * oc[k], "mocap: %s saída %d com %zu valores (esperado %d)", models[m], k,
                  o[k].count, batch * oc[k]);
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
        printf("    TFLite -> ONNX %s: diferença máxima %.2e (relativa à escala), lote de %d\n", models[m], worst, batch);
        CHECK(ok && worst < 1e-4, "mocap: %s convertido difere do LiteRT (%.2e)", models[m], worst);
        nn_close(s);
        free(b);
    }
}

typedef struct MnnBodyRef {
    float box[5];
    float kp[MOCAP_BODY_POINTS][2];
    float conf[MOCAP_BODY_POINTS];
} MnnBodyRef;

typedef struct MnnBody3Ref {
    float box[5];
    float kp[MOCAP_BODY_POINTS][2];
    float conf[MOCAP_BODY_POINTS];
    float z[MOCAP_BODY_POINTS];
} MnnBody3Ref;

// RTMW3D-L against the Python decode (ref/body3d_<image>.bin; none: skipped): the same crops, the 2D and the depths
static void test_mocap_body3d(const char* root, char names[16][64], int nimg) {
    char err[512] = "", p[1200];
    snprintf(p, sizeof p, "%s/ref/body3d_%s.bin", root, nimg ? names[0] : "");
    size_t n0 = 0;
    uint8_t* probe = nimg ? mnn_read(p, &n0) : NULL;
    if (!probe) {
        printf("    RTMW3D: sem referência (tools/mocap_nn_ref.py <external/mocap> body3d): pulado\n");
        return;
    }
    free(probe);
    MocapNn* m = mocap_nn_open(MOCAP_SET_HIGH, MOCAP_NN_BODY3D, NN_DEVICE_AUTO, err, sizeof err);
    CHECK(m != NULL, "mocap: abrir o RTMW3D: %s", err);
    if (!m) return;
    CHECK(mocap_nn_has_body3d(m), "mocap: o RTMW3D não ficou aberto");
    float* errs = malloc(sizeof(float) * 64 * MOCAP_BODY_POINTS * 16);
    float* zerrs = malloc(sizeof(float) * 64 * MOCAP_BODY_POINTS * 16);
    int ne = 0, nz = 0;
    double conf_diff = 0, zmean = 0;
    int nconf = 0;
    float zmin = 1e9f, zmax = -1e9f;
    for (int i = 0; i < nimg; i++) {
        snprintf(p, sizeof p, "%s/ref/body3d_%s.bin", root, names[i]);
        size_t n = 0;
        uint8_t* b = mnn_read(p, &n);
        int32_t cnt = -1;
        if (b && n >= 8 && memcmp(b, "TLM3", 4) == 0) memcpy(&cnt, b + 4, 4);
        if (cnt < 0 || n != 8 + (size_t)cnt * sizeof(MnnBody3Ref)) {
            CHECK(false, "mocap: referência %s", p);
            free(b);
            continue;
        }
        const MnnBody3Ref* ref = (const MnnBody3Ref*)(b + 8);
        MocapImage im;
        uint8_t* px = NULL;
        if (!mnn_load_image(root, names[i], &im, &px)) {
            CHECK(false, "mocap: imagem %s", names[i]);
            free(b);
            continue;
        }
        MocapBox rb[64];
        int nb = cnt < 64 ? cnt : 64;
        for (int r = 0; r < nb; r++) rb[r] = (MocapBox){ ref[r].box[0], ref[r].box[1], ref[r].box[2], ref[r].box[3], ref[r].box[4] };
        MocapBody3D* out = malloc(sizeof(MocapBody3D) * (size_t)(nb ? nb : 1));
        bool ok = out && mocap_nn_body3d(m, &im, NULL, rb, nb, out, err, sizeof err);
        CHECK(ok, "mocap: RTMW3D em %s: %s", names[i], err);
        for (int r = 0; ok && r < nb; r++)
            for (int k = 0; k < MOCAP_BODY_POINTS; k++) {
                conf_diff += fabs(out[r].conf[k] - ref[r].conf[k]), nconf++;
                if (ref[r].conf[k] < 0.3f || ne >= 64 * MOCAP_BODY_POINTS * 16) continue;
                errs[ne++] = hypotf(out[r].kp[k][0] - ref[r].kp[k][0], out[r].kp[k][1] - ref[r].kp[k][1]);
                zerrs[nz++] = fabsf(out[r].z[k] - ref[r].z[k]);
                zmean += out[r].z[k];
                if (out[r].z[k] < zmin) zmin = out[r].z[k];
                if (out[r].z[k] > zmax) zmax = out[r].z[k];
            }
        free(out);
        free(px);
        free(b);
    }
    qsort(errs, (size_t)ne, sizeof(float), mnn_cmp_float);
    qsort(zerrs, (size_t)nz, sizeof(float), mnn_cmp_float);
    float med = ne ? errs[ne / 2] : 0, p95 = ne ? errs[(int)(ne * 0.95)] : 0, mx = ne ? errs[ne - 1] : 0;
    float zmed = nz ? zerrs[nz / 2] : 0, zp95 = nz ? zerrs[(int)(nz * 0.95)] : 0, zmx = nz ? zerrs[nz - 1] : 0;
    printf("    RTMW3D-L (%s): %d pontos confiáveis, 2D x referência: mediana %.2f px, p95 %.2f, máx %.1f; profundidade: mediana "
           "%.4f m, p95 %.4f, máx %.3f (valores %.2f..%.2f, média %.2f); confiança %.4f de diferença média\n",
           mocap_nn_device(m), ne, med, p95, mx, zmed, zp95, zmx, zmin, zmax, nz ? zmean / nz : 0.0, nconf ? conf_diff / nconf : 0.0);
    CHECK(ne > 500, "mocap: RTMW3D: poucos pontos comparados (%d)", ne);
    CHECK(med < 0.25f && p95 < 1.0f && mx < 5.0f, "mocap: RTMW3D 2D longe da referência (mediana %.2f, p95 %.2f, máx %.1f px)", med, p95, mx);
    CHECK(zmed < 0.004f && zp95 < 0.01f && zmx < 0.05f, "mocap: RTMW3D profundidade longe da referência (mediana %.4f, p95 %.4f, máx %.3f m)",
          zmed, zp95, zmx);
    CHECK(nconf && conf_diff / nconf < 0.01, "mocap: confiança do RTMW3D difere (%.4f)", conf_diff / (nconf ? nconf : 1));
    CHECK(zmax - zmin > 0.1f && zmax - zmin < 4.0f, "mocap: RTMW3D: profundidades sem sentido (%.2f..%.2f m)", zmin, zmax);
    free(errs), free(zerrs);
    mocap_nn_close(m);
}

static void test_mocap_body_set(const char* root, int set, const char* set_name, char names[16][64], int nimg) {
    char err[512] = "";
    MocapNn* m = mocap_nn_open(set, MOCAP_NN_BODY, NN_DEVICE_AUTO, err, sizeof err);
    CHECK(m != NULL, "mocap: abrir o conjunto %s: %s", set_name, err);
    if (!m) return;
    float* errs = malloc(sizeof(float) * 64 * MOCAP_BODY_POINTS * 16);
    int ne = 0, boxes_ref = 0, boxes_hit = 0;
    double conf_diff = 0, box_err = 0;
    int nconf = 0;
    for (int i = 0; i < nimg; i++) {
        char p[1200];
        snprintf(p, sizeof p, "%s/ref/body_%s_%s.bin", root, set_name, names[i]);
        size_t n = 0;
        uint8_t* b = mnn_read(p, &n);
        int32_t cnt = -1;
        if (b && n >= 8 && memcmp(b, "TLMB", 4) == 0) memcpy(&cnt, b + 4, 4);
        if (cnt < 0 || n != 8 + (size_t)cnt * sizeof(MnnBodyRef)) {
            CHECK(false, "mocap: referência %s", p);
            free(b);
            continue;
        }
        const MnnBodyRef* ref = (const MnnBodyRef*)(b + 8);
        MocapImage im;
        uint8_t* px = NULL;
        if (!mnn_load_image(root, names[i], &im, &px)) {
            CHECK(false, "mocap: imagem %s", names[i]);
            free(b);
            continue;
        }
        // the detector: every confident reference box found
        MocapBox det[64];
        int nd = mocap_nn_detect(m, &im, det, 64, err, sizeof err);
        CHECK(nd >= 0, "mocap: detector em %s: %s", names[i], err);
        for (int r = 0; r < cnt; r++) {
            if (ref[r].box[4] < 0.4f) continue; // near the 0.3 threshold either side may keep it
            boxes_ref++;
            float best = 0, be = 0;
            for (int k = 0; k < nd; k++) {
                const float* a = ref[r].box;
                float ix = fminf(a[2], det[k].x1) - fmaxf(a[0], det[k].x0), iy = fminf(a[3], det[k].y1) - fmaxf(a[1], det[k].y0);
                float in = ix > 0 && iy > 0 ? ix * iy : 0;
                float u = (a[2] - a[0]) * (a[3] - a[1]) + (det[k].x1 - det[k].x0) * (det[k].y1 - det[k].y0) - in;
                float io = u > 0 ? in / u : 0;
                if (io > best) {
                    best = io;
                    be = fmaxf(fmaxf(fabsf(a[0] - det[k].x0), fabsf(a[1] - det[k].y0)), fmaxf(fabsf(a[2] - det[k].x1), fabsf(a[3] - det[k].y1)));
                }
            }
            if (best > 0.95f) boxes_hit++, box_err = fmax(box_err, be);
        }
        // the body on the reference's boxes (the same crops): every confident point
        MocapBox rb[64];
        int nb = cnt < 64 ? cnt : 64;
        for (int r = 0; r < nb; r++) rb[r] = (MocapBox){ ref[r].box[0], ref[r].box[1], ref[r].box[2], ref[r].box[3], ref[r].box[4] };
        MocapBody2D* out = malloc(sizeof(MocapBody2D) * (size_t)(nb ? nb : 1));
        bool ok = out && mocap_nn_body(m, &im, NULL, rb, nb, out, err, sizeof err);
        CHECK(ok, "mocap: corpo em %s: %s", names[i], err);
        for (int r = 0; ok && r < nb; r++)
            for (int k = 0; k < MOCAP_BODY_POINTS; k++) {
                conf_diff += fabs(out[r].conf[k] - ref[r].conf[k]), nconf++;
                if (ref[r].conf[k] < 0.3f || ne >= 64 * MOCAP_BODY_POINTS * 16) continue;
                errs[ne++] = hypotf(out[r].kp[k][0] - ref[r].kp[k][0], out[r].kp[k][1] - ref[r].kp[k][1]);
            }
        free(out);
        free(px);
        free(b);
    }
    qsort(errs, (size_t)ne, sizeof(float), mnn_cmp_float);
    float med = ne ? errs[ne / 2] : 0, p95 = ne ? errs[(int)(ne * 0.95)] : 0, mx = ne ? errs[ne - 1] : 0;
    double mean = 0;
    for (int k = 0; k < ne; k++) mean += errs[k] / ne;
    printf("    corpo %s (%s): %d pontos confiáveis, erro x referência: média %.2f px, mediana %.2f, p95 %.2f, máx %.1f; "
           "confiança %.4f de diferença média; detector %d/%d caixas (pior lado %.2f px)\n",
           set_name, mocap_nn_device(m), ne, mean, med, p95, mx, nconf ? conf_diff / nconf : 0.0, boxes_hit, boxes_ref, box_err);
    CHECK(ne > 500, "mocap: poucos pontos comparados (%d)", ne);
    CHECK(med < 0.25f && p95 < 1.0f && mx < 5.0f, "mocap: corpo %s longe da referência (mediana %.2f, p95 %.2f, máx %.1f px)", set_name, med, p95, mx);
    CHECK(nconf && conf_diff / nconf < 0.01, "mocap: confiança do corpo %s difere (%.4f)", set_name, conf_diff / (nconf ? nconf : 1));
    CHECK(boxes_hit == boxes_ref && box_err < 3.0, "mocap: detector %s achou %d de %d caixas (pior %.2f px)", set_name,
          boxes_hit, boxes_ref, box_err);
    free(errs);
    mocap_nn_close(m);
}

static void test_mocap_face(const char* root, char names[16][64], int nimg) {
    char err[512] = "";
    MocapNn* m = mocap_nn_open(MOCAP_SET_LIVE, MOCAP_NN_FACE, NN_DEVICE_AUTO, err, sizeof err);
    CHECK(m != NULL, "mocap: abrir o rosto: %s", err);
    if (!m) return;
    // the names in the model's order
    char p[1200];
    snprintf(p, sizeof p, "%s/ref/face_names.txt", root);
    size_t nn = 0;
    char* names_txt = (char*)mnn_read(p, &nn);
    int name_ok = 0, line = 0;
    for (char* t = names_txt ? strtok(names_txt, "\r\n") : NULL; t; t = strtok(NULL, "\r\n"), line++)
        name_ok += line < MOCAP_FACE_SHAPES && strcmp(t, mocap_face_shape_name(line)) == 0; // the same order
    free(names_txt);
    CHECK(name_ok == MOCAP_FACE_SHAPES, "mocap: nomes das formas (%d de %d)", name_ok, MOCAP_FACE_SHAPES);
    int faces = 0;
    double lm_err = 0, bs_mean = 0, bs_max = 0;
    for (int i = 0; i < nimg; i++) {
        snprintf(p, sizeof p, "%s/ref/face_%s.bin", root, names[i]);
        size_t n = 0;
        uint8_t* b = mnn_read(p, &n);
        int32_t cnt = -1;
        size_t rec = sizeof(float) * (MOCAP_FACE_POINTS * 3 + MOCAP_FACE_SHAPES);
        if (b && n >= 8 && memcmp(b, "TLMF", 4) == 0) memcpy(&cnt, b + 4, 4);
        if (cnt < 0 || n != 8 + (size_t)cnt * rec) {
            CHECK(false, "mocap: referência %s", p);
            free(b);
            continue;
        }
        MocapImage im;
        uint8_t* px = NULL;
        if (!mnn_load_image(root, names[i], &im, &px)) {
            free(b);
            continue;
        }
        MocapFaceRoi rois[8];
        int nf = mocap_nn_face_detect(m, &im, rois, 8, err, sizeof err);
        CHECK(nf >= 0, "mocap: detector do rosto em %s: %s", names[i], err);
        MocapFace2D* out = malloc(sizeof(MocapFace2D) * (size_t)(nf > 0 ? nf : 1));
        bool ok = nf <= 0 || (out && mocap_nn_face(m, &im, NULL, rois, nf, out, err, sizeof err));
        CHECK(ok, "mocap: rosto em %s: %s", names[i], err);
        CHECK(nf == cnt, "mocap: %s: %d rosto(s), a referência tem %d", names[i], nf, cnt);
        for (int r = 0; ok && r < cnt && r < nf; r++) {
            const float* rl = (const float*)(b + 8 + rec * (size_t)r);
            const float* rb = rl + MOCAP_FACE_POINTS * 3;
            // the closest face of ours (by the nose tip)
            int best = 0;
            for (int k = 1; k < nf; k++)
                if (hypotf(out[k].lm[1][0] - rl[3], out[k].lm[1][1] - rl[4]) < hypotf(out[best].lm[1][0] - rl[3], out[best].lm[1][1] - rl[4])) best = k;
            const MocapFace2D* f = &out[best];
            float eyes = hypotf(rl[33 * 3] - rl[263 * 3], rl[33 * 3 + 1] - rl[263 * 3 + 1]);
            double e = 0;
            for (int k = 0; k < MOCAP_FACE_POINTS; k++) e += hypotf(f->lm[k][0] - rl[k * 3], f->lm[k][1] - rl[k * 3 + 1]) / MOCAP_FACE_POINTS;
            double bm = 0, bx = 0;
            for (int k = 0; k < MOCAP_FACE_SHAPES; k++) {
                double d = fabs(f->shapes[k] - rb[k]);
                bm += d / MOCAP_FACE_SHAPES, bx = fmax(bx, d);
            }
            printf("    rosto %s (%s): pontos a %.2f px da referência (%.2f%% da distância dos olhos, %.0f px), presença %.3f; "
                   "formas: diferença média %.4f, máx %.4f\n",
                   names[i], mocap_nn_device(m), e, 100.0 * e / eyes, eyes, f->presence, bm, bx);
            CHECK(f->presence > 0.9f, "mocap: %s: presença do rosto %.3f", names[i], f->presence);
            lm_err = fmax(lm_err, e / eyes), bs_mean = fmax(bs_mean, bm), bs_max = fmax(bs_max, bx);
            faces++;
        }
        free(out);
        free(px);
        free(b);
    }
    CHECK(faces >= 2, "mocap: poucos rostos comparados (%d)", faces);
    CHECK(lm_err < 0.005 && bs_mean < 0.005 && bs_max < 0.02, "mocap: rosto longe da referência (pontos %.2f%% dos olhos, "
          "formas média %.4f máx %.4f)", 100 * lm_err, bs_mean, bs_max);
    // batch == one at a time (5 regions: a padded batch of 8 on the GPU)
    MocapImage im;
    uint8_t* px = NULL;
    for (int i = 0; i < nimg; i++)
        if (strcmp(names[i], "portrait") == 0 && mnn_load_image(root, names[i], &im, &px)) {
            MocapFaceRoi r[5];
            MocapFace2D one, two[5];
            if (mocap_nn_face_detect(m, &im, r, 1, err, sizeof err) == 1) {
                for (int k = 1; k < 5; k++) r[k] = r[0], r[k].rot += 0.05f * k, r[k].cx += 3.0f * k;
                bool ok = mocap_nn_face(m, &im, NULL, &r[4], 1, &one, err, sizeof err) &&
                          mocap_nn_face(m, &im, NULL, r, 5, two, err, sizeof err);
                double d = 0;
                for (int k = 0; ok && k < MOCAP_FACE_POINTS; k++) d = fmax(d, hypotf(one.lm[k][0] - two[4].lm[k][0], one.lm[k][1] - two[4].lm[k][1]));
                for (int k = 0; ok && k < MOCAP_FACE_SHAPES; k++) d = fmax(d, 10.0 * fabs(one.shapes[k] - two[4].shapes[k]));
                CHECK(ok && d < 0.05, "mocap: o rosto em lote difere do sozinho (%.3f px)", d);
                // tracking: the region from the points finds the same face again
                MocapFaceRoi next;
                mocap_face_roi_from_landmarks(&two[0], im.w, im.h, &next);
                MocapFace2D again;
                ok = mocap_nn_face(m, &im, NULL, &next, 1, &again, err, sizeof err);
                double e = 0;
                for (int k = 0; ok && k < MOCAP_FACE_POINTS; k++) e += hypotf(again.lm[k][0] - two[0].lm[k][0], again.lm[k][1] - two[0].lm[k][1]) / MOCAP_FACE_POINTS;
                CHECK(ok && again.presence > 0.9f && e < 3.0, "mocap: rastreio do rosto pelos pontos (%.2f px, presença %.2f)", e,
                      again.presence);
            }
            free(px);
            break;
        }
    mocap_nn_close(m);
}

static void test_mocap_nn_all(void) {
    char root[1024];
    if (!mnn_root(root, sizeof root)) {
        printf("  mocap-nn: sem %s/ref (rode tools/fetch_mocap_models.ps1): pulado\n", root);
        return;
    }
    char models[1100], why[512];
    snprintf(models, sizeof models, "%s/models", root);
    mnn_setenv("TLENDER_MOCAP_MODELS", models);
    if (!nn_runtime_available(why, sizeof why)) {
        printf("  mocap-nn: %s: pulado\n", why);
        return;
    }
    // the converter refuses what is not a TFLite model
    uint8_t* o = NULL;
    size_t on = 0;
    char err[256] = "";
    CHECK(!tflite_to_onnx((const uint8_t*)"not a model at all", 18, &o, &on, err, sizeof err) && err[0], "mocap: TFLite inválido aceito");
    test_mocap_models_install(root);
    test_mocap_tflite(root);
    char names[16][64];
    int nimg = mnn_images(root, names);
    test_mocap_body_set(root, MOCAP_SET_HIGH, "high", names, nimg);
    test_mocap_body_set(root, MOCAP_SET_LIVE, "live", names, nimg);
    test_mocap_body3d(root, names, nimg);
    test_mocap_face(root, names, nimg);
}

// --- Speed: ms per 1080p frame ---------------------------------------------------------------------------------------

static void bench_mocap_set(const MocapImage* frames, int nframes, int set, const char* label, NnDevice dev) {
    char err[512] = "";
    MocapNn* m = mocap_nn_open(set, MOCAP_NN_BODY | MOCAP_NN_FACE, dev, err, sizeof err);
    if (!m) {
        printf("  %s: %s\n", label, err);
        return;
    }
    MocapBox box[8];
    MocapBody2D body[64];
    MocapFaceRoi roi[64];
    MocapFace2D* face = malloc(sizeof(MocapFace2D) * 64);
    int img_of[64];
    for (int w = 0; w < 3; w++) { // warm up (the first runs compile the GPU's kernels)
        int n = mocap_nn_detect(m, &frames[0], box, 8, err, sizeof err);
        if (n > 0) mocap_nn_body(m, frames, NULL, box, 1, body, err, sizeof err);
        if (n > 0 && mocap_face_roi_from_body(&body[0], &roi[0])) mocap_nn_face(m, frames, NULL, roi, 1, face, err, sizeof err);
    }
    { // the batch's shapes too (DirectML builds each new shape the first time)
        int nb = 0;
        for (int f = 0; f < 8 && f < nframes; f++) {
            int n = mocap_nn_detect(m, &frames[f], box, 8, err, sizeof err);
            for (int k = 0; k < n && nb < 64; k++) body[nb].box = box[k], img_of[nb++] = f;
        }
        MocapBox bb[64];
        for (int k = 0; k < nb; k++) bb[k] = body[k].box;
        mocap_nn_body(m, frames, img_of, bb, nb, body, err, sizeof err);
        int nf = 0, fimg[64];
        for (int k = 0; k < nb; k++)
            if (mocap_face_roi_from_body(&body[k], &roi[nf])) fimg[nf++] = img_of[k];
        mocap_nn_face(m, frames, fimg, roi, nf, face, err, sizeof err);
    }
    // one frame at a time (live)
    double t0 = tl_time_seconds(), tt0[5];
    mocap_nn_times(m, tt0);
    int people = 0, faces = 0;
    for (int f = 0; f < nframes; f++) {
        int n = mocap_nn_detect(m, &frames[f], box, 8, err, sizeof err);
        if (n > 0) mocap_nn_body(m, &frames[f], NULL, box, n, body, err, sizeof err);
        int nf = 0;
        for (int k = 0; k < n; k++)
            if (mocap_face_roi_from_body(&body[k], &roi[nf])) nf++;
        if (nf) mocap_nn_face(m, &frames[f], NULL, roi, nf, face, err, sizeof err);
        people += n > 0 ? n : 0, faces += nf;
    }
    double one = (tl_time_seconds() - t0) / nframes, tt1[5];
    mocap_nn_times(m, tt1);
    // batches of 8 frames (after recording): the detector per frame, the bodies and the faces of the 8 at once
    t0 = tl_time_seconds();
    for (int f0 = 0; f0 < nframes; f0 += 8) {
        int nb = 0;
        for (int f = f0; f < f0 + 8 && f < nframes; f++) {
            int n = mocap_nn_detect(m, &frames[f], box, 8, err, sizeof err);
            for (int k = 0; k < n && nb < 64; k++) body[nb].box = box[k], img_of[nb++] = f;
        }
        MocapBox bb[64];
        for (int k = 0; k < nb; k++) bb[k] = body[k].box;
        mocap_nn_body(m, frames, img_of, bb, nb, body, err, sizeof err);
        int nf = 0, fimg[64];
        for (int k = 0; k < nb; k++)
            if (mocap_face_roi_from_body(&body[k], &roi[nf])) fimg[nf++] = img_of[k];
        mocap_nn_face(m, frames, fimg, roi, nf, face, err, sizeof err);
    }
    double batch = (tl_time_seconds() - t0) / nframes;
    printf("  %s (%s): %.1f ms/quadro um a um (detector %.1f, corpo: preparo %.1f + rede %.1f, rosto: preparo %.1f + redes %.1f), "
           "%.1f ms/quadro em lotes de 8; %.1f pessoa(s) e %.1f rosto(s) por quadro\n",
           label, mocap_nn_device(m), 1000 * one, 1000 * (tt1[0] - tt0[0]) / nframes, 1000 * (tt1[1] - tt0[1]) / nframes,
           1000 * (tt1[2] - tt0[2]) / nframes, 1000 * (tt1[3] - tt0[3]) / nframes, 1000 * (tt1[4] - tt0[4]) / nframes,
           1000 * batch, (double)people / nframes, (double)faces / nframes);
    // video: the detector every 8 frames, the boxes followed by the points between (RTMPose's video mode)
    t0 = tl_time_seconds();
    int nbox = 0;
    for (int f = 0; f < nframes; f++) {
        if (f % 8 == 0 || nbox == 0) nbox = mocap_nn_detect(m, &frames[f], box, 8, err, sizeof err);
        if (nbox <= 0) continue;
        mocap_nn_body(m, &frames[f], NULL, box, nbox, body, err, sizeof err);
        int nf = 0, keep = 0;
        for (int k = 0; k < nbox; k++) {
            if (mocap_face_roi_from_body(&body[k], &roi[nf])) nf++;
            if (mocap_box_from_body(&body[k], frames[f].w, frames[f].h, &box[keep])) keep++;
        }
        nbox = keep;
        if (nf) mocap_nn_face(m, &frames[f], NULL, roi, nf, face, err, sizeof err);
    }
    printf("  %s: vídeo (detector a cada 8 quadros, caixas seguidas pelos pontos): %.1f ms/quadro\n", label,
           1000 * (tl_time_seconds() - t0) / nframes);
    // the webcam case: only the face (its own detector once, then tracked by the points)
    MocapFaceRoi r;
    if (mocap_nn_face_detect(m, &frames[0], &r, 1, err, sizeof err) == 1 || mocap_face_roi_from_body(&body[0], &r)) {
        t0 = tl_time_seconds();
        for (int f = 0; f < nframes; f++) {
            mocap_nn_face(m, &frames[f], NULL, &r, 1, face, err, sizeof err);
            mocap_face_roi_from_landmarks(face, frames[f].w, frames[f].h, &r);
        }
        printf("  %s: só o rosto (webcam, seguindo pelos pontos): %.1f ms/quadro\n", label, 1000 * (tl_time_seconds() - t0) / nframes);
    }
    free(face);
    mocap_nn_close(m);
}

static int bench_mocap_nn(void) {
    char root[1024];
    if (!mnn_root(root, sizeof root)) {
        printf("sem %s/ref (rode tools/fetch_mocap_models.ps1)\n", root);
        return 1;
    }
    char models[1100];
    snprintf(models, sizeof models, "%s/models", root);
    mnn_setenv("TLENDER_MOCAP_MODELS", models);
    if (!mocap_models_ready(MOCAP_SET_HIGH) || !mocap_models_ready(MOCAP_SET_LIVE)) {
        printf("modelos não instalados: rode tlender_tests mocap-nn antes\n");
        return 1;
    }
    // a 1080p frame: pose.jpg (a person, whole body) scaled to the frame's height, 24 frames moving a little
    MocapImage src;
    uint8_t* spx = NULL;
    if (!mnn_load_image(root, "pose", &src, &spx)) return 1;
    enum { NF = 24, FW = 1920, FH = 1080 };
    uint8_t* px = malloc((size_t)NF * FW * FH * 3);
    MocapImage frames[NF];
    for (int f = 0; f < NF; f++) {
        uint8_t* d = px + (size_t)f * FW * FH * 3;
        float s = (float)src.h / (float)FH;
        int ox = (FW - (int)(src.w / s)) / 2 + f * 4;
        for (int y = 0; y < FH; y++)
            for (int x = 0; x < FW; x++) {
                int sx = (int)((x - ox) * s), sy = (int)(y * s);
                uint8_t* o = d + ((size_t)y * FW + x) * 3;
                if (sx < 0 || sx >= src.w || sy >= src.h) o[0] = o[1] = o[2] = 90;
                else memcpy(o, src.px + (size_t)sy * src.stride + (size_t)sx * 4, 3);
            }
        frames[f] = (MocapImage){ d, FW, FH, FW * 3, 3 };
    }
    nn_runtime_load(NULL, NULL, 0);
    printf("1080p (%d quadros), ONNX Runtime %s\n", NF, nn_runtime_version());
    bench_mocap_set(frames, NF, MOCAP_SET_LIVE, "ao vivo, GPU", NN_DEVICE_AUTO);
    bench_mocap_set(frames, NF, MOCAP_SET_HIGH, "alta qualidade, GPU", NN_DEVICE_AUTO);
    bench_mocap_set(frames, NF, MOCAP_SET_LIVE, "ao vivo, CPU", NN_DEVICE_CPU);
    bench_mocap_set(frames, 8, MOCAP_SET_HIGH, "alta qualidade, CPU", NN_DEVICE_CPU);
    free(px);
    free(spx);
    return 0;
}

// A real download through the app's own path (net_http.c), into a scratch folder: tlender_tests mocap-download <id> <dir>
static bool mnn_dl_progress(void* user, const MocapModelInfo* m, uint64_t done, uint64_t total) {
    int* last = user;
    int pct = total ? (int)(done * 100 / total) : 0;
    if (pct / 25 != *last / 25) printf("  %s: %d%%\n", m->id, pct), fflush(stdout);
    *last = pct;
    return true;
}

static int mocap_download(const char* id, const char* dir) {
    const MocapModelInfo* m = mocap_model_find(id);
    if (!m) {
        printf("modelo desconhecido: %s\n", id);
        return 1;
    }
    mnn_setenv("TLENDER_MOCAP_MODELS", dir);
    char err[512] = "";
    int last = -1;
    double t0 = tl_time_seconds();
    bool ok = mocap_model_install(m, NULL, mnn_dl_progress, &last, err, sizeof err);
    printf("%s %s em %.1f s%s%s\n", ok ? "instalado" : "FALHOU:", m->id, tl_time_seconds() - t0, ok ? "" : " ", err);
    return ok && mocap_model_installed(m) ? 0 : 1;
}

// Which device is fastest here (the same measure the phone does on its first use): tlender_tests mocap-device
static int mocap_device(void) {
    char root[1024], models[1100], rep[256] = "";
    mnn_root(root, sizeof root);
    snprintf(models, sizeof models, "%s/models", root);
    mnn_setenv("TLENDER_MOCAP_MODELS", models);
    NnDevice d = mocap_nn_best_device(true, rep, sizeof rep);
    printf("mais rápido: %d (%s)\n", (int)d, rep);
    return d == NN_DEVICE_AUTO ? 1 : 0;
}

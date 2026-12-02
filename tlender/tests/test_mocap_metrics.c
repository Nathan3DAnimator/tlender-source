// MC4 (`tlender_tests mocap-metrics`): the mocap bench. The metrics' arithmetic on known cases (a rigid motion of the
// truth, gaussian noise of known sigma, a known delay, feet drifting at a known speed in contact, face values with
// known noise, sync offsets off by known amounts); the small bank generated (rendered by the CPU path tracer into
// mocap_bench/pequeno in the current folder, with the time measured), its truth read back, its projection checked
// against the render, its sound delays found again in the WAVs; and the table of an example result printed.
//
//   tlender_tests mocap-metrics                      the checks and the small bank
//   tlender_tests mocap-metrics contas               only the metrics' checks and the example, on the bank already made
//   tlender_tests mocap-metrics completo [pasta] [0|1|2]   the full bank (3 looks, 12 s, 960x540; or one look), no checks
//   tlender_tests mocap-metrics medir <pasta da verdade> <resultado.txt>   the table of a result against a truth
// Included by test_core.c after test_livecap.c.
#include "audio.h"
#include "mocap_bench.h"

static float mm_gauss(uint32_t a, uint32_t b) {
    uint32_t h1 = (a * 2654435761u) ^ (b * 2246822519u + 0x9E37u);
    h1 ^= h1 >> 15, h1 *= 0x2c1b3c6dU, h1 ^= h1 >> 12, h1 *= 0x297a2d39U, h1 ^= h1 >> 15;
    uint32_t h2 = h1 * 0x85ebca6bU + 0xc2b2ae35U;
    h2 ^= h2 >> 13, h2 *= 0x27d4eb2fU, h2 ^= h2 >> 16;
    double u1 = ((h1 >> 8) + 0.5) / 16777216.0, u2 = ((h2 >> 8) + 0.5) / 16777216.0;
    return (float)(sqrt(-2.0 * log(u1)) * cos(2.0 * TL_PI * u2));
}

static float mm_unif(uint32_t a, uint32_t b) {
    uint32_t h = (a * 2654435761u) ^ (b * 0x27d4eb2fU + 0x165667b1U);
    h ^= h >> 15, h *= 0x2c1b3c6dU, h ^= h >> 12, h *= 0x297a2d39U, h ^= h >> 15;
    return (float)((h >> 8) + 0.5) / 16777216.0f;
}

// A copy of the truth's joints and face as a result (no contacts, no cameras).
static bool mm_copy(const MbTake* t, MbTake* r) {
    memset(r, 0, sizeof *r);
    *r = *t;
    r->contact = NULL;
    r->t = malloc((size_t)t->frames * sizeof(double));
    r->joints = malloc((size_t)t->frames * t->joint_count * 3 * sizeof(float));
    r->face_t = t->face_frames ? malloc((size_t)t->face_frames * sizeof(double)) : NULL;
    r->face = t->face_frames ? malloc((size_t)t->face_frames * MB_FACE_COUNT * sizeof(float)) : NULL;
    size_t nfb = (size_t)t->fbone_frames * t->fbone_count * MB_FBONE_FLOATS;
    r->fbone_t = t->fbone_frames ? malloc((size_t)t->fbone_frames * sizeof(double)) : NULL;
    r->fbone = nfb ? malloc(nfb * sizeof(float)) : NULL;
    if (nfb && (!r->fbone_t || !r->fbone)) return false;
    if (nfb) {
        memcpy(r->fbone_t, t->fbone_t, (size_t)t->fbone_frames * sizeof(double));
        memcpy(r->fbone, t->fbone, nfb * sizeof(float));
    }
    for (int i = 0; i < MB_MAX_SOURCES; i++) r->src[i].cam = r->src[i].uv = NULL;
    if (!r->t || !r->joints || (t->face_frames && (!r->face_t || !r->face))) return false;
    memcpy(r->t, t->t, (size_t)t->frames * sizeof(double));
    memcpy(r->joints, t->joints, (size_t)t->frames * t->joint_count * 3 * sizeof(float));
    if (t->face_frames) {
        memcpy(r->face_t, t->face_t, (size_t)t->face_frames * sizeof(double));
        memcpy(r->face, t->face, (size_t)t->face_frames * MB_FACE_COUNT * sizeof(float));
    }
    return true;
}

// The metrics' arithmetic on a truth (any MbTake with joints, contacts, face and sources).
static void test_mocap_metrics_math(const MbTake* truth) {
    printf("MC4: as contas das métricas em casos conhecidos\n");
    double rate = (truth->frames - 1) / (truth->t[truth->frames - 1] - truth->t[0]);
    MbMetrics m;
    MbTake r;
    // the truth against itself
    CHECK(mm_copy(truth, &r), "cópia da verdade");
    mb_metrics_compute(truth, &r, &m);
    CHECK(m.frames == truth->frames && m.joints == MBJ_COUNT && m.mpjpe_world_mm < 1e-6 && m.pa_mpjpe_mm < 0.01 && m.face_mae < 1e-9 &&
              fabs(m.lag_ms) < 0.5 && m.lag_confidence > 0.999,
          "a verdade contra ela mesma: %d quadros, %d juntas, MPJPE %.2g mm, PA %.2g mm, atraso %.2f ms (confiança %.4f)", m.frames,
          m.joints, m.mpjpe_world_mm, m.pa_mpjpe_mm, m.lag_ms, m.lag_confidence);
    CHECK(m.contacts >= 2 && m.foot_slide_truth_cm < 0.1, "os pés da verdade não deslizam: %d contatos, %.3f cm por contato", m.contacts,
          m.foot_slide_truth_cm);
    // a similarity (20 degrees about Z, 1.08 times, moved): PA-MPJPE ~0, MPJPE large
    float c = cosf(TL_DEG2RAD(20.0f)), s = sinf(TL_DEG2RAD(20.0f));
    for (int i = 0; i < r.frames * r.joint_count; i++) {
        float* p = &r.joints[(size_t)i * 3];
        float x = p[0], y = p[1];
        p[0] = 1.08f * (c * x - s * y) + 0.5f, p[1] = 1.08f * (s * x + c * y) - 0.3f, p[2] = 1.08f * p[2] + 0.1f;
    }
    mb_metrics_compute(truth, &r, &m);
    CHECK(m.pa_mpjpe_mm < 0.05 && m.mpjpe_world_mm > 300.0, "semelhança (20°, 1,08×, deslocada): PA-MPJPE %.4f mm, MPJPE %.0f mm",
          m.pa_mpjpe_mm, m.mpjpe_world_mm);
    float R[9], sc, tr[3];
    mb_procrustes(truth->joints, r.joints, truth->joint_count, R, &sc, tr);
    CHECK(fabsf(sc - 1.08f) < 1e-4f && fabsf(R[0] - c) < 1e-4f && fabsf(R[3] - s) < 1e-4f && fabsf(tr[0] - 0.5f) < 1e-3f,
          "Procrustes acha a escala %.5f, o cosseno %.5f e o deslocamento %.4f", (double)sc, (double)R[0], (double)tr[0]);
    mb_take_free(&r);
    // gaussian noise of sigma 20 mm per axis: E|n| = sigma * 2 sqrt(2/pi); the jerk of the noise: sqrt(20) sigma rate^3 that
    const double sigma = 0.020, en = 2.0 * sqrt(2.0 / TL_PI);
    CHECK(mm_copy(truth, &r), "cópia da verdade");
    for (int i = 0; i < r.frames * r.joint_count * 3; i++) r.joints[i] += (float)sigma * mm_gauss((uint32_t)i, 7u);
    mb_metrics_compute(truth, &r, &m);
    double want = 1000.0 * sigma * en, wjerk = sqrt(20.0) * sigma * en * rate * rate * rate;
    // the same means taken straight from the noise drawn (the exact value) and the analytic one (the statistics)
    double dw = 0.0, dr = 0.0;
    for (int i = 0; i < r.frames; i++)
        for (int j = 0; j < r.joint_count; j++) {
            size_t k = ((size_t)i * r.joint_count + j) * 3, k0 = (size_t)i * r.joint_count * 3;
            double e[3], e0[3];
            for (int q = 0; q < 3; q++) e[q] = r.joints[k + q] - truth->joints[k + q], e0[q] = r.joints[k0 + q] - truth->joints[k0 + q];
            dw += sqrt(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
            dr += sqrt((e[0] - e0[0]) * (e[0] - e0[0]) + (e[1] - e0[1]) * (e[1] - e0[1]) + (e[2] - e0[2]) * (e[2] - e0[2]));
        }
    dw *= 1000.0 / ((double)r.frames * r.joint_count), dr *= 1000.0 / ((double)r.frames * r.joint_count);
    double want_r = want * sqrt(2.0) * (MBJ_COUNT - 1) / MBJ_COUNT;
    CHECK(fabs(m.mpjpe_world_mm - dw) < 1e-3 && fabs(m.mpjpe_world_mm - want) / want < 0.03,
          "ruído de 20 mm: MPJPE %.3f mm (do ruído sorteado %.3f, da estatística %.2f)", m.mpjpe_world_mm, dw, want);
    CHECK(fabs(m.mpjpe_mm - dr) < 1e-3 && fabs(m.mpjpe_mm - want_r) / want_r < 0.06,
          "ruído de 20 mm, raiz alinhada: %.3f mm (do ruído sorteado %.3f, da estatística %.2f: o erro da raiz entra em cada junta)",
          m.mpjpe_mm, dr, want_r);
    CHECK(m.pa_mpjpe_mm < m.mpjpe_world_mm && m.pa_mpjpe_mm > 0.6 * m.mpjpe_world_mm, "ruído: PA-MPJPE %.2f mm, abaixo do MPJPE", m.pa_mpjpe_mm);
    CHECK(fabs(m.jerk_result - wjerk) / wjerk < 0.03 && m.jerk_truth < 0.01 * m.jerk_result,
          "ruído: jerk %.0f m/s³ (esperado %.0f), a verdade %.1f m/s³", m.jerk_result, wjerk, m.jerk_truth);
    CHECK(m.pck_100mm > 0.99, "ruído de 20 mm: %.1f%% das juntas a menos de 10 cm", 100.0 * m.pck_100mm);
    mb_take_free(&r);
    // 50 ms late
    CHECK(mm_copy(truth, &r), "cópia da verdade");
    for (int i = 0; i < r.frames; i++) mb_motion_joints(r.t[i] - 0.050, &r.joints[(size_t)i * r.joint_count * 3]);
    mb_metrics_compute(truth, &r, &m);
    CHECK(fabs(m.lag_ms - 50.0) < 1.5 && m.lag_confidence > 0.9, "50 ms atrasado: atraso medido %.2f ms (confiança %.3f)", m.lag_ms,
          m.lag_confidence);
    for (int i = 0; i < r.frames; i++) mb_motion_joints(r.t[i] + 0.0125, &r.joints[(size_t)i * r.joint_count * 3]);
    mb_metrics_compute(truth, &r, &m);
    CHECK(fabs(m.lag_ms + 12.5) < 1.0, "12,5 ms adiantado (entre quadros de 8,3 ms): %.2f ms", m.lag_ms);
    mb_take_free(&r);
    // the feet drifting at 0.25 m/s along X while in contact: travel = 0.25 m/s * the span's length
    CHECK(mm_copy(truth, &r), "cópia da verdade");
    double want_sum = 0.0;
    int spans = 0;
    for (int f = 0; f < 2; f++) {
        int fj = f == 0 ? MBJ_L_FOOT : MBJ_R_FOOT;
        float drift = 0.0f;
        for (int i = 0; i < r.frames; i++) {
            bool in = truth->contact[i * 2 + f];
            bool prev = i > 0 && truth->contact[(i - 1) * 2 + f];
            if (in && prev) drift += (float)(0.25 / rate);
            if (!in) {
                if (prev && drift > 0.0f) want_sum += drift, spans++;
                drift = 0.0f;
            }
            r.joints[((size_t)i * r.joint_count + fj) * 3] += in ? drift : 0.0f;
        }
        if (drift > 0.0f) want_sum += drift, spans++;
    }
    mb_metrics_compute(truth, &r, &m);
    double wslide = spans ? 100.0 * want_sum / spans : 0.0;
    CHECK(spans == m.contacts && fabs(m.foot_slide_cm - wslide) < 0.01 * wslide + 0.05,
          "pés deslizando a 25 cm/s no contato: %.2f cm por contato (esperado %.2f, %d contatos)", m.foot_slide_cm, wslide, spans);
    mb_take_free(&r);
    // face values with uniform noise of +-0.08: mean |e| 0.04, RMS 0.08 / sqrt(3)
    CHECK(mm_copy(truth, &r), "cópia da verdade");
    for (int i = 0; i < r.face_frames * MB_FACE_COUNT; i++) {
        r.face[i] += (mm_unif((uint32_t)i, 3u) * 2.0f - 1.0f) * 0.08f;
    }
    mb_metrics_compute(truth, &r, &m);
    CHECK(fabs(m.face_mae - 0.04) < 0.002 && fabs(m.face_rmse - 0.08 / sqrt(3.0)) < 0.002 && m.face_max <= 0.0801,
          "formas com ruído uniforme de ±0,08: erro médio %.4f (0,04), RMS %.4f (%.4f), maior %.4f", m.face_mae, m.face_rmse,
          0.08 / sqrt(3.0), m.face_max);
    mb_take_free(&r);
    // the face bones: every bone but the head turned 5 degrees about its own random axis (relative to the head) and
    // moved 2 mm; then the whole face (the head too) turned 10 degrees and moved 30 mm: the relative errors stay
    CHECK(mm_copy(truth, &r), "cópia da verdade");
    mb_metrics_compute(truth, &r, &m);
    CHECK(truth->fbone_count == 16 && m.fbones == 15 && m.fbone_rot_deg < 0.01 && m.fbone_pos_mm < 0.01 && m.fhead_rot_deg < 0.01,
          "ossos do rosto contra eles mesmos: %d ossos, %.4f graus, %.4f mm", m.fbones, m.fbone_rot_deg, m.fbone_pos_mm);
    for (int i = 0; i < r.fbone_frames; i++)
        for (int b = 1; b < r.fbone_count; b++) {
            float* o = &r.fbone[((size_t)i * r.fbone_count + b) * MB_FBONE_FLOATS];
            const float* hd = &r.fbone[(size_t)i * r.fbone_count * MB_FBONE_FLOATS];
            // the axis and the offset fixed per bone, in the head's frame
            vec3 ax = v3_norm(v3(mm_unif((uint32_t)b, 21u) - 0.5f, mm_unif((uint32_t)b, 22u) - 0.5f, mm_unif((uint32_t)b, 23u) - 0.5f));
            vec3 dv = v3_scale(v3_norm(v3(mm_unif((uint32_t)b, 24u) - 0.5f, mm_unif((uint32_t)b, 25u) - 0.5f, mm_unif((uint32_t)b, 26u) - 0.5f)), 0.002f);
            float qa[4], qw[4], qn[4];
            quat_from_axis_angle(ax, TL_DEG2RAD(5.0f), qa);
            // relative rotation qr = conj(qh) q; new q = qh * qa * qr  (a turn in the head's frame)
            float ch[4], qr[4], t1[4];
            quat_conjugate(&hd[3], ch);
            quat_mul(ch, &o[3], qr);
            quat_mul(qa, qr, t1);
            quat_mul(&hd[3], t1, qn);
            memcpy(&o[3], qn, sizeof qn);
            vec3 dw = mat4_mul_dir(mat4_from_quat(&hd[3]), dv);
            o[0] += dw.x, o[1] += dw.y, o[2] += dw.z;
            (void)qw;
        }
    mb_metrics_compute(truth, &r, &m);
    CHECK(fabs(m.fbone_rot_deg - 5.0) < 0.01 && fabs(m.fbone_rot_max_deg - 5.0) < 0.02 && fabs(m.fbone_pos_mm - 2.0) < 0.01 && m.fhead_rot_deg < 0.01,
          "ossos girados 5° e movidos 2 mm na cabeça: %.3f° (maior %.3f°), %.3f mm, a cabeça %.3f°", m.fbone_rot_deg, m.fbone_rot_max_deg,
          m.fbone_pos_mm, m.fhead_rot_deg);
    {
        float qz[4];
        quat_from_axis_angle(v3(0, 0, 1), TL_DEG2RAD(10.0f), qz);
        for (int i = 0; i < r.fbone_frames * r.fbone_count; i++) {
            float* o = &r.fbone[(size_t)i * MB_FBONE_FLOATS];
            vec3 pp = mat4_mul_dir(mat4_from_quat(qz), v3(o[0], o[1], o[2]));
            o[0] = pp.x + 0.03f, o[1] = pp.y, o[2] = pp.z;
            float q2[4];
            quat_mul(qz, &o[3], q2);
            memcpy(&o[3], q2, sizeof q2);
        }
    }
    mb_metrics_compute(truth, &r, &m);
    CHECK(fabs(m.fbone_rot_deg - 5.0) < 0.01 && fabs(m.fbone_pos_mm - 2.0) < 0.01 && fabs(m.fhead_rot_deg - 10.0) < 0.01 && m.fhead_pos_mm > 29.0,
          "o rosto inteiro girado 10° e movido: os ossos seguem a %.3f° e %.3f mm, a cabeça a %.3f° e %.1f mm no mundo", m.fbone_rot_deg,
          m.fbone_pos_mm, m.fhead_rot_deg, m.fhead_pos_mm);
    // the sync: offsets off by known amounts, one source's scale too
    static const double off_err[MB_MAX_SOURCES] = { 0.005, -0.012, 0.003, 0.0, 0.008, -0.020, 0.0, 0.0 };
    for (int i = 0; i < r.source_count; i++) r.src[i].sync_offset += off_err[i];
    if (r.source_count > 2) r.src[2].sync_scale += 200e-6;
    mb_metrics_compute(truth, &r, &m);
    bool sync_ok = m.sync_sources == truth->source_count;
    for (int i = 0; i < m.sync_sources; i++) {
        double mid = 0.5 * (truth->src[i].frame_count - 1) / truth->src[i].fps_nominal;
        double w = 1000.0 * (off_err[i] + (i == 2 ? 200e-6 * mid : 0.0));
        sync_ok = sync_ok && fabs(m.sync_err_ms[i] - w) < 0.01;
    }
    CHECK(sync_ok, "sincronia com erros conhecidos: %d fontes, maior erro %.2f ms (o da escala +200 ppm conta no meio da fonte)",
          m.sync_sources, m.sync_err_max_ms);
    mb_take_free(&r);
}

// The envelope of a sound at 1 kHz (the largest |sample| per millisecond).
static float* mm_envelope(const AudioPcm* a, int* n) {
    int per = a->rate / 1000;
    *n = per > 0 ? (int)(a->frames / per) : 0;
    float* e = *n > 0 ? calloc((size_t)*n, sizeof(float)) : NULL;
    for (int i = 0; e && i < *n; i++)
        for (int k = 0; k < per; k++) e[i] = fmaxf(e[i], fabsf(a->data[((int64_t)i * per + k) * a->channels]));
    return e;
}

// Delay (ms) of sound b behind sound a by their envelopes' correlation: b(t) = a(t + d) -> d (only the loud part: claps).
static double mm_env_delay(const float* a, int na, const float* b, int nb, int max_ms) {
    double best = -1e30;
    int bl = 0;
    for (int L = -max_ms; L <= max_ms; L++) {
        double s = 0.0;
        for (int i = 0; i < nb; i++) {
            int j = i + L;
            if (j < 0 || j >= na) continue;
            float x = a[j] > 0.3f ? a[j] : 0.0f, y = b[i] > 0.3f ? b[i] : 0.0f;
            s += (double)x * y;
        }
        if (s > best) best = s, bl = L;
    }
    return bl;
}

static void mm_progress(void* user, int done, int total) {
    (void)user;
    if (done % 100 == 0 || done == total) printf("    %d/%d quadros\n", done, total), fflush(stdout);
}

static void mm_example(const MbTake* tk, const char* dir);

static void test_mocap_bench_small(void) {
    printf("MC4: o banco pequeno (renderizado pelo path tracer da CPU)\n");
    MbSynthSettings o;
    mb_synth_defaults(&o, 0, MB_LOOK_STUDIO);
    MbTake truth;
    MbSynthReport rep;
    char err[256] = "";
    const char* root = "mocap_bench/pequeno";
    bool ok = mb_synth_generate(&o, root, &truth, &rep, mm_progress, NULL, err, sizeof err);
    CHECK(ok, "banco gerado: %s", ok ? "ok" : err);
    if (!ok) return;
    int expect = 0;
    for (int i = 0; i < truth.source_count; i++) expect += truth.src[i].frame_count;
    printf("  %d fontes, %d quadros (%dx%d e o rosto %dx%d, %d amostras): %.1f s no total, %.1f s de render (%.0f ms por quadro), "
           "%.1f s gravando (%s)\n",
           rep.sources, rep.frames_rendered, o.width, o.height, o.face_size, o.face_size, o.samples, rep.seconds_total, rep.seconds_render,
           1000.0 * rep.seconds_render / (rep.frames_rendered ? rep.frames_rendered : 1), rep.seconds_encode, rep.video_kind);
    CHECK(rep.sources == 7 && rep.frames_rendered == expect && expect > 300, "7 fontes (4 fixas, drone, rosto, rosto com ossos), %d quadros",
          expect);
    CHECK(rep.video_ok, "os 7 vídeos gravados (%s)", rep.video_kind);
    CHECK(rep.fbone_check_m < 1e-4f, "os ossos do rosto do busto posados onde a verdade diz: maior distância (cabeça e ponta) %.4f mm",
          (double)rep.fbone_check_m * 1000.0);
    CHECK(rep.pose_check_m < 1e-3f, "o esqueleto da cena posado onde a cinemática do banco diz: maior distância %.4f mm",
          (double)rep.pose_check_m * 1000.0);
    CHECK(rep.max_foot_slide_m < 0.0005f, "a verdade: pé no contato anda no máximo %.3f mm por quadro", (double)rep.max_foot_slide_m * 1000.0);
    CHECK(rep.proj_checks == rep.sources && rep.proj_hits == rep.proj_checks,
          "a projeção da verdade bate com o render: %d de %d fontes têm a cor da camisa (do rosto) no peito (no centro da cabeça) projetado",
          rep.proj_hits, rep.proj_checks);
    // the cameras see the actor: the hips inside the image in every frame of the body sources
    int outside = 0, frames = 0;
    for (int i = 0; i < truth.source_count; i++) {
        const MbSource* s = &truth.src[i];
        if (s->kind == MB_SRC_FACE || s->kind == MB_SRC_FACE_BONES) continue;
        for (int f = 0; f < s->frame_count; f++, frames++) {
            float u = s->uv[((size_t)f * MBJ_COUNT + MBJ_HIPS) * 2], v = s->uv[((size_t)f * MBJ_COUNT + MBJ_HIPS) * 2 + 1];
            outside += !(u > 0 && v > 0 && u < s->width && v < s->height);
        }
    }
    CHECK(outside == 0, "o quadril dentro da imagem em %d de %d quadros das câmeras do corpo", frames - outside, frames);
    // read back
    MbTake back;
    char dir[256];
    snprintf(dir, sizeof dir, "%s/%s", root, o.scene);
    ok = mb_take_read(&back, dir, "verdade.txt", true, err, sizeof err);
    CHECK(ok, "verdade relida: %s", ok ? "ok" : err);
    if (ok) {
        double gap = 0.0;
        for (int i = 0; i < truth.frames * truth.joint_count * 3; i++) gap = fmax(gap, fabs((double)truth.joints[i] - back.joints[i]));
        bool same = back.frames == truth.frames && back.face_frames == truth.face_frames && back.source_count == truth.source_count &&
                    back.clap_count == truth.clap_count && back.fbone_count == truth.fbone_count &&
                    back.fbone_frames == truth.fbone_frames && back.contact && memcmp(back.contact, truth.contact, (size_t)truth.frames * 2) == 0;
        double cgap = 0.0;
        for (int i = 0; same && i < truth.source_count; i++) {
            same = same && strcmp(back.src[i].name, truth.src[i].name) == 0 && back.src[i].frame_count == truth.src[i].frame_count &&
                   fabs(back.src[i].sync_offset - truth.src[i].sync_offset) < 1e-9 && fabs(back.src[i].sync_scale - truth.src[i].sync_scale) < 1e-9;
            for (int k = 0; same && k < truth.src[i].frame_count * MBJ_COUNT * 2; k++)
                cgap = fmax(cgap, fabs((double)truth.src[i].uv[k] - back.src[i].uv[k]));
        }
        double fgap = 0.0;
        for (int i = 0; same && i < truth.fbone_frames * truth.fbone_count * MB_FBONE_FLOATS; i++)
            fgap = fmax(fgap, fabs((double)truth.fbone[i] - back.fbone[i]));
        CHECK(same && gap < 1e-5 && cgap < 1e-3 && fgap < 2e-6, "o arquivo guarda tudo: juntas a %.1g m, pixels a %.1g px, ossos do rosto a %.1g",
              gap, cgap, fgap);
        mb_take_free(&back);
    }
    // the sounds: each source's delay against cam0 found again from the WAVs (claps), within 2 ms
    AudioPcm a0 = { 0 };
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, truth.src[0].wav);
    ok = audio_decode_file(path, &a0, err, sizeof err);
    CHECK(ok, "WAV de cam0 lido: %s", ok ? "ok" : err);
    int ne0 = 0;
    float* e0 = ok ? mm_envelope(&a0, &ne0) : NULL;
    double worst = 0.0;
    for (int i = 1; e0 && i < truth.source_count; i++) {
        AudioPcm ai = { 0 };
        snprintf(path, sizeof path, "%s/%s", dir, truth.src[i].wav);
        if (!audio_decode_file(path, &ai, err, sizeof err)) {
            worst = 1e9;
            continue;
        }
        int ne = 0;
        float* e = mm_envelope(&ai, &ne);
        double d = e ? mm_env_delay(e0, ne0, e, ne, 1000) : 1e9;
        // first clap: cam0 hears it at (c - o0) / s0, source i at (c - oi) / si
        double c = truth.clap[0];
        double want = 1000.0 * ((c - truth.src[0].sync_offset) / truth.src[0].sync_scale - (c - truth.src[i].sync_offset) / truth.src[i].sync_scale);
        printf("    %s: atraso pelo som %+.0f ms (verdade %+.1f ms)\n", truth.src[i].name, d, want);
        worst = fmax(worst, fabs(d - want));
        free(e);
        audio_pcm_free(&ai);
    }
    CHECK(e0 && worst <= 2.0, "os atrasos do som achados de novo nos WAV: maior erro %.1f ms", worst);
    // the movie's own sound against the WAV (the AAC encoder's delay: what MC2 has to know)
    if (e0 && rep.video_ok) {
        AudioPcm av = { 0 };
        snprintf(path, sizeof path, "%s/%s", dir, truth.src[0].video);
        if (audio_decode_file(path, &av, err, sizeof err)) {
            int nv = 0;
            float* ev = mm_envelope(&av, &nv);
            double d = ev ? mm_env_delay(e0, ne0, ev, nv, 200) : 0.0;
            printf("    o som dentro de %s: %+.0f ms do WAV (%s, %d Hz)\n", truth.src[0].video, -d, av.codec, av.rate);
            CHECK(ev && fabs(d) <= 50.0, "o som do vídeo alinhado com o WAV a %.0f ms", fabs(d));
            free(ev);
            audio_pcm_free(&av);
        } else {
            printf("    (o som de %s não foi lido: %s)\n", truth.src[0].video, err);
        }
    }
    free(e0);
    audio_pcm_free(&a0);
    mm_example(&truth, dir);
    mb_take_free(&truth);
}

// The arithmetic on a truth, then the example result (noise 20 mm, 50 ms late, face noise, sync off) written next to
// it, read back and measured: the table.
static void mm_example(const MbTake* tk, const char* dir) {
    char err[256] = "";
    bool ok;
    const MbTake truth = *tk;
    test_mocap_metrics_math(&truth);
    MbTake r;
    if (mm_copy(&truth, &r)) {
        for (int i = 0; i < r.frames; i++) {
            float* p = &r.joints[(size_t)i * r.joint_count * 3];
            mb_motion_joints(r.t[i] - 0.050, p);
            for (int k = 0; k < r.joint_count * 3; k++) p[k] += 0.020f * mm_gauss((uint32_t)(i * 97 + k), 11u);
        }
        for (int i = 0; i < r.face_frames * MB_FACE_COUNT; i++) r.face[i] = clampf(r.face[i] + 0.05f * mm_gauss((uint32_t)i, 13u), 0.0f, 1.0f);
        for (int i = 0; i < r.source_count; i++) r.src[i].sync_offset += 0.004 * (i % 3 - 1);
        for (int i = 0; i < r.fbone_frames * r.fbone_count; i++) { // the face bones: 1 mm and about 2 degrees of noise
            float* o = &r.fbone[(size_t)i * MB_FBONE_FLOATS];
            for (int e = 0; e < 3; e++) o[e] += 0.001f * mm_gauss((uint32_t)i * 7u + (uint32_t)e, 17u);
            float dq[4] = { 1.0f, 0.0f, 0.0f, 0.0f }, q2[4];
            for (int e = 1; e < 4; e++) dq[e] = 0.5f * TL_DEG2RAD(1.2f) * mm_gauss((uint32_t)i * 7u + (uint32_t)e, 19u);
            quat_normalize(dq);
            quat_mul(&o[3], dq, q2);
            memcpy(&o[3], q2, sizeof q2);
        }
        snprintf(r.scene, sizeof r.scene, "exemplo");
        ok = mb_take_write(&r, dir, "resultado_exemplo.txt", err, sizeof err);
        mb_take_free(&r);
        MbTake rr;
        ok = ok && mb_take_read(&rr, dir, "resultado_exemplo.txt", false, err, sizeof err);
        CHECK(ok, "resultado de exemplo gravado e relido: %s", ok ? "ok" : err);
        if (ok) {
            MbMetrics m;
            mb_metrics_compute(&truth, &rr, &m);
            mb_metrics_print(&m, "resultado de exemplo: a verdade com ruído de 20 mm, 50 ms atrasada, rosto ±0,05, ossos do rosto ~1 mm e ~2°, sincronia ±4 ms");
            CHECK(fabs(m.lag_ms - 50.0) < 3.0 && m.mpjpe_world_mm > 30.0 && m.pa_mpjpe_mm < m.mpjpe_mm && fabs(m.sync_err_max_ms - 4.0) < 0.01,
                  "a tabela do exemplo: atraso %.1f ms, MPJPE %.1f mm, sincronia %.2f ms", m.lag_ms, m.mpjpe_world_mm, m.sync_err_max_ms);
            mb_take_free(&rr);
        }
    }
}

// The GPU path tracer as the bench's renderer.
static bool mm_render_gpu(void* user, const struct Scene* s, const struct RenderCamera* rc, uint8_t* rgba, char* err, size_t err_cap) {
    (void)user;
    GpuRenderJob* job = gpu_render_start_ex(&g_gpu, s, rc, s->render.samples, err, err_cap);
    if (!job) return false;
    gpu_render_wait(job);
    float* c = malloc((size_t)rc->width * rc->height * 3 * sizeof(float));
    if (c) {
        gpu_render_read(job, c, NULL, NULL);
        ColorView cv = render_color_view(&s->render);
        render_tonemap_view(c, rc->width, rc->height, &cv, rgba, rc->width, false);
        free(c);
    }
    gpu_render_free(job);
    return c != NULL;
}

// `mocap-metrics completo [pasta]`: the full bank, 3 looks (the GPU path tracer when there is one).
static int mocap_bench_full(const char* root, int only) {
    double t0 = tl_time_seconds();
    char gerr[256] = "";
    g_gpu_ok = test_gpu_device(gerr, sizeof gerr);
    printf("MC4: banco completo pelo path tracer da %s\n", g_gpu_ok ? g_gpu.name : "CPU (sem GPU)");
    int status = 0;
    for (int look = 0; look < MB_LOOK_COUNT; look++) {
        if (only >= 0 && look != only) continue;
        MbSynthSettings o;
        mb_synth_defaults(&o, 1, look);
        if (g_gpu_ok) o.render = mm_render_gpu;
        MbSynthReport rep;
        char err[256] = "";
        printf("MC4: banco completo, cena %s\n", o.scene);
        if (!mb_synth_generate(&o, root, NULL, &rep, mm_progress, NULL, err, sizeof err)) {
            printf("  falhou: %s\n", err);
            status = 1;
            break;
        }
        printf("  %d quadros: %.1f s (%.1f s de render, %.0f ms por quadro, %.1f s gravando %s)\n", rep.frames_rendered,
               rep.seconds_total, rep.seconds_render, 1000.0 * rep.seconds_render / (rep.frames_rendered ? rep.frames_rendered : 1),
               rep.seconds_encode, rep.video_kind);
    }
    printf("banco completo em %s: %.1f min\n", root, (tl_time_seconds() - t0) / 60.0);
    if (g_gpu_ok) rt_device_release(&g_gpu), gpu_device_destroy(&g_gpu), g_gpu_ok = false;
    return status;
}

// `mocap-metrics medir <pasta> <resultado>`: the table of any result against the truth in <pasta>/verdade.txt.
static int mocap_measure_cli(const char* dir, const char* result) {
    MbTake t, r;
    char err[256] = "";
    if (!mb_take_read(&t, dir, "verdade.txt", false, err, sizeof err)) return printf("%s\n", err), 1;
    char rdir[512], rfile[256];
    const char* slash = strrchr(result, '/');
    const char* bslash = strrchr(result, '\\');
    if (bslash && (!slash || bslash > slash)) slash = bslash;
    if (slash) {
        snprintf(rdir, sizeof rdir, "%.*s", (int)(slash - result), result);
        snprintf(rfile, sizeof rfile, "%s", slash + 1);
    } else {
        snprintf(rdir, sizeof rdir, ".");
        snprintf(rfile, sizeof rfile, "%s", result);
    }
    if (!mb_take_read(&r, rdir, rfile, false, err, sizeof err)) return mb_take_free(&t), printf("%s\n", err), 1;
    MbMetrics m;
    mb_metrics_compute(&t, &r, &m);
    mb_metrics_print(&m, result);
    mb_take_free(&t);
    mb_take_free(&r);
    return 0;
}

static void test_mocap_metrics_all(void) { test_mocap_bench_small(); }

// `mocap-metrics contas`: only the arithmetic and the example, on the small bank already generated (seconds).
static void test_mocap_metrics_sums(void) {
    MbTake t;
    char err[256] = "";
    const char* dir = "mocap_bench/pequeno/estudio";
    bool ok = mb_take_read(&t, dir, "verdade.txt", false, err, sizeof err);
    CHECK(ok, "a verdade do banco pequeno (gere com tlender_tests mocap-metrics): %s", ok ? "ok" : err);
    if (!ok) return;
    mm_example(&t, dir);
    mb_take_free(&t);
}

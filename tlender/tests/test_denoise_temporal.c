// The path tracers' temporal denoise of an animation (denoise_temporal.c, Ctrl+F12 with Render > Denoise temporal na
// animação): a short animation (the sphere of rt_build_studio walking past a still camera) rendered frame by frame on
// the GPU and on the CPU with Open Image Denoise, each frame denoised alone and through the temporal accumulation (the
// Vector pass carrying the last frames). Measured: the still pixels' change from frame to frame (the blinking the user
// saw) and each frame against a converged render of its pose. Included by test_core.c after test_rt_final.c.

#include "denoise.h"
#include "denoise_temporal.h"

#define TD_FRAMES 8
#define TD_MODE 2 // the app's way: stabilized after the denoiser (tden_stabilize)

// The sphere walks by keys (linear, past both ends: the Vector pass reads the frames around each one)
static void td_animate(Scene* s) {
    mb_key(s, 3, CH_LOC_X, -2.0f, 1.2f + 0.24f);
    mb_key(s, 3, CH_LOC_X, 10.0f, 1.2f - 1.2f);
}

static void td_pose(Scene* s, int k) {
    s->frame_current = k;
    anim_evaluate_scene(s, (float)k);
    scene_evaluate(s, -1);
}

static float td_disp(const float* c) {
    float l = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
    return l / (1.0f + l);
}

// One frame of a path tracer: color, guides and the Vector pass (NULL: not asked)
static bool td_render(Scene* s, bool gpu, int spp, float* color, float* albedo, float* normal, float* vec) {
    char err[256] = "";
    s->render.samples = spp;
    s->render.engine = RENDER_ENGINE_RT;
    if (gpu) {
        GpuRenderJob* j = gpu_render_start(&g_gpu, s, err, sizeof err);
        if (!j) {
            printf("  gpu_render_start: %s\n", err);
            return false;
        }
        gpu_render_wait(j);
        gpu_render_read(j, color, albedo, normal);
        if (vec) gpu_render_read_vectors(j, vec);
        gpu_render_free(j);
        return true;
    }
    RenderJob* j = render_start(s, tl_cpu_count() > 1 ? tl_cpu_count() : 1, err, sizeof err);
    if (!j) {
        printf("  render_start: %s\n", err);
        return false;
    }
    for (;;) {
        RenderStatus st;
        render_get_status(j, &st);
        if (st.finished) break;
        tl_sleep_seconds(0.005);
    }
    render_read(j, color, albedo, normal);
    if (vec) render_read_vectors(j, vec);
    render_free(j);
    return true;
}

static void td_engine(bool gpu, int w, int h, int spp, int ref_spp) {
    static Scene s;
    rt_build_studio(&s, w, h);
    td_animate(&s);
    s.render.pass_vector = true; // what the app turns on for the temporal denoise
    s.render.denoise = 1;
    s.render.device = gpu ? RENDER_GPU : RENDER_CPU;
    size_t px = (size_t)w * h;
    float *ref[TD_FRAMES], *out[3][TD_FRAMES]; // alone, accumulated before the denoiser, stabilized after it
    float* c = malloc(px * 12);
    float* a = malloc(px * 12);
    float* n = malloc(px * 12);
    float* v = malloc(px * 16);
    float* in = malloc(px * 12);
    bool ok = c && a && n && v && in;
    for (int k = 0; k < TD_FRAMES; k++) {
        ref[k] = malloc(px * 12), out[0][k] = malloc(px * 12), out[1][k] = malloc(px * 12), out[2][k] = malloc(px * 12);
        ok = ok && ref[k] && out[0][k] && out[1][k] && out[2][k];
    }
    TemporalDenoise t, t2;
    memset(&t, 0, sizeof t);
    memset(&t2, 0, sizeof t2);
    char err[256] = "";
    long reused_last = 0;
    for (int k = 0; ok && k < TD_FRAMES; k++) {
        td_pose(&s, k);
        ok = td_render(&s, gpu, ref_spp, c, a, n, NULL) && denoise_image_ex(c, a, n, ref[k], w, h, DENOISE_PREFILTER_ACCURATE, err, sizeof err);
        ok = ok && td_render(&s, gpu, spp, c, a, n, v);
        ok = ok && denoise_image_ex(c, a, n, out[0][k], w, h, DENOISE_PREFILTER_ACCURATE, err, sizeof err);
        long r = ok ? tden_accumulate(&t, c, a, n, v, w, h, in) : -1;
        ok = ok && r >= 0 && denoise_image_ex(in, a, n, out[1][k], w, h, DENOISE_PREFILTER_ACCURATE, err, sizeof err);
        r = ok ? tden_stabilize(&t2, out[0][k], a, n, v, w, h, out[2][k]) : -1;
        if (ok && getenv("TLENDER_TD_DEBUG")) { // the Vector pass on the sphere (blue albedo) and elsewhere
            double sx = 0, sy = 0, ox = 0, oy = 0;
            long ns_ = 0, no = 0;
            for (size_t p = 0; p < px; p++) {
                bool sph = a[p * 3 + 2] > a[p * 3] + 0.2f;
                if (sph) sx += v[p * 4], sy += v[p * 4 + 1], ns_++;
                else ox += fabs(v[p * 4]) + fabs(v[p * 4 + 1]), no++;
            }
            if (k > 0) { // the last frame (alone) moved by +vector and by -vector against this one, on the sphere
                double e[2] = { 0, 0 };
                long ne = 0;
                for (int yy = 0; yy < h; yy++)
                    for (int xx = 0; xx < w; xx++) {
                        size_t p = (size_t)yy * w + xx;
                        if (!(a[p * 3 + 2] > a[p * 3] + 0.2f)) continue;
                        for (int sg = 0; sg < 2; sg++) {
                            int qx = xx + (int)lroundf((sg ? -1.0f : 1.0f) * v[p * 4]), qy = yy - (int)lroundf((sg ? -1.0f : 1.0f) * v[p * 4 + 1]);
                            qx = qx < 0 ? 0 : qx >= w ? w - 1 : qx, qy = qy < 0 ? 0 : qy >= h ? h - 1 : qy;
                            e[sg] += fabs(td_disp(out[0][k - 1] + ((size_t)qy * w + qx) * 3) - td_disp(out[0][k] + p * 3));
                        }
                        ne++;
                    }
                printf("    quadro %d: anterior por +vetor %.5f, por -vetor %.5f\n", k, ne ? e[0] / ne : 0.0, ne ? e[1] / ne : 0.0);
            }
            printf("    quadro %d: vetor na esfera %.2f %.2f (%ld px), |vetor| fora %.3f\n", k, ns_ ? sx / ns_ : 0.0, ns_ ? sy / ns_ : 0.0, ns_,
                   no ? ox / no : 0.0);
        }
        if (k == TD_FRAMES - 1) reused_last = r;
        ok = ok && r >= 0;
    }
    const char* name = gpu ? "GPU" : "CPU";
    CHECK(ok, "denoise temporal %s: renderiza e denoisa (%s)", name, err);
    if (ok) {
        uint8_t* still = malloc(px);
        long ns = 0, nm = 0;
        for (size_t p = 0; still && p < px; p++) {
            bool st = true;
            for (int k = 1; k < TD_FRAMES && st; k++) st = fabsf(td_disp(ref[k] + p * 3) - td_disp(ref[k - 1] + p * 3)) < 0.006f;
            still[p] = st;
            ns += st, nm += !st;
        }
        double fl[3] = { 0, 0, 0 }, es[3] = { 0, 0, 0 }, em[3] = { 0, 0, 0 };
        static const char* const modes[3] = { "cada quadro sozinho", "somado antes do OIDN", "estabilizado depois do OIDN" };
        for (int m = 0; still && m < 3; m++) {
            for (int k = 0; k < TD_FRAMES; k++)
                for (size_t p = 0; p < px; p++) {
                    double e = fabs(td_disp(out[m][k] + p * 3) - td_disp(ref[k] + p * 3));
                    if (still[p]) es[m] += e;
                    else em[m] += e;
                    if (k > 0 && still[p]) fl[m] += fabs(td_disp(out[m][k] + p * 3) - td_disp(out[m][k - 1] + p * 3));
                }
            fl[m] = ns ? fl[m] / ((double)ns * (TD_FRAMES - 1)) : 0.0;
            es[m] = ns ? es[m] / ((double)ns * TD_FRAMES) : 0.0;
            em[m] = nm ? em[m] / ((double)nm * TD_FRAMES) : 0.0;
            printf("  %s, %d amostras + OIDN, %s: pisca nos pixels parados %.5f; erro contra o convergido: parados %.5f, no que "
                   "se move %.5f\n", name, spp, modes[m], fl[m], es[m], em[m]);
        }
        printf("    %ld pixels parados, %ld mudam; o último quadro levou o histórico em %ld pixels\n", ns, nm, reused_last);
        if (getenv("TLENDER_TD_PNG")) {
            char p1[96];
            for (int m = 0; m < 3; m++) {
                snprintf(p1, sizeof p1, "td_%s_%d.png", name, m);
                rt_save_png(p1, out[m][TD_FRAMES - 1], w, h);
            }
            float* em_img = malloc(px * 12);
            for (size_t p = 0; em_img && p < px; p++)
                for (int q = 0; q < 3; q++) em_img[p * 3 + q] = 8.0f * fabsf(td_disp(out[2][TD_FRAMES - 1] + p * 3) - td_disp(ref[TD_FRAMES - 1] + p * 3)) + (q == 0 && !still[p] ? 0.05f : 0.0f);
            snprintf(p1, sizeof p1, "td_%s_erro.png", name);
            if (em_img) rt_save_png(p1, em_img, w, h);
            free(em_img);
            snprintf(p1, sizeof p1, "td_%s_ref.png", name);
            rt_save_png(p1, ref[TD_FRAMES - 1], w, h);
        }
        free(still);
        CHECK(reused_last > (long)(px / 2), "denoise temporal %s: o histórico vem pelo passe Vector (%ld de %zu pixels)", name,
              reused_last, px);
        CHECK(fl[TD_MODE] < 0.6 * fl[0], "denoise temporal %s: o que sobra pisca menos nos pixels parados (%.5f contra %.5f)", name,
              fl[TD_MODE], fl[0]);
        // (the "still" pixels include the indirect light the sphere changes slowly: a temporal filter lags it a little)
        CHECK(es[TD_MODE] < 1.2 * es[0] + 1e-4, "denoise temporal %s: os parados tão perto do convergido (%.5f contra %.5f)", name,
              es[TD_MODE], es[0]);
        CHECK(em[TD_MODE] < 1.25 * em[0] + 1e-3, "denoise temporal %s: sem rastro no que se move (%.5f contra %.5f)", name, em[TD_MODE], em[0]);
    }
    // a still scene with no Vector pass (NULL): the history at the same pixels
    if (ok) {
        TemporalDenoise u;
        memset(&u, 0, sizeof u);
        float* d0 = out[0][TD_FRAMES - 1];
        long r0 = tden_stabilize(&u, d0, a, n, NULL, w, h, in), r1 = tden_stabilize(&u, d0, a, n, NULL, w, h, in);
        float d = 0.0f;
        for (size_t p = 0; p < px * 3; p++) d = fmaxf(d, fabsf(in[p] - d0[p]));
        CHECK(r0 == 0 && r1 > (long)(px * 9 / 10) && d < 1e-4f, "denoise temporal: a mesma imagem duas vezes fica igual (%ld, %ld, %.2e)",
              r0, r1, d);
        tden_reset(&u);
        CHECK(tden_stabilize(&u, d0, a, n, NULL, w, h, in) == 0, "denoise temporal: depois do reset, sem histórico");
        tden_free(&u);
    }
    tden_free(&t);
    tden_free(&t2);
    for (int k = 0; k < TD_FRAMES; k++) free(ref[k]), free(out[0][k]), free(out[1][k]), free(out[2][k]);
    free(c), free(a), free(n), free(v), free(in);
    scene_clear(&s);
}

static void test_denoise_temporal_all(void) {
    printf("== Denoise temporal da animação (path tracers) ==\n");
    td_engine(false, 96, 54, 8, 512); // the CPU: small
    if (g_gpu_ok) td_engine(true, 320, 180, 16, 2048);
    else printf("  (sem GPU com ray tracing: só a CPU)\n");
}

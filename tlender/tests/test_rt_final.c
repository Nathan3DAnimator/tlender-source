// The Real-Time engine's final renders (0.11): where an F12 and each frame of a Ctrl+F12 spend their time, stage by stage
// (the scene's conversion or sync, the shading module, the frames, the readback, the display transform and the file),
// as the app runs them (one rt_job_step per UI frame), and the image against a converged one. Included by test_core.c
// after test_rt_temporal.c (its helpers, CHECK, g_gpu).

#include "imageout.h"

// Where the time of one final render went (ms).
typedef struct RfTimes {
    double start, shader, frames, read, display, write, total;
    double gpu, pass[5];
    int nframes, warmup;
    int iw, ih;
} RfTimes;

enum { RF_UI = 1, RF_REUSE = 2, RF_THREAD = 4, RF_BUDGET = 8, RF_RESTART = 16 }; // RF_RESTART: a finished job restarted (the app's F12 after F12) // RF_BUDGET: the scene's final_time, as the app sets it

// Steps a job as the app does: one rt_job_step per UI frame of ~16.7 ms (vsync), the rest of the frame idle.
static void rf_run(RtJob* j, bool ui) {
    double tick = tl_time_seconds();
    while (rt_job_step(j)) {
        if (!ui) continue;
        double next = tick + 1.0 / 60.0, now = tl_time_seconds();
        if (next > now) tl_sleep_seconds(next - now);
        tick = tl_time_seconds();
    }
}

// The file of a frame (app_output.c's AnimWrite): the display transform and the encoder, on a thread or here.
typedef struct RfWrite {
    float* linear;
    int w, h;
    ColorView view;
    OutputSettings out;
    char path[96];
} RfWrite;
static RfWrite g_rf_write;
static TlThread* g_rf_writer;

static int rf_write_run(void* arg) {
    RfWrite* a = arg;
    float* display = malloc((size_t)a->w * a->h * 12);
    if (display) {
        cm_display_image_f(&a->view, a->linear, a->w, a->h, display);
        OutImage im = { a->w, a->h, a->linear, display, NULL, "ViewLayer" };
        char err[160];
        image_write(a->path, &im, &a->out, err, sizeof err);
    }
    free(display);
    return 0;
}

static void rf_write_wait(void) {
    if (!g_rf_writer) return;
    tl_thread_join(g_rf_writer);
    g_rf_writer = NULL;
    free(g_rf_write.linear);
    g_rf_write.linear = NULL;
}

// One final render, then the image read, shown and written as the app saves a frame: a new job lent by `keeper`, or
// (RF_REUSE) *jp restarted on the scene's new frame; RF_THREAD writes the file on a thread (the next frame renders
// meanwhile: what waits is the previous file).
static bool rf_render(Scene* s, RtView* keeper, RtJob** jp, int how, const char* png, float* color, RfTimes* t) {
    memset(t, 0, sizeof *t);
    char err[256] = "";
    double t0 = tl_time_seconds();
    RtJob* j = *jp;
    if (!(how & (RF_REUSE | RF_RESTART)) || !j || !rt_job_restart(j, s, keeper, err, sizeof err)) {
        rt_job_free(j);
        j = *jp = rt_job_start_lent(&g_gpu, s, NULL, keeper, err, sizeof err);
        if (!j) {
            printf("  rt_job_start: %s\n", err);
            return false;
        }
        if (how & RF_REUSE) rt_job_keep_scene(j, true);
    }
    if (how & RF_BUDGET) rt_job_set_time_budget(j, s->render.rt.final_time);
    t->start = (tl_time_seconds() - t0) * 1e3;
    rf_run(j, how & RF_UI);
    RtJobTimes jt;
    rt_job_times(j, &jt);
    t->shader = jt.shader_ms;
    t->frames = jt.frames_ms;
    t->nframes = jt.frames;
    t->warmup = jt.warmup;
    t->iw = jt.internal_w, t->ih = jt.internal_h;
    t->gpu = jt.gpu_ms;
    memcpy(t->pass, jt.pass_ms, sizeof t->pass);
    RenderStatus st;
    rt_job_status(j, &st);
    double t1 = tl_time_seconds();
    rt_job_read(j, color, NULL, NULL);
    double t2 = tl_time_seconds();
    t->read = (t2 - t1) * 1e3;
    int w = st.width, h = st.height;
    ColorView view = render_color_view(&s->render);
    uint8_t* rgba = malloc((size_t)w * h * 4);
    if (rgba) render_tonemap_view(color, w, h, &view, rgba, w, (how & RF_THREAD) != 0); // the render window's image (app_render_refresh: tables for an animation's frames)
    free(rgba);
    double t3 = tl_time_seconds();
    t->display = (t3 - t2) * 1e3;
    if (png) {
        rf_write_wait();
        g_rf_write.w = w, g_rf_write.h = h, g_rf_write.view = view, g_rf_write.out = s->render.out;
        snprintf(g_rf_write.path, sizeof g_rf_write.path, "%s", png);
        g_rf_write.linear = malloc((size_t)w * h * 12);
        if (g_rf_write.linear) {
            memcpy(g_rf_write.linear, color, (size_t)w * h * 12);
            if (how & RF_THREAD) g_rf_writer = tl_thread_start(rf_write_run, &g_rf_write);
            if (!g_rf_writer) {
                rf_write_run(&g_rf_write);
                free(g_rf_write.linear);
                g_rf_write.linear = NULL;
            }
        }
    }
    t->write = (tl_time_seconds() - t3) * 1e3;
    t->total = (tl_time_seconds() - t0) * 1e3;
    if (!(how & (RF_REUSE | RF_RESTART))) {
        rt_job_free(j);
        *jp = NULL;
    }
    return true;
}

static void rf_print(const char* name, const RfTimes* t) {
    printf("  %-34s %7.0f ms: início %.0f, shader %.0f, %d quadros (%d de aquecimento) %.0f, leitura %.0f, exibição %.0f, arquivo %.0f\n",
           name, t->total, t->start, t->shader, t->nframes, t->warmup, t->frames, t->read, t->display, t->write);
    if (t->gpu > 0.0)
        printf("  %-34s GPU %.1f ms por quadro (interna %dx%d): visibilidade %.1f, shading %.1f, cache + denoiser %.1f, TSR %.1f, pós %.1f\n", "",
               t->gpu, t->iw ? t->iw : 1920, t->ih ? t->ih : 1080, t->pass[0], t->pass[1], t->pass[2], t->pass[3], t->pass[4]);
}

// The scene of a benchmark: "demo" (rt-scene's: bricks, cobblestones, gold, glass, lava, chrome, an area light and the
// sun), "heavy" (bench-rt-heavy's 6.75 M triangles with two rigs), or a .tlend file. 1920x1080.
static bool rf_scene(Scene* s, const char* which) {
    char err[256] = "";
    if (strcmp(which, "heavy") == 0) rh_build(s, 1);
    else {
        const char* path = which;
        if (strcmp(which, "demo") == 0) {
            path = "rt_final_demo.tlend";
            if (rt_scene_file(path) != 0) return false;
        }
        if (!scene_load_file(s, NULL, path, err, sizeof err)) {
            printf("erro: %s\n", err);
            return false;
        }
    }
    s->render.engine = RENDER_ENGINE_REALTIME;
    s->render.res_x = 1920;
    s->render.res_y = 1080;
    s->render.res_percent = 100;
    s->render.out.file_format = IMF_PNG;
    output_settings_validate(&s->render.out);
    scene_evaluate(s, -1);
    return true;
}

// The scene at frame f of the benchmark's animation: the file's own animation, and an object moving across the view.
static void rf_animate(Scene* s, int f, int mover) {
    anim_evaluate_scene(s, (float)f);
    if (mover >= 0) s->objects[mover].loc.x = -2.0f + 0.05f * (float)f;
    scene_evaluate(s, -1);
}

// `tlender_tests bench-rt-final [demo|heavy|arquivo.tlend] [quadros da animação] [ui|rápido]`
// the second F12 with DLSS, measured both ways (rf_dlss_second_f12, below)
typedef struct RfDlss {
    double fresh_ms, restart_ms; // the second F12 each way
    double block, mean;          // the restarted image against the fresh one
    int evals_fresh, evals_restart;
    int frames_fresh, frames_restart; // frames each one rendered (with a time limit: as many as fit)
} RfDlss;
static bool rf_dlss_second_f12(Scene* s, DlssMode mode, RfDlss* out);

static int bench_rt_final(const char* which, int anim_frames, bool ui) {
    static Scene s;
    double tb = tl_time_seconds();
    if (!rf_scene(&s, which)) return 1;
    SceneStats sst = scene_stats(&s);
    printf("cena %s: %d objetos, %u triângulos (%.1f s), 1920x1080, %d quadros do render final, %s\n", which, sst.objects,
           sst.tris, tl_time_seconds() - tb, s.render.rt.final_frames, ui ? "um passo por quadro da UI (60 Hz)" : "passos seguidos");
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) {
        printf("sem GPU: %s\n", err);
        return 1;
    }
    rt_test_device();
    rt_wait_modules();
    int mover = -1;
    for (int i = 0; i < s.object_count && mover < 0; i++)
        if (s.objects[i].type == OBJ_MESH && s.objects[i].mesh >= 0 && s.meshes[s.objects[i].mesh].vert_count < 5000 &&
            s.objects[i].parent < 0)
            mover = i;
    size_t px = (size_t)1920 * 1080;
    float* img = malloc(px * 12);
    float* ref = malloc(px * 12);
    RtView* keeper = rt_view_create(&g_gpu, err, sizeof err); // App.rt_keep: the scene between final renders
    RfTimes t;
    RtJob* job = NULL;
    // TLENDER_RT_NO_BUDGET=1: the final renders without a time limit (0.10's)
    int ui_flag = (ui ? RF_UI : 0) | (getenv("TLENDER_RT_NO_BUDGET") ? 0 : RF_BUDGET);
    rf_animate(&s, s.frame_start, mover);
    rf_render(&s, keeper, &job, ui_flag | RF_RESTART, "rt_final_f12_cold.png", img, &t);
    rf_print("F12 frio (converte a cena)", &t);
    float* img_cold = malloc(px * 12); // to compare the prewarmed first F12 with
    if (img_cold) memcpy(img_cold, img, px * 12);
    { // where the conversion's time went (the scene is back in the keeper, or still with the job)
        RtStats cs;
        rt_view_stats(keeper, &cs);
        if (cs.scene_ms <= 0.0 && job) rt_view_stats(rt_job_view(job), &cs); // the view that converted it
        printf("                                     conversão %.0f ms: cena %.0f, materiais %.0f, LOD %.0f (dentro da cena), GPU (buffers e BLAS) %.0f\n",
               cs.scene_ms, cs.scene_build_ms, cs.scene_mat_ms, cs.lod_ms, cs.scene_gpu_ms);
    }
    rf_render(&s, keeper, &job, ui_flag | RF_RESTART, "rt_final_f12.png", img, &t);
    rf_print("F12 de novo (cena guardada)", &t);
    { // M8a: the first F12 when the scene was prewarmed as the file opened (the CPU part made before, on another thread)
        double tp = tl_time_seconds();
        RtPrewarm* pw = rt_prewarm_build(&s, err, sizeof err);
        double prewarm_ms = (tl_time_seconds() - tp) * 1000.0;
        RtView* keeper2 = rt_view_create(&g_gpu, err, sizeof err);
        RtJob* job2 = NULL;
        RfTimes t2;
        float* img2 = malloc(px * 12);
        double tw = tl_time_seconds();
        bool took = pw && keeper2 && rt_view_set_prewarmed(keeper2, &s, pw, err, sizeof err);
        double take_ms = (tl_time_seconds() - tw) * 1000.0;
        if (took && img2) {
            rf_render(&s, keeper2, &job2, ui_flag | RF_RESTART, "rt_final_f12_prewarm.png", img2, &t2);
            t2.total += take_ms;
            rf_print("F12 frio com a cena pré-aquecida", &t2);
            printf("                                     pré-aquecimento (em segundo plano, ao abrir) %.0f ms; no F12: buffers e BLAS %.0f ms\n", prewarm_ms,
                   take_ms);
            printf("                                     imagem contra o F12 frio sem pré-aquecimento: média %.2f%%, blocos 8x8 %.2f%%\n",
                   img_cold ? fabs(rt_mean(img2, px) - rt_mean(img_cold, px)) / rt_mean(img_cold, px) * 100.0 : -1.0,
                   img_cold ? rt_block_error(img2, img_cold, 1920, 1080, 8, 0.02) * 100.0 : -1.0);
        } else printf("  pré-aquecimento falhou: %s\n", err);
        if (job2) rt_job_free(job2);
        if (keeper2) rt_view_free(keeper2);
        free(img2);
        free(img_cold);
    }
    { // M8b: the second F12 with DLSS, a new job against the job kept
        RfDlss dr;
        const DlssMode dmodes[2] = { DLSS_MODE_RR, DLSS_MODE_SR };
        for (int m = 0; m < 2; m++)
            if (rf_dlss_second_f12(&s, dmodes[m], &dr))
                printf("  segundo F12 com DLSS %s: job novo %.0f ms (%d quadros), job reaproveitado %.0f ms (%d quadros), %.0f%% mais rápido; imagem: blocos %.2f%%, média %.2f%%\n",
                       m ? "SR" : "RR", dr.fresh_ms, dr.frames_fresh, dr.restart_ms, dr.frames_restart, (1.0 - dr.restart_ms / dr.fresh_ms) * 100.0,
                       dr.block * 100.0, dr.mean * 100.0);
            else printf("  DLSS %s: indisponível aqui (%s)\n", m ? "SR" : "RR", dlss_status());
    }
    // the image against a converged one (512 frames, the same keeper)
    int frames0 = s.render.rt.final_frames;
    s.render.rt.final_frames = 512;
    RfTimes tr;
    rf_render(&s, keeper, &job, 0, NULL, ref, &tr);
    s.render.rt.final_frames = frames0;
    printf("  imagem contra 512 quadros: média %.2f%%, blocos 8x8 %.2f%% (referência em %.1f s)\n",
           fabs(rt_mean(img, px) - rt_mean(ref, px)) / rt_mean(ref, px) * 100.0, rt_block_error(img, ref, 1920, 1080, 8, 0.02) * 100.0,
           tr.total / 1e3);
    // TLENDER_RT_FINAL_PT=<spp>: the reference is the GPU path tracer's instead
    if (getenv("TLENDER_RT_FINAL_PT")) {
        double ms = rt_mean(ref, px);
        s.render.engine = RENDER_ENGINE_RT;
        s.render.samples = atoi(getenv("TLENDER_RT_FINAL_PT"));
        GpuRenderJob* pj = gpu_render_start(&g_gpu, &s, err, sizeof err);
        if (pj) {
            gpu_render_wait(pj);
            gpu_render_read(pj, ref, NULL, NULL);
            gpu_render_free(pj);
        }
        s.render.engine = RENDER_ENGINE_REALTIME;
        printf("  path tracer %d spp: os 512 quadros a %.2f%% da média dele, blocos %.2f%%\n", s.render.samples,
               (ms - rt_mean(ref, px)) / rt_mean(ref, px) * 100.0, rt_block_error(img, ref, 1920, 1080, 8, 0.02) * 100.0);
    }
    // TLENDER_RT_FINAL_SWEEP=1: the error against that reference with fewer frames
    for (int q = 0; getenv("TLENDER_RT_FINAL_SWEEP") && q < 4; q++) {
        const int counts[4] = { 8, 16, 32, 64 };
        s.render.rt.final_frames = counts[q];
        rf_render(&s, keeper, &job, 0, NULL, img, &t);
        printf("  %2d quadros: %5.0f ms (GPU %.1f ms/quadro), média %.2f%%, blocos 8x8 %.2f%%\n", counts[q], t.total, t.gpu,
               fabs(rt_mean(img, px) - rt_mean(ref, px)) / rt_mean(ref, px) * 100.0, rt_block_error(img, ref, 1920, 1080, 8, 0.02) * 100.0);
        if (getenv("TLENDER_RT_PNG")) {
            char p[64];
            snprintf(p, sizeof p, "rt_final_sweep_%d.png", counts[q]);
            rt_save_png(p, img, 1920, 1080);
        }
    }
    s.render.rt.final_frames = frames0;
    if (getenv("TLENDER_RT_PNG")) rt_save_png("rt_final_ref512.png", ref, 1920, 1080);
    // the animation: each frame a final render written to a PNG, as Ctrl+F12 does: a new job per frame and the file
    // written before the next one (0.10), then the job restarted and the files on a thread (0.11)
    for (int pass = 0; anim_frames > 0 && pass < 2; pass++) {
        int how = pass ? ui_flag | RF_REUSE | RF_THREAD : (ui_flag & ~RF_BUDGET); // 0.10: a new job, 64 frames
        RfTimes sum;
        memset(&sum, 0, sizeof sum);
        double ta = tl_time_seconds(), worst = 0.0;
        for (int k = 0; k < anim_frames; k++) {
            rf_animate(&s, s.frame_start + 1 + k, mover);
            char png[64];
            snprintf(png, sizeof png, "rt_final_anim_%04d.png", k + 1);
            rf_render(&s, keeper, &job, how, png, img, &t);
            sum.start += t.start, sum.shader += t.shader, sum.frames += t.frames, sum.read += t.read;
            sum.display += t.display, sum.write += t.write, sum.total += t.total;
            sum.nframes = t.nframes, sum.warmup = t.warmup;
            worst = fmax(worst, t.total);
        }
        rf_write_wait();
        if (job) {
            rt_job_keep_scene(job, false);
            rt_job_free(job);
            job = NULL;
        }
        double el = tl_time_seconds() - ta;
        RfTimes m = sum;
        m.start /= anim_frames, m.shader /= anim_frames, m.frames /= anim_frames, m.read /= anim_frames;
        m.display /= anim_frames, m.write /= anim_frames, m.total /= anim_frames;
        rf_print(pass ? "animação (job reaproveitado)" : "animação (job novo por quadro)", &m);
        printf("  animação: %d quadros em %.2f s (%.2f s por quadro, pior %.2f s)\n", anim_frames, el, el / anim_frames, worst / 1e3);
    }
    free(img);
    free(ref);
    rt_view_free(keeper);
    rt_device_release(&g_gpu);
    gpu_device_destroy(&g_gpu);
    scene_clear(&s);
    return 0;
}

// --- DLSS: hot pixels -------------------------------------------------------------------------------------------------
// The demo scene (lava, gold, glass and chrome over bricks and cobblestones: the "white dots" of DLSS Ray Reconstruction
// were seen on it) through one upscaler, still or with the camera moving, frame by frame against a converged image of
// the same pose. A hot pixel is much brighter than the reference around it, in a display-like space (x / (1 + x)): a
// firefly.
typedef struct RfHot {
    double hot;    // hot pixels per frame (mean)
    double worst;  // the most in one frame
    double err;    // mean relative error per frame
    double mean;   // the image's mean over the reference's
    int evals;     // frames DLSS made
    double gpu;    // GPU ms per frame (the engine's passes with the upscaler)
    double blink;  // still camera: pixels per frame that change a lot from the frame before (dots that blink)
} RfHot;

static double rf_disp(const float* c) {
    double l = 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2];
    return isfinite(l) ? l / (1.0 + fmax(l, 0.0)) : 1.0;
}

static void rf_hot_pixels(Scene* s, const RtUpMode* m, bool moving, int W, int H, RfHot* out) {
    memset(out, 0, sizeof *out);
    out->err = 1.0;
    RenderCamera cam;
    RtFrameParams fp, rf;
    RtView* v = rt_test_view(s, &cam, W, H, &fp);
    RtView* rv = rt_test_view(s, &cam, W, H, &rf);
    if (!v || !rv) {
        if (v) rt_view_free(v);
        if (rv) rt_view_free(rv);
        return;
    }
    DlssRt* d = NULL;
    DlssQuality q = DLSS_QUALITY_BALANCED; // the viewport's default
    if (m->dlss) {
        DlssMode dm = m->dlss == DLSS_RT_RR ? DLSS_MODE_RR : DLSS_MODE_SR;
        d = dlss_rt_create(dm, q);
        rt_view_set_upscaler(v, dlss_rt_engine_hook, d, dm == DLSS_MODE_RR);
        dlss_render_size(dm, q, W, H, &fp.internal_w, &fp.internal_h);
    } else {
        fp.internal_w = (W * m->pct + 50) / 100;
        fp.internal_h = (H * m->pct + 50) / 100;
    }
    size_t n = (size_t)W * H;
    float* a = malloc(n * 12);
    float* b = malloc(n * 12);
    float* pa = moving ? NULL : malloc(n * 12); // the frame before (blinking)
    float* ca = moving ? NULL : malloc(n * 12);
    double se = 0.0, sh = 0.0, sm = 0.0, sb = 0.0;
    int counted = 0, gn = 0, nb = 0;
    double gsum = 0.0;
    const int frames = 48, step = moving ? 8 : 4;
    for (int k = 0; a && b && k < frames; k++) {
        RenderCamera c;
        rt_temporal_pose(s, moving ? k : 0, W, H, &c);
        fp.cam = c;
        rt_view_frame(v, &fp);
        RtStats vs;
        rt_view_stats(v, &vs);
        if (k >= 8 && vs.gpu_ms > 0.0) gsum += vs.gpu_ms, gn++;
        if (pa && ca && k >= 24) { // still: what changes between two frames of the same image
            rt_view_read_hdr(v, ca);
            if (k > 24) {
                int bl = 0;
                for (size_t p = 0; p < n; p++) bl += fabs(rf_disp(ca + p * 3) - rf_disp(pa + p * 3)) > 0.08;
                sb += bl, nb++;
            }
            float* t = pa;
            pa = ca, ca = t;
        }
        if (k < 16 || k % step != 0) continue;
        rt_view_read_hdr(v, a);
        if (moving || counted == 0) { // the converged image of this pose (the still camera: once)
            char e[256] = "";
            rf.cam = c;
            rt_view_set_scene(rv, s, &c, e, sizeof e);
            rt_view_render_still(rv, &rf, 192, b);
        }
        int hot = 0;
        double sum = 0.0, ref = 0.0, ma = 0.0, mb = 0.0;
        for (size_t p = 0; p < n; p++) {
            double la = rf_disp(a + p * 3), lb = rf_disp(b + p * 3);
            // brighter than anything the reference has around it (an edge resolved sharper than the reference, like the
            // bricks' mortar, never passes the white the reference has next to it; a firefly, even spread over a few
            // pixels, does)
            if (la > lb + 0.15 && la > 1.5 * lb) {
                int x = (int)(p % (size_t)W), y = (int)(p / (size_t)W);
                double m = lb;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        int qx = x + dx, qy = y + dy;
                        if (qx >= 0 && qy >= 0 && qx < W && qy < H) m = fmax(m, rf_disp(b + ((size_t)qy * W + qx) * 3));
                    }
                hot += la > m + 0.1 && la > 1.3 * m;
            }
            sum += fabs(la - lb), ref += lb;
            ma += la, mb += lb;
        }
        se += ref > 0.0 ? sum / ref : 1.0;
        sm += mb > 0.0 ? ma / mb : 0.0;
        sh += hot;
        out->worst = fmax(out->worst, hot);
        counted++;
        if (getenv("TLENDER_RT_PNG") && k == frames - 4) {
            char p1[96];
            snprintf(p1, sizeof p1, "rt_hot_%s_%s.png", m->dlss ? (m->dlss == DLSS_RT_RR ? "rr" : "sr") : m->pct < 100 ? "tsr" : "native",
                     moving ? "move" : "still");
            rt_save_png(p1, a, W, H);
            rt_save_png(moving ? "rt_hot_ref_move.png" : "rt_hot_ref_still.png", b, W, H);
        }
    }
    out->gpu = gn ? gsum / gn : 0.0;
    out->blink = nb ? sb / nb : 0.0;
    free(pa);
    free(ca);
    if (counted) {
        out->hot = sh / counted;
        out->err = se / counted;
        out->mean = sm / counted;
    }
    if (d) {
        out->evals = dlss_rt_evaluations(d);
        rt_view_idle(v);
        dlss_rt_free(d, g_gpu.device);
    }
    free(a);
    free(b);
    rt_view_free(v);
    rt_view_free(rv);
}

// Hot pixels per mode; `check`: the test's limits (DLSS RR about as clean as the engine's own denoiser).
static void rf_hot_all(int W, int H, bool check) {
    static Scene s;
    const char* which = getenv("TLENDER_RT_HOT_SCENE"); // a .tlend instead of the demo (a user's scene)
    if (!rf_scene(&s, which && which[0] ? which : "demo")) return;
    if (render_find_camera(&s) < 0) { // a file saved without a camera: one in front of the origin, looking at it
        scene_add_camera(&s, v3(0.0f, 6.0f, 1.2f), v3(1.5708f, 0.0f, 3.14159f));
        scene_evaluate(&s, -1);
    }
    if (which && which[0] && getenv("TLENDER_RT_HOT_VIEW")) { // the camera where the file's viewport looks (what the user saw)
        FILE* f = fopen(which, "rb");
        char line[512];
        float tx, ty, tz, dist, yaw, pitch, fov;
        int ortho, grid, ci = render_find_camera(&s);
        for (int i = 0; f && ci >= 0 && i < 8 && fgets(line, sizeof line, f); i++)
            if (sscanf(line, "view %f %f %f %f %f %f %f %d %d", &tx, &ty, &tz, &dist, &yaw, &pitch, &fov, &ortho, &grid) == 9) {
                float cp = cosf(pitch), sp = sinf(pitch), cy = cosf(yaw), sy = sinf(yaw);
                Object* c = &s.objects[ci];
                c->loc = v3(tx + cp * cy * dist, ty + cp * sy * dist, tz + sp * dist);
                c->rot = v3(acosf(sp), 0.0f, atan2f(cy, -sy)); // -Z along -(cp cy, cp sy, sp), no roll
                scene_update_world(&s);
                printf("  vista do arquivo: alvo %.2f %.2f %.2f, distância %.2f\n", tx, ty, tz, dist);
                break;
            }
        if (f) fclose(f);
    }
    if (getenv("TLENDER_RT_HOT_AREAS")) { // three Area lights around the origin (a character lit like the user's scenes)
        const vec3 at[3] = { { 2.0f, 3.0f, 3.0f }, { -2.5f, 2.0f, 2.0f }, { 0.0f, -3.0f, 3.0f } };
        for (int i = 0; i < 3; i++) scene_add_light_type(&s, at[i], LIGHT_AREA);
        scene_evaluate(&s, -1);
    }
    s.render.res_x = W, s.render.res_y = H;
    if (getenv("TLENDER_RT_HOT_ML")) s.render.rt.megalights = atoi(getenv("TLENDER_RT_HOT_ML")); // 0 off, 1 auto, 2 always
    if (getenv("TLENDER_RT_HOT_FULL")) s.render.rt.indirect_full = 1; // (a path per pixel in the viewport)
    if (!dlss_available(DLSS_MODE_SR) && !dlss_available(DLSS_MODE_RR))
        dlss_init(g_gpu.instance, g_gpu.gpu, g_gpu.device, "tlender_tests_ngx");
    const RtUpMode modes[] = { { "nativo", 100, 0 }, { "TSR 58%", 58, 0 }, { "DLSS SR", 100, DLSS_RT_SR }, { "DLSS RR", 100, DLSS_RT_RR } };
    RfHot native[2] = { 0 };
    for (int mv = getenv("TLENDER_RT_HOT_MOVE") ? 1 : 0; mv < (getenv("TLENDER_RT_HOT_STILL") ? 1 : 2); mv++) // (one of the two: still or moving)
        for (int i = 0; i < (int)(sizeof modes / sizeof modes[0]); i++) {
            const RtUpMode* m = &modes[i];
            if (getenv("TLENDER_RT_HOT_ONLY") && strcmp(getenv("TLENDER_RT_HOT_ONLY"), m->name) != 0) continue;
            if (m->dlss && !dlss_available(m->dlss == DLSS_RT_RR ? DLSS_MODE_RR : DLSS_MODE_SR)) {
                printf("  %s: indisponível (%s)\n", m->name, dlss_status());
                continue;
            }
            RfHot h;
            rf_hot_pixels(&s, m, mv == 1, W, H, &h);
            printf("  %-8s %-7s pixels quentes por quadro %.1f (pior %.0f), erro médio %.1f%%, brilho %.3f do convergido, GPU %.1f ms%s",
                   m->name, mv ? "andando" : "parada", h.hot, h.worst, h.err * 100.0, h.mean, h.gpu, m->dlss && h.evals < 30 ? " (DLSS quase não rodou)" : "");
            if (!mv) printf(", piscando %.1f por quadro", h.blink);
            printf("\n");
            if (i == 0) native[mv] = h;
            if (check && m->dlss == DLSS_RT_RR) { // against the 0.10 inputs (TLENDER_RT_RR_OLD: the engine reads it each frame)
                RfHot old;
                _putenv("TLENDER_RT_RR_OLD=1");
                rf_hot_pixels(&s, m, mv == 1, W, H, &old);
                _putenv("TLENDER_RT_RR_OLD=");
                printf("  %-8s %-7s com as entradas da 0.10: %.1f por quadro\n", m->name, mv ? "andando" : "parada", old.hot);
                CHECK(h.hot <= 0.6 * old.hot + 1.0, "DLSS RR %s: menos pixels quentes que na 0.10 (%.1f x %.1f por quadro)",
                      mv ? "andando" : "parada", h.hot, old.hot);
                CHECK(h.mean > 0.9 && h.mean < 1.1, "DLSS RR %s: o brilho do convergido (%.3f)", mv ? "andando" : "parada", h.mean);
            }
        }
    scene_clear(&s);
}

// `tlender_tests bench-rt-near <arquivo> [w] [h]`: the GPU time of each pass with the camera nearer and nearer the top of
// the scene (a character's face; relatório #88: the frame rate fell close to the model)
static int bench_rt_near(const char* path, int W, int H) {
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) {
        printf("sem GPU: %s\n", err);
        return 1;
    }
    rt_test_device();
    rt_wait_modules();
    static Scene s;
    if (!rf_scene(&s, path)) return 1;
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    for (int i = 0; i < s.object_count; i++) {
        if (s.objects[i].type != OBJ_MESH || !s.objects[i].visible) continue;
        vec3 a, b;
        object_world_bounds(&s, &s.objects[i], &a, &b);
        lo = v3(fminf(lo.x, a.x), fminf(lo.y, a.y), fminf(lo.z, a.z));
        hi = v3(fmaxf(hi.x, b.x), fmaxf(hi.y, b.y), fmaxf(hi.z, b.z));
    }
    if (getenv("TLENDER_RT_NEAR_HIDE")) // objects whose name has this text hidden (what the hair costs, say)
        for (int i = 0; i < s.object_count; i++)
            if (strstr(s.objects[i].name, getenv("TLENDER_RT_NEAR_HIDE"))) s.objects[i].visible = false;
    if (getenv("TLENDER_RT_NEAR_MATS")) { // the Principled lobes of each material (which ones trace their reflection)
        for (int m = 0; m < s.material_count; m++) {
            const NodeTree* t = s.materials[m].tree;
            for (int n = 0; t && n < t->node_count; n++) {
                const Node* nd = &t->nodes[n];
                if (nd->type != NODE_BSDF_PRINCIPLED) continue;
                const NodeDef* d = node_def(nd->type);
                printf("  material %-24s", s.materials[m].name);
                const char* show[] = { "Roughness", "Metallic", "Coat Weight", "Coat Roughness", "Sheen Weight", "Transmission Weight", "Alpha" };
                for (int q = 0; q < (int)(sizeof show / sizeof show[0]); q++)
                    for (int i = 0; d && i < d->nin; i++)
                        if (!strcmp(socket_ident(&d->in[i]), show[q])) {
                            bool linked = false;
                            for (int L = 0; L < t->link_count; L++) linked |= t->links[L].to == n && t->links[L].to_sock == i;
                            printf(" %s %.2f%s", show[q], nd->in[i][0], linked ? "*" : "");
                        }
                printf("\n");
            }
        }
    }
    float height = hi.z - lo.z;
    vec3 head = v3(0.5f * (lo.x + hi.x), lo.y, hi.z - 0.08f * height);
    printf("Tempo real perto do modelo (%s), %dx%d, altura %.2f m\n", path, W, H, height);
    printf("  distância   GPU ms  [visibilidade sombreamento cache+denoiser TSR pós]  clusters\n");
    RtView* v = rt_view_create(&g_gpu, err, sizeof err);
    const float dist[] = { 2.0f, 1.0f, 0.5f, 0.25f, 0.12f, 0.06f };
    for (int k = 0; v && k < (int)(sizeof dist / sizeof dist[0]); k++) {
        RenderCamera cam;
        memset(&cam, 0, sizeof cam);
        float d = dist[k] * height;
        cam.pos = v3(head.x, head.y - d, head.z);
        cam.fwd = v3(0, 1, 0), cam.right = v3(1, 0, 0), cam.up = v3(0, 0, 1);
        cam.half_h = tanf(0.35f), cam.half_w = cam.half_h * (float)W / (float)H;
        cam.width = W, cam.height = H;
        cam.clip_start = 0.01f;
        if (k == 0 && !rt_view_set_scene(v, &s, &cam, err, sizeof err)) {
            printf("  set_scene: %s\n", err);
            break;
        }
        RtFrameParams fp;
        memset(&fp, 0, sizeof fp);
        fp.cam = cam;
        fp.set = s.render.rt;
        const char* off = getenv("TLENDER_RT_NEAR_OFF"); // one feature off, to find the one that costs (gi, shadows, st, ml, refl)
        if (off && !strcmp(off, "gi")) fp.set.gi = 0;
        if (off && !strcmp(off, "shadows")) fp.set.shadows = 0;
        if (off && !strcmp(off, "st")) fp.set.screen_traces = 0;
        if (off && !strcmp(off, "ml")) fp.set.megalights = 0;
        if (off && !strcmp(off, "refl")) fp.set.trace_roughness = 0.0f;
        if (getenv("TLENDER_RT_NEAR_CELL")) fp.set.cache_cell = (float)atof(getenv("TLENDER_RT_NEAR_CELL"));
        fp.view = render_color_view(&s.render);
        fp.internal_w = W, fp.internal_h = H;
        double sum = 0.0, pass[5] = { 0 };
        int n = 0;
        RtStats st;
        for (int f = 0; f < 48; f++) {
            if (f & 1) fp.cam.pos.x += 1e-4f; // a camera that moves a hair (an artist orbiting), not a still view
            else fp.cam.pos.x -= 1e-4f;
            rt_view_frame(v, &fp);
            rt_view_stats(v, &st);
            if (f >= 24 && st.gpu_ms > 0.0) {
                sum += st.gpu_ms, n++;
                for (int p = 0; p < 5; p++) pass[p] += st.pass_ms[p];
            }
        }
        if (n)
            printf("  %5.2f m   %6.1f  [%.1f %.1f %.1f %.1f %.1f]  %u de %u\n", d, sum / n, pass[0] / n, pass[1] / n, pass[2] / n,
                   pass[3] / n, pass[4] / n, st.drawn_clusters, st.clusters);
    }
    if (v) rt_view_free(v);
    scene_clear(&s);
    rt_device_release(&g_gpu);
    gpu_device_destroy(&g_gpu);
    return 0;
}

// `tlender_tests bench-rt-hot [w] [h]`
static int bench_rt_hot(int w, int h) {
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) {
        printf("sem GPU: %s\n", err);
        return 1;
    }
    rt_test_device();
    rt_wait_modules();
    printf("Pixels quentes (vaga-lumes) por upscaler, cena de demonstração %dx%d\n", w, h);
    rf_hot_all(w, h, false);
    rt_device_release(&g_gpu);
    dlss_shutdown(g_gpu.device);
    gpu_device_destroy(&g_gpu);
    return 0;
}

// --- tests (`tlender_tests rtfinal`, also in `realtime` and the suite) ------------------------------------------------

// A finished job restarted (the next F12, the next frame of Ctrl+F12) renders what a new job renders, without converting
// the scene; keep holds the scene between the frames and gives it back after.
static void test_rt_final_restart(void) {
    static Scene s;
    rt_build_studio(&s, 192, 108);
    s.render.rt.final_frames = 24;
    char err[256] = "";
    RtView* keeper = rt_view_create(&g_gpu, err, sizeof err);
    size_t n = (size_t)192 * 108;
    float* a = malloc(n * 12);
    float* b = malloc(n * 12);
    RfTimes t;
    RtJob* job = NULL;
    bool ok = keeper && a && b && rf_render(&s, keeper, &job, RF_RESTART, NULL, a, &t);
    bool back = ok && rt_view_has_scene(keeper) && !rt_view_lent(keeper); // the scene went to the keeper at the end
    // the cube moves (an animation frame): the restarted job syncs it
    s.objects[2].loc.x += 0.3f;
    scene_update_world(&s);
    ok = ok && rf_render(&s, keeper, &job, RF_RESTART, NULL, a, &t);
    RtStats st1;
    memset(&st1, 0, sizeof st1);
    if (ok) rt_view_stats(rt_job_view(job), &st1);
    bool same_view = ok && st1.conversions == 0; // the job's own view never converted: it borrowed the keeper's scene
    RtJob* fresh = NULL;
    ok = ok && rf_render(&s, keeper, &fresh, 0, NULL, b, &t);
    double be = ok ? rt_block_error(a, b, 192, 108, 8, 0.02) : 1.0;
    CHECK(ok && back, "rt final: o job devolve a cena ao fim");
    CHECK(same_view, "rt final: o job recomeçado usa a cena emprestada de novo (%d conversões na vista dele)", st1.conversions);
    CHECK(be < 0.03, "rt final: recomeçado = um job novo com o cubo movido (blocos %.2f%%)", be * 100.0);
    // Ctrl+F12: keep holds the scene between frames, then gives it back
    rt_job_free(job);
    job = NULL;
    ok = rf_render(&s, keeper, &job, RF_REUSE, NULL, a, &t);
    bool held = ok && rt_view_lent(keeper);
    s.objects[2].loc.x -= 0.3f;
    scene_update_world(&s);
    ok = ok && rf_render(&s, keeper, &job, RF_REUSE, NULL, a, &t);
    if (job) rt_job_keep_scene(job, false);
    bool returned = ok && !rt_view_lent(keeper) && rt_view_has_scene(keeper);
    CHECK(held && returned, "rt final: Ctrl+F12 guarda a cena entre os quadros e devolve no fim");
    // another resolution: a new job is needed
    s.render.res_x = 160;
    CHECK(!rt_job_restart(job, &s, keeper, err, sizeof err), "rt final: outra resolução não recomeça o job");
    rt_job_free(job);
    rt_view_free(keeper);
    free(a);
    free(b);
    scene_clear(&s);
}

// The time limit: the frames stop at it (at least RT_FINAL_MIN_FRAMES), the image is the same render.
static void test_rt_final_budget(void) {
    static Scene s;
    rt_build_studio(&s, 320, 180);
    s.render.rt.final_frames = 4096;
    s.render.rt.final_time = 0.6f;
    char err[256] = "";
    RtView* keeper = rt_view_create(&g_gpu, err, sizeof err);
    size_t n = (size_t)320 * 180;
    float* a = malloc(n * 12);
    float* b = malloc(n * 12);
    RfTimes t, tr;
    RtJob* job = NULL;
    bool ok = keeper && a && b && rf_render(&s, keeper, &job, RF_BUDGET | RF_RESTART, NULL, a, &t); // converts
    ok = ok && rf_render(&s, keeper, &job, RF_BUDGET | RF_RESTART, NULL, a, &t);
    // the same number of frames without the limit (a path per pixel): the same image (long accumulations darken a little
    // in the half-float histories, with or without the limit: 640 frames 4% under 128)
    s.render.rt.final_frames = t.nframes - t.warmup > 1 ? t.nframes - t.warmup : 1;
    ok = ok && rf_render(&s, keeper, &job, 0, NULL, b, &tr);
    double be = ok ? rt_block_error(a, b, 320, 180, 8, 0.02) : 1.0, ma = ok ? rt_mean(a, n) : 0.0, mb = ok ? rt_mean(b, n) : 1.0;
    printf("  limite de 0,6 s: %d quadros em %.0f ms (os mesmos quadros sem limite: %.0f ms); blocos %.2f%%, média %.2f%%\n", t.nframes,
           t.start + t.shader + t.frames, tr.start + tr.shader + tr.frames, be * 100.0, (ma - mb) / mb * 100.0);
    CHECK(ok && t.nframes >= RT_FINAL_MIN_FRAMES && t.nframes < 4096 && t.start + t.shader + t.frames < 1500.0,
          "rt final: o limite de tempo para os quadros (%d quadros, %.0f ms)", t.nframes, t.start + t.shader + t.frames);
    CHECK(be < 0.04 && fabs(ma - mb) / mb < 0.02, "rt final: com o limite, a imagem dos mesmos quadros sem ele (blocos %.2f%%)", be * 100.0);
    rt_job_free(job);
    rt_view_free(keeper);
    free(a);
    free(b);
    scene_clear(&s);
}

// .tlend v87: the time limit goes and comes back; a file without the line opens with the default.
static void test_rt_final_file(void) {
    static Scene s, r;
    View3D v;
    scene_init_default(&s);
    view3d_init(&v);
    s.render.rt.final_time = 2.5f;
    char err[256] = "";
    const char* path = "rt_final_v87.tlend";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err) && scene_load_file(&r, &v, path, err, sizeof err);
    CHECK(ok && fabsf(r.render.rt.final_time - 2.5f) < 1e-6f, "rt final: .tlend v87 guarda o tempo do render final (%.2f)",
          ok ? r.render.rt.final_time : -1.0f);
    scene_clear(&r);
    // the line removed: the default
    FILE* f = tl_fopen(path, "rb");
    char* text = NULL;
    if (f) {
        fseek(f, 0, SEEK_END);
        long len = ftell(f);
        fseek(f, 0, SEEK_SET);
        text = calloc((size_t)len + 1, 1);
        if (text && fread(text, 1, (size_t)len, f) != (size_t)len) text[0] = 0;
        fclose(f);
    }
    char* line = text ? strstr(text, "realtime4 ") : NULL;
    if (line) {
        char* end = strchr(line, '\n');
        char* rest = end ? end + 1 : line + strlen(line);
        memmove(line, rest, strlen(rest) + 1);
        f = tl_fopen(path, "wb");
        if (f) {
            fwrite(text, 1, strlen(text), f);
            fclose(f);
        }
    }
    ok = line && scene_load_file(&r, &v, path, err, sizeof err);
    CHECK(ok && r.render.rt.final_time == 0.0f, "rt final: sem a linha realtime4, o padrão (sem limite desde a v100)");
    free(text);
    scene_clear(&r);
    scene_clear(&s);
}

// The viewport's automatic resolution (relatório #88): far over the budget it gets there in one or two steps, near it
// it lands near the 5 ms target, and it stays within 0.5..1.
static void test_rt_auto_scale(void) {
    printf("-- Tempo real: resolução automática\n");
    float s = 1.0f;
    int steps = 0;
    while (s > 0.5f && steps < 20) { // a close-up that costs 30 ms at full size: the cost follows the area
        double ms = 30.0 * (double)s * (double)s;
        if (ms <= 7.5) break;
        s = rt_auto_scale_step(s, ms);
        steps++;
    }
    CHECK(steps <= 3 && 30.0 * s * s <= 7.5 + 1e-6, "30 ms em tela cheia: %d passo(s) até %.3f (%.1f ms)", steps, s, 30.0 * s * s);
    float s2 = rt_auto_scale_step(0.75f, 8.0), ms2 = 8.0f * (s2 / 0.75f) * (s2 / 0.75f);
    CHECK(ms2 > 3.5f && ms2 <= 7.5f, "um pouco acima (8 ms): para perto do alvo (0.75 -> %.4f, %.1f ms)", s2, ms2);
    CHECK(rt_auto_scale_step(0.5f, 100.0) == 0.5f && rt_auto_scale_step(1.0f, 1.0) == 1.0f, "fica entre 0.5 e 1");
    CHECK(rt_auto_scale_step(0.5f, 2.0) > 0.5f, "abaixo do alvo: volta a subir");
    // the view still (camera and scene): the full resolution after a moment, whatever the GPU time (without DLSS the
    // TSR at 50% kept 59% of the native sharpness: a heavy scene stayed blurred); moving again, back by the GPU time
    CHECK(rt_auto_scale_next(0.5f, 30.0, 0.5) == 1.0f, "parada 0,5 s com 30 ms: resolução cheia");
    CHECK(rt_auto_scale_next(0.5f, 30.0, 0.1) == 0.5f, "acabou de parar (0,1 s): fica como está");
    CHECK(rt_auto_scale_next(1.0f, 30.0, 0.0) < 0.7f, "mexendo de novo com 30 ms: desce num passo (%.3f)", rt_auto_scale_next(1.0f, 30.0, 0.0));
    CHECK(rt_auto_scale_next(0.75f, 0.0, 0.0) == 0.75f, "sem tempo medido: fica");
}

// M8a: a scene prewarmed in two calls (the second on another thread, while this one converts the scene again) gives the
// first final render the image a plain conversion gives, without converting in the job.
static int prewarm_thread(void* arg) {
    rt_prewarm_work(arg);
    return 0;
}

static void test_rt_final_prewarm(void) {
    static Scene s;
    rt_build_studio(&s, 192, 108);
    s.render.rt.final_frames = 24;
    char err[256] = "";
    size_t n = (size_t)192 * 108;
    float* a = malloc(n * 12);
    float* b = malloc(n * 12);
    RfTimes t;
    // the plain way: the keeper is empty, the job converts
    RtView* keeper = rt_view_create(&g_gpu, err, sizeof err);
    RtJob* job = NULL;
    bool ok = keeper && a && b && rf_render(&s, keeper, &job, RF_RESTART, NULL, a, &t);
    RtStats plain;
    memset(&plain, 0, sizeof plain);
    if (ok && rt_job_view(job)) rt_view_stats(rt_job_view(job), &plain);
    if (job) rt_job_free(job);
    if (keeper) rt_view_free(keeper);
    // prewarmed: the scene's part here, the rest on another thread while this one converts the scene once more
    RtPrewarm* pw = rt_prewarm_begin(&s, err, sizeof err);
    RtView* early = rt_view_create(&g_gpu, err, sizeof err);
    RtPrewarm* unfinished = rt_prewarm_begin(&s, err, sizeof err);
    CHECK(pw && unfinished && early && !rt_view_set_prewarmed(early, &s, unfinished, err, sizeof err) && !rt_view_has_scene(early),
          "pré-aquecimento: sem a segunda parte feita a vista não o aceita");
    if (early) rt_view_free(early);
    TlThread* th = pw ? tl_thread_start(prewarm_thread, pw) : NULL;
    RenderScene rs;
    bool beside = render_scene_build(&s, &rs, err, sizeof err);
    if (beside) render_scene_free(&rs);
    if (th) tl_thread_join(th);
    CHECK(th && beside && rt_prewarm_ms(pw) > 0.0, "pré-aquecimento: a segunda parte roda em outra thread enquanto esta converte a cena");
    RtView* keeper2 = rt_view_create(&g_gpu, err, sizeof err);
    bool took = keeper2 && th && rt_view_set_prewarmed(keeper2, &s, pw, err, sizeof err);
    RtStats pre;
    memset(&pre, 0, sizeof pre);
    if (took) rt_view_stats(keeper2, &pre);
    CHECK(took && rt_view_has_scene(keeper2) && pre.triangles == plain.triangles && pre.clusters == plain.clusters && plain.triangles > 0,
          "pré-aquecimento: a vista recebe a mesma cena (%u triângulos, %u grupos)", pre.triangles, pre.clusters);
    RtJob* job2 = NULL;
    ok = ok && took && rf_render(&s, keeper2, &job2, RF_RESTART, NULL, b, &t);
    RtStats st2;
    memset(&st2, 0, sizeof st2);
    if (ok && rt_job_view(job2)) rt_view_stats(rt_job_view(job2), &st2);
    double be = ok ? rt_block_error(a, b, 192, 108, 8, 0.02) : 1.0;
    CHECK(ok && st2.conversions == 0, "pré-aquecimento: o primeiro render final não converte a cena (%d conversões)", st2.conversions);
    CHECK(be < 0.03, "pré-aquecimento: a imagem é a de uma conversão comum (blocos %.2f%%)", be * 100.0);
    if (job2) rt_job_free(job2);
    if (keeper2) rt_view_free(keeper2);
    free(a);
    free(b);
    scene_clear(&s);
}

// M8b: a second F12 with DLSS on. The way it was: a new job, a new view and a new DLSS feature. Now: the job restarted
// with its feature (the app's render_start_now when the DLSS settings did not change). Times both and compares the
// images. Returns false when DLSS is not available here.

static RtJob* rf_dlss_start(Scene* s, RtView* keeper, DlssMode mode, DlssQuality q, DlssRt** d) {
    char err[256] = "";
    RtJob* j = rt_job_start_lent(&g_gpu, s, NULL, keeper, err, sizeof err);
    if (!j) return NULL;
    if (!getenv("TLENDER_RT_NO_BUDGET")) rt_job_set_time_budget(j, s->render.rt.final_time);
    *d = dlss_rt_create(mode, q);
    if (*d) {
        RenderStatus st;
        rt_job_status(j, &st);
        int iw = 0, ih = 0;
        dlss_render_size(mode, q, st.width, st.height, &iw, &ih);
        rt_view_set_upscaler(rt_job_view(j), dlss_rt_engine_hook, *d, mode == DLSS_MODE_RR);
        rt_job_set_internal(j, iw, ih);
    }
    return j;
}

static void rf_dlss_free(RtJob* j, DlssRt* d) {
    if (d) {
        rt_view_idle(rt_job_view(j));
        dlss_rt_free(d, g_gpu.device);
    }
    rt_job_free(j);
}

static bool rf_dlss_second_f12(Scene* s, DlssMode mode, RfDlss* out) {
    memset(out, 0, sizeof *out);
    if (!dlss_available(DLSS_MODE_SR) && !dlss_available(DLSS_MODE_RR)) dlss_init(g_gpu.instance, g_gpu.gpu, g_gpu.device, "tlender_tests_ngx");
    if (!dlss_available(mode)) return false;
    char err[256] = "";
    int w = s->render.res_x * s->render.res_percent / 100, h = s->render.res_y * s->render.res_percent / 100;
    size_t px = (size_t)w * h;
    float* a = malloc(px * 12);
    float* b = malloc(px * 12);
    RtView* keeper = rt_view_create(&g_gpu, err, sizeof err);
    DlssRt* d = NULL;
    bool ok = a && b && keeper;
    // the first F12 (converts the scene, makes the feature), then the second as it was: everything made again
    RtJob* j = ok ? rf_dlss_start(s, keeper, mode, DLSS_QUALITY_QUALITY, &d) : NULL;
    ok = ok && j && d;
    if (ok) rf_run(j, false);
    if (j) rf_dlss_free(j, d);
    d = NULL;
    double t0 = tl_time_seconds();
    j = ok ? rf_dlss_start(s, keeper, mode, DLSS_QUALITY_QUALITY, &d) : NULL;
    ok = ok && j && d;
    if (ok) {
        rf_run(j, false);
        rt_job_read(j, a, NULL, NULL);
        out->fresh_ms = (tl_time_seconds() - t0) * 1000.0;
        out->evals_fresh = dlss_rt_evaluations(d);
        RtJobTimes jt;
        rt_job_times(j, &jt);
        out->frames_fresh = jt.frames;
    }
    // the second F12 now: the same job and feature, restarted
    int before = d ? dlss_rt_evaluations(d) : 0;
    t0 = tl_time_seconds();
    bool restarted = ok && rt_job_restart(j, s, keeper, err, sizeof err);
    if (restarted) {
        if (!getenv("TLENDER_RT_NO_BUDGET")) rt_job_set_time_budget(j, s->render.rt.final_time);
        rf_run(j, false);
        rt_job_read(j, b, NULL, NULL);
        RtJobTimes jt;
        rt_job_times(j, &jt);
        out->frames_restart = jt.frames;
        out->restart_ms = (tl_time_seconds() - t0) * 1000.0;
        out->evals_restart = dlss_rt_evaluations(d) - before;
        out->block = rt_block_error(b, a, w, h, 8, 0.02);
        out->mean = fabs(rt_mean(b, px) - rt_mean(a, px)) / rt_mean(a, px);
    }
    if (j) rf_dlss_free(j, d);
    if (keeper) rt_view_free(keeper);
    free(a);
    free(b);
    return restarted;
}

static void test_rt_final_dlss_restart(void) {
    static Scene s;
    rt_build_studio(&s, 640, 360);
    s.render.rt.final_frames = 24;
    RfDlss r;
    const DlssMode modes[2] = { DLSS_MODE_RR, DLSS_MODE_SR };
    const char* names[2] = { "RR", "SR" };
    bool any = false;
    for (int m = 0; m < 2; m++) {
        if (!rf_dlss_second_f12(&s, modes[m], &r)) {
            printf("  DLSS %s: indisponível aqui ou não recomeçou (%s)\n", names[m], dlss_status());
            continue;
        }
        any = true;
        printf("  segundo F12 com DLSS %s (640x360): job novo %.0f ms, job reaproveitado %.0f ms; imagem: blocos %.2f%%, média %.2f%%\n", names[m],
               r.fresh_ms, r.restart_ms, r.block * 100.0, r.mean * 100.0);
        CHECK(r.evals_restart > 0 && r.evals_fresh > 0, "rt final: o DLSS %s roda no job reaproveitado (%d quadros)", names[m], r.evals_restart);
        CHECK(r.restart_ms < r.fresh_ms, "rt final: o segundo F12 com DLSS %s é mais rápido reaproveitando o job (%.0f ms contra %.0f ms)", names[m],
              r.restart_ms, r.fresh_ms);
        CHECK(r.block < 0.06 && r.mean < 0.03, "rt final: com DLSS %s a imagem do job reaproveitado é a de um job novo (blocos %.2f%%, média %.2f%%)",
              names[m], r.block * 100.0, r.mean * 100.0);
    }
    if (!any) printf("  (sem DLSS nesta máquina: o reaproveitamento com DLSS não foi medido)\n");
    scene_clear(&s);
}

// A short animation (the sphere walking past a still camera) through Ctrl+F12's restarted job, with and without the
// temporal denoise (rt_job_set_temporal): the still pixels' change from frame to frame (the blinking noise) and each
// frame against a converged render of its pose, on the still pixels and on the moving ones (trails).
typedef struct RfAnim {
    double flicker, err_still, err_moving;
} RfAnim;

static void rf_anim_pose(Scene* s, int k) {
    s->objects[3].loc = v3(1.2f - 0.12f * (float)k, -0.2f, 0.8f); // rt_build_studio's sphere
    scene_update_world(s);
    scene_evaluate(s, -1);
}

static float rf_anim_disp(const float* c) { // display-like luminance
    float l = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
    return l / (1.0f + l);
}

static bool rf_anim_run(Scene* s, bool temporal, int frames, float** img) {
    char err[256] = "";
    RtView* keeper = rt_view_create(&g_gpu, err, sizeof err);
    RtJob* j = NULL;
    bool ok = keeper != NULL;
    for (int k = 0; ok && k < frames; k++) {
        rf_anim_pose(s, k);
        if (!j) {
            j = rt_job_start_lent(&g_gpu, s, NULL, keeper, err, sizeof err);
            if (j) rt_job_keep_scene(j, true);
        } else if (!rt_job_restart(j, s, NULL, err, sizeof err)) ok = false;
        ok = ok && j;
        if (!ok) break;
        rt_job_set_temporal(j, temporal && k > 0);
        rf_run(j, false);
        rt_job_read(j, img[k], NULL, NULL);
    }
    rt_job_free(j);
    if (keeper) rt_view_free(keeper);
    return ok;
}

static void test_rt_final_temporal_anim(void) {
    static Scene s;
    enum { N = 8 };
    const int W = 320, H = 180;
    rt_build_studio(&s, W, H);
    size_t px = (size_t)W * H;
    float *img[2][N], *ref[N];
    bool ok = true;
    for (int k = 0; k < N; k++) {
        ref[k] = malloc(px * 12);
        img[0][k] = malloc(px * 12);
        img[1][k] = malloc(px * 12);
        ok = ok && ref[k] && img[0][k] && img[1][k];
    }
    // the converged frames: 512 frames each, a fresh job per pose
    s.render.rt.final_frames = 512;
    for (int k = 0; ok && k < N; k++) {
        char err[256] = "";
        rf_anim_pose(&s, k);
        RtJob* j = rt_job_start(&g_gpu, &s, NULL, err, sizeof err);
        ok = j != NULL;
        if (j) {
            rf_run(j, false);
            rt_job_read(j, ref[k], NULL, NULL);
            rt_job_free(j);
        }
    }
    s.render.rt.final_frames = 16; // a quick animation render: the noise left shows
    for (int m = 0; ok && m < 2; m++) ok = rf_anim_run(&s, m == 1, N, img[m]);
    CHECK(ok, "rt temporal: renders");
    RfAnim r[2];
    memset(r, 0, sizeof r);
    if (ok) {
        uint8_t* still = malloc(px);
        long ns = 0, nm = 0;
        for (size_t p = 0; still && p < px; p++) { // still: the converged frames agree there over the whole animation
            bool st = true;
            for (int k = 1; k < N && st; k++) st = fabsf(rf_anim_disp(ref[k] + p * 3) - rf_anim_disp(ref[k - 1] + p * 3)) < 0.004f;
            still[p] = st;
            ns += st, nm += !st;
        }
        for (int m = 0; still && m < 2; m++) {
            double fl = 0.0, es = 0.0, em = 0.0;
            for (int k = 0; k < N; k++)
                for (size_t p = 0; p < px; p++) {
                    double e = fabs(rf_anim_disp(img[m][k] + p * 3) - rf_anim_disp(ref[k] + p * 3));
                    if (still[p]) es += e;
                    else em += e;
                    if (k > 0 && still[p]) fl += fabs(rf_anim_disp(img[m][k] + p * 3) - rf_anim_disp(img[m][k - 1] + p * 3));
                }
            r[m].flicker = ns ? fl / ((double)ns * (N - 1)) : 0.0;
            r[m].err_still = ns ? es / ((double)ns * N) : 0.0;
            r[m].err_moving = nm ? em / ((double)nm * N) : 0.0;
            printf("  animação (%d quadros de 16, %s): pisca nos pixels parados %.5f; erro contra o convergido: parados %.5f, "
                   "no que se move %.5f\n", N, m ? "denoise temporal" : "cada quadro sozinho", r[m].flicker, r[m].err_still,
                   r[m].err_moving);
        }
        printf("    %ld pixels parados, %ld mudam\n", ns, nm);
        if (getenv("TLENDER_RT_PNG"))
            for (int k = 0; k < N; k += N - 1) {
                char p1[96];
                snprintf(p1, sizeof p1, "rt_anim_%d_sozinho.png", k);
                rt_save_png(p1, img[0][k], W, H);
                snprintf(p1, sizeof p1, "rt_anim_%d_temporal.png", k);
                rt_save_png(p1, img[1][k], W, H);
                snprintf(p1, sizeof p1, "rt_anim_%d_ref.png", k);
                rt_save_png(p1, ref[k], W, H);
            }
        free(still);
        CHECK(r[1].flicker < 0.7 * r[0].flicker, "rt temporal: o ruído pisca menos nos pixels parados (%.5f contra %.5f)",
              r[1].flicker, r[0].flicker);
        CHECK(r[1].err_still <= r[0].err_still, "rt temporal: os parados mais perto do convergido (%.5f contra %.5f)", r[1].err_still,
              r[0].err_still);
        CHECK(r[1].err_moving < 1.25 * r[0].err_moving + 1e-3, "rt temporal: sem rastro no que se move (%.5f contra %.5f)",
              r[1].err_moving, r[0].err_moving);
    }
    for (int k = 0; k < N; k++) free(ref[k]), free(img[0][k]), free(img[1][k]);
    scene_clear(&s);
}

static void test_rt_final_all(void) {
    printf("== Tempo real: render final rápido e DLSS sem vaga-lumes (0.11) ==\n");
    test_rt_final_file();
    test_rt_auto_scale();
    if (!g_gpu_ok) {
        printf("  (sem GPU com ray tracing: pulado)\n");
        return;
    }
    rt_test_device();
    rt_wait_modules();
    test_rt_final_restart();
    test_rt_final_budget();
    test_rt_final_prewarm();
    test_rt_final_dlss_restart();
    test_rt_final_temporal_anim();
    printf("  pixels quentes por quadro (cena de demonstração 640x360):\n");
    rf_hot_all(640, 360, true);
}

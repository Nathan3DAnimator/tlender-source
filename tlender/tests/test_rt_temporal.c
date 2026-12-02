// The Real-Time engine's upscalers and temporal accumulation (0.10): every upscale mode (native, the TSR at a lower
// shading resolution, DLSS Super Resolution and Ray Reconstruction through the app's hook) gives an image close to the
// native one, never black; and a camera moving through a lit scene, frame by frame against a converged render of each
// pose (the ghosting). Included by test_core.c after test_realtime.c and test_dlss.c (their helpers, CHECK, g_gpu).

#include "dlss_rt.h"

// A studio with what leaves trails: a bright emissive cube, a glossy sphere and floor, the point light.
static void rt_temporal_scene(Scene* s, int w, int h) {
    rt_build_studio(s, w, h);
    int m = scene_add_material(s, "Brilho");
    NodeTree* t = s->materials[m].tree;
    int out = nodetree_surface_principled(t);
    if (out >= 0) {
        Node* n = &t->nodes[out];
        int k = rt_sock(n->type, "Emission Color"), st = rt_sock(n->type, "Emission Strength");
        if (k >= 0) n->in[k][0] = 1.0f, n->in[k][1] = 0.8f, n->in[k][2] = 0.5f;
        if (st >= 0) n->in[st][0] = 8.0f;
    }
    rt_slot(s, 2, m); // the cube
    int g = rt_principled(s, "Cromo", 0.9f, 0.9f, 0.9f, 1.0f, 0.15f, 0.0f);
    rt_slot(s, 3, g); // the sphere
    int f = rt_principled(s, "Chão", 0.5f, 0.5f, 0.5f, 0.0f, 0.25f, 0.0f);
    rt_slot(s, 0, f);
    scene_evaluate(s, -1);
}

// The camera of pose k of a lateral pan with a turn (about 3 output pixels per frame at 256 px); the scene's camera
// object comes back where it was.
static void rt_temporal_pose(Scene* s, int k, int w, int h, RenderCamera* cam) {
    int ci = render_find_camera(s);
    Object* c = &s->objects[ci];
    vec3 loc = c->loc, rot = c->rot;
    c->loc.x += 0.06f * (float)k;
    c->rot.z += 0.006f * (float)k;
    scene_update_world(s);
    render_camera_from_scene(s, ci, w, h, cam);
    c->loc = loc, c->rot = rot;
    scene_update_world(s);
}

typedef struct RtUpMode {
    const char* name;
    int pct;   // shading percentage of the TSR (100: native)
    int dlss;  // 0 none, 1 RR, 2 SR (DLSS_RT_*)
    int back;  // then DLSS off: the TSR from what DLSS left
    int still; // the motion test with a still camera (the noise floor)
} RtUpMode;

// One mode: a still view rendered for `frames` frames, its HDR image. evals: frames DLSS wrote.
static bool rt_upscale_still(Scene* s, const RtUpMode* m, int frames, float* out, int* evals, char* why, size_t why_cap) {
    RenderCamera cam;
    RtFrameParams fp;
    int w = s->render.res_x, h = s->render.res_y;
    RtView* v = rt_test_view(s, &cam, w, h, &fp);
    *evals = 0;
    why[0] = 0;
    if (!v) return false;
    DlssRt* d = NULL;
    DlssMode dm = m->dlss == DLSS_RT_RR ? DLSS_MODE_RR : DLSS_MODE_SR;
    if (m->dlss) {
        d = dlss_rt_create(dm, DLSS_QUALITY_PERFORMANCE);
        rt_view_set_upscaler(v, dlss_rt_engine_hook, d, dm == DLSS_MODE_RR);
        dlss_render_size(dm, DLSS_QUALITY_PERFORMANCE, w, h, &fp.internal_w, &fp.internal_h);
    } else {
        fp.internal_w = (w * m->pct + 50) / 100;
        fp.internal_h = (h * m->pct + 50) / 100;
    }
    bool ok = rt_view_render_still(v, &fp, frames, out);
    if (d) {
        *evals = dlss_rt_evaluations(d);
        snprintf(why, why_cap, "%s", dlss_rt_error(d));
        rt_view_idle(v);
        if (m->back) { // DLSS turned off: the TSR again, at the native resolution, from the output DLSS left
            rt_view_set_upscaler(v, NULL, NULL, false);
            fp.internal_w = w, fp.internal_h = h;
            ok = ok && rt_view_render_still(v, &fp, frames, out);
            rt_view_idle(v);
        }
        dlss_rt_free(d, g_gpu.device);
    }
    rt_view_free(v);
    return ok;
}

static bool rt_finite(const float* a, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (!isfinite(a[i])) return false;
    return true;
}

// The sharpness of an image: the mean squared step of luminance between neighbors, in a display-like space (x / (1 + x))
static double rt_sharpness(const float* a, int w, int h) {
    double s = 0.0;
    long n = 0;
    for (int y = 0; y + 1 < h; y++)
        for (int x = 0; x + 1 < w; x++) {
            const float* p[3] = { a + ((size_t)y * w + x) * 3, a + ((size_t)y * w + x + 1) * 3, a + ((size_t)(y + 1) * w + x) * 3 };
            double l[3];
            for (int k = 0; k < 3; k++) {
                double t[3];
                for (int q = 0; q < 3; q++) t[q] = p[k][q] / (1.0 + p[k][q]);
                l[k] = 0.2126 * t[0] + 0.7152 * t[1] + 0.0722 * t[2];
            }
            s += (l[1] - l[0]) * (l[1] - l[0]) + (l[2] - l[0]) * (l[2] - l[0]);
            n++;
        }
    return n ? s / (double)n : 0.0;
}

static void test_rt_upscalers(void) {
    static Scene s;
    const int W = 320, H = 180;
    rt_temporal_scene(&s, W, H);
    if (!dlss_available(DLSS_MODE_SR) && !dlss_available(DLSS_MODE_RR))
        dlss_init(g_gpu.instance, g_gpu.gpu, g_gpu.device, "tlender_tests_ngx");
    size_t n = (size_t)W * H * 3;
    float* ref = malloc(n * 4);
    float* img = malloc(n * 4);
    int evals = 0;
    char why[200];
    RtUpMode native = { "nativo", 100, 0 };
    bool ok = ref && img && rt_upscale_still(&s, &native, 48, ref, &evals, why, sizeof why);
    double mref = ok ? rt_mean(ref, (size_t)W * H) : 0.0;
    CHECK(ok && mref > 0.02, "rt upscale: the native image is lit (mean %.4f)", mref);
    const RtUpMode modes[] = { { "TSR 50%", 50, 0 }, { "TSR 67%", 67, 0 }, { "DLSS Super Resolution", 100, DLSS_RT_SR },
                               { "DLSS Ray Reconstruction", 100, DLSS_RT_RR }, { "DLSS RR e depois o TSR", 100, DLSS_RT_RR, 1 } };
    for (int i = 0; ok && i < (int)(sizeof modes / sizeof modes[0]); i++) {
        const RtUpMode* m = &modes[i];
        if (m->dlss && !dlss_available(m->dlss == DLSS_RT_RR ? DLSS_MODE_RR : DLSS_MODE_SR)) {
            printf("  %s: indisponível (%s)\n", m->name, dlss_status());
            continue;
        }
        bool r = rt_upscale_still(&s, m, 48, img, &evals, why, sizeof why);
        double mean = r ? rt_mean(img, (size_t)W * H) : 0.0, be = r ? rt_block_error(img, ref, W, H, 8, 0.02) : 1.0;
        bool fin = r && rt_finite(img, n);
        double sharp = r ? rt_sharpness(img, W, H) / fmax(rt_sharpness(ref, W, H), 1e-12) : 0.0;
        printf("  %s: média %.4f (nativo %.4f), blocos 8x8 %.1f%%, nitidez %.0f%% da nativa\n", m->name, mean, mref, be * 100.0,
               sharp * 100.0);
        if (m->dlss) printf("    DLSS avaliou %d de 48 quadros%s%s\n", evals, why[0] ? ": " : "", why);
        if (getenv("TLENDER_RT_PNG")) {
            char p[96];
            snprintf(p, sizeof p, "rt_upscale_%d.png", i);
            rt_save_png(p, img, W, H);
            if (i == 0) rt_save_png("rt_upscale_native.png", ref, W, H);
        }
        CHECK(r && fin, "rt upscale %s: renders, no NaN", m->name);
        CHECK(mean > 0.8 * mref && mean < 1.2 * mref, "rt upscale %s: not black, the native brightness (%.4f x %.4f)", m->name,
              mean, mref);
        CHECK(be < 0.12, "rt upscale %s: close to the native image (blocks %.1f%%)", m->name, be * 100.0);
        if (m->dlss) CHECK(evals >= 40, "rt upscale %s: DLSS made the image (%d of 48 frames)", m->name, evals);
    }
    free(ref);
    free(img);
    scene_clear(&s);
}

// A camera moving through the scene: each frame of the viewport against a converged render of the same pose. err: the
// mean relative error over the frames; ghost: the mean fraction of pixels clearly off (trails, smears).
static void rt_temporal_motion(const RtUpMode* m, int frames, double* err, double* worst, double* ghost) {
    static Scene s;
    const int W = 256, H = 144;
    rt_temporal_scene(&s, W, H);
    *err = *worst = *ghost = 1.0;
    RenderCamera cam;
    RtFrameParams fp;
    RtView* v = rt_test_view(&s, &cam, W, H, &fp);
    RtView* rv = rt_test_view(&s, &cam, W, H, &(RtFrameParams){ 0 });
    if (!v || !rv) {
        if (v) rt_view_free(v);
        if (rv) rt_view_free(rv);
        scene_clear(&s);
        return;
    }
    DlssRt* d = NULL;
    if (m->dlss) {
        DlssMode dm = m->dlss == DLSS_RT_RR ? DLSS_MODE_RR : DLSS_MODE_SR;
        d = dlss_rt_create(dm, DLSS_QUALITY_PERFORMANCE);
        rt_view_set_upscaler(v, dlss_rt_engine_hook, d, dm == DLSS_MODE_RR);
    }
    size_t n = (size_t)W * H * 3;
    float* a = malloc(n * 4);
    float* b = malloc(n * 4);
    double se = 0.0, sg = 0.0;
    int counted = 0;
    *worst = 0.0;
    // 24 frames at the first pose (as one looks before orbiting), at the resolution of the motion, then the motion
    for (int k = -24; k <= frames; k++) {
        RenderCamera c;
        rt_temporal_pose(&s, m->still || k < 0 ? 0 : k, W, H, &c);
        fp.cam = c;
        if (d) dlss_render_size(dlss_rt_mode(d), DLSS_QUALITY_PERFORMANCE, W, H, &fp.internal_w, &fp.internal_h);
        else { // pct < 0: the shading resolution changing while the camera moves (the automatic one does)
            int pct = m->pct > 0 ? m->pct : k > 0 && (k / 5) % 2 ? 75 : 88;
            fp.internal_w = (W * pct + 50) / 100, fp.internal_h = (H * pct + 50) / 100;
        }
        rt_view_frame(v, &fp);
        if (k <= 0 || k % 4 != 0) continue; // every 4th frame of the motion against its reference
        rt_view_read_hdr(v, a);
        // the reference: a still view at this pose, a fresh history (the scene converted once)
        RtFrameParams rf;
        memset(&rf, 0, sizeof rf);
        rf.cam = c;
        rf.set = s.render.rt;
        rf.view = render_color_view(&s.render);
        char e[256] = "";
        rt_view_set_scene(rv, &s, &c, e, sizeof e);
        rt_view_render_still(rv, &rf, 64, b);
        double sum = 0.0, ref = 0.0;
        int off = 0;
        for (size_t p = 0; p < n / 3; p++) {
            // in a display-like space (x / (1 + x)): the bright emitter must not weigh as much as the whole rest
            double ta[3], tb[3];
            for (int q = 0; q < 3; q++) ta[q] = a[p * 3 + q] / (1.0 + a[p * 3 + q]), tb[q] = b[p * 3 + q] / (1.0 + b[p * 3 + q]);
            double la = 0.2126 * ta[0] + 0.7152 * ta[1] + 0.0722 * ta[2], lb = 0.2126 * tb[0] + 0.7152 * tb[1] + 0.0722 * tb[2];
            off += fabs(la - lb) > 0.04 + 0.1 * lb;
            for (int q = 0; q < 3; q++) sum += fabs(ta[q] - tb[q]), ref += tb[q];
        }
        double fe = ref > 0.0 ? sum / ref : 1.0;
        se += fe;
        sg += (double)off / (double)(n / 3);
        *worst = fmax(*worst, fe);
        counted++;
        if (getenv("TLENDER_RT_PNG") && k == frames) {
            char p1[96];
            snprintf(p1, sizeof p1, "rt_motion_%s.png", m->dlss ? (m->dlss == DLSS_RT_RR ? "rr" : "sr") : m->still ? "still" : m->pct < 0 ? "var" : m->pct < 100 ? "tsr" : "native");
            rt_save_png(p1, a, W, H);
            float* dd = malloc(n * 4); // the difference, 4x
            if (dd) {
                for (size_t q = 0; q < n; q++) dd[q] = 4.0f * fabsf(a[q] / (1.0f + a[q]) - b[q] / (1.0f + b[q]));
                p1[strlen(p1) - 4] = 0;
                strcat(p1, "_diff.png");
                rt_save_png(p1, dd, W, H);
                free(dd);
            }
            rt_save_png("rt_motion_ref.png", b, W, H);
        }
    }
    *err = counted ? se / counted : 1.0;
    *ghost = counted ? sg / counted : 1.0;
    if (d) {
        rt_view_idle(v);
        dlss_rt_free(d, g_gpu.device);
    }
    free(a);
    free(b);
    rt_view_free(v);
    rt_view_free(rv);
    scene_clear(&s);
}

static void test_rt_temporal_motion(void) {
    const RtUpMode modes[] = { { "parada (o ruído)", 100, 0, 0, 1 }, { "nativo", 100, 0 }, { "TSR 50%", 50, 0 },
                               { "resolução variável", -1, 0 }, { "DLSS SR", 100, DLSS_RT_SR }, { "DLSS RR", 100, DLSS_RT_RR } };
    for (int i = 0; i < (int)(sizeof modes / sizeof modes[0]); i++) {
        const RtUpMode* m = &modes[i];
        if (m->dlss && !dlss_available(m->dlss == DLSS_RT_RR ? DLSS_MODE_RR : DLSS_MODE_SR)) continue;
        double err, worst, ghost;
        rt_temporal_motion(m, 32, &err, &worst, &ghost);
        printf("  câmera (%s): erro médio por quadro %.1f%% (pior %.1f%%), pixels fora %.2f%%\n", m->name,
               err * 100.0, worst * 100.0, ghost * 100.0);
        CHECK(err < 1.0, "rt motion %s: renders (error %.1f%%)", m->name, err * 100.0);
    }
}

static void test_rt_temporal_all(void) {
    printf("== Tempo real: upscalers e acumulação temporal ==\n");
    if (!g_gpu_ok) {
        printf("  (sem GPU com ray tracing: pulado)\n");
        return;
    }
    rt_test_device();
    rt_wait_modules();
    test_rt_upscalers();
    test_rt_temporal_motion();
}

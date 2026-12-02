// DLSS (dlss.h, dlss_view.h): the path tracer's guides and the inputs built on the GPU (color equal to the job's
// mean, depth, normals, albedo, motion vectors against the analytic reprojection), the passthrough without DLSS, the
// fallback when DLSS cannot run, the .tlend v70 line and, with DLSS, Ray Reconstruction against a reference of many
// samples. Included by test_core.c (CHECK, g_gpu, add_camera). `tlender_tests dlss`; `bench-dlss [w] [h]`.

#include "dlss_view.h"
#include "viewport_denoise.h"
#include "dlss_rt.h"
#include "texstore.h"

// A small studio for the path tracer: floor, a red wall, a cube, a blue sphere and a point light.
static void dlss_build_studio(Scene* s, int w, int h) {
    scene_init_empty(s);
    int floor_o = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    s->objects[floor_o].scale = v3(6, 6, 1);
    int wall = scene_add_primitive(s, PRIM_PLANE, v3(0, 3, 2));
    s->objects[wall].rot = v3(TL_PI * 0.5f, 0, 0);
    s->objects[wall].scale = v3(6, 2, 1);
    s->objects[wall].color[0] = 0.8f, s->objects[wall].color[1] = 0.15f, s->objects[wall].color[2] = 0.1f;
    int cube = scene_add_primitive(s, PRIM_CUBE, v3(-1.0f, 0.5f, 0.75f));
    s->objects[cube].scale = v3(0.75f, 0.75f, 0.75f);
    s->objects[cube].rot = v3(0, 0, 0.4f);
    int sph = scene_add_uv_sphere(s, 48, 24, 0.8f, v3(1.2f, -0.2f, 0.8f));
    s->objects[sph].color[0] = 0.3f, s->objects[sph].color[1] = 0.5f, s->objects[sph].color[2] = 0.9f;
    int li = scene_add_light(s, v3(0.5f, -1.5f, 3.5f));
    s->objects[li].light_power_w = 600.0f;
    s->objects[li].light_radius = 0.3f;
    add_camera(s, v3(0, -6.5f, 3.0f), v3(TL_DEG2RAD(70.0f), 0, 0), 35.0f);
    s->render.res_x = w;
    s->render.res_y = h;
    s->render.res_percent = 100;
    s->render.world_color[0] = 0.05f, s->render.world_color[1] = 0.06f, s->render.world_color[2] = 0.08f;
    s->render.world_strength = 1.0f;
    s->render.view_transform = VIEW_STANDARD;
    s->render.denoise = 0;
    s->render.engine = RENDER_ENGINE_RT;
}

// A GPU job of the scene camera at w x h with the guides on, all its samples done.
static GpuRenderJob* dlss_job(Scene* s, int w, int h, int spp, RenderCamera* cam) {
    render_camera_from_scene(s, render_find_camera(s), w, h, cam);
    char err[256] = "";
    GpuRenderJob* j = gpu_render_create(&g_gpu, s, cam, spp, err, sizeof err);
    if (!j) {
        printf("  gpu_render_create: %s\n", err);
        return NULL;
    }
    gpu_render_set_guides(j, true);
    gpu_render_wait(j);
    return j;
}

static DlssViewFrame dlss_frame(GpuRenderJob* j, const RenderCamera* cam, int ow, int oh, bool dlss, bool reset) {
    DlssViewFrame f;
    memset(&f, 0, sizeof f);
    f.job = j;
    f.cam = *cam;
    f.out_w = ow;
    f.out_h = oh;
    ColorView cv = { VIEW_STANDARD, 0, 0.0f, 1.0f };
    f.view = cv;
    f.quality = DLSS_QUALITY_DLAA;
    f.dlss = dlss;
    f.reset = reset;
    return f;
}

static double dlss_rmse(const float* a, const float* b, size_t n3) {
    double s = 0.0;
    for (size_t i = 0; i < n3; i++) s += (double)(a[i] - b[i]) * (a[i] - b[i]);
    return sqrt(s / (double)n3);
}

static bool dlss_finite(const float* a, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (!isfinite(a[i])) return false;
    return true;
}

// The inputs of a passthrough frame: color = the job's mean, the guides sane, depth and normals where the scene is.
static void test_dlss_inputs(void) {
    Scene s;
    dlss_build_studio(&s, 96, 64);
    RenderCamera cam;
    GpuRenderJob* j = dlss_job(&s, 96, 64, 4, &cam);
    CHECK(j != NULL, "dlss: path tracer job with guides");
    char err[256] = "";
    DlssView* v = j ? dlss_view_create(&g_gpu, err, sizeof err) : NULL;
    CHECK(!j || v != NULL, "dlss: view created (%s)", err);
    if (j && v) {
        DlssViewFrame f = dlss_frame(j, &cam, 96, 64, false, true);
        CHECK(dlss_view_frame(v, &f), "dlss: passthrough frame submitted (%s)", dlss_view_error(v));
        CHECK(!dlss_view_used_dlss(v), "dlss: passthrough does not run DLSS");
        size_t px = 96 * 64;
        float* mean = malloc(px * 12);
        float* alb = malloc(px * 12);
        float* hdr = malloc(px * 12);
        float* in = malloc(px * 16);
        gpu_render_read(j, mean, alb, NULL);
        bool ok = dlss_view_read_hdr(v, hdr);
        CHECK(ok, "dlss: output read back");
        double worst = 0.0;
        for (size_t i = 0; ok && i < px * 3; i++) {
            double e = fabs(hdr[i] - mean[i]) / (fabs(mean[i]) + 0.01);
            if (e > worst) worst = e;
        }
        CHECK(ok && worst < 2e-3, "dlss: passthrough at the same size = the job's mean (worst %.2g, half floats)", worst);
        int w = 0, h = 0;
        CHECK(dlss_view_read_input(v, DLSS_INPUT_COLOR, in, &w, &h) && w == 96 && h == 64, "dlss: color input 96 x 64");
        // depth: finite, positive, the background far
        ok = dlss_view_read_input(v, DLSS_INPUT_DEPTH, in, NULL, NULL);
        int hits = 0, far_px = 0, bad = 0;
        for (size_t i = 0; ok && i < px; i++) {
            float z = in[i * 4];
            if (!isfinite(z) || z <= 0.0f) bad++;
            else if (z >= 1e4f) far_px++;
            else hits++;
        }
        printf("  profundidade: %d acertos, %d fundo, %d inválidos\n", hits, far_px, bad);
        CHECK(ok && bad == 0 && hits > (int)px / 2, "dlss: depth positive and finite, the scene covers the image (%d of %d)", hits,
              (int)px);
        // the floor at the bottom center: its linear depth is the camera's height over it along the view axis
        float zc = in[((size_t)60 * 96 + 48) * 4];
        vec3 fwd = v3_norm(cam.fwd);
        CHECK(zc > 1.0f && zc < 12.0f, "dlss: floor depth in front of the camera (%.2f m, view axis %.2f %.2f %.2f)", zc, fwd.x,
              fwd.y, fwd.z);
        // normals unit length (zero in the sky: the RR guide), roughness in 0..1
        ok = dlss_view_read_input(v, DLSS_INPUT_NORMAL, in, NULL, NULL);
        int nbad = 0, nsky = 0;
        for (size_t i = 0; ok && i < px; i++) {
            float l = sqrtf(in[i * 4] * in[i * 4] + in[i * 4 + 1] * in[i * 4 + 1] + in[i * 4 + 2] * in[i * 4 + 2]);
            if (l < 1e-4f) nsky++;
            else if (fabsf(l - 1.0f) > 0.02f || in[i * 4 + 3] < 0.0f || in[i * 4 + 3] > 1.0f) nbad++;
        }
        CHECK(ok && nbad == 0 && nsky <= far_px + (int)px / 50,
              "dlss: normals of unit length or zero in the sky, roughness in 0..1 (%d off, %d sky, %d background)", nbad, nsky, far_px);
        // floor normal at the bottom: +Z
        float nz = in[((size_t)60 * 96 + 48) * 4 + 2];
        CHECK(nz > 0.95f, "dlss: the floor's normal points up (%.3f)", nz);
        // albedo: diffuse + specular within 0..1, and their sum close to the path tracer's albedo guide
        float* spec = malloc(px * 16);
        ok = dlss_view_read_input(v, DLSS_INPUT_DIFFUSE, in, NULL, NULL) && dlss_view_read_input(v, DLSS_INPUT_SPECULAR, spec, NULL, NULL);
        double asum = 0.0, gsum = 0.0;
        int abad = 0;
        for (size_t i = 0; ok && i < px; i++)
            for (int k = 0; k < 3; k++) {
                float a = in[i * 4 + k], sp = spec[i * 4 + k];
                if (a < 0.0f || a > 1.0f || sp < 0.0f || sp > 1.0f) abad++;
                asum += a;
                gsum += alb[i * 3 + k];
            }
        printf("  albedo difuso médio %.3f, guia do path tracer %.3f\n", asum / (px * 3), gsum / (px * 3));
        CHECK(ok && abad == 0, "dlss: diffuse and specular albedo in 0..1 (%d off)", abad);
        CHECK(ok && asum > 0.3 * gsum && asum < 1.3 * gsum, "dlss: diffuse albedo near the path tracer's albedo guide");
        // the red wall reads red in the diffuse albedo (top center)
        size_t wi = ((size_t)14 * 96 + 48) * 4;
        CHECK(ok && in[wi] > 2.0f * in[wi + 2], "dlss: the red wall's diffuse albedo is red (%.2f %.2f %.2f)", in[wi], in[wi + 1],
              in[wi + 2]);
        // a reset frame has no motion
        ok = dlss_view_read_input(v, DLSS_INPUT_MOTION, in, NULL, NULL);
        double mmax = 0.0;
        for (size_t i = 0; ok && i < px; i++) mmax = fmax(mmax, fabs(in[i * 4]) + fabs(in[i * 4 + 1]));
        CHECK(ok && mmax == 0.0, "dlss: no motion vectors without history (%.3g)", mmax);
        CHECK(dlss_finite(hdr, px * 3), "dlss: no NaN in the output");
        free(spec);
        free(mean);
        free(alb);
        free(hdr);
        free(in);
    }
    dlss_view_free(v);
    gpu_render_free(j);
    scene_clear(&s);
}

// Motion vectors of a sideways camera move against the analytic reprojection, from the depth input.
static void test_dlss_motion(void) {
    Scene s;
    dlss_build_studio(&s, 96, 64);
    RenderCamera a;
    GpuRenderJob* j = dlss_job(&s, 96, 64, 1, &a);
    char err[256] = "";
    DlssView* v = j ? dlss_view_create(&g_gpu, err, sizeof err) : NULL;
    if (!j || !v) {
        CHECK(false, "dlss: motion test setup (%s)", err);
        dlss_view_free(v);
        gpu_render_free(j);
        scene_clear(&s);
        return;
    }
    DlssViewFrame f = dlss_frame(j, &a, 96, 64, false, true);
    bool ok = dlss_view_frame(v, &f);
    RenderCamera b = a;
    const float t = 0.25f; // the camera moves 25 cm to its right
    b.pos = v3_add(a.pos, v3_scale(v3_norm(a.right), t));
    gpu_render_restart(j, &b, 1);
    gpu_render_wait(j);
    f = dlss_frame(j, &b, 96, 64, false, false);
    ok = ok && dlss_view_frame(v, &f);
    CHECK(ok, "dlss: two frames with a camera move");
    size_t px = 96 * 64;
    float* depth = malloc(px * 16);
    float* mv = malloc(px * 16);
    ok = ok && dlss_view_read_input(v, DLSS_INPUT_DEPTH, depth, NULL, NULL) && dlss_view_read_input(v, DLSS_INPUT_MOTION, mv, NULL, NULL);
    int n = 0, bad = 0;
    double worst = 0.0, worst_y = 0.0;
    for (size_t i = 0; ok && i < px; i++) {
        float z = depth[i * 4];
        if (z >= 1e4f) continue;
        // a point at depth z seen from a camera t to the left lands t / (z half_w) * w / 2 pixels further right
        float expect = t / (z * b.half_w) * 96.0f * 0.5f;
        double e = fabs(mv[i * 4] - expect);
        // the hit is one jittered sample in the pixel: its depth and the pixel center differ by up to half a pixel
        if (e > 0.6 + 0.05 * expect) bad++;
        worst = fmax(worst, e);
        worst_y = fmax(worst_y, fabs(mv[i * 4 + 1]));
        n++;
    }
    printf("  vetores: %d pixels, pior erro em x %.3f px, pior y %.3f px\n", n, worst, worst_y);
    CHECK(ok && n > 1000 && bad < n / 50, "dlss: motion vectors match the reprojection (%d of %d off)", bad, n);
    CHECK(ok && worst_y < 0.75, "dlss: no vertical motion for a sideways move (%.3f px)", worst_y);
    free(depth);
    free(mv);
    dlss_view_free(v);
    gpu_render_free(j);
    scene_clear(&s);
}

// Passthrough to a larger output: the stretched image keeps the mean; the display image exists.
static void test_dlss_upscale_passthrough(void) {
    Scene s;
    dlss_build_studio(&s, 80, 48);
    RenderCamera cam;
    GpuRenderJob* j = dlss_job(&s, 80, 48, 4, &cam);
    char err[256] = "";
    DlssView* v = j ? dlss_view_create(&g_gpu, err, sizeof err) : NULL;
    if (j && v) {
        DlssViewFrame f = dlss_frame(j, &cam, 160, 96, false, true);
        bool ok = dlss_view_frame(v, &f);
        int w = 0, h = 0;
        uint32_t serial = 0;
        VkImageView iv = dlss_view_output(v, &w, &h, &serial);
        CHECK(ok && iv && w == 160 && h == 96 && serial > 0, "dlss: display image at the output size (%d x %d)", w, h);
        float* mean = malloc(80 * 48 * 12);
        float* hdr = malloc(160 * 96 * 12);
        gpu_render_read(j, mean, NULL, NULL);
        ok = ok && dlss_view_read_hdr(v, hdr);
        double ma = 0, mb = 0;
        for (int i = 0; i < 80 * 48 * 3; i++) ma += mean[i];
        for (int i = 0; i < 160 * 96 * 3; i++) mb += hdr[i];
        ma /= 80 * 48 * 3;
        mb /= 160 * 96 * 3;
        CHECK(ok && fabs(ma - mb) < 0.02 * ma + 1e-4, "dlss: the stretched image keeps the mean (%.4f x %.4f)", ma, mb);
        // a second frame with the same samples: nothing new, nothing submitted
        free(mean);
        free(hdr);
    }
    dlss_view_free(v);
    gpu_render_free(j);
    scene_clear(&s);
}

// DLSS itself: available here, Ray Reconstruction against a reference; else the fallback is clean.
static void test_dlss_quality(void) {
    printf("  DLSS: %s%s\n", dlss_compiled() ? TR("SDK compilado") : TR("sem o SDK"),
           dlss_available(DLSS_MODE_RR) ? ", Ray Reconstruction disponível" : "");
    if (!dlss_available(DLSS_MODE_RR)) {
        const char* st = dlss_status();
        CHECK(st && st[0], "dlss: unavailable with a reason (%s)", TR(st));
        CHECK(dlss_feature_create(VK_NULL_HANDLE, DLSS_MODE_RR, DLSS_QUALITY_DLAA, 64, 64, 64, 64, DLSS_FLAG_HDR) == NULL,
              "dlss: no feature without DLSS");
        int iw = 0, ih = 0;
        dlss_render_size(DLSS_MODE_RR, DLSS_QUALITY_PERFORMANCE, 1920, 1080, &iw, &ih);
        CHECK(iw == 960 && ih == 540, "dlss: render size of the Performance preset (%d x %d)", iw, ih);
        // the view asked for DLSS falls back to the passthrough without an error
        Scene s;
        dlss_build_studio(&s, 64, 40);
        RenderCamera cam;
        GpuRenderJob* j = dlss_job(&s, 64, 40, 2, &cam);
        char err[256] = "";
        DlssView* v = j ? dlss_view_create(&g_gpu, err, sizeof err) : NULL;
        if (j && v) {
            DlssViewFrame f = dlss_frame(j, &cam, 64, 40, true, true);
            CHECK(dlss_view_frame(v, &f) && !dlss_view_used_dlss(v), "dlss: asked without DLSS, the view shows the passthrough");
        }
        dlss_view_free(v);
        gpu_render_free(j);
        scene_clear(&s);
        return;
    }
    // Ray Reconstruction of 4 samples against 2048: closer than the noisy image itself, no NaN
    const int w = 320, h = 192;
    Scene s;
    dlss_build_studio(&s, w, h);
    RenderCamera cam;
    GpuRenderJob* ref = dlss_job(&s, w, h, 2048, &cam);
    GpuRenderJob* noisy = dlss_job(&s, w, h, 4, &cam);
    char err[256] = "";
    DlssView* v = noisy ? dlss_view_create(&g_gpu, err, sizeof err) : NULL;
    if (ref && noisy && v) {
        size_t px = (size_t)w * h;
        float* a = malloc(px * 12);
        float* b = malloc(px * 12);
        float* c = malloc(px * 12);
        gpu_render_read(ref, a, NULL, NULL);
        gpu_render_read(noisy, b, NULL, NULL);
        bool ok = true;
        for (int i = 0; i < 8 && ok; i++) {
            DlssViewFrame f = dlss_frame(noisy, &cam, w, h, true, i == 0);
            ok = dlss_view_frame(v, &f);
        }
        CHECK(ok && dlss_view_used_dlss(v), "dlss: Ray Reconstruction ran (%s)", dlss_view_error(v));
        ok = ok && dlss_view_read_hdr(v, c);
        double e_noisy = dlss_rmse(b, a, px * 3), e_dlss = ok ? dlss_rmse(c, a, px * 3) : 1e9;
        printf("  RMSE contra 2048 spp: 4 spp %.4f, 4 spp + DLSS-RR %.4f (%.1f ms de GPU)\n", e_noisy, e_dlss, dlss_view_gpu_ms(v));
        CHECK(ok && dlss_finite(c, px * 3), "dlss: no NaN in Ray Reconstruction's output");
        CHECK(ok && e_dlss < e_noisy, "dlss: Ray Reconstruction closer to the reference than the noisy image (%.4f < %.4f)", e_dlss,
              e_noisy);
        if (getenv("TLENDER_DLSS_PNG")) {
            uint8_t* rgba = malloc(px * 4);
            render_tonemap_image(c, w, h, 0.0f, VIEW_STANDARD, rgba);
            png_write_rgba("dlss_rr.png", rgba, w, h);
            render_tonemap_image(b, w, h, 0.0f, VIEW_STANDARD, rgba);
            png_write_rgba("dlss_noisy.png", rgba, w, h);
            render_tonemap_image(a, w, h, 0.0f, VIEW_STANDARD, rgba);
            png_write_rgba("dlss_ref.png", rgba, w, h);
            free(rgba);
        }
        free(a);
        free(b);
        free(c);
    }
    dlss_view_free(v);
    gpu_render_free(ref);
    gpu_render_free(noisy);
    scene_clear(&s);
}

// The .tlend v70 line: every setting comes back; a file without it keeps the defaults.
static void test_dlss_file(void) {
    Scene s, b;
    dlss_build_studio(&s, 32, 32);
    scene_init_empty(&b);
    for (int e = 0; e < DLSS_ENGINES; e++) {
        s.render.dlss[e].viewport = e == 2 ? DLSS_RT_SR : DLSS_DENOISER_DLSS;
        s.render.dlss[e].final = e == 2 ? DLSS_RT_RR : 1;
        s.render.dlss[e].quality = (e + 1) % DLSS_QUALITY_COUNT;
        s.render.dlss[e].final_quality = (e + 3) % DLSS_QUALITY_COUNT;
        s.render.dlss[e].start_sample = 1 + e * 7;
    }
    char err[256] = "";
    View3D view;
    view3d_init(&view);
    bool ok = scene_save_file(&s, &view, "tlender_test_dlss.tlend", err, sizeof err) &&
              scene_load_file(&b, NULL, "tlender_test_dlss.tlend", err, sizeof err);
    CHECK(ok && memcmp(b.render.dlss, s.render.dlss, sizeof s.render.dlss) == 0, "dlss: .tlend v70 keeps the DLSS settings (%s)", err);
    FILE* f = ok ? fopen("tlender_test_dlss.tlend", "rb") : NULL;
    if (f) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        char* text = malloc((size_t)n + 1);
        size_t got = fread(text, 1, (size_t)n, f);
        fclose(f);
        text[got] = 0;
        char* line = strstr(text, "\ndlss ");
        if (line) {
            char* end = strchr(line + 1, '\n');
            memmove(line, end, strlen(end) + 1);
        }
        f = fopen("tlender_test_dlss_old.tlend", "wb");
        fwrite(text, 1, strlen(text), f);
        fclose(f);
        free(text);
        scene_clear(&b);
        ok = scene_load_file(&b, NULL, "tlender_test_dlss_old.tlend", err, sizeof err);
        DlssSettings def;
        dlss_settings_default(&def);
        bool all = ok;
        for (int e = 0; e < DLSS_ENGINES; e++) all = all && memcmp(&b.render.dlss[e], &def, sizeof def) == 0;
        CHECK(all, "dlss: a file without the line keeps the defaults (%s)", err);
    }
    scene_clear(&s);
    scene_clear(&b);
}

// Denoising WHILE the viewport renders (the request: "não apenas quando a render terminar"). Open Image Denoise
// (viewport_denoise.h, the viewport without DLSS): the job steps batch by batch as in the viewport and its image goes
// through a denoise job at 1, 2, 4 ... 64 samples while it renders (here the job waits for each denoise, so the sample
// counts do not depend on the machine's speed); each one comes back closer to a reference of many samples than the
// noisy image it came from. A reset drops the job of the old view.
static void test_dlss_progressive_oidn(void) {
    const int w = 160, h = 96, spp = 64;
    Scene s;
    dlss_build_studio(&s, w, h);
    RenderCamera cam;
    GpuRenderJob* ref = dlss_job(&s, w, h, 8192, &cam);
    char err[256] = "";
    GpuRenderJob* j = gpu_render_create(&g_gpu, &s, &cam, spp, err, sizeof err);
    CHECK(ref && j, "dlss: progressive OIDN setup (%s)", err);
    if (!ref || !j) {
        gpu_render_free(ref);
        gpu_render_free(j);
        scene_clear(&s);
        return;
    }
    gpu_render_set_batch_target(j, 1e-5); // one sample per batch, as a busy viewport
    size_t px = (size_t)w * h;
    float* a = malloc(px * 12);
    float* c = malloc(px * 12);
    float* alb = malloc(px * 12);
    float* nrm = malloc(px * 12);
    gpu_render_read(ref, a, NULL, NULL);
    ViewportDenoise d;
    memset(&d, 0, sizeof d);
    int results = 0, during = 0, better = 0, finite = 0, prev = 0, last_samples = 0;
    bool running = true;
    double t0 = tl_time_seconds();
    while (running && tl_time_seconds() - t0 < 120.0) {
        if (!gpu_render_collect(j)) {
            tl_sleep_seconds(0.0005);
            continue;
        }
        RenderStatus st;
        gpu_render_get_status(j, &st);
        int n = st.samples_done;
        if (n > prev && (n & (n - 1)) == 0) { // 1, 2, 4 ... samples: a denoise of the pass in progress
            gpu_render_read(j, c, alb, nrm);
            if (viewport_denoise_submit(&d, c, alb, nrm, w, h, n)) {
                while (!viewport_denoise_poll(&d) && viewport_denoise_busy(&d)) tl_sleep_seconds(0.001);
                if (d.samples == n) {
                    results++;
                    if (n < spp) during++;
                    double en = dlss_rmse(c, a, px * 3), ed = dlss_rmse(d.out, a, px * 3);
                    better += ed < en;
                    finite += dlss_finite(d.out, px * 3);
                    last_samples = n;
                    printf("  OIDN durante o render: %2d amostras, RMSE %.4f -> %.4f (%.0f ms)\n", n, en, ed, d.last_seconds * 1000.0);
                }
            }
        }
        prev = n;
        running = gpu_render_step(j);
    }
    CHECK(during >= 6, "dlss: OIDN denoises the viewport while it renders (%d passes before the last sample)", during);
    CHECK(last_samples == spp, "dlss: and the last image too (%d samples)", last_samples);
    CHECK(results > 0 && better == results, "dlss: every denoised pass closer to the reference than its noisy image (%d of %d)",
          better, results);
    CHECK(results > 0 && finite == results, "dlss: no NaN in the denoised passes");
    // a new view while a job runs: its result is dropped, the image shown stays
    float keep = d.out ? d.out[0] : 0.0f;
    bool sub = viewport_denoise_submit(&d, c, alb, nrm, w, h, 999);
    viewport_denoise_reset(&d);
    bool got = false;
    while (sub && viewport_denoise_busy(&d)) got = viewport_denoise_poll(&d) || got;
    CHECK(sub && !got && d.out && d.out[0] == keep, "dlss: a reset drops the job of the old view");
    viewport_denoise_free(&d);
    free(a);
    free(c);
    free(alb);
    free(nrm);
    gpu_render_free(ref);
    gpu_render_free(j);
    scene_clear(&s);
}

// The DLSS view while the path tracer renders: a frame for every new sample count, from the first sample on.
static void test_dlss_progressive_view(void) {
    const int w = 96, h = 64, spp = 12;
    Scene s;
    dlss_build_studio(&s, w, h);
    RenderCamera cam;
    render_camera_from_scene(&s, render_find_camera(&s), w, h, &cam);
    char err[256] = "";
    GpuRenderJob* j = gpu_render_create(&g_gpu, &s, &cam, spp, err, sizeof err);
    DlssView* v = j ? dlss_view_create(&g_gpu, err, sizeof err) : NULL;
    if (j) {
        gpu_render_set_guides(j, true);
        gpu_render_set_batch_target(j, 1e-5);
    }
    int frames = 0, first = 0, last = 0, prev = 0;
    bool finite = true, running = j && v;
    float* hdr = malloc((size_t)w * h * 12);
    double t0 = tl_time_seconds();
    while (running && tl_time_seconds() - t0 < 60.0) {
        if (gpu_render_collect(j)) {
            RenderStatus st;
            gpu_render_get_status(j, &st);
            if (st.samples_done > prev) {
                DlssViewFrame f = dlss_frame(j, &cam, w, h, dlss_available(DLSS_MODE_RR), frames == 0);
                if (dlss_view_frame(v, &f)) {
                    if (!frames) first = st.samples_done;
                    frames++;
                    last = st.samples_done;
                    if (dlss_view_read_hdr(v, hdr)) finite = finite && dlss_finite(hdr, (size_t)w * h * 3);
                }
                prev = st.samples_done;
            }
            running = gpu_render_step(j);
        }
        tl_sleep_seconds(0.0005);
    }
    printf("  DLSS durante o render: %d quadros, da amostra %d à %d\n", frames, first, last);
    CHECK(frames >= 3 && first <= 2, "dlss: the DLSS view shows from the first samples while it renders (%d frames, first at %d)",
          frames, first);
    CHECK(finite, "dlss: no NaN in any of them");
    free(hdr);
    dlss_view_free(v);
    gpu_render_free(j);
    scene_clear(&s);
}
// --- The Real-Time engine's adapter (dlss_rt.h) -------------------------------------------------------------------
// Matrices: a point seen through the engine's matrices (OpenGL view, Vulkan clip) and through the converted ones (the
// path tracers' convention) lands on the same screen position at the same forward distance.
static void test_dlss_rt_matrices(void) {
    // camera at (1, -4, 2) looking down world +Y: right +X, up +Z; GL view rows r, u, -f
    float gl[16] = { 0 }, vk[16] = { 0 }, wv[16], vc[16];
    float r[3] = { 1, 0, 0 }, u[3] = { 0, 0, 1 }, b[3] = { 0, -1, 0 }, eye[3] = { 1, -4, 2 };
    const float* rows[3] = { r, u, b };
    for (int i = 0; i < 3; i++) {
        for (int c = 0; c < 3; c++) gl[c * 4 + i] = rows[i][c];
        gl[12 + i] = -(rows[i][0] * eye[0] + rows[i][1] * eye[1] + rows[i][2] * eye[2]);
    }
    gl[15] = 1.0f;
    float fx = 1.4f, fy = 2.1f; // Vulkan clip: y down, reverse infinite z (w = -z_view)
    vk[0] = fx, vk[5] = -fy, vk[11] = -1.0f, vk[14] = 0.01f;
    dlss_rt_matrices(gl, vk, wv, vc);
    float p[4] = { 1.6f, 3.0f, 2.5f, 1.0f }, q[4], cl[4];
    for (int i = 0; i < 4; i++) q[i] = wv[i] * p[0] + wv[4 + i] * p[1] + wv[8 + i] * p[2] + wv[12 + i] * p[3];
    for (int i = 0; i < 4; i++) cl[i] = vc[i] * q[0] + vc[4 + i] * q[1] + vc[8 + i] * q[2] + vc[12 + i] * q[3];
    // the point is 0.6 right, 0.5 up and 7 in front of the eye
    CHECK(fabsf(q[0] - 0.6f) < 1e-5f && fabsf(q[1] - 0.5f) < 1e-5f && fabsf(q[2] - 7.0f) < 1e-5f,
          "dlss_rt: view x right, y up, z forward (%.3f %.3f %.3f)", q[0], q[1], q[2]);
    CHECK(fabsf(cl[0] / cl[3] - fx * 0.6f / 7.0f) < 1e-5f && fabsf(cl[1] / cl[3] - fy * 0.5f / 7.0f) < 1e-5f &&
              cl[2] / cl[3] > 0.0f && cl[2] / cl[3] < 1.0f,
          "dlss_rt: clip with the engine's focal lengths, y up, depth in 0..1 (%.4f %.4f %.4f)", cl[0] / cl[3], cl[1] / cl[3],
          cl[2] / cl[3]);
}

typedef struct RtTestImg {
    VkImage img;
    VkImageView view;
    VkDeviceMemory mem;
    VkFormat fmt;
} RtTestImg;

static uint32_t rt_test_memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(g_gpu.gpu, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return 0;
}

static bool rt_test_img(RtTestImg* t, VkFormat fmt, int w, int h) {
    bool depth = fmt == VK_FORMAT_D32_SFLOAT;
    VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = fmt;
    ci.extent = (VkExtent3D){ (uint32_t)w, (uint32_t)h, 1 };
    ci.mipLevels = ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
               (depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_STORAGE_BIT);
    t->fmt = fmt;
    if (vkCreateImage(g_gpu.device, &ci, NULL, &t->img) != VK_SUCCESS) return false;
    VkMemoryRequirements mr;
    vkGetImageMemoryRequirements(g_gpu.device, t->img, &mr);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size,
                                rt_test_memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    if (vkAllocateMemory(g_gpu.device, &ai, NULL, &t->mem) != VK_SUCCESS) return false;
    vkBindImageMemory(g_gpu.device, t->img, t->mem, 0);
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vi.image = t->img;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = fmt;
    vi.subresourceRange = (VkImageSubresourceRange){ depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    return vkCreateImageView(g_gpu.device, &vi, NULL, &t->view) == VK_SUCCESS;
}

static void rt_test_img_free(RtTestImg* t) {
    if (t->view) vkDestroyImageView(g_gpu.device, t->view, NULL);
    if (t->img) vkDestroyImage(g_gpu.device, t->img, NULL);
    if (t->mem) vkFreeMemory(g_gpu.device, t->mem, NULL);
    memset(t, 0, sizeof *t);
}

static void rt_test_barrier(VkCommandBuffer cmd, VkImage img, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = (VkImageSubresourceRange){ aspect, 0, 1, 0, 1 };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

static VkCommandBuffer rt_test_begin(void) {
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, g_gpu.pool,
                                       VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(g_gpu.device, &ai, &cmd);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    vkBeginCommandBuffer(cmd, &bi);
    return cmd;
}

static void rt_test_end(VkCommandBuffer cmd) {
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vkQueueSubmit(g_gpu.queue, 1, &si, VK_NULL_HANDLE);
    vkQueueWaitIdle(g_gpu.queue);
    vkFreeCommandBuffers(g_gpu.device, g_gpu.pool, 1, &cmd);
}

// The adapter with the images the Real-Time engine hands its upscaler (formats and conventions of rt_engine.h): a flat
// gray scene, still. The output must be the same gray at the output size, without NaN, in both modes. Without DLSS the
// adapter refuses (the engine's TSR runs).
static void test_dlss_rt_upscale(void) {
    for (int m = 0; m < 2; m++) {
        DlssMode mode = m == 0 ? DLSS_MODE_SR : DLSS_MODE_RR;
        DlssRt* d = dlss_rt_create(mode, DLSS_QUALITY_QUALITY);
        int ow = 128, oh = 96, iw = 0, ih = 0;
        dlss_render_size(mode, DLSS_QUALITY_QUALITY, ow, oh, &iw, &ih);
        if (!dlss_available(mode)) {
            VkCommandBuffer cmd = rt_test_begin();
            DlssRtFrame f;
            memset(&f, 0, sizeof f);
            f.cmd = cmd;
            f.iw = iw, f.ih = ih, f.ow = ow, f.oh = oh;
            bool used = dlss_rt_upscale(d, &f);
            rt_test_end(cmd);
            CHECK(!used && dlss_rt_error(d)[0], "dlss_rt %s: without DLSS the adapter refuses (\"%s\")", m ? "RR" : "SR",
                  dlss_rt_error(d));
            dlss_rt_free(d, g_gpu.device);
            continue;
        }
        RtTestImg color, depth, hwd, motion, diff, spec, nrm, out;
        memset(&hwd, 0, sizeof hwd);
        bool ok = rt_test_img(&color, VK_FORMAT_R16G16B16A16_SFLOAT, iw, ih) && rt_test_img(&depth, VK_FORMAT_R32_SFLOAT, iw, ih) &&
                  rt_test_img(&hwd, VK_FORMAT_D32_SFLOAT, iw, ih) && rt_test_img(&motion, VK_FORMAT_R32G32B32A32_SFLOAT, iw, ih) &&
                  rt_test_img(&diff, VK_FORMAT_R16G16B16A16_SFLOAT, iw, ih) &&
                  rt_test_img(&spec, VK_FORMAT_R16G16B16A16_SFLOAT, iw, ih) &&
                  rt_test_img(&nrm, VK_FORMAT_R16G16B16A16_SFLOAT, iw, ih) && rt_test_img(&out, VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh);
        CHECK(ok, "dlss_rt: test images");
        float gray = 0.35f;
        VkBuffer buf = VK_NULL_HANDLE;
        VkDeviceMemory bmem = VK_NULL_HANDLE;
        VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        bci.size = (VkDeviceSize)ow * oh * 8;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        vkCreateBuffer(g_gpu.device, &bci, NULL, &buf);
        VkMemoryRequirements mr;
        vkGetBufferMemoryRequirements(g_gpu.device, buf, &mr);
        VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size,
                                     rt_test_memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                                            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
        vkAllocateMemory(g_gpu.device, &mai, NULL, &bmem);
        vkBindBufferMemory(g_gpu.device, buf, bmem, 0);
        int used_frames = 0;
        for (int frame = 0; ok && frame < 12; frame++) {
            VkCommandBuffer cmd = rt_test_begin();
            VkImageLayout from = frame == 0 ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL;
            RtTestImg* cimgs[7] = { &color, &depth, &motion, &diff, &spec, &nrm, &out };
            for (int i = 0; i < 7; i++) rt_test_barrier(cmd, cimgs[i]->img, VK_IMAGE_ASPECT_COLOR_BIT, from, VK_IMAGE_LAYOUT_GENERAL);
            rt_test_barrier(cmd, hwd.img, VK_IMAGE_ASPECT_DEPTH_BIT,
                            frame == 0 ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            VkImageSubresourceRange cr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }, dr = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };
            VkClearColorValue cv;
            memset(&cv, 0, sizeof cv);
            cv.float32[0] = cv.float32[1] = cv.float32[2] = gray, cv.float32[3] = 1.0f;
            vkCmdClearColorImage(cmd, color.img, VK_IMAGE_LAYOUT_GENERAL, &cv, 1, &cr);
            cv.float32[0] = 3.0f; // 3 m away everywhere
            vkCmdClearColorImage(cmd, depth.img, VK_IMAGE_LAYOUT_GENERAL, &cv, 1, &cr);
            memset(&cv, 0, sizeof cv);
            cv.float32[2] = 3.0f; // still: no motion, depth then = 3
            vkCmdClearColorImage(cmd, motion.img, VK_IMAGE_LAYOUT_GENERAL, &cv, 1, &cr);
            cv.float32[0] = cv.float32[1] = cv.float32[2] = 0.5f, cv.float32[3] = 1.0f;
            vkCmdClearColorImage(cmd, diff.img, VK_IMAGE_LAYOUT_GENERAL, &cv, 1, &cr);
            cv.float32[0] = cv.float32[1] = cv.float32[2] = 0.04f;
            vkCmdClearColorImage(cmd, spec.img, VK_IMAGE_LAYOUT_GENERAL, &cv, 1, &cr);
            cv.float32[0] = 0.0f, cv.float32[1] = -1.0f, cv.float32[2] = 0.0f, cv.float32[3] = 0.6f; // facing the camera
            vkCmdClearColorImage(cmd, nrm.img, VK_IMAGE_LAYOUT_GENERAL, &cv, 1, &cr);
            VkClearDepthStencilValue dv = { 0.3f, 0 };
            vkCmdClearDepthStencilImage(cmd, hwd.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &dv, 1, &dr);
            rt_test_barrier(cmd, hwd.img, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
            DlssRtFrame f;
            memset(&f, 0, sizeof f);
            f.cmd = cmd;
            f.color = (DlssImage){ color.img, color.view, color.fmt, iw, ih };
            f.depth = (DlssImage){ depth.img, depth.view, depth.fmt, iw, ih };
            f.hw_depth = (DlssImage){ hwd.img, hwd.view, hwd.fmt, iw, ih };
            f.motion = (DlssImage){ motion.img, motion.view, motion.fmt, iw, ih };
            f.diffuse = (DlssImage){ diff.img, diff.view, diff.fmt, iw, ih };
            f.specular = (DlssImage){ spec.img, spec.view, spec.fmt, iw, ih };
            f.normal = (DlssImage){ nrm.img, nrm.view, nrm.fmt, iw, ih };
            f.output = (DlssImage){ out.img, out.view, out.fmt, ow, oh };
            f.iw = iw, f.ih = ih, f.ow = ow, f.oh = oh;
            f.jitter_x = (float)((frame * 7) % 16) / 16.0f - 0.5f + 1.0f / 32.0f;
            f.jitter_y = (float)((frame * 11) % 16) / 16.0f - 0.5f + 1.0f / 32.0f;
            // a camera looking down +Y (GL view) and a reverse-infinite Vulkan projection, as the engine gives them
            memset(f.world_to_view, 0, sizeof f.world_to_view);
            f.world_to_view[0] = 1, f.world_to_view[6] = -1, f.world_to_view[9] = 1, f.world_to_view[15] = 1;
            memset(f.view_to_clip, 0, sizeof f.view_to_clip);
            f.view_to_clip[0] = 1.2f, f.view_to_clip[5] = -1.6f, f.view_to_clip[11] = -1.0f, f.view_to_clip[14] = 0.01f;
            f.frame_ms = 16.0f;
            f.reset = frame <= 1;
            if (dlss_rt_upscale(d, &f)) used_frames++;
            if (frame == 11) {
                rt_test_barrier(cmd, out.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                VkBufferImageCopy bc;
                memset(&bc, 0, sizeof bc);
                bc.imageSubresource = (VkImageSubresourceLayers){ VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                bc.imageExtent = (VkExtent3D){ (uint32_t)ow, (uint32_t)oh, 1 };
                vkCmdCopyImageToBuffer(cmd, out.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &bc);
            }
            rt_test_end(cmd);
        }
        const char* nm = m ? "RR" : "SR";
        CHECK(used_frames == 11, "dlss_rt %s: created in the first frame, evaluated in the next 11 (%d; %s)", nm, used_frames,
              dlss_rt_error(d));
        if (ok && used_frames > 0) {
            uint16_t* h16 = NULL;
            vkMapMemory(g_gpu.device, bmem, 0, VK_WHOLE_SIZE, 0, (void**)&h16);
            double sum = 0.0, worst = 0.0;
            bool finite = true;
            for (int i = 0; i < ow * oh; i++)
                for (int c = 0; c < 3; c++) {
                    float x = tex_f16_to_f32(h16[i * 4 + c]);
                    if (!isfinite(x)) finite = false;
                    sum += x;
                    if (fabs(x - gray) > worst) worst = fabs(x - gray);
                }
            vkUnmapMemory(g_gpu.device, bmem);
            double mean = sum / (ow * oh * 3);
            printf("  DLSS %s no Tempo real: %dx%d -> %dx%d, média %.4f (cinza %.2f), pior %.4f\n", nm, iw, ih, ow, oh, mean, gray, worst);
            CHECK(finite && fabs(mean - gray) < 0.02 * gray + 0.005, "dlss_rt %s: a flat gray stays gray at the output size (%.4f)",
                  nm, mean);
        }
        dlss_rt_free(d, g_gpu.device);
        vkDestroyBuffer(g_gpu.device, buf, NULL);
        vkFreeMemory(g_gpu.device, bmem, NULL);
        RtTestImg* all[8] = { &color, &depth, &hwd, &motion, &diff, &spec, &nrm, &out };
        for (int i = 0; i < 8; i++) rt_test_img_free(all[i]);
    }
}

// The executable that runs the child below (main: argv[0]).
static const char* g_dlss_tests_exe = "tlender_tests.exe";

// The validation layer over `tlender_tests dlss` in a child process: no "Validation Error". (0.50: NGX's feature
// creations left two R16G16 images of their own in UNDEFINED and its first evaluation read them in GENERAL, the
// VUID-vkCmdDraw-None-09600 of the realtime/rtfinal/rttemporal/dlss modes; dlss.c, NgxCapture.) Skipped without DLSS
// or without the layer installed. `tlender_tests dlss-vuid`.
static void test_dlss_validation(void) {
    if (getenv("TLENDER_TESTS_VUID_CHILD")) return; // the child itself
    if (!dlss_available(DLSS_MODE_SR) && !dlss_available(DLSS_MODE_RR)) {
        printf("  validação do DLSS: sem DLSS, pulado\n");
        return;
    }
    uint32_t nl = 0;
    vkEnumerateInstanceLayerProperties(&nl, NULL);
    VkLayerProperties* lp = calloc(nl ? nl : 1, sizeof *lp);
    bool have = false;
    if (lp && vkEnumerateInstanceLayerProperties(&nl, lp) == VK_SUCCESS)
        for (uint32_t i = 0; i < nl && !have; i++) have = strcmp(lp[i].layerName, "VK_LAYER_KHRONOS_validation") == 0;
    free(lp);
    if (!have) {
        printf("  validação do DLSS: camada VK_LAYER_KHRONOS_validation não instalada, pulado\n");
        return;
    }
    char old_layers[512] = "";
    const char* ol = getenv("VK_INSTANCE_LAYERS");
    snprintf(old_layers, sizeof old_layers, "%s", ol ? ol : "");
    _putenv("VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation");
    _putenv("TLENDER_TESTS_VUID_CHILD=1");
    char cmd[1400];
    snprintf(cmd, sizeof cmd, "\"\"%s\" dlss 2>&1\"", g_dlss_tests_exe);
    double t0 = tl_time_seconds();
    FILE* f = _popen(cmd, "r");
    int errors = 0, vuid_09600 = 0, lines = 0;
    bool summary = false, child_ok = false;
    char line[4096], first[300] = "";
    while (f && fgets(line, sizeof line, f)) {
        lines++;
        if (strstr(line, "Validation Error")) {
            if (!errors) snprintf(first, sizeof first, "%s", line);
            errors++;
        }
        if (strstr(line, "VUID-vkCmdDraw-None-09600")) vuid_09600++;
        if (strstr(line, "verificações,")) summary = true, child_ok = strstr(line, " 0 falha(s)") != NULL;
    }
    int code = f ? _pclose(f) : -1;
    char restore[600];
    snprintf(restore, sizeof restore, "VK_INSTANCE_LAYERS=%s", old_layers);
    _putenv(restore);
    _putenv("TLENDER_TESTS_VUID_CHILD=");
    printf("  validação do DLSS (filho `dlss` com a camada, %.1f s): %d erro(s), %d VUID-vkCmdDraw-None-09600, "
           "%d imagem(ns) do NGX levadas a GENERAL aqui\n",
           tl_time_seconds() - t0, errors, vuid_09600, dlss_ngx_fixed_images());
    CHECK(f && summary && child_ok && code == 0, "validação do DLSS: o filho `dlss` rodou até o fim sem falha (%d linhas, código %d)",
          lines, code);
    CHECK(errors == 0, "validação do DLSS: %d erro(s) da camada no filho `dlss` (o primeiro: %s)", errors, first);
}

static void test_dlss_all(void) {
    printf("== DLSS ==\n");
    test_dlss_file();
    test_dlss_rt_matrices();
    if (!g_gpu_ok) {
        printf("  (sem GPU com ray tracing: testes de GPU pulados)\n");
        return;
    }
    dlss_init(g_gpu.instance, g_gpu.gpu, g_gpu.device, "tlender_tests_ngx");
    test_dlss_inputs();
    test_dlss_motion();
    test_dlss_upscale_passthrough();
    test_dlss_progressive_view();
    test_dlss_progressive_oidn();
    test_dlss_quality();
    test_dlss_rt_upscale();
    test_dlss_validation();
}

// bench-dlss [w] [h]: GPU time of a frame of the inputs + passthrough and, with DLSS, of Ray Reconstruction at each
// preset, at the output size w x h (1920 x 1080).
static int bench_dlss(int w, int h) {
    char err[256] = "";
    if (!gpu_device_create_headless(&g_gpu, err, sizeof err)) {
        printf("GPU: %s\n", err);
        return 1;
    }
    gpu_device_set_pipeline_cache(&g_gpu, "tlender_tests_pipelines.bin");
    dlss_init(g_gpu.instance, g_gpu.gpu, g_gpu.device, "tlender_tests_ngx");
    printf("DLSS: %s\n", dlss_available(DLSS_MODE_RR) ? "Ray Reconstruction disponível" : TR(dlss_status()));
    Scene s;
    dlss_build_studio(&s, w, h);
    int nq = dlss_available(DLSS_MODE_RR) ? DLSS_QUALITY_COUNT : 0;
    for (int q = -1; q < nq; q++) {
        bool dlss = q >= 0;
        int iw = w, ih = h;
        if (dlss) dlss_render_size(DLSS_MODE_RR, (DlssQuality)q, w, h, &iw, &ih);
        RenderCamera cam;
        GpuRenderJob* j = dlss_job(&s, iw, ih, 1, &cam);
        DlssView* v = j ? dlss_view_create(&g_gpu, err, sizeof err) : NULL;
        if (!j || !v) {
            printf("setup: %s\n", err);
            break;
        }
        double sum = 0.0;
        int n = 0;
        for (int i = 0; i < 40; i++) {
            DlssViewFrame f = dlss_frame(j, &cam, w, h, dlss, i == 0);
            f.quality = dlss ? (DlssQuality)q : DLSS_QUALITY_DLAA;
            if (!dlss_view_frame(v, &f)) break;
            dlss_view_wait(v);
            if (i >= 8) {
                sum += dlss_view_gpu_ms(v);
                n++;
            }
        }
        printf("%-28s %4d x %4d -> %4d x %4d: %.2f ms de GPU por quadro\n", dlss ? TR(dlss_quality_name((DlssQuality)q)) : "passthrough",
               iw, ih, w, h, n ? sum / n : 0.0);
        dlss_view_free(v);
        gpu_render_free(j);
    }
    scene_clear(&s);
    dlss_shutdown(g_gpu.device);
    gpu_device_destroy(&g_gpu);
    return 0;
}

// dlss-scene <file>: the studio with DLSS on in the viewport and the final render of both path tracers, the view in
// Rendered shading through the scene camera (for the app; TLENDER_DLSS_PASSTHROUGH=1 without DLSS).
static int dlss_scene_file(const char* path) {
    Scene s;
    dlss_build_studio(&s, 1280, 720);
    for (int e = 0; e < 2; e++) {
        s.render.dlss[e].viewport = DLSS_DENOISER_DLSS;
        s.render.dlss[e].final = DLSS_DENOISER_DLSS;
    }
    s.render.denoise = 1;
    s.render.device = RENDER_GPU;
    s.render.view_transform = VIEW_AGX;
    View3D v;
    view3d_init(&v);
    v.shading = VP_RENDERED;
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf("%s: %s\n", path, ok ? "ok" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

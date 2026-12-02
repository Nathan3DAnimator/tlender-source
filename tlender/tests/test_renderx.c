// Render X (kernel/kernel_renderx.h): energy and brightness against the Ray Tracing engine, CPU x GPU parity, the
// irradiance cache and adaptive sampling, the .tlend v7 settings, and the `bench-x` quality/time benchmark.
// Included by test_core.c (shares CHECK, wait_render, add_camera, rmse, the GPU device and the heavy scene).

static void rx_settings(Scene* s, int samples, float threshold, bool cache) {
    s->render.engine = RENDER_ENGINE_X;
    s->render.samples = samples;
    s->render.x_min_samples = samples < 16 ? samples : 16;
    s->render.x_threshold = threshold;
    s->render.x_gi_cache = cache;
}

// A closed 6 x 6 x 3 m room with a red and a green wall, a cube, a sphere and a light near the ceiling: most of the
// light is indirect, which is where the cache matters.
static void build_room_scene(Scene* s, int res_x, int res_y) {
    scene_init_empty(s);
    struct { vec3 p, rot, scale; float c[3]; } walls[6] = {
        { { 0, 0, 0 }, { 0, 0, 0 }, { 3, 3, 1 }, { 0.8f, 0.8f, 0.8f } },                          // floor
        { { 0, 0, 3 }, { TL_PI, 0, 0 }, { 3, 3, 1 }, { 0.8f, 0.8f, 0.8f } },                      // ceiling
        { { 0, 3, 1.5f }, { TL_PI * 0.5f, 0, 0 }, { 3, 1.5f, 1 }, { 0.8f, 0.8f, 0.8f } },         // back
        { { 0, -3, 1.5f }, { -TL_PI * 0.5f, 0, 0 }, { 3, 1.5f, 1 }, { 0.8f, 0.8f, 0.8f } },       // front
        { { -3, 0, 1.5f }, { 0, TL_PI * 0.5f, 0 }, { 1.5f, 3, 1 }, { 0.75f, 0.15f, 0.12f } },     // left, red
        { { 3, 0, 1.5f }, { 0, -TL_PI * 0.5f, 0 }, { 1.5f, 3, 1 }, { 0.15f, 0.6f, 0.15f } },      // right, green
    };
    for (int i = 0; i < 6; i++) {
        int o = scene_add_primitive(s, PRIM_PLANE, walls[i].p);
        s->objects[o].rot = walls[i].rot;
        s->objects[o].scale = walls[i].scale;
        memcpy(s->objects[o].color, walls[i].c, sizeof walls[i].c);
    }
    int cube = scene_add_primitive(s, PRIM_CUBE, v3(-1.0f, 0.8f, 0.6f));
    s->objects[cube].scale = v3(0.6f, 0.6f, 0.6f);
    s->objects[cube].rot = v3(0, 0, 0.5f);
    int sphere = scene_add_uv_sphere(s, 48, 24, 0.7f, v3(1.2f, 0.4f, 0.7f));
    s->objects[sphere].color[0] = 0.9f;
    s->objects[sphere].color[1] = 0.8f;
    s->objects[sphere].color[2] = 0.5f;
    int li = scene_add_light(s, v3(0, 0.3f, 2.6f));
    s->objects[li].light_power_w = 150.0f; // well exposed: little of it is cut by the indirect sample clamp
    s->objects[li].light_radius = 0.25f;
    add_camera(s, v3(0, -2.8f, 1.4f), v3(TL_DEG2RAD(88.0f), 0, 0), 20.0f);
    s->render.res_x = res_x;
    s->render.res_y = res_y;
    s->render.res_percent = 100;
    s->render.max_bounces = 64; // the cache brings every bounce: compare with a deep Ray Tracing render
    s->render.diffuse_bounces = 64;
    s->render.glossy_bounces = 64;
    s->render.world_color[0] = s->render.world_color[1] = s->render.world_color[2] = 0.0f;
    s->render.view_transform = VIEW_STANDARD;
    s->render.denoise = 0;
}

static float rx_image_mean(const float* c, size_t px) {
    double sum = 0.0;
    for (size_t i = 0; i < px * 3; i++) sum += c[i];
    return (float)(sum / (double)(px * 3));
}

// Renders on the CPU (gpu = false) or the GPU and returns the mean; color receives the image when not NULL.
static float rx_render(Scene* s, bool gpu, float* color, double* seconds) {
    char err[256] = "";
    size_t px = (size_t)s->render.res_x * s->render.res_y;
    float* img = color ? color : malloc(px * 12);
    float mean = -1.0f;
    if (gpu) {
        GpuRenderJob* job = gpu_render_start(&g_gpu, s, err, sizeof err);
        if (job) {
            gpu_render_wait(job);
            RenderStatus st;
            gpu_render_get_status(job, &st);
            if (seconds) *seconds = st.elapsed;
            gpu_render_read(job, img, NULL, NULL);
            mean = rx_image_mean(img, px);
            gpu_render_free(job);
        }
    } else {
        RenderJob* job = render_start(s, 0, err, sizeof err);
        if (job) {
            RenderStatus st;
            wait_render(job, &st);
            if (seconds) *seconds = st.elapsed;
            render_read(job, img, NULL, NULL);
            mean = rx_image_mean(img, px);
            render_free(job);
        }
    }
    if (mean < 0.0f) printf("  erro: %s\n", err);
    if (!color) free(img);
    return mean;
}

// Film > Transparent (sugestão #90): a gray sphere in a white World, both path tracers on the CPU and the GPU. The World
// still lights the sphere, the pixels around it come out with alpha 0 and no color (premultiplied), the sphere's with
// alpha 1; without the option nothing changes. The setting goes through the .tlend.
static void ft_render(Scene* s, bool gpu, float* color, float* alpha) {
    char err[256] = "";
    if (gpu) {
        GpuRenderJob* job = gpu_render_start(&g_gpu, s, err, sizeof err);
        if (!job) return;
        gpu_render_wait(job);
        gpu_render_read(job, color, NULL, NULL);
        gpu_render_read_alpha(job, alpha);
        gpu_render_free(job);
    } else {
        RenderJob* job = render_start(s, 0, err, sizeof err);
        if (!job) return;
        RenderStatus st;
        wait_render(job, &st);
        render_read(job, color, NULL, NULL);
        render_read_alpha(job, alpha);
        render_free(job);
    }
}

static void test_film_transparent(void) {
    printf("Filme transparente: alfa nos path tracers (CPU e GPU), o World ainda ilumina\n");
    static Scene s;
    scene_init_empty(&s);
    int si = scene_add_uv_sphere(&s, 32, 16, 1.0f, v3(0, 0, 0));
    s.objects[si].color[0] = s.objects[si].color[1] = s.objects[si].color[2] = 0.5f;
    add_camera(&s, v3(0, -6, 0), v3(TL_DEG2RAD(90.0f), 0, 0), 50.0f);
    s.render.res_x = s.render.res_y = 32;
    s.render.res_percent = 100;
    s.render.samples = 16;
    s.render.denoise = 0;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
    float color[32 * 32 * 3], alpha[32 * 32];
    size_t center = 16 * 32 + 16, corner = 0;
    for (int engine = 0; engine < 2; engine++) {
        s.render.engine = engine == 0 ? RENDER_ENGINE_RT : RENDER_ENGINE_X;
        const char* en = engine == 0 ? "Ray Tracing" : "Render X";
        for (int gpu = 0; gpu < (g_gpu_ok ? 2 : 1); gpu++) {
            const char* dev = gpu ? "GPU" : "CPU";
            s.render.film_transparent = true;
            memset(alpha, 0, sizeof alpha);
            ft_render(&s, gpu != 0, color, alpha);
            CHECK(alpha[center] > 0.99f && alpha[corner] < 0.01f, "%s %s: alfa 1 na esfera (%.3f) e 0 no fundo (%.3f)", en, dev,
                  alpha[center], alpha[corner]);
            CHECK(color[corner * 3] < 1e-4f && color[corner * 3 + 1] < 1e-4f, "%s %s: o fundo sem cor (%.4f)", en, dev,
                  color[corner * 3]);
            CHECK(color[center * 3] > 0.2f, "%s %s: o World ainda ilumina a esfera (%.3f)", en, dev, color[center * 3]);
            float lit = color[center * 3];
            s.render.film_transparent = false;
            ft_render(&s, gpu != 0, color, alpha);
            CHECK(alpha[corner] > 0.999f && color[corner * 3] > 0.99f, "%s %s: sem a opção o fundo aparece (alfa %.3f, cor %.3f)",
                  en, dev, alpha[corner], color[corner * 3]);
            CHECK(fabsf(color[center * 3] - lit) < 0.08f, "%s %s: a esfera igual com e sem (%.3f x %.3f)", en, dev,
                  color[center * 3], lit);
        }
    }
    // the .tlend keeps it (v90)
    s.render.film_transparent = true;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    static Scene b;
    bool ok = scene_save_file(&s, &v, "tlender_test_film.tlend", err, sizeof err) &&
              scene_load_file(&b, &v, "tlender_test_film.tlend", err, sizeof err);
    CHECK(ok && b.render.film_transparent, "o .tlend guarda o filme transparente: %s", err);
    if (ok) scene_clear(&b);
    scene_clear(&s);
}

// Many lights (the light tree, kernel_lighttree.h): a 24 x 24 m floor with a grid of n x n small colored point lights
// half a meter above it, some cubes and spheres among them, a dim sun; the camera looks across it.
static void build_lights_scene(Scene* s, int res_x, int res_y, int n) {
    scene_init_empty(s);
    int fl = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    s->objects[fl].scale = v3(12, 12, 1);
    s->objects[fl].color[0] = s->objects[fl].color[1] = s->objects[fl].color[2] = 0.7f;
    for (int i = 0; i < 6; i++) {
        int c = scene_add_primitive(s, PRIM_CUBE, v3(-8.0f + 3.2f * i, 1.5f * (i % 3) - 1.5f, 0.5f));
        s->objects[c].scale = v3(0.5f, 0.5f, 0.5f);
        int sp = scene_add_uv_sphere(s, 24, 12, 0.6f, v3(-7.0f + 3.0f * i, 3.0f - (i % 2) * 6.0f, 0.6f));
        s->objects[sp].color[0] = 0.9f, s->objects[sp].color[1] = 0.5f, s->objects[sp].color[2] = 0.3f;
    }
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            float fx = -11.0f + 22.0f * (x + 0.5f) / n, fy = -11.0f + 22.0f * (y + 0.5f) / n;
            int li = scene_add_light(s, v3(fx, fy, 0.5f));
            s->objects[li].light_power_w = 20.0f + 30.0f * (float)((x * 7 + y * 3) % 5);
            s->objects[li].light_radius = 0.05f;
            s->objects[li].color[0] = 0.4f + 0.6f * (float)(x % 2);
            s->objects[li].color[1] = 0.4f + 0.6f * (float)(y % 2);
            s->objects[li].color[2] = 0.6f;
        }
    int sun = scene_add_light(s, v3(0, 0, 10));
    s->objects[sun].light_type = LIGHT_SUN;
    s->objects[sun].light_power_w = 0.05f;
    s->objects[sun].rot = v3(0.6f, 0.2f, 0);
    add_camera(s, v3(0, -16.0f, 6.0f), v3(TL_DEG2RAD(68.0f), 0, 0), 28.0f);
    s->render.res_x = res_x;
    s->render.res_y = res_y;
    s->render.res_percent = 100;
    s->render.world_color[0] = s->render.world_color[1] = s->render.world_color[2] = 0.0f;
    s->render.view_transform = VIEW_STANDARD;
    s->render.denoise = 0;
    s->render.adaptive = 0;
}

static void test_light_tree(void) {
    printf("Árvore de luzes: pdf da escolha, mesma média com e sem, CPU x GPU, .tlend\n");
    static Scene s;
    build_lights_scene(&s, 96, 54, 8);
    // the pick against its pdf, on the CPU's kernel (from a point of the floor, and from a volume: no normal)
    RenderScene rsc;
    char err[256] = "";
    bool built = render_scene_build(&s, &rsc, err, sizeof err);
    CHECK(built, "cena de muitas luzes montada: %s", err);
    if (built) {
        vec3 pts[3] = { v3(0, 0, 0), v3(-9.5f, 6.0f, 0), v3(3.0f, -2.0f, 1.2f) };
        vec3 nrm[3] = { v3(0, 0, 1), v3(0, 0, 1), v3(0, 0, 0) };
        for (int k = 0; k < 3; k++) {
            double sum = 0.0, ferr = 1.0, perr = 1.0;
            bool ok = render_light_tree_probe(&rsc, pts[k], nrm[k], 200000, &sum, &ferr, &perr);
            CHECK(ok && fabs(sum - 1.0) < 2e-3 && ferr < 3e-3 && perr < 1e-4,
                  "árvore de luzes, ponto %d: soma dos pdfs %.5f, frequência x pdf %.5f, pdf da escolha x pdf da luz %.2e",
                  k, sum, ferr, perr);
        }
        render_scene_free(&rsc);
    }
    // unbiased: the same mean with and without it, on both devices; less noise with it
    size_t px = 96 * 54;
    float* ref = malloc(px * 12);
    float* img = malloc(px * 12);
    s.render.engine = RENDER_ENGINE_RT;
    // Without the indirect clamp: picked by power among 65 lights, an indirect sample divides by a small probability and
    // the clamp of 10 cuts it (3% of this image); the tree picks the near light and stays under it. Unclamped, both
    // estimate the same thing.
    _putenv("TLENDER_NO_CLAMP=1");
    s.render.samples = 4096; // the reference without the tree (the pick by power: the old way)
    s.render.light_tree = 0;
    float m_ref = rx_render(&s, false, ref, NULL);
    float mean[2][2] = { { 0, 0 }, { 0, 0 } }, noise[2] = { 0, 0 };
    for (int dev = 0; dev < (g_gpu_ok ? 2 : 1); dev++)
        for (int on = 0; on < 2; on++) {
            s.render.samples = 64;
            s.render.light_tree = on;
            mean[dev][on] = rx_render(&s, dev == 1, img, NULL);
            if (dev == 0) noise[on] = (float)(rmse(img, ref, px * 3) / m_ref);
        }
    // (64 samples by power alone come out a little dark: its rare bright picks are the long tail of the noise)
    CHECK(fabsf(mean[0][1] - m_ref) / m_ref < 0.01f && fabsf(mean[0][0] - m_ref) / m_ref < 0.05f,
          "árvore de luzes CPU: média %.4f, sem ela %.4f, referência %.4f", mean[0][1], mean[0][0], m_ref);
    CHECK(noise[1] < noise[0] * 0.8f, "árvore de luzes: ruído com 64 amostras %.4f, sem ela %.4f", noise[1], noise[0]);
    if (g_gpu_ok)
        CHECK(fabsf(mean[1][1] - mean[0][1]) / mean[0][1] < 0.015f && fabsf(mean[1][0] - mean[0][0]) / mean[0][0] < 0.015f,
              "árvore de luzes CPU x GPU: %.4f / %.4f (sem ela %.4f / %.4f)", mean[0][1], mean[1][1], mean[0][0], mean[1][0]);
    // Render X too
    rx_settings(&s, 64, 0.0f, true);
    s.render.light_tree = 1;
    float xc = rx_render(&s, false, NULL, NULL);
    CHECK(fabsf(xc - m_ref) / m_ref < 0.04f, "árvore de luzes no Render X (CPU): %.4f, Ray Tracing %.4f", xc, m_ref);
    if (g_gpu_ok) {
        float xg = rx_render(&s, true, NULL, NULL);
        CHECK(fabsf(xg - xc) / xc < 0.02f, "árvore de luzes no Render X, CPU x GPU: %.4f / %.4f", xc, xg);
    }
    _putenv("TLENDER_NO_CLAMP=");
    free(ref);
    free(img);
    // .tlend: written only when off; older files: on
    View3D v;
    view3d_init(&v);
    const char* path = "tlender_test_ltree.tlend";
    static Scene back;
    s.render.light_tree = 0;
    bool ok = scene_save_file(&s, &v, path, err, sizeof err) && scene_load_file(&back, &v, path, err, sizeof err);
    CHECK(ok && back.render.light_tree == 0, "árvore de luzes desligada salva e lida: %s", err);
    if (ok) scene_clear(&back);
    s.render.light_tree = 1;
    ok = scene_save_file(&s, &v, path, err, sizeof err) && scene_load_file(&back, &v, path, err, sizeof err);
    CHECK(ok && back.render.light_tree == 1, "árvore de luzes ligada salva e lida: %s", err);
    if (ok) scene_clear(&back);
    remove(path);
    scene_clear(&s);
}

static void test_renderx(void) {
    test_film_transparent();
    test_light_tree();
    printf("Render X: teste do forno (cache, filtro Gauss, adaptativo)\n");
    static Scene s;
    scene_init_empty(&s);
    int si = scene_add_primitive(&s, PRIM_ICO_SPHERE, v3(0, 0, 0));
    s.objects[si].color[0] = s.objects[si].color[1] = s.objects[si].color[2] = 0.5f;
    add_camera(&s, v3(0, -6, 0), v3(TL_DEG2RAD(90.0f), 0, 0), 600.0f);
    s.render.res_x = s.render.res_y = 24;
    s.render.res_percent = 100;
    s.render.max_bounces = 8;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
    rx_settings(&s, 256, 0.01f, true);
    float m = rx_render(&s, false, NULL, NULL);
    CHECK(fabsf(m - 0.5f) < 0.01f, "CPU: radiância %.4f (esperado 0.5)", m);
    if (g_gpu_ok) {
        m = rx_render(&s, true, NULL, NULL);
        CHECK(fabsf(m - 0.5f) < 0.01f, "GPU: radiância %.4f (esperado 0.5)", m);
    }
    scene_clear(&s);

    printf("Render X: quarto fechado (luz indireta) contra o Ray Tracing\n");
    build_room_scene(&s, 64, 48);
    s.render.samples = 512;
    float ref = rx_render(&s, false, NULL, NULL);
    rx_settings(&s, 512, 0.0f, true);
    float cpu_cache = rx_render(&s, false, NULL, NULL);
    CHECK(fabsf(cpu_cache - ref) / ref < 0.04f, "CPU com cache: %.4f, Ray Tracing %.4f (%+.1f%%)", cpu_cache, ref,
          100.0f * (cpu_cache - ref) / ref);
    s.render.x_gi_cache = 0;
    float cpu_nocache = rx_render(&s, false, NULL, NULL);
    CHECK(fabsf(cpu_nocache - ref) / ref < 0.015f, "CPU sem cache (sem viés): %.4f (%+.1f%%)", cpu_nocache,
          100.0f * (cpu_nocache - ref) / ref);
    if (g_gpu_ok) {
        s.render.engine = RENDER_ENGINE_RT;
        float gref = rx_render(&s, true, NULL, NULL);
        rx_settings(&s, 512, 0.0f, true);
        float gpu_cache = rx_render(&s, true, NULL, NULL);
        CHECK(fabsf(gpu_cache - gref) / gref < 0.04f, "GPU com cache: %.4f, Ray Tracing %.4f (%+.1f%%)", gpu_cache, gref,
              100.0f * (gpu_cache - gref) / gref);
        printf("  CPU: Ray Tracing %.4f, Render X %.4f (sem cache %.4f) | GPU: Ray Tracing %.4f, Render X %.4f\n", ref,
               cpu_cache, cpu_nocache, gref, gpu_cache);
        CHECK(fabsf(gpu_cache - cpu_cache) / cpu_cache < 0.015f, "CPU x GPU (Render X): %.4f / %.4f", cpu_cache, gpu_cache);
    }

    printf("Render X: amostragem adaptativa\n");
    for (int dev = 0; dev < (g_gpu_ok ? 2 : 1); dev++) {
        if (dev == 1) { // a GPU only fills up with a larger image
            scene_clear(&s);
            build_room_scene(&s, 256, 192);
        }
        // The full render first: it also warms the GPU up before the timed adaptive one.
        rx_settings(&s, 1024, 0.0f, true);
        double t_adapt = 0.0, t_full = 0.0;
        float full = rx_render(&s, dev == 1, NULL, &t_full);
        s.render.x_threshold = 0.05f;
        float adapt = rx_render(&s, dev == 1, NULL, &t_adapt);
        CHECK(fabsf(adapt - full) / full < 0.01f && t_adapt < t_full * 0.8,
              "%s: mesma média (%.4f / %.4f) em menos tempo (%.3f s / %.3f s)", dev ? "GPU" : "CPU", adapt, full, t_adapt,
              t_full);
    }
    // The Ray Tracing with its Noise Threshold (render wave of 2026-11-13): the same check, plus CPU x GPU on the
    // adaptive images (both stop the same pixels: the image of each device against its own full render, and the two
    // adaptive ones against each other)
    printf("Ray Tracing: amostragem adaptativa (CPU, GPU e paridade)\n");
    {
        float adapt_dev[2] = { 0.0f, 0.0f };
        for (int dev = 0; dev < (g_gpu_ok ? 2 : 1); dev++) {
            scene_clear(&s);
            build_room_scene(&s, dev ? 256 : 96, dev ? 192 : 72);
            s.render.engine = RENDER_ENGINE_RT;
            s.render.samples = 1024;
            s.render.x_min_samples = 16;
            s.render.adaptive = 0;
            double t_full = 0.0, t_adapt = 0.0;
            float full = rx_render(&s, dev == 1, NULL, &t_full);
            s.render.adaptive = 1;
            s.render.x_threshold = 0.05f;
            float adapt = rx_render(&s, dev == 1, NULL, &t_adapt);
            adapt_dev[dev] = adapt;
            // the CPU skips converged pixels outright; on the GPU a warp only leaves when all its pixels do (bench-adaptive:
            // little gain there), so not slower is what it promises
            CHECK(fabsf(adapt - full) / full < 0.01f && t_adapt < t_full * (dev ? 1.05 : 0.8),
                  "Ray Tracing %s: mesma média (%.4f / %.4f) em menos tempo (%.3f s / %.3f s)", dev ? "GPU" : "CPU", adapt,
                  full, t_adapt, t_full);
        }
        if (g_gpu_ok) { // the same scene and size on both devices
            scene_clear(&s);
            build_room_scene(&s, 96, 72);
            s.render.engine = RENDER_ENGINE_RT;
            s.render.samples = 1024;
            s.render.x_min_samples = 16;
            s.render.adaptive = 1;
            s.render.x_threshold = 0.05f;
            size_t px = 96 * 72;
            float* a = malloc(px * 12);
            float* b = malloc(px * 12);
            float mc = rx_render(&s, false, a, NULL), mg = rx_render(&s, true, b, NULL);
            float e = a && b ? (float)(rmse(a, b, px * 3) / mc) : 1.0f;
            CHECK(fabsf(mc - mg) / mc < 0.015f && e < 0.12f, "Ray Tracing adaptativo CPU x GPU: média %.4f / %.4f, RMSE "
                  "relativo %.4f (o ruído das duas)", mc, mg, e);
            free(a);
            free(b);
        }
        (void)adapt_dev;
        // .tlend: the 7th field of "renderx"; a file without it (before) keeps the Ray Tracing without it
        View3D v;
        view3d_init(&v);
        char err[256] = "";
        const char* path = "tlender_test_rt_adaptive.tlend";
        static Scene back;
        s.render.adaptive = 0;
        bool ok = scene_save_file(&s, &v, path, err, sizeof err) && scene_load_file(&back, &v, path, err, sizeof err);
        CHECK(ok && back.render.adaptive == 0, "Ray Tracing adaptativo desligado salvo e lido: %s", err);
        if (ok) scene_clear(&back);
        s.render.adaptive = 1;
        ok = scene_save_file(&s, &v, path, err, sizeof err) && scene_load_file(&back, &v, path, err, sizeof err);
        CHECK(ok && back.render.adaptive == 1, "Ray Tracing adaptativo ligado salvo e lido: %s", err);
        if (ok) scene_clear(&back);
        // the same file with the line as before (6 fields): off
        FILE* f = fopen(path, "rb");
        char* buf = NULL;
        long n = 0;
        if (f) {
            fseek(f, 0, SEEK_END);
            n = ftell(f);
            fseek(f, 0, SEEK_SET);
            buf = malloc((size_t)n + 1);
            if (buf && fread(buf, 1, (size_t)n, f) == (size_t)n) buf[n] = '\0';
            fclose(f);
        }
        char* rx = buf ? strstr(buf, "\nrenderx ") : NULL;
        char* eol = rx ? strchr(rx + 1, '\n') : NULL;
        bool cut = false;
        if (eol && eol[-1] == '1' && eol[-2] == ' ') { // drop " 1"
            memmove(eol - 2, eol, strlen(eol) + 1);
            cut = (f = fopen(path, "wb")) != NULL;
            if (cut) {
                fwrite(buf, 1, strlen(buf), f);
                fclose(f);
            }
        }
        ok = cut && scene_load_file(&back, &v, path, err, sizeof err);
        CHECK(ok && back.render.adaptive == 0, "arquivo de antes (renderx com 6 campos): Ray Tracing sem adaptativo %s", err);
        if (ok) scene_clear(&back);
        free(buf);
        remove(path);
        render_settings_default(&back.render);
        CHECK(back.render.adaptive == 0 && back.render.x_threshold == 0.01f, "cena nova: Ray Tracing sem amostragem "
              "adaptativa (bench-adaptive: não ganha até 1024 amostras), limiar 0,01 para quando ligar");
    }
    scene_clear(&s);

    printf("Render X: cena padrão, CPU x GPU e brilho do Ray Tracing\n");
    scene_init_default(&s);
    s.render.res_percent = 10;
    s.render.samples = 512;
    s.render.denoise = 0;
    float rt = rx_render(&s, false, NULL, NULL);
    rx_settings(&s, 512, 0.01f, true);
    float xc = rx_render(&s, false, NULL, NULL);
    CHECK(fabsf(xc - rt) / rt < 0.03f, "CPU: Render X %.4f, Ray Tracing %.4f", xc, rt);
    if (g_gpu_ok) {
        float xg = rx_render(&s, true, NULL, NULL);
        CHECK(fabsf(xg - xc) / xc < 0.02f, "GPU %.4f, CPU %.4f", xg, xc);
    }

    printf("Render X: arquivo .tlend v7\n");
    s.render.x_min_samples = 24;
    s.render.x_threshold = 0.005f;
    s.render.x_gi_cache = 0;
    s.render.x_cache_radius = 12.0f;
    s.render.x_cache_passes = 9;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_renderx.tlend";
    static Scene back;
    bool ok = scene_save_file(&s, &v, path, err, sizeof err) && scene_load_file(&back, &v, path, err, sizeof err);
    CHECK(ok && back.render.engine == RENDER_ENGINE_X && back.render.x_min_samples == 24 &&
              fabsf(back.render.x_threshold - 0.005f) < 1e-6f && back.render.x_gi_cache == 0 &&
              back.render.x_cache_radius == 12.0f && back.render.x_cache_passes == 9,
          "motor e ajustes do Render X salvos e lidos: %s", err);
    if (ok) scene_clear(&back);
    remove(path);
    scene_clear(&s);
}

// `tlender_tests bench-x [sweep]`: noise against time, on the GPU. Each engine has its own reference (8192 samples,
// Render X without adaptive sampling): the RMSE to it (linear, relative to the mean) is the noise left, and the
// difference between the two references is Render X's bias (the cache and the softer Gaussian filter). Then both
// engines render the room and the heavy scene with several sample counts. "sweep" instead tries cache settings on
// the room and reports the bias of each.
static double bench_x_render(Scene* s, float* img, float* mean) {
    double t = 0.0;
    *mean = rx_render(s, true, img, &t);
    return t;
}

// `tlender_tests bench-adaptive`: the Ray Tracing with and without its Noise Threshold on the GPU, 960 x 540: time and
// noise (RMSE against an 8192-sample reference, relative to its mean) at the same maximum of samples, on the room
// (indirect light) and the heavy scene (direct light, a large World).
static int bench_x(bool sweep);

// `tlender_tests bench-lights [n]`: the light tree on the GPU, 960 x 540, n x n lights (16: 256): both engines with and
// without it at 64 and 256 samples, time and noise against a 4096-sample reference.
static int bench_lights(int n) {
    char err[256] = "";
    if (!test_gpu_device(err, sizeof err)) {
        printf("sem GPU: %s\n", err);
        return 1;
    }
    g_gpu_ok = true;
    static Scene s;
    int w = 960, h = 540;
    size_t px = (size_t)w * h;
    float* ref = malloc(px * 12);
    float* img = malloc(px * 12);
    float m_ref, m;
    build_lights_scene(&s, w, h, n);
    s.render.engine = RENDER_ENGINE_RT;
    s.render.samples = 4096;
    s.render.light_tree = 1;
    double t = bench_x_render(&s, ref, &m_ref);
    printf("muitas luzes (%d): referência de 4096 spp em %.1f s\n", n * n + 1, t);
    save_png(ref, w, h, "bench_lights_ref.png");
    static const int spp[2] = { 64, 256 };
    for (int engine = 0; engine < 2; engine++)
        for (int k = 0; k < 2; k++)
            for (int on = 0; on < 2; on++) {
                if (engine == 0) {
                    s.render.engine = RENDER_ENGINE_RT;
                    s.render.samples = spp[k];
                } else {
                    rx_settings(&s, spp[k], 0.0f, true);
                }
                s.render.light_tree = on;
                bench_x_render(&s, img, &m); // warm
                t = bench_x_render(&s, img, &m);
                printf("BENCH %-11s %4d spp, árvore %s: %.3f s, ruído %.4f, média %+.2f%%\n", engine ? "Render X" : "Ray Tracing",
                       spp[k], on ? "sim" : "não", t, rmse(img, ref, px * 3) / m_ref, 100.0 * (m - m_ref) / m_ref);
                if (spp[k] == 64) {
                    char file[64];
                    snprintf(file, sizeof file, "bench_lights_%s_%s_64.png", engine ? "x" : "rt", on ? "tree" : "power");
                    save_png(img, w, h, file);
                }
            }
    scene_clear(&s);
    free(ref);
    free(img);
    gpu_device_destroy(&g_gpu);
    return 0;
}

// The error of img against ref blurred by a (2r+1)^2 box: what is left of the noise at a distance (blue noise pushes it
// to the finest scale, where a blur, the eye and a denoiser remove it), relative to the reference's mean.
static double lowpass_error(const float* img, const float* ref, int w, int h, int r, double mean) {
    double sum = 0.0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            for (int c = 0; c < 3; c++) {
                double e = 0.0;
                int n = 0;
                for (int dy = -r; dy <= r; dy++)
                    for (int dx = -r; dx <= r; dx++) {
                        int xx = x + dx, yy = y + dy;
                        if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                        size_t i = ((size_t)yy * w + xx) * 3 + c;
                        e += img[i] - ref[i];
                        n++;
                    }
                e /= n;
                sum += e * e;
            }
    return sqrt(sum / ((double)w * h * 3)) / mean;
}

// `tlender_tests bench-bluenoise`: blue noise across the screen (kernel_random.h) on the GPU, 640 x 360, the room and
// the many lights: at 1, 4 and 16 samples, with and without it, the error (RMSE), the error blurred over 5 x 5 pixels
// and the error after Open Image Denoise (albedo and normal), each against a 4096-sample reference.
static int bench_bluenoise(void) {
    char err[256] = "";
    if (!test_gpu_device(err, sizeof err)) {
        printf("sem GPU: %s\n", err);
        return 1;
    }
    g_gpu_ok = true;
    static Scene s;
    int w = 640, h = 360;
    size_t px = (size_t)w * h;
    float* ref = malloc(px * 12);
    float* img = malloc(px * 12);
    float* alb = malloc(px * 12);
    float* nrm = malloc(px * 12);
    float* den = malloc(px * 12);
    for (int scene = 0; scene < 2; scene++) {
        if (scene == 0) build_room_scene(&s, w, h);
        else build_lights_scene(&s, w, h, 8);
        s.render.engine = RENDER_ENGINE_RT;
        s.render.denoise = 0;
        s.render.samples = 4096;
        float m_ref = 0.0f;
        bench_x_render(&s, ref, &m_ref);
        static const int spp[3] = { 1, 4, 16 };
        for (int k = 0; k < 3; k++)
            for (int bn = 0; bn < 2; bn++) {
                _putenv(bn ? "TLENDER_BLUE_NOISE=1" : "TLENDER_BLUE_NOISE="); // (off by default)
                s.render.samples = spp[k];
                GpuRenderJob* job = gpu_render_start(&g_gpu, &s, err, sizeof err);
                if (!job) continue;
                gpu_render_wait(job);
                gpu_render_read(job, img, alb, nrm);
                gpu_render_free(job);
                double e_raw = rmse(img, ref, px * 3) / m_ref, e_low = lowpass_error(img, ref, w, h, 2, m_ref);
                double e_den = -1.0;
                if (denoise_image_ex(img, alb, nrm, den, w, h, 2, err, sizeof err)) e_den = rmse(den, ref, px * 3) / m_ref;
                printf("BENCH %s %2d spp, blue noise %s: ruído %.4f, borrado 5x5 %.4f, depois do OIDN %.4f\n",
                       scene ? "luzes" : "quarto", spp[k], bn ? "sim" : "não", e_raw, e_low, e_den);
                if (spp[k] == 1 && scene == 0) save_png(img, w, h, bn ? "bench_bn_room_1_blue.png" : "bench_bn_room_1_white.png");
            }
        _putenv("TLENDER_BLUE_NOISE=");
        scene_clear(&s);
    }
    free(ref), free(img), free(alb), free(nrm), free(den);
    gpu_device_destroy(&g_gpu);
    return 0;
}

static int bench_adaptive(void) {
    char err[256] = "";
    if (!test_gpu_device(err, sizeof err)) {
        printf("sem GPU: %s\n", err);
        return 1;
    }
    g_gpu_ok = true;
    static Scene s;
    int w = 960, h = 540;
    size_t px = (size_t)w * h;
    float* ref = malloc(px * 12);
    float* img = malloc(px * 12);
    float m_ref, m;
    for (int scene = 0; scene < 2; scene++) {
        if (scene == 0) build_room_scene(&s, w, h);
        else {
            build_heavy_scene(&s);
            s.render.res_x = w;
            s.render.res_y = h;
        }
        const char* name = scene == 0 ? "quarto" : "pesada";
        s.render.engine = RENDER_ENGINE_RT;
        s.render.denoise = 0;
        s.render.adaptive = 0;
        s.render.samples = 8192;
        double t_ref = bench_x_render(&s, ref, &m_ref);
        printf("%s: referência de 8192 spp em %.1f s\n", name, t_ref);
        static const int spp[3] = { 64, 256, 1024 };
        static const float thr[2] = { 0.01f, 0.02f };
        for (int k = 0; k < 3; k++) {
            s.render.samples = spp[k];
            s.render.adaptive = 0;
            bench_x_render(&s, img, &m); // warm
            double t = bench_x_render(&s, img, &m);
            printf("BENCH %s %4d spp sem adaptativo: %.3f s, ruído %.4f\n", name, spp[k], t, rmse(img, ref, px * 3) / m_ref);
            for (int a = 0; a < 2; a++) {
                s.render.adaptive = 1;
                s.render.x_threshold = thr[a];
                s.render.x_min_samples = 16;
                t = bench_x_render(&s, img, &m);
                printf("BENCH %s %4d spp adaptativo %.2f: %.3f s, ruído %.4f, média %+.2f%%\n", name, spp[k], thr[a], t,
                       rmse(img, ref, px * 3) / m_ref, 100.0 * (m - m_ref) / m_ref);
            }
        }
        scene_clear(&s);
    }
    free(ref);
    free(img);
    gpu_device_destroy(&g_gpu);
    return 0;
}

static int bench_x(bool sweep) {
    char err[256] = "";
    if (!test_gpu_device(err, sizeof err)) {
        printf("sem GPU: %s\n", err);
        return 1;
    }
    g_gpu_ok = true;
    static Scene s;
    int w = 960, h = 540;
    size_t px = (size_t)w * h;
    float* ref_rt = malloc(px * 12);
    float* ref_x = malloc(px * 12);
    float* img = malloc(px * 12);
    float m_rt, m_x, m;
    if (sweep) {
        build_room_scene(&s, w, h);
        s.render.samples = 4096;
        double t = bench_x_render(&s, ref_rt, &m_rt);
        printf("quarto: Ray Tracing 4096 spp em %.1f s (média %.4f)\n", t, m_rt);
        rx_settings(&s, 1024, 0.0f, false);
        t = bench_x_render(&s, img, &m);
        printf("SWEEP sem cache: %.2f s, média %+.2f%%\n", t, 100.0 * (m - m_rt) / m_rt);
        // The same room open to a white World, without the lamp: is the bias in the cache or in its direct light?
        Scene* o = &s;
        for (int i = 0; i < o->object_count; i++)
            if (o->objects[i].type == OBJ_LIGHT || (i == 3)) o->objects[i].visible = false, o->objects[i].hide = true; // lamp and front wall
        o->render.world_color[0] = o->render.world_color[1] = o->render.world_color[2] = 1.0f;
        o->render.engine = RENDER_ENGINE_RT;
        o->render.samples = 2048;
        float m_open;
        bench_x_render(o, ref_rt, &m_open);
        rx_settings(o, 1024, 0.0f, true);
        bench_x_render(o, img, &m);
        printf("SWEEP aberto ao mundo, sem lâmpada: média %+.2f%%\n", 100.0 * (m - m_open) / m_open);
        build_room_scene(&s, w, h);
        static const float radius[3] = { 4.0f, 8.0f, 16.0f };
        static const int passes[3] = { 8, 16, 64 };
        for (int r = 0; r < 3; r++)
            for (int p = 0; p < 3; p++) {
                rx_settings(&s, 1024, 0.0f, true);
                s.render.x_cache_radius = radius[r];
                s.render.x_cache_passes = passes[p];
                t = bench_x_render(&s, img, &m);
                printf("SWEEP raio %4.1f px, %2d passes: %.2f s, média %+.2f%%\n", radius[r], passes[p], t,
                       100.0 * (m - m_rt) / m_rt);
            }
    }
    for (int scene = 0; scene < 2 && !sweep; scene++) {
        if (scene == 0) build_room_scene(&s, w, h);
        else {
            build_heavy_scene(&s);
            s.render.res_x = w;
            s.render.res_y = h;
        }
        const char* name = scene == 0 ? "quarto" : "pesada";
        s.render.engine = RENDER_ENGINE_RT;
        s.render.samples = 8192;
        double t_rt = bench_x_render(&s, ref_rt, &m_rt);
        rx_settings(&s, 8192, 0.0f, true);
        double t_x = bench_x_render(&s, ref_x, &m_x);
        printf("%s: referências de 8192 spp: Ray Tracing %.1f s, Render X %.1f s; viés do Render X: média %+.2f%%, "
               "RMSE %.4f\n", name, t_rt, t_x, 100.0 * (m_x - m_rt) / m_rt, rmse(ref_x, ref_rt, px * 3) / m_rt);
        save_png(ref_rt, w, h, scene == 0 ? "bench_x_room_ref.png" : "bench_x_heavy_ref.png");
        static const int spp[4] = { 32, 64, 128, 256 };
        for (int engine = 0; engine < 2; engine++)
            for (int k = 0; k < 4; k++) {
                if (engine == 0) {
                    s.render.engine = RENDER_ENGINE_RT;
                    s.render.samples = spp[k];
                } else {
                    rx_settings(&s, spp[k], 0.01f, true);
                }
                double t = bench_x_render(&s, img, &m);
                const float* ref = engine ? ref_x : ref_rt;
                printf("BENCH %-11s %4d spp: %.3f s, ruído (RMSE) %.4f\n", engine ? "Render X" : "Ray Tracing", spp[k], t,
                       rmse(img, ref, px * 3) / m_rt);
                if (spp[k] == 128) {
                    char file[64];
                    snprintf(file, sizeof file, "bench_x_%s_%s_128.png", scene == 0 ? "room" : "heavy", engine ? "x" : "rt");
                    save_png(img, w, h, file);
                }
            }
        scene_clear(&s);
    }
    free(ref_rt);
    free(ref_x);
    free(img);
    gpu_device_destroy(&g_gpu);
    return 0;
}

// Fluidity (session U2 of wave 0.08): "changing a lamp or the sun while rendering stutters, the sliders stutter, moving the
// layout's windows stutters". The Rendered viewport's job rewrites only its kernel data for lights, materials of the same
// shape, a World of one color and the bounces (render_patch_apply, gpu_render_patch), keeps its scene when the area
// changes size (gpu_render_resize), and the rules of viewport_hash.c say which change takes what.
// `tlender_tests fluidez`; `bench-fluidez [arquivo.tlend]` measures a full build against a patch.

static int fz_light(const Scene* s) {
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_LIGHT) return i;
    return -1;
}

static Node* fz_principled(Scene* s, int m) {
    NodeTree* t = s->materials[m].tree;
    for (int n = 0; t && n < t->node_count; n++)
        if (t->nodes[n].type == NODE_BSDF_PRINCIPLED) return &t->nodes[n];
    return NULL;
}

static bool fz_build(Scene* s, RenderScene* rs, bool patchable) {
    RenderCamera cam;
    render_camera_from_scene(s, render_find_camera(s), 64, 48, &cam);
    char err[256] = "";
    render_next_build_patchable(patchable);
    bool ok = render_scene_build_ex(s, &cam, 4, rs, err, sizeof err);
    render_next_build_patchable(false);
    return ok;
}

// The patched copy against a new build of the scene as it is now: the parts the patch keeps, float for float.
static double fz_compare(const RenderPatch* p, const RenderScene* fresh) {
    double worst = 0.0;
    if (fresh->nkfloats < p->head_n) return 1e30;
    for (uint32_t i = 0; i < p->head_n; i++) {
        float a = p->head[i], b = fresh->kfloats[i];
        if (a == b || (a != a && b != b)) continue;
        double d = fabs((double)a - (double)b) / (fabs((double)b) > 1.0 ? fabs((double)b) : 1.0);
        if (d > worst) worst = d;
    }
    for (uint32_t i = 0; i < p->tail_n; i++) {
        double d = fabs((double)p->tail[i] - (double)fresh->kfloats[p->tail_off + i]);
        if (d > worst) worst = d;
    }
    return worst;
}

// One change of the scene: the patch of `what` applies (or is refused) and gives the kernel data of a new build.
static void fz_case(Scene* s, RenderScene* base, unsigned what, bool expect_ok, const char* name) {
    bool ok = render_patch_apply(s, base->patch, what);
    CHECK(ok == expect_ok, "fluidez: %s: o patch %s", name, expect_ok ? "se aplica" : "é recusado (novo build)");
    if (!ok || !expect_ok) return;
    RenderScene fresh;
    if (!fz_build(s, &fresh, false)) {
        CHECK(false, "fluidez: %s: build", name);
        return;
    }
    double d = fz_compare(base->patch, &fresh);
    CHECK(d < 1e-5, "fluidez: %s: o kfloats remendado = o de um build novo (pior diferença %.2g)", name, d);
    render_scene_free(&fresh);
}

static void test_fluidez_patch(void) {
    printf("Fluidez: mudanças que só regravam o kfloats\n");
    static Scene s;
    scene_init_default(&s);
    int li = fz_light(&s);
    scene_add_light_type(&s, v3(2.0f, -2.0f, 4.0f), LIGHT_SUN);
    // a material with a node program (a Noise into the Base Color) and the default one
    int m = scene_add_material(&s, "Ruído");
    NodeTree* t = s.materials[m].tree;
    int noise = nodetree_add_node(t, NODE_TEX_NOISE, -300, 0);
    Node* pr = fz_principled(&s, m);
    int pri = (int)(pr - t->nodes);
    nodetree_link(t, noise, 1, pri, 0); // Color -> Base Color
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH && s.objects[i].slot_count > 0) s.objects[i].mat_slots[0] = m;
    scene_evaluate(&s, -1);
    RenderScene base;
    bool built = fz_build(&s, &base, true);
    CHECK(built && base.patch, "fluidez: o build guarda o registro do patch (render_next_build_patchable)");
    if (!built || !base.patch) return;
    CHECK(base.patch->nlamps == 2 && base.patch->nlights >= 2, "fluidez: 2 lâmpadas no registro (%d)", base.patch->nlamps);

    // a lamp's power, color, size and place
    if (li >= 0) {
        s.objects[li].light_power_w *= 3.0f;
        s.objects[li].light_color[1] = 0.25f;
        s.objects[li].light_size = 0.5f;
        s.objects[li].loc = v3_add(s.objects[li].loc, v3(0.5f, -1.0f, 0.25f));
        scene_evaluate(&s, -1);
        fz_case(&s, &base, RPATCH_LIGHTS | RPATCH_OBJECTS, true, "potência, cor, tamanho e lugar de uma lâmpada");
    }
    // the sun's strength and direction
    int sun = s.object_count - 1;
    s.objects[sun].light_power_w = 7.5f;
    s.objects[sun].rot = v3(0.6f, 0.1f, 1.2f);
    scene_evaluate(&s, -1);
    fz_case(&s, &base, RPATCH_LIGHTS | RPATCH_OBJECTS, true, "força e direção do sol");
    // material values: the Noise's scale, the Principled's roughness and metallic (same program size)
    t->nodes[noise].in[2][0] = 11.0f;
    t->nodes[pri].in[2][0] = 0.85f;
    t->nodes[pri].in[1][0] = 0.4f;
    fz_case(&s, &base, RPATCH_MATERIALS, true, "valores de um material com nodes");
    // the default material's Base Color (a constant Principled)
    Node* p0 = fz_principled(&s, 0);
    if (p0) {
        p0->in[0][0] = 0.1f;
        p0->in[0][2] = 0.9f;
        fz_case(&s, &base, RPATCH_MATERIALS, true, "cor base de um Principled sem nodes");
    }
    // the bounces and the pixel filter
    s.render.max_bounces = 3;
    s.render.diffuse_bounces = 2;
    s.render.filter_width = 2.5f;
    fz_case(&s, &base, RPATCH_SETTINGS, true, "saltos e filtro de pixel");
    // the World's color (a World of one color)
    float wc[3] = { 0.2f, 0.3f, 0.6f };
    world_set_color(&s.world, &s.render, wc, 1.5f);
    fz_case(&s, &base, RPATCH_WORLD, true, "cor do mundo");
    // what takes a new build: another light, another engine, a node that changes the program's size
    t->nodes[pri].in[0][0] = 0.5f;
    nodetree_link(t, noise, 0, pri, 2); // Fac -> Roughness: a longer program
    fz_case(&s, &base, RPATCH_MATERIALS, false, "uma ligação nova no material");
    render_scene_free(&base);
    built = fz_build(&s, &base, true);
    s.render.engine = RENDER_ENGINE_X;
    if (built) fz_case(&s, &base, RPATCH_SETTINGS, false, "outro motor de render");
    s.render.engine = RENDER_ENGINE_RT;
    render_scene_free(&base);
    built = fz_build(&s, &base, true);
    scene_add_light_type(&s, v3(-2.0f, 0.0f, 3.0f), LIGHT_POINT);
    scene_evaluate(&s, -1);
    if (built) fz_case(&s, &base, RPATCH_LIGHTS, false, "uma luz nova");
    render_scene_free(&base);
    scene_clear(&s);
}

static void test_fluidez_rules(void) {
    printf("Fluidez: o que cada mudança pede (viewport_hash.c)\n");
    uint64_t a[VPH_COUNT], b[VPH_COUNT];
    for (int i = 0; i < VPH_COUNT; i++) a[i] = b[i] = (uint64_t)i * 977u + 1u;
    CHECK(vp_update_kind(a, b) == 0, "fluidez: nada mudou: nada a fazer");
    b[VPH_LIGHTS]++;
    CHECK(vp_update_kind(a, b) == RPATCH_LIGHTS, "fluidez: só as luzes: patch das luzes");
    b[VPH_AUX]++;
    b[VPH_MATERIALS]++;
    b[VPH_WORLD]++;
    b[VPH_SETTINGS_KD]++;
    unsigned k = vp_update_kind(a, b);
    CHECK(k == (RPATCH_LIGHTS | RPATCH_OBJECTS | RPATCH_MATERIALS | RPATCH_WORLD | RPATCH_SETTINGS),
          "fluidez: luzes, câmeras, materiais, mundo e saltos: só patches (0x%x)", k);
    int rebuild[] = { VPH_SETTINGS, VPH_OBJECTS, VPH_MESHES, VPH_HAIR, VPH_COLLECTIONS, VPH_PARTICLES, VPH_SIMS, VPH_FRAME };
    bool all = true;
    for (size_t i = 0; i < sizeof rebuild / sizeof rebuild[0]; i++) {
        uint64_t c[VPH_COUNT];
        memcpy(c, a, sizeof c);
        c[rebuild[i]]++;
        all = all && vp_update_kind(a, c) == VP_UPDATE_REBUILD;
    }
    CHECK(all, "fluidez: malhas, objetos, hair, partículas, simulações, o quadro e os ajustes estruturais: novo build");
    // the hold while dragging
    CHECK(!vp_hold_rebuild(false, 2.0, 0.0), "fluidez: sem arrastar, o build novo não espera");
    CHECK(!vp_hold_rebuild(true, 0.01, 0.0), "fluidez: uma cena leve acompanha o arraste a cada quadro");
    CHECK(vp_hold_rebuild(true, 0.5, 1.0) && !vp_hold_rebuild(true, 0.5, 2.1),
          "fluidez: uma cena de 0,5 s espera 2 s entre builds durante o arraste");
    CHECK(vp_hold_rebuild(true, 0.03, 0.2) && !vp_hold_rebuild(true, 0.03, 0.3), "fluidez: no mínimo 1/4 s entre builds");
    // the pixel size: every pixel by default (before, a viewport above 1 MP rendered at half resolution: blurred)
    RenderCamera cam;
    memset(&cam, 0, sizeof cam);
    cam.width = 2400;
    cam.height = 1300;
    vp_job_resolution(&cam, vp_pixel_size(0, 1.0f, true));
    CHECK(cam.width == 2400 && cam.height == 1300, "fluidez: viewport de 3 MP na GPU em resolução cheia (%dx%d)", cam.width,
          cam.height);
#ifdef __ANDROID__
    const int auto_200 = 2; // a phone's dense screen
#else
    const int auto_200 = 1; // Windows: every pixel whatever the scaling (Blender's native pixel size there)
#endif
    CHECK(vp_pixel_size(0, 2.0f, true) == auto_200 && vp_pixel_size(4, 1.0f, true) == 4 && vp_pixel_size(0, 1.0f, false) == 3,
          "fluidez: tamanho do pixel automático (telas de 200%%), fixo e na CPU");
    { // the preference from before its revision (a bare "8x" under "8x MSAA": the view at 1/8, blurred) comes back to
      // Automatic once; saved again, the choice stays
        const char* pp = "tlender_test_pixel_size.ini";
        Prefs* p = calloc(1, sizeof *p);
        FILE* f = fopen(pp, "wb");
        if (f) {
            fputs("[viewport]\npixel_size = 8\nviewport_aa = 4\n", f);
            fclose(f);
        }
        bool ok = p && f;
        if (ok) prefs_default(p);
        ok = ok && prefs_load(p, pp);
        CHECK(ok && p->pixel_size == 0, "fluidez: Tamanho do pixel 8 de antes volta para Automático (%d)", ok ? p->pixel_size : -1);
        if (ok) {
            p->pixel_size = 4;
            ok = prefs_save(p, pp);
            prefs_default(p);
            ok = ok && prefs_load(p, pp);
        }
        CHECK(ok && p->pixel_size == 4, "fluidez: Tamanho do pixel escolhido depois fica (%d)", ok ? p->pixel_size : -1);
        free(p);
        remove(pp);
    }
    // the settings that only change kernel data and those that make a new job
    RenderSettings r1, r2, k1, k2;
    render_settings_default(&r1);
    r2 = r1;
    r2.max_bounces = 2;
    r2.filter_width = 3.0f;
    r2.out.file_format = r1.out.file_format + 1;
    r2.denoise = !r1.denoise;
    render_settings_struct_key(&r1, &k1);
    render_settings_struct_key(&r2, &k2);
    CHECK(memcmp(&k1, &k2, sizeof k1) == 0, "fluidez: saltos, filtro, saída e denoiser não pedem um job novo");
    r2.engine = RENDER_ENGINE_X;
    render_settings_struct_key(&r2, &k2);
    CHECK(memcmp(&k1, &k2, sizeof k1) != 0, "fluidez: o motor pede um job novo");
}

// The GPU: a patched job renders what a new job of the changed scene renders; a resized job what a new job of that size does.
static void fz_render(GpuRenderJob* j, const RenderCamera* cam, int samples, float* out) {
    gpu_render_restart(j, cam, samples);
    double t0 = tl_time_seconds();
    RenderStatus st;
    do {
        gpu_render_step(j);
        gpu_render_get_status(j, &st);
        if (st.compiling) tl_sleep_seconds(0.005);
    } while (!st.finished && tl_time_seconds() - t0 < 600.0);
    gpu_render_read(j, out, NULL, NULL);
}

static double fz_diff(const float* a, const float* b, int n) {
    double sum = 0.0, ref = 0.0;
    for (int i = 0; i < n * 3; i++) {
        sum += fabs((double)a[i] - (double)b[i]);
        ref += fabs((double)b[i]);
    }
    return ref > 0.0 ? sum / ref : sum;
}

static void test_fluidez_gpu(void) {
    if (!g_gpu_ok) return;
    printf("Fluidez: patch e redimensionar na GPU\n");
    static Scene s;
    scene_init_default(&s);
    scene_add_light_type(&s, v3(2.0f, -2.0f, 4.0f), LIGHT_SUN);
    scene_evaluate(&s, -1);
    RenderCamera cam;
    render_camera_from_scene(&s, render_find_camera(&s), 96, 64, &cam);
    char err[256] = "";
    render_next_build_patchable(true);
    GpuRenderJob* j = gpu_render_create(&g_gpu, &s, &cam, 16, err, sizeof err);
    render_next_build_patchable(false);
    CHECK(j && gpu_render_patchable(j), "fluidez GPU: o job da viewport pode receber patches (%s)", err);
    if (!j) return;
    float* a = malloc(sizeof(float) * 3 * 192 * 128);
    float* b = malloc(sizeof(float) * 3 * 192 * 128);
    int li = fz_light(&s);
    s.objects[li].light_power_w *= 4.0f;
    s.objects[li].light_color[0] = 0.3f;
    s.objects[s.object_count - 1].light_power_w = 9.0f; // the sun
    Node* p0 = fz_principled(&s, 0);
    if (p0) p0->in[0][1] = 0.05f;
    scene_evaluate(&s, -1);
    bool ok = gpu_render_patch(j, &s, RPATCH_LIGHTS | RPATCH_OBJECTS | RPATCH_MATERIALS);
    CHECK(ok, "fluidez GPU: lâmpada, sol e material regravados no job");
    fz_render(j, &cam, 16, a);
    GpuRenderJob* f = gpu_render_create(&g_gpu, &s, &cam, 16, err, sizeof err);
    if (f) {
        fz_render(f, &cam, 16, b);
        double d = fz_diff(a, b, 96 * 64);
        CHECK(d < 1e-4, "fluidez GPU: o job remendado = um job novo da cena mudada (diferença %.2g)", d);
        gpu_render_free(f);
    }
    // a bigger area: the job's buffers grow, the scene stays
    RenderCamera big;
    render_camera_from_scene(&s, render_find_camera(&s), 192, 128, &big);
    ok = gpu_render_resize(j, 192, 128);
    CHECK(ok, "fluidez GPU: o job cresce para 192x128 sem refazer a cena");
    fz_render(j, &big, 16, a);
    f = gpu_render_create(&g_gpu, &s, &big, 16, err, sizeof err);
    if (f) {
        fz_render(f, &big, 16, b);
        double d = fz_diff(a, b, 192 * 128);
        CHECK(d < 1e-4, "fluidez GPU: depois de crescer = um job novo do tamanho novo (diferença %.2g)", d);
        gpu_render_free(f);
    }
    // a light that is added refuses the patch (the job is rebuilt)
    scene_add_light_type(&s, v3(0.0f, 0.0f, 5.0f), LIGHT_POINT);
    scene_evaluate(&s, -1);
    CHECK(!gpu_render_patch(j, &s, RPATCH_LIGHTS) && !gpu_render_patchable(j),
          "fluidez GPU: uma luz nova recusa o patch (o app faz um job novo)");
    gpu_render_free(j);
    free(a);
    free(b);
    scene_clear(&s);
}

static void test_fluidez_all(void) {
    test_fluidez_rules();
    test_fluidez_patch();
    test_fluidez_gpu();
}

// bench-fluidez [arquivo.tlend]: what a change of a lamp cost before (a new job: scene build and acceleration
// structures) and what it costs now (the patch), on the heavy bench scene or a file.
static int test_fluidez_bench(int argc, char** argv) {
    static Scene s;
    char err[256] = "";
    if (argc > 2) {
        static View3D v;
        if (!scene_load_file(&s, &v, argv[2], err, sizeof err)) {
            printf("Não abriu %s: %s\n", argv[2], err);
            return 1;
        }
    } else {
        build_heavy_scene(&s);
    }
    scene_evaluate(&s, -1);
    if (!test_gpu_device(err, sizeof err)) {
        printf("Sem GPU: %s\n", err);
        return 1;
    }
    int li = fz_light(&s);
    if (li < 0) li = scene_add_light(&s, v3(0.0f, 0.0f, 5.0f));
    scene_evaluate(&s, -1);
    RenderCamera cam;
    int ci = render_find_camera(&s);
    if (ci >= 0) render_camera_from_scene(&s, ci, 1920, 1080, &cam);
    else {
        printf("A cena não tem câmera\n");
        return 1;
    }
    for (int round = 0; round < 3; round++) {
        double t0 = tl_time_seconds();
        render_next_build_patchable(true);
        GpuRenderJob* j = gpu_render_create(&g_gpu, &s, &cam, 1, err, sizeof err);
        render_next_build_patchable(false);
        double build = tl_time_seconds() - t0;
        if (!j) {
            printf("Erro: %s\n", err);
            return 1;
        }
        double patch = 0.0;
        for (int k = 0; k < 10; k++) {
            s.objects[li].light_power_w *= 1.05f;
            s.objects[li].loc.x += 0.01f;
            scene_evaluate(&s, -1);
            t0 = tl_time_seconds();
            bool ok = gpu_render_patch(j, &s, RPATCH_LIGHTS | RPATCH_OBJECTS);
            patch += tl_time_seconds() - t0;
            if (!ok) printf("  patch recusado\n");
        }
        double t1 = tl_time_seconds();
        gpu_render_resize(j, 2560, 1440);
        double resize = tl_time_seconds() - t1;
        printf("Rodada %d: job novo (cena + BVH) %.1f ms; patch de uma lâmpada %.3f ms (média de 10); crescer para 2560x1440 %.2f ms\n",
               round + 1, build * 1000.0, patch * 100.0, resize * 1000.0);
        gpu_render_free(j);
    }
    return 0;
}

// fluidez-scene <arquivo>: the heavy bench scene (1.59 M triangles) with a sun, saved in Rendered shading, for the UI test
// (TLENDER_FRAME_LOG while dragging a lamp's power, with and without TLENDER_FLUIDEZ_OFF=1).
static int test_fluidez_scene(int argc, char** argv) {
    if (argc < 3) {
        printf("uso: tlender_tests fluidez-scene <arquivo.tlend>\n");
        return 1;
    }
    static Scene s;
    build_heavy_scene(&s);
    int sun = scene_add_light_type(&s, v3(5.0f, -5.0f, 12.0f), LIGHT_SUN);
    s.objects[sun].light_power_w = 2.0f;
    s.objects[sun].rot = v3(0.7f, 0.2f, 0.9f);
    scene_evaluate(&s, -1);
    static View3D v;
    view3d_init(&v);
    v.shading = VP_RENDERED;
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, argv[2], err, sizeof err);
    printf("%s: %s\n", argv[2], ok ? "gravado" : err);
    return ok ? 0 : 1;
}

// bench-warm <cache.bin>: the start-up warm-up of the path tracers' and the Real-Time engine's kernels on a headless
// device with that cache file (missing: cold; the second run reads it), until nothing is left to compile.
static int test_fluidez_bench_warm(int argc, char** argv) {
    if (argc < 3) {
        printf("uso: tlender_tests bench-warm <cache.bin> [pt|rt]\n");
        return 1;
    }
    static GpuDevice d;
    char err[256] = "", path[1100];
    if (!gpu_device_create_headless(&d, err, sizeof err)) {
        printf("Sem GPU: %s\n", err);
        return 1;
    }
    gpu_device_set_pipeline_cache(&d, argv[2]);
    snprintf(path, sizeof path, "%s.rt", argv[2]);
    rt_device_set_pipeline_cache(&d, path);
    d.async_pipelines = true;
    double t0 = tl_time_seconds();
    const char* only = argc > 3 ? argv[3] : ""; // "pt": only the path tracers, "rt": only the Tempo real
    if (strcmp(only, "rt") != 0) gpu_device_warm_pipelines(&d);
    if (strcmp(only, "pt") != 0) rt_device_warm(&d);
    GpuPipeProgress pp;
    GpuKernelsProgress kp;
    GpuKernelsBar kbar;
    memset(&kbar, 0, sizeof kbar);
    double last = 0.0, path_done = 0.0, bar_done = 0.0;
    for (;;) {
        bool pt = gpu_device_pipelines_progress(&d, &pp);
        bool bar = gpu_kernels_progress(&d, &kp, &kbar); // the app's bar (app_tasks_tick)
        bool rt = rt_device_compiling(&d);
        double now = tl_time_seconds() - t0;
        if (!pt && path_done == 0.0) path_done = now;
        if (!bar && bar_done == 0.0) bar_done = now;
        if (!pt && !rt) break;
        if (now - last > 2.0) { // what the bar shows, to see it move or stall
            last = now;
            char left[32];
            task_format_remaining(kp.remaining, left, sizeof left);
            printf("  %.0f s: barra %s%.1f%% (%d de %d, falta %s%s), path tracers %d de %d (%d compilando)%s\n", now,
                   bar ? "" : "fora, ", kp.fraction * 100.0f, kp.done, kp.total, left[0] ? left : "?",
                   kp.overrun > 0.0 ? ", um além do esperado" : "", pp.done, pp.total, pp.busy, rt ? ", Tempo real compilando" : "");
            fflush(stdout);
        }
        tl_sleep_seconds(0.05);
    }
    printf("Kernels prontos: path tracers %.1f s, barra %.1f s, todos %.1f s (cache %s)\n", path_done, bar_done,
           tl_time_seconds() - t0, argv[2]);
    rt_device_release(&d);
    gpu_device_destroy(&d);
    return 0;
}

// bench-open-render <arquivo .tlend|.blend> <cache.bin|-> [rx|rt|tr] [amostras]: "open Tlender and render" as the app does
// it: the start-up warm-up, the file opened, its kernels asked for (gpu_device_prefetch_scene), then F12 at once on the
// GPU; how long until the first sample and until the last. With TLENDER_COLD_PIPES=1 every kernel compiles cold (the
// driver's own cache too), as on a first start after an update; "-": no cache file.
static int test_fluidez_bench_open_render(int argc, char** argv) {
    if (argc < 4) {
        printf("uso: tlender_tests bench-open-render <arquivo .tlend|.blend> <cache.bin|-> [rx|rt] [amostras]\n");
        return 1;
    }
    static GpuDevice d;
    static Scene s;
    static View3D v;
    char err[256] = "", path[1100];
    if (!gpu_device_create_headless(&d, err, sizeof err)) {
        printf("Sem GPU: %s\n", err);
        return 1;
    }
    if (strcmp(argv[3], "-") != 0) {
        gpu_device_set_pipeline_cache(&d, argv[3]);
        snprintf(path, sizeof path, "%s.rt", argv[3]);
        rt_device_set_pipeline_cache(&d, path);
    }
    d.async_pipelines = true;
    double t0 = tl_time_seconds();
    gpu_device_warm_pipelines(&d);
    rt_device_warm(&d);
    size_t n = strlen(argv[2]);
    bool blend = n > 6 && strcmp(argv[2] + n - 6, ".blend") == 0, ok;
    if (blend) {
        scene_init_default(&s);
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        opt.append = false;
        BlendImport imp;
        memset(&imp, 0, sizeof imp);
        ok = blend_import_file(&s, argv[2], &opt, &imp, err, sizeof err);
        blend_import_free(&imp);
    } else {
        ok = scene_load_file(&s, &v, argv[2], err, sizeof err);
    }
    if (!ok) {
        printf("Não abriu %s: %s\n", argv[2], err);
        return 1;
    }
    if (argc > 4 && strcmp(argv[4], "rx") == 0) s.render.engine = RENDER_ENGINE_X;
    if (argc > 4 && strcmp(argv[4], "rt") == 0) s.render.engine = RENDER_ENGINE_RT;
    int samples = argc > 5 ? atoi(argv[5]) : 16;
    scene_evaluate(&s, -1);
    double t_open = tl_time_seconds() - t0;
    if (argc > 4 && strcmp(argv[4], "tr") == 0) { // the Tempo real: F12 waits for the shading module of its materials
        s.render.engine = RENDER_ENGINE_REALTIME;
        s.render.rt.final_frames = samples;
        printf("aberto em %.2f s; F12 no Tempo real\n", t_open);
        RtJob* rj = rt_job_start(&d, &s, NULL, err, sizeof err);
        if (!rj) {
            printf("Falhou: %s\n", err);
            return 1;
        }
        double lastp = 0.0;
        while (rt_job_step(rj)) {
            double now = tl_time_seconds() - t0;
            if (now - lastp > 10.0) {
                lastp = now;
                printf("  %.0f s: esperando o módulo de shading\n", now);
                fflush(stdout);
            }
            tl_sleep_seconds(0.002);
        }
        printf("render do Tempo real pronto em %.2f s desde o início (%d quadros)\n", tl_time_seconds() - t0, samples);
        rt_job_free(rj);
        rt_device_release(&d);
        gpu_device_destroy(&d);
        return 0;
    }
    int variant = 0;
    uint32_t groups = 0;
    double tp = tl_time_seconds();
    gpu_device_prefetch_scene(&d, &s, &variant, &groups);
    printf("aberto em %.2f s; kernels da cena pedidos em %.2f s (variante %d, grupos 0x%05x)\n", t_open,
           tl_time_seconds() - tp, variant, groups);
    // F12 at once (the scene's camera, its resolution)
    GpuRenderJob* j = gpu_render_create(&d, &s, NULL, samples, err, sizeof err);
    if (!j) {
        printf("Falhou: %s\n", err);
        return 1;
    }
    double t_first = 0.0, last = 0.0;
    bool fallback = false;
    RenderStatus st;
    for (;;) {
        bool more = gpu_render_step(j);
        gpu_render_get_status(j, &st);
        double now = tl_time_seconds() - t0;
        fallback |= st.fallback;
        if (st.samples_done > 0 && t_first == 0.0) t_first = now;
        if (!more) break;
        if (now - last > 5.0) {
            last = now;
            GpuPipeProgress pp;
            gpu_device_pipelines_progress(&d, &pp);
            printf("  %.0f s: %s, %d amostras; kernels %d de %d\n", now, st.compiling ? "compilando" : "renderizando",
                   st.samples_done, pp.done, pp.total);
        }
        tl_sleep_seconds(0.001);
    }
    printf("primeira amostra em %.2f s, %d amostras em %.2f s%s (%dx%d)\n", t_first, st.samples_done,
           tl_time_seconds() - t0, fallback ? ", começou com um kernel genérico" : "", st.width, st.height);
    gpu_render_free(j);
    gpu_device_pipelines_cancel(&d);
    return 0; // the compile threads may still be in the driver: the process ends without destroying the device
}

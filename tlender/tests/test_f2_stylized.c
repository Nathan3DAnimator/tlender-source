// S31: stylized and magic: the toon volume (smoke_settings.c's look, volume_view.frag), the magic trail (a quick effect,
// smoke_presets.c) and divine light (a light preset with its own light volume, light_rigs.c).
// Included by test_core.c after test_f2_firelight.c (fl_scene, fl_render, fl_write_fire) and test_smoke.c.
// `tlender_tests stylized`; `tlender_tests bench-stylized` measures the toon fire in the Real-Time engine.

// How many different values (above zero) a grid's active voxels hold, up to `cap` (cap + 1: more than that).
static int sty_levels(const VolumeGrid* g, int cap) {
    float seen[32];
    int n = 0;
    for (int l = 0; g && l < g->leaf_count; l++)
        for (int c = 0; c < VG_LEAF_VOXELS; c++) {
            float v = g->leaves[l].values[c];
            if (!(v > 0.0f)) continue;
            bool have = false;
            for (int k = 0; k < n && !have; k++) have = fabsf(seen[k] - v) <= 1e-5f * fmaxf(1.0f, fabsf(v));
            if (have) continue;
            if (n >= cap || n >= 32) return cap + 1;
            seen[n++] = v;
        }
    return n;
}

static void test_stylized_toon(void) {
    printf("-- S31: volume toon (faixas chapadas de fumaça, chama e temperatura)\n");
    SmokeDomain d, r;
    smoke_domain_defaults(&d);
    char list[4096];
    smoke_domain_params(&d, list, sizeof list);
    CHECK(d.look_toon == 0.0f && smoke_toon_bands(&d) == 0 && !smoke_look_active(&d) && !strstr(list, "look_toon"),
          "nasce desligado e fora da lista gravada");
    d.look_toon = 3.0f;
    smoke_domain_params(&d, list, sizeof list);
    smoke_domain_defaults(&r);
    smoke_domain_set_params(&r, list);
    CHECK(r.look_toon == 3.0f && smoke_toon_bands(&r) == 3 && smoke_look_active(&r), "ida e volta: 3 faixas");
    // the bands: 3 levels of flame (1/3, 2/3, 1) and 3 of smoke, whatever the value
    bool ok = true;
    for (int i = 0; i <= 200; i++) {
        float v = (float)i / 100.0f; // 0 .. 2
        float f = smoke_toon_unit(v, 3), dn = smoke_toon_density(v, 3);
        bool lv = v <= 1e-4f ? f == 0.0f : fabsf(f - 1.0f / 6.0f) < 1e-6f || fabsf(f - 0.5f) < 1e-6f || fabsf(f - 5.0f / 6.0f) < 1e-6f;
        float u = 1.0f - expf(-dn);
        bool ld = v <= 1e-4f ? dn == 0.0f : fabsf(u - 1.0f / 6.0f) < 1e-5f || fabsf(u - 0.5f) < 1e-5f || fabsf(u - 5.0f / 6.0f) < 1e-5f;
        ok = ok && lv && ld;
    }
    CHECK(ok, "os valores caem em 3 faixas (chama 1/6, 1/2, 5/6; fumaça no meio de cada faixa de 1 - exp(-d))");
    CHECK(smoke_toon_unit(0.4f, 0) == 0.4f && smoke_toon_density(0.7f, 1) == 0.7f, "sem faixas: o valor como está");
    // a simulated fire: the render's grids in bands, the simulation untouched
    smoke_gpu_set_default(NULL);
    smoke_sim_force_cpu(true);
    static Scene s;
    int dom = smoke_test_scene(&s, true);
    VolumeData* v = object_volume(&s, &s.objects[dom]);
    for (int f = 1; f <= 16; f++) smoke_scene_goto(&s, f);
    const VolumeGridSet* set = volume_object_grids(&s, dom);
    int f0 = sty_levels(set ? volume_set_find(set, "flame") : NULL, 16), d0 = sty_levels(set ? volume_set_find(set, "density") : NULL, 16);
    double fsum0 = grids_total(set, "flame");
    SimStats st0, st1;
    smoke_sim_domain_stats(&s, dom, &st0);
    v->smoke.look_toon = 3.0f;
    set = volume_object_grids(&s, dom);
    int f1 = sty_levels(set ? volume_set_find(set, "flame") : NULL, 16), d1 = sty_levels(set ? volume_set_find(set, "density") : NULL, 16);
    int t1 = sty_levels(set ? volume_set_find(set, "temperature") : NULL, 16);
    double fsum1 = grids_total(set, "flame");
    smoke_sim_domain_stats(&s, dom, &st1);
    printf("  fogo 32³ no quadro 16: níveis diferentes sem o toon: chama %s, fumaça %s; com 3 faixas: chama %d, fumaça %d, temperatura %d; chama "
           "total %.1f para %.1f\n",
           f0 > 16 ? "mais de 16" : "poucos", d0 > 16 ? "mais de 16" : "poucos", f1, d1, t1, fsum0, fsum1);
    CHECK(f0 > 16 && d0 > 16, "sem o toon as grades têm muitos níveis");
    CHECK(f1 >= 1 && f1 <= 3 && d1 >= 1 && d1 <= 3 && t1 >= 1 && t1 <= 3, "com 3 faixas: no máximo 3 níveis de chama (%d), fumaça (%d) e temperatura (%d)",
          f1, d1, t1);
    CHECK(fsum1 > 0.5 * fsum0 && fsum1 < 2.0 * fsum0, "as faixas ficam no meio de cada nível: a chama total segue da mesma ordem (%.1f de %.1f)",
          fsum1, fsum0);
    CHECK(st1.frames_cached == st0.frames_cached, "o toon não simula de novo (%d quadros no cache)", st1.frames_cached);
    VolumeDisplay disp;
    CHECK(volume_object_display(&s, dom, &disp) && disp.toon == 3, "a vista recebe as 3 faixas (o shader faz a mesma conta)");
    scene_clear(&s);
    smoke_sim_force_cpu(false);
}

// The toon fire in the Real-Time engine's final render: the room of S11's test with the Fogueira preset simulated, with
// and without the bands. GPU ms per frame from the engine's timestamps.
typedef struct ToonRun {
    double ms[2];     // GPU ms per frame: without, with
    double mean[2];   // image mean
    double diff;      // mean absolute difference between the two images
    int colors[2];    // different 5-bit colors among the fire's own pixels
    bool ok;
} ToonRun;

static int sty_fire_colors(const float* img, const uint8_t* fire, size_t px) {
    static uint8_t seen[32768];
    memset(seen, 0, sizeof seen);
    int n = 0;
    for (size_t i = 0; i < px; i++) {
        if (!fire[i]) continue;
        int r = (int)(fminf(img[i * 3], 1.0f) * 31.0f), g = (int)(fminf(img[i * 3 + 1], 1.0f) * 31.0f), b = (int)(fminf(img[i * 3 + 2], 1.0f) * 31.0f);
        int key = r | (g << 5) | (b << 10);
        if (!seen[key]) seen[key] = 1, n++;
    }
    return n;
}

static ToonRun sty_toon_rt(int w, int h, int frames, bool png) {
    ToonRun r;
    memset(&r, 0, sizeof r);
    char err[256] = "";
    SmokeGpu* sg = smoke_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err);
    if (!sg) return r;
    smoke_gpu_set_default(sg);
    smoke_sim_force_cpu(false);
    const char* vdb = "tlender_test_stylized.vdb";
    fl_write_fire(vdb);
    static Scene s;
    int box = fl_scene(&s, vdb, w, h);
    s.objects[box].hide_render = true;
    int li = scene_add_light(&s, v3(0.5f, -2.5f, 3.5f)); // a lamp, so the smoke is seen too
    s.objects[li].light_power_w = 300.0f;
    int dom = smoke_preset_apply(&s, smoke_preset_find("campfire"), v3(0.0f, -0.6f, 0.0f), NULL);
    VolumeData* vd = dom >= 0 ? object_volume(&s, &s.objects[dom]) : NULL;
    if (vd) {
        vd->smoke.max_resolution = 64;
        vd->smoke.voxel_size = 1e-4f;
        for (int f = 1; f <= 24; f++) smoke_scene_goto(&s, f);
        s.render.rt.final_frames = frames;
        s.render.engine = RENDER_ENGINE_REALTIME;
        size_t px = (size_t)w * h;
        float* img[2] = { malloc(px * 12), malloc(px * 12) };
        float* own = malloc(px * 12);
        uint8_t* fire = calloc(px, 1);
        rt_test_device();
        bool ok = img[0] && img[1] && own && fire;
        // the fire's own pixels (the path tracer with no bounce and no lamp shows only the emission seen directly)
        s.objects[li].hide_render = true;
        int db = s.render.diffuse_bounces, mb = s.render.max_bounces;
        s.render.diffuse_bounces = 0, s.render.max_bounces = 0;
        ok = ok && fl_render(&s, false, 16, own, NULL);
        s.render.diffuse_bounces = db, s.render.max_bounces = mb;
        s.objects[li].hide_render = false;
        for (size_t i = 0; ok && i < px; i++) fire[i] = own[i * 3] + own[i * 3 + 1] + own[i * 3 + 2] > 0.02f;
        s.render.engine = RENDER_ENGINE_REALTIME;
        if (ok) fl_wait_rt_volumes(&s); // (the volume's module with nodes compiles in a thread)
        for (int pass = 0; ok && pass < 2; pass++) {
            vd->smoke.look_toon = pass ? 3.0f : 0.0f;
            RtJob* j = rt_job_start(&g_gpu, &s, NULL, err, sizeof err);
            ok = j != NULL;
            if (!j) break;
            while (rt_job_step(j)) {
            }
            rt_job_read(j, img[pass], NULL, NULL);
            RtJobTimes t;
            rt_job_times(j, &t);
            r.ms[pass] = t.gpu_ms;
            rt_job_free(j);
            r.mean[pass] = rt_mean(img[pass], px);
            r.colors[pass] = sty_fire_colors(img[pass], fire, px);
        }
        if (ok) {
            double d = 0.0;
            for (size_t i = 0; i < px * 3; i++) d += fabs((double)img[0][i] - img[1][i]);
            r.diff = d / (double)(px * 3);
            if (png) {
                rt_save_png("stylized_fire_realtime.png", img[0], w, h);
                rt_save_png("stylized_fire_toon_realtime.png", img[1], w, h);
            }
        }
        r.ok = ok;
        free(img[0]), free(img[1]), free(own), free(fire);
    }
    scene_clear(&s);
    tl_remove_file(vdb);
    smoke_gpu_set_default(NULL);
    smoke_gpu_destroy(sg);
    return r;
}

static void test_stylized_toon_realtime(void) {
    if (!g_gpu_ok) return;
    printf("-- S31: fogo toon no Tempo real (render final), com os milissegundos de GPU\n");
    ToonRun r = sty_toon_rt(160, 90, 32, getenv("TLENDER_RT_PNG") != NULL);
    CHECK(r.ok, "renders do fogo no Tempo real");
    if (!r.ok) return;
    printf("  fogueira simulada (64 células, quadro 24), 160 x 90, 32 quadros: %.2f ms de GPU por quadro sem o toon e %.2f ms com 3 faixas; cores "
           "diferentes (5 bits) nos pixels do fogo: %d sem, %d com; diferença média entre as imagens %.5f\n",
           r.ms[0], r.ms[1], r.colors[0], r.colors[1], r.diff);
    // (the bands are exact in the grids: test_stylized_toon. In the image a ray crosses several bands and mixes them, so
    // the count of colors is only reported: it is not what tells a toon fire from a plain one.)
    CHECK(r.diff > 1e-3, "o toon muda a imagem do fogo no Tempo real (diferença média %.5f)", r.diff);
    CHECK(r.ms[1] > 0.0 && r.ms[1] < 33.3, "fogo toon em tempo real: %.2f ms de GPU por quadro (menos de 33,3 ms)", r.ms[1]);
}

// --- The magic trail --------------------------------------------------------------------------------------------------------

static void test_stylized_trail(void) {
    printf("-- S31: rastro mágico (efeito rápido)\n");
    char err[256] = "";
    SmokeGpu* sg = g_gpu_ok ? smoke_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err) : NULL;
    smoke_gpu_set_default(sg);
    smoke_sim_force_cpu(sg == NULL);
    static Scene s;
    scene_init_empty(&s);
    s.frame_start = 1, s.frame_end = 40;
    int ball = scene_add_uv_sphere(&s, 16, 8, 0.15f, v3(-2, 0, 1));
    mb_key(&s, ball, CH_LOC_X, 1.0f, -2.0f); // 4 m in 39 frames
    mb_key(&s, ball, CH_LOC_X, 40.0f, 2.0f);
    s.frame_current = 1;
    anim_evaluate_scene(&s, 1.0f);
    scene_update_world(&s);
    int sel[1] = { ball };
    int none[1] = { -1 };
    CHECK(smoke_magic_trail(&s, none, 1) < 0, "sem objeto: nada é criado");
    int dom = smoke_magic_trail(&s, sel, 1);
    CHECK(dom >= 0 && s.objects[ball].smoke.emit && fabsf(s.objects[ball].loc.x + 2.0f) < 1e-4f && s.frame_current == 1,
          "o objeto vira emissor e a cena fica no quadro em que estava");
    if (dom >= 0) {
        vec3 lo, hi;
        object_world_bounds(&s, &s.objects[dom], &lo, &hi);
        CHECK(lo.x < -2.15f && hi.x > 2.15f && lo.z < 0.85f && hi.z > 1.15f, "o domínio cobre o caminho inteiro da animação (x de %.2f a %.2f)", lo.x,
              hi.x);
        const VolumeData* v = object_volume_c(&s, &s.objects[dom]);
        CHECK(v && v->smoke.fire_color == SMOKE_FIRE_PURPLE && object_material(&s.objects[dom], 0) >= 0, "fogo mágico (roxo) com o material dele");
        if (!sg) {
            VolumeData* vw = object_volume(&s, &s.objects[dom]); // (the CPU solver: a coarse grid)
            vw->smoke.max_resolution = 40;
        }
        for (int f = 1; f <= 30; f++) smoke_scene_goto(&s, f);
        float bx = s.objects[ball].loc.x;
        const VolumeGridSet* set = volume_object_grids(&s, dom);
        const VolumeGrid* fg = set ? volume_set_find(set, "flame") : NULL;
        const VolumeGrid* dg = set ? volume_set_find(set, "density") : NULL;
        // where the trail is: the world x of the voxels with flame or smoke
        float xmin = 1e30f, xmax = -1e30f;
        double behind = 0.0, ahead = 0.0, old = 0.0, fresh = 0.0; // old: the first meter of the path; fresh: the meter behind the object
        mat4 om = object_matrix(&s.objects[dom]);
        for (int pass = 0; pass < 2; pass++) {
            const VolumeGrid* g = pass ? dg : fg;
            for (int l = 0; g && l < g->leaf_count; l++)
                for (int c = 0; c < VG_LEAF_VOXELS; c++) {
                    float val = g->leaves[l].values[c];
                    if (!(val > 0.02f)) continue;
                    vec3 p = mat4_mul_point(mat4_mul(om, g->xform), v3((float)(g->leaves[l].origin[0] + (c & 7)), (float)(g->leaves[l].origin[1] + ((c >> 3) & 7)),
                                                                     (float)(g->leaves[l].origin[2] + (c >> 6))));
                    xmin = fminf(xmin, p.x), xmax = fmaxf(xmax, p.x);
                    if (p.x < bx - 0.2f) behind += val;
                    if (p.x > bx + 0.4f) ahead += val;
                    if (p.x < -1.2f) old += val;
                    if (p.x > bx - 1.2f && p.x < bx - 0.2f) fresh += val;
                }
        }
        printf("  quadro 30: o objeto está em x = %.2f m; o rastro vai de x = %.2f a %.2f m (%.2f m atrás do objeto); gás atrás %.1f, à frente "
               "%.1f (%s)\n",
               bx, xmin, xmax, bx - xmin, behind, ahead, sg ? "GPU" : "CPU");
        CHECK(xmax > xmin && bx - xmin > 0.6f, "o objeto deixa um rastro atrás dele (%.2f m)", bx - xmin);
        CHECK(behind > 5.0 * ahead, "o rastro fica atrás, não à frente (%.1f x %.1f)", behind, ahead);
        printf("  gás no primeiro metro do caminho (passou há mais de 0,8 s): %.1f; no metro logo atrás do objeto: %.1f\n", old, fresh);
        CHECK(fresh > 0.0 && old < 0.35 * fresh, "o rastro apaga com o tempo: o começo do caminho tem menos gás (%.1f) que logo atrás do objeto (%.1f)",
              old, fresh);
    }
    scene_clear(&s);
    smoke_gpu_set_default(NULL);
    smoke_sim_force_cpu(false);
    if (sg) smoke_gpu_destroy(sg);
}

// --- Divine light -----------------------------------------------------------------------------------------------------------

static void test_stylized_godrays(void) {
    printf("-- S31: luz divina (predefinição de luz com feixes visíveis)\n");
    static Scene s;
    scene_init_empty(&s);
    int floor_o = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[floor_o].scale = v3(6, 6, 1);
    vec3 target = v3(0, 0, 0);
    int li = lighting_add_preset(&s, LPRESET_GOD_RAYS, v3(0.0f, 1.5f, 5.0f), &target);
    CHECK(li >= 0, "predefinição Luz divina criada");
    if (li < 0) return;
    const Object* o = &s.objects[li];
    CHECK(o->light_type == LIGHT_SPOT && o->lx.vol.enabled && o->lx.gobo > 0 && o->lx.vol.shadows && o->light_power_w > 0.0f,
          "um holofote com volume de luz próprio, gobo de folhas e sombras nos feixes");
    CHECK(strcmp(lighting_preset_name(LPRESET_GOD_RAYS), "Luz divina") == 0, "o nome da predefinição");
    if (!g_gpu_ok) {
        scene_clear(&s);
        return;
    }
    // seen from the side against a black world: the shafts are what the camera sees between the lamp and the floor
    add_camera(&s, v3(0, -9.0f, 2.5f), v3(TL_DEG2RAD(90.0f), 0, 0), 35.0f);
    s.render.res_x = 160, s.render.res_y = 90, s.render.res_percent = 100;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.0f;
    s.render.view_transform = VIEW_STANDARD;
    s.render.rt.bloom = 0;
    s.render.rt.final_frames = 48;
    scene_evaluate(&s, -1);
    size_t px = (size_t)160 * 90;
    float* img[4];
    bool ok = true;
    for (int k = 0; k < 4; k++) ok = (img[k] = malloc(px * 12)) != NULL && ok;
    rt_test_device();
    // the air between the lamp and the floor: rows 15..55 of the image (the floor is below, the lamp above)
    double air[4] = { 0, 0, 0, 0 };
    for (int k = 0; ok && k < 4; k++) {
        s.objects[li].lx.vol.enabled = (k & 1) != 0; // 0, 2: without the light volume; 1, 3: with
        ok = fl_render(&s, k >= 2, 256, img[k], NULL);
        double sum = 0.0;
        for (int y = 15; y < 55; y++)
            for (int x = 0; x < 160; x++) sum += (img[k][((size_t)y * 160 + x) * 3] + img[k][((size_t)y * 160 + x) * 3 + 1] + img[k][((size_t)y * 160 + x) * 3 + 2]) / 3.0;
        air[k] = sum / (40.0 * 160.0);
    }
    s.objects[li].lx.vol.enabled = true;
    if (ok) {
        printf("  brilho médio do ar entre a luz e o chão: path tracer %.5f sem os feixes e %.5f com; Tempo real %.5f sem e %.5f com\n", air[0], air[1],
               air[2], air[3]);
        CHECK(air[1] > air[0] + 1e-3, "path tracer: os feixes aparecem no ar (%.5f x %.5f)", air[1], air[0]);
        CHECK(air[3] > air[2] + 1e-3, "Tempo real: os feixes aparecem no ar (%.5f x %.5f)", air[3], air[2]);
        if (getenv("TLENDER_RT_PNG")) {
            rt_save_png("stylized_godrays_pathtracer.png", img[1], 160, 90);
            rt_save_png("stylized_godrays_realtime.png", img[3], 160, 90);
        }
    } else {
        CHECK(false, "renders da luz divina");
    }
    for (int k = 0; k < 4; k++) free(img[k]);
    scene_clear(&s);
}

static void test_f2_stylized_all(void) {
    test_stylized_toon();
    test_stylized_trail();
    test_stylized_godrays();
    test_stylized_toon_realtime();
}

// tlender_tests bench-stylized: the toon fire in the Real-Time engine at 1280 x 720 (the health panel's k_vfx, S31).
static int bench_stylized(void) {
    char err[256] = "";
    if (!g_gpu_ok) g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) {
        printf("bench-stylized: sem GPU (%s)\n", err);
        return 1;
    }
    printf("bench-stylized: %s\n", g_gpu.name);
    ToonRun r = sty_toon_rt(1280, 720, 64, getenv("TLENDER_RT_PNG") != NULL);
    if (!r.ok) return 1;
    printf("  fogueira simulada (64 células, quadro 24), 1280 x 720, 64 quadros: %.2f ms de GPU por quadro sem o toon, %.2f ms com 3 faixas; cores "
           "nos pixels do fogo %d sem, %d com\n",
           r.ms[0], r.ms[1], r.colors[0], r.colors[1]);
    printf("  S31: fogo toon no Tempo real = %.2f ms de GPU por quadro\n", r.ms[1]);
    return 0;
}

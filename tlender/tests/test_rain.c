// The rain while things move (rain.h, kernel/kernel_rain.h; wave 0.10): moving objects under the rain without
// stalls (the map updated in place around what moved, or made again on a worker while the old one shows; the
// real-time engine rewrites the rain's block instead of converting the scene), the surfaces' wetness mask (wetting and
// drying over time where the rain's first surface changed), the splashes on the surfaces, the drops running down glass
// and walls (Rain Drops node, and the rain's own on every material), CPU x GPU, `bench-rain`. Included by test_core.c
// after test_fluidez.c (shares CHECK, g_gpu, the sky test's rain_grid and the real-time engine's helpers).

// A street under the rain (the sky-scene's): the ground with a dip, a house with a corrugated roof, boxes and a car
// on the street. heavy: the ground of 2 M triangles of bench-sky. Returns the small box's index (*house, *car too).
static int rain_street(Scene* s, bool heavy, int* house_out, int* car_out) {
    empty_scene(s);
    rain_preset_apply(s, RAIN_PRESET_MODERATE);
    int ground = heavy ? rain_grid(s, -40, -40, 40, 40, 0.0f, 1000, 1000, dip) : rain_grid(s, -12, -12, 12, 12, 0.0f, 200, 200, dip);
    snprintf(s->objects[ground].name, sizeof s->objects[ground].name, "Rua");
    int house = scene_add_primitive(s, PRIM_CUBE, v3(-3, 2, 1.2f));
    s->objects[house].scale = v3(2.0f, 1.5f, 1.2f);
    snprintf(s->objects[house].name, sizeof s->objects[house].name, "Casa");
    int roof = rain_grid(s, -5.4f, 0.1f, -0.6f, 3.9f, 2.55f, 160, 30, corrugated);
    snprintf(s->objects[roof].name, sizeof s->objects[roof].name, "Telhado");
    int box = -1;
    for (int i = 0; i < 3; i++) {
        int b = scene_add_primitive(s, PRIM_CUBE, v3(2.0f + 1.5f * (float)i, -3.0f, 0.25f));
        s->objects[b].scale = v3(0.25f, 0.25f, 0.25f);
        snprintf(s->objects[b].name, sizeof s->objects[b].name, "Caixa %d", i + 1);
        if (box < 0) box = b;
    }
    int car = scene_add_primitive(s, PRIM_CUBE, v3(4.0f, 3.0f, 0.7f));
    s->objects[car].scale = v3(2.0f, 0.9f, 0.6f);
    snprintf(s->objects[car].name, sizeof s->objects[car].name, "Carro");
    int sun = scene_add_light_type(s, v3(0, 0, 10), LIGHT_SUN);
    s->objects[sun].rot = v3(0.9f, 0.0f, 0.6f);
    s->objects[sun].light_power_w = 1.5f;
    s->frame_current = 120;
    scene_evaluate(s, -1);
    if (house_out) *house_out = house;
    if (car_out) *car_out = car;
    return box;
}

typedef struct RainMoveStats {
    double sum, worst;
    int n, revisions, conversions;
} RainMoveStats;

static void rain_move_add(RainMoveStats* st, double ms) {
    st->sum += ms;
    if (ms > st->worst) st->worst = ms;
    st->n++;
}

static void rain_move_print(const char* what, const RainMoveStats* st) {
    printf("BENCH chuva %s: média %.2f ms, pior %.2f ms (%d passos, %d revisões do mapa, %d conversões)\n", what,
           st->n ? st->sum / st->n : 0.0, st->worst, st->n, st->revisions, st->conversions);
}

// Moves object o by d per step, `steps` times: the time of the rain's update per step (the map, as the viewport asks
// it every frame), and with a real-time view the sync and a frame too.
static RainMoveStats rain_move_steps(Scene* s, int o, vec3 d, int steps, RtView* v, RtFrameParams* fp, bool play) {
    RainMoveStats st;
    memset(&st, 0, sizeof st);
    const RainMap* m0 = rain_map_get(s);
    int rev = m0 ? m0->revision : -1;
    char err[256] = "";
    for (int i = 0; i < steps; i++) {
        if (o >= 0) s->objects[o].loc = v3_add(s->objects[o].loc, d);
        if (play) s->frame_current++;
        scene_evaluate(s, -1);
        double t0 = tl_time_seconds();
        if (sky_time_mode() == SKY_TIME_VIEW) sky_view_tick(s); // as the app's viewports, every frame
        const RainMap* m = rain_map_get_live(s); // as the viewports ask it every frame (never waits)
        if (m && m->revision != rev) st.revisions++, rev = m->revision;
        if (v) {
            RtSyncInfo si;
            rt_view_sync(v, s, &fp->cam, &si, err, sizeof err);
            if (si.rebuilt) st.conversions++;
            rt_view_frame(v, fp);
            rt_view_wait(v);
        }
        rain_move_add(&st, (tl_time_seconds() - t0) * 1000.0);
    }
    rain_map_get(s); // a build still on the worker
    return st;
}

// `tlender_tests bench-rain [heavy]`: moving a box, the car and the house under the rain, and playing the timeline,
// with the map alone (what the viewport's drops ask every frame) and with the real-time engine.
static int bench_rain(bool heavy) {
    static Scene s;
    int house, car;
    int box = rain_street(&s, heavy, &house, &car);
    double t0 = tl_time_seconds();
    const RainMap* m = rain_map_get(&s);
    printf("BENCH chuva mapa inicial %d x %d de %d triângulos: %.1f ms\n", m ? m->w : 0, m ? m->h : 0, m ? m->triangles : 0,
           (tl_time_seconds() - t0) * 1000.0);
    RainMoveStats a = rain_move_steps(&s, box, v3(0.02f, 0, 0), 30, NULL, NULL, false);
    rain_move_print("mover uma caixa (só o mapa)", &a);
    a = rain_move_steps(&s, car, v3(0.05f, 0, 0), 30, NULL, NULL, false);
    rain_move_print("mover o carro (só o mapa)", &a);
    a = rain_move_steps(&s, house, v3(0.02f, 0, 0), 10, NULL, NULL, false);
    rain_move_print("mover a casa (só o mapa)", &a);
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) {
        printf("sem GPU: %s\n", err);
        scene_clear(&s);
        return 0;
    }
    rt_test_device();
    rt_wait_modules();
    s.render.engine = RENDER_ENGINE_REALTIME;
    RenderCamera cam = cam_look(v3(8, -10, 4), v3(-0.6f, 0.8f, -0.25f), 0.6f, 960, 540);
    RtFrameParams fp;
    memset(&fp, 0, sizeof fp);
    fp.cam = cam;
    fp.set = s.render.rt;
    fp.view = render_color_view(&s.render);
    RtView* v = rt_view_create(&g_gpu, err, sizeof err);
    t0 = tl_time_seconds();
    if (!v || !rt_view_set_scene(v, &s, &cam, err, sizeof err)) {
        printf("erro: %s\n", err);
        scene_clear(&s);
        return 1;
    }
    printf("BENCH chuva Tempo real: cena convertida em %.0f ms\n", (tl_time_seconds() - t0) * 1000.0);
    for (int i = 0; i < 8; i++) rt_view_frame(v, &fp);
    rt_view_wait(v);
    a = rain_move_steps(&s, box, v3(0.02f, 0, 0), 30, v, &fp, false);
    rain_move_print("Tempo real, mover uma caixa", &a);
    a = rain_move_steps(&s, car, v3(0.05f, 0, 0), 30, v, &fp, false);
    rain_move_print("Tempo real, mover o carro", &a);
    a = rain_move_steps(&s, house, v3(0.02f, 0, 0), 10, v, &fp, false);
    rain_move_print("Tempo real, mover a casa", &a);
    s.frame_current = 1;
    scene_evaluate(&s, -1);
    a = rain_move_steps(&s, -1, v3(0, 0, 0), 48, v, &fp, true);
    rain_move_print("Tempo real, reprodução (cena parada, molhando)", &a);
    a = rain_move_steps(&s, car, v3(0.1f, 0, 0), 48, v, &fp, true);
    rain_move_print("Tempo real, reprodução com o carro andando", &a);
    // above, the final renders' sky (exact: the clouds baked again at every frame); the app's viewports bake them at a
    // time bucket and the kernel moves them with the wind (sky.h: SKY_TIME_VIEW)
    sky_set_time_mode(SKY_TIME_VIEW);
    s.frame_current = 1;
    scene_evaluate(&s, -1);
    rain_move_steps(&s, -1, v3(0, 0, 0), 2, v, &fp, false); // converted once for the view's sky
    a = rain_move_steps(&s, -1, v3(0, 0, 0), 48, v, &fp, true);
    rain_move_print("Tempo real, reprodução com o céu do viewport (cena parada, molhando)", &a);
    a = rain_move_steps(&s, car, v3(0.1f, 0, 0), 48, v, &fp, true);
    rain_move_print("Tempo real, reprodução com o céu do viewport, com o carro andando", &a);
    s.frame_current = 1;
    scene_evaluate(&s, -1);
    rain_move_steps(&s, -1, v3(0, 0, 0), 2, v, &fp, false);
    a = rain_move_steps(&s, -1, v3(0, 0, 0), 600, v, &fp, true); // 25 s: the clouds' next time bucket (20 s) on the way
    rain_move_print("Tempo real, 25 s de reprodução com o céu do viewport (troca de balde aos 20 s)", &a);
    printf("BENCH chuva céu: %d bakes, %d deles antecipados numa thread\n", sky_stats().bakes, sky_stats().prefetched);
    sky_set_time_mode(SKY_TIME_EXACT);
    // the preset's sky has clouds that the wind moves: it is baked again every frame played (the sky's, not the rain's);
    // the same without the sky (a World of one color)
    world_free(&s.world);
    s.frame_current = 1;
    scene_evaluate(&s, -1);
    rain_move_steps(&s, -1, v3(0, 0, 0), 2, v, &fp, false); // converted once for the new World
    a = rain_move_steps(&s, -1, v3(0, 0, 0), 48, v, &fp, true);
    rain_move_print("Tempo real, reprodução sem o céu animado (cena parada, molhando)", &a);
    a = rain_move_steps(&s, car, v3(0.1f, 0, 0), 48, v, &fp, true);
    rain_move_print("Tempo real, reprodução sem o céu animado, com o carro andando", &a);
    rt_view_free(v);
    rt_device_release(&g_gpu);
    gpu_device_destroy(&g_gpu);
    g_gpu_ok = false;
    scene_clear(&s);
    return 0;
}

// --- Tests ---

static int rain_find(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

// A material whose emission is an output of a node (the rest of the tree made by the caller): returns the node.
static int rain_emit_mat(Scene* s, int obj, int type, int sock, const char* name) {
    int m = mat_new(s, name);
    NodeTree* t = s->materials[m].tree;
    int n = nadd(t, type), em = nadd(t, NODE_EMISSION), o = nadd(t, NODE_OUTPUT_MATERIAL);
    nlink(t, n, sock, em, 0);
    nlink(t, em, 0, o, 0);
    object_set_material(&s->objects[obj], m);
    return n;
}

static void rain_clear_mat(Scene* s, int obj) {
    int m = mat_new(s, "Invisível");
    NodeTree* t = s->materials[m].tree;
    int tr = nadd(t, NODE_BSDF_TRANSPARENT), o = nadd(t, NODE_OUTPUT_MATERIAL);
    nlink(t, tr, 0, o, 0);
    object_set_material(&s->objects[obj], m);
}

// A vertical wall in the plane y, x0..x1 x z0..z1 (nx x nz quads), facing -Y.
static int rain_wall(Scene* s, float x0, float x1, float z0, float z1, float y, int nx, int nz) {
    int o = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    Mesh* m = &s->meshes[s->objects[o].mesh];
    mesh_reset(m);
    for (int j = 0; j <= nz; j++)
        for (int i = 0; i <= nx; i++) mesh_add_vert(m, v3(x0 + (x1 - x0) * i / nx, y, z0 + (z1 - z0) * j / nz));
    for (int j = 0; j < nz; j++)
        for (int i = 0; i < nx; i++) {
            uint32_t q[4] = { (uint32_t)(j * (nx + 1) + i), (uint32_t)(j * (nx + 1) + i + 1), (uint32_t)((j + 1) * (nx + 1) + i + 1),
                              (uint32_t)((j + 1) * (nx + 1) + i) };
            mesh_add_face(m, q, 4);
        }
    mesh_rebuild(m);
    return o;
}

typedef struct RainMapCopy {
    int w, h;
    float *height, *puddle, *flow, *exposure;
    int drips;
} RainMapCopy;

static RainMapCopy rain_copy(const RainMap* m) {
    RainMapCopy c;
    size_t n = (size_t)m->w * m->h;
    c.w = m->w, c.h = m->h, c.drips = m->drip_count;
    c.height = malloc(sizeof(float) * n), c.puddle = malloc(sizeof(float) * n);
    c.flow = malloc(sizeof(float) * n), c.exposure = malloc(sizeof(float) * n);
    memcpy(c.height, m->height, sizeof(float) * n);
    memcpy(c.puddle, m->puddle, sizeof(float) * n);
    memcpy(c.flow, m->flow, sizeof(float) * n);
    memcpy(c.exposure, m->exposure, sizeof(float) * n);
    return c;
}

static void rain_copy_free(RainMapCopy* c) { free(c->height), free(c->puddle), free(c->flow), free(c->exposure); }

// The map updated in place (an object moved) against the map made from scratch for the same scene.
static void rain_check_same(const RainMapCopy* a, const RainMap* b, float depth, const char* what) {
    size_t n = (size_t)a->w * a->h, hdiff = 0, pdiff = 0, ediff = 0;
    double fsum = 0.0;
    for (size_t i = 0; i < n; i++) {
        if (a->height[i] != b->height[i]) hdiff++;
        if (fabsf(a->puddle[i] - b->puddle[i]) > 0.1f * depth) pdiff++;
        if (a->exposure[i] != b->exposure[i]) ediff++;
        fsum += fabs(a->flow[i] - b->flow[i]);
    }
    printf("  %s: alturas diferentes %zu, poças %zu, exposição %zu de %zu células; fluxo %.4f em média; goteiras %d e %d\n", what, hdiff,
           pdiff, ediff, n, fsum / (double)n, a->drips, b->drip_count);
    CHECK(hdiff == 0 && ediff == 0, "%s: alturas e exposição iguais às do mapa feito do zero", what);
    CHECK(pdiff <= n / 500, "%s: poças como as do mapa feito do zero (%zu células diferem)", what, pdiff);
    CHECK(fsum / (double)n < 0.01, "%s: fluxo como o do mapa feito do zero", what);
    CHECK(abs(a->drips - b->drip_count) <= 1 + b->drip_count / 10, "%s: goteiras %d contra %d", what, a->drips, b->drip_count);
}

static void test_rain_inplace(void) {
    printf("rain: o mapa atualizado no lugar quando algo se move (contra o mapa feito do zero), o mapa inteiro na thread\n");
    static Scene s;
    int house, car;
    int box = rain_street(&s, false, &house, &car);
    s.rain.resolution = 512;
    rain_map_invalidate(&s);
    const RainMap* m = rain_map_get(&s);
    CHECK(m && m->w == 512 && m->updates == 0, "mapa inicial (%.0f ms)", m ? m->seconds * 1000.0 : 0.0);
    if (!m) {
        scene_clear(&s);
        return;
    }
    double full_ms = m->seconds * 1000.0;
    int rev = m->revision;
    CHECK(rain_map_get(&s)->revision == rev, "nada mudou: o mesmo mapa");
    int roof = rain_find(&s, "Telhado");
    struct { int obj; vec3 d; const char* what; } moves[3] = { { box, v3(0.5f, 0.3f, 0), "uma caixa" },
                                                                { car, v3(-1.0f, 0, 0), "o carro" },
                                                                { roof, v3(0.4f, 0.2f, 0.3f), "o telhado ondulado" } };
    for (int k = 0; k < 3; k++) {
        s.objects[moves[k].obj].loc = v3_add(s.objects[moves[k].obj].loc, moves[k].d);
        scene_evaluate(&s, -1);
        m = rain_map_get(&s);
        CHECK(m->revision > rev && m->updates >= 1 && m->seconds * 1000.0 == full_ms,
              "mover %s atualiza o mapa no lugar: %.2f ms (o mapa inteiro: %.0f ms)", moves[k].what, m->update_ms, full_ms);
        int y0, y1;
        CHECK(rain_map_rows_since(&s, rev, &y0, &y1) && y0 <= y1 && y1 - y0 < m->h, "as linhas mudadas (%d a %d)", y0, y1);
        rev = m->revision;
        RainMapCopy c = rain_copy(m);
        rain_map_invalidate(&s);
        const RainMap* f = rain_map_get(&s);
        rain_check_same(&c, f, s.rain.puddle_depth, moves[k].what);
        rain_copy_free(&c);
        rev = f->revision;
        full_ms = f->seconds * 1000.0;
    }
    // a big change (the street itself): the whole map again, on the worker for the viewports
    int ground = rain_find(&s, "Rua");
    s.objects[ground].loc.z += 0.2f;
    scene_evaluate(&s, -1);
    m = rain_map_get_live(&s);
    bool building = rain_map_building(&s);
    CHECK(m && m->revision == rev && building, "mover a rua: o mapa inteiro na thread, o de antes enquanto isso");
    m = rain_map_get(&s);
    CHECK(m && m->revision > rev && !rain_map_building(&s) && m->updates == 0, "o mapa novo entra (%.0f ms)", m ? m->seconds * 1000.0 : 0.0);
    CHECK(m && rain_map_exposed(m, v3(8, -8, 0.2f)) && !rain_map_exposed(m, v3(-3, 2, 0.21f)), "a rua mais alta, a casa a cobre");
    scene_clear(&s);
}

// Ground wetness seen from above (Rain Info's Wetness as emission; the roof is invisible), CPU and GPU: the mean of the
// pixels px0..px1 x py0..py1 (0.25 m each, row 0 at y = +6).
static void rain_wet_seen(Scene* s, int px0, int py0, int px1, int py1, float out[2]) {
    RenderCamera cam = cam_down(v3(0, 0, 20), 6.0f, 48, 48);
    out[0] = out[1] = -1.0f;
    for (int dev = 0; dev < 2; dev++) {
        float* img = dev == 0 ? cpu_image(s, &cam, 8) : gpu_image(s, &cam, 8, NULL);
        if (!img) continue;
        float c[3];
        region_mean(img, 48, px0, py0, px1, py1, c);
        out[dev] = c[0];
        free(img);
    }
}

static void rain_frames(Scene* s, int n) {
    for (int i = 0; i < n; i++) {
        s->frame_current++;
        scene_evaluate(s, -1);
        rain_map_get(s);
    }
}

static void test_rain_mask(void) {
    printf("rain: máscara de molhado (um telhado que cobre e descobre o chão com a reprodução, secando e molhando de novo)\n");
    static Scene s;
    empty_scene(&s);
    rain_settings_default(&s.rain);
    s.rain.enabled = true;
    s.rain.wind_speed = 0.0f;
    s.rain.area = 12.0f;
    s.rain.resolution = 256;
    s.rain.wet_time = 2.0f;
    s.rain.dry_time = 4.0f;
    s.rain.puddles = 0.0f;
    s.rain.streaks = 0.0f;
    s.rain.splashes = 0.0f;
    s.rain.wet_all = false;
    int ground = rain_grid(&s, -6, -6, 6, 6, 0.0f, 4, 4, NULL);
    int roof = rain_grid(&s, -1, -1, 1, 1, 2.5f, 2, 2, NULL);
    s.objects[roof].loc.x = 4.0f; // aside first
    rain_emit_mat(&s, ground, NODE_RAIN_INFO, 0, "Chão");
    rain_clear_mat(&s, roof);
    s.frame_current = 1 + 24 * 4; // 4 s of rain: wet
    scene_evaluate(&s, -1);
    const RainMap* m = rain_map_get(&s);
    if (!m) return;
    float w[2];
    rain_wet_seen(&s, 21, 21, 27, 27, w);
    CHECK(w[0] > 0.9f, "o chão aberto molhado (%.3f)", w[0]);
    // the roof moves over it while the timeline plays
    s.frame_current++;
    s.objects[roof].loc.x = 0.0f;
    scene_evaluate(&s, -1);
    m = rain_map_get(&s);
    size_t c0 = (size_t)(m->h / 2) * m->w + m->w / 2;
    CHECK(m->covered[c0] > -1.0f && m->covered[c0] < 0.1f && m->wet0[c0] > 240 && m->wet_since[c0] > 4.0f,
          "coberto com a reprodução: a célula guarda o chão de antes (%.3f m), molhado %d, desde %.2f s", m->covered[c0], m->wet0[c0],
          m->wet_since[c0]);
    rain_frames(&s, 48); // 2 s of the 4 to dry
    rain_wet_seen(&s, 21, 21, 27, 27, w);
    printf("  embaixo do telhado depois de 2 de 4 s secando: CPU %.3f, GPU %.3f\n", w[0], w[1]);
    CHECK(fabsf(w[0] - 0.5f) < 0.06f, "secando pela metade (%.3f)", w[0]);
    if (w[1] >= 0.0f) CHECK(fabsf(w[1] - w[0]) < 0.02f, "CPU x GPU (%.3f, %.3f)", w[0], w[1]);
    float open[2];
    rain_wet_seen(&s, 2, 2, 10, 10, open);
    CHECK(open[0] > 0.9f, "o chão aberto continua molhado (%.3f)", open[0]);
    // it goes away: the ground below gets wet again from where it was
    s.frame_current++;
    s.objects[roof].loc.x = 4.0f;
    scene_evaluate(&s, -1);
    m = rain_map_get(&s);
    CHECK(m->covered[c0] < -1e30f && m->wet0[c0] > 110 && m->wet0[c0] < 145, "descoberto: molha de novo a partir de %.2f", m->wet0[c0] / 255.0f);
    rain_frames(&s, 12); // 0.5 of the 2 s to wet
    float again[2];
    rain_wet_seen(&s, 21, 21, 27, 27, again);
    printf("  descoberto há 0,5 s: CPU %.3f, GPU %.3f (aberto %.3f)\n", again[0], again[1], open[0]);
    CHECK(again[0] > 0.55f && again[0] < open[0] - 0.05f, "molhando de novo (%.3f)", again[0]);
    if (again[1] >= 0.0f) CHECK(fabsf(again[1] - again[0]) < 0.02f, "CPU x GPU (%.3f, %.3f)", again[0], again[1]);
    // an edit (the same frame): the cell as if it had always been like this
    s.objects[roof].loc.x = 0.0f;
    scene_evaluate(&s, -1);
    rain_map_get(&s);
    s.objects[roof].loc.x = 4.0f;
    scene_evaluate(&s, -1);
    m = rain_map_get(&s);
    CHECK(m->wet_since[c0] == 0.0f && m->covered[c0] < -1e30f, "uma edição (sem a reprodução) não deixa história");
    rain_wet_seen(&s, 21, 21, 27, 27, w);
    CHECK(w[0] > 0.9f, "o chão molhado como se nada o tivesse coberto (%.3f)", w[0]);
    // back in time: no history either
    s.frame_current++;
    s.objects[roof].loc.x = 0.0f;
    scene_evaluate(&s, -1);
    m = rain_map_get(&s);
    CHECK(m->wet_since[c0] > 0.0f, "coberto de novo com a reprodução");
    s.frame_current = 30;
    scene_evaluate(&s, -1);
    m = rain_map_get(&s);
    CHECK(m->wet_since[c0] == 0.0f && m->covered[c0] < -1e30f, "voltar na timeline apaga a história");
    scene_clear(&s);
}

// The Rain Drops node evaluated on the CPU at many points of a surface (Factor output k), at the time offset t.
static RenderShaderEval* rain_drops_eval(int out, float size, float density, float running, float trail) {
    static NodeTree t;
    nodetree_init(&t);
    int d = nadd(&t, NODE_TEX_RAIN_DROPS), em = nadd(&t, NODE_EMISSION), o = nadd(&t, NODE_OUTPUT_MATERIAL);
    nset(&t, d, 1, size, 0, 0);
    nset(&t, d, 2, density, 0, 0);
    nset(&t, d, 3, running, 0, 0);
    nset(&t, d, 5, trail, 0, 0);
    nlink(&t, d, out, em, 0);
    nlink(&t, em, 0, o, 0);
    RenderShaderEval* e = render_shader_eval_new(&t, RSE_MATERIAL, -1, -1, mat4_identity(), v3(-1, -1, -1), v3(1, 1, 1));
    return e;
}

// The time offset input of the tree's drops node (the scene's time is 0 here).
static float rain_drops_at(RenderShaderEval* e, NodeTree* unused, vec3 P, vec3 N) {
    (void)unused;
    float rgb[3];
    render_shader_eval_shade(e, P, N, N, 0.0f, 0.0f, rgb);
    return rgb[0];
}

// The running drops of a surface (axes a across, down the surface along d; normal N): in each of ncols columns of a
// segment, the height of the water summed with its z (the centroid of the water along the world's Z), at times t0
// and t1 (by the node's Time input). Returns how many columns had a drop at both times and how many moved down.
static void rain_drops_motion(float size, vec3 origin, vec3 a, vec3 d, vec3 N, int* both, int* down) {
    *both = *down = 0;
    float CW = 3.4f * size, CH = 16.0f * size;
    int ncols = 40;
    float zc[2][40], wsum[2][40];
    for (int pass = 0; pass < 2; pass++) {
        static NodeTree t;
        nodetree_init(&t);
        int dn = nadd(&t, NODE_TEX_RAIN_DROPS), em = nadd(&t, NODE_EMISSION), o = nadd(&t, NODE_OUTPUT_MATERIAL);
        nset(&t, dn, 1, size, 0, 0);
        nset(&t, dn, 2, 0.0f, 0, 0); // no drops that stay
        nset(&t, dn, 3, 1.0f, 0, 0); // every column runs
        nset(&t, dn, 5, 0.0f, 0, 0); // no trail
        nset(&t, dn, 7, 3.0f + 0.25f * (float)pass, 0, 0); // the time
        nlink(&t, dn, 0, em, 0); // Height
        nlink(&t, em, 0, o, 0);
        RenderShaderEval* e = render_shader_eval_new(&t, RSE_MATERIAL, -1, -1, mat4_identity(), v3(-1, -1, -1), v3(1, 1, 1));
        for (int c = 0; c < ncols; c++) {
            zc[pass][c] = wsum[pass][c] = 0.0f;
            if (!e) continue;
            for (int j = 0; j < 128; j++)
                for (int i = 0; i < 12; i++) {
                    // inside column c, segment 0 of the surface's own coordinates (down = +d)
                    float u = (c + (i + 0.5f) / 12.0f) * CW, v = (j + 0.5f) / 128.0f * CH;
                    vec3 P = v3_add(origin, v3_add(v3_scale(a, u), v3_scale(d, v)));
                    float h = rain_drops_at(e, NULL, P, N);
                    zc[pass][c] += h * P.z;
                    wsum[pass][c] += h;
                }
        }
        render_shader_eval_free(e);
    }
    for (int c = 0; c < ncols; c++) {
        if (wsum[0][c] < 1e-3f || wsum[1][c] < 1e-3f) continue;
        (*both)++;
        if (zc[1][c] / wsum[1][c] < zc[0][c] / wsum[0][c] - 1e-4f) (*down)++;
    }
}

static void test_rain_drops(void) {
    printf("rain: Gotas escorrendo (as que ficam, as que descem pelo mundo, o rastro), CPU x GPU\n");
    const NodeDef* d = node_def(NODE_TEX_RAIN_DROPS);
    CHECK(d && strcmp(d->idname, "TlShaderNodeTexRainDrops") == 0 && d->nin == NIN_TEX_RAIN_DROPS && d->nout == NOUT_TEX_RAIN_DROPS,
          "o node Gotas escorrendo");
    CHECK(!node_type_in_world(NODE_TEX_RAIN_DROPS), "não é um node do mundo");
    // coverage on a window: some drops, not a film
    RenderShaderEval* e = rain_drops_eval(1, 0.008f, 0.5f, 0.5f, 1.0f);
    double cover = 0.0;
    int n = 0;
    for (int j = 0; e && j < 200; j++)
        for (int i = 0; i < 200; i++, n++) cover += rain_drops_at(e, NULL, v3(i * 0.002f, 0.0f, j * 0.002f), v3(0, -1, 0));
    render_shader_eval_free(e);
    cover /= n ? n : 1;
    CHECK(cover > 0.05 && cover < 0.6, "uma janela com gotas: %.0f%% coberta", cover * 100.0);
    // the running drops go down in the world: a wall facing -Y, one facing +X, a sloped roof; none on a flat floor
    int both, down;
    rain_drops_motion(0.008f, v3(0, 0, 1), v3(1, 0, 0), v3(0, 0, -1), v3(0, -1, 0), &both, &down);
    CHECK(both >= 10 && down >= both * 8 / 10, "parede virada para -Y: %d de %d gotas desceram", down, both);
    rain_drops_motion(0.008f, v3(0, 0, 1), v3(0, -1, 0), v3(0, 0, -1), v3(1, 0, 0), &both, &down);
    CHECK(both >= 10 && down >= both * 8 / 10, "parede virada para +X: %d de %d gotas desceram", down, both);
    vec3 N = v3_norm(v3(0, -0.6f, 0.8f)), dd = v3_norm(v3(0, -0.8f, -0.6f)); // a roof sloping down to -Y
    rain_drops_motion(0.008f, v3(0, 0, 1), v3(1, 0, 0), dd, N, &both, &down);
    CHECK(both >= 10 && down >= both * 8 / 10, "telhado inclinado: %d de %d gotas desceram", down, both);
    e = rain_drops_eval(1, 0.008f, 0.0f, 1.0f, 1.0f);
    double flat = 0.0;
    for (int j = 0; e && j < 100; j++)
        for (int i = 0; i < 100; i++) flat += rain_drops_at(e, NULL, v3(i * 0.003f, j * 0.003f, 0.0f), v3(0, 0, 1));
    render_shader_eval_free(e);
    CHECK(flat == 0.0, "num chão plano nenhuma gota escorre");
    // in a render: a window and a wall with the node, CPU x GPU
    static Scene s;
    empty_scene(&s);
    int wall = rain_wall(&s, -0.5f, 0.5f, 0.0f, 0.6f, 0.0f, 1, 1);
    int dn = rain_emit_mat(&s, wall, NODE_TEX_RAIN_DROPS, 3, "Gotas"); // Wetness
    s.materials[s.material_count - 1].tree->nodes[dn].in[7][0] = 2.0f; // the time
    scene_evaluate(&s, -1);
    RenderCamera cam = cam_look(v3(0, -1.2f, 0.3f), v3(0, 1, 0), 0.45f, 96, 64);
    float* a = cpu_image(&s, &cam, 16);
    float* b = gpu_image(&s, &cam, 16, NULL);
    if (a && b) {
        double ma = rt_mean(a, 96 * 64), mb = rt_mean(b, 96 * 64), be = rt_block_error(a, b, 96, 64, 8, 0.02);
        printf("  render das gotas: CPU %.4f, GPU %.4f, blocos 8x8 %.2f%%\n", ma, mb, be * 100.0);
        CHECK(ma > 0.02 && fabs(ma - mb) < 0.03 * ma && be < 0.05, "Gotas escorrendo: CPU x GPU");
    }
    free(a);
    free(b);
    scene_clear(&s);
}

// "Wet every material" with the rain's drops: a glass window in front of a checker and a plaster wall, CPU x GPU, and
// against the same rain without drops.
static void test_rain_wet_glass(void) {
    printf("rain: vidro e parede molhados com as gotas da chuva (molhar todos os materiais), CPU x GPU\n");
    static Scene s;
    empty_scene(&s);
    rain_settings_default(&s.rain);
    s.rain.enabled = true;
    s.rain.wind_dir = 1.5707963f; // blowing to +Y: the faces looking to -Y get the rain
    s.rain.wind_speed = 3.0f;
    s.rain.area = 8.0f;
    s.rain.resolution = 256;
    s.rain.wet_time = 0.0f;
    s.rain.drops = 1.0f;
    s.rain.drop_scale = 0.012f;
    s.rain.splashes = 0.0f;
    s.rain.streaks = 0.0f;
    int glass = rain_wall(&s, -0.6f, 0.0f, 0.0f, 0.8f, 0.0f, 1, 1);
    int wall = rain_wall(&s, 0.05f, 0.65f, 0.0f, 0.8f, 0.0f, 1, 1);
    int back = rain_wall(&s, -2.0f, 2.0f, -1.0f, 2.0f, 1.5f, 1, 1);
    int mg = mat_new(&s, "Vidro");
    NodeTree* t = s.materials[mg].tree;
    int gl = nadd(t, NODE_BSDF_GLASS), o = nadd(t, NODE_OUTPUT_MATERIAL);
    nlink(t, gl, 0, o, 0);
    object_set_material(&s.objects[glass], mg);
    int mw = mat_new(&s, "Reboco");
    nodetree_default_material(s.materials[mw].tree);
    object_set_material(&s.objects[wall], mw);
    int mb = mat_new(&s, "Xadrez");
    t = s.materials[mb].tree;
    int ck = nadd(t, NODE_TEX_CHECKER), em = nadd(t, NODE_EMISSION), o2 = nadd(t, NODE_OUTPUT_MATERIAL);
    nset(t, ck, 3, 30.0f, 0, 0); // scale
    nlink(t, ck, 0, em, 0);
    nlink(t, em, 0, o2, 0);
    object_set_material(&s.objects[back], mb);
    int sun = scene_add_light_type(&s, v3(0, 0, 10), LIGHT_SUN);
    s.objects[sun].light_power_w = 3.0f;
    s.objects[sun].rot = v3(1.1f, 0.0f, -0.4f);
    s.frame_current = 48;
    scene_evaluate(&s, -1);
    RenderCamera cam = cam_look(v3(0.02f, -1.6f, 0.4f), v3(0, 1, 0), 0.42f, 96, 64);
    float* img[3] = { NULL, NULL, NULL };
    for (int k = 0; k < 3; k++) {
        s.rain.drops = k == 2 ? 0.0f : 1.0f;
        img[k] = k == 1 ? gpu_image(&s, &cam, 64, NULL) : cpu_image(&s, &cam, 64);
    }
    if (img[0] && img[2]) {
        double diff = 0.0;
        for (int i = 0; i < 96 * 64 * 3; i++) diff += fabs(img[0][i] - img[2][i]);
        diff /= 96 * 64 * 3;
        double mean = rt_mean(img[2], 96 * 64);
        printf("  com e sem as gotas: diferença média %.4f (média da imagem %.4f)\n", diff, mean);
        CHECK(diff > 0.02 * mean, "as gotas mudam o vidro e a parede");
    }
    if (img[0] && img[1]) {
        double ma = rt_mean(img[0], 96 * 64), mg2 = rt_mean(img[1], 96 * 64), be = rt_block_error(img[0], img[1], 96, 64, 8, 0.02);
        printf("  CPU %.4f, GPU %.4f, blocos 8x8 %.2f%%\n", ma, mg2, be * 100.0);
        CHECK(fabs(ma - mg2) < 0.03 * ma && be < 0.08, "vidro e parede com gotas: CPU x GPU");
    }
    for (int k = 0; k < 3; k++) free(img[k]);
    scene_clear(&s);
}

// The real-time engine under the rain: moving objects and playing rewrite the rain's block, nothing is converted, and
// the image matches the scene converted again.
static void test_rain_rt(void) {
    if (!g_gpu_ok) return;
    printf("rain: Tempo real com a chuva (mover e reproduzir sem converter a cena)\n");
    static Scene s;
    int house, car;
    int box = rain_street(&s, false, &house, &car);
    s.rain.resolution = 512;
    world_free(&s.world); // one color: the preset's sky has clouds the wind moves, baked again every frame played (the sky's)
    s.render.engine = RENDER_ENGINE_REALTIME;
    rain_map_invalidate(&s);
    rain_map_get(&s);
    rt_test_device();
    rt_wait_modules();
    RenderCamera cam = cam_look(v3(8, -10, 4), v3(-0.6f, 0.8f, -0.25f), 0.6f, 160, 90);
    RtFrameParams fp;
    RtView* v = rt_test_view(&s, &cam, 160, 90, &fp);
    if (!v) return;
    fp.cam = cam;
    char err[256] = "";
    int conv = 0, rev0 = rain_map_peek(&s)->revision;
    double worst = 0.0;
    for (int i = 0; i < 10; i++) {
        s.objects[car].loc.x -= 0.15f;
        s.objects[box].loc.y += 0.05f;
        scene_evaluate(&s, -1);
        double t0 = tl_time_seconds();
        rain_map_get_live(&s);
        RtSyncInfo si;
        rt_view_sync(v, &s, &cam, &si, err, sizeof err);
        double ms = (tl_time_seconds() - t0) * 1000.0;
        if (ms > worst) worst = ms;
        conv += si.rebuilt;
        rt_view_frame(v, &fp);
    }
    int rev1 = rain_map_peek(&s)->revision;
    CHECK(conv == 0 && rev1 > rev0, "10 movimentos: %d conversões, o mapa em %d revisões, pior %.1f ms (mapa + sincronia)", conv, rev1 - rev0, worst);
    double be = rt_vs_fresh(v, &s, &cam, &fp, 24, "rain_move");
    CHECK(be < 0.04, "depois de mover: como a cena convertida de novo (blocos %.2f%%)", be * 100.0);
    // playing from the rain's start: the surfaces get wet frame by frame, nothing converted
    s.frame_current = 1;
    scene_evaluate(&s, -1);
    rain_map_get_live(&s);
    RtSyncInfo si;
    rt_view_sync(v, &s, &cam, &si, err, sizeof err);
    conv = 0;
    for (int i = 0; i < 48; i++) {
        s.frame_current++;
        scene_evaluate(&s, -1);
        rain_map_get_live(&s);
        rt_view_sync(v, &s, &cam, &si, err, sizeof err);
        conv += si.rebuilt;
        rt_view_frame(v, &fp);
    }
    CHECK(conv == 0, "48 quadros de reprodução: %d conversões", conv);
    be = rt_vs_fresh(v, &s, &cam, &fp, 24, "rain_play");
    CHECK(be < 0.04, "no quadro 49 (molhando): como a cena convertida de novo (blocos %.2f%%)", be * 100.0);
    rt_view_free(v);
    scene_clear(&s);
}

static void test_rain_file2(void) {
    printf("rain: .tlend v86 (secar, gotas nas paredes)\n");
    static Scene s, r;
    empty_scene(&s);
    rain_preset_apply(&s, RAIN_PRESET_HEAVY);
    s.rain.dry_time = 33.0f;
    s.rain.drops = 0.35f;
    s.rain.drop_scale = 0.0125f;
    char path[64] = "tlender_test_rain2.tlend", err[256] = "";
    static View3D v;
    view3d_init(&v);
    bool ok = scene_save_file(&s, &v, path, err, sizeof err) && scene_load_file(&r, &v, path, err, sizeof err);
    CHECK(ok, "gravar e abrir: %s", err);
    if (ok) {
        CHECK(fabsf(r.rain.dry_time - 33.0f) < 1e-4f && fabsf(r.rain.drops - 0.35f) < 1e-5f && fabsf(r.rain.drop_scale - 0.0125f) < 1e-6f,
              "os ajustes novos voltam iguais");
        scene_clear(&r);
    }
    remove(path);
    RainSettings d;
    rain_settings_default(&d);
    CHECK(d.dry_time > 0.0f && d.drops > 0.0f && d.drop_scale > 0.0f, "padrões (um arquivo v85 abre com eles)");
    scene_clear(&s);
}

// More scenes with rain than the maps' slots (the whole suite makes dozens): each scene its own map, a freed scene
// leaves nothing behind (the full suite's order once gave a later test another scene's map: dry glass and a crash in
// the real-time engine).
static void test_rain_scenes(void) {
    printf("rain: muitas cenas com chuva (cada uma o seu mapa), scene_clear libera o mapa\n");
    static Scene sc[6];
    bool own = true;
    for (int k = 0; k < 6; k++) {
        empty_scene(&sc[k]);
        rain_settings_default(&sc[k].rain);
        sc[k].rain.enabled = true;
        sc[k].rain.area = 4.0f + (float)k;
        sc[k].rain.resolution = 64 + 32 * k;
        rain_grid(&sc[k], -2, -2, 2, 2, 0.1f * (float)k, 2, 2, NULL);
        scene_evaluate(&sc[k], -1);
        const RainMap* m = rain_map_get(&sc[k]);
        own = own && m && m->w == 64 + 32 * k;
    }
    for (int k = 0; k < 6; k++) { // the oldest were evicted: made again, their own
        const RainMap* m = rain_map_get(&sc[k]);
        own = own && m && m->w == 64 + 32 * k && fabsf(rain_map_height(m, v3(0, 0, 5)) - 0.1f * (float)k) < 1e-3f;
    }
    CHECK(own, "6 cenas com chuva, cada uma com o próprio mapa");
    int rev = rain_map_peek(&sc[5])->revision;
    scene_clear(&sc[5]);
    CHECK(rain_map_peek(&sc[5]) == NULL, "scene_clear libera o mapa da cena");
    empty_scene(&sc[5]); // the same address, another scene
    rain_settings_default(&sc[5].rain);
    sc[5].rain.enabled = true;
    rain_grid(&sc[5], -2, -2, 2, 2, 0.0f, 2, 2, NULL);
    scene_evaluate(&sc[5], -1);
    const RainMap* m = rain_map_get(&sc[5]);
    CHECK(m && m->revision != rev, "uma cena nova no mesmo endereço não repete a revisão de antes");
    for (int k = 0; k < 6; k++) scene_clear(&sc[k]);
}

static void test_rain2_all(void);
static void test_rain_all(void) { // the GPU parts with g_gpu (when there is one)
    test_rain2_all(); // wave 0.11 (test_rain2.c)
    test_rain_scenes();
    test_rain_inplace();
    test_rain_file2();
    test_rain_mask();
    test_rain_drops();
    test_rain_wet_glass();
    test_rain_rt();
}

static int test_rain_main(void) {
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) printf("  (sem GPU: %s)\n", err);
    test_rain_all();
    if (g_gpu_ok) {
        rt_device_release(&g_gpu);
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

// `tlender_tests rain-scene <file> [rt|x|ray]`: the street under the rain for the UI test: a house whose front looks to
// the wind with a glass window, a plaster wall, a car and boxes on the street, the rain's materials, in Rendered shading
// (the Real-Time engine by default) looking at the house's front.
static int rain_scene(int argc, char** argv) {
    static Scene s;
    int house, car;
    rain_street(&s, false, &house, &car);
    s.rain.wind_dir = 1.5707963f; // blowing to +Y: the house's front (looking to -Y) gets the rain
    s.rain.wind_speed = 2.5f;
    s.rain.drops = 1.0f;
    s.rain.start_frame = 1.0f;
    int window = rain_wall(&s, -4.2f, -2.6f, 0.9f, 1.9f, 0.48f, 1, 1);
    snprintf(s.objects[window].name, sizeof s.objects[window].name, "Janela");
    int wall = rain_wall(&s, 0.8f, 2.8f, 0.0f, 2.2f, 2.0f, 1, 1);
    snprintf(s.objects[wall].name, sizeof s.objects[wall].name, "Muro");
    int mg = scene_add_material_preset(&s, MATPRESET_RAIN_ASPHALT);
    object_set_material(&s.objects[rain_find(&s, "Rua")], mg);
    int mr = scene_add_material_preset(&s, MATPRESET_RAIN_ROOF);
    object_set_material(&s.objects[rain_find(&s, "Telhado")], mr);
    int mgl = mat_new(&s, "Vidro da janela");
    NodeTree* t = s.materials[mgl].tree;
    int gl = nadd(t, NODE_BSDF_GLASS), o = nadd(t, NODE_OUTPUT_MATERIAL);
    nlink(t, gl, 0, o, 0);
    object_set_material(&s.objects[window], mgl);
    int mw = scene_add_material_preset(&s, MATPRESET_RAIN_CONCRETE);
    object_set_material(&s.objects[wall], mw);
    object_set_material(&s.objects[house], mw);
    int mc = mat_new(&s, "Pintura do carro");
    nodetree_default_material(s.materials[mc].tree);
    s.materials[mc].tree->nodes[0].in[0][0] = 0.5f, s.materials[mc].tree->nodes[0].in[0][1] = 0.05f, s.materials[mc].tree->nodes[0].in[0][2] = 0.04f;
    object_set_material(&s.objects[car], mc);
    s.render.engine = argc > 3 && strcmp(argv[3], "x") == 0 ? RENDER_ENGINE_X : argc > 3 && strcmp(argv[3], "ray") == 0 ? 0 : RENDER_ENGINE_REALTIME;
    s.frame_current = 120;
    s.frame_end = 480;
    scene_evaluate(&s, -1);
    static View3D v;
    view3d_init(&v);
    v.shading = VP_RENDERED;
    v.target = v3(-1.0f, 0.5f, 1.1f);
    v.dist = 9.0f;
    v.yaw = -1.75f;
    v.pitch = 0.18f;
    view3d_update(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, argv[2], err, sizeof err);
    printf("%s: %s\n", argv[2], ok ? "gravado" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// `tlender_tests rain-move <file.tlend> [w] [h]`: a file's scene in the real-time engine from its 3D view, the object
// "Carro" moved a little every frame as by a grab (the UI test's steps without the window): the time of each step.
static int rain_move_file(int argc, char** argv) {
    static Scene s;
    static View3D v;
    char err[256] = "";
    if (!scene_load_file(&s, &v, argv[2], err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    int w = argc > 3 ? atoi(argv[3]) : 1920, h = argc > 4 ? atoi(argv[4]) : 1080;
    scene_evaluate(&s, -1);
    view3d_update(&v);
    RenderCamera cam = cam_look(v.eye, v.forward, tanf(0.5f * v.fov) * (float)w / (float)h, w, h);
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) return 1;
    rt_test_device();
    rt_wait_modules();
    RtFrameParams fp;
    memset(&fp, 0, sizeof fp);
    fp.cam = cam;
    fp.set = s.render.rt;
    fp.view = render_color_view(&s.render);
    fp.scene = &s;
    RtView* rv = rt_view_create(&g_gpu, err, sizeof err);
    if (!rv || !rt_view_set_scene(rv, &s, &cam, err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    for (int i = 0; i < 16; i++) rt_view_frame(rv, &fp);
    rt_view_wait(rv);
    printf("convertida, 16 quadros\n");
    int car = rain_find(&s, "Carro");
    for (int i = 0; car >= 0 && i < 40; i++) {
        s.objects[car].loc.x += 0.03f;
        scene_evaluate(&s, -1);
        double t0 = tl_time_seconds();
        rain_map_get_live(&s);
        RtSyncInfo si;
        rt_view_sync(rv, &s, &cam, &si, err, sizeof err);
        rt_view_frame(rv, &fp);
        if (!getenv("TLENDER_RAIN_INFLIGHT")) rt_view_wait(rv); // (the app keeps frames in flight)
        printf("passo %d: %.1f ms%s\n", i, (tl_time_seconds() - t0) * 1000.0, si.rebuilt ? " (convertida)" : "");
        fflush(stdout);
    }
    rt_view_free(rv);
    rt_device_release(&g_gpu);
    gpu_device_destroy(&g_gpu);
    scene_clear(&s);
    return 0;
}

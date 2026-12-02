// The World's weather (wave 0.11, storm.h): the wind's gusts and shear, the storm cells in the sky (towers, anvils,
// shelf clouds, mammatus, rain curtains), the lightning (its timing, its channels, the clouds it lights, the scene's
// lamps and their shadows), CPU x GPU and Real-Time parity, the weather API the rain reads, the .tlend lines, the
// presets and the horizon's clouds in the viewport (the warp's band). Included by test_core.c after test_skyfog.c.
#include "storm.h"

#define ST_W 96
#define ST_H 54

// A camera on a ground plane looking at +Y, a little above the horizon, at the presets' storm there (the sun behind the
// viewer, as the presets place it for Blender's default camera).
static void st_scene(Scene* s, int preset) {
    sf_sky_scene(s);
    s->objects[render_find_camera(s)].rot.z = 0.0f;
    s->render.res_x = ST_W, s->render.res_y = ST_H;
    sky_preset_apply(s, preset);
    s->world.tree->nodes[sky_world_node(s->world.tree)].prop[2] = SKY_CLOUDS_LOW;
}

static float* st_render(Scene* s, int engine, int w, int h) {
    s->render.res_x = w, s->render.res_y = h;
    size_t px = (size_t)w * h;
    float* c = NULL;
    if (engine == 2) {
        if (!g_gpu_ok) return NULL;
        c = malloc(px * 12);
        s->render.engine = RENDER_ENGINE_REALTIME;
        bool ok = c && rt_render_final(s, c, NULL);
        s->render.engine = RENDER_ENGINE_RT;
        if (!ok) {
            free(c);
            return NULL;
        }
    } else {
        RenderCamera cam;
        render_camera_from_scene(s, render_find_camera(s), w, h, &cam);
        c = engine == 0 ? cpu_image(s, &cam, 16) : gpu_image(s, &cam, 16, NULL);
    }
    float k = exp2f(s->render.exposure);
    for (size_t i = 0; c && i < px * 3; i++) c[i] *= k;
    return c;
}

static double st_mean(const float* img, int w, int x0, int y0, int x1, int y1) {
    double s = 0.0;
    int n = 0;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++, n++) {
            const float* c = img + ((size_t)y * w + x) * 3;
            s += 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2];
        }
    return n ? s / n : 0.0;
}

static void test_storm_wind(void) {
    printf("storm: vento com rajadas e cisalhamento, a API do clima\n");
    StormSettings st;
    storm_settings_default(&st);
    st.gusts = 0.6f;
    st.shear = 1.5f;
    vec3 g = storm_wind(&st, 0.0f, 10.0f, 10.0f, 3.0f), top = storm_wind(&st, 0.0f, 10.0f, 10000.0f, 3.0f);
    float lo = 1e9f, hi = 0.0f;
    for (int i = 0; i < 400; i++) {
        vec3 w = storm_wind(&st, 0.0f, 10.0f, 10.0f, i * 0.25f);
        float sp = v3_len(w);
        lo = fminf(lo, sp), hi = fmaxf(hi, sp);
    }
    CHECK(hi > 13.0f && lo < 9.0f, "as rajadas variam o vento no chão (%.1f a %.1f m/s, média 10)", lo, hi);
    CHECK(fabsf(v3_len(top) - 25.0f) < 0.5f, "o cisalhamento: 10 m/s no chão, %.1f m/s a 10 km (2,5×)", v3_len(top));
    (void)g;
    st.gusts = 0.0f;
    st.shear = 0.0f;
    CHECK(fabsf(v3_len(storm_wind(&st, 1.0f, 7.0f, 5000.0f, 12.0f)) - 7.0f) < 1e-3f, "sem rajadas nem cisalhamento: o vento do node");
    static Scene s;
    sf_sky_scene(&s);
    WeatherState w;
    CHECK(!storm_weather(&s, &w), "sem céu, sem clima");
    sky_preset_apply(&s, SKY_PRESET_STORM_DAY);
    CHECK(storm_weather(&s, &w), "a API do clima responde com o céu da tempestade");
    Node* n = &s.world.tree->nodes[sky_world_node(s.world.tree)];
    CHECK(w.storm > 0.5f && w.rain > 10.0f && w.wind_speed > 1.0f,
          "a tempestade: intensidade %.2f, chuva sugerida %.0f mm/h, vento %.1f m/s", w.storm, w.rain, w.wind_speed);
    CHECK(fabsf(w.wind_dir - atan2f(sinf(n->in[SKYIN_WIND_DIR][0]), cosf(n->in[SKYIN_WIND_DIR][0]))) < 0.05f, "a direção do vento é a do node");
    CHECK(s.rain.enabled && s.rain.intensity >= 20.0f, "a predefinição de tempestade liga a chuva (%.0f mm/h)", s.rain.intensity);
    scene_clear(&s);
}

static void test_storm_strikes(void) {
    printf("storm: raios (agenda, clarão, canal, bloco do kernel)\n");
    static Scene s;
    sf_sky_scene(&s);
    sky_preset_apply(&s, SKY_PRESET_SUPERCELL);
    StormSettings* st = &s.world.storm;
    st->frequency = 12.0f;
    static SkyStorm a, b;
    // a Poisson rate: 10 minutes at 12 per minute (the sky's instruction carries at most STORM_SKY_STRIKES at once:
    // counted in windows of 10 s)
    int total = 0;
    for (int k = 0; k < 60; k++) {
        storm_resolve(&s, st, 0.0f, 5.0f, 0.0f, k * 10.0 + 1.5, k * 10.0 + 11.5, &a);
        for (int i = 0; i < a.strike_count; i++) total += a.strike[i].t0 >= k * 10.0f + 1.5f && a.strike[i].t0 < k * 10.0f + 11.5f;
    }
    CHECK(total > 90 && total < 160, "frequência: %d raios em 10 min a 12 por minuto", total);
    storm_resolve(&s, st, 0.0f, 5.0f, 0.0f, 30.0, 60.0, &a);
    storm_resolve(&s, st, 0.0f, 5.0f, 0.0f, 30.0, 60.0, &b);
    CHECK(a.strike_count > 0 && memcmp(a.strike, b.strike, sizeof a.strike) == 0, "a mesma semente dá os mesmos raios (%d)", a.strike_count);
    st->lseed = 77;
    storm_resolve(&s, st, 0.0f, 5.0f, 0.0f, 30.0, 60.0, &b);
    CHECK(b.strike_count == 0 || memcmp(a.strike, b.strike, sizeof a.strike) != 0, "outra semente, outros raios");
    int ic = 0, cg = 0, near_cell = 0;
    for (int i = 0; i < a.strike_count; i++) {
        ic += a.strike[i].kind == STORM_INTRA_CLOUD, cg += a.strike[i].kind == STORM_CLOUD_GROUND;
        float dx = a.strike[i].x - a.cell[0].x, dy = a.strike[i].y - a.cell[0].y;
        near_cell += sqrtf(dx * dx + dy * dy) < a.cell[0].radius + st->area;
    }
    CHECK(near_cell == a.strike_count, "os raios caem em volta da célula (%d de %d)", near_cell, a.strike_count);
    printf("  %d nuvem-solo, %d dentro da nuvem\n", cg, ic);
    // a strike by hand at frame 25, cloud to ground
    st->random = false;
    st->key_count = 1;
    st->keys[0] = (StormKey){ 25.0f, 0.3f, 5000.0f, 1.0f, STORM_CLOUD_GROUND, 3 };
    st->strokes = 4;
    float t0 = 24.0f / 24.0f;
    storm_resolve(&s, st, 0.0f, 5.0f, 0.0f, t0 - 1.0, t0 + 2.0, &a);
    CHECK(a.strike_count == 1 && fabsf(a.strike[0].t0 - t0) < 1e-4f, "o raio marcado no quadro 25 cai em %.3f s", a.strike_count ? a.strike[0].t0 : -1.0f);
    float before, peak = 0.0f, late, first, prog, pk_first = 0.0f;
    storm_strike_flash_cpu(&a, 0, t0 - 0.1f, 1.0f / 24.0f, &before, NULL, NULL);
    int lit_frames = 0;
    float prev = 0.0f;
    int peaks = 0;
    for (int f = 0; f < 24; f++) {
        float m;
        storm_strike_flash_cpu(&a, 0, t0 + f / 24.0f, 1.0f / 24.0f, &m, &first, &prog);
        peak = fmaxf(peak, m);
        pk_first = fmaxf(pk_first, first);
        lit_frames += m > 0.05f;
        if (f > 0 && m > prev * 1.15f && m > 0.05f) peaks++; // the strokes: the light comes back
        prev = m;
    }
    storm_strike_flash_cpu(&a, 0, t0 + 3.0f, 1.0f / 24.0f, &late, NULL, NULL);
    CHECK(before == 0.0f && late < 1e-4f, "nada antes do raio e quase nada 3 s depois (%.5f)", late);
    CHECK(peak > 0.2f && lit_frames >= 2, "o clarão: pico %.2f, %d quadros acesos", peak, lit_frames);
    printf("  retornos visíveis como pisca-pisca: %d\n", peaks);
    storm_strike_flash_cpu(&a, 0, t0 + 0.004f, 0.002f, NULL, NULL, &prog);
    CHECK(prog > 0.0f && prog < 1.0f, "o líder escalonado desce aos poucos (%.2f do caminho a 4 ms)", prog);
    // the channel
    StormSegment seg[STORM_SEGS];
    int ns = storm_channel(&a, 0, seg, STORM_SEGS);
    int mainc = 0, branches = 0;
    for (int i = 0; i < ns; i++) mainc += seg[i].level == 0, branches += seg[i].level > 0;
    vec3 top = seg[0].a, ground = seg[mainc - 1].b;
    CHECK(mainc >= 10 && fabsf(ground.z) < 1.0f && top.z > 400.0f, "o canal desce da base (%.0f m) ao chão (%.0f m) em %d segmentos",
          top.z, ground.z, mainc);
    CHECK(fabsf(ground.x - a.strike[0].x) < 1.0f && fabsf(ground.y - a.strike[0].y) < 1.0f, "e cai onde foi marcado");
    st->branching = 1.0f;
    storm_resolve(&s, st, 0.0f, 5.0f, 0.0f, t0 - 1.0, t0 + 2.0, &a);
    ns = storm_channel(&a, 0, seg, STORM_SEGS);
    branches = 0;
    for (int i = 0; i < ns; i++) branches += seg[i].level > 0;
    CHECK(branches > 5, "ramificação 1: %d segmentos de ramos", branches);
    st->branching = 0.0f;
    storm_resolve(&s, st, 0.0f, 5.0f, 0.0f, t0 - 1.0, t0 + 2.0, &a);
    ns = storm_channel(&a, 0, seg, STORM_SEGS);
    branches = 0;
    for (int i = 0; i < ns; i++) branches += seg[i].level > 0;
    CHECK(branches == 0, "ramificação 0: só o canal principal");
    float blk[4 + STORM_SKY_STRIKES * (STK_SIZE + STORM_SEGS * SEG_SIZE)];
    int nb = storm_kernel_block(&a, 20000.0f, blk, (int)(sizeof blk / sizeof *blk));
    CHECK(nb > LTB_HEADER + STK_SIZE && blk[LTB_COUNT] == 1.0f && blk[LTB_HEADER + STK_NSEG] >= 10.0f,
          "o bloco do kernel: %d floats, %.0f segmentos", nb, nb ? blk[LTB_HEADER + STK_NSEG] : 0.0f);
    st->key_count = 0;
    st->lightning = false;
    storm_resolve(&s, st, 0.0f, 5.0f, 0.0f, t0 - 1.0, t0 + 2.0, &a);
    CHECK(a.strike_count == 0 && storm_kernel_block(&a, 20000.0f, blk, 64) == 0, "raios desligados: nenhum");
    scene_clear(&s);
}

// The storm in the sky: the cell's direction is covered and dark at the base, the anvil spreads downwind at the top,
// the shelf cloud ahead and below, the rain curtains below the base.
static void test_storm_clouds(void) {
    printf("storm: cumulonimbo no céu (torre, bigorna, prateleira, mammatus, cortinas de chuva)\n");
    static Scene s;
    sf_sky_scene(&s);
    sky_preset_apply(&s, SKY_PRESET_SUPERCELL);
    StormSettings* st = &s.world.storm;
    st->lightning = false;
    st->shelf = true;
    st->distance = 12000.0f; // near enough to see its base from below
    Node* n = &s.world.tree->nodes[sky_world_node(s.world.tree)];
    n->prop[2] = SKY_CLOUDS_LOW;
    n->in[SKYIN_COVERAGE][0] = 0.0f; // the cell alone
    SkyParams p;
    sky_context_set(&s);
    sky_params_from_node(n, &p);
    sky_context_clear();
    CHECK(p.storm.cell_count == 1 && p.clouds, "a célula entra nos parâmetros do céu");
    const SkyStormCell* c = &p.storm.cell[0];
    float az = atan2f(c->y, c->x), dist = sqrtf(c->x * c->x + c->y * c->y);
    // densities
    float tower = sky_cloud_density(&p, v3(c->x, c->y, c->base + 0.5f * (c->top - c->base)), 1);
    float below = sky_cloud_density(&p, v3(c->x, c->y, c->base - 300.0f), 1);
    float beside = sky_cloud_density(&p, v3(c->x + 3.0f * c->radius * sinf(az), c->y - 3.0f * c->radius * cosf(az), 0.5f * (c->base + c->top)), 1);
    CHECK(tower > 0.1f && beside == 0.0f, "a torre é densa (%.2f), fora dela nada (%.2f)", tower, beside);
    CHECK(below < tower * 0.3f, "a base é reta: abaixo dela só a chuva (%.3f)", below);
    float sl = sqrtf(p.storm.shear_x * p.storm.shear_x + p.storm.shear_y * p.storm.shear_y);
    float ax = p.storm.shear_x / sl, ay = p.storm.shear_y / sl;
    float anvil = sky_cloud_density(&p, v3(c->x + ax * (0.5f * st->anvil_size + 0.35f * (c->top - c->base)),
                                           c->y + ay * (0.5f * st->anvil_size + 0.35f * (c->top - c->base)), c->top - 300.0f), 1);
    float upwind = sky_cloud_density(&p, v3(c->x - ax * 0.8f * st->anvil_size, c->y - ay * 0.8f * st->anvil_size, c->top - 300.0f), 1);
    CHECK(anvil > 0.04f && upwind < anvil * 0.2f, "a bigorna se espalha a favor do vento de cima (%.2f) e não contra (%.2f)", anvil, upwind);
    float shelf = 0.0f;
    for (int k = 0; k < 40; k++) { // ahead of the cell, low
        float u = c->radius * (1.0f + 0.02f * k);
        shelf = fmaxf(shelf, sky_cloud_density(&p, v3(c->x + p.storm.move_x * u, c->y + p.storm.move_y * u, 0.5f * (st->shelf_height + c->base)), 1));
    }
    CHECK(shelf > 0.04f, "a nuvem prateleira na frente da tempestade, baixa (%.2f)", shelf);
    float rain = sky_cloud_density(&p, v3(c->x - p.storm.move_x * 0.15f * c->radius, c->y - p.storm.move_y * 0.15f * c->radius, 300.0f), 0);
    st->shafts = false;
    sky_context_set(&s);
    sky_params_from_node(n, &p);
    sky_context_clear();
    float dry = sky_cloud_density(&p, v3(c->x - p.storm.move_x * 0.15f * c->radius, c->y - p.storm.move_y * 0.15f * c->radius, 300.0f), 0);
    CHECK(rain > 0.002f && dry == 0.0f, "as cortinas de chuva sob a base (%.4f; desligadas %.4f)", rain, dry);
    st->shafts = true;
    st->mammatus = true;
    sky_context_set(&s);
    sky_params_from_node(n, &p);
    sky_context_clear();
    int pouch = 0;
    for (int k = 0; k < 400; k++) { // under the anvil, below its base: the pouches hang there
        float u = st->anvil_size * (0.25f + 0.5f * (k % 20) / 20.0f), v = st->anvil_size * 0.2f * ((k / 20) / 20.0f - 0.5f);
        float x = c->x + ax * u - ay * v, y = c->y + ay * u + ax * v;
        pouch += sky_cloud_density(&p, v3(x, y, c->top - st->anvil_thickness * 0.95f - 0.4f * st->mammatus_depth), 1) > 0.05f;
    }
    CHECK(pouch > 10 && pouch < 390, "mammatus: bolsas sob a bigorna (%d de 400 pontos)", pouch);
    // the bake: the storm's direction covered, the base dark under the tower
    SkyBake b;
    st->mammatus = false;
    sky_context_set(&s);
    sky_params_from_node(n, &p);
    sky_context_clear();
    CHECK(sky_bake(&p, &b), "o céu com a tempestade assa (%.0f ms)", b.seconds * 1000.0);
    // the bake's texel along a direction (azimuth: math angle; u = -atan2/2pi + 0.5)
    float base_el = atanf(c->base * 1.4f / dist), mid_el = atanf(0.55f * (c->base + c->top) / dist);
    float u = -az / (2.0f * TL_PI) + 0.5f;
    u -= floorf(u);
    int xb = (int)(u * b.width) % b.width;
    int yb = (int)(sqrtf(base_el / (0.5f * TL_PI)) * b.height), ym = (int)(sqrtf(mid_el / (0.5f * TL_PI)) * b.height);
    float tm = b.cloud_trans[(size_t)ym * b.width + xb];
    float* rb = &b.radiance[((size_t)yb * b.width + xb) * 3];
    float* rm = &b.radiance[((size_t)ym * b.width + xb) * 3];
    int xo = (xb + b.width / 2) % b.width;
    float to = b.cloud_trans[(size_t)ym * b.width + xo];
    float lb = 0.2126f * rb[0] + 0.7152f * rb[1] + 0.0722f * rb[2], lm = 0.2126f * rm[0] + 0.7152f * rm[1] + 0.0722f * rm[2];
    CHECK(tm < 0.1f && to > 0.9f, "a torre cobre o céu na direção dela (transmitância %.2f), o lado oposto limpo (%.2f)", tm, to);
    CHECK(lb < 0.6f * lm, "a base é mais escura que a torre iluminada (%.3f contra %.3f)", lb, lm);
    sky_bake_free(&b);
    scene_clear(&s);
}

// Lightning in the three engines: a flash lights the sky (the clouds around it, the channel), CPU = GPU, the Real-Time
// engine close; the lamps light the scene from the strike's side.
static void test_storm_render(void) {
    printf("storm: raios nos três motores e a luz na cena\n");
    static Scene s;
    st_scene(&s, SKY_PRESET_STORM_NIGHT); // at night: the flash against the dark
    StormSettings* st = &s.world.storm;
    st->random = false;
    st->key_count = 1;
    st->keys[0] = (StormKey){ 20.0f, TL_DEG2RAD(90.0f), 9000.0f, 3.0f, STORM_CLOUD_GROUND, 5 };
    st->light_scene = true;
    storm_ensure_lamps(&s);
    int lamps = 0;
    for (int i = 0; i < s.object_count; i++) lamps += storm_is_lamp(&s, i);
    CHECK(lamps == STORM_LAMPS, "as %d luzes dos raios na cena", lamps);
    s.rain.enabled = false; // the drops are the rain session's
    static const char* const ENGINE[3] = { "CPU", "GPU", "Tempo real" };
    float* dark[3] = { NULL, NULL, NULL };
    float* lit[3] = { NULL, NULL, NULL };
    s.frame_current = 10; // before the strike
    anim_evaluate_scene(&s, 10.0f);
    float p_before = 0.0f;
    for (int i = 0; i < s.object_count; i++)
        if (storm_is_lamp(&s, i)) p_before += s.objects[i].light_power_w;
    for (int e = 0; e < 3; e++) dark[e] = st_render(&s, e, ST_W, ST_H);
    s.frame_current = 21; // the first return stroke falls in this frame
    anim_evaluate_scene(&s, 21.0f);
    float p_flash = 0.0f;
    vec3 lp = v3(0, 0, 0);
    for (int i = 0; i < s.object_count; i++)
        if (storm_is_lamp(&s, i) && s.objects[i].light_power_w > 0.0f) p_flash += s.objects[i].light_power_w, lp = s.objects[i].loc;
    CHECK(p_before == 0.0f && p_flash > 1e6f, "as luzes: apagadas antes (%.0f W), acesas no clarão (%.3g W)", p_before, p_flash);
    CHECK(lp.y > 5000.0f && lp.z > 10.0f && lp.z < 1500.0f, "a luz fica no canal do raio (%.0f, %.0f, %.0f)", lp.x, lp.y, lp.z);
    for (int e = 0; e < 3; e++) lit[e] = st_render(&s, e, ST_W, ST_H);
    for (int e = 0; e < 3; e++) {
        if (!dark[e] || !lit[e]) continue;
        double sky_d = st_mean(dark[e], ST_W, 0, 0, ST_W, ST_H / 2), sky_l = st_mean(lit[e], ST_W, 0, 0, ST_W, ST_H / 2);
        double gnd_d = st_mean(dark[e], ST_W, 0, ST_H * 3 / 4, ST_W, ST_H), gnd_l = st_mean(lit[e], ST_W, 0, ST_H * 3 / 4, ST_W, ST_H);
        printf("  %s: céu %.4f -> %.4f, chão %.4f -> %.4f\n", ENGINE[e], sky_d, sky_l, gnd_d, gnd_l);
        CHECK(sky_l > sky_d * 1.3, "%s: o clarão ilumina o céu (%.2f×)", ENGINE[e], sky_l / fmax(sky_d, 1e-9));
        CHECK(gnd_l > gnd_d * 1.3, "%s: e o chão (%.2f×)", ENGINE[e], gnd_l / fmax(gnd_d, 1e-9));
    }
    if (lit[0] && lit[1]) {
        double d = rt_block_error(lit[0], lit[1], ST_W, ST_H, 4, 1e-3);
        CHECK(d < 0.12, "CPU x GPU com o raio: %.1f%%", d * 100.0);
        double d2 = rt_block_error(dark[0], dark[1], ST_W, ST_H, 4, 1e-3);
        CHECK(d2 < 0.12, "CPU x GPU com a tempestade sem raio: %.1f%%", d2 * 100.0);
    }
    if (lit[1] && lit[2]) {
        double d = rt_block_error(lit[2], lit[1], ST_W, ST_H, 4, 1e-3);
        CHECK(d < 0.25, "Tempo real x GPU com o raio: %.1f%%", d * 100.0);
    }
    for (int e = 0; e < 3; e++) free(dark[e]), free(lit[e]);
    // the shadows' direction: a strike at +X lights a cube's +X face, not its -X face
    static Scene c;
    empty_scene(&c);
    int pl = scene_add_primitive(&c, PRIM_PLANE, v3(0, 0, 0));
    c.objects[pl].scale = v3(50, 50, 1);
    scene_add_primitive(&c, PRIM_CUBE, v3(0, 0, 1));
    add_camera(&c, v3(0, -9, 2.5f), v3(TL_DEG2RAD(80.0f), 0, 0), 35.0f);
    c.active = render_find_camera(&c);
    c.render.res_x = ST_W, c.render.res_y = ST_H, c.render.res_percent = 100;
    c.render.view_transform = VIEW_STANDARD;
    c.render.denoise = 0;
    sky_preset_apply(&c, SKY_PRESET_STORM_NIGHT);
    c.render.exposure = 0.0f;
    c.rain.enabled = false;
    c.world.storm.random = false;
    c.world.storm.key_count = 1;
    c.world.storm.keys[0] = (StormKey){ 20.0f, 0.0f, 3000.0f, 1.0f, STORM_CLOUD_GROUND, 9 };
    c.world.storm.scene_light = 30.0f;
    storm_ensure_lamps(&c);
    c.frame_current = 21;
    anim_evaluate_scene(&c, 21.0f);
    RenderCamera cam;
    render_camera_from_scene(&c, render_find_camera(&c), ST_W, ST_H, &cam);
    float* img = cpu_image(&c, &cam, 16);
    if (img) {
        // the cube's faces seen from -Y: the right part of the cube (towards +X) is its lit side, the ground left of it
        // in its shadow
        double right = st_mean(img, ST_W, ST_W / 2 + 2, ST_H / 2 - 4, ST_W / 2 + 8, ST_H / 2 + 4);
        double left = st_mean(img, ST_W, ST_W / 2 - 8, ST_H / 2 - 4, ST_W / 2 - 2, ST_H / 2 + 4);
        // the ground beside the cube (y = 0: about 10 rows below the middle), left (-X: its long shadow) and right
        double shadow = st_mean(img, ST_W, 4, ST_H / 2 + 8, ST_W / 2 - 13, ST_H / 2 + 13);
        double open = st_mean(img, ST_W, ST_W / 2 + 13, ST_H / 2 + 8, ST_W - 4, ST_H / 2 + 13);
        printf("  cubo: lado do raio %.4f, lado oposto %.4f; chão %.4f (lado da sombra) e %.4f\n", right, left, shadow, open);
        uint8_t* rgba = malloc((size_t)ST_W * ST_H * 4); // to look at
        if (rgba) render_tonemap_image(img, ST_W, ST_H, 0.0f, VIEW_AGX, rgba), png_write_rgba("storm_cubo.png", rgba, ST_W, ST_H);
        free(rgba);
        CHECK(open > shadow * 1.15, "a sombra do cubo cai do lado oposto ao raio (chão %.2f× mais claro do lado do raio)", open / fmax(shadow, 1e-9));
        free(img);
    }
    scene_clear(&c);
    scene_clear(&s);
}

// The viewport's moving clouds near the horizon: up to 0.10 every direction below 1.15 degrees read the baked row at
// 1.15 degrees (a smeared band of clouds on the horizon).
static void test_storm_horizon(void) {
    printf("storm: as nuvens no horizonte com o vento na viewport (a faixa borrada)\n");
    static Scene s;
    sf_sky_scene(&s);
    sky_preset_apply(&s, SKY_PRESET_CLOUDY);
    Node* n = &s.world.tree->nodes[sky_world_node(s.world.tree)];
    n->prop[2] = SKY_CLOUDS_LOW;
    n->in[SKYIN_WIND_SPEED][0] = 15.0f;
    // a narrow camera along the horizon: rows from 0.05 to 2 degrees
    RenderCamera cam = cam_look(v3(0, 0, 1.7f), v3(0.0f, -1.0f, TL_DEG2RAD(1.0f)), 0.0175f, 64, 64);
    s.frame_current = 1 + (int)(8.0f * 24.0f); // 8 s into the bucket
    float* exact = cpu_image(&s, &cam, 4);
    sky_set_time_mode(SKY_TIME_VIEW);
    float* view = cpu_image(&s, &cam, 4);
    sky_set_time_mode(SKY_TIME_EXACT);
    if (exact && view) {
        // the rows' variation along x (a band: every low row the same): the view's must look like the exact one's
        double ve = 0.0, vv = 0.0;
        for (int y = 40; y < 64; y++) { // the lower rows: below 1.15 degrees
            double ae = st_mean(exact, 64, 0, y, 64, y + 1), av = st_mean(view, 64, 0, y, 64, y + 1);
            double se = 0, sv = 0;
            for (int x = 0; x < 64; x++) {
                double le = st_mean(exact, 64, x, y, x + 1, y + 1), lv = st_mean(view, 64, x, y, x + 1, y + 1);
                se += (le - ae) * (le - ae), sv += (lv - av) * (lv - av);
            }
            ve += sqrt(se / 64) / fmax(ae, 1e-9), vv += sqrt(sv / 64) / fmax(av, 1e-9);
        }
        double d = rt_block_error(view, exact, 64, 64, 4, 1e-3);
        printf("  variação nas linhas baixas: exato %.3f, viewport %.3f; diferença %.1f%%\n", ve / 24, vv / 24, d * 100.0);
        CHECK(d < 0.08, "a viewport mostra o horizonte como o render exato (%.1f%%)", d * 100.0);
    }
    free(exact);
    free(view);
    scene_clear(&s);
}

static void test_storm_file(void) {
    printf("storm: .tlend v87 (o clima e os raios marcados) e arquivos antigos\n");
    static Scene s, l;
    sf_sky_scene(&s);
    sky_preset_apply(&s, SKY_PRESET_SQUALL);
    StormSettings* st = &s.world.storm;
    st->key_count = 2;
    st->keys[0] = (StormKey){ 12.0f, 1.25f, 4321.0f, 2.0f, STORM_INTRA_CLOUD, 7 };
    st->keys[1] = (StormKey){ 40.0f, -0.5f, 9000.0f, 0.5f, STORM_CLOUD_GROUND, 8 };
    st->color[1] = 0.5f;
    st->mammatus = true;
    char err[256] = "";
    static View3D v;
    view3d_init(&v);
    CHECK(scene_save_file(&s, &v, "tlender_test_storm.tlend", err, sizeof err), "salvou: %s", err);
    CHECK(scene_load_file(&l, &v, "tlender_test_storm.tlend", err, sizeof err), "abriu: %s", err);
    const StormSettings* r = &l.world.storm;
    CHECK(r->cells == st->cells && r->cell_count == st->cell_count && r->shelf && r->mammatus && r->lightning && fabsf(r->gusts - st->gusts) < 1e-6f &&
              fabsf(r->color[1] - 0.5f) < 1e-6f && fabsf(r->spread - st->spread) < 1e-3f,
          "as configurações da tempestade voltam iguais");
    CHECK(r->key_count == 2 && r->keys[0].kind == STORM_INTRA_CLOUD && fabsf(r->keys[0].distance - 4321.0f) < 1e-3f &&
              fabsf(r->keys[1].frame - 40.0f) < 1e-6f && r->keys[1].seed == 8,
          "e os raios marcados (%d)", r->key_count);
    StormSettings z;
    memset(&z, 0, sizeof z);
    CHECK(storm_read_line("storm cells 1 radius 1234 unknown_field 3", &z) && z.cells && fabsf(z.radius - 1234.0f) < 1e-3f &&
              fabsf(z.top - 11500.0f) < 1e-3f,
          "campos que o arquivo não tem ficam no padrão; campos desconhecidos são ignorados");
    scene_clear(&l);
    scene_clear(&s);
    tl_remove_file("tlender_test_storm.tlend");
}

static void test_storm_presets(void) {
    printf("storm: predefinições de clima\n");
    static Scene s;
    sf_sky_scene(&s);
    for (int p = SKY_PRESET_CLEAR; p < SKY_PRESET_COUNT; p++) {
        sky_preset_apply(&s, p);
        bool storm = s.world.storm.cells;
        printf("  %-26s tempestade %d, raios %d, chuva %d (%.0f mm/h), exposição %+.1f\n", sky_preset_name(p), storm, s.world.storm.lightning,
               s.rain.enabled, s.rain.intensity, s.render.exposure);
        CHECK(p == SKY_PRESET_CLEAR ? !storm && !s.world.storm.lightning : storm && s.world.storm.lightning, "%s: tempestade como esperado",
              sky_preset_name(p));
        s.rain.enabled = false;
    }
    sky_preset_apply(&s, SKY_PRESET_NOON);
    CHECK(!s.world.storm.cells && !s.world.storm.lightning, "uma predefinição de hora do dia limpa a tempestade");
    int lamps = 0;
    for (int i = 0; i < s.object_count; i++) lamps += storm_is_lamp(&s, i) && s.objects[i].visible;
    CHECK(lamps == 0, "sem raios as luzes ficam escondidas");
    scene_clear(&s);
}

static void test_storm_all(void) {
    test_storm_wind();
    test_storm_strikes();
    test_storm_clouds();
    test_storm_file();
    test_storm_presets();
    test_storm_horizon();
    test_storm_render();
}

static int test_storm_main(void) {
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) printf("  (sem GPU: %s)\n", err);
    else {
        rt_test_device();
        rt_wait_modules();
    }
    test_storm_all();
    if (g_gpu_ok) {
        rt_device_release(&g_gpu);
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

// storm-png [w] [h] [engine]: the weather presets (storm_<preset>.png) and a flash frame by frame (storm_flash_<f>.png)
// as the camera of the tests sees them (towards -Y, the storm there), AgX with the scene's exposure: to look at.
// engine: cpu, gpu (default) or rt. TLENDER_STORM_PITCH=<degrees> tilts the camera up, TLENDER_STORM_ONLY=<preset> renders
// one preset, TLENDER_STORM_NOFLASH=1 skips the strikes.
static int storm_png(int w, int h, const char* engine) {
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (g_gpu_ok) {
        rt_test_device();
        rt_wait_modules();
    }
    int e = engine && strcmp(engine, "cpu") == 0 ? 0 : engine && strcmp(engine, "rt") == 0 ? 2 : 1;
    if (e > 0 && !g_gpu_ok) e = 0;
    static Scene s;
    uint8_t* rgba = malloc((size_t)w * h * 4);
    const char* pitch = getenv("TLENDER_STORM_PITCH");
    for (int p = SKY_PRESET_STORM; p < SKY_PRESET_COUNT; p++) {
        if (p == SKY_PRESET_RAIN || p == SKY_PRESET_DAY_CYCLE) continue;
        if (getenv("TLENDER_STORM_ONLY") && atoi(getenv("TLENDER_STORM_ONLY")) != p) continue; // one preset
        st_scene(&s, p);
        if (pitch) s.objects[render_find_camera(&s)].rot.x = TL_DEG2RAD(90.0f + (float)atof(pitch));
        if (getenv("TLENDER_STORM_LENS")) s.objects[render_find_camera(&s)].cam_lens_mm = (float)atof(getenv("TLENDER_STORM_LENS"));
        s.world.tree->nodes[sky_world_node(s.world.tree)].prop[2] = getenv("TLENDER_STORM_QUALITY") ? atoi(getenv("TLENDER_STORM_QUALITY")) : SKY_CLOUDS_MEDIUM;
        s.rain.enabled = false;
        s.world.storm.random = false; // the clouds alone
        double t0 = tl_time_seconds();
        float* c = st_render(&s, e, w, h);
        if (c) {
            render_tonemap_image(c, w, h, 0.0f, VIEW_AGX, rgba);
            char name[64];
            snprintf(name, sizeof name, "storm_%02d.png", p);
            png_write_rgba(name, rgba, w, h);
            SkyStats ss = sky_stats();
            printf("%s (%s, %.1f s; céu %d x %d assado em %.2f s)\n", name, sky_preset_name(p), tl_time_seconds() - t0, ss.last_width, ss.last_height,
                   ss.last_seconds);
            free(c);
        }
        scene_clear(&s);
    }
    // a strike frame by frame, at night and by day
    for (int k = 0; k < 2 && !getenv("TLENDER_STORM_NOFLASH"); k++) {
        st_scene(&s, k ? SKY_PRESET_STORM_DAY : SKY_PRESET_STORM_NIGHT);
        if (pitch) s.objects[render_find_camera(&s)].rot.x = TL_DEG2RAD(90.0f + (float)atof(pitch));
        s.rain.enabled = false;
        s.world.storm.random = false;
        s.world.storm.key_count = 1;
        s.world.storm.keys[0] = (StormKey){ 20.0f, TL_DEG2RAD(85.0f), 7000.0f, 1.0f, STORM_CLOUD_GROUND, 4 };
        storm_ensure_lamps(&s);
        int at = scene_add_primitive(&s, PRIM_CUBE, v3(-6, 12, 1)); // aside: the strike behind it stays seen
        (void)at;
        for (int f = 19; f <= 26; f++) {
            s.frame_current = f;
            anim_evaluate_scene(&s, (float)f);
            float* c = st_render(&s, e, w, h);
            if (!c) continue;
            render_tonemap_image(c, w, h, 0.0f, VIEW_AGX, rgba);
            char name[64];
            snprintf(name, sizeof name, "storm_flash_%s_%02d.png", k ? "dia" : "noite", f);
            png_write_rgba(name, rgba, w, h);
            printf("%s\n", name);
            free(c);
        }
        scene_clear(&s);
    }
    free(rgba);
    if (g_gpu_ok) {
        rt_device_release(&g_gpu);
        gpu_device_destroy(&g_gpu);
    }
    return 0;
}

// storm-slice [preset]: the density of a preset's storm cut through (storm_slice_<h|v>.png): horizontal cuts at 0.1, 0.5
// and 0.95 of the main cell's height side by side, and a vertical cut along the anvil (the shear) through the cell.
static int storm_slice(int preset) {
    static Scene s;
    sf_sky_scene(&s);
    sky_preset_apply(&s, preset);
    Node* n = &s.world.tree->nodes[sky_world_node(s.world.tree)];
    n->in[SKYIN_COVERAGE][0] = 0.0f;
    SkyParams p;
    sky_context_set(&s);
    sky_params_from_node(n, &p);
    sky_context_clear();
    if (!p.storm.cell_count) return 1;
    const SkyStormCell* c = &p.storm.cell[0];
    float sl = sqrtf(p.storm.shear_x * p.storm.shear_x + p.storm.shear_y * p.storm.shear_y);
    float ax = sl > 0.5f ? p.storm.shear_x / sl : p.storm.move_x, ay = sl > 0.5f ? p.storm.shear_y / sl : p.storm.move_y;
    enum { N = 256 };
    uint8_t* img = calloc((size_t)N * 3 * N * 4, 1);
    float span = 2.0f * fmaxf(s.world.storm.anvil_size, 3.0f * c->radius);
    static const float H[3] = { 0.03f, 0.5f, 0.97f };
    for (int k = 0; k < 3; k++)
        for (int y = 0; y < N; y++)
            for (int x = 0; x < N; x++) {
                float px = c->x + (x / (float)N - 0.5f) * span, py = c->y + (0.5f - y / (float)N) * span;
                float d = sky_cloud_density(&p, v3(px, py, c->base + H[k] * (c->top - c->base)), 0);
                uint8_t v = (uint8_t)(255.0f * fminf(d / 2.0f, 1.0f));
                uint8_t* o = img + ((size_t)y * N * 3 + k * N + x) * 4;
                o[0] = o[1] = o[2] = v, o[3] = 255;
            }
    png_write_rgba("storm_slice_h.png", img, N * 3, N);
    // vertical: along the shear, 0..1.15 top
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N * 3; x++) {
            float u = (x / (float)(N * 3) - 0.35f) * span * 1.2f, z = (1.0f - y / (float)N) * c->top * 1.15f;
            float d = sky_cloud_density(&p, v3(c->x + ax * u, c->y + ay * u, z), 0);
            uint8_t v = (uint8_t)(255.0f * fminf(d / 2.0f, 1.0f));
            uint8_t* o = img + ((size_t)y * N * 3 + x) * 4;
            o[0] = o[1] = o[2] = v, o[3] = 255;
        }
    png_write_rgba("storm_slice_v.png", img, N * 3, N);
    printf("célula: raio %.0f m, base %.0f, topo %.0f; bigorna %.0f m; vento de cima para (%.2f, %.2f)\n", c->radius, c->base, c->top,
           s.world.storm.anvil_size, ax, ay);
    free(img);
    scene_clear(&s);
    return 0;
}

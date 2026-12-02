// Lighting tests (light.h, render_light.c, the kernel's lighting): temperature, exposure, normalize, spread, IES and
// light / shadow linking against Cycles 5.1 (tests/data/lighting/cycles_lighting.txt, tools/cycles_lighting.py), units,
// IES parsing, gobos, light channels and the mixer, portals, aiming, presets and rigs, CPU x GPU. Included by
// test_core.c (shares CHECK, the render helpers of test_shading.c and the GPU device).
#include "light.h"
#include "render_light.h"

// --- Scenes -------------------------------------------------------------------------------------------------------------

// Cycles' scene of tools/cycles_lighting.py: a diffuse plane of albedo 0.5 (50 m), direct light only.
static void lt_scene(Scene* s) {
    empty_scene(s);
    scene_colls_default(s);
    s->render.max_bounces = 0;
    int pl = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    s->objects[pl].scale = v3(50, 50, 1);
    s->objects[pl].color[0] = s->objects[pl].color[1] = s->objects[pl].color[2] = 0.5f;
}

static int lt_light(Scene* s, int type, vec3 at, float power) {
    int li = scene_add_light_type(s, at, type);
    s->objects[li].light_power_w = power;
    s->objects[li].light_radius = 0.0f;
    return li;
}

// Mean color of the 8 x 8 image an orthographic camera 10 cm wide sees around (x, y) on the plane.
static bool lt_mean(Scene* s, float x, float y, int spp, bool gpu, float out[3]) {
    RenderCamera cam = cam_down(v3(x, y, 0.5f), 0.05f, 8, 8);
    float* img = gpu ? gpu_image(s, &cam, spp, NULL) : cpu_image(s, &cam, spp);
    if (!img) return false;
    region_mean(img, 8, 0, 0, 8, 8, out);
    free(img);
    return true;
}

typedef struct LtRef {
    char name[64];
    float x;
    float rgb[3];
} LtRef;

static int lt_read_refs(LtRef* refs, int cap) {
    char path[1024];
    snprintf(path, sizeof path, "%s/tests/data/lighting/cycles_lighting.txt", TLENDER_SOURCE_DIR);
    FILE* f = tl_fopen(path, "r");
    CHECK(f != NULL, "referências do Cycles: %s", path);
    if (!f) return 0;
    char line[256];
    int n = 0;
    while (fgets(line, sizeof line, f) && n < cap) {
        if (line[0] == '#') continue;
        LtRef* r = &refs[n];
        char key[96];
        if (sscanf(line, "%95s %f %f %f", key, &r->rgb[0], &r->rgb[1], &r->rgb[2]) != 4) continue;
        char* at = strchr(key, '@');
        if (!at) continue;
        *at = '\0';
        snprintf(r->name, sizeof r->name, "%s", key);
        r->x = (float)atof(at + 1);
        n++;
    }
    fclose(f);
    return n;
}

static const LtRef* lt_ref(const LtRef* refs, int n, const char* name, float x) {
    for (int i = 0; i < n; i++)
        if (strcmp(refs[i].name, name) == 0 && fabsf(refs[i].x - x) < 1e-4f) return &refs[i];
    return NULL;
}

// Compares the scene's image at (x, y) on both devices with Cycles' value: relative tol, or abs_tol for dark values.
static void lt_compare(Scene* s, const LtRef* refs, int n, const char* name, float x, float y, int spp, float tol,
                       float abs_tol) {
    char key[64];
    snprintf(key, sizeof key, "%s", name);
    const LtRef* r = lt_ref(refs, n, key, x);
    CHECK(r != NULL, "referência %s@%g", name, x);
    if (!r) return;
    for (int dev = 0; dev < 2; dev++) {
        float m[3];
        if (!lt_mean(s, x, y, spp, dev == 1, m)) continue;
        bool ok = true;
        for (int k = 0; k < 3; k++) {
            float e = r->rgb[k], d = fabsf(m[k] - e);
            if (d > tol * e && d > abs_tol) ok = false;
        }
        CHECK(ok, "%s@%g (%s): %.4f %.4f %.4f, Cycles %.4f %.4f %.4f", name, x, dev ? "GPU" : "CPU", m[0], m[1], m[2],
              r->rgb[0], r->rgb[1], r->rgb[2]);
    }
}

// --- Cycles references ---------------------------------------------------------------------------------------------------

static void test_lighting_cycles(void) {
    printf("iluminação: temperatura, exposição, spread, normalize, IES e linking contra o Cycles 5.1\n");
    static LtRef refs[128];
    int n = lt_read_refs(refs, 128);
    if (!n) return;
    static Scene s;
    char path[1024];

    lt_scene(&s);
    int l = lt_light(&s, LIGHT_POINT, v3(0, 0, 2), 1000.0f);
    s.objects[l].lx.use_temperature = true;
    s.objects[l].lx.temperature = 3000.0f;
    lt_compare(&s, refs, n, "temperature3000", 0, 0, 16, 0.005f, 1e-4f);
    s.objects[l].lx.temperature = 9000.0f;
    s.objects[l].light_color[0] = 0.5f;
    lt_compare(&s, refs, n, "temperature9000_color", 0, 0, 16, 0.005f, 1e-4f);
    s.objects[l].lx.use_temperature = false;
    s.objects[l].light_color[0] = 1.0f;
    s.objects[l].lx.exposure = 1.5f;
    lt_compare(&s, refs, n, "exposure1.5", 0, 0, 16, 0.005f, 1e-4f);
    scene_clear(&s);

    static const int spreads[] = { 180, 120, 90, 60, 30, 10 };
    static const float xs[] = { 0.0f, 0.4f, 0.8f, 1.5f };
    for (int k = 0; k < 6; k++) {
        lt_scene(&s);
        l = lt_light(&s, LIGHT_AREA, v3(0, 0, 1), 100.0f);
        s.objects[l].light_size = 1.0f;
        s.objects[l].lx.spread = TL_DEG2RAD((float)spreads[k]);
        char name[32];
        snprintf(name, sizeof name, "spread%d", spreads[k]);
        for (int x = 0; x < 4; x++) lt_compare(&s, refs, n, name, xs[x], 0, 256, 0.025f, 0.01f);
        scene_clear(&s);
    }

    lt_scene(&s);
    l = lt_light(&s, LIGHT_AREA, v3(0, 0, 1), 100.0f);
    s.objects[l].light_size = 2.0f;
    s.objects[l].lx.normalize = false;
    lt_compare(&s, refs, n, "area_unnormalized", 0, 0, 128, 0.01f, 1e-4f);
    lt_compare(&s, refs, n, "area_unnormalized", 1.5f, 0, 128, 0.01f, 1e-4f);
    s.objects[l].lx.normalize = true; // the same 2 m square, normalized: E = P / A x 4 F (analytic)
    {
        float m[3], e = (float)(0.5 / TL_PI * 100.0 / 4.0 * 4.0 * rect_corner_factor(1.0, 1.0, 1.0));
        if (lt_mean(&s, 0, 0, 128, false, m)) CHECK(fabsf(m[0] - e) < 0.01f * e, "área de 2 m normalizada: %.4f, analítico %.4f", m[0], e);
    }
    scene_clear(&s);
    lt_scene(&s);
    l = lt_light(&s, LIGHT_POINT, v3(0, 0, 2), 100.0f);
    s.objects[l].light_radius = 0.2f;
    s.objects[l].lx.normalize = false;
    lt_compare(&s, refs, n, "point_unnormalized", 0, 0, 128, 0.02f, 1e-4f); // Blender 5's Soft Falloff: ~1%
    scene_clear(&s);

    // IES profiles: Cycles' IES Texture output (candela x 4 pi / 177.83) into the strength, not normalized
    static const char* const ies[2] = { "sym", "quad" };
    static const float ixs[] = { 0.0f, 0.7f, 1.4f, 2.5f, 4.0f };
    for (int k = 0; k < 2; k++) {
        lt_scene(&s);
        l = lt_light(&s, LIGHT_POINT, v3(0, 0, 2), 1000.0f);
        snprintf(path, sizeof path, "%s/tests/data/lighting/%s.ies", TLENDER_SOURCE_DIR, ies[k]);
        s.objects[l].lx.ies = lighting_file_add(&s.lighting, path, LIGHT_FILE_IES) + 1;
        s.objects[l].lx.ies_normalize = false;
        char name[32];
        snprintf(name, sizeof name, "ies_%s", ies[k]);
        for (int x = 0; x < 5; x++) lt_compare(&s, refs, n, name, ixs[x], 0, 16, 0.01f, 0.01f);
        if (k == 1) {
            lt_compare(&s, refs, n, "ies_quad_y0.7", 0.5f, 0.7f, 16, 0.01f, 0.01f);
            lt_compare(&s, refs, n, "ies_quad_y1.4", 0.5f, 1.4f, 16, 0.01f, 0.01f);
        }
        scene_clear(&s);
    }

    // Light linking: a receiver collection with another plane (Include: the floor gets nothing; Exclude: it is lit);
    // the floor itself excluded
    lt_scene(&s);
    l = lt_light(&s, LIGHT_POINT, v3(0, 0, 2), 1000.0f);
    int other = scene_add_primitive(&s, PRIM_PLANE, v3(10, 10, -5));
    int rc = scene_coll_new(&s, 0, "Receivers");
    scene_coll_move_object(&s, other, rc);
    s.objects[l].lx.receivers = rc + 1;
    lt_compare(&s, refs, n, "link_include_other", 0, 0, 16, 0.005f, 1e-4f);
    s.objects[l].lx.receivers_exclude = true;
    lt_compare(&s, refs, n, "link_exclude_other", 0, 0, 16, 0.005f, 1e-4f);
    scene_coll_link(&s, rc, 0); // the floor (object 0) too
    lt_compare(&s, refs, n, "link_exclude_floor", 0, 0, 16, 0.005f, 1e-4f);
    scene_clear(&s);
    // Shadow linking: a cube between the light and the floor; excluded from the blockers it casts no shadow
    lt_scene(&s);
    l = lt_light(&s, LIGHT_POINT, v3(0, 0, 2), 1000.0f);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 1));
    s.objects[cube].scale = v3(0.25f, 0.25f, 0.25f);
    lt_compare(&s, refs, n, "shadow_blocked", 0, 0, 16, 0.005f, 1e-4f);
    int bc = scene_coll_new(&s, 0, "Blockers");
    scene_coll_move_object(&s, cube, bc);
    s.objects[l].lx.blockers = bc + 1;
    s.objects[l].lx.blockers_exclude = true;
    lt_compare(&s, refs, n, "shadow_unblocked", 0, 0, 16, 0.005f, 1e-4f);
    s.objects[l].lx.blockers = 0;
    s.objects[l].lx.cast_shadow = false;
    lt_compare(&s, refs, n, "shadow_off", 0, 0, 16, 0.005f, 1e-4f);
    scene_clear(&s);
}

// --- Units, colors -----------------------------------------------------------------------------------------------------

static void test_lighting_units(void) {
    printf("iluminação: temperatura de cor, unidades e conversões\n");
    // Blender 5.1's light.temperature_color
    static const struct { float t, rgb[3]; } bb[] = {
        { 800, { 5.413859f, 0.0f, 0.0f } },          { 2000, { 2.520095f, 0.646851f, 0.020413f } },
        { 2700, { 1.935077f, 0.803531f, 0.191721f } }, { 4000, { 1.414116f, 0.923642f, 0.533674f } },
        { 6500, { 1.042552f, 0.984053f, 1.035272f } }, { 10000, { 0.871384f, 0.994925f, 1.430509f } },
        { 20000, { 0.826295f, 0.994508f, 1.566308f } },
    };
    bool ok = true;
    for (int i = 0; i < (int)(sizeof bb / sizeof bb[0]); i++) {
        float c[3];
        lighting_blackbody(bb[i].t, c);
        for (int k = 0; k < 3; k++)
            if (fabsf(c[k] - bb[i].rgb[k]) > 2e-4f * fmaxf(1.0f, bb[i].rgb[k])) {
                ok = false;
                printf("  %.0f K: %.6f %.6f %.6f\n", bb[i].t, c[0], c[1], c[2]);
            }
    }
    CHECK(ok, "corpo negro igual ao temperature_color do Blender (800 a 20000 K)");
    static const int types[4] = { LIGHT_POINT, LIGHT_SUN, LIGHT_SPOT, LIGHT_AREA };
    ok = true;
    for (int t = 0; t < 4; t++)
        for (int u = 0; u < LUNIT_COUNT; u++) {
            double v = lighting_watts_to_unit(250.0, u, types[t], 2.0);
            double w = lighting_unit_to_watts(v, u, types[t], 2.0);
            if (fabs(w - 250.0) > 1e-6 * 250.0) ok = false;
        }
    CHECK(ok, "unidades: watts -> unidade -> watts em todos os tipos");
    CHECK(fabs(lighting_watts_to_unit(1.0, LUNIT_LUMEN, LIGHT_POINT, 0) - 683.0) < 1e-9, "1 W = 683 lm");
    CHECK(fabs(lighting_watts_to_unit(10.0, LUNIT_LUMEN, LIGHT_SUN, 0) - 6830.0) < 1e-9, "sol de 10 W/m² = 6830 lux");
    CHECK(fabs(lighting_watts_to_unit(4.0 * TL_PI, LUNIT_CANDELA, LIGHT_POINT, 0) - 683.0) < 1e-6, "4 pi W = 683 cd");
    CHECK(fabs(lighting_watts_to_unit(2.5 / 683.0 * 8.0, LUNIT_EV, LIGHT_SUN, 0) - 3.0) < 1e-9, "EV100 de 20 lux = 3");
    static Scene s;
    scene_init_empty(&s);
    int l = scene_add_light_type(&s, v3(0, 0, 1), LIGHT_AREA);
    s.objects[l].light_size = 2.0f;
    s.objects[l].scale = v3(1.5f, 1, 1);
    CHECK(fabsf(lighting_light_area(&s.objects[l]) - 6.0f) < 1e-5f, "área com a escala do objeto (%.3f)", lighting_light_area(&s.objects[l]));
    s.objects[l].lx.exposure = 2.0f;
    CHECK(fabsf(lighting_light_power(&s.objects[l]) - 4000.0f) < 1e-3f, "exposição 2: 4x a potência");
    scene_clear(&s);
}

// --- IES and gobos -------------------------------------------------------------------------------------------------------

static void test_lighting_ies_gobo(void) {
    printf("iluminação: perfis IES e gobos\n");
    char path[1024], err[256] = "";
    snprintf(path, sizeof path, "%s/tests/data/lighting/quad.ies", TLENDER_SOURCE_DIR);
    IesProfile p;
    CHECK(ies_load(path, &p, err, sizeof err), "IES lido: %s", err);
    // one quadrant (0, 45, 90) mirrored to 0..360: 0 45 90 135 180 225 270 315 360
    CHECK(p.h_count == 9 && p.v_count == 7, "quadrante espelhado: %d x %d", p.h_count, p.v_count);
    CHECK(fabsf(p.peak - 1600.0f * 0.0706650768394f) < 1e-3f, "pico = 800 cd x 2 x 4 pi / 177,83 (%.3f)", p.peak);
    CHECK(fabsf(ies_eval(&p, v3(0, 0, -1)) - p.peak) < 1e-3f, "direto para baixo: o pico");
    float a = ies_eval(&p, v3(1, 0, -1)), b = ies_eval(&p, v3(-1, 0, -1)), c = ies_eval(&p, v3(0, 1, -1));
    CHECK(fabsf(a - b) < 1e-4f, "simétrico em X (%.4f x %.4f)", a, b);
    CHECK(fabsf(a - c) > 1.0f, "o horizontal muda a intensidade (%.4f x %.4f)", a, c);
    CHECK(ies_eval(&p, v3(0, 0, 1)) == 0.0f, "para cima: nada (o perfil acaba em 90 graus)");
    float* tab = malloc(sizeof(float) * (size_t)ies_table_size(&p));
    ies_table_write(&p, tab, 1.0f / p.peak);
    int hn = 0;
    memcpy(&hn, tab, sizeof hn);
    CHECK(hn == 9 && fabsf(tab[ies_table_size(&p) - 1] * p.peak - p.value[p.h_count * p.v_count - 1]) < 1e-4f, "tabela do kernel");
    free(tab);
    ies_free(&p);
    CHECK(!ies_parse("IESNA:LM-63-2002\nsem tilt\n", 26, &p, err, sizeof err), "sem TILT recusado (%s)", err);
    const char* bad = "IESNA:LM-63-2002\nTILT=NONE\n1 1000 1 3 1 3 2 0 0 0\n1 1 50\n0 45 90\n0\n10 5";
    CHECK(!ies_parse(bad, strlen(bad), &p, err, sizeof err), "tipo A recusado");

    int w = 0, h = 0;
    uint8_t* px = NULL;
    char key[64];
    lighting_gobo_key(key, sizeof key, GOBO_BLINDS, 6, 0.0f);
    CHECK(lighting_gobo_pixels(key, &w, &h, &px) && w == 256 && h == 256, "gobo gerado %dx%d", w, h);
    if (px) {
        int dark = 0, lit = 0;
        for (int i = 0; i < w * h; i++) {
            if (px[i * 4] < 64) dark++;
            else lit++;
        }
        CHECK(dark > w * h / 5 && lit > w * h / 3, "persiana: claro %d, escuro %d", lit, dark);
        free(px);
    }
    CHECK(!lighting_gobo_pixels("gobo:99:1:0", &w, &h, &px), "padrão inexistente recusado");

    // A spot through the blinds: stripes on the floor, the same on both devices
    static Scene s;
    lt_scene(&s);
    int l = lt_light(&s, LIGHT_SPOT, v3(0, 0, 2), 1000.0f);
    s.objects[l].light_spot_size = TL_DEG2RAD(60.0f);
    s.objects[l].light_spot_blend = 0.0f;
    s.objects[l].lx.gobo = lighting_file_add(&s.lighting, key, LIGHT_FILE_GOBO) + 1;
    RenderCamera cam = cam_down(v3(0, 0, 0.5f), 1.0f, 64, 64);
    float* ci = cpu_image(&s, &cam, 16);
    float* gi = gpu_image(&s, &cam, 16, NULL);
    if (ci) {
        float lo = 1e9f, hi = 0.0f;
        for (int y = 8; y < 56; y++) {
            float m[3];
            region_mean(ci, 64, 28, y, 36, y + 1, m);
            lo = fminf(lo, m[0]);
            hi = fmaxf(hi, m[0]);
        }
        CHECK(lo < 0.1f * hi && hi > 1.0f, "faixas da persiana no chão (linhas %.3f .. %.3f)", lo, hi);
    }
    if (ci && gi) {
        float ma = image_mean(ci, 64, 64), mb = image_mean(gi, 64, 64);
        CHECK(fabsf(ma - mb) <= 0.01f * ma, "gobo: CPU %.4f x GPU %.4f", ma, mb);
    }
    free(ci);
    free(gi);
    // IES normalized: the brightest direction gets the plain intensity (point of 1000 W at 2 m, straight down)
    snprintf(path, sizeof path, "%s/tests/data/lighting/sym.ies", TLENDER_SOURCE_DIR);
    s.objects[l].light_type = LIGHT_POINT;
    s.objects[l].lx.gobo = 0;
    s.objects[l].lx.ies = lighting_file_add(&s.lighting, path, LIGHT_FILE_IES) + 1;
    float m[3];
    if (lt_mean(&s, 0, 0, 16, false, m))
        CHECK(fabsf(m[0] - 3.16628f) < 0.01f, "IES normalizado: pico = intensidade sem perfil (%.4f)", m[0]);
    scene_clear(&s);
}

// --- Linking sets --------------------------------------------------------------------------------------------------------

static void test_lighting_link_sets(void) {
    printf("iluminação: conjuntos de light e shadow linking\n");
    static Scene s;
    scene_init_empty(&s);
    scene_colls_default(&s);
    int a = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0)), b = scene_add_primitive(&s, PRIM_CUBE, v3(3, 0, 0));
    int c = scene_add_primitive(&s, PRIM_CUBE, v3(6, 0, 0));
    int l1 = scene_add_light(&s, v3(0, 0, 5)), l2 = scene_add_light(&s, v3(3, 0, 5)), l3 = scene_add_light(&s, v3(6, 0, 5));
    int ca = scene_coll_new(&s, 0, "A"), cb = scene_coll_new(&s, 0, "B");
    scene_coll_move_object(&s, a, ca);
    scene_coll_move_object(&s, b, cb);
    s.objects[l1].lx.receivers = ca + 1; // l1 lights only a
    s.objects[l2].lx.receivers = cb + 1; // l2 lights everything but b
    s.objects[l2].lx.receivers_exclude = true;
    LightLinkSets ls;
    CHECK(lighting_link_sets(&s, &ls), "conjuntos feitos");
    bool ok = true;
    for (int o = 0; o < s.object_count; o++)
        for (int e = 0; e < s.object_count; e++)
            if ((((ls.light_mask[e] >> ls.light_set[o]) & 1u) != 0) != lighting_links(&s, e, o)) ok = false;
    CHECK(ok, "as máscaras dizem o mesmo que lighting_links em todos os pares");
    CHECK(lighting_links(&s, l1, a) && !lighting_links(&s, l1, b) && !lighting_links(&s, l1, c), "l1: só a");
    CHECK(lighting_links(&s, l2, a) && !lighting_links(&s, l2, b) && lighting_links(&s, l2, c), "l2: todos menos b");
    CHECK(ls.light_mask[l3] == 0xFFFFFFFFu && ls.any_light && !ls.any_shadow, "l3 sem linking: todos (%d conjuntos)", ls.nlight_sets);
    CHECK(ls.light_set[a] != ls.light_set[b] && ls.light_set[b] != ls.light_set[c], "a, b e c em conjuntos diferentes");
    lighting_link_sets_free(&ls);
    // Removing collection A: l1's receivers go (it lights everything again)
    scene_coll_remove(&s, ca);
    CHECK(s.objects[l1].lx.receivers == 0 && s.objects[l2].lx.receivers > 0 &&
              strcmp(scene_coll_name(&s, s.objects[l2].lx.receivers - 1), "B") == 0,
          "remover a coleção: l1 sem receptores, l2 ainda em B");
    scene_clear(&s);
}

// --- Light channels and the mixer ---------------------------------------------------------------------------------------

// Two lights over the floor; renders `spp` samples and returns the combined image and the channels.
static bool lt_channels(Scene* s, const RenderCamera* cam, int spp, bool gpu, bool live, float** img, float** ch, LightAovMap* map) {
    char err[256] = "";
    size_t px = (size_t)cam->width * cam->height;
    *img = malloc(px * 12);
    *ch = NULL;
    if (gpu) {
        if (!g_gpu_ok) return false;
        render_next_build_live(live);
        GpuRenderJob* j = gpu_render_start_ex(&g_gpu, s, cam, spp, err, sizeof err);
        if (!j) return false;
        gpu_render_wait(j);
        gpu_render_read(j, *img, NULL, NULL);
        gpu_render_channel_map(j, map);
        int n = gpu_render_channel_count(j);
        if (n > 0) {
            *ch = malloc(px * 12 * (size_t)n);
            gpu_render_read_channels(j, *ch);
        }
        gpu_render_free(j);
    } else {
        render_next_build_live(live);
        RenderJob* j = render_start_ex(s, cam, spp, 0, err, sizeof err);
        if (!j) return false;
        RenderStatus st;
        wait_render(j, &st);
        render_read(j, *img, NULL, NULL);
        render_channel_map(j, map);
        int n = render_channel_count(j);
        if (n > 0) {
            *ch = malloc(px * 12 * (size_t)n);
            render_read_channels(j, *ch);
        }
        render_free(j);
    }
    return true;
}

static void test_lighting_channels(void) {
    printf("iluminação: canais de luz (grupos, por luz) e o mixer\n");
    static Scene s;
    lt_scene(&s);
    s.render.max_bounces = 4;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.05f;
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0.5f));
    s.objects[cube].scale = v3(0.5f, 0.5f, 0.5f);
    int key = lt_light(&s, LIGHT_AREA, v3(2, -1, 2), 300.0f), fill = lt_light(&s, LIGHT_POINT, v3(-2, -1, 1.5f), 400.0f);
    lighting_aim(&s, key, &(vec3){ 0, 0, 0.5f });
    s.objects[fill].light_color[0] = 0.4f; // a blue fill
    s.objects[fill].light_color[1] = 0.6f;
    int gk = lighting_group_add(&s.lighting, "Key"), gf = lighting_group_add(&s.lighting, "Fill");
    s.objects[key].lx.group = gk + 1;
    s.objects[fill].lx.group = gf + 1;
    s.lighting.world_group = 0;
    s.lighting.mix_mode = LMIX_GROUPS;
    RenderCamera cam = cam_down(v3(0, 0, 3), 1.6f, 48, 48);
    size_t px = 48 * 48;
    for (int dev = 0; dev < 2; dev++) {
        float *img = NULL, *ch = NULL;
        LightAovMap map;
        if (!lt_channels(&s, &cam, 64, dev == 1, false, &img, &ch, &map)) {
            free(img);
            continue;
        }
        const char* d = dev ? "GPU" : "CPU";
        CHECK(map.mode == LMIX_GROUPS && map.count == 2 && ch, "%s: dois canais (grupos Key e Fill)", d);
        if (ch && map.count == 2) {
            // the identity mix gives the image back; muting both leaves the World's light
            float k[TL_MAX_LIGHT_GROUPS][3], rest = 1.0f;
            lighting_mix_factors(&s, &map, k, &rest);
            CHECK(lighting_mix_is_identity(map.count, k, rest), "%s: mixer neutro", d);
            double sum_ch = 0, sum_img = 0;
            for (size_t p = 0; p < px * 3; p++) {
                sum_img += img[p];
                sum_ch += ch[p] + ch[px * 3 + p];
            }
            CHECK(sum_ch < sum_img && sum_ch > 0.8 * sum_img, "%s: os canais têm quase toda a luz (%.1f de %.1f)", d, sum_ch, sum_img);
            // Key x 2 in the mixer = rendering the key light at twice its power
            s.lighting.groups[gk].exposure = 1.0f;
            lighting_mix_factors(&s, &map, k, &rest);
            float* mixed = malloc(px * 12);
            memcpy(mixed, img, px * 12);
            lighting_mix_apply(mixed, ch, px, map.count, k, rest);
            s.lighting.groups[gk].exposure = 0.0f;
            s.objects[key].light_power_w *= 2.0f;
            float* ref = dev ? gpu_image(&s, &cam, 64, NULL) : cpu_image(&s, &cam, 64);
            s.objects[key].light_power_w /= 2.0f;
            if (ref) {
                float mm = image_mean(mixed, 48, 48), mr = image_mean(ref, 48, 48);
                CHECK(fabsf(mm - mr) <= 0.03f * mr, "%s: Key +1 EV no mixer %.4f x render com o dobro %.4f", d, mm, mr);
            }
            free(ref);
            // solo Fill: only its channel
            s.lighting.groups[gf].solo = true;
            lighting_mix_factors(&s, &map, k, &rest);
            s.lighting.groups[gf].solo = false;
            memcpy(mixed, img, px * 12);
            lighting_mix_apply(mixed, ch, px, map.count, k, rest);
            bool same = true;
            for (size_t p = 0; p < px * 3; p++)
                if (fabsf(mixed[p] - ch[px * 3 + p]) > 1e-5f) same = false;
            CHECK(rest == 0.0f && same, "%s: solo do Fill = o canal dele", d);
            free(mixed);
        }
        free(img);
        free(ch);
    }

    // A channel per light rendered white (the live mix): mixing gives the colored render back
    float* plain = cpu_image(&s, &cam, 64);
    for (int dev = 0; dev < 2; dev++) {
        float *img = NULL, *ch = NULL;
        LightAovMap map;
        if (!lt_channels(&s, &cam, 64, dev == 1, true, &img, &ch, &map)) {
            free(img);
            continue;
        }
        const char* d = dev ? "GPU" : "CPU";
        CHECK(map.mode == LMIX_LIGHTS && map.count == 2 && ch, "%s: ao vivo, um canal por luz (%d)", d, map.count);
        if (ch && map.count == 2 && plain) {
            float k[TL_MAX_LIGHT_GROUPS][3], rest = 1.0f;
            lighting_mix_factors(&s, &map, k, &rest);
            CHECK(fabsf(k[1][0] - 0.4f) < 1e-5f && fabsf(k[1][2] - 1.0f) < 1e-5f, "%s: o fator do Fill é a cor dele", d);
            lighting_mix_apply(img, ch, px, map.count, k, rest);
            float r0[3], r1[3];
            region_mean(img, 48, 0, 0, 48, 48, r0);
            region_mean(plain, 48, 0, 0, 48, 48, r1);
            bool close = true;
            for (int c = 0; c < 3; c++)
                if (fabsf(r0[c] - r1[c]) > 0.03f * r1[c]) close = false;
            CHECK(close, "%s: mix ao vivo %.4f %.4f %.4f = render normal %.4f %.4f %.4f", d, r0[0], r0[1], r0[2], r1[0], r1[1], r1[2]);
            // turning the key off in the live mix: only the fill and the World
            s.objects[key].hide_render = true;
            lighting_mix_factors(&s, &map, k, &rest);
            s.objects[key].hide_render = false;
            CHECK(k[0][0] == 0.0f && k[0][1] == 0.0f && k[1][1] > 0.0f, "%s: luz desligada = fator 0", d);
        }
        free(img);
        free(ch);
    }
    free(plain);
    // Bake: the group gains go into the lights
    s.lighting.groups[gk].exposure = 1.0f;
    s.lighting.groups[gf].tint[2] = 0.5f;
    float before = s.objects[key].light_power_w;
    lighting_mix_bake(&s);
    CHECK(fabsf(s.objects[key].light_power_w - 2.0f * before) < 1e-3f && fabsf(s.objects[fill].light_color[2] - 0.5f) < 1e-6f &&
              s.lighting.groups[gk].exposure == 0.0f,
          "aplicar o mixer: a potência e a cor ficam nas luzes");
    scene_clear(&s);
}

// --- Portals -------------------------------------------------------------------------------------------------------------

// A closed room (a box seen from inside) with an opening in the ceiling and a white World: the floor's light comes
// through the opening. A portal over it gives the same image with less noise.
static void test_lighting_portal(void) {
    printf("iluminação: portais do mundo\n");
    static Scene s;
    empty_scene(&s);
    s.render.max_bounces = 0;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
    int floor = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[floor].scale = v3(2, 2, 1);
    s.objects[floor].color[0] = s.objects[floor].color[1] = s.objects[floor].color[2] = 0.5f;
    // walls and a ceiling with a 1 x 1 m hole: four slabs around it
    static const float slabs[][6] = {
        { 0, 2, 1.5f, 2, 0.05f, 1.5f },  { 0, -2, 1.5f, 2, 0.05f, 1.5f }, { 2, 0, 1.5f, 0.05f, 2, 1.5f },
        { -2, 0, 1.5f, 0.05f, 2, 1.5f }, { 1.25f, 0, 3, 0.75f, 2, 0.05f }, { -1.25f, 0, 3, 0.75f, 2, 0.05f },
        { 0, 1.25f, 3, 0.5f, 0.75f, 0.05f }, { 0, -1.25f, 3, 0.5f, 0.75f, 0.05f },
    };
    for (int i = 0; i < 8; i++) {
        int c = scene_add_primitive(&s, PRIM_CUBE, v3(slabs[i][0], slabs[i][1], slabs[i][2]));
        s.objects[c].scale = v3(slabs[i][3], slabs[i][4], slabs[i][5]);
    }
    // The floor's center sees the opening: E = L pi F, radiance 1; through the slab the 1 x 1 m square at its top (3.05 m)
    // limits the rays (F of 4 corner squares)
    float expected = (float)(0.5 / TL_PI * TL_PI * 4.0 * rect_corner_factor(0.5, 0.5, 3.05));
    float m0[3] = { 0 }, m1[3] = { 0 };
    RenderCamera cam = cam_down(v3(0, 0, 0.5f), 0.05f, 8, 8);
    float* a = cpu_image(&s, &cam, 512);
    if (a) region_mean(a, 8, 0, 0, 8, 8, m0);
    int p = lt_light(&s, LIGHT_AREA, v3(0, 0, 2.94f), 0.0f);
    s.objects[p].light_size = 1.0f;
    s.objects[p].lx.portal = true;
    for (int dev = 0; dev < 2; dev++) {
        float* b = dev ? gpu_image(&s, &cam, 512, NULL) : cpu_image(&s, &cam, 512);
        if (!b) continue;
        region_mean(b, 8, 0, 0, 8, 8, m1);
        CHECK(fabsf(m1[0] - expected) < 0.02f * expected, "%s com portal: %.4f, analítico %.4f (sem portal %.4f)",
              dev ? "GPU" : "CPU", m1[0], expected, m0[0]);
        free(b);
    }
    // the noise: per pixel deviation with 16 samples, with and without the portal
    float* noisy0 = NULL;
    s.objects[p].lx.portal = false;
    s.objects[p].hide_render = true;
    noisy0 = cpu_image(&s, &cam, 16);
    s.objects[p].lx.portal = true;
    s.objects[p].hide_render = false;
    float* noisy1 = cpu_image(&s, &cam, 16);
    if (noisy0 && noisy1) {
        double e0 = 0, e1 = 0;
        for (int i = 0; i < 64; i++) {
            e0 += (noisy0[i * 3] - expected) * (noisy0[i * 3] - expected);
            e1 += (noisy1[i * 3] - expected) * (noisy1[i * 3] - expected);
        }
        CHECK(e1 < 0.5 * e0, "portal reduz o ruído (erro %.5f contra %.5f)", sqrt(e1 / 64), sqrt(e0 / 64));
    }
    free(a);
    free(noisy0);
    free(noisy1);
    scene_clear(&s);
}

// --- Placement, aiming, presets and rigs ---------------------------------------------------------------------------------

static void test_lighting_placement(void) {
    printf("iluminação: mirar, orbitar, posicionar o realce, presets e rigs\n");
    vec3 from = v3(3, -2, 4), to = v3(0, 1, 0.5f);
    mat4 r = mat4_euler_xyz(lighting_look_rotation(from, to));
    vec3 aim = v3_scale(v3(r.m[8], r.m[9], r.m[10]), -1.0f);
    CHECK(v3_dot(aim, v3_norm(v3_sub(to, from))) > 0.99999f, "olhar para: -Z aponta para o alvo");
    CHECK(fabsf(r.m[2]) < 1e-5f, "olhar para: o X da luz fica nivelado");
    vec3 o = lighting_orbit(from, to, 0.7f, 0.2f);
    CHECK(fabsf(v3_len(v3_sub(o, to)) - v3_len(v3_sub(from, to))) < 1e-4f, "orbitar mantém a distância");
    vec3 top = lighting_orbit(from, to, 0.0f, 3.0f);
    CHECK((top.z - to.z) / v3_len(v3_sub(top, to)) < sinf(TL_DEG2RAD(89.5f)), "orbitar não passa do zênite");
    // Highlight placement: a mirror on the floor seen from the eye: the light goes along the reflection
    vec3 eye = v3(0, -4, 2), P = v3(0, 0, 0), N = v3(0, 0, 1);
    vec3 L = lighting_place_position(eye, P, N, 3.0f, true);
    vec3 vin = v3_norm(v3_sub(P, eye)), vout = v3_norm(v3_sub(L, P));
    CHECK(fabsf(vout.z + vin.z) < 1e-5f && fabsf(vout.y - vin.y) < 1e-5f && fabsf(v3_len(v3_sub(L, P)) - 3.0f) < 1e-4f,
          "realce: lei da reflexão (%.3f %.3f %.3f)", L.x, L.y, L.z);
    vec3 D = lighting_place_position(eye, P, N, 2.0f, false);
    CHECK(fabsf(D.z - 2.0f) < 1e-5f && fabsf(D.x) < 1e-6f, "difuso: ao longo da normal");

    static Scene s;
    scene_init_empty(&s);
    scene_colls_default(&s);
    for (int pr = 0; pr < LPRESET_COUNT; pr++) {
        vec3 t = v3(0, 0, 1);
        int i = lighting_add_preset(&s, pr, v3(2, -2, 3), &t);
        CHECK(i >= 0 && s.objects[i].type == OBJ_LIGHT, "preset %s", lighting_preset_name(pr));
        if (i >= 0 && s.objects[i].light_type != LIGHT_SUN) {
            scene_update_world(&s);
            mat4 m = object_matrix(&s.objects[i]);
            vec3 dir = v3_norm(v3_scale(v3(m.m[8], m.m[9], m.m[10]), -1.0f));
            CHECK(v3_dot(dir, v3_norm(v3_sub(t, v3(2, -2, 3)))) > 0.9999f, "%s mira o alvo", lighting_preset_name(pr));
        }
    }
    int before = s.object_count;
    for (int rg = 0; rg < LRIG_COUNT; rg++) {
        int out[8];
        int n = lighting_add_rig(&s, rg, v3(0, 0, 1), 0.5f, v3(0, -1, 0), out, 8);
        CHECK(n >= 2 && n <= 5, "rig %s: %d luzes", lighting_rig_name(rg), n);
        bool groups = true, coll = true;
        for (int k = 0; k < n && k < 8; k++) {
            if (s.objects[out[k]].lx.group <= 0) groups = false;
            int cs[4];
            int nc = scene_object_colls(&s, out[k], cs, 4);
            if (nc < 1 || cs[0] <= 0) coll = false;
        }
        CHECK(groups && coll, "rig %s: grupos de luz e uma coleção própria", lighting_rig_name(rg));
    }
    CHECK(s.object_count > before && lighting_group_find(&s.lighting, "Key") >= 0, "grupo Key reaproveitado entre os rigs");
    // The three-point rig renders: the subject lit from the key side brighter than from the fill side
    scene_clear(&s);
    scene_init_empty(&s);
    scene_colls_default(&s);
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.0f;
    int sp = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0));
    (void)sp;
    int out[8];
    lighting_add_rig(&s, LRIG_THREE_POINT, v3(0, 0, 0), 1.0f, v3(0, -1, 0), out, 8);
    scene_update_world(&s);
    RenderCamera cam;
    memset(&cam, 0, sizeof cam);
    cam.pos = v3(0, -6, 0);
    cam.fwd = v3(0, 1, 0);
    cam.right = v3(1, 0, 0);
    cam.up = v3(0, 0, 1);
    cam.half_w = cam.half_h = 0.25f;
    cam.width = cam.height = 32;
    float* img = cpu_image(&s, &cam, 32);
    if (img) {
        float left[3], right[3];
        region_mean(img, 32, 6, 10, 14, 22, left);
        region_mean(img, 32, 18, 10, 26, 22, right);
        // positive azimuths are to the viewer's left: the key lights the left half more
        CHECK(left[0] > 1.5f * right[0] && right[0] > 0.0f, "três pontos: lado da principal %.3f, do preenchimento %.3f", left[0], right[0]);
    }
    free(img);
    scene_clear(&s);
}

// --- CPU x GPU with everything -------------------------------------------------------------------------------------------

static void test_lighting_parity(void) {
    printf("iluminação: GPU x CPU com IES, gobo, spread, linking, sem sombra e portal\n");
    if (!g_gpu_ok) {
        printf("  (pulado: sem GPU)\n");
        return;
    }
    static Scene s;
    lt_scene(&s);
    s.render.max_bounces = 3;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.3f;
    char path[1024], key[64];
    snprintf(path, sizeof path, "%s/tests/data/lighting/quad.ies", TLENDER_SOURCE_DIR);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0.5f));
    s.objects[cube].scale = v3(0.5f, 0.5f, 0.5f);
    int ies = lt_light(&s, LIGHT_POINT, v3(-1.5f, 0, 2.5f), 1500.0f);
    s.objects[ies].lx.ies = lighting_file_add(&s.lighting, path, LIGHT_FILE_IES) + 1;
    int spot = lt_light(&s, LIGHT_SPOT, v3(1.5f, -1, 3), 2000.0f);
    lighting_aim(&s, spot, &(vec3){ 0, 0, 0 });
    lighting_gobo_key(key, sizeof key, GOBO_LEAVES, 3, 0.1f);
    s.objects[spot].lx.gobo = lighting_file_add(&s.lighting, key, LIGHT_FILE_GOBO) + 1;
    s.objects[spot].lx.use_temperature = true;
    s.objects[spot].lx.temperature = 3200.0f;
    int area = lt_light(&s, LIGHT_AREA, v3(0, 2, 2), 400.0f);
    lighting_aim(&s, area, &(vec3){ 0, 0, 0.5f });
    s.objects[area].lx.spread = TL_DEG2RAD(45.0f);
    s.objects[area].lx.cast_shadow = false;
    int sun = lt_light(&s, LIGHT_SUN, v3(0, 0, 5), 2.0f);
    s.objects[sun].rot = v3(TL_DEG2RAD(30.0f), 0, TL_DEG2RAD(40.0f));
    lighting_gobo_key(key, sizeof key, GOBO_WINDOW, 3, 0.0f);
    s.objects[sun].lx.gobo = lighting_file_add(&s.lighting, key, LIGHT_FILE_GOBO) + 1;
    s.objects[sun].lx.gobo_scale = 2.0f;
    int rc = scene_coll_new(&s, 0, "OnlyCube");
    scene_coll_link(&s, rc, cube);
    s.objects[ies].lx.receivers = rc + 1; // the IES light lights only the cube
    s.objects[spot].lx.blockers = rc + 1; // the spot's shadows: everything but the cube
    s.objects[spot].lx.blockers_exclude = true;
    int portal = lt_light(&s, LIGHT_AREA, v3(0, 0, 4), 0.0f);
    s.objects[portal].light_size = 3.0f;
    s.objects[portal].lx.portal = true;
    RenderCamera cam = cam_down(v3(0, 0, 5), 2.5f, 64, 64);
    float* a = cpu_image(&s, &cam, 128);
    float* b = gpu_image(&s, &cam, 128, NULL);
    if (a && b) {
        float ma = image_mean(a, 64, 64), mb = image_mean(b, 64, 64);
        float worst = 0.0f;
        for (int y = 0; y < 64; y += 8)
            for (int x = 0; x < 64; x += 8) {
                float ra[3], rb[3];
                region_mean(a, 64, x, y, x + 8, y + 8, ra);
                region_mean(b, 64, x, y, x + 8, y + 8, rb);
                for (int k = 0; k < 3; k++) worst = fmaxf(worst, fabsf(ra[k] - rb[k]) / fmaxf(ra[k], 0.05f));
            }
        CHECK(fabsf(ma - mb) <= 0.01f * ma && worst < 0.08f, "brilho médio CPU %.5f x GPU %.5f (pior bloco 8x8: %.3f)", ma, mb, worst);
    }
    free(a);
    free(b);
    scene_clear(&s);
}

// --- Files --------------------------------------------------------------------------------------------------------------

static int lt_find(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (!strcmp(s->objects[i].name, name)) return i;
    return -1;
}

static const char* lt_coll(const Scene* s, int coll_plus_one) {
    return coll_plus_one > 0 ? scene_coll_name(s, coll_plus_one - 1) : "-";
}

// A scene with every lighting setting changed: lights, groups, files, linking and the mixer.
static void lt_file_scene(Scene* s) {
    lt_scene(s);
    int cube = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 1));
    int key = lt_light(s, LIGHT_AREA, v3(2, -2, 3), 250.0f);
    int fill = lt_light(s, LIGHT_POINT, v3(-2, -1, 2), 120.0f);
    int sun = lt_light(s, LIGHT_SUN, v3(0, 0, 6), 3.0f);
    snprintf(s->objects[key].name, sizeof s->objects[key].name, "Key");
    snprintf(s->objects[fill].name, sizeof s->objects[fill].name, "Fill");
    snprintf(s->objects[sun].name, sizeof s->objects[sun].name, "Sun");
    SceneLighting* L = &s->lighting;
    int kg = lighting_group_add(L, "KeyGroup"), fg = lighting_group_add(L, "FillGroup"), wg = lighting_group_add(L, "WorldGroup");
    L->groups[kg].exposure = 0.75f;
    L->groups[fg].tint[1] = 0.5f;
    L->groups[fg].mute = true;
    L->world_group = wg + 1;
    L->mix_mode = LMIX_GROUPS;
    L->unit = LUNIT_LUMEN;
    LightSettings* k = &s->objects[key].lx;
    k->use_temperature = true;
    k->temperature = 3200.0f;
    k->exposure = 0.5f;
    k->normalize = false;
    k->spread = 1.0471975511965976f;
    k->group = kg + 1;
    char gk[128];
    lighting_gobo_key(gk, sizeof gk, GOBO_BLINDS, 8, 0.1f);
    k->gobo = lighting_file_add(L, gk, LIGHT_FILE_GOBO) + 1;
    k->gobo_scale = 2.0f;
    k->solo = true;
    k->has_target = true;
    k->target = v3(0, 0, 1);
    int rc = scene_coll_new(s, 0, "KeyReceivers");
    scene_coll_link(s, rc, cube);
    k->receivers = rc + 1;
    LightSettings* f = &s->objects[fill].lx;
    f->cast_shadow = false;
    f->group = fg + 1;
    int ec = scene_coll_new(s, 0, "FillExcluded");
    scene_coll_link(s, ec, 0);
    f->receivers = ec + 1;
    f->receivers_exclude = true;
    LightSettings* u = &s->objects[sun].lx;
    u->use_temperature = true;
    u->temperature = 5600.0f;
    int bc = scene_coll_new(s, 0, "SunBlockers");
    scene_coll_link(s, bc, cube);
    u->blockers = bc + 1;
    u->blockers_exclude = true;
    scene_colls_update(s);
}

static void test_lighting_tlend(void) {
    printf("iluminação: .tlend v56\n");
    Scene s;
    lt_file_scene(&s);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    CHECK(scene_save_file(&s, &v, "lighting_test.tlend", err, sizeof err), "iluminação: salvar: %s", err);
    Scene b;
    scene_init_empty(&b);
    CHECK(scene_load_file(&b, NULL, "lighting_test.tlend", err, sizeof err), "iluminação: abrir: %s", err);
    tl_remove_file("lighting_test.tlend");
    const SceneLighting *p = &s.lighting, *q = &b.lighting;
    bool same = p->group_count == q->group_count && p->file_count == q->file_count && p->mix_mode == q->mix_mode &&
                p->live_viewport == q->live_viewport && p->unit == q->unit && p->world_group == q->world_group;
    for (int g = 0; same && g < p->group_count; g++)
        same = !strcmp(p->groups[g].name, q->groups[g].name) && p->groups[g].exposure == q->groups[g].exposure &&
               p->groups[g].tint[1] == q->groups[g].tint[1] && p->groups[g].mute == q->groups[g].mute;
    for (int f = 0; same && f < p->file_count; f++)
        same = !strcmp(p->files[f].path, q->files[f].path) && p->files[f].kind == q->files[f].kind;
    CHECK(same, "iluminação: .tlend v56 guarda grupos, arquivos e o mixer");
    int diff = 0;
    for (int i = 0; i < s.object_count; i++) {
        char a[512], c[512];
        light_settings_params(&s.objects[i].lx, a, sizeof a);
        light_settings_params(&b.objects[i].lx, c, sizeof c);
        if (strcmp(a, c)) {
            diff++;
            printf("    %s: %s\n    lido: %s\n", s.objects[i].name, a, c);
        }
    }
    CHECK(diff == 0 && b.object_count == s.object_count, "iluminação: .tlend v56 guarda os ajustes de cada luz (%d diferentes)", diff);
    scene_clear(&s);
    scene_clear(&b);
}

// What tools/lighting_blend_ref.py wrote, read back from a Blender file (made by Blender or by the exporter).
// modern: the version has temperature, exposure and Normalize (4.5+).
static void lt_check_blend(const Scene* d, const char* what, bool modern, bool portal) {
    int key = lt_find(d, "Key"), fill = lt_find(d, "Fill"), sun = lt_find(d, "Sun"), por = lt_find(d, "Portal");
    CHECK(key >= 0 && fill >= 0 && sun >= 0 && (!portal || por >= 0), "%s: as luzes entram", what);
    if (key < 0 || fill < 0 || sun < 0) return;
    const LightSettings *k = &d->objects[key].lx, *f = &d->objects[fill].lx, *u = &d->objects[sun].lx;
    const SceneLighting* L = &d->lighting;
    CHECK(fabsf(k->spread - 1.0471976f) < 1e-4f, "%s: espalhamento da área (%g)", what, k->spread);
    if (modern) {
        CHECK(k->use_temperature && fabsf(k->temperature - 3200.0f) < 0.5f && u->use_temperature &&
                  fabsf(u->temperature - 5600.0f) < 0.5f, "%s: temperatura (%g, %g)", what, k->temperature, u->temperature);
        CHECK(fabsf(k->exposure - 0.5f) < 1e-5f && fabsf(d->objects[key].light_power_w - 250.0f) < 0.01f,
              "%s: exposição separada da potência (%g, %g W)", what, k->exposure, d->objects[key].light_power_w);
        CHECK(!k->normalize, "%s: Normalizar desligado", what);
    }
    CHECK(!f->cast_shadow && k->cast_shadow, "%s: sombras", what);
    CHECK(!portal || d->objects[por].lx.portal, "%s: portal", what);
    CHECK(L->group_count == 3 && k->group > 0 && !strcmp(L->groups[k->group - 1].name, "KeyGroup") && f->group > 0 &&
              !strcmp(L->groups[f->group - 1].name, "FillGroup") && L->world_group > 0 &&
              !strcmp(L->groups[L->world_group - 1].name, "WorldGroup"),
          "%s: grupos de luzes (%d)", what, L->group_count);
    CHECK(!strcmp(lt_coll(d, k->receivers), "KeyReceivers") && !k->receivers_exclude, "%s: receptores incluídos (%s)", what,
          lt_coll(d, k->receivers));
    CHECK(!strcmp(lt_coll(d, f->receivers), "FillExcluded") && f->receivers_exclude, "%s: receptores excluídos (%s)", what,
          lt_coll(d, f->receivers));
    CHECK(!strcmp(lt_coll(d, u->blockers), "SunBlockers") && u->blockers_exclude, "%s: bloqueadores excluídos (%s)", what,
          lt_coll(d, u->blockers));
}

static void test_lighting_blend(void) {
    printf("iluminação: .blend do Blender 4.0 a 5.1 e exportar para os 6 alvos\n");
    // files saved by each Blender (tools/lighting_blend_ref.py)
    static const int versions[] = { 400, 402, 405, 500, 501 };
    for (int i = 0; i < (int)(sizeof versions / sizeof versions[0]); i++) {
        char path[512], what[64];
        snprintf(path, sizeof path, "%s/tests/data/lighting/lighting_v%d.blend", TLENDER_SOURCE_DIR, versions[i]);
        snprintf(what, sizeof what, "iluminação: .blend %d", versions[i]);
        Scene d;
        scene_init_empty(&d);
        BlendImportOptions io;
        blend_import_options_default(&io);
        io.append = false;
        BlendImport imp;
        char err[256] = "";
        bool ok = blend_import_file(&d, path, &io, &imp, err, sizeof err);
        CHECK(ok, "%s: importar: %s", what, err);
        if (ok) {
            blend_import_free(&imp);
            lt_check_blend(&d, what, versions[i] >= 405, true);
        }
        scene_clear(&d);
    }
    // exported to every target and read back
    Scene s;
    lt_file_scene(&s);
    for (int t = 0; t < blend_export_target_count(); t++) {
        int version = blend_export_target(t)->version;
        char path[64], what[64];
        snprintf(path, sizeof path, "lighting_test_%d.blend", version);
        snprintf(what, sizeof what, "iluminação: exportar %d", version);
        BlendExportOptions eo;
        blend_export_options_default(&eo);
        eo.target_version = version;
        BlendExportReport rep;
        char err[256] = "";
        bool ok = blend_export_file(&s, path, &eo, &rep, err, sizeof err);
        CHECK(ok, "%s: %s", what, err);
        if (!ok) continue;
        Scene d;
        scene_init_empty(&d);
        BlendImportOptions io;
        blend_import_options_default(&io);
        io.append = false;
        BlendImport imp;
        ok = blend_import_file(&d, path, &io, &imp, err, sizeof err);
        CHECK(ok, "%s: importar de volta: %s", what, err);
        if (!getenv("TLENDER_LIGHTING_KEEP")) tl_remove_file(path);
        if (ok) {
            blend_import_free(&imp);
            lt_check_blend(&d, what, version >= 405, false);
        }
        scene_clear(&d);
    }
    scene_clear(&s);
}

// A scene for the app (tlender_tests lighting-scene <file>): Blender's startup scene on a floor with a sphere, a
// three-point rig in light groups, a gobo on the key and the floor out of the rim's reach (light linking).
static int lighting_scene(const char* path) {
    Scene s;
    scene_init_default(&s);
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.02f;
    int fl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, -1));
    s.objects[fl].scale = v3(8, 8, 1);
    snprintf(s.objects[fl].name, sizeof s.objects[fl].name, "Floor");
    int sp = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(2.5f, 1.0f, 0.0f));
    mesh_set_smooth(&s.meshes[s.objects[sp].mesh], true);
    for (int i = 0; i < s.object_count; i++) // the startup light: off, the rig lights the scene
        if (s.objects[i].type == OBJ_LIGHT) s.objects[i].hide_render = true;
    int lights[8];
    int n = lighting_add_rig(&s, LRIG_THREE_POINT, v3(1, 0.5f, 0), 2.5f, v3_norm(v3(7.36f, -6.93f, 4.96f)), lights, 8);
    if (n > 0) {
        char gk[128];
        lighting_gobo_key(gk, sizeof gk, GOBO_WINDOW, 4, 0.05f);
        s.objects[lights[0]].lx.gobo = lighting_file_add(&s.lighting, gk, LIGHT_FILE_GOBO) + 1;
    }
    s.lighting.mix_mode = LMIX_GROUPS;
    scene_colls_update(&s);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf("%s: %d luzes do rig%s%s\n", path, n, ok ? "" : ", erro: ", ok ? "" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

static void test_lighting_all(void) {
    test_lighting_tlend();
    test_lighting_blend();
    test_lighting_units();
    test_lighting_link_sets();
    test_lighting_placement();
    test_lighting_ies_gobo();
    test_lighting_cycles();
    test_lighting_channels();
    test_lighting_portal();
    test_lighting_parity();
}

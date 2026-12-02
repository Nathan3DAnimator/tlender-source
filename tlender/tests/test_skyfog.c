// The World's sky and fog (session world-sky-fog of the 0.10 wave): every sky preset changes the sky's image in every
// engine (CPU and GPU path tracers, the Real-Time engine), the clouds show where the coverage is above 0, Material
// Preview's Scene World shows the sky itself (the clouds), and the World's volumetric fog (the World Output's Volume as
// Unreal's fog: froxels in the Real-Time engine, the same medium in the path tracers) with CPU x GPU parity.
// Included by test_core.c after test_volumetrics.c (shares CHECK, g_gpu, the studio scenes and the RT helpers).
#include "sky.h"
#include "world_preview.h"

#define SF_W 64
#define SF_H 36

// A camera on a ground plane looking a little above the horizon (most of the image is sky).
static void sf_sky_scene(Scene* s) {
    empty_scene(s);
    int pl = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    s->objects[pl].scale = v3(200, 200, 1);
    add_camera(s, v3(0, 0, 1.7f), v3(TL_DEG2RAD(100.0f), 0, TL_DEG2RAD(180.0f)), 18.0f);
    s->active = render_find_camera(s);
    s->render.res_x = SF_W, s->render.res_y = SF_H, s->render.res_percent = 100;
    s->render.view_transform = VIEW_STANDARD;
    s->render.denoise = 0;
    s->render.rt.bloom = 0;
    s->render.rt.auto_exposure = 0;
    s->render.rt.final_frames = 16;
}

// The image as seen: linear, times the scene's exposure (each sky preset sets one, like a camera set for the light).
static float* sf_render(Scene* s, int engine) {
    size_t px = (size_t)SF_W * SF_H;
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
        render_camera_from_scene(s, render_find_camera(s), SF_W, SF_H, &cam);
        c = engine == 0 ? cpu_image(s, &cam, 16) : gpu_image(s, &cam, 16, NULL);
    }
    float k = exp2f(s->render.exposure);
    for (size_t i = 0; c && i < px * 3; i++) c[i] *= k;
    return c;
}

// Mean relative difference of 4x4 blocks (blocks darker than floor count against it).
static double sf_diff(const float* a, const float* b) { return rt_block_error(a, b, SF_W, SF_H, 4, 1e-3); }

// The upper half of the image (the sky): mean and the relative spread of its pixels' luminance (clouds make it vary).
static void sf_sky_stats(const float* img, float mean[3], float* spread) {
    double s[3] = { 0, 0, 0 }, l2 = 0.0, l1 = 0.0;
    int n = 0;
    for (int y = 0; y < SF_H / 2; y++)
        for (int x = 0; x < SF_W; x++) {
            const float* c = img + ((size_t)y * SF_W + x) * 3;
            double l = 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2];
            for (int k = 0; k < 3; k++) s[k] += c[k];
            l1 += l, l2 += l * l;
            n++;
        }
    for (int k = 0; k < 3; k++) mean[k] = (float)(s[k] / n);
    double m = l1 / n, var = l2 / n - m * m;
    *spread = m > 0.0 ? (float)(sqrt(var > 0.0 ? var : 0.0) / m) : 0.0f;
}

static void test_skyfog_presets(void) {
    printf("skyfog: predefinições de céu nos três motores (CPU, GPU, Tempo real)\n");
    static const char* const ENGINE[3] = { "CPU", "GPU", "Tempo real" };
    static Scene s;
    sf_sky_scene(&s);
    float* base[3] = { sf_render(&s, 0), sf_render(&s, 1), sf_render(&s, 2) }; // the black World of empty_scene
    float* prev[3] = { NULL, NULL, NULL };
    int changed[3] = { 0, 0, 0 }, distinct[3] = { 0, 0, 0 }, cpu_gpu = 0, rt_gpu = 0, done[3] = { 0, 0, 0 };
    for (int p = 0; p < SKY_PRESET_COUNT; p++) {
        sky_preset_apply(&s, p);
        s.world.tree->nodes[sky_world_node(s.world.tree)].prop[2] = SKY_CLOUDS_LOW; // quick bakes
        float* img[3] = { NULL, NULL, NULL };
        for (int e = 0; e < 3; e++) {
            img[e] = sf_render(&s, e);
            if (!img[e]) continue;
            done[e]++;
            if (base[e] && sf_diff(img[e], base[e]) > 0.10) changed[e]++;
            if (!prev[e] || sf_diff(img[e], prev[e]) > 0.03) distinct[e]++;
            else printf("  %s: %s igual à predefinição anterior\n", ENGINE[e], sky_preset_name(p));
        }
        if (img[0] && img[1]) {
            double d = sf_diff(img[1], img[0]);
            if (d < 0.12) cpu_gpu++;
            else printf("  %s: CPU x GPU %.1f%%\n", sky_preset_name(p), d * 100.0);
        }
        if (img[1] && img[2]) {
            double d = sf_diff(img[2], img[1]);
            if (d < 0.15) rt_gpu++;
            else printf("  %s: Tempo real x GPU %.1f%%\n", sky_preset_name(p), d * 100.0);
        }
        for (int e = 0; e < 3; e++) {
            free(prev[e]);
            prev[e] = img[e];
        }
    }
    for (int e = 0; e < 3; e++) {
        if (!done[e]) continue;
        CHECK(changed[e] == SKY_PRESET_COUNT, "%s: %d de %d predefinições mudam o céu", ENGINE[e], changed[e], SKY_PRESET_COUNT);
        CHECK(distinct[e] == SKY_PRESET_COUNT, "%s: %d de %d diferentes da anterior", ENGINE[e], distinct[e], SKY_PRESET_COUNT);
        free(prev[e]);
        free(base[e]);
    }
    if (done[0] && done[1]) CHECK(cpu_gpu == SKY_PRESET_COUNT, "CPU x GPU: %d de %d a menos de 12%%", cpu_gpu, SKY_PRESET_COUNT);
    if (done[1] && done[2]) CHECK(rt_gpu == SKY_PRESET_COUNT, "Tempo real x GPU: %d de %d a menos de 15%%", rt_gpu, SKY_PRESET_COUNT);
    scene_clear(&s);
}

// Clouds: the Noon preset against the same sky without clouds, in each engine (the clouds change the sky and break it up).
static void test_skyfog_clouds(void) {
    printf("skyfog: nuvens com cobertura > 0 aparecem nos três motores\n");
    static const char* const ENGINE[3] = { "CPU", "GPU", "Tempo real" };
    static Scene s;
    sf_sky_scene(&s);
    sky_preset_apply(&s, SKY_PRESET_CLOUDY);
    Node* n = &s.world.tree->nodes[sky_world_node(s.world.tree)];
    n->prop[2] = SKY_CLOUDS_LOW;
    for (int e = 0; e < 3; e++) {
        n->in[SKYIN_CLOUDS][0] = 1.0f;
        float* with = sf_render(&s, e);
        n->in[SKYIN_CLOUDS][0] = 0.0f;
        float* without = sf_render(&s, e);
        if (with && without) {
            float mw[3], mo[3], sw, so;
            sf_sky_stats(with, mw, &sw);
            sf_sky_stats(without, mo, &so);
            double d = sf_diff(with, without);
            printf("  %s: com nuvens %.4f (variação %.3f), sem %.4f (variação %.3f), diferença %.1f%%\n", ENGINE[e],
                   (mw[0] + mw[1] + mw[2]) / 3, sw, (mo[0] + mo[1] + mo[2]) / 3, so, d * 100.0);
            CHECK(d > 0.15, "%s: as nuvens aparecem (%.1f%% do céu limpo)", ENGINE[e], d * 100.0);
        }
        free(with);
        free(without);
    }
    scene_clear(&s);
}

// The share of the sky above 20 degrees whose clouds let less than half through, from the bake.
static float sf_cloud_cover(const SkyParams* p) {
    SkyBake b;
    if (!sky_bake(p, &b)) return -1.0f;
    int covered = 0, n = 0;
    for (int y = 0; y < b.height; y++) {
        float v = (y + 0.5f) / b.height, el = 0.5f * TL_PI * v * v;
        if (el < TL_DEG2RAD(20.0f)) continue;
        for (int x = 0; x < b.width; x++, n++) covered += b.cloud_trans[(size_t)y * b.width + x] < 0.5f;
    }
    sky_bake_free(&b);
    return n ? (float)covered / n : 0.0f;
}

// Each preset's clouds cover about its coverage of the sky overhead (until 0.10: almost none below 0.4, a flat blanket
// from 0.6 on), the overcast ones are darker under a thicker deck, and the day cycle starts in daylight.
static void test_skyfog_cloud_cover(void) {
    printf("skyfog: cobertura das nuvens de cada predefinição\n");
    static Scene s;
    sf_sky_scene(&s);
    int ok = 0, total = 0;
    float zen[SKY_PRESET_COUNT];
    for (int i = 0; i < SKY_PRESET_COUNT; i++) {
        sky_preset_apply(&s, i);
        Node* n = &s.world.tree->nodes[sky_world_node(s.world.tree)];
        n->prop[2] = SKY_CLOUDS_LOW;
        float rgb[3];
        world_eval(s.world.tree, v3_norm(v3(0.2f, 0.1f, 1.0f)), rgb);
        zen[i] = (0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2]) * exp2f(s.render.exposure); // as seen
        SkyParams p;
        if (!sky_params_from_node(n, &p) || !p.clouds || p.cloud_coverage < 0.2f) continue;
        float c = sf_cloud_cover(&p), cov = p.cloud_coverage;
        bool good = cov >= 0.9f ? c > 0.85f : c > 0.5f * cov && c < fminf(1.6f * cov, 0.85f);
        printf("  %-22s cobertura %.2f: %.0f%% do céu acima de 20°%s\n", sky_preset_name(i), cov, c * 100.0f, good ? "" : "  <-");
        ok += good, total++;
    }
    CHECK(ok == total && total >= 9, "%d de %d predefinições com a cobertura certa", ok, total);
    CHECK(zen[SKY_PRESET_STORM] < 0.6f * zen[SKY_PRESET_OVERCAST] && zen[SKY_PRESET_STORM] < zen[SKY_PRESET_NOON],
          "a tempestade é escura (zênite %.3f, nublado %.3f, meio-dia %.3f)", zen[SKY_PRESET_STORM], zen[SKY_PRESET_OVERCAST],
          zen[SKY_PRESET_NOON]);
    CHECK(zen[SKY_PRESET_DAY_CYCLE] > 0.05f, "o ciclo de dia e noite começa de dia (zênite %.3f)", zen[SKY_PRESET_DAY_CYCLE]);
    scene_clear(&s);
}

// Clouds the wind moves while the timeline plays (the rain presets' skies): in the viewports' mode no bake and no
// conversion of the Real-Time scene inside a time bucket, the kernel moving the baked clouds close to the exact bake of
// that frame; the final renders' mode bakes every frame exactly.
static void test_skyfog_moving_clouds(void) {
    printf("skyfog: nuvens que o vento move na reprodução (viewport x render final)\n");
    static Scene s;
    sf_sky_scene(&s);
    sky_preset_apply(&s, SKY_PRESET_CLOUDY);
    Node* n = &s.world.tree->nodes[sky_world_node(s.world.tree)];
    n->prop[2] = SKY_CLOUDS_LOW;
    n->in[SKYIN_WIND_SPEED][0] = 30.0f; // a strong wind: 270 m in the 9 s the comparison spans
    s.objects[render_find_camera(&s)].rot.x = TL_DEG2RAD(90.0f + 30.0f);
    float fps = s.fps > 0.0f ? s.fps : 24.0f;
    int f_base = 1, f_now = 1 + (int)(9.0f * fps); // the bucket's time (0 s) and 9 s later (the next bucket starts at 20 s)
    // the viewports' mode: the bake and the scene key stay through the bucket
    sky_set_time_mode(SKY_TIME_VIEW);
    s.frame_current = f_base;
    uint64_t k0 = sky_scene_key(&s);
    float* base = sf_render(&s, 0);
    int bakes0 = sky_stats().bakes;
    bool same_key = true;
    for (int f = f_base + 1; f <= f_now; f += 24) {
        s.frame_current = f;
        same_key = same_key && sky_scene_key(&s) == k0;
    }
    s.frame_current = f_now;
    float* moved = sf_render(&s, 0);
    int bakes1 = sky_stats().bakes;
    CHECK(same_key && sky_scene_moving(&s), "viewport: a chave do céu (conversão do Tempo real) não muda na reprodução");
    CHECK(bakes1 == bakes0, "viewport: nenhum bake novo em 9 s de reprodução (%d)", bakes1 - bakes0);
    // the final renders' mode: that frame baked exactly
    sky_set_time_mode(SKY_TIME_EXACT);
    CHECK(sky_scene_key(&s) != k0 && !sky_scene_moving(&s), "render final: o céu de cada quadro");
    float* exact = sf_render(&s, 0);
    CHECK(sky_stats().bakes > bakes1, "render final: bake no tempo exato");
    if (base && moved && exact) {
        double d_still = sf_diff(base, exact), d_warp = sf_diff(moved, exact);
        printf("  9 s com vento de 30 m/s: céu parado x exato %.1f%%, movido pelo kernel x exato %.1f%%\n", d_still * 100.0,
               d_warp * 100.0);
        CHECK(d_still > 0.02 && d_warp < 0.6 * d_still, "o kernel move as nuvens perto do bake exato (%.1f%% x %.1f%% parado)",
              d_warp * 100.0, d_still * 100.0);
    }
    free(base), free(moved), free(exact);
    // the Real-Time engine in the viewports' mode: playing converts nothing, the image changes
    if (g_gpu_ok) {
        sky_set_time_mode(SKY_TIME_VIEW);
        RenderCamera cam;
        RtFrameParams fp;
        s.frame_current = f_base;
        scene_evaluate(&s, -1);
        RtView* v = rt_test_view(&s, &cam, SF_W, SF_H, &fp);
        if (v) {
            fp.scene = &s;
            char err[256] = "";
            int conv = 0;
            double t0 = tl_time_seconds();
            for (int f = f_base + 1; f <= f_base + 48; f++) {
                s.frame_current = f;
                scene_evaluate(&s, -1);
                RtSyncInfo si;
                rt_view_sync(v, &s, &cam, &si, err, sizeof err);
                conv += si.rebuilt;
                rt_view_frame(v, &fp);
                rt_view_wait(v);
            }
            double ms = (tl_time_seconds() - t0) * 1000.0 / 48.0;
            printf("  Tempo real com o céu do viewport: %d conversões em 48 quadros, %.1f ms por quadro\n", conv, ms);
            CHECK(conv == 0, "Tempo real: reproduzir não converte a cena (%d)", conv);
            rt_view_free(v);
        }
        sky_set_time_mode(SKY_TIME_EXACT);
    }
    scene_clear(&s);
}

// The luminance spread of the upper half of Material Preview's map of the World (rows from the horizon up).
static float sf_map_spread(const float* map) {
    double l1 = 0.0, l2 = 0.0;
    int n = 0;
    for (int y = WORLD_PREVIEW_SKY_H / 2 + 8; y < WORLD_PREVIEW_SKY_H - 8; y++)
        for (int x = 0; x < WORLD_PREVIEW_SKY_W; x++) {
            const float* c = map + ((size_t)y * WORLD_PREVIEW_SKY_W + x) * 3;
            double l = fmin(0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2], 20.0); // the sun's disc left out
            l1 += l, l2 += l * l, n++;
        }
    double m = l1 / n, var = l2 / n - m * m;
    return m > 0.0 ? (float)(sqrt(var > 0.0 ? var : 0.0) / m) : 0.0f;
}

// Material Preview's Scene World: the World itself as a map (the fit to a gradient and lobes had no clouds), new with
// each preset.
static void test_skyfog_material_preview(void) {
    printf("skyfog: Prévia do material com o Mundo da cena (o céu de verdade, as nuvens)\n");
    static Scene s;
    sf_sky_scene(&s);
    sky_preset_apply(&s, SKY_PRESET_CLOUDY);
    Node* n = &s.world.tree->nodes[sky_world_node(s.world.tree)];
    n->prop[2] = SKY_CLOUDS_LOW;
    uint64_t k1 = 0, k2 = 0;
    size_t nm = (size_t)WORLD_PREVIEW_SKY_W * WORLD_PREVIEW_SKY_H * 3;
    float* with = malloc(nm * sizeof(float));
    const float* m = world_preview_sky_map(&s, &k1);
    if (m && with) memcpy(with, m, nm * sizeof(float));
    n->in[SKYIN_CLOUDS][0] = 0.0f;
    m = world_preview_sky_map(&s, &k2);
    double diff = 0.0; // the mean relative difference over the upper hemisphere (the sun's disc left out)
    int cnt = 0;
    for (int y = WORLD_PREVIEW_SKY_H / 2 + 8; m && with && y < WORLD_PREVIEW_SKY_H - 8; y++)
        for (int x = 0; x < WORLD_PREVIEW_SKY_W; x++) {
            size_t i = ((size_t)y * WORLD_PREVIEW_SKY_W + x) * 3;
            double a = fmin(0.2126 * with[i] + 0.7152 * with[i + 1] + 0.0722 * with[i + 2], 20.0);
            double b = fmin(0.2126 * m[i] + 0.7152 * m[i + 1] + 0.0722 * m[i + 2], 20.0);
            diff += fabs(a - b) / fmax(b, 1e-3), cnt++;
        }
    diff = cnt ? diff / cnt : 0.0;
    printf("  o mapa com nuvens x sem: %.1f%% (variação %.3f x %.3f)\n", diff * 100.0, with ? sf_map_spread(with) : -1.0f, m ? sf_map_spread(m) : -1.0f);
    CHECK(diff > 0.10 && k1 != k2, "o mapa da Prévia mostra as nuvens (%.1f%%) e muda com o mundo", diff * 100.0);
    free(with);
    sky_preset_apply(&s, SKY_PRESET_SUNSET);
    uint64_t k3 = 0;
    world_preview_sky_map(&s, &k3);
    CHECK(k3 != k2, "outra predefinição: outro mapa");
    scene_clear(&s);
}

// The studio with a World of a dim Background and a homogeneous Principled Volume (Blender's way of filling the scene with fog).
static void sf_world_fog_studio(Scene* s, int w, int h, float density) {
    rt_build_studio(s, w, h);
    world_free(&s->world);
    s->world.tree = malloc(sizeof *s->world.tree);
    NodeTree* t = s->world.tree;
    nodetree_init(t);
    int o = nadd(t, NODE_OUTPUT_WORLD), bg = nadd(t, NODE_BACKGROUND), pv = nadd(t, NODE_PRINCIPLED_VOLUME);
    nset(t, bg, 0, 0.05f, 0.06f, 0.08f);
    nlink(t, bg, 0, o, 0);
    nset(t, pv, 0, 0.9f, 0.9f, 0.9f); // Color
    t->nodes[pv].in[1][0] = density; // Density
    t->nodes[pv].in[2][0] = 0.2f; // Anisotropy
    nlink(t, pv, 0, o, 1);
    s->render.rt.final_frames = 64;
    s->render.volume_bounces = 0; // single scattering, like the froxels (test_volumetrics.c)
}

// The World's Volume as the fog: its settings, the Real-Time engine against the path tracers, CPU x GPU.
static void test_skyfog_world_volume(void) {
    printf("skyfog: o Volume do World como névoa (Tempo real x path tracer, CPU x GPU)\n");
    static Scene s;
    sf_world_fog_studio(&s, 160, 90, 0.06f);
    FogSettings f;
    bool ok = render_world_fog(&s, &f);
    CHECK(ok && fabsf(f.density - 0.06f) < 1e-4f && fabsf(f.color[0] - 0.9f) < 1e-3f && fabsf(f.anisotropy - 0.2f) < 1e-4f &&
              f.falloff == 0.0f && f.distance > 1e5f,
          "Principled Volume homogêneo vira névoa (densidade %.4f, cor %.3f, g %.2f)", ok ? f.density : -1.0f, ok ? f.color[0] : -1.0f,
          ok ? f.anisotropy : -1.0f);
    { // a texture driving the density: not one medium
        NodeTree* t = s.world.tree;
        int pv = -1;
        for (int i = 0; i < t->node_count; i++)
            if (t->nodes[i].type == NODE_PRINCIPLED_VOLUME) pv = i;
        int nz = nadd(t, NODE_TEX_NOISE);
        nlink(t, nz, 0, pv, 1); // Density
        CHECK(!render_world_fog(&s, NULL), "densidade por textura: não vira névoa (o path tracer renderiza)");
    }
    scene_clear(&s);
    if (!g_gpu_ok) return;
    // the fog shows in the Real-Time engine (before: the World's volume was ignored there)
    sf_world_fog_studio(&s, 160, 90, 0.06f);
    size_t px = 160 * 90;
    float* a = malloc(px * 12);
    float* b = malloc(px * 12);
    bool ra = rt_render_final(&s, a, NULL);
    NodeTree* t = s.world.tree;
    int wo = nodetree_world_output(t);
    nodetree_unlink_input(t, wo, 1);
    bool rb = rt_render_final(&s, b, NULL);
    if (ra && rb) {
        double d = rt_block_error(a, b, 160, 90, 8, 1e-3);
        printf("  Tempo real com o volume do World x sem: %.1f%%\n", d * 100.0);
        CHECK(d > 0.10, "Tempo real: a névoa do World aparece (%.1f%%)", d * 100.0);
    }
    free(a), free(b);
    scene_clear(&s);
    // against the GPU path tracer rendering the World volume as it is
    sf_world_fog_studio(&s, 160, 90, 0.06f);
    test_rt_vs_path_tracer("worldfog", &s, 512, 0.08, 0.12);
    scene_clear(&s);
    // CPU x GPU on the World volume
    sf_world_fog_studio(&s, 96, 54, 0.06f);
    RenderCamera cam;
    render_camera_from_scene(&s, render_find_camera(&s), 96, 54, &cam);
    float* c = cpu_image(&s, &cam, 256);
    float* g = gpu_image(&s, &cam, 256, NULL);
    { // the path tracer's World volume against its Volumetric Fog with the same medium (what the Real-Time engine draws)
        FogSettings wf;
        render_world_fog(&s, &wf);
        nodetree_unlink_input(s.world.tree, nodetree_world_output(s.world.tree), 1);
        s.render.fog = wf;
        float* gf = gpu_image(&s, &cam, 256, NULL);
        if (g && gf) {
            double d = rt_block_error(gf, g, 96, 54, 8, 1e-3);
            printf("  GPU: volume do World %.4f x a mesma névoa %.4f, blocos %.1f%%\n", rt_mean(g, 96 * 54), rt_mean(gf, 96 * 54), d * 100.0);
        }
        free(gf);
    }
    if (c && g) {
        double d = rt_block_error(g, c, 96, 54, 8, 1e-3), mc = rt_mean(c, 96 * 54), mg = rt_mean(g, 96 * 54);
        printf("  CPU %.4f x GPU %.4f, blocos %.1f%%\n", mc, mg, d * 100.0);
        CHECK(fabs(mc - mg) < 0.03 * mc && d < 0.08, "CPU x GPU com o volume do World (média %.2f%%, blocos %.1f%%)",
              100.0 * fabs(mc - mg) / mc, d * 100.0);
    }
    free(c), free(g);
    scene_clear(&s);
}

// The scene's exponential height fog (kernel_fog.h) in both path tracers: the same image (CPU x GPU).
static void test_skyfog_height_fog_parity(void) {
    printf("skyfog: névoa de altura, CPU x GPU\n");
    static Scene s;
    vt_fog_studio(&s, 96, 54);
    s.render.fog.falloff = 0.25f;
    s.render.fog.height = 0.5f;
    s.render.fog.density = 0.12f;
    RenderCamera cam;
    render_camera_from_scene(&s, render_find_camera(&s), 96, 54, &cam);
    float* c = cpu_image(&s, &cam, 256);
    float* g = gpu_image(&s, &cam, 256, NULL);
    if (c && g) {
        double d = rt_block_error(g, c, 96, 54, 8, 1e-3), mc = rt_mean(c, 96 * 54), mg = rt_mean(g, 96 * 54);
        printf("  CPU %.4f x GPU %.4f, blocos %.1f%%\n", mc, mg, d * 100.0);
        CHECK(fabs(mc - mg) < 0.03 * mc && d < 0.08, "CPU x GPU com a névoa de altura (média %.2f%%, blocos %.1f%%)",
              100.0 * fabs(mc - mg) / mc, d * 100.0);
    }
    free(c), free(g);
    scene_clear(&s);
}

// The cost of the fog in the Real-Time engine's frame (ms of GPU), the scene's height fog and the World's volume.
static void test_skyfog_cost(int w, int h, bool print_only) {
    if (!g_gpu_ok) return;
    printf("skyfog: custo da névoa no Tempo real (%d x %d)\n", w, h);
    static Scene s;
    rt_build_studio(&s, w, h);
    RenderCamera cam;
    render_camera_from_scene(&s, render_find_camera(&s), w, h, &cam);
    RtFrameParams fp;
    RtView* v = rt_test_view(&s, &cam, w, h, &fp);
    if (!v) return;
    fp.scene = &s;
    // The cost is a difference of two measures: each one the median of rounds, the fog's rounds taken in turns with the
    // base's (the same moment of the GPU for both), so the suite's load does not count as fog
    s.render.fog.density = 0.04f;
    s.render.fog.falloff = 0.1f;
    double bases[5], fogs[5];
    for (int i = 0; i < 5; i++) {
        s.render.fog.enabled = false;
        bases[i] = rt_gpu_ms_median(v, &fp, 40, 1);
        s.render.fog.enabled = true;
        fogs[i] = rt_gpu_ms_median(v, &fp, 40, 1);
    }
    qsort(bases, 5, sizeof bases[0], rt_cmp_double);
    qsort(fogs, 5, sizeof fogs[0], rt_cmp_double);
    double base = bases[2], fog = fogs[2];
    s.render.fog.enabled = false;
    rt_view_free(v);
    scene_clear(&s);
    sf_world_fog_studio(&s, w, h, 0.04f);
    v = rt_test_view(&s, &cam, w, h, &fp);
    double world = -1.0;
    if (v) {
        fp.scene = &s;
        world = rt_gpu_ms_median(v, &fp, 40, 5);
        rt_view_free(v);
    }
    scene_clear(&s);
    printf("  sem névoa %.2f ms, névoa de altura %.2f ms (+%.2f), volume do World %.2f ms (+%.2f)\n", base, fog, fog - base, world,
           world - base);
    if (!print_only) CHECK(fog - base < 4.0 && world - base < 4.0, "a névoa custa menos de 4 ms por quadro");
}

static void test_skyfog_all(void) {
    test_skyfog_cloud_cover();
    test_skyfog_presets();
    test_skyfog_clouds();
    test_skyfog_moving_clouds();
    test_skyfog_material_preview();
    test_skyfog_world_volume();
    test_skyfog_height_fog_parity();
    test_skyfog_cost(640, 360, false);
}

static int test_skyfog_main(void) {
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) printf("  (sem GPU: %s)\n", err);
    else {
        rt_test_device();
        rt_wait_modules();
    }
    test_skyfog_all();
    if (g_gpu_ok) {
        rt_device_release(&g_gpu);
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

// skyfog-png [w] [h]: every sky preset seen by each engine (skyfog_<preset>_<cpu|gpu|rt>.png in the current folder),
// with the scene's exposure, AgX: to look at.
static int skyfog_png(int w, int h) {
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (g_gpu_ok) {
        rt_test_device();
        rt_wait_modules();
    }
    static const char* const ENGINE[3] = { "cpu", "gpu", "rt" };
    static Scene s;
    sf_sky_scene(&s);
    s.render.res_x = w, s.render.res_y = h;
    const char* pitch = getenv("TLENDER_SKYFOG_PITCH"); // degrees above the horizon the camera looks at (10)
    if (pitch) s.objects[render_find_camera(&s)].rot.x = TL_DEG2RAD(90.0f + (float)atof(pitch));
    scene_add_primitive(&s, PRIM_CUBE, v3(0, -8, 1)); // something on the ground, lit by the sky
    uint8_t* rgba = malloc((size_t)w * h * 4);
    for (int p = 0; p < SKY_PRESET_COUNT; p++) {
        sky_preset_apply(&s, p);
        { // the sky as seen (times the exposure) by elevation, the mean and spread over the azimuth
            static const float EL[6] = { 2, 6, 12, 25, 50, 85 };
            printf("%-22s", sky_preset_name(p));
            for (int k = 0; k < 6; k++) {
                double l1 = 0, l2 = 0;
                for (int a = 0; a < 64; a++) {
                    float az = a * (TL_PI * 2.0f / 64), el = TL_DEG2RAD(EL[k]), rgb[3];
                    world_eval(s.world.tree, v3(cosf(el) * cosf(az), cosf(el) * sinf(az), sinf(el)), rgb);
                    double l = (0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2]) * exp2(s.render.exposure);
                    l1 += l, l2 += l * l;
                }
                double m = l1 / 64, sd = sqrt(fmax(l2 / 64 - m * m, 0.0));
                printf(" %4.0f°: %.3f±%.3f", EL[k], m, sd);
            }
            int node = sky_world_node(s.world.tree);
            SkyParams sp;
            SkyBake b;
            if (sky_params_from_node(&s.world.tree->nodes[node], &sp) && sp.clouds && sky_bake(&sp, &b)) {
                int covered = 0, n = 0;
                double tsum = 0.0;
                for (int y = 0; y < b.height; y++) {
                    float v = (y + 0.5f) / b.height, el = 0.5f * TL_PI * v * v;
                    if (el < TL_DEG2RAD(20.0f)) continue;
                    for (int x = 0; x < b.width; x++, n++) {
                        float t = b.cloud_trans[(size_t)y * b.width + x];
                        covered += t < 0.5f;
                        tsum += t;
                    }
                }
                printf("   nuvens acima de 20°: %.0f%% do céu, transmitância média %.2f, bake %.0f ms", 100.0 * covered / n, tsum / n,
                       b.seconds * 1000.0);
                int dense = 0;
                for (int i = 0; i < 4000; i++) { // the layer's share with cloud at 40% of its height
                    float x = (float)((i * 7919) % 4000) * 25.0f - 50000.0f, y = (float)((i * 104729) % 3989) * 25.0f - 50000.0f;
                    dense += sky_cloud_density(&sp, v3(x, y, sp.cloud_bottom + 0.4f * sp.cloud_thickness), 0) > 0.0f;
                }
                printf(", camada a 40%%: %.0f%%", dense / 40.0);
                sky_bake_free(&b);
            }
            printf("\n");
        }
        if (getenv("TLENDER_SKYFOG_NORENDER")) continue; // only the numbers
        for (int e = 0; e < 3; e++) {
            float* c = NULL;
            size_t px = (size_t)w * h;
            if (e == 2) {
                if (!g_gpu_ok) continue;
                c = malloc(px * 12);
                s.render.engine = RENDER_ENGINE_REALTIME;
                if (!rt_render_final(&s, c, NULL)) {
                    free(c);
                    c = NULL;
                }
                s.render.engine = RENDER_ENGINE_RT;
            } else {
                RenderCamera cam;
                render_camera_from_scene(&s, render_find_camera(&s), w, h, &cam);
                c = e == 0 ? cpu_image(&s, &cam, 16) : gpu_image(&s, &cam, 32, NULL);
            }
            if (!c) continue;
            render_tonemap_image(c, w, h, s.render.exposure, VIEW_AGX, rgba);
            char name[128];
            snprintf(name, sizeof name, "skyfog_%02d_%s.png", p, ENGINE[e]);
            png_write_rgba(name, rgba, w, h);
            printf("%s (%s)\n", name, sky_preset_name(p));
            free(c);
        }
    }
    free(rgba);
    scene_clear(&s);
    if (g_gpu_ok) {
        rt_device_release(&g_gpu);
        gpu_device_destroy(&g_gpu);
    }
    return 0;
}

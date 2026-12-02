// The simulations wave of fixes (session C): bake of every preset (memory and disk), Bake all, the preview render
// that refines with a liquid, moving domains without resimulating mid-drag, the bake following its domain, the quick
// effects at the selected object and the adhesion of liquids and mud. `tlender_tests simfix [bake|move|...]`.
#include "../src/granular.h"
#include "../src/liquid.h"
#include "../src/liquid_presets.h"
#include "../src/sim.h"
#include "../src/smoke_presets.h"
#include "../src/smoke_sim.h"

static SmokeGpu* g_sf_smoke_gpu;
static LiquidGpu* g_sf_liquid_gpu;
static bool g_sf_gpu_tried;

static void sf_gpu_on(void) {
    if (!g_sf_gpu_tried) {
        g_sf_gpu_tried = true;
        char err[256] = "";
        if (!g_gpu_ok) g_gpu_ok = test_gpu_device(err, sizeof err);
        if (g_gpu_ok) {
            g_sf_smoke_gpu = smoke_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err);
            g_sf_liquid_gpu = liquid_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family);
            if (!liquid_gpu_ok(g_sf_liquid_gpu)) g_sf_liquid_gpu = NULL;
            granular_gpu_attach(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err);
        }
        if (!g_sf_smoke_gpu) printf("   sem GPU para as simulações (%s): CPU\n", err);
    }
    smoke_gpu_set_default(g_sf_smoke_gpu);
    smoke_sim_force_cpu(g_sf_smoke_gpu == NULL);
    liquid_set_gpu(g_sf_liquid_gpu);
}

static void sf_gpu_off(void) {
    smoke_gpu_set_default(NULL);
    smoke_sim_force_cpu(true);
    liquid_set_gpu(NULL);
}

static void sf_goto(Scene* s, int frame) {
    s->frame_current = frame;
    anim_evaluate_scene(s, (float)frame);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

// Bake all of a scene, then frames read back, free; returns false on a failed bake.
static bool sf_bake_scene(Scene* s, const char* what, int frames) {
    char err[256] = "";
    if (getenv("TLENDER_SIMFIX_VERBOSE")) printf("   bake: %s\n", what), fflush(stdout);
    s->frame_start = 1;
    s->frame_end = frames;
    bool ok = sim_bake_all(s, 0, err, sizeof err);
    if (!ok) printf("   %s: bake falhou (%s)\n", what, err);
    for (int f = 1; f <= frames; f += 3) sf_goto(s, f);
    sf_goto(s, frames);
    sim_free_all_bakes(s);
    sf_goto(s, 1);
    return ok;
}

// Every smoke preset, every liquid preset and every terrain material baked with its own settings (the frame range
// cut short), in memory and on disk.
static void test_simfix_bake(bool gpu, bool full) {
    printf("-- simulações: bake de toda predefinição (%s)\n", gpu ? "GPU" : "CPU");
    if (gpu) sf_gpu_on();
    else sf_gpu_off();
    static Scene s;
    int frames = full ? 40 : 6;
    int failed = 0;
    for (int disk = 0; disk < 2; disk++) {
        smoke_sim_set_file_path(disk ? "simfix_bake.tlend" : "");
        liquid_set_file_path(disk ? "simfix_bake.tlend" : "");
        granular_set_file_path(disk ? "simfix_bake.tlend" : "");
        for (int p = 0; p < smoke_preset_count(); p++) {
            scene_init_empty(&s);
            int dom = smoke_preset_apply(&s, p, v3(0, 0, 0), NULL);
            if (dom < 0) continue;
            VolumeData* v = object_volume(&s, &s.objects[dom]);
            v->smoke.frame_end = frames;
            if (!full) v->smoke.max_resolution = 48;
            v->revision++;
            failed += !sf_bake_scene(&s, smoke_preset_at(p)->id, frames);
            scene_clear(&s);
        }
        for (int p = 0; p < LQP_COUNT; p++) {
            scene_init_empty(&s);
            int dom = liquid_preset_build(&s, p, v3(0, 0, 0));
            if (dom < 0) continue;
            LiquidSettings* ls = liquid_settings_of(&s, dom);
            if (ls) {
                ls->frame_end = frames;
                ls->bake_to_disk = disk != 0;
                if (!full && ls->resolution > 32) ls->resolution = 32;
            }
            failed += !sf_bake_scene(&s, liquid_preset_name(p), frames);
            scene_clear(&s);
        }
        for (int m = 0; m < GRAN_MATERIAL_COUNT + 1; m++) {
            scene_init_empty(&s);
            int o = m < GRAN_MATERIAL_COUNT ? granular_add_terrain_plane(&s, v3(0, 0, 0), 6.0f, 150, m)
                                            : granular_add_creature(&s, v3(0, 0, 0), GRAN_SAND);
            if (o < 0) continue;
            GranularSettings* gs = granular_terrain_settings(&s, o);
            if (gs) gs->frame_start = 1, gs->frame_end = frames;
            failed += !sf_bake_scene(&s, m < GRAN_MATERIAL_COUNT ? granular_material_name(m) : "criatura", frames);
            scene_clear(&s);
        }
    }
    smoke_sim_set_file_path("");
    liquid_set_file_path("");
    granular_set_file_path("");
    CHECK(failed == 0, "bake de toda predefinição na memória e no disco sem falhar (%d falharam)", failed);
    sf_gpu_off();
}

// --- The Rendered viewport's scene hash: the liquid's surface and the terrain's heights are not rebuilt when nothing
// changed (scene_evaluate turned their deformed copy off on every evaluation: the copy was made again and the preview
// restarted at its coarse pixels on every frame) -----------------------------------------------------------------------

static int sf_liquid_scene(Scene* s, int res) {
    scene_init_default(s);
    s->frame_start = 1;
    s->frame_end = 40;
    int dom = 0; // the default cube (2 m)
    int m = liquid_add(s, dom, LIQ_DOMAIN);
    s->mods.items[m].liquid.resolution = res;
    s->mods.items[m].liquid.frame_end = 40;
    int sph = scene_add_uv_sphere(s, 24, 12, 0.4f, v3(0, 0, 0.3f));
    liquid_add(s, sph, LIQ_FLOW);
    sf_goto(s, 1);
    return dom;
}

static void test_simfix_render_hash(void) {
    printf("-- simulações: a superfície e o terreno não são refeitos sem mudança (viewport renderizada)\n");
    sf_gpu_off();
    static Scene s;
    int dom = sf_liquid_scene(&s, 24);
    for (int f = 2; f <= 4; f++) sf_goto(&s, f);
    Mesh* m = &s.meshes[s.objects[dom].mesh];
    uint32_t serial = m->deform_serial;
    bool on = m->deform_on && m->deformed;
    for (int k = 0; k < 4; k++) scene_evaluate(&s, -1);
    CHECK(on && m->deform_on && m->deformed && m->deform_serial == serial,
          "líquido: a malha do domínio fica igual entre avaliações (serial %u -> %u)", serial, m->deform_serial);
    sf_goto(&s, 5);
    CHECK(m->deform_serial != serial, "líquido: o quadro seguinte troca a superfície");
    scene_clear(&s);
    scene_init_default(&s);
    int t = granular_add_terrain_plane(&s, v3(0, 0, -1.0f), 2.0f, 50, GRAN_SAND);
    sf_goto(&s, 1);
    sf_goto(&s, 2);
    Mesh* tm = &s.meshes[s.objects[t].mesh];
    serial = tm->deform_serial;
    for (int k = 0; k < 4; k++) scene_evaluate(&s, -1);
    CHECK(tm->deform_on && tm->deform_serial == serial, "terreno: a malha deformada fica igual entre avaliações");
    scene_clear(&s);
}

// --- Moving a simulation: no simulation while the object moves, the frames simulated a slice at a time after ---------

static int sf_frame_state(Scene* s, const char* type, int frame) {
    const SimType* t = sim_type_find(type);
    uint8_t st = SIM_FRAME_NONE;
    if (t && t->frame_states && t->count(s) > 0) t->frame_states(s, 0, frame, 1, &st);
    return st;
}

// Background ticks until nothing is missing; returns how many it took (-1: never done)
static int sf_ticks(Scene* s, int max) {
    for (int k = 0; k < max; k++)
        if (!sim_background_tick(s, 0.005)) return k;
    return -1;
}

static void test_simfix_move(void) {
    printf("-- simulações: mover sem travar (domínio, emissor, terreno) e simular depois em fatias\n");
    sf_gpu_off();
    static Scene s, ref;
    // smoke: an emitter moved at frame 12
    int dom = smoke_test_scene(&s, false);
    int em = s.object_count - 1;
    for (int f = 1; f <= 12; f++) sf_goto(&s, f);
    sim_set_deferred(true);
    sim_set_interactive(true);
    double t0 = tl_time_seconds();
    for (int k = 0; k < 10; k++) { // ten frames of a drag
        s.objects[em].loc.x += 0.03f;
        scene_update_world(&s);
        scene_evaluate(&s, -1);
    }
    double drag = tl_time_seconds() - t0;
    CHECK(sf_frame_state(&s, "SMOKE", 12) == SIM_FRAME_CACHED && sf_frame_state(&s, "SMOKE", 5) == SIM_FRAME_CACHED,
          "fumaça: arrastando o emissor o cache fica (nada simulado, %.1f ms por quadro)", drag * 100.0);
    CHECK(!sim_background_tick(&s, 0.01), "fumaça: arrastando, o tick em segundo plano não simula");
    sim_set_interactive(false);
    t0 = tl_time_seconds();
    scene_evaluate(&s, -1);
    double release = tl_time_seconds() - t0;
    CHECK(sf_frame_state(&s, "SMOKE", 12) == SIM_FRAME_OUTDATED && sim_pending(&s, 12) == 1,
          "fumaça: ao soltar o cache fica desatualizado e falta simular desde o quadro 1 (%.1f ms, sem simular)", release * 1000.0);
    int ticks = sf_ticks(&s, 400);
    CHECK(ticks > 1 && sf_frame_state(&s, "SMOKE", 12) == SIM_FRAME_CACHED && s.frame_current == 12,
          "fumaça: simulada de novo em %d fatias, a cena no quadro 12", ticks);
    double a = grids_total(smoke_sim_grids(&s, dom), "density");
    sim_set_deferred(false);
    int dom2 = smoke_test_scene(&ref, false);
    ref.objects[ref.object_count - 1].loc = s.objects[em].loc;
    sf_goto(&ref, 12); // a jump: simulated at once
    double b = grids_total(smoke_sim_grids(&ref, dom2), "density");
    CHECK(a > 0.0 && fabs(a - b) <= 1e-6 * b, "fumaça: o resultado é o de simular com o emissor no lugar novo (%.6g x %.6g)", a, b);
    scene_clear(&ref);
    scene_clear(&s);

    // liquid: the domain moved at frame 6 (its surface carried along while dragging)
    sim_set_deferred(true);
    dom = sf_liquid_scene(&s, 24);
    for (int f = 2; f <= 6; f++) sf_goto(&s, f);
    Mesh* m = &s.meshes[s.objects[dom].mesh];
    int nv = m->deformed ? (int)m->deformed->vert_count : 0;
    vec3 v0 = nv ? m->deformed->co[nv / 2] : v3(0, 0, 0);
    sim_set_interactive(true);
    for (int k = 0; k < 5; k++) {
        s.objects[dom].loc.x += 0.1f;
        scene_update_world(&s);
        scene_evaluate(&s, -1);
    }
    bool same = m->deformed && (int)m->deformed->vert_count == nv && nv > 0 && v3_len(v3_sub(m->deformed->co[nv / 2], v0)) < 1e-6f;
    CHECK(same && sf_frame_state(&s, "LIQUID", 6) == SIM_FRAME_CACHED,
          "líquido: arrastando o domínio a superfície vai junto (mesma malha no espaço do objeto) e o cache fica");
    sim_set_interactive(false);
    scene_evaluate(&s, -1);
    CHECK(sf_frame_state(&s, "LIQUID", 6) == SIM_FRAME_OUTDATED, "líquido: ao soltar, desatualizado");
    ticks = sf_ticks(&s, 400);
    CHECK(ticks >= 1 && sf_frame_state(&s, "LIQUID", 6) == SIM_FRAME_CACHED, "líquido: simulado de novo em %d fatias", ticks);
    s.objects[s.object_count - 1].loc.x += 0.2f; // the (static) flow moved by hand
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    CHECK(sf_frame_state(&s, "LIQUID", 6) == SIM_FRAME_OUTDATED, "líquido: mover um fluxo parado deixa o cache desatualizado");
    scene_clear(&s);

    // terrain: moved while dragging keeps its domain, built again after
    scene_init_default(&s);
    int t = granular_add_terrain_plane(&s, v3(0, 0, -1.0f), 2.0f, 50, GRAN_SAND);
    for (int f = 1; f <= 3; f++) sf_goto(&s, f);
    int nx = 0, ny = 0;
    const float* h0 = granular_shown_heights(&s, t, &nx, &ny);
    sim_set_interactive(true);
    s.objects[t].loc.x += 0.5f;
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    const float* h1 = granular_shown_heights(&s, t, &nx, &ny);
    CHECK(h0 && h1 == h0, "terreno: arrastando, o domínio não é refeito");
    sim_set_interactive(false);
    scene_evaluate(&s, -1);
    ticks = sf_ticks(&s, 400);
    CHECK(ticks >= 0 && sim_pending(&s, 3) == INT_MAX, "terreno: refeito no lugar novo e simulado (%d fatias)", ticks);
    int col = scene_add_uv_sphere(&s, 16, 8, 0.2f, v3(0.5f, 0, -1.0f));
    s.objects[col].collision.use = true;
    sf_goto(&s, 3);
    sf_ticks(&s, 400);
    s.objects[col].loc.y += 0.3f; // the (static) collider moved by hand
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    CHECK(sim_pending(&s, 3) != INT_MAX, "terreno: mover um colisor parado pede a simulação de novo");
    scene_clear(&s);
    sim_set_deferred(false);
}

// --- A bake follows its domain (its data in the domain's space) ------------------------------------------------------

static void test_simfix_bake_follows(void) {
    printf("-- simulações: o bake acompanha o domínio movido\n");
    sf_gpu_off();
    static Scene s;
    char err[256];
    for (int disk = 0; disk < 2; disk++) {
        liquid_set_file_path(disk ? "simfix_follow.tlend" : "");
        int dom = sf_liquid_scene(&s, 24);
        LiquidSettings* ls = liquid_settings_of(&s, dom);
        ls->frame_end = 8;
        ls->bake_to_disk = disk != 0;
        bool ok = liquid_bake(&s, dom, 0, err, sizeof err);
        sf_goto(&s, 6);
        Mesh* m = &s.meshes[s.objects[dom].mesh];
        int nv = m->deformed ? (int)m->deformed->vert_count : 0;
        vec3 v0 = nv ? m->deformed->co[nv / 3] : v3(0, 0, 0);
        s.objects[dom].loc = v3_add(s.objects[dom].loc, v3(2.0f, 0, 0));
        s.objects[dom].rot.z += 0.5f;
        sf_goto(&s, 6);
        sf_goto(&s, 5);
        sf_goto(&s, 6);
        bool same = m->deformed && (int)m->deformed->vert_count == nv && nv > 0 && v3_len(v3_sub(m->deformed->co[nv / 3], v0)) < 1e-6f;
        LiquidDisplayData dd;
        liquid_display(&s, dom, &dd);
        CHECK(ok && same && sf_frame_state(&s, "LIQUID", 6) == SIM_FRAME_BAKED && fabsf(dd.xf.m[12] - 2.0f) < 1e-4f,
              "líquido (bake %s): o domínio movido e girado leva a superfície e os pontos junto, o bake fica", disk ? "no disco" : "na memória");
        liquid_free_bake(&s, dom);
        scene_clear(&s);
    }
    liquid_set_file_path("");
    // smoke: the grids are in the domain's space
    int dom = smoke_test_scene(&s, false);
    scene_rename_object(&s, dom, "Incêndio de óleo"); // accents in the bake's file names
    VolumeData* v = object_volume(&s, &s.objects[dom]);
    v->smoke.frame_end = 6;
    snprintf(v->smoke.bake_dir, sizeof v->smoke.bake_dir, "simfix_smoke_follow");
    bool ok = smoke_sim_bake(&s, dom, 0, err, sizeof err);
    sf_goto(&s, 5);
    double a = grids_total(smoke_sim_grids(&s, dom), "density");
    mat4 i2w = smoke_index_to_world(&s, dom);
    s.objects[dom].loc = v3_add(s.objects[dom].loc, v3(0, 3.0f, 0));
    sf_goto(&s, 5);
    double b = grids_total(smoke_sim_grids(&s, dom), "density");
    mat4 i2w2 = smoke_index_to_world(&s, dom);
    CHECK(ok && smoke_sim_is_baked(&s, dom) && fabs(a - b) < 1e-9 * (a + 1.0) && fabsf(i2w2.m[13] - i2w.m[13] - 3.0f) < 1e-4f,
          "fumaça: o domínio movido leva as grades do bake");
    char vpath[600];
    snprintf(vpath, sizeof vpath, "%s/%s_0005.vdb", v->smoke.bake_dir, s.objects[dom].name);
    FILE* fv = tl_fopen(vpath, "rb");
    bool had = fv != NULL;
    if (fv) fclose(fv);
    smoke_sim_free_bake(&s, dom);
    fv = tl_fopen(vpath, "rb");
    CHECK(had && !fv, "fumaça: Liberar bake apaga os arquivos de um domínio com acentos no nome");
    if (fv) fclose(fv);
    scene_clear(&s);
    // terrain: the heights in the terrain's space
    scene_init_default(&s);
    int t = granular_add_terrain_plane(&s, v3(0, 0, -1.0f), 2.0f, 50, GRAN_SAND);
    GranularSettings* gs = granular_terrain_settings(&s, t);
    gs->frame_start = 1, gs->frame_end = 6;
    granular_set_file_path("");
    ok = granular_bake(&s, t, 0, err, sizeof err);
    sf_goto(&s, 4);
    Mesh* tm = &s.meshes[s.objects[t].mesh];
    int nv = tm->deformed ? (int)tm->deformed->vert_count : 0;
    float* c0 = nv ? malloc(sizeof(vec3) * (size_t)nv) : NULL;
    if (c0) memcpy(c0, tm->deformed->co, sizeof(vec3) * (size_t)nv);
    s.objects[t].loc = v3_add(s.objects[t].loc, v3(1.5f, -0.5f, 0.25f));
    sf_goto(&s, 4);
    bool same = c0 && tm->deformed && (int)tm->deformed->vert_count == nv && memcmp(c0, tm->deformed->co, sizeof(vec3) * (size_t)nv) == 0;
    CHECK(ok && same && sf_frame_state(&s, "GRANULAR", 4) == SIM_FRAME_BAKED, "terreno: movido, leva o bake junto (a malha igual no espaço do objeto)");
    free(c0);
    scene_clear(&s);
}

// --- Adhesion ---------------------------------------------------------------------------------------------------------

// A ball of water dropped on a sticky sphere: the particles left near the sphere after it fell, and the sphere's wetness
static void sf_liquid_adhesion(bool gpu, float adhesion, int* near, float* wet_max, float* wet_back_diff) {
    if (gpu) sf_gpu_on();
    else sf_gpu_off();
    static Scene s;
    int dom = sf_liquid_scene(&s, 32);
    int ball = s.object_count - 1; // the water: above the sticky sphere
    s.objects[ball].loc = v3(0, 0, 0.55f);
    s.objects[ball].scale = v3(0.6f, 0.6f, 0.6f);
    int sph = scene_add_uv_sphere(&s, 32, 16, 0.35f, v3(0, 0, -0.2f));
    int mi = liquid_add(&s, sph, LIQ_EFFECTOR);
    s.mods.items[mi].liquid.effector_adhesion = adhesion;
    s.mods.items[mi].liquid.effector_dry_time = 1.0f;
    float* at12 = NULL;
    int n = (int)s.meshes[s.objects[sph].mesh].vert_count;
    *wet_max = 0.0f;
    for (int f = 1; f <= 24; f++) {
        sf_goto(&s, f);
        const MeshAttr* a = mesh_attr_find(&s.meshes[s.objects[sph].mesh], "wetness");
        if (a && a->data)
            for (int v = 0; v < n; v++) *wet_max = fmaxf(*wet_max, ((const float*)a->data)[v]);
        if (f == 12 && a && a->data) {
            at12 = malloc(sizeof(float) * (size_t)n);
            memcpy(at12, a->data, sizeof(float) * (size_t)n);
        }
    }
    const LqSim* st = lq_domain_state_at(&s, dom, 24);
    *near = 0;
    for (int p = 0; st && p < st->p.count; p++) {
        float dx = st->p.px[p], dy = st->p.py[p], dz = st->p.pz[p] + 0.2f;
        float r = sqrtf(dx * dx + dy * dy + dz * dz);
        if (r < 0.35f + 3.0f * st->g.h) (*near)++;
    }
    // back to frame 12: its own wetness
    sf_goto(&s, 12);
    const MeshAttr* a = mesh_attr_find(&s.meshes[s.objects[sph].mesh], "wetness");
    *wet_back_diff = at12 || !a ? 0.0f : 1.0f;
    for (int v = 0; at12 && a && a->data && v < n; v++) *wet_back_diff = fmaxf(*wet_back_diff, fabsf(((const float*)a->data)[v] - at12[v]));
    if (at12 && !a) *wet_back_diff = 1.0f;
    free(at12);
    scene_clear(&s);
    sf_gpu_off();
}

static void test_simfix_liquid_adhesion(void) {
    printf("-- simulações: adesão do líquido e o objeto molhado (wetness)\n");
    for (int gpu = 0; gpu < 2; gpu++) {
        if (gpu && !g_sf_liquid_gpu && g_sf_gpu_tried) continue;
        int n0, n1;
        float w0, w1, d0, d1;
        sf_liquid_adhesion(gpu != 0, 0.0f, &n0, &w0, &d0);
        sf_liquid_adhesion(gpu != 0, 1.0f, &n1, &w1, &d1);
        if (gpu && !g_sf_liquid_gpu) break;
        printf("   %s: partículas grudadas na esfera %d com adesão x %d sem; wetness máx %.2f x %.2f\n", gpu ? "GPU" : "CPU", n1, n0, w1, w0);
        CHECK(n1 > n0 + n0 / 4 && n1 > 0, "%s: com adesão mais líquido fica grudado na esfera (%d x %d partículas)", gpu ? "GPU" : "CPU", n1, n0);
        CHECK(w0 == 0.0f && w1 > 0.99f && d1 < 2.0f / 255.0f,
              "%s: só o efetor com adesão molha (wetness %.2f x %.2f) e voltar ao quadro 12 mostra o molhado dele", gpu ? "GPU" : "CPU", w1, w0);
    }
}

// Mud on a flat domain, a box pushed into it and pulled out: the grains that came out with the box
static int sf_mud_lift(bool gpu, float adhesion) {
    GranularDomain* d = tg_flat(1.2f, 0.04f, GRAN_MUD);
    if (!d) return -1;
    GranularSettings gs;
    memset(&gs, 0, sizeof gs);
    granular_settings_defaults(&gs, GRAN_MUD);
    gs.cell = 0.04f;
    gs.adhesion = adhesion;
    gd_set_settings(d, &gs);
    gd_set_use_gpu(d, gpu);
    gd_spawn_box(d, v3(-0.56f, -0.56f, 0.0f), v3(0.56f, 0.56f, 0.2f));
    vec3 bp[8];
    for (int q = 0; q < 8; q++) bp[q] = v3((q & 1) ? 0.15f : -0.15f, (q & 2) ? 0.15f : -0.15f, (q & 4) ? 0.3f : -0.3f);
    static const uint32_t bt[36] = { 0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4,
                                     2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5 };
    GranularCollider c;
    memset(&c, 0, sizeof c);
    granular_collider_build(&c, bp, NULL, 8, bt, 12, 0.02f, 3);
    c.friction = 0.4f;
    c.thickness = 0.01f;
    c.object = 3;
    const GranularCollider* cs[1] = { &c };
    // down from above the mud to its middle in 12 frames, still for 6, up out of it in 24
    float z = 0.75f; // the box's center: its bottom 0.3 below
    for (int f = 0; f < 42; f++) {
        float z1 = f < 12 ? 0.75f - 0.39f * (float)(f + 1) / 12.0f : f < 18 ? 0.36f : 0.36f + 0.8f * (float)(f - 17) / 24.0f;
        c.world0 = mat4_translate(v3(0, 0, z));
        c.world1 = mat4_translate(v3(0, 0, z1));
        gd_set_colliders(d, cs, 1);
        gd_step_frame(d, 1.0f / 24.0f, NULL);
        z = z1;
        if (getenv("SF_TRACE")) {
            float zmax = -1e9f;
            for (int p = 0; p < gd_particle_count(d); p++) zmax = fmaxf(zmax, gd_particle_pos(d, p).z);
            printf("      f%d caixa %.2f: %d grãos, z máx %.3f\n", f, z, gd_particle_count(d), zmax);
        }
    }
    int up = 0;
    for (int p = 0; p < gd_particle_count(d); p++) {
        vec3 x = gd_particle_pos(d, p);
        if (x.z > 0.45f) up++; // well above the mud's surface (0.2 m): carried by the box
    }
    granular_collider_free(&c);
    gd_free(d);
    return up;
}

static void test_simfix_mud_adhesion(void) {
    printf("-- simulações: a lama gruda no que entra nela e sai\n");
    int c0 = sf_mud_lift(false, 0.0f), c1 = sf_mud_lift(false, 0.7f);
    printf("   CPU: %d grãos acima com adesão x %d sem\n", c1, c0);
    CHECK(c1 > 50 && c1 > 3 * c0 + 10, "CPU: a caixa tirada da lama leva lama grudada (%d grãos acima x %d sem adesão)", c1, c0);
    char err[256];
    if (!g_gpu_ok) g_gpu_ok = test_gpu_device(err, sizeof err);
    if (g_gpu_ok && granular_gpu_attach(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err)) {
        int g0 = sf_mud_lift(true, 0.0f), g1 = sf_mud_lift(true, 0.7f);
        printf("   GPU: %d grãos acima com adesão x %d sem\n", g1, g0);
        CHECK(g1 > 50 && g1 > 3 * g0 + 10 && abs(g1 - c1) <= c1 / 5 + 20,
              "GPU: a mesma lama grudada (%d x %d sem adesão; CPU %d)", g1, g0, c1);
    }
}

static void test_simfix_all(void) {
    test_simfix_render_hash();
    test_simfix_move();
    test_simfix_bake_follows();
    test_simfix_liquid_adhesion();
    test_simfix_mud_adhesion();
    test_simfix_bake(false, false);
    test_simfix_bake(true, false);
}

// `tlender_tests simfix scene <smoke:<id>|liquid:<n>|terrain:<material>|creature> <file>`: the default cube plus a preset
// as Add > Simulation makes it, to open in the app.
static int simfix_scene(int argc, char** argv) {
    if (argc < 5) {
        printf("uso: simfix scene <smoke:id|liquid:n|terrain:MUD|creature> <arquivo>\n");
        return 1;
    }
    static Scene s;
    scene_init_default(&s);
    const char* what = argv[3];
    int o = -1;
    if (strncmp(what, "smoke:", 6) == 0) o = smoke_preset_apply(&s, smoke_preset_find(what + 6), v3(0, 0, 0), NULL);
    else if (strncmp(what, "liquid:", 7) == 0) o = liquid_preset_build(&s, atoi(what + 7), v3(0, 0, 0));
    else if (strncmp(what, "terrain:", 8) == 0) {
        int m = granular_material_from_id(what + 8);
        o = granular_add_terrain_plane(&s, v3(0, 0, -1.0f), 6.0f, 150, m < 0 ? GRAN_MUD : m);
    } else if (strcmp(what, "creature") == 0) o = granular_add_creature(&s, v3(0, 0, 0), GRAN_SAND);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = o >= 0 && scene_save_file(&s, &v, argv[4], err, sizeof err);
    printf("%s: %s\n", argv[4], ok ? "gravado" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// `tlender_tests simfix bench-move [frame]`: ms per UI frame of dragging a smoke emitter, a liquid domain and a terrain at
// `frame` (20), with the session's interactive mode and without it (the old way: every drag frame simulated again)
static int simfix_bench_move(int argc, char** argv) {
    int frame = argc > 3 ? atoi(argv[3]) : 20;
    sf_gpu_on();
    static Scene s;
    for (int kind = 0; kind < 3; kind++)
        for (int mode = 0; mode < 2; mode++) {
            int obj;
            if (kind == 0) obj = smoke_test_scene(&s, false), obj = s.object_count - 1;
            else if (kind == 1) obj = sf_liquid_scene(&s, 48);
            else {
                scene_init_default(&s);
                obj = granular_add_terrain_plane(&s, v3(0, 0, -1.0f), 4.0f, 100, GRAN_MUD);
                scene_add_uv_sphere(&s, 24, 12, 0.3f, v3(0, 0, -0.8f));
                s.objects[s.object_count - 1].collision.use = true;
            }
            for (int f = 1; f <= frame; f++) sf_goto(&s, f);
            sim_set_deferred(mode == 1);
            sim_set_interactive(mode == 1);
            double t0 = tl_time_seconds(), worst = 0.0;
            for (int k = 0; k < 8; k++) {
                double a = tl_time_seconds();
                s.objects[obj].loc.x += 0.02f;
                scene_update_world(&s);
                scene_evaluate(&s, -1);
                worst = fmax(worst, tl_time_seconds() - a);
            }
            double drag = (tl_time_seconds() - t0) / 8.0;
            sim_set_interactive(false);
            double t1 = tl_time_seconds(), tick_worst = 0.0;
            int ticks = 0;
            if (mode == 1) {
                scene_evaluate(&s, -1);
                if (getenv("SF_TRACE")) printf("    estado %d, pendente %d\n", sf_frame_state(&s, kind == 0 ? "SMOKE" : kind == 1 ? "LIQUID" : "GRANULAR", frame), sim_pending(&s, frame));
                for (; ticks < 2000; ticks++) {
                    double a = tl_time_seconds();
                    bool more = sim_background_tick(&s, 0.025);
                    tick_worst = fmax(tick_worst, tl_time_seconds() - a);
                    if (!more) break;
                }
            }
            static const char* K[3] = { "fumaça (emissor)", "líquido (domínio)", "terreno" };
            printf("  %-18s %s: arrastar %.1f ms/quadro (pior %.1f)", K[kind], mode ? "novo  " : "antigo", drag * 1e3, worst * 1e3);
            if (mode == 1) printf(", depois %d fatias (pior %.1f ms) em %.2f s", ticks, tick_worst * 1e3, tl_time_seconds() - t1);
            printf("\n");
            sim_set_deferred(false);
            scene_clear(&s);
        }
    sf_gpu_off();
    return 0;
}

static int test_simfix_main(int argc, char** argv) {
    if (argc > 2 && strcmp(argv[2], "scene") == 0) return simfix_scene(argc, argv);
    if (argc > 2 && strcmp(argv[2], "bench-move") == 0) return simfix_bench_move(argc, argv);
    bool full = false;
    const char* only = NULL;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "full") == 0) full = true;
        else only = argv[i];
    }
    if (!only || strcmp(only, "hash") == 0) test_simfix_render_hash();
    if (!only || strcmp(only, "move") == 0) test_simfix_move();
    if (!only || strcmp(only, "follow") == 0) test_simfix_bake_follows();
    if (!only || strcmp(only, "adhesion") == 0) test_simfix_liquid_adhesion(), test_simfix_mud_adhesion();
    if (!only || strcmp(only, "bake") == 0) {
        if (!full) test_simfix_bake(false, full); // full: the presets as they are, the GPU only (the app's case)
        test_simfix_bake(true, full);
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

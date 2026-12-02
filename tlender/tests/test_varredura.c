// Session J (wave 0.07): the crash when scaling a terrain simulation, the same edits on every other simulation, and a
// regression test for each crash the sweep found. `tlender_tests varredura [escala|...]`.
#include "../src/granular.h"
#include "../src/liquid.h"
#include "../src/liquid_presets.h"
#include "../src/sim.h"
#include "../src/smoke_presets.h"
#include "../src/smoke_sim.h"
#include "../src/cloth.h"
#include "../src/destruction.h"
#include "../src/foliage.h"
#include "../src/fracture.h"
#include "../src/grass.h"
#include "../src/particles.h"
#include "../src/rigidbody_ops.h"
#include "../src/volume_object.h"
#include "../src/blend_export.h"
#include "../src/blend_import.h"
#include "../src/io_formats.h"
#include "../src/rt_engine.h"

static bool g_vr_verbose;
static bool g_vr_deferred; // the app: simulations deferred, the background tick simulates the rest after an edit
static void vr_topology_change(Scene* s, int o, int frames);

static void vr_goto(Scene* s, int frame) {
    s->frame_current = frame;
    anim_evaluate_scene(s, (float)frame);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

// The scene evaluated after an edit of an object's transform (as the app does after a drag or a field in the N panel)
static void vr_apply(Scene* s) {
    scene_update_world(s);
    scene_evaluate(s, -1);
}

static const vec3 g_vr_scales[] = {
    {2, 2, 2}, {0.5f, 0.5f, 0.5f}, {6, 6, 6}, {3, 0.4f, 1}, {1, 1, 6}, {-1, 1, 1}, {-2, -2, -2},
    {0, 1, 1}, {1, 1, 0}, {0, 0, 0}, {1e-4f, 1e-4f, 1e-4f}, {1, 1, 1},
};

// Scales of every kind on the object `o` (up to `max` times): uniform up and down, big, non uniform, negative, zero on
// one axis and on all, a few steps of a drag (the interactive mode) then released, the play going on after each one,
// back in the cache and a jump ahead; `each` runs after every scale (checks)
static void vr_scale_sweep(Scene* s, int o, int frames, float max, void (*each)(Scene* s, int o, vec3 scale)) {
    vec3 base = s->objects[o].scale;
    int f0 = s->frame_current, f = f0;
    for (size_t k = 0; k < sizeof g_vr_scales / sizeof g_vr_scales[0]; k++, f = f0) { // each scale from the same frame
        vec3 sc = g_vr_scales[k];
        sc = v3(fminf(sc.x, max), fminf(sc.y, max), fminf(sc.z, max));
        if (g_vr_verbose) printf("   escala %g %g %g do objeto %s\n", sc.x, sc.y, sc.z, s->objects[o].name);
        sim_set_interactive(true);
        vec3 from = s->objects[o].scale;
        for (int step = 1; step <= 3; step++) {
            float t = (float)step / 3.0f;
            s->objects[o].scale = v3_add(v3_scale(from, 1 - t), v3_scale(v3_mul(base, sc), t));
            vr_apply(s);
        }
        sim_set_interactive(false);
        vr_apply(s);
        if (g_vr_deferred) sf_ticks(s, 400);
        for (int i = 0; i < frames; i++) vr_goto(s, ++f);
        vr_goto(s, f - frames / 2 > 1 ? f - frames / 2 : 1); // back in the cache
        f += 2;
        vr_goto(s, f); // a jump ahead
        if (each) each(s, o, sc);
    }
    s->objects[o].scale = base;
    vr_apply(s);
}

static int g_vr_terrain_nx0, g_vr_terrain_bad;
static void vr_terrain_check(Scene* s, int o, vec3 sc) {
    int nx = 0, ny = 0;
    const float* h = granular_shown_heights(s, o, &nx, &ny);
    float ax = fabsf(sc.x), ay = fabsf(sc.y);
    if (ax >= 0.5f && ay >= 0.5f && ax * g_vr_terrain_nx0 < 8000) { // a domain of the scaled size
        int want = (int)floorf(ax * (float)g_vr_terrain_nx0);
        if (!h || fabsf((float)(nx - want)) > ax + 2.0f) { // the old count was floored
            if (g_vr_verbose || g_vr_terrain_bad < 4) printf("   escala %g: %d colunas (esperado ~%d)\n", sc.x, nx, want);
            g_vr_terrain_bad++;
        }
        for (int i = 0; h && i < nx * ny; i++)
            if (!isfinite(h[i])) {
                g_vr_terrain_bad++;
                break;
            }
    }
}

static void vr_terrain_case(Scene* s, int t, const char* what, bool bake, bool gpu) {
    double t0 = tl_time_seconds();
    GranularSettings* gs = granular_terrain_settings(s, t);
    if (gs) gs->device = gpu ? GRAN_DEVICE_AUTO : GRAN_DEVICE_CPU;
    int col = scene_add_uv_sphere(s, 16, 8, 0.12f, v3(0.1f, 0, -1.0f));
    s->objects[col].collision.use = true;
    for (int f = 1; f <= 3; f++) vr_goto(s, f);
    int nx = 0, ny = 0;
    granular_shown_heights(s, t, &nx, &ny);
    g_vr_terrain_nx0 = nx;
    g_vr_terrain_bad = 0;
    if (bake) {
        char err[256] = "";
        s->frame_start = 1;
        s->frame_end = 8;
        bool ok = granular_bake(s, t, 0, err, sizeof err);
        CHECK(ok, "terreno %s: bake (%s)", what, err);
    }
    vr_scale_sweep(s, t, 2, 1e9f, bake ? NULL : vr_terrain_check);
    vr_scale_sweep(s, col, 2, 3.0f, NULL); // the collider scaled
    vr_topology_change(s, t, 2);   // the terrain mesh edited
    vr_topology_change(s, col, 2); // and the collider
    if (bake) granular_free_bake(s, t);
    CHECK(nx > 2 && g_vr_terrain_bad == 0, "terreno %s%s%s: 12 escalas (arraste, play, cache, pulo) sem falha e o domínio no tamanho novo (%.1f s)",
          what, bake ? " com bake" : "", gpu ? " (GPU)" : "", tl_time_seconds() - t0);
    if (g_vr_verbose) printf("   terreno %s%s%s: %.1f s\n", what, bake ? " com bake" : "", gpu ? " (GPU)" : "", tl_time_seconds() - t0);
}

static void test_varredura_terrain_scale(bool full) { // full: every material and the creature on the CPU too
    printf("-- terreno: escala (uniforme, grande, não uniforme, negativa, zero) em cada material, nos rastros e na criatura\n");
    static Scene s;
    for (int mat = 0; mat < GRAN_MATERIAL_COUNT; mat++) {
        if (!full && mat != GRAN_SAND && mat != GRAN_MUD && mat != GRAN_GRAVEL) continue;
        scene_init_default(&s);
        int t = granular_add_terrain_plane(&s, v3(0, 0, -1.0f), 1.0f, 20, mat);
        vr_terrain_case(&s, t, granular_material_id(mat), false, false);
        scene_clear(&s);
    }
    scene_init_default(&s); // the trails mode (Snow trails)
    int t = granular_add_terrain_plane(&s, v3(0, 0, -1.0f), 1.0f, 20, GRAN_SNOW);
    granular_terrain_settings(&s, t)->mode = GRAN_MODE_TRAILS;
    vr_terrain_case(&s, t, "rastros", false, false);
    scene_clear(&s);
    scene_init_default(&s); // baked, then scaled
    t = granular_add_terrain_plane(&s, v3(0, 0, -1.0f), 1.0f, 20, GRAN_MUD);
    vr_terrain_case(&s, t, "MUD", true, false);
    scene_clear(&s);
    for (int gpu = 0; gpu < 2; gpu++) {
        if (gpu) {
            sf_gpu_on();
            if (!granular_gpu_available()) break;
            scene_init_default(&s);
            t = granular_add_terrain_plane(&s, v3(0, 0, -1.0f), 1.0f, 20, GRAN_EARTH);
            vr_terrain_case(&s, t, "EARTH", false, true);
            scene_clear(&s);
        }
        if (!gpu && !full) { // the creature on the CPU takes minutes: only with the GPU (or `varredura escala`)
            sf_gpu_on();
            bool has = granular_gpu_available();
            sf_gpu_off();
            if (has) continue;
        }
        scene_init_default(&s); // the creature (armature, a deforming collider)
        t = granular_add_creature(&s, v3(0, 0, 0), GRAN_SAND);
        GranularSettings* gs = granular_terrain_settings(&s, t);
        gs->cell = 0.1f; // coarse: the case is the scale, not the detail
        vr_terrain_case(&s, t, "criatura", false, gpu != 0);
        scene_clear(&s);
    }
    // as in the app: deferred, the rest simulated by the background tick after each edit
    sf_gpu_on();
    g_vr_deferred = true;
    sim_set_deferred(true);
    scene_init_default(&s);
    t = granular_add_terrain_plane(&s, v3(0, 0, -1.0f), 1.0f, 20, GRAN_MUD);
    vr_terrain_case(&s, t, "MUD adiado", false, granular_gpu_available());
    scene_clear(&s);
    sim_set_deferred(false);
    g_vr_deferred = false;
    sf_gpu_off();
}

// --- The other simulations: scale, rotate and move their domains, emitters and colliders -------------------------------

// Low resolutions for the case (the edits are the case, not the detail)
static void vr_coarse(Scene* s) {
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        LiquidSettings* ls = liquid_settings_of(s, i);
        if (ls && ls->role == LIQ_DOMAIN) ls->resolution = 20;
        if (o->type == OBJ_VOLUME) {
            VolumeData* v = object_volume(s, o);
            if (v && v->source == VOL_SOURCE_SIM) v->smoke.max_resolution = 24;
        }
    }
}

// Move and rotate (dragged, then released) and play
static void vr_move_rotate(Scene* s, int o, int frames) {
    vec3 loc = s->objects[o].loc, rot = s->objects[o].rot;
    int f = s->frame_current;
    for (int k = 0; k < 3; k++) {
        sim_set_interactive(true);
        for (int step = 1; step <= 3; step++) {
            if (k == 0) s->objects[o].loc.x += 0.4f;
            if (k == 1) s->objects[o].rot.x += 0.5f;
            if (k == 2) s->objects[o].rot.z += 1.0f, s->objects[o].loc.z -= 0.3f;
            vr_apply(s);
        }
        sim_set_interactive(false);
        vr_apply(s);
        if (g_vr_deferred) sf_ticks(s, 400);
        for (int i = 0; i < frames; i++) vr_goto(s, ++f);
    }
    s->objects[o].loc = loc;
    s->objects[o].rot = rot;
    vr_apply(s);
}

// The object's mesh gains vertices and a face (the topology changes, as by editing it): the simulations that keep
// buffers by its vertex count meet the new count (the cloth's pin targets were overrun this way)
static void vr_topology_change(Scene* s, int o, int frames) {
    Object* ob = &s->objects[o];
    if (ob->type != OBJ_MESH || ob->mesh < 0 || ob->mesh >= s->mesh_cap || !s->meshes[ob->mesh].used) return;
    Mesh* m = &s->meshes[ob->mesh];
    uint32_t v[4];
    vec3 c = v3_scale(v3_add(m->bmin, m->bmax), 0.5f);
    for (int k = 0; k < 4; k++) v[k] = mesh_add_vert(m, v3_add(c, v3(0.1f * (k & 1), 0.1f * (k >> 1), 0.05f)));
    mesh_add_face(m, v, 4);
    for (int k = 0; k < 20; k++) mesh_add_vert(m, v3_add(c, v3(0.01f * k, 0, 0)));
    mesh_rebuild(m);
    int f = s->frame_current;
    for (int i = 0; i < frames; i++) vr_goto(s, ++f);
    vr_goto(s, 1);
    for (int i = 0; i < frames; i++) vr_goto(s, i + 2);
}

// Every object of the scene built by the case (from `first` on, and the given ones) edited in turn
static void vr_sim_case(Scene* s, const char* what, int first, int frames) {
    double t0 = tl_time_seconds();
    vr_coarse(s);
    for (int f = 1; f <= 3; f++) vr_goto(s, f);
    // the case simulates: some simulation type with instances has frame 3 (cached or baked)
    int types = 0, cached = 0;
    char which[256] = "";
    for (int t = 0; t < sim_type_count(); t++) {
        const SimType* ty = sim_type_at(t);
        if (!ty->count || ty->count(s) <= 0) continue;
        types++;
        uint8_t st = SIM_FRAME_NONE;
        if (ty->frame_states) ty->frame_states(s, 0, 3, 1, &st);
        else st = SIM_FRAME_CACHED;
        if (st == SIM_FRAME_CACHED || st == SIM_FRAME_BAKED) cached++;
        size_t l = strlen(which);
        snprintf(which + l, sizeof which - l, " %s=%d", ty->id, st);
    }
    CHECK((types > 0 && cached > 0) || s->particles.count > 0, "%s: a simulação existe e simula (%s)", what, which); // particles: no SimType
    int n = s->object_count;
    for (int i = first; i < n && i < s->object_count; i++) {
        if (s->objects[i].type == OBJ_CAMERA || s->objects[i].type == OBJ_LIGHT) continue;
        if (g_vr_verbose) printf("   %s: %s\n", what, s->objects[i].name);
        vr_scale_sweep(s, i, frames, 3.0f, NULL);
        vr_move_rotate(s, i, frames);
    }
    for (int i = first; i < n && i < s->object_count; i++) vr_topology_change(s, i, frames);
    vr_goto(s, 1);
    if (g_vr_verbose) printf("   %s: %.1f s\n", what, tl_time_seconds() - t0);
    CHECK(true, "%s", what);
}

static void test_varredura_sims_scale(bool full) {
    printf("-- simulações: escala, rotação e movimento de domínios, emissores e colisores (arraste, play, cache, pulo)\n");
    sf_gpu_on(); // as in the app (each simulation on the GPU when it has one)
    static Scene s;
    char name[160];
    for (int p = 0; p < smoke_preset_count(); p++) { // fire and smoke
        if (!full && p % 7) continue;
        scene_init_empty(&s);
        smoke_preset_apply(&s, p, v3(0, 0, 0), NULL);
        snprintf(name, sizeof name, "fumaça %d", p);
        vr_sim_case(&s, name, 0, 2);
        scene_clear(&s);
    }
    for (int p = 0; p < LQP_COUNT; p++) { // liquids
        if (!full && p % 6) continue;
        scene_init_default(&s);
        int first = s.object_count;
        liquid_preset_build(&s, p, v3(0, 0, 0));
        snprintf(name, sizeof name, "líquido %d", p);
        vr_sim_case(&s, name, first, 2);
        scene_clear(&s);
    }
    for (int p = 0; p < RIGID_PRESET_COUNT; p++) { // rigid bodies: the first objects of each preset (a few)
        scene_init_empty(&s);
        rigid_preset_build(&s, p, v3(0, 0, 0));
        int n = s.object_count;
        snprintf(name, sizeof name, "corpos rígidos %d", p);
        vr_sim_case(&s, name, n > 3 ? n - 3 : 0, 2);
        scene_clear(&s);
    }
    { // cloth, soft bodies, ropes
        scene_init_empty(&s);
        cloth_scene_flag(&s, v3(0, 0, 0));
        vr_sim_case(&s, "tecido: bandeira", 0, 2);
        scene_clear(&s);
        scene_init_empty(&s);
        cloth_scene_tablecloth(&s, v3(0, 0, 0));
        vr_sim_case(&s, "tecido: toalha", 0, 2);
        scene_clear(&s);
        scene_init_empty(&s);
        cloth_scene_soft(&s, v3(0, 0, 0), NULL, true, "Gelatina");
        vr_sim_case(&s, "corpo macio", 0, 2);
        scene_clear(&s);
        scene_init_empty(&s);
        cloth_scene_rope(&s, v3(0, 0, 1), "Corda", NULL, 2.0f, 24);
        vr_sim_case(&s, "corda", 0, 2);
        scene_clear(&s);
    }
    for (int p = 0; p < PART_PRESET_COUNT; p++) { // particles from the default cube
        if (!full && p % 3) continue;
        scene_init_default(&s);
        int sys = particles_add_system(&s, 0);
        if (sys >= 0) particles_apply_preset(&s, sys, p);
        snprintf(name, sizeof name, "partículas %d", p);
        vr_sim_case(&s, name, 0, 2);
        scene_clear(&s);
    }
    { // grass, destruction, plants, hair
        scene_init_empty(&s);
        GrassSettings g;
        grass_settings_defaults(&g);
        g.density = 50.0f;
        grass_add_field(&s, v3(0, 0, 0), 4.0f, 0.2f, &g);
        vr_sim_case(&s, "grama", 0, 2);
        scene_clear(&s);
        scene_init_default(&s);
        FractureSettings fs;
        fracture_settings_defaults(&fs);
        fs.count = 12;
        DestrGlue glue;
        destr_glue_defaults(&glue);
        char err[256] = "";
        int d = destruction_fracture(&s, 0, &fs, &glue, NULL, 0, 0, err, sizeof err);
        CHECK(d >= 0, "destruição: fratura (%s)", err);
        vr_sim_case(&s, "destruição", 0, 2);
        scene_clear(&s);
        scene_init_empty(&s);
        destruction_add_bricks(&s, v3(0, 0, 0), 1.0f, 0.6f, 0.2f, 0.25f, 0.1f, &glue);
        vr_sim_case(&s, "tijolos", 0, 2);
        scene_clear(&s);
        scene_init_empty(&s);
        FoliageGen gen;
        FoliagePhys phys;
        foliage_gen_defaults(&gen, PLANT_TREE);
        foliage_phys_defaults(&phys, PLANT_TREE);
        foliage_add_plant(&s, &gen, &phys, v3(0, 0, 0));
        vr_sim_case(&s, "árvore", 0, 2);
        scene_clear(&s);
        th_demo_scene(&s);
        Hair* h = th_find_hair(&s, "Cabeça", NULL);
        if (h) h->dyn.on = true, hair_changed(h);
        vr_sim_case(&s, "hair", 0, 2);
        scene_clear(&s);
    }
    // as in the app: deferred, the background tick simulates the rest after each edit
    g_vr_deferred = true;
    sim_set_deferred(true);
    scene_init_empty(&s);
    smoke_preset_apply(&s, 4, v3(0, 0, 0), NULL);
    vr_sim_case(&s, "fumaça adiada", 0, 2);
    scene_clear(&s);
    scene_init_default(&s);
    int first = s.object_count;
    liquid_preset_build(&s, 0, v3(0, 0, 0));
    vr_sim_case(&s, "líquido adiado", first, 2);
    scene_clear(&s);
    scene_init_empty(&s);
    cloth_scene_flag(&s, v3(0, 0, 0));
    vr_sim_case(&s, "tecido adiado", 0, 2);
    scene_clear(&s);
    sim_set_deferred(false);
    g_vr_deferred = false;
    sf_gpu_off();
}

// --- The demo scenes of every `*-scene` mode: open, play, save and open again, render in the three engines, export and
// import every format, delete and duplicate each object (`varredura cenas <pasta>`) --------------------------------

static void vr_render_engines(Scene* s, const char* what) {
    RenderSettings keep = s->render;
    s->render.res_x = 48;
    s->render.res_y = 27;
    s->render.res_percent = 100;
    s->render.samples = 2;
    s->render.denoise = 0;
    s->render.rt.final_frames = 2;
    char err[256] = "";
    for (int e = 0; e < 2; e++) { // Ray Tracing and Render X on the CPU
        s->render.engine = e;
        RenderJob* j = render_start_ex(s, NULL, 2, 0, err, sizeof err);
        if (j) {
            RenderStatus st;
            wait_render(j, &st);
            render_free(j);
        } else if (g_vr_verbose) {
            printf("   %s: CPU motor %d: %s\n", what, e, err);
        }
    }
    if (g_gpu_ok)
        for (int e = 0; e < 3; e++) { // and on the GPU, with the real time engine
            s->render.engine = e;
            if (e == 2) {
                rt_test_device();
                RtJob* rj = rt_job_start(&g_gpu, s, NULL, err, sizeof err);
                if (rj) {
                    while (rt_job_step(rj)) {
                    }
                    rt_job_free(rj);
                }
                continue;
            }
            GpuRenderJob* j = gpu_render_start_ex(&g_gpu, s, NULL, 2, err, sizeof err);
            if (j) {
                gpu_render_wait(j);
                gpu_render_free(j);
            } else if (g_vr_verbose) {
                printf("   %s: GPU motor %d: %s\n", what, e, err);
            }
        }
    s->render = keep;
}

static void vr_export_import(Scene* s, const char* what, const char* dir) {
    for (int c = 0; c < IO_CAT_COUNT; c++)
        for (int i = 0; i < io_format_count(c); i++) {
            const IoFormat* f = io_format_at(c, i);
            char path[1200], ext[16] = "";
            sscanf(f->extensions, "%15[^;]", ext);
            snprintf(path, sizeof path, "%s/vr_export.%s", dir, ext);
            char err[256] = "";
            bool ok = false;
            if (f->id == IO_FMT_BLEND) {
                BlendExportOptions bo;
                blend_export_options_default(&bo);
                ok = blend_export_file(s, path, &bo, NULL, err, sizeof err);
            } else if (f->can_export && f->export_file) {
                IoImportOptions io;
                IoExportOptions eo;
                io_import_options_default(&io);
                io_export_options_default(&eo);
                io_format_defaults(f, &io, &eo);
                ok = f->export_file(s, path, &eo, NULL, err, sizeof err);
            }
            if (!ok) {
                if (g_vr_verbose && f->can_export) printf("   %s: exportar %s: %s\n", what, ext, err);
                continue;
            }
            static Scene d;
            scene_init_default(&d);
            if (f->id == IO_FMT_BLEND) {
                BlendImportOptions bi;
                blend_import_options_default(&bi);
                BlendImport rep;
                memset(&rep, 0, sizeof rep);
                blend_import_file(&d, path, &bi, &rep, err, sizeof err);
                blend_import_free(&rep);
            } else if (f->can_import && f->import_file) {
                IoImportOptions io;
                IoExportOptions eo;
                io_import_options_default(&io);
                io_export_options_default(&eo);
                io_format_defaults(f, &io, &eo);
                if (!f->import_file(&d, path, &io, NULL, err, sizeof err) && g_vr_verbose)
                    printf("   %s: importar %s: %s\n", what, ext, err);
            }
            for (int fr = 1; fr <= 3; fr++) vr_goto(&d, fr);
            RenderScene rs;
            if (render_scene_build(&d, &rs, err, sizeof err)) render_scene_free(&rs);
            scene_clear(&d);
            tl_remove_file(path);
        }
}

static bool vr_load(Scene* s, const char* path) {
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    if (!scene_load_file(s, &v, path, err, sizeof err)) {
        printf("   %s: %s\n", path, err);
        return false;
    }
    return true;
}

static void vr_scene_file(const char* path, const char* dir) {
    static Scene s, s2;
    const char* what = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
    double t0 = tl_time_seconds();
    if (!vr_load(&s, path)) {
        CHECK(false, "%s: abrir", what);
        return;
    }
    for (int f = 1; f <= 4; f++) vr_goto(&s, f);
    vr_goto(&s, 2);
    char tmp[1200];
    snprintf(tmp, sizeof tmp, "%s/vr_resave.tlend", dir);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool saved = scene_save_file(&s, &v, tmp, err, sizeof err);
    bool reloaded = saved && vr_load(&s2, tmp);
    CHECK(saved && reloaded && s2.object_count == s.object_count, "%s: salvar e abrir de novo (%d objetos, %s)", what,
          s.object_count, err);
    if (reloaded) scene_clear(&s2);
    tl_remove_file(tmp);
    vr_render_engines(&s, what);
    vr_export_import(&s, what, dir);
    int n = s.object_count;
    scene_clear(&s);
    // each object deleted on its own (the others that reference it: constraints, modifiers, particles, hair surfaces,
    // colliders, instanced collections), the scene evaluated and built for the render
    int step = n > 40 ? n / 40 : 1;
    for (int i = 0; i < n; i += step) {
        if (!vr_load(&s, path)) break;
        if (i < s.object_count) {
            vr_goto(&s, 2);
            scene_deselect_all(&s);
            s.objects[i].selected = true;
            s.active = i;
            int freed[64];
            scene_delete_selected(&s, freed, 64);
            for (int f = 1; f <= 3; f++) vr_goto(&s, f);
            RenderScene rs;
            if (render_scene_build(&s, &rs, err, sizeof err)) render_scene_free(&rs);
        }
        scene_clear(&s);
    }
    // everything duplicated (copies and linked copies), then all deleted
    if (vr_load(&s, path)) {
        scene_select_all(&s);
        scene_duplicate_selected(&s);
        vr_goto(&s, 2);
        scene_select_all(&s);
        scene_duplicate_selected_ex(&s, true);
        for (int f = 1; f <= 3; f++) vr_goto(&s, f);
        scene_select_all(&s);
        int freed[256];
        scene_delete_selected(&s, freed, 256);
        for (int f = 1; f <= 3; f++) vr_goto(&s, f);
        scene_clear(&s);
    }
    if (g_vr_verbose) printf("   %s: %.1f s\n", what, tl_time_seconds() - t0);
}

typedef struct VrNames {
    char** v;
    int n, cap;
} VrNames;
static void vr_name_add(void* user, const char* name) {
    VrNames* l = user;
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 64;
        l->v = realloc(l->v, sizeof(char*) * (size_t)l->cap);
    }
    l->v[l->n++] = _strdup(name);
}
static int vr_name_cmp(const void* a, const void* b) { return strcmp(*(char* const*)a, *(char* const*)b); }

static void test_varredura_scenes(const char* dir) {
    printf("-- cenas de demonstração: abrir, tocar, salvar, renderizar, exportar/importar, apagar e duplicar objetos (%s)\n", dir);
    char err[256] = "";
    if (!g_gpu_ok) g_gpu_ok = test_gpu_device(err, sizeof err);
    sf_gpu_on();
    VrNames names = { 0 };
    tl_list_dir(dir, vr_name_add, &names);
    qsort(names.v, (size_t)names.n, sizeof names.v[0], vr_name_cmp);
    const char* only = getenv("TLENDER_VR_ONLY");
    int done = 0;
    for (int i = 0; i < names.n; i++) {
        const char* nm = names.v[i];
        size_t l = strlen(nm);
        if (l < 6 || strcmp(nm + l - 6, ".tlend") != 0 || strncmp(nm, "vr_", 3) == 0) continue;
        if (only && !strstr(nm, only)) continue;
        char path[1200];
        snprintf(path, sizeof path, "%s/%s", dir, nm);
        if (g_vr_verbose) printf("   %s\n", nm);
        vr_scene_file(path, dir);
        done++;
    }
    for (int i = 0; i < names.n; i++) free(names.v[i]);
    free(names.v);
    sf_gpu_off();
    CHECK(done > 0, "cenas: %d arquivos", done);
}

// --- Regressions of the crashes the sweep found ------------------------------------------------------------------------

static void test_varredura_regressions(void) {
    printf("-- varredura: regressões (F12 no Tempo real sem câmera, câmera -1)\n");
    static Scene s;
    scene_init_default(&s);
    for (int i = s.object_count - 1; i >= 0; i--) // no camera
        if (s.objects[i].type == OBJ_CAMERA) {
            scene_deselect_all(&s);
            s.objects[i].selected = true;
            int freed[8];
            scene_delete_selected(&s, freed, 8);
        }
    CHECK(render_find_camera(&s) < 0, "cena sem câmera");
    RenderCamera c;
    render_camera_from_scene(&s, -1, 64, 36, &c);
    CHECK(c.width == 64 && c.height == 36 && isfinite(c.half_w) && v3_len(c.fwd) > 0.5f,
          "render_camera_from_scene(-1): a vista padrão, sem ler objects[-1]");
    char err[256] = "";
    if (!g_gpu_ok) g_gpu_ok = test_gpu_device(err, sizeof err);
    if (g_gpu_ok) {
        rt_test_device();
        err[0] = 0;
        RtJob* j = rt_job_start(&g_gpu, &s, NULL, err, sizeof err);
        CHECK(!j && err[0], "Tempo real sem câmera: recusado com mensagem (%s)", err);
        if (j) rt_job_free(j);
    }
    scene_clear(&s);
    // Add > Hair > Empty, then the undo step copies it (hair_copy read start[0] of guides never allocated)
    scene_init_default(&s);
    int ho = scene_add_hair(&s, 0, HAIR_PRESET_EMPTY);
    Hair* h = ho >= 0 ? object_hair(&s, &s.objects[ho]) : NULL;
    Hair copy;
    bool ok = h && hair_copy(&copy, h);
    CHECK(ok && copy.guides.count == 0 && copy.guides.start && copy.guides.start[0] == 0,
          "hair vazio copiado (o passo de desfazer de Adicionar > Hair > vazio)");
    if (ok) hair_free(&copy);
    for (int f = 1; f <= 3; f++) vr_goto(&s, f);
    scene_clear(&s);
}

static void test_varredura_all(void) {
    test_varredura_regressions();
    test_varredura_terrain_scale(false);
    test_varredura_sims_scale(false);
}

static int test_varredura_main(int argc, char** argv) {
    const char* what = argc > 2 ? argv[2] : "";
    g_vr_verbose = getenv("TLENDER_VR_VERBOSE") != NULL;
    if (strcmp(what, "escala") == 0) test_varredura_terrain_scale(true);
    else if (strcmp(what, "sims") == 0) test_varredura_sims_scale(true);
    else if (strcmp(what, "regressoes") == 0) test_varredura_regressions();
    else if (strcmp(what, "cenas") == 0 && argc > 3) test_varredura_scenes(argv[3]);
    else test_varredura_all();
    return 0;
}

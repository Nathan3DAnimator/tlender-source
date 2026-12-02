// The Rendered viewport (session B of wave 0.07): "the render gets stuck at sample 1, or stays on the 2 px preview".
// For every demo scene, as the app does each UI frame (app_sim_tick, app_evaluate, app_viewport_render_tick): evaluating
// the scene again without changing anything gives the same scene hash (viewport_hash.c), and a viewport job driven by the
// same rules (coarse pass, halved after each shown pass, then the samples at full resolution) reaches its samples
// instead of restarting. Ray Tracing and Render X, GPU and CPU, parked and after playing a few frames.
// `tlender_tests viewport [nome]`; TLENDER_VP_VERBOSE=1 prints every restart and its reason.

#include "../src/hair_render.h"
#include "../src/viewport_hash.h"

static uint64_t vp_fnv(const void* p, size_t n) {
    const unsigned char* b = p;
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

typedef struct VpDrive {
    Scene* s;
    View3D v;
    bool gpu;
    GpuRenderJob* g;
    RenderJob* c;
    uint64_t hs, hv;
    RenderCamera cam;
    int divider, shown, samples;
    double sample_cost, last_show;
    double scene_t;
    int scene_restarts, view_restarts, passes;
    char why[600];
    VpHash prev, now;
    char err[256];
} VpDrive;

static bool vp_verbose(void) {
    const char* e = getenv("TLENDER_VP_VERBOSE");
    return e && e[0] == '1';
}

static void vpd_stop(VpDrive* d) {
    if (d->g) gpu_render_free(d->g);
    if (d->c) render_free(d->c);
    d->g = NULL;
    d->c = NULL;
    d->hs = d->hv = 0;
}

// The app's frame before the viewport: simulations a slice at a time (held while nothing plays), then the evaluation.
static bool g_vpd_sims_busy; // the last frame stepped simulations toward the scene frame (app_sim_busy)

static void vpd_evaluate(Scene* s) {
    sim_set_deferred(true);
    sim_set_interactive(false);
    g_vpd_sims_busy = sim_background_tick(s, 0.025);
    scene_evaluate(s, -1);
}

// app_set_frame without the App
static void vpd_set_frame(Scene* s, int frame) {
    if (frame < s->frame_start) frame = s->frame_start;
    if (frame > s->frame_end) frame = s->frame_end;
    scene_hair_catch_up(s, frame);
    sim_catch_up(s, frame);
    s->frame_current = frame;
    anim_evaluate_scene(s, (float)frame);
    scene_update_world(s);
}

static void vpd_pass(VpDrive* d, int divider) {
    RenderCamera c = d->cam;
    c.width = c.width / divider > 1 ? c.width / divider : 1;
    c.height = c.height / divider > 1 ? c.height / divider : 1;
    d->divider = divider;
    d->shown = 0;
    d->last_show = 0.0;
    d->passes++;
    gpu_render_restart(d->g, &c, divider > 1 ? 1 : d->samples);
}

// One UI frame of app_viewport_render_tick / viewport_tick (without the texture: "shown" is the samples read).
static void vpd_tick(VpDrive* d) {
    Scene* s = d->s;
    d->now.detail = true;
    uint64_t hs = vp_scene_hash(s, false, true, &d->now);
    // viewport_show: the running pass when it has new samples (coarse at once, full resolution every 0.1 s)
    if (d->g || d->c) {
        RenderStatus st;
        bool ok = true;
        if (d->g) {
            ok = gpu_render_collect(d->g);
            gpu_render_get_status(d->g, &st);
        } else {
            render_get_status(d->c, &st);
        }
        double now = tl_time_seconds();
        if (ok && st.samples_done > d->shown && (d->shown == 0 || st.finished || now - d->last_show >= 0.1)) {
            d->shown = st.samples_done;
            d->last_show = now;
            size_t px = (size_t)st.width * st.height;
            double gs = d->g ? gpu_render_sample_seconds(d->g) / (double)px : 0.0;
            if (px >= 16384 && gs > 0.0) d->sample_cost = d->sample_cost > 0.0 ? 0.5 * (d->sample_cost + gs) : gs;
        }
    }
    RenderCamera cam;
    vp_camera_from_view(&d->v, &cam);
    vp_job_resolution(&cam, vp_pixel_size(0, 1.0f, d->gpu));
    uint64_t hv = vp_fnv(&cam, sizeof cam) ^ (uint64_t)d->samples;
    if (hs != d->hs && d->hs && (d->g || d->c) && vp_hold_scene_restart(g_vpd_sims_busy, tl_time_seconds() - d->scene_t))
        hs = d->hs; // as the app: simulations catching up, at most one restart a second
    if (hs != d->hs) d->scene_t = tl_time_seconds();
    if (hs != d->hs || hv != d->hv) {
        bool scene = hs != d->hs;
        if (d->hs || d->hv) {
            if (scene) {
                d->scene_restarts++;
                vp_hash_diff(s, &d->prev, &d->now, d->why, sizeof d->why);
            } else {
                d->view_restarts++;
                snprintf(d->why, sizeof d->why, "view");
            }
            if (vp_verbose()) printf("    recomeço (%s) no quadro %d: %s\n", scene ? "cena" : "vista", s->frame_current, d->why);
        }
        vp_hash_copy(&d->prev, &d->now);
        bool rebuild = scene || (!d->g && !d->c) || cam.width != d->cam.width || cam.height != d->cam.height;
        d->hs = hs;
        d->hv = hv;
        d->cam = cam;
        if (d->gpu) {
            if (rebuild) {
                if (d->g) gpu_render_free(d->g);
                hair_render_viewport = true;
                d->g = gpu_render_create(&g_gpu, s, &cam, d->samples, d->err, sizeof d->err);
                hair_render_viewport = false;
                gpu_render_set_batch_target(d->g, 0.008);
            }
            if (d->g) vpd_pass(d, vp_divider(d->sample_cost, 0.0, cam.width, cam.height, 0.010));
        } else {
            if (d->c) render_free(d->c);
            hair_render_viewport = true;
            d->c = render_start_ex(s, &cam, d->samples, tl_cpu_count() > 2 ? tl_cpu_count() - 1 : 1, d->err, sizeof d->err);
            hair_render_viewport = false;
            d->divider = 1;
            d->shown = 0;
            d->passes++;
        }
    } else if (d->g && d->divider > 1 && d->shown > 0) {
        vpd_pass(d, d->divider / 2);
    }
    if (d->g) gpu_render_step(d->g);
}

static bool vpd_done(const VpDrive* d) {
    RenderStatus st;
    if (d->g) gpu_render_get_status(d->g, &st);
    else if (d->c) render_get_status(d->c, &st);
    else return false;
    return st.finished && !st.cancelled && d->divider == 1 && d->shown >= d->samples && st.width == d->cam.width;
}

// The job's state in a check's message
static const char* vpd_state(const VpDrive* d) {
    static char buf[160];
    RenderStatus st = { 0 };
    if (d->g) gpu_render_get_status(d->g, &st);
    else if (d->c) render_get_status(d->c, &st);
    snprintf(buf, sizeof buf, "%d/%d amostras em %dx%d, pixels de %d, mostradas %d%s%s%s", st.samples_done, st.samples_total,
             st.width, st.height, d->divider, d->shown, st.compiling ? ", compilando" : "", st.fallback ? ", kernel genérico" : "",
             st.cancelled ? ", cancelado" : "");
    return buf;
}

// Drives frames until the job finished its samples at full resolution (or `seconds` pass). Each frame re-evaluates the
// scene, as the app. Returns the frames it took (-1: never finished).
static int vpd_run(VpDrive* d, double seconds) {
    double t0 = tl_time_seconds(), compiling = 0.0, last = t0;
    for (int f = 0;; f++) {
        double now = tl_time_seconds();
        if (now - t0 - compiling > seconds || now - t0 > 900.0) break; // the kernels compiling (minutes cold) don't count
        vpd_evaluate(d->s);
        vpd_tick(d);
        if (vpd_done(d)) return f + 1;
        RenderStatus st = { 0 };
        if (d->g) gpu_render_get_status(d->g, &st);
        now = tl_time_seconds();
        if (st.compiling) compiling += now - last;
        last = now;
        if (!d->g && !d->c && d->err[0]) return -1;
        if (st.finished && st.cancelled) {
            snprintf(d->err, sizeof d->err, "job cancelado");
            return -1;
        }
        if (d->c || st.compiling) tl_sleep_seconds(0.002); // the CPU job runs on its threads; the compile threads run
    }
    return -1;
}

typedef struct VpScene {
    const char* name;
    int (*file)(const char* path); // writes a .tlend (the demo scene's generator) ...
    int (*build)(Scene* s, View3D* v); // ... or builds it in place (0 = ok)
    int play;                          // frames to play before parking (animation, simulations)
    const char* path;                  // a .tlend to open (`tlender_tests viewport <arquivo.tlend>`)
} VpScene;

// Demo scenes written by their generators (the same files the `*-scene` modes write)
static int vps_hair(const char* p) { return make_hair_scene(p, true); }
static int vps_grass(const char* p) {
    char* av[] = { "t", "grass-scene", (char*)p, "20", "100" };
    return test_grass_main(5, av);
}
static int vps_particles(const char* p) {
    char* av[] = { "t", "particles-scene", (char*)p, "0.05" };
    return test_particles_main(4, av);
}
static int vps_collections(const char* p) {
    char* av[] = { "t", "collections-scene", (char*)p };
    return test_particles_main(3, av);
}
static int vps_compositor(const char* p) {
    char* av[] = { "t", "compositor-scene", (char*)p };
    return test_compositor_main(3, av);
}
static int vps_shapekeys(const char* p) {
    char* av[] = { "t", "shapekeys-scene", (char*)p };
    return test_shapekeys_main(3, av);
}
static int vps_modeling(const char* p) {
    char* av[] = { "t", "modeling-scene", (char*)p };
    return test_modeling_main(3, av);
}
static int vps_texturing(const char* p) {
    char* av[] = { "t", "texturing-scene", (char*)p };
    return test_texturing_main(3, av);
}
static int vps_sculpt(const char* p) {
    char* av[] = { "t", "sculpt-scene", (char*)p, "0.05" };
    return test_sculpt_main(4, av);
}

// Scenes built in place (the simulations' presets, as Add > Simulation makes them on the default scene)
static int vpb_smoke(Scene* s, View3D* v) {
    (void)v;
    return smoke_preset_apply(s, smoke_preset_find("campfire"), v3(0, 0, 0), NULL) >= 0 ? 0 : 1;
}
static int vpb_liquid(Scene* s, View3D* v) {
    (void)v;
    return liquid_preset_build(s, 0, v3(0, 0, 0)) >= 0 ? 0 : 1;
}
static int vpb_terrain(Scene* s, View3D* v) {
    (void)v;
    return granular_add_terrain_plane(s, v3(0, 0, -1.0f), 6.0f, 150, GRAN_MUD) >= 0 ? 0 : 1;
}
static int vpb_creature(Scene* s, View3D* v) {
    (void)v;
    return granular_add_creature(s, v3(0, 0, 0), GRAN_SAND) >= 0 ? 0 : 1;
}
static int vpb_rigid(Scene* s, View3D* v) {
    (void)v;
    return rigid_preset_build(s, 0, v3(0, 0, 0)) >= 0 ? 0 : 1;
}
static int vpb_cloth(Scene* s, View3D* v) {
    (void)v;
    return cloth_scene_tablecloth(s, v3(3, 0, 0)) >= 0 && cloth_scene_flag(s, v3(-3, 0, 0)) >= 0 ? 0 : 1;
}
static int vpb_foliage(Scene* s, View3D* v) {
    (void)v;
    FoliageGen g;
    FoliagePhys p;
    foliage_gen_defaults(&g, 0);
    foliage_phys_defaults(&p, 0);
    return foliage_add_plant(s, &g, &p, v3(3, 0, 0)) >= 0 ? 0 : 1;
}
static int vpb_bricks(Scene* s, View3D* v) {
    (void)v;
    return destruction_add_bricks(s, v3(0, 3, 0), 2.0f, 1.5f, 0.2f, 0.4f, 0.2f, 0) >= 0 ? 0 : 1;
}

static int vpb_fracture(Scene* s, View3D* v) { // the default cube fractured (pieces, glue, debris) above a floor
    (void)v;
    FractureSettings fs;
    DestrGlue g;
    fracture_settings_defaults(&fs);
    destr_glue_defaults(&g);
    fs.count = 24;
    s->objects[0].loc.z = 2.0f;
    scene_update_world(s);
    char err[256] = "";
    if (destruction_fracture(s, 0, &fs, &g, NULL, 0, 0, err, sizeof err) < 0) {
        printf("    fratura: %s\n", err);
        return 1;
    }
    int fl = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0)); // a passive floor: the pieces land and break (debris)
    if (fl < 0) return 1;
    s->objects[fl].scale = v3(10, 10, 1);
    for (int i = 0; i < s->object_count; i++) s->objects[i].selected = i == fl;
    rigid_ops_add(s, RB_PASSIVE);
    scene_update_world(s);
    return 0;
}

static const VpScene VP_SCENES[] = {
    { "padrão", NULL, NULL, 0 },
    { "hair", vps_hair, NULL, 6 },
    { "grama", vps_grass, NULL, 6 },
    { "partículas", vps_particles, NULL, 6 },
    { "coleções", vps_collections, NULL, 4 },
    { "fumaça", NULL, vpb_smoke, 6 },
    { "líquido", NULL, vpb_liquid, 4 },
    { "terreno", NULL, vpb_terrain, 4 },
    { "criatura", NULL, vpb_creature, 4 },
    { "rígidos", NULL, vpb_rigid, 6 },
    { "tecido", NULL, vpb_cloth, 6 },
    { "vegetação", NULL, vpb_foliage, 6 },
    { "tijolos", NULL, vpb_bricks, 4 },
    { "fratura", NULL, vpb_fracture, 8 },
    { "rt-scene", rt_scene_file, NULL, 0 },
    { "lighting", lighting_scene, NULL, 0 },
    { "world", world_scene, NULL, 0 },
    { "simnodes", simnodes_scene, NULL, 0 },
    { "compositor", vps_compositor, NULL, 0 },
    { "shapekeys", vps_shapekeys, NULL, 6 },
    { "rigperf", make_rigperf_scene, NULL, 6 },
    { "modeling", vps_modeling, NULL, 0 },
    { "udim", make_udim_scene, NULL, 0 },
    { "mblur", mblur_scene, NULL, 4 },
    { "anim-demo", make_anim_demo, NULL, 6 },
    { "texturing", vps_texturing, NULL, 0 },
    { "sculpt", vps_sculpt, NULL, 0 },
    { "smooth", make_smooth_scene, NULL, 0 },
};

static bool vp_load(const VpScene* sc, Scene* s, View3D* v) {
    view3d_init(v);
    if (sc->path) {
        char err[256] = "";
        if (!scene_load_file(s, v, sc->path, err, sizeof err)) {
            printf("    abrir %s: %s\n", sc->path, err);
            return false;
        }
    } else if (sc->file) {
        const char* path = "tlender_vp_scene.tlend";
        if (sc->file(path) != 0) return false;
        char err[256] = "";
        bool ok = scene_load_file(s, v, path, err, sizeof err);
        if (!ok) printf("    abrir %s: %s\n", sc->name, err);
        tl_remove_file(path);
        if (!ok) return false;
    } else {
        scene_init_default(s);
        if (sc->build && sc->build(s, v) != 0) return false;
    }
    s->gpu_skinning = true; // as the app (the renderer skins on the GPU; object_eval_mesh fills the CPU copy on demand)
    view3d_set_rect(v, 0, 0, 960, 540, 1.0f, 1.0f); // a 960 x 540 viewport (GPU: no half resolution; CPU: a third)
    view3d_update(v);
    scene_evaluate(s, -1);
    return true;
}

static void test_viewport_scene(const VpScene* sc, bool gpu, int engine) {
    static Scene s;
    VpDrive d;
    memset(&d, 0, sizeof d);
    d.s = &s;
    d.gpu = gpu;
    d.samples = gpu ? 32 : 4;
    const char* label = gpu ? (engine == RENDER_ENGINE_X ? "GPU Render X" : "GPU Ray Tracing")
                            : (engine == RENDER_ENGINE_X ? "CPU Render X" : "CPU Ray Tracing");
    if (!vp_load(sc, &s, &d.v)) {
        CHECK(false, "viewport %s: a cena foi montada", sc->name);
        return;
    }
    s.render.engine = engine;
    // 1. Evaluating again without changing anything gives the same hash (after the simulations settle on the frame)
    for (int i = 0; i < 6; i++) vpd_evaluate(&s);
    VpHash a = { 0 }, b = { 0 };
    a.detail = b.detail = true;
    uint64_t h0 = vp_scene_hash(&s, false, true, &a);
    int changes = 0;
    char why[600] = "";
    for (int i = 0; i < 8; i++) {
        vpd_evaluate(&s);
        uint64_t h = vp_scene_hash(&s, false, true, &b);
        if (h != h0) {
            if (!changes) vp_hash_diff(&s, &a, &b, why, sizeof why);
            changes++;
            vp_hash_copy(&a, &b);
            h0 = h;
        }
    }
    CHECK(changes == 0, "viewport %s (%s): o hash da cena não muda sem nada mudar (%d mudanças: %s)", sc->name, label, changes, why);
    // 2. Parked: the job reaches its samples at full resolution without restarting
    int frames = vpd_run(&d, gpu ? 60.0 : 90.0);
    CHECK(frames > 0 && d.scene_restarts == 0 && d.view_restarts == 0,
          "viewport %s (%s): chega a %d amostras na resolução cheia (%d quadros, %d passes, recomeços cena %d vista %d: %s; %s; %s)",
          sc->name, label, d.samples, frames, d.passes, d.scene_restarts, d.view_restarts, d.why, d.err, vpd_state(&d));
    // 3. After playing a few frames and stopping, the same
    if (sc->play > 0 && s.frame_end > s.frame_start) {
        for (int f = 1; f <= sc->play; f++) { // playing: no background simulation tick (app_sim_tick holds while playing)
            vpd_set_frame(&s, s.frame_start + f);
            scene_evaluate(&s, -1);
            g_vpd_sims_busy = false;
            vpd_tick(&d);
        }
        d.scene_restarts = d.view_restarts = 0;
        d.why[0] = 0;
        vpd_evaluate(&s); // the frame the playback stopped at
        vpd_tick(&d);
        d.scene_restarts = 0;
        frames = vpd_run(&d, gpu ? 60.0 : 90.0);
        CHECK(frames > 0 && d.scene_restarts <= 2, // an asynchronous simulation (the liquid on the GPU) may hand its last frame a tick later
              "viewport %s (%s): parado no quadro %d depois de tocar, chega a %d amostras (%d quadros, %d recomeços: %s; %s; %s)",
              sc->name, label, s.frame_current, d.samples, frames, d.scene_restarts, d.why, d.err, vpd_state(&d));
        // 4. An edit drops the simulations' caches while parked there: the app simulates the frames again a slice per UI
        // frame (sim_background_tick) and what the scene shows changes with every slice. The viewport follows at most
        // once a second meanwhile and refines to the end once the simulations reach the frame.
        sim_reset_all(&s);
        d.scene_restarts = 0;
        d.why[0] = 0;
        double t0 = tl_time_seconds();
        int busy_frames = 0;
        for (int i = 0; i < 2000 && tl_time_seconds() - t0 < 120.0; i++) {
            vpd_evaluate(&s);
            if (!g_vpd_sims_busy) break;
            busy_frames++;
            vpd_tick(&d);
        }
        double busy_s = tl_time_seconds() - t0;
        int during = d.scene_restarts;
        frames = vpd_run(&d, gpu ? 60.0 : 90.0);
        if (vp_verbose()) printf("    %s (%s): simulação refeita em %d quadros de UI (%.2f s), %d recomeços nesse tempo\n", sc->name,
                                 label, busy_frames, busy_s, during);
        CHECK(frames > 0 && during <= (int)busy_s + 2,
              "viewport %s (%s): simulação refeita no quadro %d (%.1f s, %d quadros de UI): no máximo um recomeço por segundo (%d) e "
              "chega a %d amostras depois (%d quadros; %s; %s)",
              sc->name, label, s.frame_current, busy_s, busy_frames, during, d.samples, frames, d.why, vpd_state(&d));
    }
    if (vp_verbose()) printf("    %s (%s): %d passes\n", sc->name, label, d.passes);
    vpd_stop(&d);
    vp_hash_free(&d.prev);
    vp_hash_free(&d.now);
    vp_hash_free(&a);
    vp_hash_free(&b);
    scene_clear(&s);
}

static double vp_mean(const float* c, int px) {
    double m = 0.0;
    for (int i = 0; i < px * 3; i++) m += isfinite(c[i]) ? c[i] : 1e9;
    return m / (px * 3);
}

// F12 (app_render_start / app_render_tick / app_render_refresh): a job ends with its samples and an image, a cancelled
// one ends too, and a finished job restarted (the viewport's reuse) renders again.
static void test_viewport_final(bool cpu) {
    printf("Render final: termina, mostra a imagem, cancela\n");
    static Scene s;
    scene_init_default(&s);
    s.render.res_x = 320;
    s.render.res_y = 180;
    s.render.res_percent = 100;
    s.render.samples = 8;
    scene_evaluate(&s, -1);
    float* c = malloc(sizeof(float) * 3 * 320 * 180);
    for (int engine = 0; engine < 2 && c; engine++) {
        s.render.engine = engine;
        const char* en = engine ? "Render X" : "Ray Tracing";
        if (g_gpu_ok) {
            char err[256] = "";
            GpuRenderJob* j = gpu_render_start(&g_gpu, &s, err, sizeof err);
            CHECK(j != NULL, "F12 GPU %s: o job começa (%s)", en, err);
            if (j) {
                double t0 = tl_time_seconds();
                RenderStatus st;
                do {
                    gpu_render_step(j);
                    gpu_render_get_status(j, &st);
                    if (st.compiling) tl_sleep_seconds(0.005);
                } while (!st.finished && tl_time_seconds() - t0 < 600.0);
                gpu_render_read(j, c, NULL, NULL);
                double m = vp_mean(c, st.width * st.height);
                CHECK(st.finished && !st.cancelled && st.samples_done == st.samples_total && st.width == 320 && m > 0.01 && m < 100.0,
                      "F12 GPU %s: termina com %d/%d amostras e uma imagem (média %.3f)", en, st.samples_done, st.samples_total, m);
                // restarted after it finished (the Rendered viewport's next pass): renders again to the end
                RenderCamera cam;
                render_camera_from_scene(&s, render_find_camera(&s), 160, 90, &cam);
                CHECK(gpu_render_restart(j, &cam, 4), "F12 GPU %s: recomeça com outra câmera", en);
                t0 = tl_time_seconds();
                do {
                    gpu_render_step(j);
                    gpu_render_get_status(j, &st);
                } while (!st.finished && tl_time_seconds() - t0 < 60.0);
                CHECK(st.finished && st.samples_done == 4 && st.width == 160, "F12 GPU %s: depois de recomeçar, %d/4 amostras em %dx%d",
                      en, st.samples_done, st.width, st.height);
                gpu_render_free(j);
            }
            // cancelled in the middle: the job ends (the render window stops waiting)
            s.render.samples = 100000;
            j = gpu_render_start(&g_gpu, &s, err, sizeof err);
            if (j) {
                RenderStatus st;
                for (int i = 0; i < 4; i++) gpu_render_step(j);
                gpu_render_cancel(j);
                double t0 = tl_time_seconds();
                do {
                    gpu_render_step(j);
                    gpu_render_get_status(j, &st);
                } while (!st.finished && tl_time_seconds() - t0 < 30.0);
                CHECK(st.finished && st.cancelled, "F12 GPU %s: cancelar termina o job", en);
                gpu_render_free(j);
            }
            s.render.samples = 8;
        }
        if (cpu) {
            char err[256] = "";
            int threads = tl_cpu_count() > 2 ? tl_cpu_count() - 1 : 1;
            RenderJob* j = render_start(&s, threads, err, sizeof err);
            CHECK(j != NULL, "F12 CPU %s: o job começa (%s)", en, err);
            if (j) {
                RenderStatus st;
                double t0 = tl_time_seconds();
                do {
                    tl_sleep_seconds(0.01);
                    render_get_status(j, &st);
                } while (!st.finished && tl_time_seconds() - t0 < 120.0);
                render_read(j, c, NULL, NULL);
                double m = vp_mean(c, st.width * st.height);
                CHECK(st.finished && !st.cancelled && st.samples_done == st.samples_total && m > 0.01 && m < 100.0,
                      "F12 CPU %s: termina com %d/%d amostras e uma imagem (média %.3f)", en, st.samples_done, st.samples_total, m);
                render_free(j);
            }
            s.render.samples = 100000;
            j = render_start(&s, threads, err, sizeof err);
            if (j) {
                RenderStatus st;
                tl_sleep_seconds(0.05);
                render_cancel(j);
                double t0 = tl_time_seconds();
                do {
                    tl_sleep_seconds(0.01);
                    render_get_status(j, &st);
                } while (!st.finished && tl_time_seconds() - t0 < 30.0);
                CHECK(st.finished && st.cancelled, "F12 CPU %s: cancelar termina o job", en);
                render_free(j);
            }
            s.render.samples = 8;
        }
    }
    free(c);
    scene_clear(&s);
}

// Steps a GPU job until it ends (or `seconds` pass); its status.
static RenderStatus vp_gpu_finish(GpuRenderJob* j, double seconds) {
    RenderStatus st;
    double t0 = tl_time_seconds();
    do {
        gpu_render_step(j);
        gpu_render_get_status(j, &st);
        if (st.compiling) tl_sleep_seconds(0.005);
    } while (!st.finished && tl_time_seconds() - t0 < seconds);
    return st;
}

// A kernel the driver fails to compile (GpuDevice.debug_fail_compiles): with a ready kernel that has more features the
// job renders with it; without one it ends cancelled (the viewport says so); a later job tries the compile again.
static void test_viewport_compile_fail(void) {
    printf("GPU: kernel que não compila\n");
    static GpuDevice dev;
    char err[256] = "";
    if (!gpu_device_create_headless(&dev, err, sizeof err)) {
        printf("  (pulado: %s)\n", err);
        return;
    }
    gpu_device_set_pipeline_cache(&dev, "tlender_tests_pipelines.bin");
    dev.async_pipelines = true;
    static Scene s;
    scene_init_default(&s);
    s.render.res_x = 160;
    s.render.res_y = 90;
    s.render.res_percent = 100;
    s.render.samples = 4;
    scene_evaluate(&s, -1);
    dev.debug_fail_compiles = true;
    GpuRenderJob* j = gpu_render_start(&dev, &s, err, sizeof err);
    RenderStatus st = { 0 };
    if (j) st = vp_gpu_finish(j, 60.0);
    CHECK(j && st.finished && st.cancelled, "sem kernel pronto, o job termina cancelado (não fica parado)");
    if (j) gpu_render_free(j);
    dev.debug_fail_compiles = false;
    j = gpu_render_start(&dev, &s, err, sizeof err);
    if (j) st = vp_gpu_finish(j, 300.0);
    CHECK(j && st.finished && !st.cancelled && st.samples_done == 4, "um job novo compila de novo e renderiza (%d/4)", st.samples_done);
    if (j) gpu_render_free(j);
    // a kernel with every feature and node group ready, the scene's own failing: rendered with it
    bool ready = gpu_device_prepare_pipeline(&dev, 2 | 4 | 16); // nodes, lamps, smooth: what the cube needs and more
    Material* m = s.material_count ? &s.materials[0] : NULL;
    if (m && m->tree) { // a node group the cube had not used: its masked kernel is new
        const NodeDef* vd = node_def_by_idname("ShaderNodeTexVoronoi");
        const NodeDef* pd = node_def_by_idname("ShaderNodeBsdfPrincipled");
        int nn = vd ? nodetree_add_node(m->tree, vd->type, 0, 0) : -1;
        int bsdf = -1;
        for (int i = 0; i < m->tree->node_count; i++)
            if (pd && m->tree->nodes[i].type == pd->type) bsdf = i;
        if (nn >= 0 && bsdf >= 0) nodetree_link(m->tree, nn, 0, bsdf, 0);
    }
    dev.debug_fail_compiles = true;
    j = gpu_render_start(&dev, &s, err, sizeof err);
    if (j) st = vp_gpu_finish(j, 120.0);
    CHECK(ready && j && st.finished && !st.cancelled && st.samples_done == 4,
          "o kernel da cena falha, um pronto com mais recursos renderiza (%d/4, cancelado %d)", st.samples_done, st.cancelled);
    if (j) gpu_render_free(j);
    dev.debug_fail_compiles = false;
    scene_clear(&s);
    gpu_device_destroy(&dev);
}

// The suite runs a representative part (the simulations, the defaults; hair and grass compile kernels for minutes cold):
// `tlender_tests viewport` runs them all.
static bool vp_in_suite(const char* name) {
    static const char* const SUITE[] = { "padrão", "partículas", "fumaça", "líquido", "terreno", "rígidos", "tecido",
                                         "vegetação", "fratura", "anim-demo", "compositor", "lighting" };
    for (size_t i = 0; i < sizeof SUITE / sizeof SUITE[0]; i++)
        if (strcmp(SUITE[i], name) == 0) return true;
    return false;
}

static void test_viewport_all_ex(const char* only, bool cpu, bool suite) {
    if (g_gpu_ok) g_gpu.async_pipelines = true; // as the app: the job waits for its kernel (or renders with a generic one)
    if (g_gpu_ok) { // as the app: the simulations on the same GPU (smoke, liquid, terrain, hair dynamics)
        sf_gpu_on();
        hair_sim_gpu_attach(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family);
    }
    if (!only || strstr("final", only)) test_viewport_final(cpu);
    if (g_gpu_ok && (!only || strstr("compile", only))) test_viewport_compile_fail();
    printf("Viewport renderizada: hash estável e refino até o fim\n");
    for (size_t i = 0; i < sizeof VP_SCENES / sizeof VP_SCENES[0]; i++) {
        const VpScene* sc = &VP_SCENES[i];
        if (only && !strstr(sc->name, only)) continue;
        if (suite && !vp_in_suite(sc->name)) continue;
        double t0 = tl_time_seconds();
        if (g_gpu_ok) {
            test_viewport_scene(sc, true, RENDER_ENGINE_RT);
            test_viewport_scene(sc, true, RENDER_ENGINE_X);
        }
        if (cpu) {
            test_viewport_scene(sc, false, RENDER_ENGINE_RT);
            test_viewport_scene(sc, false, RENDER_ENGINE_X);
        }
        printf("  %s: %.1f s\n", sc->name, tl_time_seconds() - t0);
    }
    if (g_gpu_ok) g_gpu.async_pipelines = false;
}

static void test_viewport_all(void) { test_viewport_all_ex(NULL, false, true); }

static int test_viewport_main(int argc, char** argv) {
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) printf("  (GPU: %s)\n", err);
    const char* only = NULL;
    bool cpu = true;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "gpu") == 0) cpu = false;
        else only = argv[i];
    }
    size_t n = only ? strlen(only) : 0;
    if (n > 6 && strcmp(only + n - 6, ".tlend") == 0) { // a scene file: parked, then 12 frames played
        if (g_gpu_ok) g_gpu.async_pipelines = true;
        VpScene sc = { only, NULL, NULL, 12, only };
        if (g_gpu_ok) {
            test_viewport_scene(&sc, true, RENDER_ENGINE_RT);
            test_viewport_scene(&sc, true, RENDER_ENGINE_X);
        }
        if (cpu) test_viewport_scene(&sc, false, RENDER_ENGINE_RT);
    } else {
        test_viewport_all_ex(only, cpu, false);
    }
    if (g_gpu_ok) gpu_device_destroy(&g_gpu);
    printf("\n%d checagens, %d falhas\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

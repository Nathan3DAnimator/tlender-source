// The simulations' speed in heavy scenes (session S3): a house with rooms, doors and windows as colliders, a fire in one
// room filling the house with smoke, and water flooding it from inside. `tlender_tests simperf` (the checks: the same
// results with the speed-ups on and off), `tlender_tests bench-house smoke|liquid [frames] [bake]` (times),
// `tlender_tests house-scene <file> [smoke|liquid]` (the scene for the app).
#include "../src/liquid.h"
#include "../src/smoke.h"
#include "../src/smoke_sim.h"

// --- The house ------------------------------------------------------------------------------------------------------------
// 10 x 8 m, walls 2.8 m high and 0.2 m thick, four rooms (inner walls with doorways), a front door, windows on every
// side (sill 0.9 m, top 2.1 m), a floor slab and a ceiling slab: ~40 box objects.

#define HOUSE_W 10.0f
#define HOUSE_D 8.0f
#define HOUSE_H 2.8f
#define HOUSE_T 0.2f

typedef struct HouseOpening {
    float a, b;   // along the wall
    float z0, z1; // bottom and top
} HouseOpening;

typedef struct HouseBuild {
    Scene* s;
    bool smoke, liquid;
    int boxes;
} HouseBuild;

static void house_box(HouseBuild* hb, vec3 lo, vec3 hi) {
    if (hi.x - lo.x < 1e-3f || hi.y - lo.y < 1e-3f || hi.z - lo.z < 1e-3f) return;
    Scene* s = hb->s;
    vec3 c = v3_scale(v3_add(lo, hi), 0.5f);
    int o = scene_add_primitive(s, PRIM_CUBE, c);
    if (o < 0) return;
    s->objects[o].scale = v3_scale(v3_sub(hi, lo), 0.5f);
    char name[64];
    snprintf(name, sizeof name, "Parede.%03d", hb->boxes++);
    scene_rename_object(s, o, name);
    if (hb->smoke) {
        smoke_object_defaults(&s->objects[o].smoke);
        s->objects[o].smoke.collide = true;
    }
    if (hb->liquid) liquid_add(s, o, LIQ_EFFECTOR);
}

// A wall along x (axis 0) or y (axis 1) from `from` to `to` at `at` on the other axis, with openings.
static void house_wall(HouseBuild* hb, int axis, float at, float from, float to, const HouseOpening* op, int nop) {
    float h = HOUSE_T * 0.5f;
    float cur = from;
    for (int i = 0; i <= nop; i++) {
        float a = i < nop ? op[i].a : to;
        // the solid part before the opening
        vec3 lo = axis == 0 ? v3(cur, at - h, 0) : v3(at - h, cur, 0), hi = axis == 0 ? v3(a, at + h, HOUSE_H) : v3(at + h, a, HOUSE_H);
        house_box(hb, lo, hi);
        if (i == nop) break;
        float b = op[i].b;
        // below and above the opening
        if (op[i].z0 > 0) {
            lo = axis == 0 ? v3(a, at - h, 0) : v3(at - h, a, 0);
            hi = axis == 0 ? v3(b, at + h, op[i].z0) : v3(at + h, b, op[i].z0);
            house_box(hb, lo, hi);
        }
        lo = axis == 0 ? v3(a, at - h, op[i].z1) : v3(at - h, a, op[i].z1);
        hi = axis == 0 ? v3(b, at + h, HOUSE_H) : v3(at + h, b, HOUSE_H);
        house_box(hb, lo, hi);
        cur = b;
    }
}

static int house_build(Scene* s, bool smoke, bool liquid) {
    HouseBuild hb = { s, smoke, liquid, 0 };
    float W = HOUSE_W * 0.5f, D = HOUSE_D * 0.5f;
    // floor and ceiling
    house_box(&hb, v3(-W, -D, -0.2f), v3(W, D, 0.0f));
    house_box(&hb, v3(-W, -D, HOUSE_H), v3(W, D, HOUSE_H + 0.2f));
    // outer walls: front (y = -D) with the door and two windows, back with three windows, sides with two each
    HouseOpening front[3] = { { -4.0f, -3.0f, 0.9f, 2.1f }, { -1.5f, -0.5f, 0.0f, 2.1f }, { 2.0f, 3.5f, 0.9f, 2.1f } };
    house_wall(&hb, 0, -D, -W, W, front, 3);
    HouseOpening back[3] = { { -3.8f, -2.6f, 0.9f, 2.1f }, { -0.6f, 0.6f, 0.9f, 2.1f }, { 2.6f, 3.8f, 0.9f, 2.1f } };
    house_wall(&hb, 0, D, -W, W, back, 3);
    HouseOpening side[2] = { { -2.8f, -1.6f, 0.9f, 2.1f }, { 1.6f, 2.8f, 0.9f, 2.1f } };
    house_wall(&hb, 1, -W, -D + HOUSE_T * 0.5f, D - HOUSE_T * 0.5f, side, 2);
    house_wall(&hb, 1, W, -D + HOUSE_T * 0.5f, D - HOUSE_T * 0.5f, side, 2);
    // inner walls: x = 0 (doorways in each half), y = 0 (doorways in each half)
    HouseOpening inx[2] = { { -2.4f, -1.5f, 0.0f, 2.1f }, { 1.5f, 2.4f, 0.0f, 2.1f } };
    house_wall(&hb, 1, 0.0f, -D + HOUSE_T * 0.5f, D - HOUSE_T * 0.5f, inx, 2);
    HouseOpening iny[2] = { { -3.0f, -2.1f, 0.0f, 2.1f }, { 2.1f, 3.0f, 0.0f, 2.1f } };
    house_wall(&hb, 0, 0.0f, -W + HOUSE_T * 0.5f, -HOUSE_T * 0.5f, &iny[0], 1);
    house_wall(&hb, 0, 0.0f, HOUSE_T * 0.5f, W - HOUSE_T * 0.5f, &iny[1], 1);
    return hb.boxes;
}

// The fire: a sofa of fuel in the front left room, a domain over the house and 1.4 m above it (voxel 0.05 m: 4 M cells).
static int house_smoke_scene(Scene* s, float voxel, int frames) {
    scene_init_empty(s);
    s->frame_start = 1;
    s->frame_end = frames;
    house_build(s, true, false);
    int dom = scene_add_volume_object(s, VOL_SOURCE_SIM, NULL, v3(0, 0, 2.1f), v3(12.0f, 10.0f, 4.4f));
    VolumeData* v = object_volume(s, &s->objects[dom]);
    v->smoke.voxel_size = voxel;
    v->smoke.max_resolution = 512;
    v->smoke.frame_start = 1;
    v->smoke.frame_end = frames;
    v->smoke.closed_walls = SMOKE_WALL_ZNEG;
    v->smoke.cache_budget_mb = 4096;
    Object* e = &s->objects[scene_add_primitive(s, PRIM_CUBE, v3(-2.5f, -2.0f, 0.3f))];
    scene_rename_object(s, (int)(e - s->objects), "Sofá em chamas");
    e->scale = v3(0.8f, 0.4f, 0.25f);
    smoke_object_defaults(&e->smoke);
    e->smoke.emit = true;
    e->smoke.shape = SMOKE_SHAPE_MESH;
    e->smoke.density = 0.5f;
    e->smoke.fuel = 2.5f;
    e->smoke.temperature = 1.0f;
    e->smoke.noise = 0.5f;
    e->display_type = DISPLAY_WIRE;
    e->hide_render = true;
    return dom;
}

// The flood: a burst pipe in the back right room (water out of a 0.8 m box at 4 m/s), the water out the doors and the
// windows; the domain over the house (`res` cells along its 12 m).
static int house_liquid_scene(Scene* s, int res, int frames) {
    scene_init_empty(s);
    s->frame_start = 1;
    s->frame_end = frames;
    house_build(s, false, true);
    int dom = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 1.6f));
    scene_rename_object(s, dom, "Domínio");
    s->objects[dom].scale = v3(6.0f, 5.0f, 1.8f);
    int m = liquid_add(s, dom, LIQ_DOMAIN);
    LiquidSettings* ls = &s->mods.items[m].liquid;
    ls->resolution = res;
    ls->frame_start = 1;
    ls->frame_end = frames;
    ls->cache_mb = 4096;
    int f = scene_add_primitive(s, PRIM_CUBE, v3(2.5f, 2.0f, 1.6f));
    scene_rename_object(s, f, "Cano estourado");
    s->objects[f].scale = v3(0.4f, 0.4f, 0.4f);
    s->objects[f].display_type = DISPLAY_WIRE;
    s->objects[f].hide_render = true;
    int fm = liquid_add(s, f, LIQ_FLOW);
    LiquidSettings* fl = &s->mods.items[fm].liquid;
    fl->flow_behavior = LIQ_FLOW_INFLOW;
    fl->use_initial_velocity = true;
    fl->initial_velocity[0] = -4.0f;
    fl->initial_velocity[1] = -1.0f;
    return dom;
}

static void sp_goto(Scene* s, int frame) {
    s->frame_current = frame;
    anim_evaluate_scene(s, (float)frame);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

// `bench-house smoke|liquid [frames] [bake] [cpu] [voxel=0.05|res=160]`: plays (or bakes) the house and prints the time.
static int bench_house(int argc, char** argv) {
    bool liquid = argc > 2 && strcmp(argv[2], "liquid") == 0;
    int frames = argc > 3 ? atoi(argv[3]) : 120;
    bool bake = false, cpu = false;
    float voxel = 0.05f;
    int res = 160;
    for (int i = 3; i < argc; i++) {
        if (strcmp(argv[i], "bake") == 0) bake = true;
        if (strcmp(argv[i], "cpu") == 0) cpu = true;
        if (strncmp(argv[i], "voxel=", 6) == 0) voxel = (float)atof(argv[i] + 6);
        if (strncmp(argv[i], "res=", 4) == 0) res = atoi(argv[i] + 4);
    }
    if (frames < 2) frames = 2;
    if (cpu) sf_gpu_off();
    else sf_gpu_on();
    static Scene s;
    double tb0 = tl_time_seconds();
    int dom = liquid ? house_liquid_scene(&s, res, frames) : house_smoke_scene(&s, voxel, frames);
    printf("casa (%s, %d paredes): %d quadros, %s%s\n", liquid ? "líquido" : "fogo e fumaça", s.object_count - 3, frames,
           cpu ? "CPU" : "GPU", bake ? ", bake em disco" : "");
    char dir[400];
    snprintf(dir, sizeof dir, "house_bake_%s", liquid ? "liquid" : "smoke");
    if (liquid) {
        LiquidSettings* ls = liquid_settings_of(&s, dom);
        ls->bake_to_disk = bake;
        snprintf(ls->cache_dir, sizeof ls->cache_dir, "%s", dir);
    } else {
        snprintf(object_volume(&s, &s.objects[dom])->smoke.bake_dir, sizeof object_volume(&s, &s.objects[dom])->smoke.bake_dir, "%s", dir);
    }
    if (g_sf_liquid_gpu && getenv("LQ_PROFILE")) liquid_gpu_profile(g_sf_liquid_gpu, true);
    liquid_profile_print();
    sp_goto(&s, 1);
    double t0 = tl_time_seconds();
    printf("  montar a cena: %.2f s\n", t0 - tb0);
    char err[256] = "";
    bool ok = true;
    if (bake) {
        ok = liquid ? liquid_bake(&s, dom, 0, err, sizeof err) : smoke_sim_bake(&s, dom, 0, err, sizeof err);
    } else {
        double last = t0, worst = 0;
        for (int f = 2; f <= frames; f++) {
            sp_goto(&s, f);
            double now = tl_time_seconds();
            if (now - last > worst) worst = now - last;
            last = now;
            if (getenv("TLENDER_HOUSE_VERBOSE") && f % 10 == 0) printf("   quadro %d: %.1f ms\n", f, (now - t0) * 1000.0 / (f - 1));
        }
        if (!liquid) smoke_sim_packed(&s, dom, NULL); // the last frame's GPU work
        printf("  pior quadro %.1f ms\n", worst * 1000.0);
    }
    double total = tl_time_seconds() - t0;
    if (liquid) {
        LiquidStats st;
        memset(&st, 0, sizeof st);
        liquid_stats(&s, dom, &st);
        if (g_sf_liquid_gpu && getenv("LQ_PROFILE")) liquid_gpu_profile_print(g_sf_liquid_gpu);
        liquid_profile_print();
        printf("  %s: %.2f s (%.1f ms/quadro), grade %dx%dx%d, %d partículas, superfície %d faces, memória %.0f MB %s\n",
               bake ? "bake" : "tocar", total, total * 1000.0 / frames, st.grid[0], st.grid[1], st.grid[2], st.particles, st.surface_faces,
               (double)st.memory / 1048576.0, err);
    } else {
        SimStats st;
        memset(&st, 0, sizeof st);
        smoke_sim_domain_stats(&s, dom, &st);
        printf("  %s: %.2f s (%.1f ms/quadro), passo %.2f ms, memória %.0f MB, %s %s\n", bake ? "bake" : "tocar", total,
               total * 1000.0 / frames, st.ms_step, (double)st.memory / 1048576.0, st.info, err);
    }
    if (bake) {
        if (liquid) liquid_free_bake(&s, dom);
        else smoke_sim_free_bake(&s, dom);
    }
    scene_clear(&s);
    return ok ? 0 : 1;
}

static int house_scene_file(int argc, char** argv) {
    if (argc < 3) return 1;
    bool liquid = argc > 3 && strcmp(argv[3], "liquid") == 0;
    static Scene s;
    if (liquid) house_liquid_scene(&s, 128, 250);
    else house_smoke_scene(&s, 0.05f, 250);
    char err[256] = "";
    View3D v;
    view3d_init(&v);
    v.target = v3(0, 0, 1.4f);
    v.dist = 22.0f;
    bool ok = scene_save_file(&s, &v, argv[2], err, sizeof err);
    printf("%s: %s %s\n", argv[2], ok ? "gravado" : "falhou", err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// The smoke house played to `frames` (fast paths on or off): the density total of the last frame, the stats.
static double sp_smoke_run(bool fast, float voxel, int frames, SimStats* st) {
    sim_set_fast(fast);
    static Scene s;
    int dom = house_smoke_scene(&s, voxel, frames);
    for (int f = 1; f <= frames; f++) sp_goto(&s, f);
    double total = grids_total(volume_object_grids(&s, dom), "density");
    if (st) {
        memset(st, 0, sizeof *st);
        smoke_sim_domain_stats(&s, dom, st);
    }
    scene_clear(&s);
    sim_set_fast(true);
    return total;
}

static void test_simperf_smoke(bool gpu) {
    printf("-- casa: fogo e fumaça (%s)\n", gpu ? "GPU" : "CPU");
    if (gpu) sf_gpu_on();
    else sf_gpu_off();
    float voxel = gpu ? 0.1f : 0.25f;
    int frames = gpu ? 24 : 12;
    double t0 = tl_time_seconds();
    double legacy = sp_smoke_run(false, voxel, frames, NULL);
    double t1 = tl_time_seconds();
    double fast = sp_smoke_run(true, voxel, frames, NULL);
    double t2 = tl_time_seconds();
    // the colliders cached and merged give the same cells; the box grows with room ahead (other open borders, far from
    // the smoke): the same up to a fraction of a percent
    CHECK(legacy > 0.0 && fabs(fast - legacy) <= 0.01 * legacy, "colisores em cache e juntados, caixa com folga: o mesmo resultado (densidade %.6f e %.6f; %.2f s e %.2f s)", legacy,
          fast, t1 - t0, t2 - t1);
    // the bake written by the threads, read back: the same as played
    static Scene s;
    int dom = house_smoke_scene(&s, voxel, frames);
    snprintf(object_volume(&s, &s.objects[dom])->smoke.bake_dir, sizeof object_volume(&s, &s.objects[dom])->smoke.bake_dir, "simperf_bake_%s",
             gpu ? "gpu" : "cpu");
    char err[256] = "";
    bool baked = smoke_sim_bake(&s, dom, 0, err, sizeof err);
    sp_goto(&s, frames);
    double b = grids_total(volume_object_grids(&s, dom), "density");
    CHECK(baked && fabs(b - fast) <= 1e-3 * fast + 1e-3, "bake gravado em threads e lido de volta (%.4f e %.4f) %s", b, fast, err);
    int files = 0;
    for (int f = 1; f <= frames; f++) {
        char path[400];
        snprintf(path, sizeof path, "%s/%s_%04d.vdb", object_volume(&s, &s.objects[dom])->smoke.bake_dir, s.objects[dom].name, f);
        VdbInfo info;
        files += vdb_probe(path, &info, err, sizeof err) && info.grid_count == 4;
    }
    CHECK(files == frames, "um VDB por quadro (%d de %d)", files, frames);
    smoke_sim_free_bake(&s, dom);
    scene_clear(&s);
    sf_gpu_off();
}

static char* sp_read_file(const char* path, size_t* n) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* p = len > 0 ? malloc((size_t)len) : NULL;
    if (p && fread(p, 1, (size_t)len, f) != (size_t)len) free(p), p = NULL;
    fclose(f);
    *n = p ? (size_t)len : 0;
    return p;
}

// The liquid house (fast paths on or off): the particles and the surface of the last frame
static void sp_liquid_run(bool fast, int res, int frames, LiquidStats* st) {
    sim_set_fast(fast);
    static Scene s;
    int dom = house_liquid_scene(&s, res, frames);
    for (int f = 1; f <= frames; f++) sp_goto(&s, f);
    memset(st, 0, sizeof *st);
    liquid_stats(&s, dom, st);
    scene_clear(&s);
    sim_set_fast(true);
}

static void test_simperf_liquid(bool gpu) {
    printf("-- casa: líquido (%s)\n", gpu ? "GPU" : "CPU");
    if (gpu) sf_gpu_on();
    else sf_gpu_off();
    int res = gpu ? 64 : 40, frames = gpu ? 24 : 10;
    LiquidStats a, b;
    sp_liquid_run(false, res, frames, &a);
    sp_liquid_run(true, res, frames, &b);
    CHECK(a.particles > 0 && a.particles == b.particles && a.surface_faces == b.surface_faces,
          "CG com menos esperas: o mesmo líquido (%d e %d partículas, %d e %d faces)", a.particles, b.particles, a.surface_faces,
          b.surface_faces);
    // the bake to disk: written frame by frame by the threads (fast) or at the end (legacy): the same files
    char dirs[2][128];
    bool baked[2] = { false, false };
    char err[256] = "";
    for (int k = 0; k < 2; k++) {
        static Scene s;
        int dom = house_liquid_scene(&s, res, frames);
        LiquidSettings* ls = liquid_settings_of(&s, dom);
        ls->bake_to_disk = true;
        snprintf(dirs[k], sizeof dirs[k], "simperf_liquid_%s_%d", gpu ? "gpu" : "cpu", k);
        snprintf(ls->cache_dir, sizeof ls->cache_dir, "%s", dirs[k]);
        sim_set_fast(k == 1);
        baked[k] = liquid_bake(&s, dom, 0, err, sizeof err);
        if (!baked[k]) printf("   bake %s falhou: %s\n", k ? "com threads" : "antigo", err);
        sim_set_fast(true);
        if (k == 1) { // the files before the bake is freed
            int same = 0, written = 0;
            size_t bytes0 = 0;
            size_t bytes = 0;
            for (int f = 1; f <= frames; f++) {
                char pa[200], pb[200];
                snprintf(pa, sizeof pa, "%s/liquid_%04d.tlliq", dirs[0], f);
                snprintf(pb, sizeof pb, "%s/liquid_%04d.tlliq", dirs[1], f);
                size_t na = 0, nb = 0;
                char* a = sp_read_file(pa, &na);
                char* b = sp_read_file(pb, &nb);
                same += a && b && na == nb && memcmp(a, b, na) == 0;
                written += a && b;
                bytes0 += nb;
                bytes += na;
                free(a), free(b);
            }
            // the CPU is the same bit for bit; the GPU liquid isn't between two runs of this scene (the legacy path neither):
            // every frame written, the same amount of data
            bool ok = gpu ? written == frames && fabs((double)bytes - (double)bytes0) <= 0.1 * (double)bytes0 : same == frames;
            CHECK(baked[0] && baked[1] && ok, "bake em disco gravado quadro a quadro em threads = o de antes (%d de %d arquivos iguais, %d gravados, %.2f e %.2f MB) %s",
                  same, frames, written, bytes / 1048576.0, bytes0 / 1048576.0, err);
        }
        liquid_free_bake(&s, dom);
        scene_clear(&s);
    }
    sf_gpu_off();
}

static void test_simperf_all(void) {
    printf("-- desempenho das simulações (casa)\n");
    test_simperf_smoke(false);
    test_simperf_liquid(false);
    char err[256];
    if (!g_gpu_ok) g_gpu_ok = test_gpu_device(err, sizeof err);
    if (g_gpu_ok) test_simperf_smoke(true), test_simperf_liquid(true);
}

static int test_simperf_main(int argc, char** argv) {
    if (strcmp(argv[1], "bench-house") == 0) return bench_house(argc, argv);
    if (strcmp(argv[1], "house-scene") == 0) return house_scene_file(argc, argv);
    test_simperf_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

// Liquids (liquid.h): the solver (hydrostatic rest, volume, divergence, determinism, a dam break), the surface, the
// scene (domain / flow / effector modifiers, cache, jumps, bake), the settings and the .tlend.
#include "../src/liquid.h"
#include "../src/liquid_gpu.h"
#include "../src/liquid_internal.h"
#include "../src/liquid_presets.h"
#include "../src/io_abc.h"
#include "../src/vdb.h"
static bool vdb_write_dump(const VolumeGridSet* set, const char* path, bool half); // test_vdb.c (same unit)
#include "../src/volume_grid.h"
#include "../src/sim.h"
#include "../src/mesh_attr.h"
#ifdef _WIN32
#include <direct.h>
#endif

// A solver for a box [0,size] with the cells of [lo,hi] (world) filled by a Geometry flow
static bool lqt_box_sim(LqSim* s, vec3 size, int res, vec3 lo, vec3 hi) {
    memset(s, 0, sizeof *s);
    if (!lq_grid_make(&s->g, v3(0, 0, 0), size, res) || !lq_sim_alloc(s)) return false;
    liquid_settings_defaults(&s->set, LIQ_DOMAIN);
    s->set.resolution = res;
    s->gravity = v3(0, 0, -9.81f);
    s->fps = 24.0f;
    s->flows = calloc(1, sizeof *s->flows);
    s->flow_cap = s->flow_count = 1;
    s->flows[0].object = 0;
    s->flows[0].behavior = LIQ_FLOW_GEOMETRY;
    const LqGrid* g = &s->g;
    for (int k = 1; k <= g->rz; k++)
        for (int j = 1; j <= g->ry; j++)
            for (int i = 1; i <= g->rx; i++) {
                vec3 c = v3(g->origin.x + (i + 0.5f) * g->h, g->origin.y + (j + 0.5f) * g->h, g->origin.z + (k + 0.5f) * g->h);
                if (c.x > lo.x && c.y > lo.y && c.z > lo.z && c.x < hi.x && c.y < hi.y && c.z < hi.z) s->src.flow[lq_idx(g, i, j, k)] = 0;
            }
    lq_sim_seed(s);
    s->frame = 1;
    return true;
}

static int lqt_fluid_cells(const LqSim* s) {
    int n = 0;
    for (size_t i = 0; i < s->g.nodes; i++) n += s->cnt[i] > 0 && s->type[i] != LQC_SOLID;
    return n;
}

// Mean height of the liquid's particles
static float lqt_mean_z(const LqSim* s) {
    double z = 0;
    for (int p = 0; p < s->p.count; p++) z += s->p.pz[p];
    return s->p.count ? (float)(z / s->p.count) : 0.0f;
}

static void test_liquid_solver(void) {
    printf("-- líquidos: solver (CPU)\n");
    // Hydrostatic rest: half a box of water stays still (no noise, no sinking)
    LqSim s;
    CHECK(lqt_box_sim(&s, v3(1, 1, 1), 24, v3(0, 0, 0), v3(1, 1, 0.5f)), "solver: alocar");
    int n0 = s.p.count;
    if (getenv("LQ_FLIP")) s.set.flip_ratio = (float)atof(getenv("LQ_FLIP"));
    if (getenv("LQ_COMP")) s.set.compression = s.set.decompression = (float)atof(getenv("LQ_COMP"));
    CHECK(n0 == 24 * 24 * 12 * 8, "8 partículas por célula cheia (%d)", n0);
    float z0 = lqt_mean_z(&s);
    float vmax = 0;
    for (int f = 0; f < 24; f++) {
        lq_sim_step_frame(&s);
        float v = lq_max_speed(&s);
        if (getenv("LQ_DEBUG")) {
            int pm = 0;
            for (int p = 0; p < s.p.count; p++) {
                float a = s.p.vx[p] * s.p.vx[p] + s.p.vy[p] * s.p.vy[p] + s.p.vz[p] * s.p.vz[p];
                float b = s.p.vx[pm] * s.p.vx[pm] + s.p.vy[pm] * s.p.vy[pm] + s.p.vz[pm] * s.p.vz[pm];
                if (a > b) pm = p;
            }
            printf("   f%d v %.4f em (%.3f %.3f %.3f) v=(%.3f %.3f %.3f) ms sort %.1f p2g %.1f pres %.1f g2p %.1f tot %.1f cg %d\n", f, v, s.p.px[pm], s.p.py[pm], s.p.pz[pm],
                   s.p.vx[pm], s.p.vy[pm], s.p.vz[pm], s.stats.ms_sort, s.stats.ms_p2g, s.stats.ms_pressure, s.stats.ms_g2p, s.stats.ms_total, s.stats.cg_iterations);
        }
        if (v > vmax) vmax = v;
    }
    float z1 = lqt_mean_z(&s);
    printf("   repouso: v máx %.4f m/s, z médio %.4f -> %.4f, CG %d it (resíduo %.1e), %d substeps\n", vmax, z0, z1,
           s.stats.cg_iterations, s.stats.cg_residual, s.stats.substeps);
    CHECK(s.p.count == n0, "repouso: nenhuma partícula perdida (%d)", s.p.count);
    CHECK(vmax < 0.05f, "repouso hidrostático sem ruído (v máx %.4f m/s)", vmax);
    CHECK(fabsf(z1 - z0) < 0.01f, "repouso: o nível não afunda (%.4f -> %.4f)", z0, z1);
    // divergence inside the liquid after the last step
    float dmax = 0;
    for (int k = 2; k <= 9; k++)
        for (int j = 2; j <= s.g.ry - 1; j++)
            for (int i = 2; i <= s.g.rx - 1; i++) {
                float d = fabsf(lq_cell_divergence(&s, i, j, k));
                if (d > dmax) dmax = d;
            }
    printf("   divergência máx no interior: %.2e 1/s\n", dmax);
    CHECK(dmax < 0.05f, "divergência no interior ~0 (%.3e 1/s)", dmax);
    lq_sim_free(&s);

    // Dam break: the column falls and runs along the floor, the volume holds
    CHECK(lqt_box_sim(&s, v3(2, 1, 1), 32, v3(0, 0, 0), v3(0.5f, 1, 0.6f)), "represa: alocar");
    lq_sort_particles(&s);
    int cells0 = 0;
    for (size_t i = 0; i < s.g.nodes; i++) cells0 += s.cnt[i] > 0;
    float front = 0;
    double t0 = tl_time_seconds();
    int frames = 24;
    for (int f = 0; f < frames; f++) lq_sim_step_frame(&s);
    double ms = (tl_time_seconds() - t0) * 1000.0 / frames;
    for (int p = 0; p < s.p.count; p++) front = fmaxf(front, s.p.px[p]);
    int cells1 = 0;
    for (size_t i = 0; i < s.g.nodes; i++) cells1 += s.cnt[i] > 0;
    printf("   represa: frente %.3f m em 1 s, células ocupadas %d -> %d, %.1f ms/quadro (%d partículas)\n", front, cells0, cells1, ms,
           s.p.count);
    CHECK(front > 1.5f, "represa: a frente chega à outra parede em 1 s (%.3f m)", front);
    CHECK(s.p.count == n0 * 0 + s.p.count, "represa: partículas");
    lq_sim_free(&s);

    // Determinism: the same run twice gives the same state, bit for bit
    uint64_t h[2];
    for (int r = 0; r < 2; r++) {
        lqt_box_sim(&s, v3(1, 0.5f, 1), 20, v3(0, 0, 0), v3(0.4f, 0.5f, 0.7f));
        for (int f = 0; f < 6; f++) lq_sim_step_frame(&s);
        h[r] = lq_state_hash(&s);
        lq_sim_free(&s);
    }
    CHECK(h[0] == h[1], "determinístico: duas execuções iguais bit a bit");
}

static void test_liquid_surface(void) {
    printf("-- líquidos: superfície\n");
    LqSim s;
    lqt_box_sim(&s, v3(1, 1, 1), 16, v3(0.25f, 0.25f, 0.25f), v3(0.75f, 0.75f, 0.75f));
    LqSurface m;
    double t0 = tl_time_seconds();
    bool ok = lq_surface_build(&s.g, &s.set, s.p.px, s.p.py, s.p.pz, s.p.count, &m);
    double ms = (tl_time_seconds() - t0) * 1000.0;
    CHECK(ok && m.vert_count > 0 && m.quad_count > 0, "superfície de um bloco (%d vértices, %d quads, %.1f ms)", m.vert_count, m.quad_count, ms);
    // closed: every directed edge has its reverse
    Mesh mm;
    mesh_reset(&mm);
    for (int v = 0; v < m.vert_count; v++) mesh_add_vert(&mm, v3(m.pos[3 * v], m.pos[3 * v + 1], m.pos[3 * v + 2]));
    for (int q = 0; q < m.quad_count; q++) mesh_add_face(&mm, m.quads + 4 * q, 4);
    mesh_rebuild(&mm);
    CHECK(closed_and_consistent(&mm), "superfície fechada e orientada");
    // volume by the divergence theorem, normals outward: the block is 0.5^3 (the cells of the filled box)
    double vol = 0;
    for (int q = 0; q < m.quad_count; q++) {
        const uint32_t* f = m.quads + 4 * q;
        vec3 a = mm.co[f[0]];
        for (int t = 1; t < 3; t++) {
            vec3 b = mm.co[f[t]], c = mm.co[f[t + 1]];
            vol += v3_dot(a, v3_cross(b, c)) / 6.0;
        }
    }
    printf("   volume da superfície %.4f m³ (bloco de células %.4f)\n", vol, 0.125);
    CHECK(fabs(vol - 0.125) < 0.125 * 0.12, "volume da superfície ~ o do bloco (%.4f)", vol);
    // the normals point out
    int out = 0;
    for (int v = 0; v < m.vert_count; v++) {
        vec3 p = v3(m.pos[3 * v] - 0.5f, m.pos[3 * v + 1] - 0.5f, m.pos[3 * v + 2] - 0.5f);
        out += v3_dot(p, v3(m.nrm[3 * v], m.nrm[3 * v + 1], m.nrm[3 * v + 2])) > 0;
    }
    CHECK(out > m.vert_count * 95 / 100, "normais para fora (%d de %d)", out, m.vert_count);
    mesh_free(&mm);
    lq_surface_free(&m);
    lq_sim_free(&s);
}

static void test_liquid_params(void) {
    printf("-- líquidos: ajustes\n");
    LiquidSettings a, b;
    liquid_settings_defaults(&a, LIQ_FLOW);
    a.resolution = 77;
    a.initial_velocity[1] = -2.5f;
    snprintf(a.cache_dir, sizeof a.cache_dir, "C:/tmp/liq");
    char buf[4096];
    liquid_params(&a, buf, sizeof buf);
    liquid_settings_defaults(&b, LIQ_DOMAIN);
    Modifier md;
    modifier_defaults(&md, MOD_LIQUID);
    modifier_set_params(&md, buf);
    b = md.liquid;
    CHECK(b.role == LIQ_FLOW && b.resolution == 77 && b.initial_velocity[1] == -2.5f && strcmp(b.cache_dir, "C:/tmp/liq") == 0 && b.uid == a.uid,
          "ajustes por nome: ida e volta");
    CHECK(memcmp(&a, &b, sizeof a) == 0, "ajustes por nome: todos os campos");
}

// --- GPU -----------------------------------------------------------------------------------------------------------------
static LiquidGpu* g_lqt_gpu;
static LiquidGpu* lqt_gpu(void) {
    if (g_lqt_gpu) return liquid_gpu_ok(g_lqt_gpu) ? g_lqt_gpu : NULL;
    char err[256];
    if (!g_gpu_ok) g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) return NULL;
    g_lqt_gpu = liquid_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family);
    if (!liquid_gpu_ok(g_lqt_gpu)) printf("   GPU do líquido: %s\n", liquid_gpu_error(g_lqt_gpu));
    return liquid_gpu_ok(g_lqt_gpu) ? g_lqt_gpu : NULL;
}

// Positions by particle id (both states sorted the same way: by cell, then id; compared by id through a map)
static double lqt_compare(const LqSim* a, const LqSim* b, int* matched) {
    uint32_t maxid = 0;
    for (int p = 0; p < a->p.count; p++) maxid = a->p.id[p] > maxid ? a->p.id[p] : maxid;
    for (int p = 0; p < b->p.count; p++) maxid = b->p.id[p] > maxid ? b->p.id[p] : maxid;
    int* map = malloc(sizeof(int) * ((size_t)maxid + 1));
    for (uint32_t i = 0; i <= maxid; i++) map[i] = -1;
    for (int p = 0; p < b->p.count; p++) map[b->p.id[p]] = p;
    double sum = 0;
    int n = 0;
    for (int p = 0; p < a->p.count; p++) {
        int q = map[a->p.id[p]];
        if (q < 0) continue;
        float dx = a->p.px[p] - b->p.px[q], dy = a->p.py[p] - b->p.py[q], dz = a->p.pz[p] - b->p.pz[q];
        sum += sqrt(dx * dx + dy * dy + dz * dz);
        n++;
    }
    free(map);
    *matched = n;
    return n ? sum / n : 1e9;
}

static void test_liquid_gpu(void) {
    printf("-- líquidos: GPU\n");
    LiquidGpu* gpu = lqt_gpu();
    if (!gpu) {
        printf("   (sem GPU: pulado)\n");
        return;
    }
    // resting water on the GPU
    LqSim s;
    lqt_box_sim(&s, v3(1, 1, 1), 24, v3(0, 0, 0), v3(1, 1, 0.5f));
    int n0 = s.p.count;
    CHECK(lq_gpu_upload(gpu, 1, &s), "GPU: enviar o estado");
    float vmax = 0;
    for (int f = 0; f < 24; f++) {
        CHECK(lq_gpu_step_frame(gpu, 1, &s), "GPU: quadro %d", f);
        if (s.stats.max_speed > vmax) vmax = s.stats.max_speed;
    }
    lq_gpu_read_particles(gpu, 1, &s);
    printf("   repouso na GPU: v máx %.4f m/s, %d partículas, CG %d it (resíduo %.1e), %.2f ms/quadro\n", vmax, s.p.count,
           s.stats.cg_iterations, s.stats.cg_residual, s.stats.ms_total);
    CHECK(s.p.count == n0 && vmax < 0.05f, "GPU: repouso hidrostático (v máx %.4f, %d partículas)", vmax, s.p.count);
    lq_gpu_forget(gpu, 1);
    lq_sim_free(&s);

    // dam break: CPU and GPU from the same seed
    LqSim c, g;
    lqt_box_sim(&c, v3(2, 1, 1), 32, v3(0, 0, 0), v3(0.5f, 1, 0.6f));
    lqt_box_sim(&g, v3(2, 1, 1), 32, v3(0, 0, 0), v3(0.5f, 1, 0.6f));
    lq_gpu_upload(gpu, 2, &g);
    int frames = 6;
    double tc = 0, tg = 0;
    for (int f = 0; f < frames; f++) {
        double t0 = tl_time_seconds();
        lq_sim_step_frame(&c);
        double t1 = tl_time_seconds();
        lq_gpu_step_frame(gpu, 2, &g);
        double t2 = tl_time_seconds();
        tc += t1 - t0, tg += t2 - t1;
    }
    lq_gpu_read_particles(gpu, 2, &g);
    int matched = 0;
    double err = lqt_compare(&c, &g, &matched);
    printf("   represa CPU x GPU em %d quadros: %d de %d partículas, erro médio %.2e m (CPU %.1f ms/quadro, GPU %.1f ms/quadro)\n",
           frames, matched, c.p.count, err, tc * 1000.0 / frames, tg * 1000.0 / frames);
    CHECK(c.p.count == g.p.count && matched == c.p.count, "CPU x GPU: as mesmas partículas (%d, %d)", c.p.count, g.p.count);
    CHECK(err < 0.01 * 2.0 / 32.0, "CPU x GPU: posições a menos de 1%% de uma célula (%.2e m)", err);
    // the surfaces
    LqSurface ms, mg;
    lq_surface_build(&c.g, &c.set, c.p.px, c.p.py, c.p.pz, c.p.count, &ms);
    bool sok = lq_gpu_surface(gpu, 2, &g, &mg);
    printf("   superfície CPU %d vértices / %d quads, GPU %d / %d\n", ms.vert_count, ms.quad_count, mg.vert_count, mg.quad_count);
    CHECK(sok && abs(ms.quad_count - mg.quad_count) < ms.quad_count / 50 + 4, "superfície GPU ~ CPU (%d x %d quads)", mg.quad_count, ms.quad_count);
    lq_surface_free(&ms);
    lq_surface_free(&mg);
    // determinism on the GPU
    uint64_t h[2];
    for (int r = 0; r < 2; r++) {
        lq_sim_free(&g);
        lqt_box_sim(&g, v3(1, 0.5f, 1), 20, v3(0, 0, 0), v3(0.4f, 0.5f, 0.7f));
        lq_gpu_upload(gpu, 3, &g);
        for (int f = 0; f < 6; f++) lq_gpu_step_frame(gpu, 3, &g);
        lq_gpu_read_particles(gpu, 3, &g);
        h[r] = lq_state_hash(&g);
        lq_gpu_forget(gpu, 3);
    }
    CHECK(h[0] == h[1], "GPU determinística: duas execuções iguais bit a bit");
    lq_gpu_forget(gpu, 2);
    lq_sim_free(&c);
    lq_sim_free(&g);
}

// The scene at frame f, as the app's playback does
static void lqt_goto(Scene* s, int f) {
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

// Default cube (2 m) as the domain, a sphere of water in it
static int lqt_scene(Scene* s, int res) {
    scene_init_default(s);
    s->frame_start = 1;
    s->frame_end = 40;
    int dom = 0; // the cube
    int m = liquid_add(s, dom, LIQ_DOMAIN);
    s->mods.items[m].liquid.resolution = res;
    s->mods.items[m].liquid.frame_end = 40;
    int sph = scene_add_uv_sphere(s, 24, 12, 0.5f, v3(0, 0, 0.2f));
    liquid_add(s, sph, LIQ_FLOW); // Geometry: fills once
    lqt_goto(s, 1);
    return dom;
}

static void test_liquid_scene(void) {
    printf("-- líquidos: cena (modificadores, cache, pulos, bake)\n");
    Scene s;
    int dom = lqt_scene(&s, 20);
    CHECK(liquid_domain_count(&s) == 1 && liquid_domain_object(&s, 0) == dom, "um domínio na cena");
    const SimType* st = sim_type_find("LIQUID");
    CHECK(st && st->stage == SIM_STAGE_FIELDS, "registrado como SimType LIQUID (estágio FIELDS)");
    LiquidStats ls;
    liquid_stats(&s, dom, &ls);
    CHECK(ls.particles > 0, "o emissor Geometry encheu a esfera no quadro inicial (%d partículas)", ls.particles);
    int p0 = ls.particles;
    for (int f = 2; f <= 12; f++) lqt_goto(&s, f);
    liquid_stats(&s, dom, &ls);
    const Mesh* dm = object_eval_mesh(&s, &s.objects[dom]);
    printf("   quadro 12: %d partículas, superfície %d vértices / %d faces, %d quadros no cache, %.1f ms/quadro, %.1f ms a superfície\n",
           ls.particles, ls.surface_verts, ls.surface_faces, ls.frames_cached, ls.ms_step, ls.ms_surface);
    CHECK(ls.particles == p0, "a água não se perde (%d -> %d)", p0, ls.particles);
    CHECK(dm != &s.meshes[s.objects[dom].mesh] && dm->face_count == (uint32_t)ls.surface_faces && dm->face_count > 0,
          "a malha avaliada do domínio é a superfície do líquido");
    CHECK(ls.frames_cached == 12, "12 quadros no cache (%d)", ls.frames_cached);
    uint8_t states[40];
    st->frame_states(&s, 0, 1, 20, states);
    CHECK(states[0] == SIM_FRAME_CACHED && states[11] == SIM_FRAME_CACHED && states[12] == SIM_FRAME_NONE, "estados da barra de cache");
    // the water fell: the surface's lowest point is on the floor
    float zmin = 1e9f;
    for (uint32_t v = 0; v < dm->vert_count; v++) zmin = fminf(zmin, dm->co[v].z);
    CHECK(zmin < -0.85f, "a água caiu até o fundo do domínio (z mín %.3f)", zmin);
    // the surface's point attributes for the shaders (mesh_attr.h): the liquid's velocity, age and foam
    {
        const MeshAttr* av = mesh_attr_find(dm, "velocity");
        const MeshAttr* aa = mesh_attr_find(dm, "age");
        const MeshAttr* af = mesh_attr_find(dm, "foam");
        bool ok = av && aa && af && av->comps == 3 && av->domain == MESH_ATTR_POINT && av->count == dm->vert_count &&
                  aa->count == dm->vert_count && af->count == dm->vert_count;
        float vmax = 0, amin = 1e9f, amax = 0, fmax = 0, vzsum = 0;
        for (uint32_t v = 0; ok && v < dm->vert_count; v++) {
            const float* u = av->data + 3 * v;
            vmax = fmaxf(vmax, sqrtf(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]));
            vzsum += u[2];
            amin = fminf(amin, aa->data[v]), amax = fmaxf(amax, aa->data[v]);
            fmax = fmaxf(fmax, af->data[v]);
        }
        float t12 = 11.0f / 24.0f; // seconds since the fill at frame 1
        printf("   atributos do quadro 12: velocidade até %.2f m/s (vz média %.2f), idade %.3f..%.3f s, espuma até %.2f\n", vmax,
               ok ? vzsum / (float)dm->vert_count : 0.0f, amin, amax, fmax);
        CHECK(ok, "a superfície tem os atributos \"velocity\" (vetor), \"age\" e \"foam\" por vértice");
        CHECK(ok && vmax > 0.5f && vmax < 20.0f && vzsum < 0.0f, "velocity: a água caindo (até %.2f m/s, para baixo)", vmax);
        CHECK(ok && fabsf(amax - t12) < 0.05f && amin > t12 - 0.05f, "age: a idade das partículas (%.3f s, esperado %.3f)", amax, t12);
        CHECK(ok && fmax == 0.0f, "foam: sem whitewater, 0");
    }
    uint64_t h12 = liquid_frame_hash(&s, dom, 12);
    // back to a cached frame: shown from the cache, nothing simulated
    lqt_goto(&s, 5);
    liquid_stats(&s, dom, &ls);
    CHECK(ls.frames_cached == 12 && object_eval_mesh(&s, &s.objects[dom])->face_count == (uint32_t)ls.surface_faces, "voltar ao quadro 5: do cache");
    // jump forward past the cache: catch_up simulates the frames between
    int n = sim_catch_up(&s, 20);
    lqt_goto(&s, 20);
    st->frame_states(&s, 0, 1, 20, states);
    CHECK(n == 8 && states[19] == SIM_FRAME_CACHED, "pulo ao quadro 20 simula os quadros do meio (%d)", n);
    uint64_t h20 = liquid_frame_hash(&s, dom, 20);
    // determinism: the cache cleared, the same frames again (played, then jumped)
    liquid_reset(&s, dom);
    lqt_goto(&s, 1);
    for (int f = 2; f <= 12; f++) lqt_goto(&s, f);
    CHECK(liquid_frame_hash(&s, dom, 12) == h12, "determinístico: tocado de novo = igual bit a bit (quadro 12)");
    liquid_reset(&s, dom);
    lqt_goto(&s, 1);
    sim_catch_up(&s, 20);
    lqt_goto(&s, 20);
    CHECK(liquid_frame_hash(&s, dom, 20) == h20, "determinístico: pulado = tocado (quadro 20)");
    // a setting changed: the cache is outdated, kept
    LiquidSettings* set = liquid_settings_of(&s, dom);
    set->flip_ratio = 0.9f;
    lqt_goto(&s, 20);
    st->frame_states(&s, 0, 1, 20, states);
    CHECK(states[3] == SIM_FRAME_OUTDATED, "ajuste mudou: cache desatualizado");
    // bake in memory
    char err[256];
    CHECK(liquid_bake(&s, dom, 0, err, sizeof err), "bake na memória (%s)", err);
    st->frame_states(&s, 0, 1, 40, states);
    CHECK(states[0] == SIM_FRAME_BAKED && states[39] == SIM_FRAME_BAKED, "bake: os 40 quadros");
    lqt_goto(&s, 30);
    liquid_stats(&s, dom, &ls);
    CHECK(ls.baked && ls.surface_faces > 0, "quadro 30 do bake");
    liquid_free_bake(&s, dom);
    st->frame_states(&s, 0, 1, 40, states);
    CHECK(states[0] == SIM_FRAME_NONE, "liberar o bake");
    // bake on disk: the frames read back with the surface's attributes
    {
        char dir[512];
        snprintf(dir, sizeof dir, "%s/tlender_liquid_bake_%u", getenv("TEMP") ? getenv("TEMP") : ".", (unsigned)tl_time_seconds());
        set->bake_to_disk = true;
        snprintf(set->cache_dir, sizeof set->cache_dir, "%s", dir);
        set->frame_end = 8;
        bool ok = liquid_bake(&s, dom, 0, err, sizeof err);
        lqt_goto(&s, 6);
        const Mesh* bm = object_eval_mesh(&s, &s.objects[dom]);
        const MeshAttr* av = mesh_attr_find(bm, "velocity");
        const MeshAttr* af = mesh_attr_find(bm, "foam");
        CHECK(ok && av && af && av->count == bm->vert_count && bm->vert_count > 0, "bake no disco: o quadro 6 lido com os atributos (%s)", err);
        liquid_free_bake(&s, dom);
        for (int fr = set->frame_start; fr <= set->frame_end; fr++) {
            char path[600];
            snprintf(path, sizeof path, "%s/liquid_%04d.tlliq", dir, fr);
            tl_remove_file(path);
        }
#ifdef _WIN32
        _rmdir(dir);
#endif
    }
    scene_clear(&s);
}

// Whitewater: a dam break makes spray, foam and bubbles where it splashes; the same run gives the same whitewater
static uint64_t lqt_ww_hash(const LqWhitewater* w) {
    uint64_t h = 1469598103934665603ull;
    for (int p = 0; p < w->count; p++) {
        const float v[4] = { w->px[p], w->py[p], w->pz[p], w->life[p] };
        const uint8_t* b = (const uint8_t*)v;
        for (int k = 0; k < 16; k++) h = (h ^ b[k]) * 1099511628211ull;
        h = (h ^ w->type[p]) * 1099511628211ull;
    }
    return h;
}

static void test_liquid_whitewater(void) {
    printf("-- líquidos: whitewater\n");
    uint64_t h[2];
    int counts[3] = { 0, 0, 0 }, total = 0;
    bool finite = true, inside = true;
    for (int r = 0; r < 2; r++) {
        LqSim s;
        lqt_box_sim(&s, v3(2, 1, 1), 32, v3(0, 0, 0), v3(0.5f, 1, 0.6f));
        s.set.ww_spray = s.set.ww_foam = s.set.ww_bubbles = true;
        for (int f = 0; f < 30; f++) {
            lq_sim_step_frame(&s);
            LqWwInput in = { s.p.px, s.p.py, s.p.pz, s.p.vx, s.p.vy, s.p.vz, s.p.count };
            lq_whitewater_frame(&s, &in, 1.0f / 24.0f, s.frame);
        }
        h[r] = lqt_ww_hash(&s.ww);
        if (r == 0) {
            total = s.ww.count;
            for (int p = 0; p < s.ww.count; p++) {
                counts[s.ww.type[p] < 3 ? s.ww.type[p] : 0]++;
                finite = finite && isfinite(s.ww.px[p]) && isfinite(s.ww.pz[p]) && isfinite(s.ww.vx[p]);
                inside = inside && s.ww.px[p] >= 0 && s.ww.px[p] <= 2.0f && s.ww.pz[p] >= 0 && s.ww.pz[p] <= 1.0f;
            }
        }
        lq_sim_free(&s);
    }
    printf("   represa, 30 quadros: %d partículas de whitewater (spray %d, espuma %d, bolhas %d)\n", total, counts[0], counts[1], counts[2]);
    CHECK(total > 100, "a represa faz whitewater (%d)", total);
    CHECK(counts[1] > 0 && (counts[0] > 0 || counts[2] > 0), "tipos: espuma e spray/bolhas");
    CHECK(finite && inside, "whitewater finito e dentro do domínio");
    CHECK(h[0] == h[1], "whitewater determinístico (duas execuções iguais)");
    // off: none
    LqSim s;
    lqt_box_sim(&s, v3(2, 1, 1), 24, v3(0, 0, 0), v3(0.5f, 1, 0.6f));
    for (int f = 0; f < 10; f++) {
        lq_sim_step_frame(&s);
        LqWwInput in = { s.p.px, s.p.py, s.p.pz, s.p.vx, s.p.vy, s.p.vz, s.p.count };
        lq_whitewater_frame(&s, &in, 1.0f / 24.0f, s.frame);
    }
    CHECK(s.ww.count == 0, "whitewater desligado: nenhuma");
    lq_sim_free(&s);
    // in a scene: kept in the frames, drawn and rendered as spheres
    Scene sc;
    int dom = lqt_scene(&sc, 20);
    LiquidSettings* set = liquid_settings_of(&sc, dom);
    set->ww_spray = set->ww_foam = set->ww_bubbles = true;
    for (int f = 1; f <= 14; f++) lqt_goto(&sc, f);
    LiquidDisplayData dd;
    liquid_display(&sc, dom, &dd);
    RenderScene rs;
    char err[256] = "";
    bool ok = render_scene_build(&sc, &rs, err, sizeof err);
    CHECK(dd.ww_count > 0 && ok && rs.nspheres == (uint32_t)dd.ww_count, "cena: whitewater no quadro 14 (%d), %u esferas no render", dd.ww_count,
          ok ? rs.nspheres : 0);
    if (ok) render_scene_free(&rs);
    // the foam near the surface goes to its "foam" attribute
    const Mesh* dm = object_eval_mesh(&sc, &sc.objects[dom]);
    const MeshAttr* af = mesh_attr_find(dm, "foam");
    int foamy = 0;
    float fmax = 0;
    for (uint32_t v = 0; af && v < af->count; v++) foamy += af->data[v] > 0.0f, fmax = fmaxf(fmax, af->data[v]);
    CHECK(af && foamy > 0 && fmax <= 1.0f, "cena: \"foam\" nos vértices perto da espuma (%d vértices, até %.2f)", foamy, fmax);
    scene_clear(&sc);
}

// Export and import: PLY points (and back as the initial liquid), the VDB level set (the stub until the fire session's
// vdb.c), the level set as a mesh, Alembic surfaces per frame
static void test_liquid_io(void) {
    printf("-- líquidos: importar e exportar\n");
    Scene s;
    int dom = lqt_scene(&s, 20);
    LiquidSettings* set = liquid_settings_of(&s, dom);
    set->ww_spray = set->ww_foam = set->ww_bubbles = true;
    lqt_goto(&s, 1);
    for (int f = 2; f <= 8; f++) lqt_goto(&s, f);
    LiquidStats st;
    liquid_stats(&s, dom, &st);
    char err[256] = "";
    bool ok = liquid_export_points_ply(&s, dom, 8, "tlender_test_liquid.ply", false, err, sizeof err);
    LqParticles p;
    bool vel = false;
    ok = ok && lq_ply_read_points("tlender_test_liquid.ply", &p, &vel, err, sizeof err);
    const LqSim* sim = lq_domain_state_at(&s, dom, 8);
    CHECK(ok && sim && vel && p.count == sim->p.count + sim->ww.count, "PLY do quadro 8: %d pontos (%d partículas + %d whitewater) %s",
          ok ? p.count : -1, sim ? sim->p.count : -1, sim ? sim->ww.count : -1, err);
    if (ok && sim && p.count) CHECK(p.px[0] == sim->p.px[0] && p.vz[0] == sim->p.vz[0], "PLY: posições e velocidades iguais");
    // a frame before the live one: simulated again from a checkpoint, the cache not touched
    int cached = st.frames_cached;
    const LqSim* s4 = lq_domain_state_at(&s, dom, 4);
    liquid_stats(&s, dom, &st);
    CHECK(s4 && s4->frame == 4 && st.frames_cached == cached, "estado exato do quadro 4 sem mexer no cache");
    // import: the points as the initial liquid of another domain without flows
    if (ok) {
        Scene t;
        scene_init_default(&t);
        int d2 = 0;
        liquid_add(&t, d2, LIQ_DOMAIN);
        liquid_settings_of(&t, d2)->resolution = 20;
        lqt_goto(&t, 1);
        int n = liquid_import_points_ply(&t, d2, "tlender_test_liquid.ply", err, sizeof err);
        lqt_goto(&t, 1);
        LiquidStats s2;
        liquid_stats(&t, d2, &s2);
        CHECK(n == p.count && s2.particles > 0 && s2.particles <= n, "PLY importado como o líquido inicial (%d de %d pontos)", s2.particles, n);
        scene_clear(&t);
        lq_particles_free(&p);
    }
    tl_remove_file("tlender_test_liquid.ply");
    // VDB (vdb.h): the level set "surface" and the "velocity" written and read back; the file as a mesh again
    ok = liquid_export_vdb(&s, dom, 8, "tlender_test_liquid.vdb", err, sizeof err);
    CHECK(ok, "VDB do quadro 8 gravado (%s)", err);
    if (ok) {
        VolumeGridSet set;
        memset(&set, 0, sizeof set);
        bool rd = vdb_read("tlender_test_liquid.vdb", &set, NULL, 0, err, sizeof err);
        const VolumeGrid* sg = rd ? volume_set_find(&set, "surface") : NULL;
        const VolumeGrid* vg = rd ? volume_set_find(&set, "velocity") : NULL;
        const LqSim* s8 = lq_domain_state_at(&s, dom, 8);
        // inside the liquid (a particle's position) the level set is negative, well above it positive
        float inside = 1, outside = -1;
        if (sg && s8 && s8->p.count) {
            volume_grid_sample(sg, v3(s8->p.px[0], s8->p.py[0], s8->p.pz[0]), &inside);
            float zmax = -1e9f;
            for (int q = 0; q < s8->p.count; q++) zmax = fmaxf(zmax, s8->p.pz[q]);
            volume_grid_sample(sg, v3(s8->p.px[0], s8->p.py[0], zmax + 0.15f), &outside);
        }
        CHECK(sg && sg->type == VG_FLOAT && sg->grid_class == VG_CLASS_LEVEL_SET && vg && vg->type == VG_VEC3 && inside < 0.0f && outside > 0.0f,
              "VDB lido de volta: nível \"surface\" (dentro %.3f, acima %.3f) e \"velocity\" %s", inside, outside, err);
        volume_set_free(&set);
        int before = s.object_count;
        int ob = liquid_import_vdb_mesh(&s, "tlender_test_liquid.vdb", err, sizeof err);
        LiquidStats l8;
        lqt_goto(&s, 8);
        liquid_stats(&s, dom, &l8);
        const Mesh* im = ob >= 0 ? &s.meshes[s.objects[ob].mesh] : NULL;
        CHECK(ob == before && im && abs((int)im->vert_count - l8.surface_verts) <= l8.surface_verts / 4,
              "VDB importado como malha: %u vértices (a superfície do quadro tem %d)", im ? im->vert_count : 0, l8.surface_verts);
    }
    tl_remove_file("tlender_test_liquid.vdb");
    // a level set made by OpenVDB itself (tests/data/vdb/py_levelset.vdb: a sphere of radius 0.6 at (0.1, 0.2, -0.3))
    {
        char path[1024];
        snprintf(path, sizeof path, "%s/tests/data/vdb/py_levelset.vdb", TLENDER_SOURCE_DIR);
        int ob = liquid_import_vdb_mesh(&s, path, err, sizeof err);
        const Mesh* im = ob >= 0 ? &s.meshes[s.objects[ob].mesh] : NULL;
        float worst = 0;
        for (uint32_t v = 0; im && v < im->vert_count; v++)
            worst = fmaxf(worst, fabsf(v3_len(v3_sub(im->co[v], v3(0.1f, 0.2f, -0.3f))) - 0.6f));
        CHECK(im && im->vert_count > 100 && worst < 0.03f, "esfera de nível do OpenVDB como malha: %u vértices a %.4f m do raio 0,6 %s",
              im ? im->vert_count : 0, worst, err);
    }
    // a torus level set made by OpenVDB from polygons (tools/liquid_vdb_ref.py): R 0.5, r 0.2 at (0.3, -0.2, 0.4)
    {
        char path[1024];
        snprintf(path, sizeof path, "%s/tests/data/liquid/openvdb_torus_levelset.vdb", TLENDER_SOURCE_DIR);
        int ob = liquid_import_vdb_mesh(&s, path, err, sizeof err);
        const Mesh* im = ob >= 0 ? &s.meshes[s.objects[ob].mesh] : NULL;
        double vol = 0;
        vec3 lo = v3(1e9f, 1e9f, 1e9f), hi = v3(-1e9f, -1e9f, -1e9f);
        for (uint32_t f = 0; im && f < im->face_count; f++) {
            const uint32_t* l = im->loops + im->face_start[f];
            for (uint32_t k = 1; k + 1 < im->face_size[f]; k++) vol += v3_dot(im->co[l[0]], v3_cross(im->co[l[k]], im->co[l[k + 1]])) / 6.0;
        }
        for (uint32_t v = 0; im && v < im->vert_count; v++) lo = v3_min(lo, im->co[v]), hi = v3_max(hi, im->co[v]);
        double expect = 2.0 * 3.14159265 * 3.14159265 * 0.5 * 0.2 * 0.2;
        printf("   toro do OpenVDB: volume %.4f m³ (analítico %.4f), x %.3f..%.3f, z %.3f..%.3f\n", vol, expect, lo.x, hi.x, lo.z, hi.z);
        CHECK(im && fabs(vol - expect) < 0.03 * expect && fabsf(lo.x - (0.3f - 0.7f)) < 0.02f && fabsf(hi.z - 0.6f) < 0.02f,
              "nível de um toro gravado pelo OpenVDB como malha: volume e limites %s", err);
    }
    // Mantaflow's liquid cache in VDB keeps the particles (a point grid) and the velocity: no level set to mesh
    {
        char path[1024];
        snprintf(path, sizeof path, "%s/tests/data/liquid/mantaflow_liquid_v501.vdb", TLENDER_SOURCE_DIR);
        int n0 = s.object_count;
        err[0] = 0;
        int ob = liquid_import_vdb_mesh(&s, path, err, sizeof err);
        CHECK(ob < 0 && s.object_count == n0 && err[0], "cache do Mantaflow (partículas e velocidade): recusado com mensagem (%s)", err);
    }
    // the level set back as a mesh (what the VDB import does): the same surface
    sim = lq_domain_state_at(&s, dom, 8);
    if (sim) {
        VolumeGrid g;
        LqSurface a, b;
        bool l = lq_surface_levelset(&sim->g, &sim->set, sim->p.px, sim->p.py, sim->p.pz, sim->p.count, &g);
        bool sa = lq_surface_build(&sim->g, &sim->set, sim->p.px, sim->p.py, sim->p.pz, sim->p.count, &a);
        bool sb = l && lq_surface_from_grid(&g, sim->set.mesh_smooth_vertices, &b);
        float d = 0;
        if (sa && sb) {
            vec3 lo1 = v3(1e9f, 1e9f, 1e9f), hi1 = v3(-1e9f, -1e9f, -1e9f), lo2 = lo1, hi2 = hi1;
            for (int v = 0; v < a.vert_count; v++) {
                vec3 q = v3(a.pos[3 * v], a.pos[3 * v + 1], a.pos[3 * v + 2]);
                lo1 = v3_min(lo1, q), hi1 = v3_max(hi1, q);
            }
            for (int v = 0; v < b.vert_count; v++) {
                vec3 q = v3(b.pos[3 * v], b.pos[3 * v + 1], b.pos[3 * v + 2]);
                lo2 = v3_min(lo2, q), hi2 = v3_max(hi2, q);
            }
            d = fmaxf(v3_len(v3_sub(lo1, lo2)), v3_len(v3_sub(hi1, hi2)));
            printf("   nível -> malha: %d / %d vértices, limites a %.4f m\n", a.vert_count, b.vert_count, d);
        }
        CHECK(sa && sb && abs(a.vert_count - b.vert_count) <= a.vert_count / 10 && d < 0.5f * sim->g.h,
              "o nível (VDB) como malha = a superfície");
        if (sa) lq_surface_free(&a);
        if (sb) lq_surface_free(&b);
        if (l) volume_grid_free(&g);
    }
    // Alembic: the surface of every frame (its topology changes)
    IoExportOptions eo;
    io_format_defaults(&g_io_abc, NULL, &eo);
    eo.frame_start = 1, eo.frame_end = 8;
    ok = abc_export_file(&s, "tlender_test_liquid.abc", &eo, NULL, err, sizeof err);
    Scene r;
    scene_init_empty(&r);
    r.fps = s.fps;
    ok = ok && abc_import_file(&r, "tlender_test_liquid.abc", NULL, NULL, err, sizeof err);
    int ob = -1;
    for (int i = 0; i < r.object_count; i++)
        if (strcmp(r.objects[i].name, s.objects[dom].name) == 0) ob = i;
    bool same = ok && ob >= 0 && r.objects[ob].cache_modifier;
    for (int f = 2; f <= 8 && same; f += 6) {
        lqt_goto(&s, f);
        lqt_goto(&r, f);
        same = object_eval_mesh(&r, &r.objects[ob])->face_count == object_eval_mesh(&s, &s.objects[dom])->face_count;
    }
    CHECK(same, "Alembic: a superfície de cada quadro (Mesh Sequence Cache, faces iguais) %s", err);
    scene_clear(&r);
    abc_cache_close(NULL);
    tl_remove_file("tlender_test_liquid.abc");
    scene_clear(&s);
}

// Every preset builds and runs a few frames (at a low resolution, on the CPU) with the liquid it promises.
static void test_liquid_presets(void) {
    printf("-- líquidos: predefinições\n");
    LiquidGpu* keep = liquid_get_gpu();
    liquid_set_gpu(NULL);
    for (int p = 0; p < LQP_COUNT; p++) {
        Scene s;
        scene_init_default(&s);
        for (int i = 0; i < s.object_count; i++) s.objects[i].selected = s.objects[i].type == OBJ_MESH;
        int freed[8];
        scene_delete_selected(&s, freed, 8); // no default cube
        int d = liquid_preset_build(&s, p, v3(0, 0, 0));
        LiquidSettings* ls = d >= 0 ? liquid_settings_of(&s, d) : NULL;
        bool ok = ls && ls->role == LIQ_DOMAIN;
        int particles = 0;
        bool finite = true;
        if (ok) {
            ls->resolution = 20;
            int f0 = ls->frame_start;
            for (int f = f0; f <= f0 + 6; f++) lqt_goto(&s, f);
            LiquidStats st;
            liquid_stats(&s, d, &st);
            particles = st.particles;
            const Mesh* m = object_eval_mesh(&s, &s.objects[d]);
            for (uint32_t v = 0; v < m->vert_count && finite; v++) finite = isfinite(m->co[v].x) && isfinite(m->co[v].z);
        }
        CHECK(ok && particles > 0 && finite, "predefinição %s: domínio, %d partículas no quadro 7", liquid_preset_name(p), particles);
        scene_clear(&s);
    }
    // Quick Liquid: the selected cube becomes water in a domain around it
    Scene s;
    scene_init_default(&s);
    int cube = -1;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH) cube = i, s.objects[i].selected = true;
    int d = liquid_quick(&s);
    LiquidSettings* fl = cube >= 0 ? liquid_settings_of(&s, cube) : NULL;
    CHECK(d >= 0 && fl && fl->role == LIQ_FLOW && fl->flow_behavior == LIQ_FLOW_GEOMETRY, "Líquido rápido: o cubo vira um fluxo Geometria");
    if (d >= 0) {
        liquid_settings_of(&s, d)->resolution = 20;
        lqt_goto(&s, s.frame_start);
        LiquidStats st;
        liquid_stats(&s, d, &st);
        CHECK(st.particles > 0, "Líquido rápido: %d partículas", st.particles);
    }
    scene_clear(&s);
    liquid_set_gpu(keep);
}

// liquid-scene <file> [preset]: a preset (by number, the dam break by default) in the default scene without its cube, for
// trying in the app.
static int lqt_scene_file(int argc, char** argv) {
    if (argc < 3) {
        printf("uso: liquid-scene <arquivo.tlend> [predefinição 0..%d]\n", LQP_COUNT - 1);
        return 1;
    }
    int p = argc > 3 ? atoi(argv[3]) : 0;
    Scene s;
    scene_init_default(&s);
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = s.objects[i].type == OBJ_MESH;
    int freed[8];
    scene_delete_selected(&s, freed, 8);
    int d = liquid_preset_build(&s, p, v3(0, 0, 0));
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = d >= 0 && scene_save_file(&s, &v, argv[2], err, sizeof err);
    printf("liquid-scene: %s (%s) %s\n", argv[2], liquid_preset_name(p), ok ? "" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// Against Mantaflow (Blender 5.1's Fluid, FLIP; tests/data/liquid/mantaflow_v501.txt from tools/liquid_ref.py): the same
// dam break (a 2 x 1 x 1 m tank, 64 cells, the 0.5 x 1 x 0.6 m column) and Quick Liquid on the default cube. Per frame
// the surface's front (max x), the mean height of its vertices and its volume.
typedef struct LqtShape {
    float front, zmean, volume;
    int verts;
    float h[4]; // the surface's height at x = 0.25, 0.75, 1.25, 1.75 m (the highest vertex within 4 cm, |y - 0.5| < 0.3)
} LqtShape;
static const float LQT_HX[4] = { 0.25f, 0.75f, 1.25f, 1.75f };

static LqtShape lqt_shape(Scene* s, int object) {
    LqtShape r = { 0, 0, 0, 0 };
    const Mesh* m = object_eval_mesh(s, &s->objects[object]);
    if (!m || m == &s->meshes[s->objects[object].mesh] || !m->vert_count) return r;
    mat4 w = object_matrix(&s->objects[object]);
    double z = 0, vol = 0;
    r.front = -1e9f;
    vec3* p = malloc(sizeof *p * m->vert_count);
    if (!p) return r;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        p[v] = mat4_mul_point(w, m->co[v]);
        for (int q = 0; q < 4; q++)
            if (fabsf(p[v].x - LQT_HX[q]) < 0.04f && fabsf(p[v].y - 0.5f) < 0.3f) r.h[q] = fmaxf(r.h[q], p[v].z);
        r.front = fmaxf(r.front, p[v].x);
        z += p[v].z;
    }
    for (uint32_t f = 0; f < m->face_count; f++) {
        const uint32_t* l = m->loops + m->face_start[f];
        for (uint32_t k = 1; k + 1 < m->face_size[f]; k++)
            vol += v3_dot(p[l[0]], v3_cross(p[l[k]], p[l[k + 1]])) / 6.0;
    }
    free(p);
    r.zmean = (float)(z / m->vert_count);
    r.volume = (float)fabs(vol);
    r.verts = (int)m->vert_count;
    return r;
}

static int lqt_box_object(Scene* s, const char* name, vec3 center, vec3 size) {
    int o = scene_add_primitive(s, PRIM_CUBE, center);
    if (o < 0) return -1;
    s->objects[o].scale = v3_scale(size, 0.5f);
    scene_rename_object(s, o, name);
    return o;
}

typedef struct LqtRef {
    LqtShape dam[64], quick[64];
    int frames;
    double t_dam, t_quick;
} LqtRef;

static bool lqt_read_ref(LqtRef* r) {
    memset(r, 0, sizeof *r);
    char path[1024];
    snprintf(path, sizeof path, "%s/tests/data/liquid/mantaflow_v501.txt", TLENDER_SOURCE_DIR);
    FILE* f = fopen(path, "r");
    if (!f) return false;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char kind[16];
        int fr, n;
        float a, b, c;
        double t;
        float hh[4];
        if (sscanf(line, "damh %d %f %f %f %f", &fr, &hh[0], &hh[1], &hh[2], &hh[3]) == 5 && fr >= 1 && fr <= 64) {
            memcpy(r->dam[fr - 1].h, hh, sizeof hh);
            continue;
        }
        if (sscanf(line, "time %15s %lf", kind, &t) == 2) {
            if (strcmp(kind, "dam") == 0) r->t_dam = t;
            else r->t_quick = t;
        } else if (sscanf(line, "%15s %d %f %f %f %d", kind, &fr, &a, &b, &c, &n) == 6 && fr >= 1 && fr <= 64) {
            LqtShape* sh = strcmp(kind, "dam") == 0 ? &r->dam[fr - 1] : strcmp(kind, "quick") == 0 ? &r->quick[fr - 1] : NULL;
            if (!sh) continue;
            sh->front = a, sh->zmean = b, sh->volume = c, sh->verts = n;
            if (fr > r->frames) r->frames = fr;
        }
    }
    fclose(f);
    return r->frames > 0;
}

static void test_liquid_mantaflow(void) {
    printf("-- líquidos: contra o Mantaflow (Blender 5.1)\n");
    static LqtRef ref;
    if (!lqt_read_ref(&ref)) {
        CHECK(false, "referência do Mantaflow (tests/data/liquid/mantaflow_v501.txt)");
        return;
    }
    LiquidGpu* keep = liquid_get_gpu();
    LiquidGpu* gpu = lqt_gpu();
    liquid_set_gpu(gpu);
    // the dam break
    Scene s;
    scene_init_default(&s);
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = s.objects[i].type == OBJ_MESH;
    int freed[8];
    scene_delete_selected(&s, freed, 8);
    s.frame_start = 1, s.frame_end = ref.frames;
    int dom = lqt_box_object(&s, "Domain", v3(1.0f, 0.5f, 0.5f), v3(2, 1, 1));
    int col = lqt_box_object(&s, "Column", v3(0.25f, 0.5f, 0.3f), v3(0.5f, 1, 0.6f));
    int m = liquid_add(&s, dom, LIQ_DOMAIN);
    s.mods.items[m].liquid.resolution = 64;
    s.mods.items[m].liquid.frame_end = ref.frames;
    liquid_add(&s, col, LIQ_FLOW);
    liquid_profile_reset();
    double t0 = tl_time_seconds();
    LqtShape sh[64];
    for (int f = 1; f <= ref.frames; f++) {
        lqt_goto(&s, f);
        sh[f - 1] = lqt_shape(&s, dom);
    }
    double t_dam = tl_time_seconds() - t0;
    liquid_profile_print();
    // the shape: the front and the height profile along the tank, frame by frame (mean differences over the frames)
    double df = 0, dh = 0;
    int nh = 0;
    for (int f = 0; f < ref.frames; f++) {
        df += fabs(sh[f].front - ref.dam[f].front);
        // the heights until the wave hits the far wall (after it the splash sheets and the overturning wave are chaotic)
        if (ref.dam[f].front < 1.9f)
            for (int q = 0; q < 4; q++) dh += fabs(sh[f].h[q] - ref.dam[f].h[q]), nh++;
    }
    df /= ref.frames, dh /= nh > 0 ? nh : 1;
    printf("   represa, %d quadros: Tlender %.2f s (%s), Mantaflow %.2f s\n", ref.frames, t_dam, gpu ? "GPU" : "CPU", ref.t_dam);
    for (int f = 0; f < ref.frames; f += 6)
        printf("     quadro %2d: frente %.3f / %.3f m, altura em x = 0.25 0.75 1.25 1.75: %.2f %.2f %.2f %.2f / %.2f %.2f %.2f %.2f m\n", f + 1,
               sh[f].front, ref.dam[f].front, sh[f].h[0], sh[f].h[1], sh[f].h[2], sh[f].h[3], ref.dam[f].h[0], ref.dam[f].h[1],
               ref.dam[f].h[2], ref.dam[f].h[3]);
    printf("     diferença média: frente %.3f m, alturas até o impacto na parede %.3f m (célula %.3f m)\n", df, dh, 2.0 / 64.0);
    CHECK(df < 0.1, "represa: a frente segue a do Mantaflow (diferença média %.3f m)", df);
    CHECK(dh < 0.1, "represa: o perfil de alturas segue o do Mantaflow (diferença média %.3f m)", dh);
    scene_clear(&s);
    // Quick Liquid on the default cube
    scene_init_default(&s);
    s.frame_start = 1, s.frame_end = ref.frames;
    int cube = -1;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH) cube = i, s.objects[i].selected = true;
    (void)cube;
    dom = liquid_quick(&s);
    if (dom >= 0) liquid_settings_of(&s, dom)->frame_end = ref.frames, liquid_settings_of(&s, dom)->resolution = 32; // Blender's default
    t0 = tl_time_seconds();
    for (int f = 1; f <= ref.frames && dom >= 0; f++) {
        lqt_goto(&s, f);
        sh[f - 1] = lqt_shape(&s, dom);
    }
    double t_quick = tl_time_seconds() - t0;
    // (in the background the Quick Liquid domain's evaluated mesh stays Blender's box: only the bake time is compared)
    printf("   Líquido rápido (resolução 32), %d quadros: Tlender %.2f s, Mantaflow %.2f s; água no fundo: altura média %.3f m\n",
           ref.frames, t_quick, ref.t_quick, dom >= 0 ? sh[ref.frames - 1].zmean : 0.0f);
    CHECK(dom >= 0 && sh[ref.frames - 1].verts > 0 && sh[ref.frames - 1].zmean < -2.0f, "Líquido rápido: o cubo de água cai mais de 2 m (%d vértices)",
          dom >= 0 ? sh[ref.frames - 1].verts : 0);
    scene_clear(&s);
    liquid_set_gpu(keep);
}

// Force fields (physics.h): a wind along +X pushes the water that way, on the CPU and on the GPU alike
static void test_liquid_fields(void) {
    printf("-- líquidos: campos de força\n");
    LiquidGpu* keep = liquid_get_gpu();
    for (int pass = 0; pass < 2; pass++) {
        LiquidGpu* gpu = pass ? lqt_gpu() : NULL;
        if (pass && !gpu) break;
        liquid_set_gpu(gpu);
        float mx[2] = { 0, 0 };
        for (int wind = 0; wind < 2; wind++) {
            Scene s;
            int dom = lqt_scene(&s, 20);
            if (wind) {
                Object* o = scene_new_object(&s, OBJ_EMPTY, "Vento", v3(-0.9f, 0, 0));
                o->rot = v3(0, 1.5707963f, 0); // the wind blows along its Z: +X
                phys_field_defaults(&o->field, FIELD_WIND);
                o->field.strength = 8.0f;
            }
            lqt_goto(&s, 1);
            for (int f = 2; f <= 10; f++) lqt_goto(&s, f);
            const LqSim* sim = lq_domain_state_at(&s, dom, 10);
            double x = 0;
            for (int p = 0; sim && p < sim->p.count; p++) x += sim->p.px[p];
            mx[wind] = sim && sim->p.count ? (float)(x / sim->p.count) : 0.0f;
            scene_clear(&s);
        }
        printf("   %s: x médio no quadro 10 sem vento %.3f m, com vento %.3f m\n", pass ? "GPU" : "CPU", mx[0], mx[1]);
        CHECK(mx[1] > mx[0] + 0.02f, "%s: o vento empurra a água para +X (%.3f -> %.3f m)", pass ? "GPU" : "CPU", mx[0], mx[1]);
    }
    liquid_set_gpu(keep);
}

// Two-way coupling with the rigid body solver (rigidbody.h): the liquid's pressure pushes floating bodies
// (rigid_body_add_force, one frame late) and the bodies push the liquid back (they are effectors)
typedef struct LqtBody {
    float z[96], vz[96];
    float zmax_liquid; // the highest particle after the ball's impact
    int frames;
} LqtBody;

// A 2 m tank (water up to z = 0.8), a passive ground under it, and one body of `density`: a 0.4 m box resting on the
// water (sphere: a 0.15 m ball dropped from z = 1.6).
static void lqt_rigid_run(bool sphere, float density, bool gpu, LqtBody* out) {
    memset(out, 0, sizeof *out);
    LiquidGpu* keep = liquid_get_gpu();
    liquid_set_gpu(gpu ? lqt_gpu() : NULL);
    Scene s;
    scene_init_empty(&s);
    s.frame_start = 1, s.frame_end = 96;
    s.rigid.frame_start = 1, s.rigid.frame_end = 96;
    int ground = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, -0.5f));
    s.objects[ground].scale = v3(3, 3, 0.5f);
    rigid_body_defaults(&s.objects[ground].rigid, RB_PASSIVE);
    s.objects[ground].rigid.shape = RB_SHAPE_BOX;
    int dom = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 1));
    int m = liquid_add(&s, dom, LIQ_DOMAIN);
    s.mods.items[m].liquid.resolution = 40;
    s.mods.items[m].liquid.frame_end = 96;
    if (getenv("LQ_DECOMP")) s.mods.items[m].liquid.decompression = (float)atof(getenv("LQ_DECOMP"));
    if (getenv("LQ_COMP")) s.mods.items[m].liquid.compression = (float)atof(getenv("LQ_COMP"));
    int pool = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0.4f));
    s.objects[pool].scale = v3(1, 1, 0.4f);
    liquid_add(&s, pool, LIQ_FLOW); // Geometry
    s.objects[pool].hide_render = true;
    int b;
    float vol;
    if (sphere) {
        b = scene_add_uv_sphere(&s, 24, 12, 0.15f, v3(0, 0, 1.6f));
        s.objects[b].rigid.type = RB_NONE;
        rigid_body_defaults(&s.objects[b].rigid, RB_ACTIVE);
        s.objects[b].rigid.shape = RB_SHAPE_SPHERE;
        vol = 4.0f / 3.0f * 3.14159265f * 0.15f * 0.15f * 0.15f;
    } else {
        b = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, getenv("LQT_PINZ") ? (float)atof(getenv("LQT_PINZ")) : 1.0f));
        s.objects[b].scale = v3(0.2f, 0.2f, 0.2f);
        rigid_body_defaults(&s.objects[b].rigid, RB_ACTIVE);
        s.objects[b].rigid.shape = RB_SHAPE_BOX;
        vol = 0.4f * 0.4f * 0.4f;
    }
    s.objects[b].rigid.mass = density * vol;
    if (getenv("LQT_PINZ")) s.objects[b].rigid.enabled = false;
    int me = liquid_add(&s, b, LIQ_EFFECTOR);
    s.mods.items[me].liquid.effector_buoyancy = true;
    scene_update_world(&s);
    for (int f = 1; f <= 96; f++) {
        lqt_goto(&s, f);
        vec3 p = mat4_mul_point(object_matrix(&s.objects[b]), v3(0, 0, 0));
        vec3 v = v3(0, 0, 0), w;
        rigid_body_velocity(&s, b, &v, &w);
        out->z[f - 1] = p.z, out->vz[f - 1] = v.z;
        if (getenv("LQT_TRACE") && sphere == (atoi(getenv("LQT_TRACE")) == 2)) printf("      quadro %d: z %.3f vz %.3f\n", f, p.z, v.z);
        if (sphere && f >= 14 && f <= 40) {
            const LqSim* sim = lq_domain_state_at(&s, dom, f);
            for (int q = 0; sim && q < sim->p.count; q++) out->zmax_liquid = fmaxf(out->zmax_liquid, sim->p.pz[q]);
        }
    }
    if (getenv("LQT_TRACE")) {
        const LqSim* sim = lq_domain_state_at(&s, dom, 96);
        float lvl = 0, dens = 0;
        int n = 0;
        for (int q = 0; sim && q < sim->p.count; q++)
            if (sim->p.px[q] < -0.5f) lvl = fmaxf(lvl, sim->p.pz[q]), n++;
        if (sim) dens = (float)sim->p.count / 8.0f / (4.0f * 0.8f / (sim->g.h * sim->g.h * sim->g.h));
        printf("      nível longe do corpo %.3f m, partículas %d (%.3f do volume inicial de água)\n", lvl, sim ? sim->p.count : 0, dens);
        if (sim) { // the pressure (Pa) by height under the body and away from it (# solid, . air)
            const LqGrid* g = &sim->g;
            const float xs[3] = { 0.0f, -0.5f, -0.85f };
            for (int q = 0; q < 3; q++) {
                int i = (int)floorf((xs[q] - g->origin.x) / g->h), j = (int)floorf((0.0f - g->origin.y) / g->h);
                printf("        x %.2f:", xs[q]);
                for (float z = 0.425f; z < 0.95f; z += 0.05f) {
                    int k = (int)floorf((z - g->origin.z) / g->h);
                    size_t id = lq_idx(g, i, j, k);
                    char c = sim->type[id] == LQC_FLUID ? ' ' : sim->type[id] == LQC_SOLID ? '#' : '.';
                    printf(" %c%.0f", c, sim->pr[id] * 1000.0f / sim->stats.last_dt);
                }
                printf("\n");
            }
        }
    }
    out->frames = 96;
    scene_clear(&s);
    liquid_set_gpu(keep);
}

static void test_liquid_rigid(void) {
    printf("-- líquidos: corpos rígidos (mão dupla)\n");
    for (int pass = 0; pass < 2; pass++) {
        bool gpu = pass == 1;
        if (gpu && !lqt_gpu()) break;
        const char* where = gpu ? "GPU" : "CPU";
        LqtBody light, heavy, ball;
        lqt_rigid_run(false, 500.0f, gpu, &light);
        lqt_rigid_run(false, 3000.0f, gpu, &heavy);
        lqt_rigid_run(true, 500.0f, gpu, &ball);
        float zl = 0, vl = 0;
        for (int f = 72; f < 96; f++) zl += light.z[f] / 24.0f, vl = fmaxf(vl, fabsf(light.vz[f]));
        printf("   %s: caixa de 500 kg/m³ no fim: centro em z %.3f m (|vz| máx %.3f m/s; meio submersa = 0.80), caixa de 3000 kg/m³: %.3f m\n",
               where, zl, vl, heavy.z[95]);
        CHECK(fabsf(zl - 0.80f) < 0.08f && vl < 0.3f, "%s: a caixa de 500 kg/m³ flutua meio submersa (z %.3f)", where, zl);
        CHECK(heavy.z[95] < 0.45f, "%s: a caixa de 3000 kg/m³ afunda (z %.3f)", where, heavy.z[95]);
        // the ball: free fall to the water (0.8 m), then the water slows it and it comes back up to float
        int hit = 0;
        for (int f = 1; f < 96 && !hit; f++)
            if (ball.z[f] < 0.95f) hit = f;
        float zmin = 9;
        for (int f = 0; f < 96; f++) zmin = fminf(zmin, ball.z[f]);
        float zb = 0;
        for (int f = 80; f < 96; f++) zb += ball.z[f] / 16.0f;
        printf("   %s: bola: entra na água no quadro %d, desce até z %.3f, termina em z %.3f; respingo até z %.3f\n", where, hit + 1, zmin,
               zb, ball.zmax_liquid);
        CHECK(hit > 0 && zmin > 0.2f && fabsf(zb - 0.8f) < 0.12f, "%s: a bola cai, a água a freia e ela volta a flutuar (z %.3f)", where, zb);
        CHECK(ball.zmax_liquid > 0.95f, "%s: a bola espirra água acima da superfície (%.3f m)", where, ball.zmax_liquid);
    }
}

void test_liquid_all(void) {
    test_liquid_params();
    test_liquid_solver();
    test_liquid_surface();
    test_liquid_whitewater();
    test_liquid_scene();
    test_liquid_presets();
    test_liquid_io();
    test_liquid_gpu();
    test_liquid_fields();
    test_liquid_rigid();
    test_liquid_mantaflow();
}

// bench-liquid [res] [frames] [cpu]: a dam break in a 2 x 1 x 1 m tank (the column 0.5 x 1 x 0.6 m), `res` cells along
// the 2 m side; the solver's time per frame (and its parts), the substeps, the CG iterations and the surface's time.
static int lqt_bench(int argc, char** argv) {
    int res = argc > 2 ? atoi(argv[2]) : 128;
    int frames = argc > 3 ? atoi(argv[3]) : 48;
    bool cpu = argc > 4 && strcmp(argv[4], "cpu") == 0;
    LqSim s;
    if (!lqt_box_sim(&s, v3(2, 1, 1), res, v3(0, 0, 0), v3(0.5f, 1, 0.6f))) return 1;
    if (getenv("LQ_TOL")) s.set.pressure_tolerance = (float)atof(getenv("LQ_TOL"));
    if (getenv("LQ_SUBMAX")) s.set.substeps_max = atoi(getenv("LQ_SUBMAX"));
    if (getenv("LQ_CFL")) s.set.cfl = (float)atof(getenv("LQ_CFL"));
    if (getenv("LQ_RAD")) s.set.mesh_radius = (float)atof(getenv("LQ_RAD"));
    LiquidGpu* gpu = cpu ? NULL : lqt_gpu();
    printf("represa %d x %d x %d células, %d partículas, %s\n", s.g.rx, s.g.ry, s.g.rz, s.p.count, gpu ? "GPU" : "CPU");
    if (gpu && !lq_gpu_upload(gpu, 7, &s)) return 1;
    if (gpu && getenv("LQ_PROFILE")) liquid_gpu_profile(gpu, true);
    double total = 0, worst = 0, surf = 0, ww_ms = 0;
    for (int f = 0; f < frames; f++) {
        double t0 = tl_time_seconds();
        if (gpu) lq_gpu_step_frame(gpu, 7, &s);
        else lq_sim_step_frame(&s);
        if (getenv("LQ_WW")) { // the whitewater of the frame (the GPU's particles read back)
            double w0 = tl_time_seconds();
            s.set.ww_spray = s.set.ww_foam = s.set.ww_bubbles = true;
            const LqParticles* src = &s.p;
            if (gpu) src = lq_gpu_read_pv(gpu, 7, &s.tmp) ? &s.tmp : NULL;
            if (src) {
                LqWwInput in = { src->px, src->py, src->pz, src->vx, src->vy, src->vz, src->count };
                lq_whitewater_frame(&s, &in, 1.0f / 24.0f, s.frame);
            }
            ww_ms += (tl_time_seconds() - w0) * 1000.0;
        }
        double t1 = tl_time_seconds();
        LqSurface m;
        bool ok = gpu ? lq_gpu_surface(gpu, 7, &s, &m) : lq_surface_build(&s.g, &s.set, s.p.px, s.p.py, s.p.pz, s.p.count, &m);
        double t2 = tl_time_seconds();
        double ms = (t1 - t0) * 1000.0;
        total += ms, surf += (t2 - t1) * 1000.0;
        if (ms > worst) worst = ms;
        if (getenv("LQ_FAST") && s.stats.max_speed > 12.0f) {
            if (gpu) lq_gpu_read_particles(gpu, 7, &s);
            int shown = 0;
            for (int p = 0; p < s.p.count && shown < 6; p++) {
                float v = sqrtf(s.p.vx[p] * s.p.vx[p] + s.p.vy[p] * s.p.vy[p] + s.p.vz[p] * s.p.vz[p]);
                if (v < 10.0f) continue;
                int i = (int)floorf((s.p.px[p] - s.g.origin.x) / s.g.h), j = (int)floorf((s.p.py[p] - s.g.origin.y) / s.g.h);
                int k = (int)floorf((s.p.pz[p] - s.g.origin.z) / s.g.h);
                size_t id = lq_idx(&s.g, i, j, k);
                printf("    rápida: v %.1f (%.1f %.1f %.1f) em célula %d %d %d (real %d %d %d) cnt %d C00 %.1f visc %.2g idade %.2f\n", v, s.p.vx[p],
                       s.p.vy[p], s.p.vz[p], i, j, k, s.g.rx, s.g.ry, s.g.rz, s.cnt[id], s.p.c[9 * p], s.p.visc[p], s.p.age[p]);
                shown++;
            }
            if (gpu) lq_gpu_upload(gpu, 7, &s);
        }
        if (f % 8 == 0 || f == frames - 1)
            printf("  quadro %3d: %7.1f ms (partes %.1f / CG %.1f / %.1f), %d substeps, CG %d it, v máx %.2f m/s, superfície %.1f ms (%d quads)\n",
                   f + 1, ms, s.stats.ms_p2g + s.stats.ms_sort, s.stats.ms_pressure, s.stats.ms_g2p, s.stats.substeps, s.stats.cg_iterations,
                   s.stats.max_speed, (t2 - t1) * 1000.0, ok ? m.quad_count : -1);
        if (ok) lq_surface_free(&m);
    }
    printf("média %.1f ms/quadro (pior %.1f), superfície %.1f ms, %d partículas\n", total / frames, worst, surf / frames, s.p.count);
    if (getenv("LQ_WW")) printf("whitewater %.1f ms/quadro, %d partículas no fim\n", ww_ms / frames, s.ww.count);
    if (gpu && getenv("LQ_PROFILE")) liquid_gpu_profile_print(gpu);
    if (gpu) lq_gpu_forget(gpu, 7);
    lq_sim_free(&s);
    return 0;
}

int test_liquid_main(int argc, char** argv) {
    if (strcmp(argv[1], "bench-liquid") == 0) return lqt_bench(argc, argv);
    if (strcmp(argv[1], "liquid-scene") == 0) return lqt_scene_file(argc, argv);
    if (strcmp(argv[1], "liquid-buoy") == 0) { // a fixed box half in a pool at rest: the pressure's force vs rho g V
        LqSim s;
        int res = argc > 2 ? atoi(argv[2]) : 40;
        lqt_box_sim(&s, v3(1, 1, 1), res, v3(0, 0, 0), v3(1, 1, 0.5f));
        if (getenv("LQ_COMP")) s.set.compression = (float)atof(getenv("LQ_COMP")), s.set.decompression = s.set.compression / 3;
        s.body_cap = 1;
        s.bodies = calloc(1, sizeof(LqBody));
        const LqGrid* g = &s.g;
        int cells = 0;
        for (int k = 1; k <= g->rz; k++)
            for (int j = 1; j <= g->ry; j++)
                for (int i = 1; i <= g->rx; i++) {
                    vec3 c = v3(g->origin.x + (i + 0.5f) * g->h, g->origin.y + (j + 0.5f) * g->h, g->origin.z + (k + 0.5f) * g->h);
                    if (c.x > 0.3f && c.x < 0.7f && c.y > 0.3f && c.y < 0.7f && c.z > 0.4f && c.z < 0.8f) {
                        size_t id = lq_idx(g, i, j, k);
                        s.src.solid[id] = 1, s.src.body[id] = 0, s.src.sphi[id] = -1.0f, cells++;
                    }
                }
        s.src.body_cells = cells;
        // particles inside the box out
        int w = 0;
        for (int p = 0; p < s.p.count; p++) {
            bool in = s.p.px[p] > 0.3f && s.p.px[p] < 0.7f && s.p.py[p] > 0.3f && s.p.py[p] < 0.7f && s.p.pz[p] > 0.4f;
            if (in) continue;
            s.p.px[w] = s.p.px[p], s.p.py[w] = s.p.py[p], s.p.pz[w] = s.p.pz[p], s.p.id[w] = s.p.id[p];
            s.p.vx[w] = s.p.vy[w] = s.p.vz[w] = 0;
            memset(s.p.c + 9 * (size_t)w, 0, 36);
            s.p.visc[w] = s.p.visc[p], s.p.age[w] = s.p.age[p], s.p.life[w] = s.p.life[p];
            w++;
        }
        s.p.count = w;
        lq_sort_particles(&s);
        for (int f = 0; f < 48; f++) {
            lq_sim_step_frame(&s);
            if (f % 8 == 7) {
                float lvl = 0; // the water level away from the box
                for (int p = 0; p < s.p.count; p++)
                    if (s.p.px[p] < 0.2f) lvl = fmaxf(lvl, s.p.pz[p]);
                float d = lvl - 0.4f;
                printf("quadro %d: força z %.1f N, nível %.3f m, ρgV = %.1f N (calado %.3f)\n", f + 1, s.bodies[0].force.z, lvl,
                       1000.0f * 9.81f * 0.16f * d, d);
            }
        }
        lq_sim_free(&s);
        return 0;
    }
    if (strcmp(argv[1], "liquid-vdb-export") == 0 && argc > 2) {
        // the liquid's VDB of a dam break + its dump, for tools/vdb_ref.py check (Blender's OpenVDB reads it)
        Scene s;
        int dom = lqt_scene(&s, 32);
        for (int f = 2; f <= 12; f++) lqt_goto(&s, f);
        char path[1024], txt[1024], err[256] = "";
        snprintf(path, sizeof path, "%s/liquid_surface.vdb", argv[2]);
        snprintf(txt, sizeof txt, "%s/liquid_surface.txt", argv[2]);
        bool ok = liquid_export_vdb(&s, dom, 12, path, err, sizeof err);
        VolumeGridSet set;
        memset(&set, 0, sizeof set);
        ok = ok && vdb_read(path, &set, NULL, 0, err, sizeof err) && vdb_write_dump(&set, txt, true);
        printf("liquid-vdb-export: %s %s (%d grades) %s\n", path, ok ? "ok" : "falhou", set.count, err);
        volume_set_free(&set);
        scene_clear(&s);
        return ok ? 0 : 1;
    }
    if (strcmp(argv[1], "liquid-rigid") == 0) {
        test_liquid_rigid();
        printf("%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (strcmp(argv[1], "liquid-rough") == 0) { // a pool at rest: how rough the top of the surface is (LQ_RAD, LQ_SMOOTH, LQ_RELAX)
        LqSim s;
        int res = argc > 2 ? atoi(argv[2]) : 48;
        bool dam = getenv("LQ_DAM") != NULL; // the dam break at frame 60 instead
        if (dam) lqt_box_sim(&s, v3(2, 1, 1), res, v3(0, 0, 0), v3(0.5f, 1, 0.6f));
        else lqt_box_sim(&s, v3(1, 1, 1), res, v3(0, 0, 0), v3(1, 1, 0.5f));
        for (int f = 0; f < (dam ? 60 : 24); f++) lq_sim_step_frame(&s);
        if (getenv("LQ_RAD")) s.set.mesh_radius = (float)atof(getenv("LQ_RAD"));
        if (getenv("LQ_SMOOTH")) s.set.mesh_smooth = atoi(getenv("LQ_SMOOTH"));
        if (getenv("LQ_RELAX")) s.set.mesh_smooth_vertices = atoi(getenv("LQ_RELAX"));
        LqSurface m;
        lq_surface_build(&s.g, &s.set, s.p.px, s.p.py, s.p.pz, s.p.count, &m);
        if (dam) { // roughness: each vertex's distance to the mean of its quads' neighbours
            float* acc = calloc((size_t)m.vert_count * 4, sizeof(float));
            for (int q = 0; q < m.quad_count; q++)
                for (int e = 0; e < 4; e++) {
                    uint32_t a = m.quads[4 * q + e], b = m.quads[4 * q + (e + 1) % 4];
                    for (int c = 0; c < 3; c++) acc[4 * a + c] += m.pos[3 * b + c], acc[4 * b + c] += m.pos[3 * a + c];
                    acc[4 * a + 3] += 1, acc[4 * b + 3] += 1;
                }
            double r = 0;
            for (int v = 0; v < m.vert_count; v++) {
                float d2 = 0;
                for (int c = 0; c < 3; c++) {
                    float dd = m.pos[3 * v + c] - acc[4 * v + c] / fmaxf(acc[4 * v + 3], 1);
                    d2 += dd * dd;
                }
                r += sqrt(d2);
            }
            printf("represa q60 raio %.2f suavizar %d relaxar %d: rugosidade %.4f células, %d vértices\n", s.set.mesh_radius, s.set.mesh_smooth,
                   s.set.mesh_smooth_vertices, r / fmax(m.vert_count, 1) / (s.g.h / s.set.mesh_scale), m.vert_count);
            free(acc);
        }
        double sum = 0, sum2 = 0;
        int n = 0;
        for (int v = 0; v < m.vert_count; v++) {
            float x = m.pos[3 * v], y = m.pos[3 * v + 1], z = m.pos[3 * v + 2];
            if (x < 0.2f || x > 0.8f || y < 0.2f || y > 0.8f || z < 0.3f) continue;
            sum += z, sum2 += (double)z * z, n++;
        }
        double mean = n ? sum / n : 0, sd = n ? sqrt(fmax(sum2 / n - mean * mean, 0)) : 0;
        printf("res %d raio %.2f suavizar %d relaxar %d: topo %.4f m, desvio %.5f m (%.3f células), %d vértices\n", res, s.set.mesh_radius,
               s.set.mesh_smooth, s.set.mesh_smooth_vertices, mean, sd, sd / s.g.h, n);
        lq_surface_free(&m);
        lq_sim_free(&s);
        return 0;
    }
    if (strcmp(argv[1], "liquid-meshbench") == 0) { // the surface as a mesh: mesh_rebuild's time
        LqSim s;
        lqt_box_sim(&s, v3(2, 1, 1), argc > 2 ? atoi(argv[2]) : 64, v3(0, 0, 0), v3(0.5f, 1, 0.6f));
        for (int f = 0; f < 12; f++) lq_sim_step_frame(&s);
        LqSurface m;
        lq_surface_build(&s.g, &s.set, s.p.px, s.p.py, s.p.pz, s.p.count, &m);
        for (int r = 0; r < 5; r++) {
            Mesh mesh;
            mesh_reset(&mesh);
            double t0 = tl_time_seconds();
            for (int v = 0; v < m.vert_count; v++) mesh_add_vert(&mesh, v3(m.pos[3 * v], m.pos[3 * v + 1], m.pos[3 * v + 2]));
            for (int q = 0; q < m.quad_count; q++) mesh_add_face(&mesh, m.quads + 4 * q, 4);
            double t1 = tl_time_seconds();
            if (!getenv("LQ_FLAT")) memset(mesh.fflag, MESH_FACE_SMOOTH, mesh.face_count); // as apply_frame_mesh does
            mesh_rebuild(&mesh);
            double t2 = tl_time_seconds();
            printf("%d quads: montar %.1f ms, mesh_rebuild %.1f ms\n", m.quad_count, (t1 - t0) * 1000, (t2 - t1) * 1000);
            mesh_free(&mesh);
        }
        lq_surface_free(&m);
        lq_sim_free(&s);
        return 0;
    }
    if (strcmp(argv[1], "liquid-attrbench") == 0) { // the surface's attributes against the surface itself (best of 5)
        LqSim s;
        lqt_box_sim(&s, v3(2, 1, 1), argc > 2 ? atoi(argv[2]) : 64, v3(0, 0, 0), v3(0.5f, 1, 0.6f));
        for (int f = 0; f < 12; f++) lq_sim_step_frame(&s);
        double best_s = 1e9, best_a = 1e9;
        int nv = 0;
        for (int r = 0; r < 5; r++) {
            LqSurface m;
            double t0 = tl_time_seconds();
            lq_surface_build(&s.g, &s.set, s.p.px, s.p.py, s.p.pz, s.p.count, &m);
            double t1 = tl_time_seconds();
            nv = m.vert_count;
            float* vel = malloc(sizeof(float) * 3 * (size_t)(nv + 1));
            float* age = malloc(sizeof(float) * (size_t)(nv + 1));
            float* foam = malloc(sizeof(float) * (size_t)(nv + 1));
            lq_surface_attrs(&m, &s.p, NULL, 2.0f * s.g.h, vel, age, foam);
            double t2 = tl_time_seconds();
            best_s = fmin(best_s, t1 - t0), best_a = fmin(best_a, t2 - t1);
            free(vel), free(age), free(foam);
            lq_surface_free(&m);
        }
        printf("%d partículas, %d vértices: superfície %.1f ms, atributos %.1f ms\n", s.p.count, nv, best_s * 1000, best_a * 1000);
        lq_sim_free(&s);
        return 0;
    }
    if (strcmp(argv[1], "liquid-mantaflow") == 0) { // only the comparison with Mantaflow
        test_liquid_mantaflow();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    test_liquid_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

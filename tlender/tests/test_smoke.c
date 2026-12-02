// Fire and smoke (smoke*.c): the CPU solver (projection, multigrid, emission, buoyancy, combustion, determinism, the
// adaptive box), the emitters' voxelization, the settings. The GPU solver, the simulation in the scene, the render and
// the files have their own parts below (test_smoke_gpu*, test_smoke_scene*).
//   tlender_tests smoke            everything
//   tlender_tests bench-smoke ...  timings (see test_smoke_main)
#include "../src/smoke.h"
#include "../src/smoke_emit.h"
#include "../src/smoke_gpu.h"
#include "../src/smoke_presets.h"
#include "../src/io_vdb.h"
#include "../src/smoke_sim.h"
#include "../src/volume_object.h"

static void test_smoke_scene(bool gpu);
static uint32_t g_smoke_rng = 1;
static float smoke_rand(void) {
    g_smoke_rng = g_smoke_rng * 1664525u + 1013904223u;
    return (float)(g_smoke_rng >> 8) / 16777215.0f * 2.0f - 1.0f;
}

static void smoke_test_grid(SmokeGrid* g, int n, float h) {
    int v[3] = { n, n, n };
    smoke_grid_init(g, v, h, v3(-0.5f * n * h, -0.5f * n * h, -0.5f * n * h));
}

static SmokeStepInput smoke_test_input(const SmokeGrid* g, const SmokeFrameEmitter* em, int count, float dt, float time) {
    SmokeStepInput in;
    memset(&in, 0, sizeof in);
    in.dt = dt;
    in.time = time;
    in.gravity = v3(0, 0, -9.81f);
    in.emitters = em;
    in.emitter_count = count;
    in.to_world = mat4_mul(mat4_translate(g->lo), mat4_scale(v3(g->h, g->h, g->h)));
    in.world_dir_to_domain = mat4_identity();
    in.domain_dir_to_world = mat4_identity();
    return in;
}

static float smoke_centroid_z(const SmokeGrid* g) {
    double s = 0, sz = 0;
    for (int k = 0; k < g->n[2]; k++)
        for (int j = 0; j < g->n[1]; j++)
            for (int i = 0; i < g->n[0]; i++) {
                float d = g->scal[((size_t)i + (size_t)g->n[0] * ((size_t)j + (size_t)g->n[1] * k)) * 4];
                s += d;
                sz += d * (k + g->box_lo[2] + 0.5);
            }
    return s > 0 ? (float)(sz / s) : -1.0f;
}

static float smoke_max_channel(const SmokeGrid* g, int ch) {
    float m = 0;
    size_t n = (size_t)g->n[0] * g->n[1] * g->n[2];
    for (size_t c = 0; c < n; c++) m = fmaxf(m, g->scal[c * 4 + ch]);
    return m;
}

static void test_smoke_projection(void) {
    SmokeDomain d;
    smoke_domain_defaults(&d);
    SmokeGrid g;
    smoke_test_grid(&g, 32, 0.1f);
    size_t nf = (size_t)33 * 33 * 33 * 3;
    g_smoke_rng = 7;
    for (size_t i = 0; i < nf; i++) g.vel[i] = smoke_rand();
    float vmax;
    float div0 = smoke_grid_divergence(&g, &vmax);
    double res[4];
    int cyc[4] = { 1, 2, 4, 12 };
    SmokeGrid w;
    for (int t = 0; t < 4; t++) {
        smoke_grid_copy(&w, &g);
        smoke_grid_project(&w, &d, 1.0f / 24.0f, cyc[t]);
        res[t] = w.residual;
        smoke_grid_free(&w);
    }
    CHECK(res[1] < res[0] * 0.5 && res[2] < res[1] * 0.5 && res[3] < 2e-4,
          "multigrid converge: resíduo relativo %.2g, %.2g, %.2g, %.2g (1, 2, 4, 12 ciclos V; div antes %.1f)", res[0], res[1],
          res[2], res[3], div0);
    // A solid sphere and closed walls: Neumann faces
    smoke_grid_copy(&w, &g);
    for (int k = 0; k < 32; k++)
        for (int j = 0; j < 32; j++)
            for (int i = 0; i < 32; i++) {
                float x = i - 15.5f, y = j - 15.5f, z = k - 15.5f;
                if (x * x + y * y + z * z < 36.0f) w.solid[i + 32 * (j + 32 * k)] = 1;
            }
    d.closed_walls = 63;
    smoke_grid_project(&w, &d, 1.0f / 24.0f, 16);
    float vm2, div2 = smoke_grid_divergence(&w, &vm2);
    float wall = 0.0f, solid_face = 0.0f;
    for (int k = 0; k < 32; k++)
        for (int j = 0; j < 32; j++) wall = fmaxf(wall, fabsf(w.vel[((size_t)0 + 33 * (j + 33 * (size_t)k)) * 3]));
    for (int k = 1; k < 32; k++)
        for (int j = 1; j < 32; j++)
            for (int i = 1; i < 32; i++) {
                bool a = w.solid[(i - 1) + 32 * (j + 32 * k)], b = w.solid[i + 32 * (j + 32 * k)];
                if (a != b) solid_face = fmaxf(solid_face, fabsf(w.vel[((size_t)i + 33 * (j + 33 * (size_t)k)) * 3]));
            }
    CHECK(div2 * w.h / vm2 < 2e-4 && wall == 0.0f && solid_face == 0.0f,
          "paredes fechadas e esfera sólida: div relativa %.2g, velocidade normal na parede %.2g e no sólido %.2g",
          div2 * w.h / vm2, wall, solid_face);
    smoke_grid_free(&w);
    // Expansion: the divergence after the projection is the source
    smoke_grid_copy(&w, &g);
    d.closed_walls = 0;
    memset(w.vel, 0, nf * sizeof(float));
    for (int k = 12; k < 20; k++)
        for (int j = 12; j < 20; j++)
            for (int i = 12; i < 20; i++) w.div_src[i + 32 * (j + 32 * k)] = 5.0f;
    smoke_grid_project(&w, &d, 1.0f / 24.0f, 16);
    float vm3, div3 = smoke_grid_divergence(&w, &vm3);
    float out = w.vel[((size_t)20 + 33 * (16 + 33 * 16)) * 3]; // +x face of the source block: outward
    CHECK(div3 < 5e-3f * 5.0f && out > 0.0f, "expansão: div = fonte (erro %.2g de 5/s), sai do bloco (%.3f m/s)", div3, out);
    smoke_grid_free(&w);
    smoke_grid_free(&g);
}

static void test_smoke_plume(void) {
    SmokeDomain d;
    smoke_domain_defaults(&d);
    d.noise_strength = 0.0f; // the plume alone
    SmokeGrid g;
    smoke_test_grid(&g, 32, 0.05f);
    SmokeFrameEmitter em;
    mat4 m = mat4_mul(mat4_translate(v3(0, 0, -0.55f)), mat4_scale(v3(0.15f, 0.15f, 0.15f)));
    CHECK(smoke_emit_shape(&em, &g, SMOKE_SHAPE_SPHERE, m, 0.0f, false), "esfera emissora voxelizada");
    smoke_object_defaults(&em.set);
    em.set.emit = true;
    float z0 = -1.0f, z1 = -1.0f;
    for (int s = 0; s < 30; s++) {
        SmokeStepInput in = smoke_test_input(&g, &em, 1, 1.0f / 24.0f, (float)s / 24.0f);
        smoke_grid_step(&g, &d, &in);
        if (s == 5) z0 = smoke_centroid_z(&g);
    }
    z1 = smoke_centroid_z(&g);
    float vm, div = smoke_grid_divergence(&g, &vm);
    CHECK(z1 > z0 + 2.0f && smoke_grid_total(&g, 0) > 0.0f, "a fumaça quente sobe (centro em z %.1f -> %.1f células)", z0, z1);
    CHECK(div * g.h / fmaxf(vm, 1e-3f) < 0.05f, "divergência depois do passo (relativa %.2g, %d ciclos V)", div * g.h / vm,
          d.pressure_iterations);
    // Determinism: the same run again is equal bit for bit
    SmokeGrid g2;
    smoke_test_grid(&g2, 32, 0.05f);
    for (int s = 0; s < 30; s++) {
        SmokeStepInput in = smoke_test_input(&g2, &em, 1, 1.0f / 24.0f, (float)s / 24.0f);
        smoke_grid_step(&g2, &d, &in);
    }
    size_t nc = (size_t)32 * 32 * 32;
    CHECK(memcmp(g.scal, g2.scal, nc * 16) == 0 && memcmp(g.vel, g2.vel, (size_t)33 * 33 * 33 * 12) == 0, "determinístico");
    smoke_grid_free(&g2);
    smoke_grid_free(&g);
    smoke_emit_free(&em);
}

static void test_smoke_fire(void) {
    SmokeDomain d;
    smoke_domain_defaults(&d);
    SmokeGrid g;
    smoke_test_grid(&g, 32, 0.05f);
    SmokeFrameEmitter em;
    smoke_emit_shape(&em, &g, SMOKE_SHAPE_SPHERE, mat4_mul(mat4_translate(v3(0, 0, -0.5f)), mat4_scale(v3(0.12f, 0.12f, 0.12f))), 0.0f, false);
    smoke_object_defaults(&em.set);
    em.set.density = 0.0f;
    em.set.fuel = 1.0f;
    em.set.temperature = 1.0f;
    for (int s = 0; s < 24; s++) {
        SmokeStepInput in = smoke_test_input(&g, &em, 1, 1.0f / 24.0f, (float)s / 24.0f);
        smoke_grid_step(&g, &d, &in);
    }
    float flame = smoke_max_channel(&g, 3), temp = smoke_max_channel(&g, 1), smoke = smoke_grid_total(&g, 0);
    CHECK(flame > 0.5f && temp > 1.2f && smoke > 0.0f, "combustão: chama %.2f, temperatura %.2f, fumaça %.3g", flame, temp, smoke);
    smoke_grid_free(&g);
    smoke_emit_free(&em);
}

static void test_smoke_adaptive(void) {
    SmokeGrid g;
    int v[3] = { 128, 64, 64 };
    smoke_grid_init(&g, v, 0.05f, v3(0, 0, 0));
    // content in one corner
    float one[4] = { 1, 0.5f, 0, 0 };
    for (int k = 2; k < 6; k++)
        for (int j = 3; j < 7; j++)
            for (int i = 100; i < 104; i++) memcpy(&g.scal[((size_t)i + 128 * ((size_t)j + 64 * k)) * 4], one, 16);
    int lo[3], n[3];
    smoke_grid_needed_box(&g, NULL, 0, 6, 0.005f, lo, n);
    CHECK(lo[0] == 80 && n[0] == 32 && lo[1] == 0 && n[1] == 16 && lo[2] == 0 && n[2] == 16,
          "caixa adaptativa: %d..%d x %d..%d x %d..%d", lo[0], lo[0] + n[0], lo[1], lo[1] + n[1], lo[2], lo[2] + n[2]);
    float before = smoke_grid_total(&g, 0);
    CHECK(smoke_grid_resize(&g, lo, n) && g.n[0] == 32 && fabsf(smoke_grid_total(&g, 0) - before) < 1e-6f,
          "redimensionar mantém o conteúdo");
    smoke_grid_free(&g);
}

static void test_smoke_emitters(void) {
    SmokeGrid g;
    smoke_test_grid(&g, 64, 0.05f);
    SmokeFrameEmitter e;
    // sphere of 0.6 m: its volume in cells
    smoke_emit_shape(&e, &g, SMOKE_SHAPE_SPHERE, mat4_scale(v3(0.6f, 0.6f, 0.6f)), 0.0f, false);
    double sum = 0;
    size_t n = (size_t)e.dim[0] * e.dim[1] * e.dim[2];
    for (size_t c = 0; c < n; c++) sum += e.weight[c];
    double exact = 4.0 / 3.0 * 3.14159265358979 * 0.6 * 0.6 * 0.6 / (0.05 * 0.05 * 0.05);
    CHECK(fabs(sum - exact) / exact < 0.02, "esfera: %.0f células, esperado %.0f", sum, exact);
    smoke_emit_free(&e);
    // a closed cube mesh of 1 m (12 triangles) against the box primitive
    static const float cv[8][3] = { { -0.5f, -0.5f, -0.5f }, { 0.5f, -0.5f, -0.5f }, { 0.5f, 0.5f, -0.5f }, { -0.5f, 0.5f, -0.5f },
                                    { -0.5f, -0.5f, 0.5f },  { 0.5f, -0.5f, 0.5f },  { 0.5f, 0.5f, 0.5f },  { -0.5f, 0.5f, 0.5f } };
    static const int cf[12][3] = { { 0, 2, 1 }, { 0, 3, 2 }, { 4, 5, 6 }, { 4, 6, 7 }, { 0, 1, 5 }, { 0, 5, 4 },
                                   { 1, 2, 6 }, { 1, 6, 5 }, { 2, 3, 7 }, { 2, 7, 6 }, { 3, 0, 4 }, { 3, 4, 7 } };
    vec3 tri[36];
    for (int t = 0; t < 12; t++)
        for (int c = 0; c < 3; c++) tri[t * 3 + c] = v3(cv[cf[t][c]][0] + 0.013f, cv[cf[t][c]][1] - 0.007f, cv[cf[t][c]][2]);
    CHECK(smoke_emit_mesh(&e, &g, tri, 12, true, 0.0f), "cubo fechado voxelizado");
    sum = 0;
    n = (size_t)e.dim[0] * e.dim[1] * e.dim[2];
    for (size_t c = 0; c < n; c++) sum += e.weight[c];
    CHECK(fabs(sum - 8000.0) / 8000.0 < 0.03, "cubo por paridade: %.0f células de 8000", sum);
    smoke_emit_free(&e);
    // an open plane: the band only
    vec3 plane[6] = { v3(-0.5f, -0.5f, 0.01f), v3(0.5f, -0.5f, 0.01f), v3(0.5f, 0.5f, 0.01f),
                      v3(-0.5f, -0.5f, 0.01f), v3(0.5f, 0.5f, 0.01f), v3(-0.5f, 0.5f, 0.01f) };
    CHECK(smoke_emit_mesh(&e, &g, plane, 2, false, 0.1f), "plano aberto");
    sum = 0;
    n = (size_t)e.dim[0] * e.dim[1] * e.dim[2];
    for (size_t c = 0; c < n; c++) sum += e.weight[c];
    CHECK(sum > 300 && sum < 1200, "plano emite numa faixa (%.0f células)", sum);
    smoke_emit_free(&e);
    smoke_grid_free(&g);
}

static void test_smoke_settings(void) {
    SmokeDomain a, b;
    smoke_domain_defaults(&a);
    a.voxel_size = 0.031f;
    a.wind = v3(1, 2, 3);
    a.closed_walls = 16;
    snprintf(a.bake_dir, sizeof a.bake_dir, "C:/bake;x=y");
    char buf[4096];
    smoke_domain_params(&a, buf, sizeof buf);
    smoke_domain_defaults(&b);
    smoke_domain_set_params(&b, buf);
    CHECK(b.voxel_size == a.voxel_size && b.wind.y == 2.0f && b.closed_walls == 16 && strcmp(b.bake_dir, "C:/bake_x_y") == 0,
          "ajustes do domínio por nome, ida e volta");
    SmokeObject o, p;
    smoke_object_defaults(&o);
    o.emit = true;
    o.shape = SMOKE_SHAPE_TORUS;
    o.velocity = v3(0, 0, 4);
    smoke_object_params(&o, buf, sizeof buf);
    smoke_object_defaults(&p);
    smoke_object_set_params(&p, buf);
    CHECK(memcmp(&o, &p, sizeof o) == 0, "ajustes do emissor por nome, ida e volta");
    o.burst_interval = 1.0f;
    o.burst_duration = 0.25f;
    CHECK(smoke_object_active(&o, 1.0f, 24) == 1.0f && smoke_object_active(&o, 12.0f, 24) == 0.0f &&
              smoke_object_active(&o, 25.5f, 24) == 1.0f,
          "rajadas");
    SmokeSimple s;
    smoke_simple_get(&b, &s);
    smoke_domain_defaults(&b);
    smoke_simple_get(&b, &s);
    CHECK(fabsf(s.combustion - 0.5f) < 1e-5f && fabsf(s.turbulence - 0.5f) < 1e-5f, "painel simples no meio com os padrões");
    s.combustion = 1.0f;
    smoke_simple_set(&b, &s, 2.0f);
    CHECK(fabsf(b.burn_rate - 24.0f) < 1e-3f, "combustão no máximo: 4x");
}


// --- GPU ------------------------------------------------------------------------------------------------------------------

static float packed_total(const SmokePacked* p, int ch, float h) {
    double s = 0;
    for (int b = 0; b < p->count; b++)
        for (int c = 0; c < 512; c++) {
            float v[4];
            smoke_packed_cell(p, b, c, v);
            s += v[ch];
        }
    return (float)(s * h * h * h);
}

static float packed_centroid_z(const SmokePacked* p) {
    double s = 0, sz = 0;
    for (int b = 0; b < p->count; b++)
        for (int c = 0; c < 512; c++) {
            float v[4];
            smoke_packed_cell(p, b, c, v);
            s += v[0];
            sz += v[0] * (p->origin[b * 3 + 2] + (c >> 6) + 0.5);
        }
    return s > 0 ? (float)(sz / s) : -1.0f;
}

// The plume of test_smoke_plume on the GPU: the same within the half floats and the hardware filtering.
static void smoke_gpu_run_plume(SmokeGpu* sg, const SmokeDomain* d, int steps, SmokePacked* out, double* ms) {
    SmokeGrid shape;
    smoke_test_grid(&shape, 32, 0.05f);
    SmokeFrameEmitter em;
    smoke_emit_shape(&em, &shape, SMOKE_SHAPE_SPHERE, mat4_mul(mat4_translate(v3(0, 0, -0.55f)), mat4_scale(v3(0.15f, 0.15f, 0.15f))), 0.0f, false);
    smoke_object_defaults(&em.set);
    SmokeGpuGrid* g = smoke_gpu_grid_create(sg, shape.vres, shape.h, shape.lo, false);
    int lo[3] = { 0, 0, 0 };
    double t = 0;
    memset(out, 0, sizeof *out);
    for (int s = 0; s < steps; s++) {
        SmokeStepInput in = smoke_test_input(&shape, &em, 1, 1.0f / 24.0f, (float)s / 24.0f);
        smoke_gpu_frame(sg, g, d, &in, 1, lo, shape.n, s == 0, NULL, 0);
        SmokePacked p;
        if (smoke_gpu_collect(sg, g, &p)) {
            t += smoke_gpu_last_ms(g);
            if (s == steps - 1) *out = p;
            else smoke_packed_free(&p);
        }
    }
    if (ms) *ms = t / steps;
    smoke_gpu_grid_destroy(sg, g);
    smoke_emit_free(&em);
    smoke_grid_free(&shape);
}

static void test_smoke_gpu(GpuDevice* dev) {
    printf("-- fogo e fumaça: solver na GPU\n");
    char err[256] = "";
    SmokeGpu* sg = smoke_gpu_create(dev->gpu, dev->device, dev->queue, dev->family, err, sizeof err);
    CHECK(sg != NULL, "contexto da fumaça na GPU (%s)", err);
    if (!sg) return;
    // Projection of a random field on the GPU: divergence free within the 16-bit velocity
    {
        SmokeDomain d;
        smoke_domain_defaults(&d);
        d.pressure_iterations = 8;
        d.noise_strength = 0.0f;
        d.vorticity = 0.0f;
        SmokeGrid shape;
        smoke_test_grid(&shape, 32, 0.05f);
        SmokeFrameEmitter em;
        smoke_emit_shape(&em, &shape, SMOKE_SHAPE_SPHERE, mat4_scale(v3(0.3f, 0.3f, 0.3f)), 0.0f, false);
        smoke_object_defaults(&em.set);
        em.set.expansion = 4.0f; // a source of divergence
        em.set.velocity = v3(1.0f, 0.5f, 0.0f);
        SmokeGpuGrid* g = smoke_gpu_grid_create(sg, shape.vres, shape.h, shape.lo, true);
        int lo[3] = { 0, 0, 0 };
        SmokeStepInput in = smoke_test_input(&shape, &em, 1, 1.0f / 24.0f, 0.0f);
        bool ok = smoke_gpu_frame(sg, g, &d, &in, 1, lo, shape.n, true, NULL, 0);
        float div = -1, vmax = 0;
        ok = ok && smoke_gpu_divergence(sg, g, &div, &vmax);
        CHECK(ok && vmax > 0.1f && div * shape.h / vmax < 2e-3f, "GPU: divergência depois da projeção (relativa %.2g, %.2f m/s)",
              div * shape.h / vmax, vmax);
        // the same step on the CPU from the same start: velocities match
        SmokeGrid cpu;
        smoke_test_grid(&cpu, 32, 0.05f);
        smoke_grid_step(&cpu, &d, &in);
        SmokeGrid back;
        ok = smoke_gpu_read_state(sg, g, &back);
        float worst = 0, ref = 0;
        size_t nf = (size_t)33 * 33 * 33 * 3;
        for (size_t f = 0; ok && f < nf; f++) {
            worst = fmaxf(worst, fabsf(back.vel[f] - cpu.vel[f]));
            ref = fmaxf(ref, fabsf(cpu.vel[f]));
        }
        float cvm, cdiv = smoke_grid_divergence(&cpu, &cvm);
        printf("    divergência relativa: GPU %.3g, CPU %.3g (%d ciclos V)\n", div * shape.h / vmax, cdiv * shape.h / cvm, d.pressure_iterations);
        CHECK(ok && worst < 0.02f * ref, "GPU x CPU: um passo, velocidade (diferença %.3g de %.3g m/s; divergência relativa da CPU %.2g)", worst,
              ref, cdiv * shape.h / cvm);
        smoke_grid_free(&back);
        smoke_grid_free(&cpu);
        smoke_gpu_grid_destroy(sg, g);
        smoke_emit_free(&em);
        smoke_grid_free(&shape);
    }
    // The plume: CPU x GPU after 30 frames, and deterministic
    {
        SmokeDomain d;
        smoke_domain_defaults(&d);
        d.noise_strength = 0.0f;
        SmokePacked a, b;
        double ms;
        smoke_gpu_run_plume(sg, &d, 30, &a, &ms);
        smoke_gpu_run_plume(sg, &d, 30, &b, NULL);
        CHECK(a.count == b.count && a.count > 0 && memcmp(a.data, b.data, (size_t)a.count * SMOKE_BRICK_WORDS * 4) == 0,
              "GPU determinística (%d blocos, %.2f ms por passo em 32^3)", a.count, ms);
        SmokeGrid cpu;
        smoke_test_grid(&cpu, 32, 0.05f);
        SmokeFrameEmitter em;
        smoke_emit_shape(&em, &cpu, SMOKE_SHAPE_SPHERE, mat4_mul(mat4_translate(v3(0, 0, -0.55f)), mat4_scale(v3(0.15f, 0.15f, 0.15f))), 0.0f, false);
        smoke_object_defaults(&em.set);
        for (int s = 0; s < 30; s++) {
            SmokeStepInput in = smoke_test_input(&cpu, &em, 1, 1.0f / 24.0f, (float)s / 24.0f);
            smoke_grid_step(&cpu, &d, &in);
        }
        float tc = smoke_grid_total(&cpu, 0), tg = packed_total(&a, 0, 0.05f);
        float zc = smoke_centroid_z(&cpu), zg = packed_centroid_z(&a);
        CHECK(fabsf(tc - tg) / tc < 0.05f && fabsf(zc - zg) < 1.0f, "GPU x CPU: pluma de 30 quadros (fumaça %.4g x %.4g, centro z %.2f x %.2f)",
              tg, tc, zg, zc);
        SmokePacked cp;
        smoke_grid_pack(&cpu, 0.0f, &cp);
        CHECK(abs(cp.count - a.count) <= a.count / 10 + 2, "blocos ocupados: CPU %d, GPU %d", cp.count, a.count);
        smoke_packed_free(&cp);
        smoke_packed_free(&a);
        smoke_packed_free(&b);
        smoke_grid_free(&cpu);
        smoke_emit_free(&em);
    }
    // the simulation in the scene on the GPU
    smoke_gpu_set_default(sg);
    test_smoke_scene(true);
    smoke_gpu_set_default(NULL);
    smoke_gpu_destroy(sg);
}

// --- The simulation in the scene ------------------------------------------------------------------------------------------

// A domain box of 2 m (voxel 0.08: 32 cells) and a sphere emitter (an empty) near its floor.
static int smoke_test_scene(Scene* s, bool fire) {
    scene_init_empty(s);
    int dom = scene_add_volume_object(s, VOL_SOURCE_SIM, NULL, v3(0, 0, 1.0f), v3(2, 2, 2));
    VolumeData* v = object_volume(s, &s->objects[dom]);
    v->smoke.voxel_size = 0.0625f;
    v->smoke.frame_start = 1;
    v->smoke.frame_end = 40;
    v->smoke.noise_strength = 0.0f;
    Object* e = scene_new_object(s, OBJ_EMPTY, "Emitter", v3(0, 0, 0.3f));
    e->scale = v3(0.2f, 0.2f, 0.2f);
    smoke_object_defaults(&e->smoke);
    e->smoke.emit = true;
    e->smoke.shape = SMOKE_SHAPE_SPHERE;
    if (fire) {
        e->smoke.fuel = 1.0f;
        e->smoke.density = 0.0f;
    }
    return dom;
}

static void smoke_scene_goto(Scene* s, int frame) {
    s->frame_current = frame;
    anim_evaluate_scene(s, (float)frame);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

static double grids_total(const VolumeGridSet* set, const char* name) {
    const VolumeGrid* g = set ? volume_set_find(set, name) : NULL;
    double t = 0;
    for (int l = 0; g && l < g->leaf_count; l++)
        for (int v = 0; v < VG_LEAF_VOXELS; v++) t += g->leaves[l].values[v];
    return t;
}

static void test_smoke_scene(bool gpu) {
    printf("-- fogo e fumaça: simulação na cena (%s)\n", gpu ? "GPU" : "CPU");
    smoke_sim_force_cpu(!gpu);
    static Scene s;
    int dom = smoke_test_scene(&s, false);
    // playing 1..20
    for (int f = 1; f <= 20; f++) smoke_scene_goto(&s, f);
    const VolumeGridSet* g20 = volume_object_grids(&s, dom);
    double play20 = grids_total(g20, "density");
    CHECK(g20 && play20 > 0.0, "tocando: a fumaça aparece (densidade %.1f no quadro 20)", play20);
    uint8_t st[40];
    const SimType* t = sim_type_find("SMOKE");
    t->frame_states(&s, 0, 1, 40, st);
    int cached = 0;
    for (int i = 0; i < 40; i++) cached += st[i] == SIM_FRAME_CACHED;
    CHECK(cached == 20 && st[19] == SIM_FRAME_CACHED && st[20] == SIM_FRAME_NONE, "barra de cache: 20 quadros (%d)", cached);
    // back to 10: from the cache; forward to 30 by a jump (catch up)
    smoke_scene_goto(&s, 10);
    double c10 = grids_total(volume_object_grids(&s, dom), "density");
    CHECK(c10 > 0.0 && c10 < play20, "voltar ao quadro 10 mostra o cache (%.1f)", c10);
    sim_catch_up(&s, 30);
    smoke_scene_goto(&s, 30);
    double jump30 = grids_total(volume_object_grids(&s, dom), "density");
    // a fresh scene played to 30 gives the same
    static Scene s2;
    int dom2 = smoke_test_scene(&s2, false);
    for (int f = 1; f <= 30; f++) smoke_scene_goto(&s2, f);
    double play30 = grids_total(volume_object_grids(&s2, dom2), "density");
    CHECK(jump30 > 0.0 && jump30 == play30, "pular = tocar (quadro 30: %.6f e %.6f)", jump30, play30);
    // a jump far without catch_up (renders, tests): the evaluation simulates the frames between
    static Scene s3;
    int dom3 = smoke_test_scene(&s3, false);
    smoke_scene_goto(&s3, 30);
    double direct30 = grids_total(volume_object_grids(&s3, dom3), "density");
    CHECK(direct30 == play30, "ir direto ao quadro 30 = tocar (%.6f)", direct30);
    // a setting change outdates the cache and the next evaluation simulates again
    VolumeData* v = object_volume(&s, &s.objects[dom]);
    v->smoke.buoyancy_heat = 3.0f;
    smoke_scene_goto(&s, 30);
    t->frame_states(&s, 0, 1, 40, st);
    double changed = grids_total(volume_object_grids(&s, dom), "density");
    CHECK(changed != jump30 && st[29] == SIM_FRAME_CACHED, "ajuste mudado: simulado de novo (%.3f, antes %.3f, estado %d)", changed,
          jump30, st[29]);
    CHECK(st[34] == SIM_FRAME_NONE, "quadros depois do atual sem cache");
    // fire: flame and temperature grids
    static Scene sf;
    int domf = smoke_test_scene(&sf, true);
    smoke_scene_goto(&sf, 15);
    const VolumeGridSet* gf = volume_object_grids(&sf, domf);
    CHECK(grids_total(gf, "flame") > 0.0 && grids_total(gf, "temperature") > 0.0, "fogo: grades flame e temperature");
    // bake to OpenVDB files and read back
    char err[256] = "";
    v = object_volume(&s2, &s2.objects[dom2]);
    v->smoke.frame_end = 12;
    snprintf(v->smoke.bake_dir, sizeof v->smoke.bake_dir, "smoke_bake_test_%s", gpu ? "gpu" : "cpu");
    bool baked = smoke_sim_bake(&s2, dom2, 0, err, sizeof err);
    char path[400];
    snprintf(path, sizeof path, "%s/%s_0012.vdb", v->smoke.bake_dir, s2.objects[dom2].name);
    VdbInfo info;
    CHECK(baked && vdb_probe(path, &info, err, sizeof err) && info.grid_count == 4, "bake: VDB por quadro (%s) %s", path, err);
    t->frame_states(&s2, 0, 1, 12, st);
    CHECK(st[0] == SIM_FRAME_BAKED && st[11] == SIM_FRAME_BAKED, "barra de cache: quadros do bake");
    smoke_scene_goto(&s2, 12);
    double b12 = grids_total(volume_object_grids(&s2, dom2), "density");
    CHECK(b12 > 0.0, "o bake é lido de volta (densidade %.2f)", b12);
    smoke_sim_free_bake(&s2, dom2);
    FILE* fh = tl_fopen(path, "rb");
    CHECK(!fh && !smoke_sim_is_baked(&s2, dom2), "liberar o bake apaga os arquivos");
    if (fh) fclose(fh);
    // the bake as a VDB sequence in a volume object
    scene_clear(&s);
    scene_clear(&s2);
    scene_clear(&s3);
    scene_clear(&sf);
    smoke_sim_force_cpu(false);
}

// --- Render ---------------------------------------------------------------------------------------------------------------

static float json_first(const char* text, const char* key) {
    const char* p = strstr(text, key);
    if (!p) return -1.0f;
    p = strchr(p, '[');
    return p ? strtof(p + 1, NULL) : -1.0f;
}

// A volume object reading tests/data/smoke/volume_box.vdb (a 32^3 box of density 1, 2 m) under a white world, seen
// from above through an orthographic camera.
static int smoke_box_scene_file(Scene* s, int shader, const char* file) {
    scene_init_empty(s);
    s->render.world_color[0] = s->render.world_color[1] = s->render.world_color[2] = 1.0f;
    s->render.world_strength = 1.0f;
    char path[600];
    snprintf(path, sizeof path, "%s/tests/data/smoke/volume_box.vdb", TLENDER_SOURCE_DIR);
    if (file) snprintf(path, sizeof path, "%s", file);
    int o = scene_add_volume_object(s, VOL_SOURCE_FILE, path, v3(0, 0, 0), v3(1, 1, 1));
    int m = scene_add_material(s, "Volume");
    NodeTree* t = s->materials[m].tree;
    nodetree_init(t);
    int out = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 400, 0);
    if (shader == 0) { // Volume Absorption of 0.5 x the density grid (an Attribute node, as Cycles needs)
        int ab = nodetree_add_node(t, NODE_VOLUME_ABSORPTION, 200, 0);
        int at = nodetree_add_node(t, NODE_ATTRIBUTE, 0, 0);
        int mu = nodetree_add_node(t, NODE_MATH, 100, 0);
        snprintf(t->nodes[at].image, sizeof t->nodes[at].image, "density");
        t->nodes[mu].prop[0] = MATH_MULTIPLY;
        t->nodes[mu].in[1][0] = 0.5f;
        t->nodes[ab].in[0][0] = t->nodes[ab].in[0][1] = t->nodes[ab].in[0][2] = 0.0f;
        nodetree_link(t, at, 2, mu, 0);
        nodetree_link(t, mu, 0, ab, 1);
        nodetree_link(t, ab, 0, out, 1);
    } else { // Principled Volume (the density grid by itself)
        int pv = nodetree_add_node(t, NODE_PRINCIPLED_VOLUME, 200, 0);
        t->nodes[pv].in[0][0] = t->nodes[pv].in[0][1] = t->nodes[pv].in[0][2] = 0.8f;
        t->nodes[pv].in[1][0] = 0.5f;
        nodetree_link(t, pv, 0, out, 1);
    }
    object_set_material(&s->objects[o], m);
    return o;
}
static int smoke_box_scene(Scene* s, int shader) { return smoke_box_scene_file(s, shader, NULL); }

static void test_smoke_render(void) {
    printf("-- fogo e fumaça: render (caixa VDB contra o Cycles, CPU x GPU)\n");
    char path[600];
    snprintf(path, sizeof path, "%s/tests/data/smoke/cycles_volume_box.json", TLENDER_SOURCE_DIR);
    FILE* fh = tl_fopen(path, "rb");
    char text[2048] = "";
    if (fh) {
        size_t n = fread(text, 1, sizeof text - 1, fh);
        text[n] = 0;
        fclose(fh);
    }
    float ref[2] = { json_first(text, "\"absorption\""), json_first(text, "\"principled\"") };
    CHECK(ref[0] > 0 && ref[1] > 0, "referência do Cycles (%s)", path);
    static Scene s;
    float box_abs = 0.0f;
    for (int c = 0; c < 2; c++) {
        smoke_box_scene(&s, c);
        RenderCamera cam = cam_down(v3(0, 0, 6), 0.5f, 32, 32);
        int spp = c == 0 ? 16 : 256;
        float* a = cpu_image(&s, &cam, spp);
        float* b = gpu_image(&s, &cam, spp, NULL);
        float ma[3] = { 0, 0, 0 }, mb[3] = { 0, 0, 0 };
        if (a) region_mean(a, 32, 8, 8, 24, 24, ma);
        if (b) region_mean(b, 32, 8, 8, 24, 24, mb);
        const char* what = c == 0 ? "absorção" : "Principled Volume";
        if (c == 0) box_abs = ma[0];
        if (c == 0) {
            float analytic = expf(-0.5f * 31.75f / 16.0f); // the voxels' extent, the trilinear edge inside it
            CHECK(fabsf(ma[0] - analytic) < 0.005f, "%s: CPU %.4f, analítico %.4f", what, ma[0], analytic);
        }
        CHECK(fabsf(ma[0] - ref[c]) < 0.02f * ref[c], "%s: CPU %.4f, Cycles %.4f", what, ma[0], ref[c]);
        if (b) CHECK(fabsf(mb[0] - ma[0]) < 0.015f * ma[0], "%s: GPU %.4f x CPU %.4f", what, mb[0], ma[0]);
        free(a);
        free(b);
        scene_clear(&s);
    }
    // The same box with one brick far away (index 3200, 3200, -3200, under the box: the dense brick table would pass
    // 2^25 cells and the grid was left out of the render): through the two-level table, CPU and GPU see the box as before.
    {
        char src[600], err[200] = "";
        const char* tmpv = "tlender_test_scattered.vdb";
        snprintf(src, sizeof src, "%s/tests/data/smoke/volume_box.vdb", TLENDER_SOURCE_DIR);
        VolumeGridSet set;
        memset(&set, 0, sizeof set);
        bool ok = vdb_read(src, &set, NULL, 0, err, (int)sizeof err) && set.count > 0;
        VolumeGrid* g = ok ? volume_set_find(&set, "density") : NULL;
        float one = 1.0f;
        ok = ok && g && volume_grid_set(g, 3200, 3200, -3200, &one);
        VdbWriteOptions wo = { false, true };
        ok = ok && vdb_write(tmpv, &set, &wo, err, (int)sizeof err);
        volume_set_free(&set);
        CHECK(ok, "VDB com um brick longe gravado (%s)", err);
        smoke_box_scene_file(&s, 0, tmpv);
        RenderCamera cam = cam_down(v3(0, 0, 6), 0.5f, 32, 32);
        float* a = cpu_image(&s, &cam, 16);
        float* b = gpu_image(&s, &cam, 16, NULL);
        float ma[3] = { 0, 0, 0 }, mb[3] = { 0, 0, 0 };
        if (a) region_mean(a, 32, 8, 8, 24, 24, ma);
        if (b) region_mean(b, 32, 8, 8, 24, 24, mb);
        CHECK(fabsf(ma[0] - box_abs) < 0.01f, "grade espalhada no render: CPU %.4f, a caixa sozinha %.4f", ma[0], box_abs);
        if (b) CHECK(fabsf(mb[0] - ma[0]) < 0.015f * ma[0] + 0.002f, "grade espalhada: GPU %.4f x CPU %.4f", mb[0], ma[0]);
        free(a);
        free(b);
        scene_clear(&s);
        tl_remove_file(tmpv);
    }
    // A simulated fire: the Fire node glows, CPU x GPU
    int dom = smoke_test_scene(&s, true);
    smoke_scene_goto(&s, 14);
    int m = scene_add_material(&s, "Fire");
    NodeTree* t = s.materials[m].tree;
    nodetree_init(t);
    int out = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 400, 0), fire = nodetree_add_node(t, NODE_VOLUME_FIRE, 0, 0);
    nodetree_link(t, fire, 0, out, 1);
    object_set_material(&s.objects[dom], m);
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.0f;
    RenderCamera cam = cam_down(v3(0, 0, 8), 1.0f, 48, 48);
    cam.pos = v3(0, -8, 1.0f);
    cam.fwd = v3(0, 1, 0);
    cam.up = v3(0, 0, 1);
    cam.right = v3(1, 0, 0);
    float* a = cpu_image(&s, &cam, 64);
    float* b = gpu_image(&s, &cam, 64, NULL);
    float ia = a ? image_mean(a, 48, 48) : 0.0f, ib = b ? image_mean(b, 48, 48) : ia;
    CHECK(ia > 0.01f, "fogo simulado emite luz (média %.4f)", ia);
    CHECK(fabsf(ia - ib) < 0.03f * ia, "fogo: GPU %.4f x CPU %.4f", ib, ia);
    free(a);
    free(b);
    scene_clear(&s);
}

// --- Presets, quick effects, the file ---------------------------------------------------------------------------------

static void test_smoke_presets(void) {
    printf("-- fogo e fumaça: predefinições e efeitos rápidos\n");
    smoke_sim_force_cpu(true);
    CHECK(smoke_preset_count() >= 20, "%d predefinições", smoke_preset_count());
    CHECK(smoke_preset_find("candle_flame") >= 0 && smoke_preset_find("aerial_explosion_1") >= 0 &&
              smoke_preset_find("dry_ice_smoke") >= 0 && smoke_preset_find("73_nebula") >= 0,
          "nomes das predefinições do EmberGen");
    static Scene s;
    int bad = 0, empty = 0;
    for (int p = 0; p < smoke_preset_count(); p++) {
        const SmokePresetDef* d = smoke_preset_at(p);
        scene_init_empty(&s);
        int em = -1, dom = smoke_preset_apply(&s, p, v3(0, 0, 0), &em);
        if (dom < 0 || em < 0 || s.objects[dom].type != OBJ_VOLUME || !s.objects[em].smoke.emit || s.objects[dom].slot_count < 1) {
            bad++;
            printf("  predefinição %s não montou\n", d->id);
            scene_clear(&s);
            continue;
        }
        VolumeData* v = object_volume(&s, &s.objects[dom]);
        v->smoke.max_resolution = 32; // quick: the look is not tested here
        v->smoke.adaptive = false;
        v->revision++;
        // the emitter inside the domain
        vec3 lo, hi, ep = s.objects[em].loc;
        object_world_bounds(&s, &s.objects[dom], &lo, &hi);
        bool inside = ep.x > lo.x && ep.x < hi.x && ep.y > lo.y && ep.y < hi.y && ep.z > lo.z && ep.z < hi.z;
        for (int f = 1; f <= 4; f++) smoke_scene_goto(&s, f);
        const VolumeGridSet* set = smoke_sim_grids(&s, dom);
        double dsum = grids_total(set, "density") + grids_total(set, "flame") + grids_total(set, "fuel") +
                      fabs(grids_total(set, "temperature"));
        if (!(dsum > 0.0) || !isfinite(dsum) || !inside) {
            empty++;
            printf("  predefinição %s: soma %.3g, emissor dentro %d\n", d->id, dsum, inside);
        }
        scene_clear(&s);
    }
    CHECK(bad == 0, "toda predefinição monta domínio, emissor e material (%d falharam)", bad);
    CHECK(empty == 0, "toda predefinição emite (%d sem nada)", empty);
    // Quick Fire on a cube: the cube emits fuel, the domain around it, the Fire material
    scene_init_empty(&s);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(1, 2, 0.5f));
    s.objects[cube].scale = v3(0.3f, 0.3f, 0.3f);
    int sel[1] = { cube };
    int dom = smoke_quick_effect(&s, SMOKE_KIND_FIRE, sel, 1);
    CHECK(dom >= 0 && s.objects[cube].smoke.emit && s.objects[cube].smoke.fuel > 0 && s.objects[cube].smoke.shape == SMOKE_SHAPE_MESH,
          "Fogo rápido: o cubo vira emissor de combustível");
    if (dom >= 0) {
        vec3 lo, hi;
        object_world_bounds(&s, &s.objects[dom], &lo, &hi);
        CHECK(lo.x < 0.7f && hi.x > 1.3f && lo.z < 0.2f && hi.z > 2.0f, "o domínio envolve o cubo e sobe");
        int mi = object_material(&s.objects[dom], 0);
        const Material* m = mi >= 0 ? &s.materials[mi] : NULL;
        bool fire = false;
        for (int n = 0; m && n < m->tree->node_count; n++) fire |= m->tree->nodes[n].type == NODE_VOLUME_FIRE;
        CHECK(fire, "o domínio tem o material de fogo");
    }
    int none = smoke_quick_effect(&s, SMOKE_KIND_SMOKE, NULL, 0);
    CHECK(none < 0, "efeito rápido sem objetos não faz nada");
    scene_clear(&s);
    smoke_sim_force_cpu(false);
}

static void test_smoke_file(void) {
    printf("-- fogo e fumaça: .tlend v45 e volume de arquivo\n");
    static Scene s, l;
    int dom = smoke_test_scene(&s, true);
    VolumeData* v = object_volume(&s, &s.objects[dom]);
    v->smoke.vorticity = 0.77f;
    v->smoke.fire_color = SMOKE_FIRE_BLUE;
    v->smoke.wind = v3(1, 2, 3);
    snprintf(v->smoke.bake_dir, sizeof v->smoke.bake_dir, "C:/bake dir/x");
    int e = -1;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].smoke.emit) e = i;
    s.objects[e].smoke.burst_interval = 0.5f;
    s.objects[e].smoke.collide = true;
    int m = smoke_material_new(&s, SMOKE_KIND_FIRE, SMOKE_FIRE_BLUE);
    NodeTree* t = s.materials[m].tree;
    int at = nodetree_add_node(t, NODE_ATTRIBUTE, 0, 200);
    snprintf(t->nodes[at].image, sizeof t->nodes[at].image, "flames");
    object_set_material(&s.objects[dom], m);
    char vdbp[600];
    snprintf(vdbp, sizeof vdbp, "%s/tests/data/smoke/volume_box.vdb", TLENDER_SOURCE_DIR);
    int fo = scene_add_volume_object(&s, VOL_SOURCE_FILE, vdbp, v3(3, 0, 0), v3(1, 1, 1));
    VolumeData* fv = object_volume(&s, &s.objects[fo]);
    fv->sequence = true;
    fv->frame_offset = 7;
    fv->sequence_mode = VOL_SEQ_REPEAT;
    fv->display_density = 2.5f;
    char err[256] = "";
    View3D view;
    view3d_init(&view);
    const char* path = "test_smoke_v45.tlend";
    bool saved = scene_save_file(&s, &view, path, err, sizeof err);
    scene_init_empty(&l);
    bool loaded = saved && scene_load_file(&l, &view, path, err, sizeof err);
    CHECK(saved && loaded, "salvar e abrir v45 (%s)", err);
    int ld = -1, lf = -1, le = -1;
    for (int i = 0; loaded && i < l.object_count; i++) {
        if (strcmp(l.objects[i].name, s.objects[dom].name) == 0) ld = i;
        if (strcmp(l.objects[i].name, s.objects[fo].name) == 0) lf = i;
        if (strcmp(l.objects[i].name, s.objects[e].name) == 0) le = i;
    }
    const VolumeData* lv = ld >= 0 ? object_volume_c(&l, &l.objects[ld]) : NULL;
    const VolumeData* lfv = lf >= 0 ? object_volume_c(&l, &l.objects[lf]) : NULL;
    char a[4096], b[4096];
    if (lv) smoke_domain_params(&v->smoke, a, sizeof a), smoke_domain_params(&lv->smoke, b, sizeof b);
    CHECK(lv && lv->source == VOL_SOURCE_SIM && strcmp(a, b) == 0, "o domínio volta com os ajustes");
    CHECK(lfv && lfv->source == VOL_SOURCE_FILE && strcmp(lfv->path, fv->path) == 0 && lfv->sequence && lfv->frame_offset == 7 &&
              lfv->sequence_mode == VOL_SEQ_REPEAT && fabsf(lfv->display_density - 2.5f) < 1e-6f,
          "o volume de arquivo volta com a sequência");
    if (le >= 0) smoke_object_params(&s.objects[e].smoke, a, sizeof a), smoke_object_params(&l.objects[le].smoke, b, sizeof b);
    CHECK(le >= 0 && strcmp(a, b) == 0, "o emissor volta com os ajustes (rajadas, colisor)");
    bool attr = false;
    int lmi = ld >= 0 ? object_material(&l.objects[ld], 0) : -1;
    const Material* lm = lmi >= 0 ? &l.materials[lmi] : NULL;
    for (int n = 0; lm && n < lm->tree->node_count; n++)
        attr |= lm->tree->nodes[n].type == NODE_ATTRIBUTE && strcmp(lm->tree->nodes[n].image, "flames") == 0;
    CHECK(attr, "o node Atributo volta com o nome");
    tl_remove_file(path);
    scene_clear(&l);
    // the display bricks of a file: the 32^3 box is 4^3 bricks, the index space of its grid
    fv->sequence = false;
    VolumeDisplay disp;
    bool shown = volume_object_display(&s, fo, &disp);
    CHECK(shown && disp.packed && disp.packed->count == 64 && !disp.sim, "o VDB vira 64 blocos para a vista (%d)",
          shown && disp.packed ? disp.packed->count : -1);
    if (shown) {
        float c[4];
        smoke_packed_cell(disp.packed, 0, 0, c);
        CHECK(fabsf(c[0] - 1.0f) < 1e-3f && c[3] == 0.0f, "densidade 1, sem chama");
        vec3 p = mat4_mul_point(disp.index_to_object, v3(16, 0, 0));
        CHECK(fabsf(p.x - 1.0f) < 1e-5f, "índice -> objeto pelo voxel de 1/16");
    }
    scene_clear(&s);
}

static void test_smoke_io(void) {
    printf("-- fogo e fumaça: importar e exportar OpenVDB, flipbook\n");
    smoke_sim_force_cpu(true);
    static Scene s;
    scene_init_empty(&s);
    char path[600], err[256] = "";
    snprintf(path, sizeof path, "%s/tests/data/smoke/volume_box.vdb", TLENDER_SOURCE_DIR);
    IoImportOptions io;
    IoExportOptions eo;
    io_format_defaults(&g_io_vdb, &io, &eo);
    IoReport rep;
    bool imp = vdb_import_file(&s, path, &io, &rep, err, sizeof err);
    CHECK(imp && s.object_count == 1 && s.objects[0].type == OBJ_VOLUME && volume_object_grids(&s, 0) != NULL,
          "importar o VDB cria um objeto Volume com as grades (%s)", err);
    CHECK(io_format_for_path("fumaca_0001.vdb") == &g_io_vdb, "o .vdb é do formato OpenVDB");
    scene_clear(&s);
    // A fire simulated and exported per frame, read back
    int dom = smoke_test_scene(&s, true);
    (void)dom;
    eo.frame_start = 3, eo.frame_end = 5, eo.frame_step = 1, eo.animation = true, eo.variant = 0;
    bool ex = vdb_export_file(&s, "test_smoke_export.vdb", &eo, &rep, err, sizeof err);
    CHECK(ex && rep.frames == 3 && s.frame_current == 1, "exportar 3 quadros e voltar ao quadro (%s)", err);
    VolumeGridSet set;
    memset(&set, 0, sizeof set);
    bool rd = vdb_read("test_smoke_export_0005.vdb", &set, NULL, 0, err, sizeof err);
    CHECK(rd && volume_set_find(&set, "flame") && volume_set_find(&set, "temperature"), "o quadro 5 volta com chama e temperatura (%s)", err);
    volume_set_free(&set);
    for (int f = 3; f <= 5; f++) {
        char p[64];
        snprintf(p, sizeof p, "test_smoke_export_%04d.vdb", f);
        tl_remove_file(p);
    }
    // Flipbook: 4 frames in 2 x 2 tiles, something drawn
    int cols = 0, w = 0, h = 0;
    uint8_t* img = vdb_flipbook(&s, dom, 5, 20, 5, 64, &cols, &w, &h);
    int lit = 0;
    for (int i = 0; img && i < w * h; i++) lit += img[i * 4 + 3] > 8;
    CHECK(img && cols == 2 && w == 128 && h == 128 && lit > 50, "flipbook 2 x 2 de 64 px com fumaça (%d px)", lit);
    free(img);
    eo.variant = 1;
    eo.frame_start = 5, eo.frame_end = 12;
    ex = vdb_export_file(&s, "test_smoke_flip.vdb", &eo, &rep, err, sizeof err);
    uint8_t* back = NULL;
    int bw = 0, bh = 0;
    char perr[128] = "";
    if (ex) back = png_read_rgba("test_smoke_flip.png", &bw, &bh, perr, sizeof perr);
    bool png = back != NULL;
    CHECK(png && bw == 768 && bh == 768, "o flipbook vira um PNG (%dx%d, %s)", bw, bh, err);
    free(back);
    tl_remove_file("test_smoke_flip.png");
    scene_clear(&s);
    smoke_sim_force_cpu(false);
}
static void test_smoke_all(void) {
    printf("-- fogo e fumaça: solver na CPU\n");
    test_smoke_settings();
    test_smoke_projection();
    test_smoke_plume();
    test_smoke_fire();
    test_smoke_adaptive();
    test_smoke_emitters();
    test_smoke_scene(false);
    test_smoke_render();
    test_smoke_presets();
    test_smoke_file();
    test_smoke_io();
}


// `tlender_tests bench-smoke [res] [frames] [cpu] [adapt]`: a fire in a full res^3 domain (2 m cube, the emitter a
// sphere of fuel at the bottom with noise, adaptive off unless "adapt"), simulated through the scene (what the timeline
// does: the frame's step, the collect, the packed cache) for `frames` frames. Prints the time per frame. The Blender
// side: blender -b --factory-startup --python tools/smoke_bench_blender.py -- <res> <frames>
static int bench_smoke(int argc, char** argv) {
    int res = argc > 2 ? atoi(argv[2]) : 256, frames = argc > 3 ? atoi(argv[3]) : 60;
    bool cpu = false, adapt = false;
    int preset = -1; // an EmberGen-named preset instead of the default fire (its own settings, max_resolution = res)
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "cpu") == 0) cpu = true;
        if (strcmp(argv[i], "adapt") == 0) adapt = true;
        if (smoke_preset_find(argv[i]) >= 0) preset = smoke_preset_find(argv[i]);
    }
    if (res < 16) res = 16;
    if (frames < 2) frames = 2;
    char err[256] = "";
    SmokeGpu* sg = NULL;
    if (!cpu) {
        g_gpu_ok = test_gpu_device(err, sizeof err);
        if (g_gpu_ok) sg = smoke_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err);
        if (!sg) printf("sem GPU (%s): CPU\n", err);
        smoke_gpu_set_default(sg);
    }
    smoke_sim_force_cpu(sg == NULL);
    static Scene s;
    scene_init_empty(&s);
    int dom = scene_add_volume_object(&s, VOL_SOURCE_SIM, NULL, v3(0, 0, 1.0f), v3(2, 2, 2));
    VolumeData* v = object_volume(&s, &s.objects[dom]);
    if (preset >= 0) {
        scene_clear(&s);
        scene_init_empty(&s);
        dom = smoke_preset_apply(&s, preset, v3(0, 0, 0), NULL);
        v = object_volume(&s, &s.objects[dom]);
        v->smoke.max_resolution = res;
        v->smoke.voxel_size = 1e-4f;
        v->smoke.frame_start = 1;
        v->smoke.cache_budget_mb = 1 << 16;
    } else {
    v->smoke.voxel_size = 2.0f / (float)res;
    v->smoke.max_resolution = res;
    v->smoke.adaptive = adapt;
    v->smoke.frame_start = 1;
    v->smoke.frame_end = frames + 1;
    v->smoke.cache_budget_mb = 1 << 16;
    Object* e = scene_new_object(&s, OBJ_EMPTY, "Emitter", v3(0, 0, 0.35f));
    e->scale = v3(0.25f, 0.25f, 0.25f);
    smoke_object_defaults(&e->smoke);
    e->smoke.emit = true;
    e->smoke.shape = SMOKE_SHAPE_SPHERE;
    e->smoke.density = 0.0f;
    e->smoke.fuel = 2.0f;
    e->smoke.noise = 0.5f;
    }
    printf("fogo em %d^3 (%s%s), %d quadros\n", res, sg ? "GPU" : "CPU", adapt ? ", adaptativo" : "", frames);
    smoke_scene_goto(&s, 1);
    double t0 = tl_time_seconds(), worst = 0.0, last = t0;
    for (int f = 2; f <= frames + 1; f++) {
        double ta = tl_time_seconds();
        smoke_scene_goto(&s, f);
        double tb = tl_time_seconds();
        smoke_sim_packed_nowait(&s, dom, NULL); // what the viewport reads every frame (it does not wait for the GPU)
        if (getenv("TLENDER_SMOKE_PROFILE")) fprintf(stderr, "[bench] goto %.2f ms, read %.2f ms\n", (tb - ta) * 1000.0, (tl_time_seconds() - tb) * 1000.0);
        double now = tl_time_seconds();
        if (f > 3 && now - last > worst) worst = now - last;
        last = now;
    }
    // the last frame's result in hand (the GPU runs one frame behind)
    smoke_sim_packed(&s, dom, NULL);
    {
        const SmokePacked* pk = smoke_sim_packed(&s, dom, NULL);
        double sw = 0, sx = 0, sy = 0, sz = 0;
        for (int b = 0; pk && b < pk->count; b++)
            for (int c = 0; c < 512; c++) {
                float v4[4];
                smoke_packed_cell(pk, b, c, v4);
                double w = v4[0] + v4[3];
                sw += w, sx += w * (pk->origin[b * 3] + (c & 7)), sy += w * (pk->origin[b * 3 + 1] + ((c >> 3) & 7)),
                    sz += w * (pk->origin[b * 3 + 2] + (c >> 6));
            }
        if (sw > 0) printf("  centro da fumaça (células): %.1f %.1f %.1f de %d, soma %.1f\n", sx / sw, sy / sw, sz / sw, res, sw);
        VolumeDisplay disp;
        if (sw > 0 && volume_object_display(&s, dom, &disp)) {
            vec3 w = mat4_mul_point(mat4_mul(object_matrix(&s.objects[dom]), disp.index_to_object), v3((float)(sx / sw), (float)(sy / sw), (float)(sz / sw)));
            vec3 lo, hi;
            object_world_bounds(&s, &s.objects[dom], &lo, &hi);
            printf("  no mundo: %.3f %.3f %.3f (domínio x %.2f..%.2f, z %.2f..%.2f)\n", w.x, w.y, w.z, lo.x, hi.x, lo.z, hi.z);
        }
    }
    double total = tl_time_seconds() - t0;
    SimStats st;
    memset(&st, 0, sizeof st);
    smoke_sim_domain_stats(&s, dom, &st);
    printf("  %.2f ms/quadro (%.1f quadros/s), pior %.2f ms, passo medido %.2f ms, memória %.0f MB, %s\n", total * 1000.0 / frames,
           frames / total, worst * 1000.0, st.ms_step, (double)st.memory / (1024.0 * 1024.0), st.info);
    scene_clear(&s);
    smoke_gpu_set_default(NULL);
    if (sg) smoke_gpu_destroy(sg);
    if (g_gpu_ok) gpu_device_destroy(&g_gpu);
    return 0;
}

// `tlender_tests smoke-png <preset> [frame] [spp]`: the preset simulated to `frame` (GPU when there is one) and rendered
// from the front by the path tracer (AgX) into smoke_<preset>.png, to look at the render's fire without the app.
static int smoke_png(int argc, char** argv) {
    const char* id = argc > 2 ? argv[2] : "campfire";
    int frame = argc > 3 ? atoi(argv[3]) : 60, spp = argc > 4 ? atoi(argv[4]) : 64;
    int preset = smoke_preset_find(id);
    if (preset < 0) {
        printf("predefinição desconhecida: %s\n", id);
        return 1;
    }
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    SmokeGpu* sg = g_gpu_ok ? smoke_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err) : NULL;
    smoke_gpu_set_default(sg);
    smoke_sim_force_cpu(sg == NULL);
    static Scene s;
    scene_init_empty(&s);
    int dom = smoke_preset_apply(&s, preset, v3(0, 0, 0), NULL);
    // smoke-png <preset> <frame> <spp> [<domain params> <suffix>]: other settings over the preset's (S9: the same
    // explosion with and without shaping), saved as smoke_<preset>_<suffix>.png
    const char* extra = argc > 5 ? argv[5] : NULL;
    const char* suffix = argc > 6 ? argv[6] : "extra";
    if (extra) smoke_domain_set_params(&object_volume(&s, &s.objects[dom])->smoke, extra);
    vec3 lo, hi;
    object_world_bounds(&s, &s.objects[dom], &lo, &hi);
    vec3 c = v3_scale(v3_add(lo, hi), 0.5f), sz = v3_sub(hi, lo);
    float dist = fmaxf(sz.z, fmaxf(sz.x, sz.y)) * 1.6f;
    int cam = scene_add_camera(&s, v3(c.x, c.y - dist, c.z), v3(1.5707963f, 0.0f, 0.0f));
    for (int f = 1; f <= frame; f++) smoke_scene_goto(&s, f);
    int w = 540, h = 720;
    RenderCamera rc;
    render_camera_from_scene(&s, cam, w, h, &rc);
    double secs = 0.0;
    float* img = g_gpu_ok ? gpu_image(&s, &rc, spp, &secs) : cpu_image(&s, &rc, spp);
    char path[160];
    if (extra) snprintf(path, sizeof path, "smoke_%s_%s.png", id, suffix);
    else snprintf(path, sizeof path, "smoke_%s.png", id);
    if (img) {
        uint8_t* rgba = malloc((size_t)4 * w * h);
        render_tonemap_image(img, w, h, 0.0f, VIEW_AGX, rgba);
        png_write_rgba(path, rgba, w, h);
        free(rgba);
        printf("%s (%s, quadro %d, %d spp, %.2f s)\n", path, g_gpu_ok ? "GPU" : "CPU", frame, spp, secs);
    }
    free(img);
    scene_clear(&s);
    smoke_gpu_set_default(NULL);
    if (sg) smoke_gpu_destroy(sg);
    if (g_gpu_ok) gpu_device_destroy(&g_gpu);
    return img ? 0 : 1;
}
static int test_smoke_main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "bench-smoke") == 0) return bench_smoke(argc, argv);
    if (argc > 1 && strcmp(argv[1], "smoke-png") == 0) return smoke_png(argc, argv);
    char gerr[256] = "";
    g_gpu_ok = test_gpu_device(gerr, sizeof gerr);
    test_smoke_all();
    if (g_gpu_ok) test_smoke_gpu(&g_gpu);
    else printf("  (sem GPU: %s)\n", gerr);
    if (g_gpu_ok) gpu_device_destroy(&g_gpu);
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

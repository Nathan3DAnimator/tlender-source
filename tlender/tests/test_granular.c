// Deformable terrain (tlender_tests granular): the SVD and the constitutive models, the colliders' distance grids, a
// granular column collapsing (runout and final height against Lube et al. 2004) and its angle of repose, the mass
// conserved through waking and settling, determinism (stepped = restored = jumped), the trails mode's depth and rim,
// CPU x GPU, the scene (the modifier, the cache, .tlend v47). bench-granular measures the millions; granular-scene
// writes the creature demo.
#include "granular.h"
#include "granular_internal.h"
#include "mesh_attr.h"
#include "modifier.h"
#include "modifier_types.h"
#include "sim.h"

// A flat terrain of size meters at z = 0 (cell meters), its corner at (-size/2, -size/2)
static GranularDomain* tg_flat(float size, float cell, int material) {
    int n = (int)lroundf(size / cell);
    float* h = calloc((size_t)n * n, sizeof(float));
    GranularDomain* d = gd_create(n, n, cell, v3(-0.5f * (float)n * cell, -0.5f * (float)n * cell, 0.0f), h);
    free(h);
    if (!d) return NULL;
    GranularSettings gs;
    memset(&gs, 0, sizeof gs);
    granular_settings_defaults(&gs, material);
    gs.cell = cell;
    gd_set_settings(d, &gs);
    gd_set_use_gpu(d, false);
    return d;
}

static void test_granular_svd(void) {
    printf("granular: SVD 3x3 e modelos\n");
    uint32_t seed = 12345u;
    float worst = 0.0f, worst_orth = 0.0f;
    for (int k = 0; k < 400; k++) {
        float m[9];
        for (int i = 0; i < 9; i++) {
            seed = seed * 1664525u + 1013904223u;
            m[i] = ((float)(seed >> 8) / 16777216.0f - 0.5f) * 2.0f + (i % 4 == 0 ? 1.0f : 0.0f);
        }
        if (k % 50 == 0) memset(m + 6, 0, sizeof(float) * 3); // rank deficient
        GMat3 f = gm3(v3(m[0], m[1], m[2]), v3(m[3], m[4], m[5]), v3(m[6], m[7], m[8]));
        GSvd d = gk_svd(f);
        GMat3 us = gm3(v3_mul(d.u.r0, d.sig), v3_mul(d.u.r1, d.sig), v3_mul(d.u.r2, d.sig));
        GMat3 r = gm3_mul(us, gm3_transpose(d.v));
        float e = 0.0f;
        e = fmaxf(e, v3_len(v3_sub(r.r0, f.r0)));
        e = fmaxf(e, v3_len(v3_sub(r.r1, f.r1)));
        e = fmaxf(e, v3_len(v3_sub(r.r2, f.r2)));
        worst = fmaxf(worst, e);
        GMat3 uu = gm3_mul(gm3_transpose(d.u), d.u), vv = gm3_mul(gm3_transpose(d.v), d.v);
        GMat3 id = gm3_identity();
        float o = fmaxf(v3_len(v3_sub(uu.r0, id.r0)), fmaxf(v3_len(v3_sub(uu.r1, id.r1)), v3_len(v3_sub(uu.r2, id.r2))));
        o = fmaxf(o, fmaxf(v3_len(v3_sub(vv.r0, id.r0)), fmaxf(v3_len(v3_sub(vv.r1, id.r1)), v3_len(v3_sub(vv.r2, id.r2)))));
        worst_orth = fmaxf(worst_orth, o);
        bool sorted = fabsf(d.sig.x) >= fabsf(d.sig.y) - 1e-5f && fabsf(d.sig.y) >= fabsf(d.sig.z) - 1e-5f;
        if (!sorted || gm3_det(d.u) < 0.99f || gm3_det(d.v) < 0.99f) {
            CHECK(false, "SVD %d: valores ordenados e U, V rotações (det %.3f %.3f)", k, gm3_det(d.u), gm3_det(d.v));
            break;
        }
    }
    CHECK(worst < 2e-5f, "U diag(sig) V^T reconstrói F (erro máximo %.2e)", worst);
    CHECK(worst_orth < 2e-5f, "U e V ortogonais (erro máximo %.2e)", worst_orth);
    // Drucker-Prager: a pure shear far outside the cone is projected onto it; hydrostatic stretch goes to the tip
    GranularSettings gs;
    memset(&gs, 0, sizeof gs);
    granular_settings_defaults(&gs, GRAN_SAND);
    GranularModel gm;
    granular_model(&gs, &gm);
    GKMat km = { gm.model, gm.mu, gm.lambda, gm.alpha, gm.cohesion, gm.theta_c, gm.theta_s, gm.xi, gm.yield_stress, gm.viscosity };
    GKPlastic r = gk_plasticity(km, gm3_diag(v3(1.05f, 1.05f, 1.05f)), 0.0f, 1e-3f);
    CHECK(fabsf(r.tau_d.x) < 1e-3f && fabsf(r.tau_d.z) < 1e-3f, "areia esticada por igual: sem tensão (%.3g)", r.tau_d.x);
    GKPlastic r2 = gk_plasticity(km, gm3_diag(v3(1.2f, 0.98f, 0.8f)), 1.0f, 1e-3f);
    vec3 e = v3(logf(1.2f), logf(0.98f), logf(0.8f));
    vec3 e2 = v3(logf(fabsf(r2.f.r0.x)), logf(fabsf(r2.f.r1.y)), logf(fabsf(r2.f.r2.z)));
    float tr2 = e2.x + e2.y + e2.z;
    vec3 dev2 = v3_sub(e2, v3(tr2 / 3, tr2 / 3, tr2 / 3));
    float yieldv = v3_len(dev2) + (3 * gm.lambda + 2 * gm.mu) / (2 * gm.mu) * tr2 * gm.alpha;
    CHECK(fabsf(r2.plastic - 1.0f) < 1e-4f && fabsf(yieldv) < 1e-4f && fabsf(tr2 - (e.x + e.y + e.z)) < 1e-5f,
          "cisalhamento projetado no cone (resíduo %.2e), volume mantido (Jp %.5f)", yieldv, r2.plastic);
    GKPlastic r2b = gk_plasticity(km, gm3_diag(v3(1.05f, 1.05f, 1.05f)), 1.0f, 1e-3f);
    CHECK(fabsf(r2b.plastic - 1.05f * 1.05f * 1.05f) < 1e-4f, "areia que se abre: o volume ganho vai para Jp (%.4f)", r2b.plastic);
    // snow: singular values clamped, the rest goes to Jp
    granular_settings_defaults(&gs, GRAN_SNOW);
    granular_model(&gs, &gm);
    GKMat ks = { gm.model, gm.mu, gm.lambda, gm.alpha, gm.cohesion, gm.theta_c, gm.theta_s, gm.xi, gm.yield_stress, gm.viscosity };
    GKPlastic r3 = gk_plasticity(ks, gm3_diag(v3(0.8f, 1.0f, 1.0f)), 1.0f, 1e-3f);
    CHECK(fabsf(r3.f.r0.x - (1.0f - gm.theta_c)) < 1e-5f && fabsf(r3.plastic - 0.8f / (1.0f - gm.theta_c)) < 1e-4f,
          "neve: compressão além de theta_c vai para Jp (%.4f)", r3.plastic);
    // mud: below the yield nothing flows; above, the deviatoric strain relaxes toward the yield surface
    granular_settings_defaults(&gs, GRAN_MUD);
    granular_model(&gs, &gm);
    GKMat km2 = { gm.model, gm.mu, gm.lambda, gm.alpha, gm.cohesion, gm.theta_c, gm.theta_s, gm.xi, gm.yield_stress, gm.viscosity };
    float small = 0.2f * gm.yield_stress / gm.mu;
    GKPlastic r4 = gk_plasticity(km2, gm3_diag(v3(expf(small), expf(-small), 1.0f)), 1.0f, 1e-3f);
    CHECK(fabsf(r4.f.r0.x - expf(small)) < 1e-5f, "lama abaixo da tensão de escoamento: elástica");
    GKPlastic r5 = gk_plasticity(km2, gm3_diag(v3(1.1f, 1.0f / 1.1f, 1.0f)), 1.0f, 1e-3f);
    CHECK(r5.f.r0.x < 1.099f && fabsf(r5.plastic - 1.0f) < 1e-4f, "lama acima: escoa sem mudar o volume (viscoplástica)");
}

// A UV sphere triangle mesh (radius r at c)
static int tg_sphere(vec3 c, float r, int seg, int rings, vec3** pos, uint32_t** tris) {
    int nv = 2 + (rings - 1) * seg, nt = 2 * seg * (rings - 1);
    *pos = malloc(sizeof(vec3) * (size_t)nv);
    *tris = malloc(sizeof(uint32_t) * 3 * (size_t)nt);
    (*pos)[0] = v3(c.x, c.y, c.z + r);
    (*pos)[1] = v3(c.x, c.y, c.z - r);
    for (int i = 1; i < rings; i++)
        for (int j = 0; j < seg; j++) {
            float th = TL_PI * (float)i / (float)rings, ph = 2.0f * TL_PI * (float)j / (float)seg;
            (*pos)[2 + (i - 1) * seg + j] = v3(c.x + r * sinf(th) * cosf(ph), c.y + r * sinf(th) * sinf(ph), c.z + r * cosf(th));
        }
    int t = 0;
    uint32_t* T = *tris;
    for (int j = 0; j < seg; j++) {
        int a = 2 + j, b = 2 + (j + 1) % seg;
        T[t++] = 0, T[t++] = (uint32_t)a, T[t++] = (uint32_t)b;
        int base = 2 + (rings - 2) * seg;
        T[t++] = 1, T[t++] = (uint32_t)(base + (j + 1) % seg), T[t++] = (uint32_t)(base + j);
    }
    for (int i = 1; i < rings - 1; i++)
        for (int j = 0; j < seg; j++) {
            uint32_t a = (uint32_t)(2 + (i - 1) * seg + j), b = (uint32_t)(2 + (i - 1) * seg + (j + 1) % seg);
            uint32_t cc = (uint32_t)(2 + i * seg + j), dd = (uint32_t)(2 + i * seg + (j + 1) % seg);
            T[t++] = a, T[t++] = cc, T[t++] = b;
            T[t++] = b, T[t++] = cc, T[t++] = dd;
        }
    return nt;
}

static void test_granular_collider(void) {
    printf("granular: colisores como grades de distância\n");
    vec3* pos;
    uint32_t* tris;
    int nt = tg_sphere(v3(0, 0, 0), 0.3f, 48, 24, &pos, &tris);
    int nv = 2 + 23 * 48;
    GranularCollider c;
    memset(&c, 0, sizeof c);
    bool ok = granular_collider_build(&c, pos, NULL, nv, tris, nt, 0.02f, 3);
    CHECK(ok, "grade da esfera feita");
    if (ok) {
        float worst = 0.0f;
        int n = 0;
        for (float x = -0.45f; x <= 0.45f; x += 0.037f)
            for (float z = -0.45f; z <= 0.45f; z += 0.041f) {
                vec3 p = v3(x, 0.013f, z);
                float d = granular_collider_sample(&c, p), ex = v3_len(p) - 0.3f;
                if (fabsf(ex) > 0.05f) {
                    if ((d < 0) != (ex < 0)) worst = fmaxf(worst, 1.0f); // the sign must be right far away too
                    continue;
                }
                worst = fmaxf(worst, fabsf(d - ex));
                n++;
            }
        CHECK(n > 50 && worst < 0.006f, "distância perto da superfície (erro máximo %.4f m, %d amostras)", worst, n);
        CHECK(granular_collider_sample(&c, v3(0, 0, 0)) < -0.2f && granular_collider_sample(&c, v3(0.43f, 0.1f, 0)) > 0.1f,
              "dentro negativo, fora positivo (centro %.3f)", granular_collider_sample(&c, v3(0, 0, 0)));
    }
    granular_collider_free(&c);
    free(pos);
    free(tris);
}

// The terrain's radius around (0, 0) where it rose more than `eps`, and its highest point
static void tg_pile(GranularDomain* d, float eps, float* radius, float* top) {
    *radius = 0.0f;
    *top = 0.0f;
    const float* h = gd_heights(d);
    for (int j = 0; j < d->ny; j++)
        for (int i = 0; i < d->nx; i++) {
            float x = d->origin.x + ((float)i + 0.5f) * d->cell, y = d->origin.y + ((float)j + 0.5f) * d->cell;
            float dh = h[j * d->nx + i] - d->rest[j * d->nx + i];
            if (dh > *top) *top = dh;
            if (dh > eps) *radius = fmaxf(*radius, sqrtf(x * x + y * y));
        }
}

// The mean slope of the pile's flank: the radii where it crosses 25% and 75% of its height (azimuthal average)
static float tg_flank_angle(GranularDomain* d, float top) {
    const float* h = gd_heights(d);
    float r25 = 0, r75 = 0;
    int n = 0;
    for (int a = 0; a < 16; a++) {
        float ang = 2.0f * TL_PI * (float)a / 16.0f, ca = cosf(ang), sa = sinf(ang);
        float ra = -1, rb = -1;
        for (float r = 0.0f; r < 0.6f * (float)d->nx * d->cell; r += 0.25f * d->cell) {
            float z = gd_height_at(d, r * ca, r * sa) - d->rest[0];
            if (rb < 0 && z < 0.75f * top) rb = r;
            if (ra < 0 && z < 0.25f * top) {
                ra = r;
                break;
            }
        }
        (void)h;
        if (ra > 0 && rb >= 0 && ra > rb) {
            r25 += ra;
            r75 += rb;
            n++;
        }
    }
    if (!n) return 0.0f;
    return TL_RAD2DEG(atanf(0.5f * top / ((r25 - r75) / (float)n)));
}

// Axisymmetric collapse of a sand column (Lube et al. 2004, J. Fluid Mech. 508: runout (Rinf - R0) / R0 = 1.24 a and
// final height Hinf / R0 = 0.88 a^(1/6) for 0.74 < a < 1.7; a = H0 / R0)
static void test_granular_collapse(bool verbose) {
    printf("granular: coluna de areia desabando (Lube 2004) e ângulo de repouso\n");
    GranularDomain* d = tg_flat(1.2f, 0.02f, GRAN_SAND);
    if (!d) {
        CHECK(false, "domínio");
        return;
    }
    float r0 = 0.12f, h0 = 0.12f;
    int n = gd_spawn_cylinder(d, 0.0f, 0.0f, r0, 0.0f, h0);
    double v0 = gd_total_volume(d);
    double t0 = tl_time_seconds();
    GranularStepStats st;
    int frames = 0;
    for (; frames < 72; frames++) {
        gd_step_frame(d, 1.0f / 24.0f, &st);
        if (verbose && frames % 6 == 0) {
            const float* p = gd_particles(d);
            float rmax = 0, zmax = 0, vmax = 0;
            for (int i = 0; i < gd_particle_count(d); i++) {
                const float* q = p + (size_t)i * GKP_FLOATS;
                rmax = fmaxf(rmax, sqrtf(q[0] * q[0] + q[1] * q[1]));
                zmax = fmaxf(zmax, q[2]);
                vmax = fmaxf(vmax, sqrtf(q[4] * q[4] + q[5] * q[5] + q[6] * q[6]));
            }
            float rr, tt;
            tg_pile(d, 0.25f * d->hp, &rr, &tt);
            printf("    quadro %d: %d partículas, %d tiles, %d subpassos, %.1f ms; r %.3f z %.3f v %.3f; pilha r %.3f h %.3f\n",
                   frames, st.particles, st.tiles_active, st.substeps, st.ms_total, rmax, zmax, vmax, rr, tt);
        }
        if (st.particles == 0) break;
    }
    double secs = tl_time_seconds() - t0;
    int left = gd_particle_count(d);
    gd_settle_all(d);
    double v1 = gd_total_volume(d);
    float radius, top;
    tg_pile(d, 0.25f * d->hp, &radius, &top);
    float a = h0 / r0, run = (radius - r0) / r0, hinf = top / r0;
    float angle = tg_flank_angle(d, top);
    printf("    %d partículas, %d quadros em %.2f s (assentadas sozinhas: %s); avanço %.2f (Lube 1,24), altura %.2f (Lube %.2f), "
           "flanco %.1f°\n",
           n, frames, secs, left == 0 ? "sim" : "não", run, hinf, 0.88f * powf(a, 1.0f / 6.0f), angle);
    CHECK(fabsf(run - 1.24f * a) < 0.4f * 1.24f * a, "avanço relativo %.2f perto do de Lube (1,24)", run);
    CHECK(fabsf(hinf - 0.88f) < 0.25f, "altura final relativa %.2f perto da de Lube (0,88)", hinf);
    CHECK(angle > 22.0f && angle < 40.0f, "ângulo do flanco %.1f° (repouso da areia seca, atrito 33°)", angle);
    CHECK(fabs(v1 - v0) < 1e-4 * v0 + 1e-7, "massa conservada (%.6f -> %.6f m³)", v0, v1);
    gd_free(d);
}

static void test_granular_determinism(void) {
    printf("granular: determinismo (seguido = restaurado = refeito)\n");
    GranularDomain* a = tg_flat(0.6f, 0.02f, GRAN_SAND_WET);
    GranularDomain* b = tg_flat(0.6f, 0.02f, GRAN_SAND_WET);
    if (!a || !b) {
        CHECK(false, "domínios");
        gd_free(a);
        gd_free(b);
        return;
    }
    gd_spawn_box(a, v3(-0.08f, -0.08f, 0.0f), v3(0.08f, 0.08f, 0.16f));
    gd_spawn_box(b, v3(-0.08f, -0.08f, 0.0f), v3(0.08f, 0.08f, 0.16f));
    for (int f = 0; f < 6; f++) gd_step_frame(a, 1.0f / 24.0f, NULL);
    size_t bytes = 0;
    void* pack = gd_pack(a, &bytes);
    for (int f = 0; f < 6; f++) gd_step_frame(a, 1.0f / 24.0f, NULL);
    uint64_t ha = gd_hash(a);
    for (int f = 0; f < 12; f++) gd_step_frame(b, 1.0f / 24.0f, NULL);
    CHECK(gd_hash(b) == ha, "duas simulações iguais dão o mesmo estado");
    GranularDomain* c = tg_flat(0.6f, 0.02f, GRAN_SAND_WET);
    bool ok = c && pack && gd_unpack(c, pack, bytes);
    CHECK(ok, "estado empacotado volta");
    if (ok) {
        for (int f = 0; f < 6; f++) gd_step_frame(c, 1.0f / 24.0f, NULL);
        CHECK(gd_hash(c) == ha, "do estado do quadro 6 ao 12 dá o mesmo que seguido");
    }
    GranularDomain* cp = gd_copy(a);
    CHECK(cp && gd_hash(cp) == ha, "cópia igual");
    gd_free(cp);
    free(pack);
    gd_free(a);
    gd_free(b);
    gd_free(c);
}

// A sphere pressed into the terrain in the trails mode: the depth reaches its bottom, a rim rises around it, the volume
// stays (no compaction) and springs back with the elasticity
static void test_granular_trails(void) {
    printf("granular: rastros (profundidade, borda, elasticidade)\n");
    GranularDomain* d = tg_flat(1.0f, 0.02f, GRAN_SAND);
    if (!d) return;
    GranularSettings gs = d->gs;
    gs.mode = GRAN_MODE_TRAILS;
    gs.compaction = 0.0f;
    gs.elasticity = 0.0f;
    gd_set_settings(d, &gs);
    double v0 = gd_total_volume(d);
    vec3* pos;
    uint32_t* tris;
    int nt = tg_sphere(v3(0, 0, 0), 0.1f, 32, 16, &pos, &tris);
    GranularCollider c;
    memset(&c, 0, sizeof c);
    granular_collider_build(&c, pos, NULL, 2 + 15 * 32, tris, nt, 0.01f, 3);
    c.friction = 0.5f;
    // lowered from 5 cm above the surface until its bottom is 5 cm deep, in 5 frames
    float depth = 0.05f;
    for (int f = 0; f <= 5; f++) {
        float z0 = 0.15f - 0.1f * (float)(f > 0 ? f - 1 : 0) / 5.0f, z1 = 0.15f - 0.1f * (float)f / 5.0f;
        c.world0 = mat4_translate(v3(0, 0, z0));
        c.world1 = mat4_translate(v3(0, 0, z1));
        const GranularCollider* cs[1] = { &c };
        gd_set_colliders(d, cs, 1);
        gd_step_frame(d, 1.0f / 24.0f, NULL);
    }
    float center = gd_height_at(d, 0.0f, 0.0f), rim = -1.0f;
    for (float r = 0.0f; r < 0.3f; r += 0.005f) rim = fmaxf(rim, gd_height_at(d, r, 0.0f));
    double v1 = gd_total_volume(d);
    CHECK(fabsf(center - (-depth)) < 0.01f, "centro afundou até o fundo da esfera (%.3f m; esperado %.3f)", center, -depth);
    CHECK(rim > 0.005f, "borda subiu ao redor (%.3f m)", rim);
    CHECK(fabs(v1 - v0) < 1e-6 * fabs(v0) + 1e-6, "volume mantido sem compactação (%.6f -> %.6f)", v0, v1);
    // elasticity: pressed again elsewhere with spring back, released: the hole rises a share of its depth
    gs.elasticity = 0.4f;
    gd_set_settings(d, &gs);
    c.world0 = c.world1 = mat4_translate(v3(0.25f, 0.25f, -depth + 0.1f - 0.1f));
    const GranularCollider* cs[1] = { &c };
    gd_set_colliders(d, cs, 1);
    gd_step_frame(d, 1.0f / 24.0f, NULL);
    float pressed = gd_height_at(d, 0.25f, 0.25f);
    gd_set_colliders(d, NULL, 0);
    for (int f = 0; f < 20; f++) gd_step_frame(d, 1.0f / 24.0f, NULL);
    float back = gd_height_at(d, 0.25f, 0.25f);
    CHECK(back > pressed + 0.25f * depth, "volta pela elasticidade (%.3f -> %.3f)", pressed, back);
    granular_collider_free(&c);
    free(pos);
    free(tris);
    gd_free(d);
}

// The same column on the CPU and on the GPU: the same particles kept, the same surface within a grain, and the GPU
// alone deterministic (two runs, one restored halfway)
static bool tg_plate_force(bool gpu, int frames, vec3* force, vec3* torque, double* weight);

static void test_granular_gpu(GpuDevice* dev) {
    printf("granular: GPU × CPU\n");
    char err[160] = "";
    bool ok = granular_gpu_attach(dev->gpu, dev->device, dev->queue, dev->family, err, sizeof err);
    CHECK(ok, "solver na GPU (%s)", ok ? "ok" : err);
    if (!ok) return;
    GranularDomain* c = tg_flat(0.8f, 0.02f, GRAN_SAND);
    GranularDomain* g = tg_flat(0.8f, 0.02f, GRAN_SAND);
    GranularDomain* g2 = tg_flat(0.8f, 0.02f, GRAN_SAND);
    if (!c || !g || !g2) {
        CHECK(false, "domínios");
        gd_free(c), gd_free(g), gd_free(g2);
        granular_gpu_detach();
        return;
    }
    gd_set_use_gpu(g, true);
    gd_set_use_gpu(g2, true);
    gd_spawn_cylinder(c, 0, 0, 0.1f, 0.0f, 0.12f);
    gd_spawn_cylinder(g, 0, 0, 0.1f, 0.0f, 0.12f);
    gd_spawn_cylinder(g2, 0, 0, 0.1f, 0.0f, 0.12f);
    GranularStepStats sc, sg;
    double tc = 0, tg = 0;
    for (int f = 0; f < 6; f++) {
        gd_step_frame(c, 1.0f / 24.0f, &sc);
        gd_step_frame(g, 1.0f / 24.0f, &sg);
        tc += sc.ms_total;
        tg += sg.ms_total;
    }
    CHECK(sg.gpu, "os passos rodaram na GPU");
    float hmax = 0.0f;
    for (int k = 0; k < c->nx * c->ny; k++) hmax = fmaxf(hmax, fabsf(gd_heights(c)[k] - gd_heights(g)[k]));
    // centroid of the particles
    vec3 cc = v3(0, 0, 0), cg = v3(0, 0, 0);
    int nc = gd_particle_count(c), ng = gd_particle_count(g);
    for (int i = 0; i < nc; i++) cc = v3_add(cc, gd_particle_pos(c, i));
    for (int i = 0; i < ng; i++) cg = v3_add(cg, gd_particle_pos(g, i));
    if (nc) cc = v3_scale(cc, 1.0f / (float)nc);
    if (ng) cg = v3_scale(cg, 1.0f / (float)ng);
    printf("    6 quadros: CPU %.1f ms, GPU %.1f ms; altura difere até %.4f m; centróide %.2e m\n", tc, tg, hmax, v3_len(v3_sub(cc, cg)));
    CHECK(nc == ng, "mesmo número de partículas (%d × %d)", nc, ng);
    CHECK(hmax < 2.0f * c->hp, "superfície igual a menos de dois grãos (%.4f m)", hmax);
    CHECK(v3_len(v3_sub(cc, cg)) < 1e-3f, "centróide igual (%.2e m)", v3_len(v3_sub(cc, cg)));
    // GPU determinism: g2 runs 3 frames, is packed and restored into a fresh domain, which runs 3 more
    for (int f = 0; f < 3; f++) gd_step_frame(g2, 1.0f / 24.0f, NULL);
    size_t bytes = 0;
    void* pk = gd_pack(g2, &bytes);
    GranularDomain* g3 = tg_flat(0.8f, 0.02f, GRAN_SAND);
    gd_set_use_gpu(g3, true);
    bool un = g3 && pk && gd_unpack(g3, pk, bytes);
    for (int f = 0; f < 3 && un; f++) gd_step_frame(g3, 1.0f / 24.0f, NULL);
    CHECK(un && gd_hash(g3) == gd_hash(g), "GPU determinística: refeito do quadro 3 = seguido");
    // the two-way coupling's force: the same integer sums on the GPU
    vec3 fc, tcq, fg, tgq;
    double wc, wg;
    bool okc = tg_plate_force(false, 12, &fc, &tcq, &wc), okg = tg_plate_force(true, 12, &fg, &tgq, &wg);
    printf("    força na placa: CPU %.2f N, GPU %.2f N\n", fc.z, fg.z);
    CHECK(okc && okg && fabsf(fc.z - fg.z) < 0.02f * fabsf(fc.z) + 0.5f, "força da mão dupla igual na GPU (%.2f × %.2f N)", fc.z, fg.z);
    free(pk);
    gd_free(g3);
    gd_free(c);
    gd_free(g);
    gd_free(g2);
    granular_gpu_detach();
}

static void tg_play(Scene* s, int frame) {
    s->frame_current = frame;
    anim_evaluate_scene(s, (float)frame);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

static float* tg_heights_copy(Scene* s, int terrain) {
    int nx = 0, ny = 0;
    const float* h = granular_shown_heights(s, terrain, &nx, &ny);
    if (!h) return NULL;
    float* c = malloc(sizeof(float) * (size_t)nx * ny);
    if (c) memcpy(c, h, sizeof(float) * (size_t)nx * ny);
    return c;
}

static bool tg_heights_equal(Scene* s, int terrain, const float* ref) {
    int nx = 0, ny = 0;
    const float* h = granular_shown_heights(s, terrain, &nx, &ny);
    return h && ref && memcmp(h, ref, sizeof(float) * (size_t)nx * ny) == 0;
}

// The scene: a terrain plane with the modifier, a ball with Collision falling into it; played, the cache, jumps,
// determinism after a reset, the bake, the terrain mesh deformed and the .tlend
static void test_granular_scene(void) {
    printf("granular: cena (modificador, cache, pulos, bake, .tlend v47)\n");
    static Scene s;
    scene_init_empty(&s);
    s.fps = 24.0f;
    s.frame_start = 1;
    s.frame_end = 30;
    int terrain = granular_add_terrain_plane(&s, v3(0, 0, 0), 1.2f, 24, GRAN_SAND);
    GranularSettings* gs = granular_terrain_settings(&s, terrain);
    CHECK(terrain >= 0 && gs, "plano com o modificador Terreno deformável");
    if (!gs) return;
    gs->cell = 0.06f;
    gs->depth = 0.15f;
    gs->frame_end = 30;
    CHECK(sim_type_find("GRANULAR") && sim_type_find("GRANULAR")->count(&s) == 1, "simulação registrada, uma instância");
    int ball = scene_add_uv_sphere(&s, 24, 12, 0.12f, v3(0, 0, 0.5f));
    mods_add(&s, ball, MOD_COLLISION);
    s.objects[ball].loc = v3(0, 0, 0.5f);
    anim_key_object(&s, ball, 1.0f, KEY_LOC, 0, 0);
    s.objects[ball].loc = v3(0, 0, 0.04f);
    anim_key_object(&s, ball, 12.0f, KEY_LOC, 0, 0);
    float *h10 = NULL, *h20 = NULL;
    for (int f = 1; f <= 20; f++) {
        tg_play(&s, f);
        if (f == 10) h10 = tg_heights_copy(&s, terrain);
        if (f == 20) h20 = tg_heights_copy(&s, terrain);
    }
    // the terrain mesh, deformed
    const Mesh* tm = object_eval_mesh(&s, &s.objects[terrain]);
    float zmin = 1e9f;
    for (uint32_t v = 0; tm && v < tm->vert_count; v++) zmin = fminf(zmin, tm->co[v].z);
    CHECK(tm && tm != &s.meshes[s.objects[terrain].mesh] && zmin < -0.03f, "a malha do terreno afundou sob a bola (%.3f m)", zmin);
    // the named point attributes the shaders read (mesh_attr.h)
    {
        const Mesh* base = &s.meshes[s.objects[terrain].mesh];
        const Mesh* own = NULL;
        const MeshAttr* wa = tm ? mesh_attr_pick(tm, base, "wetness", &own) : NULL;
        const MeshAttr* da = tm ? mesh_attr_pick(tm, base, "disturbance", &own) : NULL;
        const MeshAttr* pa = tm ? mesh_attr_pick(tm, base, "depth", &own) : NULL;
        const MeshAttr* aa = tm ? mesh_attr_pick(tm, base, "age", &own) : NULL;
        bool all = wa && da && pa && aa && pa->domain == MESH_ATTR_POINT && pa->count == tm->vert_count;
        CHECK(all, "atributos wetness, disturbance, depth e age por vértice na malha do terreno");
        if (all) {
            float derr = 0.0f, deepest = -1.0f, dis_deep = 0.0f, age_deep = 0.0f, wmax = 0.0f;
            uint32_t corner = 0;
            for (uint32_t v = 0; v < tm->vert_count; v++) {
                derr = fmaxf(derr, fabsf(pa->data[v] + tm->co[v].z)); // the plane rests at z = 0
                if (pa->data[v] > deepest) deepest = pa->data[v], dis_deep = da->data[v], age_deep = aa->data[v];
                wmax = fmaxf(wmax, fabsf(wa->data[v] - gs->wetness));
                if (tm->co[v].x + tm->co[v].y < tm->co[corner].x + tm->co[corner].y) corner = v;
            }
            printf("    atributos: mais fundo %.3f m (perturbação %.2f, idade %.3f s); canto: %.3f m, %.2f, %.0f\n", deepest,
                   dis_deep, age_deep, pa->data[corner], da->data[corner], aa->data[corner]);
            CHECK(derr < 1e-4f, "depth = o quanto a superfície desceu (erro %.2e m)", derr);
            CHECK(deepest > 0.03f && dis_deep > 0.3f && age_deep > 0.0f && age_deep < 0.5f, "sob a bola: fundo, mexido e tocado há pouco");
            CHECK(fabsf(pa->data[corner]) < 1e-3f && da->data[corner] < 0.05f && aa->data[corner] > 1e5f,
                  "no canto: intacto e nunca tocado");
            CHECK(wmax < 0.01f, "wetness = a umidade do material (%.3f)", wmax);
        }
    }
    uint8_t st[32];
    const SimType* t = sim_type_find("GRANULAR");
    t->frame_states(&s, 0, 1, 20, st);
    bool cached = true;
    for (int k = 0; k < 20; k++) cached &= st[k] == SIM_FRAME_CACHED;
    CHECK(cached, "quadros 1 a 20 no cache");
    tg_play(&s, 10);
    CHECK(tg_heights_equal(&s, terrain, h10), "voltar ao quadro 10 mostra o do cache");
    sim_catch_up(&s, 26);
    tg_play(&s, 26);
    t->frame_states(&s, 0, 21, 6, st);
    bool between = true;
    for (int k = 0; k < 6; k++) between &= st[k] == SIM_FRAME_CACHED;
    CHECK(between, "pulo para o 26 simula os quadros do meio (21 a 26 no cache)");
    granular_reset(&s, -1);
    for (int f = 1; f <= 20; f++) tg_play(&s, f);
    CHECK(tg_heights_equal(&s, terrain, h20), "depois de limpar o cache, o quadro 20 sai igual (determinístico)");
    char err[256] = "";
    bool baked = granular_bake(&s, terrain, 0, err, sizeof err);
    CHECK(baked, "bake na memória (%s)", err);
    t->frame_states(&s, 0, 1, 30, st);
    CHECK(st[0] == SIM_FRAME_BAKED && st[29] == SIM_FRAME_BAKED, "quadros do bake marcados");
    tg_play(&s, 10);
    CHECK(tg_heights_equal(&s, terrain, h10), "o bake mostra o mesmo quadro 10");
    granular_free_bake(&s, terrain);
    t->frame_states(&s, 0, 1, 1, st);
    CHECK(st[0] != SIM_FRAME_BAKED, "bake liberado");
    // .tlend: the modifier with its settings
    gs = granular_terrain_settings(&s, terrain);
    gs->material = GRAN_MUD;
    gs->wetness = 0.7f;
    char path[512];
    snprintf(path, sizeof path, "granular_scene_test.tlend");
    View3D v;
    view3d_init(&v);
    bool saved = scene_save_file(&s, &v, path, err, sizeof err);
    static Scene l;
    bool loaded = saved && scene_load_file(&l, &v, path, err, sizeof err);
    CHECK(saved && loaded, "gravado e aberto (%s)", err);
    if (loaded) {
        int lt = -1;
        for (int i = 0; i < l.object_count; i++)
            if (granular_terrain_settings(&l, i)) lt = i;
        GranularSettings* lg = lt >= 0 ? granular_terrain_settings(&l, lt) : NULL;
        CHECK(lg && lg->material == GRAN_MUD && fabsf(lg->wetness - 0.7f) < 1e-6f && fabsf(lg->cell - 0.06f) < 1e-6f &&
                  lg->uid == gs->uid,
              "o modificador volta com os ajustes");
        scene_clear(&l);
    }
    remove(path);
    free(h10);
    free(h20);
    scene_clear(&s);
}

// Mass through waking, pushing and settling: a ball pressed into the sand (in particles) and then everything settled
// gives back the same volume (the grains that moved became height elsewhere)
static void test_granular_mass(void) {
    printf("granular: massa conservada (despertar, empurrar, assentar)\n");
    GranularDomain* d = tg_flat(1.0f, 0.04f, GRAN_SAND);
    if (!d) return;
    double v0 = gd_total_volume(d);
    vec3* pos;
    uint32_t* tris;
    int nt = tg_sphere(v3(0, 0, 0), 0.12f, 32, 16, &pos, &tris);
    GranularCollider c;
    memset(&c, 0, sizeof c);
    granular_collider_build(&c, pos, NULL, 2 + 15 * 32, tris, nt, 0.02f, 3);
    c.friction = 0.4f;
    c.thickness = 0.01f;
    const GranularCollider* cs[1] = { &c };
    int woke = 0, maxp = 0;
    for (int f = 0; f < 24; f++) {
        float z0 = 0.3f - 0.22f * fminf((float)(f > 0 ? f - 1 : 0) / 6.0f, 1.0f), z1 = 0.3f - 0.22f * fminf((float)f / 6.0f, 1.0f);
        c.world0 = mat4_translate(v3(0, 0, z0));
        c.world1 = mat4_translate(v3(0, 0, z1));
        gd_set_colliders(d, cs, 1);
        GranularStepStats st;
        gd_step_frame(d, 1.0f / 24.0f, &st);
        woke += st.woke;
        if (getenv("TG_TRACE")) printf("      f%d: p %d woke %d settled %d removed %d spawned %d tiles %d h0 %.4f\n", f, st.particles, st.woke, st.settled, st.removed, st.spawned, st.tiles_active, gd_height_at(d, 0, 0));
        if (st.particles > maxp) maxp = st.particles;
    }
    float under = gd_height_at(d, 0.0f, 0.0f);
    if (getenv("TG_TRACE")) {
        float zl = 1e9f, zh = -1e9f;
        int n = 0;
        for (int i = 0; i < gd_particle_count(d); i++) {
            vec3 p = gd_particle_pos(d, i);
            if (p.x * p.x + p.y * p.y < 0.03f * 0.03f) {
                zl = fminf(zl, p.z), zh = fmaxf(zh, p.z);
                n++;
            }
        }
        printf("      centro: %d partículas, z %.3f..%.3f; sdf no fundo %.3f\n", n, zl, zh,
               granular_collider_sample(&c, mat4_mul_point(mat4_translate(v3(0, 0, -0.08f)), v3(0, 0, 0.0f))));
    }
    gd_settle_all(d);
    double v1 = gd_total_volume(d);
    printf("    %d tiles acordaram, até %d partículas; sob a bola %.3f m; volume %.6f -> %.6f m³\n", woke, maxp, under, v0, v1);
    CHECK(woke > 0 && maxp > 1000, "a bola acordou o terreno em partículas");
    CHECK(under < -0.02f, "a areia afundou sob a bola (%.3f m)", under);
    CHECK(fabs(v1 - v0) < 1e-4 * v0, "volume igual depois de assentar (%.2e relativo)", fabs(v1 - v0) / v0);
    granular_collider_free(&c);
    free(pos);
    free(tris);
    gd_free(d);
}

// Two-way coupling: a layer of sand resting on a fixed plate (a dynamic body held in place) as wide as the terrain
// pushes it down with its weight. Mean force over frames 16..23 (N); torque about the plate's center.
static bool tg_plate_force(bool gpu, int frames, vec3* force, vec3* torque, double* weight) {
    GranularDomain* d = tg_flat(1.0f, 0.04f, GRAN_SAND);
    if (!d) return false;
    gd_set_use_gpu(d, gpu);
    vec3 bp[8];
    for (int q = 0; q < 8; q++) bp[q] = v3((q & 1) ? 0.6f : -0.6f, (q & 2) ? 0.6f : -0.6f, (q & 4) ? 0.12f : 0.06f);
    static const uint32_t bt[36] = { 0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4,
                                     2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5 };
    GranularCollider c;
    memset(&c, 0, sizeof c);
    granular_collider_build(&c, bp, NULL, 8, bt, 12, 0.02f, 3);
    c.friction = 0.4f;
    c.thickness = 0.01f;
    c.world0 = c.world1 = mat4_identity();
    c.object = 7;
    c.feedback = true;
    const GranularCollider* cs[1] = { &c };
    int n = gd_spawn_box(d, v3(-0.48f, -0.48f, 0.13f), v3(0.48f, 0.48f, 0.25f));
    float s = gd_cell(d) * 0.5f;
    *weight = (double)n * d->model.density * s * s * s * 9.81;
    vec3 fs = v3_zero(), ts = v3_zero();
    int m = 0;
    for (int f = 0; f < frames; f++) {
        gd_set_colliders(d, cs, 1);
        gd_step_frame(d, 1.0f / 24.0f, NULL);
        vec3 fo, to;
        bool ok = gd_collider_force(d, 7, v3(0, 0, 0.09f), &fo, &to);
        if (getenv("TG_TRACE")) printf("      f%d: força %.1f %.1f %.1f N (peso %.1f)\n", f, fo.x, fo.y, fo.z, *weight);
        if (ok && f >= frames - 8) fs = v3_add(fs, fo), ts = v3_add(ts, to), m++;
    }
    *force = v3_scale(fs, m ? 1.0f / (float)m : 0.0f);
    *torque = v3_scale(ts, m ? 1.0f / (float)m : 0.0f);
    granular_collider_free(&c);
    gd_free(d);
    return m > 0;
}

static void test_granular_push_back(void) {
    printf("granular: mão dupla (a areia empurra o corpo rígido)\n");
    vec3 f, t;
    double w;
    bool ok = tg_plate_force(false, 24, &f, &t, &w);
    printf("    força na placa %.1f %.1f %.1f N, peso da areia %.1f N; torque %.2f %.2f %.2f N m\n", f.x, f.y, f.z, w, t.x,
           t.y, t.z);
    CHECK(ok, "a placa tem a força da areia");
    CHECK(fabs(f.z + w) < 0.1 * w, "a areia empurra a placa para baixo com o próprio peso (%.1f N contra %.1f N)", -f.z, w);
    CHECK(fabsf(f.x) < 0.03 * w && fabsf(f.y) < 0.03 * w, "sem força de lado (%.2f, %.2f N)", f.x, f.y);
    CHECK(v3_len(t) < 0.02 * w, "sem torque em volta do centro (%.2f N m)", v3_len(t));
}

static void test_granular_all(void) {
    test_granular_push_back();
    test_granular_scene();
    test_granular_mass();
    test_granular_svd();
    test_granular_collider();
    test_granular_trails();
    test_granular_determinism();
    test_granular_collapse(false);
}

// tlender_tests bench-granular [millions] [cpu] [cell]: a 10 x 10 m sand terrain with a square region awake (the
// millions of particles asked for, a 30 cm layer) and a sphere of 0.5 m half buried plowing through it at 1.5 m/s;
// they never settle (the whole region keeps simulating). ms per frame (24 fps).
static int bench_granular(int argc, char** argv) {
    float mil = argc > 2 ? (float)atof(argv[2]) : 1.0f;
    bool cpu = argc > 3 && strcmp(argv[3], "cpu") == 0;
    float cell = argc > 4 ? (float)atof(argv[4]) : 0.04f;
    if (mil <= 0.0f) mil = 1.0f;
    GranularDomain* d = tg_flat(10.0f, cell, GRAN_SAND);
    if (!d) return 1;
    GranularSettings gs = d->gs;
    gs.settle_speed = 0.0f; // never settles: every particle keeps simulating
    gs.cell = cell;
    gd_set_settings(d, &gs);
    char err[256] = "";
    if (!cpu) {
        g_gpu_ok = test_gpu_device(err, sizeof err);
        if (!g_gpu_ok || !granular_gpu_attach(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err)) {
            printf("sem GPU: %s\n", err);
            return 1;
        }
        gd_set_use_gpu(d, true);
    }
    float per_col = 4.0f * floorf(gs.depth / (0.5f * cell) + 1e-4f);
    float side = sqrtf(mil * 1e6f / per_col) * cell;
    if (side > 9.6f) side = 9.6f;
    gd_wake_box(d, v3(-0.5f * side, -0.5f * side, -1), v3(0.5f * side, 0.5f * side, 1));
    vec3* pos;
    uint32_t* tris;
    int nt = tg_sphere(v3(0, 0, 0), 0.5f, 48, 24, &pos, &tris);
    GranularCollider c;
    memset(&c, 0, sizeof c);
    granular_collider_build(&c, pos, NULL, 2 + 23 * 48, tris, nt, cell * 0.5f, 3);
    c.friction = 0.4f;
    c.thickness = 0.25f * cell;
    const GranularCollider* cs[1] = { &c };
    float fdt = 1.0f / 24.0f, speed = 1.5f;
    double sum = 0, sum_gpu = 0, worst = 0;
    int frames = 36, warm = 3, measured = 0;
    GranularStepStats st;
    memset(&st, 0, sizeof st);
    for (int f = 0; f < frames; f++) {
        float x0 = -0.5f * side + 0.6f + speed * fdt * (float)(f > 0 ? f - 1 : 0), x1 = -0.5f * side + 0.6f + speed * fdt * (float)f;
        c.world0 = mat4_translate(v3(x0, 0.0f, 0.15f));
        c.world1 = mat4_translate(v3(x1, 0.0f, 0.15f));
        gd_set_colliders(d, cs, 1);
        gd_step_frame(d, fdt, &st);
        if (f >= warm) {
            sum += st.ms_total;
            sum_gpu += st.ms_gpu;
            if (st.ms_total > worst) worst = st.ms_total;
            measured++;
        }
        if (f == warm || f == frames - 1)
            printf("  quadro %d: %d partículas, %d blocos, %d subpassos, %.1f ms (GPU %.1f ms, MPM %.1f ms), %d tiles\n", f,
                   st.particles, st.blocks, st.substeps, st.ms_total, st.ms_gpu, st.ms_mpm, st.tiles_active);
    }
    printf("bench-granular %.2f M (%s, célula %.3f m): média %.1f ms/quadro (pior %.1f; GPU %.1f ms), %d partículas, %d subpassos\n",
           mil, cpu ? "CPU" : "GPU", cell, sum / measured, worst, sum_gpu / measured, st.particles, st.substeps);
    granular_collider_free(&c);
    free(pos);
    free(tris);
    gd_free(d);
    if (!cpu) {
        granular_gpu_detach();
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    }
    return 0;
}

// tlender_tests granular-scene <file> [SAND|SAND_WET|EARTH|MUD|SNOW|GRAVEL]: the creature demo
static int make_granular_scene(int argc, char** argv) {
    static Scene s;
    int mat = argc > 3 ? granular_material_from_id(argv[3]) : GRAN_SAND;
    granular_demo_scene(&s, mat < 0 ? GRAN_SAND : mat);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, argv[2], err, sizeof err);
    printf("%s: %s\n", argv[2], ok ? "gravado" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// tlender_tests granular-demo [frames] [cpu]: the creature demo played headless (as the timeline would), ms per frame,
// particles and the terrain over the creature
static int run_granular_demo(int argc, char** argv) {
    int frames = argc > 2 ? atoi(argv[2]) : 96;
    bool cpu = argc > 3 && strcmp(argv[3], "cpu") == 0;
    char err[256] = "";
    if (!cpu) {
        g_gpu_ok = test_gpu_device(err, sizeof err);
        if (!g_gpu_ok || !granular_gpu_attach(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err)) {
            printf("sem GPU: %s\n", err);
            return 1;
        }
    }
    static Scene s;
    int terrain = granular_demo_scene(&s, GRAN_SAND);
    const SimType* t = sim_type_find("GRANULAR");
    double total = 0, worst = 0;
    for (int f = 1; f <= frames; f++) {
        double t0 = tl_time_seconds();
        tg_play(&s, f);
        double ms = (tl_time_seconds() - t0) * 1000.0;
        total += ms;
        if (ms > worst) worst = ms;
        SimStats st;
        t->stats(&s, 0, &st);
        int nx, ny;
        const float* h = granular_shown_heights(&s, terrain, &nx, &ny);
        float hc = h ? h[(ny / 2) * nx + nx / 2] : 0.0f, hmax = -1e9f, hmin = 1e9f;
        for (int k = 0; h && k < nx * ny; k++) hmax = fmaxf(hmax, h[k]), hmin = fminf(hmin, h[k]);
        if (f % 8 == 0 || f == 1) {
            float ctop = 0.0f;
            for (int o = 0; o < s.object_count; o++)
                if (s.objects[o].deform_modifier) {
                    vec3 bmin, bmax;
                    object_world_bounds(&s, &s.objects[o], &bmin, &bmax);
                    ctop = bmax.z;
                }
            printf("  quadro %d: %.1f ms (passo %.1f ms%s), %s; centro %.3f m, alturas %.3f..%.3f, topo da criatura %.2f m\n",
                   f, ms, st.ms_step, st.gpu ? " GPU" : "", st.info, hc, hmin, hmax, ctop);
        }
    }
    printf("granular-demo: %d quadros, média %.1f ms (pior %.1f)\n", frames, total / frames, worst);
    scene_clear(&s);
    if (!cpu) {
        granular_gpu_detach();
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    }
    return 0;
}

static int test_granular_main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "granular-demo") == 0) return run_granular_demo(argc, argv);
    if (argc > 1 && strcmp(argv[1], "bench-granular") == 0) return bench_granular(argc, argv);
    if (argc > 2 && strcmp(argv[1], "granular-scene") == 0) return make_granular_scene(argc, argv);
    if (argc > 1 && strcmp(argv[1], "granular-collapse") == 0) {
        test_granular_collapse(true);
    } else {
        test_granular_all();
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        if (g_gpu_ok) {
            test_granular_gpu(&g_gpu);
            gpu_device_destroy(&g_gpu);
            g_gpu_ok = false;
        } else {
            printf("  (sem GPU: %s)\n", err);
        }
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

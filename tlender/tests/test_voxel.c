// Voxel fluid tests (tlender_tests voxel; included by test_core.c): the settings by name, Minecraft's water rules
// (spread by levels, falling, heading for the nearest drop, infinite sources, a removed source drying up), the mass
// rule keeping the volume and filling level, the gas (rising, sinking, kept without fading, fading, leaving by the open
// top, stopped by solids, pushed up by liquid), the blocks as quads, the voxelization of meshes (closed, aligned,
// thin), the scene (cache, determinism, jumps, outdated, bake), the presets and the quick effects, the .tlend.
// bench-voxel [blocks] [frames] measures a big domain.
#include "voxel_fluid.h"
#include "voxel_fluid_presets.h"

static VoxRules vx_rules(uint8_t rule) {
    VoxelFluidSettings vs;
    vox_settings_defaults(&vs, VOX_DOMAIN);
    vs.liquid_rule = rule;
    vs.gas_dissipation = 0.0f;
    vs.borders = VOX_BORDER_ALL;
    VoxRules r;
    vox_rules_from(&vs, &r);
    return r;
}

static int vx_liquid_count(const VoxGrid* g, const VoxRules* r) {
    int n = 0;
    for (size_t c = 0; c < (size_t)g->nx * g->ny * g->nz; c++) n += vox_has_liquid(g, r, c);
    return n;
}

static void vx_floor(VoxGrid* g, int k) {
    for (int j = 0; j < g->ny; j++)
        for (int i = 0; i < g->nx; i++) g->solid[vox_idx(g, i, j, k)] = 1;
}

static void test_voxel_settings(void) {
    printf("Voxels: ajustes por nome\n");
    VoxelFluidSettings a, b;
    vox_settings_defaults(&a, VOX_SOURCE);
    a.substance = VOX_GAS, a.emit_mode = VOX_EMIT_DRAIN, a.gas_amount = 0.3f, a.block_size = 0.125f, a.liquid_rule = VOX_RULE_MASS;
    a.borders = 0x15, a.gas_buoyancy = -0.25f;
    char p1[2048], p2[2048];
    vox_params(&a, p1, sizeof p1);
    vox_settings_defaults(&b, VOX_DOMAIN);
    Modifier md;
    modifier_defaults(&md, MOD_VOXEL_FLUID);
    CHECK(md.voxel.role == VOX_DOMAIN && md.voxel.block_size > 0.0f && md.voxel.uid != 0, "modificador novo: domínio com os padrões");
    md.voxel = b;
    bool ok = modifier_set_params(&md, p1);
    vox_params(&md.voxel, p2, sizeof p2);
    CHECK(ok && strcmp(p1, p2) == 0 && md.voxel.uid == a.uid, "ida e volta pelos nomes (%s)", p1);
    CHECK(strstr(p1, "role=SOURCE") && strstr(p1, "emit_mode=DRAIN") && strstr(p1, "liquid_rule=MASS"), "enums pelos nomes");
    CHECK(!vox_set_param(&b, "nao_existe", "1"), "nome desconhecido recusado");
    const ModifierTypeInfo* ti = modifier_type_info(MOD_VOXEL_FLUID);
    CHECK(ti && strcmp(ti->id, "TL_VOXEL_FLUID") == 0 && modifier_type_from_id("TL_VOXEL_FLUID") == MOD_VOXEL_FLUID &&
              ti->group == MODG_PHYSICS && modifier_type_physics(MOD_VOXEL_FLUID),
          "tipo do modificador (Física)");
}

static void test_voxel_levels(void) {
    printf("Voxels: a água do Minecraft (níveis)\n");
    VoxRules r = vx_rules(VOX_RULE_LEVELS);
    VoxGrid g;
    // a source on flat ground spreads 7 blocks, one level per block (a diamond of 113 blocks)
    CHECK(vox_grid_alloc(&g, 17, 17, 3), "grade");
    vx_floor(&g, 0);
    g.src[vox_idx(&g, 8, 8, 1)] = VOX_SRC_LIQUID;
    for (int t = 0; t < 12; t++) {
        vox_apply_liquid_sources(&g, &r);
        vox_liquid_step(&g, &r);
    }
    int n = 0, bad = 0;
    for (int j = 0; j < 17; j++)
        for (int i = 0; i < 17; i++) {
            int d = abs(i - 8) + abs(j - 8);
            uint8_t v = g.lq[vox_idx(&g, i, j, 1)];
            if (v & VOX_L_PRESENT) n++;
            if (d <= 7 && d > 0 && (v & VOX_L_LEVEL) != d) bad++;
            if (d > 7 && v) bad++;
        }
    CHECK(n == 113 && bad == 0, "chão plano: 113 blocos, nível = distância da fonte (%d, %d errados)", n, bad);
    CHECK((g.lq[vox_idx(&g, 8, 8, 1)] & VOX_L_SOURCE) != 0, "a fonte continua fonte");
    CHECK(fabsf(vox_liquid_height(&g, &r, 8, 8, 1) - 8.0f / 9.0f) < 1e-6f && fabsf(vox_liquid_height(&g, &r, 9, 8, 1) - 7.0f / 9.0f) < 1e-6f &&
              fabsf(vox_liquid_height(&g, &r, 15, 8, 1) - 1.0f / 9.0f) < 1e-6f,
          "alturas do Minecraft: fonte 8/9, nível 1 7/9, nível 7 1/9");
    // the source taken away: everything dries up
    memset(g.src, 0, (size_t)17 * 17 * 3);
    for (int t = 0; t < 12; t++) {
        vox_apply_liquid_sources(&g, &r);
        vox_liquid_step(&g, &r);
    }
    CHECK(vx_liquid_count(&g, &r) == 0, "sem a fonte, a água seca (%d blocos)", vx_liquid_count(&g, &r));
    vox_grid_free(&g);

    // falling: a source walled in on its sides falls straight down as a column, then spreads on the ground
    CHECK(vox_grid_alloc(&g, 7, 7, 6), "grade");
    vx_floor(&g, 0);
    g.src[vox_idx(&g, 3, 3, 4)] = VOX_SRC_LIQUID;
    for (int dd = 0; dd < 4; dd++) g.solid[vox_idx(&g, 3 + (dd == 0) - (dd == 1), 3 + (dd == 2) - (dd == 3), 4)] = 1;
    for (int t = 0; t < 6; t++) {
        vox_apply_liquid_sources(&g, &r);
        vox_liquid_step(&g, &r);
    }
    bool column = true;
    for (int k = 1; k <= 3; k++) column = column && (g.lq[vox_idx(&g, 3, 3, k)] & VOX_L_FALL);
    bool side_air = true;
    bool ground = (g.lq[vox_idx(&g, 4, 3, 1)] & VOX_L_PRESENT) && (g.lq[vox_idx(&g, 4, 3, 1)] & VOX_L_LEVEL) == 1;
    bool no_mid = !(g.lq[vox_idx(&g, 4, 3, 2)] & VOX_L_PRESENT); // a falling block over air doesn't spread
    CHECK(column && side_air && ground && no_mid, "coluna caindo, espalha só no chão (nível 1 ao lado da queda)");
    CHECK(fabsf(vox_liquid_height(&g, &r, 3, 3, 2) - 1.0f) < 1e-6f, "bloco com água em cima: altura 1");
    vox_grid_free(&g);

    // heading for the drop: a hole 3 blocks to +x, the source sends its water only that way
    CHECK(vox_grid_alloc(&g, 15, 15, 4), "grade");
    vx_floor(&g, 1);
    g.solid[vox_idx(&g, 10, 7, 1)] = 0; // the hole
    g.src[vox_idx(&g, 7, 7, 2)] = VOX_SRC_LIQUID;
    vox_apply_liquid_sources(&g, &r);
    vox_liquid_step(&g, &r);
    bool px = (g.lq[vox_idx(&g, 8, 7, 2)] & VOX_L_PRESENT) != 0;
    bool others = (g.lq[vox_idx(&g, 6, 7, 2)] | g.lq[vox_idx(&g, 7, 8, 2)] | g.lq[vox_idx(&g, 7, 6, 2)]) != 0;
    CHECK(px && !others, "procura a descida: só para +x (o buraco a 3 blocos)");
    for (int t = 0; t < 8; t++) {
        vox_apply_liquid_sources(&g, &r);
        vox_liquid_step(&g, &r);
    }
    CHECK((g.lq[vox_idx(&g, 10, 7, 1)] & VOX_L_FALL) && (g.lq[vox_idx(&g, 10, 7, 0)] & VOX_L_PRESENT), "cai pelo buraco até o fundo");
    vox_grid_free(&g);

    // infinite sources: a block between two sources over the ground becomes one (and not with the option off)
    for (int inf = 0; inf < 2; inf++) {
        VoxRules ri = r;
        ri.infinite = inf != 0;
        CHECK(vox_grid_alloc(&g, 5, 3, 3), "grade");
        vx_floor(&g, 0);
        g.lq[vox_idx(&g, 1, 1, 1)] = VOX_L_PRESENT | VOX_L_SOURCE;
        g.lq[vox_idx(&g, 3, 1, 1)] = VOX_L_PRESENT | VOX_L_SOURCE;
        for (int t = 0; t < 3; t++) vox_liquid_step(&g, &ri);
        bool src = (g.lq[vox_idx(&g, 2, 1, 1)] & VOX_L_SOURCE) != 0;
        CHECK(src == (inf != 0), "fonte infinita %s: o bloco do meio %s fonte", inf ? "ligada" : "desligada", src ? "vira" : "não vira");
        vox_grid_free(&g);
    }
}

static double vx_mass(const VoxGrid* g) {
    double m = 0;
    for (size_t c = 0; c < (size_t)g->nx * g->ny * g->nz; c++) m += g->mass[c];
    return m;
}

static void test_voxel_mass(void) {
    printf("Voxels: líquido por massa\n");
    VoxRules r = vx_rules(VOX_RULE_MASS);
    VoxGrid g;
    CHECK(vox_grid_alloc(&g, 8, 8, 8), "grade");
    for (int k = 4; k < 8; k++)
        for (int j = 3; j < 5; j++)
            for (int i = 3; i < 5; i++) g.mass[vox_idx(&g, i, j, k)] = VOX_ONE;
    double m0 = vx_mass(&g);
    for (int t = 0; t < 400; t++) vox_liquid_step(&g, &r);
    double m1 = vx_mass(&g);
    int lo = INT_MAX, hi = 0;
    for (int j = 0; j < 8; j++)
        for (int i = 0; i < 8; i++) {
            int v = g.mass[vox_idx(&g, i, j, 0)];
            if (v < lo) lo = v;
            if (v > hi) hi = v;
        }
    double up = 0;
    for (int k = 1; k < 8; k++)
        for (int j = 0; j < 8; j++)
            for (int i = 0; i < 8; i++) up += g.mass[vox_idx(&g, i, j, k)];
    CHECK(m0 == m1, "volume mantido numa caixa fechada (%.0f → %.0f)", m0, m1);
    CHECK(lo > VOX_ONE / 8 && hi < VOX_ONE * 3 / 8 && up < VOX_ONE, "enche por igual: o fundo entre %.2f e %.2f (esperado 0,25)",
          lo / (double)VOX_ONE, hi / (double)VOX_ONE);
    // an open bottom: it all leaves
    r.borders = VOX_BORDER_ALL & ~16u;
    for (int t = 0; t < 50; t++) vox_liquid_step(&g, &r);
    CHECK(vx_mass(&g) == 0.0, "fundo aberto: o líquido sai do domínio");
    vox_grid_free(&g);
}

static double vx_gas(const VoxGrid* g, double* zc) {
    double m = 0, z = 0;
    for (int k = 0; k < g->nz; k++)
        for (int j = 0; j < g->ny; j++)
            for (int i = 0; i < g->nx; i++) {
                double v = g->gas[vox_idx(g, i, j, k)];
                m += v, z += v * (k + 0.5);
            }
    if (zc) *zc = m > 0 ? z / m : 0;
    return m;
}

static void test_voxel_gas(void) {
    printf("Voxels: gás\n");
    VoxRules r = vx_rules(VOX_RULE_LEVELS);
    VoxGrid g;
    CHECK(vox_grid_alloc(&g, 6, 6, 10), "grade");
    g.gas[vox_idx(&g, 3, 3, 0)] = VOX_ONE;
    g.gas[vox_idx(&g, 2, 3, 0)] = VOX_ONE;
    double g0 = vx_gas(&g, NULL), zc;
    for (int t = 0; t < 120; t++) vox_gas_step(&g, &r);
    double g1 = vx_gas(&g, &zc);
    CHECK(g0 == g1, "sem dissipação numa caixa fechada: o gás se mantém (%.0f → %.0f)", g0, g1);
    CHECK(zc > 7.0, "sobe: centro de massa em %.1f blocos de 10", zc);
    // heavy: sinks back
    r.buoyancy = -128;
    for (int t = 0; t < 200; t++) vox_gas_step(&g, &r);
    double g2 = vx_gas(&g, &zc);
    CHECK(g2 == g0 && zc < 3.0, "pesado: desce (centro em %.1f)", zc);
    // a solid ceiling stops it
    r.buoyancy = 128;
    for (int j = 0; j < 6; j++)
        for (int i = 0; i < 6; i++) g.solid[vox_idx(&g, i, j, 5)] = 1;
    vox_clear_solids(&g);
    double before = vx_gas(&g, NULL);
    for (int t = 0; t < 100; t++) vox_gas_step(&g, &r);
    double above = 0;
    for (int k = 5; k < 10; k++)
        for (int j = 0; j < 6; j++)
            for (int i = 0; i < 6; i++) above += g.gas[vox_idx(&g, i, j, k)];
    CHECK(above == 0.0 && vx_gas(&g, NULL) == before, "um teto sólido segura o gás embaixo");
    // liquid entering pushes the gas up (kept)
    VoxGrid h;
    CHECK(vox_grid_alloc(&h, 3, 3, 4), "grade");
    vx_floor(&h, 0);
    h.gas[vox_idx(&h, 1, 1, 1)] = 1000;
    h.src[vox_idx(&h, 1, 1, 1)] = VOX_SRC_LIQUID;
    VoxRules rl = vx_rules(VOX_RULE_LEVELS);
    vox_apply_liquid_sources(&h, &rl);
    vox_liquid_step(&h, &rl);
    CHECK(h.gas[vox_idx(&h, 1, 1, 1)] == 0 && h.gas[vox_idx(&h, 1, 1, 2)] == 1000, "o líquido empurra o gás para cima");
    vox_grid_free(&h);
    // fading and the open top
    VoxelFluidSettings vs;
    vox_settings_defaults(&vs, VOX_DOMAIN);
    VoxRules rd;
    vox_rules_from(&vs, &rd); // top open, 5% per second
    memset(g.solid, 0, (size_t)6 * 6 * 10);
    double a = vx_gas(&g, NULL);
    for (int t = 0; t < 40; t++) vox_gas_step(&g, &rd);
    double b = vx_gas(&g, NULL);
    CHECK(b < a * 0.95, "dissipa e sai pelo topo aberto (%.0f → %.0f)", a, b);
    // sources fill their blocks to the density, drains empty them
    memset(g.src, 0, (size_t)6 * 6 * 10);
    g.src[vox_idx(&g, 0, 0, 0)] = VOX_SRC_GAS;
    g.src_gas[vox_idx(&g, 0, 0, 0)] = 128;
    g.src[vox_idx(&g, 5, 5, 9)] = VOX_SRC_DRAIN;
    g.gas[vox_idx(&g, 5, 5, 9)] = 500;
    vox_apply_gas_sources(&g, &rd);
    CHECK(abs((int)g.gas[vox_idx(&g, 0, 0, 0)] - VOX_ONE / 2) < 20 && g.gas[vox_idx(&g, 5, 5, 9)] == 0, "fonte de gás (densidade 0,5) e dreno");
    vox_grid_free(&g);
}

static void test_voxel_mesh(void) {
    printf("Voxels: blocos como faces\n");
    VoxRules r = vx_rules(VOX_RULE_LEVELS);
    VoxGrid g;
    VoxMesh m;
    memset(&m, 0, sizeof m);
    CHECK(vox_grid_alloc(&g, 1, 1, 1), "grade");
    g.lq[0] = VOX_L_PRESENT | VOX_L_SOURCE;
    vox_build_mesh(&g, &r, true, 0.05f, &m);
    bool top = m.quads == 6;
    for (int q = 0; q < m.quads; q++)
        for (int v = 0; v < 4; v++) {
            float z = m.pos[12 * q + 3 * v + 2];
            top = top && (fabsf(z) < 1e-6f || fabsf(z - 8.0f / 9.0f) < 1e-6f);
        }
    CHECK(top, "um bloco-fonte: 6 faces, o topo a 8/9 (%d)", m.quads);
    // normals point out: the signed volume of the closed block is positive
    double vol = 0;
    for (int q = 0; q < m.quads; q++) {
        const float* p = m.pos + 12 * q;
        for (int t = 1; t < 3; t++) {
            const float *a = p, *b = p + 3 * t, *c = p + 3 * (t + 1);
            vol += (a[0] * (b[1] * c[2] - b[2] * c[1]) - a[1] * (b[0] * c[2] - b[2] * c[0]) + a[2] * (b[0] * c[1] - b[1] * c[0])) / 6.0;
        }
    }
    CHECK(fabs(vol - 8.0 / 9.0) < 1e-4, "faces para fora: volume %.4f (8/9)", vol);
    vox_grid_free(&g);
    CHECK(vox_grid_alloc(&g, 2, 1, 1), "grade");
    g.gas[0] = g.gas[1] = VOX_ONE;
    vox_build_mesh(&g, &r, true, 0.05f, &m);
    CHECK(m.quads == 10 && m.mat[0] == 1, "dois blocos de gás: 10 faces (a do meio escondida), material 2");
    g.gas[0] = g.gas[1] = 0;
    g.solid[0] = 1;
    g.lq[1] = VOX_L_PRESENT | VOX_L_SOURCE;
    vox_build_mesh(&g, &r, true, 0.05f, &m);
    CHECK(m.quads == 5 && m.mat[0] == 0, "líquido ao lado de um sólido: 5 faces");
    vox_grid_free(&g);
    // the sloped top: a flowing block next to its source leans toward it
    CHECK(vox_grid_alloc(&g, 3, 1, 1), "grade");
    g.lq[0] = VOX_L_PRESENT | VOX_L_SOURCE;
    g.lq[1] = VOX_L_PRESENT | 1;
    g.lq[2] = VOX_L_PRESENT | 2;
    vox_build_mesh(&g, &r, true, 0.05f, &m);
    float zl = -1, zr = -1;
    for (int q = 0; q < m.quads; q++)
        for (int v = 0; v < 4; v++) {
            const float* p = m.pos + 12 * q + 3 * v;
            if (p[2] > 0.0f && fabsf(p[0] - 1.0f) < 1e-6f) zl = fmaxf(zl, p[2]);
            if (p[2] > 0.0f && fabsf(p[0] - 2.0f) < 1e-6f && zr < 0) zr = p[2];
        }
    CHECK(zl > zr && zr > 0.0f, "topo inclinado: desce da fonte para a ponta (%.3f > %.3f)", zl, zr);
    vox_mesh_free(&m);
    vox_grid_free(&g);
}

// --- the scene --------------------------------------------------------------------------------------------------------------

static void vx_eval(Scene* s, int frame) {
    s->frame_current = frame;
    anim_evaluate_scene(s, (float)frame);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

static int vx_box(Scene* s, vec3 c, vec3 size) {
    int o = scene_add_primitive(s, PRIM_CUBE, c);
    if (o >= 0) s->objects[o].scale = v3_scale(size, 0.5f);
    return o;
}

static int vx_solid_count(const VoxGrid* g) {
    int n = 0;
    for (size_t c = 0; c < (size_t)g->nx * g->ny * g->nz; c++) n += g->solid[c] != 0;
    return n;
}

static void test_voxel_voxelize(void) {
    printf("Voxels: malhas em blocos\n");
    static Scene s;
    scene_init_empty(&s);
    int d = vx_box(&s, v3(0, 0, 0), v3(2, 2, 2)); // 8 x 8 x 8 blocks of 0.25 m
    vox_add(&s, d, VOX_DOMAIN);
    // a box exactly on the blocks: x in [-1, 0], z in [-1, 0] -> 4 x 8 x 4 blocks, not one more
    vx_box(&s, v3(-0.5f, 0, -0.5f), v3(1, 2, 1));
    vx_eval(&s, 1);
    const VoxGrid* g;
    VoxRules r;
    bool ok = vox_domain_grid(&s, d, &g, &r);
    CHECK(ok && g && g->nx == 8 && g->ny == 8 && g->nz == 8, "domínio 2 m em blocos de 0,25: 8×8×8");
    CHECK(ok && vx_solid_count(g) == 128, "caixa alinhada: 128 blocos sólidos, sem engrossar (%d)", ok ? vx_solid_count(g) : -1);
    scene_clear(&s);
    // a plane right between two layers takes one layer; a thin wall (5 cm) one layer too
    scene_init_empty(&s);
    d = vx_box(&s, v3(0, 0, 0), v3(2, 2, 2));
    vox_add(&s, d, VOX_DOMAIN);
    int p = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    if (p >= 0) s.objects[p].scale = v3(1.5f, 1.5f, 1.5f); // 3 m: past the domain
    vx_eval(&s, 1);
    ok = vox_domain_grid(&s, d, &g, &r);
    CHECK(ok && vx_solid_count(g) == 64, "plano entre duas camadas: uma camada (%d)", ok ? vx_solid_count(g) : -1);
    scene_clear(&s);
    scene_init_empty(&s);
    d = vx_box(&s, v3(0, 0, 0), v3(2, 2, 2));
    vox_add(&s, d, VOX_DOMAIN);
    vx_box(&s, v3(0.1f, 0, 0), v3(0.05f, 2.5f, 2.5f));
    vx_eval(&s, 1);
    ok = vox_domain_grid(&s, d, &g, &r);
    CHECK(ok && vx_solid_count(g) == 64, "parede fina (5 cm): uma camada (%d)", ok ? vx_solid_count(g) : -1);
    // the domain off "every mesh is solid": nothing
    vox_settings_of(&s, d)->collide_all = false;
    vox_touch(&s, d);
    vx_eval(&s, 1);
    ok = vox_domain_grid(&s, d, &g, &r);
    CHECK(ok && vx_solid_count(g) == 0, "sem \"toda malha é sólida\": nenhum bloco sólido");
    scene_clear(&s);
}

static uint64_t vx_grid_hash(const VoxGrid* g) {
    uint64_t h = 1469598103934665603ull;
    size_t n = (size_t)g->nx * g->ny * g->nz;
    const uint8_t* parts[3] = { g->lq, (const uint8_t*)g->mass, (const uint8_t*)g->gas };
    size_t sizes[3] = { n, n * 2, n * 2 };
    for (int p = 0; p < 3; p++)
        for (size_t i = 0; i < sizes[p]; i++) h = (h ^ parts[p][i]) * 1099511628211ull;
    return h;
}

static void test_voxel_scene(void) {
    printf("Voxels: na cena (cache, pulo, desatualizar, bake)\n");
    static Scene s;
    scene_init_empty(&s);
    s.frame_start = 1, s.frame_end = 80;
    int d = vox_preset_build(&s, VXP_CASCADE, v3(0, 0, 0));
    CHECK(d >= 0 && vox_is_domain(&s, d) && vox_domain_count(&s) == 1, "cascata montada");
    if (d < 0) return;
    VoxelFluidSettings* vs = vox_settings_of(&s, d);
    vs->liquid_rate = 24.0f; // one update per frame
    for (int f = 1; f <= 60; f++) vx_eval(&s, f);
    const VoxGrid* g;
    VoxRules r;
    bool ok = vox_domain_grid(&s, d, &g, &r);
    int bottom = 0;
    for (int j = 0; ok && j < g->ny; j++)
        for (int i = 0; i < g->nx; i++) bottom += vox_has_liquid(g, &r, vox_idx(g, i, j, 0));
    VoxStats st;
    vox_stats(&s, d, &st);
    CHECK(ok && bottom > 0 && st.frames_cached == 60, "a água desce os degraus até o chão (%d blocos no fundo, %d quadros)", bottom,
          st.frames_cached);
    const Object* dob = &s.objects[d];
    const Mesh* dm = s.meshes[dob->mesh].deform_on ? s.meshes[dob->mesh].deformed : NULL;
    CHECK(dm && dm->face_count == (uint32_t)st.quads && st.quads > 0 && mesh_attr_find(dm, "density") != NULL,
          "a malha do domínio são os blocos (%d faces, atributo density)", st.quads);
    uint64_t h60 = vx_grid_hash(g);
    // determinism and a jump: cleared, the frame 60 straight from 1 (sim_catch_up) is the same
    vox_reset(&s, d);
    s.frame_current = 60;
    sim_catch_up(&s, 60);
    vx_eval(&s, 60);
    ok = vox_domain_grid(&s, d, &g, &r);
    CHECK(ok && vx_grid_hash(g) == h60, "pulo para o quadro 60: igual a tocar (determinístico)");
    // back to a cached frame and forward again: restored, not simulated
    vx_eval(&s, 30);
    vx_eval(&s, 61);
    vox_stats(&s, d, &st);
    CHECK(st.frames_cached == 61, "do cache para a frente: %d quadros", st.frames_cached);
    // a setting changed: outdated
    vs = vox_settings_of(&s, d);
    vs->liquid_reach = 5;
    vox_touch(&s, d);
    vx_eval(&s, 70);
    uint8_t states[80];
    const SimType* t = sim_type_find("VOXEL");
    int inst = -1;
    for (int i = 0; t && i < t->count(&s); i++) {
        int ob;
        char name[64];
        t->instance(&s, i, name, sizeof name, &ob);
        if (ob == d) inst = i;
    }
    if (t && inst >= 0) t->frame_states(&s, inst, 1, 80, states);
    CHECK(t && inst >= 0 && states[9] == SIM_FRAME_OUTDATED, "ajuste mudou: cache desatualizado");
    // bake: every frame, frozen
    char err[256] = "";
    ok = vox_bake(&s, d, 0, err, sizeof err);
    if (t && inst >= 0) t->frame_states(&s, inst, 1, 80, states);
    bool all = true;
    for (int i = 0; i < 80; i++) all = all && states[i] == SIM_FRAME_BAKED;
    CHECK(ok && all, "bake: os 80 quadros (%s)", err);
    vs = vox_settings_of(&s, d);
    vs->liquid_reach = 2;
    vox_touch(&s, d);
    vx_eval(&s, 50);
    if (t && inst >= 0) t->frame_states(&s, inst, 1, 80, states);
    CHECK(states[49] == SIM_FRAME_BAKED, "um ajuste não mexe no bake");
    vox_free_bake(&s, d);
    vox_stats(&s, d, &st);
    CHECK(!st.baked, "liberar bake");
    scene_clear(&s);
    CHECK(vox_domain_count(&s) == 0, "cena limpa");
}

static void test_voxel_presets(void) {
    printf("Voxels: predefinições e efeitos rápidos\n");
    for (int p = 0; p < VXP_COUNT; p++) {
        static Scene s;
        scene_init_empty(&s);
        s.frame_start = 1, s.frame_end = 40;
        int d = vox_preset_build(&s, p, v3(0, 0, 0));
        for (int f = 1; f <= 40 && d >= 0; f++) vx_eval(&s, f);
        VoxStats st;
        bool ok = d >= 0 && vox_stats(&s, d, &st);
        int blocks = ok ? st.totals.liquid_blocks + st.totals.gas_blocks : 0;
        bool want_gas = p == VXP_SMOKE || p == VXP_HEAVY_GAS || p == VXP_HOT_SPRING;
        CHECK(ok && blocks > 0 && (!want_gas || st.totals.gas_blocks > 0) && s.objects[d].slot_count == 2,
              "%s: %d blocos de líquido, %d de gás no quadro 40", TR(vox_preset_name(p)), ok ? st.totals.liquid_blocks : 0,
              ok ? st.totals.gas_blocks : 0);
        if (p == VXP_INFINITE && ok) // the 2 x 2 pit: all four blocks sources
            CHECK(st.totals.source_blocks == 4 && st.totals.liquid_blocks == 4, "água infinita: o buraco 2×2 inteiro vira fonte (%d de 4)",
                  st.totals.source_blocks);
        if (p == VXP_HEAVY_GAS && ok) {
            const VoxGrid* g;
            VoxRules r;
            double zc = 0;
            if (vox_domain_grid(&s, d, &g, &r)) vx_gas(g, &zc);
            CHECK(zc < 2.5, "gás pesado desce da saída (bloco 3) para o chão (centro a %.1f blocos)", zc);
        }
        scene_clear(&s);
    }
    static Scene s;
    scene_init_empty(&s);
    int c = vx_box(&s, v3(0, 0, 3), v3(0.5f, 0.5f, 0.5f));
    scene_select_only(&s, c);
    int d = vox_quick(&s, VOX_GAS);
    VoxelFluidSettings* src = vox_settings_of(&s, c);
    CHECK(d >= 0 && src && src->role == VOX_SOURCE && src->substance == VOX_GAS && vox_is_domain(&s, d), "gás em voxels rápido");
    scene_deselect_all(&s);
    CHECK(vox_quick(&s, VOX_LIQUID) < 0, "sem seleção: nada");
    scene_clear(&s);
}

static void test_voxel_file(void) {
    printf("Voxels: .tlend\n");
    static Scene s;
    scene_init_empty(&s);
    int d = vox_preset_build(&s, VXP_HOT_SPRING, v3(1, 2, 0));
    VoxelFluidSettings* vs = vox_settings_of(&s, d);
    vs->gas_buoyancy = 0.33f, vs->liquid_rule = VOX_RULE_MASS, vs->block_size = 0.2f;
    char a[2048] = "", b[2048] = "";
    vox_params(vs, a, sizeof a);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "test_voxel.tlend";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    static Scene t;
    ok = ok && scene_load_file(&t, &v, path, err, sizeof err);
    int td = -1, sources = 0;
    for (int i = 0; ok && i < t.object_count; i++) {
        VoxelFluidSettings* x = vox_settings_of(&t, i);
        if (x && x->role == VOX_DOMAIN) td = i;
        if (x && x->role == VOX_SOURCE) sources++;
    }
    if (td >= 0) vox_params(vox_settings_of(&t, td), b, sizeof b);
    CHECK(ok && td >= 0 && strcmp(a, b) == 0 && sources == 2, "domínio e fontes ida e volta (%s)", err);
    remove(path);
    if (ok) scene_clear(&t);
    scene_clear(&s);
}

static void test_voxel_all(void) {
    test_voxel_settings();
    test_voxel_levels();
    test_voxel_mass();
    test_voxel_gas();
    test_voxel_mesh();
    test_voxel_voxelize();
    test_voxel_scene();
    test_voxel_presets();
    test_voxel_file();
}

// bench-voxel [blocks] [frames]: a domain of blocks^3 with water pouring from the top and smoke from the bottom
static int bench_voxel(int blocks, int frames) {
    static Scene s;
    scene_init_empty(&s);
    s.frame_start = 1, s.frame_end = frames;
    int d = vx_box(&s, v3(0, 0, 0), v3(8, 8, 8));
    vox_add(&s, d, VOX_DOMAIN);
    VoxelFluidSettings* vs = vox_settings_of(&s, d);
    vs->block_size = 8.0f / (float)blocks;
    vs->max_blocks = blocks;
    vs->liquid_rate = 24.0f, vs->gas_rate = 24.0f;
    int w = vx_box(&s, v3(0, 0, 3.8f), v3(1, 1, 0.4f));
    vox_add(&s, w, VOX_SOURCE);
    int g = vx_box(&s, v3(3, 3, -3.8f), v3(1, 1, 0.4f));
    vox_add(&s, g, VOX_SOURCE);
    vox_settings_of(&s, g)->substance = VOX_GAS;
    double t0 = tl_time_seconds();
    for (int f = 1; f <= frames; f++) vx_eval(&s, f);
    double t1 = tl_time_seconds();
    VoxStats st;
    vox_stats(&s, d, &st);
    printf("%d³ blocos, %d quadros: %.1f ms/quadro (passo %.1f ms, malha %.1f ms), %d blocos de líquido, %d de gás, %d faces, cache %.1f MB\n",
           blocks, frames, (t1 - t0) * 1e3 / frames, st.ms_step, st.ms_mesh, st.totals.liquid_blocks, st.totals.gas_blocks, st.quads,
           (double)st.memory / 1048576.0);
    scene_clear(&s);
    return 0;
}

int test_voxel_main(int argc, char** argv) {
    if (strcmp(argv[1], "bench-voxel") == 0) return bench_voxel(argc > 2 ? atoi(argv[2]) : 64, argc > 3 ? atoi(argv[3]) : 120);
    test_voxel_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

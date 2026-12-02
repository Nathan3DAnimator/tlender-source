// Hair (tlender_tests hair): guides and the surface, the children's distribution (count, density, Poisson disk,
// masks, the display fraction's prefix), the interpolation and the modifiers, the deformation with the surface, the
// instances, dynamics and the solver registry, the scene (Add, duplicate, delete, rename), .tlend v37, the GPU against
// the CPU (hair_gen.h on both), the grooming brushes and the render's ribbons. bench-hair measures the millions.
#include "anim.h"
#include "hair.h"
#include "hair_dynamics.h"
#include "hair_gpu.h"
#include "hair_sculpt.h"
#include "modifier.h"
#include "physics.h"
#include "clipboard.h"
#include "io_common.h"

// A UV sphere surface object (radius 1) and a hair on it with `guides` straight guides of `len`.
static int th_sphere(Scene* s, int seg, int rings) {
    int i = scene_add_uv_sphere(s, seg, rings, 1.0f, v3(0, 0, 0));
    return i;
}

static Hair* th_hair(Scene* s, int surface, int preset, int* obj) {
    int o = scene_add_hair(s, surface, preset);
    if (obj) *obj = o;
    return o >= 0 ? object_hair(s, &s->objects[o]) : NULL;
}

static const Mesh* th_rest(Scene* s, Hair* h) { return hair_rest_mesh(s, h, NULL, NULL); }

static float th_maxdiff(const vec3* a, const vec3* b, size_t n) {
    float m = 0.0f;
    for (size_t i = 0; i < n; i++) m = fmaxf(m, v3_len(v3_sub(a[i], b[i])));
    return m;
}

// Strands of a hair at rest or deformed (segments points + 1 each)
static uint32_t th_strands(Hair* h, const Mesh* rest, const vec3* def, int segs, bool viewport, vec3** pts) {
    hair_runtime(h, rest);
    return hair_eval_strands(h, rest, def, segs, viewport, false, pts, NULL);
}

static void test_hair_guides(void) {
    printf("hair: guias\n");
    Hair h;
    hair_reset(&h);
    vec3 a[3] = { v3(0, 0, 0), v3(0, 0, 1), v3(0, 0, 3) };
    float b[2] = { 0.25f, 0.5f }, uv[2] = { 0.1f, 0.2f };
    CHECK(guides_add(&h.guides, a, 3, 7, b, uv) == 0 && h.guides.count == 1 && h.guides.pt_count == 3, "guia adicionada");
    CHECK(fabsf(guides_length(&h.guides, 0) - 3.0f) < 1e-6f, "comprimento da guia");
    CHECK(guides_resample(&h.guides, 0, 7) && h.guides.pt_count == 7, "reamostrar para 7 pontos");
    CHECK(fabsf(guides_length(&h.guides, 0) - 3.0f) < 1e-5f && fabsf(h.guides.pts[3].z - 1.5f) < 1e-5f,
          "reamostrada por comprimento de arco (meio em z = 1,5)");
    vec3 c[2] = { v3(1, 0, 0), v3(1, 0, 1) };
    guides_add(&h.guides, c, 2, 3, b, uv);
    guides_add(&h.guides, a, 3, 5, b, uv);
    bool keep[3] = { false, true, true };
    guides_remove(&h.guides, keep);
    CHECK(h.guides.count == 2 && h.guides.pt_count == 5 && h.guides.tri[0] == 3 && h.guides.tri[1] == 5 &&
              h.guides.pts[0].x == 1.0f && h.guides.start[2] == 5,
          "remover guias mantém a ordem e os pontos");
    Hair cp;
    CHECK(hair_copy(&cp, &h) && cp.guides.count == 2 && cp.guides.pts != h.guides.pts && cp.guides.pts[4].z == 3.0f,
          "cópia profunda");
    hair_free(&cp);
    for (int t = 0; t < HMOD_COUNT; t++) hair_add_mod(&h, t);
    CHECK(h.mod_count == HMOD_COUNT && strcmp(h.mods[0].name, "Length") == 0, "modificadores com nomes do tipo");
    hair_add_mod(&h, HMOD_CLUMP);
    CHECK(strcmp(h.mods[HMOD_COUNT].name, "Clump.001") == 0, "nome único (Clump.001)");
    hair_move_mod(&h, HMOD_COUNT, -1);
    CHECK(h.mods[HMOD_COUNT - 1].type == HMOD_CLUMP && h.mod_active == HMOD_COUNT - 1, "mover modificador para cima");
    hair_remove_mod(&h, 0);
    CHECK(h.mod_count == HMOD_COUNT && h.mods[0].type == HMOD_CLUMP, "remover modificador");
    hair_free(&h);
}

static void test_hair_distribution(void) {
    printf("hair: distribuição das raízes\n");
    Scene s;
    scene_init_empty(&s);
    int sp = th_sphere(&s, 32, 16), ho;
    Hair* h = th_hair(&s, sp, HAIR_PRESET_EMPTY, &ho);
    CHECK(h && s.objects[ho].type == OBJ_HAIR && s.objects[ho].parent == sp && strcmp(h->surface, s.objects[sp].name) == 0,
          "Adicionar hair: objeto filho da superfície");
    const Mesh* m = th_rest(&s, h);
    h->count = 20000;
    hair_changed(h);
    struct HairRuntime* rt = hair_runtime(h, m);
    const HairChildren* ch = hair_runtime_children(rt);
    CHECK(ch && ch->count == 20000, "quantidade: %u raízes", ch ? ch->count : 0);
    // On the surface (the chords of a 32x16 sphere are inside the unit sphere by at most ~2%), even by area
    int top = 0;
    float rmin = 2.0f, rmax = 0.0f;
    for (uint32_t i = 0; ch && i < ch->count; i++) {
        const HairChild* c = &ch->c[i];
        float b1 = (float)(c->bary & 0xffff), b2 = (float)(c->bary >> 16);
        b1 /= 65535.0f, b2 /= 65535.0f;
        vec3 p = v3_add(v3_add(v3_scale(m->co[c->v[0]], 1 - b1 - b2), v3_scale(m->co[c->v[1]], b1)), v3_scale(m->co[c->v[2]], b2));
        float r = v3_len(p);
        rmin = fminf(rmin, r), rmax = fmaxf(rmax, r);
        top += p.z > 0.0f;
    }
    CHECK(rmin > 0.97f && rmax <= 1.0001f, "raízes na superfície (raio %.4f..%.4f)", rmin, rmax);
    CHECK(fabsf((float)top / 20000.0f - 0.5f) < 0.02f, "uniforme pela área (metade de cima: %.3f)", top / 20000.0f);
    // Deterministic, and the seed changes it
    HairChildren again;
    memset(&again, 0, sizeof again);
    hair_children_build(h, m, &again);
    CHECK(again.count == ch->count && memcmp(again.c, ch->c, sizeof *again.c * again.count) == 0, "mesma semente, mesma tabela");
    h->seed = 3;
    hair_children_build(h, m, &again);
    CHECK(again.count == ch->count && memcmp(again.c, ch->c, sizeof *again.c * again.count) != 0, "outra semente, outra tabela");
    h->seed = 0;
    // Density per square meter: the sphere's area (4 pi minus the chords)
    h->dist_mode = HAIR_DIST_DENSITY;
    h->density = 1000.0f;
    hair_children_build(h, m, &again);
    CHECK(again.count > 12000 && again.count < 12600, "densidade 1000/m² na esfera: %u raízes", again.count);
    CHECK(again.wanted == 0.0, "sem teto numa malha normal");
    {
        // The ceiling of a density (M9b): a vertex thrown far away (a damaged file) made one spike of thousands of m2
        // ask for the 50 million roots; the surface's typical triangles give the ceiling. Even meshes are never cut.
        float even[1000], spike[1000];
        for (int i = 0; i < 1000; i++) even[i] = 0.0125f, spike[i] = 0.0125f; // 12.5 m2
        for (int i = 0; i < 6; i++) spike[i] = 5000.0f;
        double ne = hair_density_ceiling(even, 1000, 3e6), ns = hair_density_ceiling(spike, 1000, 3e6);
        CHECK(fabs(ne - 37.5e6) < 1e3, "teto: malha regular com 37,5 milhões de raízes fica como pedida (%.0f)", ne);
        CHECK(ns == HAIR_ROOTS_MAX, "teto: com densidade enorme o máximo é 50 milhões (%.0f)", ns);
        double n2 = hair_density_ceiling(spike, 1000, 8000.0); // the sphere's 100 thousand roots, 240 million with the spike
        CHECK(n2 == HAIR_ROOTS_WARN, "teto: o espigão de uma malha de 100 mil raízes fica em 2 milhões, não 50 (%.0f)", n2);
        double n3 = hair_density_ceiling(spike, 6, 100.0);
        CHECK(fabs(n3 - 3e6) < 1.0, "teto: triângulos grandes iguais não são espigão (%.0f)", n3);
        double n4 = hair_density_ceiling(even, 1000, 1000.0);
        CHECK(fabs(n4 - 12500.0) < 1.0, "teto: abaixo de 2 milhões nada muda (%.0f)", n4);
        // the table itself: the sphere with one vertex 60 km away, as the stability fuzz left it
        Mesh* sm = (Mesh*)m;
        vec3 keep = sm->co[0];
        sm->co[0].z = 59805.0f;
        double t0 = tl_time_seconds();
        hair_children_build(h, m, &again);
        double dt = tl_time_seconds() - t0;
        CHECK(again.count <= (uint32_t)HAIR_ROOTS_WARN && again.wanted > 10e6,
              "esfera com um vértice a 60 km: %u raízes em %.2f s (a densidade pedia %.0f milhões)", again.count, dt, again.wanted * 1e-6);
        sm->co[0] = keep;
        hair_children_build(h, m, &again);
        CHECK(again.count > 12000 && again.count < 12600 && again.wanted == 0.0, "e de volta à malha normal: %u raízes", again.count);
    }
    // Poisson disk: no two roots closer than the minimum distance
    h->dist_mode = HAIR_DIST_COUNT;
    h->count = 5000;
    h->min_dist = 0.05f;
    hair_children_build(h, m, &again);
    float closest = 1e9f;
    vec3* p = malloc(sizeof *p * again.count);
    for (uint32_t i = 0; i < again.count; i++) {
        const HairChild* c = &again.c[i];
        float b1 = (c->bary & 0xffff) / 65535.0f, b2 = (c->bary >> 16) / 65535.0f;
        p[i] = v3_add(v3_add(v3_scale(m->co[c->v[0]], 1 - b1 - b2), v3_scale(m->co[c->v[1]], b1)), v3_scale(m->co[c->v[2]], b2));
    }
    for (uint32_t i = 0; i < again.count; i++)
        for (uint32_t j = i + 1; j < again.count; j++) closest = fminf(closest, v3_len(v3_sub(p[i], p[j])));
    free(p);
    CHECK(again.count > 1000 && again.count < 5000 && closest >= 0.0499f, "Poisson disk: %u raízes, a mais próxima a %.4f m",
          again.count, closest);
    h->min_dist = 0.0f;
    // Density mask: a vertex group with weight 1 on the upper half only
    Mesh* mm = &s.meshes[s.objects[sp].mesh];
    int g = mesh_vgroup_add(mm, "Top");
    for (uint32_t v = 0; v < mm->vert_count; v++) mm->vgroups[g].w[v] = mm->co[v].z > 0.01f ? 1.0f : 0.0f;
    mm->weight_revision++;
    snprintf(h->density_group, sizeof h->density_group, "Top");
    hair_children_build(h, m, &again);
    int below = 0;
    for (uint32_t i = 0; i < again.count; i++) {
        float z = m->co[again.c[i].v[0]].z + m->co[again.c[i].v[1]].z + m->co[again.c[i].v[2]].z;
        below += z < -0.2f;
    }
    CHECK(again.count > 1500 && again.count < 3000 && below == 0, "máscara pelo grupo: %u raízes, %d embaixo", again.count, below);
    h->density_invert = true;
    hair_children_build(h, m, &again);
    int above = 0;
    for (uint32_t i = 0; i < again.count; i++) above += m->co[again.c[i].v[0]].z > 0.2f;
    CHECK(above == 0 && again.count > 1500, "máscara invertida");
    hair_children_free(&again);
    scene_clear(&s);
}

// A surface with guides along the normals: the children interpolate them
static void test_hair_interpolation(void) {
    printf("hair: interpolação e modificadores\n");
    Scene s;
    scene_init_empty(&s);
    int sp = th_sphere(&s, 32, 16), ho;
    Hair* h = th_hair(&s, sp, HAIR_PRESET_EMPTY, &ho);
    const Mesh* m = th_rest(&s, h);
    CHECK(hair_grow_guides(h, m, 200, 0.3f, 6, -1.0f, 0.0f, 5u) == 200, "200 guias crescidas");
    h->count = 3000;
    hair_changed(h);
    vec3* pts = NULL;
    uint32_t n = th_strands(h, m, NULL, 8, false, &pts);
    CHECK(n == 3000, "3000 fios");
    // Straight guides along the normal: every child goes out ~radially, 0.3 long
    float worst_len = 0.0f, worst_dir = 0.0f, worst_root = 0.0f;
    for (uint32_t i = 0; i < n; i++) {
        vec3 r = pts[i * 9], t = pts[i * 9 + 8];
        float len = 0.0f;
        for (int j = 1; j < 9; j++) len += v3_len(v3_sub(pts[i * 9 + j], pts[i * 9 + j - 1]));
        worst_len = fmaxf(worst_len, fabsf(len - 0.3f));
        worst_dir = fmaxf(worst_dir, 1.0f - v3_dot(v3_norm(v3_sub(t, r)), v3_norm(r)));
        worst_root = fmaxf(worst_root, fabsf(v3_len(r) - 1.0f));
    }
    CHECK(worst_len < 0.01f && worst_dir < 0.01f && worst_root < 0.03f,
          "fios retos na direção da normal (comprimento ±%.4f, direção %.4f, raiz %.4f)", worst_len, worst_dir, worst_root);
    // Weights sum 1, guides exist
    const HairChildren* ch = hair_runtime_children(h->rt);
    bool wsum = true;
    for (uint32_t i = 0; i < ch->count && wsum; i++) {
        uint32_t s0 = (ch->c[i].w[0] & 0xffff) + (ch->c[i].w[0] >> 16) + (ch->c[i].w[1] & 0xffff) + (ch->c[i].w[1] >> 16);
        wsum = s0 == 65535 && ch->c[i].guide[0] < h->guides.count;
    }
    CHECK(wsum, "pesos das guias somam 1");
    // LENGTH: half
    HairMod* md = hair_add_mod(h, HMOD_LENGTH);
    md->p[0] = 0.5f;
    vec3* p2 = NULL;
    th_strands(h, m, NULL, 8, false, &p2);
    float l2 = 0.0f;
    for (int j = 1; j < 9; j++) l2 += v3_len(v3_sub(p2[j], p2[j - 1]));
    CHECK(fabsf(l2 - 0.15f) < 0.005f, "Comprimento 0,5: %.4f m", l2);
    free(p2);
    hair_remove_mod(h, 0);
    // TRIM: shorter, never under the minimum
    md = hair_add_mod(h, HMOD_TRIM);
    md->p[0] = 0.8f, md->p[1] = 0.5f;
    th_strands(h, m, NULL, 8, false, &p2);
    float lmin = 1.0f, lmax = 0.0f;
    for (uint32_t i = 0; i < n; i++) {
        float l = v3_len(v3_sub(p2[i * 9 + 8], p2[i * 9]));
        lmin = fminf(lmin, l), lmax = fmaxf(lmax, l);
    }
    CHECK(lmin > 0.3f * 0.5f - 0.01f && lmax < 0.31f && lmax - lmin > 0.05f, "Aparar: %.3f..%.3f m", lmin, lmax);
    free(p2);
    hair_remove_mod(h, 0);
    // CLUMP 1 with a sharp profile: every tip on its first guide's tip
    md = hair_add_mod(h, HMOD_CLUMP);
    md->p[0] = 1.0f, md->p[1] = 0.01f;
    th_strands(h, m, NULL, 8, false, &p2);
    const HairGuideTable* gt = hair_runtime_guides(h->rt);
    float clump = 0.0f;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t g0 = ch->c[i].guide[0];
        const float* gr = gt->f + (size_t)g0 * HAIR_GUIDE_STRIDE;
        vec3 gtip = v3(gr[0] + gr[8 + 3 * 15], gr[1] + gr[9 + 3 * 15], gr[2] + gr[10 + 3 * 15]);
        clump = fmaxf(clump, v3_len(v3_sub(p2[i * 9 + 8], gtip)));
    }
    CHECK(clump < 0.02f, "Agrupar 1: as pontas na ponta da guia (%.4f m)", clump);
    free(p2);
    hair_remove_mod(h, 0);
    // CURL, FRIZZ, NOISE, BRAID: bounded displacements, roots fixed
    int types[4] = { HMOD_CURL, HMOD_FRIZZ, HMOD_NOISE, HMOD_BRAID };
    float bound[4] = { 0.02f * 2.01f, 0.01f * 1.75f, 0.02f * 1.75f, 0.02f * 1.2f };
    for (int k = 0; k < 4; k++) {
        md = hair_add_mod(h, types[k]);
        if (types[k] == HMOD_CURL) md->p[0] = 0.02f;
        th_strands(h, m, NULL, 8, false, &p2);
        float off = 0.0f, root = 0.0f, any = 0.0f;
        for (uint32_t i = 0; i < n; i++) {
            root = fmaxf(root, v3_len(v3_sub(p2[i * 9], pts[i * 9])));
            for (int j = 0; j < 9; j++) {
                float d = v3_len(v3_sub(p2[i * 9 + j], pts[i * 9 + j]));
                off = fmaxf(off, d);
                any += d;
            }
        }
        CHECK(root < 1e-5f && off <= bound[k] && any > 1e-3f, "%s: raiz parada, deslocamento até %.4f m (limite %.4f)",
              hair_mod_type_name(types[k]), off, bound[k]);
        free(p2);
        hair_remove_mod(h, 0);
    }
    // The display fraction draws the first children
    h->display_fraction = 0.25f;
    vec3* p4 = NULL;
    uint32_t n4 = th_strands(h, m, NULL, 8, true, &p4);
    CHECK(n4 == 750 && memcmp(p4, pts, sizeof *p4 * 9 * n4) == 0, "fração exibida: os primeiros %u fios", n4);
    free(p4);
    h->display_fraction = 1.0f;
    // Deformation: the whole surface turned and moved, the strands go along
    mat4 xf = mat4_mul(mat4_translate(v3(1, 2, 3)), mat4_rot_axis(v3_norm(v3(1, 1, 0)), 0.7f));
    vec3* def = malloc(sizeof *def * m->vert_count);
    for (uint32_t v = 0; v < m->vert_count; v++) def[v] = mat4_mul_point(xf, m->co[v]);
    vec3* pd = NULL;
    th_strands(h, m, def, 8, false, &pd);
    float worst = 0.0f;
    for (uint32_t i = 0; i < n * 9; i++) worst = fmaxf(worst, v3_len(v3_sub(pd[i], mat4_mul_point(xf, pts[i]))));
    CHECK(worst < 2e-4f, "superfície girada e movida: fios acompanham (%.2e m)", worst);
    free(pd);
    // Guides only (no children): the guides themselves
    h->children = false;
    hair_changed(h);
    vec3* pg = NULL;
    uint32_t ng = th_strands(h, m, NULL, 5, false, &pg);
    CHECK(ng == 200 && v3_len(v3_sub(pg[0], h->guides.pts[0])) < 1e-4f && v3_len(v3_sub(pg[5], h->guides.pts[5])) < 1e-4f,
          "sem filhos: as guias são o hair");
    free(pg);
    h->children = true;
    hair_changed(h);
    free(def);
    free(pts);
    scene_clear(&s);
}

static void test_hair_instances(void) {
    printf("hair: espalhar objetos\n");
    Scene s;
    scene_init_empty(&s);
    int plane = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    int a = scene_add_primitive(&s, PRIM_CUBE, v3(5, 0, 0));
    int b = scene_add_primitive(&s, PRIM_CONE, v3(8, 0, 0));
    scene_deselect_all(&s);
    s.objects[a].selected = s.objects[b].selected = true;
    s.objects[plane].selected = true;
    int ho;
    Hair* h = th_hair(&s, plane, HAIR_PRESET_SCATTER, &ho);
    CHECK(h && h->kind == HAIR_INSTANCES && h->inst_count == 2, "Espalhar: os selecionados são instanciados (%d)", h ? h->inst_count : -1);
    const Mesh* m = th_rest(&s, h);
    h->count = 1000;
    h->inst_scale = 0.5f;
    h->inst_scale_random = 0.5f;
    h->inst_rot_random = 0.0f; // the preset tilts them 10 degrees
    hair_changed(h);
    hair_runtime(h, m);
    float* mats = NULL;
    uint32_t start[HAIR_MAX_INSTANCE_OBJECTS + 1];
    uint32_t n = hair_eval_instances(h, m, NULL, false, &mats, start);
    CHECK(n == 1000 && start[0] == 0 && start[2] == 1000 && start[1] > 350 && start[1] < 650, "1000 instâncias em 2 grupos (%u)", start[1]);
    float smin = 1e9f, smax = 0.0f, up = 1.0f, zoff = 0.0f;
    for (uint32_t i = 0; i < n; i++) {
        const float* r = mats + i * 12;
        vec3 z = v3(r[2], r[6], r[10]);
        float sc = v3_len(z);
        smin = fminf(smin, sc), smax = fmaxf(smax, sc);
        up = fminf(up, z.z / sc);
        zoff = fmaxf(zoff, fabsf(r[11]));
    }
    CHECK(smin >= 0.25f - 1e-4f && smax <= 0.5f + 1e-4f && up > 0.999f && zoff < 1e-6f,
          "escala 0,25..0,5 (%.3f..%.3f), alinhadas à normal do plano, no plano", smin, smax);
    free(mats);
    // Poisson disk keeps them apart
    h->min_dist = 0.2f;
    hair_changed(h);
    hair_runtime(h, m);
    n = hair_eval_instances(h, m, NULL, false, &mats, start);
    float closest = 1e9f;
    for (uint32_t i = 0; i < n; i++)
        for (uint32_t j = i + 1; j < n; j++) {
            float dx = mats[i * 12 + 3] - mats[j * 12 + 3], dy = mats[i * 12 + 7] - mats[j * 12 + 7];
            closest = fminf(closest, sqrtf(dx * dx + dy * dy));
        }
    CHECK(n > 20 && n < 200 && closest >= 0.199f, "distância mínima 0,2: %u instâncias, a mais próxima a %.3f", n, closest);
    free(mats);
    scene_clear(&s);
}

static vec3 th_force_wind(void* user, vec3 pos, vec3 vel) {
    (void)user, (void)pos, (void)vel;
    return v3(5.0f, 0.0f, 0.0f);
}

static void test_hair_dynamics(void) {
    printf("hair: dinâmica\n");
    CHECK(hair_solver_find("spring") != NULL && hair_solver_count() >= 1, "solver de mola registrado");
    static const HairSolver dummy = { "test-dummy", "x", NULL, NULL, NULL, NULL, NULL };
    CHECK(hair_solver_register(&dummy) && !hair_solver_register(&dummy) && hair_solver_find("test-dummy") == &dummy,
          "registrar um solver (nome repetido recusado)");
    Scene s;
    scene_init_empty(&s);
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0)), ho;
    Hair* h = th_hair(&s, pl, HAIR_PRESET_EMPTY, &ho);
    const Mesh* m = th_rest(&s, h);
    hair_grow_guides(h, m, 10, 0.5f, 8, -1.0f, 0.3f, 3u); // leaning a little: straight up they would balance
    h->children = false;
    h->dyn.on = true;
    h->dyn.stiffness = 0.0f;
    h->dyn.damping = 0.02f;
    h->dyn.bend = 0.0f; // a limp strand (the strand solver's bending would hold the lean)
    h->dyn.collide_surface = false; // it falls through the plane (the own surface is tested apart)
    hair_changed(h);
    float z0 = 0.0f;
    for (uint32_t c = 0; c < h->guides.count; c++) z0 += h->guides.pts[h->guides.start[c + 1] - 1].z;
    for (int f = 1; f <= 24; f++) {
        s.frame_current = f;
        scene_evaluate(&s, -1);
    }
    const HairGuideTable* gt = hair_runtime_guides(h->rt);
    float z1 = 0.0f, worst_len = 0.0f;
    for (uint32_t c = 0; c < gt->count; c++) {
        const float* r = gt->f + (size_t)c * HAIR_GUIDE_STRIDE;
        z1 += r[2] + r[8 + 3 * 15 + 2];
        float len = 0.0f;
        for (int i = 1; i < HAIR_GUIDE_SAMPLES; i++) {
            const float *a = r + 8 + 3 * (i - 1), *b = r + 8 + 3 * i;
            len += sqrtf((b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]) + (b[2] - a[2]) * (b[2] - a[2]));
        }
        worst_len = fmaxf(worst_len, fabsf(len - 0.5f) / 0.5f);
    }
    CHECK(z1 < z0 - 1.0f, "a gravidade derruba as pontas (soma z %.3f -> %.3f)", z0, z1);
    CHECK(worst_len < 0.05f, "comprimento das guias mantido (%.1f%%)", worst_len * 100.0f);
    // Back to the first frame: the rest shape
    s.frame_current = 1;
    scene_evaluate(&s, -1);
    gt = hair_runtime_guides(h->rt);
    float rest_tip = h->guides.pts[h->guides.start[1] - 1].z - h->guides.pts[0].z;
    float tip = gt->f[8 + 3 * 15 + 2];
    CHECK(fabsf(tip - rest_tip) < 1e-4f, "volta ao quadro inicial: forma de repouso (%.4f, %.4f)", tip, rest_tip);
    // Off: the guides again
    h->dyn.on = false;
    scene_evaluate(&s, -1);
    gt = hair_runtime_guides(h->rt);
    CHECK(fabsf(gt->f[8 + 3 * 15 + 2] - rest_tip) < 1e-4f, "dinâmica desligada: guias de repouso");
    // External force through the interface (physics.h's fields later): wind along +X
    snprintf(h->dyn.solver, sizeof h->dyn.solver, "strand"); // the per substep callbacks (the realistic solver reads the world)
    HairSim* sim = NULL;
    uint32_t np = h->guides.pt_count;
    HairSimEnv env = { v3(0.0f, 0.0f, -9.81f), th_force_wind, NULL, NULL, NULL, 0.001f };
    hair_sim_update(&sim, &h->dyn, &h->guides, h->guides.pts, 1, 1, 24.0f, mat4_identity(), &env);
    for (int f = 2; f <= 12; f++)
        hair_sim_update(&sim, &h->dyn, &h->guides, h->guides.pts, f, 1, 24.0f, mat4_identity(), &env);
    const vec3* sp = hair_sim_points(sim);
    float dx = 0.0f;
    for (uint32_t c = 0; c < h->guides.count; c++) {
        uint32_t t = h->guides.start[c + 1] - 1;
        dx += sp[t].x - h->guides.pts[t].x;
    }
    CHECK(np > 0 && dx > 0.5f, "força externa (vento +X) desloca as pontas (%.3f)", dx);
    hair_sim_free(sim);
    scene_clear(&s);
}

// After `frames` frames of dynamics (scene_evaluate): the sum of the guides' tip x and their lowest point.
static void th_sim_tips(Scene* s, Hair* h, int frames, float* sum_x, float* min_z) {
    for (int f = 1; f <= frames; f++) {
        s->frame_current = f;
        scene_evaluate(s, -1);
    }
    const HairGuideTable* gt = hair_runtime_guides(h->rt);
    *sum_x = 0.0f, *min_z = 1e9f;
    for (uint32_t c = 0; gt && c < gt->count; c++) {
        const float* r = gt->f + (size_t)c * HAIR_GUIDE_STRIDE;
        for (int i = 1; i < HAIR_GUIDE_SAMPLES; i++) {
            const float* q = r + 8 + 3 * i; // relative to the root
            vec3 p = v3(r[0] + q[0], r[1] + q[1], r[2] + q[2]);
            *min_z = fminf(*min_z, p.z);
        }
        *sum_x += r[0] + r[8 + 3 * (HAIR_GUIDE_SAMPLES - 1)];
    }
}

// The scene's physics (physics.h) reaching the hair dynamics: gravity, a collider under the hair and a wind field.
static void test_hair_physics(void) {
    printf("hair: física da cena (physics.h)\n");
    Scene s;
    scene_init_empty(&s);
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0)), ho;
    Hair* h = th_hair(&s, pl, HAIR_PRESET_EMPTY, &ho);
    const Mesh* m = th_rest(&s, h);
    hair_grow_guides(h, m, 30, 0.5f, 8, -1.0f, 0.3f, 3u);
    h->children = false;
    h->dyn.on = true;
    h->dyn.stiffness = 0.0f;
    h->dyn.damping = 0.05f;
    h->dyn.bend = 0.0f;
    h->dyn.collide_surface = false; // the scene's colliders only (the own surface is tested apart)
    hair_changed(h);
    float x0, zmin0, x1, zmin1;
    th_sim_tips(&s, h, 1, &x0, &zmin0);
    // No gravity in the scene: nothing falls
    s.use_gravity = false;
    th_sim_tips(&s, h, 24, &x1, &zmin1);
    CHECK(zmin1 > 0.02f, "sem a gravidade da cena as guias não caem (z mín. %.3f)", zmin1);
    s.use_gravity = true;
    // Gravity through the plane: without collision the hair falls through the surface
    th_sim_tips(&s, h, 36, &x1, &zmin1);
    CHECK(zmin1 < -0.1f, "sem colisão as guias atravessam a superfície (z mín. %.3f)", zmin1);
    // A ground under the surface collides (its Collision modifier): the hair rests on it, also past the surface's edges
    int ground = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[ground].scale = v3(10.0f, 10.0f, 1.0f);
    mods_add(&s, ground, MOD_COLLISION);
    CHECK(s.objects[ground].collision.use, "modificador Collision liga a colisão");
    float zc;
    th_sim_tips(&s, h, 36, &x1, &zc);
    CHECK(zc > -0.01f, "com colisão as guias ficam sobre a superfície (z mín. %.4f)", zc);
    // A wind field along +X pushes the tips (the scene's force fields)
    s.use_gravity = false;
    mods_remove(&s, mods_find(&s, ground, MOD_COLLISION));
    float xw0, xw1, zw;
    th_sim_tips(&s, h, 24, &xw0, &zw);
    Object* wind = scene_new_object(&s, OBJ_EMPTY, "Wind", v3(0, 0, 0));
    wind->rot = v3(0.0f, 1.5708f, 0.0f); // its Z along +X
    phys_field_defaults(&wind->field, FIELD_WIND);
    wind->field.strength = 20.0f;
    th_sim_tips(&s, h, 24, &xw1, &zw);
    CHECK(xw1 > xw0 + 1.0f, "campo de vento +X desloca as pontas (soma x %.3f -> %.3f)", xw0, xw1);
    scene_clear(&s);
}

// Mean tip offset (surface space, relative to the root) of the simulated guides along x, and the worst stretch.
static void th_tip_offset(Hair* h, float* mean_x, float* worst_stretch) {
    const HairGuideTable* gt = hair_runtime_guides(h->rt);
    *mean_x = 0.0f;
    if (worst_stretch) *worst_stretch = 0.0f;
    if (!gt || !gt->count) return;
    for (uint32_t c = 0; c < gt->count; c++) *mean_x += gt->f[(size_t)c * HAIR_GUIDE_STRIDE + 8 + 3 * (HAIR_GUIDE_SAMPLES - 1)];
    *mean_x /= (float)gt->count;
}

static float th_sim_stretch(const Hair* h) {
    const vec3* p = hair_sim_points(*hair_runtime_sim(h->rt));
    float worst = 0.0f;
    for (uint32_t c = 0; p && c < h->guides.count; c++)
        for (uint32_t i = h->guides.start[c] + 1; i < h->guides.start[c + 1]; i++) {
            float r = v3_len(v3_sub(h->guides.pts[i], h->guides.pts[i - 1])), l = v3_len(v3_sub(p[i], p[i - 1]));
            if (r > 1e-6f) worst = fmaxf(worst, l / r - 1.0f);
        }
    return worst;
}

static void th_eval_frame(Scene* s, int f) {
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

// The strand solver reacts to the object's own motion (world space), and gives the same result played, jumped to and
// caught up.
static void test_hair_inertia(void) {
    printf("hair: dinâmica com inércia (solver de fios)\n");
    Scene s;
    scene_init_empty(&s);
    s.use_gravity = false;
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0)), ho;
    Hair* h = th_hair(&s, pl, HAIR_PRESET_EMPTY, &ho);
    hair_grow_guides(h, th_rest(&s, h), 12, 0.5f, 8, -1.0f, 0.0f, 5u);
    h->children = false;
    h->dyn.on = true;
    snprintf(h->dyn.solver, sizeof h->dyn.solver, "strand");
    hair_changed(h);
    CHECK(hair_solver_find("strand") && hair_solver_find("strand")->world_space, "o solver de fios é em espaço do mundo");
    // The plane moves 1 m along +X between frames 10 and 14, then stops (keys)
    Object* o = &s.objects[pl];
    o->loc = v3(0, 0, 0);
    anim_key_object(&s, pl, 1, KEY_LOC, 0, 0);
    anim_key_object(&s, pl, 10, KEY_LOC, 0, 0);
    o->loc = v3(1, 0, 0);
    anim_key_object(&s, pl, 14, KEY_LOC, 0, 0);
    s.frame_start = 1, s.frame_end = 80;
    float lag = 0.0f, after = 0.0f, worst = 0.0f;
    for (int f = 1; f <= 80; f++) {
        th_eval_frame(&s, f);
        float x;
        th_tip_offset(h, &x, NULL);
        if (f == 13) lag = x;
        if (f == 80) after = x;
        worst = fmaxf(worst, th_sim_stretch(h));
    }
    CHECK(lag < -0.05f, "acelerar o objeto em +X deixa as pontas para trás (%.3f m)", lag);
    CHECK(fabsf(after) < 0.25f * fabsf(lag), "parado, o cabelo volta à forma (%.3f m)", after);
    CHECK(worst <= h->dyn.stretch + 0.01f, "limite de esticamento (%.2f%%)", worst * 100.0f);
    // The same simulation from the frame cache and by catching up
    const HairGuideTable* gt = hair_runtime_guides(h->rt);
    size_t nf = (size_t)gt->count * HAIR_GUIDE_STRIDE;
    float* seq30 = malloc(sizeof(float) * nf);
    float* seq80 = malloc(sizeof(float) * nf);
    memcpy(seq80, gt->f, sizeof(float) * nf);
    for (int f = 1; f <= 30; f++) th_eval_frame(&s, f); // back to 1 resets, then plays (the cache gives the same)
    memcpy(seq30, hair_runtime_guides(h->rt)->f, sizeof(float) * nf);
    CHECK(hair_sim_cached_frames(*hair_runtime_sim(h->rt)) >= 80, "cache por quadro (%d quadros)",
          hair_sim_cached_frames(*hair_runtime_sim(h->rt)));
    // A jump on the timeline to a cached frame
    scene_hair_catch_up(&s, 80);
    th_eval_frame(&s, 80);
    CHECK(memcmp(hair_runtime_guides(h->rt)->f, seq80, sizeof(float) * nf) == 0, "pular para um quadro do cache = tocado");
    // A new simulation (settings changed and back): jumping to 30 catches up from the first frame
    h->dyn.damping += 0.01f;
    th_eval_frame(&s, 30);
    h->dyn.damping -= 0.01f;
    th_eval_frame(&s, 5); // a reset mid-timeline is not from the start: not cached
    int caught = scene_hair_catch_up(&s, 30);
    th_eval_frame(&s, 30);
    CHECK(caught == 29 && memcmp(hair_runtime_guides(h->rt)->f, seq30, sizeof(float) * nf) == 0,
          "pular sem cache avalia os quadros do meio: igual ao tocado (%d quadros)", caught);
    // Inertia 0: the hair rides along rigidly (no lag)
    h->dyn.inertia = 0.0f;
    float lag0 = 0.0f;
    for (int f = 1; f <= 13; f++) th_eval_frame(&s, f);
    th_tip_offset(h, &lag0, NULL);
    CHECK(fabsf(lag0) < 0.2f * fabsf(lag), "inércia 0: acompanha o objeto (%.3f m)", lag0);
    free(seq30);
    free(seq80);
    scene_clear(&s);
}

// The strand solver keeps the strands out of their own surface (a sphere under gravity).
static void test_hair_self_collision(void) {
    printf("hair: colisão com a própria superfície\n");
    Scene s;
    scene_init_empty(&s);
    int sp = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0)), ho;
    Hair* h = th_hair(&s, sp, HAIR_PRESET_EMPTY, &ho);
    hair_grow_guides(h, th_rest(&s, h), 60, 0.8f, 10, -1.0f, 0.0f, 9u);
    h->children = false;
    h->dyn.on = true;
    h->dyn.stiffness = 0.0f;
    h->dyn.bend = 0.05f;
    hair_changed(h);
    float inside[2];
    for (int pass = 0; pass < 2; pass++) {
        h->dyn.collide_surface = pass == 0;
        for (int f = 1; f <= 40; f++) th_eval_frame(&s, f);
        const vec3* p = hair_sim_points(*hair_runtime_sim(h->rt));
        float worst = 0.0f;
        for (uint32_t c = 0; c < h->guides.count; c++)
            for (uint32_t i = h->guides.start[c] + 1; i < h->guides.start[c + 1]; i++)
                worst = fmaxf(worst, 0.97f - v3_len(p[i])); // the UV sphere's faces are a little inside radius 1
        inside[pass] = worst;
        if (pass == 0) {
            float dl = 0.0f;
            for (uint32_t c = 0; c < h->guides.count; c++)
                for (uint32_t i = h->guides.start[c] + 1; i < h->guides.start[c + 1]; i++) {
                    float r = v3_len(v3_sub(h->guides.pts[i], h->guides.pts[i - 1])), l = v3_len(v3_sub(p[i], p[i - 1]));
                    dl = fmaxf(dl, fabsf(l / r - 1.0f));
                }
            CHECK(dl < 0.1f, "comprimentos mantidos sobre a superfície (%.1f%%)", dl * 100.0f);
        }
    }
    CHECK(inside[0] < 0.01f, "com a colisão as guias ficam fora da esfera (%.4f m dentro)", inside[0]);
    CHECK(inside[1] > 0.1f, "sem ela atravessam (%.3f m dentro)", inside[1]);
    scene_clear(&s);
}

static void test_hair_scene(void) {
    printf("hair: cena e arquivo .tlend v37 e v41\n");
    Scene s;
    scene_init_empty(&s);
    int sp = th_sphere(&s, 16, 8), ho;
    Hair* h = th_hair(&s, sp, HAIR_PRESET_FUR, &ho);
    CHECK(h && h->guides.count >= 50 && h->mod_count == 3 && h->dist_mode == HAIR_DIST_DENSITY, "Pelagem: guias e modificadores");
    h->dyn.on = true;
    h->dyn.stiffness = 0.33f;
    h->dyn.bend = 0.7f, h->dyn.inertia = 0.4f, h->dyn.collide_surface = false, h->dyn.collide_distance = 0.01f;
    snprintf(h->dyn.solver, sizeof h->dyn.solver, "strand");
    h->mat_mode = HAIR_MAT_SURFACE_COLOR;
    h->segments_view = 6;
    h->display_fraction = 0.5f;
    snprintf(h->density_group, sizeof h->density_group, "Grupo com espaço");
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(3, 0, 0));
    snprintf(h->inst_objects[0], TL_HAIR_NAME_LEN, "%s", s.objects[cube].name);
    h->inst_count = 1;
    h->mods[1].show_render = false;
    // Rename: the surface and the instanced object follow
    scene_rename_object(&s, sp, "Cabeça");
    scene_rename_object(&s, cube, "Pedra");
    CHECK(strcmp(h->surface, "Cabeça") == 0 && strcmp(h->inst_objects[0], "Pedra") == 0, "renomear leva a superfície e o objeto");
    // Duplicate: its own hair data; Alt+D: shared
    scene_select_only(&s, ho);
    CHECK(scene_duplicate_selected(&s) == 1, "duplicar o objeto hair");
    int dup = s.active;
    Hair* hd = object_hair(&s, &s.objects[dup]);
    h = object_hair(&s, &s.objects[ho]);
    CHECK(hd && hd != h && hd->guides.count == h->guides.count && hd->guides.pts != h->guides.pts, "Shift+D copia os dados do hair");
    scene_select_only(&s, ho);
    scene_duplicate_selected_ex(&s, true);
    CHECK(s.objects[s.active].hair == s.objects[ho].hair && h->refcount == 2, "Alt+D compartilha os dados");
    scene_select_only(&s, s.active);
    int freed[4];
    scene_delete_selected(&s, freed, 4);
    h = object_hair(&s, &s.objects[ho]);
    CHECK(h && h->used && h->refcount == 1, "apagar a cópia ligada mantém os dados");
    // Save and open
    char path[512];
    snprintf(path, sizeof path, "%s", "test_hair_v37.tlend");
    char err[256] = "";
    View3D v;
    view3d_init(&v);
    bool saved = scene_save_file(&s, &v, path, err, sizeof err);
    Scene l;
    scene_init_empty(&l);
    bool loaded = saved && scene_load_file(&l, &v, path, err, sizeof err);
    CHECK(saved && loaded, "salvar e abrir v37 (%s)", err);
    int lo = -1;
    for (int i = 0; i < l.object_count; i++)
        if (l.objects[i].type == OBJ_HAIR && strcmp(l.objects[i].name, s.objects[ho].name) == 0) lo = i;
    const Hair* lh = lo >= 0 ? object_hair_c(&l, &l.objects[lo]) : NULL;
    h = object_hair(&s, &s.objects[ho]);
    bool same = lh && lh->guides.count == h->guides.count && lh->guides.pt_count == h->guides.pt_count &&
                memcmp(lh->guides.start, h->guides.start, sizeof *h->guides.start * (h->guides.count + 1)) == 0;
    float pd = 0.0f;
    for (uint32_t i = 0; same && i < h->guides.pt_count; i++) pd = fmaxf(pd, v3_len(v3_sub(lh->guides.pts[i], h->guides.pts[i])));
    for (uint32_t c = 0; same && c < h->guides.count; c++)
        same = lh->guides.tri[c] == h->guides.tri[c] && lh->guides.bary[c][0] == h->guides.bary[c][0];
    CHECK(same && pd == 0.0f, "guias iguais depois de abrir");
    CHECK(lh && lh->mod_count == h->mod_count && !lh->mods[1].show_render && lh->mods[0].p[1] == h->mods[0].p[1] &&
              strcmp(lh->mods[2].name, h->mods[2].name) == 0,
          "modificadores iguais");
    CHECK(lh && lh->dyn.on && lh->dyn.stiffness == 0.33f && strcmp(lh->dyn.solver, "strand") == 0 && lh->dyn.bend == 0.7f &&
              lh->dyn.inertia == 0.4f && !lh->dyn.collide_surface && lh->dyn.collide_distance == 0.01f &&
              lh->mat_mode == HAIR_MAT_SURFACE_COLOR && lh->segments_view == 6 &&
              lh->display_fraction == 0.5f && strcmp(lh->density_group, "Grupo com espaço") == 0 &&
              strcmp(lh->surface, "Cabeça") == 0 && lh->inst_count == 1 && strcmp(lh->inst_objects[0], "Pedra") == 0 &&
              lh->dist_mode == HAIR_DIST_DENSITY && lh->density == h->density,
          "ajustes iguais (dinâmica e a do v41, material, exibição, máscara, superfície, instâncias)");
    CHECK(lo >= 0 && l.objects[lo].parent >= 0 && strcmp(l.objects[l.objects[lo].parent].name, "Cabeça") == 0,
          "o hair continua filho da superfície");
    // Ctrl+C / Ctrl+V of the surface and its hair: the copy has its own hair on the pasted surface (renamed .001)
    {
        bool* mask = calloc((size_t)l.object_count, sizeof *mask);
        mask[lo] = true;
        mask[l.objects[lo].parent] = true;
        Scene buf;
        bool ex = scene_extract_objects(&l, mask, &buf);
        int before = l.object_count;
        bool merged = ex && io_scene_merge(&l, &buf, NULL);
        scene_clear(&buf);
        free(mask);
        int pasted = -1;
        for (int i = before; i < l.object_count; i++)
            if (l.objects[i].type == OBJ_HAIR) pasted = i;
        const Hair* ph = pasted >= 0 ? object_hair_c(&l, &l.objects[pasted]) : NULL;
        const Hair* oh = object_hair_c(&l, &l.objects[lo]);
        CHECK(merged && ph && ph != oh && ph->guides.count == oh->guides.count && strcmp(ph->surface, "Cabeça.001") == 0 &&
                  hair_surface_object(&l, ph) >= before,
              "copiar e colar: hair próprio na superfície colada (%s)", ph ? ph->surface : "-");
    }
    scene_clear(&l);
    remove(path);
    scene_clear(&s);
}


// The render: ribbons (2 triangles per segment) and instances, the CPU and the GPU path tracers alike
static void test_hair_render(void) {
    printf("hair: render (fitas e instâncias, CPU × GPU)\n");
    Scene s;
    scene_init_empty(&s);
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
    s.render.world_strength = 1.0f;
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0)), ho;
    Hair* h = th_hair(&s, pl, HAIR_PRESET_EMPTY, &ho);
    const Mesh* m = th_rest(&s, h);
    hair_grow_guides(h, m, 40, 0.3f, 6, -1.0f, 0.6f, 21u);
    h->count = 3000;
    h->radius_root = 0.004f;
    h->radius_tip = 0.001f;
    h->segments_render = 6;
    h->color[0] = 0.05f, h->color[1] = 0.02f, h->color[2] = 0.01f;
    hair_changed(h);
    scene_evaluate(&s, -1);
    RenderCamera cam = cam_down(v3(0, 0, 4), 1.1f, 96, 96);
    RenderScene rs;
    char err[256] = "";
    bool ok = render_scene_build_ex(&s, &cam, 4, &rs, err, sizeof err);
    CHECK(ok && rs.ntris == 2 + 3000 * 6 * 2, "triângulos: plano + 3000 fios × 6 segmentos × 2 (%u)", ok ? rs.ntris : 0);
    if (ok) render_scene_free(&rs);
    float* a = cpu_image(&s, &cam, 64);
    float* b = gpu_image(&s, &cam, 64, NULL);
    s.objects[ho].hide_render = true;
    float* c = cpu_image(&s, &cam, 64);
    s.objects[ho].hide_render = false;
    float ma = a ? image_mean(a, 96, 96) : -1, mb = b ? image_mean(b, 96, 96) : -1, mc = c ? image_mean(c, 96, 96) : -1;
    CHECK(a && c && ma < mc * 0.9f, "o hair escuro aparece por cima do plano (média %.4f, sem hair %.4f)", ma, mc);
    if (a && b) CHECK(fabsf(ma - mb) <= 0.02f * ma, "CPU %.4f × GPU %.4f", ma, mb);
    free(a), free(b), free(c);
    // Instances: a cube scattered 50 times adds 50 × its triangles
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(5, 0, 0));
    h->kind = HAIR_INSTANCES;
    h->count = 50;
    h->inst_scale = 0.05f;
    snprintf(h->inst_objects[0], TL_HAIR_NAME_LEN, "%s", s.objects[cube].name);
    h->inst_count = 1;
    hair_changed(h);
    scene_evaluate(&s, -1);
    ok = render_scene_build_ex(&s, &cam, 4, &rs, err, sizeof err);
    uint32_t cube_tris = s.meshes[s.objects[cube].mesh].tri_count;
    CHECK(ok && rs.ntris == 2 + cube_tris + 50 * cube_tris, "instâncias: 50 cubos no render (%u triângulos)", ok ? rs.ntris : 0);
    if (ok) render_scene_free(&rs);
    scene_clear(&s);
}

// --- Grooming brushes ---

// A top view of the XY plane: 100 px per meter, 400 x 400 px
static HairStrokeView th_view(void) {
    HairStrokeView v;
    mat4 view = mat4_look_at(v3(0, 0, 5), v3(0, 0, 0), v3(0, 1, 0));
    mat4 proj = mat4_ortho(-2, 2, -2, 2, 0.1f, 100.0f);
    v.viewproj = mat4_mul(proj, view);
    mat4_inverse(v.viewproj, &v.inv_viewproj);
    v.width = v.height = 400.0f;
    v.world = mat4_identity();
    return v;
}

static void th_screen(const HairStrokeView* v, vec3 p, float* x, float* y) {
    vec4 c = mat4_mul_v4(v->viewproj, (vec4){ p.x, p.y, p.z, 1.0f });
    *x = (c.x / c.w * 0.5f + 0.5f) * v->width;
    *y = (c.y / c.w * 0.5f + 0.5f) * v->height;
}

static float th_curve_len(const HairGuides* g, uint32_t c) { return guides_length(g, c); }

// A plane (4 x 4 m, so the brush has room) with a grid of upright guides
static Hair* th_groom_scene(Scene* s, int* plane) {
    scene_init_empty(s);
    int pl = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    Mesh* m = &s->meshes[s->objects[pl].mesh];
    for (uint32_t v = 0; v < m->vert_count; v++) m->co[v] = v3_scale(m->co[v], 2.0f);
    mesh_rebuild(m);
    *plane = pl;
    int ho;
    Hair* h = th_hair(s, pl, HAIR_PRESET_EMPTY, &ho);
    h->children = false;
    for (int i = 0; i < 9; i++) {
        vec3 root = v3((float)(i % 3) - 1.0f, (float)(i / 3) - 1.0f, 0.0f);
        vec3 p[5];
        for (int k = 0; k < 5; k++) p[k] = v3_add(root, v3(0, 0, 0.1f * k));
        uint32_t tri;
        float bary[2], uv[2] = { 0, 0 };
        hair_closest_on_mesh(m, root, &tri, bary);
        guides_add(&h->guides, p, 5, tri, bary, uv);
    }
    hair_changed(h);
    return h;
}

static void test_hair_sculpt(void) {
    printf("hair: pincéis de grooming\n");
    Scene s;
    int pl;
    Hair* h = th_groom_scene(&s, &pl);
    const Mesh* m = th_rest(&s, h);
    HairStrokeView v = th_view();
    HairBrush b;
    float cx, cy, tx, ty;
    th_screen(&v, v3(0, 0, 0.4f), &cx, &cy); // the tip of the middle guide
    // Comb: 30 px to the right moves the middle tips along +X (in screen), roots and lengths stay
    hair_brush_defaults(&b, HBRUSH_COMB);
    b.radius = 40.0f;
    int r = hair_sculpt_dab(h, m, NULL, &b, &v, cx + 30, cy, cx, cy, 1);
    th_screen(&v, h->guides.pts[4 * 5 + 4], &tx, &ty);
    CHECK(r == HDAB_SHAPES && tx > cx + 5.0f && fabsf(ty - cy) < 2.0f, "Pentear: a ponta vai com o mouse (%.1f px)", tx - cx);
    CHECK(fabsf(th_curve_len(&h->guides, 4) - 0.4f) < 1e-4f && v3_len(h->guides.pts[4 * 5]) < 1e-6f,
          "Pentear mantém o comprimento e a raiz");
    CHECK(v3_len(v3_sub(h->guides.pts[0 * 5 + 4], v3(-1, -1, 0.4f))) < 1e-6f, "guias longe do pincel ficam");
    // Smooth undoes a kink: a zigzag guide gets straighter, same length
    for (int k = 1; k < 5; k++) h->guides.pts[4 * 5 + k] = v3((k & 1) ? 0.05f : -0.05f, 0, 0.1f * k);
    float len0 = th_curve_len(&h->guides, 4);
    hair_brush_defaults(&b, HBRUSH_SMOOTH);
    b.radius = 60.0f, b.strength = 1.0f;
    th_screen(&v, v3(0, 0, 0), &cx, &cy);
    float kink0 = fabsf(h->guides.pts[4 * 5 + 2].x - h->guides.pts[4 * 5 + 1].x);
    hair_sculpt_dab(h, m, NULL, &b, &v, cx, cy, cx, cy, 1);
    float kink1 = fabsf(h->guides.pts[4 * 5 + 2].x - h->guides.pts[4 * 5 + 1].x);
    CHECK(kink1 < kink0 * 0.8f && fabsf(th_curve_len(&h->guides, 4) - len0) < 1e-4f, "Suavizar: dobra %.3f -> %.3f", kink0, kink1);
    // Grow and Shrink
    for (int k = 0; k < 5; k++) h->guides.pts[4 * 5 + k] = v3(0, 0, 0.1f * k);
    hair_brush_defaults(&b, HBRUSH_GROW);
    b.strength = 1.0f;
    hair_sculpt_dab(h, m, NULL, &b, &v, cx, cy, cx, cy, 1);
    float lg = th_curve_len(&h->guides, 4);
    b.invert = true;
    hair_sculpt_dab(h, m, NULL, &b, &v, cx, cy, cx, cy, 1);
    hair_sculpt_dab(h, m, NULL, &b, &v, cx, cy, cx, cy, 1);
    float ls = th_curve_len(&h->guides, 4);
    CHECK(lg > 0.43f && ls < lg - 0.05f && fabsf(th_curve_len(&h->guides, 0) - 0.4f) < 1e-6f, "Crescer %.3f, Encolher %.3f", lg, ls);
    // Pinch: the tips of the neighbors move toward the brush center (a radius over all of them)
    hair_brush_defaults(&b, HBRUSH_PINCH);
    b.radius = 200.0f, b.strength = 1.0f;
    vec3 t1 = h->guides.pts[1 * 5 + 4];
    float d0 = sqrtf(t1.x * t1.x + t1.y * t1.y);
    hair_sculpt_dab(h, m, NULL, &b, &v, cx, cy, cx, cy, 1);
    t1 = h->guides.pts[1 * 5 + 4];
    float d1 = sqrtf(t1.x * t1.x + t1.y * t1.y);
    CHECK(d1 < d0 - 0.001f && fabsf(th_curve_len(&h->guides, 1) - 0.4f) < 1e-4f, "Pinçar aproxima as pontas (%.4f -> %.4f)", d0, d1);
    // Puff: a guide lying flat stands up
    for (int k = 0; k < 5; k++) h->guides.pts[4 * 5 + k] = v3(0.1f * k, 0, 0);
    hair_brush_defaults(&b, HBRUSH_PUFF);
    b.radius = 80.0f, b.strength = 1.0f;
    for (int i = 0; i < 5; i++) hair_sculpt_dab(h, m, NULL, &b, &v, cx, cy, cx, cy, 1);
    CHECK(h->guides.pts[4 * 5 + 4].z > 0.1f && fabsf(th_curve_len(&h->guides, 4) - 0.4f) < 1e-3f, "Inflar levanta a guia (z %.3f)",
          h->guides.pts[4 * 5 + 4].z);
    // Snake Hook: the tip follows the mouse, the root stays, the length too
    for (int k = 0; k < 5; k++) h->guides.pts[4 * 5 + k] = v3(0, 0, 0.1f * k);
    hair_brush_defaults(&b, HBRUSH_SNAKE_HOOK);
    b.radius = 20.0f;
    hair_sculpt_dab(h, m, NULL, &b, &v, cx, cy - 25, cx, cy, 1);
    th_screen(&v, h->guides.pts[4 * 5 + 4], &tx, &ty);
    CHECK(ty < cy - 5.0f && v3_len(h->guides.pts[4 * 5]) < 1e-6f && fabsf(th_curve_len(&h->guides, 4) - 0.4f) < 1e-4f,
          "Gancho puxa a ponta (%.1f px)", cy - ty);
    // Slide: the middle root goes 50 px right along the plane
    hair_brush_defaults(&b, HBRUSH_SLIDE);
    b.radius = 20.0f;
    hair_sculpt_dab(h, m, NULL, &b, &v, cx + 50, cy, cx, cy, 1);
    vec3 root = h->guides.pts[4 * 5];
    vec3 at = hair_surface_point(m, h->guides.tri[4], h->guides.bary[4], NULL, NULL);
    CHECK(root.x > 0.3f && fabsf(root.z) < 1e-5f && v3_len(v3_sub(root, at)) < 1e-4f, "Deslizar: a raiz anda no plano (x %.3f)", root.x);
    // Delete under the brush
    th_screen(&v, v3(-1, -1, 0.2f), &cx, &cy);
    hair_brush_defaults(&b, HBRUSH_DELETE);
    b.radius = 20.0f;
    r = hair_sculpt_dab(h, m, NULL, &b, &v, cx, cy, cx, cy, 1);
    CHECK(r == HDAB_TOPOLOGY && h->guides.count == 8 && h->guides.pts[0].x == 0.0f, "Apagar tira a guia do canto (%u)", h->guides.count);
    // Add with X symmetry: two curves, mirrored
    th_screen(&v, v3(1.5f, 0.3f, 0), &cx, &cy);
    hair_brush_defaults(&b, HBRUSH_ADD);
    b.symmetry_x = true;
    b.add_interpolate = false;
    b.add_length = 0.25f;
    r = hair_sculpt_dab(h, m, NULL, &b, &v, cx, cy, cx, cy, 77);
    uint32_t n = h->guides.count;
    vec3 a1 = h->guides.pts[h->guides.start[n - 2]], a2 = h->guides.pts[h->guides.start[n - 1]];
    CHECK(r == HDAB_TOPOLOGY && n == 10 && fabsf(a1.x - 1.5f) < 0.02f && fabsf(a2.x + 1.5f) < 0.02f && fabsf(a1.y - a2.y) < 1e-4f &&
              fabsf(th_curve_len(&h->guides, n - 1) - 0.25f) < 1e-4f,
          "Adicionar com simetria X: duas guias espelhadas (%.3f, %.3f)", a1.x, a2.x);
    // Density: no new root closer than its distance; Ctrl removes the close ones
    hair_brush_defaults(&b, HBRUSH_DENSITY);
    b.add_count = 30;
    b.radius = 100.0f;
    b.density_dist = 0.3f;
    th_screen(&v, v3(0.5f, 0.5f, 0), &cx, &cy);
    hair_sculpt_dab(h, m, NULL, &b, &v, cx, cy, cx, cy, 5);
    float closest = 1e9f;
    for (uint32_t c = 10; c < h->guides.count; c++)
        for (uint32_t e = 0; e < c; e++)
            closest = fminf(closest, v3_len(v3_sub(h->guides.pts[h->guides.start[c]], h->guides.pts[h->guides.start[e]])));
    CHECK(h->guides.count > 10 && closest >= 0.3f - 1e-4f, "Densidade: %u guias, a mais próxima a %.3f", h->guides.count, closest);
    b.invert = true;
    b.density_dist = 0.9f;
    uint32_t before = h->guides.count;
    hair_sculpt_dab(h, m, NULL, &b, &v, cx, cy, cx, cy, 5);
    CHECK(h->guides.count < before, "Densidade com Ctrl tira guias próximas (%u -> %u)", before, h->guides.count);
    scene_clear(&s);

    // On a posed surface: the brush works where the hair is seen, the guides keep their rest shapes
    h = th_groom_scene(&s, &pl);
    m = th_rest(&s, h);
    vec3* def = malloc(sizeof *def * m->vert_count);
    mat4 rot = mat4_rot_axis(v3(0, 0, 1), TL_PI * 0.5f); // turned a quarter around Z
    for (uint32_t i = 0; i < m->vert_count; i++) def[i] = mat4_mul_point(rot, m->co[i]);
    vec3 posed_tip = mat4_mul_point(rot, h->guides.pts[1 * 5 + 4]); // guide 1 at (0, -1) is posed at (1, 0)
    th_screen(&v, posed_tip, &cx, &cy);
    hair_brush_defaults(&b, HBRUSH_COMB);
    b.radius = 20.0f;
    hair_sculpt_dab(h, m, def, &b, &v, cx, cy - 30, cx, cy, 1);
    vec3 nt = mat4_mul_point(rot, h->guides.pts[1 * 5 + 4]);
    th_screen(&v, nt, &tx, &ty);
    CHECK(ty < cy - 5.0f && fabsf(tx - cx) < 3.0f && v3_len(v3_sub(h->guides.pts[5], v3(0, -1, 0))) < 1e-5f,
          "na superfície posada: o pente segue o mouse (%.1f px) e a raiz de repouso fica", cy - ty);
    free(def);
    // Holding the children through a stroke that adds guides
    h->children = true;
    h->count = 500;
    hair_changed(h);
    hair_runtime(h, m);
    hair_hold_children(h, true);
    uint64_t key = hair_runtime_children(h->rt)->key;
    hair_brush_defaults(&b, HBRUSH_ADD);
    hair_sculpt_dab(h, m, NULL, &b, &v, 200, 200, 200, 200, 9);
    hair_runtime(h, m);
    bool held = hair_runtime_children(h->rt)->key == key;
    hair_hold_children(h, false);
    hair_runtime(h, m);
    CHECK(held && hair_runtime_children(h->rt)->key != key, "a tabela dos filhos espera o fim do traço");
    scene_clear(&s);
}
// --- The realistic solver (hair_physics.c: the CPU reference here, the GPU in test_hair_physics_gpu) ---

// A head (a UV sphere of radius 0.5 at the origin) with `guides` strands of `len` grown along the normals of its upper
// part, simulated by the realistic solver (on the CPU unless gpu).
static Hair* th_head(Scene* s, int* head, int* obj, int guides, float len, int pts, float droop, bool gpu) {
    int sp = scene_add_uv_sphere(s, 32, 16, 0.5f, v3(0, 0, 0)), ho;
    Hair* h = th_hair(s, sp, HAIR_PRESET_EMPTY, &ho);
    hair_grow_guides(h, th_rest(s, h), guides, len, pts, 0.3f, droop, 21u);
    h->children = false;
    h->dyn.on = true;
    snprintf(h->dyn.solver, sizeof h->dyn.solver, "realistic");
    h->dyn.gpu = gpu;
    hair_changed(h);
    if (head) *head = sp;
    if (obj) *obj = ho;
    return h;
}

static const vec3* th_points(Hair* h) { return hair_sim_points(*hair_runtime_sim(h->rt)); }

// The worst depth of the simulated points inside a sphere of radius r at the surface's origin (the points are in the
// surface object's space), and whether every point is finite.
static float th_inside(Hair* h, float r, bool* finite) {
    const vec3* p = th_points(h);
    float worst = 0.0f;
    if (finite) *finite = p != NULL;
    for (uint32_t c = 0; p && c < h->guides.count; c++)
        for (uint32_t i = h->guides.start[c] + 1; i < h->guides.start[c + 1]; i++) {
            if (finite && !(fabsf(p[i].x) < 1e6f && fabsf(p[i].y) < 1e6f && fabsf(p[i].z) < 1e6f)) *finite = false;
            worst = fmaxf(worst, r - v3_len(p[i]));
        }
    return worst;
}

// The mean distance of the guides' tips (in the guide table: the surface's rest space) from their rest places.
static float th_tip_dev(Hair* h) {
    const HairGuideTable* gt = hair_runtime_guides(h->rt);
    float dev = 0.0f;
    for (uint32_t c = 0; gt && c < h->guides.count; c++) {
        const float* g = gt->f + (size_t)c * HAIR_GUIDE_STRIDE;
        const float* r = g + 8 + 3 * (HAIR_GUIDE_SAMPLES - 1);
        vec3 tip = v3(g[0] + r[0], g[1] + r[1], g[2] + r[2]);
        dev += v3_len(v3_sub(tip, h->guides.pts[h->guides.start[c + 1] - 1]));
    }
    return h->guides.count ? dev / (float)h->guides.count : 0.0f;
}

static void test_hair_realistic(void) {
    printf("hair: solver realista (CPU de referência)\n");
    const HairSolver* rs = hair_solver_find("realistic");
    CHECK(rs && rs->frame && rs->world_space, "solver realista registrado (quadro inteiro, espaço do mundo)");
    Hair dflt;
    hair_reset(&dflt);
    CHECK(strcmp(dflt.dyn.solver, "realistic") == 0, "o solver padrão de um hair novo é o realista");
    hair_free(&dflt);
    // Stability: long strands under gravity on a head, normal and very large steps, stay finite and keep their length
    for (int pass = 0; pass < 2; pass++) {
        Scene s;
        scene_init_empty(&s);
        Hair* h = th_head(&s, NULL, NULL, 60, 0.7f, 12, 1.5f, false);
        if (pass == 1) { // 6 frames a second, one substep, one iteration: the largest steps it would get
            s.fps = 6.0f;
            h->dyn.substeps = 1;
            h->dyn.iterations = 1;
        }
        bool finite = true;
        float stretch = 0.0f;
        for (int f = 1; f <= 120 && finite; f++) {
            th_eval_frame(&s, f);
            th_inside(h, 0.0f, &finite);
            stretch = fmaxf(stretch, th_sim_stretch(h));
        }
        CHECK(finite && stretch <= h->dyn.stretch + 0.01f, "%s: estável (finito, esticamento %.2f%%)",
              pass ? "passos enormes (6 qps, 1 subpasso)" : "120 quadros", stretch * 100.0f);
        scene_clear(&s);
    }
    // Collision with the own surface: strands falling over the head stay out of it; without it they go through
    float inside[2];
    for (int pass = 0; pass < 2; pass++) {
        Scene s;
        scene_init_empty(&s);
        Hair* h = th_head(&s, NULL, NULL, 80, 0.8f, 10, 0.0f, false);
        h->dyn.stiffness = 0.0f;
        h->dyn.bend = 0.02f;
        h->dyn.collide_surface = pass == 0;
        hair_changed(h);
        float worst = 0.0f;
        for (int f = 1; f <= 48; f++) {
            th_eval_frame(&s, f);
            worst = fmaxf(worst, th_inside(h, 0.485f, NULL)); // the faces of a 32x16 sphere are within 1.5% of r
        }
        inside[pass] = worst;
        scene_clear(&s);
    }
    CHECK(inside[0] < 0.004f, "colisão com a superfície (campo de distância): nunca entra mais que 4 mm (%.4f m)", inside[0]);
    CHECK(inside[1] > 0.1f, "sem a colisão os fios atravessam a cabeça (%.3f m)", inside[1]);
    // The head turning (keys on the sphere's rotation): the strands lag (inertia), never enter it, then settle back
    {
        Scene s;
        scene_init_empty(&s);
        int head, ho;
        Hair* h = th_head(&s, &head, &ho, 60, 0.5f, 10, 0.5f, false);
        s.use_gravity = false;
        Object* o = &s.objects[head];
        anim_key_object(&s, head, 1, KEY_ROT, 0, 0);
        o->rot = v3(0, 0, TL_DEG2RAD(120.0f));
        anim_key_object(&s, head, 8, KEY_ROT, 0, 0);
        s.frame_start = 1, s.frame_end = 120;
        float worst = 0.0f, lag = 0.0f, after = 0.0f;
        for (int f = 1; f <= 120; f++) {
            th_eval_frame(&s, f);
            worst = fmaxf(worst, th_inside(h, 0.485f, NULL));
            float dev = th_tip_dev(h);
            if (f == 8) lag = dev;
            if (f == 120) after = dev;
        }
        CHECK(lag > 0.03f, "virar a cabeça deixa as pontas para trás (%.3f m)", lag);
        CHECK(after < 0.3f * lag, "parada, o cabelo volta à forma (%.3f m)", after);
        CHECK(worst < 0.004f, "virando, nenhum ponto entra na cabeça (%.4f m)", worst);
        // The cache: a jump back to a played frame gives the same points; caught up from the start gives the same
        uint32_t n = h->guides.pt_count;
        vec3* f60 = malloc(sizeof *f60 * n);
        th_eval_frame(&s, 60);
        memcpy(f60, th_points(h), sizeof *f60 * n);
        th_eval_frame(&s, 120);
        scene_hair_catch_up(&s, 60);
        th_eval_frame(&s, 60);
        CHECK(memcmp(th_points(h), f60, sizeof *f60 * n) == 0, "voltar a um quadro do cache = tocado");
        h->dyn.damping += 0.01f; // a new simulation, and back: nothing cached past the first frame
        th_eval_frame(&s, 10);
        h->dyn.damping -= 0.01f;
        th_eval_frame(&s, 1);
        int caught = scene_hair_catch_up(&s, 60);
        th_eval_frame(&s, 60);
        CHECK(caught >= 58 && memcmp(th_points(h), f60, sizeof *f60 * n) == 0,
              "pular sem cache avalia os quadros do meio: igual ao tocado (%d quadros)", caught);
        // Bake to disk: every frame in files; played back with the settings locked; freed
        const char* dir = "hair_bake_test";
        snprintf(h->dyn.bake_dir, sizeof h->dyn.bake_dir, "%s", dir);
        h->dyn.bake_disk = true;
        char err[256] = "";
        bool baked = scene_hair_bake(&s, ho, 0, err, sizeof err);
        h = object_hair(&s, &s.objects[ho]);
        CHECK(baked && h->dyn.baked && hair_sim_cached_frames(*hair_runtime_sim(h->rt)) == 120, "bake de 120 quadros (%s)", err);
        hair_sim_free(*hair_runtime_sim(h->rt)); // a new session: the frames come back from the files
        *hair_runtime_sim(h->rt) = NULL;
        float keep = h->dyn.damping;
        h->dyn.damping = 0.9f; // locked: ignored while baked
        th_eval_frame(&s, 60);
        CHECK(th_points(h) && memcmp(th_points(h), f60, sizeof *f60 * n) == 0, "quadro lido do disco = tocado (ajustes travados)");
        h->dyn.damping = keep;
        scene_hair_free_bake(&s, ho);
        CHECK(!h->dyn.baked && hair_sim_disk_delete(dir) == 0, "liberar o bake apaga os arquivos");
        free(f60);
        scene_clear(&s);
    }
    // Volume preservation: strands pulled together by an attractor keep apart with it
    float spread[2];
    for (int pass = 0; pass < 2; pass++) {
        Scene s;
        scene_init_empty(&s);
        int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0)), ho;
        Hair* h = th_hair(&s, pl, HAIR_PRESET_EMPTY, &ho);
        hair_grow_guides(h, th_rest(&s, h), 150, 0.6f, 10, -1.0f, 0.0f, 3u);
        h->children = false;
        h->dyn.on = true;
        snprintf(h->dyn.solver, sizeof h->dyn.solver, "realistic");
        h->dyn.gpu = false;
        h->dyn.stiffness = 0.0f;
        h->dyn.bend = 0.0f;
        h->dyn.collide_surface = false;
        h->dyn.volume = pass == 0 ? 1.0f : 0.0f;
        h->dyn.friction = 0.0f;
        hair_changed(h);
        s.use_gravity = false;
        Object* a = scene_new_object(&s, OBJ_EMPTY, "Pull", v3(0, 0, 0.8f));
        phys_field_defaults(&a->field, FIELD_FORCE);
        a->field.strength = -15.0f;
        for (int f = 1; f <= 40; f++) th_eval_frame(&s, f);
        const vec3* p = th_points(h);
        vec3 c = v3(0, 0, 0);
        for (uint32_t k = 0; k < h->guides.count; k++) c = v3_add(c, p[h->guides.start[k + 1] - 1]);
        c = v3_scale(c, 1.0f / (float)h->guides.count);
        float d = 0.0f;
        for (uint32_t k = 0; k < h->guides.count; k++) d += v3_len(v3_sub(p[h->guides.start[k + 1] - 1], c));
        spread[pass] = d / (float)h->guides.count;
        scene_clear(&s);
    }
    CHECK(spread[0] > 1.1f * spread[1], "preservação de volume: os fios puxados juntos ficam mais afastados (%.3f > %.3f m)",
          spread[0], spread[1]);
    // .tlend v59: the new settings and the bake's folder
    {
        Hair h, r;
        hair_reset(&h);
        h.dyn.tip_stiffness = 0.15f, h.dyn.friction = 0.6f, h.dyn.volume = 0.7f, h.dyn.surface_friction = 0.45f;
        h.dyn.air = 0.25f, h.dyn.gpu = false, h.dyn.bake_disk = true, h.dyn.baked = true;
        snprintf(h.dyn.bake_dir, sizeof h.dyn.bake_dir, "C:/cache/cabelo");
        FILE* f = tmpfile();
        bool ok = f != NULL;
        if (ok) {
            hair_write_text(f, &h);
            rewind(f);
            ok = hair_read_text(f, &r);
            fclose(f);
        }
        CHECK(ok && r.dyn.tip_stiffness == 0.15f && r.dyn.friction == 0.6f && r.dyn.volume == 0.7f &&
                  r.dyn.surface_friction == 0.45f && r.dyn.air == 0.25f && !r.dyn.gpu && r.dyn.bake_disk && r.dyn.baked &&
                  strcmp(r.dyn.bake_dir, "C:/cache/cabelo") == 0 && strcmp(r.dyn.solver, "realistic") == 0,
              ".tlend v59: ajustes do solver realista e do bake");
        hair_free(&h);
        if (ok) hair_free(&r);
    }
}

// 22/11/2026 (the user's BonesCollision.tlend): the fur of a hand whose mesh has a Subdivision before its Armature
// stayed where the hand rests: the evaluated mesh has more vertices than the one the roots sit on, and the hair took no
// deformation. It takes the rest mesh through the Armature now, and follows the bone.
static void test_hair_subsurf_armature(void) {
    printf("Hair numa malha com Subdivision antes do Armature segue o osso\n");
    static Scene s;
    scene_init_empty(&s);
    int hand = scene_add_uv_sphere(&s, 16, 8, 0.1f, v3(0, 0, 0));
    scene_rename_object(&s, hand, "Mao");
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "Hand");
    a->bones[0].head = v3(0, 0, -0.1f);
    a->bones[0].tail = v3(0, 0, 0.1f);
    a->revision++;
    armature_update(a);
    Mesh* hm = &s.meshes[s.objects[hand].mesh];
    int g = mesh_vgroup_add(hm, "Hand");
    for (uint32_t v = 0; v < hm->vert_count; v++) hm->vgroups[g].w[v] = 1.0f;
    hm->weight_revision++;
    s.objects[hand].deform_modifier = true;
    s.objects[hand].deform_armature = arm;
    Hair* h = th_hair(&s, hand, HAIR_PRESET_FUR, NULL);
    mods_sync(&s);
    int sub = mods_add(&s, hand, MOD_SUBSURF);
    if (sub >= 0) mods_move_to(&s, sub, true); // first, as the .blend's: Subdivision, then Armature
    mods_touch(&s);
    a->bones[0].loc = v3(0, 0.5f, 0); // the hand moves 0,5 m along the bone's Y
    armature_update(a);
    scene_evaluate(&s, -1);
    const Mesh* e = object_eval_mesh(&s, &s.objects[hand]);
    CHECK(h && sub >= 0 && e && e->vert_count > hm->vert_count, "a malha avaliada é a subdividida (%u > %u vértices)", e ? e->vert_count : 0,
          hm->vert_count);
    const vec3* def = NULL;
    hair_rest_mesh(&s, h, &def, NULL);
    vec3 c0 = v3(0, 0, 0), c1 = v3(0, 0, 0), ce = v3(0, 0, 0);
    for (uint32_t v = 0; v < hm->vert_count; v++) c0 = v3_add(c0, hm->co[v]), c1 = v3_add(c1, def ? def[v] : hm->co[v]);
    for (uint32_t v = 0; e && v < e->vert_count; v++) ce = v3_add(ce, e->co[v]);
    c0 = v3_scale(c0, 1.0f / (float)hm->vert_count), c1 = v3_scale(c1, 1.0f / (float)hm->vert_count);
    if (e) ce = v3_scale(ce, 1.0f / (float)e->vert_count);
    CHECK(def != NULL, "o hair recebe a superfície deformada");
    CHECK(v3_len(v3_sub(c1, ce)) < 0.01f && v3_len(v3_sub(c1, c0)) > 0.45f,
          "as raízes vão com a mão: o meio andou %.3f m e fica a %.4f m do meio da malha subdividida", v3_len(v3_sub(c1, c0)),
          v3_len(v3_sub(c1, ce)));
    uint64_t k1 = 0, k2 = 0;
    hair_surface_def(&s, h, &s.objects[hand], &k1);
    a->bones[0].loc = v3(0, 0.2f, 0);
    armature_update(a);
    scene_evaluate(&s, -1);
    hair_surface_def(&s, h, &s.objects[hand], &k2);
    CHECK(k1 && k2 && k1 != k2, "mexer o osso muda a chave (a vista manda as raízes de novo)");
    scene_clear(&s);
}

static void test_hair_all(void) {
    test_hair_subsurf_armature();
    test_hair_guides();
    test_hair_distribution();
    test_hair_interpolation();
    test_hair_instances();
    test_hair_dynamics();
    test_hair_physics();
    test_hair_inertia();
    test_hair_self_collision();
    test_hair_realistic();
    test_hair_scene();
    test_hair_sculpt();
}

// --- The GPU against the CPU ---

static void test_hair_gpu(GpuDevice* dev) {
    test_hair_render();
    printf("hair: GPU × CPU\n");
    HairDevice d;
    bool ok = hair_device_init(&d, dev->gpu, dev->device, dev->queue, dev->family);
    CHECK(ok, "pipeline do hair (%s)", ok ? "ok" : d.error);
    if (!ok) return;
    Scene s;
    scene_init_empty(&s);
    int sp = th_sphere(&s, 32, 16), ho;
    Hair* h = th_hair(&s, sp, HAIR_PRESET_EMPTY, &ho);
    const Mesh* m = th_rest(&s, h);
    hair_grow_guides(h, m, 150, 0.4f, 9, -1.0f, 1.5f, 9u);
    h->count = 4000;
    for (int t = 0; t < HMOD_COUNT; t++) hair_add_mod(h, t);
    h->mods[0].p[1] = 0.3f; // a random length
    hair_changed(h);
    mat4 xf = mat4_mul(mat4_translate(v3(0.3f, -1, 2)), mat4_rot_axis(v3_norm(v3(0.2f, 1, 0.5f)), 1.1f));
    vec3* def = malloc(sizeof *def * m->vert_count);
    for (uint32_t v = 0; v < m->vert_count; v++) { // turned, moved and squashed a little (not a rigid motion)
        vec3 p = m->co[v];
        p.z *= 1.0f + 0.2f * p.x;
        def[v] = mat4_mul_point(xf, p);
    }
    for (int pass = 0; pass < 2; pass++) {
        const vec3* dv = pass ? def : NULL;
        vec3* cpu = NULL;
        uint32_t n = th_strands(h, m, dv, h->segments_view, false, &cpu);
        float* gpu = NULL;
        double ms = 0.0;
        int64_t gn = hair_gpu_run(&d, h, m, dv, &gpu, &ms);
        float worst = gn == (int64_t)n ? th_maxdiff(cpu, (const vec3*)gpu, (size_t)n * (h->segments_view + 1)) : 1e9f;
        CHECK(gn == (int64_t)n && worst < 1e-4f, "fios %s: GPU = CPU (%u fios, %.2e m, %.3f ms)", pass ? "deformados" : "em repouso",
              n, worst, ms);
        free(cpu);
        free(gpu);
    }
    // Instances
    h->kind = HAIR_INSTANCES;
    h->inst_count = 1;
    snprintf(h->inst_objects[0], TL_HAIR_NAME_LEN, "%s", s.objects[sp].name);
    h->inst_rot_random = 0.3f;
    h->inst_scale_random = 0.4f;
    hair_changed(h);
    hair_runtime(h, m);
    float* cm = NULL;
    uint32_t st[HAIR_MAX_INSTANCE_OBJECTS + 1];
    uint32_t n = hair_eval_instances(h, m, def, false, &cm, st);
    float* gm = NULL;
    int64_t gn = hair_gpu_run(&d, h, m, def, &gm, NULL);
    float worst = 0.0f;
    for (uint32_t i = 0; gn == (int64_t)n && i < n * 12; i++) worst = fmaxf(worst, fabsf(cm[i] - gm[i]));
    CHECK(gn == (int64_t)n && n == 4000 && worst < 1e-4f, "instâncias: GPU = CPU (%u, %.2e)", n, worst);
    free(cm);
    free(gm);
    free(def);
    scene_clear(&s);
    hair_device_destroy(&d);
}



// The realistic solver on the GPU against its CPU reference (the same kernel), its collisions and its speed.
bool hair_physics_force_cpu(void* state, bool cpu); // hair_physics.c (tests)

static void th_sim_frames(Scene* s, Hair* h, int frames, vec3* out) {
    for (int f = 1; f <= frames; f++) th_eval_frame(s, f);
    memcpy(out, th_points(h), sizeof *out * h->guides.pt_count);
}

static void test_hair_physics_gpu(GpuDevice* dev) {
    printf("hair: solver realista na GPU × CPU\n");
    HairDevice d;
    bool dok = hair_device_init(&d, dev->gpu, dev->device, dev->queue, dev->family); // (it attaches the solver's GPU)
    CHECK(dok, "device do hair (%s)", dok ? "ok" : d.error);
    if (!dok) return;
    // A head turning under gravity with every feature on: surface field, grid friction and volume, a wind field, a ground
    Scene s;
    scene_init_empty(&s);
    int head, ho;
    Hair* h = th_head(&s, &head, &ho, 120, 0.6f, 12, 1.2f, true);
    anim_key_object(&s, head, 1, KEY_ROT, 0, 0);
    s.objects[head].rot = v3(0, 0, TL_DEG2RAD(90.0f));
    anim_key_object(&s, head, 10, KEY_ROT, 0, 0);
    int ground = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, -0.6f));
    s.objects[ground].scale = v3(4, 4, 1);
    mods_add(&s, ground, MOD_COLLISION);
    Object* wind = scene_new_object(&s, OBJ_EMPTY, "Wind", v3(-1, 0, 0));
    wind->rot = v3(0.0f, 1.5708f, 0.0f);
    phys_field_defaults(&wind->field, FIELD_WIND);
    wind->field.strength = 3.0f;
    uint32_t n = h->guides.pt_count;
    vec3* gp = malloc(sizeof *gp * n);
    vec3* cp = malloc(sizeof *cp * n);
    const int frames = 24;
    th_sim_frames(&s, h, frames, gp);
    double ms = 0.0;
    const char* where = hair_sim_device(*hair_runtime_sim(h->rt), &ms);
    CHECK(where && strcmp(where, "GPU") == 0, "o solver realista roda na GPU (%s, %.2f ms no último quadro)", where ? where : "-", ms);
    float worst_in = th_inside(h, 0.485f, NULL);
    // The same on the CPU
    h->dyn.gpu = false;
    hair_physics_force_cpu((*hair_runtime_sim(h->rt))->state, true);
    hair_sim_cache_clear(*hair_runtime_sim(h->rt));
    th_eval_frame(&s, 1); // the first frame: back to the start
    th_sim_frames(&s, h, frames, cp);
    where = hair_sim_device(*hair_runtime_sim(h->rt), NULL);
    float diff = th_maxdiff(gp, cp, n), mean = 0.0f;
    for (uint32_t i = 0; i < n; i++) mean += v3_len(v3_sub(gp[i], cp[i]));
    mean /= (float)n;
    printf("  GPU × CPU: média %.2e m, pior %.2e m; dentro da cabeça %.4f m\n", mean, diff, worst_in);
    CHECK(where && strcmp(where, "CPU") == 0 && mean < 2e-3f && diff < 2e-2f,
          "GPU = CPU em %d quadros (média %.2e m, pior %.2e m)", frames, mean, diff);
    CHECK(worst_in < 0.004f, "GPU: nenhum ponto entra na cabeça (%.4f m)", worst_in);
    // The GPU repeats itself
    h->dyn.gpu = true;
    hair_physics_force_cpu((*hair_runtime_sim(h->rt))->state, false);
    hair_sim_cache_clear(*hair_runtime_sim(h->rt));
    th_eval_frame(&s, 1);
    th_sim_frames(&s, h, frames, cp);
    CHECK(memcmp(gp, cp, sizeof *gp * n) == 0, "GPU determinística (o mesmo resultado de novo)");
    free(gp);
    free(cp);
    scene_clear(&s);
    // Speed: thousands of guides on the GPU (the target: 60 frames a second in real time)
    scene_init_empty(&s);
    h = th_head(&s, &head, &ho, 4000, 0.5f, 16, 1.0f, true);
    anim_key_object(&s, head, 1, KEY_ROT, 0, 0);
    s.objects[head].rot = v3(0, 0, TL_DEG2RAD(60.0f));
    anim_key_object(&s, head, 12, KEY_ROT, 0, 0);
    double best = 1e9, sum = 0.0;
    for (int f = 1; f <= 24; f++) {
        th_eval_frame(&s, f);
        hair_sim_device(*hair_runtime_sim(h->rt), &ms);
        if (f > 2) best = ms < best ? ms : best, sum += ms;
    }
    printf("  4000 guias × 16 pontos na GPU: melhor %.2f ms, média %.2f ms por quadro\n", best, sum / 22.0);
    // 7-10 ms with the GPU to itself (60 frames a second); the limit leaves room for a GPU shared with other work
    CHECK(best < 50.0f, "4000 guias × 16 pontos na GPU: %.2f ms por quadro (média %.2f)", best, sum / 22.0);
    scene_clear(&s);
    hair_device_destroy(&d);
}
static int test_hair_main(void) {
    test_hair_all();
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (g_gpu_ok) {
        test_hair_gpu(&g_gpu);
        test_hair_physics_gpu(&g_gpu);
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    } else {
        printf("  (sem GPU: %s)\n", err);
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

// --- Demo scene and render (tlender_tests hair-scene <file>, hair-png [spp]) ---

// A head with long hair, a furry block and a scattered field of rocks, a camera and a sun
static void th_demo_scene(Scene* s) {
    scene_init_empty(s);
    int head = scene_add_uv_sphere(s, 64, 32, 0.6f, v3(0, 0, 0.6f));
    scene_rename_object(s, head, "Cabeça");
    th_hair(s, head, HAIR_PRESET_LONG, NULL);
    // A neck bone turning the head (frames 1-48 and back): the hair follows the GPU skinning in playback
    int arm = scene_add_armature(s, v3(0, 0, 0));
    Armature* a = object_armature(s, &s->objects[arm]);
    a->bones[0].tail = v3(0, 0, 0.6f);
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "Neck");
    armature_update(a);
    Mesh* hm = &s->meshes[s->objects[head].mesh];
    int g = mesh_vgroup_add(hm, "Neck");
    for (uint32_t v = 0; v < hm->vert_count; v++) hm->vgroups[g].w[v] = 1.0f;
    hm->weight_revision++;
    s->objects[head].deform_modifier = true;
    s->objects[head].deform_armature = arm;
    float angles[3] = { 0.0f, 0.6f, 0.0f };
    int frames[3] = { 1, 24, 48 };
    for (int k = 0; k < 3; k++) {
        float q[4];
        quat_from_axis_angle(v3_norm(v3(1, 0.3f, 0)), angles[k], q);
        memcpy(a->bones[0].quat, q, sizeof q);
        armature_update(a);
        anim_key_bone(s, arm, 0, (float)frames[k], KEY_ROT, 0, 0);
    }
    quat_identity(a->bones[0].quat);
    armature_update(a);
    s->frame_end = 48;
    int block = scene_add_primitive(s, PRIM_CUBE, v3(-2.2f, 0.5f, 0.5f));
    scene_rename_object(s, block, "Bloco");
    for (uint32_t v = 0; v < s->meshes[s->objects[block].mesh].vert_count; v++)
        s->meshes[s->objects[block].mesh].co[v] = v3_scale(s->meshes[s->objects[block].mesh].co[v], 0.5f);
    mesh_rebuild(&s->meshes[s->objects[block].mesh]);
    Hair* fur = th_hair(s, block, HAIR_PRESET_FUR, NULL);
    if (fur) fur->density = 60000.0f;
    int ground = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, -0.02f));
    scene_rename_object(s, ground, "Chão");
    Mesh* gm = &s->meshes[s->objects[ground].mesh];
    for (uint32_t v = 0; v < gm->vert_count; v++) gm->co[v] = v3_scale(gm->co[v], 4.0f);
    mesh_rebuild(gm);
    int rock = scene_add_primitive(s, PRIM_ICO_SPHERE, v3(0, 6, 0));
    scene_rename_object(s, rock, "Pedra");
    s->objects[rock].color[0] = 0.45f, s->objects[rock].color[1] = 0.42f, s->objects[rock].color[2] = 0.38f;
    scene_deselect_all(s);
    s->objects[rock].selected = true;
    s->objects[ground].selected = true;
    s->active = ground;
    Hair* sc = th_hair(s, ground, HAIR_PRESET_SCATTER, NULL);
    if (sc) {
        sc->count = 400;
        sc->min_dist = 0.25f;
        sc->inst_scale = 0.12f;
        hair_changed(sc);
    }
    scene_add_camera(s, v3(0.0f, -6.5f, 1.6f), v3(TL_DEG2RAD(78.0f), 0.0f, 0.0f));
    int sun = scene_add_light_type(s, v3(2, -3, 5), LIGHT_SUN);
    if (sun >= 0) {
        s->objects[sun].rot = v3(TL_DEG2RAD(40.0f), TL_DEG2RAD(15.0f), TL_DEG2RAD(20.0f));
        s->objects[sun].light_power_w = 4.0f;
    }
    s->render.world_color[0] = 0.35f, s->render.world_color[1] = 0.4f, s->render.world_color[2] = 0.5f;
    scene_evaluate(s, -1);
}

static Hair* th_find_hair(Scene* s, const char* surface, int* obj); // below

static int make_hair_scene(const char* path, bool dyn) {
    static Scene s;
    th_demo_scene(&s);
    Hair* h = dyn ? th_find_hair(&s, "Cabeça", NULL) : NULL;
    if (h) h->dyn.on = true, hair_changed(h); // the long hair simulated (the realistic solver)
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf("%s: %s\n", path, ok ? "gravado" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

static int hair_png(int spp) {
    static Scene s;
    th_demo_scene(&s);
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    int w = 960, h = 540;
    RenderCamera cam;
    render_camera_from_scene(&s, render_find_camera(&s), w, h, &cam);
    double t0 = tl_time_seconds();
    RenderScene rs;
    bool built = render_scene_build_ex(&s, &cam, spp, &rs, err, sizeof err);
    printf("cena do render: %u triângulos (%.2f s)\n", built ? rs.ntris : 0, tl_time_seconds() - t0);
    if (built) render_scene_free(&rs);
    double secs = 0.0;
    float* img = g_gpu_ok ? gpu_image(&s, &cam, spp, &secs) : cpu_image(&s, &cam, spp);
    if (img) {
        uint8_t* rgba = malloc((size_t)4 * w * h);
        render_tonemap_image(img, w, h, 0.0f, VIEW_STANDARD, rgba);
        png_write_rgba("hair_render.png", rgba, w, h);
        free(rgba);
        printf("hair_render.png (%s, %d spp, %.2f s)\n", g_gpu_ok ? "GPU" : "CPU", spp, secs);
    }
    free(img);
    if (g_gpu_ok) gpu_device_destroy(&g_gpu);
    scene_clear(&s);
    return img ? 0 : 1;
}

// --- Speed (tlender_tests bench-hair [millions...]) ---
// A body-sized surface (UV sphere 256 x 128, 65 k triangles), 2000 guides of 12 points, children by the million with
// Clump + Noise + Frizz: the children's table (the distribution), the strands on the CPU (8 segments), the strands on
// the GPU (the viewport's compute: at rest and with the surface deformed each frame, upload included), and the
// render's ribbons (the triangles' scene build) for the first count. Blender: tools/hair_bench_blender.py.
static int bench_hair(int argc, char** argv) {
    double counts[8] = { 1, 2, 5 };
    int nc = 3;
    if (argc > 2) {
        nc = 0;
        for (int i = 2; i < argc && nc < 8; i++) counts[nc++] = atof(argv[i]);
    }
    char err[256] = "";
    bool gpu = test_gpu_device(err, sizeof err);
    HairDevice d;
    bool dev = gpu && hair_device_init(&d, g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family);
    static Scene s;
    scene_init_empty(&s);
    int sp = th_sphere(&s, 256, 128), ho;
    Hair* h = th_hair(&s, sp, HAIR_PRESET_EMPTY, &ho);
    const Mesh* m = th_rest(&s, h);
    double t0 = tl_time_seconds();
    hair_grow_guides(h, m, 2000, 0.2f, 12, -1.0f, 0.8f, 3u);
    printf("superfície: %u triângulos, 2000 guias em %.1f ms\n", m->tri_count, (tl_time_seconds() - t0) * 1e3);
    hair_add_mod(h, HMOD_CLUMP)->p[0] = 0.4f;
    hair_add_mod(h, HMOD_NOISE)->p[0] = 0.005f;
    hair_add_mod(h, HMOD_FRIZZ)->p[0] = 0.003f;
    h->segments_view = 8;
    vec3* def = malloc(sizeof *def * m->vert_count);
    for (int c = 0; c < nc; c++) {
        h->count = (int)(counts[c] * 1e6);
        hair_changed(h);
        t0 = tl_time_seconds();
        hair_runtime(h, m);
        double t_table = tl_time_seconds() - t0;
        const HairChildren* ch = hair_runtime_children(h->rt);
        printf("\n%.1f M de fios: tabela dos filhos %.0f ms (%.0f MB)\n", counts[c], t_table * 1e3,
               (double)ch->count * sizeof(HairChild) / 1048576.0);
        vec3* pts = NULL;
        t0 = tl_time_seconds();
        uint32_t n = hair_eval_strands(h, m, NULL, 8, false, false, &pts, NULL);
        double t_cpu = tl_time_seconds() - t0;
        printf("  CPU, 9 pontos por fio: %.0f ms (%.0f MB de pontos)\n", t_cpu * 1e3, (double)n * 9 * 12 / 1048576.0);
        free(pts);
        if (dev) {
            float* out = NULL;
            double ms = 0, best = 1e9, lay[3] = { 1e9, 1e9, 1e9 };
            for (int r = 0; r < 15; r++) { // the layouts alternated (the GPU is shared: the best of each)
                hair_gpu_layout = r % 3 == 1 ? 2 : (r % 3 == 2 ? 3 : 0);
                hair_gpu_run(&d, h, m, NULL, &out, &ms);
                free(out);
                lay[r % 3] = ms < lay[r % 3] ? ms : lay[r % 3];
            }
            hair_gpu_layout = 0;
            printf("  GPU em repouso: %.2f ms (sem memória compartilhada %.2f ms, um thread por ponto %.2f ms)\n", lay[0],
                   lay[2], lay[1]);
            double wall = 0;
            best = 1e9;
            for (int f = 0; f < 5; f++) { // a new deformation each frame (a squash that changes): upload + compute
                float k = 0.1f * (float)(f + 1);
                for (uint32_t v = 0; v < m->vert_count; v++) {
                    vec3 p = m->co[v];
                    def[v] = v3(p.x * (1.0f + k * p.z), p.y, p.z * (1.0f - 0.5f * k));
                }
                double w0 = tl_time_seconds();
                hair_gpu_run(&d, h, m, def, &out, &ms);
                wall += tl_time_seconds() - w0;
                free(out);
                best = ms < best ? ms : best;
            }
            printf("  GPU deformada (por quadro): %.2f ms de GPU (com a leitura de volta do teste: %.0f ms)\n", best,
                   wall / 5 * 1e3);
        }
        if (c == 0) { // the render's ribbons for the first count
            int cam = scene_add_camera(&s, v3(0, -4, 0), v3(TL_DEG2RAD(90.0f), 0, 0));
            RenderCamera rc;
            render_camera_from_scene(&s, cam, 960, 540, &rc);
            h->segments_render = 6;
            RenderScene rs;
            t0 = tl_time_seconds();
            bool ok = render_scene_build_ex(&s, &rc, 1, &rs, err, sizeof err);
            double t_r = tl_time_seconds() - t0;
            if (ok) {
                printf("  render: %u triângulos (fitas de 6 segmentos) em %.0f ms, %.0f MB\n", rs.ntris, t_r * 1e3,
                       (double)rs.ntris * (9 + RENDER_TRI_ATTR) * 4 / 1048576.0);
                render_scene_free(&rs);
            }
            h = object_hair(&s, &s.objects[ho]);
        }
    }
    free(def);
    if (dev) hair_device_destroy(&d);
    scene_clear(&s);
    if (gpu) gpu_device_destroy(&g_gpu);
    return 0;
}

// --- Playback (tlender_tests bench-hair-play [thousands of strands] [dyn 0|1] [solver]) ---
// The hair-scene (a head with long hair turned by a neck bone, the fur, the scatter) played frame by frame as the app
// does (catch-up, animation, scene evaluation; the deformation on demand, as with the GPU skinning), then the strands
// made on the GPU for each frame. Prints where the time goes (hair_eval_profile), the jump to the last frame without a
// cache and the second pass over the cached frames.
#include "sim.h"
static void th_play_frame(Scene* s, int f) {
    scene_hair_catch_up(s, f);
    sim_catch_up(s, f);
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

static Hair* th_find_hair(Scene* s, const char* surface, int* obj) {
    for (int i = 0; i < s->object_count; i++) {
        Hair* h = object_hair(s, &s->objects[i]);
        if (h && strcmp(h->surface, surface) == 0) {
            if (obj) *obj = i;
            return h;
        }
    }
    return NULL;
}

static int bench_hair_play(int argc, char** argv) {
    double kstrands = argc > 2 ? atof(argv[2]) : 100.0;
    int dyn = argc > 3 ? atoi(argv[3]) : 1;
    const char* solver = argc > 4 ? argv[4] : NULL;
    char err[256] = "";
    bool gpu = test_gpu_device(err, sizeof err);
    HairDevice d;
    bool dev = gpu && hair_device_init(&d, g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family);
    if (gpu) hair_sim_gpu_attach(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family);
    static Scene s;
    th_demo_scene(&s);
    s.gpu_skinning = true; // the deformation on demand (the app with a GPU)
    Hair* h = th_find_hair(&s, "Cabeça", NULL);
    if (!h) return 1;
    h->count = (int)(kstrands * 1000.0);
    h->dyn.on = dyn != 0;
    if (solver) snprintf(h->dyn.solver, sizeof h->dyn.solver, "%s", solver);
    hair_changed(h);
    printf("cabelo: %d fios, %u guias, dinâmica %s (%s)\n", h->count, h->guides.count, dyn ? "ligada" : "desligada",
           h->dyn.solver);
    for (int pass = 0; pass < 2; pass++) {
        double sum = 0, worst = 0, gsum = 0, gworst = 0;
        HairEvalProfile acc;
        memset(&acc, 0, sizeof acc);
        for (int f = 1; f <= 48; f++) {
            double t0 = tl_time_seconds();
            th_play_frame(&s, f);
            double t = (tl_time_seconds() - t0) * 1e3;
            const HairEvalProfile* p = hair_eval_profile();
            acc.runtime_ms += p->runtime_ms, acc.targets_ms += p->targets_ms, acc.surface_ms += p->surface_ms;
            acc.sim_ms += p->sim_ms, acc.back_ms += p->back_ms, acc.total_ms += p->total_ms;
            if (f > 1) sum += t, worst = t > worst ? t : worst;
            if (dev) {
                double gt = 0, gms = 0;
                for (int i = 0; i < s.object_count; i++) {
                    Hair* hh = object_hair(&s, &s.objects[i]);
                    if (!hh) continue;
                    const vec3* def = NULL;
                    const Mesh* rest = hair_rest_mesh(&s, hh, &def, NULL);
                    double w0 = tl_time_seconds();
                    hair_gpu_run(&d, hh, rest, def, NULL, &gms);
                    gt += (tl_time_seconds() - w0) * 1e3;
                }
                if (f > 1) gsum += gt, gworst = gt > gworst ? gt : gworst;
            }
        }
        printf("%s: avaliação %.2f ms/quadro (pior %.1f)  [hair %.2f: runtime %.2f, alvos %.2f, superfície %.2f, solver %.2f, "
               "volta %.2f]\n",
               pass ? "de novo (cache)" : "tocando", sum / 47, worst, acc.total_ms / 48, acc.runtime_ms / 48,
               acc.targets_ms / 48, acc.surface_ms / 48, acc.sim_ms / 48, acc.back_ms / 48);
        if (dev) printf("   fios na GPU (envio + compute, esperado): %.2f ms/quadro (pior %.1f)\n", gsum / 47, gworst);
    }
    // A jump to the last frame without a cache
    if (dyn) {
        h->dyn.damping += 0.001f; // a new simulation
        th_play_frame(&s, 1);
        double t0 = tl_time_seconds();
        th_play_frame(&s, 48);
        printf("pulo do quadro 1 ao 48 sem cache: %.0f ms\n", (tl_time_seconds() - t0) * 1e3);
    }
    if (dev) hair_device_destroy(&d);
    hair_sim_gpu_detach();
    scene_clear(&s);
    if (gpu) gpu_device_destroy(&g_gpu);
    return 0;
}

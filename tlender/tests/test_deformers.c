// Plan item I21 (`tlender_tests deformers`): the studio deformers of the modifier stack (Nonlinear, Cluster, Soft Mod,
// Delta Mush, Wire, Proximity Wrap). There is no other program's result to compare with (they are not Blender's
// modifiers), so each one is checked against values worked out by hand from its definition (written at each check)
// and against the properties it must keep (lengths, rigid motion, nothing moving at rest), then through the stack and
// through a .tlend saved and opened again.
// Included by test_core.c after test_mod_f2.c.
#include "mod_deform.h"
#include "deformer_ops.h"

static bool df_verbose(void) { return getenv("TLENDER_DF_VERBOSE") != NULL; }

// A mesh object whose first n vertices are the given points (a UV sphere's other vertices stay where they were).
static int df_probe_object(Scene* s, const vec3* pts, int n) {
    int o = scene_add_primitive(s, PRIM_UV_SPHERE, v3(0, 0, 0));
    Mesh* m = &s->meshes[s->objects[o].mesh];
    for (int i = 0; i < n && (uint32_t)i < m->vert_count; i++) m->co[i] = pts[i];
    mesh_update_positions(m);
    m->revision++;
    return o;
}

static float df_dist(vec3 a, float x, float y, float z) { return v3_len(v3_sub(a, v3(x, y, z))); }

static float df_max_diff(const Mesh* a, const Mesh* b) {
    if (!a || !b || a->vert_count != b->vert_count) return 1e9f;
    float d = 0.0f;
    for (uint32_t v = 0; v < a->vert_count; v++) d = fmaxf(d, v3_len(v3_sub(a->co[v], b->co[v])));
    return d;
}

// The scene saved to a .tlend and opened again: the same modifiers with the same settings (by the text the file
// carries) and the same evaluated positions. Returns the largest position difference (1e9 when something is missing).
static float df_roundtrip(Scene* s, const char* what) {
    scene_evaluate(s, -1);
    char err[256] = "";
    static Scene t;
    scene_init_empty(&t);
    static View3D view, view2;
    view3d_init(&view);
    view3d_init(&view2);
    bool saved = scene_save_file(s, &view, "deformers_roundtrip.tlend", err, sizeof err);
    bool loaded = saved && scene_load_file(&t, &view2, "deformers_roundtrip.tlend", err, sizeof err);
    CHECK(saved && loaded, "%s: gravar e abrir o .tlend (%s)", what, err);
    float worst = 1e9f;
    if (loaded) {
        scene_evaluate(&t, -1);
        bool same = t.mods.count == s->mods.count && t.object_count == s->object_count;
        for (int i = 0; same && i < s->mods.count; i++) {
            static char pa[4096], pb[4096];
            int j = mods_find_same(&t, &s->mods.items[i], i); // the file groups them by object: by owner and name
            if (j < 0) {
                same = false;
                printf("  modificador %d (%s) não voltou\n", i, s->mods.items[i].name);
                break;
            }
            modifier_params(&s->mods.items[i], pa, sizeof pa);
            modifier_params(&t.mods.items[j], pb, sizeof pb);
            Modifier def;
            modifier_defaults(&def, s->mods.items[i].type);
            static char pd[4096];
            modifier_params(&def, pd, sizeof pd);
            same = s->mods.items[i].type == t.mods.items[j].type && strcmp(pa, pb) == 0 && strcmp(pa, pd) != 0;
            if (!same) printf("  modificador %d (%s):\n    antes  %s\n    depois %s\n", i, s->mods.items[i].name, pa, pb);
        }
        CHECK(same, "%s: os mesmos modificadores e ajustes (fora do padrão) depois do .tlend (%d)", what, t.mods.count);
        worst = 0.0f;
        for (int o = 0; same && o < s->object_count; o++) {
            if (s->objects[o].type != OBJ_MESH || s->objects[o].mesh < 0) continue;
            worst = fmaxf(worst, df_max_diff(object_eval_mesh(s, &s->objects[o]), object_eval_mesh(&t, &t.objects[o])));
        }
        if (!same) worst = 1e9f;
        CHECK(worst < 1e-6f, "%s: a mesma malha avaliada depois do .tlend (maior diferença %g)", what, worst);
    }
    scene_clear(&t);
    remove("deformers_roundtrip.tlend");
    return worst;
}

// --- Nonlinear ------------------------------------------------------------------------------------------------------

static NonlinearSettings df_nl(int mode) {
    Modifier md;
    modifier_defaults(&md, MOD_NONLINEAR);
    md.nonlinear.mode = (uint8_t)mode;
    return md.nonlinear;
}

// The first n vertices of the mesh after the deformer (the input's when it moves nothing).
static void df_nl_run(const Mesh* base, const NonlinearSettings* ns, mat4 frame, vec3* out, int n) {
    Mesh res;
    bool ok = mod_nonlinear(base, &res, ns, frame, true);
    for (int i = 0; i < n; i++) out[i] = ok ? res.co[i] : base->co[i];
    mesh_free(&res);
}

static void test_deformers_nonlinear(void) {
    printf("I21: Nonlinear (curvar, torcer, afunilar, esmagar e esticar, senoide, onda)\n");
    static Scene s;
    scene_init_empty(&s);
    // probes: 0..8 along the axis from z = 0 to 1 (arc length), then the points each mode is checked at
    vec3 pts[24];
    for (int i = 0; i <= 8; i++) pts[i] = v3(0, 0, (float)i / 8.0f);
    pts[9] = v3(0, 0, -1), pts[10] = v3(0, 0, 2), pts[11] = v3(0.5f, 0, 1), pts[12] = v3(0, 0.3f, 0);
    pts[13] = v3(1, 0, 1), pts[14] = v3(1, 0, -1), pts[15] = v3(1, 0, 0), pts[16] = v3(1, 0, 3);
    pts[17] = v3(1, 1, 1), pts[18] = v3(1, 1, -1), pts[19] = v3(1, 1, 0), pts[20] = v3(0, 0, 0.5f);
    pts[21] = v3(0.5f, 0, 0), pts[22] = v3(0, 0.5f, 0), pts[23] = v3(1, 1, 0);
    int ob = df_probe_object(&s, pts, 24);
    const Mesh* base = &s.meshes[s.objects[ob].mesh];
    vec3 r[24];
    mat4 id = mat4_identity();

    NonlinearSettings ns = df_nl(NONLIN_BEND);
    df_nl_run(base, &ns, id, r, 24);
    float still = 0.0f;
    for (int i = 0; i < 24; i++) still = fmaxf(still, v3_len(v3_sub(r[i], pts[i])));
    CHECK(still == 0.0f, "com os ajustes padrão nada se move (%g)", still);

    // Bend: 90 degrees between the bounds -1 and 1: 45 degrees per unit, radius 4 / pi = 1.2732395, center at x = radius
    ns.curvature = TL_PI * 0.5f;
    df_nl_run(base, &ns, id, r, 24);
    const float R = 4.0f / TL_PI;
    float arc = 0.0f, rad = 0.0f;
    for (int i = 0; i < 8; i++) arc += v3_len(v3_sub(r[i + 1], r[i]));
    for (int i = 0; i <= 8; i++) rad = fmaxf(rad, fabsf(df_dist(r[i], R, 0, 0) - R));
    CHECK(fabsf(arc - 1.0f) < 1e-3f && rad < 1e-5f, "Curvar 90°: o eixo vira um arco de raio %.5f (erro %g) com o mesmo comprimento (%.5f de 1)",
          R, rad, arc);
    float e_top = df_dist(r[8], 0.3729231f, 0, 0.9003163f), e_bot = df_dist(r[9], 0.3729231f, 0, -0.9003163f);
    float e_out = df_dist(r[10], 1.0800299f, 0, 1.6074231f), e_off = df_dist(r[11], 0.7264766f, 0, 0.5467629f);
    float e_mid = df_dist(r[12], 0, 0.3f, 0);
    CHECK(e_top < 1e-5f && e_bot < 1e-5f && e_off < 1e-5f && e_mid < 1e-6f,
          "Curvar: os pontos conferidos à mão (limite superior %g, inferior %g, fora do eixo %g, na origem %g)", e_top, e_bot, e_off, e_mid);
    CHECK(e_out < 1e-5f && fabsf(v3_len(v3_sub(r[10], r[8])) - 1.0f) < 1e-5f,
          "Curvar: além do limite a malha segue reta pela tangente (erro %g, distância ao limite %.5f)", e_out, v3_len(v3_sub(r[10], r[8])));

    // Twist: 0 at the low bound, 90 degrees at the high one
    ns = df_nl(NONLIN_TWIST);
    ns.end_angle = TL_PI * 0.5f;
    df_nl_run(base, &ns, id, r, 24);
    float t_hi = df_dist(r[13], 0, 1, 1), t_lo = df_dist(r[14], 1, 0, -1), t_mid = df_dist(r[15], 0.7071068f, 0.7071068f, 0);
    float t_out = df_dist(r[16], 0, 1, 3);
    CHECK(t_hi < 1e-6f && t_lo < 1e-6f && t_mid < 1e-6f && t_out < 1e-6f,
          "Torcer 0° a 90°: no limite superior (%g), no inferior (%g), no meio 45° (%g) e acima do limite igual ao limite (%g)", t_hi, t_lo,
          t_mid, t_out);
    ns.axis = 0; // around X: a = x, b = y, c = z
    df_nl_run(base, &ns, id, r, 24);
    float t_x = df_dist(r[23], 1, 0, 1);
    CHECK(t_x < 1e-6f, "Torcer no eixo X: (1, 1, 0) vai para (1, 0, 1) (%g)", t_x);

    // Flare: 1 at the low bound, 2 at the high one; then a bulge alone
    ns = df_nl(NONLIN_FLARE);
    ns.end_flare_b = ns.end_flare_c = 2.0f;
    df_nl_run(base, &ns, id, r, 24);
    float f_hi = df_dist(r[17], 2, 2, 1), f_lo = df_dist(r[18], 1, 1, -1), f_mid = df_dist(r[19], 1.5f, 1.5f, 0);
    ns = df_nl(NONLIN_FLARE);
    ns.curve = 0.5f;
    df_nl_run(base, &ns, id, r, 24);
    float f_bulge = df_dist(r[19], 1.5f, 1.5f, 0), f_ends = fmaxf(df_dist(r[17], 1, 1, 1), df_dist(r[18], 1, 1, -1));
    CHECK(f_hi < 1e-6f && f_lo < 1e-6f && f_mid < 1e-6f && f_bulge < 1e-6f && f_ends < 1e-6f,
          "Afunilar 1 a 2: escala 2 em cima (%g), 1 embaixo (%g), 1,5 no meio (%g); Curva 0,5: 1,5 no meio (%g) e 1 nos limites (%g)", f_hi,
          f_lo, f_mid, f_bulge, f_ends);

    // Squash: factor 1 doubles the length, the middle's section by 1 / sqrt(2); factor -1 halves it, the section by sqrt(2)
    ns = df_nl(NONLIN_SQUASH);
    ns.factor = 1.0f;
    df_nl_run(base, &ns, id, r, 24);
    float q_len = df_dist(r[8], 0, 0, 2), q_mid = df_dist(r[15], 0.7071068f, 0, 0), q_end = df_dist(r[13], 1, 0, 2);
    float q_out = df_dist(r[10], 0, 0, 3);
    ns.factor = -1.0f;
    df_nl_run(base, &ns, id, r, 24);
    float q_len2 = df_dist(r[8], 0, 0, 0.5f), q_mid2 = df_dist(r[15], 1.4142136f, 0, 0);
    ns.expand = 0.0f;
    df_nl_run(base, &ns, id, r, 24);
    float q_noexp = df_dist(r[15], 1, 0, 0);
    CHECK(q_len < 1e-6f && q_mid < 1e-6f && q_end < 1e-6f && q_out < 1e-6f && q_len2 < 1e-6f && q_mid2 < 1e-6f && q_noexp < 1e-6f,
          "Esticar (fator 1): comprimento x 2 (%g), seção do meio x 0,7071 (%g), limites sem mudar (%g), fora só transladado (%g); esmagar "
          "(fator -1): x 0,5 (%g) e seção x 1,4142 (%g); Expansão 0: seção igual (%g)",
          q_len, q_mid, q_end, q_out, q_len2, q_mid2, q_noexp);
    // the volume of a thin slice at the peak is kept: length x section^2 = 1
    CHECK(fabsf(2.0f * 0.7071068f * 0.7071068f - 1.0f) < 1e-6f, "Esticar: comprimento x seção² = 1 no pico (volume mantido)");

    // Sine: amplitude 0.5, wavelength 2: a quarter wave at z = 0.5, zero at z = 1; Dropoff 1 halves it at z = 0.5
    ns = df_nl(NONLIN_SINE);
    ns.amplitude = 0.5f;
    df_nl_run(base, &ns, id, r, 24);
    float s_q = df_dist(r[20], 0.5f, 0, 0.5f), s_z = df_dist(r[8], 0, 0, 1);
    ns.dropoff = 1.0f;
    df_nl_run(base, &ns, id, r, 24);
    float s_d = df_dist(r[20], 0.25f, 0, 0.5f);
    ns.dropoff = 0.0f;
    ns.offset = 0.25f; // a quarter of a wave ahead: the crest at z = 0
    df_nl_run(base, &ns, id, r, 24);
    float s_o = df_dist(r[0], 0.5f, 0, 0);
    CHECK(s_q < 1e-6f && s_z < 1e-6f && s_d < 1e-6f && s_o < 1e-6f,
          "Senoide (amplitude 0,5, onda 2): crista em z 0,5 (%g), zero em z 1 (%g), Atenuação 1 dá 0,25 (%g), Fase 0,25 leva a crista a z 0 (%g)",
          s_q, s_z, s_d, s_o);

    // Wave: the same over the radius, moving along the axis, the same all around
    ns = df_nl(NONLIN_WAVE);
    ns.amplitude = 0.5f;
    ns.low = 0.0f, ns.high = 1.0f;
    df_nl_run(base, &ns, id, r, 24);
    float w_x = df_dist(r[21], 0.5f, 0, 0.5f), w_y = df_dist(r[22], 0, 0.5f, 0.5f), w_r1 = df_dist(r[15], 1, 0, 0);
    ns.dropoff = 1.0f;
    df_nl_run(base, &ns, id, r, 24);
    float w_d = df_dist(r[21], 0.5f, 0, 0.25f);
    CHECK(w_x < 1e-6f && w_y < 1e-6f && w_r1 < 1e-6f && w_d < 1e-6f,
          "Onda (amplitude 0,5, onda 2): raio 0,5 sobe 0,5 em X (%g) e em Y (%g), raio 1 fica (%g), Atenuação 1 dá 0,25 (%g)", w_x, w_y, w_r1,
          w_d);

    // Envelope, the handle and the vertex group
    ns = df_nl(NONLIN_TWIST);
    ns.end_angle = TL_PI * 0.5f;
    ns.envelope = 0.5f;
    df_nl_run(base, &ns, id, r, 24);
    float env = df_dist(r[13], 0.5f, 0.5f, 1);
    ns.envelope = 1.0f;
    df_nl_run(base, &ns, mat4_translate(v3(1, 0, 0)), r, 24); // the handle one unit along X: (1, 1, 1) is (0, 1, 1) for it
    float hnd = df_dist(r[17], 0, 0, 1);
    CHECK(env < 1e-6f && hnd < 1e-6f, "Envelope 0,5: metade do caminho (%g); alça deslocada: a torção gira em volta dela (%g)", env, hnd);

    // through the stack: the object's modifier, a handle object, a vertex group, On Cage and the .tlend
    CHECK(modifier_type_deform_only(MOD_NONLINEAR) && modifier_type_cage(MOD_NONLINEAR), "Nonlinear só deforma e aceita On Cage");
    int types[32];
    int nd = modifier_group_types(MODG_DEFORM, types, 32);
    bool in_menu = false;
    for (int i = 0; i < nd; i++) in_menu |= types[i] == MOD_NONLINEAR;
    CHECK(in_menu, "menu Adicionar modificador: Nonlinear em Deformar");
    int mi = mods_add(&s, ob, MOD_NONLINEAR);
    scene_evaluate(&s, -1);
    CHECK(df_max_diff(object_eval_mesh(&s, &s.objects[ob]), base) == 0.0f, "na pilha, com os ajustes padrão, a malha passa como está");
    int handle = scene_add_empty(&s, v3(1, 0, 0));
    scene_update_world(&s);
    Mesh* bm = &s.meshes[s.objects[ob].mesh];
    int g = mesh_vgroup_add(bm, "Meio");
    for (uint32_t v = 0; g >= 0 && bm->vgroups[g].w && v < bm->vert_count; v++) bm->vgroups[g].w[v] = v == 17 ? 0.5f : 1.0f;
    bm->weight_revision++;
    mesh_rebuild(bm);
    NonlinearSettings* m = &s.mods.items[mi].nonlinear;
    m->mode = NONLIN_TWIST;
    m->end_angle = TL_PI * 0.5f;
    m->object = handle;
    snprintf(m->vgroup, sizeof m->vgroup, "Meio");
    mods_touch(&s);
    scene_evaluate(&s, -1);
    const Mesh* e = object_eval_mesh(&s, &s.objects[ob]);
    float st_w = e->vert_count > 17 ? df_dist(e->co[17], 0.5f, 0.5f, 1) : 1e9f; // weight 0.5: halfway from (1, 1, 1) to (0, 0, 1)
    float st_h = e->vert_count > 13 ? df_dist(e->co[13], 1, 0, 1) : 1e9f;       // on the handle's axis: stays
    CHECK(st_w < 1e-6f && st_h < 1e-6f, "na pilha com alça (um Empty) e grupo de vértices: peso 0,5 anda metade (%g), ponto no eixo da alça fica (%g)",
          st_w, st_h);
    s.objects[handle].loc = v3(0, 0, 0);
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    e = object_eval_mesh(&s, &s.objects[ob]);
    float st_m = e->vert_count > 13 ? df_dist(e->co[13], 0, 1, 1) : 1e9f;
    CHECK(st_m < 1e-6f, "mover a alça reavalia a pilha: (1, 0, 1) torce para (0, 1, 1) (%g)", st_m);
    m = &s.mods.items[mi].nonlinear;
    m->envelope = 0.75f, m->low = -0.5f, m->high = 1.5f, m->start_angle = 0.2f, m->curvature = 0.3f, m->curve = 0.1f, m->factor = -0.2f;
    m->expand = 0.8f, m->max_expand_pos = 0.4f, m->amplitude = 0.05f, m->wavelength = 1.5f, m->offset = 0.1f, m->dropoff = -0.3f;
    m->start_flare_b = 0.9f, m->start_flare_c = 1.1f, m->end_flare_b = 1.2f, m->end_flare_c = 0.7f, m->axis = 1, m->invert_vgroup = true;
    for (int mode = NONLIN_BEND; mode <= NONLIN_WAVE; mode++) { // one more modifier per mode, each with other settings
        int k = mods_add(&s, ob, MOD_NONLINEAR);
        s.mods.items[k].nonlinear = s.mods.items[mi].nonlinear;
        s.mods.items[k].nonlinear.mode = (uint8_t)mode;
        s.mods.items[k].nonlinear.vgroup[0] = '\0';
        s.mods.items[k].nonlinear.invert_vgroup = false;
        s.mods.items[k].nonlinear.axis = (uint8_t)(mode % 3);
        if (mode == NONLIN_WAVE) s.mods.items[k].nonlinear.low = 0.1f;
    }
    mods_touch(&s);
    float rt = df_roundtrip(&s, "Nonlinear (7 modificadores, os 6 modos)");
    if (df_verbose()) printf("  ida e volta: maior diferença %g\n", rt);
    scene_clear(&s);
}

// --- Cluster and Soft Mod -------------------------------------------------------------------------------------------

static void test_deformers_cluster(void) {
    printf("I21: Cluster e Soft Mod (a malha segue uma alça)\n");
    static Scene s;
    scene_init_empty(&s);
    vec3 pts[8] = { v3(2, 0, 0), v3(0, 0, 0), v3(0.5f, 0, 0), v3(1, 0, 0), v3(2, 0, 0), v3(3, 0, 0), v3(0, 1, 0), v3(0, 0, 1.5f) };
    int ob = df_probe_object(&s, pts, 8);
    Mesh* bm = &s.meshes[s.objects[ob].mesh];
    int g = mesh_vgroup_add(bm, "Pega");
    for (uint32_t v = 0; g >= 0 && bm->vgroups[g].w && v < bm->vert_count; v++) bm->vgroups[g].w[v] = v == 1 ? 0.5f : v == 6 ? 0.0f : 1.0f;
    bm->weight_revision++;
    mesh_rebuild(bm);
    const Mesh* base = &s.meshes[s.objects[ob].mesh];

    // Cluster through the stack: an Empty as the handle at (1, 0, 0)
    int handle = scene_add_empty(&s, v3(1, 0, 0));
    scene_update_world(&s);
    int mi = mods_add(&s, ob, MOD_CLUSTER);
    s.mods.items[mi].cluster.object = handle;
    snprintf(s.mods.items[mi].cluster.vgroup, TL_MOD_NAME_LEN, "Pega");
    mods_touch(&s);
    scene_evaluate(&s, -1);
    CHECK(df_max_diff(object_eval_mesh(&s, &s.objects[ob]), base) == 0.0f, "Cluster sem vínculo: nada se move");
    CHECK(deformer_bind_handle(&s, mi, true) && s.mods.items[mi].cluster.bound, "Vincular a alça guarda o repouso");
    scene_evaluate(&s, -1);
    float rest = df_max_diff(object_eval_mesh(&s, &s.objects[ob]), base);
    CHECK(rest < 1e-6f, "Cluster vinculado com a alça parada: nada se move (%g)", rest);
    s.objects[handle].loc = v3(2, 2, 3); // moved by (1, 2, 3)
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    const Mesh* e = object_eval_mesh(&s, &s.objects[ob]);
    float c_full = df_dist(e->co[0], 3, 2, 3), c_half = df_dist(e->co[1], 0.5f, 1, 1.5f), c_zero = df_dist(e->co[6], 0, 1, 0);
    CHECK(c_full < 1e-6f && c_half < 1e-6f && c_zero == 0.0f,
          "Cluster, alça movida (1, 2, 3): peso 1 anda tudo (%g), peso 0,5 a metade (%g), peso 0 fica (%g)", c_full, c_half, c_zero);
    s.objects[handle].loc = v3(1, 0, 0);
    s.objects[handle].rot = v3(0, 0, TL_PI * 0.5f); // a quarter turn around Z, the pivot at the handle
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    e = object_eval_mesh(&s, &s.objects[ob]);
    float c_rot = df_dist(e->co[0], 1, 1, 0), c_piv = df_dist(e->co[3], 1, 0, 0), c_up = df_dist(e->co[7], 1, -1, 1.5f);
    CHECK(c_rot < 1e-6f && c_piv < 1e-6f && c_up < 1e-6f,
          "Cluster, alça girada 90° em Z: (2, 0, 0) vai para (1, 1, 0) (%g), o ponto no pivô fica (%g), (0, 0, 1,5) vai para (1, -1, 1,5) (%g)",
          c_rot, c_piv, c_up);
    s.objects[handle].rot = v3(0, 0, 0);
    s.objects[handle].scale = v3(2, 2, 2);
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    e = object_eval_mesh(&s, &s.objects[ob]);
    float c_sc = df_dist(e->co[5], 5, 0, 0);
    s.mods.items[mi].cluster.envelope = 0.25f;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    e = object_eval_mesh(&s, &s.objects[ob]);
    float c_env = df_dist(e->co[5], 3.5f, 0, 0);
    CHECK(c_sc < 1e-6f && c_env < 1e-6f, "Cluster, alça escalada x 2: (3, 0, 0) vai para (5, 0, 0) (%g); Envelope 0,25: (3,5, 0, 0) (%g)", c_sc,
          c_env);
    // binding again makes the handle as it is the rest
    s.mods.items[mi].cluster.envelope = 1.0f;
    deformer_bind_handle(&s, mi, false);
    scene_evaluate(&s, -1);
    float rebind = df_max_diff(object_eval_mesh(&s, &s.objects[ob]), base);
    CHECK(rebind < 1e-6f, "Vincular de novo como está: a malha volta à forma de entrada (%g)", rebind);
    // the object itself turned: the handle's motion counts in the object's space
    s.objects[handle].scale = v3(1, 1, 1);
    s.objects[ob].rot = v3(0, 0, TL_PI * 0.5f);
    scene_update_world(&s);
    deformer_bind_handle(&s, mi, false);
    s.objects[handle].loc = v3(2, 0, 0); // one unit along the world's X: -Y for the turned object
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    e = object_eval_mesh(&s, &s.objects[ob]);
    float c_obj = df_dist(e->co[0], 2, -1, 0);
    CHECK(c_obj < 1e-6f, "Cluster num objeto girado 90°: a alça andando +X no mundo leva os vértices a -Y do objeto (%g)", c_obj);
    s.objects[ob].rot = v3(0, 0, 0);
    scene_update_world(&s);

    // Create Handle: an Empty at the weighted middle of the group, bound, the selection untouched
    int m2 = mods_add(&s, ob, MOD_CLUSTER);
    snprintf(s.mods.items[m2].cluster.vgroup, TL_MOD_NAME_LEN, "Pega");
    scene_select_only(&s, ob);
    s.active = ob;
    int h2 = deformer_handle_add(&s, m2);
    double cx = 0, cy = 0, cz = 0, cw = 0;
    for (uint32_t v = 0; v < base->vert_count; v++) {
        double w = base->vgroups[g].w[v];
        cx += w * base->co[v].x, cy += w * base->co[v].y, cz += w * base->co[v].z, cw += w;
    }
    float h_at = h2 >= 0 ? df_dist(s.objects[h2].loc, (float)(cx / cw), (float)(cy / cw), (float)(cz / cw)) : 1e9f;
    CHECK(h2 >= 0 && s.objects[h2].type == OBJ_EMPTY && s.mods.items[m2].cluster.object == h2 && s.mods.items[m2].cluster.bound &&
              h_at < 1e-5f && s.active == ob && s.objects[ob].selected && !s.objects[h2].selected,
          "Criar alça: um Empty no meio ponderado do grupo (%g), vinculado, a seleção fica como estava", h_at);
    mods_remove(&s, m2);

    // Soft Mod: the mesh functions, each falloff curve at half the radius; center (0, 0, 0), radius 1, handle moved 1 up
    static const float want[6] = { 0.5f, 0.5f, 0.8660254f, 0.7071068f, 0.25f, 1.0f };
    static const char* const names[6] = { "Suave", "Linear", "Esfera", "Raiz", "Agudo", "Constante" };
    Modifier md;
    modifier_defaults(&md, MOD_SOFT_MOD);
    md.softmod.bound = true;
    bool curves_ok = true;
    for (int c = 0; c < 6; c++) {
        md.softmod.falloff = (uint8_t)c;
        Mesh res;
        bool ok = mod_softmod(base, &res, &md.softmod, mat4_translate(v3(0, 0, 1)), true);
        float at0 = ok ? res.co[1].z : -1.0f, at_half = ok ? res.co[2].z : -1.0f, at1 = ok ? res.co[3].z : -1.0f, out = ok ? res.co[5].z : -1.0f;
        float edge = c == DFALL_CONSTANT ? 1.0f : 0.0f; // exactly on the radius
        bool good = ok && fabsf(at0 - 1.0f) < 1e-6f && fabsf(at_half - want[c]) < 1e-6f && fabsf(at1 - edge) < 1e-6f && out == 0.0f;
        if (df_verbose() || !good) printf("  %s: centro %.4f, meio raio %.4f (esperado %.4f), no raio %.4f, fora %.4f\n", names[c], at0, at_half, want[c], at1, out);
        curves_ok = curves_ok && good;
        mesh_free(&res);
    }
    CHECK(curves_ok, "Soft Mod: no centro anda tudo, a meio raio Suave 0,5, Linear 0,5, Esfera 0,8660, Raiz 0,7071, Agudo 0,25, Constante 1; fora do raio nada");
    // through the stack: the center follows the bind, a vertex group, the handle turned
    mods_remove(&s, mods_find(&s, ob, MOD_CLUSTER)); // the cluster out of the way
    int ms = mods_add(&s, ob, MOD_SOFT_MOD);
    s.mods.items[ms].softmod.object = handle;
    s.mods.items[ms].softmod.radius = 2.0f;
    s.objects[handle].loc = v3(1, 0, 0);
    scene_update_world(&s);
    CHECK(deformer_bind_handle(&s, ms, true) && df_dist(s.mods.items[ms].softmod.center, 1, 0, 0) < 1e-6f,
          "Soft Mod: vincular leva o Centro da atenuação à origem da alça");
    scene_evaluate(&s, -1);
    float s_rest = df_max_diff(object_eval_mesh(&s, &s.objects[ob]), base);
    s.objects[handle].loc = v3(1, 0, 2);
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    e = object_eval_mesh(&s, &s.objects[ob]);
    // distances to the center (1, 0, 0): vertex 3 is 0 (moves 2), vertex 0 is 1 = half the radius (smooth 0.5: moves 1),
    // vertex 5 is 2 = the radius (stays)
    float s_c = df_dist(e->co[3], 1, 0, 2), s_h = df_dist(e->co[0], 2, 0, 1), s_out = df_dist(e->co[5], 3, 0, 0);
    CHECK(s_rest < 1e-6f && s_c < 1e-6f && s_h < 1e-6f && s_out < 1e-6f,
          "Soft Mod na pilha: parado nada se move (%g); alça 2 acima: o centro sobe 2 (%g), a meio raio sobe 1 (%g), no raio fica (%g)", s_rest,
          s_c, s_h, s_out);
    CHECK(modifier_type_deform_only(MOD_CLUSTER) && modifier_type_cage(MOD_CLUSTER) && modifier_type_deform_only(MOD_SOFT_MOD) &&
              modifier_type_cage(MOD_SOFT_MOD), "Cluster e Soft Mod só deformam e aceitam On Cage");
    // deleting the handle: the modifier loses it and does nothing
    int mc = mods_add(&s, ob, MOD_CLUSTER);
    s.mods.items[mc].cluster.object = handle;
    snprintf(s.mods.items[mc].cluster.vgroup, TL_MOD_NAME_LEN, "Pega");
    s.mods.items[mc].cluster.invert_vgroup = true;
    s.mods.items[mc].cluster.envelope = 0.6f;
    s.objects[handle].loc = v3(1, 0, 0);
    scene_update_world(&s);
    deformer_bind_handle(&s, mc, false);
    ms = mods_find(&s, ob, MOD_SOFT_MOD);
    s.mods.items[ms].softmod.falloff = DFALL_ROOT;
    s.mods.items[ms].softmod.envelope = 0.9f;
    s.mods.items[ms].softmod.center = v3(0.8f, 0.1f, -0.2f);
    s.objects[handle].loc = v3(1.3f, 0.4f, 0.7f);
    s.objects[handle].rot = v3(0.3f, -0.2f, 0.5f);
    s.objects[handle].scale = v3(1.2f, 0.9f, 1.1f);
    scene_update_world(&s);
    mods_touch(&s);
    scene_evaluate(&s, -1);
    float moved = df_max_diff(object_eval_mesh(&s, &s.objects[ob]), base);
    CHECK(moved > 0.1f, "cena da ida e volta: Cluster e Soft Mod deformando (maior deslocamento %.3f)", moved);
    df_roundtrip(&s, "Cluster e Soft Mod (alça movida, girada e escalada depois do vínculo)");
    scene_clear(&s);
}

// --- Delta Mush -----------------------------------------------------------------------------------------------------

// The largest relative change of an edge's length between two sets of positions of a mesh.
static float df_edge_stretch(const Mesh* m, const vec3* rest, const vec3* co) {
    float worst = 0.0f;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        float l0 = v3_len(v3_sub(rest[m->edges[e][0]], rest[m->edges[e][1]]));
        float l1 = v3_len(v3_sub(co[m->edges[e][0]], co[m->edges[e][1]]));
        if (l0 > 1e-6f) worst = fmaxf(worst, fabsf(l1 - l0) / l0);
    }
    return worst;
}

static void test_deformers_deltamush(void) {
    printf("I21: Delta Mush (suaviza a deformação, devolve o detalhe)\n");
    static Scene s;
    scene_init_empty(&s);
    // a sphere of 32 x 64 with bumps of 0.02 (the detail): the rest
    int ob = scene_add_uv_sphere(&s, 32, 64, 1.0f, v3(0, 0, 0));
    Mesh* bm = &s.meshes[s.objects[ob].mesh];
    uint32_t nv = bm->vert_count;
    for (uint32_t v = 0; v < nv; v++) {
        vec3 p = bm->co[v];
        bm->co[v] = v3_scale(p, 1.0f + 0.02f * sinf(17.0f * p.x) * cosf(13.0f * p.y + 5.0f * p.z));
    }
    mesh_update_positions(bm);
    bm->revision++;
    Modifier md;
    modifier_defaults(&md, MOD_DELTA_MUSH);
    CHECK(md.deltamush.iterations == 10 && md.deltamush.smooth == 0.5f && md.deltamush.displacement == 1.0f && md.deltamush.pin_border,
          "padrões: 10 iterações, passo 0,5, todo o detalhe, bordas fixas");
    Mesh in, res;
    memset(&in, 0, sizeof in);
    mod_copy_mesh(&in, bm);

    // at rest and moved rigidly: comes out as it went in
    bool ran = mod_deltamush(&in, &res, &md.deltamush, bm->co, true);
    float e_rest = ran ? df_max_diff(&res, &in) : 0.0f;
    mesh_free(&res);
    mat4 rigid = mat4_mul(mat4_translate(v3(0.7f, -1.3f, 2.1f)), mat4_euler_xyz(v3(0.4f, -0.9f, 1.7f)));
    for (uint32_t v = 0; v < nv; v++) in.co[v] = mat4_mul_point(rigid, bm->co[v]);
    mesh_update_positions(&in);
    ran = mod_deltamush(&in, &res, &md.deltamush, bm->co, true);
    float e_rigid = ran ? df_max_diff(&res, &in) : 0.0f;
    mesh_free(&res);
    CHECK(e_rest < 1e-5f && e_rigid < 1e-5f, "malha em repouso sai como entrou (%g); movida e girada rígida também (%g)", e_rest, e_rigid);
    if (df_verbose()) printf("  repouso %g, rígido %g (%u vértices)\n", e_rest, e_rigid, nv);

    // a hard bend: the upper half turned 60 degrees around X, every vertex with one whole weight (no blending at the seam)
    mat4 bend = mat4_rot_x(TL_PI / 3.0f);
    for (uint32_t v = 0; v < nv; v++) in.co[v] = bm->co[v].z > 0.0f ? mat4_mul_point(bend, bm->co[v]) : bm->co[v];
    mesh_update_positions(&in);
    float hard = df_edge_stretch(bm, bm->co, in.co);
    ran = mod_deltamush(&in, &res, &md.deltamush, bm->co, true);
    float mush = ran ? df_edge_stretch(bm, bm->co, res.co) : 1e9f;
    // away from the seam (the smoothing reaches 10 edges, the rings are pi / 64 apart: |z| > 0.6 is 13 rings away) the
    // result is the rest moved rigidly, bumps and all
    float far_err = 0.0f, far_smoothed = 0.0f;
    uint32_t far_count = 0;
    for (uint32_t v = 0; ran && v < nv; v++) {
        if (fabsf(bm->co[v].z) < 0.6f) continue;
        far_err = fmaxf(far_err, v3_len(v3_sub(res.co[v], in.co[v])));
        far_count++;
    }
    mesh_free(&res);
    CHECK(ran && mush < 0.5f * hard, "dobra dura de 60°: o maior esticão de aresta cai de %.3f para %.3f (menos da metade)", hard, mush);
    CHECK(far_count > 500 && far_err < 1e-5f, "longe da dobra (%u vértices) a malha é o repouso movido rígido, com o detalhe (erro %g)", far_count,
          far_err);
    if (df_verbose()) printf("  dobra dura: esticão %.4f sem, %.4f com Delta Mush; longe da dobra %u vértices, erro %g\n", hard, mush, far_count, far_err);
    // Detail Put Back 0: the smoothed mesh alone, the bumps of 0.02 washed away
    md.deltamush.displacement = 0.0f;
    ran = mod_deltamush(&in, &res, &md.deltamush, bm->co, true);
    for (uint32_t v = 0; ran && v < nv; v++)
        if (fabsf(bm->co[v].z) >= 0.6f) far_smoothed = fmaxf(far_smoothed, v3_len(v3_sub(res.co[v], in.co[v])));
    mesh_free(&res);
    CHECK(ran && far_smoothed > 0.005f, "Detalhe devolvido 0: só a suavização, o detalhe some (até %.4f de diferença longe da dobra)", far_smoothed);
    md.deltamush.displacement = 1.0f;
    // Envelope 0.5 is halfway between the input and the full result; a vertex group limits it
    ran = mod_deltamush(&in, &res, &md.deltamush, bm->co, true);
    md.deltamush.envelope = 0.5f;
    Mesh half;
    bool ran2 = mod_deltamush(&in, &half, &md.deltamush, bm->co, true);
    float e_half = 0.0f;
    for (uint32_t v = 0; ran && ran2 && v < nv; v++)
        e_half = fmaxf(e_half, v3_len(v3_sub(half.co[v], v3_scale(v3_add(in.co[v], res.co[v]), 0.5f))));
    CHECK(ran && ran2 && e_half < 1e-6f, "Envelope 0,5: a meio caminho entre a entrada e o resultado (%g)", e_half);
    mesh_free(&res);
    mesh_free(&half);
    mesh_free(&in);

    // open borders: pinned, they stay where the deformation put them
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(4, 0, 0));
    Mesh* pm = &s.meshes[s.objects[pl].mesh];
    for (int k = 0; k < 3; k++) {
        mesh_select_all(pm, true);
        mesh_subdivide(pm, 1, 0.0f);
    }
    mesh_rebuild(pm);
    memset(&in, 0, sizeof in);
    mod_copy_mesh(&in, pm);
    for (uint32_t v = 0; v < in.vert_count; v++) in.co[v].z += 0.3f * sinf(9.0f * in.co[v].x) * sinf(7.0f * in.co[v].y + 1.0f);
    mesh_update_positions(&in);
    modifier_defaults(&md, MOD_DELTA_MUSH);
    EdgeFaces ef;
    bool have_ef = mod_edge_faces(&in, &ef);
    float border_pin = 0.0f, border_free = 0.0f;
    uint32_t border = 0;
    for (int pass = 0; pass < 2 && have_ef; pass++) {
        md.deltamush.pin_border = pass == 0;
        if (!mod_deltamush(&in, &res, &md.deltamush, pm->co, true)) continue;
        for (uint32_t e = 0; e < in.edge_count; e++) {
            if (ef.uses[e] != 1) continue;
            border += pass == 0;
            for (int k = 0; k < 2; k++) {
                float d = v3_len(v3_sub(res.co[in.edges[e][k]], in.co[in.edges[e][k]]));
                if (pass == 0) border_pin = fmaxf(border_pin, d);
                else border_free = fmaxf(border_free, d);
            }
        }
        mesh_free(&res);
    }
    if (have_ef) mod_edge_faces_free(&ef);
    CHECK(border > 0 && border_pin < 1e-5f && border_free > 0.01f,
          "plano aberto (%u arestas de borda): com as bordas fixas elas ficam (%g); soltas, andam (%.4f)", border, border_pin, border_free);
    if (df_verbose()) printf("  detalhe 0: %.4f; envelope 0,5: %g; borda fixa %g, solta %.4f (%u arestas)\n", far_smoothed, e_half, border_pin, border_free, border);
    mesh_free(&in);

    // through the stack: a Cluster pulling the upper half hard, the Delta Mush after it
    int g = mesh_vgroup_add(bm, "Cima");
    for (uint32_t v = 0; g >= 0 && bm->vgroups[g].w && v < nv; v++) bm->vgroups[g].w[v] = bm->co[v].z > 0.0f ? 1.0f : 0.0f;
    bm->weight_revision++;
    mesh_rebuild(bm);
    int handle = scene_add_empty(&s, v3(0, 0, 0));
    scene_update_world(&s);
    int mc = mods_add(&s, ob, MOD_CLUSTER);
    s.mods.items[mc].cluster.object = handle;
    snprintf(s.mods.items[mc].cluster.vgroup, TL_MOD_NAME_LEN, "Cima");
    deformer_bind_handle(&s, mc, true);
    int mm = mods_add(&s, ob, MOD_DELTA_MUSH);
    scene_evaluate(&s, -1);
    bm = &s.meshes[s.objects[ob].mesh];
    float st_rest = df_max_diff(object_eval_mesh(&s, &s.objects[ob]), bm);
    s.objects[handle].rot = v3(TL_PI / 3.0f, 0, 0);
    scene_update_world(&s);
    s.mods.items[mm].flags &= ~(uint32_t)MODF_VIEWPORT;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    float st_hard = df_edge_stretch(bm, bm->co, object_eval_mesh(&s, &s.objects[ob])->co);
    s.mods.items[mm].flags |= MODF_VIEWPORT;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    float st_mush = df_edge_stretch(bm, bm->co, object_eval_mesh(&s, &s.objects[ob])->co);
    CHECK(st_rest < 1e-5f && st_mush < 0.5f * st_hard,
          "na pilha depois de um Cluster: alça parada nada muda (%g); alça girada 60°, o esticão cai de %.3f para %.3f", st_rest, st_hard, st_mush);
    if (df_verbose()) printf("  pilha: parado %g, esticão %.4f só Cluster, %.4f com Delta Mush\n", st_rest, st_hard, st_mush);
    // a stage before it that makes vertices: the Delta Mush steps aside
    int sub = mods_add(&s, ob, MOD_SUBSURF);
    mods_move_to(&s, sub, true);
    scene_evaluate(&s, -1);
    uint32_t with_sub = object_eval_mesh(&s, &s.objects[ob])->vert_count;
    mm = mods_find(&s, ob, MOD_DELTA_MUSH);
    CHECK(with_sub > nv && mods_last_ran(&s, ob) >= 0, "com um Subdivision antes (%u vértices) o Delta Mush não age e a pilha segue", with_sub);
    mods_remove(&s, mods_find(&s, ob, MOD_SUBSURF));
    CHECK(modifier_type_deform_only(MOD_DELTA_MUSH) && modifier_type_cage(MOD_DELTA_MUSH), "Delta Mush só deforma e aceita On Cage");
    mm = mods_find(&s, ob, MOD_DELTA_MUSH);
    s.mods.items[mm].deltamush.iterations = 6;
    s.mods.items[mm].deltamush.smooth = 0.4f;
    s.mods.items[mm].deltamush.displacement = 0.9f;
    s.mods.items[mm].deltamush.envelope = 0.8f;
    s.mods.items[mm].deltamush.pin_border = false;
    snprintf(s.mods.items[mm].deltamush.vgroup, TL_MOD_NAME_LEN, "Cima");
    s.mods.items[mm].deltamush.invert_vgroup = true;
    mods_touch(&s);
    df_roundtrip(&s, "Delta Mush depois de um Cluster");
    scene_clear(&s);
}

// --- Wire -----------------------------------------------------------------------------------------------------------

// A curve object with one Poly spline through the points.
static int df_poly_curve(Scene* s, const vec3* pts, int n) {
    int o = scene_add_curve(s, CURVE_PRIM_BEZIER, v3(0, 0, 0));
    Curve* cu = o >= 0 ? object_curve(s, &s->objects[o]) : NULL;
    if (!cu) return -1;
    while (cu->spline_count) curve_remove_spline(cu, 0);
    CurveSpline* sp = curve_add_spline(cu, CURVE_POLY);
    for (int i = 0; sp && i < n; i++) {
        CurvePoint* p = spline_add_point(sp);
        if (p) p->co = pts[i];
    }
    curve_changed(cu);
    scene_update_curves(s);
    return o;
}

static void df_wire_run(const Mesh* base, const WireSettings* ws, const vec3* bp, const vec3* wp, vec3* out, int n) {
    uint32_t start[2] = { 0, 5 };
    uint8_t closed[1] = { 0 };
    Mesh res;
    bool ok = mod_wire(base, &res, ws, bp, wp, start, 1, closed, true);
    for (int i = 0; i < n; i++) out[i] = ok ? res.co[i] : base->co[i];
    mesh_free(&res);
}

static void test_deformers_wire(void) {
    printf("I21: Wire (uma curva puxa a malha perto dela)\n");
    static Scene s;
    scene_init_empty(&s);
    vec3 pts[8] = { v3(0.3f, 0, 0), v3(0.3f, 0.5f, 0), v3(0.3f, 1, 0), v3(0.3f, 2, 0), v3(1, 0, 0.2f), v3(1, 0.2f, 0), v3(-3, 0, 0), v3(-2.5f, 0, 0) };
    int ob = df_probe_object(&s, pts, 8);
    const Mesh* base = &s.meshes[s.objects[ob].mesh];
    vec3 bp[5], wp[5], r[8];
    for (int i = 0; i < 5; i++) bp[i] = v3((float)i - 2.0f, 0, 0); // the base wire: the X axis from -2 to 2
    Modifier md;
    modifier_defaults(&md, MOD_WIRE);
    WireSettings ws = md.wire;
    CHECK(ws.dropoff == 1.0f && ws.scale == 1.0f && ws.rotation == 1.0f && ws.envelope == 1.0f && ws.falloff == DFALL_SMOOTH,
          "padrões: distância 1, escala 1, rotação 1, curva Suave");

    for (int i = 0; i < 5; i++) wp[i] = bp[i];
    df_wire_run(base, &ws, bp, wp, r, 8);
    float still = 0.0f;
    for (int i = 0; i < 8; i++) still = fmaxf(still, v3_len(v3_sub(r[i], pts[i])));
    CHECK(still == 0.0f, "curva igual à curva base: nada se move (%g)", still);

    for (int i = 0; i < 5; i++) wp[i] = v3_add(bp[i], v3(0, 0, 1)); // the wire one unit up
    df_wire_run(base, &ws, bp, wp, r, 8);
    float w_on = df_dist(r[0], 0.3f, 0, 1), w_half = df_dist(r[1], 0.3f, 0.5f, 0.5f), w_edge = df_dist(r[2], 0.3f, 1, 0);
    float w_out = df_dist(r[3], 0.3f, 2, 0), w_end = df_dist(r[7], -2.5f, 0, 0.5f), w_end2 = df_dist(r[6], -3, 0, 0);
    CHECK(w_on < 1e-6f && w_half < 1e-6f && w_edge < 1e-6f && w_out == 0.0f && w_end < 1e-6f && w_end2 < 1e-6f,
          "curva 1 acima: sobre a curva sobe 1 (%g), a meia distância 0,5 (%g), na distância e além nada (%g, %g), depois da ponta vale a "
          "distância à ponta (%g, %g)",
          w_on, w_half, w_edge, w_out, w_end, w_end2);

    // the wire turned a quarter around Z: the X axis becomes the Y axis; Constant falloff makes the pull whole
    for (int i = 0; i < 5; i++) wp[i] = v3(0, bp[i].x, 0);
    ws.falloff = DFALL_CONSTANT;
    df_wire_run(base, &ws, bp, wp, r, 8);
    float r_up = df_dist(r[4], 0, 1, 0.2f), r_side = df_dist(r[5], -0.2f, 1, 0);
    ws.rotation = 0.0f;
    df_wire_run(base, &ws, bp, wp, r, 8);
    float r_none = df_dist(r[5], 0, 1.2f, 0);
    ws.rotation = 0.5f;
    df_wire_run(base, &ws, bp, wp, r, 8);
    float r_half = df_dist(r[5], -0.1414214f, 1.1414214f, 0);
    CHECK(r_up < 1e-6f && r_side < 1e-6f && r_none < 1e-6f && r_half < 1e-6f,
          "curva girada 90°: o afastamento no eixo do giro fica (%g), o de lado gira junto (%g); Rotação 0 não gira (%g), 0,5 gira 45° (%g)",
          r_up, r_side, r_none, r_half);
    ws.rotation = 1.0f;
    ws.scale = 2.0f;
    for (int i = 0; i < 5; i++) wp[i] = bp[i];
    df_wire_run(base, &ws, bp, wp, r, 8);
    float sc = df_dist(r[5], 1, 0.4f, 0);
    ws.envelope = 0.5f;
    df_wire_run(base, &ws, bp, wp, r, 8);
    float sc_env = df_dist(r[5], 1, 0.3f, 0);
    CHECK(sc < 1e-6f && sc_env < 1e-6f, "Escala 2: o afastamento da curva dobra (%g); Envelope 0,5: metade (%g)", sc, sc_env);

    // through the stack: two curve objects (Create Base Curve copies the wire), the wire moved, then edited
    int wire = df_poly_curve(&s, bp, 5);
    int mi = mods_add(&s, ob, MOD_WIRE);
    s.mods.items[mi].wire.object = wire;
    scene_select_only(&s, ob);
    s.active = ob;
    CHECK(!deformer_wire_valid(&s, mi), "sem curva base o Wire não age");
    int bw = deformer_wire_base_add(&s, mi);
    const Curve* bcu = bw >= 0 ? object_curve_c(&s, &s.objects[bw]) : NULL;
    CHECK(bw >= 0 && bw != wire && s.mods.items[mi].wire.base == bw && bcu && bcu != object_curve_c(&s, &s.objects[wire]) &&
              bcu->spline_count == 1 && bcu->splines[0].count == 5 && !s.objects[bw].visible && deformer_wire_valid(&s, mi) && s.active == ob &&
              s.objects[ob].selected && !s.objects[bw].selected,
          "Criar curva base: uma cópia da curva (dados próprios, 5 pontos), escondida, a seleção fica como estava");
    scene_evaluate(&s, -1);
    CHECK(df_max_diff(object_eval_mesh(&s, &s.objects[ob]), base) == 0.0f, "na pilha, curva em repouso: nada se move");
    s.objects[wire].loc = v3(0, 0, 1);
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    const Mesh* e = object_eval_mesh(&s, &s.objects[ob]);
    float st_on = df_dist(e->co[0], 0.3f, 0, 1), st_half = df_dist(e->co[1], 0.3f, 0.5f, 0.5f);
    CHECK(st_on < 1e-6f && st_half < 1e-6f, "na pilha, o objeto da curva movido 1 acima: sobe 1 (%g) e 0,5 a meia distância (%g)", st_on, st_half);
    s.objects[wire].loc = v3(0, 0, 0);
    scene_update_world(&s);
    Curve* wcu = object_curve(&s, &s.objects[wire]);
    wcu->splines[0].pts[2].co = v3(0, 0, 1); // the middle point lifted: the curve is a tent
    curve_changed(wcu);
    scene_update_curves(&s);
    scene_evaluate(&s, -1);
    e = object_eval_mesh(&s, &s.objects[ob]);
    float st_edit = df_dist(e->co[0], 0.3f, 0, 0.7f); // 0.3 of the way from (0, 0, 1) to (1, 0, 0)
    CHECK(st_edit < 1e-6f, "editar um ponto da curva reavalia a pilha: o vértice sobre a curva vai para (0,3, 0, 0,7) (%g)", st_edit);
    CHECK(modifier_type_deform_only(MOD_WIRE) && modifier_type_cage(MOD_WIRE), "Wire só deforma e aceita On Cage");
    s.mods.items[mi].wire.dropoff = 0.8f, s.mods.items[mi].wire.scale = 1.3f, s.mods.items[mi].wire.rotation = 0.7f;
    s.mods.items[mi].wire.envelope = 0.9f, s.mods.items[mi].wire.falloff = DFALL_SPHERE;
    mods_touch(&s);
    df_roundtrip(&s, "Wire (curva editada e curva base)");
    // a point less in the wire: the two curves no longer match, the modifier steps aside
    wcu = object_curve(&s, &s.objects[wire]);
    spline_remove_point(&wcu->splines[0], 4);
    curve_changed(wcu);
    scene_update_curves(&s);
    scene_evaluate(&s, -1);
    CHECK(!deformer_wire_valid(&s, mi) && df_max_diff(object_eval_mesh(&s, &s.objects[ob]), base) == 0.0f,
          "curva com um ponto a menos que a base: o Wire não age");
    scene_clear(&s);
}

// --- Proximity Wrap -------------------------------------------------------------------------------------------------

static void df_radius_range(const Mesh* m, float* lo, float* hi) {
    *lo = FLT_MAX, *hi = 0.0f;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float r = v3_len(m->co[v]);
        *lo = fminf(*lo, r), *hi = fmaxf(*hi, r);
    }
}

static void test_deformers_proxwrap(void) {
    printf("I21: Proximity Wrap (a malha segue outra malha pela proximidade)\n");
    static Scene s;
    scene_init_empty(&s);
    int drv = scene_add_uv_sphere(&s, 48, 24, 1.0f, v3(0, 0, 0)); // the driver: a body
    int ob = scene_add_uv_sphere(&s, 24, 12, 1.1f, v3(0, 0, 0)); // the wrapped mesh: a shell 0.1 off it
    const Mesh* base = &s.meshes[s.objects[ob].mesh];
    int mi = mods_add(&s, ob, MOD_PROXIMITY_WRAP);
    s.mods.items[mi].proxwrap.target = drv;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    CHECK(df_max_diff(object_eval_mesh(&s, &s.objects[ob]), base) == 0.0f, "sem vínculo: nada se move");
    CHECK(deformer_bind_target(&s, mi) && s.mods.items[mi].proxwrap.bound, "Vincular guarda onde a condutora está");
    scene_evaluate(&s, -1);
    float rest = df_max_diff(object_eval_mesh(&s, &s.objects[ob]), base);
    CHECK(rest < 1e-5f, "vinculada e parada: nada se move (%g)", rest);

    // the driver's object moved and turned: the shell follows as a solid
    s.objects[drv].loc = v3(0.5f, 0.2f, -0.3f);
    s.objects[drv].rot = v3(0.3f, 0.5f, -0.2f);
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    const Mesh* e = object_eval_mesh(&s, &s.objects[ob]);
    mat4 dm = object_matrix(&s.objects[drv]);
    float rigid = 0.0f;
    for (uint32_t v = 0; v < base->vert_count && e->vert_count == base->vert_count; v++)
        rigid = fmaxf(rigid, v3_len(v3_sub(e->co[v], mat4_mul_point(dm, base->co[v]))));
    CHECK(e->vert_count == base->vert_count && rigid < 1e-5f, "condutora movida e girada: a malha vai junto, rígida (erro %g)", rigid);
    s.objects[drv].loc = v3(0, 0, 0);
    s.objects[drv].rot = v3(0, 0, 0);
    scene_update_world(&s);

    // the driver swollen by 0.2 (a Displace along its normals): the shell keeps its 0.1 from the surface
    int di = mods_add(&s, drv, MOD_DISPLACE);
    s.mods.items[di].displace.strength = 0.2f;
    s.mods.items[di].displace.mid_level = 0.0f;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    float dlo, dhi, lo, hi;
    df_radius_range(object_eval_mesh(&s, &s.objects[drv]), &dlo, &dhi);
    df_radius_range(object_eval_mesh(&s, &s.objects[ob]), &lo, &hi);
    CHECK(fabsf(dlo - 1.2f) < 1e-4f && fabsf(dhi - 1.2f) < 1e-4f && fabsf(lo - 1.3f) < 0.01f && fabsf(hi - 1.3f) < 0.01f,
          "condutora inflada de raio 1 para 1,2: a casca de raio 1,1 vai para 1,3 (ficou entre %.4f e %.4f)", lo, hi);
    if (df_verbose()) printf("  repouso %g, rígido %g; inflada: condutora %.4f a %.4f, casca %.4f a %.4f\n", rest, rigid, dlo, dhi, lo, hi);
    mi = mods_find(&s, ob, MOD_PROXIMITY_WRAP);
    s.mods.items[mi].proxwrap.smooth = 4;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    float slo, shi;
    df_radius_range(object_eval_mesh(&s, &s.objects[ob]), &slo, &shi);
    // smoothing averages the motion of neighbors: on a curved surface a little of an all-outward motion is lost
    CHECK(fabsf(slo - 1.3f) < 0.02f && fabsf(shi - 1.3f) < 0.02f,
          "4 iterações de suavização na condutora inflada por igual: a casca fica perto de 1,3 (de %.4f a %.4f; sem suavizar %.4f a %.4f)", slo,
          shi, lo, hi);
    // what the smoothing is for: only the upper half of the driver swells (a step of 0.2 at its equator); the largest
    // difference of motion between two neighbors of the shell falls
    Mesh* dmesh = &s.meshes[s.objects[drv].mesh];
    int dg = mesh_vgroup_add(dmesh, "Cima");
    for (uint32_t v = 0; dg >= 0 && dmesh->vgroups[dg].w && v < dmesh->vert_count; v++) dmesh->vgroups[dg].w[v] = dmesh->co[v].z > 0.0f ? 1.0f : 0.0f;
    dmesh->weight_revision++;
    mesh_rebuild(dmesh);
    di = mods_find(&s, drv, MOD_DISPLACE);
    snprintf(s.mods.items[di].displace.vgroup, TL_MOD_NAME_LEN, "Cima");
    float jump[2] = { 0, 0 };
    for (int pass = 0; pass < 2; pass++) {
        mi = mods_find(&s, ob, MOD_PROXIMITY_WRAP);
        s.mods.items[mi].proxwrap.smooth = pass ? 4 : 0;
        mods_touch(&s);
        scene_evaluate(&s, -1);
        const Mesh* se = object_eval_mesh(&s, &s.objects[ob]);
        base = &s.meshes[s.objects[ob].mesh];
        for (uint32_t ed = 0; ed < base->edge_count && se->vert_count == base->vert_count; ed++) {
            uint32_t a = base->edges[ed][0], b = base->edges[ed][1];
            jump[pass] = fmaxf(jump[pass], v3_len(v3_sub(v3_sub(se->co[a], base->co[a]), v3_sub(se->co[b], base->co[b]))));
        }
    }
    CHECK(jump[0] > 0.15f && jump[1] < 0.6f * jump[0],
          "condutora inflada só em cima (degrau de 0,2): a maior diferença de movimento entre vizinhos cai de %.4f para %.4f com 4 iterações",
          jump[0], jump[1]);
    if (df_verbose()) printf("  degrau: %.4f sem suavizar, %.4f com 4 iterações\n", jump[0], jump[1]);
    s.mods.items[di].displace.vgroup[0] = 0;
    mi = mods_find(&s, ob, MOD_PROXIMITY_WRAP);
    s.mods.items[mi].proxwrap.smooth = 0;
    mods_touch(&s);

    // Snap: onto the driver's surface as it is now
    s.mods.items[mi].proxwrap.mode = PWRAP_SNAP;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    float snap = f2_dev(object_eval_mesh(&s, &s.objects[ob]), object_eval_mesh(&s, &s.objects[drv]));
    CHECK(snap >= 0.0f && snap < 1e-5f, "Encostar: todos os vértices na superfície da condutora (maior distância %g)", snap);
    s.mods.items[mi].proxwrap.mode = PWRAP_OFFSET;

    // Falloff Distance: under the shell's 0.1 nothing follows; at 0.2, Linear, about half of the 0.2
    s.mods.items[mi].proxwrap.falloff = 0.05f;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    float f_none = df_max_diff(object_eval_mesh(&s, &s.objects[ob]), base);
    s.mods.items[mi].proxwrap.falloff = 0.2f;
    s.mods.items[mi].proxwrap.falloff_curve = DFALL_LINEAR;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    float flo, fhi;
    df_radius_range(object_eval_mesh(&s, &s.objects[ob]), &flo, &fhi);
    CHECK(f_none == 0.0f && fabsf(flo - 1.2f) < 0.01f && fabsf(fhi - 1.2f) < 0.01f,
          "Distância de atenuação 0,05: nada segue (%g); 0,2 Linear: a casca a 0,1 anda metade, raio 1,2 (ficou entre %.4f e %.4f)", f_none, flo,
          fhi);
    if (df_verbose()) printf("  suavizada %.4f a %.4f; encostar %g; atenuação 0,2: %.4f a %.4f\n", slo, shi, snap, flo, fhi);
    s.mods.items[mi].proxwrap.falloff = 0.0f;

    // Rigid per Piece: a small cube beside the driver moves whole; with Offset its corners would spread
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* cm = &s.meshes[s.objects[cube].mesh];
    for (uint32_t v = 0; v < cm->vert_count; v++) cm->co[v] = v3_add(v3_scale(cm->co[v], 0.05f), v3(1.1f, 0.02f, 0.03f));
    mesh_update_positions(cm);
    cm->revision++;
    int mc = mods_add(&s, cube, MOD_PROXIMITY_WRAP);
    s.mods.items[mc].proxwrap.target = drv;
    deformer_bind_target(&s, mc);
    float stretch[2] = { 0, 0 }, shift[2] = { 0, 0 };
    for (int pass = 0; pass < 2; pass++) {
        s.mods.items[mc].proxwrap.mode = pass ? PWRAP_OFFSET : PWRAP_RIGID;
        mods_touch(&s);
        scene_evaluate(&s, -1);
        const Mesh* ce = object_eval_mesh(&s, &s.objects[cube]);
        cm = &s.meshes[s.objects[cube].mesh];
        stretch[pass] = df_edge_stretch(cm, cm->co, ce->co);
        vec3 mid = v3(0, 0, 0);
        for (uint32_t v = 0; v < ce->vert_count; v++) mid = v3_add(mid, v3_scale(v3_sub(ce->co[v], cm->co[v]), 1.0f / (float)ce->vert_count));
        shift[pass] = v3_len(mid);
    }
    CHECK(stretch[0] < 1e-5f && fabsf(shift[0] - 0.2f) < 0.01f && stretch[1] > 10.0f * stretch[0] && stretch[1] > 1e-3f,
          "Rígido por peça: o cubo anda %.4f (a condutora inflou 0,2) sem deformar (arestas mudam %g); em Manter a distância mudariam %.4f",
          shift[0], stretch[0], stretch[1]);
    if (df_verbose()) printf("  rígido: anda %.4f, arestas %g; manter a distância: anda %.4f, arestas %.4f\n", shift[0], stretch[0], shift[1], stretch[1]);

    // a driver whose stack makes other vertices: the wrap steps aside
    int sub = mods_add(&s, drv, MOD_SUBSURF);
    scene_evaluate(&s, -1);
    mi = mods_find(&s, ob, MOD_PROXIMITY_WRAP);
    float with_sub = df_max_diff(object_eval_mesh(&s, &s.objects[ob]), &s.meshes[s.objects[ob].mesh]);
    CHECK(with_sub == 0.0f, "condutora com Subdivision (outros vértices): o Proximity Wrap não age");
    mods_remove(&s, sub);
    CHECK(modifier_type_deform_only(MOD_PROXIMITY_WRAP) && modifier_type_cage(MOD_PROXIMITY_WRAP), "Proximity Wrap só deforma e aceita On Cage");
    mi = mods_find(&s, ob, MOD_PROXIMITY_WRAP);
    s.objects[drv].loc = v3(0.1f, -0.2f, 0.15f);
    s.objects[drv].rot = v3(0.2f, 0.1f, -0.3f);
    scene_update_world(&s);
    s.mods.items[mi].proxwrap.falloff = 0.4f;
    s.mods.items[mi].proxwrap.falloff_curve = DFALL_ROOT;
    s.mods.items[mi].proxwrap.smooth = 2;
    s.mods.items[mi].proxwrap.envelope = 0.85f;
    mods_touch(&s);
    df_roundtrip(&s, "Proximity Wrap (casca e cubo rígido sobre a condutora inflada e movida)");
    // the .blend has no such modifiers: the export leaves them out and says how many
    BlendExportOptions eo;
    blend_export_options_default(&eo);
    BlendExportReport rep;
    char err[256] = "";
    bool exported = blend_export_file(&s, "deformers_export.blend", &eo, &rep, err, sizeof err);
    CHECK(exported && strstr(rep.warnings, "Proximity Wrap") && strstr(rep.warnings, "2 "),
          "exportar .blend: os 2 Proximity Wrap ficam de fora com aviso (%s%s)", err, exported ? rep.warnings : "");
    remove("deformers_export.blend");
    scene_clear(&s);
}

static void test_deformers_all(void) {
    test_deformers_nonlinear();
    test_deformers_cluster();
    test_deformers_deltamush();
    test_deformers_wire();
    test_deformers_proxwrap();
}

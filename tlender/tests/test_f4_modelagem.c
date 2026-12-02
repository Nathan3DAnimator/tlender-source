// Plan block F4-8 (modeling, sculpting, lookdev): one mode per item (`tlender_tests i26`, ...), `f4modelagem` runs them
// all. Included by test_core.c after test_geonodes.c.
#include "mod_mesh.h"
#include "mod_ops.h"
#include "modifier_types.h"
#include "sculpt.h"
#include "sculpt_layers.h"
#include "mesh_attr.h"
#include "lookdev.h"
#include "takes.h"
#include "render_attr.h"
#include "sound_bake.h"
#include "audio.h"
#include "io_aejsx.h"
#include "io_otio.h"
#include "io_json.h"
#include "sequencer.h"

// --- I26: the stack with a selection and the instanced modifier (3ds Max) ---

static uint32_t i26_count_faces(Scene* s, int obj) {
    const Mesh* d = object_eval_mesh(s, &s->objects[obj]);
    return d ? d->face_count : 0;
}

static void test_i26_selection(void) {
    printf("I26: modificador só na seleção\n");
    static Scene s, back;
    scene_init_empty(&s);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[cube].mesh];
    // Edit Mode's selection: the 4 top vertices; "Use Edit Mode's selection" makes the modifier's group of them
    for (uint32_t v = 0; v < m->vert_count; v++) m->vsel[v] = m->co[v].z > 0.0f;
    int mi = mods_add(&s, cube, MOD_DISPLACE);
    s.mods.items[mi].displace.strength = 1.0f; // no texture: every vertex moves 0.5 m along its normal
    int n = mods_sel_from_mesh(&s, mi);
    int g = mesh_vgroup_find(m, s.mods.items[mi].sel_group);
    CHECK(n == 4 && g >= 0 && mesh_vgroup_vert_count(m, g) == 4, "a seleção do Modo Edição vira o grupo \"%s\" com 4 vértices (%d)",
          s.mods.items[mi].sel_group, n);
    scene_evaluate(&s, -1);
    const Mesh* d = object_eval_mesh(&s, &s.objects[cube]);
    float top = 0.0f, bottom = 0.0f;
    for (uint32_t v = 0; d && v < d->vert_count; v++) {
        float mv = v3_len(v3_sub(d->co[v], m->co[v]));
        if (m->co[v].z > 0.0f) top = fmaxf(top, mv);
        else bottom = fmaxf(bottom, mv);
    }
    CHECK(d && top > 0.45f && bottom < 1e-6f, "o Displace move só os vértices de cima (%.3f m) e os de baixo ficam (%.6f m)", top, bottom);
    // inverted: the other half
    s.mods.items[mi].sel_invert = true;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    d = object_eval_mesh(&s, &s.objects[cube]);
    top = bottom = 0.0f;
    for (uint32_t v = 0; d && v < d->vert_count; v++) {
        float mv = v3_len(v3_sub(d->co[v], m->co[v]));
        if (m->co[v].z > 0.0f) top = fmaxf(top, mv);
        else bottom = fmaxf(bottom, mv);
    }
    CHECK(d && top < 1e-6f && bottom > 0.45f, "invertida, a seleção move só os de baixo (%.6f, %.3f)", top, bottom);
    // half the weight: half the motion
    s.mods.items[mi].sel_invert = false;
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (m->vgroups[g].w[v] > 0.0f) m->vgroups[g].w[v] = 0.5f;
    mesh_weights_changed(m);
    mods_touch(&s);
    scene_evaluate(&s, -1);
    d = object_eval_mesh(&s, &s.objects[cube]);
    top = 0.0f;
    for (uint32_t v = 0; d && v < d->vert_count; v++)
        if (m->co[v].z > 0.0f) top = fmaxf(top, v3_len(v3_sub(d->co[v], m->co[v])));
    CHECK(fabsf(top - 0.25f) < 0.01f, "peso 0,5 no grupo: metade do deslocamento (%.3f m de 0,25)", top);
    // a group that doesn't exist: the stage does nothing
    snprintf(s.mods.items[mi].sel_group, sizeof s.mods.items[mi].sel_group, "%s", "Nao existe");
    mods_touch(&s);
    scene_evaluate(&s, -1);
    d = object_eval_mesh(&s, &s.objects[cube]);
    float any = 0.0f;
    for (uint32_t v = 0; d && v < d->vert_count; v++) any = fmaxf(any, v3_len(v3_sub(d->co[v], m->co[v])));
    CHECK(any < 1e-6f, "um grupo que não existe: o modificador não move nada (%.6f)", any);
    mods_remove(&s, mi);

    // Bevel: all the edges, then only the 4 of the top (both ends in the group)
    int bi = mods_add(&s, cube, MOD_BEVEL);
    s.mods.items[bi].bevel.width = 0.1f;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    uint32_t all = i26_count_faces(&s, cube);
    for (uint32_t v = 0; v < m->vert_count; v++) m->vgroups[g].w[v] = m->co[v].z > 0.0f ? 1.0f : 0.0f;
    mesh_weights_changed(m);
    snprintf(s.mods.items[bi].sel_group, sizeof s.mods.items[bi].sel_group, "%s", m->vgroups[g].name);
    mods_touch(&s);
    scene_evaluate(&s, -1);
    uint32_t part = i26_count_faces(&s, cube);
    d = object_eval_mesh(&s, &s.objects[cube]);
    float zmin = 1e9f; // the bottom stays a sharp square at z = -1: its 4 corners are still there
    int sharp_bottom = 0;
    for (uint32_t v = 0; d && v < d->vert_count; v++) {
        zmin = fminf(zmin, d->co[v].z);
        if (fabsf(d->co[v].z + 1.0f) < 1e-5f && fabsf(fabsf(d->co[v].x) - 1.0f) < 1e-5f && fabsf(fabsf(d->co[v].y) - 1.0f) < 1e-5f) sharp_bottom++;
    }
    printf("  medida: cubo com Bevel em todas as arestas %u faces; só nas 4 de cima %u faces\n", all, part);
    CHECK(all == 26 && part > 6 && part < all && sharp_bottom == 4, "o Bevel só na seleção chanfra as arestas de cima (%u faces de %u) e deixa os 4 cantos de baixo (%d)",
          part, all, sharp_bottom);
    // the selection goes through the .tlend
    View3D v;
    view3d_init(&v);
    char err[160] = "";
    const char* path = "test_i26_sel.tlend";
    bool saved = scene_save_file(&s, &v, path, err, sizeof err), loaded = saved && scene_load_file(&back, NULL, path, err, sizeof err);
    int found = -1;
    for (int i = 0; loaded && i < back.mods.count; i++)
        if (back.mods.items[i].type == MOD_BEVEL) found = i;
    CHECK(found >= 0 && strcmp(back.mods.items[found].sel_group, s.mods.items[bi].sel_group) == 0 && !back.mods.items[found].sel_invert,
          "salvar e abrir: o Bevel volta limitado ao grupo%s%s", err[0] ? ": " : "", err);
    if (loaded) {
        scene_evaluate(&back, -1);
        CHECK(i26_count_faces(&back, cube) == part, "e dá a mesma malha (%u faces)", i26_count_faces(&back, cube));
        scene_clear(&back);
    }
    remove(path);
    CHECK(!modifier_type_selectable(MOD_ARMATURE) && !modifier_type_selectable(MOD_SUBSURF) && modifier_type_selectable(MOD_LATTICE),
          "a seleção vale para os deformadores da pilha e o Bevel (não o Armature nem a Subdivisão)");
    scene_clear(&s);
}

static void test_i26_instance(void) {
    printf("I26: modificador instanciado\n");
    static Scene s, back;
    scene_init_empty(&s);
    int a = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    int b = scene_add_primitive(&s, PRIM_CUBE, v3(4, 0, 0));
    int c = scene_add_primitive(&s, PRIM_CUBE, v3(8, 0, 0));
    int mi = mods_add(&s, a, MOD_SUBSURF);
    int objs[2] = { b, a }; // the owner itself is skipped
    int made = mods_instance_to(&s, mi, objs, 2);
    int ma = mods_find(&s, a, MOD_SUBSURF), mb = mods_find(&s, b, MOD_SUBSURF);
    CHECK(made == 1 && ma >= 0 && mb >= 0 && s.mods.items[ma].instance && s.mods.items[ma].instance == s.mods.items[mb].instance &&
              mods_instance_users(&s, ma) == 2,
          "Copiar como instância: o cubo B ganha a mesma Subdivisão (%d feito, %d usuários)", made, mods_instance_users(&s, ma));
    // a change on A reaches B, a change on B reaches A
    s.mods.items[ma].subsurf.levels = 3;
    mods_touch(&s);
    CHECK(s.mods.items[mb].subsurf.levels == 3, "mudar o nível em A muda em B (%d)", s.mods.items[mb].subsurf.levels);
    s.mods.items[mb].subsurf.levels = 2;
    s.mods.items[mb].subsurf.simple = true;
    scene_evaluate(&s, -1); // the evaluation makes them equal too (a change made without mods_touch)
    CHECK(s.mods.items[ma].subsurf.levels == 2 && s.mods.items[ma].subsurf.simple, "mudar em B muda em A (nível %d)", s.mods.items[ma].subsurf.levels);
    uint32_t fa = i26_count_faces(&s, a), fb = i26_count_faces(&s, b);
    CHECK(fa == 96 && fb == 96, "os dois cubos saem com 96 faces (%u, %u)", fa, fb);
    // the name and the toggles stay each one's
    s.mods.items[mb].flags &= ~(uint32_t)MODF_VIEWPORT;
    mods_rename(&s, mb, "Outro nome");
    mods_touch(&s);
    CHECK((s.mods.items[ma].flags & MODF_VIEWPORT) && strcmp(s.mods.items[ma].name, "Outro nome") != 0, "o nome e a visibilidade ficam de cada um");
    s.mods.items[mb].flags |= MODF_VIEWPORT;
    // Duplicate and Copy to Selected make copies, not instances
    int dup = mods_duplicate(&s, ma);
    CHECK(dup >= 0 && s.mods.items[dup].instance == 0, "Duplicar faz uma cópia independente");
    if (dup >= 0) mods_remove(&s, dup);
    ma = mods_find(&s, a, MOD_SUBSURF), mb = mods_find(&s, b, MOD_SUBSURF);
    // through the .tlend: still shared
    View3D v;
    view3d_init(&v);
    char err[160] = "";
    const char* path = "test_i26_inst.tlend";
    bool saved = scene_save_file(&s, &v, path, err, sizeof err), loaded = saved && scene_load_file(&back, NULL, path, err, sizeof err);
    int la = loaded ? mods_find(&back, a, MOD_SUBSURF) : -1, lb = loaded ? mods_find(&back, b, MOD_SUBSURF) : -1;
    CHECK(la >= 0 && lb >= 0 && back.mods.items[la].instance && back.mods.items[la].instance == back.mods.items[lb].instance,
          "salvar e abrir: os dois continuam instâncias%s%s", err[0] ? ": " : "", err);
    if (la >= 0 && lb >= 0) {
        back.mods.items[lb].subsurf.levels = 1;
        mods_touch(&back);
        CHECK(back.mods.items[la].subsurf.levels == 1, "e uma mudança em um ainda chega ao outro");
    }
    if (loaded) scene_clear(&back);
    remove(path);
    // Make Unique: B leaves the group, its settings as they were
    mods_make_unique(&s, mb);
    s.mods.items[ma].subsurf.levels = 4;
    mods_touch(&s);
    CHECK(s.mods.items[mb].instance == 0 && s.mods.items[ma].instance == 0 && s.mods.items[mb].subsurf.levels == 2,
          "Tornar único: B fica com o nível 2 quando A muda para 4 (e A, sozinho, deixa de ser instância)");
    // a type that can't be shared (a simulation) is refused; a Boolean doesn't go onto its own cutter
    int ci = mods_add(&s, a, MOD_CLOTH);
    int objs2[1] = { b };
    CHECK(mods_instance_to(&s, ci, objs2, 1) == 0, "o Tecido (simulação) não vira instância");
    int bo = mods_add(&s, a, MOD_BOOLEAN);
    s.mods.items[bo].boolean.object = c;
    int objs3[2] = { b, c };
    CHECK(mods_instance_to(&s, bo, objs3, 2) == 1 && mods_find(&s, c, MOD_BOOLEAN) < 0, "o Booleano não vai para o objeto que corta");
    scene_clear(&s);
}

static void test_i26_all(void) {
    test_i26_selection();
    test_i26_instance();
}


// --- I27: Smart Bevel after a boolean (Maya, 3ds Max 2027) ---

// The quality of a result: open edges, edges used by more than 2 faces or twice the same way (a face turned around),
// the smallest face area
typedef struct I27Quality {
    uint32_t open, bad, faces;
    float min_area;
} I27Quality;

static I27Quality i27_quality(const Mesh* m) {
    I27Quality q = { 0, 0, m ? m->face_count : 0, 1e9f };
    if (!m) return q;
    EdgeFaces t;
    if (!mod_edge_faces(m, &t)) return q;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        if (t.uses[e] == 1) q.open++;
        if (t.uses[e] > 2) q.bad++;
        if (t.uses[e] == 2) { // the two faces walk the edge in opposite directions
            int dir[2] = { 0, 0 };
            for (int k = 0; k < 2; k++) {
                uint32_t f = t.ef[e][k], s = m->face_start[f], c = m->face_size[f];
                for (uint32_t j = 0; j < c; j++)
                    if (m->loops[s + j] == m->edges[e][0] && m->loops[s + (j + 1) % c] == m->edges[e][1]) dir[k] = 1;
                    else if (m->loops[s + j] == m->edges[e][1] && m->loops[s + (j + 1) % c] == m->edges[e][0]) dir[k] = -1;
            }
            if (dir[0] == dir[1]) q.bad++;
        }
    }
    mod_edge_faces_free(&t);
    for (uint32_t f = 0; f < m->face_count; f++) {
        vec3 n = v3(0, 0, 0);
        uint32_t s = m->face_start[f], c = m->face_size[f];
        for (uint32_t j = 0; j < c; j++) n = v3_add(n, v3_cross(m->co[m->loops[s + j]], m->co[m->loops[s + (j + 1) % c]]));
        q.min_area = fminf(q.min_area, 0.5f * v3_len(n));
    }
    return q;
}

typedef struct I27Case {
    const char* name;
    PrimitiveType a, b;
    vec3 b_loc, b_rot, b_scale;
    uint8_t op;
} I27Case;

static void test_i27_cases(void) {
    printf("I27: Smart Bevel nas arestas do booleano\n");
    static const I27Case cases[5] = {
        { "cubo menos cilindro (furo passante)", PRIM_CUBE, PRIM_CYLINDER, { 0, 0, 0 }, { 0, 0, 0 }, { 0.5f, 0.5f, 1.5f }, BOOL_DIFFERENCE },
        { "cubo mais esfera (união)", PRIM_CUBE, PRIM_UV_SPHERE, { 1.0f, 0.3f, 0.2f }, { 0, 0, 0 }, { 0.7f, 0.7f, 0.7f }, BOOL_UNION },
        { "cubo menos cubo girado (entalhe no canto)", PRIM_CUBE, PRIM_CUBE, { 1.0f, 1.0f, 1.0f }, { 0.3f, 0.5f, 0.785398f }, { 0.6f, 0.6f, 0.6f }, BOOL_DIFFERENCE },
        { "cubo interseção esfera", PRIM_CUBE, PRIM_UV_SPHERE, { 0.2f, 0.1f, 0.0f }, { 0, 0, 0 }, { 1.3f, 1.3f, 1.3f }, BOOL_INTERSECT },
        { "cilindro menos cilindro deitado (furo cruzado)", PRIM_CYLINDER, PRIM_CYLINDER, { 0, 0, 0.2f }, { 1.570796f, 0, 0 }, { 0.4f, 0.4f, 2.0f }, BOOL_DIFFERENCE },
    };
    int clean = 0;
    for (int ci = 0; ci < 5; ci++) {
        const I27Case* c = &cases[ci];
        static Scene s;
        scene_init_empty(&s);
        int a = scene_add_primitive(&s, c->a, v3(0, 0, 0));
        int b = scene_add_primitive(&s, c->b, c->b_loc);
        s.objects[b].rot = c->b_rot;
        s.objects[b].scale = c->b_scale;
        int mi = mods_add(&s, a, MOD_BOOLEAN);
        s.mods.items[mi].boolean.object = b;
        s.mods.items[mi].boolean.op = c->op;
        mods_touch(&s);
        scene_evaluate(&s, -1);
        const Mesh* d = object_eval_mesh(&s, &s.objects[a]);
        I27Quality q0 = i27_quality(d);
        // the seam of the plain cut
        const Mesh* am = &s.meshes[s.objects[a].mesh];
        const Mesh* bm = &s.meshes[s.objects[b].mesh];
        mat4 frame = object_matrix(&s.objects[b]); // a at the origin
        Mesh cut;
        memset(&cut, 0, sizeof cut);
        uint8_t* from_b = NULL;
        uint8_t* seam = NULL;
        bool cut_ok = mod_boolean_ex(am, &cut, &s.mods.items[mi].boolean, bm, frame, false, &from_b);
        uint32_t nseam = cut_ok ? mod_boolean_seam(&cut, from_b, &seam) : 0;
        mesh_free(&cut);
        free(from_b);
        free(seam);
        // Smart Bevel: 0.05 m, 3 segments
        s.mods.items[mi].boolean.bevel_width = 0.05f;
        s.mods.items[mi].boolean.bevel_segments = 3;
        mods_touch(&s);
        scene_evaluate(&s, -1);
        d = object_eval_mesh(&s, &s.objects[a]);
        I27Quality q = i27_quality(d);
        bool ok = nseam > 0 && q.open == q0.open && q.bad == 0 && q.min_area > 1e-9f && q.faces >= q0.faces + nseam; // the slivers of the seam collapse first
        clean += ok;
        printf("  medida: %s: corte %u faces, %u arestas na costura; com Smart Bevel %u faces, %u abertas (antes %u), %u ruins, menor face %.2e m2\n",
               c->name, q0.faces, nseam, q.faces, q.open, q0.open, q.bad, q.min_area);
        CHECK(ok, "%s: bevel limpo na costura (fechado como o corte, sem faces viradas nem degeneradas, %u faixas)", c->name, nseam);
        if (ci == 0) { // the .tlend keeps the settings; width 0 is the plain cut
            View3D v;
            view3d_init(&v);
            char err[160] = "";
            static Scene back;
            const char* path = "test_i27.tlend";
            bool loaded = scene_save_file(&s, &v, path, err, sizeof err) && scene_load_file(&back, NULL, path, err, sizeof err);
            int lm = loaded ? mods_find(&back, a, MOD_BOOLEAN) : -1;
            CHECK(lm >= 0 && fabsf(back.mods.items[lm].boolean.bevel_width - 0.05f) < 1e-6f && back.mods.items[lm].boolean.bevel_segments == 3,
                  "salvar e abrir: o Smart Bevel volta com largura e segmentos%s%s", err[0] ? ": " : "", err);
            if (loaded) scene_clear(&back);
            remove(path);
            s.mods.items[mi].boolean.bevel_width = 0.0f;
            mods_touch(&s);
            scene_evaluate(&s, -1);
            d = object_eval_mesh(&s, &s.objects[a]);
            CHECK(d && d->face_count == q0.faces, "largura 0: o corte como antes (%u faces)", d ? d->face_count : 0);
        }
        scene_clear(&s);
    }
    CHECK(clean == 5, "Smart Bevel limpo nos 5 casos de teste (%d de 5)", clean);
}

static void test_i27_all(void) {
    test_i27_cases();
}

// --- I30: sculpt layers (ZBrush's 3D Layers) ---

// The largest distance between the mesh's positions and expected = base + a * A + b * B
static float i30_err(const Mesh* m, const vec3* base, const vec3* A, float a, const vec3* B, float b) {
    float e = 0.0f;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 x = v3_add(base[v], v3_add(v3_scale(A[v], a), v3_scale(B[v], b)));
        e = fmaxf(e, v3_len(v3_sub(m->co[v], x)));
    }
    return e;
}

static void test_i30_layers(void) {
    printf("I30: camadas de escultura\n");
    static Scene s, back;
    scene_init_empty(&s);
    int o = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[o].mesh];
    uint32_t n = m->vert_count;
    vec3* base = malloc(sizeof *base * n);
    vec3* A = malloc(sizeof *A * n);
    vec3* B = malloc(sizeof *B * n);
    memcpy(base, m->co, sizeof *base * n);
    for (uint32_t v = 0; v < n; v++) { // two "strokes": a bump on +X, a ridge along Z
        vec3 p = base[v];
        float wa = p.x > 0.5f ? (p.x - 0.5f) * 0.4f : 0.0f;
        A[v] = v3_scale(v3_norm(p), wa);
        B[v] = v3(0.0f, 0.0f, fabsf(p.y) < 0.3f ? 0.1f * (0.3f - fabsf(p.y)) : 0.0f);
    }
    int l1 = sculpt_layers_add(m, "Bump");
    for (uint32_t v = 0; v < n; v++) m->co[v] = v3_add(m->co[v], A[v]); // what the brush did, recorded in layer 1
    int l2 = sculpt_layers_add(m, "Ridge");
    for (uint32_t v = 0; v < n; v++) m->co[v] = v3_add(m->co[v], B[v]); // recorded in layer 2 (still pending)
    CHECK(l1 == 0 && l2 == 1 && sculpt_layers_get(m) && sculpt_layers_get(m)->count == 2 && sculpt_layers_get(m)->active == 1,
          "duas camadas, a segunda ativa e gravando");
    // weight 0.5 on the first: half the bump
    sculpt_layers_set_weight(m, l1, 0.5f);
    float e1 = i30_err(m, base, A, 0.5f, B, 1.0f);
    CHECK(e1 < 1e-5f, "peso 0,5 na primeira: metade da forma dela (erro %.2e)", e1);
    sculpt_layers_set_weight(m, l2, 0.25f);
    float e2 = i30_err(m, base, A, 0.5f, B, 0.25f);
    CHECK(e2 < 1e-5f, "peso 0,25 na segunda: um quarto da dela (erro %.2e)", e2);
    // off: the shape from before it
    sculpt_layers_set_enabled(m, l2, false);
    float e3 = i30_err(m, base, A, 0.5f, B, 0.0f);
    sculpt_layers_set_enabled(m, l1, false);
    float e4 = i30_err(m, base, A, 0.0f, B, 0.0f);
    printf("  medida: esfera de %u vértices, camada desligada: erro %.2e; as duas desligadas: erro %.2e da forma original\n", n, e3, e4);
    CHECK(e3 < 1e-5f && e4 < 1e-5f, "desligar uma camada volta a forma de antes dela; as duas: a esfera original");
    sculpt_layers_set_enabled(m, l1, true);
    sculpt_layers_set_enabled(m, l2, true);
    sculpt_layers_set_weight(m, l1, 1.0f);
    sculpt_layers_set_weight(m, l2, 1.0f);
    CHECK(i30_err(m, base, A, 1.0f, B, 1.0f) < 1e-5f, "ligadas a 1: as duas formas inteiras");
    // strokes on the base (no layer recording) stay when the layers go off
    sculpt_layers_set_active(m, -1, false);
    for (uint32_t v = 0; v < n; v++) m->co[v].z += 0.01f, base[v].z += 0.01f;
    sculpt_layers_set_enabled(m, l1, false);
    CHECK(i30_err(m, base, A, 0.0f, B, 1.0f) < 1e-5f, "o que se esculpe sem camada gravando fica na base");
    sculpt_layers_set_enabled(m, l1, true);
    // an undo step shares them: changing the mesh's copies them first
    MeshSculptData* keep = sculpt_data_copy(m->sd, m->vert_count, m->face_count);
    sculpt_layers_set_weight(m, l1, 0.0f);
    CHECK(keep && keep->layers && keep->layers != m->sd->layers && keep->layers->items[0].weight == 1.0f && m->sd->layers->items[0].weight == 0.0f,
          "a cópia do desfazer fica como estava (copiar ao escrever)");
    sculpt_data_free(keep);
    sculpt_layers_set_weight(m, l1, 1.0f);
    // renumbered vertices (the sculpt's reorder) carry the layers
    uint32_t* remap = malloc(sizeof *remap * n);
    vec3* tmp = malloc(sizeof *tmp * n);
    for (uint32_t v = 0; v < n; v++) remap[v] = n - 1 - v;
    for (uint32_t v = 0; v < n; v++) tmp[remap[v]] = m->co[v];
    memcpy(m->co, tmp, sizeof *tmp * n);
    sculpt_data_remap_verts(m, remap, n, n);
    for (uint32_t v = 0; v < n; v++) tmp[remap[v]] = base[v];
    memcpy(base, tmp, sizeof *tmp * n);
    for (uint32_t v = 0; v < n; v++) tmp[remap[v]] = A[v];
    memcpy(A, tmp, sizeof *tmp * n);
    for (uint32_t v = 0; v < n; v++) tmp[remap[v]] = B[v];
    memcpy(B, tmp, sizeof *tmp * n);
    mesh_update_positions(m);
    sculpt_layers_set_weight(m, l2, 0.5f);
    CHECK(i30_err(m, base, A, 1.0f, B, 0.5f) < 1e-5f, "vértices renumerados: as camadas vão junto");
    // a pending stroke on the recording layer goes into the file folded
    sculpt_layers_set_active(m, l2, true);
    for (uint32_t v = 0; v < n; v++) m->co[v] = v3_add(m->co[v], v3_scale(B[v], 0.5f)); // layer 2 at 0.5: B more
    View3D vw;
    view3d_init(&vw);
    char err[160] = "";
    const char* path = "test_i30.tlend";
    bool loaded = scene_save_file(&s, &vw, path, err, sizeof err) && scene_load_file(&back, NULL, path, err, sizeof err);
    Mesh* bm = loaded ? &back.meshes[back.objects[o].mesh] : NULL;
    const SculptLayers* bl = bm ? sculpt_layers_get(bm) : NULL;
    CHECK(bl && bl->count == 2 && strcmp(bl->items[1].name, "Ridge") == 0 && fabsf(bl->items[1].weight - 0.5f) < 1e-6f && bl->active == 1 && bl->recording,
          "salvar e abrir: as duas camadas voltam com nome, peso e a gravação%s%s", err[0] ? ": " : "", err);
    if (bm && bl) {
        sculpt_layers_set_enabled(bm, 1, false);
        float eb = i30_err(bm, base, A, 1.0f, B, 0.0f);
        CHECK(eb < 1e-4f, "e desligar a segunda depois de abrir tira o traço que estava pendente também (erro %.2e)", eb);
    }
    if (loaded) scene_clear(&back);
    remove(path);
    // remove takes the shape away, bake keeps it
    int before = sculpt_layers_get(m)->count;
    sculpt_layers_bake(m, l1);
    CHECK(sculpt_layers_get(m)->count == before - 1, "Juntar à malha: a camada sai da lista");
    free(remap), free(tmp), free(base), free(A), free(B);
    scene_clear(&s);
}

static void test_i30_all(void) {
    test_i30_layers();
}

// --- I31: Polypaint and Selection Sets (ZBrush) ---

// A z-up grid of n x n quads over [-1, 1]^2 and a dab on it (test_sculpt.c has the same helpers; it comes after this file)
static void i31_grid(Mesh* m, int n) {
    mesh_reset(m);
    for (int j = 0; j <= n; j++)
        for (int i = 0; i <= n; i++) mesh_add_vert(m, v3(-1.0f + 2.0f * (float)i / (float)n, -1.0f + 2.0f * (float)j / (float)n, 0.0f));
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++) {
            uint32_t q[4] = { (uint32_t)(j * (n + 1) + i), (uint32_t)(j * (n + 1) + i + 1), (uint32_t)((j + 1) * (n + 1) + i + 1),
                              (uint32_t)((j + 1) * (n + 1) + i) };
            mesh_add_face(m, q, 4);
        }
    mesh_select_all(m, false);
    mesh_rebuild(m);
}

static SculptDab i31_dab(vec3 loc, float radius) {
    SculptDab d;
    memset(&d, 0, sizeof d);
    d.location = loc;
    d.normal = v3(0, 0, 1);
    d.radius = radius;
    d.pressure = 1.0f;
    d.view_dir = v3(0, 0, -1);
    d.pixel_size = 0.005f;
    return d;
}

static void test_i31_polypaint(void) {
    printf("I31: Polypaint no Sculpt\n");
    SculptSettings set;
    sculpt_settings_defaults(&set);
    set.symmetry = 0;
    set.paint_color[0] = 1.0f, set.paint_color[1] = 0.05f, set.paint_color[2] = 0.02f;
    set.brush[SB_PAINT].strength = 1.0f;
    Mesh m;
    i31_grid(&m, 48);
    SculptSession* ss = sculpt_session_create(&m, 0, false);
    SculptStrokeState st;
    memset(&st, 0, sizeof st);
    sculpt_stroke_begin(ss, &st, &set, SB_PAINT, false, false);
    for (int k = 0; k < 4; k++) {
        SculptDab d = i31_dab(v3(0.1f, 0.05f, 0.0f), 0.3f);
        sculpt_stroke_dab(ss, &st, &set, &d);
    }
    sculpt_stroke_end(ss, &st);
    const MeshAttr* a = mesh_attr_first_color(&m);
    uint32_t near = 0, far = 0;
    float dn = 1e9f, df = -1.0f;
    for (uint32_t v = 0; v < m.vert_count; v++) {
        float dd = v3_len(v3_sub(m.co[v], v3(0.1f, 0.05f, 0.0f)));
        if (dd < dn) dn = dd, near = v;
        if (dd > df) df = dd, far = v;
    }
    const float* c = a ? a->data : NULL;
    bool geometry_same = true;
    Mesh ref;
    i31_grid(&ref, 48);
    for (uint32_t v = 0; v < m.vert_count; v++)
        if (v3_len(v3_sub(m.co[v], ref.co[v])) > 1e-7f) geometry_same = false;
    mesh_free(&ref);
    printf("  medida: cor no centro do pincel (%.2f, %.2f, %.2f), longe (%.2f, %.2f, %.2f)\n", c ? c[near * 4] : -1.0f,
           c ? c[near * 4 + 1] : -1.0f, c ? c[near * 4 + 2] : -1.0f, c ? c[far * 4] : -1.0f, c ? c[far * 4 + 1] : -1.0f,
           c ? c[far * 4 + 2] : -1.0f);
    CHECK(a && a->domain == MESH_ATTR_POINT && strcmp(a->name, "Color") == 0 && c && c[near * 4] > 0.9f && c[near * 4 + 1] < 0.3f &&
              c[far * 4] == 1.0f && c[far * 4 + 1] == 1.0f && geometry_same,
          "o pincel Pintar pinta a cor por vértice (atributo \"Color\" nos pontos) sob o pincel e não mexe na forma");
    // Ctrl: back to white
    sculpt_stroke_begin(ss, &st, &set, SB_PAINT, true, false);
    for (int k = 0; k < 6; k++) {
        SculptDab d = i31_dab(v3(0.1f, 0.05f, 0.0f), 0.3f);
        sculpt_stroke_dab(ss, &st, &set, &d);
    }
    sculpt_stroke_end(ss, &st);
    a = mesh_attr_first_color(&m);
    CHECK(a && a->data[near * 4 + 1] > 0.9f, "com Ctrl o pincel volta ao branco (%.2f)", a ? a->data[near * 4 + 1] : -1.0f);
    sculpt_session_free(ss);
    mesh_free(&m);
}

static void test_i31_selsets(void) {
    printf("I31: conjuntos de seleção\n");
    static Scene s, back;
    scene_init_empty(&s);
    int o = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[o].mesh];
    uint8_t* hide = sculpt_hide_ensure(m);
    uint32_t right = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        vec3 cen = v3(0, 0, 0);
        for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f]; l++) cen = v3_add(cen, m->co[m->loops[l]]);
        hide[f] = cen.x < 0.0f; // only the right half visible
        right += !hide[f];
    }
    bool saved = sculpt_selset_save(m, "Direita");
    hide = sculpt_hide_ensure(m);
    memset(hide, 0, m->face_count); // show everything again
    bool shown = sculpt_selset_show(m, "Direita");
    hide = sculpt_hide_ensure(m);
    uint32_t vis = 0;
    for (uint32_t f = 0; f < m->face_count; f++) vis += !hide[f];
    CHECK(saved && shown && vis == right, "guardar os visíveis e mostrar de novo: as mesmas %u faces (%u)", right, vis);
    memset(hide, 0, m->face_count);
    bool masked = sculpt_selset_mask(m, "Direita");
    const float* mask = sculpt_mask(m);
    bool mask_ok = masked && mask;
    for (uint32_t v = 0; mask_ok && v < m->vert_count; v++) {
        if (m->co[v].x > 0.05f && mask[v] != 0.0f) mask_ok = false;
        if (m->co[v].x < -0.05f && mask[v] != 1.0f) mask_ok = false;
    }
    CHECK(mask_ok, "mascarar o resto: a metade esquerda mascarada, a direita livre");
    char names[8][64];
    int n = sculpt_selset_list(m, names, 8);
    CHECK(n == 1 && strcmp(names[0], "Direita") == 0 && !sculpt_selset_show(m, "Nao existe"), "a lista tem o conjunto; um nome que não existe é recusado");
    View3D vw;
    view3d_init(&vw);
    char err[160] = "";
    const char* path = "test_i31.tlend";
    bool loaded = scene_save_file(&s, &vw, path, err, sizeof err) && scene_load_file(&back, NULL, path, err, sizeof err);
    Mesh* bm = loaded ? &back.meshes[back.objects[o].mesh] : NULL;
    n = bm ? sculpt_selset_list(bm, names, 8) : 0;
    CHECK(n == 1 && sculpt_selset_show(bm, "Direita"), "salvar e abrir: o conjunto volta%s%s", err[0] ? ": " : "", err);
    if (loaded) scene_clear(&back);
    remove(path);
    CHECK(sculpt_selset_remove(m, "Direita") && sculpt_selset_list(m, names, 8) == 0, "apagar o conjunto");
    scene_clear(&s);
}

static void test_i31_all(void) {
    test_i31_polypaint();
    test_i31_selsets();
}

// --- I43: Lookdev (turntable, variants, A/B) ---

// The scene through camera `cam` on the CPU (res_x x res_y), into rgb (3 floats per pixel); false when it failed.
static bool i43_render(Scene* s, int cam, float* rgb) {
    int keep = s->active;
    s->active = cam; // render_find_camera: the active camera
    char err[192] = "";
    RenderJob* job = render_start(s, 0, err, sizeof err);
    s->active = keep;
    if (!job) return false;
    RenderStatus st;
    wait_render(job, &st);
    render_read(job, rgb, NULL, NULL);
    render_free(job);
    return !st.cancelled;
}

static float i43_mean(const float* rgb, int w, int x0, int x1, int y0, int y1, int ch) {
    double sum = 0.0;
    int n = 0;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) sum += rgb[3 * (y * w + x) + ch], n++;
    return n ? (float)(sum / n) : 0.0f;
}

static void test_i43_lookdev(void) {
    printf("I43: Lookdev (turntable, variantes, A/B)\n");
    static Scene s;
    scene_init_empty(&s);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    s.objects[cube].scale = v3(1.0f, 0.4f, 0.7f); // not the same from every side
    s.render.res_x = 40, s.render.res_y = 30, s.render.res_percent = 100;
    s.render.samples = 8;
    s.render.max_bounces = 2;
    s.render.device = RENDER_CPU;
    s.render.denoise = false;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
    s.render.world_strength = 1.0f;
    s.frame_start = 1, s.frame_current = 1;
    int cam = lookdev_turntable(&s, cube, 8, 15.0f);
    int pivot = lookdev_turntable_pivot(&s, cube);
    CHECK(cam >= 0 && pivot >= 0 && s.objects[cam].parent == pivot && s.frame_end == 8, "turntable: um Empty no centro, a câmera filha dele, 8 quadros (fim %d)",
          s.frame_end);
    // the camera turns around the object: a quarter turn at frame 3
    anim_evaluate_scene(&s, 1.0f);
    scene_update_world(&s);
    vec3 p1 = object_world_pos(&s.objects[cam]);
    anim_evaluate_scene(&s, 3.0f);
    scene_update_world(&s);
    vec3 p3 = object_world_pos(&s.objects[cam]);
    float a1 = atan2f(p1.y, p1.x), a3 = atan2f(p3.y, p3.x), da = a3 - a1;
    while (da < 0.0f) da += 2.0f * TL_PI;
    float r1 = sqrtf(p1.x * p1.x + p1.y * p1.y), r3 = sqrtf(p3.x * p3.x + p3.y * p3.y);
    printf("  medida: câmera a %.3f m do eixo; do quadro 1 ao 3 gira %.2f graus\n", r1, da * 180.0f / TL_PI);
    CHECK(fabsf(da - 0.5f * TL_PI) < 1e-3f && fabsf(r1 - r3) < 1e-4f && fabsf(p1.z - p3.z) < 1e-4f && p1.z > 0.0f,
          "a câmera gira 90 graus em 2 de 8 quadros, na mesma altura e distância");
    // made again: the same two objects
    int n = s.object_count;
    CHECK(lookdev_turntable(&s, cube, 8, 15.0f) == cam && s.object_count == n, "fazer de novo reaproveita o Empty e a câmera");
    // rendered: two frames of the turn, the object in the middle of the picture
    int w = 40, h = 30;
    float* f1 = malloc(sizeof *f1 * 3 * w * h);
    float* f2 = malloc(sizeof *f2 * 3 * w * h);
    anim_evaluate_scene(&s, 1.0f);
    scene_update_world(&s);
    bool r_ok = i43_render(&s, cam, f1);
    anim_evaluate_scene(&s, 2.0f); // 45 degrees later
    scene_update_world(&s);
    r_ok = r_ok && i43_render(&s, cam, f2);
    float center = i43_mean(f1, w, w / 2 - 2, w / 2 + 2, h / 2 - 2, h / 2 + 2, 1), corner = i43_mean(f1, w, 0, 3, 0, 3, 1);
    double diff = 0.0;
    for (int i = 0; r_ok && i < 3 * w * h; i++) diff += fabsf(f1[i] - f2[i]);
    diff /= 3.0 * w * h;
    printf("  medida: turntable renderizado: centro %.3f, canto %.3f; diferença média entre os quadros 1 e 2: %.4f\n", center, corner, diff);
    CHECK(r_ok && center < corner - 0.05f && diff > 0.005, "turntable renderizado: o objeto no meio do quadro e a vista muda com a volta");
    // variants: two takes (red and blue) rendered and compared side by side
    int red = takes_material(&s, "Vermelho", 0.8f, 0.05f, 0.05f), blue = takes_material(&s, "Azul", 0.05f, 0.05f, 0.8f);
    int ta = take_add(&s, "Vermelho"), tb = take_add(&s, "Azul");
    scene_select_only(&s, cube);
    object_set_material(&s.objects[cube], red);
    take_capture(&s, ta, cam, false);
    object_set_material(&s.objects[cube], blue);
    take_capture(&s, tb, cam, false);
    LookdevAB ab = { .split = 0.5f };
    int missing = 0;
    anim_evaluate_scene(&s, 1.0f);
    scene_update_world(&s);
    bool va = take_apply(&s, ta, &missing) && i43_render(&s, cam, f1) && lookdev_shot_take(&ab.a, f1, w, h, "Vermelho");
    bool vb = take_apply(&s, tb, &missing) && i43_render(&s, cam, f2) && lookdev_shot_take(&ab.b, f2, w, h, "Azul");
    float* out = malloc(sizeof *out * 3 * w * h);
    bool comp = va && vb && out && lookdev_compose_ab(&ab, out);
    // the object's middle rows: the left half from A (red), the right half from B (blue)
    float lr = comp ? i43_mean(out, w, w / 2 - 6, w / 2 - 1, h / 2 - 3, h / 2 + 3, 0) : 0.0f;
    float lb = comp ? i43_mean(out, w, w / 2 - 6, w / 2 - 1, h / 2 - 3, h / 2 + 3, 2) : 0.0f;
    float rr = comp ? i43_mean(out, w, w / 2 + 1, w / 2 + 6, h / 2 - 3, h / 2 + 3, 0) : 0.0f;
    float rb = comp ? i43_mean(out, w, w / 2 + 1, w / 2 + 6, h / 2 - 3, h / 2 + 3, 2) : 0.0f;
    printf("  medida: A|B lado a lado: esquerda (r %.3f, b %.3f), direita (r %.3f, b %.3f); diferença média A-B %.4f\n", lr, lb, rr, rb,
           lookdev_ab_difference(&ab));
    CHECK(comp && lr > lb + 0.05f && rb > rr + 0.05f && out[3 * ((h / 2) * w + w / 2)] == 1.0f && lookdev_ab_difference(&ab) > 0.01f,
          "duas variantes comparadas lado a lado: a vermelha à esquerda, a azul à direita, uma linha branca entre elas");
    lookdev_shot_free(&ab.a);
    lookdev_shot_free(&ab.b);
    free(f1), free(f2), free(out);
    scene_clear(&s);
}

static void test_i43_all(void) {
    test_i43_lookdev();
}

// --- I44: tension of the mesh (squash / stretch as attributes for the shaders) ---

// The value a material's Attribute node gets at vertex v (render_attr.c: the same path the render takes)
static float i44_shader_value(const Mesh* eval, const Mesh* base, const char* name, uint32_t v, bool* found) {
    RenderAttrs ra;
    render_attrs_begin(&ra, 1);
    render_attrs_end_compile(&ra);
    ra.n = 1; // the name a node asked for (the compiler's resolver does this)
    snprintf(ra.names[0], sizeof ra.names[0], "%s", name);
    render_attrs_object(&ra, eval, base);
    *found = ra.src_attr[0] != NULL && ra.data[0] != NULL;
    float val = 0.0f;
    for (uint32_t f = 0; *found && f < eval->face_count; f++) // a triangle of a face with that vertex
        for (uint32_t k = 0; k < eval->face_size[f]; k++) {
            uint32_t l = eval->face_start[f] + k;
            if (eval->loops[l] != v) continue;
            uint32_t c[3] = { l, eval->face_start[f] + (k + 1) % eval->face_size[f], eval->face_start[f] + (k + 2) % eval->face_size[f] };
            render_attrs_triangle(&ra, 0, f, c);
            val = ra.data[0][0];
            f = eval->face_count;
            break;
        }
    render_attrs_free(&ra);
    return val;
}

static void test_i44_tension(void) {
    printf("I44: tensão da malha (rugas e desgaste pelo shader)\n");
    static Scene s, back;
    scene_init_empty(&s);
    int o = scene_add_primitive(&s, PRIM_CYLINDER, v3(0, 0, 0));
    const Mesh* base = &s.meshes[s.objects[o].mesh];
    int nl = mods_add(&s, o, MOD_NONLINEAR); // the "pose": a bend toward +X
    s.mods.items[nl].nonlinear.mode = NONLIN_BEND;
    int ti = mods_add(&s, o, MOD_TENSION);
    mods_touch(&s);
    scene_evaluate(&s, -1);
    const Mesh* d = object_eval_mesh(&s, &s.objects[o]);
    // the side toward the bend (x = +1) and the far side (x = -1), at the top
    uint32_t vin = UINT32_MAX, vout = UINT32_MAX;
    for (uint32_t v = 0; v < base->vert_count; v++) {
        if (base->co[v].z <= 0.0f) continue;
        if (vin == UINT32_MAX || base->co[v].x > base->co[vin].x) vin = v;
        if (vout == UINT32_MAX || base->co[v].x < base->co[vout].x) vout = v;
    }
    bool f0 = false, f1 = false;
    float rest_in = d ? i44_shader_value(d, base, "tension", vin, &f0) : 1.0f;
    CHECK(d && f0 && fabsf(rest_in) < 1e-6f, "sem pose (Curvar 0): a tensão é 0 e o node Atributo acha \"tension\" (%g)", rest_in);
    s.mods.items[nl].nonlinear.curvature = 0.5f * TL_PI; // the pose changes
    mods_touch(&s);
    scene_evaluate(&s, -1);
    d = object_eval_mesh(&s, &s.objects[o]);
    float sq_in = d ? i44_shader_value(d, base, "tension_squash", vin, &f0) : 0.0f;
    float st_in = d ? i44_shader_value(d, base, "tension_stretch", vin, &f1) : 0.0f;
    bool f2 = false, f3 = false;
    float sq_out = d ? i44_shader_value(d, base, "tension_squash", vout, &f2) : 0.0f;
    float st_out = d ? i44_shader_value(d, base, "tension_stretch", vout, &f3) : 0.0f;
    printf("  medida: cilindro curvado 90 graus: lado de dentro squash %.3f stretch %.3f; lado de fora squash %.3f stretch %.3f\n", sq_in, st_in, sq_out,
           st_out);
    CHECK(f0 && f1 && f2 && f3 && sq_in > 0.05f && st_in == 0.0f && st_out > 0.05f && sq_out == 0.0f,
          "curvado: o lado de dentro encolhe (squash) e o de fora estica (stretch), no shader");
    // strength scales it; the file keeps the settings
    s.mods.items[ti].tension.strength = 2.0f;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    d = object_eval_mesh(&s, &s.objects[o]);
    float sq2 = d ? i44_shader_value(d, base, "tension_squash", vin, &f0) : 0.0f;
    CHECK(fabsf(sq2 - fminf(2.0f * sq_in, 1.0f)) < 1e-4f, "Força 2: o dobro (%.3f de %.3f)", sq2, sq_in);
    View3D vw;
    view3d_init(&vw);
    char err[160] = "";
    const char* path = "test_i44.tlend";
    bool loaded = scene_save_file(&s, &vw, path, err, sizeof err) && scene_load_file(&back, NULL, path, err, sizeof err);
    int bt = loaded ? mods_find(&back, o, MOD_TENSION) : -1;
    CHECK(bt >= 0 && fabsf(back.mods.items[bt].tension.strength - 2.0f) < 1e-6f, "salvar e abrir: o Tension volta com a força%s%s", err[0] ? ": " : "", err);
    if (loaded) scene_clear(&back);
    remove(path);
    scene_clear(&s);
}

static void test_i44_all(void) {
    test_i44_tension();
}

// --- I38: sound driving the animation (a frequency band baked into a channel) ---

static void test_i38_sound(void) {
    printf("I38: áudio dirigindo a animação (banda de frequência em keys)\n");
    // 2 s at 48 kHz: a 100 Hz tone in the first second, a 5 kHz tone in the second (both at 0.8)
    int rate = 48000, n = 2 * rate;
    float* pcm = malloc(sizeof *pcm * n);
    for (int i = 0; i < n; i++) {
        float t = (float)i / (float)rate;
        pcm[i] = 0.8f * (i < rate ? sinf(2.0f * TL_PI * 100.0f * t) : sinf(2.0f * TL_PI * 5000.0f * t));
    }
    char err[160] = "";
    const char* path = "test_i38.wav";
    bool wrote = audio_write_wav(path, pcm, n, 1, rate, AUDIO_WAV_F32, err, sizeof err);
    CHECK(wrote, "WAV de teste gravado%s%s", err[0] ? ": " : "", err);
    // the bands on their own
    SoundBakeSettings bass, treble;
    sound_bake_defaults(&bass);
    bass.low_hz = 50.0f, bass.high_hz = 200.0f;
    sound_bake_defaults(&treble);
    treble.low_hz = 3000.0f, treble.high_hz = 8000.0f;
    float eb[48], et[48];
    sound_band_envelope(pcm, n, rate, &bass, 24.0f, 0.0f, 48, eb);
    sound_band_envelope(pcm, n, rate, &treble, 24.0f, 0.0f, 48, et);
    printf("  medida: banda 50-200 Hz: quadro 12 %.3f, quadro 36 %.3f; banda 3-8 kHz: quadro 12 %.3f, quadro 36 %.3f\n", eb[12], eb[36], et[12], et[36]);
    CHECK(eb[12] > 0.6f && eb[36] < 0.1f && et[12] < 0.1f && et[36] > 0.6f,
          "cada banda acende no seu segundo: o grave no primeiro, o agudo no segundo");
    // baked into an object's Z location: it moves in sync with the bass
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    s.frame_start = 1, s.frame_end = 48, s.fps = 24.0f;
    bass.amplitude = 2.0f;
    bass.additive = true;
    s.objects[o].loc.z = 0.5f;
    int keys = sound_bake_channel(&s, o, CH_LOC_Z, path, &bass, err, sizeof err);
    anim_evaluate_scene(&s, 13.0f);
    float z_loud = s.objects[o].loc.z;
    anim_evaluate_scene(&s, 37.0f);
    float z_quiet = s.objects[o].loc.z;
    printf("  medida: Z com o grave %.3f m, no agudo %.3f m (%d keys)\n", z_loud, z_quiet, keys);
    CHECK(keys == 48 && z_loud > 0.5f + 1.2f && fabsf(z_quiet - 0.5f) < 0.2f, "assado na localização Z: o cubo sobe com o grave e volta no agudo");
    // baking again replaces the keys of the range
    keys = sound_bake_channel(&s, o, CH_LOC_Z, path, &treble, err, sizeof err);
    Action* a = anim_object_action(&s, o, 0, false);
    const FCurve* c = a ? action_find_curve_c(a, NULL, CH_LOC_Z, NULL) : NULL;
    CHECK(keys == 48 && c && c->count == 48, "assar de novo troca as keys do intervalo (%d)", c ? c->count : -1);
    CHECK(sound_bake_channel(&s, o, CH_LOC_Z, "nao_existe.wav", &bass, err, sizeof err) < 0 && err[0], "arquivo que não existe: recusado com o motivo");
    remove(path);
    free(pcm);
    scene_clear(&s);
}

static void test_i38_all(void) {
    test_i38_sound();
}

// --- I40: After Effects (.jsx) and OpenTimelineIO (.otio) ---

// A light check of a JavaScript text: (), [] and {} balanced outside strings and // comments
static bool i40_js_balanced(const char* t) {
    char stack[256];
    int sp = 0;
    bool str = false;
    for (const char* p = t; *p; p++) {
        if (str) {
            if (*p == '\\' && p[1]) p++;
            else if (*p == '"') str = false;
            continue;
        }
        if (*p == '"') str = true;
        else if (p[0] == '/' && p[1] == '/') {
            while (*p && *p != '\n') p++;
            if (!*p) break;
        } else if (*p == '(' || *p == '[' || *p == '{') {
            if (sp >= 256) return false;
            stack[sp++] = *p;
        } else if (*p == ')' || *p == ']' || *p == '}') {
            char o = *p == ')' ? '(' : *p == ']' ? '[' : '{';
            if (!sp || stack[--sp] != o) return false;
        }
    }
    return sp == 0 && !str;
}

// The first [x, y, z] after `key` in t
static bool i40_vec_after(const char* t, const char* key, float v[3]) {
    const char* p = strstr(t, key);
    if (!p) return false;
    p = strstr(p, "[[");
    return p && sscanf(p + 2, "%f, %f, %f", &v[0], &v[1], &v[2]) == 3;
}

static void test_i40_ae(void) {
    printf("I40: ponte com o After Effects (.jsx)\n");
    static Scene s;
    scene_init_empty(&s);
    s.render.res_x = 1920, s.render.res_y = 1080, s.render.res_percent = 100;
    s.fps = 24.0f, s.frame_start = 1, s.frame_end = 3;
    int cam = scene_add_camera(&s, v3(0, -10, 1), v3(0.5f * TL_PI, 0, 0)); // looks along +Y
    s.objects[cam].cam_lens_mm = 50.0f;
    s.objects[cam].loc.x = 0.0f;
    anim_key_object_channels(&s, cam, 1.0f, 1u << CH_LOC_X, 0, 0);
    s.objects[cam].loc.x = 2.0f;
    anim_key_object_channels(&s, cam, 3.0f, 1u << CH_LOC_X, 0, 0);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(1, 2, 3));
    scene_rename_object(&s, cube, "Cubo \"A\"");
    scene_select_only(&s, cube);
    char* js = aejsx_build(&s, cam, NULL, 0, 100.0f, 1, 3);
    CHECK(js && i40_js_balanced(js), "o .jsx tem (), [] e {} fechados fora das strings");
    float pos[3] = { 0 }, poi[3] = { 0 }, nul[3] = { 0 };
    int w = 0, h = 0;
    float dur = 0, fps = 0;
    const char* c = js ? strstr(js, "addComp(") : NULL;
    const char* q = c ? strchr(c, ',') : NULL; // after the name
    bool comp = q && sscanf(q, ", %d, %d, 1.0, %f, %f", &w, &h, &dur, &fps) == 4;
    bool vecs = js && i40_vec_after(js, "cam.transform.position", pos) && i40_vec_after(js, "cam.transform.pointOfInterest", poi) &&
                i40_vec_after(js, "n0.transform.position", nul);
    const char* z = js ? strstr(js, "cameraOption.zoom.setValuesAtTimes(t, [") : NULL;
    float zoom = z ? strtof(z + strlen("cameraOption.zoom.setValuesAtTimes(t, ["), NULL) : 0.0f;
    printf("  medida: comp %dx%d, %.4g s a %.4g fps; câmera (%.1f, %.1f, %.1f), alvo (%.1f, %.1f, %.1f), zoom %.1f; null (%.1f, %.1f, %.1f)\n", w, h, dur, fps,
           pos[0], pos[1], pos[2], poi[0], poi[1], poi[2], zoom, nul[0], nul[1], nul[2]);
    CHECK(comp && w == 1920 && h == 1080 && fabsf(dur - 0.125f) < 1e-4f && fps == 24.0f, "a composição tem o tamanho, a duração e o fps da cena");
    CHECK(vecs && fabsf(pos[0] - 960.0f) < 0.01f && fabsf(pos[1] - 440.0f) < 0.01f && fabsf(pos[2] + 1000.0f) < 0.01f &&
              fabsf(poi[0] - 960.0f) < 0.01f && fabsf(poi[1] - 440.0f) < 0.05f && fabsf(poi[2]) < 0.05f,
          "a câmera em (0, -10, 1) m vira (960, 440, -1000) px olhando para a frente (+Y vira +z)");
    CHECK(fabsf(zoom - 1920.0f * 50.0f / 36.0f) < 0.1f && fabsf(nul[0] - 1060.0f) < 0.01f && fabsf(nul[1] - 240.0f) < 0.01f && fabsf(nul[2] - 200.0f) < 0.01f &&
              strstr(js, "n0.name = \"Cubo \\\"A\\\"\";") != NULL,
          "zoom pela lente de 50 mm; o null do cubo em (1, 2, 3) m e o nome com aspas escapado");
    // the camera's X key: three frames, 0 -> 2 m: AE x 960 -> 1160
    const char* last = js ? strstr(js, "cam.transform.position.setValuesAtTimes(t, [") : NULL;
    int keys = last ? 1 : 0;
    for (const char* p = last; p && *p && *p != '\n'; p++) keys += strncmp(p, "], [", 4) == 0;
    CHECK(keys == 3 && js && strstr(js, "[960, 440, -1000], [1060, 440, -1000], [1160, 440, -1000]"), "uma key por quadro, seguindo a animação (%d keys)", keys);
    free(js);
    CHECK(aejsx_build(&s, cube, NULL, 0, 100.0f, 1, 3) == NULL, "sem câmera (um cubo no lugar dela): nada é escrito");
    scene_clear(&s);
}

static void test_i40_otio(void) {
    printf("I40: OpenTimelineIO (.otio)\n");
    static Scene s, back;
    scene_init_empty(&s);
    s.fps = 24.0f, s.frame_start = 1, s.frame_end = 200;
    // a 2 s sound file for the audio strip
    int rate = 48000;
    float* pcm = calloc((size_t)rate * 2, sizeof *pcm);
    char err[160] = "";
    const char* wav = "test_i40.wav";
    bool wrote = pcm && audio_write_wav(wav, pcm, rate * 2, 1, rate, AUDIO_WAV_S16, err, sizeof err);
    free(pcm);
    Sequencer* q = scene_sequencer(&s);
    int snd = q ? seq_sound_add(q, wav) : -1;
    int a = snd >= 0 ? seq_strip_add(q, snd, 2, 11.0, 48.0, "Voz") : -1; // frames 11..58, the first 6 trimmed
    if (a >= 0) q->strips[a].len = 48.0, q->strips[a].len_pending = false, q->strips[a].offs_start = 6.0;
    int m1 = q ? seq_strip_add_visual(q, SEQ_TYPE_MOVIE, 1, 1.0, 40.0, "Plano 1") : -1;
    int m2 = q ? seq_strip_add_visual(q, SEQ_TYPE_MOVIE, 1, 51.0, 30.0, "Plano 2") : -1;
    if (m1 >= 0) snprintf(q->strips[m1].vis.path, sizeof q->strips[m1].vis.path, "%s", "C:/filmes/plano1.mov");
    if (m2 >= 0) snprintf(q->strips[m2].vis.path, sizeof q->strips[m2].vis.path, "%s", "C:/filmes/plano2.mov"), q->strips[m2].offs_end = 5.0;
    int col = q ? seq_strip_add_visual(q, SEQ_TYPE_COLOR, 3, 1.0, 10.0, "Cor") : -1;
    int skipped = 0;
    char* text = wrote && a >= 0 && m1 >= 0 && m2 >= 0 && col >= 0 ? otio_build(&s, &skipped) : NULL;
    // the test's reader: the JSON's structure as OTIO defines it
    JsonDoc doc;
    bool parsed = text && json_parse(text, strlen(text), &doc, err, sizeof err);
    const JsonValue* tracks = parsed ? json_get(json_get(&doc.root, "tracks"), "children") : NULL;
    const JsonValue* v = json_at(tracks, 0);
    const JsonValue* au = json_at(tracks, 1);
    bool shape = parsed && strcmp(json_get_str(&doc.root, "OTIO_SCHEMA", ""), "Timeline.1") == 0 && json_len(tracks) == 2 &&
                 strcmp(json_get_str(v, "kind", ""), "Video") == 0 && strcmp(json_get_str(au, "kind", ""), "Audio") == 0;
    const JsonValue* vc = json_get(v, "children");
    // video: clip (40), gap (10), clip (25); audio: gap (16), clip (42) from the media's frame 6
    double d0 = json_get_num(json_get(json_get(json_at(vc, 0), "source_range"), "duration"), "value", -1);
    double g1 = json_get_num(json_get(json_get(json_at(vc, 1), "source_range"), "duration"), "value", -1);
    double d2 = json_get_num(json_get(json_get(json_at(vc, 2), "source_range"), "duration"), "value", -1);
    const JsonValue* ac = json_get(au, "children");
    double ag = json_get_num(json_get(json_get(json_at(ac, 0), "source_range"), "duration"), "value", -1);
    const JsonValue* asr = json_get(json_at(ac, 1), "source_range");
    double ain = json_get_num(json_get(asr, "start_time"), "value", -1), adur = json_get_num(json_get(asr, "duration"), "value", -1);
    const char* url = json_get_str(json_get(json_at(vc, 2), "media_reference"), "target_url", "");
    printf("  medida: vídeo clipe %.0f, vazio %.0f, clipe %.0f; áudio vazio %.0f, clipe %.0f quadros a partir do %.0f; %d strip(s) sem arquivo fora\n", d0, g1, d2, ag,
           adur, ain, skipped);
    CHECK(shape && d0 == 40 && g1 == 10 && d2 == 25 && strcmp(json_get_str(json_at(vc, 1), "OTIO_SCHEMA", ""), "Gap.1") == 0 && ag == 16 && adur == 42 && ain == 6 &&
              strcmp(url, "C:/filmes/plano2.mov") == 0 && skipped == 1,
          "a timeline OTIO lida pelo leitor do teste: trilhas de vídeo e áudio, clipes, vazios, pontos de entrada e arquivos");
    if (parsed) json_free(&doc);
    // read back into another scene: the same strips on new channels
    scene_init_empty(&back);
    back.fps = 24.0f, back.frame_start = 1;
    int sk2 = 0;
    int added = text ? otio_read_text(&back, text, strlen(text), &sk2, err, sizeof err) : -1;
    Sequencer* bq = scene_sequencer(&back);
    int found = 0;
    for (int i = 0; bq && i < bq->strip_count; i++) {
        const SeqStrip* st = &bq->strips[i];
        if (strcmp(st->name, "Plano 2") == 0 && fabs(seq_strip_left(st) - 51.0) < 1e-6 && fabs(seq_strip_right(st) - 76.0) < 1e-6) found++;
        if (st->type == SEQ_TYPE_SOUND && fabs(seq_strip_left(st) - 17.0) < 1e-6 && fabs(seq_strip_right(st) - 59.0) < 1e-6 && fabs(st->offs_start - 6.0) < 1e-6) found++;
    }
    CHECK(added == 3 && found == 2, "ler o .otio de volta: 3 strips, nos mesmos quadros e com o mesmo corte (%d, %d)%s%s", added, found, err[0] ? ": " : "", err);
    CHECK(otio_read_text(&back, "{\"OTIO_SCHEMA\": \"Clip.1\"}", 26, &sk2, err, sizeof err) < 0, "um arquivo que não é timeline é recusado");
    free(text);
    remove(wav);
    scene_clear(&back);
    scene_clear(&s);
}

static void test_i40_all(void) {
    test_i40_ae();
    test_i40_otio();
}

static void test_f4_modelagem_all(void) {
    test_i26_all();
    test_i27_all();
    test_i30_all();
    test_i31_all();
    test_i43_all();
    test_i44_all();
    test_i38_all();
    test_i40_all();
}

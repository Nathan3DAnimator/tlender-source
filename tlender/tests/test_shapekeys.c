// Shape key tests (tlender_tests shapekeys; included by test_core.c): evaluation and operators against Blender 5.1
// (tests/shapekey_ref.inc, from tools/shapekey_ref.py: Relative with ranges, mute, vertex groups and chained relative
// keys, Shape Key Lock, Absolute with the four interpolations; New from Mix, Flip, Apply to Basis, Make Basis, Apply
// All, Clear, Edit Mode edits of the Basis and of keys with dependents, Propagate, Blend from Shape, remove, move),
// the topology functions keeping the keys, the GPU tables against the CPU, .tlend, animation and drivers.
// Modes: shapekeys (all), bench-shapekeys, shapekeys-scene <file>.
#include "shapekey.h"

typedef struct SkrWeight {
    int v, g;
    float w;
} SkrWeight;

typedef struct SkrKey {
    const char* name;
    float value, min, max;
    const char* vgroup;
    int rel, mute, interp;
    float frame;
    int lock;
    const float (*co)[3];
} SkrKey;

typedef struct SkrCase {
    const char* name;
    int nv;
    const float (*verts)[3];
    const SkrWeight* weights;
    int nw;
    const SkrKey* keys;
    int nkeys, relative;
    float eval_time;
    int lock, active;
    const float (*result)[3];
    int is_op;
    const float (*rmesh)[3];
    const SkrKey* rkeys;
    int nrkeys, ractive;
} SkrCase;

#include "shapekey_ref.inc"

// The reference grid (tools/shapekey_ref.py: SKR_NX x SKR_NY vertices, quads) with groups G1 and G2.
static void sk_ref_mesh(Mesh* m, const SkrCase* c) {
    mesh_reset(m);
    for (int v = 0; v < c->nv; v++) mesh_add_vert(m, v3(c->verts[v][0], c->verts[v][1], c->verts[v][2]));
    for (int j = 0; j + 1 < SKR_NY; j++)
        for (int i = 0; i + 1 < SKR_NX; i++) {
            uint32_t a = (uint32_t)(j * SKR_NX + i);
            uint32_t q[4] = { a, a + 1, a + SKR_NX + 1, a + SKR_NX };
            mesh_add_face(m, q, 4);
        }
    mesh_rebuild(m);
    mesh_vgroup_add(m, "G1");
    mesh_vgroup_add(m, "G2");
    for (int i = 0; i < c->nw; i++)
        if (c->weights[i].v >= 0) mesh_set_weight(m, c->weights[i].g, (uint32_t)c->weights[i].v, c->weights[i].w);
    mesh_weights_changed(m);
    mesh_select_all(m, false);
    vec3* p = malloc(sizeof *p * (size_t)c->nv);
    for (int k = 0; k < c->nkeys; k++) {
        const SkrKey* r = &c->keys[k];
        int i = shapekey_add(m, r->name, false);
        ShapeKey* kb = &m->sk->keys[i];
        for (int v = 0; v < c->nv; v++) p[v] = v3(r->co[v][0], r->co[v][1], r->co[v][2]);
        if (k > 0) shapekey_set_positions(m, i, p);
        kb->slider_min = r->min;
        kb->slider_max = r->max;
        kb->value = r->value;
        snprintf(kb->vgroup, sizeof kb->vgroup, "%s", r->vgroup);
        kb->relative = r->rel;
        kb->mute = r->mute != 0;
        kb->interp = (uint8_t)r->interp;
        kb->pos = r->frame / 100.0f;
        kb->lock_shape = r->lock != 0;
    }
    free(p);
    if (m->sk) {
        m->sk->use_relative = c->relative != 0;
        m->sk->eval_time = c->eval_time;
        m->sk->show_only = c->lock != 0;
        m->sk->active = c->active;
        shapekeys_touch(m);
    }
}

static float sk_max_diff(const vec3* a, const float (*b)[3], int n) {
    float worst = 0.0f;
    for (int v = 0; v < n; v++) {
        float d = fmaxf(fabsf(a[v].x - b[v][0]), fmaxf(fabsf(a[v].y - b[v][1]), fabsf(a[v].z - b[v][2])));
        worst = d > worst ? d : worst;
    }
    return worst;
}

static vec3 key_get_t(const Mesh* m, int k, uint32_t v) {
    const ShapeKey* kb = &m->sk->keys[k];
    for (uint32_t i = 0; i < kb->n; i++)
        if (kb->vi[i] == v) return kb->d[i];
    return v3(0, 0, 0);
}

static void sk_move(Mesh* m, int v, float x, float y, float z) { m->co[v] = v3_add(m->co[v], v3(x, y, z)); }

static void sk_select(Mesh* m, const int* vs, int n) {
    mesh_select_all(m, false);
    for (int i = 0; i < n; i++) m->vsel[vs[i]] = true;
}

// The operator of a reference case, as the script ran it. False: not run here (Flip with topology).
static bool sk_run_op(Mesh* m, const char* name) {
    ShapeKeys* sk = m->sk;
    if (strcmp(name, "from_mix") == 0 || strcmp(name, "from_mix_chain") == 0) {
        shapekey_add(m, NULL, true); // the operator (the UI): "Key N"
    } else if (strcmp(name, "flip") == 0) {
        shapekey_flip(m, sk->active, NULL);
    } else if (strncmp(name, "apply_to_basis", 14) == 0) {
        shapekey_apply_to_basis(m, sk->active);
    } else if (strcmp(name, "make_basis_c") == 0) {
        shapekey_make_basis(m, sk->active);
    } else if (strcmp(name, "apply_all") == 0) {
        shapekeys_clear_all(m, true);
    } else if (strcmp(name, "clear") == 0) {
        shapekeys_clear_values(m);
    } else if (strcmp(name, "edit_basis") == 0) {
        sk->active = 0;
        shapekeys_edit_begin(m);
        sk_move(m, 2, 0.1f, 0.2f, 0.3f);
        sk_move(m, 15, -0.2f, 0.0f, 0.1f);
        shapekeys_edit_end(m);
    } else if (strcmp(name, "edit_a") == 0) {
        sk->active = 1;
        shapekeys_edit_begin(m);
        sk_move(m, 2, 0.1f, 0.2f, 0.3f);
        sk_move(m, 14, 0.0f, -0.3f, 0.05f);
        shapekeys_edit_end(m);
    } else if (strcmp(name, "edit_e") == 0) {
        sk->active = 5;
        shapekeys_edit_begin(m);
        sk_move(m, 6, 0.05f, 0.05f, 0.05f);
        sk_move(m, 7, 0.1f, 0.0f, 0.0f);
        shapekeys_edit_end(m);
    } else if (strcmp(name, "propagate") == 0) {
        static const int sel[] = { 1, 2, 3, 9 };
        sk->active = 2;
        shapekeys_edit_begin(m);
        sk_select(m, sel, 4);
        shapekeys_propagate_to_all(m);
        shapekeys_edit_end(m);
    } else if (strcmp(name, "blend_add") == 0) {
        static const int sel[] = { 1, 2, 3, 4, 9, 14 };
        sk->active = 2;
        shapekeys_edit_begin(m);
        sk_select(m, sel, 6);
        shapekeys_blend_from_shape(m, shapekey_find(m, "C"), 0.6f, true);
        shapekeys_edit_end(m);
    } else if (strcmp(name, "blend_replace") == 0) {
        static const int sel[] = { 0, 5, 6, 7, 8, 9 };
        sk->active = 4;
        shapekeys_edit_begin(m);
        sk_select(m, sel, 6);
        shapekeys_blend_from_shape(m, shapekey_find(m, "B"), 0.4f, false);
        shapekeys_edit_end(m);
    } else if (strcmp(name, "remove_a") == 0 || strcmp(name, "remove_basis") == 0) {
        shapekey_remove(m, sk->active);
    } else if (strcmp(name, "move_up_c") == 0 || strcmp(name, "move_up_a") == 0) {
        shapekey_move(m, sk->active, -1);
    } else if (strcmp(name, "move_top_d") == 0) {
        shapekey_move(m, sk->active, -2);
    } else if (strcmp(name, "move_bottom_a") == 0) {
        shapekey_move(m, sk->active, 2);
    } else {
        return false;
    }
    return true;
}

static void test_shapekeys_ref(void) {
    printf("shape keys contra o Blender 5.1\n");
    int evals = 0, ops = 0;
    for (size_t ci = 0; ci < sizeof SKR_CASES / sizeof SKR_CASES[0]; ci++) {
        const SkrCase* c = &SKR_CASES[ci];
        static Mesh m;
        sk_ref_mesh(&m, c);
        vec3* out = malloc(sizeof *out * (size_t)c->nv);
        if (!c->is_op) {
            shapekeys_evaluate(&m, out);
            float d = sk_max_diff(out, c->result, c->nv);
            CHECK(d < 2e-5f, "%s: vértices avaliados a %g do Blender", c->name, d);
            evals++;
        } else if (sk_run_op(&m, c->name)) {
            float d = sk_max_diff(m.co, c->rmesh, c->nv);
            CHECK(d < 2e-5f, "%s: malha a %g do Blender", c->name, d);
            int n = m.sk ? m.sk->count : 0;
            CHECK(n == c->nrkeys, "%s: %d chaves (Blender %d)", c->name, n, c->nrkeys);
            for (int k = 0; k < n && k < c->nrkeys; k++) {
                const SkrKey* r = &c->rkeys[k];
                const ShapeKey* kb = &m.sk->keys[k];
                CHECK(strcmp(kb->name, r->name) == 0, "%s: chave %d %s (Blender %s)", c->name, k, kb->name, r->name);
                CHECK(kb->relative == r->rel, "%s: %s relativa a %d (Blender %d)", c->name, r->name, kb->relative, r->rel);
                CHECK(fabsf(kb->value - r->value) < 1e-6f, "%s: %s valor %g (Blender %g)", c->name, r->name, kb->value, r->value);
                CHECK(fabsf(kb->pos * 100.0f - r->frame) < 1e-3f, "%s: %s quadro %g (Blender %g)", c->name, r->name,
                      kb->pos * 100.0f, r->frame);
                shapekey_positions(&m, k, out);
                float d2 = sk_max_diff(out, r->co, c->nv);
                CHECK(d2 < 2e-5f, "%s: chave %s a %g do Blender", c->name, r->name, d2);
            }
            if (n) CHECK(m.sk->active == c->ractive, "%s: ativa %d (Blender %d)", c->name, m.sk->active, c->ractive);
            ops++;
        }
        free(out);
        mesh_free(&m);
    }
    printf("  %d avaliações, %d operadores\n", evals, ops);
}

// The GPU tables applied on the CPU (the shader's sum) give the evaluation.
static void sk_apply_tables(const Mesh* m, const ShapeGpuTables* t, const float* w, vec3* out) {
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 p = m->co[v];
        for (uint32_t e = t->vstart[v]; e < t->vstart[v + 1]; e++) {
            const ShapeGpuEntry* g = &t->e[e];
            p = v3_add(p, v3_scale(v3(g->d[0], g->d[1], g->d[2]), w[g->slot]));
        }
        out[v] = p;
    }
}

static void test_shapekeys_tables(void) {
    printf("shape keys: tabelas da GPU\n");
    int n = 0;
    for (size_t ci = 0; ci < sizeof SKR_CASES / sizeof SKR_CASES[0]; ci++) {
        const SkrCase* c = &SKR_CASES[ci];
        if (c->is_op) continue;
        static Mesh m;
        sk_ref_mesh(&m, c);
        ShapeGpuTables t = { 0 };
        bool ok = shapekeys_gpu_tables(&m, &t);
        float* w = calloc((size_t)m.sk->count, sizeof *w);
        shapekeys_slot_weights(&m, w);
        vec3* out = malloc(sizeof *out * (size_t)c->nv);
        if (ok) sk_apply_tables(&m, &t, w, out);
        float d = ok ? sk_max_diff(out, c->result, c->nv) : 1.0f;
        CHECK(ok && d < 2e-5f, "%s: tabelas da GPU a %g do Blender", c->name, d);
        n++;
        free(w);
        free(out);
        shapekeys_gpu_tables_free(&t);
        mesh_free(&m);
    }
    printf("  %d casos\n", n);
}

// Extrude, delete, interpolated and copied vertices keep the keys; Edit Mode with new vertices.
static void test_shapekeys_topology(void) {
    printf("shape keys: topologia\n");
    static Scene s;
    scene_init_empty(&s);
    int oi = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[oi].mesh];
    shapekey_add(m, NULL, false);
    int k = shapekey_add(m, NULL, false);
    CHECK(strcmp(m->sk->keys[0].name, "Basis") == 0 && strcmp(m->sk->keys[k].name, "Key 1") == 0, "nomes %s %s",
          m->sk->keys[0].name, m->sk->keys[k].name);
    vec3* p = malloc(sizeof *p * 64);
    shapekey_positions(m, k, p);
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (m->co[v].z > 0) p[v] = v3_add(p[v], v3(0.0f, 0.0f, 0.5f)); // the top goes up
    shapekey_set_positions(m, k, p);
    CHECK(m->sk->keys[k].n == 4, "esparsa: %u vértices na chave", m->sk->keys[k].n);
    shapekey_set_value(m, k, 1.0f);
    // Edit Mode on the Basis: extrude the top face and move it up. With new vertices Blender propagates nothing: the
    // key keeps its layer, the copies where their sources were in it (0.5 below the moved Basis).
    m->sk->active = 0;
    shapekeys_edit_begin(m);
    mesh_select_all(m, false);
    for (uint32_t v = 0; v < m->vert_count; v++) m->vsel[v] = m->co[v].z > 0;
    vec3 nrm;
    mesh_extrude(m, &nrm);
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (m->vsel[v]) m->co[v].z += 1.0f;
    mesh_update_positions(m);
    shapekeys_edit_end(m);
    CHECK(m->vert_count == 12, "extrudado: %u vértices", m->vert_count);
    shapekeys_evaluate(m, p);
    int raised = 0, lowered = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float dz = p[v].z - m->co[v].z;
        if (fabsf(dz - 0.5f) < 1e-6f) raised++;
        if (fabsf(dz + 0.5f) < 1e-6f) lowered++;
    }
    CHECK(raised == 4 && lowered == 4, "%d vértices sobem e %d descem com a chave (4 e 4)", raised, lowered);
    // delete the bottom: the key's vertices are renumbered
    mesh_select_all(m, false);
    for (uint32_t v = 0; v < m->vert_count; v++) m->vsel[v] = m->co[v].z < 0;
    mesh_delete(m, SELECT_VERTEX);
    CHECK(m->vert_count == 8, "apagado: %u vértices", m->vert_count);
    bool ok = true;
    for (uint32_t i = 0; i < m->sk->keys[k].n; i++) ok &= m->sk->keys[k].vi[i] < m->vert_count && (i == 0 || m->sk->keys[k].vi[i] > m->sk->keys[k].vi[i - 1]);
    CHECK(ok && m->sk->keys[k].n == 8, "renumerados em ordem (%u)", m->sk->keys[k].n);
    // interpolated vertex: the blend of the offsets (0.75 * 0.5 + 0.25 * -0.5)
    uint32_t src[2] = { 0, 0 };
    for (uint32_t v = 0; v < m->vert_count; v++) {
        if (fabsf(key_get_t(m, k, v).z - 0.5f) < 1e-6f) src[0] = v;
        if (fabsf(key_get_t(m, k, v).z + 0.5f) < 1e-6f) src[1] = v;
    }
    float w[2] = { 0.75f, 0.25f };
    uint32_t nv = mesh_vert_interp(m, src, w, 2);
    CHECK(fabsf(key_get_t(m, k, nv).z - 0.25f) < 1e-6f, "interpolado: %g", key_get_t(m, k, nv).z);
    // copies (undo) carry everything
    static Mesh c;
    mesh_copy(&c, m);
    CHECK(c.sk && c.sk->count == 2 && c.sk->keys[k].n == m->sk->keys[k].n, "cópia leva as chaves");
    mesh_free(&c);
    free(p);
    scene_clear(&s);
}

// scene_evaluate: the shape keys before the armature, redone only when something changes.
static void test_shapekeys_scene(void) {
    printf("shape keys: avaliação na cena\n");
    static Scene s;
    scene_init_empty(&s);
    int oi = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[oi].mesh];
    shapekey_add(m, NULL, false);
    int k = shapekey_add(m, "Up", false);
    vec3 p[8];
    shapekey_positions(m, k, p);
    for (int v = 0; v < 8; v++) p[v].z += 1.0f;
    shapekey_set_positions(m, k, p);
    shapekey_set_value(m, k, 0.0f);
    scene_evaluate(&s, -1);
    const Mesh* e = object_eval_mesh(&s, &s.objects[oi]);
    CHECK(e != m && fabsf(e->co[0].z - m->co[0].z) < 1e-7f, "valor 0: a forma da malha");
    shapekey_set_value(m, k, 0.5f);
    scene_evaluate(&s, -1);
    e = object_eval_mesh(&s, &s.objects[oi]);
    CHECK(e != m && fabsf(e->co[0].z - (m->co[0].z + 0.5f)) < 1e-6f, "valor 0.5: sobe 0.5 (%g)", e->co[0].z - m->co[0].z);
    uint32_t serial = m->deform_serial;
    scene_evaluate(&s, -1);
    CHECK(m->deform_serial == serial, "parado: não recalcula");
    shapekey_set_value(m, k, 1.0f);
    scene_evaluate(&s, -1);
    CHECK(m->deform_serial != serial && fabsf(object_eval_mesh(&s, &s.objects[oi])->co[0].z - (m->co[0].z + 1.0f)) < 1e-6f,
          "valor 1: recalcula");
    // with an armature: shape first, then the bone
    int ai = scene_add_armature(&s, v3(0, 0, 0));
    Object* ao = &s.objects[ai];
    Armature* a = object_armature(&s, ao);
    oi = 0;
    mesh_vgroup_add(m, a->bones[0].name);
    for (uint32_t v = 0; v < m->vert_count; v++) mesh_set_weight(m, 0, v, 1.0f);
    mesh_weights_changed(m);
    s.objects[oi].deform_modifier = true;
    s.objects[oi].deform_armature = ai;
    a->bones[0].loc = v3(0.0f, 0.0f, 2.0f); // pose: the bone's Y is the world Z: moves along +Z... any translation
    armature_update(a);
    scene_evaluate(&s, -1);
    e = object_eval_mesh(&s, &s.objects[oi]);
    mat4 rinv;
    mat4_inverse(a->bones[0].rest, &rinv);
    mat4 skin = mat4_mul(a->bones[0].pose, rinv);
    vec3 want = mat4_mul_point(skin, v3_add(m->co[0], v3(0, 0, 1.0f)));
    CHECK(v3_len(v3_sub(e->co[0], want)) < 1e-5f, "forma e depois o osso (%g)", v3_len(v3_sub(e->co[0], want)));
    scene_clear(&s);
}


// A cube with two keys: "Up" (the top 1 m up) and "Side" relative to it, weighted by the group "Top".
static int sk_cube(Scene* s) {
    int oi = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* m = &s->meshes[s->objects[oi].mesh];
    int g = mesh_vgroup_add(m, "Top");
    for (uint32_t v = 0; v < m->vert_count; v++) mesh_set_weight(m, g, v, m->co[v].z > 0 ? (v % 2 ? 0.5f : 1.0f) : 0.0f);
    mesh_weights_changed(m);
    shapekey_add(m, NULL, false);
    int up = shapekey_add(m, "Up", false), side = shapekey_add(m, "Side", false);
    vec3 p[8];
    shapekey_positions(m, up, p);
    for (int v = 0; v < 8; v++)
        if (p[v].z > 0) p[v].z += 1.0f;
    shapekey_set_positions(m, up, p);
    for (int v = 0; v < 8; v++) p[v].x += 0.25f;
    shapekey_set_positions(m, side, p);
    ShapeKey* kb = &m->sk->keys[side];
    kb->relative = up;
    snprintf(kb->vgroup, sizeof kb->vgroup, "Top");
    kb->slider_min = -1.0f;
    kb->value = -0.5f;
    m->sk->keys[up].value = 0.3f;
    m->sk->keys[up].lock_shape = true;
    m->sk->active = side;
    shapekeys_touch(m);
    return oi;
}

static void test_shapekeys_file(void) {
    printf("shape keys: .tlend v33\n");
    static Scene a, b;
    scene_init_empty(&a);
    int oi = sk_cube(&a);
    Mesh* m = &a.meshes[a.objects[oi].mesh];
    snprintf(m->sk->keys[2].name, TL_SHAPEKEY_NAME_LEN, "Side key"); // a name with a space
    vec3 want[8], got[8];
    shapekeys_evaluate(m, want);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_shapekeys.tlend";
    CHECK(scene_save_file(&a, &v, path, err, sizeof err), "salvar: %s", err);
    scene_init_empty(&b);
    CHECK(scene_load_file(&b, NULL, path, err, sizeof err), "abrir: %s", err);
    const Mesh* bm = b.object_count ? &b.meshes[b.objects[oi].mesh] : NULL;
    CHECK(bm && bm->sk && bm->sk->count == 3, "3 chaves de volta");
    if (bm && bm->sk && bm->sk->count == 3) {
        const ShapeKey* k = &bm->sk->keys[2];
        CHECK(strcmp(k->name, "Side key") == 0 && k->relative == 1 && strcmp(k->vgroup, "Top") == 0 && k->value == -0.5f &&
                  k->slider_min == -1.0f && bm->sk->active == 2 && bm->sk->keys[1].lock_shape,
              "nome, relativa, grupo, valor, intervalo, ativa, trava");
        shapekeys_evaluate(bm, got);
        float d = 0.0f;
        for (int i = 0; i < 8; i++) d = fmaxf(d, v3_len(v3_sub(got[i], want[i])));
        CHECK(d < 1e-6f, "a mesma mistura (%g)", d);
    }
    scene_clear(&b);
    // saved in Edit Mode on a key: written as leaving Edit Mode would leave it; the scene stays in Edit Mode
    m->sk->active = 1;
    shapekeys_edit_begin(m);
    m->co[0].x += 1.0f;
    CHECK(scene_save_file(&a, &v, path, err, sizeof err), "salvar no Modo Edição: %s", err);
    CHECK(m->sk->edit_key == 1, "continua no Modo Edição");
    scene_init_empty(&b);
    CHECK(scene_load_file(&b, NULL, path, err, sizeof err), "abrir: %s", err);
    shapekeys_edit_end(m);
    bm = b.object_count ? &b.meshes[b.objects[oi].mesh] : NULL;
    if (bm && bm->sk) {
        vec3 pa[8], pb[8];
        float d = 0.0f;
        for (int k = 0; k < 3; k++) {
            shapekey_positions(m, k, pa);
            shapekey_positions(bm, k, pb);
            for (int i = 0; i < 8; i++) d = fmaxf(d, v3_len(v3_sub(pa[i], pb[i])));
        }
        CHECK(d < 1e-6f && bm->sk->edit_key < 0, "as chaves como ao sair do Modo Edição (%g)", d);
    }
    scene_clear(&b);
    scene_clear(&a);
    remove(path);
}

// Keyed values (key_blocks["name"].value), a corrective shape driven by a bone, a driver reading a value.
static void test_shapekeys_anim(void) {
    printf("shape keys: animação e drivers\n");
    static Scene s;
    scene_init_empty(&s);
    int oi = sk_cube(&s);
    Mesh* m = &s.meshes[s.objects[oi].mesh];
    char path[TL_CURVE_PROP_LEN];
    shapekey_value_path("Up", path, sizeof path);
    CHECK(strcmp(path, "key_blocks[\"Up\"].value") == 0, "caminho do Blender: %s", path);
    CHECK(rig_channel_ptr(&s, oi, "", CH_PROP, path) == &m->sk->keys[1].value, "rig_channel_ptr aponta para o valor");
    CHECK(rig_channel_ptr(&s, oi, "", CH_PROP, "eval_time") == &m->sk->eval_time, "eval_time");
    CHECK(rig_prop_add(&s, oi, "", path, PROP_FLOAT) < 0, "nome reservado para propriedades");
    anim_key_prop(&s, oi, "", path, 0.0f, 1, 0);
    anim_key_prop(&s, oi, "", path, 1.0f, 11, 0);
    anim_key_prop(&s, oi, "", path, 3.0f, 21, 0); // past the range: held at the slider max
    anim_evaluate_scene(&s, 11);
    scene_evaluate(&s, -1);
    CHECK(fabsf(m->sk->keys[1].value - 1.0f) < 1e-6f, "quadro 11: valor 1 (%g)", m->sk->keys[1].value);
    const Mesh* e = object_eval_mesh(&s, &s.objects[oi]);
    uint32_t top = 0;
    while (m->co[top].z < 0) top++;
    float dz = e->co[top].z - m->co[top].z;
    CHECK(fabsf(dz - 1.0f) < 1e-5f, "a malha segue a key (%g)", dz);
    anim_evaluate_scene(&s, 21);
    CHECK(m->sk->keys[1].value == 1.0f, "valor preso no máximo do intervalo (%g)", m->sk->keys[1].value);
    // rename: the curve follows
    char old[TL_SHAPEKEY_NAME_LEN];
    shapekey_rename(m, 1, "Raise", old);
    rig_shapekey_renamed(&s, s.objects[oi].mesh, old, "Raise");
    char np[TL_CURVE_PROP_LEN];
    shapekey_value_path("Raise", np, sizeof np);
    const Action* act = scene_action_c(&s, s.objects[oi].layer_action[0]);
    CHECK(act && action_find_curve_c(act, "", CH_PROP, np) && !action_find_curve_c(act, "", CH_PROP, path),
          "renomear leva a curva");
    // a corrective shape driven by a bone: Side = the bone's local X rotation / 90 degrees
    int ai = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[ai]);
    char sp[TL_CURVE_PROP_LEN];
    shapekey_value_path("Side", sp, sizeof sp);
    int d = rig_driver_add(&s, oi, "", CH_PROP, sp);
    Driver* dr = &s.rig.drivers[d];
    dr->type = DRIVER_EXPR;
    snprintf(dr->expr, sizeof dr->expr, "var / (pi / 2)");
    dr->vars[0].type = DVAR_TRANSFORM;
    dr->vars[0].t[0].object = ai;
    snprintf(dr->vars[0].t[0].bone, TL_BONE_NAME_LEN, "%s", a->bones[0].name);
    dr->vars[0].t[0].transform = DT_ROT_X;
    dr->vars[0].t[0].space = DSPACE_LOCAL;
    rig_touch(&s);
    float q[4];
    quat_from_axis_angle(v3(1, 0, 0), TL_PI / 4, q);
    memcpy(a->bones[0].quat, q, sizeof q);
    armature_update(a);
    scene_evaluate(&s, -1);
    CHECK(fabsf(m->sk->keys[2].value - 0.5f) < 1e-4f, "driver: osso a 45 graus dá 0.5 (%g)", m->sk->keys[2].value);
    // a driver reading a shape key value (Single Property) into a custom property
    int pi = rig_prop_add(&s, oi, "", "mirror", PROP_FLOAT);
    int d2 = rig_driver_add(&s, oi, "", CH_PROP, "mirror");
    Driver* dr2 = &s.rig.drivers[d2];
    dr2->type = DRIVER_SUM;
    dr2->vars[0].type = DVAR_SINGLE_PROP;
    dr2->vars[0].t[0].object = oi;
    dr2->vars[0].t[0].channel = CH_PROP;
    snprintf(dr2->vars[0].t[0].prop, TL_CURVE_PROP_LEN, "%s", sp);
    rig_touch(&s);
    scene_evaluate(&s, -1);
    CHECK(fabsf(s.rig.props[pi].value - m->sk->keys[2].value) < 1e-5f, "variável lê o valor da shape key (%g)",
          s.rig.props[pi].value);
    char lbl[160];
    rig_channel_label(&s, oi, "", CH_PROP, sp, lbl, sizeof lbl);
    CHECK(strstr(lbl, "Side") != NULL, "rótulo: %s", lbl);
    scene_clear(&s);
}


// Shape keys on a mesh of rp_small_scene (test_rigperf.c): a wave, a corrective relative to it weighted by a group,
// a sparse bulge; mode 0 Relative, 1 Shape Key Lock, 2 Absolute.
static void sk_gpu_keys(Mesh* m, int mode) {
    shapekey_add(m, NULL, false);
    int wave = shapekey_add(m, "Wave", false), corr = shapekey_add(m, "Corr", false), bulge = shapekey_add(m, "Bulge", false);
    vec3* p = malloc(sizeof *p * m->vert_count);
    shapekey_positions(m, wave, p);
    for (uint32_t v = 0; v < m->vert_count; v++) p[v].x += 0.1f * sinf(3.0f * p[v].z);
    shapekey_set_positions(m, wave, p);
    for (uint32_t v = 0; v < m->vert_count; v += 2) p[v].y += 0.05f;
    shapekey_set_positions(m, corr, p);
    shapekey_positions(m, bulge, p);
    for (uint32_t v = 0; v < m->vert_count; v += 7) p[v] = v3_scale(p[v], 1.2f);
    shapekey_set_positions(m, bulge, p);
    free(p);
    ShapeKeys* sk = m->sk;
    sk->keys[wave].value = 0.7f;
    sk->keys[corr].relative = wave;
    sk->keys[corr].value = 0.6f;
    if (m->vgroup_count) snprintf(sk->keys[corr].vgroup, TL_SHAPEKEY_NAME_LEN, "%s", m->vgroups[0].name);
    sk->keys[bulge].slider_min = -1.0f;
    sk->keys[bulge].value = -0.4f;
    sk->active = corr;
    sk->show_only = mode == 1;
    sk->use_relative = mode != 2;
    sk->eval_time = 17.0f;
    for (int i = 0; i < sk->count; i++) sk->keys[i].interp = (uint8_t)(i % SK_INTERP_COUNT);
    shapekeys_touch(m);
}

static void sk_gpu_parity(SkinDevice* d, bool armature, int mode) {
    static Scene s;
    scene_init_empty(&s);
    int mo;
    rp_small_scene(&s, true, 4, &mo);
    Mesh* m = &s.meshes[s.objects[mo].mesh];
    if (!armature) s.objects[mo].deform_modifier = false;
    sk_gpu_keys(m, mode);
    scene_evaluate(&s, -1);
    const Mesh* cpu = object_eval_mesh(&s, &s.objects[mo]);
    const Armature* a = armature && m->deform_arm >= 0 ? object_armature_c(&s, &s.objects[m->deform_arm]) : NULL;
    const DeformLayout* l = a ? armature_deform_layout(a, m->deform_rel, m) : NULL;
    SkinTables t = { 0 };
    ShapeGpuTables st = { 0 };
    bool ok = cpu != m && m->deform_sk && (!armature || l) && skin_tables_build(m, l, 0, &t) && shapekeys_gpu_tables(m, &st);
    SkinGpu* g = ok ? skin_gpu_sync(d, NULL, m, &t, l ? l->mat_count : 0, &st, 1) : NULL;
    float(*mats)[12] = malloc(sizeof *mats * (l && l->mat_count ? l->mat_count : 1));
    float* w = calloc((size_t)m->sk->count, sizeof *w);
    vec3* pos = malloc(sizeof *pos * m->vert_count);
    MeshVertex* rv = malloc(sizeof *rv * m->rvert_count);
    if (l) armature_deform_matrices(a, m->deform_rel, l, mats);
    shapekeys_slot_weights(m, w);
    ok = g && skin_gpu_run(d, g, (const float(*)[12])mats, w, pos, rv, NULL);
    static const char* modes[3] = { "relativas", "Shape Key Lock", "absolutas" };
    CHECK(ok, "skinning com shape keys roda (%s, %s)", modes[mode], armature ? "com armature" : "sem armature");
    if (ok) {
        float dp = rp_max_diff(&pos->x, &cpu->co->x, m->vert_count, 3, 0, 3);
        float dn = rp_max_diff(rv[0].pos, cpu->rverts[0].pos, m->rvert_count, 6, 3, 3);
        printf("  %s, %s: %u vértices, %u entradas, diferença máx. %.2e m\n", modes[mode], armature ? "com armature" : "sem armature",
               m->vert_count, st.entry_count, dp);
        CHECK(dp < 2e-5f && dn < 1e-3f, "GPU × CPU (%s, %s): posição %.2e, normal %.2e", modes[mode],
              armature ? "com armature" : "sem armature", dp, dn);
    }
    if (g) skin_gpu_free(d, g);
    skin_tables_free(&t);
    shapekeys_gpu_tables_free(&st);
    free(mats);
    free(w);
    free(pos);
    free(rv);
    scene_clear(&s);
}

static void test_shapekeys_gpu(GpuDevice* dev) {
    printf("shape keys: skinning na GPU × CPU\n");
    SkinDevice d;
    bool ok = skin_device_init(&d, dev->gpu, dev->device, dev->queue, dev->family);
    CHECK(ok, "pipeline do skinning (%s)", ok ? "ok" : d.error);
    if (!ok) return;
    for (int mode = 0; mode < 3; mode++) {
        sk_gpu_parity(&d, true, mode);
        sk_gpu_parity(&d, false, mode);
    }
    vkDeviceWaitIdle(dev->device);
    skin_device_destroy(&d);
}


// bench-shapekeys [2m]: a tube of 128 x 1568 = 200 k vertices (2m: 128 x 15625 = 2 M) with 50 keys (40 sparse bands of
// 5% of the vertices, 10 broad over half the mesh), every value animated: the CPU evaluation, the deformed copy of the CPU path, and the GPU (the sparse
// offsets in the skinning shader; the alternative, the CPU result uploaded as rest positions, costs the CPU evaluation
// plus 2.4 MB a frame).
static int sk_bench_scene(Scene* s, int keys, int rings) {
    int oi = add_tube(s, 128, rings, 4.0f, v3(0, 0, 0));
    Mesh* m = &s->meshes[s->objects[oi].mesh];
    shapekey_add(m, NULL, false);
    vec3* p = malloc(sizeof *p * m->vert_count);
    for (int k = 0; k < keys; k++) {
        char name[32];
        snprintf(name, sizeof name, "Key %02d", k);
        int i = shapekey_add(m, name, false);
        shapekey_positions(m, i, p);
        bool broad = k % 5 == 4;
        uint32_t band = broad ? m->vert_count / 2 : m->vert_count / 20;
        uint32_t v0 = (uint32_t)((uint64_t)k * 3917 * (m->vert_count / 200000 + 1)) % (m->vert_count - band), v1 = v0 + band;
        for (uint32_t v = v0; v < v1; v++) {
            float s1 = sinf(0.37f * (float)k + p[v].z * 3.0f);
            p[v] = v3_add(p[v], v3(0.02f * s1 * p[v].x, 0.02f * s1 * p[v].y, broad ? 0.01f * s1 : 0.0f));
        }
        shapekey_set_positions(m, i, p);
    }
    free(p);
    return oi;
}

static double sk_median(double* t, int n) {
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && t[j] < t[j - 1]; j--) {
            double x = t[j];
            t[j] = t[j - 1];
            t[j - 1] = x;
        }
    return t[n / 2];
}

static int bench_shapekeys(bool big) {
    static Scene s;
    scene_init_empty(&s);
    double tb = tl_time_seconds();
    int oi = sk_bench_scene(&s, 50, big ? 15624 : 1567);
    printf("cena montada em %.1f s\n", tl_time_seconds() - tb);
    Mesh* m = &s.meshes[s.objects[oi].mesh];
    size_t sparse = shapekeys_memory(m->sk), dense = (size_t)50 * m->vert_count * sizeof(vec3);
    printf("bench-shapekeys: %u vértices, %d chaves, deslocamentos %.1f MB (densas seriam %.1f MB)\n", m->vert_count,
           m->sk->count - 1, (double)sparse / 1048576.0, (double)dense / 1048576.0);
    enum { N = 48 };
    double te[N], ts[N], tu[N];
    vec3* out = malloc(sizeof *out * m->vert_count);
    vec3* upload = malloc(sizeof *upload * m->vert_count);
    for (int f = 0; f < N; f++) {
        for (int k = 1; k < m->sk->count; k++) m->sk->keys[k].value = 0.5f + 0.5f * sinf(0.2f * (float)f + (float)k);
        double t0 = tl_time_seconds();
        shapekeys_evaluate(m, out);
        double t1 = tl_time_seconds();
        memcpy(upload, out, sizeof *out * m->vert_count); // the upload of the alternative (to host memory)
        double t2 = tl_time_seconds();
        scene_evaluate(&s, -1); // the CPU path: the deformed copy with its render vertices and normals
        double t3 = tl_time_seconds();
        te[f] = (t1 - t0) * 1000.0;
        tu[f] = (t2 - t0) * 1000.0;
        ts[f] = (t3 - t2) * 1000.0;
    }
    printf("  avaliação na CPU: %.2f ms/quadro (+ cópia de %.1f MB: %.2f ms)\n", sk_median(te, N),
           (double)m->vert_count * sizeof(vec3) / 1048576.0, sk_median(tu, N));
    // an undo step copies the keys: the offsets are shared (copy on write)
    double c0 = tl_time_seconds();
    ShapeKeys* undo_copy = NULL;
    shapekeys_copy(&undo_copy, m->sk);
    double c1 = tl_time_seconds();
    m->sk->keys[3].value = 0.123f; // values change freely; offsets are copied only when written
    shapekey_set_value(m, 3, 0.5f);
    shapekeys_free(undo_copy);
    printf("  cópia das chaves (passo de desfazer): %.3f ms\n", (c1 - c0) * 1000.0);
    printf("  scene_evaluate sem GPU (cópia deformada, normais): %.2f ms/quadro\n", sk_median(ts, N));
    // one value changed with the GPU skinning on: the scene only marks the mesh (hash of the values)
    s.gpu_skinning = true;
    for (int f = 0; f < N; f++) {
        m->sk->keys[1 + f % 50].value = 0.25f + 0.01f * (float)f;
        double t0 = tl_time_seconds();
        scene_evaluate(&s, -1);
        ts[f] = (tl_time_seconds() - t0) * 1000.0;
    }
    printf("  um valor mudado, com skinning na GPU: scene_evaluate %.3f ms (só marca; a GPU mistura)\n", sk_median(ts, N));
    s.gpu_skinning = false;
    // Edit Mode on a key and back (the offsets become relative to it and back)
    m->sk->active = 7;
    for (int f = 0; f < 6; f++) {
        double t0 = tl_time_seconds();
        shapekeys_edit_begin(m);
        double t1 = tl_time_seconds();
        m->co[f].x += 0.01f;
        shapekeys_edit_end(m);
        te[f] = (t1 - t0) * 1000.0;
        tu[f] = (tl_time_seconds() - t1) * 1000.0;
    }
    printf("  Modo Edição numa chave: entrar %.1f ms, sair %.1f ms (uma vez; editar não custa nada por quadro)\n",
           sk_median(te, 6), sk_median(tu, 6));
    char err[256] = "";
    if (test_gpu_device(err, sizeof err)) {
        SkinDevice d;
        if (skin_device_init(&d, g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family)) {
            SkinTables t = { 0 };
            ShapeGpuTables st = { 0 };
            double b0 = tl_time_seconds();
            skin_tables_build(m, NULL, 0, &t);
            shapekeys_gpu_tables(m, &st);
            SkinGpu* g = skin_gpu_sync(&d, NULL, m, &t, 0, &st, 1);
            double b1 = tl_time_seconds();
            float* w = malloc(sizeof *w * (size_t)m->sk->count);
            double tg[N], tc[N];
            for (int f = 0; g && f < N; f++) {
                for (int k = 1; k < m->sk->count; k++) m->sk->keys[k].value = 0.5f + 0.5f * sinf(0.3f * (float)f + (float)k);
                double c0 = tl_time_seconds();
                shapekeys_slot_weights(m, w);
                tc[f] = (tl_time_seconds() - c0) * 1000.0;
                skin_gpu_run(&d, g, NULL, w, NULL, NULL, &tg[f]);
            }
            if (g) {
                printf("  GPU: tabelas %u entradas (%.1f MB) montadas e enviadas em %.0f ms (uma vez); por quadro: pesos na CPU %.4f ms, "
                       "shader %.2f ms (vértices, normais e cantos)\n",
                       st.entry_count, (double)st.entry_count * sizeof(ShapeGpuEntry) / 1048576.0, (b1 - b0) * 1000.0,
                       sk_median(tc, N), sk_median(tg, N));
                skin_gpu_free(&d, g);
            }
            free(w);
            skin_tables_free(&t);
            shapekeys_gpu_tables_free(&st);
            vkDeviceWaitIdle(g_gpu.device);
            skin_device_destroy(&d);
        }
        gpu_device_destroy(&g_gpu);
    }
    free(out);
    free(upload);
    scene_clear(&s);
    return 0;
}

// shapekeys-scene <file>: a UV sphere with three keys (Inflate, Squash relative to it, Point on the top only, weighted
// by a group) animated over 48 frames, for the app.
static int make_shapekeys_scene(const char* path) {
    static Scene s;
    scene_init_default(&s);
    int oi = 0;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH) oi = i;
    s.active = oi;
    Mesh* m = &s.meshes[s.objects[oi].mesh];
    mesh_free(m);
    mesh_reset(m);
    mesh_build_primitive(m, PRIM_UV_SPHERE);
    m->refcount = 1;
    mesh_set_smooth(m, true);
    int g = mesh_vgroup_add(m, "Topo");
    for (uint32_t v = 0; v < m->vert_count; v++) mesh_set_weight(m, g, v, clampf(m->co[v].z, 0.0f, 1.0f));
    mesh_weights_changed(m);
    shapekey_add(m, NULL, false);
    int inflate = shapekey_add(m, "Inchar", false), squash = shapekey_add(m, "Achatar", false), point = shapekey_add(m, "Pontudo", false);
    vec3* p = malloc(sizeof *p * m->vert_count);
    shapekey_positions(m, inflate, p);
    for (uint32_t v = 0; v < m->vert_count; v++) p[v] = v3_scale(p[v], 1.3f);
    shapekey_set_positions(m, inflate, p);
    for (uint32_t v = 0; v < m->vert_count; v++) p[v].z *= 0.5f;
    shapekey_set_positions(m, squash, p);
    m->sk->keys[squash].relative = inflate;
    shapekey_positions(m, point, p);
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (p[v].z > 0.7f) p[v].z += 0.8f * (p[v].z - 0.7f) / 0.3f;
    shapekey_set_positions(m, point, p);
    snprintf(m->sk->keys[point].vgroup, TL_SHAPEKEY_NAME_LEN, "Topo");
    free(p);
    s.frame_end = 48;
    char path_v[TL_CURVE_PROP_LEN];
    float keys[3][3] = { { 0, 1, 0 }, { 0, 0, 1 }, { 1, 0, 1 } };
    for (int k = 0; k < 3; k++) {
        shapekey_value_path(m->sk->keys[k + 1].name, path_v, sizeof path_v);
        for (int f = 0; f < 3; f++) anim_key_prop(&s, oi, "", path_v, keys[k][f], 1.0f + 24.0f * (float)f, 0);
    }
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf("%s: %s\n", path, ok ? "ok" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}


// Shift+D, Ctrl+C and Ctrl+V in Edit Mode carry the vertex groups and shape keys.
static void test_shapekeys_duplicate(void) {
    printf("shape keys: duplicar, copiar e colar\n");
    static Scene s;
    scene_init_empty(&s);
    int oi = sk_cube(&s);
    Mesh* m = &s.meshes[s.objects[oi].mesh];
    m->sk->active = 0;
    shapekeys_edit_begin(m);
    mesh_select_all(m, false);
    for (uint32_t v = 0; v < m->vert_count; v++) m->vsel[v] = m->co[v].z > 0; // the top face
    uint32_t added = mesh_duplicate_selected(m);
    CHECK(added == 4 && m->face_count == 7, "Shift+D: %u vértices, %u faces", added, m->face_count);
    for (uint32_t v = 8; v < m->vert_count; v++) m->co[v].x += 3.0f; // moved away
    mesh_update_positions(m);
    // Ctrl+C of the copy, Ctrl+V into a new mesh without keys (Object Mode)
    static Mesh clip;
    CHECK(mesh_extract_selected(m, &clip) && clip.vert_count == 4 && clip.face_count == 1 && clip.sk && clip.sk->count == 3 &&
              clip.vgroup_count == 1,
          "Ctrl+C: 4 vértices, 1 face, grupo e 3 chaves");
    shapekeys_edit_end(m);
    shapekey_set_value(m, 1, 1.0f);
    shapekey_set_value(m, 2, 0.0f);
    vec3 e[12];
    shapekeys_evaluate(m, e);
    float d = 0.0f;
    for (uint32_t v = 8; v < 12; v++) d = fmaxf(d, fabsf(e[v].z - m->co[v].z - 1.0f));
    CHECK(d < 1e-6f, "as cópias sobem com a chave Up (%g)", d);
    static Mesh dst;
    mesh_reset(&dst);
    mesh_build_primitive(&dst, PRIM_PLANE);
    mesh_append(&dst, &clip, mat4_translate(v3(0, 0, 5)), 0);
    CHECK(dst.sk && dst.sk->count == 3 && shapekey_find(&dst, "Up") == 1 && dst.vgroup_count == 1,
          "Ctrl+V numa malha sem chaves: chaves e grupo criados");
    if (dst.sk && dst.sk->count == 3) {
        shapekey_set_value(&dst, 1, 1.0f);
        shapekey_set_value(&dst, 2, 0.0f);
        vec3* p = malloc(sizeof *p * dst.vert_count);
        shapekeys_evaluate(&dst, p);
        float dp = 0.0f, dq = 0.0f;
        for (uint32_t v = 0; v < dst.vert_count; v++) {
            float dz = p[v].z - dst.co[v].z;
            if (v < 4) dp = fmaxf(dp, fabsf(dz)); // the plane does not move
            else dq = fmaxf(dq, fabsf(dz - 1.0f)); // the pasted top goes up by 1
        }
        CHECK(dp < 1e-6f && dq < 1e-6f, "colado: o plano fica, a face colada sobe (%g, %g)", dp, dq);
        free(p);
    }
    mesh_free(&dst);
    mesh_free(&clip);
    scene_clear(&s);
}


// --- .blend: tests/data/shapekeys/vNNN.{blend,txt} from tools/shapekey_blend_ref.py ---

typedef struct SkbObject {
    char name[64];
    int keys, active, relative, lock;
    float eval_time;
    char key_line[8][256];
    int nframes;
    int frame[3];
    int nv;
    float* co[3]; // per frame, nv * 3
    float copy[3];
} SkbObject;

typedef struct SkbRef {
    SkbObject obj[2];
    int count;
} SkbRef;

static SkbObject* skb_find(SkbRef* r, const char* name) {
    for (int i = 0; i < r->count; i++)
        if (strcmp(r->obj[i].name, name) == 0) return &r->obj[i];
    return NULL;
}

static void skb_free(SkbRef* r) {
    for (int i = 0; i < r->count; i++)
        for (int f = 0; f < 3; f++) free(r->obj[i].co[f]);
}

static bool skb_read(const char* path, SkbRef* r) {
    memset(r, 0, sizeof *r);
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    static char line[65536];
    SkbObject* cur = NULL;
    int kl = 0;
    while (fgets(line, sizeof line, f)) {
        char name[64];
        int fr, nv;
        float x;
        if (strncmp(line, "object ", 7) == 0 && r->count < 2) {
            cur = &r->obj[r->count++];
            kl = 0;
            sscanf(line, "object %63s %d %d %d %d %f", cur->name, &cur->keys, &cur->active, &cur->relative, &cur->lock, &cur->eval_time);
        } else if (strncmp(line, "key ", 4) == 0 && cur && kl < 8) {
            line[strcspn(line, "\r\n")] = '\0';
            snprintf(cur->key_line[kl++], 256, "%s", line + 4);
        } else if (sscanf(line, "frame %d %63s %d", &fr, name, &nv) == 3) {
            SkbObject* o = skb_find(r, name);
            if (!fgets(line, sizeof line, f) || !o || o->nframes >= 3) continue;
            o->frame[o->nframes] = fr;
            o->nv = nv;
            float* co = malloc(sizeof *co * (size_t)nv * 3);
            char* p = line;
            for (int i = 0; i < nv * 3; i++) co[i] = strtof(p, &p);
            o->co[o->nframes++] = co;
        } else if (sscanf(line, "copy %d %f", &fr, &x) == 2) {
            SkbObject* o = skb_find(r, "Face");
            for (int i = 0; o && i < o->nframes; i++)
                if (o->frame[i] == fr) o->copy[i] = x;
        }
    }
    fclose(f);
    return r->count > 0;
}

static int skb_object(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static const char* skb_interp_name(int i) {
    static const char* n[SK_INTERP_COUNT] = { "KEY_LINEAR", "KEY_CARDINAL", "KEY_BSPLINE", "KEY_CATMULL_ROM" };
    return i >= 0 && i < SK_INTERP_COUNT ? n[i] : "?";
}

// The scene against a reference: key settings and the evaluated vertices of Face and Abs at its frames.
static void skb_compare(Scene* s, SkbRef* r, const char* what) {
    for (int oi = 0; oi < r->count; oi++) {
        SkbObject* ro = &r->obj[oi];
        int o = skb_object(s, ro->name);
        const Mesh* m = o >= 0 && s->objects[o].mesh >= 0 ? &s->meshes[s->objects[o].mesh] : NULL;
        CHECK(m && m->sk && m->sk->count == ro->keys, "%s %s: %d chaves (Blender %d)", what, ro->name, m && m->sk ? m->sk->count : 0,
              ro->keys);
        if (!m || !m->sk || m->sk->count != ro->keys) continue;
        CHECK(m->sk->active == ro->active && m->sk->use_relative == (ro->relative != 0) && m->sk->show_only == (ro->lock != 0),
              "%s %s: ativa %d, relativo, lock", what, ro->name, m->sk->active);
        for (int k = 0; k < ro->keys && k < 8; k++) {
            const ShapeKey* kb = &m->sk->keys[k];
            char mine[256];
            snprintf(mine, sizeof mine, "%s|%s|%d|%g|%g|%g|%d|%d|%s", kb->name, kb->vgroup, kb->relative, kb->slider_min,
                     kb->slider_max, kb->value, kb->mute ? 1 : 0, kb->lock_shape ? 1 : 0, skb_interp_name(kb->interp));
            // the value of an animated / driven key is checked by the evaluation below
            char a[256], b[256];
            snprintf(a, sizeof a, "%s", mine);
            snprintf(b, sizeof b, "%s", ro->key_line[k]);
            char* va = strchr(a, '|');
            for (int j = 0; j < 4 && va; j++) va = strchr(va + 1, '|');
            char* vb = strchr(b, '|');
            for (int j = 0; j < 4 && vb; j++) vb = strchr(vb + 1, '|');
            if (va && vb) { // drop the value field
                char* ea = strchr(va + 1, '|');
                char* eb = strchr(vb + 1, '|');
                if (ea) memmove(va, ea, strlen(ea) + 1);
                if (eb) memmove(vb, eb, strlen(eb) + 1);
            }
            CHECK(strcmp(a, b) == 0, "%s %s: chave %s (Blender %s)", what, ro->name, mine, ro->key_line[k]);
        }
    }
    SkbObject* face = skb_find(r, "Face");
    for (int fi = 0; face && fi < face->nframes; fi++) {
        int frame = face->frame[fi];
        s->frame_current = frame;
        anim_evaluate_scene(s, (float)frame);
        scene_evaluate(s, -1);
        for (int oi = 0; oi < r->count; oi++) {
            SkbObject* ro = &r->obj[oi];
            int o = skb_object(s, ro->name);
            if (o < 0 || fi >= ro->nframes) continue;
            const Mesh* e = object_eval_mesh(s, &s->objects[o]);
            float d = (int)e->vert_count == ro->nv ? 0.0f : 1.0f;
            for (int v = 0; v < ro->nv && d < 1.0f; v++)
                for (int c = 0; c < 3; c++) d = fmaxf(d, fabsf(v3_get(e->co[v], c) - ro->co[fi][v * 3 + c]));
            CHECK(d < 1e-4f, "%s %s quadro %d: vértices a %g do Blender", what, ro->name, frame, d);
        }
        int fo = skb_object(s, "Face");
        int pi = fo >= 0 ? rig_prop_find(s, fo, "", "copy") : -1;
        CHECK(pi >= 0 && fabsf(s->rig.props[pi].value - face->copy[fi]) < 1e-4f, "%s quadro %d: driver lendo Smile = %g (Blender %g)",
              what, frame, pi >= 0 ? s->rig.props[pi].value : -1.0f, face->copy[fi]);
    }
}

static void test_shapekeys_blend(void) {
    printf("shape keys: importar .blend (4.0 a 5.3)\n");
    static const char* versions[] = { "v400", "v402", "v405", "v500", "v501", "v503" };
    for (size_t i = 0; i < sizeof versions / sizeof versions[0]; i++) {
        char bpath[512], tpath[512];
        snprintf(bpath, sizeof bpath, "%s/tests/data/shapekeys/%s.blend", TLENDER_SOURCE_DIR, versions[i]);
        snprintf(tpath, sizeof tpath, "%s/tests/data/shapekeys/%s.txt", TLENDER_SOURCE_DIR, versions[i]);
        SkbRef r;
        if (!skb_read(tpath, &r)) {
            CHECK(false, "referência %s", tpath);
            continue;
        }
        static Scene s;
        scene_init_empty(&s);
        BlendImport imp;
        if (bi_import(&s, bpath, false, &imp)) {
            skb_compare(&s, &r, versions[i]);
            blend_import_free(&imp);
        }
        scene_clear(&s);
        skb_free(&r);
    }
}


// .blend export: the scene imported from Blender 5.1's file, written for every target and read back (the keys, their
// animation and drivers); shapekeys-blend-export <folder> writes the files for tools/shapekey_blend_ref.py --check.
static void test_shapekeys_blend_export(const char* keep_dir) {
    printf("shape keys: exportar .blend (4.0 a 5.3)\n");
    char bpath[512], tpath[512];
    snprintf(bpath, sizeof bpath, "%s/tests/data/shapekeys/v501.blend", TLENDER_SOURCE_DIR);
    snprintf(tpath, sizeof tpath, "%s/tests/data/shapekeys/v501.txt", TLENDER_SOURCE_DIR);
    SkbRef r;
    if (!skb_read(tpath, &r)) {
        CHECK(false, "referência %s", tpath);
        return;
    }
    for (int t = 0; t < blend_export_target_count(); t++) {
        const BlendTarget* tg = blend_export_target(t);
        static Scene s, b;
        scene_init_empty(&s);
        BlendImport imp;
        if (!bi_import(&s, bpath, false, &imp)) {
            scene_clear(&s);
            continue;
        }
        blend_import_free(&imp);
        char out[600];
        if (keep_dir) snprintf(out, sizeof out, "%s/shapekeys_v%d.blend", keep_dir, tg->version);
        else snprintf(out, sizeof out, "tlender_test_shapekeys_v%d.blend", tg->version);
        BlendExportOptions o;
        blend_export_options_default(&o);
        o.target_version = tg->version;
        BlendExportReport rep;
        char err[256] = "";
        bool ok = blend_export_file(&s, out, &o, &rep, err, sizeof err);
        CHECK(ok && rep.shape_keys == 8, "exportar para %s: %s (%d chaves)", tg->label, err, rep.shape_keys);
        scene_init_empty(&b);
        if (ok && bi_import(&b, out, false, &imp)) {
            char what[64];
            snprintf(what, sizeof what, "ida e volta %d", tg->version);
            skb_compare(&b, &r, what);
            blend_import_free(&imp);
        }
        scene_clear(&b);
        scene_clear(&s);
        if (!keep_dir) remove(out);
    }
    skb_free(&r);
}


// --- glTF morph targets / FBX blend shapes: tests/data/shapekeys/morph_vNNN.{glb,fbx,txt} (tools/shapekey_gltf_ref.py) ---

// The mesh object with shape keys of a scene (the imported "Face"), -1.
static int skm_object(const Scene* s) {
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_MESH && s->objects[i].mesh >= 0 && s->meshes[s->objects[i].mesh].sk) return i;
    return -1;
}

// The evaluated vertices (world space) of the scene's shape keyed mesh against the reference's "Face" at its frames.
static void skm_compare_from(Scene* s, SkbRef* r, const char* what, int first_frame) {
    SkbObject* ro = skb_find(r, "Face");
    int o = skm_object(s);
    CHECK(ro && o >= 0 && s->meshes[s->objects[o].mesh].sk->count == ro->keys, "%s: malha com %d chaves (Blender %d)", what,
          o >= 0 ? s->meshes[s->objects[o].mesh].sk->count : 0, ro ? ro->keys : 0);
    if (!ro || o < 0) return;
    for (int fi = first_frame; fi < ro->nframes; fi++) {
        int frame = ro->frame[fi];
        s->frame_current = frame;
        anim_evaluate_scene(s, (float)frame);
        scene_evaluate(s, -1);
        const Mesh* e = object_eval_mesh(s, &s->objects[o]);
        mat4 mw = object_matrix(&s->objects[o]);
        float d = e->vert_count ? 0.0f : 1.0f;
        // vertex order and count may differ (glTF splits by corner): each reference vertex against the nearest evaluated one
        for (int v = 0; v < ro->nv && d < 1.0f; v++) {
            vec3 want = v3(ro->co[fi][v * 3], ro->co[fi][v * 3 + 1], ro->co[fi][v * 3 + 2]);
            float best = 1e30f;
            for (uint32_t q = 0; q < e->vert_count; q++) {
                vec3 p = mat4_mul_point(mw, e->co[q]);
                float dd = v3_len(v3_sub(p, want));
                if (dd < best) best = dd;
            }
            d = fmaxf(d, best);
        }
        CHECK(d < 1e-4f, "%s quadro %d: vértices a %g do Blender", what, frame, d);
    }
}

static void skm_compare(Scene* s, SkbRef* r, const char* what) { skm_compare_from(s, r, what, 0); }

static void test_shapekeys_gltf(void) {
    printf("shape keys: glTF (morph targets)\n");
    static const char* versions[] = { "v402", "v501" };
    for (size_t i = 0; i < 2; i++) {
        char gpath[512], tpath[512];
        snprintf(gpath, sizeof gpath, "%s/tests/data/shapekeys/morph_%s.glb", TLENDER_SOURCE_DIR, versions[i]);
        snprintf(tpath, sizeof tpath, "%s/tests/data/shapekeys/morph_%s.txt", TLENDER_SOURCE_DIR, versions[i]);
        SkbRef r;
        if (!skb_read(tpath, &r)) {
            CHECK(false, "referência %s", tpath);
            continue;
        }
        static Scene s, b;
        scene_init_empty(&s);
        IoImportOptions io;
        IoExportOptions eo;
        io_format_defaults(&g_io_gltf, &io, &eo);
        IoReport rep;
        memset(&rep, 0, sizeof rep);
        char err[256] = "";
        bool ok = gltf_import_file_ex(&s, gpath, &io, &rep, getenv("TEMP"), err, sizeof err);
        CHECK(ok && rep.shape_keys == 2, "importar %s: %s (%d morph targets)", gpath, err, rep.shape_keys);
        char what[64];
        snprintf(what, sizeof what, "glTF do Blender %s", versions[i]);
        if (ok) skm_compare(&s, &r, what);
        // export and import back (the values sampled per frame as "weights")
        const char* out = "tlender_test_shapekeys.glb";
        memset(&rep, 0, sizeof rep);
        ok = ok && gltf_export_file(&s, out, &eo, &rep, err, sizeof err);
        CHECK(ok && rep.shape_keys == 2, "exportar glTF: %s (%d morph targets)", err, rep.shape_keys);
        scene_init_empty(&b);
        memset(&rep, 0, sizeof rep);
        if (ok && gltf_import_file_ex(&b, out, &io, &rep, getenv("TEMP"), err, sizeof err)) {
            snprintf(what, sizeof what, "glTF ida e volta %s", versions[i]);
            skm_compare(&b, &r, what);
        }
        scene_clear(&b);
        scene_clear(&s);
        remove(out);
        skb_free(&r);
    }
}

static void test_shapekeys_fbx(void) {
    printf("shape keys: FBX (blend shapes)\n");
    static const char* versions[] = { "v402", "v501" };
    for (size_t i = 0; i < 2; i++) {
        char gpath[512], tpath[512];
        snprintf(gpath, sizeof gpath, "%s/tests/data/shapekeys/morph_%s.fbx", TLENDER_SOURCE_DIR, versions[i]);
        snprintf(tpath, sizeof tpath, "%s/tests/data/shapekeys/morph_%s.txt", TLENDER_SOURCE_DIR, versions[i]);
        SkbRef r;
        if (!skb_read(tpath, &r)) {
            CHECK(false, "referência %s", tpath);
            continue;
        }
        static Scene s, b;
        scene_init_empty(&s);
        IoImportOptions io;
        IoExportOptions eo;
        io_format_defaults(&g_io_fbx, &io, &eo);
        IoReport rep;
        memset(&rep, 0, sizeof rep);
        char err[256] = "";
        bool ok = fbx_import_file(&s, gpath, &io, &rep, err, sizeof err);
        CHECK(ok && rep.shape_keys == 2, "importar %s: %s (%d blend shapes)", gpath, err, rep.shape_keys);
        char what[64];
        snprintf(what, sizeof what, "FBX do Blender %s", versions[i]);
        if (ok) skm_compare_from(&s, &r, what, 2); // Blender's FBX holds no shape key animation: the last frame (value 1)
        // export and import back (the values sampled per frame as "weights")
        const char* out = "tlender_test_shapekeys.fbx";
        memset(&rep, 0, sizeof rep);
        ok = ok && fbx_export_file(&s, out, &eo, &rep, err, sizeof err);
        CHECK(ok && rep.shape_keys == 2, "exportar FBX: %s (%d blend shapes)", err, rep.shape_keys);
        scene_init_empty(&b);
        memset(&rep, 0, sizeof rep);
        if (ok && fbx_import_file(&b, out, &io, &rep, err, sizeof err)) {
            snprintf(what, sizeof what, "FBX ida e volta %s", versions[i]);
            skm_compare_from(&b, &r, what, 2);
        }
        scene_clear(&b);
        scene_clear(&s);
        remove(out);
        skb_free(&r);
    }
}

// The world positions of the shape keyed mesh's evaluated vertices at a frame (n of them at most).
static uint32_t skm_world(Scene* s, int frame, vec3* out, uint32_t n) {
    int o = skm_object(s);
    if (o < 0) return 0;
    s->frame_current = frame;
    anim_evaluate_scene(s, (float)frame);
    scene_evaluate(s, -1);
    const Mesh* e = object_eval_mesh(s, &s->objects[o]);
    mat4 mw = object_matrix(&s->objects[o]);
    uint32_t c = e->vert_count < n ? e->vert_count : n;
    for (uint32_t v = 0; v < c; v++) out[v] = mat4_mul_point(mw, e->co[v]);
    return e->vert_count;
}

static bool skm_usd_roundtrip(Scene* s, Scene* b, int variant, const char* out) {
    IoImportOptions io;
    IoExportOptions eo;
    io_format_defaults(&g_io_usd, &io, &eo);
    eo.variant = variant;
    eo.animation = true;
    IoReport rep;
    memset(&rep, 0, sizeof rep);
    char err[256] = "";
    bool ok = usd_export_file(s, out, &eo, &rep, err, sizeof err);
    CHECK(ok && rep.shape_keys == 2, "exportar USD (variante %d): %s (%d blend shapes)", variant, err, rep.shape_keys);
    scene_init_empty(b);
    memset(&rep, 0, sizeof rep);
    bool ok2 = ok && usd_import_file(b, out, &io, &rep, err, sizeof err);
    CHECK(ok2 && rep.shape_keys == 2, "importar o USD exportado: %s (%d blend shapes)", err, rep.shape_keys);
    return ok2;
}

static void test_shapekeys_usd(void) {
    printf("shape keys: USD (UsdSkel blend shapes)\n");
    static const char* versions[] = { "v402", "v501" };
    static const char* outs[3] = { "tlender_test_shapekeys.usdc", "tlender_test_shapekeys.usda", "tlender_test_shapekeys.usdz" };
    for (size_t i = 0; i < 2; i++) {
        char upath[512], tpath[512];
        snprintf(upath, sizeof upath, "%s/tests/data/shapekeys/morph_%s.usda", TLENDER_SOURCE_DIR, versions[i]);
        snprintf(tpath, sizeof tpath, "%s/tests/data/shapekeys/morph_%s.txt", TLENDER_SOURCE_DIR, versions[i]);
        SkbRef r;
        if (!skb_read(tpath, &r)) {
            CHECK(false, "referência %s", tpath);
            continue;
        }
        static Scene s, b;
        scene_init_empty(&s);
        IoImportOptions io;
        IoExportOptions eo;
        io_format_defaults(&g_io_usd, &io, &eo);
        IoReport rep;
        memset(&rep, 0, sizeof rep);
        char err[256] = "";
        bool ok = usd_import_file(&s, upath, &io, &rep, err, sizeof err);
        CHECK(ok && rep.shape_keys == 2, "importar %s: %s (%d blend shapes)", upath, err, rep.shape_keys);
        char what[64];
        snprintf(what, sizeof what, "USD do Blender %s", versions[i]);
        if (ok) skm_compare(&s, &r, what);
        // export (the mesh is skinned to Blender's one-joint skeleton: the weights go to its SkelAnimation) and back,
        // as usdc, usda and usdz
        for (int v = 0; ok && v < 3; v++) {
            if (skm_usd_roundtrip(&s, &b, v, outs[v])) {
                snprintf(what, sizeof what, "USD ida e volta %s (%d)", versions[i], v);
                skm_compare(&b, &r, what);
            }
            scene_clear(&b);
            remove(outs[v]);
        }
        scene_clear(&s);
        skb_free(&r);
    }
    // A mesh without an armature (from glTF) gets a skeleton of its own; with a posed bone the shapes come first
    char gpath[512];
    snprintf(gpath, sizeof gpath, "%s/tests/data/shapekeys/morph_v501.glb", TLENDER_SOURCE_DIR);
    static Scene s, b;
    scene_init_empty(&s);
    IoImportOptions io;
    IoExportOptions eo;
    io_format_defaults(&g_io_gltf, &io, &eo);
    IoReport rep;
    memset(&rep, 0, sizeof rep);
    char err[256] = "";
    if (gltf_import_file_ex(&s, gpath, &io, &rep, getenv("TEMP"), err, sizeof err)) {
        vec3 want[3][64], got[3][64];
        static const int frames[3] = { 1, 5, 10 };
        uint32_t nv = 0;
        for (int f = 0; f < 3; f++) nv = skm_world(&s, frames[f], want[f], 64);
        if (skm_usd_roundtrip(&s, &b, 1, outs[1])) {
            float d = 0.0f;
            uint32_t nb = 0;
            for (int f = 0; f < 3; f++) {
                nb = skm_world(&b, frames[f], got[f], 64);
                for (uint32_t v = 0; v < nv && v < 64 && nb == nv; v++) d = fmaxf(d, v3_len(v3_sub(got[f][v], want[f][v])));
            }
            CHECK(nb == nv && d < 1e-5f, "USD sem armature: os mesmos vértices nos 3 quadros (%g, %u de %u)", d, nb, nv);
        }
        scene_clear(&b);
        remove(outs[1]);
        // the imported skeleton's joint posed: the blend shapes before the skin, in the file and back
        int arm = -1;
        for (int i = 0; i < s.object_count; i++)
            if (s.objects[i].type == OBJ_ARMATURE) arm = i;
        CHECK(arm < 0, "glTF sem armature");
        int ai = scene_add_armature(&s, v3(0, 0, 0));
        int o = skm_object(&s);
        Armature* a = object_armature(&s, &s.objects[ai]);
        Mesh* m = &s.meshes[s.objects[o].mesh];
        int g = mesh_vgroup_add(m, a->bones[0].name);
        for (uint32_t v = 0; v < m->vert_count; v++) mesh_set_weight(m, g, v, 1.0f);
        mesh_weights_changed(m);
        s.objects[o].deform_modifier = true;
        s.objects[o].deform_armature = ai;
        float q[4];
        quat_from_axis_angle(v3(1, 0, 0), 0.6f, q);
        memcpy(a->bones[0].quat, q, sizeof q);
        a->bones[0].loc = v3(0.1f, 0.2f, 0.3f);
        armature_update(a);
        for (int f = 0; f < 3; f++) nv = skm_world(&s, frames[f], want[f], 64);
        if (skm_usd_roundtrip(&s, &b, 1, outs[1])) {
            float d = 0.0f;
            uint32_t nb = 0;
            for (int f = 0; f < 3; f++) {
                nb = skm_world(&b, frames[f], got[f], 64);
                for (uint32_t v = 0; v < nv && v < 64 && nb == nv; v++) d = fmaxf(d, v3_len(v3_sub(got[f][v], want[f][v])));
            }
            CHECK(nb == nv && d < 1e-4f, "USD com armature posada: os mesmos vértices nos 3 quadros (%g)", d);
        }
        scene_clear(&b);
        remove(outs[1]);
    } else CHECK(false, "importar %s: %s", gpath, err);
    scene_clear(&s);
}

void test_shapekeys_all(void) {
    test_shapekeys_ref();
    test_shapekeys_tables();
    test_shapekeys_topology();
    test_shapekeys_scene();
    test_shapekeys_file();
    test_shapekeys_anim();
    test_shapekeys_duplicate();
    test_shapekeys_blend();
    test_shapekeys_blend_export(NULL);
    test_shapekeys_gltf();
    test_shapekeys_fbx();
    test_shapekeys_usd();
}

int test_shapekeys_main(int argc, char** argv) {
    if (strcmp(argv[1], "bench-shapekeys") == 0) return bench_shapekeys(argc > 2 && strcmp(argv[2], "2m") == 0);
    if (strcmp(argv[1], "shapekeys-scene") == 0) return argc > 2 ? make_shapekeys_scene(argv[2]) : 1;
    if (strcmp(argv[1], "shapekeys-blend-export") == 0 && argc > 2) {
        test_shapekeys_blend_export(argv[2]);
        { // the morph scene as Tlender writes it, for tools/shapekey_gltf_ref.py check
            static Scene s;
            scene_init_empty(&s);
            IoImportOptions io;
            IoExportOptions eo;
            io_format_defaults(&g_io_gltf, &io, &eo);
            IoReport rep;
            memset(&rep, 0, sizeof rep);
            char in[512], out[600], err[256] = "";
            snprintf(in, sizeof in, "%s/tests/data/shapekeys/morph_v501.glb", TLENDER_SOURCE_DIR);
            snprintf(out, sizeof out, "%s/shapekeys.glb", argv[2]);
            bool ok = gltf_import_file_ex(&s, in, &io, &rep, getenv("TEMP"), err, sizeof err) && gltf_export_file(&s, out, &eo, &rep, err, sizeof err);
            CHECK(ok, "glTF para o Blender: %s", err);
            IoImportOptions fio;
            IoExportOptions feo;
            io_format_defaults(&g_io_fbx, &fio, &feo);
            snprintf(out, sizeof out, "%s/shapekeys.fbx", argv[2]);
            ok = ok && fbx_export_file(&s, out, &feo, &rep, err, sizeof err);
            CHECK(ok, "FBX para o Blender: %s", err);
            IoImportOptions uio;
            IoExportOptions ueo;
            io_format_defaults(&g_io_usd, &uio, &ueo);
            ueo.variant = 1;
            ueo.animation = true;
            snprintf(out, sizeof out, "%s/shapekeys.usda", argv[2]); // the mesh without an armature: a skeleton of its own
            ok = ok && usd_export_file(&s, out, &ueo, &rep, err, sizeof err);
            CHECK(ok, "USD para o Blender: %s", err);
            static Scene u;
            scene_init_empty(&u);
            snprintf(in, sizeof in, "%s/tests/data/shapekeys/morph_v501.usda", TLENDER_SOURCE_DIR);
            snprintf(out, sizeof out, "%s/shapekeys_skin.usda", argv[2]); // skinned: the weights on the armature's animation
            ok = ok && usd_import_file(&u, in, &uio, &rep, err, sizeof err) && usd_export_file(&u, out, &ueo, &rep, err, sizeof err);
            CHECK(ok, "USD com armature para o Blender: %s", err);
            scene_clear(&u);
            scene_clear(&s);
        }
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    test_shapekeys_all();
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (g_gpu_ok) {
        test_shapekeys_gpu(&g_gpu);
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

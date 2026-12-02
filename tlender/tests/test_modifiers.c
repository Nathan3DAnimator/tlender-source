// Modifier stack tests (included by test_core.c): the stack data, the evaluation cache and every modifier against the
// meshes Blender 5.1 evaluates (tests/mod_ref.inc, from tools/mod_ref.py). Modes: "mods", "mods-bench",
// "mods-scene <file>".
#include "blend_export.h"
#include "blend_import.h"
#include "io_formats.h"
#include "io_obj.h"
#include "mod_mesh.h"
#include "mod_ops.h"
#include "modifier.h"
#include "modifier_eval.h"
#include "modifier_types.h"

typedef struct ModRefCase {
    const char* name;
    int nv;
    const float* v;
    int nf;
    const int* f;
    int nloose;
    const int* loose;
    int nea;
    const float* ea;
    int smooth;
    const float* op_v;
    const int* op_f;
    int op_nf, op_nv;
    int has_ref;
    float ref[16];
    int unused;
    const char* params;
    int out_v, out_e, out_f, out_l;
    double vol, area;
    const float* out_pos;
} ModRefCase;

#include "mod_ref.inc"

static bool g_mods_verbose = false;

static void mt_build_mesh(Mesh* m, int nv, const float* v, int nf, const int* f, int nloose, const int* loose) {
    mesh_reset(m);
    for (int i = 0; i < nv; i++) mesh_add_vert(m, v3(v[3 * i], v[3 * i + 1], v[3 * i + 2]));
    const int* p = f;
    for (int i = 0; i < nf; i++) {
        uint32_t n = (uint32_t)*p++, vv[256];
        for (uint32_t k = 0; k < n && k < 256; k++) vv[k] = (uint32_t)p[k];
        mesh_add_face(m, vv, n);
        p += n;
    }
    for (int i = 0; i < nloose; i++) mesh_add_loose_edge(m, (uint32_t)loose[2 * i], (uint32_t)loose[2 * i + 1]);
    mesh_rebuild(m);
    mesh_select_all(m, false);
}

// Signed volume and area from triangles fanned around each face's centroid (independent of the first corner, as
// tools/mod_ref.py measures)
static void mt_measure(const Mesh* m, double* vol, double* area) {
    double V = 0, A = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        double c[3] = { 0, 0, 0 };
        for (uint32_t i = 0; i < n; i++) {
            vec3 p = m->co[m->loops[s + i]];
            c[0] += p.x, c[1] += p.y, c[2] += p.z;
        }
        c[0] /= n, c[1] /= n, c[2] /= n;
        double nw[3] = { 0, 0, 0 }; // Newell: the area of a planar polygon whatever its shape
        for (uint32_t i = 0; i < n; i++) {
            vec3 pa = m->co[m->loops[s + i]], pb = m->co[m->loops[s + (i + 1) % n]];
            double a[3] = { pa.x, pa.y, pa.z }, b[3] = { pb.x, pb.y, pb.z };
            double cr[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
            V += (c[0] * cr[0] + c[1] * cr[1] + c[2] * cr[2]) / 6.0;
            nw[0] += cr[0], nw[1] += cr[1], nw[2] += cr[2];
        }
        A += 0.5 * sqrt(nw[0] * nw[0] + nw[1] * nw[1] + nw[2] * nw[2]);
    }
    *vol = V;
    *area = A;
}

// The largest distance from a point of one set to the closest of the other (both ways)
static double mt_set_distance(const vec3* a, int na, const float* b, int nb) {
    double worst = 0;
    for (int dir = 0; dir < 2; dir++) {
        int n1 = dir ? nb : na, n2 = dir ? na : nb;
        for (int i = 0; i < n1; i++) {
            vec3 p = dir ? v3(b[3 * i], b[3 * i + 1], b[3 * i + 2]) : a[i];
            double best = 1e30;
            for (int j = 0; j < n2; j++) {
                vec3 q = dir ? a[j] : v3(b[3 * j], b[3 * j + 1], b[3 * j + 2]);
                double dx = p.x - q.x, dy = p.y - q.y, dz = p.z - q.z, d = dx * dx + dy * dy + dz * dz;
                if (d < best) best = d;
            }
            if (n2 == 0) best = 0;
            if (best > worst) worst = best;
        }
    }
    return sqrt(worst);
}

// A scene with the case's object (and its operand or reference empty); returns the object index.
static int mt_scene(Scene* s, const ModRefCase* c) {
    scene_init_empty(s);
    int mi = scene_alloc_mesh(s);
    mt_build_mesh(&s->meshes[mi], c->nv, c->v, c->nf, c->f, c->nloose, c->loose);
    Mesh* m = &s->meshes[mi];
    for (int i = 0; i < c->nea; i++) {
        uint32_t e = mesh_find_edge(m, (uint32_t)c->ea[4 * i], (uint32_t)c->ea[4 * i + 1]);
        if (e == UINT32_MAX) continue;
        if (c->ea[4 * i + 2] != 0.0f) mesh_set_edge_crease(m, e, c->ea[4 * i + 2]);
        if (c->ea[4 * i + 3] != 0.0f) mesh_set_edge_bweight(m, e, c->ea[4 * i + 3]);
    }
    if (c->smooth) mesh_set_smooth(m, true);
    m->refcount = 1;
    Object* o = scene_new_object(s, OBJ_MESH, "Obj", v3(0, 0, 0));
    o->mesh = mi;
    if (c->op_v) {
        int oi = scene_alloc_mesh(s);
        mt_build_mesh(&s->meshes[oi], c->op_nv, c->op_v, c->op_nf, c->op_f, 0, NULL);
        s->meshes[oi].refcount = 1;
        Object* op = scene_new_object(s, OBJ_MESH, "Operand", v3(0, 0, 0));
        op->mesh = oi;
    } else if (c->has_ref) {
        Object* r = scene_new_object(s, OBJ_EMPTY, "Ref", v3(0, 0, 0));
        mat4 M;
        memcpy(M.m, c->ref, sizeof M.m);
        object_set_world_matrix(r, M);
    }
    scene_update_world(s);
    return 0;
}

// The case's modifiers ("TYPE:k=v;k=v|TYPE:...") on object 0; references ("REF") are object 1.
static bool mt_add_mods(Scene* s, const char* params) {
    char buf[2048];
    snprintf(buf, sizeof buf, "%s", params);
    for (char* tok = buf; tok && *tok;) {
        char* bar = strchr(tok, '|');
        if (bar) *bar = '\0';
        char* colon = strchr(tok, ':');
        if (!colon) return false;
        *colon = '\0';
        int type = modifier_type_from_id(tok);
        int idx = mods_add(s, 0, type);
        if (idx < 0) return false;
        Modifier* md = &s->mods.items[idx];
        char list[1024];
        snprintf(list, sizeof list, "%s", colon + 1);
        for (char* kv = list; kv && *kv;) {
            char* semi = strchr(kv, ';');
            if (semi) *semi = '\0';
            char* eq = strchr(kv, '=');
            if (eq) {
                *eq = '\0';
                const char* val = strcmp(eq + 1, "REF") == 0 ? "1" : eq + 1;
                if (strcmp(kv, "offset_object") == 0) md->array.use_object = true;
                if (!modifier_set_param(md, kv, val)) {
                    printf("  parâmetro desconhecido %s.%s\n", tok, kv);
                    return false;
                }
            }
            kv = semi ? semi + 1 : NULL;
        }
        tok = bar ? bar + 1 : NULL;
    }
    mods_touch(s);
    return true;
}

static void test_mods_reference(void) {
    printf("modificadores contra o Blender 5.1 (%d casos)\n", (int)(sizeof MOD_REF / sizeof MOD_REF[0]));
    for (size_t i = 0; i < sizeof MOD_REF / sizeof MOD_REF[0]; i++) {
        const ModRefCase* c = &MOD_REF[i];
        Scene s;
        mt_scene(&s, c);
        bool added = mt_add_mods(&s, c->params);
        CHECK(added, "%s: modificadores criados", c->name);
        double t0 = tl_time_seconds();
        scene_evaluate(&s, -1);
        double ms = (tl_time_seconds() - t0) * 1000.0;
        const Mesh* e = object_eval_mesh(&s, &s.objects[0]);
        double vol, area;
        mt_measure(e, &vol, &area);
        bool boolean = strncmp(c->name, "bool_", 5) == 0;
        bool bevel_patch = strncmp(c->name, "bevel_", 6) == 0 && (strstr(c->params, "segments=") != NULL);
        double tol = bevel_patch ? 0.03 : 2e-4;
        double dist = mt_set_distance(e->co, (int)e->vert_count, c->out_pos, c->out_v);
        double vtol = fabs(c->vol) * (bevel_patch ? 5e-3 : 2e-4) + 1e-4, atol = c->area * (bevel_patch ? 5e-3 : 2e-4) + 1e-4;
        bool counts = (int)e->vert_count == c->out_v && (boolean || ((int)e->face_count == c->out_f && (int)e->edge_count == c->out_e));
        CHECK(counts, "%s: %u/%u/%u vértices/arestas/faces (Blender %d/%d/%d)", c->name, e->vert_count, e->edge_count,
              e->face_count, c->out_v, c->out_e, c->out_f);
        CHECK(fabs(vol - c->vol) <= vtol && fabs(area - c->area) <= atol, "%s: volume %.6f área %.6f (Blender %.6f %.6f)",
              c->name, vol, area, c->vol, c->area);
        CHECK(dist <= tol, "%s: posições a %.2g do Blender (tolerância %.2g)", c->name, dist, tol);
        if (g_mods_verbose)
            printf("    %-32s %6u v %6u f  vol %.5f/%.5f  dist %.2g  %.2f ms\n", c->name, e->vert_count, e->face_count, vol,
                   c->vol, dist, ms);
        scene_clear(&s);
    }
}

// The stack data: add, names, move, duplicate, remove, the Armature item, copies for the undo, upkeep of indices
static void test_mods_stack(void) {
    printf("pilha de modificadores (dados)\n");
    Scene s;
    scene_init_empty(&s);
    int a = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    int b = scene_add_primitive(&s, PRIM_CUBE, v3(3, 0, 0));
    int m1 = mods_add(&s, a, MOD_MIRROR), m2 = mods_add(&s, a, MOD_MIRROR), bv = mods_add(&s, b, MOD_BEVEL);
    CHECK(m1 >= 0 && m2 >= 0 && bv >= 0, "adicionar");
    CHECK(strcmp(s.mods.items[m1].name, "Mirror") == 0 && strcmp(s.mods.items[m2].name, "Mirror.001") == 0,
          "nomes únicos no objeto (%s, %s)", s.mods.items[m1].name, s.mods.items[m2].name);
    CHECK(strcmp(s.mods.items[mods_find(&s, b, MOD_BEVEL)].name, "Bevel") == 0, "o nome é por objeto");
    int bo = mods_add(&s, a, MOD_BOOLEAN);
    s.mods.items[bo].boolean.object = b;
    CHECK(mods_count_of(&s, a) == 3 && mods_active(&s, a) == bo, "o novo é o ativo");
    CHECK(mods_move(&s, bo, -1) && s.mods.items[m2].type == MOD_BOOLEAN, "subir");
    CHECK(mods_move_to(&s, m2, true), "para o topo");
    int idx[8];
    int n = mods_of_object(&s, a, idx, 8);
    CHECK(n == 3 && s.mods.items[idx[0]].type == MOD_BOOLEAN, "ordem depois de mover");
    int d = mods_duplicate(&s, idx[0]);
    CHECK(d == idx[0] + 1 && s.mods.items[d].type == MOD_BOOLEAN && strcmp(s.mods.items[d].name, "Boolean.001") == 0,
          "duplicar fica logo depois");
    // Armature: a stack item that keeps its settings in the object
    Object* o = &s.objects[a];
    o->deform_modifier = true;
    mods_sync(&s);
    CHECK(mods_find(&s, a, MOD_ARMATURE) >= 0, "Armature antigo vira item da pilha");
    CHECK(mods_add(&s, a, MOD_ARMATURE) < 0, "um Armature só");
    mods_remove(&s, mods_find(&s, a, MOD_ARMATURE));
    CHECK(!s.objects[a].deform_modifier, "remover o item tira o modificador do objeto");
    // copies (undo) and object upkeep
    ModStack copy;
    CHECK(modstack_copy(&copy, &s.mods) && copy.count == s.mods.count, "cópia do desfazer");
    modstack_free(&copy);
    scene_select_only(&s, b);
    int freed[4];
    scene_delete_selected(&s, freed, 4);
    bool refs_cleared = true;
    for (int i = 0; i < s.mods.count; i++)
        if (s.mods.items[i].type == MOD_BOOLEAN) refs_cleared &= s.mods.items[i].boolean.object == -1;
    CHECK(mods_count_of(&s, 0) == 4 && mods_find(&s, 0, MOD_BEVEL) < 0 && refs_cleared,
          "apagar o objeto: tira a pilha dele e as referências a ele");
    int c2 = scene_add_primitive(&s, PRIM_CUBE, v3(0, 3, 0));
    s.mods.items[mods_find(&s, 0, MOD_BOOLEAN)].boolean.object = c2;
    scene_select_all(&s);
    scene_duplicate_selected(&s);
    int dup_bool = -1;
    for (int i = 0; i < s.mods.count; i++)
        if (s.mods.items[i].object == 2 && s.mods.items[i].type == MOD_BOOLEAN) dup_bool = i;
    for (int i = 0; i < s.mods.count; i++)
        if (s.mods.items[i].object == 2 && s.mods.items[i].type == MOD_BOOLEAN && s.mods.items[i].boolean.object >= 0) dup_bool = i;
    CHECK(dup_bool >= 0 && s.mods.items[dup_bool].boolean.object == 3, "duplicar o alvo com o cortador: a cópia corta com a cópia");
    // params by name round trip
    Modifier md;
    modifier_defaults(&md, MOD_ARRAY);
    md.array.count = 7;
    md.array.relative = v3(0.5f, 1, 2);
    md.array.fit = ARRAY_FIT_LENGTH;
    char txt[1024];
    modifier_params(&md, txt, sizeof txt);
    Modifier back;
    modifier_defaults(&back, MOD_ARRAY);
    CHECK(modifier_set_params(&back, txt) && memcmp(&back.array, &md.array, sizeof md.array) == 0,
          "parâmetros por nome ida e volta (%s)", txt);
    for (int t = 0; t < MOD_TYPE_COUNT; t++) {
        Modifier x, y;
        modifier_defaults(&x, t);
        modifier_defaults(&y, t);
        modifier_params(&x, txt, sizeof txt);
        memset((char*)&y + offsetof(Modifier, mirror), 0x5a, sizeof y - offsetof(Modifier, mirror));
        modifier_defaults(&y, t);
        CHECK(modifier_set_params(&y, txt), "tipo %d: os nomes que escreve ele lê", t);
    }
    scene_clear(&s);
}

// The cache: moving the object evaluates nothing; a parameter, the mesh or the operand evaluates again
static void test_mods_cache(void) {
    printf("pilha de modificadores (cache)\n");
    Scene s;
    scene_init_empty(&s);
    int a = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    int mi = mods_add(&s, a, MOD_MIRROR);
    s.mods.items[mi].mirror.axis = 1;
    s.objects[a].loc = v3(0, 0, 0);
    Mesh* m = &s.meshes[s.objects[a].mesh];
    for (uint32_t v = 0; v < m->vert_count; v++) m->co[v].x += 1.5f;
    mesh_update_positions(m);
    scene_evaluate(&s, -1);
    CHECK(object_eval_mesh(&s, &s.objects[a])->vert_count == 16, "Mirror avaliado");
    uint32_t serial = m->deform_serial;
    s.objects[a].loc = v3(5, 2, 1);
    scene_evaluate(&s, -1);
    CHECK(m->deform_serial == serial, "mover o objeto não reavalia");
    s.mods.items[mi].mirror.axis = 3;
    scene_evaluate(&s, -1);
    CHECK(m->deform_serial != serial && object_eval_mesh(&s, &s.objects[a])->vert_count == 32, "mudar o eixo reavalia");
    serial = m->deform_serial;
    scene_evaluate(&s, -1);
    CHECK(m->deform_serial == serial, "sem mudança: nada");
    s.mods.items[mi].flags &= ~(uint32_t)MODF_VIEWPORT;
    scene_evaluate(&s, -1);
    CHECK(object_eval_mesh(&s, &s.objects[a]) == m, "desligado na viewport: a malha original");
    s.mods.items[mi].flags |= MODF_VIEWPORT;
    scene_evaluate(&s, a); // Edit Mode: Mirror is on in Edit Mode by default
    CHECK(object_eval_mesh(&s, &s.objects[a])->vert_count == 32, "no Modo Edição o Mirror aparece");
    s.mods.items[mi].flags &= ~(uint32_t)MODF_EDITMODE;
    scene_evaluate(&s, a);
    CHECK(object_eval_mesh(&s, &s.objects[a]) == m, "sem Edit Mode: a malha editada");
    // render levels
    int ss = mods_add(&s, a, MOD_SUBSURF);
    scene_evaluate(&s, -1);
    Mesh* r = mods_eval_render(&s, a);
    CHECK(r && r->face_count == 4 * object_eval_mesh(&s, &s.objects[a])->face_count, "render com os níveis do render (%u)",
          r ? r->face_count : 0);
    mods_mesh_delete(r);
    (void)ss;
    // per stage: changing the third modifier evaluates only it
    {
        Scene t;
        scene_init_empty(&t);
        int o2 = scene_add_primitive(&t, PRIM_CUBE, v3(0, 0, 0));
        Mesh* mm = &t.meshes[t.objects[o2].mesh];
        for (uint32_t v = 0; v < mm->vert_count; v++) mm->co[v].x += 1.5f;
        mesh_update_positions(mm);
        mods_add(&t, o2, MOD_MIRROR);
        mods_add(&t, o2, MOD_BEVEL);
        int sub = mods_add(&t, o2, MOD_SUBSURF);
        scene_evaluate(&t, -1);
        CHECK(mods_last_ran(&t, o2) == 3, "primeira avaliação: as 3 etapas");
        t.mods.items[sub].subsurf.levels = 2;
        scene_evaluate(&t, -1);
        CHECK(mods_last_ran(&t, o2) == 1 && object_eval_mesh(&t, &t.objects[o2])->face_count == 192 * 4,
              "mudar o 3º reavalia só ele (%d etapas, %u faces)", mods_last_ran(&t, o2),
              object_eval_mesh(&t, &t.objects[o2])->face_count);
        int bev = mods_find(&t, o2, MOD_BEVEL);
        t.mods.items[bev].bevel.width = 0.2f;
        scene_evaluate(&t, -1);
        CHECK(mods_last_ran(&t, o2) == 2, "mudar o 2º reavalia o 2º e o 3º (%d)", mods_last_ran(&t, o2));
        scene_clear(&t);
    }
    // apply
    char err[128];
    int before = mods_count_of(&s, a);
    CHECK(mods_apply(&s, mods_find(&s, a, MOD_MIRROR), err, sizeof err) && mods_count_of(&s, a) == before - 1 &&
              s.meshes[s.objects[a].mesh].vert_count == 32,
          "aplicar o Mirror: a malha fica com o resultado (%u)", s.meshes[s.objects[a].mesh].vert_count);
    scene_clear(&s);
}

// .tlend v30: the stacks (order, flags, names, settings, references), cutters' display, creases and bevel weights
static void test_mods_file(void) {
    printf("pilha de modificadores (.tlend v30)\n");
    Scene s;
    scene_init_empty(&s);
    int a = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    int c = scene_add_primitive(&s, PRIM_CUBE, v3(1, 1, 1));
    s.objects[c].display_type = DISPLAY_WIRE;
    s.objects[c].hide_render = true;
    int m1 = mods_add(&s, a, MOD_MIRROR);
    s.mods.items[m1].mirror.axis = 5;
    s.mods.items[m1].mirror.object = c;
    s.mods.items[m1].flags &= ~(uint32_t)MODF_RENDER;
    int b = mods_add(&s, a, MOD_BOOLEAN);
    s.mods.items[b].boolean.object = c;
    s.mods.items[b].boolean.op = BOOL_UNION;
    int sub = mods_add(&s, a, MOD_SUBSURF);
    s.mods.items[sub].subsurf.levels = 3;
    mods_rename(&s, sub, "Minha subdivisão");
    Mesh* m = &s.meshes[s.objects[a].mesh];
    mesh_set_edge_crease(m, 0, 0.75f);
    mesh_set_edge_bweight(m, 3, 0.5f);
    const char* path = "test_mods_v30.tlend";
    char err[256] = "";
    View3D v;
    view3d_init(&v);
    CHECK(scene_save_file(&s, &v, path, err, sizeof err), "salvar: %s", err);
    Scene t;
    scene_init_empty(&t);
    CHECK(scene_load_file(&t, &v, path, err, sizeof err), "abrir: %s", err);
    bool same = t.mods.count == s.mods.count;
    for (int i = 0; same && i < s.mods.count; i++) {
        Modifier x = s.mods.items[i], y = t.mods.items[i];
        same = x.object == y.object && x.type == y.type && x.flags == y.flags && strcmp(x.name, y.name) == 0 &&
               memcmp((char*)&x + offsetof(Modifier, mirror), (char*)&y + offsetof(Modifier, mirror),
                      sizeof x - offsetof(Modifier, mirror)) == 0;
    }
    CHECK(same, "a pilha volta igual (%d modificadores)", t.mods.count);
    CHECK(t.objects[c].display_type == DISPLAY_WIRE && t.objects[c].hide_render, "o cortador volta em aramado e fora do render");
    const Mesh* tm = &t.meshes[t.objects[a].mesh];
    CHECK(fabsf(mesh_edge_crease(tm, 0) - 0.75f) < 1e-6f && fabsf(mesh_edge_bweight(tm, 3) - 0.5f) < 1e-6f, "vinco e peso do bevel");
    scene_evaluate(&t, -1);
    scene_evaluate(&s, -1);
    CHECK(object_eval_mesh(&t, &t.objects[a])->vert_count == object_eval_mesh(&s, &s.objects[a])->vert_count,
          "a malha avaliada depois de abrir é a mesma");
    scene_clear(&s);
    scene_clear(&t);
    remove(path);
}

// .blend: each modifier tools/mod_blend_ref.py set up, read back with the settings Blender's RNA reports
static void test_mods_blend_file(const char* blend, const char* txt) {
    Scene s;
    scene_init_empty(&s);
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    opt.append = false;
    BlendImport imp;
    char err[256] = "";
    bool ok = blend_import_file(&s, blend, &opt, &imp, err, sizeof err);
    CHECK(ok, "%s: importar (%s)", blend, err);
    FILE* f = fopen(txt, "r");
    CHECK(f != NULL, "%s: referência", txt);
    if (!ok || !f) {
        if (f) fclose(f);
        if (ok) blend_import_free(&imp);
        scene_clear(&s);
        return;
    }
    int ref = -1;
    for (int i = 0; i < s.object_count; i++)
        if (strcmp(s.objects[i].name, "Ref") == 0) ref = i;
    char line[512], obj[128] = "";
    Modifier want;
    bool have = false;
    int cases = 0, good = 0;
    for (;;) {
        bool eof = !fgets(line, sizeof line, f);
        line[strcspn(line, "\r\n")] = '\0';
        if ((eof || strncmp(line, "OBJ ", 4) == 0) && have) { // compare the finished one
            int oi = -1;
            for (int i = 0; i < s.object_count; i++)
                if (strcmp(s.objects[i].name, obj) == 0) oi = i;
            int mi = oi >= 0 ? mods_find(&s, oi, want.type) : -1;
            bool same = mi >= 0;
            if (same) {
                Modifier* got = &s.mods.items[mi];
                uint32_t mask = MODF_VIEWPORT | MODF_RENDER | MODF_EDITMODE;
                same = (got->flags & mask) == (want.flags & mask) &&
                       memcmp((char*)got + offsetof(Modifier, mirror), (char*)&want + offsetof(Modifier, mirror),
                              sizeof want - offsetof(Modifier, mirror)) == 0;
                if (!same && g_mods_verbose) {
                    char a[1024], b[1024];
                    modifier_params(got, a, sizeof a);
                    modifier_params(&want, b, sizeof b);
                    printf("    %s:\n      lido     %s (0x%x)\n      Blender  %s (0x%x)\n", obj, a, got->flags & mask, b, want.flags & mask);
                }
            }
            CHECK(same, "%s: %s como no Blender", blend, obj);
            cases++;
            good += same;
            have = false;
        }
        if (eof) break;
        if (strncmp(line, "OBJ ", 4) == 0) snprintf(obj, sizeof obj, "%s", line + 4);
        else if (strncmp(line, "MOD ", 4) == 0) {
            char type[64], name[64];
            int vp = 1, rd = 1, ed = 1;
            sscanf(line + 4, "%63s %63s %d %d %d", type, name, &vp, &rd, &ed);
            modifier_defaults(&want, modifier_type_from_id(type));
            want.flags = (vp ? MODF_VIEWPORT : 0) | (rd ? MODF_RENDER : 0) | (ed ? MODF_EDITMODE : 0);
            have = true;
        } else if (strncmp(line, "P ", 2) == 0 && have) {
            char* eq = strchr(line + 2, '=');
            if (!eq) continue;
            *eq = '\0';
            const char* k = line + 2;
            const char* v = eq + 1;
            if (strcmp(k, "width_pct") == 0 && want.bevel.offset_type != BEVEL_PERCENT) continue;
            char num[16];
            if (strcmp(v, "REF") == 0) snprintf(num, sizeof num, "%d", ref), v = num;
            else if (strcmp(v, "NONE") == 0 && (strstr(k, "object") || strstr(k, "_cap") || strcmp(k, "curve") == 0))
                v = "-1"; // no object
            if (strcmp(k, "use_object_offset") == 0 && want.type == MOD_ARRAY) {
                want.array.use_object = atoi(v) != 0;
                continue;
            }
            modifier_set_param(&want, k, v); // names Tlender doesn't read are skipped
        }
    }
    fclose(f);
    printf("    %s: %d de %d modificadores iguais\n", blend, good, cases);
    blend_import_free(&imp);
    scene_clear(&s);
}

// Blender's file read, written for every export target (into dir, or the current folder) and read back: the same
// stacks, in the same order
static void test_mods_blend_roundtrip(const char* dir) {
    Scene s;
    scene_init_empty(&s);
    BlendImportOptions io;
    blend_import_options_default(&io);
    io.append = false;
    BlendImport imp;
    char err[256] = "";
    bool ok = blend_import_file(&s, TLENDER_SOURCE_DIR "/tests/data/blend/mods/v510.blend", &io, &imp, err, sizeof err);
    CHECK(ok, "ida e volta: importar (%s)", err);
    if (!ok) {
        scene_clear(&s);
        return;
    }
    blend_import_free(&imp);
    for (int t = 0; t < blend_export_target_count(); t++) {
        const BlendTarget* tg = blend_export_target(t);
        char path[512];
        snprintf(path, sizeof path, "%s%smods_%d.blend", dir ? dir : "", dir ? "/" : "", tg->version);
        BlendExportOptions eo;
        blend_export_options_default(&eo);
        eo.target_version = tg->version;
        BlendExportReport rep;
        ok = blend_export_file(&s, path, &eo, &rep, err, sizeof err);
        CHECK(ok, "%s: exportar (%s)", tg->label, err);
        if (!ok) continue;
        Scene b;
        scene_init_empty(&b);
        ok = blend_import_file(&b, path, &io, &imp, err, sizeof err);
        CHECK(ok, "%s: importar de volta (%s)", tg->label, err);
        if (!ok) {
            scene_clear(&b);
            continue;
        }
        int same = 0, total = 0;
        for (int i = 0; i < s.mods.count; i++) {
            const Modifier* a = &s.mods.items[i];
            int ob = -1;
            for (int j = 0; j < b.object_count; j++)
                if (strcmp(b.objects[j].name, s.objects[a->object].name) == 0) ob = j;
            int mi = ob >= 0 ? mods_find(&b, ob, a->type) : -1;
            total++;
            if (mi < 0) continue;
            Modifier x = b.mods.items[mi];
            x.object = a->object;
            // the objects keep their order, so the references their indices: checked by name too
            int refs[4], arefs[4];
            int n = modifier_refs(&x, refs), na = modifier_refs(a, arefs);
            bool refs_ok = n == na;
            for (int r = 0; r < n && refs_ok; r++)
                refs_ok = strcmp(s.objects[arefs[r]].name, b.objects[refs[r]].name) == 0;
            bool eq = refs_ok && memcmp(&x, a, sizeof x) == 0;
            if (!eq && g_mods_verbose) {
                char p1[1024], p2[1024];
                modifier_params(a, p1, sizeof p1);
                modifier_params(&x, p2, sizeof p2);
                printf("    %s %s:\n      antes  %s (0x%x)\n      depois %s (0x%x)\n", tg->label, s.objects[a->object].name, p1, a->flags, p2, x.flags);
            }
            same += eq;
        }
        CHECK(same == total && b.mods.count == s.mods.count, "%s: %d de %d modificadores iguais depois de exportar (%d/%d na pilha)", tg->label,
              same, total, b.mods.count, s.mods.count);
        blend_import_free(&imp);
        scene_clear(&b);
    }
    scene_clear(&s);
}

static void test_mods_blend(void) {
    printf("pilha de modificadores (.blend)\n");
    test_mods_blend_file(TLENDER_SOURCE_DIR "/tests/data/blend/mods/v400.blend", TLENDER_SOURCE_DIR "/tests/data/blend/mods/v400.txt");
    test_mods_blend_file(TLENDER_SOURCE_DIR "/tests/data/blend/mods/v510.blend", TLENDER_SOURCE_DIR "/tests/data/blend/mods/v510.txt");
    test_mods_blend_roundtrip(NULL);
}

// Exporters: Apply Modifiers (on by default) writes the evaluated stack; off, the mesh itself
static void test_mods_export(void) {
    printf("pilha de modificadores (exportadores)\n");
    Scene s;
    scene_init_empty(&s);
    int a = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[a].mesh];
    for (uint32_t v = 0; v < m->vert_count; v++) m->co[v].x += 1.5f;
    mesh_update_positions(m);
    mods_add(&s, a, MOD_MIRROR);
    scene_evaluate(&s, -1);
    const char* path = "test_mods_export.obj";
    for (int on = 1; on >= 0; on--) {
        IoExportOptions opt;
        io_format_defaults(io_format(IO_FMT_OBJ), NULL, &opt);
        opt.apply_modifiers = on != 0;
        opt.apply_deform = false;
        opt.materials = false;
        IoReport rep;
        memset(&rep, 0, sizeof rep);
        char err[256] = "";
        bool ok = obj_export_file(&s, path, &opt, &rep, err, sizeof err);
        Scene t;
        scene_init_empty(&t);
        IoImportOptions iopt;
        io_format_defaults(io_format(IO_FMT_OBJ), &iopt, NULL);
        IoReport r2;
        memset(&r2, 0, sizeof r2);
        ok = ok && obj_import_file(&t, path, &iopt, &r2, err, sizeof err);
        uint32_t nv = 0;
        for (int i = 0; i < t.object_count; i++)
            if (t.objects[i].mesh >= 0) nv += t.meshes[t.objects[i].mesh].vert_count;
        CHECK(ok && nv == (on ? 16u : 8u), "OBJ com Aplicar modificadores %s: %u vértices (%s)", on ? "ligado" : "desligado", nv, err);
        scene_clear(&t);
    }
    remove(path);
    remove("test_mods_export.mtl");
    scene_clear(&s);
}

// A concave face (an L starting at its reflex corner: the fan would cover part of it twice and leave a notch) is drawn
// and rendered by ear clipping: positive triangles whose areas add up to the face's
static void test_mods_concave_faces(void) {
    printf("faces côncavas (triangulação)\n");
    static Mesh m;
    mesh_reset(&m);
    vec3 p[6] = { { 1, 1, 0 }, { 1, 2, 0 }, { 0, 2, 0 }, { 0, 0, 0 }, { 2, 0, 0 }, { 2, 1, 0 } };
    for (int i = 0; i < 6; i++) mesh_add_vert(&m, p[i]);
    uint32_t f[6] = { 0, 1, 2, 3, 4, 5 };
    mesh_add_face(&m, f, 6);
    mesh_rebuild(&m);
    CHECK(m.tri_count == 4, "4 triângulos (%u)", m.tri_count);
    float area = 0;
    bool positive = true;
    for (uint32_t t = 0; t < m.tri_count; t++) {
        const float* a = m.rverts[m.rindices[3 * t]].pos;
        const float* b = m.rverts[m.rindices[3 * t + 1]].pos;
        const float* c = m.rverts[m.rindices[3 * t + 2]].pos;
        float z = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
        positive = positive && z > 0;
        area += 0.5f * z;
    }
    CHECK(positive && fabsf(area - 3.0f) < 1e-5f, "triângulos positivos com a área da face (%g)", area);
}

static void test_modifiers_all(void) {
    test_mods_concave_faces();
    g_mods_verbose = getenv("TLENDER_MODS_VERBOSE") != NULL;
    test_mods_export();
    test_mods_blend();
    test_mods_stack();
    test_mods_cache();
    test_mods_file();
    test_mods_reference();
}

static int test_modifiers_debug(const char* name);
static int test_modifiers_bench(void);
static int test_modifiers_main(int argc, char** argv) {
    if (argc > 2 && strcmp(argv[1], "mods-debug") == 0) return test_modifiers_debug(argv[2]);
    if (argc > 1 && strcmp(argv[1], "mods-bench") == 0) return test_modifiers_bench();
    if (argc > 2 && strcmp(argv[1], "mods-blend-export") == 0) { // the files for tools/mod_blend_ref.py --check
        test_mods_blend_roundtrip(argv[2]);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    test_modifiers_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

// Debug: the worst vertex of a case ("mods-debug <case>")
static int test_modifiers_debug(const char* name) {
    for (size_t i = 0; i < sizeof MOD_REF / sizeof MOD_REF[0]; i++) {
        const ModRefCase* c = &MOD_REF[i];
        if (strcmp(c->name, name) != 0) continue;
        Scene s;
        mt_scene(&s, c);
        mt_add_mods(&s, c->params);
        scene_evaluate(&s, -1);
        const Mesh* e = object_eval_mesh(&s, &s.objects[0]);
        printf("%s: %u vértices, %u faces (Blender %d, %d)\n", name, e->vert_count, e->face_count, c->out_v, c->out_f);
        if (getenv("TLENDER_MODS_FACES"))
            for (uint32_t f = 0; f < e->face_count; f++) {
                printf("   f%u:", f);
                for (uint32_t l = e->face_start[f]; l < e->face_start[f] + e->face_size[f]; l++)
                    printf(" (%.2f %.2f %.2f)", e->co[e->loops[l]].x, e->co[e->loops[l]].y, e->co[e->loops[l]].z);
                printf("\n");
            }
        for (int dir = 0; dir < 2; dir++) {
            double worst = -1;
            int wi = -1, wj = -1;
            int n1 = dir ? c->out_v : (int)e->vert_count, n2 = dir ? (int)e->vert_count : c->out_v;
            for (int a = 0; a < n1; a++) {
                vec3 p = dir ? v3(c->out_pos[3 * a], c->out_pos[3 * a + 1], c->out_pos[3 * a + 2]) : e->co[a];
                double best = 1e30;
                int bj = -1;
                for (int b = 0; b < n2; b++) {
                    vec3 q = dir ? e->co[b] : v3(c->out_pos[3 * b], c->out_pos[3 * b + 1], c->out_pos[3 * b + 2]);
                    double d = (p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y) + (p.z - q.z) * (p.z - q.z);
                    if (d < best) best = d, bj = b;
                }
                if (best > worst) worst = best, wi = a, wj = bj;
            }
            if (wi < 0) continue;
            vec3 p = dir ? v3(c->out_pos[3 * wi], c->out_pos[3 * wi + 1], c->out_pos[3 * wi + 2]) : e->co[wi];
            printf("  %s %d (%.5f %.5f %.5f): o mais perto a %.5f\n", dir ? "Blender" : "Tlender", wi, p.x, p.y, p.z, sqrt(worst));
            (void)wj;
        }
        scene_clear(&s);
        return 0;
    }
    return 1;
}

// --- Benchmarks ("mods-bench") ----------------------------------------------------------------------------------------

static double mt_time_eval(Scene* s, int object, int runs) {
    double best = 1e30;
    for (int r = 0; r < runs; r++) {
        mods_touch(s);
        Mesh* m = &s->meshes[s->objects[object].mesh];
        if (m->mod_cache) {
            mod_cache_free(m->mod_cache);
            m->mod_cache = NULL;
        }
        double t0 = tl_time_seconds();
        scene_evaluate(s, -1);
        double ms = (tl_time_seconds() - t0) * 1000.0;
        if (ms < best) best = ms;
    }
    return best;
}

static int mt_bench_case(const char* label, int segs, int rings, int type, const char* params, int op_segs, int op_rings,
                         vec3 op_scale, vec3 op_loc) {
    Scene s;
    scene_init_empty(&s);
    int a = scene_add_uv_sphere(&s, segs, rings, 1.0f, v3(0, 0, 0));
    int b = -1;
    if (op_segs) {
        b = scene_add_uv_sphere(&s, op_segs, op_rings, 1.0f, op_loc);
        s.objects[b].scale = op_scale;
        s.objects[b].visible = false;
        s.objects[b].hide = true;
    }
    scene_update_world(&s);
    int mi = mods_add(&s, a, type);
    Modifier* md = &s.mods.items[mi];
    modifier_set_params(md, params);
    if (type == MOD_BOOLEAN) md->boolean.object = b;
    const Mesh* in = &s.meshes[s.objects[a].mesh];
    uint32_t tris = in->tri_count;
    double ms = mt_time_eval(&s, a, 3);
    const Mesh* e = object_eval_mesh(&s, &s.objects[a]);
    printf("  %-34s entrada %8u tri  saída %8u tri  %9.1f ms\n", label, tris, e->tri_count, ms);
    // moving the object or an unrelated one evaluates nothing
    uint32_t serial = s.meshes[s.objects[a].mesh].deform_serial;
    s.objects[a].loc.x += 1.0f;
    double t0 = tl_time_seconds();
    scene_evaluate(&s, -1);
    double moved = (tl_time_seconds() - t0) * 1000.0;
    printf("  %-34s mover o objeto: %.3f ms (%s)\n", "", moved,
           s.meshes[s.objects[a].mesh].deform_serial == serial ? "nada reavaliado" : "REAVALIOU");
    scene_clear(&s);
    return 0;
}

static int test_modifiers_bench(void) {
    printf("modificadores: desempenho (melhor de 3; %d threads)\n", tl_pool_threads());
    mt_bench_case("Subdivision nível 2 (50 k faces)", 250, 200, MOD_SUBSURF, "levels=2", 0, 0, v3(0, 0, 0), v3(0, 0, 0));
    mt_bench_case("Subdivision nível 1 (500 k faces)", 1000, 500, MOD_SUBSURF, "levels=1", 0, 0, v3(0, 0, 0), v3(0, 0, 0));
    mt_bench_case("Mirror X (1 M tri)", 1000, 500, MOD_MIRROR, "use_axis=1,0,0", 0, 0, v3(0, 0, 0), v3(0, 0, 0));
    mt_bench_case("Array 3 (1 M tri)", 1000, 500, MOD_ARRAY, "count=3", 0, 0, v3(0, 0, 0), v3(0, 0, 0));
    mt_bench_case("Solidify (1 M tri)", 1000, 500, MOD_SOLIDIFY, "thickness=0.02", 0, 0, v3(0, 0, 0), v3(0, 0, 0));
    mt_bench_case("Bevel ângulo 30 (1 M tri)", 1000, 500, MOD_BEVEL, "limit_method=NONE;width=0.0005", 0, 0, v3(0, 0, 0), v3(0, 0, 0));
    mt_bench_case("Triangulate (1 M tri)", 1000, 500, MOD_TRIANGULATE, "", 0, 0, v3(0, 0, 0), v3(0, 0, 0));
    mt_bench_case("Weld (1 M tri)", 1000, 500, MOD_WELD, "", 0, 0, v3(0, 0, 0), v3(0, 0, 0));
    mt_bench_case("Boolean 100 k x 100 k faces", 400, 250, MOD_BOOLEAN, "operation=DIFFERENCE", 400, 250, v3(1, 1, 1),
                  v3(0.7f, 0.3f, 0.2f));
    mt_bench_case("Boolean 1 M tri - cortador pequeno", 1000, 500, MOD_BOOLEAN, "operation=DIFFERENCE", 32, 16,
                  v3(0.3f, 0.3f, 0.3f), v3(0.9f, 0.1f, 0.2f));
    mt_bench_case("Boolean Fast 1 M tri - cortador", 1000, 500, MOD_BOOLEAN, "operation=DIFFERENCE;solver=FLOAT", 32, 16,
                  v3(0.3f, 0.3f, 0.3f), v3(0.9f, 0.1f, 0.2f));
    return 0;
}

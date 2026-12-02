// The Maya mode's data items (plan Part 13, block F2-11 part B): MI31 rotate and scale pivots apart from the origin and
// MI29 construction history. Included by test_core.c (mode "history").
#include "object_ops.h"
#include "object_pivot.h"

static vec3* hi_world(const Scene* s, int obj, uint32_t* count) {
    const Object* o = &s->objects[obj];
    const Mesh* m = &s->meshes[o->mesh];
    mat4 w = object_matrix(o);
    vec3* out = malloc((m->vert_count + 1) * sizeof *out);
    for (uint32_t v = 0; v < m->vert_count; v++) out[v] = mat4_mul_point(w, m->co[v]);
    *count = m->vert_count;
    return out;
}

static float hi_max_diff(const vec3* a, const vec3* b, uint32_t n) {
    float d = 0.0f;
    for (uint32_t i = 0; i < n; i++) d = fmaxf(d, v3_len(v3_sub(a[i], b[i])));
    return d;
}

static float hi_mat_diff(mat4 a, mat4 b) {
    float d = 0.0f;
    for (int i = 0; i < 16; i++) d = fmaxf(d, fabsf(a.m[i] - b.m[i]));
    return d;
}

// A cube whose geometry sits off its origin (so the center of the geometry is not the origin), turned and scaled.
static int hi_pivot_scene(Scene* s) {
    scene_init_empty(s);
    int cube = scene_add_primitive(s, PRIM_CUBE, v3(1, 2, 3));
    Mesh* m = &s->meshes[s->objects[cube].mesh];
    for (uint32_t v = 0; v < m->vert_count; v++) m->co[v] = v3_add(m->co[v], v3(2.0f, 0.5f, -1.0f));
    mesh_rebuild(m);
    s->objects[cube].rot = v3(0.3f, -0.2f, 0.6f);
    s->objects[cube].scale = v3(1.5f, 0.75f, 2.0f);
    scene_update_world(s);
    scene_select_only(s, cube);
    return cube;
}

// One transform of the selection through xform.c (the code the G / R / S modal and the manipulator run).
static void hi_transform(Scene* s, int pivot, ModalMode mode, vec3 axis, float value) {
    static View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 30, 1280, 720, 1, 1);
    view3d_update(&v);
    s->pivot_point = pivot;
    XformCtx c = { s, MODE_OBJECT, -1, SELECT_VERTEX, &v, 0, 0 };
    Xform x;
    memset(&x, 0, sizeof x);
    if (!xform_begin(&x, &c, mode)) {
        CHECK(false, "a transformação começa");
        return;
    }
    view3d_modal_begin(&v, mode, x.center, 0, 0);
    v.xf_delta = v3(0, 0, 0);
    v.xf_rot = mat4_identity();
    v.xf_factor = 1.0f;
    v.xf_scale = v3(1, 1, 1);
    v.xf_axes = false;
    if (mode == MODAL_ROTATE) v.xf_rot = mat4_rot_axis(axis, value);
    else if (mode == MODAL_SCALE) v.xf_factor = value, v.xf_scale = v3(value, value, value);
    else v.xf_delta = v3_scale(axis, value);
    xform_apply(&x, &c, &v);
    view3d_modal_finish(&v);
    xform_free(&x);
}

static void test_pivot_matrix(void) {
    printf("MI31: sem pivô a matriz é a de sempre (bit a bit); com pivô, a fórmula do Maya\n");
    static Scene s;
    int cube = hi_pivot_scene(&s);
    Object* o = &s.objects[cube];
    mat4 trs = mat4_trs(o->loc, o->rot, o->scale), local = object_local_matrix(o);
    CHECK(!object_has_pivots(o) && memcmp(&trs, &local, sizeof trs) == 0, "objeto sem pivô: object_local_matrix == mat4_trs bit a bit");
    // a pivot at p, rotation R about it: a point q goes to p + R (q - p) (no scale, no translations)
    Object t = *o;
    t.scale = v3(1, 1, 1);
    t.rot_pivot = v3(0.5f, -1.0f, 2.0f);
    vec3 q = v3(3.0f, 1.0f, -2.0f);
    vec3 got = v3_sub(mat4_mul_point(object_local_matrix(&t), q), t.loc);
    vec3 want = v3_add(t.rot_pivot, mat4_mul_dir(mat4_euler_xyz(t.rot), v3_sub(q, t.rot_pivot)));
    CHECK(v3_len(v3_sub(got, want)) < 1e-5f, "girar em torno do pivô de rotação (erro %.2e)", v3_len(v3_sub(got, want)));
    scene_clear(&s);
}

static void test_pivot_center(void) {
    printf("MI31: Centralizar pivô (Center Pivot do Maya): o pivô vai ao centro da geometria; origem e malha ficam\n");
    static Scene s;
    int cube = hi_pivot_scene(&s);
    Object was = s.objects[cube];
    uint32_t n;
    vec3* before = hi_world(&s, cube, &n);
    const Mesh* m = &s.meshes[was.mesh];
    vec3 c = mat4_mul_point(object_matrix(&was), v3_scale(v3_add(m->bmin, m->bmax), 0.5f));
    int skipped = -1, done = object_center_pivot(&s, &skipped);
    Object* o = &s.objects[cube];
    vec3* after = hi_world(&s, cube, &n);
    CHECK(done == 1 && skipped == 0, "um objeto mudou (%d, %d sem geometria)", done, skipped);
    CHECK(memcmp(&o->loc, &was.loc, sizeof was.loc) == 0 && memcmp(&o->rot, &was.rot, sizeof was.rot) == 0 &&
              memcmp(&o->scale, &was.scale, sizeof was.scale) == 0,
          "translate, rotate e scale não mudam (como no Maya)");
    CHECK(hi_max_diff(before, after, n) < 1e-5f, "a malha não sai do lugar (%.2e)", hi_max_diff(before, after, n));
    vec3 pr = object_pivot_world(o, OBJ_PIVOT_ROTATE), ps = object_pivot_world(o, OBJ_PIVOT_SCALE);
    CHECK(v3_len(v3_sub(pr, c)) < 1e-5f && v3_len(v3_sub(ps, c)) < 1e-5f, "pivôs de rotação e de escala no centro da caixa (%.2e, %.2e)",
          v3_len(v3_sub(pr, c)), v3_len(v3_sub(ps, c)));
    CHECK(v3_len(v3_sub(object_world_pos(o), c)) > 1.0f, "a origem continua longe do centro (o pivô é separado)");
    free(before);
    free(after);
    // an empty has no geometry: skipped
    int e = scene_add_empty(&s, v3(0, 0, 0));
    scene_select_only(&s, e);
    done = object_center_pivot(&s, &skipped);
    CHECK(done == 0 && skipped == 1, "vazio: sem geometria, não muda");
    scene_clear(&s);
}

static void test_pivot_rotate_scale(void) {
    printf("MI31: girar e escalar em torno do pivô sem mover a origem\n");
    static Scene s;
    int cube = hi_pivot_scene(&s);
    object_center_pivot(&s, NULL);
    Object* o = &s.objects[cube];
    vec3 loc0 = o->loc, pivot = object_pivot_world(o, OBJ_PIVOT_ROTATE);
    uint32_t n;
    vec3* before = hi_world(&s, cube, &n);
    vec3 axis = v3(0, 0, 1);
    float ang = TL_DEG2RAD(90.0f);
    hi_transform(&s, PIVOT_MEDIAN, MODAL_ROTATE, axis, ang);
    vec3* after = hi_world(&s, cube, &n);
    float worst = 0.0f;
    mat4 r = mat4_rot_axis(axis, ang);
    for (uint32_t i = 0; i < n; i++) {
        vec3 want = v3_add(pivot, mat4_mul_dir(r, v3_sub(before[i], pivot)));
        worst = fmaxf(worst, v3_len(v3_sub(after[i], want)));
    }
    CHECK(worst < 1e-4f, "R 90 em Z: cada vértice girou em torno do pivô (erro %.2e)", worst);
    CHECK(v3_len(v3_sub(o->loc, loc0)) < 1e-5f, "a origem (translate) não se moveu (%.2e)", v3_len(v3_sub(o->loc, loc0)));
    CHECK(v3_len(v3_sub(object_pivot_world(o, OBJ_PIVOT_ROTATE), pivot)) < 1e-5f, "o pivô fica onde estava");
    free(before);
    free(after);
    // scale 2 about the scale pivot
    before = hi_world(&s, cube, &n);
    vec3 sp = object_pivot_world(o, OBJ_PIVOT_SCALE);
    loc0 = o->loc;
    hi_transform(&s, PIVOT_MEDIAN, MODAL_SCALE, v3(0, 0, 0), 2.0f);
    after = hi_world(&s, cube, &n);
    worst = 0.0f;
    for (uint32_t i = 0; i < n; i++) worst = fmaxf(worst, v3_len(v3_sub(after[i], v3_add(sp, v3_scale(v3_sub(before[i], sp), 2.0f)))));
    CHECK(worst < 1e-4f, "S 2: cada vértice escalou a partir do pivô de escala (erro %.2e)", worst);
    CHECK(v3_len(v3_sub(o->loc, loc0)) < 1e-5f, "a origem não se moveu (%.2e)", v3_len(v3_sub(o->loc, loc0)));
    free(before);
    free(after);
    // move: everything moves by the same amount, the pivot along
    vec3 pr0 = object_pivot_world(o, OBJ_PIVOT_ROTATE);
    hi_transform(&s, PIVOT_MEDIAN, MODAL_GRAB, v3(1, 0, 0), 3.0f);
    CHECK(v3_len(v3_sub(object_pivot_world(o, OBJ_PIVOT_ROTATE), v3_add(pr0, v3(3, 0, 0)))) < 1e-5f, "G 3 em X leva o pivô junto");
    // the cursor pivot: about the cursor as always
    s.cursor = v3(-5, 0, 0);
    before = hi_world(&s, cube, &n);
    hi_transform(&s, PIVOT_CURSOR, MODAL_ROTATE, axis, ang);
    after = hi_world(&s, cube, &n);
    worst = 0.0f;
    for (uint32_t i = 0; i < n; i++)
        worst = fmaxf(worst, v3_len(v3_sub(after[i], v3_add(s.cursor, mat4_mul_dir(r, v3_sub(before[i], s.cursor))))));
    CHECK(worst < 1e-4f, "pivô Cursor 3D: gira em torno do cursor (erro %.2e)", worst);
    free(before);
    free(after);
    // Individual Origins with two objects: each about its own rotate pivot
    int other = scene_add_primitive(&s, PRIM_CUBE, v3(-3, 4, 0));
    scene_update_world(&s);
    scene_select_only(&s, other);
    s.objects[other].rot_pivot = v3(1, 1, 0); // its own pivot, set directly (the matrix takes it in)
    scene_update_world(&s);
    s.objects[cube].selected = true;
    vec3 pa = object_pivot_world(&s.objects[cube], OBJ_PIVOT_ROTATE), pb = object_pivot_world(&s.objects[other], OBJ_PIVOT_ROTATE);
    hi_transform(&s, PIVOT_INDIVIDUAL, MODAL_ROTATE, axis, ang);
    CHECK(v3_len(v3_sub(object_pivot_world(&s.objects[cube], OBJ_PIVOT_ROTATE), pa)) < 1e-5f &&
              v3_len(v3_sub(object_pivot_world(&s.objects[other], OBJ_PIVOT_ROTATE), pb)) < 1e-5f,
          "Origens individuais: cada objeto gira em torno do próprio pivô");
    scene_clear(&s);
}

static void test_pivot_ops(void) {
    printf("MI31: Assar pivô, Zerar pivô, Aplicar e Definir origem com pivôs: nada sai do lugar\n");
    static Scene s;
    int cube = hi_pivot_scene(&s);
    object_center_pivot(&s, NULL);
    Object* o = &s.objects[cube];
    // a child keeps following
    int child = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(5, 0, 0));
    scene_update_world(&s);
    scene_set_parent(&s, child, cube, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    scene_update_world(&s);
    scene_select_only(&s, cube);
    o = &s.objects[cube];
    mat4 w0 = object_matrix(o), c0 = object_matrix(&s.objects[child]);
    vec3 pr = object_pivot_world(o, OBJ_PIVOT_ROTATE);
    int n = object_bake_pivot(&s);
    CHECK(n == 1 && hi_mat_diff(object_matrix(o), w0) < 1e-5f, "Assar pivô: a matriz não muda (%.2e)", hi_mat_diff(object_matrix(o), w0));
    CHECK(v3_len(o->rot_pivot_t) == 0.0f && v3_len(o->scale_pivot_t) == 0.0f && v3_len(v3_sub(object_pivot_world(o, OBJ_PIVOT_ROTATE), pr)) < 1e-5f,
          "Assar pivô: as compensações vão para o translate e o pivô fica");
    // apply all (Freeze): world vertices and the pivot stay
    uint32_t nv;
    vec3* before = hi_world(&s, cube, &nv);
    object_apply_transform(&s, OBJ_APPLY_ALL, NULL);
    vec3* after = hi_world(&s, cube, &nv);
    CHECK(hi_max_diff(before, after, nv) < 1e-4f, "Aplicar tudo com pivô: a malha fica (%.2e)", hi_max_diff(before, after, nv));
    CHECK(v3_len(v3_sub(object_pivot_world(o, OBJ_PIVOT_ROTATE), pr)) < 1e-4f, "Aplicar tudo com pivô: o pivô fica no mundo");
    CHECK(hi_mat_diff(object_matrix(&s.objects[child]), c0) < 1e-4f, "o filho não se move");
    free(before);
    free(after);
    // set origin to geometry: same
    before = hi_world(&s, cube, &nv);
    object_set_origin(&s, OBJ_ORIGIN_TO_GEOMETRY, OBJ_CENTER_MEDIAN, NULL);
    after = hi_world(&s, cube, &nv);
    CHECK(hi_max_diff(before, after, nv) < 1e-4f && v3_len(v3_sub(object_pivot_world(o, OBJ_PIVOT_ROTATE), pr)) < 1e-4f,
          "Definir origem com pivô: malha e pivô ficam");
    free(before);
    free(after);
    // reset: pivots zero, same matrix
    w0 = object_matrix(o);
    n = object_reset_pivot(&s);
    CHECK(n == 1 && !object_has_pivots(o) && hi_mat_diff(object_matrix(o), w0) < 1e-5f, "Zerar pivô: pivôs na origem e a matriz não muda");
    // a pivot moved with object_pivot_set_world: the object stays
    w0 = object_matrix(o);
    CHECK(object_pivot_set_world(o, OBJ_PIVOT_BOTH, v3(7, -2, 1)) && hi_mat_diff(object_matrix(o), w0) < 1e-5f &&
              v3_len(v3_sub(object_pivot_world(o, OBJ_PIVOT_SCALE), v3(7, -2, 1))) < 1e-5f,
          "mover o pivô (Insert / D do Maya) não move o objeto");
    scene_clear(&s);
}

static bool hi_file_has(const char* path, const char* tag) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    char line[512];
    bool found = false;
    size_t tl = strlen(tag);
    while (!found && fgets(line, sizeof line, f)) found = strncmp(line, tag, tl) == 0 && (line[tl] == ' ' || line[tl] == '\n');
    fclose(f);
    return found;
}

static void test_pivot_file(void) {
    printf("MI31: ida e volta no .tlend (bloco opcional no fim, só quando há pivô)\n");
    static Scene s, r;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_pivots.tlend";
    int cube = hi_pivot_scene(&s);
    CHECK(scene_save_file(&s, &v, path, err, sizeof err), "grava sem pivô (%s)", err);
    CHECK(!hi_file_has(path, "objpivots"), "sem pivô o arquivo não ganha bloco novo");
    object_center_pivot(&s, NULL);
    s.objects[cube].rot = v3(0.9f, 0.1f, -0.4f); // the translations differ from zero now
    object_pivot_set_world(&s.objects[cube], OBJ_PIVOT_SCALE, v3(0.25f, 0.5f, 4.0f));
    scene_update_world(&s);
    Object want = s.objects[cube];
    mat4 w = object_matrix(&want);
    CHECK(scene_save_file(&s, &v, path, err, sizeof err) && hi_file_has(path, "objpivots"), "grava com pivô (%s)", err);
    scene_init_empty(&r);
    bool ok = scene_load_file(&r, &v, path, err, sizeof err);
    CHECK(ok && r.object_count == s.object_count, "abre (%s)", err);
    if (ok) {
        const Object* g = &r.objects[cube];
        CHECK(memcmp(&g->rot_pivot, &want.rot_pivot, sizeof(vec3)) == 0 && memcmp(&g->rot_pivot_t, &want.rot_pivot_t, sizeof(vec3)) == 0 &&
                  memcmp(&g->scale_pivot, &want.scale_pivot, sizeof(vec3)) == 0 &&
                  memcmp(&g->scale_pivot_t, &want.scale_pivot_t, sizeof(vec3)) == 0,
              "os quatro vetores voltam bit a bit");
        CHECK(hi_mat_diff(object_matrix(g), w) == 0.0f, "a matriz do mundo volta igual");
    }
    scene_clear(&r);
    scene_clear(&s);
}

// ---------------------------------------------------------------------------
// MI29: construction history
// ---------------------------------------------------------------------------
#include "history.h"
#include "mesh_local.h"

static void test_history_primitives(void) {
    printf("MI29: as primitivas por parâmetro, com os padrões, são as de sempre bit a bit\n");
    static const char* names[PRIM_COUNT] = { "plano", "cubo", "esfera UV", "icoesfera", "cilindro", "cone", "toro" };
    for (int t = 0; t < PRIM_COUNT; t++) {
        Mesh a, b;
        mesh_reset(&a);
        mesh_reset(&b);
        mesh_build_primitive(&a, (PrimitiveType)t);
        PrimParams p;
        prim_params_default((PrimitiveType)t, &p);
        mesh_build_primitive_params(&b, (PrimitiveType)t, &p);
        uint32_t loops = a.face_count ? a.face_start[a.face_count - 1] + a.face_size[a.face_count - 1] : 0;
        bool same = history_mesh_key(&a) == history_mesh_key(&b) && a.vert_count == b.vert_count &&
                    memcmp(a.uv, b.uv, sizeof *a.uv * loops) == 0;
        CHECK(same, "%s: igual (%u vértices)", names[t], a.vert_count);
        mesh_free(&a);
        mesh_free(&b);
    }
    Mesh c;
    mesh_reset(&c);
    PrimParams p;
    prim_params_default(PRIM_CYLINDER, &p);
    p.segments = 12, p.radius = 0.5f, p.depth = 3.0f;
    mesh_build_primitive_params(&c, PRIM_CYLINDER, &p);
    CHECK(c.vert_count == 24 && c.face_count == 14 && fabsf(c.bmax.z - 1.5f) < 1e-6f && fabsf(c.bmax.x - 0.5f) < 1e-6f,
          "cilindro de 12 segmentos, raio 0,5, altura 3 (%u vértices, %u faces)", c.vert_count, c.face_count);
    mesh_free(&c);
}

// What the app does for an Edit Mode operator (app_hs.c): the region from the selection (plus extra faces, the Loop
// Cut's ring), cut out, the operator, spliced back; with the history recording it.
static bool hi_live_op(Scene* s, MeshHistory* h, const HsCall* c, const uint8_t* extra) {
    Mesh* m = &s->meshes[h->mesh];
    uint8_t* fm = calloc(m->face_count + 1, 1);
    mesh_local_selection_region(m, fm);
    for (uint32_t f = 0; extra && f < m->face_count; f++) fm[f] = fm[f] || extra[f];
    Mesh in;
    mesh_reset(&in);
    mesh_copy(&in, m);
    MeshLocal L;
    memset(&L, 0, sizeof L);
    bool ok = mesh_local_begin(m, fm, &L) && mesh_local_apply(m, &L, hs_exec, c) != 0;
    mesh_local_free(&L);
    ok = ok && history_add_op(s, h, c, &in, fm, SELECT_FACE);
    mesh_free(&in);
    free(fm);
    return ok;
}

// The face with n corners whose center is highest (the cylinder's top cap), its vertices selected alone.
static bool hi_select_top_ngon(Mesh* m, uint32_t n) {
    uint32_t best = UINT32_MAX;
    float z = -1e30f;
    for (uint32_t f = 0; f < m->face_count; f++)
        if (m->face_size[f] == n && mesh_face_center(m, f).z > z) z = mesh_face_center(m, f).z, best = f;
    memset(m->vsel, 0, sizeof *m->vsel * m->vert_count);
    if (best == UINT32_MAX) return false;
    for (uint32_t k = 0; k < n; k++) m->vsel[m->loops[m->face_start[best] + k]] = true;
    return true;
}

// The cylinder's chain: Loop Cut through the side ring, Inset of the top cap, Extrude along normals of what the inset
// left selected, then a bottom vertex moved (a tweak). Returns the scene's mesh slot.
static int hi_cylinder_chain(Scene* s, float radius, bool record, MeshHistory** out_h, int* moved_vertex) {
    scene_init_empty(s);
    int obj = scene_add_primitive(s, PRIM_CYLINDER, v3(0, 0, 0));
    int mi = s->objects[obj].mesh;
    PrimParams p;
    prim_params_default(PRIM_CYLINDER, &p);
    p.radius = radius;
    mesh_free(&s->meshes[mi]);
    mesh_reset(&s->meshes[mi]);
    s->meshes[mi].used = true;
    s->meshes[mi].refcount = 1;
    mesh_build_primitive_params(&s->meshes[mi], PRIM_CYLINDER, &p);
    MeshHistory* h = history_start(s, mi, PRIM_CYLINDER, &p);
    Mesh* m = &s->meshes[mi];
    // Loop Cut of the side ring: the edge between vertices 0 and 1 (a vertical side edge), region = the 32 sides
    HsCall lc;
    memset(&lc, 0, sizeof lc);
    lc.op = HSOP_LOOPCUT;
    loopcut_params_default(&lc.p.loopcut.lp);
    lc.p.loopcut.a = m->co[0], lc.p.loopcut.b = m->co[1];
    uint8_t* sides = calloc(m->face_count + 1, 1);
    for (uint32_t f = 0; f < m->face_count; f++) sides[f] = m->face_size[f] == 4;
    memset(m->vsel, 0, sizeof *m->vsel * m->vert_count);
    bool ok = hi_live_op(s, h, &lc, sides);
    free(sides);
    // Inset of the top cap
    m = &s->meshes[mi];
    HsCall in;
    memset(&in, 0, sizeof in);
    in.op = HSOP_INSET;
    inset_params_default(&in.p.inset);
    in.p.inset.thickness = 0.2f;
    ok = ok && hi_select_top_ngon(m, 32) && hi_live_op(s, h, &in, NULL);
    // Extrude along normals of the selection the inset left
    HsCall ex;
    memset(&ex, 0, sizeof ex);
    ex.op = HSOP_EXTRUDE_NORMALS;
    ex.p.shrink.value = 0.5f;
    ok = ok && hi_live_op(s, h, &ex, NULL);
    // a vertex of the bottom ring moved down 0.3 (G in Edit Mode): the history takes it as a tweak at the next sync
    m = &s->meshes[mi];
    int mv = -1;
    for (uint32_t v = 0; v < m->vert_count && mv < 0; v++)
        if (fabsf(m->co[v].z + 1.0f) < 1e-5f && m->co[v].x > radius * 0.99f) mv = (int)v;
    if (mv >= 0) {
        m->co[mv].z -= 0.3f;
        mesh_rebuild(m);
    }
    HistSync sy = history_sync(s, h);
    ok = ok && mv >= 0 && sy == HSYNC_TWEAK;
    (void)record;
    *out_h = h;
    *moved_vertex = mv;
    return ok ? mi : -1;
}

static void test_history_redo(void) {
    printf("MI29: mudar o raio de um pCylinder com histórico refaz as operações seguintes\n");
    static Scene s, ref;
    MeshHistory* h;
    int mv, mv2;
    int mi = hi_cylinder_chain(&s, 1.0f, true, &h, &mv);
    CHECK(mi >= 0 && h && h->count == 4 && !h->broken, "Loop Cut, Inset, Extrudar e o vértice movido viram 4 nós (%d)", h ? h->count : -1);
    if (mi < 0) {
        scene_clear(&s);
        return;
    }
    char n0[48], n1[48], n2[48], n3[48], ng[48];
    history_node_name(h, -1, ng, sizeof ng);
    history_node_name(h, 0, n0, sizeof n0);
    history_node_name(h, 1, n1, sizeof n1);
    history_node_name(h, 2, n2, sizeof n2);
    history_node_name(h, 3, n3, sizeof n3);
    CHECK(strcmp(ng, "polyCylinder1") == 0 && strcmp(n0, "polySplitRing1") == 0 && strcmp(n1, "polyExtrudeFace1") == 0 &&
              strcmp(n2, "polyExtrudeFace2") == 0 && strcmp(n3, "polyTweak1") == 0,
          "nomes do Maya: %s, %s, %s, %s, %s", ng, n0, n1, n2, n3);
    // the mesh is the history's output bit for bit
    Mesh run;
    mesh_reset(&run);
    char err[96] = "";
    bool ran = history_run(h, -1, &run, err, sizeof err);
    CHECK(ran && history_mesh_key(&run) == history_mesh_key(&s.meshes[mi]), "rodar o histórico dá a malha de agora bit a bit (%s)", err);
    mesh_free(&run);
    uint32_t verts = s.meshes[mi].vert_count;
    // the radius: 1 -> 2
    h->prim.radius = 2.0f;
    double t0 = tl_time_seconds();
    bool ok = history_redo(&s, h, err, sizeof err);
    double ms = (tl_time_seconds() - t0) * 1000.0;
    const Mesh* m = &s.meshes[mi];
    CHECK(ok && m->vert_count == verts, "refeito com raio 2 (%s; %u vértices, %.2f ms)", err, m->vert_count, ms);
    printf("  refazer o histórico (gerador + 4 nós, %u vértices): %.2f ms\n", m->vert_count, ms);
    // compared with the same operations done from scratch on a cylinder of radius 2
    MeshHistory* h2;
    int mi2 = hi_cylinder_chain(&ref, 2.0f, true, &h2, &mv2);
    CHECK(mi2 >= 0 && h2->count == 4, "a mesma cadeia feita do zero com raio 2");
    if (mi2 >= 0) {
        const Mesh* r = &ref.meshes[mi2];
        bool same_topo = r->vert_count == m->vert_count && r->face_count == m->face_count;
        float worst = 0.0f;
        for (uint32_t v = 0; same_topo && v < m->vert_count; v++) worst = fmaxf(worst, v3_len(v3_sub(m->co[v], r->co[v])));
        CHECK(same_topo && worst < 1e-5f, "igual a fazer do zero com raio 2 (mesma topologia, maior diferença %.2e m)", worst);
    }
    // what the nodes did, read on the new shape: the side ring of the loop cut at z = 0 on radius 2, the extruded top at
    // z = 1.5, the moved vertex still 0.3 below the bottom
    int ring = 0, ring_ok = 0, top = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float rxy = hypotf(m->co[v].x, m->co[v].y);
        if (fabsf(m->co[v].z) < 1e-5f) ring++, ring_ok += fabsf(rxy - 2.0f) < 1e-4f;
        if (fabsf(m->co[v].z - 1.5f) < 1e-4f) top++;
    }
    CHECK(ring == 32 && ring_ok == 32, "o anel do Loop Cut segue o raio novo (%d de %d no raio 2)", ring_ok, ring);
    CHECK(top == 32, "a face extrudada continua 0,5 acima da tampa (%d vértices em z = 1,5)", top);
    CHECK(mv >= 0 && mv < (int)m->vert_count && fabsf(m->co[mv].z + 1.3f) < 1e-5f && fabsf(hypotf(m->co[mv].x, m->co[mv].y) - 2.0f) < 1e-4f,
          "o vértice movido continua 0,3 abaixo, no raio novo");
    // segments 32 -> 16: the nodes after the generator no longer fit: refused, nothing changes
    uint64_t key = history_mesh_key(m);
    h->prim.segments = 16;
    ok = history_redo(&s, h, err, sizeof err);
    CHECK(!ok && history_mesh_key(&s.meshes[mi]) == key && err[0], "16 segmentos com nós depois: recusado e a malha não muda (%s)", err);
    h->prim.segments = 32;
    // deleting the tweak: the vertex goes back to the bottom; deleting the inset (the extrude needs it): refused
    ok = history_delete_node(&s, h, 3, err, sizeof err);
    m = &s.meshes[mi];
    CHECK(ok && h->count == 3 && fabsf(m->co[mv].z + 1.0f) < 1e-5f, "excluir polyTweak1: o vértice volta (%s)", err);
    key = history_mesh_key(m);
    ok = history_delete_node(&s, h, 1, err, sizeof err);
    CHECK(!ok && h->count == 3 && history_mesh_key(&s.meshes[mi]) == key, "excluir o Inset com o Extrudar depois: recusado (%s)", err);
    // the undo state: a deep copy that runs the same
    HistorySet* copy = history_set_copy(s.history);
    Mesh a, b;
    mesh_reset(&a);
    mesh_reset(&b);
    bool ca = copy && history_run(&copy->items[0], -1, &a, NULL, 0) && history_run(h, -1, &b, NULL, 0);
    CHECK(ca && history_mesh_key(&a) == history_mesh_key(&b), "a cópia do desfazer roda igual");
    mesh_free(&a);
    mesh_free(&b);
    history_set_free(copy);
    scene_clear(&ref);
    scene_clear(&s);
}

static void test_history_guard(void) {
    printf("MI29: o que não entra no histórico o para; Excluir histórico; vaga de malha reusada\n");
    static Scene s;
    MeshHistory* h;
    int mv;
    int mi = hi_cylinder_chain(&s, 1.0f, true, &h, &mv);
    if (mi < 0) {
        CHECK(false, "a cadeia do cilindro");
        return;
    }
    // a topology change outside the history (an operator that isn't recorded): the history stops
    Mesh* m = &s.meshes[mi];
    mesh_select_all(m, true);
    mesh_triangulate(m);
    HistSync sy = history_sync(&s, h);
    uint64_t key = history_mesh_key(m);
    h->prim.radius = 3.0f;
    char err[96] = "";
    bool ok = history_redo(&s, h, err, sizeof err);
    CHECK(sy == HSYNC_BROKEN && h->broken && !ok && history_mesh_key(&s.meshes[mi]) == key, "triangular fora do histórico: parado, nada refeito");
    // a node of a Knife never enters (its points are of the moment)
    HsCall kn;
    memset(&kn, 0, sizeof kn);
    kn.op = HSOP_KNIFE;
    CHECK(!history_op_recordable(HSOP_KNIFE) && !history_op_recordable(HSOP_RIP) && history_op_recordable(HSOP_BEVEL), "Faca e Rasgar não são gravados");
    // Delete History: the history goes, the mesh stays
    history_remove(&s, mi);
    CHECK(!history_of(&s, mi) && history_mesh_key(&s.meshes[mi]) == key && s.history == NULL, "Excluir histórico: o histórico sai e a malha fica");
    // a slot freed and used again: the new mesh has no history
    scene_clear(&s);
    scene_init_empty(&s);
    int o = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    int slot = s.objects[o].mesh;
    PrimParams pc;
    prim_params_default(PRIM_CUBE, &pc);
    history_start(&s, slot, PRIM_CUBE, &pc);
    mesh_free(&s.meshes[slot]); // the slot freed (the object deleted)
    s.mesh_hint = slot; // the next allocation looks here first
    int again = scene_alloc_mesh(&s);
    CHECK(again == slot && !history_of(&s, again), "vaga de malha reusada: sem o histórico da malha antiga");
    scene_clear(&s);
}

static void test_history_file(void) {
    printf("MI29: ida e volta no .tlend (bloco opcional no fim); arquivo antigo abre\n");
    static Scene s, r;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_history.tlend";
    // without history: no block
    scene_init_empty(&s);
    scene_add_primitive(&s, PRIM_CYLINDER, v3(0, 0, 0));
    CHECK(scene_save_file(&s, &v, path, err, sizeof err) && !hi_file_has(path, "meshhist"), "sem histórico o arquivo não ganha bloco (%s)", err);
    scene_init_empty(&r);
    CHECK(scene_load_file(&r, &v, path, err, sizeof err) && r.history == NULL, "abre sem histórico (%s)", err);
    scene_clear(&r);
    scene_clear(&s);
    MeshHistory* h;
    int mv;
    int mi = hi_cylinder_chain(&s, 1.0f, true, &h, &mv);
    if (mi < 0) {
        CHECK(false, "a cadeia do cilindro");
        return;
    }
    uint64_t key = history_mesh_key(&s.meshes[mi]);
    CHECK(scene_save_file(&s, &v, path, err, sizeof err) && hi_file_has(path, "meshhist"), "grava com histórico (%s)", err);
    scene_init_empty(&r);
    bool ok = scene_load_file(&r, &v, path, err, sizeof err);
    int rmi = ok && r.object_count ? r.objects[0].mesh : -1;
    MeshHistory* rh = rmi >= 0 ? history_of(&r, rmi) : NULL;
    CHECK(ok && rh && rh->count == h->count && !rh->broken && rh->out_key == key && history_mesh_key(&r.meshes[rmi]) == key,
          "abre com os %d nós e a malha igual (%s)", h->count, err);
    if (rh) {
        bool nodes_same = true;
        for (int k = 0; k < rh->count; k++) {
            const HistNode *a = &h->nodes[k], *b = &rh->nodes[k];
            nodes_same = nodes_same && a->kind == b->kind && a->sel_count == b->sel_count && a->region_count == b->region_count &&
                         a->tcount == b->tcount && memcmp(&a->call, &b->call, sizeof a->call) == 0 &&
                         (!a->tcount || memcmp(a->td, b->td, sizeof *a->td * a->tcount) == 0);
        }
        CHECK(nodes_same, "os nós voltam iguais (ajustes, seleção, região, deslocamentos)");
        rh->prim.radius = 2.0f;
        ok = history_redo(&r, rh, err, sizeof err);
        h->prim.radius = 2.0f;
        bool ok2 = history_redo(&s, h, err, sizeof err);
        CHECK(ok && ok2 && history_mesh_key(&r.meshes[rmi]) == history_mesh_key(&s.meshes[mi]), "depois de abrir, mudar o raio refaz igual");
    }
    scene_clear(&r);
    scene_clear(&s);
}

static void test_history_all(void) {
    test_pivot_matrix();
    test_pivot_center();
    test_pivot_rotate_scale();
    test_pivot_ops();
    test_pivot_file();
    test_history_primitives();
    test_history_redo();
    test_history_guard();
    test_history_file();
}

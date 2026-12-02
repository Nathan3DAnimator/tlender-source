// Multi-object Edit Mode, On Cage, hiding in Edit Mode, Local View, the slide direction and the number field's step
// arrows (tlender_tests multiedit). The app's loop over the objects in Edit Mode (app_multiedit.c) runs here on an App
// without a window; undo_push is this file's (it counts the steps the loops push).
#include "app.h"
#include "mesh_hide.h"
#include "mesh_ops.h"
#include "modifier.h"
#include "modifier_eval.h"
#include "ui_numfield.h"

static int s_me_pushes;
static char s_me_label[64];
static void (*s_undo_record)(App* app, const char* label); // another test's step recorder (test_gesture.c)

void undo_push(App* app, const char* label) {
    if (app_undo_gesture_holds(app)) return; // as app.c's undo_push
    if (app_edit_each_defer_undo(app, label)) return;
    s_me_pushes++;
    snprintf(s_me_label, sizeof s_me_label, "%s", label);
    if (s_undo_record) s_undo_record(app, label);
}

static Mesh* me_mesh(Scene* s, int obj) { return &s->meshes[s->objects[obj].mesh]; }

// A w x h grid of unit quads on the XY plane (vertex (i, j) is j * (w + 1) + i).
static int me_grid(Scene* s, int w, int h, vec3 at) {
    int o = scene_add_primitive(s, PRIM_PLANE, at);
    Mesh* m = me_mesh(s, o);
    mesh_free(m);
    mesh_reset(m);
    for (int j = 0; j <= h; j++)
        for (int i = 0; i <= w; i++) mesh_add_vert(m, v3((float)i, (float)j, 0.0f));
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            uint32_t a = (uint32_t)(j * (w + 1) + i), q[4] = { a, a + 1, a + 1 + (uint32_t)(w + 1), a + (uint32_t)(w + 1) };
            mesh_add_face(m, q, 4);
        }
    mesh_rebuild(m);
    return o;
}

static void me_select_none(Mesh* m) {
    for (uint32_t v = 0; v < m->vert_count; v++) m->vsel[v] = false;
}

static vec3 me_world(const Scene* s, int obj, uint32_t v) { return mat4_mul_point(object_matrix(&s->objects[obj]), me_mesh((Scene*)s, obj)->co[v]); }

static App* me_app(void) {
    App* app = calloc(1, sizeof *app);
    scene_init_empty(&app->scene);
    view3d_init(&app->view);
    view3d_set_rect(&app->view, 0, 0, 1000, 800, 1, 1);
    app->ui_scale = 1.0f;
    app->edit_object = -1;
    return app;
}

static void me_app_free(App* app) {
    scene_clear(&app->scene);
    free(app);
}

static void me_enter_edit(App* app, const int* objs, int n) {
    app->mode = MODE_EDIT;
    app->edit_object = objs[0];
    app->scene.active = objs[0];
    app_edit_set_list(app, objs, n);
}

static void test_multiedit_loop(void) {
    printf("Modo Edição com vários objetos: a lista, o laço por objeto e um passo de desfazer\n");
    App* app = me_app();
    Scene* s = &app->scene;
    int a = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 0)), b = scene_add_primitive(s, PRIM_CUBE, v3(5, 0, 0));
    int c = scene_add_primitive(s, PRIM_CUBE, v3(-5, 0, 0));
    s->objects[c].mesh = s->objects[a].mesh; // c shares a's mesh (Alt+D)
    s->meshes[s->objects[a].mesh].refcount++;
    int list[3] = { b, a, c };
    me_enter_edit(app, list, 3);
    CHECK(app->edit_count == 2 && app_in_edit(app, a) && app_in_edit(app, b) && !app_in_edit(app, c),
          "uma malha usada por dois objetos entra uma vez (%d objetos)", app->edit_count);
    CHECK(s->objects[a].in_edit && s->objects[b].in_edit && !s->objects[c].in_edit, "Object.in_edit acompanha a lista");
    CHECK(app_edit_multi(app) && app->edit_object == b, "o ativo é o primeiro da lista");
    me_select_none(me_mesh(s, a));
    me_select_none(me_mesh(s, b));
    me_mesh(s, a)->vsel[0] = true;
    int runs = 0, seen_a = 0;
    s_me_pushes = 0;
    EDIT_EACH(app, true) { // only a has a selection: b (the active one, without one) is left out
        runs++;
        seen_a += app->edit_object == a;
        undo_push(app, "Teste");
        undo_push(app, "Teste");
    }
    CHECK(runs == 1 && seen_a == 1, "sem seleção o objeto fica de fora (%d passadas)", runs);
    CHECK(s_me_pushes == 1 && strcmp(s_me_label, "Teste") == 0, "o laço empilha um passo só (%d)", s_me_pushes);
    CHECK(app->edit_object == b && app->each_depth == 0, "o ativo volta ao fim do laço");
    runs = 0;
    int order[4], k = 0;
    EDIT_EACH(app, false) {
        if (k < 4) order[k++] = app->edit_object;
        runs++;
    }
    CHECK(runs == 2 && order[1] == b, "todos os objetos, o ativo por último");
    me_select_none(me_mesh(s, a));
    runs = 0;
    EDIT_EACH(app, true) runs++;
    CHECK(runs == 1, "nenhum com seleção: o ativo roda (a mensagem dele aparece)");
    // the counts of the status bar: both meshes
    EditCounts ec;
    me_mesh(s, a)->vsel[1] = true;
    me_mesh(s, b)->vsel[2] = me_mesh(s, b)->vsel[3] = true;
    bool ok = app_edit_counts(app, &ec);
    CHECK(ok && ec.verts == 16 && ec.sel_verts == 3 && ec.faces == 12, "contagens somam as malhas: %u/%u vértices", ec.sel_verts,
          ec.verts);
    // leaving: the flags go
    app->mode = MODE_OBJECT;
    app_edit_set_list(app, NULL, 0);
    CHECK(!s->objects[a].in_edit && !s->objects[b].in_edit && !app_edit_multi(app), "fora do modo nada fica marcado");
    me_app_free(app);
}

static void test_multiedit_xform(void) {
    printf("Modo Edição com vários objetos: mover, escalar, extrudar e cancelar nas duas malhas\n");
    App* app = me_app();
    Scene* s = &app->scene;
    int a = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 0)), b = scene_add_primitive(s, PRIM_CUBE, v3(10, 0, 0));
    s->objects[b].rot = v3(0, 0, TL_PI * 0.5f); // a turned object: its vertices move in world space all the same
    scene_update_world(s);
    int list[2] = { a, b };
    me_enter_edit(app, list, 2);
    Mesh *ma = me_mesh(s, a), *mb = me_mesh(s, b);
    for (uint32_t v = 0; v < ma->vert_count; v++) ma->vsel[v] = true;
    for (uint32_t v = 0; v < mb->vert_count; v++) mb->vsel[v] = true;
    vec3 a0 = me_world(s, a, 0), b0 = me_world(s, b, 0);
    XformCtx c = { s, MODE_EDIT, a, SELECT_VERTEX, &app->view, XF_ACTIVE_NONE, 0, app->edit_objects, app->edit_count };
    s->pivot_point = PIVOT_MEDIAN;
    vec3 center;
    CHECK(xform_center(&c, PIVOT_MEDIAN, &center) && fabsf(center.x - 5.0f) < 1e-4f && fabsf(center.y) < 1e-4f,
          "o pivô é a mediana das duas seleções (%.3f %.3f %.3f)", center.x, center.y, center.z);
    Xform x;
    memset(&x, 0, sizeof x);
    View3D* v = &app->view;
    bool ok = xform_begin(&x, &c, MODAL_GRAB);
    CHECK(ok && x.sub_count == 1, "uma transformação para as duas malhas (%d a mais)", x.sub_count);
    view3d_modal_begin(v, MODAL_GRAB, x.center, 0, 0);
    v->xf_delta = v3(1, 2, 3);
    v->xf_axes = false;
    xform_apply(&x, &c, v);
    vec3 a1 = me_world(s, a, 0), b1 = me_world(s, b, 0);
    CHECK(v3_len(v3_sub(a1, v3_add(a0, v3(1, 2, 3)))) < 1e-4f && v3_len(v3_sub(b1, v3_add(b0, v3(1, 2, 3)))) < 1e-4f,
          "G move as duas malhas pelo mesmo vetor no mundo");
    xform_restore(&x, &c);
    view3d_modal_finish(v);
    CHECK(v3_len(v3_sub(me_world(s, a, 0), a0)) < 1e-5f && v3_len(v3_sub(me_world(s, b, 0), b0)) < 1e-5f, "cancelar volta as duas");
    // scale x2 about the common pivot
    ok = xform_begin(&x, &c, MODAL_SCALE);
    view3d_modal_begin(v, MODAL_SCALE, x.center, 0, 0);
    v->xf_factor = 2.0f;
    v->xf_scale = v3(2, 2, 2);
    v->xf_axes = false;
    xform_apply(&x, &c, v);
    vec3 want_a = v3_add(center, v3_scale(v3_sub(a0, center), 2.0f)), want_b = v3_add(center, v3_scale(v3_sub(b0, center), 2.0f));
    CHECK(ok && v3_len(v3_sub(me_world(s, a, 0), want_a)) < 1e-3f && v3_len(v3_sub(me_world(s, b, 0), want_b)) < 1e-3f,
          "S escala as duas em volta do pivô comum");
    xform_restore(&x, &c);
    view3d_modal_finish(v);
    // Individual Origins: each object's island turns about its own center
    s->pivot_point = PIVOT_INDIVIDUAL;
    ok = xform_begin(&x, &c, MODAL_SCALE);
    view3d_modal_begin(v, MODAL_SCALE, x.center, 0, 0);
    v->xf_factor = 0.5f;
    v->xf_scale = v3(0.5f, 0.5f, 0.5f);
    xform_apply(&x, &c, v);
    vec3 ca = v3(0, 0, 0), cb = v3(10, 0, 0);
    CHECK(ok && v3_len(v3_sub(me_world(s, a, 0), v3_add(ca, v3_scale(v3_sub(a0, ca), 0.5f)))) < 1e-3f &&
              v3_len(v3_sub(me_world(s, b, 0), v3_add(cb, v3_scale(v3_sub(b0, cb), 0.5f)))) < 1e-3f,
          "Origens individuais: cada malha no próprio centro");
    xform_restore(&x, &c);
    view3d_modal_finish(v);
    s->pivot_point = PIVOT_MEDIAN;
    // extrude a face of each, then one move: both extrusions follow
    me_select_none(ma);
    me_select_none(mb);
    mesh_select_face(ma, 0, true);
    mesh_select_face(mb, 0, true);
    uint32_t fa = ma->face_count, fb = mb->face_count;
    int extruded = 0;
    EDIT_EACH(app, true) {
        vec3 n;
        if (mesh_extrude_mode(&s->meshes[s->objects[app->edit_object].mesh], SELECT_FACE, &n) != EXTRUDE_NONE) extruded++;
    }
    CHECK(extruded == 2 && ma->face_count == fa + 4 && mb->face_count == fb + 4, "E extruda nas duas malhas (%d)", extruded);
    uint32_t va = 0, vb = 0;
    while (va < ma->vert_count && !ma->vsel[va]) va++;
    while (vb < mb->vert_count && !mb->vsel[vb]) vb++;
    vec3 ea = me_world(s, a, va), eb = me_world(s, b, vb);
    ok = xform_begin(&x, &c, MODAL_GRAB);
    view3d_modal_begin(v, MODAL_GRAB, x.center, 0, 0);
    v->xf_delta = v3(0, 0, 1);
    v->xf_axes = false;
    xform_apply(&x, &c, v);
    view3d_modal_finish(v);
    CHECK(ok && fabsf(me_world(s, a, va).z - ea.z - 1.0f) < 1e-4f && fabsf(me_world(s, b, vb).z - eb.z - 1.0f) < 1e-4f,
          "as faces extrudadas das duas sobem juntas");
    xform_free(&x);
    me_app_free(app);
}

static void test_multiedit_pick(void) {
    printf("Modo Edição com vários objetos: o clique vai para o objeto do elemento mais perto\n");
    App* app = me_app();
    Scene* s = &app->scene;
    int a = me_grid(s, 2, 2, v3(-3, 0, 0)), b = me_grid(s, 2, 2, v3(3, 0, 0));
    View3D* v = &app->view;
    v->target = v3(1, 1, 0);
    v->dist = 15.0f;
    v->yaw = 0.0f;
    v->pitch = TL_PI * 0.5f - 0.01f; // from above
    view3d_update(v);
    int list[2] = { a, b };
    me_enter_edit(app, list, 2);
    app->select_mode = SELECT_VERTEX;
    float x, y;
    view3d_project(v, me_world(s, b, 4), &x, &y);
    CHECK(app_edit_object_at(app, x, y) == b, "o vértice do segundo objeto o escolhe");
    view3d_project(v, me_world(s, a, 4), &x, &y);
    CHECK(app_edit_object_at(app, x, y) == a, "e o do primeiro, o primeiro");
    CHECK(app_edit_object_at(app, -500.0f, -500.0f) == -1, "longe de tudo: nenhum");
    app->select_mode = SELECT_FACE;
    view3d_project(v, v3(3.5f, 0.5f, 0), &x, &y);
    CHECK(app_edit_object_at(app, x, y) == b, "modo face: o objeto sob o mouse");
    me_app_free(app);
}

// The first vertices of a stage's result are its input's (what On Cage relies on).
static void test_multiedit_cage(void) {
    printf("On Cage: os vértices sobre o resultado dos modificadores, a seleção na jaula\n");
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* m = me_mesh(&s, o);
    static const int types[] = { MOD_SUBSURF, MOD_MIRROR, MOD_ARRAY, MOD_SOLIDIFY, MOD_DISPLACE, MOD_TRIANGULATE };
    static const char* names[] = { "Subdivision", "Mirror", "Array", "Solidify", "Displace", "Triangulate" };
    for (int t = 0; t < 6; t++) {
        int mi = mods_add(&s, o, types[t]);
        Modifier* md = &s.mods.items[mi];
        Mesh out;
        memset(&out, 0, sizeof out);
        bool ran = mod_eval_single(&s, o, md, m, &out, false);
        bool first = ran && out.vert_count >= m->vert_count;
        float worst = 0.0f;
        for (uint32_t v = 0; first && v < m->vert_count; v++) worst = fmaxf(worst, v3_len(v3_sub(out.co[v], m->co[v])));
        bool moves = types[t] == MOD_SUBSURF || types[t] == MOD_SOLIDIFY || types[t] == MOD_DISPLACE;
        CHECK(modifier_type_cage(types[t]) && first && (moves ? worst < 1.0f : worst < 1e-5f),
              "%s: os primeiros vértices do resultado são os da entrada (desvio %.4f)", names[t], worst);
        if (ran) mesh_free(&out);
        mods_remove(&s, mi);
    }
    CHECK(!modifier_type_cage(MOD_BEVEL) && !modifier_type_cage(MOD_BOOLEAN), "Bevel e Boolean não têm jaula (Blender)");
    int sub = mods_add(&s, o, MOD_SUBSURF);
    s.mods.items[sub].flags |= MODF_EDITMODE | MODF_CAGE;
    s.objects[o].in_edit = true;
    scene_evaluate(&s, -1);
    CHECK(m->cage_count == m->vert_count && m->cage_co, "Subdivision na jaula: %u posições", m->cage_count);
    float shrink = m->cage_count ? v3_len(m->cage_co[0]) / v3_len(m->co[0]) : 1.0f;
    CHECK(shrink < 0.9f && shrink > 0.3f, "o canto do cubo vai para o limite da subdivisão (%.3f do raio)", shrink);
    CHECK(mesh_edit_co(m) == m->cage_co, "a edição lê as posições da jaula");
    // picking on the cage: the vertex where it shows, not where it is
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 0, 1000, 800, 1, 1);
    v.target = v3(0, 0, 0);
    v.dist = 8.0f;
    v.yaw = 0.6f;
    v.pitch = 0.5f;
    view3d_update(&v);
    v.xray = true; // every vertex pickable
    float x, y;
    view3d_project(&v, m->cage_co[0], &x, &y);
    int hit = edit_pick(&v, &s.objects[o], m, SELECT_VERTEX, x, y);
    CHECK(hit == 0, "o clique na jaula escolhe o vértice (%d)", hit);
    view3d_project(&v, m->co[0], &x, &y);
    float cx, cy;
    view3d_project(&v, m->cage_co[0], &cx, &cy);
    hit = edit_pick(&v, &s.objects[o], m, SELECT_VERTEX, x, y);
    CHECK(hypotf(x - cx, y - cy) < 14.0f || hit != 0, "onde o vértice estava (fora da jaula) ele não é escolhido");
    // box select on the cage
    me_select_none(m);
    edit_box_select(&v, &s.objects[o], m, SELECT_VERTEX, cx - 3, cy - 3, cx + 3, cy + 3, SELOP_SET);
    CHECK(m->vsel[0], "a caixa seleciona pela jaula");
    // the overlay follows the subdivided surface: each edge's polyline walks edges of the result from end to end, and
    // each face's quads cover the result's faces once
    for (int lv = 1; lv <= 3; lv++) {
        s.mods.items[sub].subsurf.levels = lv;
        scene_evaluate(&s, -1);
        const Mesh* res = object_eval_mesh(&s, &s.objects[o]);
        bool walks = m->cage_epoly && m->cage_eseg == (1u << lv) && res && res->vert_count == m->cage_wco_count;
        for (uint32_t e = 0; walks && e < m->edge_count; e++) {
            const uint32_t* p = m->cage_epoly + (size_t)e * (m->cage_eseg + 1);
            walks = p[0] == m->edges[e][0] && p[m->cage_eseg] == m->edges[e][1];
            for (uint32_t i = 0; walks && i < m->cage_eseg; i++) walks = mesh_find_edge(res, p[i], p[i + 1]) != UINT32_MAX;
        }
        bool covers = res && m->cage_fsub * m->loop_count == res->face_count;
        for (uint32_t q = 0; covers && q < res->face_count; q++) // the quad of the map is the result's face q
            for (int k = 0; k < 4 && covers; k++) covers = m->cage_quad[q][k] == res->loops[res->face_start[q] + k];
        float fp = m->cage_epoly ? v3_len(m->cage_wco[m->cage_face_point]) : 0.0f; // the face point of face 0
        CHECK(walks && covers && fp > 0.4f && fp < 1.0f,
              "nível %d: as arestas seguem a superfície subdividida e as faces cobrem os quads (ponto da face %.3f)", lv, fp);
    }
    s.mods.items[sub].subsurf.levels = 1;
    scene_evaluate(&s, -1);
    s.mods.items[sub].flags &= ~(uint32_t)MODF_CAGE;
    scene_evaluate(&s, -1);
    CHECK(m->cage_count == 0 && mesh_edit_co(m) == m->co && !m->cage_epoly, "On Cage desligado: as posições da malha");
    s.mods.items[sub].flags |= MODF_CAGE;
    scene_evaluate(&s, -1);
    s.objects[o].in_edit = false;
    scene_evaluate(&s, -1);
    CHECK(m->cage_count == 0, "fora do Modo Edição a jaula vai embora");
    // a stage that keeps no mapping before the cage one: no cage (Blender greys the button out)
    s.objects[o].in_edit = true;
    int bev = mods_add(&s, o, MOD_BEVEL);
    s.mods.items[bev].flags |= MODF_EDITMODE;
    mods_move_to(&s, bev, true);
    scene_evaluate(&s, -1);
    CHECK(m->cage_count == 0, "um Bevel antes da Subdivision: sem jaula");
    scene_clear(&s);
}

static void test_multiedit_hide(void) {
    printf("Ocultar no Modo Edição: H, Shift+H e Alt+H em vértices, arestas e faces\n");
    static Scene s;
    scene_init_empty(&s);
    int o = me_grid(&s, 3, 3, v3(0, 0, 0));
    Mesh* m = me_mesh(&s, o);
    // vertex mode: the center-ish vertex (1, 1) hides with its 4 faces
    me_select_none(m);
    m->vsel[5] = true;
    uint32_t n = mesh_hide(m, SELECT_VERTEX, false);
    CHECK(n == 5 && mesh_vert_hidden(m, 5) && !m->vsel[5], "vértice oculto com as 4 faces (%u)", n);
    int faces_hidden = 0;
    for (uint32_t f = 0; f < m->face_count; f++) faces_hidden += mesh_face_hidden(m, f);
    CHECK(faces_hidden == 4, "as faces do vértice ficam ocultas (%d)", faces_hidden);
    uint8_t* eh = mesh_hidden_edges(m);
    int edges_hidden = 0;
    for (uint32_t e = 0; eh && e < m->edge_count; e++) edges_hidden += eh[e];
    free(eh);
    CHECK(edges_hidden == 8, "as 4 arestas do vértice e as 4 entre as faces ocultas (%d)", edges_hidden);
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 0, 1000, 800, 1, 1);
    v.target = v3(1.5f, 1.5f, 0);
    v.dist = 10.0f;
    v.yaw = 0.0f;
    v.pitch = TL_PI * 0.5f - 0.01f;
    view3d_update(&v);
    float x, y;
    view3d_project(&v, m->co[5], &x, &y);
    int hit = edit_pick(&v, &s.objects[o], m, SELECT_VERTEX, x, y);
    CHECK(hit != 5, "o vértice oculto não é escolhido (%d)", hit);
    view3d_project(&v, v3(0.5f, 0.5f, 0), &x, &y);
    hit = edit_pick(&v, &s.objects[o], m, SELECT_FACE, x, y);
    CHECK(hit == -1, "nem uma face oculta (%d)", hit);
    edit_box_select(&v, &s.objects[o], m, SELECT_VERTEX, 0, 0, 1000, 800, SELOP_SET);
    uint32_t sel = 0;
    for (uint32_t i = 0; i < m->vert_count; i++) sel += m->vsel[i];
    CHECK(sel == m->vert_count - 1 && !m->vsel[5], "a caixa seleciona tudo menos o oculto (%u)", sel);
    mesh_select_all(m, true);
    mesh_hide_deselect(m);
    CHECK(!m->vsel[5], "Selecionar tudo deixa o oculto de fora");
    // undo snapshot and copy keep it
    MeshSnap* snap = mesh_snap_capture(m, NULL);
    n = mesh_reveal(m, true);
    CHECK(n == 5 && !mesh_hide_any(m) && m->vsel[5], "Alt+H mostra tudo, selecionado (%u)", n);
    mesh_snap_restore(m, snap);
    mesh_snap_free(snap);
    CHECK(mesh_vert_hidden(m, 5) && mesh_face_hidden(m, 0), "desfazer volta o que estava oculto");
    Mesh copy;
    memset(&copy, 0, sizeof copy);
    mesh_copy(&copy, m);
    CHECK(mesh_vert_hidden(&copy, 5) && mesh_face_hidden(&copy, 0), "a cópia leva o ocultar");
    mesh_free(&copy);
    // the .tlend keeps it (the ".hide_vert" attribute and the hidden faces)
    View3D vw;
    view3d_init(&vw);
    char err[256] = "";
    const char* path = "tlender_test_multiedit_hide.tlend";
    static Scene r;
    bool saved = scene_save_file(&s, &vw, path, err, sizeof err) && scene_load_file(&r, NULL, path, err, sizeof err);
    CHECK(saved && r.object_count > o && mesh_vert_hidden(me_mesh(&r, o), 5) && mesh_face_hidden(me_mesh(&r, o), 0),
          ".tlend: o ocultar volta ao abrir (%s)", err);
    if (saved) scene_clear(&r);
    remove(path);
    mesh_reveal(m, false);
    // face mode: a corner face hides with its corner vertex (no other face uses it)
    me_select_none(m);
    mesh_select_face(m, 0, true);
    n = mesh_hide(m, SELECT_FACE, false);
    CHECK(mesh_face_hidden(m, 0) && mesh_vert_hidden(m, 0) && !mesh_vert_hidden(m, 1) && !mesh_vert_hidden(m, 5),
          "modo face: a face e o vértice só dela");
    CHECK(!m->vsel[1] && !m->vsel[5], "modo face: os vértices da face oculta saem da seleção (G não os move)");
    mesh_select_all(m, true);
    mesh_hide_deselect(m);
    CHECK(!mesh_face_selected(m, 0), "uma face oculta nunca está selecionada");
    mesh_reveal(m, false);
    // Shift+H: everything but the selected face
    me_select_none(m);
    mesh_select_face(m, 4, true);
    mesh_hide(m, SELECT_FACE, true);
    faces_hidden = 0;
    for (uint32_t f = 0; f < m->face_count; f++) faces_hidden += mesh_face_hidden(m, f);
    CHECK(faces_hidden == 8 && !mesh_face_hidden(m, 4), "Shift+H isola a face selecionada (%d ocultas)", faces_hidden);
    mesh_reveal(m, false);
    // edge mode: the faces on both sides of the edge (1, 1)-(2, 1) hide, its vertices stay (other faces use them)
    me_select_none(m);
    m->vsel[5] = m->vsel[6] = true;
    mesh_hide(m, SELECT_EDGE, false);
    CHECK(mesh_face_hidden(m, 1) && mesh_face_hidden(m, 4) && !mesh_face_hidden(m, 0) && !mesh_vert_hidden(m, 5),
          "modo aresta: as duas faces da aresta");
    CHECK(!m->vsel[5] && !m->vsel[6], "modo aresta: a aresta oculta sai da seleção");
    eh = mesh_hidden_edges(m);
    uint32_t e56 = UINT32_MAX;
    for (uint32_t e = 0; e < m->edge_count; e++)
        if ((m->edges[e][0] == 5 && m->edges[e][1] == 6) || (m->edges[e][0] == 6 && m->edges[e][1] == 5)) e56 = e;
    CHECK(eh && e56 != UINT32_MAX && eh[e56], "a aresta entre as faces ocultas fica oculta");
    free(eh);
    mesh_reveal(m, false);
    scene_clear(&s);
}

static void test_multiedit_local_view(void) {
    printf("Vista local: só os objetos dela aparecem e são escolhidos nesta vista\n");
    static Scene s;
    scene_init_empty(&s);
    int a = scene_add_primitive(&s, PRIM_CUBE, v3(-3, 0, 0)), b = scene_add_primitive(&s, PRIM_CUBE, v3(3, 0, 0));
    scene_colls_update(&s);
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 0, 1000, 800, 1, 1);
    v.target = v3(0, 0, 0);
    v.dist = 14.0f;
    v.yaw = 0.0f;
    v.pitch = 0.3f;
    view3d_update(&v);
    float xb, yb;
    view3d_project(&v, object_world_pos(&s.objects[b]), &xb, &yb);
    CHECK(view3d_pick(&v, &s, xb, yb) == b, "fora da vista local: o cubo da direita é escolhido");
    v.local_bit = 1u << 3;
    s.objects[a].local_views = 1u << 3;
    CHECK(view3d_shows(&v, &s.objects[a]) && !view3d_shows(&v, &s.objects[b]), "a vista local mostra só o cubo dela");
    CHECK(view3d_pick(&v, &s, xb, yb) == -1, "o outro não é escolhido nela");
    View3D other = v;
    other.local_bit = 0;
    CHECK(view3d_shows(&other, &s.objects[b]), "outra vista mostra tudo");
    scene_deselect_all(&s);
    object_box_select(&v, &s, 0, 0, 1000, 800, SELOP_SET);
    CHECK(s.objects[a].selected && !s.objects[b].selected, "a caixa seleciona só os da vista local");
    scene_clear(&s);
}

// The slide direction on screen (app_hs.c's slide_axis): +1 goes to the side mesh_edge_slide_sides calls far0, whichever
// way the loop's edges run, so moving the mouse toward a side always slides there.
static void test_multiedit_slide(void) {
    printf("Deslizar arestas: o sentido segue o mouse com as arestas em sentidos opostos\n");
    static Scene s;
    for (int flip = 0; flip < 2; flip++) {
        scene_init_empty(&s);
        int o = me_grid(&s, 2, 1, v3(0, 0, 0));
        Mesh* m = me_mesh(&s, o);
        if (flip) { // the same strip with the middle column's vertices swapped: its edge runs the other way
            vec3 t = m->co[1];
            m->co[1] = m->co[4];
            m->co[4] = t;
            for (uint32_t l = 0; l < m->loop_count; l++) m->loops[l] = m->loops[l] == 1 ? 4 : (m->loops[l] == 4 ? 1 : m->loops[l]);
            mesh_rebuild(m);
        }
        me_select_none(m);
        uint32_t lo = flip ? 4 : 1, hi = flip ? 1 : 4; // the middle column: (1, 0) and (1, 1)
        m->vsel[lo] = m->vsel[hi] = true;
        vec3 f0, f1;
        bool h0, h1;
        bool ok = mesh_edge_slide_sides(m, lo, &f0, &h0, &f1, &h1);
        CHECK(ok && h0 && h1 && fabsf(f0.x - f1.x) > 1.5f, "%s: os dois lados do loop", flip ? "invertida" : "normal");
        // the screen axis as the app makes it (top view: x, y)
        float ax = ((f0.x - 1.0f) - (f1.x - 1.0f)) * 0.5f;
        float mouse_dx = 0.5f; // the mouse goes right
        float factor = mouse_dx * ax / (ax * ax);
        SlideParams sp = { factor, false, false, true };
        mesh_edge_slide(m, &sp);
        CHECK(m->co[lo].x > 1.4f && m->co[hi].x > 1.4f, "%s: o mouse para a direita leva o loop para a direita (x %.2f)",
              flip ? "invertida" : "normal", m->co[lo].x);
        scene_clear(&s);
    }
}

// Assign / Select / Deselect under the material slots (relatório #86: "no button to assign a material to an area"),
// and the render taking each face's slot.
static void test_multiedit_matslot(void) {
    printf("Slots de material no Modo Edição: Atribuir, Selecionar e Desmarcar\n");
    static Scene s;
    scene_init_empty(&s);
    int a = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Object* o = &s.objects[a];
    int red = scene_add_material(&s, "Vermelho"), blue = scene_add_material(&s, "Azul");
    while (o->slot_count < 2) object_add_slot(o);
    o->mat_slots[0] = red, o->mat_slots[1] = blue;
    Mesh* m = me_mesh(&s, a);
    me_select_none(m);
    CHECK(mesh_assign_slot_selected(m, 1) == 0, "Atribuir sem faces selecionadas: nada");
    mesh_select_face(m, 2, true);
    uint32_t rev = m->revision;
    uint32_t n = mesh_assign_slot_selected(m, 1);
    uint32_t in1 = 0;
    for (uint32_t f = 0; f < m->face_count; f++) in1 += m->face_mat[f] == 1;
    CHECK(n == 1 && m->face_mat[2] == 1 && in1 == 1 && m->revision != rev, "Atribuir: a face selecionada no slot 2, a malha refeita");
    CHECK(mesh_assign_slot_selected(m, 1) == 0, "Atribuir de novo: nada muda");
    me_select_none(m);
    uint32_t ns = mesh_select_slot(m, 1, true), sel = 0;
    for (uint32_t f = 0; f < m->face_count; f++) sel += mesh_face_selected(m, f);
    CHECK(ns == 1 && sel == 1 && mesh_face_selected(m, 2), "Selecionar: as faces do slot (%u)", sel);
    mesh_select_slot(m, 1, false);
    CHECK(!mesh_face_selected(m, 2), "Desmarcar: as faces do slot");
    // what the viewport and the renders read for each face (render.c: object_material of the face's slot)
    CHECK(object_material(o, m->face_mat[2]) == blue && object_material(o, m->face_mat[0]) == red,
          "a face atribuída usa o material do slot 2, as outras o do slot 1");
    scene_clear(&s);
}

static void test_multiedit_numfield(void) {
    printf("Campos numéricos: as setas < > e o passo de cada campo\n");
    CHECK(fabsf(ui_num_step_of_format("%.4f m") - 0.001f) < 1e-7f, "%%.4f passa de 0,001");
    CHECK(fabsf(ui_num_step_of_format("%.3f") - 0.01f) < 1e-7f, "%%.3f passa de 0,01");
    CHECK(ui_num_step_of_format("%.1f°") == 1.0f && ui_num_step_of_format("%d") == 1.0f, "%%.1f e %%d passam de 1");
    CHECK(fabsf(ui_num_step_of_format("%5.2f") - 0.1f) < 1e-7f && ui_num_step_of_format("%.1f%%") == 1.0f, "largura e %%%%");
    CHECK(ui_num_step_value(2, 1, 1, 0, 6, true) == 3 && ui_num_step_value(6, 1, 1, 0, 6, true) == 6, "inteiro: +1 e o limite");
    CHECK(ui_num_step_value(0, -1, 1, 0, 6, true) == 0 && ui_num_step_value(3, -1, 0.5, 0, 6, true) == 2, "inteiro: -1 de 1 em 1");
    CHECK(fabs(ui_num_step_value(0.25, 1, 0.01, 0, 1, false) - 0.26) < 1e-9 && ui_num_step_value(5, 1, 1, 0, 0, false) == 6,
          "float: o passo, sem limites quando mín = máx");
}

// Circle selection (C, sugestão #106): vertices inside the circle only, the edges it touches, erasing with SELOP_SUB,
// the objects whose origin is inside and the bones whose body crosses it.
static void test_multiedit_circle(void) {
    printf("Seleção circular (C): vértices, arestas, apagar, objetos e ossos\n");
    static Scene s;
    scene_init_empty(&s);
    int o = me_grid(&s, 6, 6, v3(0, 0, 0));
    Mesh* m = me_mesh(&s, o);
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 0, 1000, 800, 1, 1);
    v.target = v3(3.0f, 3.0f, 0);
    v.dist = 12.0f;
    v.yaw = 0.0f;
    v.pitch = TL_PI * 0.5f - 0.01f;
    view3d_update(&v);
    float cx, cy, nx, ny;
    view3d_project(&v, m->co[3 * 7 + 3], &cx, &cy); // (3, 3), the center
    view3d_project(&v, m->co[3 * 7 + 4], &nx, &ny); // (4, 3): one unit away on screen
    float unit = sqrtf((nx - cx) * (nx - cx) + (ny - cy) * (ny - cy));
    me_select_none(m);
    edit_circle_select(&v, &s.objects[o], m, SELECT_VERTEX, cx, cy, unit * 1.2f, SELOP_ADD);
    uint32_t sel = 0;
    for (uint32_t i = 0; i < m->vert_count; i++) sel += m->vsel[i];
    CHECK(sel == 5 && m->vsel[24] && m->vsel[25] && m->vsel[23] && m->vsel[17] && m->vsel[31] && !m->vsel[32],
          "raio de 1,2: o centro e os 4 vizinhos, sem as diagonais (%u)", sel);
    edit_circle_select(&v, &s.objects[o], m, SELECT_VERTEX, cx, cy, unit * 0.3f, SELOP_SUB);
    sel = 0;
    for (uint32_t i = 0; i < m->vert_count; i++) sel += m->vsel[i];
    CHECK(sel == 4 && !m->vsel[24], "Shift: apaga só o do centro (%u)", sel);
    me_select_none(m);
    edit_circle_select(&v, &s.objects[o], m, SELECT_EDGE, cx, cy, unit * 0.3f, SELOP_ADD);
    sel = 0;
    for (uint32_t i = 0; i < m->vert_count; i++) sel += m->vsel[i];
    CHECK(sel == 5 && m->vsel[24], "arestas: as 4 que tocam o círculo (%u vértices)", sel);
    me_select_none(m);
    edit_box_select(&v, &s.objects[o], m, SELECT_VERTEX, cx - unit * 1.2f, cy - unit * 1.2f, cx + unit * 1.2f, cy + unit * 1.2f, SELOP_SET);
    sel = 0;
    for (uint32_t i = 0; i < m->vert_count; i++) sel += m->vsel[i];
    CHECK(sel == 9, "a caixa continua quadrada depois do círculo (%u)", sel);
    // objects: the origin inside
    int far = scene_add_primitive(&s, PRIM_CUBE, v3(6, 6, 0));
    scene_colls_update(&s);
    scene_deselect_all(&s);
    float ox, oy;
    view3d_project(&v, object_world_pos(&s.objects[far]), &ox, &oy);
    object_circle_select(&v, &s, ox + unit * 0.5f, oy, unit * 0.8f, SELOP_ADD);
    CHECK(s.objects[far].selected && !s.objects[o].selected, "objetos: só o de origem dentro do círculo");
    // bones (Pose Mode): a long bone whose ends are outside, the circle over its middle
    Armature a;
    armature_init(&a);
    armature_add_bone(&a, "longo", v3(0, 3, 0), v3(6, 3, 0));
    armature_update(&a);
    Object ao = s.objects[o];
    ao.loc = v3(0, 0, 0);
    armature_select_all(&a, 1, false);
    bone_circle_select(&v, &ao, &a, false, cx, cy, unit * 0.5f, SELOP_ADD);
    CHECK(a.bones[0].select, "ossos: o círculo no meio do corpo seleciona");
    armature_free(&a);
    scene_clear(&s);
}

static void test_multiedit_all(void) {
    test_multiedit_circle();
    test_multiedit_loop();
    test_multiedit_xform();
    test_multiedit_pick();
    test_multiedit_cage();
    test_multiedit_hide();
    test_multiedit_local_view();
    test_multiedit_slide();
    test_multiedit_matslot();
    test_multiedit_numfield();
}

// bench-multiedit [side]: on a side x side grid, hiding a tenth of the faces and revealing them, the hidden edges, and
// the On Cage of a Subdivision (level 1) refreshed after the stage (the cage and the subdivided surface's map).
static int bench_multiedit(int side) {
    static Scene s;
    scene_init_empty(&s);
    double t = tl_time_seconds();
    int o = me_grid(&s, side, side, v3(0, 0, 0));
    Mesh* m = me_mesh(&s, o);
    printf("grade %d x %d: %u faces, %u triângulos (%.0f ms para montar)\n", side, side, m->face_count, m->tri_count,
           (tl_time_seconds() - t) * 1e3);
    double best_hide = 1e9, best_reveal = 1e9, best_edges = 1e9;
    for (int r = 0; r < 3; r++) {
        me_select_none(m);
        for (uint32_t v = 0; v < m->vert_count / 10; v++) m->vsel[v] = true;
        t = tl_time_seconds();
        mesh_hide(m, SELECT_FACE, false);
        best_hide = fmin(best_hide, tl_time_seconds() - t);
        t = tl_time_seconds();
        uint8_t* eh = mesh_hidden_edges(m);
        best_edges = fmin(best_edges, tl_time_seconds() - t);
        free(eh);
        t = tl_time_seconds();
        mesh_reveal(m, false);
        best_reveal = fmin(best_reveal, tl_time_seconds() - t);
    }
    printf("H (10%% das faces): %.1f ms, arestas ocultas: %.1f ms, Alt+H: %.1f ms\n", best_hide * 1e3, best_edges * 1e3,
           best_reveal * 1e3);
    int sub = mods_add(&s, o, MOD_SUBSURF);
    s.mods.items[sub].subsurf.quality = 1; // a grid has corners of one face: quality 3 would add limit levels
    s.mods.items[sub].flags |= MODF_EDITMODE;
    s.objects[o].in_edit = true;
    // without On Cage, the first evaluation with it (the map is built) and then with it while the vertices move
    double off = 1e9, first = 0.0, on = 1e9;
    for (int phase = 0; phase < 3; phase++) {
        if (phase) s.mods.items[sub].flags |= MODF_CAGE;
        else s.mods.items[sub].flags &= ~(uint32_t)MODF_CAGE;
        for (int r = 0; r < (phase == 1 ? 1 : 4); r++) {
            m->co[0].z += 0.001f; // the stage runs again
            mesh_update_positions(m);
            t = tl_time_seconds();
            scene_evaluate(&s, -1);
            double d = tl_time_seconds() - t;
            if (phase == 0) off = fmin(off, d);
            else if (phase == 1) first = d;
            else on = fmin(on, d);
        }
    }
    printf("Subdivision nível 1 no Modo Edição: %.1f ms sem On Cage; com: %.1f ms na 1ª avaliação (mapa: +%.1f ms), "
           "%.1f ms depois (+%.1f ms; %u vértices)\n",
           off * 1e3, first * 1e3, (first - off) * 1e3, on * 1e3, (on - off) * 1e3, m->cage_wco_count);
    scene_clear(&s);
    return 0;
}

// The UI test's scene: two cubes and a cylinder selected (the cylinder active), a third cube with a Subdivision on its
// cage, a 4 x 4 grid for hiding and loop cuts.
static int make_multiedit_scene(const char* path) {
    static Scene s;
    scene_init_default(&s);
    int b = scene_add_primitive(&s, PRIM_CUBE, v3(3, 0, 0)), c = scene_add_primitive(&s, PRIM_CYLINDER, v3(-3, 0, 0));
    int d = scene_add_primitive(&s, PRIM_CUBE, v3(0, 4, 0));
    int g = me_grid(&s, 4, 4, v3(-2, -6, 0));
    snprintf(s.objects[d].name, sizeof s.objects[d].name, "CuboJaula");
    snprintf(s.objects[g].name, sizeof s.objects[g].name, "Grade");
    int sub = mods_add(&s, d, MOD_SUBSURF);
    s.mods.items[sub].flags |= MODF_EDITMODE | MODF_CAGE;
    scene_deselect_all(&s);
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH && i != d && i != g) s.objects[i].selected = true;
    s.objects[b].selected = s.objects[c].selected = true;
    s.active = c;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    if (!ok) printf("erro: %s\n", err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

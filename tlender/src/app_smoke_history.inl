// The in-app test phases of the Maya mode's data items (plan block F2-11 part B), included at the end of app_smoke.c.
//
// TLENDER_SMOKE=mipivot (plan item MI31): rotate and scale pivots apart from the origin in the running program, by the
// functions the menu and the mouse call (no system input). A cylinder whose geometry sits off its origin: Object >
// Pivot > Center Pivot puts the pivot at the center of the geometry without moving the origin or the mesh; R 90 about
// Z (the transform the modal runs) turns it about the pivot and the origin stays; Affect Only Pivots + G moves the
// pivot and the object stays; Bake / Reset Pivot leave it in place; undo goes back to the scene without pivots. The
// Pivot submenu is drawn in a window. Ends "mipivot: OK" or "mipivot: FALHOU".
#include "object_pivot.h"

static float smh_mesh_moved(App* app, int obj, const vec3* before, uint32_t n) {
    const Object* o = &app->scene.objects[obj];
    const Mesh* m = &app->scene.meshes[o->mesh];
    mat4 w = object_matrix(o);
    float d = 0.0f;
    for (uint32_t i = 0; i < n && i < m->vert_count; i++) d = fmaxf(d, v3_len(v3_sub(mat4_mul_point(w, m->co[i]), before[i])));
    return d;
}

static vec3* smh_world(App* app, int obj, uint32_t* n) {
    const Object* o = &app->scene.objects[obj];
    const Mesh* m = &app->scene.meshes[o->mesh];
    mat4 w = object_matrix(o);
    vec3* out = malloc((m->vert_count + 1) * sizeof *out);
    for (uint32_t i = 0; out && i < m->vert_count; i++) out[i] = mat4_mul_point(w, m->co[i]);
    *n = m->vert_count;
    return out;
}

// The transform the modal applies, with its result given instead of read from the mouse (app_transform_begin saves the
// selection, xform_apply applies, app_transform_end confirms and pushes the undo step).
static void smh_transform(App* app, ModalMode mode, vec3 axis, float value) {
    static const char* labels[4] = { "", N_("Mover"), N_("Rotacionar"), N_("Escalar") };
    app_transform_begin(app, mode, labels[mode]);
    View3D* v = &app->view;
    if (v->modal == MODAL_NONE) return;
    v->xf_delta = v3(0, 0, 0);
    v->xf_rot = mat4_identity();
    v->xf_factor = 1.0f;
    v->xf_scale = v3(1, 1, 1);
    v->xf_axes = false;
    if (mode == MODAL_ROTATE) v->xf_rot = mat4_rot_axis(axis, value);
    else if (mode == MODAL_SCALE) v->xf_factor = value, v->xf_scale = v3(value, value, value);
    else v->xf_delta = v3_scale(axis, value);
    XformCtx c = app_xform_ctx(app);
    xform_apply(&app->xform, &c, v);
    app_transform_end(app, true);
}

static bool mipivot_step(App* app, int step) {
    static int stage, bad, obj, base_pos;
    Scene* s = &app->scene;
    if (stage == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        s->pivot_point = PIVOT_MEDIAN;
        app_add_primitive(app, PRIM_CYLINDER);
        obj = s->active;
        Mesh* m = obj >= 0 ? &s->meshes[s->objects[obj].mesh] : NULL;
        if (!m) {
            sm_log("mipivot: FALHOU (o cilindro não foi criado)");
            return false;
        }
        for (uint32_t i = 0; i < m->vert_count; i++) m->co[i] = v3_add(m->co[i], v3(3.0f, 0.0f, 1.0f)); // geometry off the origin
        mesh_rebuild(m);
        s->objects[obj].rot = v3(0.0f, 0.0f, 0.4f);
        scene_update_world(s);
        undo_push(app, "smoke: geometria fora da origem");
        stage = 1;
        return true;
    }
    if (stage == 1) { // the Pivot submenu drawn, then Center Pivot as its item runs it
        int drawn0 = ui_vp_pivot_menu_drawn();
        igSetNextWindowPos((ImVec2_c){ 40, 80 }, ImGuiCond_Always, (ImVec2_c){ 0, 0 });
        if (igBegin("smoke mipivot", NULL, ImGuiWindowFlags_AlwaysAutoResize)) ui_vp_pivot_items(app, true);
        igEnd();
        bool menu = ui_vp_pivot_menu_drawn() > drawn0;
        if (!menu) bad++;
        Object was = s->objects[obj];
        uint32_t n;
        vec3* before = smh_world(app, obj, &n);
        int pos = app->undo_pos;
        app_object_center_pivot(app);
        Object* o = &s->objects[obj];
        float moved = smh_mesh_moved(app, obj, before, n);
        const Mesh* m = &s->meshes[o->mesh];
        vec3 c = mat4_mul_point(object_matrix(o), v3_scale(v3_add(m->bmin, m->bmax), 0.5f));
        float off = v3_len(v3_sub(object_pivot_world(o, OBJ_PIVOT_ROTATE), c));
        bool same = memcmp(&o->loc, &was.loc, sizeof was.loc) == 0 && memcmp(&o->rot, &was.rot, sizeof was.rot) == 0;
        bool ok = menu && object_has_pivots(o) && moved < 1e-4f && off < 1e-4f && same && app->undo_pos == pos + 1;
        if (!ok) bad++;
        sm_log("mipivot: submenu Pivô desenhado; Centralizar pivô: pivô a %.5f do centro da geometria, malha mexeu %.6f, translate e rotate iguais, 1 passo de desfazer%s",
               off, moved, ok ? "" : "  ERRADO");
        free(before);
        stage = 2;
        return true;
    }
    if (stage == 2) { // R 90 about Z: about the pivot, the origin stays
        Object* o = &s->objects[obj];
        vec3 loc0 = o->loc, pv = object_pivot_world(o, OBJ_PIVOT_ROTATE);
        uint32_t n;
        vec3* before = smh_world(app, obj, &n);
        smh_transform(app, MODAL_ROTATE, v3(0, 0, 1), TL_DEG2RAD(90.0f));
        o = &s->objects[obj];
        vec3* after = smh_world(app, obj, &n);
        mat4 r = mat4_rot_axis(v3(0, 0, 1), TL_DEG2RAD(90.0f));
        float worst = 0.0f;
        for (uint32_t i = 0; before && after && i < n; i++)
            worst = fmaxf(worst, v3_len(v3_sub(after[i], v3_add(pv, mat4_mul_dir(r, v3_sub(before[i], pv))))));
        float loc_moved = v3_len(v3_sub(o->loc, loc0));
        bool ok = worst < 1e-3f && loc_moved < 1e-4f && fabsf(o->rot.z - (0.4f + TL_DEG2RAD(90.0f))) < 1e-4f;
        if (!ok) bad++;
        sm_log("mipivot: R 90 em Z girou em torno do pivô (erro %.6f), a origem mexeu %.6f%s", worst, loc_moved, ok ? "" : "  ERRADO");
        free(before);
        free(after);
        stage = 3;
        return true;
    }
    if (stage == 3) { // Affect Only Pivots + G 2 in Y: the pivot moves, the object stays
        Object* o = &s->objects[obj];
        app_object_affect_origins(app, true);
        app_object_affect_pivots(app, true);
        bool exclusive = app->affect_pivots && !app->affect_origins;
        mat4 w0 = object_matrix(o);
        vec3 pv = object_pivot_world(o, OBJ_PIVOT_ROTATE);
        smh_transform(app, MODAL_GRAB, v3(0, 1, 0), 2.0f);
        o = &s->objects[obj];
        float wd = 0.0f;
        mat4 w1 = object_matrix(o);
        for (int k = 0; k < 16; k++) wd = fmaxf(wd, fabsf(w1.m[k] - w0.m[k]));
        float pd = v3_len(v3_sub(object_pivot_world(o, OBJ_PIVOT_ROTATE), v3_add(pv, v3(0, 2, 0))));
        app_object_affect_pivots(app, false);
        bool ok = exclusive && wd < 1e-4f && pd < 1e-4f && !app->affect_pivots;
        if (!ok) bad++;
        sm_log("mipivot: Afetar só os pivôs (desliga Afetar só as origens) + G 2 em Y: o pivô andou (erro %.6f), o objeto não (%.6f)%s", pd, wd,
               ok ? "" : "  ERRADO");
        stage = 4;
        return true;
    }
    if (stage == 4) { // Bake and Reset: nothing moves; undo back to before the cylinder
        Object* o = &s->objects[obj];
        mat4 w0 = object_matrix(o);
        app_object_bake_pivot(app);
        bool baked = v3_len(o->rot_pivot_t) == 0.0f && v3_len(o->scale_pivot_t) == 0.0f;
        app_object_reset_pivot(app);
        mat4 w1 = object_matrix(o);
        float wd = 0.0f;
        for (int k = 0; k < 16; k++) wd = fmaxf(wd, fabsf(w1.m[k] - w0.m[k]));
        bool ok = baked && !object_has_pivots(o) && wd < 1e-4f;
        if (!ok) bad++;
        sm_log("mipivot: Assar pivô e Zerar pivô: o objeto não se move (%.6f)%s", wd, ok ? "" : "  ERRADO");
        app_undo_goto(app, base_pos);
        bool back = s->object_count == 0 || s->active != obj || obj >= s->object_count || !object_has_pivots(&s->objects[obj]);
        if (!back) bad++;
        sm_log("mipivot: desfeito até antes do cilindro%s", back ? "" : "  ERRADO");
        sm_log(bad ? "mipivot: FALHOU (%d coisa(s) fora do esperado)" : "mipivot: OK (%d coisa(s) fora do esperado)", bad);
        stage = 0;
        return false;
    }
    (void)step;
    return false;
}

// TLENDER_SMOKE=mihist (plan item MI29): construction history in the running program, by the functions the menus,
// the operators and the history window call (no system input). Construction History on; Add > Cylinder makes
// polyCylinder1; in Edit Mode the top cap's Inset and Extrude along normals (app_hs_run, the code of the menu items) make
// two nodes; the window is drawn; the cylinder's radius 1 -> 2 redoes them (the extruded top still 0.5 above the cap,
// the inset ring inside the new radius), one undo step; undo brings radius 1 back; Delete History takes the history and
// leaves the mesh; undo back to before the cylinder, Construction History off as it was. Ends "mihist: OK" / "FALHOU".
#include "history.h"

static bool mihist_step(App* app, int step) {
    static int stage, bad, obj, base_pos;
    static bool was_on;
    Scene* s = &app->scene;
    (void)step;
    if (stage == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        was_on = app->construction_history;
        app_history_toggle(app, true);
        app_add_primitive(app, PRIM_CYLINDER);
        obj = s->active;
        MeshHistory* h = app_history_active(app);
        char name[48] = "";
        if (h) history_node_name(h, -1, name, sizeof name);
        bool ok = h && h->count == 0 && strncmp(name, "polyCylinder", 12) == 0;
        if (!ok) bad++;
        sm_log("mihist: histórico ligado, Adicionar > Cilindro: nó %s%s", name, ok ? "" : "  ERRADO");
        stage = 1;
        return true;
    }
    if (stage == 1) { // Edit Mode: the top cap, Inset 0.2, Extrude along normals 0.5
        app_set_mode(app, MODE_EDIT);
        app_set_select_mode(app, SELECT_FACE);
        Mesh* m = app_edit_mesh(app);
        bool ok = m != NULL;
        if (m) {
            uint32_t top = UINT32_MAX;
            for (uint32_t f = 0; f < m->face_count; f++)
                if (m->face_size[f] == 32 && mesh_face_center(m, f).z > 0.0f) top = f;
            memset(m->vsel, 0, sizeof *m->vsel * m->vert_count);
            for (uint32_t k = 0; top != UINT32_MAX && k < 32; k++) m->vsel[m->loops[m->face_start[top] + k]] = true;
            mesh_rebuild(m);
            HsCall in;
            memset(&in, 0, sizeof in);
            in.op = HSOP_INSET;
            inset_params_default(&in.p.inset);
            in.p.inset.thickness = 0.2f;
            ok = top != UINT32_MAX && app_hs_run(app, &in) != 0;
            HsCall ex;
            memset(&ex, 0, sizeof ex);
            ex.op = HSOP_EXTRUDE_NORMALS;
            ex.p.shrink.value = 0.5f;
            ok = ok && app_hs_run(app, &ex) != 0;
        }
        MeshHistory* h = app_history_active(app);
        char n0[48] = "", n1[48] = "";
        if (h && h->count >= 2) history_node_name(h, 0, n0, sizeof n0), history_node_name(h, 1, n1, sizeof n1);
        ok = ok && h && h->count == 2 && !h->broken;
        if (!ok) bad++;
        sm_log("mihist: Modo Edição, Inset e Extrudar ao longo das normais na tampa: %d nós (%s, %s)%s", h ? h->count : -1, n0, n1,
               ok ? "" : "  ERRADO");
        app_set_mode(app, MODE_OBJECT);
        app->show_history = true; // Object > Construction History > History Nodes...
        stage = 2;
        return true;
    }
    if (stage == 2) { // the window drew last frame; the radius 1 -> 2, as its field does
        bool drawn = ui_history_window_drawn() > 0;
        MeshHistory* h = app_history_active(app);
        int pos = app->undo_pos;
        bool ok = drawn && h != NULL;
        if (h) {
            h->prim.radius = 2.0f;
            ok = ok && app_history_redo(app, N_("Mudar histórico de construção"), true);
        }
        const Mesh* m = obj >= 0 && obj < s->object_count ? &s->meshes[s->objects[obj].mesh] : NULL;
        int bottom = 0, top = 0;
        float inner = 0.0f;
        for (uint32_t v = 0; m && v < m->vert_count; v++) {
            float r = hypotf(m->co[v].x, m->co[v].y);
            if (fabsf(m->co[v].z + 1.0f) < 1e-4f && fabsf(r - 2.0f) < 1e-4f) bottom++;
            if (fabsf(m->co[v].z - 1.5f) < 1e-4f) top++, inner = fmaxf(inner, r);
        }
        ok = ok && bottom == 32 && top == 32 && inner < 2.0f && inner > 1.5f && app->undo_pos == pos + 1;
        if (!ok) bad++;
        sm_log("mihist: janela desenhada; raio 1 -> 2: %d vértices da base no raio 2, a face extrudada em z = 1,5 (%d vértices, raio %.3f), 1 passo de desfazer%s",
               bottom, top, inner, ok ? "" : "  ERRADO");
        stage = 3;
        return true;
    }
    if (stage == 3) { // undo: radius 1 again; Delete History
        app_undo(app);
        MeshHistory* h = app_history_active(app);
        bool back = h && h->prim.radius == 1.0f;
        const Mesh* m = &s->meshes[s->objects[obj].mesh];
        float rmax = 0.0f;
        for (uint32_t v = 0; v < m->vert_count; v++) rmax = fmaxf(rmax, hypotf(m->co[v].x, m->co[v].y));
        back = back && fabsf(rmax - 1.0f) < 1e-4f;
        if (!back) bad++;
        sm_log("mihist: desfazer volta o raio 1 (malha e nó)%s", back ? "" : "  ERRADO");
        uint32_t verts = m->vert_count;
        scene_select_only(s, obj);
        app_object_delete_history(app, false, false);
        bool gone = !app_history_active(app) && s->meshes[s->objects[obj].mesh].vert_count == verts;
        if (!gone) bad++;
        sm_log("mihist: Excluir histórico tira o histórico e deixa a malha (%u vértices)%s", verts, gone ? "" : "  ERRADO");
        app->show_history = false;
        app_undo_goto(app, base_pos);
        app_history_toggle(app, was_on);
        bool clean = app->construction_history == was_on;
        if (!clean) bad++;
        sm_log(bad ? "mihist: FALHOU (%d coisa(s) fora do esperado)" : "mihist: OK (%d coisa(s) fora do esperado)", bad);
        stage = 0;
        return false;
    }
    return false;
}

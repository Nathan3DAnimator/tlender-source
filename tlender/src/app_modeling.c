// Modeling in the app: the Weighted Normal of the selected meshes, face strengths, the material slots' faces (Assign /
// Select / Deselect), loop selection (Alt+click, Select Loops) and the UV map (add / remove).
#include <stdio.h>

#include "app.h"
#include "edit.h"
#include "i18n.h"
#include "mesh_hide.h"
#include "mesh_select.h"

// Each selected mesh once (a mesh shared by two objects counts once); Edit Mode: the edited mesh.
static int selected_meshes(App* app, Mesh** out, int cap) {
    Mesh* em = app_edit_mesh(app);
    if (em) {
        out[0] = em;
        return 1;
    }
    Scene* s = &app->scene;
    int n = 0;
    for (int i = 0; i < s->object_count && n < cap; i++) {
        const Object* o = &s->objects[i];
        if (!o->selected || o->type != OBJ_MESH || o->mesh < 0) continue;
        Mesh* m = &s->meshes[o->mesh];
        bool seen = false;
        for (int k = 0; k < n && !seen; k++) seen = out[k] == m;
        if (!seen) out[n++] = m;
    }
    return n;
}

bool app_wnormal_active(App* app) {
    Mesh* em = app_edit_mesh(app);
    if (em) return em->wn.on;
    const Scene* s = &app->scene;
    if (s->active < 0 || s->active >= s->object_count) return false;
    const Object* o = &s->objects[s->active];
    return o->type == OBJ_MESH && o->mesh >= 0 && s->meshes[o->mesh].wn.on;
}

void app_wnormal_toggle(App* app) {
    Mesh* list[256];
    int n = selected_meshes(app, list, 256);
    if (!n) {
        app_set_status(app, TR("Selecione uma malha"));
        return;
    }
    bool all_on = true;
    for (int k = 0; k < n; k++) all_on = all_on && list[k]->wn.on;
    for (int k = 0; k < n; k++) { // added with Blender's defaults; removed when every selected mesh has it
        MeshWeightedNormal wn = list[k]->wn;
        if (!all_on && !wn.on) mesh_wnormal_defaults(&wn);
        wn.on = !all_on;
        mesh_set_wnormal(list[k], &wn);
    }
    undo_push(app, all_on ? N_("Remover Weighted Normal") : N_("Weighted Normal"));
    app_set_status(app, all_on ? TR("Weighted Normal removido") : TR("Weighted Normal: normais ponderadas pela área das faces"));
}

void app_face_strength(App* app, MeshFaceStrength strength) {
    EDIT_EACH_RETURN(app, true, app_face_strength(app, strength));
    Mesh* m = app_edit_mesh(app);
    if (!m) return;
    if (!mesh_selected_face_count(m)) {
        app_set_status(app, TR("Selecione faces"));
        return;
    }
    uint32_t n = mesh_set_face_strength_selected(m, strength);
    if (n) undo_push(app, N_("Força da face"));
    if (!m->wn.on || !m->wn.face_influence)
        app_set_status(app, TR("A força das faces vale no Weighted Normal com Influência da face"));
}

void app_material_slot_faces(App* app, MatSlotOp op) {
    EDIT_EACH_RETURN(app, true, app_material_slot_faces(app, op));
    Mesh* m = app_edit_mesh(app);
    Scene* s = &app->scene;
    if (!m || !m->face_mat || s->active < 0 || s->active >= s->object_count) return;
    const Object* o = &s->objects[s->active];
    int slot = o->active_slot;
    if (slot < 0 || slot >= o->slot_count) {
        app_set_status(app, TR("Adicione um slot de material"));
        return;
    }
    if (op == MATSLOT_ASSIGN) {
        if (!mesh_selected_face_count(m)) {
            app_set_status(app, TR("Selecione faces"));
            return;
        }
        if (mesh_assign_slot_selected(m, slot)) undo_push(app, N_("Atribuir slot de material"));
        return;
    }
    if (mesh_select_slot(m, slot, op == MATSLOT_SELECT))
        undo_push(app, op == MATSLOT_SELECT ? N_("Selecionar faces do material") : N_("Desmarcar faces do material"));
}

bool app_loop_select_click(App* app, float mx, float my, bool ring, int op) {
    if (app_edit_multi(app)) { // the object with the nearest edge; replacing the selection clears the others'
        Scene* s = &app->scene;
        int best = -1;
        float bd = 1e30f;
        for (int k = 0; k < app->edit_count; k++) {
            int i = app->edit_objects[k];
            Object* oi = &s->objects[i];
            if (oi->type != OBJ_MESH || oi->mesh < 0 || !oi->visible) continue;
            float d = edit_pick_distance(&app->view, oi, &s->meshes[oi->mesh], SELECT_EDGE, mx, my);
            if (d < bd) bd = d, best = i;
        }
        if (best < 0) return false;
        if (op == LOOPSEL_SET)
            for (int k = 0; k < app->edit_count; k++) {
                Object* oi = &s->objects[app->edit_objects[k]];
                if (app->edit_objects[k] == best || oi->type != OBJ_MESH || oi->mesh < 0) continue;
                mesh_select_all(&s->meshes[oi->mesh], false);
                s->meshes[oi->mesh].overlay_dirty = true;
            }
        app_edit_set_active(app, best);
    }
    Mesh* m = app_edit_mesh(app);
    Object* o = app_mode_object(app);
    if (!m || !o) return false;
    // the nearest edge under the mouse, in every select mode (Blender's EDBM_edge_find_nearest)
    int e = edit_pick(&app->view, o, m, SELECT_EDGE, mx, my);
    if (e < 0) return false;
    bool r = mesh_select_loop_click(m, (uint32_t)e, app->select_mode, ring, (LoopSelectOp)op);
    mesh_hide_deselect(m);
    return r;
}

void app_select_loops(App* app, int which) {
    EDIT_EACH_RETURN(app, true, app_select_loops(app, which));
    Mesh* m = app_edit_mesh(app);
    if (!m) return;
    uint32_t n = 0;
    switch (which) {
    case 0: n = mesh_select_loops(m, false); break;
    case 1: n = mesh_select_loops(m, true); break;
    case 2: n = mesh_select_loop_inner_region(m, false); break;
    case 3:
        n = mesh_select_boundary_loop(m);
        if (n && app->select_mode == SELECT_FACE) app_set_select_mode(app, SELECT_EDGE); // as Blender
        break;
    default: return;
    }
    mesh_hide_deselect(m);
    if (!n && which <= 1 && !mesh_selected_edge_count(m)) app_set_status(app, TR("Selecione arestas"));
    else if (!n && which == 2) app_set_status(app, TR("Selecione um loop de arestas fechado"));
    else if (!n && which == 3) app_set_status(app, TR("Selecione faces"));
}

void app_uv_map_add(App* app, Mesh* m) {
    if (!m || !mesh_uv_map_add(m, NULL)) return;
    undo_push(app, N_("Adicionar mapa UV"));
}

void app_uv_map_remove(App* app, Mesh* m) {
    if (!m || !mesh_uv_map_remove(m)) return;
    undo_push(app, N_("Remover mapa UV"));
}

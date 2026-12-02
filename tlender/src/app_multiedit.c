// Multi-object Edit Mode (Blender 2.8+): Tab with several meshes (or curves, or armatures) selected puts all of them in
// Edit Mode. App.edit_objects is the list, edit_object the active one; EDIT_EACH runs an operator on each with one undo
// step; app_edit_object_at finds the object whose element is under the mouse (the click, Loop Cut, Knife).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "curve_edit.h"
#include "edit.h"

static const void* object_data(const Scene* s, const Object* o) {
    if (o->type == OBJ_MESH && o->mesh >= 0) return &s->meshes[o->mesh];
    const Curve* cu = object_curve_c(s, o);
    if (cu) return cu;
    return object_armature_c(s, o);
}

void app_edit_sync_flags(App* app) {
    Scene* s = &app->scene;
    for (int i = 0; i < s->object_count; i++) s->objects[i].in_edit = false;
    if (app->mode != MODE_EDIT) return;
    for (int k = 0; k < app->edit_count; k++) {
        int i = app->edit_objects[k];
        if (i >= 0 && i < s->object_count) s->objects[i].in_edit = true;
    }
}

void app_edit_set_list(App* app, const int* objects, int count) {
    Scene* s = &app->scene;
    app->edit_count = 0;
    for (int k = 0; k < count && app->edit_count < TL_MAX_EDIT_OBJECTS; k++) {
        int i = objects[k];
        if (i < 0 || i >= s->object_count) continue;
        const void* d = object_data(s, &s->objects[i]);
        bool dup = false;
        for (int j = 0; j < app->edit_count && !dup; j++) {
            const Object* other = &s->objects[app->edit_objects[j]];
            dup = app->edit_objects[j] == i || (d && object_data(s, other) == d); // a mesh shared by two objects: once
        }
        if (!dup) app->edit_objects[app->edit_count++] = i;
    }
    app_edit_sync_flags(app);
}

bool app_in_edit(const App* app, int object) {
    if (app->mode == MODE_OBJECT || object < 0) return false;
    for (int k = 0; k < app->edit_count; k++)
        if (app->edit_objects[k] == object) return true;
    return object == app->edit_object;
}

bool app_edit_multi(const App* app) { return app->mode == MODE_EDIT && app->edit_count > 1; }

bool app_edit_object_has_selection(App* app, int object) {
    Scene* s = &app->scene;
    if (object < 0 || object >= s->object_count) return false;
    const Object* o = &s->objects[object];
    if (o->type == OBJ_MESH && o->mesh >= 0) {
        const Mesh* m = &s->meshes[o->mesh];
        for (uint32_t v = 0; v < m->vert_count; v++)
            if (m->vsel[v]) return true;
        return false;
    }
    Curve* cu = object_curve(s, (Object*)o);
    if (cu) {
        for (int sp = 0; sp < cu->spline_count; sp++)
            for (int i = 0; i < cu->splines[sp].count; i++)
                if (cu->splines[sp].pts[i].sel) return true;
        return false;
    }
    const Armature* a = object_armature_c(s, o);
    if (a) {
        for (int b = 0; b < a->bone_count; b++)
            if (a->bones[b].select || a->bones[b].select_head || a->bones[b].select_tail) return true;
        return false;
    }
    return false;
}

bool app_edit_each_wanted(const App* app) { return app_edit_multi(app) && app->each_depth == 0; }

bool app_edit_each_defer_undo(App* app, const char* label) {
    if (app->each_depth <= 0) return false;
    snprintf(app->each_undo, sizeof app->each_undo, "%s", label);
    app->each_undo_pending = true;
    return true;
}

EditEach app_edit_each_begin(App* app, bool skip_unselected) {
    EditEach e;
    memset(&e, 0, sizeof e);
    e.k = -1;
    e.active = app->edit_object;
    if (!app_edit_each_wanted(app)) { // once, with what is there
        e.list[e.n++] = app->edit_object;
        return e;
    }
    // the others first, the active one last (its status message and results stay)
    for (int k = 0; k < app->edit_count; k++) {
        int i = app->edit_objects[k];
        if (i == app->edit_object) continue;
        if (skip_unselected && !app_edit_object_has_selection(app, i)) continue;
        e.list[e.n++] = i;
    }
    if (!skip_unselected || e.n == 0 || app_edit_object_has_selection(app, app->edit_object)) e.list[e.n++] = app->edit_object;
    e.real = true;
    app->each_depth++;
    app->each_undo_pending = false;
    return e;
}

bool app_edit_each_next(App* app, EditEach* e) {
    if (e->done) return false;
    int next = e->k + 1;
    if (e->real && app->mode != MODE_EDIT) next = e->n; // an operator left the mode: the loop ends
    if (next < e->n) {
        e->k = next;
        if (e->real) app->edit_object = e->list[next];
        return true;
    }
    e->done = true;
    if (e->real) {
        app->each_depth--;
        if (app->mode == MODE_EDIT && app_in_edit(app, e->active)) app->edit_object = e->active;
        if (app->each_undo_pending) {
            app->each_undo_pending = false;
            undo_push(app, app->each_undo);
        }
    }
    return false;
}

void app_edit_set_active(App* app, int object) {
    if (object < 0 || !app_in_edit(app, object)) return;
    app->edit_object = object;
    app->scene.active = object;
}

int app_edit_object_at(App* app, float mx, float my) {
    Scene* s = &app->scene;
    if (app->mode != MODE_EDIT) return -1;
    if (app->edit_count <= 1) return app->edit_object;
    int best = -1;
    float best_d = 1e30f;
    for (int k = 0; k < app->edit_count; k++) {
        int i = app->edit_objects[k];
        Object* o = &s->objects[i];
        if (!o->visible) continue;
        float d = 1e30f;
        if (o->type == OBJ_MESH && o->mesh >= 0) {
            d = edit_pick_distance(&app->view, o, &s->meshes[o->mesh], app->select_mode, mx, my);
        } else if (object_armature(s, o)) { // a joint or bone under the mouse: the active armature first
            int part;
            if (bone_pick(s, &app->view, o, object_armature(s, o), true, mx, my, 10.0f * app->ui_scale, &part) >= 0)
                d = i == app->edit_object ? 0.0f : 1.0f;
        } else if (object_curve(s, o)) {
            Curve* cu = object_curve(s, o);
            int sp, pi, part;
            float r = 12.0f * (app->ui_scale > 0.0f ? app->ui_scale : 1.0f);
            if (curve_pick(cu, object_matrix(o), &app->view, app->curve_handles, mx, my, r, &sp, &pi, &part)) {
                float sx, sy;
                const CurvePoint* p = &cu->splines[sp].pts[pi];
                vec3 at = part == CURVE_PART_H1 ? p->h1 : (part == CURVE_PART_H2 ? p->h2 : p->co);
                if (view3d_project(&app->view, mat4_mul_point(object_matrix(o), at), &sx, &sy)) d = hypotf(sx - mx, sy - my);
            }
        }
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    return best;
}

bool app_edit_counts(App* app, EditCounts* c) {
    memset(c, 0, sizeof *c);
    Scene* s = &app->scene;
    if (app->mode != MODE_EDIT || app->edit_object < 0 || app->edit_object >= s->object_count) return false;
    if (s->objects[app->edit_object].type != OBJ_MESH) return false;
    for (int k = 0; k < app->edit_count; k++) {
        const Object* o = &s->objects[app->edit_objects[k]];
        if (o->type != OBJ_MESH || o->mesh < 0) continue;
        const Mesh* m = &s->meshes[o->mesh];
        uint32_t sv, se, sf;
        mesh_selection_counts(m, &sv, &se, &sf);
        c->sel_verts += sv, c->sel_edges += se, c->sel_faces += sf;
        c->verts += m->vert_count, c->edges += m->edge_count, c->faces += m->face_count, c->tris += m->tri_count;
    }
    return true;
}

void app_edit_each_frame(App* app) {
    if (app->each_depth == 0) return;
    app->each_depth = 0; // a loop body returned or broke out: its undo step still goes in
    if (app->mode == MODE_EDIT && app_in_edit(app, app->scene.active)) app->edit_object = app->scene.active; // the active one again
    if (app->each_undo_pending) {
        app->each_undo_pending = false;
        undo_push(app, app->each_undo);
    }
}

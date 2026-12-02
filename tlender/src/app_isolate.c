// Isolating (Blender's ways to look at a part alone): Local View of the selected objects in a 3D view (Numpad /, the
// view comes back as it was), hiding the selection or the rest in Edit Mode (H / Shift+H / Alt+H for mesh elements,
// curve points and bones) and the objects that aren't selected in Object Mode (Shift+H).
#include <float.h>

#include "app.h"
#include "curve_edit.h"
#include "mesh_hide.h"

static void grow(vec3* lo, vec3* hi, vec3 p) {
    *lo = v3(fminf(lo->x, p.x), fminf(lo->y, p.y), fminf(lo->z, p.z));
    *hi = v3(fmaxf(hi->x, p.x), fmaxf(hi->y, p.y), fmaxf(hi->z, p.z));
}

// The world box of an object (its mesh's corners, else its origin).
static void object_bounds(const Scene* s, const Object* o, vec3* lo, vec3* hi) {
    mat4 w = object_matrix(o);
    if (object_has_mesh(o)) {
        const Mesh* m = object_eval_mesh(s, o);
        if (m && m->vert_count) {
            for (int k = 0; k < 8; k++) {
                vec3 c = v3(k & 1 ? m->bmax.x : m->bmin.x, k & 2 ? m->bmax.y : m->bmin.y, k & 4 ? m->bmax.z : m->bmin.z);
                grow(lo, hi, mat4_mul_point(w, c));
            }
            return;
        }
    }
    grow(lo, hi, object_world_pos(o));
}

bool app_local_view_toggle(App* app) {
    Scene* s = &app->scene;
    View3D* v = &app->view;
    int slot = app->active_view;
    if (slot < 0 || slot >= 32) return false;
    uint32_t bit = 1u << slot;
    if (v->local_bit) { // leave: every object shows again, the view as it was
        for (int i = 0; i < s->object_count; i++) s->objects[i].local_views &= ~v->local_bit;
        v->local_bit = 0;
        v->target = v->local_target;
        v->dist = v->local_dist;
        v->yaw = v->local_yaw;
        v->pitch = v->local_pitch;
        v->ortho = v->local_ortho;
        view3d_update(v);
        app_set_status(app, "%s", TR("Vista local: desligada"));
        return true;
    }
    // the objects in the mode (Edit Mode: all of them), else the selected visible ones
    vec3 lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        bool in = app->mode == MODE_OBJECT ? o->selected && o->visible : app_in_edit(app, i) || i == app->edit_object;
        o->local_views &= ~bit;
        if (!in) continue;
        o->local_views |= bit;
        object_bounds(s, o, &lo, &hi);
        n++;
    }
    if (!n) {
        app_set_status(app, "%s", TR("Vista local: selecione objetos"));
        return false;
    }
    v->local_target = v->target;
    v->local_dist = v->dist;
    v->local_yaw = v->yaw;
    v->local_pitch = v->pitch;
    v->local_ortho = v->ortho;
    v->local_bit = bit;
    view3d_frame_bounds(v, lo, hi);
    view3d_update(v);
    app_set_status(app, TR("Vista local: %d objeto(s)"), n);
    return true;
}

// Edit Mode: H (unselected false) / Shift+H (true) on every object in the mode; Alt+H shows everything again, selected.
void app_edit_hide(App* app, bool unselected) {
    if (app->mode != MODE_EDIT) return;
    EDIT_EACH_RETURN(app, false, app_edit_hide(app, unselected));
    Mesh* m = app_edit_mesh(app);
    if (m) {
        if (mesh_hide(m, app->select_mode, unselected)) undo_push(app, unselected ? N_("Ocultar não selecionados") : N_("Ocultar"));
        return;
    }
    Curve* cu = app_edit_curve(app);
    if (cu) {
        int n = 0;
        for (int sp = 0; sp < cu->spline_count; sp++)
            for (int i = 0; i < cu->splines[sp].count; i++) {
                CurvePoint* p = &cu->splines[sp].pts[i];
                if (p->hide || curve_point_selected(p) == unselected) continue;
                p->hide = true;
                p->sel = 0;
                n++;
            }
        if (n) {
            curve_changed(cu);
            undo_push(app, unselected ? N_("Ocultar não selecionados") : N_("Ocultar"));
        }
        return;
    }
    if (app_edit_armature(app)) app_bones_hide(app, true, unselected);
}

void app_edit_reveal(App* app) {
    if (app->mode != MODE_EDIT) return;
    EDIT_EACH_RETURN(app, false, app_edit_reveal(app));
    Mesh* m = app_edit_mesh(app);
    if (m) {
        if (mesh_reveal(m, true)) undo_push(app, N_("Reexibir ocultos"));
        return;
    }
    Curve* cu = app_edit_curve(app);
    if (cu) {
        int n = 0;
        for (int sp = 0; sp < cu->spline_count; sp++)
            for (int i = 0; i < cu->splines[sp].count; i++) {
                CurvePoint* p = &cu->splines[sp].pts[i];
                if (!p->hide) continue;
                p->hide = false;
                p->sel = cu->splines[sp].type == CURVE_BEZIER ? CURVE_SEL_ALL : CURVE_SEL_KNOT; // revealed: selected
                n++;
            }
        if (n) {
            curve_changed(cu);
            undo_push(app, N_("Reexibir ocultos"));
        }
        return;
    }
    if (app_edit_armature(app)) app_bones_hide(app, false, false);
}

// Object Mode: Shift+H hides every visible object that isn't selected (Blender's hide_view_set unselected).
void app_hide_unselected_objects(App* app) {
    Scene* s = &app->scene;
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (o->selected || o->hide || !o->visible) continue;
        o->hide = true;
        n++;
    }
    if (n) undo_push(app, N_("Ocultar não selecionados"));
}

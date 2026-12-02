// Mesh picking in the app: the hovered region, clicks that select the control under the mouse, the animator's switch
// and the rigger's operators (Detect Controls, faces assigned by hand).
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "edit.h"
#include "i18n.h"
#include "meshpick.h"

bool app_mesh_pick_active(App* app) {
    if (!app->mesh_pick_on || app->mode != MODE_POSE) return false;
    const Armature* a = app_pose_armature(app);
    return a && a->mesh_pick;
}

static MeshPick* mesh_pick(App* app) {
    if (!app->mesh_pick) app->mesh_pick = calloc(1, sizeof *app->mesh_pick);
    return app->mesh_pick;
}

void app_mesh_pick_free(App* app) {
    if (!app->mesh_pick) return;
    meshpick_free(app->mesh_pick);
    free(app->mesh_pick);
    app->mesh_pick = NULL;
}

void app_mesh_pick_toggle(App* app) {
    Armature* a = app_pose_armature(app);
    // from what the button shows: a gray button (the rig doesn't use it yet) turns it on
    app->mesh_pick_on = a ? !app_mesh_pick_shown_on(app) : !app->mesh_pick_on;
    app->pick_hover_valid = false;
    // One switch for the animator: turning it on also turns it on in a rig that doesn't use it yet, so the button
    // shows blue exactly when clicking the mesh picks bones (and gray when it doesn't)
    if (app->mesh_pick_on && a && !a->mesh_pick) {
        a->mesh_pick = true;
        undo_push(app, N_("Seleção pela malha"));
    }
    app_set_status(app, app->mesh_pick_on ? TR("Seleção pela malha: ligada") : TR("Seleção pela malha: desligada"));
}

bool app_mesh_pick_shown_on(App* app) {
    const Armature* a = app_pose_armature(app);
    return app->mesh_pick_on && a && a->mesh_pick;
}

// A visible bone under the mouse wins over the mesh: drawn over it (In Front, Bones over the mesh), or in front of
// the mesh's surface there.
static bool bone_wins(App* app, const Object* ao, const Armature* a, float mx, float my, float mesh_depth) {
    const View3D* v = &app->view;
    if (!v->show_bones) return false;
    int bones[4], parts[4];
    float depths[4];
    int n = bone_pick_all_ex(&app->scene, v, ao, a, false, mx, my, 10.0f * app->ui_scale, bones, parts, depths, 4);
    if (n <= 0) return false;
    if (a->in_front || v->bones_over || v->xray) return true;
    for (int k = 0; k < n; k++)
        if (depths[k] <= mesh_depth) return true;
    return false;
}

// The region under the mouse: a mesh hit with visible controls, and no bone winning there.
static bool region_at(App* app, float mx, float my, MeshPickHit* hit) {
    if (!app_mesh_pick_active(app)) return false;
    MeshPick* mp = mesh_pick(app);
    if (!mp) return false;
    Scene* s = &app->scene;
    int ai = app->edit_object;
    const Object* ao = &s->objects[ai];
    const Armature* a = object_armature_c(s, ao);
    vec3 ro, rd;
    view3d_ray(&app->view, mx, my, &ro, &rd);
    if (!meshpick_ray(mp, s, ai, ro, rd, hit) || hit->count == 0) return false;
    vec3 at = v3_add(ro, v3_scale(rd, hit->t));
    float depth = v3_dot(v3_sub(at, app->view.eye), app->view.forward);
    return !bone_wins(app, ao, a, mx, my, depth);
}

int app_mesh_pick_bone_at(App* app, float mx, float my) {
    MeshPickHit hit;
    return region_at(app, mx, my, &hit) ? hit.bones[0] : -1;
}

void app_mesh_pick_hover(App* app, float mx, float my, bool inside) {
    const View3D* v = &app->view;
    if (!inside || !app_mesh_pick_active(app) || v->modal != MODAL_NONE || v->nav != NAV_NONE || app->lmb_pending) {
        app->pick_hover_bone = -1;
        app->pick_hover_valid = false; // computed again once the mouse is back (or the transform is over)
        return;
    }
    if (app->pick_hover_valid && mx == app->pick_hover_x && my == app->pick_hover_y) return; // only when it moves
    app->pick_hover_x = mx;
    app->pick_hover_y = my;
    app->pick_hover_valid = true;
    app->pick_hover_bone = app_mesh_pick_bone_at(app, mx, my);
}

bool app_mesh_pick_click(App* app, float mx, float my, bool extend, bool again) {
    MeshPickHit hit;
    if (!region_at(app, mx, my, &hit)) return false;
    Armature* a = app_pose_armature(app);
    int k = 0;
    // Clicking the same spot again takes the next candidate (the other bones that move this face).
    if (again && hit.count > 1 && a->active >= 0 && a->active < a->bone_count && a->bones[a->active].select)
        for (int j = 0; j < hit.count; j++)
            if (hit.bones[j] == a->active) {
                k = (j + 1) % hit.count;
                break;
            }
    bone_select_hit(a, hit.bones[k], 0, false, extend);
    app->pick_hover_valid = false;
    return true;
}

uint32_t app_mesh_pick_assign(App* app, const char* bone) {
    Mesh* m = app_edit_mesh(app);
    if (!m) return 0;
    if (!mesh_selected_face_count(m)) {
        app_set_status(app, TR("Selecione faces para atribuir"));
        return 0;
    }
    uint32_t changed = mesh_pick_assign(m, bone);
    if (changed) {
        undo_push(app, bone && bone[0] ? N_("Atribuir faces ao osso") : N_("Faces de volta ao automático"));
        app_set_status(app, TR("%u faces atribuídas"), changed);
    }
    return changed;
}

int app_mesh_pick_detect(App* app, Armature* a) {
    if (!a) return 0;
    int n = meshpick_detect_controls(a);
    if (n) undo_push(app, N_("Detectar controles"));
    app_set_status(app, TR("Detectar controles: %d ossos mudaram"), n);
    app->pick_hover_valid = false;
    return n;
}

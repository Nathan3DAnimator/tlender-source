// Rig performance in the app: the GPU skinning preferences, Check Rig's items (select, fix), Weight Paint's Limit Total
// and Normalize All, and what the animator turns off while animating (deformation while dragging; the views' proxies).
#include <stdlib.h>
#include <string.h>

#include "skin_layers.h"
#include "app.h"
#include "i18n.h"
#include "rig_check.h"
#include "ui.h"

#define RIG_ISSUES_MAX 512

void app_apply_skinning_prefs(App* app) {
    app->renderer.skin_on = app->prefs.gpu_skinning;
    app->renderer.skin_limit = app->prefs.skin_influences;
}

bool app_animating(const App* app) { return app->playing || (app->mode == MODE_POSE && app->view.modal != MODAL_NONE); }

void app_rigperf_tick(App* app) {
    // Skip Deformation While Dragging: the meshes keep their last shape until the transform ends.
    app->scene.deform_frozen = app->rig_skip_deform_drag && app->mode == MODE_POSE && app->view.modal != MODAL_NONE;
}

// --- Check Rig ---

void app_rig_check(App* app, int arm) {
    if (!app->rig_issues) app->rig_issues = malloc(sizeof(RigIssue) * RIG_ISSUES_MAX);
    if (!app->rig_issues) return;
    app->rig_issue_arm = arm;
    app->rig_issue_count = rig_check(&app->scene, arm, app->renderer.skin_limit, app->rig_issues, RIG_ISSUES_MAX);
    app->rig_checked = true;
    int errors = 0;
    for (int i = 0; i < app->rig_issue_count; i++) errors += rig_check_is_error(app->rig_issues[i].kind);
    app_set_status(app, TR("Verificar rig: %d erro(s), %d aviso(s)"), errors, app->rig_issue_count - errors);
}

void app_pose_select_bone(App* app, int object, int bone) {
    Scene* s = &app->scene;
    if (object < 0 || object >= s->object_count) return;
    Armature* a = object_armature(s, &s->objects[object]);
    if (!a || bone < 0 || bone >= a->bone_count || s->objects[object].type != OBJ_ARMATURE) return;
    if (app->mode != MODE_POSE || app->edit_object != object) {
        if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
        scene_select_only(s, object);
        app_set_mode(app, MODE_POSE);
    }
    armature_select_all(a, 1, false);
    a->bones[bone].select = true;
    a->active = bone;
    app_set_status(app, TR("Osso %s selecionado"), a->bones[bone].name);
}

void app_rig_issue_select(App* app, int i) {
    if (i < 0 || i >= app->rig_issue_count) return;
    Scene* s = &app->scene;
    const RigIssue* is = &app->rig_issues[i];
    if (is->object < 0 || is->object >= s->object_count) return;
    Object* o = &s->objects[is->object];
    if (is->driver >= 0) ui_open_driver_editor(app, is->driver);
    if (o->type == OBJ_ARMATURE && is->bone >= 0) {
        app_pose_select_bone(app, is->object, is->bone);
        return;
    }
    if (o->type == OBJ_MESH && o->mesh >= 0) {
        Mesh* m = &s->meshes[o->mesh];
        if (app->mode != MODE_OBJECT && app->edit_object != is->object) app_set_mode(app, MODE_OBJECT);
        if (app->mode == MODE_OBJECT) scene_select_only(s, is->object);
        if (is->group >= 0 && is->group < m->vgroup_count) m->vgroup_active = is->group;
        uint32_t n = rig_check_select_vertices(s, is, app->renderer.skin_limit);
        mesh_weights_changed(m); // the Weight Paint colors show the active group
        app_set_status(app, TR("%u vértices selecionados em %s (Tab ou Weight Paint para vê-los)"), n, o->name);
    }
}

void app_rig_issue_fix(App* app, int i) {
    if (i < 0 || i >= app->rig_issue_count || !app->rig_issues[i].fixable) return;
    if (!rig_check_fix(&app->scene, &app->rig_issues[i], app->renderer.skin_limit)) return;
    rig_touch(&app->scene);
    app_evaluate(app);
    undo_push(app, N_("Corrigir rig"));
    app_rig_check(app, app->rig_issue_arm);
}

void app_rig_fix_all(App* app) {
    int fixed = 0;
    for (int round = 0; round < RIG_ISSUES_MAX; round++) { // a fix can move group indices: check again after each
        int i = 0;
        while (i < app->rig_issue_count && !app->rig_issues[i].fixable) i++;
        if (i == app->rig_issue_count) break;
        if (!rig_check_fix(&app->scene, &app->rig_issues[i], app->renderer.skin_limit)) break;
        fixed++;
        rig_touch(&app->scene);
        app->rig_issue_count = rig_check(&app->scene, app->rig_issue_arm, app->renderer.skin_limit, app->rig_issues,
                                         RIG_ISSUES_MAX);
    }
    if (!fixed) return;
    app_evaluate(app);
    undo_push(app, N_("Corrigir rig"));
    app_rig_check(app, app->rig_issue_arm);
}

// --- Weight Paint > Weights ---

// The painted mesh and the mask of its deform groups (NULL with deform_only off: every group).
static Mesh* painted_mesh(App* app, bool deform_only, uint8_t** mask) {
    *mask = NULL;
    Scene* s = &app->scene;
    if (app->mode != MODE_WEIGHT_PAINT || app->edit_object < 0) return NULL;
    Object* o = &s->objects[app->edit_object];
    if (o->type != OBJ_MESH || o->mesh < 0) return NULL;
    Mesh* m = &s->meshes[o->mesh];
    if (deform_only && o->deform_armature >= 0 && m->vgroup_count) {
        *mask = calloc((size_t)m->vgroup_count, 1);
        if (*mask) rig_deform_group_mask(s, app->edit_object, o->deform_armature, *mask);
    }
    return m;
}

void app_weights_limit_total(App* app, int limit, bool deform_only) {
    uint8_t* mask;
    Mesh* m = painted_mesh(app, deform_only, &mask);
    if (!m) return;
    SkinLockGuard guard; // on the active skin layer, locked groups aside (skin_layers.h)
    skin_tool_begin(m, &guard);
    uint32_t n = mesh_weights_limit_total(m, limit, mask, false);
    skin_tool_end(m, &guard, false);
    free(mask);
    app_set_status(app, TR("Limitar total (%d): %u vértices"), limit, n);
    if (!n) return;
    app_evaluate(app);
    undo_push(app, N_("Limitar total"));
}

void app_weights_normalize_all(App* app, bool deform_only) {
    uint8_t* mask;
    Mesh* m = painted_mesh(app, deform_only, &mask);
    if (!m) return;
    SkinLockGuard guard;
    skin_tool_begin(m, &guard);
    uint32_t n = mesh_weights_normalize(m, mask, false);
    skin_tool_end(m, &guard, true);
    free(mask);
    app_set_status(app, TR("Normalizar tudo: %u vértices"), n);
    if (!n) return;
    app_evaluate(app);
    undo_push(app, N_("Normalizar tudo"));
}

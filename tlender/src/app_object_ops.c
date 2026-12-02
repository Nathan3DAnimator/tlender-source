// Object Mode operators on the selection, from the menus and keys (object_ops.h): each one is an undo step and says
// what it did in the status bar.
#include "app.h"
#include "i18n.h"
#include "interface_preset.h"
#include "modifier.h"
#include "object_ops.h"
#include "object_pivot.h"
#include "history.h"

#include <stdlib.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

void app_object_apply(App* app, int parts) {
    if (app->mode != MODE_OBJECT || app->view.modal != MODAL_NONE) return;
    int skipped = 0, n = object_apply_transform(&app->scene, parts, &skipped);
    if (n) undo_push(app, N_("Aplicar transformação"));
    if (skipped) app_set_status(app, TR("Transformação aplicada em %d objeto(s); %d sem aplicar (só malhas e curvas com um único usuário)"), n, skipped);
    else app_set_status(app, TR("Transformação aplicada em %d objeto(s)"), n);
}

void app_object_origin(App* app, int mode, int center) {
    if (app->mode != MODE_OBJECT || app->view.modal != MODAL_NONE) return;
    int skipped = 0, n = object_set_origin(&app->scene, mode, center, &skipped);
    if (n) undo_push(app, N_("Definir origem"));
    if (skipped) app_set_status(app, TR("Origem definida em %d objeto(s); %d sem mudar (só malhas e curvas com um único usuário)"), n, skipped);
    else app_set_status(app, TR("Origem definida em %d objeto(s)"), n);
}

void app_object_select_random(App* app) {
    static unsigned seed; // another half of the objects each time
    if (app->mode != MODE_OBJECT) return;
    int n = object_select_random(&app->scene, 0.5f, seed++, true);
    if (n) undo_push(app, N_("Selecionar aleatório"));
    app_set_status(app, TR("%d objeto(s) selecionado(s) ao acaso"), n);
}

void app_object_select_mirror(App* app, bool extend) {
    if (app->mode != MODE_OBJECT) return;
    int n = object_select_mirror(&app->scene, extend);
    if (n) undo_push(app, N_("Selecionar espelho"));
    else app_set_status(app, "%s", TR("Nenhum objeto com o nome do outro lado (.L / .R, Left / Right)"));
}

// --- Affect Only Origins (Blender's Options > Affect Only > Origins; Maya's edit pivot) -----------------------------

struct OriginBefore {
    int object;
    mat4 local;
};

void app_object_affect_origins(App* app, bool on) {
    if (app->affect_origins == on) return;
    app->affect_origins = on;
    if (on) app->affect_pivots = false; // one or the other (MI31)
    app_set_status(app, "%s", on ? TR("Afetar só as origens: ligado (mover, girar e escalar mudam a origem, a malha fica)")
                                 : TR("Afetar só as origens: desligado"));
}

void app_origin_edit_begin(App* app) {
    free(app->origin_before);
    app->origin_before = NULL;
    app->origin_count = 0;
    if (!app->affect_origins || app->mode != MODE_OBJECT) return;
    Scene* s = &app->scene;
    app->origin_before = malloc(sizeof *app->origin_before * (size_t)(s->object_count + 1));
    if (!app->origin_before) return;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!o->selected || !o->visible) continue;
        app->origin_before[app->origin_count].object = i;
        app->origin_before[app->origin_count].local = object_local_matrix(o);
        app->origin_count++;
    }
}

void app_origin_edit_end(App* app, bool confirm) {
    if (confirm)
        for (int k = 0; k < app->origin_count; k++) object_origin_follow(&app->scene, app->origin_before[k].object, app->origin_before[k].local);
    free(app->origin_before);
    app->origin_before = NULL;
    app->origin_count = 0;
}

// --- Rotate and scale pivots apart from the origin (plan item MI31; Maya's Insert / D held, Center Pivot, Bake Pivot) ---

struct PivotBefore {
    int object;
    vec3 loc, rot, scale;
};

void app_object_affect_pivots(App* app, bool on) {
    if (app->affect_pivots == on) return;
    app->affect_pivots = on;
    if (on) app->affect_origins = false; // one or the other
    app_set_status(app, "%s", on ? TR("Afetar só os pivôs: ligado (mover muda o pivô de rotação e de escala; o objeto e a origem ficam)")
                                 : TR("Afetar só os pivôs: desligado"));
}

void app_pivot_edit_begin(App* app) {
    free(app->pivot_before);
    app->pivot_before = NULL;
    app->pivot_count = 0;
    if (!app->affect_pivots || app->mode != MODE_OBJECT) return;
    Scene* s = &app->scene;
    app->pivot_before = malloc(sizeof *app->pivot_before * (size_t)(s->object_count + 1));
    if (!app->pivot_before) return;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!o->selected || !o->visible) continue;
        struct PivotBefore* b = &app->pivot_before[app->pivot_count++];
        b->object = i, b->loc = o->loc, b->rot = o->rot, b->scale = o->scale;
    }
}

void app_pivot_edit_end(App* app, bool confirm) {
    Scene* s = &app->scene;
    if (confirm && app->pivot_count) {
        // where the transform took each pivot; then the object back where it was and its pivots put there
        for (int k = 0; k < app->pivot_count; k++) {
            const struct PivotBefore* b = &app->pivot_before[k];
            if (b->object < 0 || b->object >= s->object_count) continue;
            Object* o = &s->objects[b->object];
            vec3 wr = object_pivot_world(o, OBJ_PIVOT_ROTATE), ws = object_pivot_world(o, OBJ_PIVOT_SCALE);
            o->loc = b->loc, o->rot = b->rot, o->scale = b->scale;
            object_pivot_set_world(o, OBJ_PIVOT_ROTATE, wr);
            object_pivot_set_world(o, OBJ_PIVOT_SCALE, ws);
        }
        scene_update_world(s);
    }
    free(app->pivot_before);
    app->pivot_before = NULL;
    app->pivot_count = 0;
}

void app_object_center_pivot(App* app) {
    if (app->mode != MODE_OBJECT || app->view.modal != MODAL_NONE) return;
    int skipped = 0, n = object_center_pivot(&app->scene, &skipped);
    if (n) undo_push(app, N_("Centralizar pivô"));
    if (skipped) app_set_status(app, TR("Pivô centralizado em %d objeto(s); %d sem geometria"), n, skipped);
    else app_set_status(app, TR("Pivô centralizado em %d objeto(s)"), n);
}

void app_object_bake_pivot(App* app) {
    if (app->mode != MODE_OBJECT || app->view.modal != MODAL_NONE) return;
    int n = object_bake_pivot(&app->scene);
    if (n) undo_push(app, N_("Assar pivô"));
    app_set_status(app, TR("Pivô assado em %d objeto(s)"), n);
}

void app_object_reset_pivot(App* app) {
    if (app->mode != MODE_OBJECT || app->view.modal != MODAL_NONE) return;
    int n = object_reset_pivot(&app->scene);
    if (n) undo_push(app, N_("Zerar pivô"));
    app_set_status(app, TR("Pivô de volta à origem em %d objeto(s)"), n);
}

// --- Delete History (Maya's Edit > Delete by Type > History / Non-Deformer History; plan item MI23) ------------------

void app_object_delete_history(App* app, bool keep_deformers, bool all) {
    if (app->mode != MODE_OBJECT || app->view.modal != MODAL_NONE) return;
    Scene* s = &app->scene;
    int objects = 0, mods = 0, built = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type != OBJ_MESH || !o->visible || !(all || o->selected)) continue;
        // MI29: the construction history goes too (it is non-deformer history); the mesh stays as it is
        bool had = history_of(s, o->mesh) != NULL;
        if (had) history_remove(s, o->mesh);
        int n = mods_delete_history(s, i, keep_deformers, NULL, 0);
        if (!n && !had) continue;
        objects++;
        mods += n;
        built += had;
    }
    if (!mods && !built) {
        app_set_status(app, "%s", TR("Nenhum modificador para aplicar"));
        return;
    }
    app_evaluate(app);
    undo_push(app, keep_deformers ? N_("Excluir histórico (manter deformadores)") : N_("Excluir histórico"));
    if (built)
        app_set_status(app, TR("Histórico excluído: %d modificador(es) aplicado(s), %d histórico(s) de construção tirado(s), em %d objeto(s)"),
                       mods, built, objects);
    else
        app_set_status(app, TR("Histórico excluído: %d modificador(es) aplicado(s) em %d objeto(s)"), mods, objects);
}

// --- Group, Ungroup and the profile's behaviors (plan item MI24) ----------------------------------------------------

void app_object_group(App* app) {
    if (app->mode != MODE_OBJECT || app->view.modal != MODAL_NONE) return;
    int g = object_group(&app->scene);
    if (g < 0) return;
    undo_push(app, N_("Agrupar objetos"));
    app_set_status(app, TR("Grupo \"%s\" criado"), app->scene.objects[g].name);
}

void app_object_ungroup(App* app) {
    if (app->mode != MODE_OBJECT || app->view.modal != MODAL_NONE) return;
    int n = object_ungroup(&app->scene);
    if (n) undo_push(app, N_("Desagrupar objetos"));
    else app_set_status(app, "%s", TR("Nenhum grupo selecionado (um vazio com filhos)"));
}

void app_profile_behavior(App* app) {
    UiBehavior b;
    interface_preset_behavior(app->prefs.ui_preset, &b);
    scene_set_name_style(b.maya_names ? SCENE_NAMES_MAYA : SCENE_NAMES_BLENDER);
    app->parent_direct = b.parent_direct;
    app->component_direct = b.component_direct;
    app->pose_direct = b.pose_direct;
    app->outliner_flat = b.outliner_flat;
    app->attr_editor = b.attr_editor;
    app->hypershade = b.hypershade;
    app->autokey_profile_available = b.autokey_animated;
}

// --- The 3D view's own undo (plan item MI27; Maya's [ and ]) --------------------------------------------------------

static ViewState view_state(const View3D* v) {
    ViewState s = { v->target, v->dist, v->yaw, v->pitch, v->ortho };
    return s;
}

void app_view_history_track(App* app) {
    static ViewState seen;
    static double changed;
    static bool any;
    const View3D* v = &app->view;
    ViewState now = view_state(v);
    double t = igGetTime();
    if (!any || !view_state_same(&now, &seen)) { // still moving (or the first frame)
        seen = now;
        changed = t;
        if (!any) {
            view_history_clear(&app->view_hist);
            view_history_push(&app->view_hist, &now);
        }
        any = true;
        return;
    }
    if (v->nav != NAV_NONE || t - changed < 0.25) return; // a place counts when the view rests on it
    view_history_push(&app->view_hist, &now);
}

void app_view_undo(App* app, bool redo) {
    ViewState s;
    bool ok = redo ? view_history_redo(&app->view_hist, &s) : view_history_undo(&app->view_hist, &s);
    if (!ok) {
        app_set_status(app, "%s", redo ? TR("Não há vista para avançar") : TR("Não há vista anterior"));
        return;
    }
    View3D* v = &app->view;
    v->target = s.target;
    v->dist = s.dist;
    v->yaw = s.yaw;
    v->pitch = s.pitch;
    v->ortho = s.ortho;
    v->auto_ortho = false;
    view3d_update(v);
}

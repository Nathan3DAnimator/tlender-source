// 3D text, Loft and Spline Wrap in the app (app_text3d.h; plan item I28).
#include "app_text3d.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "modifier.h"
#include "modifier_types.h"

int app_add_text3d(App* app) {
    Scene* s = &app->scene;
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    if (!scene_reserve_objects(s, s->object_count + 1)) return -1;
    int ci = scene_alloc_curve(s);
    if (ci < 0) return -1;
    TextData td;
    text3d_defaults(&td);
    char err[160] = "";
    if (!text3d_set(&s->curves[ci], &td, err, sizeof err)) {
        curve_free(&s->curves[ci]);
        app_set_status(app, TR("Texto 3D: %s"), TR(err));
        return -1;
    }
    Curve* cu = &s->curves[ci];
    cu->extrude = 0.05f;      // 0.1 m of depth (the extrude goes both ways)
    cu->bevel_depth = 0.01f;
    cu->bevel_res = 2;
    curve_changed(cu);
    Object* o = scene_new_curve_object(s, ci, "Text", s->cursor);
    if (!o) {
        curve_free(&s->curves[ci]);
        return -1;
    }
    int index = (int)(o - s->objects);
    scene_select_only(s, index);
    scene_update_curves(s);
    app_evaluate(app);
    undo_push(app, N_("Adicionar texto 3D"));
    return index;
}

bool app_text3d_update(App* app, const TextData* td, bool done) {
    Scene* s = &app->scene;
    if (s->active < 0 || s->active >= s->object_count) return false;
    Curve* cu = object_curve(s, &s->objects[s->active]);
    if (!cu || !cu->text) return false;
    char err[160] = "";
    if (!text3d_set(cu, td, err, sizeof err)) {
        app_set_status(app, TR("Texto 3D: %s"), TR(err));
        return false;
    }
    scene_update_curves(s);
    app_evaluate(app);
    if (done) undo_push(app, N_("Editar texto 3D"));
    return true;
}

int app_loft_selected(App* app, const LoftSettings* ls) {
    Scene* s = &app->scene;
    int list[64], n = 0;
    for (int i = 0; i < s->object_count && n < 63; i++)
        if (s->objects[i].selected && s->objects[i].type == OBJ_CURVE && i != s->active) list[n++] = i;
    if (s->active >= 0 && s->active < s->object_count && s->objects[s->active].type == OBJ_CURVE && s->objects[s->active].selected) list[n++] = s->active;
    if (n < 2) {
        app_set_status(app, TR("Loft: selecione duas ou mais curvas (as seções, na ordem; a ativa por último)"));
        return -1;
    }
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    int o = scene_loft_curves(s, list, n, ls);
    if (o < 0) {
        app_set_status(app, TR("Loft: as curvas não puderam ser usadas como seções"));
        return -1;
    }
    app_set_status(app, TR("Loft por %d seções: %u vértices"), n, s->meshes[s->objects[o].mesh].vert_count);
    app_evaluate(app);
    undo_push(app, N_("Loft"));
    return o;
}

int app_spline_wrap_add(App* app) {
    Scene* s = &app->scene;
    if (s->active < 0 || s->active >= s->object_count || s->objects[s->active].type != OBJ_MESH) {
        app_set_status(app, TR("Spline Wrap: a malha que vai ser dobrada precisa ser o objeto ativo"));
        return -1;
    }
    int curve = -1;
    for (int i = 0; i < s->object_count; i++)
        if (i != s->active && s->objects[i].selected && s->objects[i].type == OBJ_CURVE) curve = i;
    int mi = mods_add(s, s->active, MOD_SPLINE_WRAP);
    if (mi < 0) return -1;
    s->mods.items[mi].splinewrap.object = curve;
    mods_touch(s);
    app_evaluate(app);
    undo_push(app, N_("Adicionar Spline Wrap"));
    if (curve < 0) app_set_status(app, TR("Spline Wrap adicionado: escolha a curva no modificador"));
    return mi;
}

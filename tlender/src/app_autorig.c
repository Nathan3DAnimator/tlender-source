// Auto-rig operators of the app (autorig.h behind them): the built-in meta-rigs, Generate / regenerate, Recalculate
// Roll of a module, IK/FK snapping (with keys) and properties that keep the controls in place, one undo step each.
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "autorig.h"
#include "mech_rig.h"

void app_add_metarig(App* app, int preset) {
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    if (scene_add_metarig(&app->scene, preset, app->scene.cursor) >= 0) {
        undo_push(app, N_("Adicionar meta-rig"));
        app_set_status(app, TR("Meta-rig %s: ajuste os ossos no Modo Edição e use Gerar rig (Dados da armature)"),
                       TR(metarig_preset_name(preset)));
    }
}

static bool has_modules(const Armature* a) {
    for (int b = 0; b < a->bone_count; b++)
        if (a->bones[b].rigmod.type) return true;
    return false;
}

int app_autorig_meta_object(App* app) {
    Scene* s = &app->scene;
    int obj = app->mode != MODE_OBJECT && app->edit_object >= 0 ? app->edit_object : s->active;
    if (obj < 0 || obj >= s->object_count || s->objects[obj].type != OBJ_ARMATURE) return -1;
    const Armature* a = object_armature_c(s, &s->objects[obj]);
    if (!a) return -1;
    if (!a->autorig_rig) return has_modules(a) ? obj : -1;
    // a generated rig: the meta-rig that names it
    for (int i = 0; i < s->object_count; i++) {
        const Armature* m = s->objects[i].type == OBJ_ARMATURE ? object_armature_c(s, &s->objects[i]) : NULL;
        if (m && !m->autorig_rig && strcmp(m->autorig_target, s->objects[obj].name) == 0) return i;
    }
    return -1;
}

void app_autorig_generate(App* app) {
    Scene* s = &app->scene;
    int meta = app_autorig_meta_object(app);
    if (meta < 0) {
        app_set_status(app, TR("Selecione um meta-rig (uma armature com módulos) ou o rig gerado dele"));
        return;
    }
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT); // the Edit Mode changes go in first
    AutoRigReport rep;
    int rig = autorig_generate(s, meta, &rep);
    if (rig < 0) {
        app_set_status(app, "%s", rep.error);
        return;
    }
    if (rep.unchanged) {
        app_set_status(app, TR("Rig regenerado: nada mudou (%.1f ms)"), rep.ms);
        return;
    }
    scene_select_only(s, rig); // the animator's next stop, as Rigify does
    app_evaluate(app);
    undo_push(app, rep.created ? N_("Gerar rig") : N_("Regenerar rig"));
    app_set_status(app, TR("%s: %d ossos (%d controles, %d DEF, %d MCH), %d módulos, %d drivers, %.1f ms%s"),
                   rep.created ? TR("Rig gerado") : TR("Rig regenerado"), rep.bones, rep.ctrl, rep.def, rep.mch,
                   rep.modules, rep.drivers, rep.ms, rep.warnings ? TR(" (com avisos: veja o Modo Edição)") : "");
}

void app_autorig_fix_roll(App* app, Armature* meta, int bone) {
    int n = autorig_fix_roll(meta, bone);
    if (!n) {
        app_set_status(app, TR("A rolagem já segue a dobra (ou a cadeia está reta)"));
        return;
    }
    armature_update(meta);
    undo_push(app, N_("Corrigir rolagem"));
    app_set_status(app, TR("Rolagem corrigida em %d osso(s)"), n);
}

void app_autorig_snap(App* app, int module, bool to_fk, int mode, int start, int end) {
    Scene* s = &app->scene;
    int obj = app->mode == MODE_POSE ? app->edit_object : s->active;
    if (obj < 0 || obj >= s->object_count) return;
    bool ok;
    if (mode == 0) {
        ok = autorig_snap(s, obj, module, to_fk, true);
    } else {
        int a = mode == 1 ? s->frame_current : start, b = mode == 1 ? s->frame_current : end;
        ok = autorig_snap_key(s, obj, module, to_fk, a, b, s->layer_active) > 0;
    }
    if (!ok) {
        app_set_status(app, TR("Este módulo não troca entre IK e FK"));
        return;
    }
    app_anim_changed(app);
    undo_push(app, to_fk ? N_("Snap IK para FK") : N_("Snap FK para IK"));
    app_set_status(app, to_fk ? TR("Em FK: os controles FK foram para a pose do IK") : TR("Em IK: o controle IK e o polo foram para a pose do FK"));
}

void app_autorig_set_prop(App* app, const char* bone, const char* prop, float value, bool keep) {
    Scene* s = &app->scene;
    int obj = app->mode == MODE_POSE ? app->edit_object : s->active;
    if (obj < 0 || obj >= s->object_count) return;
    if (keep) {
        if (!autorig_prop_set_keep(s, obj, bone, prop, value, app->autokey, (float)s->frame_current, s->layer_active)) return;
    } else {
        int p = rig_prop_find(s, obj, bone, prop);
        if (p < 0) return;
        s->rig.props[p].value = rig_prop_clamp(&s->rig.props[p], value);
        if (app->autokey) anim_key_prop(s, obj, bone, prop, s->rig.props[p].value, (float)s->frame_current, s->layer_active);
        scene_update_world(s);
    }
    app_anim_changed(app);
    undo_push(app, keep ? N_("Trocar espaço") : N_("Propriedade do rig"));
}

// Add > Armature > Mecânico (mech_rig.h): a ready mechanical rig at the 3D cursor, selected.
void app_add_mech_rig(App* app, int preset) {
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    int arm = scene_add_mech_rig(&app->scene, preset, app->scene.cursor);
    if (arm < 0) return;
    scene_select_only(&app->scene, arm);
    app_evaluate(app);
    undo_push(app, N_("Adicionar rig mecânico"));
    app_set_status(app, TR("%s: mova os ossos CTRL no Modo Pose"), TR(mech_preset_name(preset)));
}

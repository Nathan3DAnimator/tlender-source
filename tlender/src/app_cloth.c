// The app's operations on cloth, soft bodies and ropes, and the ready-made effects (app_sim.h presets): Add >
// Simulation > Tecidos / Corpos macios / Cordas and Object > Quick Effects.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "app_cloth.h"
#include "app_sim.h"
#include "cloth.h"
#include "icons_raster.h"
#include "modifier_types.h"
#include "tasks.h"

void app_cloth_toggle(App* app, int object, int type) {
    Scene* s = &app->scene;
    if (object < 0 || object >= s->object_count) return;
    int mi = mods_find(s, object, type);
    if (mi >= 0) mods_remove(s, mi);
    else mods_add(s, object, type);
    undo_push(app, type == MOD_CLOTH ? N_("Tecido") : (type == MOD_SOFTBODY ? N_("Corpo macio") : N_("Corda")));
}

static void bake_job(App* app, void* user) {
    int mi = (int)(intptr_t)user;
    char err[256];
    if (cloth_bake(&app->scene, mi, task_busy_id(), err, sizeof err)) app_set_status(app, "%s", TR("Bake do tecido concluído"));
    else app_set_status(app, "%s: %s", TR("Bake do tecido"), err[0] ? TR(err) : TR("falhou"));
}

void app_cloth_bake(App* app, int mod_index) {
    app_busy_run(app, N_("Bake do tecido"), NULL, TASK_CANCELLABLE, bake_job, (void*)(intptr_t)mod_index);
}

void app_cloth_apply_shape(App* app, int mod_index) {
    if (cloth_apply_current_shape(&app->scene, mod_index)) {
        undo_push(app, N_("Aplicar a forma do tecido"));
        app_set_status(app, "%s", TR("A forma simulada virou a malha do objeto"));
    } else {
        app_set_status(app, "%s", TR("Nada a aplicar: simule um quadro antes (ou um modificador antes do tecido muda a malha)"));
    }
}

// --- The effects (the scenes are made by cloth_presets.c) -----------------------------------------------------------
static void finish(App* app, int select, const char* undo) {
    Scene* s = &app->scene;
    if (select >= 0) {
        scene_select_only(s, select);
        s->active = select;
    }
    mods_touch(s);
    undo_push(app, undo);
}

static void fx_drape(App* app, const SimPreset* p) {
    (void)p;
    finish(app, cloth_scene_drape(&app->scene), N_("Tecido sobre o objeto"));
}
static void fx_flag(App* app, const SimPreset* p) {
    (void)p;
    int f = cloth_scene_flag(&app->scene, app->scene.cursor);
    if (f >= 0) finish(app, f, N_("Bandeira"));
}
static void fx_curtain(App* app, const SimPreset* p) {
    (void)p;
    int f = cloth_scene_curtain(&app->scene, app->scene.cursor);
    if (f >= 0) finish(app, f, N_("Cortina"));
}
static void fx_tablecloth(App* app, const SimPreset* p) {
    (void)p;
    finish(app, cloth_scene_tablecloth(&app->scene, app->scene.cursor), N_("Toalha na mesa"));
}
// Roupa no personagem: the selected meshes are the garments, the active one the body (a collider)
static void fx_garment(App* app, const SimPreset* p) {
    (void)p;
    int made = cloth_scene_garment(&app->scene);
    if (made < 0) {
        app_set_status(app, "%s", TR("Selecione as roupas e, por último (ativo), o corpo"));
        return;
    }
    finish(app, made, N_("Roupa no personagem"));
}
static void fx_jelly(App* app, const SimPreset* p) {
    (void)p;
    int o = cloth_scene_soft(&app->scene, app->scene.cursor, "JELLY", false, "Jelly");
    if (o >= 0) finish(app, o, N_("Gelatina"));
}
static void fx_ball(App* app, const SimPreset* p) {
    (void)p;
    int o = cloth_scene_soft(&app->scene, app->scene.cursor, "RUBBER", true, "Ball");
    if (o >= 0) finish(app, o, N_("Bola de borracha"));
}
static void fx_soft_selected(App* app, const SimPreset* p) {
    (void)p;
    if (cloth_scene_soft_selected(&app->scene) >= 0) finish(app, -1, N_("Corpo macio"));
}
static void fx_rope(App* app, const SimPreset* p) { finish(app, cloth_scene_rope(&app->scene, app->scene.cursor, "Rope", "ROPE", 2.0f, 48), p->name); }
static void fx_cable(App* app, const SimPreset* p) { finish(app, cloth_scene_rope(&app->scene, app->scene.cursor, "Cable", "CABLE", 2.0f, 48), p->name); }
static void fx_hose(App* app, const SimPreset* p) { finish(app, cloth_scene_rope(&app->scene, app->scene.cursor, "Hose", "HOSE", 3.0f, 64), p->name); }
static void fx_string(App* app, const SimPreset* p) { finish(app, cloth_scene_rope(&app->scene, app->scene.cursor, "String", "STRING", 1.5f, 48), p->name); }
// Corda a partir da curva: each selected curve's center line becomes a rope object
static void fx_rope_curve(App* app, const SimPreset* p) {
    int made = cloth_scene_rope_from_curves(&app->scene);
    if (made < 0) {
        app_set_status(app, "%s", TR("Selecione uma curva"));
        return;
    }
    finish(app, made, p->name);
}

void app_cloth_register_presets(void) {
    static const SimPreset presets[] = {
        { N_("Tecidos"), N_("Tecido sobre o objeto"), N_("Um pano caindo sobre cada objeto selecionado (que vira um colisor)"),
          ICON_CLOTH, true, fx_drape, 0 },
        { N_("Tecidos"), N_("Bandeira"), N_("Bandeira presa num mastro, com vento"), ICON_CLOTH, false, fx_flag, 0 },
        { N_("Tecidos"), N_("Cortina"), N_("Cortina presa por ganchos no topo, com pregas"), ICON_CLOTH, false, fx_curtain, 0 },
        { N_("Tecidos"), N_("Toalha na mesa"), N_("Uma toalha caindo sobre uma mesa, com autocolisão"), ICON_CLOTH, false,
          fx_tablecloth, 0 },
        { N_("Tecidos"), N_("Roupa no personagem"),
          N_("As malhas selecionadas viram roupas de algodão; a ativa (o corpo) vira colisor"), ICON_CLOTH, true, fx_garment, 0 },
        { N_("Corpos macios"), N_("Gelatina"), N_("Uma gelatina caindo no chão"), ICON_SOFTBODY, false, fx_jelly, 0 },
        { N_("Corpos macios"), N_("Bola de borracha"), N_("Uma bola de borracha quicando"), ICON_SOFTBODY, false, fx_ball, 0 },
        { N_("Corpos macios"), N_("Corpo macio nos selecionados"), N_("Os objetos selecionados ficam macios"), ICON_SOFTBODY,
          true, fx_soft_selected, 0 },
        { N_("Cordas"), N_("Corda"), NULL, ICON_ROPE, false, fx_rope, 0 },
        { N_("Cordas"), N_("Cabo"), N_("Um cabo elétrico: mais rígido à dobra"), ICON_ROPE, false, fx_cable, 0 },
        { N_("Cordas"), N_("Mangueira"), N_("Uma mangueira grossa e pesada"), ICON_ROPE, false, fx_hose, 0 },
        { N_("Cordas"), N_("Barbante"), N_("Um fio leve e fino"), ICON_ROPE, false, fx_string, 0 },
        { N_("Cordas"), N_("Corda a partir da curva"), N_("A linha de cada curva selecionada vira uma corda"), ICON_ROPE, true,
          fx_rope_curve, 0 },
    };
    for (int k = 0; k < (int)(sizeof presets / sizeof presets[0]); k++) app_sim_preset_register(&presets[k]);
}

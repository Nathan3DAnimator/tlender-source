// S32: the VFX recipes in Add > Simulation > VFX Recipes (vfx_recipes.h). Each item is one undo step.
#include <stdio.h>
#include <string.h>

#include "app_sim.h"
#include "vfx_recipes.h"
#include "ui.h"

static void apply_recipe(App* app, const SimPreset* p) {
    Scene* s = &app->scene;
    app_set_mode(app, MODE_OBJECT);
    char err[256] = "";
    int o = vfx_recipe_build(s, p->index, app_sim_preset_anchor(app, NULL), err, sizeof err);
    if (o < 0) {
        app_set_status(app, "%s: %s", TR(p->name), err[0] ? TR(err) : TR("falhou"));
        return;
    }
    scene_select_only(s, o); // (the recipe reset the simulations itself)
    undo_push(app, p->name);
    app_set_status(app, TR("%s: toque a linha do tempo (Espaço) e renderize (F12)"), TR(p->name));
}

void ui_vfx_recipes_register(void) {
    for (int i = 0; i < VFX_RECIPE_COUNT; i++) {
        SimPreset sp;
        memset(&sp, 0, sizeof sp);
        sp.category = N_("Receitas de VFX");
        sp.name = vfx_recipe_name(i);
        sp.hint = vfx_recipe_tip(i);
        sp.icon = ICON_LIQUID;
        sp.apply = apply_recipe;
        sp.index = i;
        app_sim_preset_register(&sp);
    }
}

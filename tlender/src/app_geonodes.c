// Geometry Nodes from the app (app_geonodes.h).
#include "app_geonodes.h"

#include <stdio.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>
#include "app.h"
#include "geonodes.h"
#include "i18n.h"
#include "modifier_types.h"

int app_geonodes_modifier(App* app) {
    Scene* s = &app->scene;
    if (s->active < 0 || s->active >= s->object_count) return -1;
    int act = mods_active(s, s->active);
    if (act >= 0 && act < s->mods.count && s->mods.items[act].type == MOD_GEOMETRY_NODES) return act;
    return mods_find(s, s->active, MOD_GEOMETRY_NODES);
}

NodeTree* app_geonodes_tree(App* app, int* mod) {
    int m = app_geonodes_modifier(app);
    if (mod) *mod = m;
    return m >= 0 ? geonodes_modifier_tree(&app->scene, &app->scene.mods.items[m]) : NULL;
}

static void assigned(App* app, const char* undo_label) {
    mods_touch(&app->scene);
    app_evaluate(app);
    undo_push(app, undo_label);
}

int app_geonodes_add(App* app) {
    Scene* s = &app->scene;
    if (s->active < 0 || s->active >= s->object_count || s->objects[s->active].type != OBJ_MESH) {
        app_set_status(app, "%s", TR("Selecione um objeto de malha."));
        return -1;
    }
    int m = mods_add(s, s->active, MOD_GEOMETRY_NODES);
    if (m < 0) return -1;
    int g = geogroup_new(s, "Geometry Nodes");
    if (g >= 0) snprintf(s->mods.items[m].nodes.group, sizeof s->mods.items[m].nodes.group, "%s", s->geo_groups->items[g].name);
    assigned(app, N_("Adicionar modificador"));
    return m;
}

bool app_geonodes_new_group(App* app, int mod) {
    Scene* s = &app->scene;
    if (mod < 0 || mod >= s->mods.count || s->mods.items[mod].type != MOD_GEOMETRY_NODES) return false;
    int g = geogroup_new(s, "Geometry Nodes");
    if (g < 0) return false;
    snprintf(s->mods.items[mod].nodes.group, sizeof s->mods.items[mod].nodes.group, "%s", s->geo_groups->items[g].name);
    assigned(app, N_("Novo grupo de nodes"));
    return true;
}

bool app_geonodes_duplicate_group(App* app, int mod) {
    Scene* s = &app->scene;
    if (mod < 0 || mod >= s->mods.count || s->mods.items[mod].type != MOD_GEOMETRY_NODES) return false;
    int g = geogroup_duplicate(s, geogroup_find(s, s->mods.items[mod].nodes.group));
    if (g < 0) return false;
    snprintf(s->mods.items[mod].nodes.group, sizeof s->mods.items[mod].nodes.group, "%s", s->geo_groups->items[g].name);
    assigned(app, N_("Duplicar grupo de nodes"));
    return true;
}

bool app_geonodes_set_group(App* app, int mod, int group) {
    Scene* s = &app->scene;
    if (mod < 0 || mod >= s->mods.count || s->mods.items[mod].type != MOD_GEOMETRY_NODES) return false;
    const char* name = group >= 0 && group < geogroup_count(s) ? s->geo_groups->items[group].name : "";
    if (strcmp(s->mods.items[mod].nodes.group, name) == 0) return false;
    snprintf(s->mods.items[mod].nodes.group, sizeof s->mods.items[mod].nodes.group, "%s", name);
    assigned(app, N_("Modificador"));
    return true;
}

void app_geonodes_show_editor(App* app) {
    const Screen* sc = app_screen(app);
    for (int i = 0; i < SCREEN_MAX_NODES; i++)
        if (sc->n[i].used && sc->n[i].split == SPLIT_NONE && sc->n[i].editor == ED_GEONODES) return;
    for (int i = 0; i < TL_MAX_FLOATS; i++)
        if (app->floats[i].used && app->floats[i].editor == ED_GEONODES) {
            app->floats[i].raise = true;
            return;
        }
    ImGuiViewport* vp = igGetMainViewport();
    float r[4] = { 0, 0, vp->Size.x * 0.55f, vp->Size.y * 0.5f };
    r[0] = vp->Pos.x + (vp->Size.x - r[2]) * 0.5f;
    r[1] = vp->Pos.y + (vp->Size.y - r[3]) * 0.45f;
    app_float_open(app, ED_GEONODES, NULL, r);
}

bool app_geonodes_bake(App* app, int mod) {
    char err[160] = "";
    if (!geonodes_bake(&app->scene, mod, err, sizeof err)) {
        app_set_status(app, "%s", err[0] ? err : TR("Não foi possível assar a geometria."));
        return false;
    }
    assigned(app, N_("Assar geometria"));
    return true;
}

void app_geonodes_bake_clear(App* app, int mod) {
    geonodes_bake_clear(&app->scene, mod);
    assigned(app, N_("Apagar o bake"));
}

void app_geonodes_tick(App* app) {
    static uint64_t last;
    Scene* s = &app->scene;
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < geogroup_count(s); i++) h = (h ^ geotree_hash(s->geo_groups->items[i].tree)) * 1099511628211ull;
    if (h == last) return;
    bool first = last == 0;
    last = h;
    if (first || app->playing) return; // the evaluation of the frame already reads the trees
    mods_touch(s); // a tree changed in the editor (a value, a link, a node): the modifiers that use it evaluate again
    app_evaluate(app);
}

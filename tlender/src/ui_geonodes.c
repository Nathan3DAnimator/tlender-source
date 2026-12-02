// Geometry Nodes in the interface (plan item M2): the Geometry Node Editor's header and empty canvas, and the Geometry
// Nodes modifier's panel (Properties > Modifiers).
#include "ui_geonodes.h"

#include <stdio.h>
#include <string.h>

#include "app_geonodes.h"
#include "geonodes.h"
#include "geometry.h"
#include "icons.h"
#include "modifier_types.h"
#include "ui.h"

// The group picker (Blender's node group selector): the groups of the scene, New, Duplicate.
static void group_picker(App* app, int mod, float width) {
    Scene* s = &app->scene;
    Modifier* md = &s->mods.items[mod];
    int cur = geogroup_find(s, md->nodes.group);
    igPushID_Int(mod);
    igSetNextItemWidth(width);
    if (igBeginCombo("##geogroup", cur >= 0 ? md->nodes.group : TR("(nenhum)"), 0)) {
        if (igSelectable_Bool(TR("(nenhum)"), cur < 0, 0, V2(0, 0))) app_geonodes_set_group(app, mod, -1);
        for (int i = 0; i < geogroup_count(s); i++) {
            char lab[GEO_GROUP_NAME_LEN + 16];
            int users = geogroup_users(s, i);
            if (users > 1) snprintf(lab, sizeof lab, "%s (%d)", s->geo_groups->items[i].name, users);
            else snprintf(lab, sizeof lab, "%s", s->geo_groups->items[i].name);
            igPushID_Int(i);
            if (igSelectable_Bool(lab, i == cur, 0, V2(0, 0))) app_geonodes_set_group(app, mod, i);
            igPopID();
        }
        igEndCombo();
    }
    igSameLine(0, 6);
    if (cur >= 0) {
        if (ui_button(TR("Duplicar"), ICON_DUPLICATE, 0)) app_geonodes_duplicate_group(app, mod);
        igSetItemTooltip("%s", TR("Uma cópia do grupo só para este modificador"));
    } else {
        if (ui_button(TR("Novo"), ICON_ADD, 0)) app_geonodes_new_group(app, mod);
        igSetItemTooltip("%s", TR("Um grupo novo: Entrada do grupo ligada à Saída do grupo"));
    }
    igPopID();
}

void ui_geonodes_header(App* app, NodeTree* t) {
    (void)t;
    Scene* s = &app->scene;
    static UiRow row;
    ui_row_center_begin(&row);
    int mod = app_geonodes_modifier(app);
    if (mod < 0) {
        igTextDisabled("%s", TR("O objeto ativo não tem um modificador Geometry Nodes."));
        ui_row_center_end(&row);
        return;
    }
    ui_icon(ICON_MESH, g_theme.icon);
    igSameLine(0, 4 * app->ui_scale);
    igAlignTextToFramePadding();
    igTextDisabled("%s > %s", s->objects[s->mods.items[mod].object].name, s->mods.items[mod].name);
    igSameLine(0, 10);
    ui_icon(ICON_MODIFIER, g_theme.icon);
    igSameLine(0, 4 * app->ui_scale);
    group_picker(app, mod, 180 * app->ui_scale);
    ui_row_center_end(&row);
}

void ui_geonodes_empty(App* app, ImDrawList* dl, float x0, float y0, float x1, float y1) {
    Scene* s = &app->scene;
    int mod = app_geonodes_modifier(app);
    bool mesh = s->active >= 0 && s->active < s->object_count && s->objects[s->active].type == OBJ_MESH;
    const char* msg = mod >= 0 ? TR("O modificador não tem um grupo de nodes.")
                      : mesh   ? TR("Nodes de geometria: um modificador que cria ou muda a malha por nodes.")
                               : TR("Selecione um objeto de malha.");
    ImVec2_c ts = igCalcTextSize(msg, NULL, false, -1);
    float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    ImDrawList_AddText_Vec2(dl, V2(cx - ts.x * 0.5f, cy - ts.y * 2.0f), g_theme.text_dim, msg, NULL);
    if (!mesh && mod < 0) return;
    const char* lab = TR("Novo");
    float bw = igCalcTextSize(lab, NULL, false, -1).x + 40.0f * app->ui_scale;
    igSetCursorScreenPos(V2(cx - bw * 0.5f, cy));
    if (ui_button(lab, ICON_ADD, bw)) {
        if (mod >= 0) app_geonodes_new_group(app, mod);
        else app_geonodes_add(app);
    }
    igSetItemTooltip("%s", TR("Um modificador Geometry Nodes com um grupo novo no objeto ativo"));
}

void ui_geonodes_modifier_panel(App* app, Modifier* md) {
    Scene* s = &app->scene;
    int mod = (int)(md - s->mods.items);
    ui_prop_label(TR("Grupo de nodes"));
    group_picker(app, mod, 160 * app->ui_scale);
    if (geogroup_find(s, md->nodes.group) >= 0) {
        if (ui_button(TR("Editar nodes"), ICON_MODIFIER, 0)) {
            mods_set_active(s, mod);
            app_geonodes_show_editor(app);
        }
        igSetItemTooltip("%s", TR("Abre o editor Nodes de geometria com este grupo"));
    } else if (md->nodes.group[0]) {
        igTextColored(V4(1.0f, 0.6f, 0.2f, 1.0f), "%s", TR("O grupo de nodes não existe."));
    }
    // M2b: Bake keeps the result (in the file too); the group is then not evaluated until the bake is deleted
    const Geometry* baked = geobake_get(s, md->nodes.bake);
    if (baked) {
        igTextColored(V4(0.45f, 0.8f, 1.0f, 1.0f), "%s", TR("Assado: o resultado guardado substitui a árvore."));
        if (ui_button(TR("Apagar o bake"), ICON_TRASH, 0)) app_geonodes_bake_clear(app, mod);
    } else if (geogroup_find(s, md->nodes.group) >= 0) {
        if (ui_button(TR("Assar"), ICON_FILE_SAVE, 0)) app_geonodes_bake(app, mod);
        igSetItemTooltip("%s", TR("Guarda o resultado (malha, curvas, pontos, instâncias, volume e atributos) no arquivo"));
    }
    const char* err = geonodes_last_error(s, md->object, md->name);
    if (err && err[0]) igTextColored(V4(1.0f, 0.6f, 0.2f, 1.0f), "%s", err);
}

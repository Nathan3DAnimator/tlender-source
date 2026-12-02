// Collections UI: the M / Shift+M menu at the mouse (Blender's Move to Collection / Link to Collection: the tree, with
// "+ New Collection" asking for a name), the color tag menu of the Outliner and the Collection Instance submenu of
// Add (app_collections.c does the work).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_collections.h"
#include "icons.h"
#include "ui.h"



// One collection of the tree as a menu entry: a submenu when it has children (the collection itself first in it), as
// Blender's Move to Collection menu.
static void menu_tree(App* app, CollUi* cu, int c, int depth) {
    Scene* s = &app->scene;
    int kids = scene_coll_children(s, c, NULL, 0);
    const char* name = c == 0 ? TR("Scene Collection") : scene_coll_name(s, c);
    char label[TL_COLL_NAME_LEN + 16];
    snprintf(label, sizeof label, "%s##coll%d", name, c);
    if (kids && depth < 16) {
        if (ui_begin_menu(ICON_COLLECTION, label, true)) {
            if (ui_menu_item(ICON_COLLECTION, name, -1, false, true)) app_coll_move_selected(app, c, cu->link);
            if (ui_menu_item(ICON_ADD, TR("Nova coleção"), -1, false, true)) {
                cu->new_prompt = true;
                cu->new_parent = c;
            }
            igSeparator();
            int* list = malloc(sizeof *list * (size_t)kids);
            if (list) {
                scene_coll_children(s, c, list, kids);
                for (int k = 0; k < kids; k++) menu_tree(app, cu, list[k], depth + 1);
                free(list);
            }
            ui_end_menu();
        }
        return;
    }
    if (ui_menu_item(ICON_COLLECTION, label, -1, false, true)) app_coll_move_selected(app, c, cu->link);
}

void ui_collections_draw(App* app) {
    CollUi* cu = app->coll_ui;
    if (!cu) return;
    if (cu->open_menu) {
        igOpenPopup_Str("coll_menu", ImGuiPopupFlags_None);
        cu->open_menu = false;
    }
    bool prompt = false;
    if (igBeginPopup("coll_menu", 0)) {
        igSeparatorText(cu->link ? TR("Ligar à coleção") : TR("Mover para coleção"));
        if (ui_menu_item(ICON_ADD, TR("Nova coleção"), -1, false, true)) {
            prompt = true;
            cu->new_parent = 0;
        }
        igSeparator();
        menu_tree(app, cu, 0, 0);
        igEndPopup();
    }
    if (prompt || cu->new_prompt) {
        igOpenPopup_Str("coll_new_name", ImGuiPopupFlags_None);
        cu->new_prompt = false;
    }
    if (igBeginPopup("coll_new_name", 0)) {
        igTextUnformatted(TR("Nova coleção"), NULL);
        if (igIsWindowAppearing()) igSetKeyboardFocusHere(0);
        igSetNextItemWidth(220.0f * app->ui_scale);
        bool enter = igInputText("##collname", cu->new_name, sizeof cu->new_name, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL);
        if (ui_button(TR("OK"), ICON_NONE, 0.0f) || enter) {
            app_coll_new_with_selected(app, cu->new_parent, cu->new_name, !cu->link);
            igCloseCurrentPopup();
        }
        igSameLine(0, -1);
        if (ui_button(TR("Cancelar"), ICON_NONE, 0.0f)) igCloseCurrentPopup();
        igEndPopup();
    }
}

// The color tags (Blender's Set Color Tag): none and the eight colors
bool ui_collection_color_menu(App* app, int c) {
    Scene* s = &app->scene;
    if (c <= 0 || c >= s->colls.count) return false;
    bool changed = false;
    if (ui_menu_item(ICON_COLLECTION, TR("Sem cor"), -1, s->colls.items[c].color < 0, true)) {
        s->colls.items[c].color = COLL_COLOR_NONE;
        changed = true;
    }
    for (int k = 0; k < COLL_COLOR_COUNT; k++) {
        float rgb[3];
        coll_color_rgb(k, rgb);
        char label[32];
        snprintf(label, sizeof label, TR("Cor %02d"), k + 1);
        igPushStyleColor_Vec4(ImGuiCol_Text, (ImVec4_c){ rgb[0], rgb[1], rgb[2], 1.0f });
        if (ui_menu_item(ICON_COLLECTION, label, -1, s->colls.items[c].color == k, true)) {
            s->colls.items[c].color = (int8_t)k;
            changed = true;
        }
        igPopStyleColor(1);
    }
    if (changed) undo_push(app, N_("Cor da coleção"));
    return changed;
}

// Add > Collection Instance: one entry per collection (the Scene Collection can't be instanced)
void ui_collection_instance_menu(App* app) {
    Scene* s = &app->scene;
    if (s->colls.count <= 1) {
        ui_menu_item(ICON_COLLECTION, TR("Nenhuma coleção"), -1, false, false);
        return;
    }
    for (int c = 1; c < s->colls.count; c++) {
        char label[TL_COLL_NAME_LEN + 16];
        snprintf(label, sizeof label, "%*s%s##inst%d", 2 * (scene_coll_depth(s, c) - 1), "", scene_coll_name(s, c), c);
        if (ui_menu_item(ICON_COLL_INSTANCE, label, -1, false, true)) app_coll_add_instance(app, c);
    }
}

// Blender's Object > Collections (the collections it is in, add / remove) and, for empties, Instancing > Collection
// (with the collection's instance offset).
void ui_object_collections_panel(App* app, int object) {
    Scene* s = &app->scene;
    if (object < 0 || object >= s->object_count || !scene_colls_ensure(s)) return;
    Object* o = &s->objects[object];
    igSeparatorText(TR("Coleções"));
    int in[64], n = scene_object_colls(s, object, in, 64);
    if (n > 64) n = 64;
    for (int k = 0; k < n; k++) {
        int c = in[k];
        igPushID_Int(c);
        igAlignTextToFramePadding();
        igTextUnformatted(c == 0 ? TR("Scene Collection") : scene_coll_name(s, c), NULL);
        if (c > 0 || n > 1) {
            igSameLine(0, -1);
            if (igSmallButton("x")) {
                scene_coll_unlink(s, c, object);
                scene_colls_update(s); // with no collection left it is in the Scene Collection
                undo_push(app, N_("Remover da coleção"));
            }
            ui_tooltip(TR("Remover o objeto desta coleção"), -1);
        }
        igPopID();
    }
    igSetNextItemWidth(-1.0f);
    if (igBeginCombo("##addcoll", TR("Adicionar à coleção"), 0)) {
        for (int c = 0; c < s->colls.count; c++) {
            if (scene_coll_has(s, c, object)) continue;
            char label[TL_COLL_NAME_LEN + 16];
            snprintf(label, sizeof label, "%*s%s##add%d", 2 * scene_coll_depth(s, c), "", c == 0 ? TR("Scene Collection") : scene_coll_name(s, c), c);
            if (igSelectable_Bool(label, false, 0, (ImVec2_c){ 0, 0 })) {
                scene_coll_link(s, c, object);
                scene_colls_update(s);
                undo_push(app, N_("Ligar à coleção"));
            }
        }
        igEndCombo();
    }
    if (o->type != OBJ_EMPTY) return;
    igSeparatorText(TR("Instanciamento"));
    bool inst = o->instance_type == OBJ_INSTANCE_COLLECTION;
    if (igCheckbox(TR("Instanciar coleção"), &inst)) {
        o->instance_type = inst ? OBJ_INSTANCE_COLLECTION : OBJ_INSTANCE_NONE;
        undo_push(app, N_("Instanciamento"));
    }
    ui_tooltip(TR("O empty mostra e renderiza os objetos de uma coleção (Blender: Instancing > Collection)"), -1);
    if (!inst) return;
    const char* cur = o->instance_collection > 0 && o->instance_collection < s->colls.count ? scene_coll_name(s, o->instance_collection) : TR("(nenhuma)");
    igSetNextItemWidth(-1.0f);
    if (igBeginCombo("##instcoll", cur, 0)) {
        for (int c = 1; c < s->colls.count; c++) {
            char label[TL_COLL_NAME_LEN + 16];
            snprintf(label, sizeof label, "%*s%s##ic%d", 2 * (scene_coll_depth(s, c) - 1), "", scene_coll_name(s, c), c);
            // an empty can't instance a collection it is in (it would draw itself)
            bool inside = false;
            for (int k = 0; k < n && !inside; k++) inside = scene_coll_is_ancestor(s, c, in[k]);
            if (inside) igBeginDisabled(true);
            if (igSelectable_Bool(label, o->instance_collection == c, 0, (ImVec2_c){ 0, 0 })) {
                o->instance_collection = c;
                undo_push(app, N_("Instanciamento"));
            }
            if (inside) igEndDisabled();
        }
        igEndCombo();
    }
    if (o->instance_collection > 0 && o->instance_collection < s->colls.count) {
        Collection* c = &s->colls.items[o->instance_collection];
        igTextUnformatted(TR("Deslocamento da instância"), NULL);
        if (igDragFloat3("##instoff", &c->instance_offset.x, 0.01f, -1e6f, 1e6f, "%.3f", 0)) s->colls.revision++;
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Deslocamento da instância"));
    }
}

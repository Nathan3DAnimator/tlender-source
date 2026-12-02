// The Shelf strip (plan item MI10; Maya's): tabs of buttons. The profile says the tabs in the strip's item
// ("janela": { "topo": [ { "tipo": "shelf", "abas": [ { "nome": "Poly Modeling", "itens": [ <item>, ... ] } ] } ] });
// an item is one of the menus' (ui_menus.h): a keymap action, an item of a registered menu by its path, or a
// registered menu (the button opens it). The last tab, Custom, is the user's: a command dragged from the F3 search
// lands there (kept with the Quick Favorites, in the space "shelf"); a right click on one of its buttons removes it.
// With the profile's icons (plan item MI7a), the strip's "icones" names a drawing for each item ({ "<item key>": "<drawing>" },
// menus_item_key): the button shows the drawing, the name goes to its tooltip, as Maya's shelf.
#include <stdio.h>
#include <string.h>

#include "ui.h"
#include "op_registry.h"
#include "ui_menus.h"
#include "ui_strips.h"

#define SHELF_SPACE "shelf"
#define SHELF_CUSTOM "Custom"
static int s_drawn, s_popup_menu = -1;
static bool s_popup_request;

int ui_shelf_drawn(void) { return s_drawn; }

static const JsonValue* tabs_of(const Strip* s) {
    const JsonValue* tabs = s && s->data ? json_get(s->data, "abas") : NULL;
    return tabs && tabs->type == JSON_ARRAY ? tabs : NULL;
}

int ui_shelf_tab_count(const Strip* s) { return (int)json_len(tabs_of(s)) + 1; } // and Custom
const char* ui_shelf_tab_name(const Strip* s, int tab) {
    const JsonValue* tabs = tabs_of(s);
    return tab >= 0 && tab < (int)json_len(tabs) ? json_get_str(json_at(tabs, (size_t)tab), "nome", "") : SHELF_CUSTOM;
}
const JsonValue* ui_shelf_tab_items(const Strip* s, int tab) {
    const JsonValue* tabs = tabs_of(s);
    return tab >= 0 && tab < (int)json_len(tabs) ? json_get(json_at(tabs, (size_t)tab), "itens") : NULL;
}

// The active tab: the one the preferences name, the first when none has that name.
int ui_shelf_tab_active(App* app, const Strip* s) {
    int n = ui_shelf_tab_count(s);
    for (int i = 0; i < n; i++)
        if (strcmp(ui_shelf_tab_name(s, i), app->prefs.shelf_tab) == 0) return i;
    return 0;
}

void ui_shelf_tab_pick(App* app, const Strip* s, int tab) {
    snprintf(app->prefs.shelf_tab, sizeof app->prefs.shelf_tab, "%s", ui_shelf_tab_name(s, tab));
    app_prefs_changed(app);
}

// --- the Custom tab: the user's commands -------------------------------------------------------------------------------

int ui_shelf_custom_count(App* app) {
    int n = 0;
    for (int i = 0; i < app->prefs.favorite_count; i++) n += strcmp(app->prefs.favorites[i].space, SHELF_SPACE) == 0 ? 1 : 0;
    return n;
}

// The index in the preferences' list of the nth command of the tab, -1.
static int custom_at(const App* app, int nth) {
    for (int i = 0; i < app->prefs.favorite_count; i++)
        if (strcmp(app->prefs.favorites[i].space, SHELF_SPACE) == 0 && nth-- == 0) return i;
    return -1;
}

bool ui_shelf_custom_add(App* app, char kind, const char* data) {
    if (!data || !data[0] || (kind != 'a' && kind != 'i' && kind != 'm')) return false;
    if (prefs_favorite_find(&app->prefs, SHELF_SPACE, kind, data) >= 0) return false; // already there
    if (!prefs_favorite_add(&app->prefs, SHELF_SPACE, kind, data)) return false;
    app_prefs_changed(app);
    return true;
}

bool ui_shelf_custom_remove(App* app, int nth) {
    int at = custom_at(app, nth);
    if (at < 0 || !prefs_favorite_remove(&app->prefs, at)) return false;
    app_prefs_changed(app);
    return true;
}

static void run_entry(App* app, char kind, const char* data) {
    if (kind == 'a') {
        for (int a = 0; a < KM_ACTION_COUNT; a++)
            if (strcmp(keymap_action_id((KmAction)a), data) == 0) {
                ui_command_record(app, 'a', data);
                ui_action_run(app, a, ED_VIEW3D);
                return;
            }
    } else if (kind == 'i') {
        ui_command_record(app, 'i', data);
        ui_menu_replay_later(data);
    } else if (kind == 'm') {
        s_popup_menu = ui_menu_find(data);
        s_popup_request = s_popup_menu >= 0;
    }
}

bool ui_shelf_custom_run(App* app, int nth) {
    int at = custom_at(app, nth);
    if (at < 0) return false;
    run_entry(app, app->prefs.favorites[at].kind, app->prefs.favorites[at].data);
    return true;
}

static const char* entry_label(char kind, const char* data, char* buf, size_t cap) {
    if (kind == 'a') {
        for (int a = 0; a < KM_ACTION_COUNT; a++)
            if (strcmp(keymap_action_id((KmAction)a), data) == 0) return keymap_action_label((KmAction)a);
        return data;
    }
    if (kind == 'm') {
        const UiMenuDef* d = ui_menu_def(ui_menu_find(data));
        snprintf(buf, cap, "%s...", d ? TR(d->label) : data);
        return buf;
    }
    const char* bar = strrchr(data, '|');
    return TR(bar ? bar + 1 : data);
}

// --- a tab of the profile ---------------------------------------------------------------------------------------------------

// The drawing of an item (the strip's "icones"), ICON_NONE: a text button.
IconId ui_shelf_item_icon(App* app, const Strip* s, const JsonValue* item) {
    if (!app->prefs.profile_icons || !s || !s->data) return ICON_NONE;
    const JsonValue* map = json_get(s->data, "icones");
    MenuItem it;
    char buf[160];
    const char* key = map && menus_item_read(item, &it) ? menus_item_key(&it, buf, sizeof buf) : NULL;
    const char* name = key ? json_get_str(map, key, NULL) : NULL;
    IconId id = icons_named(name);
    return id < ICON_COUNT && !icon_from_pack(id) ? ICON_NONE : id; // only the profile's own drawings
}

static float icon_button_size(App* app) { return icon_size_large() + 8.0f * app->ui_scale; }

// The row of buttons: as tall as an icon button when the strip has drawings, else a text button.
float ui_shelf_row_height(App* app, const Strip* s) {
    float h = igGetFrameHeight();
    const JsonValue* map = s && s->data ? json_get(s->data, "icones") : NULL;
    if (app->prefs.profile_icons && map && map->count && icons_profile() >= 0 && icon_button_size(app) > h) h = icon_button_size(app);
    return h;
}

static int s_icon_buttons; // drawn with a drawing (the in-app test looks)
int ui_shelf_icon_buttons(void) { return s_icon_buttons; }

// A button with the item's drawing; the name shows on hovering.
static bool icon_button(App* app, IconId icon, const char* label) {
    float bs = icon_button_size(app);
    ImVec2_c p = igGetCursorScreenPos();
    bool pressed = igInvisibleButton("##shelf_icon", V2(bs, bs), 0);
    bool hovered = igIsItemHovered(0), held = igIsItemActive();
    ImDrawList* dl = igGetWindowDrawList();
    float r = 3.0f * app->ui_scale;
    ImDrawList_AddRectFilled(dl, p, V2(p.x + bs, p.y + bs), held ? theme_with_alpha(g_theme.sel, 0.6f) : hovered ? theme_with_alpha(g_theme.text, 0.14f)
                                                                                                          : theme_with_alpha(g_theme.text, 0.05f), r, 0);
    icon_draw_centered(dl, icon, p.x, p.y, p.x + bs, p.y + bs, icon_size_large(), g_theme.text);
    s_icon_buttons++;
    (void)label;
    return pressed;
}

bool ui_shelf_run(App* app, const JsonValue* item) {
    MenuItem it;
    if (!menus_item_read(item, &it)) return false;
    if (it.kind == MENU_ITEM_MENU) {
        s_popup_menu = it.menu;
        s_popup_request = true;
        return true;
    }
    return ui_menus_activate(app, item);
}

static const char* item_label(const JsonValue* item, char* buf, size_t cap) {
    MenuItem it;
    if (!menus_item_read(item, &it)) return "?";
    if (it.name && it.name[0]) return TR(it.name);
    if (it.kind == MENU_ITEM_ACTION) return keymap_action_label((KmAction)it.action);
    if (it.kind == MENU_ITEM_MENU) return entry_label('m', menus_reg_id(it.menu), buf, cap);
    if (it.kind == MENU_ITEM_PATH) return entry_label('i', it.path, buf, cap);
    if (it.kind == MENU_ITEM_OP) return op_label(op_find(it.op));
    return "?";
}

// A command dropped from the F3 search ("a GROUP", "i menu|item"): into the Custom tab.
static bool drop_target(App* app) {
    bool added = false;
    if (!igBeginDragDropTarget()) return false;
    const ImGuiPayload* p = igAcceptDragDropPayload("TL_CMD", 0);
    if (p && p->DataSize > 2) {
        const char* entry = p->Data;
        if (entry[1] == ' ') added = ui_shelf_custom_add(app, entry[0], entry + 2);
        if (added) app_set_status(app, "%s", TR("Comando posto na aba Custom do Shelf"));
    }
    igEndDragDropTarget();
    return added;
}

void ui_shelf_draw(App* app, const Strip* s, float right) {
    float sc = app->ui_scale, gap = 4.0f * sc, pad = igGetStyle()->FramePadding.x * 2.0f;
    s_drawn++;
    int n = ui_shelf_tab_count(s), active = ui_shelf_tab_active(app, s), custom = n - 1;
    float x0 = igGetCursorPosX();
    // the tabs
    for (int i = 0; i < n; i++) {
        const char* name = TR(ui_shelf_tab_name(s, i));
        igPushID_Int(i);
        if (i) igSameLine(0.0f, 2.0f * sc);
        if (igSelectable_Bool(name, i == active, 0, V2(igCalcTextSize(name, NULL, true, -1.0f).x + 10.0f * sc, 0.0f))) {
            ui_shelf_tab_pick(app, s, i);
            active = i;
        }
        if (i == custom) {
            if (drop_target(app)) ui_shelf_tab_pick(app, s, custom), active = custom;
            ui_tooltip(TR("Os seus comandos: arraste um resultado da busca (F3) para cá; botão direito num botão tira"), -1);
        }
        igPopID();
    }
    // the buttons of the active tab
    igSetCursorPosX(x0);
    igPushStyleColor_U32(ImGuiCol_Button, theme_with_alpha(g_theme.text, 0.06f));
    char buf[160];
    if (active == custom) {
        int count = ui_shelf_custom_count(app), remove = -1;
        for (int k = 0; k < count; k++) {
            int at = custom_at(app, k);
            const struct PrefsFavorite* f = &app->prefs.favorites[at];
            igPushID_Int(1000 + k);
            if (k) igSameLine(0.0f, gap);
            if (igGetCursorScreenPos().x < right - 40.0f * sc) {
                if (igButton(entry_label(f->kind, f->data, buf, sizeof buf), V2(0, 0))) run_entry(app, f->kind, f->data);
                if (igBeginPopupContextItem("##shelf_custom", ImGuiPopupFlags_MouseButtonRight)) {
                    if (ui_menu_item_text(ICON_CLOSE, TR("Tirar do Shelf"), NULL, false, true)) remove = k;
                    igEndPopup();
                }
            }
            igPopID();
        }
        if (remove >= 0) ui_shelf_custom_remove(app, remove);
        if (count) igSameLine(0.0f, gap);
        // what is left of the row takes a drop too
        float rest = right - igGetCursorScreenPos().x;
        if (rest > 20.0f * sc) {
            igInvisibleButton("##shelf_drop", V2(rest, igGetFrameHeight()), 0);
            drop_target(app);
            if (!count) {
                ImVec2_c p = igGetItemRectMin();
                ImDrawList_AddText_Vec2(igGetWindowDrawList(), V2(p.x + 4.0f * sc, p.y + igGetStyle()->FramePadding.y), g_theme.text_dim,
                                        TR("Arraste para cá um comando da busca (F3)"), NULL);
            }
        }
    } else {
        const JsonValue* items = ui_shelf_tab_items(s, active);
        bool first = true;
        int hidden_from = -1;
        for (size_t k = 0; k < json_len(items); k++) {
            const JsonValue* item = json_at(items, k);
            MenuItem it;
            if (!menus_item_read(item, &it)) continue;
            if (it.kind == MENU_ITEM_SEPARATOR) {
                if (!first) {
                    igSameLine(0.0f, gap);
                    igDummy(V2(6.0f * sc, 1.0f));
                }
                continue;
            }
            const char* label = item_label(item, buf, sizeof buf);
            IconId icon = ui_shelf_item_icon(app, s, item);
            float w = icon != ICON_NONE ? icon_button_size(app) : igCalcTextSize(label, NULL, true, -1.0f).x + pad;
            if (!first) igSameLine(0.0f, gap);
            if (igGetCursorScreenPos().x + w > right - 34.0f * sc) { // the rest goes to ">>"
                hidden_from = (int)k;
                break;
            }
            igPushID_Int((int)k);
            if (icon != ICON_NONE ? icon_button(app, icon, label) : igButton(label, V2(0, 0))) ui_shelf_run(app, item);
            ui_tooltip(label, it.kind == MENU_ITEM_ACTION ? it.action : -1);
            igPopID();
            first = false;
        }
        if (hidden_from < 0) ui_posedrag_shelf_items(app, ui_shelf_tab_name(s, active), first, gap); // optional (ui_pose_modes.c)
        if (hidden_from >= 0) {
            if (igButton(">>##shelf_more", V2(0, 0))) igOpenPopup_Str("##shelf_more_pop", 0);
            ui_tooltip(TR("Os botões que não couberam"), -1);
            if (igBeginPopup("##shelf_more_pop", 0)) {
                for (size_t k = (size_t)hidden_from; k < json_len(items); k++) {
                    const JsonValue* item = json_at(items, k);
                    MenuItem it;
                    if (!menus_item_read(item, &it)) continue;
                    if (it.kind == MENU_ITEM_SEPARATOR) {
                        igSeparator();
                        continue;
                    }
                    igPushID_Int((int)k);
                    if (ui_menu_item(ui_shelf_item_icon(app, s, item), item_label(item, buf, sizeof buf), it.kind == MENU_ITEM_ACTION ? it.action : -1, false, true)) ui_shelf_run(app, item);
                    igPopID();
                }
                igEndPopup();
            }
        }
    }
    igPopStyleColor(1);
    // a registered menu asked by a button: a popup under it
    if (s_popup_request) {
        igOpenPopup_Str("##shelf_menu", 0);
        s_popup_request = false;
    }
    if (igBeginPopup("##shelf_menu", 0)) {
        if (s_popup_menu >= 0) ui_menu_run(app, s_popup_menu);
        igEndPopup();
    }
}

// Menus as data (ui_menus.h), drawn: the main menu bar, the menu set and the 3D view header's menus of the interface
// profile. An item runs what the program already has: a keymap action (as if its key were pressed over the 3D view), a
// registered menu (ui.h, drawn by its C function) or one item of a registered menu (replayed, as Quick Favorites does).
#include <stdio.h>
#include <string.h>

#include "interface_preset.h"
#include "ui.h"
#include "marking_menu.h"
#include "op_registry.h"
#include "ui_menus.h"
#include "ui_strips.h"

static const JsonValue* list_of(App* app, const char* key) {
    if (!app->prefs.profile_menus) return NULL;
    return interface_preset_menus(app->prefs.ui_preset, key);
}

static unsigned mode_bit(const App* app) {
    switch (app->mode) {
    case MODE_OBJECT: return MENU_MODE_OBJECT;
    case MODE_EDIT: return MENU_MODE_EDIT;
    case MODE_POSE: return MENU_MODE_POSE;
    case MODE_SCULPT: return MENU_MODE_SCULPT;
    case MODE_TEXTURE_PAINT: return MENU_MODE_TEXPAINT;
    default: return MENU_MODE_OTHER;
    }
}

// The last part of "root|sub|item": the item's own msgid.
static const char* path_leaf(const char* path) {
    const char* bar = strrchr(path, '|');
    return bar ? bar + 1 : path;
}

bool ui_menus_activate(App* app, const JsonValue* item) {
    MenuItem it;
    if (!menus_item_read(item, &it)) return false;
    if (it.kind == MENU_ITEM_ACTION) {
        ui_command_record(app, 'a', keymap_action_id((KmAction)it.action));
        ui_action_run(app, it.action, ED_VIEW3D);
        return true;
    }
    if (it.kind == MENU_ITEM_PATH) {
        ui_command_record(app, 'i', it.path);
        ui_menu_replay_later(it.path);
        return true;
    }
    if (it.kind == MENU_ITEM_OP) { // an operator of the registry, with the item's arguments
        char line[320];
        snprintf(line, sizeof line, "%s %s", it.op, it.args ? it.args : "");
        return ui_op_run(app, line, 'm') >= OP_NOTHING;
    }
    return false;
}

static void draw_items(App* app, const JsonValue* items, int depth) {
    if (depth > MENUS_DEPTH) return;
    for (size_t i = 0; i < json_len(items); i++) {
        const JsonValue* item = json_at(items, i);
        MenuItem it;
        if (!menus_item_read(item, &it)) continue;
        igPushID_Int((int)i);
        switch (it.kind) {
        case MENU_ITEM_SEPARATOR: igSeparator(); break;
        case MENU_ITEM_ACTION: {
            const char* label = it.name ? TR(it.name) : keymap_action_label((KmAction)it.action);
            // the click is recorded by the item itself (Repeat Last), so only the action runs here
            if (ui_menu_item(ICON_NONE, label, it.action, false, true)) ui_action_run(app, it.action, ED_VIEW3D);
            break;
        }
        case MENU_ITEM_MENU: {
            const UiMenuDef* d = ui_menu_def(it.menu);
            if (d && ui_begin_menu(d->icon, it.name ? TR(it.name) : TR(d->label), true)) {
                ui_menu_run(app, it.menu);
                ui_end_menu();
            }
            break;
        }
        case MENU_ITEM_INLINE: ui_menu_run(app, it.menu); break;
        case MENU_ITEM_PATH:
            if (ui_menu_item_text(ICON_NONE, it.name ? TR(it.name) : TR(path_leaf(it.path)), NULL, false, true)) ui_menus_activate(app, item);
            break;
        case MENU_ITEM_OP: {
            const OpDef* d = op_find(it.op);
            OpContext ctx;
            ui_op_context(app, &ctx);
            if (ui_menu_item_text(ICON_NONE, it.name ? TR(it.name) : op_label(d), NULL, false, d && (!d->poll || d->poll(&ctx, d)))) ui_menus_activate(app, item);
            break;
        }
        case MENU_ITEM_SUB:
            if (ui_begin_menu(ICON_NONE, TR(it.name), true)) {
                draw_items(app, it.items, depth + 1);
                ui_end_menu();
            }
            break;
        default: break;
        }
        igPopID();
    }
}

static const char* menu_label(const MenuDesc* d) {
    if (d->name && d->name[0]) return TR(d->name);
    const UiMenuDef* def = ui_menu_def(d->menu);
    return def ? TR(def->label) : "?";
}

static void menu_content(App* app, const MenuDesc* d) {
    if (d->kind == MENU_REGISTERED) ui_menu_run(app, d->menu);
    else draw_items(app, d->items, 1);
}

// --- the menu bar ---------------------------------------------------------------------------------------------------------

static void bar_menus(App* app, const JsonValue* menus, unsigned mode) {
    for (size_t i = 0; i < json_len(menus); i++) {
        MenuDesc d;
        if (!menus_menu_read(json_at(menus, i), &d) || d.kind == MENU_SET_SLOT || d.kind == MENU_MODE_SLOT || !(d.modes & mode)) continue;
        igPushID_Int((int)i);
        if (igBeginMenu(menu_label(&d), true)) {
            menu_content(app, &d);
            igEndMenu();
        }
        igPopID();
    }
}

int ui_menus_set_count(App* app) { return menus_set_count(list_of(app, "conjuntos")); }

const char* ui_menus_set_name(App* app, int at) { return menus_set_name(list_of(app, "conjuntos"), at); }

// The active set: the one the preferences name, the first when none has that name.
static int active_set(App* app, const JsonValue* sets) {
    int n = menus_set_count(sets);
    app->menu_set = 0;
    for (int i = 0; i < n; i++)
        if (strcmp(menus_set_name(sets, i), app->prefs.menu_set) == 0) app->menu_set = i;
    return app->menu_set;
}

int ui_menus_set_active(App* app) { return active_set(app, list_of(app, "conjuntos")); }

void ui_menus_set_pick(App* app, int at) {
    int n = ui_menus_set_count(app);
    if (n <= 0) return;
    at = ((at % n) + n) % n;
    snprintf(app->prefs.menu_set, sizeof app->prefs.menu_set, "%s", ui_menus_set_name(app, at));
    app->menu_set = at;
    app_prefs_changed(app);
    app_set_status(app, TR("Conjunto de menus: %s"), TR(ui_menus_set_name(app, at)));
}

// The active set: a menu with its name that lists the sets, then the set's own menus.
static void set_menus(App* app, unsigned mode) {
    const JsonValue* sets = list_of(app, "conjuntos");
    int n = menus_set_count(sets);
    if (n <= 0) return;
    active_set(app, sets);
    if (!ui_strips_shows(STRIP_STATUS_LINE)) { // the Status Line has the selector when it is there
        char label[96];
        snprintf(label, sizeof label, "[%s]###menu_set", TR(menus_set_name(sets, app->menu_set)));
        igPushStyleColor_U32(ImGuiCol_Text, g_theme.text_dim);
        bool open = igBeginMenu(label, true);
        igPopStyleColor(1);
        if (open) {
            for (int i = 0; i < n; i++)
                if (ui_menu_item(ICON_NONE, TR(menus_set_name(sets, i)), i < 5 ? KM_MENU_SET_1 + i : -1, i == app->menu_set, true)) ui_menus_set_pick(app, i);
            igEndMenu();
        } else {
            ui_tooltip(TR("Conjunto de menus: os menus à direita mudam com ele"), -1);
        }
    }
    igPushID_Str("menu_set_menus");
    bar_menus(app, menus_set_menus(sets, app->menu_set), mode);
    igPopID();
}

static int s_drawn[2]; // frames the profile's bar / header menus were drawn (the in-app test looks)

int ui_menus_drawn(int header) { return s_drawn[header ? 1 : 0]; }

bool ui_menus_bar_draw(App* app) {
    const JsonValue* bar = list_of(app, "barra");
    if (!json_len(bar)) return false;
    s_drawn[0]++;
    unsigned mode = mode_bit(app);
    bool slot = false;
    for (size_t i = 0; i < json_len(bar); i++) {
        MenuDesc d;
        if (!menus_menu_read(json_at(bar, i), &d)) continue;
        if (d.kind == MENU_SET_SLOT) {
            if (!slot) set_menus(app, mode);
            slot = true;
            continue;
        }
        if (d.kind == MENU_MODE_SLOT || !(d.modes & mode)) continue;
        igPushID_Int((int)i);
        if (igBeginMenu(menu_label(&d), true)) {
            menu_content(app, &d);
            igEndMenu();
        }
        igPopID();
    }
    if (!slot) set_menus(app, mode); // a bar that doesn't say where: at the end
    return true;
}

// --- the 3D view header ---------------------------------------------------------------------------------------------------

bool ui_menus_header_draw(App* app) {
    const JsonValue* header = list_of(app, "cabecalho");
    if (!json_len(header)) return false;
    s_drawn[1]++;
    unsigned mode = mode_bit(app);
    for (size_t i = 0; i < json_len(header); i++) {
        MenuDesc d;
        if (!menus_menu_read(json_at(header, i), &d) || d.kind == MENU_SET_SLOT) continue;
        if (d.kind == MENU_MODE_SLOT) {
            ui_vp_mode_menus(app);
            continue;
        }
        if (!(d.modes & mode)) continue;
        char id[32];
        snprintf(id, sizeof id, "vpm_data_%d", (int)i);
        if (ui_vp_menu_begin(menu_label(&d), id)) {
            menu_content(app, &d);
            ui_vp_menu_end();
        }
    }
    return true;
}

// --- the in-app test ------------------------------------------------------------------------------------------------------

static struct {
    const char* path; // "root|sub|...|item"
    bool found;
} s_find;

static void find_visit(void* user, const char* path, const char* item, IconId icon, int action, bool enabled) {
    (void)user, (void)icon, (void)action, (void)enabled;
    char full[512];
    snprintf(full, sizeof full, "%s|%s", path, item);
    if (strcmp(full, s_find.path) == 0) s_find.found = true;
}

static int test_items(App* app, const JsonValue* items, int depth, int* total) {
    int bad = 0;
    for (size_t i = 0; depth <= MENUS_DEPTH && i < json_len(items); i++) {
        MenuItem it;
        if (!menus_item_read(json_at(items, i), &it)) {
            bad++;
            continue;
        }
        if (it.kind == MENU_ITEM_SEPARATOR) continue;
        if (it.kind == MENU_ITEM_SUB) {
            bad += test_items(app, it.items, depth + 1, total);
            continue;
        }
        (*total)++;
        if (it.kind == MENU_ITEM_MENU || it.kind == MENU_ITEM_INLINE) {
            const UiMenuDef* d = ui_menu_def(it.menu);
            if (!d || !d->draw || strcmp(d->id, menus_reg_id(it.menu)) != 0) bad++;
        } else if (it.kind == MENU_ITEM_PATH) { // the item is there, in the menu it names
            char root[32];
            snprintf(root, sizeof root, "%.*s", (int)(strchr(it.path, '|') - it.path), it.path);
            s_find.path = it.path;
            s_find.found = false;
            ui_menu_collect(app, ui_menu_find(root), find_visit, NULL);
            if (!s_find.found) bad++;
        }
    }
    return bad;
}

static int test_menus(App* app, const JsonValue* menus, int* total) {
    int bad = 0;
    for (size_t i = 0; i < json_len(menus); i++) {
        MenuDesc d;
        if (!menus_menu_read(json_at(menus, i), &d)) {
            bad++;
            continue;
        }
        if (d.kind == MENU_REGISTERED) {
            const UiMenuDef* def = ui_menu_def(d.menu);
            (*total)++;
            if (!def || !def->draw || strcmp(def->id, menus_reg_id(d.menu)) != 0) bad++;
        } else if (d.kind == MENU_DATA) {
            bad += test_items(app, d.items, 1, total);
        }
    }
    return bad;
}

// A marking menu: the items of the ring (submenus gone into) and of the list.
static int test_marking(App* app, const JsonValue* menu, int depth, int* total) {
    MmMenu m;
    if (depth > MM_DEPTH || !mm_menu_read(menu, &m)) return 1;
    int bad = 0;
    for (int i = 0; i < MM_SLOTS; i++) {
        const JsonValue* item = m.slot[i];
        if (!item) continue;
        if (mm_is_submenu(item)) {
            bad += test_marking(app, item, depth + 1, total);
            continue;
        }
        JsonValue one; // the list test, on this one item
        memset(&one, 0, sizeof one);
        one.type = JSON_ARRAY;
        one.count = 1;
        one.items = (JsonValue*)item;
        bad += test_items(app, &one, 1, total);
    }
    return bad + test_items(app, m.list, 1, total);
}

int ui_menus_selftest(App* app, int* total) {
    int bad = 0, n = 0;
    for (int i = 0; i < UIMENU_COUNT; i++) { // the ids of the data are the ids of the table of menus
        const UiMenuDef* d = ui_menu_def(i);
        if (!d || !d->id || strcmp(d->id, menus_reg_id(i)) != 0) bad++;
    }
    if (menus_reg_count() != UIMENU_COUNT) bad++;
    bad += test_menus(app, list_of(app, "barra"), &n);
    bad += test_menus(app, list_of(app, "cabecalho"), &n);
    const JsonValue* sets = list_of(app, "conjuntos");
    for (int i = 0; i < menus_set_count(sets); i++) bad += test_menus(app, menus_set_menus(sets, i), &n);
    const JsonValue* marking = list_of(app, "marking");
    for (size_t i = 0; i < json_len(marking); i++) bad += test_marking(app, json_at(marking, i), 1, &n);
    if (total) *total = n;
    return bad;
}

const JsonValue* ui_menus_find_item(App* app, const char* menu_name, const char* what) {
    const JsonValue* bar = list_of(app, "barra");
    for (size_t i = 0; i < json_len(bar); i++) {
        MenuDesc d;
        if (!menus_menu_read(json_at(bar, i), &d) || d.kind != MENU_DATA || strcmp(d.name, menu_name) != 0) continue;
        for (size_t k = 0; k < json_len(d.items); k++) {
            const JsonValue* item = json_at(d.items, k);
            MenuItem it;
            if (!menus_item_read(item, &it)) continue;
            if (it.kind == MENU_ITEM_ACTION && strcmp(keymap_action_id((KmAction)it.action), what) == 0) return item;
            if (it.kind == MENU_ITEM_PATH && strcmp(it.path, what) == 0) return item;
        }
    }
    return NULL;
}

// One menu of the profile (a <menu> of the file) by itself: its label, and its content inside an open menu (MI18: the
// Hotbox's rows).
const char* ui_menus_label(const JsonValue* menu) {
    MenuDesc d;
    return menus_menu_read(menu, &d) ? menu_label(&d) : "?";
}

bool ui_menus_shows(App* app, const JsonValue* menu) {
    MenuDesc d;
    return menus_menu_read(menu, &d) && d.kind != MENU_SET_SLOT && d.kind != MENU_MODE_SLOT && (d.modes & mode_bit(app));
}

void ui_menus_content(App* app, const JsonValue* menu) {
    MenuDesc d;
    if (menus_menu_read(menu, &d)) menu_content(app, &d);
}

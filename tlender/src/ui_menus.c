// Menus as data (ui_menus.h): reading one item, the reader's checks and the lists of a profile.
#include "ui_menus.h"

#include <stdio.h>
#include <string.h>

#include "i18n.h"
#include "hotbox.h"
#include "marking_menu.h"
#include "op_registry.h"

// UiMenuId's order (ui.h)
static const char* const REG_IDS[] = { "add",    "snap", "uv",   "edge",     "shade", "key",    "pose",    "merge", "view",   "select", "object",
                                       "mesh",   "vertex", "face", "armature", "file",  "recent", "file_io", "edit",  "window", "render", "help",
                                       "add_mesh", "add_curve", "add_light", "add_armature", "add_hair", "add_field", "add_particles", "add_sim" };
#define REG_COUNT ((int)(sizeof REG_IDS / sizeof REG_IDS[0]))

int menus_reg_count(void) { return REG_COUNT; }
const char* menus_reg_id(int menu) { return menu >= 0 && menu < REG_COUNT ? REG_IDS[menu] : "?"; }

int menus_reg_find(const char* id) {
    if (!id) return -1;
    if (id[0] == '@') id++;
    for (int i = 0; i < REG_COUNT; i++)
        if (strcmp(REG_IDS[i], id) == 0) return i;
    return -1;
}

unsigned menus_mode_from_code(const char* code) {
    static const char* const codes[] = { "objeto", "edicao", "pose", "escultura", "pintura", "outro" };
    for (int i = 0; code && i < 6; i++)
        if (strcmp(codes[i], code) == 0) return 1u << i;
    return 0;
}

static int action_from_id(const char* id) {
    for (int a = 0; id && a < KM_ACTION_COUNT; a++)
        if (strcmp(keymap_action_id((KmAction)a), id) == 0) return a;
    return -1;
}

bool menus_item_read(const JsonValue* item, MenuItem* out) {
    memset(out, 0, sizeof *out);
    out->action = out->menu = -1;
    if (!item) return false;
    if (item->type == JSON_STRING) {
        const char* s = item->str;
        if (strcmp(s, "-") == 0) {
            out->kind = MENU_ITEM_SEPARATOR;
            return true;
        }
        if (s[0] == '@') {
            out->kind = MENU_ITEM_MENU;
            out->menu = menus_reg_find(s);
            return out->menu >= 0;
        }
        out->kind = MENU_ITEM_ACTION;
        out->action = action_from_id(s);
        return out->action >= 0;
    }
    if (item->type != JSON_OBJECT) return false;
    out->name = json_get_str(item, "nome", NULL);
    const char* v;
    if ((v = json_get_str(item, "acao", NULL)) != NULL) {
        out->kind = MENU_ITEM_ACTION;
        out->action = action_from_id(v);
        return out->action >= 0;
    }
    if ((v = json_get_str(item, "op", NULL)) != NULL) { // an operator of the registry: it exists and its arguments parse
        out->kind = MENU_ITEM_OP;
        out->op = v;
        out->args = json_get_str(item, "args", "");
        const OpDef* d = op_find(v);
        OpArgs parsed;
        return d && op_args_parse(d, out->args, &parsed, NULL, 0);
    }
    if ((v = json_get_str(item, "menu", NULL)) != NULL) {
        out->kind = MENU_ITEM_MENU;
        out->menu = menus_reg_find(v);
        return out->menu >= 0;
    }
    if ((v = json_get_str(item, "itens_de", NULL)) != NULL) {
        out->kind = MENU_ITEM_INLINE;
        out->menu = menus_reg_find(v);
        return out->menu >= 0;
    }
    if ((v = json_get_str(item, "item", NULL)) != NULL) {
        out->kind = MENU_ITEM_PATH;
        out->path = v;
        const char* bar = strchr(v, '|'); // "root|...|item": the root is a registered menu and there is an item
        char root[32];
        if (!bar || !bar[1] || (size_t)(bar - v) >= sizeof root) return false;
        memcpy(root, v, (size_t)(bar - v));
        root[bar - v] = '\0';
        return menus_reg_find(root) >= 0;
    }
    const JsonValue* items = json_get(item, "itens");
    if (items && items->type == JSON_ARRAY && out->name && out->name[0]) {
        out->kind = MENU_ITEM_SUB;
        out->items = items;
        return true;
    }
    return false;
}

bool menus_menu_read(const JsonValue* menu, MenuDesc* out) {
    memset(out, 0, sizeof *out);
    out->menu = -1;
    out->modes = MENU_MODE_ALL;
    if (!menu) return false;
    if (menu->type == JSON_STRING) {
        if (strcmp(menu->str, "@conjunto") == 0) {
            out->kind = MENU_SET_SLOT;
            return true;
        }
        if (strcmp(menu->str, "@modo") == 0) {
            out->kind = MENU_MODE_SLOT;
            return true;
        }
        out->kind = MENU_REGISTERED;
        out->menu = menu->str[0] == '@' ? menus_reg_find(menu->str) : -1;
        return out->menu >= 0;
    }
    if (menu->type != JSON_OBJECT) return false;
    out->name = json_get_str(menu, "nome", NULL);
    const JsonValue* modes = json_get(menu, "modos");
    if (modes) {
        out->modes = 0;
        for (size_t i = 0; i < json_len(modes); i++) out->modes |= menus_mode_from_code(json_str(json_at(modes, i), NULL));
    }
    const char* reg = json_get_str(menu, "menu", NULL);
    if (reg) {
        out->kind = MENU_REGISTERED;
        out->menu = menus_reg_find(reg);
        return out->menu >= 0;
    }
    out->kind = MENU_DATA;
    out->items = json_get(menu, "itens");
    return out->name && out->name[0] && out->items && out->items->type == JSON_ARRAY;
}

// --- the reader's checks ------------------------------------------------------------------------------------------------

static void say(UiProfileLog* log, const char* who, const char* text) {
    if (!log) return;
    log->errors++;
    if (log->count >= (int)(sizeof log->line / sizeof log->line[0])) return;
    snprintf(log->line[log->count++], sizeof log->line[0], "%s: %s", who, text);
}

// A short text of an item, for the log.
static void item_text(const JsonValue* item, char* out, size_t cap) {
    if (item && item->type == JSON_STRING) {
        snprintf(out, cap, "%s", item->str);
        return;
    }
    static const char* const keys[] = { "acao", "op", "menu", "itens_de", "item", "nome" };
    for (int i = 0; i < 6; i++) {
        const char* v = json_get_str(item, keys[i], NULL);
        if (v) {
            snprintf(out, cap, "%s: %s", keys[i], v);
            return;
        }
    }
    snprintf(out, cap, "?");
}

static bool check_items(const JsonValue* items, const char* where, int depth, const char* who, UiProfileLog* log) {
    bool ok = true;
    char text[260], what[120];
    if (depth > MENUS_DEPTH) {
        snprintf(text, sizeof text, TR("menus.%s: submenus demais um dentro do outro (máximo %d)"), where, MENUS_DEPTH);
        say(log, who, text);
        return false;
    }
    for (size_t i = 0; i < json_len(items); i++) {
        const JsonValue* item = json_at(items, i);
        MenuItem it;
        if (!menus_item_read(item, &it)) {
            item_text(item, what, sizeof what);
            snprintf(text, sizeof text, TR("menus.%s: item %d desconhecido (\"%s\")"), where, (int)i, what);
            say(log, who, text);
            ok = false;
            continue;
        }
        if (it.kind == MENU_ITEM_SUB && !check_items(it.items, where, depth + 1, who, log)) ok = false;
    }
    return ok;
}

static bool check_menus(const JsonValue* list, const char* where, int slot, const char* who, UiProfileLog* log) {
    char text[260], what[120], at[96];
    if (list->type != JSON_ARRAY) {
        snprintf(text, sizeof text, TR("\"%s\" precisa ser uma lista"), where);
        say(log, who, text);
        return false;
    }
    bool ok = true;
    if (list->count > MENUS_BAR_MAX) {
        snprintf(text, sizeof text, TR("menus.%s: menus demais (máximo %d)"), where, MENUS_BAR_MAX);
        say(log, who, text);
        ok = false;
    }
    for (uint32_t i = 0; i < list->count; i++) {
        const JsonValue* m = &list->items[i];
        MenuDesc d;
        bool read = menus_menu_read(m, &d);
        // a slot only where it means something: the set's in the bar, the mode's in the header
        if (read && (d.kind == MENU_SET_SLOT || d.kind == MENU_MODE_SLOT) && d.kind != slot) read = false;
        if (read && d.modes == 0) read = false; // "modos" with no known mode: it would never show
        if (!read) {
            item_text(m, what, sizeof what);
            snprintf(text, sizeof text, TR("menus.%s: menu %d desconhecido (\"%s\")"), where, (int)i, what);
            say(log, who, text);
            ok = false;
            continue;
        }
        if (d.kind != MENU_DATA) continue;
        snprintf(at, sizeof at, "%s.%s", where, d.name);
        if (!check_items(d.items, at, 1, who, log)) ok = false;
    }
    return ok;
}

bool menus_check(const JsonValue* menus, const char* who, UiProfileLog* log) {
    bool ok = true;
    char text[200], where[64];
    const JsonValue* bar = json_get(menus, "barra");
    if (bar && !check_menus(bar, "barra", MENU_SET_SLOT, who, log)) ok = false;
    const JsonValue* header = json_get(menus, "cabecalho");
    if (header && !check_menus(header, "cabecalho", MENU_MODE_SLOT, who, log)) ok = false;
    if (!mm_check(json_get(menus, "marking"), who, log)) ok = false; // the marking menus (marking_menu.h)
    if (!hotbox_check(json_get(menus, "hotbox"), who, log)) ok = false; // the Hotbox's zones (hotbox.h)
    const JsonValue* sets = json_get(menus, "conjuntos");
    if (!sets) return ok;
    if (sets->type != JSON_ARRAY || sets->count > MENUS_SETS_MAX) {
        snprintf(text, sizeof text, TR("menus.conjuntos precisa ser uma lista de até %d conjuntos"), MENUS_SETS_MAX);
        say(log, who, text);
        return false;
    }
    for (uint32_t i = 0; i < sets->count; i++) {
        const char* name = json_get_str(&sets->items[i], "nome", NULL);
        const JsonValue* list = json_get(&sets->items[i], "menus");
        if (!name || !name[0] || !list) {
            snprintf(text, sizeof text, TR("menus.conjuntos[%d] precisa de \"nome\" e \"menus\""), (int)i);
            say(log, who, text);
            ok = false;
            continue;
        }
        snprintf(where, sizeof where, "conjuntos.%s", name);
        if (!check_menus(list, where, -1, who, log)) ok = false;
    }
    return ok;
}

// --- the lists of a profile ---------------------------------------------------------------------------------------------

const JsonValue* menus_of_profile(const UiProfileSet* set, int index, const char* key) {
    const JsonValue* v = ui_profile_layer_value(set, index, UIPL_MENUS, key);
    return v && v->type == JSON_ARRAY ? v : NULL;
}

int menus_set_count(const JsonValue* sets) { return (int)json_len(sets); }
const char* menus_set_name(const JsonValue* sets, int at) { return json_get_str(json_at(sets, (size_t)at), "nome", ""); }
const JsonValue* menus_set_menus(const JsonValue* sets, int at) { return json_get(json_at(sets, (size_t)at), "menus"); }

static int count_items(const JsonValue* items, int depth) {
    int n = 0;
    for (size_t i = 0; depth <= MENUS_DEPTH && i < json_len(items); i++) {
        MenuItem it;
        if (!menus_item_read(json_at(items, i), &it) || it.kind == MENU_ITEM_SEPARATOR) continue;
        n += it.kind == MENU_ITEM_SUB ? count_items(it.items, depth + 1) : 1;
    }
    return n;
}

int menus_count_items(const JsonValue* menus) {
    int n = 0;
    for (size_t i = 0; i < json_len(menus); i++) {
        MenuDesc d;
        if (!menus_menu_read(json_at(menus, i), &d)) continue;
        if (d.kind == MENU_REGISTERED) n++;
        else if (d.kind == MENU_DATA) n += count_items(d.items, 1);
    }
    return n;
}

const char* menus_item_key(const MenuItem* it, char* buf, size_t cap) {
    switch (it->kind) {
    case MENU_ITEM_ACTION: return keymap_action_id((KmAction)it->action);
    case MENU_ITEM_PATH: return it->path;
    case MENU_ITEM_OP: return it->op;
    case MENU_ITEM_MENU:
    case MENU_ITEM_INLINE: snprintf(buf, cap, "@%s", menus_reg_id(it->menu)); return buf;
    default: return NULL;
    }
}

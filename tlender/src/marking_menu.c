// Marking menus as data (marking_menu.h): the geometry, the stroke, reading a menu and the reader's checks.
#include "marking_menu.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "i18n.h"
#include "ui_menus.h"

static const char* const KEYS[MM_SLOTS] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
static const float DIRS[MM_SLOTS][2] = { { 0, -1 },          { 0.7071f, -0.7071f }, { 1, 0 },  { 0.7071f, 0.7071f },
                                         { 0, 1 },           { -0.7071f, 0.7071f }, { -1, 0 }, { -0.7071f, -0.7071f } };

const char* mm_slot_key(int slot) { return slot >= 0 && slot < MM_SLOTS ? KEYS[slot] : "?"; }

int mm_slot_from_key(const char* key) {
    for (int i = 0; key && i < MM_SLOTS; i++)
        if (strcmp(KEYS[i], key) == 0) return i;
    return -1;
}

void mm_slot_dir(int slot, float* x, float* y) {
    *x = slot >= 0 && slot < MM_SLOTS ? DIRS[slot][0] : 0.0f;
    *y = slot >= 0 && slot < MM_SLOTS ? DIRS[slot][1] : 0.0f;
}

int mm_slot(float dx, float dy, float dead) {
    float d = sqrtf(dx * dx + dy * dy);
    if (d < dead || d <= 0.0f) return -1;
    int best = -1;
    float best_dot = -2.0f;
    for (int i = 0; i < MM_SLOTS; i++) {
        float dot = (dx * DIRS[i][0] + dy * DIRS[i][1]) / d;
        if (dot > best_dot) best_dot = dot, best = i;
    }
    return best;
}

int mm_stroke(const float (*points)[2], int count, float min_len, int* out, int cap) {
    if (count < 2 || min_len <= 0.0f) return 0;
    // the stroke in steps of min_len: the direction of each one
    enum { STEPS = 128 };
    int steps[STEPS], n_steps = 0;
    float ax = points[0][0], ay = points[0][1];
    for (int i = 1; i < count && n_steps < STEPS; i++) {
        int slot = mm_slot(points[i][0] - ax, points[i][1] - ay, min_len);
        if (slot < 0) continue;
        steps[n_steps++] = slot;
        ax = points[i][0], ay = points[i][1];
    }
    int whole = mm_slot(points[count - 1][0] - points[0][0], points[count - 1][1] - points[0][1], min_len);
    if (n_steps == 0) return 0; // never left the dead zone
    int n = 0, last = -1;
    if (n_steps >= 3) { // a part is two steps or more the same way: a lone step is the hand shaking
        for (int i = 0; i < n_steps;) {
            int j = i;
            while (j < n_steps && steps[j] == steps[i]) j++;
            if (j - i >= 2 && steps[i] != last) {
                if (n < cap) out[n] = steps[i];
                n++;
                last = steps[i];
            }
            i = j;
        }
    }
    if (n == 0) { // short, or between two directions all the way: the way from the first point to the last
        int slot = whole >= 0 ? whole : steps[n_steps - 1];
        if (cap > 0) out[0] = slot;
        n = 1;
    }
    return n;
}

bool mm_menu_read(const JsonValue* menu, MmMenu* out) {
    memset(out, 0, sizeof *out);
    if (!menu || menu->type != JSON_OBJECT) return false;
    const JsonValue* radial = json_get(menu, "radial");
    if (!radial || radial->type != JSON_OBJECT) return false;
    out->name = json_get_str(menu, "nome", "");
    for (int i = 0; i < MM_SLOTS; i++) out->slot[i] = json_get(radial, KEYS[i]);
    const JsonValue* list = json_get(menu, "lista");
    out->list = list && list->type == JSON_ARRAY ? list : NULL;
    return true;
}

bool mm_is_submenu(const JsonValue* item) { return item && item->type == JSON_OBJECT && json_get(item, "radial") != NULL; }

const JsonValue* mm_walk(const JsonValue* menu, const int* slots, int count) {
    const JsonValue* at = menu;
    for (int i = 0; i < count; i++) {
        MmMenu m;
        if (!mm_menu_read(at, &m) || slots[i] < 0 || slots[i] >= MM_SLOTS) return NULL;
        const JsonValue* item = m.slot[slots[i]];
        if (!item) return NULL;
        if (i + 1 == count) return item;
        if (!mm_is_submenu(item)) return NULL; // the stroke goes on past an item
        at = item;
    }
    return NULL;
}

static int button_from_code(const char* code) {
    static const char* const codes[3] = { "esquerdo", "direito", "meio" };
    for (int i = 0; code && i < 3; i++)
        if (strcmp(codes[i], code) == 0) return i;
    return -1;
}

static int mods_from_code(const char* code) {
    static const char* const codes[4] = { "", "shift", "ctrl", "ctrl+shift" };
    for (int i = 0; code && i < 4; i++)
        if (strcmp(codes[i], code) == 0) return i; // the index is the mask: 1 shift, 2 ctrl
    return -1;
}

static unsigned when_modes(const JsonValue* when) {
    const JsonValue* modes = json_get(when, "modos");
    if (!modes) return MENU_MODE_ALL;
    unsigned bits = 0;
    for (size_t i = 0; i < json_len(modes); i++) bits |= menus_mode_from_code(json_str(json_at(modes, i), NULL));
    return bits;
}

const JsonValue* mm_find(const JsonValue* marking, int button, unsigned mods, unsigned mode_bit) {
    for (size_t i = 0; i < json_len(marking); i++) {
        const JsonValue* menu = json_at(marking, i);
        const JsonValue* when = json_get(menu, "quando");
        if (button_from_code(json_get_str(when, "botao", "direito")) != button) continue;
        if (mods_from_code(json_get_str(when, "mod", "")) != (int)mods) continue;
        if (!(when_modes(when) & mode_bit)) continue;
        return menu;
    }
    return NULL;
}

// --- the reader's checks ------------------------------------------------------------------------------------------------

static void say(UiProfileLog* log, const char* who, const char* text) {
    if (!log) return;
    log->errors++;
    if (log->count >= (int)(sizeof log->line / sizeof log->line[0])) return;
    snprintf(log->line[log->count++], sizeof log->line[0], "%s: %s", who, text);
}

static bool check_list(const JsonValue* list, const char* where, const char* who, UiProfileLog* log) {
    bool ok = true;
    char text[260];
    for (size_t i = 0; i < json_len(list); i++) {
        MenuItem it;
        if (menus_item_read(json_at(list, i), &it) && it.kind != MENU_ITEM_SUB && it.kind != MENU_ITEM_INLINE) continue;
        snprintf(text, sizeof text, TR("menus.marking.%s: item %d da lista desconhecido"), where, (int)i);
        say(log, who, text);
        ok = false;
    }
    return ok;
}

static bool check_menu(const JsonValue* menu, const char* where, int depth, const char* who, UiProfileLog* log) {
    char text[260];
    MmMenu m;
    if (depth > MM_DEPTH || !mm_menu_read(menu, &m)) {
        snprintf(text, sizeof text, depth > MM_DEPTH ? TR("menus.marking.%s: menus radiais demais um dentro do outro (máximo %d)")
                                                     : TR("menus.marking.%s: precisa de \"radial\" (as direções N, NE, E, SE, S, SW, W, NW)"),
                 where, MM_DEPTH);
        say(log, who, text);
        return false;
    }
    bool ok = true;
    const JsonValue* radial = json_get(menu, "radial");
    for (uint32_t k = 0; k < radial->count; k++) // a key that is not a direction
        if (mm_slot_from_key(radial->members[k].key) < 0) {
            snprintf(text, sizeof text, TR("menus.marking.%s: direção desconhecida \"%s\""), where, radial->members[k].key);
            say(log, who, text);
            ok = false;
        }
    for (int i = 0; i < MM_SLOTS; i++) {
        const JsonValue* item = m.slot[i];
        if (!item) continue;
        if (mm_is_submenu(item)) {
            char sub[96];
            snprintf(sub, sizeof sub, "%s.%s", where, KEYS[i]);
            if (!json_get_str(item, "nome", NULL)) {
                snprintf(text, sizeof text, TR("menus.marking.%s: o submenu precisa de \"nome\""), sub);
                say(log, who, text);
                ok = false;
            }
            if (!check_menu(item, sub, depth + 1, who, log)) ok = false;
            continue;
        }
        MenuItem it; // an item of the ring: an action, an item by its path, or a registered menu (opens as a popup)
        if (menus_item_read(item, &it) && (it.kind == MENU_ITEM_ACTION || it.kind == MENU_ITEM_PATH || it.kind == MENU_ITEM_MENU || it.kind == MENU_ITEM_OP)) continue;
        snprintf(text, sizeof text, TR("menus.marking.%s: item da direção %s desconhecido"), where, KEYS[i]);
        say(log, who, text);
        ok = false;
    }
    if (m.list && !check_list(m.list, where, who, log)) ok = false;
    return ok;
}

bool mm_check(const JsonValue* marking, const char* who, UiProfileLog* log) {
    char text[260];
    if (!marking) return true;
    if (marking->type != JSON_ARRAY) {
        snprintf(text, sizeof text, TR("\"%s\" precisa ser uma lista"), "menus.marking");
        say(log, who, text);
        return false;
    }
    bool ok = true;
    for (uint32_t i = 0; i < marking->count; i++) {
        const JsonValue* menu = &marking->items[i];
        char where[64];
        snprintf(where, sizeof where, "%s", json_get_str(menu, "nome", "?"));
        const JsonValue* when = json_get(menu, "quando");
        if (when && (button_from_code(json_get_str(when, "botao", "direito")) < 0 || mods_from_code(json_get_str(when, "mod", "")) < 0 ||
                     when_modes(when) == 0)) {
            snprintf(text, sizeof text, TR("menus.marking.%s: \"quando\" com botão, modificador ou modo desconhecido"), where);
            say(log, who, text);
            ok = false;
        }
        if (!check_menu(menu, where, 1, who, log)) ok = false;
    }
    return ok;
}

static int count_menu(const JsonValue* menu, int depth) {
    MmMenu m;
    if (depth > MM_DEPTH || !mm_menu_read(menu, &m)) return 0;
    int n = 0;
    for (int i = 0; i < MM_SLOTS; i++) {
        if (!m.slot[i]) continue;
        n += mm_is_submenu(m.slot[i]) ? count_menu(m.slot[i], depth + 1) : 1;
    }
    for (size_t i = 0; i < json_len(m.list); i++) {
        MenuItem it;
        if (menus_item_read(json_at(m.list, i), &it) && it.kind != MENU_ITEM_SEPARATOR) n++;
    }
    return n;
}

int mm_count_items(const JsonValue* marking) {
    int n = 0;
    for (size_t i = 0; i < json_len(marking); i++) n += count_menu(json_at(marking, i), 1);
    return n;
}

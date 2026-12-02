// The window's strips (ui_strips.h): the reader's checks, the list of a profile and the geometry.
#include "ui_strips.h"

#include <stdio.h>
#include <string.h>

#include "i18n.h"
#include "ui_menus.h"

static const char* const SIDE_KEYS[STRIP_SIDE_COUNT] = { "topo", "base", "esquerda", "direita" };
static const char* const KIND_CODES[STRIP_KIND_COUNT] = { "barra_menus", "barra_status", "acoes",        "ajuda",        "tool_box",
                                                          "time_slider", "range_slider", "linha_comando", "channel_box", "status_line", "shelf" };
// (the order is StripKind's)

const char* strip_side_key(int side) { return side >= 0 && side < STRIP_SIDE_COUNT ? SIDE_KEYS[side] : "?"; }
const char* strip_kind_code(int kind) { return kind >= 0 && kind < STRIP_KIND_COUNT ? KIND_CODES[kind] : "?"; }

int strip_kind_from_code(const char* code) {
    for (int i = 0; code && i < STRIP_KIND_COUNT; i++)
        if (strcmp(code, KIND_CODES[i]) == 0) return i;
    return -1;
}

bool strip_kind_drawn(int kind) {
    return kind == STRIP_ACTIONS || kind == STRIP_HELP || kind == STRIP_TOOL_BOX || kind == STRIP_TIME_SLIDER || kind == STRIP_RANGE_SLIDER ||
           kind == STRIP_COMMAND_LINE || kind == STRIP_CHANNEL_BOX || kind == STRIP_STATUS_LINE || kind == STRIP_SHELF;
}

bool strip_kind_on_side(int kind, int side) {
    if (kind == STRIP_MENU_BAR) return side == STRIP_TOP;
    if (kind == STRIP_STATUS_BAR) return side == STRIP_BOTTOM;
    if (kind == STRIP_ACTIONS) return side >= 0 && side < STRIP_SIDE_COUNT;
    if (kind == STRIP_TOOL_BOX || kind == STRIP_CHANNEL_BOX) return side == STRIP_LEFT || side == STRIP_RIGHT;
    return side == STRIP_TOP || side == STRIP_BOTTOM;
}

static void say(UiProfileLog* log, bool error, const char* who, const char* text) {
    if (!log) return;
    if (error) log->errors++;
    else log->warnings++;
    if (log->count >= (int)(sizeof log->line / sizeof log->line[0])) return;
    snprintf(log->line[log->count++], sizeof log->line[0], "%s: %s", who, text);
}

static int action_from_id(const char* id) {
    for (int a = 0; id && a < KM_ACTION_COUNT; a++)
        if (strcmp(keymap_action_id((KmAction)a), id) == 0) return a;
    return -1;
}

// One item of a side: its kind and the rest. False when it is not a strip at all.
static bool read_item(const JsonValue* item, int side, Strip* out) {
    memset(out, 0, sizeof *out);
    out->side = side;
    const char* code = item->type == JSON_STRING ? item->str : json_get_str(item, "tipo", NULL);
    out->kind = strip_kind_from_code(code);
    if (out->kind < 0) return false;
    if (item->type != JSON_OBJECT) return true;
    out->data = item;
    out->size = (float)json_get_num(item, "altura", 0.0);
    const JsonValue* acts = json_get(item, "acoes");
    for (size_t i = 0; i < json_len(acts) && out->action_count < STRIP_ACTIONS_MAX; i++) {
        int a = action_from_id(json_str(json_at(acts, i), NULL));
        if (a >= 0) out->actions[out->action_count++] = a;
    }
    return true;
}

bool strips_check(const JsonValue* window, const char* who, UiProfileLog* log) {
    bool ok = true;
    int total = 0;
    char text[200];
    for (int side = 0; side < STRIP_SIDE_COUNT; side++) {
        const JsonValue* list = json_get(window, SIDE_KEYS[side]);
        if (!list) continue;
        if (list->type != JSON_ARRAY) {
            snprintf(text, sizeof text, TR("\"%s\" precisa ser uma lista"), SIDE_KEYS[side]);
            say(log, true, who, text);
            ok = false;
            continue;
        }
        for (uint32_t i = 0; i < list->count; i++) {
            const JsonValue* item = &list->items[i];
            Strip s;
            const char* code = item->type == JSON_STRING ? item->str : json_get_str(item, "tipo", "");
            if ((item->type != JSON_STRING && item->type != JSON_OBJECT) || !read_item(item, side, &s)) {
                snprintf(text, sizeof text, TR("janela.%s[%d]: tipo de faixa desconhecido \"%s\""), SIDE_KEYS[side], (int)i, code);
                say(log, true, who, text);
                ok = false;
                continue;
            }
            // the menu bar and the status bar are always there: naming them is fine only in their own place
            bool fixed = s.kind == STRIP_MENU_BAR || s.kind == STRIP_STATUS_BAR;
            bool place = !fixed || (s.kind == STRIP_MENU_BAR && i == 0) || (s.kind == STRIP_STATUS_BAR && i + 1 == list->count);
            if (!strip_kind_on_side(s.kind, side) || !place) {
                snprintf(text, sizeof text, TR("janela.%s[%d]: a faixa \"%s\" não pode ficar aí"), SIDE_KEYS[side], (int)i, code);
                say(log, true, who, text);
                ok = false;
                continue;
            }
            if (s.size < 0.0f || s.size > 400.0f) {
                snprintf(text, sizeof text, TR("janela.%s[%d]: \"altura\" entre 0 e 400"), SIDE_KEYS[side], (int)i);
                say(log, true, who, text);
                ok = false;
            }
            if (s.kind == STRIP_ACTIONS) {
                const JsonValue* acts = json_get(item, "acoes");
                size_t n = json_len(acts);
                if (!n || n > STRIP_ACTIONS_MAX) {
                    snprintf(text, sizeof text, TR("janela.%s[%d]: \"acoes\" precisa de 1 a %d ações"), SIDE_KEYS[side], (int)i, STRIP_ACTIONS_MAX);
                    say(log, true, who, text);
                    ok = false;
                }
                for (size_t k = 0; k < n && k < STRIP_ACTIONS_MAX; k++) {
                    const char* id = json_str(json_at(acts, k), "");
                    if (action_from_id(id) >= 0) continue;
                    snprintf(text, sizeof text, TR("janela.%s[%d]: ação desconhecida \"%s\""), SIDE_KEYS[side], (int)i, id);
                    say(log, true, who, text);
                    ok = false;
                }
            }
            if (s.kind == STRIP_SHELF && item->type == JSON_OBJECT) { // the tabs: a name and items the menus know
                const JsonValue* tabs = json_get(item, "abas");
                bool bad_tabs = tabs && (tabs->type != JSON_ARRAY || tabs->count > STRIP_SHELF_TABS);
                for (size_t t = 0; !bad_tabs && t < json_len(tabs); t++) {
                    const JsonValue* tab = json_at(tabs, t);
                    const char* name = json_get_str(tab, "nome", "");
                    const JsonValue* items = json_get(tab, "itens");
                    if (!name[0] || !items || items->type != JSON_ARRAY) {
                        snprintf(text, sizeof text, TR("janela.%s[%d]: a aba %d do shelf precisa de \"nome\" e \"itens\""), SIDE_KEYS[side], (int)i, (int)t);
                        say(log, true, who, text);
                        ok = false;
                        continue;
                    }
                    for (size_t k = 0; k < json_len(items); k++) {
                        MenuItem it;
                        if (menus_item_read(json_at(items, k), &it) &&
                            (it.kind == MENU_ITEM_ACTION || it.kind == MENU_ITEM_PATH || it.kind == MENU_ITEM_MENU || it.kind == MENU_ITEM_SEPARATOR ||
                             it.kind == MENU_ITEM_OP))
                            continue;
                        snprintf(text, sizeof text, TR("janela.%s[%d]: shelf, aba \"%s\": item %d desconhecido"), SIDE_KEYS[side], (int)i, name, (int)k);
                        say(log, true, who, text);
                        ok = false;
                    }
                }
                if (bad_tabs) {
                    snprintf(text, sizeof text, TR("janela.%s[%d]: \"abas\" precisa ser uma lista de até %d abas"), SIDE_KEYS[side], (int)i, STRIP_SHELF_TABS);
                    say(log, true, who, text);
                    ok = false;
                }
            }
            if (!fixed && !strip_kind_drawn(s.kind)) {
                snprintf(text, sizeof text, TR("janela.%s[%d]: a faixa \"%s\" ainda não tem conteúdo (não aparece)"), SIDE_KEYS[side], (int)i, code);
                say(log, false, who, text);
            }
            if (!fixed) total++;
        }
    }
    if (total > STRIP_MAX) {
        snprintf(text, sizeof text, TR("janela: faixas demais (máximo %d)"), STRIP_MAX);
        say(log, true, who, text);
        ok = false;
    }
    return ok;
}

void strips_of_profile(const UiProfileSet* set, int index, StripLayout* out) {
    memset(out, 0, sizeof *out);
    for (int side = 0; side < STRIP_SIDE_COUNT; side++) {
        const JsonValue* list = ui_profile_layer_value(set, index, UIPL_WINDOW, SIDE_KEYS[side]);
        for (size_t i = 0; i < json_len(list) && out->count < STRIP_MAX; i++) {
            Strip s;
            if (!read_item(json_at(list, i), side, &s) || !strip_kind_drawn(s.kind)) continue;
            out->items[out->count++] = s;
        }
    }
}

void strips_place(const StripLayout* l, const float* thick, float rect[4], float out[][4]) {
    float x = rect[0], y = rect[1], w = rect[2], h = rect[3];
    for (int i = 0; i < l->count; i++) out[i][0] = out[i][1] = out[i][2] = out[i][3] = 0.0f;
    // the top, from the top down
    for (int i = 0; i < l->count; i++) {
        if (l->items[i].side != STRIP_TOP || thick[i] <= 0.0f) continue;
        float t = thick[i] < h - 1.0f ? thick[i] : (h > 1.0f ? h - 1.0f : 0.0f);
        out[i][0] = x, out[i][1] = y, out[i][2] = w, out[i][3] = t;
        y += t;
        h -= t;
    }
    // the bottom: the last one of the list touches the edge
    for (int i = l->count - 1; i >= 0; i--) {
        if (l->items[i].side != STRIP_BOTTOM || thick[i] <= 0.0f) continue;
        float t = thick[i] < h - 1.0f ? thick[i] : (h > 1.0f ? h - 1.0f : 0.0f);
        out[i][0] = x, out[i][1] = y + h - t, out[i][2] = w, out[i][3] = t;
        h -= t;
    }
    // the sides, between the two, from the edge inward
    for (int i = 0; i < l->count; i++) {
        if (l->items[i].side != STRIP_LEFT || thick[i] <= 0.0f) continue;
        float t = thick[i] < w - 1.0f ? thick[i] : (w > 1.0f ? w - 1.0f : 0.0f);
        out[i][0] = x, out[i][1] = y, out[i][2] = t, out[i][3] = h;
        x += t;
        w -= t;
    }
    for (int i = 0; i < l->count; i++) {
        if (l->items[i].side != STRIP_RIGHT || thick[i] <= 0.0f) continue;
        float t = thick[i] < w - 1.0f ? thick[i] : (w > 1.0f ? w - 1.0f : 0.0f);
        out[i][0] = x + w - t, out[i][1] = y, out[i][2] = t, out[i][3] = h;
        w -= t;
    }
    rect[0] = x, rect[1] = y, rect[2] = w > 1.0f ? w : 1.0f, rect[3] = h > 1.0f ? h : 1.0f;
}

void strip_collapse_key(const StripLayout* l, int index, char* out, size_t cap) {
    int nth = 0;
    for (int i = 0; i < index; i++)
        if (l->items[i].side == l->items[index].side) nth++;
    snprintf(out, cap, "faixa:%s:%d:%s", strip_side_key(l->items[index].side), nth, strip_kind_code(l->items[index].kind));
}

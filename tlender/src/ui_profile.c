// Interface profiles as data (ui_profile.h): the reader of perfil.json, the inheritance and the checks.
#include "ui_profile.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "icon_pack.h"
#include "screen.h"
#include "theme.h"
#include "ui_menus.h"
#include "ui_strips.h"

static const char* const LAYER_KEYS[UIPL_COUNT] = { "tema", "icones", "janela", "menus", "teclas", "mouse", "termos",
                                                    "comportamentos", "cena_nova", "ajuda" };
// The JSON type of each layer ("teclas" is a list, the others are objects)
static bool layer_is_array(int layer) { return layer == UIPL_KEYS; }

const char* ui_profile_layer_key(int layer) { return layer >= 0 && layer < UIPL_COUNT ? LAYER_KEYS[layer] : "?"; }

static const char* const NAV_CODES[NAV_STYLE_COUNT] = { "blender", "alt", "houdini", "voo" };

const char* ui_profile_nav_code(int nav) { return nav >= 0 && nav < NAV_STYLE_COUNT ? NAV_CODES[nav] : NAV_CODES[0]; }

// --- The log ---------------------------------------------------------------------------------------------------------

static void say(UiProfileLog* log, bool error, const char* who, const char* fmt, ...) {
    if (!log) return;
    if (error) log->errors++;
    else log->warnings++;
    if (log->count >= (int)(sizeof log->line / sizeof log->line[0])) return;
    char* out = log->line[log->count++];
    size_t cap = sizeof log->line[0];
    int n = snprintf(out, cap, "%s: ", who);
    if (n < 0 || (size_t)n >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(out + n, cap - (size_t)n, fmt, ap);
    va_end(ap);
}

// --- One file --------------------------------------------------------------------------------------------------------

static bool code_ok(const char* s) {
    if (!s || !s[0] || strlen(s) >= sizeof ((UiProfile*)0)->code) return false;
    for (const char* c = s; *c; c++)
        if (!(islower((unsigned char)*c) || isdigit((unsigned char)*c) || *c == '_')) return false;
    return true;
}

static int action_from_id(const char* id) {
    for (int a = 0; a < KM_ACTION_COUNT; a++)
        if (strcmp(keymap_action_id((KmAction)a), id) == 0) return a;
    return -1;
}

static bool is_top_key(const char* k) {
    static const char* const keys[] = { "codigo", "nome", "sobre", "versao", "herda", "personalizacao", "congelado" };
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
        if (strcmp(k, keys[i]) == 0) return true;
    for (int l = 0; l < UIPL_COUNT; l++)
        if (strcmp(k, LAYER_KEYS[l]) == 0) return true;
    return false;
}

static bool read_keys(UiProfile* p, const JsonValue* arr, const char* who, UiProfileLog* log) {
    size_t n = json_len(arr);
    bool ok = true;
    p->keys = n ? calloc(n, sizeof *p->keys) : NULL;
    if (n && !p->keys) return false;
    for (size_t i = 0; i < n; i++) {
        const JsonValue* e = json_at(arr, i);
        size_t en = json_len(e);
        const char* id = json_str(json_at(e, 0), NULL);
        const char* c0 = json_str(json_at(e, 1), NULL);
        const char* c1 = en > 2 ? json_str(json_at(e, 2), NULL) : "";
        if (en < 2 || en > 3 || !id || !c0 || !c1) {
            say(log, true, who, TR("teclas[%d]: esperado [ação, atalho, segundo atalho]"), (int)i);
            ok = false;
            continue;
        }
        if (strncmp(id, "@toque_segurar:", 15) == 0) { // ["@toque_segurar:Space", "<tap action>", "<hold action>"]
            KmChord key = { 0, 0 };
            int tap = action_from_id(c0), hold = en > 2 ? (strcmp(c1, "@hotbox") == 0 ? KM_TAP_HOTBOX : action_from_id(c1)) : -1;
            if (!keymap_parse_chord(id + 15, &key) || !key.key || tap < 0 || (hold < 0 && hold != KM_TAP_HOTBOX) || p->tap_count >= UI_PROFILE_TAPS) {
                say(log, true, who, TR("teclas[%d]: esperado [\"@toque_segurar:<tecla>\", ação do toque, ação de segurar]"), (int)i);
                ok = false;
                continue;
            }
            UiProfileTap* t = &p->taps[p->tap_count++];
            t->key = id + 15;
            t->tap = tap;
            t->hold = hold;
            continue;
        }
        if (id[0] == '@') { // sequences and the rest: the format is reserved, nothing runs them yet
            say(log, false, who, TR("teclas[%d]: \"%s\" ainda não tem efeito (reservado)"), (int)i, id);
            continue;
        }
        int action = action_from_id(id);
        if (action < 0) {
            say(log, true, who, TR("teclas[%d]: ação desconhecida \"%s\""), (int)i, id);
            ok = false;
            continue;
        }
        KmChord c;
        const char* bad = !keymap_parse_chord(c0, &c) ? c0 : (!keymap_parse_chord(c1, &c) ? c1 : NULL);
        if (bad) {
            say(log, true, who, TR("teclas[%d]: atalho que não lê \"%s\""), (int)i, bad);
            ok = false;
            continue;
        }
        bool twice = false;
        for (int k = 0; k < p->key_count; k++) twice |= p->keys[k].action == action;
        if (twice) {
            say(log, true, who, TR("teclas[%d]: a ação \"%s\" aparece duas vezes"), (int)i, id);
            ok = false;
            continue;
        }
        KeymapBinding* b = &p->keys[p->key_count++];
        b->action = action;
        b->chord[0] = c0;
        b->chord[1] = c1;
    }
    return ok;
}

static bool read_tabs(UiProfile* p, const JsonValue* arr, const char* who, UiProfileLog* log) {
    size_t n = json_len(arr);
    bool ok = true;
    p->has_tabs = true;
    p->tabs = n ? calloc(n, sizeof *p->tabs) : NULL;
    if (n && !p->tabs) return false;
    Screen* scratch = malloc(sizeof *scratch);
    for (size_t i = 0; i < n; i++) {
        const JsonValue* e = json_at(arr, i);
        const char* kind = json_get_str(e, "tipo", "");
        const char* name = json_get_str(e, "nome", "");
        const JsonValue* areas = json_get(e, "areas");
        int k = workspace_kind_from_code(kind);
        if (k < 0) {
            say(log, true, who, TR("janela.layouts[%d]: tipo de aba desconhecido \"%s\""), (int)i, kind);
            ok = false;
            continue;
        }
        if (!name[0] || strchr(name, '|')) {
            say(log, true, who, TR("janela.layouts[%d]: sem \"nome\" (ou com |)"), (int)i);
            ok = false;
            continue;
        }
        const char* layout = areas ? json_str(areas, NULL) : NULL;
        if (areas && (!layout || !scratch || !screen_from_text(scratch, layout, 1000))) {
            say(log, true, who, TR("janela.layouts[%d]: \"areas\" não lê"), (int)i);
            ok = false;
            continue;
        }
        UiProfileTab* t = &p->tabs[p->tab_count++];
        t->kind = k;
        t->name = name;
        t->layout = layout;
    }
    free(scratch);
    return ok;
}

bool ui_profile_parse(UiProfile* p, const char* text, size_t len, const char* label, UiProfileLog* log) {
    memset(p, 0, sizeof *p);
    p->base_index = -1;
    p->theme = p->nav = -1;
    const char* who = label && label[0] ? label : "?";
    char err[160] = "";
    if (!json_parse_ex(text, len, JSON_COMMENTS, &p->doc, err, sizeof err)) {
        say(log, true, who, TR("JSON inválido: %s"), err);
        return false;
    }
    const JsonValue* root = &p->doc.root;
    bool ok = true;
    if (root->type != JSON_OBJECT) {
        say(log, true, who, TR("o arquivo precisa ser um objeto"));
        ok = false;
    }
    const char* code = json_get_str(root, "codigo", NULL);
    if (ok && !code_ok(code)) {
        say(log, true, who, TR("\"codigo\" ausente ou inválido (letras minúsculas, números e _)"));
        ok = false;
    }
    if (!ok) {
        ui_profile_free(p);
        return false;
    }
    snprintf(p->code, sizeof p->code, "%s", code);
    who = p->code;

    p->name = json_get_str(root, "nome", NULL);
    if (!p->name || !p->name[0]) {
        say(log, true, who, TR("\"nome\" ausente"));
        ok = false;
    }
    p->about = json_get_str(root, "sobre", "");
    int version = json_get_int(root, "versao", 1);
    if (version > UI_PROFILE_VERSION) {
        say(log, true, who, TR("versão %d mais nova que a deste Tlender (%d)"), version, UI_PROFILE_VERSION);
        ok = false;
    }
    const JsonValue* base = json_get(root, "herda");
    if (base) {
        p->base = json_str(base, NULL);
        if (!p->base || !p->base[0]) {
            say(log, true, who, TR("\"%s\" precisa ser um texto"), "herda");
            ok = false;
        }
    }
    for (uint32_t i = 0; i < root->count; i++)
        if (!is_top_key(root->members[i].key))
            say(log, false, who, TR("chave desconhecida \"%s\" (ignorada)"), root->members[i].key);

    for (int l = 0; l < UIPL_COUNT; l++) {
        const JsonValue* v = json_get(root, LAYER_KEYS[l]);
        if (!v) continue;
        bool arr = layer_is_array(l);
        if (v->type != (arr ? JSON_ARRAY : JSON_OBJECT)) {
            say(log, true, who, arr ? TR("\"%s\" precisa ser uma lista") : TR("\"%s\" precisa ser um objeto"), LAYER_KEYS[l]);
            ok = false;
            continue;
        }
        p->layer[l] = v;
    }

    const JsonValue* theme = json_get(p->layer[UIPL_THEME], "preset");
    if (theme) {
        const char* s = json_str(theme, "");
        p->theme = theme_preset_from_code(s);
        if (p->theme < 0) {
            say(log, true, who, TR("tema.preset: tema desconhecido \"%s\""), s);
            ok = false;
        }
    }
    // the measures of the theme's style (theme.h ThemeMetrics): a number, or [x, y], within sane limits
    static const struct {
        const char* key;
        int count;
        double lo, hi;
    } MEASURES[] = { { "cantos", 1, 0, 12 },       { "fonte_px", 1, 10, 24 }, { "espaco", 2, 0, 20 },
                     { "margem_campo", 2, 0, 20 }, { "borda", 1, 0, 3 },      { "icone_barra_px", 1, 20, 64 } };
    for (size_t i = 0; i < sizeof MEASURES / sizeof MEASURES[0]; i++) {
        const JsonValue* v = json_get(p->layer[UIPL_THEME], MEASURES[i].key);
        if (!v) continue;
        bool fine = MEASURES[i].count == 1 ? v->type == JSON_NUMBER : v->type == JSON_ARRAY && v->count == 2;
        for (int k = 0; fine && k < MEASURES[i].count; k++) {
            const JsonValue* n = MEASURES[i].count == 1 ? v : &v->items[k];
            fine = n->type == JSON_NUMBER && n->num >= MEASURES[i].lo && n->num <= MEASURES[i].hi;
        }
        if (!fine) {
            say(log, true, who, TR("tema.%s: esperado %s entre %g e %g"), MEASURES[i].key,
                MEASURES[i].count == 1 ? TR("um número") : TR("[x, y]"), MEASURES[i].lo, MEASURES[i].hi);
            ok = false;
        }
    }
    const JsonValue* colors = json_get(p->layer[UIPL_THEME], "cores"); // the edits over the preset: { "<field>": "#rrggbbaa" }
    if (colors && colors->type != JSON_OBJECT) {
        say(log, true, who, TR("\"%s\" precisa ser um objeto"), "tema.cores");
        ok = false;
    } else if (colors) {
        for (uint32_t i = 0; i < colors->count; i++) {
            const char* id = colors->members[i].key;
            uint32_t rgba;
            if (theme_field_find(id) < 0) {
                say(log, false, who, TR("tema.cores: cor desconhecida \"%s\" (ignorada)"), id);
            } else if (!theme_parse_hex(json_str(&colors->members[i].value, ""), &rgba)) {
                say(log, true, who, TR("tema.cores: \"%s\" precisa ser #rrggbbaa"), id);
                ok = false;
            }
        }
    }
    // "termos": { "<msgid>": "Term" | { "pt": "...", "en": "...", "es": "..." }, "@sempre_em_ingles": true }
    const JsonValue* terms = p->layer[UIPL_TERMS];
    for (uint32_t i = 0; terms && i < terms->count; i++) {
        const char* id = terms->members[i].key;
        const JsonValue* v = &terms->members[i].value;
        if (id[0] == '@') {
            if (strcmp(id, "@sempre_em_ingles") != 0) say(log, false, who, TR("chave desconhecida \"%s\" (ignorada)"), id);
            continue;
        }
        bool fine = v->type == JSON_STRING;
        if (v->type == JSON_OBJECT) {
            fine = v->count > 0;
            for (uint32_t k = 0; k < v->count; k++) {
                const char* lang = v->members[k].key;
                fine = fine && v->members[k].value.type == JSON_STRING &&
                       (strcmp(lang, "pt") == 0 || strcmp(lang, "en") == 0 || strcmp(lang, "es") == 0);
            }
        }
        if (!fine) {
            say(log, true, who, TR("termos: \"%s\" precisa ser um texto ou { \"pt\", \"en\", \"es\" }"), id);
            ok = false;
        } else if (!i18n_has(id)) {
            say(log, false, who, TR("termos: \"%s\" não é um texto do Tlender (sem efeito)"), id);
        }
    }
    p->custom = json_get(root, "personalizacao");
    if (p->custom && p->custom->type != JSON_OBJECT) {
        say(log, true, who, TR("\"%s\" precisa ser um objeto"), "personalizacao");
        ok = false;
    }
    const JsonValue* nav = json_get(p->layer[UIPL_MOUSE], "base");
    if (nav) {
        const char* s = json_str(nav, "");
        for (int i = 0; i < NAV_STYLE_COUNT; i++)
            if (strcmp(s, NAV_CODES[i]) == 0) p->nav = i;
        if (p->nav < 0) {
            say(log, true, who, TR("mouse.base: navegação desconhecida \"%s\" (blender, alt, houdini, voo)"), s);
            ok = false;
        }
    }
    // the behaviors the program reads: the names of new objects, P parenting at once
    const JsonValue* names = json_get(p->layer[UIPL_BEHAVIOR], "nomes_novos");
    if (names && strcmp(json_str(names, ""), "blender") != 0 && strcmp(json_str(names, ""), "maya") != 0) {
        say(log, true, who, TR("comportamentos.nomes_novos: esperado \"blender\" ou \"maya\" (\"%s\")"), json_str(names, ""));
        ok = false;
    }
    static const char* const FLAGS[] = { "pai_direto", "modo_componente_direto", "pose_direta", "outliner_sem_colecoes", "autokey_so_animados", "attribute_editor", "hypershade" };
    for (size_t i = 0; i < sizeof FLAGS / sizeof FLAGS[0]; i++) {
        const JsonValue* flag = json_get(p->layer[UIPL_BEHAVIOR], FLAGS[i]);
        if (!flag || flag->type == JSON_TRUE || flag->type == JSON_FALSE) continue;
        char key[64];
        snprintf(key, sizeof key, "comportamentos.%s", FLAGS[i]);
        say(log, true, who, TR("\"%s\" precisa ser verdadeiro ou falso"), key);
        ok = false;
    }
    // the mouse map: how the modifiers select, what the right button opens
    const JsonValue* sel = json_get(p->layer[UIPL_MOUSE], "selecao");
    if (sel && strcmp(json_str(sel, ""), "blender") != 0 && strcmp(json_str(sel, ""), "maya") != 0) {
        say(log, true, who, TR("mouse.selecao: esperado \"blender\" ou \"maya\" (\"%s\")"), json_str(sel, ""));
        ok = false;
    }
    const JsonValue* right = json_get(p->layer[UIPL_MOUSE], "direito");
    if (right && strcmp(json_str(right, ""), "menu_contexto") != 0 && strcmp(json_str(right, ""), "marking_menu") != 0) {
        say(log, true, who, TR("mouse.direito: esperado \"menu_contexto\" ou \"marking_menu\" (\"%s\")"), json_str(right, ""));
        ok = false;
    }
    if (p->layer[UIPL_KEYS] && !read_keys(p, p->layer[UIPL_KEYS], who, log)) ok = false;
    if (p->layer[UIPL_WINDOW] && !strips_check(p->layer[UIPL_WINDOW], who, log)) ok = false; // the window's strips (ui_strips.h)
    if (p->layer[UIPL_MENUS] && !menus_check(p->layer[UIPL_MENUS], who, log)) ok = false;    // the menus as data (ui_menus.h)
    char icon_err[200];
    if (p->layer[UIPL_ICONS] && !icon_pack_layer_check(p->layer[UIPL_ICONS], icon_err, sizeof icon_err)) { // the icon pack (icon_pack.h)
        say(log, true, who, "%s", icon_err);
        ok = false;
    }
    const JsonValue* layouts = json_get(p->layer[UIPL_WINDOW], "layouts");
    if (layouts) {
        if (layouts->type != JSON_ARRAY) {
            say(log, true, who, TR("\"%s\" precisa ser uma lista"), "janela.layouts");
            ok = false;
        } else if (!read_tabs(p, layouts, who, log)) {
            ok = false;
        }
    }
    if (!ok) ui_profile_free(p);
    return ok;
}

void ui_profile_free(UiProfile* p) {
    free(p->keys);
    free(p->tabs);
    json_free(&p->doc);
    memset(p, 0, sizeof *p);
    p->base_index = -1;
    p->theme = p->nav = -1;
}

// --- A set -----------------------------------------------------------------------------------------------------------

static bool same_code(const char* a, const char* b) {
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
    return !*a && !*b;
}

int ui_profile_find(const UiProfileSet* set, const char* code) {
    for (int i = 0; set && code && i < set->count; i++)
        if (same_code(set->items[i].code, code)) return i;
    return -1;
}

int ui_profile_set_add(UiProfileSet* set, const char* text, size_t len, const char* label, UiProfileLog* log) {
    if (set->count >= UI_PROFILE_MAX) {
        say(log, true, label && label[0] ? label : "?", TR("perfis demais (máximo %d)"), UI_PROFILE_MAX);
        return -1;
    }
    UiProfile* p = &set->items[set->count];
    if (!ui_profile_parse(p, text, len, label, log)) return -1;
    if (ui_profile_find(set, p->code) >= 0) {
        say(log, true, p->code, TR("código repetido"));
        ui_profile_free(p);
        return -1;
    }
    return set->count++;
}

static const UiProfile* at(const UiProfileSet* set, int index) {
    return set && index >= 0 && index < set->count ? &set->items[index] : NULL;
}

// The chain of a profile ends in a base profile within UI_PROFILE_DEPTH steps
static bool chain_ends(const UiProfileSet* set, int index) {
    for (int step = 0; step <= UI_PROFILE_DEPTH; step++) {
        const UiProfile* p = at(set, index);
        if (!p) return false;
        if (!p->base) return true;
        index = p->base_index;
    }
    return false;
}

bool ui_profile_set_link(UiProfileSet* set, UiProfileLog* log) {
    bool all = true;
    for (;;) { // dropping a profile leaves the ones that inherit it without a base: again until nothing is dropped
        for (int i = 0; i < set->count; i++) {
            UiProfile* p = &set->items[i];
            p->base_index = p->base ? ui_profile_find(set, p->base) : -1;
        }
        int drop = -1;
        for (int i = 0; i < set->count && drop < 0; i++) {
            const UiProfile* p = &set->items[i];
            if (p->base && p->base_index < 0) {
                say(log, true, p->code, TR("herda \"%s\", que não existe"), p->base);
                drop = i;
            } else if (!chain_ends(set, i)) {
                say(log, true, p->code, TR("herança em laço ou longa demais"));
                drop = i;
            } else if (!p->base && (p->theme < 0 || p->nav < 0)) {
                say(log, true, p->code, TR("perfil base sem \"tema.preset\" ou sem \"mouse.base\""));
                drop = i;
            }
        }
        if (drop < 0) break;
        all = false;
        ui_profile_free(&set->items[drop]);
        memmove(&set->items[drop], &set->items[drop + 1], (size_t)(set->count - drop - 1) * sizeof set->items[0]);
        set->count--;
        memset(&set->items[set->count], 0, sizeof set->items[0]);
    }
    return all;
}

void ui_profile_set_free(UiProfileSet* set) {
    for (int i = 0; i < set->count; i++) ui_profile_free(&set->items[i]);
    set->count = 0;
}

// --- A profile through its bases -------------------------------------------------------------------------------------

// The chain from the profile to its base: indices in out (the profile first), the count.
static int chain(const UiProfileSet* set, int index, int* out) {
    int n = 0;
    while (n <= UI_PROFILE_DEPTH && at(set, index)) {
        out[n++] = index;
        index = set->items[index].base ? set->items[index].base_index : -1;
    }
    return n;
}

int ui_profile_theme(const UiProfileSet* set, int index) {
    int c[UI_PROFILE_DEPTH + 1], n = chain(set, index, c);
    for (int i = 0; i < n; i++)
        if (set->items[c[i]].theme >= 0) return set->items[c[i]].theme;
    return THEME_BLENDER_DARK;
}

int ui_profile_nav(const UiProfileSet* set, int index) {
    int c[UI_PROFILE_DEPTH + 1], n = chain(set, index, c);
    for (int i = 0; i < n; i++)
        if (set->items[c[i]].nav >= 0) return set->items[c[i]].nav;
    return NAV_STYLE_BLENDER;
}

int ui_profile_keys(const UiProfileSet* set, int index, KeymapBinding* out, int max) {
    int c[UI_PROFILE_DEPTH + 1], n = chain(set, index, c), count = 0;
    for (int i = n - 1; i >= 0; i--) { // the base first
        const UiProfile* p = &set->items[c[i]];
        for (int k = 0; k < p->key_count; k++) {
            int at_ = -1;
            for (int j = 0; j < count && at_ < 0; j++)
                if (out[j].action == p->keys[k].action) at_ = j;
            if (at_ < 0 && count < max) at_ = count++;
            if (at_ >= 0) out[at_] = p->keys[k];
        }
    }
    return count;
}

int ui_profile_taps(const UiProfileSet* set, int index, UiProfileTap* out, int max) {
    int c[UI_PROFILE_DEPTH + 1], n = chain(set, index, c), count = 0;
    for (int i = n - 1; i >= 0; i--) { // the base first: a profile replaces the keys it names
        const UiProfile* p = &set->items[c[i]];
        for (int k = 0; k < p->tap_count; k++) {
            int at = -1;
            for (int j = 0; j < count && at < 0; j++)
                if (strcmp(out[j].key, p->taps[k].key) == 0) at = j;
            if (at < 0 && count < max) at = count++;
            if (at >= 0) out[at] = p->taps[k];
        }
    }
    return count;
}

int ui_profile_tabs(const UiProfileSet* set, int index, const UiProfileTab** out) {
    int c[UI_PROFILE_DEPTH + 1], n = chain(set, index, c);
    for (int i = 0; i < n; i++) {
        const UiProfile* p = &set->items[c[i]];
        if (!p->has_tabs) continue;
        *out = p->tabs;
        return p->tab_count;
    }
    *out = NULL;
    return 0;
}

const JsonValue* ui_profile_layer_value(const UiProfileSet* set, int index, int layer, const char* key) {
    if (layer < 0 || layer >= UIPL_COUNT) return NULL;
    int c[UI_PROFILE_DEPTH + 1], n = chain(set, index, c);
    for (int i = 0; i < n; i++) {
        const JsonValue* v = json_get(set->items[c[i]].layer[layer], key);
        if (v) return v;
    }
    return NULL;
}

const JsonValue* ui_profile_layer(const UiProfileSet* set, int index, int layer) {
    if (layer < 0 || layer >= UIPL_COUNT) return NULL;
    int c[UI_PROFILE_DEPTH + 1], n = chain(set, index, c);
    for (int i = 0; i < n; i++)
        if (set->items[c[i]].layer[layer]) return set->items[c[i]].layer[layer];
    return NULL;
}

// --- The profiles of the program -------------------------------------------------------------------------------------

static const unsigned char P_BLENDER[] = {
#include "profile_blender.json.inc"
};
static const unsigned char P_MAYA[] = {
#include "profile_maya.json.inc"
};
static const unsigned char P_UNREAL[] = {
#include "profile_unreal.json.inc"
};
static const unsigned char P_CINEMA4D[] = {
#include "profile_cinema4d.json.inc"
};
static const unsigned char P_HOUDINI[] = {
#include "profile_houdini.json.inc"
};
static const unsigned char P_SFM[] = {
#include "profile_sfm.json.inc"
};

static const struct {
    const char* code;
    const unsigned char* text;
    size_t len; // without the closing 0
} BUILTIN[] = {
    { "blender", P_BLENDER, sizeof P_BLENDER - 1 }, { "maya", P_MAYA, sizeof P_MAYA - 1 },
    { "unreal", P_UNREAL, sizeof P_UNREAL - 1 },    { "cinema4d", P_CINEMA4D, sizeof P_CINEMA4D - 1 },
    { "houdini", P_HOUDINI, sizeof P_HOUDINI - 1 }, { "sfm", P_SFM, sizeof P_SFM - 1 },
};
#define BUILTIN_COUNT ((int)(sizeof BUILTIN / sizeof BUILTIN[0]))

const char* ui_profile_builtin_text(const char* code, size_t* len) {
    for (int i = 0; code && i < BUILTIN_COUNT; i++) {
        if (!same_code(BUILTIN[i].code, code)) continue;
        if (len) *len = BUILTIN[i].len;
        return (const char*)BUILTIN[i].text;
    }
    return NULL;
}

const UiProfileSet* ui_profiles_builtin(const UiProfileLog** log) {
    static UiProfileSet set;
    static UiProfileLog said;
    static bool done;
    if (!done) {
        done = true;
        for (int i = 0; i < BUILTIN_COUNT; i++)
            ui_profile_set_add(&set, (const char*)BUILTIN[i].text, BUILTIN[i].len, BUILTIN[i].code, &said);
        ui_profile_set_link(&set, &said);
        for (int i = 0; i < said.count; i++) fprintf(stderr, "[Tlender] perfil de interface: %s\n", said.line[i]);
    }
    if (log) *log = &said;
    return &set;
}

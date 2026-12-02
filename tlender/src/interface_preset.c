// Interface presets (interface_preset.h): the keymaps, themes, navigation and tabs of other programs, read from the
// interface profiles (ui_profile.h).
#include "interface_preset.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "io_common.h"
#include "platform.h"
#include "theme.h"
#include "ui_profile.h"
#include "ui_menus.h"
#include "ui_strips.h"

static const char* const CODES[UIP_COUNT] = { "BLENDER", "MAYA", "UNREAL", "CINEMA4D", "HOUDINI", "SFM" };

// A preset as the program uses it: its profile (data/interface_profiles/<code>/perfil.json, ui_profile.h) through the
// profiles it inherits. A profile that didn't load answers as Blender (nothing changed over the defaults).
typedef struct PresetDef {
    const char* name;  // msgid
    const char* about; // msgid
    int theme, nav;
    const KeymapBinding* keys;
    int key_count;
    const UiProfileTab* tabs;
    int tab_count;
} PresetDef;

static const PresetDef* def(int preset) {
    static PresetDef defs[UIP_COUNT];
    static bool done;
    if (!done) {
        done = true;
        const UiProfileSet* set = ui_profiles_builtin(NULL);
        for (int i = 0; i < UIP_COUNT; i++) {
            PresetDef* d = &defs[i];
            int at = ui_profile_find(set, CODES[i]);
            d->name = at >= 0 ? set->items[at].name : CODES[i];
            d->about = at >= 0 ? set->items[at].about : "";
            d->theme = ui_profile_theme(set, at);
            d->nav = ui_profile_nav(set, at);
            KeymapBinding* keys = malloc(KM_ACTION_COUNT * sizeof *keys);
            d->key_count = keys ? ui_profile_keys(set, at, keys, KM_ACTION_COUNT) : 0;
            d->keys = keys;
            d->tab_count = ui_profile_tabs(set, at, &d->tabs);
        }
    }
    return &defs[preset >= 0 && preset < UIP_COUNT ? preset : 0];
}

const char* interface_preset_name(int preset) { return def(preset)->name; }
const char* interface_preset_code(int preset) { return CODES[preset >= 0 && preset < UIP_COUNT ? preset : 0]; }
const char* interface_preset_about(int preset) { return def(preset)->about; }
int interface_preset_theme(int preset) { return def(preset)->theme; }
int interface_preset_nav(int preset) { return def(preset)->nav; }

int keymap_preset_bindings(int preset, const KeymapBinding** out) {
    *out = def(preset)->keys;
    return def(preset)->key_count;
}

void keymap_preset_apply(Keymap* km, int preset) {
    keymap_default(km);
    const PresetDef* d = def(preset);
    for (int i = 0; i < d->key_count; i++) {
        const KeymapBinding* b = &d->keys[i];
        for (int s = 0; s < KM_SLOTS; s++) {
            KmChord c = { 0, 0 };
            keymap_parse_chord(b->chord[s], &c);
            km->chord[b->action][s] = c;
        }
    }
}

void interface_preset_tabs(int preset, WorkspaceList* l) {
    const PresetDef* d = def(preset);
    if (!d->tab_count) {
        workspace_list_default(l);
        return;
    }
    int next = l->next_base;
    memset(l, 0, sizeof *l);
    l->next_base = next;
    for (int i = 0; i < d->tab_count; i++) {
        int at = workspace_add(l, d->tabs[i].kind, d->tabs[i].name, -1);
        if (at < 0 || !d->tabs[i].layout) continue;
        Screen s;
        if (screen_from_text(&s, d->tabs[i].layout, workspace_new_base(l))) l->tabs[at].screen = s;
    }
}

void interface_preset_apply(Prefs* p, int preset, int parts) {
    if (parts & UIP_PART_THEME) {
        p->theme = interface_preset_theme(preset);
        theme_overrides_clear(&p->theme_over);
        p->theme_name[0] = '\0';
    }
    if (parts & UIP_PART_KEYMAP) {
        keymap_preset_apply(&p->keymap, preset);
        p->keymap_preset = preset;
    }
    if (parts & UIP_PART_NAV) p->nav_style = interface_preset_nav(preset);
    if (parts & UIP_PART_TABS) {
        WorkspaceList* l = malloc(sizeof *l);
        if (l) {
            memset(l, 0, sizeof *l);
            interface_preset_tabs(preset, l);
            p->tab_count = 0;
            for (int i = 0; i < l->count && i < PREFS_TABS; i++)
                if (workspace_to_text(&l->tabs[i], p->tabs[p->tab_count], PREFS_TAB_LEN)) p->tab_count++;
            p->tab_active = 0;
            free(l);
        }
    }
    p->ui_preset = preset;
}

// --- User presets ------------------------------------------------------------------------------------------------
// A user preset is an interface profile (ui_profile.h): <dir>/<name>/perfil.json, inheriting the program's preset it
// started from and saying what changed. The <name>.ini of Tlender up to 0.22 (the interface part of the preferences,
// prefs_save_interface) is still read.

static char s_user_root[1024]; // "": the settings folder (the tests point it somewhere else)

void interface_preset_set_user_root(const char* dir) { snprintf(s_user_root, sizeof s_user_root, "%s", dir ? dir : ""); }

static bool config_root(char* out, size_t cap) {
    if (!s_user_root[0]) return tl_config_dir(out, cap);
    snprintf(out, cap, "%s", s_user_root);
    return io_make_dir(out);
}

bool interface_preset_user_dir(char* out, size_t cap) {
    char dir[1024];
    if (!config_root(dir, sizeof dir)) return false;
    snprintf(out, cap, "%s/presets", dir);
    io_make_dir(out);
    snprintf(out, cap, "%s/presets/interface", dir);
    return io_make_dir(out);
}

#define OLD_INI_DIR "ini_antigos" // where the converted .ini files go

static bool name_ok(const char* name) {
    return name && name[0] && strlen(name) < 64 && !strpbrk(name, "\\/:*?\"<>|") && strcmp(name, OLD_INI_DIR) != 0 &&
           strcmp(name, ".") != 0 && strcmp(name, "..") != 0;
}

static bool user_ini_path(const char* name, char* out, size_t cap) {
    char dir[1100];
    if (!name_ok(name) || !interface_preset_user_dir(dir, sizeof dir)) return false;
    snprintf(out, cap, "%s/%s.ini", dir, name);
    return true;
}

static bool user_json_path(const char* name, bool make_dir, char* out, size_t cap) {
    char dir[1100];
    if (!name_ok(name) || !interface_preset_user_dir(dir, sizeof dir)) return false;
    snprintf(out, cap, "%s/%s", dir, name);
    if (make_dir && !io_make_dir(out)) return false;
    snprintf(out, cap, "%s/%s/perfil.json", dir, name);
    return true;
}

static bool file_exists(const char* path) {
    FILE* f = tl_fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
}

typedef struct ListCtx {
    char (*names)[64];
    int max, count;
} ListCtx;

static void list_add(ListCtx* c, const char* name, size_t n) {
    if (!n || n >= 64 || c->count >= c->max) return;
    char s[64];
    snprintf(s, sizeof s, "%.*s", (int)n, name);
    for (int i = 0; i < c->count; i++)
        if (strcmp(c->names[i], s) == 0) return;
    snprintf(c->names[c->count++], 64, "%s", s);
}

static void list_ini(void* user, const char* name) {
    size_t n = strlen(name);
    if (n >= 5 && strcmp(name + n - 4, ".ini") == 0) list_add(user, name, n - 4);
}

static void list_folder(void* user, const char* name) {
    char path[1300];
    if (user_json_path(name, false, path, sizeof path) && file_exists(path)) list_add(user, name, strlen(name));
}

static int cmp_names(const void* a, const void* b) { return strcmp(a, b); }

int interface_preset_user_list(char names[][64], int max) {
    char dir[1100];
    if (!interface_preset_user_dir(dir, sizeof dir)) return 0;
    ListCtx c = { names, max, 0 };
    tl_list_subdirs(dir, list_folder, &c);
    tl_list_dir(dir, list_ini, &c);
    qsort(names, (size_t)c.count, 64, cmp_names);
    return c.count;
}

// --- Writing: the interface of the preferences as a profile -----------------------------------------------------------

typedef struct Text {
    char* s;
    size_t len, cap;
    bool fail;
} Text;

static void put(Text* t, const char* s) {
    size_t n = strlen(s);
    if (t->fail) return;
    if (t->len + n + 1 > t->cap) {
        size_t cap = t->cap ? t->cap * 2 : 4096;
        while (cap < t->len + n + 1) cap *= 2;
        char* g = realloc(t->s, cap);
        if (!g) {
            t->fail = true;
            return;
        }
        t->s = g;
        t->cap = cap;
    }
    memcpy(t->s + t->len, s, n + 1);
    t->len += n;
}

// A JSON string, quotes included
static void put_str(Text* t, const char* s) {
    put(t, "\"");
    for (const unsigned char* c = (const unsigned char*)s; *c; c++) {
        char b[8];
        if (*c == '"' || *c == '\\') snprintf(b, sizeof b, "\\%c", *c);
        else if (*c < 0x20) snprintf(b, sizeof b, "\\u%04x", *c);
        else snprintf(b, sizeof b, "%c", *c);
        put(t, b);
    }
    put(t, "\"");
}

static void put_int(Text* t, int v) {
    char b[16];
    snprintf(b, sizeof b, "%d", v);
    put(t, b);
}

static void lower_code(int preset, char* out, size_t cap) {
    snprintf(out, cap, "%s", interface_preset_code(preset));
    for (char* c = out; *c; c++)
        if (*c >= 'A' && *c <= 'Z') *c = (char)(*c - 'A' + 'a');
}

static int preset_from_code(const char* code) {
    for (int i = 0; code && i < UIP_COUNT; i++) {
        char low[32];
        lower_code(i, low, sizeof low);
        if (strcmp(low, code) == 0) return i;
    }
    return -1;
}

// The profile of the interface part of p: what changes over the preset p->ui_preset. The caller frees it.
static char* profile_text(const Prefs* p, const char* name) {
    Text t = { 0 };
    int base = p->ui_preset >= 0 && p->ui_preset < UIP_COUNT ? p->ui_preset : UIP_BLENDER;
    char code[32];
    lower_code(base, code, sizeof code);
    put(&t, "// Predefinição de interface do Tlender (perfil do usuário): o que muda sobre o perfil em \"herda\".\n{\n");
    put(&t, "  \"codigo\": \"usuario\", \"nome\": ");
    put_str(&t, name);
    put(&t, ", \"versao\": 1, \"herda\": ");
    put_str(&t, code);
    put(&t, ",\n  \"tema\": { \"preset\": ");
    put_str(&t, theme_preset_code(p->theme));
    put(&t, ", \"nome\": ");
    put_str(&t, p->theme_name);
    if (p->theme_over.light >= 0) {
        put(&t, ", \"claro\": ");
        put_int(&t, p->theme_over.light);
    }
    put(&t, ", \"cores\": {");
    bool first = true;
    for (int i = 0; i < theme_field_count() && i < THEME_MAX_FIELDS; i++) {
        if (!p->theme_over.set[i]) continue;
        char h[16];
        theme_format_hex(p->theme_over.color[i], h, sizeof h);
        put(&t, first ? "\n    " : ",\n    ");
        put_str(&t, theme_field(i)->id);
        put(&t, ": ");
        put_str(&t, h);
        first = false;
    }
    put(&t, first ? "} },\n" : "\n  } },\n");
    put(&t, "  \"mouse\": { \"base\": ");
    put_str(&t, ui_profile_nav_code(p->nav_style));
    put(&t, " },\n  \"teclas\": [");
    Keymap* km = malloc(sizeof *km);
    first = true;
    for (int a = 0; km && a < KM_ACTION_COUNT; a++) {
        if (a == 0) keymap_preset_apply(km, base);
        bool same = true;
        for (int s = 0; s < KM_SLOTS; s++)
            same = same && km->chord[a][s].key == p->keymap.chord[a][s].key && km->chord[a][s].mods == p->keymap.chord[a][s].mods;
        if (same) continue;
        char c0[64], c1[64];
        keymap_format_chord(p->keymap.chord[a][0], c0, sizeof c0);
        keymap_format_chord(p->keymap.chord[a][1], c1, sizeof c1);
        put(&t, first ? "\n    [" : ",\n    [");
        put_str(&t, keymap_action_id((KmAction)a));
        put(&t, ", ");
        put_str(&t, c0);
        put(&t, ", ");
        put_str(&t, c1);
        put(&t, "]");
        first = false;
    }
    free(km);
    put(&t, first ? "],\n" : "\n  ],\n");
    put(&t, "  \"janela\": { \"aba_ativa\": ");
    put_int(&t, p->tab_active);
    put(&t, ", \"layouts\": [");
    first = true;
    for (int i = 0; i < p->tab_count; i++) { // "<KIND>|<name>|<areas>" (workspace_to_text)
        const char* a = strchr(p->tabs[i], '|');
        const char* b = a ? strchr(a + 1, '|') : NULL;
        if (!b || b == a + 1) continue;
        char kind[32], nm[128];
        snprintf(kind, sizeof kind, "%.*s", (int)(a - p->tabs[i]), p->tabs[i]);
        snprintf(nm, sizeof nm, "%.*s", (int)(b - a - 1), a + 1);
        put(&t, first ? "\n    { \"tipo\": " : ",\n    { \"tipo\": ");
        put_str(&t, kind);
        put(&t, ", \"nome\": ");
        put_str(&t, nm);
        put(&t, ", \"areas\": ");
        put_str(&t, b + 1);
        put(&t, " }");
        first = false;
    }
    put(&t, first ? "] },\n" : "\n  ] },\n");
    lower_code(p->keymap_preset >= 0 && p->keymap_preset < UIP_COUNT ? p->keymap_preset : base, code, sizeof code);
    put(&t, "  \"personalizacao\": { \"predefinicao_teclas\": ");
    put_str(&t, code);
    put(&t, ", \"menu_editores\": ");
    put_int(&t, p->editor_menu_style);
    put(&t, ", \"menu_editores_texto\": ");
    put_str(&t, p->editor_menu_custom);
    put(&t, ",\n    \"ocultos\": [");
    for (int i = 0; i < p->ui_hidden_count; i++) {
        if (i) put(&t, ", ");
        put_str(&t, p->ui_hidden[i]);
    }
    put(&t, "],\n    \"ordem\": [");
    for (int i = 0; i < p->ui_order_count; i++) {
        if (i) put(&t, ", ");
        put_str(&t, p->ui_order[i]);
    }
    put(&t, "] }\n}\n");
    if (t.fail) {
        free(t.s);
        return NULL;
    }
    return t.s;
}

static bool write_profile(const Prefs* p, const char* name, const char* path) {
    char tmp[1310];
    char* text = profile_text(p, name);
    if (!text) return false;
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    bool ok = f != NULL;
    if (f) {
        size_t n = strlen(text);
        ok = fwrite(text, 1, n, f) == n;
        ok = fflush(f) == 0 && ok;
        ok = fclose(f) == 0 && ok;
    }
    free(text);
    if (!ok) {
        if (f) tl_remove_file(tmp);
        return false;
    }
    return tl_replace_file(tmp, path);
}

bool interface_preset_save_user(const Prefs* p, const char* name) {
    char path[1300];
    return user_json_path(name, true, path, sizeof path) && write_profile(p, name, path);
}

// --- Reading ---------------------------------------------------------------------------------------------------------

// The parts a user preset replaces start empty
static void clear_interface(Prefs* q) {
    q->tab_count = 0;
    q->tab_active = 0;
    q->ui_hidden_count = 0;
    q->ui_order_count = 0;
    theme_overrides_clear(&q->theme_over);
    q->theme_name[0] = '\0';
}

static bool load_user_ini(Prefs* p, const char* path) {
    Prefs* q = malloc(sizeof *q);
    if (!q) return false;
    *q = *p;
    clear_interface(q); // prefs_load adds tabs, hidden items and theme edits
    bool ok = prefs_load(q, path) && q->tab_count > 0;
    if (ok) *p = *q;
    free(q);
    return ok;
}

static char* read_text(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* text = size >= 0 && size < (8 << 20) ? malloc((size_t)size + 1) : NULL;
    size_t got = text ? fread(text, 1, (size_t)size, f) : 0;
    fclose(f);
    if (!text || got != (size_t)size) {
        free(text);
        return NULL;
    }
    text[got] = '\0';
    *len = got;
    return text;
}

// The tabs of a profile as the preferences keep them (the same way as the program's presets: through the workspace
// list, so a tab without areas has its kind's default ones); no tabs at all: the program's.
static void tabs_into_prefs(Prefs* q, const UiProfileTab* tabs, int count) {
    WorkspaceList* l = calloc(1, sizeof *l);
    if (!l) return;
    if (!count) workspace_list_default(l);
    for (int i = 0; i < count; i++) {
        int at = workspace_add(l, tabs[i].kind, tabs[i].name, -1);
        if (at < 0 || !tabs[i].layout) continue;
        Screen s;
        if (screen_from_text(&s, tabs[i].layout, workspace_new_base(l))) l->tabs[at].screen = s;
    }
    q->tab_count = 0;
    for (int i = 0; i < l->count && q->tab_count < PREFS_TABS; i++)
        if (workspace_to_text(&l->tabs[i], q->tabs[q->tab_count], PREFS_TAB_LEN)) q->tab_count++;
    free(l);
}

static bool load_user_json(Prefs* p, const char* path) {
    size_t len = 0;
    char* text = read_text(path, &len);
    if (!text) return false;
    UiProfileSet* set = calloc(1, sizeof *set);
    UiProfileLog* log = calloc(1, sizeof *log);
    Prefs* q = malloc(sizeof *q);
    bool ok = set && log && q;
    int index = -1;
    if (ok) {
        for (int i = 0; i < UIP_COUNT; i++) { // the program's profiles, for "herda"
            char code[32];
            lower_code(i, code, sizeof code);
            size_t n = 0;
            const char* t = ui_profile_builtin_text(code, &n);
            if (t) ui_profile_set_add(set, t, n, code, log);
        }
        int builtin = set->count;
        index = ui_profile_set_add(set, text, len, "usuario", log);
        ui_profile_set_link(set, log);
        ok = index >= 0 && set->count == builtin + 1; // read, and still there after its "herda" was resolved
        index = set->count - 1;
        if (!ok)
            for (int i = 0; i < log->count; i++) fprintf(stderr, "[Tlender] predefinição de interface: %s\n", log->line[i]);
    }
    if (ok) {
        const UiProfile* u = &set->items[index];
        *q = *p;
        clear_interface(q);
        q->theme = ui_profile_theme(set, index);
        const JsonValue* theme = ui_profile_layer(set, index, UIPL_THEME);
        snprintf(q->theme_name, sizeof q->theme_name, "%s", json_get_str(theme, "nome", ""));
        const JsonValue* light = json_get(theme, "claro");
        if (light) q->theme_over.light = light->type == JSON_TRUE || json_int(light, 0) != 0;
        const JsonValue* colors = json_get(theme, "cores");
        for (uint32_t i = 0; colors && colors->type == JSON_OBJECT && i < colors->count; i++) {
            int f = theme_field_find(colors->members[i].key);
            uint32_t c;
            if (f < 0 || f >= THEME_MAX_FIELDS || !theme_parse_hex(json_str(&colors->members[i].value, ""), &c)) continue;
            q->theme_over.color[f] = c;
            q->theme_over.set[f] = 1;
        }
        q->nav_style = ui_profile_nav(set, index);
        KeymapBinding* keys = malloc(KM_ACTION_COUNT * sizeof *keys);
        int nk = keys ? ui_profile_keys(set, index, keys, KM_ACTION_COUNT) : 0;
        keymap_default(&q->keymap);
        for (int i = 0; i < nk; i++)
            for (int s = 0; s < KM_SLOTS; s++) {
                KmChord c = { 0, 0 };
                keymap_parse_chord(keys[i].chord[s], &c);
                q->keymap.chord[keys[i].action][s] = c;
            }
        free(keys);
        const UiProfileTab* tabs;
        int nt = ui_profile_tabs(set, index, &tabs);
        tabs_into_prefs(q, tabs, nt);
        int active = json_get_int(ui_profile_layer(set, index, UIPL_WINDOW), "aba_ativa", 0);
        q->tab_active = active >= 0 && active < q->tab_count ? active : 0;
        // the program's preset it comes from: the nearest one up the chain
        q->ui_preset = UIP_BLENDER;
        for (int at = index, step = 0; at >= 0 && step <= UI_PROFILE_DEPTH; at = set->items[at].base_index, step++) {
            int preset = preset_from_code(set->items[at].code);
            if (preset < 0) continue;
            q->ui_preset = preset;
            break;
        }
        int kp = preset_from_code(json_get_str(u->custom, "predefinicao_teclas", ""));
        q->keymap_preset = kp >= 0 ? kp : q->ui_preset;
        int style = json_get_int(u->custom, "menu_editores", 0);
        q->editor_menu_style = style >= 0 && style <= 2 ? style : 0;
        snprintf(q->editor_menu_custom, sizeof q->editor_menu_custom, "%s", json_get_str(u->custom, "menu_editores_texto", ""));
        const JsonValue* hidden = json_get(u->custom, "ocultos");
        for (size_t i = 0; i < json_len(hidden); i++) {
            const char* k = json_str(json_at(hidden, i), NULL);
            if (k) prefs_ui_set_hidden(q, k, true);
        }
        const JsonValue* order = json_get(u->custom, "ordem");
        for (size_t i = 0; i < json_len(order); i++) { // "<owner>|<list>"
            char line[PREFS_ORDER_LEN + 8];
            snprintf(line, sizeof line, "%s", json_str(json_at(order, i), ""));
            char* bar = strchr(line, '|');
            if (!bar) continue;
            *bar = '\0';
            prefs_ui_set_order(q, line, bar + 1);
        }
        ok = q->tab_count > 0;
        if (ok) *p = *q;
    }
    if (set) ui_profile_set_free(set);
    free(set);
    free(log);
    free(q);
    free(text);
    return ok;
}

bool interface_preset_load_user_file(Prefs* p, const char* path) {
    size_t n = path ? strlen(path) : 0;
    if (n >= 5 && strcmp(path + n - 5, ".json") == 0) return load_user_json(p, path);
    return load_user_ini(p, path);
}

bool interface_preset_load_user(Prefs* p, const char* name) {
    char path[1300];
    if (user_json_path(name, false, path, sizeof path) && file_exists(path)) return load_user_json(p, path);
    return user_ini_path(name, path, sizeof path) && load_user_ini(p, path);
}

bool interface_preset_delete_user(const char* name) {
    char path[1300];
    bool any = false;
    if (user_json_path(name, false, path, sizeof path) && file_exists(path)) {
        tl_remove_file(path);
        path[strlen(path) - strlen("/perfil.json")] = '\0';
        tl_remove_empty_dir(path); // stays when the user put something else in it
        any = true;
    }
    if (user_ini_path(name, path, sizeof path) && file_exists(path)) {
        tl_remove_file(path);
        any = true;
    }
    return any;
}

bool interface_preset_same(const Prefs* a, const Prefs* b) {
    if (a->theme != b->theme || strcmp(a->theme_name, b->theme_name) != 0 || a->theme_over.light != b->theme_over.light) return false;
    for (int i = 0; i < THEME_MAX_FIELDS; i++) {
        if (!a->theme_over.set[i] != !b->theme_over.set[i]) return false;
        if (a->theme_over.set[i] && a->theme_over.color[i] != b->theme_over.color[i]) return false;
    }
    if (a->nav_style != b->nav_style || a->ui_preset != b->ui_preset || a->keymap_preset != b->keymap_preset) return false;
    for (int i = 0; i < KM_ACTION_COUNT; i++)
        for (int s = 0; s < KM_SLOTS; s++)
            if (a->keymap.chord[i][s].key != b->keymap.chord[i][s].key || a->keymap.chord[i][s].mods != b->keymap.chord[i][s].mods)
                return false;
    if (a->tab_count != b->tab_count || a->tab_active != b->tab_active) return false;
    for (int i = 0; i < a->tab_count; i++)
        if (strcmp(a->tabs[i], b->tabs[i]) != 0) return false;
    if (a->editor_menu_style != b->editor_menu_style || strcmp(a->editor_menu_custom, b->editor_menu_custom) != 0) return false;
    if (a->ui_hidden_count != b->ui_hidden_count || a->ui_order_count != b->ui_order_count) return false;
    for (int i = 0; i < a->ui_hidden_count; i++)
        if (strcmp(a->ui_hidden[i], b->ui_hidden[i]) != 0) return false;
    for (int i = 0; i < a->ui_order_count; i++)
        if (strcmp(a->ui_order[i], b->ui_order[i]) != 0) return false;
    return true;
}

bool interface_preset_convert_ini_one(const char* name) {
    char dir[1100], ini[1300], json[1300], old[1300];
    if (!interface_preset_user_dir(dir, sizeof dir)) return false;
    if (!user_ini_path(name, ini, sizeof ini) || !user_json_path(name, false, json, sizeof json)) return false;
    if (!file_exists(ini) || file_exists(json)) return false; // a profile of that name is already there: the .ini stays
    Prefs* a = malloc(sizeof *a);
    Prefs* b = malloc(sizeof *b);
    bool ok = a && b;
    if (ok) {
        prefs_default(a);
        prefs_default(b);
        ok = load_user_ini(a, ini) && interface_preset_save_user(a, name);
    }
    if (ok && (!load_user_json(b, json) || !interface_preset_same(a, b))) { // not the same interface: the .ini goes on
        tl_remove_file(json);
        fprintf(stderr, "[Tlender] predefinição de interface \"%s\": o .ini não converteu igual, fica como está\n", name);
        ok = false;
    }
    if (ok) {
        snprintf(old, sizeof old, "%s/" OLD_INI_DIR, dir);
        io_make_dir(old);
        snprintf(old, sizeof old, "%s/" OLD_INI_DIR "/%s.ini", dir, name);
        ok = tl_replace_file(ini, old);
    }
    free(a);
    free(b);
    return ok;
}

int interface_preset_convert_ini(void) {
    char dir[1100];
    if (!interface_preset_user_dir(dir, sizeof dir)) return 0;
    static char names[64][64];
    ListCtx c = { names, 64, 0 };
    tl_list_dir(dir, list_ini, &c);
    int done = 0;
    for (int i = 0; i < c.count; i++) done += interface_preset_convert_ini_one(names[i]);
    return done;
}

// --- The memory of each profile (the selector at the top, plan item MI2) -------------------------------------------
// Leaving a profile keeps the interface as the user had it there (<settings>/presets/interface_memoria/<code>.json, a
// profile like the user's); coming back brings it. Without a file the profile is the program's.

static bool memory_path(int preset, bool make_dir, char* out, size_t cap) {
    char dir[1024], code[32];
    if (preset < 0 || preset >= UIP_COUNT || !config_root(dir, sizeof dir)) return false;
    lower_code(preset, code, sizeof code);
    if (make_dir) {
        snprintf(out, cap, "%s/presets", dir);
        io_make_dir(out);
        snprintf(out, cap, "%s/presets/interface_memoria", dir);
        if (!io_make_dir(out)) return false;
    }
    snprintf(out, cap, "%s/presets/interface_memoria/%s.json", dir, code);
    return true;
}

bool interface_preset_memory_has(int preset) {
    char path[1300];
    return memory_path(preset, false, path, sizeof path) && file_exists(path);
}

bool interface_preset_memory_save(const Prefs* p) {
    char path[1300];
    int preset = p->ui_preset >= 0 && p->ui_preset < UIP_COUNT ? p->ui_preset : UIP_BLENDER;
    return memory_path(preset, true, path, sizeof path) && write_profile(p, interface_preset_name(preset), path);
}

bool interface_preset_memory_load(Prefs* p, int preset) {
    char path[1300];
    if (!memory_path(preset, false, path, sizeof path) || !file_exists(path)) return false;
    Prefs* q = malloc(sizeof *q);
    if (!q) return false;
    *q = *p;
    bool ok = load_user_json(q, path) && q->ui_preset == preset; // a file edited to inherit another profile is not it
    if (ok) *p = *q;
    free(q);
    return ok;
}

void interface_preset_memory_clear(int preset) {
    char path[1300];
    if (memory_path(preset, false, path, sizeof path)) tl_remove_file(path);
}

bool interface_preset_switch(Prefs* p, int preset) {
    if (preset < 0 || preset >= UIP_COUNT || preset == p->ui_preset) return false;
    interface_preset_memory_save(p);
    if (interface_preset_memory_load(p, preset)) return true;
    // the first time in this profile: the program's, without what the user hid or reordered in the profile being left
    // (that stays in its memory and comes back with it)
    Prefs* d = malloc(sizeof *d);
    if (d) {
        prefs_default(d);
        p->editor_menu_style = d->editor_menu_style;
        snprintf(p->editor_menu_custom, sizeof p->editor_menu_custom, "%s", d->editor_menu_custom);
        free(d);
    }
    p->ui_hidden_count = 0;
    p->ui_order_count = 0;
    interface_preset_apply(p, preset, UIP_PART_ALL);
    return true;
}

// --- The glossary of a preset (plan item MI3) --------------------------------------------------------------------------

int interface_preset_glossary(int preset, int mode) {
    static I18nTerm terms[I18N_TERMS_MAX]; // kept by i18n while set
    i18n_set_glossary(NULL, 0);            // nothing reads `terms` while it is rebuilt
    if (preset < 0 || preset >= UIP_COUNT || mode == UIP_TERMS_OFF) return 0;
    const UiProfileSet* set = ui_profiles_builtin(NULL);
    int chain[UI_PROFILE_DEPTH + 1], n = 0;
    for (int at = ui_profile_find(set, CODES[preset]); at >= 0 && n <= UI_PROFILE_DEPTH; at = set->items[at].base_index) chain[n++] = at;
    bool english = false;
    int count = 0;
    for (int c = n - 1; c >= 0; c--) { // the base first: a profile replaces the terms it names
        const JsonValue* layer = set->items[chain[c]].layer[UIPL_TERMS];
        for (uint32_t i = 0; layer && i < layer->count; i++) {
            const char* id = layer->members[i].key;
            const JsonValue* v = &layer->members[i].value;
            if (strcmp(id, "@sempre_em_ingles") == 0) {
                english = json_bool(v, false);
                continue;
            }
            if (id[0] == '@' || !i18n_has(id)) continue;
            int at = -1;
            for (int k = 0; k < count && at < 0; k++)
                if (strcmp(terms[k].msgid, id) == 0) at = k;
            if (at < 0 && count < I18N_TERMS_MAX) at = count++;
            if (at < 0) continue;
            I18nTerm* t = &terms[at];
            memset(t, 0, sizeof *t);
            t->msgid = id;
            if (v->type == JSON_STRING) {
                t->text[LANG_EN] = v->str;
            } else {
                t->text[LANG_PT_BR] = json_get_str(v, "pt", NULL);
                t->text[LANG_EN] = json_get_str(v, "en", NULL);
                t->text[LANG_ES] = json_get_str(v, "es", NULL);
            }
        }
    }
    if (mode == UIP_TERMS_ENGLISH || (mode == UIP_TERMS_PROFILE && english))
        for (int i = 0; i < count; i++)
            for (int l = 0; l < LANG_COUNT; l++)
                if (terms[i].text[LANG_EN]) terms[i].text[l] = terms[i].text[LANG_EN];
    i18n_set_glossary(terms, count);
    return count;
}

// --- The measures of a theme (plan item MI6) ----------------------------------------------------------------------------

void interface_theme_metrics(int theme, ThemeMetrics* out) {
    theme_metrics_default(out);
    const UiProfileSet* set = ui_profiles_builtin(NULL);
    int at = -1;
    for (int i = 0; i < set->count && at < 0; i++) // the profile that owns the theme (not one that only inherits it)
        if (set->items[i].theme == theme) at = i;
    if (at < 0) return;
    const JsonValue* v;
    if ((v = ui_profile_layer_value(set, at, UIPL_THEME, "cantos")) != NULL) out->rounding = (float)json_num(v, out->rounding);
    if ((v = ui_profile_layer_value(set, at, UIPL_THEME, "fonte_px")) != NULL) out->font_px = (float)json_num(v, out->font_px);
    if ((v = ui_profile_layer_value(set, at, UIPL_THEME, "borda")) != NULL) out->border = (float)json_num(v, out->border);
    if ((v = ui_profile_layer_value(set, at, UIPL_THEME, "icone_barra_px")) != NULL) out->toolbar_px = (float)json_num(v, out->toolbar_px);
    if ((v = ui_profile_layer_value(set, at, UIPL_THEME, "espaco")) != NULL && json_len(v) == 2) {
        out->spacing[0] = (float)json_num(json_at(v, 0), out->spacing[0]);
        out->spacing[1] = (float)json_num(json_at(v, 1), out->spacing[1]);
    }
    if ((v = ui_profile_layer_value(set, at, UIPL_THEME, "margem_campo")) != NULL && json_len(v) == 2) {
        out->frame_pad[0] = (float)json_num(json_at(v, 0), out->frame_pad[0]);
        out->frame_pad[1] = (float)json_num(json_at(v, 1), out->frame_pad[1]);
    }
}

// --- The window's strips of a preset (plan item MI8) -----------------------------------------------------------------

void interface_preset_strips(int preset, StripLayout* out) {
    memset(out, 0, sizeof *out);
    if (preset < 0 || preset >= UIP_COUNT) return;
    const UiProfileSet* set = ui_profiles_builtin(NULL);
    int at = ui_profile_find(set, CODES[preset]);
    if (at >= 0) strips_of_profile(set, at, out);
}

// --- The menus of a preset (plan item MI5a) ---------------------------------------------------------------------------

const JsonValue* interface_preset_menus(int preset, const char* key) {
    if (preset < 0 || preset >= UIP_COUNT) return NULL;
    const UiProfileSet* set = ui_profiles_builtin(NULL);
    int at = ui_profile_find(set, CODES[preset]);
    return at >= 0 ? menus_of_profile(set, at, key) : NULL;
}

const char* interface_preset_help_line(int preset, const char* mode_code) {
    if (preset < 0 || preset >= UIP_COUNT || !mode_code) return NULL;
    const UiProfileSet* set = ui_profiles_builtin(NULL);
    int at = ui_profile_find(set, CODES[preset]);
    const JsonValue* lines = ui_profile_layer_value(set, at, UIPL_HELP, "linha");
    const char* text = lines && lines->type == JSON_OBJECT ? json_get_str(lines, mode_code, NULL) : NULL;
    return text && text[0] ? text : NULL;
}

bool interface_preset_marking(int preset) {
    if (preset < 0 || preset >= UIP_COUNT) return false;
    const UiProfileSet* set = ui_profiles_builtin(NULL);
    int at = ui_profile_find(set, CODES[preset]);
    return strcmp(json_str(ui_profile_layer_value(set, at, UIPL_MOUSE, "direito"), ""), "marking_menu") == 0;
}

const JsonValue* interface_preset_icons(int preset) {
    if (preset < 0 || preset >= UIP_COUNT) return NULL;
    const UiProfileSet* set = ui_profiles_builtin(NULL);
    return ui_profile_layer(set, ui_profile_find(set, CODES[preset]), UIPL_ICONS);
}

// --- Tap x hold keys (plan item MI20) ------------------------------------------------------------------------------------

int interface_preset_tap_holds(int preset, KmTapHold* out, int max) {
    if (preset < 0 || preset >= UIP_COUNT) return 0;
    const UiProfileSet* set = ui_profiles_builtin(NULL);
    UiProfileTap taps[UI_PROFILE_TAPS];
    int n = ui_profile_taps(set, ui_profile_find(set, CODES[preset]), taps, UI_PROFILE_TAPS), count = 0;
    for (int i = 0; i < n && count < max; i++) {
        KmTapHold* t = &out[count];
        memset(t, 0, sizeof *t);
        if (!keymap_parse_chord(taps[i].key, &t->chord) || !t->chord.key) continue;
        t->tap = taps[i].tap;
        t->hold = taps[i].hold;
        count++;
    }
    return count;
}

int km_tap_hold_step(KmTapHold* t, bool down, double now) {
    if (down && !t->down) { // pressed
        t->down = true;
        t->fired = false;
        t->t0 = now;
        return -1;
    }
    if (down) { // held: the hold action once, when the time is up
        if (t->fired || now - t->t0 < KM_HOLD_SECONDS) return -1;
        t->fired = true;
        return t->hold;
    }
    if (!t->down) return -1;
    t->down = false; // released: a tap when the hold did not fire
    return t->fired ? -1 : t->tap;
}

// --- The mouse map of a preset (plan item MI28) -------------------------------------------------------------------------

void interface_preset_mouse(int preset, MouseMap* out) {
    out->select_style = MOUSE_SELECT_BLENDER;
    if (preset < 0 || preset >= UIP_COUNT) return;
    const UiProfileSet* set = ui_profiles_builtin(NULL);
    int at = ui_profile_find(set, CODES[preset]);
    const char* style = json_str(ui_profile_layer_value(set, at, UIPL_MOUSE, "selecao"), "blender");
    if (strcmp(style, "maya") == 0) out->select_style = MOUSE_SELECT_MAYA;
}

int mouse_select_op(int style, bool shift, bool ctrl) {
    if (style == MOUSE_SELECT_MAYA) return shift && ctrl ? MOUSE_OP_ADD : ctrl ? MOUSE_OP_SUB : shift ? MOUSE_OP_TOGGLE : MOUSE_OP_SET;
    return shift ? MOUSE_OP_ADD : ctrl ? MOUSE_OP_SUB : MOUSE_OP_SET;
}

// --- The behaviors of a preset (plan item MI24) -------------------------------------------------------------------------

void interface_preset_behavior(int preset, UiBehavior* out) {
    memset(out, 0, sizeof *out);
    if (preset < 0 || preset >= UIP_COUNT) return;
    const UiProfileSet* set = ui_profiles_builtin(NULL);
    int at = ui_profile_find(set, CODES[preset]);
    out->maya_names = strcmp(json_str(ui_profile_layer_value(set, at, UIPL_BEHAVIOR, "nomes_novos"), "blender"), "maya") == 0;
    out->parent_direct = json_bool(ui_profile_layer_value(set, at, UIPL_BEHAVIOR, "pai_direto"), false);
    out->component_direct = json_bool(ui_profile_layer_value(set, at, UIPL_BEHAVIOR, "modo_componente_direto"), false);
    out->pose_direct = json_bool(ui_profile_layer_value(set, at, UIPL_BEHAVIOR, "pose_direta"), false);
    out->outliner_flat = json_bool(ui_profile_layer_value(set, at, UIPL_BEHAVIOR, "outliner_sem_colecoes"), false);
    out->attr_editor = json_bool(ui_profile_layer_value(set, at, UIPL_BEHAVIOR, "attribute_editor"), false);
    out->hypershade = json_bool(ui_profile_layer_value(set, at, UIPL_BEHAVIOR, "hypershade"), false);
    out->autokey_animated = json_bool(ui_profile_layer_value(set, at, UIPL_BEHAVIOR, "autokey_so_animados"), false);
}

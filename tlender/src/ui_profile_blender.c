// The Blender profile written from the code (plan item MI44): data/interface_profiles/blender/perfil.json is this text.
// The profile is the program itself, so the file is never read to build the interface: it exists to be inherited (its
// theme and mouse) and to freeze the defaults. tests/test_ui_profile.c writes this text again and compares it with the
// embedded file: a default that changes (a shortcut, a color, a tab) fails the test until the file is written again
// on purpose (tlender_tests profiles-export).
#include "ui_profile.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "prefs.h"
#include "theme.h"

typedef struct Text {
    char* s;
    size_t len, cap;
    bool fail;
} Text;

static void put(Text* t, const char* s) {
    size_t n = strlen(s);
    if (t->fail) return;
    if (t->len + n + 1 > t->cap) {
        size_t cap = t->cap ? t->cap * 2 : 16384;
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

char* ui_profile_blender_text_from(const Keymap* km, const Theme* theme, const WorkspaceList* tabs) {
    Text t = { 0 };
    put(&t, "// O perfil base: o Tlender como ele é sem perfil nenhum. Os outros perfis herdam deste e só dizem o que muda.\n"
            "// GERADO DO CÓDIGO (src/ui_profile_blender.c): não edite à mão. Para gravar de novo depois de mudar um padrão de\n"
            "// propósito: tlender_tests profiles-export. O teste \"profiles\" falha enquanto este arquivo e o código diferirem.\n"
            "{\n  \"codigo\": \"blender\", \"nome\": ");
    put_str(&t, N_("Blender (padrão)"));
    put(&t, ", \"versao\": 1,\n  \"sobre\": ");
    put_str(&t, N_("Os atalhos, as abas e a navegação do Blender (botão do meio orbita)."));
    put(&t, ",\n  \"tema\": { \"preset\": ");
    put_str(&t, theme_preset_code(THEME_BLENDER_DARK));
    put(&t, " },\n  \"mouse\": { \"base\": ");
    put_str(&t, ui_profile_nav_code(NAV_STYLE_BLENDER));
    put(&t, " },\n"
            "  // Os padrões do programa, congelados. Nada lê esta parte para montar a interface: ela existe para o teste.\n"
            "  \"congelado\": {\n"
            "    // as cores do tema padrão\n    \"tema\": {");
    for (int i = 0; i < theme_field_count(); i++) {
        char h[16];
        theme_format_hex(theme_get(theme, i), h, sizeof h);
        put(&t, i ? ",\n      " : "\n      ");
        put_str(&t, theme_field(i)->id);
        put(&t, ": ");
        put_str(&t, h);
    }
    put(&t, "\n    },\n    // todas as ações: [ação, contexto, atalho, segundo atalho]\n    \"teclas\": [");
    for (int a = 0; a < KM_ACTION_COUNT; a++) {
        char c0[64], c1[64], ctx[16];
        keymap_format_chord(km->chord[a][0], c0, sizeof c0);
        keymap_format_chord(km->chord[a][1], c1, sizeof c1);
        snprintf(ctx, sizeof ctx, "%d", (int)keymap_action_context((KmAction)a));
        put(&t, a ? ",\n      [" : "\n      [");
        put_str(&t, keymap_action_id((KmAction)a));
        put(&t, ", ");
        put(&t, ctx);
        put(&t, ", ");
        put_str(&t, c0);
        put(&t, ", ");
        put_str(&t, c1);
        put(&t, "]");
    }
    put(&t, "\n    ],\n    // as abas de fábrica: tipo|nome|áreas\n    \"abas\": [");
    char* line = malloc(4096);
    for (int i = 0; line && i < tabs->count; i++) {
        if (!workspace_to_text(&tabs->tabs[i], line, 4096)) snprintf(line, 4096, "?");
        put(&t, i ? ",\n      " : "\n      ");
        put_str(&t, line);
    }
    free(line);
    // MI44: the behaviour the program has out of the box (the factory preferences that decide how it reacts: input,
    // viewport, undo and saving, interface help). Sizes that follow the device are left out (prefs_size_preset).
    put(&t, "\n    ],\n    // o comportamento de fábrica: preferências de entrada, vista, desfazer e salvamento\n    \"comportamento\": [");
    {
        Prefs* p = calloc(1, sizeof *p);
        if (p) {
            prefs_default(p);
            char b[160];
            const char* fmt[] = { "tooltips = %d", "tooltip_shortcuts = %d", "emulate_numpad = %d", "emulate_3button = %d", "orbit_sensitivity = %.3f",
                                  "zoom_sensitivity = %.3f", "invert_zoom = %d", "orbit_selection = %d", "zoom_to_mouse = %d", "continuous_grab = %d",
                                  "show_grid = %d", "show_fps = %d", "gizmo_size = %.0f", "outline_width = %d", "vsync = %d", "fps_limit_on = %d",
                                  "fps_limit = %d", "gpu_skinning = %d", "skin_influences = %d", "pixel_size = %d", "viewport_aa = %d", "autosave = %d",
                                  "autosave_minutes = %d", "undo_steps = %d", "undo_memory_mb = %d", "autosave_prefs = %d", "sim_cache_mb = %d",
                                  "pose_tools = %d", "cached_playback = %d", "profile_menus = %d", "echo_all_commands = %d" };
            for (size_t i = 0; i < sizeof fmt / sizeof fmt[0]; i++) {
                switch (i) {
                case 0: snprintf(b, sizeof b, fmt[i], p->tooltips); break;
                case 1: snprintf(b, sizeof b, fmt[i], p->tooltip_shortcuts); break;
                case 2: snprintf(b, sizeof b, fmt[i], p->emulate_numpad); break;
                case 3: snprintf(b, sizeof b, fmt[i], p->emulate_3button); break;
                case 4: snprintf(b, sizeof b, fmt[i], p->orbit_sensitivity); break;
                case 5: snprintf(b, sizeof b, fmt[i], p->zoom_sensitivity); break;
                case 6: snprintf(b, sizeof b, fmt[i], p->invert_zoom); break;
                case 7: snprintf(b, sizeof b, fmt[i], p->orbit_selection); break;
                case 8: snprintf(b, sizeof b, fmt[i], p->zoom_to_mouse); break;
                case 9: snprintf(b, sizeof b, fmt[i], p->continuous_grab); break;
                case 10: snprintf(b, sizeof b, fmt[i], p->show_grid); break;
                case 11: snprintf(b, sizeof b, fmt[i], p->show_fps); break;
                case 12: snprintf(b, sizeof b, fmt[i], p->gizmo_size); break;
                case 13: snprintf(b, sizeof b, fmt[i], p->outline_width); break;
                case 14: snprintf(b, sizeof b, fmt[i], p->vsync); break;
                case 15: snprintf(b, sizeof b, fmt[i], p->fps_limit_on); break;
                case 16: snprintf(b, sizeof b, fmt[i], p->fps_limit); break;
                case 17: snprintf(b, sizeof b, fmt[i], p->gpu_skinning); break;
                case 18: snprintf(b, sizeof b, fmt[i], p->skin_influences); break;
                case 19: snprintf(b, sizeof b, fmt[i], p->pixel_size); break;
                case 20: snprintf(b, sizeof b, fmt[i], p->viewport_aa); break;
                case 21: snprintf(b, sizeof b, fmt[i], p->autosave); break;
                case 22: snprintf(b, sizeof b, fmt[i], p->autosave_minutes); break;
                case 23: snprintf(b, sizeof b, fmt[i], p->undo_steps); break;
                case 24: snprintf(b, sizeof b, fmt[i], p->undo_memory_mb); break;
                case 25: snprintf(b, sizeof b, fmt[i], p->autosave_prefs); break;
                case 26: snprintf(b, sizeof b, fmt[i], p->sim_cache_mb); break;
                case 27: snprintf(b, sizeof b, fmt[i], p->pose_tools); break;
                case 28: snprintf(b, sizeof b, fmt[i], p->cached_playback); break;
                case 29: snprintf(b, sizeof b, fmt[i], p->profile_menus); break;
                default: snprintf(b, sizeof b, fmt[i], p->echo_all_commands); break;
                }
                put(&t, i ? ",\n      " : "\n      ");
                put_str(&t, b);
            }
            free(p);
        } else t.fail = true;
    }
    put(&t, "\n    ]\n  }\n}\n");
    if (t.fail) {
        free(t.s);
        return NULL;
    }
    return t.s;
}

char* ui_profile_blender_text(void) {
    Keymap* km = malloc(sizeof *km);
    Theme* theme = malloc(sizeof *theme);
    WorkspaceList* tabs = calloc(1, sizeof *tabs);
    char* text = NULL;
    if (km && theme && tabs) {
        keymap_default(km);
        theme_fill(THEME_BLENDER_DARK, theme);
        workspace_list_default(tabs);
        text = ui_profile_blender_text_from(km, theme, tabs);
    }
    free(km);
    free(theme);
    free(tabs);
    return text;
}

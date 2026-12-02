// Interface profiles as data (plan item MI1): one JSON file per profile (data/interface_profiles/<code>/perfil.json,
// embedded in the program) with up to 10 layers, each one optional; what a profile leaves out comes from the profile
// it inherits ("herda"), normally "blender". Pure data, no ImGui: interface_preset.c answers its API from here.
//
// The file (comments "//" and "/* */" allowed; keys in Portuguese, as the rest of the user's files):
//   "codigo": "maya"            lower-case letters, digits and _ (the folder's name)
//   "nome", "sobre"             shown in the Preferences (msgids of the translation table when they are ours)
//   "versao": 1                 UI_PROFILE_VERSION; a newer file is refused
//   "herda": "blender"          the base profile; without it the profile is a base and must say the theme and the mouse
//   "tema":   { "preset": "MAYA" }                       theme_preset_code                          [in use]
//             + "cantos": 1, "fonte_px": 13, "espaco": [5, 2], "margem_campo": [5, 2], "borda": 0,
//               "icone_barra_px": 32: the measures of the theme's style (theme.h ThemeMetrics)       [in use]
//   "mouse":  { "base": "alt" }                          blender | alt | houdini | voo (NavStyle)   [in use]
//             + "selecao": "blender" | "maya": what the modifiers do when selecting with a box, a lasso or the
//               circle (Blender: Shift adds, Ctrl removes; Maya: Shift toggles, Ctrl removes, Ctrl+Shift adds)  [in use]
//             + "direito": "menu_contexto" | "marking_menu" (the marking menus of "menus"."marking"; where none
//               serves the moment, the context menu)
//   "teclas": [ ["TOOL_MOVE", "W"], ["UNDO", "Ctrl+Z", "Z"], ["GRAB", ""] ]                         [in use]
//             only what changes over the base: keymap_action_id, the chord, the second chord ("" unbinds)
//             ["@toque_segurar:Space", "AREA_MAXIMIZE", "QUICK_FAVORITES"]: a tap runs the first action, holding
//             the key (0.25 s) the second; the key must not be bound to anything else in the profile       [in use]
//             "@hotbox" as the second: holding the key opens the profile's Hotbox (hotbox.h) until it is let go
//   "janela": { "layouts": [ { "tipo": "LAYOUT", "nome": "Modeling", "areas": "<screen.h text>" } ] } [in use]
//             the workspace tabs; without "areas" the tab has its kind's default areas
//   "termos": { "Aplicar transformação": "Freeze Transformations", "@sempre_em_ingles": true }            [in use]
//             the names the program gives to things, over the translation (i18n.h, interface_preset_glossary). A
//             text is the program's own name (English); { "pt": .., "en": .., "es": .. } says it per language.
//             "@sempre_em_ingles": the names show in English in every language unless the user chooses otherwise.
//             + "topo", "base", "esquerda", "direita": the window's strips outside the areas (ui_strips.h)  [in use]
//   "comportamentos": { "nomes_novos": "blender" | "maya", "pai_direto": true }                        [in use]
//             "autokey_so_animados": true: auto-keying keys only the channels that already have a curve (Maya's)
//             "attribute_editor": true: the Properties editor shows the active object as tabs per node (its transform,
//             shape, inputs and materials; attr_editor.h; Maya's Attribute Editor)
//             "hypershade": true: the Shader Editor has a materials browser on its left (create, graph, assign; MI19)
//             "outliner_sem_colecoes": true: the Outliner lists every object without the collections' rows, the
//             cameras first (Maya's Outliner; the collections stay in the scene)
//             the names of new objects ("Cube.001" or "pCube1"); P parents to the active object at once instead of
//             opening the Set Parent To menu. "modo_componente_direto": true: the keys of the vertex / edge / face
//             select modes enter Edit Mode from Object Mode (Maya's F9 / F10 / F11). "pose_direta": true: a click on an
//             armature in Object Mode enters Pose Mode with the bone under the mouse selected (Maya poses joints with no
//             mode). The other keys of the layer are kept for the items that will use them.
//   "icones": { "pacote": "maya", "mapa": { "<ICON>": "<drawing>" } }: the profile's icon pack (icon_pack.h)  [in use]
//   "menus", "cena_nova", "ajuda" and the other keys of "tema", "mouse", "comportamentos" and
//   "janela": read, checked for their JSON type and kept for the items that will use them (ui_profile_layer); nothing
//   in the program reads them yet.
// The user's profiles (interface_preset.c writes and reads them) also have, all in use:
//   "tema": { "nome": "...", "claro": 0 | 1, "cores": { "<theme field>": "#rrggbbaa" } }   the edits over the preset
//   "janela": { "aba_ativa": 0 }
//   "personalizacao": { "predefinicao_teclas": "maya", "menu_editores": 0, "menu_editores_texto": "...",
//                       "ocultos": ["p:modifiers"], "ordem": ["<owner>|<list>"] }
// A key outside this list is a warning (a typo), never an error.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "interface_preset.h"
#include "io_json.h"

#define UI_PROFILE_VERSION 1
#define UI_PROFILE_MAX 32   // profiles in a set
#define UI_PROFILE_DEPTH 8  // "herda" chain

typedef enum UiProfileLayer {
    UIPL_THEME = 0, // "tema"
    UIPL_ICONS,     // "icones"
    UIPL_WINDOW,    // "janela"
    UIPL_MENUS,     // "menus"
    UIPL_KEYS,      // "teclas"
    UIPL_MOUSE,     // "mouse"
    UIPL_TERMS,     // "termos"
    UIPL_BEHAVIOR,  // "comportamentos"
    UIPL_NEW_SCENE, // "cena_nova"
    UIPL_HELP,      // "ajuda"
    UIPL_COUNT
} UiProfileLayer;
const char* ui_profile_layer_key(int layer); // "tema"...
const char* ui_profile_nav_code(int nav);     // "blender", "alt", "houdini", "voo"

// What the reader has to say about the files: errors (the profile is refused) and warnings (it loads).
typedef struct UiProfileLog {
    char line[48][200]; // "maya: teclas[3]: ..." in the interface's language
    int count;          // lines kept (the counts below go on past the end)
    int errors, warnings;
} UiProfileLog;

typedef struct UiProfileTab {
    int kind;           // WS_*
    const char* name;
    const char* layout; // screen.h text, NULL: the kind's default areas
} UiProfileTab;

// A key that does one thing on a tap and another when held ("teclas": ["@toque_segurar:Space", tap, hold])
typedef struct UiProfileTap {
    const char* key; // the chord's text ("Space")
    int tap, hold;   // KmAction
} UiProfileTap;
#define UI_PROFILE_TAPS 8

typedef struct UiProfile {
    JsonDoc doc;          // owns every string below
    char code[32];
    const char* name;
    const char* about;    // "" when missing
    const char* base;     // "herda", NULL for a base profile
    int base_index;       // in the set, -1 (ui_profile_set_link)
    int theme, nav;       // ThemePreset / NavStyle, -1: from the base
    KeymapBinding* keys;  // the profile's own bindings
    int key_count;
    UiProfileTab* tabs;   // the profile's own tabs
    int tab_count;
    bool has_tabs;        // "janela.layouts" is there (even empty: the default tabs)
    UiProfileTap taps[UI_PROFILE_TAPS]; // the profile's own tap x hold keys
    int tap_count;
    const JsonValue* layer[UIPL_COUNT]; // the profile's own layers, NULL when missing
    const JsonValue* custom;            // "personalizacao" (the user's profiles: interface_preset.c), NULL
} UiProfile;

typedef struct UiProfileSet {
    UiProfile items[UI_PROFILE_MAX];
    int count;
} UiProfileSet;

// One file into p (zeroed first). False with the errors in log: nothing is kept. `label` names the file in the log
// until its "codigo" is read.
bool ui_profile_parse(UiProfile* p, const char* text, size_t len, const char* label, UiProfileLog* log);
void ui_profile_free(UiProfile* p);

// A set: add the files, then link. Add returns the index, or -1 (the errors, a repeated code, a full set).
int ui_profile_set_add(UiProfileSet* set, const char* text, size_t len, const char* label, UiProfileLog* log);
// Resolves "herda" (a missing base, a loop and a chain too long are errors: those profiles leave the set) and checks
// that every chain ends in a base with a theme and a mouse. True when no profile was dropped.
bool ui_profile_set_link(UiProfileSet* set, UiProfileLog* log);
void ui_profile_set_free(UiProfileSet* set);
int ui_profile_find(const UiProfileSet* set, const char* code); // -1; the case of the letters doesn't matter

// A profile through its bases (index from ui_profile_find; a bad index answers as an empty base profile).
int ui_profile_theme(const UiProfileSet* set, int index); // THEME_BLENDER_DARK when no profile says
int ui_profile_nav(const UiProfileSet* set, int index);   // NAV_STYLE_BLENDER when no profile says
// The bindings over keymap_default: the bases' first, each profile replacing the actions it names. Returns the count
// (at most max; KM_ACTION_COUNT always fits).
int ui_profile_keys(const UiProfileSet* set, int index, KeymapBinding* out, int max);
// The tap x hold keys through the bases (a profile replaces the keys it names). Returns the count (at most max).
int ui_profile_taps(const UiProfileSet* set, int index, UiProfileTap* out, int max);
// The tabs of the nearest profile that has "janela.layouts"; 0: the program's default tabs.
int ui_profile_tabs(const UiProfileSet* set, int index, const UiProfileTab** out);
// One key of a layer, from the nearest profile that says it (a profile may say only some keys of a layer), NULL.
const JsonValue* ui_profile_layer_value(const UiProfileSet* set, int index, int layer, const char* key);
// A layer of the nearest profile that has it, NULL.
const JsonValue* ui_profile_layer(const UiProfileSet* set, int index, int layer);

// The profiles that come with the program (embedded; read once). `log`, when given, receives what the reader said.
const UiProfileSet* ui_profiles_builtin(const UiProfileLog** log);
// The text of an embedded profile ("maya"), NULL. For the tests and for exporting.
const char* ui_profile_builtin_text(const char* code, size_t* len);

// The Blender profile written from the code (ui_profile_blender.c, plan item MI44): its header and, under "congelado"
// (a key no reader uses), every theme color, every action with its default shortcuts and the factory tabs. It is the
// text of data/interface_profiles/blender/perfil.json; the test compares the two. The caller frees it.
char* ui_profile_blender_text(void);
struct Theme;
char* ui_profile_blender_text_from(const Keymap* km, const struct Theme* theme, const WorkspaceList* tabs);

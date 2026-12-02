// Interface presets: the theme, the keymap, the mouse navigation and the workspace tabs of other programs (Blender
// (the default), Maya, Unreal Engine, Cinema 4D, Houdini, Source Filmmaker), like Blender's own "Industry Compatible"
// keymap goes further. Each part is optional (Preferences > Interface > Interface preset: apply the theme only, or the
// keys only...). The keymaps of every preset are free of conflicts (tests/test_themes.c). Pure data on Prefs (no
// ImGui): the app applies the result with app_prefs_apply and keeps the previous preferences to go back.
//
// User presets: prefs_save_interface writes the interface of the preferences to a file in the presets folder
// (interface_preset_user_dir); interface_preset_load_user reads one over a copy of the preferences.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "prefs.h"
#include "workspace.h"

typedef enum InterfacePreset {
    UIP_BLENDER = 0, UIP_MAYA, UIP_UNREAL, UIP_CINEMA4D, UIP_HOUDINI, UIP_SFM, UIP_COUNT
} InterfacePreset;

const char* interface_preset_name(int preset);  // "Blender (padrão)", "Maya"... (msgid)
const char* interface_preset_code(int preset);  // "BLENDER", "MAYA"...
const char* interface_preset_about(int preset); // a line about the keys and the layout (msgid)
int interface_preset_theme(int preset);         // ThemePreset
int interface_preset_nav(int preset);           // NavStyle

// The keymap of a preset: Blender's defaults, then the preset's bindings.
void keymap_preset_apply(Keymap* km, int preset);
// The bindings a preset changes (for the manual and the Preferences): action, the two chords as text.
typedef struct KeymapBinding {
    int action;
    const char* chord[KM_SLOTS];
} KeymapBinding;
int keymap_preset_bindings(int preset, const KeymapBinding** out);

// The tabs of a preset (their names and areas), replacing the list.
void interface_preset_tabs(int preset, WorkspaceList* l);

enum {
    UIP_PART_THEME = 1,   // the colors (and the theme edits are cleared)
    UIP_PART_KEYMAP = 2,
    UIP_PART_NAV = 4,     // the mouse navigation style
    UIP_PART_TABS = 8,    // the workspace tabs and their areas
    UIP_PART_ALL = 15,
};
// The parts of a preset into the preferences (tabs as text in p->tabs, the first one active).
void interface_preset_apply(Prefs* p, int preset, int parts);

// User presets: interface profiles (ui_profile.h) in %APPDATA%\Tlender\presets\interface\<name>\perfil.json, saying
// what changes over the program's preset they started from. The <name>.ini files of Tlender up to 0.22 are still read
// and listed; interface_preset_convert_ini turns them into profiles.
bool interface_preset_user_dir(char* out, size_t cap); // creates the folder
// The names found there (folders with a perfil.json and stems of the .ini files, once each), sorted. Returns the
// count (at most max).
int interface_preset_user_list(char names[][64], int max);
bool interface_preset_save_user(const Prefs* p, const char* name); // the interface part of p, as <name>/perfil.json
// Removes a user preset (its perfil.json and its old .ini; the folder stays for what else the user put there).
bool interface_preset_delete_user(const char* name);
// Every <name>.ini without a <name>/perfil.json becomes one: written, read back and compared with what the .ini
// gives; only then the .ini moves to the folder "ini_antigos" (nothing is deleted). A file that doesn't convert the
// same stays as it is and goes on being read. Returns how many were converted. Called once when the program starts.
int interface_preset_convert_ini(void);
bool interface_preset_convert_ini_one(const char* name); // one of them
// The folder the user's presets and the profiles' memory live under ("" or NULL: the settings folder). For the tests.
void interface_preset_set_user_root(const char* dir);

// The memory of each profile (the selector at the top of the window): switching keeps the interface as the user had it
// in the profile being left and brings back the one of the profile being entered (the program's when there is none).
// False when preset is the current one (p->ui_preset) or invalid. The scene is never touched: only the preferences.
bool interface_preset_switch(Prefs* p, int preset);
bool interface_preset_memory_has(int preset);
bool interface_preset_memory_save(const Prefs* p);             // under p->ui_preset
bool interface_preset_memory_load(Prefs* p, int preset);
void interface_preset_memory_clear(int preset);                // back to the program's profile next time

// The names of things in a preset (the "termos" of its profile and of the ones it inherits) set as the glossary of
// the translation (i18n.h): "Aplicar transformação" shows as "Freeze Transformations" in the Maya preset. Returns how
// many terms are set; 0 for the Blender preset (no glossary: tr() as before).
enum {
    UIP_TERMS_PROFILE = 0, // as the profile asks ("@sempre_em_ingles": English in every language; else as LANGUAGE)
    UIP_TERMS_ENGLISH,     // the program's names, in English, whatever the interface's language
    UIP_TERMS_LANGUAGE,    // only the names the profile has in the interface's language (English ones: in English)
    UIP_TERMS_OFF,         // Tlender's own names
    UIP_TERMS_COUNT
};
int interface_preset_glossary(int preset, int mode);

// The measures of a theme's style (theme.h): the program's, changed by what the interface profile that owns the theme
// says in "tema" (cantos, fonte_px, espaco, margem_campo, borda, icone_barra_px). A theme without a profile of its
// own (Blender Light, the user's) has the program's.
void interface_theme_metrics(int theme, ThemeMetrics* out);

// The window's strips of a preset (ui_strips.h): the ones its profile says, through the profiles it inherits. None
// for the Blender preset.
struct StripLayout;
void interface_preset_strips(int preset, struct StripLayout* out);
// The menus a preset's profile describes (ui_menus.h): the list under "barra", "conjuntos" or "cabecalho", NULL when
// the profile has none (the menus of always).
struct JsonValue;
const struct JsonValue* interface_preset_menus(int preset, const char* key);
// The Help Line's text of a preset for a mode ("ajuda": { "linha": { "objeto": "...", "edicao": "..." } }; the mode
// codes are ui_menus.h's), NULL when the profile says none.
const char* interface_preset_help_line(int preset, const char* mode_code);
bool interface_preset_marking(int preset); // the right button opens the profile's marking menus (mouse.direito)
// The "icones" layer of a preset's profile (icon_pack.h: the pack and its map), through its bases; NULL: the program's.
const struct JsonValue* interface_preset_icons(int preset);

// A key that runs one action on a tap and another when held (plan item MI20; Maya's Space): from the "teclas" of the
// preset's profile. km_tap_hold_step is called every frame with the key's state and the time: it returns the action
// to run now (the hold one KM_HOLD_SECONDS after the press, once; the tap one on a release before that), or -1.
#define KM_HOLD_SECONDS 0.25
#define KM_TAP_HOTBOX (-10) // a hold that opens the profile's Hotbox ("@hotbox", hotbox.h), not a keymap action
typedef struct KmTapHold {
    KmChord chord;
    int tap, hold;  // KmAction
    double t0;      // runtime: when it was pressed
    bool down, fired;
} KmTapHold;
int interface_preset_tap_holds(int preset, KmTapHold* out, int max);
int km_tap_hold_step(KmTapHold* t, bool down, double now);

// The mouse map of a preset (plan item MI28; "mouse" of its profile): what the modifiers do in a region selection
// (box, lasso). The values of MOUSE_OP_* are SelectOp's (edit.h).
enum { MOUSE_SELECT_BLENDER = 0, MOUSE_SELECT_MAYA };
enum { MOUSE_OP_SET = 0, MOUSE_OP_ADD, MOUSE_OP_SUB, MOUSE_OP_TOGGLE };
typedef struct MouseMap {
    int select_style; // MOUSE_SELECT_*
} MouseMap;
void interface_preset_mouse(int preset, MouseMap* out);
// Blender: Shift adds, Ctrl removes. Maya: Shift toggles, Ctrl removes, Ctrl+Shift adds. Nothing held: a new selection.
int mouse_select_op(int style, bool shift, bool ctrl);

// The behaviors of a preset ("comportamentos" of its profile; plan item MI24)
typedef struct UiBehavior {
    bool maya_names;    // new objects are named as in Maya ("pCube1"), scene_set_name_style
    bool parent_direct; // P parents the selection to the active object at once (no menu)
    bool component_direct; // the select mode keys enter Edit Mode from Object Mode (Maya's F9 / F10 / F11)
    bool pose_direct;   // a click on an armature in Object Mode poses the bone under the mouse
    bool autokey_animated; // auto-keying only keys the channels that already have a curve (Maya's Auto Key)
    bool outliner_flat; // the Outliner lists the objects without the collections, the cameras first (Maya's)
    bool attr_editor;   // the Properties editor as the Attribute Editor: tabs per node of the active object (Maya's)
    bool hypershade;    // the Shader Editor with a materials browser on its left: create, graph, assign (Maya's Hypershade)
} UiBehavior;
void interface_preset_behavior(int preset, UiBehavior* out);

// The interface part of two preferences is the same (theme and its edits, keymap, navigation, tabs, customization).
bool interface_preset_same(const Prefs* a, const Prefs* b);
// The interface of a user preset over a copy of p: theme, keymap, navigation, tabs and customization are replaced.
bool interface_preset_load_user(Prefs* p, const char* name);
bool interface_preset_load_user_file(Prefs* p, const char* path);

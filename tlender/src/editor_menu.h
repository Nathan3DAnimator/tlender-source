// The editor type menu's organization (sugestão #81; Preferences > Customize > Editor menu): the groups of editors the
// menu shows as columns. Styles: the default (screen.c's groups), by function (Animators, Modeling, Texturing, VFX,
// Simulation, General) and the user's own, kept as text in the preferences: "Name=CODE,CODE;Name 2=CODE" with the
// editors' codes (screen.c: VIEW_3D, GRAPH_EDITOR...). An editor a custom menu leaves out goes to an "Others" group, so
// no editor is ever out of reach. No UI here (ui_screen.c draws the menu, ui_theme_editor.c edits it).
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "screen.h"

#define EM_MAX_GROUPS 12
#define EM_NAME_LEN 32
#define EM_TEXT_LEN 1024

typedef enum EditorMenuStyle { EMS_DEFAULT = 0, EMS_BY_FUNCTION, EMS_CUSTOM, EMS_COUNT } EditorMenuStyle;

typedef struct EditorMenu {
    int ngroups;
    char name[EM_MAX_GROUPS][EM_NAME_LEN]; // the built-in groups: msgids (name_msgid); the user's: as typed
    bool name_msgid[EM_MAX_GROUPS];
    int count[EM_MAX_GROUPS];
    int editors[EM_MAX_GROUPS][ED_COUNT];
} EditorMenu;

const char* editor_menu_style_name(int style); // msgid
// The menu of a style (custom: parsed from text; an empty or broken text gives the default). Always complete.
void editor_menu_build(int style, const char* custom, EditorMenu* out);
// The text form of a menu (what Preferences keep for the custom style). False when it doesn't fit.
bool editor_menu_format(const EditorMenu* m, char* out, size_t cap);
// Text -> menu (the "Others" group added for the editors left out). False when the text has no group.
bool editor_menu_parse(const char* text, EditorMenu* out);
// Edits of a menu (the custom editor): add / remove / move a group or an editor of a group.
int editor_menu_add_group(EditorMenu* m, const char* name); // its index, -1 when full
void editor_menu_remove_group(EditorMenu* m, int g);
void editor_menu_move_group(EditorMenu* m, int g, int dir);
bool editor_menu_add_editor(EditorMenu* m, int g, int editor); // false when already in that group
void editor_menu_remove_editor(EditorMenu* m, int g, int k);
void editor_menu_move_editor(EditorMenu* m, int g, int k, int dir);

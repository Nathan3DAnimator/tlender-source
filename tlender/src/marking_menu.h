// Marking menus as data (plan item MI17; Maya's): a radial menu that opens under the mouse while a button is held,
// with up to eight items around (N, NE, E, SE, S, SW, W, NW) and a list below. An item of the ring can be another
// radial menu. A quick stroke in the direction of an item picks it without the menu being drawn; a stroke with a
// corner goes through a submenu. The interface profile describes them in "menus"."marking" (ui_menus.h has the items):
//   "marking": [ { "nome": "Objeto", "quando": { "botao": "direito", "mod": "", "modos": ["objeto"] },
//                  "radial": { "N": "SELECT_EDGE", "W": "SELECT_VERTEX",
//                              "E": { "nome": "Criar", "radial": { "N": { "item": "add_mesh|Cubo" } }, "lista": [] } },
//                  "lista": ["SELECT_ALL", "-", "@object"] } ]
// "quando": the button ("direito", "esquerdo", "meio"), the modifiers ("", "shift", "ctrl", "ctrl+shift") and the
// modes it serves (missing: every mode). The first menu of the list that serves the moment is the one that opens.
// Pure data and geometry here (no ImGui); ui_marking_menu.c draws and follows the mouse. Other radial menus of the
// program can use the same engine (the geometry and the stroke are not tied to the profile).
#pragma once
#include <stdbool.h>

#include "ui_profile.h"

#define MM_SLOTS 8
#define MM_DEPTH 3 // radial menus inside radial menus
enum { MM_N = 0, MM_NE, MM_E, MM_SE, MM_S, MM_SW, MM_W, MM_NW };
enum { MM_MOD_SHIFT = 1, MM_MOD_CTRL = 2 };
enum { MM_BUTTON_LEFT = 0, MM_BUTTON_RIGHT = 1, MM_BUTTON_MIDDLE = 2 };

const char* mm_slot_key(int slot);            // "N", "NE"...
int mm_slot_from_key(const char* key);        // -1
void mm_slot_dir(int slot, float* x, float* y); // the unit direction on the screen (y grows down: N is 0, -1)
// The slot a displacement points at, -1 inside the dead zone.
int mm_slot(float dx, float dy, float dead);
// The slots of a stroke (the points the mouse went through): one per straight part. The stroke is read in steps of
// min_len; a part is two steps or more in the same direction (a lone step aside is the hand shaking). A stroke too
// short for that is its direction from the first point to the last. Returns how many (0: the mouse didn't leave the
// dead zone).
int mm_stroke(const float (*points)[2], int count, float min_len, int* out, int cap);

typedef struct MmMenu {
    const char* name;
    const JsonValue* slot[MM_SLOTS]; // the item of each direction, NULL when empty
    const JsonValue* list;           // the items below (an array), NULL
} MmMenu;
// A marking menu (or a radial submenu) of the file. False when it is not one.
bool mm_menu_read(const JsonValue* menu, MmMenu* out);
bool mm_is_submenu(const JsonValue* item); // an item of the ring that is another radial menu
// The item a stroke reaches from a menu: each slot but the last goes into a submenu. NULL when a slot is empty or
// the stroke goes on past an item that is not a submenu. *last_menu (may be NULL): the menu the last slot was read in.
const JsonValue* mm_walk(const JsonValue* menu, const int* slots, int count);
// The first menu of the list that serves the button, the modifiers and the mode (MENU_MODE_* bit, ui_menus.h).
const JsonValue* mm_find(const JsonValue* marking, int button, unsigned mods, unsigned mode_bit);
// What the reader has to say about "menus"."marking" (called by menus_check): false on an error.
bool mm_check(const JsonValue* marking, const char* who, UiProfileLog* log);
// Every item of the menus, submenus included (the separators don't count).
int mm_count_items(const JsonValue* marking);

// Menus as data (plan item MI5a): the main menu bar, its menu sets and the 3D view header's menus described in the
// interface profile's "menus" layer (ui_profile.h), over what the program already has: the keymap actions and the
// registered menus (ui.h, UiMenuId), which stay written in C. A profile without "menus" (Blender's) has the menus of
// always, drawn by the code of always.
//   "menus": {
//     "barra": [ <menu>, ..., "@conjunto", ... ],   // the menu bar, in order ("@conjunto": where the set's menus go)
//     "conjuntos": [ { "nome": "Modeling", "menus": [ <menu>, ... ] }, ... ],   // menu sets: one is active at a time
//     "cabecalho": [ <menu>, ..., "@modo" ]         // the 3D view header ("@modo": the mode's own menus, as always)
//     "marking": [ ... ]                            // the marking menus (marking_menu.h)
//     "hotbox": [ { "zona": "N", ... } ]            // the Hotbox's zones (hotbox.h)
//   }
//   <menu>: "@id"  a registered menu whole, under its own name ("@file", "@add"...; the ids are in menus_reg_id)
//         | { "nome": "Modify", "itens": [ <item>, ... ], "modos": ["objeto", "edicao"] }   ("modos": only in them)
//         | { "menu": "@add", "nome": "Create" }     a registered menu under another name
//   <item>: "-"                                      a separator
//         | "GROUP"                                  a keymap action, under its label (the profile's glossary renames it)
//         | { "acao": "APPLY_MENU", "nome": "Freeze Transformations..." }   an action under another name
//         | "@add" | { "menu": "@add", "nome": "Create" }   a registered menu as a submenu
//         | { "itens_de": "@window" }                the items of a registered menu, in place
//         | { "item": "object|Aplicar|Todas as transformações", "nome": "Freeze Transformations" }
//                                                    one item of a registered menu, by its path (msgids)
//         | { "op": "object.apply", "args": "what=scale", "nome": "Freeze Scale" }   an operator of the registry
//                                                    (op_registry.h) with its arguments
//         | { "nome": "Editors", "itens": [ ... ] }  a submenu
// Pure data here (no ImGui); ui_menus_draw.c draws them.
#pragma once
#include <stdbool.h>

#include "ui_profile.h"

#define MENUS_DEPTH 4    // submenus inside submenus
#define MENUS_BAR_MAX 24 // menus of a bar, of a set or of the header
#define MENUS_SETS_MAX 12

// The registered menus by id, in UiMenuId's order (ui.c's table has the same ids: the in-app test compares them).
int menus_reg_count(void);
const char* menus_reg_id(int menu);
int menus_reg_find(const char* id); // "add" or "@add"; -1

enum { MENU_MODE_OBJECT = 1, MENU_MODE_EDIT = 2, MENU_MODE_POSE = 4, MENU_MODE_SCULPT = 8, MENU_MODE_TEXPAINT = 16, MENU_MODE_OTHER = 32,
       MENU_MODE_ALL = 63 };
unsigned menus_mode_from_code(const char* code); // "objeto", "edicao", "pose", "escultura", "pintura", "outro"; 0

typedef enum MenuItemKind { MENU_ITEM_SEPARATOR = 0, MENU_ITEM_ACTION, MENU_ITEM_MENU, MENU_ITEM_INLINE, MENU_ITEM_PATH, MENU_ITEM_SUB,
                            MENU_ITEM_OP } MenuItemKind;
typedef struct MenuItem {
    int kind;
    int action;              // MENU_ITEM_ACTION: the KmAction
    int menu;                // MENU_ITEM_MENU / _INLINE: the registered menu
    const char* path;        // MENU_ITEM_PATH: "root|sub|...|item"
    const char* op;          // MENU_ITEM_OP: the operator's id
    const char* args;        // MENU_ITEM_OP: its arguments ("name=value ..."), "" when none
    const char* name;        // the name the profile gives it (NULL: its own)
    const JsonValue* items;  // MENU_ITEM_SUB
} MenuItem;

typedef enum MenuKind { MENU_DATA = 0, MENU_REGISTERED, MENU_SET_SLOT, MENU_MODE_SLOT } MenuKind;
typedef struct MenuDesc {
    int kind;
    int menu;               // MENU_REGISTERED
    const char* name;       // NULL: the registered menu's own
    const JsonValue* items; // MENU_DATA
    unsigned modes;         // MENU_MODE_*: where it shows
} MenuDesc;

// One item / one menu of the file. False when it is not understood (the reader's check says why).
bool menus_item_read(const JsonValue* item, MenuItem* out);
bool menus_menu_read(const JsonValue* menu, MenuDesc* out);

// What the reader has to say about the "menus" layer of one profile (called by ui_profile_parse): false on an error.
bool menus_check(const JsonValue* menus, const char* who, UiProfileLog* log);

// The lists of a profile through its bases (each from the nearest profile that says it): "barra", "conjuntos",
// "cabecalho". NULL when no profile on the way says it.
const JsonValue* menus_of_profile(const UiProfileSet* set, int index, const char* key);
int menus_set_count(const JsonValue* sets);
const char* menus_set_name(const JsonValue* sets, int at);
const JsonValue* menus_set_menus(const JsonValue* sets, int at);
// Every item of a list of menus, submenus included (separators and the slots don't count).
int menus_count_items(const JsonValue* menus);
// The key that names an item in a map of the profile (the Shelf's "icones", plan item MI7a): the action's id
// ("GROUP"), the item's path ("add_mesh|Cubo"), "@" and the registered menu ("@add_curve"), the operator's id. NULL for
// a separator or a submenu.
const char* menus_item_key(const MenuItem* it, char* buf, size_t cap);

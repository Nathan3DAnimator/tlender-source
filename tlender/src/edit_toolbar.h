// The modeling toolbars as data (revisão da modelagem, MR-B): one Edit Mode toolbar of a mesh by categories, the same in
// every workspace, view and floating window (it replaced Blender's 12 slots beside the old "hard surface" strip, which
// repeated Bevel, Inset, Loop Cut and Knife), and the modeling tools of Object Mode (booleans, the drawn cut, quick
// modifiers, joining). Below Select | Move, Rotate, Scale, Transform (ui.c) come the categories, each split from the
// next by the shelf's divider:
//   Extrudar e criar | Cortar | Arestas e bordas | Deformar | Limpar e juntar
// A category holds slots; a slot is one button showing its last pick, and its other tools are in the flyout (right
// click or hold, as Blender's). The frequent tools are the first of their slot, the rare ones wait in the flyout.
// Each entry is one tool only once (tests/test_edit_toolbar.c checks it), with a rich tooltip: the name, one sentence
// of what it does, how to use it (click / drag / keys) and its shortcut.
// Pure data (no ImGui): ui_meshtool.c draws the Edit Mode bar, ui_hs.c the Object Mode group.
#pragma once
#include <stdbool.h>

typedef enum EtKind {
    ET_TOOL = 0, // an active tool with its gizmo (MeshTool, app_meshtool.h): stays on until another is picked
    ET_OP,       // an operator run at once on the selection (HsOp, app_hs.h); Adjust Last Operation (F9) changes it
    ET_MODAL,    // a modal operator the mouse drives (HsModal)
    ET_MERGE,    // merging: 0 the menu, 1 by distance (interactive), 2 Target Weld, 3 Auto Merge (a toggle)
    // Object Mode
    ET_BOOL,     // a boolean with the selected objects as cutters (BoolToolOp)
    ET_BOXCUT,   // the drawn cut (BoxCutter)
    ET_MODIFIER, // a modifier added to the active object (ModifierType)
    ET_OBJECTS,  // 0 join the objects, 1 merge the meshes (welding the seams)
} EtKind;

typedef enum EtCategory {
    ETC_CREATE = 0, // Extrudar e criar
    ETC_CUT,        // Cortar
    ETC_EDGES,      // Arestas e bordas
    ETC_DEFORM,     // Deformar
    ETC_CLEAN,      // Limpar e juntar
    ETC_EDIT_COUNT,
    // Object Mode ("Modelagem")
    ETC_OBJ_CUT = ETC_EDIT_COUNT, // booleans and the drawn cut
    ETC_OBJ_MODIFIERS,            // the quick modifiers
    ETC_OBJ_JOIN,                 // join / merge meshes
    ETC_COUNT
} EtCategory;

typedef struct EditToolEntry {
    int kind;            // EtKind
    int what;            // MeshTool, HsOp, HsModal, the merge / object variant, BoolToolOp or ModifierType
    int icon;            // IconId (0 for ET_TOOL: the MeshTool's icon)
    const char* label;   // msgid (NULL for ET_TOOL: the MeshTool's name)
    const char* tip;     // msgid: what it does, one sentence
    const char* howto;   // msgid: how to use it (clicks, drags, keys)
    int action;          // its shortcut (KmAction), -1
    int slot;            // its button: entries of one slot share it (the first is the default)
} EditToolEntry;

// The Edit Mode bar (entries in order: category by category, slot by slot) and the Object Mode group.
int edit_toolbar_count(void);
const EditToolEntry* edit_toolbar_entry(int i);
int object_toolbar_count(void);
const EditToolEntry* object_toolbar_entry(int i);
// Slots are numbered across both tables (0..edit_toolbar_slot_count()-1).
#define ET_SLOT_MAX 32
int edit_toolbar_slot_count(void);
int edit_toolbar_slot_category(int slot);         // EtCategory
int edit_toolbar_slot_first(int slot);            // the entry index (edit or object table, see edit_toolbar_slot_object)
bool edit_toolbar_slot_object(int slot);          // the slot belongs to the Object Mode table
const char* edit_toolbar_category_name(int c);    // msgid
// The entry of an active tool (MeshTool) in the Edit Mode table, -1.
int edit_toolbar_find_tool(int mesh_tool);
// The entry's shown name and icon (ET_TOOL entries take them from the MeshTool table).
const char* edit_toolbar_label(const EditToolEntry* e); // msgid
int edit_toolbar_icon(const EditToolEntry* e);

// Where the Object Mode "Modelagem" group shows by default: Layout, Hard Surface and Retopology (the modeling tabs).
// The others keep it hidden until the View menu (or the group's own button) shows it.
bool edit_toolbar_object_default(int workspace_kind);

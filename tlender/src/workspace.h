// Workspace tabs, like Blender's: a list of named tabs, each with its own tree of areas (screen.h) and a kind (the
// built-in workspace it was made from: Layout, Shading, Sculpting...). The kind gives a tab its behavior (Sculpting
// enters Sculpt Mode, Retopology turns on its tools); the name is free (renamed by a double-click). Tabs are added
// from any built-in workspace or as a copy of another, removed, renamed and reordered. Pure data (no ImGui): saved as
// text in userpref.ini ([workspaces]) by prefs.c.
//
// A new built-in workspace: an id in the WS_* enum below and one row in k_templates (workspace.c) with its code,
// name and screen_init_* function.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "screen.h"

// The built-in workspaces (kinds of tabs).
typedef enum WorkspaceKind {
    WS_LAYOUT = 0, WS_SHADING = 1, WS_UV = 2, WS_ANIMATION = 3, WS_ANIMGRAPH = 4, WS_HARDSURFACE = 5,
    WS_SCULPT = 6,     // Sculpting (Sculpt Mode)
    WS_RETOPO = 7,
    WS_TEXTURING = 8,  // Texturing (Texture Paint mode, the Substance Painter layout)
    WS_LIGHTING = 9,   // Lighting (a Rendered view over the Light Editor; light.h, ui_lighting.c)
    WS_COMPOSITING = 10, // Compositing (the compositor node tree; compositor.h)
    WS_VIDEO = 11,     // Video Editing (the Sequencer with the sound strips; sequencer.h)
    WS_RIGGING = 12,   // Rigging (the rig panel, the face tools and controls; rig_panel.h, face_rig.h)
    WS_SIMULATION = 13, // Simulation (the simulation nodes, EmberGen / LiquiGen style; simnodes.h). 12: Rigging (wave 0.08)
    WS_TRACKING = 14,  // Motion Tracking (the Movie Clip Editor and the camera solve; movieclip.h, wave 0.08: 12 and 13 are
                       // other branches' ids)
    WS_ROTO = 15,      // Rotoscoping (masks over a clip, planar tracking, automatic roto; mask.h, ui_roto.c)
    WS_CROWD = 16,     // Crowd (the crowd nodes, agents with their crowd anim graphs; crowd.h, wave 0.10)
    WS_LOOKDEV = 17,   // Lookdev (plan item I43: turntable, variants, A/B; lookdev.h, ui_lookdev.c). Not a default tab
    WS_MOCAP = 18,     // Mocap (plan item MC11: the video mocap's six steps; ui_mocap.c, mocap_wizard.h)
    WS_ANIM2D = 19,    // 2D Animation (Blender's 2D Animation template: the camera view, Draw Mode, the layers' keys;
                       // gpencil_ux.h "Criar projeto 2D"). Right after Animation in the factory tabs
    WS_COUNT
} WorkspaceKind;

#define TL_MAX_WORKSPACES 32
#define TL_WORKSPACE_NAME_LEN 64

typedef struct WorkspaceTemplate {
    int kind;          // WS_*
    const char* code;  // file name: "LAYOUT", "SHADING"... (stable)
    const char* name;  // tab name: Blender's English names, not translated (they are data, as in Blender)
    void (*init)(Screen* s, int id_base);
    bool default_tab;  // in the factory list of tabs
} WorkspaceTemplate;

int workspace_template_count(void);
const WorkspaceTemplate* workspace_template(int i);         // i-th, in menu order; NULL out of range
const WorkspaceTemplate* workspace_template_find(int kind); // NULL when no built-in workspace has that kind
int workspace_kind_from_code(const char* code);             // -1 when unknown
const char* workspace_kind_code(int kind);                  // "?" when unknown

typedef struct WorkspaceTab {
    char name[TL_WORKSPACE_NAME_LEN];
    int kind;
    Screen screen;
} WorkspaceTab;

typedef struct WorkspaceList {
    WorkspaceTab tabs[TL_MAX_WORKSPACES];
    int count;
    int next_base; // area ids of the next tab: next_base * 1000 + 1, 2... (unique across tabs while the app runs)
} WorkspaceList;

// The factory tabs (every default_tab template, in order).
void workspace_list_default(WorkspaceList* l);
// Area id base for a new screen (every call a new one).
int workspace_new_base(WorkspaceList* l);
// A new tab made from the built-in workspace `kind` (its default areas), inserted at index `at` (-1 or past the end:
// last). name NULL: the template's. The name is made unique ("Layout.001"). Returns the index, -1 when full/unknown.
int workspace_add(WorkspaceList* l, int kind, const char* name, int at);
// A copy of tab i right after it (same kind and areas, new area ids, name made unique). -1 when full.
int workspace_duplicate(WorkspaceList* l, int i);
// Removes tab i; false for the last tab. *active (may be NULL) follows its tab, or goes to the neighbor.
bool workspace_remove(WorkspaceList* l, int i, int* active);
// Moves tab from to index to (the others shift); *active follows its tab.
bool workspace_move(WorkspaceList* l, int from, int to, int* active);
// Renames tab i (trimmed, unique among the other tabs: Blender's ".001"). False for an empty name.
bool workspace_rename(WorkspaceList* l, int i, const char* name);
// Tab i back to its kind's default areas (new area ids).
bool workspace_reset(WorkspaceList* l, int i);
int workspace_find_kind(const WorkspaceList* l, int kind); // first tab of a kind, -1
int workspace_find_name(const WorkspaceList* l, const char* name); // -1
// A unique tab name from base (base itself when free; skip: a tab index ignored, -1).
void workspace_unique_name(const WorkspaceList* l, const char* base, int skip, char* out, size_t cap);

// One tab as text: "CODE|name|layout" (layout in screen.h's text form). Parse: false on error (l unchanged).
bool workspace_to_text(const WorkspaceTab* w, char* out, size_t cap);
bool workspace_from_text(WorkspaceTab* w, const char* text, int id_base);

// Saved tabs (userpref.ini / startup.ini: [workspaces] tabs_rev) brought up to the built-in workspaces added since, so a
// user who kept tabs of an older version gets the new ones without losing any tab or layout of theirs.
//   rev 0 -> 1: "2D Animation" (WS_ANIM2D), right after the first Animation tab (at the end without one).
#define WORKSPACE_TABS_REV 1
// tabs: *count texts (workspace_to_text) of stride chars each, room for cap of them. A tab of a kind added after `rev` is
// inserted unless one of that kind is already there (a full list gets nothing); *active (may be NULL) follows its tab.
// No tabs (*count 0: the factory ones, which already have the new tabs): only *active moves past the new tabs, so it still
// shows the same tab. True when something changed.
bool workspace_tabs_migrate(char* tabs, size_t stride, int* count, int cap, int* active, int rev);

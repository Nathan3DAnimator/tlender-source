// The cut and topology tools of the market in Edit Mode of a mesh (MR-C; app_mrcut.c): Multi-Cut (Maya), Connect
// (Maya / 3ds Max), Smart Extrude (3ds Max), Close Hole (Cinema 4D's Close Polygon Hole), Stitch borders (Cinema 4D's
// Stitch and Sew) and Target Weld (Maya) as tools of the Edit Mode toolbar (MTOOL_*, meshtool_table.c). Each shows
// what it will do before it does it (the cut line and the loop, the cap of the hole, the stitch's pairs, the weld's
// target) and runs as one undo step; Connect, Smart Extrude, the loop, the hole and the stitch keep Adjust Last
// Operation. The operators are mesh_ops.h's (mesh_ops_cut.c, mesh_ops_topo.c).
#pragma once
#include <stdbool.h>

struct App;
struct HsCall;
struct ImDrawList;

void app_mrcut_free(struct App* app);
void app_mrcut_reset(struct App* app); // the tool changed: a stroke or drag in progress is dropped
// Multi-Cut, Close Hole, Stitch and Target Weld: hover, clicks and drags (input.c through app_mtool_input). True: the
// frame's mouse is taken (a click on nothing with nothing going on is left to the selection).
bool app_mrcut_input(struct App* app, float mx, float my, bool hover);
// Connect (the free ring) and Smart Extrude (the normal handle): a press on the gizmo starts the live modal.
bool app_mrcut_gizmo_press(struct App* app, int tool, float mx, float my);
// The previews in the 3D view (ui_meshtool.c).
void app_mrcut_draw(struct App* app, struct ImDrawList* dl);
// The active tool's settings in the tool strip (ui_mesh_tool_settings).
void app_mrcut_settings(struct App* app);
// Adjust Last Operation of the MR-C operators (ui_hs.c); false: not one of them.
bool app_mrcut_redo_widgets(struct App* app, struct HsCall* c, bool* changed, bool* done);

// The status bar's hints for the step the tool is in (ui.c): kind 0 left button, 1 right button, 2 a key.
typedef struct MrHint {
    int kind;
    const char* key;   // kind 2: the key as shown (not translated)
    const char* label; // msgid
} MrHint;
int app_mrcut_hints(struct App* app, MrHint* out, int cap);

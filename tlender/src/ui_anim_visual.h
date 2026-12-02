// The animator's visualization tools in the interface (item AN-D of the animation review; drawover.h and
// anim_visual.h are the cores): 2D drawing over the view, the Ghosting Editor on the onion skin, the arc tracker of a
// mesh vertex, the spacing chart and the physics help. Every switch is off until the animator turns it on, every
// change is one undo step, and every action is a function the in-app test calls.
#pragma once
#include <stdbool.h>

typedef struct App App;
struct ImDrawList;

// --- 2D drawing over the view ---------------------------------------------------------------------------------------
typedef enum AvDrawTool { AV_PENCIL = 0, AV_LINE, AV_ARROW, AV_TEXT, AV_ERASER, AV_TOOL_COUNT } AvDrawTool;
bool ui_av_draw_armed(const App* app);  // the drawing tool is on: presses in the view draw
void ui_av_draw_arm(App* app, bool on); // the toolbar in the view appears with it
void ui_av_draw_set(int tool, const float color[4], float width_px, int space, int hold); // tool settings (tests)
// A stroke through the functions the mouse calls (screen pixels). begin false when the press is not taken.
bool ui_av_draw_begin(App* app, float mx, float my);
void ui_av_draw_update(App* app, float mx, float my);
void ui_av_draw_end(App* app, bool confirm); // confirm: one undo step "Desenho 2D"
bool ui_av_draw_stroking(void);
bool ui_av_draw_text(App* app, float mx, float my, const char* text); // the text tool at a point (one undo step)
int ui_av_draw_strokes_drawn(void); // strokes drawn over the view last frame (onion ghosts included)
// The mouse in the 3D view (input.c): true when the drawing tool used it.
bool ui_av_draw_input(App* app, float mx, float my, bool hover);

// --- Ghosting ----------------------------------------------------------------------------------------------------------
typedef struct GhostUi {
    int mode;                  // GhostMode (anim_visual.h)
    int range_start, range_end;
    float color_before[3], color_after[3];
    float opacity_before, opacity_after; // per side, times the onion skin's opacity
    int targets[8];            // objects with ghosts besides the active one (-1 none); empty: the active one
    int target_count;
} GhostUi;
GhostUi* ui_av_ghost_settings(void);
void ui_av_ghost_add_selected(App* app); // the selected armatures and meshes become ghost targets
void ui_av_ghost_clear_targets(void);
void ui_mesh_ghost_stats(int* ghosts, int* tris); // last frame's mesh ghosts and triangles drawn
int ui_av_bone_ghosts_drawn(void);                // last frame's bone ghosts (poses) drawn

// --- Arc tracker -------------------------------------------------------------------------------------------------------
void ui_av_arc_set(App* app, bool on, int object, int vertex); // the tracked vertex (object -1: pick with a click)
bool ui_av_arc_on(void);
bool ui_av_arc_picking(void); // waiting for the click on the mesh
bool ui_av_arc_pick_at(App* app, float mx, float my); // picks the vertex under the mouse of the visible meshes
int ui_av_arc_points(void);                            // points of the last drawn arc
bool ui_av_arc_drag_begin(App* app, float mx, float my);
void ui_av_arc_drag_update(App* app, float mx, float my);
void ui_av_arc_drag_end(App* app, bool confirm);
bool ui_av_arc_dragging(void);

// --- Spacing chart -----------------------------------------------------------------------------------------------------
bool* ui_av_spacing_open(void);
void ui_av_spacing_window(App* app); // drawn every frame from ui.c (only when open)
// The rows the chart shows (the segments after the selected keys): how many last frame
int ui_av_spacing_rows(void);

// --- Physics help ------------------------------------------------------------------------------------------------------
bool* ui_av_physics_on(void);
int ui_av_physics_jumps(App* app, int* out, int cap); // the intervals in the air found (pairs), the samples ready
bool ui_av_physics_ready(App* app);                   // every frame of the range sampled
int ui_av_physics_fix(App* app, int f0, int f1);      // "Corrigir trajetória": one undo step; frames keyed

// --- Drawing and settings ----------------------------------------------------------------------------------------------
void ui_av_draw_overlays(App* app, struct ImDrawList* dl); // ghosts (under), drawings, arc, physics: from ui_rig.c
void ui_av_viewport(App* app);                             // the drawing toolbar in the view, from ui.c
void ui_av_popover(App* app);                              // the sections of the overlays popover
void ui_av_playblast_option(App* app);                     // the playblast window's checkbox

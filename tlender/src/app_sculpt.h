// Sculpt Mode in the app (app_sculpt.c): the session of the sculpted object, the brush strokes from the mouse or a
// pen (spacing, stabilizer, airbrush, anchored, line, drag dot), the gestures (box / lasso / line), the modals (F,
// Shift+F, R, Shift+R, Mesh Filter, Expand), the operations of the menus and the undo steps. The UI is ui_sculpt.c;
// the brushes and tools are sculpt.h.
#pragma once
#include <stdbool.h>

#include "sculpt.h"

struct App;

// The toolbar's tools that are not brushes: gestures and the Mesh Filter
typedef enum SculptGestureTool {
    SGT_BOX_MASK = 0, SGT_LASSO_MASK, SGT_BOX_HIDE, SGT_LASSO_HIDE, SGT_BOX_FSET, SGT_LASSO_FSET, SGT_BOX_TRIM,
    SGT_LASSO_TRIM, SGT_LINE_PROJECT, SGT_COUNT
} SculptGestureTool;
typedef enum SculptToolKind { STK_BRUSH = 0, STK_GESTURE, STK_FILTER } SculptToolKind;
typedef enum SculptPhase {
    SCP_NONE = 0, SCP_WAIT,  // the button is down but the mouse is not over the mesh yet
    SCP_STROKE, SCP_GESTURE, SCP_RADIUS, SCP_STRENGTH, SCP_VOXEL, SCP_DETAIL, SCP_FILTER, SCP_EXPAND
} SculptPhase;

typedef struct SculptApp {
    SculptSession* ss;
    int object;               // the session's object
    SculptStrokeState st;
    int phase;                // SculptPhase
    int tool_kind;            // SculptToolKind of the toolbar
    int gesture;              // SculptGestureTool
    int filter;               // SculptFilter of the Mesh Filter tool
    // the stroke
    int type;                 // the brush's type (SB_SMOOTH with Shift)
    bool invert, smooth;
    float sx, sy;             // the stroke's position (the mouse through the stabilizer)
    float last_x, last_y;     // where the last dab went (pixels)
    float press_x, press_y;
    float dist;               // pixels moved since the last spaced dab
    double last_time;         // the last airbrush dab
    vec3 last_loc;            // mesh space: the last dab (drag brushes move from it)
    vec3 last_nrm;
    float last_radius;        // mesh units
    vec3 anchor_loc, anchor_nrm; // anchored stroke: the first point
    float pressure;
    bool line_ok;             // line stroke: the start is on the mesh
    // the cursor (mesh space hit under the mouse), refreshed when the mouse, the view or the surface changes
    bool hover_hit;
    vec3 hover_loc, hover_nrm;
    float hover_radius;       // mesh units
    float hover_x, hover_y;
    uint64_t hover_key;       // the view (matrices, viewport) and the session's serial it was picked with
    // gestures (pixels)
    float (*pts)[2];
    int npts, pts_cap;
    // modals: the value at the start and the mouse there
    float modal_x, modal_y, modal_start, modal_cx, modal_cy;
    float filter_strength;
    SculptExpand expand;
    bool expand_on;
    bool filter_drag;          // the Mesh Filter tool runs while the button is down (from a menu: until a click)
    bool open_mask_menu, open_fset_menu, open_filter_menu; // the keys open the menus (ui_sculpt.c)
    // timings (status bar and the brush panel)
    double dab_ms, stroke_ms, enter_ms;
    int stroke_dabs;
} SculptApp;

SculptApp* app_sculpt(struct App* app);                  // created on first use (NULL without memory)
SculptSession* app_sculpt_session(struct App* app);      // the session in Sculpt Mode, NULL outside
SculptSettings* app_sculpt_settings(struct App* app);
void app_sculpt_enter(struct App* app);                  // app_set_mode: the active mesh starts a session
void app_sculpt_exit(struct App* app);                   // the mesh follows the session, which goes
// The stroke, gesture or modal running: it owns the mouse (input.c calls update every frame)
bool app_sculpt_busy(struct App* app);
// A stroke, Mesh Filter or Expand is changing the surface (the mesh gets it when the phase ends).
bool app_sculpt_reshaping(struct App* app);
void app_sculpt_update(struct App* app, float mx, float my);
void app_sculpt_press(struct App* app, float mx, float my);   // left button down in the viewport
void app_sculpt_hover(struct App* app, float mx, float my);   // the cursor's hit (mouse moved)
void app_sculpt_keys(struct App* app, float mx, float my);    // the Sculpt Mode keymap (KMC_SCULPT)
// Undo: the restored mesh's changed position blocks (NULL: everything) and what changed (MESH_SNAP_*)
int app_sculpt_mesh_index(struct App* app);              // the session's mesh slot, -1
void app_sculpt_after_undo(struct App* app, int bits, const uint8_t* co_chunks, uint32_t chunk_verts);

// Operations (menus, toolbar, keys): one undo step each
void app_sculpt_set_tool(struct App* app, int type);       // a brush
void app_sculpt_set_gesture(struct App* app, int gesture);
void app_sculpt_set_filter_tool(struct App* app, int filter);
void app_sculpt_mask_op(struct App* app, int op);          // SculptMaskOp
void app_sculpt_fset_create(struct App* app, int mode);    // SculptFsetCreate
void app_sculpt_fset_op(struct App* app, int op);          // 0 init all, 1 randomize colors, 2 grow, 3 shrink (under the mouse)
void app_sculpt_hide_op(struct App* app, int op, bool under_mouse); // SculptHideOp
void app_sculpt_expand_begin(struct App* app, int target, float mx, float my); // SculptExpandTarget
void app_sculpt_filter_begin(struct App* app, int type, float mx, float my);
void app_sculpt_dyntopo_toggle(struct App* app);
void app_sculpt_detail_flood(struct App* app);
void app_sculpt_remesh(struct App* app);                   // Voxel Remesh (a blocking task with progress)
void app_sculpt_multires(struct App* app, int op);         // 0 subdivide, 1 simple, 2 linear, 3 level up, 4 level down,
                                                           // 5 rebuild, 6 apply base, 7 delete higher, 8 delete lower, 9 apply
void app_sculpt_symmetrize_toggle(struct App* app, int axis);
// I30: the sculpt layers of the mesh in Sculpt Mode (sculpt_layers.h). op: SculptLayerOp; value: the weight (SLOP_WEIGHT)
// or 1/0 (SLOP_ENABLE, SLOP_ACTIVE: recording); done: the end of a drag (one undo step for it). False when it can't.
typedef enum SculptLayerOp { SLOP_ADD = 0, SLOP_REMOVE, SLOP_BAKE, SLOP_ACTIVE, SLOP_WEIGHT, SLOP_ENABLE } SculptLayerOp;
bool app_sculpt_layer_op(struct App* app, int op, int layer, float value, bool done);
// I31 Selection Sets: op 0 save the visible faces as `name`, 1 show only the set, 2 mask outside it, 3 delete it.
bool app_sculpt_selset_op(struct App* app, int op, const char* name);
const char* app_sculpt_tool_label(struct App* app);        // the active tool's name (msgid)

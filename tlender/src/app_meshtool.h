// The Edit Mode tools of a mesh, as Blender 5.x's toolbar (space_toolsystem_toolbar.py, EDIT_MESH): the tool stays
// active and shows its gizmo where Blender has one (VIEW3D_GGT_xform_extrude, tool_generic_handle_normal / _free,
// MESH_GGT_spin, xform_shear, the edge ring and element preselection); dragging the gizmo runs the operator with a
// live preview and releasing the button confirms (Adjust Last Operation still applies). Clicking or dragging away
// from the gizmo selects, as Blender's fallback tool; tools without a gizmo (Knife, Bisect, To Sphere, Offset Edge
// Loop Cut, Extrude to Cursor) work by clicking or dragging anywhere. The operators are mesh_ops*.c and app_hs.c; the
// toolbar and the gizmos are drawn by ui_meshtool.c. Shown in Edit Mode of every workspace.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"
#include "xform.h"

struct App;

typedef enum MeshTool {
    MTOOL_NONE = 0, // the generic tools (App.tool: select, move, rotate, scale, transform)
    MTOOL_EXTRUDE, MTOOL_EXTRUDE_NORMALS, MTOOL_EXTRUDE_INDIV, MTOOL_EXTRUDE_CURSOR,
    MTOOL_INSET, MTOOL_BEVEL,
    MTOOL_LOOPCUT, MTOOL_OFFSET_LOOP,
    MTOOL_KNIFE, MTOOL_BISECT,
    MTOOL_POLYBUILD, MTOOL_SPIN,
    MTOOL_SMOOTH, MTOOL_RANDOMIZE,
    MTOOL_EDGE_SLIDE, MTOOL_VERT_SLIDE,
    MTOOL_SHRINK, MTOOL_PUSH_PULL,
    MTOOL_SHEAR, MTOOL_TO_SPHERE,
    MTOOL_RIP_REGION, MTOOL_RIP_EDGE,
    // the cut and topology tools of the market (MR-C, app_mrcut.c)
    MTOOL_MULTICUT, MTOOL_CONNECT, MTOOL_SMART_EXTRUDE, MTOOL_CLOSE_HOLE, MTOOL_STITCH, MTOOL_TARGET_WELD,
    // MR-D: Press Pull (the action follows the selection), the width of a bevel already made, the linear falloff
    // (drag its start and end), Twist and Taper (rotate / scale with the linear falloff)
    MTOOL_PRESS_PULL, MTOOL_REBEVEL, MTOOL_FALLOFF_LINEAR, MTOOL_TWIST, MTOOL_TAPER,
    MTOOL_COUNT
} MeshTool;

typedef enum MeshToolGizmo {
    MTG_NONE = 0,      // drag or click anywhere
    MTG_HANDLE_NORMAL, // a small circle out along the selection's normal, with a line from its center
    MTG_HANDLE_FREE,   // a ring around the selection's center
    MTG_EXTRUDE,       // "+" buttons along the normal (or the X / Y / Z axes)
    MTG_SPIN,          // a dial around the 3D cursor with "+" buttons at its gap
    MTG_SHEAR,         // four bars around the selection (two shear directions)
    MTG_EDGERING,      // Loop Cut: the ring under the mouse
    MTG_ELEMENT,       // Poly Build: the element under the mouse
} MeshToolGizmo;

#define MTOOL_GROUP_JOIN 12  // MR-C: close, stitch and weld (reference group; the bar is edit_toolbar.c)

typedef struct MeshToolInfo {
    int icon;          // IconId
    const char* label; // msgid
    const char* tip;   // msgid
    int group;         // its slot in Blender 5.1's toolbar (reference; Tlender's bar is edit_toolbar.c)
    int gizmo;         // MeshToolGizmo
} MeshToolInfo;
const MeshToolInfo* mesh_tool_info(int tool);

// Gizmo parts (screen pixels, recomputed each frame by app_mtool_layout).
enum {
    MTP_NONE = -1,
    MTP_HANDLE = 0,       // the normal / free handle
    MTP_PLUS = 1,         // + 0..2: extrude along the orientation's X / Y / Z, + 3: along the normal
    MTP_SPIN = 5,         // + axis * 2 + side: the spin buttons
    MTP_SHEAR = 11,       // + 0..3: right, top, left, bottom bars
    MTP_COUNT = 15
};

typedef struct MeshToolLayout {
    int kind;                    // MeshToolGizmo
    float cx, cy;                // the selection's pivot on screen (Spin: the 3D cursor)
    vec3 center;                 // world
    bool on[MTP_COUNT];
    float x[MTP_COUNT], y[MTP_COUNT], r[MTP_COUNT];
    uint32_t col[MTP_COUNT];     // ImU32
    float bar_dx[4], bar_dy[4];  // shear bars: their long direction on screen (unit)
    // Spin dial: per axis, its world axis and the ring's two in-plane directions (radius spin_r world units)
    vec3 spin_axis[3], spin_u[3], spin_v[3];
    float spin_r;
    int hot;                     // the part under the mouse
} MeshToolLayout;

typedef struct MeshToolState {
    int slot_pick[32];              // the entry each toolbar slot shows (edit_toolbar.h): its last pick + 1, 0: its first
    // tool settings (the session's, as Blender's tool properties)
    int extrude_axis;               // 0: the normal, 1: X / Y / Z of the scene orientation
    int spin_steps, spin_axes;      // steps; axes shown (bits: X, Y, Z; Blender: Z)
    int smooth_repeat;
    float rand_uniform, rand_normal;
    int rand_seed;
    bool offset_cap;                // Offset Edge Loop Cut: cut around open loops' ends too
    bool polybuild_quads;           // Poly Build: an edge of a triangle is split (making a quad)
    // Poly Build preselection
    int pb_kind;
    uint32_t pb_idx;
    float pb_mx, pb_my;
    // Bisect: the line being drawn
    bool bisect_drag;
    float bx0, by0, bx1, by1;
    MeshToolLayout lay;
    // MR-D: the falloff of the Edit Mode transform (FALLOFF_NONE: off; O toggles the radial one, Blender's proportional
    // editing; the linear one is drawn with its tool), the linear one being drawn, the effective one of this frame
    // (Twist / Taper use the linear one while they are the tool)
    XformFalloff falloff;
    bool fo_drag;
    float fo_x0, fo_y0, fo_x1, fo_y1;
    XformFalloff fo_eff;
    // MR-D: the click action center (PIVOT_CLICK; Ctrl+Shift+click on the mesh): point and axes (world)
    bool click_ok;
    int click_object;
    vec3 click_co, click_axes[3];
} MeshToolState;

struct MeshToolState* app_mts(struct App* app); // created on first use
void app_mts_free(struct App* app);
bool app_mesh_tool_active(struct App* app);     // a mesh tool in a mesh's Edit Mode
void app_mesh_tool_set(struct App* app, int tool);
// The gizmo of the active tool for this frame (false: none, e.g. nothing selected).
bool app_mtool_layout(struct App* app, MeshToolLayout* lay, float mx, float my);
// Input of the 3D view while nothing modal runs (input.c): hover preselection, the bisect line, a press on a gizmo or
// for a press tool. True: the press (or the frame) is taken.
bool app_mtool_input(struct App* app, float mx, float my, bool hover, bool pressed);
// A left drag that no gizmo took (input.c, past the drag threshold from x0, y0): the drag tools. True: taken.
bool app_mtool_drag(struct App* app, float x0, float y0);
// Extrude to Cursor (the tool, Ctrl+right click): the selection extruded with its center to the mouse; nothing
// selected: a new vertex there.
void app_mtool_extrude_to_cursor(struct App* app, float mx, float my);
// Rip Edge (Extend Vertices, Alt+D): the selected vertices extended along the edge nearest the mouse, then moved.
void app_mtool_rip_edge(struct App* app, float mx, float my, bool release_confirm);

// MR-D. The falloff the Edit Mode transform uses now (NULL: none) and the click action center (false: none).
const XformFalloff* app_mtool_falloff(struct App* app);
bool app_mtool_click_center(struct App* app, vec3* co, vec3 axes[3]);
// O: the radial falloff on / off. During a transform: the wheel (or Page Up / Down) changes its radius (true: taken).
void app_mtool_toggle_falloff(struct App* app);
bool app_mtool_falloff_wheel(struct App* app, float wheel);
// The linear falloff over the selection: from one end of its longest side to the other.
bool app_mtool_falloff_fit(struct App* app);
// Twist (rotate about the linear falloff's axis) and Taper (scale across it) with the linear falloff, from the mouse.
bool app_mtool_deform_begin(struct App* app, bool twist, bool release_confirm);
// Ctrl+Shift+click with the Click pivot: the point under the mouse becomes the action center (true: taken).
bool app_mtool_click_input(struct App* app, float mx, float my);

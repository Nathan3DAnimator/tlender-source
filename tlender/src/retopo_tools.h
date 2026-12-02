// The Retopology workspace's interactive tools without the UI (retopo_tools.c): the tool state and what one frame of
// mouse input does with it (Draw, Strips, Contours, Strokes, Tweak, Relax, Guides), on the edited mesh and the target
// surface through a View3D. app_retopo.c feeds it ImGui's input and pushes the undo steps it asks for; the tests feed
// it synthetic strokes (tests/test_retopo_tools.c), so both run the same code.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "autoretopo.h"
#include "retopo.h"
#include "view3d.h"

typedef enum RetopoTool {
    RT_TOOL_NONE = 0, RT_TOOL_DRAW, RT_TOOL_STRIPS, RT_TOOL_CONTOURS, RT_TOOL_STROKES, RT_TOOL_TWEAK, RT_TOOL_RELAX,
    RT_TOOL_GUIDES, RT_TOOL_COUNT
} RetopoTool;

typedef struct RetopoJob RetopoJob;

typedef struct RetopoState {
    int tool;                    // RetopoTool
    // the target's surface (world), rebuilt when it changes
    RetopoSurface surf;
    int surf_object;
    // tool settings (pixels on screen, as Blender's brushes; the world size follows the zoom)
    float brush_px, strength, strip_px, stroke_px, weld_px;
    int contour_count;
    // hover of the Draw tool (indices of the edited mesh as it was when measured: hover_mesh / hover_stamp)
    bool hover_ok;               // the mouse is over the target
    vec3 hover_point, hover_normal; // world
    uint32_t hover_vert, hover_edge; // of the edited mesh, UINT32_MAX none
    bool extend_ok;              // the quad that extending hover_edge would make
    vec3 extend[4];              // world: edge a, edge b, new b, new a
    uint32_t fill[4];            // Shift: the vertices a click fills
    int fill_n;
    const Mesh* hover_mesh;      // the mesh the hover indices are of, and its geometry then (retopo_mesh_stamp)
    uint64_t hover_stamp;
    // a press in progress
    bool pressed, dragged, shift_press, ctrl_press;
    float press_x, press_y, last_x, last_y;
    uint32_t drag_vert;
    const Mesh* press_mesh;      // the mesh the press started on (NULL for Guides without a mesh) and its stamp,
    uint64_t press_stamp;        // kept up to date by the press itself: anything else changing it cancels the press
    vec3* stroke;                // world points under the mouse (strokes, strips, guides)
    float (*stroke_px_pts)[2];
    int stroke_n, stroke_cap;
    bool moved_geometry;         // a brush changed the mesh during this press (one undo step on release)
    // the automatic retopology running, and the report of the last one
    RetopoJob* job;
    bool have_report;
    RetopoQuality report;
    AutoRetopoStats report_stats;
    char report_name[64];
    // the selection the automatic target follows (app_retopo.c)
    int seen_active;
    uint64_t seen_selection;
    int seen_mode;
} RetopoState;

void retopo_state_init(RetopoState* r);   // the defaults (sizes in pixels, nothing pressed)
void retopo_state_free(RetopoState* r);   // the stroke and the surface
// Drops the hover and any press (a mesh change, a tool change, leaving the workspace).
void retopo_state_reset_press(RetopoState* r);
// What a mesh's geometry is now (vertex / face / edge / loose counts, topology stamp, revision): indices taken from it
// stay valid while this does not change.
uint64_t retopo_mesh_stamp(const Mesh* m);

// What the tools see in one frame.
typedef struct RetopoEnv {
    const View3D* view;
    float ui_scale;
    Mesh* m;                     // the edited retopo mesh (Edit Mode of a mesh that isn't the target), NULL none
    mat4 obj;                    // its world matrix
    const RetopoSurface* surf;   // what the tools draw on (world), NULL none (no target)
    bool project;                // new and moved vertices snap to the surface (Scene.retopo.project)
    bool mirror_x;               // Scene.retopo.mirror_x
} RetopoEnv;

// The mouse and keys of the frame (app: ImGui; tests: synthetic).
typedef struct RetopoInput {
    float mx, my;
    bool hover;                  // over the view (not over a panel)
    bool keys_ok;                // keys go to the view
    bool clicked;                // left button pressed this frame
    bool down;                   // left button held
    bool shift, ctrl;
    bool nav;                    // the press navigates (Alt + left with the 3-button emulation)
    bool escape;                 // Esc pressed this frame
    float wheel;
} RetopoInput;

typedef enum RetopoMsg {
    RT_MSG_NONE = 0, RT_MSG_CONTOUR_COUNT, RT_MSG_CONTOUR_LINKED, RT_MSG_CONTOUR_RING, RT_MSG_CONTOUR_MISS,
    RT_MSG_GUIDE, RT_MSG_PRESS_CANCELLED
} RetopoMsg;

typedef struct RetopoEvent {
    const char* undo;            // msgid of the undo step the press made (the app pushes it), NULL none
    int msg;                     // RetopoMsg for the status bar
    int msg_n;
    bool guide;                  // a guide was drawn: r->stroke[0 .. r->stroke_n) (world), until the next press
    bool left_tool;              // Esc left the tool
} RetopoEvent;

// One frame of the tool: hover, press, drag, release. True when the frame's mouse is taken.
bool retopo_tool_input(RetopoState* r, const RetopoEnv* e, const RetopoInput* in, RetopoEvent* ev);
// The context of the core operators (retopo.h) for the env's mesh: surface only when projecting, mirror distance from
// the view. False without a mesh.
bool retopo_env_ctx(const RetopoEnv* e, RetopoCtx* c);
// Recomputes the Draw tool's hover (the vertex, the border edge to extend, the Shift fill) at the mouse.
void retopo_tool_hover(RetopoState* r, const RetopoEnv* e, float mx, float my, bool shift);
// The hover indices are of this mesh as it is now (the previews may use them).
bool retopo_hover_valid(const RetopoState* r, const Mesh* m);
// World units per screen pixel at a point of the view.
float retopo_view_world_per_px(const View3D* v, vec3 p);

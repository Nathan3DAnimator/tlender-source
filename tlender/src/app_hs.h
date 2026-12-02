// Hard surface modeling in the app (app_hs.c): the mesh operators of mesh_ops.h run on the region around the selection
// (mesh_local.h) with Blender's Adjust Last Operation (the last operator's settings stay editable, redone from the
// region it kept), the modal tools with a live preview (Bevel, Inset, Loop Cut and Slide, Knife, Edge / Vertex Slide,
// Crease, Bevel Weight, Shrink/Fatten), snapping during G/R/S and the session's tool settings. The UI is ui_hs.c.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "mesh_local.h"
#include "mesh_ops.h"
#include "mesh_topo.h"
#include "numinput.h"
#include "snap.h"

struct App;

typedef enum HsOp {
    HSOP_NONE = 0,
    HSOP_BEVEL, HSOP_INSET, HSOP_LOOPCUT, HSOP_RING_CONNECT, HSOP_BRIDGE, HSOP_FILL, HSOP_GRID_FILL,
    HSOP_DISSOLVE_VERTS, HSOP_DISSOLVE_EDGES, HSOP_DISSOLVE_FACES, HSOP_DISSOLVE_LIMITED,
    HSOP_CONNECT, HSOP_SPLIT, HSOP_DUPLICATE, HSOP_EXTRUDE_NORMALS, HSOP_EXTRUDE_INDIV, HSOP_SHRINK_FATTEN,
    HSOP_SPIN, HSOP_POKE, HSOP_TRIANGULATE, HSOP_TRIS_TO_QUADS, HSOP_SUBDIVIDE,
    HSOP_CREASE, HSOP_BWEIGHT, HSOP_LT_CIRCLE, HSOP_LT_RELAX, HSOP_LT_SPACE, HSOP_LT_FLATTEN, HSOP_EDGE_FLOW,
    HSOP_EDGE_SLIDE, HSOP_VERT_SLIDE, HSOP_KNIFE, HSOP_BISECT, HSOP_NORMALS, HSOP_FLIP, HSOP_RIP,
    // the Edit Mode toolbar (app_meshtool.c); the last five move the selected vertices (mesh_vert_xform)
    HSOP_OFFSET_LOOP, HSOP_SMOOTH, HSOP_RANDOMIZE, HSOP_PUSH_PULL, HSOP_TO_SPHERE, HSOP_SHEAR,
    // the cut and topology tools (MR-C, app_mrcut.c)
    HSOP_MULTICUT, HSOP_INSERT_LOOP, HSOP_CLOSE_HOLE, HSOP_STITCH, HSOP_MT_CONNECT, HSOP_SMART_EXTRUDE,
    // chamfers (MR-D, mesh_ops_unbevel.c): Unbevel, and Rebevel (chamfer <-> fillet, the width) with p.bevel
    HSOP_UNBEVEL, HSOP_REBEVEL,
    HSOP_COUNT
} HsOp;

// Loop Cut on the region: the edge by its ends' positions (the region has its own vertex numbers).
typedef struct HsLoopCut {
    LoopCutParams lp;
    vec3 a, b;
} HsLoopCut;

typedef struct HsCall {
    int op; // HsOp
    union {
        BevelParams bevel;
        InsetParams inset;
        HsLoopCut loopcut;
        BridgeParams bridge;
        GridFillParams grid;
        SpinParams spin;
        BisectParams bisect;
        SlideParams slide;
        struct { int cuts; float smooth; } subdiv;
        struct { float value; bool even; } shrink;
        struct { float value; bool relative; } edge;      // crease, bevel weight
        struct { float face, shape; } tq;                 // tris to quads (radians)
        struct { float angle; bool boundaries; } limited; // limited dissolve
        struct { bool use_verts; } dissolve;
        struct { float influence, radius; bool regular, flatten; int iterations; } lt;
        struct { float tension; int iterations; } flow;
        struct { int cuts; } ring;
        struct { float offset; } poke;
        struct { vec3 target; float factor; } vslide;      // vertex slide: the target vertex's position
        struct { KnifePoint* pts; int count; bool closed, through; vec3 view; } knife;
        struct { vec3 side, view; } rip;
        struct { bool inside; } normals;
        struct { float factor; bool cap; } offset;        // offset edge loop cut
        VertXformParams vxf;                              // smooth, randomize, push/pull, to sphere, shear
        // MR-C: edges found again by their ends' positions (the region has its own numbering)
        struct { KnifePoint* pts; int count; vec3 view; } multicut;
        struct { vec3 a, b; float t; } iloop;              // insert loop: edge a-b, t measured from a
        struct { vec3 a, b; int fill; } hole;              // close hole: a border edge, HoleFill
        struct { vec3 a0, a1, b0, b1; int mode; } stitch;  // stitch: the two border edges, StitchMode
        struct { ConnectParams cp; vec3 a, b; bool has_active; } connect; // the active edge by its ends' positions
        struct { SmartExtrudeParams sx; bool wide; } smart; // wide: the region is the whole pieces it may cross
    } p;
} HsCall;

uint32_t hs_exec(Mesh* m, const void* call); // a MeshOpFn running the HsCall
const char* hs_op_label(int op);             // msgid

typedef enum HsModal {
    HSM_NONE = 0, HSM_BEVEL, HSM_INSET, HSM_LOOPCUT, HSM_LOOPSLIDE, HSM_KNIFE, HSM_EDGE_SLIDE, HSM_VERT_SLIDE,
    HSM_CREASE, HSM_BWEIGHT, HSM_SHRINK,
    HSM_VXF, HSM_OFFSET_LOOP, HSM_SPIN, // the Edit Mode toolbar tools (value or angle from the mouse)
    HSM_EXT,                            // MR-C's Connect / Smart Extrude: the input is app_mrcut_modal's (app_mrcut.c)
    HSM_REBEVEL,    // MR-D: the width of a bevel already made (mouse), its segments (wheel), profile (P), Quad (Q)
    HSM_PRESS_PULL  // MR-D: faces pushed / pulled along their normals (the faces case of Press Pull)
} HsModal;

// What Press Pull does with the selection (Fusion / Plasticity: one tool, the action follows the selection).
typedef enum PressPullKind { PP_NONE = 0, PP_FACES, PP_EDGES, PP_VERTS } PressPullKind;

typedef struct HsState {
    // Adjust Last Operation: the last operator, its settings and the region it changed
    bool last_valid;
    HsCall last;
    MeshLocal last_region;
    unsigned last_serial;   // app->edit_serial right after it (anything else invalidates it)
    int last_object;
    bool redo_open;         // the panel is expanded
    bool redo_edited;       // a widget changed it since the last undo step amend
    // The modal tool in progress and its live preview
    int modal;              // HsModal
    HsCall call;
    MeshLocal region;
    bool region_on;
    float start_mx, start_my, start_dist;
    vec3 center;            // world: what the mouse distance is measured from
    float unit_px;          // world units per pixel at the center
    float start_value;
    bool profile_drag;      // bevel: the mouse sets the profile (P)
    float last_mx, last_my;
    bool release_confirm;   // started by a toolbar handle drag: releasing the button confirms (Blender's tools)
    float spin_angle0;      // HSM_SPIN: the mouse angle on screen at the start, and the angle so far
    float spin_acc;
    float rail_px;          // HSM_OFFSET_LOOP: a rail edge's length on screen (the mouse distance for factor 1)
    NumInput num;           // the main value typed during the modal (digits, '.', '-', Backspace): the mouse waits
    int num_modal;          // the modal num was reset for
    float rebevel_w0;       // HSM_REBEVEL: the bevel's measured width and segments at the start
    int rebevel_seg0;
    float pp_dx, pp_dy, pp_px; // HSM_PRESS_PULL: the normal's direction on screen and pixels per meter along it
    bool curv_drag;         // bevel: the mouse sets the curvature (K)
    // Session tool settings (Blender keeps the operators' last settings)
    BevelParams bevel;
    InsetParams inset;
    int loopcut_cuts;
    // Topology and ray BVH of the edited mesh, kept while it doesn't change (Loop Cut / Knife hover, ring walks)
    MeshTopo topo;
    uint32_t topo_rev;
    const Mesh* topo_mesh;
    MeshBvh bvh;
    // Loop Cut hover: the edge under the mouse and its ring (the preview)
    uint32_t hover_edge;
    uint32_t* ring;
    uint32_t ring_count, ring_cap;
    // Knife: the points clicked and the one under the mouse
    KnifePoint* kpts;
    int kcount, kcap;
    KnifePoint khover;
    bool khover_ok, kthrough, kangle, kmid;
    // Slide: the direction on screen the mouse slides along
    float slide_dx, slide_dy;
    // Vertex Slide: where the vertex is on screen and its neighbors (positions: the modal works on a region cut out of the
    // mesh, with other indices); the edge it slides on follows the mouse's direction
    float vslide_sx, vslide_sy;
    vec3 vslide_nb[32];
    int vslide_nn;
    // Snapping during G/R/S
    SnapGrid grid;
    bool grid_on;
    MeshBvh* obj_bvh;       // per scene object slot (Object Mode face snapping), built on demand
    uint32_t* obj_bvh_rev;
    int obj_bvh_cap;
    bool* skip;             // Edit Mode: the moving vertices
    SnapHit snap_hit;       // the target shown
    bool snap_shown;
    // Multi-object Edit Mode: the other objects' regions of the modal preview (x*) and of the last operator (xl*); each
    // object's call is the active one's with its object-space positions moved to the object (hs_call_for)
    MeshLocal* xregion;
    int* xregion_obj;
    int xregion_count, xregion_cap;
    MeshLocal* xlast;
    int* xlast_obj;
    int xlast_count, xlast_cap;
} HsState;

HsState* app_hs(struct App* app); // created on first use
void app_hs_free(struct App* app);

// Runs an operator on the edited mesh's selection, one undo step, kept for Adjust Last Operation.
uint32_t app_hs_run(struct App* app, const HsCall* call);
// Adjust Last Operation: redo the last operator with changed settings (amend: also replace its undo step).
bool app_hs_redo(struct App* app, bool amend);
bool app_hs_last_valid(struct App* app);
// The modal tools (each owns the mouse and keyboard until confirmed or cancelled).
void app_hs_modal_begin(struct App* app, int modal);
bool app_hs_modal_active(struct App* app);
// The running modal's values in a few words for the HUD beside the mouse ("0.0520 m  3 seg."; the typed text when a
// value is being typed). False without a modal.
bool app_hs_hud(struct App* app, char* out, size_t cap);
// Input hook (input.c): modal tools, G G (edge / vertex slide), the hard surface shortcuts. True: the frame's input
// is taken.
bool app_hs_input(struct App* app, float mx, float my, bool hover, bool keys_ok);
// Snapping during a transform (app_transform_update): the increment switch, and the element snap applied to the
// modal's translation. Returns whether the transform's own increment snapping applies.
bool app_hs_snap_increment(struct App* app, bool ctrl);
void app_hs_snap_transform(struct App* app, float mx, float my, bool ctrl);
void app_hs_transform_end(struct App* app);
// Align Rotation to Target: objects moved onto a face turn their Z to its normal (after the move is applied).
void app_hs_snap_align(struct App* app);
// Separate (P): the selected faces / the material slots / the loose parts into new objects.
void app_hs_separate(struct App* app, int mode);
// Shortcuts of plain operators (and the menus): fill F, connect J, split Y, duplicate Shift+D...
void app_hs_simple(struct App* app, int op);
void app_hs_recalc_normals(struct App* app, bool inside); // Recalculate Outside / Inside (Shift+N, Shift+Ctrl+N)
// Rip (V): the faces on the mouse's side get new vertices, which then move (a grab).
void app_hs_rip(struct App* app, float mx, float my);
// MR-D. Press Pull: what it does with the selection (PressPullKind) and its label (msgid); begin: faces move along their
// normals (extruded), edges get a fillet (Bevel), vertices a vertex bevel, each with its live preview.
int app_hs_press_pull_kind(struct App* app);
const char* app_hs_press_pull_label(int kind);
bool app_hs_press_pull(struct App* app, bool release_confirm);
// Unbevel (back to the sharp edge), Chamfer <-> Fillet (a chamfer becomes a fillet of the session's segments, or 3; a
// fillet a chamfer) and the width of a bevel already made (HSM_REBEVEL: drag).
void app_hs_unbevel(struct App* app);
void app_hs_chamfer_fillet(struct App* app);
bool app_hs_rebevel_begin(struct App* app, bool release_confirm);

// The Edit Mode toolbar (app_meshtool.c) drives these:
// a value / angle modal with its call prepared (HSM_VXF, HSM_OFFSET_LOOP, HSM_SPIN); release_confirm: the button's
// release confirms, as Blender's tool gizmos.
bool app_hs_modal_begin_with(struct App* app, int modal, const HsCall* call, bool release_confirm);
// Edge Slide, or Vertex Slide with one vertex selected (vertex: only that); G G uses it.
bool app_hs_slide_begin(struct App* app, float mx, float my, bool vertex);
// Loop Cut tool: the ring under the mouse kept in hover_edge / ring (the preview), cleared by app_hs_hover_clear.
void app_hs_loopcut_hover(struct App* app, float mx, float my);
void app_hs_hover_clear(struct App* app);
// Loop Cut (HSM_LOOPCUT) or Knife (HSM_KNIFE) started by a press that the modal also handles. False: nothing there.
bool app_hs_tool_press(struct App* app, int modal, float mx, float my, bool release_confirm);
// The element of the edited mesh under the mouse (PolyBuildKind; *idx its index), for Poly Build.
int app_hs_pick_element(struct App* app, float mx, float my, uint32_t* idx);

// MR-C's tools (app_mrcut.c): the edited mesh's cached topology and ray BVH (NULL: none), the live preview of the
// running modal (after its call changed) and its end (confirm: kept as one undo step, Adjust Last Operation).
const MeshTopo* app_hs_topo(struct App* app);
const MeshBvh* app_hs_bvh(struct App* app);
void app_hs_modal_preview(struct App* app);
void app_hs_modal_finish(struct App* app, bool confirm);
// The input of HSM_EXT (app_mrcut.c).
void app_mrcut_modal(struct App* app, float mx, float my);

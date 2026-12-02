// Grease Pencil Draw Mode (MODE_PAINT_GPENCIL, Blender's Draw Mode; plan F7, notas-dev/grease-pencil.md): the Draw tool
// (a pencil with pressure), the Erase tool (and Ctrl held while drawing, as Blender) and their settings. The same input
// path serves the mouse, a pen (platform_pen_pressure) and a finger on Tlender Mobile (one finger draws, two navigate:
// platform_touch_peek; Ctrl from the touch bar erases).
//
// Two halves:
// - pure functions (gpencil_draw.c, no App, no ImGui): projecting the pointer to the drawing plane, the pixel radius
//   to object units, the stroke's sampling, committing it, the eraser and the picking. The tests call them directly.
// - the app's session (app_gpencil.c): GpDrawApp, created on first use, owned by App, freed at shutdown.
//
// Thread: main thread only. The stroke being drawn (GpLiveStroke) is not in the scene: the viewport draws it from a
// per-frame ring (gpencil_gpu.h: gp_view_prepare copies it every frame), and it enters the drawing on release.
// Undo: one step per stroke (on release, after gp_stroke_commit) and per erase drag (on release, only when something was
// erased). undo_apply calls app_gpencil_cancel first.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "gpencil.h"
#include "gpencil_stroke.h"
#include "math3d.h"

struct App;
struct Scene;
struct View3D;
struct GpShape;

typedef enum GpTool {
    GP_TOOL_DRAW = 0, GP_TOOL_ERASE,
    GP_TOOL_FILL, // slice F1 (gpencil_fill.h)
    GP_TOOL_BOX, GP_TOOL_CIRCLE, GP_TOOL_LINE, // slice S1 (gpencil_shape.h)
    GP_TOOL_POLYLINE, GP_TOOL_ARC, GP_TOOL_CURVE, // slice S2
    GP_TOOL_INTERPOLATE, // slice I1 (gpencil_interp.h): drag over the view to make the in-between
    GP_TOOL_COUNT
} GpTool;
// Onda 4: the slice that wires each tool appends it here, IN THIS ORDER (the values are saved in "gptool": never
// reorder), together with every GP_TOOL_COUNT-sized table (ui_touchbar.c labels / tips, ui_gpencil.c's toolbar):
//   GP_TOOL_FILL (slice F1), GP_TOOL_BOX, GP_TOOL_CIRCLE, GP_TOOL_LINE (S1), GP_TOOL_POLYLINE, GP_TOOL_ARC,
//   GP_TOOL_CURVE (S2), GP_TOOL_INTERPOLATE (I1).
// Toolbar order (Blender 4.5's PAINT_GREASE_PENCIL): Draw, Erase, Fill, [Box, Circle, Line, Polyline, Arc, Curve] (one
// group button), then Interpolate. No single-letter tool key in Blender's Draw Mode (the toolbar / Shift+Space).
// The reader (fileio.c) already turns an unknown tool into GP_TOOL_DRAW: a file from a later slice opens in an
// earlier build with the pencil.
// Blender's Stroke Placement (Origin: the plane through the object's origin; Cursor: through the 3D cursor). Surface and
// Stroke placement are out of the core.
typedef enum GpPlacement { GP_PLACE_ORIGIN = 0, GP_PLACE_CURSOR, GP_PLACE_COUNT } GpPlacement;
// Blender's Drawing Plane, same order as its menu: View, Front (X-Z, the default), Side (Y-Z), Top (X-Y), Cursor (the
// cursor's rotation). Axis-aligned planes are the world's.
typedef enum GpPlane { GP_PLANE_VIEW = 0, GP_PLANE_FRONT, GP_PLANE_SIDE, GP_PLANE_TOP, GP_PLANE_CURSOR, GP_PLANE_COUNT } GpPlane;
// Erase tool modes: Point (cuts the strokes at the eraser's circle, splitting them) and Stroke (the touched strokes go
// whole). Blender's Dissolve / Soft are out of the core.
typedef enum GpEraseMode { GP_ERASE_POINT = 0, GP_ERASE_STROKE, GP_ERASE_MODE_COUNT } GpEraseMode;

// Onda 4, slice F1: Blender's Fill brush settings (brush.gpencil_settings of the "Fill" brush; gpencil_fill.h). Names and
// panels read from Blender 4.5.2's space_view3d_toolbar.py / properties_paint_common.py; the DEFAULTS in brackets were
// read in slice P0 from the "Fill" brush of essentials_brushes-gp_draw.blend (4.5.2, --background; they differ from the
// RNA defaults for fill_factor, show_fill_extend and fill_simplify_level: the brush wins). gpencil-padroes locks them
// in F1.
typedef enum GpFillLayers { // Blender's fill_layer_mode ("Layers"), the order of its menu (not its RNA values) [VISIBLE]
    GP_FILL_LAYERS_VISIBLE = 0, GP_FILL_LAYERS_ACTIVE, GP_FILL_LAYERS_ABOVE, GP_FILL_LAYERS_BELOW,
    GP_FILL_LAYERS_ALL_ABOVE, GP_FILL_LAYERS_ALL_BELOW, GP_FILL_LAYERS_COUNT
} GpFillLayers;
typedef enum GpFillExtend { GP_FILL_EXTEND = 0, GP_FILL_RADIUS, GP_FILL_EXTEND_COUNT } GpFillExtend; // fill_extend_mode
typedef struct GpFillSettings {
    float precision;         // fill_factor ("Precision"): the fill grid is the view's size x this (0.05..8) [1]
    int dilate_px;           // dilate ("Dilate/Contract"), grid pixels, -40..40 [1]: grows the area under the lines
    float thickness_px;      // brush size ("Thickness", "Radius of the brush in pixels"): the radius of the new stroke's
                             //   line, UI px (1..500) [5] (how Blender turns it into the stroke's radius is C code)
    float gap_px;            // Gap Closure "Size" in UI px (0..100) [0 = off]. Blender's extend_stroke_factor is NOT in
                             //   pixels (0..10, brush 0 = off; its unit is C code): Tlender keeps pixels of the view, so it
                             //   does not change with the zoom (decision)
    uint8_t gap_mode;        // GpFillExtend, "Mode" [EXTEND]
    bool collide;            // use_collide_strokes ("Strokes Collision", Extend mode only) [false]
    bool show_aids;          // show_fill_extend ("Visual Aids") [false]
    uint8_t layers;          // GpFillLayers ("Layers")
    uint8_t simplify;        // fill_simplify_level ("Simplify", 0..10) [1]
} GpFillSettings;

// The tool settings (Scene.gp_tool, NULL until used; owned by the Scene, freed by scene_clear; saved on the "gptool"
// line, .tlend v106; not undone, like Blender's brushes). POD.
typedef struct GpToolSettings {
    uint8_t tool;            // GpTool
    float radius_px;         // the pencil's radius in UI pixels (Blender's brush size; default in notas-dev, checked with Blender)
    float strength;          // 0..1: the points' opacity (Blender's brush strength)
    bool pressure_radius;    // the pen's pressure scales the radius (true)
    bool pressure_strength;  // ...and the opacity (true: Blender 4.5's Pencil has it on, test gpencil-padroes)
    float erase_radius_px;   // the eraser's radius in UI pixels
    uint8_t erase_mode;      // GpEraseMode (Point)
    uint8_t placement;       // GpPlacement (Origin)
    uint8_t plane;           // GpPlane (Front)
    bool additive;           // Blender's Additive Drawing: a new keyframe made by autokey starts from the shown drawing (false)
    float spacing_px;        // pointer samples closer than this to the last point are dropped (1)
    // Onda 2 (item 2, quality; gpencil_stroke.h). Names are Blender's Pencil brush properties; the defaults in brackets were
    // read from the "Pencil" brush of Blender 4.5.2 LTS (slice B0 of notas-dev/grease-pencil.md) and are locked by
    // gpencil-padroes, like the other defaults. Ranges: Blender's (the file reader and the UI keep to them).
    bool use_stabilizer;     // Stroke > Stabilize Stroke (the 4.5 panel's checkbox: brush.use_smooth_stroke) [false]
    float stabilizer_radius_px; // its Radius (smooth_stroke_radius, UI px, 10..200) [40; the RNA default is 75]
    float stabilizer_factor; // its Factor (smooth_stroke_factor, 0.5..0.99) [0.9]
    float active_smooth;     // Stroke > Active Smoothing (active_smooth_factor, 0..1) [0.35]
    bool use_postprocess;    // Post-Processing (use_settings_postprocess) [true]
    float post_smooth;       // its Smooth (pen_smooth_factor, 0..2) [0]
    uint8_t post_smooth_steps; // its Iterations (pen_smooth_steps, 1..3 here; Blender takes 0..100) [1]
    float simplify_px;       // its Simplify in UI px (Blender 4.5: simplify_pixel_threshold, 0..10) [0.4]
    // Onda 4 (slice F1): the Fill tool's (zero until F1 sets its defaults in gp_tool_settings_default; nothing reads it
    // before). File: 9 more fields at the END of "gptool", after E1's field (erase_active_only, below), in this order: "<precision> <dilate_px>
    // <thickness_px> <gap_px> <gap_mode> <collide> <show_aids> <layers> <simplify>" (%.9g / %d). Same rule as Onda 2: no
    // version bump (v106 unpublished), the reader goes on from the Onda 2 tail's %n, a line without them keeps the
    // defaults, an out-of-range field keeps its default.
    GpFillSettings fill;
    // Onda 4, slice E1: the three eraser tools' "Active Layer" (Blender's use_active_layer_only, OFF in 4.5.2's eraser
    // brushes): off, the eraser (Point, Stroke and Box) takes every editable layer (not locked, not hidden); on, only
    // the active one. File: 1 more field in "gptool" right after the Onda 2 tail ("<erase_active_only>", %d; v106 not
    // published: no version bump; a line without it keeps false); F1's 9 fields go after it.
    bool erase_active_only;
} GpToolSettings;
// File (Onda 2): the "gptool" line of .tlend v106 gains these 8 fields AT ITS END, in the order above
// ("<use_stabilizer> <radius> <factor> <active_smooth> <use_postprocess> <post_smooth> <steps> <simplify_px>", %d / %.9g).
// No version bump: v106 was never published (no released Tlender writes "gptool"), and the reader stays additive: it
// parses the 11 fields as now, then the 8 from where they ended (%n); a line with only the 11 (files saved by this
// branch before Onda 2) keeps the defaults; out-of-range values keep the default of that field.
void gp_tool_settings_default(GpToolSettings* t);
GpToolSettings* scene_gp_tool(struct Scene* s); // made on first use with the defaults; NULL without memory

// --- Pure functions --------------------------------------------------------------------------------------------------
// The drawing plane's normal in world space (placement picks the point it goes through, plane the normal).
vec3 gp_plane_normal(const struct View3D* v, const struct Scene* s, const GpToolSettings* t);
// The pointer (UI pixels in the view) on the drawing plane, in WORLD space: the plane chosen by placement and plane
// (origin: the object's world origin, or the 3D cursor; normal: the view's, a world axis, or the cursor's Z). False when
// the ray is parallel to the plane or the hit is behind the eye (the sample is dropped).
bool gp_pointer_to_world(const struct View3D* v, const struct Scene* s, const struct Object* o, const GpToolSettings* t,
                         float mx, float my, vec3* out);
// A radius of r_px UI pixels at world point p in object units (view3d_pixel_size over the object's mean scale).
float gp_radius_px_to_object(const struct View3D* v, const struct Object* o, vec3 p, float r_px);

// The stroke being drawn: the points in OBJECT space, already with radius and opacity (pressure applied). Owned by
// GpDrawApp (pts malloc'd, grown by gp_live_add; freed by gp_live_free).
typedef struct GpLiveStroke {
    GpPoint* pts;
    int count, cap;
    int object;              // the object drawn on
    int mat;                 // its active material slot when the stroke began
    float last_x, last_y;    // last accepted sample (UI pixels)
    uint64_t serial;         // bumped by every change (the viewport's ring copies on change)
    // Onda 2: the screen samples behind the points (scr[i] made pts[i]; same count, scr_cap >= cap, malloc'd and grown
    // with pts, freed by gp_live_free; gp_live_clear keeps the memory). The filters (gpencil_stroke.h) move scr and the
    // moved points are re-projected from it through the SAME view: the view does not change while a stroke runs (the
    // pointer belongs to it; a gesture cancels it).
    GpInputSample* scr;
    int scr_cap;
    int fixed;               // pts[0 .. fixed - 1] left the active smoothing window: final until the release
    GpStabilizer stab;       // the lazy mouse's state (reset by gp_live_clear)
    bool stabilize;          // this stroke runs the stabilizer (set by the caller after gp_live_clear: the option; Blender
                             //   4.5's Draw Mode has no temporary key for it: Shift there is the Smooth mode, slice B0)
    uint32_t samples_in;     // samples fed since gp_live_clear (tests, the log)
    // Onda 4 (slice S1, shapes): the stroke is closed (Box, Circle). gp_live_clear sets false; gp_stroke_commit passes it
    // to gp_drawing_add_stroke, and the viewport's live copy (renderer_gpencil.c) draws it closed (GPGPU_CYCLIC, other).
    bool cyclic;
} GpLiveStroke;
// Adds a pointer sample (pressure 0..1; < 0 = a mouse: 1). Dropped when closer than spacing_px to the last one or off the
// plane. Returns true when a point was added. False also without memory (the stroke keeps what it had).
// RAW: no stabilizer, no active smoothing (the tests and the old path call it); since Onda 2 it also writes scr.
bool gp_live_add(GpLiveStroke* ls, const struct View3D* v, const struct Scene* s, const GpToolSettings* t, float mx,
                 float my, float pressure);
// Onda 2: n samples of one contact, oldest first (the app: every platform_pointer_take sample, or the one per frame
// sample of the old path), through, in order: the stabilizer (when ls->stabilize; gp_stabilizer_step with the
// settings' radius and factor), the spacing (spacing_px from the last point, as gp_live_add), the projection (gp_live_add's:
// a sample off the plane is dropped), then the active smoothing of the window (gp_active_smooth with t->active_smooth;
// the points it moved re-projected from scr, the ones that left the window counted in ls->fixed). pressure < 0 is a
// mouse (1). Returns the points added; serial bumped when anything changed. Without memory: stops there (the stroke keeps
// what it had), returns what was added. Cost: O(n x GP_ACTIVE_SMOOTH_WINDOW) rays.
int gp_live_feed(GpLiveStroke* ls, const struct View3D* v, const struct Scene* s, const GpToolSettings* t,
                 const GpInputSample* in, int n);
// Onda 2, on release (the app calls it right before gp_stroke_commit; gp_stroke_commit itself does not): with
// t->use_postprocess, gp_smooth_stroke(post_smooth, post_smooth_steps) then gp_simplify(simplify_px, radius_px,
// pressure_radius, pressure_strength) on scr, every point re-projected from its sample after the smooth (radius and
// opacity again from the pressure), pts compacted with scr. Without it (or with < 3 points): unchanged. False only
// without memory for the simplify's scratch (the stroke is then left as it was). Main thread.
bool gp_live_finish(GpLiveStroke* ls, const struct View3D* v, const struct Scene* s, const GpToolSettings* t);
void gp_live_clear(GpLiveStroke* ls);  // count 0, memory kept; fixed 0, stabilizer reset, stabilize false, samples_in 0
void gp_live_free(GpLiveStroke* ls);   // pts and scr
// The live stroke into the object's data at scene_frame (gp_frame_for_drawing, copy on write, gp_drawing_add_stroke).
// autokey: the timeline's Auto Keying. Returns the stroke's index in the drawing, -1 when refused (*why, may be NULL:
// GpRefusal) or without memory; the live stroke is cleared either way.
typedef enum GpRefusal { GP_OK = 0, GP_REFUSE_NO_LAYER, GP_REFUSE_LOCKED, GP_REFUSE_HIDDEN, GP_REFUSE_MEMORY } GpRefusal;
int gp_stroke_commit(struct Scene* s, GpLiveStroke* ls, int scene_frame, bool autokey, bool additive, int* why);
// Onda 4, slice S1: the live stroke remade from a shape (gpencil_shape.h) through gp_live_add's path with pressure 1
// (spacing_px kept; no stabilizer, no smoothing, and no gp_live_finish on commit: the preview is the result). The
// caller's object and mat are kept; cyclic is the shape's. False without memory or object. O(samples) rays.
bool gp_live_shape(GpLiveStroke* ls, const struct View3D* v, const struct Scene* s, const GpToolSettings* t,
                   const struct GpShape* sh);
// The GpShapeKind a tool draws, -1 for the others.
static inline int gp_tool_shape(int tool) { return tool >= GP_TOOL_BOX && tool <= GP_TOOL_CURVE ? tool - GP_TOOL_BOX : -1; }
const char* gp_refusal_msgid(int why); // N_() text for the status bar ("Camada travada"...), "" for GP_OK

// The eraser at (mx, my) UI pixels, radius r_px, on the drawings shown at scene_frame by every editable layer (not locked,
// not hidden), or by the active one only when the scene's tool settings say erase_active_only (Blender's "Active
// Layer", off by default; Scene.gp_tool NULL = off). Point mode cuts each segment at the circle (new end
// points interpolated in position, radius and opacity), dropping what is inside and the pieces left with no point;
// Stroke mode removes every stroke with a point or a segment inside. Copy on write only when something is hit.
// Returns how many strokes changed. Since Onda 1: gp_erase_sweep with (mx, my) at both ends.
int gp_erase(struct Scene* s, int object, const struct View3D* v, int scene_frame, float mx, float my, float r_px, int mode);
// ONE eraser pass per frame (Onda 1; app_gpencil.c's erase_at calls it once with the last and the current pointer, in
// place of up to 64 gp_erase): the eraser is the CAPSULE of radius r_px around the UI-pixel segment (x0, y0) - (x1, y1)
// (a point is inside when its distance to the segment is < r_px; the same rule as gp_erase's circle when the ends meet).
// Cost: the shown blocks' boxes (gp_block_bounds, 8 corners projected; a corner that does not project keeps the block),
// then the strokes' boxes, are rejected when their screen rectangle is farther than r_px from the segment; each
// point of a kept stroke is projected ONCE per call (scratch array, freed before returning) and that projection serves
// the hit test and the cut. Point mode: each segment loses the part inside the capsule (a convex shape: one interval
// [t0, t1] per segment), t found on the screen segment and turned into the object-space parameter through the ends'
// clip w (perspective correct: the new end lands on the capsule's border), position, radius and opacity interpolated;
// pieces with one point go. A partial cut shorter than 0.01 px is no hit (the ends the last frame left on the border
// are not cut again: a still pointer changes nothing). Stroke mode: a touched stroke goes whole. Writes, per layer hit:
// gp_frame_drawing_mutable once, then
// gp_drawing_replace_stroke on the hit strokes only (only their blocks are cloned / renewed: the others keep their caches
// and GPU data). Nothing hit: no copy, no new revision. Returns how many strokes changed.
int gp_erase_sweep(struct Scene* s, int object, const struct View3D* v, int scene_frame, float x0, float y0, float x1,
                   float y1, float r_px, int mode);
// Onda 4, slice E1: Blender's Box Erase (grease_pencil.erase_box, B in Draw Mode with wait_for_input: B, then a
// left-button drag; Esc / right button cancel, as the box select). The rectangle (x0, y0) - (x1, y1) in UI pixels (any
// corner order; one with no area erases nothing). Same layer rule as gp_erase / gp_erase_sweep (every editable layer,
// or the active one with erase_active_only). mode: Point (GP_ERASE_POINT): the points whose projection is inside the
// rectangle (borders included) go and each stroke splits into the runs of points left (a run of ONE point is KEPT, a
// dot: Blender 4.5.2's box erase does, seen in P0; no new end point at the border: it removes points, it does not cut
// segments); Stroke: every stroke with a point inside goes whole. A closed stroke that loses points opens: its runs
// become open strokes, the run that wraps around the end joined first. A point that does not project (behind the eye)
// is outside. Cost as gp_erase_sweep: shown blocks' then strokes' screen rectangles rejected, kept strokes' points
// projected once (scratch freed before returning). Writes, per layer hit: gp_frame_drawing_mutable once,
// gp_drawing_replace_stroke on the hit strokes only. Nothing hit: no copy, no new revision. Returns how many strokes
// changed (the app: one undo step "Apagar em caixa" when > 0).
int gp_erase_box(struct Scene* s, int object, const struct View3D* v, int scene_frame, float x0, float y0, float x1,
                 float y1, int mode);
// Click selection of Grease Pencil objects (view3d.c's picking): the UI-pixel distance from (mx, my) to the nearest
// shown stroke of the object (its segments with their radius), -1 when farther than max_px or nothing shows. Onda 1:
// rejected first by the object's box (gp_data_bounds), then each block's and stroke's box projected and grown by
// max_px; only the strokes left are walked segment by segment (the same distance as before). With uneven or sheared
// object axes (the radius is their mean scale: a box may not cover it) nothing is rejected.
float gp_pick_px(const struct Scene* s, const struct Object* o, const struct View3D* v, int scene_frame, float mx, float my,
                 float max_px);

// --- The app's session (app_gpencil.c) --------------------------------------------------------------------------------
typedef enum GpPhase {
    GPP_NONE = 0, GPP_DRAW, GPP_ERASE,
    // Onda 4 (nothing sets them before their slice; app_gpencil_busy is phase != GPP_NONE for all of them):
    GPP_BOX_ERASE,  // E1: B was pressed (armed) or its rectangle is being dragged (GpDrawApp.box_*)
    GPP_SHAPE,      // S1/S2: a shape is being dragged or waits, editable, for its confirm (GpDrawApp.shape)
    GPP_INTERP,     // I1: the interpolate modal (GpDrawApp.interp)
    GPP_FILL        // F1: a Fill click waiting for the release (it fills then, at down_x / down_y; two fingers or Esc
                    //   drop it). F2: the Fill tool's modal with Visual Aids on ("Fill Tool Modal Map": wheel / Page Up / Down
                    //   change the gap size, S toggles Extend / Radius, D the collision, LMB confirms, Esc / right
                    //   button cancel); with Visual Aids off a click fills at once and there is no modal
} GpPhase;
// A menu of Draw Mode the keys (or the touch bar) ask for; ui_gpencil.c opens it (Blender's I, U and Y menus).
typedef enum GpMenu { GP_MENU_NONE = 0, GP_MENU_KEYS, GP_MENU_MATERIAL, GP_MENU_LAYER,
                      GP_MENU_DELETE } GpMenu; // Edit Mode's X / Delete
// Onda 2 (input): app_gpencil_press calls platform_pointer_begin; when true (`queued`) every update takes ALL the samples
// (platform_pointer_take in a loop, at most GP_INPUT_BATCH a call) and feeds them with gp_live_feed (the eraser sweeps
// the capsule from the last sample to each one, one gp_erase_sweep per sample at most 64 per frame, the rest as one
// capsule); a sample with PLATFORM_PTR_CANCEL cancels the stroke (the finger turned gesture), PLATFORM_PTR_UP releases
// it. When false, the old path: one sample per frame (mx, my, platform_pen_pressure()) through gp_live_feed. Release:
// gp_live_finish then gp_stroke_commit. release / cancel / exit call platform_pointer_end. No other mode reads the ring.
#define GP_INPUT_BATCH 256
typedef struct GpDrawApp {
    int phase;               // GpPhase
    GpLiveStroke live;
    int erase_changed;       // strokes the current erase drag changed (an undo step on release when > 0)
    float hover_x, hover_y;  // the brush circle (ui draws it)
    bool queued;             // Onda 2: reading the platform's samples (platform_pointer_begin was true)
    double t0;               // the contact's DOWN time (GpInputSample.t = sample t - t0)
    int menu;                // GpMenu to open, GP_MENU_NONE
    float down_x, down_y;    // where the contact began
    bool hidden_warning;     // the last stroke ended up behind a mesh: the viewport offers "In Front"
    uint32_t hidden_uid;     // ...for the data with this uid
    int hidden_by;           // the mesh object in front of it
    // Onda 4 (zero / NULL until each slice; GpDrawApp is calloc'd):
    bool box_dragging;       // E1: GPP_BOX_ERASE with the button down (else armed by B, waiting for the press)
    float box_x0, box_y0;    // E1: where the rectangle began (UI px); its other corner is the pointer
    struct GpShape* shape;   // S1: malloc'd on the first shape, owned here, freed with the session (app shutdown)
    bool pass_event;         // S2: what confirmed the shape this frame (wheel, click, view key) goes on in input.c
    struct GpInterp* interp; // I1: malloc'd on the first interpolation, owned here; its own memory freed by
                             //   gp_interp_end; the struct freed with the session
    // F2: the Fill tool's modal (GPP_FILL with fill_modal: Visual Aids on). fill_starting: the click that opened it is
    // still down; fill_confirming: the confirming click is down (it fills on its release, at down_x / down_y). The modal
    // is dropped when the tool, Visual Aids, the frame or the object change.
    bool fill_modal, fill_starting, fill_confirming;
    int fill_frame, fill_object; // where the modal, or the open area below, began
    // F2: the last fill found the area open: the view offers to close the gaps in one click, at the same point (while
    // the view, the frame, the object and the tool stay)
    bool fill_open;
    float fill_open_x, fill_open_y;
    mat4 fill_open_vp;
} GpDrawApp;
GpDrawApp* app_gpencil(struct App* app);      // made on first use (NULL without memory); freed by app shutdown
void app_gpencil_enter(struct App* app);      // app_set_mode(MODE_PAINT_GPENCIL): only for an OBJ_GPENCIL active object
void app_gpencil_exit(struct App* app);       // ends (commits) a running stroke, back to the mode's return
bool app_gpencil_busy(struct App* app);       // a stroke or erase drag owns the pointer (input.c calls update every frame)
void app_gpencil_press(struct App* app, float mx, float my);  // left button / pen / one finger down in the viewport
// B / the touch bar's "Box" button (slice E1): arms the box eraser (GPP_BOX_ERASE, box_dragging false). The next left
// press in the viewport starts the rectangle (app_gpencil_update), the release erases it (gp_erase_box with the eraser's
// mode) as one undo step "Apagar em caixa"; Esc / right button cancel. A two / three finger gesture drops the rectangle
// being dragged and leaves it armed.
void app_gpencil_box_erase(struct App* app);
// F2: the view's button after an open area (GpDrawApp.fill_open): the gap size goes to gpx_fill_next_gap and the same
// click fills again (it stays on, as if set in the Fill options).
void app_gpencil_close_gaps(struct App* app);
void app_gpencil_update(struct App* app, float mx, float my); // while busy
void app_gpencil_release(struct App* app);    // commit + one undo step ("Desenhar" / "Apagar")
void app_gpencil_cancel(struct App* app);     // drops the live stroke (undo, a two/three-finger gesture); no undo step.
// Esc or the right button during a contact (gpencil_ux.h gpx_cancel_request, in app_gpencil_update): the stroke is dropped,
// an erase drag stops and keeps its undo step.
void app_gpencil_keys(struct App* app, float mx, float my);   // KMC_GPENCIL: Blender's Draw Mode keys (E also erases)
// Edit Mode (gpencil_edit.h, slice M1; the object is app->edit_object). Each change of the selection pushes ONE undo step
// "Selecionar"; nothing changed: no step.
void app_gpencil_edit_keys(struct App* app);  // KMC_GPENCIL_EDIT and the mode's own keys (input.c's branch)
// The left button went down over the view (a click or a box may follow): the contact's samples are read, so that a second
// finger turning it into a navigation gesture is seen. app_gpencil_edit_contact_end: false when it was (drop it).
void app_gpencil_edit_press(struct App* app);
bool app_gpencil_edit_contact_end(struct App* app);
void app_gpencil_edit_click(struct App* app, float mx, float my, bool extend);
void app_gpencil_edit_box(struct App* app, float x0, float y0, float x1, float y1, int op); // op: GpSelOp
void app_gpencil_edit_select_all(struct App* app, int action); // 0 all, 1 none, 2 invert
// Slice M3. Nothing while a G / R / S (or any modal of the view) runs; nothing changed: no undo step.
void app_gpencil_edit_delete(struct App* app);    // the selected strokes; one step "Excluir traços"
// Blender's Shift+D: the copies are made and G starts with them; ONE step "Duplicar", also when the move is cancelled
void app_gpencil_edit_duplicate(struct App* app);
void app_gpencil_edit_material(struct App* app, int slot); // Assign: the selected take that slot; "Atribuir material"
void app_gpencil_edit_select_material(struct App* app, int slot, bool select); // the slot's strokes; "Selecionar"
// G / R / S of the selected strokes (app.c's app_transform_* in Edit Mode; the GpEditXform is app_gpencil.c's). begin:
// *pivot = the median point; false (the status says why) with nothing to move. update: the modal's transform applied.
// end: confirm (keep) or cancel; the caller pushes the undo step. transforming: one is running.
bool app_gpencil_transform_begin(struct App* app, vec3* pivot);
void app_gpencil_transform_update(struct App* app);
void app_gpencil_transform_end(struct App* app, bool keep);
bool app_gpencil_transforming(const struct App* app);
// Interpolate (gpencil_interp.h, slice I1; Draw Mode and Edit Mode, where only the selected strokes pair). The session is
// phase GPP_INTERP (app_gpencil_busy): one undo step "Interpolar" on confirm, none on cancel. A change of the frame, the
// mode or the object, an undo and leaving the mode cancel it.
typedef enum GpInterpDrive {
    GP_DRIVE_POINTER = 0, // Ctrl+E (Blender's modal): the pointer's travel from the press sets the shift; LMB release confirms
    GP_DRIVE_WAIT,        // the touch bar, the menus: only a drag adjusts; Confirm / Cancel (or Enter / Esc)
    GP_DRIVE_TOOL         // the Interpolate tool's drag: the release confirms (a finger: it waits, as GP_DRIVE_WAIT)
} GpInterpDrive;
bool app_gpencil_interpolate(struct App* app, int drive, float mx, float my); // false: refused, the status says why
void app_gpencil_interp_confirm(struct App* app);
struct GpInterpOptions;
struct GpInterpOptions* app_gpencil_interp_options(struct App* app); // the operator's options (not saved)
void app_gpencil_interp_redo(struct App* app); // the options changed: a running one is made again with them
bool app_gpencil_interpolating(const struct App* app); // running (saving and autosave wait for its end)
// Ctrl+Shift+E (slice I2): the sequence at this frame with the same options, one undo step "Interpolar sequência"; a
// waiting in-between is dropped first. The status says how many keys were made, or why none.
void app_gpencil_interp_sequence(struct App* app);

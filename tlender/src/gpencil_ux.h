// Grease Pencil usability (item 3 of notas-dev/grease-pencil.md, "intuitive"): the decisions of Draw Mode's interface as
// pure functions (no App, no ImGui), so tlender_tests runs what app_gpencil.c, ui_gpencil.c, input.c and view3d.c call.
// Main thread only. Nothing here keeps memory.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "gpencil_draw.h"
#include "math3d.h"

struct Scene;
struct Object;
struct View3D;
struct GpShape;

// --- The running contact -------------------------------------------------------------------------------------------------
typedef enum GpxEnd {
    GPX_GO_ON = 0,
    GPX_DISCARD,     // the stroke goes without a trace (no undo step)
    GPX_STOP_ERASE   // the eraser stops; what it erased stays (one undo step, so Ctrl+Z brings it back)
} GpxEnd;
// Esc or the right button while a stroke or an erase drag runs (phase: GpPhase).
GpxEnd gpx_cancel_request(int phase, bool escape, bool right_click);
// The phase of a contact: what the tool and Ctrl ask for (wanted: GPP_DRAW / GPP_ERASE), unless the pen is upside down
// (PlatformPointerKind: the eraser end always erases, Blender's ERASER event).
int gpx_contact_phase(int wanted, int pointer_kind);

// --- Getting into Draw Mode ----------------------------------------------------------------------------------------------
// Ctrl+Tab and the buttons on a Grease Pencil object: Draw Mode <-> Object Mode (MODE_*).
int gpx_toggle_draw_mode(int mode);
// Why a press may not start (GpRefusal): the pencil needs an active layer that is neither locked nor hidden; so does the
// eraser with active_only ("Active Layer"); without it the eraser always starts (it takes every editable layer).
int gpx_press_refusal(const GpData* g, bool erasing, bool active_only);
// How a press starts, with the pointer's kind (PlatformPointerKind of the contact's first sample, -1 unknown) read
// BEFORE any refusal: the phase of the contact (wanted: GPP_DRAW / GPP_ERASE / GPP_SHAPE, or GPP_ERASE for the pen's
// eraser end), GPP_NONE when that phase is refused (*why: GpRefusal, GP_OK otherwise). So the eraser end is not refused
// by the pencil's rule (active layer locked or hidden) when "Active Layer" is off.
int gpx_contact_resolve(const GpData* g, int wanted, bool active_only, int pointer_kind, int* why);
// A shape whose points all stayed within min_px of the first (a click, a Polyline of one point): nothing is made.
bool gpx_shape_too_small(const struct GpShape* sh, float min_px);
// S2: the view's keys (KmAction ids): pressed over the view while a shape waits, they confirm it and still move the view.
const int* gpx_shape_nav_actions(int* count);
// Tab on a Grease Pencil object (Blender's object.mode_set with toggle): into Edit Mode from Object or Draw Mode, and out of
// it back to the mode it came from (mode_return: MODE_PAINT_GPENCIL; anything else is Object Mode).
int gpx_toggle_edit_mode(int mode, int mode_return);
// Whether an undo step that restores `mode` (a Grease Pencil one) with `object` in it may stay in it: the object is still a
// Grease Pencil with its data. False for the other modes.
bool gpx_mode_holds(const struct Scene* s, int mode, int object);
// Edit Mode: how far (UI px) a click or a tap may be from a stroke to take it; a finger reaches farther than a mouse.
float gpx_edit_click_px(bool touch, float ui_scale);

// --- Why nothing shows ---------------------------------------------------------------------------------------------------
// |cos| between the view's ray at the drawing plane's anchor and the plane's normal: 1 head on, 0 edge on.
float gpx_plane_facing(const struct View3D* v, const struct Scene* s, const struct Object* o, const GpToolSettings* t);
#define GPX_EDGE_ON 0.2f // below this (about 78 degrees off the normal) the plane is "on its side": warn
bool gpx_plane_edge_on(const struct View3D* v, const struct Scene* s, const struct Object* o, const GpToolSettings* t);
// A stroke that got samples and made no point (the plane edge on or behind the eye): the status text, NULL otherwise.
const char* gpx_lost_stroke_msgid(uint32_t samples_in, int points);

// The share (0..1) of the points (object space; gpx_hidden_samples of them looked at) behind a visible mesh as the view
// sees them. *occluder (may be NULL): the mesh object hiding the most, -1.
#define GPX_HIDDEN_SHARE 0.6f // from this share on the stroke counts as hidden
// The rays are brute force over the triangles and this runs on every release: at most 32 points and GPX_HIDDEN_BUDGET
// ray-triangle tests. 0 (no check, no warning) when the visible meshes leave room for less than 3 points.
#define GPX_HIDDEN_BUDGET 6000000u
int gpx_hidden_samples(uint64_t triangles, int points);
float gpx_hidden_fraction(const struct Scene* s, const struct View3D* v, int object, const GpPoint* pts, int n,
                          int* occluder);

// Nothing of the object shows at the current frame: the viewport marks its origin and a click there selects it.
bool gpx_object_shows_nothing(const struct Scene* s, const struct Object* o);

// --- Which drawing is being changed ----------------------------------------------------------------------------------------
// Drawing (or erasing) at `frame` would change a keyframe of another frame of the active layer. *key_frame: that frame.
// The eraser never makes keys; the pencil does not with Auto Keying off.
bool gpx_edits_other_key(const GpData* g, int frame, bool autokey, bool erasing, int* key_frame);
// After an erase: the keyframe of another frame it changed, to say so. With active_only: gpx_edits_other_key's of the
// active layer. Without it (every editable layer): only when all the editable layers that show something at `frame` show
// the same keyframe, of another frame (else which one changed is not known: false).
bool gpx_erased_other_key(const GpData* g, int frame, bool active_only, int* key_frame);
// A shown stroke of another visible layer within r_px of the pointer (the eraser only takes the active one): its index, -1.
int gpx_other_layer_at(const struct Scene* s, int object, const struct View3D* v, int frame, float mx, float my, float r_px);

// --- Keyframes of the active layer -----------------------------------------------------------------------------------------
typedef enum GpxKey { GPX_KEY_DONE = 0, GPX_KEY_EXISTS, GPX_KEY_NO_LAYER, GPX_KEY_LOCKED, GPX_KEY_NOTHING, GPX_KEY_MEMORY } GpxKey;
GpxKey gpx_blank_key(GpData* g, int frame);      // Blender's Insert Blank Keyframe (Shift+I)
GpxKey gpx_duplicate_key(GpData* g, int frame);  // Insert Keyframe > Duplicate Active: the shown drawing, shared (COW)
GpxKey gpx_delete_key(GpData* g, int frame);     // Delete Frame (active): the keyframe shown at `frame`
const char* gpx_key_msgid(GpxKey r);             // status text, "" for GPX_KEY_DONE

// --- Colors and materials --------------------------------------------------------------------------------------------------
// The materials keep linear colors; the pickers show what the stroke shows (sRGB, shaders/gpencil.frag).
void gpx_color_to_ui(const float linear[3], float ui[3]);
void gpx_color_from_ui(const float ui[3], float linear[3]);
// Strokes (every keyframe of every Grease Pencil data) painted by that material.
int gpx_material_strokes(const struct Scene* s, int material);
typedef enum GpxMatKind { GPX_MAT_COPY = 0, GPX_MAT_STROKE, GPX_MAT_FILL } GpxMatKind;
// A new Grease Pencil material in a new slot of the object (an empty active slot is taken), made active: the next strokes
// use it, the ones drawn keep theirs. COPY starts from the active material; STROKE / FILL only show that. The material's
// index, -1 when the slots or the materials are full.
int gpx_new_material(struct Scene* s, int object, GpxMatKind kind);

// [ and ] (Blender's brush.scale_size: x 0.9 or / 0.9), kept in 1..500 px
float gpx_scaled_radius(float radius_px, bool bigger);
// The size F, [ ] and the touch bar's Radius change with the tool: the eraser's radius, the Fill tool's Thickness (slice
// F1), else the pencil's radius.
float* gpx_tool_radius(GpToolSettings* t);
// The Fill tool's modal (Visual Aids on; Blender's "Fill Tool Modal Map"). steps: the wheel's notches, up positive
// (Page Up / Page Down: +-1), each GPX_FILL_GAP_STEP px of the gap's size, kept in 0..GPX_FILL_GAP_MAX; toggle_mode (S):
// Extend / Radius; toggle_collide (D). True when something changed.
#define GPX_FILL_GAP_STEP 2.0f
#define GPX_FILL_GAP_MAX 100.0f
bool gpx_fill_modal(GpFillSettings* f, float steps, bool toggle_mode, bool toggle_collide);
// The one-click "close the gaps" offered after an open area: the next size to try after gap_px (10, then the double, up
// to GPX_FILL_GAP_MAX), 0 when there is none left.
float gpx_fill_next_gap(float gap_px);

// Interpolate's modal (slice I1): the shift from where it was when the drag began (from), dx UI px of the pointer's travel
// (half the view's width is 1) and the wheel's notches since (0.01 each, up positive), kept in -1..1.
float gpx_interp_shift(float from, float dx, float view_w, float wheel_steps);

// --- Draw Mode's touch bar (Tlender Mobile): its own buttons instead of G, R, S, E, X, A, C and I ----------------------
typedef enum GpxBar {
    GPX_BAR_GAP = 0,
    GPX_BAR_COLOR,       // the active color's swatch: the material menu
    GPX_BAR_RADIUS_DOWN, GPX_BAR_RADIUS_UP,     // the pencil's radius, the eraser's with the eraser
    GPX_BAR_STRENGTH_DOWN, GPX_BAR_STRENGTH_UP, // by 0.1
    GPX_BAR_LAYER,       // the layer menu
    GPX_BAR_PREV_FRAME, GPX_BAR_NEXT_FRAME,
    GPX_BAR_BLANK_KEY, GPX_BAR_DUPLICATE_KEY, GPX_BAR_KEY_MENU,
    GPX_BAR_EXIT,        // back to Object Mode
    GPX_BAR_BOX_ERASE,   // arms the box eraser (app_gpencil_box_erase; no B on a touch screen)
    // Onda 4, slice S1: shown only while a shape waits (gpx_shape_bar_layout)
    GPX_BAR_SHAPE_CONFIRM, GPX_BAR_SHAPE_CANCEL, GPX_BAR_SUBDIV_DOWN, GPX_BAR_SUBDIV_UP,
    GPX_BAR_SHAPE_EXTRUDE, // S2: Line, Arc, Curve (no E on a touch screen)
    GPX_BAR_COUNT
} GpxBar;
// While a shape waits (gpx_shape_bar_shown): its buttons, first in the bar (Confirm, Cancel, Extend for Line / Arc /
// Curve, Subdivisions - / +, gap). kind: GpShapeKind.
const GpxBar* gpx_shape_bar_layout(int kind, int* count);
bool gpx_shape_bar_shown(int phase, const struct GpShape* sh); // phase: GpPhase; not while the first drag runs
// The buttons in order (after the tools), gaps between groups. *count: how many.
const GpxBar* gpx_bar_layout(int* count);
const char* gpx_bar_label_msgid(GpxBar b);
const char* gpx_bar_tip_msgid(GpxBar b);
// The radius and strength buttons on the settings; false for the others (nothing changed).
bool gpx_bar_adjust(GpToolSettings* t, GpxBar b);

// --- The "2D Animation" file (Blender 4.5.2's template, read from its startup.blend) ---------------------------------------
// s (initialized or cleared with scene_clear) becomes: white world (0.951), Standard view transform, a camera at
// (0, -12, 0) facing +Y and a Grease Pencil "Stroke" at the origin with the layers "Fills" and "Lines" (active, each
// with a blank keyframe at frame 1) and the materials "Solid Stroke" (active), "Red Stroke" and "Solid Fill". The
// object's index, -1 without memory. The caller turns Auto Keying on and enters Draw Mode.
int gpx_scene_init_2d(struct Scene* s);
void gpx_view_2d(struct View3D* v); // Solid with the world as the background, no floor grid (the app enters the camera)

// --- The "2D Animation" tab (workspace.h WS_ANIM2D) ------------------------------------------------------------------------
// Whether the scene has a Grease Pencil object (without one the tab's view offers "Criar projeto 2D").
bool gpx_scene_has_gpencil(const struct Scene* s);
// "Criar projeto 2D" on the scene as it is: nothing of it is removed, renamed or changed but the scene camera. Adds a camera
// "Camera 2D" at (0, -12, 0) facing +Y, made the scene camera, and a Grease Pencil "Stroke" at the origin (active and the
// only one selected) with gpx_scene_init_2d's layers "Fills" and "Lines" (active; a blank keyframe at the scene's first
// frame) and materials "Solid Stroke" (active), "Red Stroke" and "Solid Fill" (Grease Pencil materials of those names are
// reused); the drawing plane Front. The world is not touched: the white paper is the view's (gpx_view_2d_paper). The
// object's index, -1 without memory. The caller turns Auto Keying on, enters the camera and Draw Mode and pushes one undo
// step (Ctrl+Z takes it all back).
int gpx_scene_add_2d(struct Scene* s);
// gpx_view_2d with a white background of the view's own (SHADING_BG_VIEWPORT, the template's 0.951): the world stays.
void gpx_view_2d_paper(struct View3D* v);

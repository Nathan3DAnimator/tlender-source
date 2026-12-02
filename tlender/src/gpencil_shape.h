// Grease Pencil shapes (Onda 4, slices S1 / S2 of notas-dev/grease-pencil.md "Onda 4: contratos"): Blender 4.5's
// primitive tools of Draw Mode, its toolbar group in this order: Box, Circle, Line, Polyline, Arc, Curve
// (grease_pencil.primitive_box / _circle / _line / _polyline / _arc / _curve). The geometry is pure (screen space, no
// Scene); the app (app_gpencil.c) turns the samples into the live stroke, so the viewport previews the shape exactly as
// it will be committed and the drawing plane, radius, strength and material are the pencil's.
//
// Behaviour (keys from Blender 4.5.2's blender_default.py, "Primitive Tool Modal Map" and the tools' keymaps):
// - LMB drag makes the first piece (from the press to the pointer). Shift held: constrain (Box / Circle square / round,
//   Line / Polyline / Arc at multiples of 45 degrees); Alt held: from the center (Box, Circle, Line, Arc). Curve takes
//   neither (its keymap has only LMB).
// - On release the shape stays EDITABLE: its handles (start, end and the control points of Arc / Curve) can be dragged
//   with LMB. LMB pressed away from every handle confirms it and starts a new one there [Blender 2.8+ primitive
//   behaviour; GPv3's is C code: inference]. Enter / Numpad Enter / MMB confirm; Esc / Q cancel (nothing made). E
//   extrudes: a new piece of the same kind from the end, following the pointer (Line, Polyline, Arc, Curve; Box and Circle
//   do nothing). The new piece follows with no button down (GPS_POLY, any kind): a press places its end (dragging
//   adjusts it) and the release leaves the shape waiting (Polyline: the next point follows). G / R / S move / rotate / scale the whole shape about its center by the pointer, LMB or the key again
//   ends that. Up / Down: subdivisions + / - (repeat). F / Shift+F: the pencil's radius / strength (the brush modal the
//   pencil uses).
// - Polyline: every LMB press adds a point (a click is enough; dragging adjusts it); the last segment follows the pointer;
//   Enter / MMB confirm what is seen, that segment included.
// - The piece that only follows the pointer (not placed) goes away when the confirm is not Enter / MMB (S2:
//   gp_shape_drop_piece): navigating, the touch bar's Confirmar, another tool or frame keep only what was placed.
// - Navigation while a shape waits (wheel, MMB orbit after the confirm, a two-finger gesture on Mobile) CONFIRMS it
//   first (the control points are in view pixels), and then does what it does: the wheel zooms, the view keys (Numpad,
//   Home...) turn the view, Shift / Ctrl+MMB pans / zooms. MMB alone only confirms (Blender's modal map). Blender's
//   "PANNING" (the shape moved with Shift+MMB) is out.
// - Touch (Tlender Mobile): one finger drags the first piece and the handles (hit radius GP_SHAPE_TOUCH_HIT_PX x the UI
//   scale, GP_SHAPE_HIT_PX with a mouse or pen); while a shape waits the touch bar shows Confirmar, Cancelar,
//   Subdivisões - / +, and Shift / Alt from its modifier keys (ui_touchbar_mods).
// - Undo: ONE step on confirm, named by the kind ("Retângulo", "Círculo", "Linha", "Polilinha", "Arco", "Curva"); an
//   undo while a shape waits cancels it first (app_gpencil_cancel), like a stroke.
//
// Geometry (every piece in UI px; the samples go through gp_live_add with pressure 1, spacing_px kept):
// "subdivision" is Blender's "Number of subdivisions per segment" (P0, the operators' description): every segment is
// cut in subdiv + 1 steps. A circle, an arc and a curve piece are ONE segment (that is why Blender's defaults for them
// are so much higher). [Blender's exact point counts are C code and the primitive operators are modal only: not read.]
// - Box: corners a, b (Alt: a is the center); 4 edges, each `subdiv + 1` segments, closed (cyclic), starting at a.
// - Circle: the ellipse inscribed in the box a, b (Alt: center a, radii |b - a|); max(subdiv + 1, 4) points, closed,
//   starting at the rightmost point, counter-clockwise on screen.
// - Line: a -> b, subdiv + 1 segments. Polyline: the points in order, each segment subdiv + 1 segments.
// - Arc: quadratic Bezier a -> c -> b, c made at the corner (a.x, b.y) on the first drag [inference: Blender's quarter
//   ellipse look], subdiv + 1 segments.
// - Curve: cubic Bezier a -> c1 -> c2 -> b, c1 / c2 made at 1/3 and 2/3 of a -> b on the first drag, subdiv + 1
//   segments.
// - E (extrude) chains pieces: the next piece starts at the previous end (shared point, not repeated).
// Subdivision default per kind: gp_shape_subdiv_default (read in P0 from 4.5.2's
// bpy.ops.grease_pencil.primitive_*.get_rna_type(): Box 3, Circle 94, Line 6, Polyline 6, Arc 62, Curve 62; Blender has
// no upper limit), range 0..128 here, remembered per kind for the session (not saved).
//
// Memory: GpShape is POD (fixed arrays), owned by GpDrawApp.shape (malloc'd on first use, freed with the session).
// Thread: main thread.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "gpencil_stroke.h"

typedef enum GpShapeKind {
    GP_SHAPE_BOX = 0, GP_SHAPE_CIRCLE, GP_SHAPE_LINE, GP_SHAPE_POLYLINE, GP_SHAPE_ARC, GP_SHAPE_CURVE, GP_SHAPE_COUNT
} GpShapeKind;
static inline int gp_shape_subdiv_default(int kind) { // Blender 4.5.2's, see above
    return kind == GP_SHAPE_BOX ? 3 : kind == GP_SHAPE_CIRCLE ? 94 : kind >= GP_SHAPE_ARC ? 62 : 6;
}
#define GP_SHAPE_SUBDIV_MAX 128
#define GP_SHAPE_MAX_CTRL 256       // control points of one shape (a longer polyline / chain confirms itself)
#define GP_SHAPE_HIT_PX 8.0f        // handle hit radius, UI px (mouse, pen)
#define GP_SHAPE_TOUCH_HIT_PX 24.0f // ... with a finger
#define GP_SHAPE_SAME_PX 3.0f       // S2: a piece this short (UI px) was not placed (a click, a second click on a point)
// S2: the control points a piece adds after its start: Line / Polyline 1 (end), Arc 2 (control, end), Curve 3
static inline int gp_shape_piece(int kind) { return kind == GP_SHAPE_ARC ? 2 : kind == GP_SHAPE_CURVE ? 3 : 1; }
#define GP_SHAPE_MAX_SAMPLES (GP_SHAPE_MAX_CTRL * 2 * (GP_SHAPE_SUBDIV_MAX + 1) + 1)

typedef enum GpShapePhase {
    GPS_NONE = 0,
    GPS_DRAG,     // the first piece (or an extruded one) follows the pointer while LMB is down
    GPS_WAIT,     // released: editable, waiting for a handle drag, a key or the confirm
    GPS_HANDLE,   // a handle follows the pointer
    GPS_POLY,     // Polyline: the next point follows the pointer (no button down)
    GPS_GRAB, GPS_ROTATE, GPS_SCALE // the whole shape follows the pointer (G / R / S)
} GpShapePhase;

typedef struct GpShape {
    uint8_t kind;            // GpShapeKind
    uint8_t phase;           // GpShapePhase
    bool constrain, center;  // Shift / Alt as they were at the last update
    int subdiv;
    uint8_t subdiv_of[GP_SHAPE_COUNT]; // 1 + the session's last value per kind (0: never used: the default)
    float ctrl[GP_SHAPE_MAX_CTRL][2];  // UI px: Box / Circle a, b; Line / Polyline the points; Arc a, c, b, (c, b)...;
                                       //   Curve a, c1, c2, b, (c1, c2, b)...
    int ctrl_count;
    int handle;              // GPS_HANDLE: the control point dragged
    float x0, y0;            // where the drag / G / R / S began
    float saved[GP_SHAPE_MAX_CTRL][2]; // the control points when G / R / S (or a handle drag) began (Esc of that
                                       //   sub-modal restores them)
    // S1 (added): Box / Circle turned by R. ctrl keeps the corners a, b of the box NOT turned (Alt resolved: they are
    // always two opposite corners); the shape and its handles are those turned by angle (radians, screen space, y down)
    // about (a + b) / 2. A line turns its points and keeps 0.
    float angle, saved_angle;
    bool chained;            // S2: past the first piece (a Polyline's next points, an extruded one)
    uint64_t serial;         // bumped by every change (the app rebuilds the live stroke when it changes)
} GpShape;

// A new shape at (x, y) (LMB press of the tool): GPS_DRAG, every control point there, subdiv from the session.
void gp_shape_begin(GpShape* sh, int kind, float x, float y);
// The pointer moved (x, y) with the modifiers: the piece / handle / G R S follows. Returns true when anything changed.
bool gp_shape_update(GpShape* sh, float x, float y, bool shift, bool alt);
// LMB pressed while the shape waits: a handle within hit_px is taken (GPS_HANDLE, returns 1); Polyline adds a point
// (returns 2); away from every handle returns 0 (the app confirms, then gp_shape_begin there). LMB released: GPS_DRAG /
// GPS_HANDLE -> GPS_WAIT (Polyline: GPS_POLY).
int gp_shape_press(GpShape* sh, float x, float y, float hit_px);
void gp_shape_release(GpShape* sh);
// Keys of the modal map: E extrude (false for Box / Circle), G / R / S (mode: GPS_GRAB...), Up / Down (+1 / -1).
// E: from GPS_WAIT a new piece from the end to (x, y), following the pointer (GPS_POLY); from GPS_POLY the following piece
// is placed at (x, y) and another one begins there (false when it is too short to place, or no room: gp_shape_full).
bool gp_shape_extrude(GpShape* sh, float x, float y);
// S2: the last piece, when it is not placed yet (GPS_POLY, or the GPS_DRAG of a chained one), goes: GPS_WAIT. A Polyline
// may be left with one point (nothing to make: gpx_shape_too_small). False when there is no such piece.
bool gp_shape_drop_piece(GpShape* sh);
bool gp_shape_full(const GpShape* sh); // S2: no room for another piece (GP_SHAPE_MAX_CTRL)
void gp_shape_transform(GpShape* sh, int mode, float x, float y);
void gp_shape_transform_cancel(GpShape* sh);   // back to the points saved when G / R / S began, GPS_WAIT
void gp_shape_subdiv(GpShape* sh, int delta);  // kept in 0..GP_SHAPE_SUBDIV_MAX, remembered for the kind
// The stroke's screen samples (pressure 1, t 0) in out (cap >= GP_SHAPE_MAX_SAMPLES), *cyclic for Box / Circle.
// Returns the count (>= 1). Pure and deterministic.
int gp_shape_samples(const GpShape* sh, GpInputSample* out, int cap, bool* cyclic);
// The handles to draw (UI px, kind: 0 an end, 1 a control point), what ui_gpencil.c draws while GPS_WAIT / GPS_HANDLE.
int gp_shape_handles(const GpShape* sh, float (*xy)[2], uint8_t* kind, int cap);
const char* gp_shape_name_msgid(int kind);     // "Retângulo", "Círculo", "Linha", "Polilinha", "Arco", "Curva"
const char* gp_shape_status_msgid(const GpShape* sh); // the status bar's hint for the phase (keys as above)

// Edit Mode of curves (Blender's editcurve): selection, extrude, add, handle types, cyclic, make segment, subdivide,
// delete, switch direction, spline type, smooth. No UI: the app (app_curve.c) and the tests drive it. Every operation
// that changes the curve ends with curve_changed (handles recalculated, the evaluation follows).
#pragma once
#include <stdbool.h>

#include "curve.h"
#include "view3d.h"

// What a click can hit: the knot / control point or one of its Bezier handles.
typedef enum CurvePart { CURVE_PART_KNOT = 0, CURVE_PART_H1, CURVE_PART_H2 } CurvePart;
// Handles shown (and pickable) in Edit Mode: Blender's overlay Handles (None, Selected, All).
typedef enum CurveHandleDisplay { CURVE_HANDLES_NONE = 0, CURVE_HANDLES_SELECTED, CURVE_HANDLES_ALL } CurveHandleDisplay;
typedef enum CurveSelectOp { CURVE_SELOP_SET = 0, CURVE_SELOP_ADD, CURVE_SELOP_SUB } CurveSelectOp;
typedef enum CurveDeleteMode { CURVE_DELETE_VERTICES = 0, CURVE_DELETE_SEGMENTS } CurveDeleteMode;
// V menu: the handle types, and Toggle Free/Align (Blender's HD_*, plus 5 = toggle).
enum { CURVE_HANDLE_SET_TOGGLE = 5 };

bool curve_handles_shown(const CurvePoint* p, int display);
// Nearest knot or shown handle to the mouse within radius pixels (model: the object's world matrix). Returns true and
// spline / point / part.
bool curve_pick(const Curve* cu, mat4 model, const View3D* v, int display, float mx, float my, float radius,
                int* spline, int* point, int* part);
// Click select: the hit part (a knot selects its handles with it, as Blender's); extend toggles. Nothing hit: without
// extend everything is deselected. Returns true when the selection changed.
bool curve_click_select(Curve* cu, mat4 model, const View3D* v, int display, float mx, float my, float radius, bool extend);
void curve_select_all(Curve* cu, int action); // 0 select, 1 deselect, 2 invert
int curve_box_select(Curve* cu, mat4 model, const View3D* v, int display, float x0, float y0, float x1, float y1, int op);
void curve_select_linked(Curve* cu);         // Ctrl+L: every point of the splines with a selected one
bool curve_select_linked_pick(Curve* cu, mat4 model, const View3D* v, int display, float mx, float my, float radius,
                              bool deselect); // L
int curve_selected_count(const Curve* cu);   // selected points (any part)
bool curve_point_selected(const CurvePoint* p);

// E: the selected end points get a new point beyond them (it becomes the selection); a lone selected point inside a
// spline starts a new spline. Returns how many were added.
int curve_extrude(Curve* cu);
// Ctrl+right click (Blender's curve.vertex_add): a new point at local position at: after the selected end point of a
// spline, else a new spline of one point (the curve's type of the active spline). Returns true when added.
bool curve_add_vertex(Curve* cu, vec3 at);
int curve_set_handle_type(Curve* cu, int type);   // V; returns the points changed
int curve_toggle_cyclic(Curve* cu);               // Alt+C
// F: joins the two splines whose selected end points are given (or closes one spline whose two ends are selected).
// Returns false (and *err a msgid) when the selection doesn't allow it.
bool curve_make_segment(Curve* cu, const char** err);
int curve_subdivide(Curve* cu, int cuts);          // between neighboring selected points
int curve_delete(Curve* cu, int mode);             // CurveDeleteMode; returns how many points / segments went
int curve_switch_direction(Curve* cu);
int curve_set_spline_type(Curve* cu, int type);    // the splines with a selection; returns how many converted
int curve_smooth(Curve* cu);                       // Blender's curve.smooth: one pass over the selected points
// Tilt / radius of the selected points: values saved (count = number of points) and set (Ctrl+T, Alt+S).
int curve_point_count(const Curve* cu);
void curve_save_values(const Curve* cu, bool radius, float* out);
void curve_apply_tilt(Curve* cu, const float* saved, float delta);   // adds delta (radians) to the selected tilts
void curve_apply_radius(Curve* cu, const float* saved, float factor); // scales the selected radii
// Shift+D (Blender's curve.duplicate): every run of selected points becomes a new spline, selected (the originals
// not). Returns how many splines were made.
int curve_duplicate(Curve* cu);
// Blender's BKE_nurb_bezt_handle_test: after moving handles alone, auto handles become aligned and vector ones free.
void curve_handles_test(Curve* cu);

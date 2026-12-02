// The Grease Pencil stroke's filters in SCREEN space (Onda 2 of the plan, notas-dev/grease-pencil.md): Blender's Stabilize
// Stroke (the lazy mouse), Active Smoothing while drawing, and the Post-Processing on release (Smooth, then Simplify).
// Pure functions over arrays of samples: no View3D, no Scene, no allocation (gpencil_stroke.c; test mode gpencil-traco).
// gpencil_draw.c runs them on the live stroke's screen samples and re-projects the points they move to the drawing plane.
//
// Ownership: every array is the caller's (gpencil_draw.c: GpLiveStroke.scr, malloc'd with its points; the tests: their
// own). Thread: any (no global state); the app calls them on the main thread.
//
// Units: x, y in UI pixels (the space of the app's mx / my), pressure 0..1 (a mouse: 1), t seconds (unused by the
// filters, kept for the log). The radius and the opacity of a point come from the pressure only at projection time
// (gpencil_draw.c), so the filters below move pressure together with the position.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct GpInputSample {
    float x, y;
    float pressure;   // 0..1
    float t;          // seconds since the contact's DOWN
} GpInputSample;

// --- Stabilize Stroke (Blender: paint_stroke.cc paint_smooth_stroke, the brush's smooth_stroke_radius / _factor) --------
// The output follows the pointer only while the pointer is at least radius_px from the last output; then the new output
// is mix(sample, last, factor) for position AND pressure (interp_v2_v2v2(out, sample, last, u), as Blender: event-rate
// dependent, a fast pen converges faster). The first sample of a stroke goes out as it is. radius_px <= 0 turns it into a
// pass-through. Owned by the live stroke (plain values).
typedef struct GpStabilizer {
    bool started;
    GpInputSample last;  // the last output
} GpStabilizer;
void gp_stabilizer_reset(GpStabilizer* st);
// True when *out is a new sample (false: the pointer is inside the radius; nothing to add).
bool gp_stabilizer_step(GpStabilizer* st, float radius_px, float factor, const GpInputSample* in, GpInputSample* out);

// --- Active Smoothing (Blender 4.3: the brush's active_smooth_factor) ---------------------------------------------------
// After each accepted sample: one pass of p[i] += factor * ((p[i-1] + p[i+1]) / 2 - p[i]) (position and pressure, the
// new values computed from the old ones: a Jacobi pass) over i in [max(from, 1), n - 2]: the stroke's first point and
// the newest one (the pen's tip: what is drawn under the pointer) never move. The caller passes from = n - 1 -
// GP_ACTIVE_SMOOTH_WINDOW, so a point is smoothed while it is among the last GP_ACTIVE_SMOOTH_WINDOW and is final after
// (the same point never moves again: GpLiveStroke.fixed). factor <= 0: nothing. Returns the first index it changed (n:
// none), what the caller re-projects. Cost O(window) per sample.
#define GP_ACTIVE_SMOOTH_WINDOW 12
int gp_active_smooth(GpInputSample* p, int n, int from, float factor);

// --- Post-Processing on release (Blender's use_settings_postprocess) ----------------------------------------------------
// Smooth (pen_smooth_factor, pen_smooth_steps): `steps` Jacobi passes of the same formula over [1, n - 2] (the ends
// stay; a closed stroke is not smoothed here: the live stroke is open). factor <= 0 or steps <= 0: nothing.
void gp_smooth_stroke(GpInputSample* p, int n, float factor, int steps);
// Simplify (Ramer-Douglas-Peucker, iterative with an explicit stack in `work`, no recursion): keep[i] = 1 for the points
// that stay. The ends always stay. A point between two kept ones goes when, on the chord between them (parameter by
// the chord's length), its position is within tol_px AND its radius in pixels (radius_px x (pressure_radius ? pressure
// : 1)) is within tol_px of the interpolated one AND its opacity (pressure_strength ? pressure : 1, scaled by 1) is within
// GP_SIMPLIFY_OPACITY_TOL of the interpolated one. So a straight line with a pressure ramp keeps the points the ramp
// needs. tol_px <= 0: everything stays. work: n ints of the caller's (an explicit stack). Returns the points kept.
#define GP_SIMPLIFY_OPACITY_TOL 0.02f
int gp_simplify(const GpInputSample* p, int n, float tol_px, float radius_px, bool pressure_radius, bool pressure_strength,
                uint8_t* keep, int* work);
// Moves the kept samples to the front, in order; returns the new count (gp_simplify's).
int gp_compact(GpInputSample* p, int n, const uint8_t* keep);

// Studio tools of the Graph Editor (plan item I12), without UI so the tests measure the curves:
// - the Plateau tangent is a handle type (HANDLE_PLATEAU, action.h / action.c): flat at peaks, valleys and holds,
//   smooth elsewhere and never past the neighbors' values;
// - the Stepped Preview is Scene.anim_stepped (fcurve_eval_stepped, action.h);
// - here: the Butterworth low-pass filter, Resample and the ghost curves (Maya's buffer curves: a stored copy of the
//   curves drawn behind the live ones, which can be swapped back).
// The filter is the textbook one: cascaded second-order sections of a Butterworth low-pass through the bilinear
// transform, run forward and backward so the result has no delay.
#pragma once
#include <stdbool.h>

#include "anim.h"

// --- Butterworth ------------------------------------------------------------------------------------------------------
// Low-pass over n evenly spaced samples, in place. order: 2, 4, 6 or 8 (odd values round up; the two passes double
// the steepness). The ends are padded by reflection, so a constant or a straight ramp comes out unchanged.
void butterworth_filter(float* v, int n, float cutoff_hz, float sample_hz, int order);
// What the filter above leaves of a sine of that frequency (0..1): 1 / (1 + (tan(pi f / fs) / tan(pi fc / fs))^(2 order)).
float butterworth_gain(float freq_hz, float cutoff_hz, float sample_hz, int order);
// The curve is sampled once per frame over the span of its selected keys (selected_only false: every key) and those
// keys take the filtered values (blend 0..1 mixes with the old ones). fps gives the frequency of one frame. Returns the
// keys changed (0: fewer than 3 frames in the span).
int fcurve_butterworth(FCurve* c, float cutoff_hz, float fps, int order, float blend, bool selected_only);

// --- Resample ---------------------------------------------------------------------------------------------------------
// The keys of [start, end] replaced by keys every step frames (start, start + step, ...; the last at or before end)
// with the values the curve had there. Keys outside stay. The new keys are selected. Returns how many were made.
int fcurve_resample(FCurve* c, float start, float end, float step);
// The same over the span of the curve's selected keys (0 without at least two selected keys).
int fcurve_resample_selected(FCurve* c, float step);

// --- Every filtered curve with selected keys (Graph Editor menus) -------------------------------------------------------
int anim_keys_butterworth(Scene* s, const AnimFilter* f, float cutoff_hz, float fps, int order, float blend);
int anim_keys_resample(Scene* s, const AnimFilter* f, float step);

// --- Ghost curves -------------------------------------------------------------------------------------------------------
// A ghost names its curve by object, layer, bone and channel (curves move in memory when actions change).
typedef struct CurveGhost {
    int object, layer, channel;
    char bone[TL_CURVE_BONE_LEN], prop[TL_CURVE_PROP_LEN];
    FCurve copy;
} CurveGhost;
typedef struct CurveGhosts {
    CurveGhost* items;
    int count;
} CurveGhosts;
void curve_ghosts_clear(CurveGhosts* g);
// Replaces the ghosts by copies of the filter's curves: those selected or with selected keys (selected_only false:
// all of them). Returns how many.
int curve_ghosts_store(CurveGhosts* g, Scene* s, const AnimFilter* f, bool selected_only);
// The live curve of a ghost, NULL when it is gone.
FCurve* curve_ghost_target(Scene* s, const CurveGhost* gh);
// Swaps the keys of the live curves with the ghosts' (again: back). Returns the curves swapped.
int curve_ghosts_swap(CurveGhosts* g, Scene* s);
// The largest difference between a ghost and its live curve over the whole frames of [start, end] (0 when it is gone).
float curve_ghost_max_diff(Scene* s, const CurveGhost* gh, int start, int end);

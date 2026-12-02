// Grease Pencil interpolation between two keyframes (Onda 4, slices I1 / I2 of notas-dev/grease-pencil.md "Onda 4:
// contratos"): Blender 4.5's grease_pencil.interpolate (Ctrl+E in Draw Mode, use_selection false; in Edit Mode, use_selection
// true; the Interpolate tool: LMB drag) and grease_pencil.interpolate_sequence (Ctrl+Shift+E). Pure on the Scene (no App),
// so the tests run what app_gpencil.c calls.
//
// Rule: for each layer taken (Layers: Active, or All visible unlocked ones), prev = the last keyframe before the scene
// frame and next = the first after it (with exclude_breakdowns, BREAKDOWN keys are skipped when looking). A keyframe
// exactly on the frame (Ctrl+E): a BREAKDOWN is replaced (running Ctrl+E again re-interpolates), any other type refuses
// the layer [inference: the modal operator can't run headless; Blender's SEQUENCE takes a key on the current frame as
// prev, see below]. Strokes paired BY ORDER (prev's stroke i with next's stroke i; with use_selection only the selected
// ones of each side, in order). Blender 4.5.2 (P0, interpolate_sequence run headless): the new drawing starts as prev's,
// so prev's EXTRA strokes stay, copied unchanged; next's extra strokes are left out. (With use_selection, what happens
// to prev's unselected ones was not read: they are left out [inference].)
// Each pair: n = max(n_a, n_b) points; the side with n points keeps its own (seen in P0) and the shorter one is
// resampled by arc length to n (gp_resample; a closed stroke closes its ring first) [P0 saw it with an evenly spaced
// shorter side; whether Blender keeps that side's original points too was not read],
// flipped by `flip` (AUTO, seen in P0 on a reversed stroke; the test |a0 - b0| + |a1 - b1| > |a0 - b1| + |a1 - b0| is
// Tlender's: the PREV side is the one reversed, so the result follows next's point order, as P0 saw), then per point position, radius and opacity lerped at the factor, and the stroke's softness
// and fill_opacity lerped too (P0); material, cyclic and caps are prev's (material and cyclic seen in P0). Then smooth_steps passes of smooth_factor (gp_smooth_stroke's formula on the object-space points; 0:
// none). The result is a NEW keyframe at the frame, key type BREAKDOWN, its own drawing (made new: the blocks are new,
// the GPU uploads them).
// Factor: (frame - prev) / (next - prev) + shift, shift in -1..1, not clamped (Blender's "Shift" lets it overshoot).
// Modal (I1, "Interpolate Tool Modal Map", verified): the pointer's horizontal travel from the press sets shift =
// clamp(dx / (0.5 * view width), -1, 1); wheel up / down +/- 0.01 [step: inference]; LMB release, Enter, Numpad Enter
// confirm; Esc, right button cancel (everything restored). The header shows "Shift: N%".
// Touch: the touch bar's "Interpolar" starts it at the frame (its drag = the finger's), Confirmar / Cancelar.
// Undo: ONE step on confirm, "Interpolar"; the sequence, one step "Interpolar sequência".
// Memory: GpInterp owns its snapshot and the resampled pairs (malloc'd by gp_interp_begin, freed by gp_interp_end).
// Main thread.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "gpencil.h"
#include "gpencil_undo.h"

struct Scene;

typedef enum GpInterpLayers { GP_INTERP_ACTIVE = 0, GP_INTERP_ALL } GpInterpLayers; // Blender's layers ('ACTIVE')
typedef enum GpInterpFlip { GP_FLIP_NONE = 0, GP_FLIP_FLIP, GP_FLIP_AUTO } GpInterpFlip; // Blender's flip ('AUTO')
// The operator's options (Blender's names; defaults in brackets, read in P0 from 4.5.2's
// bpy.ops.grease_pencil.interpolate / interpolate_sequence get_rna_type(): both the same). Shift is -1..1 (slider
// -0.9..0.9). Not saved (operator options).
typedef struct GpInterpOptions {
    uint8_t layers;          // GpInterpLayers [ACTIVE]
    uint8_t flip;            // GpInterpFlip [AUTO]
    bool exclude_breakdowns; // [false]
    bool use_selection;      // Edit Mode's Ctrl+E [false in Draw Mode]
    float smooth_factor;     // 0..2 [0]
    int smooth_steps;        // 1..3 [1]
    int step;                // the sequence only: a key every `step` frames [1]
} GpInterpOptions;
void gp_interp_options_default(GpInterpOptions* o);

typedef enum GpInterpResult {
    GP_INTERP_OK = 0,
    GP_INTERP_NO_KEYS,       // no layer has a keyframe both before and after the frame
    GP_INTERP_ON_KEY,        // a non-breakdown keyframe is on the frame (every layer taken)
    GP_INTERP_NO_PAIRS,      // the two keyframes have no stroke to pair (or none selected)
    GP_INTERP_LOCKED,        // the active layer is locked or hidden (Active mode)
    GP_INTERP_MEMORY
} GpInterpResult;
const char* gp_interp_result_msgid(int r); // N_() status text, "" for OK

// One layer's work: its pairs resampled once (begin), lerped on every set.
typedef struct GpInterpLayer {
    int layer;
    int prev_frame, next_frame;
    int pairs;
    GpStroke* like;          // pairs: the settings each new stroke takes (prev's)
    GpStroke* like_next;     // pairs: next's (softness and fill_opacity are lerped from like to like_next); owned
    int extra_first, extra_count; // prev's unpaired strokes [extra_first, extra_first + extra_count), copied unchanged
                             //   after the pairs (0 with use_selection)
    int* first;              // pairs + 1 offsets into a / b (points per pair = first[i + 1] - first[i])
    GpPoint* a;              // the resampled prev side, flipped already; owned
    GpPoint* b;              // the resampled next side; owned
    GpDrawing* shown;        // the drawing of the last set (one reference): how set / end find their key again, also when
                             //   the layers were reordered under the session
} GpInterpLayer;
typedef struct GpInterp {
    GpUndo before;           // the data as it began (Esc restores); owned
    int object, frame;
    GpInterpLayer* layers;   // count in use; owned
    int count;
    float base;              // (frame - prev) / (next - prev) of the first layer taken (the header's number)
    float shift;
    GpInterpOptions opt;
    bool active;
    // for the app's notice when the keys do not match (filled by begin)
    int left_out;            // next's strokes with no pair (left out of the new drawings)
    int skipped;             // All mode: visible unlocked layers with keyframes that could not be interpolated here
} GpInterp;
// Into a zeroed / ended GpInterp: finds the layers and pairs, resamples (O(points of both sides)), and puts the breakdown
// at shift 0 (gp_interp_set). Not OK: nothing changed, i stays inactive.
int gp_interp_begin(GpInterp* i, struct Scene* s, int object, int frame, const GpInterpOptions* opt);
// Active mode refused: another visible, unlocked layer that could be interpolated at this frame (the status names it), -1.
int gp_interp_other_layer(const struct Scene* s, int object, int frame, const GpInterpOptions* opt);
// The breakdown keyframe(s) remade at base + shift (O(points), a new drawing per layer; the previous temporary one
// released). False without memory (the last good one stays).
bool gp_interp_set(GpInterp* i, struct Scene* s, float shift);
// keep: confirm; false: restore the snapshot. Frees everything i owns (i reusable).
void gp_interp_end(GpInterp* i, struct Scene* s, bool keep);
// Ctrl+Shift+E (slice I2): a BREAKDOWN keyframe at every `step`-th frame strictly between prev and next of each layer
// taken (easing LINEAR, Blender's default "type": the other "type" / "easing" choices are out), each its own drawing.
// Blender 4.5.2 (P0): prev is the last keyframe AT OR BEFORE the scene frame (a key on the frame is prev: only the span
// after it is made; with exclude_breakdowns a BREAKDOWN there is skipped), next the first after it; the frames counted
// from prev; a keyframe already strictly inside the span (only an excluded BREAKDOWN can be) is REPLACED. *made (may be NULL): keys made. One undo step by the caller.
int gp_interp_sequence(struct Scene* s, int object, int frame, const GpInterpOptions* opt, int* made);

// Pure helpers (tests; gp_resample is used on the shorter side of a pair only): n points (cyclic: the closing segment
// counted) -> m points evenly spaced by arc length, ends kept
// (a closed ring starts at its first point); position, radius and opacity interpolated. m >= 2 (or 1 for a 1-point
// stroke). Returns m.
int gp_resample(const GpPoint* in, int n, bool cyclic, GpPoint* out, int m);
// out[k] = mix(a[k], b[k], t) for k < m.
void gp_interp_points(const GpPoint* a, const GpPoint* b, int m, float t, GpPoint* out);

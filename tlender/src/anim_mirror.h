// Mirroring a whole action across X (Blender has only Paste Flipped for one pose; this flips every key at once): the
// curves of the .L bones go to the .R bones and back, central bones flip in place, and the time can move by part of
// the loop (half a cycle turns a walk's left step into the right one).
#pragma once
#include <stdbool.h>

#include "action.h"
#include "armature.h"

typedef struct MirrorActionOptions {
    bool selected_only;  // only the selected bones and their mirrors (needs the armature)
    bool include_root;   // the object's own curves and the root bones (central, no parent) flip too
    float offset;        // frames added to every key, wrapped into the action's range (a loop of that length)
} MirrorActionOptions;

typedef struct MirrorActionReport {
    int curves;          // curves flipped, moved to the other side or shifted
    int sampled_bones;   // bones whose rests aren't mirror images: resampled every frame through the exact conversion
    int open_curves;     // curves shifted in time whose ends differ (not a loop: the seam jumps)
} MirrorActionReport;

// Mirrors the action in place. Each curve is flipped where the channel changes sign on the other side (location X,
// quaternion Y and Z of bones; location X and Euler Y and Z of the object), with its handles (the slopes flip with the
// values), keeping interpolations, easings, key types, extrapolation and the noise modifier; properties (constraint
// influences, AnimGraph parameters) only change sides. arm (may be NULL: every pair taken as symmetric) gives the
// selection and the rests: a bone whose rest isn't the mirror image of its pair's is resampled at every frame through
// the exact conversion instead. Curve by curve, O(keys). Mirroring twice gives the action back.
void anim_mirror_action(Action* act, const Armature* arm, const MirrorActionOptions* opt, MirrorActionReport* rep);
// Every key moves by offset frames, wrapped into [start, end] as one loop of that length: keys are added where the loop
// is cut (splitting the Bezier segment there, so the shape stays) and at the new ends. Returns false when the curve's
// values at start and end differ (the loop isn't closed).
bool fcurve_cycle_offset(FCurve* c, float start, float end, float offset);
// Values of the curve negated, handles and the noise modifier included.
void fcurve_negate(FCurve* c);

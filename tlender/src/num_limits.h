// Blender's two ranges of a number property (RNA's ui range and hard range): the range a field is drawn with is the soft
// one (the drag and the slider stop there), while a typed value, the math typed in the field and a pasted number go
// beyond it up to the hard one. The hard range is not passed by the callers: it comes from the soft one by the rules
// below, unless the field says otherwise (a flag in the igDrag* flags, or ui_next_hard_range / ui_next_limits before
// any number field: ui_prop_float, ui_slider_float...). Every ImGui drag field and slider asks here (DragScalar calls
// tl_imgui_field_limits, cimconfig.h). No ImGui here: the tests use the rules directly.
//   lo >= hi (no range)  no limit
//   UI_HARD_RANGE        lo..hi (array indices, memory sizes, values that only make sense inside)
//   lo == 0, hi == 1     0..1 (a factor: Blender's PROP_FACTOR, roughness, alpha, weights)
//   lo >= 0              lo..no limit (counts, radii, resolutions: not below the minimum)
//   lo < 0               no limit
// UI_SOFT_MAX makes the top soft also for 0..1; UI_SOFT_MIN makes the bottom soft also when lo >= 0.
#pragma once
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>

#define UI_HARD_RANGE (1 << 20) // the range is the hard one too (a typed value is clamped to it)
#define UI_SOFT_MAX (1 << 21)   // the top is soft even for a 0..1 range
#define UI_SOFT_MIN (1 << 22)   // the bottom is soft even when lo >= 0
#define UI_LIMIT_FLAGS (UI_HARD_RANGE | UI_SOFT_MAX | UI_SOFT_MIN)

// The hard range of a field drawn with the soft range lo..hi; *hlo / *hhi = -/+HUGE_VAL where there is no limit.
static inline void num_limits_hard(double lo, double hi, int flags, double* hlo, double* hhi) {
    *hlo = -HUGE_VAL;
    *hhi = HUGE_VAL;
    if (!(lo < hi)) return;
    if (flags & UI_HARD_RANGE) {
        *hlo = lo;
        *hhi = hi;
        return;
    }
    if (lo >= 0.0 && !(flags & UI_SOFT_MIN)) *hlo = lo;
    if (lo == 0.0 && hi == 1.0 && !(flags & UI_SOFT_MAX)) *hhi = 1.0;
}

// v clamped to the hard range; an integer field keeps to the int range, a float one to the finite floats (a typed
// "1e40" is FLT_MAX, not inf). NaN takes the lower limit (or 0).
static inline double num_limits_clamp(double v, double hlo, double hhi, bool integer) {
    double tlo = integer ? (double)INT_MIN : -(double)FLT_MAX, thi = integer ? (double)INT_MAX : (double)FLT_MAX;
    if (hlo < tlo) hlo = tlo;
    if (hhi > thi) hhi = thi;
    if (v != v) return hlo > tlo ? hlo : (hhi < 0.0 ? hhi : 0.0);
    return v < hlo ? hlo : (v > hhi ? hhi : v);
}

// The range a drag works in: the soft one, widened to take the value the field has (and had when the drag started),
// as Blender's ui_but_range_set_soft does: a value typed past the slider doesn't jump back to it on the next drag.
static inline void num_limits_drag_range(double lo, double hi, double v, double v_start, double* dlo, double* dhi) {
    *dlo = lo;
    *dhi = hi;
    if (!(lo < hi)) return;
    if (v < *dlo) *dlo = v;
    if (v_start < *dlo) *dlo = v_start;
    if (v > *dhi) *dhi = v;
    if (v_start > *dhi) *dhi = v_start;
}

// Before the next number field: its hard range (instead of the rules), or flags for the rules (UI_HARD_RANGE...).
// Taken by the next field that asks (ImGui's DragScalar), like SetNextItemWidth.
void ui_next_hard_range(double lo, double hi);
void ui_next_limits(int flags);
// Called by ImGui's DragScalar for every field it draws: takes the next-field settings above, works out the hard
// range of this one and keeps it as the last field's (the paste of ui_clip.c clamps to it). Returns bit 1 when there
// is a lower limit, bit 2 an upper one.
int num_limits_field(double lo, double hi, int flags, double* hlo, double* hhi);
// The fields of one vector (DragScalarN): the next-field settings hold for all of them until num_limits_group(false),
// which also drops settings no field took (ui_input_new_frame calls it every frame).
void num_limits_group(bool on);
// The hard range of the last field drawn (the paste over a field, right after drawing it).
void num_limits_last(double* hlo, double* hhi);

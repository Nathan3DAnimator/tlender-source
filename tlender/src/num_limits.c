// The next-field settings and the last field's hard range (num_limits.h). Plain C without ImGui: ImGui's DragScalar
// calls num_limits_field for every field, the tests link it with ImGui to drive real fields.
#include "num_limits.h"

static struct {
    bool has_range; // ui_next_hard_range
    double lo, hi;
    int flags;      // ui_next_limits
} s_next;

static struct {
    double lo, hi;
} s_last = { -HUGE_VAL, HUGE_VAL };
static bool s_group; // num_limits_group: the next-field settings stay for every component

void ui_next_hard_range(double lo, double hi) {
    s_next.has_range = true;
    s_next.lo = lo;
    s_next.hi = hi;
}

void ui_next_limits(int flags) { s_next.flags |= flags & UI_LIMIT_FLAGS; }

int num_limits_field(double lo, double hi, int flags, double* hlo, double* hhi) {
    if (s_next.has_range) {
        *hlo = s_next.lo;
        *hhi = s_next.hi;
    } else {
        num_limits_hard(lo, hi, flags | s_next.flags, hlo, hhi);
    }
    if (!s_group) {
        s_next.has_range = false;
        s_next.flags = 0;
    }
    s_last.lo = *hlo;
    s_last.hi = *hhi;
    return (*hlo > -HUGE_VAL ? 1 : 0) | (*hhi < HUGE_VAL ? 2 : 0);
}

void num_limits_group(bool on) {
    s_group = on;
    if (!on) {
        s_next.has_range = false;
        s_next.flags = 0;
    }
}

void num_limits_last(double* hlo, double* hhi) {
    *hlo = s_last.lo;
    *hhi = s_last.hi;
}

// Blender's number field with the < > step arrows (ui_numfield.c). The step rules are inline here, without ImGui, so
// the tests check them.
#pragma once
#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

// A drag field (speed per pixel) whose arrows step by `step` (floats: <= 0 takes ui_num_step_of_format; integers: 1),
// clamped to lo..hi when lo < hi. edited: a step or the end of a drag / typed value (an undo step).
bool ui_num_float(const char* id, float* v, float speed, float step, float lo, float hi, const char* fmt, bool* edited);
bool ui_num_int(const char* id, int* v, float speed, int step, int lo, int hi, const char* fmt, bool* edited);

// The arrows' step of a float shown with fmt: one unit of the second-to-last decimal shown, as Blender's RNA steps
// relate to their precision ("%.4f" steps 0.001, "%.3f" 0.01, "%.1f" and integers 1).
static inline float ui_num_step_of_format(const char* fmt) {
    const char* p = fmt ? strchr(fmt, '%') : NULL;
    while (p && p[1] == '%') p = strchr(p + 2, '%');
    if (!p) return 0.1f;
    const char* q = p + 1;
    while (*q && strchr("-+ #0123456789", *q)) q++; // flags and width
    if (*q != '.') return 1.0f;
    int dec = (int)strtol(q + 1, NULL, 10);
    return dec <= 1 ? 1.0f : powf(10.0f, (float)-(dec - 1));
}

// One arrow click: v moved by dir steps (-1 <, +1 >), clamped to lo..hi when lo < hi; integers round to whole steps.
// lo..hi is the soft range: a value typed past it stays there (the step doesn't pull it back to the end, as a drag).
static inline double ui_num_step_value(double v, int dir, double step, double lo, double hi, bool integer) {
    if (integer && step < 1.0) step = 1.0;
    double r = v + dir * step;
    if (integer) r = floor(r + 0.5);
    if (lo < hi && v < lo) lo = v;
    if (lo < hi && v > hi) hi = v;
    if (lo < hi) r = r < lo ? lo : (r > hi ? hi : r);
    return r;
}

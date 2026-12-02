#include "ui_drag.h"

#include <math.h>
#include <string.h>

bool ui_number_drag_locks(const NumberDragProbe* p) {
    if (!p->active || !p->from_mouse || !p->uses_left_right || p->uses_all_keys || p->window_move) return false;
    if (p->text_input || !p->mouse_down) return false;
    // Half the threshold: the value already follows from the first pixels, the cursor shouldn't wander meanwhile.
    return p->drag_dist_sq > p->drag_threshold * p->drag_threshold * 0.25f;
}

float ui_corner_zone_radius(float ui_scale) { return 14.0f * ui_scale; }

void ui_select_box_rect(float ax, float ay, float bx, float by, float clip_y0, float clip_y1, float out[4]) {
    float x0 = ax < bx ? ax : bx, x1 = ax < bx ? bx : ax, y0 = ay < by ? ay : by, y1 = ay < by ? by : ay;
    if (clip_y0 < clip_y1) { // kept inside a band (the timeline's keys under its ruler)
        y0 = y0 < clip_y0 ? clip_y0 : (y0 > clip_y1 ? clip_y1 : y0);
        y1 = y1 < clip_y0 ? clip_y0 : (y1 > clip_y1 ? clip_y1 : y1);
    }
    out[0] = x0;
    out[1] = y0;
    out[2] = x1;
    out[3] = y1;
}

const float ui_pie_slots[8][2] = { { -1, 0 },          { 1, 0 },           { 0, 1 },           { 0, -1 },
                                   { -0.7071f, -0.7071f }, { 0.7071f, -0.7071f }, { -0.7071f, 0.7071f }, { 0.7071f, 0.7071f } };

int ui_pie_hover(float cx, float cy, float mx, float my, float dead, int n) {
    float dx = mx - cx, dy = my - cy, d = sqrtf(dx * dx + dy * dy);
    if (d < dead || n <= 0) return -1;
    int best = -1;
    float best_dot = -2.0f;
    for (int i = 0; i < n && i < 8; i++) {
        float dot = (dx * ui_pie_slots[i][0] + dy * ui_pie_slots[i][1]) / d;
        if (dot > best_dot) best_dot = dot, best = i;
    }
    return best;
}

float ui_precision_step(UiPrecision* p, bool dragging, bool shift, bool number) {
    if (!dragging) {
        p->dragging = false;
        return 1.0f;
    }
    if (!p->dragging) p->armed = !shift; // a new drag: Shift held from its start doesn't count (except on numbers)
    p->dragging = true;
    if (!shift) p->armed = true;
    return shift && (number || p->armed) ? UI_PRECISION_FACTOR : 1.0f;
}

float ui_nav_zoom_factor(float dx, float dy, float sensitivity, bool invert) {
    float d = dx - dy; // right and up (screen y down)
    return expf(d * 0.005f * (sensitivity > 0.0f ? sensitivity : 1.0f) * (invert ? -1.0f : 1.0f));
}

void ui_axis_zoom(float* a, float* b, float at, float factor) {
    *a = at + (*a - at) * factor;
    *b = at + (*b - at) * factor;
}

int ui_time_wheel(float* f0, float* f1, float x0, float x1, float mx, float wheel, bool ctrl, bool shift, float* rows,
                  float row_step, float min_span) {
    if (wheel == 0.0f || x1 <= x0) return 0;
    if (shift) {
        if (!rows) return 0;
        *rows -= wheel * row_step;
        return UI_TW_ROWS;
    }
    float span = *f1 - *f0;
    if (ctrl) { // up: back in time
        float d = -wheel * span * 0.1f;
        *f0 += d;
        *f1 += d;
        return UI_TW_TIME;
    }
    float at = *f0 + (mx - x0) / (x1 - x0) * span;
    float a = *f0, b = *f1;
    ui_axis_zoom(&a, &b, at, powf(0.85f, wheel));
    if (b - a < min_span) { // as close as it goes: the frame under the mouse still stays
        float t = (at - a) / (b - a);
        a = at - t * min_span;
        b = a + min_span;
    }
    *f0 = a;
    *f1 = b;
    return UI_TW_TIME;
}


// Lower-case ASCII of a UTF-8 character, accents dropped (Latin-1 letters): "Área" and "area" match. Returns the
// bytes read.
static int fold_char(const unsigned char* p, char* out) {
    if (p[0] < 0x80) {
        *out = (char)(p[0] >= 'A' && p[0] <= 'Z' ? p[0] + 32 : p[0]);
        return 1;
    }
    if (p[0] == 0xC3 && p[1] >= 0x80 && p[1] <= 0xBF) {
        static const char latin[65] = "aaaaaaaceeeeiiiidnooooo*ouuuuyts" "aaaaaaaceeeeiiiidnooooo/ouuuuyty";
        *out = latin[p[1] - 0x80];
        return 2;
    }
    int n = (p[0] & 0xE0) == 0xC0 ? 2 : ((p[0] & 0xF0) == 0xE0 ? 3 : 4);
    for (int i = 1; i < n; i++)
        if (!p[i]) return i;
    *out = '?';
    return n;
}

static void fold(const char* s, char* out, size_t cap) {
    size_t n = 0;
    const unsigned char* p = (const unsigned char*)s;
    while (*p && n + 1 < cap) {
        if (p[0] == '#' && p[1] == '#') break; // ImGui ID suffix
        p += fold_char(p, &out[n++]);
    }
    out[n] = '\0';
}

bool ui_search_match(const char* text, const char* query) {
    char t[256], q[128];
    fold(text, t, sizeof t);
    fold(query, q, sizeof q);
    // Every word of the query must appear (in any order): "princ vol" finds Principled Volume.
    for (char* w = strtok(q, " "); w; w = strtok(NULL, " "))
        if (!strstr(t, w)) return false;
    return true;
}


bool ui_query_type(char* query, size_t cap, const unsigned int* chars, int n) {
    bool changed = false;
    for (int i = 0; i < n; i++) {
        unsigned int c = chars[i];
        if (c < 32 || c == 127 || (c == ' ' && !query[0])) continue;
        char u[5] = { 0 };
        if (c < 0x80) u[0] = (char)c;
        else if (c < 0x800) u[0] = (char)(0xC0 | (c >> 6)), u[1] = (char)(0x80 | (c & 0x3F));
        else if (c < 0x10000) u[0] = (char)(0xE0 | (c >> 12)), u[1] = (char)(0x80 | ((c >> 6) & 0x3F)), u[2] = (char)(0x80 | (c & 0x3F));
        else continue;
        size_t len = strlen(query), ul = strlen(u);
        if (len + ul >= cap) break;
        memcpy(query + len, u, ul + 1);
        changed = true;
    }
    return changed;
}

bool ui_query_backspace(char* query) {
    size_t n = strlen(query);
    if (n == 0) return false;
    while (n > 0) { // a whole UTF-8 character
        n--;
        if (((unsigned char)query[n] & 0xC0) != 0x80) break;
    }
    query[n] = '\0';
    return true;
}

int ui_query_wrap(int sel, int count) { return count > 0 ? (sel % count + count) % count : 0; }

static float wrap1(float v, float lo, float hi) {
    float w = hi - lo;
    if (w <= 1.0f || (v >= lo && v < hi)) return v;
    float t = fmodf(v - lo, w);
    if (t < 0.0f) t += w;
    return lo + t;
}

void ui_wrap_point(float x, float y, const float r[4], float margin, float* ox, float* oy) {
    *ox = wrap1(x, r[0] + margin, r[2] - margin);
    *oy = wrap1(y, r[1] + margin, r[3] - margin);
}

bool ui_segment_hits_rect(float ax, float ay, float bx, float by, const float r[4]) {
    // Liang-Barsky clipping of the segment against the rectangle
    float t0 = 0.0f, t1 = 1.0f, dx = bx - ax, dy = by - ay;
    const float p[4] = { -dx, dx, -dy, dy }, q[4] = { ax - r[0], r[2] - ax, ay - r[1], r[3] - ay };
    for (int i = 0; i < 4; i++) {
        if (p[i] == 0.0f) {
            if (q[i] < 0.0f) return false;
            continue;
        }
        float t = q[i] / p[i];
        if (p[i] < 0.0f) {
            if (t > t1) return false;
            if (t > t0) t0 = t;
        } else {
            if (t < t0) return false;
            if (t < t1) t1 = t;
        }
    }
    return t0 <= t1;
}

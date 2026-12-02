// The Time Slider and the Range Slider (time_slider.h): the geometry and the keys of an interval.
#include "time_slider.h"

#include <math.h>
#include <string.h>

static int cells(int start, int end) { return end >= start ? end - start + 1 : 1; }

float ts_frame_x(float x0, float w, int start, int end, float frame) {
    return x0 + (frame - (float)start + 0.5f) * w / (float)cells(start, end);
}

float ts_x_frame(float x0, float w, int start, int end, float x) {
    if (w <= 0.0f) return (float)start;
    return (float)start + (x - x0) * (float)cells(start, end) / w - 0.5f;
}

int ts_tick_step(float w, int start, int end, float min_px) {
    float per_frame = w > 0.0f ? w / (float)cells(start, end) : 1.0f;
    static const int mult[3] = { 1, 2, 5 };
    for (int decade = 1; decade <= 100000; decade *= 10)
        for (int m = 0; m < 3; m++)
            if ((float)(mult[m] * decade) * per_frame >= min_px) return mult[m] * decade;
    return 1000000;
}

int ts_range_hit(const TimeRange* r, float x0, float w, int start, int end, float x, float handle_px) {
    if (!r->on) return TS_HIT_NONE;
    float half = w / (float)cells(start, end) * 0.5f;
    float a = ts_frame_x(x0, w, start, end, r->f0) - half, b = ts_frame_x(x0, w, start, end, r->f1) + half;
    if (x < a || x > b) return TS_HIT_NONE;
    float handle = fminf(handle_px, (b - a) / 3.0f); // a narrow interval keeps a middle
    if (x <= a + handle) return TS_HIT_LEFT;
    if (x >= b - handle) return TS_HIT_RIGHT;
    return TS_HIT_MIDDLE;
}

void ts_range_set(TimeRange* r, float a, float b) {
    a = roundf(a), b = roundf(b);
    r->on = true;
    r->f0 = a < b ? a : b;
    r->f1 = a < b ? b : a;
}

typedef struct Marks {
    int start, end, count;
    uint8_t* marks;
} Marks;

static void mark_curve(Scene* s, const AnimCurveRef* ref, void* user) {
    (void)s;
    Marks* m = user;
    for (int i = 0; i < ref->curve->count; i++) {
        int frame = (int)lroundf(ref->curve->keys[i].frame);
        if (frame < m->start || frame > m->end || m->marks[frame - m->start]) continue;
        m->marks[frame - m->start] = 1;
        m->count++;
    }
}

int ts_key_marks(Scene* s, const AnimFilter* f, int start, int end, uint8_t* marks) {
    if (end < start) return 0;
    memset(marks, 0, (size_t)(end - start + 1));
    Marks m = { start, end, 0, marks };
    anim_each_curve(s, f, mark_curve, &m);
    return m.count;
}

int ts_range_select(Scene* s, const AnimFilter* f, const TimeRange* r) {
    anim_keys_select_all(s, f, 1);
    if (!r->on) return 0;
    anim_keys_select_range(s, f, r->f0 - 0.5f, r->f1 + 0.5f, false);
    return anim_keys_selected_count(s, f);
}

bool ts_range_move(Scene* s, const AnimFilter* f, TimeRange* r, float delta) {
    if (!r->on || delta == 0.0f) return false;
    anim_keys_move_selected(s, f, delta);
    r->f0 += delta;
    r->f1 += delta;
    return true;
}

bool ts_range_scale(Scene* s, const AnimFilter* f, TimeRange* r, bool left_edge, float new_edge) {
    if (!r->on) return false;
    float pivot = left_edge ? r->f1 : r->f0, old = left_edge ? r->f0 : r->f1;
    if (fabsf(old - pivot) < 0.5f) return false; // one frame: nothing to scale
    if (left_edge && new_edge > pivot - 1.0f) new_edge = pivot - 1.0f;
    if (!left_edge && new_edge < pivot + 1.0f) new_edge = pivot + 1.0f;
    if (fabsf(new_edge - old) < 1e-6f) return false;
    anim_keys_scale_selected(s, f, pivot, (new_edge - pivot) / (old - pivot));
    if (left_edge) r->f0 = new_edge;
    else r->f1 = new_edge;
    return true;
}

void ts_range_finish(Scene* s, const AnimFilter* f, TimeRange* r) {
    anim_keys_snap_selected(s, f);
    anim_keys_merge_doubles(s, f);
    if (r->on) ts_range_set(r, r->f0, r->f1);
}

void ts_play_range(const Scene* s, int* a, int* b) {
    *a = s->use_preview ? s->preview_start : s->frame_start;
    *b = s->use_preview ? s->preview_end : s->frame_end;
    if (*b < *a) *b = *a;
}

void ts_set_play_range(Scene* s, int a, int b) {
    if (a > b) {
        int t = a;
        a = b;
        b = t;
    }
    if (a < s->frame_start) a = s->frame_start;
    if (b > s->frame_end) b = s->frame_end;
    if (a > s->frame_end) a = s->frame_end;
    if (b < a) b = a;
    s->preview_start = a;
    s->preview_end = b;
    s->use_preview = !(a == s->frame_start && b == s->frame_end); // the whole animation: no preview range
}

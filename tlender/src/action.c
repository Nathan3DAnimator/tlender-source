#include "action.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KEY_THRESH 0.01f // Blender's BEZT_BINARYSEARCH_THRESH
#define PI_F 3.14159265358979f

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------

void action_init(Action* a, const char* name) {
    memset(a, 0, sizeof *a);
    a->used = true;
    snprintf(a->name, sizeof a->name, "%s", name && name[0] ? name : "Action");
}

void action_free(Action* a) {
    for (int i = 0; i < a->curve_count; i++) fcurve_free(&a->curves[i]);
    free(a->curves);
    free(a->thumb_png);
    memset(a, 0, sizeof *a);
}

bool action_set_thumb(Action* a, const uint8_t* png, int size) {
    uint8_t* copy = NULL;
    if (png && size > 0) {
        copy = malloc((size_t)size);
        if (!copy) return false;
        memcpy(copy, png, (size_t)size);
    }
    free(a->thumb_png);
    a->thumb_png = copy;
    a->thumb_png_size = copy ? size : 0;
    a->thumb_serial++;
    return true;
}

bool action_copy(Action* dst, const Action* src) {
    *dst = *src;
    dst->curves = NULL;
    dst->curve_count = dst->curve_cap = 0;
    dst->thumb_png = NULL;
    dst->thumb_png_size = 0;
    if (src->thumb_png && src->thumb_png_size > 0 && (dst->thumb_png = malloc((size_t)src->thumb_png_size)) != NULL) {
        memcpy(dst->thumb_png, src->thumb_png, (size_t)src->thumb_png_size);
        dst->thumb_png_size = src->thumb_png_size;
    }
    if (!src->curve_count) return true;
    dst->curves = calloc((size_t)src->curve_count, sizeof *dst->curves);
    if (!dst->curves) {
        free(dst->thumb_png);
        dst->thumb_png = NULL;
        dst->thumb_png_size = 0;
        return false;
    }
    dst->curve_cap = src->curve_count;
    for (int i = 0; i < src->curve_count; i++) {
        if (!fcurve_copy(&dst->curves[i], &src->curves[i])) {
            for (int k = 0; k < i; k++) fcurve_free(&dst->curves[k]);
            free(dst->curves);
            dst->curves = NULL;
            dst->curve_cap = 0;
            return false;
        }
        dst->curve_count++;
    }
    return true;
}

void action_touch(Action* a) { a->revision++; }

static bool curve_matches(const FCurve* c, const char* bone, int channel, const char* prop) {
    if (c->channel != channel) return false;
    if (strcmp(c->bone, bone ? bone : "") != 0) return false;
    return channel != CH_PROP || strcmp(c->prop, prop ? prop : "") == 0;
}

int action_curve_index(const Action* a, const char* bone, int channel, const char* prop) {
    for (int i = 0; i < a->curve_count; i++)
        if (curve_matches(&a->curves[i], bone, channel, prop)) return i;
    return -1;
}

FCurve* action_find_curve(Action* a, const char* bone, int channel, const char* prop) {
    int i = action_curve_index(a, bone, channel, prop);
    return i >= 0 ? &a->curves[i] : NULL;
}

const FCurve* action_find_curve_c(const Action* a, const char* bone, int channel, const char* prop) {
    int i = action_curve_index(a, bone, channel, prop);
    return i >= 0 ? &a->curves[i] : NULL;
}

FCurve* action_ensure_curve(Action* a, const char* bone, int channel, const char* prop) {
    FCurve* c = action_find_curve(a, bone, channel, prop);
    if (c) return c;
    if (a->curve_count + 1 > a->curve_cap) {
        int cap = a->curve_cap ? a->curve_cap * 2 : 16;
        FCurve* n = realloc(a->curves, sizeof *n * (size_t)cap);
        if (!n) return NULL;
        a->curves = n;
        a->curve_cap = cap;
    }
    // Position: after the last curve of the same target with a lower channel (or the target's last curve), so the
    // curves of a bone stay together and in channel order; a new target goes last (the object's curves first).
    const char* b = bone ? bone : "";
    int at = a->curve_count, last_same = -1;
    for (int i = 0; i < a->curve_count; i++) {
        if (strcmp(a->curves[i].bone, b) != 0) continue;
        last_same = i;
        if (a->curves[i].channel > channel && at == a->curve_count) at = i;
    }
    if (at == a->curve_count && last_same >= 0) at = last_same + 1;
    if (at == a->curve_count && !b[0]) { // the object's own curves come before the bones'
        at = 0;
        while (at < a->curve_count && !a->curves[at].bone[0]) at++;
    }
    memmove(&a->curves[at + 1], &a->curves[at], sizeof a->curves[0] * (size_t)(a->curve_count - at));
    fcurve_init(&a->curves[at], b, channel, prop);
    a->curve_count++;
    a->revision++;
    return &a->curves[at];
}

void action_remove_curve(Action* a, int index) {
    if (index < 0 || index >= a->curve_count) return;
    fcurve_free(&a->curves[index]);
    memmove(&a->curves[index], &a->curves[index + 1], sizeof a->curves[0] * (size_t)(a->curve_count - index - 1));
    a->curve_count--;
    a->revision++;
}

void action_remove_empty_curves(Action* a) {
    for (int i = a->curve_count - 1; i >= 0; i--)
        if (a->curves[i].count == 0) action_remove_curve(a, i);
}

bool action_key_range(const Action* a, float* start, float* end) {
    bool any = false;
    float s = 0.0f, e = 0.0f;
    for (int i = 0; i < a->curve_count; i++) {
        const FCurve* c = &a->curves[i];
        if (!c->count) continue;
        float f0 = c->keys[0].frame, f1 = c->keys[c->count - 1].frame;
        if (!any || f0 < s) s = f0;
        if (!any || f1 > e) e = f1;
        any = true;
    }
    if (start) *start = s;
    if (end) *end = e;
    return any;
}

void action_clip_range(const Action* a, float* start, float* end) {
    if (a->manual_range && a->range_end > a->range_start) {
        *start = a->range_start;
        *end = a->range_end;
        return;
    }
    if (!action_key_range(a, start, end)) *start = *end = 1.0f;
}

void action_rename_bone(Action* a, const char* from, const char* to) {
    for (int i = 0; i < a->curve_count; i++)
        if (from[0] && strcmp(a->curves[i].bone, from) == 0) snprintf(a->curves[i].bone, sizeof a->curves[i].bone, "%s", to);
    a->revision++;
}

int action_key_count(const Action* a) {
    int n = 0;
    for (int i = 0; i < a->curve_count; i++) n += a->curves[i].count;
    return n;
}

// ---------------------------------------------------------------------------
// Curves
// ---------------------------------------------------------------------------

void fcurve_init(FCurve* c, const char* bone, int channel, const char* prop) {
    memset(c, 0, sizeof *c);
    snprintf(c->bone, sizeof c->bone, "%s", bone ? bone : "");
    snprintf(c->prop, sizeof c->prop, "%s", channel == CH_PROP && prop ? prop : "");
    c->channel = channel;
    c->noise_scale = 1.0f;
}

void fcurve_free(FCurve* c) {
    free(c->keys);
    c->keys = NULL;
    c->count = c->cap = 0;
}

bool fcurve_copy(FCurve* dst, const FCurve* src) {
    *dst = *src;
    dst->keys = NULL;
    dst->cap = 0;
    if (!src->count) return true;
    dst->keys = malloc(sizeof *dst->keys * (size_t)src->count);
    if (!dst->keys) {
        dst->count = 0;
        return false;
    }
    memcpy(dst->keys, src->keys, sizeof *dst->keys * (size_t)src->count);
    dst->cap = src->count;
    return true;
}

float anim_channel_default(int channel) {
    return (channel >= CH_SCALE_X && channel <= CH_SCALE_Z) || channel == CH_ROT_W ? 1.0f : 0.0f;
}

int fcurve_find_key(const FCurve* c, float frame) {
    int lo = 0, hi = c->count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        float f = c->keys[mid].frame;
        if (fabsf(f - frame) < KEY_THRESH) return mid;
        if (f < frame) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

int fcurve_key_before(const FCurve* c, float frame) {
    int lo = 0, hi = c->count - 1, r = -1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (c->keys[mid].frame <= frame + KEY_THRESH * 0.5f) {
            r = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return r;
}

static void key_defaults(BezKey* k, float frame, float value, int interp, int type) {
    memset(k, 0, sizeof *k);
    k->frame = frame;
    k->value = value;
    k->lx = frame - 1.0f; // Blender's new key: handles one frame away, flat
    k->ly = value;
    k->rx = frame + 1.0f;
    k->ry = value;
    k->interp = (uint8_t)interp;
    k->easing = EASE_AUTO;
    k->hl = k->hr = HANDLE_AUTO_CLAMPED;
    k->type = (uint8_t)type;
    k->back = 1.70158f;
    k->amplitude = 0.8f;
    k->period = 4.1f;
}

int fcurve_insert_ex(FCurve* c, float frame, float value, int interp, int key_type) {
    int i = fcurve_find_key(c, frame);
    if (i >= 0) {
        BezKey* k = &c->keys[i];
        float dy = value - k->value;
        k->value = value;
        k->ly += dy; // free handles move with the key
        k->ry += dy;
        fcurve_handles_recalc(c);
        return i;
    }
    if (c->count + 1 > c->cap) {
        int cap = c->cap ? c->cap * 2 : 8;
        BezKey* n = realloc(c->keys, sizeof *n * (size_t)cap);
        if (!n) return -1;
        c->keys = n;
        c->cap = cap;
    }
    i = fcurve_key_before(c, frame) + 1;
    memmove(&c->keys[i + 1], &c->keys[i], sizeof c->keys[0] * (size_t)(c->count - i));
    key_defaults(&c->keys[i], frame, value, interp, key_type);
    c->count++;
    fcurve_handles_recalc(c);
    return i;
}

int fcurve_insert(FCurve* c, float frame, float value) {
    return fcurve_insert_ex(c, frame, value, INTERP_BEZIER, KEYTYPE_KEYFRAME);
}

void fcurve_delete_key(FCurve* c, int index) {
    if (index < 0 || index >= c->count) return;
    memmove(&c->keys[index], &c->keys[index + 1], sizeof c->keys[0] * (size_t)(c->count - index - 1));
    c->count--;
    fcurve_handles_recalc(c);
}

int fcurve_delete_selected(FCurve* c) {
    int w = 0, removed = 0;
    for (int i = 0; i < c->count; i++) {
        if (c->keys[i].select & KEY_SEL) {
            removed++;
            continue;
        }
        c->keys[w++] = c->keys[i];
    }
    c->count = w;
    if (removed) fcurve_handles_recalc(c);
    return removed;
}

// Insertion sort is stable: keys on one frame keep their order in the array.
static void sort_keys(FCurve* c) {
    for (int a = 1; a < c->count; a++) {
        BezKey k = c->keys[a];
        int b = a - 1;
        while (b >= 0 && c->keys[b].frame > k.frame + KEY_THRESH) {
            c->keys[b + 1] = c->keys[b];
            b--;
        }
        c->keys[b + 1] = k;
    }
}

void fcurve_sort(FCurve* c) {
    sort_keys(c);
    // Of keys on one frame one stays: the selected one (the key moved there replaces the one that was there, as in
    // Blender), else the later in the array
    int w = 0;
    for (int i = 0; i < c->count; i++) {
        if (w > 0 && fabsf(c->keys[w - 1].frame - c->keys[i].frame) < KEY_THRESH) {
            uint8_t sel = c->keys[w - 1].select | c->keys[i].select;
            bool keep_first = (c->keys[w - 1].select & KEY_SEL) && !(c->keys[i].select & KEY_SEL);
            if (!keep_first) c->keys[w - 1] = c->keys[i];
            c->keys[w - 1].select = sel;
            continue;
        }
        c->keys[w++] = c->keys[i];
    }
    c->count = w;
    fcurve_handles_recalc(c);
}

void fcurve_sort_keep(FCurve* c) {
    sort_keys(c);
    fcurve_handles_recalc(c);
}

static bool is_auto(int h) { return h == HANDLE_AUTO || h == HANDLE_AUTO_CLAMPED; }
// Handles the curve computes (dragging one by hand makes the key Aligned)
static bool is_computed(int h) { return is_auto(h) || h == HANDLE_PLATEAU; }

// The Plateau tangent of a key (HANDLE_PLATEAU): slope 0 at a peak, a valley, next to a hold and at the ends of the
// curve; else the slope from the previous to the next key, limited to three times the gentler of the two segments'
// slopes (the Fritsch-Carlson bound of monotone cubics), so the curve stays between the keys' values. The handles
// sit at one third of each segment.
static void plateau_handles(BezKey* k, const BezKey* prev, const BezKey* next) {
    float m = 0.0f;
    if (prev && next) {
        float da = k->frame - prev->frame, db = next->frame - k->frame;
        if (da > 0.0f && db > 0.0f) {
            float s0 = (k->value - prev->value) / da, s1 = (next->value - k->value) / db;
            if (s0 * s1 > 0.0f) {
                m = (next->value - prev->value) / (da + db);
                float lim = 3.0f * fminf(fabsf(s0), fabsf(s1));
                if (fabsf(m) > lim) m = m < 0.0f ? -lim : lim;
            }
        }
    }
    float da = prev ? k->frame - prev->frame : (next ? next->frame - k->frame : 3.0f);
    float db = next ? next->frame - k->frame : da;
    if (da <= 0.0f) da = 3.0f;
    if (db <= 0.0f) db = 3.0f;
    if (k->hl == HANDLE_PLATEAU) {
        k->lx = k->frame - da / 3.0f;
        k->ly = k->value - m * da / 3.0f;
    }
    if (k->hr == HANDLE_PLATEAU) {
        k->rx = k->frame + db / 3.0f;
        k->ry = k->value + m * db / 3.0f;
    }
}
static bool is_cyclic(int e) { return e == EXTRAP_CYCLE || e == EXTRAP_CYCLE_OFFSET || e == EXTRAP_PINGPONG; }

// Blender's calchandleNurb_intern for F-curves (x distances, auto handles at the average slope, auto clamped ones
// flat at extremes and never past the neighbors' values).
static void key_handles(BezKey* k, const BezKey* prev, const BezKey* next) {
    if (k->hl == HANDLE_FREE && k->hr == HANDLE_FREE) return;
    if (k->hl == HANDLE_PLATEAU || k->hr == HANDLE_PLATEAU) plateau_handles(k, prev, next);
    float p2x = k->frame, p2y = k->value, p1x, p1y, p3x, p3y;
    if (prev) {
        p1x = prev->frame;
        p1y = prev->value;
    } else {
        p1x = 2.0f * p2x - next->frame;
        p1y = 2.0f * p2y - next->value;
    }
    if (next) {
        p3x = next->frame;
        p3y = next->value;
    } else {
        p3x = 2.0f * p2x - p1x;
        p3y = 2.0f * p2y - p1y;
    }
    float dax = p2x - p1x, day = p2y - p1y, dbx = p3x - p2x, dby = p3y - p2y;
    float len_a = dax, len_b = dbx;
    if (len_a == 0.0f) len_a = 1.0f;
    if (len_b == 0.0f) len_b = 1.0f;
    float h1x = k->lx, h1y = k->ly, h2x = k->rx, h2y = k->ry;
    bool auto1 = is_auto(k->hl), auto2 = is_auto(k->hr);
    if (auto1 || auto2) {
        float tx = dbx / len_b + dax / len_a, ty = dby / len_b + day / len_a;
        float len = tx * 2.5614f;
        if (len != 0.0f) {
            bool left_violate = false, right_violate = false;
            if (len_a > 5.0f * len_b) len_a = 5.0f * len_b;
            if (len_b > 5.0f * len_a) len_b = 5.0f * len_a;
            if (auto1) {
                float la = len_a / len;
                h1x = p2x - tx * la;
                h1y = p2y - ty * la;
                if (k->hl == HANDLE_AUTO_CLAMPED && prev && next) {
                    float y1 = prev->value - p2y, y2 = next->value - p2y;
                    if ((y1 <= 0.0f && y2 <= 0.0f) || (y1 >= 0.0f && y2 >= 0.0f)) {
                        h1y = p2y;
                    } else if (y1 <= 0.0f) {
                        if (prev->value > h1y) {
                            h1y = prev->value;
                            left_violate = true;
                        }
                    } else if (prev->value < h1y) {
                        h1y = prev->value;
                        left_violate = true;
                    }
                }
            }
            if (auto2) {
                float lb = len_b / len;
                h2x = p2x + tx * lb;
                h2y = p2y + ty * lb;
                if (k->hr == HANDLE_AUTO_CLAMPED && prev && next) {
                    float y1 = prev->value - p2y, y2 = next->value - p2y;
                    if ((y1 <= 0.0f && y2 <= 0.0f) || (y1 >= 0.0f && y2 >= 0.0f)) {
                        h2y = p2y;
                    } else if (y1 <= 0.0f) {
                        if (next->value < h2y) {
                            h2y = next->value;
                            right_violate = true;
                        }
                    } else if (next->value > h2y) {
                        h2y = next->value;
                        right_violate = true;
                    }
                }
            }
            if (left_violate || right_violate) { // the other handle stays in line
                float ax = h1x - p2x, ay = h1y - p2y, bx = p2x - h2x, by = p2y - h2y;
                float la = sqrtf(ax * ax + ay * ay), lb = sqrtf(bx * bx + by * by);
                if (left_violate && la > 1e-12f) {
                    h2x = p2x - ax / la * lb;
                    h2y = p2y - ay / la * lb;
                } else if (lb > 1e-12f) {
                    h1x = p2x + bx / lb * la;
                    h1y = p2y + by / lb * la;
                }
            }
        }
    }
    if (k->hl == HANDLE_VECTOR) {
        h1x = p2x - dax / 3.0f;
        h1y = p2y - day / 3.0f;
    }
    if (k->hr == HANDLE_VECTOR) {
        h2x = p2x + dbx / 3.0f;
        h2y = p2y + dby / 3.0f;
    }
    // Aligned handles stay in line with the other one, each keeping its length.
    if (k->hl == HANDLE_ALIGNED || k->hr == HANDLE_ALIGNED) {
        float ax = h1x - p2x, ay = h1y - p2y, bx = h2x - p2x, by = h2y - p2y;
        float la = sqrtf(ax * ax + ay * ay), lb = sqrtf(bx * bx + by * by);
        bool lead_left = k->hr == HANDLE_ALIGNED && (k->hl != HANDLE_ALIGNED || (k->select & KEY_SEL_LEFT));
        if (lead_left && la > 1e-12f) {
            h2x = p2x - ax / la * lb;
            h2y = p2y - ay / la * lb;
        } else if (k->hl == HANDLE_ALIGNED && lb > 1e-12f) {
            h1x = p2x - bx / lb * la;
            h1y = p2y - by / lb * la;
        }
    }
    k->lx = h1x;
    k->ly = h1y;
    k->rx = h2x;
    k->ry = h2y;
}

void fcurve_handles_recalc(FCurve* c) {
    int n = c->count;
    if (n == 0) return;
    if (n == 1) {
        BezKey* k = &c->keys[0];
        if (is_computed(k->hl)) {
            k->lx = k->frame - 1.0f;
            k->ly = k->value;
        }
        if (is_computed(k->hr)) {
            k->rx = k->frame + 1.0f;
            k->ry = k->value;
        }
        return;
    }
    // A cycle shows the last key before the first (and the first after the last), shifted by the period (and by the
    // value change with offset), like Blender's cycle-aware handles.
    bool cyc_pre = is_cyclic(c->pre), cyc_post = is_cyclic(c->post);
    float period = c->keys[n - 1].frame - c->keys[0].frame;
    BezKey before = c->keys[n - 2], after = c->keys[1];
    if (period > 0.0f) {
        float dv = c->keys[n - 1].value - c->keys[0].value;
        before.frame -= period;
        before.value -= c->pre == EXTRAP_CYCLE_OFFSET ? dv : 0.0f;
        after.frame += period;
        after.value += c->post == EXTRAP_CYCLE_OFFSET ? dv : 0.0f;
    }
    for (int i = 0; i < n; i++) {
        BezKey* k = &c->keys[i];
        const BezKey* prev = i > 0 ? &c->keys[i - 1] : (cyc_pre && period > 0.0f ? &before : NULL);
        const BezKey* next = i < n - 1 ? &c->keys[i + 1] : (cyc_post && period > 0.0f ? &after : NULL);
        if (!prev && !next) continue;
        key_handles(k, prev, next);
        // Automatic ease in and out: the ends of a curve that holds its value are flat (Blender).
        if (is_auto(k->hl) && is_auto(k->hr) &&
            ((i == 0 && c->pre == EXTRAP_CONSTANT) || (i == n - 1 && c->post == EXTRAP_CONSTANT)))
            k->ly = k->ry = k->value;
    }
}

// --- Evaluation ----------------------------------------------------------------------------------------------------

static float bezier1(float a, float b, float c, float d, float t) {
    float u = 1.0f - t;
    return u * u * u * a + 3.0f * u * u * t * b + 3.0f * u * t * t * c + t * t * t * d;
}

static float bezier1_d(float a, float b, float c, float d, float t) {
    float u = 1.0f - t;
    return 3.0f * u * u * (b - a) + 6.0f * u * t * (c - b) + 3.0f * t * t * (d - c);
}

// Blender's BKE_fcurve_correct_bezpart: a handle longer (in time) than its segment is scaled down to the segment.
void bezpart_correct(float x0, float y0, float* x1, float* y1, float* x2, float* y2, float x3, float y3) {
    float h1x = x0 - *x1, h1y = y0 - *y1, h2x = x3 - *x2, h2y = y3 - *y2;
    float len = x3 - x0, len1 = fabsf(h1x), len2 = fabsf(h2x);
    if (len1 + len2 == 0.0f) return;
    if (len1 > len) {
        float fac = len / len1;
        *x1 = x0 - fac * h1x;
        *y1 = y0 - fac * h1y;
    }
    if (len2 > len) {
        float fac = len / len2;
        *x2 = x3 - fac * h2x;
        *y2 = y3 - fac * h2y;
    }
}

// Value of the Bezier segment between keys k0 and k1 at frame (Blender's correct_bezpart and findzero).
static float eval_bezier(const BezKey* k0, const BezKey* k1, float frame) {
    float x0 = k0->frame, y0 = k0->value, x1 = k0->rx, y1 = k0->ry, x2 = k1->lx, y2 = k1->ly, x3 = k1->frame,
          y3 = k1->value;
    // A handle that reaches past the other key is shortened to it (Blender's BKE_fcurve_correct_bezpart since 2.92: each
    // handle on its own; the two together may still cross, a driver's mapping curve of the FNAF rigs of NovaBandit)
    float len = x3 - x0;
    bezpart_correct(x0, y0, &x1, &y1, &x2, &y2, x3, y3);
    // Solve x(t) = frame: the first span of t where x crosses the frame (the curve may turn back when the handles cross),
    // then Newton steps kept inside that shrinking bracket.
    float lo = 0.0f, hi = 1.0f;
    for (int k = 1; k <= 16; k++) {
        float tk = (float)k / 16.0f;
        if (bezier1(x0, x1, x2, x3, tk) >= frame) {
            lo = (float)(k - 1) / 16.0f;
            hi = tk;
            break;
        }
    }
    float t = len > 0.0f ? (frame - x0) / len : 0.0f;
    t = t < lo ? lo : (t > hi ? hi : t);
    for (int it = 0; it < 24; it++) {
        float x = bezier1(x0, x1, x2, x3, t) - frame;
        if (fabsf(x) < 1e-6f) break;
        if (x > 0.0f) hi = t;
        else lo = t;
        float dx = bezier1_d(x0, x1, x2, x3, t);
        float nt = dx != 0.0f ? t - x / dx : -1.0f;
        t = (nt > lo && nt < hi) ? nt : 0.5f * (lo + hi);
    }
    return bezier1(y0, y1, y2, y3, t);
}

static float eval_segment(const BezKey* k0, const BezKey* k1, float frame, int interp) {
    float duration = k1->frame - k0->frame;
    if (duration <= 0.0f) return k0->value;
    switch (interp) {
    case INTERP_CONSTANT: return k0->value;
    case INTERP_LINEAR: return k0->value + (k1->value - k0->value) * (frame - k0->frame) / duration;
    case INTERP_BEZIER: return eval_bezier(k0, k1, frame);
    default:
        return anim_ease(interp, k0->easing, frame - k0->frame, k0->value, k1->value - k0->value, duration, k0->back,
                         k0->amplitude, k0->period);
    }
}

// Inside the keyed range, or extrapolated constant / linear.
static float eval_raw(const FCurve* c, float frame, bool stepped) {
    const BezKey* first = &c->keys[0];
    const BezKey* last = &c->keys[c->count - 1];
    if (frame <= first->frame) {
        if (c->pre != EXTRAP_LINEAR || c->count == 1 && first->interp != INTERP_BEZIER) return first->value;
        if (first->interp == INTERP_BEZIER && !stepped) {
            float dx = first->frame - first->lx;
            return dx != 0.0f ? first->value - (first->value - first->ly) / dx * (first->frame - frame) : first->value;
        }
        if (c->count == 1) return first->value;
        float dx = c->keys[1].frame - first->frame;
        return dx != 0.0f ? first->value - (c->keys[1].value - first->value) / dx * (first->frame - frame) : first->value;
    }
    if (frame >= last->frame) {
        if (c->post != EXTRAP_LINEAR || c->count == 1 && last->interp != INTERP_BEZIER) return last->value;
        if (last->interp == INTERP_BEZIER && !stepped) {
            float dx = last->rx - last->frame;
            return dx != 0.0f ? last->value + (last->ry - last->value) / dx * (frame - last->frame) : last->value;
        }
        if (c->count == 1) return last->value;
        const BezKey* p = &c->keys[c->count - 2];
        float dx = last->frame - p->frame;
        return dx != 0.0f ? last->value + (last->value - p->value) / dx * (frame - last->frame) : last->value;
    }
    // On a key only within 0.0001 of it (Blender's fcurve_eval_keyframes_interpolate: BEZT_BINARYSEARCH_THRESH, the 0.01
    // of fcurve_key_before, is for inserting keys). With 0.005, a driver's mapping curve read at 0.9975 gave the next
    // key's value: a "switch" bone of the FNAF 2 rigs (location*5 at 0.1995) hid the balloon Blender still shows.
    const float on_key = 0.0001f;
    int i = -1;
    for (int lo = 0, hi = c->count - 1; lo <= hi;) {
        int mid = (lo + hi) / 2;
        if (c->keys[mid].frame <= frame) i = mid, lo = mid + 1;
        else hi = mid - 1;
    }
    if (i >= 0 && frame - c->keys[i].frame <= on_key) return c->keys[i].value;
    if (i + 1 < c->count && c->keys[i + 1].frame - frame <= on_key) return c->keys[i + 1].value;
    if (i < 0) i = 0;
    if (i >= c->count - 1) return last->value;
    return eval_segment(&c->keys[i], &c->keys[i + 1], frame, stepped ? INTERP_CONSTANT : c->keys[i].interp);
}

// Smooth 1D gradient noise in [-0.5, 0.5].
static float hash1(int i) {
    uint32_t h = (uint32_t)i * 0x9E3779B1u;
    h ^= h >> 15;
    h *= 0x85EBCA77u;
    h ^= h >> 13;
    return (float)(h & 0xFFFFFF) / (float)0xFFFFFF * 2.0f - 1.0f;
}

static float noise1(float x) {
    int i = (int)floorf(x);
    float f = x - (float)i;
    float g0 = hash1(i) * f, g1 = hash1(i + 1) * (f - 1.0f);
    float u = f * f * (3.0f - 2.0f * f);
    return (g0 + (g1 - g0) * u) * 1.0f; // gradient noise peaks near +-0.5
}

static float eval_curve(const FCurve* c, float frame, bool stepped) {
    if (c->count == 0) return anim_channel_default(c->channel);
    float v;
    const BezKey* first = &c->keys[0];
    const BezKey* last = &c->keys[c->count - 1];
    int mode = frame < first->frame ? c->pre : (frame > last->frame ? c->post : EXTRAP_CONSTANT);
    float period = last->frame - first->frame;
    if (is_cyclic(mode) && c->count >= 2 && period > 0.0f) {
        float cycles = floorf((frame - first->frame) / period);
        float t = frame - first->frame - cycles * period;
        if (mode == EXTRAP_PINGPONG && ((long long)cycles & 1)) t = period - t;
        v = eval_raw(c, first->frame + t, stepped);
        if (mode == EXTRAP_CYCLE_OFFSET) v += cycles * (last->value - first->value);
    } else {
        v = eval_raw(c, frame, stepped);
    }
    if (c->noise_strength != 0.0f) {
        float scale = c->noise_scale > 1e-4f ? c->noise_scale : 1e-4f;
        v += c->noise_strength * noise1(frame / scale + c->noise_phase * 37.0f);
    }
    return v;
}

float fcurve_eval(const FCurve* c, float frame) { return eval_curve(c, frame, false); }
float fcurve_eval_stepped(const FCurve* c, float frame) { return eval_curve(c, frame, true); }

// ---------------------------------------------------------------------------
// Easing (Robert Penner's equations, as in Blender)
// ---------------------------------------------------------------------------

static float bounce_out(float t, float b, float c, float d) {
    t /= d;
    if (t < 1.0f / 2.75f) return c * (7.5625f * t * t) + b;
    if (t < 2.0f / 2.75f) {
        t -= 1.5f / 2.75f;
        return c * (7.5625f * t * t + 0.75f) + b;
    }
    if (t < 2.5f / 2.75f) {
        t -= 2.25f / 2.75f;
        return c * (7.5625f * t * t + 0.9375f) + b;
    }
    t -= 2.625f / 2.75f;
    return c * (7.5625f * t * t + 0.984375f) + b;
}

static float elastic(int mode, float t, float b, float c, float d, float a, float p) {
    if (t <= 0.0f) return b;
    if (mode == EASE_IN_OUT) {
        t /= d * 0.5f;
        if (t >= 2.0f) return b + c;
    } else {
        t /= d;
        if (t >= 1.0f) return b + c;
    }
    if (p <= 0.0f) p = d * (mode == EASE_IN_OUT ? 0.45f : 0.3f);
    float s;
    if (a <= 0.0f || a < fabsf(c)) {
        a = c;
        s = p / 4.0f;
    } else {
        s = p / (2.0f * PI_F) * asinf(c / a);
    }
    if (mode == EASE_IN) {
        t -= 1.0f;
        return -(a * powf(2.0f, 10.0f * t) * sinf((t * d - s) * (2.0f * PI_F) / p)) + b;
    }
    if (mode == EASE_OUT) return a * powf(2.0f, -10.0f * t) * sinf((t * d - s) * (2.0f * PI_F) / p) + c + b;
    if (t < 1.0f) {
        t -= 1.0f;
        return -0.5f * (a * powf(2.0f, 10.0f * t) * sinf((t * d - s) * (2.0f * PI_F) / p)) + b;
    }
    t -= 1.0f;
    return a * powf(2.0f, -10.0f * t) * sinf((t * d - s) * (2.0f * PI_F) / p) * 0.5f + c + b;
}

float anim_ease(int interp, int easing, float t, float b, float c, float d, float s, float amplitude, float period) {
    if (d <= 0.0f) return b + c;
    int mode = easing;
    if (mode == EASE_AUTO) mode = (interp == INTERP_BACK || interp == INTERP_BOUNCE || interp == INTERP_ELASTIC) ? EASE_OUT : EASE_IN;
    switch (interp) {
    case INTERP_BACK:
        if (mode == EASE_IN) {
            t /= d;
            return c * t * t * ((s + 1.0f) * t - s) + b;
        }
        if (mode == EASE_OUT) {
            t = t / d - 1.0f;
            return c * (t * t * ((s + 1.0f) * t + s) + 1.0f) + b;
        }
        s *= 1.525f;
        t /= d * 0.5f;
        if (t < 1.0f) return c * 0.5f * (t * t * ((s + 1.0f) * t - s)) + b;
        t -= 2.0f;
        return c * 0.5f * (t * t * ((s + 1.0f) * t + s) + 2.0f) + b;
    case INTERP_BOUNCE:
        if (mode == EASE_OUT) return bounce_out(t, b, c, d);
        if (mode == EASE_IN) return c - bounce_out(d - t, 0.0f, c, d) + b;
        if (t < d * 0.5f) return (c - bounce_out(d - t * 2.0f, 0.0f, c, d)) * 0.5f + b;
        return bounce_out(t * 2.0f - d, 0.0f, c, d) * 0.5f + c * 0.5f + b;
    case INTERP_ELASTIC: return elastic(mode, t, b, c, d, amplitude, period);
    case INTERP_CIRC:
        if (mode == EASE_IN) {
            t /= d;
            return -c * (sqrtf(fmaxf(0.0f, 1.0f - t * t)) - 1.0f) + b;
        }
        if (mode == EASE_OUT) {
            t = t / d - 1.0f;
            return c * sqrtf(fmaxf(0.0f, 1.0f - t * t)) + b;
        }
        t /= d * 0.5f;
        if (t < 1.0f) return -c * 0.5f * (sqrtf(fmaxf(0.0f, 1.0f - t * t)) - 1.0f) + b;
        t -= 2.0f;
        return c * 0.5f * (sqrtf(fmaxf(0.0f, 1.0f - t * t)) + 1.0f) + b;
    case INTERP_EXPO:
        if (mode == EASE_IN) return t <= 0.0f ? b : c * powf(2.0f, 10.0f * (t / d - 1.0f)) + b;
        if (mode == EASE_OUT) return t >= d ? b + c : c * (-powf(2.0f, -10.0f * t / d) + 1.0f) + b;
        if (t <= 0.0f) return b;
        if (t >= d) return b + c;
        t /= d * 0.5f;
        if (t < 1.0f) return c * 0.5f * powf(2.0f, 10.0f * (t - 1.0f)) + b;
        t -= 1.0f;
        return c * 0.5f * (-powf(2.0f, -10.0f * t) + 2.0f) + b;
    case INTERP_SINE:
        if (mode == EASE_IN) return -c * cosf(t / d * (PI_F / 2.0f)) + c + b;
        if (mode == EASE_OUT) return c * sinf(t / d * (PI_F / 2.0f)) + b;
        return -c * 0.5f * (cosf(PI_F * t / d) - 1.0f) + b;
    default: { // polynomial: quad 2, cubic 3, quart 4, quint 5
        int pw = interp == INTERP_QUAD ? 2 : interp == INTERP_CUBIC ? 3 : interp == INTERP_QUART ? 4 : 5;
        float x = t / d;
        if (mode == EASE_IN) return c * powf(x, (float)pw) + b;
        if (mode == EASE_OUT) {
            float u = 1.0f - x;
            return c * (1.0f - powf(u, (float)pw)) + b;
        }
        if (x < 0.5f) return c * 0.5f * powf(2.0f * x, (float)pw) + b;
        return c * (1.0f - 0.5f * powf(2.0f - 2.0f * x, (float)pw)) + b;
    }
    }
}

// ---------------------------------------------------------------------------
// Curve tools
// ---------------------------------------------------------------------------

bool fcurve_has_selected(const FCurve* c) {
    for (int i = 0; i < c->count; i++)
        if (c->keys[i].select & KEY_SEL_ANY) return true;
    return false;
}

void fcurve_select_all(FCurve* c, bool select) {
    for (int i = 0; i < c->count; i++) c->keys[i].select = select ? KEY_SEL : 0;
}

int fcurve_euler_filter(FCurve* c) {
    if (c->channel < CH_ROT_X || c->channel > CH_ROT_Z || c->bone[0]) return 0; // object Euler curves only
    int fixed = 0;
    for (int i = 1; i < c->count; i++) {
        float prev = c->keys[i - 1].value, v = c->keys[i].value;
        float turns = roundf((prev - v) / (2.0f * PI_F));
        if (turns == 0.0f) continue;
        float d = turns * 2.0f * PI_F;
        c->keys[i].value += d;
        c->keys[i].ly += d;
        c->keys[i].ry += d;
        fixed++;
    }
    if (fixed) fcurve_handles_recalc(c);
    return fixed;
}

// Largest difference between the curve and the curve without key i, sampled over the segments around it.
static float removal_error(FCurve* c, int i) {
    if (c->count <= 2 || i == 0 || i == c->count - 1) return INFINITY;
    float f0 = c->keys[i - 1].frame, f1 = c->keys[i + 1].frame;
    enum { SAMPLES = 24 };
    float before[SAMPLES + 1];
    for (int s = 0; s <= SAMPLES; s++) before[s] = fcurve_eval(c, f0 + (f1 - f0) * s / SAMPLES);
    FCurve tmp;
    if (!fcurve_copy(&tmp, c)) return INFINITY;
    tmp.noise_strength = 0.0f;
    fcurve_delete_key(&tmp, i);
    float err = 0.0f;
    for (int s = 0; s <= SAMPLES; s++)
        err = fmaxf(err, fabsf(fcurve_eval(&tmp, f0 + (f1 - f0) * s / SAMPLES) - before[s] + 0.0f));
    fcurve_free(&tmp);
    return err;
}

int fcurve_clean(FCurve* c, float threshold, bool selected_only) {
    int removed = 0;
    float saved = c->noise_strength;
    c->noise_strength = 0.0f;
    for (int i = c->count - 2; i >= 1; i--) {
        if (selected_only && !(c->keys[i].select & KEY_SEL)) continue;
        if (removal_error(c, i) <= threshold) {
            fcurve_delete_key(c, i);
            removed++;
        }
    }
    // Two keys holding the same value: one is enough (Blender's clean also reduces a flat curve to one key).
    if (c->count == 2 && fabsf(c->keys[0].value - c->keys[1].value) <= threshold &&
        (!selected_only || (c->keys[1].select & KEY_SEL))) {
        fcurve_delete_key(c, 1);
        removed++;
    }
    c->noise_strength = saved;
    return removed;
}

void fcurve_smooth(FCurve* c, float factor) {
    if (c->count < 3) return;
    float* v = malloc(sizeof *v * (size_t)c->count);
    if (!v) return;
    for (int i = 0; i < c->count; i++) v[i] = c->keys[i].value;
    for (int i = 1; i < c->count - 1; i++) {
        if (!(c->keys[i].select & KEY_SEL)) continue;
        float avg = 0.25f * v[i - 1] + 0.5f * v[i] + 0.25f * v[i + 1];
        float nv = v[i] + (avg - v[i]) * factor, d = nv - c->keys[i].value;
        c->keys[i].value = nv;
        c->keys[i].ly += d;
        c->keys[i].ry += d;
    }
    free(v);
    fcurve_handles_recalc(c);
}

int fcurve_decimate(FCurve* c, float ratio) {
    int selected = 0;
    for (int i = 1; i < c->count - 1; i++) selected += (c->keys[i].select & KEY_SEL) ? 1 : 0;
    int target = (int)ceilf(selected * (ratio < 0.0f ? 0.0f : ratio > 1.0f ? 1.0f : ratio));
    int removed = 0;
    float saved = c->noise_strength;
    c->noise_strength = 0.0f;
    while (selected - removed > target) {
        int best = -1;
        float best_err = INFINITY;
        for (int i = 1; i < c->count - 1; i++) {
            if (!(c->keys[i].select & KEY_SEL)) continue;
            float e = removal_error(c, i);
            if (e < best_err) {
                best_err = e;
                best = i;
            }
        }
        if (best < 0) break;
        fcurve_delete_key(c, best);
        removed++;
    }
    c->noise_strength = saved;
    return removed;
}

void fcurve_translate_selected(FCurve* c, float dframe, float dvalue) {
    bool moved_key = false;
    for (int i = 0; i < c->count; i++) {
        BezKey* k = &c->keys[i];
        if (k->select & KEY_SEL) {
            k->frame += dframe;
            k->value += dvalue;
            k->lx += dframe;
            k->ly += dvalue;
            k->rx += dframe;
            k->ry += dvalue;
            moved_key = true;
            continue;
        }
        // A handle dragged alone becomes free-ish: auto handles turn aligned (Blender does the same).
        if (k->select & KEY_SEL_LEFT) {
            k->lx = fminf(k->lx + dframe, k->frame);
            k->ly += dvalue;
            if (is_computed(k->hl)) k->hl = k->hr = HANDLE_ALIGNED;
            if (k->hl == HANDLE_VECTOR) k->hl = HANDLE_FREE;
        }
        if (k->select & KEY_SEL_RIGHT) {
            k->rx = fmaxf(k->rx + dframe, k->frame);
            k->ry += dvalue;
            if (is_computed(k->hr)) k->hl = k->hr = HANDLE_ALIGNED;
            if (k->hr == HANDLE_VECTOR) k->hr = HANDLE_FREE;
        }
    }
    if (moved_key) fcurve_sort_keep(c); // merged when the drag ends
    else fcurve_handles_recalc(c);
}

void fcurve_tween_selected(FCurve* c, float factor) {
    int i = 0;
    while (i < c->count) {
        if (!(c->keys[i].select & KEY_SEL)) {
            i++;
            continue;
        }
        int a = i;
        while (i < c->count && (c->keys[i].select & KEY_SEL)) i++;
        int prev = a - 1, next = i; // the unselected keys around the run
        if (prev < 0 && next >= c->count) break;
        float pv = prev >= 0 ? c->keys[prev].value : c->keys[next].value;
        float nv = next < c->count ? c->keys[next].value : c->keys[prev].value;
        float v = pv + (nv - pv) * factor;
        for (int k = a; k < i; k++) {
            float d = v - c->keys[k].value;
            c->keys[k].value = v;
            c->keys[k].ly += d;
            c->keys[k].ry += d;
        }
    }
    fcurve_handles_recalc(c);
}

void fcurve_set_handles_selected(FCurve* c, int type) {
    for (int i = 0; i < c->count; i++) {
        BezKey* k = &c->keys[i];
        if (k->select & (KEY_SEL | KEY_SEL_LEFT)) k->hl = (uint8_t)type;
        if (k->select & (KEY_SEL | KEY_SEL_RIGHT)) k->hr = (uint8_t)type;
    }
    fcurve_handles_recalc(c);
}

void fcurve_set_interp_selected(FCurve* c, int interp) {
    for (int i = 0; i < c->count; i++)
        if (c->keys[i].select & KEY_SEL) c->keys[i].interp = (uint8_t)interp;
}

void fcurve_set_easing_selected(FCurve* c, int easing) {
    for (int i = 0; i < c->count; i++)
        if (c->keys[i].select & KEY_SEL) c->keys[i].easing = (uint8_t)easing;
}

void fcurve_set_key_type_selected(FCurve* c, int type) {
    for (int i = 0; i < c->count; i++)
        if (c->keys[i].select & KEY_SEL) c->keys[i].type = (uint8_t)type;
}

void fcurve_snap_frames_selected(FCurve* c) {
    for (int i = 0; i < c->count; i++) {
        BezKey* k = &c->keys[i];
        if (!(k->select & KEY_SEL)) continue;
        float d = roundf(k->frame) - k->frame;
        k->frame += d;
        k->lx += d;
        k->rx += d;
    }
    fcurve_sort(c);
}

// --- Normalize (Graph Editor) --------------------------------------------------------------------------------------

// BKE_curve_forward_diff_bezier: it + 1 values of a cubic, one coordinate.
static void forward_diff_bezier(float q0, float q1, float q2, float q3, float* p, int it) {
    float f = (float)it;
    float rt0 = q0, rt1 = 3.0f * (q1 - q0) / f;
    f *= f;
    float rt2 = 3.0f * (q0 - 2.0f * q1 + q2) / f;
    f *= (float)it;
    float rt3 = (q3 - q0 + 3.0f * (q1 - q2)) / f;
    q0 = rt0;
    q1 = rt1 + rt2 + rt3;
    q2 = 2.0f * rt2 + 6.0f * rt3;
    q3 = 6.0f * rt3;
    for (int a = 0; a <= it; a++) {
        p[a] = q0;
        q0 += q1;
        q1 += q2;
        q2 += q3;
    }
}

// The key on frame (within 0.01) or the index where it would be inserted (BKE_fcurve_bezt_binarysearch_index).
static int key_search_index(const FCurve* c, float frame) {
    int lo = 0, hi = c->count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (c->keys[mid].frame <= frame - 0.01f) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

bool fcurve_norm_range(const FCurve* c, bool preview, float preview_start, float preview_end, float* lo, float* hi) {
    float mn = FLT_MAX, mx = -FLT_MAX;
    int start = 0, end = c->count;
    if (preview) {
        start = key_search_index(c, preview_start);
        end = key_search_index(c, preview_end + 1.0f);
    }
    for (int i = start; i < end; i++) {
        const BezKey* b = &c->keys[i];
        if (i == 0) { // extrapolation and handles ignored: the "interesting" part of the curve
            mx = fmaxf(mx, b->value);
            mn = fminf(mn, b->value);
            continue;
        }
        const BezKey* p = b - 1;
        if (p->interp != INTERP_BEZIER && p->interp != INTERP_BACK && p->interp != INTERP_ELASTIC) {
            mx = fmaxf(mx, fmaxf(b->value, p->value));
            mn = fminf(mn, fminf(b->value, p->value));
            continue;
        }
        int resol = (int)(5.0f * hypotf(b->frame - p->frame, b->value - p->value));
        if (resol > 32) resol = 32;
        if (resol < 2) { // Blender takes only the previous key here (the last key of a short last segment is left out)
            mx = fmaxf(mx, p->value);
            mn = fminf(mn, p->value);
        } else if (p->interp == INTERP_BEZIER) {
            float x0 = p->frame, y0 = p->value, x1 = p->rx, y1 = p->ry, x2 = b->lx, y2 = b->ly, x3 = b->frame, y3 = b->value;
            bezpart_correct(x0, y0, &x1, &y1, &x2, &y2, x3, y3);
            float data[33];
            forward_diff_bezier(y0, y1, y2, y3, data, resol);
            for (int j = 0; j <= resol; j++) {
                mx = fmaxf(mx, data[j]);
                mn = fminf(mn, data[j]);
            }
        } else { // Back / Elastic leave the keys' range: the curve itself, without modifiers
            float step = (b->frame - p->frame) / (float)resol;
            for (int j = 0; j <= resol; j++) {
                float v = eval_raw(c, p->frame + step * (float)j, false);
                mx = fmaxf(mx, v);
                mn = fminf(mn, v);
            }
        }
    }
    *lo = mn;
    *hi = mx;
    return mn <= mx;
}

// BLI's ulp_diff_ff: floats of different signs are as far apart as possible (unless equal).
static uint32_t ulp_diff(float a, float b) {
    int32_t ia, ib;
    memcpy(&ia, &a, sizeof ia);
    memcpy(&ib, &b, sizeof ib);
    if ((ia < 0) != (ib < 0)) return a == b ? 0u : UINT32_MAX;
    return ia > ib ? (uint32_t)ia - (uint32_t)ib : (uint32_t)ib - (uint32_t)ia;
}

float fcurve_normalization(FCurve* c, int flags, float preview_start, float preview_end, float* offset) {
    if (flags & FCURVE_NORM_FREEZE) {
        if (offset) *offset = c->norm_offset;
        return c->norm_factor != 0.0f ? c->norm_factor : 1.0f; // never computed yet
    }
    float lo, hi, factor = 1.0f, off = 0.0f;
    bool any = fcurve_norm_range(c, (flags & FCURVE_NORM_PREVIEW) != 0, preview_start, preview_end, &lo, &hi);
    if (any && lo < hi && ulp_diff(lo, hi) > 256) {
        float range = hi - lo;
        factor = 2.0f / range;
        off = -lo - range / 2.0f;
    } else if (any) { // too flat to normalize: brought to the 0 line
        off = -lo;
    }
    c->norm_factor = factor;
    c->norm_offset = off;
    if (offset) *offset = off;
    return factor;
}

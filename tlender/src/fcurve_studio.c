// Studio tools of the Graph Editor (fcurve_studio.h): Butterworth filter, Resample, ghost curves.
#include "fcurve_studio.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FS_PI 3.14159265358979323846

// --- Butterworth ------------------------------------------------------------------------------------------------------

static int even_order(int order) {
    if (order < 2) order = 2;
    if (order > 8) order = 8;
    return (order + 1) & ~1;
}

// One second-order low-pass section (bilinear transform of s^2 + s / Q + 1), run over the samples in the transposed
// direct form II. The state starts as if the first sample had been held forever, so there is no start-up transient.
static void biquad_run(double* v, int n, double k, double q) {
    double norm = 1.0 / (1.0 + k / q + k * k);
    double b0 = k * k * norm, b1 = 2.0 * b0, b2 = b0;
    double a1 = 2.0 * (k * k - 1.0) * norm, a2 = (1.0 - k / q + k * k) * norm;
    double s1 = v[0] * (1.0 - b0), s2 = v[0] * (b2 - a2);
    for (int i = 0; i < n; i++) {
        double x = v[i], y = b0 * x + s1;
        s1 = b1 * x - a1 * y + s2;
        s2 = b2 * x - a2 * y;
        v[i] = y;
    }
}

static void reverse(double* v, int n) {
    for (int i = 0, j = n - 1; i < j; i++, j--) {
        double t = v[i];
        v[i] = v[j];
        v[j] = t;
    }
}

void butterworth_filter(float* v, int n, float cutoff_hz, float sample_hz, int order) {
    if (!v || n < 3 || sample_hz <= 0.0f || cutoff_hz <= 0.0f) return;
    if (cutoff_hz >= 0.5f * sample_hz) return; // at or above Nyquist: everything passes
    order = even_order(order);
    // Reflection about the end values (2 * end - sample) keeps the value and the slope across the ends.
    int pad = (int)ceil(3.0 * (double)sample_hz / (double)cutoff_hz);
    if (pad < 8) pad = 8;
    if (pad > n - 1) pad = n - 1;
    if (pad > 4096) pad = 4096;
    int total = n + 2 * pad;
    double* w = malloc(sizeof *w * (size_t)total);
    if (!w) return;
    for (int i = 0; i < pad; i++) {
        w[i] = 2.0 * (double)v[0] - (double)v[pad - i];
        w[pad + n + i] = 2.0 * (double)v[n - 1] - (double)v[n - 2 - i];
    }
    for (int i = 0; i < n; i++) w[pad + i] = v[i];
    double k = tan(FS_PI * (double)cutoff_hz / (double)sample_hz);
    for (int pass = 0; pass < 2; pass++) {
        for (int sec = 0; sec < order / 2; sec++) {
            double q = 1.0 / (2.0 * cos(FS_PI * (2.0 * sec + 1.0) / (2.0 * order)));
            biquad_run(w, total, k, q);
        }
        reverse(w, total);
    }
    for (int i = 0; i < n; i++) v[i] = (float)w[pad + i];
    free(w);
}

float butterworth_gain(float freq_hz, float cutoff_hz, float sample_hz, int order) {
    if (sample_hz <= 0.0f || cutoff_hz <= 0.0f || cutoff_hz >= 0.5f * sample_hz) return 1.0f;
    if (freq_hz >= 0.5f * sample_hz) return 0.0f;
    order = even_order(order);
    double r = tan(FS_PI * (double)freq_hz / (double)sample_hz) / tan(FS_PI * (double)cutoff_hz / (double)sample_hz);
    return (float)(1.0 / (1.0 + pow(r, 2.0 * order)));
}

static bool key_span(const FCurve* c, bool selected_only, float* f0, float* f1, int* count) {
    int n = 0;
    for (int i = 0; i < c->count; i++) {
        if (selected_only && !(c->keys[i].select & KEY_SEL)) continue;
        if (!n) *f0 = c->keys[i].frame;
        *f1 = c->keys[i].frame;
        n++;
    }
    if (count) *count = n;
    return n > 0;
}

int fcurve_butterworth(FCurve* c, float cutoff_hz, float fps, int order, float blend, bool selected_only) {
    float f0 = 0, f1 = 0;
    if (!c || !key_span(c, selected_only, &f0, &f1, NULL)) return 0;
    int n = (int)floorf(f1 - f0 + 1e-4f) + 1;
    if (n < 3 || n > 10000000) return 0;
    float* v = malloc(sizeof *v * (size_t)n);
    if (!v) return 0;
    for (int i = 0; i < n; i++) v[i] = fcurve_eval(c, f0 + (float)i);
    butterworth_filter(v, n, cutoff_hz, fps, order);
    if (blend < 0.0f) blend = 0.0f;
    if (blend > 1.0f) blend = 1.0f;
    int changed = 0;
    for (int i = 0; i < c->count; i++) {
        BezKey* k = &c->keys[i];
        if (selected_only && !(k->select & KEY_SEL)) continue;
        float t = k->frame - f0;
        int i0 = (int)floorf(t);
        if (i0 < 0) i0 = 0;
        if (i0 > n - 1) i0 = n - 1;
        int i1 = i0 + 1 < n ? i0 + 1 : i0;
        float u = t - (float)i0;
        if (u < 0.0f) u = 0.0f;
        if (u > 1.0f) u = 1.0f;
        float nv = v[i0] + (v[i1] - v[i0]) * u;
        float dv = (nv - k->value) * blend;
        k->value += dv;
        k->ly += dv; // free and aligned handles follow their key
        k->ry += dv;
        changed++;
    }
    free(v);
    fcurve_handles_recalc(c);
    return changed;
}

// --- Resample ---------------------------------------------------------------------------------------------------------

int fcurve_resample(FCurve* c, float start, float end, float step) {
    if (!c || c->count == 0 || step < 0.02f || end < start) return 0; // keys closer than 0.01 frame are one key
    double span = ((double)end - (double)start) / (double)step;
    if (span > 1000000.0) return 0;
    int n = (int)floor(span + 1e-4) + 1;
    float* v = malloc(sizeof *v * (size_t)n);
    if (!v) return 0;
    for (int i = 0; i < n; i++) v[i] = fcurve_eval(c, start + (float)i * step);
    const float eps = 1e-3f;
    for (int i = c->count - 1; i >= 0; i--)
        if (c->keys[i].frame >= start - eps && c->keys[i].frame <= end + eps) fcurve_delete_key(c, i);
    for (int i = 0; i < c->count; i++) c->keys[i].select = 0;
    int made = 0;
    for (int i = 0; i < n; i++) {
        float fr = start + (float)i * step;
        if (fcurve_insert(c, fr, v[i]) < 0) break;
        int at = fcurve_find_key(c, fr); // the insert sorts: look the key up again
        if (at >= 0) c->keys[at].select = KEY_SEL;
        made++;
    }
    free(v);
    fcurve_handles_recalc(c);
    return made;
}

int fcurve_resample_selected(FCurve* c, float step) {
    float f0 = 0, f1 = 0;
    int n = 0;
    if (!c || !key_span(c, true, &f0, &f1, &n) || n < 2) return 0;
    return fcurve_resample(c, f0, f1, step);
}

// --- Every filtered curve ---------------------------------------------------------------------------------------------

typedef struct StudioOp {
    int op; // 0 Butterworth, 1 resample
    float cutoff, fps, blend, step;
    int order, count;
} StudioOp;

static void studio_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    StudioOp* op = u;
    if (r->curve->lock || !fcurve_has_selected(r->curve)) return;
    int n = op->op == 0 ? fcurve_butterworth(r->curve, op->cutoff, op->fps, op->order, op->blend, true)
                        : fcurve_resample_selected(r->curve, op->step);
    if (n && r->action) action_touch(r->action);
    op->count += n;
}

int anim_keys_butterworth(Scene* s, const AnimFilter* f, float cutoff_hz, float fps, int order, float blend) {
    StudioOp op = { 0, cutoff_hz, fps, blend, 0.0f, order, 0 };
    anim_each_curve(s, f, studio_fn, &op);
    return op.count;
}

int anim_keys_resample(Scene* s, const AnimFilter* f, float step) {
    StudioOp op = { 1, 0.0f, 0.0f, 0.0f, step, 0, 0 };
    anim_each_curve(s, f, studio_fn, &op);
    return op.count;
}

// --- Ghost curves -------------------------------------------------------------------------------------------------------

void curve_ghosts_clear(CurveGhosts* g) {
    for (int i = 0; i < g->count; i++) fcurve_free(&g->items[i].copy);
    free(g->items);
    g->items = NULL;
    g->count = 0;
}

typedef struct GhostOp {
    CurveGhosts* g;
    bool selected_only, count_only;
    int n;
} GhostOp;

static void ghost_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    GhostOp* op = u;
    const FCurve* c = r->curve;
    if (op->selected_only && !c->select && !fcurve_has_selected(c)) return;
    if (op->count_only) {
        op->n++;
        return;
    }
    CurveGhost* gh = &op->g->items[op->g->count];
    memset(gh, 0, sizeof *gh);
    gh->object = r->object;
    gh->layer = r->layer;
    gh->channel = c->channel;
    snprintf(gh->bone, sizeof gh->bone, "%s", c->bone);
    snprintf(gh->prop, sizeof gh->prop, "%s", c->prop);
    if (fcurve_copy(&gh->copy, c)) op->g->count++;
}

int curve_ghosts_store(CurveGhosts* g, Scene* s, const AnimFilter* f, bool selected_only) {
    curve_ghosts_clear(g);
    GhostOp op = { g, selected_only, true, 0 };
    anim_each_curve(s, f, ghost_fn, &op);
    if (!op.n) return 0;
    g->items = calloc((size_t)op.n, sizeof *g->items);
    if (!g->items) return 0;
    op.count_only = false;
    anim_each_curve(s, f, ghost_fn, &op);
    return g->count;
}

FCurve* curve_ghost_target(Scene* s, const CurveGhost* gh) {
    if (gh->object < 0 || gh->object >= s->object_count || gh->layer < 0 || gh->layer >= s->layer_count) return NULL;
    Action* a = anim_object_action(s, gh->object, gh->layer, false);
    return a ? action_find_curve(a, gh->bone, gh->channel, gh->prop) : NULL;
}

int curve_ghosts_swap(CurveGhosts* g, Scene* s) {
    int n = 0;
    for (int i = 0; i < g->count; i++) {
        FCurve* c = curve_ghost_target(s, &g->items[i]);
        if (!c) continue;
        FCurve* gc = &g->items[i].copy;
        BezKey* keys = c->keys;
        int count = c->count, cap = c->cap;
        c->keys = gc->keys;
        c->count = gc->count;
        c->cap = gc->cap;
        gc->keys = keys;
        gc->count = count;
        gc->cap = cap;
        // The ghost shows the curve as it was: its extrapolation and noise follow the live curve's settings
        gc->pre = c->pre;
        gc->post = c->post;
        fcurve_handles_recalc(c);
        Action* a = anim_object_action(s, g->items[i].object, g->items[i].layer, false);
        if (a) action_touch(a);
        n++;
    }
    return n;
}

float curve_ghost_max_diff(Scene* s, const CurveGhost* gh, int start, int end) {
    const FCurve* c = curve_ghost_target(s, gh);
    if (!c) return 0.0f;
    float worst = 0.0f;
    for (int f = start; f <= end; f++) {
        float d = fabsf(fcurve_eval(c, (float)f) - fcurve_eval(&gh->copy, (float)f));
        if (d > worst) worst = d;
    }
    return worst;
}

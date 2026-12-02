// Grease Pencil interpolation between two keyframes (gpencil_interp.h): Ctrl+E (slice I1) and the sequence (I2).
#include "gpencil_interp.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "scene.h"

void gp_interp_options_default(GpInterpOptions* o) {
    memset(o, 0, sizeof *o);
    o->layers = GP_INTERP_ACTIVE;
    o->flip = GP_FLIP_AUTO;
    o->smooth_steps = 1;
    o->step = 1;
}

const char* gp_interp_result_msgid(int r) {
    switch (r) {
    case GP_INTERP_OK: return "";
    case GP_INTERP_NO_KEYS:
        return N_("Interpolar precisa de um desenho antes e outro depois: vá a um quadro entre duas chaves da camada");
    case GP_INTERP_ON_KEY:
        return N_("Este quadro já tem uma chave de desenho: vá a um quadro sem chave entre duas (só uma Breakdown é refeita)");
    case GP_INTERP_NO_PAIRS: return N_("Nada para casar: uma das duas chaves vizinhas está sem traços");
    case GP_INTERP_LOCKED: return N_("Camada travada ou oculta: destrave, mostre ou escolha outra camada para interpolar");
    default: return N_("Memória insuficiente para interpolar");
    }
}

// --- Points --------------------------------------------------------------------------------------------------------------

static float clamp01(float v) { return v > 0.0f ? v < 1.0f ? v : 1.0f : 0.0f; }

// a at 0 and b at 1, exact at both ends; t may leave 0..1 (the Shift)
static float mixf(float a, float b, float t) { return a * (1.0f - t) + b * t; }

static GpPoint point_mix(const GpPoint* a, const GpPoint* b, float t) {
    GpPoint p;
    p.co = v3(mixf(a->co.x, b->co.x, t), mixf(a->co.y, b->co.y, t), mixf(a->co.z, b->co.z, t));
    p.radius = mixf(a->radius, b->radius, t);
    if (!(p.radius > 1e-6f)) p.radius = 1e-6f; // a radius stays above zero
    p.opacity = clamp01(mixf(a->opacity, b->opacity, t));
    return p;
}

void gp_interp_points(const GpPoint* a, const GpPoint* b, int m, float t, GpPoint* out) {
    for (int k = 0; k < m; k++) out[k] = point_mix(&a[k], &b[k], t);
}

int gp_resample(const GpPoint* in, int n, bool cyclic, GpPoint* out, int m) {
    if (!in || !out || n < 1 || m < 1) return 0;
    int segs = cyclic && n > 2 ? n : n - 1;
    double total = 0.0;
    for (int i = 0; i < segs; i++) total += (double)v3_len(v3_sub(in[(i + 1) % n].co, in[i].co));
    if (!(total > 0.0) || m == 1) {
        for (int k = 0; k < m; k++) out[k] = in[0];
        return m;
    }
    bool ring = segs == n;
    double step = total / (double)(ring ? m : m - 1), start = 0.0, len = (double)v3_len(v3_sub(in[1].co, in[0].co));
    int seg = 0;
    for (int k = 0; k < m; k++) {
        double at = step * (double)k;
        while (seg < segs - 1 && at > start + len) {
            start += len;
            seg++;
            len = (double)v3_len(v3_sub(in[(seg + 1) % n].co, in[seg].co));
        }
        double u = len > 0.0 ? (at - start) / len : 0.0;
        out[k] = point_mix(&in[seg], &in[(seg + 1) % n], clamp01((float)u));
    }
    out[0] = in[0];
    if (!ring) out[m - 1] = in[n - 1];
    return m;
}

// gp_smooth_stroke's formula on the points: Jacobi passes over [1, n - 2], the ends stay
static void smooth_points(GpPoint* p, int n, float factor, int steps) {
    if (!(factor > 0.0f)) return;
    for (int s = 0; s < steps; s++) {
        if (n < 3) return;
        GpPoint before = p[0];
        for (int i = 1; i < n - 1; i++) {
            GpPoint was = p[i], mid = point_mix(&before, &p[i + 1], 0.5f);
            p[i] = point_mix(&was, &mid, factor);
            before = was;
        }
    }
}

// --- Which layers, which keys --------------------------------------------------------------------------------------------

static int taken_strokes(const GpDrawing* d, bool use_selection) { return use_selection ? d->sel_count : d->stroke_count; }

// Whether layer l has something to interpolate at `frame`; *prev / *next: its keyframes' indices
static int layer_check(const GpLayer* l, int frame, const GpInterpOptions* o, int* prev, int* next) {
    int at = gp_layer_frame_at(l, frame);
    bool on = at >= 0 && l->frames[at].frame == frame;
    int a = on ? at - 1 : at, b = at + 1;
    while (o->exclude_breakdowns && a >= 0 && l->frames[a].key_type == GP_KEY_BREAKDOWN) a--;
    while (o->exclude_breakdowns && b < l->frame_count && l->frames[b].key_type == GP_KEY_BREAKDOWN) b++;
    if (a < 0 || b >= l->frame_count) return GP_INTERP_NO_KEYS;
    if (on && l->frames[at].key_type != GP_KEY_BREAKDOWN) return GP_INTERP_ON_KEY;
    if (!taken_strokes(l->frames[a].drawing, o->use_selection) || !taken_strokes(l->frames[b].drawing, o->use_selection))
        return GP_INTERP_NO_PAIRS;
    *prev = a;
    *next = b;
    return GP_INTERP_OK;
}

static GpData* interp_data(struct Scene* s, int object) {
    return object >= 0 && object < s->object_count ? object_gpencil(s, &s->objects[object]) : NULL;
}

int gp_interp_other_layer(const struct Scene* s, int object, int frame, const GpInterpOptions* opt) {
    const GpData* g = object >= 0 && object < s->object_count ? object_gpencil_c(s, &s->objects[object]) : NULL;
    for (int li = 0; g && li < g->layer_count; li++) {
        const GpLayer* l = &g->layers[li];
        int a, b;
        if (li != g->layer_active && !l->hide && !l->lock && layer_check(l, frame, opt, &a, &b) == GP_INTERP_OK) return li;
    }
    return -1;
}

// The pairs of one layer, both sides resampled to the same points and prev flipped. False without memory (what was made
// stays in e, freed by gp_interp_end).
static bool layer_prepare(GpInterpLayer* e, const GpDrawing* prev, const GpDrawing* next, const GpInterpOptions* o,
                          int* left_out) {
    int na = taken_strokes(prev, o->use_selection), nb = taken_strokes(next, o->use_selection);
    int pairs = na < nb ? na : nb;
    e->pairs = pairs;
    e->extra_first = pairs;
    e->extra_count = o->use_selection ? 0 : na - pairs;
    *left_out += nb - pairs;
    int* ia = malloc(sizeof *ia * (size_t)pairs * 2);
    int* ib = ia ? ia + pairs : NULL;
    e->like = malloc(sizeof *e->like * (size_t)pairs);
    e->like_next = malloc(sizeof *e->like_next * (size_t)pairs);
    e->first = malloc(sizeof *e->first * ((size_t)pairs + 1));
    if (!ia || !e->like || !e->like_next || !e->first) {
        free(ia);
        return false;
    }
    for (int k = 0, i = 0; i < pairs; k++)
        if (!o->use_selection || gp_drawing_sel_get(prev, k)) ia[i++] = k;
    for (int k = 0, i = 0; i < pairs; k++)
        if (!o->use_selection || gp_drawing_sel_get(next, k)) ib[i++] = k;
    e->first[0] = 0;
    for (int i = 0; i < pairs; i++) {
        e->like[i] = *gp_drawing_stroke(prev, ia[i], NULL);
        e->like_next[i] = *gp_drawing_stroke(next, ib[i], NULL);
        int m = e->like[i].count > e->like_next[i].count ? e->like[i].count : e->like_next[i].count;
        e->first[i + 1] = e->first[i] + m;
    }
    e->a = malloc(sizeof *e->a * (size_t)e->first[pairs]);
    e->b = malloc(sizeof *e->b * (size_t)e->first[pairs]);
    if (!e->a || !e->b) {
        free(ia);
        return false;
    }
    for (int i = 0; i < pairs; i++) {
        const GpPoint *pa = NULL, *pb = NULL;
        gp_drawing_stroke(prev, ia[i], &pa);
        gp_drawing_stroke(next, ib[i], &pb);
        int m = e->first[i + 1] - e->first[i];
        GpPoint *a = e->a + e->first[i], *b = e->b + e->first[i];
        if (e->like[i].count == m) memcpy(a, pa, sizeof *a * (size_t)m); // the longer side keeps its own points
        else gp_resample(pa, e->like[i].count, e->like[i].cyclic, a, m);
        if (e->like_next[i].count == m) memcpy(b, pb, sizeof *b * (size_t)m);
        else gp_resample(pb, e->like_next[i].count, e->like_next[i].cyclic, b, m);
        bool flip = o->flip == GP_FLIP_FLIP;
        if (o->flip == GP_FLIP_AUTO)
            flip = v3_len(v3_sub(a[0].co, b[0].co)) + v3_len(v3_sub(a[m - 1].co, b[m - 1].co)) >
                   v3_len(v3_sub(a[0].co, b[m - 1].co)) + v3_len(v3_sub(a[m - 1].co, b[0].co));
        for (int k = 0; flip && k < m / 2; k++) {
            GpPoint t = a[k];
            a[k] = a[m - 1 - k];
            a[m - 1 - k] = t;
        }
    }
    free(ia);
    return true;
}

static void layer_free(GpInterpLayer* e) {
    free(e->like);
    free(e->like_next);
    free(e->first);
    free(e->a);
    free(e->b);
    gp_drawing_release(e->shown);
}

// --- The session ---------------------------------------------------------------------------------------------------------

static const GpData* interp_snapshot(const GpInterp* i, const struct Scene* s) {
    int slot = i->object >= 0 && i->object < s->object_count ? s->objects[i->object].gpencil : -1;
    for (int k = 0; k < i->before.count; k++) // the uid: never into another file's data put in the same slot
        if (i->before.slots[k] == slot && i->before.data[k].uid == s->gpencils[slot].uid) return &i->before.data[k];
    return NULL;
}

int gp_interp_begin(GpInterp* i, struct Scene* s, int object, int frame, const GpInterpOptions* opt) {
    memset(i, 0, sizeof *i);
    const GpData* g = interp_data(s, object);
    if (!g) return GP_INTERP_NO_KEYS;
    bool all = opt->layers == GP_INTERP_ALL;
    int first = all ? 0 : g->layer_active, end = all ? g->layer_count : g->layer_active + 1;
    if (!all) {
        if (first < 0 || first >= g->layer_count) return GP_INTERP_NO_KEYS;
        if (g->layers[first].hide || g->layers[first].lock) return GP_INTERP_LOCKED;
    }
    int ok = 0, skipped = 0, editable = 0;
    bool no_pairs = false, on_key = false;
    for (int li = first; li < end; li++) {
        const GpLayer* l = &g->layers[li];
        if (l->hide || l->lock) continue;
        editable++;
        int a, b, r = layer_check(l, frame, opt, &a, &b);
        if (r == GP_INTERP_OK) ok++;
        else if (l->frame_count) skipped++;
        no_pairs |= r == GP_INTERP_NO_PAIRS;
        on_key |= r == GP_INTERP_ON_KEY;
    }
    if (!ok)
        return !editable ? GP_INTERP_LOCKED : no_pairs ? GP_INTERP_NO_PAIRS : on_key ? GP_INTERP_ON_KEY : GP_INTERP_NO_KEYS;
    i->object = object;
    i->frame = frame;
    i->opt = *opt;
    i->skipped = all ? skipped : 0;
    i->layers = calloc((size_t)ok, sizeof *i->layers);
    if (!i->layers || !gp_undo_capture(&i->before, s)) goto fail;
    i->active = true;
    for (int li = first; li < end; li++) {
        const GpLayer* l = &g->layers[li];
        int a, b;
        if (l->hide || l->lock || layer_check(l, frame, opt, &a, &b) != GP_INTERP_OK) continue;
        GpInterpLayer* e = &i->layers[i->count++];
        e->layer = li;
        e->prev_frame = l->frames[a].frame;
        e->next_frame = l->frames[b].frame;
        if (!layer_prepare(e, l->frames[a].drawing, l->frames[b].drawing, opt, &i->left_out)) goto fail;
    }
    i->base = (float)(frame - i->layers[0].prev_frame) / (float)(i->layers[0].next_frame - i->layers[0].prev_frame);
    i->shift = NAN; // nothing made yet: the first set always makes it
    if (!gp_interp_set(i, s, 0.0f)) goto fail;
    return GP_INTERP_OK;
fail:
    gp_interp_end(i, s, false);
    return GP_INTERP_MEMORY;
}

// The new drawing of one layer at base + shift: the pairs, then prev's strokes with no pair. NULL without memory.
static GpDrawing* layer_drawing(const GpInterp* i, const GpInterpLayer* e, const GpDrawing* prev, float shift,
                                GpPoint** scratch, int* cap) {
    float t = (float)(i->frame - e->prev_frame) / (float)(e->next_frame - e->prev_frame) + shift;
    GpDrawing* d = gp_drawing_new();
    for (int p = 0; d && p < e->pairs; p++) {
        int m = e->first[p + 1] - e->first[p];
        if (m > *cap) {
            int nc = m > *cap * 2 ? m : *cap * 2;
            GpPoint* grown = realloc(*scratch, sizeof *grown * (size_t)nc);
            if (!grown) goto fail;
            *scratch = grown;
            *cap = nc;
        }
        gp_interp_points(e->a + e->first[p], e->b + e->first[p], m, t, *scratch);
        smooth_points(*scratch, m, i->opt.smooth_factor, i->opt.smooth_steps);
        GpStroke like = e->like[p];
        like.softness = clamp01(mixf(like.softness, e->like_next[p].softness, t));
        like.fill_opacity = clamp01(mixf(like.fill_opacity, e->like_next[p].fill_opacity, t));
        if (gp_drawing_append_stroke(d, &like, *scratch, m) < 0) goto fail;
    }
    for (int k = e->extra_first; d && k < e->extra_first + e->extra_count; k++) {
        const GpPoint* pts = NULL;
        const GpStroke* st = gp_drawing_stroke(prev, k, &pts);
        if (!st || gp_drawing_append_stroke(d, st, pts, st->count) < 0) goto fail;
    }
    // Edit Mode: what was interpolated stays selected, as the strokes it came from
    for (int k = 0; d && i->opt.use_selection && k < d->stroke_count; k++)
        if (!gp_drawing_sel_set(d, k, true)) goto fail;
    return d;
fail:
    gp_drawing_release(d);
    return NULL;
}

// The layer whose keyframe on the session's frame holds e's last drawing, *at its index; NULL when it is gone
static GpLayer* interp_key(const GpInterp* i, GpData* g, const GpInterpLayer* e, int* at) {
    for (int li = 0; e->shown && li < g->layer_count; li++) {
        *at = gp_layer_frame_find(&g->layers[li], i->frame);
        if (*at >= 0 && g->layers[li].frames[*at].drawing == e->shown) return &g->layers[li];
    }
    return NULL;
}

bool gp_interp_set(GpInterp* i, struct Scene* s, float shift) {
    if (!i->active) return false;
    if (shift == i->shift) return true; // a still pointer: no new revision, nothing to upload
    GpData* g = interp_data(s, i->object);
    const GpData* before = interp_snapshot(i, s);
    if (!g || !before) return false;
    int where;
    for (int k = 0; k < i->count; k++)
        if (i->layers[k].shown ? !interp_key(i, g, &i->layers[k], &where) : i->layers[k].layer >= g->layer_count)
            return false;
    // every layer's drawing first, so that running out of memory leaves the last good ones
    GpDrawing** made = calloc((size_t)i->count, sizeof *made);
    GpPoint* scratch = NULL;
    int cap = 0;
    bool ok = made != NULL;
    for (int k = 0; ok && k < i->count; k++) {
        const GpInterpLayer* e = &i->layers[k];
        const GpLayer* l = &before->layers[e->layer];
        int a = gp_layer_frame_find(l, e->prev_frame);
        made[k] = a >= 0 ? layer_drawing(i, e, l->frames[a].drawing, shift, &scratch, &cap) : NULL;
        ok = made[k] != NULL;
    }
    for (int k = 0; ok && k < i->count; k++) {
        GpInterpLayer* e = &i->layers[k];
        int at = -1;
        GpLayer* l = interp_key(i, g, e, &at);
        if (!l) { // the first set: the Breakdown that was on the frame, or a new key
            l = &g->layers[e->layer];
            at = gp_layer_frame_find(l, i->frame);
        }
        if (at < 0) {
            ok = gp_layer_frame_insert(l, i->frame, GP_KEY_BREAKDOWN, made[k]) >= 0;
            if (!ok) break;
        } else {
            gp_drawing_retain(made[k]);
            gp_drawing_release(l->frames[at].drawing);
            l->frames[at].drawing = made[k];
            l->frames[at].key_type = GP_KEY_BREAKDOWN;
        }
        gp_drawing_retain(made[k]);
        gp_drawing_release(e->shown);
        e->shown = made[k];
    }
    for (int k = 0; made && k < i->count; k++) gp_drawing_release(made[k]); // the frames hold their own references
    free(made);
    free(scratch);
    if (ok) i->shift = shift;
    return ok;
}

// The frame as it was: the key that was there back (only references move, it cannot fail), or the new one gone
static void interp_restore(const GpInterp* i, struct Scene* s) {
    GpData* g = interp_data(s, i->object);
    const GpData* before = interp_snapshot(i, s);
    if (!g || !before) return;
    for (int k = 0; k < i->count; k++) {
        int at = -1;
        GpLayer* l = interp_key(i, g, &i->layers[k], &at);
        if (!l) continue; // not made, or changed by something else since: not ours to take away
        const GpLayer* was = &before->layers[i->layers[k].layer];
        int old = gp_layer_frame_find(was, i->frame);
        if (old < 0) {
            gp_layer_frame_remove(l, at);
            continue;
        }
        gp_drawing_retain(was->frames[old].drawing);
        gp_drawing_release(l->frames[at].drawing);
        l->frames[at].drawing = was->frames[old].drawing;
        l->frames[at].key_type = was->frames[old].key_type;
        l->frames[at].select = was->frames[old].select;
    }
}

void gp_interp_end(GpInterp* i, struct Scene* s, bool keep) {
    if (i->active && !keep) interp_restore(i, s);
    for (int k = 0; i->layers && k < i->count; k++) layer_free(&i->layers[k]);
    free(i->layers);
    gp_undo_free(&i->before);
    memset(i, 0, sizeof *i);
}

// --- The sequence (Ctrl+Shift+E) -----------------------------------------------------------------------------------------

// One key the sequence put, enough to take it back without allocating
typedef struct SeqKey {
    int layer, frame;
    GpDrawing* old; // the replaced key's drawing (one reference), NULL when the key is new
    uint8_t old_type;
} SeqKey;

typedef struct SeqLog {
    SeqKey* keys;
    int count, cap;
} SeqLog;

// d as a Breakdown at `frame` (new, or in the place of the one there). False without memory: nothing changed.
static bool seq_put(SeqLog* log, GpData* g, int li, int frame, GpDrawing* d) {
    if (log->count == log->cap) {
        int cap = log->cap ? log->cap * 2 : 64;
        SeqKey* grown = realloc(log->keys, sizeof *grown * (size_t)cap);
        if (!grown) return false;
        log->keys = grown;
        log->cap = cap;
    }
    SeqKey k = { li, frame, NULL, 0 };
    GpLayer* l = &g->layers[li];
    int at = gp_layer_frame_find(l, frame);
    if (at < 0) {
        if (gp_layer_frame_insert(l, frame, GP_KEY_BREAKDOWN, d) < 0) return false;
    } else {
        k.old = l->frames[at].drawing; // its reference moves to the log
        k.old_type = l->frames[at].key_type;
        gp_drawing_retain(d);
        l->frames[at].drawing = d;
        l->frames[at].key_type = GP_KEY_BREAKDOWN;
    }
    log->keys[log->count++] = k;
    return true;
}

// keep: the keys stay; false: each one goes back (newest first, only references move)
static void seq_close(SeqLog* log, GpData* g, bool keep) {
    for (int i = log->count - 1; i >= 0; i--) {
        SeqKey* k = &log->keys[i];
        if (keep) {
            gp_drawing_release(k->old);
            continue;
        }
        GpLayer* l = &g->layers[k->layer];
        int at = gp_layer_frame_find(l, k->frame);
        if (!k->old) {
            gp_layer_frame_remove(l, at);
            continue;
        }
        gp_drawing_release(l->frames[at].drawing);
        l->frames[at].drawing = k->old;
        l->frames[at].key_type = k->old_type;
    }
    free(log->keys);
}

// The sequence's keys of layer l: prev is the keyframe shown at `frame` (a key on it counts), next the first after it
static int sequence_check(const GpLayer* l, int frame, const GpInterpOptions* o, int* prev, int* next) {
    int a = gp_layer_frame_at(l, frame), b = a + 1;
    while (o->exclude_breakdowns && a >= 0 && l->frames[a].key_type == GP_KEY_BREAKDOWN) a--;
    while (o->exclude_breakdowns && b < l->frame_count && l->frames[b].key_type == GP_KEY_BREAKDOWN) b++;
    if (a < 0 || b >= l->frame_count) return GP_INTERP_NO_KEYS;
    if (!taken_strokes(l->frames[a].drawing, o->use_selection) || !taken_strokes(l->frames[b].drawing, o->use_selection))
        return GP_INTERP_NO_PAIRS;
    *prev = a;
    *next = b;
    return GP_INTERP_OK;
}

int gp_interp_sequence(struct Scene* s, int object, int frame, const GpInterpOptions* opt, int* made) {
    if (made) *made = 0;
    GpData* g = interp_data(s, object);
    if (!g) return GP_INTERP_NO_KEYS;
    bool all = opt->layers == GP_INTERP_ALL;
    int first = all ? 0 : g->layer_active, end = all ? g->layer_count : g->layer_active + 1;
    if (!all && (first < 0 || first >= g->layer_count)) return GP_INTERP_NO_KEYS;
    int step = opt->step > 1 ? opt->step : 1, ok = 0, editable = 0;
    bool no_pairs = false, memory = true;
    SeqLog log = { 0 };
    GpPoint* scratch = NULL;
    int cap = 0;
    for (int li = first; memory && li < end; li++) {
        GpLayer* l = &g->layers[li];
        if (l->hide || l->lock) continue;
        editable++;
        int a, b, r = sequence_check(l, frame, opt, &a, &b);
        no_pairs |= r == GP_INTERP_NO_PAIRS;
        if (r != GP_INTERP_OK) continue;
        ok++;
        GpInterp it = { 0 }; // what layer_drawing reads: the options and the frame
        it.opt = *opt;
        GpInterpLayer e = { 0 };
        e.prev_frame = l->frames[a].frame;
        e.next_frame = l->frames[b].frame;
        // the two drawings stay on their keys: only frames strictly between them are written
        const GpDrawing *prev = l->frames[a].drawing, *next = l->frames[b].drawing;
        int left_out = 0;
        if ((int64_t)e.prev_frame + step < e.next_frame) memory = layer_prepare(&e, prev, next, opt, &left_out);
        for (int64_t f = (int64_t)e.prev_frame + step; memory && f < e.next_frame; f += step) {
            it.frame = (int)f;
            GpDrawing* d = layer_drawing(&it, &e, prev, 0.0f, &scratch, &cap);
            memory = d && seq_put(&log, g, li, (int)f, d);
            gp_drawing_release(d); // the key holds its own reference
        }
        layer_free(&e);
    }
    free(scratch);
    if (made && memory) *made = log.count;
    seq_close(&log, g, memory);
    if (!memory) return GP_INTERP_MEMORY;
    if (ok) return GP_INTERP_OK;
    return !editable ? GP_INTERP_LOCKED : no_pairs ? GP_INTERP_NO_PAIRS : GP_INTERP_NO_KEYS;
}

#include "animtools.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim_mirror.h"
#include "armature_mirror.h"
#include "constraint_stack.h"
#include "i18n.h"
#include "rig.h"

// ---------------------------------------------------------------------------
// Curves of a filter
// ---------------------------------------------------------------------------

typedef struct RefList {
    AnimCurveRef* r;
    int n, cap;
} RefList;

static void collect_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    RefList* l = u;
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 64;
        AnimCurveRef* nr = realloc(l->r, sizeof *nr * (size_t)cap);
        if (!nr) return;
        l->r = nr;
        l->cap = cap;
    }
    l->r[l->n++] = *r;
}

static RefList collect(Scene* s, const AnimFilter* f) {
    RefList l = { 0 };
    anim_each_curve(s, f, collect_fn, &l);
    return l;
}

static bool curve_editable(const FCurve* c) { return c && !c->lock && !c->mute && c->count > 0; }

static bool any_selected(const RefList* l) {
    for (int i = 0; i < l->n; i++)
        if (curve_editable(l->r[i].curve) && fcurve_has_selected(l->r[i].curve)) return true;
    return false;
}

// Moves the keys flagged in `move` (one per key) by delta frames, handles included; the moved keys go last so one
// landing on another key replaces it (fcurve_sort keeps the later one), as the Dope Sheet's move does.
static void move_keys(FCurve* c, const bool* move, float delta) {
    if (!c->count) return;
    BezKey* tmp = malloc(sizeof *tmp * (size_t)c->count);
    if (!tmp) return;
    int m = 0;
    for (int k = 0; k < c->count; k++)
        if (!move[k]) tmp[m++] = c->keys[k];
    for (int k = 0; k < c->count; k++)
        if (move[k]) {
            BezKey key = c->keys[k];
            key.frame += delta;
            key.lx += delta;
            key.rx += delta;
            tmp[m++] = key;
        }
    memcpy(c->keys, tmp, sizeof *tmp * (size_t)c->count);
    free(tmp);
    fcurve_sort(c);
}

// ---------------------------------------------------------------------------
// Blend sliders
// ---------------------------------------------------------------------------

const char* at_blend_name(int mode) {
    static const char* n[AT_BLEND_COUNT] = { N_("Tween"), N_("Misturar aos vizinhos"), N_("Misturar ao padrão"),
                                             N_("Empurrar / puxar"), N_("Suavizar (ease)"), N_("Deslocar no tempo"),
                                             N_("Escalar da média") };
    return mode >= 0 && mode < AT_BLEND_COUNT ? n[mode] : "?";
}

const char* at_blend_tip(int mode) {
    static const char* n[AT_BLEND_COUNT] = {
        N_("Entre a key anterior e a próxima: no meio o valor fica na metade (Tween Machine)"),
        N_("Do valor atual para a key anterior (esquerda) ou a próxima (direita)"),
        N_("Do valor atual para o valor de repouso do canal"),
        N_("Exagera (direita) ou relaxa (esquerda) em relação à reta entre as keys vizinhas"),
        N_("Liga as keys vizinhas por uma curva em S, mais perto de uma ou da outra"),
        N_("Os valores da própria curva mais cedo ou mais tarde no tempo, sem mover as keys"),
        N_("Afasta ou aproxima as keys da média delas em cada curva"),
    };
    return mode >= 0 && mode < AT_BLEND_COUNT ? n[mode] : "";
}

typedef struct AtTarget {
    int curve;            // index in AtSlider.live
    int key;
    float frame, orig, def;
    float pf, pv, nf, nv; // neighbors (frame, value)
    bool hp, hn;
} AtTarget;

struct AtSlider {
    FCurve** live;  // the curves as they are in the actions
    FCurve* snap;   // their copies from before (cancel, time offset)
    Action** acts;
    float* avg;     // per curve: the average of its targets' original values
    int ncurves;
    AtTarget* t;
    int n, cap;
};

static void push_target(AtSlider* sl, const AtTarget* t) {
    if (sl->n == sl->cap) {
        int cap = sl->cap ? sl->cap * 2 : 64;
        AtTarget* nt = realloc(sl->t, sizeof *nt * (size_t)cap);
        if (!nt) return;
        sl->t = nt;
        sl->cap = cap;
    }
    sl->t[sl->n++] = *t;
}

AtSlider* at_slider_begin(Scene* s, const AnimFilter* f, float frame) {
    RefList l = collect(s, f);
    bool sel_mode = any_selected(&l);
    AtSlider* sl = calloc(1, sizeof *sl);
    if (!sl || !l.n) {
        free(l.r);
        free(sl);
        return NULL;
    }
    sl->live = calloc((size_t)l.n, sizeof *sl->live);
    sl->snap = calloc((size_t)l.n, sizeof *sl->snap);
    sl->acts = calloc((size_t)l.n, sizeof *sl->acts);
    sl->avg = calloc((size_t)l.n, sizeof *sl->avg);
    if (!sl->live || !sl->snap || !sl->acts || !sl->avg) {
        free(l.r);
        at_slider_end(sl, true);
        return NULL;
    }
    for (int i = 0; i < l.n; i++) {
        FCurve* c = l.r[i].curve;
        if (!curve_editable(c)) continue;
        if (sel_mode && !fcurve_has_selected(c)) continue;
        int ci = sl->ncurves;
        if (!fcurve_copy(&sl->snap[ci], c)) continue;
        sl->live[ci] = c;
        sl->acts[ci] = l.r[i].action;
        sl->ncurves++;
        float def = anim_channel_default(c->channel);
        int first = sl->n;
        if (sel_mode) {
            for (int k = 0; k < c->count; k++) {
                if (!(c->keys[k].select & KEY_SEL)) continue;
                AtTarget t = { ci, k, c->keys[k].frame, c->keys[k].value, def };
                int a = k, b = k; // the run of selected keys around it
                while (a > 0 && (c->keys[a - 1].select & KEY_SEL)) a--;
                while (b < c->count - 1 && (c->keys[b + 1].select & KEY_SEL)) b++;
                if (a > 0) t.hp = true, t.pf = c->keys[a - 1].frame, t.pv = c->keys[a - 1].value;
                if (b < c->count - 1) t.hn = true, t.nf = c->keys[b + 1].frame, t.nv = c->keys[b + 1].value;
                push_target(sl, &t);
            }
        } else {
            int k = fcurve_find_key(c, frame);
            if (k < 0) k = fcurve_insert(c, frame, fcurve_eval(c, frame));
            if (k < 0) continue;
            AtTarget t = { ci, k, c->keys[k].frame, c->keys[k].value, def };
            if (k > 0) t.hp = true, t.pf = c->keys[k - 1].frame, t.pv = c->keys[k - 1].value;
            if (k < c->count - 1) t.hn = true, t.nf = c->keys[k + 1].frame, t.nv = c->keys[k + 1].value;
            push_target(sl, &t);
        }
        float sum = 0.0f;
        for (int j = first; j < sl->n; j++) sum += sl->t[j].orig;
        sl->avg[ci] = sl->n > first ? sum / (float)(sl->n - first) : 0.0f;
    }
    free(l.r);
    if (!sl->n) {
        at_slider_end(sl, false);
        return NULL;
    }
    return sl;
}

int at_slider_count(const AtSlider* sl) { return sl ? sl->n : 0; }

// Blender's ease_sigmoid_function (graph_slider_ops: the Ease slider).
static float ease_sigmoid(float x, float width, float shift) {
    float xs = x - shift;
    return xs / sqrtf(width + xs * xs);
}

static float blend_value(const AtSlider* sl, const AtTarget* t, int mode, float f) {
    float pv = t->hp ? t->pv : t->orig, nv = t->hn ? t->nv : t->orig;
    float pf = t->hp ? t->pf : t->frame - 1.0f, nf = t->hn ? t->nf : t->frame + 1.0f;
    float x = nf > pf ? (t->frame - pf) / (nf - pf) : 0.5f;
    switch (mode) {
    case AT_TWEEN: return pv + (nv - pv) * (f + 1.0f) * 0.5f;
    case AT_BLEND_NEIGHBOR: return f < 0.0f ? t->orig + (pv - t->orig) * -f : t->orig + (nv - t->orig) * f;
    case AT_BLEND_DEFAULT: return t->orig + (t->def - t->orig) * f;
    case AT_PUSH_PULL: {
        float line = (t->hp && t->hn) ? pv + (nv - pv) * x : t->orig;
        return line + (t->orig - line) * (1.0f + f);
    }
    case AT_EASE: {
        const float width = 2.0f;
        float shift = -f, y0 = ease_sigmoid(-1.0f, width, shift), y1 = ease_sigmoid(1.0f, width, shift);
        float y = (ease_sigmoid(x * 2.0f - 1.0f, width, shift) - y0) / fmaxf(y1 - y0, 1e-6f);
        return pv + (nv - pv) * y;
    }
    case AT_TIME_OFFSET: {
        float span = (t->hp && t->hn) ? nf - pf : 10.0f;
        return fcurve_eval(&sl->snap[t->curve], t->frame - f * span);
    }
    case AT_SCALE_AVERAGE: {
        float a = sl->avg[t->curve];
        return a + (t->orig - a) * (1.0f + f);
    }
    default: return t->orig;
    }
}

void at_slider_apply(AtSlider* sl, int mode, float factor) {
    if (!sl) return;
    for (int i = 0; i < sl->n; i++) {
        const AtTarget* t = &sl->t[i];
        FCurve* c = sl->live[t->curve];
        if (t->key >= c->count) continue;
        BezKey* k = &c->keys[t->key];
        float v = blend_value(sl, t, mode, factor);
        float d = v - k->value;
        k->value = v;
        k->ly += d;
        k->ry += d;
    }
    for (int i = 0; i < sl->ncurves; i++) {
        fcurve_handles_recalc(sl->live[i]);
        if (sl->acts[i]) action_touch(sl->acts[i]);
    }
}

void at_slider_end(AtSlider* sl, bool keep) {
    if (!sl) return;
    for (int i = 0; i < sl->ncurves; i++) {
        if (!keep && sl->live[i]) {
            FCurve back;
            if (fcurve_copy(&back, &sl->snap[i])) {
                fcurve_free(sl->live[i]);
                *sl->live[i] = back;
            }
            if (sl->acts[i]) action_touch(sl->acts[i]);
        }
        fcurve_free(&sl->snap[i]);
    }
    free(sl->live);
    free(sl->snap);
    free(sl->acts);
    free(sl->avg);
    free(sl->t);
    free(sl);
}

int at_blend(Scene* s, const AnimFilter* f, float frame, int mode, float factor) {
    AtSlider* sl = at_slider_begin(s, f, frame);
    if (!sl) return 0;
    int n = sl->n;
    at_slider_apply(sl, mode, factor);
    at_slider_end(sl, true);
    return n;
}

// ---------------------------------------------------------------------------
// Keys in time
// ---------------------------------------------------------------------------

int at_nudge(Scene* s, const AnimFilter* f, float frame, float delta) {
    RefList l = collect(s, f);
    bool sel = any_selected(&l);
    int moved = 0;
    for (int i = 0; i < l.n; i++) {
        FCurve* c = l.r[i].curve;
        if (!curve_editable(c)) continue;
        bool* mv = calloc((size_t)c->count, 1);
        if (!mv) continue;
        int n = 0;
        for (int k = 0; k < c->count; k++) {
            mv[k] = sel ? (c->keys[k].select & KEY_SEL) != 0 : fabsf(c->keys[k].frame - frame) < 0.01f;
            n += mv[k];
        }
        if (n) {
            move_keys(c, mv, delta);
            action_touch(l.r[i].action);
            moved += n;
        }
        free(mv);
    }
    free(l.r);
    return moved;
}

int at_inbetween(Scene* s, const AnimFilter* f, float frame, int delta) {
    if (!delta) return 0;
    RefList l = collect(s, f);
    float gap = 1e30f; // frames between the current one and the first key after it, over every curve
    bool any = false;
    for (int i = 0; i < l.n; i++) {
        const FCurve* c = l.r[i].curve;
        if (!curve_editable(c)) continue;
        for (int k = 0; k < c->count; k++)
            if (c->keys[k].frame > frame + 0.01f) {
                gap = fminf(gap, c->keys[k].frame - frame);
                any = true;
                break;
            }
    }
    int step = delta;
    if (delta < 0) { // only the free frames: a key never lands on the current frame or passes another
        int room = any ? (int)floorf(gap + 0.01f) - 1 : 0;
        if (room < 1) step = 0;
        else step = -(-delta < room ? -delta : room);
    }
    if (!any || !step) {
        free(l.r);
        return 0;
    }
    for (int i = 0; i < l.n; i++) {
        FCurve* c = l.r[i].curve;
        if (!curve_editable(c)) continue;
        bool changed = false;
        for (int k = 0; k < c->count; k++) {
            BezKey* key = &c->keys[k];
            if (key->frame <= frame + 0.01f) continue;
            key->frame += (float)step;
            key->lx += (float)step;
            key->rx += (float)step;
            changed = true;
        }
        if (changed) {
            fcurve_handles_recalc(c);
            action_touch(l.r[i].action);
        }
    }
    free(l.r);
    return step < 0 ? -step : step;
}

int at_retime(Scene* s, const AnimFilter* f, float delta, bool ripple) {
    RefList l = collect(s, f);
    float a = 1e30f, b = -1e30f;
    for (int i = 0; i < l.n; i++) {
        const FCurve* c = l.r[i].curve;
        if (!curve_editable(c)) continue;
        for (int k = 0; k < c->count; k++)
            if (c->keys[k].select & KEY_SEL) {
                a = fminf(a, c->keys[k].frame);
                b = fmaxf(b, c->keys[k].frame);
            }
    }
    if (!(b > a)) {
        free(l.r);
        return 0;
    }
    float span = b - a, nspan = fmaxf(1.0f, roundf(span + delta)), k_s = nspan / span, shift = a + nspan - b;
    int moved = 0;
    for (int i = 0; i < l.n; i++) {
        FCurve* c = l.r[i].curve;
        if (!curve_editable(c)) continue;
        bool changed = false;
        for (int k = 0; k < c->count; k++) {
            BezKey* key = &c->keys[k];
            float nf;
            if (key->select & KEY_SEL) nf = roundf(a + (key->frame - a) * k_s);
            else if (ripple && key->frame > b + 0.01f) nf = key->frame + shift;
            else continue;
            float lx = key->lx - key->frame, rx = key->rx - key->frame;
            if (key->select & KEY_SEL) lx *= k_s, rx *= k_s;
            key->frame = nf;
            key->lx = nf + lx;
            key->rx = nf + rx;
            moved++;
            changed = true;
        }
        if (changed) {
            fcurve_sort(c);
            action_touch(l.r[i].action);
        }
    }
    free(l.r);
    return moved;
}

int at_retime_to(Scene* s, const AnimFilter* f, float length, bool ripple) {
    RefList l = collect(s, f);
    float a = 1e30f, b = -1e30f;
    for (int i = 0; i < l.n; i++)
        for (int k = 0; curve_editable(l.r[i].curve) && k < l.r[i].curve->count; k++)
            if (l.r[i].curve->keys[k].select & KEY_SEL) {
                a = fminf(a, l.r[i].curve->keys[k].frame);
                b = fmaxf(b, l.r[i].curve->keys[k].frame);
            }
    free(l.r);
    if (!(b > a)) return 0;
    return at_retime(s, f, length - (b - a), ripple);
}

// ---------------------------------------------------------------------------
// Stagger, overlap
// ---------------------------------------------------------------------------

static bool is_rotation(int ch) { return ch == CH_ROT_X || ch == CH_ROT_Y || ch == CH_ROT_Z || ch == CH_ROT_W; }

typedef struct Group {
    int object, bone, rank;
} Group;

static int group_cmp(const void* x, const void* y) {
    const Group* a = x;
    const Group* b = y;
    if (a->object != b->object) return a->object - b->object;
    return a->bone - b->bone;
}

// Selected ancestors of a bone (its rank in the overlap of a chain).
static int selected_depth(const Armature* a, int b, const Group* g, int ng, int object) {
    int d = 0;
    for (int p = a->bones[b].parent; p >= 0; p = a->bones[p].parent)
        for (int i = 0; i < ng; i++)
            if (g[i].object == object && g[i].bone == p) {
                d++;
                break;
            }
    return d;
}

static int object_depth(const Scene* s, int o) {
    int d = 0;
    for (int p = s->objects[o].parent; p >= 0 && d < 1000; p = s->objects[p].parent) d++;
    return d;
}

int at_stagger(Scene* s, const AnimFilter* f, float step, int flags) {
    RefList l = collect(s, f);
    Group* g = malloc(sizeof *g * (size_t)(l.n ? l.n : 1));
    int ng = 0;
    for (int i = 0; g && i < l.n; i++) {
        const FCurve* c = l.r[i].curve;
        if (!curve_editable(c) || ((flags & AT_STAGGER_ROTATION) && !is_rotation(c->channel))) continue;
        if ((flags & AT_STAGGER_ROTATION) && c->bone[0] == '\0' && l.r[i].bone < 0 && c->channel == CH_PROP) continue;
        bool found = false;
        for (int k = 0; k < ng && !found; k++) found = g[k].object == l.r[i].object && g[k].bone == l.r[i].bone;
        if (!found) g[ng++] = (Group){ l.r[i].object, l.r[i].bone, 0 };
    }
    if (!g || ng < 1) {
        free(g);
        free(l.r);
        return 0;
    }
    qsort(g, (size_t)ng, sizeof *g, group_cmp);
    for (int i = 0; i < ng; i++) {
        if (flags & AT_STAGGER_HIERARCHY) {
            const Armature* a = g[i].bone >= 0 ? anim_object_armature(s, g[i].object) : NULL;
            g[i].rank = a ? selected_depth(a, g[i].bone, g, ng, g[i].object) : object_depth(s, g[i].object);
        } else {
            g[i].rank = i;
        }
    }
    int min_rank = g[0].rank;
    for (int i = 1; i < ng; i++)
        if (g[i].rank < min_rank) min_rank = g[i].rank;
    int moved = 0;
    for (int i = 0; i < ng; i++) {
        float shift = step * (float)(g[i].rank - min_rank);
        if (fabsf(shift) < 1e-6f) continue;
        bool any = false;
        for (int r = 0; r < l.n; r++) {
            const AnimCurveRef* ref = &l.r[r];
            FCurve* c = ref->curve;
            if (ref->object != g[i].object || ref->bone != g[i].bone || !curve_editable(c)) continue;
            if ((flags & AT_STAGGER_ROTATION) && !is_rotation(c->channel)) continue;
            bool sel = fcurve_has_selected(c);
            bool wrapped = false;
            if ((flags & AT_STAGGER_WRAP) && !sel) {
                float a0, a1;
                action_clip_range(ref->action, &a0, &a1);
                bool cyclic = ref->action->cyclic || c->post == EXTRAP_CYCLE || c->post == EXTRAP_CYCLE_OFFSET ||
                              c->post == EXTRAP_PINGPONG;
                if (cyclic && a1 > a0) wrapped = fcurve_cycle_offset(c, a0, a1, shift);
            }
            if (!wrapped) {
                bool* mv = malloc((size_t)c->count);
                if (!mv) continue;
                for (int k = 0; k < c->count; k++) mv[k] = !sel || (c->keys[k].select & KEY_SEL);
                move_keys(c, mv, shift);
                free(mv);
            }
            action_touch(ref->action);
            any = true;
        }
        moved += any;
    }
    free(g);
    free(l.r);
    return moved;
}

int at_overlap(Scene* s, const AnimFilter* f, float step) {
    return at_stagger(s, f, step, AT_STAGGER_ROTATION | AT_STAGGER_WRAP | AT_STAGGER_HIERARCHY);
}

// ---------------------------------------------------------------------------
// Key reducer
// ---------------------------------------------------------------------------

// Largest difference between the curve without key k (only its neighborhood rebuilt: auto handles see one key on
// each side) and the original samples over the frames between k's neighbors.
static float removal_error(const FCurve* c, int k, const float* orig, float f0, int nsamples) {
    BezKey local[4];
    int n = 0;
    for (int i = k - 2; i <= k + 2; i++)
        if (i != k && i >= 0 && i < c->count) local[n++] = c->keys[i];
    FCurve tmp;
    memset(&tmp, 0, sizeof tmp);
    tmp.channel = c->channel;
    tmp.pre = c->pre;
    tmp.post = c->post;
    tmp.keys = local;
    tmp.count = tmp.cap = n;
    fcurve_handles_recalc(&tmp);
    float a = c->keys[k - 1].frame, b = c->keys[k + 1].frame, err = 0.0f;
    for (int x = (int)ceilf(a); x <= (int)floorf(b); x++) {
        int si = x - (int)f0;
        if (si < 0 || si >= nsamples) continue;
        err = fmaxf(err, fabsf(fcurve_eval(&tmp, (float)x) - orig[si]));
    }
    err = fmaxf(err, fabsf(fcurve_eval(&tmp, c->keys[k].frame) - c->keys[k].value));
    return err;
}

static int reduce_curve(FCurve* c, float tolerance, bool selected_only) {
    if (c->count < 3) return 0;
    float f0 = floorf(c->keys[0].frame), f1 = ceilf(c->keys[c->count - 1].frame);
    int ns = (int)(f1 - f0) + 1;
    if (ns < 1 || ns > 10000000) return 0;
    float* orig = malloc(sizeof *orig * (size_t)ns);
    float* err = malloc(sizeof *err * (size_t)c->count);
    if (!orig || !err) {
        free(orig);
        free(err);
        return 0;
    }
    float lo = 1e30f, hi = -1e30f;
    for (int i = 0; i < ns; i++) {
        orig[i] = fcurve_eval(c, f0 + (float)i);
        lo = fminf(lo, orig[i]);
        hi = fmaxf(hi, orig[i]);
    }
    float tol = fmaxf(tolerance * (hi - lo), 1e-6f);
    for (int k = 0; k < c->count; k++) {
        bool can = k > 0 && k < c->count - 1 && (!selected_only || (c->keys[k].select & KEY_SEL));
        err[k] = can ? removal_error(c, k, orig, f0, ns) : 1e30f;
    }
    int removed = 0;
    for (;;) {
        int best = -1;
        for (int k = 1; k < c->count - 1; k++)
            if (err[k] <= tol && (best < 0 || err[k] < err[best])) best = k;
        if (best < 0) break;
        fcurve_delete_key(c, best);
        memmove(&err[best], &err[best + 1], sizeof *err * (size_t)(c->count - best));
        removed++;
        for (int k = best - 2; k <= best + 1; k++) {
            if (k < 0 || k >= c->count) continue;
            bool can = k > 0 && k < c->count - 1 && (!selected_only || (c->keys[k].select & KEY_SEL));
            err[k] = can ? removal_error(c, k, orig, f0, ns) : 1e30f;
        }
    }
    fcurve_handles_recalc(c);
    free(orig);
    free(err);
    return removed;
}

int at_reduce(Scene* s, const AnimFilter* f, float tolerance, bool selected_only) {
    RefList l = collect(s, f);
    int removed = 0;
    for (int i = 0; i < l.n; i++) {
        FCurve* c = l.r[i].curve;
        if (!curve_editable(c)) continue;
        int r = reduce_curve(c, tolerance, selected_only);
        if (r) action_touch(l.r[i].action);
        removed += r;
    }
    free(l.r);
    return removed;
}

// ---------------------------------------------------------------------------
// Smart key, keys on twos
// ---------------------------------------------------------------------------

static bool auto_side(int h) { return h == HANDLE_AUTO || h == HANDLE_AUTO_CLAMPED || h == HANDLE_ALIGNED || h == HANDLE_PLATEAU; }

// The handles of a key the split touches stop moving on their own: aligned when both were automatic or aligned (they
// are in line), free otherwise.
static void freeze_handles(BezKey* k) {
    bool aligned = auto_side(k->hl) && auto_side(k->hr);
    k->hl = k->hr = (uint8_t)(aligned ? HANDLE_ALIGNED : HANDLE_FREE);
}

static float bez(float a, float b, float c, float d, float t) {
    float u = 1.0f - t;
    return u * u * u * a + 3.0f * u * u * t * b + 3.0f * u * t * t * c + t * t * t * d;
}

static bool split_segment(FCurve* c, int i, float frame) {
    BezKey k0 = c->keys[i], k1 = c->keys[i + 1];
    float x0 = k0.frame, y0 = k0.value, x1 = k0.rx, y1 = k0.ry, x2 = k1.lx, y2 = k1.ly, x3 = k1.frame, y3 = k1.value;
    bezpart_correct(x0, y0, &x1, &y1, &x2, &y2, x3, y3); // as fcurve_eval does
    float lo = 0.0f, hi = 1.0f, t = 0.5f;
    for (int it = 0; it < 60; it++) {
        t = 0.5f * (lo + hi);
        if (bez(x0, x1, x2, x3, t) < frame) lo = t;
        else hi = t;
    }
    float u = 1.0f - t;
    float q0x = u * x0 + t * x1, q0y = u * y0 + t * y1, q1x = u * x1 + t * x2, q1y = u * y1 + t * y2;
    float q2x = u * x2 + t * x3, q2y = u * y2 + t * y3;
    float r0x = u * q0x + t * q1x, r0y = u * q0y + t * q1y, r1x = u * q1x + t * q2x, r1y = u * q1y + t * q2y;
    float sy = u * r0y + t * r1y;
    BezKey* a = &c->keys[i];
    BezKey* b = &c->keys[i + 1];
    freeze_handles(a);
    freeze_handles(b);
    a->rx = q0x, a->ry = q0y;
    b->lx = q2x, b->ly = q2y;
    int k = fcurve_insert_ex(c, frame, sy, INTERP_BEZIER, KEYTYPE_KEYFRAME);
    if (k < 0) return false;
    BezKey* n = &c->keys[k];
    n->hl = n->hr = HANDLE_ALIGNED;
    n->lx = r0x, n->ly = r0y, n->rx = r1x, n->ry = r1y;
    n->easing = k0.easing;
    fcurve_handles_recalc(c);
    return true;
}

bool at_smart_key_curve(FCurve* c, float frame) {
    if (!curve_editable(c) || fcurve_find_key(c, frame) >= 0) return false;
    int k = fcurve_key_before(c, frame);
    if (k >= 0 && k < c->count - 1 && c->keys[k].interp == INTERP_BEZIER) return split_segment(c, k, frame);
    BezKey prev = k >= 0 ? c->keys[k] : c->keys[0];
    int n = fcurve_insert_ex(c, frame, fcurve_eval(c, frame), k >= 0 ? prev.interp : INTERP_BEZIER, KEYTYPE_KEYFRAME);
    if (n < 0) return false;
    c->keys[n].easing = prev.easing;
    c->keys[n].back = prev.back;
    c->keys[n].amplitude = prev.amplitude;
    c->keys[n].period = prev.period;
    return true;
}

int at_smart_key(Scene* s, const AnimFilter* f, float frame) {
    RefList l = collect(s, f);
    int added = 0;
    for (int i = 0; i < l.n; i++) {
        if (at_smart_key_curve(l.r[i].curve, frame)) {
            added++;
            action_touch(l.r[i].action);
        }
    }
    free(l.r);
    return added;
}

int at_bake_steps(Scene* s, const AnimFilter* f, int start, int end, int step, bool stepped) {
    if (step < 1) step = 1;
    if (end < start) return 0;
    RefList l = collect(s, f);
    int made = 0, frames = (end - start) / step + 1;
    float* v = malloc(sizeof *v * (size_t)frames);
    for (int i = 0; v && i < l.n; i++) {
        FCurve* c = l.r[i].curve;
        if (!curve_editable(c)) continue;
        for (int j = 0; j < frames; j++) v[j] = fcurve_eval(c, (float)(start + j * step));
        for (int k = c->count - 1; k >= 0; k--)
            if (c->keys[k].frame >= (float)start - 0.01f && c->keys[k].frame <= (float)end + 0.01f) fcurve_delete_key(c, k);
        for (int j = 0; j < frames; j++)
            if (fcurve_insert_ex(c, (float)(start + j * step), v[j], stepped ? INTERP_CONSTANT : INTERP_BEZIER,
                                 KEYTYPE_KEYFRAME) >= 0)
                made++;
        action_touch(l.r[i].action);
    }
    free(v);
    free(l.r);
    return made;
}

// ---------------------------------------------------------------------------
// Keys by color
// ---------------------------------------------------------------------------

int at_set_key_type(Scene* s, const AnimFilter* f, float frame, int key_type) {
    if (key_type < 0 || key_type >= KEYTYPE_COUNT) return 0;
    RefList l = collect(s, f);
    bool sel = any_selected(&l);
    int n = 0;
    for (int i = 0; i < l.n; i++) {
        FCurve* c = l.r[i].curve;
        if (!curve_editable(c)) continue;
        bool changed = false;
        for (int k = 0; k < c->count; k++) {
            BezKey* key = &c->keys[k];
            if (sel ? !(key->select & KEY_SEL) : fabsf(key->frame - frame) >= 0.01f) continue;
            key->type = (uint8_t)key_type;
            changed = true;
            n++;
        }
        if (changed) action_touch(l.r[i].action);
    }
    free(l.r);
    return n;
}

// The keys a key tool works on: the selected ones, or (none selected in the filter) the ones at frame, which are
// selected for the call and deselected after (sel_at_frame / unsel_at_frame).
static void sel_at_frame(RefList* l, float frame, bool on) {
    for (int i = 0; i < l->n; i++) {
        FCurve* c = l->r[i].curve;
        if (!curve_editable(c)) continue;
        for (int k = 0; k < c->count; k++)
            if (fabsf(c->keys[k].frame - frame) < 0.01f) c->keys[k].select = on ? KEY_SEL : 0;
    }
}

static int count_selected(const FCurve* c) {
    int n = 0;
    for (int k = 0; k < c->count; k++) n += (c->keys[k].select & KEY_SEL) ? 1 : 0;
    return n;
}

typedef enum { KEYOP_INTERP, KEYOP_HANDLES, KEYOP_SMOOTH } KeyOp;

static int key_op(Scene* s, const AnimFilter* f, float frame, int op, int value, float factor) {
    RefList l = collect(s, f);
    bool sel = any_selected(&l);
    if (!sel) sel_at_frame(&l, frame, true);
    int n = 0;
    for (int i = 0; i < l.n; i++) {
        FCurve* c = l.r[i].curve;
        if (!curve_editable(c)) continue;
        int k = count_selected(c);
        if (!k) continue;
        if (op == KEYOP_INTERP) fcurve_set_interp_selected(c, value);
        else if (op == KEYOP_HANDLES) fcurve_set_handles_selected(c, value);
        else fcurve_smooth(c, factor);
        n += k;
        action_touch(l.r[i].action);
    }
    if (!sel) sel_at_frame(&l, frame, false);
    free(l.r);
    return n;
}

int at_set_interp(Scene* s, const AnimFilter* f, float frame, int interp) {
    if (interp < 0 || interp >= INTERP_COUNT) return 0;
    return key_op(s, f, frame, KEYOP_INTERP, interp, 0.0f);
}

int at_set_handles(Scene* s, const AnimFilter* f, float frame, int handle_type) {
    if (handle_type < 0 || handle_type >= HANDLE_COUNT) return 0;
    return key_op(s, f, frame, KEYOP_HANDLES, handle_type, 0.0f);
}

int at_smooth(Scene* s, const AnimFilter* f, float frame, float factor) { return key_op(s, f, frame, KEYOP_SMOOTH, 0, factor); }

int at_select_key_type(Scene* s, const AnimFilter* f, int key_type, bool extend) {
    RefList l = collect(s, f);
    int n = 0;
    for (int i = 0; i < l.n; i++) {
        FCurve* c = l.r[i].curve;
        for (int k = 0; k < c->count; k++) {
            BezKey* key = &c->keys[k];
            if (key->type == key_type) {
                key->select = KEY_SEL;
                n++;
            } else if (!extend) {
                key->select = 0;
            }
        }
    }
    free(l.r);
    return n;
}

// ---------------------------------------------------------------------------
// Poses
// ---------------------------------------------------------------------------

int at_pose_apply(Armature* a, const Action* act, float blend, bool flipped, bool only_selected) {
    if (!a || !act) return 0;
    bool any_sel = only_selected && armature_selected_count(a) > 0;
    float t = blend < 0.0f ? 0.0f : (blend > 1.0f ? 1.0f : blend);
    int n = 0;
    for (int b = 0; b < a->bone_count; b++) {
        Bone* bone = &a->bones[b];
        if (any_sel && !bone->select) continue;
        char src[TL_BONE_NAME_LEN];
        if (flipped) bone_mirror_name(bone->name, src, sizeof src);
        else snprintf(src, sizeof src, "%s", bone->name);
        float v[10] = { bone->loc.x,   bone->loc.y,   bone->loc.z,   bone->quat[1], bone->quat[2],
                        bone->quat[3], bone->scale.x, bone->scale.y, bone->scale.z, bone->quat[0] };
        bool found = false;
        for (int ch = 0; ch < 10; ch++) {
            const FCurve* c = action_find_curve_c(act, src, ch, NULL);
            if (!c || !c->count) continue;
            v[ch] = fcurve_eval(c, c->keys[0].frame);
            found = true;
        }
        if (!found) continue;
        vec3 loc = v3(v[0], v[1], v[2]), sc = v3(v[6], v[7], v[8]);
        float q[4] = { v[9], v[3], v[4], v[5] }, r[4];
        if (flipped) anim_mirror_bone_values(&loc, q);
        bone->loc = v3_add(bone->loc, v3_scale(v3_sub(loc, bone->loc), t));
        bone->scale = v3_add(bone->scale, v3_scale(v3_sub(sc, bone->scale), t));
        quat_normalize(q);
        quat_slerp(bone->quat, q, t, r);
        memcpy(bone->quat, r, sizeof r);
        n++;
    }
    if (n) armature_update(a);
    return n;
}

// ---------------------------------------------------------------------------
// Locators
// ---------------------------------------------------------------------------

static mat4 target_world(const Scene* s, int object, int bone) {
    const Object* o = &s->objects[object];
    mat4 w = object_matrix(o);
    if (bone < 0) return w;
    const Armature* a = anim_object_armature((Scene*)s, object);
    if (!a || bone >= a->bone_count) return w;
    return mat4_mul(w, a->bones[bone].pose);
}

static const char* target_name(const Scene* s, int object, int bone) {
    if (bone >= 0) {
        const Armature* a = anim_object_armature((Scene*)s, object);
        if (a && bone < a->bone_count) return a->bones[bone].name;
    }
    return s->objects[object].name;
}

static bool is_locator_con(const BoneConstraint* c) {
    return (c->type == CON_COPY_TRANSFORMS || c->type == CON_DAMPED_TRACK) && strncmp(c->target_obj, "LOC_", 4) == 0;
}

static int find_object(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

// Position of the constraint toward a locator in the target's stack, -1.
static int locator_con(Scene* s, int object, int bone) {
    ConOwnerRef o = { object, bone };
    int n = con_stack_count(s, o);
    for (int i = n - 1; i >= 0; i--) {
        const BoneConstraint* c = con_stack_get(s, o, i);
        if (c && is_locator_con(c) && find_object(s, c->target_obj) >= 0) return i;
    }
    return -1;
}

int at_locator_of(const Scene* s, int object, int bone) {
    if (object < 0 || object >= s->object_count) return -1;
    int pos = locator_con((Scene*)s, object, bone);
    if (pos < 0) return -1;
    ConOwnerRef o = { object, bone };
    return find_object(s, con_stack_get((Scene*)s, o, pos)->target_obj);
}

static void evaluate_at(Scene* s, float frame) {
    anim_evaluate_scene(s, frame);
    scene_update_world(s);
}

int at_bake_to_locator(Scene* s, int object, int bone, int start, int end, bool aim, float aim_distance) {
    if (object < 0 || object >= s->object_count || end < start) return -1;
    if (bone >= 0) {
        const Armature* a = anim_object_armature(s, object);
        if (!a || bone >= a->bone_count || s->objects[object].type != OBJ_ARMATURE) return -1;
    }
    int frames = end - start + 1;
    mat4* rec = malloc(sizeof *rec * (size_t)frames);
    if (!rec) return -1;
    if (aim_distance <= 0.0f) aim_distance = 1.0f;
    for (int i = 0; i < frames; i++) {
        evaluate_at(s, (float)(start + i));
        rec[i] = target_world(s, object, bone);
    }
    char name[TL_NAME_LEN], tname[TL_NAME_LEN];
    snprintf(tname, sizeof tname, "%s", target_name(s, object, bone));
    snprintf(name, sizeof name, "LOC_%.*s", TL_NAME_LEN - 8, tname);
    vec3 p0 = v3(rec[0].m[12], rec[0].m[13], rec[0].m[14]);
    int n0 = s->object_count, active = s->active;
    bool* sel = malloc((size_t)(n0 ? n0 : 1)); // scene_add_empty selects only the new one: the selection comes back
    for (int i = 0; sel && i < n0; i++) sel[i] = s->objects[i].selected;
    int li = scene_add_empty(s, p0);
    if (li < 0) {
        free(sel);
        free(rec);
        return -1;
    }
    for (int i = 0; sel && i < n0; i++) s->objects[i].selected = sel[i];
    free(sel);
    s->active = active;
    scene_rename_object(s, li, name);
    s->objects[li].empty_size = aim ? 0.15f : 0.3f;
    s->objects[li].selected = false;
    for (int i = 0; i < frames; i++) {
        Object* L = &s->objects[li];
        if (aim) {
            vec3 y = v3_norm(v3(rec[i].m[4], rec[i].m[5], rec[i].m[6]));
            L->loc = v3_add(v3(rec[i].m[12], rec[i].m[13], rec[i].m[14]), v3_scale(y, aim_distance));
            L->rot = v3(0, 0, 0);
            L->scale = v3(1, 1, 1);
        } else {
            mat4 r;
            vec3 loc, sc;
            mat4_decompose(rec[i], &loc, &r, &sc);
            L->loc = loc;
            L->rot = i ? mat4_to_euler_compat(r, L->rot) : mat4_to_euler_xyz(r);
            L->scale = sc;
        }
        anim_key_object(s, li, (float)(start + i), aim ? KEY_LOC : KEY_ALL, 0, 0);
    }
    free(rec);
    ConOwnerRef o = { object, bone };
    int pos = con_stack_add(s, o, aim ? CON_DAMPED_TRACK : CON_COPY_TRANSFORMS);
    BoneConstraint* c = pos >= 0 ? con_stack_get(s, o, pos) : NULL;
    if (c) {
        snprintf(c->target_obj, sizeof c->target_obj, "%s", s->objects[li].name);
        c->target[0] = '\0';
        if (aim) c->track = 1; // +Y, Blender's default
        snprintf(c->name, sizeof c->name, "%s", aim ? "Aim Locator" : "Locator");
        rig_touch(s);
        rig_mark_dirty(s);
    }
    evaluate_at(s, (float)s->frame_current);
    return li;
}

int at_bake_from_locator(Scene* s, int object, int bone, int start, int end) {
    if (object < 0 || object >= s->object_count || end < start) return 0;
    int pos = locator_con(s, object, bone);
    if (pos < 0) return 0;
    ConOwnerRef o = { object, bone };
    int li = find_object(s, con_stack_get(s, o, pos)->target_obj);
    int frames = end - start + 1;
    // The final transform of every frame, while the locator still drives it
    float* rec = malloc(sizeof *rec * 10 * (size_t)frames);
    mat4* wrec = malloc(sizeof *wrec * (size_t)frames);
    if (!rec || !wrec) {
        free(rec);
        free(wrec);
        return 0;
    }
    Armature* arm = bone >= 0 ? anim_object_armature(s, object) : NULL;
    for (int i = 0; i < frames; i++) {
        evaluate_at(s, (float)(start + i));
        float* r = &rec[i * 10];
        if (arm) {
            Armature tmp; // the constrained (visual) channels
            const Bone* b = &arm->bones[bone];
            Bone vb = *b;
            if (armature_copy(&tmp, arm)) {
                armature_apply_visual(&tmp, false);
                vb = tmp.bones[bone];
                armature_free(&tmp);
            }
            r[0] = vb.loc.x, r[1] = vb.loc.y, r[2] = vb.loc.z;
            r[3] = vb.quat[0], r[4] = vb.quat[1], r[5] = vb.quat[2], r[6] = vb.quat[3];
            r[7] = vb.scale.x, r[8] = vb.scale.y, r[9] = vb.scale.z;
        } else {
            wrec[i] = object_matrix(&s->objects[object]);
        }
    }
    con_stack_op(s, o, pos, CONOP_DELETE, 0);
    // The locator goes away (the selection of the others kept)
    if (li >= 0) {
        int n = s->object_count;
        bool* sel = malloc((size_t)n);
        if (sel) {
            for (int i = 0; i < n; i++) sel[i] = s->objects[i].selected, s->objects[i].selected = i == li;
            int active = s->active;
            scene_delete_selected(s, NULL, 0);
            for (int i = 0, j = 0; i < n; i++) {
                if (i == li) continue;
                if (j < s->object_count) s->objects[j].selected = sel[i];
                j++;
            }
            s->active = active == li ? -1 : (active > li ? active - 1 : active);
            free(sel);
        }
        if (li < object) object--;
    }
    rig_touch(s);
    rig_mark_dirty(s);
    for (int i = 0; i < frames; i++) {
        float f = (float)(start + i);
        if (arm) {
            arm = anim_object_armature(s, object);
            if (!arm) break;
            Bone* b = &arm->bones[bone];
            const float* r = &rec[i * 10];
            b->loc = v3(r[0], r[1], r[2]);
            b->quat[0] = r[3], b->quat[1] = r[4], b->quat[2] = r[5], b->quat[3] = r[6];
            b->scale = v3(r[7], r[8], r[9]);
            armature_update(arm);
            anim_key_bone(s, object, bone, f, KEY_ALL, 0, 0);
        } else {
            evaluate_at(s, f); // the parent's placement of this frame, the locator's constraint gone
            Object* ob = &s->objects[object];
            mat4 pinv;
            if (!mat4_inverse(ob->parent_mat, &pinv)) pinv = mat4_identity();
            mat4 local = mat4_mul(pinv, wrec[i]), r;
            vec3 loc, sc;
            mat4_decompose(local, &loc, &r, &sc);
            ob->loc = loc;
            ob->rot = i ? mat4_to_euler_compat(r, ob->rot) : mat4_to_euler_xyz(r);
            ob->scale = sc;
            anim_key_object(s, object, f, KEY_ALL, 0, 0);
        }
    }
    free(rec);
    free(wrec);
    evaluate_at(s, (float)s->frame_current);
    return frames;
}

// ---------------------------------------------------------------------------
// Markers by character
// ---------------------------------------------------------------------------

const char* at_character_of(const Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return "";
    const Object* o = &s->objects[object];
    if (o->type == OBJ_ARMATURE) return o->name;
    if (o->parent >= 0 && o->parent < s->object_count && s->objects[o->parent].type == OBJ_ARMATURE)
        return s->objects[o->parent].name;
    int d = object_deform_armature(s, o);
    if (d >= 0 && d < s->object_count) return s->objects[d].name;
    return o->name;
}

bool at_marker_shown(const Scene* s, const TimeMarker* m, const char* character) {
    (void)s;
    return !m->owner[0] || (character && strcmp(m->owner, character) == 0);
}

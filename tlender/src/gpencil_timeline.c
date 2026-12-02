// Grease Pencil keyframes in the animation editors (gpencil_timeline.h).
#include "gpencil_timeline.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scene.h"

static bool filter_takes_gp(const AnimFilter* f) {
    return !f->shape_keys && !f->set && !(f->object >= 0 && f->all_bones);
}

bool gp_anim_object_shown(const Scene* s, int object, const AnimFilter* f) {
    if (!filter_takes_gp(f) || object < 0 || object >= s->object_count) return false;
    const Object* o = &s->objects[object];
    if (!object_gpencil_c(s, o)) return false;
    if (f->object >= 0 && f->object != object) return false;
    return !f->selected_only || o->selected;
}

// True when an earlier shown object has the same slot (Alt+D)
static bool slot_done(const Scene* s, int object, const AnimFilter* f) {
    for (int i = 0; i < object; i++)
        if (s->objects[i].type == s->objects[object].type && s->objects[i].gpencil == s->objects[object].gpencil &&
            gp_anim_object_shown(s, i, f))
            return true;
    return false;
}

// The shown slot of object, once (NULL: not shown, or already visited)
static GpData* shown_data(Scene* s, int object, const AnimFilter* f) {
    if (!gp_anim_object_shown(s, object, f) || slot_done(s, object, f)) return NULL;
    return object_gpencil(s, &s->objects[object]);
}

int gp_anim_rows(const Scene* s, const AnimFilter* f, GpAnimRow* out, int cap) {
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        if (!gp_anim_object_shown(s, i, f) || slot_done(s, i, f)) continue;
        const GpData* g = object_gpencil_c(s, &s->objects[i]);
        if (n < cap) out[n++] = (GpAnimRow){ i, -1 };
        for (int l = g->layer_count - 1; l >= 0 && n < cap; l--) out[n++] = (GpAnimRow){ i, l };
    }
    return n;
}

void gp_anim_each_key(Scene* s, const AnimFilter* f, GpAnimKeyFn fn, void* user) {
    for (int i = 0; i < s->object_count; i++) {
        GpData* g = shown_data(s, i, f);
        if (!g) continue;
        for (int l = 0; l < g->layer_count; l++)
            for (int k = 0; k < g->layers[l].frame_count; k++) fn(user, i, l, &g->layers[l].frames[k]);
    }
}

void gp_anim_row_each_key(Scene* s, const GpAnimRow* row, GpAnimKeyFn fn, void* user) {
    if (row->object < 0 || row->object >= s->object_count) return;
    GpData* g = object_gpencil(s, &s->objects[row->object]);
    if (!g) return;
    for (int l = 0; l < g->layer_count; l++) {
        if (row->layer >= 0 && l != row->layer) continue;
        for (int k = 0; k < g->layers[l].frame_count; k++) fn(user, row->object, l, &g->layers[l].frames[k]);
    }
}

int gp_anim_keytype_of(int gp_type) {
    switch (gp_type) {
    case GP_KEY_EXTREME: return KEYTYPE_EXTREME;
    case GP_KEY_BREAKDOWN: return KEYTYPE_BREAKDOWN;
    case GP_KEY_JITTER: return KEYTYPE_JITTER;
    case GP_KEY_MOVING_HOLD: return KEYTYPE_MOVING_HOLD;
    default: return KEYTYPE_KEYFRAME;
    }
}

int gp_anim_keytype_to(int keytype) {
    switch (keytype) {
    case KEYTYPE_EXTREME: return GP_KEY_EXTREME;
    case KEYTYPE_BREAKDOWN: return GP_KEY_BREAKDOWN;
    case KEYTYPE_JITTER: return GP_KEY_JITTER;
    case KEYTYPE_MOVING_HOLD: return GP_KEY_MOVING_HOLD;
    default: return GP_KEY_KEYFRAME;
    }
}

static void count_fn(void* user, int object, int layer, GpFrame* k) {
    (void)object, (void)layer;
    *(int*)user += k->select;
}

int gp_anim_selected_count(Scene* s, const AnimFilter* f) {
    int n = 0;
    gp_anim_each_key(s, f, count_fn, &n);
    return n;
}

typedef struct SelOp {
    float f0, f1;
    int action; // 0 select, 1 deselect, 2 invert: the keys in [f0, f1]
    bool clear; // the others deselected
    bool found;
} SelOp;

static void sel_fn(void* user, int object, int layer, GpFrame* k) {
    (void)object, (void)layer;
    SelOp* op = user;
    if ((float)k->frame >= op->f0 && (float)k->frame <= op->f1) {
        k->select = op->action == 2 ? !k->select : op->action == 0;
        op->found = true;
    } else if (op->clear) {
        k->select = false;
    }
}

void gp_anim_select_all(Scene* s, const AnimFilter* f, int action) {
    SelOp op = { -INFINITY, INFINITY, action, false, false };
    gp_anim_each_key(s, f, sel_fn, &op);
}

bool gp_anim_select_at(Scene* s, const AnimFilter* f, int frame, bool extend) {
    SelOp op = { (float)frame - 0.01f, (float)frame + 0.01f, 0, !extend, false };
    gp_anim_each_key(s, f, sel_fn, &op);
    return op.found;
}

void gp_anim_box(Scene* s, const AnimFilter* f, float f0, float f1, int mode) {
    SelOp op = { fminf(f0, f1), fmaxf(f0, f1), mode == 2 ? 1 : 0, mode == 0, false };
    gp_anim_each_key(s, f, sel_fn, &op);
}

void gp_anim_select_side(Scene* s, const AnimFilter* f, int frame, bool right, bool extend) {
    SelOp op = { right ? (float)frame : -INFINITY, right ? INFINITY : (float)frame, 0, !extend, false };
    gp_anim_each_key(s, f, sel_fn, &op);
}

void gp_anim_row_select(Scene* s, const GpAnimRow* row, float f0, float f1, bool select) {
    SelOp op = { f0, f1, select ? 0 : 1, false, false };
    gp_anim_row_each_key(s, row, sel_fn, &op);
}

int gp_anim_move_selected(Scene* s, const AnimFilter* f, int delta) {
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        GpData* g = shown_data(s, i, f);
        for (int l = 0; g && l < g->layer_count; l++)
            if (!g->layers[l].lock) n += gp_layer_frames_move_selected(&g->layers[l], delta);
    }
    return n;
}

int gp_anim_delete_selected(Scene* s, const AnimFilter* f) {
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        GpData* g = shown_data(s, i, f);
        for (int l = 0; g && l < g->layer_count; l++)
            if (!g->layers[l].lock) n += gp_layer_frames_delete_selected(&g->layers[l]);
    }
    return n;
}

int gp_anim_set_type_selected(Scene* s, const AnimFilter* f, int keytype) {
    int n = 0, type = gp_anim_keytype_to(keytype);
    for (int i = 0; i < s->object_count; i++) {
        GpData* g = shown_data(s, i, f);
        for (int l = 0; g && l < g->layer_count; l++) {
            if (g->layers[l].lock) continue;
            for (int k = 0; k < g->layers[l].frame_count; k++)
                if (g->layers[l].frames[k].select) {
                    g->layers[l].frames[k].key_type = (uint8_t)type;
                    gp_settings_changed(g); // the onion's key filter
                    n++;
                }
        }
    }
    return n;
}

typedef struct AdjKey {
    float frame, best;
    int dir;
    bool found;
} AdjKey;

static void adj_fn(void* user, int object, int layer, GpFrame* k) {
    (void)object, (void)layer;
    AdjKey* a = user;
    float f = (float)k->frame;
    if (a->dir > 0 ? f <= a->frame + 0.01f : f >= a->frame - 0.01f) return;
    if (!a->found || (a->dir > 0 ? f < a->best : f > a->best)) a->best = f;
    a->found = true;
}

bool gp_anim_adjacent_key(Scene* s, const AnimFilter* f, float frame, int dir, float* out) {
    AdjKey a = { frame, 0.0f, dir, false };
    gp_anim_each_key(s, f, adj_fn, &a);
    if (a.found) *out = a.best;
    return a.found;
}

bool gp_anim_drag_begin(GpKeyDrag* d, Scene* s, const AnimFilter* f) {
    memset(d, 0, sizeof *d);
    if (!gp_anim_selected_count(s, f)) return false;
    d->active = gp_undo_capture(&d->before, s);
    return d->active;
}

// The n keys of add (sorted by frame, their drawings borrowed) put into l at frame + delta in one pass, sharing the
// drawings; a key already on a target frame is replaced. The new ones get `select`; deselect_old clears the others.
// False without memory (l unchanged).
static bool merge_keys(GpLayer* l, const GpFrame* add, int n, int delta, bool select, bool deselect_old) {
    GpFrame* out = malloc(sizeof *out * (size_t)(l->frame_count + n));
    if (!out) return false;
    // retained before any release: add may borrow the drawing of a key replaced here
    for (int j = 0; j < n; j++) gp_drawing_retain(add[j].drawing);
    int i = 0, j = 0, count = 0;
    while (i < l->frame_count || j < n) {
        if (j == n || (i < l->frame_count && l->frames[i].frame < add[j].frame + delta)) {
            out[count] = l->frames[i++];
            if (deselect_old) out[count].select = false;
        } else {
            if (i < l->frame_count && l->frames[i].frame == add[j].frame + delta)
                gp_drawing_release(l->frames[i++].drawing);
            out[count] = add[j++];
            out[count].frame += delta;
            out[count].select = select;
        }
        count++;
    }
    l->frame_cap = l->frame_count + n;
    l->frame_count = count;
    free(l->frames);
    l->frames = out;
    return true;
}

static int layer_selected(const GpLayer* l) {
    int n = 0;
    for (int k = 0; k < l->frame_count; k++) n += l->frames[k].select;
    return n;
}

static void layer_take_selected(const GpLayer* l, GpFrame* out) {
    for (int k = 0, n = 0; k < l->frame_count; k++)
        if (l->frames[k].select) out[n++] = l->frames[k];
}

// Copies of the selected keys of the unlocked layers at frame + delta; the copies become those layers' selection
static void duplicate_selected(Scene* s, const AnimFilter* f, int delta) {
    for (int i = 0; i < s->object_count; i++) {
        GpData* g = shown_data(s, i, f);
        for (int l = 0; g && l < g->layer_count; l++) {
            GpLayer* layer = &g->layers[l];
            int n = layer->lock ? 0 : layer_selected(layer);
            if (!n) continue;
            GpFrame* src = malloc(sizeof *src * (size_t)n); // the originals, read before any is replaced
            if (!src) continue;
            layer_take_selected(layer, src);
            merge_keys(layer, src, n, delta, true, true);
            free(src);
        }
    }
}

bool gp_anim_duplicate_begin(GpKeyDrag* d, Scene* s, const AnimFilter* f) {
    if (!gp_anim_drag_begin(d, s, f)) return false;
    d->duplicate = true;
    return true;
}

bool gp_anim_drag_set(GpKeyDrag* d, Scene* s, const AnimFilter* f, int delta) {
    if (!d->active || delta == d->delta) return false;
    if (!gp_undo_restore(&d->before, s)) return false;
    if (!d->duplicate) gp_anim_move_selected(s, f, delta);
    else if (delta) duplicate_selected(s, f, delta);
    d->delta = delta;
    return true;
}

void gp_anim_drag_end(GpKeyDrag* d) {
    gp_undo_free(&d->before);
    d->delta = 0;
    d->active = false;
    d->duplicate = false;
}

// --- The key clipboard -----------------------------------------------------------------------------------------------------
typedef struct ClipLayer {
    uint32_t uid;                         // the GpData it came from
    char object[sizeof((Object*)0)->name]; // and the object showing it
    char name[GP_NAME_LEN];
    int first, count;                     // its keys in s_clip.keys, sorted by frame
} ClipLayer;

static struct {
    ClipLayer* layers;
    GpFrame* keys; // one reference to each drawing
    int layer_count, key_count;
    int first_frame; // the earliest copied key's
} s_clip;

bool gp_anim_clipboard_empty(void) { return !s_clip.key_count; }

void gp_anim_clipboard_clear(void) {
    for (int k = 0; k < s_clip.key_count; k++) gp_drawing_release(s_clip.keys[k].drawing);
    free(s_clip.keys);
    free(s_clip.layers);
    memset(&s_clip, 0, sizeof s_clip);
}

int gp_anim_copy(Scene* s, const AnimFilter* f) {
    int layers = 0, keys = 0;
    for (int i = 0; i < s->object_count; i++) {
        const GpData* g = shown_data(s, i, f);
        for (int l = 0; g && l < g->layer_count; l++) {
            int n = layer_selected(&g->layers[l]);
            layers += n > 0;
            keys += n;
        }
    }
    if (!keys) return 0;
    ClipLayer* cl = calloc((size_t)layers, sizeof *cl);
    GpFrame* ck = malloc(sizeof *ck * (size_t)keys);
    if (!cl || !ck) {
        free(cl);
        free(ck);
        return 0;
    }
    int at_layer = 0, at_key = 0, first = 0;
    for (int i = 0; i < s->object_count; i++) {
        const GpData* g = shown_data(s, i, f);
        for (int l = 0; g && l < g->layer_count; l++) {
            int n = layer_selected(&g->layers[l]);
            if (!n) continue;
            ClipLayer* c = &cl[at_layer++];
            c->uid = g->uid;
            snprintf(c->object, sizeof c->object, "%s", s->objects[i].name);
            snprintf(c->name, sizeof c->name, "%s", g->layers[l].name);
            c->first = at_key;
            c->count = n;
            layer_take_selected(&g->layers[l], ck + at_key);
            if (!at_key || ck[at_key].frame < first) first = ck[at_key].frame;
            for (int k = 0; k < n; k++) gp_drawing_retain(ck[at_key + k].drawing);
            at_key += n;
        }
    }
    gp_anim_clipboard_clear(); // after the new references were taken
    s_clip.layers = cl;
    s_clip.keys = ck;
    s_clip.layer_count = layers;
    s_clip.key_count = keys;
    s_clip.first_frame = first;
    return keys;
}

int gp_anim_copy_editor(Scene* s, const AnimFilter* f, bool graph) {
    int curves = anim_keys_copy(s, f), gp = graph ? 0 : gp_anim_copy(s, f);
    if (curves && !gp) gp_anim_clipboard_clear(); // Ctrl+V must not paste older drawings along with these curves
    return curves + gp;
}

// The shown object a copied layer came from: by its name, else by its data's uid; -1
static int origin_object(const Scene* s, const AnimFilter* f, const ClipLayer* c) {
    for (int i = 0; i < s->object_count; i++)
        if (gp_anim_object_shown(s, i, f) && strcmp(s->objects[i].name, c->object) == 0) return i;
    for (int i = 0; i < s->object_count; i++)
        if (gp_anim_object_shown(s, i, f) && object_gpencil_c(s, &s->objects[i])->uid == c->uid) return i;
    return -1;
}

int gp_anim_paste(Scene* s, const AnimFilter* f, int frame, int* skipped) {
    int pasted = 0, out = 0;
    for (int i = 0; i < s_clip.layer_count; i++) {
        const ClipLayer* c = &s_clip.layers[i];
        bool by_name = s_clip.layer_count > 1; // one copied layer goes to the active one, whatever its name
        int object = by_name ? origin_object(s, f, c) : -1;
        if (object < 0) object = s->active;
        GpData* g = gp_anim_object_shown(s, object, f) ? object_gpencil(s, &s->objects[object]) : NULL;
        int to = g && !by_name ? g->layer_active : -1;
        for (int l = 0; g && by_name && to < 0 && l < g->layer_count; l++)
            if (strcmp(g->layers[l].name, c->name) == 0) to = l;
        if (g && to >= 0 && to < g->layer_count && !g->layers[to].lock &&
            merge_keys(&g->layers[to], s_clip.keys + c->first, c->count, frame - s_clip.first_frame, false, false))
            pasted += c->count;
        else
            out++;
    }
    if (skipped) *skipped = out;
    return pasted;
}

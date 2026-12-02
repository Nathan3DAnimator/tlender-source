// Grease Pencil Edit Mode by whole strokes (gpencil_edit.h): picking and the selection (slice M1), G / R / S (slice M2).
#include "gpencil_edit.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gpencil_internal.h"
#include "scene.h"
#include "view3d.h"

static GpData* edit_data(struct Scene* s, int object) {
    return object >= 0 && object < s->object_count ? object_gpencil(s, &s->objects[object]) : NULL;
}

static const GpData* edit_data_c(const struct Scene* s, int object) {
    return object >= 0 && object < s->object_count ? object_gpencil_c(s, &s->objects[object]) : NULL;
}

// The keyframe of layer li that can be edited at `frame`: shown, on a visible and unlocked layer; NULL
static GpFrame* editable_frame(const GpData* g, int li, int frame) {
    const GpLayer* l = &g->layers[li];
    int at = l->hide || l->lock ? -1 : gp_layer_frame_at(l, frame);
    return at >= 0 ? &l->frames[at] : NULL;
}

bool gp_edit_pick(const struct Scene* s, int object, const struct View3D* v, int frame, float mx, float my, float max_px,
                  GpStrokeRef* out) {
    if (object < 0 || object >= s->object_count) return false;
    GpStrokeRef hit = { -1, -1, -1 };
    float d = gp_pick_strokes(s, &s->objects[object], v, frame, mx, my, max_px, true, &hit.layer, &hit.frame_index,
                              &hit.stroke);
    if (d < 0.0f || hit.layer < 0) return false;
    if (out) *out = hit;
    return true;
}

// The flag a stroke gets when `op` meets a stroke that is (in) or is not inside what was picked
static bool sel_after(int op, bool was, bool in) {
    switch (op) {
    case GP_SEL_ADD: return was || in;
    case GP_SEL_SUB: return was && !in;
    case GP_SEL_TOGGLE: return was != in;
    default: return in;
    }
}

// Stroke k of the frame's drawing selected or not: the header made exclusive only on a real change. 1 when it changed.
static int set_flag(GpFrame* f, int k, bool on) {
    if (gp_drawing_sel_get(f->drawing, k) == on) return 0;
    GpDrawing* d = gp_frame_drawing_sel_mutable(f);
    return d && gp_drawing_sel_set(d, k, on) && gp_drawing_sel_get(d, k) == on ? 1 : 0;
}

int gp_edit_select_pick(struct Scene* s, int object, const struct View3D* v, int frame, float mx, float my, float max_px,
                        int op) {
    GpData* g = edit_data(s, object);
    if (!g) return 0;
    GpStrokeRef hit = { -1, -1, -1 };
    bool found = gp_edit_pick(s, object, v, frame, mx, my, max_px, &hit);
    if (!found && op != GP_SEL_SET) return 0;
    if (op != GP_SEL_SET) { // only the stroke hit changes
        GpFrame* f = &g->layers[hit.layer].frames[hit.frame_index];
        return set_flag(f, hit.stroke, sel_after(op, gp_drawing_sel_get(f->drawing, hit.stroke), true));
    }
    int changed = 0; // the hit alone (nothing hit: everything off)
    for (int li = 0; li < g->layer_count; li++) {
        GpFrame* f = editable_frame(g, li, frame);
        if (!f) continue;
        bool mine = found && li == hit.layer;
        if (mine) changed += set_flag(f, hit.stroke, true);
        int others = f->drawing->sel_count - (mine && gp_drawing_sel_get(f->drawing, hit.stroke));
        for (int k = 0; others > 0 && k < f->drawing->stroke_count; k++) {
            if ((mine && k == hit.stroke) || !gp_drawing_sel_get(f->drawing, k)) continue;
            changed += set_flag(f, k, false);
            others--;
        }
    }
    return changed;
}

typedef struct EditBox {
    const View3D* v;
    mat4 mvp;
    float x0, y0, x1, y1;
} EditBox;

// 1: the box's screen rectangle is fully inside, -1: fully outside, 0: look at the points (also when it does not project)
static int box_rect_side(const EditBox* e, vec3 lo, vec3 hi) {
    float r[4];
    if (!gp_screen_box(e->v, &e->mvp, lo, hi, r)) return 0;
    if (r[2] < e->x0 || r[0] > e->x1 || r[3] < e->y0 || r[1] > e->y1) return -1;
    return r[0] >= e->x0 && r[2] <= e->x1 && r[1] >= e->y0 && r[3] <= e->y1 ? 1 : 0;
}

// Any point of the stroke projected inside the box (Blender's Stroke selection mode)
static bool box_touches(const EditBox* e, const GpBlock* bk, int k) {
    vec3 lo, hi;
    if (gp_block_stroke_bounds(bk, k, &lo, &hi)) {
        int side = box_rect_side(e, lo, hi);
        if (side) return side > 0;
    }
    const GpStroke* st = &bk->strokes[k];
    for (int i = 0; i < st->count; i++) {
        float x, y;
        if (gp_screen_point(e->v, &e->mvp, bk->points[st->first + i].co, &x, &y) && x >= e->x0 && x <= e->x1 && y >= e->y0 &&
            y <= e->y1)
            return true;
    }
    return false;
}

int gp_edit_select_box(struct Scene* s, int object, const struct View3D* v, int frame, float x0, float y0, float x1,
                       float y1, int op) {
    GpData* g = edit_data(s, object);
    if (!g) return 0;
    EditBox e = { v, mat4_mul(v->viewproj, object_matrix(&s->objects[object])), fminf(x0, x1), fminf(y0, y1), fmaxf(x0, x1),
                  fmaxf(y0, y1) };
    int changed = 0;
    for (int li = 0; li < g->layer_count; li++) {
        GpFrame* f = editable_frame(g, li, frame);
        if (!f) continue;
        for (int j = 0; j < f->drawing->block_count; j++) {
            // the blocks are never changed here: the pointer stays good while the header is copied
            const GpBlock* bk = f->drawing->blocks[j];
            int first = f->drawing->block_first[j];
            vec3 lo, hi;
            bool outside = gp_block_bounds(bk, &lo, &hi) && box_rect_side(&e, lo, hi) < 0;
            if (outside && (op != GP_SEL_SET || !f->drawing->sel_count)) continue;
            for (int k = 0; k < bk->stroke_count; k++) {
                bool in = !outside && box_touches(&e, bk, k);
                changed += set_flag(f, first + k, sel_after(op, gp_drawing_sel_get(f->drawing, first + k), in));
            }
        }
    }
    return changed;
}

int gp_edit_select_all(struct Scene* s, int object, int frame, int action) {
    GpData* g = edit_data(s, object);
    if (!g) return 0;
    int changed = 0;
    for (int li = 0; li < g->layer_count; li++) {
        GpFrame* f = editable_frame(g, li, frame);
        if (!f) continue;
        int n = f->drawing->stroke_count, count = f->drawing->sel_count;
        if ((action == 0 && count == n) || (action == 1 && !count)) continue;
        for (int k = 0; k < n; k++)
            changed += set_flag(f, k, action == 0 ? true : action == 1 ? false : !gp_drawing_sel_get(f->drawing, k));
    }
    return changed;
}

int gp_edit_selected_count(const struct Scene* s, int object, int frame) {
    const GpData* g = edit_data_c(s, object);
    int count = 0;
    for (int li = 0; g && li < g->layer_count; li++) {
        const GpFrame* f = editable_frame(g, li, frame);
        if (f) count += f->drawing->sel_count;
    }
    return count;
}

bool gp_edit_selection_center(const struct Scene* s, int object, int frame, vec3* world) {
    const GpData* g = edit_data_c(s, object);
    double sum[3] = { 0.0, 0.0, 0.0 };
    long long n = 0;
    for (int li = 0; g && li < g->layer_count; li++) {
        const GpFrame* f = editable_frame(g, li, frame);
        const GpDrawing* d = f ? f->drawing : NULL;
        for (int k = 0; d && d->sel_count && k < d->stroke_count; k++) {
            if (!gp_drawing_sel_get(d, k)) continue;
            const GpPoint* p = NULL;
            const GpStroke* st = gp_drawing_stroke(d, k, &p);
            for (int i = 0; i < st->count; i++) sum[0] += p[i].co.x, sum[1] += p[i].co.y, sum[2] += p[i].co.z;
            n += st->count;
        }
    }
    if (!n) return false;
    // an affine matrix keeps the mean: the points' mean in object space, then into the world
    vec3 mean = v3((float)(sum[0] / (double)n), (float)(sum[1] / (double)n), (float)(sum[2] / (double)n));
    *world = mat4_mul_point(object_matrix(&s->objects[object]), mean);
    return true;
}

int gp_edit_select_material(struct Scene* s, int object, int frame, int mat, bool select) {
    GpData* g = edit_data(s, object);
    if (!g) return 0;
    int slots = s->objects[object].slot_count;
    int changed = 0;
    for (int li = 0; li < g->layer_count; li++) {
        GpFrame* f = editable_frame(g, li, frame);
        for (int k = 0; f && k < f->drawing->stroke_count; k++) {
            int m = gp_drawing_stroke(f->drawing, k, NULL)->mat;
            if (slots > 0 && m >= slots) m = slots - 1; // as drawn
            if (m == mat) changed += set_flag(f, k, select);
        }
    }
    return changed;
}

// --- Transform (slice M2) --------------------------------------------------------------------------------------------------

mat4 gp_edit_modal_xf(const struct View3D* v) {
    mat4 lin;
    vec3 delta;
    view3d_modal_xf(v, NULL, &lin, &delta);
    // c + lin (p - c) + delta: the translation is c + delta - lin c (exactly 0 for the identity)
    vec3 t = v3_add(v3_sub(v->pivot, mat4_mul_dir(lin, v->pivot)), delta);
    lin.m[12] = t.x, lin.m[13] = t.y, lin.m[14] = t.z;
    return lin;
}

// p -> a p + b, composed in double: an object far from the origin or very small loses nothing in the composition
typedef struct Affine {
    double a[3][3], b[3]; // a[row][column]
} Affine;

static Affine affine_of(const mat4* m) { // column-major
    Affine r;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) r.a[i][j] = m->m[j * 4 + i];
        r.b[i] = m->m[12 + i];
    }
    return r;
}

static Affine affine_mul(const Affine* x, const Affine* y) { // x after y
    Affine r;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) r.a[i][j] = x->a[i][0] * y->a[0][j] + x->a[i][1] * y->a[1][j] + x->a[i][2] * y->a[2][j];
        r.b[i] = x->a[i][0] * y->b[0] + x->a[i][1] * y->b[1] + x->a[i][2] * y->b[2] + x->b[i];
    }
    return r;
}

static bool affine_inverse(const Affine* m, Affine* out) {
    double c[3][3], size = 1.0;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            c[i][j] = m->a[(j + 1) % 3][(i + 1) % 3] * m->a[(j + 2) % 3][(i + 2) % 3] -
                      m->a[(j + 1) % 3][(i + 2) % 3] * m->a[(j + 2) % 3][(i + 1) % 3];
    double det = m->a[0][0] * c[0][0] + m->a[0][1] * c[1][0] + m->a[0][2] * c[2][0];
    for (int j = 0; j < 3; j++) // against the columns' lengths: a tiny object is fine, a flattened one is not
        size *= sqrt(m->a[0][j] * m->a[0][j] + m->a[1][j] * m->a[1][j] + m->a[2][j] * m->a[2][j]);
    if (!(fabs(det) > size * 1e-7)) return false;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) out->a[i][j] = c[i][j] / det;
    for (int i = 0; i < 3; i++) out->b[i] = -(out->a[i][0] * m->b[0] + out->a[i][1] * m->b[1] + out->a[i][2] * m->b[2]);
    return true;
}

static const GpData* xform_snapshot(const GpEditXform* x, const struct Scene* s) {
    int slot = x->object >= 0 && x->object < s->object_count ? s->objects[x->object].gpencil : -1;
    for (int i = 0; i < x->before.count; i++) // the uid: never into another file's data put in the same slot
        if (x->before.slots[i] == slot && x->before.data[i].uid == s->gpencils[slot].uid) return &x->before.data[i];
    return NULL;
}

// The snapshot's drawings back into the edited object's frames: only references move, so it needs no memory, and the
// blocks come back with the revisions the GPU may still hold
static void xform_restore(GpEditXform* x, struct Scene* s) {
    GpData* g = edit_data(s, x->object);
    const GpData* b = xform_snapshot(x, s);
    x->moved = false;
    for (int li = 0; g && b && li < g->layer_count && li < b->layer_count; li++) {
        GpLayer* l = &g->layers[li];
        for (int i = 0; i < l->frame_count && i < b->layers[li].frame_count; i++) {
            GpDrawing* old = b->layers[li].frames[i].drawing;
            if (l->frames[i].frame != b->layers[li].frames[i].frame || l->frames[i].drawing == old) continue;
            gp_drawing_retain(old);
            gp_drawing_release(l->frames[i].drawing);
            l->frames[i].drawing = old;
        }
    }
}

bool gp_edit_xform_begin(GpEditXform* x, struct Scene* s, int object, int frame) {
    memset(x, 0, sizeof *x);
    if (!gp_edit_selected_count(s, object, frame)) return false;
    mat4 world = object_matrix(&s->objects[object]);
    Affine m = affine_of(&world), inv;
    if (!affine_inverse(&m, &inv) || !gp_undo_capture(&x->before, s)) return false;
    x->object = object;
    x->frame = frame;
    x->active = true;
    return true;
}

bool gp_edit_xform_set(GpEditXform* x, struct Scene* s, const mat4* world_xf) {
    if (!x->active) return true;
    if (x->moved && !memcmp(&x->last, world_xf, sizeof x->last)) return true;
    const mat4 id = mat4_identity();
    if (!memcmp(world_xf, &id, sizeof id)) {
        xform_restore(x, s);
        return true;
    }
    GpData* g = edit_data(s, x->object);
    const GpData* before = xform_snapshot(x, s);
    if (!g || !before || g->layer_count != before->layer_count) return true;
    mat4 world = object_matrix(&s->objects[x->object]);
    Affine m = affine_of(&world), inv, w = affine_of(world_xf);
    if (!affine_inverse(&m, &inv)) return true;
    Affine wm = affine_mul(&w, &m), composed = affine_mul(&inv, &wm);
    // composed in double, applied in float (the precision of the points): rows of x y z 1
    float local[3][4];
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) local[r][c] = (float)composed.a[r][c];
        local[r][3] = (float)composed.b[r];
    }
    for (int li = 0; li < g->layer_count; li++) {
        GpFrame* f = editable_frame(g, li, x->frame);
        if (!f || !f->drawing->sel_count) continue;
        int at = (int)(f - g->layers[li].frames);
        if (at >= before->layers[li].frame_count) continue;
        const GpDrawing* src = before->layers[li].frames[at].drawing;
        // the drawing of the last step is used again (this step alone holds it: nothing allocated); the first one copies
        GpDrawing* d = gp_frame_drawing_mutable(f);
        if (!d) goto fail;
        if (d->block_count != src->block_count || d->point_count != src->point_count) continue;
        for (int j = 0; j < d->block_count; j++) {
            const uint8_t* sel = d->sel + d->block_first[j];
            if (!memchr(sel, 1, (size_t)d->blocks[j]->stroke_count)) continue; // the block stays shared
            const GpBlock* from = src->blocks[j]; // every step starts from the snapshot's points: nothing drifts
            GpBlock* bk = gp_drawing_block_mutable(d, j);
            if (!bk) goto fail;
            gp_block_keep_fill(bk, from);
            for (int k = 0; k < bk->stroke_count; k++) {
                if (!sel[k]) continue;
                GpPoint* p = bk->points + bk->strokes[k].first;
                const GpPoint* q = from->points + from->strokes[k].first;
                for (int i = 0; i < bk->strokes[k].count; i++) {
                    vec3 c = q[i].co;
                    p[i].co = v3(local[0][0] * c.x + local[0][1] * c.y + local[0][2] * c.z + local[0][3],
                                 local[1][0] * c.x + local[1][1] * c.y + local[1][2] * c.z + local[1][3],
                                 local[2][0] * c.x + local[2][1] * c.y + local[2][2] * c.z + local[2][3]);
                }
            }
        }
    }
    x->last = *world_xf;
    x->moved = true;
    return true;
fail:
    xform_restore(x, s);
    return false;
}

void gp_edit_xform_end(GpEditXform* x, struct Scene* s, bool keep) {
    if (x->active && !keep) xform_restore(x, s);
    gp_undo_free(&x->before);
    memset(x, 0, sizeof *x);
}

// --- Delete, duplicate, material (slice M3) ------------------------------------------------------------------------------

// A content change of several layers, all or nothing: the drawing of each frame about to change is held, and goes back
// when memory runs out half way (only references move: it cannot fail)
typedef struct HeldFrame {
    GpFrame* f;
    GpDrawing* was; // NULL: untouched
} HeldFrame;

// The frame's drawing made mutable, the one it had held (so its header is copied, and so is every block then changed)
static GpDrawing* held_mutable(HeldFrame* h, GpFrame* f) {
    h->f = f;
    h->was = f->drawing;
    gp_drawing_retain(h->was);
    return gp_frame_drawing_mutable(f);
}

static void held_end(HeldFrame* held, int count, bool keep) {
    for (int i = 0; held && i < count; i++) {
        if (!held[i].was) continue;
        if (keep) {
            gp_drawing_release(held[i].was);
        } else {
            gp_drawing_release(held[i].f->drawing);
            held[i].f->drawing = held[i].was;
        }
    }
    free(held);
}

int gp_edit_delete_selected(struct Scene* s, int object, int frame) {
    GpData* g = edit_data(s, object);
    if (!g || !gp_edit_selected_count(s, object, frame)) return 0;
    HeldFrame* held = calloc((size_t)g->layer_count, sizeof *held);
    if (!held) return 0;
    int gone = 0;
    for (int li = 0; li < g->layer_count; li++) {
        GpFrame* f = editable_frame(g, li, frame);
        if (!f || !f->drawing->sel_count) continue;
        GpDrawing* d = held_mutable(&held[li], f);
        // the selection is what goes; a copy of it, since the writer compacts d->sel as it reads the flags
        uint8_t* drop = d ? malloc((size_t)d->stroke_count) : NULL;
        if (drop) memcpy(drop, d->sel, (size_t)d->stroke_count);
        int n = drop ? gp_drawing_remove_strokes(d, drop) : -1;
        free(drop);
        if (n < 0) {
            held_end(held, g->layer_count, false);
            return 0;
        }
        gone += n;
    }
    held_end(held, g->layer_count, true);
    return gone;
}

int gp_edit_duplicate_selected(struct Scene* s, int object, int frame) {
    GpData* g = edit_data(s, object);
    if (!g || !gp_edit_selected_count(s, object, frame)) return 0;
    HeldFrame* held = calloc((size_t)g->layer_count, sizeof *held);
    if (!held) return -1;
    int made = 0;
    for (int li = 0; li < g->layer_count; li++) {
        GpFrame* f = editable_frame(g, li, frame);
        if (!f || !f->drawing->sel_count) continue;
        GpDrawing* d = held_mutable(&held[li], f);
        if (!d) goto fail;
        // read from the drawing as it was (held: its blocks never move), written into the new one
        const GpDrawing* src = held[li].was;
        int originals = src->stroke_count;
        for (int j = 0; j < src->block_count; j++) {
            const GpBlock* bk = src->blocks[j];
            for (int k = 0; k < bk->stroke_count; k++) {
                if (!src->sel[src->block_first[j] + k]) continue;
                const GpStroke* st = &bk->strokes[k];
                if (gp_drawing_append_stroke(d, st, bk->points + st->first, st->count) < 0) goto fail;
            }
        }
        // Blender's duplicate: the copies selected, the originals not
        gp_drawing_sel_clear(d);
        for (int k = originals; k < d->stroke_count; k++)
            if (!gp_drawing_sel_set(d, k, true)) goto fail;
        made += d->stroke_count - originals;
    }
    held_end(held, g->layer_count, true);
    return made;
fail:
    held_end(held, g->layer_count, false);
    return -1;
}

int gp_edit_set_material_selected(struct Scene* s, int object, int frame, int mat) {
    GpData* g = edit_data(s, object);
    if (!g || mat < 0 || mat >= s->objects[object].slot_count || !gp_edit_selected_count(s, object, frame)) return 0;
    HeldFrame* held = calloc((size_t)g->layer_count, sizeof *held);
    if (!held) return 0;
    int changed = 0;
    for (int li = 0; li < g->layer_count; li++) {
        GpFrame* f = editable_frame(g, li, frame);
        if (!f || !f->drawing->sel_count) continue;
        const GpDrawing* src = f->drawing; // stays alive while held
        GpDrawing* d = NULL;
        for (int j = 0; j < src->block_count; j++) {
            const uint8_t* sel = src->sel + src->block_first[j];
            const GpBlock* from = src->blocks[j];
            int k = 0;
            while (k < from->stroke_count && (!sel[k] || from->strokes[k].mat == mat)) k++;
            if (k == from->stroke_count) continue; // the block stays shared
            if (!d && !(d = held_mutable(&held[li], f))) goto fail;
            GpBlock* bk = gp_drawing_block_mutable(d, j);
            if (!bk) goto fail;
            gp_block_keep_fill(bk, from); // the same points: nothing to ear-clip again
            for (; k < bk->stroke_count; k++)
                if (sel[k] && bk->strokes[k].mat != mat) bk->strokes[k].mat = mat, changed++;
        }
    }
    held_end(held, g->layer_count, true);
    return changed;
fail:
    held_end(held, g->layer_count, false);
    return 0;
}

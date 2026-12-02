// Grease Pencil data (gpencil.h): slots, layers, drawing keyframes, copy on write, fills, onion and the file text.
#include "gpencil.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gpencil_internal.h"
#include "gpencil_material.h"
#include "scene.h"

// Live drawings, blocks, the blocks' reserved points and bytes (main thread, gpencil.h)
static int g_live_drawings, g_live_blocks;
static int64_t g_point_cap;
static size_t g_block_bytes;
int gp_debug_live_drawings(void) { return g_live_drawings; }
int gp_debug_live_blocks(void) { return g_live_blocks; }
int64_t gp_debug_point_cap(void) { return g_point_cap; }
size_t gp_block_memory(void) { return g_block_bytes; }

uint32_t gp_new_uid(void) {
    static uint32_t uid;
    if (++uid == 0) ++uid;
    return uid;
}

uint64_t gp_new_revision(void) {
    static uint64_t rev;
    return ++rev;
}

// Grows *arr (elements of size sz) to hold count; the new elements are zeroed.
static bool gp_grow(void** arr, int* cap, int count, size_t sz) {
    if (count <= *cap) return true;
    int nc = *cap ? *cap : 4;
    while (nc < count) {
        if (nc > (1 << 29)) return false;
        nc *= 2;
    }
    void* p = realloc(*arr, sz * (size_t)nc);
    if (!p) return false;
    memset((char*)p + sz * (size_t)*cap, 0, sz * (size_t)(nc - *cap));
    *arr = p;
    *cap = nc;
    return true;
}

// --- Blocks ----------------------------------------------------------------------------------------------------------------

// The bytes of a block's fill cache (the sizes follow stroke_count and fill_first: call it before either changes)
static size_t fill_bytes(const GpBlock* b) {
    if (!b->fill_first) return 0;
    int tris = b->fill_first[b->stroke_count];
    return sizeof *b->fill_tris * 3 * (size_t)(tris ? tris : 1) + sizeof *b->fill_first * (size_t)(b->stroke_count + 1) +
           (size_t)(b->stroke_count ? b->stroke_count : 1);
}

static size_t bounds_bytes(const GpBlock* b) {
    return b->bounds ? sizeof *b->bounds * 2 * (size_t)(b->stroke_count ? b->stroke_count : 1) : 0;
}

size_t gp_block_bytes(const GpBlock* b) {
    return sizeof *b + sizeof *b->strokes * (size_t)b->stroke_cap + sizeof *b->points * (size_t)b->point_cap +
           fill_bytes(b) + bounds_bytes(b);
}

static void block_drop_caches(GpBlock* b) {
    g_block_bytes -= fill_bytes(b) + bounds_bytes(b);
    free(b->fill_tris);
    free(b->fill_first);
    free(b->fill_state);
    free(b->bounds);
    b->fill_tris = NULL;
    b->fill_first = NULL;
    b->fill_state = NULL;
    b->bounds = NULL;
}

// An empty block (refcount 1, a new revision) with exactly these capacities
static GpBlock* block_new(int stroke_cap, int point_cap) {
    GpBlock* b = calloc(1, sizeof *b);
    if (!b) return NULL;
    b->strokes = malloc(sizeof *b->strokes * (size_t)stroke_cap);
    b->points = malloc(sizeof *b->points * (size_t)point_cap);
    if (!b->strokes || !b->points) {
        free(b->strokes), free(b->points), free(b);
        return NULL;
    }
    b->stroke_cap = stroke_cap;
    b->point_cap = point_cap;
    b->refcount = 1;
    b->revision = gp_new_revision();
    g_live_blocks++;
    g_point_cap += point_cap;
    g_block_bytes += gp_block_bytes(b);
    return b;
}

static void block_release(GpBlock* b) {
    if (!b || --b->refcount > 0) return;
    block_drop_caches(b);
    g_block_bytes -= gp_block_bytes(b);
    g_point_cap -= b->point_cap;
    g_live_blocks--;
    free(b->strokes);
    free(b->points);
    free(b);
}

// A copy of the content, allocated to its size plus what is being added
static GpBlock* block_copy(const GpBlock* src, int more_strokes, int more_points) {
    GpBlock* b = block_new(src->stroke_count + more_strokes, src->point_count + more_points);
    if (!b) return NULL;
    memcpy(b->strokes, src->strokes, sizeof *b->strokes * (size_t)src->stroke_count);
    memcpy(b->points, src->points, sizeof *b->points * (size_t)src->point_count);
    b->stroke_count = src->stroke_count;
    b->point_count = src->point_count;
    return b;
}

// The capacity for need elements: doubling, never past the soft limit while need is inside it (no slack in a full block)
static int block_cap_for(int cap, int need, int soft) {
    int nc = cap > (1 << 29) ? need : cap * 2;
    if (nc < need) nc = need;
    if (need <= soft && nc > soft) nc = soft;
    return nc;
}

// Room for more strokes / points in an exclusive block (its content unchanged when false)
static bool block_reserve(GpBlock* b, int strokes, int points) {
    if (strokes > b->stroke_cap) {
        int nc = block_cap_for(b->stroke_cap, strokes, GP_BLOCK_STROKES);
        GpStroke* p = realloc(b->strokes, sizeof *p * (size_t)nc);
        if (!p) return false;
        g_block_bytes += sizeof *p * (size_t)(nc - b->stroke_cap);
        b->strokes = p;
        b->stroke_cap = nc;
    }
    if (points > b->point_cap) {
        int nc = block_cap_for(b->point_cap, points, GP_BLOCK_POINTS);
        GpPoint* p = realloc(b->points, sizeof *p * (size_t)nc);
        if (!p) return false;
        g_block_bytes += sizeof *p * (size_t)(nc - b->point_cap);
        g_point_cap += nc - b->point_cap;
        b->points = p;
        b->point_cap = nc;
    }
    return true;
}

// A new stroke at the end of an exclusive block with room for it
static void block_push(GpBlock* b, const GpPoint* pts, int n, const GpStroke* settings) {
    GpStroke* s = &b->strokes[b->stroke_count++];
    *s = *settings;
    s->first = b->point_count;
    s->count = n;
    memcpy(b->points + b->point_count, pts, sizeof *pts * (size_t)n);
    b->point_count += n;
}

// --- Drawings ------------------------------------------------------------------------------------------------------------

// Room for count block entries (and count + 1 prefix sums)
static bool drawing_reserve(GpDrawing* d, int count) {
    if (count <= d->block_cap) return true;
    int nc = d->block_cap ? d->block_cap * 2 : 1;
    if (nc < count) nc = count;
    int* first = realloc(d->block_first, sizeof *first * (size_t)(nc + 1));
    if (!first) return false;
    if (!d->block_first) first[0] = 0;
    d->block_first = first;
    GpBlock** blocks = realloc(d->blocks, sizeof *blocks * (size_t)nc);
    if (!blocks) return false;
    d->blocks = blocks;
    d->block_cap = nc;
    return true;
}

// The prefix sums (and the stroke total) from block b on
static void drawing_index(GpDrawing* d, int b) {
    if (!d->block_first) return;
    d->block_first[0] = 0;
    for (int i = b; i < d->block_count; i++) d->block_first[i + 1] = d->block_first[i] + d->blocks[i]->stroke_count;
    d->stroke_count = d->block_first[d->block_count];
}

// Room for count selection flags (made zeroed on the first one)
static bool sel_reserve(GpDrawing* d, int count) {
    if (d->sel && count <= d->sel_cap) return true;
    int nc = d->sel_cap > (1 << 29) ? count : d->sel_cap * 2;
    if (nc < count) nc = count;
    if (nc < 8) nc = 8;
    uint8_t* sel = realloc(d->sel, (size_t)nc);
    if (!sel) return false;
    memset(sel + d->sel_cap, 0, (size_t)(nc - d->sel_cap));
    d->sel = sel;
    d->sel_cap = nc;
    return true;
}

// Stroke k (of the old_count the drawing had) gave way to `pieces` strokes with its flag; sel has room for them
static void sel_splice(GpDrawing* d, int k, int old_count, int pieces) {
    if (!d->sel) return;
    uint8_t flag = d->sel[k];
    memmove(d->sel + k + pieces, d->sel + k + 1, (size_t)(old_count - k - 1));
    memset(d->sel + k, flag, (size_t)pieces);
    d->sel_count += flag * (pieces - 1);
}

static void drawing_remove_entry(GpDrawing* d, int b) {
    block_release(d->blocks[b]);
    memmove(d->blocks + b, d->blocks + b + 1, sizeof *d->blocks * (size_t)(d->block_count - b - 1));
    d->block_count--;
}

GpDrawing* gp_drawing_new(void) {
    GpDrawing* d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->refcount = 1;
    d->revision = gp_new_revision();
    g_live_drawings++;
    return d;
}

void gp_drawing_retain(GpDrawing* d) {
    if (d) d->refcount++;
}

void gp_drawing_release(GpDrawing* d) {
    if (!d || --d->refcount > 0) return;
    for (int i = 0; i < d->block_count; i++) block_release(d->blocks[i]);
    free(d->sel);
    free(d->blocks);
    free(d->block_first);
    free(d);
    g_live_drawings--;
}

GpDrawing* gp_drawing_clone(const GpDrawing* src) {
    GpDrawing* d = gp_drawing_new();
    if (!d || !src || !src->block_count) return d;
    if (!drawing_reserve(d, src->block_count)) {
        gp_drawing_release(d);
        return NULL;
    }
    for (int i = 0; i < src->block_count; i++) {
        d->blocks[i] = src->blocks[i];
        d->blocks[i]->refcount++;
    }
    d->block_count = src->block_count;
    d->point_count = src->point_count;
    drawing_index(d, 0);
    if (src->sel) { // the selection goes with the header
        if (!sel_reserve(d, src->stroke_count)) {
            gp_drawing_release(d);
            return NULL;
        }
        memcpy(d->sel, src->sel, (size_t)src->stroke_count);
        d->sel_count = src->sel_count;
    }
    d->sel_rev = src->sel_rev;
    return d;
}

GpDrawing* gp_frame_drawing_mutable(GpFrame* f) {
    if (!f || !f->drawing) return NULL;
    if (f->drawing->refcount > 1) {
        GpDrawing* d = gp_drawing_clone(f->drawing);
        if (!d) return NULL;
        gp_drawing_release(f->drawing);
        f->drawing = d;
    }
    f->drawing->revision = gp_new_revision();
    return f->drawing;
}

// Block b exclusive with room for more strokes and points, its caches dropped and its revision renewed
static GpBlock* block_make_mutable(GpDrawing* d, int b, int more_strokes, int more_points) {
    GpBlock* bk = d->blocks[b];
    if (bk->refcount > 1) {
        GpBlock* c = block_copy(bk, more_strokes, more_points);
        if (!c) return NULL;
        block_release(bk);
        d->blocks[b] = c;
        return c;
    }
    block_drop_caches(bk);
    if (!block_reserve(bk, bk->stroke_count + more_strokes, bk->point_count + more_points)) return NULL;
    bk->revision = gp_new_revision();
    return bk;
}

GpBlock* gp_drawing_block_mutable(GpDrawing* d, int b) {
    if (!d || b < 0 || b >= d->block_count) return NULL;
    return block_make_mutable(d, b, 0, 0);
}

int gp_drawing_block_of(const GpDrawing* d, int k, int* local) {
    if (!d || k < 0 || k >= d->stroke_count) return -1;
    int lo = 0, hi = d->block_count - 1; // the last block starting at or before k
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (d->block_first[mid] <= k) lo = mid;
        else hi = mid - 1;
    }
    if (local) *local = k - d->block_first[lo];
    return lo;
}

const GpStroke* gp_drawing_stroke(const GpDrawing* d, int k, const GpPoint** pts) {
    int local, b = gp_drawing_block_of(d, k, &local);
    if (b < 0) return NULL;
    const GpStroke* s = &d->blocks[b]->strokes[local];
    if (pts) *pts = d->blocks[b]->points + s->first;
    return s;
}

GpStroke* gp_drawing_stroke_mut(GpDrawing* d, int k, GpPoint** pts) {
    int local, b = gp_drawing_block_of(d, k, &local);
    if (b < 0) return NULL;
    GpBlock* bk = gp_drawing_block_mutable(d, b);
    if (!bk) return NULL;
    GpStroke* s = &bk->strokes[local];
    if (pts) *pts = bk->points + s->first;
    return s;
}

// A stroke with these settings (first / count aside) at the end of the drawing; settings is the caller's own copy (never
// into a block: making room may move it), pts too unless it was copied
static int drawing_push(GpDrawing* d, const GpStroke* settings, const GpPoint* pts, int n) {
    if (d->sel && !sel_reserve(d, d->stroke_count + 1)) return -1;
    const GpBlock* last = d->block_count ? d->blocks[d->block_count - 1] : NULL;
    GpBlock* bk;
    if (last && last->stroke_count < GP_BLOCK_STROKES && n <= GP_BLOCK_POINTS - last->point_count) {
        bk = block_make_mutable(d, d->block_count - 1, 1, n);
        if (!bk) return -1;
    } else {
        if (!drawing_reserve(d, d->block_count + 1)) return -1;
        bk = block_new(1, n);
        if (!bk) return -1;
        d->blocks[d->block_count++] = bk;
    }
    block_push(bk, pts, n, settings);
    d->point_count += n;
    drawing_index(d, d->block_count - 1);
    if (d->sel) d->sel[d->stroke_count - 1] = 0; // a new stroke is not selected
    return d->stroke_count - 1;
}

int gp_drawing_add_stroke(GpDrawing* d, const GpPoint* pts, int n, int mat, bool cyclic) {
    if (!d || !pts || n < 1 || n > (1 << 28) - d->point_count) return -1;
    GpStroke s;
    memset(&s, 0, sizeof s);
    s.mat = mat < 0 ? 0 : mat;
    s.cyclic = cyclic;
    s.cap_start = s.cap_end = GP_CAP_ROUND;
    s.fill_opacity = 1.0f;
    return drawing_push(d, &s, pts, n);
}

int gp_drawing_append_stroke(GpDrawing* d, const GpStroke* like, const GpPoint* pts, int n) {
    if (!d || !like || !pts || n < 1 || n > (1 << 28) - d->point_count) return -1;
    const GpStroke s = *like;
    // points of the last block itself, which is about to grow: they could move under the copy
    GpPoint* own = NULL;
    const GpBlock* last = d->block_count ? d->blocks[d->block_count - 1] : NULL;
    if (last && last->refcount == 1 && (uintptr_t)pts >= (uintptr_t)last->points &&
        (uintptr_t)pts < (uintptr_t)(last->points + last->point_cap)) {
        own = malloc(sizeof *own * (size_t)n);
        if (!own) return -1;
        memcpy(own, pts, sizeof *own * (size_t)n);
        pts = own;
    }
    int at = drawing_push(d, &s, pts, n);
    free(own);
    return at;
}

int gp_drawing_replace_stroke(GpDrawing* d, int k, const GpPoint* pts, const int* counts, int pieces) {
    int local, b = gp_drawing_block_of(d, k, &local);
    if (b < 0 || pieces < 0 || (pieces && (!pts || !counts))) return -1;
    const GpBlock* old = d->blocks[b];
    const GpStroke settings = old->strokes[local];
    int added = 0;
    for (int i = 0; i < pieces; i++) {
        if (counts[i] < 1 || counts[i] > (1 << 28) - d->point_count - added) return -1;
        added += counts[i];
    }
    int strokes = old->stroke_count - 1 + pieces, points = old->point_count - settings.count + added;
    int before = d->stroke_count;
    if (d->sel && !sel_reserve(d, before - 1 + pieces)) return -1;
    if (!strokes) {
        d->point_count -= settings.count;
        drawing_remove_entry(d, b);
        drawing_index(d, b);
        sel_splice(d, k, before, 0);
        return 0;
    }
    // the block made again (shared or not): atomic, and pts may point into the old one
    GpBlock* bk = block_new(strokes, points);
    if (!bk) return -1;
    for (int i = 0; i < local; i++) block_push(bk, old->points + old->strokes[i].first, old->strokes[i].count, &old->strokes[i]);
    GpStroke piece = settings;
    piece.cyclic = 0;
    for (int i = 0, from = 0; i < pieces; from += counts[i], i++) block_push(bk, pts + from, counts[i], &piece);
    for (int i = local + 1; i < old->stroke_count; i++)
        block_push(bk, old->points + old->strokes[i].first, old->strokes[i].count, &old->strokes[i]);
    d->point_count += added - settings.count;
    block_release(d->blocks[b]);
    d->blocks[b] = bk;
    drawing_index(d, b);
    sel_splice(d, k, before, pieces);
    return pieces;
}

void gp_drawing_remove_stroke(GpDrawing* d, int stroke) {
    int local, b = gp_drawing_block_of(d, stroke, &local);
    if (b < 0) return;
    int before = d->stroke_count;
    if (d->blocks[b]->stroke_count == 1) { // the block would be left empty
        d->point_count -= d->blocks[b]->point_count;
        drawing_remove_entry(d, b);
    } else {
        GpBlock* bk = gp_drawing_block_mutable(d, b);
        if (!bk) return;
        int first = bk->strokes[local].first, n = bk->strokes[local].count;
        memmove(bk->points + first, bk->points + first + n, sizeof *bk->points * (size_t)(bk->point_count - first - n));
        bk->point_count -= n;
        memmove(bk->strokes + local, bk->strokes + local + 1, sizeof *bk->strokes * (size_t)(bk->stroke_count - local - 1));
        bk->stroke_count--;
        for (int i = local; i < bk->stroke_count; i++) bk->strokes[i].first -= n;
        d->point_count -= n;
    }
    drawing_index(d, b);
    sel_splice(d, stroke, before, 0);
}

int gp_drawing_remove_strokes(GpDrawing* d, const uint8_t* drop) {
    if (!d || !drop) return -1;
    int n = d->block_count;
    if (!n) return 0;
    GpBlock** made = calloc((size_t)n, sizeof *made); // the compacted copies, all made before anything changes
    uint8_t* hit = calloc((size_t)n, 1);
    bool ok = made && hit;
    int removed = 0, points = 0, first = -1;
    for (int b = 0; ok && b < n; b++) {
        const GpBlock* old = d->blocks[b];
        const uint8_t* out = drop + d->block_first[b];
        int gone = 0, gone_points = 0;
        for (int k = 0; k < old->stroke_count; k++)
            if (out[k]) gone++, gone_points += old->strokes[k].count;
        if (!gone) continue;
        hit[b] = 1;
        if (first < 0) first = b;
        removed += gone;
        points += gone_points;
        if (gone == old->stroke_count) continue; // the whole block goes
        made[b] = block_new(old->stroke_count - gone, old->point_count - gone_points);
        ok = made[b] != NULL;
        for (int k = 0; ok && k < old->stroke_count; k++)
            if (!out[k]) block_push(made[b], old->points + old->strokes[k].first, old->strokes[k].count, &old->strokes[k]);
    }
    if (!ok) {
        for (int b = 0; made && b < n; b++) block_release(made[b]);
        free(made), free(hit);
        return -1;
    }
    if (removed) {
        if (d->sel) { // the selection stays with its strokes
            int kept = 0, selected = 0;
            for (int k = 0; k < d->stroke_count; k++)
                if (!drop[k]) selected += d->sel[kept++] = d->sel[k];
            d->sel_count = selected;
        }
        int to = 0;
        for (int b = 0; b < n; b++) {
            if (!hit[b]) {
                d->blocks[to++] = d->blocks[b];
                continue;
            }
            block_release(d->blocks[b]);
            if (made[b]) d->blocks[to++] = made[b];
        }
        d->block_count = to;
        d->point_count -= points;
        drawing_index(d, first);
    }
    free(made), free(hit);
    return removed;
}

// --- Selection (Edit Mode, whole strokes): in the header, never in the blocks -----------------------------------------------

GpDrawing* gp_frame_drawing_sel_mutable(GpFrame* f) {
    if (!f || !f->drawing) return NULL;
    if (f->drawing->refcount > 1) {
        GpDrawing* d = gp_drawing_clone(f->drawing);
        if (!d) return NULL;
        d->revision = f->drawing->revision; // the same content: nothing is rebuilt, uploaded or rendered again
        gp_drawing_release(f->drawing);
        f->drawing = d;
    }
    return f->drawing;
}

bool gp_drawing_sel_set(GpDrawing* d, int k, bool on) {
    if (!d || k < 0 || k >= d->stroke_count) return true;
    if (!d->sel) {
        if (!on) return true;
        if (!sel_reserve(d, d->stroke_count)) return false;
    }
    if (d->sel[k] == (uint8_t)on) return true;
    d->sel[k] = on;
    d->sel_count += on ? 1 : -1;
    d->sel_rev++;
    return true;
}

void gp_drawing_sel_clear(GpDrawing* d) {
    if (!d || !d->sel || !d->sel_count) return;
    memset(d->sel, 0, (size_t)d->stroke_count);
    d->sel_count = 0;
    d->sel_rev++;
}

// --- Fill: ear clipping in the stroke's best-fit plane -------------------------------------------------------------------

static float cross2(const float* a, const float* b, const float* c) {
    return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
}

static bool in_tri(const float* p, const float* a, const float* b, const float* c) {
    return cross2(a, b, p) >= 0.0f && cross2(b, c, p) >= 0.0f && cross2(c, a, p) >= 0.0f;
}

// n - 2 triangles of the polygon pts[first .. first + n - 1] into tris (3 point indices each), counter clockwise around
// the Newell normal. A polygon with no ear left (self-intersecting) clips the vertex it is on, so it always ends; past
// GP_FILL_WORK(n) ring steps the rest closes as a fan. GP_FILL_MADE / GP_FILL_CAPPED, GP_FILL_NONE without memory.
static int fill_polygon(const GpPoint* pts, int first, int n, uint32_t* tris) {
    float* uv = malloc(sizeof *uv * 2 * (size_t)n);
    int* next = malloc(sizeof *next * (size_t)n);
    int* prev = malloc(sizeof *prev * (size_t)n);
    uint8_t* reflex = malloc((size_t)n);
    if (!uv || !next || !prev || !reflex) {
        free(uv), free(next), free(prev), free(reflex);
        return GP_FILL_NONE;
    }
    vec3 nrm = v3(0, 0, 0);
    for (int i = 0; i < n; i++) {
        vec3 a = pts[first + i].co, b = pts[first + (i + 1) % n].co;
        nrm.x += (a.y - b.y) * (a.z + b.z);
        nrm.y += (a.z - b.z) * (a.x + b.x);
        nrm.z += (a.x - b.x) * (a.y + b.y);
    }
    nrm = v3_len(nrm) > 1e-12f ? v3_norm(nrm) : v3(0, 0, 1);
    vec3 ax = fabsf(nrm.x) < 0.9f ? v3(1, 0, 0) : v3(0, 1, 0);
    vec3 e1 = v3_norm(v3_cross(ax, nrm)), e2 = v3_cross(nrm, e1);
    vec3 o = pts[first].co;
    for (int i = 0; i < n; i++) {
        vec3 d = v3_sub(pts[first + i].co, o);
        uv[2 * i] = v3_dot(d, e1);
        uv[2 * i + 1] = v3_dot(d, e2);
        next[i] = (i + 1) % n;
        prev[i] = (i + n - 1) % n;
    }
    for (int i = 0; i < n; i++) reflex[i] = cross2(&uv[2 * prev[i]], &uv[2 * i], &uv[2 * next[i]]) <= 0.0f;
    int left = n, v = 0, tried = 0, t = 0, state = GP_FILL_MADE;
    int64_t work = 0, work_cap = GP_FILL_WORK(n);
    while (left > 3) {
        if (work > work_cap) {
            state = GP_FILL_CAPPED;
            break;
        }
        int a = prev[v], c = next[v];
        bool ear = !reflex[v];
        work++;
        if (ear) {
            int steps = 0;
            for (int p = next[c]; p != a; p = next[p]) {
                steps++;
                if (reflex[p] && in_tri(&uv[2 * p], &uv[2 * a], &uv[2 * v], &uv[2 * c])) {
                    ear = false;
                    break;
                }
            }
            work += steps;
        }
        if (!ear && ++tried <= left) {
            v = c;
            continue;
        }
        tris[t++] = (uint32_t)(first + a);
        tris[t++] = (uint32_t)(first + v);
        tris[t++] = (uint32_t)(first + c);
        next[a] = c;
        prev[c] = a;
        left--;
        tried = 0;
        reflex[a] = cross2(&uv[2 * prev[a]], &uv[2 * a], &uv[2 * c]) <= 0.0f;
        reflex[c] = cross2(&uv[2 * a], &uv[2 * c], &uv[2 * next[c]]) <= 0.0f;
        v = c;
    }
    if (state == GP_FILL_CAPPED) { // the ring that is left, as a fan from the current vertex
        for (int i = 0, a = next[v]; i < left - 2; i++, a = next[a]) {
            tris[t++] = (uint32_t)(first + v);
            tris[t++] = (uint32_t)(first + a);
            tris[t++] = (uint32_t)(first + next[a]);
        }
    } else {
        tris[t++] = (uint32_t)(first + prev[v]);
        tris[t++] = (uint32_t)(first + v);
        tris[t++] = (uint32_t)(first + next[v]);
    }
    free(uv), free(next), free(prev), free(reflex);
    return state;
}

// The block's fill cache, with no stroke made yet
static bool block_fill_cache(GpBlock* b) {
    if (b->fill_first) return true;
    int* firsts = malloc(sizeof *firsts * (size_t)(b->stroke_count + 1));
    if (!firsts) return false;
    int total = 0;
    for (int i = 0; i < b->stroke_count; i++) {
        firsts[i] = total;
        if (b->strokes[i].count >= 3) total += b->strokes[i].count - 2;
    }
    firsts[b->stroke_count] = total;
    uint32_t* tris = malloc(sizeof *tris * 3 * (size_t)(total ? total : 1));
    uint8_t* state = calloc((size_t)(b->stroke_count ? b->stroke_count : 1), 1);
    if (!tris || !state) {
        free(firsts), free(tris), free(state);
        return false;
    }
    b->fill_tris = tris;
    b->fill_first = firsts;
    b->fill_state = state;
    g_block_bytes += fill_bytes(b);
    return true;
}

void gp_block_keep_fill(GpBlock* dst, const GpBlock* src) {
    if (!src->fill_first || dst->fill_first || dst->stroke_count != src->stroke_count || !block_fill_cache(dst)) return;
    size_t tris = (size_t)src->fill_first[src->stroke_count];
    if ((size_t)dst->fill_first[dst->stroke_count] != tris) return;
    memcpy(dst->fill_tris, src->fill_tris, sizeof *dst->fill_tris * 3 * tris);
    memcpy(dst->fill_state, src->fill_state, (size_t)src->stroke_count);
}

int gp_block_fill(GpBlock* b, int local, const uint32_t** tris) {
    if (tris) *tris = NULL;
    if (!b || local < 0 || local >= b->stroke_count) return -1;
    const GpStroke* s = &b->strokes[local];
    if (s->count < 3) return 0;
    if (!block_fill_cache(b)) return -1;
    uint32_t* out = b->fill_tris + 3 * (size_t)b->fill_first[local];
    if (b->fill_state[local] == GP_FILL_NONE) {
        b->fill_state[local] = (uint8_t)fill_polygon(b->points, s->first, s->count, out);
        if (b->fill_state[local] == GP_FILL_NONE) return -1;
    }
    if (tris) *tris = out;
    return s->count - 2;
}

bool gp_drawing_fill(GpDrawing* d) {
    if (!d) return false;
    for (int i = 0; i < d->block_count; i++)
        for (int k = 0; k < d->blocks[i]->stroke_count; k++)
            if (gp_block_fill(d->blocks[i], k, NULL) < 0) return false;
    return true;
}

// --- Boxes ------------------------------------------------------------------------------------------------------------------

// Every stroke's box and the block's, made once (a cache: the block may be shared; main thread)
static bool block_make_bounds(GpBlock* b) {
    if (b->bounds) return true;
    if (!b->stroke_count) return false;
    vec3* box = malloc(sizeof *box * 2 * (size_t)b->stroke_count);
    if (!box) return false;
    vec3 lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (int k = 0; k < b->stroke_count; k++) {
        const GpPoint* p = b->points + b->strokes[k].first;
        vec3 a = v3(FLT_MAX, FLT_MAX, FLT_MAX), z = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
        for (int i = 0; i < b->strokes[k].count; i++) {
            vec3 r = v3(p[i].radius, p[i].radius, p[i].radius);
            a = v3_min(a, v3_sub(p[i].co, r));
            z = v3_max(z, v3_add(p[i].co, r));
        }
        box[2 * k] = a, box[2 * k + 1] = z;
        lo = v3_min(lo, a), hi = v3_max(hi, z);
    }
    b->bounds = box;
    b->lo = lo, b->hi = hi;
    g_block_bytes += bounds_bytes(b);
    return true;
}

bool gp_block_bounds(const GpBlock* b, vec3* lo, vec3* hi) {
    if (!b || !block_make_bounds((GpBlock*)b)) return false;
    *lo = b->lo, *hi = b->hi;
    return true;
}

bool gp_block_stroke_bounds(const GpBlock* b, int local, vec3* lo, vec3* hi) {
    if (!b || local < 0 || local >= b->stroke_count || !block_make_bounds((GpBlock*)b)) return false;
    *lo = b->bounds[2 * local], *hi = b->bounds[2 * local + 1];
    return true;
}

// --- Slots -----------------------------------------------------------------------------------------------------------------

static void layer_free(GpLayer* l) {
    for (int i = 0; i < l->frame_count; i++) gp_drawing_release(l->frames[i].drawing);
    free(l->frames);
    l->frames = NULL;
    l->frame_count = l->frame_cap = 0;
}

static void layer_defaults(GpLayer* l) {
    memset(l, 0, sizeof *l);
    l->use_onion = true;
    l->opacity = 1.0f;
}

static void onion_defaults(GpOnion* o) {
    memset(o, 0, sizeof *o);
    o->mode = GP_ONION_KEYFRAMES;
    o->before = o->after = 1;
    o->opacity = 0.5f;
    o->use_fade = true;
    o->use_colors = true;
    o->color_before[0] = 0.145098f, o->color_before[1] = 0.419608f, o->color_before[2] = 0.137255f;
    o->color_after[0] = 0.125490f, o->color_after[1] = 0.082353f, o->color_after[2] = 0.529412f;
    o->key_filter = (1u << GP_KEY_COUNT) - 1;
}

bool gp_data_init(GpData* g) {
    memset(g, 0, sizeof *g);
    if (!gp_grow((void**)&g->layers, &g->layer_cap, 1, sizeof *g->layers)) return false;
    layer_defaults(&g->layers[0]);
    snprintf(g->layers[0].name, sizeof g->layers[0].name, "Layer");
    g->layer_count = 1;
    g->layer_active = 0;
    onion_defaults(&g->onion);
    g->depth_order = GP_DEPTH_2D;
    g->uid = gp_new_uid();
    g->used = true;
    return true;
}

void gp_data_free(GpData* g) {
    if (!g) return;
    for (int i = 0; i < g->layer_count; i++) layer_free(&g->layers[i]);
    free(g->layers);
    memset(g, 0, sizeof *g);
}

bool gp_data_copy(GpData* dst, const GpData* src) {
    *dst = *src;
    dst->layers = NULL;
    dst->layer_cap = 0;
    dst->layer_count = 0;
    if (!gp_grow((void**)&dst->layers, &dst->layer_cap, src->layer_count, sizeof *dst->layers)) {
        memset(dst, 0, sizeof *dst);
        return false;
    }
    for (int i = 0; i < src->layer_count; i++) {
        GpLayer* l = &dst->layers[i];
        *l = src->layers[i];
        l->frames = NULL;
        l->frame_count = l->frame_cap = 0;
        dst->layer_count = i + 1;
        int n = src->layers[i].frame_count;
        if (!gp_grow((void**)&l->frames, &l->frame_cap, n, sizeof *l->frames)) {
            gp_data_free(dst);
            return false;
        }
        for (int k = 0; k < n; k++) {
            l->frames[k] = src->layers[i].frames[k];
            gp_drawing_retain(l->frames[k].drawing);
        }
        l->frame_count = n;
    }
    return true;
}

// --- Layers ------------------------------------------------------------------------------------------------------------

static bool layer_name_taken(const GpData* g, const char* name, int except) {
    for (int i = 0; i < g->layer_count; i++)
        if (i != except && strcmp(g->layers[i].name, name) == 0) return true;
    return false;
}

// base made unique among the layers (Blender: "name.001", the old number replaced)
static void layer_unique_name(const GpData* g, const char* base, int except, char out[GP_NAME_LEN]) {
    char name[GP_NAME_LEN];
    snprintf(name, sizeof name, "%s", base && base[0] ? base : "Layer");
    if (!layer_name_taken(g, name, except)) {
        memcpy(out, name, GP_NAME_LEN);
        return;
    }
    size_t len = strlen(name);
    if (len > 4 && name[len - 4] == '.' && strspn(name + len - 3, "0123456789") == 3) name[len - 4] = 0;
    for (int n = 1; n < 100000; n++) {
        snprintf(out, GP_NAME_LEN, "%.*s.%03d", GP_NAME_LEN - 8, name, n);
        if (!layer_name_taken(g, out, except)) return;
    }
}

int gp_layer_add(GpData* g, const char* name) {
    if (!gp_grow((void**)&g->layers, &g->layer_cap, g->layer_count + 1, sizeof *g->layers)) return -1;
    int at = g->layer_count ? g->layer_active + 1 : 0;
    if (at < 0 || at > g->layer_count) at = g->layer_count;
    char unique[GP_NAME_LEN];
    layer_unique_name(g, name, -1, unique);
    memmove(g->layers + at + 1, g->layers + at, sizeof *g->layers * (size_t)(g->layer_count - at));
    layer_defaults(&g->layers[at]);
    memcpy(g->layers[at].name, unique, GP_NAME_LEN);
    g->layer_count++;
    g->layer_active = at;
    gp_settings_changed(g);
    return at;
}

void gp_layer_remove(GpData* g, int layer) {
    if (layer < 0 || layer >= g->layer_count) return;
    layer_free(&g->layers[layer]);
    memmove(g->layers + layer, g->layers + layer + 1, sizeof *g->layers * (size_t)(g->layer_count - layer - 1));
    g->layer_count--;
    memset(&g->layers[g->layer_count], 0, sizeof *g->layers);
    if (g->layer_active > layer || (g->layer_active == layer && layer > 0)) g->layer_active--;
    if (!g->layer_count) g->layer_active = -1;
    gp_settings_changed(g);
}

bool gp_layer_move(GpData* g, int layer, int dir) {
    int to = layer + (dir < 0 ? -1 : 1);
    if (layer < 0 || layer >= g->layer_count || to < 0 || to >= g->layer_count) return false;
    GpLayer t = g->layers[layer];
    g->layers[layer] = g->layers[to];
    g->layers[to] = t;
    if (g->layer_active == layer) g->layer_active = to;
    else if (g->layer_active == to) g->layer_active = layer;
    gp_settings_changed(g);
    return true;
}

void gp_layer_rename(GpData* g, int layer, const char* name) {
    if (layer < 0 || layer >= g->layer_count) return;
    char unique[GP_NAME_LEN];
    layer_unique_name(g, name, layer, unique);
    memcpy(g->layers[layer].name, unique, GP_NAME_LEN);
}

// --- Keyframes -----------------------------------------------------------------------------------------------------------

int gp_layer_frame_at(const GpLayer* l, int frame) {
    int lo = 0, hi = l->frame_count; // the first keyframe after frame
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (l->frames[mid].frame <= frame) lo = mid + 1;
        else hi = mid;
    }
    return lo - 1;
}

int gp_layer_frame_find(const GpLayer* l, int frame) {
    int i = gp_layer_frame_at(l, frame);
    return i >= 0 && l->frames[i].frame == frame ? i : -1;
}

int gp_layer_frame_insert(GpLayer* l, int frame, int key_type, GpDrawing* copy_from) {
    int at = gp_layer_frame_at(l, frame);
    if (at >= 0 && l->frames[at].frame == frame) return at;
    at++;
    // retained before the array may move (copy_from is a drawing, not a pointer into the array: it stays valid)
    GpDrawing* d = copy_from;
    if (d) gp_drawing_retain(d);
    else d = gp_drawing_new();
    if (!d) return -1;
    if (!gp_grow((void**)&l->frames, &l->frame_cap, l->frame_count + 1, sizeof *l->frames)) {
        gp_drawing_release(d);
        return -1;
    }
    memmove(l->frames + at + 1, l->frames + at, sizeof *l->frames * (size_t)(l->frame_count - at));
    GpFrame* f = &l->frames[at];
    memset(f, 0, sizeof *f);
    f->frame = frame;
    f->key_type = (uint8_t)(key_type >= 0 && key_type < GP_KEY_COUNT ? key_type : GP_KEY_KEYFRAME);
    f->drawing = d;
    l->frame_count++;
    return at;
}

void gp_layer_frame_remove(GpLayer* l, int index) {
    if (index < 0 || index >= l->frame_count) return;
    gp_drawing_release(l->frames[index].drawing);
    memmove(l->frames + index, l->frames + index + 1, sizeof *l->frames * (size_t)(l->frame_count - index - 1));
    l->frame_count--;
    memset(&l->frames[l->frame_count], 0, sizeof *l->frames);
}

static int frame_cmp(const void* a, const void* b) {
    int x = ((const GpFrame*)a)->frame, y = ((const GpFrame*)b)->frame;
    return (x > y) - (x < y);
}

int gp_layer_frames_move_selected(GpLayer* l, int delta) {
    if (!delta) return 0;
    // the unselected keyframes a moved one lands on go away first (the selected ones keep their spacing: no clash)
    int moved = 0;
    for (int i = l->frame_count - 1; i >= 0; i--) {
        if (l->frames[i].select) continue;
        int src = gp_layer_frame_find(l, l->frames[i].frame - delta);
        if (src >= 0 && l->frames[src].select) gp_layer_frame_remove(l, i);
    }
    for (int i = 0; i < l->frame_count; i++)
        if (l->frames[i].select) {
            l->frames[i].frame += delta;
            moved++;
        }
    if (moved) qsort(l->frames, (size_t)l->frame_count, sizeof *l->frames, frame_cmp);
    return moved;
}

int gp_layer_frames_delete_selected(GpLayer* l) {
    int gone = 0;
    for (int i = l->frame_count - 1; i >= 0; i--)
        if (l->frames[i].select) {
            gp_layer_frame_remove(l, i);
            gone++;
        }
    return gone;
}

int gp_frame_for_drawing(GpData* g, int scene_frame, bool autokey, bool additive, bool* inserted) {
    if (inserted) *inserted = false;
    if (!g || g->layer_active < 0 || g->layer_active >= g->layer_count) return -1;
    GpLayer* l = &g->layers[g->layer_active];
    if (l->lock || l->hide) return -1;
    int at = gp_layer_frame_at(l, scene_frame);
    if (at >= 0 && (!autokey || l->frames[at].frame == scene_frame)) return at;
    GpDrawing* from = at >= 0 && additive ? l->frames[at].drawing : NULL;
    int made = gp_layer_frame_insert(l, scene_frame, GP_KEY_KEYFRAME, from);
    if (made >= 0 && inserted) *inserted = true;
    return made;
}

// --- What shows at a frame -------------------------------------------------------------------------------------------------

static bool ghost_key_shown(const GpData* g, const GpFrame* f) { return (g->onion.key_filter >> f->key_type) & 1u; }

static float ghost_alpha(const GpData* g, int rank, int count) {
    float a = g->onion.opacity;
    if (g->onion.use_fade && count > 0) a *= 1.0f - (float)(rank - 1) / (float)count;
    return a < 0.0f ? 0.0f : a > 1.0f ? 1.0f : a;
}

int gp_onion_ghosts(const GpData* g, int layer, int scene_frame, GpGhost* out, int cap) {
    if (layer < 0 || layer >= g->layer_count || cap <= 0) return 0;
    const GpLayer* l = &g->layers[layer];
    if (!l->use_onion || g->onion.opacity <= 0.0f) return 0;
    int shown = gp_layer_frame_at(l, scene_frame), n = 0;
    for (int side = -1; side <= 1; side += 2) {
        int limit = side < 0 ? g->onion.before : g->onion.after;
        // keyframes on this side of the shown one, nearest first (before the first keyframe: all are after)
        int start = side < 0 ? shown - 1 : shown + 1;
        int total = 0; // Selected: how many ghosts the side has (its fade's count)
        if (g->onion.mode == GP_ONION_SELECTED) {
            for (int i = start; i >= 0 && i < l->frame_count; i += side)
                if (l->frames[i].select && ghost_key_shown(g, &l->frames[i])) total++;
            limit = total;
        }
        int rank = 0;
        for (int i = start; i >= 0 && i < l->frame_count && n < cap; i += side) {
            const GpFrame* f = &l->frames[i];
            if (!ghost_key_shown(g, f)) continue;
            if (g->onion.mode == GP_ONION_SELECTED) {
                if (!f->select) continue;
                rank++;
            } else if (g->onion.mode == GP_ONION_FRAMES) {
                // keyframes within before / after scene frames of the current one; the rank is the distance in frames
                int dist = (f->frame - scene_frame) * side;
                if (dist > limit) break;
                rank = dist < 1 ? 1 : dist;
            } else {
                if (rank >= limit) break;
                rank++;
            }
            out[n].frame_index = i;
            out[n].side = side;
            out[n].rank = rank;
            out[n].alpha = ghost_alpha(g, rank, limit);
            n++;
        }
    }
    return n;
}

bool gp_data_bounds(const GpData* g, int scene_frame, vec3* lo, vec3* hi) {
    vec3 a = v3(FLT_MAX, FLT_MAX, FLT_MAX), b = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    bool any = false;
    for (int i = 0; i < g->layer_count; i++) {
        const GpLayer* l = &g->layers[i];
        int at = l->hide ? -1 : gp_layer_frame_at(l, scene_frame);
        if (at < 0) continue;
        const GpDrawing* d = l->frames[at].drawing;
        for (int j = 0; j < d->block_count; j++) {
            const GpBlock* bk = d->blocks[j];
            vec3 x, y;
            if (gp_block_bounds(bk, &x, &y)) {
                a = v3_min(a, x), b = v3_max(b, y);
            } else { // without memory for the boxes: the points
                for (int p = 0; p < bk->point_count; p++) {
                    float r = bk->points[p].radius;
                    a = v3_min(a, v3_sub(bk->points[p].co, v3(r, r, r)));
                    b = v3_max(b, v3_add(bk->points[p].co, v3(r, r, r)));
                }
            }
            any = true;
        }
    }
    if (any) *lo = a, *hi = b;
    return any;
}

int gp_data_point_count(const GpData* g, int scene_frame) {
    int n = 0;
    for (int i = 0; i < g->layer_count; i++) {
        const GpLayer* l = &g->layers[i];
        int at = l->hide ? -1 : gp_layer_frame_at(l, scene_frame);
        if (at >= 0) n += l->frames[at].drawing->point_count;
    }
    return n;
}

// --- Scene ---------------------------------------------------------------------------------------------------------------

bool scene_reserve_gpencils(Scene* s, int count) {
    return gp_grow((void**)&s->gpencils, &s->gpencil_cap, count, sizeof *s->gpencils);
}

int scene_alloc_gpencil(Scene* s) {
    int i = 0;
    while (i < s->gpencil_cap && s->gpencils[i].used) i++;
    if (!scene_reserve_gpencils(s, i + 1) || !gp_data_init(&s->gpencils[i])) return -1;
    return i;
}

void gpencil_scene_freed(Scene* s) {
    for (int i = 0; i < s->gpencil_cap; i++)
        if (s->gpencils[i].used) gp_data_free(&s->gpencils[i]);
    free(s->gpencils);
    s->gpencils = NULL;
    s->gpencil_cap = 0;
    free(s->gp_tool); // plain data (gpencil_draw.h)
    s->gp_tool = NULL;
}

const GpData* object_gpencil_c(const Scene* s, const Object* o) {
    if (!o || o->type != OBJ_GPENCIL || o->gpencil < 0 || o->gpencil >= s->gpencil_cap || !s->gpencils[o->gpencil].used)
        return NULL;
    return &s->gpencils[o->gpencil];
}
GpData* object_gpencil(Scene* s, const Object* o) { return (GpData*)object_gpencil_c(s, o); }

int scene_add_gpencil(Scene* s, vec3 at) {
    int slot = scene_alloc_gpencil(s);
    if (slot < 0) return -1;
    int mat = scene_find_gp_material(s, "Black"), made = -1;
    if (mat < 0) {
        static const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        mat = made = scene_add_gp_material(s, "Black", black, NULL);
    }
    Object* o = mat >= 0 ? scene_new_object(s, OBJ_GPENCIL, "GPencil", at) : NULL;
    if (!o) {
        if (made >= 0) material_free(&s->materials[--s->material_count]);
        gp_data_free(&s->gpencils[slot]);
        return -1;
    }
    o->gpencil = slot;
    s->gpencils[slot].refcount = 1;
    object_set_material(o, mat);
    int index = (int)(o - s->objects);
    scene_select_only(s, index);
    return index;
}

// --- File text (.tlend v106; notas-dev/grease-pencil.md) -------------------------------------------------------------------

#define GP_FILE_MAX_LAYERS 4096
#define GP_FILE_MAX_FRAMES (1 << 20)
#define GP_FILE_MAX_STROKES (1 << 22)
#define GP_FILE_MAX_POINTS (1 << 26)

void gp_data_write_text(FILE* f, const GpData* g) {
    const GpOnion* o = &g->onion;
    fprintf(f, "gpencil %d %d %d%s\n", g->layer_count, g->layer_active, g->depth_order, g->in_front ? " 1" : "");
    fprintf(f, "gponion %d %d %d %.9g %d %d %.9g %.9g %.9g %.9g %.9g %.9g %d\n", o->mode, o->before, o->after, o->opacity,
            o->use_fade, o->use_colors, o->color_before[0], o->color_before[1], o->color_before[2], o->color_after[0],
            o->color_after[1], o->color_after[2], o->key_filter);
    for (int i = 0; i < g->layer_count; i++) {
        const GpLayer* l = &g->layers[i];
        fprintf(f, "gplayer %d %d %d %.9g %.9g %.9g %.9g %.9g %d %s\n", l->hide, l->lock, l->use_onion, l->opacity,
                l->tint[0], l->tint[1], l->tint[2], l->tint[3], l->frame_count, l->name);
        for (int k = 0; k < l->frame_count; k++) {
            const GpDrawing* d = l->frames[k].drawing;
            fprintf(f, "gpframe %d %d %d %d\n", l->frames[k].frame, l->frames[k].key_type, d->stroke_count, d->point_count);
            for (int j = 0; j < d->block_count; j++) {
                const GpBlock* bk = d->blocks[j];
                for (int t = 0; t < bk->stroke_count; t++) {
                    const GpStroke* s = &bk->strokes[t];
                    fprintf(f, "gps %d %d %d %d %d %.9g %.9g\n", s->count, s->mat, s->cyclic, s->cap_start, s->cap_end,
                            s->softness, s->fill_opacity);
                    for (int p = s->first; p < s->first + s->count; p++) {
                        const GpPoint* q = &bk->points[p];
                        fprintf(f, "gpp %.9g %.9g %.9g %.9g %.9g\n", q->co.x, q->co.y, q->co.z, q->radius, q->opacity);
                    }
                }
            }
        }
    }
}

// The next line that is not empty, without its end of line; false at the end of the file or when it does not fit.
static bool gp_line(FILE* f, char* buf, int cap) {
    for (;;) {
        if (!fgets(buf, cap, f)) return false;
        size_t n = strlen(buf);
        if (n + 1 >= (size_t)cap && buf[n - 1] != '\n') return false;
        while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = 0;
        if (n) return true;
    }
}

// A stroke's points grow in buf as they are read: a broken count in the file does not allocate millions
static bool gp_read_strokes(FILE* f, GpDrawing* d, int strokes, int points, GpPoint** buf, int* cap) {
    char line[512];
    for (int t = 0; t < strokes; t++) {
        int count, mat, cyclic, cs, ce;
        float soft, fill;
        if (!gp_line(f, line, sizeof line) ||
            sscanf(line, "gps %d %d %d %d %d %g %g", &count, &mat, &cyclic, &cs, &ce, &soft, &fill) != 7 || count < 1 ||
            count > points - d->point_count || mat < 0)
            return false;
        for (int p = 0; p < count; p++) {
            GpPoint q;
            if (!gp_line(f, line, sizeof line) ||
                sscanf(line, "gpp %g %g %g %g %g", &q.co.x, &q.co.y, &q.co.z, &q.radius, &q.opacity) != 5 ||
                !gp_grow((void**)buf, cap, p + 1, sizeof **buf))
                return false;
            (*buf)[p] = q;
        }
        int k = gp_drawing_add_stroke(d, *buf, count, mat, cyclic != 0);
        GpStroke* s = k >= 0 ? gp_drawing_stroke_mut(d, k, NULL) : NULL;
        if (!s) return false;
        s->cap_start = cs == GP_CAP_FLAT ? GP_CAP_FLAT : GP_CAP_ROUND;
        s->cap_end = ce == GP_CAP_FLAT ? GP_CAP_FLAT : GP_CAP_ROUND;
        s->softness = soft;
        s->fill_opacity = fill;
    }
    return d->point_count == points;
}

static bool gp_read_drawing(FILE* f, GpDrawing* d, int strokes, int points) {
    GpPoint* buf = NULL;
    int cap = 0;
    bool ok = gp_read_strokes(f, d, strokes, points, &buf, &cap);
    free(buf);
    return ok;
}

static bool gp_read_body(FILE* f, GpData* g) {
    char line[512];
    int layers, active, order, front = 0;
    if (!gp_line(f, line, sizeof line) || sscanf(line, "gpencil %d %d %d %d", &layers, &active, &order, &front) < 3 || layers < 0 ||
        layers > GP_FILE_MAX_LAYERS || (layers ? active < 0 || active >= layers : active != -1))
        return false;
    int mode, before, after, fade, colors, filter;
    GpOnion o;
    memset(&o, 0, sizeof o);
    if (!gp_line(f, line, sizeof line) ||
        sscanf(line, "gponion %d %d %d %g %d %d %g %g %g %g %g %g %d", &mode, &before, &after, &o.opacity, &fade, &colors,
               &o.color_before[0], &o.color_before[1], &o.color_before[2], &o.color_after[0], &o.color_after[1],
               &o.color_after[2], &filter) != 13 ||
        mode < 0 || mode >= GP_ONION_MODE_COUNT || before < 0 || after < 0)
        return false;
    o.mode = (uint8_t)mode;
    o.before = before;
    o.after = after;
    o.use_fade = fade != 0;
    o.use_colors = colors != 0;
    o.key_filter = (uint8_t)filter;
    g->onion = o;
    g->depth_order = order == GP_DEPTH_3D ? GP_DEPTH_3D : GP_DEPTH_2D;
    g->in_front = front == 1;
    // the default layer goes: the file's come
    for (int i = 0; i < g->layer_count; i++) layer_free(&g->layers[i]);
    g->layer_count = 0;
    g->layer_active = -1;
    for (int i = 0; i < layers; i++) {
        int hide, lock, onion, frames, name_at = -1;
        GpLayer l;
        layer_defaults(&l);
        if (!gp_line(f, line, sizeof line) ||
            sscanf(line, "gplayer %d %d %d %g %g %g %g %g %d %n", &hide, &lock, &onion, &l.opacity, &l.tint[0], &l.tint[1],
                   &l.tint[2], &l.tint[3], &frames, &name_at) != 9 ||
            name_at < 0 || frames < 0 || frames > GP_FILE_MAX_FRAMES)
            return false;
        l.hide = hide != 0;
        l.lock = lock != 0;
        l.use_onion = onion != 0;
        snprintf(l.name, sizeof l.name, "%s", line + name_at);
        if (!gp_grow((void**)&g->layers, &g->layer_cap, i + 1, sizeof *g->layers)) return false;
        g->layers[i] = l;
        g->layer_count = i + 1;
        GpLayer* dst = &g->layers[i];
        int last = 0;
        for (int k = 0; k < frames; k++) {
            int frame, type, strokes, points;
            if (!gp_line(f, line, sizeof line) || sscanf(line, "gpframe %d %d %d %d", &frame, &type, &strokes, &points) != 4 ||
                (k && frame <= last) || strokes < 0 || strokes > GP_FILE_MAX_STROKES || points < strokes ||
                points > GP_FILE_MAX_POINTS)
                return false;
            last = frame;
            int at = gp_layer_frame_insert(dst, frame, type, NULL);
            if (at < 0 || !gp_read_drawing(f, dst->frames[at].drawing, strokes, points)) return false;
        }
    }
    g->layer_active = active;
    return true;
}

bool gp_data_read_text(FILE* f, GpData* g) {
    if (gp_read_body(f, g)) {
        gp_settings_changed(g);
        return true;
    }
    uint32_t uid = g->uid;
    int refcount = g->refcount;
    gp_data_free(g);
    if (gp_data_init(g)) g->uid = uid, g->refcount = refcount;
    return false;
}

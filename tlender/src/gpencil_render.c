// Grease Pencil in the final render (gpencil_render.h): a CPU raster of the viewport's geometry and math, made once as a
// premultiplied layer (in horizontal bands on the worker threads) and laid over the engine's image in scene linear.
#include "gpencil_render.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gpencil_internal.h"
#include "gpencil_simd.h"
#include "platform.h"
#include "render.h"
#include "scene.h"

typedef struct GpSnapObject {
    GpBuild build;
    GpSpan* spans;
    int span_count;
    mat4 model;
} GpSnapObject;

struct GpRenderSnap {
    GpSnapObject* objects;
    int count;
};

void gp_render_snapshot_free(GpRenderSnap* snap) {
    if (!snap) return;
    for (int i = 0; i < snap->count; i++) {
        gp_build_free(&snap->objects[i].build);
        free(snap->objects[i].spans);
    }
    free(snap->objects);
    free(snap);
}

GpRenderSnap* gp_render_snapshot(Scene* s, int scene_frame, bool* oom) {
    if (oom) *oom = false;
    GpRenderSnap* snap = NULL;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type != OBJ_GPENCIL || !object_renders(o)) continue;
        const GpData* g = object_gpencil_c(s, o);
        if (!g || !gp_data_point_count(g, scene_frame)) continue;
        if (!snap) snap = calloc(1, sizeof *snap);
        GpSnapObject* p = snap ? realloc(snap->objects, sizeof *p * (size_t)(snap->count + 1)) : NULL;
        if (!p) goto fail;
        snap->objects = p;
        GpSnapObject* so = &snap->objects[snap->count];
        memset(so, 0, sizeof *so);
        if (!gp_build_object_spans(s, i, scene_frame, false, &so->build, &so->spans, &so->span_count)) goto fail;
        so->model = object_matrix(o);
        if (so->span_count) {
            snap->count++;
        } else { // nothing shows (a hidden material)
            gp_build_free(&so->build);
            free(so->spans);
        }
    }
    if (snap && !snap->count) {
        gp_render_snapshot_free(snap);
        return NULL;
    }
    return snap;
fail:
    gp_render_snapshot_free(snap);
    if (oom) *oom = true;
    return NULL;
}

// Clip from world for a pinhole or orthographic camera: x right, y down (-1..1 over the image), w the depth along the
// view (1 when orthographic) -- the projection of kernel_camera.h with its shift.
static mat4 camera_matrix(const RenderCamera* c) {
    mat4 m;
    memset(&m, 0, sizeof m);
    float hw = c->half_w > 1e-9f ? c->half_w : 1e-9f, hh = c->half_h > 1e-9f ? c->half_h : 1e-9f;
    float zx = c->ortho ? 0.0f : c->off_x, zy = c->ortho ? 0.0f : c->off_y;
    vec3 rx = v3_scale(v3_sub(c->right, v3_scale(c->fwd, zx)), 1.0f / hw);
    vec3 ry = v3_scale(v3_sub(c->up, v3_scale(c->fwd, zy)), -1.0f / hh);
    vec3 rw = c->ortho ? v3(0, 0, 0) : c->fwd;
    vec3 rows[3] = { rx, ry, rw };
    float t[3] = { -v3_dot(rx, c->pos), -v3_dot(ry, c->pos), -v3_dot(rw, c->pos) };
    if (c->ortho) {
        t[0] -= c->off_x / hw;
        t[1] += c->off_y / hh;
        t[2] = 1.0f;
    }
    static const int row_of[3] = { 0, 1, 3 };
    for (int k = 0; k < 3; k++) {
        int r = row_of[k];
        m.m[r] = rows[k].x;
        m.m[4 + r] = rows[k].y;
        m.m[8 + r] = rows[k].z;
        m.m[12 + r] = t[k];
    }
    return m;
}

#define GP_BATCH_VERTICES (512u << 10) // the vertex slots expanded at once (32 bytes each; 4 per point since slice D)
#define GP_BANDS_PER_THREAD 4          // strokes cover the image unevenly: more bands than threads share them better
#define GP_SPAN_GRAIN 16               // spans per item of the parallel loops
#define GP_ROW_GROUP 48                // indices (16 triangles: four points' joins and segments) rejected by row together

enum { SV_NEW = 0, SV_OK = 1, SV_CLIPPED = 2 };

typedef struct ScreenVertex { // one build vertex on screen
    float x, y, iw;           // pixels and 1 / w
    float across, along, half_px, fade;
    uint32_t state;           // SV_*
} ScreenVertex;
_Static_assert(sizeof(ScreenVertex) == 32, "ScreenVertex");

typedef struct SpanInfo {
    uint32_t lo, hi;  // the span's lowest and highest build vertex
    float ymin, ymax; // its rows on screen
} SpanInfo;

typedef struct Layer {
    const RenderCamera* cam;
    const float* depth;
    volatile int32_t* cancel;
    int w, h, bands;
    float* cover;        // w x h x 4: the span being drawn, its color and in [3] the largest alpha of its triangles
    uint32_t* hit;       // w x h: the pixels the span touched; each band uses the part of its own rows
    int *band_y0, *band_y1; // per band, the rows with any coverage
    float* out;          // the layer, w x h x 4
    // the object and the batch of its spans being drawn
    const GpSnapObject* so;
    GpPush pc;
    SpanInfo* info;      // per span of the object
    int from, to;        // the batch: spans [from, to)
    uint32_t base, count; // its vertices in the cache: [base, base + count)
    ScreenVertex* verts;
    float (*rows)[2]; // per group of GP_ROW_GROUP indices of each span: the rows it covers (a band skips the rest)
    volatile int32_t* touched; // per span of the object: some pixel took it
} Layer;

static bool cancelled(const Layer* L) { return L->cancel && tl_atomic_load(L->cancel) != 0; }

static void to_screen(const Layer* L, const GpVertexOut* v, ScreenVertex* s) {
    float cw = v->clip[3];
    if (!(cw > 1e-5f && (L->cam->ortho || cw >= L->cam->clip_start))) {
        s->state = SV_CLIPPED;
        return;
    }
    s->iw = 1.0f / cw;
    s->x = (v->clip[0] * s->iw * 0.5f + 0.5f) * (float)L->w;
    s->y = (v->clip[1] * s->iw * 0.5f + 0.5f) * (float)L->h;
    s->across = v->across, s->along = v->along, s->half_px = v->half_px, s->fade = v->fade;
    s->state = SV_OK;
}

static void expand(const Layer* L, uint32_t index, const GpPush* pc, ScreenVertex* s) {
    GpVertexOut v;
    gp_expand_vertex(L->so->build.pts, L->so->build.pt_count, index, pc, &v);
    to_screen(L, &v, s);
}

// The corners of the point of vertex `index` that fall in the batch's cache, expanded together (one point's work)
static void expand_cached(const Layer* L, uint32_t index, const GpPush* pc) {
    GpVertexOut v[4];
    gp_expand_point(L->so->build.pts, L->so->build.pt_count, (int)(index >> 2), pc, v);
    uint32_t first = index & ~3u;
    for (uint32_t c = 0; c < 4; c++) {
        uint32_t rel = first + c - L->base;
        if (rel < L->count) to_screen(L, &v[c], &L->verts[rel]);
    }
}

// The push of a span: the object's, with its range's opacity and tint
static GpPush span_push(const Layer* L, const GpSpan* sp) {
    GpPush pc = L->pc;
    const GpDrawRange* r = &L->so->build.ranges[sp->range];
    pc.opacity = r->opacity;
    memcpy(pc.tint, r->tint, sizeof pc.tint);
    return pc;
}

static void ranges_item(void* arg, int item) { // every span's vertex range
    Layer* L = arg;
    int end = (item + 1) * GP_SPAN_GRAIN < L->so->span_count ? (item + 1) * GP_SPAN_GRAIN : L->so->span_count;
    for (int k = item * GP_SPAN_GRAIN; k < end; k++) {
        const GpSpan* sp = &L->so->spans[k];
        uint32_t lo = UINT32_MAX, hi = 0;
        for (uint32_t t = sp->first_index; t < sp->first_index + sp->index_count; t++) {
            uint32_t v = L->so->build.idx[t];
            lo = v < lo ? v : lo;
            hi = v > hi ? v : hi;
        }
        L->info[k].lo = lo, L->info[k].hi = hi;
    }
}

// Where span k's row groups start: the spans are disjoint runs of the indices, so no two share a place
static size_t span_group(const GpSpan* sp, int k) { return sp->first_index / GP_ROW_GROUP + (size_t)k; }

// The batch's vertices on screen, each once (the spans' vertices are disjoint: no two items write the same), and the
// rows each span covers
static void expand_item(void* arg, int item) {
    Layer* L = arg;
    int first = L->from + item * GP_SPAN_GRAIN;
    int end = first + GP_SPAN_GRAIN < L->to ? first + GP_SPAN_GRAIN : L->to;
    for (int k = first; k < end && !cancelled(L); k++) {
        const GpSpan* sp = &L->so->spans[k];
        GpPush pc = span_push(L, sp);
        float ymin = FLT_MAX, ymax = -FLT_MAX;
        float(*group)[2] = L->rows + span_group(sp, k);
        for (uint32_t t = 0; t < sp->index_count; t += GP_ROW_GROUP, group++) {
            uint32_t end = t + GP_ROW_GROUP < sp->index_count ? t + GP_ROW_GROUP : sp->index_count;
            float lo = FLT_MAX, hi = -FLT_MAX;
            for (uint32_t i = sp->first_index + t; i < sp->first_index + end; i++) {
                uint32_t index = L->so->build.idx[i], rel = index - L->base;
                if (rel >= L->count) { // past the batch's cache (a giant stroke): expanded while drawn, in every band
                    lo = -FLT_MAX, hi = FLT_MAX;
                    continue;
                }
                ScreenVertex* s = &L->verts[rel];
                if (s->state == SV_NEW) expand_cached(L, index, &pc);
                if (s->state == SV_OK) {
                    lo = s->y < lo ? s->y : lo;
                    hi = s->y > hi ? s->y : hi;
                }
            }
            (*group)[0] = lo, (*group)[1] = hi;
            ymin = lo < ymin ? lo : ymin;
            ymax = hi > ymax ? hi : ymax;
        }
        L->info[k].ymin = ymin, L->info[k].ymax = ymax;
    }
}

// What a band keeps of the span it draws: its touched pixels (each once) and their rows
typedef struct Touched {
    uint32_t* list;
    int count;
    int y0, y1;
} Touched;

#define LOW2(a, b) ((a) < (b) ? (a) : (b))
#define HIGH2(a, b) ((a) > (b) ? (a) : (b))
#define LOW3(a, b, c) LOW2(LOW2(a, b), c) // plain compares: fminf / fmaxf are calls with this compiler
#define HIGH3(a, b, c) HIGH2(HIGH2(a, b), c)

static float edge(const ScreenVertex* a, const ScreenVertex* b, float px, float py) {
    return (b->x - a->x) * (py - a->y) - (b->y - a->y) * (px - a->x);
}

// a * x + b * y + c * z, four at a time
static inline Gp4 mix3(Gp4 x, Gp4 y, Gp4 z, float a, float b, float c) {
    return gp4_add(gp4_add(gp4_mul(x, gp4_set1(a)), gp4_mul(y, gp4_set1(b))), gp4_mul(z, gp4_set1(c)));
}

// A flat fill triangle: its coverage is whole and its color one, so each row is only the run of pixel centers inside it
// (the same barycentric test as below, solved for x once per triangle instead of tried pixel by pixel). Ear clipping
// makes long slivers: this is where a filled drawing's time went.
static void raster_flat_fill(Layer* L, const ScreenVertex* const v[3], float inv, int x0, int y0, int x1, int y1,
                             float alpha, const float color[3], Touched* hit) {
    float f0 = v[2]->y - v[1]->y, f1 = v[0]->y - v[2]->y;
    float m[3] = { -f0 * inv, -f1 * inv, 0.0f };
    m[2] = -m[0] - m[1];
    float rm[3];
    for (int k = 0; k < 3; k++) rm[k] = fabsf(m[k]) > 1e-12f ? 1.0f / m[k] : 0.0f;
    float at = (float)x0 + 0.5f;
    for (int y = y0; y <= y1; y++) {
        float py = (float)y + 0.5f;
        float e0 = (v[2]->x - v[1]->x) * (py - v[1]->y), e1 = (v[0]->x - v[2]->x) * (py - v[2]->y);
        float c[3] = { (e0 - f0 * (at - v[1]->x)) * inv, (e1 - f1 * (at - v[2]->x)) * inv, 0.0f };
        c[2] = 1.0f - c[0] - c[1];
        float from = 0.0f, to = (float)(x1 - x0);
        for (int k = 0; k < 3; k++) { // c[k] + m[k] * i >= -1e-5
            if (rm[k] > 0.0f) {
                float d = (-1e-5f - c[k]) * rm[k];
                from = d > from ? d : from;
            } else if (rm[k] < 0.0f) {
                float d = (-1e-5f - c[k]) * rm[k];
                to = d < to ? d : to;
            } else if (c[k] < -1e-5f) {
                to = -1.0f;
            }
        }
        if (!(from <= to)) continue;
        int a = (int)from, b = (int)to;
        a += (float)a < from; // rounded up (from >= 0, to >= 0 here)
        for (size_t i = (size_t)y * L->w + (size_t)(x0 + a), end = (size_t)y * L->w + (size_t)(x0 + b) + 1; i < end; i++) {
            float* d = L->cover + 4 * i;
            if (!(alpha > d[3])) continue;
            if (d[3] <= 0.0f) { // the pixel's first time in this span
                hit->list[hit->count++] = (uint32_t)i;
                if (y < hit->y0) hit->y0 = y;
                if (y > hit->y1) hit->y1 = y;
            }
            d[3] = alpha;
            d[0] = color[0], d[1] = color[1], d[2] = color[2];
        }
    }
}

// The triangle on rows [by0, by1), four pixels at a time; the coverage keeps the largest alpha at each pixel. A pixel's
// value comes from its own center only (never from the band or its place among the four).
static void raster_triangle(Layer* L, const ScreenVertex* const v[3], const GpGpuPoint* const pt[3], const GpPush* pc,
                            int by0, int by1, Touched* hit) {
    float area = edge(v[0], v[1], v[2]->x, v[2]->y);
    if (!(fabsf(area) > 1e-8f)) return;
    float minx = LOW3(v[0]->x, v[1]->x, v[2]->x), maxx = HIGH3(v[0]->x, v[1]->x, v[2]->x);
    float miny = LOW3(v[0]->y, v[1]->y, v[2]->y), maxy = HIGH3(v[0]->y, v[1]->y, v[2]->y);
    if (!(maxx >= 0.0f && maxy >= (float)by0 && minx <= (float)L->w && miny <= (float)by1)) return;
    int x0 = minx > 0.0f ? (int)minx : 0, y0 = miny > (float)by0 ? (int)miny : by0;
    int x1 = maxx < (float)(L->w - 1) ? (int)maxx : L->w - 1, y1 = maxy < (float)(by1 - 1) ? (int)maxy : by1 - 1;
    float inv = 1.0f / area;
    bool fill = (pt[0]->flags & GPGPU_FILL) != 0;
    // one color for the three corners (the common case): worked out once
    bool flat = !memcmp(pt[0]->color, pt[1]->color, sizeof pt[0]->color) &&
                !memcmp(pt[0]->color, pt[2]->color, sizeof pt[0]->color);
    if (!(HIGH3(pt[0]->color[3], pt[1]->color[3], pt[2]->color[3]) * pc->opacity > 0.0f)) return;
    float soft = pt[0]->softness;
    float tint_a = pc->tint[3], flat_col[3];
    for (int k = 0; k < 3; k++) flat_col[k] = pt[0]->color[k] + (pc->tint[k] - pt[0]->color[k]) * tint_a;
    float flat_a = pt[0]->color[3] * pc->opacity;
    if (fill && flat && !L->depth) {
        raster_flat_fill(L, v, inv, x0, y0, x1, y1, flat_a < 1.0f ? flat_a : 1.0f, flat_col, hit);
        return;
    }
    const Gp4 zero = gp4_set1(0.0f), one = gp4_set1(1.0f), half_one = gp4_set1(0.5f), low = gp4_set1(-1e-5f);
    const Gp4 inv4 = gp4_set1(inv), centers = gp4_set(0.5f, 1.5f, 2.5f, 3.5f);
    // each barycentric is (e - f * (px - vx)) * inv along a row
    float f0 = v[2]->y - v[1]->y, f1 = v[0]->y - v[2]->y;
    float m0 = -f0 * inv, m1 = -f1 * inv, m2 = -m0 - m1;
    for (int y = y0; y <= y1; y++) {
        float py = (float)y + 0.5f;
        float e0 = (v[2]->x - v[1]->x) * (py - v[1]->y), e1 = (v[0]->x - v[2]->x) * (py - v[2]->y);
        int xa = x0, xb = x1;
        if (x1 - x0 >= 8) { // a long row is walked only where all three can pass (a few pixels cost less than this)
            float at = (float)x0 + 0.5f;
            float c0 = (e0 - f0 * (at - v[1]->x)) * inv, c1 = (e1 - f1 * (at - v[2]->x)) * inv;
            float c[3] = { c0, c1, 1.0f - c0 - c1 }, m[3] = { m0, m1, m2 };
            float from = 0.0f, to = (float)(x1 - x0);
            for (int k = 0; k < 3; k++) {
                if (m[k] > 1e-7f) {
                    float d = (-1e-3f - c[k]) / m[k];
                    from = d > from ? d : from;
                } else if (m[k] < -1e-7f) {
                    float d = (-1e-3f - c[k]) / m[k];
                    to = d < to ? d : to;
                }
            }
            if (!(from <= to + 2.0f)) continue;
            xa = x0 + (from > 1.0f ? (int)from - 1 : 0);
            xb = to < (float)(x1 - x0 - 2) ? x0 + (int)(to > 0.0f ? to : 0.0f) + 2 : x1;
        }
        const Gp4 end = gp4_set1((float)xb + 1.0f);
        for (int x = xa; x <= xb; x += 4) {
            Gp4 px = gp4_add(gp4_set1((float)x), centers);
            Gp4 b0 = gp4_mul(gp4_sub(gp4_set1(e0), gp4_mul(gp4_set1(f0), gp4_sub(px, gp4_set1(v[1]->x)))), inv4);
            Gp4 b1 = gp4_mul(gp4_sub(gp4_set1(e1), gp4_mul(gp4_set1(f1), gp4_sub(px, gp4_set1(v[2]->x)))), inv4);
            Gp4 b2 = gp4_sub(gp4_sub(one, b0), b1);
            Gp4 in = gp4_and(gp4_and(gp4_ge(b0, low), gp4_ge(b1, low)), gp4_and(gp4_ge(b2, low), gp4_gt(end, px)));
            if (!gp4_bits(in)) continue;
            // perspective correct, as the GPU's varyings
            Gp4 w0 = gp4_mul(b0, gp4_set1(v[0]->iw)), w1 = gp4_mul(b1, gp4_set1(v[1]->iw));
            Gp4 w2 = gp4_mul(b2, gp4_set1(v[2]->iw));
            Gp4 sum = gp4_add(gp4_add(w0, w1), w2);
            in = gp4_and(in, gp4_gt(sum, zero));
            Gp4 norm = gp4_div(one, sum);
            w0 = gp4_mul(w0, norm), w1 = gp4_mul(w1, norm), w2 = gp4_mul(w2, norm);
            Gp4 a = flat ? gp4_set1(flat_a)
                         : gp4_mul(mix3(w0, w1, w2, pt[0]->color[3], pt[1]->color[3], pt[2]->color[3]),
                                   gp4_set1(pc->opacity));
            if (!fill) { // gp_fragment_coverage's math (round caps), four at a time
                Gp4 across = mix3(w0, w1, w2, v[0]->across, v[1]->across, v[2]->across);
                Gp4 along = mix3(w0, w1, w2, v[0]->along, v[1]->along, v[2]->along);
                Gp4 half = mix3(w0, w1, w2, v[0]->half_px, v[1]->half_px, v[2]->half_px);
                Gp4 fade = mix3(w0, w1, w2, v[0]->fade, v[1]->fade, v[2]->fade);
                Gp4 d = gp4_sqrt(gp4_add(gp4_mul(across, across), gp4_mul(along, along)));
                Gp4 cov = gp4_add(half_one, gp4_mul(gp4_sub(one, d), half));
                cov = gp4_min(gp4_max(cov, zero), one);
                if (soft > 0.0f) {
                    Gp4 t = gp4_div(gp4_sub(one, d), gp4_set1(soft));
                    t = gp4_min(gp4_max(t, zero), one);
                    t = gp4_mul(gp4_mul(t, t), gp4_sub(gp4_set1(3.0f), gp4_mul(gp4_set1(2.0f), t)));
                    cov = gp4_min(t, cov);
                }
                cov = gp4_select(gp4_gt(half, zero), cov, one);
                a = gp4_mul(a, gp4_mul(fade, cov));
            }
            a = gp4_min(a, one);
            int bits = gp4_bits(gp4_and(in, gp4_gt(a, zero)));
            if (!bits) continue;
            float al[4], ww[3][4], dist[4];
            gp4_store(al, a);
            if (!flat) gp4_store(ww[0], w0), gp4_store(ww[1], w1), gp4_store(ww[2], w2);
            if (L->depth) gp4_store(dist, norm);
            for (int j = 0; j < 4; j++) {
                if (!(bits & (1 << j))) continue;
                size_t i = (size_t)y * L->w + (size_t)(x + j);
                float* d = L->cover + 4 * i;
                if (!(al[j] > d[3])) continue;
                if (L->depth && !L->cam->ortho && dist[j] > L->depth[i]) continue;
                if (d[3] <= 0.0f) { // the pixel's first time in this span
                    hit->list[hit->count++] = (uint32_t)i;
                    if (y < hit->y0) hit->y0 = y;
                    if (y > hit->y1) hit->y1 = y;
                }
                d[3] = al[j];
                if (flat) {
                    d[0] = flat_col[0], d[1] = flat_col[1], d[2] = flat_col[2];
                } else {
                    for (int k = 0; k < 3; k++) {
                        float col = ww[0][j] * pt[0]->color[k] + ww[1][j] * pt[1]->color[k] + ww[2][j] * pt[2]->color[k];
                        d[k] = col + (pc->tint[k] - col) * tint_a;
                    }
                }
            }
        }
    }
}

// The span over the layer (premultiplied), only the pixels it touched, and its coverage cleared again
static void resolve_span(Layer* L, Touched* hit) {
    for (int n = 0; n < hit->count; n++) {
        size_t i = hit->list[n];
        float* c = L->cover + 4 * i;
        float a = c[3];
        float* d = L->out + 4 * i;
        for (int k = 0; k < 3; k++) d[k] = c[k] * a + d[k] * (1.0f - a);
        d[3] = a + d[3] * (1.0f - a);
        c[3] = 0.0f;
    }
    hit->count = 0;
    hit->y0 = L->h, hit->y1 = -1;
}

static int band_row(const Layer* L, int band) { return (int)((int64_t)L->h * band / L->bands); }

// The batch's spans, in order, on one band's rows
static void band_item(void* arg, int band) {
    Layer* L = arg;
    int by0 = band_row(L, band), by1 = band_row(L, band + 1);
    if (by0 >= by1) return;
    const GpBuild* b = &L->so->build;
    Touched hit = { L->hit + (size_t)by0 * L->w, 0, L->h, -1 };
    for (int k = L->from; k < L->to && !cancelled(L); k++) {
        if (L->info[k].ymax < (float)by0 || L->info[k].ymin > (float)by1) continue;
        const GpSpan* sp = &L->so->spans[k];
        GpPush pc = span_push(L, sp);
        const float(*group)[2] = (const float(*)[2])L->rows + span_group(sp, k);
        for (uint32_t t = sp->first_index; t + 3 <= sp->first_index + sp->index_count; t += 3) {
            uint32_t at = t - sp->first_index;
            if (at % GP_ROW_GROUP == 0) {
                const float* r = group[at / GP_ROW_GROUP];
                if (r[1] < (float)by0 || r[0] > (float)by1) {
                    t += GP_ROW_GROUP - 3;
                    continue;
                }
            }
            ScreenVertex own[3];
            const ScreenVertex* v[3];
            const GpGpuPoint* pt[3];
            bool ok = true;
            for (int c = 0; c < 3 && ok; c++) {
                uint32_t index = b->idx[t + c], rel = index - L->base;
                if (rel < L->count) {
                    v[c] = &L->verts[rel];
                } else {
                    expand(L, index, &pc, &own[c]);
                    v[c] = &own[c];
                }
                ok = v[c]->state == SV_OK;
                pt[c] = &b->pts[index >> 2];
            }
            if (ok) raster_triangle(L, v, pt, &pc, by0, by1, &hit);
        }
        if (hit.count) {
            if (hit.y0 < L->band_y0[band]) L->band_y0[band] = hit.y0;
            if (hit.y1 > L->band_y1[band]) L->band_y1[band] = hit.y1;
            resolve_span(L, &hit);
            tl_atomic_store(&L->touched[k], 1);
        }
    }
}

// One object's spans, batch by batch. False without memory or cancelled.
static bool draw_object(Layer* L, int* strokes) {
    const GpSnapObject* so = L->so;
    int n = so->span_count;
    L->info = malloc(sizeof *L->info * (size_t)n);
    L->touched = calloc((size_t)n, sizeof *L->touched);
    L->rows = malloc(sizeof *L->rows * ((size_t)so->build.idx_count / GP_ROW_GROUP + (size_t)n + 1));
    bool ok = L->info && L->touched && L->rows;
    if (ok) tl_parallel_for((n + GP_SPAN_GRAIN - 1) / GP_SPAN_GRAIN, ranges_item, L);
    ScreenVertex* verts = NULL;
    uint32_t cap = 0;
    int last_stroke = -1;
    for (int from = 0; ok && from < n;) {
        uint32_t base = L->info[from].lo, top = L->info[from].hi;
        int to = from + 1;
        for (; to < n; to++) {
            uint32_t lo = L->info[to].lo < base ? L->info[to].lo : base;
            uint32_t hi = L->info[to].hi > top ? L->info[to].hi : top;
            if (hi - lo >= GP_BATCH_VERTICES) break;
            base = lo, top = hi;
        }
        uint32_t count = top - base + 1 < GP_BATCH_VERTICES ? top - base + 1 : GP_BATCH_VERTICES;
        if (count > cap) {
            ScreenVertex* grown = realloc(verts, sizeof *grown * (size_t)count);
            if (!grown) {
                ok = false;
                break;
            }
            verts = grown;
            cap = count;
        }
        memset(verts, 0, sizeof *verts * (size_t)count);
        L->from = from, L->to = to, L->base = base, L->count = count, L->verts = verts;
        tl_parallel_for((to - from + GP_SPAN_GRAIN - 1) / GP_SPAN_GRAIN, expand_item, L);
        if (!cancelled(L)) tl_parallel_for(L->bands, band_item, L);
        ok = !cancelled(L);
        for (int k = from; ok && k < to; k++)
            if (L->touched[k]) {
                if (so->spans[k].stroke != last_stroke) (*strokes)++;
                last_stroke = so->spans[k].stroke;
            }
        from = to;
    }
    free(verts);
    free(L->info);
    free((void*)L->touched);
    free(L->rows);
    L->rows = NULL;
    L->info = NULL;
    L->touched = NULL;
    return ok;
}

typedef struct DepthOrder {
    float depth;
    int object;
} DepthOrder;

static int far_first(const void* a, const void* b) {
    const DepthOrder *x = a, *y = b;
    if (x->depth != y->depth) return x->depth < y->depth ? 1 : -1;
    return x->object - y->object;
}

void gp_render_layer_free(GpRenderLayer* l) {
    if (!l) return;
    free(l->rgba);
    memset(l, 0, sizeof *l);
}

bool gp_render_layer(const GpRenderSnap* snap, const RenderCamera* cam, int w, int h, const float* depth, int bands,
                     volatile int32_t* cancel, GpRenderLayer* out) {
    if (!out) return false;
    memset(out, 0, sizeof *out);
    if (!snap || !cam || w <= 0 || h <= 0) return false;
    if (cam->pano) {
        out->w = w, out->h = h, out->y0 = h, out->y1 = -1, out->strokes = -1;
        return true;
    }
    Layer L;
    memset(&L, 0, sizeof L);
    L.cam = cam, L.depth = depth, L.cancel = cancel;
    L.w = w, L.h = h;
    L.bands = bands < 1 ? 1 : bands > h ? h : bands;
    L.cover = calloc((size_t)w * h, 4 * sizeof *L.cover);
    L.out = calloc((size_t)w * h, 4 * sizeof *L.out);
    L.hit = malloc((size_t)w * h * sizeof *L.hit);
    L.band_y0 = malloc(sizeof(int) * 2 * (size_t)L.bands);
    DepthOrder* order = malloc(sizeof *order * (size_t)snap->count);
    bool ok = L.cover && L.out && L.hit && L.band_y0 && order && !cancelled(&L);
    int strokes = 0;
    if (ok) {
        L.band_y1 = L.band_y0 + L.bands;
        for (int i = 0; i < L.bands; i++) L.band_y0[i] = h, L.band_y1[i] = -1;
        for (int i = 0; i < snap->count; i++) { // objects back to front by their origin
            const mat4* m = &snap->objects[i].model;
            order[i].depth = v3_dot(v3_sub(v3(m->m[12], m->m[13], m->m[14]), cam->pos), cam->fwd);
            order[i].object = i;
        }
        qsort(order, (size_t)snap->count, sizeof *order, far_first);
    }
    mat4 view = camera_matrix(cam);
    for (int n = 0; ok && n < snap->count; n++) {
        L.so = &snap->objects[order[n].object];
        memset(&L.pc, 0, sizeof L.pc);
        mat4 mvp = mat4_mul(view, L.so->model);
        memcpy(L.pc.mvp, mvp.m, sizeof L.pc.mvp);
        mat4 inv;
        if (!mat4_inverse(L.so->model, &inv)) inv = mat4_identity();
        vec3 eye = cam->ortho ? mat4_mul_dir(inv, v3_scale(cam->fwd, -1.0f)) : mat4_mul_point(inv, cam->pos);
        L.pc.eye[0] = eye.x, L.pc.eye[1] = eye.y, L.pc.eye[2] = eye.z, L.pc.eye[3] = cam->ortho ? 0.0f : 1.0f;
        L.pc.viewport[0] = (float)w, L.pc.viewport[1] = (float)h;
        L.pc.min_px = 0.5f;
        ok = draw_object(&L, &strokes);
    }
    if (ok) {
        out->w = w, out->h = h, out->y0 = h, out->y1 = -1, out->strokes = strokes;
        for (int i = 0; i < L.bands; i++) {
            if (L.band_y0[i] < out->y0) out->y0 = L.band_y0[i];
            if (L.band_y1[i] > out->y1) out->y1 = L.band_y1[i];
        }
        if (out->y1 >= out->y0) {
            out->rgba = L.out;
            L.out = NULL;
        }
    }
    free(L.cover);
    free(L.out);
    free(L.hit);
    free(L.band_y0);
    free(order);
    return ok;
}

// dst = layer + dst * (1 - layer.a) for one pixel's three colors; its alpha the same way
void gp_render_layer_over(const GpRenderLayer* l, float* rgba) {
    if (!l || !l->rgba || !rgba) return;
    for (size_t i = (size_t)l->y0 * l->w, end = (size_t)(l->y1 + 1) * l->w; i < end; i++) {
        const float* s = l->rgba + 4 * i;
        float a = s[3];
        if (a <= 0.0f) continue;
        float* d = rgba + 4 * i;
        for (int k = 0; k < 3; k++) d[k] = s[k] + d[k] * (1.0f - a);
        d[3] = a + d[3] * (1.0f - a);
    }
}

void gp_render_layer_over_planes(const GpRenderLayer* l, const float* rgb_in, const float* alpha_in, float* rgb_out,
                                 float* alpha_out) {
    if (!l || !rgb_in || !alpha_in || !rgb_out || !alpha_out) return;
    size_t px = (size_t)l->w * l->h;
    if (rgb_out != rgb_in) memcpy(rgb_out, rgb_in, px * 3 * sizeof *rgb_out);
    if (alpha_out != alpha_in) memcpy(alpha_out, alpha_in, px * sizeof *alpha_out);
    if (!l->rgba) return;
    for (size_t i = (size_t)l->y0 * l->w, end = (size_t)(l->y1 + 1) * l->w; i < end; i++) {
        const float* s = l->rgba + 4 * i;
        float a = s[3];
        if (a <= 0.0f) continue;
        for (int k = 0; k < 3; k++) rgb_out[3 * i + k] = s[k] + rgb_out[3 * i + k] * (1.0f - a);
        alpha_out[i] = a + alpha_out[i] * (1.0f - a);
    }
}

int gp_render_composite(const GpRenderSnap* snap, const RenderCamera* cam, float* rgba, int w, int h, const float* depth) {
    if (!snap || !cam || !rgba || w <= 0 || h <= 0) return 0;
    GpRenderLayer layer;
    if (!gp_render_layer(snap, cam, w, h, depth, GP_BANDS_PER_THREAD * tl_pool_threads(), NULL, &layer)) return 0;
    gp_render_layer_over(&layer, rgba);
    int strokes = layer.strokes;
    gp_render_layer_free(&layer);
    return strokes;
}

// --- The app's background composition --------------------------------------------------------------------------------

struct GpRenderTask {
    GpRenderSnap* snap;
    RenderCamera cam;
    int w, h;
    GpRenderLayer layer;
    volatile int32_t cancel, done;
    bool ok;
    TlThread* thread; // NULL once joined
};

static int task_run(void* arg) {
    GpRenderTask* t = arg;
    t->ok = gp_render_layer(t->snap, &t->cam, t->w, t->h, NULL, GP_BANDS_PER_THREAD * tl_pool_threads(), &t->cancel,
                            &t->layer);
    tl_atomic_store(&t->done, 1); // after the layer is complete
    return 0;
}

GpRenderTask* gp_render_task_start(GpRenderSnap* snap, const RenderCamera* cam, int w, int h) {
    if (!snap || !cam || w <= 0 || h <= 0) return NULL;
    GpRenderTask* t = calloc(1, sizeof *t);
    if (!t) return NULL;
    t->snap = snap;
    t->cam = *cam;
    t->w = w, t->h = h;
    t->thread = tl_thread_start(task_run, t);
    if (!t->thread) {
        free(t); // the snapshot stays the caller's
        return NULL;
    }
    return t;
}

static void task_join(GpRenderTask* t) {
    if (t->thread) tl_thread_join(t->thread);
    t->thread = NULL;
}

const GpRenderLayer* gp_render_task_layer(GpRenderTask* t, bool wait, bool* failed) {
    if (failed) *failed = false;
    if (!t) return NULL;
    if (!wait && !tl_atomic_load(&t->done)) return NULL;
    task_join(t);
    if (failed) *failed = !t->ok;
    return t->ok ? &t->layer : NULL;
}

void gp_render_task_free(GpRenderTask* t) {
    if (!t) return;
    tl_atomic_store(&t->cancel, 1);
    task_join(t);
    gp_render_snapshot_free(t->snap);
    gp_render_layer_free(&t->layer);
    free(t);
}

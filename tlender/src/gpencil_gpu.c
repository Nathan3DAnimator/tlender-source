// Grease Pencil geometry, the CPU side (gpencil_gpu.h; no Vulkan calls): the points and indices of an object at a
// frame, and the vertex and fragment math the shaders mirror line by line (gpencil.vert / gpencil.frag).
#include "gpencil_gpu.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gpencil_internal.h"
#include "gpencil_material.h"
#include "scene.h"

#define GP_MAX_GHOSTS 256 // per layer and frame

// --- The build -------------------------------------------------------------------------------------------------------------

typedef struct Builder {
    GpBuild* b;
    uint32_t pt_cap, idx_cap;
    int range_cap;
    bool oom;
    bool want_spans;
    GpSpan* spans;
    uint32_t span_cap;
    int span_count, stroke_serial;
    uint32_t stroke_bits; // the block-local stroke index, in every point's flags (GPGPU_STROKE_SHIFT)
} Builder;

static bool builder_grow(Builder* bd, void** arr, uint32_t* cap, uint64_t need, size_t sz) {
    if (bd->oom) return false;
    if (need <= *cap) return true;
    uint64_t nc = *cap ? *cap : 256;
    while (nc < need) nc *= 2;
    void* p = nc < (1u << 30) ? realloc(*arr, sz * (size_t)nc) : NULL;
    if (!p) {
        bd->oom = true;
        return false;
    }
    *arr = p;
    *cap = (uint32_t)nc;
    return true;
}

// The style of material slot `mat` of the object (clamped, as Blender does); a missing or ordinary material draws as a
// new Grease Pencil one (a black line).
static void object_style(const Scene* s, const Object* o, int mat, MaterialGpStyle* st) {
    material_gp_style_default(st);
    if (o->slot_count <= 0) return;
    if (mat < 0) mat = 0;
    if (mat >= o->slot_count) mat = o->slot_count - 1;
    int m = o->mat_slots[mat];
    if (m >= 0 && m < s->material_count && s->materials[m].is_gpencil) *st = s->materials[m].gp;
}

static GpGpuPoint* push_point(Builder* bd, vec3 co, float radius, const float rgba[4], float alpha, uint32_t flags,
                              float u, float softness) {
    GpBuild* b = bd->b;
    if (!builder_grow(bd, (void**)&b->pts, &bd->pt_cap, (uint64_t)b->pt_count + 1, sizeof *b->pts)) return NULL;
    GpGpuPoint* p = &b->pts[b->pt_count++];
    memset(p, 0, sizeof *p);
    p->pos[0] = co.x, p->pos[1] = co.y, p->pos[2] = co.z;
    p->radius = radius;
    p->color[0] = rgba[0], p->color[1] = rgba[1], p->color[2] = rgba[2], p->color[3] = rgba[3] * alpha;
    p->flags = flags | bd->stroke_bits;
    p->other = -1;
    p->u = u;
    p->softness = softness;
    return p;
}

static void push_tri(Builder* bd, uint32_t a, uint32_t b_, uint32_t c) {
    GpBuild* b = bd->b;
    if (!builder_grow(bd, (void**)&b->idx, &bd->idx_cap, (uint64_t)b->idx_count + 3, sizeof *b->idx)) return;
    b->idx[b->idx_count++] = a;
    b->idx[b->idx_count++] = b_;
    b->idx[b->idx_count++] = c;
}

// A vertex v is 4 * point + corner (gpencil_gpu.h, slice D): 0 left-in, 1 right-in, 2 left-out, 3 right-out.
// The segment i -> j goes from i's out pair to j's in pair.
static void push_segment(Builder* bd, uint32_t i, uint32_t j) {
    push_tri(bd, 4 * i + 2, 4 * i + 3, 4 * j);
    push_tri(bd, 4 * i + 3, 4 * j + 1, 4 * j);
}

// Point p's join (the bevel) or cap: from its in pair to its out pair; no area otherwise (the rasterizer drops it)
static void push_join(Builder* bd, uint32_t p) {
    push_tri(bd, 4 * p, 4 * p + 1, 4 * p + 2);
    push_tri(bd, 4 * p + 1, 4 * p + 3, 4 * p + 2);
}

// The line of a stroke: one vertex of the buffer per point (START / END on the ends; both on a 1-point stroke: the dot)
static void push_line(Builder* bd, const GpPoint* pts, int n, const float rgba[4], bool cyclic, int cap_start,
                      int cap_end, float softness) {
    GpBuild* b = bd->b;
    uint32_t first = b->pt_count;
    cyclic = cyclic && n > 2;
    uint32_t caps = (cap_start == GP_CAP_FLAT ? GPGPU_FLAT_START : 0) | (cap_end == GP_CAP_FLAT ? GPGPU_FLAT_END : 0);
    float u = 0.0f;
    for (int i = 0; i < n; i++) {
        if (i) u += v3_len(v3_sub(pts[i].co, pts[i - 1].co));
        uint32_t flags = caps;
        if (cyclic) {
            if (i == 0 || i == n - 1) flags |= GPGPU_CYCLIC;
        } else {
            if (i == 0) flags |= GPGPU_START;
            if (i == n - 1) flags |= GPGPU_END;
        }
        push_point(bd, pts[i].co, pts[i].radius, rgba, pts[i].opacity, flags, u, softness);
    }
    if (bd->oom) return;
    uint32_t count = b->pt_count - first;
    if (cyclic) {
        b->pts[first].other = (int32_t)(first + count - 1);
        b->pts[first + count - 1].other = (int32_t)first;
    }
    for (uint32_t i = 0; i < count; i++) { // along the stroke: each point's join, then the segment that leaves it
        push_join(bd, first + i);
        if (i + 1 < count) push_segment(bd, first + i, first + i + 1);
    }
    if (cyclic) push_segment(bd, first + count - 1, first);
}

static void push_span(Builder* bd, uint32_t first_index) {
    if (!bd->want_spans || bd->oom || bd->b->idx_count == first_index) return;
    if (!builder_grow(bd, (void**)&bd->spans, &bd->span_cap, (uint64_t)bd->span_count + 1, sizeof *bd->spans)) return;
    GpSpan* sp = &bd->spans[bd->span_count++];
    sp->first_index = first_index;
    sp->index_count = bd->b->idx_count - first_index;
    sp->range = bd->b->range_count; // the range pushed after the drawing
    sp->stroke = bd->stroke_serial;
}

// One block's strokes. The ear clipping runs only for the strokes whose material shows a fill.
static void push_block(Builder* bd, const Scene* s, const Object* o, GpBlock* bk) {
    for (int k = 0; k < bk->stroke_count && !bd->oom; k++) {
        const GpStroke* st = &bk->strokes[k];
        MaterialGpStyle style;
        object_style(s, o, st->mat, &style);
        float fill_a = style.fill_rgba[3] * st->fill_opacity;
        bd->stroke_serial++;
        bd->stroke_bits = (uint32_t)(k < 0xffff ? k : 0xffff) << GPGPU_STROKE_SHIFT;
        uint32_t span_start = bd->b->idx_count;
        if (style.show_fill && st->count >= 3 && fill_a > 0.0f) { // the fill under the line
            const uint32_t* tris = NULL;
            int tri_count = gp_block_fill(bk, k, &tris);
            if (tri_count < 0) {
                bd->oom = true;
                return;
            }
            uint32_t base = bd->b->pt_count;
            for (int i = 0; i < st->count; i++)
                push_point(bd, bk->points[st->first + i].co, 0.0f, style.fill_rgba, st->fill_opacity, GPGPU_FILL, 0.0f, 0.0f);
            for (int t = 0; t < tri_count && !bd->oom; t++) {
                const uint32_t* tri = &tris[3 * t];
                push_tri(bd, 4 * (base + tri[0] - (uint32_t)st->first), 4 * (base + tri[1] - (uint32_t)st->first),
                         4 * (base + tri[2] - (uint32_t)st->first));
            }
            push_span(bd, span_start);
        }
        if (style.show_stroke && style.stroke_rgba[3] > 0.0f) {
            span_start = bd->b->idx_count;
            push_line(bd, bk->points + st->first, st->count, style.stroke_rgba, st->cyclic != 0, st->cap_start, st->cap_end,
                      st->softness);
            push_span(bd, span_start);
            if (bd->b->stroke_lines) { // gp_build_block: where this stroke's line is (Edit Mode's highlight)
                bd->b->stroke_lines[2 * k] = span_start;
                bd->b->stroke_lines[2 * k + 1] = bd->b->idx_count - span_start;
            }
        }
    }
}

static void push_drawing(Builder* bd, const Scene* s, const Object* o, GpDrawing* d) {
    for (int j = 0; j < d->block_count && !bd->oom; j++) push_block(bd, s, o, d->blocks[j]);
}

static void push_range(Builder* bd, uint32_t first_index, int layer, int side, float layer_opacity, float ghost_alpha,
                       const float tint[4]) {
    float opacity = layer_opacity * ghost_alpha;
    GpBuild* b = bd->b;
    if (bd->oom || b->idx_count == first_index) return;
    uint32_t cap = (uint32_t)bd->range_cap;
    if (!builder_grow(bd, (void**)&b->ranges, &cap, (uint64_t)b->range_count + 1, sizeof *b->ranges)) return;
    bd->range_cap = (int)cap;
    GpDrawRange* r = &b->ranges[b->range_count++];
    r->first_index = first_index;
    r->index_count = b->idx_count - first_index;
    r->layer = layer;
    r->ghost_side = side;
    r->opacity = opacity;
    r->ghost_alpha = ghost_alpha;
    memcpy(r->tint, tint, sizeof r->tint);
}

static int ghost_cmp(const void* a, const void* b) { // the farthest first: the nearer ones over them
    const GpGhost *x = a, *y = b;
    return x->rank != y->rank ? y->rank - x->rank : x->side - y->side; // same rank: the one before first
}

static uint64_t hash_bytes(uint64_t h, const void* data, size_t n) {
    const uint8_t* p = data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ULL;
    return h;
}
#define HASH(h, v) h = hash_bytes(h, &(v), sizeof(v))

float gp_layer_band(VkFormat depth_format) {
    bool d16 = depth_format == VK_FORMAT_D16_UNORM || depth_format == VK_FORMAT_D16_UNORM_S8_UINT;
    return d16 ? 2.0f / 65535.0f : 1.0f / 8388608.0f; // 2 steps of the format
}

uint32_t gp_layer_strokes_per_clear(VkFormat depth_format) {
    return (uint32_t)floor(1.0 / (3.0 * (double)gp_layer_band(depth_format))) - 1u;
}

uint64_t gp_object_style_key(const Scene* s, const Object* o) {
    uint64_t h = 1469598103934665603ULL;
    HASH(h, o->slot_count);
    for (int k = 0; k < o->slot_count; k++) {
        MaterialGpStyle st;
        object_style(s, o, k, &st);
        HASH(h, st.show_stroke);
        HASH(h, st.show_fill);
        h = hash_bytes(h, st.stroke_rgba, sizeof st.stroke_rgba);
        h = hash_bytes(h, st.fill_rgba, sizeof st.fill_rgba);
    }
    return h ? h : 1;
}

uint64_t gp_build_key(const Scene* s, int object, int scene_frame, bool ghosts) {
    if (object < 0 || object >= s->object_count) return 0;
    const Object* o = &s->objects[object];
    const GpData* g = object_gpencil_c(s, o);
    if (!g) return 0;
    uint64_t h = 1469598103934665603ULL;
    for (int i = 0; i < g->layer_count; i++) {
        const GpLayer* l = &g->layers[i];
        HASH(h, l->hide);
        int at = l->hide ? -1 : gp_layer_frame_at(l, scene_frame);
        uint64_t rev = at >= 0 ? l->frames[at].drawing->revision : 0;
        HASH(h, rev);
        if (!ghosts || l->hide) continue;
        GpGhost gh[GP_MAX_GHOSTS];
        int n = gp_onion_ghosts(g, i, scene_frame, gh, GP_MAX_GHOSTS);
        for (int k = 0; k < n; k++) {
            HASH(h, l->frames[gh[k].frame_index].drawing->revision);
            HASH(h, gh[k].side);
            HASH(h, gh[k].alpha);
        }
        if (n) {
            HASH(h, g->onion.use_colors);
            h = hash_bytes(h, g->onion.color_before, sizeof g->onion.color_before);
            h = hash_bytes(h, g->onion.color_after, sizeof g->onion.color_after);
        }
    }
    uint64_t style = gp_object_style_key(s, o);
    HASH(h, style);
    return h ? h : 1;
}

void gp_build_rebase(GpBuild* b, uint32_t point_base) {
    for (uint32_t i = 0; i < b->idx_count; i++) b->idx[i] += 4 * point_base;
    for (uint32_t i = 0; i < b->pt_count; i++)
        if (b->pts[i].other >= 0) b->pts[i].other += (int32_t)point_base;
}

bool gp_build_block(const Scene* s, const Object* o, GpBlock* b, uint32_t point_base, GpBuild* out) {
    memset(out, 0, sizeof *out);
    Builder bd = { out };
    out->stroke_lines = calloc((size_t)(b->stroke_count ? b->stroke_count : 1) * 2, sizeof *out->stroke_lines);
    if (!out->stroke_lines) return false;
    out->stroke_line_count = b->stroke_count;
    push_block(&bd, s, o, b);
    if (bd.oom) {
        gp_build_free(out);
        return false;
    }
    gp_build_rebase(out, point_base);
    out->key = gp_object_style_key(s, o);
    return true;
}

void gp_build_free(GpBuild* b) {
    if (!b) return;
    free(b->pts);
    free(b->idx);
    free(b->ranges);
    free(b->stroke_lines);
    memset(b, 0, sizeof *b);
}

bool gp_walk_ranges(const GpData* g, int scene_frame, bool ghosts, GpRangeFn fn, void* arg) {
    for (int i = 0; i < g->layer_count; i++) {
        const GpLayer* l = &g->layers[i];
        if (l->hide) continue;
        if (ghosts) {
            GpGhost gh[GP_MAX_GHOSTS];
            int n = gp_onion_ghosts(g, i, scene_frame, gh, GP_MAX_GHOSTS);
            qsort(gh, (size_t)n, sizeof *gh, ghost_cmp);
            for (int k = 0; k < n; k++)
                if (!fn(arg, i, gh[k].side, gh[k].alpha, l->frames[gh[k].frame_index].drawing)) return false;
        }
        int at = gp_layer_frame_at(l, scene_frame);
        if (at >= 0 && !fn(arg, i, 0, 1.0f, l->frames[at].drawing)) return false;
    }
    return true;
}

typedef struct ObjectWalk {
    Builder* bd;
    const Scene* s;
    const Object* o;
    const GpData* g;
} ObjectWalk;

static bool object_range(void* arg, int layer, int side, float ghost_alpha, GpDrawing* d) {
    ObjectWalk* w = arg;
    const GpLayer* l = &w->g->layers[layer];
    uint32_t first = w->bd->b->idx_count;
    push_drawing(w->bd, w->s, w->o, d);
    float tint[4];
    if (side && w->g->onion.use_colors) {
        const float* c = side < 0 ? w->g->onion.color_before : w->g->onion.color_after;
        tint[0] = c[0], tint[1] = c[1], tint[2] = c[2], tint[3] = 1.0f;
    } else {
        memcpy(tint, l->tint, sizeof tint);
    }
    push_range(w->bd, first, layer, side, l->opacity, ghost_alpha, tint);
    return !w->bd->oom;
}

static bool build_object(Scene* s, int object, int scene_frame, bool ghosts, GpBuild* out, GpSpan** spans,
                         int* span_count) {
    memset(out, 0, sizeof *out);
    if (spans) *spans = NULL, *span_count = 0;
    if (object < 0 || object >= s->object_count) return false;
    const Object* o = &s->objects[object];
    GpData* g = object_gpencil(s, o);
    if (!g) return false;
    Builder bd = { out };
    bd.want_spans = spans != NULL;
    ObjectWalk walk = { &bd, s, o, g };
    gp_walk_ranges(g, scene_frame, ghosts, object_range, &walk);
    if (bd.oom) {
        gp_build_free(out);
        free(bd.spans);
        return false;
    }
    out->key = gp_build_key(s, object, scene_frame, ghosts);
    if (spans) *spans = bd.spans, *span_count = bd.span_count;
    return true;
}

bool gp_build_object(Scene* s, int object, int scene_frame, bool ghosts, GpBuild* out) {
    return build_object(s, object, scene_frame, ghosts, out, NULL, NULL);
}

bool gp_build_object_spans(Scene* s, int object, int scene_frame, bool ghosts, GpBuild* out, GpSpan** spans,
                           int* span_count) {
    return build_object(s, object, scene_frame, ghosts, out, spans, span_count);
}

bool gp_build_live(const Scene* s, const GpLiveStroke* live, GpBuild* out) {
    memset(out, 0, sizeof *out);
    if (!live || live->object < 0 || live->object >= s->object_count) return false;
    const Object* o = &s->objects[live->object];
    const GpData* g = object_gpencil_c(s, o);
    if (!g || g->layer_active < 0) return false;
    if (live->count <= 0) return true;
    const GpLayer* l = &g->layers[g->layer_active];
    Builder bd = { out };
    MaterialGpStyle style;
    object_style(s, o, live->mat, &style);
    if (style.show_stroke)
        push_line(&bd, live->pts, live->count, style.stroke_rgba, live->cyclic, GP_CAP_ROUND, GP_CAP_ROUND, 0.0f);
    else if (style.show_fill) // a fill-only material still shows where the pointer goes
        push_line(&bd, live->pts, live->count, style.fill_rgba, live->cyclic, GP_CAP_ROUND, GP_CAP_ROUND, 0.0f);
    push_range(&bd, 0, g->layer_active, 0, l->opacity, 1.0f, l->tint);
    if (bd.oom) {
        gp_build_free(out);
        return false;
    }
    out->key = live->serial;
    return true;
}

// --- The vertex and fragment math (gpencil.vert / gpencil.frag mirror it line by line) -------------------------------------

static vec3 pt_pos(const GpGpuPoint* p) { return v3(p->pos[0], p->pos[1], p->pos[2]); }

static bool same_pos(const GpGpuPoint* a, const GpGpuPoint* b) {
    return a->pos[0] == b->pos[0] && a->pos[1] == b->pos[1] && a->pos[2] == b->pos[2];
}

// The point before (dir -1) or after (dir +1) i in its stroke, -1 when i is its end
static int pt_neighbor(const GpGpuPoint* pts, uint32_t count, int i, int dir) {
    uint32_t f = pts[i].flags;
    if (dir < 0 && (f & GPGPU_START)) return -1;
    if (dir > 0 && (f & GPGPU_END)) return -1;
    if (f & GPGPU_CYCLIC) {
        int o = pts[i].other;
        if (o >= 0 && (dir < 0 ? o > i : o < i)) return o;
    }
    int j = i + dir;
    return j >= 0 && j < (int)count ? j : -1;
}

// The direction of the stroke on one side of i (toward +1), skipping one point at the same place: the neighbor it
// points to, -1 at an end (t untouched)
static int pt_tangent(const GpGpuPoint* pts, uint32_t count, int i, int dir, vec3* t) {
    int j = pt_neighbor(pts, count, i, dir);
    if (j >= 0 && same_pos(&pts[j], &pts[i])) j = pt_neighbor(pts, count, j, dir);
    if (j < 0 || same_pos(&pts[j], &pts[i])) return -1;
    vec3 d = v3_sub(pt_pos(&pts[j]), pt_pos(&pts[i]));
    *t = v3_norm(dir > 0 ? d : v3_scale(d, -1.0f));
    return j;
}

static void clip_of(const GpPush* pc, vec3 p, float out[4]) {
    const float* m = pc->mvp;
    for (int r = 0; r < 4; r++) out[r] = m[r] * p.x + m[4 + r] * p.y + m[8 + r] * p.z + m[12 + r];
}

// Framebuffer pixels between two object-space points (0 behind the eye)
static float pixels_between(const GpPush* pc, vec3 a, vec3 b) {
    float ca[4], cb[4];
    clip_of(pc, a, ca);
    clip_of(pc, b, cb);
    if (ca[3] <= 1e-6f || cb[3] <= 1e-6f) return 0.0f;
    float dx = (cb[0] / cb[3] - ca[0] / ca[3]) * 0.5f * pc->viewport[0];
    float dy = (cb[1] / cb[3] - ca[1] / ca[3]) * 0.5f * pc->viewport[1];
    return sqrtf(dx * dx + dy * dy);
}

void gp_expand_point(const GpGpuPoint* pts, uint32_t count, int i, const GpPush* pc, GpVertexOut out[4]) {
    const GpGpuPoint* p = &pts[i];
    vec3 pos = pt_pos(p);
    for (int c = 0; c < 4; c++) {
        out[c].across = out[c].along = out[c].half_px = 0.0f;
        out[c].fade = 1.0f;
    }
    if (p->flags & GPGPU_FILL) {
        clip_of(pc, pos, out[0].clip);
        for (int c = 1; c < 4; c++) memcpy(out[c].clip, out[0].clip, sizeof out[0].clip);
        return;
    }
    vec3 eye = v3(pc->eye[0], pc->eye[1], pc->eye[2]);
    vec3 e = v3_norm(pc->eye[3] != 0.0f ? v3_sub(eye, pos) : eye);
    vec3 tin = v3(0, 0, 0), tout = v3(0, 0, 0);
    int jin = pt_tangent(pts, count, i, -1, &tin), jout = pt_tangent(pts, count, i, 1, &tout);
    if (jin < 0 && jout < 0) { // a dot: the view's x axis (the screen x gradient of the matrix), across the eye ray
        vec3 x = v3(pc->mvp[0], pc->mvp[4], pc->mvp[8]);
        x = v3_sub(x, v3_scale(e, v3_dot(x, e)));
        tout = v3_norm(x);
        tin = tout;
    } else if (jin < 0) {
        tin = tout;
    } else if (jout < 0) {
        tout = tin;
    }
    vec3 n_in = v3_norm(v3_cross(tin, e)), n_out = v3_norm(v3_cross(tout, e));
    bool start = (p->flags & GPGPU_START) != 0, end = (p->flags & GPGPU_END) != 0;
    // an interior point: the miter direction m and its length L; past the limit, a bevel
    vec3 m = n_out, width_dir = start ? n_out : n_in;
    float L = 1.0f, inner = 0.0f; // inner: the inner side of a bevel (-1 left, +1 right), 0 no bevel
    if (!start && !end) {
        vec3 sum = v3_add(n_in, n_out);
        bool back = !(v3_dot(sum, sum) > 1e-8f); // the stroke turns straight back
        if (!back) {
            m = v3_norm(sum);
            float c = v3_dot(m, n_in);
            L = 1.0f / (c > 1e-4f ? c : 1e-4f);
        }
        width_dir = m;
        if (back || L > GP_GPU_MITER_LIMIT) {
            inner = v3_dot(tout, n_in) > 0.0f ? 1.0f : -1.0f; // the side the stroke turns to
            if (back) {
                m = v3_scale(v3_norm(v3_cross(e, n_in)), -inner);
                L = 1e4f;
            }
            width_dir = n_out;
        }
    }
    float radius = p->radius, fade = 1.0f;
    float half_px = pixels_between(pc, pos, v3_add(pos, v3_scale(width_dir, radius)));
    if ((pc->flags & GPPUSH_SELECT) && half_px > 1e-6f) { // Edit Mode's highlight: min_px wide, whatever the radius
        radius *= pc->min_px / half_px;
        half_px = pc->min_px;
    } else if (half_px < pc->min_px && half_px > 1e-6f) { // thinner than a pixel: widened, and fainter
        float k = pc->min_px / half_px;
        radius *= k;
        fade = 1.0f / k;
        half_px = pc->min_px;
    } else if (half_px <= 1e-6f) {
        fade = 0.0f;
        half_px = 1e-6f;
    }
    float grow = 1.0f + 1.0f / (half_px > 0.5f ? half_px : 0.5f); // a pixel more for the antialiased edge
    float wide = radius * grow;
    float k = 1.0f; // a bevel's inner corner never passes the neighbor points (on screen)
    if (inner != 0.0f && jin >= 0 && jout >= 0) {
        float a = pixels_between(pc, pos, pt_pos(&pts[jin])), b = pixels_between(pc, pos, pt_pos(&pts[jout]));
        float along_px = half_px * grow * sqrtf(L * L - 1.0f);
        float room = a < b ? a : b;
        if (along_px > room) k = along_px > 1e-6f ? room / along_px : 0.0f;
    }
    // The bevel's edge: the bevel triangle's across runs from the far inner corner to the outer ones, so its coverage
    // edge would fall inside the chord. The outer corners slide a little along their own segment (across unchanged, the
    // segments' sides stay straight) until the edge is the true bevel's, never more than two antialiasing margins.
    float slide = 0.0f;
    vec3 along_in = v3(0, 0, 0), along_out = v3(0, 0, 0);
    if (inner != 0.0f) {
        float c = v3_dot(m, n_in);
        c = c > 0.0f ? c : 0.0f;
        float chord = wide * c, deep = wide * L * k, sine = sqrtf(1.0f - c * c);
        float at = (2.0f * chord + deep * (grow - 1.0f)) / (grow + 1.0f);
        slide = sine > 1e-3f ? (at - chord) / sine : 0.0f;
        float most = 2.0f * (wide - radius);
        slide = slide < 0.0f ? 0.0f : slide > most ? most : slide;
        along_in = v3_norm(v3_cross(e, n_in));
        along_out = v3_norm(v3_cross(e, n_out));
    }
    for (int c = 0; c < 4; c++) {
        float s = (c & 1) ? 1.0f : -1.0f;
        bool leaving = c >= 2; // the out pair
        vec3 off;
        float along = 0.0f;
        if (start || end) {
            off = v3_scale(start ? n_out : n_in, s * wide);
            if (start && !leaving && !(p->flags & GPGPU_FLAT_START)) { // the round cap behind the start
                off = v3_sub(off, v3_scale(tout, wide));
                along = -grow;
            }
            if (end && leaving && !(p->flags & GPGPU_FLAT_END)) { // and the one past the end
                off = v3_add(off, v3_scale(tin, wide));
                along = grow;
            }
        } else if (inner == 0.0f) {
            off = v3_scale(m, s * wide * L);
        } else if (s == inner) {
            off = v3_scale(m, inner * wide * L * k);
        } else {
            off = v3_scale(leaving ? n_out : n_in, s * wide);
            off = v3_add(off, v3_scale(leaving ? along_out : along_in, leaving ? -slide : slide));
        }
        out[c].across = s * grow;
        out[c].along = along;
        out[c].half_px = half_px;
        out[c].fade = fade;
        clip_of(pc, v3_add(pos, off), out[c].clip);
    }
}

void gp_expand_vertex(const GpGpuPoint* pts, uint32_t count, uint32_t v, const GpPush* pc, GpVertexOut* out) {
    GpVertexOut four[4];
    gp_expand_point(pts, count, (int)(v >> 2), pc, four);
    *out = four[v & 3];
}

float gp_fragment_coverage(float across, float along, float half_px, float softness, bool round_cap) {
    if (half_px <= 0.0f) return 1.0f; // a fill
    float d = round_cap ? sqrtf(across * across + along * along) : fabsf(across);
    float c = 0.5f + (1.0f - d) * half_px;
    c = c < 0.0f ? 0.0f : c > 1.0f ? 1.0f : c;
    if (softness > 0.0f) {
        float t = (1.0f - d) / softness;
        t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
        t = t * t * (3.0f - 2.0f * t);
        if (t < c) c = t;
    }
    return c;
}

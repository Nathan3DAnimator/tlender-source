// Grease Pencil Fill tool (gpencil_fill.h): the byte grid, the boundary strokes as capsules, the flood, the area grown or
// shrunk, its outline and the new stroke on the drawing plane; the gap closure and its visual aids.
#include "gpencil_fill.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gpencil_material.h"
#include "gpencil_stroke.h"
#include "i18n.h"
#include "platform.h"
#include "scene.h"
#include "view3d.h"

const char* gp_fill_result_msgid(int r) {
    switch (r) {
    case GP_FILLR_ON_LINE: return N_("O clique caiu em cima de uma linha: clique dentro de uma área fechada");
    case GP_FILLR_OPEN:
        return N_("Área aberta: o contorno tem uma abertura ou sai da vista. Use Fechar vãos (botão embaixo na vista ou Opções do balde), feche com o lápis ou afaste a vista");
    case GP_FILLR_TOO_SMALL:
        return N_("Área pequena demais para preencher: aproxime a vista, aumente a Precisão ou Dilatar");
    case GP_FILLR_OFF_PLANE: return N_("O plano de desenho está de lado: use a vista de frente (Numpad 1) ou mude o Plano");
    case GP_FILLR_REFUSED: return N_("A camada ativa não pode receber o preenchimento");
    case GP_FILLR_MEMORY: return N_("Memória insuficiente");
    default: return "";
    }
}

bool gp_fill_material_fills(const Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return false;
    int m = object_active_material(s, &s->objects[object]);
    if (m < 0 || m >= s->material_count || !s->materials[m].is_gpencil) return false;
    return s->materials[m].gp.show_fill && s->materials[m].gp.fill_rgba[3] > 0.0f;
}

int gp_fill_layer_below(const GpData* g) {
    for (int i = g ? g->layer_active - 1 : -1; i >= 0; i--)
        if (i < g->layer_count && strcmp(g->layers[i].name, "Fills") == 0) return i;
    return -1;
}

// --- The grid ------------------------------------------------------------------------------------------------------------

bool gp_fill_grid_init(GpFillGrid* g, float view_x, float view_y, float view_w, float view_h, float precision) {
    memset(g, 0, sizeof *g);
    if (!(view_w >= 1.0f) || !(view_h >= 1.0f)) return false;
    float scale = precision >= 0.05f ? precision <= 8.0f ? precision : 8.0f : 0.05f;
    double area = (double)view_w * (double)view_h;
    if (area * scale * scale > GP_FILL_MAX_PIXELS) scale = (float)sqrt(GP_FILL_MAX_PIXELS / area);
    double w = ceil((double)view_w * scale), h = ceil((double)view_h * scale);
    while (w * h > GP_FILL_MAX_PIXELS) { // the rounding up of the sides
        scale *= 0.999f;
        w = ceil((double)view_w * scale), h = ceil((double)view_h * scale);
    }
    g->cell = calloc((size_t)(w * h), 1);
    if (!g->cell) return false;
    g->w = (int)w, g->h = (int)h;
    g->scale = scale;
    g->ox = view_x, g->oy = view_y;
    return true;
}

void gp_fill_grid_free(GpFillGrid* g) {
    if (!g) return;
    free(g->cell);
    free(g->scratch);
    memset(g, 0, sizeof *g);
}

static void fill_mark(GpFillGrid* g, float x, float y, int row_lo, int row_hi, uint8_t bits) {
    if (!(x >= 0.0f && x < (float)g->w && y >= (float)row_lo && y < (float)row_hi)) return;
    g->cell[(size_t)(int)y * g->w + (int)x] |= bits;
}

// The capsule's pixels in the rows [row_lo, row_hi): a convex shape, so one span a row (the union of the two ends' discs
// and of the body between them)
static void capsule_rows(GpFillGrid* g, float x0, float y0, float x1, float y1, float r, uint8_t bits, int row_lo,
                         int row_hi) {
    if (!(r >= 0.5f)) r = 0.5f;
    float R = r + 1e-3f; // a center exactly on the border is inside, whatever the rounding says
    float top = (y0 < y1 ? y0 : y1) - R, bottom = (y0 > y1 ? y0 : y1) + R;
    if (!(top < (float)row_hi && bottom >= (float)row_lo)) return;
    if (!((x0 < x1 ? x0 : x1) - R < (float)g->w && (x0 > x1 ? x0 : x1) + R >= 0.0f)) return;
    // Thinner than half a pixel's diagonal, a disc may hold no center: the ends' own pixels keep the chain watertight
    if (r < 0.7072f) {
        fill_mark(g, x0, y0, row_lo, row_hi, bits);
        fill_mark(g, x1, y1, row_lo, row_hi, bits);
    }
    int first = top - 0.5f <= (float)row_lo ? row_lo : (int)ceilf(top - 0.5f);
    int last = bottom - 0.5f >= (float)(row_hi - 1) ? row_hi - 1 : (int)floorf(bottom - 0.5f);
    float dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy);
    float R2 = R * R;
    // The body: along [0, len] and across [-R, R] of the segment, each an interval of x - x0 that moves linearly with the
    // row (a = yc - y0): [from + a * k, to + a * k]. A side parallel to the rows only says which rows have it
    bool body = len > 1e-6f;
    float ux = body ? dx / len : 0.0f, uy = body ? dy / len : 0.0f;
    bool along = fabsf(ux) > 1e-6f, across = fabsf(uy) > 1e-6f;
    float along_k = 0.0f, along_from = -1e30f, along_to = 1e30f, across_k = 0.0f, across_from = -1e30f, across_to = 1e30f;
    if (along) {
        float inv = 1.0f / ux, end = len * inv;
        along_k = -uy * inv;
        along_from = end < 0.0f ? end : 0.0f, along_to = end > 0.0f ? end : 0.0f;
    }
    if (across) {
        float inv = 1.0f / uy, half = R * fabsf(inv);
        across_k = ux * inv;
        across_from = -half, across_to = half;
    }
    float right = (float)g->w - 0.5f;
    for (int row = first; row <= last; row++) {
        float yc = (float)row + 0.5f, lo = FLT_MAX, hi = -FLT_MAX;
        float a = yc - y0, b = yc - y1;
        if (a * a <= R2) {
            float s = sqrtf(R2 - a * a);
            lo = x0 - s, hi = x0 + s;
        }
        if (b * b <= R2) {
            float s = sqrtf(R2 - b * b);
            if (x1 - s < lo) lo = x1 - s;
            if (x1 + s > hi) hi = x1 + s;
        }
        if (body && (along || (a * uy >= 0.0f && a * uy <= len)) && (across || (a * ux >= -R && a * ux <= R))) {
            float from = along_from + a * along_k, to = along_to + a * along_k;
            float c = a * across_k;
            if (across_from + c > from) from = across_from + c;
            if (across_to + c < to) to = across_to + c;
            if (from <= to) {
                if (x0 + from < lo) lo = x0 + from;
                if (x0 + to > hi) hi = x0 + to;
            }
        }
        if (!(lo <= hi) || hi < 0.5f || lo > right) continue;
        // ceil and floor of values already known to be >= 0, without the calls
        float l = lo - 0.5f;
        int ix0 = 0;
        if (l > 0.0f) {
            ix0 = (int)l;
            ix0 += (float)ix0 < l;
        }
        int ix1 = hi >= right ? g->w - 1 : (int)(hi - 0.5f);
        uint8_t* cells = g->cell + (size_t)row * g->w;
        for (int x = ix0; x <= ix1; x++) cells[x] |= bits;
    }
}

void gp_fill_grid_capsule(GpFillGrid* g, float x0, float y0, float x1, float y1, float r, uint8_t bits) {
    if (g && g->cell) capsule_rows(g, x0, y0, x1, y1, r, bits, 0, g->h);
}

// --- The boundary strokes ------------------------------------------------------------------------------------------------

// A projected point: grid px, radius (< 0: it does not project) and the end of the segment that leaves it (-1: none)
typedef struct FillPt {
    float x, y, r;
    int next;
} FillPt;

// A boundary stroke: its points (the block's, read only), where their projections go and the rows it may reach
typedef struct FillStroke {
    const GpPoint* src;
    int first, count;
    bool cyclic;
    float top, bottom;
} FillStroke;

typedef struct Boundary {
    const View3D* v;
    GpFillGrid* g;
    mat4 mvp;
    float radius_k; // object radius -> grid px, at depth 1 (perspective) or anywhere (ortho)
    bool ortho;
    FillStroke* list;
    int strokes, list_cap;
    FillPt* pts;
    int count;
    int rows; // per band
} Boundary;

static void boundary_project(const Boundary* b, vec3 co, float radius, FillPt* out) {
    vec4 c = mat4_mul_v4(b->mvp, (vec4){ co.x, co.y, co.z, 1.0f });
    out->x = out->y = 0.0f;
    out->r = -1.0f;
    if (!(c.w > 1e-5f)) return;
    float inv = 1.0f / c.w, scale = b->g->scale;
    float x = (c.x * inv * 0.5f + 0.5f) * b->v->w * scale, y = (c.y * inv * 0.5f + 0.5f) * b->v->h * scale;
    if (!(fabsf(x) < 1e7f && fabsf(y) < 1e7f)) return;
    float depth = b->ortho ? 1.0f : c.w > 0.01f ? c.w : 0.01f; // a perspective's clip w is the depth
    float r = radius * b->radius_k / depth, most = (float)(b->g->w + b->g->h);
    out->x = x, out->y = y;
    out->r = r > most ? most : r > 0.5f ? r : 0.5f;
}

// Whether an object-space box is out of the grid (false when a corner does not project: nothing is rejected by it)
static bool boundary_outside(const Boundary* b, vec3 lo, vec3 hi) {
    float r[4] = { FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX };
    for (int i = 0; i < 8; i++) {
        vec4 c = mat4_mul_v4(b->mvp, (vec4){ i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z, 1.0f });
        if (!(c.w > 1e-5f)) return false;
        float x = (c.x / c.w * 0.5f + 0.5f) * b->v->w * b->g->scale;
        float y = (c.y / c.w * 0.5f + 0.5f) * b->v->h * b->g->scale;
        r[0] = x < r[0] ? x : r[0], r[1] = y < r[1] ? y : r[1];
        r[2] = x > r[2] ? x : r[2], r[3] = y > r[3] ? y : r[3];
    }
    // two pixels of slack: the thinnest lines are widened to half a pixel
    return r[2] < -2.0f || r[0] > (float)b->g->w + 2.0f || r[3] < -2.0f || r[1] > (float)b->g->h + 2.0f;
}

static bool shows_stroke(const Scene* s, const Object* o, int mat) {
    if (o->slot_count <= 0) return true; // draws as a new material: a line
    mat = mat < 0 ? 0 : mat >= o->slot_count ? o->slot_count - 1 : mat;
    int m = o->mat_slots[mat];
    return m < 0 || m >= s->material_count || !s->materials[m].is_gpencil || s->materials[m].gp.show_stroke;
}

static bool layer_picked(int mode, int layer, int active) {
    switch (mode) {
    case GP_FILL_LAYERS_ACTIVE: return layer == active;
    case GP_FILL_LAYERS_ABOVE: return layer == active + 1;
    case GP_FILL_LAYERS_BELOW: return layer == active - 1;
    case GP_FILL_LAYERS_ALL_ABOVE: return layer > active;
    case GP_FILL_LAYERS_ALL_BELOW: return layer < active;
    default: return true;
    }
}

// The strokes of a drawing that may reach the grid, listed (the blocks' boxes are made here: one thread)
static bool boundary_drawing(Boundary* b, const Scene* s, const Object* o, const GpDrawing* d) {
    for (int j = 0; j < d->block_count; j++) {
        const GpBlock* bk = d->blocks[j];
        vec3 lo, hi;
        if (gp_block_bounds(bk, &lo, &hi) && boundary_outside(b, lo, hi)) continue;
        for (int k = 0; k < bk->stroke_count; k++) {
            const GpStroke* st = &bk->strokes[k];
            if (!shows_stroke(s, o, st->mat)) continue;
            if (gp_block_stroke_bounds(bk, k, &lo, &hi) && boundary_outside(b, lo, hi)) continue;
            if (b->strokes == b->list_cap) {
                int cap = b->list_cap ? b->list_cap * 2 : 256;
                FillStroke* p = realloc(b->list, sizeof *p * (size_t)cap);
                if (!p) return false;
                b->list = p, b->list_cap = cap;
            }
            b->list[b->strokes++] = (FillStroke){ bk->points + st->first, b->count, st->count, st->cyclic != 0, 0.0f, 0.0f };
            b->count += st->count;
        }
    }
    return true;
}

#define FILL_PROJECT_CHUNK 32 // strokes an item

static void boundary_project_chunk(void* arg, int chunk) {
    Boundary* b = arg;
    int end = (chunk + 1) * FILL_PROJECT_CHUNK < b->strokes ? (chunk + 1) * FILL_PROJECT_CHUNK : b->strokes;
    for (int k = chunk * FILL_PROJECT_CHUNK; k < end; k++) {
        FillStroke* st = &b->list[k];
        FillPt* out = b->pts + st->first;
        float top = FLT_MAX, bottom = -FLT_MAX;
        for (int i = 0; i < st->count; i++) {
            boundary_project(b, st->src[i].co, st->src[i].radius, &out[i]);
            out[i].next = i + 1 < st->count ? st->first + i + 1 : -1;
            if (out[i].r < 0.0f) continue;
            if (out[i].y - out[i].r < top) top = out[i].y - out[i].r;
            if (out[i].y + out[i].r > bottom) bottom = out[i].y + out[i].r;
        }
        if (st->count == 1) out[0].next = st->first; // a dot
        else if (st->cyclic && st->count > 2) out[st->count - 1].next = st->first;
        st->top = top - 1.0f, st->bottom = bottom + 1.0f;
    }
}

// One band of rows: the bands share no byte, so the grid is the same with any number of threads
static void boundary_band(void* arg, int band) {
    const Boundary* b = arg;
    int lo = band * b->rows, hi = lo + b->rows < b->g->h ? lo + b->rows : b->g->h;
    for (int k = 0; k < b->strokes; k++) {
        const FillStroke* st = &b->list[k];
        if (!(st->top < (float)hi && st->bottom >= (float)lo)) continue;
        for (int i = st->first; i < st->first + st->count; i++) {
            const FillPt* p = &b->pts[i];
            if (p->next < 0 || p->r < 0.0f) continue;
            const FillPt* q = &b->pts[p->next];
            if (q->r < 0.0f) continue;
            capsule_rows(b->g, p->x, p->y, q->x, q->y, 0.5f * (p->r + q->r), GP_FILL_LINE, lo, hi);
        }
    }
}

static bool boundary_ends(const Boundary* b, GpFillEnd** out, int* count);

// gp_fill_raster; *points (may be NULL): how many were projected
static int raster_scene(GpFillGrid* gr, Scene* s, int object, const View3D* v, int scene_frame, const GpFillSettings* fs,
                        GpFillEnd** ends, int* end_count, int* points) {
    if (points) *points = 0;
    if (ends) *ends = NULL;
    if (end_count) *end_count = 0;
    if (!gr || !gr->cell || object < 0 || object >= s->object_count) return 0;
    const Object* o = &s->objects[object];
    const GpData* g = object_gpencil_c(s, o);
    if (!g) return 0;
    Boundary b;
    memset(&b, 0, sizeof b);
    b.v = v, b.g = gr;
    mat4 m = object_matrix(o);
    b.mvp = mat4_mul(v->viewproj, m);
    float mean = 0.0f;
    for (int c = 0; c < 3; c++) mean += v3_len(v3(m.m[c * 4], m.m[c * 4 + 1], m.m[c * 4 + 2]));
    b.ortho = v->ortho || (v->camera_view && v->cam_ortho);
    float pixel = view3d_pixel_size(v, v3_add(v->eye, v->forward)); // world units a UI pixel at depth 1
    b.radius_k = pixel > 1e-12f ? mean / 3.0f / pixel * gr->scale : 0.0f;
    bool ok = true;
    for (int i = 0; i < g->layer_count && ok; i++) {
        const GpLayer* l = &g->layers[i];
        if (l->hide || !layer_picked(fs->layers, i, g->layer_active)) continue;
        int at = gp_layer_frame_at(l, scene_frame);
        if (at >= 0) ok = boundary_drawing(&b, s, o, l->frames[at].drawing);
    }
    if (ok && b.count) {
        b.pts = malloc(sizeof *b.pts * (size_t)b.count);
        ok = b.pts != NULL;
    }
    if (ok && b.count) {
        bool small = b.count < 4096; // not worth waking the pool
        int chunks = (b.strokes + FILL_PROJECT_CHUNK - 1) / FILL_PROJECT_CHUNK;
        if (!small) tl_parallel_for(chunks, boundary_project_chunk, &b);
        else
            for (int i = 0; i < chunks; i++) boundary_project_chunk(&b, i);
        int bands = small ? 1 : tl_pool_threads() * 4;
        if (bands > gr->h) bands = gr->h;
        b.rows = (gr->h + bands - 1) / bands;
        tl_parallel_for((gr->h + b.rows - 1) / b.rows, boundary_band, &b); // (one band: run here)
        if (ends && end_count) ok = boundary_ends(&b, ends, end_count);
    }
    free(b.list);
    free(b.pts);
    if (points) *points = b.count;
    return ok ? b.strokes : -1;
}

int gp_fill_raster(GpFillGrid* g, Scene* s, int object, const View3D* v, int scene_frame, const GpFillSettings* fs,
                   GpFillEnd** ends, int* end_count) {
    return raster_scene(g, s, object, v, scene_frame, fs, ends, end_count, NULL);
}

// --- Gap closure -----------------------------------------------------------------------------------------------------------

#define GP_FILL_END_REACH 2.0f // grid px: an end's direction comes from the first point at least this far from it

// The two ends of every open boundary stroke, in the order they were rasterized, start before end; false without memory
static bool boundary_ends(const Boundary* b, GpFillEnd** out, int* count) {
    GpFillEnd* e = NULL;
    int n = 0, cap = 0;
    for (int k = 0; k < b->strokes; k++) {
        const FillStroke* st = &b->list[k];
        if (st->count < 2 || (st->cyclic && st->count > 2)) continue;
        for (int side = 0; side < 2; side++) {
            int at = side ? st->first + st->count - 1 : st->first, step = side ? -1 : 1;
            const FillPt* p = &b->pts[at];
            if (p->r < 0.0f) continue;
            float dx = 0.0f, dy = 0.0f; // stays zero: shorter than the reach, nothing to extend along
            for (int i = 1; i < st->count; i++) {
                const FillPt* q = &b->pts[at + i * step];
                if (q->r < 0.0f) break;
                float x = p->x - q->x, y = p->y - q->y, d2 = x * x + y * y;
                if (d2 >= GP_FILL_END_REACH * GP_FILL_END_REACH) {
                    float inv = 1.0f / sqrtf(d2);
                    dx = x * inv, dy = y * inv;
                    break;
                }
            }
            if (n == cap) {
                int more = cap ? cap * 2 : 64;
                GpFillEnd* m = realloc(e, sizeof *m * (size_t)more);
                if (!m) {
                    free(e);
                    return false;
                }
                e = m, cap = more;
            }
            e[n++] = (GpFillEnd){ p->x, p->y, dx, dy, k, side != 0 };
        }
    }
    *out = e;
    *count = n;
    return true;
}

// The lines written, for the visual aids (grid px, x0 y0 x1 y1 each)
typedef struct GapSink {
    float* xy;
    int count, cap;
    bool failed;
} GapSink;

// A line one grid px wide from (x0, y0) to (x1, y1), walked cell by cell along its sides (4-connected: it cannot slip
// between two pixels of a wall that only touch at their corners). With collide it ends on the first stroke pixel met after
// leaving the pixels it began in (its own stroke's).
static void gap_line(GpFillGrid* g, float x0, float y0, float x1, float y1, bool collide, GapSink* sink) {
    int x = (int)floorf(x0), y = (int)floorf(y0), xe = (int)floorf(x1), ye = (int)floorf(y1);
    float dx = x1 - x0, dy = y1 - y0;
    int sx = xe > x ? 1 : -1, sy = ye > y ? 1 : -1;
    float tdx = dx != 0.0f ? 1.0f / fabsf(dx) : FLT_MAX, tdy = dy != 0.0f ? 1.0f / fabsf(dy) : FLT_MAX;
    float tx = dx != 0.0f ? (dx > 0.0f ? (float)x + 1.0f - x0 : x0 - (float)x) * tdx : FLT_MAX;
    float ty = dy != 0.0f ? (dy > 0.0f ? (float)y + 1.0f - y0 : y0 - (float)y) * tdy : FLT_MAX;
    float entered = 0.0f;
    bool left = false, stopped = false;
    for (int steps = abs(xe - x) + abs(ye - y);; steps--) {
        if ((unsigned)x < (unsigned)g->w && (unsigned)y < (unsigned)g->h) {
            uint8_t* cell = &g->cell[(size_t)y * g->w + x];
            bool line = (*cell & GP_FILL_LINE) != 0;
            *cell |= GP_FILL_GAP;
            if (!line) left = true;
            else if (collide && left) stopped = true;
        } else {
            left = true;
        }
        if (stopped || steps <= 0) break;
        if (y == ye || (x != xe && tx <= ty)) x += sx, entered = tx, tx += tdx;
        else y += sy, entered = ty, ty += tdy;
    }
    if (!sink || sink->failed) return;
    if (sink->count == sink->cap) {
        int cap = sink->cap ? sink->cap * 2 : 64;
        float* p = realloc(sink->xy, sizeof *p * 4 * (size_t)cap);
        if (!p) {
            sink->failed = true;
            return;
        }
        sink->xy = p, sink->cap = cap;
    }
    float t = stopped ? entered < 1.0f ? entered : 1.0f : 1.0f;
    float* o = sink->xy + 4 * sink->count++;
    o[0] = x0, o[1] = y0, o[2] = x0 + dx * t, o[3] = y0 + dy * t;
}

// RADIUS: the ends in a uniform grid of cells (about two ends each), searched in growing rings
typedef struct EndHash {
    float x0, y0, cell;
    int cols, rows;
    int* start; // cols * rows + 1: where each cell's ends begin in `ids`
    int* ids;   // the ends' indices, rising inside a cell
} EndHash;

static int end_cell(float v, float origin, float cell, int count) {
    float f = (v - origin) / cell;
    return f > 0.0f ? f < (float)(count - 1) ? (int)f : count - 1 : 0;
}

// The nearest other end within gap, the first of the order on a tie; -1: none
static int end_nearest(const EndHash* h, const GpFillEnd* e, int i, float gap) {
    int cx = end_cell(e[i].x, h->x0, h->cell, h->cols), cy = end_cell(e[i].y, h->y0, h->cell, h->rows);
    float best = gap * gap;
    int found = -1, most = h->cols > h->rows ? h->cols : h->rows;
    for (int ring = 0; ring <= most; ring++) {
        float reach = (float)(ring - 1) * h->cell; // the nearest a cell of this ring can be
        if (ring > 1 && reach * reach > best) break;
        for (int gy = cy - ring; gy <= cy + ring; gy++) {
            if (gy < 0 || gy >= h->rows) continue;
            bool edge = gy == cy - ring || gy == cy + ring;
            for (int gx = cx - ring; gx <= cx + ring; gx += edge || !ring ? 1 : 2 * ring) {
                if (gx < 0 || gx >= h->cols) continue;
                int c = gy * h->cols + gx;
                for (int k = h->start[c]; k < h->start[c + 1]; k++) {
                    int j = h->ids[k];
                    if (j == i) continue;
                    float x = e[j].x - e[i].x, y = e[j].y - e[i].y, d2 = x * x + y * y;
                    if (d2 < best || (d2 == best && (found < 0 || j < found))) best = d2, found = j;
                    if (d2 == 0.0f) break; // nothing nearer, and the rest of the cell comes later in the order
                }
            }
        }
    }
    return found;
}

static int gap_radius(GpFillGrid* g, const GpFillEnd* e, int n, float gap, GapSink* sink) {
    float x0 = e[0].x, y0 = e[0].y, x1 = x0, y1 = y0;
    for (int i = 1; i < n; i++) {
        x0 = e[i].x < x0 ? e[i].x : x0, x1 = e[i].x > x1 ? e[i].x : x1;
        y0 = e[i].y < y0 ? e[i].y : y0, y1 = e[i].y > y1 ? e[i].y : y1;
    }
    double w = (double)x1 - x0, hh = (double)y1 - y0;
    double cell = sqrt((w + 1.0) * (hh + 1.0) * 2.0 / n);
    if (!(cell > 1.0)) cell = 1.0;
    while ((floor(w / cell) + 1.0) * (floor(hh / cell) + 1.0) > 4.0 * n + 16.0) cell *= 1.5;
    EndHash h = { x0, y0, (float)cell, (int)(w / cell) + 1, (int)(hh / cell) + 1, NULL, NULL };
    int cells = h.cols * h.rows;
    h.start = calloc((size_t)cells + 1, sizeof *h.start);
    h.ids = malloc(sizeof *h.ids * (size_t)n);
    int* choice = malloc(sizeof *choice * (size_t)n);
    int lines = -1;
    if (h.start && h.ids && choice) {
        for (int i = 0; i < n; i++) // choice: each end's cell, for now
            choice[i] = end_cell(e[i].y, h.y0, h.cell, h.rows) * h.cols + end_cell(e[i].x, h.x0, h.cell, h.cols);
        for (int i = 0; i < n; i++) h.start[choice[i]]++;
        for (int c = 1; c <= cells; c++) h.start[c] += h.start[c - 1];
        for (int i = n - 1; i >= 0; i--) h.ids[--h.start[choice[i]]] = i;
        for (int i = 0; i < n; i++) choice[i] = end_nearest(&h, e, i, gap);
        lines = 0;
        for (int i = 0; i < n; i++) {
            int j = choice[i];
            if (j < 0 || (j < i && choice[j] == i)) continue; // the pair already went
            gap_line(g, e[i].x, e[i].y, e[j].x, e[j].y, false, sink);
            lines++;
        }
    }
    free(h.start);
    free(h.ids);
    free(choice);
    return lines;
}

static int close_gaps(GpFillGrid* g, const GpFillEnd* ends, int n, int mode, float gap, bool collide, GapSink* sink) {
    if (!g || !g->cell || !ends || n <= 0 || !(gap > 0.0f)) return 0;
    if (gap > (float)(g->w + g->h)) gap = (float)(g->w + g->h);
    if (mode == GP_FILL_RADIUS) return gap_radius(g, ends, n, gap, sink);
    int lines = 0;
    for (int i = 0; i < n; i++) {
        const GpFillEnd* e = &ends[i];
        if (e->dx == 0.0f && e->dy == 0.0f) continue;
        gap_line(g, e->x, e->y, e->x + e->dx * gap, e->y + e->dy * gap, collide, sink);
        lines++;
    }
    return lines;
}

int gp_fill_close_gaps(GpFillGrid* g, const GpFillEnd* ends, int n, int mode, float gap, bool collide) {
    return close_gaps(g, ends, n, mode, gap, collide, NULL);
}

// --- The area ------------------------------------------------------------------------------------------------------------

static bool scratch_reserve(GpFillGrid* g, int need) {
    if (need <= g->scratch_cap) return true;
    int cap = g->scratch_cap ? g->scratch_cap : 1024;
    while (cap < need) cap *= 2;
    int32_t* p = realloc(g->scratch, sizeof *p * (size_t)cap);
    if (!p) return false;
    g->scratch = p, g->scratch_cap = cap;
    return true;
}

// The area inside box (x0, y0, x1, y1: inclusive) grown (erode false) or shrunk by a square of side 2 d + 1, in two
// separable passes over the box grown by d: "is there a pixel of the kind sought within d" (shrinking seeks the outside,
// which also lies beyond the box and the grid). The new size in *pixels.
static bool area_morph(GpFillGrid* g, const int box[4], int d, bool erode, int* pixels) {
    int x0 = box[0] - d > 0 ? box[0] - d : 0, y0 = box[1] - d > 0 ? box[1] - d : 0;
    int x1 = box[2] + d < g->w - 1 ? box[2] + d : g->w - 1, y1 = box[3] + d < g->h - 1 ? box[3] + d : g->h - 1;
    int w = x1 - x0 + 1, h = y1 - y0 + 1;
    uint8_t* near = malloc((size_t)w * (size_t)h);
    int* last = malloc(sizeof *last * (size_t)w);
    if (!near || !last) {
        free(near);
        free(last);
        return false;
    }
    const int far = 1 << 28;
    for (int y = 0; y < h; y++) {
        const uint8_t* cells = g->cell + (size_t)(y0 + y) * g->w + x0;
        uint8_t* out = near + (size_t)y * w;
        int seen = erode ? -1 : -far;
        for (int x = 0; x < w; x++) {
            if (((cells[x] & GP_FILL_AREA) != 0) != erode) seen = x;
            out[x] = x - seen <= d;
        }
        seen = erode ? w : far;
        for (int x = w - 1; x >= 0; x--) {
            if (((cells[x] & GP_FILL_AREA) != 0) != erode) seen = x;
            out[x] |= seen - x <= d;
        }
    }
    for (int x = 0; x < w; x++) last[x] = erode ? -1 : -far;
    for (int y = 0; y < h; y++) {
        uint8_t* cells = g->cell + (size_t)(y0 + y) * g->w + x0;
        const uint8_t* in = near + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            if (in[x]) last[x] = y;
            bool on = (y - last[x] <= d) != erode;
            cells[x] = (uint8_t)((cells[x] & ~GP_FILL_AREA) | (on ? GP_FILL_AREA : 0));
        }
    }
    for (int x = 0; x < w; x++) last[x] = erode ? h : far;
    int n = 0;
    for (int y = h - 1; y >= 0; y--) {
        uint8_t* cells = g->cell + (size_t)(y0 + y) * g->w + x0;
        const uint8_t* in = near + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            if (in[x]) last[x] = y;
            if (last[x] - y <= d) {
                if (erode) cells[x] &= (uint8_t)~GP_FILL_AREA;
                else cells[x] |= GP_FILL_AREA;
            }
            n += (cells[x] & GP_FILL_AREA) != 0;
        }
    }
    free(near);
    free(last);
    *pixels = n;
    return true;
}

int gp_fill_flood(GpFillGrid* g, int x, int y, int dilate_px, int* pixels) {
    if (pixels) *pixels = 0;
    if (!g || !g->cell) return GP_FILLR_MEMORY;
    if (x < 0 || y < 0 || x >= g->w || y >= g->h) return GP_FILLR_OPEN;
    int w = g->w, top = 0, count = 0;
    if (g->cell[(size_t)y * w + x] & (GP_FILL_LINE | GP_FILL_GAP)) return GP_FILLR_ON_LINE;
    if (!scratch_reserve(g, 1)) return GP_FILLR_MEMORY;
    g->scratch[top++] = y * w + x;
    int box[4] = { x, y, x, y };
    while (top) { // one span at a time; a seed for each free run of the rows above and below it
        int at = g->scratch[--top], row = at / w;
        uint8_t* cells = g->cell + (size_t)row * w;
        int l = at % w, r = l;
        if (cells[l]) continue; // filled since it was pushed
        while (l > 0 && !cells[l - 1]) l--;
        while (r < w - 1 && !cells[r + 1]) r++;
        if (l == 0 || r == w - 1 || row == 0 || row == g->h - 1) return GP_FILLR_OPEN;
        memset(cells + l, GP_FILL_AREA, (size_t)(r - l + 1));
        count += r - l + 1;
        if (l < box[0]) box[0] = l;
        if (row < box[1]) box[1] = row;
        if (r > box[2]) box[2] = r;
        if (row > box[3]) box[3] = row;
        for (int side = -1; side <= 1; side += 2) {
            const uint8_t* other = cells + side * w;
            for (int i = l; i <= r; i++) {
                if (other[i] || (i > l && !other[i - 1])) continue;
                if (!scratch_reserve(g, top + 1)) return GP_FILLR_MEMORY;
                g->scratch[top++] = (row + side) * w + i;
            }
        }
    }
    int d = dilate_px < 0 ? -dilate_px : dilate_px;
    if (d > g->w + g->h) d = g->w + g->h;
    if (d && !area_morph(g, box, d, dilate_px < 0, &count)) return GP_FILLR_MEMORY;
    if (pixels) *pixels = count;
    return count < GP_FILL_MIN_PIXELS ? GP_FILLR_TOO_SMALL : GP_FILLR_OK;
}

// --- The outline ---------------------------------------------------------------------------------------------------------

// The 8 neighbors, counter-clockwise on screen (y down) from the east
static const int k_dx[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };
static const int k_dy[8] = { 0, -1, -1, -1, 0, 1, 1, 1 };

static bool in_area(const GpFillGrid* g, int x, int y) {
    return x >= 0 && y >= 0 && x < g->w && y < g->h && (g->cell[(size_t)y * g->w + x] & GP_FILL_AREA);
}

// Moore's next border pixel from (x, y), looking around from the free neighbor `back`; -1: a lone pixel
static int moore_next(const GpFillGrid* g, int x, int y, int back) {
    for (int i = 1; i <= 8; i++) {
        int d = (back + i) & 7;
        if (in_area(g, x + k_dx[d], y + k_dy[d])) return d;
    }
    return -1;
}

// The outer border from the area's first pixel in row-major order, as pixel indices (malloc'd); -1 without memory or area
static int trace_border(const GpFillGrid* g, int32_t** out) {
    *out = NULL;
    size_t total = (size_t)g->w * (size_t)g->h, start = 0;
    while (start < total && !(g->cell[start] & GP_FILL_AREA)) start++;
    if (start == total) return -1;
    int32_t* ring = NULL;
    int n = 0, cap = 0;
    int sx = (int)(start % g->w), sy = (int)(start / g->w), x = sx, y = sy;
    int back = 4, first = -1; // the pixel west of the first one is free
    for (size_t guard = 0; guard < 8 * total + 8; guard++) {
        int d = moore_next(g, x, y, back);
        if (x == sx && y == sy) {
            if (first < 0) first = d;
            else if (d == first) { // around once: the start came in again at the end
                n--;
                break;
            }
        }
        if (n == cap) {
            cap = cap ? cap * 2 : 256;
            int32_t* p = realloc(ring, sizeof *p * (size_t)(cap + 1));
            if (!p) {
                free(ring);
                return -1;
            }
            ring = p;
        }
        if (!n) ring[n++] = y * g->w + x;
        if (d < 0) break;
        x += k_dx[d], y += k_dy[d];
        if (n == cap) {
            cap *= 2;
            int32_t* p = realloc(ring, sizeof *p * (size_t)(cap + 1));
            if (!p) {
                free(ring);
                return -1;
            }
            ring = p;
        }
        ring[n++] = y * g->w + x;
        back = (d + ((d & 1) ? 5 : 6)) & 7; // the free neighbor looked at just before, seen from the new pixel
    }
    *out = ring;
    return n;
}

static bool outline_ring(const GpFillGrid* g, float tol, float** ring_xy, int* n, int* border) {
    *ring_xy = NULL;
    *n = 0;
    if (border) *border = 0;
    if (!g || !g->cell) return false;
    int32_t* at = NULL;
    int count = trace_border(g, &at);
    if (border) *border = count > 0 ? count : 0;
    if (count < 3) {
        free(at);
        return false;
    }
    GpInputSample* p = malloc(sizeof *p * (size_t)count);
    int* work = malloc((sizeof *work + 1) * (size_t)count); // the simplify's stack, then its marks
    float* xy = malloc(sizeof *xy * 2 * (size_t)count);
    bool ok = p && work && xy;
    if (ok) {
        for (int i = 0; i < count; i++)
            p[i] = (GpInputSample){ (float)(at[i] % g->w) + 0.5f, (float)(at[i] / g->w) + 0.5f, 1.0f, 0.0f };
        uint8_t* keep = (uint8_t*)(work + count);
        int kept = gp_simplify(p, count, tol, 0.0f, false, false, keep, work);
        if (kept < 3) memset(keep, 1, (size_t)count);
        int m = 0;
        for (int i = 0; i < count; i++)
            if (keep[i]) xy[2 * m] = p[i].x, xy[2 * m + 1] = p[i].y, m++;
        *ring_xy = xy;
        *n = m;
    } else {
        free(xy);
    }
    free(at);
    free(p);
    free(work);
    return ok;
}

bool gp_fill_outline(const GpFillGrid* g, float tol, float** ring_xy, int* n) { return outline_ring(g, tol, ring_xy, n, NULL); }

// --- The tool --------------------------------------------------------------------------------------------------------------

// The ring (grid px) as the new closed stroke: onto the drawing plane, into the shown or new keyframe
static int fill_commit(Scene* s, int object, const View3D* v, int scene_frame, const GpToolSettings* t,
                       const GpFillGrid* grid, const float* ring, int n, bool autokey, bool additive, int* stroke) {
    const Object* o = &s->objects[object];
    mat4 inv;
    if (!mat4_inverse(object_matrix(o), &inv)) return GP_FILLR_OFF_PLANE;
    GpPoint* pts = malloc(sizeof *pts * (size_t)n);
    if (!pts) return GP_FILLR_MEMORY;
    for (int i = 0; i < n; i++) {
        vec3 w;
        if (!gp_pointer_to_world(v, s, o, t, grid->ox + ring[2 * i] / grid->scale, grid->oy + ring[2 * i + 1] / grid->scale,
                                 &w)) {
            free(pts);
            return GP_FILLR_OFF_PLANE;
        }
        float radius = gp_radius_px_to_object(v, o, w, t->fill.thickness_px);
        pts[i] = (GpPoint){ mat4_mul_point(inv, w), radius > 1e-5f ? radius : 1e-5f, 1.0f };
    }
    GpData* g = object_gpencil(s, o);
    int at = gp_frame_for_drawing(g, scene_frame, autokey, additive, NULL);
    GpDrawing* d = at >= 0 ? gp_frame_drawing_mutable(&g->layers[g->layer_active].frames[at]) : NULL;
    int made = d ? gp_drawing_add_stroke(d, pts, n, o->active_slot, true) : -1;
    free(pts);
    if (made < 0) return GP_FILLR_MEMORY;
    if (stroke) *stroke = made;
    return GP_FILLR_OK;
}

int gp_fill_at(Scene* s, int object, const View3D* v, int scene_frame, float mx, float my, const GpToolSettings* t,
               bool autokey, bool additive, int* stroke, int* why, GpFillStats* st) {
    GpFillStats local;
    if (!st) st = &local;
    memset(st, 0, sizeof *st);
    if (stroke) *stroke = -1;
    if (why) *why = GP_OK;
    const GpData* g = object >= 0 && object < s->object_count ? object_gpencil_c(s, &s->objects[object]) : NULL;
    // the pencil's rule, before any work
    int refusal = !g || g->layer_active < 0 || g->layer_active >= g->layer_count ? GP_REFUSE_NO_LAYER
                  : g->layers[g->layer_active].lock                              ? GP_REFUSE_LOCKED
                  : g->layers[g->layer_active].hide                              ? GP_REFUSE_HIDDEN
                                                                                 : GP_OK;
    if (refusal != GP_OK) {
        if (why) *why = refusal;
        return GP_FILLR_REFUSED;
    }
    GpFillGrid grid;
    if (!t || !gp_fill_grid_init(&grid, v->x, v->y, v->w, v->h, t->fill.precision)) return GP_FILLR_MEMORY;
    st->grid_w = grid.w, st->grid_h = grid.h, st->scale = grid.scale;
    double t0 = tl_time_seconds();
    bool gaps = t->fill.gap_px > 0.0f;
    GpFillEnd* ends = NULL;
    int end_count = 0;
    st->strokes = raster_scene(&grid, s, object, v, scene_frame, &t->fill, gaps ? &ends : NULL, &end_count, &st->points);
    double t1 = tl_time_seconds();
    st->ms_raster = (t1 - t0) * 1000.0;
    if (gaps && st->strokes >= 0)
        st->gaps = gp_fill_close_gaps(&grid, ends, end_count, t->fill.gap_mode, t->fill.gap_px * grid.scale, t->fill.collide);
    free(ends);
    double tg = tl_time_seconds();
    st->ms_gaps = (tg - t1) * 1000.0;
    int result = GP_FILLR_MEMORY;
    if (st->strokes >= 0 && st->gaps >= 0) {
        float gx = (mx - grid.ox) * grid.scale, gy = (my - grid.oy) * grid.scale;
        // (the negated test also takes a NaN as outside)
        bool inside = gx >= 0.0f && gy >= 0.0f && gx < (float)grid.w && gy < (float)grid.h;
        result = gp_fill_flood(&grid, inside ? (int)gx : -1, inside ? (int)gy : -1, t->fill.dilate_px, &st->area_px);
    }
    double t2 = tl_time_seconds();
    st->ms_flood = (t2 - tg) * 1000.0;
    float* ring = NULL;
    int n = 0;
    if (result == GP_FILLR_OK && !outline_ring(&grid, 0.5f * (float)t->fill.simplify, &ring, &n, &st->ring_px))
        result = st->ring_px > 0 && st->ring_px < 3 ? GP_FILLR_TOO_SMALL : GP_FILLR_MEMORY;
    double t3 = tl_time_seconds();
    st->ms_outline = (t3 - t2) * 1000.0;
    if (result == GP_FILLR_OK) {
        result = fill_commit(s, object, v, scene_frame, t, &grid, ring, n, autokey, additive, stroke);
        if (result == GP_FILLR_OK) st->points_out = n;
        st->ms_commit = (tl_time_seconds() - t3) * 1000.0;
    }
    free(ring);
    gp_fill_grid_free(&grid);
    return result;
}

// --- The visual aids -------------------------------------------------------------------------------------------------------

int gp_fill_aids(Scene* s, int object, const View3D* v, int scene_frame, const GpFillSettings* fs, float** segs) {
    *segs = NULL;
    if (!(fs->gap_px > 0.0f)) return 0;
    GpFillGrid grid;
    if (!gp_fill_grid_init(&grid, v->x, v->y, v->w, v->h, fs->precision)) return -1;
    GpFillEnd* ends = NULL;
    int end_count = 0;
    GapSink sink = { NULL, 0, 0, false };
    bool ok = raster_scene(&grid, s, object, v, scene_frame, fs, &ends, &end_count, NULL) >= 0 &&
              close_gaps(&grid, ends, end_count, fs->gap_mode, fs->gap_px * grid.scale, fs->collide, &sink) >= 0 &&
              !sink.failed;
    free(ends);
    if (ok) {
        float inv = 1.0f / grid.scale;
        for (int i = 0; i < 4 * sink.count; i++) sink.xy[i] = (i & 1 ? grid.oy : grid.ox) + sink.xy[i] * inv;
        *segs = sink.xy;
    } else {
        free(sink.xy);
    }
    gp_fill_grid_free(&grid);
    return ok ? sink.count : -1;
}

static uint64_t key_add(uint64_t h, const void* data, size_t size) { // FNV-1a
    const uint8_t* p = data;
    for (size_t i = 0; i < size; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
#define KEY_ADD(x) h = key_add(h, &(x), sizeof(x))

uint64_t gp_fill_aids_key(Scene* s, int object, const View3D* v, int scene_frame, const GpFillSettings* fs) {
    uint64_t h = 14695981039346656037ull;
    if (object < 0 || object >= s->object_count) return h;
    const Object* o = &s->objects[object];
    const GpData* g = object_gpencil_c(s, o);
    if (!g) return h;
    KEY_ADD(object);
    KEY_ADD(v->x), KEY_ADD(v->y), KEY_ADD(v->w), KEY_ADD(v->h), KEY_ADD(v->viewproj), KEY_ADD(v->ortho);
    mat4 m = object_matrix(o);
    KEY_ADD(m);
    KEY_ADD(fs->precision), KEY_ADD(fs->gap_px), KEY_ADD(fs->gap_mode), KEY_ADD(fs->collide), KEY_ADD(fs->layers);
    for (int i = 0; i < o->slot_count; i++) {
        bool shown = shows_stroke(s, o, i);
        KEY_ADD(shown);
    }
    for (int i = 0; i < g->layer_count; i++) {
        const GpLayer* l = &g->layers[i];
        if (l->hide || !layer_picked(fs->layers, i, g->layer_active)) continue;
        int at = gp_layer_frame_at(l, scene_frame);
        if (at < 0) continue;
        const GpDrawing* d = l->frames[at].drawing;
        KEY_ADD(i), KEY_ADD(d->revision);
    }
    return h ? h : 1;
}

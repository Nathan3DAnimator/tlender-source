// Grass fields (grass.h): the roots, the per frame grids, the plan of a view and the scene side.
#include "grass.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "image.h"
#include "imagelib.h"
#include "mesh.h"
#include "modifier.h"
#include "modifier_types.h"
#include "physics.h"
#include "platform.h"
#include "scene.h"
#include "sim.h"

// The shared kernel on the CPU: its buffers through a context
typedef struct GkCtx {
    const float* params;
    const float* wind;
    const uint32_t* trample;
} GkCtx;
#define KG_ARG_GK const GkCtx* gk,
#define GK_PASS_GK gk,
#define GK_PARAM(i) (gk->params[i])
#define GK_WIND(i) (gk->wind[i])
#define GK_TRAMPLE(i) (gk->trample[i])
#include "grass_kernel.h"

_Static_assert(GRASS_PARAMS == GKP_SIZE, "GRASS_PARAMS");
_Static_assert(GRASS_TIERS == GK_TIERS, "GRASS_TIERS");

#define GRASS_MAX_ROOTS (GK_ROOT_MASK - 1024u) // the draw's instance index keeps the tier in the top bits
#define WIND_N 32

// --- Settings ---------------------------------------------------------------------------------------------------------

static void set3(float* d, float a, float b, float c) { d[0] = a, d[1] = b, d[2] = c; }

void grass_settings_defaults(GrassSettings* g) {
    memset(g, 0, sizeof *g);
    g->density = 800.0f;
    g->height = 0.28f;
    g->height_random = 0.5f;
    g->width = 0.006f;
    g->tip_width = 0.0f;
    g->bend = 0.3f;
    g->bend_random = 0.6f;
    set3(g->color_root, 0.03f, 0.09f, 0.015f);
    set3(g->color_tip, 0.16f, 0.32f, 0.05f);
    g->color_random = 0.3f;
    g->dry = 0.15f;
    set3(g->dry_color, 0.42f, 0.36f, 0.14f);
    g->patch_scale = 5.0f;
    g->clumping = 0.25f;
    g->wind_speed = 2.5f;
    g->wind_direction = 0.6f;
    g->wind_response = 1.0f;
    g->gust = 0.7f;
    g->gust_scale = 7.0f;
    g->sway = 0.35f;
    g->interact = GRASS_INTERACT_ALL;
    g->recover = 2.0f;
    g->push_margin = 0.08f;
    g->lod_distance = 20.0f;
    g->lod_falloff = 1.0f;
    g->max_distance = 400.0f;
    g->segments = 5;
    g->max_blades = 8.0f;
    g->render_budget = 10.0f;
    g->render_lod = 2.0f;
    g->roughness = 0.6f;
    g->translucency = 0.35f;
    g->shadows = true;
    g->show_viewport = true;
}

uint32_t grass_new_uid(void) {
    static uint32_t next = 0;
    if (!next) next = (uint32_t)(tl_time_seconds() * 1000.0) * 2654435761u | 1u;
    next = next * 1664525u + 1013904223u;
    return next ? next : 1u;
}

const char* grass_preset_name(int preset) {
    static const char* const n[GRASS_PRESET_COUNT] = { N_("Gramado"), N_("Campo"), N_("Grama alta"), N_("Grama seca") };
    return preset >= 0 && preset < GRASS_PRESET_COUNT ? n[preset] : "?";
}

void grass_preset(GrassSettings* g, int preset) {
    uint32_t uid = g->uid;
    grass_settings_defaults(g);
    g->uid = uid;
    switch (preset) {
    case GRASS_PRESET_LAWN:
        g->density = 1400.0f;
        g->height = 0.12f;
        g->height_random = 0.3f;
        g->width = 0.004f;
        g->bend = 0.2f;
        g->dry = 0.05f;
        g->color_random = 0.2f;
        g->clumping = 0.1f;
        set3(g->color_tip, 0.12f, 0.3f, 0.04f);
        break;
    case GRASS_PRESET_MEADOW: break; // the defaults
    case GRASS_PRESET_WILD:
        g->density = 600.0f;
        g->height = 0.65f;
        g->height_random = 0.6f;
        g->width = 0.008f;
        g->bend = 0.45f;
        g->bend_random = 0.8f;
        g->color_random = 0.4f;
        g->dry = 0.25f;
        g->clumping = 0.5f;
        g->sway = 0.5f;
        g->segments = 6;
        set3(g->color_tip, 0.2f, 0.34f, 0.06f);
        break;
    case GRASS_PRESET_DRY:
        g->density = 700.0f;
        g->height = 0.4f;
        g->height_random = 0.55f;
        g->bend = 0.4f;
        g->dry = 0.7f;
        g->color_random = 0.35f;
        set3(g->color_root, 0.08f, 0.07f, 0.02f);
        set3(g->color_tip, 0.36f, 0.3f, 0.1f);
        set3(g->dry_color, 0.55f, 0.45f, 0.2f);
        break;
    default: break;
    }
}

// --- Runtime registry (by scene and uid) ------------------------------------------------------------------------------

static GrassField** g_fields;
static int g_field_count, g_field_cap;

static void field_free(GrassField* f) {
    if (!f) return;
    free(f->roots);
    free(f->tiles);
    free(f->wind);
    free(f->trample);
    free(f->trample_f);
    if (f->world) {
        phys_world_free(f->world);
        free(f->world);
    }
    free(f);
}

static GrassField* field_get(const Scene* s, uint32_t uid, bool create) {
    for (int i = 0; i < g_field_count; i++)
        if (g_fields[i]->scene == s && g_fields[i]->uid == uid) return g_fields[i];
    if (!create) return NULL;
    if (g_field_count == g_field_cap) {
        int cap = g_field_cap ? g_field_cap * 2 : 8;
        GrassField** nf = realloc(g_fields, sizeof *nf * (size_t)cap);
        if (!nf) return NULL;
        g_fields = nf;
        g_field_cap = cap;
    }
    GrassField* f = calloc(1, sizeof *f);
    if (!f) return NULL;
    f->scene = s;
    f->uid = uid;
    f->object = -1;
    f->last_frame = INT32_MIN;
    g_fields[g_field_count++] = f;
    return f;
}

static void fields_drop(const Scene* s, bool only_unseen) {
    int k = 0;
    for (int i = 0; i < g_field_count; i++) {
        GrassField* f = g_fields[i];
        if (f->scene == s && (!only_unseen || !f->seen)) {
            field_free(f);
            continue;
        }
        g_fields[k++] = f;
    }
    g_field_count = k;
}

int grass_field_count(const Scene* s) {
    int n = 0;
    for (int i = 0; i < g_field_count; i++) n += g_fields[i]->scene == s;
    return n;
}

GrassField* grass_field_at(const Scene* s, int i) {
    for (int k = 0; k < g_field_count; k++)
        if (g_fields[k]->scene == s && i-- == 0) return g_fields[k];
    return NULL;
}

GrassField* grass_field_of_object(const Scene* s, int object) {
    for (int k = 0; k < g_field_count; k++)
        if (g_fields[k]->scene == s && g_fields[k]->object == object && g_fields[k]->seen) return g_fields[k];
    return NULL;
}

// --- Roots ------------------------------------------------------------------------------------------------------------

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const unsigned char* c = p;
    for (size_t i = 0; i < n; i++) h = (h ^ c[i]) * 1099511628211ull;
    return h;
}

static float hrand(uint32_t h, uint32_t k) { return (float)(gk_hash(h ^ (k * 0x9e3779b9u)) >> 8) * (1.0f / 16777216.0f); }

static uint32_t oct_pack(vec3 n) {
    float s = fabsf(n.x) + fabsf(n.y) + fabsf(n.z);
    if (s < 1e-12f) return 128u | (128u << 8);
    float a = n.x / s, b = n.y / s;
    if (n.z < 0.0f) {
        float ta = (1.0f - fabsf(b)) * (a >= 0.0f ? 1.0f : -1.0f), tb = (1.0f - fabsf(a)) * (b >= 0.0f ? 1.0f : -1.0f);
        a = ta, b = tb;
    }
    int qa = (int)lrintf(a * 127.0f) + 128, qb = (int)lrintf(b * 127.0f) + 128; // 128: exactly 0
    qa = qa < 1 ? 1 : (qa > 255 ? 255 : qa);
    qb = qb < 1 ? 1 : (qb > 255 ? 255 : qb);
    return (uint32_t)qa | ((uint32_t)qb << 8);
}

static float image_red(const TlImage* im, float u, float v) {
    if (!im || !im->texels || im->width <= 0 || im->height <= 0) return 1.0f;
    u -= floorf(u), v -= floorf(v);
    int x = (int)(u * im->width), y = (int)(v * im->height);
    if (x >= im->width) x = im->width - 1;
    if (y >= im->height) y = im->height - 1;
    return (float)(im->texels[(size_t)y * im->width + x] & 0xffu) / 255.0f;
}

typedef struct RootBuild {
    const Mesh* m;          // the evaluated mesh (positions)
    const Mesh* base;       // its own (UVs, groups), same topology, or NULL
    const float* vw;        // the group's weights per vertex, or NULL
    const TlImage* image;
    bool invert;
    const GrassSettings* g;
    uint32_t seed;
    uint32_t ntri;
    const uint64_t* cand_start; // per triangle, ntri + 1
    float* cand;            // 4 floats per candidate: x y z (object space) and the packed normal; w = -1: rejected
    float clump_max;        // 1 + clumping (the candidates' oversampling)
} RootBuild;

#define ROOT_CHUNK 4096

static void build_chunk(void* arg, int chunk) {
    RootBuild* b = arg;
    const Mesh* m = b->m;
    uint32_t t0 = (uint32_t)chunk * ROOT_CHUNK, t1 = t0 + ROOT_CHUNK < b->ntri ? t0 + ROOT_CHUNK : b->ntri;
    float inv_patch = b->g->patch_scale > 1e-3f ? 1.0f / b->g->patch_scale : 0.2f;
    for (uint32_t t = t0; t < t1; t++) {
        uint64_t c0 = b->cand_start[t], c1 = b->cand_start[t + 1];
        if (c0 == c1) continue;
        uint32_t r[3] = { m->rindices[t * 3], m->rindices[t * 3 + 1], m->rindices[t * 3 + 2] };
        vec3 p[3];
        for (int k = 0; k < 3; k++) p[k] = v3(m->rverts[r[k]].pos[0], m->rverts[r[k]].pos[1], m->rverts[r[k]].pos[2]);
        vec3 fn = v3_norm(v3_cross(v3_sub(p[1], p[0]), v3_sub(p[2], p[0])));
        if (fn.z < 0.0f) fn = v3_scale(fn, -1.0f); // grass grows on the side facing up
        uint32_t nw = oct_pack(fn);
        const Mesh* um = b->base && b->base->uv && b->base->loop_count == m->loop_count ? b->base : (m->uv ? m : NULL);
        bool loops_ok = m->rvert_count == m->loop_count;
        for (uint64_t c = c0; c < c1; c++) {
            uint32_t h = gk_hash((uint32_t)c * 0x632be5abu ^ b->seed);
            float u1 = hrand(h, 1), u2 = hrand(h, 2), acc = hrand(h, 3);
            if (u1 + u2 > 1.0f) u1 = 1.0f - u1, u2 = 1.0f - u2;
            float w0 = 1.0f - u1 - u2;
            vec3 q = v3_add(v3_add(v3_scale(p[0], w0), v3_scale(p[1], u1)), v3_scale(p[2], u2));
            float keep = 1.0f;
            if (b->g->clumping > 0.0f) {
                float n = gk_noise2(q.x * inv_patch * 2.0f, q.y * inv_patch * 2.0f, b->seed ^ 0x51ed27u);
                float k = ksmoothstep(0.2f, 0.8f, n);
                keep *= (1.0f - b->g->clumping) + b->g->clumping * 2.0f * k; // 0 .. 1 + clumping
            }
            if (b->vw && loops_ok) {
                const Mesh* wm = b->base ? b->base : m;
                float wv = b->vw[wm->loops[r[0]]] * w0 + b->vw[wm->loops[r[1]]] * u1 + b->vw[wm->loops[r[2]]] * u2;
                keep *= b->invert ? 1.0f - wv : wv;
            }
            if (b->image && um && loops_ok) {
                float uu = um->uv[r[0]][0] * w0 + um->uv[r[1]][0] * u1 + um->uv[r[2]][0] * u2;
                float vv = um->uv[r[0]][1] * w0 + um->uv[r[1]][1] * u1 + um->uv[r[2]][1] * u2;
                float iv = image_red(b->image, uu, vv);
                keep *= b->invert && !b->vw ? 1.0f - iv : iv;
            }
            float* d = b->cand + c * 4;
            d[0] = q.x, d[1] = q.y, d[2] = q.z;
            uint32_t w = acc * b->clump_max < keep ? nw : 0xffffffffu;
            memcpy(&d[3], &w, sizeof w);
        }
    }
}

typedef struct ShuffleCtx {
    float* roots;
    const GrassTile* tiles;
    uint32_t seed;
} ShuffleCtx;

static void shuffle_tile(void* arg, int t) {
    ShuffleCtx* c = arg;
    const GrassTile* tl = &c->tiles[t];
    float* r = c->roots + (size_t)tl->first * 4;
    uint32_t n = tl->count;
    uint32_t h = gk_hash((uint32_t)t * 0x2f0bd3a5u ^ c->seed);
    for (uint32_t i = n; i > 1; i--) { // Fisher-Yates
        h = gk_hash(h + i);
        uint32_t j = (uint32_t)(((uint64_t)h * i) >> 32);
        float tmp[4];
        memcpy(tmp, r + (size_t)(i - 1) * 4, sizeof tmp);
        memcpy(r + (size_t)(i - 1) * 4, r + (size_t)j * 4, sizeof tmp);
        memcpy(r + (size_t)j * 4, tmp, sizeof tmp);
    }
    for (uint32_t i = 0; i < n; i++) { // the rank in the top 16 bits
        uint32_t w;
        memcpy(&w, &r[(size_t)i * 4 + 3], sizeof w);
        uint32_t rank = (uint32_t)(((uint64_t)i * 65536u) / (n ? n : 1));
        w = (w & 0xffffu) | (rank << 16);
        memcpy(&r[(size_t)i * 4 + 3], &w, sizeof w);
    }
}

static uint64_t roots_key(const Scene* s, const Object* o, const Mesh* m, const GrassSettings* g) {
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &m, sizeof m);
    h = fnv(h, &m->revision, sizeof m->revision);
    h = fnv(h, &m->deform_serial, sizeof m->deform_serial);
    h = fnv(h, &m->uv_revision, sizeof m->uv_revision);
    h = fnv(h, &m->weight_revision, sizeof m->weight_revision);
    h = fnv(h, &m->rindex_count, sizeof m->rindex_count);
    if (o->mesh >= 0 && o->mesh < s->mesh_cap) {
        const Mesh* base = &s->meshes[o->mesh];
        h = fnv(h, &base->weight_revision, sizeof base->weight_revision);
        h = fnv(h, &base->uv_revision, sizeof base->uv_revision);
    }
    h = fnv(h, &g->seed, sizeof g->seed);
    h = fnv(h, &g->density, sizeof g->density);
    h = fnv(h, &g->clumping, sizeof g->clumping);
    h = fnv(h, &g->patch_scale, sizeof g->patch_scale);
    h = fnv(h, g->vgroup, strlen(g->vgroup));
    h = fnv(h, g->image, strlen(g->image));
    h = fnv(h, &g->invert_mask, sizeof g->invert_mask);
    if (g->image[0]) {
        int ii = imagelib_find_name(s, g->image);
        const TlImage* im = ii >= 0 ? image_cache_get(s->images[ii].path) : NULL;
        int rev = im ? im->revision : -1;
        h = fnv(h, &rev, sizeof rev);
    }
    return h;
}

static void build_roots(const Scene* s, GrassField* f, const Object* o, const Mesh* m, const GrassSettings* g) {
    double t0 = tl_time_seconds();
    free(f->roots);
    free(f->tiles);
    f->roots = NULL;
    f->tiles = NULL;
    f->root_count = 0;
    f->tile_count = 0;
    f->roots_rev++;
    uint32_t ntri = m->rindex_count / 3;
    if (!ntri || !m->rverts) return;
    // expected candidates per triangle (the density, oversampled by the clumps); capped
    double* area = malloc(sizeof *area * ntri);
    uint64_t* start = malloc(sizeof *start * ((size_t)ntri + 1));
    if (!area || !start) {
        free(area), free(start);
        return;
    }
    double total = 0.0;
    for (uint32_t t = 0; t < ntri; t++) {
        const float* a = m->rverts[m->rindices[t * 3]].pos;
        const float* b = m->rverts[m->rindices[t * 3 + 1]].pos;
        const float* c = m->rverts[m->rindices[t * 3 + 2]].pos;
        vec3 e1 = v3(b[0] - a[0], b[1] - a[1], b[2] - a[2]), e2 = v3(c[0] - a[0], c[1] - a[1], c[2] - a[2]);
        area[t] = 0.5 * v3_len(v3_cross(e1, e2));
        total += area[t];
    }
    float clump_max = 1.0f + (g->clumping > 0.0f ? g->clumping : 0.0f);
    double density = g->density > 0.0f ? g->density : 0.0f;
    if (total * density * clump_max > (double)GRASS_MAX_ROOTS) density = (double)GRASS_MAX_ROOTS / (total * clump_max);
    uint32_t seed = gk_hash((uint32_t)g->seed * 0x9e37u + 0x1234567u);
    uint64_t n = 0;
    for (uint32_t t = 0; t < ntri; t++) {
        start[t] = n;
        double e = area[t] * density * clump_max;
        uint64_t k = (uint64_t)e;
        if (hrand(gk_hash(t ^ seed), 7) < (float)(e - (double)k)) k++;
        n += k;
    }
    start[ntri] = n;
    free(area);
    float* cand = n ? malloc(sizeof(float) * 4 * (size_t)n) : NULL;
    if (!cand) {
        free(start);
        return;
    }
    RootBuild b = { m, NULL, NULL, NULL, g->invert_mask, g, seed, ntri, start, cand, clump_max };
    if (o->mesh >= 0 && o->mesh < s->mesh_cap && s->meshes[o->mesh].vert_count == m->vert_count && s->meshes[o->mesh].loop_count == m->loop_count)
        b.base = &s->meshes[o->mesh];
    if (g->vgroup[0]) {
        const Mesh* wm = b.base ? b.base : m;
        int vg = mesh_vgroup_find(wm, g->vgroup);
        if (vg >= 0) b.vw = wm->vgroups[vg].w;
    }
    if (g->image[0]) {
        int ii = imagelib_find_name(s, g->image);
        if (ii >= 0) b.image = image_cache_get(s->images[ii].path);
    }
    tl_parallel_for((int)((ntri + ROOT_CHUNK - 1) / ROOT_CHUNK), build_chunk, &b);
    free(start);
    // the tiles: square, over the mesh's XY bounds
    vec3 lo = m->bmin, hi = m->bmax;
    float ext = fmaxf(hi.x - lo.x, hi.y - lo.y);
    float ts = fmaxf(0.5f, ext / 64.0f);
    int tx = (int)ceilf((hi.x - lo.x) / ts), ty = (int)ceilf((hi.y - lo.y) / ts);
    tx = tx < 1 ? 1 : tx;
    ty = ty < 1 ? 1 : ty;
    int nt = tx * ty;
    GrassTile* tiles = calloc((size_t)nt, sizeof *tiles);
    uint32_t* tile_of = malloc(sizeof *tile_of * (size_t)n);
    if (!tiles || !tile_of) {
        free(tiles), free(tile_of), free(cand);
        return;
    }
    uint64_t kept = 0;
    for (uint64_t c = 0; c < n; c++) {
        uint32_t w;
        memcpy(&w, &cand[c * 4 + 3], sizeof w);
        if (w == 0xffffffffu) {
            tile_of[c] = UINT32_MAX;
            continue;
        }
        int ix = (int)((cand[c * 4] - lo.x) / ts), iy = (int)((cand[c * 4 + 1] - lo.y) / ts);
        ix = ix < 0 ? 0 : (ix >= tx ? tx - 1 : ix);
        iy = iy < 0 ? 0 : (iy >= ty ? ty - 1 : iy);
        tile_of[c] = (uint32_t)(iy * tx + ix);
        tiles[tile_of[c]].count++;
        kept++;
    }
    float* roots = kept ? malloc(sizeof(float) * 4 * (size_t)kept) : NULL;
    if (kept && !roots) {
        free(tiles), free(tile_of), free(cand);
        return;
    }
    uint32_t at = 0;
    for (int t = 0; t < nt; t++) {
        tiles[t].first = at;
        at += tiles[t].count;
        tiles[t].count = 0;
        tiles[t].lo = v3(FLT_MAX, FLT_MAX, FLT_MAX);
        tiles[t].hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    }
    for (uint64_t c = 0; c < n; c++) {
        if (tile_of[c] == UINT32_MAX) continue;
        GrassTile* tl = &tiles[tile_of[c]];
        memcpy(roots + (size_t)(tl->first + tl->count) * 4, cand + c * 4, sizeof(float) * 4);
        vec3 q = v3(cand[c * 4], cand[c * 4 + 1], cand[c * 4 + 2]);
        tl->lo = v3_min(tl->lo, q);
        tl->hi = v3_max(tl->hi, q);
        tl->count++;
    }
    free(tile_of);
    free(cand);
    ShuffleCtx sc = { roots, tiles, seed };
    tl_parallel_for(nt, shuffle_tile, &sc);
    f->roots = roots;
    f->root_count = (uint32_t)kept;
    f->tiles = tiles;
    f->tile_count = nt;
    f->tiles_x = tx;
    f->tiles_y = ty;
    f->tile_size = ts;
    f->lo = lo;
    f->hi = hi;
    f->ms_roots = (tl_time_seconds() - t0) * 1e3;
}

// --- Per frame: parameters, wind, trample -----------------------------------------------------------------------------

static void fill_params(GrassField* f, const Scene* s, const GrassSettings* g, mat4 Winv) {
    float* p = f->params;
    memset(p, 0, sizeof f->params);
    p[GKP_HEIGHT] = fmaxf(g->height, 0.001f);
    p[GKP_HEIGHT_RANDOM] = ksaturate(g->height_random);
    p[GKP_WIDTH] = fmaxf(g->width, 0.0f);
    p[GKP_TIP_WIDTH] = ksaturate(g->tip_width);
    p[GKP_BEND] = g->bend;
    p[GKP_BEND_RANDOM] = ksaturate(g->bend_random);
    memcpy(p + GKP_COLOR_ROOT, g->color_root, sizeof(float) * 3);
    memcpy(p + GKP_COLOR_TIP, g->color_tip, sizeof(float) * 3);
    p[GKP_COLOR_RANDOM] = ksaturate(g->color_random);
    p[GKP_DRY] = ksaturate(g->dry);
    memcpy(p + GKP_DRY_COLOR, g->dry_color, sizeof(float) * 3);
    p[GKP_INV_PATCH] = g->patch_scale > 1e-3f ? 1.0f / g->patch_scale : 0.2f;
    p[GKP_CLUMPING] = ksaturate(g->clumping);
    p[GKP_SEED] = (float)(gk_hash((uint32_t)g->seed + 77u) & 0xffffffu);
    float fps = s->fps > 0.0f ? s->fps : 24.0f;
    p[GKP_TIME] = (float)s->frame_current / fps;
    // the own breeze in object space (the object's rotation and scale)
    vec3 wv = v3(cosf(g->wind_direction) * g->wind_speed, sinf(g->wind_direction) * g->wind_speed, 0.0f);
    vec3 wo = mat4_mul_dir(Winv, wv);
    float wl = v3_len(v3(wo.x, wo.y, 0.0f));
    if (wl > 1e-9f) wo = v3_scale(v3(wo.x, wo.y, 0.0f), g->wind_speed / wl);
    p[GKP_WIND] = wo.x, p[GKP_WIND + 1] = wo.y;
    p[GKP_RESPONSE] = g->wind_response;
    p[GKP_GUST] = fmaxf(g->gust, 0.0f);
    p[GKP_INV_GUST] = g->gust_scale > 1e-3f ? 1.0f / g->gust_scale : 0.15f;
    p[GKP_SWAY] = fmaxf(g->sway, 0.0f);
    p[GKP_LOD_DIST] = fmaxf(g->lod_distance, 0.1f);
    p[GKP_LOD_FALLOFF] = fmaxf(g->lod_falloff, 0.0f);
    p[GKP_MAX_DIST] = fmaxf(g->max_distance, 0.0f);
    for (int t = 0; t < GK_TIERS; t++) p[GKP_SEGS + t] = (float)grass_segments(f, t);
    p[GKP_ROUGHNESS] = g->roughness;
    p[GKP_TRANSLUCENCY] = g->translucency;
    p[GKP_GUST_SPEED] = fmaxf(g->wind_speed, 1.0f) * 1.2f;
    p[GKP_W_ORIGIN] = f->lo.x, p[GKP_W_ORIGIN + 1] = f->lo.y;
    p[GKP_W_INV_CELL] = 0.0f;
    if (f->wind) {
        float cell = fmaxf(f->hi.x - f->lo.x, f->hi.y - f->lo.y) / (float)WIND_N;
        p[GKP_W_INV_CELL] = cell > 1e-6f ? 1.0f / cell : 0.0f;
        p[GKP_W_NX] = (float)f->wind_nx, p[GKP_W_NY] = (float)f->wind_ny;
    }
    p[GKP_HAS_TRAMPLE] = f->trample_active ? 1.0f : 0.0f;
    p[GKP_T_ORIGIN] = f->trample_origin[0], p[GKP_T_ORIGIN + 1] = f->trample_origin[1];
    p[GKP_T_INV_CELL] = f->trample_cell > 1e-6f ? 1.0f / f->trample_cell : 0.0f;
    p[GKP_T_NX] = (float)f->trample_nx, p[GKP_T_NY] = (float)f->trample_ny;
}

static void update_wind(GrassField* f, Scene* s, const GrassSettings* g, mat4 W, mat4 Winv) {
    bool any = false;
    for (int i = 0; i < s->object_count && !any; i++) any = s->objects[i].field.type != 0 && s->objects[i].visible;
    if (!any || g->wind_response == 0.0f) {
        if (f->wind) {
            free(f->wind);
            f->wind = NULL;
            f->wind_nx = f->wind_ny = 0;
            f->wind_rev++;
        }
        return;
    }
    if (!f->world) f->world = calloc(1, sizeof *f->world);
    if (!f->world || !phys_world_build(f->world, s, (float)s->frame_current, PHYS_WORLD_FIELDS) || f->world->fields <= 0) {
        if (f->wind) {
            free(f->wind);
            f->wind = NULL;
            f->wind_nx = f->wind_ny = 0;
            f->wind_rev++;
        }
        return;
    }
    if (!f->wind) f->wind = calloc(WIND_N * WIND_N * 4, sizeof(float));
    if (!f->wind) return;
    f->wind_nx = f->wind_ny = WIND_N;
    PhysWeights wt;
    phys_weights_defaults(&wt);
    wt.gravity = 0.0f;
    float cell = fmaxf(f->hi.x - f->lo.x, f->hi.y - f->lo.y) / (float)WIND_N;
    float z = 0.5f * (f->lo.z + f->hi.z) + 0.5f * g->height;
    float old[WIND_N * WIND_N * 4];
    memcpy(old, f->wind, sizeof old);
    for (int y = 0; y < WIND_N; y++)
        for (int x = 0; x < WIND_N; x++) {
            vec3 po = v3(f->lo.x + (x + 0.5f) * cell, f->lo.y + (y + 0.5f) * cell, z);
            vec3 force = phys_world_force(f->world, &wt, mat4_mul_point(W, po), v3(0, 0, 0), 0.0f, 0.0f, y * WIND_N + x,
                                          s->frame_current);
            vec3 fo = mat4_mul_dir(Winv, force);
            float* c = f->wind + (y * WIND_N + x) * 4;
            c[0] = fo.x, c[1] = fo.y, c[2] = c[3] = 0.0f;
        }
    if (memcmp(old, f->wind, sizeof old) != 0) f->wind_rev++;
}

static bool interacts(const Scene* s, const Object* o, int self, int mode) {
    if (!o->visible || (int)(o - s->objects) == self || !object_has_mesh(o)) return false;
    if (mode == GRASS_INTERACT_COLLIDERS) return o->collision.use || o->rigid.type != RB_NONE;
    return true;
}

static void update_trample(GrassField* f, Scene* s, const GrassSettings* g, int self, mat4 W, mat4 Winv) {
    if (g->interact == GRASS_INTERACT_NONE || !f->root_count) {
        if (f->trample_active) {
            f->trample_active = false;
            f->trample_rev++;
        }
        return;
    }
    float ext = fmaxf(f->hi.x - f->lo.x, f->hi.y - f->lo.y);
    float cell = fmaxf(0.12f, ext / 256.0f);
    int nx = (int)ceilf((f->hi.x - f->lo.x) / cell) + 1, ny = (int)ceilf((f->hi.y - f->lo.y) / cell) + 1;
    nx = nx > 512 ? 512 : nx;
    ny = ny > 512 ? 512 : ny;
    if (nx != f->trample_nx || ny != f->trample_ny || !f->trample_f) {
        free(f->trample);
        free(f->trample_f);
        f->trample = calloc((size_t)nx * ny, sizeof *f->trample);
        f->trample_f = calloc((size_t)nx * ny * 3, sizeof *f->trample_f);
        f->trample_nx = nx;
        f->trample_ny = ny;
        f->trample_active = false;
        if (!f->trample || !f->trample_f) {
            f->trample_nx = f->trample_ny = 0;
            return;
        }
    }
    f->trample_origin[0] = f->lo.x, f->trample_origin[1] = f->lo.y;
    f->trample_cell = cell;
    size_t ncell = (size_t)nx * ny;
    float fps = s->fps > 0.0f ? s->fps : 24.0f;
    int df = s->frame_current - f->last_frame;
    bool any_before = f->trample_active;
    if (df < 0 || df > 3) { // a jump: start over from the objects as they are
        memset(f->trample_f, 0, sizeof(float) * 3 * ncell);
    } else if (df > 0 && any_before) { // stand back up
        float k = expf(-(float)df / fps / fmaxf(g->recover, 0.05f) * 3.0f);
        for (size_t i = 0; i < ncell * 3; i++) f->trample_f[i] *= k;
    }
    bool touched = false;
    float top = f->hi.z + g->height * 1.2f;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!interacts(s, o, self, g->interact)) continue;
        vec3 wlo, whi;
        object_world_bounds(s, o, &wlo, &whi);
        // into the field's space (the box of the eight corners)
        vec3 lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
        for (int k = 0; k < 8; k++) {
            vec3 c = v3(k & 1 ? whi.x : wlo.x, k & 2 ? whi.y : wlo.y, k & 4 ? whi.z : wlo.z);
            vec3 q = mat4_mul_point(Winv, c);
            lo = v3_min(lo, q);
            hi = v3_max(hi, q);
        }
        if (lo.z > top || hi.z < f->lo.z - 0.5f) continue; // above the grass or under the ground
        // a ground of its own (as large as a good part of the field, or another grass field): not something that passes
        if ((hi.x - lo.x) * (hi.y - lo.y) > 0.25f * (f->hi.x - f->lo.x) * (f->hi.y - f->lo.y)) continue;
        if (mods_find(s, i, MOD_GRASS) >= 0) continue;
        float m = g->push_margin;
        float cx = 0.5f * (lo.x + hi.x), cy = 0.5f * (lo.y + hi.y);
        float rx = 0.5f * (hi.x - lo.x) + m, ry = 0.5f * (hi.y - lo.y) + m;
        if (rx < 1e-4f || ry < 1e-4f) continue;
        // how deep into the grass: full when its bottom is at the ground, none above the tips
        float depth = ksaturate((top - lo.z) / fmaxf(g->height * 1.2f, 1e-3f));
        int x0 = (int)floorf((cx - rx * 1.5f - f->lo.x) / cell), x1 = (int)ceilf((cx + rx * 1.5f - f->lo.x) / cell);
        int y0 = (int)floorf((cy - ry * 1.5f - f->lo.y) / cell), y1 = (int)ceilf((cy + ry * 1.5f - f->lo.y) / cell);
        x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0;
        x1 = x1 >= nx ? nx - 1 : x1, y1 = y1 >= ny ? ny - 1 : y1;
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++) {
                float px = f->lo.x + (x + 0.5f) * cell, py = f->lo.y + (y + 0.5f) * cell;
                float dx = (px - cx) / rx, dy = (py - cy) / ry;
                float r = sqrtf(dx * dx + dy * dy);
                if (r >= 1.5f) continue;
                float* st = f->trample_f + ((size_t)y * nx + x) * 3;
                float flat = r < 1.0f ? depth * (1.0f - r * r * 0.6f) : 0.0f;
                float push = depth * (r < 1.0f ? 0.6f : 1.2f * (1.5f - r)) ; // outward, strongest at the rim
                float dl = sqrtf((px - cx) * (px - cx) + (py - cy) * (py - cy));
                float ux = dl > 1e-5f ? (px - cx) / dl : 0.0f, uy = dl > 1e-5f ? (py - cy) / dl : 0.0f;
                if (flat > st[2]) st[2] = flat;
                float ox = ux * push, oy = uy * push;
                if (ox * ox + oy * oy > st[0] * st[0] + st[1] * st[1]) st[0] = ox, st[1] = oy;
                touched = true;
            }
    }
    bool active = touched;
    if (!active && any_before)
        for (size_t i = 0; i < ncell && !active; i++) active = fabsf(f->trample_f[i * 3 + 2]) > 0.02f || fabsf(f->trample_f[i * 3]) > 0.02f;
    if (!active && !any_before) return; // nothing then, nothing now
    bool changed = false;
    for (size_t i = 0; i < ncell; i++) {
        float* st = f->trample_f + i * 3;
        int qx = (int)lrintf(fmaxf(-1.0f, fminf(1.0f, st[0])) * 127.0f), qy = (int)lrintf(fmaxf(-1.0f, fminf(1.0f, st[1])) * 127.0f);
        int qf = (int)lrintf(ksaturate(st[2]) * 255.0f);
        uint32_t w = (uint32_t)(qx & 255) | ((uint32_t)(qy & 255) << 8) | ((uint32_t)qf << 16);
        if (w != f->trample[i]) f->trample[i] = w, changed = true;
    }
    if (changed || active != f->trample_active) f->trample_rev++;
    f->trample_active = active;
}

static void field_update(Scene* s, int object, Modifier* md) {
    GrassSettings* g = &md->grass;
    if (!g->uid) g->uid = grass_new_uid();
    GrassField* f = field_get(s, g->uid, true);
    if (!f) return;
    double t0 = tl_time_seconds();
    f->seen = true;
    f->object = object;
    f->set = *g;
    const Object* o = &s->objects[object];
    const Mesh* m = object_eval_mesh(s, o);
    if (!m) return;
    uint64_t key = roots_key(s, o, m, g);
    if (key != f->roots_key || !f->roots) {
        f->roots_key = key;
        build_roots(s, f, o, m, g);
    }
    mat4 W = object_matrix(o), Winv;
    if (!mat4_inverse(W, &Winv)) Winv = mat4_identity();
    update_wind(f, s, g, W, Winv);
    update_trample(f, s, g, object, W, Winv);
    f->last_frame = s->frame_current;
    fill_params(f, s, g, Winv);
    f->ms_frame = (tl_time_seconds() - t0) * 1e3;
}

void grass_evaluate(Scene* s) {
    // a duplicated object carries its original's uid: the copy gets one of its own (its own runtime)
    for (int i = 0; i < s->mods.count; i++) {
        Modifier* md = &s->mods.items[i];
        if (md->type != MOD_GRASS) continue;
        bool taken = md->grass.uid == 0;
        for (int k = 0; k < i && !taken; k++)
            taken = s->mods.items[k].type == MOD_GRASS && s->mods.items[k].grass.uid == md->grass.uid;
        if (taken) md->grass.uid = grass_new_uid();
    }
    for (int i = 0; i < g_field_count; i++)
        if (g_fields[i]->scene == s) g_fields[i]->seen = false;
    for (int i = 0; i < s->mods.count; i++) {
        Modifier* md = &s->mods.items[i];
        if (md->type != MOD_GRASS || md->object < 0 || md->object >= s->object_count) continue;
        if (!(md->flags & (MODF_VIEWPORT | MODF_RENDER))) continue;
        if (s->objects[md->object].type != OBJ_MESH) continue;
        field_update(s, md->object, md);
    }
    fields_drop(s, true);
}

// --- SimType ----------------------------------------------------------------------------------------------------------

static int sim_count(const Scene* s) { return grass_field_count(s); }
static void sim_instance(const Scene* s, int i, char* name, int cap, int* object) {
    GrassField* f = grass_field_at(s, i);
    *object = f ? f->object : -1;
    snprintf(name, (size_t)cap, "%s", f && f->object >= 0 && f->object < s->object_count ? s->objects[f->object].name : "?");
}
static void sim_reset(Scene* s, int i) {
    for (int k = 0; k < g_field_count; k++)
        if (g_fields[k]->scene == s && (i < 0 || grass_field_at(s, i) == g_fields[k])) {
            g_fields[k]->trample_active = false;
            if (g_fields[k]->trample_f)
                memset(g_fields[k]->trample_f, 0, sizeof(float) * 3 * (size_t)g_fields[k]->trample_nx * g_fields[k]->trample_ny);
            g_fields[k]->trample_rev++;
        }
}
static void sim_stats(const Scene* s, int i, SimStats* out) {
    memset(out, 0, sizeof *out);
    GrassField* f = grass_field_at(s, i);
    if (!f) return;
    out->ms_step = f->ms_frame;
    out->memory = (size_t)f->root_count * 16 + (size_t)f->tile_count * sizeof(GrassTile);
    out->elements = (int)f->root_count;
    snprintf(out->info, sizeof out->info, TR("%.2f milhões de lâminas"), f->root_count / 1e6);
}
static void grass_reg_scene_freed(Scene* s) { fields_drop(s, false); }

void grass_sim_register(void) {
    static const SimType t = { "GRASS", N_("Grama"), 0, SIM_STAGE_FIELDS, 95, sim_count, sim_instance, grass_evaluate, NULL,
                               sim_reset, NULL, NULL, NULL, sim_stats, grass_reg_scene_freed };
    sim_type_register(&t);
}

// --- Views and plans ----------------------------------------------------------------------------------------------------

void grass_view_from_viewproj(GrassView* v, mat4 m, vec3 eye) {
    memset(v, 0, sizeof *v);
    v->eye = eye;
    v->lod_mult = 1.0f;
    // rows of the (column major) matrix
    float r[4][4];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) r[i][j] = m.m[j * 4 + i];
    const int sgn[6][2] = { { 0, 1 }, { 0, -1 }, { 1, 1 }, { 1, -1 }, { 2, 0 }, { 2, -1 } }; // left right bottom top near far
    for (int p = 0; p < 6; p++) {
        int a = sgn[p][0];
        for (int j = 0; j < 4; j++)
            v->planes[p][j] = a == 2 && sgn[p][1] == 0 ? r[2][j] : r[3][j] + (float)sgn[p][1] * r[a][j];
        float l = sqrtf(v->planes[p][0] * v->planes[p][0] + v->planes[p][1] * v->planes[p][1] + v->planes[p][2] * v->planes[p][2]);
        if (l > 1e-12f)
            for (int j = 0; j < 4; j++) v->planes[p][j] /= l;
    }
    v->nplanes = 5; // the far plane: the LOD's max distance cuts instead
}

int grass_segments(const GrassField* f, int tier) {
    int s = f->set.segments > 0 ? f->set.segments : 1;
    s = s > 16 ? 16 : s;
    int t[GK_TIERS] = { s, s > 3 ? (s * 3 + 4) / 5 : s, s > 2 ? 2 : s, 1 };
    return t[tier < 0 ? 0 : (tier >= GK_TIERS ? GK_TIERS - 1 : tier)];
}

int grass_blade_tris(const GrassField* f, int segs) { return f->set.tip_width > 0.0f ? 2 * segs : 2 * segs - 1; }

float grass_keep(const GrassField* f, float d, float lod_mult) {
    float pp[GKP_SIZE];
    memcpy(pp, f->params, sizeof pp);
    pp[GKP_LOD_DIST] *= lod_mult > 0.0f ? lod_mult : 1.0f;
    pp[GKP_MAX_DIST] *= lod_mult > 1.0f ? lod_mult : 1.0f;
    GkCtx c = { pp, NULL, NULL };
    const GkCtx* gk = &c;
    return gk_lod_keep(gk, d);
}

static float box_dist(vec3 lo, vec3 hi, vec3 p) {
    float dx = fmaxf(fmaxf(lo.x - p.x, p.x - hi.x), 0.0f), dy = fmaxf(fmaxf(lo.y - p.y, p.y - hi.y), 0.0f);
    float dz = fmaxf(fmaxf(lo.z - p.z, p.z - hi.z), 0.0f);
    return sqrtf(dx * dx + dy * dy + dz * dz);
}

int grass_plan(const GrassField* f, mat4 model, const GrassView* v, GrassDraw* out, int cap, float* scale, double* blades,
               double* tris) {
    *scale = 1.0f;
    if (blades) *blades = 0.0;
    if (tris) *tris = 0.0;
    if (!f->tiles || !f->root_count || cap <= 0) return 0;
    float grow = f->set.height * (1.0f + fabsf(f->set.bend) + 1.5f) + 0.05f; // the blades around the roots
    float lod = f->params[GKP_LOD_DIST] * (v->lod_mult > 0.0f ? v->lod_mult : 1.0f);
    float* share = malloc(sizeof *share * (size_t)cap);
    if (!share) return 0;
    // first pass: the visible tiles and the share kept at their nearest distance
    int n = 0;
    double total = 0.0, total_tris = 0.0;
    for (int t = 0; t < f->tile_count && n < cap; t++) {
        const GrassTile* tl = &f->tiles[t];
        if (!tl->count) continue;
        vec3 lo = v3_sub(tl->lo, v3(grow, grow, 0.02f)), hi = v3_add(tl->hi, v3(grow, grow, grow));
        vec3 wlo = v3(FLT_MAX, FLT_MAX, FLT_MAX), whi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
        for (int k = 0; k < 8; k++) {
            vec3 c = mat4_mul_point(model, v3(k & 1 ? hi.x : lo.x, k & 2 ? hi.y : lo.y, k & 4 ? hi.z : lo.z));
            wlo = v3_min(wlo, c);
            whi = v3_max(whi, c);
        }
        bool inside = true;
        for (int p = 0; p < v->nplanes && inside; p++) {
            const float* pl = v->planes[p];
            vec3 q = v3(pl[0] >= 0 ? whi.x : wlo.x, pl[1] >= 0 ? whi.y : wlo.y, pl[2] >= 0 ? whi.z : wlo.z);
            inside = pl[0] * q.x + pl[1] * q.y + pl[2] * q.z + pl[3] >= 0.0f;
        }
        if (!inside) continue;
        float d = box_dist(wlo, whi, v->eye);
        float keep = grass_keep(f, d, v->lod_mult);
        if (keep <= 0.0f) continue;
        int tier = d < lod * 0.6f ? 0 : (d < lod * 2.0f ? 1 : (d < lod * 6.0f ? 2 : 3));
        out[n].first = tl->first;
        out[n].count = tl->count;
        out[n].tier = tier;
        share[n] = fminf(1.0f, keep * 1.05f); // a little more: the fade of the blades near the cut
        double c = ceil((double)tl->count * share[n]);
        total += c;
        total_tris += c * grass_blade_tris(f, grass_segments(f, tier));
        n++;
    }
    double budget = v->max_blades > 0.0 ? v->max_blades : (double)f->set.max_blades * 1e6;
    double s = total > budget && budget > 0.0 ? budget / total : 1.0;
    if (v->max_tris > 0.0 && total_tris * s > v->max_tris) s = v->max_tris / total_tris;
    *scale = (float)s;
    // second pass: each tile's prefix at that scale (the shader then cuts each blade by its own distance)
    double bl = 0.0, tr = 0.0;
    int k = 0;
    for (int i = 0; i < n; i++) {
        uint32_t c = (uint32_t)ceil((double)out[i].count * fmin(1.0, (double)share[i] * s));
        if (!c) continue;
        out[k] = out[i];
        out[k].count = c;
        bl += c;
        tr += (double)c * grass_blade_tris(f, grass_segments(f, out[k].tier));
        k++;
    }
    free(share);
    if (blades) *blades = bl;
    if (tris) *tris = tr;
    return k;
}

// --- A blade on the CPU ------------------------------------------------------------------------------------------------

bool grass_blade_points(const GrassField* f, uint32_t root, int segs, float wscale, vec3* pts, vec3* nrm, vec3* col) {
    if (root >= f->root_count || segs < 1) return false;
    GkCtx c = { f->params, f->wind, f->trample };
    const GkCtx* gk = &c;
    const float* r = f->roots + (size_t)root * 4;
    uint32_t w;
    memcpy(&w, &r[3], sizeof w);
    vec3 p = v3(r[0], r[1], r[2]);
    GkBlade b = gk_blade(gk, p, gk_root_normal(w), root);
    for (int i = 0; i <= segs; i++) {
        float t = (float)i / (float)segs;
        for (int k = 0; k < 2; k++) {
            float side = k ? 1.0f : -1.0f;
            pts[i * 2 + k] = gk_point(b, t, side, f->params[GKP_TIP_WIDTH], wscale);
            if (nrm) nrm[i * 2 + k] = gk_normal(b, t, side);
            if (col) col[i * 2 + k] = gk_color(b, t);
        }
    }
    return true;
}

// --- Stats, scene side --------------------------------------------------------------------------------------------------

void grass_stats(const Scene* s, int object, GrassStats* out) {
    memset(out, 0, sizeof *out);
    GrassField* f = grass_field_of_object(s, object);
    if (!f) return;
    out->roots = f->root_count;
    out->tiles = f->tile_count;
    out->ms_roots = f->ms_roots;
    out->ms_frame = f->ms_frame;
    out->memory = (size_t)f->root_count * 16 + (size_t)f->tile_count * sizeof(GrassTile) +
                  (size_t)f->trample_nx * f->trample_ny * 16 + (f->wind ? WIND_N * WIND_N * 16 : 0);
    out->wind_fields = f->wind != NULL;
    out->trampled = f->trample_active;
}

GrassSettings* grass_settings_of(Scene* s, int object) {
    int i = mods_find(s, object, MOD_GRASS);
    return i >= 0 ? &s->mods.items[i].grass : NULL;
}

int grass_add_to_object(Scene* s, int object, const GrassSettings* g) {
    if (object < 0 || object >= s->object_count || s->objects[object].type != OBJ_MESH) return -1;
    int i = mods_find(s, object, MOD_GRASS);
    if (i < 0) i = mods_add(s, object, MOD_GRASS);
    if (i < 0) return -1;
    if (g) {
        uint32_t uid = s->mods.items[i].grass.uid;
        s->mods.items[i].grass = *g;
        s->mods.items[i].grass.uid = uid;
    }
    s->mods.revision++;
    return i;
}

int grass_add_field(Scene* s, vec3 at, float size, float hills, const GrassSettings* g) {
    int mi = scene_alloc_mesh(s);
    if (mi < 0) return -1;
    Object* o = scene_new_object(s, OBJ_MESH, "Campo de grama", at);
    if (!o) {
        s->meshes[mi].used = false;
        return -1;
    }
    int oi = (int)(o - s->objects);
    o->mesh = mi;
    Mesh* m = &s->meshes[mi];
    m->refcount = 1;
    int n = size > 20.0f ? 96 : (size > 4.0f ? 32 : 8);
    uint32_t base = m->vert_count;
    for (int y = 0; y <= n; y++)
        for (int x = 0; x <= n; x++) {
            float px = ((float)x / n - 0.5f) * size, py = ((float)y / n - 0.5f) * size, pz = 0.0f;
            if (hills > 0.0f) {
                float k = 1.0f / fmaxf(size * 0.25f, 1.0f);
                pz = hills * (gk_noise2(px * k, py * k, 17u) - 0.5f) * 2.0f + 0.3f * hills * (gk_noise2(px * k * 3.0f, py * k * 3.0f, 29u) - 0.5f);
            }
            mesh_add_vert(m, v3(px, py, pz));
        }
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            uint32_t a = base + (uint32_t)(y * (n + 1) + x);
            uint32_t q[4] = { a, a + 1, a + 1 + (uint32_t)(n + 1), a + (uint32_t)(n + 1) };
            float uv[4][2] = { { (float)x / n, (float)y / n }, { (float)(x + 1) / n, (float)y / n },
                               { (float)(x + 1) / n, (float)(y + 1) / n }, { (float)x / n, (float)(y + 1) / n } };
            mesh_add_face_uv(m, q, (const float(*)[2])uv, 4);
        }
    mesh_rebuild(m);
    // a soil under the blades
    int mat = scene_add_material(s, "Solo da grama");
    if (mat >= 0) {
        NodeTree* t = s->materials[mat].tree;
        int p = t ? nodetree_surface_principled(t) : -1;
        if (p >= 0) {
            t->nodes[p].in[0][0] = 0.08f, t->nodes[p].in[0][1] = 0.06f, t->nodes[p].in[0][2] = 0.035f;
            t->nodes[p].in[2][0] = 0.9f; // roughness
        }
        object_set_material(&s->objects[oi], mat);
    }
    grass_add_to_object(s, oi, g);
    return oi;
}

vec3 grass_root_normal(uint32_t word) { return gk_root_normal(word); }
float grass_root_rank(uint32_t word) { return gk_root_rank(word); }

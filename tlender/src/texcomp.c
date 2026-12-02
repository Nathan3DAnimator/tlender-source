// The texturing's CPU compositor: programs, derived planes and composites (texcomp.h).
#include "texcomp.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mesh.h"
#include "platform.h"
#include "scene.h"
#include "texgen.h"

typedef struct TkCpu {
    const uint32_t* ops;
    const TexPlane* const* planes;
    int nplanes;
} TkCpu;

#define TK_SAMPLE_PROTO static TK4 tkc_sample(const TkCpu* c, int plane, int x, int y, int tile)
#define TK_CTX_ARG const TkCpu* tkc
#define TK_CTX_PASS tkc
#define TK_BASE_T const uint32_t*
#define TK_WORD(base, i) ((base)[i])
#define TK_SAMPLE(plane, x, y, tile) tkc_sample(tkc, plane, x, y, tile)
#define TK_OP(i) (tkc->ops[i])
#include "kernel/texpaint_kernel.h"

static TK4 tkc_sample(const TkCpu* c, int plane, int x, int y, int tile) {
    if (plane < 0 || plane >= c->nplanes || !c->planes[plane]) return tk4(0.0f, 0.0f, 0.0f, 0.0f);
    const TexPlane* p = c->planes[plane];
    if (tile >= p->tiles) tile = p->tiles - 1;
    if (x >= p->width) x = p->width - 1;
    if (y >= p->height) y = p->height - 1;
    const TexBlock* b = p->blocks[(tile * p->bh + y / TEX_BLOCK) * p->bw + x / TEX_BLOCK];
    if (!b) return tk4(p->def[0], p->def[1], p->def[2], p->def[3]);
    return tk_decode(p->fmt, b->data, (y % TEX_BLOCK) * TEX_BLOCK + x % TEX_BLOCK);
}

bool texcomp_freeze_derived;
double texcomp_last_ms;
int texcomp_last_blocks, texcomp_last_const_blocks;

// --- Runtime ------------------------------------------------------------------------------------------------------

enum { DK_FILL = 0, DK_GEN, DK_FILTER, DK_SELECT, DK_MASK_FILL };

typedef struct Derived {
    uint32_t uid; // the effect
    int ch;
    int kind;
    uint64_t key;
    TexPlane* plane;
    bool seen;
} Derived;

typedef struct Result {
    uint32_t set;
    int ch;           // TCH_COUNT: the final normal
    uint64_t key;
    TexPlane* plane;
    bool seen;
} Result;

typedef struct PosEntry {
    uint32_t set;
    TexPosMap* pm;
} PosEntry;

typedef struct GeoMaps {
    uint32_t set;
    int tile;
    uint64_t key;
    MeshMapSet maps;
    int w, h;
} GeoMaps;

typedef struct ProcImage {
    uint64_t key;
    TexImage im;
    bool seen;
} ProcImage;

struct TexRuntime {
    Derived* derived;
    int nderived, cderived;
    Result* results;
    int nresults, cresults;
    PosEntry* pos;
    int npos, cpos;
    GeoMaps* geo;
    int ngeo, cgeo;
    ProcImage* procs;
    int nprocs, cprocs;
};

TexRuntime* texcomp_runtime(TexPaintData* d) {
    if (!d) return NULL;
    if (!d->rt) d->rt = calloc(1, sizeof *d->rt);
    return d->rt;
}

void texcomp_runtime_free(TexRuntime* rt) {
    if (!rt) return;
    for (int i = 0; i < rt->nderived; i++) texplane_free(rt->derived[i].plane);
    for (int i = 0; i < rt->nresults; i++) texplane_free(rt->results[i].plane);
    for (int i = 0; i < rt->npos; i++) texposmap_free(rt->pos[i].pm);
    for (int i = 0; i < rt->ngeo; i++) meshmaps_free(&rt->geo[i].maps);
    for (int i = 0; i < rt->nprocs; i++) teximage_free(&rt->procs[i].im);
    free(rt->derived);
    free(rt->results);
    free(rt->pos);
    free(rt->geo);
    free(rt->procs);
    free(rt);
}

static bool grow(void** arr, int* cap, int need, size_t elem) {
    if (need <= *cap) return true;
    int c = *cap ? *cap * 2 : 16;
    while (c < need) c *= 2;
    void* p = realloc(*arr, elem * (size_t)c);
    if (!p) return false;
    *arr = p;
    *cap = c;
    return true;
}

static uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const uint8_t* p = data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
#define FNV0 1469598103934665603ull

static Derived* derived_slot(TexRuntime* rt, uint32_t uid, int ch, int kind) {
    for (int i = 0; i < rt->nderived; i++)
        if (rt->derived[i].uid == uid && rt->derived[i].ch == ch && rt->derived[i].kind == kind) return &rt->derived[i];
    if (!grow((void**)&rt->derived, &rt->cderived, rt->nderived + 1, sizeof *rt->derived)) return NULL;
    Derived* d = &rt->derived[rt->nderived++];
    memset(d, 0, sizeof *d);
    d->uid = uid;
    d->ch = ch;
    d->kind = kind;
    return d;
}

// --- Geometry -----------------------------------------------------------------------------------------------------

const Mesh* texcomp_mesh(Scene* s, const TexProject* p, int* object) {
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_MESH && strcmp(s->objects[i].name, p->object) == 0) {
            if (object) *object = i;
            const Mesh* m = object_eval_mesh(s, &s->objects[i]);
            if (m && m->rindex_count && m->uv && !m->no_uv) return m;
            return NULL;
        }
    if (object) *object = -1;
    return NULL;
}

TexPosMap* texcomp_posmap(Scene* s, TexProject* p, TexSet* t) {
    TexRuntime* rt = texcomp_runtime(texpaint_data(s));
    const Mesh* m = texcomp_mesh(s, p, NULL);
    if (!rt || !m) return NULL;
    uint64_t key = texposmap_key(m, t->slot, t->width, t->height, t->tiles, t->tile_count);
    PosEntry* e = NULL;
    for (int i = 0; i < rt->npos && !e; i++)
        if (rt->pos[i].set == t->uid) e = &rt->pos[i];
    if (e && e->pm && e->pm->key == key) return e->pm;
    if (!e) {
        if (!grow((void**)&rt->pos, &rt->cpos, rt->npos + 1, sizeof *rt->pos)) return NULL;
        e = &rt->pos[rt->npos++];
        e->set = t->uid;
        e->pm = NULL;
    }
    texposmap_free(e->pm);
    int dil = t->width >= 4096 ? 8 : t->width >= 2048 ? 6 : 4;
    e->pm = texposmap_build(m, t->slot, t->width, t->height, t->tiles, t->tile_count, dil);
    return e->pm;
}

const MeshMapSet* texcomp_maps(Scene* s, TexProject* p, TexSet* t, int tile, int* w, int* h) {
    if (t->maps && tile < t->maps->tile_count) {
        const MeshMapSet* ms = &t->maps->tiles[tile];
        for (int k = 0; k < MESHMAP_COUNT; k++)
            if (ms->map[k].data) {
                *w = ms->map[k].width;
                *h = ms->map[k].height;
                return ms;
            }
    }
    TexRuntime* rt = texcomp_runtime(texpaint_data(s));
    TexPosMap* pm = texcomp_posmap(s, p, t);
    if (!rt || !pm) return NULL;
    int res = t->width < 1024 ? t->width : 1024;
    uint64_t key = fnv(pm->key, &res, sizeof res);
    for (int i = 0; i < rt->ngeo; i++)
        if (rt->geo[i].set == t->uid && rt->geo[i].tile == tile) {
            if (rt->geo[i].key != key) {
                meshmaps_free(&rt->geo[i].maps);
                if (!texgeom_maps(pm, tile, res, res, &rt->geo[i].maps)) return NULL;
                rt->geo[i].key = key;
            }
            *w = *h = res;
            return &rt->geo[i].maps;
        }
    if (!grow((void**)&rt->geo, &rt->cgeo, rt->ngeo + 1, sizeof *rt->geo)) return NULL;
    GeoMaps* g = &rt->geo[rt->ngeo];
    memset(g, 0, sizeof *g);
    g->set = t->uid;
    g->tile = tile;
    g->key = key;
    if (!texgeom_maps(pm, tile, res, res, &g->maps)) return NULL;
    rt->ngeo++;
    *w = *h = res;
    return &g->maps;
}

// --- Image and procedural sampling --------------------------------------------------------------------------------

typedef struct Sampler {
    const uint32_t* texels; // RGBA8 bottom row first (TlImage)
    const float* fdata;     // or floats (a procedural)
    int channels;
    int w, h;
    bool closest;
    int comp; // 1..4: only that component of the texels (R, G, B, A) in every channel
} Sampler;

static void texel_rgb(const Sampler* sp, int x, int y, float out[3]) {
    x %= sp->w;
    y %= sp->h;
    if (x < 0) x += sp->w;
    if (y < 0) y += sp->h;
    if (sp->texels) {
        uint32_t c = sp->texels[(size_t)y * sp->w + x];
        if (sp->comp > 0) {
            out[0] = out[1] = out[2] = ((c >> (8 * (sp->comp - 1))) & 255) / 255.0f;
            return;
        }
        out[0] = (c & 255) / 255.0f;
        out[1] = ((c >> 8) & 255) / 255.0f;
        out[2] = ((c >> 16) & 255) / 255.0f;
    } else {
        const float* f = sp->fdata + ((size_t)y * sp->w + x) * sp->channels;
        out[0] = f[0];
        out[1] = sp->channels >= 3 ? f[1] : f[0];
        out[2] = sp->channels >= 3 ? f[2] : f[0];
    }
}

// Repeat-wrapped sample at uv (0..1 = one image).
static void sample_uv(const Sampler* sp, float u, float v, float out[3]) {
    float fx = u * sp->w - 0.5f, fy = v * sp->h - 0.5f;
    if (sp->closest) {
        texel_rgb(sp, (int)floorf(fx + 0.5f), (int)floorf(fy + 0.5f), out);
        return;
    }
    int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
    float tx = fx - x0, ty = fy - y0;
    float a[3], b[3], c[3], d[3];
    texel_rgb(sp, x0, y0, a);
    texel_rgb(sp, x0 + 1, y0, b);
    texel_rgb(sp, x0, y0 + 1, c);
    texel_rgb(sp, x0 + 1, y0 + 1, d);
    for (int k = 0; k < 3; k++) out[k] = (a[k] * (1 - tx) + b[k] * tx) * (1 - ty) + (c[k] * (1 - tx) + d[k] * tx) * ty;
}

#define PROC_RES 1024

// A procedural evaluated once as a tileable square (cached by its parameters); NULL when unknown.
static const TexImage* proc_image(TexRuntime* rt, const char* gen, const float params[][4], unsigned seed, int res) {
    const TexGenDef* d = texpaint_gen_find(gen);
    if (!d) return NULL;
    uint64_t key = fnv(FNV0, gen, strlen(gen));
    key = fnv(key, params, sizeof(float) * 4 * (size_t)(d->param_count < TEX_MAX_PARAMS ? d->param_count : TEX_MAX_PARAMS));
    key = fnv(key, &seed, sizeof seed);
    key = fnv(key, &res, sizeof res);
    for (int i = 0; i < rt->nprocs; i++)
        if (rt->procs[i].key == key) {
            rt->procs[i].seen = true;
            return &rt->procs[i].im;
        }
    if (!grow((void**)&rt->procs, &rt->cprocs, rt->nprocs + 1, sizeof *rt->procs)) return NULL;
    ProcImage* pi = &rt->procs[rt->nprocs];
    memset(pi, 0, sizeof *pi);
    TexGenInput in;
    memset(&in, 0, sizeof in);
    in.width = in.height = res;
    in.seed = seed;
    in.uv_scale = 1.0f;
    float pr[256];
    if (d->param_count > 64) return NULL;
    texgen_params_default(d, pr);
    int np = d->param_count < TEX_MAX_PARAMS ? d->param_count : TEX_MAX_PARAMS;
    memcpy(pr, params, sizeof(float) * 4 * (size_t)np);
    char err[128];
    if (!texgen_eval(d, pr, &in, &pi->im, err, sizeof err)) return NULL;
    pi->key = key;
    pi->seen = true;
    rt->nprocs++;
    return &pi->im;
}

static bool make_sampler(TexRuntime* rt, const TexSource* src, bool closest, Sampler* sp, int res) {
    memset(sp, 0, sizeof *sp);
    sp->closest = closest;
    if (src->kind == TSRC_IMAGE) {
        const TlImage* im = image_cache_get(src->image);
        if (im && image_key_is_tiled(src->image)) im = image_first_tile(im);
        if (!im || !im->texels || im->width < 1) return false;
        sp->texels = image_texels(im, IMAGE_TEXELS_RAW);
        sp->comp = src->image_channel <= 4 ? src->image_channel : 0;
        sp->w = im->width;
        sp->h = im->height;
        return true;
    }
    if (src->kind == TSRC_PROCEDURAL) {
        const TexImage* pi = proc_image(rt, src->gen, src->params, src->seed, res);
        if (!pi || !pi->data) return false;
        sp->fdata = pi->data;
        sp->channels = pi->channels;
        sp->w = pi->width;
        sp->h = pi->height;
        return true;
    }
    return false;
}

static uint64_t source_key(TexRuntime* rt, const TexSource* src, uint64_t h) {
    h = fnv(h, &src->kind, sizeof src->kind);
    h = fnv(h, &src->invert, sizeof src->invert);
    h = fnv(h, src->value, sizeof src->value);
    h = fnv(h, &src->ramp, sizeof src->ramp);
    h = fnv(h, src->value2, sizeof src->value2);
    if (src->kind == TSRC_IMAGE) {
        h = fnv(h, src->image, strlen(src->image));
        h = fnv(h, &src->image_channel, sizeof src->image_channel);
        const TlImage* im = image_cache_get(src->image);
        if (im) h = fnv(h, &im->revision, sizeof im->revision);
    } else if (src->kind == TSRC_PROCEDURAL) {
        h = fnv(h, src->gen, strlen(src->gen));
        h = fnv(h, src->params, sizeof src->params);
        h = fnv(h, &src->seed, sizeof src->seed);
    }
    (void)rt;
    return h;
}

// Where a fill samples at a texel: its projection's coordinates (and the triplanar weights / planes).
typedef struct FillCtx {
    TexRuntime* rt;
    const TexSet* t;
    const TexFill* f;
    const TexSource* src;
    Sampler sp;
    TexPlane* out;
    const TexPosMap* pm;
    int tile;
    int kind;     // the channel's kind
    bool gray;    // the plane holds one value
    vec3 bmin, bsize;
} FillCtx;

static void fill_transform(const TexFill* f, float u, float v, float* ou, float* ov) {
    float c = cosf(f->rotation), s = sinf(f->rotation);
    float x = u * f->scale[0], y = v * f->scale[1];
    *ou = c * x - s * y + f->offset[0];
    *ov = s * x + c * y + f->offset[1];
}

static void fill_eval(const FillCtx* c, int x, int y, float out[3]) {
    const TexFill* f = c->f;
    int num = c->t->tiles[c->tile];
    float u = (x + 0.5f) / c->t->width + (float)((num - 1001) % 10);
    float v = (y + 0.5f) / c->t->height + (float)((num - 1001) / 10);
    if (f->projection == TPROJ_UV || !c->pm) {
        float tu, tv;
        fill_transform(f, u, v, &tu, &tv);
        sample_uv(&c->sp, tu, tv, out);
        return;
    }
    vec3 p, n;
    if (!texposmap_point(c->pm, c->tile, x, y, &p, &n)) {
        float tu, tv;
        fill_transform(f, u, v, &tu, &tv);
        sample_uv(&c->sp, tu, tv, out);
        return;
    }
    // object space, scaled so 1 repetition covers the mesh's largest side
    float big = fmaxf(c->bsize.x, fmaxf(c->bsize.y, c->bsize.z));
    if (big < 1e-9f) big = 1.0f;
    vec3 q = v3_scale(v3_sub(p, c->bmin), 1.0f / big);
    if (f->projection == TPROJ_TRIPLANAR) {
        float k = 1.0f + 15.0f * f->tri_hardness;
        float wx = powf(fabsf(n.x), k), wy = powf(fabsf(n.y), k), wz = powf(fabsf(n.z), k), ws = wx + wy + wz;
        if (ws < 1e-9f) ws = 1.0f;
        float a[3], b[3], d[3], tu, tv;
        fill_transform(f, q.y, q.z, &tu, &tv);
        sample_uv(&c->sp, tu, tv, a);
        fill_transform(f, q.x, q.z, &tu, &tv);
        sample_uv(&c->sp, tu, tv, b);
        fill_transform(f, q.x, q.y, &tu, &tv);
        sample_uv(&c->sp, tu, tv, d);
        for (int i = 0; i < 3; i++) out[i] = (a[i] * wx + b[i] * wy + d[i] * wz) / ws;
        return;
    }
    float tu = q.x, tv = q.y;
    if (f->projection == TPROJ_SPHERICAL || f->projection == TPROJ_CYLINDRICAL) {
        vec3 cdir = v3_sub(p, v3_add(c->bmin, v3_scale(c->bsize, 0.5f)));
        tu = atan2f(cdir.y, cdir.x) / 6.2831853f + 0.5f;
        if (f->projection == TPROJ_SPHERICAL) {
            float l = v3_len(cdir);
            tv = l > 1e-9f ? acosf(fminf(fmaxf(cdir.z / l, -1.0f), 1.0f)) / 3.1415927f : 0.5f;
            tv = 1.0f - tv;
        } else {
            tv = q.z;
        }
    }
    float ru, rv;
    fill_transform(f, tu, tv, &ru, &rv);
    sample_uv(&c->sp, ru, rv, out);
}

static void fill_block(void* arg, int index) {
    FillCtx* c = arg;
    TexPlane* p = c->out;
    int per = p->bw * p->bh;
    if (index / per != c->tile) return;
    int rem = index % per, by = rem / p->bw, bx = rem % p->bw;
    // skip blocks without surface (the position map knows): they keep the default
    if (c->pm) {
        const TexPosBlock* pb = c->pm->blocks[index];
        if (!pb) return;
    }
    TexBlock* b = p->blocks[index];
    if (!b) return;
    for (int y = 0; y < TEX_BLOCK; y++)
        for (int x = 0; x < TEX_BLOCK; x++) {
            float rgb[3];
            fill_eval(c, bx * TEX_BLOCK + x, by * TEX_BLOCK + y, rgb);
            if (c->src->ramp) { // two colors picked by the source's gray
                float gv = 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
                for (int k = 0; k < 3; k++) rgb[k] = c->src->value[k] + (c->src->value2[k] - c->src->value[k]) * gv;
            } else {
                for (int k = 0; k < 3; k++) rgb[k] *= c->src->value[k];
            }
            if (c->src->invert)
                for (int k = 0; k < 3; k++) rgb[k] = 1.0f - rgb[k];
            float v[4] = { rgb[0], rgb[1], rgb[2], 1.0f };
            if (c->gray) v[0] = v[1] = v[2] = 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
            texblock_store(b, p->fmt, y * TEX_BLOCK + x, v);
        }
}

// Pre-allocates every block of a plane for the tiles (main thread: block_write is not thread safe).
static bool alloc_blocks(TexPlane* p, const TexPosMap* pm) {
    int n = p->bw * p->bh * p->tiles;
    for (int i = 0; i < n; i++) {
        if (pm && (i >= pm->bw * pm->bh * pm->tiles || !pm->blocks[i])) continue;
        int tile = i / (p->bw * p->bh), rem = i % (p->bw * p->bh);
        if (!texplane_block_write(p, tile, rem % p->bw, rem / p->bw)) return false;
    }
    return true;
}

// The plane of a fill's channel (an image or procedural source), made again when its inputs changed.
static const TexPlane* derive_fill(Scene* s, TexProject* pj, TexSet* t, const TexEffect* e, int ch, bool mask) {
    TexRuntime* rt = texcomp_runtime(texpaint_data(s));
    const TexSource* src = &e->fill.src[mask ? 0 : ch];
    if (!rt || (src->kind != TSRC_IMAGE && src->kind != TSRC_PROCEDURAL)) return NULL;
    TexPosMap* pm = texcomp_posmap(s, pj, t);
    const TexFill* f = &e->fill;
    uint64_t key = source_key(rt, src, FNV0);
    key = fnv(key, &f->projection, sizeof f->projection);
    key = fnv(key, f->scale, sizeof f->scale);
    key = fnv(key, f->offset, sizeof f->offset);
    key = fnv(key, &f->rotation, sizeof f->rotation);
    key = fnv(key, &f->tri_hardness, sizeof f->tri_hardness);
    key = fnv(key, &f->closest, sizeof f->closest);
    key = fnv(key, &t->width, sizeof t->width);
    key = fnv(key, &t->height, sizeof t->height);
    key = fnv(key, t->tiles, sizeof(int) * (size_t)t->tile_count);
    key = fnv(key, &t->ch[ch].format, sizeof t->ch[ch].format);
    if (pm) key = fnv(key, &pm->key, sizeof pm->key);
    Derived* d = derived_slot(rt, e->uid, mask ? -1 : ch, mask ? DK_MASK_FILL : DK_FILL);
    if (!d) return NULL;
    d->seen = true;
    if (d->plane && (d->key == key || texcomp_freeze_derived)) return d->plane;
    texplane_free(d->plane);
    d->plane = NULL;
    bool gray = mask || texchannel_def(ch)->kind == TCK_GRAY;
    int fmt = mask ? TPF_R16F : texformat_plane(t->ch[ch].format);
    float def[4] = { 0, 0, 0, 1 };
    TexPlane* p = texplane_create(fmt, t->width, t->height, t->tile_count, def);
    if (!p || !alloc_blocks(p, pm)) {
        texplane_free(p);
        return NULL;
    }
    FillCtx c;
    memset(&c, 0, sizeof c);
    c.rt = rt;
    c.t = t;
    c.f = f;
    c.src = src;
    c.out = p;
    c.pm = pm;
    c.gray = gray;
    c.kind = mask ? TCK_GRAY : texchannel_def(ch)->kind;
    if (pm) {
        c.bmin = pm->mesh->bmin;
        c.bsize = v3_sub(pm->mesh->bmax, pm->mesh->bmin);
    }
    int pres = t->width < 256 ? 256 : t->width > PROC_RES ? PROC_RES : t->width; // a procedural's tile: as fine as the set
    if (!make_sampler(rt, src, f->closest, &c.sp, pres)) { // unreadable: the plane stays a plain tint (magenta-free gray)
        float dv[4] = { src->value[0], src->value[1], src->value[2], 1.0f };
        if (gray) dv[0] = dv[1] = dv[2] = 0.5f;
        texplane_clear(p);
        texplane_set_default(p, dv);
    } else {
        for (int tile = 0; tile < t->tile_count; tile++) {
            c.tile = tile;
            tl_parallel_for(p->bw * p->bh * p->tiles, fill_block, &c);
        }
    }
    d->plane = p;
    d->key = key;
    return p;
}

// --- Generators, color selections ---------------------------------------------------------------------------------

typedef struct ResampleCtx {
    const TexImage* src;
    TexPlane* out;
    int tile;
    int channel; // of src
    bool invert;
    float gain;
} ResampleCtx;

static void resample_block(void* arg, int index) {
    ResampleCtx* c = arg;
    TexPlane* p = c->out;
    int per = p->bw * p->bh;
    if (index / per != c->tile) return;
    TexBlock* b = p->blocks[index];
    if (!b) return;
    int rem = index % per, by = rem / p->bw, bx = rem % p->bw;
    const TexImage* s = c->src;
    for (int y = 0; y < TEX_BLOCK; y++)
        for (int x = 0; x < TEX_BLOCK; x++) {
            float fx = ((bx * TEX_BLOCK + x) + 0.5f) * s->width / p->width - 0.5f;
            float fy = ((by * TEX_BLOCK + y) + 0.5f) * s->height / p->height - 0.5f;
            int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
            float tx = fx - x0, ty = fy - y0, acc = 0.0f;
            for (int j = 0; j < 2; j++)
                for (int i = 0; i < 2; i++) {
                    int sx = x0 + i < 0 ? 0 : (x0 + i >= s->width ? s->width - 1 : x0 + i);
                    int sy = y0 + j < 0 ? 0 : (y0 + j >= s->height ? s->height - 1 : y0 + j);
                    float w = (i ? tx : 1 - tx) * (j ? ty : 1 - ty);
                    acc += s->data[((size_t)sy * s->width + sx) * s->channels + c->channel] * w;
                }
            if (c->invert) acc = 1.0f - acc;
            float v[4] = { acc, acc, acc, 1.0f };
            texblock_store(b, p->fmt, y * TEX_BLOCK + x, v);
        }
}

static uint64_t maps_key(const TexSet* t, const MeshMapSet* ms, int w, int h) {
    uint64_t k = FNV0;
    k = fnv(k, &ms, sizeof ms);
    k = fnv(k, &w, sizeof w);
    k = fnv(k, &h, sizeof h);
    if (t->maps) k = fnv(k, &t->maps->serial, sizeof t->maps->serial);
    return k;
}

// A generator's grayscale output as a plane of the set's size (every tile).
static const TexPlane* derive_generator(Scene* s, TexProject* pj, TexSet* t, const TexEffect* e) {
    TexRuntime* rt = texcomp_runtime(texpaint_data(s));
    const TexGenDef* gd = texpaint_gen_find(e->gen);
    if (!rt || !gd) return NULL;
    int mw = 0, mh = 0;
    const MeshMapSet* ms0 = texcomp_maps(s, pj, t, 0, &mw, &mh);
    uint64_t key = fnv(FNV0, e->gen, strlen(e->gen));
    key = fnv(key, e->params, sizeof e->params);
    key = fnv(key, &e->seed, sizeof e->seed);
    key = fnv(key, &t->width, sizeof t->width);
    key = fnv(key, t->tiles, sizeof(int) * (size_t)t->tile_count);
    if (ms0) key = fnv(key, &(uint64_t){ maps_key(t, ms0, mw, mh) }, sizeof(uint64_t));
    Derived* d = derived_slot(rt, e->uid, 0, DK_GEN);
    if (!d) return NULL;
    d->seen = true;
    if (d->plane && (d->key == key || texcomp_freeze_derived)) return d->plane;
    texplane_free(d->plane);
    d->plane = NULL;
    float def[4] = { 0, 0, 0, 1 };
    TexPlane* p = texplane_create(TPF_R16F, t->width, t->height, t->tile_count, def);
    if (!p || !alloc_blocks(p, NULL)) {
        texplane_free(p);
        return NULL;
    }
    for (int tile = 0; tile < t->tile_count; tile++) {
        int w = 0, h = 0;
        const MeshMapSet* ms = texcomp_maps(s, pj, t, tile, &w, &h);
        TexGenInput in;
        memset(&in, 0, sizeof in);
        in.width = w > 0 ? w : (t->width < 1024 ? t->width : 1024);
        in.height = h > 0 ? h : in.width;
        in.maps = ms;
        in.seed = e->seed;
        in.uv_scale = 1.0f;
        float pr[256];
        if (gd->param_count > 64) return NULL;
        texgen_params_default(gd, pr);
        int np = gd->param_count < TEX_MAX_PARAMS ? gd->param_count : TEX_MAX_PARAMS;
        memcpy(pr, e->params, sizeof(float) * 4 * (size_t)np);
        TexImage out;
        memset(&out, 0, sizeof out);
        char err[128];
        if (!texgen_eval(gd, pr, &in, &out, err, sizeof err) || !out.data) {
            teximage_free(&out);
            continue;
        }
        ResampleCtx rc = { &out, p, tile, 0, false, 1.0f };
        tl_parallel_for(p->bw * p->bh * p->tiles, resample_block, &rc);
        teximage_free(&out);
    }
    d->plane = p;
    d->key = key;
    return p;
}

// A color selection from the ID map: 1 where the ID color is within the tolerance of a picked one.
static const TexPlane* derive_select(Scene* s, TexProject* pj, TexSet* t, const TexEffect* e) {
    TexRuntime* rt = texcomp_runtime(texpaint_data(s));
    if (!rt) return NULL;
    uint64_t key = fnv(FNV0, e->pick, sizeof e->pick);
    key = fnv(key, &e->pick_count, sizeof e->pick_count);
    key = fnv(key, &e->pick_tolerance, sizeof e->pick_tolerance);
    key = fnv(key, &t->width, sizeof t->width);
    if (t->maps) key = fnv(key, &t->maps->serial, sizeof t->maps->serial);
    Derived* d = derived_slot(rt, e->uid, 0, DK_SELECT);
    if (!d) return NULL;
    d->seen = true;
    if (d->plane && (d->key == key || texcomp_freeze_derived)) return d->plane;
    texplane_free(d->plane);
    float def[4] = { 0, 0, 0, 1 };
    TexPlane* p = texplane_create(TPF_R8, t->width, t->height, t->tile_count, def);
    d->plane = p;
    d->key = key;
    if (!p) return NULL;
    for (int tile = 0; tile < t->tile_count; tile++) {
        if (!t->maps || tile >= t->maps->tile_count) break;
        const TexImage* id = &t->maps->tiles[tile].map[MESHMAP_ID];
        if (!id->data || id->channels < 3) continue;
        TexImage sel;
        memset(&sel, 0, sizeof sel); // teximage_alloc frees what it holds first (garbage: heap corrupted, relatório 03/11)
        if (!teximage_alloc(&sel, id->width, id->height, 1)) continue;
        for (size_t i = 0; i < (size_t)id->width * id->height; i++) {
            const float* c = id->data + i * id->channels;
            float v = 0.0f;
            for (int k = 0; k < e->pick_count; k++) {
                float dd = fmaxf(fabsf(c[0] - e->pick[k][0]), fmaxf(fabsf(c[1] - e->pick[k][1]), fabsf(c[2] - e->pick[k][2])));
                if (dd <= e->pick_tolerance) v = 1.0f;
            }
            sel.data[i] = v;
        }
        if (alloc_blocks(p, NULL)) {
            ResampleCtx rc = { &sel, p, tile, 0, false, 1.0f };
            tl_parallel_for(p->bw * p->bh * p->tiles, resample_block, &rc);
        }
        teximage_free(&sel);
    }
    return p;
}

// --- Programs -----------------------------------------------------------------------------------------------------

void texprogram_init(TexProgram* pr) { memset(pr, 0, sizeof *pr); }

void texprogram_free(TexProgram* pr) {
    free(pr->ops);
    free((void*)pr->planes);
    memset(pr, 0, sizeof *pr);
}

static float as_f(uint32_t u) {
    float f;
    memcpy(&f, &u, 4);
    return f;
}
static uint32_t as_u(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

static bool emit(TexProgram* pr, uint32_t code, uint32_t a, uint32_t b, uint32_t c, float f0, float f1, float f2, float f3) {
    if (!grow((void**)&pr->ops, &pr->cap, pr->words + TKO_OP_WORDS + 1, sizeof(uint32_t))) return false;
    uint32_t* o = pr->ops + pr->words;
    o[0] = code;
    o[1] = a;
    o[2] = b;
    o[3] = c;
    o[4] = as_u(f0);
    o[5] = as_u(f1);
    o[6] = as_u(f2);
    o[7] = as_u(f3);
    pr->words += TKO_OP_WORDS;
    pr->ops[pr->words] = TKO_END;
    return true;
}

static int add_plane(TexProgram* pr, const TexPlane* p) {
    for (int i = 0; i < pr->plane_count; i++)
        if (pr->planes[i] == p) return i;
    if (!grow((void**)&pr->planes, &pr->plane_cap, pr->plane_count + 1, sizeof *pr->planes)) return -1;
    pr->planes[pr->plane_count] = p;
    return pr->plane_count++;
}

typedef struct Build {
    Scene* s;
    TexProject* p;
    TexSet* t;
    int ch;
    int kind;
    TexProgram* pr;
    int depth_guard;
} Build;

static bool emit_mask(Build* b, const TexLayer* l);
static bool emit_content(Build* b, const TexLayer* l, int upto);

// The content of effects [0, upto) of a layer, alone, into a dense float image (the input of a filter).
static bool content_dense(Build* b, const TexLayer* l, int upto, bool mask, int tile, float* out) {
    TexProgram sub;
    texprogram_init(&sub);
    Build sb = *b;
    sb.pr = &sub;
    bool ok = true;
    if (mask) {
        TexLayer tmp = *l;
        tmp.mask_count = upto;
        ok = emit(&sub, TKO_CONTENT_BEGIN, 0, 0, 0, 0, 0, 0, 0) && emit(&sub, TKO_C_UNIFORM, TBM_NORMAL, 0, 0, 1, 1, 1, 1) &&
             emit_mask(&sb, &tmp) && emit(&sub, TKO_LAYER, TBM_NORMAL, 1, 0, 1, 0, 0, 0);
    } else {
        ok = emit(&sub, TKO_CONTENT_BEGIN, 0, 0, 0, 0, 0, 0, 0) && emit_content(&sb, l, upto) &&
             emit(&sub, TKO_LAYER, TBM_NORMAL, 0, 0, 1, 0, 0, 0);
    }
    sub.kind = mask ? TCK_GRAY : b->kind;
    if (ok) ok = texcomp_run_dense(&sub, b->t->width, b->t->height, tile, out);
    texprogram_free(&sub);
    return ok;
}

static uint64_t program_hash(const TexProgram* pr) {
    uint64_t h = fnv(FNV0, pr->ops, sizeof(uint32_t) * (size_t)pr->words);
    for (int i = 0; i < pr->plane_count; i++) {
        h = fnv(h, &pr->planes[i], sizeof pr->planes[i]);
        if (pr->planes[i]) h = fnv(h, &pr->planes[i]->revision, sizeof pr->planes[i]->revision);
    }
    return h;
}

// A filter over the stack below it in the content (mask false: channel b->ch) or the mask.
static const TexPlane* derive_filter(Build* b, const TexLayer* l, int index, bool mask) {
    TexRuntime* rt = texcomp_runtime(texpaint_data(b->s));
    const TexEffect* e = mask ? &l->mask[index] : &l->content[index];
    const TexGenDef* gd = texpaint_gen_find(e->gen);
    if (!rt || !gd) return NULL;
    // the key: the effect and what is below it
    TexProgram sub;
    texprogram_init(&sub);
    Build sb = *b;
    sb.pr = &sub;
    if (mask) {
        TexLayer tmp = *l;
        tmp.mask_count = index;
        emit_mask(&sb, &tmp);
    } else {
        emit_content(&sb, l, index);
    }
    uint64_t key = program_hash(&sub);
    texprogram_free(&sub);
    key = fnv(key, e->gen, strlen(e->gen));
    key = fnv(key, e->params, sizeof e->params);
    key = fnv(key, &e->seed, sizeof e->seed);
    key = fnv(key, &b->t->width, sizeof b->t->width);
    Derived* d = derived_slot(rt, e->uid, mask ? -1 : b->ch, DK_FILTER);
    if (!d) return NULL;
    d->seen = true;
    if (d->plane && (d->key == key || texcomp_freeze_derived)) return d->plane;
    texplane_free(d->plane);
    d->plane = NULL;
    TexSet* t = b->t;
    int fmt = mask ? TPF_R16F : texformat_plane(t->ch[b->ch].format);
    float def[4] = { 0, 0, 0, 0 };
    TexPlane* p = texplane_create(fmt, t->width, t->height, t->tile_count, def);
    size_t n = (size_t)t->width * t->height;
    float* dense = malloc(sizeof(float) * 4 * n);
    TexImage src, out;
    memset(&out, 0, sizeof out);
    bool ok = p && dense && teximage_alloc(&src, t->width, t->height, 3);
    for (int tile = 0; ok && tile < t->tile_count; tile++) {
        ok = content_dense(b, l, index, mask, tile, dense);
        if (!ok) break;
        for (size_t i = 0; i < n; i++) {
            float a = dense[4 * i + 3];
            src.data[3 * i] = mask ? a : dense[4 * i];
            src.data[3 * i + 1] = mask ? a : dense[4 * i + 1];
            src.data[3 * i + 2] = mask ? a : dense[4 * i + 2];
        }
        TexGenInput in;
        memset(&in, 0, sizeof in);
        in.width = t->width;
        in.height = t->height;
        in.src = &src;
        in.seed = e->seed;
        in.uv_scale = 1.0f;
        int mw, mh;
        in.maps = texcomp_maps(b->s, b->p, t, tile, &mw, &mh);
        float pr[256];
        if (gd->param_count > 64) return NULL;
        texgen_params_default(gd, pr);
        int np = gd->param_count < TEX_MAX_PARAMS ? gd->param_count : TEX_MAX_PARAMS;
        memcpy(pr, e->params, sizeof(float) * 4 * (size_t)np);
        char err[128];
        if (!texgen_eval(gd, pr, &in, &out, err, sizeof err) || !out.data) continue;
        for (size_t i = 0; i < n; i++) {
            const float* f = out.data + i * out.channels;
            float v0 = f[0], v1 = out.channels >= 3 ? f[1] : f[0], v2 = out.channels >= 3 ? f[2] : f[0];
            float* d4 = dense + 4 * i;
            if (mask) {
                d4[0] = d4[1] = d4[2] = v0;
                d4[3] = 1.0f;
            } else {
                d4[0] = v0;
                d4[1] = v1;
                d4[2] = v2; // the coverage below stays
            }
        }
        teximage_free(&out);
        ok = texplane_write_dense(p, tile, dense);
    }
    teximage_free(&src);
    free(dense);
    if (!ok) {
        texplane_free(p);
        return NULL;
    }
    d->plane = p;
    d->key = key;
    return p;
}

static bool effect_on_channel(const TexEffect* e, int ch) { return !e->ch_mask || ((e->ch_mask >> ch) & 1u); }

static bool emit_content(Build* b, const TexLayer* l, int upto) {
    TexProgram* pr = b->pr;
    for (int i = 0; i < upto && i < l->content_count; i++) {
        const TexEffect* e = &l->content[i];
        if (!e->on) continue;
        switch (e->type) {
        case TFX_PAINT: {
            const TexPlane* pl = e->paint[b->ch];
            if (!pl) break;
            int k = add_plane(pr, pl);
            if (k < 0 || !emit(pr, TKO_C_PLANE, (uint32_t)k, e->blend, 0, e->opacity, 1.0f, 0.0f, 0.0f)) return false;
            break;
        }
        case TFX_FILL: {
            const TexSource* src = &e->fill.src[b->ch];
            if (src->kind == TSRC_NONE) break;
            if (src->kind == TSRC_UNIFORM) {
                float v[3] = { src->value[0], src->value[1], src->value[2] };
                if (b->kind == TCK_GRAY) v[1] = v[2] = v[0];
                if (src->invert)
                    for (int k = 0; k < 3; k++) v[k] = 1.0f - v[k];
                if (!emit(pr, TKO_C_UNIFORM, e->blend, 0, 0, v[0], v[1], v[2], e->opacity)) return false;
            } else {
                const TexPlane* pl = derive_fill(b->s, b->p, b->t, e, b->ch, false);
                int k = pl ? add_plane(pr, pl) : -1;
                if (k >= 0 && !emit(pr, TKO_C_PLANE, (uint32_t)k, e->blend, 0, e->opacity, 1.0f, 0.0f, 0.0f)) return false;
            }
            break;
        }
        case TFX_GENERATOR: {
            if (!effect_on_channel(e, b->ch)) break;
            const TexPlane* pl = derive_generator(b->s, b->p, b->t, e);
            int k = pl ? add_plane(pr, pl) : -1;
            if (k >= 0 && !emit(pr, TKO_C_PLANE, (uint32_t)k, e->blend, 0, e->opacity, 1.0f, 0.0f, 0.0f)) return false;
            break;
        }
        case TFX_FILTER: {
            if (!effect_on_channel(e, b->ch)) break;
            const TexPlane* pl = derive_filter(b, l, i, false);
            int k = pl ? add_plane(pr, pl) : -1;
            if (k >= 0 && !emit(pr, TKO_C_PLANE, (uint32_t)k, e->blend, 0, e->opacity, 1.0f, 0.0f, 0.0f)) return false;
            break;
        }
        case TFX_LEVELS:
            if (!effect_on_channel(e, b->ch)) break;
            if (!emit(pr, TKO_C_LEVELS, 0, 0, as_u(e->levels[4]), e->levels[0], e->levels[1], e->levels[2], e->levels[3]))
                return false;
            break;
        default: break;
        }
    }
    return true;
}

static bool emit_mask(Build* b, const TexLayer* l) {
    TexProgram* pr = b->pr;
    if (!emit(pr, TKO_MASK_BEGIN, 0, 0, 0, l->mask_bg ? 1.0f : 0.0f, 0, 0, 0)) return false;
    for (int i = 0; i < l->mask_count; i++) {
        const TexEffect* e = &l->mask[i];
        if (!e->on) continue;
        switch (e->type) {
        case TFX_PAINT: {
            const TexPlane* pl = e->paint[0];
            if (!pl) { // nothing painted: the plane's default would be the background
                if (!emit(pr, TKO_M_UNIFORM, e->blend, 0, 0, l->mask_bg ? 1.0f : 0.0f, e->opacity, 0, 0)) return false;
                break;
            }
            int k = add_plane(pr, pl);
            if (k < 0 || !emit(pr, TKO_M_PLANE, (uint32_t)k, e->blend, 0, e->opacity, 0.0f, 0.0f, 0.0f)) return false;
            break;
        }
        case TFX_FILL: {
            const TexSource* src = &e->fill.src[0];
            if (src->kind == TSRC_NONE) break;
            if (src->kind == TSRC_UNIFORM) {
                float v = src->invert ? 1.0f - src->value[0] : src->value[0];
                if (!emit(pr, TKO_M_UNIFORM, e->blend, 0, 0, v, e->opacity, 0, 0)) return false;
            } else {
                const TexPlane* pl = derive_fill(b->s, b->p, b->t, e, 0, true);
                int k = pl ? add_plane(pr, pl) : -1;
                if (k >= 0 && !emit(pr, TKO_M_PLANE, (uint32_t)k, e->blend, 0, e->opacity, 0.0f, 0.0f, 0.0f)) return false;
            }
            break;
        }
        case TFX_GENERATOR: {
            const TexPlane* pl = derive_generator(b->s, b->p, b->t, e);
            int k = pl ? add_plane(pr, pl) : -1;
            if (k >= 0 && !emit(pr, TKO_M_PLANE, (uint32_t)k, e->blend, 0, e->opacity, 0.0f, 0.0f, 0.0f)) return false;
            break;
        }
        case TFX_FILTER: {
            const TexPlane* pl = derive_filter(b, l, i, true);
            int k = pl ? add_plane(pr, pl) : -1;
            if (k >= 0 && !emit(pr, TKO_M_PLANE, (uint32_t)k, e->blend, 0, e->opacity, 0.0f, 0.0f, 0.0f)) return false;
            break;
        }
        case TFX_LEVELS:
            if (!emit(pr, TKO_M_LEVELS, 0, 0, as_u(e->levels[4]), e->levels[0], e->levels[1], e->levels[2], e->levels[3]))
                return false;
            break;
        case TFX_COLOR_SELECT: {
            const TexPlane* pl = derive_select(b->s, b->p, b->t, e);
            int k = pl ? add_plane(pr, pl) : -1;
            if (k >= 0 && !emit(pr, TKO_M_PLANE, (uint32_t)k, e->blend, 0, e->opacity, 0.0f, 0.0f, 0.0f)) return false;
            break;
        }
        default: break;
        }
    }
    return true;
}

static bool emit_range(Build* b, int first, int end);

static bool emit_layer(Build* b, int index) {
    TexSet* t = b->t;
    const TexLayer* l = &t->layers[index];
    if (!l->visible || !((l->ch_on >> b->ch) & 1u)) return true;
    int blend = l->blend[b->ch];
    if (blend == TBM_DISABLE) return true;
    float opacity = l->opacity[b->ch];
    bool use_mask = l->has_mask && l->mask_on;
    TexProgram* pr = b->pr;
    if (l->type == TLT_FOLDER) {
        bool pass = blend == TBM_PASSTHROUGH;
        if (!emit(pr, TKO_GROUP_BEGIN, pass ? 1u : 0u, 0, 0, 0, 0, 0, 0)) return false;
        if (!emit_range(b, index + 1, texset_layer_end(t, index))) return false;
        if (use_mask && !emit_mask(b, l)) return false;
        return emit(pr, TKO_GROUP_END, pass ? TBM_NORMAL : (uint32_t)blend, use_mask ? 1u : 0u, pass ? 1u : 0u, opacity, 0, 0, 0);
    }
    const TexLayer* src = l;
    if (l->type == TLT_INSTANCE) {
        src = texset_layer_uid(b->p, l->instance_of, NULL);
        if (!src || src->type == TLT_INSTANCE || src->type == TLT_FOLDER) return true;
        use_mask = src->has_mask && src->mask_on;
    }
    if (!emit(pr, TKO_CONTENT_BEGIN, 0, 0, 0, 0, 0, 0, 0)) return false;
    if (!emit_content(b, src, src->content_count)) return false;
    if (use_mask && !emit_mask(b, src)) return false;
    if (blend == TBM_PASSTHROUGH) blend = TBM_NORMAL;
    return emit(pr, TKO_LAYER, (uint32_t)blend, use_mask ? 1u : 0u, 0, opacity, 0, 0, 0);
}

// Siblings of [first, end) bottom up (the outline lists the top first).
static bool emit_range(Build* b, int first, int end) {
    if (first >= end) return true;
    int depth = b->t->layers[first].depth;
    // the siblings' starts, top first
    int starts[4096], n = 0;
    for (int i = first; i < end && n < 4096; i++)
        if (b->t->layers[i].depth == depth) starts[n++] = i;
    for (int k = n - 1; k >= 0; k--)
        if (!emit_layer(b, starts[k])) return false;
    return true;
}

bool texcomp_program(Scene* s, TexProject* p, TexSet* t, int ch, TexProgram* out) {
    texprogram_free(out);
    const TexChannelDef* cd = texchannel_def(ch);
    Build b = { s, p, t, ch, cd->kind, out, 0 };
    out->kind = cd->kind;
    bool ok = emit(out, TKO_BASE, 0, 0, 0, cd->def[0], cd->kind == TCK_GRAY ? cd->def[0] : cd->def[1],
                   cd->kind == TCK_GRAY ? cd->def[0] : cd->def[2], 0) &&
              emit_range(&b, 0, t->layer_count);
    out->hash = program_hash(out);
    return ok;
}

bool texcomp_mask_program(Scene* s, TexProject* p, TexSet* t, int layer, TexProgram* out) {
    texprogram_free(out);
    Build b = { s, p, t, 0, TCK_GRAY, out, 0 };
    out->kind = TCK_GRAY;
    bool ok = emit(out, TKO_BASE, 0, 0, 0, 0, 0, 0, 0);
    if (ok && layer >= 0 && layer < t->layer_count) {
        const TexLayer* l = &t->layers[layer];
        ok = emit(out, TKO_CONTENT_BEGIN, 0, 0, 0, 0, 0, 0, 0) && emit(out, TKO_C_UNIFORM, TBM_NORMAL, 0, 0, 1, 1, 1, 1);
        if (ok && l->has_mask) ok = emit_mask(&b, l);
        ok = ok && emit(out, TKO_LAYER, TBM_NORMAL, l->has_mask ? 1u : 0u, 0, 1.0f, 0, 0, 0);
    }
    out->hash = program_hash(out);
    return ok;
}

// --- Running ------------------------------------------------------------------------------------------------------

void texcomp_run_texel(const TexProgram* pr, int tile, int x, int y, float out[4]) {
    TkCpu c = { pr->ops, pr->planes, pr->plane_count };
    const TkCpu* tkc = &c;
    TK4 r = tk_run(tkc, 0, x, y, tile, pr->kind);
    out[0] = r.x;
    out[1] = r.y;
    out[2] = r.z;
    out[3] = r.w;
}

typedef struct RunCtx {
    const TexProgram* pr;
    TexPlane* out;       // or
    float* dense;        // 4 floats per texel
    int width, height;
    int tile;            // -1: every tile (plane output)
    volatile int32_t const_blocks, blocks;
} RunCtx;

// The program reads only empty blocks here: every texel has the same value.
static bool block_constant(const TexProgram* pr, int tile, int bx, int by) {
    for (int i = 0; i < pr->plane_count; i++) {
        const TexPlane* p = pr->planes[i];
        if (!p) continue;
        int t = tile < p->tiles ? tile : p->tiles - 1;
        if (bx >= p->bw || by >= p->bh || p->blocks[(t * p->bh + by) * p->bw + bx]) return false;
    }
    return true;
}

static void run_block(void* arg, int index) {
    RunCtx* c = arg;
    int bw = (c->width + TEX_BLOCK - 1) / TEX_BLOCK, bh = (c->height + TEX_BLOCK - 1) / TEX_BLOCK, per = bw * bh;
    int tile = c->tile >= 0 ? c->tile : index / per, rem = index % per, by = rem / bw, bx = rem % bw;
    TkCpu ctx = { c->pr->ops, c->pr->planes, c->pr->plane_count };
    const TkCpu* tkc = &ctx;
    bool cst = block_constant(c->pr, tile, bx, by);
    TexBlock* ob = c->out ? c->out->blocks[index] : NULL;
    if (cst) {
        TK4 r = tk_run(tkc, 0, bx * TEX_BLOCK, by * TEX_BLOCK, tile, c->pr->kind);
        float v[4] = { r.x, r.y, r.z, 1.0f };
        if (ob) texblock_fill(ob, c->out->fmt, v);
        else
            for (int y = 0; y < TEX_BLOCK; y++)
                for (int x = 0; x < TEX_BLOCK; x++) {
                    int px = bx * TEX_BLOCK + x, py = by * TEX_BLOCK + y;
                    if (px >= c->width || py >= c->height) continue;
                    float* o = c->dense + ((size_t)py * c->width + px) * 4;
                    o[0] = r.x;
                    o[1] = r.y;
                    o[2] = r.z;
                    o[3] = r.w;
                }
        tl_atomic_add(&c->const_blocks, 1);
        return;
    }
    tl_atomic_add(&c->blocks, 1);
    for (int y = 0; y < TEX_BLOCK; y++)
        for (int x = 0; x < TEX_BLOCK; x++) {
            int px = bx * TEX_BLOCK + x, py = by * TEX_BLOCK + y;
            if (px >= c->width || py >= c->height) continue;
            TK4 r = tk_run(tkc, 0, px, py, tile, c->pr->kind);
            if (ob) {
                float v[4] = { r.x, r.y, r.z, 1.0f };
                texblock_store(ob, c->out->fmt, y * TEX_BLOCK + x, v);
            } else {
                float* o = c->dense + ((size_t)py * c->width + px) * 4;
                o[0] = r.x;
                o[1] = r.y;
                o[2] = r.z;
                o[3] = r.w;
            }
        }
}

bool texcomp_run_dense(const TexProgram* pr, int width, int height, int tile, float* out) {
    RunCtx c = { pr, NULL, out, width, height, tile, 0, 0 };
    int bw = (width + TEX_BLOCK - 1) / TEX_BLOCK, bh = (height + TEX_BLOCK - 1) / TEX_BLOCK;
    tl_parallel_for(bw * bh, run_block, &c);
    return true;
}

static Result* result_slot(TexRuntime* rt, uint32_t set, int ch) {
    for (int i = 0; i < rt->nresults; i++)
        if (rt->results[i].set == set && rt->results[i].ch == ch) return &rt->results[i];
    if (!grow((void**)&rt->results, &rt->cresults, rt->nresults + 1, sizeof *rt->results)) return NULL;
    Result* r = &rt->results[rt->nresults++];
    memset(r, 0, sizeof *r);
    r->set = set;
    r->ch = ch;
    return r;
}

const TexPlane* texcomp_channel(Scene* s, TexProject* p, TexSet* t, int ch) {
    TexRuntime* rt = texcomp_runtime(texpaint_data(s));
    if (!rt || ch < 0 || ch >= TCH_COUNT) return NULL;
    TexProgram pr;
    texprogram_init(&pr);
    if (!texcomp_program(s, p, t, ch, &pr)) {
        texprogram_free(&pr);
        return NULL;
    }
    uint64_t key = fnv(pr.hash, &t->width, sizeof t->width);
    key = fnv(key, &t->height, sizeof t->height);
    key = fnv(key, &t->ch[ch].format, sizeof t->ch[ch].format);
    key = fnv(key, &t->tile_count, sizeof t->tile_count);
    Result* r = result_slot(rt, t->uid, ch);
    if (!r) {
        texprogram_free(&pr);
        return NULL;
    }
    r->seen = true;
    if (r->plane && r->key == key) {
        texprogram_free(&pr);
        return r->plane;
    }
    double t0 = tl_time_seconds();
    texplane_free(r->plane);
    float def[4] = { 0, 0, 0, 1 };
    int fmt = texformat_8bit(t->ch[ch].format) ? TPF_RGBA8 : TPF_RGBA16F;
    r->plane = texplane_create(fmt, t->width, t->height, t->tile_count, def);
    if (!r->plane || !alloc_blocks(r->plane, NULL)) {
        texplane_free(r->plane);
        r->plane = NULL;
        texprogram_free(&pr);
        return NULL;
    }
    RunCtx c = { &pr, r->plane, NULL, t->width, t->height, -1, 0, 0 };
    tl_parallel_for(r->plane->bw * r->plane->bh * r->plane->tiles, run_block, &c);
    r->key = key;
    texprogram_free(&pr);
    texcomp_last_ms = (tl_time_seconds() - t0) * 1000.0;
    texcomp_last_blocks = c.blocks;
    texcomp_last_const_blocks = c.const_blocks;
    return r->plane;
}

typedef struct NormCtx {
    const TexPlane* normal; // may be NULL (flat)
    const TexPlane* height;
    TexPlane* out;
    float k;
} NormCtx;

static float height_at(const TexPlane* h, int tile, int x, int y) {
    // repeat across the texture's edges (Substance's height to normal is in texture space)
    x %= h->width;
    y %= h->height;
    if (x < 0) x += h->width;
    if (y < 0) y += h->height;
    float v[4];
    texplane_fetch(h, tile, x, y, v);
    return v[0];
}

static void norm_block(void* arg, int index) {
    NormCtx* c = arg;
    TexPlane* o = c->out;
    int per = o->bw * o->bh, tile = index / per, rem = index % per, by = rem / o->bw, bx = rem % o->bw;
    TexBlock* ob = o->blocks[index];
    for (int y = 0; y < TEX_BLOCK; y++)
        for (int x = 0; x < TEX_BLOCK; x++) {
            int px = bx * TEX_BLOCK + x, py = by * TEX_BLOCK + y;
            float n[4] = { 0.5f, 0.5f, 1.0f, 1.0f };
            if (c->normal) texplane_fetch(c->normal, tile, px, py, n);
            if (c->height) {
                float hl = height_at(c->height, tile, px - 1, py), hr = height_at(c->height, tile, px + 1, py);
                float hd = height_at(c->height, tile, px, py - 1), hu = height_at(c->height, tile, px, py + 1);
                vec3 hn = tk_height_normal(hl, hr, hd, hu, c->k);
                vec3 r = tk_normal_whiteout(v3(n[0], n[1], n[2]), hn);
                n[0] = r.x;
                n[1] = r.y;
                n[2] = r.z;
            }
            n[3] = 1.0f;
            texblock_store(ob, o->fmt, y * TEX_BLOCK + x, n);
        }
}

const TexPlane* texcomp_normal_final(Scene* s, TexProject* p, TexSet* t) {
    TexRuntime* rt = texcomp_runtime(texpaint_data(s));
    if (!rt) return NULL;
    const TexPlane* n = t->ch[TCH_NORMAL].on ? texcomp_channel(s, p, t, TCH_NORMAL) : NULL;
    const TexPlane* h = t->ch[TCH_HEIGHT].on ? texcomp_channel(s, p, t, TCH_HEIGHT) : NULL;
    if (!h) return n;
    // keyed by the channel results' own keys: a channel's plane is made again when it changes, so its address and
    // revision can repeat (a freed plane's address reused) while the texels differ
    const Result* rn = n ? result_slot(rt, t->uid, TCH_NORMAL) : NULL;
    const Result* rh = result_slot(rt, t->uid, TCH_HEIGHT);
    uint64_t key = FNV0, kn = rn ? rn->key : 0, kh = rh ? rh->key : 0;
    key = fnv(key, &kn, sizeof kn);
    key = fnv(key, &kh, sizeof kh);
    key = fnv(key, &t->height_strength, sizeof t->height_strength);
    Result* r = result_slot(rt, t->uid, TCH_COUNT);
    if (!r) return n;
    r->seen = true;
    if (r->plane && r->key == key) return r->plane;
    texplane_free(r->plane);
    float def[4] = { 0.5f, 0.5f, 1.0f, 1.0f };
    r->plane = texplane_create(TPF_RGBA16F, t->width, t->height, t->tile_count, def);
    if (!r->plane || !alloc_blocks(r->plane, NULL)) {
        texplane_free(r->plane);
        r->plane = NULL;
        return n;
    }
    NormCtx c = { n, h, r->plane, t->height_strength * (float)t->width / 256.0f };
    tl_parallel_for(r->plane->bw * r->plane->bh * r->plane->tiles, norm_block, &c);
    r->key = key;
    return r->plane;
}

uint8_t* texcomp_channel_rgba8(Scene* s, TexProject* p, TexSet* t, int ch, int tile, int* w, int* h) {
    const TexPlane* pl = ch == TCH_NORMAL ? texcomp_normal_final(s, p, t) : texcomp_channel(s, p, t, ch);
    *w = t->width;
    *h = t->height;
    uint8_t* out = malloc((size_t)t->width * t->height * 4);
    if (!out) return NULL;
    const TexChannelDef* d = texchannel_def(ch);
    for (int y = 0; y < t->height; y++) {
        uint8_t* row = out + (size_t)(t->height - 1 - y) * t->width * 4; // top row first
        for (int x = 0; x < t->width; x++) {
            float v[4] = { d->def[0], d->def[1], d->def[2], 1.0f };
            if (pl) texplane_fetch(pl, tile, x, y, v);
            for (int k = 0; k < 3; k++) {
                float f = v[k] < 0 ? 0 : v[k] > 1 ? 1 : v[k];
                row[4 * x + k] = (uint8_t)(f * 255.0f + 0.5f);
            }
            row[4 * x + 3] = 255;
        }
    }
    return out;
}

bool texcomp_channel_float(Scene* s, TexProject* p, TexSet* t, int ch, int tile, TexImage* out) {
    const TexPlane* pl = ch == TCH_NORMAL ? texcomp_normal_final(s, p, t) : texcomp_channel(s, p, t, ch);
    int nc = texchannel_def(ch)->kind == TCK_GRAY ? 1 : 3;
    if (!teximage_alloc(out, t->width, t->height, nc)) return false;
    const TexChannelDef* d = texchannel_def(ch);
    for (int y = 0; y < t->height; y++)
        for (int x = 0; x < t->width; x++) {
            float v[4] = { d->def[0], d->def[1], d->def[2], 1.0f };
            if (pl) texplane_fetch(pl, tile, x, y, v);
            float* o = out->data + ((size_t)y * t->width + x) * nc;
            for (int k = 0; k < nc; k++) o[k] = v[k];
        }
    return true;
}

// --- Housekeeping -------------------------------------------------------------------------------------------------

static bool effect_exists(TexPaintData* d, uint32_t uid) {
    for (int i = 0; i < d->count; i++)
        for (int s = 0; s < d->projects[i].set_count; s++) {
            const TexSet* t = &d->projects[i].sets[s];
            for (int l = 0; l < t->layer_count; l++) {
                for (int e = 0; e < t->layers[l].content_count; e++)
                    if (t->layers[l].content[e].uid == uid) return true;
                for (int e = 0; e < t->layers[l].mask_count; e++)
                    if (t->layers[l].mask[e].uid == uid) return true;
            }
        }
    return false;
}

static bool set_exists(TexPaintData* d, uint32_t uid) {
    for (int i = 0; i < d->count; i++)
        for (int s = 0; s < d->projects[i].set_count; s++)
            if (d->projects[i].sets[s].uid == uid) return true;
    return false;
}

void texcomp_gc(Scene* s) {
    TexPaintData* d = s->tex;
    if (!d || !d->rt) return;
    TexRuntime* rt = d->rt;
    int k = 0;
    for (int i = 0; i < rt->nderived; i++) {
        if (effect_exists(d, rt->derived[i].uid)) rt->derived[k++] = rt->derived[i];
        else texplane_free(rt->derived[i].plane);
    }
    rt->nderived = k;
    k = 0;
    for (int i = 0; i < rt->nresults; i++) {
        if (set_exists(d, rt->results[i].set)) rt->results[k++] = rt->results[i];
        else texplane_free(rt->results[i].plane);
    }
    rt->nresults = k;
    k = 0;
    for (int i = 0; i < rt->npos; i++) {
        if (set_exists(d, rt->pos[i].set)) rt->pos[k++] = rt->pos[i];
        else texposmap_free(rt->pos[i].pm);
    }
    rt->npos = k;
    k = 0;
    for (int i = 0; i < rt->ngeo; i++) {
        if (set_exists(d, rt->geo[i].set)) rt->geo[k++] = rt->geo[i];
        else meshmaps_free(&rt->geo[i].maps);
    }
    rt->ngeo = k;
    // procedural images: keep the ones used since the last collection
    k = 0;
    for (int i = 0; i < rt->nprocs; i++) {
        if (rt->procs[i].seen || rt->nprocs < 64) {
            rt->procs[i].seen = false;
            rt->procs[k++] = rt->procs[i];
        } else {
            teximage_free(&rt->procs[i].im);
        }
    }
    rt->nprocs = k;
}

void texcomp_stats(Scene* s, int* derived, int* results, size_t* bytes) {
    TexRuntime* rt = s->tex ? s->tex->rt : NULL;
    size_t b = 0;
    if (rt) {
        for (int i = 0; i < rt->nderived; i++) b += texplane_bytes(rt->derived[i].plane, false);
        for (int i = 0; i < rt->nresults; i++) b += texplane_bytes(rt->results[i].plane, false);
    }
    if (derived) *derived = rt ? rt->nderived : 0;
    if (results) *results = rt ? rt->nresults : 0;
    if (bytes) *bytes = b;
}

const TexPlane* texcomp_fill_plane(Scene* s, TexProject* p, TexSet* t, const TexFill* fill, uint32_t uid, int ch) {
    TexEffect e;
    memset(&e, 0, sizeof e);
    e.uid = uid;
    e.type = TFX_FILL;
    e.on = true;
    e.opacity = 1.0f;
    e.fill = *fill;
    return derive_fill(s, p, t, &e, ch, false);
}

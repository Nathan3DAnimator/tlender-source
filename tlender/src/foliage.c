// Foliage (foliage.h): plant generator, detected skeletons, the rod simulation, deformation, breaking, cache.
#include "foliage.h"

#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "destruction.h"
#include "i18n.h"
#include "material.h"
#include "mesh.h"
#include "physics.h"
#include "platform.h"
#include "rigidbody.h"
#include "scene.h"
#include "sim.h"
#include "tasks.h"

#define FOL_PI 3.14159265358979f
#define FOL_LEAF_BIT 0x80000000u

// --- Settings ------------------------------------------------------------------------------------------------------

void foliage_gen_defaults(FoliageGen* g, int shape) {
    memset(g, 0, sizeof *g);
    g->shape = (uint8_t)shape;
    g->height = 6.0f;
    g->radius = 0.18f;
    g->levels = 3;
    g->branches = 5;
    g->branch_angle = 0.75f;
    g->length_ratio = 0.55f;
    g->taper = 0.45f;
    g->gnarl = 0.25f;
    g->upward = 0.25f;
    g->segments = 6;
    g->sides = 8;
    g->leaves = 8;
    g->leaf_size = 0.16f;
    g->leaf_aspect = 0.55f;
    g->area = 2.0f;
    g->count = 400;
    switch (shape) {
    case PLANT_BUSH:
        g->height = 1.2f, g->radius = 0.025f, g->levels = 2, g->branches = 4, g->segments = 4, g->sides = 5, g->leaves = 10;
        g->leaf_size = 0.09f, g->area = 0.4f, g->count = 7, g->branch_angle = 0.6f, g->upward = 0.35f;
        break;
    case PLANT_GRASS:
        g->height = 0.35f, g->radius = 0.004f, g->levels = 0, g->segments = 3, g->sides = 2, g->leaves = 0, g->gnarl = 0.4f;
        g->area = 2.0f, g->count = 400, g->leaf_size = 0.0f;
        break;
    default: break;
    }
}

void foliage_phys_defaults(FoliagePhys* p, int shape) {
    memset(p, 0, sizeof *p);
    p->stiffness = shape == PLANT_GRASS ? 0.4f : 0.05f;
    p->elasticity = shape == PLANT_GRASS ? 3.0f : 10.0f;
    p->damping = 0.12f;
    p->density = shape == PLANT_GRASS ? 400.0f : 700.0f;
    p->leaf_density = 0.25f;
    p->drag = 1.0f;
    p->gust = 0.6f;
    p->gust_freq = 0.25f;
    p->flutter = 0.5f;
    p->flutter_freq = 3.0f;
    p->collide = true;
    p->strength = 40.0f;
    p->leaf_hold = 2.0f;
    p->substeps = 4;
}

const char* foliage_shape_name(int shape) {
    static const char* const n[PLANT_SHAPE_COUNT] = { N_("Árvore"), N_("Arbusto"), N_("Grama"), N_("Malha") };
    return shape >= 0 && shape < PLANT_SHAPE_COUNT ? n[shape] : "";
}

typedef struct LParam {
    const char* name;
    char type; // f float, i int, b bool, u uint8
    size_t off;
} LParam;

#define GG(n, t, f) { n, t, offsetof(FoliageGen, f) }
static const LParam GENP[] = {
    GG("shape", 'u', shape), GG("seed", 'i', seed), GG("height", 'f', height), GG("radius", 'f', radius), GG("levels", 'i', levels),
    GG("branches", 'i', branches), GG("branch_angle", 'f', branch_angle), GG("length_ratio", 'f', length_ratio),
    GG("taper", 'f', taper), GG("gnarl", 'f', gnarl), GG("upward", 'f', upward), GG("segments", 'i', segments),
    GG("sides", 'i', sides), GG("leaves", 'i', leaves), GG("leaf_size", 'f', leaf_size), GG("leaf_aspect", 'f', leaf_aspect),
    GG("area", 'f', area), GG("count", 'i', count),
};
#undef GG
#define PP(n, t, f) { n, t, offsetof(FoliagePhys, f) }
static const LParam PHYSP[] = {
    PP("stiffness", 'f', stiffness), PP("elasticity", 'f', elasticity), PP("damping", 'f', damping), PP("density", 'f', density),
    PP("leaf_density", 'f', leaf_density), PP("drag", 'f', drag), PP("gust", 'f', gust), PP("gust_freq", 'f', gust_freq),
    PP("flutter", 'f', flutter), PP("flutter_freq", 'f', flutter_freq), PP("collide", 'b', collide), PP("breakable", 'b', breakable),
    PP("strength", 'f', strength), PP("leaf_hold", 'f', leaf_hold), PP("hit_impulse", 'f', hit_impulse), PP("substeps", 'i', substeps),
    PP("lod_distance", 'f', lod_distance),
};
#undef PP

static int params_write(const void* st, const LParam* tab, size_t n, char* out, int cap) {
    int w = 0;
    if (cap > 0) out[0] = 0;
    for (size_t i = 0; i < n; i++) {
        const char* b = (const char*)st + tab[i].off;
        char val[48];
        switch (tab[i].type) {
        case 'f': snprintf(val, sizeof val, "%.9g", *(const float*)b); break;
        case 'i': snprintf(val, sizeof val, "%d", *(const int*)b); break;
        case 'b': snprintf(val, sizeof val, "%d", *(const bool*)b ? 1 : 0); break;
        default: snprintf(val, sizeof val, "%d", *(const uint8_t*)b); break;
        }
        int k = snprintf(out + w, cap > w ? (size_t)(cap - w) : 0, "%s%s=%s", w ? ";" : "", tab[i].name, val);
        if (k > 0) w += k;
    }
    return w;
}

static void params_read(void* st, const LParam* tab, size_t n, const char* list) {
    const char* s = list;
    while (s && *s) {
        const char* e = strchr(s, ';');
        size_t len = e ? (size_t)(e - s) : strlen(s);
        char item[128];
        if (len >= sizeof item) len = sizeof item - 1;
        memcpy(item, s, len);
        item[len] = 0;
        char* eq = strchr(item, '=');
        if (eq) {
            *eq = 0;
            for (size_t i = 0; i < n; i++) {
                if (strcmp(tab[i].name, item) != 0) continue;
                char* b = (char*)st + tab[i].off;
                switch (tab[i].type) {
                case 'f': *(float*)b = (float)atof(eq + 1); break;
                case 'i': *(int*)b = atoi(eq + 1); break;
                case 'b': *(bool*)b = atoi(eq + 1) != 0; break;
                default: *(uint8_t*)b = (uint8_t)atoi(eq + 1); break;
                }
            }
        }
        s = e ? e + 1 : NULL;
    }
}

int foliage_gen_params(const FoliageGen* g, char* out, int cap) { return params_write(g, GENP, sizeof GENP / sizeof *GENP, out, cap); }
void foliage_gen_set_params(FoliageGen* g, const char* list) { params_read(g, GENP, sizeof GENP / sizeof *GENP, list); }
int foliage_phys_params(const FoliagePhys* p, char* out, int cap) { return params_write(p, PHYSP, sizeof PHYSP / sizeof *PHYSP, out, cap); }
void foliage_phys_set_params(FoliagePhys* p, const char* list) { params_read(p, PHYSP, sizeof PHYSP / sizeof *PHYSP, list); }

// --- Data ----------------------------------------------------------------------------------------------------------

static void plant_free(FoliagePlant* p) {
    free(p->seg);
    free(p->leaf);
    free(p->bind);
    p->seg = NULL;
    p->leaf = NULL;
    p->bind = NULL;
    p->seg_count = p->leaf_count = 0;
    p->bind_count = 0;
}

static void fol_runtime_free(struct FoliageRuntime* rt);

FoliageData* foliage_data(Scene* s) {
    if (!s->foliage) s->foliage = calloc(1, sizeof *s->foliage);
    return s->foliage;
}

void foliage_data_free(FoliageData* d) {
    if (!d) return;
    for (int i = 0; i < d->count; i++) plant_free(&d->items[i]);
    free(d->items);
    fol_runtime_free(d->rt);
    free(d);
}

static bool plant_copy(FoliagePlant* dst, const FoliagePlant* src) {
    *dst = *src;
    dst->seg = src->seg_count ? malloc((size_t)src->seg_count * sizeof *dst->seg) : NULL;
    dst->leaf = src->leaf_count ? malloc((size_t)src->leaf_count * sizeof *dst->leaf) : NULL;
    dst->bind = src->bind_count ? malloc((size_t)src->bind_count * sizeof *dst->bind) : NULL;
    if ((src->seg_count && !dst->seg) || (src->leaf_count && !dst->leaf) || (src->bind_count && !dst->bind)) {
        plant_free(dst);
        return false;
    }
    if (dst->seg) memcpy(dst->seg, src->seg, (size_t)src->seg_count * sizeof *dst->seg);
    if (dst->leaf) memcpy(dst->leaf, src->leaf, (size_t)src->leaf_count * sizeof *dst->leaf);
    if (dst->bind) memcpy(dst->bind, src->bind, (size_t)src->bind_count * sizeof *dst->bind);
    return true;
}

FoliageData* foliage_data_copy(const FoliageData* d) {
    if (!d) return NULL;
    FoliageData* c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->revision = d->revision;
    c->items = d->count ? calloc((size_t)d->count, sizeof *c->items) : NULL;
    for (int i = 0; c->items && i < d->count; i++)
        if (plant_copy(&c->items[c->count], &d->items[i])) c->count++;
    c->cap = c->count;
    return c;
}

static int find_object(const Scene* s, const char* name) {
    if (!name[0]) return -1;
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

int foliage_find(const Scene* s, int object) {
    const FoliageData* d = s->foliage;
    if (!d || object < 0 || object >= s->object_count) return -1;
    for (int i = 0; i < d->count; i++)
        if (strcmp(d->items[i].object, s->objects[object].name) == 0) return i;
    return -1;
}

const FoliagePlant* foliage_get(const Scene* s, int index) {
    const FoliageData* d = s->foliage;
    return d && index >= 0 && index < d->count ? &d->items[index] : NULL;
}
FoliagePlant* foliage_get_mut(Scene* s, int index) {
    FoliageData* d = s->foliage;
    return d && index >= 0 && index < d->count ? &d->items[index] : NULL;
}

void foliage_object_renamed(Scene* s, const char* old_name, const char* new_name) {
    FoliageData* d = s->foliage;
    if (!d) return;
    for (int i = 0; i < d->count; i++) {
        if (strcmp(d->items[i].object, old_name) == 0) snprintf(d->items[i].object, sizeof d->items[i].object, "%s", new_name);
        if (strcmp(d->items[i].trunk_object, old_name) == 0)
            snprintf(d->items[i].trunk_object, sizeof d->items[i].trunk_object, "%s", new_name);
    }
}

// --- Generator -----------------------------------------------------------------------------------------------------

static uint32_t hash_u32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
static float rnd(uint32_t* st) {
    *st = hash_u32(*st + 0x9E3779B9u);
    return (float)(*st >> 8) * (1.0f / 16777216.0f);
}

typedef struct GenBuf {
    FolSegment* seg;
    int nseg, cseg;
    FolLeaf* leaf;
    int nleaf, cleaf;
    int max_seg, max_leaf;
} GenBuf;

static int gen_seg(GenBuf* b, vec3 head, vec3 dir, float len, float r0, float r1, int parent, int level) {
    if (b->nseg >= b->max_seg) return -1;
    if (b->nseg == b->cseg) {
        int c = b->cseg ? b->cseg * 2 : 256;
        FolSegment* n = realloc(b->seg, (size_t)c * sizeof *n);
        if (!n) return -1;
        b->seg = n;
        b->cseg = c;
    }
    FolSegment* s = &b->seg[b->nseg];
    s->head = head;
    s->dir = v3_norm(dir);
    s->length = len;
    s->r0 = r0;
    s->r1 = r1;
    s->parent = parent;
    s->level = level;
    return b->nseg++;
}

static void gen_leaf(GenBuf* b, int seg, vec3 pos, vec3 axis, vec3 normal, float size, float phase) {
    if (b->nleaf >= b->max_leaf) return;
    if (b->nleaf == b->cleaf) {
        int c = b->cleaf ? b->cleaf * 2 : 512;
        FolLeaf* n = realloc(b->leaf, (size_t)c * sizeof *n);
        if (!n) return;
        b->leaf = n;
        b->cleaf = c;
    }
    FolLeaf* l = &b->leaf[b->nleaf++];
    l->segment = seg;
    l->pos = pos;
    l->axis = v3_norm(axis);
    l->normal = v3_norm(normal);
    l->size = size;
    l->phase = phase;
}

static vec3 any_perp(vec3 d) {
    vec3 a = fabsf(d.z) < 0.9f ? v3(0, 0, 1) : v3(1, 0, 0);
    return v3_norm(v3_cross(d, a));
}

static vec3 rotate_axis(vec3 v, vec3 axis, float ang) {
    float q[4];
    quat_from_axis_angle(axis, ang, q);
    mat4 m = mat4_from_quat(q);
    return mat4_mul_dir(m, v);
}

// A branch: a chain of segments from head along dir; children spawned along it; leaves on the last level.
static void gen_branch(GenBuf* b, const FoliageGen* g, uint32_t* st, vec3 head, vec3 dir, float len, float r0, int parent, int level,
                       int max_level) {
    int nseg = g->segments - level * 2 > 2 ? g->segments - level * 2 : 2;
    if (g->shape == PLANT_GRASS) nseg = g->segments > 1 ? g->segments : 2;
    float seglen = len / nseg;
    float rt = r0 * (g->taper > 0.05f ? g->taper : 0.05f);
    vec3 p = head, d = v3_norm(dir);
    int prev = parent;
    int* chain = malloc((size_t)nseg * sizeof *chain);
    if (!chain) return;
    for (int k = 0; k < nseg; k++) {
        float t0 = (float)k / nseg, t1 = (float)(k + 1) / nseg;
        // crooked: a small random turn per segment, a pull up for branches (gravitropism)
        if (k > 0) {
            vec3 ax = any_perp(d);
            ax = rotate_axis(ax, d, rnd(st) * 2.0f * FOL_PI);
            d = rotate_axis(d, ax, (rnd(st) - 0.5f) * g->gnarl * 0.8f);
            if (level > 0) d = v3_norm(v3_add(d, v3(0, 0, g->upward * 0.35f)));
        }
        float a = r0 + (rt - r0) * t0, c = r0 + (rt - r0) * t1;
        int si = gen_seg(b, p, d, seglen, a, c, prev, level);
        if (si < 0) break;
        chain[k] = si;
        prev = si;
        p = v3_add(p, v3_scale(d, seglen));
    }
    // children
    if (level < max_level) {
        int nb = g->branches - level > 2 ? g->branches - level : 2;
        if (level == 0 && g->shape == PLANT_TREE) nb = g->branches + 1;
        for (int c = 0; c < nb; c++) {
            float t = level == 0 ? 0.35f + 0.6f * ((float)c + rnd(st) * 0.6f) / nb : 0.2f + 0.75f * ((float)c + rnd(st)) / nb;
            int k = (int)(t * nseg);
            if (k >= nseg) k = nseg - 1;
            int ps = chain[k];
            if (ps < 0 || ps >= b->nseg) continue;
            const FolSegment* pseg = &b->seg[ps];
            float tt = t * nseg - k;
            vec3 at = v3_add(pseg->head, v3_scale(pseg->dir, pseg->length * tt));
            float azim = (float)c * 2.39996323f + rnd(st) * 0.5f; // golden angle around the parent
            vec3 side = rotate_axis(any_perp(pseg->dir), pseg->dir, azim);
            float ang = g->branch_angle * (0.8f + 0.4f * rnd(st));
            vec3 cd = v3_norm(v3_add(v3_scale(pseg->dir, cosf(ang)), v3_scale(side, sinf(ang))));
            cd = v3_norm(v3_add(cd, v3(0, 0, g->upward * 0.5f)));
            float clen = len * g->length_ratio * (1.0f - 0.45f * t) * (0.85f + 0.3f * rnd(st));
            float cr = pseg->r0 + (pseg->r1 - pseg->r0) * tt;
            gen_branch(b, g, st, at, cd, clen, cr * 0.7f, ps, level + 1, max_level);
        }
    }
    // leaves on the twigs
    if (level == max_level && g->leaves > 0 && g->leaf_size > 0.0f) {
        for (int l = 0; l < g->leaves; l++) {
            float t = 0.25f + 0.75f * ((float)l + rnd(st)) / g->leaves;
            int k = (int)(t * nseg);
            if (k >= nseg) k = nseg - 1;
            int ps = chain[k];
            if (ps < 0 || ps >= b->nseg) continue;
            const FolSegment* pseg = &b->seg[ps];
            float tt = t * nseg - k;
            vec3 at = v3_add(pseg->head, v3_scale(pseg->dir, pseg->length * tt));
            vec3 side = rotate_axis(any_perp(pseg->dir), pseg->dir, (float)l * 2.39996323f + rnd(st));
            vec3 ax = v3_norm(v3_add(v3_scale(side, 0.8f), v3_add(v3_scale(pseg->dir, 0.4f), v3(0, 0, -0.2f))));
            vec3 nrm = v3_norm(v3_cross(ax, v3_cross(v3(0, 0, 1), ax)));
            if (v3_len(nrm) < 0.1f) nrm = any_perp(ax);
            float sz = g->leaf_size * (0.75f + 0.5f * rnd(st));
            gen_leaf(b, ps, v3_add(at, v3_scale(ax, sz * 0.5f)), ax, nrm, sz, rnd(st) * 2.0f * FOL_PI);
        }
    }
    free(chain);
}

// Segments and leaves of a generated plant (parents before children).
static void generate(const FoliageGen* g, GenBuf* b) {
    memset(b, 0, sizeof *b);
    b->max_seg = 200000;
    b->max_leaf = 400000;
    uint32_t st = hash_u32((uint32_t)g->seed * 7919u + 17u);
    if (g->shape == PLANT_GRASS) {
        int n = g->count > 0 ? g->count : 1;
        for (int i = 0; i < n; i++) {
            float x = (rnd(&st) - 0.5f) * g->area, y = (rnd(&st) - 0.5f) * g->area;
            vec3 d = v3_norm(v3((rnd(&st) - 0.5f) * 0.5f, (rnd(&st) - 0.5f) * 0.5f, 1.0f));
            float h = g->height * (0.6f + 0.8f * rnd(&st));
            gen_branch(b, g, &st, v3(x, y, 0), d, h, g->radius * (0.7f + 0.6f * rnd(&st)), -1, 0, 0);
        }
        return;
    }
    if (g->shape == PLANT_BUSH) {
        int n = g->count > 0 ? g->count : 1;
        for (int i = 0; i < n; i++) {
            float a = (float)i * 2.39996323f + rnd(&st);
            float r = g->area * 0.5f * sqrtf(rnd(&st));
            vec3 at = v3(cosf(a) * r * 0.3f, sinf(a) * r * 0.3f, 0);
            vec3 d = v3_norm(v3(cosf(a) * (0.3f + r), sinf(a) * (0.3f + r), 1.0f));
            gen_branch(b, g, &st, at, d, g->height * (0.7f + 0.5f * rnd(&st)), g->radius, -1, 0, g->levels > 0 ? g->levels - 1 : 0);
        }
        return;
    }
    gen_branch(b, g, &st, v3(0, 0, 0), v3(0, 0, 1), g->height, g->radius, -1, 0, g->levels);
}

// The plant's mesh: tubes along the chains (rings at each joint), leaf cards; bind = segment / leaf of each vertex.
static bool build_mesh(Mesh* m, const FolSegment* seg, int nseg, const FolLeaf* leaf, int nleaf, int sides, float aspect,
                       uint32_t** bind_out, uint32_t* nbind) {
    if (sides < 2) sides = 2;
    // a chain starts at a segment whose parent isn't its predecessor in a straight continuation
    uint32_t cap = (uint32_t)(nseg * (2 * sides + 2) + nleaf * 8 + 16); // a chain start has two rings and a tip
    uint32_t* bind = malloc(cap * sizeof *bind);
    if (!bind) return false;
    uint32_t nb = 0;
    uint8_t* has_child = calloc((size_t)(nseg ? nseg : 1), 1);
    int* cont = malloc((size_t)(nseg ? nseg : 1) * sizeof *cont); // the segment continuing this one (-1)
    if (!has_child || !cont) {
        free(bind);
        free(has_child);
        free(cont);
        return false;
    }
    for (int i = 0; i < nseg; i++) cont[i] = -1;
    for (int i = 0; i < nseg; i++) {
        int p = seg[i].parent;
        if (p < 0) continue;
        vec3 tip = v3_add(seg[p].head, v3_scale(seg[p].dir, seg[p].length));
        if (cont[p] < 0 && seg[i].level == seg[p].level && v3_len(v3_sub(tip, seg[i].head)) < 1e-4f * (seg[p].length + 1e-3f))
            cont[p] = i;
    }
    uint8_t* is_cont = calloc((size_t)(nseg ? nseg : 1), 1);
    for (int i = 0; is_cont && i < nseg; i++)
        if (cont[i] >= 0) is_cont[cont[i]] = 1;
    float ring_uv_v = 0.0f;
    for (int s0 = 0; is_cont && s0 < nseg; s0++) {
        if (is_cont[s0]) continue; // not a chain start
        // the chain
        vec3 side = any_perp(seg[s0].dir);
        uint32_t prev_ring = UINT32_MAX;
        int s = s0;
        ring_uv_v = 0.0f;
        while (s >= 0) {
            const FolSegment* q = &seg[s];
            vec3 sd = v3_norm(v3_cross(q->dir, side));
            side = v3_norm(v3_cross(sd, q->dir));
            for (int end = 0; end < 2; end++) {
                if (end == 0 && prev_ring != UINT32_MAX) continue; // the joint ring is the previous tip ring
                vec3 c = end ? v3_add(q->head, v3_scale(q->dir, q->length)) : q->head;
                float r = end ? q->r1 : q->r0;
                uint32_t ring = m->vert_count;
                for (int k = 0; k < sides; k++) {
                    float a = 2.0f * FOL_PI * k / sides;
                    vec3 off = v3_add(v3_scale(side, cosf(a) * r), v3_scale(sd, sinf(a) * r));
                    if (sides == 2) off = v3_scale(side, k ? r : -r); // grass: a flat blade
                    mesh_add_vert(m, v3_add(c, off));
                    if (nb < cap) bind[nb++] = (uint32_t)s;
                }
                if (prev_ring != UINT32_MAX) {
                    int nq = sides == 2 ? 1 : sides;
                    for (int k = 0; k < nq; k++) {
                        uint32_t a0 = prev_ring + (uint32_t)k, a1 = prev_ring + (uint32_t)((k + 1) % sides);
                        uint32_t b0 = ring + (uint32_t)k, b1 = ring + (uint32_t)((k + 1) % sides);
                        uint32_t f[4] = { a0, a1, b1, b0 };
                        float uv[4][2] = { { (float)k / sides, ring_uv_v }, { (float)(k + 1) / sides, ring_uv_v },
                                           { (float)(k + 1) / sides, ring_uv_v + 0.25f }, { (float)k / sides, ring_uv_v + 0.25f } };
                        mesh_add_face_uv(m, f, (const float(*)[2])uv, 4);
                        if (sides == 2) { // the back of the blade
                            uint32_t fb[4] = { a1, a0, b0, b1 };
                            mesh_add_face_uv(m, fb, (const float(*)[2])uv, 4);
                        }
                    }
                    ring_uv_v += 0.25f;
                }
                prev_ring = ring;
            }
            int next = cont[s];
            if (next < 0 && sides > 2) { // the tip: a point
                vec3 tip = v3_add(q->head, v3_scale(q->dir, q->length * 1.0001f));
                uint32_t t = mesh_add_vert(m, tip);
                if (nb < cap) bind[nb++] = (uint32_t)s;
                for (int k = 0; k < sides; k++) {
                    uint32_t f[3] = { prev_ring + (uint32_t)k, prev_ring + (uint32_t)((k + 1) % sides), t };
                    mesh_add_face(m, f, 3);
                }
            }
            s = next;
        }
    }
    // leaves: two sided cards from the stem point along the axis
    uint32_t leaf_start = m->vert_count;
    for (int l = 0; l < nleaf; l++) {
        const FolLeaf* f = &leaf[l];
        vec3 w = v3_scale(v3_norm(v3_cross(f->normal, f->axis)), f->size * aspect * 0.5f);
        vec3 base = v3_sub(f->pos, v3_scale(f->axis, f->size * 0.5f)), tip = v3_add(f->pos, v3_scale(f->axis, f->size * 0.5f));
        vec3 q[4] = { v3_sub(base, v3_scale(w, 0.3f)), v3_add(base, v3_scale(w, 0.3f)), v3_add(tip, w), v3_sub(tip, w) };
        static const float uv[4][2] = { { 0.4f, 0.0f }, { 0.6f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f } };
        for (int side = 0; side < 2; side++) {
            uint32_t v0 = m->vert_count;
            for (int k = 0; k < 4; k++) {
                mesh_add_vert(m, q[k]);
                if (nb < cap) bind[nb++] = FOL_LEAF_BIT | (uint32_t)l;
            }
            uint32_t fr[4] = { v0, v0 + 1, v0 + 2, v0 + 3 }, bk[4] = { v0 + 3, v0 + 2, v0 + 1, v0 };
            uint32_t* face = side ? bk : fr;
            float fuv[4][2];
            for (int k = 0; k < 4; k++) memcpy(fuv[k], uv[side ? 3 - k : k], sizeof fuv[k]);
            mesh_add_face_uv(m, face, (const float(*)[2])fuv, 4);
            m->face_mat[m->face_count - 1] = 1;
        }
    }
    (void)leaf_start;
    // smooth bark, flat leaves
    for (uint32_t f = 0; f < m->face_count; f++)
        if (m->face_mat[f] == 0) m->fflag[f] |= MESH_FACE_SMOOTH;
    mesh_rebuild(m);
    free(has_child);
    free(cont);
    free(is_cont);
    *bind_out = bind;
    *nbind = nb;
    return nb == m->vert_count;
}

static int plant_material(Scene* s, const char* name, float r, float g, float b, float rough) {
    for (int i = 0; i < s->material_count; i++)
        if (strcmp(s->materials[i].name, name) == 0) return i;
    int m = scene_add_material(s, name);
    if (m < 0) return -1;
    NodeTree* t = s->materials[m].tree;
    int p = t ? nodetree_surface_principled(t) : -1;
    if (p >= 0) {
        t->nodes[p].in[0][0] = r, t->nodes[p].in[0][1] = g, t->nodes[p].in[0][2] = b;
        t->nodes[p].in[2][0] = rough;
    }
    return m;
}

static int add_plant_record(Scene* s) {
    FoliageData* d = foliage_data(s);
    if (!d) return -1;
    if (d->count == d->cap) {
        int c = d->cap ? d->cap * 2 : 8;
        FoliagePlant* n = realloc(d->items, (size_t)c * sizeof *n);
        if (!n) return -1;
        d->items = n;
        d->cap = c;
    }
    memset(&d->items[d->count], 0, sizeof d->items[d->count]);
    return d->count++;
}

static bool plant_build(Scene* s, FoliagePlant* p, int object) {
    GenBuf b;
    generate(&p->gen, &b);
    Object* o = &s->objects[object];
    Mesh* m = &s->meshes[o->mesh];
    // the caller released the mesh's GPU buffers (renderer_release_mesh) when it had any
    int refc = m->refcount;
    mesh_free(m);
    mesh_reset(m);
    m->refcount = refc;
    uint32_t* bind = NULL;
    uint32_t nbind = 0;
    float aspect = p->gen.leaf_aspect > 0.05f ? p->gen.leaf_aspect : 0.5f;
    bool ok = build_mesh(m, b.seg, b.nseg, b.leaf, b.nleaf, p->gen.sides, aspect, &bind, &nbind);
    free(p->seg);
    free(p->leaf);
    free(p->bind);
    p->seg = b.seg;
    p->seg_count = b.nseg;
    p->leaf = b.leaf;
    p->leaf_count = b.nleaf;
    p->bind = bind;
    p->bind_count = nbind;
    m->gpu_dirty = true;
    s->foliage->revision++;
    return ok;
}

int foliage_add_plant(Scene* s, const FoliageGen* g, const FoliagePhys* ph, vec3 at) {
    int mi = scene_alloc_mesh(s);
    if (mi < 0) return -1;
    static const char* const names[PLANT_SHAPE_COUNT] = { "Árvore", "Arbusto", "Grama", "Planta" };
    int shape = g && g->shape < PLANT_SHAPE_COUNT ? g->shape : PLANT_TREE;
    Object* o = scene_new_object(s, OBJ_MESH, names[shape], at);
    if (!o) {
        s->meshes[mi].used = false;
        return -1;
    }
    int oi = (int)(o - s->objects);
    o->mesh = mi;
    s->meshes[mi].refcount = 1;
    int bark = plant_material(s, shape == PLANT_GRASS ? "Grama" : "Casca", shape == PLANT_GRASS ? 0.18f : 0.32f,
                              shape == PLANT_GRASS ? 0.42f : 0.22f, shape == PLANT_GRASS ? 0.08f : 0.13f, 0.85f);
    int leafm = plant_material(s, "Folha", 0.16f, 0.42f, 0.09f, 0.6f);
    s->objects[oi].mat_slots[0] = bark;
    s->objects[oi].mat_slots[1] = leafm;
    s->objects[oi].slot_count = 2;
    int pi = add_plant_record(s);
    if (pi < 0) return -1;
    FoliagePlant* p = &s->foliage->items[pi];
    if (g) p->gen = *g;
    else foliage_gen_defaults(&p->gen, PLANT_TREE);
    if (ph) p->phys = *ph;
    else foliage_phys_defaults(&p->phys, p->gen.shape);
    snprintf(p->object, sizeof p->object, "%s", s->objects[oi].name);
    plant_build(s, p, oi);
    return oi;
}

bool foliage_regenerate(Scene* s, int index) {
    FoliagePlant* p = foliage_get_mut(s, index);
    if (!p || p->gen.shape == PLANT_MESH) return false;
    int o = find_object(s, p->object);
    if (o < 0 || s->objects[o].mesh < 0) return false;
    bool ok = plant_build(s, p, o);
    if (s->foliage->rt) {
        fol_runtime_free(s->foliage->rt);
        s->foliage->rt = NULL;
    }
    return ok;
}

// --- Detected skeleton (a mesh made into a plant) -------------------------------------------------------------------

int foliage_make_plant(Scene* s, int object, const FoliagePhys* ph, float band) {
    if (object < 0 || object >= s->object_count || s->objects[object].type != OBJ_MESH || s->objects[object].mesh < 0) return -1;
    if (foliage_find(s, object) >= 0) return foliage_find(s, object);
    const Mesh* m = &s->meshes[s->objects[object].mesh];
    uint32_t nv = m->vert_count;
    if (nv < 3 || !m->edge_count) return -1;
    float zmin = FLT_MAX, zmax = -FLT_MAX;
    for (uint32_t i = 0; i < nv; i++) {
        if (m->co[i].z < zmin) zmin = m->co[i].z;
        if (m->co[i].z > zmax) zmax = m->co[i].z;
    }
    float h = zmax - zmin;
    if (h <= 1e-6f) return -1;
    if (band <= 0.0f) band = h / 8.0f;
    // geodesic distance from the lowest part (the vertices within 2% of the bottom) along the edges (Dijkstra)
    uint32_t* estart = calloc(nv + 1, sizeof *estart);
    uint32_t* eadj = malloc((size_t)m->edge_count * 2 * sizeof *eadj);
    float* dist = malloc(nv * sizeof *dist);
    uint8_t* done = calloc(nv, 1);
    uint32_t* heap = malloc(((size_t)m->edge_count * 2 + nv) * sizeof *heap);
    float* hkey = malloc(((size_t)m->edge_count * 2 + nv) * sizeof *hkey);
    if (!estart || !eadj || !dist || !done || !heap || !hkey) {
        free(estart), free(eadj), free(dist), free(done), free(heap), free(hkey);
        return -1;
    }
    for (uint32_t e = 0; e < m->edge_count; e++) {
        estart[m->edges[e][0] + 1]++;
        estart[m->edges[e][1] + 1]++;
    }
    for (uint32_t i = 0; i < nv; i++) estart[i + 1] += estart[i];
    uint32_t* fill = malloc(nv * sizeof *fill);
    memcpy(fill, estart, nv * sizeof *fill);
    for (uint32_t e = 0; e < m->edge_count; e++) {
        eadj[fill[m->edges[e][0]]++] = m->edges[e][1];
        eadj[fill[m->edges[e][1]]++] = m->edges[e][0];
    }
    free(fill);
    size_t hn = 0;
#define HPUSH(v, k)                                                                                                         \
    do {                                                                                                                    \
        size_t i_ = hn++;                                                                                                   \
        heap[i_] = (v);                                                                                                     \
        hkey[i_] = (k);                                                                                                     \
        while (i_ > 0 && hkey[(i_ - 1) / 2] > hkey[i_]) {                                                                   \
            size_t p_ = (i_ - 1) / 2;                                                                                       \
            uint32_t tv = heap[p_];                                                                                         \
            float tk = hkey[p_];                                                                                            \
            heap[p_] = heap[i_], hkey[p_] = hkey[i_], heap[i_] = tv, hkey[i_] = tk;                                         \
            i_ = p_;                                                                                                        \
        }                                                                                                                   \
    } while (0)
    for (uint32_t i = 0; i < nv; i++) {
        dist[i] = FLT_MAX;
        if (m->co[i].z <= zmin + 0.02f * h) {
            dist[i] = 0.0f;
            HPUSH(i, 0.0f);
        }
    }
    while (hn) {
        uint32_t v = heap[0];
        float k = hkey[0];
        hn--;
        heap[0] = heap[hn], hkey[0] = hkey[hn];
        for (size_t i = 0;;) {
            size_t l = 2 * i + 1, r = l + 1, mn = i;
            if (l < hn && hkey[l] < hkey[mn]) mn = l;
            if (r < hn && hkey[r] < hkey[mn]) mn = r;
            if (mn == i) break;
            uint32_t tv = heap[mn];
            float tk = hkey[mn];
            heap[mn] = heap[i], hkey[mn] = hkey[i], heap[i] = tv, hkey[i] = tk;
            i = mn;
        }
        if (done[v] || k > dist[v]) continue;
        done[v] = 1;
        for (uint32_t q = estart[v]; q < estart[v + 1]; q++) {
            uint32_t u = eadj[q];
            float nd = k + v3_len(v3_sub(m->co[u], m->co[v]));
            if (nd < dist[u]) {
                dist[u] = nd;
                HPUSH(u, nd);
            }
        }
    }
#undef HPUSH
    // bands, and the connected parts of each band (union-find over the edges inside a band)
    uint32_t* parent = malloc(nv * sizeof *parent);
    int* bandof = malloc(nv * sizeof *bandof);
    for (uint32_t i = 0; i < nv; i++) {
        parent[i] = i;
        bandof[i] = dist[i] < FLT_MAX ? (int)(dist[i] / band) : -1;
    }
    for (uint32_t e = 0; e < m->edge_count; e++) {
        uint32_t a = m->edges[e][0], c = m->edges[e][1];
        if (bandof[a] != bandof[c] || bandof[a] < 0) continue;
        while (parent[a] != a) a = parent[a] = parent[parent[a]];
        while (parent[c] != c) c = parent[c] = parent[parent[c]];
        if (a != c) parent[a > c ? a : c] = a < c ? a : c;
    }
    // a node per part: its centroid; ordered by band so parents come first
    int* node_of = malloc(nv * sizeof *node_of);
    for (uint32_t i = 0; i < nv; i++) node_of[i] = -1;
    int maxband = 0;
    for (uint32_t i = 0; i < nv; i++)
        if (bandof[i] > maxband) maxband = bandof[i];
    int nn = 0;
    vec3* cen = NULL;
    int* cnt = NULL;
    int* nband = NULL;
    int cap = 0;
    for (int bnd = 0; bnd <= maxband; bnd++)
        for (uint32_t i = 0; i < nv; i++) {
            if (bandof[i] != bnd) continue;
            uint32_t r = i;
            while (parent[r] != r) r = parent[r];
            if (node_of[r] < 0) {
                if (nn == cap) {
                    cap = cap ? cap * 2 : 64;
                    cen = realloc(cen, (size_t)cap * sizeof *cen);
                    cnt = realloc(cnt, (size_t)cap * sizeof *cnt);
                    nband = realloc(nband, (size_t)cap * sizeof *nband);
                }
                cen[nn] = v3(0, 0, 0);
                cnt[nn] = 0;
                nband[nn] = bnd;
                node_of[r] = nn++;
            }
            node_of[i] = node_of[r];
            cen[node_of[i]] = v3_add(cen[node_of[i]], m->co[i]);
            cnt[node_of[i]]++;
        }
    for (int k = 0; k < nn; k++) cen[k] = v3_scale(cen[k], 1.0f / (cnt[k] ? cnt[k] : 1));
    // the node's parent: the part of the band below it touches the most
    int* npar = malloc((size_t)(nn ? nn : 1) * sizeof *npar);
    int* votes = calloc((size_t)(nn ? nn : 1), sizeof *votes);
    for (int k = 0; k < nn; k++) npar[k] = -1;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        uint32_t a = m->edges[e][0], c = m->edges[e][1];
        if (bandof[a] < 0 || bandof[c] < 0 || bandof[a] == bandof[c]) continue;
        int lo = bandof[a] < bandof[c] ? node_of[a] : node_of[c], hi = bandof[a] < bandof[c] ? node_of[c] : node_of[a];
        if (npar[hi] < 0) npar[hi] = lo;
    }
    (void)votes;
    // segments: node k's segment goes from its parent's centroid (or its own bottom) to its centroid
    int pi = add_plant_record(s);
    if (pi < 0) {
        free(estart), free(eadj), free(dist), free(done), free(heap), free(hkey), free(parent), free(bandof), free(node_of);
        free(cen), free(cnt), free(nband), free(npar), free(votes);
        return -1;
    }
    FoliagePlant* p = &s->foliage->items[pi];
    snprintf(p->object, sizeof p->object, "%s", s->objects[object].name);
    foliage_gen_defaults(&p->gen, PLANT_MESH);
    p->gen.shape = PLANT_MESH;
    if (ph) p->phys = *ph;
    else foliage_phys_defaults(&p->phys, PLANT_TREE);
    p->seg = calloc((size_t)(nn ? nn : 1), sizeof *p->seg);
    p->seg_count = nn;
    // radius of a part: mean distance of its vertices from the centroid
    float* rad = calloc((size_t)(nn ? nn : 1), sizeof *rad);
    for (uint32_t i = 0; i < nv; i++)
        if (node_of[i] >= 0) rad[node_of[i]] += v3_len(v3_sub(m->co[i], cen[node_of[i]]));
    for (int k = 0; k < nn; k++) {
        FolSegment* sg = &p->seg[k];
        float r = rad[k] / (cnt[k] ? cnt[k] : 1);
        vec3 from = npar[k] >= 0 ? cen[npar[k]] : v3(cen[k].x, cen[k].y, zmin);
        vec3 d = v3_sub(cen[k], from);
        float len = v3_len(d);
        if (len < 1e-5f) {
            d = v3(0, 0, 1);
            len = band * 0.5f;
        }
        sg->head = from;
        sg->dir = v3_norm(d);
        sg->length = len;
        sg->r0 = sg->r1 = r > 1e-4f ? r : 1e-3f;
        sg->parent = npar[k];
        sg->level = nband[k];
    }
    p->bind = malloc(nv * sizeof *p->bind);
    p->bind_count = nv;
    for (uint32_t i = 0; i < nv; i++) p->bind[i] = node_of[i] >= 0 ? (uint32_t)node_of[i] : 0u;
    free(rad);
    free(estart), free(eadj), free(dist), free(done), free(heap), free(hkey), free(parent), free(bandof), free(node_of);
    free(cen), free(cnt), free(nband), free(npar), free(votes);
    s->foliage->revision++;
    return pi;
}

void foliage_remove(Scene* s, int index) {
    FoliageData* d = s->foliage;
    if (!d || index < 0 || index >= d->count) return;
    int o = find_object(s, d->items[index].object);
    if (o >= 0 && s->objects[o].mesh >= 0) s->meshes[s->objects[o].mesh].deform_on = false;
    plant_free(&d->items[index]);
    memmove(&d->items[index], &d->items[index + 1], (size_t)(d->count - index - 1) * sizeof *d->items);
    d->count--;
    fol_runtime_free(d->rt);
    d->rt = NULL;
    d->revision++;
}

// --- Simulation ------------------------------------------------------------------------------------------------------

typedef struct FolBody {
    float p[3], v[3], q[4], w[3];
} FolBody;

typedef struct FolFall {
    float p[3], v[3], q[4];
    float spin;
    uint8_t landed;
} FolFall;

typedef struct FFrame {
    int frame;
    uint8_t* blob;
    size_t size;
} FFrame;

typedef struct PRT {
    uint64_t key;
    int obj;
    int nseg, nleaf;
    // rest
    float (*qrest)[4];
    vec3* attach;     // head relative to the parent's head, in the parent's rest frame
    float* k;         // N*m/rad
    float* I;         // kg*m^2 about the joint
    float* c;         // N*m*s/rad
    float* mbreak;    // N*m
    float* area;      // m^2 the wind pushes (rod + its leaves)
    float* leaf_area; // m^2 of each leaf
    float* reach;     // how far below its axis the segment and its leaves reach (the ground contact)
    float floor_z;
    // state
    float (*th)[3], (*om)[3];
    int* body;
    float (*rel_q)[4];
    vec3* rel_p;
    FolBody* bodies;
    int nbody, cbody;
    uint8_t* leaf_off;
    FolFall* fall;
    int nfall;        // leaves off
    bool destroy_pending;
    bool destroyed;
    // the pose (object space)
    float (*wq)[4];
    vec3* wh;
    float* wind;      // wind speed at each segment (flutter)
    vec3* force;      // wind force on each segment (this frame)
    int broken;
    // cache
    FFrame* frames;
    int nframes, cframes;
    size_t cache_bytes;
    bool baked;
    int last_frame;
    uint32_t serial, drawn_serial;
    double ms;
    DestrEvent* ev;   // events of the last step (pushed after the parallel loop)
    int nev, cev;
} PRT;

struct FoliageRuntime {
    PRT* items;
    int count;
    int catching;
    PhysWorld world;
};

static void prt_free_cache(PRT* r) {
    for (int f = 0; f < r->nframes; f++) free(r->frames[f].blob);
    r->nframes = 0;
    r->cache_bytes = 0;
    r->baked = false;
    r->last_frame = INT32_MIN;
}

static void prt_free(PRT* r) {
    prt_free_cache(r);
    free(r->frames);
    free(r->qrest), free(r->attach), free(r->k), free(r->I), free(r->c), free(r->mbreak), free(r->area), free(r->leaf_area);
    free(r->th), free(r->om), free(r->body), free(r->rel_q), free(r->rel_p), free(r->bodies), free(r->leaf_off), free(r->fall);
    free(r->wq), free(r->wh), free(r->wind), free(r->force), free(r->ev);
    free(r->reach);
    memset(r, 0, sizeof *r);
}

static void fol_runtime_free(struct FoliageRuntime* rt) {
    if (!rt) return;
    for (int i = 0; i < rt->count; i++) prt_free(&rt->items[i]);
    free(rt->items);
    phys_world_free(&rt->world);
    free(rt);
}

static inline vec3 qrot(const float q[4], vec3 v) {
    // v + 2 w (u x v) + 2 u x (u x v)
    vec3 u = v3(q[1], q[2], q[3]);
    vec3 t = v3_scale(v3_cross(u, v), 2.0f);
    return v3_add(v3_add(v, v3_scale(t, q[0])), v3_cross(u, t));
}

static void quat_from_rotvec(vec3 r, float q[4]) {
    float a = v3_len(r);
    if (a < 1e-9f) {
        q[0] = 1.0f, q[1] = r.x * 0.5f, q[2] = r.y * 0.5f, q[3] = r.z * 0.5f;
        quat_normalize(q);
        return;
    }
    quat_from_axis_angle(v3_scale(r, 1.0f / a), a, q);
}

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

// Rest data of a plant: frames, joint stiffness, inertia, damping, breaking moments.
static bool prt_build(PRT* r, const FoliagePlant* p) {
    int n = p->seg_count, nl = p->leaf_count;
    r->nseg = n;
    r->nleaf = nl;
#define AL(ptr, cnt) ((ptr) = calloc((size_t)((cnt) ? (cnt) : 1), sizeof *(ptr)))
    if (!AL(r->qrest, n) || !AL(r->attach, n) || !AL(r->k, n) || !AL(r->I, n) || !AL(r->c, n) || !AL(r->mbreak, n) ||
        !AL(r->area, n) || !AL(r->leaf_area, nl) || !AL(r->th, n) || !AL(r->om, n) || !AL(r->body, n) || !AL(r->rel_q, n) ||
        !AL(r->rel_p, n) || !AL(r->leaf_off, nl) || !AL(r->fall, nl) || !AL(r->wq, n) || !AL(r->wh, n) || !AL(r->wind, n) ||
        !AL(r->force, n) || !AL(r->reach, n))
        return false;
#undef AL
    const FoliagePhys* ph = &p->phys;
    float E = (ph->elasticity > 0 ? ph->elasticity : 10.0f) * 1e9f * (ph->stiffness > 0 ? ph->stiffness : 1.0f);
    float rho = ph->density > 0 ? ph->density : 700.0f;
    float lmass = ph->leaf_density > 0 ? ph->leaf_density : 0.25f;
    float aspect = p->gen.leaf_aspect > 0.05f ? p->gen.leaf_aspect : 0.5f;
    r->floor_z = FLT_MAX;
    for (int i = 0; i < n; i++) {
        const FolSegment* s = &p->seg[i];
        quat_between(v3(0, 1, 0), s->dir, r->qrest[i]);
        if (s->head.z < r->floor_z) r->floor_z = s->head.z;
        if (s->parent >= 0) {
            float cq[4];
            quat_conjugate(r->qrest[s->parent], cq);
            r->attach[i] = qrot(cq, v3_sub(s->head, p->seg[s->parent].head));
        }
        float rm = 0.5f * (s->r0 + s->r1);
        r->area[i] = 2.0f * rm * s->length;
        r->k[i] = E * FOL_PI * powf(s->r0, 4.0f) * 0.25f / (s->length > 1e-4f ? s->length : 1e-4f);
        r->mbreak[i] = (ph->strength > 0 ? ph->strength : 40.0f) * 1e6f * FOL_PI * s->r0 * s->r0 * s->r0 * 0.25f;
        r->body[i] = -1;
        quat_identity(r->wq[i]);
    }
    if (r->floor_z == FLT_MAX) r->floor_z = 0.0f;
    for (int l = 0; l < nl; l++) {
        r->leaf_area[l] = p->leaf[l].size * p->leaf[l].size * aspect * 0.7f;
        int sg = p->leaf[l].segment;
        if (sg >= 0 && sg < n) r->area[sg] += r->leaf_area[l];
        if (sg >= 0 && sg < n && p->leaf[l].size > r->reach[sg]) r->reach[sg] = p->leaf[l].size;
    }
    // inertia of each joint: the masses above it (rods at their middles, leaves) about its head, from the rest pose
    double* sm = calloc((size_t)(n ? n : 1), sizeof *sm);
    double(*smp)[3] = calloc((size_t)(n ? n : 1), sizeof *smp);
    double* smpp = calloc((size_t)(n ? n : 1), sizeof *smpp);
    double* srod = calloc((size_t)(n ? n : 1), sizeof *srod); // the rods' own m L^2 / 12
    if (!sm || !smp || !smpp || !srod) {
        free(sm), free(smp), free(smpp), free(srod);
        return false;
    }
    for (int i = 0; i < n; i++) {
        const FolSegment* s = &p->seg[i];
        float rm = 0.5f * (s->r0 + s->r1);
        double m = rho * FOL_PI * rm * rm * s->length;
        vec3 mid = v3_add(s->head, v3_scale(s->dir, s->length * 0.5f));
        sm[i] += m;
        smp[i][0] += m * mid.x, smp[i][1] += m * mid.y, smp[i][2] += m * mid.z;
        smpp[i] += m * v3_dot(mid, mid);
        srod[i] += m * s->length * s->length / 12.0;
    }
    for (int l = 0; l < nl; l++) {
        int sg = p->leaf[l].segment;
        if (sg < 0 || sg >= n) continue;
        double m = r->leaf_area[l] * lmass;
        vec3 q = p->leaf[l].pos;
        sm[sg] += m;
        smp[sg][0] += m * q.x, smp[sg][1] += m * q.y, smp[sg][2] += m * q.z;
        smpp[sg] += m * v3_dot(q, q);
    }
    for (int i = n - 1; i >= 0; i--) { // children after parents: sums flow up
        vec3 h = p->seg[i].head;
        double I = smpp[i] - 2.0 * (h.x * smp[i][0] + h.y * smp[i][1] + h.z * smp[i][2]) + v3_dot(h, h) * sm[i] + srod[i];
        r->I[i] = (float)(I > 1e-9 ? I : 1e-9);
        int pa = p->seg[i].parent;
        if (pa >= 0) {
            sm[pa] += sm[i];
            smp[pa][0] += smp[i][0], smp[pa][1] += smp[i][1], smp[pa][2] += smp[i][2];
            smpp[pa] += smpp[i];
            srod[pa] += srod[i];
        }
    }
    free(sm), free(smp), free(smpp), free(srod);
    float zeta = ph->damping >= 0 ? ph->damping : 0.12f;
    for (int i = 0; i < n; i++) r->c[i] = 2.0f * zeta * sqrtf(r->k[i] * r->I[i]);
    return true;
}

static void prt_reset_state(PRT* r) {
    for (int i = 0; i < r->nseg; i++) {
        r->th[i][0] = r->th[i][1] = r->th[i][2] = 0.0f;
        r->om[i][0] = r->om[i][1] = r->om[i][2] = 0.0f;
        r->body[i] = -1;
    }
    r->nbody = 0;
    memset(r->leaf_off, 0, (size_t)(r->nleaf ? r->nleaf : 1));
    r->nfall = 0;
    r->destroy_pending = r->destroyed = false;
    r->broken = 0;
    r->serial++;
}

// Forward kinematics: the orientation and head of every segment (object space).
static void fk(const FoliagePlant* p, PRT* r) {
    for (int i = 0; i < r->nseg; i++) {
        const FolSegment* s = &p->seg[i];
        if (r->body[i] >= 0) {
            const FolBody* b = &r->bodies[r->body[i]];
            quat_mul(b->q, r->rel_q[i], r->wq[i]);
            r->wh[i] = v3_add(v3(b->p[0], b->p[1], b->p[2]), qrot(b->q, r->rel_p[i]));
            continue;
        }
        float qt[4], fr[4];
        quat_from_rotvec(v3(r->th[i][0], 0.0f, r->th[i][2]), qt);
        if (s->parent >= 0) {
            float cq[4], rel[4];
            quat_conjugate(r->qrest[s->parent], cq);
            quat_mul(cq, r->qrest[i], rel);
            quat_mul(r->wq[s->parent], rel, fr);
            r->wh[i] = v3_add(r->wh[s->parent], qrot(r->wq[s->parent], r->attach[i]));
        } else {
            memcpy(fr, r->qrest[i], sizeof fr);
            r->wh[i] = s->head;
        }
        quat_mul(fr, qt, r->wq[i]);
        quat_normalize(r->wq[i]);
    }
}

// The joint's unrotated frame (its parent's pose times the rest relation): torques go into it.
static void joint_frame(const FoliagePlant* p, const PRT* r, int i, float out[4]) {
    const FolSegment* s = &p->seg[i];
    if (s->parent < 0) {
        memcpy(out, r->qrest[i], sizeof(float) * 4);
        return;
    }
    float cq[4], rel[4];
    quat_conjugate(r->qrest[s->parent], cq);
    quat_mul(cq, r->qrest[i], rel);
    quat_mul(r->wq[s->parent], rel, out);
}

static vec3 seg_point(const FoliagePlant* p, const PRT* r, int i, float t) {
    return v3_add(r->wh[i], qrot(r->wq[i], v3(0.0f, p->seg[i].length * t, 0.0f)));
}

static void prt_event(PRT* r, uint8_t kind, int plant, int obj, vec3 at, float size, float density) {
    if (r->nev == r->cev) {
        int c = r->cev ? r->cev * 2 : 16;
        DestrEvent* n = realloc(r->ev, (size_t)c * sizeof *n);
        if (!n) return;
        r->ev = n;
        r->cev = c;
    }
    DestrEvent* e = &r->ev[r->nev++];
    memset(e, 0, sizeof *e);
    e->kind = kind;
    e->source = plant;
    e->object = obj;
    e->point = at;
    e->normal = v3(0, 0, 1);
    e->size = size;
    e->density = density;
}

// Detaches the subtree of segment i as a free body.
static void detach(const FoliagePlant* p, PRT* r, int i, const mat4* W, int plant) {
    if (r->body[i] >= 0) return;
    if (r->nbody == r->cbody) {
        int c = r->cbody ? r->cbody * 2 : 8;
        FolBody* n = realloc(r->bodies, (size_t)c * sizeof *n);
        if (!n) return;
        r->bodies = n;
        r->cbody = c;
    }
    int b = r->nbody++;
    FolBody* B = &r->bodies[b];
    // its centre and its motion: the joint's spin
    vec3 com = v3(0, 0, 0);
    float msum = 0.0f;
    uint8_t* in = calloc((size_t)r->nseg, 1);
    if (!in) {
        r->nbody--;
        return;
    }
    for (int j = i; j < r->nseg; j++) {
        in[j] = j == i || (p->seg[j].parent >= 0 && in[p->seg[j].parent] && r->body[j] < 0);
        if (!in[j]) continue;
        float m = p->seg[j].length * (p->seg[j].r0 + 1e-3f);
        com = v3_add(com, v3_scale(seg_point(p, r, j, 0.5f), m));
        msum += m;
    }
    com = v3_scale(com, 1.0f / (msum > 0 ? msum : 1.0f));
    float fr[4];
    joint_frame(p, r, i, fr);
    vec3 w = qrot(fr, v3(r->om[i][0], 0.0f, r->om[i][2]));
    vec3 v = v3_cross(w, v3_sub(com, r->wh[i]));
    B->p[0] = com.x, B->p[1] = com.y, B->p[2] = com.z;
    B->v[0] = v.x, B->v[1] = v.y, B->v[2] = v.z;
    B->w[0] = w.x, B->w[1] = w.y, B->w[2] = w.z;
    memcpy(B->q, r->wq[i], sizeof B->q);
    float cq[4];
    quat_conjugate(B->q, cq);
    for (int j = i; j < r->nseg; j++) {
        if (!in[j]) continue;
        quat_mul(cq, r->wq[j], r->rel_q[j]);
        r->rel_p[j] = qrot(cq, v3_sub(r->wh[j], com));
        r->body[j] = b;
    }
    free(in);
    r->broken++;
    vec3 at = mat4_mul_point(*W, r->wh[i]);
    prt_event(r, DESTR_EV_BRANCH_BREAK, plant, r->obj, at, p->seg[i].length, p->phys.density);
}

static void drop_leaf(const FoliagePlant* p, PRT* r, int l, const mat4* W, int plant, bool event) {
    if (r->leaf_off[l]) return;
    r->leaf_off[l] = 1;
    r->nfall++;
    FolFall* f = &r->fall[l];
    int sg = p->leaf[l].segment;
    float cr[4], q[4];
    quat_conjugate(r->qrest[sg], cr);
    quat_mul(r->wq[sg], cr, q); // rest -> now
    vec3 c = v3_add(r->wh[sg], qrot(q, v3_sub(p->leaf[l].pos, p->seg[sg].head)));
    f->p[0] = c.x, f->p[1] = c.y, f->p[2] = c.z;
    f->v[0] = f->v[1] = f->v[2] = 0.0f;
    memcpy(f->q, q, sizeof f->q);
    f->spin = (hash_u32((uint32_t)l * 977u) & 1 ? 1.0f : -1.0f) * (2.0f + (float)(hash_u32((uint32_t)l) % 100) * 0.03f);
    f->landed = 0;
    if (event) prt_event(r, DESTR_EV_LEAF_DROP, plant, r->obj, mat4_mul_point(*W, c), p->leaf[l].size, p->phys.leaf_density);
}

typedef struct StepCtx {
    Scene* s;
    const PhysWorld* world;
    const PhysWeights* weights;
    int frame;
    float time;
    mat4 cam;      // LOD: the camera's position in world space (w = 0: none)
    bool has_cam;
} StepCtx;

// One frame of a plant.
static void plant_step(StepCtx* cx, const FoliagePlant* p, PRT* r, int plant) {
    double t0 = tl_time_seconds();
    Scene* s = cx->s;
    float dt = 1.0f / (s->fps > 0 ? s->fps : 24.0f);
    const FoliagePhys* ph = &p->phys;
    int sub = ph->substeps > 0 ? ph->substeps : 4;
    mat4 W = object_matrix(&s->objects[r->obj]), Winv;
    if (!mat4_inverse(W, &Winv)) Winv = mat4_identity();
    bool lod = false;
    if (ph->lod_distance > 0.0f && cx->has_cam) {
        vec3 c = v3(cx->cam.m[12], cx->cam.m[13], cx->cam.m[14]);
        lod = v3_len(v3_sub(object_world_pos(&s->objects[r->obj]), c)) > ph->lod_distance;
        if (lod) sub = 1;
    }
    r->nev = 0;
    if (r->destroy_pending && !r->destroyed) {
        fk(p, r);
        for (int i = 0; i < r->nseg; i++) {
            const FolSegment* sg = &p->seg[i];
            bool base = p->gen.shape == PLANT_TREE ? sg->level == 1 && sg->parent >= 0 && p->seg[sg->parent].level == 0
                                                   : sg->parent < 0;
            if (base) detach(p, r, i, &W, plant);
        }
        for (int l = 0; l < r->nleaf; l++)
            if (hash_u32((uint32_t)l * 2654435761u) % 10 < 6) drop_leaf(p, r, l, &W, plant, l % 16 == 0);
        r->destroyed = true;
        r->destroy_pending = false;
    }
    fk(p, r);
    // the wind of the fields at each segment (once per frame), with the gusts
    vec3 g_obj = s->use_gravity ? mat4_mul_dir(Winv, s->gravity) : v3(0, 0, 0);
    vec3 root = object_world_pos(&s->objects[r->obj]);
    float phase = 0.4f * (root.x + root.y);
    float gf = ph->gust_freq > 0 ? ph->gust_freq : 0.25f;
    float gust = 1.0f + ph->gust * (0.5f + 0.5f * sinf(2.0f * FOL_PI * gf * cx->time + phase) *
                                               (0.6f + 0.4f * sinf(2.0f * FOL_PI * gf * 0.37f * cx->time + 2.0f * phase)));
    bool fields = cx->world && cx->world->fields > 0;
    for (int i = 0; i < r->nseg; i++) {
        r->wind[i] = 0.0f;
        r->force[i] = v3(0, 0, 0);
        if (!fields || r->body[i] >= 0) continue;
        vec3 mid = mat4_mul_point(W, seg_point(p, r, i, 0.5f));
        vec3 f = phys_world_force(cx->world, cx->weights, mid, v3(0, 0, 0), 0.0f, 0.0f, i, cx->frame);
        float speed = v3_len(f) * gust;
        if (speed < 1e-6f) continue;
        vec3 dir = v3_norm(mat4_mul_dir(Winv, f));
        float q = 0.5f * 1.2f * speed * speed * (ph->drag > 0 ? ph->drag : 1.0f);
        r->wind[i] = speed;
        r->force[i] = v3_scale(dir, q * r->area[i]);
    }
    // leaves torn off by strong wind
    if (ph->leaf_hold > 0.0f && fields)
        for (int l = 0; l < r->nleaf; l++) {
            int sg = p->leaf[l].segment;
            if (r->leaf_off[l] || r->body[sg] >= 0) continue;
            float q = 0.5f * 1.2f * r->wind[sg] * r->wind[sg] * (ph->drag > 0 ? ph->drag : 1.0f);
            if (q * r->leaf_area[l] > ph->leaf_hold) drop_leaf(p, r, l, &W, plant, (r->nfall % 32) == 0);
        }
    // the joints
    float h = dt / sub;
    vec3* SF = malloc((size_t)r->nseg * sizeof *SF);
    vec3* SM = malloc((size_t)r->nseg * sizeof *SM);
    if (!SF || !SM) {
        free(SF);
        free(SM);
        return;
    }
    bool colliders = ph->collide && cx->world && cx->world->colliders > 0;
    for (int st = 0; st < sub; st++) {
        if (st) fk(p, r);
        for (int i = 0; i < r->nseg; i++) {
            SF[i] = r->body[i] >= 0 ? v3(0, 0, 0) : r->force[i];
            SM[i] = r->body[i] >= 0 ? v3(0, 0, 0) : v3_cross(seg_point(p, r, i, 0.5f), r->force[i]);
        }
        for (int i = r->nseg - 1; i >= 0; i--) {
            int pa = p->seg[i].parent;
            if (r->body[i] >= 0) continue;
            if (pa >= 0 && r->body[pa] < 0) {
                SF[pa] = v3_add(SF[pa], SF[i]);
                SM[pa] = v3_add(SM[pa], SM[i]);
            }
        }
        for (int i = 0; i < r->nseg; i++) {
            if (r->body[i] >= 0) continue;
            vec3 tau = v3_sub(SM[i], v3_cross(r->wh[i], SF[i]));
            float fr[4], cf[4];
            joint_frame(p, r, i, fr);
            quat_conjugate(fr, cf);
            vec3 tl = qrot(cf, tau);
            float I = r->I[i], k = r->k[i], c = r->c[i];
            float den = 1.0f + h * c / I + h * h * k / I;
            for (int a = 0; a < 3; a += 2) {
                float tq = a == 0 ? tl.x : tl.z;
                r->om[i][a] = (r->om[i][a] + h / I * (tq - k * r->th[i][a])) / den;
                r->th[i][a] += h * r->om[i][a];
            }
        }
        // colliders push the branches out of them (the tip goes along the surface normal)
        if (colliders) {
            fk(p, r);
            for (int i = 0; i < r->nseg; i++) {
                if (r->body[i] >= 0) continue;
                vec3 a = mat4_mul_point(W, r->wh[i]), b = mat4_mul_point(W, seg_point(p, r, i, 1.0f));
                PhysHit hit;
                if (!phys_world_raycast(cx->world, a, b, p->seg[i].r1 + 0.01f, r->obj, &hit)) continue;
                vec3 d = v3_sub(b, a);
                float L = v3_len(d);
                if (L < 1e-6f) continue;
                vec3 push = v3_scale(hit.normal, (1.0f - hit.t) * L);
                vec3 dth_w = v3_scale(v3_cross(d, push), 1.0f / (L * L)); // the small rotation moving the tip by push
                float fr[4], cf[4];
                joint_frame(p, r, i, fr);
                quat_conjugate(fr, cf);
                vec3 dl = qrot(cf, mat4_mul_dir(Winv, dth_w));
                r->th[i][0] += dl.x;
                r->th[i][2] += dl.z;
                r->om[i][0] *= 0.5f;
                r->om[i][2] *= 0.5f;
            }
        }
        // breaking: a bending moment over the wood's strength
        if (ph->breakable)
            for (int i = 0; i < r->nseg; i++) {
                if (r->body[i] >= 0) continue;
                float th = sqrtf(r->th[i][0] * r->th[i][0] + r->th[i][2] * r->th[i][2]);
                if (r->k[i] * th > r->mbreak[i]) {
                    fk(p, r);
                    detach(p, r, i, &W, plant);
                }
            }
        // free bodies
        for (int b = 0; b < r->nbody; b++) {
            FolBody* B = &r->bodies[b];
            for (int a = 0; a < 3; a++) {
                B->v[a] += v3_get(g_obj, a) * h;
                B->v[a] *= 1.0f - 0.3f * h;
                B->p[a] += B->v[a] * h;
                B->w[a] *= 1.0f - 0.8f * h;
            }
            float dq[4], nq[4];
            quat_from_rotvec(v3(B->w[0] * h, B->w[1] * h, B->w[2] * h), dq);
            quat_mul(dq, B->q, nq);
            quat_normalize(nq);
            memcpy(B->q, nq, sizeof nq);
        }
    }
    free(SF);
    free(SM);
    // the free bodies on the ground (their lowest point)
    if (r->nbody) {
        fk(p, r);
        float* low = malloc((size_t)r->nbody * sizeof *low);
        if (low) {
            for (int b = 0; b < r->nbody; b++) low[b] = FLT_MAX;
            for (int i = 0; i < r->nseg; i++) {
                int b = r->body[i];
                if (b < 0) continue;
                float z = fminf(r->wh[i].z, seg_point(p, r, i, 1.0f).z) - p->seg[i].r0 - r->reach[i];
                if (z < low[b]) low[b] = z;
            }
            for (int b = 0; b < r->nbody; b++) {
                FolBody* B = &r->bodies[b];
                float pen = r->floor_z - low[b];
                if (pen <= 0.0f || low[b] == FLT_MAX) continue;
                B->p[2] += pen;
                if (B->v[2] < 0) B->v[2] = -B->v[2] * 0.15f;
                B->v[0] *= 0.6f, B->v[1] *= 0.6f;
                B->w[0] *= 0.6f, B->w[1] *= 0.6f, B->w[2] *= 0.6f;
            }
            free(low);
        }
    }
    // falling leaves: heavy air drag, flutter from side to side, drift with the wind, then lie on the ground
    for (int l = 0; l < r->nleaf; l++) {
        if (!r->leaf_off[l]) continue;
        FolFall* f = &r->fall[l];
        if (f->landed) continue;
        float ph0 = p->leaf[l].phase;
        int sg = p->leaf[l].segment;
        vec3 wind = sg >= 0 && r->wind[sg] > 0 ? v3_scale(v3_norm(r->force[sg]), r->wind[sg] * 0.15f) : v3(0, 0, 0);
        float sway = 1.6f * sinf(2.0f * FOL_PI * 0.9f * cx->time + ph0);
        vec3 side = v3(cosf(ph0), sinf(ph0), 0.0f);
        for (int a = 0; a < 3; a++) {
            f->v[a] += v3_get(g_obj, a) * dt;
            f->v[a] = f->v[a] * expf(-4.0f * dt) + (v3_get(wind, a) + v3_get(side, a) * sway) * (1.0f - expf(-4.0f * dt));
            f->p[a] += f->v[a] * dt;
        }
        float dq[4], nq[4];
        quat_from_axis_angle(v3_norm(v3(side.y, -side.x, 0.3f)), f->spin * dt, dq);
        quat_mul(dq, f->q, nq);
        quat_normalize(nq);
        memcpy(f->q, nq, sizeof nq);
        if (f->p[2] <= r->floor_z + 0.5f * p->leaf[l].size) {
            // on the ground it lies flat (the turn taking its face normal to the vertical)
            vec3 n = qrot(f->q, p->leaf[l].normal);
            float fl[4], nq2[4];
            quat_between(n, n.z >= 0.0f ? v3(0, 0, 1) : v3(0, 0, -1), fl);
            quat_mul(fl, f->q, nq2);
            quat_normalize(nq2);
            memcpy(f->q, nq2, sizeof nq2);
            f->p[2] = r->floor_z + 0.005f;
            f->landed = 1;
        }
    }
    r->serial++;
    r->ms = (tl_time_seconds() - t0) * 1000.0;
}

// --- Deformation ---------------------------------------------------------------------------------------------------

typedef struct DeformJob {
    const FoliagePlant* p;
    const PRT* r;
    const Mesh* m;
    Mesh* d;
    float (*sm)[12];  // per segment: 3x3 rotation (columns) + translation (rest -> now, object space)
    float (*lm)[12];  // per leaf
    uint32_t chunk;
} DeformJob;

static inline vec3 xform(const float* M, vec3 v) {
    return v3(M[0] * v.x + M[3] * v.y + M[6] * v.z + M[9], M[1] * v.x + M[4] * v.y + M[7] * v.z + M[10],
              M[2] * v.x + M[5] * v.y + M[8] * v.z + M[11]);
}
static inline vec3 xdir(const float* M, vec3 v) {
    return v3(M[0] * v.x + M[3] * v.y + M[6] * v.z, M[1] * v.x + M[4] * v.y + M[7] * v.z, M[2] * v.x + M[5] * v.y + M[8] * v.z);
}

static void set_xform(float* M, const float q[4], vec3 rest_point, vec3 now_point) {
    mat4 R = mat4_from_quat(q);
    M[0] = R.m[0], M[1] = R.m[1], M[2] = R.m[2];
    M[3] = R.m[4], M[4] = R.m[5], M[5] = R.m[6];
    M[6] = R.m[8], M[7] = R.m[9], M[8] = R.m[10];
    vec3 t = v3_sub(now_point, xdir(M, rest_point));
    M[9] = t.x, M[10] = t.y, M[11] = t.z;
}

static void deform_chunk(void* arg, int c) {
    DeformJob* j = arg;
    uint32_t v0 = (uint32_t)c * j->chunk, v1 = v0 + j->chunk;
    if (v1 > j->m->vert_count) v1 = j->m->vert_count;
    for (uint32_t v = v0; v < v1; v++) {
        uint32_t b = j->p->bind[v];
        const float* M = b & FOL_LEAF_BIT ? j->lm[b & ~FOL_LEAF_BIT] : j->sm[b < (uint32_t)j->r->nseg ? b : 0];
        j->d->co[v] = xform(M, j->m->co[v]);
    }
}

static void deform_loops(void* arg, int c) {
    DeformJob* j = arg;
    uint32_t l0 = (uint32_t)c * j->chunk, l1 = l0 + j->chunk;
    if (l1 > j->m->rvert_count) l1 = j->m->rvert_count;
    for (uint32_t l = l0; l < l1; l++) {
        uint32_t v = j->m->loops[l];
        uint32_t b = j->p->bind[v];
        const float* M = b & FOL_LEAF_BIT ? j->lm[b & ~FOL_LEAF_BIT] : j->sm[b < (uint32_t)j->r->nseg ? b : 0];
        vec3 p = j->d->co[v];
        vec3 n = xdir(M, v3(j->m->rverts[l].nrm[0], j->m->rverts[l].nrm[1], j->m->rverts[l].nrm[2]));
        MeshVertex* rv = &j->d->rverts[l];
        rv->pos[0] = p.x, rv->pos[1] = p.y, rv->pos[2] = p.z;
        rv->nrm[0] = n.x, rv->nrm[1] = n.y, rv->nrm[2] = n.z;
    }
}

// Writes the plant's deformed mesh (positions and normals moved with their segment / leaf, no normals recomputed).
static void plant_deform(Scene* s, const FoliagePlant* p, PRT* r, float time) {
    Object* o = &s->objects[r->obj];
    if (o->mesh < 0) return;
    Mesh* m = &s->meshes[o->mesh];
    if (p->bind_count != m->vert_count || !m->rverts || m->rvert_count != m->loop_count) return;
    if (r->drawn_serial == r->serial && m->deformed && m->deform_rev == m->revision && m->deformed->vert_count == m->vert_count) {
        m->deform_on = true; // the deformations' loop clears it every evaluation
        return;
    }
    if (!scene_deformed_topology(m)) return;
    Mesh* d = m->deformed;
    if (d->rvert_count != m->rvert_count) return;
    fk(p, r);
    float(*sm)[12] = malloc((size_t)(r->nseg ? r->nseg : 1) * sizeof *sm);
    float(*lm)[12] = malloc((size_t)(r->nleaf ? r->nleaf : 1) * sizeof *lm);
    if (!sm || !lm) {
        free(sm);
        free(lm);
        return;
    }
    for (int i = 0; i < r->nseg; i++) {
        float cr[4], q[4];
        quat_conjugate(r->qrest[i], cr);
        quat_mul(r->wq[i], cr, q);
        set_xform(sm[i], q, p->seg[i].head, r->wh[i]);
    }
    bool lod = false;
    (void)lod;
    float ff = p->phys.flutter_freq > 0 ? p->phys.flutter_freq : 3.0f;
    for (int l = 0; l < r->nleaf; l++) {
        const FolLeaf* lf = &p->leaf[l];
        if (r->leaf_off[l]) {
            const FolFall* f = &r->fall[l];
            set_xform(lm[l], f->q, lf->pos, v3(f->p[0], f->p[1], f->p[2]));
            continue;
        }
        int sg = lf->segment;
        float a = p->phys.flutter * fminf(1.0f, r->wind[sg] / 8.0f) * sinf(2.0f * FOL_PI * ff * time + lf->phase);
        if (fabsf(a) < 1e-5f) {
            memcpy(lm[l], sm[sg], sizeof lm[l]);
            continue;
        }
        // flutter: a turn about the leaf's axis through its stem point, then the segment
        float qf[4], cr[4], qs[4], q[4];
        quat_from_axis_angle(lf->axis, a, qf);
        quat_conjugate(r->qrest[sg], cr);
        quat_mul(r->wq[sg], cr, qs);
        quat_mul(qs, qf, q);
        vec3 base = v3_sub(lf->pos, v3_scale(lf->axis, lf->size * 0.5f));
        set_xform(lm[l], q, base, xform(sm[sg], base));
    }
    DeformJob j = { p, r, m, d, sm, lm, 16384 };
    int nc = (int)((m->vert_count + j.chunk - 1) / j.chunk);
    if (nc > 1) tl_parallel_for(nc, deform_chunk, &j);
    else if (nc == 1) deform_chunk(&j, 0);
    int nl = (int)((m->rvert_count + j.chunk - 1) / j.chunk);
    if (nl > 1) tl_parallel_for(nl, deform_loops, &j);
    else if (nl == 1) deform_loops(&j, 0);
    free(sm);
    free(lm);
    vec3 lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (uint32_t v = 0; v < d->vert_count; v++) {
        lo = v3_min(lo, d->co[v]);
        hi = v3_max(hi, d->co[v]);
    }
    d->bmin = lo;
    d->bmax = hi;
    if (!d->gpu_dirty) d->gpu_moved_only = true;
    d->gpu_dirty = true;
    mesh_dirty_clear(d);
    m->deform_on = true;
    m->deform_arm = -1;
    m->deform_pending = false;
    m->deform_rev = m->revision;
    m->deform_serial++;
    r->drawn_serial = r->serial;
}

// --- Cache -----------------------------------------------------------------------------------------------------------

typedef struct FHead {
    int nseg, nleaf, nbody, nfall, destroyed, broken;
} FHead;

static void prt_store(PRT* r, int frame) {
    if (r->cache_bytes > ((size_t)128 << 20) && !r->baked) return;
    FHead h = { r->nseg, r->nleaf, r->nbody, r->nfall, r->destroyed, r->broken };
    bool any = r->nbody > 0;
    size_t sz = sizeof h + (size_t)r->nseg * sizeof(float) * 6 + (size_t)r->nev * sizeof(DestrEvent);
    if (any) sz += (size_t)r->nseg * (sizeof(int) + sizeof(float) * 7) + (size_t)r->nbody * sizeof(FolBody);
    if (r->nfall) sz += (size_t)r->nleaf + (size_t)r->nleaf * sizeof(FolFall);
    sz += sizeof(int);
    uint8_t* b = malloc(sz);
    if (!b) return;
    uint8_t* w = b;
#define PUT(src, n)                                                                                                         \
    do {                                                                                                                    \
        memcpy(w, (src), (n));                                                                                              \
        w += (n);                                                                                                           \
    } while (0)
    PUT(&h, sizeof h);
    PUT(r->th, (size_t)r->nseg * sizeof(float) * 3);
    PUT(r->om, (size_t)r->nseg * sizeof(float) * 3);
    if (any) {
        PUT(r->body, (size_t)r->nseg * sizeof(int));
        PUT(r->rel_q, (size_t)r->nseg * sizeof(float) * 4);
        PUT(r->rel_p, (size_t)r->nseg * sizeof(vec3));
        PUT(r->bodies, (size_t)r->nbody * sizeof(FolBody));
    }
    if (r->nfall) {
        PUT(r->leaf_off, (size_t)r->nleaf);
        PUT(r->fall, (size_t)r->nleaf * sizeof(FolFall));
    }
    PUT(&r->nev, sizeof(int));
    if (r->nev) PUT(r->ev, (size_t)r->nev * sizeof(DestrEvent));
#undef PUT
    int pos = r->nframes;
    while (pos > 0 && r->frames[pos - 1].frame > frame) pos--;
    if (pos > 0 && r->frames[pos - 1].frame == frame) {
        r->cache_bytes -= r->frames[pos - 1].size;
        free(r->frames[pos - 1].blob);
        r->frames[pos - 1].blob = b;
        r->frames[pos - 1].size = sz;
        r->cache_bytes += sz;
        return;
    }
    if (r->nframes == r->cframes) {
        int c = r->cframes ? r->cframes * 2 : 64;
        FFrame* n = realloc(r->frames, (size_t)c * sizeof *n);
        if (!n) {
            free(b);
            return;
        }
        r->frames = n;
        r->cframes = c;
    }
    memmove(&r->frames[pos + 1], &r->frames[pos], (size_t)(r->nframes - pos) * sizeof *r->frames);
    r->frames[pos].frame = frame;
    r->frames[pos].blob = b;
    r->frames[pos].size = sz;
    r->nframes++;
    r->cache_bytes += sz;
}

static const FFrame* prt_cached(const PRT* r, int frame) {
    int lo = 0, hi = r->nframes - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (r->frames[m].frame == frame) return &r->frames[m];
        if (r->frames[m].frame < frame) lo = m + 1;
        else hi = m - 1;
    }
    return NULL;
}

static bool prt_restore(PRT* r, const FFrame* f, Scene* s) {
    FHead h;
    memcpy(&h, f->blob, sizeof h);
    if (h.nseg != r->nseg || h.nleaf != r->nleaf) return false;
    const uint8_t* q = f->blob + sizeof h;
#define GET(dst, n)                                                                                                         \
    do {                                                                                                                    \
        memcpy((dst), q, (n));                                                                                              \
        q += (n);                                                                                                           \
    } while (0)
    GET(r->th, (size_t)r->nseg * sizeof(float) * 3);
    GET(r->om, (size_t)r->nseg * sizeof(float) * 3);
    if (h.nbody > 0) {
        if (h.nbody > r->cbody) {
            FolBody* nb = realloc(r->bodies, (size_t)h.nbody * sizeof *nb);
            if (!nb) return false;
            r->bodies = nb;
            r->cbody = h.nbody;
        }
        GET(r->body, (size_t)r->nseg * sizeof(int));
        GET(r->rel_q, (size_t)r->nseg * sizeof(float) * 4);
        GET(r->rel_p, (size_t)r->nseg * sizeof(vec3));
        GET(r->bodies, (size_t)h.nbody * sizeof(FolBody));
    } else {
        for (int i = 0; i < r->nseg; i++) r->body[i] = -1;
    }
    r->nbody = h.nbody;
    if (h.nfall) {
        GET(r->leaf_off, (size_t)r->nleaf);
        GET(r->fall, (size_t)r->nleaf * sizeof(FolFall));
    } else memset(r->leaf_off, 0, (size_t)(r->nleaf ? r->nleaf : 1));
    r->nfall = h.nfall;
    r->destroyed = h.destroyed != 0;
    r->broken = h.broken;
    int nev = 0;
    GET(&nev, sizeof(int));
    for (int e = 0; e < nev; e++) {
        DestrEvent ev;
        GET(&ev, sizeof ev);
        destruction_push_event(s, &ev);
    }
#undef GET
    r->serial++;
    return true;
}

// --- SimType -------------------------------------------------------------------------------------------------------

static bool prt_sync(Scene* s, const FoliagePlant* p, PRT* r) {
    uint64_t key = 1469598103934665603ull;
    key = fnv(key, &s->foliage->revision, sizeof s->foliage->revision);
    key = fnv(key, &p->phys, sizeof p->phys);
    key = fnv(key, &p->seg_count, sizeof p->seg_count);
    key = fnv(key, &p->leaf_count, sizeof p->leaf_count);
    key = fnv(key, p->object, strlen(p->object));
    int obj = find_object(s, p->object);
    if (obj < 0) return false;
    if (r->key == key && r->th) {
        r->obj = obj;
        return true;
    }
    prt_free(r);
    r->key = key;
    r->obj = obj;
    r->last_frame = INT32_MIN;
    if (!prt_build(r, p)) {
        prt_free(r);
        return false;
    }
    prt_reset_state(r);
    return true;
}

static bool fol_rt_sync(Scene* s) {
    FoliageData* d = s->foliage;
    if (!d->rt) d->rt = calloc(1, sizeof *d->rt);
    struct FoliageRuntime* rt = d->rt;
    if (!rt) return false;
    if (rt->count != d->count) {
        for (int i = d->count; i < rt->count; i++) prt_free(&rt->items[i]);
        PRT* n = realloc(rt->items, (size_t)(d->count ? d->count : 1) * sizeof *n);
        if (!n) return false;
        for (int i = rt->count; i < d->count; i++) memset(&n[i], 0, sizeof n[i]);
        rt->items = n;
        rt->count = d->count;
    }
    return true;
}

typedef struct PlantJobs {
    StepCtx* cx;
    int* todo;
} PlantJobs;

static void plant_job(void* arg, int k) {
    PlantJobs* j = arg;
    int i = j->todo[k];
    Scene* s = j->cx->s;
    plant_step(j->cx, &s->foliage->items[i], &s->foliage->rt->items[i], i);
}

static int fol_start_frame(const Scene* s) { return s->rigid.frame_start; }

static float seg_dist2(vec3 p, vec3 a, vec3 b) {
    vec3 ab = v3_sub(b, a);
    float l2 = v3_dot(ab, ab), t = l2 > 0.0f ? v3_dot(v3_sub(p, a), ab) / l2 : 0.0f;
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    vec3 d = v3_sub(p, v3_add(a, v3_scale(ab, t)));
    return v3_dot(d, d);
}

// A moving rigid body (its bounding sphere) that touches the trunk or a main branch with at least `impulse` of
// momentum. Plants have no rigid body of their own (the bodies pass through them; colliders bend them).
static bool rigid_hits_plant(const Scene* s, const FoliagePlant* p, PRT* r, float impulse) {
    mat4 W = object_matrix(&s->objects[r->obj]);
    bool posed = false;
    for (int o = 0; o < s->object_count; o++) {
        const Object* ob = &s->objects[o];
        if (o == r->obj || ob->rigid.type != RB_ACTIVE) continue;
        vec3 v, w;
        if (!rigid_body_velocity(s, o, &v, &w) || ob->rigid.mass * v3_len(v) < impulse) continue;
        vec3 lo, hi;
        object_world_bounds(s, ob, &lo, &hi);
        vec3 c = v3_scale(v3_add(lo, hi), 0.5f);
        float rad = 0.5f * v3_len(v3_sub(hi, lo));
        if (!posed) fk(p, r), posed = true;
        for (int i = 0; i < p->seg_count; i++) {
            if (p->seg[i].level > 1) continue;
            float reach = rad + p->seg[i].r0;
            if (seg_dist2(c, mat4_mul_point(W, seg_point(p, r, i, 0.0f)), mat4_mul_point(W, seg_point(p, r, i, 1.0f))) <= reach * reach)
                return true;
        }
    }
    return false;
}

// Destroy requests from the rest of the physics: a rigid body hit on the plant, the dynamic fracture of its trunk.
static void read_hits(Scene* s) {
    FoliageData* d = s->foliage;
    const RigidContact* ct = NULL;
    int nc = rigid_frame_contacts(s, &ct);
    const DestrEvent* ev = NULL;
    int ne = destruction_frame_events(s, &ev);
    bool any_active = false;
    for (int o = 0; o < s->object_count && !any_active; o++) any_active = s->objects[o].rigid.type == RB_ACTIVE;
    for (int i = 0; i < d->count; i++) {
        const FoliagePlant* p = &d->items[i];
        PRT* r = &d->rt->items[i];
        if (!r->th || r->destroyed) continue;
        if (p->phys.hit_impulse > 0.0f)
            for (int c = 0; c < nc; c++)
                if ((ct[c].a == r->obj || ct[c].b == r->obj) && ct[c].impulse >= p->phys.hit_impulse) r->destroy_pending = true;
        if (p->phys.hit_impulse > 0.0f && any_active && !r->destroy_pending && rigid_hits_plant(s, p, r, p->phys.hit_impulse))
            r->destroy_pending = true;
        if (p->trunk_object[0]) {
            int to = find_object(s, p->trunk_object);
            for (int e = 0; e < ne; e++)
                if (ev[e].kind == DESTR_EV_SWAP && to >= 0 && ev[e].object == to) r->destroy_pending = true;
        }
    }
}

typedef struct DeformAll {
    Scene* s;
    float time;
} DeformAll;

static void deform_all_job(void* arg, int i) {
    DeformAll* a = arg;
    FoliageData* d = a->s->foliage;
    PRT* r = &d->rt->items[i];
    if (r->th && r->obj >= 0) plant_deform(a->s, &d->items[i], r, a->time);
}

static void foliage_evaluate(Scene* s) {
    FoliageData* d = s->foliage;
    if (!d || !d->count) return;
    double tsim0 = tl_time_seconds();
    if (!fol_rt_sync(s)) return;
    struct FoliageRuntime* rt = d->rt;
    int frame = s->frame_current, start = fol_start_frame(s);
    float time = (float)(frame - start) / (s->fps > 0 ? s->fps : 24.0f);
    int* todo = malloc((size_t)d->count * sizeof *todo);
    if (!todo) return;
    int ntodo = 0;
    bool any_sync = false;
    for (int i = 0; i < d->count; i++) {
        PRT* r = &rt->items[i];
        if (!prt_sync(s, &d->items[i], r)) continue;
        any_sync = true;
        if (r->last_frame == frame) continue;
        const FFrame* cf = prt_cached(r, frame);
        if (cf && prt_restore(r, cf, s)) {
            r->last_frame = frame;
            continue;
        }
        if (frame <= start) {
            prt_reset_state(r);
            r->nev = 0;
            r->last_frame = frame;
            prt_store(r, frame);
            continue;
        }
        if (r->last_frame == frame - 1) {
            todo[ntodo++] = i;
            continue;
        }
        // a jump without catch_up: the nearest cached frame before, or the start (the app's sim_background_tick then
        // steps the frames up to it: foliage_pending). Already there: nothing to do. Before, every evaluation of the
        // frame restored (or reset) the state again and bumped the serial: after an edit dropped the cache the plant
        // never moved on and the Rendered viewport restarted on every UI frame.
        const FFrame* best = NULL;
        for (int k = r->nframes - 1; k >= 0 && !best; k--)
            if (r->frames[k].frame < frame) best = &r->frames[k];
        int at = best ? best->frame : start;
        if (r->last_frame == at) continue;
        if (!(best && prt_restore(r, best, s))) prt_reset_state(r);
        r->last_frame = at;
    }
    if (ntodo && any_sync) {
        read_hits(s);
        bool need_world = false;
        for (int k = 0; k < ntodo; k++) need_world |= true;
        if (need_world) phys_world_build(&rt->world, s, (float)frame, PHYS_WORLD_ALL);
        PhysWeights wts;
        phys_weights_defaults(&wts);
        StepCtx cx;
        memset(&cx, 0, sizeof cx);
        cx.s = s;
        cx.world = &rt->world;
        cx.weights = &wts;
        cx.frame = frame;
        cx.time = time;
        for (int i = 0; i < s->object_count && !cx.has_cam; i++)
            if (s->objects[i].type == OBJ_CAMERA && s->objects[i].visible) {
                cx.cam = object_matrix(&s->objects[i]);
                cx.has_cam = true;
            }
        PlantJobs jobs = { &cx, todo };
        if (ntodo > 1) tl_parallel_for(ntodo, plant_job, &jobs);
        else plant_job(&jobs, 0);
        for (int k = 0; k < ntodo; k++) {
            PRT* r = &rt->items[todo[k]];
            for (int e = 0; e < r->nev; e++) destruction_push_event(s, &r->ev[e]);
            r->last_frame = frame;
            prt_store(r, frame);
        }
    }
    free(todo);
    // the deformed meshes, every plant in parallel (each serial inside)
    double td0 = tl_time_seconds();
    DeformAll da = { s, time };
    if (d->count > 1) tl_parallel_for(d->count, deform_all_job, &da);
    else deform_all_job(&da, 0);
    if (getenv("TLENDER_FOLIAGE_PROFILE"))
        printf("    vegetação: simulação %.2f ms, deformação %.2f ms\n", (td0 - tsim0) * 1e3, (tl_time_seconds() - td0) * 1e3);
}

static int foliage_catch_up(Scene* s, int frame) {
    FoliageData* d = s->foliage;
    if (!d || !d->count || !d->rt || d->rt->catching) return 0;
    int from = INT32_MAX, start = fol_start_frame(s);
    for (int i = 0; i < d->rt->count; i++) {
        const PRT* r = &d->rt->items[i];
        if (!r->th || prt_cached(r, frame)) continue;
        int last = start;
        for (int k = r->nframes - 1; k >= 0; k--)
            if (r->frames[k].frame < frame) {
                last = r->frames[k].frame;
                break;
            }
        if (last < from) from = last;
    }
    if (from == INT32_MAX || from >= frame - 1) return 0;
    d->rt->catching = 1;
    int keep = s->frame_current, n = 0;
    for (int f = from; f < frame; f++) {
        s->frame_current = f;
        anim_evaluate_scene(s, (float)f);
        scene_evaluate(s, -1);
        n++;
    }
    s->frame_current = keep;
    d->rt->catching = 0;
    return n;
}

// The first frame a plant must step to show `frame` (sim_background_tick, a slice per UI frame in the app); INT_MAX when
// every plant has it (cached, or its live state is there).
static int foliage_pending(Scene* s, int frame) {
    FoliageData* d = s->foliage;
    if (!d || !d->count || !d->rt) return 0x7fffffff;
    int start = fol_start_frame(s), from = 0x7fffffff;
    if (frame <= start) return from;
    for (int i = 0; i < d->rt->count; i++) {
        const PRT* r = &d->rt->items[i];
        if (!r->th || r->last_frame == frame || prt_cached(r, frame)) continue;
        int f = r->last_frame >= start && r->last_frame < frame ? r->last_frame + 1 : start + 1;
        if (f < from) from = f;
    }
    return from;
}

static int foliage_count(const Scene* s) { return s->foliage ? s->foliage->count : 0; }
static void foliage_instance(const Scene* s, int i, char* name, int cap, int* object) {
    const FoliagePlant* p = foliage_get(s, i);
    if (!p) return;
    snprintf(name, (size_t)cap, "%s", p->object);
    if (object) *object = find_object(s, p->object);
}
static void foliage_reset(Scene* s, int i) {
    FoliageData* d = s->foliage;
    if (!d || !d->rt) return;
    for (int k = 0; k < d->rt->count; k++)
        if ((i < 0 || k == i) && !d->rt->items[k].baked) prt_free_cache(&d->rt->items[k]);
}
static bool foliage_bake(Scene* s, int i, int task_id, char* err, int cap) {
    FoliageData* d = s->foliage;
    if (!d || i < 0 || i >= d->count) return true;
    if (d->rt && i < d->rt->count) prt_free_cache(&d->rt->items[i]);
    int keep = s->frame_current, start = s->rigid.frame_start, end = s->rigid.frame_end;
    for (int f = start; f <= end; f++) {
        if (task_id && task_cancel_requested(task_id)) {
            if (err) snprintf(err, (size_t)cap, "%s", N_("Cancelado"));
            s->frame_current = keep;
            return false;
        }
        s->frame_current = f;
        anim_evaluate_scene(s, (float)f);
        scene_evaluate(s, -1);
        if (task_id) task_set_progress(task_id, (float)(f - start + 1) / (float)(end - start + 1));
    }
    if (d->rt && i < d->rt->count) d->rt->items[i].baked = true;
    s->frame_current = keep;
    anim_evaluate_scene(s, (float)keep);
    scene_evaluate(s, -1);
    return true;
}
static void foliage_free_bake(Scene* s, int i) {
    FoliageData* d = s->foliage;
    if (!d || !d->rt || i < 0 || i >= d->rt->count) return;
    d->rt->items[i].baked = false;
    prt_free_cache(&d->rt->items[i]);
}
static int foliage_frame_states(const Scene* s, int i, int start, int count, uint8_t* out) {
    memset(out, SIM_FRAME_NONE, (size_t)count);
    const FoliageData* d = s->foliage;
    if (!d || !d->rt || i < 0 || i >= d->rt->count) return count;
    const PRT* r = &d->rt->items[i];
    for (int k = 0; k < r->nframes; k++) {
        int f = r->frames[k].frame - start;
        if (f >= 0 && f < count) out[f] = r->baked ? SIM_FRAME_BAKED : SIM_FRAME_CACHED;
    }
    return count;
}

void foliage_stats(const Scene* s, int index, FoliageStats* out) {
    memset(out, 0, sizeof *out);
    const FoliagePlant* p = foliage_get(s, index);
    if (!p) return;
    out->segments = p->seg_count;
    out->leaves = p->leaf_count;
    const FoliageData* d = s->foliage;
    if (!d->rt || index >= d->rt->count) return;
    const PRT* r = &d->rt->items[index];
    out->broken = r->broken;
    out->falling_leaves = r->nfall;
    out->bodies = r->nbody;
    out->frames_cached = r->nframes;
    out->memory = r->cache_bytes + (size_t)r->nseg * 160 + (size_t)r->nleaf * 64;
    out->ms_step = r->ms;
}

static void foliage_sim_stats(const Scene* s, int i, SimStats* out) {
    FoliageStats st;
    foliage_stats(s, i, &st);
    out->elements = st.segments + st.leaves;
    out->frames_cached = st.frames_cached;
    out->memory = st.memory;
    out->ms_step = st.ms_step;
    const FoliageData* d = s->foliage;
    if (d && d->rt && i < d->rt->count) out->baked = d->rt->items[i].baked;
    snprintf(out->info, sizeof out->info, TR("%d segmentos, %d folhas, %d galhos quebrados, %d folhas caindo"), st.segments, st.leaves,
             st.broken, st.falling_leaves);
}

static void foliage_scene_freed(Scene* s) {
    foliage_data_free(s->foliage);
    s->foliage = NULL;
}

void foliage_sim_register(void) {
    SimType t;
    memset(&t, 0, sizeof t);
    t.id = "FOLIAGE";
    t.name = N_("Vegetação");
    t.stage = SIM_STAGE_GEOMETRY;
    t.order = 30;
    t.count = foliage_count;
    t.instance = foliage_instance;
    t.evaluate = foliage_evaluate;
    t.catch_up = foliage_catch_up;
    t.pending = foliage_pending;
    t.reset = foliage_reset;
    t.bake = foliage_bake;
    t.free_bake = foliage_free_bake;
    t.frame_states = foliage_frame_states;
    t.stats = foliage_sim_stats;
    t.scene_freed = foliage_scene_freed;
    sim_type_register(&t);
}

void foliage_destroy(Scene* s, int index) {
    FoliageData* d = s->foliage;
    if (!d || index < 0 || index >= d->count || !fol_rt_sync(s)) return;
    PRT* r = &d->rt->items[index];
    if (!prt_sync(s, &d->items[index], r)) return;
    r->destroy_pending = true;
}

bool foliage_segment_state(const Scene* s, int index, int segment, vec3* tip, float* angle) {
    const FoliageData* d = s->foliage;
    const FoliagePlant* p = foliage_get(s, index);
    if (!p || !d->rt || index >= d->rt->count || segment < 0 || segment >= p->seg_count) return false;
    PRT* r = &d->rt->items[index];
    if (!r->th) return false;
    fk(p, r);
    if (tip) *tip = mat4_mul_point(object_matrix(&s->objects[r->obj]), seg_point(p, r, segment, 1.0f));
    if (angle) *angle = sqrtf(r->th[segment][0] * r->th[segment][0] + r->th[segment][2] * r->th[segment][2]);
    return true;
}

float foliage_segment_frequency(const Scene* s, int index, int segment) {
    const FoliageData* d = s->foliage;
    if (!d || !d->rt || index >= d->rt->count) return 0.0f;
    const PRT* r = &d->rt->items[index];
    if (!r->k || segment < 0 || segment >= r->nseg) return 0.0f;
    return sqrtf(r->k[segment] / r->I[segment]) / (2.0f * FOL_PI);
}

// --- .tlend v43 ------------------------------------------------------------------------------------------------------

void foliage_save(FILE* f, const Scene* s) {
    const FoliageData* d = s->foliage;
    if (!d || !d->count) return;
    fprintf(f, "foliage %d\n", d->count);
    char buf[2048];
    for (int i = 0; i < d->count; i++) {
        const FoliagePlant* p = &d->items[i];
        fprintf(f, "fp %d %d %u\n", p->seg_count, p->leaf_count, p->bind_count);
        fprintf(f, "fpo %s\n", p->object);
        fprintf(f, "fpt %s\n", p->trunk_object);
        foliage_gen_params(&p->gen, buf, sizeof buf);
        fprintf(f, "fgen %s\n", buf);
        foliage_phys_params(&p->phys, buf, sizeof buf);
        fprintf(f, "fphys %s\n", buf);
        // a generated plant is made again from its settings; a detected skeleton is written
        if (p->gen.shape != PLANT_MESH) continue;
        for (int k = 0; k < p->seg_count; k++) {
            const FolSegment* g = &p->seg[k];
            fprintf(f, "fs %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %d %d\n", g->head.x, g->head.y, g->head.z, g->dir.x, g->dir.y,
                    g->dir.z, g->length, g->r0, g->r1, g->parent, g->level);
        }
        for (uint32_t v = 0; v < p->bind_count; v += 32) {
            fprintf(f, "fb");
            for (uint32_t q = v; q < v + 32 && q < p->bind_count; q++) fprintf(f, " %u", p->bind[q]);
            fputc('\n', f);
        }
    }
    fprintf(f, "fend\n");
}

static bool fline(FILE* f, char** line, size_t* cap) {
    size_t len = 0;
    if (!*line || *cap < 256) {
        char* n = realloc(*line, 4096);
        if (!n) return false;
        *line = n;
        *cap = 4096;
    }
    (*line)[0] = 0;
    for (;;) {
        if (!fgets(*line + len, (int)(*cap - len), f)) break;
        len += strlen(*line + len);
        if (len && (*line)[len - 1] == '\n') break;
        if (len + 1 >= *cap) {
            char* n = realloc(*line, *cap * 2);
            if (!n) return false;
            *line = n;
            *cap *= 2;
        }
    }
    while (len && ((*line)[len - 1] == '\n' || (*line)[len - 1] == '\r')) (*line)[--len] = 0;
    return len > 0 || !feof(f);
}

bool foliage_load(FILE* f, char** line, size_t* cap, Scene* s) {
    int count = 0;
    if (sscanf(*line, "foliage %d", &count) != 1 || count < 0 || count > 1000000) return false;
    FoliageData* d = foliage_data(s);
    if (!d) return false;
    for (int i = 0; i < count; i++) {
        FoliagePlant p;
        memset(&p, 0, sizeof p);
        foliage_gen_defaults(&p.gen, PLANT_TREE);
        foliage_phys_defaults(&p.phys, PLANT_TREE);
        int ns = 0, nl = 0;
        unsigned nb = 0;
        if (!fline(f, line, cap) || sscanf(*line, "fp %d %d %u", &ns, &nl, &nb) != 3 || ns < 0 || nl < 0 || ns > 10000000) return false;
        if (!fline(f, line, cap) || strncmp(*line, "fpo", 3) != 0) return false;
        snprintf(p.object, sizeof p.object, "%s", (*line)[3] ? *line + 4 : "");
        if (!fline(f, line, cap) || strncmp(*line, "fpt", 3) != 0) return false;
        snprintf(p.trunk_object, sizeof p.trunk_object, "%s", (*line)[3] ? *line + 4 : "");
        if (!fline(f, line, cap) || strncmp(*line, "fgen", 4) != 0) return false;
        foliage_gen_set_params(&p.gen, *line + 5);
        if (!fline(f, line, cap) || strncmp(*line, "fphys", 5) != 0) return false;
        foliage_phys_set_params(&p.phys, *line + 6);
        if (p.gen.shape == PLANT_MESH) {
            p.seg = calloc((size_t)(ns ? ns : 1), sizeof *p.seg);
            p.bind = calloc(nb ? nb : 1, sizeof *p.bind);
            if (!p.seg || !p.bind) {
                plant_free(&p);
                return false;
            }
            p.seg_count = ns;
            p.bind_count = nb;
            for (int k = 0; k < ns; k++) {
                FolSegment* g = &p.seg[k];
                if (!fline(f, line, cap) || sscanf(*line, "fs %f %f %f %f %f %f %f %f %f %d %d", &g->head.x, &g->head.y, &g->head.z,
                                                   &g->dir.x, &g->dir.y, &g->dir.z, &g->length, &g->r0, &g->r1, &g->parent,
                                                   &g->level) != 11 ||
                    g->parent >= k) {
                    plant_free(&p);
                    return false;
                }
            }
            uint32_t v = 0;
            while (v < nb) {
                if (!fline(f, line, cap) || strncmp(*line, "fb", 2) != 0) {
                    plant_free(&p);
                    return false;
                }
                const char* q = *line + 2;
                char* end;
                while (v < nb) {
                    unsigned long x = strtoul(q, &end, 10);
                    if (end == q) break;
                    p.bind[v++] = (uint32_t)x;
                    q = end;
                }
            }
        }
        if (d->count == d->cap) {
            int c = d->cap ? d->cap * 2 : 8;
            FoliagePlant* n = realloc(d->items, (size_t)c * sizeof *n);
            if (!n) {
                plant_free(&p);
                return false;
            }
            d->items = n;
            d->cap = c;
        }
        d->items[d->count++] = p;
    }
    if (!fline(f, line, cap) || strcmp(*line, "fend") != 0) return false;
    // generated plants: their skeleton and binding again from the settings (the mesh in the file is the same)
    for (int i = 0; i < d->count; i++) {
        FoliagePlant* p = &d->items[i];
        if (p->gen.shape == PLANT_MESH || p->seg) continue;
        GenBuf b;
        generate(&p->gen, &b);
        p->seg = b.seg;
        p->seg_count = b.nseg;
        p->leaf = b.leaf;
        p->leaf_count = b.nleaf;
        // the binding: rebuild the same mesh in a scratch mesh (deterministic) and keep only the binding
        Mesh tmp;
        mesh_reset(&tmp);
        uint32_t* bind = NULL;
        uint32_t nbind = 0;
        build_mesh(&tmp, p->seg, p->seg_count, p->leaf, p->leaf_count, p->gen.sides,
                   p->gen.leaf_aspect > 0.05f ? p->gen.leaf_aspect : 0.5f, &bind, &nbind);
        mesh_free(&tmp);
        p->bind = bind;
        p->bind_count = nbind;
    }
    d->revision++;
    return true;
}

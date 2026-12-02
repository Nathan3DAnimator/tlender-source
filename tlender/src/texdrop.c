// Dropping a texturing asset on the painted mesh (texdrop.h).
#include "texdrop.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "mesh.h"
#include "platform.h"
#include "scene.h"
#include "texbrush.h"
#include "texcomp.h"
#include "texgeom.h"

#define ID_TOLERANCE 0.04f // the Color Selection's tolerance of a dropped ID region (8-bit ID colors are 1/255 apart)

const char* texdrop_mode_name(int mode) {
    static const char* const names[TDROP_COUNT] = { N_("Automático"), N_("Texture set"), N_("ID de cor"), N_("Ilha UV"),
                                                   N_("Parte da malha") };
    return mode >= 0 && mode < TDROP_COUNT ? names[mode] : names[0];
}

void texdrop_cache_free(TexDropCache* c) {
    if (!c) return;
    free(c->groups[0]);
    free(c->groups[1]);
    free(c->idx);
    free(c->on);
    memset(c, 0, sizeof *c);
}

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const unsigned char* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

// --- ID map ---

static const TexImage* id_map(const TexSet* t, int tile) {
    if (!t || !t->maps || tile < 0 || tile >= t->maps->tile_count) return NULL;
    const TexImage* im = &t->maps->tiles[tile].map[MESHMAP_ID];
    return im->data && im->channels >= 3 && im->width > 0 && im->height > 0 ? im : NULL;
}

static int uv_tile(const TexSet* t, float u, float v) {
    if (!t->udim) return 0;
    return texset_tile_index(t, 1001 + (int)floorf(u) + 10 * (int)floorf(v));
}

bool texdrop_id_at(const TexSet* t, float u, float v, float out[3]) {
    const TexImage* im = id_map(t, uv_tile(t, u, v));
    if (!im) return false;
    int x = (int)((u - floorf(u)) * (float)im->width), y = (int)((v - floorf(v)) * (float)im->height);
    x = x < 0 ? 0 : x >= im->width ? im->width - 1 : x;
    y = y < 0 ? 0 : y >= im->height ? im->height - 1 : y;
    const float* c = im->data + ((size_t)y * im->width + x) * im->channels;
    out[0] = c[0], out[1] = c[1], out[2] = c[2];
    return true;
}

static bool same_color(const float* a, const float* b, float tol) {
    return fabsf(a[0] - b[0]) <= tol && fabsf(a[1] - b[1]) <= tol && fabsf(a[2] - b[2]) <= tol;
}

int texdrop_id_colors(const TexSet* t, int cap) {
    const TexImage* im = id_map(t, 0);
    if (!im || cap < 1) return 0;
    float seen[16][3];
    int n = 0;
    if (cap > 16) cap = 16;
    size_t total = (size_t)im->width * im->height, step = total / 4096 + 1;
    for (size_t i = 0; i < total && n < cap; i += step) {
        const float* c = im->data + i * im->channels;
        if (c[0] + c[1] + c[2] <= 0.0f) continue; // the empty space between the islands
        bool known = false;
        for (int k = 0; k < n && !known; k++) known = same_color(seen[k], c, ID_TOLERANCE);
        if (!known) memcpy(seen[n++], c, sizeof seen[0]);
    }
    return n;
}

// --- Picking ---

static const int* groups_of(TexDropCache* c, const Mesh* m, bool uv) {
    uint64_t key = fnv(1469598103934665603ull, &m->revision, sizeof m->revision);
    key = fnv(key, &m->rindex_count, sizeof m->rindex_count);
    if (c->mesh != m || c->mesh_key != key) {
        free(c->groups[0]);
        free(c->groups[1]);
        c->groups[0] = c->groups[1] = NULL;
        c->mesh = m;
        c->mesh_key = key;
        c->region_key = 0;
    }
    if (!c->groups[uv]) c->groups[uv] = texpaint_tri_groups(m, uv);
    return c->groups[uv];
}

static int set_of_slot(const TexProject* p, int slot) {
    for (int i = 0; i < p->set_count; i++)
        if (p->sets[i].slot == slot) return i;
    return -1;
}

static void tri_uv(const Mesh* m, uint32_t tri, float b1, float b2, float* u, float* v) {
    const float* ua = m->uv[m->rindices[3 * tri]];
    const float* ub = m->uv[m->rindices[3 * tri + 1]];
    const float* uc = m->uv[m->rindices[3 * tri + 2]];
    float b0 = 1.0f - b1 - b2;
    *u = ua[0] * b0 + ub[0] * b1 + uc[0] * b2;
    *v = ua[1] * b0 + ub[1] * b1 + uc[1] * b2;
}

bool texdrop_pick(Scene* s, TexProject* p, const TexDepth* depth, float x, float y, int mode, TexDropCache* c,
                  TexDropTarget* out) {
    memset(out, 0, sizeof *out);
    if (!s || !p || !depth || !c) return false;
    const Mesh* m = texcomp_mesh(s, p, NULL);
    uint32_t tri;
    float b1, b2;
    if (!m || !m->uv || !texdepth_pick(depth, m, x, y, &tri, &b1, &b2)) return false;
    uint32_t f = m->tri_face ? m->tri_face[tri] : 0;
    int slot = m->face_mat && f < m->face_count ? m->face_mat[f] : 0;
    int si = set_of_slot(p, slot);
    if (si < 0) return false;
    const TexSet* t = &p->sets[si];
    out->set = si;
    out->tri = tri;
    if (mode == TDROP_AUTO) mode = texdrop_id_colors(t, 3) >= 2 ? TDROP_ID : TDROP_SET;
    if (mode == TDROP_ID) {
        float u, v;
        tri_uv(m, tri, b1, b2, &u, &v);
        if (!texdrop_id_at(t, u, v, out->id)) mode = TDROP_SET; // not baked: the whole set
    }
    if (mode == TDROP_UV_ISLAND || mode == TDROP_MESH_PART) {
        const int* g = groups_of(c, m, mode == TDROP_UV_ISLAND);
        if (!g) mode = TDROP_SET;
        else out->group = g[tri];
    }
    out->mode = mode;
    out->valid = true;
    return true;
}

// --- The region ---

typedef struct RegionCtx {
    const Mesh* m;
    const TexSet* t;
    const TexDropTarget* tg;
    const int* g;
    uint8_t* on;
    uint32_t n;
} RegionCtx;

static void region_job(void* arg, int k) {
    RegionCtx* r = arg;
    uint32_t a = (uint32_t)((uint64_t)r->n * k / 64), b = (uint32_t)((uint64_t)r->n * (k + 1) / 64);
    const Mesh* m = r->m;
    for (uint32_t i = a; i < b; i++) {
        uint32_t f = m->tri_face ? m->tri_face[i] : 0;
        int slot = m->face_mat && f < m->face_count ? m->face_mat[f] : 0;
        bool in = slot == r->t->slot;
        if (in && r->tg->mode == TDROP_ID) {
            float u, v, c[3];
            tri_uv(m, i, 1.0f / 3.0f, 1.0f / 3.0f, &u, &v);
            in = texdrop_id_at(r->t, u, v, c) && same_color(c, r->tg->id, ID_TOLERANCE);
        } else if (in && r->g) {
            in = r->g[i] == r->tg->group;
        }
        r->on[i] = in;
    }
}

static bool region_on(Scene* s, TexProject* p, const TexDropTarget* tg, TexDropCache* c, const Mesh** mesh) {
    const Mesh* m = texcomp_mesh(s, p, NULL);
    if (!m || !tg || !tg->valid || tg->set < 0 || tg->set >= p->set_count || !m->uv) return false;
    *mesh = m;
    const TexSet* t = &p->sets[tg->set];
    const int* g = tg->mode == TDROP_UV_ISLAND || tg->mode == TDROP_MESH_PART ? groups_of(c, m, tg->mode == TDROP_UV_ISLAND) : NULL;
    uint64_t key = fnv(1469598103934665603ull, &m, sizeof m);
    key = fnv(key, &m->revision, sizeof m->revision);
    key = fnv(key, &tg->set, sizeof tg->set);
    key = fnv(key, &tg->mode, sizeof tg->mode);
    if (tg->mode == TDROP_ID) key = fnv(key, tg->id, sizeof tg->id);
    if (g) key = fnv(key, &tg->group, sizeof tg->group);
    if (t->maps) key = fnv(key, &t->maps->serial, sizeof t->maps->serial);
    key |= 1;
    uint32_t n = m->rindex_count / 3;
    if (c->region_key == key && c->ntri == n && c->on) return true;
    uint8_t* on = realloc(c->on, n ? n : 1);
    if (!on) return false;
    c->on = on;
    c->ntri = n;
    RegionCtx r = { m, t, tg, g, on, n };
    tl_parallel_for(64, region_job, &r);
    uint32_t count = 0;
    for (uint32_t i = 0; i < n; i++) count += on[i];
    if (c->idx_cap < count * 3) {
        uint32_t* idx = realloc(c->idx, sizeof(uint32_t) * (size_t)(count * 3 ? count * 3 : 1));
        if (!idx) return false;
        c->idx = idx;
        c->idx_cap = count * 3;
    }
    uint32_t w = 0;
    for (uint32_t i = 0; i < n; i++)
        if (on[i]) {
            c->idx[w++] = m->rindices[3 * i];
            c->idx[w++] = m->rindices[3 * i + 1];
            c->idx[w++] = m->rindices[3 * i + 2];
        }
    c->idx_count = w;
    c->region_key = key;
    return true;
}

bool texdrop_region(Scene* s, TexProject* p, const TexDropTarget* tg, TexDropCache* c, const uint32_t** idx,
                    uint32_t* count, uint64_t* key) {
    const Mesh* m;
    if (!region_on(s, p, tg, c, &m)) return false;
    *idx = c->idx;
    *count = c->idx_count;
    *key = c->region_key;
    return true;
}

bool texdrop_mask_layer(Scene* s, TexProject* p, TexSet* t, int layer, const TexDropTarget* tg, TexDropCache* c) {
    if (!tg || !tg->valid || tg->mode == TDROP_SET || layer < 0 || layer >= t->layer_count) return tg && tg->valid;
    TexPaintData* d = texpaint_data(s);
    TexLayer* l = &t->layers[layer];
    if (!d) return false;
    if (tg->mode == TDROP_ID) {
        if (!l->has_mask) texlayer_add_mask(d, l, 0);
        TexEffect* e = texlayer_add_effect(d, l, true, TFX_COLOR_SELECT);
        if (!e) return false;
        memcpy(e->pick[0], tg->id, sizeof e->pick[0]);
        e->pick_count = 1;
        e->pick_tolerance = ID_TOLERANCE;
        snprintf(e->name, sizeof e->name, "%s", TR("Seleção de cor"));
        texlayer_touch(l);
        texset_touch(t);
        return true;
    }
    const Mesh* m;
    if (!region_on(s, p, tg, c, &m)) return false;
    bool had = l->has_mask;
    if (!had) texlayer_add_mask(d, l, 0);
    int active = t->active, eff = t->active_effect;
    bool am = t->active_mask;
    t->active = layer;
    t->active_mask = true;
    t->active_effect = -1;
    TexBrush b;
    texbrush_default(&b);
    b.mask_value = 1.0f;
    b.opacity = 1.0f;
    b.flow = 1.0f;
    bool ok = texpaint_fill_tris(s, p, t, &b, c->on);
    t->active = active;
    t->active_mask = am;
    t->active_effect = eff;
    texlayer_touch(l);
    texset_touch(t);
    return ok;
}

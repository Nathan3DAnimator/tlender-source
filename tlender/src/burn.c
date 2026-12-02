// Burning and the wet layer (burn.h): the stages of the Burn and Wet Layer modifiers, their runtimes and the SimType.
#include "burn.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "icons_raster.h"
#include "mesh.h"
#include "mesh_attr.h"
#include "nodes.h"
#include "material.h"
#include "mod_mesh.h"
#include "modifier.h"
#include "modifier_eval.h"
#include "modifier_types.h"
#include "physics.h"
#include "platform.h"
#include "scene.h"
#include "sim.h"
#include "smoke_sim.h"
#include "volume_grid.h"

#define BURN_INF 1e30f

static uint32_t g_uid_next = 1;
uint32_t burn_new_uid(void) {
    uint32_t u = (uint32_t)(tl_time_seconds() * 1000.0) * 2654435761u ^ (g_uid_next++ * 40503u);
    return u ? u : 1;
}

void burn_settings_defaults(BurnSettings* b) {
    memset(b, 0, sizeof *b);
    b->uid = burn_new_uid();
    b->mode = BURN_MODE_CHAR;
    b->sources = BURN_SRC_OBJECT | BURN_SRC_GROUP | BURN_SRC_FIRE | BURN_SRC_SPREAD;
    b->emit_fire = true;
    b->layer = true;
    b->remove_faces = true;
    snprintf(b->ignite_group, sizeof b->ignite_group, "ignite");
    b->ignite_radius = 0.15f;
    b->speed = 0.06f;
    b->upward = 0.6f;
    b->fuel = 3.0f;
    b->ember_width = 0.04f;
    b->noise = 0.5f;
    b->noise_scale = 0.2f;
    b->char_color[0] = 0.018f, b->char_color[1] = 0.016f, b->char_color[2] = 0.014f;
    b->scorch_color[0] = 0.20f, b->scorch_color[1] = 0.09f, b->scorch_color[2] = 0.03f;
    b->ember_temperature = 1450.0f;
    b->ember_strength = 6.0f;
    b->consume_delay = 1.2f;
    b->curl = 0.03f;
    b->fire_amount = 1.0f;
    b->catch_distance = 0.06f;
    b->fire_threshold = 0.25f;
    b->wet_resist = 1.0f;
    b->edge_noise = 0.4f;
    b->frame_start = 1;
    b->frame_end = 250;
}

void wetlayer_settings_defaults(WetLayerSettings* w) {
    memset(w, 0, sizeof *w);
    w->uid = burn_new_uid();
    snprintf(w->attribute, sizeof w->attribute, "wetness");
    w->strength = 1.0f;
    w->dry_time = 6.0f;
    w->darken = 0.45f;
    w->roughness = 0.06f;
    w->tint[0] = w->tint[1] = w->tint[2] = 1.0f;
    w->edge = 0.15f;
    w->noise = 0.35f;
    w->noise_scale = 8.0f;
}

static float smoothstep(float a, float b, float x) {
    if (b <= a) return x >= b ? 1.0f : 0.0f;
    float t = (x - a) / (b - a);
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    return t * t * (3.0f - 2.0f * t);
}
static float clampf_(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

static float ember_time(const BurnSettings* b) { return fmaxf(b->ember_width / fmaxf(b->speed, 1e-4f), 1e-3f); }

void burn_attrs_at(const BurnSettings* b, float a, float fw, float* chr, float* ember, float* burn) {
    float te = ember_time(b), tf = fmaxf(b->fuel * fw, 1e-3f);
    float rise = smoothstep(0.0f, 0.12f * te, a);
    if (b->mode == BURN_MODE_CONSUME) {
        float d = fmaxf(b->consume_delay, 0.25f * te);
        *chr = smoothstep(-0.8f * te, 0.7f * d, a);
        float x = (a - d) / (0.6f * te);
        float band = a > d + 2.0f * te ? 0.0f : expf(-x * x);
        float front = 0.7f * rise * expf(-a / te);
        *ember = a < 0.0f ? 0.0f : fmaxf(front, band);
        *burn = smoothstep(d - 0.5f * te, d + 0.5f * te, a);
    } else {
        *chr = smoothstep(-0.8f * te, 1.6f * te, a);
        float e = 0.0f;
        if (a >= 0.0f) {
            e = rise * fmaxf(expf(-a / te), 0.45f * clampf_(1.0f - a / tf, 0.0f, 1.0f));
            if (a > tf) e = fmaxf(e, 0.12f * expf(-(a - tf) / (3.0f * te)));
        }
        *ember = e;
        *burn = 0.0f;
    }
}

// --- Value noise (the front's irregularity) ---
static uint32_t hash3(int x, int y, int z) {
    uint32_t h = (uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return h;
}
static float hashf(int x, int y, int z) { return (float)(hash3(x, y, z) >> 8) * (1.0f / 16777216.0f); }
static float vnoise(vec3 p) {
    int x = (int)floorf(p.x), y = (int)floorf(p.y), z = (int)floorf(p.z);
    float fx = p.x - x, fy = p.y - y, fz = p.z - z;
    fx = fx * fx * (3 - 2 * fx), fy = fy * fy * (3 - 2 * fy), fz = fz * fz * (3 - 2 * fz);
    float c[8];
    for (int k = 0; k < 8; k++) c[k] = hashf(x + (k & 1), y + ((k >> 1) & 1), z + (k >> 2));
    float x00 = c[0] + (c[1] - c[0]) * fx, x10 = c[2] + (c[3] - c[2]) * fx, x01 = c[4] + (c[5] - c[4]) * fx, x11 = c[6] + (c[7] - c[6]) * fx;
    float y0 = x00 + (x10 - x00) * fy, y1 = x01 + (x11 - x01) * fy;
    return y0 + (y1 - y0) * fz;
}
static float fbm(vec3 p) { return 0.6f * vnoise(p) + 0.3f * vnoise(v3_scale(p, 2.03f)) + 0.1f * vnoise(v3_scale(p, 4.1f)); }

// --- The heap of tentative ignition times ---
typedef struct HeapItem {
    float t;
    uint32_t v;
} HeapItem;
typedef struct Heap {
    HeapItem* a;
    int n, cap;
} Heap;
static bool heap_push(Heap* h, float t, uint32_t v) {
    if (h->n == h->cap) {
        int cap = h->cap ? h->cap * 2 : 1024;
        HeapItem* na = realloc(h->a, sizeof *na * (size_t)cap);
        if (!na) return false;
        h->a = na;
        h->cap = cap;
    }
    int i = h->n++;
    while (i > 0) {
        int p = (i - 1) / 2;
        if (h->a[p].t < t || (h->a[p].t == t && h->a[p].v < v)) break; // ties by vertex: deterministic
        h->a[i] = h->a[p];
        i = p;
    }
    h->a[i] = (HeapItem){ t, v };
    return true;
}
static HeapItem heap_pop(Heap* h) {
    HeapItem top = h->a[0], last = h->a[--h->n];
    int i = 0;
    for (;;) {
        int c = 2 * i + 1;
        if (c >= h->n) break;
        if (c + 1 < h->n && (h->a[c + 1].t < h->a[c].t || (h->a[c + 1].t == h->a[c].t && h->a[c + 1].v < h->a[c].v))) c++;
        if (last.t < h->a[c].t || (last.t == h->a[c].t && last.v <= h->a[c].v)) break;
        h->a[i] = h->a[c];
        i = c;
    }
    if (h->n) h->a[i] = last;
    return top;
}

// --- Burn runtime ---
typedef struct BurnRt {
    const Scene* scene;
    uint32_t uid;
    int object;
    int nv;
    uint64_t key;              // the settings and inputs it was made with
    uint32_t* adj_start;       // CSR of the edges' neighbors
    uint32_t* adj;
    float* ign;                // ignition time (final or tentative), BURN_INF
    uint8_t* done;
    float* spd;                // speed factor of the noise
    float* fuel;               // fuel weight (0 does not burn)
    vec3* pos;                 // world positions (last evaluation)
    Heap heap;
    int until;                 // last frame stepped
    float t_until;
    // the hot points of the last displayed frame (world), for spreading and the smoke
    vec3* hot;
    int nhot, hot_cap;
    float hot_radius;
    BurnStats st;
    mat4 ign_mat;              // where the ignition object was at the start when the state was made
    bool ign_mat_set;
} BurnRt;

static BurnRt** g_rt;
static int g_rt_count, g_rt_cap;

static void rt_free_data(BurnRt* r) {
    free(r->adj_start), free(r->adj), free(r->ign), free(r->done), free(r->spd), free(r->fuel), free(r->pos);
    free(r->heap.a), free(r->hot);
    r->adj_start = r->adj = NULL;
    r->ign = r->spd = r->fuel = NULL;
    r->done = NULL;
    r->pos = r->hot = NULL;
    memset(&r->heap, 0, sizeof r->heap);
    r->nhot = r->hot_cap = 0;
    r->nv = 0;
}

static BurnRt* rt_find(const Scene* s, uint32_t uid, int object) {
    for (int i = 0; i < g_rt_count; i++)
        if (g_rt[i]->scene == s && g_rt[i]->uid == uid && g_rt[i]->object == object) return g_rt[i];
    return NULL;
}
static BurnRt* rt_get(const Scene* s, uint32_t uid, int object) {
    BurnRt* r = rt_find(s, uid, object);
    if (r) return r;
    if (g_rt_count == g_rt_cap) {
        int cap = g_rt_cap ? g_rt_cap * 2 : 8;
        BurnRt** n = realloc(g_rt, sizeof *n * (size_t)cap);
        if (!n) return NULL;
        g_rt = n;
        g_rt_cap = cap;
    }
    r = calloc(1, sizeof *r);
    if (!r) return NULL;
    r->scene = s;
    r->uid = uid;
    r->object = object;
    r->until = INT32_MIN;
    g_rt[g_rt_count++] = r;
    return r;
}

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

static int find_object(const Scene* s, const char* name) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static const Mesh* base_mesh(const Scene* s, int object) {
    const Object* o = &s->objects[object];
    return o->mesh >= 0 && o->mesh < s->mesh_cap && s->meshes[o->mesh].used ? &s->meshes[o->mesh] : NULL;
}

// The settings and inputs the state depends on (not the look): a change starts the fire again
static uint64_t burn_key(const Scene* s, int object, const BurnSettings* b, const Mesh* in) {
    BurnSettings k = *b;
    memset(k.char_color, 0, sizeof k.char_color);
    memset(k.scorch_color, 0, sizeof k.scorch_color);
    k.ember_temperature = k.ember_strength = k.edge_noise = k.curl = k.fire_amount = 0.0f;
    k.layer = k.emit_fire = k.remove_faces = false;
    k.mode = 0; // the mode changes the look of the same front
    k.consume_delay = 0.0f;
    uint64_t h = fnv(1469598103934665603ull, &k, sizeof k);
    h = fnv(h, &in->vert_count, sizeof in->vert_count);
    h = fnv(h, &in->edge_count, sizeof in->edge_count);
    const Mesh* bm = base_mesh(s, object);
    if (bm) h = fnv(h, &bm->revision, sizeof bm->revision);
    h = fnv(h, &s->fps, sizeof s->fps);
    return h;
}

static float group_weight(const Mesh* m, int g, uint32_t v) { return g >= 0 && m->vgroups[g].w ? m->vgroups[g].w[v] : 1.0f; }

// The neighbors: every pair of corners of a face (up to 8 corners: the diagonals too, so the front spreads in a near
// circle over a grid instead of a diamond; larger faces their sides only) and the loose edges, each pair once
static int cmp_u32(const void* a, const void* b) {
    uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;
    return x < y ? -1 : x > y;
}
static bool build_adjacency(BurnRt* r, const Mesh* in) {
    int nv = (int)in->vert_count;
    uint32_t* deg = calloc((size_t)nv + 1, sizeof *deg);
    if (!deg) return false;
    for (int pass = 0; pass < 2; pass++) {
        uint32_t* at = pass ? deg : NULL;
        for (uint32_t f = 0; f < in->face_count; f++) {
            uint32_t s = in->face_start[f], n = in->face_size[f];
            for (uint32_t a = 0; a < n; a++)
                for (uint32_t b = a + 1; b < n; b++) {
                    if (n > 8 && b != a + 1 && !(a == 0 && b == n - 1)) continue;
                    uint32_t va = in->loops[s + a], vb = in->loops[s + b];
                    if (va == vb) continue;
                    if (!pass) deg[va]++, deg[vb]++;
                    else r->adj[at[va]++] = vb, r->adj[at[vb]++] = va;
                }
        }
        for (uint32_t k = 0; k < in->loose_count; k++) {
            uint32_t va = in->loose[k][0], vb = in->loose[k][1];
            if (!pass) deg[va]++, deg[vb]++;
            else r->adj[at[va]++] = vb, r->adj[at[vb]++] = va;
        }
        if (!pass) {
            r->adj_start = malloc(sizeof(uint32_t) * ((size_t)nv + 1));
            uint32_t total = 0;
            for (int v = 0; v < nv; v++) total += deg[v];
            r->adj = malloc(sizeof(uint32_t) * (total ? total : 1));
            if (!r->adj_start || !r->adj) {
                free(deg);
                return false;
            }
            uint32_t acc = 0;
            for (int v = 0; v < nv; v++) {
                r->adj_start[v] = acc;
                acc += deg[v];
                deg[v] = r->adj_start[v];
            }
            r->adj_start[nv] = acc;
        }
    }
    free(deg);
    // each pair once (shared sides): sort each list and squeeze it
    uint32_t w = 0;
    for (int v = 0; v < nv; v++) {
        uint32_t a = r->adj_start[v], b = r->adj_start[v + 1];
        qsort(r->adj + a, b - a, sizeof(uint32_t), cmp_u32);
        r->adj_start[v] = w;
        for (uint32_t k = a; k < b; k++)
            if (k == a || r->adj[k] != r->adj[k - 1]) r->adj[w++] = r->adj[k];
    }
    r->adj_start[nv] = w;
    return true;
}

static bool rt_reset(BurnRt* r, const Scene* s, int object, const BurnSettings* b, const Mesh* in, mat4 world) {
    rt_free_data(r);
    int nv = (int)in->vert_count;
    r->object = object;
    r->ign = malloc(sizeof(float) * (size_t)(nv ? nv : 1));
    r->done = calloc((size_t)(nv ? nv : 1), 1);
    r->spd = malloc(sizeof(float) * (size_t)(nv ? nv : 1));
    r->fuel = malloc(sizeof(float) * (size_t)(nv ? nv : 1));
    r->pos = malloc(sizeof(vec3) * (size_t)(nv ? nv : 1));
    if (!r->ign || !r->done || !r->spd || !r->fuel || !r->pos || !build_adjacency(r, in)) {
        rt_free_data(r);
        return false;
    }
    r->nv = nv;
    int fg = mesh_vgroup_find(in, b->fuel_group);
    float inv_scale = 1.0f / fmaxf(b->noise_scale, 1e-3f);
    for (int v = 0; v < nv; v++) {
        r->ign[v] = BURN_INF;
        r->pos[v] = mat4_mul_point(world, in->co[v]);
        float n = fbm(v3_scale(in->co[v], inv_scale)) * 2.0f - 1.0f;
        r->spd[v] = clampf_(1.0f + b->noise * n * 1.4f, 0.12f, 2.5f);
        r->fuel[v] = b->fuel_group[0] && fg >= 0 ? group_weight(in, fg, (uint32_t)v) : 1.0f;
    }
    r->until = b->frame_start - 1;
    r->t_until = -BURN_INF;
    r->hot_radius = 0.02f;
    // the hot points' radius: the mean edge length
    double sum = 0;
    uint32_t cnt = 0;
    for (int v = 0; v < nv; v++)
        for (uint32_t k = r->adj_start[v]; k < r->adj_start[v + 1]; k++)
            if (r->adj[k] > (uint32_t)v) sum += v3_len(v3_sub(r->pos[v], r->pos[r->adj[k]])), cnt++;
    if (cnt) r->hot_radius = fmaxf((float)(sum / cnt) * 0.75f, 0.01f);
    (void)s;
    return true;
}

// The wetness the fire meets at a vertex (the wet layer's dried value, else the liquids' attribute)
typedef struct WetRead {
    const MeshAttr* a;
} WetRead;
static WetRead wet_read(const Scene* s, int object, const Mesh* in) {
    WetRead w = { NULL };
    const Mesh* bm = base_mesh(s, object);
    const Mesh* owner;
    w.a = mesh_attr_pick(in, bm, "wet_layer", &owner);
    if (!w.a) w.a = mesh_attr_pick(in, bm, "wetness", &owner);
    if (w.a && (w.a->domain != MESH_ATTR_POINT || w.a->count != in->vert_count)) w.a = NULL;
    return w;
}
static float wet_at(const WetRead* w, uint32_t v) { return w->a ? clampf_(w->a->data[(size_t)v * w->a->comps], 0.0f, 1.0f) : 0.0f; }

static void ignite(BurnRt* r, uint32_t v, float t) {
    if (r->done[v] || r->fuel[v] <= 0.0f || t >= r->ign[v]) return;
    r->ign[v] = t;
    heap_push(&r->heap, t, v);
}

// Pops the front up to time t: the vertices whose time comes before it are final and push their neighbors
static void relax(BurnRt* r, const BurnSettings* b, const WetRead* wet, float t) {
    float speed = fmaxf(b->speed, 1e-5f);
    while (r->heap.n && r->heap.a[0].t <= t) {
        HeapItem it = heap_pop(&r->heap);
        uint32_t v = it.v;
        if (r->done[v] || it.t > r->ign[v]) continue;
        float wv = wet_at(wet, v) * b->wet_resist;
        if (wv > 0.8f) { // too wet to burn now: tried again later (it may dry)
            r->ign[v] = it.t + 0.25f;
            heap_push(&r->heap, r->ign[v], v);
            continue;
        }
        r->done[v] = 1;
        for (uint32_t k = r->adj_start[v]; k < r->adj_start[v + 1]; k++) {
            uint32_t u = r->adj[k];
            if (r->done[u] || r->fuel[u] <= 0.0f) continue;
            vec3 d = v3_sub(r->pos[u], r->pos[v]);
            float len = v3_len(d);
            if (len < 1e-7f) len = 1e-7f;
            float up = clampf_(1.0f + b->upward * 1.5f * d.z / len, 0.3f, 2.5f);
            float wf = clampf_(1.0f - 1.25f * wet_at(wet, u) * b->wet_resist, 0.05f, 1.0f);
            float f = 0.5f * (r->spd[v] + r->spd[u]) * up * wf * (0.5f + 0.5f * fminf(r->fuel[u], 1.0f));
            float nt = r->ign[v] + len / (speed * f);
            if (nt < r->ign[u]) {
                r->ign[u] = nt;
                heap_push(&r->heap, nt, u);
            }
        }
    }
}

// The smoke domains' flames at the vertices that have not caught yet ignite them
static void ignite_from_smoke(BurnRt* r, Scene* s, const BurnSettings* b, float t) {
    for (int d = 0; d < s->object_count; d++) {
        if (s->objects[d].type != OBJ_VOLUME || d == r->object) continue;
        const VolumeGridSet* gs = smoke_sim_grids(s, d);
        const VolumeGrid* fl = gs ? volume_set_find(gs, "flame") : NULL;
        if (!fl) continue;
        vec3 lo, hi;
        if (!volume_grid_world_bounds(fl, &lo, &hi)) continue; // the grids' space is the domain object's
        mat4 inv;
        if (!mat4_inverse(object_matrix(&s->objects[d]), &inv)) continue;
        for (int v = 0; v < r->nv; v++) {
            if (r->done[v] || r->ign[v] <= t || r->fuel[v] <= 0.0f) continue;
            vec3 p = mat4_mul_point(inv, r->pos[v]);
            if (p.x < lo.x || p.y < lo.y || p.z < lo.z || p.x > hi.x || p.y > hi.y || p.z > hi.z) continue;
            float f = 0.0f;
            volume_grid_sample(fl, p, &f);
            if (f > b->fire_threshold) ignite(r, (uint32_t)v, t);
        }
    }
}

// The embers of the other burning objects ignite the vertices closer than catch_distance (a grid of their hot points)
static void ignite_from_others(BurnRt* r, const Scene* s, const BurnSettings* b, float t) {
    int total = 0;
    for (int i = 0; i < g_rt_count; i++)
        if (g_rt[i] != r && g_rt[i]->scene == s) total += g_rt[i]->nhot;
    if (!total) return;
    float cell = fmaxf(b->catch_distance, 1e-3f);
    enum { BUCKETS = 1 << 14 };
    int* head = malloc(sizeof(int) * BUCKETS);
    int* next = malloc(sizeof(int) * (size_t)total);
    vec3* pts = malloc(sizeof(vec3) * (size_t)total);
    if (!head || !next || !pts) {
        free(head), free(next), free(pts);
        return;
    }
    for (int k = 0; k < BUCKETS; k++) head[k] = -1;
    int n = 0;
    for (int i = 0; i < g_rt_count; i++) {
        BurnRt* o = g_rt[i];
        if (o == r || o->scene != s) continue;
        for (int k = 0; k < o->nhot; k++) {
            vec3 p = o->hot[k];
            uint32_t hb = hash3((int)floorf(p.x / cell), (int)floorf(p.y / cell), (int)floorf(p.z / cell)) & (BUCKETS - 1);
            pts[n] = p;
            next[n] = head[hb];
            head[hb] = n++;
        }
    }
    float r2 = cell * cell;
    for (int v = 0; v < r->nv; v++) {
        if (r->done[v] || r->ign[v] <= t || r->fuel[v] <= 0.0f) continue;
        vec3 p = r->pos[v];
        int cx = (int)floorf(p.x / cell), cy = (int)floorf(p.y / cell), cz = (int)floorf(p.z / cell);
        bool hit = false;
        for (int dz = -1; dz <= 1 && !hit; dz++)
            for (int dy = -1; dy <= 1 && !hit; dy++)
                for (int dx = -1; dx <= 1 && !hit; dx++)
                    for (int q = head[hash3(cx + dx, cy + dy, cz + dz) & (BUCKETS - 1)]; q >= 0 && !hit; q = next[q]) {
                        vec3 d = v3_sub(pts[q], p);
                        hit = v3_dot(d, d) <= r2;
                    }
        if (hit) ignite(r, (uint32_t)v, t);
    }
    free(head), free(next), free(pts);
}

static float frame_time(const Scene* s, const BurnSettings* b, int frame) {
    float fps = s->fps > 0.0f ? s->fps : 24.0f;
    return (float)(frame - b->frame_start) / fps;
}

// Steps the front from the last frame stepped up to `frame` (the sources of every frame in between)
static void advance(BurnRt* r, Scene* s, const BurnSettings* b, const Mesh* in, int frame) {
    int last = frame < b->frame_end ? frame : b->frame_end;
    if (last <= r->until) return;
    WetRead wet = wet_read(s, r->object, in);
    int ig = mesh_vgroup_find(in, b->ignite_group);
    int io = find_object(s, b->ignite_object);
    for (int f = r->until + 1; f <= last; f++) {
        if (f < b->frame_start) continue;
        float t = frame_time(s, b, f);
        if (f == b->frame_start && (b->sources & BURN_SRC_GROUP) && ig >= 0)
            for (int v = 0; v < r->nv; v++)
                if (group_weight(in, ig, (uint32_t)v) > 0.5f) ignite(r, (uint32_t)v, t);
        if ((b->sources & BURN_SRC_OBJECT) && io >= 0 && io != r->object) {
            mat4 m = phys_object_matrix_at(s, io, (float)f);
            vec3 c = v3(m.m[12], m.m[13], m.m[14]);
            float r2 = b->ignite_radius * b->ignite_radius;
            for (int v = 0; v < r->nv; v++) {
                vec3 d = v3_sub(r->pos[v], c);
                if (v3_dot(d, d) <= r2) ignite(r, (uint32_t)v, t);
            }
        }
        if (f == s->frame_current) { // the scene's present: the smoke's flames, the other objects' embers
            if (b->sources & BURN_SRC_FIRE) ignite_from_smoke(r, s, b, t);
            if (b->sources & BURN_SRC_SPREAD) ignite_from_others(r, s, b, t);
        }
        relax(r, b, &wet, t);
        r->until = f;
        r->t_until = t;
    }
}

// --- The stage ---

// Find the modifier's object
static const Modifier* mod_of(const Scene* s, int object, int type) {
    int k = mods_find(s, object, type);
    return k >= 0 ? &s->mods.items[k] : NULL;
}

static uint64_t burn_stage_key(Scene* s, int object, const Modifier* md, uint64_t h) {
    (void)object;
    h = fnv(h, &s->frame_current, sizeof s->frame_current);
    BurnRt* r = rt_find(s, md->burn.uid, md->object);
    if (r) h = fnv(h, &r->key, sizeof r->key);
    // the wetness it meets (the liquids write it every frame)
    const Mesh* bm = base_mesh(s, object);
    const MeshAttr* a = bm ? mesh_attr_find(bm, "wetness") : NULL;
    if (a) h = fnv(h, &a->revision, sizeof a->revision);
    return h;
}

// Vertex normals in object space and the direction toward the part not burnt yet (the gradient of the ignition times)
static void curl_offsets(const BurnRt* r, const BurnSettings* b, const Mesh* in, float t, vec3* co) {
    vec3* nrm = mod_vertex_normals(in);
    if (!nrm) return;
    float te = ember_time(b), d = fmaxf(b->consume_delay, 0.25f * te);
    for (int v = 0; v < r->nv; v++) {
        if (r->ign[v] >= BURN_INF) continue;
        float a = t - r->ign[v];
        float sc = smoothstep(d - 2.0f * te, d + 0.3f * te, a);
        if (sc <= 0.0f) continue;
        vec3 g = v3(0, 0, 0);
        for (uint32_t k = r->adj_start[v]; k < r->adj_start[v + 1]; k++) {
            uint32_t u = r->adj[k];
            if (r->ign[u] >= BURN_INF) continue;
            g = v3_add(g, v3_scale(v3_sub(in->co[u], in->co[v]), r->ign[u] - r->ign[v]));
        }
        float gl = v3_len(g);
        g = gl > 1e-9f ? v3_scale(g, 1.0f / gl) : v3(0, 0, 0);
        float amt = b->curl * sc * sc;
        co[v] = v3_add(co[v], v3_add(v3_scale(nrm[v], 0.8f * amt), v3_scale(g, 0.45f * amt)));
    }
    free(nrm);
}

static void collect_hot(BurnRt* r, const BurnSettings* b, float t) {
    r->nhot = 0;
    if (!(r->until >= b->frame_start)) return;
    for (int v = 0; v < r->nv; v++) {
        if (r->ign[v] > t) continue;
        float c, e, bu;
        burn_attrs_at(b, t - r->ign[v], r->fuel[v], &c, &e, &bu);
        if (e < 0.35f || bu > 0.9f) continue;
        if (r->nhot == r->hot_cap) {
            int cap = r->hot_cap ? r->hot_cap * 2 : 256;
            vec3* n = realloc(r->hot, sizeof *n * (size_t)cap);
            if (!n) return;
            r->hot = n;
            r->hot_cap = cap;
        }
        r->hot[r->nhot++] = r->pos[v];
    }
}

static bool burn_stage_run(Scene* s, int object, const Modifier* md, const Mesh* in, Mesh* out, bool render) {
    (void)render;
    const BurnSettings* b = &md->burn;
    if (!in->vert_count) return false;
    BurnRt* r = rt_get(s, b->uid, object);
    if (!r) return false;
    double t0 = tl_time_seconds();
    mat4 world = object_matrix(&s->objects[object]);
    uint64_t key = burn_key(s, object, b, in);
    // moving the ignition object before the fire starts plans it again (after the start what it lit stays: an object
    // moved by hand lights where it goes, as an animated one does)
    int io = find_object(s, b->ignite_object);
    bool replan = false;
    mat4 im = mat4_identity();
    if (io >= 0 && s->frame_current <= b->frame_start) {
        im = phys_object_matrix_at(s, io, (float)b->frame_start);
        replan = r->ign_mat_set && memcmp(im.m, r->ign_mat.m, sizeof im.m) != 0;
    }
    if (r->nv != (int)in->vert_count || r->key != key || r->object != object || !r->ign || replan) {
        if (!rt_reset(r, s, object, b, in, world)) return false;
        r->key = key;
        r->ign_mat_set = false;
    }
    if (io >= 0 && s->frame_current <= b->frame_start) {
        r->ign_mat = im;
        r->ign_mat_set = true;
    }
    for (int v = 0; v < r->nv; v++) r->pos[v] = mat4_mul_point(world, in->co[v]);
    int frame = s->frame_current;
    advance(r, s, b, in, frame);
    // the time shown (frozen after the end; before the start nothing burns)
    int shown = frame < b->frame_end ? frame : b->frame_end;
    float t = shown >= b->frame_start ? frame_time(s, b, shown) : -BURN_INF;
    collect_hot(r, b, t);
    mod_copy_mesh(out, in);
    int nv = r->nv;
    float* ac = mesh_attr_ensure(out, "char", MESH_ATTR_POINT, 1, false);
    float* ae = mesh_attr_ensure(out, "ember", MESH_ATTR_POINT, 1, false);
    float* ab = mesh_attr_ensure(out, "burn", MESH_ATTR_POINT, 1, false);
    float* at = mesh_attr_ensure(out, "temperature", MESH_ATTR_POINT, 1, false);
    if (!ac || !ae || !ab || !at) return true;
    int ignited = 0, burning = 0, consumed = 0;
    for (int v = 0; v < nv; v++) {
        float c = 0.0f, e = 0.0f, bu = 0.0f;
        float a = r->ign[v] < BURN_INF ? t - r->ign[v] : -BURN_INF;
        if (a > -BURN_INF * 0.5f) burn_attrs_at(b, a, r->fuel[v], &c, &e, &bu);
        ac[v] = c, ae[v] = e, ab[v] = bu;
        at[v] = 300.0f + e * (b->ember_temperature - 300.0f);
        ignited += a >= 0.0f;
        burning += e > 0.3f;
        consumed += bu > 0.98f;
    }
    if (b->mode == BURN_MODE_CONSUME && t > -BURN_INF * 0.5f) {
        if (b->curl > 0.0f) {
            curl_offsets(r, b, in, t, out->co);
            mesh_update_positions(out);
        }
        if (b->remove_faces && consumed) {
            bool* rm = calloc(out->face_count ? out->face_count : 1, sizeof *rm);
            uint32_t nrm = 0;
            for (uint32_t f = 0; rm && f < out->face_count; f++) {
                bool all = true;
                for (uint32_t k = 0; k < out->face_size[f] && all; k++) all = ab[out->loops[out->face_start[f] + k]] > 0.98f;
                rm[f] = all;
                nrm += all;
            }
            if (rm && nrm) {
                mesh_remove_faces_where(out, rm);
                mesh_rebuild(out);
            }
            free(rm);
        }
    }
    const char* names[4] = { "char", "ember", "burn", "temperature" };
    for (int k = 0; k < 4; k++) mesh_attr_changed(out, names[k]);
    r->st.verts = nv, r->st.ignited = ignited, r->st.burning = burning, r->st.consumed = consumed;
    r->st.frame = shown;
    r->st.ms = (tl_time_seconds() - t0) * 1000.0;
    return true;
}

// --- The wet layer: the wetness kept drying ---

typedef struct WetRt {
    const Scene* scene;
    uint32_t uid;
    int nv;
    int start, frames;       // the frames stored: start .. start + frames - 1
    uint8_t* hist;           // frames * nv (0..255)
    float* state;            // the last frame's value
    int last;                // the last frame computed
    uint64_t key;
} WetRt;
static WetRt** g_wet;
static int g_wet_count, g_wet_cap;

static WetRt* wet_get(const Scene* s, uint32_t uid) {
    for (int i = 0; i < g_wet_count; i++)
        if (g_wet[i]->scene == s && g_wet[i]->uid == uid) return g_wet[i];
    if (g_wet_count == g_wet_cap) {
        int cap = g_wet_cap ? g_wet_cap * 2 : 8;
        WetRt** n = realloc(g_wet, sizeof *n * (size_t)cap);
        if (!n) return NULL;
        g_wet = n;
        g_wet_cap = cap;
    }
    WetRt* w = calloc(1, sizeof *w);
    if (!w) return NULL;
    w->scene = s;
    w->uid = uid;
    w->last = INT32_MIN;
    g_wet[g_wet_count++] = w;
    return w;
}
static void wet_free_data(WetRt* w) {
    free(w->hist), free(w->state);
    w->hist = NULL;
    w->state = NULL;
    w->frames = 0;
    w->nv = 0;
    w->last = INT32_MIN;
}

static uint64_t wet_stage_key(Scene* s, int object, const Modifier* md, uint64_t h) {
    h = fnv(h, &s->frame_current, sizeof s->frame_current);
    const Mesh* bm = base_mesh(s, object);
    const MeshAttr* a = bm ? mesh_attr_find(bm, md->wet.attribute[0] ? md->wet.attribute : "wetness") : NULL;
    if (a) h = fnv(h, &a->revision, sizeof a->revision);
    return h;
}

// The source wetness at vertex v (the base mesh's attribute when it matches: the liquids write it there)
static float wet_source(const MeshAttr* a, uint32_t v) {
    return a ? clampf_(a->data[(size_t)v * a->comps], 0.0f, 1.0f) : 0.0f;
}

static bool wet_stage_run(Scene* s, int object, const Modifier* md, const Mesh* in, Mesh* out, bool render) {
    (void)render;
    const WetLayerSettings* ws = &md->wet;
    int nv = (int)in->vert_count;
    if (!nv) return false;
    const Mesh* bm = base_mesh(s, object);
    const char* name = ws->attribute[0] ? ws->attribute : "wetness";
    const Mesh* owner;
    const MeshAttr* src = mesh_attr_pick(in, bm, name, &owner);
    if (src && (src->domain != MESH_ATTR_POINT || src->count != (uint32_t)nv)) src = NULL;
    WetRt* w = wet_get(s, ws->uid);
    if (!w) return false;
    uint64_t key = fnv(fnv(1469598103934665603ull, &ws->dry_time, sizeof ws->dry_time), &nv, sizeof nv);
    key = fnv(key, name, strlen(name));
    if (w->nv != nv || w->key != key) {
        wet_free_data(w);
        w->nv = nv;
        w->key = key;
        w->state = calloc((size_t)nv, sizeof(float));
        if (!w->state) {
            w->nv = 0;
            return false;
        }
    }
    float fps = s->fps > 0.0f ? s->fps : 24.0f;
    int frame = s->frame_current;
    float* dst;
    mod_copy_mesh(out, in);
    dst = mesh_attr_ensure(out, "wet_layer", MESH_ATTR_POINT, 1, false);
    if (!dst) return true;
    float amount = clampf_(ws->amount, 0.0f, 1.0f);
    if (ws->dry_time <= 0.0f) { // as the attribute is
        for (int v = 0; v < nv; v++) dst[v] = fmaxf(wet_source(src, (uint32_t)v) * ws->strength, amount);
        mesh_attr_changed(out, "wet_layer");
        return true;
    }
    // the history: frames from the first one computed; a frame before it or a jump back to a stored frame shows it
    if (w->hist && frame >= w->start && frame < w->start + w->frames && frame <= w->last) {
        const uint8_t* h = w->hist + (size_t)(frame - w->start) * nv;
        for (int v = 0; v < nv; v++) dst[v] = fmaxf((float)h[v] / 255.0f, amount);
        mesh_attr_changed(out, "wet_layer");
        return true;
    }
    if (w->last == INT32_MIN || frame < w->start || frame > w->last + 1) { // from here (no history behind)
        if (frame != w->last + 1) {
            free(w->hist);
            w->hist = NULL;
            w->frames = 0;
            w->start = frame;
            for (int v = 0; v < nv; v++) w->state[v] = 0.0f;
        }
    }
    float decay = 1.0f / (fps * ws->dry_time);
    for (int v = 0; v < nv; v++) {
        float sv = wet_source(src, (uint32_t)v) * ws->strength;
        w->state[v] = fmaxf(sv, w->state[v] - decay);
        dst[v] = fmaxf(clampf_(w->state[v], 0.0f, 1.0f), amount);
    }
    w->last = frame;
    // store the frame (up to 2000 frames, then the history restarts)
    int idx = frame - w->start;
    if (idx >= 0 && idx < 2000) {
        if (idx >= w->frames) {
            uint8_t* nh = realloc(w->hist, (size_t)(idx + 1) * nv);
            if (nh) {
                w->hist = nh;
                for (int k = w->frames; k <= idx; k++) memset(w->hist + (size_t)k * nv, 0, (size_t)nv);
                w->frames = idx + 1;
            }
        }
        if (w->hist && idx < w->frames)
            for (int v = 0; v < nv; v++) w->hist[(size_t)idx * nv + v] = (uint8_t)(clampf_(w->state[v], 0.0f, 1.0f) * 255.0f + 0.5f);
    }
    mesh_attr_changed(out, "wet_layer");
    return true;
}

// --- Public ---

int burn_add(Scene* s, int object, int mode, int ignite_obj) {
    if (object < 0 || object >= s->object_count || s->objects[object].type != OBJ_MESH) return -1;
    int k = mods_find(s, object, MOD_BURN);
    if (k < 0) k = mods_add(s, object, MOD_BURN);
    if (k < 0) return -1;
    BurnSettings* b = &s->mods.items[k].burn;
    b->mode = (uint8_t)mode;
    b->frame_start = s->frame_start;
    b->frame_end = s->frame_end;
    if (ignite_obj >= 0 && ignite_obj < s->object_count) snprintf(b->ignite_object, sizeof b->ignite_object, "%s", s->objects[ignite_obj].name);
    return k;
}

int wetlayer_add(Scene* s, int object) {
    if (object < 0 || object >= s->object_count || s->objects[object].type != OBJ_MESH) return -1;
    int k = mods_find(s, object, MOD_WET_LAYER);
    return k >= 0 ? k : mods_add(s, object, MOD_WET_LAYER);
}

const BurnSettings* burn_settings_of(const Scene* s, int object) {
    const Modifier* md = mod_of(s, object, MOD_BURN);
    return md && (md->flags & (MODF_VIEWPORT | MODF_RENDER)) ? &md->burn : NULL;
}
const WetLayerSettings* wetlayer_settings_of(const Scene* s, int object) {
    const Modifier* md = mod_of(s, object, MOD_WET_LAYER);
    return md && (md->flags & (MODF_VIEWPORT | MODF_RENDER)) ? &md->wet : NULL;
}

void burn_reset(Scene* s, int object) {
    for (int i = 0; i < g_rt_count; i++)
        if (g_rt[i]->scene == s && (object < 0 || g_rt[i]->object == object)) {
            rt_free_data(g_rt[i]);
            g_rt[i]->key = 0;
        }
    for (int i = 0; i < g_wet_count; i++)
        if (g_wet[i]->scene == s) wet_free_data(g_wet[i]);
}

int burn_fire_sources(Scene* s, BurnFire** out) {
    *out = NULL;
    int n = 0, cap = 0;
    for (int i = 0; i < g_rt_count; i++) {
        BurnRt* r = g_rt[i];
        if (r->scene != s || r->object < 0 || r->object >= s->object_count || !r->nhot) continue;
        const Modifier* md = mod_of(s, r->object, MOD_BURN);
        if (!md || md->burn.uid != r->uid || !md->burn.emit_fire || md->burn.fire_amount <= 0.0f) continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 4;
            BurnFire* nf = realloc(*out, sizeof *nf * (size_t)cap);
            if (!nf) break;
            *out = nf;
        }
        BurnFire* f = &(*out)[n];
        f->object = r->object;
        f->count = r->nhot;
        f->points = malloc(sizeof(vec3) * (size_t)r->nhot);
        if (!f->points) continue;
        memcpy(f->points, r->hot, sizeof(vec3) * (size_t)r->nhot);
        f->radius = r->hot_radius;
        f->amount = md->burn.fire_amount;
        n++;
    }
    return n;
}

void burn_fire_sources_free(BurnFire* f, int count) {
    for (int i = 0; i < count; i++) free(f[i].points);
    free(f);
}

uint64_t burn_fire_key(const Scene* s) {
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < s->mods.count; i++) {
        const Modifier* md = &s->mods.items[i];
        if (md->type != MOD_BURN || !md->burn.emit_fire) continue;
        h = fnv(h, &md->object, sizeof md->object);
        h = fnv(h, &md->burn, sizeof md->burn);
    }
    return h;
}

bool burn_stats(const Scene* s, int object, BurnStats* out) {
    memset(out, 0, sizeof *out);
    const Modifier* md = mod_of(s, object, MOD_BURN);
    BurnRt* r = md ? rt_find(s, md->burn.uid, md->object) : NULL;
    if (!r || !r->nv) return false;
    *out = r->st;
    return true;
}

const float* burn_ignition_times(const Scene* s, int object, int* n) {
    const Modifier* md = mod_of(s, object, MOD_BURN);
    BurnRt* r = md ? rt_find(s, md->burn.uid, md->object) : NULL;
    *n = r ? r->nv : 0;
    return r ? r->ign : NULL;
}

// --- SimType "BURN": the timeline's bar, stats, reset ---

static int count_cb(const Scene* s) {
    int n = 0;
    for (int i = 0; i < s->mods.count; i++) n += s->mods.items[i].type == MOD_BURN;
    return n;
}
static const Modifier* nth_burn(const Scene* s, int i) {
    for (int k = 0; k < s->mods.count; k++)
        if (s->mods.items[k].type == MOD_BURN && i-- == 0) return &s->mods.items[k];
    return NULL;
}
static void instance_cb(const Scene* s, int i, char* name, int cap, int* object) {
    const Modifier* md = nth_burn(s, i);
    *object = md ? md->object : -1;
    snprintf(name, (size_t)cap, "%s", md && md->object < s->object_count ? s->objects[md->object].name : "?");
}
static void evaluate_cb(Scene* s) { (void)s; } // the stage steps itself (the modifier stack evaluates it)
static void reset_cb(Scene* s, int i) {
    const Modifier* md = i >= 0 ? nth_burn(s, i) : NULL;
    burn_reset(s, md ? md->object : -1);
}
static int frames_cb(const Scene* s, int i, int start, int count, uint8_t* out) {
    const Modifier* md = nth_burn(s, i);
    BurnRt* r = md ? rt_find(s, md->burn.uid, md->object) : NULL;
    for (int k = 0; k < count; k++) {
        int f = start + k;
        out[k] = r && r->nv && f >= md->burn.frame_start && f <= r->until ? SIM_FRAME_CACHED : SIM_FRAME_NONE;
    }
    return count;
}
static void stats_cb(const Scene* s, int i, SimStats* out) {
    memset(out, 0, sizeof *out);
    const Modifier* md = nth_burn(s, i);
    BurnRt* r = md ? rt_find(s, md->burn.uid, md->object) : NULL;
    if (!r) return;
    out->elements = r->nv;
    out->frames_cached = r->until >= md->burn.frame_start ? r->until - md->burn.frame_start + 1 : 0;
    out->memory = (size_t)r->nv * (sizeof(float) * 3 + 1 + sizeof(vec3)) + (size_t)r->heap.cap * sizeof(HeapItem);
    out->ms_step = r->st.ms;
    snprintf(out->info, sizeof out->info, "%d %s, %d %s", r->st.ignited, TR("acesos"), r->st.burning, TR("queimando"));
}
static void scene_freed_cb(Scene* s) {
    for (int i = 0; i < g_rt_count;) {
        if (g_rt[i]->scene == s) {
            rt_free_data(g_rt[i]);
            free(g_rt[i]);
            g_rt[i] = g_rt[--g_rt_count];
        } else i++;
    }
    for (int i = 0; i < g_wet_count;) {
        if (g_wet[i]->scene == s) {
            wet_free_data(g_wet[i]);
            free(g_wet[i]);
            g_wet[i] = g_wet[--g_wet_count];
        } else i++;
    }
}

void burn_register(void) {
    static const ModStageHook burn_hook = { burn_stage_key, burn_stage_run };
    static const ModStageHook wet_hook = { wet_stage_key, wet_stage_run };
    mods_register_stage(MOD_BURN, &burn_hook);
    mods_register_stage(MOD_WET_LAYER, &wet_hook);
    SimType t = { 0 };
    t.id = "BURN";
    t.name = N_("Queimar");
    t.icon = ICON_BURN;
    t.stage = SIM_STAGE_GEOMETRY;
    t.order = 45;
    t.count = count_cb;
    t.instance = instance_cb;
    t.evaluate = evaluate_cb;
    t.reset = reset_cb;
    t.frame_states = frames_cb;
    t.stats = stats_cb;
    t.scene_freed = scene_freed_cb;
    sim_type_register(&t);
}

// --- Presets (Add > Simulation > Burn; tests and the demo scene) ---

static void reset_mesh(Mesh* m) {
    int refc = m->refcount;
    mesh_free(m);
    mesh_reset(m);
    m->refcount = refc;
}

// A sheet w x h (x, z: standing in the xz plane) of nx x nz quads, centered on x, from z = 0 up
static void sheet_mesh(Mesh* m, float w, float h, int nx, int nz) {
    reset_mesh(m);
    for (int j = 0; j <= nz; j++)
        for (int i = 0; i <= nx; i++) mesh_add_vert(m, v3(-0.5f * w + w * (float)i / (float)nx, 0.0f, h * (float)j / (float)nz));
    for (int j = 0; j < nz; j++)
        for (int i = 0; i < nx; i++) {
            uint32_t a = (uint32_t)(j * (nx + 1) + i);
            uint32_t v[4] = { a, a + 1, a + 2 + (uint32_t)nx, a + 1 + (uint32_t)nx };
            float uv[4][2];
            for (int k = 0; k < 4; k++) uv[k][0] = (m->co[v[k]].x + 0.5f * w) / w, uv[k][1] = m->co[v[k]].z / h;
            mesh_add_face_uv(m, v, (const float(*)[2])uv, 4);
        }
    mesh_rebuild(m);
    mesh_set_smooth(m, true);
}

// A log: a tube of radius r and length len along x (segments around, rings along) with its two caps
static void log_mesh(Mesh* m, float r, float len, int seg, int rings) {
    reset_mesh(m);
    for (int j = 0; j <= rings; j++)
        for (int i = 0; i < seg; i++) {
            float a = 2.0f * TL_PI * (float)i / (float)seg;
            float wob = 1.0f + 0.04f * sinf(a * 3.0f + (float)j * 0.7f); // bark is not round
            mesh_add_vert(m, v3(-0.5f * len + len * (float)j / (float)rings, r * wob * cosf(a), r * wob * sinf(a)));
        }
    for (int j = 0; j < rings; j++)
        for (int i = 0; i < seg; i++) {
            uint32_t a = (uint32_t)(j * seg + i), b = (uint32_t)(j * seg + (i + 1) % seg);
            uint32_t v[4] = { a, b, b + (uint32_t)seg, a + (uint32_t)seg };
            mesh_add_face(m, v, 4);
        }
    uint32_t cap0[256], cap1[256];
    int n = seg < 256 ? seg : 256;
    for (int i = 0; i < n; i++) cap0[i] = (uint32_t)(n - 1 - i), cap1[i] = (uint32_t)(rings * seg + i);
    mesh_add_face(m, cap0, (uint32_t)n);
    mesh_add_face(m, cap1, (uint32_t)n);
    mesh_rebuild(m);
    mesh_set_smooth(m, true);
}

static int simple_material(Scene* s, const char* name, float r, float g, float b, float rough) {
    int k = scene_add_material(s, name);
    if (k < 0) return -1;
    NodeTree* t = s->materials[k].tree;
    int p = nodetree_surface_principled(t);
    if (p >= 0) {
        t->nodes[p].in[0][0] = r, t->nodes[p].in[0][1] = g, t->nodes[p].in[0][2] = b;
        t->nodes[p].in[2][0] = rough;
    }
    return k;
}

static void assign_material(Object* o, int mat) {
    if (mat < 0) return;
    if (o->slot_count == 0) object_add_slot(o);
    o->mat_slots[0] = mat;
    o->active_slot = 0;
}

// An empty at the ignition point
static int ignition_empty(Scene* s, vec3 at) {
    Object* e = scene_new_object(s, OBJ_EMPTY, TR("Ignição"), at);
    if (!e) return -1;
    e->empty_size = 0.05f;
    return (int)(e - s->objects);
}

int burn_preset_paper(Scene* s, vec3 at) {
    int o = scene_add_primitive(s, PRIM_PLANE, at);
    if (o < 0) return -1;
    scene_rename_object(s, o, TR("Papel"));
    Mesh* m = &s->meshes[s->objects[o].mesh];
    sheet_mesh(m, 0.21f, 0.297f, 70, 100);
    assign_material(&s->objects[o], simple_material(s, TR("Papel"), 0.92f, 0.90f, 0.84f, 0.65f));
    int ig = ignition_empty(s, v3(at.x - 0.09f, at.y, at.z + 0.005f)); // the lower left corner
    int k = burn_add(s, o, BURN_MODE_CONSUME, ig);
    if (k < 0) return o;
    BurnSettings* b = &s->mods.items[k].burn;
    b->speed = 0.022f;
    b->upward = 0.8f;
    b->fuel = 0.8f;
    b->ember_width = 0.005f;
    b->consume_delay = 0.45f;
    b->curl = 0.008f;
    b->noise = 0.65f;
    b->noise_scale = 0.025f;
    b->ignite_radius = 0.012f;
    b->catch_distance = 0.012f;
    b->ember_strength = 9.0f;
    b->edge_noise = 0.55f;
    return o;
}

int burn_preset_log(Scene* s, vec3 at) {
    int o = scene_add_primitive(s, PRIM_PLANE, at);
    if (o < 0) return -1;
    scene_rename_object(s, o, TR("Tronco"));
    Mesh* m = &s->meshes[s->objects[o].mesh];
    log_mesh(m, 0.11f, 0.8f, 64, 96);
    s->objects[o].loc.z += 0.11f; // lying on the ground
    assign_material(&s->objects[o], simple_material(s, TR("Madeira"), 0.36f, 0.24f, 0.14f, 0.8f));
    int ig = ignition_empty(s, v3(at.x - 0.38f, at.y, at.z + 0.02f)); // under one end
    int k = burn_add(s, o, BURN_MODE_CHAR, ig);
    if (k < 0) return o;
    BurnSettings* b = &s->mods.items[k].burn;
    b->speed = 0.035f;
    b->fuel = 6.0f;
    b->ember_width = 0.03f;
    b->noise_scale = 0.08f;
    b->ignite_radius = 0.06f;
    return o;
}

int burn_quick(Scene* s, int object, int mode) {
    const Object* o = &s->objects[object];
    const Mesh* m = base_mesh(s, object);
    if (!m || o->type != OBJ_MESH || !m->vert_count) return -1;
    // the ignition at the object's lowest point (fire starts at the bottom and climbs)
    mat4 w = object_matrix(o);
    vec3 low = mat4_mul_point(w, m->co[0]);
    for (uint32_t v = 1; v < m->vert_count; v++) {
        vec3 p = mat4_mul_point(w, m->co[v]);
        if (p.z < low.z) low = p;
    }
    int ig = ignition_empty(s, low);
    int k = burn_add(s, object, mode, ig);
    if (k >= 0) { // the radius and the front's look from the object's size
        BurnSettings* b = &s->mods.items[k].burn;
        float size = fmaxf(fmaxf(o->scale.x, o->scale.y), o->scale.z) * fmaxf(0.5f * v3_len(v3_sub(m->bmax, m->bmin)), 0.01f);
        b->ignite_radius = fmaxf(0.08f * size, 0.01f);
        b->speed = fmaxf(0.04f * size, 0.005f);
        b->ember_width = fmaxf(0.03f * size, 0.002f);
        b->noise_scale = fmaxf(0.15f * size, 0.005f);
        b->catch_distance = fmaxf(0.04f * size, 0.005f);
        b->curl = mode == BURN_MODE_CONSUME ? 0.03f * size : b->curl;
    }
    return k;
}

// The smoke simulation in the scene (smoke_sim.h): domains, emitters from the objects, the per-frame cache, catch up,
// bake to OpenVDB files.
#include "smoke_sim.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "bake_writer.h"
#include "burn.h"
#include "i18n.h"
#include "physics.h"
#include "platform.h"
#include "scene.h"
#include "sim.h"
#include "sim_sdf.h"
#include "smoke_emit.h"
#include "tasks.h"
#include "icons_raster.h"
#include "io_common.h"
#include "vdb.h"
#include "volume_object.h"

// One frame of a domain's cache: its render data.
typedef struct SmokeFrame {
    int frame;
    SmokePacked packed;
    bool outdated;      // made with settings since changed (shown until simulated again)
    bool on_disk;       // baked: the data is read from the bake folder when needed
} SmokeFrame;

typedef struct EmitCache {
    uint64_t key;          // what the weights were voxelized from (0: free slot)
    SmokeFrameEmitter e;   // the weights (owned here)
    uint32_t used;         // the step that used it last
} EmitCache;

typedef struct SmokeRt {
    uint32_t uid;
    const Scene* scene;
    uint64_t key;          // what the cached frames were simulated with
    bool key_set;
    int last;              // the live state is the end of this frame (frame_start - 1: empty)
    bool live;             // a live state exists
    bool gpu;              // the live state is on the GPU
    SmokeGrid cpu;
    bool cpu_alloc;
    SmokeGpuGrid* g;
    int pending_frame;     // the GPU frame submitted, not collected yet (INT_MIN: none)
    int vres[3];
    float h;
    vec3 lo;
    SmokeFrame* frames;    // sorted by frame
    int count, cap;
    size_t bytes;
    // the render's grids of one frame
    VolumeGridSet grids;
    int grids_frame;
    uint64_t grids_key;
    bool grids_valid;
    bool grids_vel;        // S35: made with the velocity grid asked for (smoke_sim_want_velocity)
    float grids_look[6];   // S9, S31: the look they were made with
    // bake
    bool baked;
    int bake_start, bake_end;
    char bake_dir[300];
    double ms;             // last step (wall clock)
    uint64_t serial;       // bumped on every change of the shown data
    int shown;             // the frame shown now (INT_MIN: none)
    int voxels;            // active cells of the last simulated frame (bricks * 512, rough)
    // the voxelized emitters and colliders (session S3): an object's shape is voxelized again only when what it is
    // made from changes (its transform in the domain, its mesh's positions, its settings, the grid); the static
    // colliders are merged into one (one lookup per cell on the GPU instead of one per wall)
    struct EmitCache* ec;
    int ec_count, ec_cap;
    uint32_t ec_tick;
    double ms_emit;        // last frame's emitter collection (wall clock)
    int ec_hits, ec_misses;
    // S2: the mesh colliders as signed distance grids made on the GPU (sim_sdf.h), when the scene asks for them
    struct SimColClient* col;
    double ms_sdf;         // last frame: the grids (wall clock), and on the GPU
    double ms_sdf_gpu;
    int sdf_count;         // colliders taken by the grids in the last frame
    int target_object;     // S29: the shape target in the grids of the last frame (-1: none)
} SmokeRt;

#define NO_FRAME (-0x7fffffff)

static SmokeRt** g_rt;
static int g_rt_count, g_rt_cap;
static bool g_force_cpu;
static char g_file_path[1100];
static int g_catching;

static bool g_want_velocity;
void smoke_sim_want_velocity(bool on) { g_want_velocity = on; }

void smoke_sim_force_cpu(bool on) { g_force_cpu = on; }
void smoke_sim_set_file_path(const char* path) { snprintf(g_file_path, sizeof g_file_path, "%s", path ? path : ""); }

static const VolumeData* domain_data(const Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return NULL;
    const VolumeData* v = object_volume_c(s, &s->objects[object]);
    return v && v->source == VOL_SOURCE_SIM ? v : NULL;
}

static SmokeRt* rt_find(const Scene* s, uint32_t uid) {
    for (int i = 0; i < g_rt_count; i++)
        if (g_rt[i]->uid == uid && g_rt[i]->scene == s) return g_rt[i];
    return NULL;
}

static SmokeRt* rt_get(const Scene* s, uint32_t uid) {
    SmokeRt* r = rt_find(s, uid);
    if (r) return r;
    if (g_rt_count == g_rt_cap) {
        int cap = g_rt_cap ? g_rt_cap * 2 : 8;
        SmokeRt** n = realloc(g_rt, sizeof *n * (size_t)cap);
        if (!n) return NULL;
        g_rt = n;
        g_rt_cap = cap;
    }
    r = calloc(1, sizeof *r);
    if (!r) return NULL;
    r->uid = uid;
    r->scene = s;
    r->pending_frame = NO_FRAME;
    r->grids_frame = NO_FRAME;
    r->shown = NO_FRAME;
    g_rt[g_rt_count++] = r;
    return r;
}

static void live_free(SmokeRt* r) {
    if (r->cpu_alloc) smoke_grid_free(&r->cpu);
    r->cpu_alloc = false;
    if (r->g && smoke_gpu_default()) smoke_gpu_grid_destroy(smoke_gpu_default(), r->g);
    r->g = NULL;
    r->live = false;
    r->pending_frame = NO_FRAME;
}

static void frames_clear(SmokeRt* r, bool keep_disk) {
    int w = 0;
    for (int i = 0; i < r->count; i++) {
        if (keep_disk && r->frames[i].on_disk) {
            r->frames[w++] = r->frames[i];
            continue;
        }
        smoke_packed_free(&r->frames[i].packed);
    }
    r->count = w;
    r->bytes = 0;
    for (int i = 0; i < r->count; i++) r->bytes += smoke_packed_bytes(&r->frames[i].packed);
    r->grids_valid = false;
}

static void ec_clear(SmokeRt* r) {
    for (int i = 0; i < r->ec_count; i++) smoke_emit_free(&r->ec[i].e);
    free(r->ec);
    r->ec = NULL;
    r->ec_count = r->ec_cap = 0;
}

static void rt_free(SmokeRt* r) {
    live_free(r);
    simcol_client_free(r->col);
    frames_clear(r, false);
    free(r->frames);
    volume_set_free(&r->grids);
    ec_clear(r);
    free(r);
}

static int frame_index(const SmokeRt* r, int frame) {
    int a = 0, b = r->count - 1;
    while (a <= b) {
        int m = (a + b) / 2;
        if (r->frames[m].frame == frame) return m;
        if (r->frames[m].frame < frame) a = m + 1;
        else b = m - 1;
    }
    return -1;
}

// Keeps the cache under the budget: drops the frames farthest from `keep`. An on-disk (baked) frame keeps its entry and
// only lets its data go: it is read from its file again when shown (a bake of a dense fire kept every frame in memory
// and ran out of it).
static void enforce_budget(SmokeRt* r, size_t budget, int keep) {
    while (r->bytes > budget && r->count > 1) {
        int worst = -1, wd = -1;
        for (int i = 0; i < r->count; i++) {
            if (r->frames[i].frame == keep || (r->frames[i].on_disk && !r->frames[i].packed.count)) continue;
            int d = abs(r->frames[i].frame - keep);
            if (d > wd) wd = d, worst = i;
        }
        if (worst < 0) break;
        r->bytes -= smoke_packed_bytes(&r->frames[worst].packed);
        smoke_packed_free(&r->frames[worst].packed);
        if (r->frames[worst].on_disk) {
            r->bytes += smoke_packed_bytes(&r->frames[worst].packed); // the empty entry, as cache_put counts it
            continue;
        }
        memmove(&r->frames[worst], &r->frames[worst + 1], sizeof *r->frames * (size_t)(r->count - worst - 1));
        r->count--;
    }
}

static bool cache_put(SmokeRt* r, int frame, SmokePacked* p, size_t budget) {
    int at = frame_index(r, frame);
    if (at >= 0) {
        r->bytes -= smoke_packed_bytes(&r->frames[at].packed);
        smoke_packed_free(&r->frames[at].packed);
        r->frames[at].packed = *p;
        r->frames[at].outdated = false;
        r->frames[at].on_disk = false;
    } else {
        if (r->count == r->cap) {
            int cap = r->cap ? r->cap * 2 : 64;
            SmokeFrame* n = realloc(r->frames, sizeof *n * (size_t)cap);
            if (!n) {
                smoke_packed_free(p);
                return false;
            }
            r->frames = n;
            r->cap = cap;
        }
        int pos = r->count;
        while (pos > 0 && r->frames[pos - 1].frame > frame) pos--;
        memmove(&r->frames[pos + 1], &r->frames[pos], sizeof *r->frames * (size_t)(r->count - pos));
        r->frames[pos].frame = frame;
        r->frames[pos].packed = *p;
        r->frames[pos].outdated = false;
        r->frames[pos].on_disk = false;
        r->count++;
    }
    r->bytes += smoke_packed_bytes(p);
    memset(p, 0, sizeof *p);
    r->voxels = 0;
    enforce_budget(r, budget, frame);
    return true;
}

// --- Domain geometry ----------------------------------------------------------------------------------------------------

void smoke_domain_frame(const Scene* s, int object, float frame, mat4* dom_to_world, vec3* size) {
    mat4 m = frame == (float)s->frame_current ? object_matrix(&s->objects[object]) : phys_object_matrix_at(s, object, frame);
    vec3 ax[3] = { v3(m.m[0], m.m[1], m.m[2]), v3(m.m[4], m.m[5], m.m[6]), v3(m.m[8], m.m[9], m.m[10]) };
    float sc[3];
    for (int a = 0; a < 3; a++) {
        sc[a] = v3_len(ax[a]);
        if (sc[a] < 1e-8f) sc[a] = 1e-8f;
        ax[a] = v3_scale(ax[a], 1.0f / sc[a]);
    }
    mat4 r = mat4_identity();
    for (int a = 0; a < 3; a++) r.m[a * 4] = ax[a].x, r.m[a * 4 + 1] = ax[a].y, r.m[a * 4 + 2] = ax[a].z;
    r.m[12] = m.m[12], r.m[13] = m.m[13], r.m[14] = m.m[14];
    *dom_to_world = r;
    *size = v3(2.0f * sc[0], 2.0f * sc[1], 2.0f * sc[2]);
}

void smoke_domain_grid(const SmokeDomain* d, vec3 size, int vres[3], float* h, vec3* lo) {
    float vs = d->voxel_size > 1e-4f ? d->voxel_size : 1e-4f;
    float longest = fmaxf(size.x, fmaxf(size.y, size.z));
    int maxr = d->max_resolution > 16 ? d->max_resolution : 16;
    if (longest / vs > (float)maxr) vs = longest / (float)maxr;
    float sz[3] = { size.x, size.y, size.z };
    for (int a = 0; a < 3; a++) {
        int n = (int)ceilf(sz[a] / vs - 1e-3f);
        if (n < 16) n = 16;
        vres[a] = (n + 15) / 16 * 16;
    }
    *h = vs;
    // centered: the grid may be a little bigger than the box (whole blocks of 16)
    *lo = v3(-0.5f * (float)vres[0] * vs, -0.5f * (float)vres[1] * vs, -0.5f * (float)vres[2] * vs);
}

static void index_to_domain(const Scene* s, int object, mat4* out, float frame) {
    const VolumeData* v = domain_data(s, object);
    mat4 dw;
    vec3 size;
    smoke_domain_frame(s, object, frame, &dw, &size);
    int vres[3];
    float h;
    vec3 lo;
    smoke_domain_grid(&v->smoke, size, vres, &h, &lo);
    // virtual index (the cell center at index + 0.5... the VDB convention: the center of cell i is at index i)
    *out = mat4_mul(mat4_translate(v3(lo.x + 0.5f * h, lo.y + 0.5f * h, lo.z + 0.5f * h)), mat4_scale(v3(h, h, h)));
}

mat4 smoke_index_to_object(const Scene* s, int object) {
    mat4 i2d;
    index_to_domain(s, object, &i2d, (float)s->frame_current);
    mat4 dw;
    vec3 size;
    smoke_domain_frame(s, object, (float)s->frame_current, &dw, &size);
    mat4 inv_scale = mat4_scale(v3(2.0f / size.x, 2.0f / size.y, 2.0f / size.z));
    return mat4_mul(inv_scale, i2d);
}

mat4 smoke_index_to_world(const Scene* s, int object) {
    mat4 i2d;
    index_to_domain(s, object, &i2d, (float)s->frame_current);
    mat4 dw;
    vec3 size;
    smoke_domain_frame(s, object, (float)s->frame_current, &dw, &size);
    return mat4_mul(dw, i2d);
}

// --- Keys -------------------------------------------------------------------------------------------------------------

static uint64_t hash_bytes(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

static bool object_animated(const Object* o) {
    for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++)
        if (o->layer_action[l] >= 0) return true;
    return o->parent >= 0;
}

// What the simulation depends on, but the animation: the domain's settings (not the look) and size, the emitters'
// settings, the static emitters' transforms, their meshes, the scene's time and gravity.
// S29: an object by its name (-1), and the domain's box in world space.
static int find_named_object(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (!strcmp(s->objects[i].name, name)) return i;
    return -1;
}

static void domain_world_box(const Scene* s, int object, vec3* lo, vec3* hi) {
    mat4 dw;
    vec3 size;
    smoke_domain_frame(s, object, (float)s->frame_current, &dw, &size);
    for (int k = 0; k < 8; k++) {
        vec3 p = mat4_mul_point(dw, v3((k & 1 ? 0.5f : -0.5f) * size.x, (k & 2 ? 0.5f : -0.5f) * size.y, (k & 4 ? 0.5f : -0.5f) * size.z));
        *lo = k ? v3_min(*lo, p) : p, *hi = k ? v3_max(*hi, p) : p;
    }
}

static uint64_t sim_key(const Scene* s, int object) {
    const VolumeData* v = domain_data(s, object);
    SmokeDomain d = v->smoke;
    d.fire_color = 0;
    d.display_density = d.display_flame = 0.0f;
    d.look_density = d.look_contrast = d.look_flame = d.look_erosion = d.look_erosion_scale = 0.0f; // S9: no new simulation
    d.fire_light = d.fire_light_count = 0.0f; // S11: nor for the fire's lights
    d.look_toon = 0.0f;                       // S31: nor for the toon look
    d.smoke_color = v3(0, 0, 0);
    d.cache_budget_mb = 0;
    memset(d.bake_dir, 0, sizeof d.bake_dir);
    d.bake_half = false;
    uint64_t h = hash_bytes(1469598103934665603ull, &d, sizeof d);
    const Object* dom = &s->objects[object];
    if (!object_animated(dom)) h = hash_bytes(h, &dom->scale, sizeof dom->scale);
    h = hash_bytes(h, &s->fps, sizeof s->fps);
    vec3 g = s->use_gravity ? s->gravity : v3(0, 0, 0);
    h = hash_bytes(h, &g, sizeof g);
    uint64_t bk = burn_fire_key(s); // the burning objects that feed the domain (burn.h)
    h = hash_bytes(h, &bk, sizeof bk);
    int target = v->smoke.target_object[0] ? find_named_object(s, v->smoke.target_object) : -1; // S29: the shape target
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (i == object || (!o->smoke.emit && !o->smoke.collide && i != target)) continue;
        h = hash_bytes(h, &i, sizeof i);
        h = hash_bytes(h, &o->smoke, sizeof o->smoke);
        h = hash_bytes(h, &o->visible, sizeof o->visible);
        if (!object_animated(o)) {
            h = hash_bytes(h, &o->loc, sizeof o->loc);
            h = hash_bytes(h, &o->rot, sizeof o->rot);
            h = hash_bytes(h, &o->scale, sizeof o->scale);
        }
        if (o->mesh >= 0 && o->mesh < s->mesh_cap && s->meshes[o->mesh].used)
            h = hash_bytes(h, &s->meshes[o->mesh].revision, sizeof s->meshes[o->mesh].revision);
    }
    return h;
}

// --- Emitters of a frame ------------------------------------------------------------------------------------------------

typedef struct EmitList {
    SmokeFrameEmitter* em;
    int count, cap;
} EmitList;

static SmokeFrameEmitter* emit_push(EmitList* l) {
    if (l->count == l->cap) {
        int cap = l->cap ? l->cap * 2 : 8;
        SmokeFrameEmitter* n = realloc(l->em, sizeof *n * (size_t)cap);
        if (!n) return NULL;
        l->em = n;
        l->cap = cap;
    }
    return &l->em[l->count++];
}

// The emitters with a data_key borrow their weights from the domain's cache (EmitCache); the others own them.
static void emit_list_free(EmitList* l) {
    for (int i = 0; i < l->count; i++)
        if (!l->em[i].data_key) smoke_emit_free(&l->em[i]);
    free(l->em);
    memset(l, 0, sizeof *l);
}

static EmitCache* ec_find(SmokeRt* r, uint64_t key) {
    for (int i = 0; i < r->ec_count; i++)
        if (r->ec[i].key == key) return &r->ec[i];
    return NULL;
}

// Keeps `e` (its weights move to the cache) under `key`; e becomes a borrowing copy.
static void ec_put(SmokeRt* r, uint64_t key, SmokeFrameEmitter* e) {
    if (!key) key = 1;
    if (r->ec_count == r->ec_cap) {
        int cap = r->ec_cap ? r->ec_cap * 2 : 16;
        EmitCache* n = realloc(r->ec, sizeof *n * (size_t)cap);
        if (!n) return; // e keeps owning its weights
        r->ec = n;
        r->ec_cap = cap;
    }
    EmitCache* c = &r->ec[r->ec_count++];
    c->key = key;
    c->e = *e;
    c->e.data_key = key;
    c->used = r->ec_tick;
    e->data_key = key;
}

// Drops the shapes the last collection did not use (objects that moved get new keys every frame).
static void ec_trim(SmokeRt* r) {
    int w = 0;
    for (int i = 0; i < r->ec_count; i++) {
        if (r->ec[i].used == r->ec_tick) r->ec[w++] = r->ec[i];
        else smoke_emit_free(&r->ec[i].e);
    }
    r->ec_count = w;
}

static uint64_t key_mix(uint64_t h, uint64_t v) {
    h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    return h * 0x100000001b3ull;
}

// The static colliders (no velocity) merged into one emitter: the union of their boxes, the max of their weights (a
// cell is solid where any weight reaches 0.5: the same cells as one by one). Cached by the members' keys.
static void merge_static_colliders(SmokeRt* r, EmitList* l) {
    int members = 0;
    uint64_t key = 0x5ca1ab1e;
    int lo[3] = { INT_MAX, INT_MAX, INT_MAX }, hi[3] = { INT_MIN, INT_MIN, INT_MIN };
    for (int i = 0; i < l->count; i++) {
        const SmokeFrameEmitter* e = &l->em[i];
        if (!e->collider || !e->data_key || v3_len(e->lin_vel) != 0.0f || v3_len(e->ang_vel) != 0.0f) continue;
        members++;
        key = key_mix(key, e->data_key);
        for (int a = 0; a < 3; a++) {
            if (e->lo[a] < lo[a]) lo[a] = e->lo[a];
            if (e->lo[a] + e->dim[a] - 1 > hi[a]) hi[a] = e->lo[a] + e->dim[a] - 1;
        }
    }
    if (members < 2 || !sim_fast()) return;
    EmitCache* c = ec_find(r, key);
    SmokeFrameEmitter merged;
    if (c) {
        c->used = r->ec_tick;
        merged = c->e;
        r->ec_hits++;
    } else {
        memset(&merged, 0, sizeof merged);
        size_t n = 1;
        for (int a = 0; a < 3; a++) merged.lo[a] = lo[a], merged.dim[a] = hi[a] - lo[a] + 1, n *= (size_t)merged.dim[a];
        merged.weight = calloc(n, sizeof(float));
        if (!merged.weight) return;
        for (int i = 0; i < l->count; i++) {
            const SmokeFrameEmitter* e = &l->em[i];
            if (!e->collider || !e->data_key || v3_len(e->lin_vel) != 0.0f || v3_len(e->ang_vel) != 0.0f) continue;
            for (int k = 0; k < e->dim[2]; k++)
                for (int j = 0; j < e->dim[1]; j++) {
                    const float* src = &e->weight[((size_t)k * e->dim[1] + j) * e->dim[0]];
                    float* dst = &merged.weight[(((size_t)(e->lo[2] + k - lo[2]) * merged.dim[1]) + (e->lo[1] + j - lo[1])) * merged.dim[0] +
                                                (e->lo[0] - lo[0])];
                    for (int x = 0; x < e->dim[0]; x++)
                        if (src[x] > dst[x]) dst[x] = src[x];
                }
        }
        merged.collider = true;
        merged.set = l->em[0].set;
        merged.set.emit = false;
        merged.set.collide = true;
        ec_put(r, key, &merged);
        r->ec_misses++;
    }
    // the members leave the list (they borrow: nothing to free), the merged one takes the first slot
    int w = 0;
    bool placed = false;
    for (int i = 0; i < l->count; i++) {
        const SmokeFrameEmitter* e = &l->em[i];
        bool member = e->collider && e->data_key && v3_len(e->lin_vel) == 0.0f && v3_len(e->ang_vel) == 0.0f;
        if (!member) {
            l->em[w++] = l->em[i];
        } else if (!placed) {
            l->em[w++] = merged;
            placed = true;
        }
    }
    l->count = w;
}

// Is a mesh closed (every edge on exactly two faces)? Cached per mesh revision.
typedef struct ClosedCache {
    const Mesh* m;
    uint32_t revision, stamp;
    bool closed;
} ClosedCache;
static ClosedCache g_closed[32];

static bool mesh_is_closed(const Mesh* m) {
    for (int i = 0; i < 32; i++)
        if (g_closed[i].m == m && g_closed[i].revision == m->revision && g_closed[i].stamp == m->topo_stamp) return g_closed[i].closed;
    // count the uses of each vertex pair through a hash
    uint32_t cap = 16;
    while (cap < m->loop_count * 2) cap <<= 1;
    uint64_t* keys = calloc(cap, sizeof *keys);
    uint8_t* uses = calloc(cap, 1);
    bool closed = keys && uses && m->face_count > 0;
    for (uint32_t f = 0; closed && f < m->face_count; f++) {
        uint32_t st = m->face_start[f], n = m->face_size[f];
        for (uint32_t k = 0; k < n; k++) {
            uint32_t a = m->loops[st + k], b = m->loops[st + (k + 1) % n];
            uint64_t key = a < b ? ((uint64_t)a << 32 | b) : ((uint64_t)b << 32 | a);
            key += 1;
            uint32_t hh = (uint32_t)(key * 0x9e3779b97f4a7c15ull >> 32) & (cap - 1);
            while (keys[hh] && keys[hh] != key) hh = (hh + 1) & (cap - 1);
            keys[hh] = key;
            if (uses[hh] < 255) uses[hh]++;
        }
    }
    for (uint32_t i = 0; closed && i < cap; i++)
        if (keys[i] && uses[i] != 2) closed = false;
    free(keys);
    free(uses);
    static int next;
    g_closed[next] = (ClosedCache){ m, m->revision, m->topo_stamp, closed };
    next = (next + 1) % 32;
    return closed;
}

static vec3 mat_center(mat4 m) { return v3(m.m[12], m.m[13], m.m[14]); }

// Angular velocity (domain frame, rad/s) of a rotation from a to b over dt: the axis-angle of B A^T.
static vec3 angular_velocity(mat4 a, mat4 b, float dt) {
    // orthonormal parts
    float ra[9], rb[9];
    for (int c = 0; c < 3; c++) {
        vec3 x = v3(a.m[c * 4], a.m[c * 4 + 1], a.m[c * 4 + 2]), y = v3(b.m[c * 4], b.m[c * 4 + 1], b.m[c * 4 + 2]);
        float lx = v3_len(x), ly = v3_len(y);
        if (lx > 0) x = v3_scale(x, 1.0f / lx);
        if (ly > 0) y = v3_scale(y, 1.0f / ly);
        ra[c * 3] = x.x, ra[c * 3 + 1] = x.y, ra[c * 3 + 2] = x.z;
        rb[c * 3] = y.x, rb[c * 3 + 1] = y.y, rb[c * 3 + 2] = y.z;
    }
    // R = B A^T (column-major 3x3)
    float R[9];
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) {
            float sum = 0;
            for (int k = 0; k < 3; k++) sum += rb[k * 3 + r] * ra[k * 3 + c];
            R[c * 3 + r] = sum;
        }
    float tr = R[0] + R[4] + R[8], cs = 0.5f * (tr - 1.0f);
    cs = cs < -1 ? -1 : cs > 1 ? 1 : cs;
    float ang = acosf(cs);
    if (ang < 1e-6f || dt <= 0) return v3(0, 0, 0);
    vec3 axis = v3(R[5] - R[7], R[6] - R[2], R[1] - R[3]);
    float l = v3_len(axis);
    if (l < 1e-8f) return v3(0, 0, 0);
    return v3_scale(axis, ang / (l * dt));
}

// The emitters and colliders of the scene at `frame` (the scene evaluated there), in the domain frame.
// What an emitter's or collider's weights are made from (0: not cached, particles). The mesh by its revision, its
// deformation serial and a sample of its positions (edits that move vertices without a rebuild).
static uint64_t shape_key(Scene* s, const Object* o, const SmokeGrid* shape, int role, float thick, bool normals, mat4 o2d) {
    const SmokeObject* set = &o->smoke;
    if (set->shape == SMOKE_SHAPE_PARTICLES || !sim_fast()) return 0;
    uint64_t h = hash_bytes(1469598103934665603ull, &role, sizeof role);
    h = hash_bytes(h, &set->shape, sizeof set->shape);
    h = hash_bytes(h, &thick, sizeof thick);
    h = hash_bytes(h, &normals, sizeof normals);
    h = hash_bytes(h, o2d.m, sizeof o2d.m);
    h = hash_bytes(h, shape->vres, sizeof shape->vres);
    h = hash_bytes(h, &shape->h, sizeof shape->h);
    h = hash_bytes(h, &shape->lo, sizeof shape->lo);
    if (set->shape < SMOKE_SHAPE_SPHERE || set->shape > SMOKE_SHAPE_CAPSULE) {
        const Mesh* me = object_has_mesh(o) ? object_eval_mesh(s, (Object*)o) : NULL;
        if (!me) return 0;
        h = hash_bytes(h, &me, sizeof me);
        h = hash_bytes(h, &me->revision, sizeof me->revision);
        h = hash_bytes(h, &me->deform_serial, sizeof me->deform_serial);
        h = hash_bytes(h, &me->tri_count, sizeof me->tri_count);
        h = hash_bytes(h, &me->vert_count, sizeof me->vert_count);
        uint32_t n = me->rvert_count, stride = n > 64 ? n / 64 : 1;
        for (uint32_t k = 0; me->rverts && k < n; k += stride) h = hash_bytes(h, me->rverts[k].pos, sizeof me->rverts[k].pos);
        uint32_t nv = me->vert_count, sv = nv > 64 ? nv / 64 : 1;
        for (uint32_t k = 0; me->co && k < nv; k += sv) h = hash_bytes(h, &me->co[k], sizeof me->co[k]);
    }
    return h ? h : 1;
}

static void collect_emitters(Scene* s, SmokeRt* r, int dom_obj, const SmokeGrid* shape, mat4 world_to_dom, float frame, EmitList* out) {
    r->ec_tick++;
    float fps = s->fps > 0 ? s->fps : 24.0f;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (i == dom_obj || (!o->smoke.emit && !o->smoke.collide) || !o->visible) continue;
        SmokeObject set = o->smoke;
        float act = set.emit ? smoke_object_active(&set, frame, fps) : 0.0f;
        mat4 m = object_matrix(o), mp = phys_object_matrix_at(s, i, frame - 1.0f);
        mat4 o2d = mat4_mul(world_to_dom, m), o2d_prev = mat4_mul(world_to_dom, mp);
        vec3 c = mat_center(o2d), cp = mat_center(o2d_prev);
        vec3 lin = v3_scale(v3_sub(c, cp), fps);
        vec3 ang = angular_velocity(o2d_prev, o2d, 1.0f / fps);
        for (int role = 0; role < 2; role++) { // 0 emitter, 1 collider
            if (role == 0 && (!set.emit || act <= 0.0f)) continue;
            if (role == 1 && !set.collide) continue;
            if (role == 1 && simcol_client_has(r->col, i)) continue; // S2: already a GPU signed distance grid
            SmokeFrameEmitter e;
            memset(&e, 0, sizeof e);
            bool ok = false;
            float thick = role == 1 ? 0.0f : set.surface_thickness;
            bool normals = role == 0 && set.velocity_normal != 0.0f;
            uint64_t key = shape_key(s, o, shape, role, thick, normals, o2d);
            EmitCache* hit = key ? ec_find(r, key) : NULL;
            if (hit) {
                hit->used = r->ec_tick;
                e = hit->e;
                ok = true;
                r->ec_hits++;
            } else if (set.shape >= SMOKE_SHAPE_SPHERE && set.shape <= SMOKE_SHAPE_CAPSULE) {
                ok = smoke_emit_shape(&e, shape, set.shape, o2d, thick, normals);
            } else if (set.shape == SMOKE_SHAPE_PARTICLES) {
                int sys[16];
                int ns = particles_systems_of(s, i, sys, 16);
                vec3* pts = NULL;
                int np = 0, cap = 0;
                for (int k = 0; k < ns; k++) {
                    const ParticleRuntime* rt = particles_runtime_peek(s, sys[k]);
                    if (!rt || !rt->pos) continue;
                    const ParticleSystem* ps = &s->particles.systems[sys[k]];
                    const ParticleSettings* st = &s->particles.settings[ps->settings];
                    for (int p = 0; p < rt->count; p++) {
                        float birth = st->frame_start + (st->frame_end - st->frame_start) * (float)p / (float)(st->count > 0 ? st->count : 1);
                        if (birth > rt->frame || rt->pos[p * 4 + 3] <= rt->frame) continue;
                        if (np == cap) {
                            cap = cap ? cap * 2 : 1024;
                            vec3* n = realloc(pts, sizeof *n * (size_t)cap);
                            if (!n) break;
                            pts = n;
                        }
                        pts[np++] = mat4_mul_point(world_to_dom, v3(rt->pos[p * 4], rt->pos[p * 4 + 1], rt->pos[p * 4 + 2]));
                    }
                }
                ok = np > 0 && smoke_emit_spheres(&e, shape, pts, np, set.particle_radius);
                free(pts);
            } else { // a mesh (and a curve's evaluated mesh)
                const Mesh* me = object_has_mesh(o) ? object_eval_mesh(s, o) : NULL;
                if (me && me->tri_count > 0 && me->rindices) {
                    vec3* tri = malloc(sizeof(vec3) * 3 * me->tri_count);
                    if (tri) {
                        for (uint32_t t = 0; t < me->tri_count * 3; t++) {
                            const float* p = me->rverts[me->rindices[t]].pos;
                            tri[t] = mat4_mul_point(o2d, v3(p[0], p[1], p[2]));
                        }
                        bool closed = mesh_is_closed(me);
                        ok = smoke_emit_mesh(&e, shape, tri, (int)me->tri_count, closed, closed ? thick : fmaxf(thick, shape->h));
                        free(tri);
                    }
                } else if (me && me->loose_count > 0) { // a curve without bevel: capsules along its wire
                    vec3* pts = malloc(sizeof(vec3) * me->vert_count);
                    if (pts) {
                        for (uint32_t k = 0; k < me->vert_count; k++) pts[k] = mat4_mul_point(o2d, me->co[k]);
                        ok = smoke_emit_polyline(&e, shape, pts, (int)me->vert_count, fmaxf(set.surface_thickness, shape->h));
                        free(pts);
                    }
                }
            }
            if (ok && !hit && key) {
                ec_put(r, key, &e);
                r->ec_misses++;
            }
            if (!ok) {
                if (!e.data_key) smoke_emit_free(&e);
                continue;
            }
            e.collider = role == 1;
            e.set = set;
            if (role == 0) {
                e.set.density *= act, e.set.temperature *= act, e.set.fuel *= act, e.set.flame *= act, e.set.expansion *= act;
                // the initial velocity is world: into the domain frame
                e.set.velocity = mat4_mul_dir(world_to_dom, set.velocity);
            }
            e.lin_vel = lin;
            e.ang_vel = ang;
            e.center = c;
            e.noise_seed = (float)((uint32_t)(i * 2654435761u) >> 8);
            SmokeFrameEmitter* slot = emit_push(out);
            if (!slot) {
                if (!e.data_key) smoke_emit_free(&e);
                continue;
            }
            *slot = e;
        }
    }
    // The burning objects' fronts (burn.h, S4): their hot points emit fuel, heat, flame and some smoke
    BurnFire* fires = NULL;
    int nfires = burn_fire_sources(s, &fires);
    for (int k = 0; k < nfires; k++) {
        const BurnFire* bf = &fires[k];
        if (bf->object == dom_obj || !bf->count) continue;
        vec3* pts = malloc(sizeof(vec3) * (size_t)bf->count);
        if (!pts) continue;
        for (int p = 0; p < bf->count; p++) pts[p] = mat4_mul_point(world_to_dom, bf->points[p]);
        SmokeFrameEmitter e;
        memset(&e, 0, sizeof e);
        bool ok = smoke_emit_spheres(&e, shape, pts, bf->count, fmaxf(bf->radius, shape->h * 0.75f));
        free(pts);
        if (!ok) {
            smoke_emit_free(&e);
            continue;
        }
        smoke_object_defaults(&e.set);
        e.set.emit = true;
        e.set.density = 0.4f * bf->amount;
        e.set.temperature = 1.5f * bf->amount;
        e.set.fuel = 1.2f * bf->amount;
        e.set.flame = 1.0f * bf->amount;
        e.set.noise = 0.4f;
        e.set.velocity_normal = 0.0f;
        e.noise_seed = (float)((uint32_t)(bf->object * 2246822519u) >> 8);
        SmokeFrameEmitter* slot = emit_push(out);
        if (!slot) {
            smoke_emit_free(&e);
            continue;
        }
        *slot = e;
    }
    burn_fire_sources_free(fires, nfires);
}

// --- Stepping -----------------------------------------------------------------------------------------------------------

static bool use_gpu(const SmokeDomain* d) {
    if (g_force_cpu || d->device == SMOKE_DEVICE_CPU) return false;
    return smoke_gpu_default() != NULL;
}

// The box the next frame needs: the content of the last one (+ margin) and the emitters, rounded to 16 cells.
static void needed_box(const SmokeRt* r, const SmokeDomain* d, const SmokePacked* last, const SmokeGrid* cpu, const EmitList* em,
                       int lo[3], int n[3]) {
    if (!d->adaptive) {
        for (int a = 0; a < 3; a++) lo[a] = 0, n[a] = r->vres[a];
        return;
    }
    int margin = d->adapt_margin > 0 ? d->adapt_margin : 0;
    if (cpu) { // the CPU grid knows its content
        smoke_grid_needed_box(cpu, em->em, em->count, margin, d->adapt_threshold, lo, n);
        return;
    }
    // GPU: the last frame's occupied cells and the emitters, in a scratch grid header (no fields)
    SmokeGrid tmp;
    memset(&tmp, 0, sizeof tmp);
    for (int a = 0; a < 3; a++) tmp.vres[a] = r->vres[a];
    float content[4] = { 1, 0, 0, 0 };
    // emulate the content as a 1-cell box at the bounds' corners
    int a0[3] = { 1 << 30, 1 << 30, 1 << 30 }, b0[3] = { -(1 << 30), -(1 << 30), -(1 << 30) };
    bool any = false;
    if (last && last->any) {
        for (int a = 0; a < 3; a++) a0[a] = last->lo[a], b0[a] = last->hi[a];
        any = true;
    }
    for (int e = 0; e < em->count; e++) {
        if (em->em[e].collider) continue;
        for (int a = 0; a < 3; a++) {
            if (em->em[e].lo[a] < a0[a]) a0[a] = em->em[e].lo[a];
            int hi = em->em[e].lo[a] + em->em[e].dim[a] - 1;
            if (hi > b0[a]) b0[a] = hi;
        }
        any = true;
    }
    (void)content;
    if (!any) {
        smoke_grid_needed_box(&tmp, NULL, 0, margin, d->adapt_threshold, lo, n);
        return;
    }
    for (int a = 0; a < 3; a++) {
        int l = a0[a] - margin < 0 ? 0 : (a0[a] - margin) / 16 * 16, hh = b0[a] + margin + 1;
        hh = (hh + 15) / 16 * 16;
        if (hh > r->vres[a]) hh = r->vres[a];
        if (hh - l < 16) {
            if (l + 16 <= r->vres[a]) hh = l + 16;
            else l = hh - 16;
        }
        lo[a] = l;
        n[a] = hh - l;
    }
}

// Keeps the box unless the new one needs more room or is much smaller (no reallocation every frame).
static void stable_box(const int cur_lo[3], const int cur_n[3], bool have, int lo[3], int n[3], const int* vres) {
    if (!have) return;
    bool inside = true;
    long long vc = 1, vn = 1;
    for (int a = 0; a < 3; a++) {
        if (lo[a] < cur_lo[a] || lo[a] + n[a] > cur_lo[a] + cur_n[a]) inside = false;
        vc *= cur_n[a], vn *= n[a];
    }
    if (inside && vn * 2 > vc) {
        for (int a = 0; a < 3; a++) lo[a] = cur_lo[a], n[a] = cur_n[a];
        return;
    }
    // Growing (session S3): the new box covers the current one and gets room ahead on the sides that grew (a quarter of
    // the needed size, in steps of 16 cells), so a spreading fire reallocates a few times instead of every 16 cells (each
    // reallocation of the images took 30 ms to seconds on a busy GPU).
    if (!inside && sim_fast() && vres) {
        for (int a = 0; a < 3; a++) {
            int l = lo[a], h = lo[a] + n[a];
            int cl = cur_lo[a], ch = cur_lo[a] + cur_n[a];
            int pad = (n[a] / 4 + 15) / 16 * 16;
            if (pad < 16) pad = 16;
            int nl = l < cl ? l - pad : cl, nh = h > ch ? h + pad : ch;
            if (nl < 0) nl = 0;
            nl = nl / 16 * 16;
            if (nh > vres[a]) nh = vres[a];
            if (nh - nl < 16) nh = nl + 16 <= vres[a] ? nl + 16 : vres[a];
            lo[a] = nl;
            n[a] = nh - nl;
        }
    }
}

static const SmokePacked* last_packed(const SmokeRt* r) {
    int i = frame_index(r, r->last);
    return i >= 0 ? &r->frames[i].packed : NULL;
}

static bool collect_gpu(SmokeRt* r, const SmokeDomain* d) {
    if (r->pending_frame == NO_FRAME || !r->g || !smoke_gpu_default()) return true;
    SmokePacked p;
    bool ok = smoke_gpu_collect(smoke_gpu_default(), r->g, &p);
    int f = r->pending_frame;
    r->pending_frame = NO_FRAME;
    if (!ok) return false;
    r->ms = smoke_gpu_last_ms(r->g);
    r->voxels = p.count * 512;
    cache_put(r, f, &p, (size_t)(d->cache_budget_mb > 0 ? d->cache_budget_mb : 1) << 20);
    r->serial++;
    return true;
}

// S2: the mesh colliders of the frame as signed distance grids made on the GPU (the scene's option; GPU solver only).
// collect_emitters then leaves those objects out of the CPU voxelization.
static void sdf_colliders(Scene* s, SmokeRt* r, int dom_obj, float cell, bool fresh, float dt) {
    r->sdf_count = 0;
    r->ms_sdf = r->ms_sdf_gpu = 0.0;
    SmokeGpu* gpu = r->gpu && r->g ? smoke_gpu_default() : NULL;
    // S29: the shape target (with or without the colliders' option), as a grid over the whole domain
    const SmokeDomain* dd = &domain_data(s, dom_obj)->smoke;
    int target = dd->target_object[0] && simcol_available() ? find_named_object(s, dd->target_object) : -1;
    if (target == dom_obj || (target >= 0 && !simcol_object_ok(s, target))) target = -1;
    r->target_object = gpu ? target : -1;
    if (!gpu || (!simcol_enabled(s) && target < 0)) { // the CPU solver, or nothing for the GPU grids: the voxelized colliders
        if (gpu) smoke_gpu_grid_set_sdf(gpu, r->g, VK_NULL_HANDLE);
        if (r->col) simcol_client_free(r->col);
        r->col = NULL;
        return;
    }
    SimColObject objs[SDF_MAX_COLLIDERS];
    int n = 0;
    if (target >= 0) {
        SimColObject t = { target, 0.0f, 0.0f };
        t.kind = SDF_KIND_TARGET;
        t.spread = true;
        t.use_box = true;
        domain_world_box(s, dom_obj, &t.box_lo, &t.box_hi);
        objs[n++] = t;
    }
    for (int i = 0; simcol_enabled(s) && i < s->object_count && n < SDF_MAX_COLLIDERS; i++) {
        const Object* o = &s->objects[i];
        if (i == dom_obj || i == target || !o->smoke.collide || !o->visible || o->smoke.shape != SMOKE_SHAPE_MESH || !simcol_object_ok(s, i))
            continue;
        objs[n++] = (SimColObject){ i, o->smoke.collider_friction, 0.0f };
    }
    if (!r->col) r->col = simcol_client_create();
    if (!r->col) return;
    smoke_gpu_wait(gpu, r->g); // the frame in flight still reads the set
    SdfSet* set = simcol_client_update(r->col, s, objs, n, cell, dt, fresh, NULL);
    smoke_gpu_grid_set_sdf(gpu, r->g, set && sdf_set_count(set) > 0 ? sdf_set_buffer(set) : VK_NULL_HANDLE);
    SimColStats st = simcol_client_stats(r->col);
    r->sdf_count = set ? sdf_set_count(set) : 0;
    r->ms_sdf = st.wall_ms, r->ms_sdf_gpu = st.gpu_ms;
}

// Simulates frame `frame` from the live state at frame - 1 (the scene evaluated at `frame`).
static bool step_frame(Scene* s, int object, SmokeRt* r, int frame) {
    const VolumeData* v = domain_data(s, object);
    const SmokeDomain* d = &v->smoke;
    float fps = s->fps > 0 ? s->fps : 24.0f;
    mat4 dw;
    vec3 size;
    smoke_domain_frame(s, object, (float)frame, &dw, &size);
    int vres[3];
    float h;
    vec3 lo;
    smoke_domain_grid(d, size, vres, &h, &lo);
    bool gpu = use_gpu(d);
    bool fresh = !r->live || r->gpu != gpu || vres[0] != r->vres[0] || vres[1] != r->vres[1] || vres[2] != r->vres[2] || h != r->h;
    if (fresh) {
        live_free(r);
        for (int a = 0; a < 3; a++) r->vres[a] = vres[a];
        r->h = h;
        r->lo = lo;
        r->gpu = gpu;
        if (gpu) {
            r->g = smoke_gpu_grid_create(smoke_gpu_default(), vres, h, lo, !d->half_velocity);
            if (!r->g) gpu = r->gpu = false;
        }
        if (!gpu) {
            if (!smoke_grid_init(&r->cpu, vres, h, lo)) return false;
            r->cpu_alloc = true;
            int bl[3] = { 0, 0, 0 }, bn[3] = { 16, 16, 16 };
            if (d->adaptive) {
                smoke_grid_needed_box(&r->cpu, NULL, 0, 0, 1.0f, bl, bn);
                smoke_grid_resize(&r->cpu, bl, bn);
            }
        }
        r->live = true;
    }
    mat4 world_to_dom;
    mat4_inverse(dw, &world_to_dom);
    SmokeGrid shape;
    memset(&shape, 0, sizeof shape);
    for (int a = 0; a < 3; a++) shape.vres[a] = vres[a];
    shape.h = h;
    shape.lo = lo;
    sdf_colliders(s, r, object, h * v3_len(mat4_mul_dir(dw, v3(1, 0, 0))), fresh, d->time_scale / fps);
    double tp0 = tl_time_seconds();
    EmitList em = { 0 };
    collect_emitters(s, r, object, &shape, world_to_dom, (float)frame, &em);
    merge_static_colliders(r, &em);
    ec_trim(r);
    r->ms_emit = (tl_time_seconds() - tp0) * 1000.0;
    // the step inputs
    PhysWorld world;
    memset(&world, 0, sizeof world);
    phys_world_build(&world, s, (float)frame, PHYS_WORLD_FIELDS);
    int sub = d->substeps > 0 ? (d->substeps > 32 ? 32 : d->substeps) : 1;
    SmokeStepInput in[32];
    float dt = d->time_scale / fps / (float)sub;
    mat4 i2d = mat4_mul(mat4_translate(v3(lo.x, lo.y, lo.z)), mat4_scale(v3(h, h, h)));
    mat4 to_world = mat4_mul(dw, i2d);
    for (int k = 0; k < sub; k++) {
        memset(&in[k], 0, sizeof in[k]);
        in[k].dt = dt;
        in[k].time = ((float)(frame - d->frame_start) + (float)k / (float)sub) / fps * d->time_scale;
        in[k].gravity = s->use_gravity ? mat4_mul_dir(world_to_dom, s->gravity) : v3(0, 0, 0);
        in[k].wind = mat4_mul_dir(world_to_dom, d->wind);
        in[k].target_weight = r->target_object >= 0 ? smoke_target_weight(d, (float)frame) : 0.0f; // S29
        in[k].hold = smoke_hold_step(d, (float)frame, sub);
        in[k].emitters = em.em;
        in[k].emitter_count = em.count;
        in[k].world = world.fields > 0 ? &world : NULL;
        in[k].to_world = to_world;
        in[k].world_dir_to_domain = world_to_dom;
        in[k].world_dir_to_domain.m[12] = in[k].world_dir_to_domain.m[13] = in[k].world_dir_to_domain.m[14] = 0.0f;
        in[k].domain_dir_to_world = dw;
        in[k].domain_dir_to_world.m[12] = in[k].domain_dir_to_world.m[13] = in[k].domain_dir_to_world.m[14] = 0.0f;
    }
    size_t budget = (size_t)(d->cache_budget_mb > 0 ? d->cache_budget_mb : 1) << 20;
    double t0 = tl_time_seconds();
    bool ok = true;
    if (r->gpu) {
        if (!collect_gpu(r, d)) ok = false;
        double tp1 = tl_time_seconds();
        int cur_lo[3], cur_n[3], lo3[3], n3[3];
        smoke_gpu_grid_box(r->g, cur_lo, cur_n);
        needed_box(r, d, fresh ? NULL : last_packed(r), NULL, &em, lo3, n3);
        stable_box(cur_lo, cur_n, !fresh, lo3, n3, r->vres);
        ok = ok && smoke_gpu_frame(smoke_gpu_default(), r->g, d, in, sub, lo3, n3, fresh, world.fields > 0 ? world.data : NULL,
                                   world.fields > 0 ? world.count : 0);
        if (ok) r->pending_frame = frame;
        static int prof = -1;
        if (prof < 0) prof = getenv("TLENDER_SMOKE_PROFILE") != NULL;
        if (prof)
            fprintf(stderr, "[smoke cpu] frame %d: emitters + fields %.2f ms, collect %.2f ms, record + submit %.2f ms\n", frame,
                    (t0 - tp0) * 1000.0, (tp1 - t0) * 1000.0, (tl_time_seconds() - tp1) * 1000.0);
    } else {
        int lo3[3], n3[3];
        needed_box(r, d, NULL, &r->cpu, &em, lo3, n3);
        stable_box(r->cpu.box_lo, r->cpu.n, true, lo3, n3, r->vres);
        smoke_grid_resize(&r->cpu, lo3, n3);
        for (int k = 0; k < sub; k++) smoke_grid_step(&r->cpu, d, &in[k]);
        SmokePacked p;
        if (smoke_grid_pack(&r->cpu, 0.0f, &p)) {
            r->voxels = p.count * 512;
            cache_put(r, frame, &p, budget);
        }
        r->ms = (tl_time_seconds() - t0) * 1000.0;
    }
    if (!r->gpu) r->serial++;
    r->last = frame;
    phys_world_free(&world);
    emit_list_free(&em);
    return ok;
}

static void reset_live(SmokeRt* r, int frame_start) {
    live_free(r);
    r->last = frame_start - 1;
}

// Marks the cached frames outdated after a settings change (they stay visible until simulated again).
static void outdate(SmokeRt* r) {
    for (int i = 0; i < r->count; i++)
        if (!r->frames[i].on_disk) r->frames[i].outdated = true;
    r->grids_valid = false;
    r->serial++;
}

static bool frame_cached(const SmokeRt* r, int frame) {
    int i = frame_index(r, frame);
    return i >= 0 && !r->frames[i].outdated;
}

// The frame the domain shows at the scene's frame (the range clamps), NO_FRAME before the start.
static int target_frame(const SmokeDomain* d, int scene_frame) {
    if (scene_frame < d->frame_start) return NO_FRAME;
    int end = d->frame_end >= d->frame_start ? d->frame_end : d->frame_start;
    return scene_frame > end ? end : scene_frame;
}

static int catch_up_all(Scene* s, int frame);

void smoke_sim_evaluate_domain(Scene* s, int object) {
    const VolumeData* v = domain_data(s, object);
    if (!v) return;
    SmokeRt* r = rt_get(s, v->uid);
    if (!r) return;
    const SmokeDomain* d = &v->smoke;
    if (sim_interactive() && r->key_set) { // being moved: the frame it has (in the domain's space), simulated after
        r->shown = target_frame(d, s->frame_current);
        return;
    }
    uint64_t key = sim_key(s, object);
    if (!r->key_set || key != r->key) {
        if (r->key_set) outdate(r);
        r->key = key;
        r->key_set = true;
        if (!r->baked) reset_live(r, d->frame_start);
    }
    int f = target_frame(d, s->frame_current);
    r->shown = f;
    if (f == NO_FRAME || r->baked) return;
    if (frame_cached(r, f)) return;
    if (r->pending_frame == f) return; // on its way (the GPU)
    if (r->live && r->last == f - 1) {
        step_frame(s, object, r, f);
        return;
    }
    if (f == d->frame_start) { // the first frame: from the empty state
        reset_live(r, d->frame_start);
        step_frame(s, object, r, f);
        return;
    }
    if (g_catching) return; // a catch up is stepping the frames in order
    if (sim_deferred()) return; // the app: sim_background_tick steps the frames up to it (meanwhile the latest shows)
    // a jump without catch_up (tests, renders): the frames in between, with the scene evaluated at each
    int scene_frame = s->frame_current;
    catch_up_all(s, scene_frame);
    s->frame_current = scene_frame;
    g_catching++;
    anim_evaluate_scene(s, (float)scene_frame);
    scene_update_world(s);
    scene_evaluate(s, -1);
    g_catching--;
}

// The first frame each domain must simulate to reach `frame` (INT_MAX: none).
static int resume_frame(Scene* s, int object, int frame) {
    const VolumeData* v = domain_data(s, object);
    SmokeRt* r = rt_get(s, v->uid);
    if (!r || r->baked) return 0x7fffffff;
    const SmokeDomain* d = &v->smoke;
    int f = target_frame(d, frame);
    if (f == NO_FRAME || frame_cached(r, f) || r->pending_frame == f) return 0x7fffffff; // cached, or on its way (the GPU)
    uint64_t key = sim_key(s, object);
    bool valid = r->key_set && key == r->key && r->live && r->last < f && r->last >= d->frame_start - 1;
    return valid ? r->last + 1 : d->frame_start;
}

static int catch_up_all(Scene* s, int frame) {
    if (g_catching) return 0;
    int from = 0x7fffffff;
    for (int i = 0; i < s->object_count; i++)
        if (domain_data(s, i)) {
            int r = resume_frame(s, i, frame);
            if (r < from) from = r;
        }
    if (from >= frame) return 0;
    int count = 0;
    g_catching++;
    int task = 0;
    for (int k = from; k < frame; k++, count++) {
        s->frame_current = k;
        anim_evaluate_scene(s, (float)k);
        scene_update_world(s);
        scene_evaluate(s, -1);
        if (task) task_set_progress(task, (float)(k - from) / (float)(frame - from));
    }
    g_catching--;
    s->frame_current = frame;
    return count;
}

// --- The SimType ----------------------------------------------------------------------------------------------------------

static int domain_object(const Scene* s, int i) {
    int k = 0;
    for (int o = 0; o < s->object_count; o++)
        if (domain_data(s, o)) {
            if (k == i) return o;
            k++;
        }
    return -1;
}

static int sim_count(const Scene* s) {
    int n = 0;
    for (int o = 0; o < s->object_count; o++) n += domain_data(s, o) ? 1 : 0;
    return n;
}

static void sim_instance(const Scene* s, int i, char* name, int cap, int* object) {
    int o = domain_object(s, i);
    *object = o;
    snprintf(name, (size_t)cap, "%s", o >= 0 ? s->objects[o].name : "");
}

static void sim_evaluate(Scene* s) {
    volume_runtime_gc(s);
    for (int o = 0; o < s->object_count; o++)
        if (domain_data(s, o)) smoke_sim_evaluate_domain(s, o);
    // runtimes of domains that left the scene
    for (int i = g_rt_count - 1; i >= 0; i--) {
        if (g_rt[i]->scene != s) continue;
        bool alive = false;
        for (int k = 0; k < s->volume_cap && !alive; k++) alive = s->volumes[k].used && s->volumes[k].uid == g_rt[i]->uid;
        if (!alive) {
            rt_free(g_rt[i]);
            g_rt[i] = g_rt[--g_rt_count];
        }
    }
}

static int smoke_sim_reg_catch_up(Scene* s, int frame) { return catch_up_all(s, frame); }

// The first frame a domain must step to show `frame` (sim_background_tick), INT_MAX when none
static int smoke_sim_reg_pending(Scene* s, int frame) {
    int from = 0x7fffffff;
    for (int i = 0; i < s->object_count; i++)
        if (domain_data(s, i)) {
            int f = resume_frame(s, i, frame);
            if (f < from) from = f;
        }
    return from == 0x7fffffff ? INT_MAX : from;
}

void smoke_sim_reset(Scene* s, int object) {
    const VolumeData* v = domain_data(s, object);
    SmokeRt* r = v ? rt_find(s, v->uid) : NULL;
    if (!r) return;
    reset_live(r, v->smoke.frame_start);
    frames_clear(r, true);
    r->serial++;
}

static void sim_reset(Scene* s, int i) {
    for (int k = 0; k < sim_count(s); k++)
        if (i < 0 || i == k) smoke_sim_reset(s, domain_object(s, k));
}

void smoke_sim_bake_dir(const Scene* s, int object, char* out, int cap) {
    const VolumeData* v = domain_data(s, object);
    const char* name = s->objects[object].name;
    if (v && v->smoke.bake_dir[0]) {
        snprintf(out, (size_t)cap, "%s", v->smoke.bake_dir);
        return;
    }
    if (g_file_path[0]) {
        char base[1100];
        snprintf(base, sizeof base, "%s", g_file_path);
        char* dot = strrchr(base, '.');
        if (dot) *dot = 0;
        snprintf(out, (size_t)cap, "%s_smoke/%s", base, name);
    } else {
        const char* tmp = getenv("TEMP");
        snprintf(out, (size_t)cap, "%s/tlender_smoke/%s_%08x", tmp ? tmp : ".", name, v ? v->uid : 0u);
    }
}

static void bake_file(const SmokeRt* r, const char* name, int frame, char* out, int cap) {
    snprintf(out, (size_t)cap, "%s/%s_%04d.vdb", r->bake_dir, name, frame);
}

static bool make_dirs(const char* path) {
    char p[400];
    snprintf(p, sizeof p, "%s", path);
    for (char* c = p + 1; *c; c++)
        if (*c == '/' || *c == '\\') {
            char k = *c;
            *c = 0;
            io_make_dir(p);
            *c = k;
        }
    io_make_dir(p);
    return true;
}

// One frame of a bake written on a BakeWriter thread: its own copy of the packed data.
typedef struct SmokeWriteJob {
    SmokePacked p;
    mat4 i2w;
    VdbWriteOptions opt;
    char path[600];
} SmokeWriteJob;

static bool smoke_write_job(void* arg, char* err, int cap) {
    double t0 = tl_time_seconds();
    SmokeWriteJob* j = arg;
    VolumeGridSet set;
    bool ok = smoke_packed_to_volume(&j->p, j->i2w, &set);
    if (!ok) snprintf(err, (size_t)cap, "%s", "Sem memória");
    else {
        double t1 = tl_time_seconds();
        ok = vdb_write(j->path, &set, &j->opt, err, cap);
        if (getenv("TLENDER_BAKE_PROFILE"))
            fprintf(stderr, "[bake write] %d bricks: volume %.1f ms, vdb %.1f ms\n", j->p.count, (t1 - t0) * 1000.0, (tl_time_seconds() - t1) * 1000.0);
        volume_set_free(&set);
    }
    smoke_packed_free(&j->p);
    free(j);
    return ok;
}

// Queues frame `f` (in the cache) to be written; the cache keeps the frame as on disk.
static bool bake_queue_frame(Scene* s, int object, SmokeRt* r, const SmokeDomain* d, int f, mat4 i2w, BakeWriter* bw) {
    int idx = frame_index(r, f);
    if (idx < 0) return true;
    SmokeWriteJob* j = calloc(1, sizeof *j);
    if (!j || !smoke_packed_copy(&j->p, &r->frames[idx].packed)) {
        free(j);
        return false;
    }
    j->i2w = i2w;
    j->opt = (VdbWriteOptions){ d->bake_half, true };
    bake_file(r, s->objects[object].name, f, j->path, sizeof j->path);
    bool ok = bake_writer_submit(bw, smoke_write_job, j);
    r->frames[idx].on_disk = true;
    enforce_budget(r, (size_t)(d->cache_budget_mb > 0 ? d->cache_budget_mb : 1) << 20, f);
    return ok;
}

// The bake: frame f is stepped (the GPU works on it) while frame f - 1, collected at the start of f's step, is queued to
// the writer threads (conversion, zip, disk), so the GPU, the scene's evaluation and the disk overlap.
bool smoke_sim_bake(Scene* s, int object, int task_id, char* err, int cap) {
    VolumeData* v = object_volume(s, &s->objects[object]);
    if (!v || v->source != VOL_SOURCE_SIM) return false;
    SmokeRt* r = rt_get(s, v->uid);
    if (!r) return false;
    const SmokeDomain* d = &v->smoke;
    smoke_sim_free_bake(s, object);
    smoke_sim_bake_dir(s, object, r->bake_dir, sizeof r->bake_dir);
    make_dirs(r->bake_dir);
    int scene_frame = s->frame_current;
    int end = d->frame_end >= d->frame_start ? d->frame_end : d->frame_start;
    reset_live(r, d->frame_start);
    frames_clear(r, false);
    bool ok = true;
    BakeWriter* bw = sim_fast() ? bake_writer_start(0, 0) : NULL;
    int wf = NO_FRAME; // stepped, not written yet
    mat4 wf_i2w = mat4_identity();
    g_catching++; // the evaluations below step one frame each
    for (int f = d->frame_start; f <= end && ok; f++) {
        if (task_id && task_cancel_requested(task_id)) {
            snprintf(err, (size_t)cap, "%s", "Cancelado");
            ok = false;
            break;
        }
        s->frame_current = f;
        anim_evaluate_scene(s, (float)f);
        scene_update_world(s);
        scene_evaluate(s, -1);
        if (r->last != f) ok = step_frame(s, object, r, f) && ok;
        if (!r->gpu) collect_gpu(r, d);
        if (wf != NO_FRAME && !bake_queue_frame(s, object, r, d, wf, wf_i2w, bw)) {
            snprintf(err, (size_t)cap, "%s", "Sem memória");
            ok = false;
        }
        wf = f;
        wf_i2w = smoke_index_to_world(s, object);
        if (task_id) task_set_progress(task_id, (float)(f - d->frame_start + 1) / (float)(end - d->frame_start + 1));
        task_step((float)(f - d->frame_start + 1) / (float)(end - d->frame_start + 1)); // the pump redraws (a blocking bake)
    }
    collect_gpu(r, d);
    if (ok && wf != NO_FRAME && !bake_queue_frame(s, object, r, d, wf, wf_i2w, bw)) {
        snprintf(err, (size_t)cap, "%s", "Sem memória");
        ok = false;
    }
    char werr[256] = "";
    if (!bake_writer_finish(bw, werr, sizeof werr) && ok) {
        snprintf(err, (size_t)cap, "%s", werr);
        ok = false;
    }
    g_catching--;
    if (ok) {
        r->baked = true;
        r->bake_start = d->frame_start;
        r->bake_end = end;
        // the memory copies can go: the files have them
        enforce_budget(r, (size_t)(d->cache_budget_mb > 0 ? d->cache_budget_mb : 1) << 20, scene_frame);
    }
    s->frame_current = scene_frame;
    anim_evaluate_scene(s, (float)scene_frame);
    scene_update_world(s);
    scene_evaluate(s, -1);
    r->serial++;
    return ok;
}

void smoke_sim_free_bake(Scene* s, int object) {
    const VolumeData* v = domain_data(s, object);
    SmokeRt* r = v ? rt_find(s, v->uid) : NULL;
    if (!r || !r->baked) {
        if (r) r->baked = false;
        return;
    }
    char path[600];
    for (int f = r->bake_start; f <= r->bake_end; f++) {
        bake_file(r, s->objects[object].name, f, path, sizeof path);
        tl_remove_file(path); // UTF-8 (the default names have accents: remove() left the files)
    }
    r->baked = false;
    for (int i = 0; i < r->count; i++) r->frames[i].on_disk = false;
    frames_clear(r, false);
    reset_live(r, v->smoke.frame_start);
    r->serial++;
}

bool smoke_sim_is_baked(Scene* s, int object) {
    const VolumeData* v = domain_data(s, object);
    SmokeRt* r = v ? rt_find(s, v->uid) : NULL;
    return r && r->baked;
}

static bool sim_bake(Scene* s, int i, int task_id, char* err, int cap) { return smoke_sim_bake(s, domain_object(s, i), task_id, err, cap); }
static void sim_free_bake(Scene* s, int i) { smoke_sim_free_bake(s, domain_object(s, i)); }

static int sim_frame_states(const Scene* s, int i, int start, int count, uint8_t* out) {
    int o = domain_object(s, i);
    const VolumeData* v = o >= 0 ? domain_data(s, o) : NULL;
    SmokeRt* r = v ? rt_find(s, v->uid) : NULL;
    for (int k = 0; k < count; k++) {
        out[k] = SIM_FRAME_NONE;
        if (!r) continue;
        int f = start + k;
        if (r->baked && f >= r->bake_start && f <= r->bake_end) {
            out[k] = SIM_FRAME_BAKED;
            continue;
        }
        int idx = frame_index(r, f);
        if (r->pending_frame == f) out[k] = SIM_FRAME_CACHED; // on the GPU, read back when needed
        else if (idx >= 0) out[k] = r->frames[idx].outdated ? SIM_FRAME_OUTDATED : SIM_FRAME_CACHED;
    }
    return count;
}

bool smoke_sim_sdf_stats(const Scene* s, int object, int* count, double* wall_ms, double* gpu_ms) {
    const VolumeData* v = domain_data(s, object);
    SmokeRt* r = v ? rt_find(s, v->uid) : NULL;
    if (!r) return false;
    if (count) *count = r->sdf_count;
    if (wall_ms) *wall_ms = r->ms_sdf;
    if (gpu_ms) *gpu_ms = r->ms_sdf_gpu;
    return true;
}

void smoke_sim_domain_stats(Scene* s, int object, SimStats* out) {
    memset(out, 0, sizeof *out);
    const VolumeData* v = domain_data(s, object);
    SmokeRt* r = v ? rt_find(s, v->uid) : NULL;
    if (!r) return;
    out->elements = r->voxels;
    out->frames_cached = r->count;
    out->memory = r->bytes + (r->cpu_alloc ? (size_t)r->cpu.n[0] * r->cpu.n[1] * r->cpu.n[2] * 64 : 0) + smoke_gpu_grid_memory(r->g);
    out->ms_step = r->ms;
    out->gpu = r->gpu;
    out->baked = r->baked;
    int lo[3] = { 0, 0, 0 }, n[3] = { 0, 0, 0 };
    if (r->g) smoke_gpu_grid_box(r->g, lo, n);
    else if (r->cpu_alloc) memcpy(n, r->cpu.n, sizeof n);
    snprintf(out->info, sizeof out->info, "%dx%dx%d / %dx%dx%d", n[0], n[1], n[2], r->vres[0], r->vres[1], r->vres[2]);
}

static void sim_stats(const Scene* s, int i, SimStats* out) { smoke_sim_domain_stats((Scene*)s, domain_object(s, i), out); }

static void smoke_sim_reg_scene_freed(Scene* s) {
    for (int i = g_rt_count - 1; i >= 0; i--)
        if (g_rt[i]->scene == s) {
            rt_free(g_rt[i]);
            g_rt[i] = g_rt[--g_rt_count];
        }
    volume_scene_freed(s);
}

void smoke_sim_register(void) {
    SimType t;
    memset(&t, 0, sizeof t);
    t.id = "SMOKE";
    t.name = N_("Fogo e fumaça");
    t.icon = ICON_SIM_SMOKE;
    t.stage = SIM_STAGE_FIELDS;
    t.order = 60;
    t.count = sim_count;
    t.instance = sim_instance;
    t.evaluate = sim_evaluate;
    t.catch_up = smoke_sim_reg_catch_up;
    t.reset = sim_reset;
    t.bake = sim_bake;
    t.free_bake = sim_free_bake;
    t.frame_states = sim_frame_states;
    t.stats = sim_stats;
    t.scene_freed = smoke_sim_reg_scene_freed;
    t.pending = smoke_sim_reg_pending;
    sim_type_register(&t);
}

// --- What the render and the viewport read ------------------------------------------------------------------------------

// The packed data of frame f (from memory, or from the bake on disk). NULL when not simulated.
static bool g_nowait; // smoke_sim_packed_nowait: a pending frame not done is not waited for

static const SmokePacked* frame_packed(Scene* s, int object, SmokeRt* r, int f) {
    if (f == NO_FRAME) return NULL;
    const VolumeData* v = domain_data(s, object);
    if (r->pending_frame == f && (!g_nowait || !r->g || smoke_gpu_frame_done(smoke_gpu_default(), r->g))) collect_gpu(r, &v->smoke);
    int idx = frame_index(r, f);
    if (idx >= 0 && (r->frames[idx].packed.count || !r->frames[idx].on_disk)) return &r->frames[idx].packed;
    if (r->baked && f >= r->bake_start && f <= r->bake_end) {
        char path[600], err[160];
        bake_file(r, s->objects[object].name, f, path, sizeof path);
        VolumeGridSet set;
        if (!vdb_read(path, &set, NULL, 0, err, sizeof err)) return NULL;
        SmokePacked p;
        // the files are in world space: back to the virtual index space of the domain
        mat4 w2i;
        mat4_inverse(smoke_index_to_world(s, object), &w2i);
        bool ok = false;
        const VolumeGrid* dg = volume_set_find(&set, "density");
        if (dg) { // the grids' index space is the virtual grid's (written so): take them as they are
            ok = smoke_packed_from_volume(&set, &p);
        }
        (void)w2i;
        volume_set_free(&set);
        if (!ok) return NULL;
        size_t budget = (size_t)(v->smoke.cache_budget_mb > 0 ? v->smoke.cache_budget_mb : 1) << 20;
        cache_put(r, f, &p, budget);
        idx = frame_index(r, f);
        if (idx >= 0) r->frames[idx].on_disk = true;
        return idx >= 0 ? &r->frames[idx].packed : NULL;
    }
    return NULL;
}

const SmokePacked* smoke_sim_packed(Scene* s, int object, uint64_t* key) {
    const VolumeData* v = domain_data(s, object);
    if (!v) return NULL;
    SmokeRt* r = rt_get(s, v->uid);
    if (!r) return NULL;
    int f = target_frame(&v->smoke, s->frame_current);
    const SmokePacked* p = frame_packed(s, object, r, f);
    if (!p) { // a frame not simulated (yet): the latest one before it, so the view doesn't go blank while it comes
        for (int i = r->count - 1; i >= 0 && !p; i--)
            if (r->frames[i].frame <= f) p = &r->frames[i].packed;
    }
    if (key) {
        *key = ((uint64_t)r->uid << 32) ^ (uint64_t)r->serial * 2654435761u ^ (uint64_t)(uint32_t)f;
        if (smoke_look_active(&v->smoke)) { // S9: the look changes what is shown (with the defaults the key is the old one)
            float look[6] = { v->smoke.look_density, v->smoke.look_contrast, v->smoke.look_flame, v->smoke.look_erosion,
                              v->smoke.look_erosion_scale, v->smoke.look_toon };
            *key ^= hash_bytes(88172645463325252ull, look, sizeof look);
        }
    }
    return p;
}

const SmokePacked* smoke_sim_packed_nowait(Scene* s, int object, uint64_t* key) {
    g_nowait = true;
    const SmokePacked* p = smoke_sim_packed(s, object, key);
    g_nowait = false;
    return p;
}

uint64_t smoke_sim_key(Scene* s, int object) {
    uint64_t k = 0;
    smoke_sim_packed(s, object, &k);
    return k;
}

// S35: the gas velocity as a "velocity" grid (vec3, per second, in the object's space: the kernel's volume motion blur
// reads it, kernel_volume.h), where there is smoke or flame. Only when the live solver state is the frame shown: the
// cache and the bake keep no velocities (a frame read back from them has no grid, and renders without blur).
static void velocity_grid_add(Scene* s, int object, SmokeRt* r, const SmokeDomain* d) {
    int f = target_frame(d, s->frame_current);
    if (!r->live || r->last != f || r->baked) return;
    SmokeGrid tmp;
    memset(&tmp, 0, sizeof tmp);
    const SmokeGrid* g = NULL;
    if (r->gpu) {
        if (!r->g || !smoke_gpu_default() || !smoke_gpu_read_state(smoke_gpu_default(), r->g, &tmp)) {
            smoke_grid_free(&tmp);
            return;
        }
        g = &tmp;
    } else if (r->cpu_alloc) {
        g = &r->cpu;
    }
    if (!g || !g->vel || !g->scal) {
        smoke_grid_free(&tmp);
        return;
    }
    mat4 i2o = smoke_index_to_object(s, object);
    float h = g->h > 0.0f ? g->h : 1.0f;
    VolumeGrid* vg = volume_set_add(&r->grids, "velocity", VG_VEC3, v3_len(mat4_mul_dir(i2o, v3(1, 0, 0))));
    if (vg) {
        vg->grid_class = VG_CLASS_FOG;
        vg->xform = i2o;
        int n0 = g->n[0], n1 = g->n[1], n2 = g->n[2];
        size_t sx = (size_t)n0 + 1, sxy = sx * ((size_t)n1 + 1);
        for (int k = 0; k < n2; k++)
            for (int j = 0; j < n1; j++)
                for (int i = 0; i < n0; i++) {
                    const float* sc = g->scal + ((size_t)i + (size_t)n0 * ((size_t)j + (size_t)n1 * k)) * 4;
                    if (!(sc[0] > 1e-4f || sc[3] > 1e-4f)) continue;
                    size_t a = (size_t)i + j * sx + k * sxy;
                    vec3 vc = v3(0.5f * (g->vel[a * 3] + g->vel[(a + 1) * 3]), 0.5f * (g->vel[a * 3 + 1] + g->vel[(a + sx) * 3 + 1]),
                                 0.5f * (g->vel[a * 3 + 2] + g->vel[(a + sxy) * 3 + 2]));
                    vec3 vo = mat4_mul_dir(i2o, v3_scale(vc, 1.0f / h)); // m/s in the domain's frame -> the object's space
                    float val[3] = { vo.x, vo.y, vo.z };
                    volume_grid_set(vg, g->box_lo[0] + i, g->box_lo[1] + j, g->box_lo[2] + k, val);
                }
    }
    smoke_grid_free(&tmp);
}

const VolumeGridSet* smoke_sim_grids(Scene* s, int object) {
    const VolumeData* v = domain_data(s, object);
    if (!v) return NULL;
    SmokeRt* r = rt_get(s, v->uid);
    if (!r) return NULL;
    uint64_t key;
    const SmokePacked* p = smoke_sim_packed(s, object, &key);
    if (!p) return NULL;
    float look[6] = { v->smoke.look_density, v->smoke.look_contrast, v->smoke.look_flame, v->smoke.look_erosion, v->smoke.look_erosion_scale,
                      v->smoke.look_toon };
    if (r->grids_valid && r->grids_key == key && r->grids_vel == g_want_velocity && memcmp(look, r->grids_look, sizeof look) == 0)
        return &r->grids;
    volume_set_free(&r->grids);
    r->grids_valid = smoke_packed_to_volume(p, smoke_index_to_object(s, object), &r->grids);
    r->grids_key = key;
    r->grids_vel = g_want_velocity;
    memcpy(r->grids_look, look, sizeof look);
    if (r->grids_valid) smoke_look_apply(&v->smoke, &r->grids); // S9: the look after the simulation
    if (r->grids_valid && g_want_velocity) velocity_grid_add(s, object, r, &v->smoke);
    return r->grids_valid ? &r->grids : NULL;
}

bool smoke_sim_display(Scene* s, int object, SmokeDisplay* out) {
    memset(out, 0, sizeof *out);
    const VolumeData* v = domain_data(s, object);
    if (!v) return false;
    SmokeRt* r = rt_get(s, v->uid);
    if (!r) return false;
    out->settings = &v->smoke;
    mat4 dw;
    vec3 size;
    smoke_domain_frame(s, object, (float)s->frame_current, &dw, &size);
    smoke_domain_grid(&v->smoke, size, out->vres, &out->h, &out->lo);
    out->dom_to_object = mat4_scale(v3(2.0f / size.x, 2.0f / size.y, 2.0f / size.z));
    int f = target_frame(&v->smoke, s->frame_current);
    // the live GPU state when it is this frame's
    if (r->gpu && r->g && r->last == f && !r->baked) {
        VkImageView view;
        uint64_t serial;
        if (smoke_gpu_display(r->g, &view, out->box_lo, out->n, &serial)) {
            out->gpu = true;
            out->view = (void*)view;
            out->key = serial ^ ((uint64_t)r->uid << 40);
            return true;
        }
    }
    out->packed = smoke_sim_packed(s, object, &out->key);
    return out->packed != NULL;
}

bool smoke_sim_export_vdb(Scene* s, int object, const char* path, bool half, char* err, int cap) {
    const VolumeData* v = domain_data(s, object);
    if (!v) return false;
    uint64_t key;
    const SmokePacked* p = smoke_sim_packed(s, object, &key);
    if (!p) {
        snprintf(err, (size_t)cap, "%s", "Nada simulado neste quadro");
        return false;
    }
    VolumeGridSet set;
    if (!smoke_packed_to_volume(p, smoke_index_to_world(s, object), &set)) return false;
    VdbWriteOptions opt = { half, true };
    bool ok = vdb_write(path, &set, &opt, err, cap);
    volume_set_free(&set);
    return ok;
}

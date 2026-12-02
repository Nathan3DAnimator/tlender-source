// Merging vertices and meshes (mesh_merge.h). Blender's code it follows: bmo_removedoubles.cc (weld_verts,
// pointmerge, collapse, find_doubles), BLI_kdtree_impl.h (calc_duplicates_fast, the balance), editmesh_tools.cc
// (mesh.merge, mesh.remove_doubles), editmesh_automerge.cc and object_join (ED_mesh_join).
#include "mesh_merge.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"
#include "scene.h"

#define UNSET UINT32_MAX

static double now_ms(void) { return tl_time_seconds() * 1000.0; }

// ---------------------------------------------------------------------------
// Vertex pair -> value hash (edges by vertex pair)
// ---------------------------------------------------------------------------

typedef struct PairMap {
    uint64_t* keys;
    uint32_t* vals;
    uint32_t cap; // power of two
} PairMap;

static bool pm_init(PairMap* pm, uint32_t expected) {
    uint32_t cap = 16;
    while (cap < expected * 2 + 2 && cap < (1u << 31)) cap *= 2;
    pm->cap = cap;
    pm->keys = malloc(sizeof *pm->keys * cap);
    pm->vals = malloc(sizeof *pm->vals * cap);
    if (!pm->keys || !pm->vals) {
        free(pm->keys);
        free(pm->vals);
        memset(pm, 0, sizeof *pm);
        return false;
    }
    memset(pm->keys, 0xff, sizeof *pm->keys * cap);
    return true;
}

static void pm_free(PairMap* pm) {
    free(pm->keys);
    free(pm->vals);
    memset(pm, 0, sizeof *pm);
}

static inline uint64_t pair_key(uint32_t a, uint32_t b) {
    return a < b ? ((uint64_t)a << 32) | b : ((uint64_t)b << 32) | a;
}

static inline uint32_t pm_slot(const PairMap* pm, uint64_t key) {
    uint64_t h = key * 0x9E3779B97F4A7C15ull;
    uint32_t i = (uint32_t)(h >> 32) & (pm->cap - 1);
    while (pm->keys[i] != UINT64_MAX && pm->keys[i] != key) i = (i + 1) & (pm->cap - 1);
    return i;
}

// The value of the pair, or UNSET.
static inline uint32_t pm_get(const PairMap* pm, uint32_t a, uint32_t b) {
    if (!pm->cap) return UNSET;
    uint32_t i = pm_slot(pm, pair_key(a, b));
    return pm->keys[i] == UINT64_MAX ? UNSET : pm->vals[i];
}

// Stores val unless the pair is there; returns the slot.
static inline uint32_t pm_add(PairMap* pm, uint32_t a, uint32_t b, uint32_t val, bool* added) {
    uint64_t key = pair_key(a, b);
    uint32_t i = pm_slot(pm, key);
    *added = pm->keys[i] == UINT64_MAX;
    if (*added) {
        pm->keys[i] = key;
        pm->vals[i] = val;
    }
    return i;
}

// ---------------------------------------------------------------------------
// Union-find
// ---------------------------------------------------------------------------

static uint32_t uf_find(uint32_t* p, uint32_t x) {
    while (p[x] != x) {
        p[x] = p[p[x]];
        x = p[x];
    }
    return x;
}

static void uf_union(uint32_t* p, uint32_t a, uint32_t b) {
    a = uf_find(p, a);
    b = uf_find(p, b);
    if (a == b) return;
    if (a < b) p[b] = a; // the smaller index is the root: deterministic
    else p[a] = b;
}

// ---------------------------------------------------------------------------
// Blender's kd-tree order (BLI_kdtree_nd_(balance)): the quickselect around the median of each axis in turn, in place.
// The top levels are split one by one and the subtrees under them balanced in parallel (the same swaps).
// ---------------------------------------------------------------------------

typedef struct KdNode {
    float co[3];
    uint32_t index;
} KdNode;

static void kd_swap(KdNode* a, KdNode* b) {
    KdNode t = *a;
    *a = *b;
    *b = t;
}

// One level: the median of the axis to nodes[len / 2], smaller ones before, larger after.
static void kd_partition(KdNode* nodes, uint32_t len, uint32_t axis) {
    uint32_t left = 0, right = len - 1, median = len / 2;
    while (right > left) {
        float co = nodes[right].co[axis];
        uint32_t i = left - 1, j = right; // i wraps below 0 as Blender's uint does
        for (;;) {
            while (nodes[++i].co[axis] < co) {
            }
            while (nodes[--j].co[axis] > co && j > left) {
            }
            if (i >= j) break;
            kd_swap(&nodes[i], &nodes[j]);
        }
        kd_swap(&nodes[i], &nodes[right]);
        if (i >= median) right = i - 1;
        if (i <= median) left = i + 1;
    }
}

static void kd_balance(KdNode* nodes, uint32_t len, uint32_t axis) {
    while (len > 1) {
        kd_partition(nodes, len, axis);
        uint32_t median = len / 2;
        axis = (axis + 1) % 3;
        kd_balance(nodes, median, axis);
        nodes += median + 1; // the right half in the loop
        len -= median + 1;
    }
}

typedef struct KdTask {
    KdNode* nodes;
    uint32_t len, axis;
} KdTask;

static void kd_task(void* arg, int i) {
    KdTask* t = &((KdTask*)arg)[i];
    kd_balance(t->nodes, t->len, t->axis);
}

bool merge_blender_order(const vec3* co, const uint32_t* index, uint32_t n, uint32_t* out) {
    KdNode* nodes = malloc(sizeof *nodes * (n ? n : 1));
    if (!nodes) return false;
    for (uint32_t i = 0; i < n; i++) {
        vec3 p = co[index ? index[i] : i];
        nodes[i].co[0] = p.x;
        nodes[i].co[1] = p.y;
        nodes[i].co[2] = p.z;
        nodes[i].index = i;
    }
    KdTask tasks[128];
    int nt = 1;
    tasks[0].nodes = nodes;
    tasks[0].len = n;
    tasks[0].axis = 0;
    for (int level = 0; level < 6 && n > 16384; level++) { // 64 subtrees
        KdTask next[128];
        int nn = 0;
        for (int t = 0; t < nt; t++) {
            if (tasks[t].len <= 1) continue;
            kd_partition(tasks[t].nodes, tasks[t].len, tasks[t].axis);
            uint32_t median = tasks[t].len / 2, axis = (tasks[t].axis + 1) % 3;
            next[nn].nodes = tasks[t].nodes;
            next[nn].len = median;
            next[nn++].axis = axis;
            next[nn].nodes = tasks[t].nodes + median + 1;
            next[nn].len = tasks[t].len - median - 1;
            next[nn++].axis = axis;
        }
        memcpy(tasks, next, sizeof *tasks * (size_t)nn);
        nt = nn;
    }
    tl_parallel_for(nt, kd_task, tasks);
    for (uint32_t i = 0; i < n; i++) out[i] = nodes[i].index;
    free(nodes);
    return true;
}

// ---------------------------------------------------------------------------
// Distance search: a spatial hash with cells twice the radius (a point's ball meets 8 of them), in 256 partitions
// built in parallel, each with its own cell table; the pairs within the radius per chunk of points; then the greedy
// pass (serial: it only reads the pair lists).
// ---------------------------------------------------------------------------

#define FIND_CHUNK 8192
#define FIND_BUCKETS 256
#define FIND_MAX_PAIRS (48u << 20) // past this the greedy pass scans the grid itself (no pair lists)

typedef struct FindEntry {
    uint64_t key;
    uint32_t idx;
} FindEntry;

typedef struct FindCell {
    uint64_t key;
    uint32_t start, count; // count 0: an empty slot
} FindCell;

typedef struct FindPairs { // one chunk's pairs, point by point
    uint32_t* j;
    float* d2;
    uint32_t count, cap;
} FindPairs;

struct MergeFinder {
    float slack;
    bool valid;
    // the points it was built for (a change of any of them rebuilds)
    uint32_t count;
    const vec3* co;
    const uint32_t* index;
    const uint8_t* keep;
    const uint32_t* group;
    const vec3* normal;
    float max_angle_cos;
    bool all_pairs;      // both directions (the Blender order needs them)
    float radius;        // the pairs are within it
    float cell_inv;      // 1 / cell (cells twice the radius), 0: exact positions
    // grid: entries sorted by (key, index) inside each bucket; the cells of bucket b in its own open-addressing table
    // cells[cstart[b] .. cstart[b + 1]) (a power of two each)
    FindEntry* ent;
    uint32_t bstart[FIND_BUCKETS + 1];
    FindCell* cells;
    uint32_t cstart[FIND_BUCKETS + 1];
    uint64_t* pkey;      // each point's key
    // pairs: point i's are chunk c = i / FIND_CHUNK's j/d2 [off[i], end) (end: off[i + 1] in the same chunk, else
    // the chunk's count)
    bool overflow;
    int chunks;
    FindPairs* pairs;
    uint32_t* off;
    // the Blender order for these points
    uint32_t* order;
    bool order_valid;
};

MergeFinder* merge_finder_new(float slack) {
    MergeFinder* f = calloc(1, sizeof *f);
    if (f) f->slack = slack < 1.0f ? 1.0f : slack;
    return f;
}

static void finder_free_pairs(MergeFinder* f) {
    for (int c = 0; f->pairs && c < f->chunks; c++) {
        free(f->pairs[c].j);
        free(f->pairs[c].d2);
    }
    free(f->pairs);
    f->pairs = NULL;
}

static void finder_clear(MergeFinder* f) {
    free(f->ent);
    free(f->cells);
    free(f->pkey);
    free(f->off);
    finder_free_pairs(f);
    f->ent = NULL;
    f->cells = NULL;
    f->pkey = NULL;
    f->off = NULL;
    f->valid = false;
}

void merge_finder_free(MergeFinder* f) {
    if (!f) return;
    finder_clear(f);
    free(f->order);
    free(f);
}

void merge_finder_reset(MergeFinder* f) {
    if (!f) return;
    f->valid = false;
    f->order_valid = false;
}

static inline vec3 pt_co(const MergePoints* p, uint32_t i) { return p->co[p->index ? p->index[i] : i]; }

static inline uint64_t mix64(uint64_t h) {
    h ^= h >> 31;
    h *= 0xBF58476D1CE4E5B9ull;
    h ^= h >> 29;
    h *= 0x94D049BB133111EBull;
    h ^= h >> 32;
    return h;
}

static inline int64_t cell_coord(float x, float inv) {
    double c = floor((double)x * (double)inv);
    if (c > 1e15) c = 1e15;
    if (c < -1e15) c = -1e15;
    return (int64_t)c;
}

static inline uint64_t cell_key(int64_t x, int64_t y, int64_t z) {
    return mix64((uint64_t)x * 0x9E3779B97F4A7C15ull ^ (uint64_t)y * 0xC2B2AE3D27D4EB4Full ^ (uint64_t)z * 0x165667B19E3779F9ull);
}

static inline uint32_t fbits(float x) {
    if (x == 0.0f) x = 0.0f; // -0 and 0 are one position
    uint32_t b;
    memcpy(&b, &x, 4);
    return b;
}

static inline uint64_t exact_key(vec3 p) {
    return mix64(((uint64_t)fbits(p.x) << 32 | fbits(p.y)) ^ mix64((uint64_t)fbits(p.z) + 0x51ED27u));
}

// The keys of the cells a point's ball meets: its own and, per axis, the neighbor on the side of the cell's half it
// is in (8; the own one alone for exact positions).
static inline int find_point_keys(const MergeFinder* f, vec3 q, uint64_t own, uint64_t* keys) {
    if (f->cell_inv <= 0.0f) {
        keys[0] = own;
        return 1;
    }
    double gx = (double)q.x * f->cell_inv, gy = (double)q.y * f->cell_inv, gz = (double)q.z * f->cell_inv;
    int64_t cx = cell_coord(q.x, f->cell_inv), cy = cell_coord(q.y, f->cell_inv), cz = cell_coord(q.z, f->cell_inv);
    int64_t ox = gx - (double)cx < 0.5 ? -1 : 1, oy = gy - (double)cy < 0.5 ? -1 : 1, oz = gz - (double)cz < 0.5 ? -1 : 1;
    int n = 0;
    for (int z = 0; z < 2; z++)
        for (int y = 0; y < 2; y++)
            for (int x = 0; x < 2; x++) keys[n++] = cell_key(cx + x * ox, cy + y * oy, cz + z * oz);
    return n;
}

static inline const FindCell* find_cell(const MergeFinder* f, uint64_t key) {
    uint32_t b = (uint32_t)(key >> 56), base = f->cstart[b], size = f->cstart[b + 1] - base;
    if (!size) return NULL;
    for (uint32_t s = (uint32_t)key & (size - 1);; s = (s + 1) & (size - 1)) {
        const FindCell* c = &f->cells[base + s];
        if (!c->count) return NULL;
        if (c->key == key) return c;
    }
}

static inline bool pair_allowed(const MergePoints* p, uint32_t i, uint32_t j) {
    if (p->keep && p->keep[i] && p->keep[j]) return false; // two targets never merge
    if (p->group && p->group[i] == p->group[j]) return false;
    if (p->normal && v3_dot(p->normal[i], p->normal[j]) < p->max_angle_cos) return false;
    return true;
}

// Runs BODY with j and d2 for every point j within sqrt(r2) of point i that the pair rules allow (all: both
// directions; else only j > i, and j < i for a target-only point i: the only ones the index-order pass needs).
#define FIND_VISIT(f, p, i, r2, all, BODY)                                                                              \
    do {                                                                                                                \
        vec3 qi_ = pt_co(p, i);                                                                                         \
        bool keep_i_ = (p)->keep && (p)->keep[i];                                                                       \
        uint64_t keys_[8];                                                                                              \
        int nk_ = find_point_keys(f, qi_, (f)->pkey[i], keys_);                                                         \
        for (int k_ = 0; k_ < nk_; k_++) {                                                                              \
            const FindCell* c_ = find_cell(f, keys_[k_]);                                                               \
            if (!c_) continue;                                                                                          \
            for (uint32_t s_ = c_->start; s_ < c_->start + c_->count; s_++) {                                           \
                uint32_t j = (f)->ent[s_].idx;                                                                          \
                if (j == (i) || (!(all) && j < (i) && !keep_i_)) continue;                                              \
                vec3 d_ = v3_sub(pt_co(p, j), qi_);                                                                     \
                float d2 = v3_dot(d_, d_);                                                                              \
                if (d2 > (r2) || !pair_allowed(p, i, j)) continue;                                                      \
                BODY;                                                                                                   \
            }                                                                                                           \
        }                                                                                                               \
    } while (0)

typedef struct FindJob {
    MergeFinder* f;
    const MergePoints* p;
    uint32_t* counts;     // per chunk x bucket
    float r2;
    bool oom;
} FindJob;

static void find_keys(void* arg, int c) {
    FindJob* j = arg;
    MergeFinder* f = j->f;
    uint32_t* counts = j->counts + (size_t)c * FIND_BUCKETS;
    uint32_t b = (uint32_t)c * FIND_CHUNK, e = b + FIND_CHUNK < j->p->count ? b + FIND_CHUNK : j->p->count;
    memset(counts, 0, sizeof *counts * FIND_BUCKETS);
    for (uint32_t i = b; i < e; i++) {
        vec3 q = pt_co(j->p, i);
        uint64_t k = f->cell_inv > 0.0f
                         ? cell_key(cell_coord(q.x, f->cell_inv), cell_coord(q.y, f->cell_inv), cell_coord(q.z, f->cell_inv))
                         : exact_key(q);
        f->pkey[i] = k;
        counts[k >> 56]++;
    }
}

static void find_scatter(void* arg, int c) {
    FindJob* j = arg;
    MergeFinder* f = j->f;
    uint32_t* pos = j->counts + (size_t)c * FIND_BUCKETS; // turned into write positions by the caller
    uint32_t b = (uint32_t)c * FIND_CHUNK, e = b + FIND_CHUNK < j->p->count ? b + FIND_CHUNK : j->p->count;
    for (uint32_t i = b; i < e; i++) {
        uint64_t k = f->pkey[i];
        FindEntry* en = &f->ent[pos[k >> 56]++];
        en->key = k;
        en->idx = i;
    }
}

static int entry_cmp(const void* a, const void* b) {
    const FindEntry* x = a;
    const FindEntry* y = b;
    if (x->key != y->key) return x->key < y->key ? -1 : 1;
    return x->idx < y->idx ? -1 : (x->idx > y->idx);
}

// Per bucket: sorted, then its distinct cells counted (into counts[bucket]).
static void find_sort(void* arg, int bucket) {
    FindJob* j = arg;
    MergeFinder* f = j->f;
    uint32_t b = f->bstart[bucket], e = f->bstart[bucket + 1], u = 0;
    if (e - b > 1) qsort(f->ent + b, e - b, sizeof *f->ent, entry_cmp);
    for (uint32_t s = b; s < e; s++) u += s == b || f->ent[s].key != f->ent[s - 1].key;
    uint32_t size = 0;
    if (u) {
        size = 4;
        while (size < u * 2) size *= 2;
    }
    j->counts[bucket] = size;
}

static void find_cells_fill(void* arg, int bucket) {
    FindJob* j = arg;
    MergeFinder* f = j->f;
    uint32_t base = f->cstart[bucket], size = f->cstart[bucket + 1] - base;
    if (!size) return;
    memset(f->cells + base, 0, sizeof *f->cells * size);
    for (uint32_t s = f->bstart[bucket], e = f->bstart[bucket + 1]; s < e;) {
        uint32_t t = s;
        while (t < e && f->ent[t].key == f->ent[s].key) t++;
        uint64_t key = f->ent[s].key;
        uint32_t slot = (uint32_t)key & (size - 1);
        while (f->cells[base + slot].count) slot = (slot + 1) & (size - 1);
        f->cells[base + slot].key = key;
        f->cells[base + slot].start = s;
        f->cells[base + slot].count = t - s;
        s = t;
    }
}

static void find_pairs(void* arg, int c) {
    FindJob* jb = arg;
    MergeFinder* f = jb->f;
    const MergePoints* p = jb->p;
    FindPairs* out = &f->pairs[c];
    float r2 = jb->r2;
    uint32_t b = (uint32_t)c * FIND_CHUNK, e = b + FIND_CHUNK < p->count ? b + FIND_CHUNK : p->count;
    for (uint32_t i = b; i < e; i++) {
        f->off[i] = out->count;
        FIND_VISIT(f, p, i, r2, f->all_pairs, {
            if (out->count == out->cap) {
                uint32_t cap = out->cap ? out->cap * 2 : 1024;
                uint32_t* nj = realloc(out->j, sizeof *nj * cap);
                float* nd = nj ? realloc(out->d2, sizeof *nd * cap) : NULL;
                if (nj) out->j = nj;
                if (!nj || !nd) {
                    jb->oom = true;
                    return;
                }
                out->d2 = nd;
                out->cap = cap;
            }
            out->j[out->count] = j;
            out->d2[out->count++] = d2;
        });
    }
}

// The grid with cells of twice radius, and the pairs within it unless there are too many (overflow).
static bool finder_build(MergeFinder* f, const MergePoints* p, float radius, bool all_pairs) {
    finder_clear(f);
    uint32_t n = p->count;
    f->count = n;
    f->co = p->co;
    f->index = p->index;
    f->keep = p->keep;
    f->group = p->group;
    f->normal = p->normal;
    f->max_angle_cos = p->max_angle_cos;
    f->all_pairs = all_pairs;
    f->radius = radius;
    f->cell_inv = radius > 0.0f ? 0.5f / radius : 0.0f;
    f->overflow = false;
    int chunks = (int)((n + FIND_CHUNK - 1) / FIND_CHUNK);
    f->chunks = chunks;
    f->ent = malloc(sizeof *f->ent * (n ? n : 1));
    f->pkey = malloc(sizeof *f->pkey * (n ? n : 1));
    f->off = malloc(sizeof *f->off * ((size_t)n + 1));
    f->pairs = calloc(chunks ? (size_t)chunks : 1, sizeof *f->pairs);
    uint32_t* counts = malloc(sizeof *counts * FIND_BUCKETS * (size_t)(chunks ? chunks : 1));
    if (!f->ent || !f->pkey || !f->off || !f->pairs || !counts) {
        free(counts);
        finder_clear(f);
        return false;
    }
    FindJob job = { f, p, counts, radius * radius, false };
    tl_parallel_for(chunks, find_keys, &job);
    // bucket-major positions: the points of a bucket stay in index order (chunk by chunk)
    uint32_t pos = 0;
    for (int b = 0; b < FIND_BUCKETS; b++) {
        f->bstart[b] = pos;
        for (int c = 0; c < chunks; c++) {
            uint32_t k = counts[(size_t)c * FIND_BUCKETS + b];
            counts[(size_t)c * FIND_BUCKETS + b] = pos;
            pos += k;
        }
    }
    f->bstart[FIND_BUCKETS] = pos;
    tl_parallel_for(chunks, find_scatter, &job);
    if (chunks == 0) {
        free(counts);
        counts = calloc(FIND_BUCKETS, sizeof *counts);
        job.counts = counts;
        if (!counts) {
            finder_clear(f);
            return false;
        }
    }
    tl_parallel_for(FIND_BUCKETS, find_sort, &job); // sorted, cell table sizes in counts[0 .. 255]
    uint32_t cells = 0;
    for (int b = 0; b < FIND_BUCKETS; b++) {
        f->cstart[b] = cells;
        cells += counts[b];
    }
    f->cstart[FIND_BUCKETS] = cells;
    free(counts);
    f->cells = malloc(sizeof *f->cells * (cells ? cells : 1));
    if (!f->cells) {
        finder_clear(f);
        return false;
    }
    tl_parallel_for(FIND_BUCKETS, find_cells_fill, &job);
    tl_parallel_for(chunks, find_pairs, &job);
    uint64_t total = 0;
    for (int c = 0; c < chunks; c++) total += f->pairs[c].count;
    if (job.oom || total > FIND_MAX_PAIRS) {
        finder_free_pairs(f);
        f->overflow = true;
    }
    f->valid = true;
    return true;
}

static bool finder_matches(const MergeFinder* f, const MergePoints* p) {
    return f->valid && f->count == p->count && f->co == p->co && f->index == p->index && f->keep == p->keep &&
           f->group == p->group && f->normal == p->normal && f->max_angle_cos == p->max_angle_cos;
}

uint32_t merge_finder_solve(MergeFinder* f, const MergePoints* p, float dist, int order, uint32_t* target) {
    uint32_t n = p->count;
    if (dist < 0.0f) dist = 0.0f;
    bool all = order == MERGE_ORDER_BLENDER;
    bool same = finder_matches(f, p);
    if (!same) f->order_valid = false;
    bool rebuild = !same || f->all_pairs != all || (dist > 0.0f) != (f->radius > 0.0f) || dist > f->radius ||
                   (dist > 0.0f && f->radius > dist * f->slack * 4.0f);
    if (rebuild) {
        if (!finder_build(f, p, dist * f->slack, all)) return 0;
        if (f->overflow && f->slack > 1.0f && dist > 0.0f) finder_build(f, p, dist, all); // tighter
        if (!f->valid) return 0;
    }
    const uint32_t* ord = NULL;
    if (all) {
        if (!f->order_valid) {
            free(f->order);
            f->order = malloc(sizeof *f->order * (n ? n : 1));
            if (!f->order || !merge_blender_order(p->co, p->index, n, f->order)) return 0;
            f->order_valid = true;
        }
        ord = f->order;
    }
    for (uint32_t i = 0; i < n; i++) target[i] = p->keep && p->keep[i] ? i : UNSET;
    float d2max = dist * dist;
    uint32_t merged = 0;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t i = ord ? ord[k] : k;
        if (target[i] != UNSET && target[i] != i) continue; // taken by an earlier point
        bool any = false;
        if (!f->overflow) {
            uint32_t c = i / FIND_CHUNK;
            const FindPairs* pp = &f->pairs[c];
            uint32_t end = i + 1 < n && (i + 1) / FIND_CHUNK == c ? f->off[i + 1] : pp->count;
            for (uint32_t s = f->off[i]; s < end; s++) {
                uint32_t j = pp->j[s];
                if (pp->d2[s] <= d2max && target[j] == UNSET) {
                    target[j] = i;
                    any = true;
                    merged++;
                }
            }
        } else { // too many pairs to keep: scan the grid (its cells hold the radius)
            FIND_VISIT(f, p, i, d2max, all, {
                if (target[j] == UNSET) {
                    target[j] = i;
                    any = true;
                    merged++;
                }
            });
        }
        if (any) target[i] = i;
    }
    for (uint32_t i = 0; i < n; i++)
        if (target[i] == UNSET) target[i] = i;
    return merged;
}

// ---------------------------------------------------------------------------
// Weld (Blender's weld_verts)
// ---------------------------------------------------------------------------

#define WELD_CHUNK 2048

// A face as a vertex cycle, the same in either winding and from any corner (Blender's BM_face_exists).
static uint64_t cycle_hash(const uint32_t* v, uint32_t n) {
    uint32_t k = 0;
    for (uint32_t i = 1; i < n; i++)
        if (v[i] < v[k]) k = i;
    bool fwd = v[(k + 1) % n] <= v[(k + n - 1) % n];
    uint64_t h = 0x84222325CBF29CE4ull ^ n;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t x = v[fwd ? (k + i) % n : (k + n - i) % n];
        h = mix64(h ^ x) + 0x9E3779B97F4A7C15ull;
    }
    return h;
}

// The polygons a chunk of touched faces becomes: corners as (original loop, mapped vertex).
typedef struct WeldChunk {
    uint32_t* loop;      // original loop of each corner
    uint32_t* vert;      // its mapped vertex
    uint32_t corner_count, corner_cap;
    uint32_t* poly_first; // first corner of each polygon
    uint32_t* poly_len;
    uint64_t* poly_hash;  // its cycle (cycle_hash)
    uint32_t poly_count, poly_cap;
    uint32_t* drop;       // vertex pairs of the edges of the polygons that die (their edges may stay loose)
    uint32_t drop_count, drop_cap;
    uint32_t* face_poly; // per face of the chunk: its first polygon (face_poly[k + 1]: the end)
    uint32_t* work;      // the face's loops
    uint32_t work_cap;
    uint32_t splits;
    bool oom;
} WeldChunk;

typedef struct WeldJob {
    const Mesh* m;
    const uint32_t* tgt;
    const uint8_t* is_target;
    uint8_t* touched;    // per face: a corner merged
    uint8_t* seed;       // per face: untouched, with a target vertex (a face a welded one may become a copy of)
    uint64_t* seed_hash; // and its cycle
    WeldChunk* chunks;
} WeldJob;

static bool grow_u32(uint32_t** p, uint32_t* cap, uint32_t need) {
    if (need <= *cap) return true;
    uint32_t c = *cap ? *cap : 64;
    while (c < need) c *= 2;
    uint32_t* q = realloc(*p, sizeof *q * c);
    if (!q) return false;
    *p = q;
    *cap = c;
    return true;
}

// Two arrays that grow together (cap shared).
static bool grow_u32x2(uint32_t** a, uint32_t** b, uint32_t* cap, uint32_t need) {
    if (need <= *cap) return true;
    uint32_t c = *cap ? *cap : 64;
    while (c < need) c *= 2;
    uint32_t* qa = realloc(*a, sizeof *qa * c);
    if (!qa) return false;
    *a = qa;
    uint32_t* qb = realloc(*b, sizeof *qb * c);
    if (!qb) return false;
    *b = qb;
    *cap = c;
    return true;
}

static void weld_mark(void* arg, int c) {
    WeldJob* j = arg;
    const Mesh* m = j->m;
    uint32_t b = (uint32_t)c * WELD_CHUNK, e = b + WELD_CHUNK < m->face_count ? b + WELD_CHUNK : m->face_count;
    for (uint32_t f = b; f < e; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        bool touched = false, target = false;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t v = m->loops[s + i];
            touched = touched || j->tgt[v] != v;
            target = target || j->is_target[v];
        }
        j->touched[f] = touched;
        j->seed[f] = !touched && target;
        if (j->seed[f]) j->seed_hash[f] = cycle_hash(m->loops + s, n);
    }
}

// The edges of a polygon that dies: Blender keeps them (as loose edges where no other face has them).
static void weld_drop(WeldChunk* ch, const Mesh* m, const uint32_t* tgt, const uint32_t* L, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        uint32_t a = tgt[m->loops[L[i]]], b = tgt[m->loops[L[(i + 1) % n]]];
        if (a == b) continue;
        if (!grow_u32(&ch->drop, &ch->drop_cap, ch->drop_count + 2)) {
            ch->oom = true;
            return;
        }
        ch->drop[ch->drop_count++] = a;
        ch->drop[ch->drop_count++] = b;
    }
}

// A polygon (corners = original loops) as Blender welds it. Split step (remdoubles_splitface): a merged corner whose
// target is another, non-neighbor corner of the polygon splits it between the two (both halves keep both corners),
// recursively. Then (remdoubles_createface) each run of corners mapping to one vertex becomes the last corner of the
// run, and the polygon stays unless it has fewer than 3 corners or a vertex twice.
static void weld_poly(WeldChunk* ch, const Mesh* m, const uint32_t* tgt, const uint32_t* L, uint32_t n, int depth) {
    if (depth < 64) {
        for (uint32_t k = 0; k < n; k++) {
            uint32_t v = m->loops[L[k]], t = tgt[v];
            if (t == v) continue;
            uint32_t k2 = UNSET;
            for (uint32_t q = 0; q < n && k2 == UNSET; q++)
                if (m->loops[L[q]] == t) k2 = q;
            if (k2 == UNSET || k2 == (k + 1) % n || k2 == (k + n - 1) % n) continue;
            uint32_t n1 = (k2 + n - k) % n + 1, n2 = (k + n - k2) % n + 1; // k..k2 and k2..k, inclusive
            uint32_t* buf = malloc(sizeof *buf * (n1 + n2));
            if (!buf) {
                ch->oom = true;
                return;
            }
            for (uint32_t i = 0; i < n1; i++) buf[i] = L[(k + i) % n];
            for (uint32_t i = 0; i < n2; i++) buf[n1 + i] = L[(k2 + i) % n];
            ch->splits++;
            weld_poly(ch, m, tgt, buf, n1, depth + 1);
            weld_poly(ch, m, tgt, buf + n1, n2, depth + 1);
            free(buf);
            return;
        }
    }
    uint32_t first = ch->corner_count, out = 0;
    if (!grow_u32x2(&ch->loop, &ch->vert, &ch->corner_cap, first + n)) {
        ch->oom = true;
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t mi = tgt[m->loops[L[i]]], mn = tgt[m->loops[L[(i + 1) % n]]];
        if (mi == mn) continue; // the edge collapses: the next corner of the run stands for this one
        ch->loop[first + out] = L[i];
        ch->vert[first + out] = mi;
        out++;
    }
    bool twice = false; // a vertex twice: Blender can't make the face (it dies)
    for (uint32_t a = 1; a < out && !twice; a++)
        for (uint32_t b = 0; b < a && !twice; b++) twice = ch->vert[first + a] == ch->vert[first + b];
    if (out < 3 || twice) {
        weld_drop(ch, m, tgt, L, n);
        return;
    }
    uint32_t cap = ch->poly_cap;
    if (!grow_u32x2(&ch->poly_first, &ch->poly_len, &ch->poly_cap, ch->poly_count + 1)) {
        ch->oom = true;
        return;
    }
    if (ch->poly_cap != cap) {
        uint64_t* h = realloc(ch->poly_hash, sizeof *h * ch->poly_cap);
        if (!h) {
            ch->oom = true;
            return;
        }
        ch->poly_hash = h;
    }
    ch->poly_first[ch->poly_count] = first;
    ch->poly_len[ch->poly_count] = out;
    ch->poly_hash[ch->poly_count] = cycle_hash(ch->vert + first, out);
    ch->poly_count++;
    ch->corner_count = first + out;
}

static void weld_faces(void* arg, int c) {
    WeldJob* j = arg;
    const Mesh* m = j->m;
    WeldChunk* ch = &j->chunks[c];
    uint32_t b = (uint32_t)c * WELD_CHUNK, e = b + WELD_CHUNK < m->face_count ? b + WELD_CHUNK : m->face_count;
    ch->face_poly = malloc(sizeof *ch->face_poly * (e - b + 1));
    if (!ch->face_poly) {
        ch->oom = true;
        return;
    }
    for (uint32_t f = b; f < e; f++) {
        ch->face_poly[f - b] = ch->poly_count;
        if (!j->touched[f]) continue;
        uint32_t s = m->face_start[f], n = m->face_size[f];
        if (!grow_u32(&ch->work, &ch->work_cap, n)) {
            ch->oom = true;
            return;
        }
        for (uint32_t i = 0; i < n; i++) ch->work[i] = s + i;
        weld_poly(ch, m, j->tgt, ch->work, n, 0);
        if (ch->oom) return;
    }
    ch->face_poly[e - b] = ch->poly_count;
}

static void weld_chunk_free(WeldChunk* ch) {
    free(ch->loop);
    free(ch->vert);
    free(ch->poly_first);
    free(ch->poly_len);
    free(ch->poly_hash);
    free(ch->drop);
    free(ch->face_poly);
    free(ch->work);
}

static bool cycle_equal(const uint32_t* a, const uint32_t* b, uint32_t n) {
    uint32_t k = UNSET;
    for (uint32_t i = 0; i < n && k == UNSET; i++)
        if (b[i] == a[0]) k = i;
    if (k == UNSET) return false;
    bool fwd = true, bwd = true;
    for (uint32_t i = 1; i < n && (fwd || bwd); i++) {
        fwd = fwd && a[i] == b[(k + i) % n];
        bwd = bwd && a[i] == b[(k + n - i) % n];
    }
    return fwd || bwd;
}

typedef struct CycleSet {
    uint64_t* hash;
    uint32_t* ref;       // into v/n, UNSET: empty slot
    uint32_t cap;
    const uint32_t** v;
    uint32_t* n;
    uint32_t count, max;
} CycleSet;

static bool cs_init(CycleSet* cs, uint32_t max) {
    memset(cs, 0, sizeof *cs);
    uint32_t cap = 64;
    while (cap < max * 2 + 2 && cap < (1u << 31)) cap *= 2;
    cs->cap = cap;
    cs->max = max;
    cs->hash = malloc(sizeof *cs->hash * cap);
    cs->ref = malloc(sizeof *cs->ref * cap);
    cs->v = malloc(sizeof *cs->v * (max ? max : 1));
    cs->n = malloc(sizeof *cs->n * (max ? max : 1));
    if (!cs->hash || !cs->ref || !cs->v || !cs->n) return false;
    memset(cs->ref, 0xff, sizeof *cs->ref * cap);
    return true;
}

static void cs_free(CycleSet* cs) {
    free(cs->hash);
    free(cs->ref);
    free((void*)cs->v);
    free(cs->n);
    memset(cs, 0, sizeof *cs);
}

// Adds the cycle unless an equal one is in: false when it was (the caller drops the face).
static bool cs_add(CycleSet* cs, const uint32_t* v, uint32_t n, uint64_t h) {
    uint32_t i = (uint32_t)(h >> 32) & (cs->cap - 1);
    while (cs->ref[i] != UNSET) {
        uint32_t r = cs->ref[i];
        if (cs->hash[i] == h && cs->n[r] == n && cycle_equal(v, cs->v[r], n)) return false;
        i = (i + 1) & (cs->cap - 1);
    }
    if (cs->count == cs->max) return true;
    cs->v[cs->count] = v;
    cs->n[cs->count] = n;
    cs->hash[i] = h;
    cs->ref[i] = cs->count++;
    return true;
}

// Closest point of triangle abc to p (Ericson's), as barycentric weights.
static void tri_closest_bary(vec3 p, vec3 a, vec3 b, vec3 c, float* wa, float* wb, float* wc) {
    vec3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_sub(p, a);
    float d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    *wa = 1.0f;
    *wb = *wc = 0.0f;
    if (d1 <= 0.0f && d2 <= 0.0f) return;
    vec3 bp = v3_sub(p, b);
    float d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) {
        *wa = 0.0f;
        *wb = 1.0f;
        return;
    }
    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        float v = d1 / (d1 - d3);
        *wa = 1.0f - v;
        *wb = v;
        return;
    }
    vec3 cp = v3_sub(p, c);
    float d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) {
        *wa = 0.0f;
        *wc = 1.0f;
        return;
    }
    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        float w = d2 / (d2 - d6);
        *wa = 1.0f - w;
        *wc = w;
        return;
    }
    float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f) {
        float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        *wa = 0.0f;
        *wb = 1.0f - w;
        *wc = w;
        return;
    }
    float den = va + vb + vc;
    if (fabsf(den) < 1e-30f) return;
    float v = vb / den, w = vc / den;
    *wa = 1.0f - v - w;
    *wb = v;
    *wc = w;
}

// Vertex -> corners in CSR (vs: vert_count + 1 entries). False without memory.
static bool vert_loops(const Mesh* m, uint32_t** vs_out, uint32_t** vl_out) {
    uint32_t nv = m->vert_count, nl = m->loop_count;
    uint32_t* vs = calloc((size_t)nv + 1, sizeof *vs);
    uint32_t* vl = malloc(sizeof *vl * (nl ? nl : 1));
    uint32_t* w = malloc(sizeof *w * (nv ? nv : 1));
    if (!vs || !vl || !w) {
        free(vs);
        free(vl);
        free(w);
        return false;
    }
    for (uint32_t l = 0; l < nl; l++) vs[m->loops[l] + 1]++;
    for (uint32_t v = 0; v < nv; v++) vs[v + 1] += vs[v];
    memcpy(w, vs, sizeof *w * nv);
    for (uint32_t l = 0; l < nl; l++) vl[w[m->loops[l]]++] = l;
    free(w);
    *vs_out = vs;
    *vl_out = vl;
    return true;
}

// MERGE_UV_CORRECT: the UV of each corner of a moved vertex, read at its new position on the UV map of the faces
// around the vertex that share the corner's UV (its UV island there): the closest point of their triangles.
static void weld_correct_uvs(const Mesh* m, const uint32_t* tgt, const vec3* fin, float (*out)[2]) {
    uint32_t *vs = NULL, *vl = NULL;
    uint32_t* lf = mesh_loop_faces(m);
    if (!lf || !vert_loops(m, &vs, &vl)) {
        free(lf);
        return;
    }
    for (uint32_t l = 0; l < m->loop_count; l++) {
        uint32_t v = m->loops[l];
        vec3 p = fin[tgt[v]], d = v3_sub(p, m->co[v]);
        if (v3_dot(d, d) == 0.0f) continue;
        float best = 1e30f, bu = m->uv[l][0], bv = m->uv[l][1];
        for (uint32_t s = vs[v]; s < vs[v + 1]; s++) {
            uint32_t lc = vl[s];
            if (fabsf(m->uv[lc][0] - m->uv[l][0]) > 1e-5f || fabsf(m->uv[lc][1] - m->uv[l][1]) > 1e-5f) continue;
            uint32_t f = lf[lc], fs = m->face_start[f], fn = m->face_size[f];
            for (uint32_t i = 1; i + 1 < fn; i++) {
                uint32_t la = fs, lb = fs + i, lc2 = fs + i + 1;
                vec3 a = m->co[m->loops[la]], b = m->co[m->loops[lb]], c = m->co[m->loops[lc2]];
                float wa, wb, wc;
                tri_closest_bary(p, a, b, c, &wa, &wb, &wc);
                vec3 q = v3_add(v3_add(v3_scale(a, wa), v3_scale(b, wb)), v3_scale(c, wc)), e = v3_sub(q, p);
                float d2 = v3_dot(e, e);
                if (d2 < best) {
                    best = d2;
                    bu = m->uv[la][0] * wa + m->uv[lb][0] * wb + m->uv[lc2][0] * wc;
                    bv = m->uv[la][1] * wa + m->uv[lb][1] * wb + m->uv[lc2][1] * wc;
                }
            }
        }
        out[l][0] = bu;
        out[l][1] = bv;
    }
    free(vs);
    free(vl);
    free(lf);
}

typedef struct FlagEdges {
    uint32_t (*e)[2];
    uint8_t* f;
    uint32_t count, cap;
} FlagEdges;

static bool fe_push(FlagEdges* fe, uint32_t a, uint32_t b, uint8_t flag) {
    if (fe->count == fe->cap) {
        uint32_t c = fe->cap ? fe->cap * 2 : 64;
        void* ne = realloc(fe->e, sizeof *fe->e * c);
        if (!ne) return false;
        fe->e = ne;
        uint8_t* nf = realloc(fe->f, c);
        if (!nf) return false;
        fe->f = nf;
        fe->cap = c;
    }
    fe->e[fe->count][0] = a;
    fe->e[fe->count][1] = b;
    fe->f[fe->count++] = flag;
    return true;
}

// The new face arrays, chunk by chunk in parallel: each chunk's faces and corners start where the counts of the chunks
// before it end (face order kept).
typedef struct WeldOut {
    const Mesh* m;
    const WeldChunk* ch;
    const uint8_t* touched;
    const uint8_t* poly_keep;
    const uint32_t* renum;
    const float (*uv)[2];  // the UVs to copy (corrected or the mesh's), NULL
    uint32_t* face_base;   // per chunk: first new face, first corner, first polygon of poly_keep
    uint32_t* loop_base;
    uint32_t* poly_base;
    uint32_t *start, *size, *loops, *src;
    uint16_t *mat, *pick;
    uint8_t *fflag, *lflag;
    float (*nuv)[2];
} WeldOut;

static void weld_out_count(void* arg, int c) {
    WeldOut* o = arg;
    const Mesh* m = o->m;
    const WeldChunk* k = &o->ch[c];
    uint32_t b = (uint32_t)c * WELD_CHUNK, e = b + WELD_CHUNK < m->face_count ? b + WELD_CHUNK : m->face_count;
    uint32_t nf = 0, nl = 0, pk = o->poly_base[c];
    for (uint32_t f = b; f < e; f++) {
        if (!o->touched[f]) {
            nf++;
            nl += m->face_size[f];
            continue;
        }
        for (uint32_t p = k->face_poly[f - b]; p < k->face_poly[f - b + 1]; p++, pk++)
            if (o->poly_keep[pk]) {
                nf++;
                nl += k->poly_len[p];
            }
    }
    o->face_base[c] = nf;
    o->loop_base[c] = nl;
}

static void weld_out_fill(void* arg, int c) {
    WeldOut* o = arg;
    const Mesh* m = o->m;
    const WeldChunk* k = &o->ch[c];
    uint32_t b = (uint32_t)c * WELD_CHUNK, e = b + WELD_CHUNK < m->face_count ? b + WELD_CHUNK : m->face_count;
    uint32_t wf = o->face_base[c], wl = o->loop_base[c], pk = o->poly_base[c];
    for (uint32_t f = b; f < e; f++) {
        uint16_t mat = m->face_mat ? m->face_mat[f] : 0, pick = m->face_pick ? m->face_pick[f] : 0;
        uint8_t flag = m->fflag ? m->fflag[f] : 0;
        uint32_t polys = o->touched[f] ? k->face_poly[f - b + 1] - k->face_poly[f - b] : 1;
        for (uint32_t q = 0; q < polys; q++) {
            uint32_t n, pf = 0;
            if (!o->touched[f]) {
                n = m->face_size[f];
            } else {
                uint32_t p = k->face_poly[f - b] + q;
                if (!o->poly_keep[pk++]) continue;
                pf = k->poly_first[p];
                n = k->poly_len[p];
            }
            o->start[wf] = wl;
            o->size[wf] = n;
            o->mat[wf] = mat;
            o->pick[wf] = pick;
            o->fflag[wf++] = flag;
            for (uint32_t i = 0; i < n; i++, wl++) {
                uint32_t s = o->touched[f] ? k->loop[pf + i] : m->face_start[f] + i;
                o->loops[wl] = o->renum[o->touched[f] ? k->vert[pf + i] : m->loops[s]];
                o->src[wl] = s;
                o->nuv[wl][0] = o->uv ? o->uv[s][0] : 0.0f;
                o->nuv[wl][1] = o->uv ? o->uv[s][1] : 0.0f;
                o->lflag[wl] = m->lflag ? m->lflag[s] : 0;
            }
        }
    }
}

bool mesh_weld(Mesh* m, const uint32_t* tgt, const vec3* final_co, const MergeWeldOptions* opt, MergeStats* st) {
    MergeWeldOptions defaults = { 0 };
    if (!opt) opt = &defaults;
    MergeStats local;
    if (!st) st = &local;
    uint32_t keep_split = st->edges_split, keep_cut = st->faces_cut;
    memset(st, 0, sizeof *st);
    st->edges_split = keep_split;
    st->faces_cut = keep_cut;
    double t0 = now_ms();
    uint32_t nv = m->vert_count, nf = m->face_count, nl = m->loop_count;
    bool ok = false;
    int chunks = (int)((nf + WELD_CHUNK - 1) / WELD_CHUNK);
    uint8_t* is_target = calloc(nv ? nv : 1, 1);
    vec3* fin = malloc(sizeof *fin * (nv ? nv : 1)); // where every vertex ends
    uint32_t* renum = malloc(sizeof *renum * (nv ? nv : 1));
    uint8_t* touched = malloc(nf ? nf : 1);
    uint8_t* seed = malloc(nf ? nf : 1);
    uint64_t* seed_hash = malloc(sizeof *seed_hash * (nf ? nf : 1));
    WeldChunk* ch = calloc(chunks ? (size_t)chunks : 1, sizeof *ch);
    float(*uvw)[2] = NULL;
    vec3* old_cn = NULL;
    uint32_t *new_start = NULL, *new_size = NULL, *new_loops = NULL, *new_src = NULL;
    uint16_t *new_mat = NULL, *new_pick = NULL;
    uint8_t *new_fflag = NULL, *new_lflag = NULL, *poly_keep = NULL, *used = NULL;
    float(*new_uv)[2] = NULL;
    uint32_t(*cand)[2] = NULL;
    FlagEdges fe = { 0 };
    PairMap em = { 0 }, lm = { 0 };
    CycleSet cs = { 0 };
    if (!is_target || !fin || !renum || !touched || !seed || !seed_hash || !ch) goto out;

    uint32_t merged = 0;
    for (uint32_t v = 0; v < nv; v++) {
        uint32_t t = tgt[v];
        if (t >= nv || tgt[t] != t) goto out; // not a map onto kept vertices
        if (t != v) {
            is_target[t] = 1;
            merged++;
        }
    }
    for (uint32_t v = 0; v < nv; v++) fin[v] = final_co && tgt[v] == v ? final_co[v] : m->co[v];
    for (uint32_t v = 0; v < nv; v++) fin[v] = fin[tgt[v]];

    // What needs the mesh as it is: the corner normals (Sharp Edges), the corrected UVs
    if (opt->sharp_edges && m->rvert_count == nl) {
        old_cn = malloc(sizeof *old_cn * (nl ? nl : 1));
        if (old_cn) mesh_corner_normals(m, old_cn);
    }
    if (m->uv && opt->uv == MERGE_UV_CORRECT && mesh_has_uv(m)) { // else the corners copy the mesh's UVs
        uvw = malloc(sizeof *uvw * (nl ? nl : 1));
        if (!uvw) goto out;
        memcpy(uvw, m->uv, sizeof *uvw * nl);
        weld_correct_uvs(m, tgt, fin, uvw);
    }

    double tp0 = now_ms();
    // Faces: which ones change and their polygons (in parallel), then the copies removed in face order
    WeldJob job = { m, tgt, is_target, touched, seed, seed_hash, ch };
    tl_parallel_for(chunks, weld_mark, &job);
    tl_parallel_for(chunks, weld_faces, &job);
    uint32_t polys = 0, seeds = 0;
    for (int c = 0; c < chunks; c++) {
        if (ch[c].oom) goto out;
        polys += ch[c].poly_count;
        st->faces_split += ch[c].splits;
    }
    for (uint32_t f = 0; f < nf; f++) {
        seeds += seed[f];
    }
    poly_keep = malloc(polys ? polys : 1);
    if (!poly_keep || !cs_init(&cs, seeds + polys)) goto out;
    for (uint32_t f = 0; f < nf; f++)
        if (seed[f]) cs_add(&cs, m->loops + m->face_start[f], m->face_size[f], seed_hash[f]);
    uint32_t new_faces = 0, new_nl = 0;
    for (int c = 0, pk = 0; c < chunks; c++) {
        const WeldChunk* k = &ch[c];
        for (uint32_t p = 0; p < k->poly_count; p++, pk++) {
            poly_keep[pk] = cs_add(&cs, k->vert + k->poly_first[p], k->poly_len[p], k->poly_hash[p]);
            if (poly_keep[pk]) {
                new_faces++;
                new_nl += k->poly_len[p];
            }
        }
    }
    for (uint32_t f = 0; f < nf; f++)
        if (!touched[f]) {
            new_faces++;
            new_nl += m->face_size[f];
        }

    // The kept vertices in order
    uint32_t nk = 0;
    for (uint32_t v = 0; v < nv; v++)
        if (tgt[v] == v) renum[v] = nk++;
    for (uint32_t v = 0; v < nv; v++) renum[v] = renum[tgt[v]];

    // New faces: untouched ones as they were, touched ones as their kept polygons, in face order
    double tp1 = now_ms();
    new_start = malloc(sizeof *new_start * (new_faces ? new_faces : 1));
    new_size = malloc(sizeof *new_size * (new_faces ? new_faces : 1));
    new_mat = malloc(sizeof *new_mat * (new_faces ? new_faces : 1));
    new_pick = malloc(sizeof *new_pick * (new_faces ? new_faces : 1));
    new_fflag = malloc(new_faces ? new_faces : 1);
    new_loops = malloc(sizeof *new_loops * (new_nl ? new_nl : 1));
    new_uv = malloc(sizeof *new_uv * (new_nl ? new_nl : 1));
    new_lflag = malloc(new_nl ? new_nl : 1);
    new_src = malloc(sizeof *new_src * (new_nl ? new_nl : 1));
    if (!new_start || !new_size || !new_mat || !new_pick || !new_fflag || !new_loops || !new_uv || !new_lflag || !new_src)
        goto out;
    {
        uint32_t* bases = malloc(sizeof *bases * 3 * (size_t)(chunks ? chunks : 1));
        if (!bases) goto out;
        WeldOut o = { m, ch, touched, poly_keep, renum, uvw ? (const float(*)[2])uvw : (const float(*)[2])m->uv,
                      bases, bases + chunks, bases + 2 * chunks, new_start, new_size, new_loops, new_src, new_mat,
                      new_pick, new_fflag, new_lflag, new_uv };
        for (int c = 0, p = 0; c < chunks; c++) {
            o.poly_base[c] = (uint32_t)p;
            p += (int)ch[c].poly_count;
        }
        tl_parallel_for(chunks, weld_out_count, &o);
        uint32_t fsum = 0, lsum = 0;
        for (int c = 0; c < chunks; c++) {
            uint32_t a = o.face_base[c], b = o.loop_base[c];
            o.face_base[c] = fsum;
            o.loop_base[c] = lsum;
            fsum += a;
            lsum += b;
        }
        tl_parallel_for(chunks, weld_out_fill, &o);
        free(bases);
    }

    double tp2 = now_ms();
    // Edge flags by vertex pair: an edge that was there keeps its own, else the first edge mapped onto the pair (in
    // edge order) gives them. Values: flags | (edges onto the pair, up to 3) << 8; seams: pairs two edges went into.
    // Nothing to do without flags (or seams to mark).
    bool any_flag = false;
    for (uint32_t e = 0; m->eflag && e < m->edge_count && !any_flag; e++) any_flag = m->eflag[e] != 0;
    if (any_flag || opt->seams) {
        uint32_t mapped = 0;
        for (uint32_t e = 0; e < m->edge_count; e++)
            mapped += tgt[m->edges[e][0]] != m->edges[e][0] || tgt[m->edges[e][1]] != m->edges[e][1];
        if (!pm_init(&em, mapped + 1)) goto out;
        for (uint32_t e = 0; e < m->edge_count; e++) {
            uint32_t a = m->edges[e][0], b = m->edges[e][1], ta = tgt[a], tb = tgt[b];
            if ((ta == a && tb == b) || ta == tb) continue;
            bool added;
            uint32_t slot = pm_add(&em, ta, tb, (m->eflag ? m->eflag[e] : 0) | (1u << 8), &added);
            if (!added && ((em.vals[slot] >> 8) & 3) < 3) em.vals[slot] += 1u << 8;
        }
        for (uint32_t e = 0; e < m->edge_count; e++) {
            uint32_t a = m->edges[e][0], b = m->edges[e][1];
            if (tgt[a] != a || tgt[b] != b) continue;
            uint8_t flag = m->eflag ? m->eflag[e] : 0;
            uint32_t slot = pm_slot(&em, pair_key(a, b));
            if (em.keys[slot] != UINT64_MAX) { // mapped edges went onto this one: its flags win
                uint32_t count = (em.vals[slot] >> 8) & 3;
                em.vals[slot] = flag | ((count < 3 ? count + 1 : 3) << 8);
                continue;
            }
            if (flag && !fe_push(&fe, renum[a], renum[b], flag)) goto out;
        }
        for (uint32_t s = 0; s < em.cap; s++) {
            if (em.keys[s] == UINT64_MAX) continue;
            uint32_t val = em.vals[s];
            uint8_t flag = (uint8_t)(val & 0xff);
            if (opt->seams && ((val >> 8) & 3) >= 2) flag |= MESH_EDGE_SEAM;
            if (flag && !fe_push(&fe, renum[(uint32_t)(em.keys[s] >> 32)], renum[(uint32_t)em.keys[s]], flag)) goto out;
        }
    }

    // Loose edge candidates: the old loose edges and the edges of the polygons that died (Blender keeps an edge whose
    // faces died; a face dropped as a copy of another has the other's edges), renumbered; the ones no new face uses stay
    uint32_t cand_count = 0, old_loose = m->loose_count, drops = 0;
    for (int c = 0; c < chunks; c++) drops += ch[c].drop_count / 2;
    cand = malloc(sizeof *cand * ((size_t)m->loose_count + drops + 1));
    if (!cand || !pm_init(&lm, m->loose_count + drops + 1)) goto out;
    for (int c = -1; c < chunks; c++) {
        uint32_t n = c < 0 ? m->loose_count : ch[c].drop_count / 2;
        for (uint32_t k = 0; k < n; k++) {
            uint32_t a = c < 0 ? m->loose[k][0] : ch[c].drop[2 * k], b = c < 0 ? m->loose[k][1] : ch[c].drop[2 * k + 1];
            a = renum[a];
            b = renum[b];
            bool added;
            if (a == b) continue;
            pm_add(&lm, a, b, cand_count, &added);
            if (!added) continue;
            cand[cand_count][0] = a < b ? a : b;
            cand[cand_count][1] = a < b ? b : a;
            cand_count++;
        }
    }

    // Vertices: the weights (the target's, or the mean), the selection (any), the end positions; kept ones compacted
    if (opt->mix_weights && m->vgroup_count && merged) {
        uint32_t* cnt = calloc(nv, sizeof *cnt);
        float* acc = malloc(sizeof *acc * nv);
        if (cnt && acc) {
            for (uint32_t v = 0; v < nv; v++) cnt[tgt[v]]++;
            for (int g = 0; g < m->vgroup_count; g++) {
                float* w = m->vgroups[g].w;
                for (uint32_t v = 0; v < nv; v++)
                    if (is_target[v]) acc[v] = 0.0f;
                for (uint32_t v = 0; v < nv; v++)
                    if (is_target[tgt[v]]) acc[tgt[v]] += w[v];
                for (uint32_t v = 0; v < nv; v++)
                    if (is_target[v]) w[v] = acc[v] / (float)cnt[v];
            }
        }
        free(cnt);
        free(acc);
    }
    for (uint32_t v = 0; v < nv; v++)
        if (tgt[v] != v && m->vsel[v]) m->vsel[tgt[v]] = true;
    for (uint32_t v = 0, w = 0; v < nv; v++) {
        if (tgt[v] != v) continue;
        m->co[w] = fin[v];
        m->vsel[w] = m->vsel[v];
        is_target[w] = is_target[v];
        for (int g = 0; g < m->vgroup_count; g++) m->vgroups[g].w[w] = m->vgroups[g].w[v];
        w++;
    }
    m->vert_count = nk;
    if (m->vgroup_count && merged) mesh_weights_changed(m);

    double tp3 = now_ms();
    // The new arrays in (their capacities follow), flags by pair, rebuilt
    free(m->face_start);
    free(m->face_size);
    free(m->face_mat);
    free(m->face_pick);
    free(m->fflag);
    free(m->loops);
    free(m->uv);
    free(m->lflag);
    m->face_start = new_start;
    m->face_size = new_size;
    m->face_mat = new_mat;
    m->face_pick = new_pick;
    m->fflag = new_fflag;
    m->loops = new_loops;
    m->uv = new_uv;
    m->lflag = new_lflag;
    new_start = new_size = new_loops = NULL;
    new_mat = new_pick = NULL;
    new_fflag = new_lflag = NULL;
    new_uv = NULL;
    m->face_count = m->face_cap = new_faces;
    m->loop_count = m->loop_cap = new_nl;
    free(m->edges);
    free(m->eflag);
    m->edges = fe.e ? fe.e : calloc(1, sizeof *m->edges);
    m->eflag = fe.f ? fe.f : calloc(1, 1);
    m->edge_count = fe.count;
    m->edge_cap = fe.cap;
    fe.e = NULL;
    fe.f = NULL;
    mesh_rebuild(m);

    double tp4 = now_ms();
    if (getenv("TLENDER_MERGE_PROFILE"))
        printf("    weld: início %.1f faces %.1f novos %.1f flags+vértices %.1f rebuild %.1f\n", tp0 - t0, tp1 - tp0, tp2 - tp1,
               tp3 - tp2, tp4 - tp3);
    // Loose edges: the candidates no face uses
    used = calloc(cand_count ? cand_count : 1, 1);
    if (!used) goto out;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        uint32_t q = pm_get(&lm, m->edges[e][0], m->edges[e][1]);
        if (q != UNSET) used[q] = 1;
    }
    m->loose_count = 0;
    for (uint32_t q = 0; q < cand_count; q++)
        if (!used[q]) mesh_add_loose_edge(m, cand[q][0], cand[q][1]);
    st->loose_added = m->loose_count > old_loose ? m->loose_count - old_loose : 0;

    // Sharp Edges: a welded edge between two smooth faces whose corners had different normals at one of its ends
    if (old_cn) {
        uint32_t* le = mesh_loop_edges(m);
        uint32_t* lfc = mesh_loop_faces(m);
        uint32_t* e0 = malloc(sizeof *e0 * (m->edge_count ? m->edge_count : 1));
        uint32_t* e1 = malloc(sizeof *e1 * (m->edge_count ? m->edge_count : 1));
        uint32_t marked = 0;
        if (le && lfc && e0 && e1) {
            memset(e0, 0xff, sizeof *e0 * m->edge_count);
            memset(e1, 0xff, sizeof *e1 * m->edge_count);
            for (uint32_t l = 0; l < m->loop_count; l++) {
                uint32_t e = le[l];
                if (e == UNSET) continue;
                if (e0[e] == UNSET) e0[e] = l;
                else if (e1[e] == UNSET) e1[e] = l;
                else e1[e] = UNSET - 1; // more than two faces
            }
            for (uint32_t e = 0; e < m->edge_count; e++) {
                uint32_t l0 = e0[e], l1 = e1[e];
                if (l0 == UNSET || l1 >= UNSET - 1 || mesh_edge_sharp(m, e)) continue;
                uint32_t a = m->edges[e][0], b = m->edges[e][1];
                if (!is_target[a] && !is_target[b]) continue;
                uint32_t f0 = lfc[l0], f1 = lfc[l1];
                if (!mesh_face_smooth(m, f0) || !mesh_face_smooth(m, f1)) continue;
                bool split = false;
                for (int end = 0; end < 2 && !split; end++) {
                    uint32_t v = end ? b : a;
                    uint32_t c0 = m->loops[l0] == v ? l0 : mesh_loop_next(m, f0, l0);
                    uint32_t c1 = m->loops[l1] == v ? l1 : mesh_loop_next(m, f1, l1);
                    split = v3_dot(old_cn[new_src[c0]], old_cn[new_src[c1]]) < 0.99985f; // about 1 degree
                }
                if (split) {
                    m->eflag[e] |= MESH_EDGE_SHARP;
                    marked++;
                }
            }
        }
        free(le);
        free(lfc);
        free(e0);
        free(e1);
        if (marked) mesh_shading_changed(m);
    }

    mesh_uv_changed(m);
    m->overlay_dirty = true;
    st->verts_removed = merged;
    st->faces_removed = nf > m->face_count ? nf - m->face_count : 0;
    ok = true;
out:
    st->ms = now_ms() - t0;
    for (int c = 0; ch && c < chunks; c++) weld_chunk_free(&ch[c]);
    free(ch);
    free(is_target);
    free(fin);
    free(renum);
    free(touched);
    free(seed);
    free(seed_hash);
    free(uvw);
    free(old_cn);
    free(new_start);
    free(new_size);
    free(new_mat);
    free(new_pick);
    free(new_fflag);
    free(new_loops);
    free(new_uv);
    free(new_lflag);
    free(new_src);
    free(poly_keep);
    free(used);
    free(cand);
    free(fe.e);
    free(fe.f);
    pm_free(&em);
    pm_free(&lm);
    cs_free(&cs);
    return ok;
}

// ---------------------------------------------------------------------------
// Merge (M)
// ---------------------------------------------------------------------------

const char* merge_type_name(int type) {
    static const char* const names[MERGE_TYPE_COUNT] = { N_("No centro"), N_("No cursor"), N_("Colapsar"),
                                                         N_("No primeiro"), N_("No último") };
    return type >= 0 && type < MERGE_TYPE_COUNT ? names[type] : "";
}

void merge_options_default(MergeOptions* o) {
    memset(o, 0, sizeof *o);
    o->type = MERGE_AT_CENTER;
    o->first = o->last = UNSET;
}

void merge_dist_options_default(MergeDistOptions* o) {
    memset(o, 0, sizeof *o);
    o->dist = 0.0001f;
    o->order = MERGE_ORDER_INDEX;
}

void merge_seam_options_default(MergeSeamOptions* o) {
    memset(o, 0, sizeof *o);
    o->dist = 0.001f;
    o->boundary_only = true;
    o->between_parts = true;
    o->max_angle = (float)TL_PI;
}

// The bounding box center of the UVs of every corner of the flagged vertices, given to all of them (Blender's
// average_vert_facedata).
static void uv_box_center(Mesh* m, const uint8_t* flag) {
    float lo[2] = { 1e30f, 1e30f }, hi[2] = { -1e30f, -1e30f };
    bool any = false;
    for (uint32_t l = 0; l < m->loop_count; l++) {
        if (!flag[m->loops[l]]) continue;
        for (int k = 0; k < 2; k++) {
            lo[k] = m->uv[l][k] < lo[k] ? m->uv[l][k] : lo[k];
            hi[k] = m->uv[l][k] > hi[k] ? m->uv[l][k] : hi[k];
        }
        any = true;
    }
    if (!any) return;
    for (uint32_t l = 0; l < m->loop_count; l++)
        if (flag[m->loops[l]]) {
            m->uv[l][0] = lo[0] * 0.5f + hi[0] * 0.5f;
            m->uv[l][1] = lo[1] * 0.5f + hi[1] * 0.5f;
        }
}

// Collapse with UVs (Blender's collapse_uvs): per island, the corners linked by equal UVs at a vertex or by a
// collapsing edge of their face get the bounding box center of their UVs.
static void uv_collapse_islands(Mesh* m, const uint32_t* island) {
    uint32_t nl = m->loop_count;
    uint32_t* p = malloc(sizeof *p * (nl ? nl : 1));
    uint32_t *vs = NULL, *vl = NULL;
    float(*box)[4] = malloc(sizeof *box * (nl ? nl : 1));
    if (!p || !box || !vert_loops(m, &vs, &vl)) goto done;
    for (uint32_t l = 0; l < nl; l++) p[l] = l;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        if (island[v] == UNSET) continue;
        for (uint32_t a = vs[v]; a < vs[v + 1]; a++)
            for (uint32_t b = vs[v]; b < a; b++) {
                uint32_t la = vl[a], lb = vl[b];
                if (fabsf(m->uv[la][0] - m->uv[lb][0]) <= 1e-6f && fabsf(m->uv[la][1] - m->uv[lb][1]) <= 1e-6f)
                    uf_union(p, la, lb);
            }
    }
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) {
            uint32_t a = m->loops[s + i], b = m->loops[s + (i + 1) % n];
            if (island[a] != UNSET && island[a] == island[b] && m->vsel[a] && m->vsel[b]) uf_union(p, s + i, s + (i + 1) % n);
        }
    }
    for (uint32_t l = 0; l < nl; l++) {
        box[l][0] = box[l][1] = 1e30f;
        box[l][2] = box[l][3] = -1e30f;
    }
    for (uint32_t l = 0; l < nl; l++) {
        if (island[m->loops[l]] == UNSET) continue;
        uint32_t r = uf_find(p, l);
        for (int k = 0; k < 2; k++) {
            box[r][k] = m->uv[l][k] < box[r][k] ? m->uv[l][k] : box[r][k];
            box[r][2 + k] = m->uv[l][k] > box[r][2 + k] ? m->uv[l][k] : box[r][2 + k];
        }
    }
    for (uint32_t l = 0; l < nl; l++) {
        if (island[m->loops[l]] == UNSET) continue;
        uint32_t r = uf_find(p, l);
        m->uv[l][0] = box[r][0] * 0.5f + box[r][2] * 0.5f;
        m->uv[l][1] = box[r][1] * 0.5f + box[r][3] * 0.5f;
    }
done:
    free(p);
    free(box);
    free(vs);
    free(vl);
}

int mesh_merge_selected(Mesh* m, const MergeOptions* opt, MergeStats* st) {
    uint32_t nv = m->vert_count, first_sel = UNSET, nsel = 0;
    for (uint32_t v = 0; v < nv; v++)
        if (m->vsel[v]) {
            if (first_sel == UNSET) first_sel = v;
            nsel++;
        }
    if (!nsel) return -1;
    if (opt->type == MERGE_AT_FIRST && (opt->first >= nv || !m->vsel[opt->first])) return -1;
    if (opt->type == MERGE_AT_LAST && (opt->last >= nv || !m->vsel[opt->last])) return -1;
    uint32_t* tgt = malloc(sizeof *tgt * nv);
    vec3* fin = malloc(sizeof *fin * nv);
    uint8_t* flag = calloc(nv, 1);
    if (!tgt || !fin || !flag) {
        free(tgt);
        free(fin);
        free(flag);
        return -1;
    }
    for (uint32_t v = 0; v < nv; v++) {
        tgt[v] = v;
        fin[v] = m->co[v];
    }
    bool uvs = opt->weld.uv == MERGE_UV_AVERAGE && mesh_has_uv(m);
    int removed = 0;
    if (opt->type == MERGE_COLLAPSE) {
        // islands of selected edges, each into its lowest vertex at the mean of its edges' ends (Blender's collapse)
        uint32_t* p = malloc(sizeof *p * nv);
        uint32_t* island = malloc(sizeof *island * nv);
        vec3* sum = calloc(nv, sizeof *sum);
        uint32_t* cnt = calloc(nv, sizeof *cnt);
        if (!p || !island || !sum || !cnt) {
            free(p);
            free(island);
            free(sum);
            free(cnt);
            free(tgt);
            free(fin);
            free(flag);
            return -1;
        }
        for (uint32_t v = 0; v < nv; v++) p[v] = v;
        uint32_t edges = 0;
        for (uint32_t e = 0; e < m->edge_count; e++)
            if (mesh_edge_selected(m, e)) {
                uf_union(p, m->edges[e][0], m->edges[e][1]);
                edges++;
            }
        for (uint32_t e = 0; e < m->loose_count; e++)
            if (m->vsel[m->loose[e][0]] && m->vsel[m->loose[e][1]]) {
                uf_union(p, m->loose[e][0], m->loose[e][1]);
                edges++;
            }
        for (uint32_t v = 0; v < nv; v++) island[v] = UNSET;
        for (int pass = 0; pass < 2; pass++) {
            uint32_t lim = pass ? m->loose_count : m->edge_count;
            for (uint32_t e = 0; e < lim; e++) {
                uint32_t a = pass ? m->loose[e][0] : m->edges[e][0], b = pass ? m->loose[e][1] : m->edges[e][1];
                if (!m->vsel[a] || !m->vsel[b]) continue;
                uint32_t r = uf_find(p, a);
                island[a] = island[b] = r;
                sum[r] = v3_add(sum[r], v3_add(m->co[a], m->co[b]));
                cnt[r] += 2;
            }
        }
        for (uint32_t v = 0; v < nv; v++) {
            if (island[v] == UNSET) continue;
            uint32_t r = island[v];
            tgt[v] = r;
            fin[r] = v3_scale(sum[r], 1.0f / (float)cnt[r]);
            if (v != r) removed++;
        }
        if (uvs && edges) uv_collapse_islands(m, island);
        free(p);
        free(island);
        free(sum);
        free(cnt);
    } else {
        vec3 pos;
        if (opt->type == MERGE_AT_CURSOR) {
            pos = opt->cursor;
        } else if (opt->type == MERGE_AT_FIRST || opt->type == MERGE_AT_LAST) {
            pos = m->co[opt->type == MERGE_AT_FIRST ? opt->first : opt->last];
        } else {
            vec3 s = v3(0, 0, 0);
            for (uint32_t v = 0; v < nv; v++)
                if (m->vsel[v]) s = v3_add(s, m->co[v]);
            pos = v3_scale(s, 1.0f / (float)nsel);
        }
        for (uint32_t v = 0; v < nv; v++)
            if (m->vsel[v]) {
                tgt[v] = first_sel; // Blender's pointmerge: the first selected vertex survives
                flag[v] = 1;
            }
        fin[first_sel] = pos;
        removed = (int)nsel - 1;
        if (uvs) {
            if (opt->type == MERGE_AT_FIRST || opt->type == MERGE_AT_LAST) {
                // the mean of the snap vertex's corners (Blender's pointmerge_facedata), given to every corner
                uint32_t snap = opt->type == MERGE_AT_FIRST ? opt->first : opt->last;
                float su = 0.0f, sv = 0.0f;
                uint32_t k = 0;
                for (uint32_t l = 0; l < m->loop_count; l++)
                    if (m->loops[l] == snap) {
                        su += m->uv[l][0];
                        sv += m->uv[l][1];
                        k++;
                    }
                if (k) {
                    su /= (float)k;
                    sv /= (float)k;
                    for (uint32_t l = 0; l < m->loop_count; l++)
                        if (flag[m->loops[l]]) {
                            m->uv[l][0] = su;
                            m->uv[l][1] = sv;
                        }
                }
            } else {
                uv_box_center(m, flag);
            }
        }
    }
    MergeWeldOptions w = opt->weld;
    if (w.uv == MERGE_UV_AVERAGE) w.uv = MERGE_UV_KEEP;
    bool ok = mesh_weld(m, tgt, fin, &w, st);
    free(tgt);
    free(fin);
    free(flag);
    return ok ? removed : -1;
}

// ---------------------------------------------------------------------------
// By distance
// ---------------------------------------------------------------------------

void merge_vertex_set_free(MergeVertexSet* vs) {
    free(vs->index);
    free(vs->keep);
    free(vs->group);
    free(vs->normal);
    free(vs->scratch);
    memset(vs, 0, sizeof *vs);
}

bool merge_vertex_set_dist(MergeVertexSet* vs, const Mesh* m, bool unselected) {
    memset(vs, 0, sizeof *vs);
    uint32_t nv = m->vert_count;
    vs->pts.co = m->co;
    if (unselected) { // every vertex; the unselected ones are targets only (Blender's EDBM_automerge)
        vs->keep = malloc(nv ? nv : 1);
        if (!vs->keep) return false;
        for (uint32_t v = 0; v < nv; v++) vs->keep[v] = !m->vsel[v];
        vs->pts.count = nv;
        vs->pts.keep = vs->keep;
        return true;
    }
    vs->index = malloc(sizeof *vs->index * (nv ? nv : 1));
    if (!vs->index) return false;
    for (uint32_t v = 0; v < nv; v++)
        if (m->vsel[v]) vs->index[vs->pts.count++] = v;
    vs->pts.index = vs->index;
    return true;
}

uint32_t merge_vertex_set_solve(MergeVertexSet* vs, const Mesh* m, MergeFinder* f, float dist, int order, bool center,
                                uint32_t* target, vec3* final_co) {
    uint32_t nv = m->vert_count, n = vs->pts.count;
    if (vs->scratch_count < n) { // point targets and group sizes, kept across solves (a modal: one per frame)
        free(vs->scratch);
        vs->scratch = malloc(sizeof *vs->scratch * 2 * ((size_t)n ? n : 1));
        vs->scratch_count = vs->scratch ? n : 0;
    }
    uint32_t* pt = vs->scratch;
    for (uint32_t v = 0; v < nv; v++) target[v] = v;
    if (final_co) memcpy(final_co, m->co, sizeof *final_co * nv);
    if (!pt) return 0;
    uint32_t merged = merge_finder_solve(f, &vs->pts, dist, order, pt);
    if (!merged) return 0;
    for (uint32_t i = 0; i < n; i++)
        if (pt[i] != i) target[vs->index ? vs->index[i] : i] = vs->index ? vs->index[pt[i]] : pt[i];
    if (center && final_co) { // each group at its mean: only the points that merge are visited
        uint32_t* cnt = pt + n;
        for (uint32_t i = 0; i < n; i++) cnt[i] = 0;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t t = pt[i];
            if (t == i) continue;
            uint32_t vt = vs->index ? vs->index[t] : t, vi = vs->index ? vs->index[i] : i;
            if (!cnt[t]) cnt[t] = 1;
            cnt[t]++;
            final_co[vt] = v3_add(final_co[vt], m->co[vi]);
        }
        for (uint32_t i = 0; i < n; i++)
            if (cnt[i]) {
                uint32_t vt = vs->index ? vs->index[i] : i;
                final_co[vt] = v3_scale(final_co[vt], 1.0f / (float)cnt[i]);
            }
    }
    return merged;
}

uint32_t mesh_merge_by_distance_plan(const Mesh* m, const MergeDistOptions* opt, MergeFinder* finder, uint32_t* target,
                                     vec3* final_co) {
    MergeVertexSet vs;
    MergeFinder* own = finder ? NULL : merge_finder_new(1.0f);
    uint32_t merged = 0;
    if ((finder || own) && merge_vertex_set_dist(&vs, m, opt->unselected)) {
        merged = merge_vertex_set_solve(&vs, m, finder ? finder : own, opt->dist, opt->order, opt->center, target, final_co);
        if (finder) merge_finder_reset(finder); // its point arrays go away with vs
    } else {
        for (uint32_t v = 0; v < m->vert_count; v++) target[v] = v;
    }
    merge_vertex_set_free(&vs);
    merge_finder_free(own);
    return merged;
}

uint32_t mesh_merge_by_distance(Mesh* m, const MergeDistOptions* opt, MergeStats* st) {
    uint32_t nv = m->vert_count;
    uint32_t* tgt = malloc(sizeof *tgt * (nv ? nv : 1));
    vec3* fin = malloc(sizeof *fin * (nv ? nv : 1));
    uint32_t merged = 0;
    if (tgt && fin) {
        double t0 = now_ms();
        merged = mesh_merge_by_distance_plan(m, opt, NULL, tgt, fin);
        double t1 = now_ms();
        MergeWeldOptions w = opt->weld;
        if (w.uv == MERGE_UV_AVERAGE) w.uv = MERGE_UV_KEEP;
        if (merged && !mesh_weld(m, tgt, fin, &w, st)) merged = 0;
        else if (st && !merged) memset(st, 0, sizeof *st);
        if (st) st->ms += t1 - t0;
    }
    free(tgt);
    free(fin);
    return merged;
}

// ---------------------------------------------------------------------------
// Auto Merge, with Split Edges & Faces
// ---------------------------------------------------------------------------

typedef struct EdgeCut {
    uint32_t a, b;   // the edge (a < b)
    float t;         // along a -> b
    uint32_t point;  // the vertex lying there
    uint32_t w;      // the vertex made on the edge
} EdgeCut;

static int cut_cmp(const void* x, const void* y) {
    const EdgeCut* p = x;
    const EdgeCut* q = y;
    if (p->a != q->a) return p->a < q->a ? -1 : 1;
    if (p->b != q->b) return p->b < q->b ? -1 : 1;
    return p->t < q->t ? -1 : (p->t > q->t);
}

static float seg_closest(vec3 p, vec3 a, vec3 b, float* t) {
    vec3 ab = v3_sub(b, a);
    float l2 = v3_dot(ab, ab);
    float s = l2 > 0.0f ? v3_dot(v3_sub(p, a), ab) / l2 : 0.0f;
    s = s < 0.0f ? 0.0f : (s > 1.0f ? 1.0f : s);
    vec3 d = v3_sub(v3_add(a, v3_scale(ab, s)), p);
    *t = s;
    return v3_dot(d, d);
}

// The cuts: a vertex of one side (selected / not) within dist of an edge of the other side, away from its ends and on
// no face of that edge; the closest edge per vertex. Edges near the selection go into a grid of cells about one edge
// long (each in the cells its box grown by dist touches); each vertex looks in its own cell.
static uint32_t find_edge_cuts(const Mesh* m, float dist, const uint32_t* tgt, EdgeCut** out) {
    *out = NULL;
    uint32_t nv = m->vert_count, ne = m->edge_count;
    if (!ne || dist <= 0.0f) return 0;
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    bool any = false;
    for (uint32_t v = 0; v < nv; v++)
        if (m->vsel[v]) {
            lo = v3(fminf(lo.x, m->co[v].x), fminf(lo.y, m->co[v].y), fminf(lo.z, m->co[v].z));
            hi = v3(fmaxf(hi.x, m->co[v].x), fmaxf(hi.y, m->co[v].y), fmaxf(hi.z, m->co[v].z));
            any = true;
        }
    if (!any) return 0;
    lo = v3_sub(lo, v3(dist, dist, dist));
    hi = v3_add(hi, v3(dist, dist, dist));
    uint32_t* cand = malloc(sizeof *cand * ne);
    uint32_t* le = mesh_loop_edges(m);
    uint32_t* lf = mesh_loop_faces(m);
    uint32_t* ef = malloc(sizeof *ef * 2 * ne);
    FindEntry* grid = NULL;
    EdgeCut* cuts = NULL;
    uint32_t count = 0, cap = 0, nc = 0, ng = 0;
    double len_sum = 0.0;
    if (!cand || !le || !lf || !ef) goto done;
    for (uint32_t e = 0; e < ne; e++) { // edges of one side whose box meets the selection's
        uint32_t a = m->edges[e][0], b = m->edges[e][1];
        if (tgt[a] != a || tgt[b] != b || m->vsel[a] != m->vsel[b]) continue;
        vec3 pa = m->co[a], pb = m->co[b];
        if (fmaxf(pa.x, pb.x) < lo.x || fmaxf(pa.y, pb.y) < lo.y || fmaxf(pa.z, pb.z) < lo.z || fminf(pa.x, pb.x) > hi.x ||
            fminf(pa.y, pb.y) > hi.y || fminf(pa.z, pb.z) > hi.z)
            continue;
        cand[nc++] = e;
        len_sum += sqrt((double)v3_dot(v3_sub(pb, pa), v3_sub(pb, pa)));
    }
    if (!nc) goto done;
    float cell = (float)(len_sum / nc);
    if (cell < dist * 2.0f) cell = dist * 2.0f;
    float inv = 1.0f / cell;
    uint32_t gcap = 0;
    for (int pass = 0; pass < 2; pass++) { // count, then fill the (cell, edge) entries
        ng = 0;
        for (uint32_t k = 0; k < nc; k++) {
            uint32_t e = cand[k];
            vec3 pa = m->co[m->edges[e][0]], pb = m->co[m->edges[e][1]];
            int64_t x0 = cell_coord(fminf(pa.x, pb.x) - dist, inv), x1 = cell_coord(fmaxf(pa.x, pb.x) + dist, inv);
            int64_t y0 = cell_coord(fminf(pa.y, pb.y) - dist, inv), y1 = cell_coord(fmaxf(pa.y, pb.y) + dist, inv);
            int64_t z0 = cell_coord(fminf(pa.z, pb.z) - dist, inv), z1 = cell_coord(fmaxf(pa.z, pb.z) + dist, inv);
            for (int64_t z = z0; z <= z1; z++)
                for (int64_t y = y0; y <= y1; y++)
                    for (int64_t x = x0; x <= x1; x++) {
                        if (pass) {
                            grid[ng].key = cell_key(x, y, z);
                            grid[ng].idx = e;
                        }
                        ng++;
                    }
        }
        if (!pass) {
            gcap = ng;
            grid = malloc(sizeof *grid * (gcap ? gcap : 1));
            if (!grid) goto done;
        }
    }
    qsort(grid, ng, sizeof *grid, entry_cmp);
    memset(ef, 0xff, sizeof *ef * 2 * ne); // the (up to two) faces of each edge
    for (uint32_t l = 0; l < m->loop_count; l++) {
        uint32_t e = le[l];
        if (e == UNSET) continue;
        if (ef[2 * e] == UNSET) ef[2 * e] = lf[l];
        else if (ef[2 * e + 1] == UNSET) ef[2 * e + 1] = lf[l];
    }
    for (uint32_t v = 0; v < nv; v++) {
        if (tgt[v] != v) continue;
        vec3 p = m->co[v];
        if (p.x < lo.x || p.y < lo.y || p.z < lo.z || p.x > hi.x || p.y > hi.y || p.z > hi.z) continue;
        uint64_t key = cell_key(cell_coord(p.x, inv), cell_coord(p.y, inv), cell_coord(p.z, inv));
        uint32_t s0 = 0, s1 = ng;
        while (s0 < s1) {
            uint32_t mid = s0 + (s1 - s0) / 2;
            if (grid[mid].key < key) s0 = mid + 1;
            else s1 = mid;
        }
        float best = dist * dist;
        uint32_t be = UNSET;
        float bt = 0.0f;
        for (uint32_t s = s0; s < ng && grid[s].key == key; s++) {
            uint32_t e = grid[s].idx, a = m->edges[e][0], b = m->edges[e][1];
            if (a == v || b == v || m->vsel[a] == m->vsel[v]) continue; // the other side only
            float t, d2 = seg_closest(p, m->co[a], m->co[b], &t);
            if (d2 > best) continue;
            vec3 ab = v3_sub(m->co[b], m->co[a]);
            float len = sqrtf(v3_dot(ab, ab));
            if (len <= 0.0f || t * len <= dist || (1.0f - t) * len <= dist) continue; // at an end: a vertex merge
            bool on_face = false;
            for (int k = 0; k < 2 && !on_face; k++) {
                uint32_t f = ef[2 * e + k];
                if (f == UNSET) continue;
                for (uint32_t i = 0; i < m->face_size[f] && !on_face; i++) on_face = m->loops[m->face_start[f] + i] == v;
            }
            if (on_face) continue;
            best = d2;
            be = e;
            bt = t;
        }
        if (be == UNSET) continue;
        if (count == cap) {
            cap = cap ? cap * 2 : 16;
            EdgeCut* ncuts = realloc(cuts, sizeof *ncuts * cap);
            if (!ncuts) break;
            cuts = ncuts;
        }
        cuts[count].a = m->edges[be][0];
        cuts[count].b = m->edges[be][1];
        cuts[count].t = bt;
        cuts[count].point = v;
        cuts[count].w = UNSET;
        count++;
    }
done:
    free(cand);
    free(le);
    free(lf);
    free(ef);
    free(grid);
    if (count) qsort(cuts, count, sizeof *cuts, cut_cmp);
    *out = cuts;
    return count;
}

// Each cut edge gets its new vertices (weights interpolated, selected as the edge), inserted between the ends in every
// face that has the edge (UVs interpolated). False without memory (some vertices may be added, in no face).
static bool apply_edge_cuts(Mesh* m, EdgeCut* cuts, uint32_t count) {
    PairMap pm;
    uint32_t* run = malloc(sizeof *run * (count ? count : 1)); // cuts of the edge starting at each first cut
    if (!run || !pm_init(&pm, count)) {
        free(run);
        return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        bool added;
        pm_add(&pm, cuts[i].a, cuts[i].b, i, &added); // sorted by edge: the first cut of each edge
        run[i] = 0;
    }
    for (uint32_t i = 0; i < count; i++) run[pm_get(&pm, cuts[i].a, cuts[i].b)]++;
    uint32_t extra = 0;
    for (uint32_t f = 0; f < m->face_count; f++)
        for (uint32_t i = 0, s = m->face_start[f], n = m->face_size[f]; i < n; i++) {
            uint32_t k = pm_get(&pm, m->loops[s + i], m->loops[s + (i + 1) % n]);
            if (k != UNSET) extra += run[k];
        }
    uint32_t nl = m->loop_count + extra, fc = m->face_cap > m->face_count ? m->face_cap : m->face_count;
    uint32_t* loops = malloc(sizeof *loops * (nl ? nl : 1));
    float(*uv)[2] = malloc(sizeof *uv * (nl ? nl : 1));
    uint8_t* lflag = malloc(nl ? nl : 1);
    uint32_t* start = malloc(sizeof *start * (fc ? fc : 1));
    uint32_t* size = malloc(sizeof *size * (fc ? fc : 1));
    if (!loops || !uv || !lflag || !start || !size) {
        free(loops);
        free(uv);
        free(lflag);
        free(start);
        free(size);
        free(run);
        pm_free(&pm);
        return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        EdgeCut* c = &cuts[i];
        vec3 a = m->co[c->a], b = m->co[c->b];
        uint32_t w = mesh_add_vert(m, v3_add(a, v3_scale(v3_sub(b, a), c->t)));
        m->vsel[w] = m->vsel[c->a] && m->vsel[c->b];
        for (int g = 0; g < m->vgroup_count; g++)
            m->vgroups[g].w[w] = m->vgroups[g].w[c->a] * (1.0f - c->t) + m->vgroups[g].w[c->b] * c->t;
        c->w = w;
    }
    uint32_t wl = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        start[f] = wl;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t l0 = s + i, l1 = s + (i + 1) % n, va = m->loops[l0], vb = m->loops[l1];
            loops[wl] = va;
            uv[wl][0] = m->uv ? m->uv[l0][0] : 0.0f;
            uv[wl][1] = m->uv ? m->uv[l0][1] : 0.0f;
            lflag[wl++] = m->lflag ? m->lflag[l0] : 0;
            uint32_t k0 = pm_get(&pm, va, vb);
            if (k0 == UNSET) continue;
            bool fwd = va == cuts[k0].a;
            for (uint32_t q = 0; q < run[k0]; q++) {
                const EdgeCut* c = &cuts[fwd ? k0 + q : k0 + run[k0] - 1 - q];
                float t = fwd ? c->t : 1.0f - c->t; // along va -> vb
                loops[wl] = c->w;
                uv[wl][0] = m->uv ? m->uv[l0][0] + (m->uv[l1][0] - m->uv[l0][0]) * t : 0.0f;
                uv[wl][1] = m->uv ? m->uv[l0][1] + (m->uv[l1][1] - m->uv[l0][1]) * t : 0.0f;
                lflag[wl++] = 0;
            }
        }
        size[f] = wl - start[f];
    }
    free(m->loops);
    free(m->uv);
    free(m->lflag);
    free(m->face_start);
    free(m->face_size);
    m->loops = loops;
    m->uv = uv;
    m->lflag = lflag;
    m->face_start = start;
    m->face_size = size;
    m->loop_count = m->loop_cap = wl;
    free(run);
    pm_free(&pm);
    return true;
}

// Faces cut along an edge between two of their corners (not neighbors) that runs inside them: the edges of the
// vertices a merge or a cut touched (flag). Returns how many faces were cut.
static uint32_t cut_faces_by_edges(Mesh* m, const uint8_t* flag, float dist) {
    uint32_t total = 0;
    for (int round = 0; round < 8; round++) {
        uint32_t *vs = NULL, *vl = NULL;
        uint32_t* lf = mesh_loop_faces(m);
        if (!lf || !vert_loops(m, &vs, &vl)) {
            free(lf);
            return total;
        }
        // per face, the first cut (corner indices); one per face and round
        uint32_t* cut_i = malloc(sizeof *cut_i * (m->face_count ? m->face_count : 1));
        uint32_t* cut_k = malloc(sizeof *cut_k * (m->face_count ? m->face_count : 1));
        uint32_t cuts = 0;
        if (cut_i && cut_k) {
            memset(cut_i, 0xff, sizeof *cut_i * m->face_count);
            for (uint32_t e = 0; e < m->edge_count; e++) {
                uint32_t u = m->edges[e][0], w = m->edges[e][1];
                if (!flag[u] && !flag[w]) continue;
                for (uint32_t s = vs[u]; s < vs[u + 1]; s++) {
                    uint32_t f = lf[vl[s]];
                    if (cut_i[f] != UNSET) continue;
                    uint32_t fs = m->face_start[f], n = m->face_size[f], iu = vl[s] - fs, iw = UNSET;
                    for (uint32_t i = 0; i < n; i++)
                        if (m->loops[fs + i] == w) iw = i;
                    if (iw == UNSET || iw == (iu + 1) % n || iu == (iw + 1) % n) continue;
                    // the midpoint inside the face (projected on its main plane) and on it
                    vec3 nrm = mesh_face_normal(m, f);
                    vec3 mid = v3_scale(v3_add(m->co[u], m->co[w]), 0.5f);
                    if (fabsf(v3_dot(v3_sub(mid, m->co[u]), nrm)) > dist + 1e-6f) continue;
                    int ax = fabsf(nrm.x) > fabsf(nrm.y) ? (fabsf(nrm.x) > fabsf(nrm.z) ? 0 : 2) : (fabsf(nrm.y) > fabsf(nrm.z) ? 1 : 2);
                    int i0 = ax == 0 ? 1 : 0, i1 = ax == 2 ? 1 : 2;
                    const float* mp = &mid.x;
                    bool in = false;
                    for (uint32_t i = 0, j = n - 1; i < n; j = i++) {
                        const float* a = &m->co[m->loops[fs + i]].x;
                        const float* b = &m->co[m->loops[fs + j]].x;
                        if ((a[i1] > mp[i1]) != (b[i1] > mp[i1]) &&
                            mp[i0] < (b[i0] - a[i0]) * (mp[i1] - a[i1]) / (b[i1] - a[i1]) + a[i0])
                            in = !in;
                    }
                    if (!in) continue;
                    cut_i[f] = iu;
                    cut_k[f] = iw;
                    cuts++;
                }
            }
        }
        free(vs);
        free(vl);
        free(lf);
        if (!cuts) {
            free(cut_i);
            free(cut_k);
            return total;
        }
        // rebuilt with the two halves: the face keeps i..k, a new face gets k..i (same material and flags)
        uint32_t nf = m->face_count, nl = m->loop_count;
        uint32_t* loops = malloc(sizeof *loops * (nl + 2 * cuts));
        float(*uv)[2] = malloc(sizeof *uv * (nl + 2 * cuts));
        uint8_t* lfl = malloc(nl + 2 * cuts);
        uint32_t* start = malloc(sizeof *start * (nf + cuts));
        uint32_t* size = malloc(sizeof *size * (nf + cuts));
        uint16_t* mat = malloc(sizeof *mat * (nf + cuts));
        uint16_t* pick = malloc(sizeof *pick * (nf + cuts));
        uint8_t* ffl = malloc(nf + cuts);
        if (!loops || !uv || !lfl || !start || !size || !mat || !pick || !ffl) {
            free(loops); free(uv); free(lfl); free(start); free(size); free(mat); free(pick); free(ffl);
            free(cut_i);
            free(cut_k);
            return total;
        }
        uint32_t wf = 0, wl = 0;
        for (uint32_t f = 0; f < nf; f++) {
            uint32_t fs = m->face_start[f], n = m->face_size[f];
            uint32_t parts = cut_i[f] == UNSET ? 1 : 2;
            for (uint32_t part = 0; part < parts; part++) {
                uint32_t from = 0, len = n;
                if (parts == 2) {
                    from = part ? cut_k[f] : cut_i[f];
                    uint32_t to = part ? cut_i[f] : cut_k[f];
                    len = (to + n - from) % n + 1;
                }
                start[wf] = wl;
                size[wf] = len;
                mat[wf] = m->face_mat ? m->face_mat[f] : 0;
                pick[wf] = m->face_pick ? m->face_pick[f] : 0;
                ffl[wf++] = m->fflag ? m->fflag[f] : 0;
                for (uint32_t i = 0; i < len; i++, wl++) {
                    uint32_t l = fs + (from + i) % n;
                    loops[wl] = m->loops[l];
                    uv[wl][0] = m->uv ? m->uv[l][0] : 0.0f;
                    uv[wl][1] = m->uv ? m->uv[l][1] : 0.0f;
                    lfl[wl] = m->lflag ? m->lflag[l] : 0;
                }
            }
        }
        free(m->loops); free(m->uv); free(m->lflag); free(m->face_start); free(m->face_size);
        free(m->face_mat); free(m->face_pick); free(m->fflag);
        m->loops = loops;
        m->uv = uv;
        m->lflag = lfl;
        m->face_start = start;
        m->face_size = size;
        m->face_mat = mat;
        m->face_pick = pick;
        m->fflag = ffl;
        m->face_count = m->face_cap = wf;
        m->loop_count = m->loop_cap = wl;
        free(cut_i);
        free(cut_k);
        total += cuts;
        mesh_rebuild(m);
    }
    return total;
}

uint32_t mesh_auto_merge(Mesh* m, float dist, bool split, MergeStats* st) {
    MergeStats local;
    if (!st) st = &local;
    memset(st, 0, sizeof *st);
    double t0 = now_ms();
    uint32_t orig = m->vert_count;
    uint32_t* tgt = malloc(sizeof *tgt * (orig ? orig : 1));
    if (!tgt) return 0;
    // Only what is near the selection can merge: the vertices in its box grown by dist (the unselected ones targets
    // only, as EDBM_automerge), so a small move in a huge mesh searches a few points, not all of them.
    uint32_t merged = 0;
    {
        vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
        for (uint32_t v = 0; v < orig; v++)
            if (m->vsel[v]) {
                vec3 p = m->co[v];
                lo = v3(p.x < lo.x ? p.x : lo.x, p.y < lo.y ? p.y : lo.y, p.z < lo.z ? p.z : lo.z);
                hi = v3(p.x > hi.x ? p.x : hi.x, p.y > hi.y ? p.y : hi.y, p.z > hi.z ? p.z : hi.z);
            }
        lo = v3_sub(lo, v3(dist, dist, dist));
        hi = v3_add(hi, v3(dist, dist, dist));
        MergeVertexSet vs;
        memset(&vs, 0, sizeof vs);
        vs.index = malloc(sizeof *vs.index * (orig ? orig : 1));
        vs.keep = malloc(orig ? orig : 1);
        MergeFinder* f = merge_finder_new(1.0f);
        if (vs.index && vs.keep && f) {
            uint32_t n = 0;
            for (uint32_t v = 0; v < orig; v++) {
                vec3 p = m->co[v];
                if (p.x < lo.x || p.y < lo.y || p.z < lo.z || p.x > hi.x || p.y > hi.y || p.z > hi.z) continue;
                vs.index[n] = v;
                vs.keep[n++] = !m->vsel[v];
            }
            vs.pts.count = n;
            vs.pts.co = m->co;
            vs.pts.index = vs.index;
            vs.pts.keep = vs.keep;
            merged = merge_vertex_set_solve(&vs, m, f, dist, MERGE_ORDER_INDEX, false, tgt, NULL);
        } else {
            for (uint32_t v = 0; v < orig; v++) tgt[v] = v;
        }
        merge_finder_free(f);
        merge_vertex_set_free(&vs);
    }
    EdgeCut* cuts = NULL;
    uint32_t ncut = split ? find_edge_cuts(m, dist, tgt, &cuts) : 0;
    if (!merged && !ncut) {
        free(tgt);
        free(cuts);
        st->ms = now_ms() - t0;
        return 0;
    }
    bool cut_ok = ncut && apply_edge_cuts(m, cuts, ncut);
    if (m->vert_count != orig) { // vertices made on the edges: each merges into the vertex lying there
        uint32_t* t2 = realloc(tgt, sizeof *t2 * m->vert_count);
        if (!t2) {
            free(tgt);
            free(cuts);
            return 0;
        }
        tgt = t2;
        for (uint32_t v = orig; v < m->vert_count; v++) tgt[v] = v;
        for (uint32_t i = 0; cut_ok && i < ncut; i++) tgt[cuts[i].w] = tgt[cuts[i].point];
    }
    st->edges_split = cut_ok ? ncut : 0;
    // the vertices a merge or a cut touched (welded numbering): their edges may cut faces
    uint8_t* flag = split ? calloc(m->vert_count ? m->vert_count : 1, 1) : NULL;
    if (flag)
        for (uint32_t v = 0; v < m->vert_count; v++)
            if (tgt[v] != v) flag[tgt[v]] = 1;
    uint32_t before = m->vert_count;
    bool ok = mesh_weld(m, tgt, NULL, NULL, st);
    if (ok && flag) {
        uint32_t w = 0;
        for (uint32_t v = 0; v < before; v++)
            if (tgt[v] == v) flag[w++] = flag[v];
        st->faces_cut = cut_faces_by_edges(m, flag, dist);
    }
    uint32_t removed = ok && orig > m->vert_count ? orig - m->vert_count : 0;
    st->verts_removed = removed;
    st->ms = now_ms() - t0;
    free(tgt);
    free(cuts);
    free(flag);
    return removed;
}


// ---------------------------------------------------------------------------
// Meshes: join, seams
// ---------------------------------------------------------------------------

bool mesh_join_append(Mesh* m, const Mesh* src, mat4 xf, const uint16_t* slot_map, int slot_map_count) {
    uint32_t base = m->vert_count, fbase = m->face_count, fmax = 3;
    for (uint32_t f = 0; f < src->face_count; f++) fmax = src->face_size[f] > fmax ? src->face_size[f] : fmax;
    uint32_t* verts = malloc(sizeof *verts * fmax);
    int* gmap = malloc(sizeof *gmap * (size_t)(src->vgroup_count ? src->vgroup_count : 1));
    if (!verts || !gmap) {
        free(verts);
        free(gmap);
        return false;
    }
    for (int g = 0; g < src->vgroup_count; g++) { // groups by name, the missing ones added
        int dg = mesh_vgroup_find(m, src->vgroups[g].name);
        int active = m->vgroup_active;
        if (dg < 0) {
            dg = mesh_vgroup_add(m, src->vgroups[g].name);
            m->vgroup_active = active;
        }
        gmap[g] = dg;
    }
    if (!mesh_has_uv(m) && mesh_has_uv(src)) { // the UV map comes with it (Blender merges the layers by name)
        if (!m->uv_name[0] || m->no_uv) memcpy(m->uv_name, src->uv_name, sizeof m->uv_name);
        m->no_uv = false;
        if (!m->uv && m->loop_count) m->uv = calloc(m->loop_cap ? m->loop_cap : m->loop_count, sizeof *m->uv);
    }
    for (uint32_t v = 0; v < src->vert_count; v++) {
        uint32_t i = mesh_add_vert(m, mat4_mul_point(xf, src->co[v]));
        m->vsel[i] = src->vsel ? src->vsel[v] : false;
        for (int g = 0; g < src->vgroup_count; g++)
            if (gmap[g] >= 0) m->vgroups[gmap[g]].w[i] = src->vgroups[g].w[v];
    }
    bool src_uv = mesh_has_uv(src);
    for (uint32_t f = 0; f < src->face_count; f++) {
        uint32_t s = src->face_start[f], n = src->face_size[f];
        for (uint32_t k = 0; k < n; k++) verts[k] = base + src->loops[s + k];
        mesh_add_face_uv(m, verts, src_uv && src->uv ? (const float(*)[2])(src->uv + s) : NULL, n);
        uint32_t nf = m->face_count - 1;
        uint16_t slot = src->face_mat ? src->face_mat[f] : 0;
        if (slot_map && slot_map_count > 0) slot = slot_map[slot < slot_map_count ? slot : slot_map_count - 1];
        m->face_mat[nf] = slot;
        m->fflag[nf] = src->fflag ? src->fflag[f] : 0;
        if (src->lflag) memcpy(m->lflag + m->face_start[nf], src->lflag + s, n);
        if (src->face_pick && src->face_pick[f] && src->pick_names) {
            int k = src->face_pick[f] - 1;
            if (k < src->pick_name_count) mesh_pick_set_face(m, nf, src->pick_names[k]);
        }
    }
    (void)fbase;
    for (uint32_t e = 0; e < src->loose_count; e++) mesh_add_loose_edge(m, base + src->loose[e][0], base + src->loose[e][1]);
    // the flagged edges by pair, for the rebuild
    uint32_t add = 0;
    for (uint32_t e = 0; e < src->edge_count; e++) add += src->eflag && src->eflag[e] ? 1 : 0;
    if (add) {
        uint32_t ne = m->edge_count + add;
        uint32_t(*edges)[2] = realloc(m->edges, sizeof *edges * ne);
        if (edges) m->edges = edges;
        uint8_t* ef = realloc(m->eflag, ne);
        if (ef) m->eflag = ef;
        if (edges && ef) {
            for (uint32_t e = 0; e < src->edge_count; e++) {
                if (!src->eflag[e]) continue;
                m->edges[m->edge_count][0] = base + src->edges[e][0];
                m->edges[m->edge_count][1] = base + src->edges[e][1];
                m->eflag[m->edge_count++] = src->eflag[e];
            }
            m->edge_cap = m->edge_count;
        }
    }
    if (src->vgroup_count) mesh_weights_changed(m);
    free(verts);
    free(gmap);
    m->gpu_dirty = m->overlay_dirty = true;
    return true;
}

uint8_t* mesh_boundary_verts(const Mesh* m) {
    uint8_t* out = calloc(m->vert_count ? m->vert_count : 1, 1);
    PairMap pm;
    if (!out || !pm_init(&pm, m->loop_count + 1)) {
        free(out);
        return NULL;
    }
    for (uint32_t f = 0; f < m->face_count; f++)
        for (uint32_t i = 0, s = m->face_start[f], n = m->face_size[f]; i < n; i++) {
            bool added;
            uint32_t slot = pm_add(&pm, m->loops[s + i], m->loops[s + (i + 1) % n], 1, &added);
            if (!added) pm.vals[slot]++;
        }
    for (uint32_t s = 0; s < pm.cap; s++)
        if (pm.keys[s] != UINT64_MAX && pm.vals[s] == 1) {
            out[(uint32_t)(pm.keys[s] >> 32)] = 1;
            out[(uint32_t)pm.keys[s]] = 1;
        }
    pm_free(&pm);
    return out;
}

void mesh_merge_vertex_normals(const Mesh* m, vec3* out) {
    for (uint32_t v = 0; v < m->vert_count; v++) out[v] = v3(0, 0, 0);
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        vec3 nn = v3(0, 0, 0); // Newell: its length is twice the area
        for (uint32_t i = 0; i < n; i++) {
            vec3 a = m->co[m->loops[s + i]], b = m->co[m->loops[s + (i + 1) % n]];
            nn.x += (a.y - b.y) * (a.z + b.z);
            nn.y += (a.z - b.z) * (a.x + b.x);
            nn.z += (a.x - b.x) * (a.y + b.y);
        }
        for (uint32_t i = 0; i < n; i++) out[m->loops[s + i]] = v3_add(out[m->loops[s + i]], nn);
    }
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float l = sqrtf(v3_dot(out[v], out[v]));
        out[v] = l > 0.0f ? v3_scale(out[v], 1.0f / l) : v3(0, 0, 1);
    }
}

bool merge_vertex_set_seams(MergeVertexSet* vs, const Mesh* m, const uint32_t* part, const MergeSeamOptions* opt) {
    memset(vs, 0, sizeof *vs);
    uint32_t nv = m->vert_count;
    uint8_t* bound = opt->boundary_only ? mesh_boundary_verts(m) : NULL;
    if (opt->boundary_only && !bound) return false;
    vs->index = malloc(sizeof *vs->index * (nv ? nv : 1));
    if (!vs->index) {
        free(bound);
        return false;
    }
    for (uint32_t v = 0; v < nv; v++)
        if (!bound || bound[v]) vs->index[vs->pts.count++] = v;
    free(bound);
    uint32_t n = vs->pts.count;
    vs->pts.co = m->co;
    vs->pts.index = vs->index;
    if (opt->between_parts && part) {
        vs->group = malloc(sizeof *vs->group * (n ? n : 1));
        if (!vs->group) return false;
        for (uint32_t i = 0; i < n; i++) vs->group[i] = part[vs->index[i]];
        vs->pts.group = vs->group;
    }
    if (opt->max_angle < (float)TL_PI - 1e-4f) {
        vec3* vn = malloc(sizeof *vn * (nv ? nv : 1));
        vs->normal = malloc(sizeof *vs->normal * (n ? n : 1));
        if (!vn || !vs->normal) {
            free(vn);
            return false;
        }
        mesh_merge_vertex_normals(m, vn);
        for (uint32_t i = 0; i < n; i++) vs->normal[i] = vn[vs->index[i]];
        free(vn);
        vs->pts.normal = vs->normal;
        vs->pts.max_angle_cos = cosf(opt->max_angle);
    }
    return true;
}

uint32_t mesh_merge_seams_plan(const Mesh* m, const uint32_t* part, const MergeSeamOptions* opt, MergeFinder* finder,
                               uint32_t* target, vec3* final_co) {
    MergeVertexSet vs;
    MergeFinder* own = finder ? NULL : merge_finder_new(1.0f);
    uint32_t merged = 0;
    if ((finder || own) && merge_vertex_set_seams(&vs, m, part, opt)) {
        merged = merge_vertex_set_solve(&vs, m, finder ? finder : own, opt->dist, MERGE_ORDER_INDEX, opt->center, target,
                                        final_co);
        if (finder) merge_finder_reset(finder);
    } else {
        for (uint32_t v = 0; v < m->vert_count; v++) target[v] = v;
    }
    merge_vertex_set_free(&vs);
    merge_finder_free(own);
    return merged;
}

uint32_t mesh_merge_seams(Mesh* m, const uint32_t* part, const MergeSeamOptions* opt, MergeStats* st) {
    uint32_t nv = m->vert_count;
    uint32_t* tgt = malloc(sizeof *tgt * (nv ? nv : 1));
    vec3* fin = malloc(sizeof *fin * (nv ? nv : 1));
    uint32_t merged = 0;
    if (st) memset(st, 0, sizeof *st);
    if (tgt && fin) {
        merged = mesh_merge_seams_plan(m, part, opt, NULL, tgt, fin);
        MergeWeldOptions w = opt->weld;
        if (w.uv == MERGE_UV_AVERAGE) w.uv = MERGE_UV_KEEP;
        if (merged && !mesh_weld(m, tgt, fin, &w, st)) merged = 0;
    }
    free(tgt);
    free(fin);
    return merged;
}

bool scene_join_objects(Scene* s, const MergeSeamOptions* weld, MergeJoinResult* r) {
    memset(r, 0, sizeof *r);
    if (s->active < 0 || s->active >= s->object_count) return false;
    Object* act = &s->objects[s->active];
    if (act->type != OBJ_MESH || act->mesh < 0) return false;
    Mesh* dst = &s->meshes[act->mesh];
    scene_update_world(s);
    mat4 inv;
    if (!mat4_inverse(object_matrix(act), &inv)) return false;
    int n = s->object_count, joined = 0, active_index = s->active;
    uint32_t* part = NULL;
    uint32_t part_cap = 0;
    // the active's vertices are part 0, each joined object's the next
    if (weld) {
        part_cap = dst->vert_count;
        part = calloc(part_cap ? part_cap : 1, sizeof *part);
        if (!part) return false;
    }
    bool* joins = calloc((size_t)(n ? n : 1), sizeof *joins);
    if (!joins) {
        free(part);
        return false;
    }
    for (int i = 0; i < n; i++) {
        Object* o = &s->objects[i];
        if (i == active_index || !o->selected || o->type != OBJ_MESH || o->mesh < 0) continue;
        joins[i] = true;
        if (o->mesh == act->mesh) continue; // the same mesh: only the object goes
        const Mesh* src = &s->meshes[o->mesh];
        // material slots: the active's, then the missing ones (an object without materials brings an empty slot)
        uint16_t map[TL_MAX_SLOTS];
        int srcn = o->slot_count > 0 ? o->slot_count : 1;
        for (int k = 0; k < srcn && k < TL_MAX_SLOTS; k++) {
            int mat = o->slot_count > 0 ? o->mat_slots[k] : -1, found = -1;
            for (int q = 0; q < act->slot_count && found < 0; q++)
                if (act->mat_slots[q] == mat) found = q;
            if (found < 0 && act->slot_count < TL_MAX_SLOTS) {
                act->mat_slots[act->slot_count] = mat;
                found = act->slot_count++;
            }
            map[k] = (uint16_t)(found < 0 ? 0 : found);
        }
        mat4 xf = mat4_mul(inv, object_matrix(o));
        uint32_t before = dst->vert_count;
        if (!mesh_join_append(dst, src, xf, map, srcn < TL_MAX_SLOTS ? srcn : TL_MAX_SLOTS)) continue;
        joined++;
        if (part) {
            uint32_t* np = realloc(part, sizeof *np * (dst->vert_count ? dst->vert_count : 1));
            if (np) {
                part = np;
                for (uint32_t v = before; v < dst->vert_count; v++) part[v] = (uint32_t)joined;
            }
        }
    }
    int candidates = 0;
    for (int i = 0; i < n; i++) candidates += joins[i];
    if (!candidates) { // nothing else selected to join
        free(part);
        free(joins);
        return false;
    }
    mesh_rebuild(dst);
    if (weld && part && joined) r->welded = mesh_merge_seams(dst, part, weld, NULL);
    free(part);
    // children of the joined objects go under the active (keeping their place), then the joined objects are removed
    for (int i = 0; i < n; i++) {
        Object* o = &s->objects[i];
        if (joins[i] || i == active_index || o->parent < 0 || o->parent >= n || !joins[o->parent]) continue;
        mat4 world = object_matrix(o), pinv;
        o->parent = active_index;
        o->parent_type = PARENT_OBJECT;
        o->parent_inv = mat4_inverse(object_matrix(&s->objects[active_index]), &pinv) ? pinv : mat4_identity();
        o->parent_mat = mat4_mul(object_matrix(&s->objects[active_index]), o->parent_inv);
        object_set_world_matrix(o, world);
    }
    int njoin = 0;
    for (int i = 0; i < n; i++) {
        s->objects[i].selected = joins[i];
        njoin += joins[i];
    }
    char active_name[TL_NAME_LEN];
    memcpy(active_name, s->objects[active_index].name, sizeof active_name);
    if (njoin) {
        r->freed = malloc(sizeof *r->freed * (size_t)njoin);
        if (r->freed) r->freed_count = scene_delete_selected(s, r->freed, njoin);
    }
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, active_name) == 0) {
            s->active = i;
            s->objects[i].selected = true;
        }
    scene_update_world(s);
    free(joins);
    r->joined = njoin;
    return njoin > 0;
}

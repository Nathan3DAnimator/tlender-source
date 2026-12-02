// Partial updates of huge meshes: the faces around each vertex, refreshing only what some moved vertices touch, and
// the bitmaps of what the renderer has to upload again (see mesh.h).
#include "mesh.h"
#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _MSC_VER
#include <intrin.h>
#endif

#define PART_CHUNK 4096     // items per pool task
#define PART_PARALLEL 32768 // below this, one thread

// The adjacency plus the scratch of the partial updates (bitmaps of the faces and fans touched, the normals of the
// faces recomputed), kept with it.
typedef struct MeshPartial {
    MeshAdjacency adj;
    bool packed;   // face_start[f] is the sum of the sizes before f: render vertex = loop (as mesh_rebuild writes them)
    uint64_t* fbits; // faces touched
    uint64_t* kbits; // fans touched
    uint32_t kwords; // kbits' size
    vec3* fn;        // normals of the touched faces
} MeshPartial;

static volatile int32_t g_topo_stamp = 0;

uint32_t mesh_new_topo_stamp(void) { return (uint32_t)tl_atomic_add(&g_topo_stamp, 1); }

static void* part_alloc(size_t n, size_t elem, bool zero) {
    void* p = zero ? calloc(n ? n : 1, elem) : malloc((n ? n : 1) * elem);
    return p;
}

static void partial_free(MeshPartial* p) {
    if (!p) return;
    free(p->adj.start);
    free(p->adj.face);
    free(p->fbits);
    free(p->kbits);
    free(p->fn);
    free(p);
}

void mesh_partial_free(Mesh* m) {
    partial_free((MeshPartial*)m->adj);
    m->adj = NULL;
    if (m->dirty) {
        free(m->dirty->loops);
        free(m->dirty->verts);
        free(m->dirty->faces);
        free(m->dirty);
        m->dirty = NULL;
    }
}

// --- adjacency ---

typedef struct AdjJob {
    const Mesh* m;
    uint32_t* start; // counts, then (atomically) the next free slot of each vertex
    uint32_t* face;
    uint32_t* fill;
} AdjJob;

static void adj_count(void* arg, int c) {
    AdjJob* j = arg;
    const Mesh* m = j->m;
    uint32_t l0 = (uint32_t)c * PART_CHUNK * 4, l1 = l0 + PART_CHUNK * 4 < m->loop_count ? l0 + PART_CHUNK * 4 : m->loop_count;
    for (uint32_t l = l0; l < l1; l++) tl_atomic_add((volatile int32_t*)&j->start[m->loops[l] + 1], 1);
}

// Faces in chunks: every face's corners go to their vertices' lists (in the threads' order; adj_sort puts each list
// back in face order, as the serial fill makes it: mod_vertex_normals sums in that order).
static void adj_fill(void* arg, int c) {
    AdjJob* j = arg;
    const Mesh* m = j->m;
    uint32_t f0 = (uint32_t)c * PART_CHUNK, f1 = f0 + PART_CHUNK < m->face_count ? f0 + PART_CHUNK : m->face_count;
    for (uint32_t f = f0; f < f1; f++)
        for (uint32_t i = 0, s = m->face_start[f]; i < m->face_size[f]; i++) {
            uint32_t v = m->loops[s + i];
            uint32_t at = (uint32_t)tl_atomic_add((volatile int32_t*)&j->fill[v], 1) - 1;
            j->face[at] = f;
        }
}

// Each vertex's list in face order (insertion sort: a few faces per vertex)
static void adj_sort(void* arg, int c) {
    AdjJob* j = arg;
    uint32_t V = j->m->vert_count, v0 = (uint32_t)c * PART_CHUNK, v1 = v0 + PART_CHUNK < V ? v0 + PART_CHUNK : V;
    for (uint32_t v = v0; v < v1; v++)
        for (uint32_t a = j->start[v] + 1; a < j->start[v + 1]; a++) {
            uint32_t f = j->face[a], b = a;
            for (; b > j->start[v] && j->face[b - 1] > f; b--) j->face[b] = j->face[b - 1];
            j->face[b] = f;
        }
}

// The lists of a mesh into a (start and face allocated here); false without memory (a left empty).
static bool adj_build(const Mesh* m, MeshAdjacency* a) {
    memset(a, 0, sizeof *a);
    uint32_t V = m->vert_count, F = m->face_count, L = m->loop_count;
    a->start = part_alloc((size_t)V + 1, sizeof(uint32_t), true);
    a->face = part_alloc(L, sizeof(uint32_t), false);
    uint32_t* fill = part_alloc(V, sizeof(uint32_t), false);
    if (!a->start || !a->face || !fill) {
        free(fill);
        free(a->start);
        free(a->face);
        memset(a, 0, sizeof *a);
        return false;
    }
    AdjJob j = { m, a->start, a->face, fill };
    bool par = L > PART_PARALLEL && tl_pool_threads() > 1;
    if (par) {
        tl_parallel_for((int)((L + PART_CHUNK * 4 - 1) / (PART_CHUNK * 4)), adj_count, &j);
    } else {
        for (uint32_t l = 0; l < L; l++) a->start[m->loops[l] + 1]++;
    }
    for (uint32_t v = 0; v < V; v++) a->start[v + 1] += a->start[v];
    memcpy(fill, a->start, sizeof *fill * V);
    if (par) {
        tl_parallel_for((int)((F + PART_CHUNK - 1) / PART_CHUNK), adj_fill, &j);
        tl_parallel_for((int)((V + PART_CHUNK - 1) / PART_CHUNK), adj_sort, &j);
    } else {
        for (uint32_t f = 0; f < F; f++)
            for (uint32_t i = 0, s = m->face_start[f]; i < m->face_size[f]; i++) a->face[fill[m->loops[s + i]]++] = f;
    }
    free(fill);
    a->topo = m->topo_stamp;
    a->verts = V;
    a->faces = F;
    a->loops = L;
    return true;
}

static bool adj_valid(const Mesh* m) {
    const MeshPartial* p = (const MeshPartial*)m->adj;
    return p && p->adj.topo == m->topo_stamp && p->adj.verts == m->vert_count && p->adj.faces == m->face_count &&
           p->adj.loops == m->loop_count;
}

const MeshAdjacency* mesh_adjacency_peek(const Mesh* m) { return adj_valid(m) ? &((const MeshPartial*)m->adj)->adj : NULL; }

bool mesh_adjacency_build(const Mesh* m, MeshAdjacency* out) { return adj_build(m, out); }

void mesh_adjacency_release(MeshAdjacency* a) {
    free(a->start);
    free(a->face);
    memset(a, 0, sizeof *a);
}

const MeshAdjacency* mesh_adjacency(Mesh* m) {
    if (adj_valid(m)) return &((MeshPartial*)m->adj)->adj;
    partial_free((MeshPartial*)m->adj);
    m->adj = NULL;
    MeshPartial* p = calloc(1, sizeof *p);
    if (!p) return NULL;
    if (!adj_build(m, &p->adj)) {
        partial_free(p);
        return NULL;
    }
    p->packed = true;
    for (uint32_t f = 0, at = 0; f < m->face_count; f++) {
        if (m->face_start[f] != at) p->packed = false;
        at += m->face_size[f];
    }
    m->adj = (struct MeshAdjacency*)p;
    return &p->adj;
}

// --- dirty bitmaps ---

static bool bits_size(uint64_t** bits, uint32_t* have, uint32_t want) {
    if (*bits && *have == want) return true;
    free(*bits);
    *bits = part_alloc(((size_t)want + 63) / 64, sizeof(uint64_t), true);
    *have = *bits ? want : 0;
    return *bits != NULL;
}

static MeshDirty* dirty_for(Mesh* m) {
    if (!m->dirty) m->dirty = calloc(1, sizeof *m->dirty);
    MeshDirty* d = m->dirty;
    if (!d) return NULL;
    if (!bits_size(&d->loops, &d->nloops, m->loop_count) || !bits_size(&d->verts, &d->nverts, m->vert_count) ||
        !bits_size(&d->faces, &d->nfaces, m->face_count))
        return NULL;
    return d;
}

void mesh_dirty_clear(Mesh* m) {
    m->gpu_partial_dirty = false;
    MeshDirty* d = m->dirty;
    if (!d) return;
    if (d->loops) memset(d->loops, 0, sizeof(uint64_t) * (((size_t)d->nloops + 63) / 64));
    if (d->verts) memset(d->verts, 0, sizeof(uint64_t) * (((size_t)d->nverts + 63) / 64));
    if (d->faces) memset(d->faces, 0, sizeof(uint64_t) * (((size_t)d->nfaces + 63) / 64));
}

static inline uint32_t ctz64(uint64_t b) {
#ifdef _MSC_VER
    unsigned long i;
    _BitScanForward64(&i, b);
    return (uint32_t)i;
#else
    return (uint32_t)__builtin_ctzll(b);
#endif
}

uint32_t mesh_dirty_ranges(const uint64_t* bits, uint32_t nbits, uint32_t gap, uint32_t (*out)[2], uint32_t cap) {
    uint32_t n = 0, words = (nbits + 63) / 64, first = 0, last = 0;
    bool open = false;
    for (uint32_t w = 0; w < words; w++) {
        uint64_t b = bits[w];
        while (b) { // each run of set bits in the word
            uint32_t tz = ctz64(b);
            uint64_t rest = ~(b >> tz);
            uint32_t ones = rest ? ctz64(rest) : 64 - tz;
            if (tz + ones >= 64) b = 0;
            else b &= ~((((uint64_t)1 << ones) - 1) << tz);
            uint32_t i = w * 64 + tz, end = i + ones;
            if (open && i <= last + gap) {
                last = end;
                continue;
            }
            if (open) {
                if (n < cap) out[n][0] = first, out[n][1] = last;
                n++;
            }
            first = i, last = end, open = true;
        }
    }
    if (open) {
        if (n < cap) out[n][0] = first, out[n][1] = last < nbits ? last : nbits;
        n++;
    }
    return n > cap ? cap + 1 : n;
}

// --- the partial update ---

typedef struct PartialJob {
    Mesh* m;
    MeshPartial* p;
    MeshDirty* d;
    const uint32_t* verts;
    uint32_t count;
    bool smooth;
    vec3 (*bounds)[2];
} PartialJob;

static inline void bit_set_atomic(uint64_t* bits, uint32_t i) {
    uint64_t b = (uint64_t)1 << (i & 63);
    if (!(bits[i >> 6] & b)) tl_atomic_or64((volatile uint64_t*)&bits[i >> 6], b);
}

static inline bool bit_get(const uint64_t* bits, uint32_t i) { return (bits[i >> 6] >> (i & 63)) & 1; }

// The faces of the moved vertices, and the vertices themselves for the overlay.
static void part_mark(void* arg, int c) {
    PartialJob* j = arg;
    const MeshAdjacency* a = &j->p->adj;
    uint32_t i0 = (uint32_t)c * PART_CHUNK, i1 = i0 + PART_CHUNK < j->count ? i0 + PART_CHUNK : j->count;
    for (uint32_t i = i0; i < i1; i++) {
        uint32_t v = j->verts[i];
        if (v >= a->verts) continue;
        bit_set_atomic(j->d->verts, v);
        for (uint32_t k = a->start[v]; k < a->start[v + 1]; k++) bit_set_atomic(j->p->fbits, a->face[k]);
    }
}

// Each touched face: its normal, its render vertices (positions, the flat normal), the fans of its corners.
static void part_faces(void* arg, int c) {
    PartialJob* j = arg;
    Mesh* m = j->m;
    uint32_t words = (m->face_count + 63) / 64;
    uint32_t w0 = (uint32_t)c * (PART_CHUNK / 64), w1 = w0 + PART_CHUNK / 64 < words ? w0 + PART_CHUNK / 64 : words;
    for (uint32_t w = w0; w < w1; w++) {
        uint64_t b = j->p->fbits[w];
        j->d->faces[w] |= b; // this task owns the word
        while (b) {
            uint32_t f = w * 64 + ctz64(b);
            b &= b - 1;
            uint32_t s = m->face_start[f], n = m->face_size[f];
            vec3 nrm = mesh_face_normal(m, f);
            j->p->fn[f] = nrm;
            for (uint32_t i = 0; i < n; i++) {
                vec3 p = m->co[m->loops[s + i]];
                MeshVertex v = { { p.x, p.y, p.z }, { nrm.x, nrm.y, nrm.z } };
                m->rverts[s + i] = v;
                bit_set_atomic(j->d->loops, s + i);
                if (j->smooth && m->corner_fan[s + i] != UINT32_MAX) bit_set_atomic(j->p->kbits, m->corner_fan[s + i]);
            }
        }
    }
}

// Each touched fan: its normal from the faces around (as positions_fans in mesh.c), into its corners.
static void part_fans(void* arg, int c) {
    PartialJob* j = arg;
    Mesh* m = j->m;
    uint32_t words = j->p->kwords;
    uint32_t w0 = (uint32_t)c * (PART_CHUNK / 64), w1 = w0 + PART_CHUNK / 64 < words ? w0 + PART_CHUNK / 64 : words;
    for (uint32_t w = w0; w < w1; w++) {
        uint64_t b = j->p->kbits[w];
        while (b) {
            uint32_t k = w * 64 + ctz64(b);
            b &= b - 1;
            vec3 sum = v3(0, 0, 0);
            for (uint32_t i = m->fan_start[k]; i < m->fan_start[k + 1]; i++) {
                uint32_t l = m->fan_corners[i], f = m->corner_face[l], s = m->face_start[f], n = m->face_size[f];
                uint32_t at = l - s;
                vec3 p = m->co[m->loops[l]];
                vec3 e1 = v3_norm(v3_sub(m->co[m->loops[s + (at + n - 1) % n]], p));
                vec3 e2 = v3_norm(v3_sub(m->co[m->loops[s + (at + 1) % n]], p));
                float wgt = mesh_acos_approx(v3_dot(e1, e2));
                vec3 fnrm = bit_get(j->p->fbits, f) ? j->p->fn[f] : mesh_face_normal(m, f);
                sum = v3_add(sum, v3_scale(fnrm, wgt));
            }
            vec3 nn = v3_norm(sum);
            if (nn.x == 0.0f && nn.y == 0.0f && nn.z == 0.0f) continue; // the corners keep their face's normal
            for (uint32_t i = m->fan_start[k]; i < m->fan_start[k + 1]; i++) {
                uint32_t l = m->fan_corners[i];
                m->rverts[l].nrm[0] = nn.x;
                m->rverts[l].nrm[1] = nn.y;
                m->rverts[l].nrm[2] = nn.z;
                bit_set_atomic(j->d->loops, l);
            }
        }
    }
}

static void part_bounds(void* arg, int c) {
    PartialJob* j = arg;
    const Mesh* m = j->m;
    uint32_t v0 = (uint32_t)c * PART_CHUNK * 4, v1 = v0 + PART_CHUNK * 4 < m->vert_count ? v0 + PART_CHUNK * 4 : m->vert_count;
    vec3 lo = m->co[v0], hi = lo;
    for (uint32_t i = v0 + 1; i < v1; i++) {
        vec3 p = m->co[i];
        lo.x = p.x < lo.x ? p.x : lo.x, lo.y = p.y < lo.y ? p.y : lo.y, lo.z = p.z < lo.z ? p.z : lo.z;
        hi.x = p.x > hi.x ? p.x : hi.x, hi.y = p.y > hi.y ? p.y : hi.y, hi.z = p.z > hi.z ? p.z : hi.z;
    }
    j->bounds[c][0] = lo;
    j->bounds[c][1] = hi;
}

static void run(bool par, int tasks, void (*fn)(void*, int), void* arg) {
    if (par) tl_parallel_for(tasks, fn, arg);
    else for (int c = 0; c < tasks; c++) fn(arg, c);
}

void mesh_update_positions_verts(Mesh* m, const uint32_t* verts, uint32_t count) {
    if (!count) return;
    bool smooth = m->normals_domain != MESH_NORMALS_FACE && m->corner_face && m->fan_start;
    if ((uint64_t)count * 2 > m->vert_count || m->wn.on || (m->auto_smooth && m->normals_domain == MESH_NORMALS_CORNER) ||
        m->rvert_count != m->loop_count || !m->rverts || (m->normals_domain != MESH_NORMALS_FACE && !smooth)) {
        mesh_update_positions(m);
        return;
    }
    const MeshAdjacency* a = mesh_adjacency(m);
    MeshPartial* p = (MeshPartial*)m->adj;
    MeshDirty* d = a ? dirty_for(m) : NULL;
    uint32_t fwords = (m->face_count + 63) / 64, kwords = smooth ? (m->fan_count + 63) / 64 : 0;
    if (a && p->packed && !p->fbits) p->fbits = part_alloc(fwords, sizeof(uint64_t), true);
    if (a && p->packed && !p->fn) p->fn = part_alloc(m->face_count, sizeof(vec3), false);
    if (a && p->packed && smooth && p->kwords != kwords) {
        free(p->kbits);
        p->kbits = part_alloc(kwords, sizeof(uint64_t), true);
        p->kwords = p->kbits ? kwords : 0;
    }
    if (!d || !p->packed || !p->fbits || !p->fn || (smooth && !p->kbits)) {
        mesh_update_positions(m);
        return;
    }
    int vchunks = (int)((m->vert_count + PART_CHUNK * 4 - 1) / (PART_CHUNK * 4));
    vec3 bounds_buf[64][2];
    vec3 (*bounds)[2] = vchunks <= 64 ? bounds_buf : malloc(sizeof *bounds * (size_t)vchunks);
    if (!bounds) {
        mesh_update_positions(m);
        return;
    }
    PartialJob j = { m, p, d, verts, count, smooth, bounds };
    bool par = tl_pool_threads() > 1;
    run(par && count > PART_PARALLEL / 8, (int)((count + PART_CHUNK - 1) / PART_CHUNK), part_mark, &j);
    run(par && m->face_count > PART_PARALLEL, (int)((fwords + PART_CHUNK / 64 - 1) / (PART_CHUNK / 64)), part_faces, &j);
    if (smooth) run(par && m->fan_count > PART_PARALLEL, (int)((kwords + PART_CHUNK / 64 - 1) / (PART_CHUNK / 64)), part_fans, &j);
    run(par && m->vert_count > PART_PARALLEL, vchunks, part_bounds, &j);
    if (m->vert_count) {
        m->bmin = bounds[0][0];
        m->bmax = bounds[0][1];
        for (int c = 1; c < vchunks; c++) {
            m->bmin = v3_min(m->bmin, bounds[c][0]);
            m->bmax = v3_max(m->bmax, bounds[c][1]);
        }
    }
    if (bounds != bounds_buf) free(bounds);
    memset(p->fbits, 0, sizeof(uint64_t) * fwords);
    if (smooth) memset(p->kbits, 0, sizeof(uint64_t) * kwords);
    m->revision++;
    m->gpu_partial_dirty = true;
}

// --- selection counts (the status bar asks every frame) ---

typedef struct CountJob {
    const Mesh* m;
    uint32_t* counts; // [tasks][3]
} CountJob;

static void count_task(void* arg, int c) {
    CountJob* j = arg;
    const Mesh* m = j->m;
    uint32_t nv = 0, ne = 0, nf = 0, a, b;
    a = (uint32_t)c * PART_CHUNK * 16, b = a + PART_CHUNK * 16;
    for (uint32_t i = a; i < b && i < m->vert_count; i++) nv += m->vsel[i] ? 1 : 0;
    for (uint32_t e = a; e < b && e < m->edge_count; e++) ne += mesh_edge_selected(m, e) ? 1 : 0;
    for (uint32_t f = a; f < b && f < m->face_count; f++) nf += mesh_face_selected(m, f) ? 1 : 0;
    j->counts[c * 3] = nv, j->counts[c * 3 + 1] = ne, j->counts[c * 3 + 2] = nf;
}

void mesh_selection_counts(const Mesh* m, uint32_t* verts, uint32_t* edges, uint32_t* faces) {
    static const Mesh* last_mesh;
    static uint64_t last_key;
    static uint32_t last[3];
    // Key: the topology and a hash of the selection (8 bytes at a time: fast next to counting the faces)
    uint64_t h = 1469598103934665603ull ^ m->topo_stamp;
    h = (h ^ m->vert_count) * 1099511628211ull;
    h = (h ^ m->edge_count) * 1099511628211ull;
    h = (h ^ m->face_count) * 1099511628211ull;
    const uint8_t* s = (const uint8_t*)m->vsel;
    uint32_t i = 0;
    for (; i + 8 <= m->vert_count; i += 8) {
        uint64_t w;
        memcpy(&w, s + i, 8);
        h = (h ^ w) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
    }
    for (; i < m->vert_count; i++) h = (h ^ s[i]) * 1099511628211ull;
    if (last_mesh != m || last_key != h) {
        uint32_t most = m->vert_count > m->edge_count ? m->vert_count : m->edge_count;
        most = m->face_count > most ? m->face_count : most;
        int tasks = (int)((most + PART_CHUNK * 16 - 1) / (PART_CHUNK * 16));
        uint32_t buf[3 * 64];
        CountJob j = { m, tasks <= 64 ? buf : malloc(sizeof(uint32_t) * 3 * (size_t)tasks) };
        last[0] = last[1] = last[2] = 0;
        if (j.counts) {
            run(tasks > 1 && tl_pool_threads() > 1, tasks, count_task, &j);
            for (int c = 0; c < tasks; c++) last[0] += j.counts[c * 3], last[1] += j.counts[c * 3 + 1], last[2] += j.counts[c * 3 + 2];
            if (j.counts != buf) free(j.counts);
        }
        last_mesh = m;
        last_key = h;
    }
    *verts = last[0], *edges = last[1], *faces = last[2];
}

// Cycles' attr_create_pointiness (blender/mesh.cpp), step by step.
#include "mesh_pointiness.h"

#include "mesh.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// A table size (a power of two) for n keys at most half full.
static size_t table_size(size_t n) {
    size_t s = 16;
    while (s < n * 2) s *= 2;
    return s;
}

static uint64_t mix64(uint64_t k) {
    k ^= k >> 33;
    k *= 0xff51afd7ed558ccdull;
    k ^= k >> 33;
    k *= 0xc4ceb9fe1a85ec53ull;
    return k ^ (k >> 33);
}

// orig[v]: the first vertex at v's exact position (-0 and 0 are the same place).
static bool weld(const Mesh* m, uint32_t* orig) {
    size_t size = table_size(m->vert_count);
    uint32_t* table = calloc(size, sizeof *table); // vertex + 1
    if (!table) return false;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float p[3] = { m->co[v].x + 0.0f, m->co[v].y + 0.0f, m->co[v].z + 0.0f };
        uint32_t b[3];
        memcpy(b, p, sizeof b);
        uint64_t h = mix64(mix64((uint64_t)b[0] << 32 | b[1]) ^ b[2]);
        size_t at = (size_t)h & (size - 1);
        orig[v] = v;
        for (; table[at]; at = (at + 1) & (size - 1)) {
            vec3 q = m->co[table[at] - 1];
            if (q.x == p[0] && q.y == p[1] && q.z == p[2]) {
                orig[v] = table[at] - 1;
                break;
            }
        }
        if (!table[at]) table[at] = v + 1;
    }
    free(table);
    return true;
}

typedef struct EdgeSet {
    uint64_t* table; // (low << 32 | high) + 1
    size_t size;
    uint32_t (*e)[2]; // the unique edges, in the order first seen
    uint32_t n;
} EdgeSet;

static void edge_add(EdgeSet* s, uint32_t a, uint32_t b) {
    uint32_t lo = a < b ? a : b, hi = a < b ? b : a;
    uint64_t key = ((uint64_t)lo << 32 | hi) + 1;
    size_t at = (size_t)mix64(key) & (s->size - 1);
    for (; s->table[at]; at = (at + 1) & (s->size - 1))
        if (s->table[at] == key) return;
    s->table[at] = key;
    s->e[s->n][0] = a;
    s->e[s->n][1] = b;
    s->n++;
}

// Blender's vertex normals (each face's normal weighted by its corner angle), summed over the welded vertices into
// nrm[orig] and normalized; a vertex on no face takes its position's direction, as Blender.
static bool vertex_normals(const Mesh* m, const uint32_t* orig, vec3* nrm) {
    vec3* vn = calloc(m->vert_count, sizeof *vn);
    uint8_t* on_face = calloc(m->vert_count, 1);
    if (!vn || !on_face) {
        free(vn);
        free(on_face);
        return false;
    }
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        vec3 fn = v3(0, 0, 0);
        for (uint32_t i = 0; i < n; i++) { // Newell
            vec3 a = m->co[m->loops[s + i]], b = m->co[m->loops[s + (i + 1) % n]];
            fn.x += (a.y - b.y) * (a.z + b.z);
            fn.y += (a.z - b.z) * (a.x + b.x);
            fn.z += (a.x - b.x) * (a.y + b.y);
        }
        fn = v3_norm(fn);
        for (uint32_t i = 0; i < n; i++) {
            uint32_t v = m->loops[s + i];
            vec3 prev = v3_norm(v3_sub(m->co[m->loops[s + (i + n - 1) % n]], m->co[v]));
            vec3 next = v3_norm(v3_sub(m->co[m->loops[s + (i + 1) % n]], m->co[v]));
            float d = v3_dot(prev, next);
            float angle = acosf(d < -1.0f ? -1.0f : d > 1.0f ? 1.0f : d);
            vn[v] = v3_add(vn[v], v3_scale(fn, angle));
            on_face[v] = 1;
        }
    }
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 one = v3_norm(on_face[v] ? vn[v] : m->co[v]);
        nrm[orig[v]] = v3_add(nrm[orig[v]], one);
    }
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (orig[v] == v) nrm[v] = v3_norm(nrm[v]);
    free(vn);
    free(on_face);
    return true;
}

bool mesh_pointiness(const struct Mesh* m, float* out) {
    uint32_t nv = m->vert_count;
    for (uint32_t v = 0; v < nv; v++) out[v] = 0.5f;
    if (!nv) return true;
    size_t max_edges = (size_t)m->loose_count;
    for (uint32_t f = 0; f < m->face_count; f++) max_edges += m->face_size[f];
    EdgeSet es = { 0 };
    es.size = table_size(max_edges);
    es.table = calloc(es.size, sizeof *es.table);
    es.e = malloc(sizeof *es.e * (max_edges ? max_edges : 1));
    uint32_t* orig = malloc(sizeof *orig * nv);
    vec3* nrm = calloc(nv, sizeof *nrm);
    vec3* acc = calloc(nv, sizeof *acc);
    uint32_t* count = calloc(nv, sizeof *count);
    float* raw = calloc(nv, sizeof *raw);
    float* sum = calloc(nv, sizeof *sum);
    bool ok = es.table && es.e && orig && nrm && acc && count && raw && sum && weld(m, orig) && vertex_normals(m, orig, nrm);
    if (ok) {
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t s = m->face_start[f], n = m->face_size[f];
            for (uint32_t i = 0; i < n; i++) edge_add(&es, orig[m->loops[s + i]], orig[m->loops[s + (i + 1) % n]]);
        }
        for (uint32_t i = 0; i < m->loose_count; i++) edge_add(&es, orig[m->loose[i][0]], orig[m->loose[i][1]]);
        // the angle between the normal and the mean direction of the edges
        for (uint32_t i = 0; i < es.n; i++) {
            uint32_t a = es.e[i][0], b = es.e[i][1];
            vec3 d = v3_norm(v3_sub(m->co[b], m->co[a]));
            acc[a] = v3_add(acc[a], d);
            acc[b] = v3_sub(acc[b], d);
            count[a]++;
            count[b]++;
        }
        for (uint32_t v = 0; v < nv; v++) {
            if (orig[v] != v || !count[v]) continue;
            float d = v3_dot(nrm[v], v3_scale(acc[v], 1.0f / (float)count[v]));
            raw[v] = acosf(d < -1.0f ? -1.0f : d > 1.0f ? 1.0f : d) / TL_PI;
        }
        // blurred over the neighbors (about the second ring)
        memcpy(sum, raw, sizeof *sum * nv);
        for (uint32_t i = 0; i < es.n; i++) {
            uint32_t a = es.e[i][0], b = es.e[i][1];
            sum[a] += raw[b];
            sum[b] += raw[a];
        }
        for (uint32_t v = 0; v < nv; v++) out[v] = sum[orig[v]] / (float)(count[orig[v]] + 1);
    }
    free(es.table);
    free(es.e);
    free(orig);
    free(nrm);
    free(acc);
    free(count);
    free(raw);
    free(sum);
    return ok;
}

// The measures of a mesh for the MCP tools (mcp_mesh.h).
#include "mcp_mesh.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct EdgeUse {
    uint64_t key;  // (low vertex << 32) | high vertex
    uint32_t edge; // the index Edit Mode gives it
    uint32_t faces;
    int walk;      // +1 per face walking low -> high, -1 the other way
} EdgeUse;

static uint64_t measure_key(uint32_t a, uint32_t b) { return a < b ? (uint64_t)a << 32 | b : (uint64_t)b << 32 | a; }

static int cmp_edge_use(const void* a, const void* b) {
    uint64_t x = ((const EdgeUse*)a)->key, y = ((const EdgeUse*)b)->key;
    return x < y ? -1 : x > y;
}

static void note(uint32_t* list, uint32_t* count, uint32_t value) {
    if (*count < MCP_WARN_LIST_MAX) list[*count] = value;
    (*count)++;
}

static vec3 placed(const Mesh* m, const mat4* xf, uint32_t v) { return xf ? mat4_mul_point(*xf, m->co[v]) : m->co[v]; }

bool mcp_mesh_measure(const Mesh* m, const mat4* xf, McpMeshMeasure* out) {
    memset(out, 0, sizeof *out);
    uint32_t most = 3;
    for (uint32_t f = 0; f < m->face_count; f++)
        if (m->face_size[f] > most) most = m->face_size[f];
    EdgeUse* e = malloc(sizeof *e * (m->edge_count ? m->edge_count : 1));
    uint8_t* used = calloc(m->vert_count ? m->vert_count : 1, 1);
    uint32_t* tri = malloc(sizeof *tri * 3 * (size_t)(most - 2));
    if (!e || !used || !tri) {
        free(e);
        free(used);
        free(tri);
        return false;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 p = placed(m, xf, v);
        out->bmin = v ? v3_min(out->bmin, p) : p;
        out->bmax = v ? v3_max(out->bmax, p) : p;
    }
    for (uint32_t i = 0; i < m->edge_count; i++) e[i] = (EdgeUse){ measure_key(m->edges[i][0], m->edges[i][1]), i, 0, 0 };
    qsort(e, m->edge_count, sizeof *e, cmp_edge_use);
    // the volume's tetrahedra from the box's center: far from the origin the terms would cancel each other
    vec3 mid = v3_scale(v3_add(out->bmin, out->bmax), 0.5f);
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) {
            uint32_t a = m->loops[s + i], b = m->loops[s + (i + 1) % n];
            used[a] = 1;
            EdgeUse want = { measure_key(a, b), 0, 0, 0 };
            EdgeUse* hit = m->edge_count ? bsearch(&want, e, m->edge_count, sizeof *e, cmp_edge_use) : NULL;
            if (hit) {
                hit->faces++;
                hit->walk += a < b ? 1 : -1;
            }
        }
        mesh_face_triangles(m, f, 0, tri);
        double face_area = 0.0;
        for (uint32_t t = 0; t < n - 2; t++) {
            vec3 p[3];
            for (int k = 0; k < 3; k++) p[k] = v3_sub(placed(m, xf, m->loops[s + tri[3 * t + k]]), mid);
            double ax = (double)p[1].x - p[0].x, ay = (double)p[1].y - p[0].y, az = (double)p[1].z - p[0].z;
            double bx = (double)p[2].x - p[0].x, by = (double)p[2].y - p[0].y, bz = (double)p[2].z - p[0].z;
            double cx = ay * bz - az * by, cy = az * bx - ax * bz, cz = ax * by - ay * bx;
            face_area += 0.5 * sqrt(cx * cx + cy * cy + cz * cz);
            out->volume += (p[0].x * ((double)p[1].y * p[2].z - (double)p[1].z * p[2].y) +
                            p[0].y * ((double)p[1].z * p[2].x - (double)p[1].x * p[2].z) +
                            p[0].z * ((double)p[1].x * p[2].y - (double)p[1].y * p[2].x)) /
                           6.0;
        }
        out->area += face_area;
        if (face_area < 1e-12) out->degenerate_faces++;
    }
    // examples in edge order (e is sorted by key): mark per edge, then walk the edges
    uint8_t* kind = calloc(m->edge_count ? m->edge_count : 1, 1);
    if (!kind) {
        free(e);
        free(used);
        free(tri);
        return false;
    }
    for (uint32_t i = 0; i < m->edge_count; i++)
        kind[e[i].edge] = e[i].faces == 1 ? 1 : e[i].faces > 2 ? 2 : e[i].faces == 2 && (e[i].walk == 2 || e[i].walk == -2) ? 3 : 0;
    for (uint32_t i = 0; i < m->edge_count; i++) {
        if (kind[i] == 1) note(out->first_boundary, &out->boundary_edges, i);
        else if (kind[i] == 2) note(out->first_nonmanifold, &out->nonmanifold_edges, i);
        else if (kind[i] == 3) note(out->first_flipped, &out->flipped_edges, i);
    }
    free(kind);
    out->loose_edges = m->loose_count;
    for (uint32_t i = 0; i < m->loose_count; i++) used[m->loose[i][0]] = used[m->loose[i][1]] = 1;
    for (uint32_t v = 0; v < m->vert_count; v++) out->loose_verts += !used[v];
    out->closed = m->face_count && !out->boundary_edges && !out->nonmanifold_edges;
    free(e);
    free(used);
    free(tri);
    return true;
}

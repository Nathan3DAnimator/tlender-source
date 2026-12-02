// Tearing and cutting cloth, and internal springs (cloth_tear.h).
#include "cloth_tear.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_merge.h"

// --- The path ---

// Vertex -> its neighbors over the faces' edges (CSR). False without memory.
typedef struct VertGraph {
    uint32_t* start;
    uint32_t* nbr;
} VertGraph;

static void graph_free(VertGraph* g) {
    free(g->start);
    free(g->nbr);
    memset(g, 0, sizeof *g);
}

static bool graph_build(const Mesh* m, VertGraph* g) {
    memset(g, 0, sizeof *g);
    uint32_t n = m->vert_count;
    g->start = calloc((size_t)n + 2, sizeof *g->start);
    if (!g->start) return false;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        g->start[m->edges[e][0] + 2]++;
        g->start[m->edges[e][1] + 2]++;
    }
    for (uint32_t i = 0; i < n; i++) g->start[i + 2] += g->start[i + 1];
    g->nbr = malloc(sizeof *g->nbr * (size_t)(2 * m->edge_count + 1));
    if (!g->nbr) {
        graph_free(g);
        return false;
    }
    for (uint32_t e = 0; e < m->edge_count; e++) {
        uint32_t a = m->edges[e][0], b = m->edges[e][1];
        g->nbr[g->start[a + 1]++] = b;
        g->nbr[g->start[b + 1]++] = a;
    }
    return true; // start[v] .. start[v + 1] are v's neighbors
}

typedef struct EdgeList {
    uint32_t (*e)[2];
    int count, cap;
} EdgeList;

static bool edge_push(EdgeList* l, uint32_t a, uint32_t b) {
    if (a == b) return true;
    for (int i = l->count - 1; i >= 0 && i >= l->count - 8; i--) // (the walk may come back over its last steps)
        if ((l->e[i][0] == a && l->e[i][1] == b) || (l->e[i][0] == b && l->e[i][1] == a)) return true;
    if (l->count == l->cap) {
        int cap = l->cap ? l->cap * 2 : 64;
        uint32_t(*n)[2] = realloc(l->e, sizeof *n * (size_t)cap);
        if (!n) return false;
        l->e = n;
        l->cap = cap;
    }
    l->e[l->count][0] = a;
    l->e[l->count][1] = b;
    l->count++;
    return true;
}

int cloth_tear_path_polyline(const Mesh* m, const vec3* world, const vec3* pts, int npts, uint32_t (**edges)[2]) {
    *edges = NULL;
    if (!m || !world || !pts || npts < 2 || m->vert_count == 0 || m->edge_count == 0) return 0;
    VertGraph g;
    if (!graph_build(m, &g)) return 0;
    EdgeList l = { 0 };
    uint32_t prev = UINT32_MAX;
    for (int p = 0; p < npts; p++) {
        uint32_t best = 0;
        float bd = FLT_MAX;
        for (uint32_t v = 0; v < m->vert_count; v++) {
            if (g.start[v + 1] == g.start[v]) continue; // not on a face
            vec3 d = v3_sub(world[v], pts[p]);
            float dd = v3_dot(d, d);
            if (dd < bd) bd = dd, best = v;
        }
        if (prev != UINT32_MAX && prev != best) {
            // from prev toward best: always the neighbor closest to best, while it gets closer
            uint32_t at = prev;
            for (uint32_t guard = 0; at != best && guard < m->vert_count; guard++) {
                float here = v3_len(v3_sub(world[at], world[best]));
                uint32_t next = at;
                float nd = here;
                for (uint32_t k = g.start[at]; k < g.start[at + 1]; k++) {
                    float d = v3_len(v3_sub(world[g.nbr[k]], world[best]));
                    if (d < nd) nd = d, next = g.nbr[k];
                }
                if (next == at) break; // stuck (a hole between them): the path stops here and goes on from best
                if (!edge_push(&l, at, next)) break;
                at = next;
            }
        }
        prev = best;
    }
    graph_free(&g);
    *edges = l.e;
    return l.count;
}

int cloth_tear_path_group(const Mesh* m, const float* w, uint32_t (**edges)[2]) {
    *edges = NULL;
    if (!m || !w) return 0;
    EdgeList l = { 0 };
    for (uint32_t e = 0; e < m->edge_count; e++) {
        uint32_t a = m->edges[e][0], b = m->edges[e][1];
        if (w[a] < 0.5f || w[b] < 0.5f) continue;
        if (l.count == l.cap) {
            int cap = l.cap ? l.cap * 2 : 64;
            uint32_t(*n)[2] = realloc(l.e, sizeof *n * (size_t)cap);
            if (!n) break;
            l.e = n;
            l.cap = cap;
        }
        l.e[l.count][0] = a;
        l.e[l.count][1] = b;
        l.count++;
    }
    *edges = l.e;
    return l.count;
}

// --- The split ---

void cloth_tear_free(ClothTear* t) {
    if (!t) return;
    mesh_free(&t->split);
    free(t->src);
    free(t->weld);
    memset(t, 0, sizeof *t);
}

typedef struct PathKey {
    uint32_t a, b;
} PathKey;

static int path_cmp(const void* x, const void* y) {
    const PathKey* p = x;
    const PathKey* q = y;
    if (p->a != q->a) return p->a < q->a ? -1 : 1;
    return p->b < q->b ? -1 : (p->b > q->b ? 1 : 0);
}

static bool on_path(const PathKey* keys, int n, uint32_t a, uint32_t b) {
    PathKey k = { a < b ? a : b, a < b ? b : a };
    return bsearch(&k, keys, (size_t)n, sizeof *keys, path_cmp) != NULL;
}

typedef struct Corner {
    uint32_t other; // the other end of one of the corner's two edges at the vertex
    uint32_t loop;
} Corner;

static int corner_cmp(const void* x, const void* y) {
    const Corner* p = x;
    const Corner* q = y;
    if (p->other != q->other) return p->other < q->other ? -1 : 1;
    return p->loop < q->loop ? -1 : (p->loop > q->loop ? 1 : 0);
}

static uint32_t uf_find(uint32_t* parent, uint32_t i) {
    while (parent[i] != i) {
        parent[i] = parent[parent[i]];
        i = parent[i];
    }
    return i;
}

bool cloth_tear_split(const Mesh* in, const uint32_t (*edges)[2], int edge_count, ClothTear* t) {
    memset(t, 0, sizeof *t);
    if (!in || !edges || edge_count <= 0 || in->vert_count == 0 || in->loop_count == 0) return false;
    uint32_t nv = in->vert_count, nl = in->loop_count;
    PathKey* keys = malloc(sizeof *keys * (size_t)edge_count);
    uint8_t* pathv = calloc(nv, 1);
    uint32_t* vstart = calloc((size_t)nv + 2, sizeof *vstart); // vertex -> its loops
    uint32_t* vloop = malloc(sizeof *vloop * (size_t)nl);
    uint32_t* lface = malloc(sizeof *lface * (size_t)nl);
    uint32_t* parent = malloc(sizeof *parent * (size_t)nl); // union-find over the loops (the corners)
    uint32_t* newv = malloc(sizeof *newv * (size_t)nl);    // per loop: the vertex it uses after the split
    bool ok = keys && pathv && vstart && vloop && lface && parent && newv;
    int nk = 0;
    for (int e = 0; ok && e < edge_count; e++) {
        uint32_t a = edges[e][0], b = edges[e][1];
        if (a >= nv || b >= nv || a == b) continue;
        keys[nk].a = a < b ? a : b;
        keys[nk].b = a < b ? b : a;
        nk++;
        pathv[a] = pathv[b] = 1;
    }
    if (ok && nk) qsort(keys, (size_t)nk, sizeof *keys, path_cmp);
    if (!ok || !nk) goto fail;
    for (uint32_t f = 0; f < in->face_count; f++)
        for (uint32_t k = 0; k < in->face_size[f]; k++) {
            uint32_t l = in->face_start[f] + k;
            lface[l] = f;
            vstart[in->loops[l] + 2]++;
        }
    for (uint32_t i = 0; i < nv; i++) vstart[i + 2] += vstart[i + 1];
    for (uint32_t l = 0; l < nl; l++) {
        parent[l] = l;
        newv[l] = in->loops[l];
        vloop[vstart[in->loops[l] + 1]++] = l;
    }
    mesh_copy(&t->split, in);
    if (t->split.vert_count != nv) goto fail;
    // Per path vertex: its corners joined across the edges that are not on the path; each group but the first is a copy
    Corner* cr = NULL;
    uint32_t cr_cap = 0;
    int welds_cap = 0;
    for (uint32_t v = 0; v < nv; v++) {
        if (!pathv[v]) continue;
        uint32_t c0 = vstart[v], c1 = vstart[v + 1], nc = c1 - c0;
        if (nc < 2) continue;
        if (2 * nc > cr_cap) {
            Corner* n = realloc(cr, sizeof *n * (size_t)(2 * nc));
            if (!n) {
                free(cr);
                goto fail;
            }
            cr = n;
            cr_cap = 2 * nc;
        }
        uint32_t k = 0;
        for (uint32_t c = c0; c < c1; c++) {
            uint32_t l = vloop[c], f = lface[l], fs = in->face_start[f], fn = in->face_size[f];
            uint32_t next = in->loops[fs + (l - fs + 1) % fn], prev = in->loops[fs + (l - fs + fn - 1) % fn];
            cr[k++] = (Corner){ next, l };
            cr[k++] = (Corner){ prev, l };
        }
        qsort(cr, k, sizeof *cr, corner_cmp);
        for (uint32_t i = 1; i < k; i++) {
            if (cr[i].other != cr[i - 1].other || on_path(keys, nk, v, cr[i].other)) continue;
            uint32_t ra = uf_find(parent, cr[i].loop), rb = uf_find(parent, cr[i - 1].loop);
            if (ra != rb) parent[ra > rb ? ra : rb] = ra > rb ? rb : ra;
        }
        // the group of the first corner keeps v
        uint32_t first = uf_find(parent, vloop[c0]);
        uint32_t last_copy = v;
        for (uint32_t c = c0; c < c1; c++) {
            uint32_t r = uf_find(parent, vloop[c]);
            if (r == first || newv[r] != v) continue; // (newv[root] != v: this group already has its copy)
            uint32_t nvert = mesh_add_vert(&t->split, in->co[v]);
            for (int g = 0; g < t->split.vgroup_count; g++) t->split.vgroups[g].w[nvert] = t->split.vgroups[g].w[v];
            t->split.vsel[nvert] = in->vsel ? in->vsel[v] : false;
            newv[r] = nvert;
            if (t->weld_count == welds_cap) {
                int cap = welds_cap ? welds_cap * 2 : 64;
                uint32_t(*n)[2] = realloc(t->weld, sizeof *n * (size_t)cap);
                if (!n) {
                    free(cr);
                    goto fail;
                }
                t->weld = n;
                welds_cap = cap;
            }
            t->weld[t->weld_count][0] = last_copy;
            t->weld[t->weld_count][1] = nvert;
            t->weld_count++;
            last_copy = nvert;
        }
        for (uint32_t c = c0; c < c1; c++) {
            uint32_t r = uf_find(parent, vloop[c]);
            if (r != first) t->split.loops[vloop[c]] = newv[r];
        }
    }
    free(cr);
    if (!t->weld_count) goto fail;
    t->src = malloc(sizeof *t->src * (size_t)t->split.vert_count);
    if (!t->src) goto fail;
    for (uint32_t i = 0; i < nv; i++) t->src[i] = i;
    for (int w = 0; w < t->weld_count; w++) t->src[t->weld[w][1]] = t->src[t->weld[w][0]];
    mesh_rebuild(&t->split);
    t->path_edges = nk;
    free(keys), free(pathv), free(vstart), free(vloop), free(lface), free(parent), free(newv);
    return true;
fail:
    free(keys), free(pathv), free(vstart), free(vloop), free(lface), free(parent), free(newv);
    cloth_tear_free(t);
    return false;
}

int cloth_tear_update(const ClothTear* t, const vec3* pos, float gap, uint8_t* broken) {
    int n = 0;
    if (!t || !pos || !broken || !(gap > 0.0f)) return 0;
    for (int w = 0; w < t->weld_count; w++) {
        if (broken[w]) continue;
        if (v3_len(v3_sub(pos[t->weld[w][0]], pos[t->weld[w][1]])) > gap) {
            broken[w] = 1;
            n++;
        }
    }
    return n;
}

bool cloth_tear_output(const ClothTear* t, const vec3* pos, const uint8_t* broken, Mesh* out, uint32_t* map) {
    if (!t || !pos || !out) return false;
    uint32_t n = t->split.vert_count;
    mesh_free(out);
    mesh_copy(out, &t->split);
    if (out->vert_count != n) return false;
    uint32_t* target = malloc(sizeof *target * (size_t)n);
    vec3* co = malloc(sizeof *co * (size_t)n);
    uint32_t* count = calloc(n, sizeof *count);
    if (!target || !co || !count) {
        free(target), free(co), free(count);
        return false;
    }
    for (uint32_t i = 0; i < n; i++) target[i] = i;
    bool any = false;
    for (int w = 0; w < t->weld_count; w++) {
        if (broken && broken[w]) continue;
        uint32_t ra = uf_find(target, t->weld[w][0]), rb = uf_find(target, t->weld[w][1]);
        if (ra == rb) continue;
        target[ra > rb ? ra : rb] = ra > rb ? rb : ra; // the smallest index is kept
        any = true;
    }
    for (uint32_t i = 0; i < n; i++) {
        target[i] = uf_find(target, i);
        co[i] = v3(0, 0, 0);
    }
    for (uint32_t i = 0; i < n; i++) {
        co[target[i]] = v3_add(co[target[i]], pos[i]);
        count[target[i]]++;
    }
    for (uint32_t i = 0; i < n; i++)
        if (count[i]) co[i] = v3_scale(co[i], 1.0f / (float)count[i]);
    bool ok = true;
    if (any) {
        MergeWeldOptions opt;
        memset(&opt, 0, sizeof opt);
        ok = mesh_weld(out, target, co, &opt, NULL);
    } else {
        memcpy(out->co, pos, sizeof *out->co * (size_t)n);
        mesh_update_positions(out);
    }
    if (ok && map) { // the kept vertices keep their order
        uint32_t k = 0;
        for (uint32_t i = 0; i < n; i++)
            if (target[i] == i) count[i] = k++;
        for (uint32_t i = 0; i < n; i++) map[i] = count[target[i]];
        if (k != out->vert_count) ok = false;
    }
    free(target), free(co), free(count);
    return ok;
}

// --- Internal springs ---

int cloth_internal_springs(const Mesh* m, const vec3* world, float max_length, float max_angle, int step, uint32_t (**pairs)[2]) {
    *pairs = NULL;
    if (!m || !world || m->vert_count < 4 || m->face_count == 0) return 0;
    uint32_t n = m->vert_count;
    if (step < 1) step = 1;
    // vertex normals (area weighted) and the box
    vec3* nrm = calloc(n, sizeof *nrm);
    if (!nrm) return 0;
    vec3 lo = world[0], hi = world[0];
    for (uint32_t i = 1; i < n; i++) lo = v3_min(lo, world[i]), hi = v3_max(hi, world[i]);
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t fs = m->face_start[f], fn = m->face_size[f];
        if (fn < 3) continue;
        vec3 fnrm = v3(0, 0, 0);
        vec3 p0 = world[m->loops[fs]];
        for (uint32_t k = 1; k + 1 < fn; k++)
            fnrm = v3_add(fnrm, v3_cross(v3_sub(world[m->loops[fs + k]], p0), v3_sub(world[m->loops[fs + k + 1]], p0)));
        for (uint32_t k = 0; k < fn; k++) nrm[m->loops[fs + k]] = v3_add(nrm[m->loops[fs + k]], fnrm);
    }
    for (uint32_t i = 0; i < n; i++) {
        float l = v3_len(nrm[i]);
        nrm[i] = l > 1e-20f ? v3_scale(nrm[i], 1.0f / l) : v3(0, 0, 0);
    }
    float diag = v3_len(v3_sub(hi, lo));
    float reach = max_length > 0.0f ? max_length : diag;
    // a grid of the vertices; cells of the reach, at most 64 per axis
    float cell = fmaxf(reach, diag / 64.0f);
    if (!(cell > 0.0f)) {
        free(nrm);
        return 0;
    }
    int dim[3];
    for (int a = 0; a < 3; a++) {
        float ext = a == 0 ? hi.x - lo.x : a == 1 ? hi.y - lo.y : hi.z - lo.z;
        dim[a] = (int)(ext / cell) + 1;
        if (dim[a] > 64) dim[a] = 64;
    }
    size_t cells = (size_t)dim[0] * dim[1] * dim[2];
    uint32_t* cstart = calloc(cells + 2, sizeof *cstart);
    uint32_t* cvert = malloc(sizeof *cvert * (size_t)n);
    uint32_t* ccell = malloc(sizeof *ccell * (size_t)n);
    int32_t* pick = malloc(sizeof *pick * (size_t)n); // per vertex: the vertex across the volume, -1
    EdgeList l = { 0 };
    if (cstart && cvert && ccell && pick) {
        for (uint32_t i = 0; i < n; i++) pick[i] = -1;
        for (uint32_t i = 0; i < n; i++) {
            int c[3];
            for (int a = 0; a < 3; a++) {
                float p = a == 0 ? world[i].x - lo.x : a == 1 ? world[i].y - lo.y : world[i].z - lo.z;
                c[a] = (int)(p / cell);
                c[a] = c[a] < 0 ? 0 : c[a] >= dim[a] ? dim[a] - 1 : c[a];
            }
            ccell[i] = (uint32_t)(c[0] + dim[0] * (c[1] + dim[1] * c[2]));
            cstart[ccell[i] + 2]++;
        }
        for (size_t c = 0; c < cells; c++) cstart[c + 2] += cstart[c + 1];
        for (uint32_t i = 0; i < n; i++) cvert[cstart[ccell[i] + 1]++] = i;
        float cosmax = cosf(max_angle > 0.0f ? max_angle : 0.7853982f);
        for (uint32_t i = 0; i < n; i += (uint32_t)step) {
            if (v3_dot(nrm[i], nrm[i]) < 0.5f) continue;
            int c0[3], best = -1;
            float bd = reach;
            uint32_t ci = ccell[i];
            c0[0] = (int)(ci % (uint32_t)dim[0]), c0[1] = (int)((ci / (uint32_t)dim[0]) % (uint32_t)dim[1]), c0[2] = (int)(ci / (uint32_t)(dim[0] * dim[1]));
            for (int dz = -1; dz <= 1; dz++)
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        int x = c0[0] + dx, y = c0[1] + dy, z = c0[2] + dz;
                        if (x < 0 || y < 0 || z < 0 || x >= dim[0] || y >= dim[1] || z >= dim[2]) continue;
                        size_t c = (size_t)x + (size_t)dim[0] * ((size_t)y + (size_t)dim[1] * (size_t)z);
                        for (uint32_t k = cstart[c]; k < cstart[c + 1]; k++) {
                            uint32_t j = cvert[k];
                            if (j == i) continue;
                            vec3 d = v3_sub(world[j], world[i]);
                            float len = v3_len(d);
                            if (len >= bd || len < 1e-9f) continue;
                            // across the volume: along the inward normal, and the other side faces back
                            if (v3_dot(d, nrm[i]) > -cosmax * len || v3_dot(nrm[j], nrm[i]) > -0.2f) continue;
                            bd = len;
                            best = (int)j;
                        }
                    }
            pick[i] = best;
        }
        // a pair found from both sides is kept once
        for (uint32_t i = 0; i < n; i++) {
            if (pick[i] < 0 || (pick[pick[i]] == (int32_t)i && (uint32_t)pick[i] < i)) continue;
            if (l.count == l.cap) {
                int cap = l.cap ? l.cap * 2 : 256;
                uint32_t(*ne)[2] = realloc(l.e, sizeof *ne * (size_t)cap);
                if (!ne) break;
                l.e = ne;
                l.cap = cap;
            }
            l.e[l.count][0] = i;
            l.e[l.count][1] = (uint32_t)pick[i];
            l.count++;
        }
    }
    free(pick);
    free(nrm), free(cstart), free(cvert), free(ccell);
    *pairs = l.e;
    return l.count;
}

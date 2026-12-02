// Remesh modifier (plan item M7b): a new quad mesh over the input's volume.
//  - Voxel: the Sculpt Mode's voxel remesh (sculpt_remesh.c) at the modifier's voxel size.
//  - Blocks and Smooth: a cubic grid of 2^depth cells around the mesh (its largest side over `scale`); the corners
//    of the grid are inside or outside the mesh (lines through the mesh along Z, counted crossings), every cell an
//    in / out edge goes through gets a vertex and every such edge a quad between its four cells (dual contouring).
//    Blocks puts the vertex at the cell's centre, Smooth at the mean of the points where the surface crosses the
//    cell's edges. Sharp is read as Smooth (the sharp-feature solve is not done).
// Remove Disconnected drops the pieces with fewer faces than `threshold` of the largest piece.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mod_mesh.h"
#include "mod_ops.h"
#include "sculpt.h"
#include "shapekey.h"

#define REMESH_MAX_DEPTH 8 // 256 cells a side

// The crossings of the grid lines along one axis with the mesh: per line (a, b: the other two axes' corner indices) the
// positions along the axis, sorted.
typedef struct LineHits {
    uint32_t* start; // [lines + 1]
    float* at;
    uint32_t count;
} LineHits;

typedef struct Grid {
    int n;          // cells a side; n + 1 corners
    vec3 origin;
    float cell;
} Grid;

// Edge function with one answer for the two triangles on an edge: the lower end first, the sign turned back.
static double edge_side(double ax, double ay, double bx, double by, double px, double py, bool* on) {
    bool swap = bx < ax || (bx == ax && by < ay);
    double e = swap ? (ax - bx) * (py - by) - (ay - by) * (px - bx) : (bx - ax) * (py - ay) - (by - ay) * (px - ax);
    *on = e == 0.0;
    return swap ? -e : e;
}

// The edge a -> b takes the points on it when it is a "left" or a "top" one of a counter-clockwise triangle.
static bool edge_owns(double ax, double ay, double bx, double by) { return by < ay || (by == ay && bx > ax); }

static int cmp_float(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y;
}

// axis: the lines' direction; the other two axes (a = axis + 1, b = axis + 2) index the lines.
static bool line_hits(const Mesh* m, const Grid* g, int axis, LineHits* h) {
    int n1 = g->n + 1, ia = (axis + 1) % 3, ib = (axis + 2) % 3;
    size_t lines = (size_t)n1 * (size_t)n1;
    memset(h, 0, sizeof *h);
    h->start = calloc(lines + 2, sizeof *h->start);
    if (!h->start) return false;
    for (int pass = 0; pass < 2; pass++) { // count, then fill
        if (pass) {
            uint32_t total = 0;
            for (size_t l = 0; l < lines; l++) {
                uint32_t c = h->start[l];
                h->start[l] = total;
                total += c;
            }
            h->start[lines] = total;
            h->count = total;
            h->at = malloc(sizeof *h->at * ((size_t)total + 1));
            if (!h->at) return false;
        }
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t s = m->face_start[f], fn = m->face_size[f];
            for (uint32_t k = 1; k + 1 < fn; k++) {
                vec3 p[3] = { m->co[m->loops[s]], m->co[m->loops[s + k]], m->co[m->loops[s + k + 1]] };
                double x[3], y[3], z[3];
                for (int j = 0; j < 3; j++) {
                    x[j] = ((double)v3_get(p[j], ia) - (double)v3_get(g->origin, ia)) / g->cell;
                    y[j] = ((double)v3_get(p[j], ib) - (double)v3_get(g->origin, ib)) / g->cell;
                    z[j] = (double)v3_get(p[j], axis);
                }
                double area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
                if (area == 0.0) continue; // edge on to the lines
                if (area < 0.0) { // counter-clockwise in the lines' plane
                    double t = x[1]; x[1] = x[2]; x[2] = t;
                    t = y[1]; y[1] = y[2]; y[2] = t;
                    t = z[1]; z[1] = z[2]; z[2] = t;
                    area = -area;
                }
                int a0 = (int)ceil(fmin(x[0], fmin(x[1], x[2]))), a1 = (int)floor(fmax(x[0], fmax(x[1], x[2])));
                int b0 = (int)ceil(fmin(y[0], fmin(y[1], y[2]))), b1 = (int)floor(fmax(y[0], fmax(y[1], y[2])));
                if (a0 < 0) a0 = 0;
                if (b0 < 0) b0 = 0;
                if (a1 > g->n) a1 = g->n;
                if (b1 > g->n) b1 = g->n;
                for (int b = b0; b <= b1; b++)
                    for (int a = a0; a <= a1; a++) {
                        bool inside = true;
                        double e[3];
                        for (int j = 0; j < 3 && inside; j++) {
                            int j1 = (j + 1) % 3;
                            bool on;
                            e[j] = edge_side(x[j], y[j], x[j1], y[j1], (double)a, (double)b, &on);
                            inside = e[j] > 0.0 || (on && edge_owns(x[j], y[j], x[j1], y[j1]));
                        }
                        if (!inside) continue;
                        size_t line = (size_t)a + (size_t)b * (size_t)n1;
                        if (!pass) {
                            h->start[line]++;
                            continue;
                        }
                        // barycentric: the weight of corner j is the edge function of the edge across it
                        double zz = (e[1] * z[0] + e[2] * z[1] + e[0] * z[2]) / area;
                        h->at[h->start[line]++] = (float)zz;
                    }
            }
        }
    }
    for (size_t l = lines; l > 0; l--) h->start[l] = h->start[l - 1]; // the fill moved each start to its end
    h->start[0] = 0;
    for (size_t l = 0; l < lines; l++)
        if (h->start[l + 1] - h->start[l] > 1) qsort(h->at + h->start[l], h->start[l + 1] - h->start[l], sizeof *h->at, cmp_float);
    return true;
}

static void line_hits_free(LineHits* h) {
    free(h->start);
    free(h->at);
    memset(h, 0, sizeof *h);
}

// The mean of the crossings of a line between two positions; false with none.
static bool line_cross(const LineHits* h, size_t line, float lo, float hi, float* at) {
    double sum = 0.0;
    int n = 0;
    for (uint32_t i = h->start[line]; i < h->start[line + 1]; i++) {
        float z = h->at[i];
        if (z < lo) continue;
        if (z >= hi) break;
        sum += z;
        n++;
    }
    if (!n) return false;
    *at = (float)(sum / n);
    return true;
}

static bool remesh_grid(const Mesh* in, Mesh* out, const RemeshSettings* rs) {
    memset(out, 0, sizeof *out);
    if (!in->face_count || !in->vert_count) return false;
    int depth = rs->octree_depth < 1 ? 1 : rs->octree_depth > REMESH_MAX_DEPTH ? REMESH_MAX_DEPTH : rs->octree_depth;
    float scale = rs->scale < 0.01f ? 0.01f : rs->scale > 0.99f ? 0.99f : rs->scale;
    vec3 mn = in->co[0], mx = in->co[0];
    for (uint32_t v = 1; v < in->vert_count; v++) mn = v3_min(mn, in->co[v]), mx = v3_max(mx, in->co[v]);
    vec3 ext = v3_sub(mx, mn);
    float side = tl_maxf(ext.x, tl_maxf(ext.y, ext.z)) / scale;
    if (!(side > 0.0f)) return false;
    Grid g;
    g.n = 1 << depth;
    g.cell = side / (float)g.n;
    vec3 c = v3_scale(v3_add(mn, mx), 0.5f);
    g.origin = v3(c.x - 0.5f * side, c.y - 0.5f * side, c.z - 0.5f * side);
    int n = g.n, n1 = n + 1;
    size_t corners = (size_t)n1 * n1 * n1, cells = (size_t)n * n * n;
    LineHits hx, hy, hz;
    memset(&hx, 0, sizeof hx), memset(&hy, 0, sizeof hy), memset(&hz, 0, sizeof hz);
    uint8_t* inside = calloc(corners, 1);
    uint32_t* cell_vert = malloc(sizeof *cell_vert * cells);
    bool ok = inside && cell_vert && line_hits(in, &g, 0, &hx) && line_hits(in, &g, 1, &hy) && line_hits(in, &g, 2, &hz);
    bool done = false;
    if (ok) {
        // inside: an odd number of crossings below the corner on its Z line (lines of axis 2 are indexed by x, y)
#define CORNER(i, j, k) ((size_t)(i) + (size_t)(j) * (size_t)n1 + (size_t)(k) * (size_t)n1 * (size_t)n1)
        for (int j = 0; j < n1; j++)
            for (int i = 0; i < n1; i++) {
                size_t line = (size_t)i + (size_t)j * (size_t)n1;
                uint32_t at = hz.start[line], end = hz.start[line + 1], below = 0;
                for (int k = 0; k < n1; k++) {
                    float z = g.origin.z + (float)k * g.cell;
                    while (at < end && hz.at[at] < z) at++, below++;
                    inside[CORNER(i, j, k)] = (uint8_t)(below & 1);
                }
            }
        memset(cell_vert, 0xff, sizeof *cell_vert * cells);
        MeshBuild b;
        mb_init(&b, in, false, 1024, 1024, 4096);
        // per cell: the crossings of its twelve edges
#define CELL(i, j, k) ((size_t)(i) + (size_t)(j) * (size_t)n + (size_t)(k) * (size_t)n * (size_t)n)
        for (int k = 0; k < n; k++)
            for (int j = 0; j < n; j++)
                for (int i = 0; i < n; i++) {
                    uint8_t first = inside[CORNER(i, j, k)];
                    bool mixed = false;
                    for (int q = 1; q < 8 && !mixed; q++) mixed = inside[CORNER(i + (q & 1), j + ((q >> 1) & 1), k + (q >> 2))] != first;
                    if (!mixed) continue;
                    vec3 lo = v3(g.origin.x + (float)i * g.cell, g.origin.y + (float)j * g.cell, g.origin.z + (float)k * g.cell);
                    vec3 centre = v3(lo.x + 0.5f * g.cell, lo.y + 0.5f * g.cell, lo.z + 0.5f * g.cell), p = centre;
                    if (rs->mode != REMESH_BLOCKS) {
                        double sx = 0, sy = 0, sz = 0;
                        int cnt = 0;
                        for (int axis = 0; axis < 3; axis++) {
                            const LineHits* h = axis == 0 ? &hx : axis == 1 ? &hy : &hz;
                            for (int q = 0; q < 4; q++) { // the four edges of the cell along this axis
                                int da = q & 1, db = q >> 1;
                                int ci[3] = { i, j, k }, cj[3];
                                ci[(axis + 1) % 3] += da;
                                ci[(axis + 2) % 3] += db;
                                cj[0] = ci[0], cj[1] = ci[1], cj[2] = ci[2];
                                cj[axis]++;
                                if (inside[CORNER(ci[0], ci[1], ci[2])] == inside[CORNER(cj[0], cj[1], cj[2])]) continue;
                                size_t line = (size_t)ci[(axis + 1) % 3] + (size_t)ci[(axis + 2) % 3] * (size_t)n1;
                                float e0 = v3_get(g.origin, axis) + (float)ci[axis] * g.cell, at;
                                if (!line_cross(h, line, e0, e0 + g.cell, &at)) at = e0 + 0.5f * g.cell;
                                vec3 pt = v3(g.origin.x + (float)ci[0] * g.cell, g.origin.y + (float)ci[1] * g.cell,
                                             g.origin.z + (float)ci[2] * g.cell);
                                v3_set(&pt, axis, at);
                                sx += pt.x, sy += pt.y, sz += pt.z;
                                cnt++;
                            }
                        }
                        if (cnt) p = v3((float)(sx / cnt), (float)(sy / cnt), (float)(sz / cnt));
                    }
                    cell_vert[CELL(i, j, k)] = mb_vert(&b, p);
                }
        // a quad around every edge of the grid whose ends differ, facing the outside end
        uint8_t flag = rs->smooth_shade ? MESH_FACE_SMOOTH : 0;
        for (int axis = 0; axis < 3; axis++) {
            int a1 = (axis + 1) % 3, a2 = (axis + 2) % 3;
            for (int k = 0; k < n1; k++)
                for (int j = 0; j < n1; j++)
                    for (int i = 0; i < n1; i++) {
                        int ci[3] = { i, j, k };
                        if (ci[axis] >= n || ci[a1] < 1 || ci[a1] >= n || ci[a2] < 1 || ci[a2] >= n) continue;
                        int cj[3] = { i, j, k };
                        cj[axis]++;
                        uint8_t s0 = inside[CORNER(ci[0], ci[1], ci[2])], s1 = inside[CORNER(cj[0], cj[1], cj[2])];
                        if (s0 == s1) continue;
                        static const int off[4][2] = { { -1, -1 }, { 0, -1 }, { 0, 0 }, { -1, 0 } };
                        uint32_t q[4];
                        bool all = true;
                        for (int c4 = 0; c4 < 4; c4++) {
                            int cc[3] = { ci[0], ci[1], ci[2] };
                            cc[a1] += off[c4][0];
                            cc[a2] += off[c4][1];
                            q[c4] = cell_vert[CELL(cc[0], cc[1], cc[2])];
                            all = all && q[c4] != UINT32_MAX;
                        }
                        if (!all) continue;
                        if (!s0) { // the inside end is the far one: turned over
                            uint32_t t = q[1];
                            q[1] = q[3];
                            q[3] = t;
                        }
                        mb_face(&b, q, NULL, 4, 0, flag);
                    }
        }
#undef CORNER
#undef CELL
        done = b.nf > 0 && mb_finish(&b, out);
        if (!done) mb_free(&b);
    }
    free(inside);
    free(cell_vert);
    line_hits_free(&hx), line_hits_free(&hy), line_hits_free(&hz);
    return done;
}

static uint32_t uf_root(uint32_t* p, uint32_t i) {
    while (p[i] != i) i = p[i] = p[p[i]];
    return i;
}

// The pieces with fewer faces than threshold * the largest piece's go away. False when nothing was dropped.
static bool remove_small_pieces(Mesh* m, float threshold) {
    if (threshold <= 0.0f || !m->face_count) return false;
    uint32_t* parent = malloc(sizeof *parent * (m->vert_count + 1));
    uint32_t* faces = calloc((size_t)m->vert_count + 1, sizeof *faces);
    bool changed = false;
    if (parent && faces) {
        for (uint32_t v = 0; v < m->vert_count; v++) parent[v] = v;
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t s = m->face_start[f], a = uf_root(parent, m->loops[s]);
            for (uint32_t k = 1; k < m->face_size[f]; k++) {
                uint32_t r = uf_root(parent, m->loops[s + k]);
                if (r != a) parent[r] = a;
            }
        }
        uint32_t largest = 0;
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t r = uf_root(parent, m->loops[m->face_start[f]]);
            if (++faces[r] > largest) largest = faces[r];
        }
        float least = threshold * (float)largest;
        bool drop = false;
        for (uint32_t v = 0; v < m->vert_count && !drop; v++) drop = faces[v] && (float)faces[v] < least;
        if (drop) {
            MeshBuild b;
            mb_init(&b, m, false, m->vert_count, m->face_count, m->loop_count);
            uint32_t* map = malloc(sizeof *map * (m->vert_count + 1));
            if (map) {
                for (uint32_t v = 0; v < m->vert_count; v++) {
                    uint32_t r = uf_root(parent, v);
                    map[v] = faces[r] && (float)faces[r] >= least ? mb_vert(&b, m->co[v]) : UINT32_MAX;
                }
                uint32_t q[256];
                for (uint32_t f = 0; f < m->face_count; f++) {
                    uint32_t s = m->face_start[f], n = m->face_size[f];
                    if (n > 256 || map[m->loops[s]] == UINT32_MAX) continue;
                    for (uint32_t k = 0; k < n; k++) q[k] = map[m->loops[s + k]];
                    mb_face(&b, q, NULL, n, 0, m->fflag ? m->fflag[f] : 0);
                }
                Mesh kept;
                if (mb_finish(&b, &kept)) {
                    mesh_free(m);
                    *m = kept;
                    changed = true;
                }
            } else {
                mb_free(&b);
            }
            free(map);
        }
    }
    free(parent);
    free(faces);
    return changed;
}

bool mod_remesh(const Mesh* in, Mesh* out, const RemeshSettings* rs, bool keep_groups) {
    (void)keep_groups; // a new surface: the groups do not follow
    memset(out, 0, sizeof *out);
    if (!in->face_count) return false;
    bool ok;
    if (rs->mode == REMESH_VOXEL) {
        if (rs->voxel_size <= 0.0f) return false;
        mod_copy_mesh(out, in);
        if (!out->vert_count) return false;
        if (out->sk) { // the voxel remesh refuses shape keys: the modifier works on the shape it was given
            shapekeys_free(out->sk);
            out->sk = NULL;
        }
        char err[128];
        ok = sculpt_voxel_remesh(out, rs->voxel_size, false, false, false, err, (int)sizeof err);
        if (ok && out->fflag)
            for (uint32_t f = 0; f < out->face_count; f++)
                out->fflag[f] = (uint8_t)(rs->smooth_shade ? out->fflag[f] | MESH_FACE_SMOOTH : out->fflag[f] & ~MESH_FACE_SMOOTH);
        if (ok) mesh_shading_changed(out);
    } else {
        ok = remesh_grid(in, out, rs);
        if (ok && rs->remove_disconnected) remove_small_pieces(out, rs->threshold);
    }
    if (!ok) {
        mesh_free(out);
        memset(out, 0, sizeof *out);
    }
    return ok;
}

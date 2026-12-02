// Surface Deform and Mesh Deform (mod_ops.h): a mesh bound to another object's surface follows it.
//
// Surface Deform: each vertex binds to the target's nearest triangles (the faces fanned from their first corner): the
// closest point's barycentrics and the vertex's offset in the triangle's frame (first edge, normal, their cross). The
// triangles within half the nearest distance again (up to SDEF_K) blend by (d_min / d)^falloff, as Blender's falloff
// sharpens its blend of the faces around a vertex. The deformed vertex is the same point in each triangle's frame now.
//
// Mesh Deform: each vertex binds to mean value coordinates over the cage's triangles (Ju, Schaefer and Warren 2005:
// smooth, positive inside a convex cage, exact on the cage's linear motions; Blender's harmonic weights come from a voxel
// grid and look alike inside the cage) and moves by the weighted motion of the cage's vertices.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mod_mesh.h"
#include "mod_ops.h"
#include "platform.h"

#define SDEF_K 6

struct ModBind {
    int kind;            // 0 surface, 1 mesh (cage)
    uint32_t nverts;     // the bound mesh's vertices
    uint32_t target_verts, target_faces; // the target's counts (a target with others can't be followed)
    // surface: per vertex SDEF_K slots (tri < 0: unused)
    int32_t* tri;        // triangle of the target (index into tris)
    float* bary;         // 3 per slot
    float* off;          // 3 per slot: the offset in the triangle's frame
    float* w;            // per slot
    uint32_t (*tris)[3]; // the target's triangles (its vertex indices)
    uint32_t ntris;
    // cage: per vertex a sparse list of (cage vertex, weight)
    uint32_t* start;     // nverts + 1
    uint32_t* idx;
    float* cw;
    vec3* cage_rest;     // the cage's vertices when bound
};

void mod_bind_free(ModBind* b) {
    if (!b) return;
    free(b->tri);
    free(b->bary);
    free(b->off);
    free(b->w);
    free(b->tris);
    free(b->start);
    free(b->idx);
    free(b->cw);
    free(b->cage_rest);
    free(b);
}

static uint32_t (*fan_tris(const Mesh* m, uint32_t* count))[3] {
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++) n += m->face_size[f] >= 3 ? m->face_size[f] - 2 : 0;
    uint32_t (*t)[3] = malloc(sizeof *t * (n ? n : 1));
    if (!t) return NULL;
    uint32_t k = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f];
        for (uint32_t i = 1; i + 1 < m->face_size[f]; i++) {
            t[k][0] = m->loops[s];
            t[k][1] = m->loops[s + i];
            t[k][2] = m->loops[s + i + 1];
            k++;
        }
    }
    *count = k;
    return t;
}

// The closest point of triangle abc to p as barycentrics (Ericson, Real-Time Collision Detection 5.1.5)
static vec3 closest_on_tri(vec3 p, vec3 a, vec3 b, vec3 c, float bc[3]) {
    vec3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_sub(p, a);
    float d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) { bc[0] = 1, bc[1] = 0, bc[2] = 0; return a; }
    vec3 bp = v3_sub(p, b);
    float d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) { bc[0] = 0, bc[1] = 1, bc[2] = 0; return b; }
    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        float v = d1 / (d1 - d3);
        bc[0] = 1 - v, bc[1] = v, bc[2] = 0;
        return v3_add(a, v3_scale(ab, v));
    }
    vec3 cp = v3_sub(p, c);
    float d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) { bc[0] = 0, bc[1] = 0, bc[2] = 1; return c; }
    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        float w = d2 / (d2 - d6);
        bc[0] = 1 - w, bc[1] = 0, bc[2] = w;
        return v3_add(a, v3_scale(ac, w));
    }
    float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        bc[0] = 0, bc[1] = 1 - w, bc[2] = w;
        return v3_add(b, v3_scale(v3_sub(c, b), w));
    }
    float den = 1.0f / (va + vb + vc);
    float v = vb * den, w = vc * den;
    bc[0] = 1 - v - w, bc[1] = v, bc[2] = w;
    return v3_add(a, v3_add(v3_scale(ab, v), v3_scale(ac, w)));
}

// A triangle's frame: the first edge, the cross of the normal and it, the normal (unit; a degenerate triangle's is
// the world's axes)
static void tri_frame(vec3 a, vec3 b, vec3 c, vec3* e, vec3* t, vec3* n) {
    vec3 ab = v3_sub(b, a), nn = v3_cross(ab, v3_sub(c, a));
    float le = v3_len(ab), ln = v3_len(nn);
    if (le < 1e-12f || ln < 1e-12f) {
        *e = v3(1, 0, 0), *t = v3(0, 1, 0), *n = v3(0, 0, 1);
        return;
    }
    *e = v3_scale(ab, 1.0f / le);
    *n = v3_scale(nn, 1.0f / ln);
    *t = v3_cross(*n, *e);
}

// --- A uniform grid over the target's triangles (their bounding boxes) for the nearest-triangle searches ---

typedef struct TriGrid {
    vec3 lo;
    float cell;
    int nx, ny, nz;
    uint32_t* start; // cells + 1
    uint32_t* items;
} TriGrid;

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static bool grid_build(TriGrid* g, const vec3* co, uint32_t (*tris)[3], uint32_t nt) {
    memset(g, 0, sizeof *g);
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    for (uint32_t t = 0; t < nt; t++)
        for (int k = 0; k < 3; k++) {
            lo = v3_min(lo, co[tris[t][k]]);
            hi = v3_max(hi, co[tris[t][k]]);
        }
    vec3 ext = v3_sub(hi, lo);
    float vol = fmaxf(ext.x, 1e-4f) * fmaxf(ext.y, 1e-4f) * fmaxf(ext.z, 1e-4f);
    g->cell = fmaxf(cbrtf(vol / (float)(nt ? nt : 1)) * 1.5f, 1e-4f);
    g->nx = clampi((int)(ext.x / g->cell) + 1, 1, 128);
    g->ny = clampi((int)(ext.y / g->cell) + 1, 1, 128);
    g->nz = clampi((int)(ext.z / g->cell) + 1, 1, 128);
    g->cell = fmaxf(fmaxf(ext.x / (float)g->nx, ext.y / (float)g->ny), fmaxf(ext.z / (float)g->nz, 1e-4f));
    g->lo = lo;
    size_t cells = (size_t)g->nx * g->ny * g->nz;
    g->start = calloc(cells + 1, sizeof *g->start);
    if (!g->start) return false;
    for (int pass = 0; pass < 2; pass++) {
        for (uint32_t t = 0; t < nt; t++) {
            vec3 a = co[tris[t][0]], b = co[tris[t][1]], c = co[tris[t][2]];
            vec3 mn = v3_min(a, v3_min(b, c)), mx = v3_max(a, v3_max(b, c));
            int x0 = clampi((int)((mn.x - lo.x) / g->cell), 0, g->nx - 1), x1 = clampi((int)((mx.x - lo.x) / g->cell), 0, g->nx - 1);
            int y0 = clampi((int)((mn.y - lo.y) / g->cell), 0, g->ny - 1), y1 = clampi((int)((mx.y - lo.y) / g->cell), 0, g->ny - 1);
            int z0 = clampi((int)((mn.z - lo.z) / g->cell), 0, g->nz - 1), z1 = clampi((int)((mx.z - lo.z) / g->cell), 0, g->nz - 1);
            for (int z = z0; z <= z1; z++)
                for (int y = y0; y <= y1; y++)
                    for (int x = x0; x <= x1; x++) {
                        size_t ci = ((size_t)z * g->ny + y) * g->nx + x;
                        if (pass == 0) g->start[ci + 1]++;
                        else g->items[g->start[ci]++] = t;
                    }
        }
        if (pass == 0) {
            for (size_t ci = 0; ci < cells; ci++) g->start[ci + 1] += g->start[ci];
            g->items = malloc(sizeof *g->items * (g->start[cells] ? g->start[cells] : 1));
            if (!g->items) return false;
        } else {
            for (size_t ci = cells; ci > 0; ci--) g->start[ci] = g->start[ci - 1];
            g->start[0] = 0;
        }
    }
    return true;
}

static void grid_free(TriGrid* g) {
    free(g->start);
    free(g->items);
}

typedef struct Cand {
    int32_t tri;
    float d;
    float bc[3];
} Cand;

// The SDEF_K nearest triangles to p (sorted by distance), searching the grid's shells around p's cell until the next
// shell is farther than the k-th found. Returns how many.
static int nearest_tris(const TriGrid* g, const vec3* co, uint32_t (*tris)[3], vec3 p, Cand* out, uint32_t* stamp,
                        uint32_t mark) {
    int n = 0;
    int cx = clampi((int)((p.x - g->lo.x) / g->cell), 0, g->nx - 1);
    int cy = clampi((int)((p.y - g->lo.y) / g->cell), 0, g->ny - 1);
    int cz = clampi((int)((p.z - g->lo.z) / g->cell), 0, g->nz - 1);
    // the distance from p to its cell's box (p may be outside the grid)
    vec3 cmin = v3(g->lo.x + cx * g->cell, g->lo.y + cy * g->cell, g->lo.z + cz * g->cell);
    vec3 q = v3_max(cmin, v3_min(p, v3_add(cmin, v3(g->cell, g->cell, g->cell))));
    float base = v3_len(v3_sub(p, q));
    int maxr = g->nx > g->ny ? (g->nx > g->nz ? g->nx : g->nz) : (g->ny > g->nz ? g->ny : g->nz);
    for (int r = 0; r <= maxr; r++) {
        float shell = base + (float)(r - 1) * g->cell; // nothing in shell r is closer than this
        if (n == SDEF_K && shell > out[n - 1].d) break;
        if (n > 0 && shell > out[0].d * 1.5f + g->cell) break; // the blend takes only the near band
        for (int z = cz - r; z <= cz + r; z++) {
            if (z < 0 || z >= g->nz) continue;
            for (int y = cy - r; y <= cy + r; y++) {
                if (y < 0 || y >= g->ny) continue;
                for (int x = cx - r; x <= cx + r; x++) {
                    if (x < 0 || x >= g->nx) continue;
                    if (abs(x - cx) != r && abs(y - cy) != r && abs(z - cz) != r) continue; // the shell only
                    size_t ci = ((size_t)z * g->ny + y) * g->nx + x;
                    for (uint32_t k = g->start[ci]; k < g->start[ci + 1]; k++) {
                        uint32_t t = g->items[k];
                        if (stamp[t] == mark) continue;
                        stamp[t] = mark;
                        Cand c;
                        c.tri = (int32_t)t;
                        vec3 cp = closest_on_tri(p, co[tris[t][0]], co[tris[t][1]], co[tris[t][2]], c.bc);
                        c.d = v3_len(v3_sub(p, cp));
                        if (n == SDEF_K && c.d >= out[n - 1].d) continue;
                        int i = n < SDEF_K ? n++ : SDEF_K - 1;
                        while (i > 0 && out[i - 1].d > c.d) {
                            out[i] = out[i - 1];
                            i--;
                        }
                        out[i] = c;
                    }
                }
            }
        }
    }
    return n;
}

typedef struct SdefJob {
    ModBind* b;
    const Mesh* in;
    const vec3* tco;
    const TriGrid* grid;
    float falloff;
    uint32_t* stamps; // per chunk, ntris each
    uint32_t chunk;
} SdefJob;

static void sdef_chunk(void* arg, int c) {
    SdefJob* j = arg;
    ModBind* b = j->b;
    uint32_t* stamp = j->stamps + (size_t)c * b->ntris;
    uint32_t mark = 0;
    uint32_t v0 = (uint32_t)c * j->chunk, v1 = v0 + j->chunk < b->nverts ? v0 + j->chunk : b->nverts;
    for (uint32_t v = v0; v < v1; v++) {
        Cand cand[SDEF_K];
        vec3 p = j->in->co[v];
        int n = nearest_tris(j->grid, j->tco, b->tris, p, cand, stamp, ++mark);
        float dmin = n ? cand[0].d : 0.0f, eps = 1e-6f, sum = 0.0f;
        for (int k = 0; k < SDEF_K; k++) {
            size_t s = (size_t)v * SDEF_K + k;
            b->tri[s] = -1;
            b->w[s] = 0.0f;
            if (k >= n || cand[k].d > dmin * 1.5f + 1e-5f) continue;
            const uint32_t* t = b->tris[cand[k].tri];
            vec3 a = j->tco[t[0]], bb = j->tco[t[1]], cc = j->tco[t[2]], e, tt, nn;
            tri_frame(a, bb, cc, &e, &tt, &nn);
            vec3 q = v3_add(v3_add(v3_scale(a, cand[k].bc[0]), v3_scale(bb, cand[k].bc[1])), v3_scale(cc, cand[k].bc[2]));
            vec3 d = v3_sub(p, q);
            b->tri[s] = cand[k].tri;
            memcpy(b->bary + s * 3, cand[k].bc, sizeof cand[k].bc);
            b->off[s * 3 + 0] = v3_dot(d, e);
            b->off[s * 3 + 1] = v3_dot(d, tt);
            b->off[s * 3 + 2] = v3_dot(d, nn);
            float w = powf((dmin + eps) / (cand[k].d + eps), j->falloff);
            b->w[s] = w;
            sum += w;
        }
        for (int k = 0; k < SDEF_K && sum > 0.0f; k++) b->w[(size_t)v * SDEF_K + k] /= sum;
    }
}

static vec3* frame_points(const Mesh* m, mat4 frame) {
    vec3* p = malloc(sizeof *p * (m->vert_count ? m->vert_count : 1));
    if (!p) return NULL;
    for (uint32_t i = 0; i < m->vert_count; i++) p[i] = mat4_mul_point(frame, m->co[i]);
    return p;
}

static int chunk_count(uint32_t n, uint32_t* chunk) {
    *chunk = 256;
    int c = (int)((n + *chunk - 1) / *chunk);
    return c ? c : 1;
}

ModBind* mod_sdef_bind(const Mesh* in, const Mesh* target, mat4 target_frame, float falloff) {
    if (!in->vert_count || !target->face_count) return NULL;
    ModBind* b = calloc(1, sizeof *b);
    if (!b) return NULL;
    b->kind = 0;
    b->nverts = in->vert_count;
    b->target_verts = target->vert_count;
    b->target_faces = target->face_count;
    b->tris = fan_tris(target, &b->ntris);
    vec3* tco = frame_points(target, target_frame);
    size_t slots = (size_t)in->vert_count * SDEF_K;
    b->tri = malloc(sizeof *b->tri * slots);
    b->bary = malloc(sizeof *b->bary * slots * 3);
    b->off = malloc(sizeof *b->off * slots * 3);
    b->w = malloc(sizeof *b->w * slots);
    TriGrid g;
    bool ok = b->tris && b->ntris && tco && b->tri && b->bary && b->off && b->w && grid_build(&g, tco, b->tris, b->ntris);
    if (ok) {
        SdefJob j = { b, in, tco, &g, falloff < 0.1f ? 0.1f : falloff, NULL, 0 };
        int chunks = chunk_count(b->nverts, &j.chunk);
        j.stamps = calloc((size_t)chunks * b->ntris, sizeof *j.stamps);
        if (j.stamps) {
            if (chunks > 2) tl_parallel_for(chunks, sdef_chunk, &j);
            else for (int c = 0; c < chunks; c++) sdef_chunk(&j, c);
        } else {
            ok = false;
        }
        free(j.stamps);
        grid_free(&g);
    }
    free(tco);
    if (!ok) {
        mod_bind_free(b);
        return NULL;
    }
    return b;
}

static float vgroup_factor(const Mesh* in, int g, bool invert, uint32_t v) {
    if (g < 0) return 1.0f;
    float w = in->vgroups[g].w ? in->vgroups[g].w[v] : 0.0f;
    return invert ? 1.0f - w : w;
}

bool mod_sdef_apply(const ModBind* b, const Mesh* in, const Mesh* target, mat4 target_frame, const SurfaceDeformSettings* ss,
                    Mesh* out, bool keep_groups) {
    memset(out, 0, sizeof *out);
    if (!b || b->kind != 0 || b->nverts != in->vert_count || target->vert_count != b->target_verts ||
        target->face_count != b->target_faces)
        return false;
    int g = ss->vgroup[0] ? mesh_vgroup_find(in, ss->vgroup) : -1;
    if (ss->vgroup[0] && g < 0) return false;
    vec3* tco = frame_points(target, target_frame);
    if (!tco) return false;
    if (!mod_deform_begin(out, in)) {
        free(tco);
        return false;
    }
    if (!keep_groups) {
        for (int k = 0; k < out->vgroup_count; k++) free(out->vgroups[k].w);
        free(out->vgroups);
        out->vgroups = NULL;
        out->vgroup_count = out->vgroup_cap = 0;
    }
    for (uint32_t v = 0; v < in->vert_count; v++) {
        vec3 acc = v3(0, 0, 0);
        float sum = 0.0f;
        for (int k = 0; k < SDEF_K; k++) {
            size_t s = (size_t)v * SDEF_K + k;
            if (b->tri[s] < 0 || b->w[s] <= 0.0f) continue;
            const uint32_t* t = b->tris[b->tri[s]];
            vec3 p0 = tco[t[0]], p1 = tco[t[1]], p2 = tco[t[2]], e, tt, nn;
            tri_frame(p0, p1, p2, &e, &tt, &nn);
            const float* bc = b->bary + s * 3;
            const float* of = b->off + s * 3;
            vec3 q = v3_add(v3_add(v3_scale(p0, bc[0]), v3_scale(p1, bc[1])), v3_scale(p2, bc[2]));
            q = v3_add(q, v3_add(v3_add(v3_scale(e, of[0]), v3_scale(tt, of[1])), v3_scale(nn, of[2])));
            acc = v3_add(acc, v3_scale(q, b->w[s]));
            sum += b->w[s];
        }
        if (sum <= 0.0f) continue;
        float f = ss->strength * vgroup_factor(in, g, ss->invert_vgroup, v);
        vec3 p = v3_scale(acc, 1.0f / sum);
        out->co[v] = v3_add(in->co[v], v3_scale(v3_sub(p, in->co[v]), f));
    }
    free(tco);
    return mod_deform_end(out, true);
}

// --- Mesh Deform: mean value coordinates ---

typedef struct MdefJob {
    const Mesh* in;
    const vec3* cco;
    uint32_t ncage;
    uint32_t (*tris)[3];
    uint32_t ntris;
    float* dense;   // per chunk, ncage floats
    uint32_t chunk;
    float** rows;   // per vertex: the sparse list (idx as float bits, weight) pairs, malloc'd
    uint32_t* rown; // their lengths
} MdefJob;

static void mvc_weights(vec3 x, const vec3* p, uint32_t np, uint32_t (*tris)[3], uint32_t nt, float* w) {
    memset(w, 0, sizeof *w * np);
    const float eps = 1e-7f;
    // a point on a cage vertex takes it alone
    for (uint32_t j = 0; j < np; j++)
        if (v3_len(v3_sub(p[j], x)) < 1e-6f) {
            w[j] = 1.0f;
            return;
        }
    for (uint32_t t = 0; t < nt; t++) {
        uint32_t id[3] = { tris[t][0], tris[t][1], tris[t][2] };
        vec3 u[3];
        float d[3], l[3], th[3], c[3], s[3];
        for (int i = 0; i < 3; i++) {
            vec3 v = v3_sub(p[id[i]], x);
            d[i] = v3_len(v);
            u[i] = v3_scale(v, 1.0f / d[i]);
        }
        float h = 0.0f;
        for (int i = 0; i < 3; i++) {
            l[i] = v3_len(v3_sub(u[(i + 1) % 3], u[(i + 2) % 3]));
            float a = l[i] * 0.5f;
            th[i] = 2.0f * asinf(a > 1.0f ? 1.0f : a);
            h += th[i];
        }
        h *= 0.5f;
        if (TL_PI - h < eps) { // x on the triangle: its barycentric weights alone
            memset(w, 0, sizeof *w * np);
            for (int i = 0; i < 3; i++) w[id[i]] = sinf(th[i]) * d[(i + 2) % 3] * d[(i + 1) % 3];
            return;
        }
        float det = v3_dot(u[0], v3_cross(u[1], u[2]));
        float sign = det < 0.0f ? -1.0f : 1.0f;
        bool skip = false;
        for (int i = 0; i < 3; i++) {
            float sn = sinf(th[(i + 1) % 3]) * sinf(th[(i + 2) % 3]);
            c[i] = sn > eps ? (2.0f * sinf(h) * sinf(h - th[i])) / sn - 1.0f : 1.0f;
            float q = 1.0f - c[i] * c[i];
            s[i] = sign * sqrtf(q > 0.0f ? q : 0.0f);
            if (fabsf(s[i]) <= eps) skip = true; // x in the triangle's plane, outside it: no contribution
        }
        if (skip) continue;
        for (int i = 0; i < 3; i++) {
            int i1 = (i + 1) % 3, i2 = (i + 2) % 3;
            float den = d[i] * sinf(th[i1]) * s[i2];
            if (fabsf(den) < 1e-20f) continue;
            w[id[i]] += (th[i] - c[i1] * th[i2] - c[i2] * th[i1]) / den;
        }
    }
}

static void mdef_chunk(void* arg, int c) {
    MdefJob* j = arg;
    float* w = j->dense + (size_t)c * j->ncage;
    uint32_t nv = j->in->vert_count;
    uint32_t v0 = (uint32_t)c * j->chunk, v1 = v0 + j->chunk < nv ? v0 + j->chunk : nv;
    for (uint32_t v = v0; v < v1; v++) {
        mvc_weights(j->in->co[v], j->cco, j->ncage, j->tris, j->ntris, w);
        float sum = 0.0f, amax = 0.0f;
        for (uint32_t k = 0; k < j->ncage; k++) {
            sum += w[k];
            amax = fmaxf(amax, fabsf(w[k]));
        }
        if (fabsf(sum) < 1e-20f) continue;
        uint32_t n = 0;
        for (uint32_t k = 0; k < j->ncage; k++) n += fabsf(w[k]) > amax * 1e-4f;
        float* row = malloc(sizeof *row * 2 * (n ? n : 1));
        if (!row) continue;
        uint32_t q = 0;
        for (uint32_t k = 0; k < j->ncage; k++) {
            if (!(fabsf(w[k]) > amax * 1e-4f)) continue;
            memcpy(&row[q * 2], &k, sizeof k);
            row[q * 2 + 1] = w[k] / sum;
            q++;
        }
        j->rows[v] = row;
        j->rown[v] = q;
    }
}

ModBind* mod_mdef_bind(const Mesh* in, const Mesh* cage, mat4 cage_frame) {
    if (!in->vert_count || !cage->face_count || !cage->vert_count) return NULL;
    ModBind* b = calloc(1, sizeof *b);
    if (!b) return NULL;
    b->kind = 1;
    b->nverts = in->vert_count;
    b->target_verts = cage->vert_count;
    b->target_faces = cage->face_count;
    b->tris = fan_tris(cage, &b->ntris);
    b->cage_rest = frame_points(cage, cage_frame);
    MdefJob j = { in, b->cage_rest, cage->vert_count, b->tris, b->ntris, NULL, 0, NULL, NULL };
    int chunks = chunk_count(in->vert_count, &j.chunk);
    j.dense = malloc(sizeof *j.dense * (size_t)chunks * cage->vert_count);
    j.rows = calloc(in->vert_count, sizeof *j.rows);
    j.rown = calloc(in->vert_count, sizeof *j.rown);
    bool ok = b->tris && b->ntris && b->cage_rest && j.dense && j.rows && j.rown;
    if (ok) {
        if (chunks > 2) tl_parallel_for(chunks, mdef_chunk, &j);
        else for (int c = 0; c < chunks; c++) mdef_chunk(&j, c);
        uint32_t total = 0;
        for (uint32_t v = 0; v < in->vert_count; v++) total += j.rown[v];
        b->start = malloc(sizeof *b->start * (in->vert_count + 1));
        b->idx = malloc(sizeof *b->idx * (total ? total : 1));
        b->cw = malloc(sizeof *b->cw * (total ? total : 1));
        ok = b->start && b->idx && b->cw;
        uint32_t at = 0;
        for (uint32_t v = 0; ok && v < in->vert_count; v++) {
            b->start[v] = at;
            for (uint32_t q = 0; q < j.rown[v]; q++, at++) {
                memcpy(&b->idx[at], &j.rows[v][q * 2], sizeof b->idx[at]);
                b->cw[at] = j.rows[v][q * 2 + 1];
            }
        }
        if (ok) b->start[in->vert_count] = at;
    }
    for (uint32_t v = 0; j.rows && v < in->vert_count; v++) free(j.rows[v]);
    free(j.rows);
    free(j.rown);
    free(j.dense);
    if (!ok) {
        mod_bind_free(b);
        return NULL;
    }
    return b;
}

bool mod_mdef_apply(const ModBind* b, const Mesh* in, const Mesh* cage, mat4 cage_frame, const MeshDeformSettings* ms,
                    Mesh* out, bool keep_groups) {
    memset(out, 0, sizeof *out);
    if (!b || b->kind != 1 || b->nverts != in->vert_count || cage->vert_count != b->target_verts) return false;
    int g = ms->vgroup[0] ? mesh_vgroup_find(in, ms->vgroup) : -1;
    if (ms->vgroup[0] && g < 0) return false;
    vec3* cco = frame_points(cage, cage_frame);
    if (!cco) return false;
    for (uint32_t k = 0; k < cage->vert_count; k++) cco[k] = v3_sub(cco[k], b->cage_rest[k]); // the cage's motion
    if (!mod_deform_begin(out, in)) {
        free(cco);
        return false;
    }
    if (!keep_groups) {
        for (int k = 0; k < out->vgroup_count; k++) free(out->vgroups[k].w);
        free(out->vgroups);
        out->vgroups = NULL;
        out->vgroup_count = out->vgroup_cap = 0;
    }
    for (uint32_t v = 0; v < in->vert_count; v++) {
        vec3 d = v3(0, 0, 0);
        for (uint32_t q = b->start[v]; q < b->start[v + 1]; q++) d = v3_add(d, v3_scale(cco[b->idx[q]], b->cw[q]));
        out->co[v] = v3_add(in->co[v], v3_scale(d, vgroup_factor(in, g, ms->invert_vgroup, v)));
    }
    free(cco);
    return mod_deform_end(out, true);
}

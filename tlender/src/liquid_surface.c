// The liquid's surface on the CPU (liquid_internal.h): Zhu & Bridson's particle SDF (2005, "Animating sand as a
// fluid": phi(x) = |x - x_avg| - r with the kernel (1 - s^2)^3 over the particles within R) splatted on a grid
// mesh_scale times finer than the simulation's, smoothed (a few Laplacian passes in the narrow band), meshed by surface
// nets (a vertex per cell the surface crosses, at the mean of its edge crossings; a quad per crossed grid edge) and
// relaxed (Taubin's lambda/mu passes: no shrinking). Normals from the SDF's gradient. Deterministic: the slabs of the
// grid are filled from z-buckets of particles in index order, the vertices numbered in cell order.
#include <float.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "liquid_internal.h"
#include "platform.h"
#include "volume_grid.h"

typedef struct SGrid {
    int nx, ny, nz;      // nodes
    float hs;
    vec3 origin;         // node (0,0,0)
    float* phi;
    float r, R;          // particle radius and kernel radius (m)
} SGrid;

static inline size_t sidx(const SGrid* s, int i, int j, int k) { return (size_t)i + (size_t)s->nx * ((size_t)j + (size_t)s->ny * k); }
static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }

typedef struct SplatCtx {
    SGrid* g;
    const float *px, *py, *pz;
    const int* order;     // particles by z bucket
    const int* bstart;    // bucket starts (nb + 1)
    int nb;
    float bz;             // bucket height (m)
    float zlo;
    float* acc;           // 4 per node: sum k, sum k x, y, z
    int slab;             // nodes per slab
} SplatCtx;

static void splat_slab2(void* arg, int s) {
    SplatCtx* c = arg;
    SGrid* g = c->g;
    int k0 = s * c->slab, k1 = imin(k0 + c->slab, g->nz);
    if (k0 >= k1) return;
    float R = g->R, R2 = R * R, inv = 1.0f / g->hs;
    float z0 = g->origin.z + k0 * g->hs - R, z1 = g->origin.z + (k1 - 1) * g->hs + R;
    int b0 = imax(0, (int)floorf((z0 - c->zlo) / c->bz)), b1 = imin(c->nb - 1, (int)floorf((z1 - c->zlo) / c->bz));
    int reach = (int)ceilf(R * inv);
    for (int b = b0; b <= b1; b++)
        for (int q = c->bstart[b]; q < c->bstart[b + 1]; q++) {
            int p = c->order[q];
            float x = c->px[p], y = c->py[p], z = c->pz[p];
            int ci = (int)floorf((x - g->origin.x) * inv), cj = (int)floorf((y - g->origin.y) * inv), ck = (int)floorf((z - g->origin.z) * inv);
            int ka = imax(k0, ck - reach + 1), kb = imin(k1 - 1, ck + reach);
            int ja = imax(0, cj - reach + 1), jb = imin(g->ny - 1, cj + reach);
            int ia = imax(0, ci - reach + 1), ib = imin(g->nx - 1, ci + reach);
            for (int k = ka; k <= kb; k++) {
                float dz = g->origin.z + k * g->hs - z;
                for (int j = ja; j <= jb; j++) {
                    float dy = g->origin.y + j * g->hs - y;
                    float d2yz = dy * dy + dz * dz;
                    if (d2yz >= R2) continue;
                    for (int i = ia; i <= ib; i++) {
                        float dx = g->origin.x + i * g->hs - x;
                        float d2 = dx * dx + d2yz;
                        if (d2 >= R2) continue;
                        float t = 1.0f - d2 / R2;
                        float w = t * t * t;
                        float* a = c->acc + 4 * sidx(g, i, j, k);
                        a[0] += w, a[1] += w * x, a[2] += w * y, a[3] += w * z;
                    }
                }
            }
        }
}

typedef struct PhiCtx {
    SGrid* g;
    const float* acc;
    float* tmp;
} PhiCtx;

static void phi_slice(void* arg, int k) {
    PhiCtx* c = arg;
    SGrid* g = c->g;
    float far = 3.0f * g->R;
    for (int j = 0; j < g->ny; j++)
        for (int i = 0; i < g->nx; i++) {
            size_t id = sidx(g, i, j, k);
            const float* a = c->acc + 4 * id;
            if (a[0] <= 1e-12f) {
                g->phi[id] = far;
                continue;
            }
            float inv = 1.0f / a[0];
            float dx = g->origin.x + i * g->hs - a[1] * inv, dy = g->origin.y + j * g->hs - a[2] * inv, dz = g->origin.z + k * g->hs - a[3] * inv;
            g->phi[id] = sqrtf(dx * dx + dy * dy + dz * dz) - g->r;
        }
}

// One smoothing pass in the narrow band (the far values stay: holes don't open)
static void smooth_slice(void* arg, int k) {
    PhiCtx* c = arg;
    SGrid* g = c->g;
    float band = 3.0f * g->hs;
    for (int j = 0; j < g->ny; j++)
        for (int i = 0; i < g->nx; i++) {
            size_t id = sidx(g, i, j, k);
            float v = g->phi[id];
            if (fabsf(v) > band || i == 0 || j == 0 || k == 0 || i == g->nx - 1 || j == g->ny - 1 || k == g->nz - 1) {
                c->tmp[id] = v;
                continue;
            }
            float sum = g->phi[id - 1] + g->phi[id + 1] + g->phi[id - (size_t)g->nx] + g->phi[id + (size_t)g->nx] +
                        g->phi[id - (size_t)g->nx * g->ny] + g->phi[id + (size_t)g->nx * g->ny];
            c->tmp[id] = 0.5f * v + 0.5f * (sum / 6.0f);
        }
}

// The SDF of the particles on the surface grid (phi < 0 inside). False without memory or particles.
static bool build_sdf(const LqGrid* lg, const LiquidSettings* set, const float* px, const float* py, const float* pz, int count, SGrid* g) {
    memset(g, 0, sizeof *g);
    if (count <= 0) return false;
    int ms = set->mesh_scale < 1 ? 1 : set->mesh_scale > 4 ? 4 : set->mesh_scale;
    g->hs = lg->h / (float)ms;
    int ppa = set->particles_per_axis < 1 ? 1 : set->particles_per_axis;
    float spacing = lg->h / (float)ppa;
    float rad = set->mesh_radius > 0.05f ? set->mesh_radius : 1.0f;
    g->R = 2.0f * spacing * rad;
    g->r = 0.85f * spacing * rad;
    // the particles' box plus the kernel
    vec3 lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (int p = 0; p < count; p++) {
        lo = v3(fminf(lo.x, px[p]), fminf(lo.y, py[p]), fminf(lo.z, pz[p]));
        hi = v3(fmaxf(hi.x, px[p]), fmaxf(hi.y, py[p]), fmaxf(hi.z, pz[p]));
    }
    float m = g->R + 2.0f * g->hs;
    lo = v3_sub(lo, v3(m, m, m));
    hi = v3_add(hi, v3(m, m, m));
    // snap to the surface grid of the domain (the same nodes every frame: no swimming)
    vec3 o = lg->origin;
    lo = v3(o.x + floorf((lo.x - o.x) / g->hs) * g->hs, o.y + floorf((lo.y - o.y) / g->hs) * g->hs, o.z + floorf((lo.z - o.z) / g->hs) * g->hs);
    g->origin = lo;
    g->nx = (int)ceilf((hi.x - lo.x) / g->hs) + 1;
    g->ny = (int)ceilf((hi.y - lo.y) / g->hs) + 1;
    g->nz = (int)ceilf((hi.z - lo.z) / g->hs) + 1;
    if ((double)g->nx * g->ny * g->nz > 4.0e8) return false;
    size_t n = (size_t)g->nx * g->ny * g->nz;
    float* acc = calloc(n * 4, sizeof(float));
    g->phi = malloc(n * sizeof(float));
    if (!acc || !g->phi) {
        free(acc), free(g->phi);
        g->phi = NULL;
        return false;
    }
    // z buckets of the particles (counting sort, index order inside)
    float bz = g->R;
    int nb = (int)ceilf((hi.z - lo.z) / bz) + 1;
    int* bstart = calloc((size_t)nb + 1, sizeof(int));
    int* order = malloc(sizeof(int) * (size_t)count);
    int* bkt = malloc(sizeof(int) * (size_t)count);
    if (!bstart || !order || !bkt) {
        free(acc), free(g->phi), free(bstart), free(order), free(bkt);
        g->phi = NULL;
        return false;
    }
    for (int p = 0; p < count; p++) {
        int b = (int)floorf((pz[p] - lo.z) / bz);
        b = b < 0 ? 0 : b >= nb ? nb - 1 : b;
        bkt[p] = b;
        bstart[b + 1]++;
    }
    for (int b = 0; b < nb; b++) bstart[b + 1] += bstart[b];
    int* cur = malloc(sizeof(int) * (size_t)nb);
    if (cur) {
        memcpy(cur, bstart, sizeof(int) * (size_t)nb);
        for (int p = 0; p < count; p++) order[cur[bkt[p]]++] = p;
        free(cur);
    }
    free(bkt);
    SplatCtx sc = { g, px, py, pz, order, bstart, nb, bz, lo.z, acc, 4 };
    tl_parallel_for((g->nz + sc.slab - 1) / sc.slab, splat_slab2, &sc);
    free(order), free(bstart);
    PhiCtx pc = { g, acc, NULL };
    tl_parallel_for(g->nz, phi_slice, &pc);
    free(acc);
    int passes = set->mesh_smooth < 0 ? 0 : set->mesh_smooth; // past the slider too (time only)
    if (passes) {
        pc.tmp = malloc(n * sizeof(float));
        if (pc.tmp) {
            for (int it = 0; it < passes; it++) {
                tl_parallel_for(g->nz, smooth_slice, &pc);
                float* t = g->phi;
                g->phi = pc.tmp;
                pc.tmp = t;
            }
            free(pc.tmp);
        }
    }
    if (set->mesh_dilate != 0.0f)
        for (size_t i = 0; i < n; i++) g->phi[i] -= set->mesh_dilate * g->hs;
    return true;
}

// Gradient of phi by central differences at a world point (trilinear)
static float sample_phi(const SGrid* g, float x, float y, float z) {
    float fx = (x - g->origin.x) / g->hs, fy = (y - g->origin.y) / g->hs, fz = (z - g->origin.z) / g->hs;
    int i = (int)floorf(fx), j = (int)floorf(fy), k = (int)floorf(fz);
    i = imin(imax(i, 0), g->nx - 2), j = imin(imax(j, 0), g->ny - 2), k = imin(imax(k, 0), g->nz - 2);
    float tx = fminf(fmaxf(fx - i, 0.0f), 1.0f), ty = fminf(fmaxf(fy - j, 0.0f), 1.0f), tz = fminf(fmaxf(fz - k, 0.0f), 1.0f);
    float v = 0.0f;
    for (int q = 0; q < 8; q++) {
        int a = q & 1, b = (q >> 1) & 1, c = q >> 2;
        v += (a ? tx : 1 - tx) * (b ? ty : 1 - ty) * (c ? tz : 1 - tz) * g->phi[sidx(g, i + a, j + b, k + c)];
    }
    return v;
}

static vec3 phi_normal(const SGrid* g, vec3 p) {
    float e = 0.5f * g->hs;
    vec3 n = v3(sample_phi(g, p.x + e, p.y, p.z) - sample_phi(g, p.x - e, p.y, p.z),
                sample_phi(g, p.x, p.y + e, p.z) - sample_phi(g, p.x, p.y - e, p.z),
                sample_phi(g, p.x, p.y, p.z + e) - sample_phi(g, p.x, p.y, p.z - e));
    float l = v3_len(n);
    return l > 1e-12f ? v3_scale(n, 1.0f / l) : v3(0, 0, 1);
}

void lq_surface_free(LqSurface* m) {
    free(m->pos), free(m->nrm), free(m->quads);
    memset(m, 0, sizeof *m);
}

typedef struct VertCtx {
    const SGrid* g;
    int* cell_vert;   // per cell (nx-1)(ny-1)(nz-1): vertex index, -1
    int* slice_count; // vertices per slice
    float* pos;
    int pass;
} VertCtx;

static inline size_t cidx(const SGrid* g, int i, int j, int k) { return (size_t)i + (size_t)(g->nx - 1) * ((size_t)j + (size_t)(g->ny - 1) * k); }

// Cell vertices: pass 0 counts per slice, pass 1 numbers them (slice starts) and places them
static void vert_slice(void* arg, int k) {
    VertCtx* c = arg;
    const SGrid* g = c->g;
    static const int E[12][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
    int cnt = 0, next = c->pass ? c->slice_count[k] : 0;
    for (int j = 0; j < g->ny - 1; j++)
        for (int i = 0; i < g->nx - 1; i++) {
            float v[8];
            bool in = false, out = false;
            for (int q = 0; q < 8; q++) {
                v[q] = g->phi[sidx(g, i + (q & 1), j + ((q >> 1) & 1), k + (q >> 2))];
                if (v[q] < 0.0f) in = true;
                else out = true;
            }
            if (!in || !out) {
                if (c->pass) c->cell_vert[cidx(g, i, j, k)] = -1;
                continue;
            }
            if (!c->pass) {
                cnt++;
                continue;
            }
            float sx = 0, sy = 0, sz = 0;
            int ne = 0;
            for (int e = 0; e < 12; e++) {
                float a = v[E[e][0]], b = v[E[e][1]];
                if ((a < 0.0f) == (b < 0.0f)) continue;
                float t = a / (a - b);
                int qa = E[e][0], qb = E[e][1];
                sx += (qa & 1) + t * ((qb & 1) - (qa & 1));
                sy += ((qa >> 1) & 1) + t * (((qb >> 1) & 1) - ((qa >> 1) & 1));
                sz += (qa >> 2) + t * ((qb >> 2) - (qa >> 2));
                ne++;
            }
            int id = next++;
            c->cell_vert[cidx(g, i, j, k)] = id;
            c->pos[3 * (size_t)id + 0] = g->origin.x + (i + sx / ne) * g->hs;
            c->pos[3 * (size_t)id + 1] = g->origin.y + (j + sy / ne) * g->hs;
            c->pos[3 * (size_t)id + 2] = g->origin.z + (k + sz / ne) * g->hs;
        }
    if (!c->pass) c->slice_count[k] = cnt;
}

typedef struct QuadCtx {
    const SGrid* g;
    const int* cell_vert;
    int* slice_count;
    uint32_t* quads;
    int pass;
} QuadCtx;

// A quad per grid edge with a sign change, between the 4 cells around it, wound so its normal points out (to phi > 0)
static void quad_slice(void* arg, int k) {
    QuadCtx* c = arg;
    const SGrid* g = c->g;
    int cnt = 0, next = c->pass ? c->slice_count[k] : 0;
    for (int j = 0; j < g->ny; j++)
        for (int i = 0; i < g->nx; i++) {
            float v0 = g->phi[sidx(g, i, j, k)];
            for (int a = 0; a < 3; a++) {
                int i1 = i + (a == 0), j1 = j + (a == 1), k1 = k + (a == 2);
                if (i1 >= g->nx || j1 >= g->ny || k1 >= g->nz) continue;
                float v1 = g->phi[sidx(g, i1, j1, k1)];
                if ((v0 < 0.0f) == (v1 < 0.0f)) continue;
                // the 4 cells around the edge: offsets on the two other axes
                int b = (a + 1) % 3, d = (a + 2) % 3;
                int cells[4][3];
                int base[3] = { i, j, k };
                static const int ofs[4][2] = { { -1, -1 }, { 0, -1 }, { 0, 0 }, { -1, 0 } };
                bool ok = true;
                int vid[4];
                for (int q = 0; q < 4 && ok; q++) {
                    int cc[3] = { base[0], base[1], base[2] };
                    cc[b] += ofs[q][0];
                    cc[d] += ofs[q][1];
                    if (cc[0] < 0 || cc[1] < 0 || cc[2] < 0 || cc[0] >= g->nx - 1 || cc[1] >= g->ny - 1 || cc[2] >= g->nz - 1) {
                        ok = false;
                        break;
                    }
                    memcpy(cells[q], cc, sizeof cc);
                    if (c->pass) {
                        vid[q] = c->cell_vert[cidx(g, cc[0], cc[1], cc[2])];
                        if (vid[q] < 0) ok = false;
                    }
                }
                if (!ok) continue;
                if (!c->pass) {
                    cnt++;
                    continue;
                }
                uint32_t* o = c->quads + 4 * (size_t)next++;
                // edge goes from inside (v0 < 0) to outside: the ring (b,d) order is counter-clockwise seen from +a
                if (v0 < 0.0f) o[0] = (uint32_t)vid[0], o[1] = (uint32_t)vid[1], o[2] = (uint32_t)vid[2], o[3] = (uint32_t)vid[3];
                else o[0] = (uint32_t)vid[3], o[1] = (uint32_t)vid[2], o[2] = (uint32_t)vid[1], o[3] = (uint32_t)vid[0];
            }
        }
    if (!c->pass) c->slice_count[k] = cnt;
}

// Taubin smoothing over the quads' edges (lambda 0.5, mu -0.53)
void lq_surface_relax(LqSurface* m, int passes) {
    if (passes <= 0 || !m->vert_count) return;
    int nv = m->vert_count;
    int* deg = calloc((size_t)nv + 1, sizeof(int));
    if (!deg) return;
    for (int q = 0; q < m->quad_count; q++)
        for (int e = 0; e < 4; e++) deg[m->quads[4 * q + e] + 1] += 2;
    for (int v = 0; v < nv; v++) deg[v + 1] += deg[v];
    int* adj = malloc(sizeof(int) * (size_t)deg[nv] + 4);
    int* cur = malloc(sizeof(int) * (size_t)nv + 4);
    float* tmp = malloc(sizeof(float) * 3 * (size_t)nv);
    if (!adj || !cur || !tmp) {
        free(deg), free(adj), free(cur), free(tmp);
        return;
    }
    memcpy(cur, deg, sizeof(int) * (size_t)nv);
    for (int q = 0; q < m->quad_count; q++)
        for (int e = 0; e < 4; e++) {
            uint32_t a = m->quads[4 * q + e], b = m->quads[4 * q + (e + 1) % 4];
            adj[cur[a]++] = (int)b;
            adj[cur[b]++] = (int)a;
        }
    for (int it = 0; it < 2 * passes; it++) {
        float f = (it & 1) ? -0.53f : 0.5f;
        for (int v = 0; v < nv; v++) {
            int n = deg[v + 1] - deg[v];
            if (!n) {
                memcpy(tmp + 3 * v, m->pos + 3 * v, 12);
                continue;
            }
            float sx = 0, sy = 0, sz = 0;
            for (int e = deg[v]; e < deg[v + 1]; e++) sx += m->pos[3 * adj[e]], sy += m->pos[3 * adj[e] + 1], sz += m->pos[3 * adj[e] + 2];
            float inv = 1.0f / n;
            tmp[3 * v + 0] = m->pos[3 * v + 0] + f * (sx * inv - m->pos[3 * v + 0]);
            tmp[3 * v + 1] = m->pos[3 * v + 1] + f * (sy * inv - m->pos[3 * v + 1]);
            tmp[3 * v + 2] = m->pos[3 * v + 2] + f * (sz * inv - m->pos[3 * v + 2]);
        }
        memcpy(m->pos, tmp, sizeof(float) * 3 * (size_t)nv);
    }
    free(deg), free(adj), free(cur), free(tmp);
}

// Surface nets of an SDF (vertices, quads, the Taubin relaxation, the normals); frees g->phi.
static bool surface_nets(SGrid* gp, int relax, LqSurface* out) {
    SGrid g = *gp;
    size_t ncell = (size_t)(g.nx - 1) * (g.ny - 1) * (g.nz - 1);
    int* cell_vert = malloc(sizeof(int) * (ncell ? ncell : 1));
    int* sc = calloc((size_t)g.nz + 1, sizeof(int));
    if (!cell_vert || !sc) {
        free(cell_vert), free(sc), free(g.phi);
        return false;
    }
    VertCtx vc = { &g, cell_vert, sc, NULL, 0 };
    tl_parallel_for(g.nz - 1, vert_slice, &vc);
    int total = 0;
    for (int k = 0; k < g.nz - 1; k++) {
        int c = sc[k];
        sc[k] = total;
        total += c;
    }
    out->pos = malloc(sizeof(float) * 3 * (size_t)(total ? total : 1));
    if (!out->pos) {
        free(cell_vert), free(sc), free(g.phi);
        return false;
    }
    vc.pos = out->pos, vc.pass = 1;
    tl_parallel_for(g.nz - 1, vert_slice, &vc);
    out->vert_count = total;
    memset(sc, 0, sizeof(int) * ((size_t)g.nz + 1));
    QuadCtx qc = { &g, cell_vert, sc, NULL, 0 };
    tl_parallel_for(g.nz, quad_slice, &qc);
    int nq = 0;
    for (int k = 0; k < g.nz; k++) {
        int c = sc[k];
        sc[k] = nq;
        nq += c;
    }
    out->quads = malloc(sizeof(uint32_t) * 4 * (size_t)(nq ? nq : 1));
    if (!out->quads) {
        free(cell_vert), free(sc), free(g.phi);
        lq_surface_free(out);
        return false;
    }
    qc.quads = out->quads, qc.pass = 1;
    tl_parallel_for(g.nz, quad_slice, &qc);
    out->quad_count = nq;
    free(cell_vert), free(sc);
    lq_surface_relax(out, relax);
    out->nrm = malloc(sizeof(float) * 3 * (size_t)(total ? total : 1));
    if (out->nrm)
        for (int v = 0; v < total; v++) {
            vec3 n = phi_normal(&g, v3(out->pos[3 * v], out->pos[3 * v + 1], out->pos[3 * v + 2]));
            out->nrm[3 * v] = n.x, out->nrm[3 * v + 1] = n.y, out->nrm[3 * v + 2] = n.z;
        }
    free(g.phi);
    return out->nrm != NULL;
}

bool lq_surface_build(const LqGrid* lg, const LiquidSettings* set, const float* px, const float* py, const float* pz, int count,
                      LqSurface* out) {
    memset(out, 0, sizeof *out);
    SGrid g;
    if (!build_sdf(lg, set, px, py, pz, count, &g)) return count == 0;
    return surface_nets(&g, set->mesh_smooth_vertices, out);
}

bool lq_surface_from_grid(const VolumeGrid* vg, int relax, LqSurface* out) {
    memset(out, 0, sizeof *out);
    int lo[3], hi[3];
    if (vg->type != VG_FLOAT || !volume_grid_index_bounds(vg, lo, hi)) return false;
    // the voxels in index space, one around (the background outside)
    SGrid g;
    memset(&g, 0, sizeof g);
    g.nx = hi[0] - lo[0] + 3, g.ny = hi[1] - lo[1] + 3, g.nz = hi[2] - lo[2] + 3;
    g.hs = 1.0f;
    g.origin = v3((float)(lo[0] - 1), (float)(lo[1] - 1), (float)(lo[2] - 1));
    size_t n = (size_t)g.nx * g.ny * g.nz;
    if (n > ((size_t)1 << 31) || !(g.phi = malloc(sizeof(float) * n))) return false;
    bool fog = vg->grid_class != VG_CLASS_LEVEL_SET; // a density: the surface at 0.5
    for (int k = 0; k < g.nz; k++)
        for (int j = 0; j < g.ny; j++)
            for (int i = 0; i < g.nx; i++) {
                float v;
                volume_grid_get(vg, lo[0] - 1 + i, lo[1] - 1 + j, lo[2] - 1 + k, &v);
                g.phi[sidx(&g, i, j, k)] = fog ? 0.5f - v : v;
            }
    if (!surface_nets(&g, relax, out)) return false;
    // index -> world (normals by the inverse transpose)
    mat4 inv;
    if (!mat4_inverse(vg->xform, &inv)) inv = mat4_identity();
    for (int v = 0; v < out->vert_count; v++) {
        vec3 p = mat4_mul_point(vg->xform, v3(out->pos[3 * v], out->pos[3 * v + 1], out->pos[3 * v + 2]));
        out->pos[3 * v] = p.x, out->pos[3 * v + 1] = p.y, out->pos[3 * v + 2] = p.z;
        vec3 nn = v3(out->nrm[3 * v], out->nrm[3 * v + 1], out->nrm[3 * v + 2]);
        vec3 t = v3_norm(v3(inv.m[0] * nn.x + inv.m[1] * nn.y + inv.m[2] * nn.z, inv.m[4] * nn.x + inv.m[5] * nn.y + inv.m[6] * nn.z,
                            inv.m[8] * nn.x + inv.m[9] * nn.y + inv.m[10] * nn.z));
        out->nrm[3 * v] = t.x, out->nrm[3 * v + 1] = t.y, out->nrm[3 * v + 2] = t.z;
    }
    return true;
}

bool lq_surface_levelset(const LqGrid* lg, const LiquidSettings* set, const float* px, const float* py, const float* pz, int count,
                         VolumeGrid* out) {
    SGrid g;
    volume_grid_init(out, "surface", VG_FLOAT, lg->h / (float)(set->mesh_scale < 1 ? 1 : set->mesh_scale));
    out->grid_class = VG_CLASS_LEVEL_SET;
    if (!build_sdf(lg, set, px, py, pz, count, &g)) return count == 0;
    float band = 3.0f * g.hs;
    out->background[0] = band;
    // index (0,0,0) at the simulation grid's origin: voxel center (i,j,k) = origin + (i,j,k) * hs (OpenVDB's convention), so
    // the leaves line up across frames
    int oi = (int)lroundf((g.origin.x - lg->origin.x) / g.hs), oj = (int)lroundf((g.origin.y - lg->origin.y) / g.hs);
    int ok = (int)lroundf((g.origin.z - lg->origin.z) / g.hs);
    out->xform = mat4_mul(mat4_translate(lg->origin), mat4_scale(v3(g.hs, g.hs, g.hs)));
    bool fine = true;
    for (int k = 0; k < g.nz && fine; k++)
        for (int j = 0; j < g.ny && fine; j++)
            for (int i = 0; i < g.nx; i++) {
                float v = g.phi[sidx(&g, i, j, k)];
                if (fabsf(v) >= band) continue;
                if (!volume_grid_set(out, oi + i, oj + j, ok + k, &v)) {
                    fine = false;
                    break;
                }
            }
    free(g.phi);
    return fine;
}

// ---------------------------------------------------------------------------------------------------------------------
// Point attributes of the surface (velocity, age, foam) from the particles near each vertex
// ---------------------------------------------------------------------------------------------------------------------

// The points binned by cell (size `cell`) in a hash table of buckets, then summed per cell: a bucket holds the points
// of its cells (a collision shares a bucket, the cells stay apart by their coordinates). The aggregates of bucket b
// are at agg[start[b] .. start[b] + nagg[b]).
typedef struct CellAgg {
    int c[3];
    float n;           // points
    float p[3];        // mean position
    float v[3];        // sums
    float a;
} CellAgg;

typedef struct PtCells {
    uint32_t mask;
    float inv;
    uint32_t* start;   // mask + 2
    uint32_t* nagg;    // mask + 1
    uint32_t* items;   // point indices by bucket
    uint32_t* key;     // per point (UINT32_MAX: left out)
    CellAgg* agg;      // as many as points (at most one cell each)
    int count;
    const float *px, *py, *pz, *vx, *vy, *vz, *age;
} PtCells;

static inline uint32_t pt_key(int i, int j, int k, uint32_t mask) {
    return ((uint32_t)i * 73856093u ^ (uint32_t)j * 19349663u ^ (uint32_t)k * 83492791u) & mask;
}

static void pt_cells_free(PtCells* h) {
    free(h->start), free(h->nagg), free(h->items), free(h->key), free(h->agg);
    memset(h, 0, sizeof *h);
}

#define PT_BLOCK 8192

static void pt_key_block(void* arg, int b) {
    PtCells* h = arg;
    int p0 = b * PT_BLOCK, p1 = p0 + PT_BLOCK < h->count ? p0 + PT_BLOCK : h->count;
    for (int p = p0; p < p1; p++) {
        if (h->key[p] == UINT32_MAX) continue;
        h->key[p] = pt_key((int)floorf(h->px[p] * h->inv), (int)floorf(h->py[p] * h->inv), (int)floorf(h->pz[p] * h->inv), h->mask);
    }
}

static void pt_agg_block(void* arg, int b) {
    PtCells* h = arg;
    uint32_t b0 = (uint32_t)b * 4096u, b1 = b0 + 4096u <= h->mask + 1 ? b0 + 4096u : h->mask + 1;
    for (uint32_t k = b0; k < b1; k++) {
        uint32_t s = h->start[k], e = h->start[k + 1], n = 0;
        CellAgg* a = h->agg + s;
        for (uint32_t q = s; q < e; q++) {
            uint32_t p = h->items[q];
            int c[3] = { (int)floorf(h->px[p] * h->inv), (int)floorf(h->py[p] * h->inv), (int)floorf(h->pz[p] * h->inv) };
            uint32_t j = 0;
            while (j < n && (a[j].c[0] != c[0] || a[j].c[1] != c[1] || a[j].c[2] != c[2])) j++;
            if (j == n) {
                memset(&a[j], 0, sizeof a[j]);
                a[j].c[0] = c[0], a[j].c[1] = c[1], a[j].c[2] = c[2];
                n++;
            }
            a[j].n += 1.0f;
            a[j].p[0] += h->px[p], a[j].p[1] += h->py[p], a[j].p[2] += h->pz[p];
            if (h->vx) a[j].v[0] += h->vx[p], a[j].v[1] += h->vy[p], a[j].v[2] += h->vz[p];
            if (h->age) a[j].a += h->age[p];
        }
        for (uint32_t j = 0; j < n; j++) {
            float in = 1.0f / a[j].n;
            a[j].p[0] *= in, a[j].p[1] *= in, a[j].p[2] *= in;
        }
        h->nagg[k] = n;
    }
}

// keep[p] == 0 leaves point p out (NULL: all); vx and age may be NULL
static bool pt_cells_build(PtCells* h, const float* px, const float* py, const float* pz, const float* vx, const float* vy,
                           const float* vz, const float* age, const uint8_t* keep, int count, float cell) {
    memset(h, 0, sizeof *h);
    uint32_t t = 1024;
    while (t < (uint32_t)count / 8u && t < (1u << 30)) t <<= 1; // ~64 points per cell of the radius: ~8 buckets per cell
    h->mask = t - 1, h->inv = 1.0f / cell, h->count = count;
    h->px = px, h->py = py, h->pz = pz, h->vx = vx, h->vy = vy, h->vz = vz, h->age = age;
    h->start = calloc((size_t)t + 2, sizeof *h->start);
    h->nagg = calloc((size_t)t + 1, sizeof *h->nagg);
    h->key = malloc(sizeof *h->key * (size_t)(count ? count : 1));
    h->items = malloc(sizeof *h->items * (size_t)(count ? count : 1));
    h->agg = malloc(sizeof *h->agg * (size_t)(count ? count : 1));
    if (!h->start || !h->nagg || !h->key || !h->items || !h->agg) {
        pt_cells_free(h);
        return false;
    }
    for (int p = 0; p < count; p++) h->key[p] = keep && !keep[p] ? UINT32_MAX : 0;
    tl_parallel_for((count + PT_BLOCK - 1) / PT_BLOCK, pt_key_block, h);
    for (int p = 0; p < count; p++)
        if (h->key[p] != UINT32_MAX) h->start[h->key[p] + 2]++;
    for (uint32_t b = 0; b <= t; b++) h->start[b + 1] += h->start[b];
    for (int p = 0; p < count; p++)
        if (h->key[p] != UINT32_MAX) h->items[h->start[h->key[p] + 1]++] = (uint32_t)p;
    tl_parallel_for((int)((t + 4095u) / 4096u), pt_agg_block, h);
    return true;
}

// Sum of n * kern(|x - the cell's mean|) over the cells around x, and the velocity and age sums by the same kernel
static double pt_gather(const PtCells* h, float x, float y, float z, float r2, double sv[3], double* sa) {
    int ci = (int)floorf(x * h->inv), cj = (int)floorf(y * h->inv), ck = (int)floorf(z * h->inv);
    float inv_r2 = 1.0f / r2;
    double ws = 0;
    for (int dk = -1; dk <= 1; dk++)
        for (int dj = -1; dj <= 1; dj++)
            for (int di = -1; di <= 1; di++) {
                int c[3] = { ci + di, cj + dj, ck + dk };
                uint32_t key = pt_key(c[0], c[1], c[2], h->mask);
                const CellAgg* a = h->agg + h->start[key];
                for (uint32_t j = 0; j < h->nagg[key]; j++) {
                    if (a[j].c[0] != c[0] || a[j].c[1] != c[1] || a[j].c[2] != c[2]) continue;
                    float dx = a[j].p[0] - x, dy = a[j].p[1] - y, dz = a[j].p[2] - z;
                    float d2 = dx * dx + dy * dy + dz * dz;
                    if (d2 >= r2) continue;
                    float s = 1.0f - d2 * inv_r2, wk = s * s * s;
                    ws += wk * a[j].n;
                    if (sv) sv[0] += wk * a[j].v[0], sv[1] += wk * a[j].v[1], sv[2] += wk * a[j].v[2];
                    if (sa) *sa += wk * a[j].a;
                }
            }
    return ws;
}

typedef struct AttrCtx {
    const LqSurface* m;
    PtCells hp, hw;
    bool foam_on;
    float r2;
    float *vel, *age, *foam;
} AttrCtx;

#define ATTR_BLOCK 4096

static void attr_block(void* arg, int b) {
    AttrCtx* c = arg;
    int v0 = b * ATTR_BLOCK, v1 = v0 + ATTR_BLOCK < c->m->vert_count ? v0 + ATTR_BLOCK : c->m->vert_count;
    for (int v = v0; v < v1; v++) {
        float x = c->m->pos[3 * v], y = c->m->pos[3 * v + 1], z = c->m->pos[3 * v + 2];
        double sv[3] = { 0, 0, 0 }, sa = 0;
        double ws = pt_gather(&c->hp, x, y, z, c->r2, sv, &sa);
        double iw = ws > 0 ? 1.0 / ws : 0.0;
        c->vel[3 * v] = (float)(sv[0] * iw), c->vel[3 * v + 1] = (float)(sv[1] * iw), c->vel[3 * v + 2] = (float)(sv[2] * iw);
        c->age[v] = (float)(sa * iw);
        // two foam particles right at the vertex cover it
        double wf = c->foam_on ? pt_gather(&c->hw, x, y, z, c->r2, NULL, NULL) : 0.0;
        c->foam[v] = (float)(wf >= 2.0 ? 1.0 : wf * 0.5);
    }
}

bool lq_surface_attrs(const LqSurface* m, const LqParticles* p, const struct LqWhitewater* w, float radius, float* vel,
                      float* age, float* foam) {
    if (!m || !p || !vel || !age || !foam || radius <= 0) return false;
    // cells of the radius: the 27 around a vertex hold every point within it (each cell's points at their mean)
    float cell = radius;
    double ta = tl_time_seconds();
    AttrCtx c = { m, { 0 }, { 0 }, false, radius * radius, vel, age, foam };
    if (!pt_cells_build(&c.hp, p->px, p->py, p->pz, p->vx, p->vy, p->vz, p->age, NULL, p->count, cell)) return false;
    if (w && w->count) {
        uint8_t* keep = malloc((size_t)w->count);
        if (keep) {
            for (int q = 0; q < w->count; q++) keep[q] = w->type[q] == LQW_FOAM;
            c.foam_on = pt_cells_build(&c.hw, w->px, w->py, w->pz, NULL, NULL, NULL, NULL, keep, w->count, cell);
        }
        free(keep);
    }
    double tb = tl_time_seconds();
    tl_parallel_for((m->vert_count + ATTR_BLOCK - 1) / ATTR_BLOCK, attr_block, &c);
    if (getenv("LQ_ATTRPROF")) printf("    atributos: células %.1f ms, vértices %.1f ms\n", (tb - ta) * 1000, (tl_time_seconds() - tb) * 1000);
    pt_cells_free(&c.hp);
    pt_cells_free(&c.hw);
    return true;
}

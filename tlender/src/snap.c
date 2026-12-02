// Triangle BVH, snap grid and snap search (snap.h).
#include "snap.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

void snap_settings_default(SnapSettings* s) {
    memset(s, 0, sizeof *s);
    s->elements = SNAP_INCREMENT;
    s->target = SNAP_CLOSEST;
    s->increment = 1.0f;
}

// ---------------------------------------------------------------------------
// BVH
// ---------------------------------------------------------------------------

#define BVH_LEAF 8

void mesh_bvh_free(MeshBvh* b) {
    free(b->bmin);
    free(b->bmax);
    free(b->child);
    free(b->count);
    free(b->tris);
    memset(b, 0, sizeof *b);
}

static vec3 tri_vert(const Mesh* m, uint32_t t, int k) {
    const float* p = m->rverts[m->rindices[t * 3 + k]].pos;
    return v3(p[0], p[1], p[2]);
}

typedef struct BuildItem {
    uint32_t node, first, count;
} BuildItem;

bool mesh_bvh_build(MeshBvh* b, const Mesh* m) {
    mesh_bvh_free(b);
    uint32_t n = m->tri_count;
    b->mesh = m;
    b->revision = m->revision;
    if (!n) return true;
    uint32_t cap = 2 * n + 1;
    b->bmin = malloc(sizeof *b->bmin * cap);
    b->bmax = malloc(sizeof *b->bmax * cap);
    b->child = malloc(sizeof *b->child * cap);
    b->count = malloc(sizeof *b->count * cap);
    b->tris = malloc(sizeof *b->tris * n);
    float (*cen)[3] = malloc(sizeof *cen * n);
    BuildItem* stack = malloc(sizeof *stack * 128);
    if (!b->bmin || !b->bmax || !b->child || !b->count || !b->tris || !cen || !stack) {
        free(cen);
        free(stack);
        mesh_bvh_free(b);
        return false;
    }
    for (uint32_t t = 0; t < n; t++) {
        b->tris[t] = t;
        vec3 a = tri_vert(m, t, 0), c = tri_vert(m, t, 1), d = tri_vert(m, t, 2);
        cen[t][0] = (a.x + c.x + d.x) / 3.0f;
        cen[t][1] = (a.y + c.y + d.y) / 3.0f;
        cen[t][2] = (a.z + c.z + d.z) / 3.0f;
    }
    b->node_count = 1;
    int sp = 0;
    stack[sp++] = (BuildItem){ 0, 0, n };
    while (sp) {
        BuildItem it = stack[--sp];
        float lo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, hi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
        float clo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, chi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
        for (uint32_t i = it.first; i < it.first + it.count; i++) {
            uint32_t t = b->tris[i];
            for (int k = 0; k < 3; k++) {
                vec3 p = tri_vert(m, t, k);
                float pv[3] = { p.x, p.y, p.z };
                for (int a = 0; a < 3; a++) {
                    lo[a] = pv[a] < lo[a] ? pv[a] : lo[a];
                    hi[a] = pv[a] > hi[a] ? pv[a] : hi[a];
                }
            }
            for (int a = 0; a < 3; a++) {
                clo[a] = cen[t][a] < clo[a] ? cen[t][a] : clo[a];
                chi[a] = cen[t][a] > chi[a] ? cen[t][a] : chi[a];
            }
        }
        memcpy(b->bmin[it.node], lo, sizeof lo);
        memcpy(b->bmax[it.node], hi, sizeof hi);
        if (it.count <= BVH_LEAF || sp >= 120) {
            b->child[it.node] = it.first;
            b->count[it.node] = (uint16_t)(it.count > 65535 ? 65535 : it.count);
            continue;
        }
        int axis = 0;
        for (int a = 1; a < 3; a++)
            if (chi[a] - clo[a] > chi[axis] - clo[axis]) axis = a;
        float split = 0.5f * (clo[axis] + chi[axis]);
        // partition by the middle of the centroids' extent (falls back to halves)
        uint32_t i = it.first, j = it.first + it.count;
        while (i < j) {
            if (cen[b->tris[i]][axis] < split) {
                i++;
            } else {
                j--;
                uint32_t tmp = b->tris[i];
                b->tris[i] = b->tris[j];
                b->tris[j] = tmp;
            }
        }
        uint32_t left = i - it.first;
        if (left == 0 || left == it.count) left = it.count / 2;
        uint32_t c0 = b->node_count;
        b->node_count += 2;
        b->child[it.node] = c0;
        b->count[it.node] = 0;
        stack[sp++] = (BuildItem){ c0, it.first, left };
        stack[sp++] = (BuildItem){ c0 + 1, it.first + left, it.count - left };
    }
    free(cen);
    free(stack);
    return true;
}

static bool ray_box(const float* lo, const float* hi, vec3 ro, vec3 inv, float tmax) {
    float t0 = 0.0f, t1 = tmax;
    float o[3] = { ro.x, ro.y, ro.z }, iv[3] = { inv.x, inv.y, inv.z };
    for (int a = 0; a < 3; a++) {
        float ta = (lo[a] - o[a]) * iv[a], tb = (hi[a] - o[a]) * iv[a];
        if (ta > tb) {
            float t = ta;
            ta = tb;
            tb = t;
        }
        t0 = ta > t0 ? ta : t0;
        t1 = tb < t1 ? tb : t1;
        if (t0 > t1) return false;
    }
    return true;
}

static float ray_tri(vec3 ro, vec3 rd, vec3 a, vec3 b, vec3 c) {
    vec3 e1 = v3_sub(b, a), e2 = v3_sub(c, a);
    vec3 p = v3_cross(rd, e2);
    float det = v3_dot(e1, p);
    if (fabsf(det) < 1e-12f) return -1.0f;
    float inv = 1.0f / det;
    vec3 s = v3_sub(ro, a);
    float u = v3_dot(s, p) * inv;
    if (u < 0.0f || u > 1.0f) return -1.0f;
    vec3 q = v3_cross(s, e1);
    float v = v3_dot(rd, q) * inv;
    if (v < 0.0f || u + v > 1.0f) return -1.0f;
    float t = v3_dot(e2, q) * inv;
    return t > 0.0f ? t : -1.0f;
}

float mesh_bvh_ray(const MeshBvh* b, vec3 ro, vec3 rd, uint32_t* face, vec3* hit) {
    if (!b->node_count || !b->mesh) return -1.0f;
    const Mesh* m = b->mesh;
    vec3 inv = v3(rd.x != 0.0f ? 1.0f / rd.x : 1e30f, rd.y != 0.0f ? 1.0f / rd.y : 1e30f, rd.z != 0.0f ? 1.0f / rd.z : 1e30f);
    uint32_t stack[128];
    int sp = 0;
    stack[sp++] = 0;
    float best = FLT_MAX;
    uint32_t best_t = UINT32_MAX;
    while (sp) {
        uint32_t nd = stack[--sp];
        if (!ray_box(b->bmin[nd], b->bmax[nd], ro, inv, best)) continue;
        if (b->count[nd]) {
            for (uint32_t i = b->child[nd]; i < b->child[nd] + b->count[nd]; i++) {
                uint32_t t = b->tris[i];
                float d = ray_tri(ro, rd, tri_vert(m, t, 0), tri_vert(m, t, 1), tri_vert(m, t, 2));
                if (d > 0.0f && d < best) {
                    best = d;
                    best_t = t;
                }
            }
        } else if (sp < 126) {
            stack[sp++] = b->child[nd];
            stack[sp++] = b->child[nd] + 1;
        }
    }
    if (best_t == UINT32_MAX) return -1.0f;
    if (face) *face = m->tri_face[best_t];
    if (hit) *hit = v3_add(ro, v3_scale(rd, best));
    return best;
}

// ---------------------------------------------------------------------------
// Snap grid
// ---------------------------------------------------------------------------

#define EDGE_BIT 0x80000000u
#define GRID_CELL 24.0f

void snap_grid_free(SnapGrid* g) {
    free(g->start);
    free(g->items);
    free(g->vpix);
    free(g->vbase);
    memset(g, 0, sizeof *g);
}

static int cell_of(const SnapGrid* g, float x, float y, int* cx, int* cy) {
    *cx = (int)floorf((x - g->x0) / g->cell);
    *cy = (int)floorf((y - g->y0) / g->cell);
    return *cx >= 0 && *cy >= 0 && *cx < g->cols && *cy < g->rows;
}

bool snap_grid_build(SnapGrid* g, const View3D* v, const SnapSource* src, int n, uint8_t elements) {
    memset(g, 0, sizeof *g);
    if (n > 16) n = 16;
    g->source_count = n;
    memcpy(g->src, src, sizeof *src * (size_t)n);
    g->cell = GRID_CELL;
    g->x0 = v->x;
    g->y0 = v->y;
    g->cols = (int)(v->w / g->cell) + 1;
    g->rows = (int)(v->h / g->cell) + 1;
    uint32_t nv = 0;
    g->vbase = malloc(sizeof *g->vbase * (size_t)(n + 1));
    if (!g->vbase) return false;
    for (int s = 0; s < n; s++) {
        g->vbase[s] = nv;
        nv += src[s].mesh->vert_count;
    }
    g->vbase[n] = nv;
    g->vpix = malloc(sizeof *g->vpix * (nv + 1));
    uint32_t ncell = (uint32_t)(g->cols * g->rows);
    g->start = calloc(ncell + 2, sizeof *g->start);
    if (!g->vpix || !g->start) {
        snap_grid_free(g);
        return false;
    }
    for (int s = 0; s < n; s++) {
        const Mesh* m = src[s].mesh;
        for (uint32_t i = 0; i < m->vert_count; i++) {
            float x, y;
            vec3 w = mat4_mul_point(src[s].obj, m->co[i]);
            if (view3d_project(v, w, &x, &y)) {
                g->vpix[g->vbase[s] + i][0] = x;
                g->vpix[g->vbase[s] + i][1] = y;
            } else {
                g->vpix[g->vbase[s] + i][0] = g->vpix[g->vbase[s] + i][1] = NAN;
            }
        }
    }
    // two passes: count then fill (vertices in their cell, edges in the cells along them, at most 32)
    bool want_v = elements & SNAP_VERTEX, want_e = elements & (SNAP_EDGE | SNAP_EDGE_MID | SNAP_PERP);
    for (int pass = 0; pass < 2; pass++) {
        uint32_t* at = NULL;
        if (pass == 1) {
            for (uint32_t c = 0; c < ncell; c++) g->start[c + 1] += g->start[c];
            g->item_count = g->start[ncell];
            g->items = malloc(sizeof *g->items * (g->item_count + 1));
            at = malloc(sizeof *at * (ncell + 1));
            if (!g->items || !at) {
                free(at);
                snap_grid_free(g);
                return false;
            }
            memcpy(at, g->start, sizeof *at * ncell);
        }
        for (int s = 0; s < n; s++) {
            const Mesh* m = src[s].mesh;
            if (want_v)
                for (uint32_t i = 0; i < m->vert_count; i++) {
                    if (src[s].skip_verts && src[s].skip_verts[i]) continue;
                    const float* p = g->vpix[g->vbase[s] + i];
                    int cx, cy;
                    if (isnan(p[0]) || !cell_of(g, p[0], p[1], &cx, &cy)) continue;
                    uint32_t c = (uint32_t)(cy * g->cols + cx);
                    if (pass == 0) g->start[c + 1]++;
                    else g->items[at[c]++] = ((uint32_t)s << 27) | i;
                }
            if (want_e)
                for (uint32_t e = 0; e < m->edge_count; e++) {
                    uint32_t a = m->edges[e][0], b = m->edges[e][1];
                    if (src[s].skip_verts && (src[s].skip_verts[a] || src[s].skip_verts[b])) continue;
                    const float* pa = g->vpix[g->vbase[s] + a];
                    const float* pb = g->vpix[g->vbase[s] + b];
                    if (isnan(pa[0]) || isnan(pb[0])) continue;
                    float len = hypotf(pb[0] - pa[0], pb[1] - pa[1]);
                    int steps = (int)(len / (g->cell * 0.5f)) + 1;
                    if (steps > 32) steps = 32;
                    int last = -1;
                    for (int k = 0; k <= steps; k++) {
                        float tt = (float)k / (float)steps;
                        int cx, cy;
                        if (!cell_of(g, pa[0] + (pb[0] - pa[0]) * tt, pa[1] + (pb[1] - pa[1]) * tt, &cx, &cy)) continue;
                        int c = cy * g->cols + cx;
                        if (c == last) continue;
                        last = c;
                        if (pass == 0) g->start[c + 1]++;
                        else g->items[at[c]++] = EDGE_BIT | ((uint32_t)s << 27) | e;
                    }
                }
        }
        free(at);
    }
    return true;
}

static float seg_dist(float px, float py, const float* a, const float* b, float* tt) {
    float dx = b[0] - a[0], dy = b[1] - a[1];
    float l2 = dx * dx + dy * dy;
    float t = l2 > 0.0f ? ((px - a[0]) * dx + (py - a[1]) * dy) / l2 : 0.0f;
    t = clampf(t, 0.0f, 1.0f);
    *tt = t;
    return hypotf(px - (a[0] + dx * t), py - (a[1] + dy * t));
}

SnapHit snap_find(const SnapGrid* g, const View3D* v, float mx, float my, float radius, uint8_t elements, const vec3* from) {
    SnapHit h;
    memset(&h, 0, sizeof h);
    float best_v = radius, best_m = radius, best_e = radius;
    int bv_s = -1, bm_s = -1, be_s = -1;
    uint32_t bv_i = 0, bm_i = 0, be_i = 0;
    float be_t = 0.0f;
    int cx0, cy0, cx1, cy1;
    cx0 = (int)floorf((mx - radius - g->x0) / g->cell);
    cy0 = (int)floorf((my - radius - g->y0) / g->cell);
    cx1 = (int)floorf((mx + radius - g->x0) / g->cell);
    cy1 = (int)floorf((my + radius - g->y0) / g->cell);
    for (int cy = cy0 < 0 ? 0 : cy0; cy <= cy1 && cy < g->rows; cy++)
        for (int cx = cx0 < 0 ? 0 : cx0; cx <= cx1 && cx < g->cols; cx++) {
            uint32_t c = (uint32_t)(cy * g->cols + cx);
            for (uint32_t k = g->start[c]; k < g->start[c + 1]; k++) {
                uint32_t it = g->items[k];
                int s = (int)((it >> 27) & 15);
                uint32_t idx = it & 0x07FFFFFFu;
                const Mesh* m = g->src[s].mesh;
                if (!(it & EDGE_BIT)) {
                    const float* p = g->vpix[g->vbase[s] + idx];
                    float d = hypotf(p[0] - mx, p[1] - my);
                    if (d < best_v) {
                        best_v = d;
                        bv_s = s;
                        bv_i = idx;
                    }
                } else {
                    const float* pa = g->vpix[g->vbase[s] + m->edges[idx][0]];
                    const float* pb = g->vpix[g->vbase[s] + m->edges[idx][1]];
                    float mid[2] = { (pa[0] + pb[0]) * 0.5f, (pa[1] + pb[1]) * 0.5f };
                    float dm = hypotf(mid[0] - mx, mid[1] - my);
                    if ((elements & SNAP_EDGE_MID) && dm < best_m) {
                        best_m = dm;
                        bm_s = s;
                        bm_i = idx;
                    }
                    float tt;
                    float d = seg_dist(mx, my, pa, pb, &tt);
                    if ((elements & (SNAP_EDGE | SNAP_PERP)) && d < best_e) {
                        best_e = d;
                        be_s = s;
                        be_i = idx;
                        be_t = tt;
                    }
                }
            }
        }
    if ((elements & SNAP_VERTEX) && bv_s >= 0) {
        h.found = true;
        h.kind = SNAP_VERTEX;
        h.source = bv_s;
        h.index = bv_i;
        h.co = mat4_mul_point(g->src[bv_s].obj, g->src[bv_s].mesh->co[bv_i]);
        return h;
    }
    if (bm_s >= 0) {
        const Mesh* m = g->src[bm_s].mesh;
        h.found = true;
        h.kind = SNAP_EDGE_MID;
        h.source = bm_s;
        h.index = bm_i;
        h.co = mat4_mul_point(g->src[bm_s].obj, v3_scale(v3_add(m->co[m->edges[bm_i][0]], m->co[m->edges[bm_i][1]]), 0.5f));
        return h;
    }
    if (be_s >= 0) {
        const Mesh* m = g->src[be_s].mesh;
        vec3 a = mat4_mul_point(g->src[be_s].obj, m->co[m->edges[be_i][0]]);
        vec3 b = mat4_mul_point(g->src[be_s].obj, m->co[m->edges[be_i][1]]);
        h.found = true;
        h.source = be_s;
        h.index = be_i;
        if ((elements & SNAP_PERP) && from) { // the foot of the perpendicular from the moving point
            vec3 d = v3_sub(b, a);
            float l2 = v3_dot(d, d);
            float t = l2 > 0.0f ? clampf(v3_dot(v3_sub(*from, a), d) / l2, 0.0f, 1.0f) : 0.0f;
            h.kind = SNAP_PERP;
            h.co = v3_add(a, v3_scale(d, t));
        } else {
            // the point of the edge under the mouse: along the view ray's closest approach (screen t is not linear in
            // perspective, so use the ray)
            vec3 ro, rd;
            view3d_ray(v, mx, my, &ro, &rd);
            vec3 d = v3_sub(b, a), w0 = v3_sub(a, ro);
            float aa = v3_dot(d, d), bb = v3_dot(d, rd), cc = v3_dot(rd, rd), dd = v3_dot(d, w0), ee = v3_dot(rd, w0);
            float den = aa * cc - bb * bb;
            float t = den > 1e-12f ? (bb * ee - cc * dd) / den : be_t;
            h.kind = SNAP_EDGE;
            h.co = v3_add(a, v3_scale(d, clampf(t, 0.0f, 1.0f)));
        }
        return h;
    }
    if (elements & SNAP_FACE) {
        vec3 ro, rd;
        view3d_ray(v, mx, my, &ro, &rd);
        float best = FLT_MAX;
        for (int s = 0; s < g->source_count; s++) {
            if (!g->src[s].bvh) continue;
            mat4 inv;
            if (!mat4_inverse(g->src[s].obj, &inv)) continue;
            vec3 lo = mat4_mul_point(inv, ro), ld = mat4_mul_dir(inv, rd);
            uint32_t f;
            vec3 hit;
            float t = mesh_bvh_ray(g->src[s].bvh, lo, ld, &f, &hit);
            if (t <= 0.0f) continue;
            vec3 n = mesh_face_normal(g->src[s].mesh, f);
            // back on the face's plane (a far ray origin, as in orthographic views, loses float precision)
            const Mesh* fm = g->src[s].mesh;
            vec3 p0 = fm->co[fm->loops[fm->face_start[f]]];
            hit = v3_sub(hit, v3_scale(n, v3_dot(v3_sub(hit, p0), n)));
            vec3 w = mat4_mul_point(g->src[s].obj, hit);
            float dist = v3_len(v3_sub(w, ro));
            if (dist >= best) continue;
            vec3 wn = v3_norm(mat4_mul_dir(g->src[s].obj, n));
            best = dist;
            h.found = true;
            h.kind = SNAP_FACE;
            h.co = w;
            h.normal = wn;
            h.source = s;
            h.index = f;
        }
    }
    return h;
}

// Emitters and colliders voxelized for a step (smoke.h's SmokeFrameEmitter): weights 0..1 over a box of cells of the
// domain's virtual grid, from EmberGen-like shape primitives (signed distance functions in the object's space), meshes
// (closed ones: inside by ray parity along X per row, plus a band outside the surface; open ones: the band only),
// particles (spheres) and curves (capsules along the polyline).
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "smoke_emit.h"
#include "smoke_internal.h"

static float sdf_shape(int shape, vec3 p) {
    switch (shape) {
    case SMOKE_SHAPE_SPHERE: return v3_len(p) - 1.0f;
    case SMOKE_SHAPE_BOX: {
        vec3 q = v3(fabsf(p.x) - 1.0f, fabsf(p.y) - 1.0f, fabsf(p.z) - 1.0f);
        vec3 m = v3(fmaxf(q.x, 0.0f), fmaxf(q.y, 0.0f), fmaxf(q.z, 0.0f));
        return v3_len(m) + fminf(fmaxf(q.x, fmaxf(q.y, q.z)), 0.0f);
    }
    case SMOKE_SHAPE_CYLINDER: { // radius 1, from z -1 to 1 (Blender's cylinder)
        float dr = sqrtf(p.x * p.x + p.y * p.y) - 1.0f, dz = fabsf(p.z) - 1.0f;
        return fminf(fmaxf(dr, dz), 0.0f) + sqrtf(fmaxf(dr, 0.0f) * fmaxf(dr, 0.0f) + fmaxf(dz, 0.0f) * fmaxf(dz, 0.0f));
    }
    case SMOKE_SHAPE_CONE: { // base radius 1 at z -1, apex at z 1 (Blender's cone)
        float r = sqrtf(p.x * p.x + p.y * p.y);
        // 2D: the triangle (0, 1) apex, (1, -1) base corner, (0, -1)
        float qx = r, qy = p.z;
        float ax = 0.0f, ay = 1.0f, bx = 1.0f, by = -1.0f;
        float ex = bx - ax, ey = by - ay, t = ((qx - ax) * ex + (qy - ay) * ey) / (ex * ex + ey * ey);
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        float dx = qx - (ax + ex * t), dy = qy - (ay + ey * t);
        float d_side = sqrtf(dx * dx + dy * dy);
        float d_base = qy < -1.0f ? (r <= 1.0f ? -1.0f - qy : sqrtf((r - 1) * (r - 1) + (qy + 1) * (qy + 1))) : 1e30f;
        float d = fminf(d_side, d_base);
        bool inside = qy >= -1.0f && qy <= 1.0f && r <= (1.0f - qy) * 0.5f;
        if (inside) d = -fminf(d_side, qy + 1.0f);
        return d;
    }
    case SMOKE_SHAPE_TORUS: { // major radius 0.75, minor 0.25 (Blender's torus)
        float q = sqrtf(p.x * p.x + p.y * p.y) - 0.75f;
        return sqrtf(q * q + p.z * p.z) - 0.25f;
    }
    case SMOKE_SHAPE_CAPSULE: { // radius 0.5, segment from z -0.5 to 0.5
        float z = p.z < -0.5f ? -0.5f : p.z > 0.5f ? 0.5f : p.z;
        return v3_len(v3(p.x, p.y, p.z - z)) - 0.5f;
    }
    default: return 1e30f;
    }
}

static bool alloc_em(SmokeFrameEmitter* e, const int lo[3], const int hi[3], bool normals) {
    for (int a = 0; a < 3; a++) {
        e->lo[a] = lo[a];
        e->dim[a] = hi[a] - lo[a] + 1;
        if (e->dim[a] <= 0) return false;
    }
    size_t n = (size_t)e->dim[0] * e->dim[1] * e->dim[2];
    e->weight = calloc(n, sizeof(float));
    e->normal = normals ? calloc(n * 3, sizeof(float)) : NULL;
    return e->weight && (!normals || e->normal);
}

// The box of virtual cells a domain-frame bounding box covers (plus pad cells), clipped to the grid. False when empty.
static bool cell_box(const SmokeGrid* g, vec3 bmin, vec3 bmax, float pad, int lo[3], int hi[3]) {
    float bl[3] = { bmin.x, bmin.y, bmin.z }, bh[3] = { bmax.x, bmax.y, bmax.z }, gl[3] = { g->lo.x, g->lo.y, g->lo.z };
    for (int a = 0; a < 3; a++) {
        lo[a] = (int)floorf((bl[a] - gl[a]) / g->h - 0.5f - pad);
        hi[a] = (int)ceilf((bh[a] - gl[a]) / g->h - 0.5f + pad);
        if (lo[a] < 0) lo[a] = 0;
        if (hi[a] > g->vres[a] - 1) hi[a] = g->vres[a] - 1;
        if (hi[a] < lo[a]) return false;
    }
    return true;
}

static vec3 cell_center(const SmokeGrid* g, int i, int j, int k) {
    return v3(g->lo.x + ((float)i + 0.5f) * g->h, g->lo.y + ((float)j + 0.5f) * g->h, g->lo.z + ((float)k + 0.5f) * g->h);
}

typedef struct ShapeJob {
    SmokeFrameEmitter* e;
    const SmokeGrid* g;
    mat4 inv;
    int shape;
    float scale, thickness;
    bool normals;
    int lo0, lo1, lo2;
} ShapeJob;

// Slices k in [start, end) of a shape's weights (and normals).
static void shape_rows(void* user, int start, int end) {
    const ShapeJob* J = user;
    SmokeFrameEmitter* e = J->e;
    const SmokeGrid* g = J->g;
    mat4 inv = J->inv;
    int shape = J->shape;
    float scale = J->scale, thickness = J->thickness, h = g->h;
    bool normals = J->normals;
    int lo[3] = { J->lo0, J->lo1, J->lo2 };
    for (int k = start; k < end; k++)
        for (int j = 0; j < e->dim[1]; j++)
            for (int i = 0; i < e->dim[0]; i++) {
                vec3 pw = cell_center(g, lo[0] + i, lo[1] + j, lo[2] + k);
                vec3 p = mat4_mul_point(inv, pw);
                float d = sdf_shape(shape, p) * scale; // m
                // inside, anti-aliased over one cell; the band outside fades to zero at `thickness`
                float w = 0.5f - d / h;
                w = w < 0 ? 0 : w > 1 ? 1 : w;
                if (thickness > 0.0f && d > 0.0f && d < thickness) w = fmaxf(w, 1.0f - d / thickness);
                size_t idx = (size_t)i + (size_t)e->dim[0] * ((size_t)j + (size_t)e->dim[1] * k);
                e->weight[idx] = w;
                if (normals && w > 0.0f) {
                    float eps = 0.01f;
                    vec3 gr = v3(sdf_shape(shape, v3(p.x + eps, p.y, p.z)) - sdf_shape(shape, v3(p.x - eps, p.y, p.z)),
                                 sdf_shape(shape, v3(p.x, p.y + eps, p.z)) - sdf_shape(shape, v3(p.x, p.y - eps, p.z)),
                                 sdf_shape(shape, v3(p.x, p.y, p.z + eps)) - sdf_shape(shape, v3(p.x, p.y, p.z - eps)));
                    // object-space gradient to the domain frame: the inverse transpose
                    vec3 n = v3(inv.m[0] * gr.x + inv.m[1] * gr.y + inv.m[2] * gr.z, inv.m[4] * gr.x + inv.m[5] * gr.y + inv.m[6] * gr.z,
                                inv.m[8] * gr.x + inv.m[9] * gr.y + inv.m[10] * gr.z);
                    float l = v3_len(n);
                    if (l > 0.0f) n = v3_scale(n, 1.0f / l);
                    e->normal[idx * 3] = n.x, e->normal[idx * 3 + 1] = n.y, e->normal[idx * 3 + 2] = n.z;
                }
            }
}

bool smoke_emit_shape(SmokeFrameEmitter* e, const SmokeGrid* g, int shape, mat4 obj_to_domain, float thickness, bool normals) {
    memset(e, 0, sizeof *e);
    mat4 inv;
    if (!mat4_inverse(obj_to_domain, &inv)) return false;
    // metric scale of the object (distances in its space -> m): the mean axis length
    float sx = v3_len(mat4_mul_dir(obj_to_domain, v3(1, 0, 0))), sy = v3_len(mat4_mul_dir(obj_to_domain, v3(0, 1, 0)));
    float sz = v3_len(mat4_mul_dir(obj_to_domain, v3(0, 0, 1)));
    float scale = (sx + sy + sz) / 3.0f;
    if (scale <= 0.0f) return false;
    vec3 bmin = v3(1e30f, 1e30f, 1e30f), bmax = v3(-1e30f, -1e30f, -1e30f);
    for (int c = 0; c < 8; c++) {
        vec3 p = mat4_mul_point(obj_to_domain, v3((c & 1) ? 1.0f : -1.0f, (c & 2) ? 1.0f : -1.0f, (c & 4) ? 1.0f : -1.0f));
        bmin = v3(fminf(bmin.x, p.x), fminf(bmin.y, p.y), fminf(bmin.z, p.z));
        bmax = v3(fmaxf(bmax.x, p.x), fmaxf(bmax.y, p.y), fmaxf(bmax.z, p.z));
    }
    int lo[3], hi[3];
    if (!cell_box(g, bmin, bmax, thickness / g->h + 1.5f, lo, hi)) return false;
    if (!alloc_em(e, lo, hi, normals)) {
        smoke_emit_free(e);
        return false;
    }
    float h = g->h;
    ShapeJob J = { e, g, inv, shape, scale, thickness, normals, lo[0], lo[1], lo[2] };
    smoke_par_rows(e->dim[2], 1, shape_rows, &J);
    // A shape smaller than a cell still emits: its volume as a fraction of the cell around its center (a candle's wick in
    // a coarse domain; sub-voxel emitters of EmberGen).
    size_t total = (size_t)e->dim[0] * e->dim[1] * e->dim[2];
    float wmax = 0.0f;
    for (size_t q = 0; q < total; q++) wmax = fmaxf(wmax, e->weight[q]);
    if (wmax < 0.05f) {
        static const float UNIT_VOLUME[] = { 0.0f, 4.18879f, 8.0f, 6.28319f, 2.09440f, 0.92528f, 1.30900f };
        float vol = shape > 0 && shape < (int)(sizeof UNIT_VOLUME / sizeof *UNIT_VOLUME) ? UNIT_VOLUME[shape] * sx * sy * sz : 0.0f;
        vec3 c = mat4_mul_point(obj_to_domain, v3(0, 0, 0));
        int ci = (int)floorf((c.x - g->lo.x) / h), cj = (int)floorf((c.y - g->lo.y) / h), ck = (int)floorf((c.z - g->lo.z) / h);
        ci -= lo[0], cj -= lo[1], ck -= lo[2];
        if (vol > 0.0f && ci >= 0 && cj >= 0 && ck >= 0 && ci < e->dim[0] && cj < e->dim[1] && ck < e->dim[2]) {
            size_t idx = (size_t)ci + (size_t)e->dim[0] * ((size_t)cj + (size_t)e->dim[1] * ck);
            e->weight[idx] = fmaxf(e->weight[idx], fminf(vol / (h * h * h), 1.0f));
            if (normals) e->normal[idx * 3] = 0.0f, e->normal[idx * 3 + 1] = 0.0f, e->normal[idx * 3 + 2] = 1.0f;
        }
    }
    return true;
}

// --- Meshes -------------------------------------------------------------------------------------------------------------

static float point_tri_dist2(vec3 p, vec3 a, vec3 b, vec3 c, vec3* closest) {
    // Ericson's closest point on a triangle
    vec3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_sub(p, a);
    float d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    vec3 q;
    if (d1 <= 0 && d2 <= 0) q = a;
    else {
        vec3 bp = v3_sub(p, b);
        float d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
        if (d3 >= 0 && d4 <= d3) q = b;
        else {
            float vc = d1 * d4 - d3 * d2;
            if (vc <= 0 && d1 >= 0 && d3 <= 0) q = v3_add(a, v3_scale(ab, d1 / (d1 - d3)));
            else {
                vec3 cp = v3_sub(p, c);
                float d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
                if (d6 >= 0 && d5 <= d6) q = c;
                else {
                    float vb = d5 * d2 - d1 * d6;
                    if (vb <= 0 && d2 >= 0 && d6 <= 0) q = v3_add(a, v3_scale(ac, d2 / (d2 - d6)));
                    else {
                        float va = d3 * d6 - d5 * d4;
                        if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0)
                            q = v3_add(b, v3_scale(v3_sub(c, b), (d4 - d3) / ((d4 - d3) + (d5 - d6))));
                        else {
                            float den = 1.0f / (va + vb + vc);
                            q = v3_add(a, v3_add(v3_scale(ab, vb * den), v3_scale(ac, vc * den)));
                        }
                    }
                }
            }
        }
    }
    if (closest) *closest = q;
    vec3 d = v3_sub(p, q);
    return v3_dot(d, d);
}

typedef struct MeshVox {
    const SmokeGrid* g;
    SmokeFrameEmitter* e;
    const vec3* tri;      // 3 per triangle, domain frame
    int ntri;
    bool closed;
    float thickness;
    // inside test: per row (j, k) of the box the triangles whose yz bounds contain it
    int* row_start;
    int* row_items;
    float* dist;          // per cell, the distance to the surface (m), when the band is on
} MeshVox;

static void inside_rows(void* user, int start, int end) {
    MeshVox* V = user;
    SmokeFrameEmitter* e = V->e;
    const SmokeGrid* g = V->g;
    float* xs = malloc(sizeof(float) * 4096);
    if (!xs) return;
    for (int row = start; row < end; row++) {
        int j = row % e->dim[1], k = row / e->dim[1];
        vec3 c0 = cell_center(g, e->lo[0], e->lo[1] + j, e->lo[2] + k);
        float y = c0.y + 1.37e-5f * g->h, z = c0.z + 2.11e-5f * g->h; // off the vertices
        int n = 0;
        for (int it = V->row_start[row]; it < V->row_start[row + 1] && n < 4096; it++) {
            int t = V->row_items[it];
            vec3 a = V->tri[t * 3], b = V->tri[t * 3 + 1], c = V->tri[t * 3 + 2];
            // ray along +X through (y, z): barycentric in the yz projection
            float d = (b.y - a.y) * (c.z - a.z) - (c.y - a.y) * (b.z - a.z);
            if (fabsf(d) < 1e-20f) continue;
            float u = ((y - a.y) * (c.z - a.z) - (c.y - a.y) * (z - a.z)) / d;
            float v = ((b.y - a.y) * (z - a.z) - (y - a.y) * (b.z - a.z)) / d;
            if (u < 0 || v < 0 || u + v > 1) continue;
            xs[n++] = a.x + u * (b.x - a.x) + v * (c.x - a.x);
        }
        // insertion sort (few crossings per row)
        for (int a = 1; a < n; a++) {
            float x = xs[a];
            int b = a - 1;
            while (b >= 0 && xs[b] > x) {
                xs[b + 1] = xs[b];
                b--;
            }
            xs[b + 1] = x;
        }
        for (int s = 0; s + 1 < n; s += 2)
            for (int i = 0; i < e->dim[0]; i++) {
                float x = cell_center(g, e->lo[0] + i, 0, 0).x;
                if (x >= xs[s] && x <= xs[s + 1]) e->weight[(size_t)i + (size_t)e->dim[0] * ((size_t)j + (size_t)e->dim[1] * k)] = 1.0f;
            }
    }
    free(xs);
}

bool smoke_emit_mesh(SmokeFrameEmitter* e, const SmokeGrid* g, const vec3* tri, int ntri, bool closed, float thickness) {
    memset(e, 0, sizeof *e);
    if (ntri <= 0) return false;
    vec3 bmin = v3(1e30f, 1e30f, 1e30f), bmax = v3(-1e30f, -1e30f, -1e30f);
    for (int i = 0; i < ntri * 3; i++) {
        bmin = v3(fminf(bmin.x, tri[i].x), fminf(bmin.y, tri[i].y), fminf(bmin.z, tri[i].z));
        bmax = v3(fmaxf(bmax.x, tri[i].x), fmaxf(bmax.y, tri[i].y), fmaxf(bmax.z, tri[i].z));
    }
    float band = closed ? thickness : fmaxf(thickness, g->h);
    int lo[3], hi[3];
    if (!cell_box(g, bmin, bmax, band / g->h + 1.0f, lo, hi)) return false;
    if (!alloc_em(e, lo, hi, false)) {
        smoke_emit_free(e);
        return false;
    }
    MeshVox V = { g, e, tri, ntri, closed, thickness, NULL, NULL, NULL };
    if (closed) {
        int rows = e->dim[1] * e->dim[2];
        V.row_start = calloc((size_t)rows + 1, sizeof(int));
        // count, then fill: the rows each triangle's yz bounds cover
        for (int pass = 0; pass < 2 && V.row_start; pass++) {
            if (pass == 1) {
                for (int r = 0; r < rows; r++) V.row_start[r + 1] += V.row_start[r];
                V.row_items = malloc(sizeof(int) * (size_t)(V.row_start[rows] ? V.row_start[rows] : 1));
                if (!V.row_items) break;
            }
            int* fill = pass == 1 ? calloc((size_t)rows, sizeof(int)) : NULL;
            if (pass == 1 && !fill) break;
            for (int t = 0; t < ntri; t++) {
                const vec3* p = &tri[t * 3];
                float y0 = fminf(p[0].y, fminf(p[1].y, p[2].y)), y1 = fmaxf(p[0].y, fmaxf(p[1].y, p[2].y));
                float z0 = fminf(p[0].z, fminf(p[1].z, p[2].z)), z1 = fmaxf(p[0].z, fmaxf(p[1].z, p[2].z));
                int j0 = (int)floorf((y0 - g->lo.y) / g->h - 0.5f) - lo[1], j1 = (int)ceilf((y1 - g->lo.y) / g->h - 0.5f) - lo[1];
                int k0 = (int)floorf((z0 - g->lo.z) / g->h - 0.5f) - lo[2], k1 = (int)ceilf((z1 - g->lo.z) / g->h - 0.5f) - lo[2];
                if (j0 < 0) j0 = 0;
                if (k0 < 0) k0 = 0;
                if (j1 > e->dim[1] - 1) j1 = e->dim[1] - 1;
                if (k1 > e->dim[2] - 1) k1 = e->dim[2] - 1;
                for (int k = k0; k <= k1; k++)
                    for (int j = j0; j <= j1; j++) {
                        int r = j + e->dim[1] * k;
                        if (pass == 0) V.row_start[r + 1]++;
                        else V.row_items[V.row_start[r] + fill[r]++] = t;
                    }
            }
            free(fill);
        }
        if (V.row_start && V.row_items) smoke_par_rows(rows, 4, inside_rows, &V);
        free(V.row_start);
        free(V.row_items);
    }
    if (band > 0.0f) { // distance band: each triangle's cells
        size_t n = (size_t)e->dim[0] * e->dim[1] * e->dim[2];
        float* dist = malloc(n * sizeof(float));
        if (dist) {
            for (size_t c = 0; c < n; c++) dist[c] = 1e30f;
            int pad = (int)ceilf(band / g->h) + 1;
            for (int t = 0; t < ntri; t++) {
                const vec3* p = &tri[t * 3];
                vec3 tmn = v3(fminf(p[0].x, fminf(p[1].x, p[2].x)), fminf(p[0].y, fminf(p[1].y, p[2].y)), fminf(p[0].z, fminf(p[1].z, p[2].z)));
                vec3 tmx = v3(fmaxf(p[0].x, fmaxf(p[1].x, p[2].x)), fmaxf(p[0].y, fmaxf(p[1].y, p[2].y)), fmaxf(p[0].z, fmaxf(p[1].z, p[2].z)));
                int a0[3], a1[3];
                float mn[3] = { tmn.x, tmn.y, tmn.z }, mx[3] = { tmx.x, tmx.y, tmx.z }, gl[3] = { g->lo.x, g->lo.y, g->lo.z };
                for (int a = 0; a < 3; a++) {
                    a0[a] = (int)floorf((mn[a] - gl[a]) / g->h - 0.5f) - pad - lo[a];
                    a1[a] = (int)ceilf((mx[a] - gl[a]) / g->h - 0.5f) + pad - lo[a];
                    if (a0[a] < 0) a0[a] = 0;
                    if (a1[a] > e->dim[a] - 1) a1[a] = e->dim[a] - 1;
                }
                for (int k = a0[2]; k <= a1[2]; k++)
                    for (int j = a0[1]; j <= a1[1]; j++)
                        for (int i = a0[0]; i <= a1[0]; i++) {
                            vec3 c = cell_center(g, lo[0] + i, lo[1] + j, lo[2] + k);
                            float d2 = point_tri_dist2(c, p[0], p[1], p[2], NULL);
                            size_t idx = (size_t)i + (size_t)e->dim[0] * ((size_t)j + (size_t)e->dim[1] * k);
                            if (d2 < dist[idx]) dist[idx] = d2;
                        }
            }
            for (size_t c = 0; c < n; c++) {
                float d = sqrtf(dist[c]);
                if (d < band) e->weight[c] = fmaxf(e->weight[c], 1.0f - d / band);
            }
            free(dist);
        }
    }
    return true;
}

bool smoke_emit_spheres(SmokeFrameEmitter* e, const SmokeGrid* g, const vec3* centers, int count, float radius) {
    memset(e, 0, sizeof *e);
    if (count <= 0 || radius <= 0.0f) return false;
    vec3 bmin = v3(1e30f, 1e30f, 1e30f), bmax = v3(-1e30f, -1e30f, -1e30f);
    for (int i = 0; i < count; i++) {
        bmin = v3(fminf(bmin.x, centers[i].x), fminf(bmin.y, centers[i].y), fminf(bmin.z, centers[i].z));
        bmax = v3(fmaxf(bmax.x, centers[i].x), fmaxf(bmax.y, centers[i].y), fmaxf(bmax.z, centers[i].z));
    }
    int lo[3], hi[3];
    if (!cell_box(g, bmin, bmax, radius / g->h + 1.0f, lo, hi)) return false;
    if (!alloc_em(e, lo, hi, false)) {
        smoke_emit_free(e);
        return false;
    }
    int r = (int)ceilf(radius / g->h) + 1;
    for (int p = 0; p < count; p++) {
        vec3 c = centers[p];
        int ic = (int)floorf((c.x - g->lo.x) / g->h) - lo[0], jc = (int)floorf((c.y - g->lo.y) / g->h) - lo[1];
        int kc = (int)floorf((c.z - g->lo.z) / g->h) - lo[2];
        for (int k = kc - r; k <= kc + r; k++)
            for (int j = jc - r; j <= jc + r; j++)
                for (int i = ic - r; i <= ic + r; i++) {
                    if (i < 0 || j < 0 || k < 0 || i >= e->dim[0] || j >= e->dim[1] || k >= e->dim[2]) continue;
                    float d = v3_len(v3_sub(cell_center(g, lo[0] + i, lo[1] + j, lo[2] + k), c)) - radius;
                    float w = 0.5f - d / g->h;
                    if (w <= 0) continue;
                    size_t idx = (size_t)i + (size_t)e->dim[0] * ((size_t)j + (size_t)e->dim[1] * k);
                    e->weight[idx] = fmaxf(e->weight[idx], w > 1 ? 1 : w);
                }
    }
    return true;
}

bool smoke_emit_polyline(SmokeFrameEmitter* e, const SmokeGrid* g, const vec3* pts, int count, float radius) {
    memset(e, 0, sizeof *e);
    if (count < 2 || radius <= 0.0f) return count == 1 ? smoke_emit_spheres(e, g, pts, 1, radius) : false;
    vec3 bmin = v3(1e30f, 1e30f, 1e30f), bmax = v3(-1e30f, -1e30f, -1e30f);
    for (int i = 0; i < count; i++) {
        bmin = v3(fminf(bmin.x, pts[i].x), fminf(bmin.y, pts[i].y), fminf(bmin.z, pts[i].z));
        bmax = v3(fmaxf(bmax.x, pts[i].x), fmaxf(bmax.y, pts[i].y), fmaxf(bmax.z, pts[i].z));
    }
    int lo[3], hi[3];
    if (!cell_box(g, bmin, bmax, radius / g->h + 1.0f, lo, hi)) return false;
    if (!alloc_em(e, lo, hi, false)) {
        smoke_emit_free(e);
        return false;
    }
    for (int k = 0; k < e->dim[2]; k++)
        for (int j = 0; j < e->dim[1]; j++)
            for (int i = 0; i < e->dim[0]; i++) {
                vec3 p = cell_center(g, lo[0] + i, lo[1] + j, lo[2] + k);
                float best = 1e30f;
                for (int s = 0; s + 1 < count; s++) {
                    vec3 a = pts[s], ab = v3_sub(pts[s + 1], a);
                    float l2 = v3_dot(ab, ab), t = l2 > 0 ? v3_dot(v3_sub(p, a), ab) / l2 : 0;
                    t = t < 0 ? 0 : t > 1 ? 1 : t;
                    best = fminf(best, v3_len(v3_sub(p, v3_add(a, v3_scale(ab, t)))));
                }
                float w = 0.5f - (best - radius) / g->h;
                e->weight[(size_t)i + (size_t)e->dim[0] * ((size_t)j + (size_t)e->dim[1] * k)] = w < 0 ? 0 : w > 1 ? 1 : w;
            }
    return true;
}

void smoke_emit_free(SmokeFrameEmitter* e) {
    free(e->weight);
    free(e->normal);
    e->weight = e->normal = NULL;
}

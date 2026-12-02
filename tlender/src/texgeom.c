// Position maps, geometry maps and occlusion buffers of the texturing (texgeom.h).
#include "texgeom.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh.h"
#include "platform.h"

static uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const uint8_t* p = data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

uint64_t texposmap_key(const Mesh* m, int slot, int width, int height, const int* tiles, int tile_count) {
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &m, sizeof m);
    h = fnv(h, &m->revision, sizeof m->revision);
    h = fnv(h, &m->uv_revision, sizeof m->uv_revision);
    h = fnv(h, &m->rindex_count, sizeof m->rindex_count);
    h = fnv(h, &slot, sizeof slot);
    h = fnv(h, &width, sizeof width);
    h = fnv(h, &height, sizeof height);
    h = fnv(h, tiles, sizeof(int) * (size_t)tile_count);
    return h;
}

vec3 texgeom_tri_point(const Mesh* m, uint32_t tri, float b1, float b2) {
    const float* a = m->rverts[m->rindices[3 * tri]].pos;
    const float* b = m->rverts[m->rindices[3 * tri + 1]].pos;
    const float* c = m->rverts[m->rindices[3 * tri + 2]].pos;
    float b0 = 1.0f - b1 - b2;
    return v3(a[0] * b0 + b[0] * b1 + c[0] * b2, a[1] * b0 + b[1] * b1 + c[1] * b2, a[2] * b0 + b[2] * b1 + c[2] * b2);
}

vec3 texgeom_tri_normal(const Mesh* m, uint32_t tri, float b1, float b2) {
    const float* a = m->rverts[m->rindices[3 * tri]].nrm;
    const float* b = m->rverts[m->rindices[3 * tri + 1]].nrm;
    const float* c = m->rverts[m->rindices[3 * tri + 2]].nrm;
    float b0 = 1.0f - b1 - b2;
    return v3_norm(
        v3(a[0] * b0 + b[0] * b1 + c[0] * b2, a[1] * b0 + b[1] * b1 + c[1] * b2, a[2] * b0 + b[2] * b1 + c[2] * b2));
}

vec3 texgeom_tri_face_normal(const Mesh* m, uint32_t tri) {
    const float* a = m->rverts[m->rindices[3 * tri]].pos;
    const float* b = m->rverts[m->rindices[3 * tri + 1]].pos;
    const float* c = m->rverts[m->rindices[3 * tri + 2]].pos;
    vec3 e1 = v3(b[0] - a[0], b[1] - a[1], b[2] - a[2]), e2 = v3(c[0] - a[0], c[1] - a[1], c[2] - a[2]);
    return v3_norm(v3_cross(e1, e2));
}

// --- Position map ---

typedef struct PmBuild {
    TexPosMap* pm;
    const Mesh* m;
    const uint32_t* tris;   // the slot's triangles
    uint32_t tri_count;
    const int* tile_of;     // per triangle: its tile slice (-1 off every tile)
    uint32_t* bin_start;    // per block (tiles * bw * bh + 1)
    uint32_t* bin;          // triangle list per block
    int nblocks;
    bool fail;
} PmBuild;

static void tri_uv_texels(const PmBuild* b, uint32_t t, int tile, float u[3], float v[3]) {
    const TexPosMap* pm = b->pm;
    int num = tile < 64 ? pm->tile_numbers[tile] : 1001;
    float tu = (float)((num - 1001) % 10), tv = (float)((num - 1001) / 10);
    for (int k = 0; k < 3; k++) {
        uint32_t rv = b->m->rindices[3 * t + k];
        const float* uv = b->m->uv[rv];
        u[k] = (uv[0] - tu) * pm->width;
        v[k] = (uv[1] - tv) * pm->height;
    }
}

static uint32_t pack_bary(float b1, float b2) { return (uint32_t)tex_f32_to_f16(b1) | ((uint32_t)tex_f32_to_f16(b2) << 16); }

static void raster_block(void* arg, int index) {
    PmBuild* b = arg;
    TexPosMap* pm = b->pm;
    uint32_t s = b->bin_start[index], e = b->bin_start[index + 1];
    if (s == e) return;
    int tile = index / (pm->bw * pm->bh), rem = index % (pm->bw * pm->bh), by = rem / pm->bw, bx = rem % pm->bw;
    TexPosBlock* blk = malloc(sizeof *blk);
    if (!blk) {
        b->fail = true;
        return;
    }
    for (int i = 0; i < TEX_BLOCK_TEXELS; i++) blk->tri[i] = TEXPOS_NONE;
    blk->covered = 0;
    int x0 = bx * TEX_BLOCK, y0 = by * TEX_BLOCK;
    for (uint32_t k = s; k < e; k++) {
        uint32_t t = b->bin[k];
        float u[3], v[3];
        tri_uv_texels(b, t, tile, u, v);
        float area = (u[1] - u[0]) * (v[2] - v[0]) - (u[2] - u[0]) * (v[1] - v[0]);
        if (fabsf(area) < 1e-12f) continue;
        float inv = 1.0f / area;
        int minx = (int)floorf(fminf(u[0], fminf(u[1], u[2]))), maxx = (int)ceilf(fmaxf(u[0], fmaxf(u[1], u[2])));
        int miny = (int)floorf(fminf(v[0], fminf(v[1], v[2]))), maxy = (int)ceilf(fmaxf(v[0], fmaxf(v[1], v[2])));
        if (minx < x0) minx = x0;
        if (miny < y0) miny = y0;
        if (maxx > x0 + TEX_BLOCK - 1) maxx = x0 + TEX_BLOCK - 1;
        if (maxy > y0 + TEX_BLOCK - 1) maxy = y0 + TEX_BLOCK - 1;
        for (int y = miny; y <= maxy; y++)
            for (int x = minx; x <= maxx; x++) {
                float px = x + 0.5f, py = y + 0.5f;
                float b1 = ((px - u[0]) * (v[2] - v[0]) - (u[2] - u[0]) * (py - v[0])) * inv;
                float b2 = ((u[1] - u[0]) * (py - v[0]) - (px - u[0]) * (v[1] - v[0])) * inv;
                float b0 = 1.0f - b1 - b2;
                const float eps = -1e-5f;
                if (b0 < eps || b1 < eps || b2 < eps) continue;
                int i = (y - y0) * TEX_BLOCK + (x - x0);
                if (blk->tri[i] == TEXPOS_NONE) blk->covered++;
                blk->tri[i] = t;
                blk->bary[i] = pack_bary(b1, b2);
            }
    }
    if (!blk->covered) {
        free(blk);
        return;
    }
    pm->blocks[index] = blk;
}

// One dilation pass: every empty texel next to a covered one (of the previous pass, `src`) takes that triangle,
// with its barycentrics extrapolated to the texel (so the surface continues a little past the island's edge).
typedef struct DilCtx {
    PmBuild* b;
    TexPosBlock** src;
    TexPosBlock** dst;
} DilCtx;

static const TexPosBlock* blk_at(const DilCtx* c, int tile, int bx, int by) {
    const TexPosMap* pm = c->b->pm;
    if (bx < 0 || by < 0 || bx >= pm->bw || by >= pm->bh) return NULL;
    return c->src[(tile * pm->bh + by) * pm->bw + bx];
}

static void dilate_block(void* arg, int index) {
    DilCtx* c = arg;
    PmBuild* b = c->b;
    TexPosMap* pm = b->pm;
    int tile = index / (pm->bw * pm->bh), rem = index % (pm->bw * pm->bh), by = rem / pm->bw, bx = rem % pm->bw;
    const TexPosBlock* self = c->src[index];
    // only blocks that have, or touch, covered texels
    bool any = self != NULL;
    for (int dy = -1; dy <= 1 && !any; dy++)
        for (int dx = -1; dx <= 1 && !any; dx++) any = blk_at(c, tile, bx + dx, by + dy) != NULL;
    if (!any) {
        c->dst[index] = NULL;
        return;
    }
    TexPosBlock* out = malloc(sizeof *out);
    if (!out) {
        b->fail = true;
        c->dst[index] = NULL;
        return;
    }
    if (self) memcpy(out, self, sizeof *out);
    else {
        for (int i = 0; i < TEX_BLOCK_TEXELS; i++) out->tri[i] = TEXPOS_NONE;
        out->covered = 0;
    }
    int x0 = bx * TEX_BLOCK, y0 = by * TEX_BLOCK;
    static const int NX[8] = { 1, -1, 0, 0, 1, -1, 1, -1 }, NY[8] = { 0, 0, 1, -1, 1, 1, -1, -1 };
    for (int y = 0; y < TEX_BLOCK; y++)
        for (int x = 0; x < TEX_BLOCK; x++) {
            int i = y * TEX_BLOCK + x;
            if (self && self->tri[i] != TEXPOS_NONE) continue;
            for (int k = 0; k < 8; k++) {
                int gx = x0 + x + NX[k], gy = y0 + y + NY[k];
                if (gx < 0 || gy < 0 || gx >= pm->width || gy >= pm->height) continue;
                const TexPosBlock* nb = blk_at(c, tile, gx / TEX_BLOCK, gy / TEX_BLOCK);
                if (!nb) continue;
                int ni = (gy % TEX_BLOCK) * TEX_BLOCK + gx % TEX_BLOCK;
                uint32_t t = nb->tri[ni];
                if (t == TEXPOS_NONE) continue;
                float u[3], v[3];
                tri_uv_texels(b, t, tile, u, v);
                float area = (u[1] - u[0]) * (v[2] - v[0]) - (u[2] - u[0]) * (v[1] - v[0]);
                if (fabsf(area) < 1e-12f) continue;
                float px = x0 + x + 0.5f, py = y0 + y + 0.5f, inv = 1.0f / area;
                float b1 = ((px - u[0]) * (v[2] - v[0]) - (u[2] - u[0]) * (py - v[0])) * inv;
                float b2 = ((u[1] - u[0]) * (py - v[0]) - (px - u[0]) * (v[1] - v[0])) * inv;
                // keep the extrapolation near the triangle (a sliver's barycentrics run off far)
                b1 = fminf(fmaxf(b1, -0.5f), 1.5f);
                b2 = fminf(fmaxf(b2, -0.5f), 1.5f);
                out->tri[i] = t;
                out->bary[i] = pack_bary(b1, b2);
                out->covered++;
                break;
            }
        }
    c->dst[index] = out->covered ? out : (free(out), (TexPosBlock*)NULL);
}

static void block_bounds(void* arg, int index) {
    PmBuild* b = arg;
    TexPosBlock* blk = b->pm->blocks[index];
    if (!blk) return;
    vec3 mn = v3(FLT_MAX, FLT_MAX, FLT_MAX), mx = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (int i = 0; i < TEX_BLOCK_TEXELS; i++) {
        uint32_t t;
        float b1, b2;
        if (!texpos_texel(blk, i, &t, &b1, &b2)) continue;
        vec3 p = texgeom_tri_point(b->m, t, b1, b2);
        mn = v3_min(mn, p);
        mx = v3_max(mx, p);
    }
    memcpy(blk->bmin, &mn, sizeof(float) * 3);
    memcpy(blk->bmax, &mx, sizeof(float) * 3);
}

TexPosMap* texposmap_build(const Mesh* m, int slot, int width, int height, const int* tiles, int tile_count,
                           int dilation) {
    double t0 = tl_time_seconds();
    if (!m || !m->uv || !m->rindices || !m->rverts || !m->tri_face || tile_count < 1) return NULL;
    TexPosMap* pm = calloc(1, sizeof *pm);
    if (!pm) return NULL;
    pm->width = width;
    pm->height = height;
    pm->tiles = tile_count;
    pm->bw = (width + TEX_BLOCK - 1) / TEX_BLOCK;
    pm->bh = (height + TEX_BLOCK - 1) / TEX_BLOCK;
    for (int i = 0; i < tile_count && i < 64; i++) pm->tile_numbers[i] = tiles ? tiles[i] : 1001;
    pm->mesh = m;
    pm->mesh_rev = m->revision;
    pm->uv_rev = m->uv_revision;
    pm->slot = slot;
    pm->dilation = dilation;
    pm->key = texposmap_key(m, slot, width, height, tiles, tile_count);
    int nblocks = pm->bw * pm->bh * tile_count;
    pm->blocks = calloc((size_t)nblocks, sizeof *pm->blocks);
    uint32_t ntri = m->rindex_count / 3;
    uint32_t* tris = malloc(sizeof *tris * (ntri ? ntri : 1));
    int* tile_of = malloc(sizeof *tile_of * (ntri ? ntri : 1));
    uint32_t* bin_start = calloc((size_t)nblocks + 1, sizeof *bin_start);
    if (!pm->blocks || !tris || !tile_of || !bin_start) goto fail;
    uint32_t tc = 0;
    for (uint32_t t = 0; t < ntri; t++) {
        uint32_t f = m->tri_face[t];
        int fs = m->face_mat && f < m->face_count ? m->face_mat[f] : 0;
        if (slot >= 0 && fs != slot) continue;
        // the tile of the triangle: the one of its UV centroid
        float u = 0, v = 0;
        for (int k = 0; k < 3; k++) {
            const float* uv = m->uv[m->rindices[3 * t + k]];
            u += uv[0];
            v += uv[1];
        }
        u /= 3.0f;
        v /= 3.0f;
        int tu = (int)floorf(u), tv = (int)floorf(v), ti = -1;
        if (tile_count == 1 && pm->tile_numbers[0] == 1001) ti = 0; // a plain set: every triangle (wrapped UVs too)
        else if (tu >= 0 && tu <= 9 && tv >= 0)
            for (int i = 0; i < tile_count && i < 64; i++)
                if (pm->tile_numbers[i] == 1001 + tu + 10 * tv) ti = i;
        if (ti < 0) continue;
        tris[tc] = t;
        tile_of[tc] = ti;
        tc++;
    }
    PmBuild b = { pm, m, tris, tc, tile_of, bin_start, NULL, nblocks, false };
    // bin the triangles by the blocks their UV bounds touch (count, then fill)
    for (int pass = 0; pass < 2; pass++) {
        uint32_t* cursor = NULL;
        if (pass == 1) {
            for (int i = 0; i < nblocks; i++) bin_start[i + 1] += bin_start[i];
            b.bin = malloc(sizeof *b.bin * (bin_start[nblocks] ? bin_start[nblocks] : 1));
            cursor = malloc(sizeof *cursor * (size_t)nblocks);
            if (!b.bin || !cursor) {
                free(cursor);
                free(b.bin);
                goto fail;
            }
            memcpy(cursor, bin_start, sizeof *cursor * (size_t)nblocks);
        }
        for (uint32_t k = 0; k < tc; k++) {
            float u[3], v[3];
            tri_uv_texels(&b, tris[k], tile_of[k], u, v);
            int bx0 = (int)floorf(fminf(u[0], fminf(u[1], u[2])) / TEX_BLOCK);
            int bx1 = (int)floorf(fmaxf(u[0], fmaxf(u[1], u[2])) / TEX_BLOCK);
            int by0 = (int)floorf(fminf(v[0], fminf(v[1], v[2])) / TEX_BLOCK);
            int by1 = (int)floorf(fmaxf(v[0], fmaxf(v[1], v[2])) / TEX_BLOCK);
            if (bx0 < 0) bx0 = 0;
            if (by0 < 0) by0 = 0;
            if (bx1 >= pm->bw) bx1 = pm->bw - 1;
            if (by1 >= pm->bh) by1 = pm->bh - 1;
            for (int by = by0; by <= by1; by++)
                for (int bx = bx0; bx <= bx1; bx++) {
                    int bi = (tile_of[k] * pm->bh + by) * pm->bw + bx;
                    if (pass == 0) bin_start[bi + 1]++;
                    else b.bin[cursor[bi]++] = tris[k];
                }
        }
        free(cursor);
    }
    tl_parallel_for(nblocks, raster_block, &b);
    if (b.fail) goto fail_bin;
    // dilation passes (double buffered)
    TexPosBlock** tmp = calloc((size_t)nblocks, sizeof *tmp);
    if (!tmp) goto fail_bin;
    for (int d = 0; d < dilation; d++) {
        DilCtx dc = { &b, pm->blocks, tmp };
        tl_parallel_for(nblocks, dilate_block, &dc);
        for (int i = 0; i < nblocks; i++) {
            free(pm->blocks[i]);
            pm->blocks[i] = tmp[i];
            tmp[i] = NULL;
        }
        if (b.fail) {
            free(tmp);
            goto fail_bin;
        }
    }
    free(tmp);
    tl_parallel_for(nblocks, block_bounds, &b);
    for (int i = 0; i < nblocks; i++)
        if (pm->blocks[i]) pm->texels += pm->blocks[i]->covered;
    free(b.bin);
    free(tris);
    free(tile_of);
    free(bin_start);
    pm->build_ms = (tl_time_seconds() - t0) * 1000.0;
    return pm;
fail_bin:
    free(b.bin);
fail:
    free(tris);
    free(tile_of);
    free(bin_start);
    texposmap_free(pm);
    return NULL;
}

void texposmap_free(TexPosMap* pm) {
    if (!pm) return;
    if (pm->blocks) {
        int n = pm->bw * pm->bh * pm->tiles;
        for (int i = 0; i < n; i++) free(pm->blocks[i]);
        free(pm->blocks);
    }
    free(pm);
}

bool texposmap_point(const TexPosMap* pm, int tile, int x, int y, vec3* pos, vec3* nrm) {
    if (!pm || x < 0 || y < 0 || x >= pm->width || y >= pm->height || tile < 0 || tile >= pm->tiles) return false;
    const TexPosBlock* b = pm->blocks[(tile * pm->bh + y / TEX_BLOCK) * pm->bw + x / TEX_BLOCK];
    uint32_t t;
    float b1, b2;
    if (!texpos_texel(b, (y % TEX_BLOCK) * TEX_BLOCK + x % TEX_BLOCK, &t, &b1, &b2)) return false;
    if (pos) *pos = texgeom_tri_point(pm->mesh, t, b1, b2);
    if (nrm) *nrm = texgeom_tri_normal(pm->mesh, t, b1, b2);
    return true;
}

typedef struct GmCtx {
    const TexPosMap* pm;
    int tile, w, h;
    MeshMapSet* out;
    vec3 bmin, inv;
} GmCtx;

static void gm_row(void* arg, int y) {
    GmCtx* c = arg;
    float* pos = c->out->map[MESHMAP_POSITION].data;
    float* nrm = c->out->map[MESHMAP_WORLD_NORMAL].data;
    float* op = c->out->map[MESHMAP_OPACITY].data;
    for (int x = 0; x < c->w; x++) {
        int sx = (int)((x + 0.5f) * c->pm->width / c->w), sy = (int)((y + 0.5f) * c->pm->height / c->h);
        vec3 p, n;
        size_t i = (size_t)y * c->w + x;
        if (texposmap_point(c->pm, c->tile, sx, sy, &p, &n)) {
            pos[3 * i] = (p.x - c->bmin.x) * c->inv.x;
            pos[3 * i + 1] = (p.y - c->bmin.y) * c->inv.y;
            pos[3 * i + 2] = (p.z - c->bmin.z) * c->inv.z;
            nrm[3 * i] = n.x * 0.5f + 0.5f;
            nrm[3 * i + 1] = n.y * 0.5f + 0.5f;
            nrm[3 * i + 2] = n.z * 0.5f + 0.5f;
            op[i] = 1.0f;
        } else {
            pos[3 * i] = pos[3 * i + 1] = pos[3 * i + 2] = 0.5f;
            nrm[3 * i] = nrm[3 * i + 1] = 0.5f;
            nrm[3 * i + 2] = 1.0f;
            op[i] = 0.0f;
        }
    }
}

bool texgeom_maps(const TexPosMap* pm, int tile, int w, int h, MeshMapSet* out) {
    memset(out, 0, sizeof *out);
    if (!teximage_alloc(&out->map[MESHMAP_POSITION], w, h, 3) || !teximage_alloc(&out->map[MESHMAP_WORLD_NORMAL], w, h, 3) ||
        !teximage_alloc(&out->map[MESHMAP_OPACITY], w, h, 1)) {
        meshmaps_free(out);
        return false;
    }
    const Mesh* m = pm->mesh;
    vec3 size = v3_sub(m->bmax, m->bmin);
    GmCtx c = { pm, tile, w, h, out, m->bmin,
                v3(size.x > 1e-9f ? 1.0f / size.x : 0.0f, size.y > 1e-9f ? 1.0f / size.y : 0.0f,
                   size.z > 1e-9f ? 1.0f / size.z : 0.0f) };
    tl_parallel_for(h, gm_row, &c);
    return true;
}

// --- Occlusion ---

bool texdepth_project(mat4 mvp, int w, int h, vec3 p, float* sx, float* sy, float* sz) {
    float cx = mvp.m[0] * p.x + mvp.m[4] * p.y + mvp.m[8] * p.z + mvp.m[12];
    float cy = mvp.m[1] * p.x + mvp.m[5] * p.y + mvp.m[9] * p.z + mvp.m[13];
    float cz = mvp.m[2] * p.x + mvp.m[6] * p.y + mvp.m[10] * p.z + mvp.m[14];
    float cw = mvp.m[3] * p.x + mvp.m[7] * p.y + mvp.m[11] * p.z + mvp.m[15];
    if (cw <= 1e-6f) return false;
    float iw = 1.0f / cw;
    *sx = (cx * iw * 0.5f + 0.5f) * w;
    *sy = (cy * iw * 0.5f + 0.5f) * h; // Vulkan clip space: y down
    *sz = cz * iw;
    return true;
}

bool texdepth_visible(const TexDepth* d, float sx, float sy, float sz, float bias) {
    int x = (int)sx, y = (int)sy;
    if (!d || !d->z || x < 0 || y < 0 || x >= d->width || y >= d->height) return false;
    return sz <= d->z[(size_t)y * d->width + x] + bias;
}

#define DEPTH_BAND 32

typedef struct DepthCtx {
    TexDepth* d;
    const Mesh* m;
    float* sv;            // projected corners: x, y, z per render vertex index use (3 * corner)
    uint32_t* bin_start;  // per band
    uint32_t* bin;
    int bands;
} DepthCtx;

static void depth_band(void* arg, int band) {
    DepthCtx* c = arg;
    TexDepth* d = c->d;
    int y0 = band * DEPTH_BAND, y1 = y0 + DEPTH_BAND;
    if (y1 > d->height) y1 = d->height;
    for (uint32_t k = c->bin_start[band]; k < c->bin_start[band + 1]; k++) {
        uint32_t t = c->bin[k];
        const float* a = c->sv + 9 * (size_t)t;
        float x0 = a[0], yy0 = a[1], z0 = a[2], x1 = a[3], yy1 = a[4], z1 = a[5], x2 = a[6], yy2 = a[7], z2 = a[8];
        float area = (x1 - x0) * (yy2 - yy0) - (x2 - x0) * (yy1 - yy0);
        if (fabsf(area) < 1e-12f) continue;
        float inv = 1.0f / area;
        int minx = (int)floorf(fminf(x0, fminf(x1, x2))), maxx = (int)ceilf(fmaxf(x0, fmaxf(x1, x2)));
        int miny = (int)floorf(fminf(yy0, fminf(yy1, yy2))), maxy = (int)ceilf(fmaxf(yy0, fmaxf(yy1, yy2)));
        if (minx < 0) minx = 0;
        if (maxx > d->width - 1) maxx = d->width - 1;
        if (miny < y0) miny = y0;
        if (maxy > y1 - 1) maxy = y1 - 1;
        for (int y = miny; y <= maxy; y++)
            for (int x = minx; x <= maxx; x++) {
                float px = x + 0.5f, py = y + 0.5f;
                float b1 = ((px - x0) * (yy2 - yy0) - (x2 - x0) * (py - yy0)) * inv;
                float b2 = ((x1 - x0) * (py - yy0) - (px - x0) * (yy1 - yy0)) * inv;
                float b0 = 1.0f - b1 - b2;
                if (b0 < 0 || b1 < 0 || b2 < 0) continue;
                float z = z0 * b0 + z1 * b1 + z2 * b2;
                size_t pi = (size_t)y * d->width + x;
                if (z < d->z[pi]) {
                    d->z[pi] = z;
                    d->tri[pi] = t;
                }
            }
    }
}

typedef struct ProjCtx {
    const Mesh* m;
    mat4 mvp;
    int w, h;
    float* sv;
    uint8_t* ok;
} ProjCtx;

static void project_chunk(void* arg, int chunk) {
    ProjCtx* c = arg;
    uint32_t ntri = c->m->rindex_count / 3, s = (uint32_t)chunk * 4096u, e = s + 4096u;
    if (e > ntri) e = ntri;
    for (uint32_t t = s; t < e; t++) {
        bool ok = true;
        for (int k = 0; k < 3 && ok; k++) {
            const float* p = c->m->rverts[c->m->rindices[3 * t + k]].pos;
            float* o = c->sv + 9 * (size_t)t + 3 * k;
            ok = texdepth_project(c->mvp, c->w, c->h, v3(p[0], p[1], p[2]), &o[0], &o[1], &o[2]);
        }
        c->ok[t] = ok;
    }
}

bool texdepth_build(TexDepth* d, const Mesh* m, mat4 mvp, int w, int h) {
    double t0 = tl_time_seconds();
    if (w < 1 || h < 1 || !m || !m->rverts) return false;
    if (d->width != w || d->height != h || !d->z || !d->tri) {
        free(d->z);
        free(d->tri);
        d->z = malloc(sizeof(float) * (size_t)w * h);
        d->tri = malloc(sizeof(uint32_t) * (size_t)w * h);
        if (!d->z || !d->tri) {
            free(d->z);
            free(d->tri);
            d->z = NULL;
            d->tri = NULL;
            return false;
        }
        d->width = w;
        d->height = h;
    }
    for (size_t i = 0; i < (size_t)w * h; i++) {
        d->z[i] = 1.0f;
        d->tri[i] = TEXPOS_NONE;
    }
    d->mvp = mvp;
    uint32_t ntri = m->rindex_count / 3;
    if (!ntri) return true;
    DepthCtx c = { d, m, NULL, NULL, NULL, (h + DEPTH_BAND - 1) / DEPTH_BAND };
    c.sv = malloc(sizeof(float) * 9 * (size_t)ntri);
    uint8_t* ok = malloc(ntri);
    c.bin_start = calloc((size_t)c.bands + 1, sizeof *c.bin_start);
    if (!c.sv || !ok || !c.bin_start) {
        free(c.sv);
        free(ok);
        free(c.bin_start);
        return false;
    }
    ProjCtx pc = { m, mvp, w, h, c.sv, ok };
    tl_parallel_for((int)((ntri + 4095) / 4096), project_chunk, &pc);
    for (int pass = 0; pass < 2; pass++) {
        uint32_t* cursor = NULL;
        if (pass == 1) {
            for (int i = 0; i < c.bands; i++) c.bin_start[i + 1] += c.bin_start[i];
            c.bin = malloc(sizeof *c.bin * (c.bin_start[c.bands] ? c.bin_start[c.bands] : 1));
            cursor = malloc(sizeof *cursor * (size_t)c.bands);
            if (!c.bin || !cursor) {
                free(cursor);
                break;
            }
            memcpy(cursor, c.bin_start, sizeof *cursor * (size_t)c.bands);
        }
        for (uint32_t t = 0; t < ntri; t++) {
            if (!ok[t]) continue;
            const float* a = c.sv + 9 * (size_t)t;
            float ymin = fminf(a[1], fminf(a[4], a[7])), ymax = fmaxf(a[1], fmaxf(a[4], a[7]));
            float xmin = fminf(a[0], fminf(a[3], a[6])), xmax = fmaxf(a[0], fmaxf(a[3], a[6]));
            if (ymax < 0 || ymin > h || xmax < 0 || xmin > w) continue;
            int b0 = (int)floorf(ymin / DEPTH_BAND), b1 = (int)floorf(ymax / DEPTH_BAND);
            if (b0 < 0) b0 = 0;
            if (b1 >= c.bands) b1 = c.bands - 1;
            for (int b = b0; b <= b1; b++) {
                if (pass == 0) c.bin_start[b + 1]++;
                else c.bin[cursor[b]++] = t;
            }
        }
        free(cursor);
    }
    if (c.bin) tl_parallel_for(c.bands, depth_band, &c);
    free(c.bin);
    free(c.sv);
    free(ok);
    free(c.bin_start);
    d->build_ms = (tl_time_seconds() - t0) * 1000.0;
    return true;
}

bool texdepth_pick(const TexDepth* d, const Mesh* m, float sx, float sy, uint32_t* tri, float* b1, float* b2) {
    int x = (int)sx, y = (int)sy;
    if (!d || !d->tri || x < 0 || y < 0 || x >= d->width || y >= d->height) return false;
    uint32_t t = d->tri[(size_t)y * d->width + x];
    if (t == TEXPOS_NONE || !m || 3 * t + 2 >= m->rindex_count) return false;
    float p[3][3];
    for (int k = 0; k < 3; k++) {
        const float* v = m->rverts[m->rindices[3 * t + k]].pos;
        if (!texdepth_project(d->mvp, d->width, d->height, v3(v[0], v[1], v[2]), &p[k][0], &p[k][1], &p[k][2])) return false;
    }
    float area = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[2][0] - p[0][0]) * (p[1][1] - p[0][1]);
    if (fabsf(area) < 1e-12f) return false;
    float px = x + 0.5f, py = y + 0.5f;
    *b1 = ((px - p[0][0]) * (p[2][1] - p[0][1]) - (p[2][0] - p[0][0]) * (py - p[0][1])) / area;
    *b2 = ((p[1][0] - p[0][0]) * (py - p[0][1]) - (px - p[0][0]) * (p[1][1] - p[0][1])) / area;
    *tri = t;
    return true;
}

void texdepth_free(TexDepth* d) {
    free(d->z);
    free(d->tri);
    memset(d, 0, sizeof *d);
}

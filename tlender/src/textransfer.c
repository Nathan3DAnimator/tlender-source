// Texture transfer between UV layouts (textransfer.h, plan item I34).
#include "textransfer.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "mesh.h"
#include "mesh_attr.h"
#include "scene.h"
#include "texexport.h"
#include "texpaint.h"
#include "texstore.h"

static void set_err(char* err, int cap, const char* msg) {
    if (err && cap > 0) snprintf(err, (size_t)cap, "%s", msg);
}

// Calls fn for every texel center inside a triangle of the layout, or up to `margin` texels outside it: the texel, the
// face, the triangle's corners (loops), the barycentric weights of the center (outside: extrapolated) and its signed
// distance to the triangle in texels (>= 0 inside).
typedef void (*TexelFn)(void* user, int x, int y, uint32_t face, const uint32_t corner[3], const float b[3], float dist);

static void raster(const Mesh* m, const float (*uv)[2], int slot, int w, int h, float margin, TexelFn fn, void* user) {
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (slot >= 0 && (m->face_mat ? m->face_mat[f] : 0) != slot) continue;
        uint32_t fs = m->face_start[f], n = m->face_size[f];
        for (uint32_t k = 1; k + 1 < n; k++) {
            uint32_t c[3] = { fs, fs + k, fs + k + 1 };
            float px[3], py[3];
            for (int i = 0; i < 3; i++) px[i] = uv[c[i]][0] * (float)w, py[i] = uv[c[i]][1] * (float)h;
            float d = (px[1] - px[0]) * (py[2] - py[0]) - (px[2] - px[0]) * (py[1] - py[0]);
            if (!(fabsf(d) > 1e-12f)) continue;
            // the height over each corner's opposite edge (texels): barycentric -> distance
            float hgt[3];
            for (int i = 0; i < 3; i++) {
                int a = (i + 1) % 3, b = (i + 2) % 3;
                float el = sqrtf((px[b] - px[a]) * (px[b] - px[a]) + (py[b] - py[a]) * (py[b] - py[a]));
                hgt[i] = el > 1e-12f ? fabsf(d) / el : 0.0f;
            }
            float lo_x = fminf(px[0], fminf(px[1], px[2])) - margin, hi_x = fmaxf(px[0], fmaxf(px[1], px[2])) + margin;
            float lo_y = fminf(py[0], fminf(py[1], py[2])) - margin, hi_y = fmaxf(py[0], fmaxf(py[1], py[2])) + margin;
            int x0 = (int)floorf(lo_x - 0.5f), x1 = (int)ceilf(hi_x - 0.5f), y0 = (int)floorf(lo_y - 0.5f), y1 = (int)ceilf(hi_y - 0.5f);
            if (x0 < 0) x0 = 0;
            if (y0 < 0) y0 = 0;
            if (x1 > w - 1) x1 = w - 1;
            if (y1 > h - 1) y1 = h - 1;
            for (int y = y0; y <= y1; y++)
                for (int x = x0; x <= x1; x++) {
                    float cx = (float)x + 0.5f, cy = (float)y + 0.5f;
                    float b1 = ((cx - px[0]) * (py[2] - py[0]) - (px[2] - px[0]) * (cy - py[0])) / d;
                    float b2 = ((px[1] - px[0]) * (cy - py[0]) - (cx - px[0]) * (py[1] - py[0])) / d;
                    float b[3] = { 1.0f - b1 - b2, b1, b2 };
                    float dist = 1e30f;
                    for (int i = 0; i < 3; i++) dist = fminf(dist, b[i] * hgt[i]);
                    if (dist < -margin - 1e-4f) continue;
                    fn(user, x, y, f, c, b, dist);
                }
        }
    }
}

typedef struct CovCtx {
    uint8_t* cov;
    int32_t* island; // NULL, else per texel: the face's island + 1
    const int32_t* face_island;
    int w;
} CovCtx;

static void cov_fn(void* user, int x, int y, uint32_t face, const uint32_t corner[3], const float b[3], float dist) {
    (void)corner, (void)b;
    CovCtx* c = user;
    if (dist < 0.0f) return;
    size_t i = (size_t)y * c->w + x;
    c->cov[i] = 1;
    if (c->island) c->island[i] = c->face_island[face] + 1;
}

void textransfer_coverage(const Mesh* m, const float (*uv)[2], int slot, int w, int h, uint8_t* cov) {
    memset(cov, 0, (size_t)w * h);
    CovCtx c = { cov, NULL, NULL, w };
    raster(m, uv, slot, w, h, 0.0f, cov_fn, &c);
}

// The UV islands of a layout: faces joined across their edges where both corners have the same UVs (union-find over
// the edges sorted by their vertices).
typedef struct EdgeRec {
    uint64_t key;
    uint32_t face, la, lb; // the face and its two loops (la at the smaller vertex)
} EdgeRec;

static int cmp_edge(const void* a, const void* b) {
    uint64_t x = ((const EdgeRec*)a)->key, y = ((const EdgeRec*)b)->key;
    return x < y ? -1 : x > y;
}

static int32_t uf_find(int32_t* p, int32_t i) {
    while (p[i] != i) i = p[i] = p[p[i]];
    return i;
}

static int32_t* uv_islands(const Mesh* m, const float (*uv)[2]) {
    int32_t* par = malloc(sizeof *par * (m->face_count ? m->face_count : 1));
    EdgeRec* e = malloc(sizeof *e * (m->loop_count ? m->loop_count : 1));
    if (!par || !e) {
        free(par);
        free(e);
        return NULL;
    }
    for (uint32_t f = 0; f < m->face_count; f++) par[f] = (int32_t)f;
    size_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++)
        for (uint32_t k = 0; k < m->face_size[f]; k++) {
            uint32_t la = m->face_start[f] + k, lb = m->face_start[f] + (k + 1) % m->face_size[f];
            uint32_t va = m->loops[la], vb = m->loops[lb];
            if (va > vb) {
                uint32_t t = la;
                la = lb, lb = t;
                t = va, va = vb, vb = t;
            }
            e[n++] = (EdgeRec){ ((uint64_t)va << 32) | vb, f, la, lb };
        }
    qsort(e, n, sizeof *e, cmp_edge);
    for (size_t i = 0; i + 1 < n; i++) {
        if (e[i].key != e[i + 1].key) continue;
        const EdgeRec *a = &e[i], *b = &e[i + 1];
        bool same = fabsf(uv[a->la][0] - uv[b->la][0]) < 1e-6f && fabsf(uv[a->la][1] - uv[b->la][1]) < 1e-6f &&
                    fabsf(uv[a->lb][0] - uv[b->lb][0]) < 1e-6f && fabsf(uv[a->lb][1] - uv[b->lb][1]) < 1e-6f;
        if (same) par[uf_find(par, (int32_t)a->face)] = uf_find(par, (int32_t)b->face);
    }
    for (uint32_t f = 0; f < m->face_count; f++) par[f] = uf_find(par, (int32_t)f);
    free(e);
    return par;
}

typedef struct XferCtx {
    const float (*uv_src)[2];
    const float* src;         // spread past every island (the last resort)
    const float* raw;         // as given
    const int32_t* src_island; // per source texel: its island + 1 (0: none)
    const int32_t* face_island; // per face: its island in the source layout
    int sw, sh, comps;
    float* dst;
    float* best;              // per destination texel: the distance of the triangle that wrote it
    int dw;
    uint8_t* cov;
} XferCtx;

static void bilinear(const float* img, int w, int h, int comps, float u, float v, float* out) {
    float x = fminf(fmaxf(u * (float)w - 0.5f, 0.0f), (float)w - 1.0f), y = fminf(fmaxf(v * (float)h - 0.5f, 0.0f), (float)h - 1.0f);
    int ix = (int)floorf(x), iy = (int)floorf(y);
    int jx = ix + 1 < w ? ix + 1 : ix, jy = iy + 1 < h ? iy + 1 : iy;
    float fx = x - (float)ix, fy = y - (float)iy;
    const float* a = &img[((size_t)iy * w + ix) * comps];
    const float* b = &img[((size_t)iy * w + jx) * comps];
    const float* c = &img[((size_t)jy * w + ix) * comps];
    const float* d = &img[((size_t)jy * w + jx) * comps];
    for (int k = 0; k < comps; k++) out[k] = (a[k] * (1 - fx) + b[k] * fx) * (1 - fy) + (c[k] * (1 - fx) + d[k] * fx) * fy;
}

// The source at (u, v) read only from the texels of one island: the bilinear weights of the others are left out (the
// texels of another island next to it in the layout are another part of the surface); none of them: the nearest
// texel of the island within 3 texels; none: the spread image.
static void sample_island(const XferCtx* c, float u, float v, int32_t island, float* out) {
    int w = c->sw, h = c->sh, comps = c->comps;
    float x = u * (float)w - 0.5f, y = v * (float)h - 0.5f;
    int ix = (int)floorf(x), iy = (int)floorf(y);
    float fx = x - (float)ix, fy = y - (float)iy;
    float acc[4] = { 0, 0, 0, 0 }, wsum = 0.0f;
    for (int k = 0; k < 4; k++) {
        int tx = ix + (k & 1), ty = iy + (k >> 1);
        if (tx < 0 || ty < 0 || tx >= w || ty >= h) continue;
        size_t t = (size_t)ty * w + tx;
        if (c->src_island[t] != island + 1) continue;
        float wt = ((k & 1) ? fx : 1 - fx) * ((k >> 1) ? fy : 1 - fy);
        if (wt <= 0.0f) continue;
        for (int q = 0; q < comps && q < 4; q++) acc[q] += c->raw[t * comps + q] * wt;
        wsum += wt;
    }
    if (wsum > 1e-4f) {
        for (int q = 0; q < comps && q < 4; q++) out[q] = acc[q] / wsum;
        return;
    }
    float bd = 1e30f;
    size_t bt = SIZE_MAX;
    int cx = (int)floorf(x + 0.5f), cy = (int)floorf(y + 0.5f);
    for (int dy = -3; dy <= 3; dy++)
        for (int dx = -3; dx <= 3; dx++) {
            int tx = cx + dx, ty = cy + dy;
            if (tx < 0 || ty < 0 || tx >= w || ty >= h) continue;
            size_t t = (size_t)ty * w + tx;
            if (c->src_island[t] != island + 1) continue;
            float dd = ((float)tx - x) * ((float)tx - x) + ((float)ty - y) * ((float)ty - y);
            if (dd < bd) bd = dd, bt = t;
        }
    if (bt != SIZE_MAX) {
        for (int q = 0; q < comps; q++) out[q] = c->raw[bt * comps + q];
        return;
    }
    bilinear(c->src, w, h, comps, u, v, out);
}

static void xfer_fn(void* user, int x, int y, uint32_t face, const uint32_t corner[3], const float b[3], float dist) {
    XferCtx* c = user;
    size_t o = (size_t)y * c->dw + x;
    if (!(dist > c->best[o])) return; // the triangle nearest to the texel center wins (inside: the one it is in)
    c->best[o] = dist;
    float u = 0, v = 0;
    for (int i = 0; i < 3; i++) u += c->uv_src[corner[i]][0] * b[i], v += c->uv_src[corner[i]][1] * b[i];
    sample_island(c, u, v, c->face_island[face], &c->dst[o * c->comps]);
    c->cov[o] = 1;
}

bool textransfer_image(const Mesh* m, int slot, const float (*uv_src)[2], const float (*uv_dst)[2], const float* src, int sw, int sh,
                       int comps, float* dst, int dw, int dh, int padding) {
    if (!m || !uv_src || !uv_dst || !src || !dst || sw < 1 || sh < 1 || dw < 1 || dh < 1 || comps < 1) return false;
    size_t sn = (size_t)sw * sh, dn = (size_t)dw * dh;
    float* s = malloc(sn * comps * sizeof(float));
    uint8_t* scov = calloc(sn, 1);
    int32_t* sisl = calloc(sn, sizeof *sisl);
    uint8_t* dcov = calloc(dn, 1);
    float* best = malloc(dn * sizeof *best);
    int32_t* fisl = uv_islands(m, uv_src);
    bool ok = s && scov && sisl && dcov && best && fisl;
    if (ok) {
        // the source's texels by island, and the source spread past its islands (the last resort of a sample)
        CovCtx cc = { scov, sisl, fisl, sw };
        raster(m, uv_src, slot, sw, sh, 0.0f, cov_fn, &cc);
        memcpy(s, src, sn * comps * sizeof(float));
        texexport_dilate(s, sw, sh, comps, scov, -1);
        // the destination: inside its triangles and up to 1.5 texels around them, the surface continued (extrapolated
        // barycentrics) so a filter reading across a seam finds the surface there; the rest spread
        memset(dst, 0, dn * comps * sizeof(float));
        for (size_t i = 0; i < dn; i++) best[i] = -1e30f;
        XferCtx c = { uv_src, s, src, sisl, fisl, sw, sh, comps, dst, best, dw, dcov };
        raster(m, uv_dst, slot, dw, dh, padding != 0 ? 1.5f : 0.0f, xfer_fn, &c);
        if (padding != 0) texexport_dilate(dst, dw, dh, comps, dcov, padding);
    }
    free(s);
    free(scov);
    free(sisl);
    free(dcov);
    free(best);
    free(fisl);
    return ok;
}

int textransfer_uv_maps(const Mesh* m, char (*names)[64], int cap) {
    int n = 0;
    if (!m || cap < 1) return 0;
    snprintf(names[n++], 64, "%s", m->uv_name[0] ? m->uv_name : "UVMap");
    for (int i = 0; m->attrs && i < m->attrs->count && n < cap; i++) {
        const MeshAttr* a = &m->attrs->items[i];
        if (a->domain == MESH_ATTR_CORNER && a->comps == 2 && a->count == m->loop_count &&
            (a->btype == MATTR_B_NONE || a->btype == MATTR_B_FLOAT2)) // UV maps (not custom normals, int pairs)
            snprintf(names[n++], 64, "%s", a->name);
    }
    return n;
}

bool textransfer_project(Scene* s, int object, TexProject* p, const char* uv_name, int* planes, char* err, int cap) {
    if (planes) *planes = 0;
    if (object < 0 || object >= s->object_count || s->objects[object].type != OBJ_MESH || !p) {
        set_err(err, cap, TR("Selecione o objeto de malha que está sendo texturizado."));
        return false;
    }
    Mesh* m = &s->meshes[s->objects[object].mesh];
    const MeshAttr* a = mesh_attr_find(m, uv_name);
    if (!a || a->domain != MESH_ATTR_CORNER || a->comps != 2 || a->count != m->loop_count || !m->uv) {
        set_err(err, cap, TR("O mapa UV de destino não existe na malha."));
        return false;
    }
    for (int si = 0; si < p->set_count; si++)
        if (p->sets[si].udim || p->sets[si].tile_count > 1) {
            set_err(err, cap, TR("Texture sets UDIM ainda não são transferidos."));
            return false;
        }
    // the layouts: the mesh's map (source) and the attribute (destination), copied (the attribute may move)
    size_t nl = m->loop_count;
    float (*uv_src)[2] = malloc(nl * sizeof *uv_src);
    float (*uv_dst)[2] = malloc(nl * sizeof *uv_dst);
    if (!uv_src || !uv_dst) {
        free(uv_src);
        free(uv_dst);
        set_err(err, cap, TR("Memória insuficiente."));
        return false;
    }
    memcpy(uv_src, m->uv, nl * sizeof *uv_src);
    memcpy(uv_dst, a->data, nl * sizeof *uv_dst);
    bool ok = true;
    int moved = 0;
    for (int si = 0; ok && si < p->set_count; si++) {
        TexSet* t = &p->sets[si];
        size_t n = (size_t)t->width * t->height;
        float* src = malloc(n * 4 * sizeof(float));
        float* dst = malloc(n * 4 * sizeof(float));
        ok = src && dst;
        for (int li = 0; ok && li < t->layer_count; li++) {
            TexLayer* l = &t->layers[li];
            for (int which = 0; ok && which < 2; which++) {
                TexEffect* fx = which ? l->mask : l->content;
                int count = which ? l->mask_count : l->content_count;
                for (int e = 0; ok && e < count; e++) {
                    if (fx[e].type != TFX_PAINT) continue;
                    for (int ch = 0; ok && ch < TCH_COUNT; ch++) {
                        TexPlane* pl = fx[e].paint[ch];
                        if (!pl || pl->width != t->width || pl->height != t->height) continue;
                        ok = texplane_read_dense(pl, 0, src) &&
                             textransfer_image(m, t->slot, (const float (*)[2])uv_src, (const float (*)[2])uv_dst, src, t->width,
                                               t->height, 4, dst, t->width, t->height, -1) &&
                             texplane_write_dense(pl, 0, dst);
                        moved += ok;
                    }
                }
            }
        }
        free(src);
        free(dst);
        if (ok) {
            texmaps_unref(t->maps); // the maps of the old layout
            t->maps = NULL;
            texset_touch(t);
        }
    }
    if (ok) { // the new layout becomes the mesh's map; the old one stays in the attribute (doing it again goes back)
        MeshAttr* wa = (MeshAttr*)mesh_attr_find(m, uv_name);
        memcpy(m->uv, uv_dst, nl * sizeof *uv_dst);
        memcpy(wa->data, uv_src, nl * sizeof *uv_src);
        mesh_attr_changed(m, uv_name);
        m->uv_revision++;
    } else set_err(err, cap, TR("Memória insuficiente."));
    free(uv_src);
    free(uv_dst);
    if (planes) *planes = moved;
    return ok;
}

// The .tlend for the Rivora Engine (tlend_engine.h): evaluated meshes and nodes baked in UV space.
#include "tlend_engine.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fileio.h"
#include "i18n.h"
#include "image.h"
#include "material.h"
#include "math3d.h"
#include "mesh.h"
#include "meshmaps.h"
#include "modifier.h"
#include "modifier_eval.h"
#include "modifier_types.h"
#include "nodes.h"
#include "platform.h"
#include "platform_files.h"
#include "render.h"
#include "scene.h"
#include "view3d.h"

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

void tlend_engine_options_default(TlendEngineOptions* o) {
    o->evalmeshes = true;
    o->bakes = true;
    o->resolution = 1024;
}

// --- Evaluated meshes ---------------------------------------------------------------------------------------------------

static bool mesh_has_creases(const Mesh* m) {
    for (uint32_t e = 0; m->ecrease && e < m->edge_count; e++)
        if (m->ecrease[e] > 0.0f) return true;
    return false;
}

bool tlend_engine_wants_evalmesh(const Scene* s, int object) {
    if (!s || object < 0 || object >= s->object_count) return false;
    const Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0) return false;
    for (int i = 0; i < s->mods.count; i++) {
        const Modifier* md = &s->mods.items[i];
        if (md->object != object || !(md->flags & MODF_VIEWPORT)) continue;
        switch (md->type) {
        case MOD_BEVEL: case MOD_BOOLEAN: case MOD_REMESH: case MOD_GEOMETRY_NODES: case MOD_SHRINKWRAP: case MOD_LATTICE:
        case MOD_SURFACE_DEFORM: case MOD_MESH_DEFORM: case MOD_WIRE: case MOD_SPLINE_WRAP: case MOD_CLUSTER:
        case MOD_SOFT_MOD: case MOD_PROXIMITY_WRAP: case MOD_SCREW:
            return true;
        case MOD_SUBSURF: // the Engine subdivides without the creases
            if (mesh_has_creases(&s->meshes[o->mesh])) return true;
            break;
        default: break;
        }
    }
    return false;
}

// --- Which nodes are baked ----------------------------------------------------------------------------------------------

enum { BK_NONE = 0, BK_AO, BK_WIRE, BK_BEVEL, BK_SURFACE };

static bool output_linked(const NodeTree* t, int node, int sock) {
    for (int k = 0; k < t->link_count; k++)
        if (t->links[k].from == node && (sock < 0 || t->links[k].from_sock == sock)) return true;
    return false;
}

static int bake_kind(const NodeTree* t, int node) {
    if (!t || node < 0 || node >= t->node_count || !output_linked(t, node, -1)) return BK_NONE;
    int type = t->nodes[node].type;
    if (type == NODE_AMBIENT_OCCLUSION) return BK_AO;
    if (type == NODE_WIREFRAME) return BK_WIRE;
    if (type == NODE_BEVEL) return BK_BEVEL;
    const NodeDef* d = node_def(type);
    if (!d || !d->idname || strncmp(d->idname, "TlShaderNode", 12) != 0 || d->nout < 1 || d->out[0].type != SOCK_SHADER)
        return BK_NONE;
    // the ones the Engine converts by itself (import_matconv.inc) or that are no surface
    static const char* const own[] = { "TlShaderNodeLayer", "TlShaderNodeWetLayer", "TlShaderNodeBsdfHairToon",
                                       "TlShaderNodeVolumeFire", "TlShaderNodeVolumeSmoke", "TlShaderNodeVolumeExplosion" };
    for (size_t i = 0; i < sizeof own / sizeof own[0]; i++)
        if (strcmp(d->idname, own[i]) == 0) return BK_NONE;
    return output_linked(t, node, 0) ? BK_SURFACE : BK_NONE;
}

bool tlend_engine_bakes_node(const NodeTree* t, int node) { return bake_kind(t, node) != BK_NONE; }

// --- The UV raster: one sample per texel center inside a triangle of the material's faces ------------------------------

typedef struct BkTri {
    vec3 p[3], n[3];  // world
    float uv[3][2];
    vec3 t, b;        // the triangle's tangent and bitangent (world, from the UVs)
    vec3 fn;          // face normal (world)
    float area;
} BkTri;

typedef struct BkRaster {
    int w, h;
    int32_t* tri;     // per texel: the triangle, -1 empty
    float* bary;      // per texel: 3 barycentric weights
    BkTri* tris;
    uint32_t ntri;
} BkRaster;

static void raster_free(BkRaster* r) {
    free(r->tri), free(r->bary), free(r->tris);
    memset(r, 0, sizeof *r);
}

static bool raster_build(BkRaster* r, const Mesh* m, mat4 world, int slot, int w, int h) {
    memset(r, 0, sizeof *r);
    if (!m || !m->uv || !m->face_count) return false;
    uint32_t cap = 0;
    for (uint32_t f = 0; f < m->face_count; f++)
        if (m->face_size[f] >= 3 && (!m->face_mat || (int)m->face_mat[f] == slot || slot < 0)) cap += m->face_size[f] - 2;
    if (!cap) return false;
    // vertex normals (area weighted) for the smooth faces
    vec3* vn = calloc(m->vert_count ? m->vert_count : 1, sizeof *vn);
    r->tris = malloc(sizeof *r->tris * cap);
    r->tri = malloc(sizeof *r->tri * (size_t)w * h);
    r->bary = malloc(sizeof *r->bary * 3 * (size_t)w * h);
    if (!vn || !r->tris || !r->tri || !r->bary) {
        free(vn);
        raster_free(r);
        return false;
    }
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s0 = m->face_start[f], n = m->face_size[f];
        if (n < 3) continue;
        vec3 a = m->co[m->loops[s0]], acc = v3(0, 0, 0);
        for (uint32_t i = 1; i + 1 < n; i++)
            acc = v3_add(acc, v3_cross(v3_sub(m->co[m->loops[s0 + i]], a), v3_sub(m->co[m->loops[s0 + i + 1]], a)));
        for (uint32_t i = 0; i < n; i++) vn[m->loops[s0 + i]] = v3_add(vn[m->loops[s0 + i]], acc);
    }
    mat4 inv, nm; // the normals' matrix: the inverse's transpose
    if (!mat4_inverse(world, &inv)) inv = mat4_identity();
    for (int c = 0; c < 4; c++)
        for (int k = 0; k < 4; k++) nm.m[c * 4 + k] = inv.m[k * 4 + c];
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s0 = m->face_start[f], n = m->face_size[f];
        if (n < 3 || (m->face_mat && slot >= 0 && (int)m->face_mat[f] != slot)) continue;
        bool smooth = mesh_face_smooth(m, f);
        for (uint32_t i = 1; i + 1 < n; i++) {
            uint32_t li[3] = { s0, s0 + i, s0 + i + 1 };
            BkTri* t = &r->tris[r->ntri];
            for (int k = 0; k < 3; k++) {
                uint32_t v = m->loops[li[k]];
                t->p[k] = mat4_mul_point(world, m->co[v]);
                t->n[k] = v3_norm(mat4_mul_dir(nm, vn[v]));
                t->uv[k][0] = m->uv[li[k]][0], t->uv[k][1] = m->uv[li[k]][1];
            }
            vec3 e1 = v3_sub(t->p[1], t->p[0]), e2 = v3_sub(t->p[2], t->p[0]);
            vec3 c = v3_cross(e1, e2);
            t->area = 0.5f * v3_len(c);
            t->fn = t->area > 0.0f ? v3_norm(c) : v3(0, 0, 1);
            if (!smooth) t->n[0] = t->n[1] = t->n[2] = t->fn;
            float du1 = t->uv[1][0] - t->uv[0][0], dv1 = t->uv[1][1] - t->uv[0][1];
            float du2 = t->uv[2][0] - t->uv[0][0], dv2 = t->uv[2][1] - t->uv[0][1];
            float det = du1 * dv2 - du2 * dv1;
            if (fabsf(det) > 1e-12f) {
                float inv = 1.0f / det;
                t->t = v3_scale(v3_sub(v3_scale(e1, dv2), v3_scale(e2, dv1)), inv);
                t->b = v3_scale(v3_sub(v3_scale(e2, du1), v3_scale(e1, du2)), inv);
            } else {
                t->t = v3_norm(e1);
                t->b = v3_cross(t->fn, t->t);
            }
            r->ntri++;
        }
    }
    free(vn);
    r->w = w, r->h = h;
    for (size_t i = 0; i < (size_t)w * h; i++) r->tri[i] = -1;
    for (uint32_t ti = 0; ti < r->ntri; ti++) { // texel centers inside the triangle (the first triangle keeps a texel)
        const BkTri* t = &r->tris[ti];
        float x[3], y[3];
        for (int k = 0; k < 3; k++) x[k] = t->uv[k][0] * (float)w - 0.5f, y[k] = t->uv[k][1] * (float)h - 0.5f;
        float den = (y[1] - y[2]) * (x[0] - x[2]) + (x[2] - x[1]) * (y[0] - y[2]);
        if (fabsf(den) < 1e-12f) continue;
        int x0 = (int)floorf(fminf(x[0], fminf(x[1], x[2]))), x1 = (int)ceilf(fmaxf(x[0], fmaxf(x[1], x[2])));
        int y0 = (int)floorf(fminf(y[0], fminf(y[1], y[2]))), y1 = (int)ceilf(fmaxf(y[0], fmaxf(y[1], y[2])));
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > w - 1) x1 = w - 1;
        if (y1 > h - 1) y1 = h - 1;
        for (int py = y0; py <= y1; py++)
            for (int px = x0; px <= x1; px++) {
                float a = ((y[1] - y[2]) * ((float)px - x[2]) + (x[2] - x[1]) * ((float)py - y[2])) / den;
                float b = ((y[2] - y[0]) * ((float)px - x[2]) + (x[0] - x[2]) * ((float)py - y[2])) / den;
                float c = 1.0f - a - b;
                const float eps = -1e-4f;
                size_t at = (size_t)py * w + px;
                if (a < eps || b < eps || c < eps || r->tri[at] >= 0) continue;
                r->tri[at] = (int32_t)ti;
                r->bary[at * 3] = a, r->bary[at * 3 + 1] = b, r->bary[at * 3 + 2] = c;
            }
    }
    return true;
}

typedef struct BkSample { vec3 P, N, T, B; float u, v; } BkSample;

static bool raster_sample(const BkRaster* r, size_t at, BkSample* s) {
    int ti = r->tri[at];
    if (ti < 0) return false;
    const BkTri* t = &r->tris[ti];
    const float* w = &r->bary[at * 3];
    s->P = v3_add(v3_add(v3_scale(t->p[0], w[0]), v3_scale(t->p[1], w[1])), v3_scale(t->p[2], w[2]));
    vec3 n = v3_add(v3_add(v3_scale(t->n[0], w[0]), v3_scale(t->n[1], w[1])), v3_scale(t->n[2], w[2]));
    s->N = v3_dot(n, n) > 1e-12f ? v3_norm(n) : t->fn;
    vec3 tt = v3_sub(t->t, v3_scale(s->N, v3_dot(s->N, t->t))); // Gram-Schmidt against the shading normal
    s->T = v3_dot(tt, tt) > 1e-12f ? v3_norm(tt) : v3_norm(v3_cross(fabsf(s->N.z) < 0.9f ? v3(0, 0, 1) : v3(1, 0, 0), s->N));
    float hand = v3_dot(v3_cross(s->N, s->T), t->b) < 0.0f ? -1.0f : 1.0f;
    s->B = v3_scale(v3_cross(s->N, s->T), hand);
    s->u = t->uv[0][0] * w[0] + t->uv[1][0] * w[1] + t->uv[2][0] * w[2];
    s->v = t->uv[0][1] * w[0] + t->uv[1][1] * w[1] + t->uv[2][1] * w[2];
    return true;
}

// A world direction as a tangent space normal map texel (OpenGL: +Y up)
static void to_tangent_rgb(const BkSample* s, vec3 d, float out[3]) {
    vec3 n = v3_dot(d, d) > 1e-12f ? v3_norm(d) : s->N;
    float x = v3_dot(n, s->T), y = v3_dot(n, s->B), z = v3_dot(n, s->N);
    out[0] = x * 0.5f + 0.5f, out[1] = y * 0.5f + 0.5f, out[2] = z * 0.5f + 0.5f;
}

// --- Images ------------------------------------------------------------------------------------------------------------

typedef struct BkImage { float* rgb; uint8_t* filled; } BkImage; // 3 floats per texel, row 0 = v 0

static bool bk_image_alloc(BkImage* im, const BkRaster* r) {
    im->rgb = calloc((size_t)r->w * r->h * 3, sizeof(float));
    im->filled = calloc((size_t)r->w * r->h, 1);
    if (!im->rgb || !im->filled) {
        free(im->rgb), free(im->filled);
        im->rgb = NULL, im->filled = NULL;
        return false;
    }
    return true;
}

static void bk_image_free(BkImage* im) {
    free(im->rgb), free(im->filled);
    im->rgb = NULL, im->filled = NULL;
}

// Margin past the islands (the texture's bilinear filter and mips read there): each pass fills the empty texels next to
// filled ones with their mean.
static void bk_image_dilate(BkImage* im, int w, int h, int passes) {
    uint8_t* next = malloc((size_t)w * h);
    if (!next) return;
    for (int p = 0; p < passes; p++) {
        memcpy(next, im->filled, (size_t)w * h);
        bool any = false;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                size_t at = (size_t)y * w + x;
                if (im->filled[at]) continue;
                float acc[3] = { 0, 0, 0 };
                int n = 0;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        int nx = x + dx, ny = y + dy;
                        if ((dx || dy) && nx >= 0 && ny >= 0 && nx < w && ny < h && im->filled[(size_t)ny * w + nx]) {
                            const float* c = &im->rgb[((size_t)ny * w + nx) * 3];
                            acc[0] += c[0], acc[1] += c[1], acc[2] += c[2], n++;
                        }
                    }
                if (!n) continue;
                for (int k = 0; k < 3; k++) im->rgb[at * 3 + k] = acc[k] / (float)n;
                next[at] = 1;
                any = true;
            }
        memcpy(im->filled, next, (size_t)w * h);
        if (!any) break;
    }
    free(next);
    // past the margin: the islands' mean (the smallest mips blend toward it, not toward black)
    double mean[3] = { 0, 0, 0 };
    size_t n = 0;
    for (size_t i = 0; i < (size_t)w * h; i++)
        if (im->filled[i]) mean[0] += im->rgb[i * 3], mean[1] += im->rgb[i * 3 + 1], mean[2] += im->rgb[i * 3 + 2], n++;
    if (!n) return;
    for (size_t i = 0; i < (size_t)w * h; i++)
        if (!im->filled[i])
            for (int k = 0; k < 3; k++) im->rgb[i * 3 + k] = (float)(mean[k] / (double)n);
}

static float srgb_encode(float c) {
    c = fminf(fmaxf(c, 0.0f), 1.0f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1.0f / 2.4f) - 0.055f;
}

static bool bk_write_png(const BkImage* im, int w, int h, bool srgb, const char* path) {
    uint8_t* px = malloc((size_t)w * h * 4);
    if (!px) return false;
    for (int y = 0; y < h; y++) { // the PNG's top row is v 1
        const float* src = &im->rgb[(size_t)(h - 1 - y) * w * 3];
        uint8_t* dst = &px[(size_t)y * w * 4];
        for (int x = 0; x < w; x++) {
            for (int k = 0; k < 3; k++) {
                float c = srgb ? srgb_encode(src[x * 3 + k]) : fminf(fmaxf(src[x * 3 + k], 0.0f), 1.0f);
                dst[x * 4 + k] = (uint8_t)(c * 255.0f + 0.5f);
            }
            dst[x * 4 + 3] = 255;
        }
    }
    bool ok = png_write_rgba(path, px, w, h);
    free(px);
    return ok;
}

// --- The bake jobs (one row of texels per index) ----------------------------------------------------------------------

typedef struct BkJob {
    const BkRaster* r;
    int kind;
    BkImage* out[TLEND_BAKE_MAX];
    // BK_SURFACE
    const RenderShaderEval* eval;
    // BK_AO: the AO map and the Color input (a constant, or the evaluator of what is linked into it)
    const TexImage* ao;
    float color[3];
    const RenderShaderEval* color_eval;
    // BK_WIRE
    float size;
    // BK_BEVEL: the triangles in a grid of cells of the radius
    float radius;
    vec3 gmin;
    int gn[3];
    uint32_t *cell_start, *cell_tris;
} BkJob;

static void bevel_normal(const BkJob* j, const BkSample* s, vec3* out) {
    const BkRaster* r = j->r;
    vec3 acc = v3(0, 0, 0);
    int c[3];
    float pc[3] = { (s->P.x - j->gmin.x) / j->radius, (s->P.y - j->gmin.y) / j->radius, (s->P.z - j->gmin.z) / j->radius };
    for (int k = 0; k < 3; k++) c[k] = (int)floorf(pc[k]);
    for (int dz = -1; dz <= 1; dz++)
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                int x = c[0] + dx, y = c[1] + dy, z = c[2] + dz;
                if (x < 0 || y < 0 || z < 0 || x >= j->gn[0] || y >= j->gn[1] || z >= j->gn[2]) continue;
                size_t cell = ((size_t)z * j->gn[1] + y) * j->gn[0] + x;
                for (uint32_t i = j->cell_start[cell]; i < j->cell_start[cell + 1]; i++) {
                    const BkTri* t = &r->tris[j->cell_tris[i]];
                    // the distance to the triangle's plane, kept only where the point projects near the triangle
                    float d = fabsf(v3_dot(v3_sub(s->P, t->p[0]), t->fn));
                    if (d > j->radius) continue;
                    vec3 cen = v3_scale(v3_add(v3_add(t->p[0], t->p[1]), t->p[2]), 1.0f / 3.0f);
                    float reach = j->radius + sqrtf(t->area * 2.0f);
                    if (v3_len(v3_sub(cen, s->P)) > reach) continue;
                    float wgt = (1.0f - d / j->radius);
                    acc = v3_add(acc, v3_scale(t->fn, wgt * wgt * fminf(t->area, j->radius * j->radius)));
                }
            }
    // the surface's own normal leads; the neighbors round the edges
    *out = v3_dot(acc, acc) > 1e-20f ? v3_norm(v3_add(v3_norm(acc), s->N)) : s->N;
}

static void bake_row(void* arg, int y) {
    const BkJob* j = arg;
    const BkRaster* r = j->r;
    for (int x = 0; x < r->w; x++) {
        size_t at = (size_t)y * r->w + x;
        BkSample s;
        if (!raster_sample(r, at, &s)) continue;
        float v[TLEND_BAKE_MAX][3];
        memset(v, 0, sizeof v);
        switch (j->kind) {
        case BK_SURFACE: {
            RenderPbr p;
            render_shader_eval_pbr(j->eval, s.P, s.N, s.T, s.u, s.v, &p);
            memcpy(v[0], p.base, sizeof v[0]);
            v[1][0] = v[1][1] = v[1][2] = p.roughness;
            to_tangent_rgb(&s, v3(p.normal[0], p.normal[1], p.normal[2]), v[2]);
            // the 4th map is the emission, or the metallic when bake_material_node chose it (color[0] < 0)
            if (j->color[0] < 0.0f) v[3][0] = v[3][1] = v[3][2] = p.metallic;
            else memcpy(v[3], p.emission, sizeof v[3]);
            break;
        }
        case BK_AO: {
            float ao = 1.0f;
            if (j->ao && j->ao->data) {
                const float* a = &j->ao->data[at * (size_t)j->ao->channels];
                ao = a[0];
            }
            float col[3] = { j->color[0], j->color[1], j->color[2] };
            if (j->color_eval) render_shader_eval_value(j->color_eval, s.P, s.N, s.T, s.u, s.v, col);
            for (int k = 0; k < 3; k++) v[0][k] = col[k] * ao;
            v[1][0] = v[1][1] = v[1][2] = ao;
            break;
        }
        case BK_WIRE: { // Cycles' wireframe: within half the size of a triangle edge (world units)
            const BkTri* t = &r->tris[r->tri[at]];
            const float* w = &r->bary[at * 3];
            float dmin = 1e30f;
            for (int k = 0; k < 3; k++) {
                float el = v3_len(v3_sub(t->p[(k + 2) % 3], t->p[(k + 1) % 3])); // the edge opposite vertex k
                if (el <= 0.0f) continue;
                float hgt = 2.0f * t->area / el;
                dmin = fminf(dmin, w[k] * hgt);
            }
            float fac = dmin < j->size * 0.5f ? 1.0f : 0.0f;
            v[0][0] = v[0][1] = v[0][2] = fac;
            break;
        }
        case BK_BEVEL: {
            vec3 n;
            bevel_normal(j, &s, &n);
            to_tangent_rgb(&s, n, v[0]);
            break;
        }
        default: break;
        }
        for (int k = 0; k < TLEND_BAKE_MAX; k++) {
            BkImage* im = j->out[k];
            if (!im || !im->rgb) continue;
            memcpy(&im->rgb[at * 3], v[k], sizeof v[k]);
            im->filled[at] = 1;
        }
    }
}

static bool bevel_grid(BkJob* j) {
    const BkRaster* r = j->r;
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    for (uint32_t i = 0; i < r->ntri; i++)
        for (int k = 0; k < 3; k++) lo = v3_min(lo, r->tris[i].p[k]), hi = v3_max(hi, r->tris[i].p[k]);
    vec3 ext = v3_sub(hi, lo);
    float cell = j->radius;
    float big = fmaxf(ext.x, fmaxf(ext.y, ext.z));
    if (big / cell > 256.0f) cell = big / 256.0f, j->radius = fmaxf(j->radius, cell); // a bounded grid
    j->radius = cell;
    j->gmin = lo;
    j->gn[0] = (int)(ext.x / cell) + 1, j->gn[1] = (int)(ext.y / cell) + 1, j->gn[2] = (int)(ext.z / cell) + 1;
    size_t ncell = (size_t)j->gn[0] * j->gn[1] * j->gn[2];
    j->cell_start = calloc(ncell + 1, sizeof *j->cell_start);
    if (!j->cell_start) return false;
    // each triangle goes into the cells its box touches (counted, then filled)
    for (int pass = 0; pass < 2; pass++) {
        uint32_t* fill = NULL;
        if (pass == 1) {
            for (size_t c = 0; c < ncell; c++) j->cell_start[c + 1] += j->cell_start[c];
            j->cell_tris = malloc(sizeof *j->cell_tris * (j->cell_start[ncell] ? j->cell_start[ncell] : 1));
            fill = calloc(ncell, sizeof *fill);
            if (!j->cell_tris || !fill) {
                free(fill);
                return false;
            }
        }
        for (uint32_t i = 0; i < r->ntri; i++) {
            vec3 a = r->tris[i].p[0], b = a;
            for (int k = 1; k < 3; k++) a = v3_min(a, r->tris[i].p[k]), b = v3_max(b, r->tris[i].p[k]);
            int c0[3] = { (int)((a.x - lo.x) / cell), (int)((a.y - lo.y) / cell), (int)((a.z - lo.z) / cell) };
            int c1[3] = { (int)((b.x - lo.x) / cell), (int)((b.y - lo.y) / cell), (int)((b.z - lo.z) / cell) };
            for (int z = c0[2]; z <= c1[2] && z < j->gn[2]; z++)
                for (int y = c0[1]; y <= c1[1] && y < j->gn[1]; y++)
                    for (int x = c0[0]; x <= c1[0] && x < j->gn[0]; x++) {
                        size_t c = ((size_t)z * j->gn[1] + y) * j->gn[0] + x;
                        if (pass == 0) j->cell_start[c + 1]++;
                        else j->cell_tris[j->cell_start[c] + fill[c]++] = i;
                    }
        }
        free(fill);
    }
    return true;
}

// --- Prepare -----------------------------------------------------------------------------------------------------------

static void clean_file_part(char* out, size_t cap, const char* in) {
    size_t n = 0;
    for (const unsigned char* p = (const unsigned char*)in; *p && n + 1 < cap; p++) {
        bool ok = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_';
        out[n++] = ok ? (char)*p : '_';
    }
    out[n] = 0;
    if (!n && cap > 1) snprintf(out, cap, "m");
}

// The first mesh object with the material in a slot (its slot in *slot), -1
static int object_of_material(const Scene* s, int mat, int* slot) {
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type != OBJ_MESH || o->mesh < 0) continue;
        for (int k = 0; k < o->slot_count; k++)
            if (o->mat_slots[k] == mat) {
                *slot = k;
                return i;
            }
    }
    return -1;
}

static TlendBakeNode* add_bake(TlendEngineExtras* x, const NodeTree* t, int node) {
    TlendBakeNode* nb = realloc(x->bakes, sizeof *nb * (size_t)(x->bake_count + 1));
    if (!nb) return NULL;
    x->bakes = nb;
    TlendBakeNode* b = &nb[x->bake_count++];
    memset(b, 0, sizeof *b);
    b->tree = t, b->node = node;
    return b;
}

static void path_split(const char* tlend_path, char* dir, size_t dir_cap, char* stem, size_t stem_cap) {
    const char* slash = strrchr(tlend_path, '/');
    const char* bs = strrchr(tlend_path, '\\');
    if (bs && (!slash || bs > slash)) slash = bs;
    const char* name = slash ? slash + 1 : tlend_path;
    size_t dl = slash ? (size_t)(slash - tlend_path) : 0;
    if (dl >= dir_cap) dl = dir_cap - 1;
    memcpy(dir, tlend_path, dl);
    dir[dl] = 0;
    snprintf(stem, stem_cap, "%s", name);
    char* dot = strrchr(stem, '.');
    if (dot) *dot = 0;
}

static int bake_material_node(Scene* s, TlendEngineExtras* x, int mat, int node, int kind, const char* dir,
                              const char* folder, int res, IoReport* rep) {
    const Material* m = &s->materials[mat];
    const NodeTree* t = m->tree;
    const Node* nd = &t->nodes[node];
    int slot = 0, oi = object_of_material(s, mat, &slot);
    if (oi < 0) return 0;
    const Object* o = &s->objects[oi];
    const Mesh* mesh = oi < x->eval_count && x->eval && x->eval[oi] ? x->eval[oi] : &s->meshes[o->mesh];
    mat4 world = object_matrix(o);
    BkRaster r;
    if (!raster_build(&r, mesh, world, slot, res, res)) {
        if (rep) io_report_warn(rep, TR("%s: o nó %d não foi assado (a malha não tem UV nessas faces)"), m->name, node);
        return 0;
    }
    BkJob j;
    memset(&j, 0, sizeof j);
    j.r = &r;
    j.kind = kind;
    BkImage imgs[TLEND_BAKE_MAX];
    memset(imgs, 0, sizeof imgs);
    const char* suffix[TLEND_BAKE_MAX] = { NULL };
    int sock[TLEND_BAKE_MAX] = { 0 }, cs[TLEND_BAKE_MAX] = { 0 };
    int count = 0;
    RenderShaderEval* ev = NULL;
    RenderShaderEval* cev = NULL;
    MeshMapSet maps;
    memset(&maps, 0, sizeof maps);
    vec3 bmin = v3(-1, -1, -1), bmax = v3(1, 1, 1);
    if (mesh->vert_count) {
        bmin = bmax = mesh->co[0];
        for (uint32_t v = 1; v < mesh->vert_count; v++) bmin = v3_min(bmin, mesh->co[v]), bmax = v3_max(bmax, mesh->co[v]);
    }
    switch (kind) {
    case BK_SURFACE: {
        ev = render_shader_eval_new(t, RSE_PREVIEW, node, 0, world, bmin, bmax);
        if (!ev) break;
        // a probe of the 4th map: emission when any texel glows, else metallic when any has metal
        bool glow = false, metal = false;
        for (size_t at = 0; at < (size_t)r.w * r.h && !(glow && metal); at += 61) {
            BkSample smp;
            if (!raster_sample(&r, at, &smp)) continue;
            RenderPbr p;
            render_shader_eval_pbr(ev, smp.P, smp.N, smp.T, smp.u, smp.v, &p);
            glow |= p.emission[0] > 1e-4f || p.emission[1] > 1e-4f || p.emission[2] > 1e-4f;
            metal |= p.metallic > 1e-3f;
        }
        suffix[0] = "basecolor", cs[0] = 0;
        suffix[1] = "roughness", cs[1] = 1;
        suffix[2] = "normal", cs[2] = 1;
        count = 3;
        if (glow) suffix[3] = "emission", cs[3] = 0, count = 4;
        else if (metal) suffix[3] = "metallic", cs[3] = 1, count = 4, j.color[0] = -1.0f; // bake_row: the metallic
        j.eval = ev;
        break;
    }
    case BK_AO: {
        MeshMapSettings set;
        meshmaps_settings_default(&set);
        set.width = set.height = res;
        set.material_slot = slot;
        set.map_mask = 1u << MESHMAP_AO;
        vec3 ext = v3_sub(bmax, bmin);
        float diag = v3_len(ext) * fmaxf(fmaxf(v3_len(mat4_mul_dir(world, v3(1, 0, 0))), v3_len(mat4_mul_dir(world, v3(0, 1, 0)))),
                                         v3_len(mat4_mul_dir(world, v3(0, 0, 1))));
        set.ao_distance = diag > 0.0f ? fminf(nd->in[1][0] / diag, 1.0f) : 0.0f;
        set.dilation = 0;
        char merr[256] = "";
        if (!meshmaps_bake(s, oi, &set, &maps, 0, merr, sizeof merr) && rep)
            io_report_warn(rep, TR("%s: a oclusão de ambiente não foi assada (%s)"), m->name, merr);
        j.ao = maps.map[MESHMAP_AO].data && maps.map[MESHMAP_AO].width == res && maps.map[MESHMAP_AO].height == res
                   ? &maps.map[MESHMAP_AO]
                   : NULL;
        memcpy(j.color, nd->in[0], sizeof j.color);
        for (int k = 0; k < t->link_count; k++)
            if (t->links[k].to == node && t->links[k].to_sock == 0) {
                cev = render_shader_eval_new(t, RSE_PREVIEW, t->links[k].from, t->links[k].from_sock, world, bmin, bmax);
                break;
            }
        j.color_eval = cev;
        if (output_linked(t, node, 0)) suffix[count] = "color", sock[count] = 0, cs[count] = 0, count++;
        if (output_linked(t, node, 1)) suffix[count] = "ao", sock[count] = 1, cs[count] = 1, count++;
        break;
    }
    case BK_WIRE:
        j.size = nd->in[0][0];
        if (nd->prop[0] && rep) io_report_warn(rep, TR("%s: Aramado em pixels assado com o tamanho em metros"), m->name);
        suffix[0] = "wire", cs[0] = 1, count = 1;
        break;
    case BK_BEVEL:
        j.radius = fmaxf(nd->in[0][0], 1e-5f);
        if (!bevel_grid(&j)) count = 0;
        else suffix[0] = "normal", cs[0] = 1, count = 1;
        break;
    default: break;
    }
    int written = 0;
    bool ready = count > 0 && (kind != BK_SURFACE || ev);
    // the image slots bake_row fills: AO's are 0 (Color) and 1 (AO) whatever is linked
    int slot_of[TLEND_BAKE_MAX];
    for (int k = 0; k < count; k++) slot_of[k] = kind == BK_AO ? sock[k] : k;
    for (int k = 0; k < count && ready; k++) ready = bk_image_alloc(&imgs[slot_of[k]], &r);
    if (ready) {
        for (int k = 0; k < count; k++) j.out[slot_of[k]] = &imgs[slot_of[k]];
        tl_parallel_for(r.h, bake_row, &j);
        TlendBakeNode* b = add_bake(x, t, node);
        char mname[64], full[1100];
        clean_file_part(mname, sizeof mname, m->name);
        for (int k = 0; k < count && b; k++) {
            BkImage* im = &imgs[slot_of[k]];
            bk_image_dilate(im, r.w, r.h, 16);
            char rel[TLEND_BAKE_PATH];
            snprintf(rel, sizeof rel, "%s/%s_%d_%s.png", folder, mname, node, suffix[k]);
            snprintf(full, sizeof full, "%s%s%s", dir, dir[0] ? "/" : "", rel);
            if (!bk_write_png(im, r.w, r.h, cs[k] == 0, full)) {
                if (rep) io_report_warn(rep, TR("Não foi possível gravar %s"), rel);
                continue;
            }
            int bi = b->count++;
            b->sock[bi] = kind == BK_AO ? sock[k] : 0;
            b->colorspace[bi] = cs[k];
            snprintf(b->file[bi], sizeof b->file[bi], "%s", rel);
            written++;
        }
        if (b && !b->count) x->bake_count--;
    }
    for (int k = 0; k < TLEND_BAKE_MAX; k++) bk_image_free(&imgs[k]);
    free(j.cell_start), free(j.cell_tris);
    meshmaps_free(&maps);
    if (ev) render_shader_eval_free(ev);
    if (cev) render_shader_eval_free(cev);
    raster_free(&r);
    return written;
}

bool tlend_engine_prepare(Scene* s, const char* tlend_path, const TlendEngineOptions* opt, TlendEngineExtras* x,
                          IoReport* rep, char* err, size_t err_cap) {
    memset(x, 0, sizeof *x);
    x->scene = s;
    TlendEngineOptions def;
    if (!opt) tlend_engine_options_default(&def), opt = &def;
    if (opt->evalmeshes && s->object_count > 0) {
        x->eval = calloc((size_t)s->object_count, sizeof *x->eval);
        if (!x->eval) {
            set_err(err, err_cap, TR("Memória insuficiente."));
            return false;
        }
        x->eval_count = s->object_count;
        for (int i = 0; i < s->object_count; i++)
            if (tlend_engine_wants_evalmesh(s, i)) x->eval[i] = mods_eval_export(s, i, false, false);
    }
    if (!opt->bakes) return true;
    int res = opt->resolution < 256 ? 256 : opt->resolution > 4096 ? 4096 : opt->resolution;
    char dir[1024], stem[256], folder[300];
    path_split(tlend_path, dir, sizeof dir, stem, sizeof stem);
    char cstem[256];
    clean_file_part(cstem, sizeof cstem, stem);
    snprintf(folder, sizeof folder, "%s_assados", cstem);
    bool made_dir = false;
    for (int mi = 0; mi < s->material_count; mi++) {
        const NodeTree* t = s->materials[mi].tree;
        for (int n = 0; t && n < t->node_count; n++) {
            int kind = bake_kind(t, n);
            if (kind == BK_NONE) continue;
            int slot = 0;
            if (object_of_material(s, mi, &slot) < 0) continue;
            if (!made_dir) {
                char full[1400];
                snprintf(full, sizeof full, "%s%s%s", dir, dir[0] ? "/" : "", folder);
                if (!tl_make_dirs(full)) {
                    set_err(err, err_cap, TR("Não foi possível criar a pasta das imagens assadas."));
                    return false;
                }
                made_dir = true;
            }
            int w = bake_material_node(s, x, mi, n, kind, dir, folder, res, rep);
            if (rep) rep->images += w;
        }
    }
    return true;
}

void tlend_engine_free(TlendEngineExtras* x) {
    for (int i = 0; x->eval && i < x->eval_count; i++)
        if (x->eval[i]) mods_mesh_delete(x->eval[i]);
    free(x->eval);
    free(x->bakes);
    memset(x, 0, sizeof *x);
}

const TlendBakeNode* tlend_engine_bake_of(const TlendEngineExtras* x, const NodeTree* t, int node) {
    for (int i = 0; x && i < x->bake_count; i++)
        if (x->bakes[i].tree == t && x->bakes[i].node == node) return &x->bakes[i];
    return NULL;
}

bool tlend_engine_export(Scene* s, const char* path, const TlendEngineOptions* o, IoReport* rep, char* err, size_t err_cap) {
    TlendEngineExtras x;
    if (!tlend_engine_prepare(s, path, o, &x, rep, err, err_cap)) {
        tlend_engine_free(&x);
        return false;
    }
    View3D v;
    view3d_init(&v);
    bool ok = scene_save_file_engine(s, &v, path, &x, err, err_cap);
    if (ok && rep) {
        rep->objects = s->object_count;
        rep->materials = s->material_count;
        for (int i = 0; i < x.eval_count; i++) rep->meshes += x.eval[i] != NULL;
    }
    tlend_engine_free(&x);
    return ok;
}

static bool export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    (void)opt;
    TlendEngineOptions o;
    tlend_engine_options_default(&o);
    double t0 = tl_time_seconds();
    bool ok = tlend_engine_export(s, path, &o, rep, err, err_cap);
    if (rep) rep->seconds = tl_time_seconds() - t0;
    return ok;
}

const IoFormat g_io_tlend_engine = {
    .id = IO_FMT_TLEND_ENGINE,
    .category = IO_CAT_SPECIAL,
    .name = "Rivora Engine (.tlend)",
    .extensions = "tlend",
    .tooltip = N_("O arquivo do Tlender com o que a Rivora Engine não refaz sozinha: as malhas com os modificadores aplicados e "
                  "os nós que dependem da malha e os materiais próprios do Tlender assados em imagens"),
    .can_import = false,
    .can_export = true,
    .export_file = export_file,
};

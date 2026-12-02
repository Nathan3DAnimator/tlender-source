// Per-strand shading of hair (hair_shade.h): the surface's material and color at the roots, the color through the
// shading kernel run on the CPU (its SVM interpreter over a small kernel data block of its own).
#include "hair_shade.h"
#include "shgroup.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"
#include "material.h"
#include "platform.h"
#include "render_tables.h"
#include "scene.h"
#include "svm_compile.h"

#include "kernel/kernel_types.h"

// What the shading kernel reads here: the data block and the image texels (kernel_globals.h)
struct KernelGlobals {
    const float* f;
    const uint32_t* tex;
};
static inline float kfetch(const KernelGlobals* kg, int i) { return kg->f[i]; }
static inline kuint ktex_fetch(const KernelGlobals* kg, int i) { return kg->tex[i]; }
// No triangles here: the Attribute node's instruction finds no attribute table (KD_ATTR_OFFSET 0)
static inline KTriangle fetch_triangle(const KernelGlobals* kg, int prim) {
    KTriangle t;
    memset(&t, 0, sizeof t);
    (void)kg, (void)prim;
    return t;
}

#include "kernel/kernel_svm.h"

#define SHADE_MAX_IMAGES 256

typedef struct ShadeImages {
    const TlImage* img[SHADE_MAX_IMAGES];
    int kind[SHADE_MAX_IMAGES];
    int n;
} ShadeImages;

static int shade_image_id(void* user, const char* path, int kind) {
    ShadeImages* t = user;
    const TlImage* im = image_cache_get(path);
    bool any_tile = false;
    for (int k = 0; im && k < im->tile_count && !any_tile; k++) any_tile = im->tile[k] && im->tile[k]->texels;
    if (!im || (!im->texels && !any_tile)) return -1;
    for (int i = 0; i < t->n; i++)
        if (t->img[i] == im && t->kind[i] == kind) return i;
    if (t->n == SHADE_MAX_IMAGES) return -1;
    t->img[t->n] = im;
    t->kind[t->n] = kind;
    return t->n++;
}

static void put_int(float* f, int at, int v) { memcpy(&f[at], &v, sizeof v); }
static int get_int(const float* f, int at) {
    int v;
    memcpy(&v, &f[at], sizeof v);
    return v;
}
static void put_rows(float* f, mat4 m) {
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) f[r * 4 + c] = m.m[c * 4 + r];
}

// One evaluation job: the kernel data and, per strand, its point on the surface
typedef struct ColorJob {
    KernelGlobals kg;
    const Mesh* m;
    mat4 model, normal_m;
    uint32_t n;
    const uint32_t* tri;
    const float (*bary)[2];
    const int* mat;
    const int* entry;       // per material index + 1: the program (-1: constant)
    const float* constant;  // per material index + 1: rgb
    float* rgb;
} ColorJob;

#define COLOR_CHUNK 1024

static void eval_colors(void* arg, int chunk) {
    ColorJob* j = arg;
    uint32_t i0 = (uint32_t)chunk * COLOR_CHUNK, i1 = i0 + COLOR_CHUNK < j->n ? i0 + COLOR_CHUNK : j->n;
    const Mesh* m = j->m;
    for (uint32_t i = i0; i < i1; i++) {
        int mi = j->mat[i] + 1;
        float* out = j->rgb + (size_t)i * 3;
        uint32_t t = j->tri[i];
        if (j->entry[mi] < 0 || t >= m->tri_count) {
            memcpy(out, j->constant + mi * 3, sizeof(float) * 3);
            continue;
        }
        float b1 = j->bary[i][0], b2 = j->bary[i][1], b0 = 1.0f - b1 - b2;
        uint32_t l[3] = { m->rindices[3 * t], m->rindices[3 * t + 1], m->rindices[3 * t + 2] };
        vec3 p[3];
        float uv[3][2];
        vec3 nrm = v3(0, 0, 0);
        for (int k = 0; k < 3; k++) {
            p[k] = mat4_mul_point(j->model, m->co[m->loops[l[k]]]);
            uv[k][0] = m->uv ? m->uv[l[k]][0] : 0.0f;
            uv[k][1] = m->uv ? m->uv[l[k]][1] : 0.0f;
            const float* cn = l[k] < m->rvert_count ? m->rverts[l[k]].nrm : NULL;
            float w = k == 0 ? b0 : (k == 1 ? b1 : b2);
            if (cn) nrm = v3_add(nrm, v3_scale(v3(cn[0], cn[1], cn[2]), w));
        }
        vec3 e1 = v3_sub(p[1], p[0]), e2 = v3_sub(p[2], p[0]);
        vec3 ng = v3_norm(v3_cross(e1, e2));
        vec3 n = v3_dot(nrm, nrm) > 1e-12f ? v3_norm(mat4_mul_dir(j->normal_m, nrm)) : ng;
        ShadingData sd;
        memset(&sd, 0, sizeof sd);
        sd.P = v3_add(v3_add(v3_scale(p[0], b0), v3_scale(p[1], b1)), v3_scale(p[2], b2));
        sd.N = n;
        sd.Ng = v3_dot(ng, n) < 0.0f ? v3_neg(ng) : ng;
        sd.wo = n;
        sd.uv = make_float2(uv[0][0] * b0 + uv[1][0] * b1 + uv[2][0] * b2, uv[0][1] * b0 + uv[1][1] * b1 + uv[2][1] * b2);
        float du1 = uv[1][0] - uv[0][0], dv1 = uv[1][1] - uv[0][1], du2 = uv[2][0] - uv[0][0], dv2 = uv[2][1] - uv[0][1];
        float det = du1 * dv2 - dv1 * du2;
        sd.dPdu = fabsf(det) > 1e-12f ? v3_norm(v3_scale(v3_sub(v3_scale(e1, dv2), v3_scale(e2, dv1)), 1.0f / det)) : v3_norm(e1);
        sd.Po = sd.P;
        sd.generated = object_generated(&j->kg, 0, sd.P);
        sd.object = 0;
        sd.mat = 0;
        sd.prim = -1;
        sd.light = -1;
        sd.info = -1;
        sd.kind = KPRIM_MESH;
        sd.footprint = 1e-3f;
        sd.path_flag = PATH_CAMERA;
        SvmResult r = svm_eval(&j->kg, sd, j->entry[mi], false, false);
        vec3 c = r.c.emission;
        out[0] = c.x, out[1] = c.y, out[2] = c.z;
    }
}

bool hair_surface_colors(const Scene* s, int object, uint32_t n, const uint32_t* tri, const float (*bary)[2],
                         const int* mat, float* rgb) {
    if (object < 0 || object >= s->object_count || s->objects[object].mesh < 0) return false;
    const Object* so = &s->objects[object];
    const Mesh* m = &s->meshes[so->mesh];
    int nm = s->material_count + 1; // index 0: no material (the object's color)
    int* entry = malloc(sizeof(int) * (size_t)nm);
    float* constant = malloc(sizeof(float) * 3 * (size_t)nm);
    SvmCompiled* comp = calloc((size_t)nm, sizeof *comp);
    bool* used = calloc((size_t)nm, sizeof *used);
    ShadeImages* images = calloc(1, sizeof *images);
    bool ok = entry && constant && comp && used && images;
    float* f = NULL;
    uint32_t* tex = NULL;
    if (!ok) goto done;
    for (uint32_t i = 0; i < n; i++) used[mat[i] + 1 >= 0 && mat[i] + 1 < nm ? mat[i] + 1 : 0] = true;
    int prog = 0;
    for (int k = 0; k < nm; k++) {
        entry[k] = -1;
        float* c = constant + 3 * k;
        c[0] = so->color[0], c[1] = so->color[1], c[2] = so->color[2];
        comp[k].surface_entry = -1;
        if (!used[k] || k == 0) continue;
        const Material* mt = &s->materials[k - 1];
        if (!svm_compile_base_color(mt->tree, &comp[k], shade_image_id, images, c)) {
            material_viewport_color(mt, c); // no shader with a color: the viewport's
            continue;
        }
        prog += svm_compiled_size(&comp[k]);
    }
    // Kernel data: [ fixed | the surface object | images | programs ]
    uint32_t obj_off = KFLOATS_FIXED, img_off = obj_off + KOBJ_SIZE;
    int tile_recs = 0;
    size_t ntex = 0;
    for (int i = 0; i < images->n; i++) {
        const TlImage* im = images->img[i];
        if (im->tile_count == 0) ntex += image_kernel_words(im);
        for (int k = 0; k < im->tile_count; k++)
            if (im->tile[k] && im->tile[k]->texels) {
                ntex += image_kernel_words(im->tile[k]);
                tile_recs++;
            }
    }
    uint32_t prog_off = img_off + (uint32_t)(images->n + tile_recs) * KIMG_SIZE;
    f = calloc((size_t)prog_off + (size_t)prog + 1, sizeof(float));
    tex = malloc(sizeof(uint32_t) * (ntex ? ntex : 1));
    if (!f || !tex) {
        ok = false;
        goto done;
    }
    memcpy(f, render_tables(), sizeof(float) * LUT_SIZE);
    float* kd = f + KD_OFFSET;
    put_int(kd, KD_NUM_OBJECTS, 1);
    put_int(kd, KD_OBJ_OFFSET, (int)obj_off);
    put_int(kd, KD_NUM_IMAGES, images->n);
    put_int(kd, KD_IMAGE_OFFSET, (int)img_off);
    put_int(kd, KD_INFO_OFFSET, 0);
    // The object: transforms, color, random (render.c's) and texture space
    {
        mat4 model = object_matrix(so), inv;
        if (!mat4_inverse(model, &inv)) inv = mat4_identity();
        float* g = f + obj_off;
        put_rows(g + KOBJ_TFM, model);
        put_rows(g + KOBJ_ITFM, inv);
        g[KOBJ_COLOR] = so->color[0], g[KOBJ_COLOR + 1] = so->color[1], g[KOBJ_COLOR + 2] = so->color[2];
        g[KOBJ_RANDOM] = (float)(hash_u32((kuint)object * 2654435761u + 17u) >> 8) * (1.0f / 16777216.0f);
        vec3 ext = v3_sub(m->bmax, m->bmin);
        float sc[3] = { ext.x > 1e-8f ? 1.0f / ext.x : 1.0f, ext.y > 1e-8f ? 1.0f / ext.y : 1.0f, ext.z > 1e-8f ? 1.0f / ext.z : 1.0f };
        float bm[3] = { m->bmin.x, m->bmin.y, m->bmin.z };
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) g[KOBJ_GENERATED + r * 4 + c] = inv.m[c * 4 + r] * sc[r];
            g[KOBJ_GENERATED + r * 4 + 3] = (inv.m[12 + r] - bm[r]) * sc[r];
        }
    }
    // Images (render.c's records)
    {
        size_t tex_at = 0;
        uint32_t tile_at = img_off + (uint32_t)images->n * KIMG_SIZE;
        for (int i = 0; i < images->n; i++) {
            const TlImage* im = images->img[i];
            float* rec = f + img_off + i * KIMG_SIZE;
            if (im->tile_count > 0) {
                int cnt = 0;
                put_int(rec, KIMG_OFFSET, (int)tile_at);
                for (int k = 0; k < im->tile_count; k++) {
                    const TlImage* t = im->tile[k];
                    if (!t || !t->texels) continue;
                    float* tr = f + tile_at;
                    put_int(tr, KIMG_OFFSET, (int)tex_at);
                    put_int(tr, KIMG_WIDTH, t->width);
                    put_int(tr, KIMG_HEIGHT, t->height);
                    put_int(tr, KIMG_TILES, im->tile_number[k]);
                    int fmt;
                    const uint32_t* src = image_kernel_texels(t, (ImageTexels)images->kind[i], &fmt);
                    put_int(tr, KIMG_FORMAT, fmt);
                    memcpy(tex + tex_at, src, sizeof(uint32_t) * image_kernel_words(t));
                    tex_at += image_kernel_words(t);
                    tile_at += KIMG_SIZE;
                    cnt++;
                }
                put_int(rec, KIMG_TILES, cnt);
                continue;
            }
            put_int(rec, KIMG_OFFSET, (int)tex_at);
            put_int(rec, KIMG_WIDTH, im->width);
            put_int(rec, KIMG_HEIGHT, im->height);
            int fmt;
            const uint32_t* src = image_kernel_texels(im, (ImageTexels)images->kind[i], &fmt);
            put_int(rec, KIMG_FORMAT, fmt);
            memcpy(tex + tex_at, src, sizeof(uint32_t) * image_kernel_words(im));
            tex_at += image_kernel_words(im);
        }
    }
    // Programs
    {
        uint32_t at = prog_off;
        float kmat[KMAT_SIZE];
        for (int k = 0; k < nm; k++) {
            if (svm_compiled_size(&comp[k]) == 0) continue;
            svm_compiled_emit(&comp[k], f, (int)at, kmat);
            entry[k] = get_int(kmat, KMAT_SVM_SURFACE);
            at += (uint32_t)svm_compiled_size(&comp[k]);
        }
    }
    ColorJob j;
    memset(&j, 0, sizeof j);
    j.kg.f = f;
    j.kg.tex = tex;
    j.m = m;
    j.model = object_matrix(so);
    mat4 inv;
    if (!mat4_inverse(j.model, &inv)) inv = mat4_identity();
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) j.normal_m.m[c * 4 + r] = inv.m[r * 4 + c];
    j.n = n;
    j.tri = tri;
    j.bary = bary;
    j.mat = mat;
    j.entry = entry;
    j.constant = constant;
    j.rgb = rgb;
    tl_parallel_for((int)((n + COLOR_CHUNK - 1) / COLOR_CHUNK), eval_colors, &j);
done:
    for (int k = 0; comp && k < nm; k++) svm_compiled_free(&comp[k]);
    free(comp);
    free(entry);
    free(constant);
    free(used);
    free(images);
    free(f);
    free(tex);
    return ok;
}

void hair_shade_clear(HairShade* sh) {
    if (!sh) return;
    free(sh->mat);
    free(sh->color);
    memset(sh, 0, sizeof *sh);
}

void hair_shade_free(HairShade* sh) {
    hair_shade_clear(sh);
    free(sh);
}

bool hair_shade_build(const Scene* s, const Hair* h, const HairRoots* roots, bool colors, HairShade* out) {
    memset(out, 0, sizeof *out);
    int si = hair_surface_object(s, h);
    if (si < 0) return false;
    const Object* so = &s->objects[si];
    const Mesh* m = &s->meshes[so->mesh];
    uint32_t n = roots->count;
    out->mat = malloc(sizeof(int) * (n ? n : 1));
    out->color = colors ? malloc(sizeof(float) * 3 * (n ? n : 1)) : NULL;
    if (!out->mat || (colors && !out->color)) {
        hair_shade_clear(out);
        return false;
    }
    out->count = n;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t t = roots->tri[i];
        uint32_t fi = t < m->tri_count && m->tri_face ? m->tri_face[t] : 0;
        int slot = m->face_mat && fi < m->face_count ? m->face_mat[fi] : 0;
        int mi = so->slot_count > 0 ? object_material(so, slot) : -1;
        out->mat[i] = mi >= 0 && mi < s->material_count ? mi : -1;
    }
    if (colors && !hair_surface_colors(s, si, n, roots->tri, (const float (*)[2])roots->bary, out->mat, out->color)) {
        hair_shade_clear(out);
        return false;
    }
    return true;
}

static uint64_t fnv(uint64_t k, const void* p, size_t n) {
    const unsigned char* c = p;
    for (size_t i = 0; i < n; i++) k = (k ^ c[i]) * 1099511628211ull;
    return k;
}

// What the viewport colors depend on: the children, the mode, the surface's slots and the used part of its materials
static uint64_t tree_key(uint64_t k, const NodeTree* t) {
    if (!t) return k;
    k = fnv(k, t->nodes, sizeof(Node) * (size_t)t->node_count);
    k = fnv(k, t->links, sizeof(NodeLink) * (size_t)t->link_count);
    uint64_t groups = shgroup_tree_key(t); // the node groups it uses
    return groups ? fnv(k, &groups, sizeof groups) : k;
}

static uint64_t viewport_key(const Scene* s, const Hair* h, int si, int own_mat) {
    uint64_t k = 1469598103934665603ull;
    k = fnv(k, &own_mat, sizeof own_mat);
    if (own_mat >= 0) k = tree_key(k, s->materials[own_mat].tree);
    const HairChildren* ch = h->rt ? hair_runtime_children(h->rt) : NULL;
    if (ch) k = fnv(k, &ch->key, sizeof ch->key);
    k = fnv(k, &h->mat_mode, sizeof h->mat_mode);
    k = fnv(k, &h->guides.count, sizeof h->guides.count);
    k = fnv(k, &h->children, sizeof h->children);
    const Object* so = &s->objects[si];
    k = fnv(k, so->color, sizeof so->color);
    k = fnv(k, &so->slot_count, sizeof so->slot_count);
    for (int i = 0; i < so->slot_count; i++) {
        int mi = object_material(so, i);
        k = fnv(k, &mi, sizeof mi);
        if (mi < 0 || mi >= s->material_count) continue;
        k = tree_key(k, s->materials[mi].tree);
    }
    k = fnv(k, &s->meshes[so->mesh].revision, sizeof(uint32_t));
    return k;
}

const HairShade* hair_shade_viewport(const Scene* s, Hair* h, int own_mat) {
    bool own = h->mat_mode == HAIR_MAT_OWN;
    if (!own || own_mat < 0 || own_mat >= s->material_count) own_mat = -1;
    if ((own && own_mat < 0) || h->kind != HAIR_STRANDS || !h->rt) return NULL;
    int si = hair_surface_object(s, h);
    if (si < 0) return NULL;
    HairShade** slot = hair_runtime_shade(h->rt);
    uint64_t key = viewport_key(s, h, si, own_mat);
    if (*slot && (*slot)->key == key) return *slot;
    HairRoots roots;
    if (!hair_strand_roots(h, hair_psys_active(h), &roots)) return NULL; // a particle system: the viewport's strands
    HairShade* sh = *slot ? *slot : calloc(1, sizeof *sh);
    if (!sh) {
        hair_roots_free(&roots);
        return NULL;
    }
    hair_shade_clear(sh);
    *slot = sh;
    bool surface = h->mat_mode == HAIR_MAT_SURFACE;
    bool ok = hair_shade_build(s, h, &roots, !surface && !own, sh);
    if (ok && own) { // the hair's own material at every root (on the surface, by its UV)
        for (uint32_t i = 0; i < sh->count; i++) sh->mat[i] = own_mat;
        sh->color = malloc(sizeof(float) * 3 * (sh->count ? sh->count : 1));
        ok = sh->color && hair_surface_colors(s, si, sh->count, roots.tri, (const float (*)[2])roots.bary, sh->mat, sh->color);
    }
    hair_roots_free(&roots);
    if (ok && surface) {
        sh->color = malloc(sizeof(float) * 3 * (sh->count ? sh->count : 1));
        ok = sh->color != NULL;
    }
    if (!ok) return NULL;
    if (surface) // the face material's viewport color
        for (uint32_t i = 0; i < sh->count; i++) {
            int mi = sh->mat[i];
            if (mi >= 0) material_viewport_color(&s->materials[mi], sh->color + 3 * (size_t)i);
            else memcpy(sh->color + 3 * (size_t)i, s->objects[si].color, sizeof(float) * 3);
        }
    sh->key = key;
    return sh;
}

// --- Tests -------------------------------------------------------------------------------------------------------------

bool hair_bsdf_albedo(const HairBsdfTest* t, vec3 wo, int n, float eval_rgb[3], float sample_rgb[3], int* nonfinite) {
    float* f = calloc(KFLOATS_FIXED, sizeof(float));
    if (!f) return false;
    memcpy(f, render_tables(), sizeof(float) * LUT_SIZE);
    KernelGlobals kg = { f, NULL };
    ShadingData sd;
    memset(&sd, 0, sizeof sd);
    sd.wo = v3_norm(wo);
    sd.Po = sd.P;
    sd.dPdu = v3(1, 0, 0);
    vec3 side = v3_cross(sd.dPdu, sd.wo); // the ribbon faces the viewer around the fiber
    vec3 nrm = v3_cross(side, sd.dPdu);
    sd.N = sd.Ng = v3_dot(nrm, nrm) > 1e-12f ? v3_norm(nrm) : v3(0, 0, 1);
    sd.kind = KPRIM_HAIR;
    sd.info = -1;
    sd.uv = make_float2(0.5f * (1.0f - t->h), 0.5f);
    sd.path_flag = PATH_CAMERA;
    sd.footprint = 1e-4f;
    vec3 col = v3(t->color[0], t->color[1], t->color[2]);
    Lobe l;
    if (t->model == 0 || t->model == 1) {
        vec3 sigma = hair_sigma_from_reflectance(col, t->model == 1 ? t->roughness : t->radial);
        l = t->model == 0 ? hair_lobe_chiang(v3_one(), sigma, t->roughness, t->radial, t->coat, t->offset, t->ior, sd)
                          : hair_lobe_huang(v3_one(), sigma, t->roughness, t->offset, t->ior, t->aspect,
                                            t->lobes[0] + t->lobes[1] + t->lobes[2] > 0.0f ? v3(t->lobes[0], t->lobes[1], t->lobes[2]) : v3_one(), 1.0f,
                                            sd.N, sd);
        if (l.type != LOBE_HAIR_CHIANG && l.type != LOBE_HAIR_HUANG) {
            free(f);
            return false;
        }
    } else if (t->model == 2 || t->model == 3) {
        l = hair_lobe_kk(t->model == 3, col, t->offset, t->roughness, t->radial, v3_zero(), sd.N, sd);
    } else {
        l = lobe_new(LOBE_HAIR_TOON, v3_one(), sd.N);
        l.T = v3(1, 0, 0);
        l.f0 = col;
        l.f90 = v3_one();
        l.tint_t = v3(0.5f, 0.5f, 0.5f);
        l.alpha_x = -0.1f, l.alpha_y = 0.2f, l.eta = 0.1f, l.energy_scale = 0.2f, l.g = 0.1f;
        l.fresnel = 2;
    }
    double se[3] = { 0, 0, 0 }, ss[3] = { 0, 0, 0 };
    int bad = 0;
    for (int i = 0; i < n; i++) {
        float2 u = make_float2((i + 0.5f) / n, u32_to_unit(hash_u32((kuint)i * 0x9e3779b9u + 7u)));
        float ux = u32_to_unit(hash_u32((kuint)i * 0x85ebca6bu + 11u));
        vec3 wi = sample_uniform_sphere(u);
        BsdfEval e = hair_lobe_eval(&kg, l, sd, wi);
        vec3 v = v3_mul(l.weight, e.f);
        if (!v3_is_finite(v) || !(e.pdf >= 0.0f) || e.pdf != e.pdf) bad++;
        else se[0] += v.x * 4.0 * TL_PI, se[1] += v.y * 4.0 * TL_PI, se[2] += v.z * 4.0 * TL_PI;
        HairSample hs = hair_lobe_sample(&kg, l, sd, make_float2(ux, u.y), u.x);
        if (hs.ok) {
            vec3 w = l.type == LOBE_HAIR_HUANG ? hs.weight : v3_scale(hair_lobe_eval(&kg, l, sd, hs.wi).f, hs.pdf > 0.0f ? 1.0f / hs.pdf : 0.0f);
            w = v3_mul(l.weight, w);
            if (!v3_is_finite(w)) bad++;
            else ss[0] += w.x, ss[1] += w.y, ss[2] += w.z;
        }
    }
    for (int c = 0; c < 3; c++) {
        eval_rgb[c] = (float)(se[c] / n);
        sample_rgb[c] = (float)(ss[c] / n);
    }
    if (nonfinite) *nonfinite = bad;
    free(f);
    return true;
}

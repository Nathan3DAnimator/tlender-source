// Real-time engine: the CPU side of a scene (rt_internal.h). The renderer's scene (render_scene_build: the path
// tracer's triangles, materials, lights and images), cut into clusters for the GPU culling, and each material's
// averages: the shared kernel run on the CPU at a few points of its triangles (its node program included), which the
// secondary surfaces and the shadows use instead of running the program again (a small "surface cache").
#include "rt_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "modifier.h"
#include "platform.h"
#include "render_light.h"
#include "hair.h"
#include "hair_render.h"
#include "volume_object.h"

#include "kernel/kernel_types.h"

struct KernelGlobals {
    const float* f;
    const float* verts;
    const float* attr;
    const uint32_t* tex;
};
static inline float kfetch(const KernelGlobals* kg, int i) { return kg->f[i]; }
static inline kuint ktex_fetch(const KernelGlobals* kg, int i) { return kg->tex ? kg->tex[i] : 0u; }
static inline KTriangle fetch_triangle(const KernelGlobals* kg, int prim) {
    const float* p = kg->verts + (size_t)prim * 9;
    const float* a = kg->attr + (size_t)prim * RENDER_TRI_ATTR;
    KTriangle t;
    t.p0 = v3(p[0], p[1], p[2]);
    t.p1 = v3(p[3], p[4], p[5]);
    t.p2 = v3(p[6], p[7], p[8]);
    t.n0 = v3(a[0], a[1], a[2]);
    t.n1 = v3(a[3], a[4], a[5]);
    t.n2 = v3(a[6], a[7], a[8]);
    t.uv0 = make_float2(a[9], a[10]);
    t.uv1 = make_float2(a[11], a[12]);
    t.uv2 = make_float2(a[13], a[14]);
    t.mat = kfloat_as_int(a[15]);
    t.object = kfloat_as_int(a[16]);
    t.light = kfloat_as_int(a[17]);
    t.info = kfloat_as_int(a[18]);
    t.kind = kfloat_as_int(a[19]);
    return t;
}
// No rays here: the averages are local
static inline Hit scene_intersect(const KernelGlobals* kg, vec3 o, vec3 d, float tmax) {
    (void)kg, (void)o, (void)d, (void)tmax;
    Hit h;
    memset(&h, 0, sizeof h);
    return h;
}
static inline bool scene_occluded(const KernelGlobals* kg, vec3 o, vec3 d, float tmax) {
    (void)kg, (void)o, (void)d, (void)tmax;
    return false;
}
static inline kuint kcache_load(const KernelGlobals* kg, int i) { (void)kg, (void)i; return 0u; }
static inline kuint kcache_wload(const KernelGlobals* kg, int i) { (void)kg, (void)i; return 0u; }
static inline kuint kcache_cas(const KernelGlobals* kg, int i, kuint e, kuint d) { (void)kg, (void)i, (void)e, (void)d; return 0u; }
static inline kuint kcache_add(const KernelGlobals* kg, int i, kuint v) { (void)kg, (void)i, (void)v; return 0u; }
// Motion blur is off here (the triangles are where the frame has them): every path at the shutter's middle.
static inline float ktime(const KernelGlobals* kg) { (void)kg; return 0.5f; }
static inline void kset_time(const KernelGlobals* kg, float t) { (void)kg, (void)t; }

#include "kernel/kernel_integrator.h"

static int kd_get(const float* kf, int field) {
    int v;
    memcpy(&v, &kf[KD_OFFSET + field], sizeof v);
    return v;
}
static void kd_set(float* kf, int field, int v) { memcpy(&kf[KD_OFFSET + field], &v, sizeof v); }
static int tri_int(const float* attr, uint32_t t, int k) { return kfloat_as_int(attr[(size_t)t * RENDER_TRI_ATTR + k]); }

// The clusters of triangles [first, first + count) (one object's), RT_CLUSTER_TRIS at most each, appended at cl + *n.
uint32_t rt_make_clusters(const float* verts, uint32_t first, uint32_t count, uint32_t* cl, uint32_t* n, uint32_t cap) {
    uint32_t made = 0;
    for (uint32_t t = first; t < first + count && *n < cap;) {
        uint32_t f = t, k = 0;
        vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
        for (; t < first + count && k < RT_CLUSTER_TRIS; t++, k++) {
            const float* p = verts + (size_t)t * 9;
            for (int c = 0; c < 3; c++) {
                lo = v3(fminf(lo.x, p[c * 3]), fminf(lo.y, p[c * 3 + 1]), fminf(lo.z, p[c * 3 + 2]));
                hi = v3(fmaxf(hi.x, p[c * 3]), fmaxf(hi.y, p[c * 3 + 1]), fmaxf(hi.z, p[c * 3 + 2]));
            }
        }
        float box[6] = { lo.x, lo.y, lo.z, hi.x, hi.y, hi.z };
        memcpy(&cl[*n * 8], box, sizeof box);
        cl[*n * 8 + 6] = f;
        cl[*n * 8 + 7] = k;
        (*n)++;
        made++;
    }
    return made;
}

static int cmp_u64(const void* a, const void* b) {
    uint64_t x = *(const uint64_t*)a, y = *(const uint64_t*)b;
    return x < y ? -1 : x > y;
}

// The clusters in triangle order, in the last float of each LOD record: an object with levels brings its coarse
// clusters (triangles at the end of the scene) next to its leaves, so the cluster array is not sorted by first triangle.
// The shaders find a triangle's cluster by a binary search over this order (rt_shade.comp lod_lift, rt_debug.comp).
// The clusters added later (rt_dynamic.c) come after all of these with their own triangles at the end: identity.
static void cluster_order(RtCpuScene* c) {
    uint64_t* key = malloc(sizeof(uint64_t) * (c->nclusters ? c->nclusters : 1)); // first triangle, cluster
    for (uint32_t k = 0; k < c->cluster_cap; k++) {
        uint32_t v = k;
        memcpy(&c->lodinfo[(size_t)k * RT_LOD_INFO + RT_LOD_ORDER], &v, sizeof v);
    }
    if (!key) return;
    for (uint32_t k = 0; k < c->nclusters; k++) key[k] = (uint64_t)c->clusters[(size_t)k * 8 + 6] << 32 | k;
    qsort(key, c->nclusters, sizeof *key, cmp_u64);
    for (uint32_t k = 0; k < c->nclusters; k++) {
        uint32_t v = (uint32_t)key[k];
        memcpy(&c->lodinfo[(size_t)k * RT_LOD_INFO + RT_LOD_ORDER], &v, sizeof v);
    }
    free(key);
}

// Clusters of consecutive triangles of one object (render_scene_build writes an object's faces in a row, so a cluster is
// a patch of a mesh); every object of the engine (RTO_MESH) gets its own range of them. The objects with a LOD hierarchy
// (rt_lod.c) bring theirs (the leaves, compact, then the coarse levels): one range too.
static bool build_clusters(RtCpuScene* c) {
    uint32_t end = c->nlod ? c->lod_first : c->ntris, extra = 0;
    for (int k = 0; k < c->obj_cap; k++) extra += c->obj[k].lod_ncl;
    uint32_t cap = c->tri_cap / 16u + end / RT_CLUSTER_TRIS + extra + 256u, n = 0;
    uint32_t* cl = malloc(sizeof(uint32_t) * 8 * cap);
    c->lodinfo = malloc(sizeof(float) * RT_LOD_INFO * cap);
    if (!cl || !c->lodinfo) {
        free(cl);
        return false;
    }
    for (uint32_t k = 0; k < cap; k++) rt_lod_default_info(c->lodinfo + (size_t)k * RT_LOD_INFO);
    uint32_t t = 0;
    while (t < end) {
        int obj = tri_int(c->attr, t, 16);
        uint32_t first = t;
        while (t < end && tri_int(c->attr, t, 16) == obj) t++;
        uint32_t made_at = n;
        RtObj* ob = obj >= 0 && obj < c->nobj ? &c->obj[obj] : NULL;
        bool own = ob && (ob->kind == RTO_MESH || ob->kind == RTO_HAIR) && ob->first == first && ob->count == t - first;
        if (own && ob->lod_cl && n + ob->lod_ncl <= cap) {
            memcpy(cl + (size_t)n * 8, ob->lod_cl, sizeof(uint32_t) * 8 * ob->lod_ncl);
            memcpy(c->lodinfo + (size_t)n * RT_LOD_INFO, ob->lod_info, sizeof(float) * RT_LOD_INFO * ob->lod_ncl);
            n += ob->lod_ncl;
        } else {
            rt_make_clusters(c->verts, first, t - first, cl, &n, cap);
        }
        if (ob) {
            free(ob->lod_cl);
            free(ob->lod_info);
            ob->lod_cl = NULL;
            ob->lod_info = NULL;
        }
        if (own) {
            ob->cl_first = made_at;
            ob->cl_count = n - made_at;
        }
    }
    c->clusters = cl;
    c->nclusters = n;
    c->cluster_cap = cap;
    cluster_order(c);
    return true;
}

#define RT_MAT_SAMPLES 24

typedef struct MatJob {
    const RtCpuScene* c;
    KernelGlobals kg;
    const uint32_t* first; // per material: start of its triangles in `tris`
    const uint32_t* tris;
} MatJob;

// The averages of one material over up to RT_MAT_SAMPLES triangles, spread over all of its triangles.
static void mat_average(void* arg, int m) {
    MatJob* j = arg;
    float* out = j->c->rtmat + (size_t)m * RTMAT_SIZE;
    uint32_t a = j->first[m], b = j->first[m + 1], n = b - a;
    // defaults: the material's constants (no triangle uses it)
    vec3 alb = v3(0.5f, 0.5f, 0.5f), em = v3_zero(), tr = v3_zero();
    if (n > 0) {
        alb = em = tr = v3_zero();
        int count = n < RT_MAT_SAMPLES ? (int)n : RT_MAT_SAMPLES;
        for (int k = 0; k < count; k++) {
            uint32_t tri = j->tris[a + (uint32_t)((uint64_t)k * n / (uint32_t)count)];
            KTriangle t = fetch_triangle(&j->kg, (int)tri);
            vec3 nrm = v3_norm(v3_cross(v3_sub(t.p1, t.p0), v3_sub(t.p2, t.p0)));
            vec3 ctr = v3_scale(v3_add(v3_add(t.p0, t.p1), t.p2), 1.0f / 3.0f);
            Hit h = { true, 1.0f, (int)tri, 1.0f / 3.0f, 1.0f / 3.0f };
            vec3 o = v3_add(ctr, nrm);
            ShadingData sd = shading_setup(&j->kg, h, o, v3_neg(nrm));
            sd.footprint = 0.01f;
            sd.path_flag = PATH_DIFFUSE;
            Closure cl = shader_eval_surface(&j->kg, sd, true);
            alb = v3_add(alb, v3_saturate(cl.albedo));
            em = v3_add(em, v3(fmaxf(cl.emission.x, 0.0f), fmaxf(cl.emission.y, 0.0f), fmaxf(cl.emission.z, 0.0f)));
            tr = v3_add(tr, v3_saturate(cl.transparent));
        }
        float inv = 1.0f / (float)count;
        alb = v3_scale(alb, inv);
        em = v3_scale(em, inv);
        tr = v3_scale(tr, inv);
    }
    out[0] = alb.x, out[1] = alb.y, out[2] = alb.z;
    out[3] = em.x, out[4] = em.y, out[5] = em.z;
    out[6] = tr.x, out[7] = tr.y, out[8] = tr.z;
    out[9] = out[10] = out[11] = 0.0f;
}

static bool build_materials(RtCpuScene* c) {
    const RenderScene* rs = &c->rs;
    int nm = c->nmat;
    c->rtmat = calloc((size_t)(c->mat_cap > nm ? c->mat_cap : nm) * RTMAT_SIZE, sizeof(float));
    uint32_t* first = calloc((size_t)nm + 1, sizeof(uint32_t));
    uint32_t* tris = malloc(sizeof(uint32_t) * (rs->ntris ? rs->ntris : 1));
    uint32_t* fill = calloc((size_t)nm, sizeof(uint32_t));
    bool ok = c->rtmat && first && tris && fill;
    for (uint32_t t = 0; ok && t < rs->ntris; t++) {
        int m = kfloat_as_int(rs->tri_attr[(size_t)t * RENDER_TRI_ATTR + 15]);
        if (m >= 0 && m < nm) first[m + 1]++;
    }
    for (int m = 0; ok && m < nm; m++) first[m + 1] += first[m];
    for (uint32_t t = 0; ok && t < rs->ntris; t++) {
        int m = kfloat_as_int(rs->tri_attr[(size_t)t * RENDER_TRI_ATTR + 15]);
        if (m >= 0 && m < nm) tris[first[m] + fill[m]++] = t;
    }
    if (ok) {
        MatJob j = { c, { rs->kfloats, rs->verts, rs->tri_attr, rs->tex }, first, tris };
        tl_parallel_for(nm, mat_average, &j);
    }
    free(first);
    free(tris);
    free(fill);
    return ok;
}

// The kernel data with room to grow: the materials, the objects and the lights copied to the end with free slots (the
// lamps first, then the emissive triangles and the World, whose indices move by the free lamp slots).
static bool grow_kfloats(RtCpuScene* c) {
    const float* kf0 = c->rs.kfloats;
    int nlights0 = kd_get(kf0, KD_NUM_LIGHTS), spare = c->lamp_cap - c->nlamps;
    size_t base = c->rs.nkfloats;
    c->mat_off = (int)base;
    c->obj_off = c->mat_off + c->mat_cap * KMAT_SIZE;
    c->light_off = c->obj_off + c->obj_cap * KOBJ_SIZE;
    c->cdf_off = c->light_off + c->nlights * KL_SIZE;
    c->nkf = (size_t)c->cdf_off + (size_t)c->nlights + 1;
    c->kf = calloc(c->nkf, sizeof(float));
    c->lw = calloc((size_t)c->nlights + 1, sizeof(float));
    c->lt_obj = malloc(sizeof(int) * ((size_t)c->nlights + 1));
    if (!c->kf || !c->lw || !c->lt_obj) return false;
    memcpy(c->kf, kf0, sizeof(float) * base);
    memcpy(c->kf + c->mat_off, kf0 + kd_get(kf0, KD_MAT_OFFSET), sizeof(float) * KMAT_SIZE * (size_t)c->nmat);
    memcpy(c->kf + c->obj_off, kf0 + kd_get(kf0, KD_OBJ_OFFSET), sizeof(float) * KOBJ_SIZE * (size_t)c->nobj);
    int lo0 = kd_get(kf0, KD_LIGHT_OFFSET), co0 = kd_get(kf0, KD_CDF_OFFSET);
    for (int k = 0; k < nlights0; k++) {
        int at = k < c->nlamps ? k : k + spare;
        memcpy(c->kf + c->light_off + (size_t)at * KL_SIZE, kf0 + lo0 + (size_t)k * KL_SIZE, sizeof(float) * KL_SIZE);
        c->lw[at] = kf0[co0 + k + 1] - kf0[co0 + k]; // its share; the raw weights below
    }
    for (int k = 0; k < c->nlights; k++) c->lt_obj[k] = -1;
    for (int k = c->nlamps; k < c->lamp_cap; k++) { // free lamp slots: dark points, never picked
        float* l = c->kf + c->light_off + (size_t)k * KL_SIZE;
        int t = KLIGHT_POINT, none = -1;
        memcpy(&l[KL_TYPE], &t, sizeof t);
        memcpy(&l[KL_IES], &none, sizeof none);
        memcpy(&l[KL_GOBO], &none, sizeof none);
        memcpy(&l[KL_GROUP], &none, sizeof none);
        memcpy(&l[KL_LINK], &none, sizeof none);
        memcpy(&l[KL_SHADOW_LINK], &none, sizeof none);
    }
    float* kd = c->kf + KD_OFFSET;
    (void)kd;
    kd_set(c->kf, KD_MAT_OFFSET, c->mat_off);
    kd_set(c->kf, KD_NUM_MATERIALS, c->mat_cap);
    kd_set(c->kf, KD_OBJ_OFFSET, c->obj_off);
    kd_set(c->kf, KD_NUM_OBJECTS, c->obj_cap);
    kd_set(c->kf, KD_LIGHT_OFFSET, c->light_off);
    kd_set(c->kf, KD_CDF_OFFSET, c->cdf_off);
    kd_set(c->kf, KD_NUM_LIGHTS, c->nlights);
    kd_set(c->kf, KD_NUM_LAMPS, c->lamp_cap);
    int wl = kd_get(kf0, KD_WORLD_LIGHT);
    kd_set(c->kf, KD_WORLD_LIGHT, wl >= 0 ? wl + spare : -1);
    kd_set(c->kf, KD_NUM_TRIS, (int)c->tri_cap);
    kd_set(c->kf, KD_MB_FLAGS, 0); // no motion blur: the triangles stay where the frame has them
    return true;
}

// The triangles with free slots before the spheres; the emissive triangles' light indices past the free lamp slots.
static bool grow_triangles(RtCpuScene* c) {
    const RenderScene* rs = &c->rs;
    size_t n = (size_t)c->tri_cap + c->nsph;
    c->verts = calloc(n * 9, sizeof(float));
    c->attr = calloc(n * RENDER_TRI_ATTR, sizeof(float));
    if (!c->verts || !c->attr) return false;
    memcpy(c->verts, rs->verts, sizeof(float) * 9 * c->ntris);
    memcpy(c->attr, rs->tri_attr, sizeof(float) * RENDER_TRI_ATTR * c->ntris);
    if (c->nsph) {
        memcpy(c->verts + (size_t)c->tri_cap * 9, rs->verts + (size_t)c->ntris * 9, sizeof(float) * 9 * c->nsph);
        memcpy(c->attr + (size_t)c->tri_cap * RENDER_TRI_ATTR, rs->tri_attr + (size_t)c->ntris * RENDER_TRI_ATTR,
               sizeof(float) * RENDER_TRI_ATTR * c->nsph);
    }
    for (uint32_t t = c->ntris; t < c->tri_cap; t++) { // free slots: no material, object or light
        int none = -1, zero = 0;
        float* a = c->attr + (size_t)t * RENDER_TRI_ATTR;
        memcpy(&a[15], &zero, sizeof zero);
        memcpy(&a[16], &zero, sizeof zero);
        memcpy(&a[17], &none, sizeof none);
    }
    int spare = c->lamp_cap - c->nlamps;
    for (uint32_t t = 0; t < c->ntris; t++) {
        float* a = c->attr + (size_t)t * RENDER_TRI_ATTR;
        int li = kfloat_as_int(a[17]);
        if (li < 0) continue;
        if (li >= c->nlamps) li += spare;
        memcpy(&a[17], &li, sizeof li);
        if (li < c->nlights) c->lt_obj[li] = kfloat_as_int(a[16]);
    }
    return true;
}

// RTO_HAIR: the corner table of its ribbons (hair_render.c's triangles: per segment (a0, a1, b1) and (a0, b1, b0), with
// corner 2k the left and 2k + 1 the right side of point k of a strand), the strands converted and the width factor that
// covers for the strands the triangle budget left out. Its triangles are the viewport strands under RT_HAIR_TRIS
// (rt_cpu_scene_build converts with that budget): no table when they don't match (the hair then stays as converted).
static void hair_corners(const Scene* s, int i, RtObj* ob) {
    const Hair* h = object_hair_c(s, &s->objects[i]);
    uint32_t n = h ? hair_viewport_strands(h) : 0;
    if (!n || ob->count % (2u * n)) return;
    uint32_t segs = ob->count / (2u * n), np = segs + 1u;
    int want = h->segments_view < 1 ? 1 : (h->segments_view > HAIR_MAX_SEGMENTS ? HAIR_MAX_SEGMENTS : h->segments_view);
    if (!hair_cpu_strands(h) && segs != (uint32_t)want) return;
    ob->corners = malloc(sizeof(uint32_t) * 3 * (size_t)ob->count);
    if (!ob->corners) return;
    for (uint32_t st = 0; st < n; st++)
        for (uint32_t k = 0; k < segs; k++) {
            uint32_t* t = ob->corners + ((size_t)st * segs + k) * 6;
            uint32_t cb = st * 2u * np + 2u * k;
            t[0] = cb, t[1] = cb + 1u, t[2] = cb + 3u;
            t[3] = cb, t[4] = cb + 3u, t[5] = cb + 2u;
        }
    ob->ncorners = n * 2u * np;
    ob->hair_strands = n;
    float w = sqrtf((float)hair_viewport_strands_all(h) / (float)n);
    ob->hair_widen = w < 1.0f ? 1.0f : (w > 4.0f ? 4.0f : w);
}

// The engine's objects: identity by name, kind, triangles and clusters, the corner tables of the ones likely to deform,
// lamp slots in the order converting wrote them.
static bool build_objects(const Scene* s, RtCpuScene* c) {
    c->obj = calloc((size_t)c->obj_cap, sizeof(RtObj));
    int* kinds = malloc(sizeof(int) * (size_t)(s->object_count ? s->object_count : 1));
    if (!c->obj || !kinds) {
        free(kinds);
        return false;
    }
    rt_object_kinds(s, kinds);
    for (int k = 0; k < c->obj_cap; k++) {
        c->obj[k].block = -1;
        c->obj[k].lamp = -1;
        c->obj[k].scene = -1;
    }
    int n = s->object_count < c->nobj ? s->object_count : c->nobj;
    for (int i = 0; i < n; i++) {
        const Object* o = &s->objects[i];
        RtObj* ob = &c->obj[i];
        snprintf(ob->name, sizeof ob->name, "%s", o->name);
        ob->type = o->type;
        ob->kind = kinds[i];
        ob->scene = i;
        ob->present = true;
        rt_rows_of(o, ob->build);
        memcpy(ob->cur, ob->build, sizeof ob->cur);
        ob->look = rt_object_look(s, i);
        ob->look_rest = rt_object_look_rest(s, i);
        ob->dkey = rt_mesh_dkey(s, o);
        if (ob->kind == RTO_LIGHT) ob->lamp_cfg = rt_lamp_config(o);
    }
    // each RTO_MESH object's own triangles: its first run of mesh triangles; the rest is the static level
    uint32_t scap = 64;
    c->sruns = malloc(sizeof(uint32_t) * 2 * scap);
    if (!c->sruns) {
        free(kinds);
        return false;
    }
    for (uint32_t t = 0; t < c->ntris;) {
        int obj = tri_int(c->attr, t, 16), kind = tri_int(c->attr, t, 19);
        uint32_t first = t;
        while (t < c->ntris && tri_int(c->attr, t, 16) == obj && tri_int(c->attr, t, 19) == kind) t++;
        RtObj* ob = obj >= 0 && obj < n ? &c->obj[obj] : NULL;
        if (ob && ob->count == 0 && ((ob->kind == RTO_MESH && kind == KPRIM_MESH) || (ob->kind == RTO_HAIR && kind == KPRIM_HAIR))) {
            ob->first = first;
            ob->count = t - first;
            continue;
        }
        if (c->nsruns > 0 && c->sruns[(c->nsruns - 1) * 2] + c->sruns[(c->nsruns - 1) * 2 + 1] == first) {
            c->sruns[(c->nsruns - 1) * 2 + 1] += t - first;
            continue;
        }
        if ((uint32_t)c->nsruns == scap) {
            scap *= 2;
            uint32_t* g = realloc(c->sruns, sizeof(uint32_t) * 2 * scap);
            if (!g) {
                free(kinds);
                return false;
            }
            c->sruns = g;
        }
        c->sruns[c->nsruns * 2] = first;
        c->sruns[c->nsruns * 2 + 1] = t - first;
        c->nsruns++;
    }
    for (int i = 0; i < n; i++) {
        RtObj* ob = &c->obj[i];
        const Object* o = &s->objects[i];
        ob->hidden = ob->kind == RTO_MESH || ob->kind == RTO_HAIR ? ob->count == 0 : !object_renders(o);
        if (ob->kind == RTO_HAIR && ob->count) hair_corners(s, i, ob);
        if (ob->kind != RTO_MESH || ob->count == 0) continue;
        const Mesh* m = object_eval_mesh(s, o);
        const Mesh* base = o->mesh >= 0 && o->mesh < s->mesh_cap ? &s->meshes[o->mesh] : NULL;
        if (!m) continue;
        ob->topo = rt_mesh_topology(m);
        if (base) ob->base_topo = rt_mesh_topology(base);
        ob->ncorners = m->loop_count;
        // the corners of the meshes likely to deform (armature, shape keys, modifiers, simulations): their triangles
        // are made again from them on the GPU (others get theirs the first time they deform)
        bool likely = (base && (base->deform_on || base->sk)) || mods_count_of(s, i) > 0 || m != base;
        if (likely) {
            ob->corners = malloc(sizeof(uint32_t) * 3 * ob->count);
            if (ob->corners && !rt_tri_corners(s, i, m, ob->count, ob->corners)) {
                free(ob->corners);
                ob->corners = NULL;
            }
        }
    }
    for (uint32_t t = 0; t < c->ntris; t++) { // objects with triangle lights
        int li = tri_int(c->attr, t, 17), obj = tri_int(c->attr, t, 16);
        if (li >= 0 && obj >= 0 && obj < n) c->obj[obj].emissive = true;
    }
    // lamp slots: the lamps in the order converting wrote them
    RenderLights rl;
    if (render_lights_prepare(s, false, &rl, NULL, NULL)) {
        for (int i = 0, li = 0; i < s->object_count; i++) {
            if (!render_light_included(s, &rl, i)) continue;
            if (i < n && c->obj[i].kind == RTO_LIGHT) c->obj[i].lamp = li;
            li++;
        }
        render_lights_free(&rl);
    }
    free(kinds);
    return true;
}

// The raw CDF weights of the lights (rt_lights_cdf): the lamps' as rt_lights_update writes them, the emissive
// triangles' as converting does (render.c), the World's from its share of the converted CDF.
static void light_weights(const Scene* s, RtCpuScene* c) {
    float* kd = c->kf + KD_OFFSET;
    float shares[2] = { 0, 0 }; // converted shares of what is known, and of the World
    double known = 0.0;
    int wl = kd_get(c->kf, KD_WORLD_LIGHT);
    for (int k = c->lamp_cap; k < c->nlights; k++) {
        if (k == wl) {
            shares[1] = c->lw[k];
            continue;
        }
        shares[0] += c->lw[k];
        const float* l = c->kf + c->light_off + (size_t)k * KL_SIZE;
        int t = kfloat_as_int(l[KL_POS]);
        if (t < 0 || (uint32_t)t >= c->ntris) {
            c->lw[k] = 0.0f;
            continue;
        }
        const float* p = c->verts + (size_t)t * 9;
        vec3 e1 = v3(p[3] - p[0], p[4] - p[1], p[5] - p[2]), e2 = v3(p[6] - p[0], p[7] - p[1], p[8] - p[2]);
        float area = 0.5f * v3_len(v3_cross(e1, e2));
        int mat = tri_int(c->attr, (uint32_t)t, 15);
        float est = c->kf[c->mat_off + mat * KMAT_SIZE + KMAT_EMISSION_ESTIMATE];
        c->lw[k] = fmaxf(est, 1e-3f) * area * TL_PI * 2.0f;
        known += c->lw[k];
    }
    float lamp_share = 0.0f;
    for (int k = 0; k < c->nlamps; k++) lamp_share += c->lw[k];
    bool changed = false;
    for (int k = 0; k < c->lamp_cap; k++) c->lw[k] = 0.0f;
    rt_lights_update(s, c, kd, &changed);
    for (int k = 0; k < c->lamp_cap; k++) known += c->lw[k];
    float share = shares[0] + lamp_share;
    if (wl >= 0) c->lw[wl] = share > 0.0f && known > 0.0 ? (float)(shares[1] / share * known) : 1.0f;
    rt_lights_cdf(c, NULL);
}

// The conversion in three parts, in this order (rt_cpu_scene_build runs them one after the other):
//   begin  reads the scene: its triangles, materials and lights (render_scene_build) and the objects. Main thread.
//   middle the levels of detail, the clusters and the material averages, from what begin left: no scene, no shared
//          state, so any thread may run it (most of a heavy scene's time: the prewarm, rt_engine.h).
//   end    the lights' weights, which read the scene again. Main thread.
bool rt_cpu_scene_begin(const Scene* s, const RenderCamera* cam, RtCpuScene* out, char* err, size_t err_cap) {
    memset(out, 0, sizeof *out);
    double t0 = tl_time_seconds();
    Scene* ms = (Scene*)s;
    bool mb = ms->render.motion_blur;
    ms->render.motion_blur = false; // the engine has none: no capture of the motion, no moving triangles moved last
    // the viewport's strands under a triangle budget per hair (hair.h), as the hair's level is made on the GPU after this
    bool hv = hair_render_viewport;
    hair_render_viewport = true;
    hair_viewport_tri_budget = getenv("TLENDER_RT_HAIR_TRIS") ? (uint32_t)atoi(getenv("TLENDER_RT_HAIR_TRIS")) : RT_HAIR_TRIS;
    bool built = render_scene_build_ex(s, cam, 1, &out->rs, err, err_cap);
    ms->render.motion_blur = mb;
    if (!built) {
        hair_render_viewport = hv;
        hair_viewport_tri_budget = 0;
        return false;
    }
    out->build_ms = (tl_time_seconds() - t0) * 1000.0;
    const float* kf0 = out->rs.kfloats;
    out->kd_flags = kd_get(kf0, KD_FLAGS);
    out->node_groups = out->rs.node_groups;
    out->ntris = out->rs.ntris;
    out->nsph = out->rs.nspheres;
    out->tri_cap = out->ntris + (out->ntris / 4 > 65536 ? out->ntris / 4 : 65536);
    out->nobj = kd_get(kf0, KD_NUM_OBJECTS);
    out->obj_cap = out->nobj + (out->nobj / 4 > 64 ? out->nobj / 4 : 64);
    out->nmat = kd_get(kf0, KD_NUM_MATERIALS);
    if (out->nmat < 1) out->nmat = 1;
    out->mat_cap = out->nmat + (out->obj_cap - out->nobj);
    out->nmat_used = out->nmat;
    out->nlamps = kd_get(kf0, KD_NUM_LAMPS);
    out->lamp_cap = out->nlamps + (out->nlamps / 2 > 16 ? out->nlamps / 2 : 16);
    out->lamp_end = out->nlamps;
    out->nlights = kd_get(kf0, KD_NUM_LIGHTS) + out->lamp_cap - out->nlamps;
    int attr_off = kd_get(kf0, KD_ATTR_OFFSET);
    int32_t nattrs = 0; // render_attr.c: the count first, then each attribute's 12 floats per triangle
    if (attr_off > 0) memcpy(&nattrs, kf0 + attr_off, sizeof nattrs);
    out->attrs = nattrs > 0;
    out->vt_on = s->render.rt.vt != 0 && !rt_conv_plain; // a final render: every image whole (RtView.plain)
    out->vt_pool_mb = s->render.rt.vt_pool_mb;
    out->scene_r2 = 1.0f;
    if (out->ntris) {
        vec3 lo = v3(out->rs.verts[0], out->rs.verts[1], out->rs.verts[2]), hi = lo;
        for (size_t k = 0; k < (size_t)out->ntris * 3; k++) {
            vec3 p = v3(out->rs.verts[k * 3], out->rs.verts[k * 3 + 1], out->rs.verts[k * 3 + 2]);
            lo = v3(fminf(lo.x, p.x), fminf(lo.y, p.y), fminf(lo.z, p.z));
            hi = v3(fmaxf(hi.x, p.x), fmaxf(hi.y, p.y), fmaxf(hi.z, p.z));
        }
        out->scene_r2 = fmaxf(0.25f * v3_dot(v3_sub(hi, lo), v3_sub(hi, lo)), 1.0f);
    }
    double t1 = tl_time_seconds();
    bool ok = grow_kfloats(out) && grow_triangles(out) && build_objects(s, out);
    hair_render_viewport = hv;
    hair_viewport_tri_budget = 0;
    out->lod_min_tris = s->render.rt.nanite && !rt_conv_plain && !getenv("TLENDER_RT_NO_LOD") ? RT_LOD_MIN_TRIS : UINT32_MAX;
    out->mat_ms = (tl_time_seconds() - t1) * 1000.0;
    if (!ok) {
        rt_cpu_scene_free(out);
        if (err && err_cap) snprintf(err, err_cap, "%s", N_("Memória insuficiente"));
        return false;
    }
    return true;
}

bool rt_cpu_scene_middle(RtCpuScene* out) {
    double t1 = tl_time_seconds();
    bool ok = rt_lod_build(out, out->lod_min_tris) && build_clusters(out) && build_materials(out);
    out->mat_ms += (tl_time_seconds() - t1) * 1000.0;
    return ok;
}

// S11 (fire_light.h): the lights of the Volume objects that light the scene. Each one's material is evaluated by the
// shared kernel (its volume program with the grids, as the volumes' bake does on the GPU) at the centers of a lattice
// over its box: first a coarse one over the whole box to find where it emits, then a finer one there. The emission
// (radiance per meter) times the cell's volume is radiant intensity; the samples are clustered into the lights.
static int g_fire_last; // the lights the last conversion made (tests, the program's own test)
int rt_fire_lights_last(void) { return g_fire_last; }

// The volume's emission (radiance per meter) and extinction (per meter, the channels' mean) at a world point.
static vec3 fire_emission(const KernelGlobals* kg, int object, int mat, vec3 P, float* sigma) {
    ShadingData sd;
    memset(&sd, 0, sizeof sd);
    sd.P = P;
    sd.Ng = v3(0, 0, 1);
    sd.N = sd.Ng;
    sd.wo = sd.Ng;
    sd.dPdu = v3(1, 0, 0);
    sd.Po = P;
    sd.prim = -1;
    sd.light = -1;
    sd.path_flag = PATH_VOLUME;
    sd.mat = mat;
    sd.object = object;
    sd.generated = object_generated(kg, object, P);
    sd.kind = KPRIM_MESH;
    VolumeCoeffs v = volume_finalize(shader_eval_volume(kg, sd));
    vec3 st = v3_max(v.sigma_t, v.sigma_s);
    *sigma = (st.x + st.y + st.z) * (1.0f / 3.0f);
    return v.emission;
}

// A lattice of the volume's extinction over a box (res cells along each axis), read at a world point (the cell's value;
// outside: -1).
typedef struct FireLattice {
    vec3 lo, hi;
    int res;
    float* sigma;
} FireLattice;

static float fire_sigma(const FireLattice* L, vec3 P) {
    vec3 e = v3_sub(L->hi, L->lo);
    float u = (P.x - L->lo.x) / e.x, v = (P.y - L->lo.y) / e.y, w = (P.z - L->lo.z) / e.z;
    if (u < 0.0f || v < 0.0f || w < 0.0f || u >= 1.0f || v >= 1.0f || w >= 1.0f) return -1.0f;
    int i = (int)(u * (float)L->res), j = (int)(v * (float)L->res), k = (int)(w * (float)L->res);
    return L->sigma[(size_t)i + (size_t)L->res * ((size_t)j + (size_t)L->res * k)];
}

// How much of what a point of the fire emits gets out of the volume toward what stands around it: the mean, over eight
// directions around (every 45 degrees, level) and four going up at 45 degrees, of the transmittance from P to the box's
// faces through the volume's own extinction (the fine lattice where it has it, else the coarse one). The smoke around a
// flame absorbs most of its light, as the path tracer sees. Straight down and straight up are left out: a fire sits on
// the ground (its light downward reaches only the ground under it) and its plume rises over it.
static float fire_escape(const FireLattice* coarse, const FireLattice* fine, vec3 P) {
    static const float H = 0.70710678f;
    static const vec3 dirs[12] = { { 1, 0, 0 },  { -1, 0, 0 }, { 0, 1, 0 },   { 0, -1, 0 },  { 0.70710678f, 0.70710678f, 0 }, { -0.70710678f, 0.70710678f, 0 },
                                   { 0.70710678f, -0.70710678f, 0 }, { -0.70710678f, -0.70710678f, 0 }, { 0.70710678f, 0, 0.70710678f },
                                   { -0.70710678f, 0, 0.70710678f }, { 0, 0.70710678f, 0.70710678f }, { 0, -0.70710678f, 0.70710678f } };
    (void)H;
    vec3 fe = v3_sub(fine->hi, fine->lo), ce = v3_sub(coarse->hi, coarse->lo);
    float ds_f = fminf(fe.x, fminf(fe.y, fe.z)) / (float)fine->res, ds_c = fminf(ce.x, fminf(ce.y, ce.z)) / (float)coarse->res;
    float sum = 0.0f;
    for (int d = 0; d < 12; d++) {
        float tau = 0.0f;
        vec3 p = P;
        for (int it = 0; it < 256 && tau < 8.0f; it++) {
            float sf = fire_sigma(fine, p);
            float ds = sf >= 0.0f ? ds_f : ds_c;
            vec3 q = v3_add(p, v3_scale(dirs[d], 0.5f * ds));
            float sg = fire_sigma(fine, q);
            if (sg < 0.0f) sg = fire_sigma(coarse, q);
            if (sg < 0.0f) break; // out of the volume's box
            tau += sg * ds;
            p = v3_add(p, v3_scale(dirs[d], ds));
        }
        sum += expf(-tau);
    }
    return sum / 12.0f;
}

static void fire_lights_build(const Scene* s, RtCpuScene* c) {
    double t0 = tl_time_seconds();
    c->nfire = 0;
    KernelGlobals kg = { c->kf, c->verts, c->attr, c->rs.tex };
    enum { COARSE = 16, FINE = 20, NC = COARSE * COARSE * COARSE, NF = FINE * FINE * FINE };
    vec3* pos = malloc(sizeof(vec3) * (NC + NF));
    vec3* rgb = malloc(sizeof(vec3) * (NC + NF));
    vec3* em_c = malloc(sizeof(vec3) * NC);
    float* sig_c = malloc(sizeof(float) * NC);
    float* sig_f = malloc(sizeof(float) * NF);
    for (int i = 0; pos && rgb && em_c && sig_c && sig_f && i < s->object_count && c->nfire < FIRE_LIGHT_SCENE_MAX; i++) {
        const Object* o = &s->objects[i];
        if (o->type != OBJ_VOLUME || !object_renders(o)) continue;
        const VolumeData* vd = object_volume_c(s, o);
        if (!vd || !(vd->smoke.fire_light > 0.0f)) continue;
        // its box (world) and its material: the triangles of its box
        vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
        int mat = -1;
        for (uint32_t t = 0; t < c->ntris; t++) {
            if (tri_int(c->attr, t, 16) != i) continue;
            int m = tri_int(c->attr, t, 15);
            if (m < 0 || m >= c->nmat || !(kfloat_as_int(c->kf[c->mat_off + m * KMAT_SIZE + KMAT_FLAGS]) & KMAT_FLAG_VOLUME)) continue;
            mat = m;
            const float* p = c->verts + (size_t)t * 9;
            for (int q = 0; q < 3; q++) {
                vec3 v = v3(p[q * 3], p[q * 3 + 1], p[q * 3 + 2]);
                lo = v3_min(lo, v), hi = v3_max(hi, v);
            }
        }
        vec3 ext = v3_sub(hi, lo);
        if (mat < 0 || !(ext.x > 0.0f && ext.y > 0.0f && ext.z > 0.0f)) continue;
        // the coarse lattice over the whole box: the extinction and the emission of every cell
        FireLattice coarse = { lo, hi, COARSE, sig_c }, fine = { lo, hi, FINE, sig_f };
        vec3 cstep = v3_scale(ext, 1.0f / (float)COARSE);
        float emax = 0.0f;
        for (int z = 0; z < COARSE; z++)
            for (int y = 0; y < COARSE; y++)
                for (int x = 0; x < COARSE; x++) {
                    int ci = x + COARSE * (y + COARSE * z);
                    vec3 P = v3(lo.x + ((float)x + 0.5f) * cstep.x, lo.y + ((float)y + 0.5f) * cstep.y, lo.z + ((float)z + 0.5f) * cstep.z);
                    em_c[ci] = fire_emission(&kg, i, mat, P, &sig_c[ci]);
                    emax = fmaxf(emax, em_c[ci].x + em_c[ci].y + em_c[ci].z);
                }
        if (!(emax > 0.0f)) continue;
        // where most of it is (the flames: cells above 5% of the brightest one, a cell of margin): a finer lattice there
        vec3 hlo = v3(1e30f, 1e30f, 1e30f), hhi = v3(-1e30f, -1e30f, -1e30f);
        for (int z = 0; z < COARSE; z++)
            for (int y = 0; y < COARSE; y++)
                for (int x = 0; x < COARSE; x++) {
                    vec3 e = em_c[x + COARSE * (y + COARSE * z)];
                    if (e.x + e.y + e.z < 0.05f * emax) continue;
                    vec3 a = v3(lo.x + ((float)x - 1.0f) * cstep.x, lo.y + ((float)y - 1.0f) * cstep.y, lo.z + ((float)z - 1.0f) * cstep.z);
                    hlo = v3_min(hlo, a), hhi = v3_max(hhi, v3_add(a, v3_scale(cstep, 3.0f)));
                }
        fine.lo = v3_max(hlo, lo), fine.hi = v3_min(hhi, hi);
        vec3 fstep = v3_scale(v3_sub(fine.hi, fine.lo), 1.0f / (float)FINE);
        float dvf = fstep.x * fstep.y * fstep.z, dvc = cstep.x * cstep.y * cstep.z;
        int n = 0;
        for (int z = 0; z < FINE; z++)
            for (int y = 0; y < FINE; y++)
                for (int x = 0; x < FINE; x++) {
                    vec3 P = v3(fine.lo.x + ((float)x + 0.5f) * fstep.x, fine.lo.y + ((float)y + 0.5f) * fstep.y,
                                fine.lo.z + ((float)z + 0.5f) * fstep.z);
                    vec3 e = fire_emission(&kg, i, mat, P, &sig_f[x + FINE * (y + FINE * z)]);
                    if (!(e.x > 0.0f || e.y > 0.0f || e.z > 0.0f)) continue;
                    pos[n] = P;
                    rgb[n++] = v3_scale(e, dvf * vd->smoke.fire_light);
                }
        // the faint rest (the glow of the hot smoke): the coarse cells outside that box
        for (int z = 0; z < COARSE; z++)
            for (int y = 0; y < COARSE; y++)
                for (int x = 0; x < COARSE; x++) {
                    vec3 e = em_c[x + COARSE * (y + COARSE * z)];
                    if (!(e.x > 0.0f || e.y > 0.0f || e.z > 0.0f)) continue;
                    vec3 P = v3(lo.x + ((float)x + 0.5f) * cstep.x, lo.y + ((float)y + 0.5f) * cstep.y, lo.z + ((float)z + 0.5f) * cstep.z);
                    if (fire_sigma(&fine, P) >= 0.0f) continue; // inside the finer lattice
                    pos[n] = P;
                    rgb[n++] = v3_scale(e, dvc * vd->smoke.fire_light);
                }
        double raw = 0.0, out_sum = 0.0;
        for (int q = 0; q < n; q++) { // what gets out of the smoke
            raw += rgb[q].x;
            rgb[q] = v3_scale(rgb[q], fire_escape(&coarse, &fine, pos[q]));
            out_sum += rgb[q].x;
        }
        if (getenv("TLENDER_FIRE_DEBUG")) {
            vec3 fext = v3_sub(fine.hi, fine.lo);
            printf("  [luzes do fogo: objeto %d, %d amostras com emissão, emissão (vermelho) %.4f, o que sai da fumaça %.4f (%.0f%%), caixa das "
                   "chamas %.2f x %.2f x %.2f m a partir de z = %.2f, volume %.2f x %.2f x %.2f m]\n",
                   i, n, raw, out_sum, raw > 0.0 ? 100.0 * out_sum / raw : 0.0, fext.x, fext.y, fext.z, fine.lo.z, ext.x, ext.y, ext.z);
        }
        if (n > 0) {
            int k = (int)(vd->smoke.fire_light_count + 0.5f);
            k = k < 1 ? 1 : k > FIRE_LIGHT_MAX ? FIRE_LIGHT_MAX : k;
            if (k > FIRE_LIGHT_SCENE_MAX - c->nfire) k = FIRE_LIGHT_SCENE_MAX - c->nfire;
            c->nfire += fire_lights_cluster(pos, rgb, n, k, 0.5f * cbrtf(dvf), i, &c->fire[c->nfire]);
        }
    }
    free(pos), free(rgb), free(em_c), free(sig_c), free(sig_f);
    g_fire_last = c->nfire;
    c->fire_ms = (tl_time_seconds() - t0) * 1000.0;
}

void rt_cpu_scene_end(const Scene* s, RtCpuScene* out) {
    double t1 = tl_time_seconds();
    fire_lights_build(s, out); // before the lamps are written (rt_lights_update gives them their slots)
    light_weights(s, out);
    out->mat_ms += (tl_time_seconds() - t1) * 1000.0;
}

bool rt_cpu_scene_build(const Scene* s, const RenderCamera* cam, RtCpuScene* out, char* err, size_t err_cap) {
    if (!rt_cpu_scene_begin(s, cam, out, err, err_cap)) return false;
    if (!rt_cpu_scene_middle(out)) {
        rt_cpu_scene_free(out);
        if (err && err_cap) snprintf(err, err_cap, "%s", N_("Memória insuficiente"));
        return false;
    }
    rt_cpu_scene_end(s, out);
    return true;
}

void rt_cpu_scene_free(RtCpuScene* c) {
    render_scene_free(&c->rs);
    free(c->kf);
    free(c->verts);
    free(c->attr);
    free(c->clusters);
    free(c->lodinfo);
    free(c->sruns);
    free(c->rtmat);
    free(c->lw);
    free(c->lt_obj);
    for (int k = 0; c->obj && k < c->obj_cap; k++) {
        RtObj* ob = &c->obj[k];
        free(ob->corners);
        free(ob->perm);
        free(ob->lod_src);
        free(ob->lod_cl);
        free(ob->lod_info);
    }
    free(c->obj);
    memset(c, 0, sizeof *c);
}

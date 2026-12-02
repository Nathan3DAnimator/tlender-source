// The Mesh Sequence Cache over USD files (plan item S41): the same modifier as for Alembic (Object.cache_*,
// io_abc_cache.c sends a .usd* path here). The stages stay open between frames (a small table by path); each
// evaluation reads the prim's points at the frame (blended between two samples when the count stays) into the mesh's
// deformed copy, or builds the whole mesh of that sample (faceVertexCounts / faceVertexIndices at or before it, the
// corners reversed for leftHanded) when its topology differs from the stored mesh: liquids, and the point clouds of
// particles (a Points prim: vertices only, with "radius" from its widths).
#include "usd_cache.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "io_usd_internal.h"
#include "mesh_attr.h"
#include "platform.h"

typedef struct UsdCacheFile {
    char path[TL_CACHE_PATH_LEN];
    UsdStage* st;
    char err[256];
    double tried, used;
    uint32_t serial;
} UsdCacheFile;

#define USD_CACHE_FILES 8
static UsdCacheFile g_ufiles[USD_CACHE_FILES];
static uint32_t g_userial;

bool usd_cache_is_usd(const char* path) {
    const char* dot = path ? strrchr(path, '.') : NULL;
    if (!dot) return false;
    char e[8] = "";
    for (int i = 0; i < 6 && dot[1 + i]; i++) e[i] = (char)(dot[1 + i] >= 'A' && dot[1 + i] <= 'Z' ? dot[1 + i] + 32 : dot[1 + i]);
    return strcmp(e, "usd") == 0 || strcmp(e, "usda") == 0 || strcmp(e, "usdc") == 0 || strcmp(e, "usdz") == 0;
}

static bool same_path(const char* a, const char* b) {
    for (; *a && *b; a++, b++) {
        char x = *a == '\\' ? '/' : *a, y = *b == '\\' ? '/' : *b;
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) return false;
    }
    return *a == *b;
}

static void file_close(UsdCacheFile* f) {
    if (f->st) {
        usd_stage_free(f->st);
        free(f->st);
    }
    memset(f, 0, sizeof *f);
}

static void abs_of(const char* p, char* out, size_t cap) {
#ifdef _WIN32
    if (_fullpath(out, p, cap)) return;
#endif
    snprintf(out, cap, "%s", p);
}

void usd_cache_close(const char* path) {
    char want[TL_CACHE_PATH_LEN] = "", have[TL_CACHE_PATH_LEN];
    if (path) abs_of(path, want, sizeof want);
    for (int i = 0; i < USD_CACHE_FILES; i++) {
        UsdCacheFile* f = &g_ufiles[i];
        if (!f->path[0]) continue;
        abs_of(f->path, have, sizeof have);
        if (!path || same_path(have, want)) file_close(f);
    }
}

static UsdCacheFile* cache_file(const char* path) {
    if (!path || !path[0]) return NULL;
    double now = tl_time_seconds();
    UsdCacheFile* slot = NULL;
    for (int i = 0; i < USD_CACHE_FILES && !slot; i++)
        if (g_ufiles[i].path[0] && same_path(g_ufiles[i].path, path)) slot = &g_ufiles[i];
    if (!slot) {
        for (int i = 0; i < USD_CACHE_FILES; i++) {
            UsdCacheFile* f = &g_ufiles[i];
            if (!f->path[0]) {
                slot = f;
                break;
            }
            if (!slot || f->used < slot->used) slot = f;
        }
        file_close(slot);
        snprintf(slot->path, sizeof slot->path, "%s", path);
        slot->tried = -1e9;
    }
    slot->used = now;
    if (!slot->st && now - slot->tried > 1.0) {
        slot->tried = now;
        UsdStage* st = calloc(1, sizeof *st);
        if (st) {
            usd_stage_init(st);
            if (usd_open_stage(st, slot->path)) {
                usd_assign_paths(st);
                slot->st = st;
                slot->serial = ++g_userial;
            } else {
                snprintf(slot->err, sizeof slot->err, "%s", st->err);
                usd_stage_free(st);
                free(st);
            }
        }
    }
    return slot;
}

static UsdPrim* cache_prim(UsdCacheFile* f, const Object* o) {
    if (!f || !f->st) return NULL;
    UsdPrim* p = usd_find_prim(f->st, f->st->root, o->cache_object);
    return p && (strcmp(p->type_name, "Mesh") == 0 || strcmp(p->type_name, "Points") == 0) ? p : NULL;
}

// The stage's time codes per frame of the scene.
static double codes_per_frame(const UsdStage* st, double fps) {
    const UsdLayer* L = st->root_layer;
    double tcps = L->has_tcps && L->tcps > 0 ? L->tcps : L->has_fps && L->fps > 0 ? L->fps : 24.0;
    return tcps / (fps > 0 ? fps : 24.0);
}

// The samples around t: i0 at or before, i1 after, the weight of i1 (-1 indices: the default).
static void bracket(const UsdProp* pr, double t, int* i0, int* i1, double* w) {
    *i0 = *i1 = -1;
    *w = 0;
    if (!pr || !pr->nsamples) return;
    int lo = 0;
    while (lo + 1 < pr->nsamples && pr->times[lo + 1] <= t) lo++;
    if (pr->times[lo] > t) { // before the first
        *i0 = *i1 = 0;
        return;
    }
    *i0 = lo;
    *i1 = lo + 1 < pr->nsamples ? lo + 1 : lo;
    double span = pr->times[*i1] - pr->times[*i0];
    *w = span > 0 ? (t - pr->times[*i0]) / span : 0;
}

static const UsdValue* value_at(const UsdProp* pr, int i) {
    if (!pr) return NULL;
    if (i >= 0 && i < pr->nsamples) return &pr->samples[i];
    return pr->def.type ? &pr->def : NULL;
}

bool usd_cache_status(const Scene* s, const Object* o, char* msg, size_t cap, int* samples, float* start, float* end) {
    if (msg && cap) msg[0] = 0;
    if (samples) *samples = 0;
    UsdCacheFile* f = cache_file(o->cache_path);
    if (!f || !f->st) {
        if (msg && cap) snprintf(msg, cap, "%s", f && f->err[0] ? f->err : TR("Nenhum arquivo."));
        return false;
    }
    UsdPrim* p = cache_prim(f, o);
    if (!p) {
        if (msg && cap) snprintf(msg, cap, "%s", TR("Objeto não encontrado no arquivo (ou não é uma malha)."));
        return false;
    }
    const UsdProp* pp = usd_prop(p, "points");
    double cpf = codes_per_frame(f->st, s->fps);
    if (pp && samples) *samples = pp->nsamples ? pp->nsamples : 1;
    if (pp && pp->nsamples) {
        if (start) *start = (float)(pp->times[0] / cpf);
        if (end) *end = (float)(pp->times[pp->nsamples - 1] / cpf);
    }
    return true;
}

static void list_rec(const UsdPrim* p, void (*fn)(void*, const char*), void* user, int* n) {
    if (p->path && (strcmp(p->type_name, "Mesh") == 0 || strcmp(p->type_name, "Points") == 0)) {
        fn(user, p->path);
        (*n)++;
    }
    for (int i = 0; i < p->nkids; i++) list_rec(p->kids[i], fn, user, n);
}

int usd_cache_list_meshes(const char* path, void (*fn)(void* user, const char* name), void* user) {
    UsdCacheFile* f = cache_file(path);
    if (!f || !f->st) return 0;
    int n = 0;
    list_rec(f->st->root, fn, user, &n);
    return n;
}

static uint64_t fnv(uint64_t h, const void* d, size_t n) {
    const uint8_t* p = d;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

// The mesh of one sample (vertices, faces, the radius of a point cloud) into the deformed copy.
static bool rebuild(Mesh* m, const UsdPrim* p, const UsdValue* pts, const UsdValue* counts, const UsdValue* idx,
                    const UsdValue* widths) {
    if (!m->deformed && !(m->deformed = calloc(1, sizeof *m->deformed))) return false;
    Mesh* d = m->deformed;
    GpuBuffer keep[5] = { d->vbo, d->ibo, d->ebo, d->tex_vbo, d->tex_ibo };
    if (d->used) mesh_free(d);
    mesh_reset(d);
    uint32_t nv = pts ? pts->n : 0;
    float* co = malloc(sizeof(float) * 3 * (nv ? nv : 1));
    if (!co) return false;
    usd_value_floats(pts, co, (int)nv * 3);
    for (uint32_t v = 0; v < nv; v++) mesh_add_vert(d, v3(co[3 * v], co[3 * v + 1], co[3 * v + 2]));
    free(co);
    const UsdProp* orient = usd_prop(p, "orientation");
    const char* ov = orient ? usd_value_str(&orient->def, 0) : NULL;
    bool left = ov && strcmp(ov, "leftHanded") == 0;
    uint32_t nf = counts ? counts->n : 0, nl = idx ? idx->n : 0;
    int* c = malloc(sizeof(int) * (nf ? nf : 1));
    int* ix = malloc(sizeof(int) * (nl ? nl : 1));
    uint32_t* fv = malloc(sizeof(uint32_t) * 256);
    if (c && ix && fv) {
        if (nf) usd_value_ints(counts, c, (int)nf);
        if (nl) usd_value_ints(idx, ix, (int)nl);
        uint32_t at = 0;
        for (uint32_t f = 0; f < nf; f++) {
            int n = c[f];
            if (n < 0 || at + (uint32_t)n > nl) break;
            bool ok = n >= 3 && n <= 256;
            for (int k = 0; ok && k < n; k++) {
                int v = ix[at + (uint32_t)(left ? n - 1 - k : k)];
                if (v < 0 || (uint32_t)v >= nv) ok = false;
                else fv[k] = (uint32_t)v;
            }
            if (ok) mesh_add_face(d, fv, (uint32_t)n);
            at += (uint32_t)n;
        }
    }
    free(c), free(ix), free(fv);
    if (widths && widths->n == nv && nv) { // a point cloud's widths: its radius
        float* r = mesh_attr_ensure(d, "radius", MESH_ATTR_POINT, 1, false);
        if (r) {
            usd_value_floats(widths, r, (int)nv);
            for (uint32_t v = 0; v < nv; v++) r[v] *= 0.5f;
            mesh_attr_changed(d, "radius");
        }
    }
    mesh_rebuild(d);
    d->vbo = keep[0];
    d->ibo = keep[1];
    d->ebo = keep[2];
    d->tex_vbo = keep[3];
    d->tex_ibo = keep[4];
    d->gpu_dirty = true;
    d->uv_revision++;
    m->deform_rev = m->revision ^ 0x80000000u; // scene_deformed_topology copies the stored topology again
    return true;
}

bool usd_cache_evaluate(Scene* s, int index, Mesh* m) {
    Object* o = &s->objects[index];
    UsdCacheFile* f = cache_file(o->cache_path);
    UsdPrim* p = cache_prim(f, o);
    if (!p) return false;
    const UsdProp* pp = usd_prop(p, "points");
    if (!pp) return false;
    double t = s->frame_current * codes_per_frame(f->st, s->fps);
    int i0, i1;
    double w;
    bracket(pp, t, &i0, &i1, &w);
    if (!o->cache_interpolate || i1 == i0) i1 = i0, w = 0;
    const UsdValue* p0 = value_at(pp, i0);
    const UsdValue* p1 = w > 0 ? value_at(pp, i1) : NULL;
    if (!p0) return false;
    if (p1 && p1->n != p0->n) p1 = NULL, w = 0; // the count changes: no blending
    double ts = i0 >= 0 && i0 < pp->nsamples ? pp->times[i0] : t;
    // The topology at the sample: the one at or before it
    const UsdProp* cp = usd_prop(p, "faceVertexCounts");
    const UsdProp* ip = usd_prop(p, "faceVertexIndices");
    const UsdProp* wp = usd_prop(p, "widths");
    int c0, c1, x0, x1, w0, w1;
    double cw;
    bracket(cp, ts, &c0, &c1, &cw);
    bracket(ip, ts, &x0, &x1, &cw);
    bracket(wp, ts, &w0, &w1, &cw);
    const UsdValue* counts = value_at(cp, c0);
    const UsdValue* idx = value_at(ip, x0);
    const UsdValue* widths = value_at(wp, w0);
    bool points = strcmp(p->type_name, "Points") == 0;
    uint32_t nl = idx ? idx->n : 0, nf = counts ? counts->n : 0;
    bool same = !points && p0->n == m->vert_count && nl == m->loop_count && nf == m->face_count;
    uint64_t key = fnv(1469598103934665603ull, &f->serial, sizeof f->serial);
    key = fnv(key, &p, sizeof p);
    key = fnv(key, &i0, sizeof i0);
    key = fnv(key, &i1, sizeof i1);
    int64_t qb = llround(w * 1e7);
    key = fnv(key, &qb, sizeof qb);
    key = fnv(key, &c0, sizeof c0);
    key = fnv(key, &x0, sizeof x0);
    key = fnv(key, &same, sizeof same);
    key = fnv(key, &m->revision, sizeof m->revision);
    bool current = m->deform_on && m->deformed && m->deform_key == key && !m->deform_pending;
    if (current && (!same || m->deform_rev == m->revision)) return true;
    if (same) {
        if (!scene_deformed_topology(m)) return false;
        float* a = malloc(sizeof(float) * 3 * (p0->n ? p0->n : 1));
        float* b = p1 ? malloc(sizeof(float) * 3 * p1->n) : NULL;
        if (!a || (p1 && !b)) {
            free(a), free(b);
            return false;
        }
        usd_value_floats(p0, a, (int)p0->n * 3);
        if (b) usd_value_floats(p1, b, (int)p1->n * 3);
        for (uint32_t v = 0; v < p0->n; v++) {
            float q[3] = { a[3 * v], a[3 * v + 1], a[3 * v + 2] };
            if (b)
                for (int k = 0; k < 3; k++) q[k] += (b[3 * v + k] - q[k]) * (float)w;
            m->deformed->co[v] = v3(q[0], q[1], q[2]);
        }
        free(a), free(b);
        mesh_update_positions(m->deformed);
    } else if (!rebuild(m, p, p0, points ? NULL : counts, points ? NULL : idx, points ? widths : NULL)) {
        m->deform_on = false;
        return false;
    }
    m->deform_key = key;
    m->deform_on = true;
    m->deform_pending = false;
    m->deform_arm = -1;
    m->deform_sk = false;
    m->deform_serial++;
    return true;
}

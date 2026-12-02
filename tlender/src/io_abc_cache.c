// Mesh Sequence Cache (io_abc.h): the modifier of meshes imported with animated vertices or topology. Archives stay
// open and memory-mapped between frames (a small table by path); each evaluation reads only the vertex samples around
// the frame (converted to Tlender's axes, blended) into the mesh's deformed copy, or the whole mesh at that sample
// where the topology differs from the stored mesh. Nothing is read again while the frame's samples stay the same.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "io_abc.h"
#include "io_abc_internal.h"
#include "platform.h"
#include "usd_cache.h"

typedef struct CacheFile {
    char path[TL_CACHE_PATH_LEN];
    AbcArchive a;
    bool open;
    char err[256];
    double tried;       // when opening last failed (tried again after a second)
    uint32_t serial;    // a new number every time the file is opened (part of the deformation keys)
    double used;
} CacheFile;

#define CACHE_FILES 16
static CacheFile g_files[CACHE_FILES];
static uint32_t g_serial;

// The absolute form of a path (a relative one against the current folder), for comparing.
static void abs_of(const char* p, char* out, size_t cap) {
#ifdef _WIN32
    if (_fullpath(out, p, cap)) return;
#endif
    snprintf(out, cap, "%s", p);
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

static CacheFile* cache_file(const char* path) {
    if (!path || !path[0]) return NULL;
    double now = tl_time_seconds();
    CacheFile* slot = NULL;
    for (int i = 0; i < CACHE_FILES; i++) {
        CacheFile* f = &g_files[i];
        if (f->path[0] && same_path(f->path, path)) {
            slot = f;
            break;
        }
    }
    if (!slot) { // a free slot, else the least recently used
        for (int i = 0; i < CACHE_FILES; i++) {
            CacheFile* f = &g_files[i];
            if (!f->path[0]) { slot = f; break; }
            if (!slot || f->used < slot->used) slot = f;
        }
        if (slot->open) abc_close(&slot->a);
        memset(slot, 0, sizeof *slot);
        snprintf(slot->path, sizeof slot->path, "%s", path);
        slot->tried = -1e9;
    }
    slot->used = now;
    if (!slot->open && now - slot->tried > 1.0) {
        slot->open = abc_open(&slot->a, slot->path, slot->err, sizeof slot->err);
        slot->tried = now;
        if (slot->open) slot->serial = ++g_serial;
    }
    return slot;
}

void abc_cache_close(const char* path) {
    usd_cache_close(path); // S41: the USD stages read by the same modifier
    char want[TL_CACHE_PATH_LEN] = "", have[TL_CACHE_PATH_LEN];
    if (path) abs_of(path, want, sizeof want); // the modifier keeps absolute paths, an exporter may give a relative one
    for (int i = 0; i < CACHE_FILES; i++) {
        CacheFile* f = &g_files[i];
        if (f->path[0]) abs_of(f->path, have, sizeof have);
        if (!f->path[0] || (path && !same_path(have, want))) continue;
        if (f->open) abc_close(&f->a);
        memset(f, 0, sizeof *f);
    }
}

void abc_cache_modifier_init(Object* o, const char* path, const char* object_path) {
    o->cache_modifier = true;
    o->cache_on = true;
    o->cache_interpolate = true;
    o->cache_forward = IO_AXIS_NEG_Z;
    o->cache_up = IO_AXIS_Y;
    snprintf(o->cache_name, sizeof o->cache_name, "MeshSequenceCache");
    snprintf(o->cache_path, sizeof o->cache_path, "%s", path ? path : "");
    snprintf(o->cache_object, sizeof o->cache_object, "%s", object_path ? object_path : "");
}

static const AbcObject* cache_object(CacheFile* f, const Object* o) {
    if (!f || !f->open) return NULL;
    const AbcObject* ao = abc_object_find(&f->a, o->cache_object);
    return ao && abc_is_mesh(ao) ? ao : NULL;
}

bool abc_cache_status(const Scene* s, const Object* o, char* msg, size_t cap, int* samples, float* start, float* end) {
    if (usd_cache_is_usd(o->cache_path)) return usd_cache_status(s, o, msg, cap, samples, start, end); // S41
    if (msg && cap) msg[0] = 0;
    if (samples) *samples = 0;
    CacheFile* f = cache_file(o->cache_path);
    if (!f || !f->open) {
        if (msg && cap) snprintf(msg, cap, "%s", f && f->err[0] ? f->err : TR("Nenhum arquivo."));
        return false;
    }
    const AbcObject* ao = cache_object(f, o);
    if (!ao) {
        if (msg && cap) snprintf(msg, cap, "%s", TR("Objeto não encontrado no arquivo (ou não é uma malha)."));
        return false;
    }
    const AbcProp* P = abc_prop_find(abc_geom(ao), "P");
    if (P) {
        const AbcTimeSampling* ts = abc_prop_ts(&f->a, P);
        float fps = s->fps > 0 ? s->fps : 24;
        if (samples) *samples = (int)P->nsamples;
        if (start) *start = (float)(abc_ts_time(ts, 0) * fps);
        if (end) *end = (float)(abc_ts_time(ts, P->nsamples ? P->nsamples - 1 : 0) * fps);
    }
    return true;
}

typedef struct ListCtx {
    void (*fn)(void*, const char*);
    void* user;
    int n;
} ListCtx;

static void list_rec(const AbcObject* o, ListCtx* c) {
    if (abc_is_mesh(o)) {
        c->fn(c->user, o->full);
        c->n++;
    }
    for (int i = 0; i < o->nchildren; i++) list_rec(&o->children[i], c);
}

int abc_cache_list_meshes(const char* path, void (*fn)(void* user, const char* name), void* user) {
    if (usd_cache_is_usd(path)) return usd_cache_list_meshes(path, fn, user); // S41
    CacheFile* f = cache_file(path);
    if (!f || !f->open) return 0;
    ListCtx c = { fn, user, 0 };
    list_rec(&f->a.root, &c);
    return c.n;
}

// --- Evaluation ---

typedef struct Blend {
    const uint8_t* p0;
    const uint8_t* p1;
    double bias;
    float R[9];
    vec3* out;
    uint32_t count;
} Blend;

#define BLEND_CHUNK 16384

static void blend_chunk(void* arg, int c) {
    const Blend* b = arg;
    uint32_t v0 = (uint32_t)c * BLEND_CHUNK, v1 = v0 + BLEND_CHUNK < b->count ? v0 + BLEND_CHUNK : b->count;
    const float* R = b->R;
    float w = (float)b->bias;
    for (uint32_t v = v0; v < v1; v++) {
        float p[3], q[3];
        memcpy(p, b->p0 + 12 * (size_t)v, 12);
        if (b->p1) {
            memcpy(q, b->p1 + 12 * (size_t)v, 12);
            for (int k = 0; k < 3; k++) p[k] += (q[k] - p[k]) * w;
        }
        b->out[v] = v3(R[0] * p[0] + R[3] * p[1] + R[6] * p[2], R[1] * p[0] + R[4] * p[1] + R[7] * p[2],
                       R[2] * p[0] + R[5] * p[1] + R[8] * p[2]);
    }
}

static uint64_t fnv(uint64_t h, const void* d, size_t n) {
    const uint8_t* p = d;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

// The whole mesh at a sample whose topology differs from the stored one: the deformed copy is rebuilt (its GPU buffers
// kept for the renderer to refill).
static bool rebuild_deformed(Mesh* m, const AbcArchive* a, const AbcObject* ao, double t, const float R[9]) {
    if (!m->deformed && !(m->deformed = calloc(1, sizeof *m->deformed))) return false;
    Mesh* d = m->deformed;
    GpuBuffer keep[5] = { d->vbo, d->ibo, d->ebo, d->tex_vbo, d->tex_ibo };
    if (d->used) mesh_free(d);
    mesh_reset(d);
    AbcFaceSets sets; // the slots of this sample's faces (the stored mesh's mean nothing here)
    bool ok = abc_mesh_build(a, ao, t, R, d, &sets, NULL);
    d->vbo = keep[0];
    d->ibo = keep[1];
    d->ebo = keep[2];
    d->tex_vbo = keep[3];
    d->tex_ibo = keep[4];
    d->gpu_dirty = true;
    d->uv_revision++;
    m->deform_rev = m->revision ^ 0x80000000u; // scene_deformed_topology copies the stored topology again
    return ok;
}

bool abc_cache_evaluate(Scene* s, int index, Mesh* m) {
    Object* o = &s->objects[index];
    if (usd_cache_is_usd(o->cache_path)) return usd_cache_evaluate(s, index, m); // S41
    CacheFile* f = cache_file(o->cache_path);
    const AbcObject* ao = cache_object(f, o);
    if (!ao) return false;
    const AbcArchive* a = &f->a;
    const AbcProp* geom = abc_geom(ao);
    const AbcProp* P = abc_prop_find(geom, "P");
    const AbcProp* FI = abc_prop_find(geom, ".faceIndices");
    const AbcProp* FC = abc_prop_find(geom, ".faceCounts");
    if (!P || P->ptype != ABC_ARRAY || P->extent != 3) return false;
    double fps = s->fps > 0 ? s->fps : 24;
    double t = s->frame_current / fps;
    uint32_t i0, i1;
    double bias;
    abc_ts_interp(abc_prop_ts(a, P), P->nsamples, t, &i0, &i1, &bias);
    if (!o->cache_interpolate || i1 == i0) i1 = i0, bias = 0;
    uint64_t np0, np1 = 0, nfi, nfc;
    uint32_t sp0, sp1 = 0, sfi, sfc;
    const uint8_t* p0 = abc_sample(a, P, i0, &np0, &sp0);
    const uint8_t* p1 = bias > 0 ? abc_sample(a, P, i1, &np1, &sp1) : NULL;
    nfi = nfc = 0, sfi = sfc = 0; // a point cloud (Points: S41) has no faces
    if (FI) abc_sample(a, FI, abc_floor_sample(a, FI, abc_ts_time(abc_prop_ts(a, P), i0)), &nfi, &sfi);
    if (FC) abc_sample(a, FC, abc_floor_sample(a, FC, abc_ts_time(abc_prop_ts(a, P), i0)), &nfc, &sfc);
    if (!p0 && np0) return false;
    if (p1 && np1 != np0) p1 = NULL, bias = 0; // the vertex count changes: no blending (Blender's rule)
    // The stored mesh is the file's topology when the counts agree (degenerate faces are dropped on import)
    bool same = np0 == m->vert_count && nfi >= m->loop_count && nfc >= m->face_count && P->pod == ABC_F32 && FC;
    if (same && (nfi != m->loop_count || nfc != m->face_count)) {
        uint64_t small = 0, n;
        const uint8_t* fc = FC ? abc_sample(a, FC, sfc, &n, NULL) : NULL;
        for (uint64_t k = 0; fc && k < n; k++) {
            int32_t c;
            memcpy(&c, fc + 4 * k, 4);
            small += c < 3;
        }
        same = nfc - small == m->face_count;
    }
    float R[9];
    abc_axes_matrix(o->cache_forward, o->cache_up, R);
    uint64_t key = fnv(1469598103934665603ull, &f->serial, sizeof f->serial);
    key = fnv(key, &ao, sizeof ao);
    key = fnv(key, &sp0, sizeof sp0);
    key = fnv(key, &sp1, sizeof sp1);
    int64_t qb = llround(bias * 1e7);
    key = fnv(key, &qb, sizeof qb);
    key = fnv(key, &sfi, sizeof sfi);
    key = fnv(key, &sfc, sizeof sfc);
    key = fnv(key, R, sizeof R);
    key = fnv(key, &same, sizeof same);
    key = fnv(key, &m->revision, sizeof m->revision);
    key = fnv(key, &m->uv_revision, sizeof m->uv_revision);
    bool current = m->deform_on && m->deformed && m->deform_key == key && !m->deform_pending;
    if (current && (!same || m->deform_rev == m->revision)) return true;
    if (same) {
        if (!scene_deformed_topology(m)) return false;
        Blend b = { p0, p1, bias, { 0 }, m->deformed->co, (uint32_t)np0 };
        memcpy(b.R, R, sizeof R);
        int chunks = (int)((np0 + BLEND_CHUNK - 1) / BLEND_CHUNK);
        if (chunks > 1) tl_parallel_for(chunks, blend_chunk, &b);
        else if (chunks == 1) blend_chunk(&b, 0);
        mesh_update_positions(m->deformed);
    } else {
        double ts = abc_ts_time(abc_prop_ts(a, P), i0);
        if (!rebuild_deformed(m, a, ao, ts, R)) {
            m->deform_on = false;
            return false;
        }
    }
    m->deform_key = key;
    m->deform_on = true;
    m->deform_pending = false;
    m->deform_arm = -1;
    m->deform_sk = false;
    m->deform_serial++;
    return true;
}

// The scene's colliders as GPU signed distance grids for the solvers (sim_sdf.h).
#include "sim_sdf.h"

#include <stdlib.h>
#include <string.h>

#include "armature.h"
#include "platform.h"
#include "scene.h"
#include "skin.h"

static struct {
    SdfDevice* sdf;
    SkinDevice skin;
    bool skin_ok;
    VkDevice device;
    int updates;
} g_col;

typedef struct ColEntry {
    int object;
    uint64_t key;       // what the GPU buffers were made from
    bool skinned;
    SkinGpu* sg;
    SdfMesh* sm;
    SdfPoints* pts;
    uint32_t pts_count;
    uint64_t pts_key;   // a rigid mesh's vertices already uploaded
    // skinned: the rest box of the vertices each matrix moves (6 floats each) and of the ones nothing moves
    float (*box)[6];
    uint32_t nbox;
    float rest[6];
    bool rest_any;
    float (*mats)[12];
    uint32_t nmats;
    uint32_t used;
} ColEntry;

struct SimColClient {
    SdfSet* set;
    ColEntry* e;
    int count, cap;
    uint32_t tick;
    int taken[SDF_MAX_COLLIDERS];
    int taken_kind[SDF_MAX_COLLIDERS];
    int ntaken;
    SimColStats stats;
    SdfStamp* stamp;
};

bool simcol_attach(VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family) {
    simcol_detach();
    g_col.sdf = sdf_device_create(gpu, device, queue, family);
    if (!g_col.sdf) return false;
    g_col.skin_ok = skin_device_init(&g_col.skin, gpu, device, queue, family);
    g_col.device = device;
    return true;
}

void simcol_detach(void) {
    if (!g_col.sdf) return;
    vkDeviceWaitIdle(g_col.device);
    if (g_col.skin_ok) {
        skin_device_collect(&g_col.skin, 0);
        skin_device_destroy(&g_col.skin);
    }
    sdf_device_destroy(g_col.sdf);
    memset(&g_col, 0, sizeof g_col);
}

bool simcol_available(void) { return g_col.sdf != NULL; }
SdfDevice* simcol_device(void) { return g_col.sdf; }
bool simcol_enabled(const Scene* s) { return s && s->sim_gpu_colliders && g_col.sdf != NULL; }
int simcol_total_updates(void) { return g_col.updates; }

bool simcol_object_ok(const Scene* s, int object) {
    if (!s || object < 0 || object >= s->object_count) return false;
    const Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0 || o->mesh >= s->mesh_cap) return false;
    const Mesh* m = &s->meshes[o->mesh];
    return m->tri_count > 0 && m->tri_count <= SDF_MAX_TRIS && m->vert_count > 0 && m->rindices && m->rvert_count > 0;
}

SimColClient* simcol_client_create(void) {
    if (!g_col.sdf) return NULL;
    SimColClient* c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->set = sdf_set_create(g_col.sdf);
    if (!c->set) {
        free(c);
        return NULL;
    }
    return c;
}

static void entry_free(ColEntry* e) {
    if (e->sg && g_col.skin_ok) skin_gpu_free(&g_col.skin, e->sg);
    if (e->sm) sdf_mesh_free(g_col.sdf, e->sm);
    if (e->pts) sdf_points_free(g_col.sdf, e->pts);
    free(e->box);
    free(e->mats);
    memset(e, 0, sizeof *e);
}

void simcol_client_free(SimColClient* c) {
    if (!c) return;
    if (g_col.sdf) {
        vkDeviceWaitIdle(g_col.device);
        for (int i = 0; i < c->count; i++) entry_free(&c->e[i]);
        if (g_col.skin_ok) skin_device_collect(&g_col.skin, 0);
        sdf_set_free(g_col.sdf, c->set);
        sdf_stamp_free(g_col.sdf, c->stamp);
    }
    free(c->e);
    free(c);
}

SdfSet* simcol_client_set(const SimColClient* c) { return c ? c->set : NULL; }
SdfStamp* simcol_client_stamp(SimColClient* c) {
    if (c && !c->stamp && g_col.sdf) c->stamp = sdf_stamp_create(g_col.sdf);
    return c ? c->stamp : NULL;
}
SimColStats simcol_client_stats(const SimColClient* c) { return c ? c->stats : (SimColStats){ 0 }; }

bool simcol_client_has(const SimColClient* c, int object) {
    for (int i = 0; c && i < c->ntaken; i++)
        if (c->taken[i] == object && c->taken_kind[i] == SDF_KIND_COLLIDER) return true;
    return false;
}

static ColEntry* entry_of(SimColClient* c, int object) {
    for (int i = 0; i < c->count; i++)
        if (c->e[i].object == object) return &c->e[i];
    if (c->count == c->cap) {
        int cap = c->cap ? c->cap * 2 : 8;
        ColEntry* ne = realloc(c->e, sizeof *ne * (size_t)cap);
        if (!ne) return NULL;
        c->e = ne;
        c->cap = cap;
    }
    ColEntry* e = &c->e[c->count++];
    memset(e, 0, sizeof *e);
    e->object = object;
    return e;
}

// The triangles as vertex indices (Mesh.rindices index the face corners).
static uint32_t* mesh_vertex_tris(const Mesh* m) {
    uint32_t* corner = malloc(sizeof *corner * m->rvert_count);
    uint32_t* tris = malloc(sizeof *tris * 3 * m->tri_count);
    if (!corner || !tris) {
        free(corner), free(tris);
        return NULL;
    }
    uint32_t c = 0;
    for (uint32_t f = 0; f < m->face_count; f++)
        for (uint32_t k = 0; k < m->face_size[f] && c < m->rvert_count; k++) corner[c++] = m->loops[m->face_start[f] + k];
    for (; c < m->rvert_count; c++) corner[c] = 0;
    for (uint32_t i = 0; i < 3 * m->tri_count; i++) {
        uint32_t r = m->rindices[i];
        tris[i] = r < m->rvert_count ? corner[r] : 0;
        if (tris[i] >= m->vert_count) tris[i] = 0;
    }
    free(corner);
    return tris;
}

static void box_add(float b[6], bool* any, vec3 p) {
    if (!*any) {
        b[0] = b[3] = p.x, b[1] = b[4] = p.y, b[2] = b[5] = p.z;
        *any = true;
        return;
    }
    if (p.x < b[0]) b[0] = p.x;
    if (p.y < b[1]) b[1] = p.y;
    if (p.z < b[2]) b[2] = p.z;
    if (p.x > b[3]) b[3] = p.x;
    if (p.y > b[4]) b[4] = p.y;
    if (p.z > b[5]) b[5] = p.z;
}

static uint64_t mix(uint64_t h, uint64_t v) { return (h ^ v) * 1099511628211ull; }

// Whether the mesh is deformed by an Armature modifier alone, in the plain matrices skin.comp takes here.
static const DeformLayout* skinnable(const Scene* s, Mesh* m, const Armature** arm) {
    if (!g_col.skin_ok || !m->deform_on || !m->deformed || m->deform_sk || m->deform_dq || m->deform_tissue) return NULL;
    int ai = m->deform_arm;
    const Armature* a = ai >= 0 && ai < s->object_count ? object_armature_c(s, &s->objects[ai]) : NULL;
    if (!a) return NULL;
    const DeformLayout* l = armature_deform_layout(a, m->deform_rel, m);
    if (!l || !l->mat_count) return NULL;
    *arm = a;
    return l;
}

// The GPU buffers of an entry for the mesh as it is now. False: the object is left out this frame.
static bool entry_sync(ColEntry* e, const Scene* s, Mesh* m, const DeformLayout* l) {
    uint64_t key = mix(mix(mix(mix(mix(1469598103934665603ull, m->revision), m->vert_count), m->tri_count), l ? 1 : 0), m->topo_stamp);
    if (l) key = mix(mix(mix(key, m->weight_revision), m->infl_bkey), l->key);
    (void)s;
    if (e->key == key && e->sm && (!l || e->sg)) return true;
    vkDeviceWaitIdle(g_col.device); // the old buffers may still be read
    int object = e->object;
    entry_free(e);
    e->object = object;
    uint32_t* tris = mesh_vertex_tris(m);
    if (!tris) return false;
    e->sm = sdf_mesh_create(g_col.sdf, tris, m->tri_count, m->vert_count);
    free(tris);
    if (!e->sm) return false;
    if (l) {
        SkinTables t = { 0 };
        if (!skin_tables_build(m, l, 0, &t)) return false;
        e->sg = skin_gpu_sync(&g_col.skin, NULL, m, &t, l->mat_count, NULL, key);
        e->nbox = l->mat_count;
        e->box = calloc(e->nbox, sizeof *e->box);
        e->mats = malloc(sizeof *e->mats * l->mat_count);
        e->nmats = l->mat_count;
        bool ok = e->sg && e->box && e->mats;
        if (ok) {
            bool* any = calloc(e->nbox, 1);
            ok = any != NULL;
            e->rest_any = false;
            for (uint32_t v = 0; ok && v < t.vert_count; v++) {
                if (t.vstart[v + 1] == t.vstart[v]) box_add(e->rest, &e->rest_any, m->co[v]);
                for (uint32_t k = t.vstart[v]; k < t.vstart[v + 1]; k++) {
                    uint32_t mi = t.infl[k].mat;
                    if (mi < e->nbox) box_add(e->box[mi], &any[mi], m->co[v]);
                    if (t.infl[k].wb != 0.0f && mi + 1 < e->nbox) box_add(e->box[mi + 1], &any[mi + 1], m->co[v]);
                }
            }
            for (uint32_t i = 0; ok && i < e->nbox; i++)
                if (!any[i]) e->box[i][0] = 1.0f, e->box[i][3] = -1.0f; // empty
            free(any);
        }
        skin_tables_free(&t);
        if (!ok) return false;
        e->skinned = true;
    }
    e->key = key;
    return true;
}

typedef struct ColJob {
    SimColClient* c;
    ColEntry* e[SDF_MAX_COLLIDERS];
    float world[SDF_MAX_COLLIDERS][12];
    int n;
    float dt;
} ColJob;

static void record(VkCommandBuffer cmd, void* user) {
    ColJob* j = user;
    for (int i = 0; i < j->n; i++)
        if (j->e[i]->skinned) skin_gpu_record(&g_col.skin, j->e[i]->sg, cmd, 0, (const float(*)[12])j->e[i]->mats, NULL, false, false);
    for (int i = 0; i < j->n; i++) {
        ColEntry* e = j->e[i];
        sdf_set_record(g_col.sdf, j->c->set, cmd, i, e->sm, e->skinned ? skin_gpu_positions(e->sg) : sdf_points_buffer(e->pts), j->world[i],
                       j->dt);
    }
    sdf_set_finish(g_col.sdf, j->c->set, cmd);
}

SdfSet* simcol_client_update(SimColClient* c, Scene* s, const SimColObject* objects, int n, float cell, float dt, bool reset,
                             int* left_out) {
    if (left_out) *left_out = 0;
    if (!c || !g_col.sdf || !s) return NULL;
    double t0 = tl_time_seconds();
    c->tick++;
    c->ntaken = 0;
    memset(&c->stats, 0, sizeof c->stats);
    ColJob job = { c };
    job.dt = dt;
    SdfGridDesc grids[SDF_MAX_COLLIDERS];
    for (int i = 0; i < n; i++) {
        int oi = objects[i].object;
        if (!simcol_object_ok(s, oi) || job.n == SDF_MAX_COLLIDERS) {
            if (left_out) (*left_out)++;
            continue;
        }
        Object* o = &s->objects[oi];
        Mesh* m = &s->meshes[o->mesh];
        const Armature* arm = NULL;
        const DeformLayout* l = skinnable(s, m, &arm);
        ColEntry* e = entry_of(c, oi);
        if (!e || !entry_sync(e, s, m, l)) {
            if (left_out) (*left_out)++;
            continue;
        }
        e->used = c->tick;
        if (reset) sdf_mesh_reset(e->sm);
        mat4 w = object_matrix(o);
        float* wr = job.world[job.n];
        for (int r = 0; r < 3; r++)
            for (int k = 0; k < 4; k++) wr[4 * r + k] = w.m[4 * k + r];
        // the box in world space
        vec3 lo = v3(0, 0, 0), hi = v3(0, 0, 0);
        bool any = false;
        if (e->skinned) {
            armature_deform_matrices(arm, m->deform_rel, l, e->mats);
            for (uint32_t b = 0; b <= e->nbox; b++) {
                const float* bx = b < e->nbox ? e->box[b] : e->rest;
                if (b == e->nbox ? !e->rest_any : bx[0] > bx[3]) continue;
                for (int k = 0; k < 8; k++) {
                    vec3 p = v3(bx[(k & 1) ? 3 : 0], bx[(k & 2) ? 4 : 1], bx[(k & 4) ? 5 : 2]);
                    if (b < e->nbox) {
                        const float* mm = e->mats[b];
                        p = v3(mm[0] * p.x + mm[1] * p.y + mm[2] * p.z + mm[3], mm[4] * p.x + mm[5] * p.y + mm[6] * p.z + mm[7],
                               mm[8] * p.x + mm[9] * p.y + mm[10] * p.z + mm[11]);
                    }
                    p = mat4_mul_point(w, p);
                    lo = any ? v3_min(lo, p) : p, hi = any ? v3_max(hi, p) : p;
                    any = true;
                }
            }
            c->stats.skinned++;
        } else {
            const Mesh* me = object_eval_mesh(s, o);
            if (!me || me->vert_count != m->vert_count || !me->co) me = m;
            bool rigid = me == m;
            uint64_t pk = rigid ? mix(m->revision, m->vert_count) | 1 : 0;
            if (!e->pts || e->pts_count != me->vert_count) {
                if (e->pts) sdf_points_free(g_col.sdf, e->pts); // (waits for the device)
                e->pts = sdf_points_create(g_col.sdf, me->co, me->vert_count);
                e->pts_count = me->vert_count;
                e->pts_key = pk;
            } else if (!rigid || e->pts_key != pk) {
                sdf_points_update(e->pts, me->co);
                e->pts_key = pk;
            }
            if (!e->pts) {
                if (left_out) (*left_out)++;
                continue;
            }
            // the mesh's box moved by the matrix (a deformed mesh: of its vertices now)
            vec3 bl = me->co[0], bh = me->co[0];
            if (rigid) bl = m->bmin, bh = m->bmax;
            else
                for (uint32_t v = 1; v < me->vert_count; v++) bl = v3_min(bl, me->co[v]), bh = v3_max(bh, me->co[v]);
            for (int k = 0; k < 8; k++) {
                vec3 p = mat4_mul_point(w, v3((k & 1) ? bh.x : bl.x, (k & 2) ? bh.y : bl.y, (k & 4) ? bh.z : bl.z));
                lo = any ? v3_min(lo, p) : p, hi = any ? v3_max(hi, p) : p;
                any = true;
            }
            sdf_mesh_set_static(e->sm, rigid ? pk : 0); // unchanged next frame: the grid in the buffer is kept
            if (rigid) c->stats.rigid++;
            else c->stats.uploaded++;
        }
        if (objects[i].use_box) lo = any ? v3_min(lo, objects[i].box_lo) : objects[i].box_lo, hi = any ? v3_max(hi, objects[i].box_hi) : objects[i].box_hi;
        if (!any) {
            if (left_out) (*left_out)++;
            continue;
        }
        SdfGridDesc* g = &grids[job.n];
        memset(g, 0, sizeof *g);
        sdf_grid_fit(lo, hi, objects[i].cell > 0.0f ? objects[i].cell : cell, 128, 4, g);
        g->kind = objects[i].kind;
        g->spread = objects[i].spread;
        g->friction = objects[i].friction;
        g->thickness = objects[i].thickness > 0.0f ? objects[i].thickness : g->cell;
        g->object = oi;
        c->stats.cells += g->dim[0] * g->dim[1] * g->dim[2];
        job.e[job.n] = e;
        c->taken_kind[c->ntaken] = objects[i].kind;
        c->taken[c->ntaken++] = oi;
        job.n++;
    }
    // the objects that are no longer colliders give their buffers back
    for (int i = 0; i < c->count;) {
        if (c->e[i].used == c->tick) {
            i++;
            continue;
        }
        vkDeviceWaitIdle(g_col.device);
        entry_free(&c->e[i]);
        c->e[i] = c->e[--c->count];
    }
    if (g_col.skin_ok) skin_device_collect(&g_col.skin, 0);
    // entry_of may have moved the entries: take them again by object
    for (int i = 0; i < job.n; i++) job.e[i] = entry_of(c, c->taken[i]);
    bool ok = sdf_set_layout(g_col.sdf, c->set, grids, job.n) && sdf_device_run(g_col.sdf, record, &job, &c->stats.gpu_ms);
    c->stats.wall_ms = (tl_time_seconds() - t0) * 1000.0;
    g_col.updates++;
    if (!ok) {
        c->ntaken = 0;
        return NULL;
    }
    return c->set;
}

// The scene side of the deformable terrain (granular.h): a runtime per Deformable Terrain modifier (by its uid) with
// the domain made from the terrain mesh, the colliders made into distance grids every frame, the real time cache
// (display blocks per frame + full checkpoints within the memory budget), the bake (memory or disk), the terrain mesh
// deformed by the heights, the attribute image ("granular:<object>:attrs") and the SimType "GRANULAR" (sim.h).
#include "nla.h"
#include "granular_internal.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "i18n.h"
#include "icons_raster.h"
#include "image.h"
#include "io_common.h"
#include "kernel/kernel_types.h"
#include "mesh_attr.h"
#include "modifier.h"
#include "modifier_eval.h"
#include "modifier_types.h"
#include "particles.h"
#include "physics.h"
#include "platform.h"
#include "scene.h"
#include "sim.h"
#include "tasks.h"

#define NO_FRAME INT_MIN

typedef struct GFrame {
    void* full;   // gd_pack: restorable
    size_t full_bytes;
    void* disp;   // gd_pack_display: what the frame shows
    size_t disp_bytes;
} GFrame;

typedef struct GColl {
    int object;
    GranularCollider c;
    uint64_t key;        // local shape (rigid) or the deformation (deforming)
    bool deforming;
    float* prev;         // world positions of the last frame (deforming: velocities)
    int prev_n, prev_frame;
    mat4 prev_m;         // rigid: the matrix at prev_frame
    bool seen;
} GColl;

typedef struct GRun {
    uint32_t uid;
    int object;
    bool seen;
    GranularDomain* dom;
    uint64_t build_key, sim_key;
    uint64_t build_key_local;  // build_key without the terrain's transform: a baked terrain moved keeps its bake
    mat4 build_w;              // the terrain's world matrix the domain was built with (its data follows the terrain moved after)
    int live_frame;            // the frame dom holds (NO_FRAME: none)
    int fs, fe;
    GFrame* frames;            // fe - fs + 1
    int nframes;
    size_t bytes;
    int ckpt_every;
    bool baked, bake_disk;
    bool bake_checked;         // looked for a disk bake next to the file (a reopened scene finds it)
    GFrame* bake;              // memory bake (display blocks)
    char bake_dir[1024];
    // what is shown
    int shown_frame;
    void* shown_block;         // a display block (cache or bake) or NULL: the live domain
    size_t shown_bytes;
    bool shown_owned;          // read from disk: freed when replaced
    // the terrain mesh
    uint64_t map_key;
    float* vuv;                // per vertex: column coordinates (2)
    float* vdisp;              // per vertex: the displacement applied (m, world z)
    int nverts;
    vec3 ldir;                 // local direction of +world z (per meter)
    uint8_t* last_attrs;
    size_t last_attrs_n;       // its size: the domain built again (scaled, another cell) has another column count
    bool stack_warned;
    // colliders and fields
    GColl cols[GRAN_MAX_COLLIDERS];
    int ncols;
    PhysWorld fields;
    float* field_acc;
    GranularStepStats last;
    double ms;
} GRun;

typedef struct GScene {
    Scene* s;
    GRun* runs;
    int count, cap;
} GScene;

static GScene* g_scenes;
static int g_scene_count, g_scene_cap;
static Scene* g_last_scene; // the attribute images' provider looks here
static char g_file[1024];   // the .tlend (disk bakes go next to it)
static bool g_busy;
static int granular_pending(Scene* s, int frame);
static bool granular_owns_mesh(const Scene* s, int object);
static mat4 grains_xf(const Scene* s, const GRun* r);

// Files of the disk bake
static bool write_file(const char* path, const void* data, size_t n) {
    FILE* f = tl_fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}

static void* read_file(const char* path, size_t* n) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    void* data = len > 0 ? malloc((size_t)len) : NULL;
    if (data && fread(data, 1, (size_t)len, f) != (size_t)len) {
        free(data);
        data = NULL;
    }
    fclose(f);
    *n = data ? (size_t)len : 0;
    return data;
}

// "<file without extension>_granular/<object>": where a terrain's disk bake goes (false without a file)
static bool bake_dir_of(const Scene* s, int object, char* out, size_t cap) {
    if (!g_file[0]) return false;
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", g_file);
    char* dot = strrchr(dir, '.');
    char* sl = strrchr(dir, '/');
    char* bs = strrchr(dir, 92);
    if (dot && dot > (sl > bs ? sl : bs)) *dot = 0;
    snprintf(out, cap, "%s_granular/%s", dir, s->objects[object].name);
    return true;
}

static bool make_dirs(const char* path) {
    char p[1024];
    snprintf(p, sizeof p, "%s", path);
    for (char* c = p + 1; *c; c++)
        if (*c == '/' || *c == 92) { // '/' or '\'
            char k = *c;
            *c = 0;
            if (!(c > p && c[-1] == ':')) io_make_dir(p);
            *c = k;
        }
    return io_make_dir(p);
}

// ---------------------------------------------------------------------------
// Runtimes
// ---------------------------------------------------------------------------

uint32_t granular_new_uid(void) {
    static uint32_t next;
    if (!next) next = (uint32_t)(tl_time_seconds() * 1000.0) * 2654435761u | 1u;
    next = next * 1664525u + 1013904223u;
    return next ? next : 1u;
}

void granular_set_file_path(const char* path) { snprintf(g_file, sizeof g_file, "%s", path ? path : ""); }

static GScene* scene_get(Scene* s, bool make) {
    for (int i = 0; i < g_scene_count; i++)
        if (g_scenes[i].s == s) return &g_scenes[i];
    if (!make) return NULL;
    if (g_scene_count == g_scene_cap) {
        int cap = g_scene_cap ? g_scene_cap * 2 : 4;
        GScene* n = realloc(g_scenes, sizeof *n * (size_t)cap);
        if (!n) return NULL;
        g_scenes = n;
        g_scene_cap = cap;
    }
    GScene* gs = &g_scenes[g_scene_count++];
    memset(gs, 0, sizeof *gs);
    gs->s = s;
    return gs;
}

static void frames_free(GFrame* f, int n) {
    for (int i = 0; f && i < n; i++) {
        free(f[i].full);
        free(f[i].disp);
    }
    free(f);
}

static void shown_release(GRun* r) {
    if (r->shown_owned) free(r->shown_block);
    r->shown_block = NULL;
    r->shown_owned = false;
}

static void cache_clear(GRun* r) {
    if (r->shown_block && !r->shown_owned && !r->baked) r->shown_block = NULL;
    frames_free(r->frames, r->nframes);
    r->frames = NULL;
    r->nframes = 0;
    r->bytes = 0;
    r->ckpt_every = 1;
}

static void run_free(GRun* r) {
    shown_release(r);
    cache_clear(r);
    frames_free(r->bake, r->fe - r->fs + 1);
    gd_free(r->dom);
    free(r->vuv);
    free(r->vdisp);
    free(r->last_attrs);
    for (int k = 0; k < r->ncols; k++) {
        granular_collider_free(&r->cols[k].c);
        free(r->cols[k].prev);
    }
    phys_world_free(&r->fields);
    free(r->field_acc);
    memset(r, 0, sizeof *r);
}

static void scene_freed(Scene* s) {
    GScene* gs = scene_get(s, false);
    if (!gs) return;
    for (int i = 0; i < gs->count; i++) run_free(&gs->runs[i]);
    free(gs->runs);
    *gs = g_scenes[--g_scene_count];
    if (g_last_scene == s) g_last_scene = NULL;
}

static GRun* run_find(Scene* s, uint32_t uid) {
    GScene* gs = scene_get(s, false);
    if (!gs) return NULL;
    for (int i = 0; i < gs->count; i++)
        if (gs->runs[i].uid == uid) return &gs->runs[i];
    return NULL;
}

static GRun* run_get(Scene* s, uint32_t uid) {
    GRun* r = run_find(s, uid);
    if (r) return r;
    GScene* gs = scene_get(s, true);
    if (!gs) return NULL;
    if (gs->count == gs->cap) {
        int cap = gs->cap ? gs->cap * 2 : 4;
        GRun* n = realloc(gs->runs, sizeof *n * (size_t)cap);
        if (!n) return NULL;
        gs->runs = n;
        gs->cap = cap;
    }
    r = &gs->runs[gs->count++];
    memset(r, 0, sizeof *r);
    r->uid = uid;
    r->live_frame = NO_FRAME;
    r->shown_frame = NO_FRAME;
    r->ckpt_every = 1;
    return r;
}

// The terrain modifiers of the scene (shown in the viewport), uids made unique (a duplicated object's modifier
// copies its uid: the later one gets a new one)
static int terrain_mods(Scene* s, int* out, int cap) {
    int n = 0;
    for (int i = 0; i < s->mods.count; i++) {
        Modifier* md = &s->mods.items[i];
        if (md->type != MOD_GRANULAR_TERRAIN || md->object < 0 || md->object >= s->object_count) continue;
        if (!md->granular.uid) md->granular.uid = granular_new_uid();
        for (int k = 0; k < n && k < cap; k++)
            if (s->mods.items[out[k]].granular.uid == md->granular.uid) {
                md->granular.uid = granular_new_uid();
                break;
            }
        if (n < cap) out[n] = i;
        n++;
    }
    return n < cap ? n : cap;
}

static int mod_of_object(Scene* s, int object) {
    for (int i = 0; i < s->mods.count; i++)
        if (s->mods.items[i].type == MOD_GRANULAR_TERRAIN && s->mods.items[i].object == object) return i;
    return -1;
}

GranularSettings* granular_terrain_settings(Scene* s, int object) {
    int i = mod_of_object(s, object);
    return i >= 0 ? &s->mods.items[i].granular : NULL;
}

GranularDomain* granular_terrain_domain(Scene* s, int object) {
    GranularSettings* gs = granular_terrain_settings(s, object);
    GRun* r = gs ? run_find(s, gs->uid) : NULL;
    return r ? r->dom : NULL;
}

int granular_add_terrain(Scene* s, int object, int material) {
    if (object < 0 || object >= s->object_count || s->objects[object].type != OBJ_MESH) return -1;
    int i = mod_of_object(s, object);
    if (i < 0) i = mods_add(s, object, MOD_GRANULAR_TERRAIN);
    if (i < 0) return -1;
    GranularSettings* gs = &s->mods.items[i].granular;
    granular_settings_defaults(gs, material);
    if (!gs->uid) gs->uid = granular_new_uid();
    gs->frame_start = s->frame_start;
    gs->frame_end = s->frame_end;
    mods_touch(s);
    return i;
}

void granular_attr_key(const Scene* s, int object, char* out, int cap) {
    snprintf(out, (size_t)cap, "granular:%s:attrs", object >= 0 && object < s->object_count ? s->objects[object].name : "");
}

// ---------------------------------------------------------------------------
// The domain from the terrain mesh
// ---------------------------------------------------------------------------

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const unsigned char* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

static const Mesh* terrain_mesh(Scene* s, int object) {
    const Object* o = &s->objects[object];
    return o->mesh >= 0 && o->mesh < s->mesh_cap && s->meshes[o->mesh].used ? &s->meshes[o->mesh] : NULL;
}

// Heights by rasterizing the mesh's triangles from above (the highest surface over each column center)
static GranularDomain* build_domain(Scene* s, int object, const GranularSettings* gs) {
    const Mesh* m = terrain_mesh(s, object);
    if (!m || m->vert_count < 3 || m->tri_count < 1) return NULL;
    mat4 w = object_matrix(&s->objects[object]);
    vec3 lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (uint32_t i = 0; i < m->vert_count; i++) {
        vec3 p = mat4_mul_point(w, m->co[i]);
        lo = v3_min(lo, p);
        hi = v3_max(hi, p);
    }
    float cell = fmaxf(gs->cell, 0.005f);
    int nx = (int)floorf((hi.x - lo.x) / cell + 1e-3f), ny = (int)floorf((hi.y - lo.y) / cell + 1e-3f);
    if (nx < 2 || ny < 2) return NULL;
    if (nx > 8000) nx = 8000;
    if (ny > 8000) ny = 8000;
    vec3 origin = v3(lo.x + 0.5f * ((hi.x - lo.x) - (float)nx * cell), lo.y + 0.5f * ((hi.y - lo.y) - (float)ny * cell), lo.z);
    float* h = malloc(sizeof(float) * (size_t)nx * ny);
    if (!h) return NULL;
    for (size_t k = 0; k < (size_t)nx * ny; k++) h[k] = -FLT_MAX;
    for (uint32_t t = 0; t < m->tri_count; t++) {
        vec3 a = mat4_mul_point(w, v3(m->rverts[m->rindices[t * 3]].pos[0], m->rverts[m->rindices[t * 3]].pos[1], m->rverts[m->rindices[t * 3]].pos[2]));
        vec3 b = mat4_mul_point(w, v3(m->rverts[m->rindices[t * 3 + 1]].pos[0], m->rverts[m->rindices[t * 3 + 1]].pos[1], m->rverts[m->rindices[t * 3 + 1]].pos[2]));
        vec3 c = mat4_mul_point(w, v3(m->rverts[m->rindices[t * 3 + 2]].pos[0], m->rverts[m->rindices[t * 3 + 2]].pos[1], m->rverts[m->rindices[t * 3 + 2]].pos[2]));
        float det = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
        if (fabsf(det) < 1e-12f) continue;
        float xl = fminf(a.x, fminf(b.x, c.x)), xh = fmaxf(a.x, fmaxf(b.x, c.x));
        float yl = fminf(a.y, fminf(b.y, c.y)), yh = fmaxf(a.y, fmaxf(b.y, c.y));
        int i0 = (int)ceilf((xl - origin.x) / cell - 0.5f), i1 = (int)floorf((xh - origin.x) / cell - 0.5f);
        int j0 = (int)ceilf((yl - origin.y) / cell - 0.5f), j1 = (int)floorf((yh - origin.y) / cell - 0.5f);
        if (i0 < 0) i0 = 0;
        if (j0 < 0) j0 = 0;
        if (i1 >= nx) i1 = nx - 1;
        if (j1 >= ny) j1 = ny - 1;
        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++) {
                float px = origin.x + ((float)i + 0.5f) * cell, py = origin.y + ((float)j + 0.5f) * cell;
                float l1 = ((b.x - px) * (c.y - py) - (c.x - px) * (b.y - py)) / det;
                float l2 = ((c.x - px) * (a.y - py) - (a.x - px) * (c.y - py)) / det;
                float l3 = 1.0f - l1 - l2;
                if (l1 < -1e-5f || l2 < -1e-5f || l3 < -1e-5f) continue;
                float z = l1 * a.z + l2 * b.z + l3 * c.z;
                size_t k = (size_t)j * nx + i;
                if (z > h[k]) h[k] = z;
            }
    }
    float minh = FLT_MAX;
    for (size_t k = 0; k < (size_t)nx * ny; k++)
        if (h[k] > -FLT_MAX && h[k] < minh) minh = h[k];
    if (minh == FLT_MAX) {
        free(h);
        return NULL;
    }
    for (size_t k = 0; k < (size_t)nx * ny; k++)
        if (h[k] == -FLT_MAX) h[k] = minh;
    GranularDomain* d = gd_create(nx, ny, cell, origin, h);
    free(h);
    return d;
}

static uint64_t build_key_of(Scene* s, int object, const GranularSettings* gs, bool with_matrix) {
    const Mesh* m = terrain_mesh(s, object);
    uint64_t h = 1469598103934665603ull;
    if (m) {
        h = fnv(h, &m->revision, sizeof m->revision);
        h = fnv(h, &m->vert_count, sizeof m->vert_count);
        h = fnv(h, &m->bmin, sizeof m->bmin);
        h = fnv(h, &m->bmax, sizeof m->bmax);
    }
    if (with_matrix) {
        mat4 w = object_matrix(&s->objects[object]);
        h = fnv(h, &w, sizeof w);
    }
    h = fnv(h, &gs->cell, sizeof gs->cell);
    h = fnv(h, &gs->max_depth, sizeof gs->max_depth);
    return h;
}

// ---------------------------------------------------------------------------
// Colliders
// ---------------------------------------------------------------------------

static bool is_collider(Scene* s, int i, int terrain) {
    if (i == terrain) return false;
    const Object* o = &s->objects[i];
    if (!object_has_mesh(o) || !o->visible) return false;
    return o->collision.use || o->rigid.type != RB_NONE;
}

static float collider_friction(const Object* o) {
    if (o->rigid.type != RB_NONE && !o->collision.use) return o->rigid.friction;
    return 0.2f + o->collision.friction;
}

// The colliders of the frame: rigid ones keep their local grid (made once per shape) and get the matrices of the last
// frame and this one; deforming ones (an armature, shape keys, a modifier stack) are made again in world space with a
// velocity per sample from the vertices' motion since the last frame.
static void update_colliders(Scene* s, GRun* r, int terrain, float frame_dt) {
    for (int k = 0; k < r->ncols; k++) r->cols[k].seen = false;
    // rigid shapes are made once at half the cell; deforming ones every frame at the cell (the grid's own resolution)
    float cell = gd_cell(r->dom) * 0.5f, dcell = gd_cell(r->dom);
    int frame = s->frame_current;
    for (int i = 0; i < s->object_count; i++) {
        if (!is_collider(s, i, terrain)) continue;
        GColl* c = NULL;
        for (int k = 0; k < r->ncols; k++)
            if (r->cols[k].object == i) c = &r->cols[k];
        if (!c) {
            if (r->ncols >= GRAN_MAX_COLLIDERS) continue;
            c = &r->cols[r->ncols++];
            memset(c, 0, sizeof *c);
            c->object = i;
            c->prev_frame = NO_FRAME;
        }
        c->seen = true;
        const Object* o = &s->objects[i];
        const Mesh* em = object_eval_mesh(s, o);
        if (!em || em->tri_count < 1) {
            c->seen = false;
            continue;
        }
        mat4 w = object_matrix(o);
        const Mesh* base = o->mesh >= 0 ? &s->meshes[o->mesh] : NULL;
        bool deforming = em != base;
        int nv = (int)em->rvert_count;
        if (deforming) {
            float* pos = malloc(sizeof(float) * 3 * (size_t)nv);
            float* vel = malloc(sizeof(float) * 3 * (size_t)nv);
            if (!pos || !vel) {
                free(pos);
                free(vel);
                c->seen = false;
                continue;
            }
            for (int v = 0; v < nv; v++) {
                vec3 p = mat4_mul_point(w, v3(em->rverts[v].pos[0], em->rverts[v].pos[1], em->rverts[v].pos[2]));
                memcpy(pos + v * 3, &p, sizeof p);
            }
            bool cont = c->prev && c->prev_n == nv && c->prev_frame == frame - 1;
            for (int v = 0; v < nv * 3; v++) vel[v] = cont ? (pos[v] - c->prev[v]) / frame_dt : 0.0f;
            granular_collider_build(&c->c, (const vec3*)pos, (const vec3*)vel, nv, em->rindices, (int)em->tri_count, dcell, 3);
            c->c.world0 = c->c.world1 = mat4_identity();
            free(c->prev);
            c->prev = pos;
            c->prev_n = nv;
            free(vel);
            c->deforming = true;
        } else {
            // rigid: the shape in the object's frame with the scale applied (distances in meters), the motion in the
            // matrices
            vec3 loc, scl;
            mat4 rot;
            mat4_decompose(w, &loc, &rot, &scl);
            mat4 rt = mat4_mul(mat4_translate(loc), rot);
            uint64_t key = fnv(1469598103934665603ull, &em->revision, sizeof em->revision);
            key = fnv(key, &scl, sizeof scl);
            key = fnv(key, &cell, sizeof cell);
            key = fnv(key, &nv, sizeof nv);
            if (key != c->key || !c->c.sdf || c->deforming) {
                vec3* pos = malloc(sizeof(vec3) * (size_t)nv);
                if (!pos) {
                    c->seen = false;
                    continue;
                }
                for (int v = 0; v < nv; v++)
                    pos[v] = v3(em->rverts[v].pos[0] * scl.x, em->rverts[v].pos[1] * scl.y, em->rverts[v].pos[2] * scl.z);
                granular_collider_build(&c->c, pos, NULL, nv, em->rindices, (int)em->tri_count, cell, 3);
                free(pos);
                c->key = key;
                c->deforming = false;
                free(c->prev);
                c->prev = NULL;
            }
            c->c.world1 = rt;
            c->c.world0 = c->prev_frame == frame - 1 ? c->prev_m : rt;
            c->prev_m = rt;
        }
        c->prev_frame = frame;
        c->c.friction = collider_friction(o);
        c->c.thickness = 0.25f * gd_cell(r->dom);
        c->c.object = i;
        // two-way: a dynamic rigid body (not animated) gets the grains' push back (rigid_body_add_force)
        c->c.feedback = o->rigid.type == RB_ACTIVE && o->rigid.enabled && !o->rigid.kinematic;
    }
    // the ones that left
    int w = 0;
    for (int k = 0; k < r->ncols; k++) {
        if (!r->cols[k].seen) {
            granular_collider_free(&r->cols[k].c);
            free(r->cols[k].prev);
            continue;
        }
        r->cols[w++] = r->cols[k];
    }
    r->ncols = w;
    const GranularCollider* list[GRAN_MAX_COLLIDERS];
    int n = 0;
    for (int k = 0; k < r->ncols; k++)
        if (r->cols[k].c.sdf) list[n++] = &r->cols[k].c;
    gd_set_colliders(r->dom, list, n);
}

// Force fields as a coarse acceleration grid over the terrain (a cell per tile, 8 levels up to 4 m above the surface)
static void update_fields(Scene* s, GRun* r) {
    bool any = false;
    for (int i = 0; i < s->object_count && !any; i++) any = s->objects[i].field.type != FIELD_NONE && s->objects[i].visible;
    if (!any) {
        gd_set_fields(r->dom, NULL, 0, 0, 0, v3(0, 0, 0), 1.0f);
        return;
    }
    phys_world_build(&r->fields, s, (float)s->frame_current, PHYS_WORLD_FIELDS);
    GranularDomain* d = r->dom;
    float cell = gd_cell(d) * GRAN_TILE;
    int fx = gd_tiles_x(d), fy = gd_tiles_y(d), fz = 8;
    vec3 o = gd_origin(d);
    float hmax = -FLT_MAX;
    const float* h = gd_heights(d);
    for (int c = 0; c < gd_nx(d) * gd_ny(d); c++) hmax = fmaxf(hmax, h[c]);
    float zc = (hmax + 4.0f - o.z) / (float)fz;
    float* acc = realloc(r->field_acc, sizeof(float) * 3 * (size_t)fx * fy * fz);
    if (!acc) return;
    r->field_acc = acc;
    PhysWeights wts;
    phys_weights_defaults(&wts);
    wts.gravity = 0.0f; // gravity goes in on its own
    for (int k = 0; k < fz; k++)
        for (int j = 0; j < fy; j++)
            for (int i = 0; i < fx; i++) {
                vec3 p = v3(o.x + ((float)i + 0.5f) * cell, o.y + ((float)j + 0.5f) * cell, o.z + ((float)k + 0.5f) * zc);
                vec3 f = phys_world_force(&r->fields, &wts, p, v3(0, 0, 0), gd_spacing(d), 0.0f, 0, s->frame_current);
                size_t q = (((size_t)k * fy + j) * fx + i) * 3;
                acc[q] = f.x, acc[q + 1] = f.y, acc[q + 2] = f.z;
            }
    vec3 fo = v3(o.x + 0.5f * cell, o.y + 0.5f * cell, o.z + 0.5f * zc);
    // the grid is sampled by its nearest cell with a cubic cell: use the tile size; z levels get the same cell size
    gd_set_fields(d, acc, fx, fy, fz, v3(fo.x - 0.5f * cell, fo.y - 0.5f * cell, fo.z - 0.5f * zc), fminf(cell, zc));
}

// ---------------------------------------------------------------------------
// Output: the terrain mesh, the attribute image
// ---------------------------------------------------------------------------

static void current_view(GRun* r, const float** heights, const uint8_t** attrs, const float** grains, int* ngrains) {
    if (r->shown_block &&
        gd_display_parse(r->shown_block, r->shown_bytes, gd_nx(r->dom), gd_ny(r->dom), heights, attrs, grains, ngrains))
        return;
    *heights = gd_heights(r->dom);
    *attrs = gd_attrs(r->dom);
    *ngrains = gd_grains(r->dom, grains);
}

static void map_vertices(Scene* s, GRun* r, int object, const Mesh* m) {
    uint64_t key = fnv(r->build_key, &m->revision, sizeof m->revision);
    key = fnv(key, &m->vert_count, sizeof m->vert_count);
    if (key == r->map_key && r->vuv && r->nverts == (int)m->vert_count) return;
    free(r->vuv);
    free(r->vdisp);
    r->nverts = (int)m->vert_count;
    r->vuv = malloc(sizeof(float) * 2 * (size_t)r->nverts);
    r->vdisp = calloc((size_t)r->nverts, sizeof(float));
    if (!r->vuv || !r->vdisp) {
        r->nverts = 0;
        return;
    }
    mat4 w = r->build_w, inv; // the frame the domain was built in: the deformed copy follows the terrain moved since
    if (!mat4_inverse(w, &inv)) inv = mat4_identity();
    r->ldir = mat4_mul_dir(inv, v3(0, 0, 1));
    vec3 o = gd_origin(r->dom);
    float cell = gd_cell(r->dom);
    for (int v = 0; v < r->nverts; v++) {
        vec3 p = mat4_mul_point(w, m->co[v]);
        r->vuv[v * 2] = (p.x - o.x) / cell - 0.5f;
        r->vuv[v * 2 + 1] = (p.y - o.y) / cell - 0.5f;
    }
    r->map_key = key;
    for (int v = 0; v < r->nverts; v++) r->vdisp[v] = NAN; // every vertex is written the first time
}

static float sample_grid(const float* g, int nx, int ny, float u, float v) {
    float fu = floorf(u), fv = floorf(v);
    int i = (int)fu, j = (int)fv;
    float tu = u - fu, tv = v - fv;
    int i0 = i < 0 ? 0 : (i >= nx ? nx - 1 : i), i1 = i + 1 < 0 ? 0 : (i + 1 >= nx ? nx - 1 : i + 1);
    int j0 = j < 0 ? 0 : (j >= ny ? ny - 1 : j), j1 = j + 1 < 0 ? 0 : (j + 1 >= ny ? ny - 1 : j + 1);
    return (g[j0 * nx + i0] * (1 - tu) + g[j0 * nx + i1] * tu) * (1 - tv) + (g[j1 * nx + i0] * (1 - tu) + g[j1 * nx + i1] * tu) * tv;
}

// The terrain mesh's deformed copy: each vertex moved along world z by the surface minus the rest (only the ones that
// changed are updated: mesh_update_positions_verts)
static bool deform_terrain(Scene* s, GRun* r, int object) {
    Object* o = &s->objects[object];
    if (o->mesh < 0) return false;
    Mesh* m = &s->meshes[o->mesh];
    if (mods_object_uses_stack(s, object, false)) { // the stack makes other geometry: left as it is
        if (!r->stack_warned) fprintf(stderr, "[Tlender] terreno: %s tem modificadores que geram geometria; a malha não é deformada\n", o->name);
        r->stack_warned = true;
        return false;
    }
    if (m->deform_on && m->deformed && m->deform_arm >= 0) return false; // an armature deforms it: leave it
    map_vertices(s, r, object, m);
    if (!r->nverts || !scene_deformed_topology(m)) return false;
    Mesh* d = m->deformed;
    bool fresh = !m->deform_on;
    m->deform_on = true;
    m->deform_arm = -1;
    m->deform_sk = false;
    m->deform_pending = false;
    const float *h, *gr;
    const uint8_t* at;
    int ng;
    current_view(r, &h, &at, &gr, &ng);
    const float* rest = gd_rest(r->dom);
    int nx = gd_nx(r->dom), ny = gd_ny(r->dom);
    uint32_t* changed = malloc(sizeof(uint32_t) * (size_t)r->nverts);
    uint32_t nch = 0;
    for (int v = 0; v < r->nverts; v++) {
        float u = r->vuv[v * 2], w = r->vuv[v * 2 + 1];
        float dz = sample_grid(h, nx, ny, u, w) - sample_grid(rest, nx, ny, u, w);
        if (!fresh && dz == r->vdisp[v]) continue;
        r->vdisp[v] = dz;
        d->co[v] = v3_add(m->co[v], v3_scale(r->ldir, dz));
        if (changed) changed[nch++] = (uint32_t)v;
    }
    if (nch || fresh) {
        if (changed && !fresh) mesh_update_positions_verts(d, changed, nch);
        else mesh_update_positions(d);
        m->deform_serial++;
    }
    free(changed);
    return nch || fresh;
}

static uint8_t* attr_provider(const char* key, int* width, int* height, char* err, size_t err_cap) {
    Scene* s = g_last_scene;
    char name[128];
    const char* a = key + 9; // "granular:"
    const char* b = strrchr(a, ':');
    size_t n = b ? (size_t)(b - a) : strlen(a);
    if (n >= sizeof name) n = sizeof name - 1;
    memcpy(name, a, n);
    name[n] = 0;
    GRun* r = NULL;
    if (s)
        for (int i = 0; i < s->object_count && !r; i++)
            if (strcmp(s->objects[i].name, name) == 0) {
                GranularSettings* gs = granular_terrain_settings(s, i);
                r = gs ? run_find(s, gs->uid) : NULL;
            }
    if (!r || !r->dom) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("terreno sem simulação"));
        return NULL;
    }
    const float *h, *gr;
    const uint8_t* at;
    int ng;
    current_view(r, &h, &at, &gr, &ng);
    int nx = gd_nx(r->dom), ny = gd_ny(r->dom);
    uint8_t* px = malloc((size_t)nx * ny * 4);
    if (!px) return NULL;
    for (int j = 0; j < ny; j++) memcpy(px + (size_t)(ny - 1 - j) * nx * 4, at + (size_t)j * nx * 4, (size_t)nx * 4); // top row first
    *width = nx;
    *height = ny;
    return px;
}

static bool publish_attrs(Scene* s, GRun* r, int object) {
    static bool registered;
    if (!registered) {
        image_set_key_provider("granular:", attr_provider);
        registered = true;
    }
    const float *h, *gr;
    const uint8_t* at;
    int ng;
    current_view(r, &h, &at, &gr, &ng);
    size_t n = (size_t)gd_nx(r->dom) * gd_ny(r->dom) * 4;
    if (r->last_attrs && r->last_attrs_n == n && memcmp(r->last_attrs, at, n) == 0) return false;
    if (r->last_attrs_n != n) { // a domain built again (the terrain scaled) has another size: the old copy was overrun
        free(r->last_attrs);
        r->last_attrs = malloc(n);
        r->last_attrs_n = r->last_attrs ? n : 0;
    }
    if (r->last_attrs) memcpy(r->last_attrs, at, n);
    char key[160];
    granular_attr_key(s, object, key, sizeof key);
    image_cache_reload_prefix(key);
    return true;
}

// The terrain's named point attributes (mesh_attr.h) for the shaders, in the mesh the terrain shows (the deformed
// copy): "wetness" and "disturbance" 0..1, "depth" how far the surface went down (m, < 0 a mound) and "age" the seconds
// since the column was last touched (1e6: never, or longer than the attribute image's 10 s of memory)
static void write_vertex_attrs(Scene* s, GRun* r, int object) {
    Object* o = &s->objects[object];
    if (o->mesh < 0) return;
    Mesh* m = &s->meshes[o->mesh];
    Mesh* d = m->deform_on ? m->deformed : NULL;
    if (!d || d->vert_count != m->vert_count || r->nverts != (int)d->vert_count || !r->vuv) return;
    float* wet = mesh_attr_ensure(d, "wetness", MESH_ATTR_POINT, 1, false);
    float* dis = mesh_attr_ensure(d, "disturbance", MESH_ATTR_POINT, 1, false);
    float* dep = mesh_attr_ensure(d, "depth", MESH_ATTR_POINT, 1, false);
    float* age = mesh_attr_ensure(d, "age", MESH_ATTR_POINT, 1, false);
    if (!wet || !dis || !dep || !age) return;
    const float *h, *gr;
    const uint8_t* at;
    int ng;
    current_view(r, &h, &at, &gr, &ng);
    const float* rest = gd_rest(r->dom);
    int nx = gd_nx(r->dom), ny = gd_ny(r->dom);
    float fdt = 1.0f / (s->fps > 0.0f ? s->fps : 24.0f);
    float fade = ceilf(255.0f * fdt / 10.0f); // update_attrs: the age channel is 255 when touched, 254 - k fade k frames on
    for (int v = 0; v < r->nverts; v++) {
        float u = r->vuv[v * 2], w = r->vuv[v * 2 + 1];
        dep[v] = sample_grid(rest, nx, ny, u, w) - sample_grid(h, nx, ny, u, w);
        float fu = floorf(u), fw = floorf(w), tu = u - fu, tw = w - fw;
        int i0 = (int)fu, j0 = (int)fw;
        float dsum = 0.0f, wsum = 0.0f;
        for (int q = 0; q < 4; q++) { // bilinear over the 8-bit image (clamped at the edges)
            int i = i0 + (q & 1), j = j0 + (q >> 1);
            i = i < 0 ? 0 : (i >= nx ? nx - 1 : i);
            j = j < 0 ? 0 : (j >= ny ? ny - 1 : j);
            float k = ((q & 1) ? tu : 1.0f - tu) * ((q >> 1) ? tw : 1.0f - tw);
            const uint8_t* a = at + ((size_t)j * nx + i) * 4;
            dsum += k * (float)a[0];
            wsum += k * (float)a[3];
        }
        dis[v] = dsum / 255.0f;
        wet[v] = wsum / 255.0f;
        int ci = (int)floorf(u + 0.5f), cj = (int)floorf(w + 0.5f); // the nearest column's age
        ci = ci < 0 ? 0 : (ci >= nx ? nx - 1 : ci);
        cj = cj < 0 ? 0 : (cj >= ny ? ny - 1 : cj);
        int b = at[((size_t)cj * nx + ci) * 4 + 2];
        age[v] = b == 255 ? 0.0f : (b == 0 ? 1e6f : floorf(((float)(254 - b)) / fade + 0.5f) * fdt); // frames -> s
    }
    mesh_attr_changed(d, "wetness");
    mesh_attr_changed(d, "disturbance");
    mesh_attr_changed(d, "depth");
    mesh_attr_changed(d, "age");
}

// ---------------------------------------------------------------------------
// Frames, the cache and the bake
// ---------------------------------------------------------------------------

static size_t frame_budget(const GRun* r, const GranularSettings* gs) {
    (void)r;
    double mb = gs->cache_mb > 1.0f ? gs->cache_mb : 1.0;
    return (size_t)(mb * 1048576.0);
}

// Drops every other checkpoint (from the second one on) when the cache is over its budget
static void cache_trim(GRun* r, size_t budget) {
    while (r->bytes > budget && r->ckpt_every < (1 << 20)) {
        r->ckpt_every *= 2;
        for (int k = 1; k < r->nframes; k++)
            if (r->frames[k].full && k % r->ckpt_every) {
                r->bytes -= r->frames[k].full_bytes;
                free(r->frames[k].full);
                r->frames[k].full = NULL;
            }
        if (r->ckpt_every > r->nframes) break;
    }
}

static void cache_store(GRun* r, const GranularSettings* gs, int frame) {
    int k = frame - r->fs;
    if (k < 0 || k >= r->nframes) return;
    GFrame* f = &r->frames[k];
    size_t budget = frame_budget(r, gs);
    if (!f->disp) {
        size_t b = 0;
        void* d = gd_pack_display(r->dom, &b);
        if (d && r->bytes + b <= budget) {
            f->disp = d;
            f->disp_bytes = b;
            r->bytes += b;
        } else {
            free(d);
        }
    }
    // full states (restorable; with the GPU a read back of every particle) only every ckpt_every frames: as many as
    // half the budget holds over the range (a power of two, so trimming keeps the same frames)
    double est = (double)gd_particle_count(r->dom) * GKP_FLOATS * sizeof(float) + (double)gd_nx(r->dom) * gd_ny(r->dom) * 24.0;
    while ((double)r->nframes / r->ckpt_every * est > 0.5 * (double)budget && r->ckpt_every < (1 << 20)) r->ckpt_every *= 2;
    if (!f->full && k % r->ckpt_every == 0) {
        size_t b = 0;
        void* p = gd_pack(r->dom, &b);
        if (p) {
            f->full = p;
            f->full_bytes = b;
            r->bytes += b;
            cache_trim(r, budget);
        }
    }
}

// The bake's display block of a frame (memory, or the file of the disk bake; *owned: the caller frees it)
static void* bake_block(GRun* r, int frame, size_t* bytes, bool* owned) {
    int k = frame - r->fs;
    *owned = false;
    if (k < 0 || k > r->fe - r->fs) return NULL;
    if (!r->bake_disk) {
        *bytes = r->bake ? r->bake[k].disp_bytes : 0;
        return r->bake ? r->bake[k].disp : NULL;
    }
    char path[1200];
    snprintf(path, sizeof path, "%s/%06d.tlgr", r->bake_dir, frame);
    size_t n = 0;
    char* data = read_file(path, &n);
    if (!data) return NULL;
    *bytes = n;
    *owned = true;
    return data;
}

static void set_shown(GRun* r, void* block, size_t bytes, bool owned, int frame) {
    shown_release(r);
    r->shown_block = block;
    r->shown_bytes = bytes;
    r->shown_owned = owned;
    r->shown_frame = frame;
}

// The domain at the run's start (the rest), or rebuilt when the terrain changed; the cache follows the settings
static bool run_prepare(Scene* s, GRun* r, int object, GranularSettings* gs) {
    uint64_t bk = build_key_of(s, object, gs, true), bkl = build_key_of(s, object, gs, false);
    int fs = gs->frame_start, fe = gs->frame_end < gs->frame_start ? gs->frame_start : gs->frame_end;
    // a baked terrain moved keeps its bake (its data in the terrain's space); one being moved is built again after
    bool rebuild = !r->dom || (r->baked ? bkl != r->build_key_local : bk != r->build_key);
    if (r->dom && sim_interactive()) rebuild = false;
    if (rebuild) {
        shown_release(r);
        gd_free(r->dom);
        r->build_w = object_matrix(&s->objects[object]);
        r->dom = build_domain(s, object, gs);
        r->build_key = bk;
        r->build_key_local = bkl;
        r->sim_key = 0;
        r->map_key = 0;
        cache_clear(r);
        if (r->baked && r->bake_disk == false) frames_free(r->bake, r->fe - r->fs + 1);
        r->bake = NULL;
        r->baked = false;
        if (!r->dom) return false;
    }
    r->object = object;
    uint64_t sk = granular_settings_hash(gs);
    // colliders that don't move by themselves, moved by hand: simulated again (an animated one's motion is in the frames)
    for (int i = 0; i < s->object_count; i++) {
        if (!is_collider(s, i, object)) continue;
        const Object* o = &s->objects[i];
        bool animated = o->parent >= 0 || o->rigid.type != RB_NONE;
        for (int l = 0; l < TL_MAX_ANIM_LAYERS && !animated; l++) animated = o->layer_action[l] >= 0;
        animated = animated || nla_object_has(s, i); // NLA strips
        if (animated) continue;
        sk = fnv(sk, &i, sizeof i);
        sk = fnv(sk, &o->loc, sizeof o->loc), sk = fnv(sk, &o->rot, sizeof o->rot), sk = fnv(sk, &o->scale, sizeof o->scale);
    }
    if (sk != r->sim_key || fs != r->fs || fe != r->fe || !r->frames) {
        if (r->baked && (fs != r->fs || fe != r->fe)) { // the bake's range changed: it no longer fits
            if (!r->bake_disk) frames_free(r->bake, r->fe - r->fs + 1);
            r->bake = NULL;
            r->baked = false;
        }
        shown_release(r);
        cache_clear(r);
        r->fs = fs;
        r->fe = fe;
        r->nframes = fe - fs + 1;
        r->frames = calloc((size_t)r->nframes, sizeof(GFrame));
        r->sim_key = sk;
        gd_set_settings(r->dom, gs);
        gd_reset(r->dom);
        r->live_frame = NO_FRAME;
        if (!r->frames) return false;
    }
    gd_set_settings(r->dom, gs);
    gd_set_use_gpu(r->dom, gs->device == GRAN_DEVICE_AUTO);
    gd_set_gravity(r->dom, s->use_gravity ? s->gravity : v3(0, 0, 0));
    if (!r->bake_checked && !r->baked) { // a disk bake from an earlier session, next to the file
        r->bake_checked = true;
        char dir[1024], path[1200];
        if (bake_dir_of(s, object, dir, sizeof dir)) {
            snprintf(path, sizeof path, "%s/%06d.tlgr", dir, r->fs);
            FILE* f = tl_fopen(path, "rb");
            if (f) {
                fclose(f);
                snprintf(r->bake_dir, sizeof r->bake_dir, "%s", dir);
                r->bake_disk = true;
                r->baked = true;
            }
        }
    }
    return true;
}

static void restore_initial(GRun* r) {
    gd_reset(r->dom);
    r->live_frame = r->fs;
}

// The newest restorable state at or before frame (the live one, a checkpoint, the start); returns its frame
static int restore_before(GRun* r, int frame) {
    if (r->live_frame != NO_FRAME && r->live_frame <= frame && r->live_frame >= r->fs) {
        int best = r->live_frame;
        for (int k = frame - r->fs; k > best - r->fs && k >= 0; k--)
            if (k < r->nframes && r->frames[k].full) {
                if (gd_unpack(r->dom, r->frames[k].full, r->frames[k].full_bytes)) {
                    r->live_frame = r->fs + k;
                    return r->live_frame;
                }
            }
        return best;
    }
    for (int k = frame - r->fs; k >= 0; k--)
        if (k < r->nframes && r->frames[k].full && gd_unpack(r->dom, r->frames[k].full, r->frames[k].full_bytes)) {
            r->live_frame = r->fs + k;
            return r->live_frame;
        }
    restore_initial(r);
    return r->fs;
}

// One frame from live_frame to live_frame + 1 with the scene as it is now (the colliders at this frame)
// Two-way coupling: the grains' push on each dynamic rigid collider of the frame goes to the rigid solver (it acts in
// its next step). The API takes forces at points: the force at the point that gives the torque across it, plus a
// couple for the twist along it.
static void push_back_rigid(Scene* s, GRun* r) {
    for (int k = 0; k < r->ncols; k++) {
        const GColl* c = &r->cols[k];
        if (!c->c.feedback || c->object < 0 || c->object >= s->object_count) continue;
        mat4 w = object_matrix(&s->objects[c->object]);
        vec3 o = v3(w.m[12], w.m[13], w.m[14]);
        vec3 f, t;
        if (!gd_collider_force(r->dom, c->object, o, &f, &t)) continue;
        float ff = v3_dot(f, f);
        vec3 twist = t;
        if (ff > 1e-12f) {
            rigid_body_add_force(s, c->object, f, v3_add(o, v3_scale(v3_cross(f, t), 1.0f / ff)));
            twist = v3_scale(f, v3_dot(t, f) / ff);
        }
        float tl = v3_len(twist);
        if (tl < 1e-6f) continue;
        vec3 n = v3_scale(twist, 1.0f / tl);
        vec3 a = fabsf(n.x) < 0.9f ? v3_norm(v3_cross(n, v3(1, 0, 0))) : v3_norm(v3_cross(n, v3(0, 1, 0)));
        a = v3_scale(a, 0.5f);
        vec3 pf = v3_scale(v3_cross(n, a), tl / (2.0f * v3_dot(a, a))); // 2 a x pf = twist
        rigid_body_add_force(s, c->object, pf, v3_add(o, a));
        rigid_body_add_force(s, c->object, v3_scale(pf, -1.0f), v3_sub(o, a));
    }
}

static void step_one(Scene* s, GRun* r, int object, const GranularSettings* gs) {
    float fdt = 1.0f / (s->fps > 0.0f ? s->fps : 24.0f);
    double t0 = tl_time_seconds();
    update_colliders(s, r, object, fdt);
    double t1 = tl_time_seconds();
    update_fields(s, r);
    gd_step_frame(r->dom, fdt, &r->last);
    push_back_rigid(s, r);
    double t2 = tl_time_seconds();
    r->live_frame++;
    cache_store(r, gs, r->live_frame);
    double t3 = tl_time_seconds();
    r->ms = (t3 - t0) * 1000.0;
    static int profile = -1;
    if (profile < 0) profile = getenv("TLENDER_GRAN_PROFILE") != NULL;
    if (profile)
        printf("    cena: colisores %.2f ms, passo %.2f ms, cache %.2f ms\n", (t1 - t0) * 1e3, (t2 - t1) * 1e3, (t3 - t2) * 1e3);
}

int granular_catch_up(Scene* s, int frame) {
    if (g_busy) return 0;
    int mods[64], n = terrain_mods(s, mods, 64);
    int from = frame;
    for (int k = 0; k < n; k++) {
        Modifier* md = &s->mods.items[mods[k]];
        GranularSettings* gs = &md->granular;
        GRun* r = run_get(s, gs->uid);
        if (!r || !run_prepare(s, r, md->object, gs) || r->baked) continue;
        int f = frame > r->fe ? r->fe : frame;
        if (f <= r->fs) continue;
        int kf = f - r->fs;
        if (r->frames[kf].disp) continue; // shown from the cache
        int at = restore_before(r, f - 1);
        if (at + 1 < from) from = at + 1;
    }
    if (from >= frame) return 0;
    int count = 0;
    g_busy = true;
    for (int k = from; k < frame; k++, count++) {
        s->frame_current = k;
        anim_evaluate_scene(s, (float)k);
        scene_update_world(s);
        scene_evaluate(s, -1);
    }
    g_busy = false;
    s->frame_current = frame;
    return count;
}

// The scene at frame: the run steps, restores or shows a cached / baked frame
static void run_evaluate(Scene* s, GRun* r, int object, GranularSettings* gs) {
    int f = s->frame_current;
    if (f > r->fe) f = r->fe;
    if (r->baked) {
        size_t b = 0;
        bool owned = false;
        void* blk = f >= r->fs ? bake_block(r, f, &b, &owned) : NULL;
        if (blk) set_shown(r, blk, b, owned, f);
        else {
            shown_release(r);
            restore_initial(r);
        }
        return;
    }
    if (f <= r->fs) {
        shown_release(r);
        restore_initial(r);
        r->shown_frame = r->fs;
        cache_store(r, gs, r->fs);
        return;
    }
    if (r->live_frame == f) {
        shown_release(r);
        r->shown_frame = f;
        return;
    }
    int kf = f - r->fs;
    if (r->live_frame == f - 1) {
        shown_release(r);
        step_one(s, r, object, gs);
        r->shown_frame = f;
        return;
    }
    if (r->frames[kf].disp) { // a cached frame: shown, the live state stays where it is
        set_shown(r, r->frames[kf].disp, r->frames[kf].disp_bytes, false, f);
        if (r->frames[kf].full) {
            gd_unpack(r->dom, r->frames[kf].full, r->frames[kf].full_bytes);
            r->live_frame = f;
            shown_release(r);
            r->shown_frame = f;
        }
        return;
    }
    if (g_busy) { // inside a catch up: what we have
        int at = restore_before(r, f - 1);
        while (at < f - 1) { // no scene for the frames between (they are being evaluated around us): step with this one
            step_one(s, r, object, gs);
            at++;
        }
        shown_release(r);
        step_one(s, r, object, gs);
        r->shown_frame = f;
        return;
    }
    if (sim_deferred()) { // the app: the newest cached frame before it meanwhile, sim_background_tick steps the rest
        for (int k = kf - 1; k >= 0; k--)
            if (r->frames[k].disp) {
                set_shown(r, r->frames[k].disp, r->frames[k].disp_bytes, false, r->fs + k);
                return;
            }
        shown_release(r);
        r->shown_frame = r->live_frame;
        return;
    }
    // a jump nobody caught up: evaluate the frames between, as by playing (granular_catch_up), then this one
    int keep = s->frame_current;
    granular_catch_up(s, f);
    s->frame_current = keep;
    if (r->live_frame == f - 1) {
        shown_release(r);
        step_one(s, r, object, gs);
    } else if (r->live_frame != f) {
        restore_before(r, f - 1);
        while (r->live_frame < f) step_one(s, r, object, gs);
    }
    shown_release(r);
    r->shown_frame = f;
}

static void granular_evaluate(Scene* s) {
    g_last_scene = s;
    int mods[64], n = terrain_mods(s, mods, 64);
    GScene* gsc = scene_get(s, n > 0);
    if (gsc)
        for (int i = 0; i < gsc->count; i++) gsc->runs[i].seen = false;
    for (int k = 0; k < n; k++) {
        Modifier* md = &s->mods.items[mods[k]];
        GranularSettings* gs = &md->granular;
        GRun* r = run_get(s, gs->uid);
        if (!r) continue;
        r->seen = true;
        if (!(md->flags & MODF_VIEWPORT)) continue;
        if (sim_interactive() && r->dom) continue; // being moved: the frame it has, in the terrain's space (stepped after)
        if (!run_prepare(s, r, md->object, gs)) continue;
        run_evaluate(s, r, md->object, gs);
        if (sim_ticking()) continue; // a frame before the shown one (sim_background_tick): its mesh isn't drawn
        bool moved = deform_terrain(s, r, md->object);
        bool marked = publish_attrs(s, r, md->object);
        Mesh* tm = s->objects[md->object].mesh >= 0 ? &s->meshes[s->objects[md->object].mesh] : NULL;
        if (moved || marked || (tm && tm->deformed && !mesh_attr_find(tm->deformed, "depth")))
            write_vertex_attrs(s, r, md->object);
    }
    // runtimes whose modifier is gone
    gsc = scene_get(s, false);
    if (gsc)
        for (int i = 0; i < gsc->count;) {
            if (!gsc->runs[i].seen) {
                run_free(&gsc->runs[i]);
                gsc->runs[i] = gsc->runs[--gsc->count];
            } else {
                i++;
            }
        }
}

static void eval_scene_at(Scene* s, int frame) {
    s->frame_current = frame;
    anim_evaluate_scene(s, (float)frame);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

bool granular_bake(Scene* s, int object, int task_id, char* err, int cap) {
    GranularSettings* gs = granular_terrain_settings(s, object);
    if (!gs) {
        if (err && cap) snprintf(err, (size_t)cap, "%s", TR("O objeto não tem um terreno deformável"));
        return false;
    }
    GRun* r = run_get(s, gs->uid);
    if (!r || !run_prepare(s, r, object, gs)) {
        if (err && cap) snprintf(err, (size_t)cap, "%s", TR("Sem memória para o terreno"));
        return false;
    }
    granular_free_bake(s, object);
    int keep = s->frame_current;
    int n = r->fe - r->fs + 1;
    // disk next to the file when it has one, memory otherwise
    r->bake_disk = bake_dir_of(s, object, r->bake_dir, sizeof r->bake_dir) && make_dirs(r->bake_dir);
    if (!r->bake_disk) {
        r->bake = calloc((size_t)n, sizeof(GFrame));
        if (!r->bake) {
            if (err && cap) snprintf(err, (size_t)cap, "%s", TR("Sem memória para o bake"));
            return false;
        }
    }
    cache_clear(r);
    r->frames = calloc((size_t)n, sizeof(GFrame));
    r->nframes = n;
    restore_initial(r);
    bool ok = true;
    for (int f = r->fs; f <= r->fe && ok; f++) {
        if (task_id && task_cancel_requested(task_id)) {
            ok = false;
            if (err && cap) snprintf(err, (size_t)cap, "%s", TR("Bake cancelado"));
            break;
        }
        eval_scene_at(s, f);
        size_t b = 0;
        void* blk = gd_pack_display(r->dom, &b);
        if (!blk) {
            ok = false;
            break;
        }
        if (r->bake_disk) {
            char path[1200];
            snprintf(path, sizeof path, "%s/%06d.tlgr", r->bake_dir, f);
            ok = write_file(path, blk, b);
            free(blk);
        } else {
            r->bake[f - r->fs].disp = blk;
            r->bake[f - r->fs].disp_bytes = b;
        }
        if (task_id) task_set_progress(task_id, (float)(f - r->fs + 1) / (float)n);
        task_step((float)(f - r->fs + 1) / (float)n); // the pump redraws (a blocking bake)
    }
    if (!ok) {
        granular_free_bake(s, object);
        if (err && cap && !err[0]) snprintf(err, (size_t)cap, "%s", TR("Falha ao gravar o bake"));
    } else {
        r->baked = true;
    }
    eval_scene_at(s, keep);
    return ok;
}

void granular_free_bake(Scene* s, int object) {
    GranularSettings* gs = granular_terrain_settings(s, object);
    GRun* r = gs ? run_find(s, gs->uid) : NULL;
    if (!r) return;
    shown_release(r);
    if (!r->bake_disk) frames_free(r->bake, r->fe - r->fs + 1);
    else if (r->bake_dir[0]) {
        for (int f = r->fs; f <= r->fe; f++) {
            char path[1200];
            snprintf(path, sizeof path, "%s/%06d.tlgr", r->bake_dir, f);
            tl_remove_file(path);
        }
    }
    r->bake = NULL;
    r->baked = false;
    r->bake_disk = false;
    r->live_frame = NO_FRAME;
}

void granular_reset(Scene* s, int object) {
    GScene* gsc = scene_get(s, false);
    if (!gsc) return;
    for (int i = 0; i < gsc->count; i++) {
        GRun* r = &gsc->runs[i];
        if (object >= 0 && r->object != object) continue;
        shown_release(r);
        cache_clear(r);
        r->frames = r->nframes ? NULL : NULL;
        r->sim_key = 0; // run_prepare makes the frames again
        r->live_frame = NO_FRAME;
    }
}

// ---------------------------------------------------------------------------
// Grains for the viewport and the render
// ---------------------------------------------------------------------------

int granular_display_grains(Scene* s, float** out, float** color, int max) {
    *out = NULL;
    if (color) *color = NULL;
    GScene* gsc = scene_get(s, false);
    if (!gsc) return 0;
    int total = 0;
    for (int i = 0; i < gsc->count; i++) {
        GRun* r = &gsc->runs[i];
        if (!r->dom) continue;
        const float *h, *g;
        const uint8_t* a;
        int ng;
        current_view(r, &h, &a, &g, &ng);
        total += ng;
    }
    if (!total) return 0;
    int step = total > max && max > 0 ? (total + max - 1) / max : 1;
    int cap = total / step + gsc->count + 1;
    float* o = malloc(sizeof(float) * 4 * (size_t)cap);
    float* c = color ? malloc(sizeof(float) * 4 * (size_t)cap) : NULL;
    if (!o || (color && !c)) {
        free(o);
        free(c);
        return 0;
    }
    int n = 0;
    for (int i = 0; i < gsc->count; i++) {
        GRun* r = &gsc->runs[i];
        if (!r->dom) continue;
        GranularSettings* gs = granular_terrain_settings(s, r->object);
        if (!gs) continue;
        int mi = mod_of_object(s, r->object);
        if (mi < 0 || !(s->mods.items[mi].flags & MODF_VIEWPORT) || !s->objects[r->object].visible) continue;
        const float *h, *g;
        const uint8_t* a;
        int ng;
        current_view(r, &h, &a, &g, &ng);
        mat4 xf = grains_xf(s, r);
        for (int k = 0; k < ng && n < cap; k += step) {
            memcpy(o + (size_t)n * 4, g + (size_t)k * 4, sizeof(float) * 4);
            vec3 wp = mat4_mul_point(xf, v3(g[(size_t)k * 4], g[(size_t)k * 4 + 1], g[(size_t)k * 4 + 2]));
            o[(size_t)n * 4] = wp.x, o[(size_t)n * 4 + 1] = wp.y, o[(size_t)n * 4 + 2] = wp.z;
            if (c) {
                // a little variation per grain (its position's hash)
                uint32_t hb;
                memcpy(&hb, &g[(size_t)k * 4], 4);
                hb = hb * 2654435761u ^ (hb >> 13);
                float v = 0.85f + 0.3f * (float)((hb >> 8) & 255) / 255.0f;
                c[n * 4] = gs->color[0] * v, c[n * 4 + 1] = gs->color[1] * v, c[n * 4 + 2] = gs->color[2] * v, c[n * 4 + 3] = 1.0f;
            }
            n++;
        }
    }
    *out = o;
    if (color) *color = c;
    return n;
}

void granular_render_spheres(Scene* s, bool render, ParticleSpheres* sp) {
    GScene* gsc = scene_get(s, false);
    if (!gsc) return;
    for (int i = 0; i < gsc->count; i++) {
        GRun* r = &gsc->runs[i];
        if (!r->dom) continue;
        int mi = mod_of_object(s, r->object);
        if (mi < 0) continue;
        const Modifier* md = &s->mods.items[mi];
        if (!(md->flags & (render ? MODF_RENDER : MODF_VIEWPORT)) || !object_renders(&s->objects[r->object])) continue;
        if (md->granular.show == GRAN_SHOW_NONE) continue;
        const float *h, *g;
        const uint8_t* a;
        int ng;
        current_view(r, &h, &a, &g, &ng);
        if (!ng) continue;
        int total = sp->count + ng;
        float* data = realloc(sp->data, sizeof(float) * 4 * (size_t)total);
        if (data) sp->data = data;
        int* mat = realloc(sp->material, sizeof(int) * (size_t)total);
        if (mat) sp->material = mat;
        int* obj = realloc(sp->object, sizeof(int) * (size_t)total);
        if (obj) sp->object = obj;
        float* info = realloc(sp->info, sizeof(float) * KINFO_PART_SIZE_REC * (size_t)total);
        if (info) sp->info = info;
        if (!data || !mat || !obj || !info) return;
        int m = object_material(&s->objects[r->object], 0);
        mat4 xf = grains_xf(s, r);
        for (int k = 0; k < ng; k++) {
            int q = sp->count++;
            memcpy(sp->data + (size_t)q * 4, g + (size_t)k * 4, sizeof(float) * 4);
            vec3 wp = mat4_mul_point(xf, v3(g[(size_t)k * 4], g[(size_t)k * 4 + 1], g[(size_t)k * 4 + 2]));
            sp->data[(size_t)q * 4] = wp.x, sp->data[(size_t)q * 4 + 1] = wp.y, sp->data[(size_t)q * 4 + 2] = wp.z;
            sp->material[q] = m;
            sp->object[q] = r->object;
            float* in = sp->info + (size_t)q * KINFO_PART_SIZE_REC;
            memset(in, 0, sizeof(float) * KINFO_PART_SIZE_REC);
            in[KINFO_PART_INDEX] = (float)k;
            in[KINFO_PART_RANDOM] = (float)((uint32_t)(k * 2654435761u) >> 8) * (1.0f / 16777216.0f);
            in[KINFO_PART_LIFETIME] = 1.0f;
            memcpy(in + KINFO_PART_LOCATION, sp->data + (size_t)q * 4, sizeof(float) * 3);
            in[KINFO_PART_SIZE] = g[(size_t)k * 4 + 3];
        }
    }
}

// ---------------------------------------------------------------------------
// SimType
// ---------------------------------------------------------------------------

static int st_count(const Scene* s) {
    int n = 0;
    for (int i = 0; i < s->mods.count; i++) n += s->mods.items[i].type == MOD_GRANULAR_TERRAIN;
    return n;
}

static const Modifier* st_mod(const Scene* s, int idx) {
    for (int i = 0; i < s->mods.count; i++)
        if (s->mods.items[i].type == MOD_GRANULAR_TERRAIN && idx-- == 0) return &s->mods.items[i];
    return NULL;
}

static void st_instance(const Scene* s, int i, char* name, int cap, int* object) {
    const Modifier* md = st_mod(s, i);
    if (!md) return;
    snprintf(name, (size_t)cap, "%s (%s)", s->objects[md->object].name, TR(granular_material_name(md->granular.material)));
    if (object) *object = md->object;
}

static void st_reset(Scene* s, int i) {
    if (i < 0) {
        granular_reset(s, -1);
        return;
    }
    const Modifier* md = st_mod(s, i);
    if (md) granular_reset(s, md->object);
}

static bool st_bake(Scene* s, int i, int task_id, char* err, int cap) {
    const Modifier* md = st_mod(s, i);
    return md ? granular_bake(s, md->object, task_id, err, cap) : false;
}

static void st_free_bake(Scene* s, int i) {
    const Modifier* md = st_mod(s, i);
    if (md) granular_free_bake(s, md->object);
}

static int st_frame_states(const Scene* s, int i, int start, int count, uint8_t* out) {
    const Modifier* md = st_mod(s, i);
    memset(out, SIM_FRAME_NONE, (size_t)count);
    if (!md) return count;
    GRun* r = run_find((Scene*)s, md->granular.uid);
    if (!r) return count;
    for (int k = 0; k < count; k++) {
        int f = start + k;
        if (f < r->fs || f > r->fe) continue;
        int q = f - r->fs;
        if (r->baked) out[k] = SIM_FRAME_BAKED;
        else if (r->frames && q < r->nframes && (r->frames[q].disp || r->frames[q].full)) out[k] = SIM_FRAME_CACHED;
        else if (f == r->live_frame) out[k] = SIM_FRAME_CACHED;
    }
    return count;
}

static void st_stats(const Scene* s, int i, SimStats* out) {
    memset(out, 0, sizeof *out);
    const Modifier* md = st_mod(s, i);
    GRun* r = md ? run_find((Scene*)s, md->granular.uid) : NULL;
    if (!r || !r->dom) return;
    int cached = 0;
    for (int k = 0; k < r->nframes; k++) cached += r->frames[k].disp || r->frames[k].full;
    out->elements = gd_particle_count(r->dom);
    out->frames_cached = r->baked ? r->fe - r->fs + 1 : cached;
    out->memory = r->bytes + gd_memory(r->dom);
    out->ms_step = r->ms;
    out->gpu = r->last.gpu;
    out->baked = r->baked;
    snprintf(out->info, sizeof out->info, "%d %s, %d %s", out->elements, TR("grãos"), gd_tiles_active(r->dom),
             TR("blocos ativos"));
}

static void st_evaluate(Scene* s) { granular_evaluate(s); }

void granular_sim_register(void) {
    SimType t;
    memset(&t, 0, sizeof t);
    t.id = "GRANULAR";
    t.name = N_("Terreno deformável");
    t.icon = ICON_TERRAIN;
    t.stage = SIM_STAGE_FIELDS;
    t.order = 90;
    t.count = st_count;
    t.instance = st_instance;
    t.evaluate = st_evaluate;
    t.catch_up = granular_catch_up;
    t.reset = st_reset;
    t.bake = st_bake;
    t.free_bake = st_free_bake;
    t.frame_states = st_frame_states;
    t.stats = st_stats;
    t.scene_freed = scene_freed;
    t.pending = granular_pending;
    t.owns_mesh = granular_owns_mesh;
    sim_type_register(&t);
}

const float* granular_shown_heights(Scene* s, int object, int* nx, int* ny) {
    GranularSettings* gs = granular_terrain_settings(s, object);
    GRun* r = gs ? run_find(s, gs->uid) : NULL;
    if (!r || !r->dom) return NULL;
    const float *h, *g;
    const uint8_t* a;
    int ng;
    current_view(r, &h, &a, &g, &ng);
    *nx = gd_nx(r->dom);
    *ny = gd_ny(r->dom);
    return h;
}

// --- Session C: the frames to simulate between UI frames, the terrain mesh owned, the data carried along ------------

// The terrain's data (built in r->build_w) to world now: a baked terrain moved since carries its grains along
static mat4 grains_xf(const Scene* s, const GRun* r) {
    mat4 inv;
    if (r->object < 0 || r->object >= s->object_count || !mat4_inverse(r->build_w, &inv)) return mat4_identity();
    return mat4_mul(object_matrix(&s->objects[r->object]), inv);
}

// The first frame a terrain must step to show `frame` (sim_background_tick), INT_MAX when shown as it is
static int granular_pending(Scene* s, int frame) {
    GScene* gsc = scene_get(s, false);
    if (!gsc) return INT_MAX;
    int from = INT_MAX;
    for (int i = 0; i < gsc->count; i++) {
        GRun* r = &gsc->runs[i];
        if (!r->dom || r->baked || !r->frames) continue;
        int mi = mod_of_object(s, r->object);
        if (mi < 0 || !(s->mods.items[mi].flags & MODF_VIEWPORT)) continue;
        int f = frame > r->fe ? r->fe : frame;
        if (f <= r->fs || r->live_frame == f) continue;
        if (r->frames[f - r->fs].disp) continue; // shown from the cache
        int at = restore_before(r, f - 1) + 1; // the live state, a checkpoint or the start: stepped from there
        if (at < from) from = at;
    }
    return from;
}

static bool granular_owns_mesh(const Scene* s, int object) {
    int mi = mod_of_object((Scene*)s, object);
    return mi >= 0 && (s->mods.items[mi].flags & MODF_VIEWPORT) && !mods_object_uses_stack(s, object, false);
}

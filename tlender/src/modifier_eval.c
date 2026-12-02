#include "modifier_eval.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "armature.h"
#include "geonodes.h"
#include "io_abc.h"
#include "mod_mesh.h"
#include "mesh_attr.h"
#include "mod_ops.h"
#include "modifier_types.h"
#include "crashlog.h"
#include "platform.h"
#include "scene.h"
#include "scene_eval.h"
#include "shapekey.h"

void mods_mesh_delete(Mesh* m);

// One stage's cached result: the key of everything up to it, and its output (slim: no render data), or "same" when it
// changed nothing (its input passes through).
typedef struct TopoMemo {
    uint32_t stamp, nv, nf, nl, ne;
    uint64_t topo, crease;
} TopoMemo;

typedef struct StageCache {
    uint64_t key;
    Mesh* out;
    bool same;
    bool stale; // out's positions written by a positions path, its normals and bounds not yet (fresh_cur)
} StageCache;

// A Subdivision stage after a deformation as a stencil table (OpenSubdiv's idea): for a fixed topology and settings
// the output positions are a fixed linear combination of the input ones, so a frame is one sparse product. The
// weights are found by probing the stage with the input vertices in colors (no two of a color within reach of the
// same output) and checked against the stage's own result before use.
typedef struct ModStencil {
    uint64_t key;          // the input's topology and the stage's settings
    uint32_t nin, nout;
    uint32_t* start;       // nout + 1
    uint32_t* col;
    float* w;
    int runs;              // runs of the stage seen with this key before the table was built
    bool failed;           // the probes did not reproduce the stage: not used for this key
} ModStencil;

typedef struct ModCache {
    uint64_t key;          // inputs of the installed result (the last stage)
    int owner;             // the object it was evaluated for (a shared mesh: the last one)
    StageCache* st;        // per active stage except the last: changing stage k evaluates from k on
    int nst, cst;
    // The Mesh Sequence Cache's frame mesh when other modifiers follow it (abc_cache_evaluate fills it)
    Mesh* cache_mesh;
    uint64_t cache_key;
    bool cache_on;
    uint32_t cache_rev;
    // The shape keys' result, the first stage's input (Blender mixes them before the modifiers)
    Mesh* sk_mesh;
    uint64_t sk_key;
    uint32_t sk_rev;
    double ms;             // the last evaluation's time
    int ran;               // stages run by it
    uint32_t evals;        // evaluations that ran (not taken from the cache)
    bool passthrough;      // the result for key is the mesh itself (no stage changed it: the mesh shows undeformed)
    uint64_t topo_in[TL_MOD_MAX_PER_OBJECT]; // per active stage: the input's topology when the Solidify last ran
    // per active stage: topo_key of the input it last saw, kept while that mesh's topo_stamp and counts stay (hashing the
    // corners of a 240 k-vertex mesh byte by byte took ~8 ms a frame); the creases too, for the stencil key
    TopoMemo topo_memo[TL_MOD_MAX_PER_OBJECT];
    const Mesh* own;       // the mesh this cache belongs to (eval_stack sets it): never remembered by topo_memo
    // A Mirror stage whose input moves from frame to frame (the shape keys before it, an Armature): the vertices that
    // merged when it last ran in full, and whether its positions (mod_mirror_positions) matched that run's output
    // (1 yes, -1 no, 0 not checked). Its output then keeps its render data (it is updated in place, not rebuilt).
    uint64_t mirror_merged[TL_MOD_MAX_PER_OBJECT];
    int8_t mirror_ok[TL_MOD_MAX_PER_OBJECT];
    uint8_t mirror_runs[TL_MOD_MAX_PER_OBJECT];
    uint64_t tmpl_key;     // the mesh's revisions and the modifiers when the stage outputs were made (templates)
    ModStencil* sten[TL_MOD_MAX_PER_OBJECT]; // per active stage (Subdivision after a deformation)
    // A mesh shared by several objects with stacks (linked duplicates): the first of them (in object order) keeps its
    // result in the mesh (deformed) and this cache; each other one has a slot of its own, with its cache and result.
    // Before, each object's evaluation replaced the last one's: every object of the group ran its whole stack on every
    // evaluation, and all of them showed the last one's result. Only the first object's cache has slots.
    struct ModSlot* slots;
    int nslots;
} ModCache;

// One more object on a shared mesh (ModCache.slots): what eval_stack and install read and write in the mesh, swapped
// in while it evaluates. object -1: free (its cache and result are kept for the next object that needs a slot).
typedef struct ModSlot {
    int object;
    ModCache* mc;
    Mesh* deformed;
    bool deform_on, deform_pending;
    uint64_t deform_key;
    uint32_t deform_rev, deform_serial;
    int deform_arm;
} ModSlot;

static ModStageHook g_stage_hooks[MOD_TYPE_COUNT]; // the simulated stages (mods_register_stage)
static bool g_templates_on = true; // mods_set_templates

void mods_set_templates(bool on) { g_templates_on = on; }
static int g_mod_log = -1; // TLENDER_MOD_LOG (eval_stack), -1 until read
void mods_set_stage_log(bool on) { g_mod_log = on ? 1 : 0; }
static volatile int32_t g_stencil_hits, g_stencil_builds, g_stencil_fails; // stacks run on the pool (tl_atomic_add)
static volatile int32_t g_solid_hits; // Solidify stages run by positions only (mods_solidify_fast_hits)
static volatile int32_t g_deform_hits; // deformer stages written into their previous output (mods_deform_fast_hits)
void mods_stencil_stats(uint32_t* hits, uint32_t* builds, uint32_t* fails) {
    *hits = (uint32_t)tl_atomic_load(&g_stencil_hits), *builds = (uint32_t)tl_atomic_load(&g_stencil_builds);
    *fails = (uint32_t)tl_atomic_load(&g_stencil_fails);
}

static void stages_drop(ModCache* c, int from) {
    for (int k = from; k < c->nst; k++) {
        if (c->st[k].out) mods_mesh_delete(c->st[k].out);
        c->st[k].out = NULL;
    }
    if (from < c->nst) c->nst = from;
}

void mod_cache_free(ModCache* c) {
    if (!c) return;
    for (int k = 0; k < c->nslots; k++) { // the other objects' results (their GPU buffers went with renderer_release_mesh)
        mod_cache_free(c->slots[k].mc);
        if (c->slots[k].deformed) mods_mesh_delete(c->slots[k].deformed);
    }
    free(c->slots);
    stages_drop(c, 0);
    free(c->st);
    if (c->cache_mesh) {
        mesh_free(c->cache_mesh);
        free(c->cache_mesh);
    }
    if (c->sk_mesh) {
        mesh_free(c->sk_mesh);
        free(c->sk_mesh);
    }
    for (int k = 0; k < TL_MOD_MAX_PER_OBJECT; k++)
        if (c->sten[k]) {
            free(c->sten[k]->start);
            free(c->sten[k]->col);
            free(c->sten[k]->w);
            free(c->sten[k]);
        }
    free(c);
}

// A cached intermediate keeps what the next stages read (geometry, attributes, edges), not the render data
static void slim(Mesh* m) {
    free(m->rverts);
    free(m->rindices);
    free(m->tri_face);
    free(m->corner_fan);
    free(m->corner_face);
    free(m->fan_start);
    free(m->fan_corners);
    free(m->fan_pairs);
    m->rverts = NULL;
    m->rindices = NULL;
    m->tri_face = NULL;
    m->corner_fan = m->corner_face = m->fan_start = m->fan_corners = NULL;
    m->fan_pairs = NULL;
    m->rvert_count = m->rvert_cap = m->rindex_count = m->rindex_cap = m->tri_count = m->tri_cap = 0;
    m->fan_count = m->fan_pair_count = 0;
}

void mods_mesh_delete(Mesh* m) {
    if (!m) return;
    mesh_free(m);
    free(m);
}

// The Armature modifier of an object on a stage's mesh: plain matrices, Preserve Volume, or Preserve Volume mixed per
// vertex by the object's group (I20).
static void stage_armature_deform(const Object* o, const Armature* a, mat4 rel, Mesh* cur, vec3* out) {
    int g = o->deform_preserve_volume && o->deform_dq_blend[0] ? mesh_vgroup_find(cur, o->deform_dq_blend) : -1;
    if (g >= 0) armature_deform_from_dq(a, rel, cur, cur->co, out, cur->vgroups[g].w);
    else armature_deform_from_ex(a, rel, cur, cur->co, out, o->deform_preserve_volume);
}

// FNV over 8 bytes at a time (then the tail by bytes): the keys of every stage of every stack, each evaluation, hash a
// whole Modifier's settings; byte by byte that was most of an evaluation with 2 500 stacks and nothing to do. The keys
// live only in memory (nothing saved depends on these values).
static uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = data;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t w;
        memcpy(&w, p + i, 8);
        h = (h ^ w) * 1099511628211ull;
        h ^= h >> 32;
    }
    for (; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

static uint64_t fnv_mat(uint64_t h, mat4 m) {
    for (int k = 0; k < 16; k++) { // rounded: moving both objects together leaves float noise only
        int64_t q = (int64_t)llroundf(m.m[k] * 1e5f);
        h = fnv(h, &q, sizeof q);
    }
    return h;
}

typedef struct EvalOpts {
    bool edit, render, with_deform;
} EvalOpts;

static bool stage_on(const Scene* s, const Modifier* md, EvalOpts o) {
    if (md->type < 0 || md->type >= MOD_TYPE_COUNT || md->type == MOD_WEIGHTED_NORMAL || modifier_type_physics(md->type)) return false;
    if (!(md->flags & (o.render ? MODF_RENDER : MODF_VIEWPORT))) return false;
    if (o.edit && !(md->flags & MODF_EDITMODE)) return false;
    if (md->type == MOD_ARMATURE || md->type == MOD_MESH_SEQUENCE_CACHE || md->type == MOD_TISSUE) {
        if (!o.with_deform) return false;
        const Object* ob = &s->objects[md->object];
        if (md->type == MOD_MESH_SEQUENCE_CACHE && !ob->cache_on) return false;
    }
    return true;
}

// Muscles & Fat adds to the Armature deformation (the fast path and the GPU skinning take it along)
static bool generative(int type) { return type != MOD_ARMATURE && type != MOD_MESH_SEQUENCE_CACHE && type != MOD_TISSUE; }

bool mods_object_uses_stack(const Scene* s, int object, bool editmode) {
    if (object < 0 || object >= s->object_count || s->objects[object].type != OBJ_MESH) return false;
    EvalOpts o = { editmode, false, true };
    int n;
    const int* ix = scene_eval_mods_of(s, object, &n); // the evaluation's index (scene_eval.h)
    if (ix) {
        for (int k = 0; k < n; k++)
            if (generative(s->mods.items[ix[k]].type) && stage_on(s, &s->mods.items[ix[k]], o)) return true;
        return false;
    }
    for (int i = 0; i < s->mods.count; i++) {
        const Modifier* md = &s->mods.items[i];
        if (md->object == object && generative(md->type) && stage_on(s, md, o)) return true;
    }
    return false;
}

static const Object* ref_object(const Scene* s, int self, int ref) {
    if (ref < 0 || ref >= s->object_count || ref == self) return NULL;
    return &s->objects[ref];
}

// The other object's frame in this object's space
static mat4 rel_frame(const Scene* s, int self, int ref) {
    mat4 inv;
    if (!mat4_inverse(object_matrix(&s->objects[self]), &inv)) inv = mat4_identity();
    return mat4_mul(inv, object_matrix(&s->objects[ref]));
}

static const Mesh* ref_mesh(const Scene* s, int self, int ref) {
    const Object* o = ref_object(s, self, ref);
    return o && o->type == OBJ_MESH && o->mesh >= 0 ? object_eval_mesh(s, o) : NULL;
}

// Armature stage: the armature object and its frame in the mesh object's space; NULL when it deforms nothing.
static const Armature* stage_armature(const Scene* s, int object, mat4* rel, int* ai) {
    *ai = object_deform_armature(s, &s->objects[object]);
    const Armature* a = *ai >= 0 ? object_armature_c(s, &s->objects[*ai]) : NULL;
    if (!a || a->bone_count == 0) return NULL;
    *rel = rel_frame(s, object, *ai);
    return a;
}

// The inputs of one stage. in: the stage's input mesh when known (the Armature's layout reads it), else NULL (a coarse
// key over every bone's pose).
static uint64_t stage_key(Scene* s, int object, const Modifier* md, const Mesh* in, EvalOpts o, uint64_t h) {
    h = fnv(h, &md->type, sizeof md->type);
    uint32_t fl = md->flags & (MODF_VIEWPORT | MODF_RENDER | MODF_EDITMODE);
    h = fnv(h, &fl, sizeof fl);
    h = fnv(h, (const char*)md + offsetof(Modifier, mirror), sizeof *md - offsetof(Modifier, mirror));
    if (md->sel_group[0]) { // I26: the selection it acts on (the weights are in the base key)
        h = fnv(h, md->sel_group, strlen(md->sel_group));
        h = fnv(h, &md->sel_invert, sizeof md->sel_invert);
    }
    h = fnv(h, &o.render, sizeof o.render);
    int refs[4];
    int nr = modifier_refs(md, refs);
    for (int k = 0; k < nr; k++) {
        const Object* r = ref_object(s, object, refs[k]);
        if (!r) continue;
        h = fnv_mat(h, rel_frame(s, object, refs[k]));
        const Mesh* rm = md->type == MOD_BOOLEAN || md->type == MOD_ARRAY ? ref_mesh(s, object, refs[k]) : NULL;
        if (rm) {
            h = fnv(h, &rm, sizeof rm);
            h = fnv(h, &rm->revision, sizeof rm->revision);
        }
    }
    if (md->type == MOD_SURFACE_DEFORM || md->type == MOD_MESH_DEFORM) { // where the target is now
        const Object* r = ref_object(s, object, md->type == MOD_SURFACE_DEFORM ? md->sdef.target : md->mdef.object);
        if (r && r->type == OBJ_MESH && r->mesh >= 0) {
            const Mesh* tm = &s->meshes[r->mesh];
            h = fnv(h, &tm->revision, sizeof tm->revision);
            h = fnv(h, &tm->deform_on, sizeof tm->deform_on);
            h = fnv(h, &tm->deform_serial, sizeof tm->deform_serial);
            h = fnv(h, &tm->deform_key, sizeof tm->deform_key);
        }
    }
    if (md->type == MOD_SHRINKWRAP || md->type == MOD_PROXIMITY_WRAP) { // the target's shape now
        const Object* r = ref_object(s, object, md->type == MOD_SHRINKWRAP ? md->shrinkwrap.target : md->proxwrap.target);
        if (r && r->type == OBJ_MESH && r->mesh >= 0) {
            const Mesh* tm = &s->meshes[r->mesh];
            h = fnv(h, &tm->revision, sizeof tm->revision);
            h = fnv(h, &tm->shade_revision, sizeof tm->shade_revision);
            h = fnv(h, &tm->deform_on, sizeof tm->deform_on);
            h = fnv(h, &tm->deform_serial, sizeof tm->deform_serial);
            h = fnv(h, &tm->deform_key, sizeof tm->deform_key);
            h = fnv(h, &s->mods.revision, sizeof s->mods.revision);
        }
    }
    if (md->type == MOD_GEOMETRY_NODES) h = geonodes_stage_key(s, object, md, h); // the node group (M2a)
    if (md->type == MOD_SPLINE_WRAP) { // the curve as edited (I28)
        const Object* r = ref_object(s, object, md->splinewrap.object);
        const Curve* cu = r ? object_curve_c(s, r) : NULL;
        if (cu) {
            h = fnv(h, &cu, sizeof cu);
            h = fnv(h, &cu->revision, sizeof cu->revision);
        }
    }
    if (md->type == MOD_WIRE) { // the two curves as edited
        for (int k = 0; k < 2; k++) {
            const Object* r = ref_object(s, object, k ? md->wire.base : md->wire.object);
            const Curve* cu = r ? object_curve_c(s, r) : NULL;
            if (!cu) continue;
            h = fnv(h, &cu, sizeof cu);
            h = fnv(h, &cu->revision, sizeof cu->revision);
        }
    }
    if (md->type == MOD_LATTICE) { // the cage: its resolution, interpolation and where its control points are
        const Object* r = ref_object(s, object, md->lattice.object);
        if (r && r->type == OBJ_MESH && r->mesh >= 0) {
            const Mesh* lm = &s->meshes[r->mesh];
            uint8_t res[4] = { r->lattice_u, r->lattice_v, r->lattice_w, r->lattice_interp };
            h = fnv(h, res, sizeof res);
            h = fnv(h, &lm->vert_count, sizeof lm->vert_count);
            if (lm->vert_count) h = fnv(h, lm->co, sizeof *lm->co * lm->vert_count);
        }
    }
    if (md->type == MOD_MASK && md->mask.mode == MASK_ARMATURE) { // the selected bones
        const Object* ao = ref_object(s, object, md->mask.armature);
        const Armature* a = ao ? object_armature_c(s, ao) : NULL;
        for (int b = 0; a && b < a->bone_count; b++) h = fnv(h, &a->bones[b].select, sizeof a->bones[b].select);
    }
    if (md->type == MOD_DISPLACE && md->displace.global) h = fnv_mat(h, object_matrix(&s->objects[object]));
    if (g_stage_hooks[md->type].key) h = g_stage_hooks[md->type].key(s, object, md, h);
    if (md->type == MOD_ARMATURE) {
        mat4 rel;
        int ai;
        const Armature* a = stage_armature(s, object, &rel, &ai);
        h = fnv(h, &ai, sizeof ai);
        h = fnv(h, &s->objects[object].deform_preserve_volume, sizeof(bool));
        h = fnv(h, s->objects[object].deform_dq_blend, sizeof s->objects[object].deform_dq_blend);
        if (a) {
            h = fnv_mat(h, rel);
            h = fnv(h, &a->revision, sizeof a->revision);
            const DeformLayout* l = in ? armature_deform_layout(a, rel, (Mesh*)in) : NULL;
            if (l) {
                uint64_t k = armature_deform_key(a, l);
                h = fnv(h, &k, sizeof k);
            } else {
                for (int b = 0; b < a->bone_count; b++) h = fnv(h, a->bones[b].pose.m, sizeof a->bones[b].pose.m);
            }
        }
    }
    if (md->type == MOD_MESH_SEQUENCE_CACHE) {
        const Object* ob = &s->objects[object];
        h = fnv(h, &s->frame_current, sizeof s->frame_current);
        h = fnv(h, &s->fps, sizeof s->fps);
        h = fnv(h, ob->cache_path, strlen(ob->cache_path));
        h = fnv(h, ob->cache_object, strlen(ob->cache_object));
        h = fnv(h, &ob->cache_interpolate, sizeof ob->cache_interpolate);
    }
    return h;
}


void mods_register_stage(int type, const ModStageHook* hook) {
    if (type < 0 || type >= MOD_TYPE_COUNT) return;
    if (hook) g_stage_hooks[type] = *hook;
    else memset(&g_stage_hooks[type], 0, sizeof g_stage_hooks[type]);
}

static uint64_t colors_key(const Mesh* m, uint64_t h);

static uint64_t base_key(const Mesh* m, int object, EvalOpts o) {
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &m, sizeof m);
    h = fnv(h, &object, sizeof object);
    h = fnv(h, &m->revision, sizeof m->revision);
    h = fnv(h, &m->uv_revision, sizeof m->uv_revision);
    h = fnv(h, &m->weight_revision, sizeof m->weight_revision);
    h = fnv(h, &m->shade_revision, sizeof m->shade_revision);
    h = fnv(h, &m->wn, sizeof m->wn);
    h = fnv(h, &o.edit, sizeof o.edit);
    h = colors_key(m, h);
    return h;
}

// The shape keys' mix as the stack's input (a copy of the mesh with the mixed positions), out of Edit Mode; m itself
// without active keys. key: the mix's inputs (0 without keys); *tmp: a copy to free when cache is NULL.
static const Mesh* shapekey_input(Mesh* m, ModCache* cache, EvalOpts o, uint64_t* key, Mesh** tmp) {
    *key = 0;
    *tmp = NULL;
    if (o.edit || !shapekeys_active(m)) return m;
    *key = shapekeys_eval_hash(m) ^ ((uint64_t)m->revision << 32) ^ 0x5348415045ull;
    Mesh* sm = cache ? cache->sk_mesh : NULL;
    if (sm && cache->sk_key == *key && sm->vert_count == m->vert_count) return sm;
    if (!sm) {
        sm = calloc(1, sizeof *sm);
        if (!sm) return m;
        if (cache) cache->sk_mesh = sm;
        else *tmp = sm;
    }
    if (!sm->used || sm->vert_count != m->vert_count || !cache || cache->sk_rev != m->revision) { // new topology or data
        if (sm->used) mesh_free(sm);
        memset(sm, 0, sizeof *sm);
        mod_copy_mesh(sm, m);
        shapekeys_free(sm->sk); // the copy carries the mix, not the keys
        sm->sk = NULL;
    }
    shapekeys_evaluate(m, sm->co);
    mesh_update_positions(sm);
    if (cache) {
        cache->sk_key = *key;
        cache->sk_rev = m->revision;
    }
    return sm;
}

// The stage on its input: false when it changes nothing (next empty).
// --- Bindings of the Surface Deform and Mesh Deform stages ---
// A stage's binding is made from its input and the target (cage) as it is without its deformation (the Armature,
// Cache and simulated stages left out: Blender's Bind, made in the rest pose), and kept while the input's positions,
// the target's mesh and the modifiers stay as they were; the stage then deforms by where the target is now.
typedef struct BindEntry {
    int object, type;
    char name[TL_MOD_NAME_LEN];
    uint64_t key;
    ModBind* b;
    uint32_t used;
} BindEntry;
#define BIND_SLOTS 32
static BindEntry g_binds[BIND_SLOTS];
static uint32_t g_bind_clock;
static volatile int32_t g_bind_lock; // the render evaluates its own stacks on a thread
// The bindings being made on this thread: the target's rest mesh is its stack, which can bind again (a Surface Deform
// whose cage has its own Surface Deform, einar_release_v1); the lock is not held while it runs (it would wait for
// itself), and a cycle of targets (A binds to B that binds to A) stops here
static _Thread_local int t_bind_depth;
enum { BIND_MAX_DEPTH = 8 };

static BindEntry* bind_find(int object, const Modifier* md) {
    for (int i = 0; i < BIND_SLOTS; i++)
        if (g_binds[i].b && g_binds[i].object == object && g_binds[i].type == md->type && strcmp(g_binds[i].name, md->name) == 0)
            return &g_binds[i];
    return NULL;
}

static const ModBind* stage_binding(Scene* s, int object, const Modifier* md, const Mesh* in, int target, mat4 frame) {
    const Object* to = &s->objects[target];
    const Mesh* base = &s->meshes[to->mesh];
    uint64_t key = fnv(1469598103934665603ull, in->co, sizeof *in->co * in->vert_count);
    key = fnv(key, &in->vert_count, sizeof in->vert_count);
    key = fnv(key, &target, sizeof target);
    key = fnv(key, &base->revision, sizeof base->revision);
    key = fnv(key, &s->mods.revision, sizeof s->mods.revision);
    if (md->type == MOD_SURFACE_DEFORM) key = fnv(key, &md->sdef.falloff, sizeof md->sdef.falloff);
    while (!tl_atomic_cas(&g_bind_lock, 0, 1)) tl_yield();
    BindEntry* e = bind_find(object, md);
    if (!e || e->key != key) {
        tl_atomic_store(&g_bind_lock, 0);
        if (t_bind_depth >= BIND_MAX_DEPTH) return NULL;
        t_bind_depth++;
        const Mesh* keep_template = mb_get_template();
        mb_set_template(NULL);
        Mesh* rest = mods_eval_export(s, target, false, false); // NULL: the mesh itself
        const Mesh* rm = rest ? rest : base;
        ModBind* nb = md->type == MOD_SURFACE_DEFORM ? mod_sdef_bind(in, rm, frame, md->sdef.falloff) : mod_mdef_bind(in, rm, frame);
        if (rest) mods_mesh_delete(rest);
        mb_set_template(keep_template);
        t_bind_depth--;
        while (!tl_atomic_cas(&g_bind_lock, 0, 1)) tl_yield();
        e = bind_find(object, md); // the slots may have changed meanwhile
        if (!e) { // a free slot or the one used longest ago
            e = &g_binds[0];
            for (int i = 0; i < BIND_SLOTS; i++) {
                if (!g_binds[i].b) {
                    e = &g_binds[i];
                    break;
                }
                if (g_binds[i].used < e->used) e = &g_binds[i];
            }
        }
        mod_bind_free(e->b);
        e->b = nb;
        e->object = object;
        e->type = md->type;
        snprintf(e->name, sizeof e->name, "%s", md->name);
        e->key = key;
    }
    e->used = ++g_bind_clock;
    const ModBind* b = e->b;
    tl_atomic_store(&g_bind_lock, 0);
    return b;
}

// The evaluated points of a curve object's splines in this object's space, one polyline per spline (a closed spline
// with its first point again at the end): the Wire deformer's curves. start has nspl + 1 entries. False when the
// object is not a curve with points (nothing allocated).
static bool wire_polylines(const Scene* s, int object, int ref, vec3** pts, uint32_t** start, uint8_t** closed, uint32_t* nspl) {
    *pts = NULL, *start = NULL, *closed = NULL, *nspl = 0;
    const Object* r = ref_object(s, object, ref);
    const Curve* cu = r ? object_curve_c(s, r) : NULL;
    if (!cu || cu->spline_count <= 0) return false;
    uint32_t total = 0;
    for (int i = 0; i < cu->spline_count; i++) {
        int n = spline_eval_points(&cu->splines[i], cu->splines[i].resolu, NULL, 0, NULL);
        total += n > 0 ? (uint32_t)n + 1 : 0;
    }
    if (!total) return false;
    *pts = malloc(sizeof **pts * total);
    *start = malloc(sizeof **start * ((size_t)cu->spline_count + 1));
    *closed = calloc((size_t)cu->spline_count, 1);
    if (!*pts || !*start || !*closed) {
        free(*pts), free(*start), free(*closed);
        *pts = NULL, *start = NULL, *closed = NULL;
        return false;
    }
    mat4 frame = rel_frame(s, object, ref);
    uint32_t at = 0;
    for (int i = 0; i < cu->spline_count; i++) {
        (*start)[i] = at;
        bool cyc = false;
        int n = spline_eval_points(&cu->splines[i], cu->splines[i].resolu, *pts + at, (int)(total - at), &cyc);
        if (n <= 0) continue;
        for (int k = 0; k < n; k++) (*pts)[at + k] = mat4_mul_point(frame, (*pts)[at + k]);
        at += (uint32_t)n;
        if (cyc && n > 2) {
            (*pts)[at++] = (*pts)[(*start)[i]];
            (*closed)[i] = 1;
        }
    }
    (*start)[cu->spline_count] = at;
    *nspl = (uint32_t)cu->spline_count;
    return true;
}

static bool run_stage_core(Scene* s, int object, const Modifier* md, const Mesh* cur, Mesh* next, EvalOpts o, bool keep_groups) {
    memset(next, 0, sizeof *next);
    switch (md->type) {
    case MOD_MIRROR: {
        mat4 frame = ref_object(s, object, md->mirror.object) ? rel_frame(s, object, md->mirror.object) : mat4_identity();
        return mod_mirror(cur, next, &md->mirror, frame, keep_groups);
    }
    case MOD_ARRAY: {
        const ArraySettings* as = &md->array;
        mat4 off = as->use_object && ref_object(s, object, as->offset_object) ? rel_frame(s, object, as->offset_object)
                                                                             : mat4_identity();
        const Mesh* sc = ref_mesh(s, object, as->start_cap);
        const Mesh* ec = ref_mesh(s, object, as->end_cap);
        mat4 sf = sc ? rel_frame(s, object, as->start_cap) : mat4_identity();
        mat4 ef = ec ? rel_frame(s, object, as->end_cap) : mat4_identity();
        ArraySettings a2 = *as;
        if (!(as->use_object && ref_object(s, object, as->offset_object))) a2.use_object = false;
        if (as->fit == ARRAY_FIT_CURVE) { // the curve's length (its splines' polylines) times its scale; none: 0
            a2.length = 0.0f;
            const Object* co = ref_object(s, object, as->curve);
            const Curve* cu = co ? object_curve_c(s, co) : NULL;
            for (int i = 0; cu && i < cu->spline_count; i++) {
                int n = spline_eval_points(&cu->splines[i], cu->splines[i].resolu, NULL, 0, NULL);
                vec3* p = n > 1 ? malloc(sizeof *p * ((size_t)n + 1)) : NULL;
                bool cyc = false;
                int got = p ? spline_eval_points(&cu->splines[i], cu->splines[i].resolu, p, n + 1, &cyc) : 0;
                for (int k = 1; k < got; k++) a2.length += v3_len(v3_sub(p[k], p[k - 1]));
                if (cyc && got > 2) a2.length += v3_len(v3_sub(p[0], p[got - 1]));
                free(p);
            }
            if (co) { // Blender's mat4_to_scale: the length of (1, 1, 1) / sqrt(3) through the matrix
                mat4 w = object_matrix(co);
                float k = 0.57735027f;
                vec3 u = v3(k * (w.m[0] + w.m[4] + w.m[8]), k * (w.m[1] + w.m[5] + w.m[9]), k * (w.m[2] + w.m[6] + w.m[10]));
                a2.length *= v3_len(u);
            }
        }
        return mod_array(cur, next, &a2, off, sc, sf, ec, ef, keep_groups);
    }
    case MOD_SOLIDIFY: return mod_solidify(cur, next, &md->solidify, keep_groups);
    case MOD_SCREW: {
        bool obj = ref_object(s, object, md->screw.object) != NULL;
        return mod_screw(cur, next, &md->screw, obj ? rel_frame(s, object, md->screw.object) : mat4_identity(), obj,
                         o.render, keep_groups);
    }
    case MOD_TRIANGULATE: return mod_triangulate(cur, next, &md->tri, keep_groups);
    case MOD_EDGE_SPLIT: return mod_edge_split(cur, next, &md->esplit, keep_groups);
    case MOD_WELD: return mod_weld(cur, next, &md->weld, keep_groups);
    case MOD_DISPLACE: return mod_displace(cur, next, &md->displace, object_matrix(&s->objects[object]), keep_groups);
    case MOD_SUBSURF: {
        int lv = o.render ? md->subsurf.render_levels : md->subsurf.levels;
        if (lv > SUBSURF_MAX_LEVELS) lv = SUBSURF_MAX_LEVELS; // 4^levels faces: a typed 20 would not fit in memory
        return lv > 0 && mod_subsurf(cur, next, &md->subsurf, lv, keep_groups);
    }
    case MOD_TENSION: { // I44: against the object's own mesh
        const Object* ob = &s->objects[object];
        const Mesh* rest = ob->mesh >= 0 ? &s->meshes[ob->mesh] : NULL;
        return rest && mod_tension(cur, next, &md->tension, rest);
    }
    case MOD_BEVEL: {
        if (!md->sel_group[0]) return mod_bevel(cur, next, &md->bevel, keep_groups);
        float* w = malloc(sizeof *w * (cur->vert_count ? cur->vert_count : 1)); // I26: only the selection's edges
        bool none = false, ok = false;
        if (w && modifier_sel_weights(md, cur, w, &none)) ok = mod_bevel_sel(cur, next, &md->bevel, keep_groups, w);
        else if (w && !none) ok = mod_bevel(cur, next, &md->bevel, keep_groups);
        free(w);
        return ok;
    }
    case MOD_BOOLEAN: {
        const Mesh* om = ref_mesh(s, object, md->boolean.object);
        if (!om) return false;
        return mod_boolean_smart(cur, next, &md->boolean, om, rel_frame(s, object, md->boolean.object), keep_groups);
    }
    case MOD_MASK: {
        const MaskSettings* ms = &md->mask;
        if (ms->mode == MASK_VGROUP) return mod_mask(cur, next, ms, NULL, keep_groups);
        const Object* ao = ref_object(s, object, ms->armature);
        const Armature* a = ao ? object_armature_c(s, ao) : NULL;
        if (!a || !cur->vgroup_count) return false;
        bool* gm = calloc((size_t)cur->vgroup_count, sizeof *gm);
        if (!gm) return false;
        for (int g = 0; g < cur->vgroup_count; g++) {
            int b = armature_find_bone(a, cur->vgroups[g].name);
            gm[g] = b >= 0 && a->bones[b].select;
        }
        bool ok = mod_mask(cur, next, ms, gm, keep_groups);
        free(gm);
        return ok;
    }
    case MOD_DECIMATE: return mod_decimate(cur, next, &md->decimate, keep_groups);
    case MOD_REMESH: return mod_remesh(cur, next, &md->remesh, keep_groups);
    case MOD_SHRINKWRAP: {
        const Mesh* tm = ref_mesh(s, object, md->shrinkwrap.target);
        if (!tm || !tm->face_count) return false;
        return mod_shrinkwrap(cur, next, &md->shrinkwrap, tm, rel_frame(s, object, md->shrinkwrap.target), keep_groups);
    }
    case MOD_LATTICE: {
        const Object* lo = ref_object(s, object, md->lattice.object);
        if (!lo || lo->type != OBJ_MESH || lo->mesh < 0 || !lo->lattice_u) return false; // not a Lattice object
        const Mesh* lm = &s->meshes[lo->mesh]; // the cage as edited (it has no modifiers of its own to follow)
        if (lm->vert_count != (uint32_t)lo->lattice_u * lo->lattice_v * lo->lattice_w) return false; // a point was deleted
        return mod_lattice(cur, next, &md->lattice, lm->co, lo->lattice_u, lo->lattice_v, lo->lattice_w, lo->lattice_interp,
                           rel_frame(s, object, md->lattice.object), keep_groups);
    }
    case MOD_NONLINEAR: {
        bool handle = ref_object(s, object, md->nonlinear.object) != NULL;
        return mod_nonlinear(cur, next, &md->nonlinear, handle ? rel_frame(s, object, md->nonlinear.object) : mat4_identity(),
                             keep_groups);
    }
    case MOD_CLUSTER:
        if (!ref_object(s, object, md->cluster.object)) return false;
        return mod_cluster(cur, next, &md->cluster, rel_frame(s, object, md->cluster.object), keep_groups);
    case MOD_SOFT_MOD:
        if (!ref_object(s, object, md->softmod.object)) return false;
        return mod_softmod(cur, next, &md->softmod, rel_frame(s, object, md->softmod.object), keep_groups);
    case MOD_DELTA_MUSH: { // the rest: the object's mesh as the stack got it (the shape keys' mix out of Edit Mode)
        const Object* ob = &s->objects[object];
        const Mesh* bm = ob->mesh >= 0 ? &s->meshes[ob->mesh] : NULL;
        if (!bm || bm->vert_count != cur->vert_count) return false; // a stage before it made other vertices
        if (o.edit || !shapekeys_active(bm)) return mod_deltamush(cur, next, &md->deltamush, bm->co, keep_groups);
        vec3* rest = malloc(sizeof *rest * (bm->vert_count ? bm->vert_count : 1));
        if (!rest) return false;
        shapekeys_evaluate(bm, rest);
        bool ok = mod_deltamush(cur, next, &md->deltamush, rest, keep_groups);
        free(rest);
        return ok;
    }
    case MOD_GEOMETRY_NODES: return geonodes_run(s, object, md, cur, next, o.render, NULL, 0); // M2a: the node group
    case MOD_SPLINE_WRAP: { // I28: the curve's first spline
        vec3* wp;
        uint32_t* ws;
        uint32_t wn;
        uint8_t* wc;
        bool have = wire_polylines(s, object, md->splinewrap.object, &wp, &ws, &wc, &wn);
        bool ok = have && wn > 0 && mod_splinewrap(cur, next, &md->splinewrap, wp + ws[0], ws[1] - ws[0], wc[0] != 0, keep_groups);
        free(wp), free(ws), free(wc);
        return ok;
    }
    case MOD_WIRE: {
        vec3 *wp, *bp;
        uint32_t *ws, *bs, wn, bn;
        uint8_t *wc, *bc;
        bool have_w = wire_polylines(s, object, md->wire.object, &wp, &ws, &wc, &wn);
        bool have_b = wire_polylines(s, object, md->wire.base, &bp, &bs, &bc, &bn);
        bool same = have_w && have_b && wn == bn; // the two curves must have the same splines and points
        for (uint32_t i = 0; same && i <= wn; i++) same = ws[i] == bs[i];
        bool ok = same && mod_wire(cur, next, &md->wire, bp, wp, bs, bn, bc, keep_groups);
        free(wp), free(ws), free(wc), free(bp), free(bs), free(bc);
        return ok;
    }
    case MOD_PROXIMITY_WRAP: {
        const Object* to = ref_object(s, object, md->proxwrap.target);
        if (!to || to->type != OBJ_MESH || to->mesh < 0 || !md->proxwrap.bound) return false;
        const Mesh* now = ref_mesh(s, object, md->proxwrap.target);
        if (!now) return false;
        return mod_proxwrap(cur, next, &md->proxwrap, &s->meshes[to->mesh], md->proxwrap.bind, now,
                            rel_frame(s, object, md->proxwrap.target), keep_groups);
    }
    case MOD_SURFACE_DEFORM:
    case MOD_MESH_DEFORM: {
        bool surf = md->type == MOD_SURFACE_DEFORM;
        int t = surf ? md->sdef.target : md->mdef.object;
        if (!(surf ? md->sdef.bound : md->mdef.bound)) return false; // unbound: nothing, as Blender's
        const Mesh* tm = ref_mesh(s, object, t);
        if (!tm || !tm->face_count) return false;
        mat4 frame = rel_frame(s, object, t);
        const ModBind* b = stage_binding(s, object, md, cur, t, frame);
        if (!b) return false;
        return surf ? mod_sdef_apply(b, cur, tm, frame, &md->sdef, next, keep_groups)
                    : mod_mdef_apply(b, cur, tm, frame, &md->mdef, next, keep_groups);
    }
    case MOD_ARMATURE: {
        mat4 rel;
        int ai;
        const Armature* a = stage_armature(s, object, &rel, &ai);
        if (!a || !cur->vgroup_count) return false;
        mod_copy_mesh(next, cur);
        stage_armature_deform(&s->objects[object], a, rel, (Mesh*)cur, next->co);
        mesh_update_positions(next);
        return true;
    }
    default:
        if (md->type >= 0 && md->type < MOD_TYPE_COUNT && g_stage_hooks[md->type].run)
            return g_stage_hooks[md->type].run(s, object, md, cur, next, o.render);
        return false;
    }
}

// The color attributes through a stage that builds a new mesh (mod_*.c carry the UV map, not the attributes): the stage
// runs again on the input with an attribute's channels in the UV map's place, two at a time, and the UVs it outputs
// become the attribute, per corner (mirrored, subdivided, extruded... as the UVs are). The UV options (Mirror's flips and
// offsets, Array's offsets, Subdivision's UV Smooth) are off for those runs: colors interpolate linearly, as Blender's
// corner data. The deforming and simulated stages copy the input's attributes themselves.
static bool carries_by_uv(int type) {
    switch (type) {
    case MOD_MIRROR: case MOD_ARRAY: case MOD_SOLIDIFY: case MOD_SCREW: case MOD_TRIANGULATE: case MOD_WELD:
    case MOD_SUBSURF: case MOD_BEVEL: case MOD_BOOLEAN: case MOD_DISPLACE: case MOD_MASK: case MOD_DECIMATE:
        return true;
    default:
        return false;
    }
}

static void carry_colors(Scene* s, int object, const Modifier* md, const Mesh* cur, Mesh* next, EvalOpts o) {
    if (!cur->attrs || !carries_by_uv(md->type) || !cur->loop_count) return;
    Modifier md2 = *md;
    if (md->type == MOD_MIRROR) {
        md2.mirror.mirror_u = md2.mirror.mirror_v = false;
        md2.mirror.offset_u = md2.mirror.offset_v = 0.0f;
    } else if (md->type == MOD_ARRAY) {
        md2.array.offset_u = md2.array.offset_v = 0.0f;
    } else if (md->type == MOD_SUBSURF) {
        md2.subsurf.uv_smooth = SUBSURF_UV_NONE;
    }
    float* rgba = NULL;
    float (*ch)[2] = NULL;
    const Mesh* keep_template = mb_get_template();
    mb_set_template(NULL); // the template's UVs are the real ones
    for (int i = 0; i < cur->attrs->count; i++) {
        const MeshAttr* a = &cur->attrs->items[i];
        if (!a->is_color || mesh_attr_find(cur, a->name) != a || mesh_attr_find(next, a->name)) continue;
        if (!rgba) rgba = malloc(sizeof(float) * 4 * cur->loop_count);
        if (!ch) ch = malloc(sizeof *ch * cur->loop_count);
        if (!rgba || !ch) break;
        for (uint32_t f = 0; f < cur->face_count; f++)
            for (uint32_t l = cur->face_start[f]; l < cur->face_start[f] + cur->face_size[f] && l < cur->loop_count; l++)
                mesh_attr_corner_value(cur, a, f, l, rgba + (size_t)l * 4);
        float* out = NULL;
        for (int pair = 0; pair < 2; pair++) {
            for (uint32_t l = 0; l < cur->loop_count; l++) {
                ch[l][0] = rgba[(size_t)l * 4 + pair * 2];
                ch[l][1] = rgba[(size_t)l * 4 + pair * 2 + 1];
            }
            Mesh tmp = *cur; // a shell of the input with the channels as its UV map
            tmp.uv = ch;
            tmp.no_uv = false;
            tmp.attrs = NULL;
            Mesh res;
            bool ok = run_stage_core(s, object, &md2, &tmp, &res, o, false);
            if (ok && res.uv && res.loop_count == next->loop_count && res.face_count == next->face_count) {
                if (!out) out = mesh_attr_ensure(next, a->name, MESH_ATTR_CORNER, 4, true);
                for (uint32_t l = 0; out && l < res.loop_count; l++) {
                    out[(size_t)l * 4 + pair * 2] = res.uv[l][0];
                    out[(size_t)l * 4 + pair * 2 + 1] = res.uv[l][1];
                }
            }
            mesh_free(&res); // empty when the stage failed
            if (!out) break;
        }
        if (out) mesh_attr_changed(next, a->name);
    }
    mb_set_template(keep_template);
    free(rgba);
    free(ch);
}

// I26: a deformer limited to a selection: each vertex moves by its weight (its input's position at 0). false: the
// selection is empty (the stage does nothing).
static bool sel_blend(const Modifier* md, const Mesh* cur, Mesh* next) {
    if (!md->sel_group[0] || md->type == MOD_BEVEL || !modifier_type_selectable(md->type)) return true;
    if (next->vert_count != cur->vert_count) return true; // not a deformation after all: as it came
    float* w = malloc(sizeof *w * (cur->vert_count ? cur->vert_count : 1));
    if (!w) return true;
    bool none = false;
    if (modifier_sel_weights(md, cur, w, &none)) {
        for (uint32_t v = 0; v < cur->vert_count; v++)
            next->co[v] = v3_add(cur->co[v], v3_scale(v3_sub(next->co[v], cur->co[v]), w[v]));
        mesh_update_positions(next);
    }
    free(w);
    return !none;
}

static bool run_stage(Scene* s, int object, const Modifier* md, const Mesh* cur, Mesh* next, EvalOpts o, bool keep_groups) {
    if (!run_stage_core(s, object, md, cur, next, o, keep_groups)) return false;
    if (!sel_blend(md, cur, next)) {
        mesh_free(next);
        memset(next, 0, sizeof *next);
        return false;
    }
    carry_colors(s, object, md, cur, next, o);
    return true;
}

// The revisions of a mesh's color attributes (the stages carry them: a painted color evaluates the stack again)
static uint64_t colors_key(const Mesh* m, uint64_t h) {
    for (int i = 0; m->attrs && i < m->attrs->count; i++)
        if (m->attrs->items[i].is_color) h = fnv(h, &m->attrs->items[i].revision, sizeof m->attrs->items[i].revision);
    return h;
}

// The Mesh Sequence Cache's frame mesh (abc_cache_evaluate writes a deformed copy: a shell of the mesh carries it)
static const Mesh* cache_stage(Scene* s, int object, Mesh* m, ModCache* mc) {
    Mesh sh = *m;
    sh.deformed = mc->cache_mesh;
    sh.deform_key = mc->cache_key;
    sh.deform_on = mc->cache_on;
    sh.deform_rev = mc->cache_rev;
    sh.deform_pending = false;
    bool ok = abc_cache_evaluate(s, object, &sh);
    mc->cache_mesh = sh.deformed;
    mc->cache_key = sh.deform_key;
    mc->cache_on = sh.deform_on;
    mc->cache_rev = sh.deform_rev;
    return ok && mc->cache_mesh && mc->cache_on ? mc->cache_mesh : NULL;
}

// The groups are needed up to the last stage that reads them (Armature, Displace with a group).
static int last_group_reader(const Scene* s, const int* st, int n) {
    int last = -1;
    for (int k = 0; k < n; k++) {
        const Modifier* md = &s->mods.items[st[k]];
        if (md->type == MOD_ARMATURE || md->type == MOD_TISSUE || (md->type == MOD_DISPLACE && md->displace.vgroup[0])) last = k;
        if (md->sel_group[0] && modifier_type_selectable(md->type)) last = k; // I26: its selection is a group
        if (md->type == MOD_TENSION && md->tension.vgroup[0]) last = k;         // I44
    }
    return last;
}

// Runs the stages st[from..n) on cur (borrowed) without a cache (the render and exporters). *res: the result (owned),
// NULL when nothing changed.
static bool run_stack(Scene* s, int object, const int* st, int from, int n, const Mesh* cur, EvalOpts o, Mesh** res) {
    *res = NULL;
    Mesh* owned = NULL;
    int last_reader = last_group_reader(s, st, n);
    for (int k = from; k < n; k++) {
        const Modifier* md = &s->mods.items[st[k]];
        if (md->type == MOD_MESH_SEQUENCE_CACHE) continue; // done by the caller (first stage)
        Mesh* next = calloc(1, sizeof *next);
        if (!next) break;
        if (!run_stage(s, object, md, cur, next, o, k < last_reader)) {
            mods_mesh_delete(next);
            continue;
        }
        if (owned) mods_mesh_delete(owned);
        owned = next;
        cur = next;
    }
    *res = owned;
    return owned != NULL;
}

// The active stages of an object, in stack order
static int active_stages(const Scene* s, int object, EvalOpts o, int* st, int cap) {
    int all[TL_MOD_MAX_PER_OBJECT];
    int n = mods_of_object(s, object, all, TL_MOD_MAX_PER_OBJECT), k = 0;
    for (int i = 0; i < n && k < cap; i++)
        if (stage_on(s, &s->mods.items[all[i]], o)) st[k++] = all[i];
    return k;
}

// Same faces in the same order: the installed copy only takes the new positions.
static bool same_topology(const Mesh* a, const Mesh* b) {
    if (a->vert_count != b->vert_count || a->loop_count != b->loop_count || a->face_count != b->face_count ||
        a->edge_count != b->edge_count || a->vgroup_count != b->vgroup_count)
        return false;
    return memcmp(a->loops, b->loops, sizeof *a->loops * a->loop_count) == 0 &&
           memcmp(a->face_size, b->face_size, sizeof *a->face_size * a->face_count) == 0 &&
           (!a->fflag || !b->fflag || memcmp(a->fflag, b->fflag, a->face_count) == 0) &&
           (!a->face_mat || !b->face_mat || memcmp(a->face_mat, b->face_mat, sizeof *a->face_mat * a->face_count) == 0) &&
           (!a->uv || !b->uv || memcmp(a->uv, b->uv, sizeof *a->uv * a->loop_count) == 0);
}

// The result becomes the mesh's deformed copy (its GPU buffers stay: the renderer replaces them).
static void install(Mesh* m, Mesh* res) {
    if (!m->deformed) m->deformed = calloc(1, sizeof *m->deformed);
    Mesh* d = m->deformed;
    if (!d) {
        mods_mesh_delete(res);
        m->deform_on = false;
        return;
    }
    if (d->used && same_topology(d, res)) {
        memcpy(d->co, res->co, sizeof *d->co * d->vert_count);
        // the attributes the stages wrote (the Burn and Wet Layer stages' every frame) go along with the positions
        struct MeshAttrs* at = d->attrs;
        d->attrs = res->attrs;
        res->attrs = at;
        mesh_update_positions(d);
        mods_mesh_delete(res);
    } else {
        GpuBuffer keep[5] = { d->vbo, d->ibo, d->ebo, d->tex_vbo, d->tex_ibo };
        mesh_free(d);
        *d = *res;
        free(res);
        d->vbo = keep[0];
        d->ibo = keep[1];
        d->ebo = keep[2];
        d->tex_vbo = keep[3];
        d->tex_ibo = keep[4];
        d->tex_key = 0;
        d->used = true;
        d->gpu_dirty = true;
        d->gpu_moved_only = false;
        d->ebo_stale = true;
        d->refcount = 0;
        d->uv_revision = m->uv_revision + 1000000u;
    }
    m->deform_on = true;
    m->deform_rev = 0; // not the mesh's topology: the Armature-only path copies it again if it takes over
    m->deform_key = 0;
    m->deform_arm = -1;
    m->deform_pending = false;
    m->deform_serial++;
}

// --- Stencil tables of Subdivision stages (ModStencil) ---

#define STENCIL_MAX_VERTS 40000 // larger inputs are not probed (the probes run the stage once per few colors)
#define STENCIL_AFTER_RUNS 2    // built once the stage ran this many times with the same topology and settings
#define STENCIL_DEPTH 4         // the coloring keeps same-colored vertices this many face rings apart

static void stencil_clear(ModStencil* st) {
    free(st->start);
    free(st->col);
    free(st->w);
    st->start = st->col = NULL;
    st->w = NULL;
    st->nin = st->nout = 0;
}

// The stages before k only move or rebuild geometry: none writes attributes that change from frame to frame (a
// simulated stage, geometry nodes, Tension...), so a stage's previous output keeps valid attributes and UVs.
// The deformers whose stage goes through mod_deform_begin / mod_deform_end (mod_mesh.h): they only move vertices and
// copy everything else of their input, so they can write into their previous output (mod_deform_into).
static bool deform_into_type(int type) {
    switch (type) {
    case MOD_DISPLACE: case MOD_DELTA_MUSH: case MOD_LATTICE: case MOD_NONLINEAR: case MOD_CLUSTER: case MOD_SOFT_MOD:
    case MOD_SHRINKWRAP: case MOD_WIRE: case MOD_PROXIMITY_WRAP: case MOD_SPLINE_WRAP: case MOD_SURFACE_DEFORM:
    case MOD_MESH_DEFORM:
        return true;
    default:
        return false;
    }
}

static bool plain_before(const Scene* s, const int* st, int k) {
    for (int q = 0; q < k; q++)
        switch (s->mods.items[st[q]].type) {
        case MOD_MIRROR: case MOD_ARMATURE: case MOD_SOLIDIFY: case MOD_SUBSURF: case MOD_TRIANGULATE: case MOD_WELD:
        case MOD_BEVEL: break;
        default:
            if (!deform_into_type(s->mods.items[st[q]].type)) return false;
        }
    return true;
}

// The faces of a mesh (counts and corners): two inputs with the same one give a stage the same output topology
static uint64_t topo_key(const Mesh* in) {
    uint64_t h = fnv(1469598103934665603ull, &in->vert_count, sizeof in->vert_count);
    h = fnv(h, &in->face_count, sizeof in->face_count);
    h = fnv(h, in->loops, sizeof *in->loops * in->loop_count);
    return fnv(h, in->face_size, sizeof *in->face_size * in->face_count);
}

// topo_key of a stage's input (and a hash of its creases), remembered while it is the same build of the same mesh
// (topo_stamp: mesh_rebuild and mesh_copy give a new one; the positions paths keep it) with the same counts
static const TopoMemo* topo_memo(ModCache* mc, int k, const Mesh* in) {
    TopoMemo* t = &mc->topo_memo[k];
    if (in == mc->own && in->topo_stamp) t->stamp = 0; // the object's own mesh: edited in place (creases) between builds
    else if (in->topo_stamp && t->stamp == in->topo_stamp && t->nv == in->vert_count && t->nf == in->face_count &&
        t->nl == in->loop_count && t->ne == in->edge_count)
        return t;
    t->stamp = in->topo_stamp, t->nv = in->vert_count, t->nf = in->face_count, t->nl = in->loop_count, t->ne = in->edge_count;
    t->topo = topo_key(in);
    t->crease = in->ecrease ? fnv(1469598103934665603ull, in->ecrease, sizeof(float) * in->edge_count) : 0;
    return t;
}

static uint64_t topo_key_of(ModCache* mc, int k, const Mesh* in) { return topo_memo(mc, k, in)->topo; }

// The stencil of a Subdivision stage: its input's topology and creases (the creases change the weights), its settings
static uint64_t stencil_key(ModCache* mc, int k, const Modifier* md, const Mesh* in) {
    const TopoMemo* t = topo_memo(mc, k, in);
    uint64_t h = fnv(t->topo, &t->crease, sizeof t->crease);
    return fnv(h, (const char*)md + offsetof(Modifier, mirror), sizeof *md - offsetof(Modifier, mirror));
}

// Greedy coloring of the vertices: two vertices within STENCIL_DEPTH face rings get different colors.
static int stencil_colors(const Mesh* m, int* color) {
    uint32_t nv = m->vert_count;
    uint32_t* vs = calloc((size_t)nv + 1, sizeof *vs);
    uint32_t* vf = malloc(sizeof *vf * (m->loop_count ? m->loop_count : 1));
    uint32_t* stamp = calloc(nv ? nv : 1, sizeof *stamp);
    uint32_t* fstamp = calloc(m->face_count ? m->face_count : 1, sizeof *fstamp);
    uint32_t* front = malloc(sizeof *front * (nv ? nv : 1));
    uint8_t* used = calloc(4096, 1);
    int ncolors = 0;
    if (!vs || !vf || !stamp || !fstamp || !front || !used) ncolors = -1;
    for (uint32_t l = 0; ncolors >= 0 && l < m->loop_count; l++) vs[m->loops[l] + 1]++;
    for (uint32_t v = 0; ncolors >= 0 && v < nv; v++) vs[v + 1] += vs[v];
    for (uint32_t f = 0; ncolors >= 0 && f < m->face_count; f++) {
        for (uint32_t i = 0; i < m->face_size[f]; i++) {
            uint32_t v = m->loops[m->face_start[f] + i];
            vf[vs[v] + stamp[v]++] = f;
        }
    }
    if (ncolors >= 0) memset(stamp, 0, sizeof *stamp * nv);
    uint32_t tick = 0;
    for (uint32_t v = 0; ncolors >= 0 && v < nv; v++) {
        tick++;
        uint32_t nf = 0, head = 0;
        front[nf++] = v;
        stamp[v] = tick;
        for (int d = 0; d < STENCIL_DEPTH; d++) { // one more face ring around what was found
            uint32_t end = nf;
            for (; head < end; head++) {
                uint32_t u = front[head];
                for (uint32_t k = vs[u]; k < vs[u + 1]; k++) {
                    uint32_t f = vf[k];
                    if (fstamp[f] == tick) continue;
                    fstamp[f] = tick;
                    for (uint32_t i = 0; i < m->face_size[f]; i++) {
                        uint32_t w = m->loops[m->face_start[f] + i];
                        if (stamp[w] != tick) stamp[w] = tick, front[nf++] = w;
                    }
                }
            }
        }
        memset(used, 0, 4096);
        for (uint32_t i = 0; i < nf; i++)
            if (front[i] < v && color[front[i]] < 4096) used[color[front[i]]] = 1;
        int c = 0;
        while (c < 4095 && used[c]) c++;
        color[v] = c;
        if (c + 1 > ncolors) ncolors = c + 1;
    }
    free(vs);
    free(vf);
    free(stamp);
    free(fstamp);
    free(front);
    free(used);
    return ncolors;
}

// The table of a Subdivision stage on in, checked against its real output out (the same frame). Probes: three
// colors at a time, their indicator in x, y, z, then (index + 1) of each vertex in another run: an output's weight
// for the one vertex of a color that reaches it and that vertex.
static bool stencil_build(ModStencil* st, const Modifier* md, const Mesh* in, const Mesh* out) {
    uint32_t nv = in->vert_count, nout = out->vert_count;
    int* color = malloc(sizeof *color * (nv ? nv : 1));
    vec3* pa = malloc(sizeof *pa * (nv ? nv : 1));
    vec3* pb = malloc(sizeof *pb * (nv ? nv : 1));
    vec3* oa = malloc(sizeof *oa * (nout ? nout : 1));
    vec3* ob = malloc(sizeof *ob * (nout ? nout : 1));
    uint32_t* cnt = calloc((size_t)nout + 1, sizeof *cnt);
    uint32_t cap = nout * 24, n = 0;
    uint32_t* row = malloc(sizeof *row * (cap ? cap : 1));
    uint32_t* col = malloc(sizeof *col * (cap ? cap : 1));
    float* w = malloc(sizeof *w * (cap ? cap : 1));
    int ncolors = color ? stencil_colors(in, color) : -1;
    bool ok = color && pa && pb && oa && ob && cnt && row && col && w && ncolors > 0 && ncolors < 4096;
    int lv = md->subsurf.levels;
    for (int c0 = 0; ok && c0 < ncolors; c0 += 3) {
        for (uint32_t v = 0; v < nv; v++) {
            float x[3];
            for (int ch = 0; ch < 3; ch++) x[ch] = color[v] == c0 + ch ? 1.0f : 0.0f;
            pa[v] = v3(x[0], x[1], x[2]);
            pb[v] = v3_scale(pa[v], (float)(v + 1));
        }
        ok = mod_subsurf_positions(in, pa, &md->subsurf, lv, oa, nout) && mod_subsurf_positions(in, pb, &md->subsurf, lv, ob, nout);
        for (uint32_t u = 0; ok && u < nout; u++)
            for (int ch = 0; ch < 3; ch++) {
                float a = v3_get(oa[u], ch);
                if (fabsf(a) < 1e-8f) continue;
                long long idx = llroundf(v3_get(ob[u], ch) / a) - 1;
                if (idx < 0 || idx >= (long long)nv || color[idx] != c0 + ch) {
                    ok = false; // two vertices of a color reach one output: not separable
                    break;
                }
                if (n == cap) {
                    cap *= 2;
                    uint32_t* r2 = realloc(row, sizeof *r2 * cap);
                    if (r2) row = r2;
                    uint32_t* c2 = realloc(col, sizeof *c2 * cap);
                    if (c2) col = c2;
                    float* w2 = realloc(w, sizeof *w2 * cap);
                    if (w2) w = w2;
                    if (!r2 || !c2 || !w2) {
                        ok = false;
                        break;
                    }
                }
                row[n] = u, col[n] = (uint32_t)idx, w[n] = a;
                n++;
                cnt[u + 1]++;
            }
    }
    if (ok) { // into rows (CSR)
        for (uint32_t u = 0; u < nout; u++) cnt[u + 1] += cnt[u];
        st->start = cnt;
        st->col = malloc(sizeof *st->col * (n ? n : 1));
        st->w = malloc(sizeof *st->w * (n ? n : 1));
        uint32_t* fill = malloc(sizeof *fill * (nout ? nout : 1));
        ok = st->col && st->w && fill;
        if (ok) {
            memcpy(fill, cnt, sizeof *fill * nout);
            for (uint32_t i = 0; i < n; i++) {
                uint32_t at = fill[row[i]]++;
                st->col[at] = col[i];
                st->w[at] = w[i];
            }
        }
        free(fill);
        cnt = NULL;
        st->nin = nv;
        st->nout = nout;
        // the table against the stage's own result for these positions
        float worst = 0.0f, size = v3_len(v3_sub(out->bmax, out->bmin)) + 1e-6f;
        for (uint32_t u = 0; ok && u < nout; u++) {
            vec3 p = v3(0, 0, 0);
            for (uint32_t k = st->start[u]; k < st->start[u + 1]; k++) p = v3_add(p, v3_scale(in->co[st->col[k]], st->w[k]));
            worst = fmaxf(worst, v3_len(v3_sub(p, out->co[u])));
        }
        ok = ok && worst <= 1e-5f * size;
    }
    if (!ok) stencil_clear(st);
    free(cnt);
    free(color);
    free(pa);
    free(pb);
    free(oa);
    free(ob);
    free(row);
    free(col);
    free(w);
    return ok;
}

typedef struct StencilJob {
    const ModStencil* st;
    const vec3* in;
    vec3* out;
} StencilJob;

#define STENCIL_CHUNK 4096

static void stencil_chunk(void* arg, int c) {
    const StencilJob* j = arg;
    const ModStencil* st = j->st;
    uint32_t u0 = (uint32_t)c * STENCIL_CHUNK, u1 = u0 + STENCIL_CHUNK < st->nout ? u0 + STENCIL_CHUNK : st->nout;
    for (uint32_t u = u0; u < u1; u++) {
        float x = 0, y = 0, z = 0;
        for (uint32_t k = st->start[u]; k < st->start[u + 1]; k++) {
            vec3 p = j->in[st->col[k]];
            float wk = st->w[k];
            x += wk * p.x, y += wk * p.y, z += wk * p.z;
        }
        j->out[u] = v3(x, y, z);
    }
}

static void stencil_apply(const ModStencil* st, const vec3* in, vec3* out) {
    StencilJob j = { st, in, out };
    int chunks = (int)((st->nout + STENCIL_CHUNK - 1) / STENCIL_CHUNK);
    if (chunks > 2) tl_parallel_for(chunks, stencil_chunk, &j);
    else for (int c = 0; c < chunks; c++) stencil_chunk(&j, c);
}

// A Mirror's output that runs again from frame to frame keeps its render data: the positions path updates it in place
static bool mirror_kept(const Scene* s, const ModCache* mc, const int* st, int k) {
    return s->mods.items[st[k]].type == MOD_MIRROR && mc->mirror_ok[k] == 1 && mc->mirror_runs[k] >= 2;
}

// mesh_update_positions of a positions path, timed for TLENDER_MOD_LOG
static void upd_positions(Mesh* m, int log, double* ms) {
    double t = log ? tl_time_seconds() : 0.0;
    mesh_update_positions(m);
    if (log) *ms += (tl_time_seconds() - t) * 1000.0;
}

// An intermediate stage's output written by a positions path skips mesh_update_positions while the next stage reads
// only its positions (the stencil, Armature, Solidify, Mirror and deformer paths): 10 ms of a 240 k-vertex chain. Any
// other reader (a full stage, the result copied) freshens it first.
static void fresh_cur(ModCache* mc, int sc, int log, double* ms) {
    if (sc < 0 || sc >= mc->nst || !mc->st[sc].stale) return;
    Mesh* m = mc->st[sc].out;
    if (m && m->rverts) upd_positions(m, log, ms);
    mc->st[sc].stale = false;
}

static void eval_stack(Scene* s, int object, bool edit) {
    Object* ob = &s->objects[object];
    Mesh* m = &s->meshes[ob->mesh];
    if (!m->mod_cache) {
        m->mod_cache = calloc(1, sizeof *m->mod_cache);
        if (!m->mod_cache) return;
        m->mod_cache->owner = -1;
    }
    ModCache* mc = m->mod_cache;
    EvalOpts o = { edit, false, true };
    mc->own = m;
    int st[TL_MOD_MAX_PER_OBJECT];
    int n = active_stages(s, object, o, st, TL_MOD_MAX_PER_OBJECT);
    if (s->deform_frozen && m->deform_on && m->deformed && mc->owner == object) return; // keeps its shape while dragging
    if (mc->owner != object) stages_drop(mc, 0);
    // The stages whose inputs are all as cached: the evaluation starts after the last of them
    uint64_t skey;
    Mesh* sk_tmp;
    const Mesh* cur = shapekey_input(m, mc, o, &skey, &sk_tmp); // the shape keys first
    int cur_sc = -1; // the cached stage whose output is cur (its derived data may wait: StageCache.stale)
    int from = 0;
    uint64_t h = base_key(m, object, o);
    h = fnv(h, &skey, sizeof skey);
    bool cache_first = n && s->mods.items[st[0]].type == MOD_MESH_SEQUENCE_CACHE;
    int k = 0;
    for (; k < n; k++) {
        uint64_t hk = stage_key(s, object, &s->mods.items[st[k]], cur, o, h);
        if (k == n - 1) {
            if (mc->owner == object && mc->key == hk && (mc->passthrough ? !m->deform_on : m->deform_on && m->deformed))
                return; // nothing changed
            break;
        }
        if (k >= mc->nst || mc->st[k].key != hk || (!mc->st[k].same && !mc->st[k].out) || (cache_first && k == 0)) break;
        h = hk;
        if (!mc->st[k].same) cur = mc->st[k].out, cur_sc = k;
        from = k + 1;
    }
    // The outputs of the stages that run again stay as topology templates (mb_set_template) when the mesh's data and
    // the modifiers are as before: after an Armature only the positions change from frame to frame.
    uint64_t tkey = fnv(1469598103934665603ull, &m->revision, sizeof m->revision);
    tkey = fnv(tkey, &m->uv_revision, sizeof m->uv_revision);
    tkey = fnv(tkey, &m->weight_revision, sizeof m->weight_revision);
    tkey = fnv(tkey, &m->shade_revision, sizeof m->shade_revision);
    tkey = fnv(tkey, &s->mods.revision, sizeof s->mods.revision);
    tkey = fnv(tkey, &n, sizeof n);
    tkey = colors_key(m, tkey);
    bool templates = g_templates_on && mc->owner == object && mc->tmpl_key == tkey;
    mc->tmpl_key = tkey;
    Mesh* tmpl[TL_MOD_MAX_PER_OBJECT] = { 0 };
    for (int q = from; q < mc->nst && q < TL_MOD_MAX_PER_OBJECT; q++) {
        if (templates) tmpl[q] = mc->st[q].out;
        else if (mc->st[q].out) mods_mesh_delete(mc->st[q].out);
        mc->st[q].out = NULL;
    }
    stages_drop(mc, from);
    int first_def = n; // the first stage that changes every frame: what follows it is not slimmed (templates)
    for (int q = 0; q < n && first_def == n; q++)
        if (s->mods.items[st[q]].type == MOD_ARMATURE || deform_into_type(s->mods.items[st[q]].type)) first_def = q;
    double t0 = tl_time_seconds();
    if (cache_first && from == 0) {
        const Mesh* c = cache_stage(s, object, m, mc);
        if (c) cur = c;
    }
    if (n > mc->cst) {
        StageCache* ns2 = realloc(mc->st, sizeof *ns2 * (size_t)n);
        if (!ns2) return;
        mc->st = ns2;
        mc->cst = n;
    }
    int last_reader = last_group_reader(s, st, n);
    Mesh* owned = NULL; // the last stage's output (not cached)
    bool in_place = false; // the last stage updated the installed result itself (a stencil)
    mc->ran = 0;
    // TLENDER_MOD_LOG: each stage that runs, its time, how (the full stage or a path that only moves positions) and
    // the vertices in and out, in the log (to find the stage that costs in a user's scene)
    if (g_mod_log < 0) g_mod_log = getenv("TLENDER_MOD_LOG") ? 1 : 0;
    int s_mod_log = g_mod_log;
    double st_t = s_mod_log ? tl_time_seconds() : 0.0;
    const char* st_path = NULL;
    uint32_t st_vin = 0;
    double st_upd = 0.0; // of it, mesh_update_positions
    for (k = from; k <= n; k++) {
        if (s_mod_log && k > from) { // the stage before this one is done
            const ModifierTypeInfo* ti = modifier_type_info(s->mods.items[st[k - 1]].type);
            double now = tl_time_seconds();
            tl_log(TL_LOG_WARN, "pilha %s: etapa %d %s %.2f ms (%s; normais %.2f ms), %u -> %u vértices", s->objects[object].name,
                   k - 1, ti ? ti->id : "?", (now - st_t) * 1000.0, st_path ? st_path : "cheia", st_upd, st_vin,
                   cur ? cur->vert_count : 0);
            st_upd = 0.0;
            st_t = now;
        }
        if (k == n) break;
        st_path = NULL;
        st_vin = cur ? cur->vert_count : 0;
        const Modifier* md = &s->mods.items[st[k]];
        uint64_t hk = stage_key(s, object, md, cur, o, h);
        h = hk;
        Mesh* next = NULL;
        bool same = true;
        bool next_stale = false;
        const Mesh* tp = k < n - 1 ? tmpl[k] : (m->deform_on && m->deformed && m->deformed->used ? m->deformed : NULL);
        // A Subdivision after a deformation, with the same topology as before: its stencil table on the new positions,
        // written into the previous output (the installed result for the last stage)
        ModStencil* sten = NULL;
        if (md->type == MOD_SUBSURF && k > first_def && templates && cur->vert_count <= STENCIL_MAX_VERTS) {
            if (!mc->sten[k]) mc->sten[k] = calloc(1, sizeof *mc->sten[k]);
            sten = mc->sten[k];
            uint64_t sk = sten ? stencil_key(mc, k, md, cur) : 0;
            if (sten && sten->key != sk) {
                stencil_clear(sten);
                sten->key = sk;
                sten->runs = 0;
                sten->failed = false;
            }
            if (sten && sten->start && sten->nin == cur->vert_count && tp && tp->vert_count == sten->nout) {
                Mesh* target = k < n - 1 ? tmpl[k] : m->deformed;
                stencil_apply(sten, cur->co, target->co);
                st_path = "stencil";
                tl_atomic_add(&g_stencil_hits, 1);
                if (k < n - 1 && !o.edit) next_stale = true; // the next stage reads only positions, or freshens it
                else upd_positions(target, s_mod_log, &st_upd);
                mc->ran++;
                if (k < n - 1) { // the template becomes this frame's output
                    tmpl[k] = NULL;
                    next = target;
                    same = false;
                } else { // the installed result was updated in place
                    m->deform_on = true;
                    m->deform_pending = false;
                    m->deform_serial++;
                    owned = NULL;
                    in_place = true;
                    continue;
                }
            }
        }
        // The Armature on the same input topology as before: deformed into its previous output (no copy of the mesh)
        if (!next && md->type == MOD_ARMATURE && templates && tp && tp != cur && tp->vert_count == cur->vert_count &&
            tp->face_count == cur->face_count && tp->loop_count == cur->loop_count && tp->vgroup_count == cur->vgroup_count &&
            memcmp(tp->loops, cur->loops, sizeof *cur->loops * cur->loop_count) == 0) {
            mat4 rel;
            int ai;
            const Armature* a = stage_armature(s, object, &rel, &ai);
            if (a && cur->vgroup_count) {
                Mesh* target = (Mesh*)tp;
                stage_armature_deform(&s->objects[object], a, rel, (Mesh*)cur, target->co);
                st_path = "no molde";
                if (k < n - 1 && !o.edit) next_stale = true; // the next stage reads only positions, or freshens it
                else upd_positions(target, s_mod_log, &st_upd);
                mc->ran++;
                if (k < n - 1) {
                    tmpl[k] = NULL;
                    next = target;
                    same = false;
                } else { // the installed result itself
                    m->deform_on = true;
                    m->deform_pending = false;
                    m->deform_serial++;
                    in_place = true;
                    continue;
                }
            }
        }
        // A Solidify after a deformation, on the same input topology as last time: only its previous output's positions
        // change (mod_solidify_positions, the same expressions as the stage), written into that output
        if (!next && md->type == MOD_SOLIDIFY && k > first_def && templates && tp && tp != cur && !md->sel_group[0] &&
            plain_before(s, st, k) && mc->topo_in[k] == topo_key_of(mc, k, cur)) {
            Mesh* target = (Mesh*)tp;
            if (cur->vert_count >= 20000) (void)mesh_adjacency((Mesh*)cur); // kept for mod_vertex_normals (same topology every frame)
            if (mod_solidify_positions(cur, &md->solidify, target->co, target->vert_count)) {
                st_path = "posições";
                tl_atomic_add(&g_solid_hits, 1);
                if (k < n - 1 && !o.edit) next_stale = true; // the next stage reads only positions, or freshens it
                else upd_positions(target, s_mod_log, &st_upd);
                mc->ran++;
                if (k < n - 1) {
                    tmpl[k] = NULL;
                    next = target;
                    same = false;
                } else { // the installed result itself
                    m->deform_on = true;
                    m->deform_pending = false;
                    m->deform_serial++;
                    in_place = true;
                    continue;
                }
            }
        }
        // A Mirror on the same input topology as last time, the same vertices merging: only its previous output's
        // positions change (mod_mirror_positions), written into that output. Its full run is ~20x slower (the mesh
        // built again: 6 ms of a 2000-vertex body every frame its face shape keys change).
        if (!next && md->type == MOD_MIRROR && templates && tp && tp != cur && mc->mirror_ok[k] == 1 && plain_before(s, st, k) &&
            mc->topo_in[k] == topo_key_of(mc, k, cur) && tp->rverts && tp->rvert_count == tp->loop_count) {
            Mesh* target = (Mesh*)tp;
            mat4 frame = ref_object(s, object, md->mirror.object) ? rel_frame(s, object, md->mirror.object) : mat4_identity();
            uint64_t mk = 0;
            vec3* pos = malloc(sizeof *pos * (target->vert_count ? target->vert_count : 1));
            if (pos && mod_mirror_positions(cur, &md->mirror, frame, pos, target->vert_count, &mk) && mk == mc->mirror_merged[k]) {
                memcpy(target->co, pos, sizeof *pos * target->vert_count);
                free(pos);
                st_path = "posições";
                if (k < n - 1 && !o.edit) next_stale = true; // the next stage reads only positions, or freshens it
                else upd_positions(target, s_mod_log, &st_upd);
                mc->ran++;
                if (mc->mirror_runs[k] < 255) mc->mirror_runs[k]++;
                if (k < n - 1) {
                    tmpl[k] = NULL;
                    next = target;
                    same = false;
                } else { // the installed result itself
                    m->deform_on = true;
                    m->deform_pending = false;
                    m->deform_serial++;
                    in_place = true;
                    continue;
                }
            } else {
                free(pos);
            }
        }
        // A deformer (Displace, Delta Mush, Lattice, Shrinkwrap...) on the same input topology as last time: it writes
        // straight into its previous output (mod_deform_into), without copying the mesh (a Displace after a
        // Subdivision + Solidify of 240 k vertices: 44 ms in full)
        bool deform_done = false;
        if (!next && deform_into_type(md->type) && templates && tp && tp != cur && !md->sel_group[0] &&
            plain_before(s, st, k) && mc->topo_in[k] == topo_key_of(mc, k, cur) && tp->vert_count == cur->vert_count &&
            tp->rverts && tp->rvert_count == tp->loop_count) {
            Mesh* target = (Mesh*)tp;
            Mesh view;
            if (cur->vert_count >= 20000) (void)mesh_adjacency((Mesh*)cur); // kept for mod_vertex_normals
            mod_deform_into(target->co, target->vert_count);
            bool moved = run_stage_core(s, object, md, cur, &view, o, k < last_reader);
            mod_deform_into(NULL, 0);
            deform_done = true;
            mc->ran++;
            if (moved) {
                st_path = "posições";
                tl_atomic_add(&g_deform_hits, 1);
                if (k < n - 1 && !o.edit) next_stale = true; // the next stage reads only positions, or freshens it
                else upd_positions(target, s_mod_log, &st_upd);
                if (k < n - 1) {
                    tmpl[k] = NULL;
                    next = target;
                    same = false;
                } else { // the installed result itself
                    m->deform_on = true;
                    m->deform_pending = false;
                    m->deform_serial++;
                    in_place = true;
                    continue;
                }
            } else {
                st_path = "posições, sem mudança";
            }
        }
        if (!next && !deform_done && md->type != MOD_MESH_SEQUENCE_CACHE) {
            // a full stage reads the whole input (a deformer only positions: its output is updated whole after)
            if (!deform_into_type(md->type)) fresh_cur(mc, cur_sc, s_mod_log, &st_upd);
            if (md->type == MOD_SOLIDIFY || md->type == MOD_MIRROR || deform_into_type(md->type)) mc->topo_in[k] = topo_key_of(mc, k, cur);
            next = calloc(1, sizeof *next);
            mb_set_template(templates ? tp : NULL);
            bool ran = next && run_stage(s, object, md, cur, next, o, k < last_reader);
            mb_set_template(NULL);
            if (ran) same = false;
            else if (next) {
                mods_mesh_delete(next);
                next = NULL;
            }
            mc->ran++;
            if (md->type == MOD_MIRROR && next) { // its positions path checked against this run (mod_mirror_positions)
                if (mc->mirror_runs[k] < 255) mc->mirror_runs[k]++;
                vec3* pos = malloc(sizeof *pos * (next->vert_count ? next->vert_count : 1));
                uint64_t mk = 0;
                bool ok = pos && mod_mirror_positions(cur, &md->mirror,
                                                      ref_object(s, object, md->mirror.object) ? rel_frame(s, object, md->mirror.object)
                                                                                              : mat4_identity(),
                                                      pos, next->vert_count, &mk);
                for (uint32_t v = 0; ok && v < next->vert_count; v++) {
                    vec3 d = v3_sub(pos[v], next->co[v]);
                    ok = v3_dot(d, d) <= 1e-12f;
                }
                free(pos);
                mc->mirror_ok[k] = ok ? 1 : -1;
                mc->mirror_merged[k] = mk;
            }
            if (sten && next && !sten->start && !sten->failed && ++sten->runs >= STENCIL_AFTER_RUNS) {
                sten->failed = !stencil_build(sten, md, cur, next);
                tl_atomic_add(&g_stencil_builds, 1);
                if (sten->failed) tl_atomic_add(&g_stencil_fails, 1);
            }
        }
        if (k < n - 1) {
            mc->st[k].key = hk;
            mc->st[k].same = same;
            mc->st[k].out = next;
            mc->st[k].stale = next && next_stale;
            mc->nst = k + 1;
            if (next) cur = next, cur_sc = k;
            // a cached output is slimmed once the next stage has read it
            if (k > 0 && k - 1 < first_def && !mc->st[k - 1].same && mc->st[k - 1].out && mc->st[k - 1].out != cur &&
                !mirror_kept(s, mc, st, k - 1))
                slim(mc->st[k - 1].out);
        } else {
            owned = next;
        }
    }
    for (int q = 0; q + 1 < n && q < mc->nst && q < first_def; q++)
        if (mc->st[q].out && mc->st[q].out->rvert_count && !mirror_kept(s, mc, st, q)) slim(mc->st[q].out);
    for (int q = 0; q < TL_MOD_MAX_PER_OBJECT; q++)
        if (tmpl[q]) mods_mesh_delete(tmpl[q]);
    mc->owner = object;
    mc->key = h;
    if (!owned && cur != m && !in_place) fresh_cur(mc, cur_sc, s_mod_log, &st_upd); // copied below as the result
    Mesh* res = owned;
    if (!res && cur != m && !in_place) { // the last stage changed nothing: the result is what came before it (a full copy)
        res = calloc(1, sizeof *res);
        if (res) mod_copy_mesh(res, cur);
    }
    if (res) install(m, res);
    else if (!in_place) m->deform_on = false;
    mc->passthrough = !res && !in_place;
    mc->ms = (tl_time_seconds() - t0) * 1000.0;
    mc->evals++;
}

static void cage_wire_clear(Mesh* m) {
    if (!m->cage_epoly) return;
    free(m->cage_wco);
    free(m->cage_epoly);
    free(m->cage_quad);
    m->cage_wco = NULL;
    m->cage_epoly = NULL;
    m->cage_quad = NULL;
    m->cage_wco_count = m->cage_wco_cap = m->cage_epoly_cap = m->cage_quad_cap = 0;
    m->cage_eseg = m->cage_fsub = 0;
    m->cage_serial++;
}

static void cage_clear(Mesh* m) {
    cage_wire_clear(m);
    if (!m->cage_count) return;
    m->cage_count = 0;
    m->cage_serial++;
}

static bool grow_u32(uint32_t** p, uint32_t* cap, size_t n) {
    if (*cap >= n) return true;
    uint32_t* q = realloc(*p, sizeof *q * n);
    if (!q) return false;
    *p = q;
    *cap = (uint32_t)n;
    return true;
}

// On Cage over a Subdivision: where the original edges and faces went on the subdivided surface, from the numbering of
// mod_subsurf (the midpoint of edge e of a level is vertex nv + e, its halves the edges 2e and 2e + 1; the faces of
// a level are the corners of the one before, so a face's descendants are one contiguous run). `sub` is the
// Subdivision's result, `src` the cage stage's (its first vertices are sub's). Mismatch (a stage before the
// Subdivision changed the topology): no wire, the cage stays straight.
static void cage_wire_update(Mesh* m, const Mesh* sub, const Mesh* src, int levels) {
    if (levels < 1 || levels > 6 || !m->edge_count || !m->face_count) {
        cage_wire_clear(m);
        return;
    }
    uint64_t nv = m->vert_count, ne = m->edge_count, nf = m->face_count, nl = m->loop_count;
    uint64_t lv_nv[7], lv_ne[7];
    for (int i = 0; i <= levels; i++) {
        lv_nv[i] = nv;
        lv_ne[i] = ne;
        uint64_t nv2 = nv + ne + nf, ne2 = 2 * ne + nl, nf2 = nl, nl2 = 4 * nl;
        nv = nv2, ne = ne2, nf = nf2, nl = nl2;
    }
    uint64_t want_v = lv_nv[levels], q = 1;
    for (int i = 1; i < levels; i++) q *= 4;
    uint64_t want_f = (uint64_t)m->loop_count * q;
    if (sub->vert_count != want_v || sub->face_count != want_f || src->vert_count < want_v || want_v > UINT32_MAX) {
        cage_wire_clear(m);
        return;
    }
    uint32_t seg = 1u << levels;
    size_t np = (size_t)m->edge_count * (seg + 1);
    bool ok = grow_u32(&m->cage_epoly, &m->cage_epoly_cap, np);
    if (ok && m->cage_wco_cap < want_v) {
        vec3* p = realloc(m->cage_wco, sizeof *p * want_v);
        if (p) m->cage_wco = p, m->cage_wco_cap = (uint32_t)want_v;
        else ok = false;
    }
    if (ok && m->cage_quad_cap < want_f) {
        uint32_t(*p)[4] = realloc(m->cage_quad, sizeof *p * want_f);
        if (p) m->cage_quad = p, m->cage_quad_cap = (uint32_t)want_f;
        else ok = false;
    }
    if (!ok) {
        cage_wire_clear(m);
        return;
    }
    bool topo = m->cage_eseg != seg || m->cage_fsub != (uint32_t)q || m->cage_wco_count != want_v;
    if (topo) {
        // edge e at level i: its descendants are (e << i) + j, each with its midpoint lv_nv[i] + that edge, at
        // position (2j + 1) << (levels - i - 1) of the polyline
        for (uint32_t e = 0; e < m->edge_count; e++) {
            uint32_t* p = m->cage_epoly + (size_t)e * (seg + 1);
            p[0] = m->edges[e][0];
            p[seg] = m->edges[e][1];
            for (int i = 0; i < levels; i++)
                for (uint32_t j = 0; j < (1u << i); j++)
                    p[(2 * j + 1) << (levels - i - 1)] = (uint32_t)(lv_nv[i] + ((uint64_t)e << i) + j);
        }
        for (uint32_t f = 0; f < sub->face_count; f++) {
            uint32_t s = sub->face_start[f];
            for (int k = 0; k < 4; k++) m->cage_quad[f][k] = sub->face_size[f] == 4 ? sub->loops[s + k] : sub->loops[s];
        }
        m->cage_eseg = seg;
        m->cage_fsub = (uint32_t)q;
        m->cage_face_point = (uint32_t)(lv_nv[0] + lv_ne[0]);
        m->cage_wco_count = (uint32_t)want_v;
        m->cage_serial++;
    }
    if (!topo && memcmp(m->cage_wco, src->co, sizeof *src->co * want_v) == 0) return;
    memcpy(m->cage_wco, src->co, sizeof *src->co * want_v);
    m->cage_serial++;
}

// On Cage (Blender's show_on_cage): Edit Mode shows and picks the vertices where the last active stage with On Cage puts
// them (the stages up to it support mapping: their results begin with their inputs' vertices).
static void update_cage(Scene* s, int object, Mesh* m) {
    ModCache* mc = m->mod_cache;
    EvalOpts o = { true, false, true };
    int st[TL_MOD_MAX_PER_OBJECT];
    int n = active_stages(s, object, o, st, TL_MOD_MAX_PER_OBJECT), ck = -1;
    for (int k = 0; k < n; k++) {
        const Modifier* md = &s->mods.items[st[k]];
        if (!modifier_type_cage(md->type)) break;
        if (md->flags & MODF_CAGE) ck = k;
    }
    const Mesh* src = NULL;
    if (ck >= 0 && mc && mc->owner == object) {
        if (ck == n - 1) src = m->deform_on ? m->deformed : NULL;
        else
            for (int k = ck; k >= 0 && !src; k--)
                if (k < mc->nst && !mc->st[k].same && mc->st[k].out) src = mc->st[k].out;
    }
    if (!src || src->vert_count < m->vert_count || !m->vert_count) {
        cage_clear(m);
        return;
    }
    // the one Subdivision among the cage stages (two in a row: the second's numbering is not the original edges')
    int sk = -1, subs = 0;
    for (int k = 0; k <= ck; k++)
        if (s->mods.items[st[k]].type == MOD_SUBSURF) sk = k, subs++;
    const Mesh* sub = NULL;
    if (subs == 1) {
        if (sk == n - 1) sub = m->deform_on ? m->deformed : NULL;
        else if (sk < mc->nst && !mc->st[sk].same) sub = mc->st[sk].out;
    }
    if (sub) cage_wire_update(m, sub, src, s->mods.items[st[sk]].subsurf.levels);
    else cage_wire_clear(m);
    if (m->cage_cap < m->vert_count) {
        vec3* p = realloc(m->cage_co, sizeof *p * m->vert_count);
        if (!p) {
            cage_clear(m);
            return;
        }
        m->cage_co = p;
        m->cage_cap = m->vert_count;
    }
    if (m->cage_count == m->vert_count && memcmp(m->cage_co, src->co, sizeof *src->co * m->vert_count) == 0) return;
    memcpy(m->cage_co, src->co, sizeof *src->co * m->vert_count);
    m->cage_count = m->vert_count;
    m->cage_serial++;
}

static void slot_swap(Mesh* m, ModSlot* sl) {
#define SWAP_FIELD(T, a, b) do { T t_ = (a); (a) = (b); (b) = t_; } while (0)
    SWAP_FIELD(ModCache*, m->mod_cache, sl->mc);
    SWAP_FIELD(Mesh*, m->deformed, sl->deformed);
    SWAP_FIELD(bool, m->deform_on, sl->deform_on);
    SWAP_FIELD(bool, m->deform_pending, sl->deform_pending);
    SWAP_FIELD(uint64_t, m->deform_key, sl->deform_key);
    SWAP_FIELD(uint32_t, m->deform_rev, sl->deform_rev);
    SWAP_FIELD(uint32_t, m->deform_serial, sl->deform_serial);
    SWAP_FIELD(int, m->deform_arm, sl->deform_arm);
#undef SWAP_FIELD
}

// The slot of a secondary object on its mesh (made when missing); NULL without memory.
static ModSlot* slot_of(Mesh* m, int object) {
    if (!m->mod_cache) {
        m->mod_cache = calloc(1, sizeof *m->mod_cache);
        if (!m->mod_cache) return NULL;
        m->mod_cache->owner = -1;
    }
    ModCache* mc = m->mod_cache;
    ModSlot* free_slot = NULL;
    for (int k = 0; k < mc->nslots; k++) {
        if (mc->slots[k].object == object) return &mc->slots[k];
        if (mc->slots[k].object < 0 && !free_slot) free_slot = &mc->slots[k];
    }
    if (!free_slot) {
        ModSlot* ns = realloc(mc->slots, sizeof *ns * (size_t)(mc->nslots + 1));
        if (!ns) return NULL;
        mc->slots = ns;
        free_slot = &ns[mc->nslots++];
        memset(free_slot, 0, sizeof *free_slot);
        free_slot->deform_arm = -1;
    }
    free_slot->object = object;
    return free_slot;
}

// primary: the first object of the mesh that goes through the stack (-1: unknown, the object is taken as the first).
static void eval_object(Scene* s, int object, bool edit, int primary) {
    Mesh* m = &s->meshes[s->objects[object].mesh];
    ModSlot* sl = !edit && primary >= 0 && primary != object ? slot_of(m, object) : NULL;
    if (sl) { // a linked duplicate: its own cache and result, the mesh's cage left to the first object
        slot_swap(m, sl);
        eval_stack(s, object, edit);
        slot_swap(m, sl);
        return;
    }
    eval_stack(s, object, edit);
    if (edit) update_cage(s, object, m);
    else cage_clear(m);
}

// The first object (in object order) of each mesh that goes through the stack; the slots of objects that left their
// mesh, became its first object or no longer use the stack are freed. first: mesh_cap entries.
static void mods_primaries(const Scene* s, int edit_object, int* first) {
    for (int i = 0; i < s->mesh_cap; i++) first[i] = -1;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type != OBJ_MESH || o->mesh < 0 || o->mesh >= s->mesh_cap || first[o->mesh] >= 0) continue;
        if (mods_object_uses_stack(s, i, i == edit_object || o->in_edit)) first[o->mesh] = i;
    }
    for (int mi = 0; mi < s->mesh_cap; mi++) {
        ModCache* mc = s->meshes[mi].used ? s->meshes[mi].mod_cache : NULL;
        for (int k = 0; mc && k < mc->nslots; k++) {
            int ob = mc->slots[k].object;
            if (ob < 0) continue;
            if (ob >= s->object_count || s->objects[ob].mesh != mi || ob == first[mi] ||
                !mods_object_uses_stack(s, ob, ob == edit_object || s->objects[ob].in_edit))
                mc->slots[k].object = -1;
        }
    }
}

const Mesh* mods_object_result(const Mesh* m, int object) {
    const ModCache* mc = m->mod_cache;
    for (int k = 0; mc && k < mc->nslots; k++)
        if (mc->slots[k].object == object) return mc->slots[k].deform_on && mc->slots[k].deformed ? mc->slots[k].deformed : m;
    return NULL;
}

int mods_slot_meshes(const Mesh* m, Mesh** out, int cap) {
    const ModCache* mc = m->mod_cache;
    int n = 0;
    for (int k = 0; mc && k < mc->nslots; k++)
        if (mc->slots[k].deformed) {
            if (n < cap) out[n] = mc->slots[k].deformed;
            n++;
        }
    return n;
}

// --- Stacks on the thread pool ---
// A stack that reads nothing outside its own object but placements (no other mesh, no simulation, no global table)
// and whose mesh no other object uses runs on its own: such stacks of one evaluation (a character's clothes, eyes,
// laces...) run on the thread pool, one object per item, before the others. Each one runs the same function on its
// own data, so the result is the serial one bit for bit. Only the stage types checked for shared state go: Mirror (its
// mirror object's matrix is read, not its mesh), Armature, Solidify, Subdivision, Triangulate, Bevel and the deformers
// Displace, Delta Mush, Nonlinear, Cluster and Soft Mod. A large mesh (or result) already splits its own work among the
// threads (nested pool calls run serially): it stays in the serial pass.
#define MODS_PAR_MAX_VERTS 20000
static int g_par_last; // stacks run on the pool by the last mods_evaluate (mods_parallel_last)

static bool par_safe(const Scene* s, int object) {
    const Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0 || o->in_edit || o->cache_modifier) return false;
    const Mesh* m = &s->meshes[o->mesh];
    if (m->vert_count > MODS_PAR_MAX_VERTS) return false;
    // a result that came out large (a Subdivision of a 6 k-vertex shirt: 46 k) splits its stages among the threads in
    // the serial pass; on one pool thread it was 9 ms while the others waited
    if (m->deform_on && m->deformed && m->deformed->vert_count > MODS_PAR_MAX_VERTS) return false;
    int idx[TL_MOD_MAX_PER_OBJECT];
    int nidx = mods_of_object(s, object, idx, TL_MOD_MAX_PER_OBJECT);
    if (nidx < mods_count_of(s, object)) return false; // more than a stack holds
    for (int q = 0; q < nidx; q++) {
        const Modifier* md = &s->mods.items[idx[q]];
        switch (md->type) {
        // the mirror object: only its placement (the matrices the rig graph wrote before), never its mesh
        case MOD_MIRROR: case MOD_ARMATURE: case MOD_SOLIDIFY: case MOD_SUBSURF: case MOD_TRIANGULATE: case MOD_BEVEL: break;
        // deformers that read their own mesh and other objects' placements only
        case MOD_DISPLACE: case MOD_DELTA_MUSH: case MOD_NONLINEAR: case MOD_CLUSTER: case MOD_SOFT_MOD: break;
        default: return false;
        }
        if (g_stage_hooks[md->type].run) return false; // a simulated stage
    }
    return true;
}

typedef struct ParStacks {
    Scene* s;
    const int* objects;
    const int* first;
    double* seconds;
    uint8_t* ran;
} ParStacks;

static void par_stack_run(void* arg, int k) {
    ParStacks* p = arg;
    int i = p->objects[k];
    double t0 = tl_time_seconds();
    uint32_t before = mods_eval_count(p->s, i);
    eval_object(p->s, i, false, p->first[p->s->objects[i].mesh]);
    p->ran[k] = mods_eval_count(p->s, i) != before;
    p->seconds[k] = tl_time_seconds() - t0;
}

// Runs the independent stacks on the pool (marked done in state); false when there were fewer than two.
static bool mods_evaluate_parallel(Scene* s, int edit_object, const int* first, uint8_t* state) {
    int n = s->object_count, mode = scene_eval_parallel_mode(s);
    g_par_last = 0;
    if (mode == SCENE_PARALLEL_OFF || tl_pool_threads() < 2 || n < 2) return false;
    int* users = calloc((size_t)(s->mesh_cap ? s->mesh_cap : 1), sizeof *users);
    int* list = malloc(sizeof *list * (size_t)n);
    double* sec = malloc(sizeof *sec * (size_t)n);
    uint8_t* ran = malloc((size_t)n);
    int count = 0;
    if (users && list && sec && ran) {
        for (int i = 0; i < n; i++)
            if (s->objects[i].mesh >= 0 && s->objects[i].mesh < s->mesh_cap && s->objects[i].type == OBJ_MESH) users[s->objects[i].mesh]++;
        for (int i = 0; i < n; i++) {
            const Object* o = &s->objects[i];
            if (i == edit_object || o->type != OBJ_MESH || o->mesh < 0 || o->mesh >= s->mesh_cap || users[o->mesh] != 1) continue;
            if (par_safe(s, i) && mods_object_uses_stack(s, i, false)) list[count++] = i;
        }
    }
    bool par = count >= 2;
    g_par_last = par ? count : 0;
    if (par) {
        ParStacks job = { s, list, first, sec, ran };
        tl_parallel_for(count, par_stack_run, &job);
        for (int k = 0; k < count; k++) {
            state[list[k]] = 2;
            if (ran[k]) scene_eval_node(s, list[k], SCENE_NODE_MODIFIERS, sec[k]);
        }
    }
    free(users);
    free(list);
    free(sec);
    free(ran);
    return par;
}

void mods_evaluate(Scene* s, int edit_object) {
    int n = s->object_count;
    for (int i = 0; i < n; i++) { // On Cage: a mesh not evaluated in Edit Mode shows its own positions
        Object* o = &s->objects[i];
        if (o->type != OBJ_MESH || o->mesh < 0 || !s->meshes[o->mesh].cage_count) continue;
        if (!(i == edit_object || o->in_edit) || !mods_object_uses_stack(s, i, true)) cage_clear(&s->meshes[o->mesh]);
    }
    if (!s->mods.count) return;
    mods_sync_instances(s); // I26: an instanced modifier changed by hand is copied to its group first
    uint8_t* state = calloc((size_t)(n ? n : 1), 1); // 0 to do, 1 visiting, 2 done
    int* stack = malloc(sizeof *stack * (size_t)(n ? n : 1) * 2);
    int* first = malloc(sizeof *first * (size_t)(s->mesh_cap ? s->mesh_cap : 1));
    if (!state || !stack || !first) {
        free(state);
        free(stack);
        free(first);
        return;
    }
    mods_primaries(s, edit_object, first);
    mods_evaluate_parallel(s, edit_object, first, state);
    for (int root = 0; root < n; root++) {
        if (state[root] || !mods_object_uses_stack(s, root, root == edit_object || s->objects[root].in_edit) || s->objects[root].mesh < 0) continue;
        // Depth first over the referenced objects that also go through the stack (a cycle is cut where it closes)
        int sp = 0;
        stack[sp++] = root;
        state[root] = 1;
        while (sp) {
            int i = stack[sp - 1];
            int pending = -1;
            int own[TL_MOD_MAX_PER_OBJECT];
            int nown = mods_of_object(s, i, own, TL_MOD_MAX_PER_OBJECT);
            for (int q = 0; q < nown && pending < 0; q++) {
                const Modifier* md = &s->mods.items[own[q]];
                int refs[4];
                int nr = modifier_refs(md, refs);
                for (int r = 0; r < nr && pending < 0; r++) {
                    int j = refs[r];
                    if (j < 0 || j >= n || state[j] || !mods_object_uses_stack(s, j, j == edit_object || s->objects[j].in_edit) || s->objects[j].mesh < 0) continue;
                    pending = j;
                }
            }
            if (pending >= 0) {
                state[pending] = 1;
                stack[sp++] = pending;
                continue;
            }
            double t0 = tl_time_seconds();
            uint32_t before = mods_eval_count(s, i);
            eval_object(s, i, i == edit_object || s->objects[i].in_edit, first[s->objects[i].mesh]);
            if (mods_eval_count(s, i) != before) scene_eval_node(s, i, SCENE_NODE_MODIFIERS, tl_time_seconds() - t0); // it ran
            state[i] = 2;
            sp--;
        }
    }
    free(state);
    free(stack);
    free(first);
}

static bool eval_full(Scene* s, int object, EvalOpts o, Mesh** res) {
    *res = NULL;
    Object* ob = &s->objects[object];
    if (ob->type != OBJ_MESH || ob->mesh < 0) return false;
    Mesh* m = &s->meshes[ob->mesh];
    int st[TL_MOD_MAX_PER_OBJECT];
    int n = active_stages(s, object, o, st, TL_MOD_MAX_PER_OBJECT);
    if (!n) return false;
    uint64_t skey;
    Mesh* sk_tmp;
    const Mesh* start = shapekey_input(m, NULL, o, &skey, &sk_tmp);
    Mesh* cache_copy = NULL;
    int from = 0;
    if (s->mods.items[st[0]].type == MOD_MESH_SEQUENCE_CACHE) {
        from = 1;
        const Mesh* e = object_eval_mesh(s, ob); // the cache's frame (or the viewport's result starting from it)
        if (m->deform_on && m->deformed && !mods_object_uses_stack(s, object, false)) start = e;
        else if (m->mod_cache && m->mod_cache->cache_mesh && m->mod_cache->cache_on) start = m->mod_cache->cache_mesh;
    }
    bool changed = run_stack(s, object, st, from, n, start, o, res);
    if (!changed && start != m) {
        cache_copy = calloc(1, sizeof *cache_copy);
        if (cache_copy) mod_copy_mesh(cache_copy, start);
        *res = cache_copy;
        changed = cache_copy != NULL;
    }
    if (sk_tmp) {
        mesh_free(sk_tmp);
        free(sk_tmp);
    }
    return changed;
}

bool mod_eval_single(Scene* s, int object, const Modifier* md, const Mesh* in, Mesh* out, bool render) {
    EvalOpts o = { false, render, true };
    memset(out, 0, sizeof *out);
    if (md->type == MOD_MESH_SEQUENCE_CACHE) {
        const Mesh* e = object_eval_mesh(s, &s->objects[object]);
        if (e == in) return false;
        mod_copy_mesh(out, e);
        return true;
    }
    return run_stage(s, object, md, in, out, o, true);
}

static bool render_differs(const Scene* s, int object) {
    for (int i = 0; i < s->mods.count; i++) {
        const Modifier* md = &s->mods.items[i];
        if (md->object != object) continue;
        if (((md->flags & MODF_VIEWPORT) != 0) != ((md->flags & MODF_RENDER) != 0)) return true;
        if (md->type == MOD_SUBSURF && md->subsurf.levels != md->subsurf.render_levels && (md->flags & MODF_RENDER)) return true;
        if (md->type == MOD_SCREW && md->screw.steps != md->screw.render_steps && (md->flags & MODF_RENDER)) return true;
    }
    return false;
}

Mesh* mods_eval_render(Scene* s, int object) {
    if (object < 0 || object >= s->object_count || !render_differs(s, object)) return NULL;
    EvalOpts o = { false, true, true };
    Mesh* res = NULL;
    if (!eval_full(s, object, o, &res)) {
        // the render shows the mesh itself (every modifier off in the render): a copy keeps the API simple
        Object* ob = &s->objects[object];
        if (ob->mesh < 0) return NULL;
        res = calloc(1, sizeof *res);
        if (res) mod_copy_mesh(res, &s->meshes[ob->mesh]);
    }
    return res;
}

Mesh* mods_eval_export(Scene* s, int object, bool with_deform, bool render) {
    if (object < 0 || object >= s->object_count || !mods_count_of(s, object)) return NULL;
    EvalOpts o = { false, render, with_deform };
    Mesh* res = NULL;
    return eval_full(s, object, o, &res) ? res : NULL;
}

// The cache of an object's stack: its mesh's, or its slot's on a shared mesh (NULL: none yet)
static const ModCache* object_cache(const Scene* s, int object) {
    if (object < 0 || object >= s->object_count || s->objects[object].mesh < 0) return NULL;
    const ModCache* mc = s->meshes[s->objects[object].mesh].mod_cache;
    if (!mc) return NULL;
    if (mc->owner == object) return mc;
    for (int k = 0; k < mc->nslots; k++)
        if (mc->slots[k].object == object) return mc->slots[k].mc && mc->slots[k].mc->owner == object ? mc->slots[k].mc : NULL;
    return NULL;
}

double mods_last_ms(const Scene* s, int object) {
    const ModCache* mc = object_cache(s, object);
    return mc ? mc->ms : 0.0;
}

int mods_last_ran(const Scene* s, int object) {
    const ModCache* mc = object_cache(s, object);
    return mc ? mc->ran : 0;
}

void mods_evaluate_object(Scene* s, int object, int edit_object) {
    if (object < 0 || object >= s->object_count || s->objects[object].mesh < 0) return;
    bool edit = object == edit_object || s->objects[object].in_edit;
    if (!mods_object_uses_stack(s, object, edit)) return;
    int primary = -1;
    for (int i = 0; i < s->object_count && primary < 0; i++)
        if (s->objects[i].type == OBJ_MESH && s->objects[i].mesh == s->objects[object].mesh &&
            mods_object_uses_stack(s, i, i == edit_object || s->objects[i].in_edit))
            primary = i;
    eval_object(s, object, edit, primary);
}

uint32_t mods_eval_count(const Scene* s, int object) {
    const ModCache* mc = object_cache(s, object);
    return mc ? mc->evals : 0;
}

int mods_parallel_last(void) { return g_par_last; }

uint32_t mods_solidify_fast_hits(void) { return (uint32_t)tl_atomic_load(&g_solid_hits); }
uint32_t mods_deform_fast_hits(void) { return (uint32_t)tl_atomic_load(&g_deform_hits); }

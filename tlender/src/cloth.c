// Cloth and soft bodies in the scene (cloth.h): the runtime of each simulated modifier, its stage in the modifier stack
// and its simulation types (sim.h: "CLOTH", "SOFTBODY").
//
// A frame: scene_evaluate runs the modifier stacks; the cloth stage records its input (in world space: the pins follow
// it) and shows the simulated shape it has for this frame (or lets the input through). Then the GEOMETRY stage of the
// simulations (cloth_evaluate) moves the solver to the frame: the start frame resets it to the input, a cached frame is
// shown as it is, the frame after the live state steps (the pins' targets and the colliders interpolated from the last
// frame's to this one's), anything else waits for sim_catch_up (app_set_frame: a jump simulates the frames between, as
// by playing). When the shown shape changed the object's stack is evaluated again from the cloth stage on.
//
// The cache keeps every simulated frame's positions (world space) within the modifier's memory budget, with a hash of
// what the frame was simulated from (the pins' input and the colliders' positions): a cached frame whose inputs changed
// since (an edited animation, a moved collider) is outdated and the cache is cut there. The settings' and the topology's
// hashes reset it all. Bake fills the range and freezes it until Free Bake.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "cloth.h"
#include "cloth_tear.h"
#include "i18n.h"
#include "icons_raster.h"
#include "mesh.h"
#include "mod_mesh.h"
#include "modifier.h"
#include "modifier_eval.h"
#include "modifier_types.h"
#include "platform.h"
#include "scene.h"
#include "sim.h"
#include "sim_bake.h"
#include "simcache.h"
#include "tasks.h"

#define CLOTH_NO_FRAME (-2147483647)

typedef struct ClothCollider {
    int object;
    uint32_t mesh_rev, vert_count;
    uint32_t (*tris)[3];
    int tri_count;
    vec3* prev; // world positions at the live frame
    vec3* cur;  // this frame's
    bool single;
    bool seen;
} ClothCollider;

struct ClothRuntime {
    const Scene* scene;
    char object[TL_NAME_LEN];
    char mod[TL_MOD_NAME_LEN];
    int type;          // MOD_CLOTH / MOD_SOFTBODY
    // The stage's input this frame (world space)
    int in_frame;
    int in_verts;
    vec3* in_pos;
    mat4 in_world;
    uint64_t in_topo;
    Mesh* in_mesh;     // a copy of the input (built from when the topology or the settings change)
    uint64_t in_mesh_topo;
    // The solver
    ClothSim* sim;
    uint64_t sim_topo, sim_settings;
    int live;          // the solver state's frame
    int prev_frame;    // the frame tgt_prev and the colliders' prev positions are from (the last evaluated)
    int out_src;       // the cached frame the shown shape came from
    vec3 att_off[2];   // a rope's attached ends: their offsets from their objects
    bool att_set[2];
    vec3* tgt_prev;    // the pins' targets at the live frame
    ClothCollider* col;
    int col_count, col_cap;
    ClothColliders cset;
    uint64_t col_hash; // the colliders' positions this frame (part of the cache key)
    PhysWorld world;
    // The cache: frame f's positions in frames[f - start] (NULL: not simulated)
    int start, end;
    vec3** frames;
    uint64_t* frame_hash;
    int frame_cap;
    size_t bytes;
    bool baked, outdated, over_budget;
    // The bake on disk (plan item S3): the instance's .tlsim. Read from while baked (the frames are not kept here: the
    // program's one memory budget holds them), written to while a bake runs; kept open, unused, after a bake that was
    // interrupted (the next bake goes on from it).
    SimCache* disk;
    bool baking, bake_broken;
    int disk_gen;       // simcache_generation() + 1 when the file was last looked for
    uint64_t in_shape;  // the input's topology without the revision counters: the same in another session
    // S20: the tear (cloth_tear.h). The stage's input is the mesh split along the path (in_verts, in_pos, the cache
    // and the solver are all of the split mesh); the welds' state goes with each cached frame.
    ClothTear* tear;
    uint64_t tear_key;      // what the split was made from
    uint8_t* broken;        // per weld: the live state's
    uint8_t** tear_frames;  // per cached frame: its welds (NULL: not kept: told from the positions)
    int tear_frames_cap;
    Mesh* tear_out;         // the mesh shown: the split with the welds that hold merged back
    uint32_t* tear_map;     // split vertex -> tear_out vertex
    uint64_t tear_out_key;  // the welds' state tear_out was made for
    uint8_t* tear_scratch;  // the shown frame's welds, when told from the positions
    int torn;               // welds broken in the live state
    int springs_internal;   // internal springs of the solver
    // The shown shape
    vec3* out;
    int out_frame, out_verts;
    uint32_t serial;
    ClothStepStats last;
    int substeps;
};

static ClothRuntime** g_rt;
static int g_rt_count, g_rt_cap;

static uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

static bool is_sim_type(int t) { return t == MOD_CLOTH || t == MOD_SOFTBODY || t == MOD_ROPE; }

static void rt_cache_clear(ClothRuntime* rt) {
    for (int k = 0; k < rt->frame_cap; k++) {
        free(rt->frames[k]);
        rt->frames[k] = NULL;
    }
    for (int k = 0; k < rt->tear_frames_cap; k++) {
        free(rt->tear_frames[k]);
        rt->tear_frames[k] = NULL;
    }
    rt->bytes = 0;
    rt->over_budget = false;
}

static void rt_free(ClothRuntime* rt) {
    if (!rt) return;
    rt_cache_clear(rt);
    free(rt->frames);
    free(rt->frame_hash);
    free(rt->in_pos);
    if (rt->in_mesh) {
        mesh_free(rt->in_mesh);
        free(rt->in_mesh);
    }
    cloth_sim_free(rt->sim);
    simcache_close(rt->disk);
    free(rt->tgt_prev);
    for (int c = 0; c < rt->col_count; c++) {
        free(rt->col[c].tris);
        free(rt->col[c].prev);
        free(rt->col[c].cur);
    }
    free(rt->col);
    cloth_colliders_free(&rt->cset);
    phys_world_free(&rt->world);
    free(rt->out);
    if (rt->tear) {
        cloth_tear_free(rt->tear);
        free(rt->tear);
    }
    if (rt->tear_out) {
        mesh_free(rt->tear_out);
        free(rt->tear_out);
    }
    free(rt->broken), free(rt->tear_frames), free(rt->tear_map), free(rt->tear_scratch);
    free(rt);
}

static ClothRuntime* rt_find(const Scene* s, const Modifier* md) {
    if (md->object < 0 || md->object >= s->object_count) return NULL;
    const char* on = s->objects[md->object].name;
    for (int k = 0; k < g_rt_count; k++) {
        ClothRuntime* rt = g_rt[k];
        if (rt->scene == s && rt->type == md->type && strcmp(rt->object, on) == 0 && strcmp(rt->mod, md->name) == 0) return rt;
    }
    return NULL;
}

static ClothRuntime* rt_get(const Scene* s, const Modifier* md) {
    ClothRuntime* rt = rt_find(s, md);
    if (rt) return rt;
    if (g_rt_count >= g_rt_cap) {
        int nc = g_rt_cap ? g_rt_cap * 2 : 16;
        ClothRuntime** n = realloc(g_rt, sizeof *n * (size_t)nc);
        if (!n) return NULL;
        g_rt = n;
        g_rt_cap = nc;
    }
    rt = calloc(1, sizeof *rt);
    if (!rt) return NULL;
    rt->scene = s;
    rt->type = md->type;
    snprintf(rt->object, sizeof rt->object, "%s", s->objects[md->object].name);
    snprintf(rt->mod, sizeof rt->mod, "%s", md->name);
    rt->in_frame = rt->live = rt->out_frame = rt->prev_frame = CLOTH_NO_FRAME;
    g_rt[g_rt_count++] = rt;
    return rt;
}

ClothRuntime* cloth_runtime_find(const Scene* s, int mod_index) {
    if (mod_index < 0 || mod_index >= s->mods.count) return NULL;
    return rt_find(s, &s->mods.items[mod_index]);
}

// --- Settings ---

// What the three modifiers share (their own fields)
typedef struct SimCommon {
    int start, end, quality, iterations;
    float budget, time_scale;
    bool gpu;
    const PhysWeights* weights;
} SimCommon;
static SimCommon common_of(const Modifier* md) {
    SimCommon c;
    if (md->type == MOD_CLOTH) {
        const ClothSettings* x = &md->cloth;
        c = (SimCommon){ x->frame_start, x->frame_end, x->quality, x->iterations, x->cache_budget_mb, x->time_scale, x->use_gpu, &x->weights };
    } else if (md->type == MOD_SOFTBODY) {
        const SoftBodySettings* x = &md->softbody;
        c = (SimCommon){ x->frame_start, x->frame_end, x->quality, x->iterations, x->cache_budget_mb, x->speed, x->use_gpu, &x->weights };
    } else {
        const RopeSettings* x = &md->rope;
        c = (SimCommon){ x->frame_start, x->frame_end, x->quality, x->iterations, x->cache_budget_mb, 1.0f, false, &x->weights };
    }
    return c;
}
static int start_of(const Modifier* md) { return common_of(md).start; }
static int end_of(const Modifier* md) { return common_of(md).end; }
static float budget_of(const Modifier* md) { return common_of(md).budget; }

// What the simulation depends on in the settings (the cache budget and the GPU switch do not change the result)
static uint64_t settings_hash(const Modifier* md, const Scene* s) {
    uint64_t h = 1469598103934665603ull;
    if (md->type == MOD_CLOTH) {
        ClothSettings c = md->cloth;
        c.cache_budget_mb = 0.0f;
        c.use_gpu = false;
        h = fnv(h, &c, sizeof c);
    } else if (md->type == MOD_SOFTBODY) {
        SoftBodySettings sb = md->softbody;
        sb.cache_budget_mb = 0.0f;
        sb.use_gpu = false;
        h = fnv(h, &sb, sizeof sb);
    } else {
        RopeSettings r = md->rope;
        r.cache_budget_mb = 0.0f;
        h = fnv(h, &r, sizeof r);
    }
    h = fnv(h, &s->gravity, sizeof s->gravity);
    h = fnv(h, &s->use_gravity, sizeof s->use_gravity);
    h = fnv(h, &s->fps, sizeof s->fps);
    // the colliders' and fields' settings (their positions are in the per-frame hash)
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->collision.use) {
            h = fnv(h, &i, sizeof i);
            h = fnv(h, &o->collision, sizeof o->collision);
        }
        if (o->field.type != FIELD_NONE) {
            h = fnv(h, &i, sizeof i);
            h = fnv(h, &o->field, sizeof o->field);
        }
    }
    return h;
}

static uint64_t topo_hash(const Mesh* m) {
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &m->vert_count, sizeof m->vert_count);
    h = fnv(h, &m->face_count, sizeof m->face_count);
    h = fnv(h, &m->loop_count, sizeof m->loop_count);
    h = fnv(h, &m->loose_count, sizeof m->loose_count);
    if (m->face_count) h = fnv(h, m->face_size, sizeof *m->face_size * m->face_count);
    if (m->loop_count) h = fnv(h, m->loops, sizeof *m->loops * m->loop_count);
    h = fnv(h, &m->weight_revision, sizeof m->weight_revision);
    h = fnv(h, &m->uv_revision, sizeof m->uv_revision);
    return h;
}

// The topology alone (no revision counters, which start again in every session): what a bake on disk is shown with.
static uint64_t shape_hash(const Mesh* m) {
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &m->vert_count, sizeof m->vert_count);
    h = fnv(h, &m->face_count, sizeof m->face_count);
    h = fnv(h, &m->loop_count, sizeof m->loop_count);
    h = fnv(h, &m->loose_count, sizeof m->loose_count);
    if (m->face_count) h = fnv(h, m->face_size, sizeof *m->face_size * m->face_count);
    if (m->loop_count) h = fnv(h, m->loops, sizeof *m->loops * m->loop_count);
    return h;
}

static const float* group_weights(const Mesh* m, const char* name) {
    if (!name || !name[0]) return NULL;
    int g = mesh_vgroup_find(m, name);
    return g >= 0 ? m->vgroups[g].w : NULL;
}

// --- Building the solver from the input mesh ---

// A rope: the mesh's loose edges as chains of springs (rope.c); the pins from its group and the attached ends
static ClothSim* build_rope(const Modifier* md, const Mesh* m, const vec3* world) {
    int n = (int)m->vert_count;
    if (n < 2 || !m->loose_count) return NULL;
    const RopeSettings* r = &md->rope;
    int cap = 3 * n;
    uint32_t(*spr)[2] = malloc(sizeof *spr * (size_t)cap);
    float* k = malloc(sizeof *k * (size_t)cap);
    uint8_t* lim = malloc((size_t)cap);
    int32_t* mid = malloc(sizeof *mid * (size_t)cap);
    float* mass = malloc(sizeof *mass * (size_t)n);
    float* pin = calloc((size_t)n, sizeof *pin);
    uint32_t* order = malloc(sizeof *order * (size_t)n);
    int* starts = malloc(sizeof *starts * (size_t)(n + 2));
    ClothSim* sim = NULL;
    if (spr && k && lim && mid && mass && pin && order && starts) {
        int ns = rope_springs(m, r, world, spr, k, lim, mid, mass, cap);
        const float* wp = group_weights(m, r->vertex_group_pin);
        for (int i = 0; wp && i < n; i++) pin[i] = wp[i];
        if (rope_chains(m, order, starts, n) > 0) { // the attached ends follow their objects (cloth.c: their targets)
            if (r->attach_start_object[0]) pin[order[starts[0]]] = 1.0f;
            if (r->attach_end_object[0]) pin[order[starts[1] - 1]] = 1.0f;
        }
        ClothSimDesc d;
        memset(&d, 0, sizeof d);
        d.vert_count = n;
        d.rest = world;
        d.mass = mass;
        d.pin = pin;
        d.spring_count = ns;
        d.springs = (const uint32_t(*)[2])spr;
        d.spring_k = k;
        d.spring_limit = lim; // the rope stretches at most CLOTH_STRAIN_MAX_ROPE
        d.spring_mid = mid;   // its bending (ck_line_bend)
        d.mat = rope_material(r);
        sim = cloth_sim_create(&d);
    }
    free(spr);
    free(k);
    free(lim);
    free(mid);
    free(mass);
    free(pin);
    free(order);
    free(starts);
    return sim;
}

static ClothSim* build_sim(const Modifier* md, const Mesh* m, const vec3* world, const ClothTear* tear, int* internal_out) {
    if (internal_out) *internal_out = 0;
    if (md->type == MOD_ROPE) return build_rope(md, m, world);
    int n = (int)m->vert_count;
    if (n <= 0 || m->face_count == 0) return NULL;
    // triangles of the faces (the render's triangulation), their UVs and faces
    int nt = 0;
    for (uint32_t f = 0; f < m->face_count; f++) nt += m->face_size[f] >= 3 ? (int)m->face_size[f] - 2 : 0;
    uint32_t(*tris)[3] = malloc(sizeof *tris * (size_t)(nt ? nt : 1));
    float(*uv)[3][2] = mesh_has_uv(m) ? malloc(sizeof *uv * (size_t)(nt ? nt : 1)) : NULL;
    uint32_t* tface = malloc(sizeof *tface * (size_t)(nt ? nt : 1));
    uint32_t* corner = malloc(sizeof *corner * 3 * (size_t)(m->loop_count ? m->loop_count : 1));
    float* mass = malloc(sizeof *mass * (size_t)n);
    float* pin = calloc((size_t)n, sizeof *pin);
    float* stiff = NULL;
    float* bend = NULL;
    float* shrink = NULL;
    uint8_t* no_self = NULL;
    uint8_t* no_obj = NULL;
    uint32_t(*sew)[2] = NULL;
    uint32_t(*ispr)[2] = NULL; // S20: internal springs
    float* ispr_k = NULL;
    ClothSim* sim = NULL;
    if (!tris || !tface || !corner || !mass || !pin || (mesh_has_uv(m) && !uv)) goto done;
    int k = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (m->face_size[f] < 3) continue;
        mesh_face_triangles(m, f, m->face_start[f], corner);
        for (uint32_t t = 0; t + 2 < m->face_size[f]; t++, k++) {
            for (int j = 0; j < 3; j++) {
                uint32_t l = corner[t * 3 + j];
                tris[k][j] = m->loops[l];
                if (uv) {
                    uv[k][j][0] = m->uv[l][0];
                    uv[k][j][1] = m->uv[l][1];
                }
            }
            tface[k] = f;
        }
    }
    // average edge (world): Blender's stiffness is per spring length
    double el = 0.0;
    for (uint32_t e = 0; e < m->edge_count; e++) el += v3_len(v3_sub(world[m->edges[e][0]], world[m->edges[e][1]]));
    float avg = m->edge_count ? (float)(el / m->edge_count) : 0.01f;
    vec3 lo = world[0], hi = world[0];
    for (int i = 1; i < n; i++) {
        lo = v3_min(lo, world[i]);
        hi = v3_max(hi, world[i]);
    }
    float size = v3_len(v3_sub(hi, lo));
    ClothSimDesc d;
    memset(&d, 0, sizeof d);
    d.vert_count = n;
    d.rest = world;
    d.tri_count = k;
    d.tris = (const uint32_t(*)[3])tris;
    d.tri_uv = uv ? (const float(*)[3][2])uv : NULL;
    d.tri_face = tface;
    d.mass = mass;
    d.pin = pin;
    if (md->type == MOD_CLOTH) {
        const ClothSettings* c = &md->cloth;
        d.mat = cloth_material_from_settings(c, avg);
        const float* wp = group_weights(m, c->vertex_group_mass);
        const float* ws = group_weights(m, c->vertex_group_structural_stiffness);
        const float* wb = group_weights(m, c->vertex_group_bending);
        const float* wsh = group_weights(m, c->vertex_group_shrink);
        const float* wself = group_weights(m, c->vertex_group_self_collisions);
        const float* wobj = group_weights(m, c->vertex_group_object_collisions);
        if (ws) stiff = malloc(sizeof *stiff * (size_t)n);
        if (wb) bend = malloc(sizeof *bend * (size_t)n);
        if (wsh || c->shrink_min != 0.0f) shrink = malloc(sizeof *shrink * (size_t)n);
        if (wself) no_self = malloc((size_t)n);
        if (wobj) no_obj = malloc((size_t)n);
        float ts = c->tension_stiffness > 1e-6f ? (c->tension_stiffness_max - c->tension_stiffness) / c->tension_stiffness : 0.0f;
        float bs = c->bending_stiffness > 1e-6f ? (c->bending_stiffness_max - c->bending_stiffness) / c->bending_stiffness : 0.0f;
        for (int i = 0; i < n; i++) {
            mass[i] = c->mass;
            pin[i] = wp ? wp[i] : 0.0f;
            if (stiff) stiff[i] = 1.0f + ts * ws[i];
            if (bend) bend[i] = 1.0f + bs * wb[i];
            if (shrink) shrink[i] = c->shrink_min + (wsh ? wsh[i] : 0.0f) * (c->shrink_max - c->shrink_min);
            if (no_self) no_self[i] = wself[i] <= 0.0f;
            if (no_obj) no_obj[i] = wobj[i] <= 0.0f;
        }
        // the sewing springs: the tear's welds first (S20: cloth_sim_sew_enable takes their index), then the loose edges
        int nweld = tear ? tear->weld_count : 0, nloose = c->use_sewing_springs ? (int)m->loose_count : 0;
        if (nweld + nloose > 0) {
            sew = malloc(sizeof *sew * (size_t)(nweld + nloose));
            if (sew) {
                for (int e = 0; e < nweld; e++) sew[e][0] = tear->weld[e][0], sew[e][1] = tear->weld[e][1];
                for (int e = 0; e < nloose; e++) {
                    sew[nweld + e][0] = m->loose[e][0];
                    sew[nweld + e][1] = m->loose[e][1];
                }
                d.sew = (const uint32_t(*)[2])sew;
                d.sew_count = nweld + nloose;
                if (nweld && d.mat.sew_stiffness <= 0.0f) d.mat.sew_stiffness = d.mat.tension; // the welds hold like the cloth
            }
        }
        if (c->use_internal_springs) { // across the volume of a closed mesh (Blender's Internal Springs)
            int ni = cloth_internal_springs(m, world, c->internal_spring_max_length, c->internal_spring_max_diversion, 1, &ispr);
            ispr_k = ni > 0 ? malloc(sizeof *ispr_k * (size_t)ni) : NULL;
            if (ispr_k) {
                float k = c->tension_stiffness > 1e-6f ? d.mat.tension * c->internal_tension_stiffness / c->tension_stiffness : d.mat.tension;
                for (int e = 0; e < ni; e++) ispr_k[e] = k;
                d.springs = (const uint32_t(*)[2])ispr;
                d.spring_k = ispr_k;
                d.spring_count = ni;
                if (internal_out) *internal_out = ni;
            }
        }
    } else {
        const SoftBodySettings* sb = &md->softbody;
        d.mat = softbody_material_from_settings(sb, avg, size);
        const float* wg = group_weights(m, sb->vertex_group_goal);
        const float* wm = group_weights(m, sb->vertex_group_mass);
        for (int i = 0; i < n; i++) {
            mass[i] = sb->mass * (wm ? fmaxf(wm[i], 0.05f) : 1.0f);
            float g = wg ? wg[i] : sb->goal_default;
            g = g < sb->goal_min ? sb->goal_min : (g > sb->goal_max ? sb->goal_max : g);
            pin[i] = sb->use_goal ? g : 0.0f;
        }
    }
    d.stiff_scale = stiff;
    d.bend_scale = bend;
    d.shrink = shrink;
    d.no_self = no_self;
    d.no_objects = no_obj;
    sim = cloth_sim_create(&d);
done:
    free(tris);
    free(uv);
    free(tface);
    free(corner);
    free(mass);
    free(pin);
    free(stiff);
    free(bend);
    free(shrink);
    free(no_self);
    free(no_obj);
    free(sew);
    free(ispr);
    free(ispr_k);
    return sim;
}

// --- Tearing and cutting (S20; cloth_tear.h) ---

static bool tear_wanted(const Modifier* md) {
    return md->type == MOD_CLOTH && (md->cloth.tear_curve[0] || md->cloth.vertex_group_tear[0]);
}

static void tear_drop(ClothRuntime* rt) {
    if (rt->tear) {
        cloth_tear_free(rt->tear);
        free(rt->tear);
    }
    rt->tear = NULL;
    if (rt->tear_out) {
        mesh_free(rt->tear_out);
        free(rt->tear_out);
    }
    rt->tear_out = NULL;
    free(rt->broken), free(rt->tear_map), free(rt->tear_scratch);
    rt->broken = NULL, rt->tear_map = NULL, rt->tear_scratch = NULL;
    rt->tear_out_key = 0;
    rt->torn = 0;
}

static int find_object_named(const Scene* s, const char* name) {
    for (int i = 0; name[0] && i < s->object_count; i++)
        if (!strcmp(s->objects[i].name, name)) return i;
    return -1;
}

// The path's object (a curve: its evaluated wire; or any mesh: its edges) as segments in world space. malloc'd pairs
// of points (2 per segment); returns the segments.
static int tear_curve_segments(Scene* s, const Modifier* md, int self_object, vec3** out) {
    *out = NULL;
    int ci = find_object_named(s, md->cloth.tear_curve);
    if (ci < 0 || ci == self_object || !object_has_mesh(&s->objects[ci])) return 0;
    const Mesh* me = object_eval_mesh(s, &s->objects[ci]);
    if (!me || !me->vert_count) return 0;
    uint32_t n = me->loose_count ? me->loose_count : me->edge_count;
    const uint32_t(*e)[2] = me->loose_count ? (const uint32_t(*)[2])me->loose : (const uint32_t(*)[2])me->edges;
    if (!n || !e) return 0;
    vec3* p = malloc(sizeof *p * 2 * (size_t)n);
    if (!p) return 0;
    mat4 w = object_matrix(&s->objects[ci]);
    for (uint32_t k = 0; k < n; k++) {
        p[2 * k] = mat4_mul_point(w, me->co[e[k][0]]);
        p[2 * k + 1] = mat4_mul_point(w, me->co[e[k][1]]);
    }
    *out = p;
    return (int)n;
}

static uint64_t topo_hash(const Mesh* m);

// The input split along the path, made again when the input's topology, the path's object or the settings change.
// (The path is where the curve is over the cloth's input shape of that moment: an animated curve starts the cloth over.)
static void tear_sync(Scene* s, ClothRuntime* rt, const Modifier* md, int object, const Mesh* in, mat4 world) {
    if (!tear_wanted(md)) {
        if (rt->tear || rt->tear_key) tear_drop(rt);
        rt->tear_key = 0;
        return;
    }
    vec3* seg = NULL;
    int nseg = tear_curve_segments(s, md, object, &seg);
    uint64_t key = topo_hash(in);
    key = fnv(key, md->cloth.tear_curve, sizeof md->cloth.tear_curve);
    key = fnv(key, md->cloth.vertex_group_tear, sizeof md->cloth.vertex_group_tear);
    if (nseg) key = fnv(key, seg, sizeof *seg * 2 * (size_t)nseg);
    if (!key) key = 1;
    if (rt->tear_key == key) { // (also when nothing was split: not tried again every frame)
        free(seg);
        return;
    }
    tear_drop(rt);
    rt->tear_key = key;
    // the path's edges: under the curve's segments, and the group's
    uint32_t(*edges)[2] = NULL;
    int ne = 0;
    if (nseg) {
        vec3* wp = malloc(sizeof *wp * (size_t)in->vert_count);
        if (wp) {
            for (uint32_t i = 0; i < in->vert_count; i++) wp[i] = mat4_mul_point(world, in->co[i]);
            // consecutive segments of a curve share their ends: one polyline per run
            for (int k = 0; k < nseg;) {
                int run = 1;
                while (k + run < nseg && v3_len(v3_sub(seg[2 * (k + run)], seg[2 * (k + run) - 1])) < 1e-6f) run++;
                vec3* pl = malloc(sizeof *pl * (size_t)(run + 1));
                uint32_t(*pe)[2] = NULL;
                int pn = 0;
                if (pl) {
                    pl[0] = seg[2 * k];
                    for (int j = 0; j < run; j++) pl[j + 1] = seg[2 * (k + j) + 1];
                    pn = cloth_tear_path_polyline(in, wp, pl, run + 1, &pe);
                }
                if (pn > 0) {
                    uint32_t(*g)[2] = realloc(edges, sizeof *g * (size_t)(ne + pn));
                    if (g) {
                        edges = g;
                        memcpy(edges + ne, pe, sizeof *pe * (size_t)pn);
                        ne += pn;
                    }
                }
                free(pl), free(pe);
                k += run;
            }
            free(wp);
        }
    }
    free(seg);
    const float* wg = group_weights(in, md->cloth.vertex_group_tear);
    if (wg) {
        uint32_t(*ge)[2] = NULL;
        int gn = cloth_tear_path_group(in, wg, &ge);
        if (gn > 0) {
            uint32_t(*g)[2] = realloc(edges, sizeof *g * (size_t)(ne + gn));
            if (g) {
                edges = g;
                memcpy(edges + ne, ge, sizeof *ge * (size_t)gn);
                ne += gn;
            }
        }
        free(ge);
    }
    if (ne > 0) {
        ClothTear* t = calloc(1, sizeof *t);
        if (t && cloth_tear_split(in, (const uint32_t(*)[2])edges, ne, t)) rt->tear = t;
        else free(t);
    }
    free(edges);
}

// The solver's welds as the live state says.
static void tear_apply(ClothRuntime* rt) {
    if (!rt->tear || !rt->sim || !rt->broken) return;
    rt->torn = 0;
    for (int w = 0; w < rt->tear->weld_count; w++) {
        cloth_sim_sew_enable(rt->sim, w, !rt->broken[w]);
        rt->torn += rt->broken[w] ? 1 : 0;
    }
}

// A new solver (or the simulation's start): every weld holds.
static void tear_reset(ClothRuntime* rt) {
    free(rt->broken);
    rt->broken = rt->tear ? calloc((size_t)rt->tear->weld_count + 1, 1) : NULL;
    rt->torn = 0;
    tear_apply(rt);
}

// The welds of a shape (world positions of the split's vertices) at a frame, told from the shape alone: the whole path
// from the cut's frame on, else the places pulled further apart than the gap.
static void tear_from_shape(const ClothRuntime* rt, const Modifier* md, const vec3* pos, int frame, uint8_t* broken) {
    int n = rt->tear->weld_count;
    if (md->cloth.cut_frame > 0 && frame >= md->cloth.cut_frame) memset(broken, 1, (size_t)n);
    else cloth_tear_update(rt->tear, pos, md->cloth.tear_gap, broken);
}

// After a step: the welds the frame broke (they pull nothing from the next step on).
static void tear_after_step(ClothRuntime* rt, const Modifier* md, int frame) {
    if (!rt->tear || !rt->broken) return;
    tear_from_shape(rt, md, cloth_sim_positions(rt->sim), frame, rt->broken);
    tear_apply(rt);
}

static void tear_store(ClothRuntime* rt, int k) {
    if (!rt->tear || !rt->broken || k < 0 || k >= rt->tear_frames_cap) return;
    size_t n = (size_t)rt->tear->weld_count;
    if (!rt->tear_frames[k]) rt->tear_frames[k] = malloc(n + 1);
    if (rt->tear_frames[k]) memcpy(rt->tear_frames[k], rt->broken, n);
}

// The live state goes back to a cached frame: its welds (kept with the frame, or told from its shape).
static void tear_restore(ClothRuntime* rt, const Modifier* md, int frame, const vec3* pos) {
    if (!rt->tear || !rt->broken) return;
    int k = frame - rt->start;
    size_t n = (size_t)rt->tear->weld_count;
    if (k >= 0 && k < rt->tear_frames_cap && rt->tear_frames[k]) memcpy(rt->broken, rt->tear_frames[k], n);
    else {
        memset(rt->broken, 0, n);
        tear_from_shape(rt, md, pos, frame, rt->broken);
    }
    tear_apply(rt);
}

// The welds of the shown frame.
static const uint8_t* tear_shown(ClothRuntime* rt, const Modifier* md) {
    int k = rt->out_src - rt->start;
    if (k >= 0 && k < rt->tear_frames_cap && rt->tear_frames[k]) return rt->tear_frames[k];
    size_t n = (size_t)rt->tear->weld_count;
    if (!rt->tear_scratch) rt->tear_scratch = malloc(n + 1);
    if (!rt->tear_scratch) return NULL;
    memset(rt->tear_scratch, 0, n);
    if (rt->out) tear_from_shape(rt, md, rt->out, rt->out_src, rt->tear_scratch);
    return rt->tear_scratch;
}

// The mesh shown for the split's positions p (object space): the welds that hold merged back. Made again only when
// the welds' state changes; else its vertices move.
static bool tear_show(ClothRuntime* rt, const Modifier* md, const vec3* p, Mesh* out) {
    const ClothTear* t = rt->tear;
    const uint8_t* b = tear_shown(rt, md);
    if (!b) return false;
    uint64_t key = fnv(rt->tear_key, b, (size_t)t->weld_count) | 1;
    if (!rt->tear_out || !rt->tear_map || rt->tear_out_key != key) {
        if (!rt->tear_out) rt->tear_out = calloc(1, sizeof *rt->tear_out);
        if (!rt->tear_map) rt->tear_map = malloc(sizeof *rt->tear_map * (size_t)t->split.vert_count);
        if (!rt->tear_out || !rt->tear_map || !cloth_tear_output(t, p, b, rt->tear_out, rt->tear_map)) {
            rt->tear_out_key = 0;
            return false;
        }
        rt->tear_out_key = key;
    } else {
        Mesh* o = rt->tear_out;
        for (uint32_t i = 0; i < t->split.vert_count; i++) o->co[rt->tear_map[i]] = p[i];
        for (int w = 0; w < t->weld_count; w++) // a weld that holds: the middle of its two sides
            if (!b[w]) o->co[rt->tear_map[t->weld[w][0]]] = v3_scale(v3_add(p[t->weld[w][0]], p[t->weld[w][1]]), 0.5f);
        mesh_update_positions(o);
    }
    mod_copy_mesh(out, rt->tear_out);
    return true;
}

// --- Colliders ---

static ClothCollider* collider_slot(ClothRuntime* rt, int object) {
    for (int c = 0; c < rt->col_count; c++)
        if (rt->col[c].object == object) return &rt->col[c];
    if (rt->col_count >= rt->col_cap) {
        int nc = rt->col_cap ? rt->col_cap * 2 : 8;
        ClothCollider* n = realloc(rt->col, sizeof *n * (size_t)nc);
        if (!n) return NULL;
        rt->col = n;
        rt->col_cap = nc;
    }
    ClothCollider* c = &rt->col[rt->col_count++];
    memset(c, 0, sizeof *c);
    c->object = object;
    return c;
}

// The colliders of the frame (world positions now) and their hash; the previous frame's are in prev.
static void gather_colliders(Scene* s, ClothRuntime* rt, int self_object) {
    for (int c = 0; c < rt->col_count; c++) rt->col[c].seen = false;
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (i == self_object || !o->collision.use || !object_has_mesh(o) || !o->visible) continue;
        const Mesh* m = object_eval_mesh(s, o);
        if (!m || !m->vert_count || !m->face_count) continue;
        ClothCollider* c = collider_slot(rt, i);
        if (!c) continue;
        c->seen = true;
        if (!c->tris || c->vert_count != m->vert_count || c->mesh_rev != m->revision) {
            free(c->tris);
            free(c->prev);
            free(c->cur);
            c->prev = c->cur = NULL;
            int nt = 0;
            for (uint32_t f = 0; f < m->face_count; f++) nt += m->face_size[f] >= 3 ? (int)m->face_size[f] - 2 : 0;
            c->tris = malloc(sizeof *c->tris * (size_t)(nt ? nt : 1));
            uint32_t* corner = malloc(sizeof *corner * 3 * (size_t)(m->loop_count ? m->loop_count : 1));
            c->tri_count = 0;
            if (c->tris && corner)
                for (uint32_t f = 0; f < m->face_count; f++) {
                    if (m->face_size[f] < 3) continue;
                    mesh_face_triangles(m, f, m->face_start[f], corner);
                    for (uint32_t t = 0; t + 2 < m->face_size[f]; t++, c->tri_count++)
                        for (int j = 0; j < 3; j++) c->tris[c->tri_count][j] = m->loops[corner[t * 3 + j]];
                }
            free(corner);
            c->vert_count = m->vert_count;
            c->mesh_rev = m->revision;
            // closed meshes (every edge between two faces) are single sided: a vertex inside is pushed out
            uint32_t corners = 0;
            for (uint32_t f = 0; f < m->face_count; f++) corners += m->face_size[f];
            c->single = o->collision.use_normal || (m->edge_count && corners == 2 * m->edge_count);
        }
        if (!c->cur) c->cur = malloc(sizeof *c->cur * c->vert_count);
        if (!c->cur) continue;
        mat4 w = object_matrix(o);
        for (uint32_t v = 0; v < m->vert_count; v++) c->cur[v] = mat4_mul_point(w, m->co[v]);
        h = fnv(h, &i, sizeof i);
        h = fnv(h, c->cur, sizeof *c->cur * c->vert_count);
    }
    // forget the ones that are gone
    for (int c = 0; c < rt->col_count;) {
        if (!rt->col[c].seen) {
            free(rt->col[c].tris);
            free(rt->col[c].prev);
            free(rt->col[c].cur);
            rt->col[c] = rt->col[--rt->col_count];
        } else c++;
    }
    rt->col_hash = h;
}

static void colliders_shift(ClothRuntime* rt) { // this frame's positions become the previous ones
    for (int c = 0; c < rt->col_count; c++) {
        ClothCollider* cc = &rt->col[c];
        if (!cc->cur) continue;
        if (!cc->prev) cc->prev = malloc(sizeof *cc->prev * cc->vert_count);
        if (cc->prev) memcpy(cc->prev, cc->cur, sizeof *cc->prev * cc->vert_count);
    }
}

static void colliders_fill(Scene* s, ClothRuntime* rt) {
    cloth_colliders_clear(&rt->cset);
    for (int c = 0; c < rt->col_count; c++) {
        ClothCollider* cc = &rt->col[c];
        if (!cc->cur || !cc->tri_count) continue;
        const PhysCollision* pc = &s->objects[cc->object].collision;
        cloth_colliders_add(&rt->cset, cc->prev ? cc->prev : cc->cur, cc->cur, (const uint32_t(*)[3])cc->tris, cc->tri_count,
                            pc->thickness_outer, pc->thickness_inner, 0.1f * pc->cloth_friction, cc->single);
    }
    cloth_colliders_build(&rt->cset);
}

// --- The cache ---

static bool cache_ensure(ClothRuntime* rt, int start, int end) {
    int need = end - start + 1;
    if (need < 1) need = 1;
    if (rt->start != start || rt->end != end) rt_cache_clear(rt);
    rt->start = start;
    rt->end = end;
    if (need > rt->frame_cap) {
        vec3** f = realloc(rt->frames, sizeof *f * (size_t)need);
        uint64_t* hs = realloc(rt->frame_hash, sizeof *hs * (size_t)need);
        if (f) rt->frames = f;
        if (hs) rt->frame_hash = hs;
        if (!f || !hs) return false;
        for (int k = rt->frame_cap; k < need; k++) {
            rt->frames[k] = NULL;
            rt->frame_hash[k] = 0;
        }
        rt->frame_cap = need;
    }
    if (need > rt->tear_frames_cap) { // S20: the welds' state of each cached frame
        uint8_t** tf = realloc(rt->tear_frames, sizeof *tf * (size_t)need);
        if (!tf) return false;
        rt->tear_frames = tf;
        for (int k = rt->tear_frames_cap; k < need; k++) rt->tear_frames[k] = NULL;
        rt->tear_frames_cap = need;
    }
    return true;
}

static bool disk_in_use(const ClothRuntime* rt) { return rt->disk && (rt->baked || rt->baking); }

// A cached frame: n positions then n velocities (any cached frame can resume the simulation). A frame of the bake on
// disk is read through the program's cache memory: the pointer is good until the next frame is asked for.
static const vec3* cache_get(const ClothRuntime* rt, int f) {
    if (f < rt->start || f > rt->end || f - rt->start >= rt->frame_cap) return NULL;
    if (rt->frames[f - rt->start]) return rt->frames[f - rt->start];
    if (!disk_in_use(rt)) return NULL;
    size_t size = 0;
    const void* d = simcache_read(rt->disk, f, &size);
    return d && size >= sizeof(vec3) * 2 * (size_t)rt->in_verts ? d : NULL;
}

static bool cache_has(const ClothRuntime* rt, int f) {
    if (f < rt->start || f > rt->end || f - rt->start >= rt->frame_cap) return false;
    return rt->frames[f - rt->start] || (disk_in_use(rt) && simcache_has(rt->disk, f));
}

static void cache_put(ClothRuntime* rt, int f, const vec3* pos, const vec3* vel, int n, uint64_t hash, float budget_mb) {
    if (f < rt->start || f > rt->end || f - rt->start >= rt->frame_cap) return;
    int k = f - rt->start;
    size_t sz = sizeof(vec3) * 2 * (size_t)n;
    if (rt->baking && rt->disk) { // a bake: straight into the file, nothing kept here
        // positions, velocities and the rest of the solver's state (it is at this frame): the bake can go on from any frame
        size_t extra = rt->sim ? sizeof(float) * (size_t)cloth_sim_extra_count(rt->sim) : 0;
        char* tail = calloc(1, sz / 2 + extra + 1);
        bool ok = tail != NULL;
        if (ok) {
            if (vel) memcpy(tail, vel, sz / 2);
            if (extra) cloth_sim_extra_get(rt->sim, (float*)(void*)(tail + sz / 2));
            ok = simcache_write(rt->disk, f, hash, pos, sz / 2, tail, sz / 2 + extra);
        }
        free(tail);
        if (ok) rt->frame_hash[k] = hash;
        else rt->bake_broken = true;
        return;
    }
    if (!rt->frames[k]) {
        if (!rt->baked && (double)(rt->bytes + sz) > (double)budget_mb * 1048576.0) {
            rt->over_budget = true;
            return;
        }
        rt->frames[k] = malloc(sz);
        if (!rt->frames[k]) return;
        rt->bytes += sz;
    }
    memcpy(rt->frames[k], pos, sz / 2);
    if (vel) memcpy(rt->frames[k] + n, vel, sz / 2);
    else memset(rt->frames[k] + n, 0, sz / 2);
    rt->frame_hash[k] = hash;
    tear_store(rt, k);
}

// Frames from f on are gone (outdated)
static void cache_cut(ClothRuntime* rt, int f, int n) {
    for (int k = f - rt->start; k >= 0 && k < rt->frame_cap; k++)
        if (rt->frames[k]) {
            free(rt->frames[k]);
            rt->frames[k] = NULL;
            rt->bytes -= sizeof(vec3) * 2 * (size_t)n;
        }
    for (int k = f - rt->start; k >= 0 && k < rt->tear_frames_cap; k++) {
        free(rt->tear_frames[k]);
        rt->tear_frames[k] = NULL;
    }
    if (rt->baking && rt->disk) simcache_truncate(rt->disk, f);
}
// --- The stage ---

static void set_out(ClothRuntime* rt, const vec3* pos, int n, int frame) {
    if (rt->out_verts != n) {
        free(rt->out);
        rt->out = malloc(sizeof *rt->out * (size_t)n);
        rt->out_verts = rt->out ? n : 0;
        if (!rt->out) return;
    }
    memcpy(rt->out, pos, sizeof *rt->out * (size_t)n);
    rt->out_frame = frame;
    rt->serial++;
}

static uint64_t stage_key(Scene* s, int object, const Modifier* md, uint64_t h) {
    (void)object;
    h = fnv(h, &s->frame_current, sizeof s->frame_current);
    ClothRuntime* rt = rt_find(s, md);
    if (rt) h = fnv(h, &rt->serial, sizeof rt->serial);
    return h;
}

// The rope's attached ends follow their objects, with the offset each end had from its object at the simulation's start
static void rope_attach(Scene* s, ClothRuntime* rt, const Modifier* md) {
    const RopeSettings* r = &md->rope;
    if ((!r->attach_start_object[0] && !r->attach_end_object[0]) || !rt->in_mesh) return;
    int n = rt->in_verts;
    uint32_t* order = malloc(sizeof *order * (size_t)n);
    int* starts = malloc(sizeof *starts * (size_t)(n + 2));
    if (order && starts && rope_chains(rt->in_mesh, order, starts, n) > 0)
        for (int end = 0; end < 2; end++) {
            const char* name = end ? r->attach_end_object : r->attach_start_object;
            int ob = -1;
            for (int i = 0; name[0] && i < s->object_count && ob < 0; i++)
                if (strcmp(s->objects[i].name, name) == 0) ob = i;
            if (ob < 0) continue;
            int v = (int)(end ? order[starts[1] - 1] : order[starts[0]]);
            vec3 op = object_world_pos(&s->objects[ob]);
            if (s->frame_current <= start_of(md) || !rt->att_set[end]) {
                rt->att_off[end] = v3_sub(rt->in_pos[v], op);
                rt->att_set[end] = true;
            }
            rt->in_pos[v] = v3_add(op, rt->att_off[end]);
        }
    free(order);
    free(starts);
}

static bool stage_run(Scene* s, int object, const Modifier* md, const Mesh* in, Mesh* out, bool render) {
    (void)render;
    ClothRuntime* rt = rt_get(s, md);
    if (!rt || !in->vert_count) return false;
    const Object* o = &s->objects[object];
    if (md->type == MOD_CLOTH) { // S20: the input split along the tear's path stands for the input from here on
        tear_sync(s, rt, md, object, in, object_matrix(o));
        if (rt->tear) {
            Mesh* sp = &rt->tear->split;
            for (uint32_t i = 0; i < sp->vert_count; i++) sp->co[i] = in->co[rt->tear->src[i]];
            in = sp;
        }
    }
    int n = (int)in->vert_count;
    if (rt->in_verts != n) {
        free(rt->in_pos);
        rt->in_pos = malloc(sizeof *rt->in_pos * (size_t)n);
        rt->in_verts = rt->in_pos ? n : 0;
        if (!rt->in_pos) return false;
    }
    rt->in_world = object_matrix(o);
    for (int i = 0; i < n; i++) rt->in_pos[i] = mat4_mul_point(rt->in_world, in->co[i]);
    rt->in_frame = s->frame_current;
    rt->in_topo = topo_hash(in);
    rt->in_shape = shape_hash(in);
    if (!rt->in_mesh || rt->in_mesh_topo != rt->in_topo) {
        if (!rt->in_mesh) rt->in_mesh = calloc(1, sizeof *rt->in_mesh);
        else mesh_free(rt->in_mesh);
        if (rt->in_mesh) {
            mod_copy_mesh(rt->in_mesh, in);
            rt->in_mesh_topo = rt->in_topo;
        }
    }
    if (md->type == MOD_ROPE) rope_attach(s, rt, md);
    if (md->type == MOD_ROPE) { // the tube (or the lines) around the simulated lines, or around the input before
        bool sim = rt->out && rt->out_frame == s->frame_current && rt->out_verts == n;
        mat4 inv;
        if (!mat4_inverse(rt->in_world, &inv) || !rt->in_mesh) return false;
        vec3* p = malloc(sizeof *p * (size_t)n);
        if (!p) return false;
        for (int i = 0; i < n; i++) p[i] = sim ? mat4_mul_point(inv, rt->out[i]) : in->co[i];
        bool ok = rope_tube(in, p, &md->rope, out);
        free(p);
        return ok;
    }
    if (!rt->out || rt->out_frame != s->frame_current || rt->out_verts != n) return false;
    mat4 inv;
    if (!mat4_inverse(rt->in_world, &inv)) return false;
    if (rt->tear) { // S20: the welds that hold are merged back in what is shown
        vec3* p = malloc(sizeof *p * (size_t)n);
        if (!p) return false;
        for (int i = 0; i < n; i++) p[i] = mat4_mul_point(inv, rt->out[i]);
        bool ok = tear_show(rt, md, p, out);
        free(p);
        if (ok) return true;
    }
    mod_copy_mesh(out, in);
    for (int i = 0; i < n; i++) out->co[i] = mat4_mul_point(inv, rt->out[i]);
    mesh_update_positions(out);
    return true;
}

// --- Advancing to the frame ---

static uint64_t input_hash(const ClothRuntime* rt) {
    uint64_t h = fnv(1469598103934665603ull, rt->in_pos, sizeof *rt->in_pos * (size_t)rt->in_verts);
    return fnv(h, &rt->col_hash, sizeof rt->col_hash);
}

static void rt_reset_state(ClothRuntime* rt) {
    rt->live = CLOTH_NO_FRAME;
    rt->prev_frame = CLOTH_NO_FRAME;
    free(rt->tgt_prev); // sized by the input's vertex count, which may have changed (allocated again by advance)
    rt->tgt_prev = NULL;
}

// The solver holds frame f's state (live, or restored from the cache).
static bool state_at(ClothRuntime* rt, const Modifier* md, int f) {
    if (rt->live == f) return true;
    const vec3* p = cache_get(rt, f);
    if (!p) return false;
    cloth_sim_set_state(rt->sim, p, p + rt->in_verts);
    tear_restore(rt, md, f, p);
    size_t whole = sizeof(vec3) * 2 * (size_t)rt->in_verts + sizeof(float) * (size_t)cloth_sim_extra_count(rt->sim);
    if (!rt->frames[f - rt->start] && simcache_size(rt->disk, f) == whole) // a frame of the bake on disk: the whole state
        cloth_sim_extra_set(rt->sim, (const float*)(const void*)(p + 2 * rt->in_verts));
    rt->live = f;
    return true;
}

static void show(ClothRuntime* rt, const vec3* p, int n, int frame, int src) {
    if (rt->out_frame == frame && rt->out_src == src && rt->out_verts == n) return;
    set_out(rt, p, n, frame);
    rt->out_src = src;
}

static bool step_to(Scene* s, ClothRuntime* rt, const Modifier* md, int f) {
    SimCommon cm = common_of(md);
    colliders_fill(s, rt);
    if ((md->type == MOD_CLOTH && !md->cloth.use_collision) || (md->type == MOD_ROPE && !md->rope.use_collision))
        cloth_colliders_clear(&rt->cset);
    bool fields = false;
    for (int i = 0; i < s->object_count && !fields; i++) fields = s->objects[i].field.type != FIELD_NONE;
    if (fields) phys_world_build(&rt->world, s, (float)f, PHYS_WORLD_FIELDS);
    const PhysWeights* w = cm.weights;
    float fps = s->fps > 0.0f ? s->fps : 24.0f;
    ClothStepInput in;
    memset(&in, 0, sizeof in);
    in.dt = cm.time_scale / fps;
    // A rope's Gauss-Seidel carries a correction about a vertex per iteration along its chain and the implicit step damps
    // its fast modes: with a cloth's substeps and 4 iterations a hose lying over a box edge never settled and stretched 3
    // to 6%, and a rope released level swung down straight as a stick. Ropes take twice the quality's substeps and three
    // times the iterations (the stick bends like a rope at 4 times the substeps: twice is the cost of the 6 times the
    // iterations measured first, and settles on the edge). Lines are cheap: a rope has thousands of points, not millions.
    in.substeps = cloth_sim_auto_substeps(rt->sim, in.dt, md->type == MOD_ROPE ? cm.quality * 2 : cm.quality);
    in.iterations = md->type == MOD_ROPE ? cm.iterations * 3 : cm.iterations;
    in.gravity = s->use_gravity ? v3_scale(s->gravity, w->gravity * w->all) : v3(0, 0, 0);
    in.target0 = rt->tgt_prev;
    in.target1 = rt->in_pos;
    in.colliders = rt->cset.tri_count ? &rt->cset : NULL;
    in.world = fields ? &rt->world : NULL;
    in.weights = w;
    in.step_index = f;
    in.gpu = cm.gpu && cloth_gpu_available();
    rt->substeps = in.substeps;
    if (!cloth_sim_step(rt->sim, &in, &rt->last)) return false;
    rt->live = f;
    tear_after_step(rt, md, f); // S20: what this frame tore pulls nothing from the next one on
    return true;
}

static const char* type_id_of(int mod_type) { return mod_type == MOD_CLOTH ? "CLOTH" : mod_type == MOD_SOFTBODY ? "SOFTBODY" : "ROPE"; }

static void disk_path(const Scene* s, const Modifier* md, char* out, int cap) {
    char name[160];
    snprintf(name, sizeof name, "%s > %s", s->objects[md->object].name, md->name);
    simcache_path(type_id_of(md->type), name, out, cap);
}

// A whole bake left in the instance's .tlsim (an earlier session, or the command line): shown as it is, nothing
// simulated. Looked for once per scene file.
static void disk_try_attach(const Scene* s, ClothRuntime* rt, const Modifier* md) {
    if (rt->baked || rt->baking || rt->disk || rt->disk_gen == simcache_generation() + 1) return;
    rt->disk_gen = simcache_generation() + 1;
    char path[1300];
    disk_path(s, md, path, sizeof path);
    SimCache* c = simcache_open(path, false);
    if (!c) return;
    const SimCacheInfo* in = simcache_info(c);
    int start = start_of(md), end = end_of(md);
    if (end < start) end = start;
    if (in->complete && !strcmp(in->type, type_id_of(md->type)) && in->key == rt->in_shape && in->start == start && in->end == end &&
        simcache_size(c, start) >= sizeof(vec3) * 2 * (size_t)rt->in_verts) {
        rt->disk = c;
        rt->baked = true;
        rt->sim_topo = rt->in_topo;
        rt_cache_clear(rt);
        rt_reset_state(rt);
    } else simcache_close(c); // a bake cut short (the next bake goes on from it) or of another mesh
}

// Moves the solver to s->frame_current; true when the shown shape changed.
static bool advance(Scene* s, ClothRuntime* rt, const Modifier* md) {
    int f = s->frame_current;
    int n = rt->in_verts;
    int start = start_of(md), end = end_of(md);
    if (end < start) end = start;
    uint32_t serial = rt->serial;
    uint64_t sh = settings_hash(md, s);
    disk_try_attach(s, rt, md);
    bool keep_bake = rt->baked && rt->sim_topo == rt->in_topo; // a bake stays until Free Bake (the settings are locked)
    if (!keep_bake && (!rt->sim || rt->sim_topo != rt->in_topo || rt->sim_settings != sh || cloth_sim_vert_count(rt->sim) != n)) {
        if (rt->disk) { // the file is of another mesh or other settings now
            if (rt->baked) simcache_delete(rt->disk); // a bake the mesh no longer fits: gone, as from memory
            else simcache_close(rt->disk);            // a bake in progress: it fails (bake_frame), the file is started again
            rt->disk = NULL;
            if (rt->baking) rt->bake_broken = true;
        }
        cloth_sim_free(rt->sim);
        rt->sim = NULL;
        rt->baked = false;
        rt->outdated = false;
        rt_cache_clear(rt);
        rt_reset_state(rt);
        if (!rt->in_mesh) return false;
        rt->sim = build_sim(md, rt->in_mesh, rt->in_pos, rt->tear, &rt->springs_internal);
        tear_reset(rt);
        rt->sim_topo = rt->in_topo;
        rt->sim_settings = sh;
        if (!rt->sim) return false;
    }
    if (!cache_ensure(rt, start, end)) return false;
    if (rt->baked) {
        int g = f < start ? start : (f > end ? end : f);
        const vec3* p = cache_get(rt, g);
        if (p) show(rt, p, n, f, g);
        return rt->serial != serial;
    }
    float budget = budget_of(md);
    gather_colliders(s, rt, md->object);
    uint64_t ih = input_hash(rt);
    if (f <= start) { // the start: the input itself
        cloth_sim_reset(rt->sim, rt->in_pos);
        if (rt->tear && rt->broken) { // every weld holds again
            memset(rt->broken, 0, (size_t)rt->tear->weld_count);
            tear_apply(rt);
        }
        rt->live = f;
        if (f == start) {
            const vec3* p = cache_get(rt, f);
            if (p && rt->frame_hash[0] != ih) { // the start changed: everything after it too
                cache_cut(rt, f, n);
                p = NULL;
            }
            if (!p) cache_put(rt, f, rt->in_pos, NULL, n, ih, budget);
            rt->outdated = false;
        }
        show(rt, rt->in_pos, n, f, f);
    } else if (f > end) { // after the range: the last frame stays
        const vec3* p = cache_get(rt, end);
        if (p) show(rt, p, n, f, end);
    } else {
        const vec3* p = cache_get(rt, f);
        if (p && rt->frame_hash[f - start] != ih) { // its inputs changed: outdated from here on
            cache_cut(rt, f, n);
            if (rt->live >= f) rt->live = CLOTH_NO_FRAME;
            rt->outdated = true;
            p = NULL;
        }
        if (p) show(rt, p, n, f, f);
        else if (rt->prev_frame == f - 1 && rt->tgt_prev && state_at(rt, md, f - 1) && step_to(s, rt, md, f)) {
            const vec3* x = cloth_sim_positions(rt->sim);
            cache_put(rt, f, x, cloth_sim_velocities(rt->sim), n, ih, budget);
            show(rt, x, n, f, f);
        } else { // a gap (sim_catch_up fills it): the nearest frame before it stays
            for (int g = f - 1; g >= start; g--)
                if (cache_has(rt, g) && (p = cache_get(rt, g)) != NULL) {
                    show(rt, p, n, f, g);
                    break;
                }
        }
    }
    // this frame's inputs are the next step's start
    if (!rt->tgt_prev) rt->tgt_prev = malloc(sizeof *rt->tgt_prev * (size_t)n);
    if (rt->tgt_prev) memcpy(rt->tgt_prev, rt->in_pos, sizeof *rt->tgt_prev * (size_t)n);
    colliders_shift(rt);
    rt->prev_frame = f;
    return rt->serial != serial;
}

static void cloth_evaluate(Scene* s) {
    for (int k = 0; k < s->mods.count; k++) {
        const Modifier* md = &s->mods.items[k];
        if (!is_sim_type(md->type) || !(md->flags & MODF_VIEWPORT)) continue;
        ClothRuntime* rt = rt_find(s, md);
        if (!rt || rt->in_frame != s->frame_current || !rt->in_verts) continue;
        if (advance(s, rt, md)) mods_evaluate_object(s, md->object, -1);
    }
}

// The frame a jump to `frame` must evaluate from (the latest frame before it with a state), CLOTH_NO_FRAME: nothing
static int resume_from(ClothRuntime* rt, const Modifier* md, int frame) {
    int start = start_of(md), end = end_of(md);
    if (rt->baked || !rt->sim) return CLOTH_NO_FRAME;
    if (frame > end) frame = end;
    if (frame <= start || cache_has(rt, frame)) return CLOTH_NO_FRAME;
    for (int g = frame - 1; g > start; g--)
        if (rt->live == g || cache_has(rt, g)) return g;
    return start;
}

static bool lost_frame(Scene* s, int f) { // a simulation has no state at f (its inputs changed: the cache was cut)
    for (int k = 0; k < s->mods.count; k++) {
        const Modifier* md = &s->mods.items[k];
        if (!is_sim_type(md->type) || !(md->flags & MODF_VIEWPORT)) continue;
        ClothRuntime* rt = rt_find(s, md);
        if (rt && !rt->baked && rt->sim && f >= start_of(md) && f <= end_of(md) && rt->live != f && !cache_has(rt, f))
            return true;
    }
    return false;
}

static int cloth_catch_up(Scene* s, int frame) {
    static bool busy; // the evaluations below must not catch up again
    if (busy) return 0;
    int from = CLOTH_NO_FRAME;
    for (int k = 0; k < s->mods.count; k++) {
        const Modifier* md = &s->mods.items[k];
        if (!is_sim_type(md->type) || !(md->flags & MODF_VIEWPORT)) continue;
        ClothRuntime* rt = rt_find(s, md);
        if (!rt) continue;
        int r = resume_from(rt, md, frame);
        if (r != CLOTH_NO_FRAME && (from == CLOTH_NO_FRAME || r < from)) from = r;
    }
    if (from == CLOTH_NO_FRAME) return 0;
    int count = 0;
    busy = true;
    for (int pass = 0; pass < 2; pass++) {
        bool broken = false;
        for (int f = from; f < frame && !broken; f++, count++) {
            s->frame_current = f;
            anim_evaluate_scene(s, (float)f);
            scene_update_world(s);
            scene_evaluate(s, -1);
            broken = lost_frame(s, f);
        }
        if (!broken) break;
        from = s->frame_start; // a cached frame was outdated on the way: from the start
        for (int k = 0; k < s->mods.count; k++)
            if (is_sim_type(s->mods.items[k].type) && start_of(&s->mods.items[k]) < from) from = start_of(&s->mods.items[k]);
    }
    busy = false;
    s->frame_current = frame;
    return count;
}

// --- Registry callbacks ---

static int instance_mod(const Scene* s, int type, int i) {
    for (int k = 0, n = 0; k < s->mods.count; k++)
        if (s->mods.items[k].type == type && n++ == i) return k;
    return -1;
}
static int count_of(const Scene* s, int type) {
    int n = 0;
    for (int k = 0; k < s->mods.count; k++) n += s->mods.items[k].type == type;
    return n;
}
static int cloth_count(const Scene* s) { return count_of(s, MOD_CLOTH); }
static int sb_count(const Scene* s) { return count_of(s, MOD_SOFTBODY); }

static void instance_name(const Scene* s, int type, int i, char* name, int cap, int* object) {
    int k = instance_mod(s, type, i);
    if (k < 0) {
        if (name && cap) name[0] = 0;
        if (object) *object = -1;
        return;
    }
    const Modifier* md = &s->mods.items[k];
    if (name) snprintf(name, (size_t)cap, "%s > %s", s->objects[md->object].name, md->name);
    if (object) *object = md->object;
}
static void cloth_instance(const Scene* s, int i, char* name, int cap, int* object) { instance_name(s, MOD_CLOTH, i, name, cap, object); }
static void sb_instance(const Scene* s, int i, char* name, int cap, int* object) { instance_name(s, MOD_SOFTBODY, i, name, cap, object); }

void cloth_reset(Scene* s, int mod_index) {
    for (int k = 0; k < s->mods.count; k++) {
        if (mod_index >= 0 && k != mod_index) continue;
        if (!is_sim_type(s->mods.items[k].type)) continue;
        ClothRuntime* rt = rt_find(s, &s->mods.items[k]);
        if (!rt || rt->baked) continue;
        rt_cache_clear(rt);
        rt_reset_state(rt);
        rt->out_frame = CLOTH_NO_FRAME;
    }
}

static void reset_type(Scene* s, int type, int i) {
    if (i < 0) {
        for (int k = 0; k < s->mods.count; k++)
            if (s->mods.items[k].type == type) cloth_reset(s, k);
        return;
    }
    int k = instance_mod(s, type, i);
    if (k >= 0) cloth_reset(s, k);
}
static void cloth_reset_cb(Scene* s, int i) { reset_type(s, MOD_CLOTH, i); }
static void sb_reset_cb(Scene* s, int i) { reset_type(s, MOD_SOFTBODY, i); }

// --- Bake: a frame at a time, into the instance's .tlsim (sim_bake.h drives it) ---

static int instance_of_mod(const Scene* s, int mod_index) {
    int n = 0;
    for (int k = 0; k < mod_index; k++) n += s->mods.items[k].type == s->mods.items[mod_index].type;
    return n;
}

static bool bake_begin_mod(Scene* s, int k, int* start, int* end, int* next, char* err, int cap) {
    if (err && cap) err[0] = 0;
    if (k < 0 || k >= s->mods.count || !is_sim_type(s->mods.items[k].type)) return false;
    const Modifier* md = &s->mods.items[k];
    *start = start_of(md);
    *end = end_of(md) < *start ? *start : end_of(md);
    *next = *end + 1;
    ClothRuntime* rt = rt_find(s, md);
    if (rt && rt->baked) return true; // already baked (Free Bake first to bake again)
    cloth_reset(s, k);
    sim_eval_frame(s, *start); // the input at the start: the runtime, its solver and what the file is checked against
    md = &s->mods.items[k];
    rt = rt_find(s, md);
    if (!rt || !rt->sim || rt->in_frame != *start) {
        if (err) snprintf(err, (size_t)cap, "%s", N_("o modificador não está ligado na vista"));
        return false;
    }
    if (rt->baked) return true; // a whole bake was on disk
    uint64_t key2 = fnv(settings_hash(md, s), &rt->in_verts, sizeof rt->in_verts);
    char path[1300], name[160];
    disk_path(s, md, path, sizeof path);
    snprintf(name, sizeof name, "%s > %s", s->objects[md->object].name, md->name);
    SimCache* c = rt->disk ? rt->disk : simcache_open(path, true);
    rt->disk = NULL;
    if (c) { // a bake cut short: goes on when it is of this mesh, these settings and this range
        const SimCacheInfo* in = simcache_info(c);
        int last = simcache_last_contiguous(c);
        bool valid = !strcmp(in->type, type_id_of(md->type)) && in->key == rt->in_shape && in->key2 == key2 && in->start == *start &&
                     in->end == *end && last >= *start &&
                     simcache_size(c, last) == sizeof(vec3) * 2 * (size_t)rt->in_verts + sizeof(float) * (size_t)cloth_sim_extra_count(rt->sim);
        if (valid) simcache_truncate(c, last + 1); // frames after a hole were simulated from frames that are gone
        else {
            simcache_close(c);
            c = NULL;
        }
    }
    if (!c) c = simcache_create(path, type_id_of(md->type), name, rt->in_shape, key2, *start, *end);
    if (!c) {
        if (err) snprintf(err, (size_t)cap, "%s", N_("Não foi possível gravar o bake"));
        return false;
    }
    rt->disk = c;
    rt->baking = true;
    rt->bake_broken = false;
    rt_cache_clear(rt);
    rt_reset_state(rt);
    rt->out_frame = CLOTH_NO_FRAME;
    if (!cache_ensure(rt, *start, *end)) return false;
    for (int f = *start; f <= *end; f++) rt->frame_hash[f - *start] = simcache_tag(c, f);
    int last = simcache_last_contiguous(c);
    if (last > *start) { // the last frame on disk, checked against its inputs as they are now
        sim_eval_frame(s, last);
        if (!cache_has(rt, last)) last = *start - 1; // they changed: from the start
    }
    if (last <= *start) {
        simcache_truncate(c, *start);
        rt_reset_state(rt);
        sim_eval_frame(s, *start);
        last = *start;
        if (!cache_has(rt, last) || rt->bake_broken) {
            if (err) snprintf(err, (size_t)cap, "%s", N_("Não foi possível gravar o bake"));
            rt->baking = false;
            return false;
        }
    }
    *next = last + 1;
    return true;
}

static bool bake_frame_mod(Scene* s, int k, int frame, char* err, int cap) {
    ClothRuntime* rt = k >= 0 && k < s->mods.count ? rt_find(s, &s->mods.items[k]) : NULL;
    if (!rt || !rt->baking || !rt->disk) {
        if (err) snprintf(err, (size_t)cap, "%s", N_("a simulação mudou durante o bake"));
        return false;
    }
    if (rt->bake_broken) {
        if (err) snprintf(err, (size_t)cap, "%s", N_("Não foi possível gravar o bake"));
        return false;
    }
    if (!cache_has(rt, frame)) {
        if (err) snprintf(err, (size_t)cap, "%s", N_("um quadro não pôde ser simulado"));
        return false;
    }
    return true;
}

static void bake_end_mod(Scene* s, int k, bool done) {
    ClothRuntime* rt = k >= 0 && k < s->mods.count ? rt_find(s, &s->mods.items[k]) : NULL;
    if (!rt || !rt->baking) return;
    rt->baking = false;
    if (done && rt->disk && !rt->bake_broken) {
        rt->baked = true; // shown from the file from now on
        rt->outdated = false;
    } else { // stopped: the file waits for the next bake; the simulation plays again as before
        rt_cache_clear(rt);
        rt_reset_state(rt);
        rt->out_frame = CLOTH_NO_FRAME;
    }
}

bool cloth_bake(Scene* s, int mod_index, int task_id, char* err, int cap) {
    if (err && cap) err[0] = 0;
    if (mod_index < 0 || mod_index >= s->mods.count || !is_sim_type(s->mods.items[mod_index].type)) return false;
    const SimType* t = sim_type_find(type_id_of(s->mods.items[mod_index].type));
    return t && sim_bake_run(s, t, instance_of_mod(s, mod_index), task_id, err, cap);
}

void cloth_free_bake(Scene* s, int mod_index) {
    if (mod_index < 0 || mod_index >= s->mods.count || !is_sim_type(s->mods.items[mod_index].type)) return;
    ClothRuntime* rt = rt_find(s, &s->mods.items[mod_index]);
    if (rt && rt->disk) { // the file goes with the bake
        simcache_delete(rt->disk);
        rt->disk = NULL;
    } else {
        char path[1300];
        disk_path(s, &s->mods.items[mod_index], path, sizeof path);
        simcache_remove_file(path); // a bake cut short in an earlier session
    }
    if (!rt) return;
    rt->baked = false;
    rt->baking = false;
    cloth_reset(s, mod_index);
}

bool cloth_is_baked(const Scene* s, int mod_index) {
    ClothRuntime* rt = cloth_runtime_find(s, mod_index);
    return rt && rt->baked;
}

static bool bake_type(Scene* s, int type, int i, int task_id, char* err, int cap) {
    int k = instance_mod(s, type, i);
    return k >= 0 && cloth_bake(s, k, task_id, err, cap);
}
static bool begin_type(Scene* s, int type, int i, int* start, int* end, int* next, char* err, int cap) {
    return bake_begin_mod(s, instance_mod(s, type, i), start, end, next, err, cap);
}
static bool cloth_begin_cb(Scene* s, int i, int* a, int* b, int* n, char* err, int cap) { return begin_type(s, MOD_CLOTH, i, a, b, n, err, cap); }
static bool sb_begin_cb(Scene* s, int i, int* a, int* b, int* n, char* err, int cap) { return begin_type(s, MOD_SOFTBODY, i, a, b, n, err, cap); }
static bool rope_begin_cb(Scene* s, int i, int* a, int* b, int* n, char* err, int cap) { return begin_type(s, MOD_ROPE, i, a, b, n, err, cap); }
static bool cloth_frame_cb(Scene* s, int i, int f, char* err, int cap) { return bake_frame_mod(s, instance_mod(s, MOD_CLOTH, i), f, err, cap); }
static bool sb_frame_cb(Scene* s, int i, int f, char* err, int cap) { return bake_frame_mod(s, instance_mod(s, MOD_SOFTBODY, i), f, err, cap); }
static bool rope_frame_cb(Scene* s, int i, int f, char* err, int cap) { return bake_frame_mod(s, instance_mod(s, MOD_ROPE, i), f, err, cap); }
static void cloth_end_cb(Scene* s, int i, bool done) { bake_end_mod(s, instance_mod(s, MOD_CLOTH, i), done); }
static void sb_end_cb(Scene* s, int i, bool done) { bake_end_mod(s, instance_mod(s, MOD_SOFTBODY, i), done); }
static void rope_end_cb(Scene* s, int i, bool done) { bake_end_mod(s, instance_mod(s, MOD_ROPE, i), done); }
static bool cloth_bake_cb(Scene* s, int i, int task_id, char* err, int cap) { return bake_type(s, MOD_CLOTH, i, task_id, err, cap); }
static bool sb_bake_cb(Scene* s, int i, int task_id, char* err, int cap) { return bake_type(s, MOD_SOFTBODY, i, task_id, err, cap); }
static void free_bake_type(Scene* s, int type, int i) {
    int k = instance_mod(s, type, i);
    if (k >= 0) cloth_free_bake(s, k);
}
static void cloth_free_bake_cb(Scene* s, int i) { free_bake_type(s, MOD_CLOTH, i); }
static void sb_free_bake_cb(Scene* s, int i) { free_bake_type(s, MOD_SOFTBODY, i); }

static int frame_states(const Scene* s, int type, int i, int start, int count, uint8_t* out) {
    int k = instance_mod(s, type, i);
    ClothRuntime* rt = k >= 0 ? rt_find(s, &s->mods.items[k]) : NULL;
    for (int f = 0; f < count; f++) {
        bool p = rt && cache_has(rt, start + f);
        out[f] = !p ? SIM_FRAME_NONE : (rt->baked ? SIM_FRAME_BAKED : (rt->outdated ? SIM_FRAME_OUTDATED : SIM_FRAME_CACHED));
    }
    return count;
}
static int cloth_frames_cb(const Scene* s, int i, int start, int count, uint8_t* out) { return frame_states(s, MOD_CLOTH, i, start, count, out); }
static int sb_frames_cb(const Scene* s, int i, int start, int count, uint8_t* out) { return frame_states(s, MOD_SOFTBODY, i, start, count, out); }

void cloth_info(const Scene* s, int mod_index, ClothInfo* out) {
    memset(out, 0, sizeof *out);
    ClothRuntime* rt = cloth_runtime_find(s, mod_index);
    if (!rt) return;
    out->verts = rt->in_verts;
    for (int k = 0; k < rt->frame_cap; k++) out->frames_cached += rt->frames[k] != NULL;
    if (disk_in_use(rt)) out->frames_cached += simcache_info(rt->disk)->frames;
    out->colors = rt->sim ? cloth_sim_color_count(rt->sim) : 0;
    out->contacts = rt->last.contacts;
    out->self_contacts = rt->last.self_contacts;
    out->memory = rt->bytes + cloth_sim_memory(rt->sim) + simcache_memory_of(rt->disk);
    out->ms_step = rt->last.ms_total;
    out->ms_detect = rt->last.ms_detect;
    out->gpu = rt->last.gpu;
    out->baked = rt->baked;
    out->outdated = rt->outdated;
    out->frame_simulated = rt->live;
    out->substeps = rt->substeps;
    out->tear_welds = rt->tear ? rt->tear->weld_count : 0;
    out->tear_torn = rt->torn;
    out->internal_springs = rt->springs_internal;
}

static void stats_type(const Scene* s, int type, int i, SimStats* out) {
    memset(out, 0, sizeof *out);
    int k = instance_mod(s, type, i);
    if (k < 0) return;
    ClothInfo ci;
    cloth_info(s, k, &ci);
    out->elements = ci.verts;
    out->frames_cached = ci.frames_cached;
    out->memory = ci.memory;
    out->ms_step = ci.ms_step;
    out->gpu = ci.gpu;
    out->baked = ci.baked;
    snprintf(out->info, sizeof out->info, "%d %s, %d %s", ci.verts, TR("vértices"), ci.substeps, TR("subpassos"));
}
static void cloth_stats_cb(const Scene* s, int i, SimStats* out) { stats_type(s, MOD_CLOTH, i, out); }
static void sb_stats_cb(const Scene* s, int i, SimStats* out) { stats_type(s, MOD_SOFTBODY, i, out); }

static int rope_count(const Scene* s) { return count_of(s, MOD_ROPE); }
static void rope_instance(const Scene* s, int i, char* name, int cap, int* object) { instance_name(s, MOD_ROPE, i, name, cap, object); }
static void rope_reset_cb(Scene* s, int i) { reset_type(s, MOD_ROPE, i); }
static bool rope_bake_cb(Scene* s, int i, int task_id, char* err, int cap) { return bake_type(s, MOD_ROPE, i, task_id, err, cap); }
static void rope_free_bake_cb(Scene* s, int i) { free_bake_type(s, MOD_ROPE, i); }
static int rope_frames_cb(const Scene* s, int i, int start, int count, uint8_t* out) { return frame_states(s, MOD_ROPE, i, start, count, out); }
static void rope_stats_cb(const Scene* s, int i, SimStats* out) { stats_type(s, MOD_ROPE, i, out); }

static void cloth_scene_freed(Scene* s) {
    for (int k = 0; k < g_rt_count;) {
        if (g_rt[k]->scene == s) {
            rt_free(g_rt[k]);
            g_rt[k] = g_rt[--g_rt_count];
        } else k++;
    }
}

bool cloth_apply_current_shape(Scene* s, int mod_index) {
    ClothRuntime* rt = cloth_runtime_find(s, mod_index);
    if (!rt || !rt->out) return false;
    const Modifier* md = &s->mods.items[mod_index];
    Object* o = &s->objects[md->object];
    if (o->mesh < 0) return false;
    Mesh* m = &s->meshes[o->mesh];
    if ((int)m->vert_count != rt->out_verts) return false; // a modifier before the cloth changes the topology
    mat4 inv;
    if (!mat4_inverse(object_matrix(o), &inv)) return false;
    for (uint32_t i = 0; i < m->vert_count; i++) m->co[i] = mat4_mul_point(inv, rt->out[i]);
    mesh_update_positions(m);
    m->revision++;
    cloth_reset(s, mod_index);
    return true;
}

static void sim_types_register(void);

void cloth_sim_register(void) {
    static const ModStageHook hook = { stage_key, stage_run };
    mods_register_stage(MOD_CLOTH, &hook);
    mods_register_stage(MOD_SOFTBODY, &hook);
    mods_register_stage(MOD_ROPE, &hook);
    sim_types_register();
}

static void evaluate_all(Scene* s) { cloth_evaluate(s); }

static void sim_types_register(void) {
    SimType cloth = { 0 };
    cloth.id = "CLOTH";
    cloth.name = N_("Tecidos");
    cloth.icon = ICON_PHYSICS;
    cloth.stage = SIM_STAGE_GEOMETRY;
    cloth.order = 40;
    cloth.count = cloth_count;
    cloth.instance = cloth_instance;
    cloth.evaluate = evaluate_all; // both types advance together (one pass over the stack)
    cloth.catch_up = cloth_catch_up;
    cloth.reset = cloth_reset_cb;
    cloth.bake = cloth_bake_cb;
    cloth.bake_begin = cloth_begin_cb, cloth.bake_frame = cloth_frame_cb, cloth.bake_end = cloth_end_cb;
    cloth.free_bake = cloth_free_bake_cb;
    cloth.frame_states = cloth_frames_cb;
    cloth.stats = cloth_stats_cb;
    cloth.scene_freed = cloth_scene_freed;
    sim_type_register(&cloth);
    SimType sb = cloth;
    sb.id = "SOFTBODY";
    sb.name = N_("Corpos macios");
    sb.order = 41;
    sb.count = sb_count;
    sb.instance = sb_instance;
    sb.evaluate = NULL; // done by the cloth type's pass
    sb.catch_up = NULL;
    sb.reset = sb_reset_cb;
    sb.bake = sb_bake_cb;
    sb.bake_begin = sb_begin_cb, sb.bake_frame = sb_frame_cb, sb.bake_end = sb_end_cb;
    sb.free_bake = sb_free_bake_cb;
    sb.frame_states = sb_frames_cb;
    sb.stats = sb_stats_cb;
    sb.scene_freed = NULL;
    sim_type_register(&sb);
    SimType rp = sb;
    rp.id = "ROPE";
    rp.name = N_("Cordas");
    rp.order = 42;
    rp.count = rope_count;
    rp.instance = rope_instance;
    rp.reset = rope_reset_cb;
    rp.bake = rope_bake_cb;
    rp.bake_begin = rope_begin_cb, rp.bake_frame = rope_frame_cb, rp.bake_end = rope_end_cb;
    rp.free_bake = rope_free_bake_cb;
    rp.frame_states = rope_frames_cb;
    rp.stats = rope_stats_cb;
    sim_type_register(&rp);
}

void cloth_mesh_grid(Mesh* m, int nx, int ny, float sx, float sy, bool vertical) {
    if (nx < 2) nx = 2;
    if (ny < 2) ny = 2;
    mesh_free(m);
    mesh_reset(m);
    for (int j = 0; j < ny; j++)
        for (int i = 0; i < nx; i++) {
            float u = (float)i / (nx - 1), v = (float)j / (ny - 1);
            float x = sx * (u - 0.5f), y = sy * (v - 0.5f);
            mesh_add_vert(m, vertical ? v3(x, 0.0f, y) : v3(x, y, 0.0f));
        }
    for (int j = 0; j + 1 < ny; j++)
        for (int i = 0; i + 1 < nx; i++) {
            uint32_t a = (uint32_t)(j * nx + i), q[4] = { a, a + 1, a + (uint32_t)nx + 1, a + (uint32_t)nx };
            float uv[4][2];
            for (int k = 0; k < 4; k++) {
                uv[k][0] = (float)(q[k] % (uint32_t)nx) / (nx - 1);
                uv[k][1] = (float)(q[k] / (uint32_t)nx) / (ny - 1);
            }
            mesh_add_face_uv(m, q, (const float(*)[2])uv, 4);
        }
    mesh_rebuild(m);
}

const ClothSim* cloth_runtime_sim(const ClothRuntime* rt) { return rt ? rt->sim : NULL; }

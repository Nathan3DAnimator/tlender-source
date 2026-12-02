// Hair objects in the scene: slots, Add > Hair, the evaluation (children tables, dynamics) and bounds.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "hair.h"
#include "hair_dynamics.h"
#include "hair_physics_internal.h"
#include "sim_sdf.h"
#include "armature.h"
#include "shapekey.h"
#include "anim.h"
#include "physics.h"
#include "platform.h"
#include "retopo.h"
#include "scene.h"
#include "sim.h"
#include "tasks.h"
#include "i18n.h"
#include "io_common.h"
#include <stdio.h>

static bool grow_hairs(Scene* s, int count) {
    if (count <= s->hair_cap) return true;
    int cap = s->hair_cap ? s->hair_cap : 4;
    while (cap < count) cap *= 2;
    Hair* n = realloc(s->hairs, sizeof *n * (size_t)cap);
    if (!n) return false;
    memset(n + s->hair_cap, 0, sizeof *n * (size_t)(cap - s->hair_cap));
    s->hairs = n;
    s->hair_cap = cap;
    return true;
}

bool scene_reserve_hairs(Scene* s, int count) { return grow_hairs(s, count); }

int scene_alloc_hair(Scene* s) {
    for (int i = 0; i < s->hair_cap; i++)
        if (!s->hairs[i].used) {
            hair_reset(&s->hairs[i]);
            return i;
        }
    int i = s->hair_cap;
    if (!grow_hairs(s, i + 1)) return -1;
    hair_reset(&s->hairs[i]);
    return i;
}

const Hair* object_hair_c(const Scene* s, const Object* o) {
    if (!o || o->type != OBJ_HAIR || o->hair < 0 || o->hair >= s->hair_cap || !s->hairs[o->hair].used) return NULL;
    return &s->hairs[o->hair];
}

Hair* object_hair(Scene* s, const Object* o) { return (Hair*)object_hair_c(s, o); }

const Mesh* hair_rest_mesh(const Scene* s, const Hair* h, const vec3** def, mat4* world) {
    if (def) *def = NULL;
    int si = hair_surface_object(s, h);
    if (si < 0) return NULL;
    const Object* so = &s->objects[si];
    const Mesh* rest = &s->meshes[so->mesh];
    if (world) *world = object_matrix(so);
    if (def) *def = hair_surface_def(s, h, so, NULL);
    return rest;
}

// 22/11/2026, the user's BonesCollision.tlend: the fur of the hands stayed in the air where the hands rest (T-pose)
// while the hands moved. Their meshes have a Subdivision before the Armature: the evaluated mesh has more vertices
// than the one the roots sit on, so the hair took no deformation at all.
const vec3* hair_surface_def(const Scene* s, const Hair* h, const Object* so, uint64_t* key) {
    if (key) *key = 0;
    if (!so || so->type != OBJ_MESH || so->mesh < 0) return NULL;
    const Mesh* rest = &s->meshes[so->mesh];
    const Mesh* e = object_eval_mesh(s, so);
    if (e && e != rest && e->vert_count == rest->vert_count) {
        if (key) {
            uint64_t k = 1469598103934665603ull ^ (uint64_t)(uintptr_t)e;
            k = (k ^ rest->deform_serial) * 1099511628211ull;
            k = (k ^ e->revision) * 1099511628211ull;
            *key = k ^ (uint64_t)e->deform_serial << 32;
        }
        return e->co;
    }
    if (!e || e == rest || !rest->vert_count) return NULL; // as it rests (or a stack with its topology, done above)
    int ai = object_deform_armature(s, so);
    const Armature* a = ai >= 0 ? object_armature_c(s, &s->objects[ai]) : NULL;
    bool sk = shapekeys_active(rest);
    mat4 inv;
    if ((!a || !a->bone_count || !rest->vgroup_count) && !sk) return NULL;
    if (a && !mat4_inverse(object_matrix(so), &inv)) a = NULL;
    struct HairRuntime* rt = hair_runtime((Hair*)h, rest);
    uint64_t* slot = NULL;
    vec3* out = hair_runtime_surface_def(rt, rest->vert_count, &slot);
    if (!out) return NULL;
    mat4 rel = a ? mat4_mul(inv, object_matrix(&s->objects[ai])) : mat4_identity();
    const DeformLayout* l = a ? armature_deform_layout(a, rel, (Mesh*)rest) : NULL;
    uint64_t k = 0x48414952444546ull; // "HAIRDEF"
    if (l) k ^= armature_deform_key(a, l) * 1099511628211ull;
    for (int i = 0; i < 16; i++) {
        int64_t q = (int64_t)llroundf(rel.m[i] * 1e5f);
        k = (k ^ (uint64_t)q) * 1099511628211ull;
    }
    k = (k ^ rest->revision) * 1099511628211ull;
    k = (k ^ rest->weight_revision) * 1099511628211ull;
    if (sk) k = (k ^ shapekeys_eval_hash(rest)) * 1099511628211ull;
    if (a) k = (k ^ a->revision) * 1099511628211ull;
    if (k == 0) k = 1;
    if (*slot != k) {
        const vec3* in = rest->co;
        if (sk) {
            shapekeys_evaluate(rest, out);
            in = out;
        }
        if (l) armature_deform_from_ex(a, rel, (Mesh*)rest, in, out, so->deform_preserve_volume);
        else if (!sk) memcpy(out, rest->co, sizeof *out * rest->vert_count);
        *slot = k;
    }
    if (key) *key = k;
    return out;
}

int scene_add_hair(Scene* s, int surface, int preset) {
    if (surface < 0 || surface >= s->object_count || s->objects[surface].type != OBJ_MESH || s->objects[surface].mesh < 0)
        return -1;
    if (!scene_reserve_objects(s, s->object_count + 1)) return -1;
    int hi = scene_alloc_hair(s);
    if (hi < 0) return -1;
    Hair* h = &s->hairs[hi];
    const Object* so = &s->objects[surface];
    snprintf(h->surface, sizeof h->surface, "%s", so->name);
    if (preset == HAIR_PRESET_SCATTER) // the selected objects (not the surface) are what is scattered
        for (int i = 0; i < s->object_count && h->inst_count < HAIR_MAX_INSTANCE_OBJECTS; i++) {
            const Object* o = &s->objects[i];
            if (i == surface || !o->selected || o->type != OBJ_MESH) continue;
            snprintf(h->inst_objects[h->inst_count++], TL_HAIR_NAME_LEN, "%s", o->name);
        }
    hair_build_preset(h, &s->meshes[so->mesh], preset);
    Object* o = scene_new_object(s, OBJ_HAIR, preset == HAIR_PRESET_SCATTER ? "Scatter" : "Curves", v3(0, 0, 0));
    if (!o) {
        hair_free(h);
        return -1;
    }
    o->hair = hi;
    o->color[0] = h->color[0], o->color[1] = h->color[1], o->color[2] = h->color[2];
    int index = s->object_count - 1;
    // A child of the surface without an inverse: its space is the surface's (where the guides live)
    scene_set_parent(s, index, surface, PARENT_OBJECT, NULL, PARENT_SET_NO_INVERSE);
    scene_select_only(s, index);
    return index;
}

void hair_object_bounds(const Scene* s, const Object* o, vec3* lo, vec3* hi) {
    const Hair* h = object_hair_c(s, o);
    const Mesh* m = h ? hair_rest_mesh(s, h, NULL, NULL) : NULL;
    *lo = v3(-0.5f, -0.5f, -0.5f), *hi = v3(0.5f, 0.5f, 0.5f);
    if (!h) return;
    bool any = false;
    vec3 a = v3(1e30f, 1e30f, 1e30f), b = v3(-1e30f, -1e30f, -1e30f);
    for (uint32_t i = 0; i < h->guides.pt_count; i++) {
        a = v3_min(a, h->guides.pts[i]);
        b = v3_max(b, h->guides.pts[i]);
        any = true;
    }
    if (m && m->vert_count && h->kind == HAIR_STRANDS && h->children) { // children cover the surface
        float grow = 0.0f;
        for (uint32_t c = 0; c < h->guides.count; c++) grow = fmaxf(grow, guides_length(&h->guides, c));
        if (h->guides.count == 0) grow = 0.05f;
        a = v3_min(a, v3_sub(m->bmin, v3(grow, grow, grow)));
        b = v3_max(b, v3_add(m->bmax, v3(grow, grow, grow)));
        any = true;
    } else if (m && m->vert_count && h->kind == HAIR_INSTANCES) {
        float g = h->inst_scale;
        a = v3_min(a, v3_sub(m->bmin, v3(g, g, g)));
        b = v3_max(b, v3_add(m->bmax, v3(g, g, g)));
        any = true;
    }
    if (any) *lo = a, *hi = b;
}

// The scene's physics for the hair simulations (physics.h): the force fields and colliders of this moment, built once
// per evaluation when a hair simulates.
typedef struct HairPhys {
    PhysWorld world;
    PhysWeights weights;
    int step;
} HairPhys;

static vec3 phys_force(void* user, vec3 pos, vec3 vel) {
    HairPhys* p = user;
    return phys_world_force(&p->world, &p->weights, pos, vel, 0.0f, 0.0f, 0, p->step);
}

// The point's step against the colliders: on a hit it stops at the surface and keeps the part of the step along it.
static bool phys_collide(void* user, vec3 from, vec3* to, float radius) {
    HairPhys* p = user;
    PhysHit hit;
    if (!phys_world_raycast(&p->world, from, *to, radius, -1, &hit)) return false;
    vec3 at = v3_add(from, v3_scale(v3_sub(*to, from), hit.t));
    vec3 rest = v3_sub(*to, at);
    rest = v3_sub(rest, v3_scale(hit.normal, v3_dot(rest, hit.normal))); // slide along the surface
    *to = v3_add(v3_add(at, v3_scale(hit.normal, 1e-4f)), rest);
    PhysHit again; // the slide must not go through another face
    if (phys_world_raycast(&p->world, v3_add(at, v3_scale(hit.normal, 1e-4f)), *to, radius, -1, &again))
        *to = v3_add(at, v3_scale(hit.normal, 1e-4f));
    return true;
}

// The hair's own surface for the strand solver (HairDynamics.collide_surface): a BVH of the deformed surface in the
// object's space (a rigid move does not rebuild it), a few kept by key.
typedef struct HairSurfCol {
    RetopoSurface surf;
    uint64_t key;
    bool built;
    mat4 world, inv;
    float scale, reach;
} HairSurfCol;

#define HAIR_SURF_SLOTS 8
static HairSurfCol g_surf[HAIR_SURF_SLOTS];
static int g_surf_next;

static HairSurfCol* surface_collider(const Mesh* m, mat4 world, float reach) {
    uint64_t key = retopo_surface_key(m, mat4_identity());
    HairSurfCol* c = NULL;
    for (int i = 0; i < HAIR_SURF_SLOTS && !c; i++)
        if (g_surf[i].built && g_surf[i].key == key) c = &g_surf[i];
    if (!c) {
        c = &g_surf[g_surf_next];
        g_surf_next = (g_surf_next + 1) % HAIR_SURF_SLOTS;
        if (c->built) retopo_surface_free(&c->surf);
        c->built = retopo_surface_build(&c->surf, m, mat4_identity());
        c->key = key;
        if (!c->built) return NULL;
    }
    c->world = world;
    if (!mat4_inverse(world, &c->inv)) return NULL;
    float sx = v3_len(mat4_mul_dir(world, v3(1, 0, 0))), sy = v3_len(mat4_mul_dir(world, v3(0, 1, 0)));
    float sz = v3_len(mat4_mul_dir(world, v3(0, 0, 1)));
    c->scale = fmaxf((sx + sy + sz) / 3.0f, 1e-6f);
    c->reach = reach / c->scale;
    return c;
}

// A point inside (or closer than the margin to) the surface, along the normal of the triangle under it, goes out to the
// margin. Only where the point lies over the triangle: an open surface's edge does not catch what hangs past it.
static bool surface_push(void* user, vec3* p, float margin) {
    HairSurfCol* c = user;
    vec3 lp = mat4_mul_point(c->inv, *p), q, n;
    uint32_t tri;
    if (!retopo_surface_nearest(&c->surf, lp, c->reach, &q, &n, &tri)) return false;
    float m = margin / c->scale;
    vec3 d = v3_sub(lp, q);
    float h = v3_dot(d, n);
    if (h >= m) return false;
    vec3 side = v3_sub(d, v3_scale(n, h));
    if (v3_len(side) > 1e-5f + 1e-3f * fabsf(h)) return false;
    *p = mat4_mul_point(c->world, v3_add(q, v3_scale(n, m)));
    return true;
}

// The strand solver's surface collider is built on its first push (a frame restored from the cache needs none).
typedef struct LazySurf {
    const Mesh* m;
    mat4 world;
    float reach;
    HairSurfCol* col;
    bool tried;
} LazySurf;

static bool surface_push_lazy(void* user, vec3* p, float margin) {
    LazySurf* l = user;
    if (!l->tried) {
        l->tried = true;
        l->col = surface_collider(l->m, l->world, l->reach);
    }
    return l->col && surface_push(l->col, p, margin);
}

// The surface's triangles as vertex indices (the whole-frame solvers' field), kept per mesh and topology.
typedef struct TriCache {
    const Mesh* m;
    uint64_t stamp;
    uint32_t* tris;
    uint32_t count;
} TriCache;
static TriCache g_tris[4];
static int g_tris_next;

static const TriCache* surface_tris(const Mesh* m) {
    for (int i = 0; i < 4; i++)
        if (g_tris[i].m == m && g_tris[i].stamp == m->topo_stamp && g_tris[i].tris) return &g_tris[i];
    TriCache* c = &g_tris[g_tris_next];
    g_tris_next = (g_tris_next + 1) % 4;
    free(c->tris);
    memset(c, 0, sizeof *c);
    c->tris = malloc(sizeof *c->tris * 3 * (m->tri_count ? m->tri_count : 1));
    if (!c->tris) return NULL;
    for (uint32_t t = 0; t < m->tri_count; t++) hair_tri_vertices(m, t, c->tris + 3 * t);
    c->m = m;
    c->stamp = m->topo_stamp;
    c->count = m->tri_count;
    return c;
}

// The bake: the hair being baked (its evaluations keep every frame and write the files), and the scene file the
// disk bakes go next to.
static const Hair* g_bake_hair;
static char g_file_path[1024];

void hair_sim_set_file_path(const char* path) { snprintf(g_file_path, sizeof g_file_path, "%s", path ? path : ""); }

void hair_bake_dir(const Scene* s, int obj, char* out, int cap) {
    const Hair* h = obj >= 0 && obj < s->object_count ? object_hair_c(s, &s->objects[obj]) : NULL;
    if (h && h->dyn.bake_dir[0]) {
        snprintf(out, (size_t)cap, "%s", h->dyn.bake_dir);
        return;
    }
    const char* name = obj >= 0 && obj < s->object_count ? s->objects[obj].name : "hair";
    if (g_file_path[0]) {
        char base[1024];
        snprintf(base, sizeof base, "%s", g_file_path);
        char* dot = strrchr(base, '.');
        char* slash = strrchr(base, '\\');
        char* slash2 = strrchr(base, '/');
        if (slash2 > slash) slash = slash2;
        if (dot && (!slash || dot > slash)) *dot = 0;
        snprintf(out, (size_t)cap, "%s_hair/%s", base, name);
    } else {
        char cfg[1024];
        if (tl_config_dir(cfg, sizeof cfg)) snprintf(out, (size_t)cap, "%s/hair/%s", cfg, name);
        else snprintf(out, (size_t)cap, "hair/%s", name);
    }
}

static HairEvalProfile g_prof;
const HairEvalProfile* hair_eval_profile(void) { return &g_prof; }

// Dynamics: the targets (rest shapes on the posed surface), a step, and the simulated shapes back to the rest space.
static void evaluate_dynamics(Scene* s, int obj, Hair* h, const Mesh* rest, HairPhys* phys) {
    struct HairRuntime* rt = h->rt;
    HairSim** sim = hair_runtime_sim(rt);
    if (!sim) return;
    if (!h->dyn.on || h->guides.count == 0) {
        if (*sim) {
            hair_sim_free(*sim);
            *sim = NULL;
            hair_shapes_changed(h); // the guide table is made from the guides again
        }
        return;
    }
    double t0 = tl_time_seconds();
    const vec3* def = NULL;
    mat4 world = mat4_identity();
    hair_rest_mesh(s, h, &def, &world);
    uint32_t n = h->guides.pt_count;
    vec3* target = malloc(sizeof *target * (n ? n : 1));
    vec3* back = malloc(sizeof *back * (n ? n : 1));
    if (target && back) {
        hair_guides_map(h, rest, def, h->guides.pts, target, false);
        if (!def) memcpy(target, h->guides.pts, sizeof *target * n);
        double t1 = tl_time_seconds();
        g_prof.targets_ms += (t1 - t0) * 1e3;
        HairSimEnv env;
        memset(&env, 0, sizeof env);
        env.gravity = s->use_gravity ? s->gravity : v3(0.0f, 0.0f, 0.0f);
        env.radius = fmaxf(h->radius_root, 0.0005f);
        if (phys && phys->world.fields) env.force = phys_force, env.force_user = phys;
        if (phys && phys->world.tris) env.collide = phys_collide, env.collide_user = phys;
        if (phys) env.key = phys->world.key;
        char bdir[300] = "";
        if (h->dyn.bake_disk) hair_bake_dir(s, obj, bdir, sizeof bdir);
        env.bake_dir = bdir;
        env.baking = g_bake_hair == h;
        const HairSolver* solver = hair_solver_find(h->dyn.solver);
        if (!solver) solver = hair_solver_at(0);
        int si = hair_surface_object(s, h);
        LazySurf lazy;
        memset(&lazy, 0, sizeof lazy);
        HairSurfaceIn surf;
        memset(&surf, 0, sizeof surf);
        float* rootq = NULL;
        if (solver && solver->frame) { // whole-frame solvers (the GPU's): root frames, the surface's triangles, the world
            rootq = malloc(sizeof(float) * 4 * h->guides.count);
            if (rootq) hair_guide_frames(h, rest, def, world, rootq);
            env.root_q = rootq;
            env.step = s->frame_current;
            if (phys && phys->world.data) env.phys = phys->world.data, env.phys_count = phys->world.count;
            if (h->dyn.collide_surface && si >= 0) {
                const Mesh* em = def ? object_eval_mesh(s, &s->objects[si]) : rest;
                const TriCache* tc = surface_tris(rest);
                if (em && tc && em->vert_count == rest->vert_count) {
                    surf.verts = em->co;
                    surf.vert_count = em->vert_count;
                    surf.tris = tc->tris;
                    surf.tri_count = tc->count;
                    surf.to_world = world;
                    uint64_t k = 1469598103934665603ull;
                    k = (k ^ (uint64_t)(uintptr_t)em) * 1099511628211ull;
                    k = (k ^ rest->deform_serial) * 1099511628211ull;
                    k = (k ^ em->revision) * 1099511628211ull;
                    k = (k ^ rest->revision) * 1099511628211ull;
                    surf.key = k;
                    surf.topo = rest->topo_stamp ^ ((uint64_t)tc->count << 32);
                    env.surf = &surf;
                }
            }
        } else if (h->dyn.collide_surface && solver && solver->world_space && si >= 0) {
            // the strand solver: the surface's BVH, built when a point first needs it; it reaches a few segments in
            const Mesh* em = object_eval_mesh(s, &s->objects[si]);
            float reach = 0.0f;
            for (uint32_t c = 0; c < h->guides.count; c++) {
                uint32_t np = h->guides.start[c + 1] - h->guides.start[c];
                if (np > 1) reach = fmaxf(reach, 3.0f * guides_length(&h->guides, c) / (float)(np - 1));
            }
            lazy.m = em ? em : rest;
            lazy.world = world;
            lazy.reach = fmaxf(reach, 0.01f);
            env.surface = surface_push_lazy, env.surface_user = &lazy;
        }
        double t2 = tl_time_seconds();
        g_prof.surface_ms += (t2 - t1) * 1e3;
        bool stepped = hair_sim_update(sim, &h->dyn, &h->guides, target, s->frame_current, s->frame_start, s->fps, world, &env);
        double t3 = tl_time_seconds();
        g_prof.sim_ms += (t3 - t2) * 1e3;
        if (stepped) {
            g_prof.simulated++;
            const vec3* p = hair_sim_points(*sim);
            if (p) {
                if (def) hair_guides_map(h, rest, def, p, back, true);
                else memcpy(back, p, sizeof *back * n);
                hair_runtime_set_guides(rt, h, rest, back);
            }
        }
        g_prof.back_ms += (tl_time_seconds() - t3) * 1e3;
        free(rootq);
    }
    free(target);
    free(back);
}

// S2: the scene's colliders as signed distance grids made on the GPU for the realistic (GPU) solver, when the scene
// asks for them and every simulating hair uses that solver; the physics world then leaves those objects out (their
// deformed meshes are not computed on the CPU for the hair).
static SimColClient* g_hair_col;
static int g_hair_col_frame;
static SimColStats g_hair_col_stats;
static int g_hair_col_count;

static bool hair_col_skip(void* user, int object) {
    (void)user;
    return simcol_client_has(g_hair_col, object);
}

static void hair_gpu_colliders(Scene* s, bool simulate) {
    g_hair_col_count = 0;
    memset(&g_hair_col_stats, 0, sizeof g_hair_col_stats);
    bool on = simulate && simcol_enabled(s) && hp_gpu_available();
    for (int i = 0; on && i < s->object_count; i++) {
        const Hair* h = object_hair_c(s, &s->objects[i]);
        if (!h || !h->dyn.on || !h->guides.count) continue;
        const HairSolver* solver = hair_solver_find(h->dyn.solver);
        if (!solver) solver = hair_solver_at(0);
        on = solver && solver->frame; // the whole-frame solver is the GPU's
    }
    if (!on) {
        hp_gpu_set_colliders(VK_NULL_HANDLE);
        if (g_hair_col) simcol_client_free(g_hair_col);
        g_hair_col = NULL;
        return;
    }
    SimColObject objs[SDF_MAX_COLLIDERS];
    int n = 0;
    for (int i = 0; i < s->object_count && n < SDF_MAX_COLLIDERS; i++) {
        const Object* o = &s->objects[i];
        if (!o->collision.use || !o->visible || !simcol_object_ok(s, i)) continue;
        objs[n++] = (SimColObject){ i, o->collision.friction, 0.0f };
    }
    if (!g_hair_col) g_hair_col = simcol_client_create();
    if (!g_hair_col) return;
    float fps = s->fps > 0 ? s->fps : 24.0f;
    SdfSet* set = simcol_client_update(g_hair_col, s, objs, n, 0.02f, 1.0f / fps, g_hair_col_frame != s->frame_current - 1, NULL);
    g_hair_col_frame = s->frame_current;
    hp_gpu_set_colliders(set && sdf_set_count(set) > 0 ? sdf_set_buffer(set) : VK_NULL_HANDLE);
    g_hair_col_stats = simcol_client_stats(g_hair_col);
    g_hair_col_count = set ? sdf_set_count(set) : 0;
}

int hair_sdf_stats(double* wall_ms, double* gpu_ms) {
    if (wall_ms) *wall_ms = g_hair_col_stats.wall_ms;
    if (gpu_ms) *gpu_ms = g_hair_col_stats.gpu_ms;
    return g_hair_col_count;
}

void scene_evaluate_hair(Scene* s) {
    // The physics world only when a hair simulates; kept between evaluations (phys_world_build skips an equal world)
    static HairPhys phys;
    bool simulate = false;
    for (int i = 0; i < s->object_count && !simulate; i++) {
        const Hair* h = object_hair_c(s, &s->objects[i]);
        simulate = h && h->dyn.on && h->guides.count;
    }
    if (simulate) {
        phys_weights_defaults(&phys.weights);
        phys.step = s->frame_current;
        hair_gpu_colliders(s, true);
        phys_world_set_collider_skip(g_hair_col ? hair_col_skip : NULL, NULL);
        if (!phys_world_build(&phys.world, s, (float)s->frame_current, PHYS_WORLD_ALL)) phys.world.fields = phys.world.tris = 0;
        phys_world_set_collider_skip(NULL, NULL);
    } else hair_gpu_colliders(s, false);
    double t0 = tl_time_seconds();
    memset(&g_prof, 0, sizeof g_prof);
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        Hair* h = object_hair(s, o);
        if (!h) continue;
        const Mesh* rest = hair_rest_mesh(s, h, NULL, NULL);
        if (!rest) continue;
        double r0 = tl_time_seconds();
        bool ok = hair_runtime(h, rest) != NULL;
        g_prof.runtime_ms += (tl_time_seconds() - r0) * 1e3;
        if (!ok) continue;
        evaluate_dynamics(s, i, h, rest, simulate ? &phys : NULL);
    }
    g_prof.total_ms = (tl_time_seconds() - t0) * 1e3;
}

int scene_hair_catch_up(Scene* s, int frame) {
    static bool busy; // the evaluations below must not catch up again
    if (busy) return 0;
    int from = frame;
    for (int i = 0; i < s->object_count; i++) {
        Hair* h = object_hair(s, &s->objects[i]);
        if (!h || !h->dyn.on || h->guides.count == 0) continue;
        HairSim** sim = hair_runtime_sim(h->rt);
        int r = hair_sim_resume(sim ? *sim : NULL, frame, s->frame_start);
        if (r < from) from = r;
    }
    if (from < s->frame_start) from = s->frame_start;
    int count = 0;
    busy = true;
    for (int k = from; k < frame; k++, count++) {
        s->frame_current = k;
        anim_evaluate_scene(s, (float)k);
        scene_update_world(s);
        scene_evaluate(s, -1);
    }
    busy = false;
    s->frame_current = frame;
    return count;
}

// --- Bake and the simulations' registry (sim.h) --------------------------------------------------------------------------

static void eval_at(Scene* s, int f) {
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

static bool make_dirs(const char* dir) { // every level of the path
    char p[600];
    snprintf(p, sizeof p, "%s", dir);
    for (char* c = p + 1; *c; c++)
        if (*c == '/' || *c == '\\') {
            char k = *c;
            *c = 0;
            io_make_dir(p);
            *c = k;
        }
    return io_make_dir(p);
}

bool scene_hair_bake(Scene* s, int obj, int task, char* err, int cap) {
    Hair* h = obj >= 0 && obj < s->object_count ? object_hair(s, &s->objects[obj]) : NULL;
    if (err && cap > 0) err[0] = 0;
    if (!h || !h->dyn.on || !h->guides.count) {
        if (err) snprintf(err, (size_t)cap, "%s", TR("O hair não tem dinâmica"));
        return false;
    }
    char dir[300] = "";
    if (h->dyn.bake_disk) {
        hair_bake_dir(s, obj, dir, sizeof dir);
        if (!make_dirs(dir)) {
            if (err) snprintf(err, (size_t)cap, TR("Não foi possível criar a pasta %s"), dir);
            return false;
        }
        hair_sim_disk_delete(dir);
    }
    int keep = s->frame_current;
    h->dyn.baked = false;
    HairSim** sim = h->rt ? hair_runtime_sim(h->rt) : NULL;
    if (sim && *sim) { // from the first frame, with every frame kept
        hair_sim_free(*sim);
        *sim = NULL;
    }
    bool ok = true;
    g_bake_hair = h;
    int a = s->frame_start, b = s->frame_end > a ? s->frame_end : a;
    for (int f = a; f <= b; f++) {
        if (task && task_cancel_requested(task)) {
            ok = false;
            if (err) snprintf(err, (size_t)cap, "%s", TR("Cancelado"));
            break;
        }
        eval_at(s, f);
        h = object_hair(s, &s->objects[obj]); // (the evaluation does not move hairs, but stay safe)
        task_step((float)(f - a + 1) / (float)(b - a + 1)); // the busy pump redraws (no-op without one)
        if (task) task_set_progress(task, (float)(f - a + 1) / (float)(b - a + 1));
    }
    g_bake_hair = NULL;
    if (h) h->dyn.baked = ok;
    eval_at(s, keep);
    return ok;
}

void scene_hair_free_bake(Scene* s, int obj) {
    Hair* h = obj >= 0 && obj < s->object_count ? object_hair(s, &s->objects[obj]) : NULL;
    if (!h) return;
    h->dyn.baked = false;
    HairSim** sim = h->rt ? hair_runtime_sim(h->rt) : NULL;
    if (sim && *sim) hair_sim_cache_clear(*sim);
    if (h->dyn.bake_disk) {
        char dir[300];
        hair_bake_dir(s, obj, dir, sizeof dir);
        hair_sim_disk_delete(dir);
    }
}

// The hairs with dynamics are the instances of the HAIR simulation type.
static int hair_instance_object(const Scene* s, int i) {
    for (int o = 0, k = 0; o < s->object_count; o++) {
        const Hair* h = object_hair_c(s, &s->objects[o]);
        if (h && h->dyn.on && h->guides.count && k++ == i) return o;
    }
    return -1;
}

static int st_count(const Scene* s) {
    int n = 0;
    for (int o = 0; o < s->object_count; o++) {
        const Hair* h = object_hair_c(s, &s->objects[o]);
        n += h && h->dyn.on && h->guides.count;
    }
    return n;
}

static void st_instance(const Scene* s, int i, char* name, int cap, int* object) {
    int o = hair_instance_object(s, i);
    if (object) *object = o;
    snprintf(name, (size_t)cap, "%s", o >= 0 ? s->objects[o].name : "");
}

static HairSim* st_sim(const Scene* s, int o) {
    const Hair* h = o >= 0 ? object_hair_c(s, &s->objects[o]) : NULL;
    HairSim** sim = h && h->rt ? hair_runtime_sim(h->rt) : NULL;
    return sim ? *sim : NULL;
}

static void st_reset(Scene* s, int i) {
    for (int k = 0, n = st_count(s); k < n; k++) {
        if (i >= 0 && k != i) continue;
        int o = hair_instance_object(s, k);
        const Hair* h = object_hair_c(s, &s->objects[o]);
        if (h && !h->dyn.baked) hair_sim_cache_clear(st_sim(s, o));
    }
}

static bool st_bake(Scene* s, int i, int task, char* err, int cap) {
    return scene_hair_bake(s, hair_instance_object(s, i), task, err, cap);
}

static void st_free_bake(Scene* s, int i) { scene_hair_free_bake(s, hair_instance_object(s, i)); }

static int st_frame_states(const Scene* s, int i, int start, int count, uint8_t* out) {
    int o = hair_instance_object(s, i);
    HairSim* sim = st_sim(s, o);
    const Hair* h = o >= 0 ? object_hair_c(s, &s->objects[o]) : NULL;
    for (int k = 0; k < count; k++)
        out[k] = sim && hair_sim_has_frame(sim, start + k) ? (h && h->dyn.baked ? SIM_FRAME_BAKED : SIM_FRAME_CACHED)
                                                          : SIM_FRAME_NONE;
    return count;
}

static void st_stats(const Scene* s, int i, SimStats* out) {
    memset(out, 0, sizeof *out);
    int o = hair_instance_object(s, i);
    const Hair* h = o >= 0 ? object_hair_c(s, &s->objects[o]) : NULL;
    HairSim* sim = st_sim(s, o);
    if (!h) return;
    out->elements = (int)h->guides.pt_count;
    out->frames_cached = hair_sim_cached_frames(sim);
    out->memory = hair_sim_cache_bytes(sim);
    const char* dev = hair_sim_device(sim, &out->ms_step);
    out->gpu = dev && strcmp(dev, "GPU") == 0;
    out->baked = h->dyn.baked;
    snprintf(out->info, sizeof out->info, TR("%u guias, %u pontos"), h->guides.count, h->guides.pt_count);
}

void hair_sim_register(void) {
    SimType t;
    memset(&t, 0, sizeof t);
    t.id = "HAIR";
    t.name = N_("Dinâmica do hair");
    t.icon = 0;
    t.stage = SIM_STAGE_GEOMETRY; // evaluated by scene_evaluate_hair (after the geometry stage), not through evaluate
    t.order = 90;
    t.count = st_count;
    t.instance = st_instance;
    t.reset = st_reset;
    t.bake = st_bake;
    t.free_bake = st_free_bake;
    t.frame_states = st_frame_states;
    t.stats = st_stats;
    sim_type_register(&t);
}

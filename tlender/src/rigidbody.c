// Rigid bodies in the scene (rigidbody.h): the solver world (rb_engine.h) built from the objects, the real time cache
// (every frame while it fits the budget), catch up on jumps, bake in memory or to disk, the events of the frame and
// the SimType "RIGID".
//
// The simulation writes each body's world matrix through Object.parent_mat (parent_mat = world * local^-1), so the
// object's loc/rot/scale keep the start state (Blender keeps the original transform and overrides the evaluated
// one). At the start frame and when the world is off the override goes away.
#include <float.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "collection.h"
#include "i18n.h"
#include "io_common.h"
#include "platform.h"
#include "rb_engine.h"
#include "rigidbody.h"
#include "scene.h"
#include "sim.h"
#include "tasks.h"

#define FRAME_FLOATS 15 // p 3, q 4, v 3, w 3, sleep timer, flags (asleep 1, enabled 2)

typedef struct RbObj {
    int object;
    int body;
    int kind;            // RbBodyKind
    int parent_obj;      // compound children: the compound's object (not a body); else -1
    vec3 scale;          // world scale at the start (the shape is built with it)
    mat4 base;           // parent_mat as the rig left it
    mat4 written;        // what the simulation wrote into parent_mat
    bool overridden;
    bool deform;         // passive mesh following its deformed mesh
    uint32_t deform_serial;
    uint64_t hash;       // settings + start matrix + shape inputs (a change resets the cache)
    RbShape* shape;      // owned here
    bool removed;        // left the world while simulating (disabled body; sync_incremental)
} RbObj;

typedef struct Frame {
    float* st;           // FRAME_FLOATS per body
    int nb;
    uint64_t kin;        // kinematic inputs at this frame
    uint8_t state;       // SimFrameState
    RigidContact* ev;
    int nev;
    RigidBreak* br;
    int nbr;
    uint64_t forces;     // the forces of other simulations the step to this frame used (0: none)
} Frame;

typedef struct Pending {
    int object;
    vec3 v, w;
} Pending;

typedef struct RigidRt {
    RbWorld* w;
    RbSettings set;
    RbObj* objs;
    int nobj, cobj;
    int* obj_body;       // object index -> objs index (-1), sized ncap
    int ncap;
    int* joint_con;      // joint -> constraint index
    int njoint;
    Frame* frames;       // index frame - start
    int nframes;
    int start, end;
    int live;            // frame the world is at (INT_MIN: not built)
    int shown;           // frame shown (INT_MIN: the start state)
    uint64_t world_key;  // world settings + constraints
    bool baked;
    bool any_kinematic;
    size_t cache_bytes;
    double ms_step;
    RigidContact* ev;    // events of the shown frame
    int nev, cev;
    RigidBreak* br;
    int nbr, cbr;
    Pending* pend;
    int npend, cpend;
    bool busy;           // catching up (no recursion)
    // rigid_body_add_force: per object, the force and its torque about the origin added while showing force_frame
    vec3 *fpend, *tpend;
    int cfpend;
    int force_frame;
} RigidRt;

static bool grow(void** p, int* cap, int need, size_t elem) {
    if (need <= *cap) return true;
    int nc = *cap ? *cap : 16;
    while (nc < need) nc *= 2;
    void* n = realloc(*p, elem * (size_t)nc);
    if (!n) return false;
    *p = n;
    *cap = nc;
    return true;
}
#define GROW(arr, cap, need) grow((void**)&(arr), &(cap), (need), sizeof *(arr))

static uint64_t hmix(uint64_t h, const void* data, size_t n) {
    const uint8_t* p = data;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t x;
        memcpy(&x, p + i, 8);
        h = (h ^ x) * 0x100000001b3ull;
        h ^= h >> 29;
    }
    for (; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

static void frame_free(Frame* f) {
    free(f->st);
    free(f->ev);
    free(f->br);
    memset(f, 0, sizeof *f);
}

static void rt_clear_cache(RigidRt* rt) {
    for (int i = 0; i < rt->nframes; i++) frame_free(&rt->frames[i]);
    rt->cache_bytes = 0;
}

static void rt_free_world(RigidRt* rt) {
    rb_world_free(rt->w);
    rt->w = NULL;
    for (int i = 0; i < rt->nobj; i++) rb_shape_free(rt->objs[i].shape);
    rt->nobj = 0;
    free(rt->joint_con);
    rt->joint_con = NULL;
    rt->njoint = 0;
    rt->live = INT_MIN;
}

void rigid_runtime_free(RigidWorld* w) {
    RigidRt* rt = w->rt;
    if (!rt) return;
    rt_free_world(rt);
    rt_clear_cache(rt);
    free(rt->frames);
    free(rt->objs);
    free(rt->obj_body);
    free(rt->ev);
    free(rt->br);
    free(rt->pend);
    free(rt->fpend);
    free(rt->tpend);
    free(rt);
    w->rt = NULL;
}

static RigidRt* rt_get(Scene* s) {
    if (!s->rigid.rt) {
        RigidRt* rt = calloc(1, sizeof *rt);
        if (!rt) return NULL;
        rt->live = rt->shown = rt->force_frame = INT_MIN;
        s->rigid.rt = rt;
    }
    return s->rigid.rt;
}

// --- Which objects, their transforms ----------------------------------------------------------------------------------
static bool object_in_world(const Scene* s, int i) {
    const Object* o = &s->objects[i];
    if (o->rigid.type == RB_NONE || !object_has_mesh(o)) return false;
    if (s->rigid.collection >= 0 && !scene_coll_has(s, s->rigid.collection, i)) return false; // Blender's RigidBodyWorld collection
    return true;
}

// A compound child: a rigid body object under a parent whose shape is Compound (its shape joins the parent's).
static int compound_parent(const Scene* s, int i) {
    const Object* o = &s->objects[i];
    if (o->parent < 0 || o->parent >= s->object_count) return -1;
    const Object* p = &s->objects[o->parent];
    if (p->rigid.type != RB_NONE && p->rigid.shape == RB_SHAPE_COMPOUND && object_in_world(s, o->parent)) return o->parent;
    return -1;
}

static int body_kind_of(const RigidBodySettings* rb) {
    if (rb->type == RB_PASSIVE) return rb->kinematic ? RBB_KINEMATIC : RBB_STATIC;
    if (rb->kinematic || !rb->enabled) return RBB_KINEMATIC;
    return RBB_DYNAMIC;
}

// The parent_mat without the simulation's override.
static mat4 base_parent(const RigidRt* rt, const Object* o, int i) {
    if (rt && i < rt->ncap && rt->obj_body[i] >= 0) {
        const RbObj* ro = &rt->objs[rt->obj_body[i]];
        if (ro->overridden && memcmp(&o->parent_mat, &ro->written, sizeof(mat4)) == 0) return ro->base;
    }
    return o->parent_mat;
}

static mat4 rest_world(const RigidRt* rt, const Object* o, int i) { return mat4_mul(base_parent(rt, o, i), object_local_matrix(o)); }

mat4 rigid_object_rest_matrix(const Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return mat4_identity();
    return rest_world(s->rigid.rt, &s->objects[object], object);
}

static rbx rbx_from_mat(mat4 m, vec3* scale) {
    vec3 loc, sc;
    mat4 rot;
    mat4_decompose(m, &loc, &rot, &sc);
    rbm3 r;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) r.m[i][j] = rot.m[j * 4 + i];
    rbx x = { rbq_from_m3(&r), loc };
    if (scale) *scale = sc;
    return x;
}

static mat4 mat_from_rbx(rbx x, vec3 scale) {
    rbm3 r = rbm3_from_q(x.q);
    mat4 m = mat4_identity();
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) m.m[j * 4 + i] = r.m[i][j] * v3_get(scale, j);
    m.m[12] = x.p.x, m.m[13] = x.p.y, m.m[14] = x.p.z;
    return m;
}

// --- Shapes ------------------------------------------------------------------------------------------------------------
static const Mesh* shape_mesh(const Scene* s, const Object* o) {
    if (o->rigid.mesh_source == RB_SOURCE_BASE && o->type == OBJ_MESH && o->mesh >= 0) return &s->meshes[o->mesh];
    return object_eval_mesh(s, o);
}

static RbShape* shape_from_mesh_tris(const Mesh* m, vec3 sc, float margin) {
    int nt = 0;
    for (uint32_t f = 0; f < m->face_count; f++)
        if (m->face_size[f] >= 3) nt += (int)m->face_size[f] - 2;
    vec3* v = malloc(sizeof(vec3) * (m->vert_count ? m->vert_count : 1));
    uint32_t* t = malloc(sizeof(uint32_t) * 3 * (size_t)(nt ? nt : 1));
    uint32_t* tmp = NULL;
    uint32_t tmp_cap = 0;
    RbShape* r = NULL;
    if (v && t) {
        for (uint32_t i = 0; i < m->vert_count; i++) v[i] = v3_mul(m->co[i], sc);
        int k = 0;
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t n = m->face_size[f];
            if (n < 3) continue;
            if (3 * (n - 2) > tmp_cap) {
                tmp_cap = 3 * (n - 2);
                uint32_t* nt2 = realloc(tmp, sizeof(uint32_t) * tmp_cap);
                if (!nt2) break;
                tmp = nt2;
            }
            mesh_face_triangles(m, f, m->face_start[f], tmp);
            for (uint32_t q = 0; q < 3 * (n - 2); q++) t[3 * k + q] = m->loops[tmp[q]];
            k += (int)n - 2;
        }
        r = rb_shape_mesh(v, (int)m->vert_count, t, k, margin);
    }
    free(v);
    free(t);
    free(tmp);
    return r;
}

// The mesh (scaled by sc) as convex pieces for a Compound without rigid children (Tlender). A ring (a chain link, a
// tyre: an empty middle around its thinnest axis) becomes capsules along its tube's centre line: links hold each
// other by colliding, and capsule pairs are cheap. Anything else: convex hulls of angular sectors.
static RbShape* sector_compound(const Mesh* m, vec3 sc) {
    if (!m || m->vert_count < 8) return NULL;
    enum { SECTORS = 16 };
    vec3 lo = v3_mul(m->bmin, sc), hi = v3_mul(m->bmax, sc);
    vec3 a = rb_vmin(lo, hi), b = rb_vmax(lo, hi), e = v3_sub(b, a), c = v3_scale(v3_add(a, b), 0.5f);
    int k = e.x <= e.y && e.x <= e.z ? 0 : (e.y <= e.z ? 1 : 2), u = (k + 1) % 3, v = (k + 2) % 3;
    vec3* pts = malloc(sizeof(vec3) * m->vert_count * 2);
    int* sec = malloc(sizeof(int) * m->vert_count * 2);
    if (!pts || !sec) {
        free(pts);
        free(sec);
        return NULL;
    }
    int n = 0;
    float width = 2.0f * TL_PI / (float)SECTORS, hole = FLT_MAX;
    for (uint32_t i = 0; i < m->vert_count; i++) {
        vec3 p = v3_mul(m->co[i], sc);
        float du = v3_get(p, u) - v3_get(c, u), dv = v3_get(p, v) - v3_get(c, v);
        hole = rb_minf(hole, sqrtf(du * du + dv * dv));
        float t = atan2f(dv, du) + TL_PI;
        int s0 = (int)(t / width) % SECTORS;
        float f = t / width - floorf(t / width);
        pts[n] = p, sec[n++] = s0;
        // Points near a border belong to both sectors: the pieces overlap, no gaps between them
        if (f < 0.2f) pts[n] = p, sec[n++] = (s0 + SECTORS - 1) % SECTORS;
        else if (f > 0.8f) pts[n] = p, sec[n++] = (s0 + 1) % SECTORS;
    }
    float tube = 0.5f * v3_get(e, k);
    bool ring = hole > 2.0f * tube && hole > 0.05f * rb_maxf(v3_get(e, u), v3_get(e, v));
    RbChild ch[SECTORS];
    int nc = 0;
    if (ring) {
        // The centre line: the mean of each direction's vertices (the tube's inner and outer sides average out)
        vec3 cl[SECTORS];
        bool have[SECTORS];
        for (int s = 0; s < SECTORS; s++) {
            vec3 sum = v3(0, 0, 0);
            int q = 0;
            for (int i = 0; i < n; i++)
                if (sec[i] == s) sum = v3_add(sum, pts[i]), q++;
            have[s] = q > 0;
            cl[s] = q ? v3_scale(sum, 1.0f / (float)q) : c;
            v3_set(&cl[s], k, v3_get(c, k));
        }
        int order[SECTORS], no = 0; // the directions that have vertices, in order (a long straight side has none between)
        for (int s = 0; s < SECTORS; s++)
            if (have[s]) order[no++] = s;
        for (int q = 0; q < no; q++) {
            vec3 p0 = cl[order[q]], p1 = cl[order[(q + 1) % no]], d = v3_sub(p1, p0);
            float len = v3_len(d);
            if (len < 1e-6f) continue;
            RbShape* cap = rb_shape_capsule(tube, 0.5f * len);
            if (!cap) continue;
            float qz[4];
            quat_between(v3(0, 0, 1), v3_scale(d, 1.0f / len), qz);
            ch[nc].shape = cap;
            ch[nc].xf.q = (rbq){ qz[1], qz[2], qz[3], qz[0] };
            ch[nc].xf.p = v3_scale(v3_add(p0, p1), 0.5f);
            nc++;
        }
    } else {
        vec3* buf = malloc(sizeof(vec3) * (size_t)n);
        for (int s = 0; s < SECTORS && buf; s++) {
            int q = 0;
            for (int i = 0; i < n; i++)
                if (sec[i] == s) buf[q++] = pts[i];
            if (q < 4) continue;
            RbShape* h = rb_shape_hull(buf, q, 0.0f);
            if (!h) continue;
            ch[nc].shape = h;
            ch[nc].xf = rbx_identity();
            nc++;
        }
        free(buf);
    }
    free(pts);
    free(sec);
    if (getenv("TLENDER_RB_DEBUG")) printf("sector_compound: %d pieces (%s, axis %d, hole %.4f, tube %.4f)\n", nc, ring ? "anel" : "setores", k, hole, tube);
    if (nc < 2) {
        for (int i = 0; i < nc; i++) rb_shape_free(ch[i].shape);
        return NULL;
    }
    return rb_shape_compound(ch, nc);
}

static float mesh_volume_scaled(const Mesh* m, vec3 sc) {
    double vol = 0.0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s0 = m->face_start[f], n = m->face_size[f];
        vec3 p0 = v3_mul(m->co[m->loops[s0]], sc);
        for (uint32_t i = 1; i + 1 < n; i++) {
            vec3 p1 = v3_mul(m->co[m->loops[s0 + i]], sc), p2 = v3_mul(m->co[m->loops[s0 + i + 1]], sc);
            vol += (double)v3_dot(p0, v3_cross(p1, p2)) / 6.0;
        }
    }
    return (float)fabs(vol);
}

// The collision shape of an object, in its space scaled by sc (Blender's rigidbody_validate_sim_shape: the bounds
// centred at the origin for the primitive shapes; capsules, cylinders and cones stand on Z).
static RbShape* make_shape(const Scene* s, int i, vec3 sc, int depth) {
    const Object* o = &s->objects[i];
    const RigidBodySettings* rb = &o->rigid;
    const Mesh* m = shape_mesh(s, o);
    vec3 lo = v3(-1, -1, -1), hi = v3(1, 1, 1);
    if (m && m->vert_count) {
        lo = m->bmin;
        hi = m->bmax;
    }
    vec3 dims = v3_mul(v3_sub(hi, lo), v3(fabsf(sc.x), fabsf(sc.y), fabsf(sc.z)));
    vec3 half = v3_scale(dims, 0.5f);
    float rxy = rb_maxf(half.x, half.y);
    switch (rb->shape) {
    case RB_SHAPE_BOX: return rb_shape_box(v3(rb_maxf(half.x, 1e-4f), rb_maxf(half.y, 1e-4f), rb_maxf(half.z, 1e-4f)));
    case RB_SHAPE_SPHERE: return rb_shape_sphere(rb_maxf(rb_maxf(rxy, half.z), 1e-4f));
    case RB_SHAPE_CAPSULE: return rb_shape_capsule(rb_maxf(rxy, 1e-4f), rb_maxf(half.z - rxy, 0.0f));
    case RB_SHAPE_CYLINDER: return rb_shape_cylinder(rb_maxf(rxy, 1e-4f), rb_maxf(half.z, 1e-4f), 24);
    case RB_SHAPE_CONE: return rb_shape_cone(rb_maxf(rxy, 1e-4f), rb_maxf(half.z, 1e-4f), 24, rb->margin);
    case RB_SHAPE_TRIMESH:
        if (m && m->face_count && body_kind_of(rb) != RBB_DYNAMIC) return shape_from_mesh_tris(m, sc, rb->margin);
        // Dynamic meshes collide as their hull (Bullet's GImpact meshes are rarely what a scene needs)
        // fallthrough
    case RB_SHAPE_CONVEXH:
    default: {
        if (rb->shape == RB_SHAPE_COMPOUND && depth == 0) {
            // The direct children with rigid bodies, in the parent's space
            RbChild ch[256];
            int n = 0;
            mat4 pw = mat4_mul(base_parent(s->rigid.rt, o, i), object_local_matrix(o));
            rbx px = rbx_from_mat(pw, NULL);
            for (int c = 0; c < s->object_count && n < 256; c++) {
                const Object* co = &s->objects[c];
                if (co->parent != i || co->rigid.type == RB_NONE || !object_has_mesh(co)) continue;
                vec3 csc;
                rbx cx = rbx_from_mat(mat4_mul(base_parent(s->rigid.rt, co, c), object_local_matrix(co)), &csc);
                RbShape* cs = make_shape(s, c, csc, depth + 1);
                if (!cs) continue;
                ch[n].shape = cs;
                ch[n].xf = rbx_rel(px, cx);
                n++;
            }
            if (n) return rb_shape_compound(ch, n);
            // No rigid children (Tlender): the mesh in convex sectors around its thinnest axis, so a ring (a chain
            // link, a tyre) keeps its hole
            RbShape* sec = sector_compound(m, sc);
            if (sec) return sec;
        }
        if (!m || !m->vert_count) return rb_shape_box(v3(rb_maxf(half.x, 1e-4f), rb_maxf(half.y, 1e-4f), rb_maxf(half.z, 1e-4f)));
        vec3* pts = malloc(sizeof(vec3) * m->vert_count);
        RbShape* h = NULL;
        if (pts) {
            for (uint32_t k = 0; k < m->vert_count; k++) pts[k] = v3_mul(m->co[k], sc);
            h = rb_shape_hull(pts, (int)m->vert_count, 0.0f);
            free(pts);
        }
        if (!h) h = rb_shape_box(v3(rb_maxf(half.x, 1e-3f), rb_maxf(half.y, 1e-3f), rb_maxf(half.z, 1e-3f))); // flat
        // Bullet's hull inertia: the box of the bounds with the margin (Blender embeds 0.04)
        vec3 b = v3_add(v3_scale(v3_sub(h->hi, h->lo), 0.5f), v3(0.04f, 0.04f, 0.04f));
        if (!h->is_box) h->inertia = v3((b.y * b.y + b.z * b.z) / 3.0f, (b.x * b.x + b.z * b.z) / 3.0f, (b.x * b.x + b.y * b.y) / 3.0f);
        return h;
    }
    }
}


// Blender's inertia: Bullet computes it from the shape before the object's local scaling (measured: a 1 x 0.1 x 0.1
// bar scaled from a cube swings like the cube; with the scale applied to the mesh, like the bar). Per kg.
static vec3 blender_inertia(const Scene* s, int i, const RbShape* shape) {
    const Object* o = &s->objects[i];
    const Mesh* m = shape_mesh(s, o);
    if (!m || !m->vert_count || shape->kind == RBK_COMPOUND) return shape->inertia;
    vec3 h = v3_scale(v3_sub(m->bmax, m->bmin), 0.5f), b;
    float r = rb_maxf(h.x, h.y);
    switch (o->rigid.shape) {
    case RB_SHAPE_SPHERE: {
        float rr = rb_maxf(r, h.z);
        return v3(0.4f * rr * rr, 0.4f * rr * rr, 0.4f * rr * rr);
    }
    case RB_SHAPE_CYLINDER: {
        float t1 = h.z * h.z / 3.0f + r * r / 4.0f, t2 = r * r / 2.0f;
        return v3(t1, t1, t2);
    }
    case RB_SHAPE_CAPSULE: b = v3(r, r, h.z); break;
    case RB_SHAPE_CONE: {
        float mg = 2.0f * o->rigid.margin;
        b = v3(r + mg, r + mg, h.z + mg);
        break;
    }
    default: b = h; break;
    }
    return v3((b.y * b.y + b.z * b.z) / 3.0f, (b.x * b.x + b.z * b.z) / 3.0f, (b.x * b.x + b.y * b.y) / 3.0f);
}
// Blender's BKE_rigidbody_calc_volume (measured): the bounds' box, sphere, cylinder (also for capsules) and cone, the
// mesh's own volume for hulls and meshes.
float rigid_shape_volume(const Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return 0.0f;
    const Object* o = &s->objects[object];
    const Mesh* m = shape_mesh(s, o);
    if (!m || !m->vert_count) return 0.0f;
    vec3 sc;
    rbx_from_mat(rigid_object_rest_matrix(s, object), &sc);
    sc = v3(fabsf(sc.x), fabsf(sc.y), fabsf(sc.z));
    vec3 d = v3_mul(v3_sub(m->bmax, m->bmin), sc);
    float r = 0.5f * rb_maxf(d.x, d.y);
    switch (o->rigid.shape) {
    case RB_SHAPE_BOX: return d.x * d.y * d.z;
    case RB_SHAPE_SPHERE: {
        float rr = 0.5f * rb_maxf(rb_maxf(d.x, d.y), d.z);
        return 4.0f / 3.0f * TL_PI * rr * rr * rr;
    }
    case RB_SHAPE_CAPSULE:
    case RB_SHAPE_CYLINDER: return TL_PI * r * r * d.z;
    case RB_SHAPE_CONE: return TL_PI * r * r * d.z / 3.0f;
    default: return mesh_volume_scaled(m, sc);
    }
}

// The destruction (fisica-destruicao.md) changes pieces (rigid.cluster) and glue (constraint group) between steps:
// like animated bodies, a jump evaluates the scene at each frame so it sees them, and cached frames are checked.
static bool destruction_inputs(const Scene* s) {
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].rigid.cluster) return true;
    for (int k = 0; k < s->rigid.constraint_count; k++)
        if (s->rigid.constraints[k].group) return true;
    return false;
}

static uint64_t object_hash(const Scene* s, const RigidRt* rt, int i) {
    const Object* o = &s->objects[i];
    uint64_t h = 1469598103934665603ull;
    h = hmix(h, &i, sizeof i);
    RigidBodySettings rb = o->rigid;
    if (rb.cluster) rb.type = RB_ACTIVE; // fracture pieces enter and leave while simulating (destruction): no reset
    h = hmix(h, &rb, sizeof rb);
    h = hmix(h, &o->parent, sizeof o->parent);
    int kind = body_kind_of(&o->rigid);
    if (kind != RBB_KINEMATIC) {
        mat4 m = rest_world(rt, o, i);
        h = hmix(h, &m, sizeof m);
    } else {
        h = hmix(h, &o->scale, sizeof o->scale);
    }
    const Mesh* m = shape_mesh(s, o);
    if (m) {
        h = hmix(h, &m->vert_count, sizeof m->vert_count);
        h = hmix(h, &m->face_count, sizeof m->face_count);
        if (!(o->rigid.use_deform && kind != RBB_DYNAMIC)) h = hmix(h, &m->revision, sizeof m->revision);
    }
    return h;
}

static uint64_t world_hash(const Scene* s) {
    const RigidWorld* w = &s->rigid;
    uint64_t h = 1469598103934665603ull;
    RigidWorld c = *w;
    c.constraints = NULL;
    c.rt = NULL;
    c.revision = 0;
    c.show_shapes = c.show_contacts = false;
    c.cache_mb = 0;
    c.bake_disk = false;
    memset(c.bake_dir, 0, sizeof c.bake_dir);
    h = hmix(h, &c, sizeof c);
    for (int i = 0; i < w->constraint_count; i++) {
        RigidConstraint k = w->constraints[i];
        k.enabled = true; // toggled while simulating (destruction): synced, no reset
        if (k.group) k.breaking_threshold = 0.0f; // the destruction's glue: lowered by damage while simulating (synced)
        h = hmix(h, &k, sizeof k);
    }
    h = hmix(h, &s->gravity, sizeof s->gravity);
    h = hmix(h, &s->use_gravity, sizeof s->use_gravity);
    h = hmix(h, &s->fps, sizeof s->fps);
    return h;
}

// --- Building the world ----------------------------------------------------------------------------------------------
static void settings_from_scene(const Scene* s, RbSettings* set) {
    rb_settings_defaults(set);
    const RigidWorld* w = &s->rigid;
    int total = w->substeps > 0 ? w->substeps : 1;
    int steps = (total + 4) / 5;
    set->steps = steps;
    set->substeps = (total + steps - 1) / steps;
    float fps = s->fps > 0.0f ? s->fps : 24.0f;
    set->ref_dt = w->time_scale / (fps * (float)total); // Bullet's internal step
    set->gravity = s->use_gravity ? s->gravity : v3(0, 0, 0);
}

static void body_desc(const Scene* s, const RigidRt* rt, int i, RbShape* shape, RbBodyDesc* d, vec3* scale) {
    const Object* o = &s->objects[i];
    const RigidBodySettings* rb = &o->rigid;
    memset(d, 0, sizeof *d);
    d->kind = body_kind_of(rb);
    d->shape = shape;
    d->xf = rbx_from_mat(rest_world(rt, o, i), scale);
    d->mass = rb->mass > 0.0f ? rb->mass : 1.0f;
    d->friction = rb->friction;
    d->restitution = rb->restitution;
    d->lin_damping = rb->linear_damping;
    d->ang_damping = rb->angular_damping;
    d->collision_mask = rb->collision_collections ? rb->collision_collections : 1u;
    d->user = i;
    if (rb->use_deactivation) {
        d->can_sleep = true;
        d->sleep_lin = rb->deactivate_linear_velocity;
        d->sleep_ang = rb->deactivate_angular_velocity;
        d->sleep_time = 2.0f; // Bullet's deactivation time
        d->start_asleep = rb->start_deactivated;
    } else if (s->rigid.auto_sleep) {
        d->can_sleep = true;
        d->sleep_lin = 0.05f;
        d->sleep_ang = 0.05f;
        d->sleep_time = 0.5f;
    }
}

static bool rt_add_object(Scene* s, RigidRt* rt, int i, bool live) {
    if (!GROW(rt->objs, rt->cobj, rt->nobj + 1)) return false;
    vec3 sc;
    rbx_from_mat(rest_world(rt, &s->objects[i], i), &sc);
    RbShape* shape = make_shape(s, i, sc, 0);
    if (!shape) return false;
    if (!s->rigid.scaled_inertia) shape->inertia = blender_inertia(s, i, shape);
    RbBodyDesc d;
    body_desc(s, rt, i, shape, &d, &sc);
    for (int k = 0; k < rt->npend; k++)
        if (rt->pend[k].object == i && d.kind == RBB_DYNAMIC) {
            d.v = rt->pend[k].v;
            d.w = rt->pend[k].w;
            rt->pend[k] = rt->pend[--rt->npend];
            break;
        }
    int b = rb_body_add(rt->w, &d);
    if (b < 0) {
        rb_shape_free(shape);
        return false;
    }
    RbObj* ro = &rt->objs[rt->nobj];
    memset(ro, 0, sizeof *ro);
    ro->object = i;
    ro->body = b;
    ro->kind = d.kind;
    ro->parent_obj = -1;
    ro->scale = sc;
    ro->base = s->objects[i].parent_mat;
    ro->shape = shape;
    ro->hash = object_hash(s, rt, i);
    const Object* o = &s->objects[i];
    ro->deform = o->rigid.use_deform && d.kind != RBB_DYNAMIC && o->rigid.shape == RB_SHAPE_TRIMESH;
    if (i < rt->ncap) rt->obj_body[i] = rt->nobj;
    rt->nobj++;
    (void)live;
    return true;
}

static rbx constraint_frame_world(const Scene* s, const RigidRt* rt, const RigidConstraint* c) {
    if (c->owner >= 0 && c->owner < s->object_count) return rbx_from_mat(rest_world(rt, &s->objects[c->owner], c->owner), NULL);
    return rbx_from_mat(c->frame, NULL);
}

static void joint_desc(const Scene* s, RigidRt* rt, const RigidConstraint* c, RbJointDesc* d) {
    memset(d, 0, sizeof *d);
    d->type = c->type;
    d->a = c->object1 >= 0 && c->object1 < rt->ncap && rt->obj_body[c->object1] >= 0 ? rt->objs[rt->obj_body[c->object1]].body : -1;
    d->b = c->object2 >= 0 && c->object2 < rt->ncap && rt->obj_body[c->object2] >= 0 ? rt->objs[rt->obj_body[c->object2]].body : -1;
    rbx f = constraint_frame_world(s, rt, c);
    d->frame_a = d->a >= 0 ? rbx_rel(rb_body(rt->w, d->a)->xf, f) : f;
    d->frame_b = d->b >= 0 ? rbx_rel(rb_body(rt->w, d->b)->xf, f) : f;
    d->collide = !c->disable_collisions;
    d->chain = c->chain_link && c->type == RBC_GENERIC && c->chain_hole > 0.0f;
    d->chain_st = c->chain_st;
    d->chain_hole = c->chain_hole;
    d->chain_tip_a = c->chain_tip;
    d->chain_tip_b = -c->chain_tip;
    d->chain_wire = c->chain_link ? fmaxf(0.5f * ((c->chain_tip - c->chain_st) - c->chain_hole), 0.0f) : 0.0f;
    d->breakable = c->breakable;
    d->break_impulse = c->breaking_threshold;
    for (int a = 0; a < 6; a++) {
        d->use_limit[a] = c->use_limit[a];
        d->lo[a] = c->limit_lo[a];
        d->hi[a] = c->limit_hi[a];
        d->use_spring[a] = c->use_spring[a];
        d->stiffness[a] = c->spring_stiffness[a];
        d->damping[a] = c->spring_damping[a];
    }
    d->spring_type = c->spring_type;
    d->motor_lin = c->use_motor_lin;
    d->motor_ang = c->use_motor_ang;
    d->motor_lin_v = c->motor_lin_target_velocity;
    d->motor_ang_v = c->motor_ang_target_velocity;
    d->motor_lin_max = c->motor_lin_max_impulse;
    d->motor_ang_max = c->motor_ang_max_impulse;
}

static void rt_restore_overrides(Scene* s, RigidRt* rt);

// A new world at the start state: every body object, the constraints.
static bool rt_build(Scene* s, RigidRt* rt) {
    rt_restore_overrides(s, rt);
    rt_free_world(rt);
    rt->w = rb_world_create();
    if (!rt->w) return false;
    settings_from_scene(s, &rt->set);
    if (!GROW(rt->obj_body, rt->ncap, s->object_count + 1)) return false;
    for (int i = 0; i < rt->ncap; i++) rt->obj_body[i] = -1;
    rt->any_kinematic = rt->fpend != NULL || destruction_inputs(s); // other simulations change the steps too
    for (int i = 0; i < s->object_count; i++) {
        if (!object_in_world(s, i) || compound_parent(s, i) >= 0) continue;
        if (!rt_add_object(s, rt, i, false)) continue;
        if (rt->objs[rt->nobj - 1].kind == RBB_KINEMATIC || rt->objs[rt->nobj - 1].deform) rt->any_kinematic = true;
    }
    const RigidWorld* rw = &s->rigid;
    rt->joint_con = malloc(sizeof(int) * (size_t)(rw->constraint_count + 1));
    rt->njoint = 0;
    for (int k = 0; k < rw->constraint_count && rt->joint_con; k++) {
        const RigidConstraint* c = &rw->constraints[k];
        RbJointDesc d;
        joint_desc(s, rt, c, &d);
        if (d.a < 0 && d.b < 0) continue;
        if (d.a == d.b) continue;
        int j = rb_joint_add(rt->w, &d);
        if (j < 0) continue;
        rb_joint(rt->w, j)->enabled = c->enabled;
        rt->joint_con[rt->njoint++] = k;
    }
    rt->world_key = world_hash(s);
    rt->start = rw->frame_start;
    rt->end = rw->frame_end > rw->frame_start ? rw->frame_end : rw->frame_start;
    rt->live = rt->start;
    return true;
}

// --- Frames ------------------------------------------------------------------------------------------------------------
static bool frames_ensure(RigidRt* rt) {
    int n = rt->end - rt->start + 1;
    if (n <= rt->nframes) return true;
    Frame* f = realloc(rt->frames, sizeof(Frame) * (size_t)n);
    if (!f) return false;
    memset(f + rt->nframes, 0, sizeof(Frame) * (size_t)(n - rt->nframes));
    rt->frames = f;
    rt->nframes = n;
    return true;
}

static Frame* frame_at(RigidRt* rt, int frame) {
    if (frame < rt->start || frame > rt->end || frame - rt->start >= rt->nframes) return NULL;
    return &rt->frames[frame - rt->start];
}

static uint64_t kin_hash(const Scene* s, const RigidRt* rt) {
    uint64_t h = 1469598103934665603ull;
    for (int k = 0; k < rt->nobj; k++) {
        const RbObj* ro = &rt->objs[k];
        if (ro->kind != RBB_KINEMATIC && !ro->deform) continue;
        const Object* o = &s->objects[ro->object];
        mat4 m = rest_world(rt, o, ro->object);
        h = hmix(h, &m, sizeof m);
        if (ro->deform) {
            const Mesh* me = object_eval_mesh(s, o);
            uint32_t ser = me ? me->revision ^ (uint32_t)(uintptr_t)me : 0;
            h = hmix(h, &ser, sizeof ser);
            if (me && me->vert_count) h = hmix(h, me->co, sizeof(vec3) * (me->vert_count < 64 ? me->vert_count : 64));
        }
    }
    return h;
}

static void frame_store(Scene* s, RigidRt* rt, int frame, uint8_t state) {
    Frame* f = frame_at(rt, frame);
    if (!f) return;
    int nb = rb_body_count(rt->w);
    size_t bytes = sizeof(float) * FRAME_FLOATS * (size_t)nb;
    size_t budget = (size_t)(s->rigid.cache_mb > 0 ? s->rigid.cache_mb : 1024) << 20;
    if (state != SIM_FRAME_BAKED && !f->st && rt->cache_bytes + bytes > budget) {
        f->state = SIM_FRAME_NONE; // over the budget: simulated and shown, not kept
        return;
    }
    if (f->nb != nb || !f->st) {
        if (f->st) rt->cache_bytes -= sizeof(float) * FRAME_FLOATS * (size_t)f->nb;
        free(f->st);
        f->st = malloc(bytes ? bytes : 1);
        if (!f->st) {
            f->nb = 0;
            f->state = SIM_FRAME_NONE;
            return;
        }
        rt->cache_bytes += bytes;
        f->nb = nb;
    }
    for (int b = 0; b < nb; b++) {
        const RbBody* bd = rb_body(rt->w, b);
        float* p = &f->st[b * FRAME_FLOATS];
        p[0] = bd->xf.p.x, p[1] = bd->xf.p.y, p[2] = bd->xf.p.z;
        p[3] = bd->xf.q.x, p[4] = bd->xf.q.y, p[5] = bd->xf.q.z, p[6] = bd->xf.q.w;
        p[7] = bd->v.x, p[8] = bd->v.y, p[9] = bd->v.z;
        p[10] = bd->w.x, p[11] = bd->w.y, p[12] = bd->w.z;
        p[13] = bd->sleep_timer;
        p[14] = (float)((bd->asleep ? 1 : 0) | (bd->enabled ? 2 : 0));
    }
    f->kin = kin_hash(s, rt);
    f->state = state;
    free(f->ev);
    free(f->br);
    f->ev = NULL;
    f->br = NULL;
    f->nev = f->nbr = 0;
    if (rt->nev) {
        f->ev = malloc(sizeof(RigidContact) * (size_t)rt->nev);
        if (f->ev) memcpy(f->ev, rt->ev, sizeof(RigidContact) * (size_t)rt->nev), f->nev = rt->nev;
    }
    if (rt->nbr) {
        f->br = malloc(sizeof(RigidBreak) * (size_t)rt->nbr);
        if (f->br) memcpy(f->br, rt->br, sizeof(RigidBreak) * (size_t)rt->nbr), f->nbr = rt->nbr;
    }
}

// The bodies of the solver world back to a stored frame (no warm start: the contacts start again).
static void frame_load_world(RigidRt* rt, const Frame* f) {
    int nb = rb_body_count(rt->w);
    for (int b = 0; b < nb && b < f->nb; b++) {
        RbBody* bd = rb_body(rt->w, b);
        const float* p = &f->st[b * FRAME_FLOATS];
        bd->xf.p = v3(p[0], p[1], p[2]);
        bd->xf.q = (rbq){ p[3], p[4], p[5], p[6] };
        bd->v = v3(p[7], p[8], p[9]);
        bd->w = v3(p[10], p[11], p[12]);
        bd->sleep_timer = p[13];
        int fl = (int)p[14];
        bd->asleep = fl & 1;
        bd->enabled = (fl & 2) != 0;
        bd->kin_from = bd->kin_to = bd->xf;
    }
    rb_world_reset_contacts(rt->w);
}

// --- Writing the objects -----------------------------------------------------------------------------------------------
static void set_override(Object* o, RbObj* ro, mat4 world) {
    mat4 inv;
    if (!ro->overridden || memcmp(&o->parent_mat, &ro->written, sizeof(mat4)) != 0) ro->base = o->parent_mat;
    if (!mat4_inverse(object_local_matrix(o), &inv)) return;
    o->parent_mat = mat4_mul(world, inv);
    ro->written = o->parent_mat;
    ro->overridden = true;
}

static void rt_restore_overrides(Scene* s, RigidRt* rt) {
    for (int k = 0; k < rt->nobj; k++) {
        RbObj* ro = &rt->objs[k];
        if (!ro->overridden || ro->object < 0 || ro->object >= s->object_count) continue;
        Object* o = &s->objects[ro->object];
        if (memcmp(&o->parent_mat, &ro->written, sizeof(mat4)) == 0) o->parent_mat = ro->base;
        ro->overridden = false;
    }
}

// Children of moved bodies follow (their parent matrices from the new world matrices, parents first).
static void update_children(Scene* s, RigidRt* rt) {
    int n = s->object_count;
    bool any = false;
    for (int i = 0; i < n && !any; i++) {
        int p = s->objects[i].parent;
        if (p >= 0 && p < rt->ncap && rt->obj_body[p] >= 0 && rt->objs[rt->obj_body[p]].overridden) any = true;
    }
    if (!any) return;
    for (int depth = 1; depth < 32; depth++) {
        bool more = false;
        for (int i = 0; i < n; i++) {
            Object* o = &s->objects[i];
            if (o->parent < 0) continue;
            int d = 0, a = i, top = -1;
            while (s->objects[a].parent >= 0 && d < 64) {
                a = s->objects[a].parent;
                d++;
                if (a < rt->ncap && rt->obj_body[a] >= 0 && rt->objs[rt->obj_body[a]].overridden && top < 0) top = d;
            }
            if (top < 0 || d != depth) {
                if (top >= 0 && d > depth) more = true;
                continue;
            }
            if (i < rt->ncap && rt->obj_body[i] >= 0 && rt->objs[rt->obj_body[i]].overridden) continue;
            o->parent_mat = mat4_mul(scene_parent_world(s, o), o->parent_inv);
        }
        if (!more) break;
    }
}

// The bodies' poses from the live world or a stored frame into the objects.
static void apply_poses(Scene* s, RigidRt* rt, const Frame* f) {
    for (int k = 0; k < rt->nobj; k++) {
        RbObj* ro = &rt->objs[k];
        if (ro->kind != RBB_DYNAMIC || ro->object < 0 || ro->object >= s->object_count) continue;
        Object* o = &s->objects[ro->object];
        rbx x;
        bool enabled;
        if (f) {
            if (ro->body >= f->nb) { // added later: still at its own transform
                if (ro->overridden && memcmp(&o->parent_mat, &ro->written, sizeof(mat4)) == 0) o->parent_mat = ro->base;
                ro->overridden = false;
                continue;
            }
            const float* p = &f->st[ro->body * FRAME_FLOATS];
            x.p = v3(p[0], p[1], p[2]);
            x.q = (rbq){ p[3], p[4], p[5], p[6] };
            enabled = ((int)p[14] & 2) != 0;
        } else {
            const RbBody* b = rb_body(rt->w, ro->body);
            x = b->xf;
            enabled = b->enabled;
        }
        (void)enabled;
        set_override(o, ro, mat_from_rbx(x, ro->scale));
    }
    update_children(s, rt);
}

static void events_from_world(Scene* s, RigidRt* rt) {
    const RbEventContact* ec;
    int n = rb_world_contact_events(rt->w, &ec);
    rt->nev = 0;
    if (n && GROW(rt->ev, rt->cev, n))
        for (int i = 0; i < n; i++) {
            const RbBody* a = rb_body(rt->w, ec[i].a);
            const RbBody* b = rb_body(rt->w, ec[i].b);
            rt->ev[rt->nev++] = (RigidContact){ a->user, b->user, ec[i].point, ec[i].n, ec[i].impulse, ec[i].rel_speed };
        }
    const RbEventBreak* eb;
    n = rb_world_break_events(rt->w, &eb);
    rt->nbr = 0;
    if (n && GROW(rt->br, rt->cbr, n))
        for (int i = 0; i < n; i++) {
            const RbJoint* j = rb_joint(rt->w, eb[i].joint);
            int con = eb[i].joint < rt->njoint ? rt->joint_con[eb[i].joint] : -1;
            int a = j->d.a >= 0 ? rb_body(rt->w, j->d.a)->user : -1, b = j->d.b >= 0 ? rb_body(rt->w, j->d.b)->user : -1;
            rt->br[rt->nbr++] = (RigidBreak){ con, a, b, eb[i].point, eb[i].impulse };
        }
    (void)s;
}

static void events_from_frame(RigidRt* rt, const Frame* f) {
    rt->nev = rt->nbr = 0;
    if (!f) return;
    if (f->nev && GROW(rt->ev, rt->cev, f->nev)) memcpy(rt->ev, f->ev, sizeof(RigidContact) * (size_t)f->nev), rt->nev = f->nev;
    if (f->nbr && GROW(rt->br, rt->cbr, f->nbr)) memcpy(rt->br, f->br, sizeof(RigidBreak) * (size_t)f->nbr), rt->nbr = f->nbr;
}

// --- Stepping ----------------------------------------------------------------------------------------------------------
// Bodies that appeared (fracture pieces), removed ones, constraint switches: kept up without a reset.
static void sync_incremental(Scene* s, RigidRt* rt) {
    if (!GROW(rt->obj_body, rt->ncap, s->object_count + 1)) return;
    for (int i = 0; i < s->object_count; i++) {
        if (rt->obj_body[i] >= 0 || !object_in_world(s, i) || compound_parent(s, i) >= 0) continue;
        if (rt_add_object(s, rt, i, true) && (rt->objs[rt->nobj - 1].kind == RBB_KINEMATIC || rt->objs[rt->nobj - 1].deform))
            rt->any_kinematic = true;
    }
    for (int k = 0; k < rt->nobj; k++) {
        RbObj* ro = &rt->objs[k];
        RbBody* b = rb_body(rt->w, ro->body);
        bool in = ro->object >= 0 && ro->object < s->object_count && object_in_world(s, ro->object);
        if (!in) {
            if (b->enabled) b->v = b->w = v3(0, 0, 0); // rigid_body_set_initial_velocity gives the next one
            b->enabled = false;
            ro->removed = true;
        } else if (ro->removed && !b->enabled) { // back (a piece made active again): where it is shown now
            ro->removed = false;
            b->enabled = true;
            rb_body_set_pose(rt->w, ro->body, rbx_from_mat(rest_world(rt, &s->objects[ro->object], ro->object), NULL));
            rb_body_wake(rt->w, ro->body);
        } else {
            ro->removed = false; // a cached frame brought it back
        }
    }
    for (int j = 0; j < rt->njoint; j++) {
        int k = rt->joint_con[j];
        if (k >= s->rigid.constraint_count) continue;
        const RigidConstraint* c = &s->rigid.constraints[k];
        RbJoint* jj = rb_joint(rt->w, j);
        if (jj->enabled != c->enabled || jj->d.breakable != c->breakable || jj->d.break_impulse != c->breaking_threshold) {
            if (jj->d.a >= 0) rb_body_wake(rt->w, jj->d.a); // a sleeping pile must feel its glue weaken
            if (jj->d.b >= 0) rb_body_wake(rt->w, jj->d.b);
        }
        jj->enabled = c->enabled;
        jj->d.breakable = c->breakable; // the destruction lowers the glue's threshold between steps
        jj->d.break_impulse = c->breaking_threshold;
    }
}

// The kinematic targets and deforming meshes at the scene's current state.
static void set_targets(Scene* s, RigidRt* rt) {
    for (int k = 0; k < rt->nobj; k++) {
        RbObj* ro = &rt->objs[k];
        if (ro->object < 0 || ro->object >= s->object_count) continue;
        const Object* o = &s->objects[ro->object];
        if (ro->kind == RBB_KINEMATIC) rb_body_set_kinematic_target(rt->w, ro->body, rbx_from_mat(rest_world(rt, o, ro->object), NULL));
        if (ro->deform) {
            const Mesh* m = object_eval_mesh(s, o);
            if (m && (int)m->vert_count == ro->shape->mesh.vert_count) {
                vec3* v = malloc(sizeof(vec3) * m->vert_count);
                if (v) {
                    for (uint32_t i = 0; i < m->vert_count; i++) v[i] = v3_mul(m->co[i], ro->scale);
                    rb_shape_mesh_update(ro->shape, v);
                    free(v);
                }
            }
        }
    }
}

// The forces other simulations added at frame - 1 (rigid_body_add_force), as part of the inputs of the step to frame.
static uint64_t force_hash(const Scene* s, const RigidRt* rt, int frame) {
    if (rt->force_frame != frame - 1 || !rt->fpend) return 0;
    int n = s->object_count < rt->cfpend ? s->object_count : rt->cfpend;
    uint64_t h = hmix(1469598103934665603ull, rt->fpend, sizeof(vec3) * (size_t)n);
    return hmix(h, rt->tpend, sizeof(vec3) * (size_t)n);
}

// Into the bodies for the step to frame (constant over its substeps; the solver clears them after), then forgotten.
static void apply_forces(Scene* s, RigidRt* rt, int frame) {
    if (rt->force_frame == frame - 1 && rt->fpend)
        for (int i = 0; i < s->object_count && i < rt->cfpend && i < rt->ncap; i++) {
            if (rb_len2(rt->fpend[i]) == 0.0f && rb_len2(rt->tpend[i]) == 0.0f) continue;
            if (rt->obj_body[i] < 0) continue;
            RbBody* b = rb_body(rt->w, rt->objs[rt->obj_body[i]].body);
            if (b->kind != RBB_DYNAMIC) continue;
            b->force = v3_add(b->force, rt->fpend[i]);
            b->torque = v3_add(b->torque, rt->tpend[i]);
            rb_body_wake(rt->w, rt->objs[rt->obj_body[i]].body);
        }
    rt->force_frame = INT_MIN;
}

static void step_one(Scene* s, RigidRt* rt, int frame) {
    sync_incremental(s, rt);
    set_targets(s, rt);
    settings_from_scene(s, &rt->set);
    uint64_t fh = force_hash(s, rt, frame);
    apply_forces(s, rt, frame);
    float fps = s->fps > 0.0f ? s->fps : 24.0f;
    double t0 = tl_time_seconds();
    rb_world_step(rt->w, &rt->set, s->rigid.time_scale / fps);
    rt->ms_step = (tl_time_seconds() - t0) * 1000.0;
    rt->live = frame;
    events_from_world(s, rt);
    frame_store(s, rt, frame, SIM_FRAME_CACHED);
    Frame* f = frame_at(rt, frame);
    if (f) f->forces = fh;
}

// The cache is still valid for the scene? Resets (keeping nothing) when a body's settings or start state, the world
// settings or the constraints changed. Returns false when there is nothing to simulate.
static bool rt_validate(Scene* s, RigidRt* rt) {
    if (!s->rigid.enabled || rigid_body_count(s) == 0) {
        if (rt->w) {
            rt_restore_overrides(s, rt);
            rt_free_world(rt);
            rt_clear_cache(rt);
        }
        return false;
    }
    if (rt->baked) return true;
    bool reset = !rt->w || world_hash(s) != rt->world_key || rt->start != s->rigid.frame_start ||
                 rt->end != (s->rigid.frame_end > s->rigid.frame_start ? s->rigid.frame_end : s->rigid.frame_start);
    if (!reset && GROW(rt->obj_body, rt->ncap, s->object_count + 1))
        for (int k = 0; k < rt->nobj && !reset; k++) {
            const RbObj* ro = &rt->objs[k];
            if (ro->object < 0 || ro->object >= s->object_count) continue;
            if (!object_in_world(s, ro->object)) continue; // removed: disabled (sync_incremental)
            reset = object_hash(s, rt, ro->object) != ro->hash;
        }
    if (reset) {
        rt_restore_overrides(s, rt);
        rt_clear_cache(rt);
        rt_free_world(rt);
        rt->start = s->rigid.frame_start;
        rt->end = s->rigid.frame_end > rt->start ? s->rigid.frame_end : rt->start;
    }
    return true;
}

static void rt_show_start(Scene* s, RigidRt* rt) {
    rt_restore_overrides(s, rt);
    update_children(s, rt);
    rt->shown = INT_MIN;
    rt->nev = rt->nbr = 0;
}

// Brings the live world to `frame` by stepping (no scene evaluation in between). Stops after max_ms (0: none).
static void advance_to(Scene* s, RigidRt* rt, int frame, double max_ms) {
    double t0 = tl_time_seconds();
    while (rt->live < frame) {
        step_one(s, rt, rt->live + 1);
        if (max_ms > 0.0 && (tl_time_seconds() - t0) * 1000.0 > max_ms) break;
    }
}

// The world restarted from the stored frame before `frame` (or the start), the later frames forgotten.
static void rewind_to(Scene* s, RigidRt* rt, int frame) {
    int k = frame - 1;
    while (k > rt->start) {
        Frame* f = frame_at(rt, k);
        if (f && f->st && f->state != SIM_FRAME_NONE && f->state != SIM_FRAME_OUTDATED) break;
        k--;
    }
    for (int g = k + 1; g <= rt->end; g++) {
        Frame* f = frame_at(rt, g);
        if (f && f->st) rt->cache_bytes -= sizeof(float) * FRAME_FLOATS * (size_t)f->nb;
        if (f) frame_free(f);
    }
    if (k <= rt->start) {
        rt_build(s, rt);
        frames_ensure(rt);
        frame_store(s, rt, rt->start, SIM_FRAME_CACHED);
        return;
    }
    frame_load_world(rt, frame_at(rt, k));
    rt->live = k;
}

static void rigid_evaluate(Scene* s) {
    RigidRt* rt = rt_get(s);
    if (!rt || !rt_validate(s, rt)) return;
    int frame = s->frame_current;
    if (!rt->baked && !rt->w) {
        // A new world needs the start state: built at the start frame (or now, when nothing is animated)
        bool animated = destruction_inputs(s);
        for (int i = 0; i < s->object_count && !animated; i++)
            if (object_in_world(s, i)) animated = body_kind_of(&s->objects[i].rigid) == RBB_KINEMATIC || s->objects[i].rigid.use_deform;
        if (frame > rt->start && animated && !rt->busy) {
            rt_show_start(s, rt);
            return; // waits for a catch up from the start (app_set_frame)
        }
        if (!rt_build(s, rt) || !frames_ensure(rt)) return;
        frame_store(s, rt, rt->start, SIM_FRAME_CACHED);
    }
    if (!frames_ensure(rt)) return;
    if (frame <= rt->start) {
        rt_show_start(s, rt);
        return;
    }
    if (frame > rt->end) frame = rt->end;
    Frame* f = frame_at(rt, frame);
    if (f && f->st && (f->state == SIM_FRAME_BAKED || f->state == SIM_FRAME_CACHED)) {
        // Forces are checked when they came for this step (a jump back has none: the cache stands)
        bool forces_ok = rt->force_frame != frame - 1 || f->forces == force_hash(s, rt, frame);
        if (f->state == SIM_FRAME_BAKED || ((!rt->any_kinematic || f->kin == kin_hash(s, rt)) && forces_ok)) {
            if (rt->force_frame == frame - 1) rt->force_frame = INT_MIN; // that step is in the cache
            apply_poses(s, rt, f);
            events_from_frame(rt, f);
            rt->shown = frame;
            return;
        }
        // The animation of a kinematic body changed: simulate again from here
        rewind_to(s, rt, frame);
    }
    if (rt->baked) { // a frame missing from a bake: the nearest before it
        for (int g = frame - 1; g >= rt->start; g--) {
            Frame* b = frame_at(rt, g);
            if (b && b->st) {
                apply_poses(s, rt, b);
                rt->shown = g;
                return;
            }
        }
        rt_show_start(s, rt);
        return;
    }
    if (rt->live >= frame) rewind_to(s, rt, frame); // not kept (over the budget): again from the last kept frame
    if (rt->live == frame - 1 || !rt->any_kinematic) {
        // One frame as by playing; a jump without animated bodies steps up to it (up to 40 ms per evaluation, the
        // viewport shows the way); with animated bodies a jump waits for rigid_catch_up (the scene at each frame)
        advance_to(s, rt, frame, rt->live == frame - 1 ? 0.0 : 40.0);
    }
    if (rt->live == frame) {
        apply_poses(s, rt, NULL);
        rt->shown = frame;
        return;
    }
    // Show the nearest state before
    Frame* near = NULL;
    for (int g = frame; g >= rt->start && !near; g--) {
        Frame* b = frame_at(rt, g);
        if (b && b->st && b->state != SIM_FRAME_NONE) near = b, rt->shown = g;
    }
    if (near) apply_poses(s, rt, near);
    else if (rt->live > rt->start && rt->live < frame) apply_poses(s, rt, NULL), rt->shown = rt->live;
}

int rigid_catch_up(Scene* s, int frame) {
    RigidRt* rt = rt_get(s);
    if (!rt || rt->busy || !rt_validate(s, rt) || rt->baked) return 0;
    int start = s->rigid.frame_start, end = s->rigid.frame_end > start ? s->rigid.frame_end : start;
    if (frame > end) frame = end;
    if (frame <= start) return 0;
    if (rt->w) frames_ensure(rt);
    Frame* f = rt->w ? frame_at(rt, frame) : NULL;
    if (f && f->st && f->state == SIM_FRAME_CACHED && (!rt->any_kinematic || rt->live >= frame)) return 0;
    if (rt->w && rt->live >= frame - 1 && (!f || !f->st || f->state == SIM_FRAME_NONE) && rt->live == frame - 1) return 0;
    // Animated bodies: the scene at each frame from the last valid state (as scene_hair_catch_up)
    bool animated = rt->w ? rt->any_kinematic : destruction_inputs(s);
    if (!rt->w) {
        for (int i = 0; i < s->object_count && !animated; i++)
            if (object_in_world(s, i)) animated = body_kind_of(&s->objects[i].rigid) == RBB_KINEMATIC || s->objects[i].rigid.use_deform;
    }
    int saved = s->frame_current, count = 0;
    rt->busy = true;
    if (!animated) {
        if (!rt->w) {
            rt_build(s, rt);
            frames_ensure(rt);
            frame_store(s, rt, start, SIM_FRAME_CACHED);
        }
        if (rt->live >= frame) rewind_to(s, rt, frame);
        int from = rt->live;
        advance_to(s, rt, frame - 1, 0.0);
        count = rt->live - from;
    } else {
        int from = rt->w ? rt->live + 1 : start;
        if (rt->w && rt->live >= frame) {
            rewind_to(s, rt, frame);
            from = rt->live + 1;
        }
        if (!rt->w) from = start;
        for (int g = from; g < frame; g++, count++) {
            s->frame_current = g;
            anim_evaluate_scene(s, (float)g);
            scene_update_world(s);
            scene_evaluate(s, -1);
        }
        s->frame_current = saved;
    }
    rt->busy = false;
    return count;
}

void rigid_reset_cache(Scene* s) {
    RigidRt* rt = s->rigid.rt;
    if (!rt) return;
    rt_restore_overrides(s, rt);
    rt_clear_cache(rt);
    rt_free_world(rt);
    rt->baked = false;
}

// --- Bake --------------------------------------------------------------------------------------------------------------
static void bake_path(const Scene* s, int frame, char* out, int cap) {
    snprintf(out, (size_t)cap, "%s/rigid_%04d.tlrb", s->rigid.bake_dir, frame);
}

static bool frame_write_disk(const Scene* s, RigidRt* rt, int frame) {
    Frame* f = frame_at(rt, frame);
    if (!f || !f->st) return false;
    char path[600];
    bake_path(s, frame, path, sizeof path);
    FILE* fp = tl_fopen(path, "wb");
    if (!fp) return false;
    uint32_t hdr[3] = { 0x42524c54u, 1u, (uint32_t)f->nb }; // "TLRB"
    bool ok = fwrite(hdr, sizeof hdr, 1, fp) == 1 && fwrite(f->st, sizeof(float) * FRAME_FLOATS, (size_t)f->nb, fp) == (size_t)f->nb;
    fclose(fp);
    return ok;
}

static bool frame_read_disk(const Scene* s, RigidRt* rt, int frame) {
    Frame* f = frame_at(rt, frame);
    if (!f) return false;
    char path[600];
    bake_path(s, frame, path, sizeof path);
    FILE* fp = tl_fopen(path, "rb");
    if (!fp) return false;
    uint32_t hdr[3];
    bool ok = fread(hdr, sizeof hdr, 1, fp) == 1 && hdr[0] == 0x42524c54u && hdr[1] == 1u && hdr[2] < (1u << 26);
    if (ok) {
        float* st = malloc(sizeof(float) * FRAME_FLOATS * (hdr[2] ? hdr[2] : 1));
        ok = st && fread(st, sizeof(float) * FRAME_FLOATS, hdr[2], fp) == hdr[2];
        if (ok) {
            frame_free(f);
            f->st = st;
            f->nb = (int)hdr[2];
            f->state = SIM_FRAME_BAKED;
        } else {
            free(st);
        }
    }
    fclose(fp);
    return ok;
}

bool rigid_bake(Scene* s, int task_id, char* err, int cap) {
    if (err && cap > 0) err[0] = 0;
    RigidRt* rt = rt_get(s);
    if (!rt) return false;
    rt->baked = false;
    rigid_reset_cache(s);
    if (!rt_validate(s, rt)) {
        if (err) snprintf(err, (size_t)cap, "%s", N_("Nenhum corpo rígido"));
        return false;
    }
    int start = s->rigid.frame_start, end = rt->end;
    int saved = s->frame_current;
    bool ok = true;
    // From the start state: the scene at each frame (kinematic bodies), every frame kept
    for (int g = start; g <= end && ok; g++) {
        if (task_id && task_cancel_requested(task_id)) {
            if (err) snprintf(err, (size_t)cap, "%s", N_("Cancelado"));
            ok = false;
            break;
        }
        s->frame_current = g;
        anim_evaluate_scene(s, (float)g);
        scene_update_world(s);
        rt->busy = true;
        if (g == start) {
            ok = rt_build(s, rt) && frames_ensure(rt);
            if (ok) frame_store(s, rt, g, SIM_FRAME_BAKED);
        } else {
            sync_incremental(s, rt);
            set_targets(s, rt);
            settings_from_scene(s, &rt->set);
            float fps = s->fps > 0.0f ? s->fps : 24.0f;
            rb_world_step(rt->w, &rt->set, s->rigid.time_scale / fps);
            rt->live = g;
            events_from_world(s, rt);
            frame_store(s, rt, g, SIM_FRAME_BAKED);
        }
        rt->busy = false;
        if (ok && s->rigid.bake_disk && s->rigid.bake_dir[0]) {
            if (g == start) io_make_dir(s->rigid.bake_dir);
            if (!frame_write_disk(s, rt, g)) {
                if (err) snprintf(err, (size_t)cap, "%s", N_("Não foi possível gravar o bake"));
                ok = false;
            }
        }
        if (task_id) task_set_progress(task_id, (float)(g - start + 1) / (float)(end - start + 1));
    }
    rt->baked = ok;
    if (!ok) rigid_reset_cache(s);
    s->frame_current = saved;
    anim_evaluate_scene(s, (float)saved);
    scene_update_world(s);
    scene_evaluate(s, -1);
    return ok;
}

void rigid_free_bake(Scene* s) {
    RigidRt* rt = s->rigid.rt;
    if (rt && rt->baked && s->rigid.bake_disk && s->rigid.bake_dir[0])
        for (int g = rt->start; g <= rt->end; g++) {
            char path[600];
            bake_path(s, g, path, sizeof path);
            tl_remove_file(path);
        }
    if (rt) rt->baked = false;
    rigid_reset_cache(s);
}

bool rigid_is_baked(const Scene* s) {
    const RigidRt* rt = s->rigid.rt;
    return rt && rt->baked;
}

// A disk bake left by an earlier session: loaded when every frame is there.
static void try_load_disk_bake(Scene* s, RigidRt* rt) {
    if (rt->baked || !s->rigid.bake_disk || !s->rigid.bake_dir[0] || rt->w) return;
    char path[600];
    bake_path(s, s->rigid.frame_start, path, sizeof path);
    FILE* fp = tl_fopen(path, "rb");
    if (!fp) return;
    fclose(fp);
    if (!rt_build(s, rt)) return;
    if (!frames_ensure(rt)) return;
    for (int g = rt->start; g <= rt->end; g++)
        if (!frame_read_disk(s, rt, g)) {
            rt_clear_cache(rt);
            rt_free_world(rt);
            return;
        }
    rt->baked = true;
}

// --- Queries -----------------------------------------------------------------------------------------------------------
int rigid_frame_contacts(const Scene* s, const RigidContact** out) {
    const RigidRt* rt = s->rigid.rt;
    if (out) *out = rt ? rt->ev : NULL;
    return rt ? rt->nev : 0;
}

int rigid_frame_breaks(const Scene* s, const RigidBreak** out) {
    const RigidRt* rt = s->rigid.rt;
    if (out) *out = rt ? rt->br : NULL;
    return rt ? rt->nbr : 0;
}

bool rigid_body_velocity(const Scene* s, int object, vec3* linear, vec3* angular) {
    const RigidRt* rt = s->rigid.rt;
    if (linear) *linear = v3(0, 0, 0);
    if (angular) *angular = v3(0, 0, 0);
    if (!rt || !rt->w || object < 0 || object >= rt->ncap || rt->obj_body[object] < 0) return false;
    const RbObj* ro = &rt->objs[rt->obj_body[object]];
    if (rt->shown == rt->live || rt->baked) {
        const RbBody* b = rb_body(rt->w, ro->body);
        if (rt->baked && rt->shown != INT_MIN) {
            const Frame* f = rt->shown >= rt->start && rt->shown - rt->start < rt->nframes ? &rt->frames[rt->shown - rt->start] : NULL;
            if (f && f->st && ro->body < f->nb) {
                const float* p = &f->st[ro->body * FRAME_FLOATS];
                if (linear) *linear = v3(p[7], p[8], p[9]);
                if (angular) *angular = v3(p[10], p[11], p[12]);
                return true;
            }
        }
        if (linear) *linear = b->v;
        if (angular) *angular = b->w;
        return true;
    }
    if (rt->shown == INT_MIN) return true;
    const Frame* f = rt->shown - rt->start < rt->nframes ? &rt->frames[rt->shown - rt->start] : NULL;
    if (!f || !f->st || ro->body >= f->nb) return false;
    const float* p = &f->st[ro->body * FRAME_FLOATS];
    if (linear) *linear = v3(p[7], p[8], p[9]);
    if (angular) *angular = v3(p[10], p[11], p[12]);
    return true;
}

void rigid_body_set_initial_velocity(Scene* s, int object, vec3 linear, vec3 angular) {
    RigidRt* rt = rt_get(s);
    if (!rt) return;
    if (rt->w && object >= 0 && object < rt->ncap && rt->obj_body[object] >= 0) {
        RbBody* b = rb_body(rt->w, rt->objs[rt->obj_body[object]].body);
        b->v = linear;
        b->w = angular;
        b->asleep = false;
        return;
    }
    if (GROW(rt->pend, rt->cpend, rt->npend + 1)) rt->pend[rt->npend++] = (Pending){ object, linear, angular };
}

void rigid_body_add_force(Scene* s, int object, vec3 force, vec3 point_world) {
    RigidRt* rt = rt_get(s);
    if (!rt || object < 0 || object >= s->object_count) return;
    if (rt->cfpend < s->object_count) {
        int cap = s->object_count + 16;
        vec3* f = realloc(rt->fpend, sizeof(vec3) * (size_t)cap);
        if (f) rt->fpend = f;
        vec3* t = realloc(rt->tpend, sizeof(vec3) * (size_t)cap);
        if (t) rt->tpend = t;
        if (!f || !t) return;
        for (int i = rt->cfpend; i < cap; i++) rt->fpend[i] = rt->tpend[i] = v3(0, 0, 0);
        rt->cfpend = cap;
    }
    if (rt->force_frame != s->frame_current) { // the first force of this frame: the old ones were used or dropped
        for (int i = 0; i < rt->cfpend; i++) rt->fpend[i] = rt->tpend[i] = v3(0, 0, 0);
        rt->force_frame = s->frame_current;
    }
    mat4 m = object_matrix(&s->objects[object]);
    vec3 r = v3_sub(point_world, v3(m.m[12], m.m[13], m.m[14])); // about the body's origin, where it is shown
    rt->fpend[object] = v3_add(rt->fpend[object], force);
    rt->tpend[object] = v3_add(rt->tpend[object], v3_cross(r, force));
    rt->any_kinematic = true; // the steps have outside inputs: cached frames are checked against them, jumps catch up
}

bool rigid_object_simulated(const Scene* s, int object) {
    const RigidRt* rt = s->rigid.rt;
    if (!rt || object < 0 || object >= rt->ncap || rt->obj_body[object] < 0) return false;
    return rt->objs[rt->obj_body[object]].overridden;
}

void rigid_rt_objects_remapped(Scene* s, const int* remap, int old_count) {
    RigidRt* rt = s->rigid.rt;
    if (!rt) return;
    for (int k = 0; k < rt->nobj; k++) {
        RbObj* ro = &rt->objs[k];
        int o = ro->object;
        ro->object = o >= 0 && o < old_count ? remap[o] : -1;
        if (ro->object < 0 && rt->w) rb_body(rt->w, ro->body)->enabled = false;
        if (rt->w) rb_body(rt->w, ro->body)->user = ro->object;
    }
    if (GROW(rt->obj_body, rt->ncap, s->object_count + old_count + 1)) {
        for (int i = 0; i < rt->ncap; i++) rt->obj_body[i] = -1;
        for (int k = 0; k < rt->nobj; k++)
            if (rt->objs[k].object >= 0 && rt->objs[k].object < rt->ncap) rt->obj_body[rt->objs[k].object] = k;
    }
}

void rigid_objects_duplicated(Scene* s, const int* copy_of, int count) {
    RigidWorld* w = &s->rigid;
    int n0 = w->constraint_count;
    for (int k = 0; k < n0; k++) {
        RigidConstraint c = w->constraints[k];
        int a = c.object1 >= 0 && c.object1 < count ? copy_of[c.object1] : -1;
        int b = c.object2 >= 0 && c.object2 < count ? copy_of[c.object2] : -1;
        int ow = c.owner >= 0 && c.owner < count ? copy_of[c.owner] : -1;
        // A copy when both bodies were duplicated (a world anchor counts as duplicated), or the owner with one of them
        bool both = (a >= 0 || c.object1 < 0) && (b >= 0 || c.object2 < 0) && (a >= 0 || b >= 0);
        if (!both && !(ow >= 0 && (a >= 0 || b >= 0))) continue;
        int idx = rigid_constraint_add(s, c.type, a >= 0 ? a : c.object1, b >= 0 ? b : c.object2, c.frame);
        if (idx < 0) continue;
        RigidConstraint* nc = &w->constraints[idx];
        *nc = c;
        nc->object1 = a >= 0 ? a : c.object1;
        nc->object2 = b >= 0 ? b : c.object2;
        nc->owner = ow;
    }
}

void rigid_info(const Scene* s, RigidInfo* out) {
    memset(out, 0, sizeof *out);
    const RigidRt* rt = s->rigid.rt;
    out->live_frame = INT_MIN;
    if (!rt) return;
    out->baked = rt->baked;
    out->ms_step = rt->ms_step;
    out->memory = rt->cache_bytes + (rt->w ? rb_world_memory(rt->w) : 0);
    for (int i = 0; i < rt->nobj; i++) out->memory += rb_shape_memory(rt->objs[i].shape);
    for (int i = 0; i < rt->nframes; i++) out->frames_cached += rt->frames[i].st && rt->frames[i].state != SIM_FRAME_NONE;
    if (!rt->w) return;
    const RbStats* st = rb_world_stats(rt->w);
    out->bodies = rb_body_count(rt->w);
    out->awake = st->awake;
    out->contacts = st->contacts;
    out->points = st->points;
    out->joints = rb_joint_count(rt->w);
    for (int j = 0; j < rb_joint_count(rt->w); j++) out->broken += rb_joint(rt->w, j)->broken;
    out->live_frame = rt->live;
}

int rigid_debug_contacts(const Scene* s, vec3* pts, vec3* nrm, int cap) {
    const RigidRt* rt = s->rigid.rt;
    if (!rt || !rt->w || rt->shown != rt->live) return 0;
    const RbContact* c;
    int nc = rb_world_contacts(rt->w, &c), n = 0;
    for (int i = 0; i < nc && n < cap; i++)
        for (int k = 0; k < c[i].count && n < cap; k++) {
            const RbBody* a = rb_body(rt->w, c[i].a);
            pts[n] = v3_add(a->xf0.p, c[i].p[k].ra);
            nrm[n] = c[i].p[k].n;
            n++;
        }
    return n;
}

static int shape_lines(const RbShape* sh, rbx x, vec3* out, int cap, int n) {
    if (sh->kind == RBK_HULL) {
        for (int e = 0; e < sh->hull.edge_count && n + 2 <= cap; e++) {
            out[n++] = rbx_point(x, sh->hull.verts[sh->hull.edges[2 * e]]);
            out[n++] = rbx_point(x, sh->hull.verts[sh->hull.edges[2 * e + 1]]);
        }
    } else if (sh->kind == RBK_SPHERE || sh->kind == RBK_CAPSULE) {
        for (int ring = 0; ring < 3; ring++)
            for (int k = 0; k < 24 && n + 2 <= cap; k++) {
                float a0 = 2.0f * TL_PI * (float)k / 24.0f, a1 = 2.0f * TL_PI * (float)(k + 1) / 24.0f;
                vec3 p0, p1;
                float r = sh->radius;
                if (ring == 0) p0 = v3(r * cosf(a0), r * sinf(a0), 0), p1 = v3(r * cosf(a1), r * sinf(a1), 0);
                else if (ring == 1) p0 = v3(r * cosf(a0), 0, r * sinf(a0)), p1 = v3(r * cosf(a1), 0, r * sinf(a1));
                else p0 = v3(0, r * cosf(a0), r * sinf(a0)), p1 = v3(0, r * cosf(a1), r * sinf(a1));
                if (sh->kind == RBK_CAPSULE && ring > 0) {
                    float hz = sh->half_h;
                    p0.z += p0.z >= 0.0f ? hz : -hz;
                    p1.z += p1.z >= 0.0f ? hz : -hz;
                }
                out[n++] = rbx_point(x, p0);
                out[n++] = rbx_point(x, p1);
            }
    } else if (sh->kind == RBK_MESH) {
        for (int t = 0; t < sh->mesh.tri_count && n + 6 <= cap; t++)
            for (int e = 0; e < 3; e++) {
                out[n++] = rbx_point(x, sh->mesh.verts[sh->mesh.tris[3 * t + e]]);
                out[n++] = rbx_point(x, sh->mesh.verts[sh->mesh.tris[3 * t + (e + 1) % 3]]);
            }
    } else if (sh->kind == RBK_COMPOUND) {
        for (int c = 0; c < sh->child_count; c++) n = shape_lines(sh->children[c].shape, rbx_mul(x, sh->children[c].xf), out, cap, n);
    }
    return n;
}

int rigid_shape_lines(const Scene* s, int object, vec3* out, int cap) {
    const RigidRt* rt = s->rigid.rt;
    if (!rt || !rt->w || object < 0 || object >= rt->ncap || rt->obj_body[object] < 0) return 0;
    const RbObj* ro = &rt->objs[rt->obj_body[object]];
    const RbBody* b = rb_body(rt->w, ro->body);
    rbx x = b->xf;
    if (rt->shown != rt->live) x = rbx_from_mat(object_matrix(&s->objects[object]), NULL);
    return shape_lines(ro->shape, x, out, cap, 0);
}

// --- SimType -----------------------------------------------------------------------------------------------------------
static int st_count(const Scene* s) { return s->rigid.enabled && rigid_body_count(s) > 0 ? 1 : 0; }

static void st_instance(const Scene* s, int i, char* name, int cap, int* object) {
    (void)s, (void)i;
    snprintf(name, (size_t)cap, "%s", TR("Mundo de corpos rígidos"));
    if (object) *object = -1;
}

static void st_evaluate(Scene* s) {
    RigidRt* rt = rt_get(s);
    if (rt && !rt->baked && !rt->w) try_load_disk_bake(s, rt);
    rigid_evaluate(s);
}

static void st_reset(Scene* s, int i) {
    (void)i;
    RigidRt* rt = s->rigid.rt;
    if (rt && rt->baked) return;
    rigid_reset_cache(s);
}

static bool st_bake(Scene* s, int i, int task_id, char* err, int cap) {
    (void)i;
    return rigid_bake(s, task_id, err, cap);
}

static void st_free_bake(Scene* s, int i) {
    (void)i;
    rigid_free_bake(s);
}

static int st_frame_states(const Scene* s, int i, int start, int count, uint8_t* out) {
    (void)i;
    const RigidRt* rt = s->rigid.rt;
    for (int k = 0; k < count; k++) {
        int g = start + k;
        out[k] = SIM_FRAME_NONE;
        if (!rt || g < rt->start || g > rt->end || g - rt->start >= rt->nframes) continue;
        const Frame* f = &rt->frames[g - rt->start];
        if (f->st) out[k] = f->state;
    }
    return count;
}

static void st_stats(const Scene* s, int i, SimStats* out) {
    (void)i;
    RigidInfo info;
    rigid_info(s, &info);
    out->elements = info.bodies;
    out->frames_cached = info.frames_cached;
    out->memory = info.memory;
    out->ms_step = info.ms_step;
    out->baked = info.baked;
    snprintf(out->info, sizeof out->info, TR("%d corpos, %d acordados, %d contatos"), info.bodies, info.awake, info.contacts);
}

static void st_scene_freed(Scene* s) { rigid_runtime_free(&s->rigid); }

void rigidbody_sim_register(void) {
    SimType t;
    memset(&t, 0, sizeof t);
    t.id = "RIGID";
    t.name = N_("Corpos rígidos");
    t.icon = 0;
    t.stage = SIM_STAGE_TRANSFORMS;
    t.order = 10;
    t.count = st_count;
    t.instance = st_instance;
    t.evaluate = st_evaluate;
    t.catch_up = rigid_catch_up;
    t.reset = st_reset;
    t.bake = st_bake;
    t.free_bake = st_free_bake;
    t.frame_states = st_frame_states;
    t.stats = st_stats;
    t.scene_freed = st_scene_freed;
    sim_type_register(&t);
}

int rigid_debug_pair(const Scene* s, int a, int b, vec3* pts, vec3* nrm, float* sep, int cap) {
    const RigidRt* rt = s->rigid.rt;
    if (!rt || !rt->w || a < 0 || b < 0 || a >= rt->ncap || b >= rt->ncap || rt->obj_body[a] < 0 || rt->obj_body[b] < 0) return 0;
    int ba = rt->objs[rt->obj_body[a]].body, bb = rt->objs[rt->obj_body[b]].body;
    const RbContact* c;
    int nc = rb_world_contacts(rt->w, &c), n = 0;
    for (int i = 0; i < nc; i++) {
        bool fw = c[i].a == ba && c[i].b == bb, bw = c[i].a == bb && c[i].b == ba;
        if (!fw && !bw) continue;
        for (int k = 0; k < c[i].count && n < cap; k++) {
            const RbBody* A = rb_body((RbWorld*)rt->w, c[i].a);
            pts[n] = v3_add(A->xf0.p, c[i].p[k].ra);
            nrm[n] = fw ? c[i].p[k].n : v3_scale(c[i].p[k].n, -1.0f);
            sep[n] = c[i].p[k].adjusted_sep + v3_dot(v3_sub(c[i].p[k].rb, c[i].p[k].ra), c[i].p[k].n);
            n++;
        }
    }
    return n;
}

void rigid_world_merge(Scene* dst, const Scene* tmp, int base) {
    const RigidWorld* src = &tmp->rigid;
    bool had = dst->rigid.constraint_count > 0, any = src->constraint_count > 0;
    for (int i = 0; i < dst->object_count; i++) {
        if (dst->objects[i].rigid.type == RB_NONE) continue;
        if (i < base) had = true;
        else any = true;
    }
    if (!any) return;
    RigidWorld* w = &dst->rigid;
    if (!had) {
        w->enabled = src->enabled;
        w->time_scale = src->time_scale;
        w->substeps = src->substeps;
        w->solver_iterations = src->solver_iterations;
        w->use_split_impulse = src->use_split_impulse;
        w->frame_start = src->frame_start;
        w->frame_end = src->frame_end;
    }
    for (int k = 0; k < src->constraint_count; k++) {
        RigidConstraint c = src->constraints[k];
        int idx = rigid_constraint_add(dst, c.type, -1, -1, c.frame);
        if (idx < 0) break;
        if (c.object1 >= 0) c.object1 += base;
        if (c.object2 >= 0) c.object2 += base;
        if (c.owner >= 0) c.owner += base;
        w->constraints[idx] = c;
    }
    w->revision++;
}

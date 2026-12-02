// The moving objects under the rain (rain_obj.h): their own wetness, snow and drops, simulated frame by frame.
#include "rain_obj.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "i18n.h"
#include "icons_raster.h"
#include "kernel/kernel_rain_types.h"
#include "mesh.h"
#include "platform.h"
#include "rain.h"
#include "scene.h"
#include "sim.h"

#define MAXD 256          // drops on an object
#define MAXT 768          // pieces of their trails
#define MAXF 192          // drops falling off it
#define MAXB (MAXD + MAXT) // blobs in the block
#define NBUCKETS 1024     // the blobs' grid (hashed cells)
#define MAXI 4096         // grid items
#define SUBSTEPS 3        // drop steps a frame
#define MAX_FRAMES 4000   // frames kept per object
#define MEM_BUDGET ((size_t)768 << 20) // bytes of kept frames over every object (then the oldest go)

#define R_PIN 1.6e-3f     // m: a drop this big just slips on a vertical surface (contact angle hysteresis)
#define R_DETACH 2.6e-3f  // m: a drop this big hanging under a surface falls
#define R_MIN 0.25e-3f    // m: smaller ones are gone (soaked in or dried)

typedef struct Drop {
    int tri;
    float b1, b2;     // barycentrics in it
    float r;          // m
    vec3 vs;          // the surface's velocity there at the last step (world)
    vec3 v;           // its own velocity along the surface (world)
    vec3 as;          // the surface's acceleration there this frame
    vec3 last_ref;    // where its trail's last piece ended (reference shape)
    float trail;      // m run since that piece
    uint8_t run, has_vs;
} Drop;

typedef struct Trail {
    float a[3], b[3]; // reference shape
    float r;          // m
    float t0;         // rain seconds it was left
} Trail;

typedef struct Fall {
    float p[3], r, v[3], age;
} Fall;

typedef struct Frame {
    uint8_t* vw;      // nv * 3: wet, snow, reached
    Drop* d;
    Trail* t;
    Fall* f;
    int nd, nt, nf;
    float T;          // rain seconds then
    bool used;
} Frame;

typedef struct ObjRt {
    char name[TL_NAME_LEN];
    int object;
    const Mesh* eval;
    const Mesh* base;
    int nv, ntri;
    uint32_t (*tri)[3];
    int (*adj)[3];    // across edge k (tri[k] -> tri[k + 1]), -1: a border
    vec3* ref;        // reference shape (object space): the base mesh's positions, or the first frame's
    bool ref_own;
    vec3 *pw, *pprev, *vprev, *nw;
    float* wet;
    float* snow;
    uint8_t* reach;
    Drop d[MAXD];
    Trail t[MAXT];
    Fall f[MAXF];
    int nd, nt, nf;
    float scale;      // m per reference unit
    int start, last;  // the first frame kept, the last stepped (INT_MIN: none)
    Frame* frames;
    int frames_cap;
    const Frame* view; // the frame shown (NULL: dry, before the rain)
    uint64_t key;
    bool has_prev, dry_only;
    double ms;
    bool used;
} ObjRt;

typedef struct SceneRt {
    const Scene* s;
    ObjRt** o;
    int n, cap;
    int revision;
    bool busy;
} SceneRt;

#define SCENES 4
static SceneRt g_sc[SCENES];
static int g_rev;

static uint64_t fnv(uint64_t h, const void* d, size_t n) {
    const uint8_t* p = d;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
static uint32_t hashu(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
static float hf(uint32_t h) { return (float)(h & 0xffffffu) / 16777216.0f; }
static float smooth(float a, float b, float x) {
    float t = clampf((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
static void put_int(float* f, size_t i, int v) { memcpy(&f[i], &v, sizeof v); }
static void put_uint(float* f, size_t i, uint32_t v) { memcpy(&f[i], &v, sizeof v); }

static SceneRt* sc_of(const Scene* s, bool make) {
    for (int i = 0; i < SCENES; i++)
        if (g_sc[i].s == s) return &g_sc[i];
    if (!make) return NULL;
    for (int i = 0; i < SCENES; i++)
        if (!g_sc[i].s) {
            g_sc[i].s = s;
            return &g_sc[i];
        }
    return NULL;
}

static void frames_free(ObjRt* o) {
    for (int i = 0; i < o->frames_cap; i++) {
        Frame* f = &o->frames[i];
        free(f->vw), free(f->d), free(f->t), free(f->f);
    }
    free(o->frames);
    o->frames = NULL;
    o->frames_cap = 0;
    o->view = NULL;
    o->last = INT_MIN;
}

static void state_free(ObjRt* o) {
    frames_free(o);
    free(o->tri), free(o->adj), free(o->pw), free(o->pprev), free(o->vprev), free(o->nw);
    free(o->wet), free(o->snow), free(o->reach);
    if (o->ref_own) free(o->ref);
    o->tri = NULL, o->adj = NULL, o->pw = o->pprev = o->vprev = o->nw = NULL;
    o->wet = o->snow = NULL, o->reach = NULL, o->ref = NULL;
    o->nv = o->ntri = 0;
    o->nd = o->nt = o->nf = 0;
    o->has_prev = false;
    o->key = 0;
}

static void obj_free(ObjRt* o) {
    state_free(o);
    free(o);
}

static void sc_clear(SceneRt* sc) {
    for (int i = 0; i < sc->n; i++) obj_free(sc->o[i]);
    free(sc->o);
    memset(sc, 0, sizeof *sc);
}

// --- Which objects -----------------------------------------------------------------------------------------------------
static bool wanted(const Scene* s, int i) {
    const Object* o = &s->objects[i];
    if (!object_has_mesh(o) || !object_renders(o)) return false;
    if (o->rain.mode == OBJ_RAIN_MAP) return false;
    if (o->rain.mode == OBJ_RAIN_OWN || o->rain.mode == OBJ_RAIN_DRY) return true;
    if (o->deform_modifier && o->deform_armature >= 0) return true;
    // something animated that moves under the rain (a car, a door): its own wetness, unless it is huge (a moving street)
    return rain_map_object_moving(s, i) && o->mesh >= 0 && s->meshes[o->mesh].vert_count <= 400000;
}

// --- The mesh: triangles, neighbors, normals ------------------------------------------------------------------------
static bool topo_build(ObjRt* o, const Mesh* me, const Mesh* base) {
    int nv = (int)me->vert_count, nt = 0;
    for (uint32_t f = 0; f < me->face_count; f++) nt += me->face_size[f] >= 3 ? (int)me->face_size[f] - 2 : 0;
    o->nv = nv, o->ntri = nt;
    o->tri = malloc(sizeof *o->tri * (size_t)(nt ? nt : 1));
    o->adj = malloc(sizeof *o->adj * (size_t)(nt ? nt : 1));
    o->pw = calloc((size_t)nv + 1, sizeof(vec3));
    o->pprev = calloc((size_t)nv + 1, sizeof(vec3));
    o->vprev = calloc((size_t)nv + 1, sizeof(vec3));
    o->nw = calloc((size_t)nv + 1, sizeof(vec3));
    o->wet = calloc((size_t)nv + 1, sizeof(float));
    o->snow = calloc((size_t)nv + 1, sizeof(float));
    o->reach = calloc((size_t)nv + 1, 1);
    if (base && base->vert_count == me->vert_count) {
        o->ref = base->co;
        o->ref_own = false;
    } else {
        o->ref = malloc(sizeof(vec3) * (size_t)(nv ? nv : 1));
        if (o->ref) memcpy(o->ref, me->co, sizeof(vec3) * (size_t)nv);
        o->ref_own = true;
    }
    if (!o->tri || !o->adj || !o->pw || !o->pprev || !o->vprev || !o->nw || !o->wet || !o->snow || !o->reach || !o->ref) return false;
    int k = 0;
    for (uint32_t f = 0; f < me->face_count; f++) {
        const uint32_t* L = me->loops + me->face_start[f];
        for (uint32_t c = 1; c + 1 < me->face_size[f]; c++, k++) {
            o->tri[k][0] = L[0], o->tri[k][1] = L[c], o->tri[k][2] = L[c + 1];
            o->adj[k][0] = o->adj[k][1] = o->adj[k][2] = -1;
        }
    }
    // neighbors across the edges: a hash of the vertex pairs
    int cap = 1;
    while (cap < nt * 3 * 2) cap <<= 1;
    int* hk = malloc(sizeof(int) * (size_t)cap);
    if (!hk) return true;
    for (int i = 0; i < cap; i++) hk[i] = -1;
    for (int t = 0; t < nt; t++)
        for (int e = 0; e < 3; e++) {
            uint32_t a = o->tri[t][e], b = o->tri[t][(e + 1) % 3];
            uint32_t lo = a < b ? a : b, hi = a < b ? b : a;
            uint32_t h = hashu(lo * 0x9e3779b1u ^ hashu(hi)) & (uint32_t)(cap - 1);
            for (;; h = (h + 1) & (uint32_t)(cap - 1)) {
                int q = hk[h];
                if (q < 0) {
                    hk[h] = t * 3 + e;
                    break;
                }
                int qt = q / 3, qe = q % 3;
                uint32_t qa = o->tri[qt][qe], qb = o->tri[qt][(qe + 1) % 3];
                if ((qa == lo && qb == hi) || (qa == hi && qb == lo)) {
                    if (o->adj[qt][qe] < 0 && qt != t) {
                        o->adj[qt][qe] = t;
                        o->adj[t][e] = qt;
                    }
                    break;
                }
            }
        }
    free(hk);
    return true;
}

static vec3 tri_point(const vec3* P, const uint32_t t[3], float b1, float b2) {
    return v3_add(v3_add(v3_scale(P[t[0]], 1.0f - b1 - b2), v3_scale(P[t[1]], b1)), v3_scale(P[t[2]], b2));
}
static vec3 tri_normal(const vec3* P, const uint32_t t[3]) {
    return v3_norm(v3_cross(v3_sub(P[t[1]], P[t[0]]), v3_sub(P[t[2]], P[t[0]])));
}
// A vector along triangle t (world) as the same move in another shape of it (from P to Q): the reference's, for the
// running drops' direction.
static vec3 tri_carry(const vec3* P, const vec3* Q, const uint32_t t[3], vec3 d) {
    vec3 e1 = v3_sub(P[t[1]], P[t[0]]), e2 = v3_sub(P[t[2]], P[t[0]]);
    float d11 = v3_dot(e1, e1), d12 = v3_dot(e1, e2), d22 = v3_dot(e2, e2), den = d11 * d22 - d12 * d12;
    if (fabsf(den) < 1e-20f) return v3(0, 0, 0);
    float a = (d22 * v3_dot(d, e1) - d12 * v3_dot(d, e2)) / den, b = (d11 * v3_dot(d, e2) - d12 * v3_dot(d, e1)) / den;
    return v3_add(v3_scale(v3_sub(Q[t[1]], Q[t[0]]), a), v3_scale(v3_sub(Q[t[2]], Q[t[0]]), b));
}

// Moves a drop by d (world) over the surface, across the triangles' edges. False when it ran off a border.
static bool walk(const ObjRt* o, Drop* dr, vec3 d) {
    for (int it = 0; it < 8; it++) {
        const uint32_t* t = o->tri[dr->tri];
        vec3 p0 = o->pw[t[0]], e1 = v3_sub(o->pw[t[1]], p0), e2 = v3_sub(o->pw[t[2]], p0);
        float d11 = v3_dot(e1, e1), d12 = v3_dot(e1, e2), d22 = v3_dot(e2, e2), den = d11 * d22 - d12 * d12;
        if (fabsf(den) < 1e-24f) return true;
        float a = (d22 * v3_dot(d, e1) - d12 * v3_dot(d, e2)) / den, b = (d11 * v3_dot(d, e2) - d12 * v3_dot(d, e1)) / den;
        float n1 = dr->b1 + a, n2 = dr->b2 + b, n0 = 1.0f - n1 - n2;
        if (n0 >= 0.0f && n1 >= 0.0f && n2 >= 0.0f) {
            dr->b1 = n1, dr->b2 = n2;
            return true;
        }
        // where it leaves: the first barycentric to reach 0
        float b0 = 1.0f - dr->b1 - dr->b2, s = 1.0f;
        int edge = -1;
        if (n0 < 0.0f && b0 - n0 > 1e-12f && b0 / (b0 - n0) < s) s = b0 / (b0 - n0), edge = 1; // opposite vertex 0
        if (n1 < 0.0f && dr->b1 - n1 > 1e-12f && dr->b1 / (dr->b1 - n1) < s) s = dr->b1 / (dr->b1 - n1), edge = 2;
        if (n2 < 0.0f && dr->b2 - n2 > 1e-12f && dr->b2 / (dr->b2 - n2) < s) s = dr->b2 / (dr->b2 - n2), edge = 0;
        dr->b1 = clampf(dr->b1 + s * a, 0.0f, 1.0f), dr->b2 = clampf(dr->b2 + s * b, 0.0f, 1.0f - dr->b1);
        if (edge < 0) return true;
        int nt = o->adj[dr->tri][edge];
        if (nt < 0) return false;
        vec3 x = tri_point(o->pw, t, dr->b1, dr->b2);
        vec3 rest = v3_scale(d, 1.0f - s);
        // the point in the neighbor (its barycentrics), the rest of the move along its plane
        const uint32_t* u = o->tri[nt];
        vec3 q0 = o->pw[u[0]], f1 = v3_sub(o->pw[u[1]], q0), f2 = v3_sub(o->pw[u[2]], q0), dx = v3_sub(x, q0);
        float g11 = v3_dot(f1, f1), g12 = v3_dot(f1, f2), g22 = v3_dot(f2, f2), gd = g11 * g22 - g12 * g12;
        if (fabsf(gd) < 1e-24f) return true;
        float c1 = (g22 * v3_dot(dx, f1) - g12 * v3_dot(dx, f2)) / gd, c2 = (g11 * v3_dot(dx, f2) - g12 * v3_dot(dx, f1)) / gd;
        c1 = clampf(c1, 0.0f, 1.0f), c2 = clampf(c2, 0.0f, 1.0f - c1);
        dr->tri = nt, dr->b1 = c1, dr->b2 = c2;
        vec3 nn = v3_norm(v3_cross(f1, f2));
        float len = v3_len(rest);
        rest = v3_sub(rest, v3_scale(nn, v3_dot(rest, nn)));
        float l2 = v3_len(rest);
        d = l2 > 1e-9f ? v3_scale(rest, len / l2) : rest;
        // the velocity carried onto the new plane too
        float vl = v3_len(dr->v);
        vec3 vt = v3_sub(dr->v, v3_scale(nn, v3_dot(dr->v, nn)));
        float vtl = v3_len(vt);
        dr->v = vtl > 1e-9f ? v3_scale(vt, vl / vtl) : vt;
    }
    return true;
}

// --- Settings ---------------------------------------------------------------------------------------------------------
static float dry_time_of(const Scene* s, const Object* ob) {
    float T = ob->rain.dry_time > 0.0f ? ob->rain.dry_time : s->rain.dry_time;
    return fmaxf(T, 0.05f) * (0.6f + 1.6f * clampf(ob->rain.porosity, 0.0f, 1.0f));
}

static uint64_t obj_key(const Scene* s, const Object* ob, const Mesh* me) {
    uint64_t h = 1469598103934665603ull;
    uint32_t topo[3] = { me->vert_count, me->face_count, me->loop_count };
    h = fnv(h, topo, sizeof topo);
    h = fnv(h, &ob->rain, sizeof ob->rain);
    const RainSettings* r = &s->rain;
    float k[16] = { r->intensity, r->drop_size, r->wind_dir, r->wind_speed, r->start_frame, r->wet_time, r->dry_time,
                    r->drop_physics, (float)r->kind, r->flake_size, r->snow_cover, r->cover_time, r->cover_angle,
                    r->cover_height, (float)r->seed, (float)r->use_fields * r->field_weight };
    return fnv(h, k, sizeof k);
}

// --- A step -----------------------------------------------------------------------------------------------------------
static void spawn(ObjRt* o, const Scene* s, const Object* ob, float dt, int frame, int obj_seed) {
    const RainSettings* r = &s->rain;
    float I = fmaxf(r->intensity, 0.0f);
    float lam = 40.0f * powf(I / 20.0f, 0.6f) * clampf(r->drop_physics, 0.0f, 1.0f);   // beads a m^2 a second in the rain
    float lam_d = 6.0f * clampf(r->drop_physics, 0.0f, 1.0f);                          // drops gathering on a wet surface
    if (o->ntri == 0 || (lam <= 0.0f && lam_d <= 0.0f)) return;
    // the triangles' weights (exposed area, and the wet area out of the rain, more on what faces down)
    float* cw = malloc(sizeof(float) * (size_t)o->ntri);
    if (!cw) return;
    double W = 0.0;
    float por = clampf(ob->rain.porosity, 0.0f, 1.0f);
    for (int t = 0; t < o->ntri; t++) {
        const uint32_t* v = o->tri[t];
        vec3 c = v3_cross(v3_sub(o->pw[v[1]], o->pw[v[0]]), v3_sub(o->pw[v[2]], o->pw[v[0]]));
        float area = 0.5f * v3_len(c);
        float re = (o->reach[v[0]] + o->reach[v[1]] + o->reach[v[2]]) * (1.0f / 765.0f);
        float we = fmaxf(fmaxf(o->wet[v[0]], o->wet[v[1]]), o->wet[v[2]]);
        float down = area > 0.0f ? fmaxf(-c.z / (2.0f * area), 0.0f) : 0.0f;
        float w = area * (lam * re + lam_d * we * we * (1.0f - re) * (0.3f + down)) * (1.0f - 0.8f * por);
        W += w;
        cw[t] = (float)W;
    }
    float expect = (float)W * dt;
    uint32_t h = hashu((uint32_t)frame * 0x9e3779b9u ^ hashu((uint32_t)obj_seed + 17u * (uint32_t)r->seed));
    int n = (int)floorf(expect + hf(h));
    for (int k = 0; k < n && o->nd < MAXD; k++) {
        h = hashu(h + 0x68e31da4u);
        float u = hf(h) * (float)W;
        int lo = 0, hi = o->ntri - 1;
        while (lo < hi) {
            int mid = (lo + hi) / 2;
            if (cw[mid] < u) lo = mid + 1;
            else hi = mid;
        }
        float a = hf(hashu(h + 1u)), b = hf(hashu(h + 2u));
        if (a + b > 1.0f) a = 1.0f - a, b = 1.0f - b;
        Drop* d = &o->d[o->nd++];
        memset(d, 0, sizeof *d);
        d->tri = lo, d->b1 = a, d->b2 = b;
        d->r = (0.5f + 0.6f * hf(hashu(h + 3u))) * 1e-3f;
    }
    free(cw);
}

static void obj_step(ObjRt* o, Scene* s, const Object* ob, const Mesh* me, const RainMap* m, int frame, float dt, float T) {
    double t0 = tl_time_seconds();
    const RainSettings* r = &s->rain;
    mat4 M = object_matrix(ob);
    vec3 g = s->use_gravity ? s->gravity : v3(0.0f, 0.0f, -9.81f);
    if (v3_len(g) < 1e-3f) g = v3(0.0f, 0.0f, -9.81f);
    float gl = v3_len(g);
    vec3 X = v3(M.m[0], M.m[1], M.m[2]), Y = v3(M.m[4], M.m[5], M.m[6]), Z = v3(M.m[8], M.m[9], M.m[10]);
    o->scale = cbrtf(fmaxf(fabsf(v3_dot(X, v3_cross(Y, Z))), 1e-12f));
    bool first = !o->has_prev;
    for (int v = 0; v < o->nv; v++) {
        if (!first) o->pprev[v] = o->pw[v];
        o->pw[v] = mat4_mul_point(M, me->co[v]);
        if (first) o->pprev[v] = o->pw[v];
        o->nw[v] = v3(0, 0, 0);
    }
    for (int t = 0; t < o->ntri; t++) {
        const uint32_t* v = o->tri[t];
        vec3 c = v3_cross(v3_sub(o->pw[v[1]], o->pw[v[0]]), v3_sub(o->pw[v[2]], o->pw[v[0]]));
        for (int k = 0; k < 3; k++) o->nw[v[k]] = v3_add(o->nw[v[k]], c);
    }
    bool raining = T >= 0.0f && !o->dry_only;
    bool snow = r->kind == RAIN_KIND_SNOW;
    float I = fmaxf(r->intensity, 0.0f);
    float por = clampf(ob->rain.porosity, 0.0f, 1.0f);
    float kI = clampf(I / 20.0f, 0.1f, 3.0f);
    float rate_in = (snow ? 0.1f : 1.0f) * kI * (0.6f + 0.8f * por) / fmaxf(r->wet_time, 0.05f);
    float dryT = dry_time_of(s, ob) * (raining ? 1.4f : 1.0f); // the rain's humid air
    float cover_cos = cosf(clampf(r->cover_angle, 0.0f, 1.5707f));
    float cover_T = fmaxf(r->cover_time, 0.5f) / clampf(I / 2.0f, 0.25f, 4.0f);
    for (int v = 0; v < o->nv; v++) {
        vec3 n = v3_norm(o->nw[v]);
        o->nw[v] = n;
        float re = raining ? rain_map_reach(m, r, o->pw[v], n) : 0.0f;
        o->reach[v] = (uint8_t)(clampf(re, 0.0f, 1.0f) * 255.0f + 0.5f);
        vec3 vel = v3_scale(v3_sub(o->pw[v], o->pprev[v]), 1.0f / dt);
        float acc = first ? 0.0f : v3_len(v3_sub(vel, o->vprev[v])) / dt;
        o->vprev[v] = vel;
        if (o->dry_only) {
            o->wet[v] = o->snow[v] = 0.0f;
            continue;
        }
        float sp = v3_len(vel);
        float dry = dt / (dryT / (1.0f + sp / 4.0f)); // moving through the air dries faster
        float w = o->wet[v] + re * rate_in * dt - (1.0f - re) * dry;
        if (snow && o->snow[v] > 0.0f && !raining) w += 0.2f * dt / dryT; // what melts wets it a little
        o->wet[v] = clampf(w, 0.0f, 1.0f);
        if (snow) {
            float up = smooth(cover_cos - 0.08f, cover_cos + 0.08f, n.z) * (o->pw[v].z >= r->cover_height ? 1.0f : 0.0f);
            float sn = o->snow[v] + re * up * dt / cover_T - (1.0f - re) * dt / (dryT * 6.0f);
            sn -= dt * fmaxf(acc - 12.0f, 0.0f) / 30.0f; // a hard shake throws it off
            o->snow[v] = clampf(sn, 0.0f, 1.0f);
        } else {
            o->snow[v] = 0.0f;
        }
    }
    // the water running down from what is wet: the film spreads to the vertices below along the surface (a wet head
    // wets the shoulders, the sides of a wet roof get wet down to the eaves)
    if (!o->dry_only && !snow)
        for (int t = 0; t < o->ntri; t++)
            for (int e = 0; e < 3; e++) {
                uint32_t a = o->tri[t][e], b = o->tri[t][(e + 1) % 3];
                if (o->pw[a].z < o->pw[b].z) a ^= b, b ^= a, a ^= b; // a above b
                vec3 ab = v3_sub(o->pw[a], o->pw[b]);
                float l = v3_len(ab);
                if (l < 1e-6f || o->wet[a] < 0.3f) continue;
                float slope = ab.z / l; // 1: straight down
                if (slope < 0.1f) continue;
                float gap = o->wet[a] - o->wet[b];
                if (gap > 0.0f) o->wet[b] += gap * fminf(dt * 8.0f * slope / fmaxf(l / 0.1f, 1.0f), 0.5f);
            }
    // --- the drops ---
    if (!snow && !o->dry_only && r->drop_physics > 0.0f) {
        int seed = (int)fnv(1469598103934665603ull, ob->name, strlen(ob->name));
        spawn(o, s, ob, dt, frame, seed);
        float h = dt / SUBSTEPS;
        float thr_k = gl * (1.0f + 0.5f * por);
        for (int sstep = 0; sstep < SUBSTEPS; sstep++) {
            float f = (sstep + 1.0f) / SUBSTEPS; // the surface between the frames: linear
            for (int i = 0; i < o->nd;) {
                Drop* d = &o->d[i];
                const uint32_t* t = o->tri[d->tri];
                vec3 Xn = tri_point(o->pw, t, d->b1, d->b2), Xp = tri_point(o->pprev, t, d->b1, d->b2);
                vec3 vs = v3_scale(v3_sub(Xn, Xp), 1.0f / dt);
                if (sstep == 0) { // the surface's acceleration over the frame (the same for its substeps)
                    vec3 as0 = d->has_vs ? v3_scale(v3_sub(vs, d->vs), 1.0f / dt) : v3(0, 0, 0);
                    float al = v3_len(as0);
                    if (al > 150.0f) as0 = v3_scale(as0, 150.0f / al); // a jump (a cut, a teleport): not a real push
                    d->as = as0;
                    d->vs = vs, d->has_vs = 1;
                }
                vec3 as = d->as;
                vec3 n = tri_normal(o->pw, t);
                vec3 a = v3_sub(g, as); // what the drop feels on the surface: gravity and the surface's acceleration taken back
                float an = v3_dot(a, n);
                float rr = fmaxf(d->r, 1e-5f);
                bool fall = an > gl * (R_DETACH / rr) * (R_DETACH / rr); // pulled off (under a surface, a hard swing)
                vec3 at = v3_sub(a, v3_scale(n, an));
                float atl = v3_len(at), thr = thr_k * (R_PIN / rr) * (R_PIN / rr);
                vec3 target = v3(0, 0, 0);
                if (atl > thr) target = v3_scale(at, (atl - thr) / atl / (25.0f * 2e-3f / rr)); // viscous: bigger ones slide faster
                d->v = v3_add(d->v, v3_scale(v3_sub(target, d->v), 1.0f - expf(-h * 25.0f)));
                d->v = v3_sub(d->v, v3_scale(n, v3_dot(d->v, n)));
                d->run = v3_len(d->v) > 0.004f;
                vec3 ref0 = tri_point(o->ref, t, d->b1, d->b2);
                if (!d->run) d->last_ref = ref0, d->trail = 0.0f;
                bool on = !fall && walk(o, d, v3_scale(d->v, h));
                if (on && d->run) {
                    const uint32_t* t2 = o->tri[d->tri];
                    vec3 ref1 = tri_point(o->ref, t2, d->b1, d->b2);
                    d->trail += v3_len(v3_scale(d->v, h));
                    if (d->trail >= fmaxf(1.5f * d->r, 1.5e-3f)) { // a piece of its wet trail
                        if (o->nt == MAXT) memmove(o->t, o->t + 1, sizeof o->t[0] * (MAXT - 1)), o->nt--;
                        Trail* tr = &o->t[o->nt++];
                        memcpy(tr->a, &d->last_ref, sizeof tr->a), memcpy(tr->b, &ref1, sizeof tr->b);
                        tr->r = 0.45f * d->r;
                        tr->t0 = T;
                        d->last_ref = ref1, d->trail = 0.0f;
                        d->r *= 0.995f; // a little water left behind
                        // the trail wets what it runs over (less once out of the rain: it is the film's own water)
                        float re2 = (o->reach[t2[0]] + o->reach[t2[1]] + o->reach[t2[2]]) * (1.0f / 765.0f);
                        for (int k = 0; k < 3; k++) o->wet[t2[k]] = fmaxf(o->wet[t2[k]], 0.85f * re2 + 0.35f * (1.0f - re2));
                    }
                }
                // growing in the rain (the drops it gathers), drying or soaking in out of it
                float re = (o->reach[t[0]] + o->reach[t[1]] + o->reach[t[2]]) * (1.0f / 765.0f);
                // out of the rain the wet film drains into the drops hanging under a surface (they grow and drip)
                // the film draining (down a wall, gathering under a surface) feeds them too: they grow, run and drip
                float wt = fmaxf(fmaxf(o->wet[t[0]], o->wet[t[1]]), o->wet[t[2]]), down = fmaxf(-n.z, 0.0f);
                float feed = wt * wt * (2.0e-3f * down + 0.3e-3f * (1.0f - fabsf(n.z)));
                d->r += h * (re * 0.25e-3f * sqrtf(kI) + (1.0f - re) * (feed - 0.02e-3f * (1.0f + 4.0f * por)));
                if (re < 0.5f) // the film it drains is that much drier
                    for (int k = 0; k < 3; k++) o->wet[t[k]] = fmaxf(o->wet[t[k]] - h * feed * 30.0f, 0.0f);
                if (!on || d->r < R_MIN) {
                    if (!on && o->nf < MAXF && d->r >= R_MIN) { // falling off
                        Fall* fl = &o->f[o->nf++];
                        vec3 p = v3_add(tri_point(o->pw, o->tri[d->tri], d->b1, d->b2), v3_scale(n, d->r));
                        vec3 vv = v3_add(vs, d->v);
                        memcpy(fl->p, &p, sizeof fl->p), memcpy(fl->v, &vv, sizeof fl->v);
                        fl->r = d->r, fl->age = 0.0f;
                    }
                    o->d[i] = o->d[--o->nd];
                    continue;
                }
                i++;
            }
        }
        // drops meeting: one bigger drop (the volumes add up)
        for (int i = 0; i < o->nd; i++) {
            vec3 pi = tri_point(o->pw, o->tri[o->d[i].tri], o->d[i].b1, o->d[i].b2);
            for (int j = i + 1; j < o->nd;) {
                vec3 pj = tri_point(o->pw, o->tri[o->d[j].tri], o->d[j].b1, o->d[j].b2);
                float rs = 0.8f * (o->d[i].r + o->d[j].r);
                vec3 dij = v3_sub(pi, pj);
                if (v3_dot(dij, dij) < rs * rs) {
                    Drop* a = &o->d[i];
                    const Drop* b = &o->d[j];
                    float va = a->r * a->r * a->r, vb = b->r * b->r * b->r;
                    if (b->run && !a->run) { // the running one goes on
                        Drop keep = *b;
                        keep.r = a->r;
                        *a = keep;
                    }
                    a->v = v3_scale(v3_add(v3_scale(a->v, va), v3_scale(b->v, vb)), 1.0f / (va + vb));
                    a->r = cbrtf(va + vb);
                    o->d[j] = o->d[--o->nd];
                    pi = tri_point(o->pw, o->tri[a->tri], a->b1, a->b2);
                } else {
                    j++;
                }
            }
        }
    } else if (o->dry_only || snow) {
        o->nd = 0;
    }
    // the trails dry
    float life = 3.0f * (1.0f + 2.0f * por);
    int k = 0;
    for (int i = 0; i < o->nt; i++)
        if (T - o->t[i].t0 < life) o->t[k++] = o->t[i];
    o->nt = k;
    // what falls: thrown, with gravity, until it is under the rain's first surface
    k = 0;
    for (int i = 0; i < o->nf; i++) {
        Fall* fl = &o->f[i];
        vec3 p = v3(fl->p[0], fl->p[1], fl->p[2]), v = v3(fl->v[0], fl->v[1], fl->v[2]);
        v = v3_add(v, v3_scale(g, dt));
        p = v3_add(p, v3_scale(v, dt));
        fl->age += dt;
        memcpy(fl->p, &p, sizeof fl->p), memcpy(fl->v, &v, sizeof fl->v);
        if (fl->age < 2.0f && !(m && p.z < rain_map_height(m, p) - 0.05f && fl->age > 0.05f)) o->f[k++] = *fl;
    }
    o->nf = k;
    o->has_prev = true;
    o->ms = (tl_time_seconds() - t0) * 1000.0;
}

// --- The kept frames --------------------------------------------------------------------------------------------------
static size_t frame_bytes(const ObjRt* o, const Frame* f) {
    return (size_t)o->nv * 3 + sizeof(Drop) * (size_t)f->nd + sizeof(Trail) * (size_t)f->nt + sizeof(Fall) * (size_t)f->nf;
}

static size_t kept_bytes(void) {
    size_t n = 0;
    for (int s = 0; s < SCENES; s++)
        for (int i = 0; i < g_sc[s].n; i++) {
            const ObjRt* o = g_sc[s].o[i];
            for (int k = 0; k < o->frames_cap; k++)
                if (o->frames[k].used) n += frame_bytes(o, &o->frames[k]);
        }
    return n;
}

static void frame_store(ObjRt* o, int frame, float T) {
    int idx = frame - o->start;
    if (idx < 0 || idx >= MAX_FRAMES) return;
    if (idx >= o->frames_cap) {
        int cap = o->frames_cap ? o->frames_cap * 2 : 64;
        while (cap <= idx) cap *= 2;
        if (cap > MAX_FRAMES) cap = MAX_FRAMES;
        Frame* nf = realloc(o->frames, sizeof *nf * (size_t)cap);
        if (!nf) return;
        memset(nf + o->frames_cap, 0, sizeof *nf * (size_t)(cap - o->frames_cap));
        o->frames = nf;
        o->frames_cap = cap;
    }
    Frame* f = &o->frames[idx];
    if (!f->vw) f->vw = malloc((size_t)o->nv * 3 + 1);
    free(f->d), free(f->t), free(f->f);
    f->d = o->nd ? malloc(sizeof(Drop) * (size_t)o->nd) : NULL;
    f->t = o->nt ? malloc(sizeof(Trail) * (size_t)o->nt) : NULL;
    f->f = o->nf ? malloc(sizeof(Fall) * (size_t)o->nf) : NULL;
    if (!f->vw || (o->nd && !f->d) || (o->nt && !f->t) || (o->nf && !f->f)) {
        f->used = false;
        return;
    }
    for (int v = 0; v < o->nv; v++) {
        f->vw[v * 3] = (uint8_t)(o->wet[v] * 255.0f + 0.5f);
        f->vw[v * 3 + 1] = (uint8_t)(o->snow[v] * 255.0f + 0.5f);
        f->vw[v * 3 + 2] = o->reach[v];
    }
    if (o->nd) memcpy(f->d, o->d, sizeof(Drop) * (size_t)o->nd);
    if (o->nt) memcpy(f->t, o->t, sizeof(Trail) * (size_t)o->nt);
    if (o->nf) memcpy(f->f, o->f, sizeof(Fall) * (size_t)o->nf);
    f->nd = o->nd, f->nt = o->nt, f->nf = o->nf;
    f->T = T;
    f->used = true;
    // over the budget: the oldest kept frames of this object go (going back there simulates from the start again)
    if (kept_bytes() > MEM_BUDGET)
        for (int k = 0; k < idx; k++)
            if (o->frames[k].used) {
                o->frames[k].used = false;
                free(o->frames[k].vw), free(o->frames[k].d), free(o->frames[k].t), free(o->frames[k].f);
                memset(&o->frames[k], 0, sizeof o->frames[k]);
                break;
            }
}

static const Frame* frame_at(const ObjRt* o, int frame) {
    int idx = frame - o->start;
    if (o->last == INT_MIN || frame > o->last || idx < 0 || idx >= o->frames_cap || !o->frames[idx].used) return NULL;
    return &o->frames[idx];
}

static int start_frame(const Scene* s) { return (int)ceilf(s->rain.start_frame); }

// --- The SimType ------------------------------------------------------------------------------------------------------
static ObjRt* obj_find(SceneRt* sc, const char* name) {
    for (int i = 0; i < sc->n; i++)
        if (strcmp(sc->o[i]->name, name) == 0) return sc->o[i];
    return NULL;
}

static bool sync_objects(Scene* s, SceneRt* sc) {
    bool changed = false;
    for (int i = 0; i < sc->n; i++) sc->o[i]->used = false;
    for (int i = 0; i < s->object_count; i++) {
        if (!wanted(s, i)) continue;
        ObjRt* o = obj_find(sc, s->objects[i].name);
        if (!o) {
            if (sc->n >= RAIN_OBJ_MAX) continue;
            if (sc->n == sc->cap) {
                int cap = sc->cap ? sc->cap * 2 : 8;
                ObjRt** n = realloc(sc->o, sizeof *n * (size_t)cap);
                if (!n) continue;
                sc->o = n;
                sc->cap = cap;
            }
            o = calloc(1, sizeof *o);
            if (!o) continue;
            snprintf(o->name, sizeof o->name, "%s", s->objects[i].name);
            o->last = INT_MIN;
            sc->o[sc->n++] = o;
            changed = true;
        }
        o->object = i;
        o->used = true;
    }
    for (int i = 0; i < sc->n;) {
        if (!sc->o[i]->used) {
            obj_free(sc->o[i]);
            memmove(sc->o + i, sc->o + i + 1, sizeof sc->o[0] * (size_t)(sc->n - i - 1));
            sc->n--;
            changed = true;
        } else {
            i++;
        }
    }
    return changed;
}

static void touch(Scene* s, SceneRt* sc) {
    sc->revision = ++g_rev;
    rain_map_touch(s);
}

static void evaluate_cb(Scene* s) {
    SceneRt* sc = sc_of(s, false);
    if (!s->rain.enabled || !s->rain.own_wet) {
        if (sc && sc->n) {
            sc_clear(sc);
            rain_map_touch(s);
        }
        return;
    }
    if (!sc) sc = sc_of(s, true);
    if (!sc) return;
    bool changed = sync_objects(s, sc);
    if (!sc->n) {
        if (changed) touch(s, sc);
        return;
    }
    // the moving objects' layer of this frame (the app never waits for a full build on the worker; the tests do)
    const RainMap* m = sim_deferred() ? rain_map_get_live(s) : rain_map_get(s);
    int frame = s->frame_current, fs = start_frame(s);
    float fps = s->fps > 0.0f ? s->fps : 24.0f, dt = 1.0f / fps;
    for (int i = 0; i < sc->n; i++) {
        ObjRt* o = sc->o[i];
        const Object* ob = &s->objects[o->object];
        const Mesh* me = object_eval_mesh(s, ob);
        if (!me || !me->vert_count) {
            if (o->view) changed = true;
            o->view = NULL;
            continue;
        }
        const Mesh* base = ob->mesh >= 0 ? &s->meshes[ob->mesh] : NULL;
        uint64_t key = obj_key(s, ob, me);
        if (key != o->key || !o->tri) {
            state_free(o);
            if (!topo_build(o, me, base)) {
                state_free(o);
                continue;
            }
            o->key = key;
            o->start = fs;
            changed = true;
        }
        o->eval = me, o->base = base;
        o->dry_only = ob->rain.mode == OBJ_RAIN_DRY;
        if (o->ref_own == false && base && base->co != o->ref) o->ref = base->co; // the base mesh's array moved
        const Frame* was = o->view;
        if (frame < fs) {
            o->view = NULL;
        } else if (frame_at(o, frame)) {
            o->view = frame_at(o, frame);
        } else if (!sim_interactive() && (frame == fs ? o->last == INT_MIN || o->last >= fs : frame == o->last + 1)) {
            if (frame == fs && o->last != INT_MIN) { // from the start again (the kept frames stay valid)
                o->nd = o->nt = o->nf = 0;
                memset(o->wet, 0, sizeof(float) * (size_t)o->nv);
                memset(o->snow, 0, sizeof(float) * (size_t)o->nv);
                o->has_prev = false;
            }
            float T = (float)(frame - s->rain.start_frame) / fps;
            obj_step(o, s, ob, me, m, frame, dt, T);
            o->last = frame;
            frame_store(o, frame, T);
            o->view = frame_at(o, frame);
        } else {
            // a gap (catch_up steps the frames between): the last frame it has meanwhile
            o->view = o->last != INT_MIN ? frame_at(o, o->last) : NULL;
        }
        if (o->view != was) changed = true;
    }
    if (changed) touch(s, sc);
}

static int pending_cb(Scene* s, int frame) {
    SceneRt* sc = sc_of(s, false);
    if (!s->rain.enabled || !s->rain.own_wet) return INT_MAX;
    int fs = start_frame(s);
    if (frame < fs) return INT_MAX;
    if (!sc || sc->n == 0) {
        for (int i = 0; i < s->object_count; i++)
            if (wanted(s, i)) return frame > fs ? fs : INT_MAX;
        return INT_MAX;
    }
    int from = INT_MAX;
    for (int i = 0; i < sc->n; i++) {
        const ObjRt* o = sc->o[i];
        if (frame_at(o, frame)) continue;
        int f = o->last == INT_MIN || o->last < fs ? fs : o->last + 1;
        if (f < frame && f < from) from = f;
    }
    return from;
}

static void eval_at(Scene* s, int f) {
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

static int catch_up_cb(Scene* s, int frame) {
    SceneRt* sc = sc_of(s, true);
    if (!sc || sc->busy) return 0;
    int from = pending_cb(s, frame);
    if (from == INT_MAX || from >= frame) return 0;
    sc->busy = true;
    int n = 0;
    for (int k = from; k < frame; k++, n++) eval_at(s, k);
    sc->busy = false;
    s->frame_current = frame;
    return n;
}

static int count_cb(const Scene* s) {
    SceneRt* sc = sc_of(s, false);
    return sc ? sc->n : 0;
}
static void instance_cb(const Scene* s, int i, char* name, int cap, int* object) {
    SceneRt* sc = sc_of(s, false);
    const ObjRt* o = sc && i >= 0 && i < sc->n ? sc->o[i] : NULL;
    *object = o ? o->object : -1;
    snprintf(name, (size_t)cap, "%s", o ? o->name : "?");
}
static void reset_cb(Scene* s, int i) {
    SceneRt* sc = sc_of(s, false);
    if (!sc) return;
    for (int k = 0; k < sc->n; k++)
        if (i < 0 || k == i) state_free(sc->o[k]);
    touch(s, sc);
}
static int frames_cb(const Scene* s, int i, int start, int count, uint8_t* out) {
    SceneRt* sc = sc_of(s, false);
    const ObjRt* o = sc && i >= 0 && i < sc->n ? sc->o[i] : NULL;
    for (int k = 0; k < count; k++) out[k] = o && frame_at(o, start + k) ? SIM_FRAME_CACHED : SIM_FRAME_NONE;
    return count;
}
static void stats_cb(const Scene* s, int i, SimStats* out) {
    memset(out, 0, sizeof *out);
    SceneRt* sc = sc_of(s, false);
    const ObjRt* o = sc && i >= 0 && i < sc->n ? sc->o[i] : NULL;
    if (!o) return;
    out->elements = o->nv;
    for (int k = 0; k < o->frames_cap; k++)
        if (o->frames[k].used) out->frames_cached++, out->memory += frame_bytes(o, &o->frames[k]);
    out->ms_step = o->ms;
    snprintf(out->info, sizeof out->info, "%d %s, %d %s", o->nd, TR("gotas"), o->nf, TR("caindo"));
}
static void scene_freed_cb(Scene* s) {
    SceneRt* sc = sc_of(s, false);
    if (sc) sc_clear(sc);
}

void rain_obj_register(void) {
    SimType t = { 0 };
    t.id = "RAIN";
    t.name = N_("Chuva nos objetos que se movem");
    t.icon = ICON_RAIN_DROP;
    t.stage = SIM_STAGE_FIELDS;
    t.order = 90;
    t.count = count_cb;
    t.instance = instance_cb;
    t.evaluate = evaluate_cb;
    t.catch_up = catch_up_cb;
    t.reset = reset_cb;
    t.frame_states = frames_cb;
    t.stats = stats_cb;
    t.scene_freed = scene_freed_cb;
    t.pending = pending_cb;
    sim_type_register(&t);
}

// --- The block --------------------------------------------------------------------------------------------------------
static int obj_floats(const ObjRt* o) { return o->nv + MAXB * RAIN_BLOB_WORDS + (NBUCKETS + 1) + MAXI; }

int rain_obj_floats(const Scene* s) {
    SceneRt* sc = sc_of(s, false);
    if (!sc || !sc->n || !s->rain.enabled) return 0;
    int n = 1 + sc->n * RAIN_OBJ_REC;
    for (int i = 0; i < sc->n; i++) n += obj_floats(sc->o[i]);
    return n;
}

uint64_t rain_obj_structure_key(const Scene* s) {
    SceneRt* sc = sc_of(s, false);
    uint64_t h = 1469598103934665603ull;
    if (!sc) return h;
    for (int i = 0; i < sc->n; i++) {
        h = fnv(h, sc->o[i]->name, strlen(sc->o[i]->name));
        h = fnv(h, &sc->o[i]->nv, sizeof sc->o[i]->nv);
        h = fnv(h, &sc->o[i]->ref_own, sizeof sc->o[i]->ref_own);
    }
    return h;
}

int rain_obj_revision(const Scene* s) {
    SceneRt* sc = sc_of(s, false);
    return sc ? sc->revision : 0;
}

static uint32_t cell_hash(int x, int y, int z) {
    return (((uint32_t)x * 73856093u) ^ ((uint32_t)y * 19349663u) ^ ((uint32_t)z * 83492791u)) & (NBUCKETS - 1);
}

void rain_obj_write(const Scene* s, float* f, int at) {
    SceneRt* sc = sc_of(s, false);
    if (!sc || !sc->n) return;
    put_int(f, (size_t)at, sc->n);
    int off = at + 1 + sc->n * RAIN_OBJ_REC;
    for (int i = 0; i < sc->n; i++) {
        const ObjRt* o = sc->o[i];
        float* rec = f + at + 1 + i * RAIN_OBJ_REC;
        int verts = off, blobs = verts + o->nv, grid = blobs + MAXB * RAIN_BLOB_WORDS;
        off += obj_floats(o);
        put_int(rec, ROBJ_VERTS, verts);
        put_int(rec, ROBJ_NV, o->nv);
        put_int(rec, ROBJ_BLOBS, blobs);
        put_int(rec, ROBJ_GRID, grid);
        put_int(rec, ROBJ_NBUCKETS, NBUCKETS);
        float scale = o->scale > 0.0f ? o->scale : 1.0f;
        rec[ROBJ_SCALE] = scale;
        const Frame* fr = o->view;
        for (int v = 0; v < o->nv; v++)
            put_uint(f, (size_t)verts + v, fr ? (uint32_t)fr->vw[v * 3] | (uint32_t)fr->vw[v * 3 + 1] << 8 | (uint32_t)fr->vw[v * 3 + 2] << 16 : 0u);
        // the blobs: the drops (a running one stretched back along its way), then the trails, fading as they dry
        int nb = 0;
        float rmax = 0.0f;
        float* B = f + blobs;
        float por = o->object >= 0 && o->object < s->object_count ? clampf(s->objects[o->object].rain.porosity, 0.0f, 1.0f) : 0.3f;
        float life = 3.0f * (1.0f + 2.0f * por);
        for (int k = 0; fr && k < fr->nd && nb < MAXB; k++) {
            const Drop* d = &fr->d[k];
            if (d->tri < 0 || d->tri >= o->ntri) continue;
            const uint32_t* t = o->tri[d->tri];
            vec3 a = tri_point(o->ref, t, d->b1, d->b2), b = a;
            float rr = d->r / scale;
            if (d->run) {
                vec3 dr = tri_carry(o->pw, o->ref, t, d->v);
                float l = v3_len(dr);
                if (l > 1e-9f) b = v3_sub(a, v3_scale(dr, fminf(1.2f * rr, l * 0.08f / scale) / l));
                rr *= 0.85f;
            }
            float* q = B + nb++ * RAIN_BLOB_WORDS;
            q[0] = a.x, q[1] = a.y, q[2] = a.z, q[3] = rr, q[4] = b.x, q[5] = b.y, q[6] = b.z, q[7] = 1.0f;
            rmax = fmaxf(rmax, rr + v3_len(v3_sub(a, b)));
        }
        for (int k = 0; fr && k < fr->nt && nb < MAXB; k++) {
            const Trail* tr = &fr->t[k];
            float age = clampf((fr->T - tr->t0) / life, 0.0f, 1.0f);
            float* q = B + nb++ * RAIN_BLOB_WORDS;
            float rr = tr->r / scale * (1.0f - 0.5f * age);
            q[0] = tr->a[0], q[1] = tr->a[1], q[2] = tr->a[2], q[3] = rr, q[4] = tr->b[0], q[5] = tr->b[1], q[6] = tr->b[2];
            q[7] = -0.35f * (1.0f - age);
            vec3 ab = v3(tr->b[0] - tr->a[0], tr->b[1] - tr->a[1], tr->b[2] - tr->a[2]);
            rmax = fmaxf(rmax, rr + v3_len(ab));
        }
        put_int(rec, ROBJ_NBLOBS, nb);
        // the grid: every blob in the cells its box touches
        float cell = fmaxf(rmax * 1.05f, 1e-6f);
        rec[ROBJ_CELL] = cell;
        uint32_t* start = (uint32_t*)(f + grid);
        uint32_t* items = start + NBUCKETS + 1;
        memset(start, 0, sizeof(uint32_t) * (NBUCKETS + 1));
        for (int pass = 0; pass < 2; pass++) {
            if (pass == 1) {
                for (int k = 0; k < NBUCKETS; k++) start[k + 1] += start[k];
                if (start[NBUCKETS] > MAXI) { // too many: the last ones are left out
                    for (int k = 0; k <= NBUCKETS; k++) start[k] = start[k] > MAXI ? MAXI : start[k];
                }
            }
            uint32_t fill[NBUCKETS];
            if (pass == 1) memset(fill, 0, sizeof fill);
            for (int k = 0; k < nb; k++) {
                const float* q = B + k * RAIN_BLOB_WORDS;
                int c0[3], c1[3];
                for (int ax = 0; ax < 3; ax++) {
                    float lo = fminf(q[ax], q[4 + ax]) - q[3], hi = fmaxf(q[ax], q[4 + ax]) + q[3];
                    c0[ax] = (int)floorf(lo / cell), c1[ax] = (int)floorf(hi / cell);
                    if (c1[ax] > c0[ax] + 2) c1[ax] = c0[ax] + 2;
                }
                for (int z = c0[2]; z <= c1[2]; z++)
                    for (int y = c0[1]; y <= c1[1]; y++)
                        for (int x = c0[0]; x <= c1[0]; x++) {
                            uint32_t bk = cell_hash(x, y, z);
                            if (pass == 0) start[bk + 1]++;
                            else if (start[bk] + fill[bk] < start[bk + 1]) items[start[bk] + fill[bk]++] = (uint32_t)k;
                        }
            }
        }
    }
}

// --- The attribute ----------------------------------------------------------------------------------------------------
static const ObjRt* obj_of_mesh(const Mesh* eval, int* slot) {
    for (int s = 0; s < SCENES; s++)
        for (int i = 0; i < g_sc[s].n; i++)
            if (g_sc[s].o[i]->eval == eval && g_sc[s].o[i]->nv == (int)eval->vert_count && g_sc[s].o[i]->ref) {
                if (slot) *slot = i;
                return g_sc[s].o[i];
            }
    return NULL;
}

bool rain_obj_mesh(const Mesh* eval) { return eval && obj_of_mesh(eval, NULL) != NULL; }

bool rain_obj_corner(const Mesh* eval, uint32_t vertex, float out[4]) {
    int slot = 0;
    const ObjRt* o = eval ? obj_of_mesh(eval, &slot) : NULL;
    if (!o || vertex >= (uint32_t)o->nv) return false;
    out[0] = o->ref[vertex].x, out[1] = o->ref[vertex].y, out[2] = o->ref[vertex].z;
    put_uint(out, 3, (uint32_t)(slot + 1) << 24 | vertex);
    return true;
}

// --- Queries ----------------------------------------------------------------------------------------------------------
int rain_obj_info(const Scene* s, RainObjInfo* out, int cap) {
    SceneRt* sc = sc_of(s, false);
    int n = 0;
    for (int i = 0; sc && i < sc->n && n < cap; i++) {
        const ObjRt* o = sc->o[i];
        RainObjInfo* r = &out[n++];
        memset(r, 0, sizeof *r);
        r->object = o->object, r->verts = o->nv, r->ms = o->ms;
        const Frame* f = o->view;
        if (f) {
            r->drops = f->nd, r->trails = f->nt, r->falling = f->nf;
            for (int k = 0; k < f->nd; k++) r->running += f->d[k].run;
            double ws = 0, ss = 0;
            for (int v = 0; v < o->nv; v++) {
                float w = f->vw[v * 3] / 255.0f;
                ws += w, ss += f->vw[v * 3 + 1] / 255.0f;
                r->wet_max = fmaxf(r->wet_max, w);
            }
            if (o->nv) r->wet_avg = (float)(ws / o->nv), r->snow_avg = (float)(ss / o->nv);
        }
        for (int k = 0; k < o->frames_cap; k++) r->frames += o->frames[k].used;
    }
    return n;
}

static const ObjRt* obj_of(const Scene* s, int object) {
    SceneRt* sc = sc_of(s, false);
    for (int i = 0; sc && i < sc->n; i++)
        if (sc->o[i]->object == object) return sc->o[i];
    return NULL;
}

static float* g_tmp;
static int g_tmp_n;
static const float* channel(const Scene* s, int object, int ch, int* count) {
    const ObjRt* o = obj_of(s, object);
    *count = 0;
    if (!o) return NULL;
    if (g_tmp_n < o->nv) {
        float* n = realloc(g_tmp, sizeof(float) * (size_t)o->nv);
        if (!n) return NULL;
        g_tmp = n, g_tmp_n = o->nv;
    }
    for (int v = 0; v < o->nv; v++) g_tmp[v] = o->view ? o->view->vw[v * 3 + ch] / 255.0f : 0.0f;
    *count = o->nv;
    return g_tmp;
}
const float* rain_obj_wetness(const Scene* s, int object, int* count) { return channel(s, object, 0, count); }
const float* rain_obj_snow(const Scene* s, int object, int* count) { return channel(s, object, 1, count); }

int rain_obj_drops(const Scene* s, int object, RainObjDrop* out, int cap) {
    const ObjRt* o = obj_of(s, object);
    if (!o || !o->view) return 0;
    int n = 0;
    for (int k = 0; k < o->view->nd && n < cap; k++) {
        const Drop* d = &o->view->d[k];
        vec3 p = tri_point(o->pw, o->tri[d->tri], d->b1, d->b2);
        out[n].pos[0] = p.x, out[n].pos[1] = p.y, out[n].pos[2] = p.z;
        out[n].r = d->r;
        out[n].vel[0] = d->v.x, out[n].vel[1] = d->v.y, out[n].vel[2] = d->v.z;
        out[n].running = d->run;
        n++;
    }
    return n;
}

static float* g_fall;
static int g_fall_cap;
int rain_obj_falling(const Scene* s, const float** out) {
    SceneRt* sc = sc_of(s, false);
    *out = NULL;
    int n = 0;
    for (int i = 0; sc && i < sc->n; i++) n += sc->o[i]->view ? sc->o[i]->view->nf : 0;
    if (!n) return 0;
    if (g_fall_cap < n) {
        float* nf = realloc(g_fall, sizeof(float) * 8 * (size_t)n);
        if (!nf) return 0;
        g_fall = nf, g_fall_cap = n;
    }
    int k = 0;
    for (int i = 0; i < sc->n; i++) {
        const Frame* f = sc->o[i]->view;
        for (int j = 0; f && j < f->nf; j++, k++) memcpy(g_fall + k * 8, &f->f[j], sizeof(float) * 8);
    }
    *out = g_fall;
    return k;
}

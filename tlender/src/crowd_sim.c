// Crowds: the simulation (crowd.h). Each Crowd Simulation node of the scene's crowd tree is a crowd: its agents are
// spread at the start frame and stepped frame by frame (steering toward a direction, a target or along a path,
// predictive avoidance between agents, repellers, rays against the walls, kept on the ground), each agent's anim graph
// stepped with it (its root motion carries the agent), every frame cached. Registered as the simulation type "CROWD"
// (sim.h): the timeline plays and jumps through it, Bake fills the range.
#include "nla.h"
#include "crowd_hazard.h"
#include "crowd_internal.h"

#include <limits.h>
#include <stddef.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "animgraph.h"
#include "collection.h"
#include "curve.h"
#include "i18n.h"
#include "mesh.h"
#include "platform.h"
#include "scene.h"
#include "sim.h"
#include "tasks.h"

#define MAX_CROWDS 16

static uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

static float wrap_pi(float a) {
    while (a > TL_PI) a -= 2.0f * TL_PI;
    while (a < -TL_PI) a += 2.0f * TL_PI;
    return a;
}

// ======================================================================================================================
// Runtime
// ======================================================================================================================

typedef struct Agent {
    vec3 p;
    float h, s;        // heading (radians about +Z, 0: +X) and forward speed (m/s)
    float pref;        // preferred speed
    float panic;       // S28a: seconds it still runs from a danger (0: calm)
    float vd[2];       // the wanted velocity, smoothed (what the heading and the speed follow)
    float w;           // turn rate (rad/s), smoothed
    float scale;
    float lane;        // a path's lane (m to the left)
    float path_t;      // arc length along the path
    float tilt[2];
    uint32_t seed;
    uint16_t type, flags;
    uint8_t goal;      // its navigation goal
    int16_t foot[2], foot_n[2][2]; // the ground under its feet (CrowdAgentFrame)
    CrowdAnimState anim;
    CrowdPose pose;
} Agent;

// the side it takes around a repeller / along a wall, once chosen
enum { AGF_RUNNER = 1, AGF_ARRIVED = 2, AGF_SIDE_SET = 4, AGF_SIDE_LEFT = 8, AGF_WALL_SET = 16, AGF_WALL_LEFT = 32,
       AGF_FLEE = 64 }; // S28a: running from a danger

typedef struct CType {
    CrowdTypeCache cache;
    CrowdGraphPlan* plan;
    int actions[CROWD_MAX_CLIPS];
    int nact;
    uint64_t want;     // the key its cache must have
} CType;

typedef struct Repel {
    vec3 c, ax, ay;    // center and the box's horizontal axes (unit)
    float hx, hy, r;   // half extents (box) or radius (sphere)
} Repel;

// An animated object among the walls (relatório #76: the crowd ignored a moving object): not in the walls' triangles
// (they are built once), a circle on the ground with its velocity, read every frame and avoided by ORCA (predicted over
// the horizon: the agents go round it, slow down or wait until it has passed).
#define CROWD_MAX_MOVERS 32
typedef struct Mover {
    int object;
    vec3 c, v;         // center (ground plane) and velocity (m/s)
    float r, z0, z1;   // footprint radius, height span
    bool seen;         // c holds a former frame (else v is 0)
} Mover;

typedef struct Crowd {
    bool used;
    CrowdDesc d;
    uint64_t key, look;   // the simulation's key, the colors'
    uint32_t look_rev;    // bumped when the colors change (the Rendered viewport restarts)
    CType types[CROWD_MAX_TYPES];
    Agent* a;
    Agent* next;
    int n, cap;
    int sim_frame;     // the last frame simulated (d.start - 1: none)
    CrowdAgentFrame** frames; // d.end - d.start + 1, NULL: not simulated
    int nframes;
    bool baked;
    CrowdBvh ground, walls;
    CrowdNav* nav;      // the navmesh and its flow fields (a Navmesh node), NULL
    // S28a: the dangers read from the simulations (a Flee danger node), NULL; the navmesh's cost follows them
    CrowdHazard* hz;
    float hz_box[4];         // the box the grid was made for (lo x, lo y, hi x, hi y)
    unsigned hz_cost_serial; // the hazard's serial the navmesh's cost was made for
    int hz_cost_frame;       // ...and the frame (the fields are made again a few times a second at most)
    int fleeing;             // agents running away in the last simulated frame
    uint32_t* tints;    // n x CROWD_MAX_TINTS: each agent's colors (crowd_agent_tints)
    bool from_disk;     // baked into files: the frames are read from them (crowd_cache.c)
    bool disk_tried;    // its files looked for (once per change)
    char disk_dir[1024];
    CrowdDebugVert *dbg_tris, *dbg_lines; // the navmesh drawn (crowd_nav_debug)
    int dbg_ntris, dbg_nlines;
    bool dbg_flow;
    vec3* path;
    float* path_len;   // cumulative arc length
    int path_n;
    bool path_cyclic;
    Repel rep[CROWD_MAX_REPELLERS];
    Mover mov[CROWD_MAX_MOVERS];
    int nmov;
    vec3 target;
    // the spatial hash of the agents (rebuilt every step)
    int* cell_start;
    int* sorted;
    int* cell_of;
    int table;
    float cell;
    // shown now
    int shown_frame;
    const CrowdAgentFrame* shown;
    int shown_n;
    double ms_step, ms_poses;
    float fps;
} Crowd;

typedef struct CrowdScene {
    const Scene* s;
    Crowd c[MAX_CROWDS];
    int count;
    uint64_t tree_hash;
} CrowdScene;

static CrowdScene g_rt[8];

static CrowdScene* rt_get(const Scene* s, bool make) {
    for (int i = 0; i < 8; i++)
        if (g_rt[i].s == s) return &g_rt[i];
    if (!make) return NULL;
    for (int i = 0; i < 8; i++)
        if (!g_rt[i].s) {
            memset(&g_rt[i], 0, sizeof g_rt[i]);
            g_rt[i].s = s;
            return &g_rt[i];
        }
    return NULL;
}

static void frames_free(Crowd* c) {
    for (int i = 0; i < c->nframes; i++) free(c->frames[i]);
    free(c->frames);
    c->frames = NULL;
    c->nframes = 0;
    c->shown = NULL;
    c->shown_n = 0;
    c->shown_frame = INT_MIN;
}

static void crowd_clear(Crowd* c) {
    frames_free(c);
    for (int k = 0; k < CROWD_MAX_TYPES; k++) {
        crowd_type_free(&c->types[k].cache);
        crowd_graph_plan_free(c->types[k].plan);
    }
    free(c->a);
    free(c->next);
    crowd_bvh_free(&c->ground);
    crowd_bvh_free(&c->walls);
    free(c->path);
    free(c->path_len);
    free(c->cell_start);
    free(c->sorted);
    free(c->cell_of);
    crowd_nav_free(c->nav);
    crowd_hazard_free(c->hz);
    free(c->tints);
    free(c->dbg_tris);
    free(c->dbg_lines);
    memset(c, 0, sizeof *c);
}

void crowd_runtime_reset(const Scene* s) {
    CrowdScene* r = rt_get(s, false);
    if (!r) return;
    for (int i = 0; i < MAX_CROWDS; i++) crowd_clear(&r->c[i]);
    memset(r, 0, sizeof *r);
}

// --- What a crowd depends on --------------------------------------------------------------------------------------

static bool object_animated(const Scene* s, int o) {
    for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++)
        if (s->objects[o].layer_action[l] >= 0 && scene_action_c(s, s->objects[o].layer_action[l])) return true;
    if (nla_object_has(s, o)) return true; // animated by NLA strips
    return s->objects[o].parent >= 0; // a child moves with its parent (a target carried by something)
}

// It or an ancestor plays an action: it moves through the shot (a door, a car, a swinging log), not a still wall.
static bool object_moves(const Scene* s, int o) {
    for (int g = 0; o >= 0 && o < s->object_count && g < s->object_count; o = s->objects[o].parent, g++) {
        for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++)
            if (s->objects[o].layer_action[l] >= 0 && scene_action_c(s, s->objects[o].layer_action[l])) return true;
        if (nla_object_has(s, o)) return true; // animated by NLA strips
    }
    return false;
}

// An object the simulation reads: its place and shape, unless it is animated (read frame by frame as it plays).
static uint64_t object_hash(uint64_t h, const Scene* s, int o) {
    h = fnv(h, &o, sizeof o);
    if (o < 0 || o >= s->object_count || object_animated(s, o)) return h;
    const Object* ob = &s->objects[o];
    mat4 W = object_matrix(ob);
    h = fnv(h, W.m, sizeof W.m);
    if (ob->mesh >= 0 && ob->mesh < s->mesh_cap) h = fnv(h, &s->meshes[ob->mesh].revision, sizeof(uint32_t));
    if (ob->type == OBJ_CURVE) h = fnv(h, &ob->curve_key, sizeof ob->curve_key);
    return h;
}

// The wall objects: the collection's meshes, or every visible mesh but the ground, the agents and the repellers.
static int wall_objects(const Scene* s, const CrowdDesc* d, int* out, int cap) {
    int n = 0;
    if (d->wall_coll[0]) {
        int c = scene_coll_find(s, d->wall_coll);
        int* tmp = c >= 0 ? malloc(sizeof(int) * (size_t)(s->object_count + 1)) : NULL;
        int k = tmp ? scene_coll_objects(s, c, true, tmp, s->object_count + 1) : 0;
        for (int i = 0; i < k && n < cap; i++)
            if (s->objects[tmp[i]].type == OBJ_MESH && s->objects[tmp[i]].mesh >= 0) out[n++] = tmp[i];
        free(tmp);
        return n;
    }
    for (int i = 0; i < s->object_count && n < cap; i++) {
        const Object* o = &s->objects[i];
        if (o->type != OBJ_MESH || o->mesh < 0 || !o->visible || i == d->ground || i == d->dist_object || i == d->move_object) continue;
        bool skip = false;
        for (int k = 0; k < d->type_count && !skip; k++) {
            int t = d->types[k].object;
            skip = t == i || (t >= 0 && (o->parent == t || object_deform_armature(s, o) == t));
            for (int p = o->parent; !skip && p >= 0 && p < s->object_count; p = s->objects[p].parent) skip = p == t;
        }
        for (int k = 0; k < d->repel_count && !skip; k++) skip = d->repel[k].object == i;
        if (!skip) out[n++] = i;
    }
    return n;
}

static void type_actions(const Scene* s, const CrowdTypeDesc* ty, CType* ct) {
    ct->nact = ty->graph >= 0 ? crowd_graph_actions(s, ty->graph, ct->actions, CROWD_MAX_CLIPS) : 0;
}

// What the agents look like (their colors): changes only the tints, not the simulation.
static uint64_t look_key(const CrowdDesc* d) {
    uint64_t h = 1469598103934665603ull;
    for (int k = 0; k < d->type_count; k++) {
        const CrowdTypeDesc* t = &d->types[k];
        h = fnv(h, &t->color_var, sizeof t->color_var);
        h = fnv(h, &t->hue_var, sizeof t->hue_var);
        h = fnv(h, &t->mv_count, sizeof t->mv_count);
        h = fnv(h, t->mv, sizeof t->mv[0] * (size_t)t->mv_count);
    }
    return h;
}

static uint64_t crowd_key(const Scene* s, const CrowdDesc* d, Crowd* c) {
    CrowdDesc* sim = malloc(sizeof *sim); // the settings the simulation reads: not the display ones nor the colors
    if (!sim) return 0;
    memcpy(sim, d, sizeof *sim);
    for (int k = 0; k < CROWD_MAX_TYPES; k++) {
        sim->types[k].color_var = sim->types[k].hue_var = 0.0f;
        sim->types[k].mv_count = 0;
        memset(sim->types[k].mv, 0, sizeof sim->types[k].mv);
    }
    uint64_t h = fnv(1469598103934665603ull, sim, offsetof(CrowdDesc, warning));
    free(sim);
    float fps = crowd_fps(s);
    h = fnv(h, &fps, sizeof fps);
    h = object_hash(h, s, d->ground);
    h = object_hash(h, s, d->dist_object);
    h = object_hash(h, s, d->move_object);
    for (int k = 0; k < d->repel_count; k++) h = object_hash(h, s, d->repel[k].object);
    for (int k = 0; k < d->goal_count; k++) h = object_hash(h, s, d->goals[k].object);
    for (int k = 0; k < d->region_count; k++) h = object_hash(h, s, d->regions[k].object);
    if (d->has_walls || d->has_nav) {
        int* w = malloc(sizeof(int) * (size_t)(s->object_count + 1));
        int n = w ? wall_objects(s, d, w, s->object_count + 1) : 0;
        for (int i = 0; i < n; i++) h = object_hash(h, s, w[i]);
        free(w);
    }
    for (int k = 0; k < d->type_count; k++) {
        CType* ct = &c->types[k];
        type_actions(s, &d->types[k], ct);
        ct->want = crowd_type_key(s, &d->types[k], ct->actions, ct->nact);
        h = fnv(h, &ct->want, sizeof ct->want);
        const AnimGraph* g = d->types[k].graph >= 0 ? scene_graph((Scene*)s, d->types[k].graph) : NULL;
        if (g) {
            h = fnv(h, g->nodes, sizeof g->nodes[0] * (size_t)g->node_count);
            h = fnv(h, g->links, sizeof g->links[0] * (size_t)g->link_count);
            h = fnv(h, g->params, sizeof g->params[0] * (size_t)g->param_count);
            for (int m = 0; m < AG_MAX_SM; m++)
                if (g->sms[m].used) h = fnv(h, g->sms[m].trans, sizeof g->sms[m].trans[0] * (size_t)g->sms[m].trans_count);
        }
    }
    return h;
}

static bool ensure_type(Scene* s, Crowd* c, int k) {
    CType* ct = &c->types[k];
    const CrowdTypeDesc* ty = &c->d.types[k];
    if (ty->object < 0) return false;
    if (!ct->cache.valid || ct->cache.key != ct->want) {
        double t0 = tl_time_seconds();
        crowd_graph_plan_free(ct->plan);
        ct->plan = NULL;
        if (!crowd_type_build(s, ty, ct->actions, ct->nact, &ct->cache)) return false;
        c->ms_poses += (tl_time_seconds() - t0) * 1e3;
    }
    if (ty->graph >= 0 && !crowd_graph_plan_valid(ct->plan, s, ty->graph, &ct->cache)) {
        crowd_graph_plan_free(ct->plan);
        ct->plan = crowd_graph_plan(s, ty->graph, &ct->cache);
    }
    return ct->cache.valid;
}

// --- The world the agents move in ----------------------------------------------------------------------------------

static void curve_polyline(const Scene* s, int o, vec3** pts, float** len, int* n, bool* cyclic) {
    *pts = NULL;
    *len = NULL;
    *n = 0;
    *cyclic = false;
    if (o < 0 || o >= s->object_count) return;
    const Object* ob = &s->objects[o];
    mat4 W = object_matrix(ob);
    int cap = 0;
    vec3* p = NULL;
    const Curve* cu = ob->type == OBJ_CURVE ? object_curve_c(s, ob) : NULL;
    if (cu && cu->spline_count > 0) {
        cap = spline_eval_points(&cu->splines[0], cu->resolu > 0 ? cu->resolu : 12, NULL, 0, cyclic);
        if (cap > 1 && (p = malloc(sizeof *p * (size_t)cap))) cap = spline_eval_points(&cu->splines[0], cu->resolu > 0 ? cu->resolu : 12, p, cap, cyclic);
    } else if (ob->type == OBJ_MESH && ob->mesh >= 0) { // a mesh: its vertices in order (an edge line)
        const Mesh* m = &s->meshes[ob->mesh];
        cap = (int)m->vert_count;
        if (cap > 1 && (p = malloc(sizeof *p * (size_t)cap))) memcpy(p, m->co, sizeof *p * (size_t)cap);
    }
    if (!p || cap < 2) {
        free(p);
        return;
    }
    float* l = malloc(sizeof *l * (size_t)(cap + 1));
    if (!l) {
        free(p);
        return;
    }
    for (int i = 0; i < cap; i++) p[i] = mat4_mul_point(W, p[i]);
    l[0] = 0.0f;
    for (int i = 1; i < cap; i++) l[i] = l[i - 1] + hypotf(p[i].x - p[i - 1].x, p[i].y - p[i - 1].y);
    l[cap] = l[cap - 1] + (*cyclic ? hypotf(p[0].x - p[cap - 1].x, p[0].y - p[cap - 1].y) : 0.0f);
    *pts = p;
    *len = l;
    *n = cap;
}

// The point and tangent (ground plane) at arc length t of a polyline.
static vec3 path_at(const vec3* p, const float* l, int n, bool cyclic, float t, vec3* tangent) {
    float total = l[cyclic ? n : n - 1];
    if (cyclic && total > 1e-6f) t = fmodf(fmodf(t, total) + total, total);
    else t = clampf(t, 0.0f, total);
    int lo = 0, hi = cyclic ? n : n - 1;
    while (hi - lo > 1) {
        int mid = (lo + hi) / 2;
        if (l[mid] <= t) lo = mid;
        else hi = mid;
    }
    vec3 a = p[lo], b = p[(lo + 1) % n];
    float seg = l[lo + 1] - l[lo], u = seg > 1e-6f ? (t - l[lo]) / seg : 0.0f;
    vec3 d = v3_sub(b, a);
    d.z = 0.0f;
    if (tangent) *tangent = v3_dot(d, d) > 1e-12f ? v3_norm(d) : v3(1, 0, 0);
    return v3_add(a, v3_scale(v3_sub(b, a), u));
}

// The nearest arc length on the path to p, searched around a guess (the agent's progress).
static float path_project(const vec3* p, const float* l, int n, bool cyclic, vec3 q, float guess) {
    int segs = cyclic ? n : n - 1;
    float best = guess, bd = 1e30f;
    for (int i = 0; i < segs; i++) {
        vec3 a = p[i], b = p[(i + 1) % n];
        float dx = b.x - a.x, dy = b.y - a.y, len2 = dx * dx + dy * dy;
        float u = len2 > 1e-12f ? clampf(((q.x - a.x) * dx + (q.y - a.y) * dy) / len2, 0.0f, 1.0f) : 0.0f;
        float ex = a.x + dx * u - q.x, ey = a.y + dy * u - q.y;
        float t = l[i] + (l[i + 1] - l[i]) * u;
        float dd = ex * ex + ey * ey + 0.01f * (t - guess) * (t - guess) * 0.0f; // the nearest point
        if (t < guess - 1.0f && !cyclic) dd += 4.0f; // not backwards along the path
        if (dd < bd) bd = dd, best = t;
    }
    return best;
}

static void repellers_update(const Scene* s, Crowd* c) {
    for (int k = 0; k < c->d.repel_count; k++) {
        const CrowdRepelDesc* rd = &c->d.repel[k];
        Repel* r = &c->rep[k];
        const Object* o = &s->objects[rd->object];
        mat4 W = object_matrix(o);
        vec3 lo, hi;
        object_world_bounds(s, o, &lo, &hi);
        r->c = v3_scale(v3_add(lo, hi), 0.5f);
        vec3 ax = v3(W.m[0], W.m[1], 0.0f), ay = v3(W.m[4], W.m[5], 0.0f);
        float lx = v3_len(ax), ly = v3_len(ay);
        r->ax = lx > 1e-8f ? v3_scale(ax, 1.0f / lx) : v3(1, 0, 0);
        r->ay = ly > 1e-8f ? v3_scale(ay, 1.0f / ly) : v3(0, 1, 0);
        vec3 mlo = v3(-1, -1, -1), mhi = v3(1, 1, 1); // an empty: its unit box
        if (o->mesh >= 0 && o->mesh < s->mesh_cap && s->meshes[o->mesh].vert_count) mlo = s->meshes[o->mesh].bmin, mhi = s->meshes[o->mesh].bmax;
        r->hx = 0.5f * (mhi.x - mlo.x) * lx;
        r->hy = 0.5f * (mhi.y - mlo.y) * ly;
        vec3 mc = mat4_mul_point(W, v3_scale(v3_add(mlo, mhi), 0.5f));
        r->c.x = mc.x, r->c.y = mc.y;
        r->r = rd->radius > 0.0f ? rd->radius : 0.5f * fmaxf(hi.x - lo.x, hi.y - lo.y);
    }
}

// Signed distance from p to repeller k on the ground plane and the outward direction.
static float repel_dist(const Crowd* c, int k, vec3 p, vec3* out) {
    const Repel* r = &c->rep[k];
    float dx = p.x - r->c.x, dy = p.y - r->c.y;
    if (c->d.repel[k].shape == CROWD_SHAPE_BOX) {
        float u = dx * r->ax.x + dy * r->ax.y, v = dx * r->ay.x + dy * r->ay.y;
        float qx = fabsf(u) - r->hx, qy = fabsf(v) - r->hy;
        float ou = 0.0f, ov = 0.0f, d;
        if (qx > 0.0f || qy > 0.0f) {
            float cx = fmaxf(qx, 0.0f), cy = fmaxf(qy, 0.0f);
            d = sqrtf(cx * cx + cy * cy);
            ou = cx * (u < 0 ? -1.0f : 1.0f), ov = cy * (v < 0 ? -1.0f : 1.0f);
        } else { // inside: the nearest side
            d = fmaxf(qx, qy);
            if (qx > qy) ou = u < 0 ? -1.0f : 1.0f;
            else ov = v < 0 ? -1.0f : 1.0f;
        }
        vec3 n = v3_add(v3_scale(r->ax, ou), v3_scale(r->ay, ov));
        *out = v3_dot(n, n) > 1e-12f ? v3_norm(n) : v3(1, 0, 0);
        return d;
    }
    float l = sqrtf(dx * dx + dy * dy);
    *out = l > 1e-6f ? v3(dx / l, dy / l, 0.0f) : v3(1, 0, 0);
    return l - r->r;
}

// The ground under p (from a little above it): the height, -1e30 when none; nrm its normal.
static float ground_height(const Crowd* c, vec3 p, float above, vec3* nrm) {
    if (!c->ground.nnodes) return -1e30f;
    vec3 o = v3(p.x, p.y, p.z + above);
    float t = crowd_bvh_ray(&c->ground, o, v3(0, 0, -1), above + 1e4f, nrm);
    if (t >= above + 1e4f) { // nothing under it: maybe it went under the ground (a cliff), look from the top
        o.z = c->ground.hi[2] + 1.0f;
        t = crowd_bvh_ray(&c->ground, o, v3(0, 0, -1), o.z - c->ground.lo[2] + 1.0f, nrm);
        if (t >= o.z - c->ground.lo[2] + 1.0f) return -1e30f;
    }
    if (nrm && nrm->z < 0.0f) *nrm = v3_scale(*nrm, -1.0f);
    return o.z - t;
}

// --- Spreading the agents ------------------------------------------------------------------------------------------

typedef struct Grid2 {
    float cell;
    int nx, ny;
    float x0, y0;
    int* head;
    int* next;
} Grid2;

static bool spawn_far_enough(const Grid2* g, const Agent* a, vec3 p, float spacing) {
    if (spacing <= 0.0f || !g->head) return true;
    int cx = (int)floorf((p.x - g->x0) / g->cell), cy = (int)floorf((p.y - g->y0) / g->cell);
    for (int y = cy - 1; y <= cy + 1; y++)
        for (int x = cx - 1; x <= cx + 1; x++) {
            if (x < 0 || y < 0 || x >= g->nx || y >= g->ny) continue;
            for (int i = g->head[y * g->nx + x]; i >= 0; i = g->next[i]) {
                float dx = a[i].p.x - p.x, dy = a[i].p.y - p.y;
                if (dx * dx + dy * dy < spacing * spacing) return false;
            }
        }
    return true;
}

static float move_heading(const Crowd* c, vec3 p, float t_path) {
    const CrowdDesc* d = &c->d;
    switch (d->move_mode) {
    case CROWD_MOVE_DIRECTION: return atan2f(d->direction.y, d->direction.x);
    case CROWD_MOVE_TARGET: return atan2f(c->target.y - p.y, c->target.x - p.x);
    case CROWD_MOVE_PATH:
        if (c->path_n > 1) {
            vec3 tg;
            path_at(c->path, c->path_len, c->path_n, c->path_cyclic, t_path, &tg);
            return atan2f(tg.y, tg.x);
        }
        return 0.0f;
    default: return 0.0f;
    }
}

static int pick_type(const CrowdDesc* d, float r) {
    float total = 0.0f;
    for (int k = 0; k < d->type_count; k++)
        if (d->types[k].object >= 0) total += d->types[k].weight;
    if (total <= 0.0f) return -1;
    r *= total;
    for (int k = 0; k < d->type_count; k++) {
        if (d->types[k].object < 0) continue;
        r -= d->types[k].weight;
        if (r <= 0.0f) return k;
    }
    for (int k = d->type_count - 1; k >= 0; k--)
        if (d->types[k].object >= 0) return k;
    return -1;
}

static bool in_no_spawn(const Crowd* c, vec3 p, float radius) {
    for (int k = 0; k < c->d.repel_count; k++) {
        vec3 n;
        if (c->d.repel[k].no_spawn && repel_dist(c, k, p, &n) < radius) return true;
    }
    return false;
}

// The goal an agent walks to: the nearest by the walking cost, or one drawn by the goals' weights.
static int pick_goal(const Crowd* c, vec3 p, uint32_t seed) {
    const CrowdDesc* d = &c->d;
    if (!c->nav || d->goal_count <= 1) return 0;
    if (d->goal_choice == CROWD_GOAL_WEIGHT) {
        float total = 0.0f;
        for (int g = 0; g < d->goal_count; g++) total += d->goals[g].weight;
        float r = crowd_rand01(seed, 41) * total;
        for (int g = 0; g < d->goal_count; g++) {
            r -= d->goals[g].weight;
            if (r <= 0.0f) return g;
        }
        return d->goal_count - 1;
    }
    int best = 0;
    float bd = 1e30f;
    for (int g = 0; g < d->goal_count; g++) {
        float dist = crowd_nav_dist(c->nav, g, p) / fmaxf(d->goals[g].weight, 1e-3f); // a heavier goal draws from farther
        if (dist < bd) bd = dist, best = g;
    }
    return best;
}

static bool spawn(Scene* s, Crowd* c) {
    const CrowdDesc* d = &c->d;
    c->n = 0;
    int want = d->count;
    if (want <= 0 || d->type_count == 0) return true;
    if (want > 200000) want = 200000;
    if (c->cap < want) {
        Agent* a = realloc(c->a, sizeof *a * (size_t)want);
        Agent* b = a ? realloc(c->next, sizeof *b * (size_t)want) : NULL;
        if (a) c->a = a;
        if (!a || !b) return false;
        c->next = b;
        c->cap = want;
    }
    // the source of the points
    CrowdBvh tris;
    memset(&tris, 0, sizeof tris);
    float* cdf = NULL;
    vec3* cp = NULL;
    float* cl = NULL;
    int cn = 0;
    bool ccyc = false;
    if (d->dist_mode == CROWD_DIST_MESH && d->dist_object >= 0) {
        crowd_bvh_add_object(s, d->dist_object, &tris);
        cdf = tris.ntri ? malloc(sizeof *cdf * (size_t)tris.ntri) : NULL;
        float acc = 0.0f;
        for (int i = 0; cdf && i < tris.ntri; i++) {
            const float* t = tris.tri + (size_t)i * 9;
            vec3 e1 = v3(t[3] - t[0], t[4] - t[1], t[5] - t[2]), e2 = v3(t[6] - t[0], t[7] - t[1], t[8] - t[2]);
            acc += 0.5f * v3_len(v3_cross(e1, e2));
            cdf[i] = acc;
        }
    } else if (d->dist_mode == CROWD_DIST_CURVE && d->dist_object >= 0) {
        curve_polyline(s, d->dist_object, &cp, &cl, &cn, &ccyc);
    }
    float spacing = d->spacing;
    Grid2 g;
    memset(&g, 0, sizeof g);
    vec3 lo = v3(d->center.x - 0.5f * fabsf(d->size.x), d->center.y - 0.5f * fabsf(d->size.y), 0);
    vec3 hi = v3(d->center.x + 0.5f * fabsf(d->size.x), d->center.y + 0.5f * fabsf(d->size.y), 0);
    if (tris.ntri) {
        lo = v3(1e30f, 1e30f, 0), hi = v3(-1e30f, -1e30f, 0);
        for (int i = 0; i < tris.ntri * 3; i++) {
            lo.x = fminf(lo.x, tris.tri[i * 3]), lo.y = fminf(lo.y, tris.tri[i * 3 + 1]);
            hi.x = fmaxf(hi.x, tris.tri[i * 3]), hi.y = fmaxf(hi.y, tris.tri[i * 3 + 1]);
        }
    } else if (cn > 1) {
        lo = v3(1e30f, 1e30f, 0), hi = v3(-1e30f, -1e30f, 0);
        for (int i = 0; i < cn; i++) {
            lo.x = fminf(lo.x, cp[i].x), lo.y = fminf(lo.y, cp[i].y);
            hi.x = fmaxf(hi.x, cp[i].x), hi.y = fmaxf(hi.y, cp[i].y);
        }
        lo = v3_sub(lo, v3(d->width, d->width, 0)), hi = v3_add(hi, v3(d->width, d->width, 0));
    }
    if (spacing > 0.0f) {
        g.cell = spacing;
        g.x0 = lo.x - spacing, g.y0 = lo.y - spacing;
        g.nx = (int)ceilf((hi.x - lo.x) / spacing) + 3;
        g.ny = (int)ceilf((hi.y - lo.y) / spacing) + 3;
        if ((double)g.nx * g.ny > 4e7) { // too fine for the area: no spacing test
            g.nx = g.ny = 0;
        } else {
            g.head = malloc(sizeof(int) * (size_t)g.nx * (size_t)g.ny);
            g.next = malloc(sizeof(int) * (size_t)want);
            if (g.head) memset(g.head, 0xff, sizeof(int) * (size_t)g.nx * (size_t)g.ny);
        }
    }
    float fps = crowd_fps(s);
    int attempts = want * 30 + 100;
    uint32_t seed = d->seed * 747796405u + 2891336453u;
    for (int at = 0; at < attempts && c->n < want; at++) {
        uint32_t rs = crowd_hash(seed + (uint32_t)at * 2654435761u);
        float r1 = crowd_rand01(rs, 1), r2 = crowd_rand01(rs, 2), r3 = crowd_rand01(rs, 3);
        vec3 p;
        float face = r3 * 2.0f * TL_PI, t_path = 0.0f, lane = 0.0f;
        bool curve_face = false;
        if (tris.ntri && cdf) {
            float x = r1 * cdf[tris.ntri - 1];
            int lo2 = 0, hi2 = tris.ntri - 1;
            while (lo2 < hi2) {
                int mid = (lo2 + hi2) / 2;
                if (cdf[mid] < x) lo2 = mid + 1;
                else hi2 = mid;
            }
            const float* t = tris.tri + (size_t)lo2 * 9;
            float u = r2, v = crowd_rand01(rs, 4);
            if (u + v > 1.0f) u = 1.0f - u, v = 1.0f - v;
            p = v3(t[0] + (t[3] - t[0]) * u + (t[6] - t[0]) * v, t[1] + (t[4] - t[1]) * u + (t[7] - t[1]) * v,
                   t[2] + (t[5] - t[2]) * u + (t[8] - t[2]) * v);
        } else if (cn > 1) {
            float total = cl[ccyc ? cn : cn - 1];
            vec3 tg;
            t_path = r1 * total;
            p = path_at(cp, cl, cn, ccyc, t_path, &tg);
            lane = (r2 - 0.5f) * d->width;
            p = v3_add(p, v3_scale(v3(-tg.y, tg.x, 0), lane));
            face = atan2f(tg.y, tg.x);
            curve_face = true;
        } else if (d->dist_mode == CROWD_DIST_AREA) {
            p = v3(d->center.x + (r1 - 0.5f) * d->size.x, d->center.y + (r2 - 0.5f) * d->size.y, d->center.z);
        } else {
            break; // no source
        }
        int type = pick_type(d, crowd_rand01(rs, 5));
        if (type < 0) break;
        float radius = d->types[type].radius;
        if (in_no_spawn(c, p, radius)) continue;
        if (c->nav && !crowd_nav_is_walkable(c->nav, p)) continue; // in a wall, off the ground, in a forbidden region
        if (!spawn_far_enough(&g, c->a, p, spacing)) continue;
        if (c->ground.nnodes) { // on the ground below (or above)
            vec3 n;
            float z = ground_height(c, v3(p.x, p.y, c->ground.hi[2] + 1.0f), 0.0f, &n);
            if (z > -1e29f) p.z = z + d->ground_offset;
        }
        Agent* a = &c->a[c->n];
        memset(a, 0, sizeof *a);
        a->p = p;
        a->seed = crowd_hash(rs ^ 0xA5A5A5A5u);
        a->type = (uint16_t)type;
        const CrowdTypeDesc* ty = &d->types[type];
        a->scale = ty->scale_min + (ty->scale_max - ty->scale_min) * crowd_rand01(a->seed, 6);
        bool runner = d->run_share > 0.0f && crowd_rand01(a->seed, 7) < d->run_share;
        float base = runner ? d->run_speed : d->speed;
        a->pref = base * (1.0f + d->speed_var * (crowd_rand01(a->seed, 8) * 2.0f - 1.0f)) * ty->speed_mult;
        if (a->pref < 0.0f) a->pref = 0.0f;
        a->flags = runner ? AGF_RUNNER : 0;
        a->lane = d->move_mode == CROWD_MOVE_PATH ? (curve_face ? lane : (crowd_rand01(a->seed, 9) - 0.5f) * fmaxf(d->width, 1.0f)) : 0.0f;
        a->path_t = t_path;
        if (d->move_mode == CROWD_MOVE_PATH && c->path_n > 1 && !curve_face)
            a->path_t = path_project(c->path, c->path_len, c->path_n, c->path_cyclic, p, 0.0f);
        switch (d->facing) {
        case CROWD_FACE_MOVE: a->h = d->has_move && d->move_mode != CROWD_MOVE_WANDER ? move_heading(c, p, a->path_t) : face; break;
        case CROWD_FACE_AXIS: a->h = d->facing_angle; break;
        case CROWD_FACE_CURVE: a->h = curve_face ? face : (d->has_move ? move_heading(c, p, a->path_t) : face); break;
        default: a->h = face; break;
        }
        a->goal = (uint8_t)pick_goal(c, p, a->seed);
        if (c->nav && d->facing == CROWD_FACE_MOVE && d->goal_count && d->move_mode == CROWD_MOVE_TARGET) {
            vec3 dir = crowd_nav_dir(c->nav, a->goal, p); // facing the way it walks
            if (v3_dot(dir, dir) > 0.5f) a->h = atan2f(dir.y, dir.x);
        }
        a->h = wrap_pi(a->h);
        a->tilt[0] = a->tilt[1] = 0.0f;
        float offset = ty->time_offset * fps * crowd_rand01(a->seed, 10);
        crowd_anim_init(NULL, &a->anim, crowd_rand01(a->seed, 13), offset);
        if (g.head && g.next) {
            int cx = (int)floorf((p.x - g.x0) / g.cell), cy = (int)floorf((p.y - g.y0) / g.cell);
            if (cx >= 0 && cy >= 0 && cx < g.nx && cy < g.ny) {
                g.next[c->n] = g.head[cy * g.nx + cx];
                g.head[cy * g.nx + cx] = c->n;
            }
        }
        c->n++;
    }
    free(g.head);
    free(g.next);
    free(cdf);
    crowd_bvh_free(&tris);
    free(cp);
    free(cl);
    return true;
}

// --- One step ----------------------------------------------------------------------------------------------------------

static uint32_t cell_key(const Crowd* c, int ix, int iy) {
    return ((uint32_t)ix * 73856093u ^ (uint32_t)iy * 19349663u) & (uint32_t)(c->table - 1);
}

static bool hash_build(Crowd* c) {
    int t = 64;
    while (t < c->n * 2) t *= 2;
    if (t != c->table || !c->cell_start) {
        free(c->cell_start);
        c->cell_start = malloc(sizeof(int) * (size_t)(t + 1));
        c->table = t;
    }
    int* so = realloc(c->sorted, sizeof(int) * (size_t)(c->n ? c->n : 1));
    if (so) c->sorted = so;
    int* co = realloc(c->cell_of, sizeof(int) * (size_t)(c->n ? c->n : 1));
    if (co) c->cell_of = co;
    if (!c->cell_start || !so || !co) return false;
    memset(c->cell_start, 0, sizeof(int) * (size_t)(t + 1));
    for (int i = 0; i < c->n; i++) {
        uint32_t k = cell_key(c, (int)floorf(c->a[i].p.x / c->cell), (int)floorf(c->a[i].p.y / c->cell));
        c->cell_of[i] = (int)k;
        c->cell_start[k + 1]++;
    }
    for (int k = 0; k < t; k++) c->cell_start[k + 1] += c->cell_start[k];
    int* fill = malloc(sizeof(int) * (size_t)t);
    if (!fill) return false;
    memcpy(fill, c->cell_start, sizeof(int) * (size_t)t);
    for (int i = 0; i < c->n; i++) c->sorted[fill[c->cell_of[i]]++] = i;
    free(fill);
    return true;
}

typedef struct StepCtx {
    Scene* s;
    Crowd* c;
    float dt;
    double time; // seconds since the start (wander)
} StepCtx;

static float noise1(uint32_t seed, float t) { // smooth value noise in -1..1
    float f = floorf(t), u = t - f;
    float a = crowd_rand01(seed, (uint32_t)(int)f) * 2.0f - 1.0f, b = crowd_rand01(seed, (uint32_t)(int)f + 1) * 2.0f - 1.0f;
    u = u * u * (3.0f - 2.0f * u);
    return a + (b - a) * u;
}

// Foot IK: the ground under each ankle of its pose (in the world) against the ground under the agent, and its normal.
static void feet_on_ground(const Crowd* c, Agent* o, const CType* ct) {
    const CrowdDesc* d = &c->d;
    o->foot[0] = o->foot[1] = 0;
    memset(o->foot_n, 0, sizeof o->foot_n);
    if (!d->has_ik || !ct->cache.valid || !ct->cache.legs || !c->ground.nnodes) return;
    float J[24];
    crowd_pose_joints(&ct->cache, &o->pose, J);
    float ch = cosf(o->h), sh = sinf(o->h), base = o->p.z - d->ground_offset;
    for (int leg = 0; leg < 2; leg++) {
        float ax = J[leg * 12 + 6] * o->scale, ay = J[leg * 12 + 7] * o->scale;
        vec3 w = v3(o->p.x + ax * ch - ay * sh, o->p.y + ax * sh + ay * ch, base);
        vec3 n = v3(0, 0, 1);
        float z = ground_height(c, w, fmaxf(d->step_height, 0.05f) + d->ik_lift, &n);
        if (z < -1e29f) continue;
        o->foot[leg] = (int16_t)lroundf(clampf((z - base) * 1000.0f, -32000.0f, 32000.0f));
        o->foot_n[leg][0] = (int16_t)lroundf(clampf(n.x, -1.0f, 1.0f) * 10000.0f);
        o->foot_n[leg][1] = (int16_t)lroundf(clampf(n.y, -1.0f, 1.0f) * 10000.0f);
    }
}

// ORCA: the velocity nearest `want` out of the velocity obstacles of its nearest neighbors (agents: ORCA between the
// agents is on), of the steering round repellers (static: it takes the whole avoidance) and of the moving obstacles
// (with their velocity, also taken whole: an object doesn't avoid the crowd).
static vec3 orca_step(const Crowd* c, int i, vec3 want, float radius, float vmax, float dt, bool agents, bool* mover_near) {
    const CrowdDesc* d = &c->d;
    const Agent* a = &c->a[i];
    CrowdOrcaNb nb[48 + CROWD_MAX_MOVERS];
    float nd2[48];
    int n = 0, kmax = d->max_neighbors < 40 ? d->max_neighbors : 40;
    float nd = d->neighbor_dist;
    float horizon = agents ? d->horizon : 3.0f;
    int cx = (int)floorf(a->p.x / c->cell), cy = (int)floorf(a->p.y / c->cell);
    for (int yy = cy - 1; agents && yy <= cy + 1; yy++)
        for (int xx = cx - 1; xx <= cx + 1; xx++) {
            uint32_t k = cell_key(c, xx, yy);
            for (int q = c->cell_start[k]; q < c->cell_start[k + 1]; q++) {
                int j = c->sorted[q];
                if (j == i) continue;
                const Agent* b = &c->a[j];
                float dx = b->p.x - a->p.x, dy = b->p.y - a->p.y, dd = dx * dx + dy * dy;
                if (dd > nd * nd || fabsf(b->p.z - a->p.z) > 2.0f) continue;
                if (n == kmax && dd >= nd2[n - 1]) continue;
                int at = n < kmax ? n++ : n - 1; // insertion: the nearest kmax, by distance
                while (at > 0 && nd2[at - 1] > dd) nb[at] = nb[at - 1], nd2[at] = nd2[at - 1], at--;
                nb[at] = (CrowdOrcaNb){ b->p.x, b->p.y, cosf(b->h) * b->s, sinf(b->h) * b->s, d->types[b->type].radius * b->scale, false };
                nd2[at] = dd;
            }
        }
    for (int k = 0; agents && k < d->repel_count && n < 48; k++) {
        const Repel* r = &c->rep[k];
        if (!d->repel[k].steer || d->repel[k].shape != CROWD_SHAPE_SPHERE) continue;
        float dx = r->c.x - a->p.x, dy = r->c.y - a->p.y;
        if (dx * dx + dy * dy > (nd + r->r) * (nd + r->r)) continue;
        nb[n++] = (CrowdOrcaNb){ r->c.x, r->c.y, 0.0f, 0.0f, r->r, true };
    }
    for (int k = 0; k < c->nmov; k++) {
        const Mover* m = &c->mov[k];
        if (m->z1 < a->p.z - 0.3f || m->z0 > a->p.z + 2.0f) continue; // under the feet or over the head
        float dx = m->c.x - a->p.x, dy = m->c.y - a->p.y, reach = fmaxf(nd, 3.0f) + m->r + v3_len(m->v) * horizon;
        if (dx * dx + dy * dy > reach * reach) continue;
        nb[n++] = (CrowdOrcaNb){ m->c.x, m->c.y, m->v.x, m->v.y, m->r, false, true };
        *mover_near = true;
        // Yield: outside the lane the object sweeps, an agent whose way would meet it within the horizon waits at the
        // edge until it has passed (ORCA alone would have it race across in front of something faster than itself)
        float sp = v3_len(m->v);
        if (sp < 0.3f) continue;
        float ux = m->v.x / sp, uy = m->v.y / sp, rx = a->p.x - m->c.x, ry = a->p.y - m->c.y;
        float lane = m->r + radius + 0.3f, side = fabsf(ux * ry - uy * rx), along = ux * rx + uy * ry;
        if (side < lane || along < -m->r) continue; // in its lane (ORCA takes it out) or already behind it
        // the closest approach with the agent going on as it wants
        float qx = rx, qy = ry, wx = want.x - m->v.x, wy = want.y - m->v.y, ww = wx * wx + wy * wy;
        float t = ww > 1e-8f ? clampf(-(qx * wx + qy * wy) / ww, 0.0f, horizon) : 0.0f;
        float cx = qx + wx * t, cy = qy + wy * t;
        if (cx * cx + cy * cy < lane * lane) want = v3(0, 0, 0);
    }
    if (!n) return want;
    float ox, oy;
    crowd_orca_velocity(a->p.x, a->p.y, cosf(a->h) * a->s, sinf(a->h) * a->s, radius, vmax, want.x, want.y, nb, n, horizon, dt, &ox, &oy);
    return v3(ox, oy, 0);
}

static void step_agent(StepCtx* x, int i) {
    Crowd* c = x->c;
    const CrowdDesc* d = &c->d;
    const Agent* a = &c->a[i];
    Agent* o = &c->next[i];
    *o = *a;
    const CrowdTypeDesc* ty = &d->types[a->type];
    CType* ct = &c->types[a->type];
    float dt = x->dt;
    float radius = ty->radius * a->scale;
    // 1. Where it wants to go: the preferred velocity
    vec3 pref = v3(0, 0, 0);
    float want = a->pref;
    bool wander_here = false; // arrived at a goal where they wander
    if (d->has_move && want > 0.0f) {
        vec3 dir = v3(0, 0, 0);
        switch (d->move_mode) {
        case CROWD_MOVE_DIRECTION: dir = v3(d->direction.x, d->direction.y, 0); break;
        case CROWD_MOVE_TARGET: {
            if (c->nav && d->goal_count) { // through the navmesh: its goal's flow field
                int g = a->goal < d->goal_count ? a->goal : 0;
                const CrowdGoalDesc* gd = &d->goals[g];
                float dist = crowd_nav_dist(c->nav, g, a->p);
                if (crowd_nav_inside_goal(c->nav, g, a->p)) o->flags |= AGF_ARRIVED;
                else if (dist > fmaxf(gd->radius, 1.0f) * 0.6f + 1.0f) o->flags &= (uint16_t)~AGF_ARRIVED;
                if (o->flags & AGF_ARRIVED) {
                    if (gd->arrive == CROWD_ARRIVE_WANDER) dir = v3(cosf(a->h), sinf(a->h), 0), want *= 0.45f, wander_here = true;
                    else want = 0.0f;
                } else {
                    dir = crowd_nav_dir(c->nav, g, a->p);
                    if (gd->radius > 0.0f) want *= clampf(dist / (gd->radius * 1.5f), 0.35f, 1.0f); // slows down into it
                    if (dist >= 1e29f) want = 0.0f; // no way there
                }
                break;
            }
            vec3 to = v3(c->target.x - a->p.x, c->target.y - a->p.y, 0);
            float dist = v3_len(to);
            dir = to;
            if (d->arrive > 0.0f) {
                // slows down and stops; arrived, it stays until pushed well away (no stop-and-go at the edge)
                if (dist < d->arrive * 0.75f) o->flags |= AGF_ARRIVED;
                else if (dist > d->arrive * 1.6f) o->flags &= (uint16_t)~AGF_ARRIVED;
                want *= (o->flags & AGF_ARRIVED) ? 0.0f : clampf((dist - d->arrive * 0.5f) / d->arrive, 0.0f, 1.0f);
            }
            break;
        }
        case CROWD_MOVE_PATH:
            if (c->path_n > 1) {
                float total = c->path_len[c->path_cyclic ? c->path_n : c->path_n - 1];
                o->path_t = path_project(c->path, c->path_len, c->path_n, c->path_cyclic, a->p, a->path_t);
                if (!c->path_cyclic) o->path_t = fmaxf(o->path_t, a->path_t - 0.5f);
                vec3 tg;
                float ahead = o->path_t + fmaxf(2.0f, a->pref * 1.5f);
                vec3 q = path_at(c->path, c->path_len, c->path_n, c->path_cyclic, ahead, &tg);
                q = v3_add(q, v3_scale(v3(-tg.y, tg.x, 0), a->lane));
                dir = v3(q.x - a->p.x, q.y - a->p.y, 0);
                if (!c->path_cyclic && d->arrive > 0.0f) want *= clampf((total - o->path_t - d->arrive * 0.5f) / d->arrive, 0.0f, 1.0f);
            }
            break;
        default: dir = v3(cosf(a->h), sinf(a->h), 0); break; // wander: where it faces, the noise turns it
        }
        float l = v3_len(dir);
        if (l > 1e-6f) {
            float ang = atan2f(dir.y, dir.x);
            float wander = d->move_mode == CROWD_MOVE_WANDER || wander_here ? fmaxf(d->wander, 0.35f) : d->wander;
            if (wander > 0.0f) ang += wander * 0.9f * noise1(a->seed, (float)x->time * 0.35f + (float)(a->seed & 1023) * 0.1f);
            pref = v3(cosf(ang) * want, sinf(ang) * want, 0);
        }
    }
    // 1b. Danger (S28a): fire and water read from the simulations. Close enough, the agent runs away from it (down the
    // danger's gradient) and keeps running for a while after it is behind; then it goes back to what it was doing.
    if (c->hz && d->has_flee) {
        float gx, gy;
        float dg = crowd_hazard_at(c->hz, a->p.x, a->p.y, &gx, &gy);
        if (dg >= d->flee_sense) o->panic = fmaxf(d->flee_calm, dt);
        else if (o->panic > 0.0f) o->panic = fmaxf(o->panic - dt, 0.0f);
        if (o->panic > 0.0f) {
            o->flags |= AGF_FLEE;
            o->flags &= (uint16_t)~AGF_ARRIVED;
            float gl = sqrtf(gx * gx + gy * gy);
            vec3 away = gl > 1e-6f ? v3(-gx / gl, -gy / gl, 0) : v3(cosf(a->h), sinf(a->h), 0);
            float sp = fmaxf(d->flee_speed, a->pref);
            if (dg <= 0.0f && gl <= 1e-6f) sp *= 0.6f; // out of its reach: slowing down until it calms
            pref = v3_scale(away, sp);
            want = sp;
        } else o->flags &= (uint16_t)~AGF_FLEE;
    }
    // 2. The forces: the others (predictive avoidance and separation), the repellers and the walls
    vec3 F = v3(0, 0, 0);
    vec3 vel = v3(cosf(a->h) * a->s, sinf(a->h) * a->s, 0);
    if (d->has_avoid && c->n > 1 && d->avoid_method == CROWD_AVOID_FORCES) {
        float nd = d->neighbor_dist;
        int cx = (int)floorf(a->p.x / c->cell), cy = (int)floorf(a->p.y / c->cell);
        int seen = 0;
        for (int yy = cy - 1; yy <= cy + 1; yy++)
            for (int xx = cx - 1; xx <= cx + 1; xx++) {
                uint32_t k = cell_key(c, xx, yy);
                for (int q = c->cell_start[k]; q < c->cell_start[k + 1] && seen < d->max_neighbors * 3; q++) {
                    int j = c->sorted[q];
                    if (j == i) continue;
                    const Agent* b = &c->a[j];
                    vec3 w = v3(b->p.x - a->p.x, b->p.y - a->p.y, 0);
                    float dist2 = w.x * w.x + w.y * w.y;
                    if (dist2 > nd * nd || fabsf(b->p.z - a->p.z) > 2.0f) continue;
                    seen++;
                    float dist = sqrtf(dist2) + 1e-6f;
                    float r = radius + d->types[b->type].radius * b->scale;
                    // separation: overlapping or nearly (a soft push, strong when they touch)
                    float gap = dist - r;
                    if (gap < 0.25f) {
                        float push = d->separation * (gap < 0.0f ? 6.0f * (-gap) / dt * 0.1f + 2.0f : 2.0f * (0.25f - gap) / 0.25f);
                        F = v3_sub(F, v3_scale(w, push / dist));
                    }
                    // anticipation: the time of the coming contact (power law: the closer in time, the stronger)
                    vec3 vb = v3(cosf(b->h) * b->s, sinf(b->h) * b->s, 0);
                    vec3 v = v3_sub(vel, vb);
                    float A = v3_dot(v, v), B = v3_dot(w, v), C = dist2 - r * r;
                    if (A < 1e-6f || C < 0.0f) continue;
                    float disc = B * B - A * C;
                    if (disc <= 0.0f) continue;
                    float tc = (B - sqrtf(disc)) / A;
                    if (tc <= 0.0f || tc > d->horizon) continue;
                    vec3 sep = v3_sub(v3_add(v3_scale(vel, tc), v3_scale(w, -1.0f)), v3_scale(vb, tc)); // a - b at contact
                    float sl = v3_len(sep);
                    if (sl < 1e-5f) sep = v3(-w.y, w.x, 0), sl = v3_len(sep);
                    float mag = d->avoid_strength * 2.5f * (d->horizon - tc) / (tc + 0.15f);
                    if (mag > 8.0f) mag = 8.0f;
                    F = v3_add(F, v3_scale(sep, mag / sl));
                }
            }
    }
    for (int k = 0; k < d->repel_count; k++) {
        const CrowdRepelDesc* rd = &d->repel[k];
        if (!rd->steer) continue;
        vec3 n;
        float dist = repel_dist(c, k, a->p, &n) - radius;
        if (dist >= rd->margin) continue;
        float f = rd->strength * (dist <= 0.0f ? 2.0f : (1.0f - dist / rd->margin) * (1.0f - dist / rd->margin) * 2.0f);
        F = v3_add(F, v3_scale(n, f));
        // around it, toward where it was going; straight at it: the side it took (or its own), so it never stalls
        vec3 tg = v3(-n.y, n.x, 0);
        float sd = v3_dot(tg, pref), pl = v3_len(pref);
        bool left = fabsf(sd) > 0.3f * pl ? sd > 0.0f : (a->flags & AGF_SIDE_SET) ? (a->flags & AGF_SIDE_LEFT) != 0 : (a->seed & 1) != 0;
        if (!left) tg = v3_scale(tg, -1.0f);
        o->flags = (uint16_t)((o->flags & ~AGF_SIDE_LEFT) | AGF_SIDE_SET | (left ? AGF_SIDE_LEFT : 0));
        F = v3_add(F, v3_scale(tg, fmaxf(f * 0.6f, dist < rd->margin * 0.5f ? want : 0.0f)));
    }
    // Walls: rays where it wants to go (and to its sides). Blocked: the way into the wall goes and it follows the wall to
    // the open side (kept while the wall is in the way, so it doesn't turn back and forth)
    bool walled = false;
    if (d->has_walls && c->walls.nnodes && (a->s > 0.05f || v3_len(pref) > 0.05f)) {
        float pl = v3_len(pref);
        float base = pl > 0.05f ? atan2f(pref.y, pref.x) : a->h;
        float look = d->look_ahead * fmaxf(0.5f, fmaxf(a->s, pl) / fmaxf(a->pref, 0.5f));
        vec3 from = v3(a->p.x, a->p.y, a->p.z + d->ray_height * a->scale);
        static const float ANG[3] = { 0.0f, 0.6f, -0.6f };
        float hit[3];
        vec3 nrm[3];
        for (int r = 0; r < 3; r++) {
            float h = base + ANG[r];
            vec3 dir = v3(cosf(h), sinf(h), 0);
            vec3 n = v3(0, 0, 0);
            hit[r] = crowd_bvh_ray(&c->walls, from, dir, look, &n);
            if (hit[r] < look && fabsf(n.z) > 0.7f) hit[r] = look; // a floor or a ramp: walked on, not avoided
            n.z = 0.0f;
            n = v3_dot(n, n) > 1e-12f ? v3_norm(n) : v3_scale(dir, -1.0f);
            if (v3_dot(n, dir) > 0.0f) n = v3_scale(n, -1.0f);
            nrm[r] = n;
            if (hit[r] < look) {
                walled = true;
                // pushed only when close (farther, the wall only turns the way it wants to go, below)
                float close = d->wall_margin + radius + 0.4f;
                if (hit[r] < close) F = v3_add(F, v3_scale(n, d->wall_strength * (1.0f - hit[r] / close) * fmaxf(a->pref, 1.0f) * (r == 0 ? 1.0f : 0.6f)));
            }
        }
        if (hit[0] < look && pl > 0.05f && !c->nav) { // (with a navmesh its flow already goes around)
            vec3 n = nrm[0];
            bool left;
            if (a->flags & AGF_WALL_SET) left = (a->flags & AGF_WALL_LEFT) != 0;
            else if (fabsf(hit[1] - hit[2]) > 0.05f * look) left = hit[1] > hit[2]; // the more open side
            else left = (a->seed & 2) != 0;
            vec3 tg = v3(-n.y, n.x, 0); // along the wall, to the chosen side
            vec3 lv = v3(-pref.y, pref.x, 0);
            if ((v3_dot(tg, lv) > 0.0f) != left) tg = v3_scale(tg, -1.0f);
            float into = v3_dot(pref, n);
            if (into < 0.0f) pref = v3_sub(pref, v3_scale(n, into));
            pref = v3_scale(v3_norm(v3_add(pref, v3_scale(tg, pl))), pl);
            o->flags = (uint16_t)((o->flags & ~AGF_WALL_LEFT) | AGF_WALL_SET | (left ? AGF_WALL_LEFT : 0));
        }
    }
    if (!walled) o->flags &= (uint16_t)~(AGF_WALL_SET | AGF_WALL_LEFT);
    // the navmesh: kept off the walls it knows (its clearance)
    if (c->nav) {
        vec3 gr;
        float cl = crowd_nav_clearance(c->nav, a->p, &gr), keep = radius + 0.6f;
        if (cl < keep) F = v3_add(F, v3_scale(gr, 2.5f * (1.0f - cl / keep) * fmaxf(a->pref, 1.0f)));
    }
    // 3. Heading and speed toward the wanted velocity (ORCA: the nearest to it out of the others' velocity obstacles)
    vec3 vt = v3_add(pref, v3_scale(F, 0.6f));
    float vmax = fmaxf(a->pref * 1.3f + 0.3f, 0.6f);
    // S28a: running from a danger it goes as fast as the flight asks, and turns and speeds up even in a crowd that
    // has no Movement node (its turn and acceleration are zero then)
    bool fleeing = (o->flags & AGF_FLEE) != 0;
    float turn_rate = d->turn, accel_rate = d->accel;
    if (fleeing) {
        vmax = fmaxf(vmax, fmaxf(d->flee_speed, a->pref) * 1.1f);
        turn_rate = fmaxf(turn_rate, 4.0f);
        accel_rate = fmaxf(accel_rate, 5.0f);
    }
    bool orca = d->has_avoid && d->avoid_method == CROWD_AVOID_ORCA && c->n > 1;
    bool mover_near = false;
    if (orca || c->nmov > 0) vt = orca_step(c, i, vt, radius, vmax, dt, orca, &mover_near); // the moving obstacles even without it
    float vl = v3_len(vt);
    if (vl > vmax) vt = v3_scale(vt, vmax / vl), vl = vmax;
    // standing (arrived or nowhere to go): small pushes don't make it shuffle and turn on the spot
    if (pref.x * pref.x + pref.y * pref.y < 1e-4f && vl < 0.35f) vt = v3(0, 0, 0), vl = 0.0f;
    // the wanted velocity followed smoothly (the forces change every frame: a person doesn't), then the heading eased
    // toward it (an exponential approach, never past it: no turning back and forth), at most the turn rate
    float kv = 1.0f - expf(-dt / (orca || mover_near ? 0.12f : 0.3f)), kh = 1.0f - expf(-dt / 0.12f); // an object coming: quick
    o->vd[0] = a->vd[0] + (vt.x - a->vd[0]) * kv;
    o->vd[1] = a->vd[1] + (vt.y - a->vd[1]) * kv;
    vt = v3(o->vd[0], o->vd[1], 0);
    vl = v3_len(vt);
    float h = a->h;
    float ht = vl > 0.08f ? atan2f(vt.y, vt.x) : h;
    float dh = wrap_pi(ht - h), maxt = turn_rate * dt;
    // the turn rate itself eased (a body doesn't flip its turn from one frame to the next)
    float wt = clampf(dh * kh, -maxt, maxt) / fmaxf(dt, 1e-6f), kw = 1.0f - expf(-dt / 0.1f);
    o->w = a->w + (wt - a->w) * kw;
    h = wrap_pi(h + clampf(o->w * dt, -maxt, maxt));
    float st = vl * fmaxf(cosf(wrap_pi(ht - h)), 0.0f);
    float acc = accel_rate * dt * (st < a->s ? 2.0f : 1.0f);
    float s = a->s + clampf(st - a->s, -acc, acc);
    if (s < 0.0f) s = 0.0f;
    o->h = h;
    o->s = s;
    // 4. The animation: its graph stepped with the speed; the playback follows the speed (the feet don't slide)
    vec3 root = v3(0, 0, 0);
    bool moved_by_root = false;
    if (ct->cache.valid && ct->plan) {
        CrowdAnimIn in;
        in.speed = s;
        in.turn = dt > 0.0f ? wrap_pi(h - a->h) / dt : 0.0f;
        in.random = o->anim.random;
        in.dt = dt;
        in.rate = 1.0f;
        if (ty->fit_speed) {
            float nat = crowd_graph_natural_speed(ct->plan, &ct->cache, s / fmaxf(a->scale, 1e-3f));
            if (nat > 0.05f) in.rate = clampf(s / (nat * a->scale), ty->rate_min, ty->rate_max);
        }
        crowd_anim_step(ct->plan, x->s, &ct->cache, &o->anim, &in, &o->pose, &root);
        moved_by_root = ty->root_motion && (fabsf(root.x) > 1e-7f || fabsf(root.y) > 1e-7f);
    } else {
        o->pose.n = 0;
    }
    // 5. The move: the root motion turned to the heading (scaled), else the speed along the heading
    vec3 D;
    if (moved_by_root) {
        float ch = cosf(h), sh = sinf(h);
        D = v3((root.x * ch - root.y * sh) * a->scale, (root.x * sh + root.y * ch) * a->scale, 0);
    } else {
        D = v3(cosf(h) * s * dt, sinf(h) * s * dt, 0);
    }
    // walls: the move slides along them and keeps its distance
    if (d->has_walls && c->walls.nnodes) {
        vec3 from = v3(a->p.x, a->p.y, a->p.z + d->ray_height * a->scale);
        for (int it = 0; it < 2; it++) {
            float len = v3_len(D);
            if (len < 1e-7f) break;
            vec3 dir = v3_scale(D, 1.0f / len), n = v3(0, 0, 0);
            float reach = len + radius;
            float t = crowd_bvh_ray(&c->walls, from, dir, reach, &n);
            if (t >= reach || fabsf(n.z) > 0.7f) break;
            n.z = 0.0f;
            n = v3_norm(n);
            if (v3_dot(n, dir) > 0.0f) n = v3_scale(n, -1.0f);
            float into = v3_dot(D, n);
            D = v3_sub(D, v3_scale(n, into)); // the part into the wall goes
            D = v3_add(D, v3_scale(n, fmaxf(0.0f, radius - t) * 0.5f));
        }
    }
    vec3 p = v3_add(a->p, D);
    // repellers: never inside
    for (int k = 0; k < d->repel_count; k++) {
        if (!d->repel[k].steer) continue;
        vec3 n;
        float dist = repel_dist(c, k, p, &n) - radius;
        if (dist < 0.0f) p = v3_sub(p, v3_scale(n, dist));
    }
    // 6. On the ground: its height under the new place (no higher than a step above), aligned to its normal
    if (c->ground.nnodes) {
        vec3 n = v3(0, 0, 1);
        float z = ground_height(c, p, fmaxf(d->step_height, 0.05f), &n);
        if (z > -1e29f) {
            p.z = z + d->ground_offset;
            o->tilt[0] = n.x * d->ground_align;
            o->tilt[1] = n.y * d->ground_align;
        }
    }
    o->p = p;
    feet_on_ground(c, o, ct);
    if (dt > 0.0f && moved_by_root) o->s = s; // the speed stays the intent: the graph reads it, the root moves it
}

// After the moves: agents still overlapping are pushed apart (half the overlap each), the positions only.
static void separate_agent(StepCtx* x, int i) {
    Crowd* c = x->c;
    const CrowdDesc* d = &c->d;
    const Agent* a = &c->a[i];
    float ra = d->types[a->type].radius * a->scale;
    int cx = (int)floorf(a->p.x / c->cell), cy = (int)floorf(a->p.y / c->cell);
    vec3 corr = v3(0, 0, 0);
    for (int yy = cy - 1; yy <= cy + 1; yy++)
        for (int xx = cx - 1; xx <= cx + 1; xx++) {
            uint32_t k = cell_key(c, xx, yy);
            for (int q = c->cell_start[k]; q < c->cell_start[k + 1]; q++) {
                int j = c->sorted[q];
                if (j == i) continue;
                const Agent* b = &c->a[j];
                float dx = a->p.x - b->p.x, dy = a->p.y - b->p.y, dist = sqrtf(dx * dx + dy * dy);
                float r = ra + d->types[b->type].radius * b->scale;
                if (dist >= r || fabsf(a->p.z - b->p.z) > 2.0f) continue;
                if (dist < 1e-5f) { // on top of each other: apart by their index
                    float ang = (float)(i * 7919 % 360) * TL_PI / 180.0f;
                    dx = cosf(ang), dy = sinf(ang), dist = 1.0f;
                    corr = v3_add(corr, v3(dx * r * 0.5f, dy * r * 0.5f, 0));
                    continue;
                }
                corr = v3_add(corr, v3(dx / dist * (r - dist) * 0.5f, dy / dist * (r - dist) * 0.5f, 0));
            }
        }
    float l = v3_len(corr), lim = 0.25f;
    if (l > lim) corr = v3_scale(corr, lim / l);
    c->next[i] = *a;
    c->next[i].p = v3_add(a->p, corr);
}

static void separate_task(void* arg, int block) {
    StepCtx* x = arg;
    int a = block * 64, b = a + 64 < x->c->n ? a + 64 : x->c->n;
    for (int i = a; i < b; i++) separate_agent(x, i);
}

static void step_task(void* arg, int block) {
    StepCtx* x = arg;
    int a = block * 64, b = a + 64 < x->c->n ? a + 64 : x->c->n;
    for (int i = a; i < b; i++) step_agent(x, i);
}

// Record the agents as a frame.
static CrowdAgentFrame* record(const Crowd* c) {
    CrowdAgentFrame* f = malloc(sizeof *f * (size_t)(c->n ? c->n : 1));
    if (!f) return NULL;
    for (int i = 0; i < c->n; i++) {
        const Agent* a = &c->a[i];
        CrowdAgentFrame* r = &f[i];
        r->pos = a->p;
        r->heading = a->h;
        r->scale = a->scale;
        r->tilt[0] = a->tilt[0];
        r->tilt[1] = a->tilt[1];
        r->type = a->type;
        r->flags = a->flags;
        r->seed = a->seed;
        r->speed = a->s;
        r->pose = a->pose;
        memcpy(r->foot, a->foot, sizeof r->foot);
        memcpy(r->foot_n, a->foot_n, sizeof r->foot_n);
    }
    return f;
}

// The moving obstacles at this frame: the footprint of their world bounds, the velocity from the frame before.
static void movers_update(const Scene* s, Crowd* c) {
    for (int k = 0; k < c->nmov; k++) {
        Mover* m = &c->mov[k];
        if (m->object < 0 || m->object >= s->object_count) continue;
        // the mesh's box through the object's matrix now (the cached world bounds lag behind an animation)
        const Object* o = &s->objects[m->object];
        mat4 W = object_matrix(o);
        vec3 mlo = v3(-1, -1, -1), mhi = v3(1, 1, 1);
        if (o->mesh >= 0 && o->mesh < s->mesh_cap && s->meshes[o->mesh].vert_count) mlo = s->meshes[o->mesh].bmin, mhi = s->meshes[o->mesh].bmax;
        vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
        for (int k8 = 0; k8 < 8; k8++) {
            vec3 p = mat4_mul_point(W, v3(k8 & 1 ? mhi.x : mlo.x, k8 & 2 ? mhi.y : mlo.y, k8 & 4 ? mhi.z : mlo.z));
            lo = v3(fminf(lo.x, p.x), fminf(lo.y, p.y), fminf(lo.z, p.z));
            hi = v3(fmaxf(hi.x, p.x), fmaxf(hi.y, p.y), fmaxf(hi.z, p.z));
        }
        vec3 cen = v3(0.5f * (lo.x + hi.x), 0.5f * (lo.y + hi.y), 0.0f);
        m->v = m->seen ? v3_scale(v3_sub(cen, m->c), c->fps) : v3(0, 0, 0);
        if (v3_len(m->v) > 50.0f) m->v = v3(0, 0, 0); // a jump (a cut, a loop restarting): not a speed
        m->c = cen;
        m->r = 0.5f * hypotf(hi.x - lo.x, hi.y - lo.y) + 0.15f; // the whole footprint (its corners) and a margin
        m->z0 = lo.z, m->z1 = hi.z;
        m->seen = true;
    }
}

static void dynamic_inputs(const Scene* s, Crowd* c) {
    repellers_update(s, c);
    movers_update(s, c);
    if (c->d.move_object >= 0 && c->d.move_object < s->object_count) c->target = object_world_pos(&s->objects[c->d.move_object]);
    for (int g = 0; c->nav && g < c->d.goal_count; g++) { // a goal that moves: its field follows it
        int o = c->d.goals[g].object;
        if (o >= 0 && o < s->object_count && object_animated(s, o) && crowd_nav_update_goal(c->nav, s, g, object_world_pos(&s->objects[o]))) {
            free(c->dbg_tris), free(c->dbg_lines);
            c->dbg_tris = c->dbg_lines = NULL;
            c->dbg_ntris = c->dbg_nlines = 0;
        }
    }
}

// S28a: the ground under a point of the hazard grid.
static float hazard_ground(void* user, float x, float y) {
    const Crowd* c = user;
    if (!c->ground.nnodes) return c->d.center.z;
    float z = ground_height(c, v3(x, y, c->ground.hi[2] + 1.0f), 0.0f, NULL);
    return z > -1e29f ? z : c->ground.lo[2];
}

static float hazard_cost(void* user, float x, float y) {
    const Crowd* c = user;
    return c->d.flee_cost * crowd_hazard_at(c->hz, x, y, NULL, NULL);
}

// The dangers of the frame about to be simulated, read from the gas and liquid simulations as the scene has them
// now; the navmesh's paths follow them (its fields are made again when the dangerous cells changed, at most every
// 6 frames).
static void hazard_frame(Scene* s, Crowd* c) {
    const CrowdDesc* d = &c->d;
    if (!d->has_flee || (!d->flee_fire && !d->flee_water)) {
        if (c->hz) {
            crowd_hazard_free(c->hz);
            c->hz = NULL;
            if (c->nav) crowd_nav_set_extra_cost(c->nav, NULL, NULL);
        }
        return;
    }
    // the grid covers where a danger can be: the simulations' domains and the distance it is seen from around them
    // (made again when they move; without domains there is nothing to run from)
    float lo[2], hi[2];
    if (!crowd_hazard_domains_box(s, d->flee_fire, d->flee_water, lo, hi)) {
        if (c->hz) {
            crowd_hazard_free(c->hz);
            c->hz = NULL;
            if (c->nav) crowd_nav_set_extra_cost(c->nav, NULL, NULL);
        }
        return;
    }
    float pad = d->flee_distance + 2.0f;
    lo[0] -= pad, lo[1] -= pad, hi[0] += pad, hi[1] += pad;
    if (c->hz && (fabsf(lo[0] - c->hz_box[0]) > 0.25f || fabsf(lo[1] - c->hz_box[1]) > 0.25f || fabsf(hi[0] - c->hz_box[2]) > 0.25f ||
                  fabsf(hi[1] - c->hz_box[3]) > 0.25f)) {
        crowd_hazard_free(c->hz);
        c->hz = NULL;
    }
    if (!c->hz) {
        c->hz = crowd_hazard_create(lo, hi, 0.5f);
        c->hz_box[0] = lo[0], c->hz_box[1] = lo[1], c->hz_box[2] = hi[0], c->hz_box[3] = hi[1];
        c->hz_cost_serial = 0;
        c->hz_cost_frame = c->sim_frame - 1000;
        if (!c->hz) return;
    }
    CrowdHazardSettings hs;
    crowd_hazard_defaults(&hs);
    hs.fire = d->flee_fire, hs.water = d->flee_water;
    hs.temperature = d->flee_temperature, hs.depth = d->flee_depth, hs.distance = d->flee_distance;
    crowd_hazard_update(c->hz, s, &hs, hazard_ground, c);
    if (c->nav && d->flee_cost > 0.0f && crowd_hazard_serial(c->hz) != c->hz_cost_serial && c->sim_frame - c->hz_cost_frame >= 6) {
        c->hz_cost_serial = crowd_hazard_serial(c->hz);
        c->hz_cost_frame = c->sim_frame;
        if (crowd_nav_set_extra_cost(c->nav, hazard_cost, c)) { // (the navmesh drawn shows the new costs)
            free(c->dbg_tris), free(c->dbg_lines);
            c->dbg_tris = c->dbg_lines = NULL;
            c->dbg_ntris = c->dbg_nlines = 0;
        }
    }
}

static bool step_frame(Scene* s, Crowd* c) {
    double t0 = tl_time_seconds();
    dynamic_inputs(s, c);
    hazard_frame(s, c);
    int sub = c->d.substeps;
    float dt = 1.0f / c->fps / (float)sub;
    StepCtx x = { s, c, dt, 0.0 };
    for (int k = 0; k < sub; k++) {
        x.time = ((double)(c->sim_frame - c->d.start) + (double)k / sub) / c->fps;
        if (c->d.has_avoid && !hash_build(c)) return false;
        int blocks = (c->n + 63) / 64;
        if (blocks > 1) tl_parallel_for(blocks, step_task, &x);
        else if (blocks == 1) step_task(&x, 0);
        Agent* t = c->a;
        c->a = c->next;
        c->next = t;
        if (c->d.has_avoid && c->n > 1 && hash_build(c)) { // the overlaps left after the moves, apart
            if (blocks > 1) tl_parallel_for(blocks, separate_task, &x);
            else separate_task(&x, 0);
            t = c->a;
            c->a = c->next;
            c->next = t;
        }
    }
    c->fleeing = 0;
    for (int i = 0; i < c->n; i++) c->fleeing += (c->a[i].flags & AGF_FLEE) ? 1 : 0;
    c->sim_frame++;
    int fi = c->sim_frame - c->d.start;
    if (fi >= 0 && fi < c->nframes) {
        free(c->frames[fi]);
        c->frames[fi] = record(c);
    }
    c->ms_step = (tl_time_seconds() - t0) * 1e3;
    return true;
}

// The navmesh of the crowd (a Navmesh node): over the ground (else the distribution's area and the goals), the walls
// those of the Walls node (else every visible mesh but the ground, the agents and the repellers).
static void build_nav(Scene* s, Crowd* c) {
    crowd_nav_free(c->nav);
    c->nav = NULL;
    free(c->dbg_tris), free(c->dbg_lines);
    c->dbg_tris = c->dbg_lines = NULL;
    c->dbg_ntris = c->dbg_nlines = 0;
    const CrowdDesc* d = &c->d;
    if (!d->has_nav) return;
    CrowdBvh walls;
    memset(&walls, 0, sizeof walls);
    const CrowdBvh* wb = &c->walls;
    if (!d->has_walls) {
        int* w = malloc(sizeof(int) * (size_t)(s->object_count + 1));
        int n = w ? wall_objects(s, d, w, s->object_count + 1) : 0;
        for (int i = 0; i < n; i++) {
            bool goal = false; // a goal's or a region's mesh is walked into, not a wall
            for (int g = 0; g < d->goal_count; g++) goal = goal || d->goals[g].object == w[i];
            for (int g = 0; g < d->region_count; g++) goal = goal || d->regions[g].object == w[i];
            if (!goal && !object_moves(s, w[i])) crowd_bvh_add_object(s, w[i], &walls); // moving ones: Mover
        }
        free(w);
        crowd_bvh_build(&walls);
        wb = &walls;
    }
    CrowdNavInput in;
    memset(&in, 0, sizeof in);
    in.d = d;
    in.ground = &c->ground;
    in.walls = wb;
    in.ground_z = d->center.z;
    float lo[2] = { d->center.x - 0.5f * fabsf(d->size.x), d->center.y - 0.5f * fabsf(d->size.y) };
    float hi[2] = { d->center.x + 0.5f * fabsf(d->size.x), d->center.y + 0.5f * fabsf(d->size.y) };
    if (c->ground.nnodes) lo[0] = c->ground.lo[0], lo[1] = c->ground.lo[1], hi[0] = c->ground.hi[0], hi[1] = c->ground.hi[1];
    else if (d->dist_object >= 0) {
        vec3 a, b;
        object_world_bounds(s, &s->objects[d->dist_object], &a, &b);
        lo[0] = a.x, lo[1] = a.y, hi[0] = b.x, hi[1] = b.y;
    }
    for (int g = 0; g < d->goal_count; g++) {
        vec3 p = object_world_pos(&s->objects[d->goals[g].object]);
        in.goal_pos[g] = p;
        if (!c->ground.nnodes) lo[0] = fminf(lo[0], p.x), lo[1] = fminf(lo[1], p.y), hi[0] = fmaxf(hi[0], p.x), hi[1] = fmaxf(hi[1], p.y);
    }
    memcpy(in.lo, lo, sizeof lo);
    memcpy(in.hi, hi, sizeof hi);
    float rep[CROWD_MAX_REPELLERS][7];
    for (int k = 0; d->nav_repellers && k < d->repel_count; k++) {
        if (!d->repel[k].steer) continue;
        const Repel* r = &c->rep[k];
        float* q = rep[in.nrep++];
        q[0] = r->c.x, q[1] = r->c.y;
        q[2] = d->repel[k].shape == CROWD_SHAPE_SPHERE ? r->r : 0.0f;
        q[3] = r->ax.x, q[4] = r->ax.y, q[5] = r->hx, q[6] = r->hy;
    }
    in.rep = (const float(*)[7])rep;
    c->nav = crowd_nav_build(s, &in);
    crowd_bvh_free(&walls);
}

// The agents' colors (crowd_agent_tints) from their types and seeds.
static void make_tints(Crowd* c, const CrowdAgentFrame* f) {
    free(c->tints);
    c->tints = c->n ? malloc(sizeof *c->tints * CROWD_MAX_TINTS * (size_t)c->n) : NULL;
    c->look_rev++;
    for (int i = 0; c->tints && i < c->n; i++) {
        int type = f ? f[i].type : c->a[i].type;
        uint32_t seed = f ? f[i].seed : c->a[i].seed;
        uint32_t* out = c->tints + (size_t)i * CROWD_MAX_TINTS;
        memset(out, 0, sizeof *out * CROWD_MAX_TINTS);
        if (type >= c->d.type_count || !c->types[type].cache.valid) continue;
        const CrowdTypeCache* tc = &c->types[type].cache;
        for (int t = 0; t < tc->tint_count; t++) {
            float col[3];
            crowd_tint_of(&c->d.types[type], tc, t, seed, col);
            out[t] = crowd_pack_color(col);
        }
    }
}

// The crowd's world made again (a change): ground and walls, the path, the agents spread at the start frame.
static bool restart(Scene* s, Crowd* c) {
    frames_free(c);
    crowd_bvh_free(&c->ground);
    crowd_bvh_free(&c->walls);
    free(c->path);
    free(c->path_len);
    c->path = NULL;
    c->path_len = NULL;
    c->path_n = 0;
    c->fps = crowd_fps(s);
    c->ms_poses = 0.0;
    c->baked = false;
    const CrowdDesc* d = &c->d;
    if (d->ground >= 0) {
        crowd_bvh_add_object(s, d->ground, &c->ground);
        crowd_bvh_build(&c->ground);
    }
    if (d->has_walls) {
        int* w = malloc(sizeof(int) * (size_t)(s->object_count + 1));
        int n = w ? wall_objects(s, d, w, s->object_count + 1) : 0;
        for (int i = 0; i < n; i++)
            if (!object_moves(s, w[i])) crowd_bvh_add_object(s, w[i], &c->walls); // moving ones: Mover
        free(w);
        crowd_bvh_build(&c->walls);
    }
    c->nmov = 0; // the animated meshes among the walls (or among every visible mesh): avoided as they move
    {
        int* w = malloc(sizeof(int) * (size_t)(s->object_count + 1));
        int n = w ? wall_objects(s, d, w, s->object_count + 1) : 0;
        for (int i = 0; i < n && c->nmov < CROWD_MAX_MOVERS; i++) {
            bool goal = false; // a goal, a region or the path is walked to, not avoided
            for (int g = 0; g < d->goal_count; g++) goal = goal || d->goals[g].object == w[i];
            for (int g = 0; g < d->region_count; g++) goal = goal || d->regions[g].object == w[i];
            if (goal || !object_moves(s, w[i])) continue;
            memset(&c->mov[c->nmov], 0, sizeof c->mov[0]);
            c->mov[c->nmov++].object = w[i];
        }
        free(w);
    }
    if (d->has_move && d->move_mode == CROWD_MOVE_PATH) curve_polyline(s, d->move_object, &c->path, &c->path_len, &c->path_n, &c->path_cyclic);
    c->cell = d->has_avoid ? fmaxf(d->neighbor_dist, 0.5f) : 4.0f;
    for (int k = 0; k < d->type_count; k++) ensure_type(s, c, k);
    dynamic_inputs(s, c);
    build_nav(s, c);
    c->from_disk = false;
    c->nframes = d->end - d->start + 1;
    c->frames = calloc((size_t)c->nframes, sizeof *c->frames);
    if (!c->frames) {
        c->nframes = 0;
        return false;
    }
    if (!spawn(s, c)) return false;
    // the start frame: the agents as they were spread, their graphs at their first pose
    StepCtx x = { s, c, 0.0f, 0.0 };
    for (int i = 0; i < c->n; i++) {
        Agent* a = &c->a[i];
        CType* ct = &c->types[a->type];
        vec3 root;
        CrowdAnimIn in = { 0.0f, 0.0f, a->anim.random, 0.0f, 1.0f };
        if (ct->cache.valid && ct->plan) crowd_anim_step(ct->plan, s, &ct->cache, &a->anim, &in, &a->pose, &root);
        else a->pose.n = 0;
        feet_on_ground(c, a, ct);
    }
    (void)x;
    make_tints(c, NULL);
    c->sim_frame = d->start;
    c->frames[0] = record(c);
    return true;
}

static void crowd_dir(const Scene* s, const CrowdDesc* d, char* out, int cap) {
    const Node* nd = s->crowd_tree && d->sim_node >= 0 && d->sim_node < s->crowd_tree->node_count ? &s->crowd_tree->nodes[d->sim_node] : NULL;
    char label[64];
    if (nd && nd->label[0]) snprintf(label, sizeof label, "%s", nd->label);
    else snprintf(label, sizeof label, "crowd_%d", d->sim_node);
    crowd_cache_resolve(d->cache_dir, label, out, cap);
}

// A crowd baked into files: its frames read from them as they are shown (the pose caches and colors made here).
static bool load_from_disk(Scene* s, Crowd* c, const char* dir) {
    uint64_t key;
    int start, end, agents;
    if (!crowd_cache_read_header(dir, &key, &start, &end, &agents) || end < start || agents < 0) return false;
    CrowdAgentFrame* f0 = crowd_cache_read_frame(dir, start, agents);
    if (!f0) return false;
    frames_free(c);
    c->d.start = start;
    c->d.end = end;
    c->fps = crowd_fps(s);
    c->nframes = end - start + 1;
    c->frames = calloc((size_t)c->nframes, sizeof *c->frames);
    if (!c->frames) {
        free(f0);
        c->nframes = 0;
        return false;
    }
    c->frames[0] = f0;
    c->n = agents;
    for (int k = 0; k < c->d.type_count; k++) ensure_type(s, c, k);
    make_tints(c, f0);
    c->sim_frame = end;
    c->baked = true;
    c->from_disk = true;
    snprintf(c->disk_dir, sizeof c->disk_dir, "%s", dir);
    return true;
}

// The display settings (after `warning`) and the colors of a newer compile, kept by a frozen (baked) crowd.
static void take_display(Crowd* c, const CrowdDesc* d) {
    memcpy(c->d.warning, d->warning, sizeof d->warning);
    size_t at = offsetof(CrowdDesc, lod1);
    memcpy((char*)&c->d + at, (const char*)d + at, sizeof *d - at);
    if (c->d.type_count != d->type_count) return;
    for (int k = 0; k < d->type_count; k++) {
        c->d.types[k].color_var = d->types[k].color_var;
        c->d.types[k].hue_var = d->types[k].hue_var;
        c->d.types[k].mv_count = d->types[k].mv_count;
        memcpy(c->d.types[k].mv, d->types[k].mv, sizeof d->types[k].mv);
    }
}

// Brings each crowd up to date with its Crowd Simulation node (its settings and the scene's objects): made again when
// its key changed; only its colors when only they did; a baked one stays (a bake on disk is read back from its files).
static void sync(Scene* s, CrowdScene* r) {
    const NodeTree* t = s->crowd_tree;
    int nodes[MAX_CROWDS];
    int n = crowd_sim_nodes(t, nodes, MAX_CROWDS);
    for (int i = n; i < MAX_CROWDS; i++)
        if (r->c[i].used) crowd_clear(&r->c[i]);
    r->count = n;
    for (int i = 0; i < n; i++) {
        Crowd* c = &r->c[i];
        CrowdDesc d;
        crowd_compile(s, t, nodes[i], &d);
        uint64_t look = look_key(&d);
        if (c->used && c->baked && c->d.sim_node == d.sim_node) { // baked: frozen until Free Bake
            take_display(c, &d);
            if (look != c->look) {
                c->look = look;
                make_tints(c, c->from_disk ? c->frames[0] : NULL);
            }
            continue;
        }
        if (d.disk && !(c->used && c->d.sim_node == d.sim_node && c->disk_tried)) { // a bake on disk: read, not simulated
            char dir[1024];
            crowd_dir(s, &d, dir, sizeof dir);
            c->disk_tried = true;
            c->d = d;
            if (load_from_disk(s, c, dir)) {
                c->used = true;
                c->key = crowd_key(s, &c->d, c);
                c->look = look;
                continue;
            }
        }
        c->d = d;
        uint64_t key = crowd_key(s, &c->d, c);
        if (c->used && key == c->key) {
            if (look != c->look) {
                c->look = look;
                make_tints(c, NULL);
            }
            continue;
        }
        c->used = true;
        c->key = key;
        c->look = look;
        restart(s, c);
    }
}

static CrowdScene* ready(Scene* s) {
    if (!s->crowd_tree || s->crowd_tree->node_count == 0) {
        CrowdScene* r = rt_get(s, false);
        if (r && r->count) crowd_runtime_reset(s);
        return NULL;
    }
    CrowdScene* r = rt_get(s, true);
    if (!r) return NULL;
    sync(s, r);
    return r;
}

static Crowd* crowd_of(Scene* s, int i) {
    CrowdScene* r = ready(s);
    return r && i >= 0 && i < r->count && r->c[i].used ? &r->c[i] : NULL;
}

// Simulates c up to frame (clamped to its range); a budget in seconds (0: none). Returns the frames simulated.
static int advance(Scene* s, Crowd* c, int frame, double budget) {
    if (frame > c->d.end) frame = c->d.end;
    double t0 = tl_time_seconds();
    int n = 0;
    while (c->sim_frame < frame) {
        if (!step_frame(s, c)) break;
        n++;
        if (budget > 0.0 && tl_time_seconds() - t0 > budget) break;
    }
    return n;
}

// A frame of a crowd baked into files, read when first needed.
static void disk_frame(Crowd* c, int fi) {
    if (c->from_disk && fi >= 0 && fi < c->nframes && !c->frames[fi]) c->frames[fi] = crowd_cache_read_frame(c->disk_dir, c->d.start + fi, c->n);
}

static void show(Crowd* c, int frame) {
    int f = frame < c->d.start ? c->d.start : frame;
    if (f > c->sim_frame) f = c->sim_frame;
    int fi = f - c->d.start;
    disk_frame(c, fi);
    c->shown_frame = f;
    c->shown = fi >= 0 && fi < c->nframes ? c->frames[fi] : NULL;
    c->shown_n = c->shown ? c->n : 0;
}

// ======================================================================================================================
// The public side
// ======================================================================================================================

int crowd_count(const Scene* s) {
    if (!s->crowd_tree) return 0;
    int nodes[MAX_CROWDS];
    return crowd_sim_nodes(s->crowd_tree, nodes, MAX_CROWDS);
}

const CrowdAgentFrame* crowd_frame(Scene* s, int i, int frame, int* n) {
    *n = 0;
    Crowd* c = crowd_of(s, i);
    if (!c) return NULL;
    int f = frame < c->d.start ? c->d.start : (frame > c->d.end ? c->d.end : frame);
    if (f > c->sim_frame) advance(s, c, f, 0.0);
    int fi = f - c->d.start;
    disk_frame(c, fi);
    if (fi < 0 || fi >= c->nframes || !c->frames[fi]) return NULL;
    *n = c->n;
    return c->frames[fi];
}

const CrowdAgentFrame* crowd_current(const Scene* s, int i, int* n, const CrowdDesc** desc) {
    *n = 0;
    if (desc) *desc = NULL;
    CrowdScene* r = rt_get(s, false);
    if (!r || i < 0 || i >= r->count || !r->c[i].used) return NULL;
    Crowd* c = &r->c[i];
    if (desc) *desc = &c->d;
    *n = c->shown_n;
    return c->shown;
}

const CrowdTypeCache* crowd_type_cache(Scene* s, int i, int k) {
    Crowd* c = crowd_of(s, i);
    if (!c || k < 0 || k >= c->d.type_count) return NULL;
    return ensure_type(s, c, k) ? &c->types[k].cache : NULL;
}

const CrowdTypeCache* crowd_type_cache_peek(const Scene* s, int i, int k) {
    CrowdScene* r = rt_get(s, false);
    if (!r || i < 0 || i >= r->count || !r->c[i].used || k < 0 || k >= r->c[i].d.type_count) return NULL;
    return r->c[i].types[k].cache.valid ? &r->c[i].types[k].cache : NULL;
}

void crowd_stats(const Scene* s, int i, CrowdStats* out) {
    memset(out, 0, sizeof *out);
    CrowdScene* r = rt_get(s, false);
    if (!r || i < 0 || i >= r->count || !r->c[i].used) return;
    const Crowd* c = &r->c[i];
    out->agents = c->n;
    out->types = c->d.type_count;
    out->sim_frame = c->sim_frame;
    out->baked = c->baked;
    out->ms_step = c->ms_step;
    out->ms_poses = c->ms_poses;
    for (int f = 0; f < c->nframes; f++)
        if (c->frames[f]) {
            out->frames_cached++;
            out->memory += sizeof(CrowdAgentFrame) * (size_t)c->n;
        }
    out->memory += (sizeof(Agent) * 2) * (size_t)c->cap;
    for (int k = 0; k < c->d.type_count; k++) out->memory += c->types[k].cache.memory;
    snprintf(out->warning, sizeof out->warning, "%s", c->d.warning);
    out->fleeing = c->fleeing;
    if (c->hz) {
        CrowdHazardStats hs = crowd_hazard_stats(c->hz);
        out->fire_cells = hs.fire_cells, out->water_cells = hs.water_cells;
        out->gas_domains = hs.gas_domains, out->liquid_domains = hs.liquid_domains;
        out->ms_hazard = hs.ms;
    }
}

void crowd_evaluate(Scene* s) {
    CrowdScene* r = ready(s);
    if (!r) return;
    for (int i = 0; i < r->count; i++) {
        Crowd* c = &r->c[i];
        if (!c->used) continue;
        int f = s->frame_current;
        int want = f < c->d.start ? c->d.start : (f > c->d.end ? c->d.end : f);
        if (want > c->sim_frame) {
            if (want == c->sim_frame + 1 || !sim_deferred()) advance(s, c, want, 0.0);
            else advance(s, c, want, 0.03); // a jump while the UI waits: some now, the rest by sim_background_tick
        }
        show(c, f);
    }
}

int crowd_catch_up(Scene* s, int frame) {
    CrowdScene* r = ready(s);
    if (!r) return 0;
    int n = 0;
    for (int i = 0; i < r->count; i++)
        if (r->c[i].used) n += advance(s, &r->c[i], frame, 0.0);
    return n;
}

void crowd_reset(Scene* s, int i) {
    CrowdScene* r = rt_get(s, false);
    if (!r) return;
    for (int k = 0; k < r->count; k++)
        if ((i < 0 || k == i) && r->c[k].used && !r->c[k].baked) r->c[k].key = 0; // made again at the next evaluation
}

bool crowd_bake(Scene* s, int i, int task_id, char* err, int cap) {
    Crowd* c = crowd_of(s, i);
    if (!c) {
        if (err && cap > 0) snprintf(err, (size_t)cap, "%s", TR("Nada para o bake."));
        return false;
    }
    if (c->baked) return true;
    int total = c->d.end - c->d.start;
    bool disk = c->d.disk;
    float share = disk ? 0.7f : 1.0f; // on disk: the writing is the rest of the bar
    while (c->sim_frame < c->d.end) {
        if (!step_frame(s, c)) break;
        task_set_progress(task_id, total > 0 ? share * (float)(c->sim_frame - c->d.start) / (float)total : share);
        if (task_cancel_requested(task_id)) {
            if (err && cap > 0) snprintf(err, (size_t)cap, "%s", TR("Bake cancelado."));
            return false;
        }
    }
    if (disk) { // every frame into the folder (header last: a bake cut short is not read back)
        char dir[1024];
        crowd_dir(s, &c->d, dir, sizeof dir);
        crowd_cache_delete(dir);
        bool ok = true;
        for (int fi = 0; ok && fi < c->nframes; fi++) {
            ok = c->frames[fi] && crowd_cache_write_frame(dir, c->d.start + fi, c->frames[fi], c->n);
            task_set_progress(task_id, share + (1.0f - share) * (float)(fi + 1) / (float)c->nframes);
            if (task_cancel_requested(task_id)) {
                crowd_cache_delete(dir);
                if (err && cap > 0) snprintf(err, (size_t)cap, "%s", TR("Bake cancelado."));
                return false;
            }
        }
        ok = ok && crowd_cache_write_header(dir, c->key, c->d.start, c->d.end, c->n);
        if (!ok) {
            crowd_cache_delete(dir);
            if (err && cap > 0) snprintf(err, (size_t)cap, TR("Não foi possível gravar o cache em %s"), dir);
            return false;
        }
        snprintf(c->disk_dir, sizeof c->disk_dir, "%s", dir);
    }
    c->baked = true;
    return true;
}

void crowd_free_bake(Scene* s, int i) {
    CrowdScene* r = rt_get(s, false);
    if (!r) return;
    for (int k = 0; k < r->count; k++)
        if ((i < 0 || k == i) && r->c[k].used) {
            Crowd* c = &r->c[k];
            if (c->d.disk || c->from_disk) { // Blender's Free Bake: the files go too
                char dir[1024];
                crowd_dir(s, &c->d, dir, sizeof dir);
                crowd_cache_delete(dir);
                if (c->disk_dir[0] && strcmp(c->disk_dir, dir) != 0) crowd_cache_delete(c->disk_dir);
            }
            c->baked = false;
            c->from_disk = false;
            c->disk_dir[0] = 0;
            c->key = 0;
        }
}

bool crowd_cache_path(const Scene* s, int i, char* out, int cap) {
    CrowdScene* r = rt_get(s, false);
    if (!r || i < 0 || i >= r->count || !r->c[i].used) return false;
    crowd_dir(s, &r->c[i].d, out, cap);
    return true;
}

bool crowd_from_disk(const Scene* s, int i) {
    CrowdScene* r = rt_get(s, false);
    return r && i >= 0 && i < r->count && r->c[i].used && r->c[i].from_disk;
}

const uint32_t* crowd_agent_tints(const Scene* s, int i, int agent) {
    CrowdScene* r = rt_get(s, false);
    if (!r || i < 0 || i >= r->count || !r->c[i].used || !r->c[i].tints || agent < 0 || agent >= r->c[i].n) return NULL;
    return r->c[i].tints + (size_t)agent * CROWD_MAX_TINTS;
}

void crowd_nav_stats(const Scene* s, int i, CrowdNavStats* out) {
    memset(out, 0, sizeof *out);
    CrowdScene* r = rt_get(s, false);
    if (r && i >= 0 && i < r->count && r->c[i].used) crowd_nav_get_stats(r->c[i].nav, out);
}

vec3 crowd_nav_direction(const Scene* s, int i, int goal, vec3 p) {
    CrowdScene* r = rt_get(s, false);
    return r && i >= 0 && i < r->count && r->c[i].used ? crowd_nav_dir(r->c[i].nav, goal, p) : v3(0, 0, 0);
}

float crowd_nav_distance(const Scene* s, int i, int goal, vec3 p) {
    CrowdScene* r = rt_get(s, false);
    return r && i >= 0 && i < r->count && r->c[i].used ? crowd_nav_dist(r->c[i].nav, goal, p) : 1e30f;
}

bool crowd_nav_walkable(const Scene* s, int i, vec3 p) {
    CrowdScene* r = rt_get(s, false);
    return r && i >= 0 && i < r->count && r->c[i].used && crowd_nav_is_walkable(r->c[i].nav, p);
}

void crowd_nav_debug(const Scene* s, const CrowdDebugVert** tris, int* ntris, const CrowdDebugVert** lines, int* nlines) {
    *tris = *lines = NULL;
    *ntris = *nlines = 0;
    CrowdScene* r = rt_get(s, false);
    for (int i = 0; r && i < r->count; i++) { // the first crowd that shows its navmesh
        Crowd* c = &r->c[i];
        if (!c->used || !c->nav || !c->d.nav_show) continue;
        if (!c->dbg_tris || c->dbg_flow != c->d.nav_flow) {
            free(c->dbg_tris), free(c->dbg_lines);
            crowd_nav_draw(c->nav, c->d.nav_flow, &c->dbg_tris, &c->dbg_ntris, &c->dbg_lines, &c->dbg_nlines);
            c->dbg_flow = c->d.nav_flow;
        }
        *tris = c->dbg_tris, *ntris = c->dbg_ntris;
        *lines = c->dbg_lines, *nlines = c->dbg_nlines;
        return;
    }
}

void crowd_scene_freed(Scene* s) { crowd_runtime_reset(s); }

uint64_t crowd_display_key(const Scene* s) {
    CrowdScene* r = rt_get(s, false);
    if (!r || !r->count) return 0;
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < r->count; i++) {
        const Crowd* c = &r->c[i];
        h = fnv(h, &c->key, sizeof c->key);
        h = fnv(h, &c->shown_frame, sizeof c->shown_frame);
        h = fnv(h, &c->shown_n, sizeof c->shown_n);
        h = fnv(h, &c->look_rev, sizeof c->look_rev); // the colors
        for (int k = 0; k < c->d.type_count; k++) h = fnv(h, &c->types[k].cache.revision, sizeof(uint32_t));
    }
    return h;
}

// --- The simulation type ---------------------------------------------------------------------------------------------

static int st_count(const Scene* s) { return crowd_count(s); }
static void st_instance(const Scene* s, int i, char* name, int cap, int* object) {
    *object = -1;
    int nodes[MAX_CROWDS];
    int n = s->crowd_tree ? crowd_sim_nodes(s->crowd_tree, nodes, MAX_CROWDS) : 0;
    const Node* nd = i >= 0 && i < n ? &s->crowd_tree->nodes[nodes[i]] : NULL;
    if (nd && nd->label[0]) snprintf(name, (size_t)cap, "%s", nd->label);
    else snprintf(name, (size_t)cap, TR("Multidão %d"), i + 1);
}
static int st_frame_states(const Scene* s, int i, int start, int count, uint8_t* out) {
    CrowdScene* r = rt_get(s, false);
    const Crowd* c = r && i >= 0 && i < r->count && r->c[i].used ? &r->c[i] : NULL;
    for (int k = 0; k < count; k++) {
        int f = start + k, fi = c ? f - c->d.start : -1;
        out[k] = c && fi >= 0 && fi < c->nframes && (c->frames[fi] || c->from_disk) ? (c->baked ? SIM_FRAME_BAKED : SIM_FRAME_CACHED) : SIM_FRAME_NONE;
    }
    return count;
}
static void st_stats(const Scene* s, int i, SimStats* out) {
    memset(out, 0, sizeof *out);
    CrowdStats cs;
    crowd_stats(s, i, &cs);
    out->elements = cs.agents;
    out->frames_cached = cs.frames_cached;
    out->memory = cs.memory;
    out->ms_step = cs.ms_step;
    out->baked = cs.baked;
    snprintf(out->info, sizeof out->info, TR("%d agentes, %d tipos"), cs.agents, cs.types);
}
static int st_pending(Scene* s, int frame) {
    CrowdScene* r = rt_get(s, false);
    if (!r) return INT_MAX;
    int first = INT_MAX;
    for (int i = 0; i < r->count; i++) {
        const Crowd* c = &r->c[i];
        if (!c->used) continue;
        int want = frame > c->d.end ? c->d.end : frame;
        if (want > c->sim_frame && c->sim_frame + 1 < first) first = c->sim_frame + 1;
    }
    return first;
}
static void st_reset(Scene* s, int i) { crowd_reset(s, i); }

void crowd_sim_register(void) {
    static const SimType t = { "CROWD", N_("Multidões"), 0, SIM_STAGE_FIELDS, 98, st_count, st_instance, crowd_evaluate,
                               crowd_catch_up, st_reset, crowd_bake, crowd_free_bake, st_frame_states, st_stats,
                               crowd_scene_freed, st_pending, NULL };
    sim_type_register(&t);
}

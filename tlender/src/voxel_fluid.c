// Voxel fluids in the scene (voxel_fluid.h): the Voxel Fluid modifier's settings by name, the domains' runtime (the
// block grid in the domain's own space, the sources and obstacles voxelized from their evaluated meshes, the exact
// frames run-length coded in the cache, the bake), the domain's mesh made of the blocks of the shown frame and the
// SimType "VOXEL". The cellular automata are in voxel_fluid_solver.c.
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nla.h"
#include "anim.h"
#include "i18n.h"
#include "icons_raster.h"
#include "mesh_attr.h"
#include "modifier.h"
#include "modifier_types.h"
#include "platform.h"
#include "rigidbody.h"
#include "scene.h"
#include "sim.h"
#include "tasks.h"
#include "voxel_fluid.h"

#define VOX_MESH_KEY 0x564F58454C530000ull // "VOXELS": the domain's deformed copy is the blocks
#define VOX_MAX_CELLS (8u << 20)          // blocks in a domain at most (the block grows past it)

// ---------------------------------------------------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------------------------------------------------

void vox_settings_defaults(VoxelFluidSettings* vs, int role) {
    memset(vs, 0, sizeof *vs);
    vs->uid = vox_new_uid();
    vs->role = (uint8_t)(role >= 0 && role < VOX_ROLE_COUNT ? role : VOX_DOMAIN);
    vs->block_size = 0.25f;
    vs->max_blocks = 256;
    vs->borders = VOX_BORDER_ALL & ~32u; // the top open: the gas leaves by it
    vs->collide_all = true;
    vs->liquid_rule = VOX_RULE_LEVELS;
    vs->liquid_reach = 7;
    vs->liquid_search = 4;
    vs->liquid_rate = 4.0f;
    vs->infinite_sources = true;
    vs->liquid_flow = 1.0f;
    vs->gas_rate = 10.0f;
    vs->gas_buoyancy = 0.5f;
    vs->gas_spread = 0.6f;
    vs->gas_dissipation = 0.05f;
    vs->smooth_top = true;
    vs->gas_threshold = 0.05f;
    vs->frame_start = 1;
    vs->frame_end = 250;
    vs->substance = VOX_LIQUID;
    vs->emit_mode = VOX_EMIT_ALWAYS;
    vs->emit_use = true;
    vs->gas_amount = 1.0f;
    vs->obstacle_use = true;
}

uint32_t vox_new_uid(void) {
    static volatile int32_t next = 0;
    static uint32_t base;
    if (!base) base = (uint32_t)(tl_time_seconds() * 1000.0) * 2246822519u | 1u;
    return base + (uint32_t)tl_atomic_add(&next, 1) * 0x9E3779B9u;
}

const char* vox_role_name(int role) {
    static const char* const names[VOX_ROLE_COUNT] = { N_("Domínio"), N_("Fonte"), N_("Obstáculo") };
    return role >= 0 && role < VOX_ROLE_COUNT ? names[role] : "?";
}

typedef enum VpKind { VP_BOOL, VP_INT, VP_FLOAT, VP_U8, VP_ENUM } VpKind;
typedef struct VoxParam {
    const char* name;
    VpKind kind;
    size_t off;
    const char* enums; // VP_ENUM: names separated by ',' in value order
} VoxParam;
#define VO(f) offsetof(VoxelFluidSettings, f)
static const VoxParam VPARAMS[] = {
    { "uid", VP_INT, VO(uid), NULL },
    { "role", VP_ENUM, VO(role), "DOMAIN,SOURCE,OBSTACLE" },
    { "block_size", VP_FLOAT, VO(block_size), NULL },
    { "max_blocks", VP_INT, VO(max_blocks), NULL },
    { "borders", VP_U8, VO(borders), NULL },
    { "collide_all", VP_BOOL, VO(collide_all), NULL },
    { "liquid_rule", VP_ENUM, VO(liquid_rule), "LEVELS,MASS" },
    { "liquid_reach", VP_INT, VO(liquid_reach), NULL },
    { "liquid_search", VP_INT, VO(liquid_search), NULL },
    { "liquid_rate", VP_FLOAT, VO(liquid_rate), NULL },
    { "infinite_sources", VP_BOOL, VO(infinite_sources), NULL },
    { "liquid_flow", VP_FLOAT, VO(liquid_flow), NULL },
    { "gas_rate", VP_FLOAT, VO(gas_rate), NULL },
    { "gas_buoyancy", VP_FLOAT, VO(gas_buoyancy), NULL },
    { "gas_spread", VP_FLOAT, VO(gas_spread), NULL },
    { "gas_dissipation", VP_FLOAT, VO(gas_dissipation), NULL },
    { "smooth_top", VP_BOOL, VO(smooth_top), NULL },
    { "gas_threshold", VP_FLOAT, VO(gas_threshold), NULL },
    { "frame_start", VP_INT, VO(frame_start), NULL },
    { "frame_end", VP_INT, VO(frame_end), NULL },
    { "substance", VP_ENUM, VO(substance), "LIQUID,GAS" },
    { "emit_mode", VP_ENUM, VO(emit_mode), "ALWAYS,ONCE,DRAIN" },
    { "emit_use", VP_BOOL, VO(emit_use), NULL },
    { "gas_amount", VP_FLOAT, VO(gas_amount), NULL },
    { "obstacle_use", VP_BOOL, VO(obstacle_use), NULL },
};
#define VPARAM_COUNT ((int)(sizeof VPARAMS / sizeof VPARAMS[0]))

static int enum_index(const char* list, const char* v) {
    int i = 0;
    size_t n = strlen(v);
    for (const char* p = list; *p;) {
        const char* e = strchr(p, ',');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len == n && strncmp(p, v, n) == 0) return i;
        if (!e) break;
        p = e + 1;
        i++;
    }
    return -1;
}

static void enum_name(const char* list, int idx, char* out, size_t cap) {
    const char* p = list;
    for (int i = 0; i < idx && p; i++) {
        p = strchr(p, ',');
        if (p) p++;
    }
    if (!p) p = "";
    const char* e = strchr(p, ',');
    size_t len = e ? (size_t)(e - p) : strlen(p);
    snprintf(out, cap, "%.*s", (int)len, p);
}

bool vox_set_param(VoxelFluidSettings* vs, const char* name, const char* value) {
    for (int i = 0; i < VPARAM_COUNT; i++) {
        const VoxParam* d = &VPARAMS[i];
        if (strcmp(d->name, name) != 0) continue;
        char* p = (char*)vs + d->off;
        switch (d->kind) {
        case VP_BOOL: *(bool*)p = atoi(value) != 0; return true;
        case VP_INT:
            if (d->off == VO(uid)) *(uint32_t*)p = (uint32_t)strtoul(value, NULL, 10);
            else *(int*)p = (int)strtol(value, NULL, 10);
            return true;
        case VP_FLOAT: *(float*)p = (float)atof(value); return true;
        case VP_U8: *(uint8_t*)p = (uint8_t)atoi(value); return true;
        case VP_ENUM: {
            int k = enum_index(d->enums, value);
            if (k < 0) k = atoi(value);
            *(uint8_t*)p = (uint8_t)k;
            return true;
        }
        }
    }
    return false;
}

int vox_params(const VoxelFluidSettings* vs, char* out, int cap) {
    int n = 0;
    if (cap > 0) out[0] = '\0';
    for (int i = 0; i < VPARAM_COUNT; i++) {
        const VoxParam* d = &VPARAMS[i];
        const char* p = (const char*)vs + d->off;
        char v[64];
        switch (d->kind) {
        case VP_BOOL: snprintf(v, sizeof v, "%d", *(const bool*)p ? 1 : 0); break;
        case VP_INT:
            if (d->off == VO(uid)) snprintf(v, sizeof v, "%u", *(const uint32_t*)p);
            else snprintf(v, sizeof v, "%d", *(const int*)p);
            break;
        case VP_FLOAT: snprintf(v, sizeof v, "%.9g", *(const float*)p); break;
        case VP_U8: snprintf(v, sizeof v, "%d", *(const uint8_t*)p); break;
        case VP_ENUM: enum_name(d->enums, *(const uint8_t*)p, v, sizeof v); break;
        }
        int w = snprintf(out + n, (size_t)(cap > n ? cap - n : 0), "%s%s=%s", n ? ";" : "", d->name, v);
        if (w < 0 || n + w >= cap) break;
        n += w;
    }
    return n;
}

// ---------------------------------------------------------------------------------------------------------------------
// The modifier in the scene
// ---------------------------------------------------------------------------------------------------------------------

int vox_modifier_of(const Scene* s, int object) { return mods_find(s, object, MOD_VOXEL_FLUID); }

VoxelFluidSettings* vox_settings_of(Scene* s, int object) {
    int m = vox_modifier_of(s, object);
    return m >= 0 ? &s->mods.items[m].voxel : NULL;
}

int vox_add(Scene* s, int object, int role) {
    int m = vox_modifier_of(s, object);
    if (m < 0) m = mods_add(s, object, MOD_VOXEL_FLUID);
    if (m < 0) return -1;
    VoxelFluidSettings* vs = &s->mods.items[m].voxel;
    if (vs->role != role) {
        uint32_t uid = vs->uid;
        vox_settings_defaults(vs, role);
        vs->uid = uid;
    }
    if (role == VOX_DOMAIN) {
        vs->frame_start = s->frame_start;
        vs->frame_end = s->frame_end;
    }
    mods_touch(s);
    return m;
}

void vox_remove(Scene* s, int object) {
    int m = vox_modifier_of(s, object);
    if (m >= 0) mods_remove(s, m);
}

int vox_domain_count(const Scene* s) {
    int n = 0;
    for (int i = 0; i < s->mods.count; i++) n += s->mods.items[i].type == MOD_VOXEL_FLUID && s->mods.items[i].voxel.role == VOX_DOMAIN;
    return n;
}

int vox_domain_object(const Scene* s, int idx) {
    int n = 0;
    for (int i = 0; i < s->mods.count; i++)
        if (s->mods.items[i].type == MOD_VOXEL_FLUID && s->mods.items[i].voxel.role == VOX_DOMAIN && n++ == idx)
            return s->mods.items[i].object;
    return -1;
}

static int domain_modifier(const Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return -1;
    int m = vox_modifier_of(s, object);
    return m >= 0 && s->mods.items[m].voxel.role == VOX_DOMAIN ? m : -1;
}

bool vox_is_domain(const Scene* s, int object) { return domain_modifier(s, object) >= 0; }

void vox_touch(Scene* s, int object) {
    (void)object;
    mods_touch(s);
}

// ---------------------------------------------------------------------------------------------------------------------
// Runtime
// ---------------------------------------------------------------------------------------------------------------------

typedef struct VoxFrame {
    bool present, outdated, baked;
    uint8_t* data;              // the exact state, run-length coded (frame_encode)
    size_t bytes;
    uint32_t version;
} VoxFrame;

typedef struct VoxDomain {
    const Scene* scene;
    uint32_t uid;
    bool seen;
    uint64_t key;               // what the frames were simulated with (settings, sources, obstacles)
    // the grid, in the domain's own space: block (i, j, k) spans lo + (i, j, k) * h .. + h
    int dims[3];
    vec3 lo, h;
    float block;                // m
    VoxGrid g;                  // the live state (sim_frame)
    uint8_t* static_solid;      // the obstacles that don't move (made again when the key changes)
    bool static_ok;
    bool sim_ok;
    int sim_frame;
    // cache
    int first;                  // frames[0] is this frame
    VoxFrame* frames;
    int frame_count;
    size_t bytes;
    bool baked;
    // shown
    VoxGrid disp;               // the shown frame decoded (no scratch)
    int shown;
    uint64_t shown_key;
    VoxRules shown_rules;
    bool shown_have;
    VoxTotals totals;
    int quads;
    double ms_step, ms_mesh;
} VoxDomain;

static VoxDomain** g_domains;
static int g_domain_count, g_domain_cap;
static uint32_t g_frame_version;
static bool g_busy; // inside a domain's simulate_to (the scene evaluated at the frames in between)

static void frames_free(VoxDomain* d) {
    for (int i = 0; i < d->frame_count; i++) free(d->frames[i].data);
    free(d->frames);
    d->frames = NULL;
    d->frame_count = 0;
    d->bytes = 0;
}

static void disp_free(VoxDomain* d) {
    free(d->disp.solid), free(d->disp.lq), free(d->disp.mass), free(d->disp.gas);
    memset(&d->disp, 0, sizeof d->disp);
}

static void domain_free(VoxDomain* d) {
    frames_free(d);
    vox_grid_free(&d->g);
    disp_free(d);
    free(d->static_solid);
    free(d);
}

static VoxDomain* domain_find(const Scene* s, uint32_t uid) {
    for (int i = 0; i < g_domain_count; i++)
        if (g_domains[i]->scene == s && g_domains[i]->uid == uid) return g_domains[i];
    return NULL;
}

static VoxDomain* domain_get(const Scene* s, uint32_t uid) {
    VoxDomain* d = domain_find(s, uid);
    if (d) return d;
    if (g_domain_count == g_domain_cap) {
        int cap = g_domain_cap ? g_domain_cap * 2 : 8;
        VoxDomain** p = realloc(g_domains, sizeof *p * (size_t)cap);
        if (!p) return NULL;
        g_domains = p, g_domain_cap = cap;
    }
    d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->scene = s;
    d->uid = uid;
    d->shown = INT_MIN;
    d->sim_frame = INT_MIN;
    g_domains[g_domain_count++] = d;
    return d;
}

static void domain_remove_at(int i) {
    domain_free(g_domains[i]);
    g_domains[i] = g_domains[--g_domain_count];
}

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

// The settings that change the simulation (not the drawing ones)
static uint64_t settings_key(uint64_t h, const VoxelFluidSettings* vs) {
    VoxelFluidSettings c = *vs;
    c.uid = 0;
    c.smooth_top = false;
    c.gas_threshold = 0.0f;
    return fnv(h, &c, sizeof c);
}

static bool modifier_on(const Modifier* md) { return (md->flags & MODF_VIEWPORT) != 0; }

static bool object_moves(const Scene* s, const Object* o) {
    if (o->parent >= 0 || o->rigid.type == RB_ACTIVE) return true;
    for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++)
        if (o->layer_action[l] >= 0) return true;
    if (nla_object_has(s, (int)(o - s->objects))) return true; // NLA strips
    if (o->mesh >= 0 && s->meshes[o->mesh].deform_on) return true; // an armature, a shape key, a simulation
    int idx = (int)(o - s->objects);
    int mods[TL_MOD_MAX_PER_OBJECT];
    int n = mods_of_object(s, idx, mods, TL_MOD_MAX_PER_OBJECT);
    for (int k = 0; k < n && k < TL_MOD_MAX_PER_OBJECT; k++)
        if (s->mods.items[mods[k]].type != MOD_VOXEL_FLUID) return true; // its stack may change it every frame
    return false;
}

// The domain's local box (its stored mesh's bounds) and world matrix
static bool domain_local_box(const Scene* s, int object, vec3* lo, vec3* hi) {
    const Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0) return false;
    const Mesh* m = &s->meshes[o->mesh];
    if (!m->vert_count) return false;
    *lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), *hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (uint32_t v = 0; v < m->vert_count; v++) *lo = v3_min(*lo, m->co[v]), *hi = v3_max(*hi, m->co[v]);
    return hi->x > lo->x && hi->y > lo->y && hi->z > lo->z;
}

// A mesh that is solid for the domain when "every mesh is solid" is on: visible, drawn solid, rendered, not a voxel
// fluid itself, not a simulation's own mesh, touching the domain
static bool solid_candidate(const Scene* s, int i, int domain_object, vec3 wlo, vec3 whi) {
    const Object* o = &s->objects[i];
    if (i == domain_object || o->type != OBJ_MESH || o->mesh < 0 || !o->visible || o->hide) return false;
    if (o->display_type != DISPLAY_SOLID || o->hide_render) return false;
    if (vox_modifier_of(s, i) >= 0) return false;
    if (sim_owns_mesh(s, i)) return false;
    vec3 a, b;
    object_world_bounds(s, o, &a, &b);
    return a.x <= whi.x && b.x >= wlo.x && a.y <= whi.y && b.y >= wlo.y && a.z <= whi.z && b.z >= wlo.z;
}

static void domain_world_box(const Scene* s, int object, vec3 lo, vec3 hi, vec3* wlo, vec3* whi) {
    mat4 w = object_matrix(&s->objects[object]);
    *wlo = v3(FLT_MAX, FLT_MAX, FLT_MAX), *whi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (int c = 0; c < 8; c++) {
        vec3 p = mat4_mul_point(w, v3((c & 1) ? hi.x : lo.x, (c & 2) ? hi.y : lo.y, (c & 4) ? hi.z : lo.z));
        *wlo = v3_min(*wlo, p), *whi = v3_max(*whi, p);
    }
}

static uint64_t object_key(uint64_t h, const Scene* s, int i, bool static_only_place) {
    const Object* o = &s->objects[i];
    h = fnv(h, &i, sizeof i);
    if (o->mesh >= 0) h = fnv(h, &s->meshes[o->mesh].revision, sizeof(uint32_t));
    if (!object_moves(s, o) || !static_only_place) {
        h = fnv(h, &o->loc, sizeof o->loc), h = fnv(h, &o->rot, sizeof o->rot), h = fnv(h, &o->scale, sizeof o->scale);
    }
    bool mv = object_moves(s, o);
    return fnv(h, &mv, sizeof mv);
}

static uint64_t domain_key(const Scene* s, int object, const VoxelFluidSettings* vs) {
    uint64_t h = settings_key(1469598103934665603ull, vs);
    vec3 lo, hi;
    if (domain_local_box(s, object, &lo, &hi)) {
        h = fnv(h, &lo, sizeof lo), h = fnv(h, &hi, sizeof hi);
        const Object* o = &s->objects[object];
        h = fnv(h, &o->scale, sizeof o->scale); // the block size in meters follows the domain's scale
        vec3 wlo, whi;
        domain_world_box(s, object, lo, hi, &wlo, &whi);
        if (vs->collide_all)
            for (int i = 0; i < s->object_count; i++)
                if (solid_candidate(s, i, object, wlo, whi)) h = object_key(h, s, i, true);
    }
    h = fnv(h, &s->fps, sizeof s->fps);
    for (int i = 0; i < s->mods.count; i++) { // the sources and obstacles (their motion is in the frames, not the key)
        const Modifier* md = &s->mods.items[i];
        if (md->type != MOD_VOXEL_FLUID || md->voxel.role == VOX_DOMAIN) continue;
        h = settings_key(h, &md->voxel);
        uint32_t f = md->flags & (MODF_VIEWPORT | MODF_RENDER);
        h = fnv(h, &f, sizeof f);
        h = object_key(h, s, md->object, true);
    }
    return h;
}

// ---------------------------------------------------------------------------------------------------------------------
// The grid of a domain and the voxelization of the sources and obstacles
// ---------------------------------------------------------------------------------------------------------------------

static bool prepare_grid(VoxDomain* d, const Scene* s, int object, const VoxelFluidSettings* vs) {
    vec3 lo, hi;
    if (!domain_local_box(s, object, &lo, &hi)) return false;
    mat4 w = object_matrix(&s->objects[object]);
    vec3 o0 = mat4_mul_point(w, lo);
    float ext_l[3] = { hi.x - lo.x, hi.y - lo.y, hi.z - lo.z }, ext_w[3];
    for (int a = 0; a < 3; a++) {
        vec3 p = lo;
        if (a == 0) p.x = hi.x;
        else if (a == 1) p.y = hi.y;
        else p.z = hi.z;
        ext_w[a] = v3_len(v3_sub(mat4_mul_point(w, p), o0));
    }
    float block = vs->block_size > 1e-4f ? vs->block_size : 1e-4f;
    float longest = fmaxf(ext_w[0], fmaxf(ext_w[1], ext_w[2]));
    int maxb = vs->max_blocks < 1 ? 1 : vs->max_blocks > 1024 ? 1024 : vs->max_blocks;
    if (longest / block > (float)maxb) block = longest / (float)maxb;
    int dims[3];
    for (int pass = 0; pass < 8; pass++) {
        for (int a = 0; a < 3; a++) {
            int n = (int)floorf(ext_w[a] / block + 0.5f);
            dims[a] = n < 1 ? 1 : n;
        }
        if ((size_t)dims[0] * (size_t)dims[1] * (size_t)dims[2] <= VOX_MAX_CELLS) break;
        block *= 1.26f; // about half the blocks
    }
    d->block = block;
    vec3 h = v3(ext_l[0] / (float)dims[0], ext_l[1] / (float)dims[1], ext_l[2] / (float)dims[2]);
    if (d->g.nx != dims[0] || d->g.ny != dims[1] || d->g.nz != dims[2] || !d->g.solid) {
        vox_grid_free(&d->g);
        if (!vox_grid_alloc(&d->g, dims[0], dims[1], dims[2])) return false;
        free(d->static_solid);
        d->static_solid = calloc((size_t)dims[0] * dims[1] * dims[2], 1);
        if (!d->static_solid) return false;
        d->static_ok = false;
        d->sim_ok = false;
    }
    if (v3_len(v3_sub(lo, d->lo)) > 0.0f || v3_len(v3_sub(h, d->h)) > 0.0f) d->static_ok = false;
    d->dims[0] = dims[0], d->dims[1] = dims[1], d->dims[2] = dims[2];
    d->lo = lo, d->h = h;
    return true;
}

static float point_tri_dist2(vec3 p, vec3 a, vec3 b, vec3 c) {
    // Ericson's closest point on a triangle
    vec3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_sub(p, a);
    float d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    vec3 q;
    if (d1 <= 0.0f && d2 <= 0.0f) q = a;
    else {
        vec3 bp = v3_sub(p, b);
        float d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
        if (d3 >= 0.0f && d4 <= d3) q = b;
        else {
            float vc = d1 * d4 - d3 * d2;
            if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) q = v3_add(a, v3_scale(ab, d1 / (d1 - d3)));
            else {
                vec3 cp = v3_sub(p, c);
                float d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
                if (d6 >= 0.0f && d5 <= d6) q = c;
                else {
                    float vb = d5 * d2 - d1 * d6;
                    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) q = v3_add(a, v3_scale(ac, d2 / (d2 - d6)));
                    else {
                        float va = d3 * d6 - d5 * d4;
                        if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f)
                            q = v3_add(b, v3_scale(v3_sub(c, b), (d4 - d3) / ((d4 - d3) + (d5 - d6))));
                        else {
                            float den = 1.0f / (va + vb + vc);
                            q = v3_add(a, v3_add(v3_scale(ab, vb * den), v3_scale(ac, vc * den)));
                        }
                    }
                }
            }
        }
    }
    vec3 dd = v3_sub(p, q);
    return v3_dot(dd, dd);
}

static int cmp_float(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y;
}

static inline bool tri_hits_column(vec3 a, vec3 b, vec3 c, float px, float py, float* z) {
    float w0 = (b.x - a.x) * (py - a.y) - (b.y - a.y) * (px - a.x);
    float w1 = (c.x - b.x) * (py - b.y) - (c.y - b.y) * (px - b.x);
    float w2 = (a.x - c.x) * (py - c.y) - (a.y - c.y) * (px - c.x);
    if (!((w0 >= 0 && w1 >= 0 && w2 >= 0) || (w0 <= 0 && w1 <= 0 && w2 <= 0))) return false;
    float sum = w0 + w1 + w2;
    if (fabsf(sum) < 1e-12f) return false;
    *z = (w1 * a.z + w2 * b.z + w0 * c.z) / sum; // w1 weighs a, w2 weighs b, w0 weighs c
    return true;
}

// Marks the blocks of an object in mask (bit), Minecraft style: a block is the object's when its center is inside it
// (parity of vertical rays through the centers: a closed mesh). Where the object is thinner than a block (a plane, a
// thin wall: no center inside around it), the blocks its surface passes through (within half a block of the center,
// on one side when it lies exactly between two) are marked too, so the fluid never leaks through. In the grid's units.
static void voxelize(const VoxDomain* d, const Scene* s, int object, uint8_t* mask, uint8_t bit) {
    const Object* o = &s->objects[object];
    const Mesh* m = object_eval_mesh(s, o);
    if (!m || !m->tri_count || !m->rverts) return;
    const Object* dob = NULL;
    for (int i = 0; i < s->mods.count && !dob; i++) {
        const Modifier* md = &s->mods.items[i];
        if (md->type == MOD_VOXEL_FLUID && md->voxel.uid == d->uid) dob = &s->objects[md->object];
    }
    if (!dob) return;
    mat4 inv;
    if (!mat4_inverse(object_matrix(dob), &inv)) return;
    mat4 x = mat4_mul(inv, object_matrix(o));
    int nx = d->dims[0], ny = d->dims[1], nz = d->dims[2];
    size_t cols = (size_t)nx * ny, n = cols * (size_t)nz;
    vec3* gp = malloc(sizeof *gp * m->rvert_count);
    int* count = calloc(cols + 1, sizeof *count);
    int* start = malloc(sizeof *start * (cols + 1));
    uint8_t* inside = calloc(n, 1);
    if (!gp || !count || !start || !inside) {
        free(gp), free(count), free(start), free(inside);
        return;
    }
    for (uint32_t v = 0; v < m->rvert_count; v++) {
        vec3 p = mat4_mul_point(x, v3(m->rverts[v].pos[0], m->rverts[v].pos[1], m->rverts[v].pos[2]));
        gp[v] = v3((p.x - d->lo.x) / d->h.x, (p.y - d->lo.y) / d->h.y, (p.z - d->lo.z) / d->h.z);
    }
    // 1. the inside: each column's crossings (counted, then gathered), sorted, the centers between pairs
    const float ox = 1.3e-4f, oy = 2.7e-4f; // off the centers: a ray through an edge counts once
    for (int pass = 0; pass < 2; pass++) {
        float* zs = NULL;
        if (pass == 1) {
            size_t total = 0;
            for (size_t c = 0; c < cols; c++) start[c] = (int)total, total += (size_t)count[c];
            if (!total) break;
            zs = malloc(sizeof *zs * total);
            if (!zs) break;
            memset(count, 0, sizeof *count * cols);
        }
        for (uint32_t t = 0; t < m->tri_count; t++) {
            vec3 a = gp[m->rindices[3 * t]], b = gp[m->rindices[3 * t + 1]], c = gp[m->rindices[3 * t + 2]];
            vec3 mn = v3_min(a, v3_min(b, c)), mx = v3_max(a, v3_max(b, c));
            int i0 = (int)ceilf(mn.x - 0.5f - ox), i1 = (int)floorf(mx.x - 0.5f - ox);
            int j0 = (int)ceilf(mn.y - 0.5f - oy), j1 = (int)floorf(mx.y - 0.5f - oy);
            for (int j = j0 < 0 ? 0 : j0; j <= j1 && j < ny; j++)
                for (int i = i0 < 0 ? 0 : i0; i <= i1 && i < nx; i++) {
                    float z;
                    if (!tri_hits_column(a, b, c, i + 0.5f + ox, j + 0.5f + oy, &z)) continue;
                    size_t col = (size_t)j * nx + i;
                    if (pass == 1) zs[start[col] + count[col]] = z;
                    count[col]++;
                }
        }
        if (pass == 1) {
            for (size_t col = 0; col < cols; col++) {
                int cn = count[col];
                if (cn < 2) continue;
                float* z = zs + start[col];
                qsort(z, (size_t)cn, sizeof *z, cmp_float);
                int i = (int)(col % (size_t)nx), j = (int)(col / (size_t)nx);
                for (int p = 0; p + 1 < cn; p += 2)
                    for (int k = (int)ceilf(z[p] - 0.5f); k <= (int)floorf(z[p + 1] - 0.5f); k++)
                        if (k >= 0 && k < nz) inside[((size_t)k * ny + j) * nx + i] = 1;
            }
            free(zs);
        }
    }
    // 2. the thin parts: blocks the surface passes through with no inside block on either side along its normal
    for (uint32_t t = 0; t < m->tri_count; t++) {
        vec3 a = gp[m->rindices[3 * t]], b = gp[m->rindices[3 * t + 1]], c = gp[m->rindices[3 * t + 2]];
        vec3 nrm = v3_cross(v3_sub(b, a), v3_sub(c, a));
        int ax = fabsf(nrm.x) >= fabsf(nrm.y) && fabsf(nrm.x) >= fabsf(nrm.z) ? 0 : fabsf(nrm.y) >= fabsf(nrm.z) ? 1 : 2;
        vec3 mn = v3_min(a, v3_min(b, c)), mx = v3_max(a, v3_max(b, c));
        int i0 = (int)floorf(mn.x - 0.5f), i1 = (int)floorf(mx.x + 0.5f);
        int j0 = (int)floorf(mn.y - 0.5f), j1 = (int)floorf(mx.y + 0.5f);
        int k0 = (int)floorf(mn.z - 0.5f), k1 = (int)floorf(mx.z + 0.5f);
        if (i1 < 0 || j1 < 0 || k1 < 0 || i0 >= nx || j0 >= ny || k0 >= nz) continue;
        if (i0 < 0) i0 = 0;
        if (j0 < 0) j0 = 0;
        if (k0 < 0) k0 = 0;
        if (i1 >= nx) i1 = nx - 1;
        if (j1 >= ny) j1 = ny - 1;
        if (k1 >= nz) k1 = nz - 1;
        size_t step = ax == 0 ? 1 : ax == 1 ? (size_t)nx : cols;
        for (int k = k0; k <= k1; k++)
            for (int j = j0; j <= j1; j++)
                for (int i = i0; i <= i1; i++) {
                    size_t ci = ((size_t)k * ny + j) * nx + i;
                    if (inside[ci] || (mask[ci] & bit)) continue;
                    // the point a hair off the center: a surface right between two blocks takes one of them
                    if (point_tri_dist2(v3(i + 0.5f + 1e-3f, j + 0.5f + 2e-3f, k + 0.5f + 3e-3f), a, b, c) >= 0.25f) continue;
                    int coord = ax == 0 ? i : ax == 1 ? j : k, lim = ax == 0 ? nx : ax == 1 ? ny : nz;
                    bool lo_in = coord > 0 && inside[ci - step], hi_in = coord + 1 < lim && inside[ci + step];
                    if (!lo_in && !hi_in) mask[ci] |= bit;
                }
    }
    for (size_t c = 0; c < n; c++)
        if (inside[c]) mask[c] |= bit;
    free(inside), free(start), free(count), free(gp);
}

// The solid blocks of the frame: the obstacles that don't move (kept) and the moving ones (voxelized now)
static void build_solids(VoxDomain* d, Scene* s, int object, const VoxelFluidSettings* vs) {
    size_t n = (size_t)d->dims[0] * d->dims[1] * d->dims[2];
    vec3 lo = d->lo, hi = v3_add(d->lo, v3(d->h.x * d->dims[0], d->h.y * d->dims[1], d->h.z * d->dims[2]));
    vec3 wlo, whi;
    domain_world_box(s, object, lo, hi, &wlo, &whi);
    for (int pass = 0; pass < 2; pass++) {
        bool moving = pass == 1;
        if (!moving && d->static_ok) continue;
        uint8_t* mask = moving ? d->g.solid : d->static_solid;
        if (moving) memcpy(d->g.solid, d->static_solid, n);
        else memset(d->static_solid, 0, n);
        for (int i = 0; i < s->mods.count; i++) {
            const Modifier* md = &s->mods.items[i];
            if (md->type != MOD_VOXEL_FLUID || md->voxel.role != VOX_OBSTACLE || !md->voxel.obstacle_use || !modifier_on(md)) continue;
            if (object_moves(s, &s->objects[md->object]) == moving) voxelize(d, s, md->object, mask, 1);
        }
        if (vs->collide_all)
            for (int i = 0; i < s->object_count; i++)
                if (solid_candidate(s, i, object, wlo, whi) && object_moves(s, &s->objects[i]) == moving) voxelize(d, s, i, mask, 1);
        if (!moving) d->static_ok = true;
    }
}

// The sources of the frame on g.src (`initial`: the start frame, when the fill-once sources fill)
static void build_sources(VoxDomain* d, Scene* s, bool initial) {
    size_t n = (size_t)d->dims[0] * d->dims[1] * d->dims[2];
    memset(d->g.src, 0, n);
    memset(d->g.src_gas, 0, n);
    uint8_t* mask = d->g.tmp8;
    for (int i = 0; i < s->mods.count; i++) {
        const Modifier* md = &s->mods.items[i];
        if (md->type != MOD_VOXEL_FLUID || md->voxel.role != VOX_SOURCE || !md->voxel.emit_use || !modifier_on(md)) continue;
        const VoxelFluidSettings* vs = &md->voxel;
        if (vs->emit_mode == VOX_EMIT_ONCE && !initial) continue;
        uint8_t bit = vs->emit_mode == VOX_EMIT_DRAIN ? VOX_SRC_DRAIN : vs->substance == VOX_GAS ? VOX_SRC_GAS : VOX_SRC_LIQUID;
        memset(mask, 0, n);
        voxelize(d, s, md->object, mask, 1);
        float ga = vs->gas_amount < 0.0f ? 0.0f : vs->gas_amount > 1.0f ? 1.0f : vs->gas_amount;
        uint8_t amt = (uint8_t)(ga * 255.0f + 0.5f);
        for (size_t c = 0; c < n; c++)
            if (mask[c]) {
                d->g.src[c] |= bit;
                if (bit == VOX_SRC_GAS && d->g.src_gas[c] < amt) d->g.src_gas[c] = amt;
            }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Frames: the exact state run-length coded (runs of equal elements: uint16 count + the element)
// ---------------------------------------------------------------------------------------------------------------------

static size_t rle_encode(const void* src, size_t n, size_t esz, uint8_t* out) {
    const uint8_t* p = src;
    size_t w = 0;
    for (size_t i = 0; i < n;) {
        size_t run = 1;
        while (i + run < n && run < 65535 && memcmp(p + (i + run) * esz, p + i * esz, esz) == 0) run++;
        if (out) {
            uint16_t r16 = (uint16_t)run;
            memcpy(out + w, &r16, 2);
            memcpy(out + w + 2, p + i * esz, esz);
        }
        w += 2 + esz;
        i += run;
    }
    return w;
}

static bool rle_decode(const uint8_t* in, size_t bytes, void* dst, size_t n, size_t esz) {
    uint8_t* p = dst;
    size_t r = 0, o = 0;
    while (r + 2 + esz <= bytes && o < n) {
        uint16_t run;
        memcpy(&run, in + r, 2);
        if (!run || o + run > n) return false;
        for (uint16_t k = 0; k < run; k++) memcpy(p + (o + k) * esz, in + r + 2, esz);
        o += run;
        r += 2 + esz;
    }
    return o == n && r == bytes;
}

typedef struct VoxChan {
    const void* data;
    size_t esz;
} VoxChan;

static uint8_t* frame_encode(const VoxGrid* g, size_t* bytes) {
    size_t n = (size_t)g->nx * g->ny * g->nz;
    VoxChan ch[4] = { { g->solid, 1 }, { g->lq, 1 }, { g->mass, 2 }, { g->gas, 2 } };
    size_t len[4], total = 12;
    for (int c = 0; c < 4; c++) len[c] = rle_encode(ch[c].data, n, ch[c].esz, NULL), total += 4 + len[c];
    uint8_t* out = malloc(total);
    if (!out) return NULL;
    int32_t dims[3] = { g->nx, g->ny, g->nz };
    memcpy(out, dims, 12);
    size_t w = 12;
    for (int c = 0; c < 4; c++) {
        uint32_t l = (uint32_t)len[c];
        memcpy(out + w, &l, 4);
        rle_encode(ch[c].data, n, ch[c].esz, out + w + 4);
        w += 4 + len[c];
    }
    *bytes = total;
    return out;
}

// Into g's solid, lq, mass and gas (g's size must be the frame's)
static bool frame_decode(const uint8_t* in, size_t bytes, VoxGrid* g) {
    if (bytes < 12) return false;
    int32_t dims[3];
    memcpy(dims, in, 12);
    if (dims[0] != g->nx || dims[1] != g->ny || dims[2] != g->nz) return false;
    size_t n = (size_t)g->nx * g->ny * g->nz, r = 12;
    void* dst[4] = { g->solid, g->lq, g->mass, g->gas };
    size_t esz[4] = { 1, 1, 2, 2 };
    for (int c = 0; c < 4; c++) {
        if (r + 4 > bytes) return false;
        uint32_t l;
        memcpy(&l, in + r, 4);
        r += 4;
        if (r + l > bytes || !rle_decode(in + r, l, dst[c], n, esz[c])) return false;
        r += l;
    }
    return true;
}

static VoxFrame* frame_slot(VoxDomain* d, int frame, const VoxelFluidSettings* vs) {
    int count = vs->frame_end - vs->frame_start + 1;
    if (count < 1) count = 1;
    if (d->first != vs->frame_start || d->frame_count != count) {
        frames_free(d);
        d->frames = calloc((size_t)count, sizeof *d->frames);
        if (!d->frames) return NULL;
        d->first = vs->frame_start;
        d->frame_count = count;
        d->baked = false;
        d->sim_ok = false;
    }
    int idx = frame - d->first;
    return idx >= 0 && idx < d->frame_count ? &d->frames[idx] : NULL;
}

static void store_frame(VoxDomain* d, const VoxelFluidSettings* vs, int frame, bool baking) {
    VoxFrame* f = frame_slot(d, frame, vs);
    if (!f) return;
    size_t bytes = 0;
    uint8_t* data = frame_encode(&d->g, &bytes);
    if (!data) return;
    if (f->data) d->bytes -= f->bytes;
    free(f->data);
    f->data = data;
    f->bytes = bytes;
    f->present = true;
    f->outdated = false;
    f->baked = baking;
    f->version = ++g_frame_version;
    d->bytes += bytes;
}

// ---------------------------------------------------------------------------------------------------------------------
// Simulation
// ---------------------------------------------------------------------------------------------------------------------

// Updates in frame `frame` (since the start) at `rate` per second: the frame's share of a steady rhythm
static int updates_in(int frame, int start, float rate, float fps) {
    if (rate <= 0.0f || fps <= 0.0f || frame <= start) return 0;
    double per = (double)rate / (double)fps;
    long long a = (long long)floor((double)(frame - start) * per + 1e-9), b = (long long)floor((double)(frame - start - 1) * per + 1e-9);
    long long n = a - b;
    return n < 0 ? 0 : n > 1000 ? 1000 : (int)n;
}

static void step_frame(VoxDomain* d, Scene* s, int object, const VoxelFluidSettings* vs, int frame) {
    VoxRules r;
    vox_rules_from(vs, &r);
    build_solids(d, s, object, vs);
    build_sources(d, s, false);
    vox_clear_solids(&d->g);
    float fps = s->fps > 0.0f ? s->fps : 24.0f;
    int nl = updates_in(frame, vs->frame_start, vs->liquid_rate, fps);
    int ng = updates_in(frame, vs->frame_start, vs->gas_rate, fps);
    int steps = nl > ng ? nl : ng;
    // the two rhythms interleaved: update u of `steps` carries liquid when it crosses one of the nl marks
    for (int u = 0; u < steps; u++) {
        if (nl && (u + 1) * nl / steps != u * nl / steps) {
            vox_apply_liquid_sources(&d->g, &r);
            vox_liquid_step(&d->g, &r);
        }
        if (ng && (u + 1) * ng / steps != u * ng / steps) {
            vox_apply_gas_sources(&d->g, &r);
            vox_gas_step(&d->g, &r);
        }
    }
}

static void seed(VoxDomain* d, Scene* s, int object, const VoxelFluidSettings* vs) {
    VoxRules r;
    vox_rules_from(vs, &r);
    size_t n = (size_t)d->dims[0] * d->dims[1] * d->dims[2];
    memset(d->g.lq, 0, n), memset(d->g.mass, 0, n * 2), memset(d->g.gas, 0, n * 2);
    build_solids(d, s, object, vs);
    build_sources(d, s, true);
    // the start frame: what the sources put there (a fill-once source is source blocks with the levels rule: a lake)
    vox_apply_liquid_sources(&d->g, &r);
    vox_apply_gas_sources(&d->g, &r);
    for (size_t c = 0; c < n; c++) d->g.lq[c] &= (uint8_t)~VOX_L_HELD; // the start's sources stay (Minecraft's placed water)
    build_sources(d, s, false);
    for (size_t c = 0; c < n; c++)
        if ((d->g.src[c] & VOX_SRC_LIQUID) && (d->g.lq[c] & VOX_L_SOURCE)) d->g.lq[c] |= VOX_L_HELD; // the always ones held
    vox_clear_solids(&d->g);
}

static int simulate_to(VoxDomain* d, Scene* s, int object, const VoxelFluidSettings* vs, int frame, bool baking, int task_id) {
    int start = vs->frame_start;
    if (frame < start) return 0;
    if (frame > vs->frame_end) frame = vs->frame_end;
    if (!prepare_grid(d, s, object, vs)) return 0;
    if (!frame_slot(d, start, vs)) return 0;
    // where to start from: the live state, the latest exact frame cached before it, or the start
    int at = start - 1;
    if (d->sim_ok && d->sim_frame >= start && d->sim_frame <= frame) at = d->sim_frame;
    else
        for (int fr = frame; fr >= start; fr--) {
            VoxFrame* f = frame_slot(d, fr, vs);
            if (f && f->present && !f->outdated && f->data && frame_decode(f->data, f->bytes, &d->g)) {
                at = fr;
                d->sim_ok = true;
                d->sim_frame = fr;
                break;
            }
        }
    int done = 0, keep = s->frame_current;
    bool outer = !g_busy;
    g_busy = true;
    int total = vs->frame_end - start + 1;
    for (int fr = at < start ? start : at + 1; fr <= frame; fr++) {
        if (task_id && task_cancel_requested(task_id)) break;
        if (fr != s->frame_current) { // the scene at the frame: animated sources and obstacles
            s->frame_current = fr;
            anim_evaluate_scene(s, (float)fr);
            scene_update_world(s);
            scene_evaluate(s, -1);
        }
        double t0 = tl_time_seconds();
        if (fr == start) seed(d, s, object, vs);
        else step_frame(d, s, object, vs, fr);
        d->ms_step = (tl_time_seconds() - t0) * 1e3;
        d->sim_ok = true;
        d->sim_frame = fr;
        store_frame(d, vs, fr, baking);
        done++;
        if (task_id && total > 0) {
            task_set_progress(task_id, (float)(fr - start + 1) / (float)total);
            task_step((float)(fr - start + 1) / (float)total);
        }
    }
    if (outer) g_busy = false;
    if (s->frame_current != keep && outer) {
        s->frame_current = keep;
        anim_evaluate_scene(s, (float)keep);
        scene_update_world(s);
    }
    return done;
}

// ---------------------------------------------------------------------------------------------------------------------
// The domain's mesh: the blocks of the shown frame
// ---------------------------------------------------------------------------------------------------------------------

static void restore_box(Scene* s, int object) {
    Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0) return;
    Mesh* m = &s->meshes[o->mesh];
    if (m->deform_on && m->deform_key == VOX_MESH_KEY) m->deform_on = false; // the domain's own box
}

static void write_mesh(VoxDomain* d, Scene* s, int object, const VoxMesh* vm) {
    Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0) return;
    Mesh* m = &s->meshes[o->mesh];
    if (!m->deformed && !(m->deformed = calloc(1, sizeof *m->deformed))) return;
    Mesh* dm = m->deformed;
    GpuBuffer keep[5] = { dm->vbo, dm->ibo, dm->ebo, dm->tex_vbo, dm->tex_ibo };
    if (dm->used) mesh_free(dm);
    mesh_reset(dm);
    uint32_t nf = (uint32_t)vm->quads, nv = 4 * nf, nl = 4 * nf;
    dm->co = malloc(sizeof *dm->co * (nv ? nv : 1));
    dm->vsel = calloc(nv ? nv : 1, 1);
    dm->loops = malloc(sizeof *dm->loops * (nl ? nl : 1));
    dm->uv = calloc(nl ? nl : 1, sizeof *dm->uv);
    dm->lflag = calloc(nl ? nl : 1, 1);
    dm->face_start = malloc(sizeof *dm->face_start * (nf ? nf : 1));
    dm->face_size = malloc(sizeof *dm->face_size * (nf ? nf : 1));
    dm->face_mat = calloc(nf ? nf : 1, sizeof *dm->face_mat);
    dm->face_pick = calloc(nf ? nf : 1, sizeof *dm->face_pick);
    dm->fflag = calloc(nf ? nf : 1, 1); // flat: the blocks' faces
    if (dm->co && dm->vsel && dm->loops && dm->uv && dm->lflag && dm->face_start && dm->face_size && dm->face_mat && dm->face_pick &&
        dm->fflag) {
        uint16_t gas_slot = (uint16_t)(o->slot_count > 1 ? 1 : 0);
        for (uint32_t v = 0; v < nv; v++) {
            const float* p = vm->pos + 3 * v;
            dm->co[v] = v3(d->lo.x + p[0] * d->h.x, d->lo.y + p[1] * d->h.y, d->lo.z + p[2] * d->h.z);
            dm->loops[v] = v;
            dm->uv[v][0] = vm->uv[2 * v], dm->uv[v][1] = vm->uv[2 * v + 1];
        }
        for (uint32_t q = 0; q < nf; q++) {
            dm->face_start[q] = 4 * q, dm->face_size[q] = 4;
            dm->face_mat[q] = vm->mat[q] ? gas_slot : 0;
        }
        dm->vert_count = dm->vert_cap = nv;
        dm->loop_count = dm->loop_cap = nl;
        dm->face_count = dm->face_cap = nf;
        if (!nv) dm->vert_cap = 1;
        if (!nl) dm->loop_cap = 1;
        if (!nf) dm->face_cap = 1;
        mesh_rebuild(dm);
        if (dm->vert_count == nv) { // the shaders read it by the Attribute node: the liquid's height, the gas's density
            float* dens = mesh_attr_ensure(dm, "density", MESH_ATTR_POINT, 1, false);
            if (dens) {
                memcpy(dens, vm->dens, sizeof(float) * nv);
                mesh_attr_changed(dm, "density");
            }
        }
    }
    dm->vbo = keep[0], dm->ibo = keep[1], dm->ebo = keep[2], dm->tex_vbo = keep[3], dm->tex_ibo = keep[4];
    dm->gpu_dirty = true;
    dm->uv_revision++;
    m->deform_rev = m->revision ^ 0x80000000u;
    m->deform_key = VOX_MESH_KEY;
    m->deform_on = true;
    m->deform_pending = false;
    m->deform_arm = -1;
    m->deform_sk = false;
    m->deform_serial++;
}

static bool disp_alloc(VoxDomain* d) {
    if (d->disp.solid && d->disp.nx == d->g.nx && d->disp.ny == d->g.ny && d->disp.nz == d->g.nz) return true;
    disp_free(d);
    size_t n = (size_t)d->g.nx * d->g.ny * d->g.nz;
    if (!n) return false;
    d->disp.nx = d->g.nx, d->disp.ny = d->g.ny, d->disp.nz = d->g.nz;
    d->disp.solid = calloc(n, 1);
    d->disp.lq = calloc(n, 1);
    d->disp.mass = calloc(n, 2);
    d->disp.gas = calloc(n, 2);
    if (!d->disp.solid || !d->disp.lq || !d->disp.mass || !d->disp.gas) {
        disp_free(d);
        return false;
    }
    return true;
}

static void show_frame(VoxDomain* d, Scene* s, int object, const VoxelFluidSettings* vs, int frame) {
    if (frame > vs->frame_end) frame = vs->frame_end; // after the range: the last frame stays
    VoxFrame* f = frame >= vs->frame_start ? frame_slot(d, frame, vs) : NULL;
    bool have = f && f->present && f->data;
    uint64_t key = fnv(1469598103934665603ull, &frame, sizeof frame);
    uint32_t ver = have ? f->version : 0;
    key = fnv(key, &ver, sizeof ver);
    key = fnv(key, &have, sizeof have);
    uint8_t opts[2] = { vs->smooth_top, (uint8_t)(f && f->outdated) };
    key = fnv(key, opts, sizeof opts);
    key = fnv(key, &vs->gas_threshold, sizeof vs->gas_threshold);
    key = fnv(key, &vs->liquid_rule, 1), key = fnv(key, &vs->liquid_reach, sizeof vs->liquid_reach);
    const Object* ob = &s->objects[object];
    key = fnv(key, &ob->slot_count, sizeof ob->slot_count);
    const Mesh* om = ob->mesh >= 0 ? &s->meshes[ob->mesh] : NULL;
    bool mesh_ok = !have || (om && om->deform_on && om->deformed && om->deform_key == VOX_MESH_KEY);
    if (key == d->shown_key && d->shown == frame && mesh_ok) return;
    d->shown_key = key;
    d->shown = frame;
    d->shown_have = false;
    if (!have || !disp_alloc(d) || !frame_decode(f->data, f->bytes, &d->disp)) {
        restore_box(s, object);
        d->quads = 0;
        memset(&d->totals, 0, sizeof d->totals);
        return;
    }
    vox_rules_from(vs, &d->shown_rules);
    double t0 = tl_time_seconds();
    VoxMesh vm;
    memset(&vm, 0, sizeof vm);
    if (vox_build_mesh(&d->disp, &d->shown_rules, vs->smooth_top, vs->gas_threshold, &vm)) write_mesh(d, s, object, &vm);
    d->quads = vm.quads;
    vox_mesh_free(&vm);
    vox_totals(&d->disp, &d->shown_rules, vs->gas_threshold, &d->totals);
    d->ms_mesh = (tl_time_seconds() - t0) * 1e3;
    d->shown_have = true;
}

// ---------------------------------------------------------------------------------------------------------------------
// The SimType callbacks
// ---------------------------------------------------------------------------------------------------------------------

static void evaluate_domain(Scene* s, int mi) {
    const Modifier* md = &s->mods.items[mi];
    int object = md->object;
    const VoxelFluidSettings* vs = &md->voxel;
    VoxDomain* d = domain_get(s, vs->uid);
    if (!d) return;
    d->seen = true;
    if (g_busy) return; // the scene at a frame in between of a domain's simulation
    if (sim_interactive() && d->shown != INT_MIN) { // being moved: the blocks it has, carried along
        if (modifier_on(md)) show_frame(d, s, object, vs, s->frame_current);
        return;
    }
    if (!modifier_on(md)) {
        restore_box(s, object);
        d->shown = INT_MIN;
        return;
    }
    uint64_t key = domain_key(s, object, vs);
    if (key != d->key) { // a setting, a source or an obstacle changed: the cache is outdated (kept to show)
        if (!d->baked) {
            for (int i = 0; i < d->frame_count; i++)
                if (d->frames[i].present) d->frames[i].outdated = true;
            d->sim_ok = false;
            d->static_ok = false;
        }
        d->key = key;
    }
    int frame = s->frame_current;
    VoxFrame* f = frame_slot(d, frame, vs);
    bool fresh = f && f->present && !f->outdated;
    if (!fresh && !d->baked && f) {
        // one frame forward from the live state, or the start frame: simulated now (playing)
        bool next = d->sim_ok && d->sim_frame == frame - 1;
        if (next || frame == vs->frame_start) {
            VoxelFluidSettings copy = *vs; // the evaluation inside may move the modifier stack
            simulate_to(d, s, object, &copy, frame, false, 0);
        }
    }
    if (sim_ticking()) return;
    mi = domain_modifier(s, object);
    if (mi >= 0) show_frame(d, s, object, &s->mods.items[mi].voxel, frame);
}

static void reg_evaluate(Scene* s) {
    if (g_busy) return;
    for (int i = 0; i < g_domain_count; i++) g_domains[i]->seen = g_domains[i]->scene != s;
    // duplicated modifiers keep their uid: the later ones get a new one
    for (int i = 0; i < s->mods.count; i++) {
        Modifier* md = &s->mods.items[i];
        if (md->type != MOD_VOXEL_FLUID) continue;
        for (int k = 0; k < i; k++)
            if (s->mods.items[k].type == MOD_VOXEL_FLUID && s->mods.items[k].voxel.uid == md->voxel.uid) {
                md->voxel.uid = vox_new_uid();
                break;
            }
    }
    for (int i = 0; i < s->mods.count; i++) {
        const Modifier* md = &s->mods.items[i];
        if (md->type == MOD_VOXEL_FLUID && md->voxel.role == VOX_DOMAIN && md->object >= 0 && md->object < s->object_count)
            evaluate_domain(s, i);
    }
    for (int i = g_domain_count - 1; i >= 0; i--)
        if (!g_domains[i]->seen && g_domains[i]->scene == s) domain_remove_at(i);
}

static int reg_count(const Scene* s) { return vox_domain_count(s); }

static void reg_instance(const Scene* s, int i, char* name, int cap, int* object) {
    int o = vox_domain_object(s, i);
    if (object) *object = o;
    snprintf(name, (size_t)cap, "%s", o >= 0 ? s->objects[o].name : "?");
}

int vox_simulate_to(Scene* s, int domain_object, int frame) {
    int m = domain_modifier(s, domain_object);
    if (m < 0) return 0;
    VoxelFluidSettings vs = s->mods.items[m].voxel;
    VoxDomain* d = domain_get(s, vs.uid);
    if (!d || d->baked) return 0;
    if (d->key != domain_key(s, domain_object, &vs)) evaluate_domain(s, m); // the key and the outdated frames first
    return simulate_to(d, s, domain_object, &vs, frame, false, 0);
}

static int reg_catch_up(Scene* s, int frame) {
    int n = 0;
    for (int i = 0; i < vox_domain_count(s); i++) {
        int o = vox_domain_object(s, i);
        int m = domain_modifier(s, o);
        if (m < 0) continue;
        const VoxelFluidSettings* vs = &s->mods.items[m].voxel;
        if (frame < vs->frame_start || !modifier_on(&s->mods.items[m])) continue;
        VoxDomain* d = domain_get(s, vs->uid);
        if (!d || d->baked) continue;
        VoxFrame* f = frame_slot(d, frame, vs);
        if (f && f->present && !f->outdated) continue;
        n += vox_simulate_to(s, o, frame);
    }
    return n;
}

void vox_reset(Scene* s, int domain_object) {
    for (int i = 0; i < g_domain_count; i++) {
        VoxDomain* d = g_domains[i];
        if (d->scene != s) continue;
        int m = -1;
        for (int k = 0; k < s->mods.count; k++)
            if (s->mods.items[k].type == MOD_VOXEL_FLUID && s->mods.items[k].voxel.uid == d->uid) m = k;
        if (domain_object >= 0 && (m < 0 || s->mods.items[m].object != domain_object)) continue;
        if (d->baked) continue; // a bake stays until Free Bake
        for (int f = 0; f < d->frame_count; f++) {
            free(d->frames[f].data);
            memset(&d->frames[f], 0, sizeof d->frames[f]);
        }
        d->bytes = 0;
        d->sim_ok = false;
        d->static_ok = false;
        d->shown = INT_MIN;
    }
}

static void reg_reset(Scene* s, int i) { vox_reset(s, i < 0 ? -1 : vox_domain_object(s, i)); }

bool vox_bake(Scene* s, int domain_object, int task_id, char* err, int cap) {
    if (err && cap) err[0] = 0;
    int m = domain_modifier(s, domain_object);
    if (m < 0) {
        if (err) snprintf(err, (size_t)cap, "%s", "Não é um domínio de voxels");
        return false;
    }
    VoxelFluidSettings vs = s->mods.items[m].voxel;
    VoxDomain* d = domain_get(s, vs.uid);
    if (!d) return false;
    d->baked = false;
    vox_reset(s, domain_object);
    d->key = domain_key(s, domain_object, &vs);
    int keep = s->frame_current;
    simulate_to(d, s, domain_object, &vs, vs.frame_end, true, task_id);
    bool cancelled = task_id && task_cancel_requested(task_id);
    bool ok = !cancelled;
    for (int fr = vs.frame_start; fr <= vs.frame_end && ok; fr++) {
        VoxFrame* f = frame_slot(d, fr, &vs);
        ok = f && f->present && !f->outdated;
    }
    if (s->frame_current != keep) {
        s->frame_current = keep;
        anim_evaluate_scene(s, (float)keep);
        scene_update_world(s);
    }
    if (!ok) {
        if (err) snprintf(err, (size_t)cap, "%s", cancelled ? "Cancelado" : "O bake não chegou ao fim");
        return false;
    }
    d->baked = true;
    d->shown = INT_MIN;
    return true;
}

void vox_free_bake(Scene* s, int domain_object) {
    int m = domain_modifier(s, domain_object);
    if (m < 0) return;
    VoxDomain* d = domain_find(s, s->mods.items[m].voxel.uid);
    if (!d || !d->baked) return;
    d->baked = false;
    for (int i = 0; i < d->frame_count; i++) d->frames[i].baked = false; // they stay as the cache
    d->shown = INT_MIN;
}

static bool reg_bake(Scene* s, int i, int task_id, char* err, int cap) { return vox_bake(s, vox_domain_object(s, i), task_id, err, cap); }
static void reg_free_bake(Scene* s, int i) { vox_free_bake(s, vox_domain_object(s, i)); }

static int reg_frame_states(const Scene* s, int i, int start, int count, uint8_t* out) {
    memset(out, 0, (size_t)count);
    int o = vox_domain_object(s, i);
    int m = o >= 0 ? domain_modifier(s, o) : -1;
    if (m < 0) return count;
    VoxDomain* d = domain_find(s, s->mods.items[m].voxel.uid);
    if (!d) return count;
    for (int k = 0; k < count; k++) {
        int idx = start + k - d->first;
        if (idx < 0 || idx >= d->frame_count || !d->frames[idx].present) continue;
        const VoxFrame* f = &d->frames[idx];
        out[k] = (d->baked || f->baked) ? SIM_FRAME_BAKED : f->outdated ? SIM_FRAME_OUTDATED : SIM_FRAME_CACHED;
    }
    return count;
}

bool vox_stats(const Scene* s, int domain_object, VoxStats* out) {
    memset(out, 0, sizeof *out);
    int m = domain_modifier(s, domain_object);
    if (m < 0) return false;
    VoxDomain* d = domain_find(s, s->mods.items[m].voxel.uid);
    if (!d || !d->g.solid) return false;
    out->dims[0] = d->dims[0], out->dims[1] = d->dims[1], out->dims[2] = d->dims[2];
    out->block = d->block;
    out->totals = d->totals;
    out->quads = d->quads;
    for (int i = 0; i < d->frame_count; i++) out->frames_cached += d->frames[i].present;
    size_t n = (size_t)d->dims[0] * d->dims[1] * d->dims[2];
    out->memory = d->bytes + n * 19;
    out->ms_step = d->ms_step;
    out->ms_mesh = d->ms_mesh;
    out->baked = d->baked;
    return true;
}

bool vox_domain_grid(const Scene* s, int domain_object, const VoxGrid** g, VoxRules* r) {
    *g = NULL;
    int m = domain_modifier(s, domain_object);
    if (m < 0) return false;
    VoxDomain* d = domain_find(s, s->mods.items[m].voxel.uid);
    if (!d || !d->shown_have) return false;
    *g = &d->disp;
    if (r) *r = d->shown_rules;
    return true;
}

static void reg_stats(const Scene* s, int i, SimStats* out) {
    memset(out, 0, sizeof *out);
    VoxStats st;
    if (!vox_stats(s, vox_domain_object(s, i), &st)) return;
    out->elements = st.totals.liquid_blocks + st.totals.gas_blocks;
    out->frames_cached = st.frames_cached;
    out->memory = st.memory;
    out->ms_step = st.ms_step;
    out->baked = st.baked;
    snprintf(out->info, sizeof out->info, TR("%d blocos de líquido, %d de gás, %d×%d×%d"), st.totals.liquid_blocks, st.totals.gas_blocks,
             st.dims[0], st.dims[1], st.dims[2]);
}

static void reg_scene_freed(Scene* s) {
    for (int i = g_domain_count - 1; i >= 0; i--)
        if (g_domains[i]->scene == s) domain_remove_at(i);
}

// The first frame a domain must step to show `frame` (sim_background_tick), INT_MAX when it is shown as it is
static int reg_pending(Scene* s, int frame) {
    int from = INT_MAX;
    for (int i = 0; i < s->mods.count; i++) {
        const Modifier* md = &s->mods.items[i];
        if (md->type != MOD_VOXEL_FLUID || md->voxel.role != VOX_DOMAIN || !modifier_on(md)) continue;
        const VoxelFluidSettings* vs = &md->voxel;
        VoxDomain* d = domain_find(s, vs->uid);
        if (!d || d->baked || frame < vs->frame_start) continue;
        int fr = frame > vs->frame_end ? vs->frame_end : frame;
        VoxFrame* f = frame_slot(d, fr, vs);
        if (!f || (f->present && !f->outdated)) continue;
        int at = d->sim_ok && d->sim_frame >= vs->frame_start && d->sim_frame < fr ? d->sim_frame + 1 : vs->frame_start;
        if (at < from) from = at;
    }
    return from;
}

static bool reg_owns_mesh(const Scene* s, int object) {
    int m = domain_modifier(s, object);
    if (m < 0 || !modifier_on(&s->mods.items[m])) return false;
    const Object* o = &s->objects[object];
    return o->mesh >= 0 && s->meshes[o->mesh].deform_key == VOX_MESH_KEY;
}

void vox_sim_register(void) {
    SimType t;
    memset(&t, 0, sizeof t);
    t.id = "VOXEL";
    t.name = N_("Fluidos em voxels");
    t.icon = ICON_VOX_LIQUID;
    t.stage = SIM_STAGE_FIELDS;
    t.order = 75;
    t.count = reg_count;
    t.instance = reg_instance;
    t.evaluate = reg_evaluate;
    t.catch_up = reg_catch_up;
    t.reset = reg_reset;
    t.bake = reg_bake;
    t.free_bake = reg_free_bake;
    t.frame_states = reg_frame_states;
    t.stats = reg_stats;
    t.scene_freed = reg_scene_freed;
    t.pending = reg_pending;
    t.owns_mesh = reg_owns_mesh;
    sim_type_register(&t);
}

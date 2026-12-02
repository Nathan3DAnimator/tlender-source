// Liquids (liquid.h): the settings, the domains' runtime, the sources of each frame (the flows and effectors voxelized
// from their evaluated meshes), the cache and bake, the SimType "LIQUID". The solver itself is liquid_solver.c (CPU)
// and liquid_gpu.c (GPU); the surface liquid_surface.c.
#include "nla.h"
#include "liquid.h"
#include "ocean.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "bake_writer.h"
#include "i18n.h"
#include "io_common.h"
#include "icons_raster.h"
#include "liquid_internal.h"
#include "sim_sdf.h"
#include "mesh_attr.h"
#include "modifier.h"
#include "kernel/kernel_types.h"
#include "modifier_types.h"
#include "particles.h"
#include "physics.h"
#include "platform.h"
#include "scene.h"
#include "sim.h"
#include "tasks.h"

// seconds in advance, checkpoints, frames, show, the mesh rebuild (liquid_profile_print, the tests)
static double g_prof[6];

// ---------------------------------------------------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------------------------------------------------

void liquid_settings_defaults(LiquidSettings* ls, int role) {
    memset(ls, 0, sizeof *ls);
    ls->uid = liquid_new_uid();
    ls->role = (uint8_t)role;
    ls->resolution = 64;
    ls->time_scale = 1.0f;
    ls->cfl = 4.0f;
    ls->substeps_min = 1;
    ls->substeps_max = 8;
    ls->flip_ratio = 0.97f;
    ls->particles_per_axis = 2;
    ls->particle_radius = 1.0f;
    ls->borders = LIQ_BORDER_ALL;
    ls->viscosity = 1e-6f;
    ls->use_viscosity = false;
    ls->viscosity_iterations = 30;
    ls->surface_tension = 0.0f;
    ls->compression = 0.3f;
    ls->decompression = 1.0f; // 0.1 let a disturbed pool gain 9% of volume in 4 s (the dam break of liquid-rigid)
    ls->pressure_iterations = 60;
    ls->pressure_tolerance = 1e-4f;
    ls->use_gpu = true;
    ls->mesh_on = true;
    ls->mesh_scale = 2;
    ls->mesh_kernel = LIQ_KERNEL_ISOTROPIC;
    ls->mesh_radius = 1.0f; // with 6 Taubin passes: 15% less roughness in motion (liquid-rough); more SDF passes can break the topology
    ls->mesh_smooth = 2;
    ls->mesh_smooth_vertices = 6;
    ls->mesh_dilate = 0.0f;
    ls->ww_spray = ls->ww_foam = ls->ww_bubbles = false;
    ls->ww_trapped_air_min = 5.0f, ls->ww_trapped_air_max = 20.0f;
    ls->ww_wave_crest_min = 0.3f, ls->ww_wave_crest_max = 1.0f;
    ls->ww_energy_min = 0.1f, ls->ww_energy_max = 2.0f;
    ls->ww_trapped_air_rate = 40.0f, ls->ww_wave_crest_rate = 40.0f;
    ls->ww_lifetime_min = 1.0f, ls->ww_lifetime_max = 3.0f;
    ls->ww_spray_drag = 0.3f, ls->ww_bubble_buoyancy = 4.0f, ls->ww_bubble_drag = 0.8f, ls->ww_foam_decay = 0.5f;
    ls->ww_max = 2000000;
    ls->display = LIQ_SHOW_MESH;
    ls->color_by = LIQ_COLOR_VELOCITY;
    ls->display_max = 1000000;
    ls->frame_start = 1;
    ls->frame_end = 250;
    ls->cache_mb = 2048;
    ls->bake_to_disk = false;
    ls->flow_behavior = role == LIQ_FLOW ? LIQ_FLOW_GEOMETRY : LIQ_FLOW_INFLOW;
    ls->flow_source = LIQ_SOURCE_VOLUME;
    ls->flow_use = true;
    ls->surface_distance = 0.0f;
    ls->use_initial_velocity = false;
    ls->normal_factor = 0.0f;
    ls->source_factor = 1.0f;
    ls->flow_viscosity = 0.0f;
    ls->flow_lifetime = 0.0f;
    ls->effector_use = true;
    ls->effector_invert = false;
    ls->effector_planar = false;
    ls->surface_thickness = 0.0f;
    ls->effector_friction = 0.0f;
    ls->effector_buoyancy = false;
    ls->effector_adhesion = 0.0f;
    ls->effector_dry_time = 20.0f;
    ocean_settings_defaults(ls); // S15 (written to the file only for an ocean)
}

uint32_t liquid_new_uid(void) {
    static volatile int32_t next = 0;
    static uint32_t base;
    if (!base) base = (uint32_t)(tl_time_seconds() * 1000.0) * 2654435761u | 1u;
    return base + (uint32_t)tl_atomic_add(&next, 1) * 0x9E3779B9u;
}

const char* liquid_role_name(int role) {
    static const char* const names[LIQ_ROLE_COUNT] = { N_("Domínio"), N_("Emissor"), N_("Colisor"), N_("Oceano") };
    return role >= 0 && role < LIQ_ROLE_COUNT ? names[role] : "?";
}

typedef enum LpKind { LP_BOOL, LP_INT, LP_FLOAT, LP_U8, LP_VEC3, LP_STR } LpKind;
typedef struct LiqParam {
    const char* name;
    LpKind kind;
    size_t off;
    int opt; // 0: always written; 1: only when not 0 (newer settings: older files stay the same); 2: only on an ocean
} LiqParam;
#define LO(f) offsetof(LiquidSettings, f)
static const LiqParam LPARAMS[] = {
    { "uid", LP_INT, LO(uid) },
    { "role", LP_U8, LO(role) },
    { "resolution", LP_INT, LO(resolution) },
    { "time_scale", LP_FLOAT, LO(time_scale) },
    { "cfl", LP_FLOAT, LO(cfl) },
    { "substeps_min", LP_INT, LO(substeps_min) },
    { "substeps_max", LP_INT, LO(substeps_max) },
    { "flip_ratio", LP_FLOAT, LO(flip_ratio) },
    { "particles_per_axis", LP_INT, LO(particles_per_axis) },
    { "particle_radius", LP_FLOAT, LO(particle_radius) },
    { "borders", LP_U8, LO(borders) },
    { "viscosity", LP_FLOAT, LO(viscosity) },
    { "use_viscosity", LP_BOOL, LO(use_viscosity) },
    { "viscosity_iterations", LP_INT, LO(viscosity_iterations) },
    { "surface_tension", LP_FLOAT, LO(surface_tension) },
    { "compression", LP_FLOAT, LO(compression) },
    { "decompression", LP_FLOAT, LO(decompression) },
    { "pressure_iterations", LP_INT, LO(pressure_iterations) },
    { "pressure_tolerance", LP_FLOAT, LO(pressure_tolerance) },
    { "use_gpu", LP_BOOL, LO(use_gpu) },
    { "mesh_on", LP_BOOL, LO(mesh_on) },
    { "mesh_scale", LP_INT, LO(mesh_scale) },
    { "mesh_kernel", LP_U8, LO(mesh_kernel) },
    { "mesh_radius", LP_FLOAT, LO(mesh_radius) },
    { "mesh_smooth", LP_INT, LO(mesh_smooth) },
    { "mesh_smooth_vertices", LP_INT, LO(mesh_smooth_vertices) },
    { "mesh_dilate", LP_FLOAT, LO(mesh_dilate) },
    { "ww_spray", LP_BOOL, LO(ww_spray) },
    { "ww_foam", LP_BOOL, LO(ww_foam) },
    { "ww_bubbles", LP_BOOL, LO(ww_bubbles) },
    { "ww_trapped_air_min", LP_FLOAT, LO(ww_trapped_air_min) },
    { "ww_trapped_air_max", LP_FLOAT, LO(ww_trapped_air_max) },
    { "ww_wave_crest_min", LP_FLOAT, LO(ww_wave_crest_min) },
    { "ww_wave_crest_max", LP_FLOAT, LO(ww_wave_crest_max) },
    { "ww_energy_min", LP_FLOAT, LO(ww_energy_min) },
    { "ww_energy_max", LP_FLOAT, LO(ww_energy_max) },
    { "ww_trapped_air_rate", LP_FLOAT, LO(ww_trapped_air_rate) },
    { "ww_wave_crest_rate", LP_FLOAT, LO(ww_wave_crest_rate) },
    { "ww_lifetime_min", LP_FLOAT, LO(ww_lifetime_min) },
    { "ww_lifetime_max", LP_FLOAT, LO(ww_lifetime_max) },
    { "ww_spray_drag", LP_FLOAT, LO(ww_spray_drag) },
    { "ww_bubble_buoyancy", LP_FLOAT, LO(ww_bubble_buoyancy) },
    { "ww_bubble_drag", LP_FLOAT, LO(ww_bubble_drag) },
    { "ww_foam_decay", LP_FLOAT, LO(ww_foam_decay) },
    { "ww_max", LP_INT, LO(ww_max) },
    { "ww_gpu", LP_BOOL, LO(ww_gpu), 1 },
    { "ww_material_slot", LP_INT, LO(ww_material_slot), 1 },
    { "tank_in_ocean", LP_BOOL, LO(tank_in_ocean), 1 },
    { "display", LP_U8, LO(display) },
    { "color_by", LP_U8, LO(color_by) },
    { "display_max", LP_INT, LO(display_max) },
    { "frame_start", LP_INT, LO(frame_start) },
    { "frame_end", LP_INT, LO(frame_end) },
    { "cache_mb", LP_INT, LO(cache_mb) },
    { "bake_to_disk", LP_BOOL, LO(bake_to_disk) },
    { "cache_dir", LP_STR, LO(cache_dir) },
    { "flow_behavior", LP_U8, LO(flow_behavior) },
    { "flow_source", LP_U8, LO(flow_source) },
    { "flow_use", LP_BOOL, LO(flow_use) },
    { "surface_distance", LP_FLOAT, LO(surface_distance) },
    { "use_initial_velocity", LP_BOOL, LO(use_initial_velocity) },
    { "initial_velocity", LP_VEC3, LO(initial_velocity) },
    { "normal_factor", LP_FLOAT, LO(normal_factor) },
    { "source_factor", LP_FLOAT, LO(source_factor) },
    { "flow_viscosity", LP_FLOAT, LO(flow_viscosity) },
    { "flow_lifetime", LP_FLOAT, LO(flow_lifetime) },
    { "effector_use", LP_BOOL, LO(effector_use) },
    { "effector_invert", LP_BOOL, LO(effector_invert) },
    { "effector_planar", LP_BOOL, LO(effector_planar) },
    { "surface_thickness", LP_FLOAT, LO(surface_thickness) },
    { "effector_friction", LP_FLOAT, LO(effector_friction) },
    { "effector_buoyancy", LP_BOOL, LO(effector_buoyancy) },
    { "effector_adhesion", LP_FLOAT, LO(effector_adhesion) },
    { "effector_dry_time", LP_FLOAT, LO(effector_dry_time) },
    { "ocean_spectrum", LP_U8, LO(ocean_spectrum), 2 },
    { "ocean_resolution", LP_INT, LO(ocean_resolution), 2 },
    { "ocean_size", LP_FLOAT, LO(ocean_size), 2 },
    { "ocean_wind", LP_FLOAT, LO(ocean_wind), 2 },
    { "ocean_direction", LP_FLOAT, LO(ocean_direction), 2 },
    { "ocean_fetch", LP_FLOAT, LO(ocean_fetch), 2 },
    { "ocean_depth", LP_FLOAT, LO(ocean_depth), 2 },
    { "ocean_choppiness", LP_FLOAT, LO(ocean_choppiness), 2 },
    { "ocean_amplitude", LP_FLOAT, LO(ocean_amplitude), 2 },
    { "ocean_small", LP_FLOAT, LO(ocean_small), 2 },
    { "ocean_foam", LP_FLOAT, LO(ocean_foam), 2 },
    { "ocean_foam_coverage", LP_FLOAT, LO(ocean_foam_coverage), 2 },
    { "ocean_radius", LP_FLOAT, LO(ocean_radius), 2 },
    { "ocean_rings", LP_INT, LO(ocean_rings), 2 },
    { "ocean_segments", LP_INT, LO(ocean_segments), 2 },
    { "ocean_follow_camera", LP_BOOL, LO(ocean_follow_camera), 2 },
    { "ocean_seed", LP_INT, LO(ocean_seed), 2 },
    { "ocean_loop", LP_FLOAT, LO(ocean_loop), 2 },
    { "ocean_wake", LP_FLOAT, LO(ocean_wake), 2 },
    { "ocean_wake_time", LP_FLOAT, LO(ocean_wake_time), 2 },
};
#undef LO

bool liquid_set_param(LiquidSettings* ls, const char* name, const char* value) {
    for (size_t i = 0; i < sizeof LPARAMS / sizeof LPARAMS[0]; i++) {
        const LiqParam* p = &LPARAMS[i];
        if (strcmp(p->name, name) != 0) continue;
        char* at = (char*)ls + p->off;
        char* end = NULL;
        switch (p->kind) {
        case LP_BOOL: *(bool*)at = atoi(value) != 0; return true;
        case LP_INT:
            if (strcmp(name, "uid") == 0) *(uint32_t*)at = (uint32_t)strtoul(value, &end, 10);
            else *(int*)at = (int)strtol(value, &end, 10);
            return true;
        case LP_U8: *(uint8_t*)at = (uint8_t)atoi(value); return true;
        case LP_FLOAT: *(float*)at = strtof(value, &end); return true;
        case LP_VEC3: {
            float v[3] = { 0, 0, 0 };
            const char* q = value;
            for (int k = 0; k < 3 && q && *q; k++) {
                v[k] = strtof(q, &end);
                q = end && *end == ',' ? end + 1 : end;
            }
            memcpy(at, v, sizeof v);
            return true;
        }
        case LP_STR: {
            size_t n = strlen(value);
            if (n >= TL_LIQ_PATH_LEN) n = TL_LIQ_PATH_LEN - 1;
            memcpy(at, value, n);
            at[n] = 0;
            return true;
        }
        }
    }
    return false;
}

int liquid_params(const LiquidSettings* ls, char* out, int cap) {
    int n = 0;
    if (cap > 0) out[0] = 0;
    for (size_t i = 0; i < sizeof LPARAMS / sizeof LPARAMS[0]; i++) {
        const LiqParam* p = &LPARAMS[i];
        const char* at = (const char*)ls + p->off;
        if (p->opt == 1 && ((p->kind == LP_BOOL && !*(const bool*)at) || (p->kind == LP_INT && !*(const int*)at) ||
                            (p->kind == LP_FLOAT && *(const float*)at == 0.0f) || (p->kind == LP_U8 && !*(const uint8_t*)at)))
            continue;
        if (p->opt == 2 && ls->role != LIQ_OCEAN) continue;
        char v[TL_LIQ_PATH_LEN + 8];
        switch (p->kind) {
        case LP_BOOL: snprintf(v, sizeof v, "%d", *(const bool*)at ? 1 : 0); break;
        case LP_INT:
            if (strcmp(p->name, "uid") == 0) snprintf(v, sizeof v, "%u", *(const uint32_t*)at);
            else snprintf(v, sizeof v, "%d", *(const int*)at);
            break;
        case LP_U8: snprintf(v, sizeof v, "%d", *(const uint8_t*)at); break;
        case LP_FLOAT: snprintf(v, sizeof v, "%.9g", *(const float*)at); break;
        case LP_VEC3: {
            const float* f = (const float*)at;
            snprintf(v, sizeof v, "%.9g,%.9g,%.9g", f[0], f[1], f[2]);
            break;
        }
        case LP_STR:
            // ';' and '=' would break the list: the folder can't have them
            snprintf(v, sizeof v, "%s", at);
            for (char* c = v; *c; c++)
                if (*c == ';' || *c == '=') *c = '_';
            break;
        }
        int w = snprintf(out + (n < cap ? n : cap), (size_t)(n < cap ? cap - n : 0), "%s%s=%s", n ? ";" : "", p->name, v);
        n += w;
    }
    return n;
}

// ---------------------------------------------------------------------------------------------------------------------
// Scene helpers
// ---------------------------------------------------------------------------------------------------------------------

int liquid_modifier_of(const Scene* s, int object) { return mods_find(s, object, MOD_LIQUID); }

LiquidSettings* liquid_settings_of(Scene* s, int object) {
    int m = liquid_modifier_of(s, object);
    return m >= 0 ? &s->mods.items[m].liquid : NULL;
}

int liquid_add(Scene* s, int object, int role) {
    int m = liquid_modifier_of(s, object);
    if (m < 0) m = mods_add(s, object, MOD_LIQUID);
    if (m < 0) return -1;
    LiquidSettings* ls = &s->mods.items[m].liquid;
    if (ls->role != role) {
        uint32_t uid = ls->uid;
        liquid_settings_defaults(ls, role);
        ls->uid = uid;
    }
    if (role == LIQ_DOMAIN) {
        ls->frame_start = s->frame_start;
        ls->frame_end = s->frame_end;
    }
    mods_touch(s);
    return m;
}

void liquid_remove(Scene* s, int object) {
    int m = liquid_modifier_of(s, object);
    if (m >= 0) mods_remove(s, m);
}

int liquid_domain_count(const Scene* s) {
    int n = 0;
    for (int i = 0; i < s->mods.count; i++)
        n += s->mods.items[i].type == MOD_LIQUID && s->mods.items[i].liquid.role == LIQ_DOMAIN;
    return n;
}

int liquid_domain_object(const Scene* s, int idx) {
    int n = 0;
    for (int i = 0; i < s->mods.count; i++)
        if (s->mods.items[i].type == MOD_LIQUID && s->mods.items[i].liquid.role == LIQ_DOMAIN && n++ == idx)
            return s->mods.items[i].object;
    return -1;
}

static int domain_modifier(const Scene* s, int object) {
    int m = liquid_modifier_of(s, object);
    return m >= 0 && s->mods.items[m].liquid.role == LIQ_DOMAIN ? m : -1;
}

// ---------------------------------------------------------------------------------------------------------------------
// Runtime of the domains
// ---------------------------------------------------------------------------------------------------------------------

// A sticky effector's "wetness" per vertex of its evaluated mesh at a frame (0..255)
typedef struct LqWetFrame {
    int object;
    int n;
    uint8_t* w;
} LqWetFrame;

typedef struct LqFrameData {
    bool present;
    bool outdated;
    bool baked;          // part of a bake (memory, or on disk when `disk`)
    bool disk;
    bool checkpoint;     // an exact state is kept for it
    vec3 lo, size;       // the quantization box
    int nv, nq;
    uint16_t* vpos;      // 3 per vertex
    uint32_t* quads;     // 4 per quad
    int16_t* vvel;       // the surface's point attributes (apply_frame_mesh): velocity, 3 per vertex in 1/500 m/s
    uint16_t* vage;      // age in 1/100 s
    uint8_t* vfoam;      // foam in 1/255
    int np;
    uint16_t* ppos;      // display points
    uint8_t* pval;
    int nw;
    uint16_t* wpos;
    uint8_t* wtype;
    int particles;       // the liquid's particles at the frame (stats)
    size_t bytes;
    uint32_t version;    // a new number each time it is filled (show_frame skips an unchanged frame)
    mat4 dom;            // the domain's world matrix it was simulated with: the data follows the domain moved after (a bake)
    bool has_dom;
    LqWetFrame* wet;     // the sticky effectors' wetness (shown on their meshes)
    int nwet;
} LqFrameData;

typedef struct LqCheckpoint {
    int frame;
    LqParticles p;
    LqWhitewater w;
    uint32_t next_id;
    int64_t step_index;
    size_t bytes;
} LqCheckpoint;

typedef struct LqHistory {      // an object's world vertices at the last frame seen (the solids' velocities)
    int object;
    int frame;
    int count;
    float* pos;
    mat4 world;
} LqHistory;

typedef struct LqDomain {
    const Scene* scene;
    uint32_t uid;
    uint64_t key;               // what the cache was made with
    LqSim sim;
    bool sim_ok;                // sim holds a valid state at sim.frame (on the CPU, or on the GPU when on_gpu)
    bool on_gpu;
    int pva_frame;              // sim.tmp holds the GPU's particles with their ages at this frame (whitewater read them), -1
    int first;                  // frame of frames[0]
    LqFrameData* frames;
    int frame_count;
    LqCheckpoint* cps;
    int cp_count, cp_cap, cp_every;
    size_t bytes;
    bool baked;
    // shown frame
    int shown;
    uint32_t serial;
    float* dpos;
    float* dval;
    int dcount, dcap;
    float* wpos;
    uint8_t* wtype;
    int wcount, wcap;
    LqHistory* hist;
    int hist_count, hist_cap;
    double ms_surface;
    LiquidStats last;
    bool seen;
    uint64_t shown_key;         // what the domain's mesh and the display arrays show (frame, data, settings, matrix)
    PhysWorld world;            // the scene's force fields (physics.h) at the frame being simulated
    // S2: the plain effectors as signed distance grids made on the GPU (sim_sdf.h), when the scene asks for them
    struct SimColClient* col;
    int sdf_frame;              // the frame of the last grids (the next one's velocities need it to be the frame before)
    int sdf_count;
    double ms_sdf, ms_sdf_gpu;
    LqParticles imp;            // imported particles (liquid_import_points_ply): added to the start frame's liquid
    mat4 sim_mat;               // the domain's world matrix of the frame being simulated (frame_make keeps it)
    mat4 shown_xf;              // the shown frame's data to world now: the domain now times the inverse of its frame's
    struct LqWet* wet;          // the sticky effectors' wetness now (what the next frame dries or wets)
    int nwet, cap_wet;
    bool ww_gpu_frame;          // S16: the last frame's whitewater was made on the GPU
    double ms_ww, ms_ww_read;
} LqDomain;

static void wet_free(LqDomain* d);
static void wet_reset(LqDomain* d);
static void wet_from_frame(LqDomain* d, const LqFrameData* f);
static bool sticky_effector(const Modifier* md);
static void wet_step(LqDomain* d, Scene* s, const LqParticles* p, float h, float dt);
static void wet_keep(const LqDomain* d, LqFrameData* f);
static void wet_apply(Scene* s, const LqFrameData* f);

static LqDomain** g_domains;
static int g_domain_count, g_domain_cap;
static LiquidGpu* g_gpu;
static char g_file_path[TL_LIQ_PATH_LEN];

static void frame_free(LqFrameData* f) {
    for (int i = 0; i < f->nwet; i++) free(f->wet[i].w);
    free(f->wet);
    free(f->vpos), free(f->quads), free(f->vvel), free(f->vage), free(f->vfoam), free(f->ppos), free(f->pval), free(f->wpos), free(f->wtype);
    memset(f, 0, sizeof *f);
}

static void cp_free(LqCheckpoint* c) {
    lq_particles_free(&c->p);
    lq_ww_free(&c->w);
    memset(c, 0, sizeof *c);
}

static void domain_drop_cache(LqDomain* d, bool keep_baked) {
    for (int i = 0; i < d->frame_count; i++)
        if (!keep_baked || !d->frames[i].baked) frame_free(&d->frames[i]);
    for (int i = 0; i < d->cp_count; i++) cp_free(&d->cps[i]);
    d->cp_count = 0;
    d->bytes = 0;
    for (int i = 0; i < d->frame_count; i++) d->bytes += d->frames[i].bytes;
}

static void domain_free(LqDomain* d) {
    domain_drop_cache(d, false);
    free(d->frames);
    free(d->cps);
    lq_sim_free(&d->sim);
    free(d->dpos), free(d->dval), free(d->wpos), free(d->wtype);
    lq_particles_free(&d->imp);
    phys_world_free(&d->world);
    wet_free(d);
    for (int i = 0; i < d->hist_count; i++) free(d->hist[i].pos);
    free(d->hist);
    if (g_gpu) lq_gpu_forget(g_gpu, d->uid);
    simcol_client_free(d->col);
    free(d);
}

static LqDomain* domain_find(const Scene* s, uint32_t uid) {
    for (int i = 0; i < g_domain_count; i++)
        if (g_domains[i]->scene == s && g_domains[i]->uid == uid) return g_domains[i];
    return NULL;
}

static LqDomain* domain_get(const Scene* s, uint32_t uid) {
    LqDomain* d = domain_find(s, uid);
    if (d) return d;
    if (g_domain_count == g_domain_cap) {
        int cap = g_domain_cap ? g_domain_cap * 2 : 8;
        LqDomain** nd = realloc(g_domains, sizeof *nd * (size_t)cap);
        if (!nd) return NULL;
        g_domains = nd;
        g_domain_cap = cap;
    }
    d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->scene = s;
    d->uid = uid;
    d->sim_mat = d->shown_xf = mat4_identity();
    d->shown = INT_MIN;
    d->cp_every = LQ_CP_EVERY;
    g_domains[g_domain_count++] = d;
    return d;
}

static void domain_remove_at(int i) {
    domain_free(g_domains[i]);
    g_domains[i] = g_domains[--g_domain_count];
}

void liquid_set_file_path(const char* p) { snprintf(g_file_path, sizeof g_file_path, "%s", p ? p : ""); }

void liquid_set_gpu(LiquidGpu* gpu) {
    if (gpu == g_gpu) return;
    // the GPU states are lost: the domains simulate again from their last checkpoint
    for (int i = 0; i < g_domain_count; i++)
        if (g_domains[i]->on_gpu) g_domains[i]->sim_ok = false, g_domains[i]->on_gpu = false;
    g_gpu = gpu;
}
LiquidGpu* liquid_get_gpu(void) { return g_gpu; }

// ---------------------------------------------------------------------------------------------------------------------
// Keys
// ---------------------------------------------------------------------------------------------------------------------

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

// The settings that change the simulation (not the display ones)
static uint64_t settings_key(uint64_t h, const LiquidSettings* ls) {
    LiquidSettings c = *ls;
    c.uid = 0;
    c.display = 0, c.color_by = 0, c.display_max = 0;
    c.cache_mb = 0, c.bake_to_disk = false;
    memset(c.cache_dir, 0, sizeof c.cache_dir);
    c.mesh_on = false;
    c.ww_material_slot = 0; // S16: the whitewater's material is the render's, not the simulation's
    c.tank_in_ocean = false; // S15: the ocean around the tank does not change the tank's simulation
    return fnv(h, &c, sizeof c);
}

// The domain's box in world space (the stored mesh's bounds: the evaluated mesh is the liquid)
static bool domain_box(const Scene* s, int object, vec3* lo, vec3* hi) {
    const Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0) return false;
    const Mesh* m = &s->meshes[o->mesh];
    if (!m->vert_count) return false;
    vec3 a = v3(FLT_MAX, FLT_MAX, FLT_MAX), b = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (uint32_t v = 0; v < m->vert_count; v++) a = v3_min(a, m->co[v]), b = v3_max(b, m->co[v]);
    mat4 w = object_matrix(o);
    *lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), *hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (int i = 0; i < 8; i++) {
        vec3 c = v3((i & 1) ? b.x : a.x, (i & 2) ? b.y : a.y, (i & 4) ? b.z : a.z);
        vec3 p = mat4_mul_point(w, c);
        *lo = v3_min(*lo, p), *hi = v3_max(*hi, p);
    }
    return true;
}

static uint64_t domain_key(const Scene* s, int object, const LiquidSettings* ls) {
    uint64_t h = settings_key(1469598103934665603ull, ls);
    vec3 lo, hi;
    if (domain_box(s, object, &lo, &hi)) h = fnv(h, &lo, sizeof lo), h = fnv(h, &hi, sizeof hi);
    vec3 g = s->use_gravity ? s->gravity : v3(0, 0, 0);
    h = fnv(h, &g, sizeof g);
    h = fnv(h, &s->fps, sizeof s->fps);
    // the sources' settings and meshes (their motion is part of the frames, not of the key)
    for (int i = 0; i < s->mods.count; i++) {
        const Modifier* md = &s->mods.items[i];
        if (md->type != MOD_LIQUID || md->liquid.role == LIQ_DOMAIN || md->liquid.role == LIQ_OCEAN) continue;
        h = fnv(h, &md->object, sizeof md->object);
        h = settings_key(h, &md->liquid);
        const Object* o = &s->objects[md->object];
        if (o->mesh >= 0) h = fnv(h, &s->meshes[o->mesh].revision, sizeof(uint32_t));
        uint32_t f = md->flags & (MODF_VIEWPORT | MODF_RENDER);
        h = fnv(h, &f, sizeof f);
        // a source that doesn't move by itself, moved by hand: simulated again (an animated one's motion is in the frames)
        bool animated = o->parent >= 0;
        for (int l = 0; l < TL_MAX_ANIM_LAYERS && !animated; l++) animated = o->layer_action[l] >= 0;
        animated = animated || nla_object_has(s, md->object); // NLA strips
        if (!animated && !(md->liquid.effector_buoyancy && o->rigid.type == RB_ACTIVE)) {
            h = fnv(h, &o->loc, sizeof o->loc), h = fnv(h, &o->rot, sizeof o->rot), h = fnv(h, &o->scale, sizeof o->scale);
        }
        // a floating body: its rigid body settings, its start and the world's (two-way: the body's motion comes back)
        if (md->liquid.role == LIQ_EFFECTOR && md->liquid.effector_buoyancy && o->rigid.type == RB_ACTIVE) {
            h = fnv(h, &o->rigid, sizeof o->rigid);
            h = fnv(h, &o->loc, sizeof o->loc), h = fnv(h, &o->rot, sizeof o->rot), h = fnv(h, &o->scale, sizeof o->scale);
            int w[4] = { s->rigid.substeps, s->rigid.solver_iterations, s->rigid.frame_start, s->rigid.enabled };
            h = fnv(h, w, sizeof w);
            h = fnv(h, &s->rigid.time_scale, sizeof s->rigid.time_scale);
        }
    }
    return h;
}

// ---------------------------------------------------------------------------------------------------------------------
// Sources: the flows and effectors of the frame on the grid
// ---------------------------------------------------------------------------------------------------------------------

static LqHistory* history_of(LqDomain* d, int object) {
    for (int i = 0; i < d->hist_count; i++)
        if (d->hist[i].object == object) return &d->hist[i];
    if (d->hist_count == d->hist_cap) {
        int cap = d->hist_cap ? d->hist_cap * 2 : 8;
        LqHistory* n = realloc(d->hist, sizeof *n * (size_t)cap);
        if (!n) return NULL;
        d->hist = n;
        d->hist_cap = cap;
    }
    LqHistory* hst = &d->hist[d->hist_count++];
    memset(hst, 0, sizeof *hst);
    hst->object = object;
    hst->frame = INT_MIN;
    return hst;
}

typedef struct VoxObj {
    const float* tri;     // 9 floats per triangle (world)
    const float* tvel;    // 9 per triangle: the vertex velocities
    int tris;
} VoxObj;

static float point_tri_dist2(const float* p, const float* t, float* bary) {
    // Ericson's closest point on a triangle
    vec3 P = v3(p[0], p[1], p[2]), A = v3(t[0], t[1], t[2]), B = v3(t[3], t[4], t[5]), C = v3(t[6], t[7], t[8]);
    vec3 ab = v3_sub(B, A), ac = v3_sub(C, A), ap = v3_sub(P, A);
    float d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    float u, v, w;
    if (d1 <= 0 && d2 <= 0) u = 1, v = 0, w = 0;
    else {
        vec3 bp = v3_sub(P, B);
        float d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
        if (d3 >= 0 && d4 <= d3) u = 0, v = 1, w = 0;
        else {
            float vc = d1 * d4 - d3 * d2;
            if (vc <= 0 && d1 >= 0 && d3 <= 0) {
                float t2 = d1 / (d1 - d3);
                u = 1 - t2, v = t2, w = 0;
            } else {
                vec3 cp = v3_sub(P, C);
                float d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
                if (d6 >= 0 && d5 <= d6) u = 0, v = 0, w = 1;
                else {
                    float vb = d5 * d2 - d1 * d6;
                    if (vb <= 0 && d2 >= 0 && d6 <= 0) {
                        float t2 = d2 / (d2 - d6);
                        u = 1 - t2, v = 0, w = t2;
                    } else {
                        float va = d3 * d6 - d5 * d4;
                        if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) {
                            float t2 = (d4 - d3) / ((d4 - d3) + (d5 - d6));
                            u = 0, v = 1 - t2, w = t2;
                        } else {
                            float den = 1.0f / (va + vb + vc);
                            v = vb * den, w = vc * den, u = 1 - v - w;
                        }
                    }
                }
            }
        }
    }
    vec3 q = v3_add(v3_add(v3_scale(A, u), v3_scale(B, v)), v3_scale(C, w));
    if (bary) bary[0] = u, bary[1] = v, bary[2] = w;
    vec3 dd = v3_sub(P, q);
    return v3_dot(dd, dd);
}

// Per cell of the object's bounding box: inside (ray parity along +z) and the distance / nearest triangle within band
typedef struct VoxOut {
    int lo[3], hi[3];       // cell box (inclusive)
    int dims[3];
    uint8_t* inside;
    float* dist;            // m (band, else FLT_MAX)
    int* near_tri;
    float* bary;            // 3 per cell
} VoxOut;

typedef struct VoxCtx {
    const LqGrid* g;
    const VoxObj* obj;
    VoxOut* out;
    float band;
    int* zbucket_start;     // triangles by slab
    int* zbucket;
    int slabs, slab;        // cells per slab
} VoxCtx;

static inline size_t vidx(const VoxOut* o, int i, int j, int k) {
    return (size_t)(i - o->lo[0]) + (size_t)o->dims[0] * ((size_t)(j - o->lo[1]) + (size_t)o->dims[1] * (size_t)(k - o->lo[2]));
}

static void vox_dist_slab(void* arg, int sl) {
    VoxCtx* c = arg;
    const LqGrid* g = c->g;
    VoxOut* o = c->out;
    int k0 = o->lo[2] + sl * c->slab, k1 = k0 + c->slab - 1;
    if (k1 > o->hi[2]) k1 = o->hi[2];
    float h = g->h, band = c->band;
    for (int q = c->zbucket_start[sl]; q < c->zbucket_start[sl + 1]; q++) {
        int t = c->zbucket[q];
        const float* tr = c->obj->tri + 9 * (size_t)t;
        float mn[3], mx[3];
        for (int a = 0; a < 3; a++) {
            mn[a] = fminf(tr[a], fminf(tr[3 + a], tr[6 + a])) - band;
            mx[a] = fmaxf(tr[a], fmaxf(tr[3 + a], tr[6 + a])) + band;
        }
        float org[3] = { g->origin.x, g->origin.y, g->origin.z };
        int lo[3], hi[3];
        for (int a = 0; a < 3; a++) {
            lo[a] = (int)ceilf((mn[a] - org[a]) / h - 0.5f);
            hi[a] = (int)floorf((mx[a] - org[a]) / h - 0.5f);
            if (lo[a] < o->lo[a]) lo[a] = o->lo[a];
            if (hi[a] > o->hi[a]) hi[a] = o->hi[a];
        }
        if (lo[2] < k0) lo[2] = k0;
        if (hi[2] > k1) hi[2] = k1;
        for (int k = lo[2]; k <= hi[2]; k++)
            for (int j = lo[1]; j <= hi[1]; j++)
                for (int i = lo[0]; i <= hi[0]; i++) {
                    float p[3] = { org[0] + (i + 0.5f) * h, org[1] + (j + 0.5f) * h, org[2] + (k + 0.5f) * h };
                    float b[3];
                    float d2 = point_tri_dist2(p, tr, b);
                    if (d2 > band * band) continue;
                    size_t id = vidx(o, i, j, k);
                    float d = sqrtf(d2);
                    // ties: the lower triangle index (the slabs see triangles in index order)
                    if (d < o->dist[id]) {
                        o->dist[id] = d;
                        o->near_tri[id] = t;
                        memcpy(o->bary + 3 * id, b, sizeof b);
                    }
                }
    }
}

// Ray parity along +z from below for each column of the box
static void vox_parity(const LqGrid* g, const VoxObj* obj, VoxOut* o) {
    float h = g->h;
    // jitter of the columns so rays don't run through vertices and edges
    float jx = 0.0137f * h, jy = 0.0291f * h;
    uint8_t* flip = o->inside; // flips at the first cell above a crossing, then prefix xor
    for (int t = 0; t < obj->tris; t++) {
        const float* tr = obj->tri + 9 * (size_t)t;
        float mnx = fminf(tr[0], fminf(tr[3], tr[6])), mxx = fmaxf(tr[0], fmaxf(tr[3], tr[6]));
        float mny = fminf(tr[1], fminf(tr[4], tr[7])), mxy = fmaxf(tr[1], fmaxf(tr[4], tr[7]));
        int i0 = (int)ceilf((mnx - jx - g->origin.x) / h - 0.5f), i1 = (int)floorf((mxx - jx - g->origin.x) / h - 0.5f);
        int j0 = (int)ceilf((mny - jy - g->origin.y) / h - 0.5f), j1 = (int)floorf((mxy - jy - g->origin.y) / h - 0.5f);
        if (i0 < o->lo[0]) i0 = o->lo[0];
        if (j0 < o->lo[1]) j0 = o->lo[1];
        if (i1 > o->hi[0]) i1 = o->hi[0];
        if (j1 > o->hi[1]) j1 = o->hi[1];
        float ax = tr[0], ay = tr[1], bx = tr[3], by = tr[4], cx = tr[6], cy = tr[7];
        float den = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy);
        if (fabsf(den) < 1e-20f) continue;
        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++) {
                float px = g->origin.x + (i + 0.5f) * h + jx, py = g->origin.y + (j + 0.5f) * h + jy;
                float l1 = ((by - cy) * (px - cx) + (cx - bx) * (py - cy)) / den;
                float l2 = ((cy - ay) * (px - cx) + (ax - cx) * (py - cy)) / den;
                float l3 = 1.0f - l1 - l2;
                if (l1 < 0 || l2 < 0 || l3 < 0) continue;
                float z = l1 * tr[2] + l2 * tr[5] + l3 * tr[8];
                int k = (int)ceilf((z - g->origin.z) / h - 0.5f); // first cell center above z
                if (k < o->lo[2]) k = o->lo[2];
                if (k > o->hi[2]) continue;
                flip[vidx(o, i, j, k)] ^= 1;
            }
    }
    for (int j = o->lo[1]; j <= o->hi[1]; j++)
        for (int i = o->lo[0]; i <= o->hi[0]; i++) {
            uint8_t in = 0;
            for (int k = o->lo[2]; k <= o->hi[2]; k++) {
                size_t id = vidx(o, i, j, k);
                in ^= flip[id];
                flip[id] = in;
            }
        }
}

static void vox_free(VoxOut* o) {
    free(o->inside), free(o->dist), free(o->near_tri), free(o->bary);
    memset(o, 0, sizeof *o);
}

static bool voxelize(const LqGrid* g, const VoxObj* obj, float band, VoxOut* o) {
    memset(o, 0, sizeof *o);
    if (!obj->tris) return false;
    float mn[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, mx[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
    for (int t = 0; t < obj->tris * 3; t++)
        for (int a = 0; a < 3; a++) mn[a] = fminf(mn[a], obj->tri[3 * t + a]), mx[a] = fmaxf(mx[a], obj->tri[3 * t + a]);
    float org[3] = { g->origin.x, g->origin.y, g->origin.z };
    int lim[3] = { g->nx - 1, g->ny - 1, g->nz - 1 };
    for (int a = 0; a < 3; a++) {
        o->lo[a] = (int)floorf((mn[a] - band - org[a]) / g->h) - 1;
        o->hi[a] = (int)ceilf((mx[a] + band - org[a]) / g->h) + 1;
        if (o->lo[a] < 0) o->lo[a] = 0;
        if (o->hi[a] > lim[a]) o->hi[a] = lim[a];
        if (o->hi[a] < o->lo[a]) return false;
        o->dims[a] = o->hi[a] - o->lo[a] + 1;
    }
    size_t n = (size_t)o->dims[0] * o->dims[1] * o->dims[2];
    o->inside = calloc(n, 1);
    o->dist = malloc(n * sizeof(float));
    o->near_tri = malloc(n * sizeof(int));
    o->bary = malloc(n * 3 * sizeof(float));
    if (!o->inside || !o->dist || !o->near_tri || !o->bary) {
        vox_free(o);
        return false;
    }
    for (size_t i = 0; i < n; i++) o->dist[i] = FLT_MAX, o->near_tri[i] = -1;
    vox_parity(g, obj, o);
    // distance band, by slabs of cells: each slab takes the triangles whose band reaches it, in index order
    VoxCtx c = { g, obj, o, band, NULL, NULL, 0, 4 };
    c.slabs = (o->dims[2] + c.slab - 1) / c.slab;
    c.zbucket_start = calloc((size_t)c.slabs + 1, sizeof(int));
    if (!c.zbucket_start) {
        vox_free(o);
        return false;
    }
    for (int pass = 0; pass < 2; pass++) {
        int* cur = pass ? calloc((size_t)c.slabs, sizeof(int)) : NULL;
        if (pass) {
            for (int sl = 0; sl < c.slabs; sl++) c.zbucket_start[sl + 1] += c.zbucket_start[sl];
            c.zbucket = malloc(sizeof(int) * (size_t)(c.zbucket_start[c.slabs] + 1));
            if (!c.zbucket || !cur) {
                free(cur), free(c.zbucket), free(c.zbucket_start);
                vox_free(o);
                return false;
            }
        }
        for (int t = 0; t < obj->tris; t++) {
            const float* tr = obj->tri + 9 * (size_t)t;
            float z0 = fminf(tr[2], fminf(tr[5], tr[8])) - band, z1 = fmaxf(tr[2], fmaxf(tr[5], tr[8])) + band;
            int k0 = (int)floorf((z0 - org[2]) / g->h - 0.5f) - o->lo[2], k1 = (int)ceilf((z1 - org[2]) / g->h - 0.5f) - o->lo[2];
            int s0 = k0 < 0 ? 0 : k0 / c.slab, s1 = k1 < 0 ? -1 : k1 / c.slab;
            if (s1 >= c.slabs) s1 = c.slabs - 1;
            for (int sl = s0; sl <= s1; sl++) {
                if (!pass) c.zbucket_start[sl + 1]++;
                else c.zbucket[c.zbucket_start[sl] + cur[sl]++] = t;
            }
        }
        free(cur);
    }
    tl_parallel_for(c.slabs, vox_dist_slab, &c);
    free(c.zbucket), free(c.zbucket_start);
    return true;
}

// The world triangles of an object's evaluated mesh, with their vertices' velocities from the last frame seen
static int object_triangles(LqDomain* d, Scene* s, int object, float dt, float** tri, float** tvel) {
    *tri = *tvel = NULL;
    const Object* o = &s->objects[object];
    const Mesh* m = object_eval_mesh(s, o);
    if (!m || !m->tri_count || !m->rverts) return 0;
    mat4 w = object_matrix(o);
    int nt = (int)m->tri_count;
    *tri = malloc(sizeof(float) * 9 * (size_t)nt);
    *tvel = calloc((size_t)nt * 9, sizeof(float));
    float* wp = malloc(sizeof(float) * 3 * (size_t)m->rvert_count);
    if (!*tri || !*tvel || !wp) {
        free(*tri), free(*tvel), free(wp);
        *tri = *tvel = NULL;
        return 0;
    }
    for (uint32_t v = 0; v < m->rvert_count; v++) {
        vec3 p = mat4_mul_point(w, v3(m->rverts[v].pos[0], m->rverts[v].pos[1], m->rverts[v].pos[2]));
        wp[3 * v] = p.x, wp[3 * v + 1] = p.y, wp[3 * v + 2] = p.z;
    }
    LqHistory* hst = history_of(d, object);
    bool have = hst && hst->frame == s->frame_current - 1 && hst->count == (int)m->rvert_count && dt > 0.0f;
    for (int t = 0; t < nt; t++)
        for (int c = 0; c < 3; c++) {
            uint32_t v = m->rindices[3 * t + c];
            memcpy(*tri + 9 * t + 3 * c, wp + 3 * v, 12);
            if (have)
                for (int a = 0; a < 3; a++) (*tvel)[9 * t + 3 * c + a] = (wp[3 * v + a] - hst->pos[3 * v + a]) / dt;
        }
    if (hst && hst->frame != s->frame_current) {
        free(hst->pos);
        hst->pos = wp;
        hst->count = (int)m->rvert_count;
        hst->frame = s->frame_current;
        hst->world = w;
    } else free(wp);
    return nt;
}

static bool modifier_on(const Modifier* md) { return (md->flags & MODF_VIEWPORT) != 0; }

// Fills d->sim.src (and the flows) for the scene's current frame
typedef struct FieldCtx {
    LqDomain* d;
    LqSim* sim;
    PhysWeights weights;
} FieldCtx;

static void field_slice(void* arg, int k) {
    FieldCtx* c = arg;
    const LqGrid* g = &c->sim->g;
    LqSources* src = &c->sim->src;
    for (int j = 0; j < g->sy; j++)
        for (int i = 0; i < g->sx; i++) {
            size_t id = lq_idx(g, i, j, k);
            if (src->solid[id]) continue;
            for (int a = 0; a < 3; a++) {
                int li = i - (a == 0), lj = j - (a == 1), lk = k - (a == 2);
                if (li < 0 || lj < 0 || lk < 0 || src->solid[lq_idx(g, li, lj, lk)]) continue;
                // the face's centre (the lower face of cell (i,j,k) along a)
                vec3 p = v3_add(g->origin, v3(((float)i + (a == 0 ? 0.0f : 0.5f)) * g->h, ((float)j + (a == 1 ? 0.0f : 0.5f)) * g->h,
                                              ((float)k + (a == 2 ? 0.0f : 0.5f)) * g->h));
                vec3 f = phys_world_force(&c->d->world, &c->weights, p, v3(0, 0, 0), g->h, 0.0f, (int)id, 0);
                src->svel[a][id] = ((const float*)&f)[a]; // N per kg: an acceleration
            }
        }
}

// A floating body's world triangles, kept for the integral of the pressure over its surface (liquid_solver.c)
static void keep_body_triangles(LqSim* sim, int object, const float* tri, int nt) {
    if (sim->nbtri + nt > sim->cap_btri) {
        int cap = sim->cap_btri ? sim->cap_btri : 256;
        while (cap < sim->nbtri + nt) cap *= 2;
        float* t = realloc(sim->btri, sizeof(float) * 9 * (size_t)cap);
        if (t) sim->btri = t;
        int* b = t ? realloc(sim->btri_body, sizeof(int) * (size_t)cap) : NULL;
        if (b) sim->btri_body = b;
        if (!t || !b) return;
        sim->cap_btri = cap;
    }
    memcpy(sim->btri + 9 * (size_t)sim->nbtri, tri, sizeof(float) * 9 * (size_t)nt);
    for (int i = 0; i < nt; i++) sim->btri_body[sim->nbtri + i] = object;
    sim->nbtri += nt;
}

// A flow's cell: emits with the flow's velocity (the object's motion, the initial one, along the surface's normal)
static void flow_cell(LqSources* src, size_t id, const LiquidSettings* ls, vec3 vel, const float* tri, int t, int fi) {
    src->flow[id] = (int16_t)fi;
    vec3 v = v3_scale(vel, ls->source_factor);
    if (ls->use_initial_velocity) v = v3_add(v, v3(ls->initial_velocity[0], ls->initial_velocity[1], ls->initial_velocity[2]));
    if (ls->normal_factor != 0.0f && t >= 0) {
        const float* tr = tri + 9 * (size_t)t;
        vec3 e1 = v3(tr[3] - tr[0], tr[4] - tr[1], tr[5] - tr[2]), e2 = v3(tr[6] - tr[0], tr[7] - tr[1], tr[8] - tr[2]);
        vec3 nn = v3_norm(v3_cross(e1, e2));
        v = v3_add(v, v3_scale(nn, ls->normal_factor));
    }
    src->fvel[0][id] = v.x, src->fvel[1][id] = v.y, src->fvel[2][id] = v.z;
}

// S2: an effector the GPU grids can stand for: a plain solid (not a container, not a thin plane, not a floating
// body, not sticky: those keep the CPU voxelization, which also feeds the buoyancy and the wetness).
static bool sdf_effector(const Scene* s, const Modifier* md, int domain_object) {
    const LiquidSettings* ls = &md->liquid;
    if (md->type != MOD_LIQUID || ls->role != LIQ_EFFECTOR || md->object == domain_object || !modifier_on(md) || !ls->effector_use) return false;
    if (ls->effector_invert || ls->effector_planar || ls->effector_adhesion > 0.0f) return false;
    if (!simcol_object_ok(s, md->object)) return false;
    return !(ls->effector_buoyancy && s->objects[md->object].rigid.type == RB_ACTIVE);
}

// The grids of this frame's effectors (GPU solver, the scene's option); build_sources then leaves them out.
static void sdf_colliders(LqDomain* d, Scene* s, int domain_object, bool gpu) {
    d->sdf_count = 0;
    d->ms_sdf = d->ms_sdf_gpu = 0.0;
    if (!gpu || !simcol_enabled(s)) {
        if (d->col) {
            lq_gpu_set_sdf(g_gpu, d->uid, NULL, NULL, NULL);
            simcol_client_free(d->col);
            d->col = NULL;
        }
        return;
    }
    SimColObject objs[SDF_MAX_COLLIDERS];
    int n = 0;
    for (int mi = 0; mi < s->mods.count && n < SDF_MAX_COLLIDERS; mi++) {
        const Modifier* md = &s->mods.items[mi];
        if (md->object < 0 || md->object >= s->object_count || !sdf_effector(s, md, domain_object)) continue;
        objs[n++] = (SimColObject){ md->object, 0.0f, md->liquid.surface_thickness };
    }
    if (!d->col) d->col = simcol_client_create();
    if (!d->col) return;
    float fps = s->fps > 0 ? s->fps : 24.0f;
    bool reset = d->sdf_frame != s->frame_current - 1;
    SdfSet* set = simcol_client_update(d->col, s, objs, n, d->sim.g.h, 1.0f / fps, reset, NULL);
    d->sdf_frame = s->frame_current;
    SimColStats st = simcol_client_stats(d->col);
    d->sdf_count = set ? sdf_set_count(set) : 0;
    d->ms_sdf = st.wall_ms, d->ms_sdf_gpu = st.gpu_ms;
}

static void build_sources(LqDomain* d, Scene* s, int domain_object) {
    LqSim* sim = &d->sim;
    const LqGrid* g = &sim->g;
    LqSources* src = &sim->src;
    size_t n = g->nodes;
    // the force fields of the scene now (phys_world_build skips an unchanged world)
    if (!phys_world_build(&d->world, s, (float)s->frame_current, PHYS_WORLD_FIELDS)) d->world.fields = 0;
    // nothing moved or changed since the last frame: the same grids (static obstacles and emitters cost nothing)
    uint64_t key = fnv(1469598103934665603ull, &g->nodes, sizeof g->nodes);
    key = fnv(key, &d->world.key, sizeof d->world.key);
    key = fnv(key, &d->world.fields, sizeof d->world.fields);
    key = fnv(key, &g->h, sizeof g->h);
    key = fnv(key, &g->origin, sizeof g->origin);
    for (int mi = 0; mi < s->mods.count; mi++) {
        const Modifier* md = &s->mods.items[mi];
        if (md->type != MOD_LIQUID || md->liquid.role == LIQ_DOMAIN || md->liquid.role == LIQ_OCEAN || md->object < 0 || md->object >= s->object_count)
            continue;
        const Object* o = &s->objects[md->object];
        key = settings_key(key, &md->liquid);
        key = fnv(key, &md->flags, sizeof md->flags);
        bool on_gpu = simcol_client_has(d->col, md->object) && md->liquid.role == LIQ_EFFECTOR; // S2: not voxelized here
        key = fnv(key, &on_gpu, sizeof on_gpu);
        if (on_gpu) continue;
        mat4 w = object_matrix(o);
        key = fnv(key, &w, sizeof w);
        const Mesh* m = object_has_mesh(o) ? object_eval_mesh(s, o) : NULL;
        if (m) {
            key = fnv(key, &m, sizeof m);
            key = fnv(key, &m->revision, sizeof m->revision);
            key = fnv(key, &s->meshes[o->mesh].deform_serial, sizeof(uint32_t));
        }
        bool body = md->liquid.effector_buoyancy && o->rigid.type == RB_ACTIVE;
        key = fnv(key, &body, sizeof body);
    }
    if (key == src->key && src->key) return;
    src->key = key;
    memset(src->solid, 0, n);
    for (int a = 0; a < 3; a++) memset(src->svel[a], 0, n * 4), memset(src->fvel[a], 0, n * 4), memset(src->sadv[a], 0, n * 4);
    memset(src->sadh, 0, n * 4);
    src->any_adh = false;
    for (size_t i = 0; i < n; i++) src->sphi[i] = 1e9f, src->flow[i] = -1, src->body[i] = -1;
    src->body_cells = 0;
    sim->nbtri = 0;
    sim->flow_count = 0;
    float dt = s->fps > 0 ? 1.0f / s->fps : 1.0f / 24.0f;
    for (int mi = 0; mi < s->mods.count; mi++) {
        const Modifier* md = &s->mods.items[mi];
        if (md->type != MOD_LIQUID || md->liquid.role == LIQ_DOMAIN || md->liquid.role == LIQ_OCEAN || md->object == domain_object || !modifier_on(md))
            continue;
        const LiquidSettings* ls = &md->liquid;
        int object = md->object;
        if (object < 0 || object >= s->object_count) continue;
        bool effector = ls->role == LIQ_EFFECTOR;
        if (effector && !ls->effector_use) continue;
        if (effector && simcol_client_has(d->col, object)) continue; // S2: a signed distance grid on the GPU
        if (!effector && !ls->flow_use && ls->flow_behavior != LIQ_FLOW_OUTFLOW) continue;
        float* tri;
        float* tvel;
        int nt = object_triangles(d, s, object, dt, &tri, &tvel);
        if (!nt) continue;
        VoxObj vo = { tri, tvel, nt };
        float thick = ls->surface_thickness > 0.0f ? ls->surface_thickness : g->h;
        float band = effector ? fmaxf(2.0f * g->h, thick) : fmaxf(1.5f * g->h, ls->surface_distance);
        VoxOut vx;
        if (!voxelize(g, &vo, band, &vx)) {
            free(tri), free(tvel);
            continue;
        }
        int fi = -1;
        if (!effector) {
            if (sim->flow_count == sim->flow_cap) {
                int cap = sim->flow_cap ? sim->flow_cap * 2 : 8;
                LqFlow* nf = realloc(sim->flows, sizeof *nf * (size_t)cap);
                if (nf) sim->flows = nf, sim->flow_cap = cap;
            }
            if (sim->flow_count < sim->flow_cap) {
                fi = sim->flow_count++;
                sim->flows[fi].object = object;
                sim->flows[fi].behavior = ls->flow_behavior;
                sim->flows[fi].viscosity = ls->flow_viscosity;
                sim->flows[fi].lifetime = ls->flow_lifetime;
            }
        }
        bool body = effector && ls->effector_buoyancy && s->objects[object].rigid.type == RB_ACTIVE;
        int emitted = 0, best_t = -1;
        float best_dist = FLT_MAX;
        size_t best_id = 0;
        vec3 best_vel = v3(0, 0, 0);
        for (int k = vx.lo[2]; k <= vx.hi[2]; k++)
            for (int j = vx.lo[1]; j <= vx.hi[1]; j++)
                for (int i = vx.lo[0]; i <= vx.hi[0]; i++) {
                    size_t vi = vidx(&vx, i, j, k);
                    size_t id = lq_idx(g, i, j, k);
                    bool in = vx.inside[vi] != 0;
                    float dist = vx.dist[vi];
                    int t = vx.near_tri[vi];
                    vec3 vel = v3(0, 0, 0);
                    if (t >= 0) {
                        const float* b = vx.bary + 3 * vi;
                        const float* tv = tvel + 9 * (size_t)t;
                        for (int a = 0; a < 3; a++) ((float*)&vel)[a] = b[0] * tv[a] + b[1] * tv[3 + a] + b[2] * tv[6 + a];
                    }
                    if (effector) {
                        bool solid;
                        float sd;
                        if (ls->effector_planar) {
                            solid = dist <= thick;
                            sd = dist - thick;
                        } else if (ls->effector_invert) {
                            solid = !in;
                            sd = in ? fminf(dist, 1e9f) : -fminf(dist, 1e9f);
                        } else {
                            solid = in;
                            sd = in ? -fminf(dist, 1e9f) : fminf(dist, 1e9f);
                        }
                        if (dist == FLT_MAX) sd = solid ? -1e9f : 1e9f;
                        if (sd < src->sphi[id]) src->sphi[id] = sd;
                        // a sticky effector: its adhesion fades over LQ_ADH_BAND cells outside it (the forces pass reads it)
                        float band_adh = LQ_ADH_BAND * g->h;
                        if (!solid && ls->effector_adhesion > 0.0f && sd > 0.0f && sd < band_adh) {
                            float w = fminf(ls->effector_adhesion, 1.0f) * (1.0f - sd / band_adh);
                            if (w > src->sadh[id]) {
                                src->sadh[id] = w;
                                src->sadv[0][id] = vel.x, src->sadv[1][id] = vel.y, src->sadv[2][id] = vel.z;
                                src->any_adh = true;
                            }
                        }
                        if (solid) {
                            src->solid[id] = 1;
                            for (int a = 0; a < 3; a++) {
                                // both faces of the cell take the solid's velocity (a face between two solids:
                                // either's)
                                float va = ((float*)&vel)[a];
                                src->svel[a][id] = va;
                                size_t up = lq_idx(g, i + (a == 0), j + (a == 1), k + (a == 2));
                                src->svel[a][up] = va;
                            }
                            if (body) src->body[id] = (int16_t)(object < 32767 ? object : -1), src->body_cells++;
                        }
                    } else if (fi >= 0) {
                        bool emit = ls->flow_source == LIQ_SOURCE_SURFACE
                                        ? dist <= fmaxf(ls->surface_distance, 0.5f * g->h)
                                        : (in || (ls->surface_distance > 0.0f && dist <= ls->surface_distance));
                        bool in_domain = i >= 1 && j >= 1 && k >= 1 && i <= g->rx && j <= g->ry && k <= g->rz;
                        if (in_domain && dist < best_dist) best_dist = dist, best_id = id, best_t = t, best_vel = vel;
                        if (!emit || !in_domain) continue;
                        flow_cell(src, id, ls, vel, tri, t, fi);
                        emitted++;
                    }
                }
        // a flow thinner than a cell still emits from the cell nearest to it (a small nozzle at a low resolution)
        if (fi >= 0 && !emitted && best_dist < 0.75f * g->h) flow_cell(src, best_id, ls, best_vel, tri, best_t, fi);
        if (body) keep_body_triangles(sim, object, tri, nt);
        vox_free(&vx);
        free(tri), free(tvel);
    }
    // the force fields (physics.h): their acceleration on the faces away from the solids, kept in svel (only the solid
    // faces read it as a velocity; the others add it as a force, liquid_solver.c's forces_bc)
    if (d->world.fields > 0) {
        FieldCtx fc = { d, sim };
        phys_weights_defaults(&fc.weights);
        tl_parallel_for(g->sz, field_slice, &fc);
    }
    // the bodies' slots (by object)
    int need = s->object_count;
    if (need > sim->body_cap) {
        LqBody* nb = realloc(sim->bodies, sizeof *nb * (size_t)need);
        if (nb) {
            memset(nb + sim->body_cap, 0, sizeof *nb * (size_t)(need - sim->body_cap));
            sim->bodies = nb, sim->body_cap = need;
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Frames of the cache (compressed)
// ---------------------------------------------------------------------------------------------------------------------

static inline uint16_t qz(float v, float lo, float size) {
    float t = size > 0 ? (v - lo) / size : 0.0f;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return (uint16_t)lroundf(t * 65535.0f);
}
static inline float dq(uint16_t q, float lo, float size) { return lo + (float)q * (1.0f / 65535.0f) * size; }

static float display_value(const LqSim* s, int p, uint8_t by) {
    switch (by) {
    case LIQ_COLOR_VISCOSITY: {
        float v = s->p.visc[p];
        return v <= 1e-6f ? 0.0f : fminf(1.0f, (log10f(v) + 6.0f) / 7.0f);
    }
    case LIQ_COLOR_AGE: return fminf(1.0f, s->p.age[p] / 5.0f);
    case LIQ_COLOR_PLAIN: return 0.3f;
    default: {
        float v = sqrtf(s->p.vx[p] * s->p.vx[p] + s->p.vy[p] * s->p.vy[p] + s->p.vz[p] * s->p.vz[p]);
        return fminf(1.0f, v / 4.0f);
    }
    }
}

// The frame's data from the state: surface, display points, whitewater
static uint32_t g_frame_version;

// The surface's "velocity", "age" and "foam" (the names of mesh_attr.h) from the particles within two cells of each
// vertex and the foam whitewater; the GPU's particles are read back (positions, velocities, ages)
static void frame_attrs(LqDomain* d, LqFrameData* f, const LqSurface* m) {
    LqSim* s = &d->sim;
    if (f->nv <= 0) return;
    double t0 = tl_time_seconds();
    const LqParticles* src = &s->p;
    if (d->on_gpu && d->pva_frame == s->frame) src = &s->tmp; // the whitewater's read of this frame
    else if (d->on_gpu) src = g_gpu && lq_gpu_read_pva(g_gpu, d->uid, &s->tmp) ? &s->tmp : NULL;
    if (getenv("LQ_ATTRPROF")) printf("    atributos: ler a GPU %.1f ms\n", (tl_time_seconds() - t0) * 1000);
    if (!src) return;
    size_t nv = (size_t)f->nv;
    float* vel = malloc(sizeof(float) * 3 * nv);
    float* age = malloc(sizeof(float) * nv);
    float* foam = malloc(sizeof(float) * nv);
    f->vvel = malloc(sizeof(int16_t) * 3 * nv);
    f->vage = malloc(sizeof(uint16_t) * nv);
    f->vfoam = malloc(nv);
    bool ok = vel && age && foam && f->vvel && f->vage && f->vfoam &&
              lq_surface_attrs(m, src, s->ww.count ? &s->ww : NULL, 2.0f * s->g.h, vel, age, foam);
    if (ok) {
        for (size_t v = 0; v < 3 * nv; v++) f->vvel[v] = (int16_t)lroundf(fminf(32767.0f, fmaxf(-32767.0f, vel[v] * 500.0f)));
        for (size_t v = 0; v < nv; v++) {
            f->vage[v] = (uint16_t)lroundf(fminf(65535.0f, fmaxf(0.0f, age[v] * 100.0f)));
            f->vfoam[v] = (uint8_t)lroundf(fminf(1.0f, fmaxf(0.0f, foam[v])) * 255.0f);
        }
    } else {
        free(f->vvel), free(f->vage), free(f->vfoam);
        f->vvel = NULL, f->vage = NULL, f->vfoam = NULL;
    }
    free(vel), free(age), free(foam);
    g_prof[5] += tl_time_seconds() - t0;
}

// --- Wetness of the sticky effectors (session C) -------------------------------------------------------------------------
// An effector with adhesion gets the "wetness" attribute of mesh_attr.h on its mesh: 1 where the liquid touches a vertex
// (a particle within 1.5 cells), drying linearly over its dry time once the liquid left. The state goes on frame by frame
// with the simulation and every cached frame keeps its own (jumping back shows the wetness of that frame).

typedef struct LqWet {
    int object;
    int n;
    float* w;
} LqWet;

static void wet_free(LqDomain* d) {
    for (int i = 0; i < d->nwet; i++) free(d->wet[i].w);
    free(d->wet);
    d->wet = NULL;
    d->nwet = d->cap_wet = 0;
}

static void wet_reset(LqDomain* d) {
    for (int i = 0; i < d->nwet; i++) memset(d->wet[i].w, 0, sizeof(float) * (size_t)d->wet[i].n);
}

static LqWet* wet_of(LqDomain* d, int object, int n) {
    for (int i = 0; i < d->nwet; i++)
        if (d->wet[i].object == object) {
            LqWet* w = &d->wet[i];
            if (w->n != n) {
                float* nw = calloc((size_t)(n ? n : 1), sizeof(float));
                if (!nw) return NULL;
                free(w->w);
                w->w = nw;
                w->n = n;
            }
            return w;
        }
    if (d->nwet == d->cap_wet) {
        int cap = d->cap_wet ? d->cap_wet * 2 : 4;
        LqWet* nw = realloc(d->wet, sizeof *nw * (size_t)cap);
        if (!nw) return NULL;
        d->wet = nw;
        d->cap_wet = cap;
    }
    LqWet* w = &d->wet[d->nwet];
    w->object = object;
    w->n = n;
    w->w = calloc((size_t)(n ? n : 1), sizeof(float));
    if (!w->w) return NULL;
    d->nwet++;
    return w;
}

static bool sticky_effector(const Modifier* md) {
    return md->type == MOD_LIQUID && md->liquid.role == LIQ_EFFECTOR && md->liquid.effector_use &&
           md->liquid.effector_adhesion > 0.0f && modifier_on(md);
}

typedef struct WetCtx {
    const LqParticles* p;
    const int* head;
    const int* next;
    uint32_t mask;
    float h, r2, dry;
    const vec3* co;
    mat4 w;
    float* wet;
    int n;
} WetCtx;

static inline uint32_t wet_hash(int i, int j, int k) { return (uint32_t)i * 73856093u ^ (uint32_t)j * 19349663u ^ (uint32_t)k * 83492791u; }

static void wet_block(void* arg, int b) {
    WetCtx* c = arg;
    int v0 = b * 1024, v1 = v0 + 1024 < c->n ? v0 + 1024 : c->n;
    for (int v = v0; v < v1; v++) {
        vec3 x = mat4_mul_point(c->w, c->co[v]);
        int ci = (int)floorf(x.x / c->h), cj = (int)floorf(x.y / c->h), ck = (int)floorf(x.z / c->h);
        bool touch = false;
        for (int dz = -1; dz <= 1 && !touch; dz++)
            for (int dy = -1; dy <= 1 && !touch; dy++)
                for (int dx = -1; dx <= 1 && !touch; dx++)
                    for (int q = c->head[wet_hash(ci + dx, cj + dy, ck + dz) & c->mask]; q >= 0 && !touch; q = c->next[q]) {
                        float ex = c->p->px[q] - x.x, ey = c->p->py[q] - x.y, ez = c->p->pz[q] - x.z;
                        touch = ex * ex + ey * ey + ez * ez < c->r2;
                    }
        c->wet[v] = touch ? 1.0f : fmaxf(0.0f, c->wet[v] - c->dry);
    }
}

// One frame of wetting and drying from the liquid's particles at the frame (dt: its seconds)
static void wet_step(LqDomain* d, Scene* s, const LqParticles* p, float h, float dt) {
    int n = p ? p->count : 0;
    uint32_t cap = 1024;
    while (cap < 2u * (uint32_t)n && cap < (1u << 28)) cap *= 2;
    int* head = NULL;
    int* next = NULL;
    for (int mi = 0; mi < s->mods.count; mi++) {
        const Modifier* md = &s->mods.items[mi];
        if (!sticky_effector(md) || md->object < 0 || md->object >= s->object_count) continue;
        const Object* o = &s->objects[md->object];
        const Mesh* m = object_has_mesh(o) ? object_eval_mesh(s, o) : NULL;
        if (!m || !m->vert_count) continue;
        LqWet* w = wet_of(d, md->object, (int)m->vert_count);
        if (!w) continue;
        if (n && !head) { // the particles binned by cell (a hash: the liquid is anywhere in the domain)
            head = malloc(sizeof(int) * cap);
            next = malloc(sizeof(int) * (size_t)n);
            if (!head || !next) {
                free(head), free(next);
                return;
            }
            for (uint32_t i = 0; i < cap; i++) head[i] = -1;
            for (int q = 0; q < n; q++) {
                uint32_t k = wet_hash((int)floorf(p->px[q] / h), (int)floorf(p->py[q] / h), (int)floorf(p->pz[q] / h)) & (cap - 1);
                next[q] = head[k];
                head[k] = q;
            }
        }
        float dry = dt / fmaxf(md->liquid.effector_dry_time, 0.01f);
        if (!n) {
            for (int v = 0; v < w->n; v++) w->w[v] = fmaxf(0.0f, w->w[v] - dry);
            continue;
        }
        WetCtx c = { p, head, next, cap - 1, h, (1.5f * h) * (1.5f * h), dry, m->co, object_matrix(o), w->w, w->n };
        tl_parallel_for((w->n + 1023) / 1024, wet_block, &c);
    }
    free(head), free(next);
}

// The wetness now into a cached frame
static void wet_keep(const LqDomain* d, LqFrameData* f) {
    if (!d->nwet) return;
    f->wet = calloc((size_t)d->nwet, sizeof *f->wet);
    if (!f->wet) return;
    for (int i = 0; i < d->nwet; i++) {
        LqWetFrame* wf = &f->wet[f->nwet];
        wf->object = d->wet[i].object;
        wf->n = d->wet[i].n;
        wf->w = malloc((size_t)(wf->n ? wf->n : 1));
        if (!wf->w) continue;
        for (int v = 0; v < wf->n; v++) wf->w[v] = (uint8_t)lroundf(fminf(1.0f, fmaxf(0.0f, d->wet[i].w[v])) * 255.0f);
        f->bytes += (size_t)wf->n;
        f->nwet++;
    }
}

// A cached frame's wetness as the state to go on from (a checkpoint restored)
static void wet_from_frame(LqDomain* d, const LqFrameData* f) {
    wet_reset(d);
    for (int i = 0; f && i < f->nwet; i++) {
        LqWet* w = wet_of(d, f->wet[i].object, f->wet[i].n);
        if (w)
            for (int v = 0; v < w->n; v++) w->w[v] = (float)f->wet[i].w[v] * (1.0f / 255.0f);
    }
}

static void wet_write(Mesh* m, const LqWetFrame* wf) {
    if (!m || (int)m->vert_count != wf->n) return;
    float* a = mesh_attr_ensure(m, "wetness", MESH_ATTR_POINT, 1, false);
    if (!a) return;
    for (int v = 0; v < wf->n; v++) a[v] = (float)wf->w[v] * (1.0f / 255.0f);
    mesh_attr_changed(m, "wetness");
}

// The shown frame's wetness on the effectors' meshes (and their deformed copies: a character with an armature)
static void wet_apply(Scene* s, const LqFrameData* f) {
    for (int i = 0; f && i < f->nwet; i++) {
        const LqWetFrame* wf = &f->wet[i];
        if (wf->object < 0 || wf->object >= s->object_count) continue;
        Object* o = &s->objects[wf->object];
        if (o->type != OBJ_MESH || o->mesh < 0) continue;
        Mesh* m = &s->meshes[o->mesh];
        wet_write(m, wf);
        if (m->deform_on && m->deformed) wet_write(m->deformed, wf);
    }
}

static bool frame_make(LqDomain* d, const LiquidSettings* ls, LqFrameData* f) {
    LqSim* s = &d->sim;
    memset(f, 0, sizeof *f);
    f->version = ++g_frame_version;
    f->present = true;
    f->dom = d->sim_mat;
    f->has_dom = true;
    f->particles = s->p.count;
    vec3 lo = v3_add(s->g.origin, v3(s->g.h, s->g.h, s->g.h));
    vec3 size = v3((float)s->g.rx * s->g.h, (float)s->g.ry * s->g.h, (float)s->g.rz * s->g.h);
    f->lo = lo, f->size = size;
    double t0 = tl_time_seconds();
    if (ls->mesh_on) {
        LqSurface m;
        bool ok = false;
        if (d->on_gpu && g_gpu) ok = lq_gpu_surface(g_gpu, d->uid, s, &m);
        if (!ok) {
            if (d->on_gpu && g_gpu) lq_gpu_read_particles(g_gpu, d->uid, s), d->on_gpu = false;
            ok = lq_surface_build(&s->g, ls, s->p.px, s->p.py, s->p.pz, s->p.count, &m);
        }
        if (ok) {
            f->nv = m.vert_count, f->nq = m.quad_count;
            f->vpos = malloc(sizeof(uint16_t) * 3 * (size_t)(f->nv ? f->nv : 1));
            f->quads = malloc(sizeof(uint32_t) * 4 * (size_t)(f->nq ? f->nq : 1));
            if (f->vpos && f->quads) {
                for (int v = 0; v < f->nv; v++) {
                    f->vpos[3 * v + 0] = qz(m.pos[3 * v + 0], lo.x, size.x);
                    f->vpos[3 * v + 1] = qz(m.pos[3 * v + 1], lo.y, size.y);
                    f->vpos[3 * v + 2] = qz(m.pos[3 * v + 2], lo.z, size.z);
                }
                memcpy(f->quads, m.quads, sizeof(uint32_t) * 4 * (size_t)f->nq);
                frame_attrs(d, f, &m);
            } else f->nv = f->nq = 0;
            lq_surface_free(&m);
        }
    }
    d->ms_surface = (tl_time_seconds() - t0) * 1000.0;
    // display points: every k-th particle up to the maximum
    int max = ls->display_max > 0 ? ls->display_max : 1000000;
    if (ls->display != LIQ_SHOW_MESH) {
        int n = s->p.count;
        float* pos = NULL;
        float* val = NULL;
        int cnt = 0;
        bool gpu_ok = false;
        if (d->on_gpu && g_gpu) {
            int cap = n < max ? n : max;
            pos = malloc(sizeof(float) * 3 * (size_t)(cap ? cap : 1));
            val = malloc(sizeof(float) * (size_t)(cap ? cap : 1));
            gpu_ok = pos && val && lq_gpu_display(g_gpu, d->uid, s, max, ls->color_by, pos, val, &cnt);
        }
        int stride = n > max ? (n + max - 1) / max : 1;
        int np = gpu_ok ? cnt : (n + stride - 1) / stride;
        f->ppos = malloc(sizeof(uint16_t) * 3 * (size_t)(np ? np : 1));
        f->pval = malloc((size_t)(np ? np : 1));
        if (f->ppos && f->pval) {
            if (gpu_ok)
                for (int q = 0; q < np; q++) {
                    f->ppos[3 * q] = qz(pos[3 * q], lo.x, size.x), f->ppos[3 * q + 1] = qz(pos[3 * q + 1], lo.y, size.y);
                    f->ppos[3 * q + 2] = qz(pos[3 * q + 2], lo.z, size.z);
                    f->pval[q] = (uint8_t)lroundf(fminf(1.0f, fmaxf(0.0f, val[q])) * 255.0f);
                }
            else
                for (int q = 0, p = 0; p < n; p += stride, q++) {
                    f->ppos[3 * q] = qz(s->p.px[p], lo.x, size.x), f->ppos[3 * q + 1] = qz(s->p.py[p], lo.y, size.y);
                    f->ppos[3 * q + 2] = qz(s->p.pz[p], lo.z, size.z);
                    f->pval[q] = (uint8_t)lroundf(display_value(s, p, ls->color_by) * 255.0f);
                }
            f->np = np;
        }
        free(pos), free(val);
    }
    // whitewater
    if (s->ww.count) {
        int nw = s->ww.count;
        f->wpos = malloc(sizeof(uint16_t) * 3 * (size_t)nw);
        f->wtype = malloc((size_t)nw);
        if (f->wpos && f->wtype) {
            for (int q = 0; q < nw; q++) {
                f->wpos[3 * q] = qz(s->ww.px[q], lo.x, size.x), f->wpos[3 * q + 1] = qz(s->ww.py[q], lo.y, size.y);
                f->wpos[3 * q + 2] = qz(s->ww.pz[q], lo.z, size.z);
                f->wtype[q] = s->ww.type[q];
            }
            f->nw = nw;
        }
    }
    f->bytes = sizeof *f + (size_t)f->nv * (f->vvel ? 15 : 6) + (size_t)f->nq * 16 + (size_t)f->np * 7 + (size_t)f->nw * 7;
    wet_keep(d, f);
    return true;
}

static LqFrameData* frame_slot(LqDomain* d, int frame, const LiquidSettings* ls) {
    int first = ls->frame_start, count = ls->frame_end - ls->frame_start + 1;
    if (count < 1) count = 1;
    if (count > 100000) count = 100000;
    if (d->first != first || d->frame_count != count) {
        // the range changed: the frames move into the new range
        LqFrameData* nf = calloc((size_t)count, sizeof *nf);
        if (!nf) return NULL;
        for (int i = 0; i < d->frame_count; i++) {
            int fr = d->first + i, k = fr - first;
            if (k >= 0 && k < count) nf[k] = d->frames[i];
            else frame_free(&d->frames[i]);
        }
        free(d->frames);
        d->frames = nf;
        d->first = first;
        d->frame_count = count;
    }
    int k = frame - d->first;
    return k >= 0 && k < d->frame_count ? &d->frames[k] : NULL;
}

static LqCheckpoint* checkpoint_at_or_before(LqDomain* d, int frame) {
    LqCheckpoint* best = NULL;
    for (int i = 0; i < d->cp_count; i++)
        if (d->cps[i].frame <= frame && (!best || d->cps[i].frame > best->frame)) best = &d->cps[i];
    return best;
}

static bool particles_copy(LqParticles* dst, const LqParticles* src) {
    memset(dst, 0, sizeof *dst);
    if (!lq_particles_reserve(dst, src->count ? src->count : 1)) return false;
    size_t n = (size_t)src->count;
    memcpy(dst->px, src->px, n * 4), memcpy(dst->py, src->py, n * 4), memcpy(dst->pz, src->pz, n * 4);
    memcpy(dst->id, src->id, n * 4);
    memcpy(dst->vx, src->vx, n * 4), memcpy(dst->vy, src->vy, n * 4), memcpy(dst->vz, src->vz, n * 4);
    memcpy(dst->c, src->c, n * 36);
    memcpy(dst->visc, src->visc, n * 4), memcpy(dst->age, src->age, n * 4), memcpy(dst->life, src->life, n * 4);
    dst->count = src->count;
    return true;
}

static bool ww_copy(LqWhitewater* dst, const LqWhitewater* src) {
    memset(dst, 0, sizeof *dst);
    if (!lq_ww_reserve(dst, src->count ? src->count : 1)) return false;
    size_t n = (size_t)src->count;
    memcpy(dst->px, src->px, n * 4), memcpy(dst->py, src->py, n * 4), memcpy(dst->pz, src->pz, n * 4);
    memcpy(dst->vx, src->vx, n * 4), memcpy(dst->vy, src->vy, n * 4), memcpy(dst->vz, src->vz, n * 4);
    memcpy(dst->life, src->life, n * 4), memcpy(dst->type, src->type, n);
    dst->count = src->count;
    return true;
}

static size_t budget_bytes(const LiquidSettings* ls) { return (size_t)(ls->cache_mb > 16 ? ls->cache_mb : 16) << 20; }

// An exact state for frame f, every cp_every frames; thinned when over the budget
static void maybe_checkpoint(LqDomain* d, const LiquidSettings* ls, int frame, bool force) {
    LqSim* s = &d->sim;
    int rel = frame - ls->frame_start;
    if (!force && (rel % (d->cp_every > 0 ? d->cp_every : 1)) != 0) return;
    for (int i = 0; i < d->cp_count; i++)
        if (d->cps[i].frame == frame) return;
    if (d->on_gpu && g_gpu && !lq_gpu_read_particles(g_gpu, d->uid, s)) return;
    if (d->cp_count == d->cp_cap) {
        int cap = d->cp_cap ? d->cp_cap * 2 : 16;
        LqCheckpoint* n = realloc(d->cps, sizeof *n * (size_t)cap);
        if (!n) return;
        d->cps = n;
        d->cp_cap = cap;
    }
    LqCheckpoint* c = &d->cps[d->cp_count];
    memset(c, 0, sizeof *c);
    if (!particles_copy(&c->p, &s->p) || !ww_copy(&c->w, &s->ww)) {
        cp_free(c);
        return;
    }
    c->frame = frame;
    c->next_id = s->next_id;
    c->step_index = s->step_index;
    c->bytes = (size_t)s->p.count * 60 + (size_t)s->ww.count * 29 + sizeof *c;
    d->bytes += c->bytes;
    d->cp_count++;
    LqFrameData* f = frame_slot(d, frame, ls);
    if (f) f->checkpoint = true;
    // over the budget: every other checkpoint goes (the start frame's stays)
    while (d->bytes > budget_bytes(ls) && d->cp_count > 2) {
        d->cp_every *= 2;
        int w = 0;
        for (int i = 0; i < d->cp_count; i++) {
            int r = d->cps[i].frame - ls->frame_start;
            if (r % d->cp_every == 0 || d->cps[i].frame == frame) d->cps[w++] = d->cps[i];
            else {
                d->bytes -= d->cps[i].bytes;
                LqFrameData* ff = frame_slot(d, d->cps[i].frame, ls);
                if (ff) ff->checkpoint = false;
                cp_free(&d->cps[i]);
            }
        }
        if (w == d->cp_count) break;
        d->cp_count = w;
    }
}

static bool restore_checkpoint(LqDomain* d, const LqCheckpoint* c) {
    LqSim* s = &d->sim;
    lq_particles_free(&s->p);
    lq_ww_free(&s->ww);
    if (!particles_copy(&s->p, &c->p) || !ww_copy(&s->ww, &c->w)) return false;
    s->next_id = c->next_id;
    s->step_index = c->step_index;
    s->frame = c->frame;
    s->geometry_done = true;
    lq_sort_particles(s);
    d->sim_ok = true;
    d->on_gpu = false;
    int k = c->frame - d->first; // the wetness of that frame goes on
    wet_from_frame(d, k >= 0 && k < d->frame_count && d->frames[k].present ? &d->frames[k] : NULL);
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// The domain's mesh: the surface of the shown frame
// ---------------------------------------------------------------------------------------------------------------------

static void apply_frame_mesh(Scene* s, int object, const LqFrameData* f, const LiquidSettings* ls) {
    Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0) return;
    Mesh* m = &s->meshes[o->mesh];
    if (!f || !f->present || !ls->mesh_on) {
        // no liquid at this frame: the domain's own mesh (Blender shows the box before the cache)
        if (m->deform_on && m->deform_arm == -1 && m->deform_key == 0x4C49515549440000ull) m->deform_on = false;
        if (f && f->present && !ls->mesh_on) {
            // particles only: an empty mesh (the points are drawn by the viewport)
        }
        return;
    }
    if (!m->deformed && !(m->deformed = calloc(1, sizeof *m->deformed))) return;
    Mesh* dm = m->deformed;
    GpuBuffer keep[5] = { dm->vbo, dm->ibo, dm->ebo, dm->tex_vbo, dm->tex_ibo };
    if (dm->used) mesh_free(dm);
    mesh_reset(dm);
    mat4 inv; // the surface in the domain's space as it was simulated: it follows the domain moved since (a bake, a drag)
    if (!mat4_inverse(f->has_dom ? f->dom : object_matrix(o), &inv)) inv = mat4_identity();
    uint32_t nv = (uint32_t)f->nv, nf = (uint32_t)f->nq, nl = 4 * nf;
    dm->co = malloc(sizeof *dm->co * (nv ? nv : 1));
    dm->vsel = calloc(nv ? nv : 1, 1);
    dm->loops = malloc(sizeof *dm->loops * (nl ? nl : 1));
    dm->uv = calloc(nl ? nl : 1, sizeof *dm->uv);
    dm->lflag = calloc(nl ? nl : 1, 1);
    dm->face_start = malloc(sizeof *dm->face_start * (nf ? nf : 1));
    dm->face_size = malloc(sizeof *dm->face_size * (nf ? nf : 1));
    dm->face_mat = calloc(nf ? nf : 1, sizeof *dm->face_mat);
    dm->face_pick = calloc(nf ? nf : 1, sizeof *dm->face_pick);
    dm->fflag = malloc(nf ? nf : 1);
    if (dm->co && dm->vsel && dm->loops && dm->uv && dm->lflag && dm->face_start && dm->face_size && dm->face_mat &&
        dm->face_pick && dm->fflag) {
        for (uint32_t v = 0; v < nv; v++) {
            vec3 w = v3(dq(f->vpos[3 * v], f->lo.x, f->size.x), dq(f->vpos[3 * v + 1], f->lo.y, f->size.y),
                        dq(f->vpos[3 * v + 2], f->lo.z, f->size.z));
            dm->co[v] = mat4_mul_point(inv, w);
        }
        memcpy(dm->loops, f->quads, sizeof(uint32_t) * nl);
        for (uint32_t q = 0; q < nf; q++) dm->face_start[q] = 4 * q, dm->face_size[q] = 4;
        memset(dm->fflag, MESH_FACE_SMOOTH, nf ? nf : 1);
        dm->vert_count = dm->vert_cap = nv;
        dm->loop_count = dm->loop_cap = nl;
        dm->face_count = dm->face_cap = nf;
        if (!nv) dm->vert_cap = 1;
        if (!nl) dm->loop_cap = 1;
        if (!nf) dm->face_cap = 1;
        double tr = tl_time_seconds();
        mesh_rebuild(dm);
        g_prof[4] += tl_time_seconds() - tr;
        if (f->vvel && dm->vert_count == nv) {
            // the names of mesh_attr.h: the shaders read them by the Attribute node (velocity in world m/s)
            float* vel = mesh_attr_ensure(dm, "velocity", MESH_ATTR_POINT, 3, false);
            float* age = mesh_attr_ensure(dm, "age", MESH_ATTR_POINT, 1, false);
            float* foam = mesh_attr_ensure(dm, "foam", MESH_ATTR_POINT, 1, false);
            if (vel) {
                for (uint32_t v = 0; v < 3 * nv; v++) vel[v] = f->vvel[v] * (1.0f / 500.0f);
                mesh_attr_changed(dm, "velocity");
            }
            if (age) {
                for (uint32_t v = 0; v < nv; v++) age[v] = f->vage[v] * 0.01f;
                mesh_attr_changed(dm, "age");
            }
            if (foam) {
                for (uint32_t v = 0; v < nv; v++) foam[v] = f->vfoam[v] * (1.0f / 255.0f);
                mesh_attr_changed(dm, "foam");
            }
        }
    }
    dm->vbo = keep[0], dm->ibo = keep[1], dm->ebo = keep[2], dm->tex_vbo = keep[3], dm->tex_ibo = keep[4];
    dm->gpu_dirty = true;
    dm->uv_revision++;
    m->deform_rev = m->revision ^ 0x80000000u;
    m->deform_key = 0x4C49515549440000ull; // "LIQUID": this mesh is the liquid's
    m->deform_on = true;
    m->deform_pending = false;
    m->deform_arm = -1;
    m->deform_sk = false;
    m->deform_serial++;
}

// The display arrays of the shown frame
static void show_frame(LqDomain* d, Scene* s, int object, const LiquidSettings* ls, int frame) {
    LqFrameData* f = frame_slot(d, frame, ls);
    if (f && f->disk && !f->vpos && f->present) {
        bool liquid_load_disk_frame(LqDomain * d, const LiquidSettings* ls, int frame, LqFrameData* f);
        liquid_load_disk_frame(d, ls, frame, f);
        f->version = ++g_frame_version;
    }
    bool have = f && f->present;
    // the same frame data, settings and place as shown: nothing to do (the evaluation runs every UI frame)
    uint64_t key = fnv(1469598103934665603ull, &frame, sizeof frame);
    uint32_t ver = f ? f->version : 0;
    key = fnv(key, &ver, sizeof ver);
    key = fnv(key, &have, sizeof have);
    uint8_t opts[4] = { ls->mesh_on, ls->display, ls->color_by, (uint8_t)(f && f->outdated) };
    key = fnv(key, opts, sizeof opts);
    mat4 w = object_matrix(&s->objects[object]);
    d->shown_xf = mat4_identity();
    if (f && f->present && f->has_dom) { // the data in the domain's space: carried along by the domain now
        mat4 inv;
        if (mat4_inverse(f->dom, &inv)) d->shown_xf = mat4_mul(w, inv);
    } else key = fnv(key, &w, sizeof w); // older disk frames: in the world where they were made
    const Object* ob = &s->objects[object];
    const Mesh* om = ob->mesh >= 0 ? &s->meshes[ob->mesh] : NULL;
    bool mesh_ok = !have || !ls->mesh_on || (om && om->deform_on && om->deformed && om->deform_key == 0x4C49515549440000ull);
    if (key == d->shown_key && d->shown == frame && mesh_ok) return;
    d->shown_key = key;
    apply_frame_mesh(s, object, have ? f : NULL, ls);
    if (have) wet_apply(s, f);
    d->shown = frame;
    d->serial++;
    d->dcount = d->wcount = 0;
    if (!have) return;
    if (f->np > d->dcap) {
        float* p = realloc(d->dpos, sizeof(float) * 3 * (size_t)f->np);
        float* v = p ? realloc(d->dval, sizeof(float) * (size_t)f->np) : NULL;
        if (p) d->dpos = p;
        if (v) d->dval = v, d->dcap = f->np;
    }
    if (f->np <= d->dcap) {
        for (int q = 0; q < f->np; q++) {
            d->dpos[3 * q] = dq(f->ppos[3 * q], f->lo.x, f->size.x), d->dpos[3 * q + 1] = dq(f->ppos[3 * q + 1], f->lo.y, f->size.y);
            d->dpos[3 * q + 2] = dq(f->ppos[3 * q + 2], f->lo.z, f->size.z);
            d->dval[q] = f->pval[q] / 255.0f;
        }
        d->dcount = f->np;
    }
    if (f->nw > d->wcap) {
        float* p = realloc(d->wpos, sizeof(float) * 3 * (size_t)f->nw);
        uint8_t* t = p ? realloc(d->wtype, (size_t)f->nw) : NULL;
        if (p) d->wpos = p;
        if (t) d->wtype = t, d->wcap = f->nw;
    }
    if (f->nw <= d->wcap) {
        for (int q = 0; q < f->nw; q++) {
            d->wpos[3 * q] = dq(f->wpos[3 * q], f->lo.x, f->size.x), d->wpos[3 * q + 1] = dq(f->wpos[3 * q + 1], f->lo.y, f->size.y);
            d->wpos[3 * q + 2] = dq(f->wpos[3 * q + 2], f->lo.z, f->size.z);
        }
        memcpy(d->wtype, f->wtype, (size_t)f->nw);
        d->wcount = f->nw;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Simulation
// ---------------------------------------------------------------------------------------------------------------------

// The solver's grid for the domain's settings and box (made again when they change)
static bool prepare_sim(LqDomain* d, Scene* s, int object, const LiquidSettings* ls) {
    vec3 lo, hi;
    if (!domain_box(s, object, &lo, &hi)) return false;
    LqGrid g;
    if (!lq_grid_make(&g, lo, hi, ls->resolution)) return false;
    LqSim* sim = &d->sim;
    bool same = sim->g.nodes && sim->g.nx == g.nx && sim->g.ny == g.ny && sim->g.nz == g.nz && sim->g.h == g.h &&
                v3_len(v3_sub(sim->g.origin, g.origin)) < 1e-7f && sim->g.rx == g.rx && sim->g.ry == g.ry && sim->g.rz == g.rz;
    if (!same) {
        if (d->on_gpu && g_gpu) lq_gpu_forget(g_gpu, d->uid);
        lq_sim_free(sim);
        sim->g = g;
        if (!lq_sim_alloc(sim)) {
            lq_sim_free(sim);
            return false;
        }
        d->sim_ok = false;
        d->on_gpu = false;
    }
    sim->set = *ls;
    sim->gravity = s->use_gravity ? s->gravity : v3(0, 0, 0);
    sim->fps = s->fps > 0 ? s->fps : 24.0f;
    return true;
}

static bool use_gpu_for(const LqDomain* d, const LiquidSettings* ls) {
    return g_gpu && ls->use_gpu && lq_gpu_supported(g_gpu, &d->sim);
}

// One frame forward from sim.frame (the sources of the scene's current frame, which is sim.frame + 1)
static void advance(LqDomain* d, Scene* s, int object, const LiquidSettings* ls) {
    sdf_colliders(d, s, object, use_gpu_for(d, ls));
    build_sources(d, s, object);
    LqSim* sim = &d->sim;
    bool gpu = use_gpu_for(d, ls);
    if (gpu && !d->on_gpu) {
        if (lq_gpu_upload(g_gpu, d->uid, sim)) d->on_gpu = true;
        else gpu = false;
    }
    if (!gpu && d->on_gpu) {
        lq_gpu_read_particles(g_gpu, d->uid, sim);
        d->on_gpu = false;
    }
    if (gpu) {
        SdfSet* cset = d->col ? simcol_client_set(d->col) : NULL; // S2 (after the upload above: the GPU state exists)
        lq_gpu_set_sdf(g_gpu, d->uid, cset ? simcol_device() : NULL, cset, cset ? simcol_client_stamp(d->col) : NULL);
        if (!lq_gpu_step_frame(g_gpu, d->uid, sim)) {
            // the GPU failed: the CPU goes on from the last state it read
            lq_gpu_read_particles(g_gpu, d->uid, sim);
            d->on_gpu = false;
            lq_sim_step_frame(sim);
        }
    } else lq_sim_step_frame(sim);
    // whitewater from the particles of this frame (the GPU's read back: positions and velocities, and the ages when the
    // surface's attributes will want them: one read for both)
    d->pva_frame = INT_MIN;
    double tww = tl_time_seconds();
    d->ww_gpu_frame = false;
    float ww_dt = sim->set.time_scale / (sim->fps > 0.0f ? sim->fps : 24.0f);
    if ((sim->set.ww_spray || sim->set.ww_foam || sim->set.ww_bubbles || sim->ww.count) && d->on_gpu && sim->set.ww_gpu && g_gpu &&
        lq_gpu_ww_frame(g_gpu, d->uid, sim, ww_dt, sim->frame)) {
        d->ww_gpu_frame = true; // S16: made where the particles are (nothing of the liquid read back)
        lq_gpu_ww_last(g_gpu, &d->ms_ww, &d->ms_ww_read, NULL);
    } else if (sim->set.ww_spray || sim->set.ww_foam || sim->set.ww_bubbles || sim->ww.count) {
        const LqParticles* src = &sim->p;
        if (d->on_gpu) {
            bool ages = ls->mesh_on && lq_gpu_read_pva(g_gpu, d->uid, &sim->tmp);
            if (ages) d->pva_frame = sim->frame;
            src = g_gpu && (ages || lq_gpu_read_pv(g_gpu, d->uid, &sim->tmp)) ? &sim->tmp : NULL;
        }
        if (src) {
            LqWwInput in = { src->px, src->py, src->pz, src->vx, src->vy, src->vz, src->count };
            float fps = sim->fps > 0.0f ? sim->fps : 24.0f;
            lq_whitewater_frame(sim, &in, sim->set.time_scale / fps, sim->frame);
        }
        d->ms_ww = (tl_time_seconds() - tww) * 1000.0, d->ms_ww_read = 0.0;
    }
    // the sticky effectors wet where the liquid touches them (the GPU's particles read back, unless the whitewater just did)
    bool any_sticky = false;
    for (int mi = 0; mi < s->mods.count && !any_sticky; mi++) any_sticky = sticky_effector(&s->mods.items[mi]);
    if (any_sticky) {
        const LqParticles* wp = &sim->p;
        if (d->on_gpu) wp = d->pva_frame == sim->frame || (g_gpu && lq_gpu_read_pv(g_gpu, d->uid, &sim->tmp)) ? &sim->tmp : NULL;
        float fps = sim->fps > 0.0f ? sim->fps : 24.0f;
        if (wp) wet_step(d, s, wp, sim->g.h, sim->set.time_scale / fps);
    }
    // two-way coupling: the liquid's push on the floating bodies, applied by the rigid body solver in its next step.
    // Explicit (a frame late) and without suction, the raw pressure force makes a light body bob and an impact throw it:
    // a damping on its speed relative to the liquid cancels the frame of delay (2 rho g A dt, A its waterline area, scaled by
    // how wet it is), and
    // the liquid's acceleration is limited to stopping that relative speed within the frame plus twice the buoyancy.
    float dtf = sim->set.time_scale / (sim->fps > 0.0f ? sim->fps : 24.0f);
    float gl = v3_len(sim->gravity);
    for (int b = 0; sim->bodies && b < sim->body_cap && b < s->object_count; b++) {
        const LqBody* body = &sim->bodies[b];
        if (body->volume <= 0.0f) continue;
        float mass = s->objects[b].rigid.mass > 1e-6f ? s->objects[b].rigid.mass : 1.0f;
        vec3 vb = v3(0, 0, 0), wb;
        rigid_body_velocity(s, b, &vb, &wb);
        vec3 vrel = v3_sub(vb, body->fluid_vel);
        float damping = 2.0f * 1000.0f * gl * body->area * dtf * fminf(1.0f, 2.0f * body->wet); // only where it is wet
        vec3 f = v3_sub(body->force, v3_scale(vrel, damping));
        float amax = 2.0f * gl * fmaxf(1.0f, 1000.0f * body->volume / mass) + v3_len(vrel) / dtf;
        float fl = v3_len(f);
        if (fl > mass * amax) f = v3_scale(f, mass * amax / fl);
        if (v3_dot(f, f) <= 0.0f) continue;
        if (getenv("LQ_BODYDBG"))
            printf("    quadro %d: corpo %d: pressão (%.1f %.1f %.1f) N, aplicada (%.1f %.1f %.1f) N em (%.3f %.3f %.3f), área %.3f m², volume %.4f m³\n",
                   s->frame_current, b, body->force.x, body->force.y, body->force.z, f.x, f.y, f.z, body->point.x, body->point.y,
                   body->point.z, body->area, body->volume);
        rigid_body_add_force(s, b, f, body->point);
    }
}

static void store_frame(LqDomain* d, const LiquidSettings* ls, int frame, bool baking) {
    LqFrameData* f = frame_slot(d, frame, ls);
    if (!f) return;
    bool cp = f->checkpoint;
    d->bytes -= f->bytes;
    frame_free(f);
    if (!baking && d->bytes > budget_bytes(ls) + (budget_bytes(ls) >> 2)) return; // the cache is full: shown, not kept
    frame_make(d, ls, f);
    f->checkpoint = cp;
    f->baked = baking;
    d->bytes += f->bytes;
}

// The imported particles join the start frame's liquid (ids after the flows' particles)
static void seed_imported(LqDomain* d) {
    LqSim* s = &d->sim;
    const LqParticles* im = &d->imp;
    if (!im->count || !lq_particles_reserve(&s->p, s->p.count + im->count)) return;
    const LqGrid* g = &s->g;
    vec3 lo = v3_add(g->origin, v3(g->h, g->h, g->h)), hi = v3_add(g->origin, v3((float)(g->rx + 1) * g->h, (float)(g->ry + 1) * g->h, (float)(g->rz + 1) * g->h));
    float visc = s->set.use_viscosity ? s->set.viscosity : 0.0f;
    for (int p = 0; p < im->count; p++) {
        if (im->px[p] <= lo.x || im->py[p] <= lo.y || im->pz[p] <= lo.z || im->px[p] >= hi.x || im->py[p] >= hi.y || im->pz[p] >= hi.z) continue;
        int q = s->p.count++;
        s->p.px[q] = im->px[p], s->p.py[q] = im->py[p], s->p.pz[q] = im->pz[p];
        s->p.vx[q] = im->vx[p], s->p.vy[q] = im->vy[p], s->p.vz[q] = im->vz[p];
        memset(s->p.c + 9 * (size_t)q, 0, sizeof(float) * 9);
        s->p.visc[q] = visc, s->p.age[q] = 0.0f, s->p.life[q] = -1.0f;
        s->p.id[q] = s->next_id++;
    }
    lq_sort_particles(s);
}

int liquid_import_points_ply(Scene* s, int domain_object, const char* path, char* err, int cap) {
    int m = domain_modifier(s, domain_object);
    if (m < 0) {
        if (err && cap) snprintf(err, (size_t)cap, "%s", N_("o objeto não é um domínio de líquido"));
        return -1;
    }
    LqDomain* d = domain_get(s, s->mods.items[m].liquid.uid);
    if (!d) return -1;
    LqParticles p;
    bool vel;
    if (!lq_ply_read_points(path, &p, &vel, err, cap)) return -1;
    lq_particles_free(&d->imp);
    d->imp = p;
    liquid_reset(s, domain_object); // simulated again with them
    return p.count;
}

// the scene-level times (printed by liquid_profile_print; g_prof is defined at the top)
void liquid_profile_print(void) {
    printf("  liquid: avançar %.2f s, pontos de retomada %.2f s, quadros %.2f s (atributos da superfície %.2f s), mostrar %.2f s "
           "(mesh_rebuild %.2f s)\n",
           g_prof[0], g_prof[1], g_prof[2], g_prof[5], g_prof[3], g_prof[4]);
    memset(g_prof, 0, sizeof g_prof);
}

// A bake to disk writes each frame as soon as it is stored (session S3): on the writer threads, while the next frames
// simulate, and without keeping the whole bake in memory until the end.
typedef struct LqWriteJob {
    LqFrameData f; // moved out of the cache
    char path[TL_LIQ_PATH_LEN + 32];
} LqWriteJob;
static bool frame_write(const char* path, const LqFrameData* f);
static void frame_path(const char* dir, int frame, char* out, int cap);
static bool lq_write_job(void* arg, char* err, int cap) {
    LqWriteJob* j = arg;
    bool ok = frame_write(j->path, &j->f);
    if (!ok) snprintf(err, (size_t)cap, "%s", "Erro ao gravar o bake");
    frame_free(&j->f);
    free(j);
    return ok;
}
typedef struct LqBakeSink {
    BakeWriter* w;
    const char* dir;
    const LiquidSettings* ls;
} LqBakeSink;
static LqBakeSink* g_bake_sink;
static void bake_sink_frame(LqDomain* d, int fr) {
    LqFrameData* f = frame_slot(d, fr, g_bake_sink->ls);
    if (!f || !f->present || f->disk) return;
    LqWriteJob* j = calloc(1, sizeof *j);
    if (!j) return; // written by the loop at the end
    frame_path(g_bake_sink->dir, fr, j->path, sizeof j->path);
    bool cp = f->checkpoint;
    d->bytes -= f->bytes;
    j->f = *f;
    memset(f, 0, sizeof *f);
    f->present = f->baked = f->disk = true;
    f->checkpoint = cp;
    bake_writer_submit(g_bake_sink->w, lq_write_job, j);
}

// Exports reach a frame without touching the cache (a baked one stays as it is): no frames stored.
static bool g_no_store;

// Makes the state reach `frame` (as playing), storing every frame on the way. Returns the frames simulated.
static int simulate_to(LqDomain* d, Scene* s, int object, const LiquidSettings* ls, int frame, bool baking, int task_id, int task_total) {
    if (!prepare_sim(d, s, object, ls)) return 0;
    int start = ls->frame_start;
    if (frame < start) return 0;
    if (frame > ls->frame_end) frame = ls->frame_end;
    // where to start from: the live state, a checkpoint, or the seed
    int at;
    if (d->sim_ok && d->sim.frame <= frame && d->sim.frame >= start) at = d->sim.frame;
    else {
        LqCheckpoint* c = checkpoint_at_or_before(d, frame);
        if (c && restore_checkpoint(d, c)) at = c->frame;
        else at = start - 1;
    }
    int done = 0;
    int keep = s->frame_current;
    static bool busy;
    bool outer = !busy;
    busy = true;
    for (int fr = at + (at < start ? 1 : 0); fr <= frame; fr++) {
        if (task_id && task_cancel_requested(task_id)) break;
        if (fr != s->frame_current) {
            // the scene at the frame: animated and deformed sources (the other simulations advance with it)
            s->frame_current = fr;
            anim_evaluate_scene(s, (float)fr);
            scene_update_world(s);
            scene_evaluate(s, -1);
        }
        d->sim_mat = object_matrix(&s->objects[object]);
        if (fr == start && (at < start || d->sim.frame != start)) {
            sdf_colliders(d, s, object, g_gpu && ls->use_gpu); // S2: the seeding below does not need the GPU effectors
            build_sources(d, s, object);
            lq_sim_seed(&d->sim);
            seed_imported(d);
            wet_reset(d);
            d->sim.frame = start;
            d->sim_ok = true;
            d->on_gpu = false;
        } else if (fr > at) {
            double ta = tl_time_seconds();
            advance(d, s, object, ls);
            g_prof[0] += tl_time_seconds() - ta;
            done++;
        } else continue;
        double tb = tl_time_seconds();
        maybe_checkpoint(d, ls, fr, fr == start);
        double tc = tl_time_seconds();
        if (!g_no_store) store_frame(d, ls, fr, baking);
        if (g_bake_sink && baking) bake_sink_frame(d, fr);
        g_prof[1] += tc - tb, g_prof[2] += tl_time_seconds() - tc;
        if (task_id && task_total > 0) {
            task_set_progress(task_id, (float)(fr - start + 1) / (float)task_total);
            task_step((float)(fr - start + 1) / (float)task_total); // the pump redraws (a blocking bake)
        }
    }
    if (outer) busy = false;
    if (s->frame_current != keep && outer) {
        s->frame_current = keep;
        anim_evaluate_scene(s, (float)keep);
        scene_update_world(s);
    }
    return done;
}

// ---------------------------------------------------------------------------------------------------------------------
// Disk bake (one file per frame: the surface, the points and the whitewater)
// ---------------------------------------------------------------------------------------------------------------------

void liquid_bake_dir(const Scene* s, int domain_object, char* out, int cap) {
    int m = domain_modifier(s, domain_object);
    const LiquidSettings* ls = m >= 0 ? &s->mods.items[m].liquid : NULL;
    if (ls && ls->cache_dir[0]) {
        snprintf(out, (size_t)cap, "%s", ls->cache_dir);
        return;
    }
    const char* name = domain_object >= 0 && domain_object < s->object_count ? s->objects[domain_object].name : "domain";
    if (g_file_path[0]) {
        char base[TL_LIQ_PATH_LEN];
        snprintf(base, sizeof base, "%s", g_file_path);
        char* dot = strrchr(base, '.');
        if (dot && !strchr(dot, '/') && !strchr(dot, '\\')) *dot = 0;
        snprintf(out, (size_t)cap, "%s_liquid/%s", base, name);
    } else {
        char tmp[TL_LIQ_PATH_LEN] = ".";
        tl_config_dir(tmp, sizeof tmp);
        snprintf(out, (size_t)cap, "%s/liquid_cache/%s", tmp, name);
    }
}

static bool write_all(FILE* f, const void* p, size_t n) { return n == 0 || fwrite(p, 1, n, f) == n; }
static bool read_all(FILE* f, void* p, size_t n) { return n == 0 || fread(p, 1, n, f) == n; }

// Every folder of the path (io_make_dir makes one)
static bool make_dirs(const char* path) {
    char p[TL_LIQ_PATH_LEN];
    snprintf(p, sizeof p, "%s", path);
    for (char* c = p + 1; *c; c++)
        if (*c == '/' || *c == '\\') {
            char k = *c;
            *c = 0;
            if (!(c > p && c[-1] == ':')) io_make_dir(p);
            *c = k;
        }
    return io_make_dir(p);
}

static void frame_path(const char* dir, int frame, char* out, int cap) { snprintf(out, (size_t)cap, "%s/liquid_%04d.tlliq", dir, frame); }

static bool frame_write(const char* path, const LqFrameData* f) {
    char tmp[TL_LIQ_PATH_LEN + 8];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* fp = tl_fopen(tmp, "wb");
    if (!fp) return false;
    uint32_t hdr[8] = { 0x51494C54u /* "TLIQ" */, 2, (uint32_t)f->nv, (uint32_t)f->nq, (uint32_t)f->np, (uint32_t)f->nw,
                        (uint32_t)f->particles, (f->vvel ? 1u : 0u) | (f->has_dom ? 2u : 0u) | (f->nwet ? 4u : 0u) };
    // v2: [7] bit 0 = the surface's attributes, bit 1 = the domain's matrix at the end (older readers stop before it)
    bool ok = write_all(fp, hdr, sizeof hdr) && write_all(fp, &f->lo, sizeof f->lo) && write_all(fp, &f->size, sizeof f->size) &&
              write_all(fp, f->vpos, sizeof(uint16_t) * 3 * (size_t)f->nv) && write_all(fp, f->quads, sizeof(uint32_t) * 4 * (size_t)f->nq) &&
              write_all(fp, f->ppos, sizeof(uint16_t) * 3 * (size_t)f->np) && write_all(fp, f->pval, (size_t)f->np) &&
              write_all(fp, f->wpos, sizeof(uint16_t) * 3 * (size_t)f->nw) && write_all(fp, f->wtype, (size_t)f->nw);
    if (ok && f->vvel)
        ok = write_all(fp, f->vvel, sizeof(int16_t) * 3 * (size_t)f->nv) && write_all(fp, f->vage, sizeof(uint16_t) * (size_t)f->nv) &&
             write_all(fp, f->vfoam, (size_t)f->nv);
    if (ok && f->has_dom) ok = write_all(fp, f->dom.m, sizeof f->dom.m);
    if (ok && f->nwet) { // bit 2: the sticky effectors' wetness (count, then object, vertices, bytes each)
        int32_t nw = f->nwet;
        ok = write_all(fp, &nw, sizeof nw);
        for (int i = 0; ok && i < f->nwet; i++) {
            int32_t on[2] = { f->wet[i].object, f->wet[i].n };
            ok = write_all(fp, on, sizeof on) && write_all(fp, f->wet[i].w, (size_t)f->wet[i].n);
        }
    }
    ok &= fclose(fp) == 0;
    if (ok) ok = tl_replace_file(tmp, path);
    if (!ok) tl_remove_file(tmp);
    return ok;
}

static bool frame_read(const char* path, LqFrameData* f) {
    FILE* fp = tl_fopen(path, "rb");
    if (!fp) return false;
    uint32_t hdr[8];
    bool ok = read_all(fp, hdr, sizeof hdr) && hdr[0] == 0x51494C54u && (hdr[1] == 1 || hdr[1] == 2);
    if (ok) {
        bool cp = f->checkpoint, baked = f->baked, disk = f->disk;
        frame_free(f);
        f->checkpoint = cp, f->baked = baked, f->disk = disk;
        f->present = true;
        f->nv = (int)hdr[2], f->nq = (int)hdr[3], f->np = (int)hdr[4], f->nw = (int)hdr[5], f->particles = (int)hdr[6];
        ok = read_all(fp, &f->lo, sizeof f->lo) && read_all(fp, &f->size, sizeof f->size);
        f->vpos = malloc(sizeof(uint16_t) * 3 * (size_t)(f->nv + 1));
        f->quads = malloc(sizeof(uint32_t) * 4 * (size_t)(f->nq + 1));
        f->ppos = malloc(sizeof(uint16_t) * 3 * (size_t)(f->np + 1));
        f->pval = malloc((size_t)f->np + 1);
        f->wpos = malloc(sizeof(uint16_t) * 3 * (size_t)(f->nw + 1));
        f->wtype = malloc((size_t)f->nw + 1);
        ok = ok && f->vpos && f->quads && f->ppos && f->pval && f->wpos && f->wtype &&
             read_all(fp, f->vpos, sizeof(uint16_t) * 3 * (size_t)f->nv) && read_all(fp, f->quads, sizeof(uint32_t) * 4 * (size_t)f->nq) &&
             read_all(fp, f->ppos, sizeof(uint16_t) * 3 * (size_t)f->np) && read_all(fp, f->pval, (size_t)f->np) &&
             read_all(fp, f->wpos, sizeof(uint16_t) * 3 * (size_t)f->nw) && read_all(fp, f->wtype, (size_t)f->nw);
        if (ok && hdr[1] >= 2 && (hdr[7] & 1u)) {
            f->vvel = malloc(sizeof(int16_t) * 3 * (size_t)(f->nv + 1));
            f->vage = malloc(sizeof(uint16_t) * (size_t)(f->nv + 1));
            f->vfoam = malloc((size_t)f->nv + 1);
            ok = f->vvel && f->vage && f->vfoam && read_all(fp, f->vvel, sizeof(int16_t) * 3 * (size_t)f->nv) &&
                 read_all(fp, f->vage, sizeof(uint16_t) * (size_t)f->nv) && read_all(fp, f->vfoam, (size_t)f->nv);
        }
        if (ok && hdr[1] >= 2 && (hdr[7] & 2u)) f->has_dom = read_all(fp, f->dom.m, sizeof f->dom.m);
        if (ok && hdr[1] >= 2 && (hdr[7] & 4u)) {
            int32_t nw = 0;
            ok = read_all(fp, &nw, sizeof nw) && nw >= 0 && nw < 4096;
            f->wet = ok && nw ? calloc((size_t)nw, sizeof *f->wet) : NULL;
            for (int i = 0; ok && f->wet && i < nw; i++) {
                int32_t on[2];
                ok = read_all(fp, on, sizeof on) && on[1] >= 0 && on[1] < (1 << 28);
                if (!ok) break;
                f->wet[i].object = on[0], f->wet[i].n = on[1];
                f->wet[i].w = malloc((size_t)(on[1] ? on[1] : 1));
                ok = f->wet[i].w && read_all(fp, f->wet[i].w, (size_t)on[1]);
                f->nwet = i + 1;
            }
        }
        f->bytes = sizeof *f + (size_t)f->nv * (f->vvel ? 15 : 6) + (size_t)f->nq * 16 + (size_t)f->np * 7 + (size_t)f->nw * 7;
    }
    fclose(fp);
    return ok;
}

// A disk frame is read when shown (and dropped when another one is shown: only the index stays in memory)
bool liquid_load_disk_frame(LqDomain* d, const LiquidSettings* ls, int frame, LqFrameData* f) {
    (void)ls;
    char dir[TL_LIQ_PATH_LEN], path[TL_LIQ_PATH_LEN + 32];
    int object = -1;
    for (int i = 0; i < d->scene->mods.count; i++)
        if (d->scene->mods.items[i].type == MOD_LIQUID && d->scene->mods.items[i].liquid.uid == d->uid) object = d->scene->mods.items[i].object;
    liquid_bake_dir(d->scene, object, dir, sizeof dir);
    frame_path(dir, frame, path, sizeof path);
    // the frame shown before goes back to its index entry
    for (int i = 0; i < d->frame_count; i++) {
        LqFrameData* o = &d->frames[i];
        if (o != f && o->disk && o->vpos) {
            bool cp = o->checkpoint;
            frame_free(o);
            o->present = o->baked = o->disk = true;
            o->checkpoint = cp;
        }
    }
    return frame_read(path, f);
}

// ---------------------------------------------------------------------------------------------------------------------
// The SimType callbacks
// ---------------------------------------------------------------------------------------------------------------------

static void evaluate_domain(Scene* s, int mi) {
    const Modifier* md = &s->mods.items[mi];
    int object = md->object;
    const LiquidSettings* ls = &md->liquid;
    LqDomain* d = domain_get(s, ls->uid);
    if (!d) return;
    d->seen = true;
    if (sim_interactive() && d->shown != INT_MIN) { // being moved: the frame it has, carried along (simulated again after)
        if (md->flags & MODF_VIEWPORT) show_frame(d, s, object, ls, s->frame_current);
        return;
    }
    uint64_t key = domain_key(s, object, ls);
    if (key != d->key) {
        // a setting or a source changed: the cache is outdated (kept to show), the state goes
        if (!d->baked) {
            for (int i = 0; i < d->frame_count; i++)
                if (d->frames[i].present) d->frames[i].outdated = true;
            for (int i = 0; i < d->cp_count; i++) cp_free(&d->cps[i]);
            d->cp_count = 0;
            d->cp_every = LQ_CP_EVERY;
            d->bytes = 0;
            for (int i = 0; i < d->frame_count; i++) d->bytes += d->frames[i].bytes;
            d->sim_ok = false;
            if (d->on_gpu && g_gpu) lq_gpu_forget(g_gpu, d->uid);
            d->on_gpu = false;
        }
        d->key = key;
    }
    int frame = s->frame_current;
    LqFrameData* f = frame_slot(d, frame, ls);
    if (!(md->flags & MODF_VIEWPORT)) {
        apply_frame_mesh(s, object, NULL, ls);
        return;
    }
    bool fresh = f && f->present && !f->outdated;
    if (!fresh && !d->baked && f) {
        // one frame forward from the live state, or the start frame: simulated now (playing)
        bool next = d->sim_ok && d->sim.frame == frame - 1;
        if (next || frame == ls->frame_start) {
            static bool busy;
            if (!busy) {
                busy = true;
                simulate_to(d, s, object, ls, frame, false, 0, 0);
                busy = false;
            }
            f = frame_slot(d, frame, ls);
        }
    }
    if (sim_ticking()) return; // a frame before the shown one (sim_background_tick): nothing to show
    double ts = tl_time_seconds();
    show_frame(d, s, object, ls, frame);
    g_prof[3] += tl_time_seconds() - ts;
}

static void sim_evaluate(Scene* s) {
    for (int i = 0; i < g_domain_count; i++) g_domains[i]->seen = g_domains[i]->scene != s;
    // duplicated modifiers keep their uid: the later ones get a new one
    for (int i = 0; i < s->mods.count; i++) {
        Modifier* md = &s->mods.items[i];
        if (md->type != MOD_LIQUID) continue;
        for (int k = 0; k < i; k++)
            if (s->mods.items[k].type == MOD_LIQUID && s->mods.items[k].liquid.uid == md->liquid.uid) {
                md->liquid.uid = liquid_new_uid();
                break;
            }
    }
    for (int i = 0; i < s->mods.count; i++) {
        const Modifier* md = &s->mods.items[i];
        if (md->type == MOD_LIQUID && md->liquid.role == LIQ_DOMAIN && md->object >= 0 && md->object < s->object_count)
            evaluate_domain(s, i);
    }
    // S15: the oceans after the domains (a tank's box and the effectors' paths are the frame's)
    for (int i = 0; i < s->mods.count; i++) {
        const Modifier* md = &s->mods.items[i];
        if (md->type == MOD_LIQUID && md->liquid.role == LIQ_OCEAN && md->object >= 0 && md->object < s->object_count) ocean_evaluate(s, i);
    }
    // domains that left the scene
    for (int i = g_domain_count - 1; i >= 0; i--)
        if (!g_domains[i]->seen && g_domains[i]->scene == s) domain_remove_at(i);
}

static int sim_count(const Scene* s) { return liquid_domain_count(s); }

static void sim_instance(const Scene* s, int i, char* name, int cap, int* object) {
    int o = liquid_domain_object(s, i);
    if (object) *object = o;
    snprintf(name, (size_t)cap, "%s", o >= 0 ? s->objects[o].name : "?");
}

bool liquid_is_domain(const Scene* s, int object) {
    int m = liquid_modifier_of(s, object);
    return m >= 0 && s->mods.items[m].liquid.role == LIQ_DOMAIN;
}

const LqSim* lq_domain_state_at(Scene* s, int domain_object, int frame) {
    int m = domain_modifier(s, domain_object);
    if (m < 0) return NULL;
    LiquidSettings ls = s->mods.items[m].liquid;
    LqDomain* d = domain_get(s, ls.uid);
    if (!d) return NULL;
    if (d->key != domain_key(s, domain_object, &ls)) evaluate_domain(s, m);
    if (frame < ls.frame_start || frame > ls.frame_end) return NULL;
    if (!d->sim_ok || d->sim.frame != frame) {
        if (d->sim_ok && d->sim.frame > frame) d->sim_ok = false; // back: from a checkpoint
        bool keep = g_no_store;
        g_no_store = d->baked; // a bake's frames stay
        simulate_to(d, s, domain_object, &ls, frame, false, 0, 0);
        g_no_store = keep;
    }
    if (!d->sim_ok || d->sim.frame != frame) return NULL;
    if (d->on_gpu && g_gpu) lq_gpu_read_particles(g_gpu, d->uid, &d->sim);
    return &d->sim;
}

int liquid_simulate_to(Scene* s, int domain_object, int frame) {
    int m = domain_modifier(s, domain_object);
    if (m < 0) return 0;
    LiquidSettings ls = s->mods.items[m].liquid;
    LqDomain* d = domain_get(s, ls.uid);
    if (!d || d->baked) return 0;
    if (d->key != domain_key(s, domain_object, &ls)) {
        // evaluate first (the key and the outdated frames)
        evaluate_domain(s, m);
    }
    return simulate_to(d, s, domain_object, &ls, frame, false, 0, 0);
}

static int liquid_reg_catch_up(Scene* s, int frame) {
    int n = 0;
    for (int i = 0; i < liquid_domain_count(s); i++) {
        int o = liquid_domain_object(s, i);
        int m = domain_modifier(s, o);
        if (m < 0) continue;
        const LiquidSettings* ls = &s->mods.items[m].liquid;
        if (frame < ls->frame_start || !(s->mods.items[m].flags & MODF_VIEWPORT)) continue;
        LqDomain* d = domain_get(s, ls->uid);
        if (!d || d->baked) continue;
        LqFrameData* f = frame_slot(d, frame, ls);
        if (f && f->present && !f->outdated) continue;
        n += liquid_simulate_to(s, o, frame);
    }
    return n;
}

void liquid_reset(Scene* s, int domain_object) {
    for (int i = 0; i < g_domain_count; i++) {
        LqDomain* d = g_domains[i];
        if (d->scene != s) continue;
        int m = -1;
        for (int k = 0; k < s->mods.count; k++)
            if (s->mods.items[k].type == MOD_LIQUID && s->mods.items[k].liquid.uid == d->uid) m = k;
        if (domain_object >= 0 && (m < 0 || s->mods.items[m].object != domain_object)) continue;
        domain_drop_cache(d, true);
        d->sim_ok = false;
        if (d->on_gpu && g_gpu) lq_gpu_forget(g_gpu, d->uid);
        d->on_gpu = false;
        d->cp_every = LQ_CP_EVERY;
        d->shown = INT_MIN;
    }
}

static void sim_reset(Scene* s, int i) { liquid_reset(s, i < 0 ? -1 : liquid_domain_object(s, i)); }

bool liquid_bake(Scene* s, int domain_object, int task_id, char* err, int cap) {
    if (err && cap) err[0] = 0;
    int m = domain_modifier(s, domain_object);
    if (m < 0) {
        if (err) snprintf(err, (size_t)cap, "%s", "Não é um domínio de líquido");
        return false;
    }
    LiquidSettings ls = s->mods.items[m].liquid;
    LqDomain* d = domain_get(s, ls.uid);
    if (!d) return false;
    liquid_free_bake(s, domain_object);
    domain_drop_cache(d, false);
    d->sim_ok = false;
    d->on_gpu = false;
    d->cp_every = LQ_CP_EVERY;
    d->key = domain_key(s, domain_object, &ls);
    int total = ls.frame_end - ls.frame_start + 1;
    char dir[TL_LIQ_PATH_LEN] = "";
    if (ls.bake_to_disk) {
        liquid_bake_dir(s, domain_object, dir, sizeof dir);
        if (!make_dirs(dir)) {
            if (err) snprintf(err, (size_t)cap, "%s", "Não foi possível criar a pasta do bake");
            return false;
        }
    }
    int keep = s->frame_current;
    LqBakeSink sink = { NULL, dir, &ls };
    if (ls.bake_to_disk && sim_fast()) {
        sink.w = bake_writer_start(1, 8); // raw frames: one thread keeps up (more would take the CPU from the simulation)
        if (sink.w) g_bake_sink = &sink;
    }
    simulate_to(d, s, domain_object, &ls, ls.frame_end, true, task_id, total);
    g_bake_sink = NULL;
    char werr[256] = "";
    bool wrote = bake_writer_finish(sink.w, werr, sizeof werr);
    if (!wrote && err) snprintf(err, (size_t)cap, "%s", werr);
    bool cancelled = task_id && task_cancel_requested(task_id);
    bool ok = !cancelled && wrote;
    for (int fr = ls.frame_start; fr <= ls.frame_end && ok; fr++) {
        LqFrameData* f = frame_slot(d, fr, &ls);
        if (!f || !f->present) ok = false;
        else if (ls.bake_to_disk && !f->disk) { // the fast path wrote it already
            char path[TL_LIQ_PATH_LEN + 32];
            frame_path(dir, fr, path, sizeof path);
            if (!frame_write(path, f)) {
                ok = false;
                if (err) snprintf(err, (size_t)cap, "%s", "Erro ao gravar o bake");
                break;
            }
            bool cp = f->checkpoint;
            d->bytes -= f->bytes;
            frame_free(f);
            f->present = f->baked = f->disk = true;
            f->checkpoint = cp;
        }
    }
    if (!ok) {
        if (err && !err[0]) snprintf(err, (size_t)cap, "%s", cancelled ? "Cancelado" : "O bake não chegou ao fim");
        domain_drop_cache(d, false);
        return false;
    }
    // the exact states aren't needed by a frozen domain
    for (int i = 0; i < d->cp_count; i++) d->bytes -= d->cps[i].bytes, cp_free(&d->cps[i]);
    d->cp_count = 0;
    d->baked = true;
    s->frame_current = keep;
    d->shown = INT_MIN;
    return true;
}

void liquid_free_bake(Scene* s, int domain_object) {
    int m = domain_modifier(s, domain_object);
    if (m < 0) return;
    LqDomain* d = domain_find(s, s->mods.items[m].liquid.uid);
    if (!d || !d->baked) return;
    d->baked = false;
    domain_drop_cache(d, false);
    d->sim_ok = false;
    d->shown = INT_MIN;
}

static bool sim_bake(Scene* s, int i, int task_id, char* err, int cap) { return liquid_bake(s, liquid_domain_object(s, i), task_id, err, cap); }
static void sim_free_bake(Scene* s, int i) { liquid_free_bake(s, liquid_domain_object(s, i)); }

static int sim_frame_states(const Scene* s, int i, int start, int count, uint8_t* out) {
    int o = liquid_domain_object(s, i);
    int m = o >= 0 ? domain_modifier(s, o) : -1;
    memset(out, 0, (size_t)count);
    if (m < 0) return count;
    LqDomain* d = domain_find(s, s->mods.items[m].liquid.uid);
    if (!d) return count;
    for (int k = 0; k < count; k++) {
        int idx = start + k - d->first;
        if (idx < 0 || idx >= d->frame_count) continue;
        const LqFrameData* f = &d->frames[idx];
        if (!f->present) continue;
        out[k] = f->baked ? SIM_FRAME_BAKED : f->outdated ? SIM_FRAME_OUTDATED : SIM_FRAME_CACHED;
    }
    return count;
}

int liquid_level_columns(const Scene* s, int domain_object, const float lo[2], float cell, int nx, int ny, float* level) {
    int m = domain_modifier(s, domain_object);
    LqDomain* d = m >= 0 ? domain_find(s, s->mods.items[m].liquid.uid) : NULL;
    if (!d || !level || nx <= 0 || ny <= 0 || !(cell > 0.0f)) return 0;
    int found = 0;
    // The particles of the newest frame the cache has at or before the scene's (not what is shown: while a liquid
    // simulates a frame it evaluates the scene again, and the other simulations read it then with nothing shown yet)
    const LqFrameData* f = NULL;
    for (int back = 0; back <= 3 && !f; back++) {
        int k = s->frame_current - back - d->first;
        if (k < 0 || k >= d->frame_count || !d->frames[k].present) continue;
        if ((d->frames[k].np > 0 && d->frames[k].ppos) || (d->frames[k].nv > 0 && d->frames[k].vpos)) f = &d->frames[k];
    }
    mat4 w = object_matrix(&s->objects[domain_object]);
    if (f) {
        mat4 xf = mat4_identity(), inv;
        if (f->has_dom && mat4_inverse(f->dom, &inv)) xf = mat4_mul(w, inv); // (the data follows a domain moved since)
        for (int pass = 0; pass < 2; pass++) { // its display points, and its surface's vertices
            int count = pass == 0 ? (f->ppos ? f->np : 0) : (f->vpos ? f->nv : 0);
            const uint16_t* src = pass == 0 ? f->ppos : f->vpos;
            for (int q = 0; q < count; q++) {
                vec3 p = mat4_mul_point(xf, v3(dq(src[3 * q], f->lo.x, f->size.x), dq(src[3 * q + 1], f->lo.y, f->size.y),
                                               dq(src[3 * q + 2], f->lo.z, f->size.z)));
                int cx = (int)floorf((p.x - lo[0]) / cell), cy = (int)floorf((p.y - lo[1]) / cell);
                if (cx < 0 || cy < 0 || cx >= nx || cy >= ny) continue;
                float* l = &level[cy * nx + cx];
                if (*l < -1e29f) found++;
                if (p.z > *l) *l = p.z;
            }
        }
        return found;
    }
    // no cached frame near (a bake being read some other way): what the domain shows, its points and its surface mesh
    for (int pass = 0; pass < 2; pass++) {
        int count = 0;
        const Mesh* me = NULL;
        mat4 xw = d->shown_xf;
        if (pass == 0) count = d->dpos ? d->dcount : 0;
        else {
            const Object* o = &s->objects[domain_object];
            me = object_eval_mesh(s, o);
            if (!me || me == &s->meshes[o->mesh]) continue; // (no surface: the domain's own box)
            count = (int)me->vert_count;
            xw = w;
        }
        for (int i = 0; i < count; i++) {
            vec3 p = pass == 0 ? v3(d->dpos[3 * i], d->dpos[3 * i + 1], d->dpos[3 * i + 2]) : me->co[i];
            p = mat4_mul_point(xw, p);
            int cx = (int)floorf((p.x - lo[0]) / cell), cy = (int)floorf((p.y - lo[1]) / cell);
            if (cx < 0 || cy < 0 || cx >= nx || cy >= ny) continue;
            float* l = &level[cy * nx + cx];
            if (*l < -1e29f) found++;
            if (p.z > *l) *l = p.z;
        }
    }
    return found;
}

bool liquid_sdf_stats(const Scene* s, int domain_object, int* count, double* wall_ms, double* gpu_ms) {
    int m = domain_modifier(s, domain_object);
    LqDomain* d = m >= 0 ? domain_find(s, s->mods.items[m].liquid.uid) : NULL;
    if (!d) return false;
    if (count) *count = d->sdf_count;
    if (wall_ms) *wall_ms = d->ms_sdf;
    if (gpu_ms) *gpu_ms = d->ms_sdf_gpu;
    return true;
}

bool liquid_stats(const Scene* s, int domain_object, LiquidStats* out) {
    memset(out, 0, sizeof *out);
    int m = domain_modifier(s, domain_object);
    if (m < 0) return false;
    LqDomain* d = domain_find(s, s->mods.items[m].liquid.uid);
    if (!d) return false;
    const LqSim* sim = &d->sim;
    int idx = s->frame_current - d->first;
    const LqFrameData* f = idx >= 0 && idx < d->frame_count ? &d->frames[idx] : NULL;
    out->particles = f && f->present ? f->particles : sim->p.count;
    out->whitewater = f && f->present ? f->nw : sim->ww.count;
    out->fluid_cells = sim->stats.fluid_cells;
    out->substeps = sim->stats.substeps;
    out->cg_iterations = sim->stats.cg_iterations;
    out->surface_verts = f && f->present ? f->nv : 0;
    out->surface_faces = f && f->present ? f->nq : 0;
    for (int k = 0; k < d->frame_count; k++) out->frames_cached += d->frames[k].present;
    out->checkpoints = d->cp_count;
    out->memory = d->bytes + (size_t)sim->p.cap * 64 + sim->g.nodes * 80;
    out->ms_step = sim->stats.ms_total;
    out->ms_surface = d->ms_surface;
    out->gpu = d->on_gpu || use_gpu_for(d, &s->mods.items[m].liquid); // where the next step runs (a reset state is on neither)
    out->baked = d->baked;
    out->grid[0] = sim->g.rx, out->grid[1] = sim->g.ry, out->grid[2] = sim->g.rz;
    out->ww_on_gpu = d->ww_gpu_frame;
    out->ms_ww = d->ms_ww, out->ms_ww_read = d->ms_ww_read;
    return true;
}

static void sim_stats(const Scene* s, int i, SimStats* out) {
    memset(out, 0, sizeof *out);
    LiquidStats ls;
    if (!liquid_stats(s, liquid_domain_object(s, i), &ls)) return;
    out->elements = ls.particles;
    out->frames_cached = ls.frames_cached;
    out->memory = ls.memory;
    out->ms_step = ls.ms_step;
    out->gpu = ls.gpu;
    out->baked = ls.baked;
    snprintf(out->info, sizeof out->info, "%d %s, %d×%d×%d", ls.particles, TR("partículas"), ls.grid[0], ls.grid[1], ls.grid[2]);
}

static void liquid_reg_scene_freed(Scene* s) {
    ocean_scene_freed(s);
    for (int i = g_domain_count - 1; i >= 0; i--)
        if (g_domains[i]->scene == s) domain_remove_at(i);
}

bool liquid_display(const Scene* s, int domain_object, LiquidDisplayData* out) {
    memset(out, 0, sizeof *out);
    int m = domain_modifier(s, domain_object);
    if (m < 0) return false;
    const LiquidSettings* ls = &s->mods.items[m].liquid;
    LqDomain* d = domain_find(s, ls->uid);
    if (!d) return false;
    out->count = ls->display == LIQ_SHOW_MESH ? 0 : d->dcount;
    out->pos = d->dpos;
    out->value = d->dval;
    out->ww_count = d->wcount;
    out->ww_pos = d->wpos;
    out->ww_type = d->wtype;
    float h = d->sim.g.h > 0 ? d->sim.g.h : 0.02f;
    out->point_size = h / (float)(ls->particles_per_axis > 0 ? ls->particles_per_axis : 2) * 0.9f;
    out->ww_size[0] = out->ww_size[1] = out->ww_size[2] = h * 0.15f;
    out->color_by = ls->color_by;
    out->display = ls->display;
    out->serial = d->serial ^ (uint32_t)(uintptr_t)d;
    out->xf = d->shown_xf;
    vec3 lo, hi;
    if (domain_box(s, domain_object, &lo, &hi)) out->lo = lo, out->hi = hi;
    return true;
}

// The render's whitewater: the shown frame's spray, foam and bubbles of every visible domain as spheres (render.c),
// with the domain's first material (water droplets and bubbles refract; foam reads as bright specks).
bool liquid_render_spheres(Scene* s, ParticleSpheres* sp) {
    int add = 0;
    for (int i = 0; i < g_domain_count; i++)
        if (g_domains[i]->scene == s) add += g_domains[i]->wcount;
    if (!add) return true;
    int n = sp->count + add;
    float* data = realloc(sp->data, sizeof(float) * 4 * (size_t)n);
    if (data) sp->data = data;
    int* mat = data ? realloc(sp->material, sizeof(int) * (size_t)n) : NULL;
    if (mat) sp->material = mat;
    int* obj = mat ? realloc(sp->object, sizeof(int) * (size_t)n) : NULL;
    if (obj) sp->object = obj;
    float* info = obj ? realloc(sp->info, sizeof(float) * KINFO_PART_SIZE_REC * (size_t)n) : NULL;
    if (info) sp->info = info;
    if (!info) return false;
    for (int k = 0; k < liquid_domain_count(s); k++) {
        int o = liquid_domain_object(s, k);
        if (o < 0 || !s->objects[o].visible || s->objects[o].hide_render) continue;
        int m = domain_modifier(s, o);
        LqDomain* d = m >= 0 ? domain_find(s, s->mods.items[m].liquid.uid) : NULL;
        if (!d || !d->wcount) continue;
        float h = d->sim.g.h > 0 ? d->sim.g.h : 0.02f;
        int wslot = s->mods.items[m].liquid.ww_material_slot; // S16: the foam shader's slot (0: the liquid's)
        int material = object_material(&s->objects[o], wslot > 0 && wslot < s->objects[o].slot_count ? wslot : 0);
        for (int q = 0; q < d->wcount && sp->count < n; q++) {
            float* dd = sp->data + 4 * (size_t)sp->count;
            vec3 wp = mat4_mul_point(d->shown_xf, v3(d->wpos[3 * q], d->wpos[3 * q + 1], d->wpos[3 * q + 2]));
            dd[0] = wp.x, dd[1] = wp.y, dd[2] = wp.z;
            dd[3] = h * (d->wtype[q] == LQW_FOAM ? 0.18f : 0.12f);
            sp->material[sp->count] = material;
            sp->object[sp->count] = o;
            float* in = sp->info + (size_t)sp->count * KINFO_PART_SIZE_REC;
            memset(in, 0, sizeof(float) * KINFO_PART_SIZE_REC);
            in[KINFO_PART_INDEX] = (float)q;
            in[KINFO_PART_RANDOM] = (float)((uint32_t)(q * 2654435761u) >> 8) * (1.0f / 16777216.0f);
            memcpy(in + KINFO_PART_LOCATION, dd, sizeof(float) * 3);
            in[KINFO_PART_SIZE] = dd[3];
            sp->count++;
        }
    }
    return true;
}

uint64_t liquid_frame_hash(const Scene* s, int domain_object, int frame) {
    int m = domain_modifier(s, domain_object);
    if (m < 0) return 0;
    LqDomain* d = domain_find(s, s->mods.items[m].liquid.uid);
    if (!d) return 0;
    int k = frame - d->first;
    if (k < 0 || k >= d->frame_count || !d->frames[k].present) return 0;
    const LqFrameData* f = &d->frames[k];
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &f->nv, sizeof f->nv), h = fnv(h, &f->nq, sizeof f->nq), h = fnv(h, &f->np, sizeof f->np);
    h = fnv(h, &f->nw, sizeof f->nw), h = fnv(h, &f->particles, sizeof f->particles);
    if (f->vpos) h = fnv(h, f->vpos, sizeof(uint16_t) * 3 * (size_t)f->nv);
    if (f->quads) h = fnv(h, f->quads, sizeof(uint32_t) * 4 * (size_t)f->nq);
    if (f->ppos) h = fnv(h, f->ppos, sizeof(uint16_t) * 3 * (size_t)f->np);
    if (f->vvel) h = fnv(h, f->vvel, sizeof(int16_t) * 3 * (size_t)f->nv), h = fnv(h, f->vfoam, (size_t)f->nv);
    if (f->wpos) h = fnv(h, f->wpos, sizeof(uint16_t) * 3 * (size_t)f->nw);
    return h;
}

void liquid_touch(Scene* s, int object) {
    (void)object;
    mods_touch(s);
}

static int liquid_reg_pending(Scene* s, int frame);
static bool liquid_reg_owns_mesh(const Scene* s, int object);

void liquid_sim_register(void) {
    SimType t;
    memset(&t, 0, sizeof t);
    t.id = "LIQUID";
    t.name = N_("Líquidos");
    t.icon = ICON_LIQUID;
    t.stage = SIM_STAGE_FIELDS;
    t.order = 70;
    t.count = sim_count;
    t.instance = sim_instance;
    t.evaluate = sim_evaluate;
    t.catch_up = liquid_reg_catch_up;
    t.reset = sim_reset;
    t.bake = sim_bake;
    t.free_bake = sim_free_bake;
    t.frame_states = sim_frame_states;
    t.stats = sim_stats;
    t.scene_freed = liquid_reg_scene_freed;
    t.pending = liquid_reg_pending;
    t.owns_mesh = liquid_reg_owns_mesh;
    sim_type_register(&t);
}

void liquid_profile_reset(void) { memset(g_prof, 0, sizeof g_prof); }

// --- Session C: the frames to simulate between UI frames, the surface owned ---------------------------------------------

// The first frame a domain must step to show `frame` (sim_background_tick), INT_MAX when it is shown as it is.
static int liquid_reg_pending(Scene* s, int frame) {
    int from = INT_MAX;
    for (int i = 0; i < s->mods.count; i++) {
        const Modifier* md = &s->mods.items[i];
        if (md->type != MOD_LIQUID || md->liquid.role != LIQ_DOMAIN || !(md->flags & MODF_VIEWPORT)) continue;
        const LiquidSettings* ls = &md->liquid;
        LqDomain* d = domain_find(s, ls->uid);
        if (!d || d->baked || frame < ls->frame_start || frame > ls->frame_end) continue;
        LqFrameData* f = frame_slot(d, frame, ls);
        if (!f || (f->present && !f->outdated)) continue;
        int at = d->sim_ok && d->sim.frame >= ls->frame_start && d->sim.frame < frame ? d->sim.frame + 1 : ls->frame_start;
        if (at < from) from = at;
    }
    return from;
}

static bool liquid_reg_owns_mesh(const Scene* s, int object) {
    int om = liquid_modifier_of(s, object); // S15: an ocean's mesh is the sea
    if (om >= 0 && s->mods.items[om].liquid.role == LIQ_OCEAN && (s->mods.items[om].flags & MODF_VIEWPORT)) {
        const Object* oo = &s->objects[object];
        return oo->mesh >= 0 && s->meshes[oo->mesh].deform_key == 0x4F4345414E000000ull;
    }
    int m = domain_modifier(s, object);
    if (m < 0 || !(s->mods.items[m].flags & MODF_VIEWPORT)) return false;
    const Object* o = &s->objects[object];
    return o->mesh >= 0 && s->meshes[o->mesh].deform_key == 0x4C49515549440000ull;
}

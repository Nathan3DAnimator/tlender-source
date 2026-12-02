#include "particles.h"

#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "i18n.h"
#include "io_common.h"
#include "kernel/particle_kernel.h"
#include "kernel/kernel_random.h"
#include "kernel/kernel_types.h"
#include "material_presets.h"
#include "modifier_types.h"
#include "platform.h"
#include "rig.h"
#include "scene.h"

#define NO_FRAME (-1e30f)

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) {
        h ^= b[i];
        h *= 1099511628211ull;
    }
    return h;
}

// ---------------------------------------------------------------------------
// Settings and systems
// ---------------------------------------------------------------------------

void particle_settings_defaults(ParticleSettings* ps) {
    memset(ps, 0, sizeof *ps);
    // Blender 5.1's bpy.data.particles.new() defaults
    ps->count = 1000;
    ps->frame_start = 1.0f;
    ps->frame_end = 200.0f;
    ps->lifetime = 50.0f;
    ps->emit_from = PART_FROM_FACE;
    ps->distribution = PART_DISTR_JIT;
    ps->use_emit_random = ps->use_even_distribution = true;
    ps->normal_factor = 1.0f;
    ps->rotation_mode = PK_ROT_VEL;
    ps->angular_velocity_mode = PK_AVE_VELOCITY;
    ps->physics_type = PART_PHYS_NEWTON;
    ps->integrator = PK_INT_MIDPOINT;
    ps->mass = 1.0f;
    ps->particle_size = 0.05f;
    ps->timestep = 0.04f;
    ps->use_collision = true;
    phys_weights_defaults(&ps->weights);
    ps->boids.air_speed_max = 10.0f;
    ps->boids.air_acc_max = 0.5f;
    ps->boids.air_personal_space = 1.0f;
    ps->boids.separate = 1.0f;
    ps->boids.flock = 1.0f;
    ps->boids.cohesion = 0.5f;
    ps->boids.goal = 1.0f;
    ps->boids.avoid = 1.0f;
    ps->boids.avoid_collision = 1.0f;
    ps->boids.range = 1.0f;
    ps->boids.goal_object = ps->boids.avoid_object = -1;
    ps->boids.max_neighbors = 16.0f;
    ps->display_method = PART_DISPLAY_RENDER;
    ps->display_color = PART_COLOR_MATERIAL;
    ps->display_size = 0.1f;
    ps->display_percentage = 100;
    ps->render_type = PART_RENDER_HALO;
    ps->material_slot = 1;
    ps->instance_object = -1;
    ps->use_scale_instance = true;
    ps->instance_scale = 1.0f;
    ps->instance_collection = -1;
    ps->display_tri_budget = 20.0f;
    ps->pcol_radius = 0.05f;
    ps->pcol_radius_factor = 1.0f;
    ps->pcol_object = -1;
    ps->pcol_spheres = 16;
    ps->pcol_restitution = 0.5f;
    ps->pcol_friction = 0.3f;
    ps->pcol_iterations = 4;
    ps->color[0] = ps->color[1] = ps->color[2] = 0.8f;
}

void particle_data_free(ParticleData* d) {
    free(d->settings);
    free(d->systems);
    memset(d, 0, sizeof *d);
}

bool particle_data_copy(ParticleData* dst, const ParticleData* src) {
    memset(dst, 0, sizeof *dst);
    if (src->settings_cap) {
        dst->settings = malloc(sizeof *dst->settings * (size_t)src->settings_cap);
        if (!dst->settings) return false;
        memcpy(dst->settings, src->settings, sizeof *dst->settings * (size_t)src->settings_cap);
    }
    if (src->cap) {
        dst->systems = malloc(sizeof *dst->systems * (size_t)src->cap);
        if (!dst->systems) {
            free(dst->settings);
            memset(dst, 0, sizeof *dst);
            return false;
        }
        memcpy(dst->systems, src->systems, sizeof *dst->systems * (size_t)src->count);
    }
    dst->settings_cap = src->settings_cap;
    dst->count = src->count;
    dst->cap = src->cap;
    dst->next_uid = src->next_uid;
    dst->revision = src->revision + 1;
    return true;
}

static bool settings_name_used(const ParticleData* d, const char* name, int skip) {
    for (int i = 0; i < d->settings_cap; i++)
        if (i != skip && d->settings[i].used && strcmp(d->settings[i].name, name) == 0) return true;
    return false;
}
static void unique_settings_name(const ParticleData* d, const char* base, char* out, int skip) {
    char stem[TL_PSYS_NAME_LEN];
    snprintf(stem, sizeof stem, "%s", base && base[0] ? base : "ParticleSettings");
    size_t len = strlen(stem);
    if (len > 4 && stem[len - 4] == '.' && stem[len - 3] >= '0' && stem[len - 3] <= '9') stem[len - 4] = 0;
    snprintf(out, TL_PSYS_NAME_LEN, "%s", stem);
    for (int k = 1; settings_name_used(d, out, skip) && k < 1000; k++) snprintf(out, TL_PSYS_NAME_LEN, "%.55s.%03d", stem, k);
}

int particles_add_settings(Scene* s, const char* name) {
    ParticleData* d = &s->particles;
    int slot = -1;
    for (int i = 0; i < d->settings_cap; i++)
        if (!d->settings[i].used) {
            slot = i;
            break;
        }
    if (slot < 0) {
        int cap = d->settings_cap ? d->settings_cap * 2 : 4;
        ParticleSettings* ns = realloc(d->settings, sizeof *ns * (size_t)cap);
        if (!ns) return -1;
        memset(ns + d->settings_cap, 0, sizeof *ns * (size_t)(cap - d->settings_cap)); // unused slots: zero, not garbage
        slot = d->settings_cap;
        d->settings = ns;
        d->settings_cap = cap;
    }
    ParticleSettings* ps = &d->settings[slot];
    particle_settings_defaults(ps);
    unique_settings_name(d, name, ps->name, slot);
    ps->used = true;
    d->revision++;
    return slot;
}

int particles_copy_settings(Scene* s, int src) {
    ParticleData* d = &s->particles;
    if (src < 0 || src >= d->settings_cap || !d->settings[src].used) return -1;
    char name[TL_PSYS_NAME_LEN];
    snprintf(name, sizeof name, "%s", d->settings[src].name);
    int k = particles_add_settings(s, name);
    if (k < 0) return -1;
    char unique[TL_PSYS_NAME_LEN];
    memcpy(unique, d->settings[k].name, sizeof unique);
    d->settings[k] = d->settings[src];
    memcpy(d->settings[k].name, unique, sizeof unique);
    d->settings[k].users = 0;
    return k;
}

static bool reserve_systems(ParticleData* d, int n) {
    if (n <= d->cap) return true;
    int cap = d->cap ? d->cap * 2 : 4;
    while (cap < n) cap *= 2;
    ParticleSystem* ns = realloc(d->systems, sizeof *ns * (size_t)cap);
    if (!ns) return false;
    d->systems = ns;
    d->cap = cap;
    return true;
}

void particles_count_users(Scene* s) {
    ParticleData* d = &s->particles;
    for (int i = 0; i < d->settings_cap; i++) d->settings[i].users = 0;
    for (int i = 0; i < d->count; i++) {
        int k = d->systems[i].settings;
        if (k >= 0 && k < d->settings_cap && d->settings[k].used) d->settings[k].users++;
    }
}

int particles_add_system(Scene* s, int object) {
    if (object < 0 || object >= s->object_count || s->objects[object].type != OBJ_MESH) return -1;
    ParticleData* d = &s->particles;
    if (!reserve_systems(d, d->count + 1)) return -1;
    int set = particles_add_settings(s, "ParticleSettings");
    if (set < 0) return -1;
    ParticleSystem* sys = &d->systems[d->count];
    memset(sys, 0, sizeof *sys);
    // "ParticleSystem", "ParticleSystem.001"... unique on the object (Blender's psys_unique_name)
    snprintf(sys->name, sizeof sys->name, "ParticleSystem");
    for (int k = 1; k < 1000; k++) {
        bool used = false;
        for (int i = 0; i < d->count; i++)
            if (d->systems[i].object == object && strcmp(d->systems[i].name, sys->name) == 0) used = true;
        if (!used) break;
        snprintf(sys->name, sizeof sys->name, "ParticleSystem.%03d", k);
    }
    sys->uid = ++d->next_uid;
    sys->object = object;
    sys->settings = set;
    sys->show_viewport = sys->show_render = true;
    sys->cache.frame_start = 1;
    sys->cache.frame_end = 250;
    sys->cache.budget_mb = 512;
    sys->use_gpu = true;
    d->count++;
    d->revision++;
    particles_count_users(s);
    // its item in the modifier stack (Blender's ParticleSystemModifier)
    int mi = mods_add(s, object, MOD_PARTICLE_SYSTEM);
    if (mi >= 0) {
        s->mods.items[mi].psys.uid = sys->uid;
        snprintf(s->mods.items[mi].name, sizeof s->mods.items[mi].name, "%s", sys->name);
    }
    return d->count - 1;
}

int particles_find_uid(const Scene* s, uint32_t uid) {
    for (int i = 0; i < s->particles.count; i++)
        if (s->particles.systems[i].uid == uid) return i;
    return -1;
}

int particles_systems_of(const Scene* s, int object, int* out, int cap) {
    int n = 0;
    for (int i = 0; i < s->particles.count; i++)
        if (s->particles.systems[i].object == object) {
            if (n < cap) out[n] = i;
            n++;
        }
    return n < cap ? n : cap;
}

static void runtime_remove(Scene* s, uint32_t uid);

void particles_forget_uid(Scene* s, uint32_t uid) {
    ParticleData* d = &s->particles;
    int index = particles_find_uid(s, uid);
    if (index < 0) return;
    int set = d->systems[index].settings;
    memmove(&d->systems[index], &d->systems[index + 1], sizeof *d->systems * (size_t)(d->count - index - 1));
    d->count--;
    particles_count_users(s);
    if (set >= 0 && set < d->settings_cap && d->settings[set].used && d->settings[set].users == 0) d->settings[set].used = false;
    runtime_remove(s, uid);
    d->revision++;
}

void particles_remove_system(Scene* s, int index) {
    ParticleData* d = &s->particles;
    if (index < 0 || index >= d->count) return;
    uint32_t uid = d->systems[index].uid;
    particles_forget_uid(s, uid);
    for (int i = s->mods.count - 1; i >= 0; i--) // its item (mods_remove would forget it again: already gone)
        if (s->mods.items[i].type == MOD_PARTICLE_SYSTEM && s->mods.items[i].psys.uid == uid) mods_remove(s, i);
}

void particles_objects_removed(Scene* s, const int* remap, int old_count) {
    ParticleData* d = &s->particles;
    int w = 0;
    for (int i = 0; i < d->count; i++) {
        ParticleSystem* sys = &d->systems[i];
        int o = sys->object >= 0 && sys->object < old_count ? remap[sys->object] : -1;
        if (o < 0) {
            runtime_remove(s, sys->uid);
            continue;
        }
        sys->object = o;
        d->systems[w++] = *sys;
    }
    d->count = w;
    for (int i = 0; i < d->settings_cap; i++) {
        if (!d->settings[i].used) continue;
        BoidSettings* b = &d->settings[i].boids;
        int* refs[4] = { &d->settings[i].instance_object, &b->goal_object, &b->avoid_object, &d->settings[i].pcol_object };
        for (int k = 0; k < 4; k++)
            if (*refs[k] >= 0) *refs[k] = *refs[k] < old_count ? remap[*refs[k]] : -1;
        ParticleSettings* ps = &d->settings[i]; // the collection's weights: removed objects drop out
        int wk = 0;
        for (int k = 0; k < ps->inst_weight_count; k++) {
            int ob = ps->inst_weights[k].object;
            ob = ob >= 0 && ob < old_count ? remap[ob] : -1;
            if (ob < 0) continue;
            ps->inst_weights[wk].object = ob;
            ps->inst_weights[wk++].count = ps->inst_weights[k].count;
        }
        ps->inst_weight_count = wk;
    }
    particles_count_users(s);
    for (int i = 0; i < d->settings_cap; i++)
        if (d->settings[i].used && d->settings[i].users == 0) d->settings[i].used = false;
    d->revision++;
}

void particles_objects_duplicated(Scene* s, const int* copy_of, int count) {
    // A duplicated emitter gets its own systems sharing the settings (Blender's default: Duplicate Data off for
    // particles), and its modifier items (copied by the stack) point to them.
    ParticleData* d = &s->particles;
    int n = d->count;
    for (int i = 0; i < n; i++) {
        int src = d->systems[i].object;
        if (src < 0 || src >= count || copy_of[src] < 0) continue;
        if (!reserve_systems(d, d->count + 1)) return;
        ParticleSystem copy = d->systems[i];
        copy.object = copy_of[src];
        copy.uid = ++d->next_uid;
        copy.cache.baked = false;
        uint32_t old = d->systems[i].uid;
        d->systems[d->count++] = copy;
        for (int m = 0; m < s->mods.count; m++)
            if (s->mods.items[m].object == copy.object && s->mods.items[m].type == MOD_PARTICLE_SYSTEM &&
                s->mods.items[m].psys.uid == old)
                s->mods.items[m].psys.uid = copy.uid;
    }
    particles_count_users(s);
    d->revision++;
}

void particles_touch(Scene* s, int index) {
    if (index < 0 || index >= s->particles.count) return;
    s->particles.revision++;
    ParticleRuntime* rt = (ParticleRuntime*)particles_runtime_peek(s, index);
    if (rt) rt->outdated = true;
}

void particles_settings_touch(Scene* s, int settings) {
    for (int i = 0; i < s->particles.count; i++)
        if (s->particles.systems[i].settings == settings) particles_touch(s, i);
}

const char* particle_display_name(int display) {
    static const char* const names[PART_DISPLAY_COUNT] = { N_("Nenhum"), N_("Renderizado"), N_("Ponto"), N_("Círculo"),
                                                           N_("Cruz"),   N_("Eixos"),       N_("Esfera"), N_("Objeto") };
    return display >= 0 && display < PART_DISPLAY_COUNT ? names[display] : "?";
}

// ---------------------------------------------------------------------------
// Parameters by name
// ---------------------------------------------------------------------------

typedef enum { PV_F, PV_I, PV_U8, PV_B, PV_V3 } PvKind;
typedef struct PvField {
    const char* name;
    PvKind kind;
    size_t off;
} PvField;
#define PF(n, k, m) { n, k, offsetof(ParticleSettings, m) }
static const PvField SETTINGS_KV[] = {
    PF("count", PV_I, count), PF("frame_start", PV_F, frame_start), PF("frame_end", PV_F, frame_end),
    PF("lifetime", PV_F, lifetime), PF("lifetime_random", PV_F, lifetime_random), PF("emit_from", PV_U8, emit_from),
    PF("distribution", PV_U8, distribution), PF("use_emit_random", PV_B, use_emit_random),
    PF("use_even_distribution", PV_B, use_even_distribution), PF("seed", PV_I, seed),
    PF("normal_factor", PV_F, normal_factor), PF("tangent_factor", PV_F, tangent_factor), PF("tangent_phase", PV_F, tangent_phase),
    PF("object_align_factor", PV_V3, object_align_factor), PF("object_factor", PV_F, object_factor),
    PF("factor_random", PV_F, factor_random), PF("use_rotations", PV_B, use_rotations), PF("rotation_mode", PV_U8, rotation_mode),
    PF("angular_velocity_mode", PV_U8, angular_velocity_mode), PF("rotation_factor_random", PV_F, rotation_factor_random),
    PF("phase_factor", PV_F, phase_factor), PF("phase_factor_random", PV_F, phase_factor_random),
    PF("angular_velocity_factor", PV_F, angular_velocity_factor), PF("physics_type", PV_U8, physics_type),
    PF("integrator", PV_U8, integrator), PF("mass", PV_F, mass), PF("particle_size", PV_F, particle_size),
    PF("size_random", PV_F, size_random), PF("use_multiply_size_mass", PV_B, use_multiply_size_mass),
    PF("use_size_deflect", PV_B, use_size_deflect), PF("use_die_on_collision", PV_B, use_die_on_collision),
    PF("drag_factor", PV_F, drag_factor), PF("brownian_factor", PV_F, brownian_factor), PF("damping", PV_F, damping),
    PF("timestep", PV_F, timestep), PF("subframes", PV_I, subframes), PF("charge", PV_F, charge),
    PF("use_collision", PV_B, use_collision), PF("ew.all", PV_F, weights.all), PF("ew.gravity", PV_F, weights.gravity),
    PF("ew.force", PV_F, weights.type[FIELD_FORCE]), PF("ew.vortex", PV_F, weights.type[FIELD_VORTEX]),
    PF("ew.magnetic", PV_F, weights.type[FIELD_MAGNET]), PF("ew.wind", PV_F, weights.type[FIELD_WIND]),
    PF("ew.harmonic", PV_F, weights.type[FIELD_HARMONIC]), PF("ew.charge", PV_F, weights.type[FIELD_CHARGE]),
    PF("ew.lennardjones", PV_F, weights.type[FIELD_LENNARDJ]), PF("ew.turbulence", PV_F, weights.type[FIELD_TURBULENCE]),
    PF("ew.drag", PV_F, weights.type[FIELD_DRAG]), PF("boids.air_speed_max", PV_F, boids.air_speed_max),
    PF("boids.air_speed_min", PV_F, boids.air_speed_min), PF("boids.air_acc_max", PV_F, boids.air_acc_max),
    PF("boids.air_personal_space", PV_F, boids.air_personal_space), PF("boids.separate", PV_F, boids.separate),
    PF("boids.flock", PV_F, boids.flock), PF("boids.cohesion", PV_F, boids.cohesion), PF("boids.goal", PV_F, boids.goal),
    PF("boids.avoid", PV_F, boids.avoid), PF("boids.avoid_collision", PV_F, boids.avoid_collision),
    PF("boids.level", PV_F, boids.level), PF("boids.range", PV_F, boids.range), PF("boids.goal_object", PV_I, boids.goal_object),
    PF("boids.avoid_object", PV_I, boids.avoid_object), PF("boids.max_neighbors", PV_F, boids.max_neighbors),
    PF("display_method", PV_U8, display_method), PF("display_color", PV_U8, display_color), PF("display_size", PV_F, display_size),
    PF("display_percentage", PV_I, display_percentage), PF("show_unborn", PV_B, show_unborn), PF("use_dead", PV_B, use_dead),
    PF("render_type", PV_U8, render_type), PF("material", PV_I, material_slot), PF("instance_object", PV_I, instance_object),
    PF("use_rotation_instance", PV_B, use_rotation_instance), PF("use_scale_instance", PV_B, use_scale_instance),
    PF("instance_scale", PV_F, instance_scale), PF("color", PV_V3, color),
    PF("instance_collection", PV_I, instance_collection), PF("use_whole_collection", PV_B, use_whole_collection),
    PF("use_collection_pick_random", PV_B, use_collection_pick_random), PF("use_collection_count", PV_B, use_collection_count),
    PF("display_tri_budget", PV_F, display_tri_budget), PF("use_self_collision", PV_B, use_self_collision),
    PF("pcol_shape", PV_U8, pcol_shape), PF("pcol_radius_mode", PV_U8, pcol_radius_mode), PF("pcol_radius", PV_F, pcol_radius),
    PF("pcol_radius_factor", PV_F, pcol_radius_factor), PF("pcol_object", PV_I, pcol_object),
    PF("pcol_spheres", PV_I, pcol_spheres), PF("pcol_restitution", PV_F, pcol_restitution),
    PF("pcol_friction", PV_F, pcol_friction), PF("pcol_damping", PV_F, pcol_damping),
    PF("pcol_stickiness", PV_F, pcol_stickiness), PF("pcol_iterations", PV_I, pcol_iterations),
};
#undef PF
#define SETTINGS_KV_COUNT (int)(sizeof SETTINGS_KV / sizeof SETTINGS_KV[0])

static const char* const MODULE_IDS[PK_MOD_TYPES] = { "", "TURBULENCE", "VORTEX", "ATTRACTOR", "WIND", "DRAG", "SPEED_LIMIT",
                                                      "GROUND", "KILL_BOX", "SIZE_OVER_LIFE", "COLOR_OVER_LIFE", "EXPRESSION" };

int particle_settings_params(const ParticleSettings* ps, char* out, int cap) {
    int len = 0;
    if (cap > 0) out[0] = 0;
#define PUT(...)                                                                                              \
    do {                                                                                                      \
        int w_ = snprintf(out + len, len < cap ? (size_t)(cap - len) : 0, __VA_ARGS__);                     \
        if (w_ > 0) len += w_;                                                                                \
    } while (0)
    for (int i = 0; i < SETTINGS_KV_COUNT; i++) {
        const char* p = (const char*)ps + SETTINGS_KV[i].off;
        PUT("%s%s=", i ? ";" : "", SETTINGS_KV[i].name);
        switch (SETTINGS_KV[i].kind) {
        case PV_F: PUT("%.9g", *(const float*)p); break;
        case PV_I: PUT("%d", *(const int*)p); break;
        case PV_U8: PUT("%d", *(const uint8_t*)p); break;
        case PV_B: PUT("%d", *(const bool*)p ? 1 : 0); break;
        default: {
            const float* v = (const float*)p;
            PUT("%.9g,%.9g,%.9g", v[0], v[1], v[2]);
        }
        }
    }
    for (int w = 0; w < ps->inst_weight_count && w < TL_PART_MAX_WEIGHTS; w++) // the collection's weights (Blender's dupliweights)
        PUT(";dw%d=%d,%d", w, ps->inst_weights[w].object, ps->inst_weights[w].count);
    for (int m = 0; m < ps->module_count; m++) {
        const ParticleModule* md = &ps->modules[m];
        PUT(";mod%d=%s,%d", m, md->type < PK_MOD_TYPES ? MODULE_IDS[md->type] : "", md->on ? 1 : 0);
        for (int k = 0; k < 18; k++) PUT(",%.9g", md->p[k]);
    }
#undef PUT
    return len;
}

bool particle_settings_set_param(ParticleSettings* ps, const char* name, const char* value) {
    if (strncmp(name, "dw", 2) == 0 && name[2] >= '0' && name[2] <= '9') {
        int w = atoi(name + 2), ob = -1, cnt = 1;
        if (w < 0 || w >= TL_PART_MAX_WEIGHTS || sscanf(value, "%d,%d", &ob, &cnt) != 2) return false;
        ps->inst_weights[w].object = ob;
        ps->inst_weights[w].count = cnt < 0 ? 0 : cnt;
        if (w >= ps->inst_weight_count) ps->inst_weight_count = w + 1;
        return true;
    }
    if (strncmp(name, "mod", 3) == 0 && name[3] >= '0' && name[3] <= '9') {
        int m = atoi(name + 3);
        if (m < 0 || m >= TL_PART_MAX_MODULES) return false;
        char id[32] = "";
        int on = 1, used = 0;
        if (sscanf(value, "%31[^,],%d%n", id, &on, &used) < 2) return false;
        int type = -1;
        for (int t = 1; t < PK_MOD_TYPES; t++)
            if (strcmp(MODULE_IDS[t], id) == 0) type = t;
        if (type < 0) return false;
        ParticleModule* md = &ps->modules[m];
        particle_module_defaults(md, type);
        md->on = on != 0;
        const char* q = value + used;
        for (int k = 0; k < 18 && *q == ','; k++) {
            char* end = NULL;
            md->p[k] = strtof(q + 1, &end);
            q = end ? end : q + 1;
        }
        if (m >= ps->module_count) ps->module_count = m + 1;
        return true;
    }
    for (int i = 0; i < SETTINGS_KV_COUNT; i++) {
        if (strcmp(SETTINGS_KV[i].name, name) != 0) continue;
        char* p = (char*)ps + SETTINGS_KV[i].off;
        switch (SETTINGS_KV[i].kind) {
        case PV_F: *(float*)p = (float)atof(value); break;
        case PV_I: *(int*)p = atoi(value); break;
        case PV_U8: *(uint8_t*)p = (uint8_t)atoi(value); break;
        case PV_B: *(bool*)p = atoi(value) != 0; break;
        default: {
            float* v = (float*)p;
            sscanf(value, "%f,%f,%f", &v[0], &v[1], &v[2]);
        }
        }
        return true;
    }
    return false;
}

void particle_settings_set_params(ParticleSettings* ps, const char* list) {
    const char* q = list;
    while (q && *q) {
        const char* end = strchr(q, ';');
        size_t len = end ? (size_t)(end - q) : strlen(q);
        char tok[512];
        if (len >= sizeof tok) len = sizeof tok - 1;
        memcpy(tok, q, len);
        tok[len] = 0;
        char* eq = strchr(tok, '=');
        if (eq) {
            *eq = 0;
            particle_settings_set_param(ps, tok, eq + 1);
        }
        q = end ? end + 1 : NULL;
    }
    if (ps->count < 0) ps->count = 0;
    if (ps->module_count > TL_PART_MAX_MODULES) ps->module_count = TL_PART_MAX_MODULES;
}

// ---------------------------------------------------------------------------
// Modules and presets
// ---------------------------------------------------------------------------

const char* particle_module_name(int type) {
    static const char* const names[PK_MOD_TYPES] = { "", N_("Turbulência"), N_("Vórtice"), N_("Atrator"), N_("Vento"),
                                                     N_("Arrasto"), N_("Limitar velocidade"), N_("Chão"), N_("Caixa que mata"),
                                                     N_("Tamanho ao longo da vida"), N_("Cor ao longo da vida"), N_("Expressão") };
    return type > 0 && type < PK_MOD_TYPES ? names[type] : "?";
}

void particle_module_defaults(ParticleModule* m, int type) {
    memset(m, 0, sizeof *m);
    m->type = (uint8_t)type;
    m->on = true;
    switch (type) {
    case PK_MOD_TURBULENCE: m->p[0] = 2.0f; m->p[1] = 1.0f; m->p[2] = 0.5f; m->p[3] = 2.0f; m->p[4] = 1.0f; break;
    case PK_MOD_VORTEX: m->p[0] = 2.0f; m->p[1] = 0.5f; m->p[4] = 1.0f; break; // axis Z (p2..p4), center (p5..p7)
    case PK_MOD_ATTRACTOR: m->p[0] = 5.0f; m->p[1] = 0.0f; m->p[2] = 0.0f; break;
    case PK_MOD_WIND: m->p[0] = 3.0f; m->p[1] = 1.0f; m->p[4] = 0.5f; m->p[5] = 2.0f; break;
    case PK_MOD_DRAG: m->p[0] = 0.5f; m->p[1] = 0.0f; break;
    case PK_MOD_SPEED_LIMIT: m->p[0] = 5.0f; break;
    case PK_MOD_GROUND: m->p[0] = 0.0f; m->p[1] = 0.4f; m->p[2] = 0.1f; m->p[3] = 0.0f; break;
    case PK_MOD_KILL_BOX: m->p[0] = 0.0f; for (int k = 0; k < 3; k++) { m->p[1 + k] = -10.0f; m->p[4 + k] = 10.0f; } break;
    case PK_MOD_SIZE_LIFE: m->p[0] = 1.0f; m->p[1] = 0.0f; break;
    case PK_MOD_COLOR_LIFE: m->p[0] = 1.0f; m->p[1] = 0.8f; m->p[2] = 0.2f; m->p[3] = 0.6f; m->p[4] = 0.05f; m->p[5] = 0.0f; break;
    default: break;
    }
}

const char* particle_preset_name(int preset) {
    static const char* const names[PART_PRESET_COUNT] = { N_("Padrão"), N_("Chuva"), N_("Faíscas"), N_("Poeira"), N_("Explosão"),
                                                          N_("Fumaça (pontos)"), N_("Enxame"), N_("Neve"), N_("Fonte") };
    return preset >= 0 && preset < PART_PRESET_COUNT ? names[preset] : "?";
}

static ParticleModule* add_module(ParticleSettings* ps, int type) {
    if (ps->module_count >= TL_PART_MAX_MODULES) return NULL;
    ParticleModule* m = &ps->modules[ps->module_count++];
    particle_module_defaults(m, type);
    return m;
}

int particles_apply_preset(Scene* s, int system, int preset) {
    if (system < 0 || system >= s->particles.count) return 0;
    ParticleSystem* sys = &s->particles.systems[system];
    ParticleSettings* ps = &s->particles.settings[sys->settings];
    char name[TL_PSYS_NAME_LEN];
    memcpy(name, ps->name, sizeof name);
    particle_settings_defaults(ps);
    memcpy(ps->name, name, sizeof name);
    ps->used = true;
    int added = 0;
    ParticleModule* m;
    switch (preset) {
    case PART_PRESET_RAIN: // from above: an emitter plane facing down
        ps->count = 20000;
        ps->frame_end = 250.0f;
        ps->lifetime = 60.0f;
        ps->normal_factor = 0.0f;
        ps->object_align_factor = v3(0.0f, 0.0f, -6.0f);
        ps->factor_random = 0.2f;
        ps->particle_size = 0.01f;
        ps->display_method = PART_DISPLAY_DOT;
        ps->display_color = PART_COLOR_VELOCITY;
        ps->drag_factor = 0.0f;
        m = add_module(ps, PK_MOD_GROUND);
        if (m) m->p[3] = 1.0f; // splash: dies on the ground
        ps->color[0] = 0.6f, ps->color[1] = 0.75f, ps->color[2] = 1.0f;
        break;
    case PART_PRESET_SPARKS:
        ps->count = 5000;
        ps->frame_end = 120.0f;
        ps->lifetime = 25.0f;
        ps->lifetime_random = 0.6f;
        ps->emit_from = PART_FROM_VERT;
        ps->normal_factor = 2.0f;
        ps->factor_random = 4.0f;
        ps->particle_size = 0.01f;
        ps->drag_factor = 1.0f;
        ps->display_method = PART_DISPLAY_DOT;
        ps->display_color = PART_COLOR_AGE;
        m = add_module(ps, PK_MOD_GROUND);
        if (m) m->p[1] = 0.35f;
        m = add_module(ps, PK_MOD_COLOR_LIFE);
        if (m) { m->p[0] = 1.0f; m->p[1] = 0.9f; m->p[2] = 0.4f; m->p[3] = 0.9f; m->p[4] = 0.15f; m->p[5] = 0.0f; }
        m = add_module(ps, PK_MOD_SIZE_LIFE);
        if (m) { m->p[0] = 1.0f; m->p[1] = 0.2f; }
        break;
    case PART_PRESET_DUST:
        ps->count = 50000;
        ps->frame_start = 1.0f;
        ps->frame_end = 1.0f;
        ps->lifetime = 250.0f;
        ps->emit_from = PART_FROM_VOLUME;
        ps->normal_factor = 0.0f;
        ps->particle_size = 0.004f;
        ps->size_random = 0.7f;
        ps->weights.gravity = 0.0f;
        ps->brownian_factor = 0.2f;
        ps->damping = 0.05f;
        ps->display_method = PART_DISPLAY_DOT;
        m = add_module(ps, PK_MOD_TURBULENCE);
        if (m) { m->p[0] = 0.4f; m->p[1] = 1.5f; m->p[2] = 0.1f; }
        ps->color[0] = 0.85f, ps->color[1] = 0.8f, ps->color[2] = 0.7f;
        break;
    case PART_PRESET_EXPLOSION:
        ps->count = 100000;
        ps->frame_start = 1.0f;
        ps->frame_end = 3.0f;
        ps->lifetime = 60.0f;
        ps->lifetime_random = 0.5f;
        ps->normal_factor = 8.0f;
        ps->factor_random = 3.0f;
        ps->drag_factor = 2.0f;
        ps->particle_size = 0.02f;
        ps->size_random = 0.5f;
        ps->display_method = PART_DISPLAY_DOT;
        ps->display_color = PART_COLOR_AGE;
        m = add_module(ps, PK_MOD_DRAG);
        if (m) m->p[0] = 1.5f;
        m = add_module(ps, PK_MOD_COLOR_LIFE);
        if (m) { m->p[0] = 1.0f; m->p[1] = 0.85f; m->p[2] = 0.3f; m->p[3] = 0.15f; m->p[4] = 0.12f; m->p[5] = 0.1f; }
        break;
    case PART_PRESET_SMOKE:
        ps->count = 30000;
        ps->frame_end = 250.0f;
        ps->lifetime = 90.0f;
        ps->lifetime_random = 0.3f;
        ps->normal_factor = 0.3f;
        ps->factor_random = 0.2f;
        ps->weights.gravity = -0.05f; // rises
        ps->damping = 0.02f;
        ps->particle_size = 0.03f;
        ps->size_random = 0.5f;
        ps->display_method = PART_DISPLAY_DOT;
        ps->display_color = PART_COLOR_AGE;
        m = add_module(ps, PK_MOD_TURBULENCE);
        if (m) { m->p[0] = 1.2f; m->p[1] = 0.8f; m->p[2] = 0.6f; m->p[3] = 3.0f; }
        m = add_module(ps, PK_MOD_SIZE_LIFE);
        if (m) { m->p[0] = 0.5f; m->p[1] = 3.0f; }
        m = add_module(ps, PK_MOD_COLOR_LIFE);
        if (m) { m->p[0] = 0.55f; m->p[1] = 0.55f; m->p[2] = 0.55f; m->p[3] = 0.2f; m->p[4] = 0.2f; m->p[5] = 0.22f; }
        break;
    case PART_PRESET_SWARM:
        ps->count = 500;
        ps->frame_start = 1.0f;
        ps->frame_end = 10.0f;
        ps->lifetime = 1000.0f;
        ps->emit_from = PART_FROM_VOLUME;
        ps->physics_type = PART_PHYS_BOIDS;
        ps->particle_size = 0.05f;
        ps->boids.air_speed_max = 4.0f;
        ps->boids.air_acc_max = 0.6f;
        ps->boids.range = 1.5f;
        ps->display_method = PART_DISPLAY_AXIS;
        ps->display_size = 0.15f;
        ps->use_rotations = true;
        ps->rotation_mode = PK_ROT_VEL;
        break;
    case PART_PRESET_SNOW:
        ps->count = 20000;
        ps->frame_end = 250.0f;
        ps->lifetime = 200.0f;
        ps->normal_factor = 0.0f;
        ps->object_align_factor = v3(0.0f, 0.0f, -0.3f);
        ps->weights.gravity = 0.05f;
        ps->particle_size = 0.015f;
        ps->size_random = 0.6f;
        ps->display_method = PART_DISPLAY_DOT;
        m = add_module(ps, PK_MOD_TURBULENCE);
        if (m) { m->p[0] = 0.6f; m->p[1] = 2.0f; m->p[2] = 0.2f; }
        m = add_module(ps, PK_MOD_GROUND);
        if (m) { m->p[1] = 0.0f; m->p[2] = 1.0f; }
        ps->color[0] = ps->color[1] = ps->color[2] = 1.0f;
        break;
    case PART_PRESET_FOUNTAIN:
        ps->count = 30000;
        ps->frame_end = 250.0f;
        ps->lifetime = 70.0f;
        ps->emit_from = PART_FROM_FACE;
        ps->normal_factor = 6.0f;
        ps->factor_random = 0.6f;
        ps->particle_size = 0.02f;
        ps->display_method = PART_DISPLAY_DOT;
        ps->display_color = PART_COLOR_VELOCITY;
        m = add_module(ps, PK_MOD_GROUND);
        if (m) { m->p[1] = 0.2f; m->p[2] = 0.3f; }
        ps->color[0] = 0.4f, ps->color[1] = 0.65f, ps->color[2] = 1.0f;
        break;
    default: break;
    }
    // Rain and sparks render with their materials (material_presets.h): a raindrop, a spark fading with its age
    if (preset == PART_PRESET_RAIN) material_preset_for_particles(s, system, MATPRESET_RAINDROP);
    if (preset == PART_PRESET_SPARKS) material_preset_for_particles(s, system, MATPRESET_SPARK);
    particles_touch(s, system);
    return added;
}

// ---------------------------------------------------------------------------
// Runtime
// ---------------------------------------------------------------------------

ParticlesRuntime* particles_runtime_get(Scene* s) {
    if (!s->particles_rt) s->particles_rt = calloc(1, sizeof *s->particles_rt);
    return s->particles_rt;
}

static void frames_free(ParticleRuntime* rt) {
    for (int i = 0; i < rt->frame_count; i++) free(rt->frames[i].data);
    free(rt->frames);
    rt->frames = NULL;
    rt->frame_count = rt->frame_cap = 0;
    rt->cache_bytes = 0;
}

static void rt_free(ParticleRuntime* rt) {
    free(rt->pos);
    free(rt->vel);
    free(rt->rot);
    free(rt->ave);
    free(rt->sys);
    free(rt->em_mats);
    frames_free(rt);
    particles_collide_free(rt);
    memset(rt, 0, sizeof *rt);
}

void particles_runtime_free(Scene* s) {
    ParticlesRuntime* r = s->particles_rt;
    if (!r) return;
    for (int i = 0; i < r->count; i++) rt_free(&r->items[i]);
    free(r->items);
    phys_world_free(&r->world);
    free(r);
    s->particles_rt = NULL;
}

static void runtime_remove(Scene* s, uint32_t uid) {
    ParticlesRuntime* r = s->particles_rt;
    if (!r) return;
    for (int i = 0; i < r->count; i++)
        if (r->items[i].uid == uid) {
            rt_free(&r->items[i]);
            r->items[i] = r->items[--r->count];
            return;
        }
}

const ParticleRuntime* particles_runtime_peek(const Scene* s, int system) {
    const ParticlesRuntime* r = s->particles_rt;
    if (!r || system < 0 || system >= s->particles.count) return NULL;
    uint32_t uid = s->particles.systems[system].uid;
    for (int i = 0; i < r->count; i++)
        if (r->items[i].uid == uid) return &r->items[i];
    return NULL;
}

ParticleRuntime* particles_runtime_of(Scene* s, int system) {
    ParticleRuntime* rt = (ParticleRuntime*)particles_runtime_peek(s, system);
    if (rt) return rt;
    ParticlesRuntime* r = particles_runtime_get(s);
    if (!r) return NULL;
    if (r->count == r->cap) {
        int cap = r->cap ? r->cap * 2 : 4;
        ParticleRuntime* ni = realloc(r->items, sizeof *ni * (size_t)cap);
        if (!ni) return NULL;
        r->items = ni;
        r->cap = cap;
    }
    rt = &r->items[r->count++];
    memset(rt, 0, sizeof *rt);
    rt->uid = s->particles.systems[system].uid;
    rt->frame = NO_FRAME;
    rt->gpu_frame = NO_FRAME;
    rt->cache_every = 1;
    return rt;
}

// ---------------------------------------------------------------------------
// Emitter
// ---------------------------------------------------------------------------

mat4 particles_emitter_matrix(const Scene* s, int object, float frame) { return phys_object_matrix_at(s, object, frame); }

// What the emitter's motion and shape come from: its own curves (or its static transform), its parent, its base mesh.
static uint64_t motion_key(const Scene* s, int object, uint64_t h) {
    const Object* o = &s->objects[object];
    bool animated = false;
    for (int l = 0; l < s->layer_count; l++) {
        const Action* a = scene_action_c(s, o->layer_action[l]);
        if (!a) continue;
        for (int c = 0; c < a->curve_count; c++) {
            const FCurve* cu = &a->curves[c];
            if (cu->bone[0] || cu->mute || cu->count == 0) continue;
            animated = true;
            h = fnv(h, &cu->channel, sizeof cu->channel);
            h = fnv(h, cu->keys, sizeof *cu->keys * (size_t)cu->count);
            h = fnv(h, &cu->pre, sizeof cu->pre);
            h = fnv(h, &cu->post, sizeof cu->post);
            h = fnv(h, &cu->noise_strength, sizeof(float) * 3);
        }
        h = fnv(h, &s->layers[l].weight, sizeof s->layers[l].weight);
    }
    h = fnv(h, &animated, sizeof animated);
    h = fnv(h, &o->loc, sizeof o->loc * 3); // loc, rot, scale (static channels)
    h = fnv(h, &o->parent_mat, sizeof o->parent_mat);
    return h;
}

static const Mesh* emitter_mesh(const Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return NULL;
    const Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0 || o->mesh >= s->mesh_cap || !s->meshes[o->mesh].used) return NULL;
    return &s->meshes[o->mesh]; // the base mesh (Blender's default distributes on the original mesh)
}

// The simulation key: everything a frame's state depends on except the world (settings, seeds, emitter)
static uint64_t world_signature(const Scene* s, const ParticleSettings* ps);
static uint64_t sim_key(const Scene* s, int system) {
    const ParticleSystem* sys = &s->particles.systems[system];
    const ParticleSettings* ps = &s->particles.settings[sys->settings];
    ParticleSettings c = *ps;
    // display and render settings don't change the simulation
    memset(c.name, 0, sizeof c.name);
    c.users = 0;
    c.display_method = c.display_color = 0;
    c.display_size = 0.0f;
    c.display_percentage = 0;
    c.show_unborn = c.use_dead = false;
    c.render_type = 0;
    c.material_slot = 0;
    c.instance_object = 0;
    c.use_rotation_instance = c.use_scale_instance = false;
    c.instance_scale = 0.0f;
    c.display_tri_budget = 0.0f;
    bool shapes = c.use_self_collision && c.pcol_shape == PCOL_SHAPE_OBJECT; // the instanced objects are its shapes
    if (!shapes) {
        c.instance_collection = 0;
        c.use_whole_collection = c.use_collection_pick_random = c.use_collection_count = false;
        memset(c.inst_weights, 0, sizeof c.inst_weights);
        c.inst_weight_count = 0;
        c.pcol_object = 0;
        c.pcol_spheres = 0;
    } else {
        c.render_type = ps->render_type;
        c.instance_object = ps->instance_object;
        c.instance_scale = ps->instance_scale;
        c.use_rotation_instance = ps->use_rotation_instance, c.use_scale_instance = ps->use_scale_instance;
    }
    if (!c.use_self_collision) { // the contact settings only matter with the collisions on
        c.pcol_shape = c.pcol_radius_mode = 0;
        c.pcol_radius = c.pcol_radius_factor = c.pcol_restitution = c.pcol_friction = c.pcol_damping = c.pcol_stickiness = 0.0f;
        c.pcol_iterations = 0;
    }
    memset(c.color, 0, sizeof c.color);
    for (int m = 0; m < c.module_count; m++)
        if (c.modules[m].type == PK_MOD_SIZE_LIFE || c.modules[m].type == PK_MOD_COLOR_LIFE) memset(&c.modules[m], 0, sizeof c.modules[m]);
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &c, sizeof c);
    h = fnv(h, &sys->seed, sizeof sys->seed);
    h = fnv(h, &sys->object, sizeof sys->object);
    h = fnv(h, &sys->cache.frame_start, sizeof(int) * 2);
    h = motion_key(s, sys->object, h);
    const Mesh* m = emitter_mesh(s, sys->object);
    if (m) {
        h = fnv(h, &m, sizeof m);
        h = fnv(h, &m->revision, sizeof m->revision);
        h = fnv(h, &m->vert_count, sizeof m->vert_count);
    }
    if (ps->use_self_collision && ps->pcol_shape == PCOL_SHAPE_OBJECT) h ^= particles_collide_key(s, ps) * 31u;
    // the systems it collides with: their simulation (only earlier ones: no cycle)
    for (int k = 0; k < sys->collide_with_count && k < TL_PART_MAX_COLLIDE; k++) {
        int o = particles_find_uid(s, sys->collide_with[k]);
        if (o < 0 || o >= system) continue;
        h = fnv(h, &o, sizeof o);
        uint64_t ok = sim_key(s, o) ^ world_signature(s, &s->particles.settings[s->particles.systems[o].settings]);
        h = fnv(h, &ok, sizeof ok);
    }
    if (ps->boids.goal_object >= 0 && ps->boids.goal_object < s->object_count) h = motion_key(s, ps->boids.goal_object, h);
    if (ps->boids.avoid_object >= 0 && ps->boids.avoid_object < s->object_count) h = motion_key(s, ps->boids.avoid_object, h);
    return h;
}

// The fields and colliders, independent of the frame (their settings, curves or static transforms, their meshes)
static uint64_t world_signature(const Scene* s, const ParticleSettings* ps) {
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &s->gravity, sizeof s->gravity);
    h = fnv(h, &s->use_gravity, sizeof s->use_gravity);
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        bool field = o->field.type != FIELD_NONE && o->visible;
        bool coll = ps->use_collision && o->collision.use && object_has_mesh(o) && o->visible;
        if (!field && !coll) continue;
        h = fnv(h, &i, sizeof i);
        if (field) h = fnv(h, &o->field, sizeof o->field);
        if (coll) {
            h = fnv(h, &o->collision, sizeof o->collision);
            const Mesh* m = &s->meshes[o->mesh];
            h = fnv(h, &m->revision, sizeof m->revision);
        }
        h = motion_key(s, i, h);
    }
    return h;
}

// Emitter geometry (object space) into rt->sys after the header and modules: triangles with corner normals and their
// area CDF, vertices with normals, the volume pool.
static bool build_emitter(ParticleRuntime* rt, const ParticleSettings* ps, const Mesh* m, int base, uint64_t key) {
    int nt = m ? (int)m->tri_count : 0, nv = m ? (int)m->vert_count : 0;
    int nvol = 0;
    if (ps->emit_from == PART_FROM_VOLUME && nt > 0) nvol = ps->count < 65536 ? (ps->count > 0 ? ps->count : 1) : 65536;
    int need = base + nt * 18 + (nt + 1) + nv * 6 + nvol * 3;
    if (need > rt->sys_cap) {
        float* ns = realloc(rt->sys, sizeof *ns * (size_t)need);
        if (!ns) return false;
        rt->sys = ns;
        rt->sys_cap = need;
    }
    rt->sys_count = need;
    float* f = rt->sys;
    int tri_off = base, cdf_off = tri_off + nt * 18, vert_off = cdf_off + nt + 1, vol_off = vert_off + nv * 6;
    double total = 0.0;
    vec3 bmin = v3(1e30f, 1e30f, 1e30f), bmax = v3(-1e30f, -1e30f, -1e30f);
    f[cdf_off] = 0.0f;
    double* acc = nt ? malloc(sizeof *acc * (size_t)nt) : NULL;
    for (int t = 0; t < nt; t++) {
        float* d = f + tri_off + t * 18;
        for (int k = 0; k < 3; k++) {
            const MeshVertex* rv = &m->rverts[m->rindices[t * 3 + k]];
            memcpy(d + k * 3, rv->pos, sizeof(float) * 3);
            memcpy(d + 9 + k * 3, rv->nrm, sizeof(float) * 3);
            bmin = v3_min(bmin, v3(rv->pos[0], rv->pos[1], rv->pos[2]));
            bmax = v3_max(bmax, v3(rv->pos[0], rv->pos[1], rv->pos[2]));
        }
        vec3 e1 = v3(d[3] - d[0], d[4] - d[1], d[5] - d[2]), e2 = v3(d[6] - d[0], d[7] - d[1], d[8] - d[2]);
        total += 0.5 * v3_len(v3_cross(e1, e2));
        if (acc) acc[t] = total;
    }
    for (int t = 0; t < nt; t++) f[cdf_off + 1 + t] = total > 0.0 ? (float)(acc[t] / total) : (float)(t + 1) / (float)nt;
    if (nt) f[cdf_off + nt] = 1.0f;
    free(acc);
    // vertex normals: of any corner of each vertex (rvert i = loop i)
    for (int v = 0; v < nv; v++) {
        float* d = f + vert_off + v * 6;
        d[0] = m->co[v].x;
        d[1] = m->co[v].y;
        d[2] = m->co[v].z;
        d[3] = d[4] = d[5] = 0.0f;
    }
    for (uint32_t fc = 0; m && fc < m->face_count; fc++)
        for (uint32_t k = 0; k < m->face_size[fc]; k++) {
            uint32_t l = m->face_start[fc] + k;
            if (l >= m->rvert_count) continue;
            float* d = f + vert_off + (size_t)m->loops[l] * 6;
            for (int a = 0; a < 3; a++) d[3 + a] += m->rverts[l].nrm[a];
        }
    for (int v = 0; v < nv; v++) {
        float* d = f + vert_off + v * 6;
        vec3 n = v3_norm(v3(d[3], d[4], d[5]));
        d[3] = n.x;
        d[4] = n.y;
        d[5] = n.z;
    }
    // volume pool: random points inside the mesh (rejection by the crossings of a ray along +X)
    if (nvol) {
        uint32_t seed = (uint32_t)ps->seed * 2654435761u + 12345u;
        int got = 0;
        for (int tries = 0; got < nvol && tries < nvol * 64; tries++) {
            float r0 = u32_to_unit(hash_combine(seed, (uint32_t)tries * 3u)), r1 = u32_to_unit(hash_combine(seed, (uint32_t)tries * 3u + 1u));
            float r2 = u32_to_unit(hash_combine(seed, (uint32_t)tries * 3u + 2u));
            vec3 p = v3(bmin.x + (bmax.x - bmin.x) * r0, bmin.y + (bmax.y - bmin.y) * r1, bmin.z + (bmax.z - bmin.z) * r2);
            int crossings = 0;
            for (int t = 0; t < nt; t++) {
                const float* d = f + tri_off + t * 18;
                // ray p + s * (1, 0, 0): the triangle's projection on the YZ plane contains (p.y, p.z)
                float ay = d[1] - p.y, az = d[2] - p.z, by = d[4] - p.y, bz = d[5] - p.z, cy = d[7] - p.y, cz = d[8] - p.z;
                float w0 = by * cz - bz * cy, w1 = cy * az - cz * ay, w2 = ay * bz - az * by;
                if (!((w0 >= 0 && w1 >= 0 && w2 >= 0) || (w0 <= 0 && w1 <= 0 && w2 <= 0))) continue;
                float sum = w0 + w1 + w2;
                if (sum == 0.0f) continue;
                float x = (w0 * d[0] + w1 * d[3] + w2 * d[6]) / sum;
                if (x > p.x) crossings++;
            }
            if (crossings & 1) {
                float* d = f + vol_off + got * 3;
                d[0] = p.x;
                d[1] = p.y;
                d[2] = p.z;
                got++;
            }
        }
        nvol = got;
    }
    rt->sys_count = vol_off + nvol * 3;
    rt->geo_end = rt->sys_count;
    rt->geo_floats = need - base;
    int ints[] = { PKS_EM_TRIS, nt, PKS_EM_TRI_OFF, tri_off, PKS_EM_CDF_OFF, cdf_off, PKS_EM_VERTS, nv, PKS_EM_VERT_OFF, vert_off,
                   PKS_EM_VOL, nvol, PKS_EM_VOL_OFF, vol_off };
    for (int k = 0; k < 14; k += 2) memcpy(&f[ints[k]], &ints[k + 1], sizeof(int));
    rt->emitter_key = key;
    return true;
}

static void put_int(float* f, int i, int v) { memcpy(&f[i], &v, sizeof v); }
static void put_mat(float* f, int off, mat4 m) {
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) f[off + r * 4 + c] = m.m[c * 4 + r];
}

static bool build_extras(Scene* s, int system, ParticleRuntime* rt);
// The header and modules of the system buffer from the settings (the emitter geometry stays when its key is the same).
static bool build_sys(Scene* s, int system, ParticleRuntime* rt) {
    const ParticleSystem* sys = &s->particles.systems[system];
    const ParticleSettings* ps = &s->particles.settings[sys->settings];
    int nmod = 0;
    for (int m = 0; m < ps->module_count; m++)
        if (ps->modules[m].on && ps->modules[m].type != PK_MOD_EXPRESSION) nmod++;
    int base = PKS_HEADER + nmod * PK_MOD_SIZE;
    const Mesh* m = emitter_mesh(s, sys->object);
    uint64_t ekey = 1469598103934665603ull;
    ekey = fnv(ekey, &m, sizeof m);
    if (m) {
        ekey = fnv(ekey, &m->revision, sizeof m->revision);
        ekey = fnv(ekey, &m->vert_count, sizeof m->vert_count);
    }
    ekey = fnv(ekey, &ps->emit_from, sizeof ps->emit_from);
    ekey = fnv(ekey, &ps->count, sizeof ps->count);
    ekey = fnv(ekey, &ps->seed, sizeof ps->seed);
    ekey = fnv(ekey, &base, sizeof base);
    if (!rt->sys || rt->emitter_key != ekey || rt->sys_count < base) {
        if (!build_emitter(rt, ps, m, base, ekey)) return false;
    }
    float* f = rt->sys;
    memset(f, 0, sizeof *f * PKS_HEADER);
    // keep the geometry offsets just written (build_emitter) or from before
    if (rt->emitter_key == ekey) {
        // rebuilt above or unchanged: the offsets are stored after the header reset below
    }
    int flags = (ps->use_emit_random ? PKF_EMIT_RANDOM : 0) | (ps->use_even_distribution ? PKF_EVEN : 0) |
                (ps->use_rotations ? PKF_ROTATIONS : 0) | (ps->use_die_on_collision ? PKF_DIE_ON_COL : 0) |
                (ps->use_size_deflect ? PKF_SIZE_DEFL : 0) | (ps->use_multiply_size_mass ? PKF_SIZE_MASS : 0) |
                (ps->use_collision ? PKF_COLLIDE : 0);
    put_int(f, PKS_COUNT, ps->count);
    put_int(f, PKS_SEED, (int)(hash_u32((uint32_t)ps->seed * 31u + (uint32_t)sys->seed * 7919u + 1u)));
    f[PKS_START] = ps->frame_start;
    f[PKS_END] = ps->frame_end;
    f[PKS_LIFE] = ps->lifetime;
    f[PKS_LIFE_RAND] = ps->lifetime_random;
    put_int(f, PKS_EMIT_FROM, ps->emit_from);
    put_int(f, PKS_DISTR, ps->distribution);
    put_int(f, PKS_FLAGS, flags);
    put_int(f, PKS_PHYS, ps->physics_type);
    f[PKS_NORMAL] = ps->normal_factor;
    f[PKS_TANGENT] = ps->tangent_factor;
    f[PKS_TAN_PHASE] = ps->tangent_phase;
    f[PKS_OBJ_ALIGN] = ps->object_align_factor.x;
    f[PKS_OBJ_ALIGN + 1] = ps->object_align_factor.y;
    f[PKS_OBJ_ALIGN + 2] = ps->object_align_factor.z;
    f[PKS_OBFAC] = ps->object_factor;
    f[PKS_RANDFAC] = ps->factor_random;
    f[PKS_SIZE] = ps->particle_size;
    f[PKS_SIZE_RAND] = ps->size_random;
    f[PKS_MASS] = ps->mass;
    f[PKS_DRAG] = ps->drag_factor;
    f[PKS_BROWN] = ps->brownian_factor;
    f[PKS_DAMP] = ps->damping;
    put_int(f, PKS_INTEGRATOR, ps->integrator);
    f[PKS_TIMESTEP] = ps->timestep;
    vec3 g = s->use_gravity ? v3_scale(s->gravity, ps->weights.gravity) : v3(0, 0, 0);
    f[PKS_GRAVITY] = g.x;
    f[PKS_GRAVITY + 1] = g.y;
    f[PKS_GRAVITY + 2] = g.z;
    f[PKS_WEIGHTS] = ps->weights.all;
    for (int t = 1; t < PK_FIELD_COUNT && t < FIELD_TYPE_MAX; t++) f[PKS_WEIGHTS + t] = ps->weights.type[t];
    put_int(f, PKS_ROT_MODE, ps->rotation_mode);
    f[PKS_ROT_RAND] = ps->rotation_factor_random;
    f[PKS_PHASE] = ps->phase_factor;
    f[PKS_PHASE_RAND] = ps->phase_factor_random;
    put_int(f, PKS_AVE_MODE, ps->angular_velocity_mode);
    f[PKS_AVE_FAC] = ps->angular_velocity_factor;
    f[PKS_CHARGE] = ps->charge;
    put_int(f, PKS_MOD_COUNT, nmod);
    put_int(f, PKS_MOD_OFF, PKS_HEADER);
    for (int mi = 0, k = 0; mi < ps->module_count; mi++) {
        const ParticleModule* md = &ps->modules[mi];
        if (!md->on || md->type == PK_MOD_EXPRESSION) continue;
        float* d = f + PKS_HEADER + k * PK_MOD_SIZE;
        put_int(d, PKM_TYPE, md->type);
        d[1] = 0.0f;
        memcpy(d + PKM_P, md->p, sizeof md->p);
        k++;
    }
    // geometry offsets (build_emitter wrote them into the header we just cleared: write them again)
    {
        const Mesh* mm = m;
        int nt = mm ? (int)mm->tri_count : 0, nv = mm ? (int)mm->vert_count : 0;
        int tri_off = base, cdf_off = tri_off + nt * 18, vert_off = cdf_off + nt + 1, vol_off = vert_off + nv * 6;
        int nvol = (rt->geo_end - vol_off) / 3;
        put_int(f, PKS_EM_TRIS, nt);
        put_int(f, PKS_EM_TRI_OFF, tri_off);
        put_int(f, PKS_EM_CDF_OFF, cdf_off);
        put_int(f, PKS_EM_VERTS, nv);
        put_int(f, PKS_EM_VERT_OFF, vert_off);
        put_int(f, PKS_EM_VOL, nvol > 0 ? nvol : 0);
        put_int(f, PKS_EM_VOL_OFF, vol_off);
        float sz = 0.0f;
        if (mm && nt) sz = 0.5f * v3_len(v3_sub(mm->bmax, mm->bmin));
        f[PKS_EM_SIZE] = sz;
    }
    return build_extras(s, system, rt); // the pick table and the collision data, after the geometry
}


// ---------------------------------------------------------------------------
// Instancing: the objects of a collection, the pick, the instance matrix
// ---------------------------------------------------------------------------

int particles_collection_objects(const Scene* s, const ParticleSettings* ps, int* objs, int* counts, int cap) {
    if (ps->instance_collection < 0 || ps->instance_collection >= s->colls.count) return 0;
    int n = scene_coll_objects(s, ps->instance_collection, true, NULL, 0);
    if (n <= 0) return 0;
    int* all = malloc(sizeof *all * (size_t)n);
    if (!all) return 0;
    scene_coll_objects(s, ps->instance_collection, true, all, n);
    int m = 0;
    for (int i = 0; i < n && m < cap; i++) {
        const Object* o = &s->objects[all[i]];
        if (!object_has_mesh(o)) continue;
        int count = 1;
        if (ps->use_collection_count)
            for (int w = 0; w < ps->inst_weight_count; w++)
                if (ps->inst_weights[w].object == all[i]) count = ps->inst_weights[w].count;
        objs[m] = all[i];
        if (counts) counts[m] = count < 0 ? 0 : count;
        m++;
    }
    free(all);
    return m;
}

int particles_instance_objects(const Scene* s, const ParticleSettings* ps, int* objs, int* counts, int cap) {
    if (ps->render_type == PART_RENDER_COLLECTION) return particles_collection_objects(s, ps, objs, counts, cap);
    int io = ps->instance_object;
    if (ps->render_type != PART_RENDER_OBJECT || io < 0 || io >= s->object_count || !object_has_mesh(&s->objects[io]) || cap < 1)
        return 0;
    objs[0] = io;
    if (counts) counts[0] = 1;
    return 1;
}

mat4 particles_object_part(const Scene* s, const ParticleSettings* ps, int object) {
    mat4 m = object_matrix(&s->objects[object]);
    vec3 t = v3(m.m[12], m.m[13], m.m[14]);
    // Object Rotation / Object Scale (Blender's use_rotation_instance / use_scale_instance): the object's own
    vec3 axes[3];
    float len[3];
    for (int k = 0; k < 3; k++) {
        axes[k] = v3(m.m[k * 4], m.m[k * 4 + 1], m.m[k * 4 + 2]);
        len[k] = v3_len(axes[k]);
    }
    for (int k = 0; k < 3; k++) {
        vec3 a = ps->use_rotation_instance ? (len[k] > 0.0f ? v3_scale(axes[k], 1.0f / len[k]) : axes[k])
                                           : v3(k == 0 ? 1.0f : 0.0f, k == 1 ? 1.0f : 0.0f, k == 2 ? 1.0f : 0.0f);
        a = v3_scale(a, ps->use_scale_instance ? len[k] : 1.0f);
        m.m[k * 4] = a.x, m.m[k * 4 + 1] = a.y, m.m[k * 4 + 2] = a.z;
    }
    // Whole Collection keeps where each object is in the collection (from its instance offset); one object goes to
    // the particle
    if (ps->render_type == PART_RENDER_COLLECTION && ps->use_whole_collection && ps->instance_collection >= 0 &&
        ps->instance_collection < s->colls.count)
        t = v3_sub(t, s->colls.items[ps->instance_collection].instance_offset);
    else
        t = v3(0, 0, 0);
    m.m[12] = t.x, m.m[13] = t.y, m.m[14] = t.z;
    return m;
}

mat4 particles_instance_matrix(mat4 part, vec3 pos, const float* quat, float size) {
    mat4 m = part;
    for (int k = 0; k < 16; k++)
        if (k % 4 != 3) m.m[k] *= size; // the particle size scales the object and its place in the collection
    if (quat) m = mat4_mul(mat4_from_quat(quat), m);
    m.m[12] += pos.x;
    m.m[13] += pos.y;
    m.m[14] += pos.z;
    return m;
}

// The pick table and the collision data after the geometry (the header's PKS_PICK_* and PKS_COL_*).
static bool build_extras(Scene* s, int system, ParticleRuntime* rt) {
    const ParticleSystem* sys = &s->particles.systems[system];
    const ParticleSettings* ps = &s->particles.settings[sys->settings];
    int objs[TL_PART_MAX_PICK], counts[TL_PART_MAX_PICK];
    // the pick of a collection the particles show: rendered, or displayed as objects (Display As: Object)
    bool coll = ps->render_type == PART_RENDER_COLLECTION ||
                (ps->display_method == PART_DISPLAY_OBJECT && ps->render_type != PART_RENDER_OBJECT && ps->instance_collection >= 0);
    int n = coll && !ps->use_whole_collection
                ? particles_collection_objects(s, ps, objs, counts, TL_PART_MAX_PICK)
                : 0;
    int need = rt->geo_end + (n > 1 ? n + 1 : 0) + particles_collide_extra_floats(s, system);
    if (need > rt->sys_cap) {
        float* ns = realloc(rt->sys, sizeof *ns * (size_t)need);
        if (!ns) return false;
        rt->sys = ns;
        rt->sys_cap = need;
    }
    float* f = rt->sys;
    int at = rt->geo_end;
    put_int(f, PKS_PICK_COUNT, n > 1 ? n : (n == 1 ? 1 : 0));
    put_int(f, PKS_PICK_FLAGS, ps->use_collection_pick_random ? PKP_RANDOM : 0);
    put_int(f, PKS_PICK_OFF, at);
    if (n > 1) {
        float acc = 0.0f;
        f[at] = 0.0f;
        for (int k = 0; k < n; k++) f[at + k + 1] = acc += (float)counts[k];
        at += n + 1;
    }
    at = particles_collide_build(s, system, rt, at);
    if (at < 0) return false;
    rt->sys_count = at;
    return true;
}

// Emitter matrices of the cache range (+1 frame on each side), computed once per motion key.
static bool emitter_mats(Scene* s, int system, ParticleRuntime* rt, uint64_t key) {
    const ParticleSystem* sys = &s->particles.systems[system];
    int first = sys->cache.frame_start - 1, count = sys->cache.frame_end - sys->cache.frame_start + 3;
    if (count < 2) count = 2;
    if (rt->em_mats && rt->em_key == key && rt->em_first == first && rt->em_count == count) return true;
    float* m = realloc(rt->em_mats, sizeof *m * 12 * (size_t)count);
    if (!m) return false;
    rt->em_mats = m;
    for (int i = 0; i < count; i++) put_mat(m, i * 12, particles_emitter_matrix(s, sys->object, (float)(first + i)));
    rt->em_first = first;
    rt->em_count = count;
    rt->em_key = key;
    return true;
}

// M0 / M1 of the substep [t0, t1] into the buffer (linear between the frames' matrices)
static void set_step_mats(ParticleRuntime* rt, float t0, float t1) {
    for (int k = 0; k < 2; k++) {
        float t = k ? t1 : t0;
        float x = t - (float)rt->em_first;
        int i = (int)floorf(x);
        if (i < 0) i = 0;
        if (i > rt->em_count - 2) i = rt->em_count - 2;
        float a = x - (float)i;
        if (a < 0.0f) a = 0.0f;
        if (a > 1.0f) a = 1.0f;
        float* dst = rt->sys + (k ? PKS_M1 : PKS_M0);
        const float* m0 = rt->em_mats + i * 12;
        const float* m1 = m0 + 12;
        for (int j = 0; j < 12; j++) dst[j] = m0[j] + (m1[j] - m0[j]) * a;
    }
}

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------

static bool state_alloc(ParticleRuntime* rt, int count, bool rot) {
    if (rt->count != count || (rot && !rt->rot) || (!rot && rt->rot)) {
        free(rt->pos);
        free(rt->vel);
        free(rt->rot);
        free(rt->ave);
        rt->pos = rt->vel = rt->rot = rt->ave = NULL;
        rt->count = 0;
        size_t n = (size_t)(count > 0 ? count : 1) * 4;
        rt->pos = malloc(sizeof(float) * n);
        rt->vel = malloc(sizeof(float) * n);
        if (rot) {
            rt->rot = malloc(sizeof(float) * n);
            rt->ave = malloc(sizeof(float) * n);
        }
        if (!rt->pos || !rt->vel || (rot && (!rt->rot || !rt->ave))) {
            free(rt->pos);
            free(rt->vel);
            free(rt->rot);
            free(rt->ave);
            rt->pos = rt->vel = rt->rot = rt->ave = NULL;
            return false;
        }
        rt->count = count;
    }
    return true;
}

static inline PState load_state(const ParticleRuntime* rt, int p) {
    PState s;
    const float* a = rt->pos + (size_t)p * 4;
    const float* b = rt->vel + (size_t)p * 4;
    s.co = v3(a[0], a[1], a[2]);
    s.die = a[3];
    s.vel = v3(b[0], b[1], b[2]);
    if (rt->rot) {
        const float* q = rt->rot + (size_t)p * 4;
        const float* w = rt->ave + (size_t)p * 4;
        s.qw = q[0];
        s.qv = v3(q[1], q[2], q[3]);
        s.ave = v3(w[0], w[1], w[2]);
    } else {
        s.qw = 1.0f;
        s.qv = v3(0, 0, 0);
        s.ave = v3(0, 0, 0);
    }
    return s;
}

static inline void store_state(ParticleRuntime* rt, int p, PState s, float size) {
    float* a = rt->pos + (size_t)p * 4;
    float* b = rt->vel + (size_t)p * 4;
    a[0] = s.co.x;
    a[1] = s.co.y;
    a[2] = s.co.z;
    a[3] = s.die;
    b[0] = s.vel.x;
    b[1] = s.vel.y;
    b[2] = s.vel.z;
    b[3] = size;
    if (rt->rot) {
        float* q = rt->rot + (size_t)p * 4;
        float* w = rt->ave + (size_t)p * 4;
        q[0] = s.qw;
        q[1] = s.qv.x;
        q[2] = s.qv.y;
        q[3] = s.qv.z;
        w[0] = s.ave.x;
        w[1] = s.ave.y;
        w[2] = s.ave.z;
        w[3] = 0.0f;
    }
}

#define BLOCK 4096

typedef struct ResetJob {
    ParticleRuntime* rt;
    PKGlobals g;
} ResetJob;

static void reset_block(void* arg, int b) {
    ResetJob* j = arg;
    int n = j->rt->count, end = (b + 1) * BLOCK < n ? (b + 1) * BLOCK : n;
    for (int p = b * BLOCK; p < end; p++) store_state(j->rt, p, pk_birth_state(&j->g, p, 1.0f), pk_size(&j->g, p));
}

// The state at the cache's first frame: every particle at its birth spot (emitter at that frame).
static bool state_reset(Scene* s, int system, ParticleRuntime* rt) {
    const ParticleSystem* sys = &s->particles.systems[system];
    const ParticleSettings* ps = &s->particles.settings[sys->settings];
    if (!state_alloc(rt, ps->count, ps->use_rotations)) return false;
    float f0 = (float)sys->cache.frame_start;
    set_step_mats(rt, f0, f0);
    rt->sys[PKS_STEP_SEC] = 0.0f;
    ResetJob j = { rt, { rt->sys, s->particles_rt->world.data } };
    tl_parallel_for((rt->count + BLOCK - 1) / BLOCK, reset_block, &j);
    rt->frame = f0;
    rt->step = 0;
    return true;
}

// --- Boids (CPU): Reynolds' rules over a hashed grid of the living boids --------------------------------------------
typedef struct BoidGrid {
    float cell;
    uint32_t size; // buckets (power of two)
    uint32_t* start; // size + 1
    uint32_t* items;
    int n;
} BoidGrid;

static uint32_t cell_hash(int x, int y, int z, uint32_t mask) {
    return (hash_combine(hash_combine((uint32_t)x, (uint32_t)y), (uint32_t)z)) & mask;
}

static void boid_grid_build(BoidGrid* g, const ParticleRuntime* rt, const int* alive, int n, float cell) {
    g->cell = cell > 1e-4f ? cell : 1.0f;
    g->size = 1;
    while (g->size < (uint32_t)(n * 2 + 1) && g->size < (1u << 24)) g->size <<= 1;
    g->start = calloc((size_t)g->size + 1, sizeof *g->start);
    g->items = malloc(sizeof *g->items * (size_t)(n ? n : 1));
    g->n = n;
    if (!g->start || !g->items) return;
    uint32_t mask = g->size - 1;
    uint32_t* key = malloc(sizeof *key * (size_t)(n ? n : 1));
    if (!key) return;
    for (int i = 0; i < n; i++) {
        const float* p = rt->pos + (size_t)alive[i] * 4;
        key[i] = cell_hash((int)floorf(p[0] / g->cell), (int)floorf(p[1] / g->cell), (int)floorf(p[2] / g->cell), mask);
        g->start[key[i] + 1]++;
    }
    for (uint32_t b = 0; b < g->size; b++) g->start[b + 1] += g->start[b];
    uint32_t* fill = malloc(sizeof *fill * g->size);
    if (fill) {
        memcpy(fill, g->start, sizeof *fill * g->size);
        for (int i = 0; i < n; i++) g->items[fill[key[i]]++] = (uint32_t)alive[i];
        free(fill);
    }
    free(key);
}

typedef struct BoidJob {
    ParticleRuntime* rt;
    const ParticleSettings* ps;
    const int* alive;
    int n;
    BoidGrid grid;
    float* out; // new vel (4 per alive boid)
    float dt;
    vec3 goal, avoid;
    bool has_goal, has_avoid;
    PKGlobals g;
    int step;
} BoidJob;

static void boid_block(void* arg, int b) {
    BoidJob* j = arg;
    const BoidSettings* bs = &j->ps->boids;
    int end = (b + 1) * 256 < j->n ? (b + 1) * 256 : j->n;
    uint32_t mask = j->grid.size - 1;
    for (int i = b * 256; i < end; i++) {
        int p = j->alive[i];
        const float* pp = j->rt->pos + (size_t)p * 4;
        const float* pv = j->rt->vel + (size_t)p * 4;
        vec3 P = v3(pp[0], pp[1], pp[2]), V = v3(pv[0], pv[1], pv[2]);
        vec3 sep = v3(0, 0, 0), align = v3(0, 0, 0), center = v3(0, 0, 0);
        int neighbors = 0;
        float range = bs->range > 1e-4f ? bs->range : 1.0f;
        float space = bs->air_personal_space * j->ps->particle_size * 2.0f + 1e-4f;
        int cx = (int)floorf(P.x / j->grid.cell), cy = (int)floorf(P.y / j->grid.cell), cz = (int)floorf(P.z / j->grid.cell);
        int limit = (int)bs->max_neighbors > 0 ? (int)bs->max_neighbors : 16;
        for (int dz = -1; dz <= 1 && neighbors < limit; dz++)
            for (int dy = -1; dy <= 1 && neighbors < limit; dy++)
                for (int dx = -1; dx <= 1 && neighbors < limit; dx++) {
                    uint32_t h = cell_hash(cx + dx, cy + dy, cz + dz, mask);
                    for (uint32_t k = j->grid.start[h]; k < j->grid.start[h + 1] && neighbors < limit; k++) {
                        int q = (int)j->grid.items[k];
                        if (q == p) continue;
                        const float* qp = j->rt->pos + (size_t)q * 4;
                        vec3 d = v3_sub(P, v3(qp[0], qp[1], qp[2]));
                        float dl = v3_len(d);
                        if (dl > range || dl <= 0.0f) continue;
                        const float* qv = j->rt->vel + (size_t)q * 4;
                        align = v3_add(align, v3(qv[0], qv[1], qv[2]));
                        center = v3_add(center, v3(qp[0], qp[1], qp[2]));
                        float push = dl < space * 4.0f ? 1.0f / fmaxf(dl, space) : 0.0f;
                        sep = v3_add(sep, v3_scale(d, push / dl));
                        neighbors++;
                    }
                }
        vec3 acc = v3(0, 0, 0);
        if (neighbors) {
            acc = v3_add(acc, v3_scale(sep, bs->separate));
            align = v3_scale(align, 1.0f / (float)neighbors);
            acc = v3_add(acc, v3_scale(v3_sub(align, V), bs->flock));
            center = v3_scale(center, 1.0f / (float)neighbors);
            acc = v3_add(acc, v3_scale(v3_sub(center, P), bs->cohesion));
        }
        if (j->has_goal) acc = v3_add(acc, v3_scale(v3_norm(v3_sub(j->goal, P)), bs->goal * bs->air_speed_max));
        if (j->has_avoid) {
            vec3 d = v3_sub(P, j->avoid);
            float dl = v3_len(d);
            if (dl < range * 4.0f && dl > 0.0f) acc = v3_add(acc, v3_scale(d, bs->avoid * bs->air_speed_max / (dl * dl)));
        }
        if (bs->level != 0.0f) acc.z -= V.z * bs->level;
        // avoid collision: look ahead along the velocity
        if (bs->avoid_collision != 0.0f && j->g.world && pkw_int(&j->g, PKW_NODE_COUNT) > 0) {
            vec3 ahead = v3_add(P, v3_scale(V, 0.5f));
            PKHit h = pk_collide_segment(&j->g, P, ahead, j->ps->particle_size, -1);
            if (h.hit) acc = v3_add(acc, v3_scale(h.n, bs->avoid_collision * bs->air_speed_max * (1.0f - h.t)));
        }
        // the acceleration is limited (air_acc_max of the max speed per second), as Blender's boids
        float amax = bs->air_acc_max * bs->air_speed_max;
        float al = v3_len(acc);
        if (al > amax && al > 0.0f) acc = v3_scale(acc, amax / al);
        vec3 nv = v3_add(V, v3_scale(acc, j->dt));
        // a still boid picks the emitter's random direction to start flying
        if (v3_len(nv) < 1e-4f) {
            nv = v3(2.0f * (pk_rand(1234u, p, 1) - 0.5f), 2.0f * (pk_rand(1234u, p, 2) - 0.5f), 2.0f * (pk_rand(1234u, p, 3) - 0.5f));
            nv = v3_scale(v3_norm(nv), fmaxf(bs->air_speed_min, bs->air_speed_max * 0.3f));
        }
        float vl = v3_len(nv);
        if (vl > bs->air_speed_max) nv = v3_scale(nv, bs->air_speed_max / vl);
        if (vl < bs->air_speed_min && vl > 0.0f) nv = v3_scale(nv, bs->air_speed_min / vl);
        j->out[(size_t)i * 4] = nv.x;
        j->out[(size_t)i * 4 + 1] = nv.y;
        j->out[(size_t)i * 4 + 2] = nv.z;
    }
}

static void boids_step(Scene* s, int system, ParticleRuntime* rt, float t0, float t1, PKGlobals g) {
    const ParticleSystem* sys = &s->particles.systems[system];
    const ParticleSettings* ps = &s->particles.settings[sys->settings];
    int* alive = malloc(sizeof *alive * (size_t)(rt->count ? rt->count : 1));
    if (!alive) return;
    int n = 0;
    for (int p = 0; p < rt->count; p++) {
        float birth = pk_birth_time(&g, p), die = rt->pos[(size_t)p * 4 + 3];
        if (birth <= t1 && die > t0) alive[n++] = p;
    }
    BoidJob j = { 0 };
    j.rt = rt;
    j.ps = ps;
    j.alive = alive;
    j.n = n;
    j.dt = (t1 - t0) * ps->timestep;
    j.g = g;
    j.step = rt->step;
    if (ps->boids.goal_object >= 0 && ps->boids.goal_object < s->object_count) {
        mat4 m = particles_emitter_matrix(s, ps->boids.goal_object, t1);
        j.goal = v3(m.m[12], m.m[13], m.m[14]);
        j.has_goal = true;
    }
    if (ps->boids.avoid_object >= 0 && ps->boids.avoid_object < s->object_count) {
        mat4 m = particles_emitter_matrix(s, ps->boids.avoid_object, t1);
        j.avoid = v3(m.m[12], m.m[13], m.m[14]);
        j.has_avoid = true;
    }
    boid_grid_build(&j.grid, rt, alive, n, fmaxf(ps->boids.range, 0.05f));
    j.out = malloc(sizeof *j.out * 4 * (size_t)(n ? n : 1));
    if (j.grid.start && j.grid.items && j.out) {
        tl_parallel_for((n + 255) / 256, boid_block, &j);
        for (int i = 0; i < n; i++) {
            int p = alive[i];
            float* pp = rt->pos + (size_t)p * 4;
            float* pv = rt->vel + (size_t)p * 4;
            PState s0 = load_state(rt, p);
            float birth = pk_birth_time(&g, p);
            float ts = birth > t0 ? birth : t0, te = pp[3] < t1 ? pp[3] : t1;
            float dt = (te - ts) * ps->timestep;
            if (dt <= 0.0f) continue;
            vec3 nv = v3(j.out[(size_t)i * 4], j.out[(size_t)i * 4 + 1], j.out[(size_t)i * 4 + 2]);
            pv[0] = nv.x;
            pv[1] = nv.y;
            pv[2] = nv.z;
            pp[0] += nv.x * dt;
            pp[1] += nv.y * dt;
            pp[2] += nv.z * dt;
            if (ps->use_collision) {
                PState s1 = load_state(rt, p);
                s1 = pk_collide(&g, p, s0, s1, ts, te, pk_size(&g, p), rt->step);
                store_state(rt, p, s1, pv[3]);
            }
            if (rt->rot && v3_len(nv) > 1e-6f) { // boids face where they fly
                PQuat q = pq_track_x(nv);
                rt->rot[(size_t)p * 4] = q.w;
                rt->rot[(size_t)p * 4 + 1] = q.v.x;
                rt->rot[(size_t)p * 4 + 2] = q.v.y;
                rt->rot[(size_t)p * 4 + 3] = q.v.z;
            }
        }
    }
    free(j.grid.start);
    free(j.grid.items);
    free(j.out);
    free(alive);
}

// --- The expression module (Houdini's POP Wrangle, CPU): "name = expr" statements separated by ';' or new lines ---
static const char* const EXPR_VARS[] = { "px", "py", "pz", "vx", "vy", "vz", "age", "life", "size", "id", "t", "rand" };
#define EXPR_VAR_COUNT 12
#define EXPR_MAX_STMT 8

typedef struct ExprProgram {
    int count;
    int target[EXPR_MAX_STMT]; // EXPR_VARS index (px..vz, size)
    DriverExpr code[EXPR_MAX_STMT];
} ExprProgram;

static bool expr_compile(const char* text, ExprProgram* out, char* err, int cap) {
    memset(out, 0, sizeof *out);
    const char* q = text;
    int col = 1;
    while (q && *q) {
        const char* end = q + strcspn(q, ";\n");
        char stmt[TL_PART_EXPR_LEN];
        size_t len = (size_t)(end - q);
        if (len >= sizeof stmt) len = sizeof stmt - 1;
        memcpy(stmt, q, len);
        stmt[len] = 0;
        char* s = stmt;
        while (*s == ' ' || *s == '\t' || *s == '\r') s++;
        if (*s) {
            char* eq = strchr(s, '=');
            if (!eq || eq[1] == '=' || out->count >= EXPR_MAX_STMT) {
                if (err) snprintf(err, (size_t)cap, TR("Expressão: esperado \"nome = valor\" (coluna %d)"), col);
                return false;
            }
            *eq = 0;
            char name[16];
            if (sscanf(s, "%15s", name) != 1) return false;
            int target = -1;
            for (int k = 0; k < 9; k++)
                if (strcmp(name, EXPR_VARS[k]) == 0) target = k;
            if (target < 0 || target == 6 || target == 7) {
                if (err) snprintf(err, (size_t)cap, TR("Expressão: \"%s\" não pode ser escrito (px py pz vx vy vz size)"), name);
                return false;
            }
            char sub[160];
            if (!driver_expr_compile(eq + 1, EXPR_VARS, EXPR_VAR_COUNT, &out->code[out->count], sub, sizeof sub)) {
                if (err) snprintf(err, (size_t)cap, "%s", sub);
                return false;
            }
            out->target[out->count++] = target;
        }
        col += (int)(end - q) + 1;
        q = *end ? end + 1 : end;
    }
    return true;
}

bool particles_expression_check(const char* text, char* err, int cap) {
    ExprProgram prog;
    if (err && cap > 0) err[0] = 0;
    return expr_compile(text, &prog, err, cap);
}

typedef struct ExprJob {
    ParticleRuntime* rt;
    const ExprProgram* prog;
    PKGlobals g;
    float t1;
    kuint seed;
} ExprJob;

static void expr_block(void* arg, int b) {
    ExprJob* j = arg;
    int n = j->rt->count, end = (b + 1) * BLOCK < n ? (b + 1) * BLOCK : n;
    for (int p = b * BLOCK; p < end; p++) {
        float* pp = j->rt->pos + (size_t)p * 4;
        float* pv = j->rt->vel + (size_t)p * 4;
        float birth = pk_birth_time(&j->g, p);
        if (birth > j->t1 || pp[3] <= j->t1) continue;
        float life = pk_lifetime(&j->g, p);
        float v[EXPR_VAR_COUNT] = { pp[0], pp[1], pp[2], pv[0], pv[1], pv[2], j->t1 - birth, life, pv[3], (float)p, j->t1,
                                    pk_rand(j->seed, p, 99) };
        for (int k = 0; k < j->prog->count; k++) {
            bool ok = true;
            float r = driver_expr_eval(&j->prog->code[k], v, j->t1, &ok);
            if (ok) v[j->prog->target[k]] = r;
        }
        pp[0] = v[0];
        pp[1] = v[1];
        pp[2] = v[2];
        pv[0] = v[3];
        pv[1] = v[4];
        pv[2] = v[5];
        pv[3] = v[8];
    }
}

// --- One frame forward ---------------------------------------------------------------------------------------------
typedef struct StepJob {
    ParticleRuntime* rt;
    PKGlobals g;
    float t0, t1;
    int step;
    int hi;  // particles above it are unborn at t1 (skipped)
} StepJob;

static void step_block(void* arg, int b) {
    StepJob* j = arg;
    int end = (b + 1) * BLOCK < j->hi ? (b + 1) * BLOCK : j->hi;
    for (int p = b * BLOCK; p < end; p++) {
        PState s = load_state(j->rt, p);
        if (s.die <= j->t0 && pk_birth_time(&j->g, p) <= j->t0) continue; // dead before the step
        s = pk_step(&j->g, p, s, j->t0, j->t1, j->step);
        store_state(j->rt, p, s, pk_size(&j->g, p));
    }
}

// Particles born at or before frame t: 0..born-1 (birth grows with the index).
int particles_born_count(const ParticleSettings* ps, float t) {
    if (ps->count <= 0) return 0;
    if (t < ps->frame_start) return 0;
    float span = ps->frame_end - ps->frame_start;
    if (span <= 0.0f) return ps->count;
    double x = ((double)t - ps->frame_start) / span * ps->count;
    int n = (int)floor(x) + 2; // +2: float rounding of the births near t (the kernel checks each one)
    return n < ps->count ? n : ps->count;
}

static bool world_for(Scene* s, const ParticleSettings* ps, float frame) {
    ParticlesRuntime* r = particles_runtime_get(s);
    if (!r) return false;
    // fields and colliders at the frame: their own animation evaluated there (anim_target_values), the scene as is
    int what = PHYS_WORLD_FIELDS | (ps->use_collision ? PHYS_WORLD_COLLIDERS : 0);
    return phys_world_build_at(&r->world, s, frame, what);
}

// The particles of the systems this one collides with (earlier in the list), at frame: 4 floats each (position, the
// collision radius). Their runtimes may move: called before taking this system's.
static float* obstacles_at(Scene* s, int system, float frame, int* n) {
    *n = 0;
    const ParticleSystem* sys = &s->particles.systems[system];
    int idx[TL_PART_MAX_COLLIDE], ni = 0;
    for (int k = 0; k < sys->collide_with_count && k < TL_PART_MAX_COLLIDE; k++) {
        int o = particles_find_uid(s, sys->collide_with[k]);
        if (o >= 0 && o < system) idx[ni++] = o;
    }
    if (!ni) return NULL;
    int total = 0;
    for (int k = 0; k < ni; k++)
        if (particles_state_at(s, idx[k], frame)) {
            const ParticleRuntime* r = particles_runtime_peek(s, idx[k]);
            if (r && r->pos) total += r->count;
        }
    float* out = total ? malloc(sizeof *out * 4 * (size_t)total) : NULL;
    if (!out) return NULL;
    for (int k = 0; k < ni; k++) {
        const ParticleRuntime* r = particles_runtime_peek(s, idx[k]);
        const ParticleSettings* ops = &s->particles.settings[s->particles.systems[idx[k]].settings];
        if (!r || !r->pos || r->frame != floorf(frame)) continue;
        PKGlobals g = { r->sys, NULL };
        float custom = ops->pcol_radius_mode == PCOL_RADIUS_CUSTOM ? fmaxf(ops->pcol_radius, 1e-5f) : 0.0f;
        for (int p = 0; p < r->count; p++) {
            const float* pp = r->pos + (size_t)p * 4;
            if (pk_birth_time(&g, p) > r->frame || pp[3] <= r->frame) continue;
            float* d = out + (size_t)*n * 4;
            d[0] = pp[0], d[1] = pp[1], d[2] = pp[2];
            d[3] = custom > 0.0f ? custom : r->vel[(size_t)p * 4 + 3] * ops->pcol_radius_factor;
            (*n)++;
        }
    }
    return out;
}

bool particles_step_frame(Scene* s, int system) {
    // the other systems' particles first (their runtimes may move the array this system's lives in)
    int nobst = 0;
    float* obst = NULL;
    if (system >= 0 && system < s->particles.count && s->particles.systems[system].collide_with_count > 0) {
        const ParticleRuntime* r0 = particles_runtime_peek(s, system);
        if (r0 && r0->frame != NO_FRAME) obst = obstacles_at(s, system, r0->frame + 1.0f, &nobst);
    }
    ParticleRuntime* rt = particles_runtime_of(s, system);
    const ParticleSystem* sys = &s->particles.systems[system];
    const ParticleSettings* ps = &s->particles.settings[sys->settings];
    if (!rt || !rt->pos || rt->frame == NO_FRAME) {
        free(obst);
        return false;
    }
    double t_start = tl_time_seconds();
    float f = rt->frame;
    int sub = ps->subframes > 0 ? ps->subframes + 1 : 1;
    ExprProgram prog;
    bool expr = false;
    for (int m = 0; m < ps->module_count; m++)
        if (ps->modules[m].on && ps->modules[m].type == PK_MOD_EXPRESSION) expr = true;
    if (expr && ps->expression[0]) expr = expr_compile(ps->expression, &prog, NULL, 0);
    else expr = false;
    for (int k = 0; k < sub; k++) {
        float t0 = f + (float)k / (float)sub, t1 = f + (float)(k + 1) / (float)sub;
        if (!world_for(s, ps, t1)) {
            free(obst);
            return false;
        }
        set_step_mats(rt, t0, t1);
        rt->sys[PKS_STEP_SEC] = (t1 - t0) * ps->timestep;
        put_int(rt->sys, PKS_STEP_INDEX, rt->step);
        StepJob j = { rt, { rt->sys, s->particles_rt->world.data }, t0, t1, rt->step, particles_born_count(ps, t1) };
        if (j.hi > rt->count) j.hi = rt->count;
        tl_parallel_for((j.hi + BLOCK - 1) / BLOCK, step_block, &j);
        if (ps->physics_type == PART_PHYS_BOIDS) boids_step(s, system, rt, t0, t1, j.g);
        if (expr) {
            ExprJob ej = { rt, &prog, j.g, t1, (kuint)ps->seed };
            tl_parallel_for((rt->count + BLOCK - 1) / BLOCK, expr_block, &ej);
        }
        if (ps->use_self_collision || nobst) particles_collide_substep(s, system, rt, t0, t1, obst, nobst);
        rt->step++;
    }
    rt->frame = f + 1.0f;
    rt->sim_ms = (tl_time_seconds() - t_start) * 1000.0;
    rt->gpu_serial++;
    free(obst);
    return true;
}

// ---------------------------------------------------------------------------
// Cache
// ---------------------------------------------------------------------------

static int frame_stride(const ParticleRuntime* rt) { return rt->rot ? PART_FLOATS_ROT : PART_FLOATS; }

static ParticleFrame* cache_find(ParticleRuntime* rt, int frame) {
    for (int i = 0; i < rt->frame_count; i++)
        if (rt->frames[i].frame == frame) return &rt->frames[i];
    return NULL;
}

static void cache_range(const ParticleSettings* ps, const ParticleRuntime* rt, float t, int* lo, int* hi) {
    int h = ps->show_unborn ? rt->count : particles_born_count(ps, t);
    if (h > rt->count) h = rt->count;
    int l = 0;
    if (!ps->use_dead) {
        // the first particle still alive (lifetimes vary: scan up to the born ones)
        while (l < h && rt->pos[(size_t)l * 4 + 3] <= t) l++;
    }
    *lo = l;
    *hi = h;
}

typedef struct StoreJob {
    const ParticleRuntime* rt;
    float* d;
    int lo, n, stride;
} StoreJob;

static void store_block(void* arg, int b) {
    StoreJob* j = arg;
    int end = (b + 1) * BLOCK < j->n ? (b + 1) * BLOCK : j->n;
    for (int i = b * BLOCK; i < end; i++) {
        size_t p = (size_t)j->lo + (size_t)i;
        float* o = j->d + (size_t)i * (size_t)j->stride;
        memcpy(o, j->rt->pos + p * 4, sizeof(float) * 4);
        memcpy(o + 4, j->rt->vel + p * 4, sizeof(float) * 4);
        if (j->rt->rot) {
            memcpy(o + 8, j->rt->rot + p * 4, sizeof(float) * 4);
            memcpy(o + 12, j->rt->ave + p * 4, sizeof(float) * 4);
        }
    }
}

static bool cache_store(ParticleRuntime* rt, const ParticleSettings* ps, int frame) {
    if (cache_find(rt, frame)) return true;
    int lo, hi;
    cache_range(ps, rt, (float)frame, &lo, &hi);
    int stride = frame_stride(rt);
    size_t n = (size_t)(hi > lo ? hi - lo : 0);
    float* d = malloc(sizeof *d * (n ? n : 1) * (size_t)stride);
    if (!d) return false;
    StoreJob sj = { rt, d, lo, (int)n, stride };
    tl_parallel_for(((int)n + BLOCK - 1) / BLOCK, store_block, &sj);
    if (rt->frame_count == rt->frame_cap) {
        int cap = rt->frame_cap ? rt->frame_cap * 2 : 16;
        ParticleFrame* nf = realloc(rt->frames, sizeof *nf * (size_t)cap);
        if (!nf) {
            free(d);
            return false;
        }
        rt->frames = nf;
        rt->frame_cap = cap;
    }
    ParticleFrame* fr = &rt->frames[rt->frame_count++];
    fr->frame = frame;
    fr->lo = lo;
    fr->hi = hi;
    fr->data = d;
    fr->on_disk = false;
    rt->cache_bytes += sizeof *d * n * (size_t)stride;
    return true;
}

typedef struct RestoreJob {
    ParticleRuntime* rt;
    const ParticleFrame* fr;
    PKGlobals g;
    float t;
    int stride;
} RestoreJob;

static void restore_block(void* arg, int b) {
    RestoreJob* j = arg;
    int n = j->rt->count, end = (b + 1) * BLOCK < n ? (b + 1) * BLOCK : n;
    for (int p = b * BLOCK; p < end; p++) {
        if (p >= j->fr->lo && p < j->fr->hi) {
            const float* o = j->fr->data + (size_t)(p - j->fr->lo) * (size_t)j->stride;
            memcpy(j->rt->pos + (size_t)p * 4, o, sizeof(float) * 4);
            memcpy(j->rt->vel + (size_t)p * 4, o + 4, sizeof(float) * 4);
            if (j->rt->rot) {
                memcpy(j->rt->rot + (size_t)p * 4, o + 8, sizeof(float) * 4);
                memcpy(j->rt->ave + (size_t)p * 4, o + 12, sizeof(float) * 4);
            }
        } else if (p < j->fr->lo) {
            j->rt->pos[(size_t)p * 4 + 3] = fminf(pk_birth_time(&j->g, p), j->t); // dead
        } else {
            // unborn: its birth state when it gets born (pk_step), its own death time meanwhile
            j->rt->pos[(size_t)p * 4 + 3] = pk_birth_time(&j->g, p) + pk_lifetime(&j->g, p);
        }
    }
}

static bool disk_read_frame(ParticleRuntime* rt, ParticleFrame* fr, const char* dir, const char* name, int stride);
static void disk_cache_attach(Scene* s, int system, ParticleRuntime* rt);

static bool cache_restore(Scene* s, int system, ParticleRuntime* rt, ParticleFrame* fr) {
    const ParticleSystem* sys = &s->particles.systems[system];
    const ParticleSettings* ps = &s->particles.settings[sys->settings];
    if (!state_alloc(rt, ps->count, ps->use_rotations)) return false;
    bool loaded_now = false;
    if (fr->on_disk && !fr->data) {
        char dir[1024];
        particles_cache_dir(s, system, NULL, dir, sizeof dir);
        if (!disk_read_frame(rt, fr, dir, sys->name, frame_stride(rt))) return false;
        loaded_now = true;
    }
    RestoreJob j = { rt, fr, { rt->sys, s->particles_rt ? s->particles_rt->world.data : NULL }, (float)fr->frame, frame_stride(rt) };
    tl_parallel_for((rt->count + BLOCK - 1) / BLOCK, restore_block, &j);
    if (loaded_now) { // disk frames are read again each time (they can be huge)
        free(fr->data);
        fr->data = NULL;
    }
    rt->frame = (float)fr->frame;
    rt->step = (fr->frame - sys->cache.frame_start) * (ps->subframes > 0 ? ps->subframes + 1 : 1);
    rt->gpu_serial++;
    return true;
}

void particles_cache_clear(Scene* s, int system) {
    ParticleRuntime* rt = (ParticleRuntime*)particles_runtime_peek(s, system);
    if (!rt) return;
    if (s->particles.systems[system].cache.baked) return;
    frames_free(rt);
    rt->frame = NO_FRAME;
    rt->cache_every = 1;
    rt->outdated = true;
}

// Thin the cache to the budget: keep every 2nd checkpoint until it fits.
static void cache_budget(ParticleRuntime* rt, const ParticleSystem* sys) {
    if (rt->baking) return; // a bake keeps every frame
    size_t budget = (size_t)(sys->cache.budget_mb > 0 ? sys->cache.budget_mb : 512) * 1024u * 1024u;
    while (rt->cache_bytes > budget && rt->cache_every < 1 << 16) {
        rt->cache_every *= 2;
        int w = 0;
        rt->cache_bytes = 0;
        int stride = frame_stride(rt);
        for (int i = 0; i < rt->frame_count; i++) {
            ParticleFrame* fr = &rt->frames[i];
            if ((fr->frame - sys->cache.frame_start) % rt->cache_every != 0) {
                free(fr->data);
                continue;
            }
            rt->cache_bytes += sizeof(float) * (size_t)(fr->hi - fr->lo) * (size_t)stride;
            rt->frames[w++] = *fr;
        }
        rt->frame_count = w;
    }
}

typedef struct CountJob {
    const ParticleRuntime* rt;
    PKGlobals g;
    int hi;
    int* counts;
} CountJob;

static void count_block(void* arg, int b) {
    CountJob* j = arg;
    int end = (b + 1) * BLOCK < j->hi ? (b + 1) * BLOCK : j->hi, n = 0;
    for (int p = b * BLOCK; p < end; p++)
        if (pk_birth_time(&j->g, p) <= j->rt->frame && j->rt->pos[(size_t)p * 4 + 3] > j->rt->frame) n++;
    j->counts[b] = n;
}

static int alive_at(const ParticleSettings* ps, const ParticleRuntime* rt, PKGlobals g) {
    int hi = particles_born_count(ps, rt->frame);
    if (hi > rt->count) hi = rt->count;
    int blocks = (hi + BLOCK - 1) / BLOCK;
    int* counts = calloc((size_t)(blocks ? blocks : 1), sizeof *counts);
    if (!counts) return 0;
    CountJob j = { rt, g, hi, counts };
    tl_parallel_for(blocks, count_block, &j);
    int n = 0;
    for (int b = 0; b < blocks; b++) n += counts[b];
    free(counts);
    return n;
}

// Validity: the key of the settings and emitter, and the world's signature; outdated caches are cleared.
static bool runtime_check(Scene* s, int system, ParticleRuntime* rt) {
    const ParticleSystem* sys = &s->particles.systems[system];
    const ParticleSettings* ps = &s->particles.settings[sys->settings];
    uint64_t key = sim_key(s, system), wkey = world_signature(s, ps);
    if (sys->cache.baked) {
        disk_cache_attach(s, system, rt);
        rt->key = key;
        rt->world_key = wkey;
    } else if (rt->key != key || rt->world_key != wkey) {
        frames_free(rt);
        rt->frame = NO_FRAME;
        rt->cache_every = 1;
        rt->key = key;
        rt->world_key = wkey;
        rt->outdated = true;
    }
    if (!build_sys(s, system, rt)) return false;
    uint64_t mk = motion_key(s, sys->object, 1469598103934665603ull);
    return emitter_mats(s, system, rt, mk);
}

bool particles_prepare(Scene* s, int system, float frame) {
    if (system < 0 || system >= s->particles.count) return false;
    ParticleRuntime* rt = particles_runtime_of(s, system);
    if (!rt || !runtime_check(s, system, rt)) return false;
    const ParticleSettings* ps = &s->particles.settings[s->particles.systems[system].settings];
    return world_for(s, ps, frame);
}

bool particles_state_at(Scene* s, int system, float frame) {
    if (system < 0 || system >= s->particles.count) return false;
    const ParticleSystem* sys = &s->particles.systems[system];
    const ParticleSettings* ps = &s->particles.settings[sys->settings];
    ParticleRuntime* rt = particles_runtime_of(s, system);
    if (!rt) return false;
    // a system the viewport runs on the GPU: its state read back from there (far faster than simulating it here)
    ParticlesRuntime* pr = s->particles_rt;
    if (pr && pr->gpu_sync && sys->use_gpu && !sys->cache.baked && particles_gpu_capable(ps) && sys->collide_with_count == 0 &&
        !(rt->pos && rt->frame == floorf(frame) && rt->key == sim_key(s, system)) && pr->gpu_sync(pr->gpu_user, s, system, frame))
        return true;
    rt->error[0] = 0;
    if (!runtime_check(s, system, rt)) {
        snprintf(rt->error, sizeof rt->error, "%s", TR("Memória insuficiente"));
        return false;
    }
    if (!world_for(s, ps, (float)sys->cache.frame_start)) return false;
    int f = (int)floorf(frame);
    if (f < sys->cache.frame_start) f = sys->cache.frame_start;
    if (f > sys->cache.frame_end) f = sys->cache.frame_end;
    if (rt->frame == (float)f && rt->pos) return true; // alive was counted when the state changed
    ParticleFrame* exact = cache_find(rt, f);
    if (exact) {
        if (!cache_restore(s, system, rt, exact)) return false;
    } else if (sys->cache.baked) {
        return false; // a baked system shows only its frames
    } else {
        // the latest stored frame before f, or the current state when it is closer
        int best = -1;
        for (int i = 0; i < rt->frame_count; i++)
            if (rt->frames[i].frame < f && (best < 0 || rt->frames[i].frame > rt->frames[best].frame)) best = i;
        bool from_current = rt->pos && rt->frame != NO_FRAME && rt->frame < (float)f &&
                            (best < 0 || rt->frame >= (float)rt->frames[best].frame);
        if (!from_current) {
            if (best >= 0) {
                if (!cache_restore(s, system, rt, &rt->frames[best])) return false;
            } else {
                if (!state_reset(s, system, rt)) return false;
                if (!cache_store(rt, ps, sys->cache.frame_start)) return false;
            }
        }
        while (rt->frame < (float)f) {
            if (!particles_step_frame(s, system)) return false;
            int fr = (int)rt->frame;
            if ((fr - sys->cache.frame_start) % rt->cache_every == 0) {
                cache_store(rt, ps, fr);
                cache_budget(rt, sys);
            }
        }
    }
    PKGlobals g = { rt->sys, s->particles_rt->world.data };
    rt->alive = alive_at(ps, rt, g);
    return true;
}

void particles_evaluate(Scene* s) {
    ParticlesRuntime* r = s->particles_rt;
    // runtimes of systems that are gone (removed, undone)
    for (int k = 0; r && k < r->count;) {
        if (particles_find_uid(s, r->items[k].uid) >= 0) {
            k++;
            continue;
        }
        rt_free(&r->items[k]);
        r->items[k] = r->items[--r->count];
    }
    if (s->particles.count == 0) return;
    r = particles_runtime_get(s);
    if (!r) return;
    for (int i = 0; i < s->particles.count; i++) {
        const ParticleSystem* sys = &s->particles.systems[i];
        if (sys->settings < 0 || sys->settings >= s->particles.settings_cap) continue;
        ParticleRuntime* rt = particles_runtime_of(s, i);
        if (!rt) continue;
        // The GPU path (the viewport, particles_gpu.c) steps the systems it can; the CPU stays where it is.
        const ParticleSettings* ps = &s->particles.settings[sys->settings];
        if (r->gpu && sys->use_gpu && !sys->cache.baked && particles_gpu_capable(ps) && sys->collide_with_count == 0 && sys->show_viewport &&
            ps->display_method != PART_DISPLAY_NONE) {
            runtime_check(s, i, rt);
            continue;
        }
        if (!sys->show_viewport && !sys->show_render) continue;
        particles_state_at(s, i, (float)s->frame_current);
    }
}

// ---------------------------------------------------------------------------
// Bake (memory or disk)
// ---------------------------------------------------------------------------

static char g_file_path[1024];

void particles_set_file_path(const char* path) { snprintf(g_file_path, sizeof g_file_path, "%s", path ? path : ""); }

void particles_cache_dir(const Scene* s, int system, const char* file_path, char* out, int cap) {
    const ParticleSystem* sys = &s->particles.systems[system];
    if (sys->cache.path[0]) {
        snprintf(out, (size_t)cap, "%s", sys->cache.path);
        return;
    }
    const char* fp = file_path ? file_path : g_file_path;
    if (fp && fp[0]) {
        char base[1024];
        snprintf(base, sizeof base, "%s", fp);
        char* dot = strrchr(base, '.');
        char* slash = strrchr(base, '\\');
        char* slash2 = strrchr(base, '/');
        if (slash2 > slash) slash = slash2;
        if (dot && (!slash || dot > slash)) *dot = 0;
        snprintf(out, (size_t)cap, "%s_particles", base);
    } else {
        char cfg[1024];
        if (tl_config_dir(cfg, sizeof cfg)) snprintf(out, (size_t)cap, "%s\\particles", cfg);
        else snprintf(out, (size_t)cap, "particles");
    }
}

static void frame_file(char* out, int cap, const char* dir, const char* name, int frame) {
    snprintf(out, (size_t)cap, "%s/%s_%06d.tlpc", dir, name, frame);
}

static bool disk_write_frame(const ParticleFrame* fr, const char* dir, const char* name, int stride) {
    char path[1300];
    frame_file(path, sizeof path, dir, name, fr->frame);
    FILE* f = tl_fopen(path, "wb");
    if (!f) return false;
    int head[4] = { 0x43504c54 /* TLPC */, fr->lo, fr->hi, stride };
    bool ok = fwrite(head, sizeof head, 1, f) == 1;
    size_t n = (size_t)(fr->hi - fr->lo) * (size_t)stride;
    if (ok && n) ok = fwrite(fr->data, sizeof(float), n, f) == n;
    fclose(f);
    return ok;
}

static bool disk_read_frame(ParticleRuntime* rt, ParticleFrame* fr, const char* dir, const char* name, int stride) {
    char path[1300];
    frame_file(path, sizeof path, dir, name, fr->frame);
    FILE* f = tl_fopen(path, "rb");
    if (!f) {
        snprintf(rt->error, sizeof rt->error, "%s", TR("Quadro do cache em disco não encontrado"));
        return false;
    }
    int head[4];
    bool ok = fread(head, sizeof head, 1, f) == 1 && head[0] == 0x43504c54 && head[3] == stride && head[1] >= 0 && head[2] >= head[1];
    size_t n = ok ? (size_t)(head[2] - head[1]) * (size_t)stride : 0;
    float* d = ok ? malloc(sizeof *d * (n ? n : 1)) : NULL;
    if (d && n) ok = fread(d, sizeof(float), n, f) == n;
    fclose(f);
    if (!ok || !d) {
        free(d);
        return false;
    }
    fr->lo = head[1];
    fr->hi = head[2];
    fr->data = d;
    return true;
}

bool particles_bake(Scene* s, int system, void (*progress)(void* user, float f), void* user, char* err, int cap) {
    if (system < 0 || system >= s->particles.count) return false;
    ParticleSystem* sys = &s->particles.systems[system];
    const ParticleSettings* ps = &s->particles.settings[sys->settings];
    sys->cache.baked = false;
    particles_cache_clear(s, system);
    ParticleRuntime* rt = particles_runtime_of(s, system);
    if (!rt) return false;
    char dir[1024] = "";
    if (sys->cache.use_disk_cache) {
        particles_cache_dir(s, system, NULL, dir, sizeof dir);
        io_make_dir(dir);
    }
    // every frame: the budget doesn't apply to a bake
    if (!runtime_check(s, system, rt) || !world_for(s, ps, (float)sys->cache.frame_start) || !state_reset(s, system, rt)) {
        if (err) snprintf(err, (size_t)cap, "%s", TR("Memória insuficiente"));
        return false;
    }
    int total = sys->cache.frame_end - sys->cache.frame_start + 1;
    // a system the viewport runs on the GPU is stepped there and read back frame by frame (far faster than here)
    ParticlesRuntime* pr = s->particles_rt;
    bool gpu = pr && pr->gpu_sync && sys->use_gpu && particles_gpu_capable(ps) && sys->collide_with_count == 0;
    rt->baking = true;
    for (int f = sys->cache.frame_start; f <= sys->cache.frame_end; f++) {
        if (gpu && !pr->gpu_sync(pr->gpu_user, s, system, (float)f)) gpu = f == sys->cache.frame_start ? false : gpu;
        rt = particles_runtime_of(s, system);
        if (!gpu && f > sys->cache.frame_start && rt->frame != (float)f && !particles_step_frame(s, system)) {
            rt->baking = false;
            if (err) snprintf(err, (size_t)cap, "%s", TR("Memória insuficiente"));
            return false;
        }
        if (!cache_store(rt, ps, f)) {
            if (err) snprintf(err, (size_t)cap, "%s", TR("Memória insuficiente"));
            return false;
        }
        if (sys->cache.use_disk_cache) {
            ParticleFrame* fr = &rt->frames[rt->frame_count - 1];
            if (!disk_write_frame(fr, dir, sys->name, frame_stride(rt))) {
                if (err) snprintf(err, (size_t)cap, TR("Não foi possível gravar o cache em %s"), dir);
                return false;
            }
            rt->cache_bytes -= sizeof(float) * (size_t)(fr->hi - fr->lo) * (size_t)frame_stride(rt);
            free(fr->data);
            fr->data = NULL;
            fr->on_disk = true;
        }
        if (progress) progress(user, (float)(f - sys->cache.frame_start + 1) / (float)total);
    }
    rt->baking = false;
    sys->cache.baked = true;
    s->particles.revision++;
    return true;
}

void particles_bake_free(Scene* s, int system) {
    if (system < 0 || system >= s->particles.count) return;
    ParticleSystem* sys = &s->particles.systems[system];
    if (sys->cache.use_disk_cache && sys->cache.baked) {
        ParticleRuntime* rt = (ParticleRuntime*)particles_runtime_peek(s, system);
        char dir[1024], path[1300];
        particles_cache_dir(s, system, NULL, dir, sizeof dir);
        for (int i = 0; rt && i < rt->frame_count; i++) {
            frame_file(path, sizeof path, dir, sys->name, rt->frames[i].frame);
            tl_remove_file(path);
        }
    }
    sys->cache.baked = false;
    particles_cache_clear(s, system);
    s->particles.revision++;
}

// A baked disk cache found again when a file opens (the runtime is empty): every frame file of the range.
static void disk_cache_attach(Scene* s, int system, ParticleRuntime* rt) {
    const ParticleSystem* sys = &s->particles.systems[system];
    if (!sys->cache.baked || !sys->cache.use_disk_cache || rt->frame_count) return;
    char dir[1024], path[1300];
    particles_cache_dir(s, system, NULL, dir, sizeof dir);
    for (int f = sys->cache.frame_start; f <= sys->cache.frame_end; f++) {
        frame_file(path, sizeof path, dir, sys->name, f);
        FILE* fp = tl_fopen(path, "rb");
        if (!fp) continue;
        fclose(fp);
        if (rt->frame_count == rt->frame_cap) {
            int cap = rt->frame_cap ? rt->frame_cap * 2 : 16;
            ParticleFrame* nf = realloc(rt->frames, sizeof *nf * (size_t)cap);
            if (!nf) return;
            rt->frames = nf;
            rt->frame_cap = cap;
        }
        ParticleFrame* fr = &rt->frames[rt->frame_count++];
        memset(fr, 0, sizeof *fr);
        fr->frame = f;
        fr->on_disk = true;
    }
}

// ---------------------------------------------------------------------------
// Queries
// ---------------------------------------------------------------------------

bool particles_shown(const ParticleSettings* ps, const ParticleRuntime* rt, int p) {
    float n = (float)(ps->count > 0 ? ps->count : 1);
    float birth = ps->frame_start + (ps->frame_end - ps->frame_start) * ((float)p / n);
    if (birth > rt->frame) return ps->show_unborn;
    if (rt->pos[(size_t)p * 4 + 3] <= rt->frame) return ps->use_dead;
    return true;
}

float particles_age(const ParticleSystem* sys, const ParticleSettings* ps, const ParticleRuntime* rt, int p) {
    (void)sys;
    float n = (float)(ps->count > 0 ? ps->count : 1);
    float birth = ps->frame_start + (ps->frame_end - ps->frame_start) * ((float)p / n);
    float die = rt->pos[(size_t)p * 4 + 3];
    float life = die - birth;
    float a = life > 0.0f ? (rt->frame - birth) / life : 0.0f;
    return a < 0.0f ? 0.0f : (a > 1.0f ? 1.0f : a);
}

float particles_size_factor(const ParticleSettings* ps, float age) {
    float f = 1.0f;
    for (int m = 0; m < ps->module_count; m++) {
        const ParticleModule* md = &ps->modules[m];
        if (md->on && md->type == PK_MOD_SIZE_LIFE) f *= md->p[0] + (md->p[1] - md->p[0]) * age;
    }
    return f;
}

vec3 particles_color(const ParticleSettings* ps, float age, vec3 vel) {
    vec3 c = v3(ps->color[0], ps->color[1], ps->color[2]);
    if (ps->display_color == PART_COLOR_VELOCITY) {
        float v = v3_len(vel) / 10.0f;
        v = v > 1.0f ? 1.0f : v;
        c = v3(v, 0.3f + 0.4f * (1.0f - fabsf(v - 0.5f) * 2.0f), 1.0f - v); // blue (slow) to red (fast)
    } else if (ps->display_color == PART_COLOR_AGE) {
        c = v3(1.0f - age * 0.8f, 0.9f - age * 0.6f, 0.2f + age * 0.6f);
    }
    for (int m = 0; m < ps->module_count; m++) {
        const ParticleModule* md = &ps->modules[m];
        if (md->on && md->type == PK_MOD_COLOR_LIFE)
            c = v3(md->p[0] + (md->p[3] - md->p[0]) * age, md->p[1] + (md->p[4] - md->p[1]) * age, md->p[2] + (md->p[5] - md->p[2]) * age);
    }
    return c;
}

int particles_alive_total(const Scene* s) {
    int n = 0;
    for (int i = 0; i < s->particles.count; i++) {
        const ParticleRuntime* rt = particles_runtime_peek(s, i);
        if (rt) n += rt->alive;
    }
    return n;
}

// ---------------------------------------------------------------------------
// Render
// ---------------------------------------------------------------------------

void particles_spheres_free(ParticleSpheres* sp) {
    free(sp->data);
    free(sp->info);
    free(sp->material);
    free(sp->object);
    memset(sp, 0, sizeof *sp);
}

_Static_assert(PART_INFO_FLOATS == KINFO_PART_SIZE_REC, "PART_INFO_FLOATS");

static bool color_module_on(const ParticleSettings* ps) {
    for (int m = 0; m < ps->module_count; m++)
        if (ps->modules[m].on && ps->modules[m].type == PK_MOD_COLOR_LIFE) return true;
    return false;
}

// The Particle Info record of particle p (KINFO_PART_*): its color the Color over Life module's, else `base` (the
// object's color: Object Info then reads the same as without particles).
static void particle_info(float* in, const ParticleSystem* sys, const ParticleSettings* ps, const ParticleRuntime* rt, int p,
                          float size, bool color_life, const float base[3]) {
    float birth = particles_settings_birth(ps, p), die = rt->pos[(size_t)p * 4 + 3];
    memset(in, 0, sizeof(float) * KINFO_PART_SIZE_REC);
    in[KINFO_PART_INDEX] = (float)p;
    in[KINFO_PART_RANDOM] = (float)(hash_u32((uint32_t)p * 0x9e3779b9u ^ (uint32_t)sys->seed * 0x85ebca6bu) >> 8) * (1.0f / 16777216.0f);
    in[KINFO_PART_AGE] = rt->frame - birth;
    in[KINFO_PART_LIFETIME] = die - birth;
    memcpy(in + KINFO_PART_LOCATION, rt->pos + (size_t)p * 4, sizeof(float) * 3);
    in[KINFO_PART_SIZE] = size;
    memcpy(in + KINFO_PART_VELOCITY, rt->vel + (size_t)p * 4, sizeof(float) * 3);
    if (rt->ave) memcpy(in + KINFO_PART_ANGULAR, rt->ave + (size_t)p * 4, sizeof(float) * 3);
    if (color_life) {
        vec3 v = v3(rt->vel[(size_t)p * 4], rt->vel[(size_t)p * 4 + 1], rt->vel[(size_t)p * 4 + 2]);
        vec3 c = particles_color(ps, particles_age(sys, ps, rt, p), v);
        in[KINFO_PART_COLOR] = c.x, in[KINFO_PART_COLOR + 1] = c.y, in[KINFO_PART_COLOR + 2] = c.z;
    } else {
        memcpy(in + KINFO_PART_COLOR, base, sizeof(float) * 3);
    }
}

bool particles_render_spheres(Scene* s, bool render, ParticleSpheres* out) {
    memset(out, 0, sizeof *out);
    int total = 0;
    for (int i = 0; i < s->particles.count; i++) {
        const ParticleSystem* sys = &s->particles.systems[i];
        const ParticleSettings* ps = &s->particles.settings[sys->settings];
        if (!(render ? sys->show_render : sys->show_viewport) || ps->render_type != PART_RENDER_HALO) continue;
        if (sys->object < 0 || sys->object >= s->object_count || !s->objects[sys->object].visible) continue;
        if (!particles_state_at(s, i, (float)s->frame_current)) continue;
        const ParticleRuntime* rt = particles_runtime_peek(s, i);
        if (rt) total += rt->count;
    }
    if (!total) return true;
    out->data = malloc(sizeof *out->data * 4 * (size_t)total);
    out->material = malloc(sizeof *out->material * (size_t)total);
    out->object = malloc(sizeof *out->object * (size_t)total);
    out->info = malloc(sizeof *out->info * KINFO_PART_SIZE_REC * (size_t)total);
    if (!out->data || !out->material || !out->object || !out->info) {
        particles_spheres_free(out);
        return false;
    }
    for (int i = 0; i < s->particles.count; i++) {
        const ParticleSystem* sys = &s->particles.systems[i];
        const ParticleSettings* ps = &s->particles.settings[sys->settings];
        if (!(render ? sys->show_render : sys->show_viewport) || ps->render_type != PART_RENDER_HALO) continue;
        if (sys->object < 0 || sys->object >= s->object_count || !s->objects[sys->object].visible) continue;
        const ParticleRuntime* rt = particles_runtime_peek(s, i);
        if (!rt || !rt->pos) continue;
        const Object* em = &s->objects[sys->object];
        int mat = object_material(em, ps->material_slot - 1);
        bool life = color_module_on(ps);
        if ((mat < 0 || mat >= s->material_count) && life) mat = PART_MAT_PARTICLE_COLOR; // the module's color
        bool sizes = false;
        for (int m = 0; m < ps->module_count; m++) sizes |= ps->modules[m].on && ps->modules[m].type == PK_MOD_SIZE_LIFE;
        for (int p = 0; p < rt->count; p++) {
            if (!particles_shown(ps, rt, p)) continue;
            float r = rt->vel[(size_t)p * 4 + 3];
            if (sizes) r *= particles_size_factor(ps, particles_age(sys, ps, rt, p));
            if (!(r > 0.0f)) continue;
            float* d = out->data + (size_t)out->count * 4;
            memcpy(d, rt->pos + (size_t)p * 4, sizeof(float) * 3);
            d[3] = r;
            out->material[out->count] = mat;
            out->object[out->count] = sys->object;
            particle_info(out->info + (size_t)out->count * KINFO_PART_SIZE_REC, sys, ps, rt, p, r, life, em->color); // Particle Info
            out->count++;
        }
    }
    return true;
}

ParticleInstance* particles_render_instances(Scene* s, bool render, int* n, uint64_t max_tris, int* dropped) {
    *n = 0;
    if (dropped) *dropped = 0;
    ParticleInstance* out = NULL;
    int cap = 0;
    uint64_t tris = 0;
    for (int i = 0; i < s->particles.count; i++) {
        const ParticleSystem* sys = &s->particles.systems[i];
        const ParticleSettings* ps = &s->particles.settings[sys->settings];
        if (!(render ? sys->show_render : sys->show_viewport)) continue;
        if (ps->render_type != PART_RENDER_OBJECT && ps->render_type != PART_RENDER_COLLECTION) continue;
        int objs[TL_PART_MAX_PICK];
        int no = particles_instance_objects(s, ps, objs, NULL, TL_PART_MAX_PICK);
        if (no <= 0) continue;
        if (!particles_state_at(s, i, (float)s->frame_current)) continue;
        const ParticleRuntime* rt = particles_runtime_peek(s, i);
        if (!rt || !rt->pos || !rt->sys) continue;
        bool whole = ps->render_type == PART_RENDER_COLLECTION && ps->use_whole_collection;
        bool life = color_module_on(ps);
        PKGlobals g = { rt->sys, NULL };
        mat4 part[TL_PART_MAX_PICK];
        const Mesh* meshes[TL_PART_MAX_PICK];
        for (int k = 0; k < no; k++) {
            part[k] = particles_object_part(s, ps, objs[k]);
            meshes[k] = object_eval_mesh(s, &s->objects[objs[k]]);
        }
        for (int p = 0; p < rt->count; p++) {
            if (!particles_shown(ps, rt, p)) continue;
            float size = rt->vel[(size_t)p * 4 + 3] * ps->instance_scale;
            size *= particles_size_factor(ps, particles_age(sys, ps, rt, p));
            vec3 pos = v3(rt->pos[(size_t)p * 4], rt->pos[(size_t)p * 4 + 1], rt->pos[(size_t)p * 4 + 2]);
            const float* q = rt->rot ? rt->rot + (size_t)p * 4 : NULL;
            int k0 = whole ? 0 : (no > 1 ? pk_pick(&g, p) : 0), k1 = whole ? no : k0 + 1;
            for (int k = k0; k < k1 && k < no; k++) {
                if (!meshes[k] || objs[k] == sys->object) continue; // never the emitter itself
                const Object* io = &s->objects[objs[k]];
                if (tris + meshes[k]->tri_count > max_tris) {
                    if (dropped) (*dropped)++;
                    continue;
                }
                if (*n == cap) {
                    cap = cap ? cap * 2 : 1024;
                    ParticleInstance* nw = realloc(out, sizeof *nw * (size_t)cap);
                    if (!nw) return out;
                    out = nw;
                }
                memset(&out[*n], 0, sizeof out[*n]); // the padding too (callers compare instances)
                out[*n].m = particles_instance_matrix(part[k], pos, q, size);
                out[*n].object = objs[k];
                out[*n].particle = true;
                out[*n].particle_color = life;
                particle_info(out[*n].info, sys, ps, rt, p, size, life, io->color);
                (*n)++;
                tris += meshes[k]->tri_count;
            }
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// For the GPU path
// ---------------------------------------------------------------------------

int particles_substeps(const ParticleSettings* ps) { return ps->subframes > 0 ? ps->subframes + 1 : 1; }

void particles_step_matrices(const ParticleRuntime* rt, float t0, float t1, float out[24]) {
    for (int k = 0; k < 2; k++) {
        float t = k ? t1 : t0;
        float x = t - (float)rt->em_first;
        int i = (int)floorf(x);
        if (i < 0) i = 0;
        if (i > rt->em_count - 2) i = rt->em_count - 2;
        float a = x - (float)i;
        a = a < 0.0f ? 0.0f : (a > 1.0f ? 1.0f : a);
        const float* m0 = rt->em_mats + i * 12;
        const float* m1 = m0 + 12;
        for (int j = 0; j < 12; j++) out[k * 12 + j] = m0[j] + (m1[j] - m0[j]) * a;
    }
}

bool particles_runtime_alloc(Scene* s, int system) {
    ParticleRuntime* rt = particles_runtime_of(s, system);
    const ParticleSettings* ps = &s->particles.settings[s->particles.systems[system].settings];
    return rt && state_alloc(rt, ps->count, ps->use_rotations);
}

void particles_runtime_adopt(Scene* s, int system, float frame) {
    ParticleRuntime* rt = particles_runtime_of(s, system);
    const ParticleSystem* sys = &s->particles.systems[system];
    const ParticleSettings* ps = &s->particles.settings[sys->settings];
    if (!rt || !rt->pos) return;
    rt->frame = frame;
    rt->step = ((int)frame - sys->cache.frame_start) * particles_substeps(ps);
    PKGlobals g = { rt->sys, s->particles_rt ? s->particles_rt->world.data : NULL };
    rt->alive = alive_at(ps, rt, g);
    int f = (int)frame;
    if ((f - sys->cache.frame_start) % rt->cache_every == 0) {
        cache_store(rt, ps, f);
        cache_budget(rt, sys);
    }
}

bool particles_world_for(Scene* s, int system, float frame) {
    if (system < 0 || system >= s->particles.count) return false;
    return world_for(s, &s->particles.settings[s->particles.systems[system].settings], frame);
}

bool particles_gpu_capable(const ParticleSettings* ps) {
    if (ps->physics_type == PART_PHYS_BOIDS || ps->count <= 0) return false;
    for (int m = 0; m < ps->module_count; m++)
        if (ps->modules[m].on && ps->modules[m].type == PK_MOD_EXPRESSION && ps->expression[0]) return false;
    return true;
}

float particles_settings_birth(const ParticleSettings* ps, int p) {
    float n = (float)(ps->count > 0 ? ps->count : 1);
    return ps->frame_start + (ps->frame_end - ps->frame_start) * ((float)p / n);
}

ParticleSettings particles_display_settings(const ParticleSettings* ps) {
    ParticleSettings rs = *ps;
    if (ps->display_method == PART_DISPLAY_OBJECT && ps->render_type != PART_RENDER_OBJECT && ps->render_type != PART_RENDER_COLLECTION)
        rs.render_type = ps->instance_collection >= 0 ? PART_RENDER_COLLECTION : PART_RENDER_OBJECT;
    return rs;
}

// --- Appending a scene (io_scene_merge) ---------------------------------------------------------------------------------

void particles_merge(Scene* dst, Scene* src, int base, int first_mod) {
    ParticleData* sd = &src->particles;
    if (sd->count == 0) return;
    int* set_of = malloc(sizeof(int) * (size_t)(sd->settings_cap ? sd->settings_cap : 1));
    if (!set_of) return;
    for (int i = 0; i < sd->settings_cap; i++) {
        set_of[i] = -1;
        if (!sd->settings[i].used) continue;
        int k = particles_add_settings(dst, sd->settings[i].name); // a unique name
        if (k < 0) continue;
        char name[TL_PSYS_NAME_LEN];
        memcpy(name, dst->particles.settings[k].name, sizeof name);
        ParticleSettings* p = &dst->particles.settings[k];
        *p = sd->settings[i];
        memcpy(p->name, name, sizeof name);
        int* objs[] = { &p->instance_object, &p->pcol_object, &p->boids.goal_object, &p->boids.avoid_object };
        for (size_t q = 0; q < sizeof objs / sizeof objs[0]; q++)
            if (*objs[q] >= 0) *objs[q] += base;
        for (int w = 0; w < p->inst_weight_count; w++)
            if (p->inst_weights[w].object >= 0) p->inst_weights[w].object += base;
        set_of[i] = k;
    }
    ParticleData* d = &dst->particles;
    uint32_t* uid_from = malloc(sizeof(uint32_t) * (size_t)sd->count * 2);
    if (!uid_from || !reserve_systems(d, d->count + sd->count)) {
        free(set_of);
        free(uid_from);
        return;
    }
    int n = 0;
    for (int i = 0; i < sd->count; i++) {
        ParticleSystem sys = sd->systems[i];
        if (sys.settings < 0 || sys.settings >= sd->settings_cap || set_of[sys.settings] < 0) continue;
        sys.settings = set_of[sys.settings];
        sys.object += base;
        uid_from[2 * n] = sys.uid;
        sys.uid = ++d->next_uid;
        uid_from[2 * n + 1] = sys.uid;
        n++;
        d->systems[d->count++] = sys;
    }
    for (int i = d->count - n; i < d->count; i++) // the uids the systems collide with
        for (int c = 0; c < d->systems[i].collide_with_count; c++)
            for (int q = 0; q < n; q++)
                if (d->systems[i].collide_with[c] == uid_from[2 * q]) {
                    d->systems[i].collide_with[c] = uid_from[2 * q + 1];
                    break;
                }
    for (int m = first_mod; m < dst->mods.count; m++) { // the stack items appended with them
        Modifier* md = &dst->mods.items[m];
        if (md->type != MOD_PARTICLE_SYSTEM) continue;
        for (int q = 0; q < n; q++)
            if (md->psys.uid == uid_from[2 * q]) {
                md->psys.uid = uid_from[2 * q + 1];
                break;
            }
    }
    free(set_of);
    free(uid_from);
    d->revision++;
    particles_count_users(dst);
}

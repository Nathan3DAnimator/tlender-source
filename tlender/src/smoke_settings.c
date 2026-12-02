// Smoke settings (smoke.h): defaults, the "name=value" form (files, presets, tests) and EmberGen's simple panel.
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "smoke.h"
#include "volume_grid.h"
#include "kernel/kernel_types.h"
#include "render_tables.h"

void smoke_domain_defaults(SmokeDomain* d) {
    memset(d, 0, sizeof *d);
    d->voxel_size = 0.05f;
    d->max_resolution = 256;
    d->adaptive = true;
    d->adapt_margin = 6;
    d->adapt_threshold = 0.005f;
    d->closed_walls = 0;
    d->device = SMOKE_DEVICE_AUTO;
    d->advection = SMOKE_ADV_MACCORMACK;
    d->half_velocity = true;
    d->time_scale = 1.0f;
    d->substeps = 1;
    d->pressure_iterations = 1;
    d->buoyancy_heat = 1.0f;
    d->buoyancy_density = 0.0f;
    d->gravity_scale = 1.0f;
    d->ignition_temperature = 0.6f;
    d->burn_rate = 6.0f;
    d->heat_release = 2.0f;
    d->flame_gain = 6.0f;
    d->smoke_gain = 1.0f;
    d->expansion = 0.5f;
    d->temperature_cooling = 1.2f;
    d->smoke_dissipation = 0.05f;
    d->flame_dissipation = 8.0f;
    d->fuel_dissipation = 0.0f;
    d->vorticity = 0.4f;
    d->noise_strength = 0.8f;
    d->noise_scale = 0.4f;
    d->noise_speed = 1.0f;
    d->noise_octaves = 2;
    d->noise_mask = 1.0f;
    d->wind = v3(0, 0, 0);
    d->velocity_damping = 0.0f;
    d->target_object[0] = 0;
    d->target_strength = 1.5f;
    d->target_stick = 0.9f;
    d->target_start = 1, d->target_full = 1, d->target_release = 0;
    d->hold_frame = 0;
    d->hold_amount = 1.0f;
    d->disturbance = 0.0f;
    d->disturbance_scale = 0.12f;
    d->disturbance_front = 1.0f;
    d->shredding = 0.0f;
    d->look_density = 1.0f;
    d->look_contrast = 1.0f;
    d->look_flame = 1.0f;
    d->look_erosion = 0.0f;
    d->look_erosion_scale = 0.25f;
    d->fire_light = 0.0f;
    d->fire_light_count = 4.0f;
    d->look_toon = 0.0f;
    d->frame_start = 1;
    d->frame_end = 250;
    d->cache_budget_mb = 1024;
    d->bake_half = true;
    d->fire_color = SMOKE_FIRE_NATURAL;
    d->display_density = 1.0f;
    d->display_flame = 1.0f;
    d->smoke_color = v3(0.6f, 0.6f, 0.6f);
}

void smoke_object_defaults(SmokeObject* o) {
    memset(o, 0, sizeof *o);
    o->shape = SMOKE_SHAPE_MESH;
    o->mode = SMOKE_EMIT_MAX;
    o->density = 1.0f;
    o->temperature = 1.0f;
    o->fuel = 0.0f;
    o->flame = 0.0f;
    o->surface_thickness = 0.05f;
    o->velocity_factor = 1.0f;
    o->velocity_influence = 1.0f;
    o->noise_scale = 0.2f;
    o->frame_start = 1;
    o->frame_end = 0; // < start: always
    o->burst_duration = 0.1f;
    o->particle_radius = 0.05f;
}

float smoke_object_active(const SmokeObject* o, float frame, float fps) {
    if (o->frame_end >= o->frame_start && (frame < (float)o->frame_start || frame > (float)o->frame_end + 0.999f)) return 0.0f;
    if (o->burst_interval > 0.0f) {
        float t = (frame - (float)o->frame_start) / (fps > 0.0f ? fps : 24.0f);
        if (t < 0.0f) return 0.0f;
        float ph = fmodf(t, o->burst_interval);
        return ph < o->burst_duration ? 1.0f : 0.0f;
    }
    return 1.0f;
}

// --- name=value ---------------------------------------------------------------------------------------------------------

typedef enum { P_F, P_I, P_B, P_U8, P_V3, P_S } PType;
typedef struct Param {
    const char* name;
    PType type;
    size_t off;
    size_t size; // strings
} Param;

#define DP(n, t, f) { n, t, offsetof(SmokeDomain, f), 0 }
static const Param DOMAIN_PARAMS[] = {
    DP("voxel_size", P_F, voxel_size), DP("max_resolution", P_I, max_resolution), DP("adaptive", P_B, adaptive),
    DP("adapt_margin", P_I, adapt_margin), DP("adapt_threshold", P_F, adapt_threshold), DP("closed_walls", P_U8, closed_walls),
    DP("device", P_U8, device), DP("advection", P_U8, advection), DP("half_velocity", P_B, half_velocity),
    DP("time_scale", P_F, time_scale), DP("substeps", P_I, substeps), DP("pressure_iterations", P_I, pressure_iterations),
    DP("buoyancy_heat", P_F, buoyancy_heat), DP("buoyancy_density", P_F, buoyancy_density),
    DP("gravity_scale", P_F, gravity_scale), DP("ignition_temperature", P_F, ignition_temperature),
    DP("burn_rate", P_F, burn_rate), DP("heat_release", P_F, heat_release), DP("flame_gain", P_F, flame_gain),
    DP("smoke_gain", P_F, smoke_gain), DP("expansion", P_F, expansion), DP("temperature_cooling", P_F, temperature_cooling),
    DP("smoke_dissipation", P_F, smoke_dissipation), DP("flame_dissipation", P_F, flame_dissipation),
    DP("fuel_dissipation", P_F, fuel_dissipation), DP("vorticity", P_F, vorticity), DP("noise_strength", P_F, noise_strength),
    DP("noise_scale", P_F, noise_scale), DP("noise_speed", P_F, noise_speed), DP("noise_octaves", P_I, noise_octaves),
    DP("noise_mask", P_F, noise_mask), DP("wind", P_V3, wind), DP("velocity_damping", P_F, velocity_damping),
    DP("frame_start", P_I, frame_start), DP("frame_end", P_I, frame_end), DP("cache_budget_mb", P_I, cache_budget_mb),
    { "bake_dir", P_S, offsetof(SmokeDomain, bake_dir), sizeof(((SmokeDomain*)0)->bake_dir) }, DP("bake_half", P_B, bake_half),
    DP("fire_color", P_U8, fire_color), DP("display_density", P_F, display_density), DP("display_flame", P_F, display_flame),
    DP("smoke_color", P_V3, smoke_color),
    // S29 (written after the others: older versions skip the names they do not know)
    { "target_object", P_S, offsetof(SmokeDomain, target_object), sizeof(((SmokeDomain*)0)->target_object) },
    DP("target_strength", P_F, target_strength), DP("target_stick", P_F, target_stick), DP("target_start", P_I, target_start),
    DP("target_full", P_I, target_full), DP("target_release", P_I, target_release), DP("hold_frame", P_I, hold_frame),
    DP("hold_amount", P_F, hold_amount),
    // S9 (DOMAIN_OPTIONAL of them, the last ones: written only when they differ from the defaults, so a domain that does
    // not use them is saved as before)
    DP("disturbance", P_F, disturbance), DP("disturbance_scale", P_F, disturbance_scale),
    DP("disturbance_front", P_F, disturbance_front), DP("shredding", P_F, shredding), DP("look_density", P_F, look_density),
    DP("look_contrast", P_F, look_contrast), DP("look_flame", P_F, look_flame), DP("look_erosion", P_F, look_erosion),
    DP("look_erosion_scale", P_F, look_erosion_scale),
    // S11
    DP("fire_light", P_F, fire_light), DP("fire_light_count", P_F, fire_light_count),
    // S31
    DP("look_toon", P_F, look_toon),
};
#undef DP
#define DOMAIN_OPTIONAL 12

float smoke_target_weight(const SmokeDomain* d, float frame) {
    if (!d->target_object[0] || d->target_strength == 0.0f) return 0.0f;
    if (d->target_release > 0 && frame >= (float)d->target_release) return 0.0f;
    if (frame < (float)d->target_start) return 0.0f;
    if (d->target_full <= d->target_start) return 1.0f;
    float w = (frame - (float)d->target_start) / (float)(d->target_full - d->target_start);
    return w > 1.0f ? 1.0f : w;
}

float smoke_hold_step(const SmokeDomain* d, float frame, int substeps) {
    if (d->hold_frame <= 0 || frame >= (float)d->hold_frame) return 0.0f;
    float a = d->hold_amount < 0.0f ? 0.0f : d->hold_amount > 1.0f ? 1.0f : d->hold_amount;
    if (substeps <= 1 || a >= 1.0f) return a;
    return 1.0f - powf(1.0f - a, 1.0f / (float)substeps); // the same over the frame whatever the substeps
}

#define OP(n, t, f) { n, t, offsetof(SmokeObject, f), 0 }
static const Param OBJECT_PARAMS[] = {
    OP("emit", P_B, emit), OP("collide", P_B, collide), OP("shape", P_U8, shape), OP("mode", P_U8, mode),
    OP("density", P_F, density), OP("temperature", P_F, temperature), OP("fuel", P_F, fuel), OP("flame", P_F, flame),
    OP("surface_thickness", P_F, surface_thickness), OP("velocity_normal", P_F, velocity_normal),
    OP("velocity_factor", P_F, velocity_factor), OP("velocity", P_V3, velocity), OP("velocity_influence", P_F, velocity_influence),
    OP("noise", P_F, noise), OP("noise_scale", P_F, noise_scale), OP("expansion", P_F, expansion),
    OP("frame_start", P_I, frame_start), OP("frame_end", P_I, frame_end), OP("burst_interval", P_F, burst_interval),
    OP("burst_duration", P_F, burst_duration), OP("particle_radius", P_F, particle_radius),
    OP("collider_friction", P_F, collider_friction),
};
#undef OP

static int write_params(const Param* p, int n, const void* base, char* out, int cap) {
    int len = 0;
    if (cap > 0) out[0] = 0;
    for (int i = 0; i < n; i++) {
        const char* b = (const char*)base + p[i].off;
        char v[320];
        switch (p[i].type) {
        case P_F: snprintf(v, sizeof v, "%.9g", *(const float*)b); break;
        case P_I: snprintf(v, sizeof v, "%d", *(const int*)b); break;
        case P_B: snprintf(v, sizeof v, "%d", *(const bool*)b ? 1 : 0); break;
        case P_U8: snprintf(v, sizeof v, "%d", *(const uint8_t*)b); break;
        case P_V3: {
            const vec3* q = (const vec3*)b;
            snprintf(v, sizeof v, "%.9g,%.9g,%.9g", q->x, q->y, q->z);
            break;
        }
        case P_S: { // ';' and '=' can't appear in a value
            int k = 0;
            for (const char* s = b; *s && k < (int)sizeof v - 1; s++) v[k++] = (*s == ';' || *s == '=') ? '_' : *s;
            v[k] = 0;
            break;
        }
        }
        int w = snprintf(out + len, len < cap ? (size_t)(cap - len) : 0, "%s%s=%s", i ? ";" : "", p[i].name, v);
        if (w > 0) len += w;
    }
    return len;
}

static void set_params(const Param* p, int n, void* base, const char* list) {
    const char* s = list;
    while (s && *s) {
        const char* e = strchr(s, ';');
        size_t len = e ? (size_t)(e - s) : strlen(s);
        char item[400];
        if (len >= sizeof item) len = sizeof item - 1;
        memcpy(item, s, len);
        item[len] = 0;
        char* eq = strchr(item, '=');
        if (eq) {
            *eq = 0;
            const char* val = eq + 1;
            for (int i = 0; i < n; i++) {
                if (strcmp(p[i].name, item) != 0) continue;
                char* b = (char*)base + p[i].off;
                switch (p[i].type) {
                case P_F: *(float*)b = strtof(val, NULL); break;
                case P_I: *(int*)b = atoi(val); break;
                case P_B: *(bool*)b = atoi(val) != 0; break;
                case P_U8: *(uint8_t*)b = (uint8_t)atoi(val); break;
                case P_V3: {
                    vec3* q = (vec3*)b;
                    sscanf(val, "%f,%f,%f", &q->x, &q->y, &q->z);
                    break;
                }
                case P_S: snprintf(b, p[i].size, "%s", val); break;
                }
                break;
            }
        }
        s = e ? e + 1 : NULL;
    }
}

int smoke_domain_params(const SmokeDomain* d, char* out, int cap) {
    int n = (int)(sizeof DOMAIN_PARAMS / sizeof *DOMAIN_PARAMS), base = n - DOMAIN_OPTIONAL;
    int len = write_params(DOMAIN_PARAMS, base, d, out, cap);
    SmokeDomain def;
    smoke_domain_defaults(&def);
    for (int i = base; i < n; i++) { // (floats all of them)
        if (*(const float*)((const char*)d + DOMAIN_PARAMS[i].off) == *(const float*)((const char*)&def + DOMAIN_PARAMS[i].off)) continue;
        if (len < cap - 1) out[len] = ';', out[len + 1] = 0;
        len++;
        len += write_params(&DOMAIN_PARAMS[i], 1, d, out + (len < cap ? len : cap), len < cap ? cap - len : 0);
    }
    return len;
}

// --- S9: the look after the simulation ------------------------------------------------------------------------------------

int smoke_toon_bands(const SmokeDomain* d) {
    int n = (int)(d->look_toon + 0.5f);
    return n < 2 ? 0 : n > 8 ? 8 : n;
}

float smoke_toon_unit(float v, int bands) {
    if (!(v > 1e-4f) || bands < 2) return v > 0.0f && bands < 2 ? v : 0.0f;
    return (ceilf((v > 1.0f ? 1.0f : v) * (float)bands) - 0.5f) / (float)bands; // the band's middle: the mean stays about the same
}

float smoke_toon_density(float v, int bands) {
    if (!(v > 1e-4f) || bands < 2) return v > 0.0f && bands < 2 ? v : 0.0f;
    float u = 1.0f - expf(-v);                                   // 0..1
    float q = (ceilf(u * (float)bands) - 0.5f) / (float)bands;   // the band's middle (the last band has no end)
    return -logf(1.0f - q);
}

bool smoke_look_active(const SmokeDomain* d) {
    return d->look_density != 1.0f || d->look_contrast != 1.0f || d->look_flame != 1.0f || d->look_erosion > 0.0f ||
           smoke_toon_bands(d) > 0;
}

// Value noise in [0, 1] (trilinear over hashed lattice values), two octaves.
static float look_hash(int x, int y, int z) {
    uint32_t h = (uint32_t)x * 0x8da6b343u ^ (uint32_t)y * 0xd8163841u ^ (uint32_t)z * 0xcb1ab31fu;
    h ^= h >> 15, h *= 0x2c1b3c6du, h ^= h >> 12, h *= 0x297a2d39u, h ^= h >> 15;
    return (float)(h >> 8) * (1.0f / 16777216.0f);
}
static float look_noise1(vec3 p) {
    float fx = floorf(p.x), fy = floorf(p.y), fz = floorf(p.z);
    int i = (int)fx, j = (int)fy, k = (int)fz;
    float tx = p.x - fx, ty = p.y - fy, tz = p.z - fz;
    tx = tx * tx * (3.0f - 2.0f * tx), ty = ty * ty * (3.0f - 2.0f * ty), tz = tz * tz * (3.0f - 2.0f * tz);
    float r = 0.0f;
    for (int n = 0; n < 8; n++) {
        int ox = n & 1, oy = (n >> 1) & 1, oz = (n >> 2) & 1;
        r += look_hash(i + ox, j + oy, k + oz) * (ox ? tx : 1.0f - tx) * (oy ? ty : 1.0f - ty) * (oz ? tz : 1.0f - tz);
    }
    return r;
}
static float look_noise(vec3 p) { return (look_noise1(p) * 2.0f + look_noise1(v3_scale(p, 2.17f))) * (1.0f / 3.0f); }

void smoke_look_apply(const SmokeDomain* d, VolumeGridSet* set) {
    if (!set || !smoke_look_active(d)) return;
    VolumeGrid* dg = volume_set_find(set, "density");
    VolumeGrid* fg = volume_set_find(set, "flame");
    float gain = d->look_density < 0.0f ? 0.0f : d->look_density, contrast = d->look_contrast > 0.01f ? d->look_contrast : 0.01f;
    float ero = d->look_erosion < 0.0f ? 0.0f : d->look_erosion > 1.0f ? 1.0f : d->look_erosion;
    float inv = 1.0f / (d->look_erosion_scale > 1e-4f ? d->look_erosion_scale : 1e-4f);
    for (int l = 0; dg && l < dg->leaf_count; l++) {
        VolumeLeaf* lf = &dg->leaves[l];
        for (int c = 0; c < VG_LEAF_VOXELS; c++) {
            float v = lf->values[c];
            if (!(v > 0.0f)) continue;
            if (ero > 0.0f) { // the noise is taken away: thin smoke (the edges) goes first, the cores keep most of theirs
                // (in the grid's own voxels, voxel_size meters each: the domain's frame, whatever the object's scale)
                vec3 q = v3_scale(v3((float)(lf->origin[0] + (c & 7)), (float)(lf->origin[1] + ((c >> 3) & 7)), (float)(lf->origin[2] + (c >> 6))),
                                  d->voxel_size * inv);
                v -= ero * look_noise(q);
                if (v < 0.0f) v = 0.0f;
            }
            if (contrast != 1.0f && v > 0.0f) v = powf(v, contrast);
            lf->values[c] = v * gain;
        }
    }
    float fgain = d->look_flame < 0.0f ? 0.0f : d->look_flame;
    for (int l = 0; fg && fgain != 1.0f && l < fg->leaf_count; l++)
        for (int c = 0; c < VG_LEAF_VOXELS; c++) fg->leaves[l].values[c] *= fgain;
    // S31: the toon look, after the rest: flat bands of smoke, flame and temperature (x 1000 K, banded over 0..4)
    int bands = smoke_toon_bands(d);
    if (bands > 0) {
        VolumeGrid* tg = volume_set_find(set, "temperature");
        for (int l = 0; dg && l < dg->leaf_count; l++)
            for (int c = 0; c < VG_LEAF_VOXELS; c++) dg->leaves[l].values[c] = smoke_toon_density(dg->leaves[l].values[c], bands);
        for (int l = 0; fg && l < fg->leaf_count; l++)
            for (int c = 0; c < VG_LEAF_VOXELS; c++) fg->leaves[l].values[c] = smoke_toon_unit(fg->leaves[l].values[c], bands);
        for (int l = 0; tg && l < tg->leaf_count; l++)
            for (int c = 0; c < VG_LEAF_VOXELS; c++) tg->leaves[l].values[c] = 4.0f * smoke_toon_unit(tg->leaves[l].values[c] * 0.25f, bands);
    }
}
void smoke_domain_set_params(SmokeDomain* d, const char* list) {
    set_params(DOMAIN_PARAMS, (int)(sizeof DOMAIN_PARAMS / sizeof *DOMAIN_PARAMS), d, list);
}
int smoke_object_params(const SmokeObject* o, char* out, int cap) {
    return write_params(OBJECT_PARAMS, (int)(sizeof OBJECT_PARAMS / sizeof *OBJECT_PARAMS), o, out, cap);
}
void smoke_object_set_params(SmokeObject* o, const char* list) {
    set_params(OBJECT_PARAMS, (int)(sizeof OBJECT_PARAMS / sizeof *OBJECT_PARAMS), o, list);
}

// --- EmberGen's simple panel ---------------------------------------------------------------------------------------------
// Each slider maps 0..1 to a factor of 1/4..4 (0.5 = the defaults) over a group of settings.

static float factor(float s) { return powf(4.0f, 2.0f * (s - 0.5f)); }
static float slider(float f) { return 0.5f + 0.5f * logf(fmaxf(f, 1e-6f)) / logf(4.0f); }
static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

void smoke_simple_get(const SmokeDomain* d, SmokeSimple* out) {
    SmokeDomain def;
    smoke_domain_defaults(&def);
    out->detail = clamp01(1.0f - slider(d->voxel_size / def.voxel_size));
    out->combustion = clamp01(slider(d->burn_rate / def.burn_rate));
    out->turbulence = clamp01(slider(d->vorticity > 0 ? d->vorticity / def.vorticity : d->noise_strength / def.noise_strength));
    out->dissipation = clamp01(slider(d->smoke_dissipation / def.smoke_dissipation));
}

void smoke_simple_set(SmokeDomain* d, const SmokeSimple* in, float domain_size) {
    SmokeDomain def;
    smoke_domain_defaults(&def);
    float vs = def.voxel_size / factor(in->detail);
    if (domain_size > 0.0f) { // the resolution cap keeps the voxel from getting too small for the domain
        float min_vs = domain_size / (float)(d->max_resolution > 16 ? d->max_resolution : 16);
        if (vs < min_vs) vs = min_vs;
    }
    d->voxel_size = vs;
    float c = factor(in->combustion);
    d->burn_rate = def.burn_rate * c;
    d->heat_release = def.heat_release * sqrtf(c);
    d->expansion = def.expansion * c;
    float t = factor(in->turbulence);
    d->vorticity = def.vorticity * t;
    d->noise_strength = def.noise_strength * t;
    float s = factor(in->dissipation);
    d->smoke_dissipation = def.smoke_dissipation * s;
    d->temperature_cooling = def.temperature_cooling * s;
    d->flame_dissipation = def.flame_dissipation * sqrtf(s);
}

// --- The fire's colors (the kernel's fire_ramp: a blackbody between the preset's temperatures, or the gradients) ----

static void blackbody(float t, float out[3]) { render_blackbody(t, out); }

void smoke_fire_ramp(int preset, float x, float out[3]) {
    static const float tmin[3] = { 1300.0f, 1500.0f, 1400.0f }, tmax[3] = { 2800.0f, 3400.0f, 3200.0f };
    if (preset <= 2) {
        blackbody(tmin[preset] + (tmax[preset] - tmin[preset]) * sqrtf(x), out); // as the kernel's fire_ramp
        return;
    }
    float c[3][3] = { { 0.02f, 0.05f, 0.45f }, { 0.1f, 0.45f, 1.0f }, { 0.85f, 0.95f, 1.0f } };
    if (preset == SMOKE_FIRE_GREEN) {
        const float g[3][3] = { { 0.02f, 0.3f, 0.03f }, { 0.25f, 1.0f, 0.2f }, { 0.85f, 1.0f, 0.7f } };
        memcpy(c, g, sizeof c);
    } else if (preset >= SMOKE_FIRE_PURPLE) {
        const float p[3][3] = { { 0.25f, 0.02f, 0.4f }, { 0.75f, 0.2f, 1.0f }, { 1.0f, 0.85f, 1.0f } };
        memcpy(c, p, sizeof c);
    }
    int s = x < 0.5f ? 0 : 1;
    float f = x < 0.5f ? x * 2.0f : (x - 0.5f) * 2.0f;
    for (int k = 0; k < 3; k++) out[k] = c[s][k] + (c[s + 1][k] - c[s][k]) * f;
    float lum = fmaxf(0.2126f * out[0] + 0.7152f * out[1] + 0.0722f * out[2], 1e-3f);
    for (int k = 0; k < 3; k++) out[k] /= lum;
}


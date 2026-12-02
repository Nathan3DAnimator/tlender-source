// The settings of the Cloth, Soft Body and Rope modifiers (cloth.h): Blender's defaults and presets, the conversion to
// the solver's SI material, and the settings by RNA name (the .tlend lines and the tests).
//
// Blender's cloth solver works in frame time with gravity scaled by 0.001 (cloth.cc: gravity * 0.001f), spring
// stiffness divided by the average spring length and masses per vertex. Its static shapes (a hanging cloth's
// stretch, a strip's sag) are those of a real system with gravity 9.81 m/s^2 and every stiffness and force 1000 times
// Blender's (k = 1000 * stiffness / average edge, N/m), which is what the Tlender solver takes; the time runs in
// seconds (Blender's cloth moves about sqrt(1000) / fps times slower than real: 1.3x at 24 fps). Measured against
// Blender 5.1 with tools/cloth_ref.py (tests/data/cloth): the hanging strips' stretch and the drapes.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cloth.h"
#include "i18n.h"

// The conversions (see the top of the file)
#define CLOTH_K_SCALE 1000.0f      // stiffness: N/m per (Blender stiffness / average edge)
#define CLOTH_BEND_SCALE 0.004f    // bending: N m per Blender unit (matched on the drape of cloth_ref.py: Blender's bending is
                                   // weaker at small angles than a quadratic one, so its stiff strips hold more)
#define CLOTH_DAMP_SCALE 2e-4f     // Rayleigh seconds per Blender damping unit
#define CLOTH_AIR_SCALE 0.18f      // N s / m per vertex and Blender air damping unit
#define CLOTH_FRICTION_SCALE 0.1f  // Coulomb coefficient per Blender friction unit
#define CLOTH_WIND_SCALE 250.0f    // Blender's eff_wind_scale

void cloth_settings_defaults(ClothSettings* c) {
    memset(c, 0, sizeof *c);
    c->quality = 5;
    c->mass = 0.3f;
    c->air_damping = 1.0f;
    c->time_scale = 1.0f;
    c->tension_stiffness = c->tension_stiffness_max = 15.0f;
    c->compression_stiffness = c->compression_stiffness_max = 15.0f;
    c->shear_stiffness = c->shear_stiffness_max = 5.0f;
    c->bending_stiffness = c->bending_stiffness_max = 0.5f;
    c->tension_damping = c->compression_damping = c->shear_damping = 5.0f;
    c->bending_damping = 0.5f;
    c->pin_stiffness = 1.0f;
    c->pressure_factor = 1.0f;
    c->use_collision = true;
    c->distance_min = 0.015f;
    c->friction = 5.0f;
    c->collision_quality = 2;
    c->self_distance_min = 0.015f;
    c->self_friction = 5.0f;
    phys_weights_defaults(&c->weights);
    c->frame_start = 1;
    c->frame_end = 250;
    c->weft_scale = 1.0f;
    c->iterations = 4;
    c->use_gpu = true;
    c->wind_factor = 1.0f;
    c->cache_budget_mb = 1024.0f;
    c->use_tethers = true;
    c->tear_gap = 0.02f;
    c->internal_spring_max_diversion = 0.7853982f;
    c->internal_tension_stiffness = 15.0f;
}

void softbody_settings_defaults(SoftBodySettings* sb) {
    memset(sb, 0, sizeof *sb);
    sb->mass = 1.0f;
    sb->friction = 0.5f;
    sb->speed = 1.0f;
    sb->use_goal = true;
    sb->goal_default = 0.7f;
    sb->goal_min = 0.0f;
    sb->goal_max = 1.0f;
    sb->goal_spring = 0.5f;
    sb->use_edges = true;
    sb->pull = sb->push = 0.5f;
    sb->damping = 0.5f;
    sb->shear = 1.0f;
    sb->ball_size = 0.49f;
    phys_weights_defaults(&sb->weights);
    sb->frame_start = 1;
    sb->frame_end = 250;
    sb->shape_stiffness = 0.5f;
    sb->cluster_size = 0.25f;
    sb->volume_stiffness = 0.5f;
    sb->quality = 5;
    sb->iterations = 8;
    sb->use_gpu = true;
    sb->collision_distance = 0.01f;
    sb->cache_budget_mb = 1024.0f;
}

void rope_settings_defaults(RopeSettings* r) {
    memset(r, 0, sizeof *r);
    r->kind = ROPE_KIND_ROPE;
    r->radius = 0.02f;
    r->sides = 8;
    r->segment_length = 0.0f;
    r->mass_per_meter = 0.2f;
    r->stretch_stiffness = 1.0f;
    r->bend_stiffness = 0.1f;
    r->twist_stiffness = 0.1f;
    r->damping = 0.05f;
    r->air_damping = 0.1f;
    r->use_collision = true;
    r->friction = 0.5f;
    r->quality = 10;
    r->iterations = 4;
    phys_weights_defaults(&r->weights);
    r->frame_start = 1;
    r->frame_end = 250;
    r->cache_budget_mb = 256.0f;
}

ClothMaterial cloth_material_from_settings(const ClothSettings* c, float avg_edge) {
    ClothMaterial m;
    memset(&m, 0, sizeof m);
    float k = CLOTH_K_SCALE / (avg_edge > 1e-6f ? avg_edge : 1e-6f);
    // a membrane as stiff as Blender's structural springs plus the diagonal shear springs of its quads (fitted on the
    // hanging strips: 0.7 of the shear one adds to the stretch)
    m.tension = k * (c->tension_stiffness + 0.7f * c->shear_stiffness);
    m.compression = k * (c->compression_stiffness + 0.7f * c->shear_stiffness);
    m.weft_tension = m.tension * c->weft_scale;
    m.weft_compression = m.compression * c->weft_scale;
    m.shear = k * c->shear_stiffness;
    m.bend = CLOTH_BEND_SCALE * CLOTH_K_SCALE * c->bending_stiffness;
    m.damp_stretch = CLOTH_DAMP_SCALE * c->tension_damping;
    m.damp_shear = CLOTH_DAMP_SCALE * c->shear_damping;
    m.damp_bend = CLOTH_DAMP_SCALE * 10.0f * c->bending_damping;
    m.air = CLOTH_AIR_SCALE * c->air_damping;
    m.pin_stiffness = k * c->pin_stiffness;
    m.sew_stiffness = c->use_sewing_springs ? k * c->tension_stiffness : 0.0f;
    m.sew_force_max = c->sewing_force_max * CLOTH_K_SCALE * 0.01f;
    m.use_pressure = c->use_pressure;
    m.use_pressure_volume = c->use_pressure_volume;
    m.pressure = CLOTH_K_SCALE * c->pressure_factor * c->uniform_pressure_force;
    m.pressure_factor = c->pressure_factor;
    m.target_volume = c->target_volume;
    m.collide_distance = c->distance_min;
    m.friction = CLOTH_FRICTION_SCALE * c->friction;
    m.collide_damping = c->collision_damping;
    m.collide_objects = c->use_collision;
    m.self_collide = c->use_self_collision;
    m.self_distance = c->self_distance_min;
    m.self_friction = CLOTH_FRICTION_SCALE * c->self_friction;
    m.wind_factor = CLOTH_WIND_SCALE * c->wind_factor;
    // the tethers let a cloth stretch as much as Blender's does hanging (0.25% at tension 15, 1% at 5: tools/cloth_ref.py)
    m.tethers = c->use_tethers;
    float t = c->tension_stiffness > 0.1f ? c->tension_stiffness : 0.1f;
    m.tether_slack = fminf(fmaxf(0.075f / t, 0.0005f), 0.25f);
    return m;
}

ClothMaterial softbody_material_from_settings(const SoftBodySettings* sb, float avg_edge, float size) {
    ClothMaterial m;
    memset(&m, 0, sizeof m);
    float k = 400.0f * sb->mass / (avg_edge > 1e-6f ? avg_edge : 1e-6f);
    float e = sb->use_edges ? 1.0f : 0.0f;
    m.tension = m.weft_tension = k * sb->pull * e;
    m.compression = m.weft_compression = k * sb->push * e;
    m.shear = k * 0.5f * sb->shear * e;
    m.bend = 20.0f * sb->mass * sb->bend;
    m.damp_stretch = m.damp_shear = 0.01f * sb->damping;
    m.damp_bend = 0.01f * sb->damping;
    m.air = 0.5f * sb->mass * sb->friction;
    m.pin_stiffness = 400.0f * sb->mass * sb->goal_spring;
    m.collide_distance = sb->collision_distance;
    m.friction = 0.5f;
    m.collide_objects = true;
    m.self_collide = sb->use_self_collision;
    m.self_distance = sb->collision_distance;
    m.self_friction = 0.5f;
    m.wind_factor = CLOTH_WIND_SCALE * 0.2f;
    m.cluster_radius = sb->cluster_size * size;
    m.shape_stiffness = 0.25f * sb->shape_stiffness * sb->shape_stiffness; // times m / h^2: a share of the gap closed per iteration
    if (sb->volume_stiffness > 0.0f) {
        m.use_pressure = true;
        m.pressure_factor = 50.0f * sb->volume_stiffness;
    }
    return m;
}

// --- Presets ---

static const ClothPreset g_cloth_presets[] = {
    { "COTTON", N_("Algodão"), N_("O padrão do Blender: tecido de uso geral") },
    { "DENIM", N_("Jeans"), N_("Pesado e firme (predefinição Denim do Blender)") },
    { "LEATHER", N_("Couro"), N_("Grosso, quase não dobra (predefinição Leather do Blender)") },
    { "RUBBER", N_("Borracha"), N_("Pesada e elástica (predefinição Rubber do Blender)") },
    { "SILK", N_("Seda"), N_("Leve e fluida (predefinição Silk do Blender)") },
    { "WOOL", N_("Lã"), N_("Macia e encorpada") },
    { "CANVAS", N_("Lona"), N_("Rígida: bolsas, toldos, velas") },
    { "CHIFFON", N_("Chiffon"), N_("Muito leve, cai em dobras finas") },
    { "KNIT", N_("Malha"), N_("Estica mais na trama que no urdume (camisetas)") },
    { "NYLON", N_("Náilon"), N_("Bandeiras e paraquedas: leve e resistente") },
    { "VELVET", N_("Veludo"), N_("Pesado, para cortinas") },
    { "CUSHION", N_("Almofada"), N_("Com pressão interna: almofadas e balões") },
};

int cloth_preset_count(void) { return (int)(sizeof g_cloth_presets / sizeof g_cloth_presets[0]); }
const ClothPreset* cloth_preset_at(int i) { return i >= 0 && i < cloth_preset_count() ? &g_cloth_presets[i] : NULL; }

static void cloth_material(ClothSettings* c, int quality, float mass, float tension, float shear, float bending, float damping,
                           float air) {
    c->quality = quality;
    c->mass = mass;
    c->tension_stiffness = c->compression_stiffness = tension;
    c->tension_stiffness_max = c->compression_stiffness_max = tension;
    c->shear_stiffness = c->shear_stiffness_max = shear;
    c->bending_stiffness = c->bending_stiffness_max = bending;
    c->tension_damping = c->compression_damping = c->shear_damping = damping;
    c->air_damping = air;
}

bool cloth_apply_preset(ClothSettings* c, const char* id) {
    if (!id) return false;
    c->use_pressure = false;
    c->weft_scale = 1.0f;
    if (strcmp(id, "COTTON") == 0) cloth_material(c, 5, 0.3f, 15.0f, 15.0f, 0.5f, 5.0f, 1.0f);
    else if (strcmp(id, "DENIM") == 0) cloth_material(c, 12, 1.0f, 40.0f, 40.0f, 10.0f, 25.0f, 1.0f);
    else if (strcmp(id, "LEATHER") == 0) cloth_material(c, 15, 0.4f, 80.0f, 80.0f, 150.0f, 25.0f, 1.0f);
    else if (strcmp(id, "RUBBER") == 0) cloth_material(c, 7, 3.0f, 15.0f, 15.0f, 25.0f, 25.0f, 1.0f);
    else if (strcmp(id, "SILK") == 0) {
        cloth_material(c, 5, 0.15f, 5.0f, 5.0f, 0.05f, 0.0f, 1.0f);
    } else if (strcmp(id, "WOOL") == 0) cloth_material(c, 6, 0.5f, 10.0f, 8.0f, 2.0f, 8.0f, 1.0f);
    else if (strcmp(id, "CANVAS") == 0) cloth_material(c, 10, 0.6f, 60.0f, 50.0f, 40.0f, 20.0f, 1.0f);
    else if (strcmp(id, "CHIFFON") == 0) cloth_material(c, 6, 0.08f, 6.0f, 4.0f, 0.01f, 1.0f, 2.0f);
    else if (strcmp(id, "KNIT") == 0) {
        cloth_material(c, 6, 0.25f, 8.0f, 3.0f, 0.3f, 4.0f, 1.0f);
        c->weft_scale = 0.4f;
    } else if (strcmp(id, "NYLON") == 0) cloth_material(c, 6, 0.1f, 30.0f, 20.0f, 0.2f, 3.0f, 1.5f);
    else if (strcmp(id, "VELVET") == 0) cloth_material(c, 8, 0.7f, 20.0f, 15.0f, 3.0f, 15.0f, 1.0f);
    else if (strcmp(id, "CUSHION") == 0) {
        cloth_material(c, 7, 0.3f, 15.0f, 15.0f, 1.0f, 10.0f, 1.0f);
        c->use_pressure = true;
        c->uniform_pressure_force = 5.0f;
        c->pressure_factor = 1.0f;
    } else return false;
    return true;
}

static const ClothPreset g_sb_presets[] = {
    { "JELLY", N_("Gelatina"), N_("Balança muito e volta à forma") },
    { "RUBBER", N_("Borracha"), N_("Elástica e firme") },
    { "FLESH", N_("Carne"), N_("Músculo e gordura leves presos à animação") },
    { "WATER_BALLOON", N_("Balão de água"), N_("Mole, pesado e com volume constante") },
    { "FOAM", N_("Espuma"), N_("Leve e amortecida") },
};
int softbody_preset_count(void) { return (int)(sizeof g_sb_presets / sizeof g_sb_presets[0]); }
const ClothPreset* softbody_preset_at(int i) { return i >= 0 && i < softbody_preset_count() ? &g_sb_presets[i] : NULL; }

bool softbody_apply_preset(SoftBodySettings* sb, const char* id) {
    if (!id) return false;
    if (strcmp(id, "JELLY") == 0) {
        sb->use_goal = false;
        sb->mass = 0.5f;
        sb->pull = sb->push = 0.3f;
        sb->damping = 0.1f;
        sb->shape_stiffness = 0.35f;
        sb->volume_stiffness = 0.7f;
        sb->friction = 0.2f;
    } else if (strcmp(id, "RUBBER") == 0) {
        sb->use_goal = false;
        sb->mass = 1.0f;
        sb->pull = sb->push = 0.9f;
        sb->damping = 0.3f;
        sb->shape_stiffness = 0.8f;
        sb->volume_stiffness = 0.5f;
        sb->friction = 0.3f;
    } else if (strcmp(id, "FLESH") == 0) {
        sb->use_goal = true;
        sb->goal_default = 0.75f;
        sb->goal_spring = 0.6f;
        sb->mass = 0.5f;
        sb->pull = sb->push = 0.4f;
        sb->damping = 0.6f;
        sb->shape_stiffness = 0.4f;
        sb->volume_stiffness = 0.6f;
        sb->friction = 0.5f;
    } else if (strcmp(id, "WATER_BALLOON") == 0) {
        sb->use_goal = false;
        sb->mass = 2.0f;
        sb->pull = sb->push = 0.2f;
        sb->damping = 0.05f;
        sb->shape_stiffness = 0.1f;
        sb->volume_stiffness = 1.0f;
        sb->friction = 0.1f;
    } else if (strcmp(id, "FOAM") == 0) {
        sb->use_goal = false;
        sb->mass = 0.2f;
        sb->pull = sb->push = 0.5f;
        sb->damping = 1.0f;
        sb->shape_stiffness = 0.6f;
        sb->volume_stiffness = 0.2f;
        sb->friction = 1.0f;
    } else return false;
    return true;
}

static const ClothPreset g_rope_presets[] = {
    { "ROPE", N_("Corda"), N_("Fibra trançada: flexível, pesada") },
    { "CABLE", N_("Cabo"), N_("Cabo elétrico: resiste a dobrar e torcer") },
    { "HOSE", N_("Mangueira"), N_("Grossa e elástica") },
    { "STRING", N_("Barbante"), N_("Fino e leve") },
};
int rope_preset_count(void) { return (int)(sizeof g_rope_presets / sizeof g_rope_presets[0]); }
const ClothPreset* rope_preset_at(int i) { return i >= 0 && i < rope_preset_count() ? &g_rope_presets[i] : NULL; }

bool rope_apply_preset(RopeSettings* r, const char* id) {
    if (!id) return false;
    if (strcmp(id, "ROPE") == 0) {
        r->kind = ROPE_KIND_ROPE;
        r->radius = 0.02f;
        r->mass_per_meter = 0.3f;
        r->bend_stiffness = 0.05f;
        r->twist_stiffness = 0.05f;
        r->damping = 0.05f;
    } else if (strcmp(id, "CABLE") == 0) {
        r->kind = ROPE_KIND_CABLE;
        r->radius = 0.008f;
        r->mass_per_meter = 0.1f;
        r->bend_stiffness = 0.4f;
        r->twist_stiffness = 0.5f;
        r->damping = 0.1f;
    } else if (strcmp(id, "HOSE") == 0) {
        r->kind = ROPE_KIND_HOSE;
        r->radius = 0.03f;
        r->mass_per_meter = 0.6f;
        r->bend_stiffness = 0.6f;
        r->twist_stiffness = 0.3f;
        r->damping = 0.15f;
    } else if (strcmp(id, "STRING") == 0) {
        r->kind = ROPE_KIND_CHAIN_LIKE;
        r->radius = 0.003f;
        r->mass_per_meter = 0.02f;
        r->bend_stiffness = 0.0f;
        r->twist_stiffness = 0.0f;
        r->damping = 0.02f;
    } else return false;
    return true;
}

// --- Settings by name ---

typedef enum PType { PT_INT, PT_FLOAT, PT_BOOL, PT_STR, PT_WEIGHTS } PType;
typedef struct PDef {
    const char* name;
    PType type;
    size_t off;
} PDef;

#define CO(f) offsetof(ClothSettings, f)
static const PDef g_cloth_params[] = {
    { "quality", PT_INT, CO(quality) },
    { "mass", PT_FLOAT, CO(mass) },
    { "air_damping", PT_FLOAT, CO(air_damping) },
    { "time_scale", PT_FLOAT, CO(time_scale) },
    { "tension_stiffness", PT_FLOAT, CO(tension_stiffness) },
    { "compression_stiffness", PT_FLOAT, CO(compression_stiffness) },
    { "shear_stiffness", PT_FLOAT, CO(shear_stiffness) },
    { "bending_stiffness", PT_FLOAT, CO(bending_stiffness) },
    { "tension_stiffness_max", PT_FLOAT, CO(tension_stiffness_max) },
    { "compression_stiffness_max", PT_FLOAT, CO(compression_stiffness_max) },
    { "shear_stiffness_max", PT_FLOAT, CO(shear_stiffness_max) },
    { "bending_stiffness_max", PT_FLOAT, CO(bending_stiffness_max) },
    { "tension_damping", PT_FLOAT, CO(tension_damping) },
    { "compression_damping", PT_FLOAT, CO(compression_damping) },
    { "shear_damping", PT_FLOAT, CO(shear_damping) },
    { "bending_damping", PT_FLOAT, CO(bending_damping) },
    { "pin_stiffness", PT_FLOAT, CO(pin_stiffness) },
    { "vertex_group_mass", PT_STR, CO(vertex_group_mass) },
    { "vertex_group_structural_stiffness", PT_STR, CO(vertex_group_structural_stiffness) },
    { "vertex_group_shear_stiffness", PT_STR, CO(vertex_group_shear_stiffness) },
    { "vertex_group_bending", PT_STR, CO(vertex_group_bending) },
    { "vertex_group_shrink", PT_STR, CO(vertex_group_shrink) },
    { "shrink_min", PT_FLOAT, CO(shrink_min) },
    { "shrink_max", PT_FLOAT, CO(shrink_max) },
    { "use_sewing_springs", PT_BOOL, CO(use_sewing_springs) },
    { "sewing_force_max", PT_FLOAT, CO(sewing_force_max) },
    { "use_dynamic_mesh", PT_BOOL, CO(use_dynamic_mesh) },
    { "use_pressure", PT_BOOL, CO(use_pressure) },
    { "uniform_pressure_force", PT_FLOAT, CO(uniform_pressure_force) },
    { "use_pressure_volume", PT_BOOL, CO(use_pressure_volume) },
    { "target_volume", PT_FLOAT, CO(target_volume) },
    { "pressure_factor", PT_FLOAT, CO(pressure_factor) },
    { "fluid_density", PT_FLOAT, CO(fluid_density) },
    { "vertex_group_pressure", PT_STR, CO(vertex_group_pressure) },
    { "use_collision", PT_BOOL, CO(use_collision) },
    { "distance_min", PT_FLOAT, CO(distance_min) },
    { "friction", PT_FLOAT, CO(friction) },
    { "collision_damping", PT_FLOAT, CO(collision_damping) },
    { "collision_quality", PT_INT, CO(collision_quality) },
    { "impulse_clamp", PT_FLOAT, CO(impulse_clamp) },
    { "use_self_collision", PT_BOOL, CO(use_self_collision) },
    { "self_distance_min", PT_FLOAT, CO(self_distance_min) },
    { "self_friction", PT_FLOAT, CO(self_friction) },
    { "self_impulse_clamp", PT_FLOAT, CO(self_impulse_clamp) },
    { "vertex_group_self_collisions", PT_STR, CO(vertex_group_self_collisions) },
    { "vertex_group_object_collisions", PT_STR, CO(vertex_group_object_collisions) },
    { "effector_weights", PT_WEIGHTS, CO(weights) },
    { "frame_start", PT_INT, CO(frame_start) },
    { "frame_end", PT_INT, CO(frame_end) },
    { "weft_scale", PT_FLOAT, CO(weft_scale) },
    { "iterations", PT_INT, CO(iterations) },
    { "use_gpu", PT_BOOL, CO(use_gpu) },
    { "wind_factor", PT_FLOAT, CO(wind_factor) },
    { "cache_budget_mb", PT_FLOAT, CO(cache_budget_mb) },
    { "use_tethers", PT_BOOL, CO(use_tethers) },
    // S20 (after the others: the older versions skip the names they do not know)
    { "tear_curve", PT_STR, CO(tear_curve) },
    { "vertex_group_tear", PT_STR, CO(vertex_group_tear) },
    { "tear_gap", PT_FLOAT, CO(tear_gap) },
    { "cut_frame", PT_INT, CO(cut_frame) },
    { "use_internal_springs", PT_BOOL, CO(use_internal_springs) },
    { "internal_spring_max_length", PT_FLOAT, CO(internal_spring_max_length) },
    { "internal_spring_max_diversion", PT_FLOAT, CO(internal_spring_max_diversion) },
    { "internal_tension_stiffness", PT_FLOAT, CO(internal_tension_stiffness) },
};
#undef CO

#define SO(f) offsetof(SoftBodySettings, f)
static const PDef g_sb_params[] = {
    { "mass", PT_FLOAT, SO(mass) },
    { "friction", PT_FLOAT, SO(friction) },
    { "speed", PT_FLOAT, SO(speed) },
    { "use_goal", PT_BOOL, SO(use_goal) },
    { "vertex_group_goal", PT_STR, SO(vertex_group_goal) },
    { "goal_default", PT_FLOAT, SO(goal_default) },
    { "goal_min", PT_FLOAT, SO(goal_min) },
    { "goal_max", PT_FLOAT, SO(goal_max) },
    { "goal_spring", PT_FLOAT, SO(goal_spring) },
    { "goal_friction", PT_FLOAT, SO(goal_friction) },
    { "use_edges", PT_BOOL, SO(use_edges) },
    { "pull", PT_FLOAT, SO(pull) },
    { "push", PT_FLOAT, SO(push) },
    { "damping", PT_FLOAT, SO(damping) },
    { "bend", PT_FLOAT, SO(bend) },
    { "shear", PT_FLOAT, SO(shear) },
    { "use_self_collision", PT_BOOL, SO(use_self_collision) },
    { "ball_size", PT_FLOAT, SO(ball_size) },
    { "vertex_group_spring", PT_STR, SO(vertex_group_spring) },
    { "vertex_group_mass", PT_STR, SO(vertex_group_mass) },
    { "effector_weights", PT_WEIGHTS, SO(weights) },
    { "frame_start", PT_INT, SO(frame_start) },
    { "frame_end", PT_INT, SO(frame_end) },
    { "shape_stiffness", PT_FLOAT, SO(shape_stiffness) },
    { "cluster_size", PT_FLOAT, SO(cluster_size) },
    { "volume_stiffness", PT_FLOAT, SO(volume_stiffness) },
    { "quality", PT_INT, SO(quality) },
    { "iterations", PT_INT, SO(iterations) },
    { "use_gpu", PT_BOOL, SO(use_gpu) },
    { "collision_distance", PT_FLOAT, SO(collision_distance) },
    { "cache_budget_mb", PT_FLOAT, SO(cache_budget_mb) },
};
#undef SO

#define RO(f) offsetof(RopeSettings, f)
static const PDef g_rope_params[] = {
    { "kind", PT_INT, RO(kind) }, // uint8_t: handled below
    { "radius", PT_FLOAT, RO(radius) },
    { "sides", PT_INT, RO(sides) },
    { "segment_length", PT_FLOAT, RO(segment_length) },
    { "mass_per_meter", PT_FLOAT, RO(mass_per_meter) },
    { "stretch_stiffness", PT_FLOAT, RO(stretch_stiffness) },
    { "bend_stiffness", PT_FLOAT, RO(bend_stiffness) },
    { "twist_stiffness", PT_FLOAT, RO(twist_stiffness) },
    { "damping", PT_FLOAT, RO(damping) },
    { "air_damping", PT_FLOAT, RO(air_damping) },
    { "use_collision", PT_BOOL, RO(use_collision) },
    { "use_self_collision", PT_BOOL, RO(use_self_collision) },
    { "friction", PT_FLOAT, RO(friction) },
    { "vertex_group_pin", PT_STR, RO(vertex_group_pin) },
    { "attach_start_object", PT_STR, RO(attach_start_object) },
    { "attach_end_object", PT_STR, RO(attach_end_object) },
    { "attach_start_bone", PT_STR, RO(attach_start_bone) },
    { "attach_end_bone", PT_STR, RO(attach_end_bone) },
    { "quality", PT_INT, RO(quality) },
    { "iterations", PT_INT, RO(iterations) },
    { "effector_weights", PT_WEIGHTS, RO(weights) },
    { "frame_start", PT_INT, RO(frame_start) },
    { "frame_end", PT_INT, RO(frame_end) },
    { "cache_budget_mb", PT_FLOAT, RO(cache_budget_mb) },
};
#undef RO

// Weights as "all,gravity,t1,t2,..." (the field types in PhysFieldType order)
static int weights_text(const PhysWeights* w, char* out, int cap) {
    int n = snprintf(out, (size_t)cap, "%g,%g", w->all, w->gravity);
    for (int t = 0; t < FIELD_TYPE_MAX && n < cap; t++) n += snprintf(out + n, (size_t)(cap - n), ",%g", w->type[t]);
    return n;
}
static bool weights_parse(PhysWeights* w, const char* v) {
    float vals[2 + FIELD_TYPE_MAX];
    int k = 0;
    const char* p = v;
    while (*p && k < 2 + FIELD_TYPE_MAX) {
        char* end;
        vals[k] = strtof(p, &end);
        if (end == p) break;
        k++;
        p = end;
        if (*p == ',') p++;
    }
    if (k < 2) return false;
    w->all = vals[0];
    w->gravity = vals[1];
    for (int t = 0; t + 2 < k; t++) w->type[t] = vals[t + 2];
    return true;
}

static int params_write(const void* base, const PDef* defs, int count, char* out, int cap, bool rope_kind) {
    int n = 0;
    if (cap > 0) out[0] = 0;
    for (int i = 0; i < count && n < cap - 1; i++) {
        const PDef* d = &defs[i];
        const char* p = (const char*)base + d->off;
        char val[256];
        switch (d->type) {
        case PT_INT:
            if (rope_kind && strcmp(d->name, "kind") == 0) snprintf(val, sizeof val, "%d", *(const uint8_t*)p);
            else snprintf(val, sizeof val, "%d", *(const int*)p);
            break;
        case PT_FLOAT: snprintf(val, sizeof val, "%.9g", *(const float*)p); break;
        case PT_BOOL: snprintf(val, sizeof val, "%d", *(const bool*)p ? 1 : 0); break;
        case PT_STR: { // spaces and separators escaped
            const char* s = p;
            int k = 0;
            for (; *s && k < (int)sizeof val - 4; s++) {
                if (*s == ';' || *s == '=' || *s == '%' || *s == ' ' || *s == '\n') k += snprintf(val + k, sizeof val - (size_t)k, "%%%02X", (unsigned char)*s);
                else val[k++] = *s;
            }
            val[k] = 0;
            break;
        }
        case PT_WEIGHTS: weights_text((const PhysWeights*)p, val, sizeof val); break;
        }
        n += snprintf(out + n, (size_t)(cap - n), "%s%s=%s", n ? ";" : "", d->name, val);
    }
    return n;
}

static bool param_set(void* base, const PDef* defs, int count, const char* name, const char* value, bool rope_kind) {
    for (int i = 0; i < count; i++) {
        const PDef* d = &defs[i];
        if (strcmp(d->name, name) != 0) continue;
        char* p = (char*)base + d->off;
        switch (d->type) {
        case PT_INT:
            if (rope_kind && strcmp(name, "kind") == 0) *(uint8_t*)p = (uint8_t)atoi(value);
            else *(int*)p = atoi(value);
            return true;
        case PT_FLOAT: *(float*)p = strtof(value, NULL); return true;
        case PT_BOOL: *(bool*)p = atoi(value) != 0 || strcmp(value, "true") == 0 || strcmp(value, "True") == 0; return true;
        case PT_STR: {
            int k = 0;
            for (const char* s = value; *s && k < TL_CLOTH_GROUP_LEN - 1; s++) {
                if (*s == '%' && s[1] && s[2]) {
                    char hx[3] = { s[1], s[2], 0 };
                    p[k++] = (char)strtol(hx, NULL, 16);
                    s += 2;
                } else p[k++] = *s;
            }
            p[k] = 0;
            return true;
        }
        case PT_WEIGHTS: return weights_parse((PhysWeights*)p, value);
        }
    }
    return false;
}

#define COUNT(a) ((int)(sizeof a / sizeof a[0]))
int cloth_settings_params(const ClothSettings* c, char* out, int cap) { return params_write(c, g_cloth_params, COUNT(g_cloth_params), out, cap, false); }
bool cloth_settings_set_param(ClothSettings* c, const char* name, const char* value) {
    return param_set(c, g_cloth_params, COUNT(g_cloth_params), name, value, false);
}
int softbody_settings_params(const SoftBodySettings* sb, char* out, int cap) { return params_write(sb, g_sb_params, COUNT(g_sb_params), out, cap, false); }
bool softbody_settings_set_param(SoftBodySettings* sb, const char* name, const char* value) {
    return param_set(sb, g_sb_params, COUNT(g_sb_params), name, value, false);
}
int rope_settings_params(const RopeSettings* r, char* out, int cap) { return params_write(r, g_rope_params, COUNT(g_rope_params), out, cap, true); }
bool rope_settings_set_param(RopeSettings* r, const char* name, const char* value) {
    return param_set(r, g_rope_params, COUNT(g_rope_params), name, value, true);
}

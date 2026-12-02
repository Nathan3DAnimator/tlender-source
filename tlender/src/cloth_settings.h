// The settings of the Cloth, Soft Body and Rope modifiers (kept in Modifier.cloth / .softbody / .rope: POD, copied by
// the undo and the duplicates, saved by name): Blender's ClothSettings, ClothCollisionSettings and SoftBodySettings
// with their defaults and RNA names, plus the Tlender extras last. cloth.h has the simulation.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "cloth_solver.h"
#include "physics.h"

#define TL_CLOTH_GROUP_LEN 64

// Blender's ClothSettings + ClothCollisionSettings (rna_cloth.cc names in the comments), with the Tlender extras last.
typedef struct ClothSettings {
    int quality;                    // quality: substeps per frame (5)
    float mass;                     // mass: kg per vertex (0.3)
    float air_damping;              // air_damping (1)
    float time_scale;               // time_scale (1)
    float tension_stiffness, compression_stiffness, shear_stiffness, bending_stiffness;     // 15, 15, 5, 0.5
    float tension_stiffness_max, compression_stiffness_max, shear_stiffness_max, bending_stiffness_max; // with the groups
    float tension_damping, compression_damping, shear_damping, bending_damping;             // 5, 5, 5, 0.5
    float pin_stiffness;            // pin_stiffness (1)
    char vertex_group_mass[TL_CLOTH_GROUP_LEN];                 // the pin group (Blender's name)
    char vertex_group_structural_stiffness[TL_CLOTH_GROUP_LEN];
    char vertex_group_shear_stiffness[TL_CLOTH_GROUP_LEN];
    char vertex_group_bending[TL_CLOTH_GROUP_LEN];
    char vertex_group_shrink[TL_CLOTH_GROUP_LEN];
    float shrink_min, shrink_max;   // shrink_min, shrink_max (0: none; negative inflates)
    bool use_sewing_springs;        // the loose edges pull their vertices together
    float sewing_force_max;         // sewing_force_max (0: no limit)
    bool use_dynamic_mesh;          // the rest shape follows the input every frame
    bool use_pressure;              // use_pressure (balloons, cushions)
    float uniform_pressure_force;   // uniform_pressure_force (Pa, 0)
    bool use_pressure_volume;       // use_pressure_volume: the target volume instead of the rest one
    float target_volume;            // target_volume (m^3)
    float pressure_factor;          // pressure_factor (1)
    float fluid_density;            // fluid_density (kept for files)
    char vertex_group_pressure[TL_CLOTH_GROUP_LEN];
    // collision_settings
    bool use_collision;             // use_collision (true)
    float distance_min;             // distance_min (0.015 m)
    float friction;                 // friction (5)
    float collision_damping;        // damping (0)
    int collision_quality;          // collision_quality (2; kept for files: the contacts are solved every iteration)
    float impulse_clamp;            // impulse_clamp (0)
    bool use_self_collision;        // use_self_collision (false)
    float self_distance_min;        // self_distance_min (0.015 m)
    float self_friction;            // self_friction (5)
    float self_impulse_clamp;
    char vertex_group_self_collisions[TL_CLOTH_GROUP_LEN];
    char vertex_group_object_collisions[TL_CLOTH_GROUP_LEN];
    PhysWeights weights;            // effector_weights
    int frame_start, frame_end;     // point_cache.frame_start / frame_end (1, 250)
    // Tlender
    float weft_scale;               // the weft's (UV v) stiffness relative to the warp's (u): 1 isotropic
    int iterations;                 // solver iterations per substep (4; the substeps grow with extreme stiffness)
    bool use_gpu;                   // run on the GPU when there is one (true)
    float wind_factor;              // how much the force fields push on the faces (1)
    float cache_budget_mb;          // memory of the real time cache (1024)
    bool use_tethers;               // long range attachments to the pins: hanging cloth does not over-stretch (true)
    // S20: tearing along a path, cutting, internal springs (cloth_tear.h)
    char tear_curve[TL_CLOTH_GROUP_LEN];        // a curve (or any object with edges) by name: the cloth's edges under it are the path
    char vertex_group_tear[TL_CLOTH_GROUP_LEN]; // ...and the edges between the vertices of this group
    float tear_gap;                 // m: a place of the path tears when its two sides are pulled this far apart (0: never by force)
    int cut_frame;                  // from this frame on the whole path is cut (0: no cut)
    bool use_internal_springs;      // Blender's internal springs: across the volume of a closed mesh (false)
    float internal_spring_max_length;    // 0: no limit
    float internal_spring_max_diversion; // radians from the inward normal (0.785)
    float internal_tension_stiffness;    // 15, in the units of tension_stiffness
} ClothSettings;

// Blender's SoftBodySettings (the ones the Tlender soft body uses) plus the Tlender extras.
typedef struct SoftBodySettings {
    float mass;                     // mass (1 kg per vertex)
    float friction;                 // friction: the air friction (0.5)
    float speed;                    // speed (1)
    bool use_goal;                  // use_goal (true): springs to the animated shape
    char vertex_group_goal[TL_CLOTH_GROUP_LEN];
    float goal_default;             // goal_default (0.7)
    float goal_min, goal_max;       // 0, 1
    float goal_spring;              // goal_spring (0.5)
    float goal_friction;            // goal_friction (0)
    bool use_edges;                 // use_edges (true)
    float pull, push;               // pull, push (0.5)
    float damping;                  // damping (0.5)
    float bend;                     // bend (0)
    float shear;                    // shear (1)
    bool use_self_collision;        // use_self_collision (false)
    float ball_size;                // ball_size (0.49)
    char vertex_group_spring[TL_CLOTH_GROUP_LEN];
    char vertex_group_mass[TL_CLOTH_GROUP_LEN];
    PhysWeights weights;
    int frame_start, frame_end;
    // Tlender: the volume (shape matching clusters and pressure)
    float shape_stiffness;          // 0..1: how hard the clusters keep their shape (0.5)
    float cluster_size;             // the clusters' radius relative to the object's size (0.25)
    float volume_stiffness;         // 0..1: the pressure that keeps the volume (0.5)
    int quality;                    // substeps (5)
    int iterations;                 // 8
    bool use_gpu;
    float collision_distance;       // 0.01 m
    float cache_budget_mb;
} SoftBodySettings;

// A rope / cable / hose (Tlender; Cosserat rods): a mesh object whose loose edges are the rope's center lines.
typedef enum RopeKind { ROPE_KIND_ROPE = 0, ROPE_KIND_CABLE, ROPE_KIND_HOSE, ROPE_KIND_CHAIN_LIKE } RopeKind;
typedef struct RopeSettings {
    uint8_t kind;                   // RopeKind (the preset it came from)
    float radius;                   // m (0.02)
    int sides;                      // the tube's sides (8; 0: no tube, the line itself)
    float segment_length;           // the simulation's resampling (0: the edges as they are)
    float mass_per_meter;           // kg/m (0.2)
    float stretch_stiffness;        // 0..1 (1)
    float bend_stiffness;           // 0..1 (0.1)
    float twist_stiffness;          // 0..1 (0.1)
    float damping;                  // 0..1 (0.05)
    float air_damping;              // (0.1)
    bool use_collision, use_self_collision;
    float friction;                 // 0.5
    char vertex_group_pin[TL_CLOTH_GROUP_LEN]; // pinned points (follow the input)
    char attach_start_object[TL_CLOTH_GROUP_LEN], attach_end_object[TL_CLOTH_GROUP_LEN]; // the ends follow these objects (by name)
    char attach_start_bone[TL_CLOTH_GROUP_LEN], attach_end_bone[TL_CLOTH_GROUP_LEN];
    int quality;                    // substeps (10)
    int iterations;                 // 4
    PhysWeights weights;
    int frame_start, frame_end;
    float cache_budget_mb;
} RopeSettings;

void cloth_settings_defaults(ClothSettings* c);
void softbody_settings_defaults(SoftBodySettings* sb);
void rope_settings_defaults(RopeSettings* r);

// The material of the solver from the settings: Blender's units (springs scaled by the average edge, masses per
// vertex, frame-based time) to SI. avg_edge: the mean length of the mesh's edges (world space).
ClothMaterial cloth_material_from_settings(const ClothSettings* c, float avg_edge);
ClothMaterial softbody_material_from_settings(const SoftBodySettings* sb, float avg_edge, float size);

// Presets: Blender's (Cotton, Denim, Leather, Rubber, Silk) and the Tlender ones. id: "COTTON", "DENIM"...
typedef struct ClothPreset {
    const char* id;
    const char* name;  // msgid
    const char* hint;  // msgid
} ClothPreset;
int cloth_preset_count(void);
const ClothPreset* cloth_preset_at(int i);
bool cloth_apply_preset(ClothSettings* c, const char* id);
int softbody_preset_count(void);
const ClothPreset* softbody_preset_at(int i);
bool softbody_apply_preset(SoftBodySettings* sb, const char* id);
int rope_preset_count(void);
const ClothPreset* rope_preset_at(int i);
bool rope_apply_preset(RopeSettings* r, const char* id);

// Settings by Blender's RNA names ("quality=5;mass=0.3;...": the modifier params of the .tlend and the tests).
int cloth_settings_params(const ClothSettings* c, char* out, int cap);
bool cloth_settings_set_param(ClothSettings* c, const char* name, const char* value);
int softbody_settings_params(const SoftBodySettings* sb, char* out, int cap);
bool softbody_settings_set_param(SoftBodySettings* sb, const char* name, const char* value);
int rope_settings_params(const RopeSettings* r, char* out, int cap);
bool rope_settings_set_param(RopeSettings* r, const char* name, const char* value);


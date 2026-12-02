// Settings of the rig physics (rigphys.h): the dynamics of bone chains (jiggle / spring bones that collide with
// other bones and with the meshes) and the muscles and fat of a character (a deformer after the Armature modifier).
// Plain data, no dependencies: armature.h keeps the per-bone and per-armature settings, modifier.h the modifier's.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// What a bone simulates (BoneDynamics.mode; the Bone Simulation tab picks it per bone). A chain and a hanging bone have
// their tail simulated with the head on the parent; a jiggle bone also has its head on a spring around the animated
// head (it lags, overshoots and settles: fat, belly, breast). Hanging only differs by its presets (stiffness 0, free).
typedef enum BoneSimMode { BSIM_CHAIN = 0, BSIM_JIGGLE, BSIM_HANG, BSIM_MODE_COUNT } BoneSimMode;

// Dynamics of a bone (Bone.dyn): its tail is simulated (Verlet, positions) while its head follows the parent, pulled
// back toward the animated pose, kept in a cone around it, colliding as a capsule.
typedef struct BoneDynamics {
    bool enabled;          // the bone's tail is simulated
    bool collide_bones;    // its capsule collides with the capsules of the other bones
    bool collide_mesh;     // and with the meshes (the skinned part of its own chain is ignored)
    bool collider;         // a bone that is not simulated still is an obstacle with its capsule (radius > 0)
    float stiffness;       // 0..1: how much of the way back to the animated pose per frame (at 24 fps)
    float damping;         // 0..1: speed lost per frame (at 24 fps)
    float gravity;         // factor of the scene's gravity
    float inertia;         // 0..1: 1 keeps the momentum in world space (the character's motion), 0 follows rigidly
    float drag;            // 0..1: air drag
    float angle_limit;     // radians: the cone around the animated direction (pi: free)
    float radius;          // m: the capsule's radius (also the collision radius of a collider bone)
    float wind;            // factor of the force fields (wind, turbulence...)
    int mode;              // BoneSimMode (.tlend v86: this and the jiggle go in the "bonesim" line)
    float jiggle_freq;     // Hz of the head's spring (jiggle)
    float jiggle_damping;  // damping ratio of the head's spring (0 rings, 1 settles without overshooting)
    float jiggle_range;    // the head's largest offset from the animated one (bone lengths)
    float jiggle_gravity;  // factor of the gravity on the head's spring (the sag)
    // Last: what the output blends, not what the simulation computes. Left out of the setup's key (a keyed value never
    // rebuilds the simulation) and of the frames' inputs (the cached states stay valid when it changes).
    float influence;       // 0..1, keyable (bone property "sim_influence"): 0 animated, 1 simulated
} BoneDynamics;

// Muscle and fat of a bone (Bone.tissue), read by the Muscles & Fat modifier (rigphys_tissue.c). The muscle bulges
// across the bone when it contracts (the child bending toward the muscle's side, or the activation), keeping its
// volume (it thins when stretched and shortens along the bone); the skin over it slides toward its belly. The fat is a
// damped spring the bone carries: it lags, overshoots and settles (jiggle) and sags with the change of gravity.
typedef struct BoneTissue {
    float muscle;          // 0..2: bulge at full contraction (fraction of the distance to the bone)
    float flex;            // gain of the contraction from the child's bend toward the muscle's side
    float activation;      // 0..1, keyable (bone property "tissue_activation"): tension without bending
    float volume;          // 0..1: volume preservation (thins when stretched)
    float slide;           // 0..1: skin slide toward the belly when contracting
    float center, length;  // the muscle along the bone (0 head .. 1 tail), its length (fraction of the bone)
    float side, spread;    // radians around the bone's Y axis (0: +Z, pi/2: +X); 0..1 (1: all around)
    float fat;             // 0..1: amount of the jiggle
    float fat_center;      // along the bone (0..1)
    float fat_radius;      // bone lengths
    float fat_offset;      // the center moved toward the side (bone lengths)
    float fat_freq;        // Hz of the spring
    float fat_damping;     // damping ratio 0..1
    float fat_gravity;     // 0..1: sag by the change of the gravity's direction (lying down, upside down)
    float fat_max;         // largest offset (fraction of the radius)
} BoneTissue;

// The dynamics of an armature (Armature.dyn): the switch, the solver and what it collides with.
typedef struct ArmDynamics {
    bool enabled;
    bool collide_own;      // the meshes this armature deforms (each chain ignores its own skinned part)
    bool collide_others;   // the objects with Collision (Physics tab)
    bool show_capsules;    // the viewport draws the capsules
    int substeps;          // per frame (8)
    int iterations;        // collision passes per substep (2)
    float gravity;         // factor of the scene's gravity (1)
    float wind;            // factor of the force fields (1)
    float margin;          // m: extra distance kept from the meshes
    float exclude_weight;  // a triangle with a vertex weighted this much to a bone of the chain is ignored by it
    float time_scale;      // 1
    // Last (.tlend v86 "armsim" line): the layers over the simulation, left out of the setup's key.
    float influence;       // 0..1, keyable (armature object property "sim_influence"): times each bone's
    bool show_animated;    // shows only the Animated layer (the keys); the simulation keeps its cache
    bool baked_keys;       // the simulation is baked into keys on the layer bake_layer (the solver stays off)
    char bake_layer[64];   // the animation layer of those keys (Undo Bake removes it)
} ArmDynamics;

// The Muscles & Fat modifier (Modifier.tissue): global factors over the bones' settings.
typedef struct TissueSettings {
    float muscle;          // 1: the bulges
    float fat;             // 1: the jiggle
    float slide;           // 1: the skin slide
    float time_scale;      // 1
    int substeps;          // per frame for the jiggle (4)
    bool show_regions;     // the viewport draws the muscles and the fat regions
} TissueSettings;

// Presets of a bone's muscle and fat (rigphys_presets: the Bone tab and the modifier apply them to the selected bones).
typedef enum TissuePreset {
    TISSUE_PRESET_NONE = 0, TISSUE_PRESET_ATHLETE, TISSUE_PRESET_FAT, TISSUE_PRESET_FLABBY, TISSUE_PRESET_BREAST,
    TISSUE_PRESET_BELLY, TISSUE_PRESET_MUSCLE_ONLY, TISSUE_PRESET_COUNT
} TissuePreset;

// Presets of a bone's dynamics; each one is for a mode (bone_dynamics_preset_mode) and sets it.
typedef enum DynPreset {
    DYN_PRESET_SOFT = 0, DYN_PRESET_CAPE, DYN_PRESET_HAIR, DYN_PRESET_TAIL, DYN_PRESET_ANTENNA, DYN_PRESET_CHAIN,
    DYN_PRESET_JIGGLE_FAT, DYN_PRESET_JIGGLE_BELLY, DYN_PRESET_JIGGLE_BREAST, DYN_PRESET_JIGGLE_FIRM, // jiggle
    DYN_PRESET_ROPE, DYN_PRESET_EARS,                                                                 // chain
    DYN_PRESET_EARRING, DYN_PRESET_BAG, DYN_PRESET_PENDANT,                                           // hanging
    DYN_PRESET_COUNT
} DynPreset;

void bone_dynamics_defaults(BoneDynamics* d);  // off, with sane values for when it is turned on
void bone_tissue_defaults(BoneTissue* t);      // no muscle, no fat
void arm_dynamics_defaults(ArmDynamics* d);
void tissue_settings_defaults(TissueSettings* t);
// Applies a preset (the bone's length gives the radius of the capsule).
void bone_dynamics_preset(BoneDynamics* d, int preset, float bone_length);
void bone_tissue_preset(BoneTissue* t, int preset);
const char* bone_dynamics_preset_name(int preset); // msgid
int bone_dynamics_preset_mode(int preset);         // the BoneSimMode it is for
const char* bone_sim_mode_name(int mode);          // msgid
const char* bone_tissue_preset_name(int preset);   // msgid

// Rigid body operators without UI (rigidbody_ops.c): Blender's Object > Rigid Body menu (add, remove, change shape,
// calculate mass, copy from active, connect, apply transformation, bake to keyframes), chains and the presets of
// Add > Simulation > Rigid Bodies. Each works on a Scene; the app pushes the undo steps.
#pragma once
#include <stdbool.h>

#include "math3d.h"

struct Scene;
struct Mesh;

// Add Active / Add Passive on the selected mesh and curve objects (Blender's defaults: active Convex Hull, passive
// Mesh). Returns how many got a rigid body.
int rigid_ops_add(struct Scene* s, int type);
// Remove Rigid Body from the selected (and the constraints that used them). Returns how many.
int rigid_ops_remove(struct Scene* s);
int rigid_ops_set_shape(struct Scene* s, int shape); // Change Shape of the selected bodies
// Calculate Mass: density (kg/m^3) x the volume of each selected body's shape. Returns how many.
int rigid_ops_calc_mass(struct Scene* s, float density);
// Blender's material densities of Calculate Mass (index 0 is Custom: 1 kg/m^3).
int rigid_density_count(void);
const char* rigid_density_name(int i); // msgid
float rigid_density_value(int i);
int rigid_ops_copy_from_active(struct Scene* s);
// Connect (Blender's): a constraint between the selected bodies, each on a new empty "Constraint" at the pivot.
// pattern 0: selected to active, 1: chain by distance from the active. pivot 0: centre, 1: active, 2: selected.
int rigid_ops_connect(struct Scene* s, int type, int pivot, int pattern);
// Apply Transformation: the selected simulated objects keep where the simulation has them now.
int rigid_ops_apply_transform(struct Scene* s);
// Bake To Keyframes: location/rotation keys of the selected active bodies every `step` frames from start to end,
// then the rigid bodies go (as Blender). Returns the objects baked.
int rigid_ops_bake_to_keys(struct Scene* s, int start, int end, int step);
// A rigid body constraint owned by the object (the Physics tab's Rigid Body Constraint button): its index, -1.
int rigid_constraint_of_owner(const struct Scene* s, int object);
int rigid_ops_constraint_on(struct Scene* s, int object, int type);
void rigid_ops_constraint_off(struct Scene* s, int object);

// Chains: links from `from` to `to` (or along the curve object `curve`), each a body. interlocked: real links that
// hold by colliding with each other (a compound of convex sectors per link); else capsule links on point joints
// (faster and steadier). The ends are pinned to anchor_a / anchor_b (objects, -1 free; anchor_a -1 with pin_start:
// the world).
typedef struct RigidChainSettings {
    vec3 from, to;
    int curve;            // a curve object to follow (-1: the segment from -> to)
    int links;            // 0: from the length and the link length
    float link_length;    // outer length of a link (m)
    float thickness;      // the wire's diameter (m)
    float mass;           // per link (kg)
    bool interlocked;
    int anchor_a, anchor_b;
    bool pin_start, pin_end;
} RigidChainSettings;
void rigid_chain_defaults(RigidChainSettings* c);
// The link mesh: an oval ring (long axis Z, in the XZ plane), the wire swept along a stadium.
void rigid_chain_link_mesh(struct Mesh* m, float length, float width, float thickness);
// The mass of one steel-like link of that size (kg) at the density (kg/m^3): its wire along the centre line
float rigid_chain_link_mass(float length, float thickness, float density);
// Returns the first link's object index (the links are selected), -1.
int rigid_ops_add_chain(struct Scene* s, const RigidChainSettings* c);

// Presets (Add > Simulation > Rigid Bodies), built around `at` (the 3D cursor). Return the main object, -1.
enum {
    RIGID_PRESET_DOMINOES = 0, RIGID_PRESET_BOX_STACK, RIGID_PRESET_FALLING_SPHERES, RIGID_PRESET_DEMOLITION,
    RIGID_PRESET_HANGING_CHAIN, RIGID_PRESET_CHAIN, RIGID_PRESET_COUNT
};
int rigid_preset_build(struct Scene* s, int preset, vec3 at);
const char* rigid_preset_name(int preset); // msgid
const char* rigid_preset_hint(int preset); // msgid

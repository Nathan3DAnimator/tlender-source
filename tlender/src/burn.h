// Burning and the wet layer (S4, 2026-10-27): the Burn and Wet Layer modifiers (surface_fx_settings.h).
//
// Burn: a fire front spreads over the surface from where it starts (an object, a vertex group, the flames of the smoke
// domains, the embers of other burning objects). The front is an event driven Dijkstra over the mesh's edges: each
// vertex gets an ignition time, the edge's world length over the front's speed there (noise, fuel, wetness, faster
// upward). The ignition times are the whole state: a vertex has ignited at time t when its time is <= t, so any earlier
// frame shows from the same array (no frame cache), and the front only moves on past the last frame stepped. From the
// age of each vertex (t - ignition) the stage writes the point attributes the shaders read:
//   "char"        0..1  scorched to charred (the scorch ring ahead of the front, black behind it)
//   "ember"       0..1  the glow (the front, the burning part; consume: the rim before the hole)
//   "burn"        0..1  consumed (past one half the material is gone; consume mode only)
//   "temperature" K     300 to the ember temperature
// Consume mode also removes the faces burnt away (remove_faces) and curls the burning edge (curl). The burning front
// feeds the smoke domains as an emitter (burn_fire_sources, read by smoke_sim.c) and the hot points of every burning
// object ignite what is close to them.
//
// Wet layer: reads the wetness attribute (the liquids write "wetness"), keeps it drying over dry_time and writes
// "wet_layer"; with the Burn layer the object's materials are drawn with the Wet Layer / Burnt nodes over them
// (surface_layers.c, render.c).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"
#include "surface_fx_settings.h"

struct Scene;
struct Mesh;
struct Modifier;

void burn_settings_defaults(BurnSettings* b);
void wetlayer_settings_defaults(WetLayerSettings* w);
uint32_t burn_new_uid(void);

void burn_register(void); // the stages (MOD_BURN, MOD_WET_LAYER) and the SimType "BURN" (sim_registry.c)

// Adds a Burn modifier to a mesh object (consume: paper), its ignition at the object `ignite` (-1: none); returns the
// stack index or -1.
int burn_add(struct Scene* s, int object, int mode, int ignite);
int wetlayer_add(struct Scene* s, int object);

// The object's modifiers (NULL / -1 without)
const BurnSettings* burn_settings_of(const struct Scene* s, int object);
const WetLayerSettings* wetlayer_settings_of(const struct Scene* s, int object);

// Forgets the state of the object's burn (-1: every one): it burns again from the start.
void burn_reset(struct Scene* s, int object);

// The fire of the burning objects into the smoke domains: hot points (world) with a weight, valid until the next
// evaluation. Returns the number of burning objects that emit (out: a malloc'd array of them, freed by the caller with
// burn_fire_sources_free).
typedef struct BurnFire {
    int object;
    vec3* points;
    int count;
    float radius;     // m around each point
    float amount;     // the modifier's fire_amount times how much of it burns
} BurnFire;
int burn_fire_sources(struct Scene* s, BurnFire** out);
void burn_fire_sources_free(BurnFire* f, int count);
// Changes when a burning object's fire emission settings change (the smoke domains' cache key).
uint64_t burn_fire_key(const struct Scene* s);

// Statistics of an object's burn (the panel): vertices ignited, burning, burnt, last step's milliseconds.
typedef struct BurnStats {
    int verts, ignited, burning, consumed;
    int frame;
    double ms;
} BurnStats;
bool burn_stats(const struct Scene* s, int object, BurnStats* out);

// --- Tests --------------------------------------------------------------------------------------------------------------
// The ignition times of the object's runtime (NULL before its first evaluation), the count in *n.
const float* burn_ignition_times(const struct Scene* s, int object, int* n);
// The attributes' values of a vertex at age a (s since it ignited; < 0: not yet) for the settings.
void burn_attrs_at(const BurnSettings* b, float age, float fuel_weight, float* chr, float* ember, float* burn);

// --- Presets ------------------------------------------------------------------------------------------------------------
// A sheet of paper standing at `at` (21 x 29.7 cm, 70 x 100 quads, a paper material) burning like paper from its lower
// corner (an ignition empty there); returns the paper object.
int burn_preset_paper(struct Scene* s, vec3 at);
// A log lying at `at` (11 cm radius, 80 cm, a wood material) charring from under one end; returns the log.
int burn_preset_log(struct Scene* s, vec3 at);
// Object > Quick Effects > Burn / Burn Like Paper: the Burn modifier with an ignition empty at the object's lowest
// point, its distances from the object's size; returns the modifier's index or -1.
int burn_quick(struct Scene* s, int object, int mode);

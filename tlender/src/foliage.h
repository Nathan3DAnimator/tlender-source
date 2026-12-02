// Foliage (the physics wave): trees, bushes and grass that sway in the wind, get pushed aside, and break.
//
// A plant is a mesh object with a skeleton: segments (rods) from the root to the tips, each a joint on its parent with
// a bending spring (stiffness E*I/L of a round rod of its radius: stiff trunk, soft tips), the inertia of everything
// above it, and damping. The vertices follow their segment (the leaves are cards on the last twigs). Generated plants
// (Add > Simulation > Vegetation) know their skeleton; an existing mesh gets one detected from its shape (a level set
// skeleton: bands of geodesic distance from its lowest part, a node per connected part of each band).
//
// The simulation (SimType "FOLIAGE", GEOMETRY stage: it writes the plant's deformed mesh): the force fields of the
// scene (physics.h's world: Wind with gusts, Turbulence...) push the segments and the leaves (drag on their area), the
// colliders push the branches out of them (a character walking through a bush), a branch whose bending moment passes
// its wood's strength breaks off and falls as a free body, leaves come loose and float down. Deterministic, cached per
// frame (the timeline's jumps replay the frames in between), baked like the other simulations.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "math3d.h"

struct Scene;

#define TL_FOLIAGE_NAME_LEN 64

typedef enum PlantShape { PLANT_TREE = 0, PLANT_BUSH = 1, PLANT_GRASS = 2, PLANT_MESH = 3, PLANT_SHAPE_COUNT } PlantShape;

typedef struct FoliageGen {
    uint8_t shape;          // PlantShape (the generator; PLANT_MESH: the object's own mesh)
    int seed;               // 0
    float height;           // trunk height / stems / blades (m): tree 6, bush 1.2, grass 0.35
    float radius;           // trunk base radius (m): 0.18
    int levels;             // branch levels below the trunk (3)
    int branches;           // children of a branch (5; fewer at each level)
    float branch_angle;     // radians from the parent (0.75)
    float length_ratio;     // child length / parent (0.55)
    float taper;            // tip radius / base radius of a branch (0.45)
    float gnarl;            // 0..1: crookedness (0.25)
    float upward;           // 0..1: branches bend up (0.25)
    int segments;           // segments of the trunk (6; fewer per level)
    int sides;              // tube sides (8)
    int leaves;             // leaves per twig (8)
    float leaf_size;        // m (0.16)
    float leaf_aspect;      // width / length (0.55)
    float area;             // grass: the patch's side (m) (2); bush: spread of the stems (0.4)
    int count;              // grass blades / bush stems (400 / 6)
} FoliageGen;

typedef struct FoliagePhys {
    float stiffness;        // multiplier of the wood's bending stiffness (1)
    float elasticity;       // wood's Young modulus (GPa) (10)
    float damping;          // damping ratio (0.12)
    float density;          // wood (kg/m^3) (700)
    float leaf_density;     // kg per m^2 of leaf (0.25)
    float drag;             // aerodynamic response to the force fields (1)
    float gust;             // 0..: gusts on top of the fields (0.6)
    float gust_freq;        // Hz (0.25)
    float flutter;          // leaf flutter (radians at full wind) (0.5)
    float flutter_freq;     // Hz (3)
    bool collide;           // colliders push the branches (true)
    bool breakable;         // branches break under their bending moment (false)
    float strength;         // breaking stress of the wood (MPa) (40)
    float leaf_hold;        // force that tears a leaf off (N) (0.6)
    float hit_impulse;      // a rigid body contact on the plant above this (N*s) breaks every branch off (0: never)
    int substeps;           // per frame (4)
    float lod_distance;     // farther than this from the scene camera: half rate, no flutter (0: off)
} FoliagePhys;

typedef struct FolSegment {
    vec3 head;              // rest pivot (object space)
    vec3 dir;               // rest direction (unit)
    float length;
    float r0, r1;           // radius at the head and at the tip
    int parent;             // -1: rooted
    int level;              // 0 trunk / stems / blades, 1 branches...
} FolSegment;

typedef struct FolLeaf {
    int segment;
    vec3 pos;               // rest centre (object space)
    vec3 axis;              // rest length direction (unit)
    vec3 normal;            // rest face normal (unit)
    float size;             // length (m)
    float phase;            // flutter phase (radians)
} FolLeaf;

typedef struct FoliagePlant {
    char object[TL_FOLIAGE_NAME_LEN];
    char trunk_object[TL_FOLIAGE_NAME_LEN]; // a destructible trunk: its dynamic fracture breaks the branches off ("")
    FoliageGen gen;
    FoliagePhys phys;
    FolSegment* seg;
    int seg_count;
    FolLeaf* leaf;
    int leaf_count;
    // per vertex of the mesh: its segment (bit 31 set: a leaf index); made with the mesh, NULL until bound
    uint32_t* bind;
    uint32_t bind_count;
} FoliagePlant;

typedef struct FoliageData {
    FoliagePlant* items;
    int count, cap;
    uint32_t revision;
    struct FoliageRuntime* rt;  // runtime: not copied, not saved
} FoliageData;

void foliage_gen_defaults(FoliageGen* g, int shape);
void foliage_phys_defaults(FoliagePhys* p, int shape);
const char* foliage_shape_name(int shape); // msgid
int foliage_gen_params(const FoliageGen* g, char* out, int cap);
void foliage_gen_set_params(FoliageGen* g, const char* list);
int foliage_phys_params(const FoliagePhys* p, char* out, int cap);
void foliage_phys_set_params(FoliagePhys* p, const char* list);

FoliageData* foliage_data(struct Scene* s);   // made on first use
void foliage_data_free(FoliageData* d);
FoliageData* foliage_data_copy(const FoliageData* d);
int foliage_find(const struct Scene* s, int object); // the plant of an object (-1)
const FoliagePlant* foliage_get(const struct Scene* s, int index);
FoliagePlant* foliage_get_mut(struct Scene* s, int index);

// A new plant object at `at` from the generator (a mesh with bark and leaf slots and materials). Returns the object
// index or -1.
int foliage_add_plant(struct Scene* s, const FoliageGen* g, const FoliagePhys* p, vec3 at);
// The plant's mesh made again from its generator settings (same object; generated plants only).
bool foliage_regenerate(struct Scene* s, int index);
// An existing mesh object becomes a plant: its skeleton detected (bands of `band` m of geodesic height from its
// lowest part; 0: an eighth of its height). Returns the plant index or -1.
int foliage_make_plant(struct Scene* s, int object, const FoliagePhys* p, float band);
void foliage_remove(struct Scene* s, int index);
void foliage_object_renamed(struct Scene* s, const char* old_name, const char* new_name);
// Breaks every branch off and drops the leaves at the next simulated frame ("destroy the tree").
void foliage_destroy(struct Scene* s, int index);

// The current world position of a segment's tip (tests, drawing) and its bend angle (radians); false when unknown.
bool foliage_segment_state(const struct Scene* s, int index, int segment, vec3* tip, float* angle);
typedef struct FoliageStats {
    int segments, leaves, broken, falling_leaves, bodies, frames_cached;
    size_t memory;
    double ms_step;
} FoliageStats;
void foliage_stats(const struct Scene* s, int index, FoliageStats* out);
// The natural frequency (Hz) of a segment's joint as the simulation sets it (tests).
float foliage_segment_frequency(const struct Scene* s, int index, int segment);

void foliage_sim_register(void); // sim_registry.c

// .tlend v43: the optional block "foliage <count>" after the destruction block, ended by "fend". Load gets the header
// line in *line.
void foliage_save(FILE* f, const struct Scene* s);
bool foliage_load(FILE* f, char** line, size_t* cap, struct Scene* s);

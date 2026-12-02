// Destruction (the physics wave): fractured objects whose pieces are rigid bodies glued together, damage that spreads,
// clusters that break into smaller pieces under stronger impacts, pieces asleep until hit, dynamic fracture (the whole
// object until an impact, then its pre-fractured pieces swap in), debris, and a public list of break events (smoke,
// dust and particles read it).
//
// Data (Scene.destruction, made on first use; saved in the .tlend v43 block "destruction", copied by undo):
//   a Destructible per fractured object: the fracture settings (fracture.h), the glue settings, the pieces (objects by
//   name, their rest matrix relative to the source object) and the glue records. The pieces are mesh objects with a
//   rigid body (rigidbody.h) whose `cluster` is the destructible's id; the glue are RigidWorld constraints (FIXED,
//   breakable) whose `group` is DESTR_GROUP(id, level). The solver breaks glue by impulse; this simulation (SimType
//   "DESTRUCTION", TRANSFORMS stage, after the rigid bodies) lowers the thresholds around breaks and impacts (damage),
//   wakes the pieces (Blender's animated "Dynamic"), swaps in the pieces of a dynamic fracture and spawns the debris,
//   with its own per frame cache so the timeline's jumps restore the same state.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "fracture.h"
#include "math3d.h"

struct Scene;

#define TL_DESTR_NAME_LEN 64
#define DESTR_GROUP(id, level) ((uint32_t)(id) << 8 | (uint32_t)((level) & 0xff))
#define DESTR_GROUP_ID(group) ((group) >> 8)

typedef struct DestrGlue {
    float strength;         // breaking impulse per m^2 of contact (N*s/m^2), 0: unbreakable (200)
    float cluster_strength; // times stronger inside a cluster: clusters break off first, then apart (4)
    int clusters;           // first level clusters by proximity (0: the recursion's own, else none)
    float damage_spread;    // 0..1: a break weakens the glue within damage_radius by this much (0.35)
    float damage_radius;    // m (0: twice the mean piece size)
    float impact_damage;    // 0..1: a contact's impulse over a glue's threshold weakens it by this share (0.5)
    bool activate_on_hit;   // the pieces are not dynamic until a break or a contact touches them (true)
    float activate_impulse; // N*s a contact needs to wake a piece (0.5)
    float anchor_height;    // pieces whose bottom is within this of the lowest piece stay passive (0: none)
    bool dynamic;           // the object stays whole until an impact breaks it: its pieces swap in (false)
    float dynamic_impulse;  // N*s that breaks it (5)
    float density;          // kg/m^3 of the pieces (2400: concrete)
    float friction, restitution;
    // Debris: small chips thrown at each break (the debris object's mesh, simulated with physics.h's world)
    bool debris;            // true
    int debris_per_break;   // 6
    float debris_size;      // fraction of the mean piece size (0.15)
    float debris_life;      // seconds (3)
    int debris_max;         // chips alive at once (2000)
    float explode_speed;    // m/s outward from the centre at the start (Quick Explode; 0: none)
} DestrGlue;

typedef struct DestrPiece {
    char name[TL_DESTR_NAME_LEN]; // the piece object
    mat4 rest;              // its world matrix relative to the source object's at fracture time
    float volume;           // m^3 (scaled)
    float size;             // bounding box diagonal (scaled)
    int cluster;            // cluster index (-1: none)
    int level;              // recursion level
    bool anchor;            // stays passive
} DestrPiece;

typedef struct DestrGlueRec {
    int a, b;               // pieces (indices into Destructible.pieces)
    float threshold;        // authored breaking impulse (N*s)
    float area;             // m^2
    vec3 point;             // world point at fracture time (relative to the source: in its space)
    int level;              // recursion level of the cut
    bool intra;             // inside a cluster
} DestrGlueRec;

typedef struct Destructible {
    uint32_t id;            // the pieces' rigid.cluster, the glue's DESTR_GROUP_ID
    char object[TL_DESTR_NAME_LEN];     // the source (whole) object
    char collection[TL_DESTR_NAME_LEN]; // the pieces' collection
    char debris_object[TL_DESTR_NAME_LEN]; // "" without debris
    FractureSettings fracture;
    DestrGlue glue;
    DestrPiece* pieces;
    int piece_count;
    DestrGlueRec* glues;
    int glue_count;
    float mean_size;        // of the pieces
    float floor_z;          // lowest point at fracture time (debris floor without colliders)
    double fracture_ms;     // last fracture
    int failed_faces;
} Destructible;

typedef struct DestructionData {
    Destructible* items;
    int count, cap;
    uint32_t next_id;
    uint32_t revision;
    struct DestructionRuntime* rt; // runtime: not copied, not saved
} DestructionData;

void destr_glue_defaults(DestrGlue* g);
// The glue defaults of a material pattern (density, strength...): the presets.
void destr_glue_pattern(DestrGlue* g, int pattern);
int destr_glue_params(const DestrGlue* g, char* out, int cap);
void destr_glue_set_params(DestrGlue* g, const char* list);

DestructionData* destruction_data(struct Scene* s); // made on first use (NULL without memory)
void destruction_data_free(DestructionData* d);     // data and runtime
DestructionData* destruction_data_copy(const DestructionData* d); // the data (undo); NULL from NULL
// The destructible whose source or piece is the object (-1).
int destruction_find_object(const struct Scene* s, int object);
int destruction_find_source(const struct Scene* s, int object);
const Destructible* destruction_get(const struct Scene* s, int index);
Destructible* destruction_get_mut(struct Scene* s, int index);

// Fractures the object (its evaluated mesh): the pieces become objects in a collection of their own with rigid
// bodies and glue, the source is hidden (or stays whole for a dynamic fracture). Fracturing again replaces the
// pieces. points (NULL: from the settings) in the object's local space. Returns the destructible index or -1 with a
// message. task_id (tasks.h) may be 0.
int destruction_fracture(struct Scene* s, int object, const FractureSettings* fs, const DestrGlue* glue, const vec3* points,
                         int npoints, int task_id, char* err, int cap);
// The glue again from the settings (strengths, clusters, anchors, activation) without fracturing again.
void destruction_apply_glue(struct Scene* s, int index);
// Removes a destructible: its pieces, glue and debris deleted, the source shown again (keep_pieces: they stay as
// plain rigid bodies).
void destruction_remove(struct Scene* s, int index, bool keep_pieces);
// A brick wall (running bond): every brick a piece glued to its neighbours by their shared area, the wall itself the
// hidden source. Sizes in m; at = the middle of its bottom. Returns the destructible index or -1.
int destruction_add_bricks(struct Scene* s, vec3 at, float width, float height, float thick, float brick_l, float brick_h,
                           const DestrGlue* glue);
// Object names changed / objects removed (scene.c): the records follow.
void destruction_object_renamed(struct Scene* s, const char* old_name, const char* new_name);
// Meshes the destruction's deletions left without users (fracturing again, removing): the app releases their GPU
// buffers and frees them (mesh_free); returns how many it took.
int destruction_take_freed_meshes(struct Scene* s, int* out, int cap);

// --- Events ------------------------------------------------------------------------------------------------------
typedef enum DestrEventKind {
    DESTR_EV_GLUE_BREAK = 0,   // a glue constraint broke (by impulse or damage)
    DESTR_EV_SWAP = 1,         // a dynamic fracture swapped its pieces in
    DESTR_EV_IMPACT = 2,       // a strong contact on a piece
    DESTR_EV_BRANCH_BREAK = 3, // foliage: a branch broke off
    DESTR_EV_LEAF_DROP = 4,    // foliage: leaves came loose
} DestrEventKind;

typedef struct DestrEvent {
    uint8_t kind;           // DestrEventKind
    int source;             // destructible / plant index
    int object;             // the piece / plant object (-1)
    vec3 point, normal;     // world
    vec3 velocity;          // of the material thrown (m/s)
    float impulse;          // N*s
    float size;             // m: of the piece / branch (dust amount)
    float density;          // kg/m^3 of the material
} DestrEvent;

// The break events of the last frame the scene was evaluated at (destruction and foliage): the hook for smoke, dust and
// particles. Valid until the next evaluation. Returns the count.
int destruction_frame_events(const struct Scene* s, const DestrEvent** out);
// Foliage and tests push events through this (cleared at each frame's evaluation).
void destruction_push_event(struct Scene* s, const DestrEvent* e);

// --- Simulation -----------------------------------------------------------------------------------------------------
void destruction_sim_register(void); // sim_registry.c

// Tests (and debugging before the rigid body solver): the contacts / breaks the simulation reads instead of the
// solver's (rigid_frame_contacts / rigid_frame_breaks). NULL: the solver's.
typedef int (*DestrContactSource)(const struct Scene* s, const struct RigidContact** out);
typedef int (*DestrBreakSource)(const struct Scene* s, const struct RigidBreak** out);
void destruction_set_event_sources(DestrContactSource contacts, DestrBreakSource breaks);

typedef struct DestrStats {
    int pieces, active, glue, broken, debris, swapped;
    int frames_cached;
    size_t memory;
} DestrStats;
void destruction_stats(const struct Scene* s, int index, DestrStats* out);
// The glue a piece has left (unbroken constraints touching it) for drawing / tests.
int destruction_glue_left(const struct Scene* s, int index);

// .tlend v43 (fileio.c): the optional block "destruction <count> <next id>" after the texturing, ended by "dend". Load
// gets the header line in *line (read by fileio).
void destruction_save(FILE* f, const struct Scene* s);
bool destruction_load(FILE* f, char** line, size_t* cap, struct Scene* s);

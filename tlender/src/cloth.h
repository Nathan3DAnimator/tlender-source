// Cloth, soft bodies and ropes in the scene (sim.h types "CLOTH", "SOFTBODY", "ROPE"): the settings of Blender's Cloth
// and Soft Body modifiers (ClothSettings, ClothCollisionSettings, SoftBodySettings, with their defaults and RNA names)
// plus the Tlender extras, kept in the modifier (Modifier.cloth / .softbody / .rope: POD, copied by the undo and the
// duplicates, saved by name as the other modifiers' settings), and the runtime of each simulated object (its solver,
// cache, bake) outside the scene.
//
// The modifier is a stage of the stack (modifier_eval.c calls the stage hook): it records its input (the mesh as the
// modifiers before it left it, e.g. the Armature's pose: the pins follow it) and gives the simulated shape of the
// current frame; the simulation itself advances at the scene's GEOMETRY stage (sim.h), after the colliders were
// evaluated, and evaluates the object's stack again from the cloth stage on (a Subdivision after the Cloth smooths the
// simulated shape, as in Blender).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "cloth_settings.h"

struct Scene;
struct Mesh;
struct Modifier;

// --- The scene ---
// Registers the simulation types (sim.h) and the modifier stages (modifier_eval.h). sim_registry.c calls it.
void cloth_sim_register(void);

// The simulation of an object's modifier (md: an item of s->mods), NULL when it has none yet.
typedef struct ClothRuntime ClothRuntime;
ClothRuntime* cloth_runtime_find(const struct Scene* s, int mod_index);
const ClothSim* cloth_runtime_sim(const ClothRuntime* rt); // its solver (NULL before the first evaluation)
// Forgets the cache (not the bake) of a modifier / of every one.
void cloth_reset(struct Scene* s, int mod_index);
// Bake of a modifier over its frame range (blocking, tasks.h progress); free.
bool cloth_bake(struct Scene* s, int mod_index, int task_id, char* err, int cap);
void cloth_free_bake(struct Scene* s, int mod_index);
bool cloth_is_baked(const struct Scene* s, int mod_index);
// The modifier's statistics (the panels): vertices, frames cached, memory, last step time, GPU.
typedef struct ClothInfo {
    int verts, frames_cached, colors;
    int contacts, self_contacts;
    size_t memory;
    double ms_step, ms_detect;
    bool gpu, baked, outdated;
    int frame_simulated;            // the live state's frame
    int substeps;                   // of the last step
    // S20
    int tear_welds, tear_torn;      // places of the tear's path, and how many are open in the live state
    int internal_springs;
} ClothInfo;
void cloth_info(const struct Scene* s, int mod_index, ClothInfo* out);
// "Apply as shape" / freeze: the current simulated shape becomes the object's mesh (one undo step: the caller).
bool cloth_apply_current_shape(struct Scene* s, int mod_index);

// A grid of nx x ny vertices (sx x sy m, centered; quads with UVs) in the XY plane, or XZ when vertical: the effects'
// cloths. Resets m.
void cloth_mesh_grid(struct Mesh* m, int nx, int ny, float sx, float sy, bool vertical);

// --- Ropes (rope.c) ---
// A mesh of loose edges (a polyline) through the points: a rope's center line. Resets m.
bool rope_mesh_from_points(struct Mesh* m, const vec3* pts, int count);
// The world points of a curve object's first spline (its evaluated center line); returns the count.
int rope_points_from_curve(const struct Scene* s, int object, vec3* out, int cap);
// The polyline through pts resampled at even spacing (about `step` m, the ends kept); returns the count (0: too short).
int rope_resample(const vec3* pts, int count, float step, vec3* out, int cap);

// --- The ready-made scenes (cloth_presets.c): Add > Simulation and the quick effects. Each returns the object to
// select (-1: nothing made). The cursor is where they go.
int cloth_scene_drape(struct Scene* s);        // a cloth over each selected mesh (a collider)
int cloth_scene_flag(struct Scene* s, vec3 cursor);
int cloth_scene_curtain(struct Scene* s, vec3 cursor);
int cloth_scene_tablecloth(struct Scene* s, vec3 cursor);
int cloth_scene_garment(struct Scene* s);      // the selected meshes become garments, the active one the body
int cloth_scene_soft(struct Scene* s, vec3 cursor, const char* preset, bool sphere, const char* name);
int cloth_scene_soft_selected(struct Scene* s);
int cloth_scene_rope(struct Scene* s, vec3 cursor, const char* name, const char* preset, float length, int points);
int cloth_scene_rope_from_curves(struct Scene* s); // each selected curve's line becomes a rope
// The chains of the mesh's loose edges: their vertices in order[starts[c] .. starts[c + 1]); returns the count.
int rope_chains(const struct Mesh* m, uint32_t* order, int* starts, int cap_chains);
// The solver's material and springs of a rope (stretch along each edge, bending across two, the longer shape across
// three); mass per vertex out. Returns the spring count (at most cap: 3 per vertex is enough).
ClothMaterial rope_material(const RopeSettings* r);
int rope_springs(const struct Mesh* m, const RopeSettings* r, const vec3* rest, uint32_t (*out)[2], float* k, uint8_t* stretch,
                 int32_t* mid, float* mass, int cap); // stretch (NULL: not wanted): 1 for the springs along the edges (their strain
                                                     // is limited); mid (NULL: not wanted): the bending's middle vertex, else -1
// The tube around the lines at pos (the mesh's vertices moved), sides from the settings (< 3: the lines).
bool rope_tube(const struct Mesh* in, const vec3* pos, const RopeSettings* r, struct Mesh* out);

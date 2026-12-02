// Ghosts of the deformed mesh and the editable motion path (plan item I10; Maya's Ghosting and Editable Motion Trail),
// without UI: the viewport overlay is in ui_rig.c and the drag in app_trail.c.
// - Mesh ghosts: the evaluated (deformed) meshes of a character at other frames, as world space triangles.
// - Motion path: moving the path point of a keyed frame changes the keys of that frame so the target passes through
//   the new position.
#pragma once
#include <stdbool.h>

#include "anim.h"

// --- The scene's transforms around an evaluation of other frames -------------------------------------------------------
// Everything anim_evaluate_scene overwrites (object transforms, bone channels): unkeyed edits survive computing ghosts.
typedef struct AnimStateSave {
    float* obj;  // 9 per object
    float* bone; // 10 per bone of each armature, in slot order
    float* props; // the animated properties (custom ones, animprop.h's), in the order of the curves
    int prop_count;
} AnimStateSave;
bool anim_state_save(const Scene* s, AnimStateSave* st);
void anim_state_restore(Scene* s, AnimStateSave* st); // frees st; the world matrices are updated

// --- Mesh ghosts --------------------------------------------------------------------------------------------------------
typedef struct MeshGhost {
    int frame;
    vec3* tri;     // 3 world points per triangle
    int tri_count;
} MeshGhost;
typedef struct MeshGhosts {
    MeshGhost* ghosts;
    int count;
    int stride; // 1: every triangle; n: the meshes were over the budget and every n-th triangle was kept
} MeshGhosts;
void mesh_ghosts_free(MeshGhosts* g);
// The mesh objects a ghost of `object` shows: the object itself when it is a mesh; for an armature the meshes it
// deforms (Armature modifier) and the meshes parented to it. Returns how many (up to cap).
int mesh_ghost_objects(const Scene* s, int object, int* out, int cap);
// The ghosts of `object` at each of the n frames. max_tris: the triangles one ghost may have (0: no limit). The scene
// comes back as it was: evaluated at Scene.frame_current with the transforms it had (skip_deform as scene_evaluate's).
// false without memory or without meshes.
bool mesh_ghosts_build(Scene* s, int object, const int* frames, int n, int max_tris, int skip_deform, MeshGhosts* out);

// --- Editable motion path ---------------------------------------------------------------------------------------------
// The world position a path shows for a target at the scene's current evaluation: the object's origin, or a bone's tail.
vec3 motion_trail_point(const Scene* s, int object, int bone);
typedef enum TrailMove {
    TRAIL_MOVE_NONE = 0, // nothing changed (locked layer, invalid target...)
    TRAIL_MOVE_LOCATION, // the location was keyed: the point is exactly at the position
    TRAIL_MOVE_ROTATION, // a connected (or location locked) bone turned about its head: the point is toward the position
} TrailMove;
// Moves the target's path point of `frame` to `world` by keying the target on `layer` at that frame (the layers are
// solved, so the result is what was asked). An object or a free bone is translated; a bone that cannot move (connected
// to its parent or with the location locked) turns about its head to aim its tail at the position. The other frames'
// keys are untouched. The scene comes back evaluated at Scene.frame_current (the moved target with its keys' value).
int motion_trail_move_key(Scene* s, int object, int bone, int frame, vec3 world, int layer);

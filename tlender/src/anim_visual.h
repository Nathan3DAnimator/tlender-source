// Visualization and physics help for the animator (item AN-D of the animation review), without UI (ui_anim_visual.c):
// - Ghosting (Maya's Ghosting Editor on top of the onion skin): which frames get a ghost.
// - Arc tracker (Animo, Maya's Motion Trail): the path of a vertex of the deformed mesh, and the target that moves it.
// - Spacing chart (2D timing charts, AnimAide): the in-between frames of a key segment as fractions of the way, and
//   dragging one of them changes the segment's handles (the ease out of the first key, the ease in of the second).
// - Physics help (Cascadeur's AutoPhysics, optional): the character's center of mass and support, the frames in the
//   air, the ballistic path between take-off and landing and the fix that moves the root so the center of mass
//   follows it, the poses kept.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "action.h"
#include "scene.h"

// --- Ghosting --------------------------------------------------------------------------------------------------------
typedef enum GhostMode {
    GHOST_STEP = 0, // `before` / `after` ghosts every `step` frames around the current one
    GHOST_RANGE,    // every `step` frames inside [range_start, range_end] (the current frame left out)
} GhostMode;
typedef struct GhostSettings {
    int mode;           // GhostMode
    bool only_keys;     // only frames where the object (any bone) has a key: in GHOST_STEP the neighboring keys
    int before, after, step;
    int range_start, range_end;
} GhostSettings;
// The frames that get a ghost of `object` around `current` and their offsets from it, before ones first (nearest
// last), at most cap. Returns how many.
int ghost_frames_compute(Scene* s, int object, const GhostSettings* g, int current, int* frames, float* offsets, int cap);

// --- Arc tracker -------------------------------------------------------------------------------------------------------
// The world position of vertex `vertex` of the evaluated (deformed) mesh of `object` at each frame f0..f1 (out has
// f1 - f0 + 1 entries). The scene comes back as it was (anim_state_save / restore). false when the object has no mesh
// or the vertex is not in it.
bool arc_vertex_track(Scene* s, int object, int vertex, int f0, int f1, int skip_deform, vec3* out);
// The target whose keys move that vertex: the bone with the largest weight of the vertex in the deforming armature
// (*bone >= 0, *target the armature object), else the object itself (*bone -1). false for a bad vertex.
bool arc_vertex_driver(const Scene* s, int object, int vertex, int* target, int* bone);
// The nearest vertex of the evaluated mesh of `object` to the world point p, -1 when none.
int arc_nearest_vertex(const Scene* s, int object, vec3 p);

// --- Spacing chart -----------------------------------------------------------------------------------------------------
// The integer frames strictly between key k and key k + 1 of the curve and where each is along the way from the first
// value to the second (0 at the first key, 1 at the second; outside 0..1 when the curve overshoots). Returns how many
// (at most cap; 0 for a flat segment or a bad k).
int spacing_marks(const FCurve* c, int k, float* frames, float* u, int cap);
// The ease of a segment, from its handles: ease_out of key k (right handle), ease_in of key k + 1 (left handle).
// 0 is a straight line, 1 a flat handle a third of the way long (a full ease), up to 2 a longer flat handle (a strong
// ease), down to -1 a fast start / end.
void spacing_get_ease(const FCurve* c, int k, float* ease_out, float* ease_in);
// Sets the two handles of the segment from the eases (Bezier, free handles). false for a bad k.
bool spacing_set_ease(FCurve* c, int k, float ease_out, float ease_in);
// Dragging the mark of an in-between frame to fraction u: the ease of the nearer key (both, the same, at the
// middle) changes so the curve passes there (clamped to what the eases reach). Returns the fraction reached, or NAN
// when nothing changed.
float spacing_drag_mark(FCurve* c, int k, float frame, float u);

// --- Physics help ------------------------------------------------------------------------------------------------------
typedef enum PhysComSource { PHYS_COM_NONE = 0, PHYS_COM_CHARMAP, PHYS_COM_MESH, PHYS_COM_BONES } PhysComSource;
typedef struct PhysSample {
    vec3 com;      // the center of mass (world)
    vec3 lowest;   // the lowest point of the character (world)
    vec3 support;  // the middle of the points near the lowest one (the support under the character)
    int source;    // PhysComSource
} PhysSample;
// The character of `object` (an armature, its meshes; or a mesh) at the scene's current evaluation. Masses: the
// character definition's when the armature has one, else the volume of the deformed meshes (uniform density), else
// the deforming bones by length. false when nothing can be weighed.
bool phys_sample(Scene* s, int object, int skip_deform, PhysSample* out);
// The same over frames f0..f1 (the scene comes back as it was). out has f1 - f0 + 1 entries.
bool phys_sample_range(Scene* s, int object, int f0, int f1, int skip_deform, PhysSample* out);
// Frames with support: the lowest point within tol of the floor (the lowest of the whole range). contact[f - f0].
// Returns the floor height.
float phys_contacts(const PhysSample* smp, int n, float tol, uint8_t* contact);
// The jumps: intervals [take-off, landing] (the last frame with support, the first after the air) with at least one
// frame in the air between them. Returns how many (at most cap; pairs in out, absolute frames).
int phys_air_intervals(const uint8_t* contact, int n, int f0, int* out, int cap);
// The ballistic path from p0 (time 0) to p1 (time T, seconds) under gravity g, at time t.
vec3 phys_ballistic(vec3 p0, vec3 p1, float T, vec3 g, float t);
// The scene's gravity (Blender's scene.gravity; (0, 0, -9.81) when switched off or zero).
vec3 phys_gravity(const Scene* s);
// The root the fix moves: the hips of the character definition, else the deforming root bone with the most bones
// under it (else the first root bone); -1: the object itself (a mesh, an object without bones).
int phys_root_bone(const Scene* s, int object);
// Keys the root at every frame of [f0, f1] on the layer so the center of mass follows the ballistic path between
// its places at f0 and f1 (the frames just outside get keys with their own values, so the motion around stays).
// The poses are not touched, only the root's location. Returns the frames keyed (0: nothing to do or not possible).
int phys_fix_trajectory(Scene* s, int object, int f0, int f1, int layer, int skip_deform);

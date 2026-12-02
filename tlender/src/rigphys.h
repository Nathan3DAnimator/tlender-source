// Rig physics (A3 of the 0.08 wave): bones that move by themselves and the soft tissue of a character.
//
// Dynamics of bone chains (rigphys_dyn.c): a bone with Bone.dyn.enabled has its tail simulated in world space (Verlet
// on positions, like Wiggle Bones / Spring Magic / Unreal's AnimDynamics): its head follows the parent (simulated or
// animated), the tail is pulled back toward the animated pose (stiffness), kept in a cone around it (angle limit) and at
// the bone's length, and collides as a capsule with the other bones' capsules and with the meshes (the skinned meshes
// of the armature itself, where each chain ignores the triangles weighted to its own bones, and the objects with
// Collision). The output goes into the bones' pose matrices before the deformation (the Armature modifier, the GPU
// skinning and the bones drawn see it). Substeps with the chain roots interpolated between frames, velocity clamps and
// a reset on teleports keep it from exploding.
//
// Muscles & Fat (rigphys_tissue.c): the modifier MOD_TISSUE after the Armature. Per deform bone with Bone.tissue set, a
// muscle (a bulge across the bone that grows as the child bends toward the muscle's side or the activation rises, with
// volume preservation and skin slide toward its belly) and a fat region (a damped spring the bone carries: it lags,
// overshoots and settles, and sags when the gravity's direction changes). Linear in per-vertex offsets: the GPU skinning
// adds it in skin.comp (two 3 x 4 matrices per region per frame), the CPU the same sum.
//
// Both are one simulation of the registry (sim.h, "RIGPHYS", TRANSFORMS stage after the rigid bodies): the state of
// every frame goes into a cache (playing, restoring a frame and catching up a jump give the same result), Bake freezes it.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "math3d.h"
#include "rigphys_settings.h"

struct Scene;
struct Mesh;
struct Bone;
struct Armature;
struct SkinTissueTables;

void rigphys_sim_register(void); // sim_registry.c

// --- Dynamics ---
// The armature object simulates (Armature.dyn.enabled and a bone with dynamics).
bool rigphys_armature_active(const struct Scene* s, int object);
// The world space capsule of a bone at its current pose (head, tail, radius): the viewport overlay. False when it has
// none (radius 0, or neither dynamic nor a collider).
bool rigphys_bone_capsule(const struct Scene* s, int object, int bone, vec3* head, vec3* tail, float* radius);

// --- Muscles & Fat ---
// The object's Muscles & Fat modifier acts in the viewport (on, after an Armature with bones that have tissue).
bool rigphys_tissue_object(const struct Scene* s, int object);
// What the tissue adds this frame (scene_evaluate puts it in the deformation's key): 0 when nothing.
uint64_t rigphys_tissue_frame_key(const struct Scene* s, int object);
// Adds the displacements of this frame to the armature-deformed vertices co of m (object space; vert_count of m).
void rigphys_tissue_apply(const struct Scene* s, int object, const struct Mesh* m, vec3* co);
// The GPU tables of the object's tissue (per vertex: region, fat weight, muscle and slide offsets) and their key; false
// when it has none. The tables belong to the runtime (valid until the next evaluation).
bool rigphys_tissue_gpu_tables(const struct Scene* s, int object, const struct Mesh* m, struct SkinTissueTables* t,
                               uint64_t* key);
// The regions' matrices of this frame (24 floats each: [m R | jiggle] and [k R | 0], 3 rows of 4 each); returns the count.
int rigphys_tissue_region_mats(const struct Scene* s, int object, const float** mats);
// The muscle and fat regions of the object for the viewport overlay (world space): center, radius, kind (0 muscle,
// 1 fat) per region; returns how many it wrote.
int rigphys_tissue_regions(const struct Scene* s, int object, vec3* center, float* radius, int* kind, int cap);
// The keyable values of a bone's tissue by property name ("tissue_activation", "tissue_muscle", "tissue_fat"), NULL.
float* bone_tissue_prop(struct Bone* b, const char* prop);
bool bone_tissue_prop_name(const char* prop); // the name is one of them (reserved for the custom properties)

// --- Presets over the bones ---
// Applies a preset to the selected bones of an armature (all its deform bones when none is selected); returns how many.
int rigphys_apply_tissue_preset(struct Armature* a, int preset, bool selected_only);
int rigphys_apply_dyn_preset(struct Armature* a, int preset, bool selected_only);

// --- Info (the UI) ---
typedef struct RigPhysInfo {
    int dyn_bones, chains, obstacles;     // simulated bones, chains, collider capsules
    int collider_tris, collider_meshes;   // triangles of the meshes it collides with
    int regions, tissue_verts;            // Muscles & Fat
    int frames_cached;
    bool baked;
    double ms_step;
    size_t memory;
} RigPhysInfo;
void rigphys_info(const struct Scene* s, int object, RigPhysInfo* out);
// Forgets the caches of an object (-1: all); the next evaluation simulates again.
void rigphys_reset(struct Scene* s, int object);

// --- Bone Simulation tab (rigphys_bonesim.c): what each bone simulates, copying it, the layers over it ---------------
// The Animated layer is the pose of the keys (the rig as animated); the simulation runs on top of it (the animated pose
// is the target and rest of its springs) and its output is blended back by the influence: the bone's "sim_influence"
// (keyable) times the armature object's "sim_influence" (keyable). Show Animated shows the keys alone (the cache is
// kept); Bake to Keys records the output into an override layer of its own and turns the solver off, Undo Bake removes
// the layer and turns it back on.
#define BONESIM_INFLUENCE_PROP "sim_influence"
float rigphys_bone_influence(const struct Armature* a, int bone); // bone x armature, 0..1

// What a bone simulates (the tab's type menu): none, a jiggle, a dynamic chain, a hanging accessory or only a collider.
typedef enum BoneSimKind { BSK_NONE = 0, BSK_JIGGLE, BSK_CHAIN, BSK_HANG, BSK_COLLIDER, BSK_COUNT } BoneSimKind;
int bonesim_kind(const struct Bone* b);
// Sets it: a kind the bone was not simulating starts from that kind's first preset (sized by the bone's length).
void bonesim_set_kind(struct Bone* b, int kind);
const char* bonesim_kind_name(int kind); // msgid
// The presets of a kind (DynPreset), in menu order; returns how many.
int bonesim_kind_presets(int kind, int* out, int cap);

// Copy and paste of a bone's physics (Blender's Copy / Paste and Copy to Selected). The influence of the target stays
// (it is of the animation, often keyed); mirrored, the muscle's side flips (the X mirror of the rig).
enum { BONESIM_COPY_DYN = 1, BONESIM_COPY_TISSUE = 2, BONESIM_COPY_ALL = 3 };
typedef struct BoneSimClip {
    bool valid;
    int what;            // BONESIM_COPY_*
    BoneDynamics dyn;
    BoneTissue tissue;
    char from[64];       // the bone it came from
} BoneSimClip;
void bonesim_copy(const struct Bone* b, int what, BoneSimClip* clip);
void bonesim_paste(struct Bone* b, const BoneSimClip* clip, bool mirrored);
// The settings of bone src onto the selected bones (not src); with mirrors also onto the X mirror of each (mirrored).
// Returns how many bones changed.
int bonesim_copy_to_selected(struct Armature* a, int src, int what, bool mirrors);
// Onto the X mirror of src (Hand.L -> Hand.R), mirrored; false when it has none.
bool bonesim_copy_to_mirror(struct Armature* a, int src, int what);

// Bake to Keys: the scene range simulated from the start and the output of every bone the simulation writes keyed
// each frame on a new override layer (quaternion rotations) named after the object; the solver is off while baked.
// Returns the frames baked, or 0 with err set. task: progress and cancel (0: none).
int bonesim_bake_keys(struct Scene* s, int object, int task, char* err, int cap);
// The same into the action of the active layer (the Timeline and Dope Sheet show its keys; an additive active layer:
// the base one): the animation and the physics on it become keys there, every frame of the range, and a copy of the
// action before ("<name> (antes do bake)") is what Undo Bake brings back. ArmDynamics.bake_layer is then
// "=<layer>|<copy's name>". to: BONESIM_BAKE_*.
enum { BONESIM_BAKE_ACTION = 0, BONESIM_BAKE_LAYER };
int bonesim_bake_keys_to(struct Scene* s, int object, int to, int task, char* err, int cap);
bool bonesim_baked_in_action(const struct Scene* s, int object);
// Removes the bake's layer and turns the simulation back on (its cache simulated again). False when not baked.
bool bonesim_unbake_keys(struct Scene* s, int object);
int bonesim_bake_layer(const struct Scene* s, int object); // the layer of the bake, -1
// How much of a bone's constraints still apply over the bake (its keys hold the pose after them): 1 - the weight of the
// bake's layer at the frame (0 when muted) for the bones the bake keyed, 1 for the others and when not baked.
float bonesim_baked_constraints(const struct Scene* s, int object, int bone, float frame);
// Before the rig of a frame: the channels only a muted (or not soloed) bake layer animates go to rest. A muted layer writes
// nothing, so they would keep the bake's last evaluated pose instead of showing the Animated.
void bonesim_bake_muted_rest(struct Scene* s);

// --- Files (.tlend v74, v86) ---
// The optional lines of a bone ("bonedyn", "bonesim" (v86), "bonetis") and of an armature ("armdyn", "armsim" (v86));
// only when not the defaults.
void rigphys_write_bone(FILE* f, const struct Bone* b);
void rigphys_write_armature(FILE* f, const struct Armature* a);
// Reads one of those lines (the line starts with its tag); false when broken.
bool rigphys_read_line(const char* line, struct Armature* a, struct Bone* b);

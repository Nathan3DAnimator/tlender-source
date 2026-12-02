// Live capture and a scene (plan item I15): the source skeleton made from what the sender says, posed by each frame,
// the face's shape keys set by the ARKit values, and a recorded take turned into ordinary keys (the source skeleton's,
// the character's through the retarget of AM11, the face's shape keys).
#ifndef TLENDER_LIVECAP_SCENE_H
#define TLENDER_LIVECAP_SCENE_H

#include "livecap.h"
#include "retarget.h"

typedef struct Scene Scene;

// The source skeleton: an armature object with a bone per humanoid bone the sender gave (named as Unity names it),
// in the T pose the sender's local positions describe, with its character definition (roles from the VRM names).
typedef struct LiveRig {
    int object;              // -1: none
    int bone[LCB_COUNT];     // the armature bone of each humanoid bone, -1
    int parent[LCB_COUNT];   // the humanoid parent actually present (the neck on the chest without an upper chest)
    float rest_q[LCB_COUNT][4]; // the bone's rest orientation (armature space)
    vec3 rest_head[LCB_COUNT];
} LiveRig;

// Builds it from a frame with at least the hips, the spine and the head. Returns the object, -1 (too few bones).
int livecap_source_build(Scene* s, const LiveFrame* f, const char* name, LiveRig* out);
// The rig of an armature object built earlier (by its bones' names). false when it is not one.
bool livecap_source_find(Scene* s, int object, LiveRig* out);
// Poses the source skeleton by the frame (the bones the frame has; the hips also move) and updates it.
void livecap_source_pose(Scene* s, const LiveRig* lr, const LiveFrame* f);

// The face: each ARKit value the frame has goes to the shape key of the same name on the mesh object (value only, no
// key). Returns how many shape keys were set.
int livecap_face_apply(Scene* s, int mesh_object, const LiveFrame* f);
// How many of the 52 ARKit names the mesh object has as shape keys.
int livecap_face_count(const Scene* s, int mesh_object);

typedef struct LiveBakeReport {
    int frames;              // scene frames the take covers
    int source_keys;         // keys on the source skeleton
    int shape_keys;          // keys on the face's shape keys
    RetargetReport rt;       // the retarget onto the character (rt.frames 0 when there is no character)
} LiveBakeReport;
// A recorded take into keys at the scene's frame rate, from frame_start: the source skeleton keyed every frame on
// the layer, then retargeted onto dst_object (an armature with a character definition; -1: none) and the face's
// shape keys keyed (face_object -1: none). The scene's end frame grows to hold the take. Returns the frames keyed.
int livecap_take_bake(Scene* s, const LiveTake* k, const LiveRig* lr, int dst_object, int face_object, int frame_start, int layer,
                      LiveBakeReport* rep);

#endif

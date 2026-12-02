// The mocap engine's result in the scene (plan RG5): RGB MoCap's `rig` stage writes the export skeleton its FBX uses
// ("Humanoid52": Mixamo names without a prefix, 22 body + 30 finger bones) as files next to the project:
// `<kind>_mixamo.json` (names, fps, frames, frames_file, asset_file), the asset .npz (parents, fbx_rest = rest heads,
// fbx_rest_frames = rest axes with Y along the bone, fbx_display_frames, fbx_tip_local) and the frames .npy
// (frames x 52 x 4 x 4: each bone's world matrix, Y up, metres; the bone's axes = rotation x display frame, exactly what
// mocap/fbx_writer.py writes). Read here and turned into an armature with the same rest and the same keys, in
// Tlender's axes (Z up: RGB MoCap's (x, y, z) is (x, -z, y)).
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef struct Scene Scene;

#define MOCAP_RIG_MAX_BONES 96

typedef struct MocapRigMotion {
    int bones;
    char names[MOCAP_RIG_MAX_BONES][48];
    int parents[MOCAP_RIG_MAX_BONES];
    float rest[MOCAP_RIG_MAX_BONES][3];        // heads, RGB MoCap axes
    float rest_frames[MOCAP_RIG_MAX_BONES][9]; // row major, columns = the bone's axes
    float display[MOCAP_RIG_MAX_BONES][9];
    float tip[MOCAP_RIG_MAX_BONES][3];         // a leaf's end in its display frame
    int frames;
    float fps;
    float* world; // frames x bones x 16, row major 4x4
    char kind[64], model[32];
} MocapRigMotion;

// Reads `<project>/<kind>_mixamo.json` and its files. False with the reason.
bool mocap_rig_motion_load(const char* project, const char* kind, MocapRigMotion* out, char* err, size_t cap);
void mocap_rig_motion_free(MocapRigMotion* m);
// The flicks of the body taken out (mocap_rig_motion_load does it): a frame, or a run of up to 3, where the root (the
// hips) jumps off the median of the 7 frames around it and comes back (a video network's wrong frame: the pelvis
// thrown down, up or to a side for a frame) gets the root interpolated between the good frames on each side, and the
// whole skeleton moves with it (the pose stays). A fast real motion (a turn, a crouch) follows its median and is left
// alone. Returns the frames corrected.
int mocap_rig_motion_despike(MocapRigMotion* m);
int mocap_rig_motion_last_despiked(void); // the frames the last mocap_rig_motion_load corrected

// The bone's world matrix at a frame in Tlender's axes (column major mat4 as float[16]: rotation = the bone's axes).
void mocap_rig_motion_bone_world(const MocapRigMotion* m, int frame, int bone, float out[16]);

// Root motion of the result in the scene (the Mocap tab's choice): on, the body travels through the world as in the
// video; in place, the travel on the floor taken out (a 1 s moving average of the hips over the floor, so the sway,
// the turns, the height and the jumps stay). MOCAP_ROOT_DEFAULT: the tab's choice (mocap_rig_root_mode).
enum { MOCAP_ROOT_DEFAULT = 0, MOCAP_ROOT_ON, MOCAP_ROOT_IN_PLACE };
void mocap_rig_set_root_mode(int mode); // MOCAP_ROOT_ON (the start) or MOCAP_ROOT_IN_PLACE
int mocap_rig_root_mode(void);

typedef struct MocapRigSceneOptions {
    const char* name;  // the armature object's name (NULL: "Mocap")
    int frame_start;   // the scene frame of the first motion frame (0: 1)
    bool set_fps;      // the scene's fps becomes the motion's
    bool set_range;    // the scene's range becomes the motion's (and the current frame its first)
    int root_mode;     // MOCAP_ROOT_*: 0 (the default) follows mocap_rig_root_mode
} MocapRigSceneOptions;

// The travel taken out at each frame in Tlender's axes (x, y; zero with root motion on): offsets[frames][2].
void mocap_rig_motion_travel(const MocapRigMotion* m, int mode, float (*offsets)[2]);

// A new armature object with the rest and the motion keyed (rotation on every bone, location on the root). Returns the
// object index, -1 with the reason.
int mocap_rig_motion_to_scene(Scene* s, const MocapRigMotion* m, const MocapRigSceneOptions* opt, char* err, size_t cap);

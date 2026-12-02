// Pose by dragging (plan item AM5): the optional tool that poses a character by its handles. The user drags a hand, a
// foot, the hips, the chest or the head and the whole body follows through the full-body solver (fbik_char.h), with
// pins (handles locked in place), the feet kept on the floor, the joint limits of the character definition, a live
// mirror, and helpers that pose by role: mirror the pose, reset a region, finger presets.
//
// This file is the tool without the interface: what a drag does to an armature. What comes out is a plain pose (FK
// channels on the bones posed for the roles), the same a pose made by hand is; nothing here is stored in the file and
// nothing in the evaluation of an armature reads it (rule 15.0 of the plan). ui_pose_drag.c is the interface.
//
// Everything is in the armature's space. Conventions as pose_ref.h: the character faces -Y, +X is its left, +Z is up.
// No ImGui, no Scene.
#pragma once
#include "charmap.h"
#include "fbik.h"

typedef enum PoseHandle {
    PH_HIPS = 0, PH_CHEST, PH_HEAD, PH_HAND_L, PH_HAND_R, PH_FOOT_L, PH_FOOT_R,
    PH_ELBOW_L, PH_ELBOW_R, PH_KNEE_L, PH_KNEE_R, // the hints: which way a limb bends
    PH_COUNT
} PoseHandle;
const char* posehandle_name(int handle); // msgid
// The role whose joint the handle sits on (the chest: the highest spine bone the map has), CR_NONE when the map has none.
int posehandle_role(const CharMap* m, int handle);
int posehandle_mirror(int handle);  // the same handle of the other side (itself in the middle)
bool posehandle_is_hint(int handle);
// A pin holds the orientation too (hands, feet and head) or only the place.
bool posehandle_pins_rotation(int handle);
// The handle a role's bone answers to: the hand for a hand, the elbow for a forearm... -1 when the role has none.
int posehandle_of_role(int role);

// The pose channels of an armature, kept aside: to put a pose back (a cancelled drag) and to know which bones a tool
// changed (what Auto Key keys).
typedef struct PoseSnap {
    int count;
    vec3* loc;
    float (*quat)[4];
    vec3* scale;
} PoseSnap;
bool posesnap_take(PoseSnap* s, const Armature* a); // frees what it held; false without memory
void posesnap_restore(const PoseSnap* s, Armature* a); // the channels only; evaluate the armature afterwards
void posesnap_free(PoseSnap* s);
// The bones whose channels differ from the snapshot's; returns how many (at most cap written, out may be NULL).
// moved[i] (may be NULL) says whether the bone's location changed too.
int posesnap_changed(const PoseSnap* s, const Armature* a, int* out, bool* moved, int cap);

typedef struct PoseDragOptions {
    bool feet_on_floor; // a foot standing on the floor stays planted while something else is dragged, and no foot goes below it
    bool mirror;        // the handle of the other side follows, mirrored in X
    bool limits;        // the joint limits of the map hold
    bool balance;       // the center of mass is kept over the planted feet (needs the masses of the map)
    bool fingers;       // the fingers are part of the body that gives way (else they follow the hand as they are)
    bool steady_torso;  // the hips, chest and head keep their orientation softly while something else is dragged: a
                        // foot or a hand bends its limb instead of turning the whole body (on by default)
    float floor_z;      // the floor's height, armature space
} PoseDragOptions;

// How the tool reaches the rig (plan item AM6). On a plain skeleton none is needed: the armature is evaluated by
// itself and the pose goes to the bones. A control rig is posed through its controls and evaluated with its scene
// (pose_rigout.h fills these).
struct CharIk;
typedef struct PoseDragHooks {
    void* user;
    void (*evaluate)(void* user, Armature* a);  // after the pose channels were put back: bring the armature up to date
    void (*tree)(void* user, Armature* a, const CharMap* m, struct CharIk* ik); // the tree was built: lock what the rig cannot pose
    int (*write)(void* user, Armature* a, const CharMap* m, const struct CharIk* ik); // write the solved pose
    // The rig did not take the pose exactly: the tree was solved again from the pose the rig shows; write the
    // difference (NULL: the first write is final).
    int (*refine)(void* user, Armature* a, const CharMap* m, const struct CharIk* ik);
} PoseDragHooks;

typedef struct PoseDrag {
    PoseDragOptions opt;
    PoseDragHooks hooks; // all NULL: a plain skeleton
    bool pin[PH_COUNT];
    vec3 pin_pos[PH_COUNT];
    float pin_rot[PH_COUNT][4];
    // the drag in progress
    bool dragging;
    int handle;
    bool rotate;         // the handle is being turned in place instead of moved
    PoseSnap start;      // the pose the drag started from: every update solves from it
    vec3 start_pos[PH_COUNT];
    float start_rot[PH_COUNT][4];
    bool start_has[PH_COUNT];
    bool planted[2];     // the feet (left, right) that stood on the floor when the drag started
    FbikResult result;   // of the last update
    bool has_last;       // an earlier update of this drag settled (its pose is the fallback of one that does not)
    int joints;          // the size of the tree solved
} PoseDrag;

void posedrag_init(PoseDrag* d);  // the options at their defaults (feet on the floor and limits on), no pin
void posedrag_free(PoseDrag* d);

// Where a handle is in the armature's current pose (armature_update first). false when the map has no bone for it.
bool posedrag_handle_place(const Armature* a, const CharMap* m, int handle, vec3* pos, float rot[4]);
// The floor a rig stands on at rest: the lowest point of its feet and toes (0 without feet).
float posedrag_rest_floor(const Armature* a, const CharMap* m);
// How high above the floor a foot's joint (the ankle) is when the foot stands flat: from the rest pose.
float posedrag_ankle_height(const Armature* a, const CharMap* m, int side);
// A foot (0 left, 1 right) is standing on the floor in the current pose.
bool posedrag_foot_planted(const PoseDrag* d, const Armature* a, const CharMap* m, int side);

// Pins: a handle locked where it is now (and with the orientation it has now); off frees it.
bool posedrag_set_pin(PoseDrag* d, const Armature* a, const CharMap* m, int handle, bool on);
int posedrag_pin_feet(PoseDrag* d, const Armature* a, const CharMap* m); // both feet; returns how many were pinned
void posedrag_unpin_all(PoseDrag* d);
int posedrag_pin_count(const PoseDrag* d);

// A drag. begin keeps the pose; each update solves from that pose to the handle's target (target: where the handle
// goes; with rotate, rot: the orientation it takes, and it stays in place) and writes the pose; end keeps the result
// (a pinned handle that was dragged stays pinned where it was left) or puts the pose back.
bool posedrag_begin(PoseDrag* d, Armature* a, const CharMap* m, int handle, bool rotate);
bool posedrag_update(PoseDrag* d, Armature* a, const CharMap* m, vec3 target, const float rot[4]);
void posedrag_end(PoseDrag* d, Armature* a, const CharMap* m, bool keep);

// --- Posing by role, without the solver ------------------------------------------------------------------------------------
typedef enum PoseMirrorMode { PMIR_LEFT_TO_RIGHT = 0, PMIR_RIGHT_TO_LEFT, PMIR_FLIP, PMIR_COUNT } PoseMirrorMode;
// The pose of one side copied to the other, mirrored in X, or the whole pose flipped (the two sides swap, the middle
// mirrors, the hips cross to the other side of the middle). Returns how many bones were posed.
int posedrag_mirror_pose(Armature* a, const CharMap* m, int mode);

typedef enum PoseRegion {
    PRG_ALL = 0, PRG_ARM_L, PRG_ARM_R, PRG_LEG_L, PRG_LEG_R, PRG_SPINE, PRG_HEAD, PRG_FINGERS_L, PRG_FINGERS_R, PRG_COUNT
} PoseRegion;
const char* poseregion_name(int region); // msgid
bool poseregion_has_role(int region, int role);
// The region an active bone's role belongs to (PRG_ALL when it has no role).
int poseregion_of_role(int role);
typedef enum PoseResetKind { PRS_REFERENCE = 0, PRS_REST, PRS_COUNT } PoseResetKind;
// The bones of a region back to the reference pose (the T pose of pose_ref.h) or to the rest pose (their channels
// cleared). Returns how many bones were posed.
int posedrag_reset(Armature* a, const CharMap* m, int region, int kind);

typedef enum FingerPreset { FGP_OPEN = 0, FGP_RELAXED, FGP_FIST, FGP_POINT, FGP_PINCH, FGP_GRIP, FGP_COUNT } FingerPreset;
const char* fingerpreset_name(int preset); // msgid
// The fingers of a hand (side 1 left, 2 right, 0 both) at a preset, weight 0..1 of the way from the open hand (0.5 of
// a fist: half a fist). Returns how many finger bones were posed (0: the map has no fingers).
int posedrag_fingers(Armature* a, const CharMap* m, int side, int preset, float weight);

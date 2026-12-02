// What retarget.c and retarget_rgb.c share (the Retarget's insides). Not for anyone else: retarget.h is the interface.
#pragma once
#include "retarget.h"

typedef struct RtChain {
    int src_n, dst_n;
    int src_bone[RT_CHAIN_BONES], dst_bone[RT_CHAIN_BONES];
    float src_rest[RT_CHAIN_BONES][4], dst_rest[RT_CHAIN_BONES][4];
} RtChain;

struct Retarget {
    // How far the source's clip walks above its rest floor (retarget_set_source_lift): taken off every position of the
    // source pose, so the clip stands on the floor on every frame
    float src_lift;
    RetargetParams p;
    bool bound;
    RetargetSourceRef src;
    float src_hip_height, src_ankle[2], src_arm[2];
    // the target at rest
    bool dst_has[CR_COUNT];
    float dst_ref[CR_COUNT][4];
    float dst_rest_rot[CR_COUNT][4]; // the role bone's orientation at rest
    vec3 dst_rest_pos[CR_COUNT];
    vec3 dst_rest_hips;
    float dst_floor, dst_ankle[2], dst_arm[2];
    float scale;
    // what pass 1 compares with, by the mode: the source's turn now from sref, given to the target on top of dref
    float sref[CR_COUNT][4], dref[CR_COUNT][4];
    // the spine and the neck as chains: the roles each side has, bottom to top
    int src_spine[5], src_spine_n, dst_spine[5], dst_spine_n;
    int src_neck[2], src_neck_n, dst_neck[2], dst_neck_n;
    int chain_count;
    RtChain chains[RT_CHAINS];
    PoseDragHooks hooks;
    // the feet through time
    bool have_prev;
    vec3 prev_foot[2];
    bool locked[2];
    vec3 lock_pos[2], release[2];
    int release_left[2];
    // RETARGET_MODE_RGBMOCAP: the target's legs and feet at rest, the hips' pivot, and the feet and hips through time
    float hip_align[4];      // the hips' rest direction (to the spine) turned onto the source's
    vec3 hip_pivot;          // from the hips' joint to between the thighs, target at rest
    float dst_toe[2];        // each toe joint's height above the floor at rest (0: no toe)
    float foot_len[2];       // ankle to toe at rest (0: no toe)
    float span;              // the target's height at rest
    vec3 anchor_heel[2], anchor_toe[2]; // where a held foot landed: its ankle and its toe on the ground
    vec3 last_goal[2];       // the ankle's goal of the last frame a foot was held
    vec3 fade_off[2];        // what the hold moved the ankle by, fading after the foot lifts
    int fade_left[2], fade_total[2];
    float shift_prev;        // the hips' vertical shift of the last frame
    bool have_shift;
    CharIk ik; // the target's tree of the frame being solved
    vec3 off[FBIK_MAX_JOINTS], pos[FBIK_MAX_JOINTS];
    float local_rot[FBIK_MAX_JOINTS][4], rot[FBIK_MAX_JOINTS][4];
    RetargetSourcePose sp; // retarget_pose's
    RetargetSourcePose sp_in_place; // RetargetParams.in_place: the source with its hips kept over their rest place
    float wacc[FBIK_MAX_JOINTS][4]; // RetargetParams.role_offset: the turns the adjustments above a joint added
};

// retarget_rgb.c
// The references of RETARGET_MODE_RGBMOCAP (rt->sref, rt->dref, the hips' pivot, the legs at rest), from both rest
// poses: called by bind once the target's rest is read.
void retarget_rgb_bind(Retarget* rt);
// The hips' place at a frame: the source's displacement from its rest times the ratio, from the target's rest, and the
// pivot moved as the hips' rest direction would have moved it.
vec3 retarget_rgb_hips(const Retarget* rt, const RetargetSourcePose* sp);
// Pass 2 of the mode: the contacts, the hips' plan and the legs by two joints, on the tree's places and turns (pos and
// rot: armature space, parents first). contact[] is this frame's (given or detected).
void retarget_rgb_solve(Retarget* rt, const RetargetSourcePose* sp, const bool contact[2], float dt, RetargetResult* res);
// The feet as pass 1 left them in rt->pos (retarget_foot_sample's part).
bool retarget_rgb_sample(const Retarget* rt, RetargetFootSample out[2]);
// The hands by two joints toward goals (RTH_REACH / RTH_WORLD in this mode): has[s] says which.
void retarget_rgb_arms(Retarget* rt, const vec3 goal[2], const bool has[2], RetargetResult* res);

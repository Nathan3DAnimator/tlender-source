// Tools on the editable motion path (plan item AM9), on top of plan item I10 (anim_trail.h): a brush that smooths the
// path, a time handle that moves a keyed point of the path to another frame, and the frames of a zoetrope (the
// neighboring poses side by side). What changes is always the keys of the target on a layer: plain keys.
//
// One of the optional pose tools (rule 15.0 of the plan). No ImGui; ui_trail_tools.c is the interface.
#pragma once
#include <stdbool.h>

#include "scene.h"

// The frames where the target (an object, or a bone of an armature object: bone >= 0) has a key on the layer, in
// order. Returns how many (at most cap written).
int trail_keyed_frames(const Scene* s, int object, int bone, int layer, int* out, int cap);

// Smoothing: each of the `n` given keyed frames moves its path point toward the middle of the points of the keyed
// frames before and after it (all keys of the target count as neighbors), by `strength` (0..1); the new places are
// computed from the path as it was, then each is keyed through motion_trail_move_key (a free target moves, a connected
// bone turns). The first and the last key of the target do not move. Returns how many points were moved.
int trail_smooth(Scene* s, int object, int bone, const int* frames, int n, float strength, int layer);
// How rough a path is: the mean of |p[i-1] - 2 p[i] + p[i+1]| over its keyed points (world units). Smoothing lowers it.
float trail_roughness(Scene* s, int object, int bone, int layer);

// Time handle: the keys of the target at `frame` on the layer go to `new_frame` (every curve of the target that has a
// key there; the handles move with them). It stays between the keys before and after (a key never passes another).
// Returns the frame the keys ended at (frame when nothing moved).
int trail_retime(Scene* s, int object, int bone, int frame, int new_frame, int layer);

// Zoetrope: the frames shown around `frame` (count before and after, every `step`), and where each one is drawn: its
// index from -count to +count (0 the current frame) times the spacing along the view's right. Returns how many frames
// (at most cap); offset[i] receives the index.
int zoetrope_frames(int frame, int count, int step, int frame_start, int frame_end, int* frames, int* offset, int cap);

// Lookdev (plan item I43): a turntable around an object, variants (the takes of takes.h: material per slot, camera,
// visibility) and an A/B comparison of two render snapshots side by side. The Lookdev tab (WS_LOOKDEV) shows them.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "scene.h"

// The turntable: an Empty "Turntable" at the center of the target's bounds, its Z rotation keyed linearly from 0 to
// 360 degrees over `frames` frames from the scene's start (the first frame of the next turn is the first again), and a
// camera "Turntable Camera" parented to it that frames the bounds from elevation_deg above the horizon. The camera
// becomes the scene's (the active object stays) and the frame range is set to the turn. The ones made before for the
// same target are reused. Returns the camera's index, -1 when it can't (no target, no memory).
int lookdev_turntable(Scene* s, int target, int frames, float elevation_deg);
// The pivot of a turntable made for the target (the Empty), -1: none.
int lookdev_turntable_pivot(const Scene* s, int target);

// A snapshot: a render image (linear RGB, 3 floats per pixel) kept to compare.
typedef struct LookdevShot {
    float* rgb;
    int w, h;
    char label[64];
} LookdevShot;

typedef struct LookdevAB {
    LookdevShot a, b;
    float split; // 0..1: where the A half ends (0.5)
} LookdevAB;

void lookdev_shot_free(LookdevShot* s);
bool lookdev_shot_take(LookdevShot* s, const float* rgb, int w, int h, const char* label); // a copy; false without memory
// The comparison: A's pixels left of split * w, B's right of it (both resized to A's size by the nearest pixel), and a
// one-pixel white line between. out: w * h * 3 floats. False when A or B is empty.
bool lookdev_compose_ab(const LookdevAB* ab, float* out);
// The mean difference between A and B (0: the same), over A's size.
float lookdev_ab_difference(const LookdevAB* ab);

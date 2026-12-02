// The pose library's previews: a square image of a stored pose seen through the scene camera (or a given camera:
// the 3D view when the scene has none), path traced on the CPU in the background. No UI.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "render.h"
#include "scene.h"

#define POSETHUMB_SIZE 160 // pixels (square)

typedef struct PoseThumbJob PoseThumbJob;
// Puts the pose on the armature of armature_object (every bone it has, fully), builds the render scene seen from cam
// (NULL: the scene camera; without one, a front view), moved along its direction so the posed character fills the
// square (posethumb_frame), at size x size, then puts the
// bones back as they were. The rendering runs in `threads` threads. NULL with the reason in err.
PoseThumbJob* posethumb_start(Scene* s, int armature_object, const Action* pose, const RenderCamera* cam, int size,
                              int samples, int threads, char* err, size_t err_cap);
// 0 still rendering, 1 done (rgba: size * size * 4 bytes, top row first), -1 failed.
int posethumb_poll(PoseThumbJob* j, uint8_t* rgba);
float posethumb_progress(PoseThumbJob* j); // 0..1
void posethumb_free(PoseThumbJob* j);
// The same, waiting for it.
bool posethumb_make(Scene* s, int armature_object, const Action* pose, const RenderCamera* cam, int size, int samples,
                    uint8_t* rgba, char* err, size_t err_cap);
// A square camera from a view: eye, forward, up and the vertical field of view (radians).
void posethumb_camera_from_view(RenderCamera* out, vec3 eye, vec3 forward, vec3 up, float fov, int size);
// Keeps cam's direction and moves it (or sets the orthographic size) so the box lo..hi fills the square with a margin;
// no shift, depth of field or clipping.
void posethumb_frame(RenderCamera* cam, vec3 lo, vec3 hi);

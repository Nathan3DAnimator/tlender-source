// The takes in the app (plan item I37; takes.h): the operations behind "Takes" in the Output tab. Each change pushes
// its undo step.
#pragma once
#include <stdbool.h>

#include "app.h"

// A new take that takes what the scene shows now: the render camera and, for the selected objects (every object when
// none is selected), their materials and render visibility.
void app_take_add(App* app);
void app_take_remove(App* app, int index);
void app_take_rename(App* app, int index, const char* name);
void app_take_capture(App* app, int index);            // the same capture into an existing take
void app_take_apply(App* app, int index);              // the take's overrides into the scene (one undo step)
void app_take_set_camera(App* app, int index, int camera); // an object index, -1: none
void app_take_set_enabled(App* app, int index, bool enabled);
void app_take_set_quality(App* app, int index, int samples, int percent, bool done); // 0: the scene's
void app_shot_set_take(App* app, int shot, int take);  // -1: the shot renders the scene as it is

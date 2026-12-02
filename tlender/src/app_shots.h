// The shots in the app (plan item P4; shots.h): the operations behind "Shots" in the Output tab, the queue file of
// the episode and its render in a process of its own. Each change pushes its undo step.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "app.h"

// A new shot after the last one (48 frames; the scene's range when it is the first), filmed by the active camera (or
// the scene's render camera). The scene's last frame moves out to the shot's end when the shot ends after it.
void app_shot_add(App* app);
void app_shot_remove(App* app, int index);
void app_shot_rename(App* app, int index, const char* name);
void app_shot_set_range(App* app, int index, int start, int end, bool done); // done false while a field is dragged
void app_shot_set_camera(App* app, int index, int camera);                   // an object index, -1: the scene's camera
void app_shot_set_enabled(App* app, int index, bool enabled);
void app_shots_set_use(App* app, bool use);
void app_shot_goto(App* app, int index); // the timeline goes to the shot's first frame and the shot becomes the active one
// The scene's range becomes the shots' (the first start to the last end).
void app_shots_fit_range(App* app);

// Writes the episode's queue beside the scene's file ("<scene>.fila.txt": --render <scene> --shots [--accum n] --video
// //<scene>.mp4) and gives its path. False (with the reason in the status bar) when the scene has no file or no shots.
bool app_shots_write_queue(App* app, int accum, bool video, char* out_path, size_t cap);
// Writes the queue and starts it in a process of its own (tlender.exe --queue ...): the program stays free, and the
// queue continues from where it stopped when it is started again. The scene must be saved first.
bool app_shots_render_queue(App* app, int accum, bool video);
// Each enabled shot whose frames were rendered becomes an image sequence strip of the sequencer at the shot's start,
// on a free channel: the episode's edit in the video editor. Returns how many strips were added.
int app_shots_to_sequencer(App* app);

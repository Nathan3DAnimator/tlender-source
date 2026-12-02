// Cached playback in the app (I9, app_playcache.c): the rig graph's memo (rig.h) on while the timeline plays, the play
// range evaluated in the background while the program is idle, and which frames are done (the timeline's ruler).
#pragma once
#include <stdbool.h>

struct App;

// Once per interface frame, after the playback's own tick.
void app_playcache_tick(struct App* app);
bool app_playcache_frame_done(const struct App* app, int frame);
void app_playcache_progress(const struct App* app, int* done, int* total);
void app_playcache_free(void);

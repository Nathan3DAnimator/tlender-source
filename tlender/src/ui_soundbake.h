// The Graph Editor's Bake Sound to F-Curves popup (plan item I38; the baking itself is sound_bake.h).
#pragma once
#include <stdbool.h>

#include "sound_bake.h"

struct App;

void ui_soundbake_open(void);           // the popup opens on the next ui_soundbake_draw
void ui_soundbake_draw(struct App* app); // called by the Graph Editor every frame
// Bakes into the active object's channel (one undo step); false with the reason in the status bar.
bool app_sound_bake(struct App* app, const char* path, int channel, const SoundBakeSettings* b);

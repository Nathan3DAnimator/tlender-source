// The Lookdev tab of the 3D view's side panel and its actions (plan item I43; lookdev.h holds the data side).
#pragma once
#include <stdbool.h>

#include "lookdev.h"

struct App;

void ui_lookdev_sidebar_body(struct App* app);
// The turntable of the active object (one undo step); false with the reason in the status bar.
bool app_lookdev_turntable(struct App* app, int frames, float elevation_deg);
// The last render (denoised when it was) kept as A or B (its label: the applied take's name, else "A" / "B").
bool app_lookdev_snapshot(struct App* app, bool b);
// A and B side by side (lookdev_compose_ab) written as a PNG at path and opened in the image library.
bool app_lookdev_compare(struct App* app, const char* path);
LookdevAB* ui_lookdev_ab(void); // the comparison kept (the tests and the smoke phase read it)

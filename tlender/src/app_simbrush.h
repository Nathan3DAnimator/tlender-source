// The velocity brush in the program (S29; sim_brush.h makes the force): armed from the smoke domain's panel, it takes
// the left button in the 3D View in Object Mode. A drag paints a stroke on the plane that faces the view through the
// domain's center, each sample with the scene's frame at that moment (paint while the timeline plays, or stopped: the
// stroke is then spread over a few frames); releasing the button turns the stroke into the animated force, pushes one
// undo step and outdates the simulations' caches so they run again following it. Right click or Esc drops the stroke.
#pragma once
#include <stdbool.h>

#include "sim_brush.h"

struct App;

bool app_simbrush_armed(void);
void app_simbrush_arm(struct App* app, bool on, int domain_object);
SimBrushSettings* app_simbrush_settings(void); // the panel edits them
bool app_simbrush_painting(void);
// input.c: a left press in the 3D View (true: the brush took it), the drag, the release (confirm) or cancel.
bool app_simbrush_begin(struct App* app, float mx, float my);
void app_simbrush_update(struct App* app, float mx, float my);
void app_simbrush_end(struct App* app, bool confirm);
// The force made by the last stroke (-1: none): the internal test and the panel's line.
int app_simbrush_last_object(void);

// Grass fields in the UI (ui_grass.c): registered in app_sim_registry.c; the modifier's panel draws the same settings as
// the Physics tab.
#pragma once
#include "grass_settings.h"

struct App;

void ui_grass_register(void);
void ui_grass_settings(struct App* app, int object, GrassSettings* g);

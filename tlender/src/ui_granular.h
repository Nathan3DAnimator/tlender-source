// The deformable terrain's UI (ui_granular.c): registered in app_sim_registry.c; the modifier's panel draws the same
// settings as the Physics tab.
#pragma once
#include "granular_settings.h"

struct App;

void ui_granular_register(void);
void ui_granular_settings(struct App* app, int object, GranularSettings* gs);

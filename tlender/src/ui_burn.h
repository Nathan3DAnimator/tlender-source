// Burning and the wet layer's UI (ui_burn.c): registered in app_sim_registry.c; the modifiers' panels draw the same
// settings as the Physics tab.
#pragma once
#include "surface_fx_settings.h"

struct App;

void ui_burn_register(void);
void ui_burn_settings(struct App* app, int object, BurnSettings* b);
void ui_wetlayer_settings(struct App* app, int object, WetLayerSettings* w);

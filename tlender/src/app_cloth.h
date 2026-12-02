// The app's operations on cloth, soft bodies and ropes (the UI is ui_cloth.c; the simulation cloth.c / rope.c).
#pragma once
#include <stdbool.h>

struct App;

// Adds or removes the modifier (MOD_CLOTH, MOD_SOFTBODY, MOD_ROPE) on the object; one undo step.
void app_cloth_toggle(struct App* app, int object, int type);
// Bake of a modifier over its range (the busy task with the progress bar, cancellable).
void app_cloth_bake(struct App* app, int mod_index);
// The simulated shape of the current frame becomes the mesh (one undo step).
void app_cloth_apply_shape(struct App* app, int mod_index);
// Add > Simulation > Tecidos / Corpos macios / Cordas and Object > Quick Effects (app_sim.h presets).
void app_cloth_register_presets(void);
void ui_cloth_register(void); // ui_cloth.c: the panels and the presets (app_sim_registry.c calls it)

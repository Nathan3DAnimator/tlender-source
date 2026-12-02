// Destruction and foliage in the app (app_destruction.c): the operations of the Physics tab panels, the presets and
// quick effects, and the "break here" tool (a click on the surface sets the impact and fractures again).
#pragma once
#include <stdbool.h>

#include "destruction.h"
#include "foliage.h"

struct App;

// Fractures the object with these settings (progress bar; one undo step). points NULL: from the settings.
void app_destruction_fracture(struct App* app, int object, const FractureSettings* fs, const DestrGlue* glue);
void app_destruction_remove(struct App* app, int index, bool keep_pieces);
void app_destruction_apply_glue(struct App* app, int index);
// Meshes the destruction left without users: their GPU buffers released, then freed.
void app_destruction_free_meshes(struct App* app);
// "Break here": the next click on the object's surface sets the impact point and fractures from it.
void app_destruction_break_here(struct App* app, int object);
bool app_destruction_break_armed(const struct App* app);
// input.c: the tool's click (true: consumed).
bool app_destruction_input(struct App* app, float mx, float my, bool hover);

void app_foliage_make(struct App* app, int object);
void app_foliage_regenerate(struct App* app, int index);
void app_foliage_destroy(struct App* app, int index);
void app_foliage_remove(struct App* app, int index);

void ui_destruction_register(void); // app_sim_registry.c (ui_destruction.c)

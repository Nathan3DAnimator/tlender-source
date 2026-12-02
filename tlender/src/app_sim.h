// The UI side of the simulations (sim.h): what each simulation shows in the Physics tab, in Add > Simulation and in
// Object > Quick Effects. Each session of the physics wave registers its panels and presets in app_sim_registry.c
// (one line each); ui_sim.c draws them, so no session edits ui.c / ui_particles.c for its entry points.
#pragma once
#include <stdbool.h>

#include "math3d.h"

struct App;

// A button + panel of the Physics tab (Blender's Physics properties: Rigid Body, Cloth, Fluid...).
typedef struct SimPanel {
    const char* id;            // "rigid", "rigid_constraint", "cloth", "smoke_domain"...
    const char* name;          // msgid of the button and the panel ("Corpo rígido")
    int icon;                  // UiIcon
    int order;                 // buttons in this order (rigid 10, destruction 20, cloth 40, smoke 60...)
    // The button shows for this object (e.g. meshes only).
    bool (*available)(struct App* app, int object);
    // It is on for the object (the button reads "Remover ..." and the panel shows).
    bool (*enabled)(struct App* app, int object);
    // Turns it on / off (pushes its own undo step).
    void (*toggle)(struct App* app, int object);
    // The settings (called inside the tab, after the buttons, when enabled). Use ui_panel_begin / ui_panel_end.
    void (*draw)(struct App* app, int object);
} SimPanel;

// A ready-made effect: Add > Simulation > <category> > <name>, and with `quick` also Object > Quick Effects (applied to
// the selected objects, like Blender's Quick Smoke / Quick Liquid / Quick Explode).
typedef struct SimPreset {
    const char* category;      // msgid of the submenu ("Corpos rígidos", "Fogo e fumaça", "Líquidos"...)
    const char* name;          // msgid ("Vela", "Explosão aérea", "Represa rompendo"...)
    const char* hint;          // msgid of the tooltip (may be NULL)
    int icon;                  // UiIcon
    bool quick;                // also in Object > Quick Effects (needs selected objects)
    void (*apply)(struct App* app, const struct SimPreset* preset); // makes it (its own undo step)
    int index;                 // free for the owner (its table index)
} SimPreset;

bool app_sim_panel_register(const SimPanel* p);   // up to 64; same id replaces
bool app_sim_preset_register(const SimPreset* p); // up to 1024
int app_sim_panel_count(void);
const SimPanel* app_sim_panel_at(int i);
int app_sim_preset_count(void);
const SimPreset* app_sim_preset_at(int i);
void app_sim_register_builtin(void); // app_sim_registry.c: one line per simulation of the wave

// Physics tab > Simulations: Bake all / Free all bakes / Reset caches (tasks.h progress), for the buttons of ui_sim.c.
void app_sim_bake_all(struct App* app);
void app_sim_free_all_bakes(struct App* app);
void app_sim_reset_all(struct App* app);
// The bake queue (sim_bake.h), run by app_sim_tick a slice per UI frame so the window keeps answering: every simulation
// of the scene, or one instance (type id + its name). Stop interrupts it (what is done stays in the files).
void app_sim_queue_all(struct App* app);
void app_sim_queue_one(struct App* app, const char* type_id, const char* name);
void app_sim_queue_stop(struct App* app);
// main.c, every UI frame before the evaluation: holds the simulations while objects move and simulates what is missing
// a slice at a time (sim_background_tick), with a task while it lasts.
void app_sim_tick(struct App* app);
bool app_sim_busy(void); // the last app_sim_tick stepped simulations toward the scene frame (the Rendered viewport waits)
// Where an Add > Simulation preset goes: the bottom center of the active selected object's bounds (the simulation made
// where the object is; *size its bounds' size), else the 3D cursor (*size zero).
vec3 app_sim_preset_anchor(struct App* app, vec3* size);

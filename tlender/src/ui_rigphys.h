// The UI of the rig physics (rigphys.h): the Bone tab's Dynamics and Muscle & Fat panels, the Physics tab's panels
// (registered with app_sim.h) and the Muscles & Fat modifier's panel, plus the viewport overlay of the capsules.
#pragma once
#include <stdbool.h>

#include "rigphys_settings.h"

struct App;
struct Armature;
struct ImDrawList;

void ui_bone_physics_panels(struct App* app, struct Armature* a, int bone, bool edit); // Bone tab (ui.c): a summary
// The Bone Simulation tab (ui_bonesim.c) draws these: a bone's settings by its kind, its muscle and fat, the solver.
void ui_bone_dyn_params(struct App* app, struct Armature* a, int bone);
void ui_bone_tissue_panel(struct App* app, struct Armature* a, int bone);
void ui_rigphys_arm_settings(struct App* app, int object);
void ui_bone_sim_tab(struct App* app); // the Properties tab (ui.c)
void ui_tissue_settings(struct App* app, int object, TissueSettings* t);              // the modifier's panel (ui_modifiers.c)
void ui_rigphys_overlays(struct App* app, struct ImDrawList* dl);                     // viewport (ui.c)
void ui_rigphys_register(void);                                                       // app_sim_registry.c

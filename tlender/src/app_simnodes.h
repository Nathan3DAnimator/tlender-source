// The app side of the simulation nodes (simnodes.h): the sync every frame, the templates, bake / free / export of a
// solver node, the material of a domain, and the node <-> object selection.
#pragma once
#include <stdbool.h>

#include "sim.h"

struct App;
struct NodeTree;

// main.c, every UI frame before app_sim_tick: a change in the Properties comes back to the nodes, a change of the tree
// goes to the objects (only in Object Mode, and not while an object is being transformed). The live preview: the
// simulations see the new settings and simulate again in the background (app_sim_tick).
void app_simnodes_tick(struct App* app);
const char* app_simnodes_warning(const struct App* app); // the last sync's problem, "" none
int app_simnodes_object_count(const struct App* app);     // objects the tree keeps (header)

void app_simnodes_template(struct App* app, int index); // makes the template (an undo step)
void app_simnodes_adopt(struct App* app);              // nodes for the scene's simulations no node keeps yet
void app_simnodes_clear(struct App* app);              // removes every node (their objects go too), an undo step

// A solver node (gas / liquid / terrain): its SimType instance and stats; bake, free, reset.
bool app_simnodes_instance(struct App* app, int node, const SimType** type, int* instance);
bool app_simnodes_stats(struct App* app, int node, SimStats* out);
void app_simnodes_bake(struct App* app, int node);
void app_simnodes_free_bake(struct App* app, int node);
void app_simnodes_reset(struct App* app, int node);
// The Export node: the frames of its simulation into files (a task with progress).
void app_simnodes_export(struct App* app, int node);
// The Material node: a new material for the domain (fire / smoke / water / soil by the solver), or the domain made
// active and a Shader Editor opened on it.
void app_simnodes_new_material(struct App* app, int node);
void app_simnodes_edit_material(struct App* app, int node);
// The node's object selected and active in the 3D view.
void app_simnodes_focus(struct App* app, struct NodeTree* t, int node);

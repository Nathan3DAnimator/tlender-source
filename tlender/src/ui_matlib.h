// The material library window (ui_matlib.c) and the Layers panel of the Material tab (ui_matlayers.c).
#pragma once
#include <stdbool.h>

#include "app.h"
#include "nodes.h"

enum { MATLIB_APPLY = 0, MATLIB_LAYER = 1 };

void ui_matlib_open(App* app, int mode); // MATLIB_APPLY: on the active slot; MATLIB_LAYER: a layer of the active material
void ui_matlib_close(void);
void ui_matlib_draw(App* app);           // every frame (draws only while open)
bool ui_matlib_is_open(void);
bool ui_matlib_matches(int preset, const char* query); // the search (name, explanation, group, extra words)
// Tests: the cells drawn in the last frame, the spheres made so far, the last preset clicked, the search text
int ui_matlib_shown(void);
int ui_matlib_thumbs_done(void);
int ui_matlib_last_pick(void);
void ui_matlib_set_query(const char* q);
bool ui_matlib_cell_center(int preset, float* x, float* y); // drawn in the last frames: its middle
bool ui_matlib_thumb_ready(int preset);
int ui_matlayers_drawn(void); // layers the Material tab drew in the last frame
int ui_matparams_drawn(void); // parameters it drew

// The Material tab's Surface as layers (material_layers.h): the stack top to bottom, each with its shader, mask and
// opacity, "+ Layer" and "From the library". out: the Material Output.
void ui_matlayers_panel(App* app, NodeTree* t, int out);
// The material's parameters (material_instance.h) as plain fields, and the instance's overrides; mat: its index.
void ui_matparams_panel(App* app, int mat);
// The right-click menu items of a node input (Expose as parameter), for the input being drawn (node_editor.c).
void ui_matparam_menu_items(App* app, NodeTree* t, int node, int sock);

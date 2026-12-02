// Geometry Nodes in the interface (ui_geonodes.c).
#pragma once

struct App;
struct NodeTree;
struct ImDrawList;
struct Modifier;

void ui_geonodes_header(struct App* app, struct NodeTree* t); // the editor's header after its menus
void ui_geonodes_empty(struct App* app, struct ImDrawList* dl, float x0, float y0, float x1, float y1); // no group: New
void ui_geonodes_modifier_panel(struct App* app, struct Modifier* md); // Properties > Modifiers > Geometry Nodes

// Geometry Nodes from the app (plan item M2): the group the Geometry Node Editor edits (the active object's Geometry
// Nodes modifier, as Blender's editor follows the active modifier), New / Duplicate / pick a group, and opening the editor.
#pragma once
#include <stdbool.h>

struct App;
struct NodeTree;

// The modifier the Geometry Node Editor edits: the active object's active modifier when it is a Geometry Nodes one,
// else its first Geometry Nodes modifier; -1 none (an index into Scene.mods).
int app_geonodes_modifier(struct App* app);
// That modifier's group tree, NULL (no modifier or no group). mod (may be NULL) gets the modifier.
struct NodeTree* app_geonodes_tree(struct App* app, int* mod);
// The active mesh object gets a Geometry Nodes modifier with a new group (the editor's New); the modifier's index or -1.
int app_geonodes_add(struct App* app);
// The modifier gets a new group (the panel's New) / a copy of its group (Duplicate) / the group `group` (-1: none).
bool app_geonodes_new_group(struct App* app, int mod);
bool app_geonodes_duplicate_group(struct App* app, int mod);
bool app_geonodes_set_group(struct App* app, int mod, int group);
// A Geometry Node Editor shown: the one of this workspace, else a floating window.
void app_geonodes_show_editor(struct App* app);
// The modifier baked (its result kept in the file, the group no longer evaluated) / back to evaluating (M2b).
bool app_geonodes_bake(struct App* app, int mod);
void app_geonodes_bake_clear(struct App* app, int mod);
// Every frame (main.c): a group changed in the editor makes its modifiers evaluate again.
void app_geonodes_tick(struct App* app);

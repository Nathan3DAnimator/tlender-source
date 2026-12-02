// The app side of the crowd nodes (crowd.h): the templates, bake / free / reset of a crowd, the crowd anim graph of an
// agent type (made from its clips, edited in the AnimGraph editor), and the node <-> object selection.
#pragma once
#include <stdbool.h>

struct App;
struct NodeTree;

// main.c, every UI frame: the crowds brought to the scene's frame when their tree or what they read changed (not while
// objects are being moved: they follow when the move ends).
void app_crowd_tick(struct App* app);
void app_crowd_template(struct App* app, int index); // makes the template (an undo step)
void app_crowd_clear(struct App* app);              // removes every node, an undo step
// A Crowd Simulation node: its crowd's index (crowd_count / crowd_at order), -1.
int app_crowd_index(const struct App* app, int node);
void app_crowd_bake(struct App* app, int node);
void app_crowd_free_bake(struct App* app, int node);
void app_crowd_reset(struct App* app, int node);
void app_crowd_bake_all(struct App* app);
// A Crowd anim graph node: a new graph from its agent's clips (idle / walk / run by name), and the AnimGraph editor on it.
void app_crowd_graph_new(struct App* app, int node);
void app_crowd_graph_edit(struct App* app, int node);
// The node's object selected and active in the 3D view.
void app_crowd_focus(struct App* app, struct NodeTree* t, int node);
// Exports the crowds (crowd_export): a file dialog for Alembic (.abc) or USD (.usd), the meshes and the agents' points.
void app_crowd_export(struct App* app, bool alembic);
// The Crowd Simulation node's disk cache folder from the native folder picker.
void app_crowd_pick_cache(struct App* app, int node);

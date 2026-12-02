// Retopology in the app (app_retopo.c): the Retopology workspace's tools on the edited mesh, all landing on the target
// object's surface (Scene.retopo): Draw (Quad Draw / Poly Build / PolyPen: dots, extending the border, Shift fills a
// quad, Ctrl inserts a loop, Ctrl+Shift deletes, dragging a vertex moves it and welds it), Strips (PolyStrips),
// Contours, Strokes, Tweak and Relax brushes, Guides for the automatic retopology; the operators (Patch, Project,
// Relax the selection, X mirror) and the automatic retopology running in the background with a progress bar. The UI
// is ui_retopo.c; the geometry is retopo.h / autoretopo.h.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "autoretopo.h"
#include "retopo.h"
#include "retopo_tools.h"

struct App;
struct EditOverlay;

typedef enum RetopoOp {
    RT_OP_NEW_MESH = 0, RT_OP_PATCH, RT_OP_PROJECT, RT_OP_RELAX, RT_OP_MIRROR, RT_OP_AUTO, RT_OP_CLEAR_GUIDES,
    RT_OP_UNDO_GUIDE, RT_OP_TARGET_ACTIVE, RT_OP_EDIT_RETOPO, RT_OP_COUNT
} RetopoOp;

RetopoState* app_retopo(struct App* app); // created on first use
void app_retopo_free(struct App* app);
// True in the Retopology workspace with a target set (the tools and the overlay apply).
bool app_retopo_active(struct App* app);
int app_retopo_target(struct App* app); // the target object, -1
bool app_retopo_set_target(struct App* app, int object);
// The retopo mesh (Scene.retopo.mesh): the mesh drawn over the target, -1 none. Selecting it in the workspace enters
// Edit Mode on it; selecting any other mesh makes that one the target (app_retopo_tick).
int app_retopo_mesh_object(struct App* app);
void app_retopo_set_mesh(struct App* app, int object);
void app_retopo_set_tool(struct App* app, int tool);
void app_retopo_op(struct App* app, int op);
// Each frame (input.c): the background job's end, then the tools' mouse; true when the frame's input is taken.
void app_retopo_tick(struct App* app);
bool app_retopo_input(struct App* app, float mx, float my, bool hover, bool keys_ok);
// During G/R/S in the workspace with Project on: the moving vertices land on the surface (Face Project).
void app_retopo_after_transform(struct App* app);
// The Retopology overlay of the renderer for the frame.
void app_retopo_overlay(struct App* app, struct EditOverlay* e);
bool app_retopo_running(struct App* app);
float app_retopo_world_per_px(struct App* app, vec3 world);

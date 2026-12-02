// 3D text, Loft and Spline Wrap in the app (plan item I28; text3d.h, loft.h, the Spline Wrap modifier). Each one
// pushes its undo step.
#pragma once
#include <stdbool.h>

#include "app.h"
#include "loft.h"
#include "text3d.h"

// Add > Texto 3D: a text curve at the 3D cursor ("Texto", the system's font, 0.1 m of depth, a small bevel). Returns
// the object, -1 (the reason in the status bar).
int app_add_text3d(App* app);
// The active text curve's text, font or sizes changed: the outlines are built again (one undo step when done).
bool app_text3d_update(App* app, const TextData* td, bool done);
// Loft through the selected curve objects, in the order they were selected (the active one last; ties: the scene's
// order): a new mesh object "Loft". Returns the object, -1.
int app_loft_selected(App* app, const LoftSettings* ls);
// Scene level, for the tests: the same with the curves given (object indices, in order); the mesh in the space of
// the first curve's object. Returns the new object, -1.
int scene_loft_curves(Scene* s, const int* curves, int n, const LoftSettings* ls);
// The active mesh gets a Spline Wrap along the other selected curve object (one undo step). Returns the modifier, -1.
int app_spline_wrap_add(App* app);

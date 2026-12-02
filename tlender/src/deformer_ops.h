// Scene operations of the studio deformers (plan item I21): what the panel's buttons do, without interface (the tests
// and the app's self test call them too). `index` is the modifier's place in Scene.mods.items.
#pragma once
#include <stdbool.h>

#include "scene.h"

// Cluster and Soft Mod: the handle as it is now becomes the rest (the modifier then changes nothing until the handle
// moves). The Soft Mod's falloff center goes to the handle's origin when move_center. False without a handle.
bool deformer_bind_handle(Scene* s, int index, bool move_center);
// A new Empty as the modifier's handle, bound: at the weighted middle of the vertices the modifier acts on (Cluster:
// the vertex group's; Soft Mod: the falloff center when one was set, else the middle of the mesh). Returns the
// object, -1 without memory or for another type. The selection and the active object stay as they were.
int deformer_handle_add(Scene* s, int index);
// Proximity Wrap: where the driver is now becomes the rest. False without a driver mesh.
bool deformer_bind_target(Scene* s, int index);
// Wire: a copy of the wire curve object as the modifier's base wire (the same curve data and place, hidden in the
// viewport, named after the wire). Returns the object, -1 without a wire curve or memory. The selection stays.
int deformer_wire_base_add(Scene* s, int index);
// Wire: the base wire has the wire's splines and points (what the modifier needs to act).
bool deformer_wire_valid(const Scene* s, int index);

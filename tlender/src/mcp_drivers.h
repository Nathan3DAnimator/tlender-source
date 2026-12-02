// The MCP tools "drivers" and "get_drivers" (MCP, slice S9): drivers (rig.h) on any property the program can drive,
// made, changed and removed in batches by names and readable paths. Main thread; no GPU.
//
// A property is {object (or scene: true), bone?, path}; path: location.x, rotation.x (an object's Euler; a bone's
// quaternion, with .w), rotation_euler.x (Euler bones), scale.x, shape_key:<name>, prop:<custom property>,
// constraint:<name>.<field>, modifier:<name>.<property>, or Blender's data path (animprop.h). Driver values are in the
// stored units (angles in radians).
//
// "drivers" {object?, remove?: [property], set?: [property + fields], add?: [property + {expr?, type?, vars?,
// enabled?}]}, in that order, one undo step. Every entry is checked before the scene changes; a call that would make a
// dependency cycle (or a driver reading what it writes) is put back, values included, and refused.
// "get_drivers" {object?, bone?, scene?, start?, count?}: each driver with its value and error.
// The table with their schemas is mcp_tools_rig.c's.
#pragma once
#include "mcp.h"

int mcp_t_drivers(McpCall* c);
int mcp_t_get_drivers(McpCall* c);

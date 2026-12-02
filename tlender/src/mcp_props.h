// The MCP tools "custom_props" and "get_custom_props" (MCP, slice S9): the custom properties (rig.h) of an object or of
// a pose bone, the switches and sliders drivers read. Main thread; no GPU.
//
// "custom_props" {object, bone?, remove?: [names], set?: {name: {value, default, min, max, soft_min, soft_max,
// description, name}}, add?: [{name, type: float|int|bool, ...the same}]}, done in that order, one undo step. Every
// entry is checked before the scene changes. A property a driver reads or writes is not removed.
// "get_custom_props" {object, bone?}: one owner's, or, without bone, the object's and every bone's that has any.
// The table with their schemas is mcp_tools_rig.c's.
#pragma once
#include "mcp.h"

int mcp_t_custom_props(McpCall* c);
int mcp_t_get_custom_props(McpCall* c);

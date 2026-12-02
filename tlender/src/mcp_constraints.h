// The MCP tools "constraints" and "get_constraints" (MCP, slice S6 of notas-dev/mcp-completo-modelagem-rig-shading.md):
// the constraint stack of a pose bone (object + bone) or of an object, edited by names. Main thread; no GPU.
//
// "constraints" {object, bone?, apply?: [names], remove?: [names], set?: {name: {fields}}, add?: [{type, fields}]}, done
// in that order, one undo step. Every entry is checked on a copy before the scene changes; a call that would make a
// dependency cycle (rig_cycle_count grows) is put back and refused. Angles are degrees.
// "get_constraints" {object, bone?}: one stack, or, without bone, the object's and every constrained bone's.
// Every type but Camera Solver is made and edited (SPLINE_IK: a Bezier through control bones, no curve object). An
// ACTION reads a named action (set_keys "action"). The table with their schemas is mcp_tools_rig.c's.
#pragma once
#include "mcp.h"

int mcp_t_constraints(McpCall* c);
int mcp_t_get_constraints(McpCall* c);

// The MCP tools "bone_settings" and "get_bone_settings": what a bone does besides where it is (armature.h): transform
// locks, its IK (Blender's pose bone IK panel), what it takes from its parent, rotation order, envelope, B-Bones, and
// the armature's display. Main thread; no GPU.
//
// "bone_settings" {armature, display?, in_front?, show_names?, show_axes?, rest_position?, set?: [{bone | bones,
// fields}]}, in order, one undo step; every entry is checked before the first bone changes. Angles in degrees.
// "get_bone_settings" {armature, bones?, start?, count?}. The table with their schemas is mcp_tools_rig.c's.
#pragma once
#include "mcp.h"

int mcp_t_bone_settings(McpCall* c);
int mcp_t_get_bone_settings(McpCall* c);

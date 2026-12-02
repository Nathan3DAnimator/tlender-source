// The MCP tools "bone_shapes" and "get_bone_shapes": how pose bones are drawn (armature.h: the built-in control shapes,
// the custom shape object with its transform bone, offsets, scale and wire; the bone colors), for many bones at once.
// Main thread; no GPU (the viewport reads the bones' fields).
//
// "bone_shapes" {armature, show_shapes?, set?: [{bone | bones, reset?, shape?, shape_scale?, hide_bone?, object?,
// transform_bone?, offset?, rotation?, scale?, scale_to_bone_length?, wireframe?, wire_width?, color?, pose_color?}]},
// in order, one undo step; every entry is checked before the first bone changes. Angles in degrees.
// "get_bone_shapes" {armature, bones?, start?, count?}: the bones given, or every bone not drawn as a plain one.
// The table with their schemas is mcp_tools_rig.c's.
#pragma once
#include "mcp.h"

int mcp_t_bone_shapes(McpCall* c);
int mcp_t_get_bone_shapes(McpCall* c);

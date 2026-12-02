// What the MCP tool modules share (MCP fase 1, notas-dev/mcp-modelagem-auditoria.md "Fase 1: contratos"): the
// argument and answer helpers of mcp_tools.c, made public so the new tools live in files of their own instead of
// growing mcp_tools.c, and the tables those files add to the tool list.
//
// Thread: main thread only (mcp_serve_tick / mcp_handle / mcp_resume, between frames, outside any command buffer
// recording). No Vulkan here: a tool changes CPU data (Scene, Mesh, World) through their own functions and the
// renderer picks the change up in its next renderer_prepare (gpu_dirty, revisions); a tool never touches a GpuBuffer,
// never calls vkDestroy* / vkFreeMemory and never frees a Mesh slot that may have GPU buffers.
//
// The rules every tool of these modules keeps (the tests of each module check them):
//  1. Validate everything first, then write. Once the scene is changed the tool never returns an error (a failure
//     after a change would leave the change without its undo step: finish_call pushes one only when !error); what went
//     only half right is a "warnings" entry of a successful answer. If a write fails midway (no memory), the tool puts
//     the data back as it was (mesh_snap_capture before, mesh_snap_restore: mesh_undo.h; the snapshot is the tool's,
//     mesh_snap_free on every path) and then fails with changed = false.
//  2. One undo step per call: set c->changed = true (and c->undo_label, "tool object") and never push one itself.
//  3. At most one mesh_rebuild per mesh per call made by the tool (the operators of mesh_ops.h rebuild inside, that
//     one counts); positions only: mesh_update_positions_verts / mesh_update_positions, no rebuild.
//  4. Reading tools have McpToolInfo.edits = false (they stay in the read only access); a tool that changes anything,
//     the mesh selection included, has edits = true.
//  5. No path argument: nothing reads or writes a file chosen by the AI (pictures come back in memory, McpCall.png).
//  6. Answers: compact JSON in c->text (mcp_put_json), lists paginated (start, count, next), numbers with 6 significant
//     digits. An error says what was wrong, the valid range and what to call to fix it, e.g.
//     "faces[12][2] is vertex 40, the mesh has 38 vertices (0..37)" or "the indices are from topo 812, the mesh is at
//     topo 815 now (mesh_op changed it): call get_mesh again".
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "io_json.h"
#include "math3d.h"
#include "mcp.h"

struct Scene;
struct OpContext;
struct NodeTree;

// --- Arguments (mcp_tools.c; the same as its static arg_* functions, which become these) ---------------------------
// Pointers into c->args: valid until the call ends (finish_call frees the request's JsonDoc). Never kept in c->state.
const JsonValue* mcp_arg(McpCall* c, const char* name);
const char* mcp_arg_str(McpCall* c, const char* name, const char* def);
double mcp_arg_num(McpCall* c, const char* name, double def);
bool mcp_arg_bool(McpCall* c, const char* name, bool def);
bool mcp_arg_vec3(McpCall* c, const char* name, vec3* out);           // [x,y,z] or one number for all three
int mcp_arg_names(McpCall* c, const char* name, const char** out, int cap); // array of strings or one string

// Objects and materials by name (exact, then any case); -1 when missing.
int mcp_find_object(const struct Scene* s, const char* name);
int mcp_find_material(const struct Scene* s, const char* name);
// The object named by argument `key`: 0 and *out set, or nonzero after mcp_fail ("no object named..., list_objects has
// the names" / "\"key\" is required").
int mcp_need_object(McpCall* c, const char* key, int* out);

// An OpContext for the operators with undo_push NULL (the call is the undo step). The caller owns the struct (stack).
void mcp_op_ctx(McpCall* c, struct OpContext* oc);

// --- Answers (mcp_tools.c) --------------------------------------------------------------------------------------------
// Appends the writer's JSON to the answer and frees the writer (jw_free) in every case.
void mcp_put_json(McpCall* c, JsonWriter* w);
// A number as the answers write it: 6 significant digits, -0 and |v| < 5e-7 as 0 (coordinates, areas, lengths).
void mcp_jw_num(JsonWriter* w, double v);
void mcp_jw_kv3(JsonWriter* w, const char* key, vec3 v); // "key":[x,y,z] with mcp_jw_num
// The object's short description of create_object (name, type, location, collection), as list_objects writes it.
void mcp_write_object_brief(JsonWriter* w, const struct Scene* s, int obj);
// Object placement shared by create_object and create_mesh: selection, collection (made if missing), material.
void mcp_select_only(struct Scene* s, int obj);
int mcp_put_in_collection(struct Scene* s, int obj, const char* name, bool create); // the collection, -1

// A picture for the answer: rgba (w x h, RGBA8, the caller's; read only) scaled to at most max_size on its longer side
// (box filter) and encoded as PNG into c->png (malloc'd; McpCall owns it, call_free frees it). Writes nothing to the
// text (mcp_tools.c's picture() = this + {"width","height"}). The PNG goes through the one temporary file the server
// already uses (mcp_picture.png in the configuration folder, removed right after). False: nothing set.
bool mcp_png(McpCall* c, const uint8_t* rgba, int w, int h, int max_size, int* out_w, int* out_h);

// --- Node trees (F4) ----------------------------------------------------------------------------------------------
// The body of edit_material on any tree (remove_nodes, add_nodes, inputs, props, unlinks, links from c->args), moved
// out of t_edit_material, which then calls it with MCP_TREE_MATERIAL. Both kinds are all or nothing: the edits run on a
// copy, and any bad entry (an unknown argument, name, type, socket or node data) leaves the tree as it was (rule 1).
// MCP_TREE_WORLD also takes only the node types of node_type_in_world (world.h) and "image" only as the image of a node
// already in the scene (any material or the World): never a path (rule 5); MCP_TREE_MATERIAL takes "image" as it
// always did. Returns how many edits were done (0 after a refusal); sets c->changed when > 0.
// MCP_TREE_GROUP: a node group's own tree (edit_node_group): "image" as the World's rule (never a path), no Material /
// World Output, "NodeGroupInput" / "NodeGroupOutput" are the group's, and no group inside itself. In every kind a group is
// used by add_nodes {"type": "ShaderNodeGroup", "group": name}.
enum { MCP_TREE_MATERIAL = 0, MCP_TREE_WORLD = 1, MCP_TREE_GROUP = 2 };
int mcp_edit_node_tree(McpCall* c, struct NodeTree* t, int kind);

// "nodes" and "links" of t into the writer's open object, as get_material writes them (a group instance has "group").
// False without memory.
bool mcp_jw_node_tree(JsonWriter* w, const struct NodeTree* t, bool all_inputs);

// --- The modules' tool tables ------------------------------------------------------------------------------------
// mcp_tool_count / mcp_tool_info / mcp_tool_find (mcp.h) list mcp_tools.c's k_tools first, then these tables in this
// order (tools/list, api_ref.c and the tests see one list). Static const arrays of each module; names unique over all
// (test: no repeated name). An empty module returns { NULL, 0 }.
typedef struct McpToolTable {
    const McpToolInfo* tools;
    int count;
} McpToolTable;
McpToolTable mcp_tools_mesh_table(void);   // mcp_tools_mesh.c   F1: get_mesh create_mesh set_mesh_verts set_mesh_data
McpToolTable mcp_tools_meshop_table(void); // mcp_tools_meshop.c F2: mesh_select mesh_op
McpToolTable mcp_tools_uv_table(void);     // mcp_tools_uv.c     F3: uv_unwrap set_uv
McpToolTable mcp_tools_view_table(void);   // mcp_tools_view.c   F5: render_view measure raycast
McpToolTable mcp_tools_world_table(void);  // mcp_tools_world.c  F4: set_world edit_world
// Fase 2 (notas-dev/mcp-modelagem-auditoria.md "Fase 2: contratos"), after the five above in this order. Slice F6a
// makes the four modules with empty tables ({ NULL, 0 }) and adds their cases to tool_table in mcp_tools.c, so the
// later slices only fill their own file.
McpToolTable mcp_tools_anim_table(void);   // mcp_tools_anim.c   F6: set_keys get_keys edit_keys shape_keys
McpToolTable mcp_tools_rig_table(void);    // mcp_tools_rig.c    F7: create_bones get_bones set_pose set_weights
                                           //                        get_weights bind_mesh
McpToolTable mcp_tools_sculpt_table(void); // mcp_tools_sculpt.c F8: sculpt_stroke sculpt_mask sculpt_filter remesh
                                           //                        multires
McpToolTable mcp_tools_paint_table(void);  // mcp_tools_paint.c  F9: texture_create texture_layer get_texture paint
                                           //                        decal bake_maps
McpToolTable mcp_tools_object_table(void); // mcp_tools_object.c object_op
McpToolTable mcp_tools_nodegroup_table(void); // mcp_tools_nodegroup.c create/edit/get/list/remove_node_group

// --- Shared by the fase 2 tools ---------------------------------------------------------------------------------------
// Re-evaluates the scene at its current frame after an edit (anim_evaluate_scene(frame_current) + scene_evaluate(-1)),
// so the viewport and the next render_view show what the call did. Every F6/F7 tool that changes keys, bones, pose or
// shape keys calls it once, at its end. Defined in mcp_tools.c.
void mcp_scene_refresh(struct Scene* s);

// "weighted_normal":{on, with it on its settings (Blender's names), strong_faces / weak_faces when there are any}, as
// get_object and get_mesh write it (mcp_tools_mesh.c).
struct Mesh;
void mcp_jw_weighted_normal(JsonWriter* w, const struct Mesh* m);

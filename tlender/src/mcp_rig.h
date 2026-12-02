// The rig core of the MCP tools (MCP fase 2, F7; notas-dev/mcp-modelagem-auditoria.md "Fase 2: contratos"): bones sent
// in a batch and validated before the armature changes, the pose by channels, vertex group weights by indices, and
// binding a mesh to an armature with the automatic weights as a job over several frames. mcp_rig.c (pure part: tested
// directly) and mcp_tools_rig.c (create_bones, get_bones, set_pose, set_weights, get_weights, bind_mesh). Main thread;
// no GPU (the renderer follows the armature's evaluation and armature_deform_key; the skinning tables are rebuilt when
// the groups or the bones change).
//
// Bones are edited in Object Mode straight on the Armature (rest head / tail / roll / parent), as the importers do: the
// armature needs no Edit Mode. Bones are named, never indexed, in every argument (indices move when bones are removed);
// answers give both.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "armature.h"
#include "math3d.h"
#include "mcp.h"
#include "mesh.h"
#include "scene.h"

// --- Limits (per call) ----------------------------------------------------------------------------------------------
#define MCP_RIG_MAX_BONES 2048        // bones given to one create_bones / set_pose (and an armature's total after it)
#define MCP_RIG_MIN_LENGTH 1.0e-4f    // m: a bone shorter than this is refused (head == tail has no direction)
#define MCP_RIG_CONNECT_EPS 1.0e-4f   // m: "connected" needs the head on the parent's tail within this
#define MCP_WEIGHTS_MAX 4000000u      // (vertex, weight) pairs written by one set_weights
#define MCP_WEIGHT_PAGE 5000u         // get_weights: pairs per page by default
#define MCP_WEIGHT_PAGE_MAX 50000u
#define MCP_BIND_TIME_DEFAULT 120.0   // s: bind_mesh "auto" gives up (nothing changed) after "time_limit"
#define MCP_BIND_TIME_MAX 900.0

_Static_assert(MCP_WEIGHT_PAGE <= MCP_WEIGHT_PAGE_MAX, "default page within the maximum");

// --- Bones sent by the AI ---------------------------------------------------------------------------------------------
// One entry of "bones": {name, head?, tail?, roll? (degrees), parent? ("" or null: root), connected?, deform?}. A name
// the armature has is an edit (only the fields given change); a new name is a new bone (head and tail required).
typedef struct McpBoneIn {
    char name[TL_BONE_NAME_LEN];
    char parent[TL_BONE_NAME_LEN];
    vec3 head, tail;         // armature space (converted from "space": "world" by the tool before validation)
    float roll;              // radians
    bool has_head, has_tail, has_roll, has_parent, has_connected, has_deform;
    bool connected, deform;
    int existing;            // index in the armature (an edit), -1 new; set by mcp_bones_validate
} McpBoneIn;

// The parser also lets roll_to and collection through: create_bones reads them from the arguments and applies them
// after mcp_bones_apply.
// Parses "bones" into a malloc'd array (the caller frees it on every path); to_arm: world -> armature space for "space":
// "world" (NULL: already armature space). False after mcp_fail with the position ("bones[3].tail has 2 numbers").
bool mcp_arg_bones(McpCall* c, const char* key, const mat4* to_arm, McpBoneIn** out, int* n);

// Every check before the armature changes (rule 1 of mcp_tool_util.h), on the armature as it would be after the call:
// names non-empty and shorter than TL_BONE_NAME_LEN, unique in the list; a new bone has head and tail; every bone at
// least MCP_RIG_MIN_LENGTH long; a parent is a bone of the armature or of the list and is not removed; no cycle;
// connected needs a parent and the head on its tail (MCP_RIG_CONNECT_EPS: "bones[2] \"forearm\" is connected but its
// head is 0.03 m from \"upper_arm\"'s tail: give the same point or connected:false"); remove names exist; the total stays
// within MCP_RIG_MAX_BONES. Fills each existing. False with msg (one sentence with the fix).
bool mcp_bones_validate(const Armature* a, McpBoneIn* in, int n, const char* const* remove, int nremove, char* msg,
                        size_t cap);
// Applies a validated list: removes `remove` (select bits set only on them for armature_delete_selected, the person's
// selection put back after), adds new bones (armature_add_bone with the exact name: it is free, validate checked),
// edits the others, then parents (armature_set_bone_parent, connected) in a second pass so the list's order does not
// matter, then armature_update once. Returns false only without memory: the tool keeps an armature_copy taken before and
// puts it back (armature_free + the copy moved in), changed = false. The objects bound to it deform with the new rest
// (Blender's): the answer lists them as "bound_meshes".
bool mcp_bones_apply(Armature* a, const McpBoneIn* in, int n, const char* const* remove, int nremove);

// --- Pose -------------------------------------------------------------------------------------------------------------
// One entry of set_pose "bones": {"name": {location?, rotation? [w,x,y,z] | rotation_euler? (degrees, XYZ), scale?}}
// in the bone's channel space (as Blender's pose bone: rest-relative), or "reset": [names] | "all" (armature_pose_reset).
// Transform locks (Bone.lock_*) are not applied (Blender's channels ignore them too); the answer lists the locked
// channels that were written as a warning. Quaternions normalized; zero refused.
typedef struct McpPoseIn {
    int bone;                // index (resolved by name)
    vec3 loc, scale;
    float quat[4];           // w x y z
    bool has_loc, has_rot, has_scale;
} McpPoseIn;
bool mcp_arg_pose(McpCall* c, const char* key, const Armature* a, McpPoseIn** out, int* n); // malloc'd, caller frees

// --- Weights ----------------------------------------------------------------------------------------------------------
enum { MCP_W_REPLACE = 0, MCP_W_ADD, MCP_W_SUBTRACT, MCP_W_REMOVE };
// set_weights on group g of m (made by the tool with mesh_vgroup_add when "create": true): verts (validated, unique) get
// w[i] (or `value` when w is NULL; NULL verts: every vertex), clamped to [0, 1]; REMOVE takes them out (weight 0).
// Runs inside skin_tool_begin / skin_tool_end (skin_layers.h: the active skin layer and the locked groups, as every
// weight tool of the program), then mesh_weights_changed once. normalize: mesh_weights_normalize of the touched
// vertices after (the locked groups kept). Returns the vertices whose weight changed. Never fails (validated before).
uint32_t mcp_weights_apply(Mesh* m, int g, const uint32_t* verts, uint32_t n, const float* w, float value, int mode,
                           bool normalize);

// --- bind_mesh (Ctrl+P "With Automatic Weights" without the menu) ----------------------------------------------------
// The mesh object becomes the armature object's child (scene_set_parent PARENT_OBJECT, PARENT_SET_OBJECT: it stays
// where it is, as op_scene's object.parent_set) with the Armature modifier (Object.deform_modifier, deform_armature), and its groups are filled: "auto" (bone
// heat, weight_job_*), "envelope", "empty" (groups only), "keep" (the weights it has). Everything is written in the last
// frame of the call, at once (one undo step); before that nothing in the scene changes.
//
// "auto" is a pending tool: the first frame validates and starts the job (weight_job_start copies the bones and the mesh;
// its threads never touch the scene); each frame polls weight_job_done; at the end the tool finds both objects again by
// name, checks the mesh still has `topo` and `verts` (else fails: "the mesh changed while the weights were computed:
// call bind_mesh again", nothing written) and applies parent + modifier + weight_job_apply inside skin_tool_begin /
// skin_tool_end. Cancelled (McpCall.frames < 0) or past time_limit: weight_job_free (it cancels) and nothing written.
typedef struct McpBindState {
    WeightJob* job;               // owned: weight_job_free on every path
    char mesh_obj[TL_NAME_LEN];   // object names: the objects are found again by name each frame (indices may move)
    char arm_obj[TL_NAME_LEN];
    uint32_t topo, verts;         // the mesh's topo_stamp and vertex count when the job started
    mat4 rel;                     // mesh object world^-1 * armature object world at the start (as op_scene's deform_child)
    double t0, time_limit;        // tl_time_seconds at the start; seconds
} McpBindState;                   // in McpCall.state: malloc'd by bind_mesh, freed by it when it answers or is cancelled

// The sculpt core of the MCP tools (MCP fase 2, F8; notas-dev/mcp-modelagem-auditoria.md "Fase 2: contratos"): brush
// strokes along 3D points (no view, no mouse), the mask, mesh filters, voxel remesh, multires levels and (last, optional)
// dyntopo. mcp_sculpt.c (pure part: tested directly) and mcp_tools_sculpt.c (sculpt_stroke, sculpt_mask, sculpt_filter,
// remesh, multires). Main thread; no GPU.
//
// Each call that sculpts builds a temporary SculptSession of its own (sculpt_session_create(m, obj, reorder = false):
// the vertex and face order never changes, so the AI's indices stay), runs the stroke, sculpt_session_sync_mesh, then
// sculpt_session_free. The renderer never sees that session (only App's Sculpt Mode session is drawn), so its GPU
// fields stay unused and freeing it touches no Vulkan object. The tools run in Object Mode only (edits_ok); a mesh the
// app is sculpting is never touched.
//
// The brush settings are the call's own: a SculptSettings on the stack from sculpt_settings_defaults, the brush from
// sculpt_brush_defaults(type) with the arguments over it (radius in scene units: size_scene = true, unprojected =
// radius), never Scene.sculpt (the person's brushes stay as they are). Symmetry is off unless "symmetry" ("x", "xy"...)
// is given. Everything sculpted lands in Mesh.co (sculpt layers fold it lazily, sculpt_layers.h; shape keys keep their
// offsets: in Object Mode the Basis is sculpted, the answer warns), the mask in Mesh.sd: the mesh undo snapshot keeps
// both (mesh_undo.h), one step per call.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "math3d.h"
#include "mcp.h"
#include "sculpt.h"

// --- Limits (per call) ----------------------------------------------------------------------------------------------
#define MCP_SCULPT_MAX_POINTS 20000u     // points of one sculpt_stroke
#define MCP_SCULPT_MAX_DABS 50000u       // dabs after spacing (more: refused, "fewer points or a larger spacing")
#define MCP_SCULPT_MAX_STRENGTH 10.0f    // as Blender's slider for the brushes that go past 1
#define MCP_SCULPT_SNAP_FACTOR 2.0f      // a point farther than this many radii from the surface is refused
#define MCP_SCULPT_MAX_ITER 100          // sculpt_filter iterations
#define MCP_REMESH_MIN_VOXEL 1.0e-4f     // m
#define MCP_REMESH_MAX_VOXELS 6.0e7      // sculpt_voxel_estimate above this: refused with the smallest voxel that fits
#define MCP_MULTIRES_MAX_FACES 4000000u  // a subdivide that would pass this many faces is refused
#define MCP_SCULPT_MOVED_EPS 1.0e-7f     // m: a vertex counts as moved past this

// --- Brushes the tool takes -------------------------------------------------------------------------------------------
// By sculpt_brush_id names: draw draw_sharp clay clay_strips clay_thumb layer inflate blob crease smooth flatten fill
// scrape pinch grab snake_hook thumb nudge elastic_deform mask paint. The others (pose, boundary, cloth, rotate,
// slide_relax, multiplane_scrape, topology, simplify, draw_face_sets, displacement_*) need a view or a drag of their own:
// refused with this list.
bool mcp_sculpt_brush_ok(int type);
// Grab-like brushes move what was under the first point along the path (SculptDab.delta between points; only the
// first point is snapped to the surface): grab, snake_hook, thumb, nudge, elastic_deform.
bool mcp_sculpt_grab_like(int type);

// --- Points to dabs ---------------------------------------------------------------------------------------------------
// The surface point nearest to p (mesh space) within max_dist: the closest point on the visible triangles of the
// leaves sculpt_nodes_in_sphere(p, max_dist) gives, and the normal interpolated there from SculptSession.vnor. False:
// no surface that close.
bool mcp_sculpt_snap(const SculptSession* ss, vec3 p, float max_dist, vec3* hit, vec3* normal, uint32_t* tri);

typedef struct McpSculptPlan {
    SculptDab* dabs;         // malloc'd by mcp_sculpt_plan, freed by mcp_sculpt_plan_free (the tool's, every path)
    uint32_t count;
    uint32_t far_point;      // the first point farther than MCP_SCULPT_SNAP_FACTOR * radius (UINT32_MAX: none)
    float far_dist;          // ...and its distance to the surface
} McpSculptPlan;
// The polyline pts (mesh space, n points; one point = one dab) walked at spacing (fraction of the diameter, 0.02..2;
// Blender's 10% = 0.1) into dabs: location snapped to the surface (grab-like: only the first; then location = the
// path, delta = the step), normal = the surface's, radius, pressure (per point, interpolated; NULL: 1), view_dir =
// -normal (frontface and projected falloff look straight at the surface), pixel_size = radius / 50, detail = the
// dyntopo edge length (0: off). False without memory, or with far_point set (nothing planned): the tool fails with
// "points[7] is 0.31 m from the surface (radius 0.05): put the points on the mesh (raycast or get_mesh)".
bool mcp_sculpt_plan(const SculptSession* ss, const vec3* pts, const float* pressure, uint32_t n, float radius,
                     float spacing, bool grab_like, float detail, McpSculptPlan* out);
void mcp_sculpt_plan_free(McpSculptPlan* p);

// --- What a call did (answers) ----------------------------------------------------------------------------------------
typedef struct McpSculptReport {
    uint32_t dabs;
    uint32_t moved;          // vertices displaced more than MCP_SCULPT_MOVED_EPS
    float max_move;          // m, mesh space
    vec3 max_at;             // where the largest move ended (mesh space)
    vec3 bmin, bmax;         // the mesh's bounds after
} McpSculptReport;
// Compares the positions before (the tool's malloc'd copy of Mesh.co, vert_count entries, freed by it) with the mesh.
void mcp_sculpt_report(const Mesh* m, const vec3* before, uint32_t vert_count, McpSculptReport* rep);

// --- Mask -------------------------------------------------------------------------------------------------------------
// sculpt_mask "op": clear fill invert smooth sharpen grow shrink contrast_up contrast_down cavity (sculpt_mask_op on a
// temporary session) or by geometry: "sphere" {center, radius, value=1, hardness=0.5} and "verts" {verts:[...],
// values:[...] | value} (validated indices, topo checked). mode: MCP_W_REPLACE-like set / add (max) / subtract (min).
enum { MCP_MASK_SET = 0, MCP_MASK_ADD, MCP_MASK_SUBTRACT };
// Mask of the vertices within radius of center (mesh space): value times the falloff (hardness 0..1: where it starts
// fading, sculpt_curve_strength's smooth curve), combined by mode. sculpt_mask_ensure; the mesh's MeshSculptData
// revision bumped once. Returns the vertices changed.
uint32_t mcp_mask_sphere(Mesh* m, vec3 center, float radius, float value, float hardness, int mode);
uint32_t mcp_mask_verts(Mesh* m, const uint32_t* verts, uint32_t n, const float* values, float value, int mode);

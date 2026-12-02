// Geometry Nodes (plan item M2): node groups of type GEOMETRY (Blender's GeometryNodeTree), kept by the scene as a
// named list (Blender's bpy.data.node_groups of that type), and the Geometry Nodes modifier (MOD_GEOMETRY_NODES,
// Blender's "NODES") that evaluates one of them on the object's mesh (geonodes_eval.c).
//
// The trees are the editor's plain NodeTree (nodes.h): the same node editor (node_editor.c) edits them as it edits the
// shader, compositor, simulation and crowd trees. The node types of a geometry tree are the GEO_NODE_* types (from
// GEO_NODE_FIRST) and some of the shader's own types that Blender's geometry trees also use with the same idname and
// sockets (Math, Vector Math, Noise Texture...: geonode_type_supported). The geometry sockets are SOCK_SHADER sockets of
// the flow kind GEOF_GEOMETRY (SocketDef.kind): a link joins a geometry socket only to another geometry socket.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "nodes.h"

struct Scene;
struct Modifier;
struct Mesh;

typedef enum GeoNodeType {
    GEO_NODE_GROUP_INPUT = GEO_NODE_FIRST, // NodeGroupInput: the modifier's input geometry
    GEO_NODE_GROUP_OUTPUT,                 // NodeGroupOutput: what the modifier gives back
    GEO_NODE_VIEWER,                       // GeometryNodeViewer (M2f): its geometry shown in the viewport and the Spreadsheet
    GEO_NODE_TRANSFORM,                    // GeometryNodeTransform: translation, rotation, scale of the whole geometry
    GEO_NODE_JOIN,                         // GeometryNodeJoinGeometry: the geometries linked into it, in link order
    // Fields (M2c): functions evaluated per element of the geometry that asks for them
    GEO_NODE_POSITION,                     // GeometryNodeInputPosition
    GEO_NODE_INDEX,                        // GeometryNodeInputIndex
    GEO_NODE_NORMAL,                       // GeometryNodeInputNormal
    GEO_NODE_NAMED_ATTRIBUTE,              // GeometryNodeInputNamedAttribute (the name in Node.image)
    GEO_NODE_SET_POSITION,                 // GeometryNodeSetPosition
    GEO_NODE_STORE_ATTRIBUTE,              // GeometryNodeStoreNamedAttribute (the name in Node.image)
    GEO_NODE_WRANGLE,                      // P2: an expression per element (geowrangle.h; the text in Node.image), Tlender's own
    // M2d: the initial set (geonodes_mesh.c builds the meshes and curves)
    GEO_NODE_INSTANCE_ON_POINTS,           // GeometryNodeInstanceOnPoints
    GEO_NODE_DISTRIBUTE_POINTS,            // GeometryNodeDistributePointsOnFaces (Random)
    GEO_NODE_MESH_GRID,                    // GeometryNodeMeshGrid
    GEO_NODE_MESH_CUBE,                    // GeometryNodeMeshCube
    GEO_NODE_MESH_UV_SPHERE,               // GeometryNodeMeshUVSphere
    GEO_NODE_MESH_ICO_SPHERE,              // GeometryNodeMeshIcoSphere
    GEO_NODE_MESH_CYLINDER,                // GeometryNodeMeshCylinder
    GEO_NODE_MESH_CONE,                    // GeometryNodeMeshCone
    GEO_NODE_MESH_LINE,                    // GeometryNodeMeshLine (Offset)
    GEO_NODE_MESH_CIRCLE,                  // GeometryNodeMeshCircle
    GEO_NODE_CURVE_LINE,                   // GeometryNodeCurvePrimitiveLine (Points)
    GEO_NODE_CURVE_CIRCLE,                 // GeometryNodeCurvePrimitiveCircle (Radius)
    GEO_NODE_CURVE_TO_MESH,                // GeometryNodeCurveToMesh
    GEO_NODE_EXTRUDE_MESH,                 // GeometryNodeExtrudeMesh
    GEO_NODE_SUBDIVIDE_MESH,               // GeometryNodeSubdivideMesh (simple subdivision)
    GEO_NODE_SUBDIVISION_SURFACE,          // GeometryNodeSubdivisionSurface (Catmull-Clark: the Subdivision Surface modifier's)
    GEO_NODE_MESH_BOOLEAN,                 // GeometryNodeMeshBoolean (the Boolean modifier's solver)
    GEO_NODE_SWITCH,                       // GeometryNodeSwitch (Float, Vector, Geometry)
    GEO_NODE_CAPTURE_ATTRIBUTE,            // GeometryNodeCaptureAttribute (one value, Float or Vector)
    GEO_NODE_REALIZE_INSTANCES,            // GeometryNodeRealizeInstances
    GEO_NODE_REPEAT_INPUT,                 // GeometryNodeRepeatInput: a zone with its Repeat Output (the same Node.prop[0] pair id)
    GEO_NODE_REPEAT_OUTPUT,                // GeometryNodeRepeatOutput
    GEO_NODE_SIM_INPUT,                    // GeometryNodeSimulationInput: a simulation zone (state kept from frame to frame)
    GEO_NODE_SIM_OUTPUT,                   // GeometryNodeSimulationOutput
    GEO_NODE_END
} GeoNodeType;
#define GEO_NODE_TYPE_COUNT (GEO_NODE_END - GEO_NODE_FIRST)

// The flow kind of the geometry sockets (SocketDef.kind), above the simulation's and the crowd's kinds.
enum { GEOF_GEOMETRY = 48 };
// The data types and domains of Named Attribute / Store Named Attribute (Node.prop[0] / prop[1]): Blender's order
// (Float, Integer, Boolean, Vector, Color; Point, Edge, Face, Face Corner, Spline, Instance), which is GeoAttrType's
// and GeoDomain's (geometry.h).
// Blender's color of the geometry sockets (IM_COL32 order: r | g << 8 | b << 16 | a << 24).
#define GEO_SOCKET_COLOR 0xFFA3D600u

const NodeDef* geonode_def(int type);            // NULL for an unknown type
const NodeDef* geonode_def_by_idname(const char* idname); // the GEO_NODE_* types only
int geonode_add_list(const NodeDef** out, int cap);       // the Add menu's types (geo and shared), in menu order
void geonode_init_defaults(Node* n);
bool geonode_input_available(const Node* n, int sock);
// A type a geometry tree can hold: a GEO_NODE_* type or one of the shared shader types the evaluator knows.
bool geonode_type_supported(int type);
const char* geonode_description(int type); // msgid: a short sentence (the node's tooltip, the manual), "" none
bool geonode_output_available(const Node* n, int sock); // Switch: the output of its type
// The zones (M2d): a Repeat / Simulation Input and its Output are a pair by Node.prop[0] (the same id). After a node is
// added from the editor's menu: an Input gets its Output (a new pair id, placed to its right, Geometry linked); returns
// the Output's index or -1 (nothing added).
int geonode_after_add(NodeTree* t, int node);
// The zone partner of an Input or Output node, -1.
int geonode_zone_partner(const NodeTree* t, int node);
uint32_t geonode_flow_color(int kind);     // the sockets' and links' color of a geometry flow kind

// --- The scene's node groups ---------------------------------------------------------------------------------------
#define GEO_GROUP_NAME_LEN 64
typedef struct GeoGroup {
    char name[GEO_GROUP_NAME_LEN];
    NodeTree* tree; // owned
} GeoGroup;
// A baked geometry (M2b, the modifier's Bake): the group's result kept as it was, shared (never changed in place).
struct Geometry;
typedef struct GeoBake {
    int id;
    struct Geometry* geo; // one reference
} GeoBake;
typedef struct GeoGroups {
    GeoGroup* items;
    int count, cap;
    GeoBake* bakes;
    int bake_count, bake_cap, bake_next; // bake_next: the next id (ids start at 1)
} GeoGroups;

int geogroup_count(const struct Scene* s);
GeoGroup* geogroup_at(struct Scene* s, int i); // NULL out of range
int geogroup_find(const struct Scene* s, const char* name); // -1
// A new group named after `name` (made unique: "Geometry Nodes.001"), its tree Group Input -> Group Output as
// Blender's "New" of the modifier; returns its index, -1 without memory.
int geogroup_new(struct Scene* s, const char* name);
// A copy of a group (Blender's duplicate of a node group: "Name.001"); its index or -1.
int geogroup_duplicate(struct Scene* s, int index);
// Renames a group (made unique) and the modifiers that use it follow.
void geogroup_rename(struct Scene* s, int index, const char* name);
// Removes a group; the modifiers that used it are left empty (as Blender's after deleting the data).
void geogroup_remove(struct Scene* s, int index);
int geogroup_users(const struct Scene* s, int index); // the Geometry Nodes modifiers that use it
void geogroups_free(struct Scene* s);
// Adds a group as loaded from a file (the name kept as it is, the tree taken over); false without memory.
bool geogroup_append_loaded(struct Scene* s, const char* name, NodeTree* tree);
// The tree of a modifier's group, NULL when it names none (or a missing one).
NodeTree* geonodes_modifier_tree(struct Scene* s, const struct Modifier* md);
// The group linked to the Group Input -> Group Output of a new tree (Blender's new geometry node tree).
void geotree_default(NodeTree* t);

// Ctrl+Shift+click on a node (Blender's Link to Viewer, M2f): its first geometry output into the Viewer (made when the
// tree has none) and the Viewer shown; on the Viewer itself, shown on / off. False when nothing changed.
bool geonodes_link_viewer(NodeTree* t, int node);
// A hash of what the evaluation reads from a tree (types, values, names, links; not the places nor the selection).
uint64_t geotree_hash(const NodeTree* t);

// --- Bakes (M2b) ----------------------------------------------------------------------------------------------------
struct Geometry* geobake_get(struct Scene* s, int id); // borrowed, NULL: none
// Keeps g (takes one reference) under a new id (or `id` when > 0: a file's); the id, 0 without memory.
int geobake_store(struct Scene* s, struct Geometry* g, int id);
void geobake_remove(struct Scene* s, int id);
// The modifier (an index into Scene.mods) baked: the stack up to it evaluated, its group evaluated on that, the result
// kept; from then on the modifier gives the baked geometry without evaluating. False with a reason in err.
bool geonodes_bake(struct Scene* s, int mod, char* err, int err_cap);
void geonodes_bake_clear(struct Scene* s, int mod); // back to evaluating the group

// --- The modifier (geonodes_eval.c) --------------------------------------------------------------------------------
// The stage key of the modifier (modifier_eval.c): the group's content.
uint64_t geonodes_stage_key(struct Scene* s, int object, const struct Modifier* md, uint64_t h);
// The modifier's stage: the group evaluated on `in` into `out` (an empty mesh). False when it changes nothing (no group,
// an empty tree, or the output is the input as it came): the input then passes through. Outside the render a Viewer
// node that is on shows its geometry instead (M2f). err (may be NULL) gets the first problem, translated.
bool geonodes_run(struct Scene* s, int object, const struct Modifier* md, const struct Mesh* in, struct Mesh* out, bool render, char* err,
                  int err_cap);
// M2f: the geometry the last viewport evaluation of a modifier showed (the Viewer's when *viewer), borrowed; NULL when
// none was kept (the input passed through as it came).
struct Geometry* geonodes_shown(const struct Scene* s, int object, const char* modifier_name, bool* viewer);
// The Viewer node that is on (shown in the viewport), -1.
int geonodes_active_viewer(const NodeTree* t);
// M2c: the last evaluation of a modifier: geometry nodes run and taken from the per-node cache, milliseconds, and how many
// evaluations there were. False when it never ran.
typedef struct GeoNodesStats {
    int ran, reused;
    double ms;
    int evaluations;
} GeoNodesStats;
bool geonodes_last_stats(const struct Scene* s, int object, const char* modifier_name, GeoNodesStats* out);
// The per-node cache on (the default) or off (benchmarks, tests).
void geonodes_set_cache(bool on);
// Forgets what the evaluations of a scene kept (the scene is cleared).
void geonodes_runtime_free(const struct Scene* s);
// M2d: the simulation zones' state (the frames computed from the start frame, per modifier and zone). Clear: every zone
// of the scene (NULL: of every scene) starts again from its start frame. Info: how many zones have frames, and how many
// frames in all.
void geonodes_sim_clear(const struct Scene* s);
int geonodes_sim_info(const struct Scene* s, int* frames);
void geonodes_sim_register(void); // the zones as a simulation type of the Simulation tab (sim_registry.c)
// The group evaluated on `in` (or the bake): a geometry (one reference for the caller), NULL when nothing can be
// evaluated (no group, a problem: err says which); *passthrough true when the result is `in` itself.
struct Geometry* geonodes_evaluate(struct Scene* s, int object, const struct Modifier* md, const struct Mesh* in, bool* passthrough,
                                   char* err, int err_cap);
// What the last evaluation of an object's modifier said ("" fine): the panel shows it.
const char* geonodes_last_error(const struct Scene* s, int object, const char* modifier_name);

// Undo snapshots (app.c): the groups as they are (each tree packed with nodetree_pack); NULL when the scene has none.
void* geogroups_pack(const struct Scene* s);
void geogroups_pack_free(void* packed);
// The scene's groups replaced by a snapshot's (NULL: none).
void geogroups_unpack(struct Scene* s, const void* packed);

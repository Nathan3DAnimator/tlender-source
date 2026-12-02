// Shader node trees (Blender's material nodes): node type definitions with Blender's sockets and
// defaults, and the tree of one material. A tree is a plain fixed-size struct (no pointers inside),
// so copying it is a memcpy (undo snapshots, duplication).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "image.h"
#include "kernel/kernel_svm_types.h"

#define NT_MAX_NODES 256 // imported trees with their groups expanded can be large
#define NT_MAX_LINKS 512
#define NODE_MAX_IN 32
#define NODE_LABEL_LEN 64
#define NODE_MAX_OUT 16
#define NODE_MAX_PANELS 8

typedef enum SocketType { SOCK_FLOAT, SOCK_VECTOR, SOCK_COLOR, SOCK_SHADER } SocketType;

typedef enum SocketFlags {
    SOCKF_HIDE_VALUE = 1,        // no editable value
    SOCKF_FACTOR = 2,            // slider between min and max
    SOCKF_IMPLICIT_NORMAL = 4,   // unconnected: the shading normal
    SOCKF_IMPLICIT_TANGENT = 8,  // unconnected: the surface tangent
    SOCKF_IMPLICIT_GENERATED = 16, // unconnected: generated texture coordinates
    SOCKF_ANGLE = 32,            // radians, shown in degrees
    SOCKF_IMPLICIT_UV = 64,      // unconnected: the UV map (Image Texture)
    // Compositor nodes (comp_nodes.c): Blender 5.x's socket kinds that Tlender keeps as values
    SOCKF_INT = 128,      // an integer (Int socket): the value is rounded
    SOCKF_VEC2 = 256,     // a 2D vector (Vector2D socket): X and Y only
    SOCKF_MENU = 512,     // a menu socket: in[i][0] is the item's value (SocketDef.items), never linked
    SOCKF_BOOL = 1024,    // a boolean socket: in[i][0] 0 / 1, never linked
    SOCKF_NO_LINK = 2048, // a setting shown as a field (no socket)
    SOCKF_IMPLICIT_POSITION = 4096, // unconnected: the position (Environment Texture: the direction in the world)
    SOCKF_MULTI = 8192, // takes many links (the simulation nodes' Emitters / Forces / Colliders: Blender's multi-input)
} SocketFlags;

typedef struct SocketDef {
    const char* name;  // Blender's name (file format)
    const char* label; // interface (Portuguese)
    uint8_t type;      // SocketType
    uint16_t flags;    // SocketFlags
    uint8_t panel;     // 0: always shown; i: inside panel i (NodeDef.panels[i - 1])
    float def[4];
    float min, max;
    const char* ident; // Blender's identifier when it differs from the name ("Base Lift"), NULL: the name
    // SOCKF_MENU: the items in menu order (labels), with their values (Blender's enum values; NULL: 0, 1, 2...)
    const char* const* items;
    const int* item_values;
    int nitems;
    // The simulation nodes' flow sockets (simnodes.h SimFlowKind, 0 elsewhere): links only join sockets of the same kind
    // (a Force output into a Forces input), each kind with its color.
    uint8_t kind;
} SocketDef;
// A socket that can't take a link (menus, booleans, settings).
static inline bool socket_linkable(const SocketDef* s) { return !(s->flags & (SOCKF_MENU | SOCKF_BOOL | SOCKF_NO_LINK)); }
static inline const char* socket_ident(const SocketDef* s) { return s->ident ? s->ident : s->name; }

typedef struct PropDef {
    const char* label;
    const char* const* items; // NULL: a checkbox
    int count;
    int def;
} PropDef;

typedef enum NodeCategory {
    NODECAT_INPUT,
    NODECAT_SHADER,
    NODECAT_TEXTURE,
    NODECAT_COLOR,
    NODECAT_VECTOR,
    NODECAT_CONVERTER,
    NODECAT_OUTPUT,
    NODECAT_COUNT,
    // The compositor's (comp_nodes.c): after NODECAT_COUNT, so the Shader Editor's menus don't list them
    NODECAT_CMP_FILTER = NODECAT_COUNT,
    NODECAT_CMP_KEYING,
    NODECAT_CMP_MASK,
    NODECAT_CMP_TRANSFORM,
    NODECAT_CMP_UTILITY,
    // The simulation nodes' (simnodes.c, the Simulation workspace)
    NODECAT_SIM_SHAPE,
    NODECAT_SIM_EMITTER,
    NODECAT_SIM_FORCE,
    NODECAT_SIM_COLLIDER,
    NODECAT_SIM_MODIFIER,
    NODECAT_SIM_SOLVER,
    NODECAT_SIM_OUTPUT,
    NODECAT_CMP_CLIP, // Tracking: the movie clips (movieclip.h)
    // The crowd nodes' (crowd_nodes.c, the Crowd workspace)
    NODECAT_CROWD_AGENT,
    NODECAT_CROWD_PLACE,
    NODECAT_CROWD_BEHAVIOR,
    NODECAT_CROWD_SOLVER,
    // The geometry nodes' (geonodes.c, plan item M2: Blender's Geometry Nodes)
    NODECAT_GEO_INPUT,
    NODECAT_GEO_OUTPUT,
    NODECAT_GEO_GEOMETRY,
    NODECAT_GEO_ATTRIBUTE,
    NODECAT_GEO_MESH,
    NODECAT_GEO_CURVE,
    NODECAT_GEO_POINT,
    NODECAT_GEO_INSTANCES,
    NODECAT_GEO_UTILITIES,
    // The texture graph's (texgraph.c, plan item I33)
    NODECAT_TEX_INPUT,
    NODECAT_TEX_PROCEDURAL,
    NODECAT_TEX_GENERATOR,
    NODECAT_TEX_FILTER,
    NODECAT_TEX_BLEND,
    NODECAT_TEX_OUTPUT,
    NODECAT_ALL_COUNT
} NodeCategory;

typedef struct NodeDef {
    int type;            // NODE_* (kernel/kernel_svm_types.h)
    const char* idname;  // Blender's ("ShaderNodeBsdfPrincipled")
    const char* label;   // interface
    int category;
    float width;
    int nin, nout, nprops, npanels;
    SocketDef in[NODE_MAX_IN];
    SocketDef out[NODE_MAX_OUT];
    PropDef props[SVM_PROPS];
    const char* panels[NODE_MAX_PANELS];
} NodeDef;

typedef struct Node {
    int type;
    float x, y;            // top-left corner in the editor (editor units, y grows downwards)
    bool selected;
    uint32_t panels_open;  // bit i: panel i + 1 shown
    int prop[SVM_PROPS];
    float in[NODE_MAX_IN][4];  // values of the unconnected inputs
    float value[4];            // RGB and Value nodes
    int ramp_count;            // Color Ramp: stops (position, r, g, b, alpha), sorted by position
    float ramp[RAMP_MAX_STOPS][5];
    char image[TL_IMAGE_PATH_LEN]; // Image Texture: the file (UTF-8), "" = none
    char label[NODE_LABEL_LEN];    // name shown in the header (F2 renames it), "" = the type's name
} Node;

typedef struct NodeLink {
    int16_t from, from_sock, to, to_sock;
} NodeLink;

typedef struct NodeTree {
    int node_count, link_count;
    Node nodes[NT_MAX_NODES];
    NodeLink links[NT_MAX_LINKS];
    int active;                   // active node, -1 = none
    float view_x, view_y, zoom;   // editor view: editor point at the region's top-left, pixels per unit
} NodeTree;

// --- Node types ---
// Compositor node types are CMP_NODE_FIRST and above (comp_nodes.h); node_def answers for both.
#define CMP_NODE_FIRST 1000
// Simulation node types (simnodes.h) are SIM_NODE_FIRST and above; crowd node types (crowd.h) CROWD_NODE_FIRST and above.
#define SIM_NODE_FIRST 2000
#define CROWD_NODE_FIRST 3000
// Geometry node types (geonodes.h, plan item M2) are GEO_NODE_FIRST and above.
#define GEO_NODE_FIRST 4000
// Texture graph node types (texgraph.h, plan item I33) are TEX_NODE_FIRST and above.
#define TEX_NODE_FIRST 5000
// Shader node groups (shgroup.h): the types of each group's three nodes, far above every other range. Those are the only
// types that may be anything at or above TEX_NODE_FIRST without being a texture graph's: test them first.
#define SHG_NODE_FIRST 0x100000
static inline bool node_type_is_shgroup(int type) { return type >= SHG_NODE_FIRST; }
const NodeDef* node_def(int type); // NULL for an unknown type (or a group that is gone)
const NodeDef* node_def_by_idname(const char* idname);
// Types in Add menu order; returns the count.
int node_def_list(const NodeDef** out, int cap);
const char* node_category_label(int category);
// Blender's theme colors of a category's header and of a socket type, packed as IM_COL32 (r | g << 8 | b << 16 | a << 24):
// the editors and the manual's node reference draw with them.
uint32_t node_category_color(int category);
uint32_t node_socket_type_color(int type);

// --- Trees ---
void nodetree_init(NodeTree* t);              // empty
void nodetree_default_material(NodeTree* t);  // Principled BSDF -> Material Output (Blender's new material)
int nodetree_add_node(NodeTree* t, int type, float x, float y); // index or -1 (full / unknown type)
void nodetree_remove_node(NodeTree* t, int index);
// Connects an output to an input, replacing the input's link. False for an invalid link
// (unknown sockets, shader output into a value input, or a cycle).
bool nodetree_link(NodeTree* t, int from, int from_sock, int to, int to_sock);
void nodetree_unlink_input(NodeTree* t, int to, int to_sock);
void nodetree_remove_link(NodeTree* t, int link); // one link (a SOCKF_MULTI input keeps its others)
int nodetree_input_link(const NodeTree* t, int to, int to_sock); // link index or -1
int nodetree_output_node(const NodeTree* t);                     // Material Output (World Output in a world), -1 if none
bool node_input_available(const Node* n, int sock);  // sockets hidden by a property (Mix data type)
bool node_output_available(const Node* n, int sock);
// The node feeding `to` (directly or not) is `from`: linking to -> from would make a cycle.
bool nodetree_depends_on(const NodeTree* t, int to, int from);
// Principled BSDF node of the tree feeding the Surface output directly, -1 if the surface is something else.
int nodetree_surface_principled(const NodeTree* t);
void node_ramp_sort(Node* n);
// Color Ramp stops (Blender's ColorBand). The active stop is prop[NODE_RAMP_ACTIVE] (not used by the kernel).
#define NODE_RAMP_ACTIVE 3
void node_ramp_eval(const Node* n, float f, float rgba[4]); // as the kernel evaluates it
int node_ramp_active(const Node* n);
// Adds a stop at pos with the ramp's color there (the ramp doesn't change) and makes it active; its index or -1 (full).
int node_ramp_add(Node* n, float pos);
int node_ramp_add_button(Node* n); // Blender's "+": between the active stop and its neighbor
bool node_ramp_remove(Node* n, int index); // keeps at least one stop
int node_ramp_move(Node* n, int index, float pos); // clamped to [0, 1], kept sorted; its new index (made active)
void node_ramp_flip(Node* n);
void node_ramp_distribute(Node* n, bool evenly); // from the left: i / count; evenly: i / (count - 1)
void node_ramp_reset(Node* n);
// RGB / Vector / Float Curves: their control points are Node.ramp rows (x, y, curve, handle CURVE_HANDLE_*, 0),
// sorted by curve then x.
bool node_is_curves(int type);
bool node_is_rgb_curves(int type); // the shader's and the compositor's RGB Curves (C, R, G, B)
enum { CURVE_HANDLE_AUTO = 0, CURVE_HANDLE_VECTOR = 1, CURVE_HANDLE_AUTO_ANIM = 2 };
// The value of curve c of a curves node at x, as Blender's CurveMapping evaluates it (table of the Bezier curve
// through the points, extended horizontally or extrapolated); RGB curves: c 0..2 go through the combined curve 3.
float node_curve_eval(const Node* n, int c, float x);
// Material Output's Emission property (Tlender's, Node.prop[NODE_OUTPUT_EMIT_PROP]): what the material's emission does.
// Lights: as Blender (an emissive surface is a light). Seen: it shows (camera, reflections) but lights nothing (no light
// triangles). Seen, shadowed: also darkened where the scene's lights are blocked (KMAT_FLAG_EMIT_SHADOWED): the footage on
// a key plane (keyplane.h) keeps its own colors and still takes the 3D objects' shadows.
#define NODE_OUTPUT_EMIT_PROP 0
enum { OUTPUT_EMIT_LIGHTS = 0, OUTPUT_EMIT_SEEN = 1, OUTPUT_EMIT_SEEN_SHADOWED = 2 };

// The node reads an image file (Node.image): Image Texture, Environment Texture.
static inline bool node_type_uses_image(int type) { return type == NODE_TEX_IMAGE || type == NODE_TEX_ENVIRONMENT; }
// One curve alone (an RGB curves node's channel without the combined curve).
float node_curve_eval_channel(const Node* n, int c, float x);
// A node of the type with its default values (not in a tree).
void node_init(Node* n, int type);
// The used part of a tree (header, node_count nodes, link_count links) in one malloc'd block, for undo snapshots
// (a full NodeTree is large); NULL without memory. unpack restores it into a whole tree.
void* nodetree_pack(const NodeTree* t);
void nodetree_unpack(const void* packed, NodeTree* t);

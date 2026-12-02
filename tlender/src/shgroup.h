// Shader node groups (Blender's NG_*: notas-dev/nos-grupos-pointiness-arquitetura.md). A group is first-class data of the
// scene: a name, a node tree and an interface (its input and output sockets). In a tree it shows as three node types made
// per group, whose NodeDefs are built from the interface, so drawing, nodetree_link and the other code that reads
// node_def() see the group's sockets: the instance ("ShaderNodeGroup": the interface's inputs and outputs), the Group
// Input ("NodeGroupInput": the interface's inputs as outputs) and the Group Output ("NodeGroupOutput": the interface's
// outputs as inputs). The compiler (svm_compile.h) flattens the groups into a temporary copy of the tree: the kernel
// never sees a group.
//
// The types: SHG_NODE_FIRST + uid * 4 + role (nodes.h node_type_is_shgroup). The uid is the process's, never reused by
// another group (an undo snapshot brings a group back under its own), so it must not go into files nor into hashes that
// are saved (shgroup_tree_key does not depend on it).
//
// Owners: Scene.sh_groups (NULL: none) owns the ShGroups; it owns each ShGroup (one malloc each, so the pointer node_def
// answers with never moves while the group lives); the ShGroup owns its tree. scene_clear frees them.
// Threads: every function that changes a group, and the compilation that reads them, runs on the main thread, never while
// a compilation is in progress.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "nodes.h"

struct Scene;

#define SHG_NAME_LEN 64
#define SHG_IDENT_LEN 16
// The interface's limits. The inputs are the Group Input node's outputs, so both are NodeDef's output limit
// (the importer flattens bigger groups).
#define SHG_MAX_IN NODE_MAX_OUT
#define SHG_MAX_OUT NODE_MAX_OUT
#define SHG_MAX_DEPTH 16    // groups inside groups
#define SHG_MAX_FRAMES 1024 // group instances one flattened tree may expand into

enum { SHG_ROLE_INSTANCE = 0, SHG_ROLE_INPUT = 1, SHG_ROLE_OUTPUT = 2, SHG_ROLE_STRIDE = 4 };

// One socket of the interface: a plain value.
typedef struct ShGroupSocket {
    char name[SHG_NAME_LEN];
    char ident[SHG_IDENT_LEN]; // Blender's identifier ("Socket_3"); "": given when added
    uint8_t type;              // SocketType
    uint16_t flags;            // SocketFlags: HIDE_VALUE, FACTOR, ANGLE, IMPLICIT_*
    float def[4], min, max;
} ShGroupSocket;

typedef struct ShGroup {
    char name[SHG_NAME_LEN];
    uint32_t uid;
    NodeTree* tree; // owned
    int nin, nout;
    ShGroupSocket in[SHG_MAX_IN], out[SHG_MAX_OUT];
    int next_ident;
    NodeDef def[3]; // by role; their names point into name / in / out: made again at every interface edit
} ShGroup;

typedef struct ShGroups {
    ShGroup** items;
    int count, cap;
} ShGroups;

// --- Types and the registry ----------------------------------------------------------------------------------------
int shgroup_node_type(const ShGroup* g, int role);
int shgroup_type_role(int type);        // SHG_ROLE_*, -1: not a group's type
ShGroup* shgroup_of_type(int type);     // NULL: not a group's type, or the group is gone
const NodeDef* shgroup_node_def(int type); // what node_def() answers for the group types

// --- The scene's groups --------------------------------------------------------------------------------------------
int shgroup_count(const struct Scene* s);
ShGroup* shgroup_at(const struct Scene* s, int i); // NULL out of range
int shgroup_find(const struct Scene* s, const char* name); // -1
int shgroup_index(const struct Scene* s, const ShGroup* g); // -1: not this scene's
int shgroup_of_tree(const struct Scene* s, const NodeTree* t); // the group whose tree t is, -1
// A new group (a Group Input and a Group Output, no sockets yet) named after `name` (made unique: "NodeGroup.001"); its
// index, -1 without memory.
int shgroup_new(struct Scene* s, const char* name);
// A copy ("Name.001"): its own tree and interface; the groups inside it are shared, as Blender's. Its index or -1.
int shgroup_duplicate(struct Scene* s, int index);
void shgroup_rename(struct Scene* s, int index, const char* name); // made unique
int shgroup_users(const struct Scene* s, int index); // the trees (materials, the World, other groups) with an instance
// Refused (false) while used, unless force, which removes the instance nodes first. The indices after it move down.
bool shgroup_remove(struct Scene* s, int index, bool force);
void shgroups_free(struct Scene* s);

// --- The interface -------------------------------------------------------------------------------------------------
// Every edit makes the NodeDefs again and remaps the nodes' values (Node.in) and links of every tree of the scene that
// uses the group (materials, the World, the groups' own).
void shgroup_socket_init(ShGroupSocket* k, const char* name, int type); // Blender's default values for the type
int shgroup_iface_add(struct Scene* s, ShGroup* g, bool output, const ShGroupSocket* sock); // its index; -1: full / bad
bool shgroup_iface_remove(struct Scene* s, ShGroup* g, bool output, int index);
bool shgroup_iface_move(struct Scene* s, ShGroup* g, bool output, int from, int to);
// Replaces a socket's name, type, flags, default and range (the identifier stays). A new type resets the nodes' values to
// the default; to or from SOCK_SHADER it also drops the socket's links.
bool shgroup_iface_set(struct Scene* s, ShGroup* g, bool output, int index, const ShGroupSocket* sock);

// --- Cycles --------------------------------------------------------------------------------------------------------
// An instance of g inside host's tree would make a group contain itself (host NULL: a material's or the World's tree,
// never).
bool shgroup_would_cycle(const ShGroup* host, const ShGroup* g);
// An instance of g added to t; -1 when it would make a cycle, or as nodetree_add_node.
int shgroup_add_instance(struct Scene* s, NodeTree* t, const ShGroup* g, float x, float y);

// --- Reading a tree with groups ------------------------------------------------------------------------------------
bool shgroup_tree_has_group(const NodeTree* t); // any node of a group type
// The groups t uses, directly or not, each once (first met first); the count (at most cap).
int shgroup_used(const NodeTree* t, const ShGroup** out, int cap);
// A hash of the content of the groups t uses (interfaces, trees, the images' revisions; not places nor selection, and
// not the uids). 0 when t has no group node, so a tree without groups hashes as before.
uint64_t shgroup_tree_key(const NodeTree* t);
uint64_t shgroup_node_key(int type); // the same for one node's group (0: not a group's type)
// The tree with its groups expanded. *flat: NULL when t has no group node (use t), else malloc'd, the caller frees it.
// The nodes of t that are not group nodes come first, in their order. False (with the reason in err, *flat NULL): over
// NT_MAX_NODES / NT_MAX_LINKS / SHG_MAX_DEPTH / SHG_MAX_FRAMES, a group inside itself, a missing group or no memory.
bool shgroup_flatten(const NodeTree* t, NodeTree** flat, char* err, int err_cap);
// The same, also saying where output `sock` of t's node `node` ended up (a node preview): *view_node / *view_sock in
// the tree to use (*flat, or t when *flat is NULL); *view_node -1 when nothing feeds it.
bool shgroup_flatten_view(const NodeTree* t, int node, int sock, NodeTree** flat, int* view_node, int* view_sock, char* err,
                          int err_cap);
// A real node (not a group's) feeds input `sock` of t's node `node`, through the groups: without making a copy.
bool shgroup_input_source_linked(const NodeTree* t, int node, int sock);

// The nodes of group `from` (instances, Group Input / Output) become group `to`'s (copies, merging files).
void shgroup_remap_uid(NodeTree* t, uint32_t from, uint32_t to);

// t as the code that reads node by node wants it (exporters, the sky): t itself when it has no group node (*owned NULL),
// else its flattened copy (*owned, the caller frees it). When it can't be flattened, t itself.
const NodeTree* shgroup_view(const NodeTree* t, NodeTree** owned);

// --- Files and other scenes ----------------------------------------------------------------------------------------
// A group read from a file: its name (made unique) and interface (the sockets keep their identifiers; invalid ones and
// the ones over the limits are left out), with an empty tree the caller fills. Its index, -1 without memory.
int shgroup_append_loaded(struct Scene* s, const char* name, const ShGroupSocket* in, int nin, const ShGroupSocket* out,
                          int nout);
// The groups sorted so that each comes after the groups inside it (the file's order). `order` has shgroup_count room.
void shgroups_sorted(const struct Scene* s, int* order);
// trees will belong to s but use groups of another scene (alive): those groups, and the ones inside them, are copied
// into s and the trees remapped. A group of s with the same name and content is used instead of a copy; a different one
// with the same name makes the copy "Name.001". Groups already of s stay. False without memory (the trees untouched).
bool shgroups_bring(struct Scene* s, NodeTree* const* trees, int count);
// Appending a whole scene (io_scene_merge): reserve first (false without memory), then the move can't fail: tmp's groups
// become dst's, the same ShGroups (the trees that use them need no change), renamed when the name is taken.
bool shgroups_reserve(struct Scene* s, int extra);
void shgroups_move(struct Scene* dst, struct Scene* tmp);

// --- Undo snapshots (app.c) ----------------------------------------------------------------------------------------
// The groups as they are (trees packed with nodetree_pack, the uids kept); NULL when the scene has none, or without
// memory (*ok false).
void* shgroups_pack(const struct Scene* s, bool* ok);
void shgroups_pack_free(void* packed);
size_t shgroups_pack_bytes(const void* packed);
// The scene's groups replaced by a snapshot's (NULL: none), before the materials' trees are restored. The ShGroup
// pointers change. False without memory (nothing changed).
bool shgroups_unpack(struct Scene* s, const void* packed);

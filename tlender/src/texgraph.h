// Texture graphs (plan item I33): procedural textures made by a graph of nodes, in the manner of a material authoring
// tool's graph, whose nodes are the texturing's own kernels (texgen.h: the generators, the procedurals and the filters
// of the texture layers) plus a few of the graph's own (a uniform color, a blend with a mask, the outputs). Each node
// gives a whole image; the outputs are exported as PNG or OpenEXR files.
//
// The graphs are plain NodeTrees (nodes.h) kept by the scene as a named list, edited by the node editor (node_editor.c,
// the "Grafo de texturas" editor). The image sockets are SOCK_SHADER sockets of the flow kind TEXF_IMAGE: they join only
// each other. Every parameter of a kernel is an input socket holding its value (a menu for the choices); the kernel
// types are TEXG_NODE_KERNEL + the kernel's index in texgen's table, their idnames "TlenderTex_<kernel id>".
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "meshmaps.h"
#include "nodes.h"

struct Scene;

typedef enum TexGraphNodeType {
    TEXG_NODE_OUTPUT = TEX_NODE_FIRST, // an output map: its image, its use (the file's name), exported
    TEXG_NODE_UNIFORM,                 // a uniform color (gray or RGBA)
    TEXG_NODE_BLEND,                   // foreground over background by a mode, an opacity and a mask
    TEXG_NODE_END,
    TEXG_NODE_KERNEL = TEX_NODE_FIRST + 100, // + texgen index
} TexGraphNodeType;

// The flow kind of the image sockets (SocketDef.kind), apart from the simulation's, the crowd's and the geometry's.
enum { TEXF_IMAGE = 56 };
#define TEXG_SOCKET_COLOR 0xFF63C7C7u // IM_COL32 order (Blender's color of image sockets)

typedef enum TexGraphUsage {
    TEXG_USE_BASECOLOR = 0, TEXG_USE_NORMAL, TEXG_USE_ROUGHNESS, TEXG_USE_METALLIC, TEXG_USE_HEIGHT, TEXG_USE_AO,
    TEXG_USE_EMISSIVE, TEXG_USE_OPACITY, TEXG_USE_OTHER, TEXG_USE_COUNT
} TexGraphUsage;
const char* texgraph_usage_id(int usage); // "basecolor", "normal"... (the file name's end)
bool texgraph_usage_is_color(int usage);  // display values (EXR gets them linearized): base color, emission

typedef enum TexGraphBlendMode {
    TGBL_COPY = 0, TGBL_ADD, TGBL_SUBTRACT, TGBL_MULTIPLY, TGBL_MAX, TGBL_MIN, TGBL_SCREEN, TGBL_OVERLAY, TGBL_COUNT
} TexGraphBlendMode;
float texgraph_blend(int mode, float fg, float bg); // one channel, before the opacity

const NodeDef* texnode_def(int type);                       // NULL for an unknown type
const NodeDef* texnode_def_by_idname(const char* idname);
int texnode_add_list(const NodeDef** out, int cap);        // the Add menu's types in menu order
bool texnode_type_supported(int type);
void texnode_init_defaults(Node* n);
const char* texnode_description(int type);                 // msgid, "" none
// The texgen kernel of a kernel node (NULL for the graph's own nodes)
const struct TexGenDef* texnode_kernel(int type);
int texnode_kernel_type(const char* kernel_id);            // the node type of a kernel by its id, -1
// A kernel node's parameters as texgen takes them (4 floats per parameter), and its seed socket's value.
void texnode_params(const Node* n, float* params, unsigned* seed);
// The input socket of a parameter (by its id) of a kernel node, -1.
int texnode_param_socket(int type, const char* param_id);

// --- Evaluation -----------------------------------------------------------------------------------------------------
typedef struct TexGraphCtx {
    int width, height;
    const MeshMapSet* maps; // the generators' mesh maps (NULL: neutral ones)
    unsigned seed;          // added to every node's seed
} TexGraphCtx;
// The image of a node (any node: the outputs give their input's), malloc'd into out. False with the reason.
bool texgraph_eval_node(const NodeTree* t, int node, const TexGraphCtx* ctx, TexImage* out, char* err, size_t cap);

// Every node evaluated once (the editor's thumbnails): imgs gets node_count images (empty where a node failed; err the
// first problem). Returns how many were made.
int texgraph_eval_all(const NodeTree* t, const TexGraphCtx* ctx, TexImage* imgs, char* err, size_t cap);
// A hash of what the evaluation reads (types, values, labels, links; not the places nor the selection).
uint64_t texgraph_hash(const NodeTree* t);

#define TEXG_FORMAT_PNG8 0
#define TEXG_FORMAT_PNG16 1
#define TEXG_FORMAT_EXR16 2
#define TEXG_FORMAT_EXR32 3
// The file name of an output node (no folder, no extension): "<graph>_<label or use>".
void texgraph_output_name(const NodeTree* t, int node, const char* graph, char* out, size_t cap);
// Every output node written into `folder` (made). files: how many. False at the first error.
bool texgraph_export(const NodeTree* t, const char* graph, const TexGraphCtx* ctx, const char* folder, int format, int* files,
                     char* err, size_t cap);
int texgraph_output_count(const NodeTree* t);

// --- The scene's graphs ---------------------------------------------------------------------------------------------
#define TEXG_NAME_LEN 64
typedef struct TexGraph {
    char name[TEXG_NAME_LEN];
    NodeTree* tree; // owned
    int size;       // pixels of the images' side (256..4096)
    int seed;
    int format;     // TEXG_FORMAT_* of the export
    char folder[1024]; // the last export's folder
    int view_size;  // the live images' size while editing and playing (0: automatic, at most TEXG_VIEW_AUTO; -1: the
                    // graph's size); renders and the bake use the size
} TexGraph;
typedef struct TexGraphs {
    TexGraph* items;
    int count, cap, active;
} TexGraphs;
int texgraph_count(const struct Scene* s);
TexGraph* texgraph_at(struct Scene* s, int i);
TexGraph* texgraph_active(struct Scene* s); // NULL when none
int texgraph_find(const struct Scene* s, const char* name);
// A new graph (a uniform gray into a Base Color output), made active; its index, -1 without memory.
int texgraph_new(struct Scene* s, const char* name);
int texgraph_duplicate(struct Scene* s, int index);
void texgraph_remove(struct Scene* s, int index);
void texgraph_rename(struct Scene* s, int index, const char* name); // made unique
void texgraphs_free(struct Scene* s);
// A graph as read from a file (tree taken over); false without memory.
bool texgraph_append_loaded(struct Scene* s, const char* name, int size, int seed, int format, NodeTree* tree);
// Undo snapshots: the graphs packed (NULL: none), freed, put back.
void* texgraphs_pack(const struct Scene* s);
void texgraphs_pack_free(void* packed);
void texgraphs_unpack(struct Scene* s, const void* packed);

// --- Live images: outputs used straight by Image Texture nodes, without exporting -------------------------------------
// An output's image key is "texgraph:<graph>/<output id>" (the id: the Output node's label, else its use: "basecolor").
// Put in a node's image like a file path, the image cache makes its pixels by evaluating that output at the graph's
// size and seed (RGBA16). Every renderer and the viewport follow the cache's revisions, so when the graph changes (an
// edit, or its values animated by keys and drivers: animprop's "tex_graphs[\"<graph>\"].node_tree.nodes[...]"
// paths, owner the scene) texgraph_live_refresh makes the images again and the materials show it on that frame.
#define TEXG_KEY_PREFIX "texgraph:"
#define TEXG_VIEW_AUTO 2048 // the automatic viewport size: an 8k graph shows at 2048 while editing (uploads stay small)
bool texgraph_is_key(const char* key);
void texgraph_output_id(const NodeTree* t, int node, char* out, size_t cap);
void texgraph_image_key(const char* graph, const char* output, char* out, size_t cap);
bool texgraph_parse_key(const char* key, char* graph, size_t gcap, char* output, size_t ocap);
int texgraph_output_find(const NodeTree* t, const char* output); // the Output node with that id, -1
int texgraph_key_usage(const struct Scene* s, const char* key);  // TexGraphUsage of a key's output, -1
// The cache's provider for the "texgraph:" keys, reading the scene's graphs (once at start; again to point elsewhere).
void texgraph_live_install(struct Scene* s);
// Outputs whose graph changed since they were made: made again. Cheap when nothing changed (a hash per graph); call
// every frame after the animation is evaluated. Inline by default (tests, renders); with texgraph_live_set_async (the
// program) one output at a time is evaluated on a thread of its own (texgen_private_threads: the main thread keeps the
// pool), at the graph's viewport size, and the image changes when it is done: the viewport never waits for the graph.
// A first request gets a small stand-in at once. Returns how many images were made, started or put.
int texgraph_live_refresh(struct Scene* s);
void texgraph_live_set_async(bool on);
// Before a render (F12, animation, playblast): the running job finished and every stale output made inline at the
// graph's full size, so the frame renders with its own texture.
int texgraph_live_sync(struct Scene* s);
bool texgraph_live_busy(void);     // a background evaluation is running

// --- Bake: the outputs into files -------------------------------------------------------------------------------------
// Static: one file per output ("<graph>_<use>.png") at the current frame. Animated: every frame of frame_start..end
// evaluated (keys and drivers of the graph's nodes) and written as "<graph>_<use>.0001.png"..., an image sequence that
// loops (Cyclic, frame 1 on frame_start). relink: the Image Texture nodes showing the live outputs show the files then.
// Reports with task_step and stops on task_cancelled (app_busy_run). The scene goes back to its frame.
typedef struct TexGraphBake {
    const char* folder;
    bool animated;
    int frame_start, frame_end;
    int format;   // TEXG_FORMAT_* (16 bits by default)
    bool relink;
} TexGraphBake;
typedef struct TexGraphBakeResult { int files, frames, relinked; } TexGraphBakeResult;
void texgraph_bake_default(const struct Scene* s, TexGraphBake* b); // the scene's frame range, PNG 16 bits, relink
bool texgraph_bake(struct Scene* s, int index, const TexGraphBake* b, TexGraphBakeResult* r, char* err, size_t cap);
void texgraph_live_shutdown(void); // waits for it (closing the program)
// The GPU's way (texgraph_live_gpu.h, installed by the app when the device is ok): refresh makes a graph's stale cached
// outputs (their Output nodes) at `size` on the GPU (true: done, no CPU job; false: the CPU's way); eval gives an
// output's image at `size` for the cache's provider (first loads, texgraph_live_sync). NULL, NULL: the CPU only.
typedef bool (*TexGraphGpuRefreshFn)(struct Scene* s, int graph, const int* outputs, int n, int size);
typedef bool (*TexGraphGpuEvalFn)(struct Scene* s, int graph, int node, int size, TexImage* out, char* err, size_t cap);
void texgraph_live_set_gpu(TexGraphGpuRefreshFn refresh, TexGraphGpuEvalFn eval);
struct Scene* texgraph_live_scene(void); // the scene texgraph_live_install points at

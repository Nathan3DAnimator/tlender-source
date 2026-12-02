// Node previews (Blender 4.x's node previews in the Shader Editor): a small image of what a node outputs, above it,
// made in the background on the CPU (render.h's RenderShaderEval on a sphere or a plane under a key and a fill light)
// and kept by the hash of the node's upstream subtree, so a change redraws only the previews it reaches. No GPU and no
// ImGui: the editor shows the images through the viewport's texture cache (viewtex_imgui_tlimage).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "image.h"
#include "nodes.h"

// The shape of the surface shaders' previews (the Options tab). Textures, colors, values and vectors are always a flat image
// (the plane's coordinates), volume shaders a box with the volume in it, and a World tree's nodes a panorama.
typedef enum NodePreviewShape { NODE_PREVIEW_SPHERE = 0, NODE_PREVIEW_PLANE = 1 } NodePreviewShape;

// What a node's preview shows (node_preview_kind).
typedef enum NodePreviewKind {
    NODE_PREVIEW_KIND_NONE = -1,
    NODE_PREVIEW_KIND_IMAGE = 0, // a flat 2D image of the output (textures, colors, values, vectors, converters)
    NODE_PREVIEW_KIND_SPHERE,    // a surface shader on a lit sphere
    NODE_PREVIEW_KIND_PLANE,     // a surface shader on a lit plane (the Plane shape)
    NODE_PREVIEW_KIND_BOX,       // a volume shader filling a box
    NODE_PREVIEW_KIND_WORLD,     // a World tree's node: the output seen in every direction (a latitude-longitude panorama)
} NodePreviewKind;
#define NODE_PREVIEW_MIN 48
#define NODE_PREVIEW_MAX 256

// The settings of the Shader Editor's side panel (per editor area).
typedef struct NodePreviewSettings {
    bool on;
    int shape; // NodePreviewShape
    int size;  // pixels (NODE_PREVIEW_MIN..MAX)
} NodePreviewSettings;
void node_preview_settings_default(NodePreviewSettings* s);

// The node shows a preview (it has an output and is not an output node) and which output: its first shader output, else
// its first available one; -1 for none.
int node_preview_socket(const Node* n);
// The kind of preview the node gets in this tree (shape: the surface shaders' NodePreviewShape).
int node_preview_kind(const NodeTree* t, int node, int shape);
// Hash of what the node's output depends on: its own and its upstream nodes' types, properties, values, images (and
// their revisions) and links; positions, selection and labels don't count.
uint64_t node_preview_hash(const NodeTree* t, int node, int shape, int size);

// The node's preview: the image made for its hash, or the last one while a new one is being made (NULL at first).
// tree_id tells trees apart (a material's index, or -1 for the World). Starts a job when the hash changed (main thread:
// the tree is compiled here). done reports that the image is up to date.
const TlImage* node_preview_get(const NodeTree* t, int tree_id, int node, int shape, int size, bool* done);
// Collects finished jobs and forgets previews unused for a while (call once a frame).
void node_preview_tick(void);
// Renders a preview synchronously into rgba (size x size, RGBA8 top row first): what the jobs do (tests).
bool node_preview_render(const NodeTree* t, int node, int shape, int size, uint8_t* rgba);
// Waits for every job (tests, exit) and frees the cache.
void node_preview_clear(void);
int node_preview_jobs_running(void);

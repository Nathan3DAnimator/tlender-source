// Material layers (the materials wave of 2026-11-14; Substance Painter's layer stack over Blender's nodes): a material's
// Surface seen as a stack of layers, bottom to top. The stack IS the node tree, nothing is stored apart: the base is the
// shader at the bottom of a chain of Mix Shader nodes ending at the Material Output's Surface, and each Mix Shader puts
// one layer (its second shader) over everything below (its first shader), its Fac being the layer's mask times its
// opacity. So a layered material is an ordinary node tree (renders, .tlend, .blend, the Shader Editor), the layers can be
// edited as nodes, and any tree made of Mix Shaders reads as layers.
//
// A mask the panel makes is a source (Noise, Voronoi spots, an image, the normal facing up, the height in the object,
// the view angle, a color attribute) shaped by a Color Ramp (threshold, softness, invert) and multiplied by the opacity
// (Math > Multiply into the Fac). A Fac with no link is the opacity alone (no mask). Anything else linked to the Fac
// reads as a custom mask, kept as it is. No ImGui here (ui_matlayers.c draws the panel).
#pragma once
#include <stdbool.h>

#include "nodes.h"

#define MATLAYER_MAX 16

typedef enum MatMaskKind {
    MATMASK_NONE = 0, // the opacity alone
    MATMASK_NOISE,    // Noise Texture: clouds, stains, wear
    MATMASK_SPOTS,    // Voronoi: round spots (rust, dirt, moss patches)
    MATMASK_IMAGE,    // an image (painted mask, Non-Color)
    MATMASK_TOP,      // where the surface faces up (snow, dust, moss on top)
    MATMASK_HEIGHT,   // low to high in the object's bounds (dirt at the bottom, water lines)
    MATMASK_FACING,   // by the view angle (edges seen sideways: a sheen, a coat, a rim)
    MATMASK_VERTEX,   // a color attribute painted in Vertex Paint
    MATMASK_CUSTOM,   // other nodes linked to the Fac (kept)
    MATMASK_COUNT
} MatMaskKind;

typedef struct MatLayer {
    int mix;       // the Mix Shader putting this layer over the ones below; -1 for the base
    int shader;    // the node on the layer's shader input, -1: none
    int mask;      // MatMaskKind (MATMASK_NONE for the base)
    int mask_src;  // the mask's source node, -1
    int mask_ramp; // the Color Ramp shaping it, -1
    int mask_mul;  // the Math (Multiply) taking the opacity, -1
    float opacity; // 0..1 (1 for the base)
} MatLayer;

// The layers of the tree's Surface, base first; their count (0: nothing on the Surface or no Material Output).
int matlayer_list(const NodeTree* t, MatLayer* out, int cap);
const char* matlayer_mask_name(int kind); // msgid
const char* matlayer_mask_tip(int kind);  // msgid
// The name a layer shows: the Mix Shader's label (the base: its shader's label), else the shader's type name (msgid
// when no label: translate it). NULL for a layer without a shader.
const char* matlayer_name(const NodeTree* t, const MatLayer* l, bool* is_msgid);

// A new layer on top: a new node of shader_type (a BSDF, Emission...) over the stack through a new Mix Shader (opacity
// 1, no mask). With no Surface yet it becomes the base. Its layer index or -1 (tree full, no Material Output).
int matlayer_add(NodeTree* t, int shader_type);
// The same with src's Surface (a preset's tree: the shader and every node feeding it) copied in as the layer's shader.
int matlayer_add_tree(NodeTree* t, const NodeTree* src);
// Removes a layer: its Mix Shader, and its shader, mask and their inputs when nothing else uses them. Removing the base
// makes the first layer the base (its mask goes). False when there's one layer only or the index is bad.
bool matlayer_remove(NodeTree* t, int layer);
// Moves a layer one step up (dir 1) or down (-1) in the stack, its mask and opacity with it (the base trades its shader
// with the layer above: masks stay on their Mix Shaders). False at the ends.
bool matlayer_move(NodeTree* t, int layer, int dir);
// The layer's mask becomes kind (the old mask's nodes go when nothing else uses them; MATMASK_CUSTOM is not made).
bool matlayer_set_mask(NodeTree* t, int layer, int kind);
void matlayer_set_opacity(NodeTree* t, int layer, float opacity);
// The mask's shape: the ramp's middle (threshold), its width (softness) and whether it goes white to black (invert).
// False when the layer has no ramp.
bool matlayer_mask_shape(const NodeTree* t, int layer, float* threshold, float* softness, bool* invert);
void matlayer_set_mask_shape(NodeTree* t, int layer, float threshold, float softness, bool invert);
// The input of the mask's source that sets its size (Noise / Voronoi Scale), -1 when it has none.
int matlayer_mask_scale_input(const NodeTree* t, const MatLayer* l);

// The nodes feeding `node` (itself included) copied from src into t at an offset; map[i] = the new index of src's node
// i (-1: not copied). The copy's index of `node`, -1 when t is full (nothing is added then).
int nodetree_copy_subtree(NodeTree* t, const NodeTree* src, int node, float dx, float dy, int* map);
// Removes the nodes marked in remove[] (indices into t), from the last one down.
void nodetree_remove_marked(NodeTree* t, const bool* remove);
// Marks node n and the nodes feeding it that feed nothing outside the marked set (a subtree no one else uses).
void nodetree_mark_unused_subtree(const NodeTree* t, int n, bool* mark);

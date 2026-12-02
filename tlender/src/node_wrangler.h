// Node Wrangler (Blender's add-on, scripts/addons_core/node_wrangler) and the node operators it relies on, on a
// NodeTree without UI. The Shader Editor calls them with the add-on's shortcuts (keymap context KMC_NODE).
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "nodes.h"

// Merge Nodes (Ctrl+0, Ctrl+Numpad + - * /...): what joins the selected nodes.
typedef enum NwMergeMode {
    NW_MERGE_MIX,
    NW_MERGE_ADD,
    NW_MERGE_MULTIPLY,
    NW_MERGE_SUBTRACT,
    NW_MERGE_DIVIDE,
    NW_MERGE_LESS_THAN,
    NW_MERGE_GREATER_THAN,
} NwMergeMode;
typedef enum NwMergeType {
    NW_MERGE_AUTO, // by the output type: shaders -> Mix/Add Shader, colors -> Mix, values -> Math
    NW_MERGE_COLOR, // Mix nodes (Ctrl+Alt)
    NW_MERGE_MATH,  // Math nodes (Ctrl+Shift)
} NwMergeType;

// Index of the input / output of a node type by its Blender name ("Base Color"), -1 when it has none.
int nw_input(int type, const char* name);
int nw_output(int type, const char* name);
// First output the node shows (Mix: the one of its data type), -1 when none.
int nw_first_output(const Node* n);

// Add Texture Setup (Ctrl+T): before the first free input of each selected node, an Image Texture (not for
// texture nodes) fed by Mapping and Texture Coordinate (UV for images, Generated for procedural textures).
// Returns how many nodes got a setup.
int nw_add_texture_setup(NodeTree* t);

// Principled Texture Setup (Ctrl+Shift+T): image files (full paths) matched to the active Principled BSDF's inputs
// by their names, as Node Wrangler's tags do (diffuse/albedo/col -> Base Color, rough, gloss (inverted), metal,
// spec, normal/nor (Normal Map; DirectX files skipped), bump, disp/height (Displacement into the Material Output),
// transmission, emission, alpha, ao), all fed by one Mapping + Texture Coordinate. Returns the images used, 0 when
// no name matched, -1 when the active node isn't a Principled BSDF.
int nw_principled_setup(NodeTree* t, const char* const* files, int count);
// Image files dropped on the Shader Editor (the materials wave of 2026-11-14): the ones whose names say what they are
// (albedo, roughness, normal...) go to the Surface's Principled BSDF as Principled Texture Setup does (Non-Color, Normal
// Map, Bump, Displacement); the others become Image Texture nodes at (x, y), one under the other, and a single one
// feeds the Base Color when nothing does. Returns the images used (0: none).
int nw_drop_images(NodeTree* t, const char* const* files, int count, float x, float y);
// The file is an image the Image Texture node reads (by its extension).
bool nw_is_image_file(const char* path);
// The matching step alone: file_of[s] = the file (index into names, -1 = none) for socket s, s < NW_TEXTURE_SOCKETS
// in the add-on's order; nw_texture_socket(s) is its name (a Principled input, or "Displacement", "Bump",
// "Ambient Occlusion").
#define NW_TEXTURE_SOCKETS 11
void nw_match_textures(const char* const* names, int count, int* file_of);
const char* nw_texture_socket(int s);

// Merge Nodes: a chain of Mix / Math / Mix Shader / Add Shader nodes joining the selected nodes, the last one
// taking over the links of the topmost. Returns the nodes added.
int nw_merge(NodeTree* t, NwMergeMode mode, NwMergeType type);

// Swap Links (Alt+S): two selected nodes swap their output links; one selected node swaps its two linked inputs of
// the same type (or moves a lone link to the next free input). False when there was nothing to swap.
bool nw_swap_links(NodeTree* t);

// Lazy Connect (Alt+right drag): links node a to node b like Node Wrangler's autolink (free input of the same name,
// then of the same type, then any free input, then any input).
bool nw_lazy_connect(NodeTree* t, int a, int b);
// Lazy Mix (Ctrl+Shift+right drag): a and b merged with a Mix (Merge Nodes, Mix, automatic).
int nw_lazy_mix(NodeTree* t, int a, int b);

// Node preview (Ctrl+Shift+click, Blender's Connect to Output): the node's output goes to the Material Output; a
// shader directly (Volume to Volume), anything else through an Emission node labeled NW_VIEWER_LABEL (removed when a
// shader is previewed again). Clicking the same node again moves to its next output. Creates the Material Output
// when there is none. False for the output node itself or a node without outputs.
#define NW_VIEWER_LABEL "Emission Viewer"
bool nw_preview(NodeTree* t, int node);

// Detach Outputs (Shift+Alt+D): the selected nodes are duplicated keeping their input links and the originals are
// deleted reconnecting their links (Ctrl+X); the copies stay selected. Returns the copies.
int nw_detach_outputs(NodeTree* t);
// Delete with Reconnect (Ctrl+X): the selected nodes are removed and each one's first linked input of the type of
// its linked output is linked to where that output went. Returns the nodes removed.
int nw_delete_reconnect(NodeTree* t);
// Delete Unused Nodes (Alt+X): nodes that don't lead to the Material Output. Returns the nodes removed.
int nw_delete_unused(NodeTree* t);
// Link Active to Selected (K / Shift+K): the active node linked to each other selected node (autolink); replace:
// linked inputs count as free too. Returns the links made.
int nw_link_active_to_selected(NodeTree* t, bool replace);
// Change Mix Factor (Alt+Left/Right...): the Factor of the selected Mix / Mix Shader nodes plus delta, or set to
// value when set is true; clamped to [0, 1]. Returns the nodes changed.
int nw_change_factor(NodeTree* t, float delta, bool set, float value);
// Clear Label (Alt+L) of the selected nodes; Reset Nodes (Backspace): their values back to the defaults, links kept.
int nw_clear_labels(NodeTree* t);
int nw_reset_nodes(NodeTree* t);

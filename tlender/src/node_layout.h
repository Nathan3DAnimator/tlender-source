// Organizing the nodes of a graph (every node editor: Shader, Compositor, Simulation, Crowd, Geometry, Texture Graph):
// the automatic layout of the whole graph or of the selection, and the keys that tidy the selected nodes (align in a
// row or a column, distribute evenly, push them against each other). Pure functions over a NodeTree (no ImGui): the
// editor (node_editor.c) gives each node's size, as drawn, and pushes the undo step.
//
// The layout is layered (Sugiyama): each node goes in a column by its links (an output node on the right, what feeds it
// to its left, one column per step; a node as close to the nodes it feeds as it can be), long links get invisible
// waypoints so nothing sits on them, the order in each column is swept by the neighbors' places (barycenters, socket
// order as tie) keeping the order with the fewest crossings, and the heights line each node up with the sockets it
// feeds without overlapping, from the real sizes of the nodes. Separate graphs (components) are stacked from the
// largest down; nodes with no link go in a row under them. The arranged nodes keep their top-left corner.
#pragma once
#include <stdbool.h>

#include "nodes.h"

typedef struct NodeLayoutSizes {
    float w[NT_MAX_NODES], h[NT_MAX_NODES]; // width and height of each node (editor units)
    float top[NT_MAX_NODES];                // room it needs above its corner (the preview), 0
} NodeLayoutSizes;

#define NODE_LAYOUT_GAP_X 70.0f // between columns
#define NODE_LAYOUT_GAP_Y 30.0f // between nodes of a column

// Arranges the nodes (selected_only: just the selected ones, by the links between them; the others stay). Returns how
// many nodes it placed (0: nothing to arrange).
int node_layout_arrange(NodeTree* t, const NodeLayoutSizes* s, bool selected_only);

typedef enum NodeTidy {
    NODE_TIDY_ROW = 0,     // align the selected in a row: the same middle height (the active's, else the average)
    NODE_TIDY_COLUMN,      // align in a column: the same left edge (the active's, else the leftmost)
    NODE_TIDY_DISTRIBUTE_X, // the same gap between neighbors left to right (the first and the last stay)
    NODE_TIDY_DISTRIBUTE_Y, // the same gap top to bottom
    NODE_TIDY_STACK,       // push against each other along their longer spread, a small gap between them
} NodeTidy;
// Tidies the selected nodes (at least 2). Returns how many moved.
int node_layout_tidy(NodeTree* t, const NodeLayoutSizes* s, NodeTidy op);
// The approximate height of a node's socket row, from its top (inputs under the outputs, in order).
float node_layout_socket_y(const NodeTree* t, const NodeLayoutSizes* s, int node, int sock, bool output);
// Links that cross (between neighbor columns of the nodes' x order): for the tests and to measure a layout.
int node_layout_crossings(const NodeTree* t, const NodeLayoutSizes* s);
// Whether two of the nodes overlap (the given ones: all when only is NULL).
bool node_layout_overlaps(const NodeTree* t, const NodeLayoutSizes* s, const bool* only);

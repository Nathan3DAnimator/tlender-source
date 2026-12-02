// The Texture Graph editor's own parts (plan item I33, texgraph.h): the header (the graph, its size, seed, format and
// Export), the canvas without a graph, the nodes' thumbnails and the big preview of a node (Ctrl+Shift+click).
#pragma once
#include <stdbool.h>

struct App;
struct NodeTree;
struct ImDrawList;
struct TlImage;

void ui_texgraph_header(struct App* app, struct NodeTree* t);
void ui_texgraph_empty(struct App* app, struct ImDrawList* dl, float x0, float y0, float x1, float y1);
// Ctrl+Shift+click on a node: its image big in the canvas' corner (the same node again: off).
void ui_texgraph_preview(struct App* app, int node);
// A node's thumbnail (128 px, made again when the graph changes), NULL when it has none (an error, no image).
const struct TlImage* ui_texgraph_thumb(struct App* app, const struct NodeTree* t, int node);
// The big preview over the canvas (top right), when one is on.
void ui_texgraph_overlay(struct App* app, const struct NodeTree* t, struct ImDrawList* dl, float x0, float y0, float x1, float y1);
// What the last evaluation in the editor said ("" when fine).
const char* ui_texgraph_status(void);
// Exports the active graph into a folder (the header's Export after the folder picker); the message for the status.
bool ui_texgraph_export(struct App* app, const char* folder, char* msg, int cap);

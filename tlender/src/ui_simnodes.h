// The simulation nodes in the node editor (node_editor.c draws the tree; these are the parts only they have): the
// object / material pickers and the solver's status and buttons inside the nodes, the header's tools and templates,
// and the hint of an empty tree.
#pragma once

struct App;
struct Node;
struct NodeTree;
struct ImDrawList;

// Rows the node's own widgets take (node_height), and the widgets themselves at (x, y), `w` wide, rows of `row` pixels.
int ui_simnode_rows(const struct Node* n);
void ui_simnode_widgets(struct App* app, struct NodeTree* t, int node, float x, float y, float w, float row);
void ui_simnodes_empty_hint(struct App* app, struct ImDrawList* dl, float x0, float y0, float x1, float y1);
void ui_simnodes_focus(struct App* app, struct NodeTree* t, int node);
void ui_simnodes_template_menu(struct App* app); // the items of the Templates menu
void ui_simnodes_header_tools(struct App* app, struct NodeTree* t);

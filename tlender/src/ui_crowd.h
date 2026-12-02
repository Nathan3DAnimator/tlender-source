// The crowd nodes in the node editor (node_editor.c draws the tree; these are the parts only they have): the object,
// collection and anim graph pickers and the crowd's status and buttons inside the nodes, the header's tools and
// templates, and the hint of an empty tree.
#pragma once

struct App;
struct Node;
struct NodeTree;
struct ImDrawList;

int ui_crowdnode_rows(const struct Node* n);
void ui_crowdnode_widgets(struct App* app, struct NodeTree* t, int node, float x, float y, float w, float row);
void ui_crowdnodes_empty_hint(struct App* app, struct ImDrawList* dl, float x0, float y0, float x1, float y1);
void ui_crowdnodes_focus(struct App* app, struct NodeTree* t, int node);
void ui_crowdnodes_template_menu(struct App* app);
void ui_crowdnodes_header_tools(struct App* app, struct NodeTree* t);

// The node reference of the manual: every node of every node tree (Shader, World, Compositor, AnimGraph...) with its
// explanation in each language. The node list comes from the node tables (nodes.c, comp_nodes.c, animgraph.c...)
// through "families", so a new node type shows up by itself; its text comes from docs/nodes_<lang>.md (embedded in
// the executable). No ImGui here (ui_docs_nodes.c draws it): the tests check that every node has text in every language.
//
// Markup of docs/nodes_<lang>.md, one element per line:
//   # text                   a comment (sections of the file)
//   @node <key>              starts the entry of a node: its key is the idname ("ShaderNodeTexNoise"); AnimGraph nodes
//                            are "AnimGraph.<idname>". "@node *" holds the common socket texts (below) of every node.
//   @tags words              extra search words
//   @example A:out > B:in; B:out > C:in
//                            a small tree: links from an output to an input; nodes by key (key#2 for a second one of
//                            the same type), sockets by Blender name, identifier, interface label (msgid) or index;
//                            "A:" alone adds a node without links
//   in <socket>: text        explains an input (Blender name, identifier or the Portuguese label, the msgid)
//   out <socket>: text       explains an output
//   prop <label>: text       explains a property (its Portuguese label)
//   - text                   a tip (a bullet)
//   > text                   a note
//   text                     a paragraph (lines join until a blank line)
// A socket without its own line takes the "@node *" line of the same name, if any.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define DOCN_KEY_LEN 64
#define DOCN_MAX_SOCKETS 40
#define DOCN_MAX_PROPS 12

// Colors are packed as ImGui's IM_COL32 (r | g << 8 | b << 16 | a << 24).
typedef struct DocNodeSocket {
    const char* name;    // Blender name (or NULL)
    const char* ident;   // identifier when it differs (or NULL)
    const char* label;   // msgid (Portuguese)
    uint32_t color;
    int panel;           // 0: always shown; i: inside panel i
    bool linkable;       // false: a setting shown as a field (menus, checkboxes of the compositor)
    char def[40];        // default value as text ("0.5", "(0.8, 0.8, 0.8)"), "" when none
    const char* def_msgid; // or a translatable default (a menu item, On / Off)
    const char* const* items; // a menu socket's items (msgids)
    int nitems;
} DocNodeSocket;

typedef struct DocNodeProp {
    const char* label;           // msgid
    const char* const* items;    // msgids; NULL: a checkbox
    int count, def;
} DocNodeProp;

// One node type as the reference shows it.
typedef struct DocNodeView {
    char key[DOCN_KEY_LEN];
    const char* label;           // msgid
    const char* category;        // msgid of its category
    int category_index;          // order of the category inside its family
    uint32_t header;             // header color (its category's, as in its editor)
    float width;                 // editor units
    int nin, nout, nprops, npanels;
    DocNodeSocket in[DOCN_MAX_SOCKETS];
    DocNodeSocket out[DOCN_MAX_SOCKETS];
    DocNodeProp props[DOCN_MAX_PROPS];
    const char* panels[8];       // msgids
    int tree_kind;               // DocNodeTreeKind of the family (the example is built as one)
} DocNodeView;

typedef enum DocNodeTreeKind {
    DOCN_TREE_SHADER = 0, // material NodeTree (previews of the example)
    DOCN_TREE_WORLD,      // world NodeTree (panorama previews)
    DOCN_TREE_COMPOSITOR, // compositing NodeTree
    DOCN_TREE_OTHER,      // drawn only (AnimGraph...)
} DocNodeTreeKind;

// A family: the nodes of one editor, in its Add menu order, grouped by category.
typedef struct DocNodeFamily {
    const char* id;      // "shader", "world", "compositor", "animgraph"
    const char* label;   // msgid
    int (*count)(void);
    bool (*get)(int index, DocNodeView* out);
} DocNodeFamily;

// The families, built-in first (Shader, World, Compositor, AnimGraph). Another node editor adds its own with
// docs_node_family_register (at startup, before the manual is drawn).
int docs_node_family_count(void);
const DocNodeFamily* docs_node_family(int i);
bool docs_node_family_register(const DocNodeFamily* f);
bool docs_node_family_unregister(const char* id); // a registered family out again (tests); the built-in ones stay
// The view of a node by key in any family (the first one listing it); false if no family has it.
bool docs_node_view(const char* key, DocNodeView* out);
// The family index that lists a key first, -1.
int docs_node_family_of(const char* key);

// --- Text --------------------------------------------------------------------------------------------------------

typedef enum DocNodeLineType { DNL_PARA = 0, DNL_TIP, DNL_NOTE, DNL_IN, DNL_OUT, DNL_PROP } DocNodeLineType;
typedef struct DocNodeLine {
    int type;
    char* key;   // DNL_IN / OUT / PROP: the socket or property
    char* text;
} DocNodeLine;

typedef struct DocNodeEntry {
    char* key;
    char* tags;
    char* example;  // "" when none
    int first_line, line_count;
    int source_line; // in the file (errors)
} DocNodeEntry;

typedef struct DocNodes {
    DocNodeEntry* entries;
    int entry_count;
    DocNodeLine* lines;
    int line_count, line_cap;
    int common;      // the "@node *" entry, -1
    char error[160];
} DocNodes;

bool docs_nodes_parse(DocNodes* d, const char* text);
void docs_nodes_free(DocNodes* d);
const DocNodes* docs_nodes_get(int lang); // parsed on first use; never NULL
const char* docs_nodes_source(int lang);
int docs_nodes_find(const DocNodes* d, const char* key); // entry index, -1

// The explanation of a socket or property of a node (its own line, else the common one), NULL if none.
// type: DNL_IN, DNL_OUT or DNL_PROP.
const char* docs_node_socket_text(const DocNodes* d, int entry, const DocNodeView* v, int type, int index);
// The first paragraph of an entry (the short description of the cards), "" if none.
const char* docs_node_summary(const DocNodes* d, int entry);

// --- Examples ----------------------------------------------------------------------------------------------------

#define DOCN_EX_MAX_NODES 8
#define DOCN_EX_MAX_LINKS 12
typedef struct DocExampleNode {
    char key[DOCN_KEY_LEN];
    int column, row;     // layout: columns by depth (sources on the left), rows inside a column
} DocExampleNode;
typedef struct DocExampleLink {
    int from, from_sock, to, to_sock;
} DocExampleLink;
typedef struct DocExample {
    int node_count, link_count;
    DocExampleNode nodes[DOCN_EX_MAX_NODES];
    DocExampleLink links[DOCN_EX_MAX_LINKS];
    int columns;
    char error[160];
} DocExample;
// Parses an @example line: the nodes (their views from the families), the links resolved to socket indices, the layout.
bool docs_example_parse(const char* text, DocExample* ex);

// --- Search ------------------------------------------------------------------------------------------------------

typedef struct DocNodeHit {
    char key[DOCN_KEY_LEN];
    int family;
    int score;
} DocNodeHit;
// Nodes whose label (in the language), idname, category, tags or text have every word of the query, best first.
int docs_node_search(int lang, const char* query, DocNodeHit* out, int max);

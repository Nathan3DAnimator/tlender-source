// Shader Editor search (Shift+A and the link drag search): the history of the node types added from it (kept in
// userpref.ini, Prefs.node_recent) and the suggestions shown on top of the list while nothing is typed.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define NODE_RECENT_MAX 20     // types kept
#define NODE_SUGGESTIONS 6     // shown on top: 3 recent + 3 that fit the dragged socket, or 6 recent
#define NODE_SUGGEST_RECENT 3

// The history is the Blender idnames separated by spaces, most recent first.
void node_recent_push(char* list, size_t cap, int type);
int node_recent_types(const char* list, int* types, int cap); // unknown idnames are skipped
int node_recent_rank(const char* list, int type);             // 0 = most recent, -1 = not in the history

// The socket of a node type that best takes a link dragged from a socket of type drag_type (SocketType; from an
// output when from_output, so the socket is an input, else an output), -1 when none fits. Exact type first, then
// a conversion (values, vectors and colors convert; shaders only go to shaders); the same name as drag_name
// (Blender's, "Color", may be NULL) and the node's first socket of the type rank higher, then how common the node is.
int node_link_best_socket(int type, int drag_type, bool from_output, const char* drag_name, int* score);

typedef struct NodeSuggestion {
    int type;
    int sock;    // the socket to link (-1 without a dragged link)
    bool recent; // from the history (else: fits the dragged socket)
} NodeSuggestion;
// drag_type < 0: no link is dragged, the 6 most recent types. Else up to 3 recent types that fit the link, then the
// best fitting types not listed yet (exact type first) up to 6 in all. Returns the count.
int node_search_suggest(const char* recent, int drag_type, bool from_output, const char* drag_name, NodeSuggestion* out,
                        int cap);

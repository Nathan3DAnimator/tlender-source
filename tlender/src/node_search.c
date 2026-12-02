#include "node_search.h"

#include <stdio.h>
#include <string.h>

#include "nodes.h"

void node_recent_push(char* list, size_t cap, int type) {
    const NodeDef* d = node_def(type);
    if (!d || cap == 0) return;
    int types[NODE_RECENT_MAX];
    int n = node_recent_types(list, types, NODE_RECENT_MAX);
    size_t len = (size_t)snprintf(list, cap, "%s", d->idname);
    int kept = 1;
    for (int i = 0; i < n && kept < NODE_RECENT_MAX && len < cap; i++) {
        if (types[i] == type) continue;
        int w = snprintf(list + len, cap - len, " %s", node_def(types[i])->idname);
        if (w < 0 || (size_t)w >= cap - len) { // doesn't fit: the oldest are dropped
            list[len] = '\0';
            break;
        }
        len += (size_t)w;
        kept++;
    }
}

int node_recent_types(const char* list, int* types, int cap) {
    int n = 0;
    const char* p = list ? list : "";
    while (*p && n < cap) {
        while (*p == ' ') p++;
        size_t len = strcspn(p, " ");
        if (!len) break;
        char id[96];
        snprintf(id, sizeof id, "%.*s", (int)(len < sizeof id ? len : sizeof id - 1), p);
        const NodeDef* d = node_def_by_idname(id);
        bool dup = false;
        for (int k = 0; d && k < n; k++) dup |= types[k] == d->type;
        if (d && !dup) types[n++] = d->type;
        p += len;
    }
    return n;
}

int node_recent_rank(const char* list, int type) {
    int types[NODE_RECENT_MAX];
    int n = node_recent_types(list, types, NODE_RECENT_MAX);
    for (int i = 0; i < n; i++)
        if (types[i] == type) return i;
    return -1;
}

// How common a node is in shader trees (ties between sockets that fit equally well); the rest come after, in the
// Add menu's order.
static const int POPULAR[] = {
    NODE_BSDF_PRINCIPLED, NODE_TEX_IMAGE,     NODE_MIX,          NODE_COLOR_RAMP,     NODE_MATH,          NODE_MAPPING,
    NODE_TEX_COORD,       NODE_NORMAL_MAP,    NODE_BUMP,         NODE_MIX_SHADER,     NODE_OUTPUT_MATERIAL, NODE_TEX_NOISE,
    NODE_VECTOR_MATH,     NODE_EMISSION,      NODE_MAP_RANGE,    NODE_HUE_SAT,        NODE_INVERT,        NODE_SEPARATE_COLOR,
    NODE_COMBINE_COLOR,   NODE_SEPARATE_XYZ,  NODE_COMBINE_XYZ,  NODE_TEX_VORONOI,    NODE_RGB_CURVE,     NODE_BRIGHT_CONTRAST,
    NODE_DISPLACEMENT,    NODE_ADD_SHADER,    NODE_VALUE,        NODE_RGB,            NODE_FRESNEL,       NODE_LAYER_WEIGHT,
};

static int popularity(int type) {
    int n = (int)(sizeof POPULAR / sizeof POPULAR[0]);
    for (int i = 0; i < n; i++)
        if (POPULAR[i] == type) return i;
    const NodeDef* defs[NODE_TYPE_COUNT];
    int c = node_def_list(defs, NODE_TYPE_COUNT);
    for (int i = 0; i < c; i++)
        if (defs[i]->type == type) return n + i;
    return n + NODE_TYPE_COUNT;
}

static bool same_name(const char* a, const char* b) { // Blender's names: the identifier up to '_'
    size_t la = strcspn(a, "_"), lb = strcspn(b, "_");
    return la == lb && strncmp(a, b, la) == 0;
}

int node_link_best_socket(int type, int drag_type, bool from_output, const char* drag_name, int* score) {
    const NodeDef* d = node_def(type);
    if (score) *score = 0;
    if (!d || drag_type < 0) return -1;
    Node probe; // the type's default state: sockets a property hides (Mix data type) are not offered
    node_init(&probe, type);
    int count = from_output ? d->nin : d->nout, best = -1, best_score = 0;
    bool seen_type[4] = { false, false, false, false };
    for (int k = 0; k < count; k++) {
        const SocketDef* s = from_output ? &d->in[k] : &d->out[k];
        if (from_output ? !node_input_available(&probe, k) : !node_output_available(&probe, k)) continue;
        bool first_of_type = !seen_type[s->type & 3];
        seen_type[s->type & 3] = true;
        if ((s->type == SOCK_SHADER) != (drag_type == SOCK_SHADER)) continue;
        int sc = 10000;
        if (s->type == drag_type) sc += 100000;
        if (drag_name && same_name(s->name, drag_name)) sc += 500;
        if (first_of_type) sc += 1000;
        if (s->panel) sc -= 500; // inside a collapsible panel (Principled's Subsurface...)
        sc -= popularity(type) * 100 + k;
        if (best < 0 || sc > best_score) {
            best = k;
            best_score = sc;
        }
    }
    if (score) *score = best < 0 ? 0 : best_score;
    return best;
}

int node_search_suggest(const char* recent, int drag_type, bool from_output, const char* drag_name, NodeSuggestion* out,
                        int cap) {
    int n = 0, types[NODE_RECENT_MAX];
    int nr = node_recent_types(recent, types, NODE_RECENT_MAX);
    if (cap > NODE_SUGGESTIONS) cap = NODE_SUGGESTIONS;
    if (drag_type < 0) {
        for (int i = 0; i < nr && n < cap; i++) out[n++] = (NodeSuggestion){ types[i], -1, true };
        return n;
    }
    for (int i = 0; i < nr && n < NODE_SUGGEST_RECENT && n < cap; i++) {
        int sock = node_link_best_socket(types[i], drag_type, from_output, drag_name, NULL);
        if (sock >= 0) out[n++] = (NodeSuggestion){ types[i], sock, true };
    }
    // The best fitting types not listed yet, by score.
    const NodeDef* defs[NODE_TYPE_COUNT];
    int nd = node_def_list(defs, NODE_TYPE_COUNT);
    while (n < cap) {
        int best = -1, best_sock = -1, best_score = 0;
        for (int i = 0; i < nd; i++) {
            bool listed = false;
            for (int k = 0; k < n; k++) listed |= out[k].type == defs[i]->type;
            if (listed) continue;
            int sc, sock = node_link_best_socket(defs[i]->type, drag_type, from_output, drag_name, &sc);
            if (sock >= 0 && (best < 0 || sc > best_score)) {
                best = defs[i]->type;
                best_sock = sock;
                best_score = sc;
            }
        }
        if (best < 0) break;
        out[n++] = (NodeSuggestion){ best, best_sock, false };
    }
    return n;
}

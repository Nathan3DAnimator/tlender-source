// Shader node groups (shgroup.h): the registry the group node types answer from, the scene's groups, their interface,
// cycles, undo snapshots; reading a tree with groups (flatten, hashes) is in shgroup_flatten.c.
#include "shgroup.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scene.h"

// --- The registry: uid -> group ------------------------------------------------------------------------------------
// Pages that never move nor go away: node_def() reads it while the main thread adds groups.
#define REG_PAGE 256
#define REG_PAGES 1024

static ShGroup** s_pages[REG_PAGES];
static uint32_t s_next_uid = 1;

static bool reg_reserve(uint32_t uid) {
    if (uid == 0 || uid >= REG_PAGE * REG_PAGES) return false;
    if (!s_pages[uid / REG_PAGE]) s_pages[uid / REG_PAGE] = calloc(REG_PAGE, sizeof(ShGroup*));
    return s_pages[uid / REG_PAGE] != NULL;
}

static void reg_set(ShGroup* g) { s_pages[g->uid / REG_PAGE][g->uid % REG_PAGE] = g; } // after reg_reserve
static void reg_clear(const ShGroup* g) {
    if (!g->uid || !s_pages[g->uid / REG_PAGE]) return;
    ShGroup** at = &s_pages[g->uid / REG_PAGE][g->uid % REG_PAGE];
    if (*at == g) *at = NULL;
}

static ShGroup* reg_get(uint32_t uid) {
    return uid < REG_PAGE * REG_PAGES && s_pages[uid / REG_PAGE] ? s_pages[uid / REG_PAGE][uid % REG_PAGE] : NULL;
}

// --- Types ---------------------------------------------------------------------------------------------------------

int shgroup_node_type(const ShGroup* g, int role) { return SHG_NODE_FIRST + (int)g->uid * SHG_ROLE_STRIDE + role; }

int shgroup_type_role(int type) {
    if (!node_type_is_shgroup(type)) return -1;
    int r = (type - SHG_NODE_FIRST) % SHG_ROLE_STRIDE;
    return r <= SHG_ROLE_OUTPUT ? r : -1;
}

ShGroup* shgroup_of_type(int type) {
    return shgroup_type_role(type) < 0 ? NULL : reg_get((uint32_t)((type - SHG_NODE_FIRST) / SHG_ROLE_STRIDE));
}

const NodeDef* shgroup_node_def(int type) {
    ShGroup* g = shgroup_of_type(type);
    return g ? &g->def[shgroup_type_role(type)] : NULL;
}

static void def_socket(SocketDef* d, const ShGroupSocket* k) {
    d->name = k->name;
    d->label = k->name;
    d->ident = k->ident;
    d->type = k->type;
    d->flags = k->flags;
    memcpy(d->def, k->def, sizeof d->def);
    d->min = k->min;
    d->max = k->max;
}

// The three NodeDefs from the interface.
static void make_defs(ShGroup* g) {
    static const char* const idname[3] = { "ShaderNodeGroup", "NodeGroupInput", "NodeGroupOutput" };
    static const int category[3] = { NODECAT_CONVERTER, NODECAT_INPUT, NODECAT_OUTPUT };
    for (int r = 0; r < 3; r++) {
        NodeDef* d = &g->def[r];
        memset(d, 0, sizeof *d);
        d->type = shgroup_node_type(g, r);
        d->idname = idname[r];
        d->label = r == SHG_ROLE_INSTANCE ? g->name : r == SHG_ROLE_INPUT ? "Entrada do grupo" : "Saída do grupo";
        d->category = category[r];
        d->width = 140.0f;
        if (r == SHG_ROLE_INSTANCE)
            for (int i = 0; i < g->nin; i++) def_socket(&d->in[d->nin++], &g->in[i]);
        if (r == SHG_ROLE_INPUT)
            for (int i = 0; i < g->nin; i++) def_socket(&d->out[d->nout++], &g->in[i]);
        if (r == SHG_ROLE_INSTANCE)
            for (int i = 0; i < g->nout; i++) def_socket(&d->out[d->nout++], &g->out[i]);
        if (r == SHG_ROLE_OUTPUT)
            for (int i = 0; i < g->nout; i++) def_socket(&d->in[d->nin++], &g->out[i]);
    }
}

// --- The scene's groups --------------------------------------------------------------------------------------------

int shgroup_count(const Scene* s) { return s->sh_groups ? s->sh_groups->count : 0; }

ShGroup* shgroup_at(const Scene* s, int i) { return i >= 0 && i < shgroup_count(s) ? s->sh_groups->items[i] : NULL; }

int shgroup_find(const Scene* s, const char* name) {
    for (int i = 0; i < shgroup_count(s); i++)
        if (strcmp(s->sh_groups->items[i]->name, name) == 0) return i;
    return -1;
}

int shgroup_index(const Scene* s, const ShGroup* g) {
    for (int i = 0; i < shgroup_count(s); i++)
        if (s->sh_groups->items[i] == g) return i;
    return -1;
}

int shgroup_of_tree(const Scene* s, const NodeTree* t) {
    for (int i = 0; i < shgroup_count(s); i++)
        if (s->sh_groups->items[i]->tree == t) return i;
    return -1;
}

// Blender's unique names: "Name", then "Name.001", "Name.002"... (an existing ".NNN" suffix is dropped first)
static void unique_name(const Scene* s, const char* want, int skip, char* out) {
    char given[SHG_NAME_LEN], base[SHG_NAME_LEN];
    snprintf(given, sizeof given, "%s", want && want[0] ? want : "NodeGroup");
    snprintf(base, sizeof base, "%s", given);
    size_t len = strlen(base);
    if (len > 4 && base[len - 4] == '.' && base[len - 3] >= '0' && base[len - 3] <= '9' && base[len - 2] >= '0' &&
        base[len - 2] <= '9' && base[len - 1] >= '0' && base[len - 1] <= '9')
        base[len - 4] = 0;
    for (int k = 0; k < 10000; k++) {
        if (k == 0) snprintf(out, SHG_NAME_LEN, "%s", given);
        else snprintf(out, SHG_NAME_LEN, "%.*s.%03d", SHG_NAME_LEN - 6, base, k);
        int f = shgroup_find(s, out);
        if (f < 0 || f == skip) return;
    }
}

static bool reserve_slot(Scene* s) {
    if (!s->sh_groups) {
        s->sh_groups = calloc(1, sizeof *s->sh_groups);
        if (!s->sh_groups) return false;
    }
    ShGroups* l = s->sh_groups;
    if (l->count < l->cap) return true;
    int cap = l->cap ? l->cap * 2 : 4;
    ShGroup** items = realloc(l->items, sizeof *items * (size_t)cap);
    if (!items) return false;
    l->items = items;
    l->cap = cap;
    return true;
}

static void group_free(ShGroup* g) {
    if (!g) return;
    reg_clear(g);
    free(g->tree);
    free(g);
}

// A new registered group with an empty tree, appended to the scene.
static ShGroup* group_append(Scene* s) {
    if (!reserve_slot(s) || !reg_reserve(s_next_uid)) return NULL;
    ShGroup* g = calloc(1, sizeof *g);
    NodeTree* t = malloc(sizeof *t);
    if (!g || !t) {
        free(g);
        free(t);
        return NULL;
    }
    nodetree_init(t);
    g->tree = t;
    g->uid = s_next_uid++;
    reg_set(g);
    s->sh_groups->items[s->sh_groups->count++] = g;
    return g;
}

int shgroup_new(Scene* s, const char* name) {
    char nm[SHG_NAME_LEN];
    unique_name(s, name, -1, nm);
    ShGroup* g = group_append(s);
    if (!g) return -1;
    memcpy(g->name, nm, sizeof g->name);
    g->next_ident = 1;
    make_defs(g);
    nodetree_add_node(g->tree, shgroup_node_type(g, SHG_ROLE_INPUT), -240.0f, 0.0f);
    nodetree_add_node(g->tree, shgroup_node_type(g, SHG_ROLE_OUTPUT), 200.0f, 0.0f);
    return s->sh_groups->count - 1;
}

void shgroup_remap_uid(NodeTree* t, uint32_t from, uint32_t to) {
    for (int i = 0; t && i < t->node_count; i++) {
        int type = t->nodes[i].type, role = shgroup_type_role(type);
        if (role >= 0 && (uint32_t)((type - SHG_NODE_FIRST) / SHG_ROLE_STRIDE) == from)
            t->nodes[i].type = SHG_NODE_FIRST + (int)to * SHG_ROLE_STRIDE + role;
    }
}

int shgroup_duplicate(Scene* s, int index) {
    const ShGroup* src = shgroup_at(s, index);
    if (!src) return -1;
    char want[SHG_NAME_LEN], nm[SHG_NAME_LEN];
    snprintf(want, sizeof want, "%s", src->name);
    unique_name(s, want, -1, nm); // the name is taken by the original: the next free suffix
    ShGroup* g = group_append(s); // may move the list, not the groups
    if (!g) return -1;
    memcpy(g->name, nm, sizeof g->name);
    g->nin = src->nin;
    g->nout = src->nout;
    g->next_ident = src->next_ident;
    memcpy(g->in, src->in, sizeof g->in);
    memcpy(g->out, src->out, sizeof g->out);
    make_defs(g);
    *g->tree = *src->tree;
    shgroup_remap_uid(g->tree, src->uid, g->uid);
    return s->sh_groups->count - 1;
}

void shgroup_rename(Scene* s, int index, const char* name) {
    ShGroup* g = shgroup_at(s, index);
    if (!g || !name || !name[0]) return;
    char nm[SHG_NAME_LEN];
    unique_name(s, name, index, nm);
    memcpy(g->name, nm, sizeof g->name); // the instance's label points here
}

// The scene's shader trees: the materials', the World's and the groups'.
static int tree_count(const Scene* s) { return s->material_count + 1 + shgroup_count(s); }
static NodeTree* tree_at(const Scene* s, int i) {
    if (i < s->material_count) return s->materials[i].tree;
    if (i == s->material_count) return s->world.tree;
    return s->sh_groups->items[i - s->material_count - 1]->tree;
}

static bool tree_instances(const NodeTree* t, const ShGroup* g) {
    int type = shgroup_node_type(g, SHG_ROLE_INSTANCE);
    for (int i = 0; t && i < t->node_count; i++)
        if (t->nodes[i].type == type) return true;
    return false;
}

int shgroup_users(const Scene* s, int index) {
    const ShGroup* g = shgroup_at(s, index);
    int n = 0;
    for (int i = 0; g && i < tree_count(s); i++)
        if (tree_at(s, i) != g->tree && tree_instances(tree_at(s, i), g)) n++;
    return n;
}

bool shgroup_remove(Scene* s, int index, bool force) {
    ShGroup* g = shgroup_at(s, index);
    if (!g || (!force && shgroup_users(s, index) > 0)) return false;
    for (int i = 0; i < tree_count(s); i++) {
        NodeTree* t = tree_at(s, i);
        if (!t || t == g->tree) continue;
        for (int n = t->node_count - 1; n >= 0; n--)
            if (shgroup_of_type(t->nodes[n].type) == g) nodetree_remove_node(t, n);
    }
    ShGroups* l = s->sh_groups;
    memmove(&l->items[index], &l->items[index + 1], sizeof l->items[0] * (size_t)(l->count - index - 1));
    l->count--;
    group_free(g);
    return true;
}

void shgroups_free(Scene* s) {
    if (!s->sh_groups) return;
    for (int i = 0; i < s->sh_groups->count; i++) group_free(s->sh_groups->items[i]);
    free(s->sh_groups->items);
    free(s->sh_groups);
    s->sh_groups = NULL;
}

// --- The interface -------------------------------------------------------------------------------------------------

#define IMPLICIT_FLAGS                                                                                                  \
    (SOCKF_IMPLICIT_NORMAL | SOCKF_IMPLICIT_TANGENT | SOCKF_IMPLICIT_GENERATED | SOCKF_IMPLICIT_UV | SOCKF_IMPLICIT_POSITION)
#define IFACE_FLAGS (SOCKF_HIDE_VALUE | SOCKF_FACTOR | SOCKF_ANGLE | IMPLICIT_FLAGS)

void shgroup_socket_init(ShGroupSocket* k, const char* name, int type) {
    memset(k, 0, sizeof *k);
    snprintf(k->name, sizeof k->name, "%s", name ? name : "");
    k->type = (uint8_t)type;
    k->min = -10000.0f;
    k->max = 10000.0f;
    if (type == SOCK_COLOR) {
        k->def[0] = k->def[1] = k->def[2] = 0.8f;
        k->def[3] = 1.0f;
    }
}

static bool socket_clean(const ShGroupSocket* in, ShGroupSocket* out) {
    if (!in || !in->name[0] || in->type > SOCK_SHADER) return false;
    *out = *in;
    out->name[sizeof out->name - 1] = 0;
    out->ident[sizeof out->ident - 1] = 0;
    out->flags &= IFACE_FLAGS;
    if (out->type == SOCK_SHADER) {
        out->flags = SOCKF_HIDE_VALUE;
        memset(out->def, 0, sizeof out->def);
    }
    return true;
}

// The nodes of group g in a tree whose Node.in is indexed by this side of the interface (the instance for the inputs,
// the Group Output for the outputs), and whose outputs are (the Group Input, the instance).
static bool values_side(const ShGroup* g, const Node* n, bool output) {
    return n->type == shgroup_node_type(g, output ? SHG_ROLE_OUTPUT : SHG_ROLE_INSTANCE);
}
static bool outputs_side(const ShGroup* g, const Node* n, bool output) {
    return n->type == shgroup_node_type(g, output ? SHG_ROLE_INSTANCE : SHG_ROLE_INPUT);
}

// map: the new index of each of the old_n sockets of that side, -1: removed.
static void remap_tree(NodeTree* t, const ShGroup* g, bool output, const int* map, int old_n) {
    if (!t) return;
    for (int i = 0; i < t->node_count; i++) {
        Node* n = &t->nodes[i];
        if (!values_side(g, n, output)) continue;
        float old[SHG_MAX_IN][4];
        memcpy(old, n->in, sizeof old);
        memset(n->in, 0, sizeof old);
        for (int k = 0; k < old_n; k++)
            if (map[k] >= 0) memcpy(n->in[map[k]], old[k], sizeof old[k]);
    }
    int kept = 0;
    for (int i = 0; i < t->link_count; i++) {
        NodeLink l = t->links[i];
        if (values_side(g, &t->nodes[l.to], output) && l.to_sock < old_n) {
            if (map[l.to_sock] < 0) continue;
            l.to_sock = (int16_t)map[l.to_sock];
        }
        if (outputs_side(g, &t->nodes[l.from], output) && l.from_sock < old_n) {
            if (map[l.from_sock] < 0) continue;
            l.from_sock = (int16_t)map[l.from_sock];
        }
        t->links[kept++] = l;
    }
    t->link_count = kept;
}

int shgroup_iface_add(Scene* s, ShGroup* g, bool output, const ShGroupSocket* sock) {
    ShGroupSocket k;
    if (!g || !socket_clean(sock, &k)) return -1;
    int* count = output ? &g->nout : &g->nin;
    if (*count >= (output ? SHG_MAX_OUT : SHG_MAX_IN)) return -1;
    ShGroupSocket* list = output ? g->out : g->in;
    if (!k.ident[0]) snprintf(k.ident, sizeof k.ident, "Socket_%d", g->next_ident++);
    int at = (*count)++;
    list[at] = k;
    make_defs(g);
    for (int i = 0; i < tree_count(s); i++) {
        NodeTree* t = tree_at(s, i);
        for (int n = 0; t && n < t->node_count; n++)
            if (values_side(g, &t->nodes[n], output)) memcpy(t->nodes[n].in[at], k.def, sizeof k.def);
    }
    return at;
}

bool shgroup_iface_remove(Scene* s, ShGroup* g, bool output, int index) {
    if (!g) return false;
    int* count = output ? &g->nout : &g->nin;
    ShGroupSocket* list = output ? g->out : g->in;
    if (index < 0 || index >= *count) return false;
    int map[SHG_MAX_IN], old_n = *count;
    for (int k = 0; k < old_n; k++) map[k] = k < index ? k : k > index ? k - 1 : -1;
    memmove(&list[index], &list[index + 1], sizeof list[0] * (size_t)(old_n - index - 1));
    memset(&list[old_n - 1], 0, sizeof list[0]);
    (*count)--;
    make_defs(g);
    for (int i = 0; i < tree_count(s); i++) remap_tree(tree_at(s, i), g, output, map, old_n);
    return true;
}

bool shgroup_iface_move(Scene* s, ShGroup* g, bool output, int from, int to) {
    if (!g) return false;
    int n = output ? g->nout : g->nin;
    ShGroupSocket* list = output ? g->out : g->in;
    if (from < 0 || from >= n || to < 0 || to >= n) return false;
    if (from == to) return true;
    int map[SHG_MAX_IN];
    for (int k = 0; k < n; k++)
        map[k] = k == from ? to : from < to && k > from && k <= to ? k - 1 : to < from && k >= to && k < from ? k + 1 : k;
    ShGroupSocket moved[SHG_MAX_IN];
    for (int k = 0; k < n; k++) moved[map[k]] = list[k];
    memcpy(list, moved, sizeof moved[0] * (size_t)n);
    make_defs(g);
    for (int i = 0; i < tree_count(s); i++) remap_tree(tree_at(s, i), g, output, map, n);
    return true;
}

bool shgroup_iface_set(Scene* s, ShGroup* g, bool output, int index, const ShGroupSocket* sock) {
    ShGroupSocket k;
    if (!g || !socket_clean(sock, &k)) return false;
    ShGroupSocket* list = output ? g->out : g->in;
    if (index < 0 || index >= (output ? g->nout : g->nin)) return false;
    memcpy(k.ident, list[index].ident, sizeof k.ident);
    int old_type = list[index].type;
    list[index] = k;
    make_defs(g);
    if (old_type == k.type) return true;
    bool unlink = old_type == SOCK_SHADER || k.type == SOCK_SHADER;
    for (int i = 0; i < tree_count(s); i++) {
        NodeTree* t = tree_at(s, i);
        if (!t) continue;
        for (int n = 0; n < t->node_count; n++)
            if (values_side(g, &t->nodes[n], output)) memcpy(t->nodes[n].in[index], k.def, sizeof k.def);
        for (int l = t->link_count - 1; unlink && l >= 0; l--) {
            const NodeLink* e = &t->links[l];
            if ((e->to_sock == index && values_side(g, &t->nodes[e->to], output)) ||
                (e->from_sock == index && outputs_side(g, &t->nodes[e->from], output)))
                nodetree_remove_link(t, l);
        }
    }
    return true;
}

// --- Cycles --------------------------------------------------------------------------------------------------------

#define SHG_USED_CAP 256

bool shgroup_tree_has_group(const NodeTree* t) {
    for (int i = 0; t && i < t->node_count; i++)
        if (node_type_is_shgroup(t->nodes[i].type)) return true;
    return false;
}

static void used_add(const NodeTree* t, const ShGroup** out, int* n, int cap) {
    for (int i = 0; t && i < t->node_count; i++) {
        if (!node_type_is_shgroup(t->nodes[i].type)) continue;
        const ShGroup* g = shgroup_of_type(t->nodes[i].type);
        bool had = !g;
        for (int k = 0; k < *n && !had; k++) had = out[k] == g;
        if (!had && *n < cap) out[(*n)++] = g;
    }
}

int shgroup_used(const NodeTree* t, const ShGroup** out, int cap) {
    int n = 0;
    used_add(t, out, &n, cap);
    for (int at = 0; at < n; at++) used_add(out[at]->tree, out, &n, cap); // breadth first, each group once
    return n;
}

bool shgroup_would_cycle(const ShGroup* host, const ShGroup* g) {
    if (!host || !g) return false;
    if (host == g) return true;
    // is host among the groups inside g, at any depth
    const ShGroup* in[SHG_USED_CAP];
    int n = shgroup_used(g->tree, in, SHG_USED_CAP);
    for (int k = 0; k < n; k++)
        if (in[k] == host) return true;
    return n == SHG_USED_CAP; // too many to be sure: refused
}

int shgroup_add_instance(Scene* s, NodeTree* t, const ShGroup* g, float x, float y) {
    if (!t || !g || shgroup_would_cycle(shgroup_at(s, shgroup_of_tree(s, t)), g)) return -1;
    return nodetree_add_node(t, shgroup_node_type(g, SHG_ROLE_INSTANCE), x, y);
}

// --- Files and other scenes ----------------------------------------------------------------------------------------

const NodeTree* shgroup_view(const NodeTree* t, NodeTree** owned) {
    *owned = NULL;
    if (!shgroup_tree_has_group(t) || !shgroup_flatten(t, owned, NULL, 0) || !*owned) return t;
    return *owned;
}

int shgroup_append_loaded(Scene* s, const char* name, const ShGroupSocket* in, int nin, const ShGroupSocket* out, int nout) {
    char nm[SHG_NAME_LEN];
    unique_name(s, name, -1, nm);
    ShGroup* g = group_append(s);
    if (!g) return -1;
    memcpy(g->name, nm, sizeof g->name);
    int next = 1;
    for (int side = 0; side < 2; side++) {
        const ShGroupSocket* from = side ? out : in;
        ShGroupSocket* list = side ? g->out : g->in;
        int* count = side ? &g->nout : &g->nin;
        for (int i = 0; i < (side ? nout : nin) && *count < (side ? SHG_MAX_OUT : SHG_MAX_IN); i++) {
            if (!socket_clean(&from[i], &list[*count])) continue;
            const char* digits = strrchr(list[*count].ident, '_');
            int number = digits ? atoi(digits + 1) : 0;
            if (number >= next) next = number + 1;
            (*count)++;
        }
    }
    for (int side = 0; side < 2; side++) // a socket without an identifier gets a new one
        for (int i = 0; i < (side ? g->nout : g->nin); i++) {
            ShGroupSocket* k = side ? &g->out[i] : &g->in[i];
            if (!k->ident[0]) snprintf(k->ident, sizeof k->ident, "Socket_%d", next++);
        }
    g->next_ident = next;
    make_defs(g);
    return s->sh_groups->count - 1;
}

// Depth first: the groups of s inside group i before it (a cycle stops at the group already being visited).
static void sorted_visit(const Scene* s, int i, uint8_t* seen, int* order, int* n) {
    if (seen[i]) return;
    seen[i] = 1;
    const NodeTree* t = s->sh_groups->items[i]->tree;
    for (int k = 0; k < t->node_count; k++) {
        if (shgroup_type_role(t->nodes[k].type) != SHG_ROLE_INSTANCE) continue;
        int inner = shgroup_index(s, shgroup_of_type(t->nodes[k].type));
        if (inner >= 0) sorted_visit(s, inner, seen, order, n);
    }
    order[(*n)++] = i;
}

void shgroups_sorted(const Scene* s, int* order) {
    int count = shgroup_count(s), n = 0;
    uint8_t* seen = count ? calloc((size_t)count, 1) : NULL;
    if (!seen) {
        for (int i = 0; i < count; i++) order[i] = i;
        return;
    }
    for (int i = 0; i < count; i++) sorted_visit(s, i, seen, order, &n);
    free(seen);
}

typedef struct Bring {
    const ShGroup* from[SHG_USED_CAP];
    ShGroup* to[SHG_USED_CAP]; // NULL: not done yet (or on the way: a cycle of a damaged tree)
    int count;
} Bring;

static bool bring_group(Scene* s, Bring* b, const ShGroup* g, int depth) {
    if (!g || shgroup_index(s, g) >= 0 || depth > SHG_MAX_DEPTH) return true;
    for (int i = 0; i < b->count; i++)
        if (b->from[i] == g) return true;
    if (b->count >= SHG_USED_CAP) return false;
    int at = b->count++;
    b->from[at] = g;
    b->to[at] = NULL;
    const NodeTree* t = g->tree;
    for (int k = 0; k < t->node_count; k++) // the groups inside first
        if (shgroup_type_role(t->nodes[k].type) == SHG_ROLE_INSTANCE &&
            !bring_group(s, b, shgroup_of_type(t->nodes[k].type), depth + 1))
            return false;
    int same = shgroup_find(s, g->name);
    if (same >= 0 && shgroup_node_key(shgroup_node_type(shgroup_at(s, same), SHG_ROLE_INSTANCE)) ==
                         shgroup_node_key(shgroup_node_type(g, SHG_ROLE_INSTANCE))) {
        b->to[at] = shgroup_at(s, same);
        return true;
    }
    int ni = shgroup_append_loaded(s, g->name, g->in, g->nin, g->out, g->nout);
    ShGroup* copy = shgroup_at(s, ni);
    if (!copy) return false;
    copy->next_ident = g->next_ident;
    *copy->tree = *g->tree;
    shgroup_remap_uid(copy->tree, g->uid, copy->uid);
    for (int i = 0; i < at + 1; i++)
        if (b->to[i]) shgroup_remap_uid(copy->tree, b->from[i]->uid, b->to[i]->uid);
    for (int i = at + 1; i < b->count; i++)
        if (b->to[i]) shgroup_remap_uid(copy->tree, b->from[i]->uid, b->to[i]->uid);
    b->to[at] = copy;
    return true;
}

bool shgroups_bring(Scene* s, NodeTree* const* trees, int count) {
    Bring* b = malloc(sizeof *b);
    if (!b) return false;
    b->count = 0;
    bool ok = true;
    for (int i = 0; ok && i < count; i++) {
        const NodeTree* t = trees[i];
        for (int k = 0; ok && t && k < t->node_count; k++)
            if (node_type_is_shgroup(t->nodes[k].type)) ok = bring_group(s, b, shgroup_of_type(t->nodes[k].type), 0);
    }
    for (int i = 0; ok && i < count; i++)
        for (int k = 0; k < b->count; k++)
            if (b->to[k]) shgroup_remap_uid(trees[i], b->from[k]->uid, b->to[k]->uid);
    free(b);
    return ok;
}

bool shgroups_reserve(Scene* s, int extra) {
    if (extra <= 0) return true;
    if (!s->sh_groups) {
        s->sh_groups = calloc(1, sizeof *s->sh_groups);
        if (!s->sh_groups) return false;
    }
    ShGroups* l = s->sh_groups;
    if (l->count + extra <= l->cap) return true;
    ShGroup** items = realloc(l->items, sizeof *items * (size_t)(l->count + extra));
    if (!items) return false;
    l->items = items;
    l->cap = l->count + extra;
    return true;
}

void shgroups_move(Scene* dst, Scene* tmp) {
    int n = shgroup_count(tmp);
    if (!n || !shgroups_reserve(dst, n)) return;
    for (int i = 0; i < n; i++) {
        ShGroup* g = tmp->sh_groups->items[i];
        char want[SHG_NAME_LEN], nm[SHG_NAME_LEN];
        snprintf(want, sizeof want, "%s", g->name);
        unique_name(dst, want, -1, nm);
        memcpy(g->name, nm, sizeof g->name); // the instance's label points here
        dst->sh_groups->items[dst->sh_groups->count++] = g;
    }
    tmp->sh_groups->count = 0;
    shgroups_free(tmp);
}

// --- Undo snapshots ------------------------------------------------------------------------------------------------

typedef struct PackedGroup {
    char name[SHG_NAME_LEN];
    uint32_t uid;
    int nin, nout, next_ident;
    ShGroupSocket in[SHG_MAX_IN], out[SHG_MAX_OUT];
    void* tree; // nodetree_pack
    size_t tree_bytes;
} PackedGroup;

typedef struct PackedGroups {
    int count;
    PackedGroup items[];
} PackedGroups;

void* shgroups_pack(const Scene* s, bool* ok) {
    *ok = true;
    int n = shgroup_count(s);
    if (!n) return NULL;
    PackedGroups* p = calloc(1, sizeof *p + sizeof p->items[0] * (size_t)n);
    if (!p) {
        *ok = false;
        return NULL;
    }
    p->count = n;
    for (int i = 0; i < n; i++) {
        const ShGroup* g = s->sh_groups->items[i];
        PackedGroup* q = &p->items[i];
        memcpy(q->name, g->name, sizeof q->name);
        q->uid = g->uid;
        q->nin = g->nin;
        q->nout = g->nout;
        q->next_ident = g->next_ident;
        memcpy(q->in, g->in, sizeof q->in);
        memcpy(q->out, g->out, sizeof q->out);
        q->tree = nodetree_pack(g->tree);
        q->tree_bytes = sizeof g->tree->nodes[0] * (size_t)g->tree->node_count +
                        sizeof g->tree->links[0] * (size_t)g->tree->link_count;
        if (!q->tree) {
            shgroups_pack_free(p);
            *ok = false;
            return NULL;
        }
    }
    return p;
}

void shgroups_pack_free(void* packed) {
    PackedGroups* p = packed;
    for (int i = 0; p && i < p->count; i++) free(p->items[i].tree);
    free(p);
}

size_t shgroups_pack_bytes(const void* packed) {
    const PackedGroups* p = packed;
    if (!p) return 0;
    size_t n = sizeof *p + sizeof p->items[0] * (size_t)p->count;
    for (int i = 0; i < p->count; i++) n += p->items[i].tree_bytes;
    return n;
}

bool shgroups_unpack(Scene* s, const void* packed) {
    const PackedGroups* p = packed;
    if (!p) {
        shgroups_free(s);
        return true;
    }
    // everything made first (nothing changes without memory), then the old groups go and the new ones take their uids
    ShGroups* l = calloc(1, sizeof *l);
    bool ok = l != NULL;
    if (ok) {
        l->items = calloc((size_t)p->count, sizeof l->items[0]);
        l->cap = p->count;
        ok = l->items != NULL;
    }
    for (int i = 0; ok && i < p->count; i++) {
        const PackedGroup* q = &p->items[i];
        ShGroup* g = calloc(1, sizeof *g);
        NodeTree* t = malloc(sizeof *t);
        if (!g || !t || !reg_reserve(q->uid)) {
            free(g);
            free(t);
            ok = false;
            break;
        }
        nodetree_unpack(q->tree, t);
        g->tree = t;
        memcpy(g->name, q->name, sizeof g->name);
        g->uid = q->uid;
        g->nin = q->nin;
        g->nout = q->nout;
        g->next_ident = q->next_ident;
        memcpy(g->in, q->in, sizeof g->in);
        memcpy(g->out, q->out, sizeof g->out);
        l->items[l->count++] = g;
    }
    if (!ok) {
        for (int i = 0; l && i < l->count; i++) {
            free(l->items[i]->tree);
            free(l->items[i]);
        }
        if (l) free(l->items);
        free(l);
        return false;
    }
    shgroups_free(s);
    for (int i = 0; i < l->count; i++) {
        ShGroup* g = l->items[i];
        if (g->uid >= s_next_uid) s_next_uid = g->uid + 1;
        make_defs(g);
        reg_set(g);
    }
    s->sh_groups = l;
    return true;
}

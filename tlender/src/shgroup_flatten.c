// Reading a tree with shader node groups (shgroup.h): the hashes of the groups' content, and the flattening the compiler
// uses. An instance becomes the nodes of its group; links cross the Group Input / Output by the socket's index; an input
// nothing feeds writes its value into the inner inputs, with Blender's conversions.
#include "shgroup.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"

// --- Hashes --------------------------------------------------------------------------------------------------------

// Eight bytes at a time: the keys are asked every frame and a Node is large.
static uint64_t mix(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    while (n >= 8) {
        uint64_t w;
        memcpy(&w, b, 8);
        h = (h ^ w) * 1099511628211ull;
        h ^= h >> 29;
        b += 8;
        n -= 8;
    }
    for (; n; n--) h = (h ^ *b++) * 1099511628211ull;
    return h;
}
static uint64_t mix_str(uint64_t h, const char* s) { return mix(h, s, strlen(s) + 1); }
static uint64_t mix_int(uint64_t h, int v) { return mix(h, &v, sizeof v); }

static uint64_t mix_socket(uint64_t h, const ShGroupSocket* k) {
    h = mix_str(h, k->name);
    h = mix_int(h, k->type);
    h = mix_int(h, k->flags);
    h = mix(h, k->def, sizeof k->def);
    h = mix(h, &k->min, sizeof k->min);
    return mix(h, &k->max, sizeof k->max);
}

static uint64_t mix_group(uint64_t h, const ShGroup* g) {
    h = mix_str(h, g->name);
    h = mix_int(mix_int(h, g->nin), g->nout);
    for (int i = 0; i < g->nin; i++) h = mix_socket(h, &g->in[i]);
    for (int i = 0; i < g->nout; i++) h = mix_socket(h, &g->out[i]);
    const NodeTree* t = g->tree;
    h = mix_int(mix_int(h, t->node_count), t->link_count);
    for (int i = 0; i < t->node_count; i++) {
        const Node* n = &t->nodes[i];
        const NodeDef* d = node_def(n->type);
        const ShGroup* inner = node_type_is_shgroup(n->type) ? shgroup_of_type(n->type) : NULL;
        if (node_type_is_shgroup(n->type)) { // never the uid
            h = mix_int(h, -1 - shgroup_type_role(n->type));
            h = mix_str(h, inner ? inner->name : "");
        } else {
            h = mix_int(h, n->type);
        }
        h = mix(h, n->prop, sizeof n->prop);
        h = mix(h, n->in, sizeof n->in[0] * (size_t)(d ? d->nin : 0));
        h = mix(h, n->value, sizeof n->value);
        int stops = n->ramp_count > 0 && n->ramp_count <= RAMP_MAX_STOPS ? n->ramp_count : 0;
        h = mix_int(h, stops);
        h = mix(h, n->ramp, sizeof n->ramp[0] * (size_t)stops);
        h = mix_str(h, n->label);
        if (n->image[0]) {
            h = mix_str(h, n->image);
            const TlImage* im = node_type_uses_image(n->type) ? image_cache_peek(n->image) : NULL;
            if (im) h = mix(mix(h, &im->revision, sizeof im->revision), &im->gpu_rev, sizeof im->gpu_rev); // Reload, painting
        }
    }
    return mix(h, t->links, sizeof t->links[0] * (size_t)t->link_count);
}

#define KEY_CAP 256

static uint64_t key_of(const ShGroup** list, int n) {
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < n; i++) h = mix_group(h, list[i]);
    return h | 1; // never 0 for a tree with groups
}

uint64_t shgroup_tree_key(const NodeTree* t) {
    if (!shgroup_tree_has_group(t)) return 0;
    const ShGroup* used[KEY_CAP];
    int n = shgroup_used(t, used, KEY_CAP);
    return key_of(used, n);
}

uint64_t shgroup_node_key(int type) {
    if (!node_type_is_shgroup(type)) return 0;
    const ShGroup* list[KEY_CAP];
    const ShGroup* g = shgroup_of_type(type);
    if (!g) return 1;
    list[0] = g;
    int n = 1;
    const ShGroup* used[KEY_CAP];
    int m = shgroup_used(g->tree, used, KEY_CAP);
    for (int i = 0; i < m && n < KEY_CAP; i++)
        if (used[i] != g) list[n++] = used[i];
    return key_of(list, n);
}

// --- Flattening ----------------------------------------------------------------------------------------------------

// One expanded tree: the top one, or the tree of a group instance.
typedef struct Frame {
    const NodeTree* t;
    const ShGroup* g; // NULL: the top tree
    int parent, node, depth; // the frame holding the instance, the instance's node there
    int map[NT_MAX_NODES];   // the flat node of each real node, -1 for the group nodes
    int child[NT_MAX_NODES]; // the frame of each instance, -1
} Frame;

typedef struct Flatten {
    NodeTree* out;
    Frame** frames;
    int count;
    char* err;
    int err_cap;
    bool ok;
} Flatten;

static void flat_fail(Flatten* f, const char* msg) {
    if (f->ok && f->err && f->err_cap > 0) snprintf(f->err, (size_t)f->err_cap, "%s", msg);
    f->ok = false;
}

static Frame* frame_new(Flatten* f, const NodeTree* t, const ShGroup* g, int parent, int node, int depth) {
    if (f->count >= SHG_MAX_FRAMES) {
        flat_fail(f, N_("Grupo grande demais."));
        return NULL;
    }
    Frame* fr = malloc(sizeof *fr);
    if (!fr) {
        flat_fail(f, N_("Memória insuficiente para o grupo de nós."));
        return NULL;
    }
    fr->t = t;
    fr->g = g;
    fr->parent = parent;
    fr->node = node;
    fr->depth = depth;
    for (int i = 0; i < NT_MAX_NODES; i++) fr->map[i] = fr->child[i] = -1;
    f->frames[f->count++] = fr;
    return fr;
}

// Frame `at`'s real nodes copied into the flat tree (in their order), then its instances expanded.
static void expand(Flatten* f, int at) {
    Frame* fr = f->frames[at];
    const NodeTree* t = fr->t;
    for (int i = 0; f->ok && i < t->node_count; i++) {
        if (node_type_is_shgroup(t->nodes[i].type)) continue;
        if (f->out->node_count >= NT_MAX_NODES) {
            flat_fail(f, N_("Grupo grande demais."));
            return;
        }
        fr->map[i] = f->out->node_count;
        f->out->nodes[f->out->node_count++] = t->nodes[i];
    }
    for (int i = 0; f->ok && i < t->node_count; i++) {
        if (!node_type_is_shgroup(t->nodes[i].type)) continue;
        const ShGroup* g = shgroup_of_type(t->nodes[i].type);
        if (!g) {
            flat_fail(f, N_("Grupo de nós ausente."));
            return;
        }
        if (shgroup_type_role(t->nodes[i].type) != SHG_ROLE_INSTANCE) continue;
        for (int up = at; up >= 0; up = f->frames[up]->parent)
            if (f->frames[up]->g == g) {
                flat_fail(f, N_("Um grupo de nós está dentro dele mesmo."));
                return;
            }
        if (fr->depth >= SHG_MAX_DEPTH) {
            flat_fail(f, N_("Grupos de nós aninhados demais."));
            return;
        }
        int c = f->count;
        if (!frame_new(f, g->tree, g, at, i, fr->depth + 1)) return;
        fr->child[i] = c;
        expand(f, c);
    }
}

// Where a link's data comes from: an output of a flat node, a constant, or nothing (the input stays unlinked).
enum { SRC_NONE, SRC_LINK, SRC_CONST };
typedef struct Src {
    int kind, node, sock;
    int actual, logical; // SocketType: of the flat output, and after the group sockets it crossed
    float v[4];
} Src;

static const Src k_none = { SRC_NONE, -1, -1, SOCK_FLOAT, SOCK_FLOAT, { 0, 0, 0, 0 } };

// Blender's conversions between value sockets (as the compiler's)
static void convert_value(float v[4], int from, int to) {
    if (from == to) return;
    if (to == SOCK_FLOAT) {
        v[0] = from == SOCK_COLOR ? 0.2126f * v[0] + 0.7152f * v[1] + 0.0722f * v[2] : (v[0] + v[1] + v[2]) * (1.0f / 3.0f);
    } else if (from == SOCK_FLOAT) {
        v[1] = v[2] = v[0];
        v[3] = 1.0f;
    } else if (to == SOCK_COLOR) {
        v[3] = 1.0f;
    }
}

static Src constant(const float v[4], int type) {
    Src r = k_none;
    r.kind = SRC_CONST;
    r.actual = r.logical = type;
    memcpy(r.v, v, sizeof r.v);
    return r;
}

// The value of an interface socket nothing feeds: nothing for a shader or an implicit input (the consumer's own).
static Src unlinked(const ShGroupSocket* k, const float v[4]) {
    const int implicit = SOCKF_IMPLICIT_NORMAL | SOCKF_IMPLICIT_TANGENT | SOCKF_IMPLICIT_GENERATED | SOCKF_IMPLICIT_UV |
                         SOCKF_IMPLICIT_POSITION;
    return k->type == SOCK_SHADER || (k->flags & implicit) ? k_none : constant(v, k->type);
}

static int add_node(Flatten* f, int type) {
    if (f->out->node_count >= NT_MAX_NODES) {
        flat_fail(f, N_("Grupo grande demais."));
        return -1;
    }
    node_init(&f->out->nodes[f->out->node_count], type);
    return f->out->node_count++;
}

static void add_link(Flatten* f, int from, int from_sock, int to, int to_sock) {
    if (f->out->link_count >= NT_MAX_LINKS) {
        flat_fail(f, N_("Grupo grande demais."));
        return;
    }
    NodeLink l = { (int16_t)from, (int16_t)from_sock, (int16_t)to, (int16_t)to_sock };
    f->out->links[f->out->link_count++] = l;
}

// The data converted to a float by a node (it really loses the color / vector).
static void to_float_node(Flatten* f, Src* r) {
    bool color = r->logical == SOCK_COLOR;
    int n = add_node(f, color ? NODE_RGB_TO_BW : NODE_VECTOR_MATH);
    if (n < 0) {
        *r = k_none;
        return;
    }
    if (!color) { // the average: the dot product with a third
        f->out->nodes[n].prop[0] = VMATH_DOT;
        for (int c = 0; c < 3; c++) f->out->nodes[n].in[1][c] = 1.0f / 3.0f;
    }
    add_link(f, r->node, r->sock, n, 0);
    r->node = n;
    r->sock = color ? 0 : 1;
    r->actual = r->logical = SOCK_FLOAT;
}

// Through a group socket of type `via`.
static void pass(Flatten* f, Src* r, int via) {
    if (r->kind == SRC_CONST) {
        if (via != SOCK_SHADER) convert_value(r->v, r->logical, via);
        r->actual = r->logical = via;
    } else if (r->kind == SRC_LINK && r->logical != via) {
        if (via == SOCK_FLOAT && r->logical != SOCK_SHADER && r->actual != SOCK_FLOAT) to_float_node(f, r);
        else r->logical = via;
    }
}

static int find_node(const NodeTree* t, int type) {
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == type) return i;
    return -1;
}

static Src resolve(Flatten* f, int at, int node, int sock, int guard) {
    if (guard > 4096 || !f->ok) return k_none;
    const Frame* fr = f->frames[at];
    const NodeTree* t = fr->t;
    if (node < 0 || node >= t->node_count || sock < 0) return k_none;
    int type = t->nodes[node].type;
    if (!node_type_is_shgroup(type)) {
        const NodeDef* d = node_def(type);
        if (fr->map[node] < 0 || !d || sock >= d->nout) return k_none;
        Src r = k_none;
        r.kind = SRC_LINK;
        r.node = fr->map[node];
        r.sock = sock;
        r.actual = r.logical = d->out[sock].type;
        return r;
    }
    const ShGroup* g = shgroup_of_type(type);
    if (!g) return k_none;
    if (shgroup_type_role(type) == SHG_ROLE_INSTANCE) {
        int c = fr->child[node];
        if (c < 0 || sock >= g->nout) return k_none;
        const NodeTree* gt = g->tree;
        int go = find_node(gt, shgroup_node_type(g, SHG_ROLE_OUTPUT));
        if (go < 0) return unlinked(&g->out[sock], g->out[sock].def);
        int l = nodetree_input_link(gt, go, sock);
        if (l < 0) return unlinked(&g->out[sock], gt->nodes[go].in[sock]);
        Src r = resolve(f, c, gt->links[l].from, gt->links[l].from_sock, guard + 1);
        pass(f, &r, g->out[sock].type);
        return r;
    }
    if (shgroup_type_role(type) == SHG_ROLE_INPUT) {
        if (sock >= g->nin) return k_none;
        // a Group Input of the group being edited (a node preview inside it): the interface's defaults
        if (fr->g != g || fr->parent < 0) return unlinked(&g->in[sock], g->in[sock].def);
        const NodeTree* pt = f->frames[fr->parent]->t;
        int l = nodetree_input_link(pt, fr->node, sock);
        if (l < 0) return unlinked(&g->in[sock], pt->nodes[fr->node].in[sock]);
        Src r = resolve(f, fr->parent, pt->links[l].from, pt->links[l].from_sock, guard + 1);
        pass(f, &r, g->in[sock].type);
        return r;
    }
    return k_none;
}

// A node holding a constant, its output 0.
static int constant_node(Flatten* f, const Src* r) {
    int type = r->logical == SOCK_FLOAT ? NODE_VALUE : r->logical == SOCK_COLOR ? NODE_RGB : NODE_COMBINE_XYZ;
    int n = add_node(f, type);
    if (n < 0) return -1;
    Node* nd = &f->out->nodes[n];
    if (type == NODE_COMBINE_XYZ)
        for (int c = 0; c < 3; c++) nd->in[c][0] = r->v[c];
    else if (type == NODE_RGB)
        memcpy(nd->value, r->v, sizeof nd->value);
    else
        nd->value[0] = r->v[0];
    return n;
}

static void connect(Flatten* f, Src r, int to, int to_sock) {
    if (r.kind == SRC_NONE || !f->ok) return;
    const NodeDef* d = node_def(f->out->nodes[to].type);
    if (!d || to_sock < 0 || to_sock >= d->nin) return;
    const SocketDef* s = &d->in[to_sock];
    if (r.kind == SRC_LINK) {
        // a vector that went through a color socket reads here as that color would (and the other way around)
        if (s->type == SOCK_FLOAT && r.logical != SOCK_FLOAT && r.logical != SOCK_SHADER && r.actual != SOCK_FLOAT &&
            r.actual != r.logical)
            to_float_node(f, &r);
        if (r.kind == SRC_LINK) add_link(f, r.node, r.sock, to, to_sock);
        return;
    }
    if (s->type == SOCK_SHADER || r.logical == SOCK_SHADER || !socket_linkable(s)) return;
    const int implicit = SOCKF_IMPLICIT_NORMAL | SOCKF_IMPLICIT_TANGENT | SOCKF_IMPLICIT_GENERATED | SOCKF_IMPLICIT_UV |
                         SOCKF_IMPLICIT_POSITION;
    if (s->flags & implicit) { // unlinked it would read the implicit data: a value needs a node (zero: the implicit data)
        bool zero = r.v[0] == 0.0f && (r.logical == SOCK_FLOAT || (r.v[1] == 0.0f && r.v[2] == 0.0f));
        if (zero) return;
        int n = constant_node(f, &r);
        if (n >= 0) add_link(f, n, 0, to, to_sock);
        return;
    }
    convert_value(r.v, r.logical, s->type);
    int comps = s->type == SOCK_FLOAT ? 1 : s->type == SOCK_VECTOR ? 3 : 4;
    memcpy(f->out->nodes[to].in[to_sock], r.v, sizeof(float) * (size_t)comps);
}

bool shgroup_flatten_view(const NodeTree* t, int node, int sock, NodeTree** flat, int* view_node, int* view_sock, char* err,
                          int err_cap) {
    *flat = NULL;
    if (view_node) *view_node = node;
    if (view_sock) *view_sock = sock;
    if (err && err_cap > 0) err[0] = 0;
    if (!shgroup_tree_has_group(t)) return true;
    Flatten f = { 0 };
    f.err = err;
    f.err_cap = err_cap;
    f.ok = true;
    f.out = malloc(sizeof *f.out);
    f.frames = calloc(SHG_MAX_FRAMES, sizeof *f.frames);
    if (!f.out || !f.frames) flat_fail(&f, N_("Memória insuficiente para o grupo de nós."));
    if (f.ok) {
        nodetree_init(f.out);
        f.out->view_x = t->view_x;
        f.out->view_y = t->view_y;
        f.out->zoom = t->zoom;
    }
    if (f.ok && frame_new(&f, t, NULL, -1, -1, 0)) expand(&f, 0);
    for (int a = 0; f.ok && a < f.count; a++) {
        const Frame* fr = f.frames[a];
        for (int i = 0; f.ok && i < fr->t->link_count; i++) {
            const NodeLink* l = &fr->t->links[i];
            if (fr->map[l->to] < 0) continue; // into a group node: followed from the other side
            Src r = resolve(&f, a, l->from, l->from_sock, 0);
            connect(&f, r, fr->map[l->to], l->to_sock);
        }
    }
    if (f.ok && t->active >= 0 && t->active < t->node_count) f.out->active = f.frames[0]->map[t->active];
    if (f.ok && view_node && view_sock && node >= 0 && node < t->node_count) {
        if (!node_type_is_shgroup(t->nodes[node].type)) {
            *view_node = f.frames[0]->map[node];
        } else {
            Src r = resolve(&f, 0, node, sock, 0);
            *view_node = -1;
            *view_sock = 0;
            if (r.kind == SRC_LINK) {
                *view_node = r.node;
                *view_sock = r.sock;
            } else if (r.kind == SRC_CONST && f.ok) {
                *view_node = constant_node(&f, &r);
            }
        }
    }
    for (int a = 0; a < f.count; a++) free(f.frames[a]);
    free(f.frames);
    if (!f.ok) {
        free(f.out);
        return false;
    }
    *flat = f.out;
    return true;
}

bool shgroup_flatten(const NodeTree* t, NodeTree** flat, char* err, int err_cap) {
    return shgroup_flatten_view(t, -1, -1, flat, NULL, NULL, err, err_cap);
}

// The same walk without a copy, for one input.
typedef struct Chain {
    const NodeTree* t;
    const ShGroup* g;
    const struct Chain* parent;
    int node, depth; // the instance in the parent
} Chain;

static bool source_real(const Chain* c, int node, int sock, int guard) {
    if (guard > 256 || node < 0 || node >= c->t->node_count) return false;
    int type = c->t->nodes[node].type;
    if (!node_type_is_shgroup(type)) return true;
    const ShGroup* g = shgroup_of_type(type);
    if (!g) return false;
    if (shgroup_type_role(type) == SHG_ROLE_INSTANCE) {
        if (c->depth >= SHG_MAX_DEPTH) return false;
        for (const Chain* up = c; up; up = up->parent)
            if (up->g == g) return false;
        Chain in = { g->tree, g, c, node, c->depth + 1 };
        int go = find_node(g->tree, shgroup_node_type(g, SHG_ROLE_OUTPUT));
        int l = go >= 0 ? nodetree_input_link(g->tree, go, sock) : -1;
        return l >= 0 && source_real(&in, g->tree->links[l].from, g->tree->links[l].from_sock, guard + 1);
    }
    if (shgroup_type_role(type) == SHG_ROLE_INPUT && c->g == g && c->parent) {
        int l = nodetree_input_link(c->parent->t, c->node, sock);
        return l >= 0 &&
               source_real(c->parent, c->parent->t->links[l].from, c->parent->t->links[l].from_sock, guard + 1);
    }
    return false;
}

bool shgroup_input_source_linked(const NodeTree* t, int node, int sock) {
    int l = t ? nodetree_input_link(t, node, sock) : -1;
    if (l < 0) return false;
    Chain top = { t, NULL, NULL, -1, 0 };
    return source_real(&top, t->links[l].from, t->links[l].from_sock, 0);
}

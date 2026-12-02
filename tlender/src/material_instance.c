// Material parameters and instances (material_instance.h).
#include "material_instance.h"
#include "shgroup.h"

#include <stdio.h>
#include <string.h>

#include "i18n.h"
#include "material.h"
#include "scene.h"

bool matparam_is(const Node* n) { return (n->type == NODE_VALUE || n->type == NODE_RGB) && n->prop[MATPARAM_PROP] == 1; }

int matparam_list(const NodeTree* t, int* nodes, int cap) {
    int n = 0;
    for (int i = 0; t && i < t->node_count && n < cap; i++)
        if (matparam_is(&t->nodes[i])) nodes[n++] = i;
    return n;
}

const char* matparam_name(const NodeTree* t, int node, bool* is_msgid) {
    const Node* n = &t->nodes[node];
    *is_msgid = !n->label[0];
    return n->label[0] ? n->label : node_def(n->type)->label;
}

int matparam_find(const NodeTree* t, const char* name) {
    for (int i = 0; t && i < t->node_count; i++)
        if (matparam_is(&t->nodes[i]) && !strcmp(t->nodes[i].label, name)) return i;
    return -1;
}

// A label no other parameter has: base, "base 2", "base 3"...
static void unique_param_name(const NodeTree* t, int except, const char* base, char* out, size_t cap) {
    snprintf(out, cap, "%s", base);
    for (int k = 2; k < 1000; k++) {
        int f = matparam_find(t, out);
        if (f < 0 || f == except) return;
        snprintf(out, cap, "%.*s %d", (int)(cap > 8 ? cap - 8 : 1), base, k);
    }
}

bool matparam_set(NodeTree* t, int node, bool on) {
    if (node < 0 || node >= t->node_count) return false;
    Node* n = &t->nodes[node];
    if (n->type != NODE_VALUE && n->type != NODE_RGB) return false;
    n->prop[MATPARAM_PROP] = on ? 1 : 0;
    if (on) {
        char name[NODE_LABEL_LEN];
        unique_param_name(t, node, n->label[0] ? n->label : TR(node_def(n->type)->label), name, sizeof name);
        snprintf(n->label, sizeof n->label, "%s", name);
    }
    return true;
}

int matparam_expose(NodeTree* t, int node, int sock) {
    if (node < 0 || node >= t->node_count) return -1;
    const Node* nd = &t->nodes[node];
    const NodeDef* d = node_def(nd->type);
    if (!d || sock < 0 || sock >= d->nin || nodetree_input_link(t, node, sock) >= 0) return -1;
    const SocketDef* s = &d->in[sock];
    if (!socket_linkable(s) || (s->flags & SOCKF_HIDE_VALUE) || (s->type != SOCK_FLOAT && s->type != SOCK_COLOR)) return -1;
    float v[4];
    memcpy(v, nd->in[sock], sizeof v);
    int p = nodetree_add_node(t, s->type == SOCK_COLOR ? NODE_RGB : NODE_VALUE, nd->x - 220.0f, nd->y + 30.0f + 26.0f * (float)sock);
    if (p < 0) return -1;
    Node* pn = &t->nodes[p];
    if (s->type == SOCK_COLOR) {
        memcpy(pn->value, v, sizeof(float) * 3);
        pn->value[3] = 1.0f;
    } else {
        pn->value[0] = v[0];
    }
    char name[NODE_LABEL_LEN];
    unique_param_name(t, p, TR(s->label), name, sizeof name);
    snprintf(pn->label, sizeof pn->label, "%s", name);
    pn->prop[MATPARAM_PROP] = 1;
    if (!nodetree_link(t, p, 0, node, sock)) {
        nodetree_remove_node(t, p);
        return -1;
    }
    return p;
}

void matparam_get(const NodeTree* t, int node, float v[4]) { memcpy(v, t->nodes[node].value, sizeof(float) * 4); }
void matparam_put(NodeTree* t, int node, const float v[4]) { memcpy(t->nodes[node].value, v, sizeof(float) * 4); }

// --- Hash of a tree -------------------------------------------------------------------------------------------------

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const unsigned char* b = p;
    for (size_t i = 0; i < n; i++) {
        h ^= b[i];
        h *= 1099511628211ull;
    }
    return h;
}

// The tree itself (what the instances' sync compares: a node group's own content isn't copied nor overridden).
static uint64_t own_tree_key(const NodeTree* t) {
    uint64_t h = 1469598103934665603ull;
    if (!t) return h;
    h = fnv(h, &t->node_count, sizeof t->node_count);
    for (int i = 0; i < t->node_count; i++) {
        const Node* n = &t->nodes[i];
        const NodeDef* d = node_def(n->type);
        int nin = d ? d->nin : NODE_MAX_IN;
        h = fnv(h, &n->type, sizeof n->type);
        h = fnv(h, n->prop, sizeof n->prop);
        h = fnv(h, n->in, sizeof(float) * 4 * (size_t)nin);
        h = fnv(h, n->value, sizeof n->value);
        h = fnv(h, &n->ramp_count, sizeof n->ramp_count);
        h = fnv(h, n->ramp, sizeof(float) * 5 * (size_t)(n->ramp_count > 0 && n->ramp_count <= RAMP_MAX_STOPS ? n->ramp_count : 0));
        h = fnv(h, n->image, strlen(n->image));
        h = fnv(h, n->label, strlen(n->label) + 1);
    }
    h = fnv(h, &t->link_count, sizeof t->link_count);
    h = fnv(h, t->links, sizeof(NodeLink) * (size_t)t->link_count);
    return h;
}

uint64_t material_tree_key(const NodeTree* t) {
    uint64_t h = own_tree_key(t), groups = shgroup_tree_key(t); // 0 without node groups: the key as it was
    return groups ? fnv(h, &groups, sizeof groups) : h;
}

// --- Instances --------------------------------------------------------------------------------------------------------

// The root a material follows: its parent, or the parent's parent... (-1: none, or a loop / a bad index)
static int root_of(const Scene* s, int m) {
    int p = s->materials[m].instance_of - 1;
    for (int depth = 0; depth < 8; depth++) {
        if (p < 0 || p >= s->material_count || p == m) return -1;
        if (s->materials[p].instance_of == 0) return p;
        p = s->materials[p].instance_of - 1;
    }
    return -1;
}

int material_parent(const Scene* s, int m) {
    if (m < 0 || m >= s->material_count || !s->materials[m].instance_of) return -1;
    return root_of(s, m);
}

int scene_add_material_instance(Scene* s, int parent) {
    if (parent < 0 || parent >= s->material_count) return -1;
    int root = s->materials[parent].instance_of ? root_of(s, parent) : parent;
    if (root < 0) root = parent;
    char base[TL_MAT_NAME_LEN];
    snprintf(base, sizeof base, "%.50s Inst", s->materials[root].name);
    int m = scene_copy_material(s, parent); // the parent's look (an instance's overrides too)
    if (m < 0) return -1;
    Material* mm = &s->materials[m];
    snprintf(mm->name, sizeof mm->name, "%s", base);
    for (int k = 2; k < 1000; k++) { // a unique name
        bool taken = false;
        for (int i = 0; i < s->material_count && !taken; i++) taken = i != m && !strcmp(s->materials[i].name, mm->name);
        if (!taken) break;
        snprintf(mm->name, sizeof mm->name, "%.50s Inst %d", s->materials[root].name, k);
    }
    mm->instance_of = root + 1;
    if (root != parent) { // copied from an instance: it keeps that one's overrides
    } else {
        mm->override_count = 0;
    }
    mm->parent_key = mm->self_key = 0;
    return m;
}

bool material_overrides(const Material* m, const char* param) {
    for (int i = 0; i < m->override_count; i++)
        if (!strcmp(m->overrides[i], param)) return true;
    return false;
}

static void add_override(Material* m, const char* param) {
    if (material_overrides(m, param) || m->override_count >= MAT_MAX_OVERRIDES) return;
    snprintf(m->overrides[m->override_count++], NODE_LABEL_LEN, "%s", param);
}

void material_set_override(Scene* s, int material, const char* param, bool on) {
    if (material < 0 || material >= s->material_count) return;
    Material* m = &s->materials[material];
    if (on) {
        add_override(m, param);
        return;
    }
    for (int i = 0; i < m->override_count; i++)
        if (!strcmp(m->overrides[i], param)) {
            memmove(m->overrides[i], m->overrides[i + 1], (size_t)(m->override_count - i - 1) * NODE_LABEL_LEN);
            m->override_count--;
            break;
        }
    int p = material_parent(s, material);
    if (p < 0 || !m->tree) return;
    int a = matparam_find(m->tree, param), b = matparam_find(s->materials[p].tree, param);
    if (a >= 0 && b >= 0) {
        float v[4];
        matparam_get(s->materials[p].tree, b, v);
        matparam_put(m->tree, a, v);
        m->self_key = own_tree_key(m->tree);
    }
}

static bool same4(const float* a, const float* b) { return !memcmp(a, b, sizeof(float) * 4); }

int scene_sync_material_instances(Scene* s) {
    int rebuilt = 0;
    for (int i = 0; i < s->material_count; i++) {
        Material* m = &s->materials[i];
        if (!m->instance_of) continue;
        int p = root_of(s, i);
        if (p < 0 || !m->tree || !s->materials[p].tree) {
            material_detach_instance(m);
            continue;
        }
        if (m->instance_of != p + 1) m->instance_of = p + 1; // a chain flattened to its root
        const NodeTree* pt = s->materials[p].tree;
        uint64_t hp = own_tree_key(pt), hi = own_tree_key(m->tree);
        if (hp == m->parent_key && hi == m->self_key) continue;
        NodeTree* it = m->tree;
        if (m->self_key && hi != m->self_key) { // edited here (self_key 0: never synced, a new or loaded instance): a parameter set to another value than the parent's becomes overridden
            int ps[MATPARAM_MAX];
            int n = matparam_list(it, ps, MATPARAM_MAX);
            for (int k = 0; k < n; k++) {
                const char* name = it->nodes[ps[k]].label;
                int q = matparam_find(pt, name);
                if (q >= 0 && !same4(it->nodes[ps[k]].value, pt->nodes[q].value)) add_override(m, name);
            }
        }
        float saved[MAT_MAX_OVERRIDES][4];
        bool have[MAT_MAX_OVERRIDES];
        for (int k = 0; k < m->override_count; k++) {
            int q = matparam_find(it, m->overrides[k]);
            have[k] = q >= 0;
            if (have[k]) matparam_get(it, q, saved[k]);
        }
        float vx = it->view_x, vy = it->view_y, zoom = it->zoom;
        int active = it->active;
        memcpy(it, pt, sizeof *it);
        it->view_x = vx;
        it->view_y = vy;
        it->zoom = zoom;
        it->active = active >= 0 && active < it->node_count ? active : -1;
        for (int k = 0; k < m->override_count; k++) {
            int q = have[k] ? matparam_find(it, m->overrides[k]) : -1;
            if (q >= 0) matparam_put(it, q, saved[k]);
        }
        m->parent_key = hp;
        m->self_key = own_tree_key(it);
        rebuilt++;
    }
    return rebuilt;
}

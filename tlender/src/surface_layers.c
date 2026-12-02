// The material layers of an object (surface_layers.h).
#include "surface_layers.h"

#include <stdio.h>
#include <string.h>

#include "burn.h"
#include "material.h"
#include "modifier.h"
#include "nodes.h"
#include "scene.h"

bool surface_layers_on(const Scene* s, int object) {
    if (object < 0 || object >= s->object_count || s->objects[object].type != OBJ_MESH) return false;
    const BurnSettings* b = burn_settings_of(s, object);
    return (b && b->layer) || wetlayer_settings_of(s, object) != NULL;
}

static int find_material(const Scene* s, const char* name) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < s->material_count; i++)
        if (strcmp(s->materials[i].name, name) == 0) return i;
    return -1;
}

static void set3(float* dst, const float* v) { dst[0] = v[0], dst[1] = v[1], dst[2] = v[2], dst[3] = 1.0f; }

// Appends the nodes and links of src to t but its Material Output (t keeps its own); returns src's surface source in t
// (node, socket), false when it doesn't fit or has no surface.
static bool append_tree(NodeTree* t, const NodeTree* src, int* from, int* from_sock) {
    int o = nodetree_output_node(src);
    int l = o >= 0 ? nodetree_input_link(src, o, 0) : -1;
    if (l < 0 || t->node_count + src->node_count > NT_MAX_NODES || t->link_count + src->link_count > NT_MAX_LINKS) return false;
    int map[NT_MAX_NODES];
    int base = t->node_count;
    for (int i = 0, k = 0; i < src->node_count; i++) {
        if (src->nodes[i].type == NODE_OUTPUT_MATERIAL) { // every output of the wet material stays out
            map[i] = -1;
            continue;
        }
        map[i] = base + k;
        t->nodes[base + k] = src->nodes[i];
        t->nodes[base + k].y += 600.0f; // below the material's nodes
        k++;
        t->node_count++;
    }
    for (int i = 0; i < src->link_count; i++) {
        NodeLink k = src->links[i];
        if (map[k.from] < 0 || map[k.to] < 0) continue;
        k.from = (int16_t)map[k.from], k.to = (int16_t)map[k.to];
        t->links[t->link_count++] = k;
    }
    if (map[src->links[l].from] < 0) return false;
    *from = map[src->links[l].from];
    *from_sock = src->links[l].from_sock;
    return true;
}

bool surface_layers_tree(const Scene* s, int object, int mat, NodeTree* out) {
    if (!surface_layers_on(s, object)) return false;
    const Object* o = &s->objects[object];
    if (mat >= 0 && mat < s->material_count && s->materials[mat].tree) {
        *out = *s->materials[mat].tree;
    } else { // the object's default surface: a Principled of its color
        nodetree_default_material(out);
        int p = nodetree_surface_principled(out);
        if (p >= 0) set3(out->nodes[p].in[0], o->color);
    }
    int outn = nodetree_output_node(out);
    int l = outn >= 0 ? nodetree_input_link(out, outn, 0) : -1;
    if (l < 0) return false;
    int cur = out->links[l].from, cur_sock = out->links[l].from_sock;
    float x = out->nodes[outn].x, y = out->nodes[outn].y;
    const BurnSettings* b = burn_settings_of(s, object);
    if (b && b->layer) {
        int n = nodetree_add_node(out, NODE_LAYER_BURN, x, y + 200.0f);
        if (n >= 0) {
            Node* nd = &out->nodes[n];
            set3(nd->in[4], b->char_color);
            set3(nd->in[5], b->scorch_color);
            nd->in[7][0] = b->ember_temperature;
            nd->in[8][0] = b->ember_strength;
            nd->in[9][0] = b->edge_noise;
            nodetree_link(out, cur, cur_sock, n, 0);
            cur = n, cur_sock = 0;
        }
    }
    const WetLayerSettings* w = wetlayer_settings_of(s, object);
    if (w) {
        int n = nodetree_add_node(out, NODE_LAYER_WET, x, y + 400.0f);
        if (n >= 0) {
            Node* nd = &out->nodes[n];
            snprintf(nd->image, sizeof nd->image, "wet_layer");
            nd->in[3][0] = w->strength;
            nd->in[4][0] = w->darken;
            nd->in[5][0] = w->roughness;
            set3(nd->in[6], w->tint);
            nd->in[7][0] = w->edge;
            nd->in[8][0] = w->noise;
            nd->in[9][0] = w->noise_scale;
            nodetree_link(out, cur, cur_sock, n, 0);
            int wm = find_material(s, w->material);
            int wf, ws;
            if (wm >= 0 && wm != mat && s->materials[wm].tree && append_tree(out, s->materials[wm].tree, &wf, &ws))
                nodetree_link(out, wf, ws, n, 1);
            cur = n, cur_sock = 0;
        }
    }
    nodetree_link(out, cur, cur_sock, outn, 0);
    return true;
}

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const unsigned char* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

uint64_t surface_layers_hash(const Scene* s, int object) {
    uint64_t h = 1469598103934665603ull;
    const BurnSettings* b = burn_settings_of(s, object);
    if (b) h = fnv(h, b, sizeof *b);
    const WetLayerSettings* w = wetlayer_settings_of(s, object);
    if (w) {
        h = fnv(h, w, sizeof *w);
        int wm = find_material(s, w->material);
        h = fnv(h, &wm, sizeof wm);
    }
    return h;
}
